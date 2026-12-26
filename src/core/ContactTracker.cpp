#include "core/ContactTracker.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace Supersonic {

ContactTracker::PairKey ContactTracker::keyFor(entt::entity a, entt::entity b) {
    auto lo = static_cast<uint64_t>(entt::to_integral(a));
    auto hi = static_cast<uint64_t>(entt::to_integral(b));
    // Ordered, so the same pair arriving as (a,b) one frame and (b,a) the next
    // is recognised as the same pair rather than reported as an exit and an
    // immediate re-enter. The solver does not promise a stable order: the
    // broadphase sorts its proxies on X, so two bodies swapping positions
    // swaps their order in every pair they appear in.
    if (lo > hi) std::swap(lo, hi);
    return (lo << 32) | hi;
}

int ContactTracker::ApproachMemoryTicks() const {
    // std::ceil, a division and a comparison: exact on every C++ library (none of them is libm's approximation), and the answer decides which events a script is
    // handed, so it must not differ between machines. (`!(x > 0)` is true for NaN, and an infinite tick makes the quotient 0, which the floor of 32 takes.)
    if (!(m_tickSeconds > 0.0f)) return kApproachMemoryTicks;
    const float wanted = std::ceil(kApproachMemorySeconds / m_tickSeconds);
    if (!(wanted < static_cast<float>(kMaxApproachMemoryTicks))) return kMaxApproachMemoryTicks;
    return std::max(kApproachMemoryTicks, static_cast<int>(wanted));
}

