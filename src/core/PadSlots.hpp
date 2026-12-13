#pragma once

#include <cstdint>
#include <string>

#include "core/InputSource.hpp"

namespace Supersonic {

// Which of the engine's four pad slots a device is in (S12).
//
// A pad's SLOT is what a binding names ("P2Jump listens to slot 1"), so it has to mean the same
// pad for as long as that pad is there: the player who picked up the second controller is
// player 2 until they put it down, whatever happens to the first. The platform's own numbering
// cannot give that. GLFW hands out the lowest free joystick id, so unplugging the first pad
// and plugging a third makes the third "joystick 1" and the second "joystick 2" - the order
// of the list moved while nobody touched the second pad.
//
// Pure: a device is an int the backend chooses (a GLFW joystick id, an Android input device
// id, a counter on iOS) and nothing here knows what it is, so the rule is testable with no
// device. The rules, and each is a test:
//   - a device KEEPS its slot for as long as it is present, whatever order the list names them in;
//   - a slot is freed the Update its device is absent from;
//   - a newcomer takes the slot it last had, if that is free, and otherwise the LOWEST free one
//     (so a pad that was unplugged and comes back is player 2 again, and a stranger is not);
//   - a device with no free slot is ignored, without moving anybody, and is looked at again on
//     the next Update (a slot may have freed);
//   - deterministic: the same sequence of lists gives the same slots, on every machine.
// The memory is bounded (kRemembered ids, the oldest forgotten first), so a run that sees a
// hundred different pads does not grow it.
class PadSlots {
public:
    static constexpr int kRemembered = 16;

    // The devices present now, in any order. Duplicates and negative ids are ignored.
    void Update(const int* presentIds, int count);

    // The slot a device is in, or -1.
    int SlotOf(int id) const;

    // The device in a slot, or -1 for an empty or out-of-range slot.
    int IdAt(int slot) const;

    // Bit i is set when slot i is occupied.
    uint32_t Mask() const;

    // How many slots are occupied.
    int Count() const;

private:
    int rememberedSlot(int id) const;
    void remember(int id, int slot);

    int m_ids[Pad::kMaxPads] = {-1, -1, -1, -1};
    struct Memory {
        int id{-1};
        int slot{-1};
    };
    Memory m_memory[kRemembered]{};
    int m_memoryNext{0};
};

// What a desktop backend hands PadSlots as a device's id (S12 review).
//
// GLFW lists a pad by joystick id and by a GUID that names its MODEL, not the unit: two Xbox pads (every XInput pad
// reports one GUID) or two DualShocks are told apart by nothing but the order they were plugged in. The first version
// numbered same-model pads by their position among the present ones, which renumbers the survivors when an earlier pad
// leaves: unplug player 1's pad and player 2's, still in its own joystick id, became the first of its model and took
// slot 0. The ordinal is therefore given to a pad when it APPEARS and kept for as long as it is present:
//   - a pad's identity is its model and an ordinal, the lowest one no other present pad of that model holds;
//   - a pad that stays present keeps its ordinal, whatever leaves or arrives (so the second of two same-model pads is
//     still the second after the first is unplugged, and PadSlots, which keys on the identity, does not move it);
//   - a pad that goes and returns takes the lowest ordinal free at that moment, so it comes back as the identity it had
//     if nobody took it meanwhile, and PadSlots gives it its slot back; two same-model pads that both leave and return in
//     the other order swap, which a platform with no serial number cannot tell (the handoff lists it);
//   - a pad of another model never shares an identity, a returning one comes back whatever joystick id it is listed under;
//   - deterministic: the same lists give the same identities.
// Pure, like PadSlots: the backend hands it the GUID string per joystick id, or null where there is no gamepad.
class PadIdentities {
public:
    // GLFW_JOYSTICK_LAST + 1.
    static constexpr int kMaxDevices = 16;

    // `guids[i]` is the model of the gamepad listed under id i, or null for none. `identity[i]` is written for every id: a
    // positive number for a present device and -1 for none.
    void Update(const char* const (&guids)[kMaxDevices], int (&identity)[kMaxDevices]);

private:
    struct Entry {
        bool present{false};
        std::string guid;
        int ordinal{0};
    };
    Entry m_entries[kMaxDevices];
};

} // namespace Supersonic
