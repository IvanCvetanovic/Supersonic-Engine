#include "core/Formations.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <numeric>
#include <set>
#include <tuple>
#include <utility>

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"

namespace Supersonic {

namespace {

constexpr float kPi = 3.14159265358979323846f;

bool finite(const glm::vec2& v) { return std::isfinite(v.x) && std::isfinite(v.y); }

// The smallest number of files that squares to hold `count`.
uint32_t squareSide(uint32_t count) {
    uint32_t side = 1;
    while (static_cast<uint64_t>(side) * side < count) ++side;
    return side;
}

// Ranks of at most `inRank(r)` units, each centred on the middle of the shape, `spacing` apart behind the front; then centred on the mean.
std::vector<FormationSlot> ranks(uint32_t count, float spacing, const std::function<uint32_t(uint32_t)>& inRank) {
    std::vector<FormationSlot> slots;
    slots.reserve(count);
    for (uint32_t rank = 0; slots.size() < count; ++rank) {
        const uint32_t held = std::min(std::max(1u, inRank(rank)), count - static_cast<uint32_t>(slots.size()));
        for (uint32_t file = 0; file < held; ++file) {
            const float across = (static_cast<float>(file) - 0.5f * static_cast<float>(held - 1u)) * spacing;
            slots.push_back({glm::vec2(across, -static_cast<float>(rank) * spacing), rank});
        }
    }
    glm::vec2 mean(0.0f);
    for (const FormationSlot& slot : slots) mean += slot.offset;
    mean /= static_cast<float>(count);
    for (FormationSlot& slot : slots) slot.offset -= mean;
    return slots;
}

std::vector<FormationSlot> ring(uint32_t count, float spacing) {
    std::vector<FormationSlot> slots(count);
    if (count < 2u) return slots;
    const float radius = spacing / (2.0f * DetMath::sin(kPi / static_cast<float>(count)));
    for (uint32_t i = 0; i < count; ++i) {
        float s = 0.0f;
        float c = 1.0f;
        DetMath::sincos(2.0f * kPi * static_cast<float>(i) / static_cast<float>(count), s, c);
        slots[i].offset = glm::vec2(radius * s, radius * c);
    }
    return slots;
}

std::vector<FormationSlot> custom(const std::vector<glm::vec2>& offsets, uint32_t count) {
    std::vector<FormationSlot> slots;
    if (offsets.size() < count) return slots;
    for (uint32_t i = 0; i < count; ++i) {
        if (!finite(offsets[i])) return {};
        slots.push_back({offsets[i], 0u});
    }
    // A rank is the units as far forward as one another; front first.
    std::vector<float> depths;
    for (const FormationSlot& slot : slots) depths.push_back(slot.offset.y);
    std::sort(depths.begin(), depths.end(), [](float a, float b) { return a > b; });
    depths.erase(std::unique(depths.begin(), depths.end()), depths.end());
    for (FormationSlot& slot : slots) {
        slot.rank = static_cast<uint32_t>(std::lower_bound(depths.begin(), depths.end(), slot.offset.y, [](float a, float b) { return a > b; }) - depths.begin());
    }
    return slots;
}

} // namespace

std::vector<FormationSlot> FormationSlots(const FormationTemplate& shape, uint32_t count) {
    if (count == 0u) return {};
    if (shape.shape == FormationShape::Custom) return custom(shape.offsets, count);
    if (!(shape.spacing > 0.0f) || !std::isfinite(shape.spacing)) return {};
    switch (shape.shape) {
    case FormationShape::Line: return ranks(count, shape.spacing, [&](uint32_t) { return shape.columns != 0u ? shape.columns : count; });
    case FormationShape::Column: return ranks(count, shape.spacing, [&](uint32_t) { return shape.columns != 0u ? shape.columns : 1u; });
    case FormationShape::Box: {
        const uint32_t side = shape.columns != 0u ? shape.columns : squareSide(count);
        return ranks(count, shape.spacing, [side](uint32_t) { return side; });
    }
    case FormationShape::Wedge: return ranks(count, shape.spacing, [](uint32_t rank) { return rank + 1u; });
    case FormationShape::Circle: return ring(count, shape.spacing);
    case FormationShape::Custom: break;
    }
    return {};
}

glm::vec2 FormationSlotPosition(NavBounds::Plane plane, const glm::vec2& leader, const glm::vec2& heading, const glm::vec2& offset) {
    // Seen from above, XZ is left-handed in (x, z) and XY is not, so right is the other perpendicular.
    const glm::vec2 right = plane == NavBounds::Plane::XY ? glm::vec2(heading.y, -heading.x) : glm::vec2(-heading.y, heading.x);
    return leader + right * offset.x + heading * offset.y;
}

// ---- the store -----------------------------------------------------------------------------------------------------------------------------

namespace {

bool finite3(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

glm::vec2 planar(NavBounds::Plane plane, const glm::vec3& world) {
    return plane == NavBounds::Plane::XY ? glm::vec2(world.x, world.y) : glm::vec2(world.x, world.z);
}

// Whether the unit can be a member: there, switched on, with an agent and a place.
bool canBeMember(const entt::registry& registry, entt::entity entity) {
    if (!registry.valid(entity) || !registry.all_of<NavAgentComponent, TransformComponent>(entity)) return false;
    if (Activation::Any(registry) && !Activation::IsActive(registry, entity)) return false;
    return finite3(registry.get<TransformComponent>(entity).position);
}

// The way a unit faces in the plane: its heading once it has one, else its yaw.
glm::vec2 facingOf(const entt::registry& registry, entt::entity entity, NavBounds::Plane plane) {
    const glm::vec2 heading = registry.get<NavAgentComponent>(entity).state.heading;
    if (heading != glm::vec2(0.0f)) return heading;
    const glm::vec3 rotation = registry.get<TransformComponent>(entity).rotation;
    float s = 0.0f;
    float c = 1.0f;
    DetMath::sincos(plane == NavBounds::Plane::XY ? rotation.z : rotation.y, s, c);
    return plane == NavBounds::Plane::XY ? glm::vec2(c, s) : glm::vec2(s, c);
}

// Which member takes which slot. `positions[i]` is member i's place in the plane, members in ascending unit id.
void assignSlots(Formation& formation, const std::vector<glm::vec2>& positions, NavBounds::Plane plane, const FormationSettings& settings) {
    const uint32_t count = static_cast<uint32_t>(formation.members.size());
    const std::vector<FormationSlot> slots = FormationSlots(formation.shape, count);
    if (slots.size() != count) return;
    formation.assignedHeading = formation.heading;
    formation.reassign = false;

    if (count <= settings.smallGroup) {
        // Each slot, in template order, takes the nearest unit not yet taken; a tie goes to the lower id, which is met first.
        std::vector<char> taken(count, 0);
        for (uint32_t slot = 0; slot < count; ++slot) {
            const glm::vec2 at = FormationSlotPosition(plane, formation.leader, formation.heading, slots[slot].offset);
            uint32_t best = count;
            float bestDistance = 0.0f;
            for (uint32_t i = 0; i < count; ++i) {
                if (taken[i] != 0) continue;
                const glm::vec2 to = positions[i] - at;
                const float distance = to.x * to.x + to.y * to.y;
                if (best == count || distance < bestDistance) {
                    best = i;
                    bestDistance = distance;
                }
            }
            taken[best] = 1;
            formation.members[best].slot = slot;
        }
        return;
    }

    // A large group: units and slots in the order of their projections on the formation's axes, and paired, so that no two paths cross.
    const glm::vec2 right = FormationSlotPosition(plane, glm::vec2(0.0f), formation.heading, glm::vec2(1.0f, 0.0f));
    const auto across = [&](uint32_t i) {
        const glm::vec2 from = positions[i] - formation.leader;
        return from.x * right.x + from.y * right.y;
    };
    const auto ahead = [&](uint32_t i) {
        const glm::vec2 from = positions[i] - formation.leader;
        return from.x * formation.heading.x + from.y * formation.heading.y;
    };
    std::vector<uint32_t> order(count);
    std::iota(order.begin(), order.end(), 0u);

    if (formation.shape.shape == FormationShape::Circle) {
        // Slot i is at 2 pi i / count clockwise from the front, so the units go by their own angle, measured from half a sector before the front
        // so that no unit on the front is split from its neighbours.
        std::vector<float> angle(count);
        const float half = kPi / static_cast<float>(count);
        for (uint32_t i = 0; i < count; ++i) {
            float a = DetMath::atan2(across(i), ahead(i)) + half;
            if (a < 0.0f) a += 2.0f * kPi;
            angle[i] = a;
        }
        std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return std::tie(angle[a], a) < std::tie(angle[b], b); });
        for (uint32_t slot = 0; slot < count; ++slot) formation.members[order[slot]].slot = slot;
        return;
    }

