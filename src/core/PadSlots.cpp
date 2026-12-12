#include "core/PadSlots.hpp"

namespace Supersonic {

int PadSlots::rememberedSlot(int id) const {
    for (const Memory& entry : m_memory) {
        if (entry.id == id) return entry.slot;
    }
    return -1;
}

void PadSlots::remember(int id, int slot) {
    for (Memory& entry : m_memory) {
        if (entry.id == id) {
            entry.slot = slot;
            return;
        }
    }
    // A ring: the oldest entry goes first, so the table never grows.
    m_memory[m_memoryNext] = Memory{id, slot};
    m_memoryNext = (m_memoryNext + 1) % kRemembered;
}

void PadSlots::Update(const int* presentIds, int count) {
    if (presentIds == nullptr || count < 0) count = 0;

    auto present = [&](int id) {
        for (int i = 0; i < count; ++i) {
            if (presentIds[i] == id) return true;
        }
        return false;
    };

    // A slot is freed the Update its device is gone.
    for (int& id : m_ids) {
        if (id >= 0 && !present(id)) id = -1;
    }

    // Newcomers, in two passes so that the list's order cannot decide who gets a remembered slot: first
    // the ones whose last slot is free, then everyone else takes the lowest free one, in list order.
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < count; ++i) {
            const int id = presentIds[i];
            if (id < 0 || SlotOf(id) >= 0) continue;

            int slot = -1;
            if (pass == 0) {
                const int last = rememberedSlot(id);
                if (last >= 0 && last < Pad::kMaxPads && m_ids[last] < 0) slot = last;
            } else {
                for (int s = 0; s < Pad::kMaxPads; ++s) {
                    if (m_ids[s] < 0) {
                        slot = s;
                        break;
                    }
                }
            }
            if (slot < 0) continue;
            m_ids[slot] = id;
            remember(id, slot);
        }
    }
}

int PadSlots::SlotOf(int id) const {
    if (id < 0) return -1;
    for (int s = 0; s < Pad::kMaxPads; ++s) {
        if (m_ids[s] == id) return s;
    }
    return -1;
}

int PadSlots::IdAt(int slot) const {
    if (slot < 0 || slot >= Pad::kMaxPads) return -1;
    return m_ids[slot];
}

uint32_t PadSlots::Mask() const {
    uint32_t mask = 0;
    for (int s = 0; s < Pad::kMaxPads; ++s) {
        if (m_ids[s] >= 0) mask |= 1u << s;
    }
    return mask;
}

int PadSlots::Count() const {
    int count = 0;
    for (int s = 0; s < Pad::kMaxPads; ++s) {
        if (m_ids[s] >= 0) ++count;
    }
    return count;
}

} // namespace Supersonic
