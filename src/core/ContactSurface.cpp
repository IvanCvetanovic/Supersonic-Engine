#include "core/ContactSurface.hpp"

#include <algorithm>
#include <cmath>

#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"

namespace Supersonic {

namespace {

// The up the caller named, unit; a zero or non-finite vector is +Y.
glm::vec3 unitUp(const glm::vec3& up) {
    const float length = glm::length(up);
    if (!std::isfinite(length) || length < 1.0e-6f) return glm::vec3(0.0f, 1.0f, 0.0f);
    return up / length;
}

// One surface, as the classifier collects it: the normal from the obstacle toward the body, the obstacle, and what kind it is.
struct Candidate {
    glm::vec3 normal;
    entt::entity entity;
};

// The accumulator both overloads feed. A floor wins by the largest dot with up, then by the lower entity index; a wall by the smallest |dot| (the most vertical), then by the lower
// index: no choice depends on the order the list came in.
struct Collector {
    glm::vec3 up;
    float cosLimit;
    const entt::registry* ids{nullptr};   // read for a tie and for nothing else; null is the order of the index
    ContactSurface::Surfaces out;
    float floorDot{-2.0f};
    float wallDot{2.0f};
    entt::entity wallEntity{entt::null};

    // The null entity's index is the largest there is: anything real is lower than it, and it is lower than nothing. With the registry, an id is lower than none and two ids by number
    // (EntityIds::Before): the index is a slot, and two registries holding one world have other slots.
    bool lower(entt::entity a, entt::entity b) const {
        if (ids != nullptr) return EntityIds::Before(*ids, a, b);
        return entt::to_entity(a) < entt::to_entity(b);
    }

    void add(const Candidate& candidate) {
        const glm::vec3& n = candidate.normal;
        const float length = glm::length(n);
        if (!std::isfinite(length) || length < 1.0e-6f) return;   // no direction: not a surface
        const glm::vec3 unit = n / length;
        const float along = glm::dot(unit, up);
        switch (ContactSurface::KindOf(unit, up, cosLimit)) {
        case ContactSurface::Kind::Floor:
            if (along > floorDot || (along == floorDot && lower(candidate.entity, out.floorEntity))) {
                floorDot = along;
                out.floorNormal = unit;
                out.floorEntity = candidate.entity;
            }
            out.floor = true;
            break;
        case ContactSurface::Kind::Ceiling:
            out.ceiling = true;
            break;
        case ContactSurface::Kind::Wall: {
            const float vertical = std::fabs(along);
            if (vertical < wallDot || (vertical == wallDot && lower(candidate.entity, wallEntity))) {
                wallDot = vertical;
                out.wallNormal = unit;
                wallEntity = candidate.entity;
            }
            out.wall = true;
            break;
        }
        }
    }
};

} // namespace

float ContactSurface::SlopeCosine(float maxSlopeDegrees) {
    const float degrees = std::isfinite(maxSlopeDegrees) ? std::min(std::max(maxSlopeDegrees, 0.0f), 89.0f) : 46.0f;
    return DetMath::cos(glm::radians(degrees));
}

ContactSurface::Kind ContactSurface::KindOf(const glm::vec3& normal, const glm::vec3& up, float cosLimit) {
    const float along = glm::dot(normal, unitUp(up));
    if (along >= cosLimit) return Kind::Floor;
    if (along <= -cosLimit) return Kind::Ceiling;
    return Kind::Wall;
}

ContactSurface::Surfaces ContactSurface::Classify(const std::vector<PhysicsSystem::Contact>& contacts, entt::entity self, const glm::vec3& up, float maxSlopeDegrees,
                                                  const entt::registry* ids) {
    Collector collector;
    collector.up = unitUp(up);
    collector.cosLimit = SlopeCosine(maxSlopeDegrees);
    collector.ids = ids;
    for (const PhysicsSystem::Contact& contact : contacts) {
        if (contact.isTrigger) continue;
        // The normal runs from a toward b: for self as a the obstacle is b and the surface normal is -normal, for self as b it is +normal.
        if (contact.a == self && contact.b != self) collector.add({-contact.normal, contact.b});
        else if (contact.b == self && contact.a != self) collector.add({contact.normal, contact.a});
    }
    return collector.out;
}

ContactSurface::Surfaces ContactSurface::Classify(const std::vector<ContactTracker::Event>& events, const glm::vec3& up, float maxSlopeDegrees, const entt::registry* ids) {
    Collector collector;
    collector.up = unitUp(up);
    collector.cosLimit = SlopeCosine(maxSlopeDegrees);
    collector.ids = ids;
    for (const ContactTracker::Event& event : events) {
        if (event.isTrigger || event.phase == ContactTracker::Phase::Exit) continue;
        // An event's normal already points away from its reader, toward the obstacle: the surface normal is -normal for every event, whichever side the reader was.
        collector.add({-event.normal, event.other});
    }
    return collector.out;
}

} // namespace Supersonic