    std::vector<float> f(count);
    std::vector<float> r(count);
    for (uint32_t i = 0; i < count; ++i) {
        f[i] = ahead(i);
        r[i] = across(i);
    }
    // Front first; then a rank at a time, left to right. `a` and `b` are member indices, which are in the order of the unit ids.
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return std::make_tuple(-f[a], r[a], a) < std::make_tuple(-f[b], r[b], b); });
    std::vector<uint32_t> bySlot(count);
    std::iota(bySlot.begin(), bySlot.end(), 0u);
    std::sort(bySlot.begin(), bySlot.end(), [&](uint32_t a, uint32_t b) {
        return std::tie(slots[a].rank, slots[a].offset.x, a) < std::tie(slots[b].rank, slots[b].offset.x, b);
    });
    for (uint32_t first = 0; first < count;) {
        uint32_t end = first + 1;
        while (end < count && slots[bySlot[end]].rank == slots[bySlot[first]].rank) ++end;
        std::sort(order.begin() + first, order.begin() + end, [&](uint32_t a, uint32_t b) { return std::tie(r[a], a) < std::tie(r[b], b); });
        for (uint32_t k = first; k < end; ++k) formation.members[order[k]].slot = bySlot[k];
        first = end;
    }
}

// A group taken back into the formation's charge: what it handed out is forgotten, and the leader goes to the members.
void takeBack(Formation& formation) {
    formation.placed = false;
    formation.reassign = true;
    formation.leaderThere = false;
    formation.snapHeading = formation.hasGoal;
    formation.route.clear();
    formation.cursor = 0;
    for (FormationMember& member : formation.members) member.issued = false;
}

} // namespace

