#include "device_kit/hash_log.hpp"

#include <algorithm>

namespace device_kit {
namespace {

bool IsBlank(const SlotBytes& bytes) {
    return std::all_of(bytes.begin(), bytes.end(), [](std::uint8_t b) { return b == 0xFF; });
}

}  // namespace

Digest StoredHash(const SlotBytes& slot) {
    Digest hash{};
    std::copy(slot.begin() + kHashOffset, slot.end(), hash.begin());
    return hash;
}

bool ComputeHash(const SlotBytes& slot, const Digest& previous, Sha256 sha256, Digest& out) {
    std::array<std::uint8_t, sizeof(Digest) + kHashOffset> input{};
    const auto data = std::copy(previous.begin(), previous.end(), input.begin());
    std::copy_n(slot.begin(), kHashOffset, data);
    return sha256(input.data(), input.size(), out);
}

bool LinkSlot(SlotBytes& slot, const Digest& previous, Sha256 sha256) {
    Digest hash{};
    if (!ComputeHash(slot, previous, sha256, hash)) {
        return false;
    }
    std::copy(hash.begin(), hash.end(), slot.begin() + kHashOffset);
    return true;
}

LogStatus HashLog::Mount(const Digest& start, SlotSink* sink) {
    mounted_ = false;
    start_ = start;
    State state;
    const LogStatus status = Scan(state, sink);
    if (status == LogStatus::kOk) {
        state_ = state;
        mounted_ = true;
    }
    return status;
}

LogStatus HashLog::ForEach(SlotSink& sink) {
    if (!mounted_) {
        return LogStatus::kNotMounted;
    }
    State ignored;
    return Scan(ignored, &sink);
}

// Walks through all slots and decides for each whether it is intact.
//
// A slot is intact when its hash follows from the hash of the intact one before it. A slot that
// fails this check is undecided until the next intact one shows which slot that one was linked to:
//  - to the last intact slot: the undecided ones were never confirmed writes, so torn;
//  - to the slot just before it: that slot was once confirmed, so it was damaged.
// Undecided slots at the end count as torn. A last slot that was damaged after it was stored
// looks the same, and this scan cannot tell the two apart.
LogStatus HashLog::Scan(State& state, SlotSink* sink) {
    std::uint32_t undecided = 0;
    std::uint32_t blanks = 0;
    state.last_hash = start_;
    Digest slot_before = start_;

    for (std::size_t slot = 0; slot < CapacitySlots(); ++slot) {
        SlotBytes bytes{};
        if (!flash_.Read(slot * kSlotSize, bytes.data(), bytes.size())) {
            return LogStatus::kFlashError;
        }
        if (IsBlank(bytes)) {
            ++blanks;
            continue;
        }
        undecided += blanks;  // blank slots with something after them are not free space
        blanks = 0;
        state.next_slot = slot + 1;

        const Digest stored = StoredHash(bytes);
        Digest after_last_intact{};
        Digest after_slot_before{};
        if (!ComputeHash(bytes, state.last_hash, sha256_, after_last_intact) ||
            !ComputeHash(bytes, slot_before, sha256_, after_slot_before)) {
            return LogStatus::kHashError;
        }
        slot_before = stored;

        const bool follows_last_intact = stored == after_last_intact;
        const bool follows_slot_before = stored == after_slot_before;
        if ((!follows_last_intact && !follows_slot_before) || !is_known_(bytes)) {
            ++undecided;
            continue;
        }
        if (follows_last_intact) {
            state.summary.torn_slots += undecided;
        } else {
            state.summary.damaged_slots += undecided;
        }
        undecided = 0;
        ++state.summary.records;
        state.last_hash = stored;
        if (sink != nullptr) {
            sink->OnSlot(bytes);
        }
    }
    state.summary.torn_slots += undecided;
    return LogStatus::kOk;
}

LogStatus HashLog::HasSlotAfter(const Digest& start, bool& found) {
    found = false;
    for (std::size_t slot = 0; slot < CapacitySlots() && !found; ++slot) {
        SlotBytes bytes{};
        if (!flash_.Read(slot * kSlotSize, bytes.data(), bytes.size())) {
            return LogStatus::kFlashError;
        }
        Digest hash{};
        if (IsBlank(bytes)) {
            continue;
        }
        if (!ComputeHash(bytes, start, sha256_, hash)) {
            return LogStatus::kHashError;
        }
        found = hash == StoredHash(bytes);
    }
    return LogStatus::kOk;
}

LogStatus HashLog::ReadNext(Cursor& cursor, SlotBytes& slot, Digest& previous, bool& found) {
    found = false;
    if (!mounted_) {
        return LogStatus::kNotMounted;
    }
    Digest slot_before = cursor.last_hash;
    for (std::size_t next = cursor.next_slot; next < state_.next_slot; ++next) {
        if (!flash_.Read(next * kSlotSize, slot.data(), slot.size())) {
            return LogStatus::kFlashError;
        }
        if (IsBlank(slot)) {
            continue;
        }
        const Digest stored = StoredHash(slot);
        // The same rule as in Scan.
        for (const Digest& before : {cursor.last_hash, slot_before}) {
            Digest hash{};
            if (!ComputeHash(slot, before, sha256_, hash)) {
                return LogStatus::kHashError;
            }
            if (hash == stored && is_known_(slot)) {
                previous = before;
                cursor = {next + 1, stored};
                found = true;
                return LogStatus::kOk;
            }
        }
        slot_before = stored;
    }
    return LogStatus::kOk;
}

LogStatus HashLog::Append(SlotBytes& slot) {
    if (!mounted_) {
        return LogStatus::kNotMounted;
    }
    if (FreeSlots() == 0) {
        return LogStatus::kFull;
    }
    if (!LinkSlot(slot, state_.last_hash, sha256_)) {
        return LogStatus::kHashError;
    }

    const std::size_t offset = state_.next_slot * kSlotSize;
    SlotBytes stored{};
    const bool written = flash_.Write(offset, slot.data(), slot.size());
    const bool read_back = written && flash_.Read(offset, stored.data(), stored.size());
    if (!read_back || stored != slot) {
        // The slot may hold nothing, half of the data or all of it. Only a new scan can tell.
        mounted_ = false;
        return read_back ? LogStatus::kNotVerified : LogStatus::kFlashError;
    }

    ++state_.next_slot;
    state_.last_hash = StoredHash(slot);
    ++state_.summary.records;
    return LogStatus::kOk;
}

LogStatus HashLog::EraseAll() {
    mounted_ = false;
    // Last sector first, so that a power cut leaves the start of the log intact.
    for (std::size_t end = flash_.Size(); end > 0; end -= kSectorSize) {
        if (!flash_.EraseSector(end - kSectorSize)) {
            return LogStatus::kFlashError;
        }
    }
    state_ = State{};
    state_.last_hash = start_;
    mounted_ = true;
    return LogStatus::kOk;
}

}  // namespace device_kit
