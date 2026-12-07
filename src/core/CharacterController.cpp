#include "core/CharacterController.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <unordered_set>

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/ContactSurface.hpp"
#include "core/EntityIds.hpp"
#include "core/Log.hpp"
#include "core/OneWay.hpp"
#include "core/TileGrid.hpp"

namespace Supersonic {

namespace {

// Every number below is a decision, and each says what it is for. None is a setting: the settings are the component's.

// A motion shorter than this is no motion (the slide loop ends, a step is not tried).
constexpr float kMinMotion = 1.0e-6f;

// A cast from where the character stands is asked about the collider fattened by the skin; the collider itself may be this much INSIDE what it touches (the cast's resting band is
// the skin plus this) before the controller calls it an overlap and pushes it out. A millimetre: what a cast leaves at a contact is a tolerance of 0.1 mm.
constexpr float kRestSlack = 1.0e-3f;

// The most a Move pushes a character out of what it starts inside, metres, and the most passes of that: a character put 10 cm into a wall is out in a tick or two, one put deep into a
// thick wall is walked out over several ticks and never thrown across it.
constexpr float kMaxDepenetration = 0.5f;
constexpr int kMaxDepenetrationPasses = 4;

// How far below it a character that was not grounded looks for ground to say it is standing (it is not moved there: only a grounded one is snapped).
constexpr float kGroundProbe = 0.004f;

// A horizontal speed under this is no walking (an idle character on a slope is held), and a rise slower than this is no jump.
constexpr float kIdleSpeed = 1.0e-4f;
constexpr float kRiseSpeed = 1.0e-3f;

// The hard cap on casts in one Move: the slide limit, the depenetration passes and a margin.
constexpr int kMaxCasts = 40;

// A contact with a vertical face (a normal within this of horizontal, as a cosine against `up`) whose point lies no higher than this above the lowest plane of the cast shape is the edge of
// the floor the character stands on and not a wall: the next tile's side face, the lip of a platform. The fattened collider of a character at rest has its bottom plane IN the floor's plane
// (to a ten-millionth: the skin is what holds it a skin above the floor, and the fat shape reaches the floor), the edge where the next tile begins lies in it, and the cast's tolerance (0.1 mm
// and up) calls a shape a ten-millionth above an edge touching: a box met that edge as a wall at every seam of a floor of tiles and stopped dead, where a capsule's round bottom met it with
// an upward normal. Two millimetres, twice the controller's own resting slack.
constexpr float kVerticalFace = 0.02f;
constexpr float kFootBand = 2.0e-3f;

// Two hits whose distances are within this tie, and the lower entity wins (EntityIds::Before: the lower stable id, the index only between entities that have none).
constexpr float kTieDistance = 1.0e-5f;

// How many nearest hits a cast asks for so that a tie can be broken. Eight is plenty for a floor; when the eighth still ties with the first, the cut was made in the order the walk
// gathered the colliders (creation history) and could have dropped the lowest id, so the cast is asked again for every hit.
constexpr size_t kTieCandidates = 8;

// The warnings logged, once per (entity, reason, scene). The scene is the registry's SceneGeneration (a load, a Stop, an undo bump it): a handle is reused by the next load of the same
// scene, so a memory of the entity alone said nothing the second time the same mistake was made. The memory is BOUNDED, as ScriptEngine's scriptLayerMask set is: when it is full it is
// forgotten, so that a game that makes a thousand mistakes costs a bounded set and some repeats, and not a set that grows with the run. Not thread-safe, and nothing here runs on a worker.
constexpr size_t kMaxWarned = 64;

std::unordered_set<uint64_t>& warned() {
    static std::unordered_set<uint64_t> keys;
    return keys;
}
int g_warnings = 0;

void warnOnce(const entt::registry& registry, entt::entity entity, int reason, const char* text) {
    const auto* scene = registry.ctx().find<SceneGeneration>();
    const uint64_t generation = scene != nullptr ? (scene->value & 0xFFFFFFull) : 0ull;
    const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(entity)) << 32) | (generation << 8) | static_cast<uint64_t>(reason);
    if (warned().count(key) != 0) return;
    if (warned().size() >= kMaxWarned) warned().clear();
    warned().insert(key);
    ++g_warnings;
    SUPERSONIC_LOG_WARN("CharacterController") << text << std::endl;
}

