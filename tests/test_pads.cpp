// Pad slots (S12): which of the four slots a device is in, and what the platform layer says about them.
//
// A slot is what a binding names, so it has to mean the same pad for as long as that pad is there. GLFW
// numbers joysticks by the lowest free id, which reshuffles the list when somebody unplugs the first pad;
// PadSlots is the rule that keeps the second player the second player. The rule is pure (a device is an int
// the backend chooses), so every case here is a sequence of lists and the slots it must give.
//
// What this suite does not do: read a real controller. The desktop backend's scan (platform/Gamepads.cpp)
// needs GLFW and a device, and is run by hand on the owner's machine (docs/planning/2026-12-09-s12-local-handoff.md).
// Here it is held to its one claim that needs neither: a hidden run's snapshot has no pad, and says so at every door.

#include "TestHarness.hpp"
#include "core/Input.hpp"
#include "core/PadSlots.hpp"
#include "platform/Gamepads.hpp"

#include <vector>

using namespace Supersonic;

namespace {

void update(PadSlots& slots, std::vector<int> present) {
    slots.Update(present.data(), static_cast<int>(present.size()));
}

} // namespace

static void testTheSlotsAreTheSizeTheSnapshotAndTheListShare() {
    CHECK_EQ(Pad::kMaxPads, 4);
    CHECK_EQ(Gamepads::kMaxGamepads, Pad::kMaxPads);
    CHECK_EQ(static_cast<int>(sizeof(RawInputState::pads) / sizeof(RawPadState)), Pad::kMaxPads);
    CHECK_EQ(Pad::kAnyPad, -1);

    // A fresh state has no pad in any slot, and a TickInput no mask.
    RawInputState state;
    for (const RawPadState& pad : state.pads) {
        CHECK(!pad.connected);
        CHECK(!pad.canRumble);
        CHECK_EQ(pad.deviceId, -1);
    }
    CHECK_EQ(Input::TickInput{}.padMask, 0u);
}

static void testTwoPadsTakeSlotsZeroAndOneInOrder() {
    PadSlots slots;
    CHECK_EQ(slots.Count(), 0);
    CHECK_EQ(slots.Mask(), 0u);

    update(slots, {7});
    CHECK_EQ(slots.SlotOf(7), 0);
    CHECK_EQ(slots.Mask(), 0b1u);

    update(slots, {7, 3});
    CHECK_EQ(slots.SlotOf(7), 0);
    CHECK_EQ(slots.SlotOf(3), 1);
    CHECK_EQ(slots.IdAt(0), 7);
    CHECK_EQ(slots.IdAt(1), 3);
    CHECK_EQ(slots.IdAt(2), -1);
    CHECK_EQ(slots.Mask(), 0b11u);
    CHECK_EQ(slots.Count(), 2);
}

static void testUnpluggingTheFirstPadLeavesTheSecondWhereItWasAndTheNextTakesTheFreeSlot() {
    PadSlots slots;
    update(slots, {10, 11});
    CHECK_EQ(slots.SlotOf(11), 1);

    update(slots, {11});
    CHECK_MSG(slots.SlotOf(11) == 1, "the second pad is still player 2");
    CHECK_EQ(slots.IdAt(0), -1);
    CHECK_EQ(slots.Mask(), 0b10u);

    update(slots, {11, 12});
    CHECK_MSG(slots.SlotOf(12) == 0, "a stranger takes the lowest free slot");
    CHECK_EQ(slots.SlotOf(11), 1);
}

static void testListingOrderDoesNotReshuffleAPresentDevice() {
    PadSlots slots;
    update(slots, {5, 6, 7});
    CHECK_EQ(slots.SlotOf(5), 0);
    CHECK_EQ(slots.SlotOf(6), 1);
    CHECK_EQ(slots.SlotOf(7), 2);

    update(slots, {7, 5, 6});
    CHECK_EQ(slots.SlotOf(5), 0);
    CHECK_EQ(slots.SlotOf(6), 1);
    CHECK_EQ(slots.SlotOf(7), 2);
}

static void testAFifthDeviceIsIgnoredAndLookedAtAgain() {
    PadSlots slots;
    update(slots, {1, 2, 3, 4, 5});
    CHECK_EQ(slots.Count(), 4);
    CHECK_EQ(slots.SlotOf(5), -1);
    CHECK_EQ(slots.Mask(), 0b1111u);

    // Nobody moved when the fifth arrived, and it is looked at again once a slot frees.
    CHECK_EQ(slots.SlotOf(1), 0);
    CHECK_EQ(slots.SlotOf(4), 3);
    update(slots, {1, 3, 4, 5});
    CHECK_MSG(slots.SlotOf(5) == 1, "the waiting device takes the slot that freed");
    CHECK_EQ(slots.SlotOf(3), 2);
}

static void testAReturningPadTakesItsOwnSlotIfItIsFree() {
    PadSlots slots;
    update(slots, {20, 21, 22});
    update(slots, {22});                // players 1 and 2 put their pads down
    CHECK_EQ(slots.SlotOf(22), 2);

    update(slots, {22, 21});            // the second comes back first
    CHECK_MSG(slots.SlotOf(21) == 1, "it is player 2 again, not whoever the lowest free slot is");
    update(slots, {22, 21, 20});
    CHECK_EQ(slots.SlotOf(20), 0);
}