void ContactTracker::Update(const std::vector<PhysicsSystem::Contact>& contacts,
                            const std::vector<PhysicsSystem::Contact>& approaching) {
    m_events.clear();
    m_current.clear();
    std::unordered_set<PairKey> currentTriggers;   // looked up only: which of this tick's pairs are triggers

    const auto record = [this](entt::entity self, entt::entity other, const glm::vec3& normal, bool isTrigger, Phase phase,
                               const glm::vec3& point, float impulse, float approachSpeed, SurfaceId surface, uint32_t part, uint32_t selfPart) {
        if (self == entt::null) return;
        m_events[self].push_back(Event{other, normal, isTrigger, phase, point, impulse, approachSpeed, surface, part, selfPart});
    };

    // (a) How fast each pair that the solver saw coming was closing, by pair: the largest of this tick's records, then the larger of that and last tick's memory. Looked
    // up and never walked to make an event, so no library's hash order reaches a script.
    std::unordered_map<PairKey, float> approachNow;
    for (const auto& seen : approaching) {
        if (seen.a == entt::null || seen.b == entt::null) continue;
        float& speed = approachNow[keyFor(seen.a, seen.b)];
        speed = std::max(speed, seen.approachSpeed);
    }
    const auto effectiveApproach = [&](PairKey key) {
        float speed = 0.0f;
        if (const auto now = approachNow.find(key); now != approachNow.end()) speed = std::max(speed, now->second);
        if (const auto before = m_pending.find(key); before != m_pending.end()) speed = std::max(speed, before->second.speed);
        return speed;
    };

    // (b) One record per pair, in the order the pairs were FIRST seen (which is what the events' order always was). A pair can be reported more than once in a tick,
    // because the fixed step may run several times and the app concatenates each step's contacts. The first record decides the phase, the normal, the point and the
    // trigger flag; the rest are the same touch continuing within one tick, and add what accumulates (the impulse) or what is a peak (the closing speed).
    struct Merged {
        entt::entity a;
        entt::entity b;
        PairKey key;
        glm::vec3 normal;
        glm::vec3 point;
        bool isTrigger;
        Phase phase;
        float impulse;
        float approachSpeed;
        SurfaceId surfaceA;
        SurfaceId surfaceB;
        uint32_t partA;
        uint32_t partB;
    };
    std::vector<Merged> merged;
    merged.reserve(contacts.size());
    std::unordered_map<PairKey, size_t> slot;   // looked up only
    for (const auto& contact : contacts) {
        if (contact.a == entt::null || contact.b == entt::null) continue;

        const PairKey key = keyFor(contact.a, contact.b);

        if (!m_current.insert(key).second) {
            Merged& first = merged[slot.at(key)];
            // A solid touch of the pair (a compound's solid part, HP12) beats a trigger one seen earlier: the pair is solid, with the solid record's place and parts.
            if (first.isTrigger && !contact.isTrigger) {
                const bool swapped = contact.a != first.a;
                first.normal = swapped ? -contact.normal : contact.normal;
                first.point = contact.point;
                first.isTrigger = false;
                first.surfaceA = swapped ? contact.surfaceB : contact.surfaceA;
                first.surfaceB = swapped ? contact.surfaceA : contact.surfaceB;
                first.partA = swapped ? contact.partB : contact.partA;
                first.partB = swapped ? contact.partA : contact.partB;
            }
            first.impulse += contact.impulse;
            first.approachSpeed = std::max(first.approachSpeed, contact.approachSpeed);
            continue;
        }

        const Phase phase = m_previous.count(key) ? Phase::Stay : Phase::Enter;
        slot.emplace(key, merged.size());
        merged.push_back(Merged{contact.a, contact.b, key, contact.normal, contact.point, contact.isTrigger, phase,
                                contact.impulse, contact.approachSpeed, contact.surfaceA, contact.surfaceB, contact.partA, contact.partB});
    }
    // In the order the pairs were first seen, as they were added before (the set's walk, and so a checkpoint's order, follows from it).
    for (const Merged& pair : merged) {
        if (pair.isTrigger) currentTriggers.insert(pair.key);
    }

    // (c) The events, two per pair and in that order. The normal points from a toward b, so b is pushed along +normal; flipping it for b means a script always reads a
    // normal pointing away from itself, which is what "which way did I get hit from" needs. An ENTER reads the larger of what its own tick said and what the pair was seen
    // closing at before it touched; a Stay reads its own tick alone.
    for (const Merged& pair : merged) {
        const float approachSpeed = pair.phase == Phase::Enter ? std::max(pair.approachSpeed, effectiveApproach(pair.key)) : pair.approachSpeed;
        record(pair.a, pair.b, pair.normal, pair.isTrigger, pair.phase, pair.point, pair.impulse, approachSpeed, pair.surfaceB, pair.partB, pair.partA);
        record(pair.b, pair.a, -pair.normal, pair.isTrigger, pair.phase, pair.point, pair.impulse, approachSpeed, pair.surfaceA, pair.partA, pair.partB);
    }

    // (d) Anything that was touching last frame and is not now has stopped.
    const auto reportExit = [&](PairKey key) {
        const auto a = static_cast<entt::entity>(static_cast<uint32_t>(key >> 32));
        const auto b = static_cast<entt::entity>(static_cast<uint32_t>(key & 0xFFFFFFFFull));

        // No normal to report: the bodies are apart, so any direction would be
        // invented. Zero is the honest answer and scripts can test for it. The same
        // goes for where they touched, how hard and how fast they were closing.
        //
        // What the pair WAS is not invented, and is remembered: it was a trigger if the last tick it touched in said so. (It used to be reported as a solid
        // whatever it was, so a script could not tell a volume's Exit from a wall's.)
        const bool wasTrigger = m_previousTriggers.count(key) != 0;
        record(a, b, glm::vec3(0.0f), wasTrigger, Phase::Exit, glm::vec3(0.0f), 0.0f, 0.0f, kDefaultSurface, kNoPart, kNoPart);
        record(b, a, glm::vec3(0.0f), wasTrigger, Phase::Exit, glm::vec3(0.0f), 0.0f, 0.0f, kDefaultSurface, kNoPart, kNoPart);
    };

    if (m_canonicalExits) {
        // The order the pairs were first seen in, which is the contacts' (see SetCanonicalExits).
        for (const PairKey key : m_previousOrder) {
            if (!m_current.count(key)) reportExit(key);
        }
    } else if (m_sortedExits) {
        // Ascending pair order, which is the same on every C++ library. The set
        // iterates in an order its implementation chose - libstdc++, libc++ and
        // MSVC all differ - and a script reads events by index, so the default
        // path below is a cross-platform difference a replay cannot see.
        std::vector<PairKey> exited;
        for (const PairKey key : m_previous) {
            if (!m_current.count(key)) exited.push_back(key);
        }
        std::sort(exited.begin(), exited.end());
        for (const PairKey key : exited) reportExit(key);
    } else if (!m_resumeOrder.empty()) {
        // A restored checkpoint's walk, once (Restore): the order the saved run's set would have been walked in.
        for (const PairKey key : m_resumeOrder) {
            if (m_current.count(key)) continue;
            reportExit(key);
        }
    } else {
        // The order this has always had, which the recordings on disk were made
        // against; see PhysicsSettings::sortedContactExits.
        for (const PairKey key : m_previous) {
            if (m_current.count(key)) continue;
            reportExit(key);
        }
    }
    m_resumeOrder.clear();

    m_previous = m_current;
    m_previousOrder.clear();
    for (const Merged& pair : merged) m_previousOrder.push_back(pair.key);
    m_previousTriggers = std::move(currentTriggers);

    // (e) What the next tick remembers. A pair that was on the approaching list this tick and did not touch in it is remembered at the larger of what it is closing at
    // now and what it was remembered at, with no silent tick behind it. A remembered pair that was in NEITHER list (and did not touch) is remembered a tick longer, and
    // forgotten once it has been quiet for ApproachMemoryTicks() ticks (a time, half a second, and never fewer than 32). Everything else is forgotten: a pair that touched had its Enter, which spent the memory, and a Stay
    // never read it. Built from a walk of the old memory and of the list, and every entry depends on its own key alone, so no library's hash order shows.
    std::unordered_map<PairKey, Approach> next;
    const int window = ApproachMemoryTicks();
    for (const auto& [key, remembered] : m_pending) {
        if (m_current.count(key)) continue;   // spent by its Enter. (A pair that is on this tick's list is renewed by the walk below, which overwrites this entry.)
        if (remembered.silentTicks + 1 > window) continue;
        next[key] = Approach{remembered.speed, remembered.silentTicks + 1};
    }
    for (const auto& seen : approaching) {
        if (seen.a == entt::null || seen.b == entt::null) continue;
        const PairKey key = keyFor(seen.a, seen.b);
        if (m_current.count(key)) continue;
        next[key] = Approach{effectiveApproach(key), 0};
    }
    m_pending = std::move(next);
}