bool finite3(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// The numbers of a collider that PhysicsShape::OfEntity placed: its axes are numbers whenever it answers (it refuses a placement whose axes are not), its centre, radius and extents may not be.
bool finiteShape(const PhysicsShape& shape) {
    return finite3(shape.centre) && std::isfinite(shape.radius) && std::isfinite(shape.height) && finite3(shape.halfExtent);
}

glm::vec3 unitUp(const glm::vec3& up) {
    const float length = glm::length(up);
    if (!std::isfinite(length) || length < 1.0e-6f) return glm::vec3(0.0f, 1.0f, 0.0f);
    return up / length;
}

bool hasParent(const entt::registry& registry, entt::entity entity) {
    const auto* hierarchy = registry.try_get<HierarchyComponent>(entity);
    return hierarchy != nullptr && hierarchy->parent != entt::null && registry.valid(hierarchy->parent);
}

// How far below its centre a shape reaches along -up: a sphere its radius, a capsule its radius and the tilt of its segment, a box the sum of its half extents along its own axes.
float reachDown(const PhysicsShape& shape, const glm::vec3& up) {
    switch (shape.kind) {
    case PhysicsShape::Kind::Sphere: return shape.radius;
    case PhysicsShape::Kind::Capsule: {
        const float halfSegment = std::max(shape.height * 0.5f - shape.radius, 0.0f);
        return shape.radius + halfSegment * std::fabs(glm::dot(shape.orientation[1], up));
    }
    case PhysicsShape::Kind::Box: {
        float reach = 0.0f;
        for (int axis = 0; axis < 3; ++axis) reach += std::fabs(glm::dot(shape.orientation[axis], up)) * shape.halfExtent[axis];
        return reach;
    }
    }
    return 0.0f;
}

PhysicsShape fattened(PhysicsShape shape, float skin) {
    switch (shape.kind) {
    case PhysicsShape::Kind::Sphere: shape.radius += skin; break;
    case PhysicsShape::Kind::Capsule: shape.radius += skin; shape.height += 2.0f * skin; break;
    case PhysicsShape::Kind::Box: shape.halfExtent += glm::vec3(skin); break;
    }
    return shape;
}

// Whether `entity` hangs under `ancestor` in the hierarchy (a child, a grandchild...). Bounded, so a cycle a game wrote by hand ends.
bool isDescendantOf(const entt::registry& registry, entt::entity entity, entt::entity ancestor) {
    for (int depth = 0; depth < 64; ++depth) {
        const auto* hierarchy = registry.try_get<HierarchyComponent>(entity);
        if (hierarchy == nullptr || hierarchy->parent == entt::null || !registry.valid(hierarchy->parent)) return false;
        if (hierarchy->parent == ancestor) return true;
        entity = hierarchy->parent;
    }
    return false;
}

// The hook the casts are given: a partner the solver does not pair the character with is no obstacle, nor is anything that hangs under the character (a hitbox, a held item: its own parts),
// nor is a one-way platform the character is passing (core/OneWay.hpp: the rule is the solver's, asked of the cast's own motion), then the caller's own hook.
struct AcceptState {
    const entt::registry* registry{nullptr};
    entt::entity mover{entt::null};
    bool dropThrough{false};            // CharacterMoveOptions::dropThrough: every one-way platform is passed, whatever side it is met from
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    PhysicsShape castShape;                  // the shape of the cast being made, where it starts
    glm::vec3 castDirection{0.0f};           // the unit direction of its motion
    const std::vector<entt::entity>* partners{nullptr};
    entt::entity ignored{entt::null};   // the floor the carry is being cast without (see the carry stage of Move); null otherwise
    bool (*chained)(void*, const ShapeCastHit&){nullptr};
    void* chainedUser{nullptr};
};

// The unit direction an entity's own local direction points in the world: the columns of its world matrix, normalised (the solver's body axes), through its parent's cached matrix as the
// solver reads it.
glm::vec3 worldDirectionOf(const entt::registry& registry, entt::entity entity, const glm::vec3& local) {
    const auto* transform = registry.try_get<TransformComponent>(entity);
    if (transform == nullptr) return local;
    glm::mat4 world = transform->getModelMatrix();
    if (const auto* hierarchy = registry.try_get<HierarchyComponent>(entity); hierarchy != nullptr && hierarchy->parent != entt::null && registry.valid(hierarchy->parent)) {
        if (const auto* parent = registry.try_get<WorldTransformComponent>(hierarchy->parent)) world = parent->matrix * world;
    }
    glm::vec3 direction(0.0f);
    for (int axis = 0; axis < 3; ++axis) {
        const glm::vec3 column = glm::vec3(world[axis]);
        const float length = glm::length(column);
        direction += (length > 1e-6f ? column / length : glm::vec3(axis == 0, axis == 1, axis == 2)) * local[axis];
    }
    const float length = glm::length(direction);
    return length > 1e-6f ? direction / length : local;
}

// Whether the candidate is a ONE-WAY surface the character passes: an entity with an OneWayPlatformComponent, or a cell of a tile map whose shape is OneWayTop (the hit names its cell: ShapeCastHit::part).
// Passed when the rule says so (OneWay::AcceptsCast: not met from its face, not moving into it, started overlapping it, or the game asked to drop through).
bool passesOneWay(const AcceptState& state, const ShapeCastHit& candidate) {
    const entt::registry& registry = *state.registry;
    glm::vec3 platformNormal(0.0f);
    if (const auto* oneWay = registry.try_get<OneWayPlatformComponent>(candidate.entity)) {
        platformNormal = worldDirectionOf(registry, candidate.entity, oneWay->normal);
    } else if (candidate.part != kNoPart) {
        const auto* map = registry.try_get<TilemapComponent>(candidate.entity);
        const auto* collider = registry.try_get<TilemapColliderComponent>(candidate.entity);
        if (map == nullptr || collider == nullptr || map->width == 0) return false;
        if (TileGrid::ShapeAt(*map, *collider, candidate.part % map->width, candidate.part / map->width).shape != TileShape::OneWayTop) return false;
        platformNormal = worldDirectionOf(registry, candidate.entity, glm::vec3(0.0f, 1.0f, 0.0f));
    } else {
        return false;
    }
    return !OneWay::AcceptsCast(platformNormal, candidate.normal, state.castDirection, candidate.startsOverlapping, state.dropThrough);
}

// The hook for ONE CELL of a map (ShapeCastOptions::acceptPart): a one-way cell that is being passed is refused alone, so that the solid cells of its map that lie behind it along the
// cast are still obstacles. The decision is passesOneWay's; the rest of acceptHit is about whole entities.
bool acceptPartHit(void* user, const ShapeCastHit& candidate) {
    const auto* state = static_cast<const AcceptState*>(user);
    return state->registry == nullptr || !passesOneWay(*state, candidate);
}

bool acceptHit(void* user, const ShapeCastHit& candidate) {
    const auto* state = static_cast<const AcceptState*>(user);
    if (state->partners != nullptr && std::binary_search(state->partners->begin(), state->partners->end(), candidate.entity)) return false;
    if (state->ignored != entt::null && candidate.entity == state->ignored) return false;
    if (state->registry != nullptr && isDescendantOf(*state->registry, candidate.entity, state->mover)) return false;
    if (state->registry != nullptr && passesOneWay(*state, candidate)) return false;
    if (!candidate.startsOverlapping && std::fabs(glm::dot(candidate.normal, state->up)) <= kVerticalFace) {
        const glm::vec3 centreAtHit = state->castShape.centre + state->castDirection * candidate.distance;
        const float lowest = glm::dot(centreAtHit, state->up) - reachDown(state->castShape, state->up);
        if (glm::dot(candidate.point, state->up) - lowest <= kFootBand) return false;
    }
    return state->chained == nullptr || state->chained(state->chainedUser, candidate);
}

// Everything a cast of the character needs, built once per Move.
struct Caster {
    entt::registry& registry;
    PhysicsShape fat;                  // the collider fattened by the skin, centre = where the character is now
    glm::vec3 anchor;                  // the transform position that centre belongs to
    float reach{0.0f};                 // how far the fattened collider reaches sideways from its centre: how far ahead a step has to look to see the top it is going onto
    QueryFilter filter;
    ShapeCastOptions options;
    AcceptState accept;
    std::vector<entt::entity> partners;
    std::vector<ShapeCastHit> scratch;

    // The nearest hit of the fattened collider, standing at `position`, along `motion`: a tie within kTieDistance goes to the lower entity (EntityIds::Before; the walk's own order is the
    // registry's history, and so is an index).
    ShapeCastHit cast(const glm::vec3& position, const glm::vec3& motion) {
        PhysicsShape at = fat;
        at.centre = fat.centre + (position - anchor);
        const float length = glm::length(motion);
        accept.castShape = at;
        accept.castDirection = length > 0.0f ? motion / length : glm::vec3(0.0f);
        scratch.clear();
        PhysicsSystem::ShapeCastAll(registry, at, motion, filter, options, scratch, kTieCandidates);
        if (scratch.empty()) return ShapeCastHit{};
        if (scratch.size() == kTieCandidates && scratch.back().distance <= scratch.front().distance + kTieDistance) {
            scratch.clear();
            PhysicsSystem::ShapeCastAll(registry, at, motion, filter, options, scratch, 0);
        }
        // Among the hits that tie (they are sorted by distance, and a start inside something and a touch of something else are both at 0), what the character is INSIDE comes first and the deepest of it:
        // it has to be pushed out before anything else is asked of it. Then the lower entity.
        size_t best = 0;
        for (size_t i = 1; i < scratch.size(); ++i) {
            if (!(scratch[i].distance <= scratch[0].distance + kTieDistance)) break;   // sorted: nothing later ties either
            const ShapeCastHit& a = scratch[i];
            const ShapeCastHit& b = scratch[best];
            if (a.startsOverlapping != b.startsOverlapping) {
                if (a.startsOverlapping) best = i;
            } else if (a.startsOverlapping && a.penetration != b.penetration) {
                if (a.penetration > b.penetration) best = i;
            } else if (EntityIds::Before(registry, a.entity, b.entity)) {
                best = i;
            }
        }
        return scratch[best];
    }
};

// What the character touched, collected over a Move: the best floor (the flattest, then the lower entity), the most vertical wall, a ceiling.
struct Touched {
    const entt::registry* registry{nullptr};   // for the order of two entities, and for nothing else
    bool floor{false};
    bool wall{false};
    bool ceiling{false};
    float floorDot{-2.0f};
    float wallDot{2.0f};
    glm::vec3 floorNormal{0.0f};
    glm::vec3 wallNormal{0.0f};
    entt::entity floorEntity{entt::null};
    entt::entity wallEntity{entt::null};

    // The null entity's index is the largest there is, so anything real is lower than it (a surface with no entity yet) and it is lower than nothing; an id is lower than none.
    bool lower(entt::entity a, entt::entity b) const { return EntityIds::Before(*registry, a, b); }

    void note(ContactSurface::Kind kind, const glm::vec3& normal, entt::entity entity, const glm::vec3& up) {
        const float along = glm::dot(normal, up);
        switch (kind) {
        case ContactSurface::Kind::Floor:
            if (along > floorDot || (along == floorDot && lower(entity, floorEntity))) {
                floorDot = along;
                floorNormal = normal;
                floorEntity = entity;
            }
            floor = true;
            break;
        case ContactSurface::Kind::Ceiling: ceiling = true; break;
        case ContactSurface::Kind::Wall: {
            const float vertical = std::fabs(along);
            if (vertical < wallDot || (vertical == wallDot && lower(entity, wallEntity))) {
                wallDot = vertical;
                wallNormal = normal;
                wallEntity = entity;
            }
            wall = true;
            break;
        }
        }
    }
};

} // namespace

