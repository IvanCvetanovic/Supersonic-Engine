#include "core/HitboxSystem.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/Activation.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/ColliderGeometry.hpp"
#include "core/CollisionSAT.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/Skeleton.hpp"
#include "core/EntityIds.hpp"
#include "core/RayGeometry.hpp"
#include "core/SimAnimator.hpp"
#include "core/SocketSystem.hpp"
#include "core/TransformSystem.hpp"

namespace Supersonic {

namespace {

// Below this a column of a world matrix is no direction (ColliderGeometry's own threshold).
constexpr float kCollapsed = 1.0e-6f;

bool finite(float value) { return std::isfinite(value); }
bool finite3(const glm::vec3& v) { return finite(v.x) && finite(v.y) && finite(v.z); }
bool positive(float value) { return finite(value) && value > 0.0f; }

// The sizes a zone's shape reads must be there.
bool sized(const Hitbox& box) {
    switch (box.shape) {
    case HitboxShape::Sphere: return positive(box.radius);
    case HitboxShape::Capsule: return positive(box.radius) && finite(box.height);
    case HitboxShape::Box: return positive(box.halfExtent.x) && positive(box.halfExtent.y) && positive(box.halfExtent.z);
    }
    return false;
}

// Places `box` in the frame `frame` (entity, joint and offset composed). False for a frame that is no frame.
bool place(const Hitbox& box, const glm::mat4& frame, HitShape& shape) {
    const glm::vec3 centre(frame[3]);
    float length[3];
    for (int axis = 0; axis < 3; ++axis) {
        length[axis] = glm::length(glm::vec3(frame[axis]));
        if (!(finite(length[axis]) && length[axis] > kCollapsed)) return false;
    }
    if (!finite3(centre)) return false;
    shape.shape = box.shape;
    shape.centre = centre;
    switch (box.shape) {
    case HitboxShape::Sphere: {
        SphereColliderComponent sphere;
        sphere.radius = box.radius;
        const ColliderGeometry::SpherePlacement placed = ColliderGeometry::PlaceSphere(frame, sphere);
        shape.endA = shape.endB = placed.centre;
        shape.radius = placed.radius;
        break;
    }
    case HitboxShape::Capsule: {
        CapsuleColliderComponent capsule;
        capsule.radius = box.radius;
        capsule.height = box.height;
        const ColliderGeometry::CapsulePlacement placed = ColliderGeometry::PlaceCapsule(frame, capsule);
        shape.endA = placed.a;
        shape.endB = placed.b;
        shape.radius = placed.radius;
        break;
    }
    case HitboxShape::Box: {
        // The ray test wants axes at right angles: the columns, made so in order (a scale that skews them errs as a box collider does).
        const glm::vec3 x = glm::vec3(frame[0]) / length[0];
        glm::vec3 y = glm::vec3(frame[1]) - x * glm::dot(glm::vec3(frame[1]), x);
        const float yLength = glm::length(y);
        if (!(finite(yLength) && yLength > kCollapsed)) return false;
        y /= yLength;
        shape.axes = glm::mat3(x, y, glm::cross(x, y));
        shape.halfExtent = glm::vec3(box.halfExtent.x * length[0], box.halfExtent.y * length[1], box.halfExtent.z * length[2]);
        break;
    }
    }
    return true;
}

// The ray against one zone. `direction` is unit.
RayGeometry::Hit rayAgainst(const HitShape& shape, const glm::vec3& origin, const glm::vec3& direction, float maxDistance) {
    if (shape.shape == HitboxShape::Box) return RayGeometry::RayObb(origin, direction, maxDistance, shape.centre, shape.axes, shape.halfExtent);
    return RayGeometry::RayCapsule(origin, direction, maxDistance, shape.endA, shape.endB, shape.radius);
}

bool unitDirection(const glm::vec3& direction, glm::vec3& unit) {
    const float length = glm::length(direction);
    if (!positive(length)) return false;
    unit = direction / length;
    return true;
}

bool seen(const HitShape& shape, const QueryFilter& filter) {
    return (filter.layerMask & shape.layer) != 0u && (filter.ignore == entt::null || shape.entity != filter.ignore);
}

HitboxHit hitOf(const HitShape& shape, const RayGeometry::Hit& hit, const glm::vec3& origin, const glm::vec3& unit) {
    HitboxHit out;
    out.hit = true;
    out.entity = shape.entity;
    out.hitbox = shape.index;
    out.group = shape.group;
    out.damage = shape.damage;
    out.distance = hit.t;
    out.point = origin + unit * hit.t;
    out.normal = hit.normal;
    out.startsInside = hit.startsInside;
    return out;
}

// The point of a zone nearest `from`.
struct Nearest {
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    float distance{0.0f};
    bool inside{true};
};

Nearest nearestTo(const HitShape& shape, const glm::vec3& from) {
    // The nearest point of the shape's core (a segment for a sphere or a capsule, the whole box), and how far out of the core the surface is.
    glm::vec3 core;
    float skin = 0.0f;
    if (shape.shape == HitboxShape::Box) {
        const glm::vec3 local = glm::transpose(shape.axes) * (from - shape.centre);
        const glm::vec3 held = glm::clamp(local, -shape.halfExtent, shape.halfExtent);
        // A point the clamp leaves where it is is inside; asked so, and not of the distance, which a turned box's rounding leaves above 0.
        core = local == held ? from : shape.centre + shape.axes * held;
    } else {
        core = CollisionSAT::ClosestPointOnSegment(shape.endA, shape.endB, from);
        skin = shape.radius;
    }
    Nearest out;
    out.point = from;
    const glm::vec3 away = from - core;
    const float length = glm::length(away);
    if (!(length > skin)) return out;
    out.inside = false;
    out.normal = away / length;
    out.point = core + out.normal * skin;
    out.distance = length - skin;
    return out;
}

std::uint64_t generationOf(const entt::registry& registry) {
    const auto* generation = registry.ctx().find<const SceneGeneration>();
    return generation != nullptr ? generation->value : 0;
}

// The zones a query with this filter may meet: all of them, less those under the ignored entity.
std::vector<HitShape> zonesFor(entt::registry& registry, const QueryFilter& filter) {
    std::vector<HitShape> shapes;
    HitboxSystem::Gather(registry, shapes);
    if (filter.ignore != entt::null) {
        shapes.erase(std::remove_if(shapes.begin(), shapes.end(),
                                    [&](const HitShape& shape) { return TransformSystem::IsDescendantOf(registry, shape.entity, filter.ignore); }),
                     shapes.end());
    }
    return shapes;
}

} // namespace

std::size_t HitboxSystem::Shapes(entt::registry& registry, entt::entity entity, std::vector<HitShape>& out) {
    if (!registry.valid(entity)) return 0;
    const auto* set = registry.try_get<HitboxSetComponent>(entity);
    const auto* mesh = registry.try_get<MeshComponent>(entity);
    if (set == nullptr || set->hitboxes.empty() || mesh == nullptr || !Activation::IsActive(registry, entity)) return 0;
    AnimationLibrary* const* slot = registry.ctx().find<AnimationLibrary*>();
    AnimationLibrary* library = slot != nullptr ? *slot : nullptr;
    if (library == nullptr) return 0;
    const Skeleton* skeleton = library->GetSkeleton(library->Acquire(mesh->filePath));
    if (skeleton == nullptr || skeleton->empty()) return 0;

    // The zones that have a joint and a size, and the joints they ask for. One call poses them all: the joints no zone names are not sampled.
    std::vector<std::uint32_t> index;
    std::vector<std::uint32_t> joints;
    for (std::size_t i = 0; i < set->hitboxes.size() && i < kMaxHitboxes; ++i) {
        const Hitbox& box = set->hitboxes[i];
        const int joint = SocketSystem::FindJoint(*skeleton, box.joint);
        if (joint < 0 || !sized(box)) continue;
        index.push_back(static_cast<std::uint32_t>(i));
        joints.push_back(static_cast<std::uint32_t>(joint));
    }
    if (joints.empty()) return 0;
    std::vector<glm::mat4> models(joints.size());
    if (SimAnimationSystem::JointModelMatrices(registry, entity, joints.data(), joints.size(), models.data()) != joints.size()) return 0;

    const glm::mat4 world = TransformSystem::CurrentWorldMatrix(registry, entity);
    const std::uint64_t id = static_cast<std::uint64_t>(EntityIds::Of(registry, entity));
    std::size_t made = 0;
    for (std::size_t i = 0; i < index.size(); ++i) {
        const Hitbox& box = set->hitboxes[index[i]];
        TransformComponent local;
        local.position = box.offset;
        local.rotation = box.rotation;
        HitShape shape;
        if (!place(box, world * models[i] * local.getModelMatrix(), shape)) continue;
        shape.entity = entity;
        shape.id = id;
        shape.index = index[i];
        shape.group = box.group;
        shape.damage = box.damage;
        shape.layer = box.layer;
        out.push_back(shape);
        ++made;
    }
    return made;
}

void HitboxSystem::Gather(entt::registry& registry, std::vector<HitShape>& out) {
    const auto view = registry.view<const HitboxSetComponent>();
    std::vector<entt::entity> entities(view.begin(), view.end());
    std::sort(entities.begin(), entities.end(), [&](entt::entity a, entt::entity b) { return EntityIds::Before(registry, a, b); });
    for (const entt::entity entity : entities) Shapes(registry, entity, out);
}

HitboxHit HitboxSystem::Cast(const std::vector<HitShape>& shapes, const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
                             const QueryFilter& filter) {
    HitboxHit best;
    glm::vec3 unit;
    if (!unitDirection(direction, unit)) return best;
    for (const HitShape& shape : shapes) {
        if (!seen(shape, filter)) continue;
        const RayGeometry::Hit hit = rayAgainst(shape, origin, unit, maxDistance);
        if (!hit.hit || (hit.startsInside && !filter.hitFromInside)) continue;
        if (!best.hit || hit.t < best.distance) best = hitOf(shape, hit, origin, unit);
    }
    return best;
}

void HitboxSystem::CastAll(const std::vector<HitShape>& shapes, const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
                           const QueryFilter& filter, std::vector<HitboxHit>& out) {
    glm::vec3 unit;
    if (!unitDirection(direction, unit)) return;
    const std::size_t from = out.size();
    for (const HitShape& shape : shapes) {
        if (!seen(shape, filter)) continue;
        const RayGeometry::Hit hit = rayAgainst(shape, origin, unit, maxDistance);
        if (!hit.hit || (hit.startsInside && !filter.hitFromInside)) continue;
        out.push_back(hitOf(shape, hit, origin, unit));
    }
    std::stable_sort(out.begin() + static_cast<std::ptrdiff_t>(from), out.end(),
                     [](const HitboxHit& a, const HitboxHit& b) { return a.distance < b.distance; });
}

HitboxHit HitboxSystem::RaycastHitboxes(entt::registry& registry, const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
                                        const QueryFilter& filter) {
    HitboxHit hit = Cast(zonesFor(registry, filter), origin, direction, maxDistance, filter);
    if (hit.hit) hit.surface = PhysicsSystem::SurfaceOf(registry, hit.entity);
    return hit;
}

void HitboxSystem::RaycastHitboxesAll(entt::registry& registry, const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
                                      const QueryFilter& filter, std::vector<HitboxHit>& out) {
    const std::size_t from = out.size();
    CastAll(zonesFor(registry, filter), origin, direction, maxDistance, filter, out);
    for (std::size_t i = from; i < out.size(); ++i) out[i].surface = PhysicsSystem::SurfaceOf(registry, out[i].entity);
}

void HitboxSystem::Overlap(const std::vector<HitShape>& shapes, const glm::vec3& centre, float radius, const QueryFilter& filter,
                           std::vector<HitboxOverlap>& out) {
    if (!finite3(centre) || !(radius > 0.0f)) return;
    const std::size_t from = out.size();
    for (const HitShape& shape : shapes) {
        if (!seen(shape, filter)) continue;
        const Nearest nearest = nearestTo(shape, centre);
        if (!(nearest.distance <= radius)) continue;
        HitboxOverlap found;
        found.entity = shape.entity;
        found.hitbox = shape.index;
        found.group = shape.group;
        found.damage = shape.damage;
        found.point = nearest.point;
        found.normal = nearest.normal;
        found.distance = nearest.distance;
        found.inside = nearest.inside;
        out.push_back(found);
    }
    std::stable_sort(out.begin() + static_cast<std::ptrdiff_t>(from), out.end(),
                     [](const HitboxOverlap& a, const HitboxOverlap& b) { return a.distance < b.distance; });
}

void HitboxSystem::OverlapSphereHitboxes(entt::registry& registry, const glm::vec3& centre, float radius, const QueryFilter& filter,
                                         std::vector<HitboxOverlap>& out) {
    const std::size_t from = out.size();
    Overlap(zonesFor(registry, filter), centre, radius, filter, out);
    for (std::size_t i = from; i < out.size(); ++i) out[i].surface = PhysicsSystem::SurfaceOf(registry, out[i].entity);
}

void HitboxSystem::Record(entt::registry& registry, std::uint64_t tick) {
    HitboxHistory* history = registry.ctx().find<HitboxHistory>();
    const auto* pool = std::as_const(registry).storage<HitboxSetComponent>();
    // A registry that never had a set is left alone. One that had goes on recording that there is nothing: the ticks before are still wanted.
    if (history == nullptr) {
        if (pool == nullptr || pool->empty()) return;
        history = &registry.ctx().emplace<HitboxHistory>();
    }

    const std::uint64_t generation = generationOf(registry);
    if (history->m_generation != generation || (!history->m_ticks.empty() && tick <= history->m_ticks.back().tick)) history->m_ticks.clear();
    history->m_generation = generation;

    HitboxSnapshot snapshot;
    snapshot.tick = tick;
    Gather(registry, snapshot.shapes);
    history->m_ticks.push_back(std::move(snapshot));
    while (history->m_ticks.size() > kHitboxHistoryTicks) history->m_ticks.pop_front();
}

const HitboxHistory* HitboxSystem::History(const entt::registry& registry) {
    const HitboxHistory* history = registry.ctx().find<const HitboxHistory>();
    return history != nullptr && history->m_generation == generationOf(registry) ? history : nullptr;
}

std::vector<Hitbox> HitboxSystem::GenerateFromSkeleton(const Skeleton& skeleton) {
    std::vector<Hitbox> boxes;
    for (const Joint& child : skeleton.joints) {
        if (child.parent < 0 || static_cast<std::size_t>(child.parent) >= skeleton.joints.size() || boxes.size() >= kMaxHitboxes) continue;
        const Joint& parent = skeleton.joints[static_cast<std::size_t>(child.parent)];
        // A zone names its joint: a parent without a name, or whose name means an earlier joint, cannot be named.
        if (SocketSystem::FindJoint(skeleton, parent.name) != child.parent) continue;
        // Where the child is in the parent's joint space, in the bind pose: the space a zone's offset is in.
        const glm::vec3 to(parent.inverseBind * glm::inverse(child.inverseBind)[3]);
        const float length = glm::length(to);
        if (!(finite(length) && length > 1.0e-5f)) continue;
        const glm::vec3 along = to / length;

        Hitbox box;
        box.joint = parent.name;
        box.shape = HitboxShape::Capsule;
        box.offset = to * 0.5f;
        // The turn that carries a capsule's +Y to the bone: Rx(a) * Rz(c) applied to (0, 1, 0) is (-sin c, cos a cos c, sin a cos c).
        box.rotation.z = DetMath::asin(std::clamp(-along.x, -1.0f, 1.0f));
        box.rotation.x = DetMath::atan2(along.z, along.y);
        box.radius = 0.2f * length;
        box.height = length + 2.0f * box.radius;
        boxes.push_back(std::move(box));
    }
    return boxes;
}

} // namespace Supersonic
