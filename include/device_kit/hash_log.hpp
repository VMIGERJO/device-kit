#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "device_kit/flash_device.hpp"
#include "device_kit/hash.hpp"

namespace device_kit {

// A slot of the log: 32 bytes of the project's own data and 32 of hash. A multiple of 32, because
// encrypted ESP32-S3 flash is written in blocks of 32 bytes.
inline constexpr std::size_t kSlotSize = 64;
inline constexpr std::size_t kHashOffset = 32;
using SlotBytes = std::array<std::uint8_t, kSlotSize>;

// The hash as stored, without checking it.
Digest StoredHash(const SlotBytes& slot);

// The hash covers the hash of the slot before and this slot's data, so changing one stored slot
// breaks the link to the next.
bool ComputeHash(const SlotBytes& slot, const Digest& previous, Sha256 sha256, Digest& out);

// Puts the hash behind the data. Returns false if the hash fails.
bool LinkSlot(SlotBytes& slot, const Digest& previous, Sha256 sha256);

enum class LogStatus {
    kOk,
    kNotMounted,
    kFull,
    kFlashError,
    kHashError,
    kNotVerified,  // the slot did not read back as written
};

struct LogSummary {
    std::uint32_t records = 0;
    std::uint32_t torn_slots = 0;     // writes that never finished
    std::uint32_t damaged_slots = 0;  // stored records that changed afterwards
};

class SlotSink {
public:
    SlotSink() = default;
    virtual ~SlotSink() = default;
    SlotSink(const SlotSink&) = delete;
    SlotSink& operator=(const SlotSink&) = delete;

    virtual void OnSlot(const SlotBytes& slot) = 0;
};

// An append-only log in flash. It knows nothing about the data that it holds.
//
// Once Append returns kOk, a power cut cannot lose or change that slot. A full log refuses new
// data and never overwrites old data; only EraseAll removes it.
class HashLog {
public:
    // A place in the log, just after the last slot that was read.
    struct Cursor {
        std::size_t next_slot = 0;
        Digest last_hash{};
    };

    // Whether the data can be understood. A slot with a right hash that fails this is skipped, for
    // example because newer code wrote it.
    using IsKnown = bool (*)(const SlotBytes& slot);

    // `flash` must outlive the log.
    HashLog(FlashDevice& flash, Sha256 sha256, IsKnown is_known)
        : flash_(flash), sha256_(sha256), is_known_(is_known) {}

    // Finds the end of the log and passes every intact slot to `sink`, if there is one, oldest
    // first. Call after every start, before anything else. `start` is what the first slot is linked
    // to; two logs with another start can't be taken for each other.
    LogStatus Mount(const Digest& start = {}, SlotSink* sink = nullptr);

    // Whether the log holds a slot that is linked to `start`. Works without Mount.
    LogStatus HasSlotAfter(const Digest& start, bool& found);

    // Stores the first 32 bytes of `slot`, and fills in the rest. After kFlashError or kNotVerified,
    // call Mount before appending again. The data may or may not have been stored then.
    LogStatus Append(SlotBytes& slot);

    // Passes every intact slot to `sink`, oldest first.
    LogStatus ForEach(SlotSink& sink);

    Cursor Begin() const { return {0, start_}; }

    // Reads the next intact slot after `cursor` and moves the cursor past it. `previous` is the hash
    // that it was linked to: that of the slot before it, or of a damaged one. Leaves `found` false
    // and the cursor where it was if there is none yet. A cursor stays valid until EraseAll.
    LogStatus ReadNext(Cursor& cursor, SlotBytes& slot, Digest& previous, bool& found);

    // Removes everything. After a power cut during this call, the oldest slots may remain.
    LogStatus EraseAll();

    LogSummary Summary() const { return state_.summary; }
    std::size_t CapacitySlots() const { return flash_.Size() / kSlotSize; }
    std::size_t FreeSlots() const { return CapacitySlots() - state_.next_slot; }

private:
    struct State {
        std::size_t next_slot = 0;
        Digest last_hash{};
        LogSummary summary;
    };

    LogStatus Scan(State& state, SlotSink* sink);

    FlashDevice& flash_;
    Sha256 sha256_;
    IsKnown is_known_;
    Digest start_{};
    State state_;
    bool mounted_ = false;
};

}  // namespace device_kit