int CharacterController::LoggedWarnings() { return g_warnings; }

void CharacterController::ForgetWarnings() { warned().clear(); }

CharacterMoveResult CharacterController::Move(entt::registry& registry, entt::entity entity, const glm::vec3& desiredVelocity, float dt, const CharacterMoveOptions& options) {
    CharacterMoveResult result;
    const auto refuse = [&result]() {
        result.refused = true;
        return result;
    };

    if (entity == entt::null || !registry.valid(entity)) return refuse();
    if (!finite3(desiredVelocity) || !std::isfinite(dt)) return refuse();
    auto* transform = registry.try_get<TransformComponent>(entity);
    auto* rigid = registry.try_get<RigidBodyComponent>(entity);
    auto* controller = registry.try_get<CharacterControllerComponent>(entity);
    if (transform == nullptr || rigid == nullptr || controller == nullptr || !rigid->isKinematic) {
        warnOnce(registry, entity, 1, "Move was called on an entity that is not a character: it needs a TransformComponent, a kinematic RigidBodyComponent and a CharacterControllerComponent.");
        return refuse();
    }
    // A switched-off entity is not in the world (core/Activation.hpp): it is not moved, and that is no mistake of the game's.
    if (Activation::Any(registry) && !Activation::IsActive(registry, entity)) return refuse();
    if (hasParent(registry, entity)) {
        warnOnce(registry, entity, 2, "A parented character is not supported (v1): it is not moved. Unparent it, or move its parent.");
        return refuse();
    }
    PhysicsShape shape;
    if (!PhysicsShape::OfEntity(registry, entity, shape)) {
        warnOnce(registry, entity, 3, "A character needs a capsule, box or sphere collider: it is not moved.");
        return refuse();
    }

    CharacterControllerComponent::State& state = controller->state;
    const glm::vec3 start = transform->position;

    // dt <= 0: a call that moves nothing and says so to the solver (a zero velocity), as MoveKinematic does.
    if (!(dt > 0.0f)) {
        rigid->velocity = glm::vec3(0.0f);
        result.velocity = desiredVelocity;
        return result;
    }

    // ---- The numbers of this Move, made safe ----
    const glm::vec3 up = unitUp(controller->up);
    const float cosSlope = ContactSurface::SlopeCosine(controller->maxSlopeDegrees);
    const float skin = std::isfinite(controller->skinWidth) ? std::min(std::max(controller->skinWidth, 0.0005f), 0.5f) : 0.02f;
    const int maxSlides = std::min(std::max(controller->maxSlides, 1), 16);
    const float snap = std::isfinite(controller->snapDistance) ? std::min(std::max(controller->snapDistance, 0.0f), 10.0f) : 0.1f;
    const float stepHeight = std::isfinite(controller->stepHeight) ? std::min(std::max(controller->stepHeight, 0.0f), 10.0f) : 0.0f;
    const float pushImpulse = std::isfinite(controller->pushImpulse) ? std::max(controller->pushImpulse, 0.0f) : 0.0f;
    const bool lockX = rigid->lockPosition.x, lockY = rigid->lockPosition.y, lockZ = rigid->lockPosition.z;
    const auto lockOut = [lockX, lockY, lockZ](glm::vec3 v) {
        if (lockX) v.x = 0.0f;
        if (lockY) v.y = 0.0f;
        if (lockZ) v.z = 0.0f;
        return v;
    };
    // A step lifts the character along `up`, and a locked axis that `up` has a part along is not the step's to break (a top-down plane lock on y with the default up): such a character does not step.
    const bool canStep = stepHeight > 0.0f && lockOut(up) == up;
    // Where the cast may leave a character from a point at rest: scale aware, like the cast's own tolerance, so a character far from the origin is not snapped back and forth by rounding.
    const float coordinate = std::max(std::fabs(start.x), std::max(std::fabs(start.y), std::fabs(start.z)));
    const float deadband = std::max(1.0e-3f, 32.0f * FLT_EPSILON * coordinate);

    Caster caster{registry, fattened(shape, skin), start, 0.0f, QueryFilter::ForMover(registry, entity), ShapeCastOptions{}, AcceptState{}, {}, {}};
    caster.reach = caster.fat.kind == PhysicsShape::Kind::Box ? std::max(caster.fat.halfExtent.x, std::max(caster.fat.halfExtent.y, caster.fat.halfExtent.z)) : caster.fat.radius;
    PhysicsSystem::CollectIgnoredPartners(registry, entity, caster.partners);
    caster.options.reportInitialOverlap = true;
    // Its own band: the fattened collider touching a surface is a distance of 0, and a start inside by up to the skin and a millimetre is the character standing a skin's width from it, not an overlap.
    caster.options.initialOverlapDepth = skin + kRestSlack;
    caster.accept.registry = &registry;
    caster.accept.mover = entity;
    caster.accept.dropThrough = options.dropThrough;
    caster.accept.up = up;
    caster.accept.partners = caster.partners.empty() ? nullptr : &caster.partners;
    caster.accept.chained = options.accept;
    caster.accept.chainedUser = options.acceptUser;
    caster.options.accept = &acceptHit;
    caster.options.acceptPart = &acceptPartHit;
    caster.options.acceptUser = &caster.accept;

    // ---- 1. The carry: where the floor point the character stood on is now ----
    glm::vec3 carry(0.0f);
    const bool wasGrounded = state.grounded;
    if (controller->inheritPlatformVelocity && wasGrounded && state.floorEntity != entt::null && registry.valid(state.floorEntity) && start == state.lastPosition &&
        !(Activation::Any(registry) && !Activation::IsActive(registry, state.floorEntity)) && !hasParent(registry, state.floorEntity)) {
        if (const auto* floor = registry.try_get<TransformComponent>(state.floorEntity)) {
            // A floor that has not moved since the end of the last Move carries nothing, EXACTLY: a round trip through its inverse matrix would not give the same bits back.
            const bool unchanged = floor->position == state.floorPosition && floor->rotation == state.floorRotation && floor->scale == state.floorScale;
            if (!unchanged) {
                const glm::vec3 now = glm::vec3(floor->getModelMatrix() * glm::vec4(state.floorLocalPoint, 1.0f));
                if (finite3(now)) carry = lockOut(now - start);
            }
        }
    }

    // ---- 2. The wanted motion ----
    glm::vec3 wanted = lockOut(desiredVelocity);
    const float rise = glm::dot(wanted, up);
    const bool jumping = rise > kRiseSpeed;
    const glm::vec3 horizontal = wanted - up * rise;
    const float walking = glm::length(horizontal);
    if (wasGrounded && !jumping) {
        if (walking <= kIdleSpeed) {
            // Idle on a floor within the limit: no downhill component, held where it stands (the floor snap keeps it on the floor if the floor moves).
            if (controller->stopOnSlope) wanted = lockOut(horizontal);
        } else if (controller->constantSpeedOnSlope) {
            // Along the floor, at the speed it walks on the flat: the horizontal wish carried into the floor's plane along `up`, then rescaled to its own length. The vertical part of the wish
            // is NOT added: a grounded character that is not jumping (a rise of under a millimetre a second is no jump) is pressed into its floor by it (the game's gravity), and the floor takes
            // that out. Added on top of the slope-following motion it was counted twice, because the fall along a downhill slope comes back in the velocity the game carries into its next tick as
            // its vertical speed: 8.3 m/s for a wish of 6 on 30 degrees downhill, 12.6 on 45 (1 / cos^2), and uphill the game's gravity bit 0.25 m/s off it.
            const glm::vec3 normal = state.floorNormal;   // zero where there was no floor: `facing` is then 0 and the wish is left as it is
            const float facing = glm::dot(up, normal);
            if (facing > 1.0e-3f) {
                glm::vec3 along = horizontal - up * (glm::dot(horizontal, normal) / facing);
                const float alongLength = glm::length(along);
                if (alongLength > 1.0e-6f) along *= walking / alongLength;
                wanted = lockOut(along);
            }
        }
    }

    // The character's own motion; the carry (already free of the locked axes, like the wanted motion) is a motion of its own, cast first (stage 3a).
    glm::vec3 remaining = wanted * dt;
    // What the velocity and the tick MAKE has to be a number too: 1e20 m/s over a tick is finite and its length (the square inside it) is not, and the cast got a NaN out of it. A start or
    // a collider that is not a number is no place to cast from. Refused before anything is written, said once.
    if (!std::isfinite(glm::length(wanted)) || !std::isfinite(glm::length(remaining)) || !std::isfinite(glm::length(carry)) || !std::isfinite(glm::length(start)) || !finiteShape(shape)) {
        warnOnce(registry, entity, 5, "A character's velocity, tick, position or collider overflows or is not a number: it is not moved.");
        return refuse();
    }
    const glm::vec3 original = remaining;
    glm::vec3 velocity = wanted;   // what it carries to the next tick: the same, with every surface taken out
    glm::vec3 position = start;

    // ---- 3. The slide loop ----
    Touched touched;
    touched.registry = &registry;
    std::vector<entt::entity> pushed;
    int depenetrations = 0;
    float depenetrated = 0.0f;
    int slides = 0;
    int casts = 0;

    // The surface a hit or a push-out reports: recorded, and for a hit the motion and the velocity lose what goes into it.
    const auto slideAlong = [&](glm::vec3& vector, const glm::vec3& normal) {
        const float into = glm::dot(vector, normal);
        if (into < 0.0f) vector -= normal * into;
    };

    // Pushed out of what it starts inside: along the normal the cast returns, bounded (at most kMaxDepenetration in a Move and kMaxDepenetrationPasses passes), and the surface it is
    // pushed off is a surface it touches. False when the bounds are spent.
    const auto pushOut = [&](const ShapeCastHit& inside) {
        if (depenetrations >= kMaxDepenetrationPasses || depenetrated >= kMaxDepenetration) return false;
        const float push = std::min(inside.penetration, kMaxDepenetration - depenetrated);
        position += lockOut(inside.normal * push);
        depenetrated += push;
        ++depenetrations;
        touched.note(ContactSurface::KindOf(inside.normal, up, cosSlope), inside.normal, inside.entity, up);
        return true;
    };

    // 3a. THE CARRY, as a motion of its own and cast WITHOUT the floor it comes from. The carried pose is where the floor point the character stood on is now, a rest pose on that floor by
    // construction, so the floor is not an obstacle to it: folded into the character's own motion (as it was) a platform that rose into its rider by more than the skin made the start an
    // overlap, the push-out took the whole penetration and the carry then added the platform's rise on top of it, so the rider overshot by a tick of the platform's rise and was snapped back
    // the next (0.1 m peak to peak at 6 m/s, lost altogether at 20 Hz). Everything else is still an obstacle: a carry that meets a wall stops at it, a skin away, and the platform goes on
    // under the rider. A carry that starts INSIDE something else is left to the push-out below.
    if (glm::length(carry) >= kMinMotion) {
        caster.accept.ignored = state.floorEntity;
        const ShapeCastHit blocked = caster.cast(position, carry);
        caster.accept.ignored = entt::null;
        if (!blocked.hit) {
            position += carry;
        } else if (!blocked.startsOverlapping) {
            position += carry * (std::min(blocked.distance, glm::length(carry)) / glm::length(carry));
            touched.note(ContactSurface::KindOf(blocked.normal, up, cosSlope), blocked.normal, blocked.entity, up);
        }
    }

    // A character that is asked to move nowhere is still pushed out of what it was put inside: a cast of a hair's length says whether it starts inside anything.
    if (!(glm::length(remaining) >= kMinMotion)) {
        while (casts < kMaxCasts) {
            ++casts;
            const ShapeCastHit inside = caster.cast(position, -up * 1.0e-3f);
            if (!(inside.hit && inside.startsOverlapping) || !pushOut(inside)) break;
        }
    }

    while (casts < kMaxCasts) {
        const float length = glm::length(remaining);
        if (!(length >= kMinMotion)) break;
        ++casts;
        const ShapeCastHit hit = caster.cast(position, remaining);
        if (!hit.hit) {
            position += remaining;
            break;
        }

        const glm::vec3 raw = hit.normal;
        // The plane this surface constrains the character to, in the world it can move in: a locked axis is taken out of the normal (a surface across a plane-locked world blocks
        // along the plane's own part of its normal only), and a normal that is wholly along a locked axis constrains nothing.
        glm::vec3 normal = lockOut(raw);
        const float normalLength = glm::length(normal);
        normal = normalLength > 1.0e-3f ? normal / normalLength : glm::vec3(0.0f);

        if (hit.startsOverlapping) {
            // Started inside: the way out. Out of passes and still inside, it cannot be moved out this tick, and what it is inside blocks the motion that goes into it, as a hit at distance 0.
            if (pushOut(hit)) continue;
        }

        const float travel = hit.startsOverlapping ? 0.0f : std::min(hit.distance, length);
        const glm::vec3 direction = remaining / length;
        position += direction * travel;
        remaining = direction * (length - travel);

        const ContactSurface::Kind kind = ContactSurface::KindOf(raw, up, cosSlope);
        touched.note(kind, raw, hit.entity, up);

        // A dynamic body in the way is pushed, once per Move, along the way the character is going, by what it is closing at.
        if (pushImpulse > 0.0f && hit.entity != entt::null && std::find(pushed.begin(), pushed.end(), hit.entity) == pushed.end()) {
            const auto* body = registry.try_get<RigidBodyComponent>(hit.entity);
            if (body != nullptr && !body->isKinematic && body->mass > 0.0f) {
                const float approach = -glm::dot(velocity, raw);
                if (approach > 0.0f) {
                    pushed.push_back(hit.entity);
                    PhysicsSystem::AddImpulseAtPoint(registry, hit.entity, -raw * (pushImpulse * approach), hit.point);
                }
            }
        }

        // A wall in the way of a grounded character may be a step. Up by the step height (less if something is overhead), forward at that height, and down onto what is there. A collider with
        // a round bottom (a capsule, a sphere) meets the EDGE of a step first, a contact whose normal leans over the slope limit however low the step is, so the floor beyond the edge is looked for
        // by a reach ahead (how far the collider reaches sideways), and only then is the motion made, as far as the tick's own motion goes: a step is climbed over the ticks it takes the
        // collider's centre to pass the edge, riding on it, and a ramp too steep to walk (whose plane has no flat top beyond it) is not.
        if (kind == ContactSurface::Kind::Wall && canStep && (wasGrounded || touched.floor) && !hit.startsOverlapping &&
            // The thing it ran into is no higher above its feet than it can step (a round bottom would otherwise ride a step a little taller than the height asked for).
            glm::dot(hit.point - (caster.fat.centre + (position - caster.anchor)), up) + reachDown(caster.fat, up) <= stepHeight + 1.0e-3f) {
            const glm::vec3 across = remaining - up * glm::dot(remaining, up);
            const float acrossLength = glm::length(across);
            if (acrossLength >= 1.0e-4f) {
                const glm::vec3 forwardDirection = across / acrossLength;
                const ShapeCastHit overhead = caster.cast(position, up * stepHeight);
                const float lift = overhead.hit ? (overhead.startsOverlapping ? 0.0f : overhead.distance) : stepHeight;
                if (lift >= 1.0e-3f) {
                    const glm::vec3 raised = position + up * lift;
                    const float look = std::max(acrossLength, caster.reach);
                    const ShapeCastHit ahead = caster.cast(raised, forwardDirection * look);
                    const float room = ahead.hit ? (ahead.startsOverlapping ? 0.0f : std::min(ahead.distance, look)) : look;
                    const float forward = std::min(room, acrossLength);
                    if (forward >= 1.0e-3f) {
                        const glm::vec3 beyond = raised + forwardDirection * room;
                        const ShapeCastHit top = caster.cast(beyond, -up * (lift + 0.005f));
                        if (top.hit && !top.startsOverlapping && ContactSurface::KindOf(top.normal, up, cosSlope) == ContactSurface::Kind::Floor) {
                            const glm::vec3 moved = raised + forwardDirection * forward;
                            const ShapeCastHit land = caster.cast(moved, -up * (lift + 0.005f));
                            const glm::vec3 landed = (land.hit && !land.startsOverlapping) ? moved - up * land.distance : moved;
                            const float climbed = glm::dot(landed - position, up);
                            if (climbed >= 1.0e-3f && climbed <= stepHeight + 1.0e-3f) {
                                position = landed;
                                remaining -= forwardDirection * forward;
                                // It stands on the floor it is climbing onto, though it rests on the edge for now.
                                touched.note(ContactSurface::Kind::Floor, top.normal, top.entity, up);
                                ++slides;
                                if (slides >= maxSlides) break;
                                continue;
                            }
                        }
                    }
                }
            }
        }

        // Slide: the part of the motion and of the velocity that goes into the surface is taken out.
        if (normal != glm::vec3(0.0f)) {
            slideAlong(remaining, normal);
            slideAlong(velocity, normal);
            // A wall is not a ramp: while it has a floor under it a character does not climb one by sliding up its face.
            if (kind == ContactSurface::Kind::Wall && (wasGrounded || touched.floor)) {
                const float upward = glm::dot(remaining, up);
                if (upward > 0.0f) remaining -= up * upward;
                const float upwardVelocity = glm::dot(velocity, up);
                if (upwardVelocity > 0.0f) velocity -= up * upwardVelocity;
            }
        }
        // A slide that turns back against the motion asked for is a corner: it stops there.
        if (glm::dot(remaining, original) <= 0.0f) remaining = glm::vec3(0.0f);
        ++slides;
        if (slides >= maxSlides) break;
    }

    // ---- 4. The floor ----
    bool grounded = touched.floor;
    glm::vec3 floorNormal = touched.floorNormal;
    entt::entity floorEntity = touched.floorEntity;
    if (!grounded && !jumping) {
        const float reach = (wasGrounded && snap > 0.0f) ? snap : kGroundProbe;
        const ShapeCastHit below = caster.cast(position, -up * reach);
        if (below.hit && ContactSurface::KindOf(below.normal, up, cosSlope) == ContactSurface::Kind::Floor) {
            grounded = true;
            floorNormal = below.normal;
            floorEntity = below.entity;
            // A character that was standing is dropped onto the floor it walked off the edge of a slope to, unless it is already there within the cast's tolerance.
            if (wasGrounded && !below.startsOverlapping && below.distance > deadband) position -= lockOut(up * below.distance);
        }
    }

    // A character that is standing is not rising: a slope it was carried up along must not come back to the game as a jump, and a floor has already taken the fall out of the velocity.
    if (grounded && !jumping) {
        const float upward = glm::dot(velocity, up);
        if (upward > 0.0f) velocity -= up * upward;
    }

    // ---- 5. The state, and the write ----
    state.grounded = grounded;
    state.onWall = touched.wall;
    state.onCeiling = touched.ceiling;
    state.floorNormal = grounded ? floorNormal : glm::vec3(0.0f);
    state.wallNormal = touched.wall ? touched.wallNormal : glm::vec3(0.0f);
    state.ticksSinceGrounded = grounded ? 0u : (state.ticksSinceGrounded < 0xFFFFFFFFu ? state.ticksSinceGrounded + 1u : state.ticksSinceGrounded);

    // What it stands on, in the floor's own frame: the next Move starts from where this point is then.
    state.floorEntity = entt::null;
    // How the floor it stood on moved under it over this Move, whether it still stands on it or has just left (a jump, a walk off the edge): the tick a game that gives a jump the platform's
    // speed reads it. Zero for a character that had no floor to carry it.
    state.floorVelocity = carry / dt;
    if (grounded && floorEntity != entt::null && registry.valid(floorEntity)) {
        if (const auto* floor = registry.try_get<TransformComponent>(floorEntity)) {
            if (hasParent(registry, floorEntity)) {
                warnOnce(registry, floorEntity, 4, "The floor a character stands on is parented: it is not carried (v1). Move a floor that is not under a parent to carry a character.");
            } else {
                const glm::vec3 local = glm::vec3(glm::inverse(floor->getModelMatrix()) * glm::vec4(position, 1.0f));
                if (finite3(local)) {
                    state.floorEntity = floorEntity;
                    state.floorLocalPoint = local;
                    state.floorPosition = floor->position;
                    state.floorRotation = floor->rotation;
                    state.floorScale = floor->scale;
                }
            }
        }
    }
    state.lastPosition = position;

    // The position and the velocity that carries a rider the same way: displacement over the tick, written by the call every kinematic body is moved by.
    PhysicsSystem::MoveKinematic(registry, entity, position, dt);

    result.moved = position - start;
    result.velocity = velocity;
    result.slides = slides;
    return result;
}