static void testALateReturnerDoesNotTakeASlotThatMovedOn() {
    PadSlots slots;
    update(slots, {30, 31});
    update(slots, {31});                // 30 leaves
    update(slots, {31, 32});            // a stranger takes slot 0
    CHECK_EQ(slots.SlotOf(32), 0);
    update(slots, {31, 32, 30});        // 30 comes back: its slot is taken
    CHECK_EQ(slots.SlotOf(32), 0);
    CHECK_EQ(slots.SlotOf(31), 1);
    CHECK_MSG(slots.SlotOf(30) == 2, "it takes the lowest free slot and does not evict anyone");
}

static void testARememberedSlotBeatsListOrderForANewcomer() {
    // Two newcomers in one scan: the one whose old slot is free gets it, whichever the list names first.
    PadSlots slots;
    update(slots, {40, 41, 42});
    update(slots, {});
    update(slots, {41, 40, 42});
    CHECK_EQ(slots.SlotOf(40), 0);
    CHECK_EQ(slots.SlotOf(41), 1);
    CHECK_EQ(slots.SlotOf(42), 2);
}

static void testDuplicatesAndNegativeIdsAreIgnored() {
    PadSlots slots;
    update(slots, {-1, 9, 9, -5, 9});
    CHECK_EQ(slots.Count(), 1);
    CHECK_EQ(slots.SlotOf(9), 0);
    CHECK_EQ(slots.SlotOf(-1), -1);
    CHECK_EQ(slots.IdAt(-1), -1);
    CHECK_EQ(slots.IdAt(Pad::kMaxPads), -1);

    slots.Update(nullptr, 3);          // a null list is an empty one
    CHECK_EQ(slots.Count(), 0);
    update(slots, {9});
    CHECK_EQ(slots.Count(), 1);
    const int one = 9;
    slots.Update(&one, -2);            // and so is a negative count
    CHECK_EQ(slots.Count(), 0);
}

static void testTheMemoryIsBoundedAndForgetsTheOldestFirst() {
    // Fourteen strangers fill the sixteen entries with 100 and 101: both are still remembered.
    {
        PadSlots slots;
        update(slots, {100, 101});       // slots 0 and 1
        update(slots, {});
        for (int i = 0; i < PadSlots::kRemembered - 2; ++i) {
            update(slots, {200 + i});
            update(slots, {});
        }
        update(slots, {101, 100});
        CHECK_MSG(slots.SlotOf(100) == 0 && slots.SlotOf(101) == 1, "still remembered: the table is not full yet");
    }
    // Sixteen strangers overwrite the oldest first, and 100 and 101 were the oldest.
    {
        PadSlots slots;
        update(slots, {100, 101});
        update(slots, {});
        for (int i = 0; i < PadSlots::kRemembered; ++i) {
            update(slots, {200 + i});
            update(slots, {});
        }
        update(slots, {101, 100});
        // Forgotten, so they are strangers: the lowest free slots in list order, which is the other way round.
        CHECK_EQ(slots.SlotOf(101), 0);
        CHECK_EQ(slots.SlotOf(100), 1);
    }
}

static void testTheSameSequenceGivesTheSameSlotsEveryTime() {
    const std::vector<std::vector<int>> script = {{1}, {1, 2}, {2}, {2, 3, 4}, {}, {4, 3, 2, 1}, {3, 1}, {1, 3, 9, 8, 7}};
    PadSlots a, b;
    for (const auto& step : script) {
        update(a, step);
        update(b, step);
        for (int slot = 0; slot < Pad::kMaxPads; ++slot) CHECK_EQ(a.IdAt(slot), b.IdAt(slot));
        CHECK_EQ(a.Mask(), b.Mask());
    }
}

static void testAHiddenRunListsNoPadAtAnyDoor() {
    Input::IgnoreLiveDevices(true);
    CHECK_EQ(Gamepads::Count(), 0);
    CHECK_EQ(Gamepads::SlotMask(), 0u);
    GamepadState state;
    Gamepads::GamepadInfo info;
    CHECK(!Gamepads::Get(0, state));
    for (int slot = -1; slot <= Gamepads::kMaxGamepads; ++slot) CHECK(!Gamepads::GetSlot(slot, state, &info));
    Input::IgnoreLiveDevices(false);

    // An out-of-range slot is never a pad, hidden or not.
    CHECK(!Gamepads::GetSlot(-1, state));
    CHECK(!Gamepads::GetSlot(Gamepads::kMaxGamepads, state));
}

static void runTests() {
    testTheSlotsAreTheSizeTheSnapshotAndTheListShare();
    testTwoPadsTakeSlotsZeroAndOneInOrder();
    testUnpluggingTheFirstPadLeavesTheSecondWhereItWasAndTheNextTakesTheFreeSlot();
    testListingOrderDoesNotReshuffleAPresentDevice();
    testAFifthDeviceIsIgnoredAndLookedAtAgain();
    testAReturningPadTakesItsOwnSlotIfItIsFree();
    testALateReturnerDoesNotTakeASlotThatMovedOn();
    testARememberedSlotBeatsListOrderForANewcomer();
    testDuplicatesAndNegativeIdsAreIgnored();
    testTheMemoryIsBoundedAndForgetsTheOldestFirst();
    testTheSameSequenceGivesTheSameSlotsEveryTime();
    testAHiddenRunListsNoPadAtAnyDoor();
}

TEST_MAIN("test_pads", 119)
