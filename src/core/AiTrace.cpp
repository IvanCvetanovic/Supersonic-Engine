#include "core/AiTrace.hpp"

#include <algorithm>

namespace Supersonic {

void AiTraceThink::Reset() {
    tick = 0;
    run = 0;
    brain = 0;
    fromState = 0;
    state = 0;
    status = AiStatus::Idle;
    steps.clear();
    changes.clear();
    commands.clear();
}

AiTrace::Ring* AiTrace::find(uint64_t id) {
    const auto at = std::lower_bound(m_rings.begin(), m_rings.end(), id, [](const Ring& ring, uint64_t wanted) { return ring.id < wanted; });
    return at != m_rings.end() && at->id == id ? &*at : nullptr;
}

const AiTrace::Ring* AiTrace::find(uint64_t id) const { return const_cast<AiTrace*>(this)->find(id); }

bool AiTrace::Watch(uint64_t id, size_t thinks) {
    if (id == 0 || thinks == 0 || thinks > kMaxThinks) return false;
    Ring* ring = find(id);
    if (ring == nullptr) {
        if (m_rings.size() >= kMaxAgents) return false;
        const auto at = std::lower_bound(m_rings.begin(), m_rings.end(), id, [](const Ring& r, uint64_t wanted) { return r.id < wanted; });
        ring = &*m_rings.insert(at, Ring{});
        ring->id = id;
    }
    ring->capacity = thinks;
    ring->thinks.clear();
    ring->first = ring->count = 0;
    ring->hasLast = false;
    return true;
}

bool AiTrace::Unwatch(uint64_t id) {
    const Ring* ring = find(id);
    if (ring == nullptr) return false;
    m_rings.erase(m_rings.begin() + (ring - m_rings.data()));
    return true;
}

std::vector<uint64_t> AiTrace::Watched() const {
    std::vector<uint64_t> out;
    out.reserve(m_rings.size());
    for (const Ring& ring : m_rings) out.push_back(ring.id);
    return out;
}

size_t AiTrace::Thinks(uint64_t id) const {
    const Ring* ring = find(id);
    return ring != nullptr ? ring->count : 0;
}

const AiTraceThink* AiTrace::Think(uint64_t id, size_t at) const {
    const Ring* ring = find(id);
    if (ring == nullptr || at >= ring->count) return nullptr;
    return &ring->thinks[(ring->first + at) % ring->thinks.size()];
}

void AiTrace::Forget(uint64_t id) {
    if (Ring* ring = find(id)) {
        ring->first = ring->count = 0;
        ring->hasLast = false;
    }
}

void AiTrace::Clear() {
    for (Ring& ring : m_rings) {
        ring.first = ring.count = 0;
        ring.hasLast = false;
    }
}

void AiTrace::Commit(uint64_t id, AiTraceThink& think, std::span<const AiCell> before, std::span<const AiCell> after) {
    Ring* ring = find(id);
    if (ring == nullptr) return;
    think.changes.clear();
    if (ring->hasLast && ring->last.size() == before.size()) {
        for (size_t k = 0; k < before.size(); ++k) {
            if (ring->last[k] != before[k]) think.changes.push_back({static_cast<uint16_t>(k), false, ring->last[k], before[k]});
        }
    }
    for (size_t k = 0; k < before.size() && k < after.size(); ++k) {
        if (before[k] != after[k]) think.changes.push_back({static_cast<uint16_t>(k), true, before[k], after[k]});
    }
    ring->last.assign(after.begin(), after.end());
    ring->hasLast = true;

    // The slot after the newest: a new one while the ring is filling, else the oldest's, whose buffers go back to the caller.
    size_t slot = 0;
    if (ring->count < ring->capacity) {
        slot = (ring->first + ring->count) % ring->capacity;
        if (slot >= ring->thinks.size()) ring->thinks.resize(slot + 1);
        ++ring->count;
    } else {
        slot = ring->first;
        ring->first = (ring->first + 1) % ring->capacity;
    }
    std::swap(ring->thinks[slot], think);
}

} // namespace Supersonic