bool CharacterController::TrySetHeight(entt::registry& registry, entt::entity entity, float newHeight) {
    auto* capsule = registry.try_get<CapsuleColliderComponent>(entity);
    auto* controller = registry.try_get<CharacterControllerComponent>(entity);
    auto* transform = registry.try_get<TransformComponent>(entity);
    if (capsule == nullptr || controller == nullptr || transform == nullptr || registry.any_of<BoxColliderComponent>(entity)) return false;
    // A parented capsule is not a character (Move refuses it, v1): its world scale is its parent's as well, and nothing here reads the parent.
    if (hasParent(registry, entity)) return false;
    if (!std::isfinite(newHeight)) return false;
    // The capsule has to stay a capsule IN THE WORLD: under the entity's scale its half height is height / 2 x the y scale and its radius the radius x the larger lateral scale, and a
    // half height under the radius is a sphere. At unit scale that is the component's own rule, height >= 2 x radius.
    const glm::mat4 model = transform->getModelMatrix();
    const float scaleLateral = std::max(glm::length(glm::vec3(model[0])), glm::length(glm::vec3(model[2])));
    const float scaleUp = glm::length(glm::vec3(model[1]));
    if (!std::isfinite(scaleLateral) || !std::isfinite(scaleUp)) return false;
    if (newHeight * scaleUp < 2.0f * capsule->radius * scaleLateral) return false;
    const float old = capsule->height;
    if (newHeight == old) return true;

    // The feet stay where they are: the centre moves, along up, by the change in how far the world capsule reaches below it (its reach in the collider's units times the scale, and
    // through the tilt of its axis), which is not half the change in the collider's own units unless the scale is 1.
    const glm::vec3 up = unitUp(controller->up);
    const glm::vec3 oldPosition = transform->position;
    PhysicsShape before;
    if (!PhysicsShape::OfEntity(registry, entity, before)) return false;
    capsule->height = newHeight;
    PhysicsShape grown;
    PhysicsShape::OfEntity(registry, entity, grown);   // cannot fail: it answered a line ago for this entity, and a height is not what it needs
    transform->position = oldPosition + up * (reachDown(grown, up) - reachDown(before, up));
    if (newHeight > old) {
        PhysicsShape taller;
        std::vector<entt::entity> partners;
        PhysicsSystem::CollectIgnoredPartners(registry, entity, partners);
        std::vector<PhysicsSystem::OverlapHit> found;
        if (PhysicsShape::OfEntity(registry, entity, taller)) PhysicsSystem::OverlapShapeHits(registry, taller, found, QueryFilter::ForMover(registry, entity));
        for (const PhysicsSystem::OverlapHit& hit : found) {
            // A touch is not an overlap: a character that stands with its feet ON the floor (put there, within its skin, which Move leaves alone) would otherwise never stand up.
            if (hit.depth <= kRestSlack || std::binary_search(partners.begin(), partners.end(), hit.entity) || isDescendantOf(registry, hit.entity, entity)) continue;
            capsule->height = old;
            transform->position = oldPosition;
            return false;
        }
    }

    // This is the controller's own edit and not a teleport: a character found where the last Move left it is still found there (or the next Move would see another start and carry
    // nothing, and a rider that crouched between two ticks of its platform would slip back by the platform's move of the tick), and the floor point the carry starts from moves with it.
    CharacterControllerComponent::State& state = controller->state;
    if (state.lastPosition == oldPosition) {
        state.lastPosition = transform->position;
        if (state.floorEntity != entt::null && registry.valid(state.floorEntity)) {
            // In the floor's frame as it was at the end of the last Move (the pose the state kept), because the floor may have moved since and that move is still the carry's to make.
            TransformComponent floorThen;   // (its position is not needed: a displacement is a direction, and a direction takes no translation)
            floorThen.rotation = state.floorRotation;
            floorThen.scale = state.floorScale;
            const glm::vec3 shifted = glm::vec3(glm::inverse(floorThen.getModelMatrix()) * glm::vec4(transform->position - oldPosition, 0.0f));
            if (finite3(shifted)) state.floorLocalPoint += shifted;
        }
    }
    return true;
}

} // namespace Supersonic
