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
//
// Stage E adds the OUTPUT side: PadRumble, the policy that decides which pad is asked to shake, how hard and until when, on an injected clock
// (so a request lasts exactly its seconds and no device or wall time is involved); Input::Rumble, Vibrate and the pump (what is dropped, what
// reaches a motor, what a lost window focus does); and the determinism claim they exist for: a script that rumbles hashes the same live as
// replayed on a machine with no pad. No motor is driven here. The real ones (XInput, Android's vibrator) are the owner's, in the local handoff.

#include "TestHarness.hpp"
#include "core/Input.hpp"
#include "core/PadRumble.hpp"
#include "core/Components.hpp"
#include "core/PadSlots.hpp"
#include "core/PlayMode.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptPluginApi.h"
#include "core/ScriptRegistry.hpp"
#include "core/StateHash.hpp"
#include "platform/Gamepads.hpp"

#include <entt/entt.hpp>

#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>
#include <type_traits>
#include <utility>
#include <vector>

using namespace Supersonic;

namespace {

void update(PadSlots& slots, std::vector<int> present) {
    slots.Update(present.data(), static_cast<int>(present.size()));
}

// One Advance, with the commands it wrote.
struct Step {
    uint32_t changed{0};
    RumbleCommand command[Pad::kMaxPads];
};

Step advance(PadRumble& rumble, double now, bool focused = true, uint32_t allowed = 0b1111u) {
    Step step;
    step.changed = rumble.Advance(now, focused, allowed, step.command);
    return step;
}

// The same through Input, which reads who can rumble from the snapshot and whether the window has focus.
Step inputAdvance(double now) {
    Step step;
    step.changed = Input::AdvanceRumble(now, step.command);
    return step;
}

// A snapshot with pad slots 0 and 1 present, 0 able to rumble and 1 not, 2 present and able, 3 empty.
RawInputState padsSnapshot() {
    RawInputState state;
    state.pads[0].connected = true;
    state.pads[0].canRumble = true;
    state.pads[0].deviceId = 10;
    state.pads[1].connected = true;
    state.pads[1].canRumble = false;
    state.pads[1].deviceId = 11;
    state.pads[2].connected = true;
    state.pads[2].canRumble = true;
    state.pads[2].deviceId = 12;
    return state;
}

// Every slot empty, focus on, nothing ignored, and one advance so no earlier test's commands or "sent" memory survive.
void freshInput() {
    Input::IgnoreLiveDevices(false);
    Input::EndReplayedTick();
    Input::SetWindowFocused(true);
    Input::Update(RawInputState{});
    Input::StopRumble(-1);
    float seconds = 0.0f, strength = 0.0f;
    while (Input::TakeVibrate(seconds, strength)) {}
    inputAdvance(1000.0);
}

struct Recorded {
    int motorCalls{0};
    int vibrateCalls{0};
    int lastSlot{-1};
    float lastLow{-1.0f};
    float lastHigh{-1.0f};
    float lastSeconds{-1.0f};
    float lastStrength{-1.0f};
    bool takes{true};
};
Recorded g_recorded;

bool recordMotors(int slot, float low, float high) {
    ++g_recorded.motorCalls;
    g_recorded.lastSlot = slot;
    g_recorded.lastLow = low;
    g_recorded.lastHigh = high;
    return g_recorded.takes;
}

void recordVibrate(float seconds, float strength) {
    ++g_recorded.vibrateCalls;
    g_recorded.lastSeconds = seconds;
    g_recorded.lastStrength = strength;
}

// A plugin-origin script that rumbles pad 0, vibrates, and writes what padConnected says about slots 0 and 1 into its own position: the
// one thing in it a hash can see. Registered by name the way test_scripts.cpp registers its SceneSwitcher.
void rumblingScript(SupersonicScriptContext* ctx) {
    const SupersonicScriptInput* input = ctx->input;
    input->rumble(input->opaque, 0, 1.0f, 0.5f, 0.5f);
    input->vibrate(input->opaque, 0.5f, 1.0f);
    ctx->position[0] = static_cast<float>(input->padConnected(input->opaque, 0));
    ctx->position[1] = static_cast<float>(input->padConnected(input->opaque, 1));
    ctx->position[2] = static_cast<float>(input->padConnected(input->opaque, 2)) + 10.0f * static_cast<float>(input->padConnected(input->opaque, 7));
}

entt::entity makeScripted(entt::registry& registry) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    ScriptComponent& script = registry.emplace<ScriptComponent>(entity);
    script.scriptName = "RumblingProbe";
    script.isEnabled = true;
    return entity;
}