Formation* FormationStore::find(uint32_t group) {
    const auto found = m_groups.find(group);
    return found == m_groups.end() ? nullptr : &found->second;
}

const Formation* FormationStore::Find(uint32_t group) const {
    const auto found = m_groups.find(group);
    return found == m_groups.end() ? nullptr : &found->second;
}

uint32_t FormationStore::GroupOf(EntityIds::Id unit) const {
    for (const auto& [id, formation] : m_groups) {
        for (const FormationMember& member : formation.members) {
            if (member.unit == unit) return id;
        }
    }
    return 0;
}

std::vector<uint32_t> FormationStore::Groups() const {
    std::vector<uint32_t> out;
    out.reserve(m_groups.size());
    for (const auto& [id, formation] : m_groups) out.push_back(id);
    return out;
}

void FormationStore::Clear() { m_groups.clear(); }

void FormationStore::leave(EntityIds::Id unit) {
    for (auto it = m_groups.begin(); it != m_groups.end();) {
        Formation& formation = it->second;
        const auto held = std::find_if(formation.members.begin(), formation.members.end(), [unit](const FormationMember& m) { return m.unit == unit; });
        if (held != formation.members.end()) {
            formation.members.erase(held);
            formation.reassign = true;
        }
        it = formation.members.empty() ? m_groups.erase(it) : std::next(it);
    }
}

bool FormationStore::Release(EntityIds::Id unit) {
    if (GroupOf(unit) == 0) return false;
    leave(unit);
    return true;
}