void ContactTracker::HoldTick() {
    for (auto it = m_events.begin(); it != m_events.end();) {
        auto& events = it->second;
        // The Exits were delivered by the tick that reported them; the pair is gone and nothing says so again.
        events.erase(std::remove_if(events.begin(), events.end(),
                                    [](const Event& event) { return event.phase == Phase::Exit; }),
                     events.end());
        // An Enter was delivered by the tick that reported it; the pair is still touching, which is a Stay. No physics ran, so nothing was pushed with and nothing
        // closed: the impulse and the closing speed of the Enter are not a held tick's to repeat (the point and the normal are where the pair still is).
        for (Event& event : events) {
            event.phase = Phase::Stay;
            event.impulse = 0.0f;
            event.approachSpeed = 0.0f;
        }
        it = events.empty() ? m_events.erase(it) : std::next(it);
    }
}

const std::vector<ContactTracker::Event>* ContactTracker::For(entt::entity entity) const {
    const auto it = m_events.find(entity);
    return it == m_events.end() ? nullptr : &it->second;
}

size_t ContactTracker::CountFor(entt::entity entity) const {
    const auto* events = For(entity);
    return events ? events->size() : 0;
}

void ContactTracker::Clear() {
    m_events.clear();
    m_previous.clear();
    m_current.clear();
    m_previousTriggers.clear();
    m_pending.clear();
    m_resumeOrder.clear();
    m_previousOrder.clear();
}

ContactTracker::SavedState ContactTracker::Save() const {
    SavedState state;
    for (const auto& [self, events] : m_events) state.events.push_back({self, events});
    std::sort(state.events.begin(), state.events.end(),
              [](const SavedState::Entry& a, const SavedState::Entry& b) { return entt::to_integral(a.self) < entt::to_integral(b.self); });
    if (!m_resumeOrder.empty()) state.previous = m_resumeOrder;
    else if (m_canonicalExits) state.previous = m_previousOrder;
    else state.previous.assign(m_previous.begin(), m_previous.end());
    state.previousTriggers.assign(m_previousTriggers.begin(), m_previousTriggers.end());
    std::sort(state.previousTriggers.begin(), state.previousTriggers.end());
    for (const auto& [pair, approach] : m_pending) state.pending.push_back({pair, approach.speed, approach.silentTicks});
    std::sort(state.pending.begin(), state.pending.end(), [](const SavedState::Pending& a, const SavedState::Pending& b) { return a.pair < b.pair; });
    state.previousBuckets = m_previous.bucket_count();
    state.currentBuckets = m_current.bucket_count();
    return state;
}

void ContactTracker::Restore(const SavedState& state) {
    Clear();
    for (const SavedState::Entry& entry : state.events) m_events[entry.self] = entry.events;
    // NEW sets, so that the bucket count can be put back exactly: MSVC's rehash never shrinks a set, and a set that already has the count is left as it is.
    const auto sized = [](uint64_t buckets) {
        std::unordered_set<PairKey> set;
        if (set.bucket_count() != buckets) set.rehash(static_cast<size_t>(buckets));
        return set;
    };
    m_previous = sized(state.previousBuckets);
    m_previous.insert(state.previous.begin(), state.previous.end());
    m_current = sized(state.currentBuckets);
    m_previousTriggers.insert(state.previousTriggers.begin(), state.previousTriggers.end());
    for (const SavedState::Pending& pending : state.pending) m_pending[pending.pair] = Approach{pending.speed, pending.silentTicks};
    m_resumeOrder = state.previous;
    m_previousOrder = state.previous;
}

} // namespace Supersonic
