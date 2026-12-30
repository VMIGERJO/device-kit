#include "device_kit/hash_log.hpp"

#include <gtest/gtest.h>

#include <random>
#include <vector>

#include "device_kit/byte_order.hpp"
#include "sha256_host.hpp"
#include "simulated_flash.hpp"

using namespace device_kit;

namespace {

bool FailingSha256(const std::uint8_t*, std::size_t, Digest&) { return false; }

// Invented data: a marker and a number.
constexpr std::uint8_t kMarker = 0xA5;
bool HasMarker(const SlotBytes& slot) { return slot[0] == kMarker; }
SlotBytes Slot(std::uint32_t number) {
    SlotBytes slot{};
    slot[0] = kMarker;
    PutNumber(slot, 4, number);
    return slot;
}

class Numbers : public SlotSink {
public:
    void OnSlot(const SlotBytes& slot) override { all.push_back(GetNumber<std::uint32_t>(slot, 4)); }
    std::vector<std::uint32_t> all;
};

std::vector<std::uint32_t> Stored(FlashDevice& flash, LogSummary* summary = nullptr) {
    HashLog log(flash, HostSha256, HasMarker);
    Numbers numbers;
    EXPECT_EQ(log.Mount({}, &numbers), LogStatus::kOk);
    if (summary != nullptr) {
        *summary = log.Summary();
    }
    return numbers.all;
}

class HashLogTest : public ::testing::Test {
protected:
    LogStatus Append(std::uint32_t number) {
        SlotBytes slot = Slot(number);
        return log.Append(slot);
    }
    void AppendUpTo(std::uint32_t count) {
        ASSERT_EQ(log.Mount(), LogStatus::kOk);
        for (std::uint32_t n = 0; n < count; ++n) {
            ASSERT_EQ(Append(n), LogStatus::kOk);
        }
    }
    SimulatedFlash flash{2 * kSectorSize, 1};
    HashLog log{flash, HostSha256, HasMarker};
};

TEST_F(HashLogTest, RefusesUseBeforeMount) {
    Numbers numbers;
    EXPECT_EQ(Append(0), LogStatus::kNotMounted);
    EXPECT_EQ(log.ForEach(numbers), LogStatus::kNotMounted);
}

TEST_F(HashLogTest, SlotsSurviveARestart) {
    AppendUpTo(70);  // crosses into the second sector
    const auto stored = Stored(flash);
    ASSERT_EQ(stored.size(), 70U);
    for (std::uint32_t n = 0; n < 70; ++n) {
        EXPECT_EQ(stored[n], n);
    }
}

TEST_F(HashLogTest, AFullLogRefusesAndKeepsWhatItHas) {
    AppendUpTo(128);
    EXPECT_EQ(log.FreeSlots(), 0U);
    EXPECT_EQ(Append(128), LogStatus::kFull);
    EXPECT_EQ(Stored(flash).size(), 128U);
}

// Every single bit of a stored slot, not a sample.
TEST_F(HashLogTest, AnyChangedBitIsReportedAndTheOthersStay) {
    AppendUpTo(5);
    for (std::size_t bit = 0; bit < kSlotSize * 8; ++bit) {
        const std::size_t offset = 2 * kSlotSize + bit / 8;
        flash.FlipBit(offset, bit % 8);
        LogSummary summary;
        const auto stored = Stored(flash, &summary);
        EXPECT_GE(summary.damaged_slots, 1U) << "bit " << bit;
        EXPECT_EQ(summary.torn_slots, 0U) << "bit " << bit;
        // Damage to the hash itself also hides the next slot, which can no longer be checked.
        const std::vector<std::uint32_t> left =
            bit / 8 >= kHashOffset ? std::vector<std::uint32_t>{0, 1, 4}
                                   : std::vector<std::uint32_t>{0, 1, 3, 4};
        ASSERT_EQ(stored, left) << "bit " << bit;
        flash.FlipBit(offset, bit % 8);
    }
}

TEST_F(HashLogTest, ReadsOnFromACursorAndPastDamage) {
    AppendUpTo(4);
    flash.FlipBit(1 * kSlotSize, 0);
    HashLog::Cursor cursor = log.Begin();
    std::vector<std::uint32_t> read;
    SlotBytes slot{};
    Digest previous{};
    bool found = true;
    while (true) {
        const HashLog::Cursor before = cursor;
        ASSERT_EQ(log.ReadNext(cursor, slot, previous, found), LogStatus::kOk);
        if (!found) {
            EXPECT_EQ(cursor.next_slot, before.next_slot);
            break;
        }
        const auto number = GetNumber<std::uint32_t>(slot, 4);
        EXPECT_EQ(previous == before.last_hash, number != 2) << "2 is linked to the damaged one";
        read.push_back(number);
    }
    EXPECT_EQ(read, (std::vector<std::uint32_t>{0, 2, 3}));
    ASSERT_EQ(Append(9), LogStatus::kOk);
    ASSERT_EQ(log.ReadNext(cursor, slot, previous, found), LogStatus::kOk);
    EXPECT_TRUE(found);
    EXPECT_EQ(GetNumber<std::uint32_t>(slot, 4), 9U);
}

TEST_F(HashLogTest, SkipsWhatItCannotUnderstand) {
    AppendUpTo(1);
    SlotBytes strange{};
    ASSERT_EQ(log.Append(strange), LogStatus::kOk);
    EXPECT_EQ(Stored(flash), (std::vector<std::uint32_t>{0}));
}

TEST_F(HashLogTest, AnotherStartIsAnotherLog) {
    AppendUpTo(3);
    bool found = false;
    ASSERT_EQ(log.HasSlotAfter(Digest{}, found), LogStatus::kOk);
    EXPECT_TRUE(found);
    Digest other{};
    other[0] = 1;
    ASSERT_EQ(log.HasSlotAfter(other, found), LogStatus::kOk);
    EXPECT_FALSE(found);
}

TEST_F(HashLogTest, ReportsAWriteThatDidNotStick) {
    AppendUpTo(1);
    flash.CorruptNextWrite();
    EXPECT_EQ(Append(1), LogStatus::kNotVerified);
    EXPECT_EQ(Append(1), LogStatus::kNotMounted);
    ASSERT_EQ(log.Mount(), LogStatus::kOk);
    EXPECT_EQ(Append(1), LogStatus::kOk);
    LogSummary summary;
    EXPECT_EQ(Stored(flash, &summary).size(), 2U);
    EXPECT_EQ(summary.torn_slots, 1U);
    EXPECT_EQ(summary.damaged_slots, 0U);
    EXPECT_EQ(flash.IllegalWrites(), 0U);
}

// The write succeeded and only the check after it failed. The slot is in flash, so the next one must
// be linked to it, or the next one is lost.
TEST_F(HashLogTest, AFailedCheckAfterAWriteLosesNothing) {
    AppendUpTo(1);
    flash.FailNextRead();
    EXPECT_EQ(Append(1), LogStatus::kFlashError);
    ASSERT_EQ(log.Mount(), LogStatus::kOk);
    ASSERT_EQ(Append(2), LogStatus::kOk);
    EXPECT_EQ(Stored(flash), (std::vector<std::uint32_t>{0, 1, 2}));
}

// A failed read or hash must not look like an empty or damaged log.
TEST_F(HashLogTest, HardwareErrorsStopTheMount) {
    AppendUpTo(1);
    flash.FailNextRead();
    HashLog unreadable(flash, HostSha256, HasMarker);
    EXPECT_EQ(unreadable.Mount(), LogStatus::kFlashError);
    HashLog unhashable(flash, FailingSha256, HasMarker);
    EXPECT_EQ(unhashable.Mount(), LogStatus::kHashError);
}

// One log after another on the same flash, each stopped at a random byte.
class RandomPowerCuts : public ::testing::TestWithParam<std::uint32_t> {};

TEST_P(RandomPowerCuts, AHundredCutsLoseNothing) {
    std::mt19937 random(GetParam());
    SimulatedFlash flash(64 * kSectorSize, GetParam());
    std::vector<std::uint32_t> confirmed;
    std::uint32_t n = 0;
    for (int cut = 0; cut < 100; ++cut) {
        HashLog log(flash, HostSha256, HasMarker);
        ASSERT_EQ(log.Mount(), LogStatus::kOk);
        flash.CutPowerAfter(random() % (20 * kSlotSize));
        bool power_failed = false;
        while (!power_failed) {
            SlotBytes slot = Slot(n++);
            try {
                ASSERT_EQ(log.Append(slot), LogStatus::kOk);
                confirmed.push_back(n - 1);
            } catch (const PowerCut&) {
                power_failed = true;
            }
        }
        flash.RestorePower();
        LogSummary summary;
        const auto stored = Stored(flash, &summary);
        if (stored.size() == confirmed.size() + 1) {
            confirmed.push_back(n - 1);  // the one under way was complete after all
        }
        ASSERT_EQ(stored, confirmed) << "cut " << cut;
        ASSERT_EQ(summary.damaged_slots, 0U);
        ASSERT_EQ(flash.IllegalWrites(), 0U);
    }
    EXPECT_GT(confirmed.size(), 500U);
}

INSTANTIATE_TEST_SUITE_P(Seeds, RandomPowerCuts, ::testing::Range(1U, 21U));

// Erasing removes the newest slots first, so a cut leaves the oldest ones, still in order.
TEST(HashLogErase, ACutWhileErasingLeavesAUsableLog) {
    constexpr std::size_t kSectors = 4;
    for (std::size_t done = 0; done < kSectors; ++done) {
        SimulatedFlash flash(kSectors * kSectorSize, 7);
        HashLog log(flash, HostSha256, HasMarker);
        ASSERT_EQ(log.Mount(), LogStatus::kOk);
        for (std::uint32_t n = 0; n < 200; ++n) {
            SlotBytes slot = Slot(n);
            ASSERT_EQ(log.Append(slot), LogStatus::kOk);
        }
        flash.CutPowerAfter(done);
        ASSERT_THROW(log.EraseAll(), PowerCut);
        flash.RestorePower();
        const auto stored = Stored(flash);
        for (std::size_t i = 0; i < stored.size(); ++i) {
            ASSERT_EQ(stored[i], i);
        }
        EXPECT_GE(stored.size(), (kSectors - 1 - done) * 64);
        HashLog restarted(flash, HostSha256, HasMarker);
        ASSERT_EQ(restarted.EraseAll(), LogStatus::kOk);
        EXPECT_TRUE(Stored(flash).empty());
        EXPECT_EQ(flash.IllegalWrites(), 0U);
    }
}

}  // namespace