bool sameTick(const Input::TickInput& a, const Input::TickInput& b) {
    return a.down == b.down && a.pressed == b.pressed && a.released == b.released && a.axes == b.axes &&
           a.mouseDelta == b.mouseDelta && a.padMask == b.padMask;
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

static void testAPadThatComesAndGoesDoesNotCrowdTheOthersOutOfTheMemory() {
    // 101 took slot 1 once. A pad that is plugged in and out again and again is ONE entry of the sixteen, however often it returns: if each return took a
    // new entry, twenty of them would push 101 out, and 101 would come back as a stranger to the lowest free slot.
    PadSlots slots;
    update(slots, {100, 101});
    update(slots, {});
    for (int i = 0; i < 2 * PadSlots::kRemembered; ++i) {
        update(slots, {100});
        update(slots, {});
    }
    update(slots, {101});
    CHECK_EQ(slots.SlotOf(101), 1);
}

static void testAPadThatTookAnotherSlotIsRememberedAtTheNewOne() {
    // 10 had slot 0; 20 took slot 0 while it was away; back, 10 has to take slot 1. From then on slot 1 is where 10 belongs: when both go and both return,
    // in the order 10 then 20, 10 is not handed slot 0 because that is where its memory was before.
    PadSlots slots;
    update(slots, {10});
    update(slots, {});
    update(slots, {20});
    update(slots, {20, 10});
    CHECK_MSG(slots.SlotOf(20) == 0 && slots.SlotOf(10) == 1, "10 came back to the lowest free slot");
    update(slots, {});
    update(slots, {10, 20});
    CHECK_MSG(slots.SlotOf(10) == 1 && slots.SlotOf(20) == 0, "and its memory of its slot is the new one");
}

static void testAPadThatStaysConnectedKeepsItsSlotWhateverTheMemoryHolds() {
    // The slot of a pad that is still connected is not a matter of memory: twenty strangers pass through slot 2 and push every remembered slot out of the
    // sixteen, and the two pads that stayed are listed in the other order. A device that was no longer "present" would be freed and handed the lowest free slot.
    PadSlots slots;
    update(slots, {1, 2});               // 1 at slot 0, 2 at slot 1
    for (int i = 0; i < 2 * PadSlots::kRemembered; ++i) {
        update(slots, {1, 2, 300 + i});
        CHECK_EQ(slots.SlotOf(300 + i), 2);
        update(slots, {1, 2});
    }
    update(slots, {2, 1});
    CHECK_MSG(slots.SlotOf(1) == 0 && slots.SlotOf(2) == 1, "connected pads do not move because they were listed in another order");
}

static void testAPadThatGetsNoSlotTakesNoPlaceInTheMemory() {
    // A fifth pad has no slot to be remembered at, and must not cost an entry of the sixteen either: one that did would push out a pad that WAS remembered, which
    // then comes back as a stranger. The sequence is the shortest of a search over random ones (and the fifth in its third step is 7, which is refused there and
    // then has a slot, the one its memory should still hold, in the fourth).
    PadSlots slots;
    update(slots, {4, 5, 7, 17, 2});
    update(slots, {6, 13, 14, 12});
    update(slots, {10, 20, 11, 7, 14});
    CHECK_MSG(slots.IdAt(0) == 10 && slots.IdAt(1) == 20 && slots.IdAt(2) == 14 && slots.IdAt(3) == 11, "the fifth, 7, is the one without a slot");
    update(slots, {22, 7, 21, 16, 23});
    CHECK_MSG(slots.IdAt(0) == 22 && slots.IdAt(1) == 21 && slots.IdAt(2) == 7 && slots.IdAt(3) == 16, "and the memory of the others was not crowded by it");
}

// --- Identities of same-model pads (S12 review): the scan's id for PadSlots, with no device -----------------------------

// What the desktop scan does, minus GLFW: the GUID of each joystick id (null for none) through PadIdentities, the present identities in id order through
// PadSlots, and the slot each joystick id ends up in.
struct IdentityRig {
    PadIdentities identities;
    PadSlots slots;
    int identityOfId[PadIdentities::kMaxDevices];

    void scan(std::vector<std::pair<int, const char*>> present) {
        const char* guids[PadIdentities::kMaxDevices] = {};
        for (const auto& [id, guid] : present) guids[id] = guid;
        identities.Update(guids, identityOfId);
        std::vector<int> keys;
        for (int id = 0; id < PadIdentities::kMaxDevices; ++id) {
            if (identityOfId[id] >= 0) keys.push_back(identityOfId[id]);
        }
        slots.Update(keys.data(), static_cast<int>(keys.size()));
    }
    int slotOfId(int id) const { return identityOfId[id] < 0 ? -1 : slots.SlotOf(identityOfId[id]); }
};

// The GUID every XInput pad reports on Windows: the model, not the unit.
constexpr const char* kXbox = "78696e707574010000000000000000000000000000000000";
constexpr const char* kOther = "030000005e040000ea02000000007200";

static void testTwoPadsOfOneModelKeepTheirSlotsWhenTheFirstIsUnplugged() {
    IdentityRig rig;
    rig.scan({{0, kXbox}, {1, kXbox}});
    CHECK_MSG(rig.slotOfId(0) == 0 && rig.slotOfId(1) == 1, "two pads of one model take slots 0 and 1");
    // Player 1 puts the pad down: player 2's, still joystick 1, is still player 2 and slot 0 is free.
    rig.scan({{1, kXbox}});
    CHECK_EQ(rig.slotOfId(1), 1);
    CHECK_EQ(rig.slots.IdAt(0), -1);
    CHECK_EQ(rig.slots.Mask(), 0b0010u);
}

static void testThreePadsOfOneModelKeepTheirSlotsWhenTheFirstLeavesAndComesBack() {
    IdentityRig rig;
    rig.scan({{0, kXbox}, {1, kXbox}, {2, kXbox}});
    rig.scan({{1, kXbox}, {2, kXbox}});
    CHECK_MSG(rig.slotOfId(1) == 1 && rig.slotOfId(2) == 2, "the survivors did not move (they were renumbered when the first left)");
    // The first returns: GLFW lists it under the lowest free id, which is 0 again, and it is player 1 again, and the others still did not move.
    rig.scan({{0, kXbox}, {1, kXbox}, {2, kXbox}});
    CHECK_MSG(rig.slotOfId(0) == 0 && rig.slotOfId(1) == 1 && rig.slotOfId(2) == 2, "and the first took its own slot back");
}

static void testAMiddlePadOfOneModelLeavingMovesNobody() {
    IdentityRig rig;
    rig.scan({{0, kXbox}, {1, kXbox}, {2, kXbox}});
    rig.scan({{0, kXbox}, {2, kXbox}});
    CHECK_MSG(rig.slotOfId(0) == 0 && rig.slotOfId(2) == 2, "the pad after the one that left kept its slot");
    CHECK_EQ(rig.slots.IdAt(1), -1);
}

static void testANewPadOfAModelAlreadyHereDoesNotRenumberTheOnesThatAreHere() {
    IdentityRig rig;
    rig.scan({{3, kXbox}, {5, kXbox}});
    const int a = rig.identityOfId[3];
    const int b = rig.identityOfId[5];
    // A third pad of the model is listed under a LOWER id than both. If identities followed the order of the list it would be the first of its model and push
    // the others down one.
    rig.scan({{1, kXbox}, {3, kXbox}, {5, kXbox}});
    CHECK_MSG(rig.identityOfId[3] == a && rig.identityOfId[5] == b, "the two that were here are the same devices as before");
    CHECK_MSG(rig.slotOfId(3) == 0 && rig.slotOfId(5) == 1 && rig.slotOfId(1) == 2, "and the newcomer took the next free slot");
}

static void testPadsOfOtherModelsNeverShareAnIdentityAndAReturningOneComesBackOnAnyJoystickId() {
    IdentityRig rig;
    rig.scan({{0, kXbox}, {1, kOther}});
    CHECK_MSG(rig.identityOfId[0] != rig.identityOfId[1], "two models, two identities");
    CHECK_MSG(rig.slotOfId(0) == 0 && rig.slotOfId(1) == 1, "slots in order");
    rig.scan({{1, kOther}});
    // The Xbox pad returns under another joystick id (the low ones are taken in the meantime): it is the same model and the first of it, so slot 0 is its own.
    rig.scan({{1, kOther}, {7, kXbox}});
    CHECK_EQ(rig.slotOfId(7), 0);
    CHECK_EQ(rig.slotOfId(1), 1);
}

static void testADeviceThatChangesModelUnderTheSameIdIsANewDevice() {
    IdentityRig rig;
    rig.scan({{0, kXbox}});
    const int before = rig.identityOfId[0];
    rig.scan({{0, kOther}});
    CHECK_MSG(rig.identityOfId[0] != before, "another model in the same id is another device");
    CHECK_EQ(rig.slotOfId(0), 0);
}

// The mutation pass of the review: an identity that depended on which OTHER models were plugged in (an ordinal counted against every model, not its own) or on the
// joystick id (an ordinal that started at the id) gave a returning pad a different identity from the one PadSlots remembered, and the pad lost its slot.
static void testAReturningPadKeepsItsSlotWhateverElseIsPluggedInAndWhateverIdItComesBackOn() {
    IdentityRig rig;
    rig.scan({{0, kXbox}});
    rig.scan({{0, kXbox}, {1, kOther}});
    CHECK_MSG(rig.slotOfId(0) == 0 && rig.slotOfId(1) == 1, "two models, two slots");
    const int other = rig.identityOfId[1];
    // Both go; the second returns ALONE and under another joystick id. It is the first of its own model whatever else was or is plugged in.
    rig.scan({});
    rig.scan({{5, kOther}});
    CHECK_MSG(rig.identityOfId[5] == other, "the first pad of a model has the same identity whatever else is plugged in and whichever id it comes back on");
    CHECK_MSG(rig.slotOfId(5) == 1, "so it takes its own slot back, and not the lowest free one");
    // The same through a third model plugged in first, and a return under yet another id.
    rig.scan({{5, kOther}, {2, kXbox}});
    CHECK_EQ(rig.slotOfId(2), 0);
    rig.scan({{11, kOther}});
    CHECK_MSG(rig.identityOfId[11] == other && rig.slotOfId(11) == 1, "and again");
}

static void testIdentitiesArePositiveAndAbsentIdsAreMinusOne() {
    IdentityRig rig;
    rig.scan({{2, kXbox}, {9, kXbox}, {15, kOther}});
    for (int id = 0; id < PadIdentities::kMaxDevices; ++id) {
        const bool here = id == 2 || id == 9 || id == 15;
        CHECK_MSG(here ? rig.identityOfId[id] > 0 : rig.identityOfId[id] == -1, "positive where a pad is, -1 where none");
    }
}

static void testTheSameScansGiveTheSameIdentitiesEveryTime() {
    const std::vector<std::vector<std::pair<int, const char*>>> script = {
        {{0, kXbox}}, {{0, kXbox}, {1, kXbox}}, {{1, kXbox}}, {{1, kXbox}, {4, kOther}}, {{4, kOther}}, {}, {{2, kXbox}, {3, kXbox}}};
    IdentityRig a;
    IdentityRig b;
    for (const auto& scan : script) {
        a.scan(scan);
        b.scan(scan);
        for (int id = 0; id < PadIdentities::kMaxDevices; ++id) CHECK_EQ(a.identityOfId[id], b.identityOfId[id]);
        CHECK_EQ(a.slots.Mask(), b.slots.Mask());
    }
}

// --- Every backend says whether a pad can shake (S12 review) -------------------------------------------------------------------

static std::string readSource(const char* path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

static void testEveryBackendThatFillsAPadSaysWhetherItCanShake() {
    // The desktop backend set RawPadState::canRumble; the Android and iOS backends were written without it, and since Input::PadCanRumble needs it, every request for
    // a mobile pad was dropped without a word (Android::SetPadMotors and IOS::SetPadMotors could not be reached). The mobile code is not built here, so the guard is
    // the one thing a suite can say about it: each backend's fill assigns the field, and says what a pad's own motor is.
    struct Backend {
        const char* path;
        const char* assigns;
    };
    const Backend backends[] = {
        {"src/platform/Gamepads.cpp", "out.canRumble = slotCanRumble(slot);"},
        {"src/platform/android/AndroidApp.cpp", "out.canRumble = entry.canRumble;"},
        {"src/platform/ios/IOSApp.mm", "out.canRumble = PadHasHaptics(slot);"},
    };
    for (const Backend& backend : backends) {
        const std::string source = readSource(backend.path);
        CHECK_MSG(!source.empty(), backend.path);
        CHECK_MSG(source.find(backend.assigns) != std::string::npos, std::string(backend.path) + " never sets RawPadState::canRumble: no pad of it can shake");
    }
    // And the slot view the editor's panel reads says it too.
    CHECK(readSource("src/platform/android/AndroidApp.cpp").find("info->rumble = ") != std::string::npos);
    CHECK(readSource("src/platform/ios/IOSApp.mm").find("info->rumble = PadHasHaptics(slot);") != std::string::npos);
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


// --- Rumble (S12 stage E) ------------------------------------------------------------------------------------------

static void testARequestLastsExactlyItsSecondsAndOnlyChangesAreReported() {
    PadRumble rumble;
    CHECK(!rumble.Active(0));
    CHECK_EQ(advance(rumble, 10.0).changed, 0u);               // nothing asked, nothing reported

    rumble.Request(0, 0.5f, 0.25f, 1.0f);
    CHECK(rumble.Active(0));                                    // pending counts
    Step first = advance(rumble, 10.0);                         // the countdown starts here
    CHECK_EQ(first.changed, 0b1u);
    CHECK_EQ(first.command[0].low, 0.5f);
    CHECK_EQ(first.command[0].high, 0.25f);
    CHECK(rumble.LastSent(0) == (RumbleCommand{0.5f, 0.25f}));

    CHECK_EQ(advance(rumble, 10.5).changed, 0u);                // the same command is not sent again
    CHECK_EQ(advance(rumble, 10.75).changed, 0u);
    CHECK(rumble.Active(0));

    Step last = advance(rumble, 11.0);                          // 1.0 s have gone by: one zero command
    CHECK_EQ(last.changed, 0b1u);
    CHECK(last.command[0].IsStop());
    CHECK(!rumble.Active(0));
    CHECK(rumble.LastSent(0).IsStop());
    CHECK_EQ(advance(rumble, 11.25).changed, 0u);               // and nothing after it
    CHECK_EQ(advance(rumble, 20.0).changed, 0u);
}

static void testTheCountdownStartsAtTheFirstAdvanceNotAtTheRequest() {
    PadRumble rumble;
    advance(rumble, 5.0);
    rumble.Request(1, 1.0f, 1.0f, 0.5f);                        // made "at" 5.0, but nobody advanced until 100
    Step first = advance(rumble, 100.0);
    CHECK_EQ(first.changed, 0b10u);                              // it was not already over
    CHECK_EQ(advance(rumble, 100.25).changed, 0u);
    CHECK_EQ(advance(rumble, 100.5).changed, 0b10u);            // exactly its seconds after that first advance
}

static void testASecondRequestReplacesTheFirstAndStartsOver() {
    PadRumble rumble;
    rumble.Request(0, 1.0f, 0.0f, 1.0f);
    advance(rumble, 0.0);
    advance(rumble, 0.75);
    rumble.Request(0, 0.25f, 0.5f, 1.0f);
    Step again = advance(rumble, 1.0);                           // the new command, at once
    CHECK_EQ(again.changed, 0b1u);
    CHECK_EQ(again.command[0].low, 0.25f);
    CHECK_EQ(again.command[0].high, 0.5f);
    CHECK_EQ(advance(rumble, 1.75).changed, 0u);                 // 0.75 into the new one: the old one's second is not the limit
    CHECK_EQ(advance(rumble, 2.0).changed, 0b1u);                // a full second after the replacing advance
}

static void testTwoSlotsAreIndependent() {
    PadRumble rumble;
    rumble.Request(0, 1.0f, 1.0f, 0.5f);
    rumble.Request(2, 0.5f, 0.5f, 1.0f);
    Step both = advance(rumble, 0.0);
    CHECK_EQ(both.changed, 0b101u);
    Step zero = advance(rumble, 0.5);
    CHECK_EQ(zero.changed, 0b1u);                                // slot 0 only
    CHECK(zero.command[0].IsStop());
    CHECK(rumble.Active(2));
    CHECK_EQ(advance(rumble, 1.0).changed, 0b100u);
}

static void testBadRequestsAreDroppedAndTheEarlierOneStands() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    PadRumble rumble;
    rumble.Request(0, 0.5f, 0.5f, 1.0f);
    rumble.Request(0, nan, 0.5f, 1.0f);
    rumble.Request(0, 0.5f, nan, 1.0f);
    rumble.Request(0, 0.5f, 0.5f, nan);
    rumble.Request(0, inf, 0.5f, 1.0f);
    rumble.Request(0, 0.5f, 0.5f, inf);
    rumble.Request(0, 0.9f, 0.9f, 0.0f);
    rumble.Request(0, 0.9f, 0.9f, -1.0f);
    rumble.Request(-1, 0.9f, 0.9f, 1.0f);
    rumble.Request(Pad::kMaxPads, 0.9f, 0.9f, 1.0f);
    Step step = advance(rumble, 0.0);
    CHECK_EQ(step.changed, 0b1u);                                // only the first, and unchanged by the rest
    CHECK_EQ(step.command[0].low, 0.5f);
    CHECK_EQ(step.command[0].high, 0.5f);
    CHECK(!rumble.Active(1));
    CHECK(!rumble.Active(-1));
    CHECK(!rumble.Active(Pad::kMaxPads));
    CHECK(rumble.LastSent(-1).IsStop());
    CHECK(rumble.LastSent(Pad::kMaxPads).IsStop());
    // The earlier request stands with its own length too (a second): the dropped ones left no seconds of theirs behind (a NaN or an infinite length would have been ten or none),
    // and the slot that is not one touched no other state (a request for slot 4 would be written over the clock and the phone's pending vibrate).
    float seconds = 0.0f, strength = 0.0f;
    CHECK_MSG(!rumble.TakeVibrate(seconds, strength), "a request for a pad that does not exist asks nothing of the phone");
    Step later = advance(rumble, 1.0);
    CHECK_MSG(later.changed == 0b1u && later.command[0].IsStop(), "it ran its one second and stopped");

    // The same with the clock already running: a request for the slot after the last would be written over the member that follows the array, which is the clock
    // (on the layouts where it does), and the countdown of the request that stands would be measured from a clock of about zero and end at once. The probe is
    // layout dependent: where that member is another one the request for slot 4 is dropped by the same guard and nothing here can tell, and slot -1 writes before
    // the object, which only a sanitiser sees.
    PadRumble clocked;
    clocked.Request(0, 0.5f, 0.5f, 1.0f);
    advance(clocked, 100.0);
    clocked.Request(Pad::kMaxPads, 0.9f, 0.9f, 1.0f);
    CHECK_MSG(advance(clocked, 100.5).changed == 0u, "half a second of its second has run, whatever else was asked for");
    CHECK_MSG(advance(clocked, 101.0).changed == 0b1u, "and it ends when its second is up");
}

static void testStrengthsAreHeldToZeroToOneAndALengthToTheMaximum() {
    PadRumble rumble;
    rumble.Request(0, 7.0f, -3.0f, 100.0f);
    Step step = advance(rumble, 0.0);
    CHECK_EQ(step.command[0].low, 1.0f);
    CHECK_EQ(step.command[0].high, 0.0f);
    CHECK_EQ(advance(rumble, PadRumble::kMaxSeconds - 0.5).changed, 0u);   // a hundred seconds is ten
    CHECK_EQ(advance(rumble, PadRumble::kMaxSeconds).changed, 0b1u);
    CHECK_EQ(PadRumble::kMaxSeconds, 10.0f);

    // The other way round: the light motor is held to 1 and the heavy one to 0 (the mutation pass found only the heavy motor's bound held).
    PadRumble other;
    other.Request(1, -2.0f, 9.0f, 1.0f);
    const Step second = advance(other, 0.0);
    CHECK_EQ(second.command[1].low, 0.0f);
    CHECK_EQ(second.command[1].high, 1.0f);
}

static void testNoStrengthIsAStopOfThatSlot() {
    PadRumble rumble;
    rumble.Request(0, 1.0f, 1.0f, 5.0f);
    rumble.Request(1, 1.0f, 1.0f, 5.0f);
    advance(rumble, 0.0);
    rumble.Request(0, 0.0f, 0.0f, 5.0f);                         // "rumble 0": the game means stop
    Step step = advance(rumble, 0.25);
    CHECK_EQ(step.changed, 0b1u);
    CHECK(step.command[0].IsStop());
    CHECK(rumble.Active(1));
    // A strength that clamps to nothing is nothing too.
    rumble.Request(1, -1.0f, -2.0f, 5.0f);
    CHECK_EQ(advance(rumble, 0.5).changed, 0b10u);
}

static void testAStopForASlotNeverCommandedSendsNothingAndAStopForACommandedOneSendsOneZero() {
    PadRumble rumble;
    rumble.Stop(0);
    rumble.Stop(-1);
    CHECK_EQ(advance(rumble, 0.0).changed, 0u);                  // a run that never rumbled cancels nobody's vibration
    CHECK_EQ(advance(rumble, 1.0).changed, 0u);

    rumble.Request(3, 0.5f, 0.5f, 5.0f);
    advance(rumble, 1.0);
    rumble.Stop(2);                                               // the wrong slot
    CHECK_EQ(advance(rumble, 1.25).changed, 0u);
    CHECK(rumble.Active(3));
    rumble.Stop(3);
    Step stop = advance(rumble, 1.5);
    CHECK_EQ(stop.changed, 0b1000u);
    CHECK(stop.command[3].IsStop());
    CHECK_EQ(advance(rumble, 1.75).changed, 0u);                 // exactly one

    // A request stopped before any advance saw it was never commanded: nothing to cancel.
    rumble.Request(0, 1.0f, 1.0f, 5.0f);
    rumble.Stop(0);
    CHECK_EQ(advance(rumble, 2.0).changed, 0u);
}

static void testStopOfEverySlotAndOutOfRangeStops() {
    PadRumble rumble;
    for (int slot = 0; slot < Pad::kMaxPads; ++slot) rumble.Request(slot, 0.5f, 0.5f, 5.0f);
    CHECK_EQ(advance(rumble, 0.0).changed, 0b1111u);
    rumble.Stop(-2);                                              // not a slot and not "all"
    rumble.Stop(Pad::kMaxPads);
    CHECK_EQ(advance(rumble, 0.25).changed, 0u);
    for (int slot = 0; slot < Pad::kMaxPads; ++slot) CHECK(rumble.Active(slot));
    rumble.Stop();                                                // the default is every slot
    Step all = advance(rumble, 0.5);
    CHECK_EQ(all.changed, 0b1111u);
    for (int slot = 0; slot < Pad::kMaxPads; ++slot) CHECK(all.command[slot].IsStop());
}

static void testLosingFocusZeroesCommandedSlotsAndTheRemainderResumes() {
    PadRumble rumble;
    rumble.Request(0, 0.5f, 0.5f, 1.0f);
    advance(rumble, 0.0);
    CHECK_EQ(advance(rumble, 0.5).changed, 0u);                  // half of it has run
    Step lost = advance(rumble, 5.0, false);                     // focus gone: the pad is told to stop
    CHECK_EQ(lost.changed, 0b1u);
    CHECK(lost.command[0].IsStop());
    CHECK(rumble.Active(0));                                      // the request is still there
    CHECK_EQ(advance(rumble, 9.0, false).changed, 0u);           // and nothing more is sent while away
    CHECK_EQ(advance(rumble, 100.0, false).changed, 0u);         // however long: the time away does not count
    Step back = advance(rumble, 100.25, true);                   // refocus: the same command resumes
    CHECK_EQ(back.changed, 0b1u);
    CHECK_EQ(back.command[0].low, 0.5f);
    CHECK_EQ(advance(rumble, 100.5).changed, 0b1u);              // 0.25 + 0.25 more used the other half second
    CHECK(!rumble.Active(0));
}

static void testALostFocusSendsNothingToASlotThatWasNeverCommanded() {
    PadRumble rumble;
    CHECK_EQ(advance(rumble, 0.0, false).changed, 0u);
    rumble.Request(0, 1.0f, 1.0f, 1.0f);
    CHECK_EQ(advance(rumble, 1.0, false).changed, 0u);           // asked, and focus was never there: nothing was sent, nothing to stop
    CHECK_EQ(advance(rumble, 1.5, true).changed, 0b1u);
}

static void testASlotThatCannotShakeLosesItsRequestAndItIsNotCarriedToTheNextPad() {
    PadRumble rumble;
    rumble.Request(1, 1.0f, 1.0f, 5.0f);
    CHECK_EQ(advance(rumble, 0.0, true, 0b0101u).changed, 0u);   // slot 1 is not allowed: no command to a device that is not there
    CHECK(!rumble.Active(1));                                      // the request went with the pad
    CHECK_EQ(advance(rumble, 0.25, true, 0b1111u).changed, 0u);  // and a pad plugged in later does not get it
    // A commanded slot whose pad goes: nothing to tell, and its memory goes too, so the next pad starts from nothing.
    rumble.Request(0, 0.5f, 0.5f, 5.0f);
    CHECK_EQ(advance(rumble, 0.5, true, 0b1111u).changed, 0b1u);
    CHECK_EQ(advance(rumble, 0.75, true, 0b1110u).changed, 0u);
    CHECK(rumble.LastSent(0).IsStop());
    CHECK(!rumble.Active(0));
    rumble.Request(0, 0.5f, 0.5f, 5.0f);
    CHECK_EQ(advance(rumble, 1.0, true, 0b1111u).changed, 0b1u); // the new pad is told, as the first command
}

static void testAClockThatStepsBackCostsNothing() {
    PadRumble rumble;
    rumble.Request(0, 1.0f, 1.0f, 1.0f);
    advance(rumble, 100.0);
    advance(rumble, 100.5);
    CHECK_EQ(advance(rumble, 50.0).changed, 0u);                 // the clock went back: no time passed
    CHECK_EQ(advance(rumble, 50.25).changed, 0u);                // and it counts from there
    CHECK_EQ(advance(rumble, 50.5).changed, 0b1u);               // 0.5 + 0 + 0.25 + 0.25 = 1.0
}

static void testVibrateKeepsTheNewestRequestAndHandsItOverOnce() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    PadRumble rumble;
    float seconds = -1.0f, strength = -1.0f;
    CHECK(!rumble.TakeVibrate(seconds, strength));
    CHECK_EQ(seconds, -1.0f);                                      // untouched when there is none

    rumble.RequestVibrate(0.5f, 0.25f);
    rumble.RequestVibrate(2.0f, 0.75f);
    CHECK(rumble.TakeVibrate(seconds, strength));
    CHECK_EQ(seconds, 2.0f);
    CHECK_EQ(strength, 0.75f);
    CHECK(!rumble.TakeVibrate(seconds, strength));                 // once

    rumble.RequestVibrate(nan, 0.5f);
    rumble.RequestVibrate(1.0f, nan);
    rumble.RequestVibrate(0.0f, 0.5f);
    rumble.RequestVibrate(-1.0f, 0.5f);
    CHECK(!rumble.TakeVibrate(seconds, strength));

    rumble.RequestVibrate(100.0f, 9.0f);                          // held to the maximum length and to 1
    CHECK(rumble.TakeVibrate(seconds, strength));
    CHECK_EQ(seconds, PadRumble::kMaxSeconds);
    CHECK_EQ(strength, 1.0f);

    rumble.RequestVibrate(1.0f, 0.5f);
    rumble.RequestVibrate(1.0f, 0.0f);                            // no strength takes the pending one away
    CHECK(!rumble.TakeVibrate(seconds, strength));
}

static void testARefusedCommandIsReportedAgainAFewTimesAndThenGivenUp() {
    PadRumble rumble;
    rumble.Request(0, 0.5f, 0.25f, 5.0f);
    double now = 0.0;
    int asked = 0;
    for (int i = 0; i < 20; ++i, now += 0.25) {
        const Step step = advance(rumble, now);
        if (step.changed & 1u) {
            CHECK(step.command[0] == (RumbleCommand{0.5f, 0.25f}));
            ++asked;
            rumble.Refused(0);
            CHECK_MSG(i + 1 >= PadRumble::kMaxAttempts || rumble.LastSent(0).IsStop(), "a refused command is not what the device has: the next advance sends it again");
        }
    }
    CHECK_EQ(asked, PadRumble::kMaxAttempts);                    // the first ask and the retries, and then it is let go

    // A different command is a new thing to ask, with its own attempts.
    rumble.Request(0, 1.0f, 0.0f, 5.0f);
    int asked2 = 0;
    for (int i = 0; i < 20; ++i, now += 0.25) {
        const Step step = advance(rumble, now);
        if (step.changed & 1u) {
            ++asked2;
            if (asked2 < 3) rumble.Refused(0);                    // refused twice, then taken
        }
    }
    CHECK_EQ(asked2, 3);

    // A refused STOP is sent again: the pad must not go on shaking because the one zero was lost.
    PadRumble stopping;
    stopping.Request(1, 1.0f, 1.0f, 5.0f);
    CHECK_EQ(advance(stopping, 0.0).changed, 0b10u);
    stopping.Stop(1);
    Step stop = advance(stopping, 0.25);
    CHECK_EQ(stop.changed, 0b10u);
    CHECK(stop.command[1].IsStop());
    stopping.Refused(1);
    CHECK_MSG(stopping.LastSent(1) == (RumbleCommand{1.0f, 1.0f}), "the pad is still doing what it was told");
    Step again = advance(stopping, 0.5);
    CHECK_MSG(again.changed == 0b10u && again.command[1].IsStop(), "so the stop is asked again");
    CHECK_EQ(advance(stopping, 0.75).changed, 0u);               // taken: said once

    // Refused for a slot that was told nothing, or out of range, changes nothing.
    PadRumble idle;
    idle.Refused(-1);
    idle.Refused(Pad::kMaxPads);
    idle.Refused(2);
    CHECK_EQ(advance(idle, 1.0).changed, 0u);
    idle.Request(2, 0.5f, 0.5f, 1.0f);
    CHECK_EQ(advance(idle, 1.25).changed, 0b100u);
    idle.Refused(3);                                             // another slot's
    CHECK_EQ(advance(idle, 1.5).changed, 0u);
}

static void testAPadThatGoesAndComesBackStartsItsAttemptsOver() {
    PadRumble rumble;
    rumble.Request(0, 0.5f, 0.5f, 60.0f);
    double now = 0.0;
    int asked = 0;
    for (int i = 0; i < 8; ++i, now += 0.25) {
        if (advance(rumble, now).changed & 1u) { ++asked; rumble.Refused(0); }
    }
    CHECK_EQ(asked, PadRumble::kMaxAttempts);
    advance(rumble, now, true, 0b1110u);                          // the pad went
    now += 0.25;
    rumble.Request(0, 0.5f, 0.5f, 60.0f);                         // the same command for whatever is plugged in next
    asked = 0;
    for (int i = 0; i < 8; ++i, now += 0.25) {
        if (advance(rumble, now).changed & 1u) { ++asked; rumble.Refused(0); }
    }
    CHECK_EQ(asked, PadRumble::kMaxAttempts);
}

static void testInputRumbleReachesOnlyAPadThatCanShake() {
    freshInput();
    Input::Update(padsSnapshot());
    CHECK(Input::PadCanRumble(0));
    CHECK(!Input::PadCanRumble(1));                                // connected, and no motor
    CHECK(Input::PadCanRumble(2));
    CHECK(!Input::PadCanRumble(3));                                // empty
    CHECK(!Input::PadCanRumble(-1));
    CHECK(!Input::PadCanRumble(Pad::kMaxPads));

    Input::Rumble(0, 0.5f, 0.25f, 1.0f);
    Input::Rumble(1, 1.0f, 1.0f, 1.0f);                            // cannot
    Input::Rumble(3, 1.0f, 1.0f, 1.0f);                            // nobody there
    Input::Rumble(-1, 1.0f, 1.0f, 1.0f);
    Input::Rumble(Pad::kMaxPads, 1.0f, 1.0f, 1.0f);
    // The dropped ones were dropped AT ONCE, not held for the pump to drop: a pad that arrives (or learns to shake) before the next advance is not given them.
    RawInputState later = padsSnapshot();
    later.pads[1].canRumble = true;
    later.pads[3].connected = true;
    later.pads[3].canRumble = true;
    Input::Update(later);
    Step step = inputAdvance(2000.0);
    CHECK_EQ(step.changed, 0b1u);
    CHECK_EQ(step.command[0].low, 0.5f);
    CHECK_EQ(step.command[0].high, 0.25f);
    CHECK_EQ(inputAdvance(2000.25).changed, 0u);

    Input::StopRumble(-1);
    CHECK_EQ(inputAdvance(2000.5).changed, 0b1u);                   // exactly one zero, for the slot commanded
    freshInput();
}

static void testInputRumbleCountsItsSecondsOnTheFrameClock() {
    freshInput();
    Input::Update(padsSnapshot());
    Input::Rumble(0, 1.0f, 0.0f, 0.5f);
    CHECK_EQ(inputAdvance(3000.0).changed, 0b1u);
    CHECK_EQ(inputAdvance(3000.25).changed, 0u);
    Step end = inputAdvance(3000.5);
    CHECK_EQ(end.changed, 0b1u);
    CHECK(end.command[0].IsStop());
    CHECK_EQ(inputAdvance(3001.0).changed, 0u);
    freshInput();
}

static void testInputDropsRumbleWhileATickIsReplayedAndWhileLiveDevicesAreIgnored() {
    freshInput();
    Input::Update(padsSnapshot());

    // A replayed tick: the request is dropped, silently.
    Input::TickInput recorded{};
    Input::BeginReplayedTick(recorded);
    CHECK(Input::ReplayingTick());
    Input::Rumble(0, 1.0f, 1.0f, 1.0f);
    Input::Vibrate(1.0f, 1.0f);
    Input::EndReplayedTick();
    CHECK_EQ(inputAdvance(4000.0).changed, 0u);
    float seconds = 0.0f, strength = 0.0f;
    CHECK(!Input::TakeVibrate(seconds, strength));

    // A hidden run: dropped, and nothing is said to be able to rumble. The snapshot still holds the pads here (no Update
    // between), so it is the flag that drops the request and answers the query, and not an empty slot.
    CHECK(Input::PadCanRumble(0));
    Input::IgnoreLiveDevices(true);
    CHECK(!Input::PadCanRumble(0));
    Input::Rumble(0, 1.0f, 1.0f, 1.0f);
    Input::Vibrate(1.0f, 1.0f);
    Input::IgnoreLiveDevices(false);
    Input::Update(padsSnapshot());
    CHECK(Input::PadCanRumble(0));
    CHECK_EQ(inputAdvance(4001.0).changed, 0u);                     // it was dropped, not held until the devices came back
    CHECK(!Input::TakeVibrate(seconds, strength));

    // And the same request outside both is taken: the controls above are not vacuous.
    Input::Rumble(0, 1.0f, 1.0f, 1.0f);
    CHECK_EQ(inputAdvance(4002.0).changed, 0b1u);
    freshInput();
}

static void testAdvancingInAHiddenRunSendsNothingEvenForARequestAlreadyMade() {
    freshInput();
    Input::Update(padsSnapshot());
    Input::Rumble(0, 1.0f, 1.0f, 5.0f);
    Input::IgnoreLiveDevices(true);                                 // the run turned hidden between the request and the frame
    CHECK_EQ(inputAdvance(5000.0).changed, 0u);                     // the devices are not this run's player's
    Input::IgnoreLiveDevices(false);
    freshInput();
}

static void testInputLosingFocusStopsTheCommandedSlotsAndRefocusResumes() {
    freshInput();
    Input::Update(padsSnapshot());
    Input::Rumble(0, 0.5f, 0.5f, 1.0f);
    Input::Rumble(2, 0.25f, 0.75f, 1.0f);
    CHECK_EQ(inputAdvance(6000.0).changed, 0b101u);
    Input::SetWindowFocused(false);
    Step lost = inputAdvance(6000.25);
    CHECK_EQ(lost.changed, 0b101u);
    CHECK(lost.command[0].IsStop());
    CHECK(lost.command[2].IsStop());
    CHECK_EQ(inputAdvance(6050.0).changed, 0u);
    Input::SetWindowFocused(true);
    Step back = inputAdvance(6050.25);
    CHECK_EQ(back.changed, 0b101u);
    CHECK_EQ(back.command[2].high, 0.75f);
    freshInput();
}

static void testInputStopForANeverCommandedSlotSendsNothing() {
    freshInput();
    Input::Update(padsSnapshot());
    Input::StopRumble(0);
    Input::StopRumble(-1);
    CHECK_EQ(inputAdvance(7000.0).changed, 0u);                     // a hidden capture or an exit cannot cancel another program's vibration
    Input::Rumble(0, 1.0f, 1.0f, 5.0f);
    inputAdvance(7000.25);
    Input::StopRumble(2);                                            // some other slot
    CHECK_EQ(inputAdvance(7000.5).changed, 0u);
    Input::StopRumble(0);
    CHECK_EQ(inputAdvance(7000.75).changed, 0b1u);
    CHECK_EQ(inputAdvance(7001.0).changed, 0u);
    freshInput();
}

static void testThePumpSendsOnlyChangedSlotsAndOnePendingVibrate() {
    freshInput();
    Input::Update(padsSnapshot());
    g_recorded = Recorded{};
    const Input::RumbleSink sink{&recordMotors, &recordVibrate};

    Input::PumpRumble(8000.0, sink);                                // nothing asked
    CHECK_EQ(g_recorded.motorCalls, 0);
    CHECK_EQ(g_recorded.vibrateCalls, 0);

    Input::Rumble(2, 0.5f, 0.75f, 1.0f);
    Input::Vibrate(0.5f, 0.5f);
    Input::PumpRumble(8000.25, sink);
    CHECK_EQ(g_recorded.motorCalls, 1);
    CHECK_EQ(g_recorded.lastSlot, 2);
    CHECK_EQ(g_recorded.lastLow, 0.5f);
    CHECK_EQ(g_recorded.lastHigh, 0.75f);
    CHECK_EQ(g_recorded.vibrateCalls, 1);
    CHECK_EQ(g_recorded.lastSeconds, 0.5f);
    CHECK_EQ(g_recorded.lastStrength, 0.5f);

    Input::PumpRumble(8000.5, sink);                                // the same command is not sent again, the vibrate was handed over
    CHECK_EQ(g_recorded.motorCalls, 1);
    CHECK_EQ(g_recorded.vibrateCalls, 1);

    Input::PumpRumble(8001.25, sink);                               // one second later: one stop
    CHECK_EQ(g_recorded.motorCalls, 2);
    CHECK_EQ(g_recorded.lastSlot, 2);
    CHECK_EQ(g_recorded.lastLow, 0.0f);
    CHECK_EQ(g_recorded.lastHigh, 0.0f);

    // A device that did not take the command is asked again at the next pump (S12 review: it used to be asked once, and a lost start or a
    // lost stop stayed lost), and not when it has taken it.
    g_recorded.takes = false;
    Input::Rumble(0, 1.0f, 1.0f, 1.0f);
    Input::PumpRumble(8002.0, sink);
    CHECK_EQ(g_recorded.motorCalls, 3);
    Input::PumpRumble(8002.25, sink);
    CHECK_EQ(g_recorded.motorCalls, 4);
    g_recorded.takes = true;
    Input::PumpRumble(8002.5, sink);
    CHECK_EQ(g_recorded.motorCalls, 5);
    Input::PumpRumble(8002.75, sink);
    CHECK_EQ(g_recorded.motorCalls, 5);

    // A sink with nothing in it is a pump that does nothing, not a crash.
    Input::Rumble(0, 1.0f, 1.0f, 1.0f);
    Input::Vibrate(1.0f, 1.0f);
    Input::PumpRumble(8003.0, Input::RumbleSink{});
    freshInput();
}

static void testAPumpGivesUpOnADeviceThatNeverTakesACommand() {
    freshInput();
    Input::Update(padsSnapshot());
    g_recorded = Recorded{};
    g_recorded.takes = false;
    const Input::RumbleSink sink{&recordMotors, &recordVibrate};
    Input::Rumble(0, 1.0f, 1.0f, 10.0f);
    for (int i = 0; i < 30; ++i) Input::PumpRumble(11000.0 + 0.25 * i, sink);
    CHECK_MSG(g_recorded.motorCalls == PadRumble::kMaxAttempts, "a refusing device is asked a few times, not at every frame: " + std::to_string(g_recorded.motorCalls));
    g_recorded.takes = true;
    Input::Rumble(0, 0.5f, 0.5f, 1.0f);                           // a new command is a new thing to ask
    Input::PumpRumble(11010.0, sink);
    CHECK_EQ(g_recorded.motorCalls, PadRumble::kMaxAttempts + 1);
    freshInput();
}

static void testThePumpHoldsAVibrateWhileTheWindowIsNotFocused() {
    freshInput();
    g_recorded = Recorded{};
    const Input::RumbleSink sink{&recordMotors, &recordVibrate};
    Input::SetWindowFocused(false);
    Input::Vibrate(0.5f, 1.0f);
    Input::PumpRumble(9000.0, sink);
    CHECK_EQ(g_recorded.vibrateCalls, 0);                           // a phone in a pocket is not shaken by what it left
    Input::SetWindowFocused(true);
    Input::PumpRumble(9000.25, sink);
    CHECK_EQ(g_recorded.vibrateCalls, 0);                           // dropped, not postponed
    Input::Vibrate(0.5f, 1.0f);
    Input::PumpRumble(9000.5, sink);
    CHECK_EQ(g_recorded.vibrateCalls, 1);
    freshInput();
}

static void testRumbleAndVibrateReturnNothingSoNoTickCanLearnWhetherAMotorRan() {
    static_assert(std::is_void_v<decltype(Input::Rumble(0, 0.0f, 0.0f, 0.0f))>);
    static_assert(std::is_void_v<decltype(Input::StopRumble(0))>);
    static_assert(std::is_void_v<decltype(Input::Vibrate(0.0f, 0.0f))>);
    // The frame-level queries are not on a tick's side: they are the ones that answer a bool.
    static_assert(std::is_same_v<decltype(Input::PadCanRumble(0)), bool>);
    CHECK(true);
}

static void testPausingOrStoppingPlayInTheEditorSilencesTheShakingPads() {
    for (int ending = 0; ending < 2; ++ending) {
        freshInput();
        Input::Update(padsSnapshot());
        entt::registry registry;
        PlayMode mode;
        CHECK(mode.Play(registry).ok);
        Input::Rumble(0, 1.0f, 1.0f, 5.0f);
        CHECK_EQ(inputAdvance(10000.0).changed, 0b1u);
        if (ending == 0) mode.Pause(); else CHECK(mode.Stop(registry).ok);
        Step stop = inputAdvance(10000.25);
        CHECK_EQ(stop.changed, 0b1u);
        CHECK(stop.command[0].IsStop());
    }
    freshInput();

    // Stopping a play that never rumbled sends nothing to a pad.
    Input::Update(padsSnapshot());
    entt::registry registry;
    PlayMode mode;
    CHECK(mode.Play(registry).ok);
    CHECK(mode.Stop(registry).ok);
    CHECK_EQ(inputAdvance(10001.0).changed, 0u);
    freshInput();
}

static void testAScriptThatRumblesHashesTheSameLiveAndReplayedOnAMachineWithNoPad() {
    ScriptRegistry::Get().Register("RumblingProbe", rumblingScript, ScriptRegistry::Origin::Plugin);

    // LIVE: pad 0 can rumble, pad 1 is there and cannot, slot 2 holds a pad, and slot 7 is no slot.
    freshInput();
    Input::Update(padsSnapshot());
    const Input::TickInput before = Input::CaptureTickInput();
    CHECK_EQ(before.padMask, 0b111u);

    entt::registry live;
    const entt::entity liveEntity = makeScripted(live);
    ScriptEngine::Update(live, 1.0f / 60.0f);

    const TransformComponent& liveTransform = live.get<TransformComponent>(liveEntity);
    CHECK_EQ(liveTransform.position.x, 1.0f);                    // slot 0 is there
    CHECK_EQ(liveTransform.position.y, 1.0f);                    // so is slot 1, the pad with no motor
    CHECK_EQ(liveTransform.position.z, 1.0f);                    // slot 2 is, and slot 7 answers 0 (an out-of-range slot is no pad)
    CHECK_MSG(sameTick(before, Input::CaptureTickInput()), "the rumble and vibrate requests did not touch what a tick records");

    // The requests of the live run were taken: they are the outputs the hash does not see.
    Step shaken = inputAdvance(20000.0);
    CHECK_EQ(shaken.changed, 0b1u);
    CHECK_EQ(shaken.command[0].low, 1.0f);
    CHECK_EQ(shaken.command[0].high, 0.5f);
    float seconds = 0.0f, strength = 0.0f;
    CHECK(Input::TakeVibrate(seconds, strength));
    const uint64_t liveHash = StateHash::Compute(live);
    freshInput();

    // REPLAYED, on a machine that has no pad at all: Input::Update saw nothing, and the tick is fed the recorded one.
    Input::Update(RawInputState{});
    CHECK_EQ(Input::PadMask(), 0u);
    entt::registry replayed;
    const entt::entity replayedEntity = makeScripted(replayed);
    Input::BeginReplayedTick(before);
    CHECK(Input::ReplayingTick());
    ScriptEngine::Update(replayed, 1.0f / 60.0f);
    Input::EndReplayedTick();

    CHECK_EQ(replayed.get<TransformComponent>(replayedEntity).position.x, 1.0f);
    CHECK_EQ(StateHash::Compute(replayed), liveHash);             // the same tick, hash for hash
    CHECK_MSG(inputAdvance(20001.0).changed == 0u, "a replayed tick shakes nothing");
    CHECK(!Input::TakeVibrate(seconds, strength));

    // The control: the hash does see what padConnected answered. A recording of one pad fewer is a different world.
    Input::TickInput fewer = before;
    fewer.padMask = 0b001u;
    entt::registry other;
    makeScripted(other);
    Input::BeginReplayedTick(fewer);
    ScriptEngine::Update(other, 1.0f / 60.0f);
    Input::EndReplayedTick();
    CHECK_MSG(StateHash::Compute(other) != liveHash, "a different recorded pad mask moves the hash, so the equality above is not vacuous");

    ScriptRegistry::Get().UnregisterPluginScripts();
    freshInput();
}

static void testPadAxisValueIsWhatABindingWouldRead() {
    freshInput();
    Input::ClearBindings();
    Input::BindAxisPad("Probe", Pad::LeftX, 1.0f, 1);
    Input::BindAxisPad("ProbeTrigger", Pad::RightTrigger, 1.0f, 2);

    RawInputState state = padsSnapshot();
    state.pads[0].axes[Pad::LeftX] = 0.5f;
    state.pads[0].axes[Pad::LeftY] = -1.0f;
    state.pads[1].axes[Pad::LeftX] = 0.59f;        // past the 0.18 dead zone: (0.59 - 0.18) / 0.82 = 0.5
    state.pads[2].axes[Pad::RightTrigger] = 1.0f;
    state.pads[0].axes[Pad::LeftTrigger] = -1.0f;  // a trigger at rest
    Input::Update(state);

    CHECK_EQ(Input::PadAxisValue(0, Pad::LeftX), (0.5f - 0.18f) / (1.0f - 0.18f));
    CHECK_EQ(Input::PadAxisValue(0, Pad::LeftY), -1.0f);
    CHECK_EQ(Input::PadAxisValue(0, Pad::LeftTrigger), 0.0f);        // 0 to 1, +0.0 at rest
    CHECK(!std::signbit(Input::PadAxisValue(0, Pad::LeftTrigger)));
    CHECK_EQ(Input::PadAxisValue(2, Pad::RightTrigger), 1.0f);
    CHECK_EQ(Input::PadAxisValue(1, Pad::LeftX), Input::GetAxis("Probe"));      // the number a binding on that slot reads
    CHECK_EQ(Input::PadAxisValue(2, Pad::RightTrigger), Input::GetAxis("ProbeTrigger"));

    // Nothing there, and nothing that exists.
    CHECK_EQ(Input::PadAxisValue(3, Pad::LeftX), 0.0f);
    CHECK_EQ(Input::PadAxisValue(-1, Pad::LeftX), 0.0f);
    CHECK_EQ(Input::PadAxisValue(Pad::kMaxPads, Pad::LeftX), 0.0f);
    CHECK_EQ(Input::PadAxisValue(0, -1), 0.0f);
    CHECK_EQ(Input::PadAxisValue(0, Pad::AxisCount), 0.0f);

    // The stick's own settings: a radial dead zone zeroes what an axial one lets through along one axis.
    StickProcessing radial;
    radial.shape = StickProcessing::Shape::Radial;
    radial.deadzone = 0.6f;
    Input::SetStickProcessing(Stick::Left, radial);
    CHECK_EQ(Input::PadAxisValue(1, Pad::LeftX), 0.0f);              // length 0.59 is inside a circle of 0.6
    Input::SetStickProcessing(Stick::Left, StickProcessing{});

    // A pad that went away reads nothing, whatever its last values were; and a replayed tick does not change the answer (it is the device's).
    RawInputState gone = state;
    gone.pads[0].connected = false;
    Input::Update(gone);
    CHECK_EQ(Input::PadAxisValue(0, Pad::LeftY), 0.0f);
    Input::Update(state);
    Input::TickInput recorded;
    recorded.padMask = 0;
    Input::BeginReplayedTick(recorded);
    CHECK_EQ(Input::PadAxisValue(0, Pad::LeftY), -1.0f);
    Input::EndReplayedTick();
    Input::LoadDefaultBindings();
    freshInput();
}

static void testTheScriptTableCarriesTheThreePadCallsAndTheTwoOutputsReturnVoid() {
    entt::registry registry;
    ScriptEngine::RandomBinding binding{&registry, entt::null};
    ScriptEngine::CharacterBinding characterBinding{&registry, nullptr, entt::null};
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry, &binding, &characterBinding);

    static_assert(std::is_same_v<decltype(SupersonicScriptInput::padConnected), int (*)(void*, int)>);
    static_assert(std::is_same_v<decltype(SupersonicScriptInput::rumble), void (*)(void*, int, float, float, float)>);
    static_assert(std::is_same_v<decltype(SupersonicScriptInput::vibrate), void (*)(void*, float, float)>);
    CHECK(blocks.input.padConnected != nullptr);
    CHECK(blocks.input.rumble != nullptr);
    CHECK(blocks.input.vibrate != nullptr);

    freshInput();
    Input::Update(padsSnapshot());
    CHECK_EQ(blocks.input.padConnected(blocks.input.opaque, 0), 1);
    CHECK_EQ(blocks.input.padConnected(blocks.input.opaque, 3), 0);
    CHECK_EQ(blocks.input.padConnected(blocks.input.opaque, -1), 0);
    CHECK_EQ(blocks.input.padConnected(blocks.input.opaque, 4), 0);
    blocks.input.rumble(blocks.input.opaque, 0, 0.5f, 0.5f, 1.0f);
    blocks.input.vibrate(blocks.input.opaque, 1.0f, 1.0f);
    CHECK_EQ(inputAdvance(21000.0).changed, 0b1u);
    float seconds = 0.0f, strength = 0.0f;
    CHECK(Input::TakeVibrate(seconds, strength));
    freshInput();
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
    testAPadThatComesAndGoesDoesNotCrowdTheOthersOutOfTheMemory();
    testAPadThatTookAnotherSlotIsRememberedAtTheNewOne();
    testAPadThatStaysConnectedKeepsItsSlotWhateverTheMemoryHolds();
    testAPadThatGetsNoSlotTakesNoPlaceInTheMemory();
    testTheSameSequenceGivesTheSameSlotsEveryTime();
    testTwoPadsOfOneModelKeepTheirSlotsWhenTheFirstIsUnplugged();
    testThreePadsOfOneModelKeepTheirSlotsWhenTheFirstLeavesAndComesBack();
    testAMiddlePadOfOneModelLeavingMovesNobody();
    testANewPadOfAModelAlreadyHereDoesNotRenumberTheOnesThatAreHere();
    testPadsOfOtherModelsNeverShareAnIdentityAndAReturningOneComesBackOnAnyJoystickId();
    testADeviceThatChangesModelUnderTheSameIdIsANewDevice();
    testAReturningPadKeepsItsSlotWhateverElseIsPluggedInAndWhateverIdItComesBackOn();
    testIdentitiesArePositiveAndAbsentIdsAreMinusOne();
    testTheSameScansGiveTheSameIdentitiesEveryTime();
    testEveryBackendThatFillsAPadSaysWhetherItCanShake();
    testAHiddenRunListsNoPadAtAnyDoor();
    testARequestLastsExactlyItsSecondsAndOnlyChangesAreReported();
    testTheCountdownStartsAtTheFirstAdvanceNotAtTheRequest();
    testASecondRequestReplacesTheFirstAndStartsOver();
    testTwoSlotsAreIndependent();
    testBadRequestsAreDroppedAndTheEarlierOneStands();
    testStrengthsAreHeldToZeroToOneAndALengthToTheMaximum();
    testNoStrengthIsAStopOfThatSlot();
    testAStopForASlotNeverCommandedSendsNothingAndAStopForACommandedOneSendsOneZero();
    testStopOfEverySlotAndOutOfRangeStops();
    testLosingFocusZeroesCommandedSlotsAndTheRemainderResumes();
    testALostFocusSendsNothingToASlotThatWasNeverCommanded();
    testASlotThatCannotShakeLosesItsRequestAndItIsNotCarriedToTheNextPad();
    testAClockThatStepsBackCostsNothing();
    testVibrateKeepsTheNewestRequestAndHandsItOverOnce();
    testARefusedCommandIsReportedAgainAFewTimesAndThenGivenUp();
    testAPadThatGoesAndComesBackStartsItsAttemptsOver();
    testInputRumbleReachesOnlyAPadThatCanShake();
    testInputRumbleCountsItsSecondsOnTheFrameClock();
    testInputDropsRumbleWhileATickIsReplayedAndWhileLiveDevicesAreIgnored();
    testAdvancingInAHiddenRunSendsNothingEvenForARequestAlreadyMade();
    testInputLosingFocusStopsTheCommandedSlotsAndRefocusResumes();
    testInputStopForANeverCommandedSlotSendsNothing();
    testThePumpSendsOnlyChangedSlotsAndOnePendingVibrate();
    testAPumpGivesUpOnADeviceThatNeverTakesACommand();
    testThePumpHoldsAVibrateWhileTheWindowIsNotFocused();
    testPausingOrStoppingPlayInTheEditorSilencesTheShakingPads();
    testRumbleAndVibrateReturnNothingSoNoTickCanLearnWhetherAMotorRan();
    testAScriptThatRumblesHashesTheSameLiveAndReplayedOnAMachineWithNoPad();
    testTheScriptTableCarriesTheThreePadCallsAndTheTwoOutputsReturnVoid();
    testPadAxisValueIsWhatABindingWouldRead();
}

TEST_MAIN("test_pads", 564)
