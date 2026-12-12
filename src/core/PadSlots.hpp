#pragma once

#include <cstdint>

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

} // namespace Supersonic