uint32_t FormationStore::Form(entt::registry& registry, std::span<const entt::entity> units, const FormationTemplate& shape) {
    std::vector<entt::entity> taken;
    std::set<entt::entity> seen;
    for (const entt::entity unit : units) {
        if (canBeMember(registry, unit) && seen.insert(unit).second) taken.push_back(unit);
    }
    if (taken.empty() || taken.size() > kMaxMembers || m_groups.size() >= kMaxGroups ||
        FormationSlots(shape, static_cast<uint32_t>(taken.size())).empty()) {
        return 0;
    }
    Formation formation;
    formation.shape = shape;
    for (const entt::entity unit : taken) formation.members.push_back(FormationMember{EntityIds::Assign(registry, unit)});
    std::sort(formation.members.begin(), formation.members.end(), [](const FormationMember& a, const FormationMember& b) { return a.unit < b.unit; });
    for (const FormationMember& member : formation.members) leave(member.unit);
    formation.id = m_next++;
    const uint32_t id = formation.id;
    m_groups.emplace(id, std::move(formation));
    return id;
}

bool FormationStore::Move(uint32_t group, const glm::vec3& goal) {
    Formation* formation = find(group);
    if (formation == nullptr || !finite3(goal)) return false;
    formation->goal = goal;
    formation->hasGoal = true;
    formation->leaderThere = false;
    formation->snapHeading = true;
    formation->route.clear();
    formation->cursor = 0;
    if (formation->status == FormationStatus::Broken) takeBack(*formation);
    formation->status = FormationStatus::Moving;
    return true;
}

bool FormationStore::Stop(uint32_t group) {
    Formation* formation = find(group);
    if (formation == nullptr) return false;
    formation->hasGoal = false;
    formation->leaderThere = false;
    formation->snapHeading = false;
    formation->route.clear();
    formation->cursor = 0;
    if (formation->status != FormationStatus::Broken) formation->status = FormationStatus::Holding;
    return true;
}

bool FormationStore::SetShape(uint32_t group, const FormationTemplate& shape) {
    Formation* formation = find(group);
    if (formation == nullptr || FormationSlots(shape, static_cast<uint32_t>(formation->members.size())).empty()) return false;
    formation->shape = shape;
    formation->reassign = true;
    return true;
}

bool FormationStore::Break(uint32_t group) {
    Formation* formation = find(group);
    if (formation == nullptr) return false;
    formation->status = FormationStatus::Broken;
    return true;
}

bool FormationStore::Reform(uint32_t group) {
    Formation* formation = find(group);
    if (formation == nullptr) return false;
    formation->status = formation->hasGoal ? FormationStatus::Moving : FormationStatus::Holding;
    takeBack(*formation);
    return true;
}

bool FormationStore::Disband(uint32_t group) { return m_groups.erase(group) != 0; }

void FormationStore::Update(entt::registry& registry, const NavAgentWorld& world, float dt) {
    if (!(dt > 0.0f) || !std::isfinite(dt)) return;
    const NavBounds::Plane plane = world.bounds.plane;
    for (auto it = m_groups.begin(); it != m_groups.end();) {
        Formation& formation = it->second;
        std::vector<entt::entity> entities;
        std::vector<FormationMember> members;
        for (const FormationMember& member : formation.members) {
            const entt::entity entity = EntityIds::Find(registry, member.unit);
            if (entity == entt::null || !canBeMember(registry, entity)) {
                formation.reassign = true;
                continue;
            }
            members.push_back(member);
            entities.push_back(entity);
        }
        formation.members = std::move(members);
        if (formation.members.empty()) {
            it = m_groups.erase(it);
            continue;
        }
        ++it;
        if (formation.status == FormationStatus::Broken) continue;

        std::vector<glm::vec2> positions;
        positions.reserve(entities.size());
        for (const entt::entity entity : entities) positions.push_back(planar(plane, registry.get<TransformComponent>(entity).position));

        if (!formation.placed) {
            glm::vec2 middle(0.0f);
            for (const glm::vec2& at : positions) middle += at;
            formation.leader = middle / static_cast<float>(positions.size());
            formation.heading = facingOf(registry, entities.front(), plane);
            formation.placed = true;
            formation.reassign = true;
        }
        const float turned = formation.heading.x * formation.assignedHeading.x + formation.heading.y * formation.assignedHeading.y;
        if (formation.reassign || turned < DetMath::cos(std::max(0.0f, m_settings.reassignAngle))) {
            assignSlots(formation, positions, plane, m_settings);
        }
    }
}

} // namespace Supersonic
