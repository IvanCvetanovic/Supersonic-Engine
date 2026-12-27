#include "core/Activation.hpp"
#include "core/AnimationEvents.hpp"
#include "core/AudioLedger.hpp"
#include "core/CanonicalOrder.hpp"
#include "core/CharacterController.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptEmitterBlock.hpp"
#include "core/Effects.hpp"
#include "core/EntityLookup.hpp"
#include "core/EventQueue.hpp"
#include "core/SimCounts.hpp"
#include "core/SurfaceTable.hpp"
#include "core/SimulationClock.hpp"
#include "core/SpriteEvents.hpp"
#include "core/TimeControl.hpp"
#include "core/TouchControls.hpp"
#include "core/TweenSystem.hpp"
#include "core/TransformSystem.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/ContactTracker.hpp"
#include "core/SceneManager.hpp"
#include "core/Log.hpp"
#include "core/RandomService.hpp"

#include <algorithm>
#include "core/Input.hpp"
#include "core/UICanvas.hpp"
#include "core/UIInput.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/ScriptCameraBlock.hpp"
#include "core/ScriptEffectsBlock.hpp"
#include "core/ScriptAnimationGraphBlock.hpp"
#include "core/ScriptGlobalsBlock.hpp"
#include "core/ScriptAimBlock.hpp"
#include "core/ScriptProjectilesBlock.hpp"
#include "core/ScriptRagdollBlock.hpp"
#include "core/ScriptDecalsBlock.hpp"
#include "core/ScriptDebugBlock.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/HitboxSystem.hpp"
#include "core/ScriptRegistry.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <map>
#include <unordered_set>
#include <vector>

namespace Supersonic {

namespace {

// Built-in transform scripts, written against the same C ABI as plugin scripts
// so both go through one code path. ScriptEngine used to be a two-branch
// if/else on a string with no way to add a third.

namespace {

// The engine side of SupersonicScriptInput. These live in the executable, not
// in the plugin, so a reload cannot leave a script holding a pointer into a
// module that has been freed.
int scriptIsDown(void*, const char* action) {
    return (action && Input::IsDown(action)) ? 1 : 0;
}
// The TICK's edges, not the frame's. A script runs on the simulation tick now,
// and a tick rate below the frame rate means some frames run none - so a
// frame-scoped press would be gone before any script could see it, and a frame
// running three ticks would report the same press to all three.
//
// BOTH of them, which is what this comment claimed and only the press did. A
// release routed through the frame edge while the press was latched is worse
// than either being wrong on its own: a script that charges on the press and
// fires on the release sees the press exactly once and the release zero times
// or three, so the shot never comes out or comes out in triplicate. The two
// halves of one gesture have to be scoped the same way or the gesture is not
// one thing.
int scriptWasPressed(void*, const char* action) {
    return (action && Input::TickWasPressed(action)) ? 1 : 0;
}
int scriptWasReleased(void*, const char* action) {
    return (action && Input::TickWasReleased(action)) ? 1 : 0;
}
float scriptAxis(void*, const char* axis) {
    return axis ? Input::GetAxis(axis) : 0.0f;
}
void scriptMouseDelta(void*, float outDelta[2]) {
    if (!outDelta) return;
    // The TICK's movement, latched and handed to one tick (Input::TickMouseDelta), not the
    // frame's: the frame's is the same number on every tick of a frame that ran three and
    // nothing on one that ran none, so a look turned by an amount that depended on the
    // refresh rate. A replayed tick reads the recorded value.
    const glm::vec2 delta = Input::TickMouseDelta();
    outDelta[0] = delta.x;
    outDelta[1] = delta.y;
}
void scriptSetCursorMode(void*, int mode) {
    // An unknown number is ignored rather than clamped. Clamping would turn a
    // plugin built against a newer header into a silently different mode; doing
    // nothing leaves the pointer as it was, which is the safe direction.
    switch (mode) {
        case SUPERSONIC_CURSOR_NORMAL: Input::SetCursorMode(CursorMode::Normal); break;
        case SUPERSONIC_CURSOR_HIDDEN: Input::SetCursorMode(CursorMode::Hidden); break;
        case SUPERSONIC_CURSOR_LOCKED: Input::SetCursorMode(CursorMode::Locked); break;
        case SUPERSONIC_CURSOR_CONFINED: Input::SetCursorMode(CursorMode::Confined); break;   // 14.4 (S9)
        default: break;
    }
}
int scriptCursorMode(void*) {
    // The EFFECTIVE mode, not the request: a script asking "am I looking?"
    // wants to know what the pointer is actually doing, and the editor may have
    // taken it back since the request was made.
    switch (Input::EffectiveCursorMode()) {
        case CursorMode::Hidden: return SUPERSONIC_CURSOR_HIDDEN;
        case CursorMode::Locked: return SUPERSONIC_CURSOR_LOCKED;
        case CursorMode::Confined: return SUPERSONIC_CURSOR_CONFINED;   // 14.4 (S9)
        case CursorMode::Normal: break;
    }
    return SUPERSONIC_CURSOR_NORMAL;
}

// 14.10 (S12). padConnected is a TICK query: Input::PadConnected answers from the tick's recorded mask on a replay and
// from the frame's snapshot live, and is false for a slot outside 0 to 3. rumble and vibrate are OUTPUTS and return nothing, so a tick cannot
// learn whether a motor exists or ran (the rules, and the drops, are Input::Rumble's).
int scriptPadConnected(void*, int pad) {
    return Input::PadConnected(pad) ? 1 : 0;
}
void scriptRumble(void*, int pad, float low, float high, float seconds) {
    Input::Rumble(pad, low, high, seconds);
}
void scriptVibrate(void*, float seconds, float strength) {
    Input::Vibrate(seconds, strength);
}


// The engine side of SupersonicScriptPhysics. `opaque` is the registry the
// current update is running over, so a script queries the world it lives in
// rather than a snapshot of it.
int scriptRaycast(void* opaque, const float origin[3], const float direction[3],
                  float maxDistance, SupersonicEntity ignoreEntity,
                  float outPoint[3], float outNormal[3], float* outDistance,
                  SupersonicEntity* outEntity) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !origin || !direction) return 0;

    // 0 - and a token that names nothing, which is a stale one - ignores nothing. The entity
    // the caller meant is gone either way, and a ray that ignores nothing is the safe error.
    const entt::entity ignore = ScriptEngine::EntityOf(*registry, ignoreEntity);

    const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(
        *registry, glm::vec3(origin[0], origin[1], origin[2]),
        glm::vec3(direction[0], direction[1], direction[2]), maxDistance, ignore);

    if (!hit.hit) return 0;

    // Every out parameter is optional, so a script that only wants "did I hit
    // anything" passes nulls rather than dummy storage.
    if (outPoint) {
        outPoint[0] = hit.point.x; outPoint[1] = hit.point.y; outPoint[2] = hit.point.z;
    }
    if (outNormal) {
        outNormal[0] = hit.normal.x; outNormal[1] = hit.normal.y; outNormal[2] = hit.normal.z;
    }
    if (outDistance) *outDistance = hit.distance;
    // The entity that was hit, as a token: given an id here if it had none, in the order the
    // hits arrive.
    if (outEntity) *outEntity = ScriptEngine::TokenOf(*registry, hit.entity);
    return 1;
}

int scriptIsGrounded(void* opaque, const float position[3], float distance,
                     SupersonicEntity ignoreEntity) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !position) return 0;

    const entt::entity ignore = ScriptEngine::EntityOf(*registry, ignoreEntity);

    return PhysicsSystem::IsGrounded(*registry,
                                     glm::vec3(position[0], position[1], position[2]),
                                     distance, ignore) ? 1 : 0;
}

// 14.5 (S1). The old raycast, with the two arguments it could not take: the layers the ray may hit (0xFFFFFFFF every layer, 0 none) and whether it hits trigger volumes.
// The old function answers for every layer and triggers off, so it and this one agree where they overlap, and the same hit is the same in both.
int scriptRaycastEx(void* opaque, const float origin[3], const float direction[3],
                    float maxDistance, SupersonicEntity ignoreEntity,
                    unsigned int layerMask, int includeTriggers,
                    float outPoint[3], float outNormal[3], float* outDistance,
                    SupersonicEntity* outEntity) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !origin || !direction) return 0;

    const entt::entity ignore = ScriptEngine::EntityOf(*registry, ignoreEntity);

    const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(
        *registry, glm::vec3(origin[0], origin[1], origin[2]),
        glm::vec3(direction[0], direction[1], direction[2]), maxDistance, ignore,
        includeTriggers != 0, layerMask);

    if (!hit.hit) return 0;

    if (outPoint) {
        outPoint[0] = hit.point.x; outPoint[1] = hit.point.y; outPoint[2] = hit.point.z;
    }
    if (outNormal) {
        outNormal[0] = hit.normal.x; outNormal[1] = hit.normal.y; outNormal[2] = hit.normal.z;
    }
    if (outDistance) *outDistance = hit.distance;
    if (outEntity) *outEntity = ScriptEngine::TokenOf(*registry, hit.entity);
    return 1;
}

int scriptIsGroundedEx(void* opaque, const float position[3], float distance,
                       SupersonicEntity ignoreEntity, unsigned int layerMask) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !position) return 0;

    const entt::entity ignore = ScriptEngine::EntityOf(*registry, ignoreEntity);

    return PhysicsSystem::IsGrounded(*registry,
                                     glm::vec3(position[0], position[1], position[2]),
                                     distance, ignore, layerMask) ? 1 : 0;
}

// The mask of the layer the scene calls `name`, or 0. An unknown name is warned about ONCE per distinct name (a script asks every tick, and a flood would hide the line that
// matters); the set is bounded, so a script that builds names from a counter cannot grow it without limit - past the bound a name is simply not warned about again.
unsigned int scriptLayerMask(void* opaque, const char* name) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !name || name[0] == '\0') return 0;

    const auto* settings = registry->ctx().find<PhysicsSettings>();
    const uint32_t mask = settings != nullptr ? settings->LayerMask(name) : 0u;
    if (mask != 0u) return mask;

    constexpr size_t kMaxWarnedNames = 64;
    static std::unordered_set<std::string> warned;
    if (warned.size() < kMaxWarnedNames && warned.insert(name).second) {
        SUPERSONIC_LOG_WARN("ScriptEngine") << "layerMask: no collision layer is called '" << name
                                            << "' in this scene (Physics.LayerNames); the mask is 0, which matches nothing. Said once for this name." << std::endl;
    }
    return 0;
}

// Two entities that pass through each other. The tokens are a script's and are not trusted: a token that names nothing is a null entity, which IgnoreCollision refuses
// (as it refuses a == b), and nothing changes.
int scriptIgnoreCollision(void* opaque, SupersonicEntity a, SupersonicEntity b, int ignore) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return 0;
    const entt::entity first = ScriptEngine::EntityOf(*registry, a);
    const entt::entity second = ScriptEngine::EntityOf(*registry, b);
    if (first == entt::null || second == entt::null) return 0;
    return PhysicsSystem::IgnoreCollision(*registry, first, second, ignore != 0) ? 1 : 0;
}

// The filter a script's mask, flags and ignore token mean. The exact shapes and a ray that begins inside a solid
// reporting it are the defaults of the filter and are not switchable from here: the ABI has no switch for the old
// shapes (a plugin is rebuilt against the header it is loaded with, and the old answers are a C++ game's migration
// aid, QueryFilter::approximateShapes).
QueryFilter scriptFilter(const entt::registry& registry, SupersonicEntity ignoreEntity, unsigned int layerMask,
                         unsigned int flags) {
    QueryFilter filter;
    filter.layerMask = layerMask;
    filter.ignore = ScriptEngine::EntityOf(registry, ignoreEntity);
    filter.includeTriggers = (flags & SUPERSONIC_QUERY_TRIGGERS) != 0u;
    return filter;
}

// 14.7 (S3). Every collider a ray meets, one hit per entity, nearest first, the nearest `capacity` of them.
int scriptRaycastAll(void* opaque, const float origin[3], const float direction[3], float maxDistance,
                     SupersonicEntity ignoreEntity, unsigned int layerMask, unsigned int flags,
                     SupersonicScriptRayHit* outHits, int capacity) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !origin || !direction || !outHits || capacity <= 0) return 0;

    std::vector<PhysicsSystem::RayHit> hits;
    PhysicsSystem::RaycastAll(*registry, glm::vec3(origin[0], origin[1], origin[2]),
                              glm::vec3(direction[0], direction[1], direction[2]), maxDistance,
                              scriptFilter(*registry, ignoreEntity, layerMask, flags), hits,
                              static_cast<size_t>(capacity));

    // The cut is the query's own (the nearest `capacity`), so every hit there is room for. Tokens are made in the
    // order the hits come, which is nearest first and the same on every machine, as raycast's outEntity is.
    int written = 0;
    for (const PhysicsSystem::RayHit& hit : hits) {
        if (written >= capacity) break;
        SupersonicScriptRayHit& out = outHits[written++];
        out.point[0] = hit.point.x; out.point[1] = hit.point.y; out.point[2] = hit.point.z;
        out.normal[0] = hit.normal.x; out.normal[1] = hit.normal.y; out.normal[2] = hit.normal.z;
        out.distance = hit.distance;
        out.flags = (hit.startsInside ? SUPERSONIC_HIT_STARTS_INSIDE : 0u) | (hit.isTrigger ? SUPERSONIC_HIT_TRIGGER : 0u);
        out.entity = ScriptEngine::TokenOf(*registry, hit.entity);
    }
    return written;
}

// The shape a script handed in, as the engine's: false for a kind this engine does not know (nothing, never a guess).
// The rotation is the context's own convention - Euler radians, through DetMath - so a script that hands in its own transform's rotation gets
// the shape its own entity has.
bool shapeOfScript(const SupersonicScriptShape& shape, PhysicsShape& out) {
    TransformComponent turned;
    turned.rotation = glm::vec3(shape.rotation[0], shape.rotation[1], shape.rotation[2]);
    const glm::mat3 orientation = turned.getRotationMatrix();
    const glm::vec3 centre(shape.centre[0], shape.centre[1], shape.centre[2]);

    switch (shape.kind) {
    case SUPERSONIC_SHAPE_SPHERE:
        out = PhysicsShape::MakeSphere(centre, shape.radius);
        return true;
    case SUPERSONIC_SHAPE_CAPSULE:
        out = PhysicsShape::MakeCapsule(centre, orientation, shape.radius, shape.height);
        return true;
    case SUPERSONIC_SHAPE_BOX:
        out = PhysicsShape::MakeBox(centre, orientation, glm::vec3(shape.halfExtent[0], shape.halfExtent[1], shape.halfExtent[2]));
        return true;
    default:
        return false;
    }
}

// 14.7 (S3). The colliders a shape overlaps, in the engine's gather order, the first `capacity` of them.
int scriptOverlap(void* opaque, const SupersonicScriptShape* shape, SupersonicEntity ignoreEntity,
                  unsigned int layerMask, unsigned int flags, SupersonicEntity* outEntities, int capacity) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !shape || !outEntities || capacity <= 0) return 0;

    PhysicsShape probe;
    if (!shapeOfScript(*shape, probe)) return 0;   // a kind this engine does not know: nothing, never a guess

    std::vector<entt::entity> found;
    PhysicsSystem::OverlapShape(*registry, probe, found, scriptFilter(*registry, ignoreEntity, layerMask, flags));

    const int count = static_cast<int>(std::min(found.size(), static_cast<size_t>(capacity)));
    for (int i = 0; i < count; ++i) outEntities[i] = ScriptEngine::TokenOf(*registry, found[static_cast<size_t>(i)]);
    return count;
}

// 14.7 (X1). The first collider a shape touches along a motion, with the engine's defaults for the resting band and no accept hook. 14.19's shapeCastSurface is the same cast and its surface.
int scriptShapeCastSurface(void* opaque, const SupersonicScriptShape* shape, const float motion[3], SupersonicEntity ignoreEntity,
                           unsigned int layerMask, unsigned int flags, SupersonicScriptShapeHit* outHit, unsigned int* outSurface) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !shape || !motion || !outHit) return 0;

    PhysicsShape cast;
    if (!shapeOfScript(*shape, cast)) return 0;

    ShapeCastOptions options;
    options.reportInitialOverlap = (flags & SUPERSONIC_QUERY_SKIP_INITIAL_OVERLAP) == 0u;
    const ShapeCastHit hit = PhysicsSystem::ShapeCast(*registry, cast, glm::vec3(motion[0], motion[1], motion[2]),
                                                      scriptFilter(*registry, ignoreEntity, layerMask, flags), options);
    if (!hit.hit) return 0;

    if (outSurface) *outSurface = hit.surface;
    outHit->point[0] = hit.point.x; outHit->point[1] = hit.point.y; outHit->point[2] = hit.point.z;
    outHit->normal[0] = hit.normal.x; outHit->normal[1] = hit.normal.y; outHit->normal[2] = hit.normal.z;
    outHit->distance = hit.distance;
    outHit->fraction = hit.fraction;
    outHit->penetration = hit.penetration;
    outHit->flags = (hit.startsOverlapping ? SUPERSONIC_SHAPE_HIT_STARTS_OVERLAPPING : 0u) | (hit.isTrigger ? SUPERSONIC_SHAPE_HIT_TRIGGER : 0u) |
                    (hit.converged ? 0u : SUPERSONIC_SHAPE_HIT_NOT_CONVERGED);
    outHit->entity = ScriptEngine::TokenOf(*registry, hit.entity);
    return 1;
}

int scriptShapeCast(void* opaque, const SupersonicScriptShape* shape, const float motion[3], SupersonicEntity ignoreEntity,
                    unsigned int layerMask, unsigned int flags, SupersonicScriptShapeHit* outHit) {
    return scriptShapeCastSurface(opaque, shape, motion, ignoreEntity, layerMask, flags, outHit, nullptr);
}

// 14.19 (HP14). What a collider is made of.
unsigned int scriptSurfaceOf(void* opaque, SupersonicEntity entity) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return 0;
    return PhysicsSystem::SurfaceOf(*registry, ScriptEngine::EntityOf(*registry, entity));
}

unsigned int scriptSurfaceId(void* opaque, const char* name) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !name || name[0] == '\0') return 0;
    const SurfaceEntry* entry = SurfaceLibrary::For(*registry).Table().Named(name);
    return entry != nullptr ? entry->id : 0u;
}

int scriptRaycastSurface(void* opaque, const float origin[3], const float direction[3], float maxDistance,
                         SupersonicEntity ignoreEntity, unsigned int layerMask, unsigned int flags,
                         SupersonicScriptRayHit* outHit, unsigned int* outSurface) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !origin || !direction) return 0;

    const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(*registry, glm::vec3(origin[0], origin[1], origin[2]),
                                                             glm::vec3(direction[0], direction[1], direction[2]), maxDistance,
                                                             scriptFilter(*registry, ignoreEntity, layerMask, flags));
    if (!hit.hit) return 0;

    if (outSurface) *outSurface = hit.surface;
    if (outHit) {
        outHit->point[0] = hit.point.x; outHit->point[1] = hit.point.y; outHit->point[2] = hit.point.z;
        outHit->normal[0] = hit.normal.x; outHit->normal[1] = hit.normal.y; outHit->normal[2] = hit.normal.z;
        outHit->distance = hit.distance;
        outHit->flags = (hit.startsInside ? SUPERSONIC_HIT_STARTS_INSIDE : 0u) | (hit.isTrigger ? SUPERSONIC_HIT_TRIGGER : 0u);
        outHit->entity = ScriptEngine::TokenOf(*registry, hit.entity);
    }
    return 1;
}

// 14.19 (HP7). The hit zones are not colliders: these are HitboxSystem's queries, and only the filter's layer mask and ignore mean anything to them.
int scriptRaycastHitboxes(void* opaque, const float origin[3], const float direction[3], float maxDistance,
                          SupersonicEntity ignoreEntity, unsigned int layerMask, unsigned int flags,
                          SupersonicScriptHitboxHit* outHit) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !origin || !direction || !outHit) return 0;
    const glm::vec3 from(origin[0], origin[1], origin[2]);
    const glm::vec3 along(direction[0], direction[1], direction[2]);
    // What HitboxSystem's ray refuses: a number that is not finite and a range that is not above 0. An unbounded range is refused too, because the zone test needs a finite end.
    // A zero direction is HitboxSystem's to refuse.
    if (!std::isfinite(from.x) || !std::isfinite(from.y) || !std::isfinite(from.z) || !std::isfinite(along.x) || !std::isfinite(along.y) ||
        !std::isfinite(along.z) || !std::isfinite(maxDistance) || !(maxDistance > 0.0f)) {
        return 0;
    }

    const HitboxHit hit = HitboxSystem::RaycastHitboxes(*registry, from, along, maxDistance, scriptFilter(*registry, ignoreEntity, layerMask, flags));
    if (!hit.hit) return 0;

    SupersonicScriptHitboxHit record{};
    record.entity = ScriptEngine::TokenOf(*registry, hit.entity);
    record.hitbox = hit.hitbox;
    record.group = hit.group;
    record.damage = hit.damage;
    record.distance = hit.distance;
    record.point[0] = hit.point.x; record.point[1] = hit.point.y; record.point[2] = hit.point.z;
    record.normal[0] = hit.normal.x; record.normal[1] = hit.normal.y; record.normal[2] = hit.normal.z;
    record.flags = hit.startsInside ? SUPERSONIC_HIT_STARTS_INSIDE : 0u;
    record.surface = hit.surface;
    *outHit = record;
    return 1;
}

int scriptOverlapHitboxes(void* opaque, const float centre[3], float radius,
                          SupersonicEntity ignoreEntity, unsigned int layerMask, unsigned int flags,
                          SupersonicScriptHitboxHit* outHits, int capacity) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !centre || !outHits || capacity <= 0) return 0;
    const glm::vec3 at(centre[0], centre[1], centre[2]);
    if (!std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(at.z) || !std::isfinite(radius) || !(radius > 0.0f)) return 0;

    std::vector<HitboxOverlap> found;
    HitboxSystem::OverlapSphereHitboxes(*registry, at, radius, scriptFilter(*registry, ignoreEntity, layerMask, flags), found);

    // Nearest first, and tokens made in that order, as raycastAll makes them.
    const int count = static_cast<int>(std::min(found.size(), static_cast<size_t>(capacity)));
    for (int i = 0; i < count; ++i) {
        const HitboxOverlap& zone = found[static_cast<size_t>(i)];
        SupersonicScriptHitboxHit record{};
        record.entity = ScriptEngine::TokenOf(*registry, zone.entity);
        record.hitbox = zone.hitbox;
        record.group = zone.group;
        record.damage = zone.damage;
        record.distance = zone.distance;
        record.point[0] = zone.point.x; record.point[1] = zone.point.y; record.point[2] = zone.point.z;
        record.normal[0] = zone.normal.x; record.normal[1] = zone.normal.y; record.normal[2] = zone.normal.z;
        record.flags = zone.inside ? SUPERSONIC_HIT_STARTS_INSIDE : 0u;
        record.surface = zone.surface;
        outHits[i] = record;
    }
    return count;
}

// The engine side of SupersonicScriptAnimation. `opaque` is the registry the
// current update is running over.
void scriptPlayClip(void* opaque, SupersonicEntity entityId, const char* clipName) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !clipName) return;

    const entt::entity entity = ScriptEngine::EntityOf(*registry, entityId);
    if (entity == entt::null) return;

    auto* animator = registry->try_get<AnimatorComponent>(entity);
    if (!animator) return;

    // Ignored when it is already the requested clip. A script that calls this
    // every frame - which is the natural way to write "play run while moving" -
    // would otherwise restart the transition on every one of them and hold the
    // character at the first frame of the blend forever.
    if (animator->clipName == clipName) return;

    animator->clipName = clipName;
    animator->playing = true;
}

int scriptIsPlayingClip(void* opaque, SupersonicEntity entityId, const char* clipName) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !clipName) return 0;

    const entt::entity entity = ScriptEngine::EntityOf(*registry, entityId);
    if (entity == entt::null) return 0;

    const auto* animator = registry->try_get<AnimatorComponent>(entity);
    return (animator && animator->clipName == clipName) ? 1 : 0;
}


// The engine side of SupersonicScriptUI. `opaque` is the registry the current
// update is running over.
entt::entity uiEntity(void* opaque, SupersonicEntity entityId, entt::registry*& outRegistry) {
    outRegistry = static_cast<entt::registry*>(opaque);
    if (!outRegistry) return entt::null;

    return ScriptEngine::EntityOf(*outRegistry, entityId);
}

int scriptUiWasClicked(void* opaque, SupersonicEntity entityId) {
    entt::registry* registry = nullptr;
    const auto entity = uiEntity(opaque, entityId, registry);
    if (entity == entt::null) return 0;

    // The TICK's click, not the frame's - the same rescoping wasPressed got,
    // for the same reason and with the same consequences for getting it wrong.
    // `clicked` is true for one frame; a script runs on the tick, so reading it
    // meant a frame running no tick dropped the click and a frame running three
    // did the button's action three times. One press of Buy, three purchases,
    // on whichever machine happened to be a frame behind.
    const auto* button = registry->try_get<UIButtonComponent>(entity);
    return (button && button->clickedThisTick) ? 1 : 0;
}

int scriptUiIsHovered(void* opaque, SupersonicEntity entityId) {
    entt::registry* registry = nullptr;
    const auto entity = uiEntity(opaque, entityId, registry);
    if (entity == entt::null) return 0;

    // Whichever kind of element it is, for the same reason setText takes both:
    // a caller should not have to know what it is holding to ask whether the
    // pointer is over it.
    if (const auto* button = registry->try_get<UIButtonComponent>(entity)) {
        if (button->hovered) return 1;
    }
    if (const auto* field = registry->try_get<UITextFieldComponent>(entity)) {
        if (field->hovered) return 1;
    }
    return 0;
}

void scriptUiSetText(void* opaque, SupersonicEntity entityId, const char* text) {
    entt::registry* registry = nullptr;
    const auto entity = uiEntity(opaque, entityId, registry);
    if (entity == entt::null || !text) return;

    // Whichever of the two carries text. A caller should not have to know
    // which kind of element it is holding to change what it says.
    // A key would hide the literal just written (HU4), so it goes; a field's key is its placeholder's and what is written here is the player's text.
    if (auto* label = registry->try_get<UITextComponent>(entity)) {
        label->text = text;
        label->textKey.clear();
        label->args.clear();
    }
    if (auto* button = registry->try_get<UIButtonComponent>(entity)) {
        button->label = text;
        button->textKey.clear();
        button->args.clear();
    }
    if (auto* toggle = registry->try_get<UIToggleComponent>(entity)) {
        toggle->label = text;
        toggle->textKey.clear();
        toggle->args.clear();
    }
    if (auto* touch = registry->try_get<UITouchButtonComponent>(entity)) {
        touch->label = text;
        touch->textKey.clear();
        touch->args.clear();
    }
    if (auto* field = registry->try_get<UITextFieldComponent>(entity)) {
        field->text = text;
        // The caret indexes the string that was just replaced. Left alone it
        // could point into the middle of a character, or past the end.
        field->caret = static_cast<int>(field->text.size());
        field->caretAfter = true;
        field->selectionAnchor = -1;
    }
}

// Every text component the entity has, as setText writes every one it has.
template <typename Fn>
void forEachKeyed(entt::registry& registry, entt::entity entity, Fn&& fn) {
    if (auto* label = registry.try_get<UITextComponent>(entity)) fn(*label);
    if (auto* button = registry.try_get<UIButtonComponent>(entity)) fn(*button);
    if (auto* field = registry.try_get<UITextFieldComponent>(entity)) fn(*field);
    if (auto* toggle = registry.try_get<UIToggleComponent>(entity)) fn(*toggle);
    if (auto* touch = registry.try_get<UITouchButtonComponent>(entity)) fn(*touch);
}

void scriptUiSetTextKey(void* opaque, SupersonicEntity entityId, const char* key) {
    entt::registry* registry = nullptr;
    const auto entity = uiEntity(opaque, entityId, registry);
    if (entity == entt::null) return;
    const std::string_view named = key != nullptr ? key : "";
    forEachKeyed(*registry, entity, [named](auto& element) {
        // The same key keeps its values, so that a script may say both every tick.
        if (element.textKey == named) return;
        element.textKey = named;
        element.args.clear();
    });
}

void scriptUiSetTextArg(void* opaque, SupersonicEntity entityId, const char* name, const char* value) {
    entt::registry* registry = nullptr;
    const auto entity = uiEntity(opaque, entityId, registry);
    if (entity == entt::null || name == nullptr || *name == '\0') return;
    forEachKeyed(*registry, entity, [name, value](auto& element) {
        const auto found = std::find_if(element.args.begin(), element.args.end(), [name](const TextArg& arg) { return arg.name == name; });
        if (value == nullptr) {
            if (found != element.args.end()) element.args.erase(found);
        } else if (found != element.args.end()) {
            found->value = value;
        } else {
            element.args.push_back({name, value});
        }
    });
}

// Copies as much of `text` as fits in `capacity` bytes, the terminator included, into a buffer the
// CALLER owns, and returns how many bytes it wrote (not counting the terminator). `out` is non-null and
// capacity is positive: the callers check.
//
// Bytes here, unlike a field's own maxLength, which counts characters. Two different limits: one is
// what the author said the text may be, the other is how big a buffer the plugin happened to bring.
// Shared by ui->getText and lookup->getName, so the two cut alike.
int copyTextCutOnACharacter(const std::string& text, char* out, int capacity) {
    int length = static_cast<int>(text.size());
    if (length > capacity - 1) {
        length = capacity - 1;
        // Backed onto a character boundary. Cutting through a multi-byte letter
        // would hand the plugin bytes that are not valid UTF-8, with no way for
        // it to know - so the engine gives back one character less instead.
        while (length > 0 &&
               (static_cast<unsigned char>(text[static_cast<size_t>(length)]) & 0xC0u) == 0x80u) {
            --length;
        }
    }

    for (int i = 0; i < length; ++i) out[i] = text[static_cast<size_t>(i)];
    out[length] = '\0';
    return length;
}

int scriptUiGetText(void* opaque, SupersonicEntity entityId, char* out, int capacity) {
    if (!out || capacity <= 0) return 0;
    out[0] = '\0';

    entt::registry* registry = nullptr;
    const auto entity = uiEntity(opaque, entityId, registry);
    if (entity == entt::null) return 0;

    const auto* field = registry->try_get<UITextFieldComponent>(entity);
    if (!field) return 0;

    return copyTextCutOnACharacter(field->text, out, capacity);
}

int scriptUiWasSubmitted(void* opaque, SupersonicEntity entityId) {
    entt::registry* registry = nullptr;
    const auto entity = uiEntity(opaque, entityId, registry);
    if (entity == entt::null) return 0;

    // The TICK's submit (UIInput's latch), for the reason wasClicked reads the tick's click:
    // `submitted` is true for one frame, and a script runs on the tick. False on a replayed
    // tick, because typed text is not part of a recording.
    const auto* field = registry->try_get<UITextFieldComponent>(entity);
    return (field && field->submittedThisTick) ? 1 : 0;
}

void scriptUiSetVisible(void* opaque, SupersonicEntity entityId, int visible) {
    entt::registry* registry = nullptr;
    const auto entity = uiEntity(opaque, entityId, registry);
    if (entity == entt::null) return;

    const bool show = visible != 0;
    if (auto* label = registry->try_get<UITextComponent>(entity)) label->visible = show;
    if (auto* panel = registry->try_get<UIPanelComponent>(entity)) panel->visible = show;
    if (auto* button = registry->try_get<UIButtonComponent>(entity)) button->visible = show;
    // The rest of the elements that have a `visible` (S14): this used to reach those three and ignore the others without a word, so a text field, an image, a shape, a stack,
    // a toggle and a slider could not be hidden by a script at all.
    if (auto* field = registry->try_get<UITextFieldComponent>(entity)) field->visible = show;
    if (auto* image = registry->try_get<UIImageComponent>(entity)) image->visible = show;
    if (auto* shape = registry->try_get<UIShapeComponent>(entity)) shape->visible = show;
    if (auto* stack = registry->try_get<UIStackComponent>(entity)) stack->visible = show;
    if (auto* toggle = registry->try_get<UIToggleComponent>(entity)) toggle->visible = show;
    if (auto* slider = registry->try_get<UISliderComponent>(entity)) slider->visible = show;
}

void scriptUiSetFill(void* opaque, SupersonicEntity entityId, float fill) {
    entt::registry* registry = nullptr;
    const auto entity = uiEntity(opaque, entityId, registry);
    if (entity == entt::null) return;

    // Clamped here as well as at draw time: a health bar driven straight from
    // a hit-points variable goes negative on the frame the player dies.
    if (auto* panel = registry->try_get<UIPanelComponent>(entity)) {
        panel->fill = std::clamp(fill, 0.0f, 1.0f);
    }
}

// ---- The widgets block (14.11) -------------------------------
//
// The engine side of SupersonicScriptWidgets (S14). `opaque` is the registry the current update is running over, as the ui block's is. A token that names nothing,
// and an element that is not what the call needs, are refused without a write and read as 0.

// The toggle's value as the registry holds it. UI state is not in the state hash and a script's own copy of it is, so what a script stores from here is its own business:
// the header says which of these reads are the simulation's (the tick's change latch, a value a tick wrote) and which are the player's alone.
int scriptWidgetsIsChecked(void* opaque, SupersonicEntity entityId) {
    entt::registry* registry = nullptr;
    const auto entity = uiEntity(opaque, entityId, registry);
    if (entity == entt::null) return 0;

    const auto* toggle = registry->try_get<UIToggleComponent>(entity);
    return (toggle && toggle->checked) ? 1 : 0;
}

void scriptWidgetsSetChecked(void* opaque, SupersonicEntity entityId, int checked) {
    entt::registry* registry = nullptr;
    const auto entity = uiEntity(opaque, entityId, registry);
    if (entity == entt::null) return;

    // The registry-side writer the pointer's click and a navigation accept use, so a radio group unchecks its others here too; with the change NOT latched: a script is
    // not told about its own write, one tick later, as if the player had made it.
    UIInput::SetToggleChecked(*registry, entity, checked != 0, false);
}

float scriptWidgetsGetValue(void* opaque, SupersonicEntity entityId) {
    entt::registry* registry = nullptr;
    const auto entity = uiEntity(opaque, entityId, registry);
    if (entity == entt::null) return 0.0f;

    const auto* slider = registry->try_get<UISliderComponent>(entity);
    return slider ? slider->value : 0.0f;
}

void scriptWidgetsSetValue(void* opaque, SupersonicEntity entityId, float value) {
    entt::registry* registry = nullptr;
    const auto entity = uiEntity(opaque, entityId, registry);
    if (entity == entt::null) return;

    // Clamped to the range and snapped to the step by the same function a drag uses, and a NaN is the slider's minimum there; not latched, as setChecked.
    UIInput::SetSliderValue(*registry, entity, value, false);
}

int scriptWidgetsWasChanged(void* opaque, SupersonicEntity entityId) {
    entt::registry* registry = nullptr;
    const auto entity = uiEntity(opaque, entityId, registry);
    if (entity == entt::null) return 0;

    // The TICK's change (UIInput's latch), for the reason wasClicked reads the tick's click, and the one thing here a recording reproduces: the value a replayed tick was
    // handed changes the widget and sets this on the same tick, whatever the live pointer did.
    if (const auto* toggle = registry->try_get<UIToggleComponent>(entity)) return toggle->changedThisTick ? 1 : 0;
    if (const auto* slider = registry->try_get<UISliderComponent>(entity)) return slider->changedThisTick ? 1 : 0;
    return 0;
}

void scriptWidgetsSetEnabled(void* opaque, SupersonicEntity entityId, int enabled) {
    entt::registry* registry = nullptr;
    const auto entity = uiEntity(opaque, entityId, registry);
    if (entity == entt::null) return;

    // Whichever of the four things that can be disabled it is, for the reason setText takes both: a caller should not have to know what it is holding.
    const bool on = enabled != 0;
    if (auto* button = registry->try_get<UIButtonComponent>(entity)) button->enabled = on;
    if (auto* field = registry->try_get<UITextFieldComponent>(entity)) field->enabled = on;
    if (auto* toggle = registry->try_get<UIToggleComponent>(entity)) toggle->enabled = on;
    if (auto* slider = registry->try_get<UISliderComponent>(entity)) slider->enabled = on;
}

void scriptWidgetsSetFocus(void* opaque, SupersonicEntity entityId) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return;

    // The token 0 takes the focus away. Nothing is made for it: a game that never navigated has no state to clear.
    if (entityId == 0) {
        if (auto* state = registry->ctx().find<UICanvas::UINavigationState>()) state->focused = entt::null;
        return;
    }

    const entt::entity entity = ScriptEngine::EntityOf(*registry, entityId);
    if (entity == entt::null) return;
    // What focus can rest on. A label or a text field is refused without a write (a field takes its focus from a click, which is the keyboard's).
    if (!registry->all_of<UIButtonComponent>(entity) && !registry->all_of<UIToggleComponent>(entity) && !registry->all_of<UISliderComponent>(entity)) return;

    // The focus alone. The ring is the player's next navigation press (UIInput::updateNavigation shows it), so a game that moves the focus to its menu's first entry
    // does not draw a ring around it for a player on a mouse; and while navigation is off the state is simply not read.
    auto* state = registry->ctx().find<UICanvas::UINavigationState>();
    if (!state) state = &registry->ctx().emplace<UICanvas::UINavigationState>();
    state->focused = entity;
}

void scriptWidgetsSetNavigation(void* opaque, int enabled) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return;

    // The opt-in the card names. The settings are made with their defaults when the game has none, and only `enabled` is written otherwise: wrap, the capture of the
    // game's own input and the ring's look are the game's.
    auto* settings = registry->ctx().find<UICanvas::UINavigationSettings>();
    if (!settings) settings = &registry->ctx().emplace<UICanvas::UINavigationSettings>();
    settings->enabled = enabled != 0;
}

int scriptWidgetsSetNavigationOptions(void* opaque, const SupersonicNavigationOptions* options) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !options) return 0;
    constexpr unsigned int kKnown = SUPERSONIC_NAV_WRAP | SUPERSONIC_NAV_CAPTURE_GAME_INPUT | SUPERSONIC_NAV_LEFT_STICK | SUPERSONIC_NAV_TEXT_FIELDS;
    if ((options->flags & ~kKnown) != 0u || !std::isfinite(options->repeatDelay) || !std::isfinite(options->repeatInterval)) return 0;

    // As setNavigation: the settings are made with their defaults when the game has none. Neither `enabled` nor the ring's look is written here.
    auto* settings = registry->ctx().find<UICanvas::UINavigationSettings>();
    if (!settings) settings = &registry->ctx().emplace<UICanvas::UINavigationSettings>();
    settings->wrap = (options->flags & SUPERSONIC_NAV_WRAP) != 0u;
    settings->captureGameInput = (options->flags & SUPERSONIC_NAV_CAPTURE_GAME_INPUT) != 0u;
    settings->leftStick = (options->flags & SUPERSONIC_NAV_LEFT_STICK) != 0u;
    settings->textFields = (options->flags & SUPERSONIC_NAV_TEXT_FIELDS) != 0u;
    settings->repeatDelay = std::max(0.0f, options->repeatDelay);
    settings->repeatInterval = std::max(0.0f, options->repeatInterval);
    return 1;
}

float scriptWidgetsUiScale(void* opaque) {
    const auto* registry = static_cast<const entt::registry*>(opaque);
    if (!registry) return 1.0f;

    // The player's factor as the engine would multiply it in (UICanvas::ScaleFor): a value that is not above zero, or is no number, is 1, and with no settings it is 1.
    const auto* settings = registry->ctx().find<UICanvas::UIScaleSettings>();
    if (!settings) return 1.0f;
    return (settings->userScale > 0.0f && std::isfinite(settings->userScale)) ? settings->userScale : 1.0f;
}

void scriptWidgetsSetUiScale(void* opaque, float scale) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return;

    // A value that is no number is refused (it would write nothing a reader could take as intended); one that is not above zero is the default, as the engine reads it.
    // Only the player's factor is written: the reference size and the mode are the game's.
    if (!std::isfinite(scale)) return;
    auto* settings = registry->ctx().find<UICanvas::UIScaleSettings>();
    if (!settings) settings = &registry->ctx().emplace<UICanvas::UIScaleSettings>();
    settings->userScale = scale > 0.0f ? scale : 1.0f;
}

void scriptWidgetsSetImage(void* opaque, SupersonicEntity entityId, const char* path) {
    entt::registry* registry = nullptr;
    const auto entity = uiEntity(opaque, entityId, registry);
    if (entity == entt::null || !path) return;

    // The file by asset path, copied. An empty path clears it (and the image falls back to its handle or its placeholder); the image store resolves a path at draw time,
    // so a path that names nothing is a missing-file placeholder and not a failure here.
    if (auto* image = registry->try_get<UIImageComponent>(entity)) image->path = path;
}

// ---- The animation gameplay block (14.12) --------------------------------
//
// The engine side of SupersonicScriptAnimationEx (S18). `opaque` is the registry the current update is running over. Every call that takes an entity resolves its token first and
// answers as for nothing (0, no write) when it names nothing or names an entity without what the call needs. The tween and flipbook calls write state the HASH holds and are made on
// the tick by a script, so a replay makes them again; the events are the list the tick left, read in place.
// There is no skeletal read: skeletal animation is the frame clock's, outside the hash and the replay, and a script runs only inside a tick (ScriptPluginApi.h, 14.12).

entt::entity animExEntity(void* opaque, SupersonicEntity entityId, entt::registry*& outRegistry) {
    outRegistry = static_cast<entt::registry*>(opaque);
    if (!outRegistry) return entt::null;
    return ScriptEngine::EntityOf(*outRegistry, entityId);
}

unsigned int scriptAnimExTweenStart(void* opaque, SupersonicEntity entityId, int target, int easing, int loop, const float* from, const float* to, float duration,
                                    const char* stateName) {
    entt::registry* registry = nullptr;
    const entt::entity entity = animExEntity(opaque, entityId, registry);
    if (entity == entt::null || !from || !to) return 0;
    if (target < 0 || static_cast<uint32_t>(target) >= kTweenTargetCount || loop < 0 || static_cast<uint32_t>(loop) >= kTweenLoopCount) return 0;

    // A negative curve number is a number the table does not have, which reads as a straight line like any other past it.
    return TweenSystem::Start(*registry, entity, static_cast<TweenTarget>(target), easing < 0 ? 0u : static_cast<uint32_t>(easing), from, to, duration,
                              static_cast<TweenLoop>(loop), stateName);
}

unsigned int scriptAnimExTweenStop(void* opaque, SupersonicEntity entityId, unsigned int id) {
    entt::registry* registry = nullptr;
    const entt::entity entity = animExEntity(opaque, entityId, registry);
    if (entity == entt::null) return 0;
    return TweenSystem::Stop(*registry, entity, id);
}

// id 0 asks about ANY tween of the entity (TweenSystem's own calls name one).
int scriptAnimExTweenIsActive(void* opaque, SupersonicEntity entityId, unsigned int id) {
    entt::registry* registry = nullptr;
    const entt::entity entity = animExEntity(opaque, entityId, registry);
    if (entity == entt::null) return 0;
    if (id != 0) return TweenSystem::IsActive(*registry, entity, id) ? 1 : 0;

    const auto* component = registry->try_get<TweenComponent>(entity);
    if (!component) return 0;
    for (const Tween& tween : component->tweens) {
        if (!tween.finished) return 1;
    }
    return 0;
}

int scriptAnimExTweenIsFinished(void* opaque, SupersonicEntity entityId, unsigned int id) {
    entt::registry* registry = nullptr;
    const entt::entity entity = animExEntity(opaque, entityId, registry);
    if (entity == entt::null) return 0;
    if (id != 0) return TweenSystem::IsFinished(*registry, entity, id) ? 1 : 0;

    const auto* component = registry->try_get<TweenComponent>(entity);
    if (!component) return 0;
    for (const Tween& tween : component->tweens) {
        if (tween.finished) return 1;
    }
    return 0;
}

SpriteAnimationComponent* animExSprite(void* opaque, SupersonicEntity entityId) {
    entt::registry* registry = nullptr;
    const entt::entity entity = animExEntity(opaque, entityId, registry);
    if (entity == entt::null) return nullptr;
    return registry->try_get<SpriteAnimationComponent>(entity);
}

void scriptAnimExSpritePlay(void* opaque, SupersonicEntity entityId) {
    SpriteAnimationComponent* sprite = animExSprite(opaque, entityId);
    if (!sprite) return;
    // A non-looping run that stopped on its last cell would stop again on its next step; "play" on it means from the top.
    if (SpriteEvents::IsFinished(*sprite)) {
        sprite->frame = 0;
        sprite->elapsed = 0.0f;
    }
    sprite->playing = true;
}

void scriptAnimExSpriteStop(void* opaque, SupersonicEntity entityId) {
    if (SpriteAnimationComponent* sprite = animExSprite(opaque, entityId)) sprite->playing = false;
}

void scriptAnimExSpriteRestart(void* opaque, SupersonicEntity entityId) {
    SpriteAnimationComponent* sprite = animExSprite(opaque, entityId);
    if (!sprite) return;
    sprite->frame = 0;
    sprite->elapsed = 0.0f;
    sprite->playing = true;
}

void scriptAnimExSpriteSetFrame(void* opaque, SupersonicEntity entityId, unsigned int frame) {
    SpriteAnimationComponent* sprite = animExSprite(opaque, entityId);
    if (!sprite) return;
    // A run with no cells has nothing to show; one with some is clamped to its last, never past it.
    const uint32_t count = sprite->resolvedFrameCount();
    if (count == 0) return;
    sprite->frame = std::min<uint32_t>(frame, count - 1);
    sprite->elapsed = 0.0f;
}

int scriptAnimExSpriteIsFinished(void* opaque, SupersonicEntity entityId) {
    const SpriteAnimationComponent* sprite = animExSprite(opaque, entityId);
    return (sprite && SpriteEvents::IsFinished(*sprite)) ? 1 : 0;
}

// A sprite list's entry as the script reads it. The name is the id events->nameId answers; the entity is the token of the owner, 0 when it is gone. `clip` and `time` are the
// fields of a skeletal entry, which a script is not given, so they are zero here whatever the entry holds (the record keeps its 32 bytes).
int animExEventAt(entt::registry& registry, const std::vector<AnimationEvent>& list, int index, SupersonicAnimationEvent* out) {
    if (!out || index < 0 || static_cast<size_t>(index) >= list.size()) return 0;
    const AnimationEvent& event = list[static_cast<size_t>(index)];
    out->entity = ScriptEngine::TokenOf(registry, event.entity);
    out->kind = event.kind;
    out->name = event.nameId;
    out->clip = 0;
    out->frame = event.frame;
    out->time = 0.0f;
    out->reserved = 0;
    return 1;
}

int scriptAnimExSpriteEventCount(void* opaque) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return 0;
    const AnimationEvents* events = FindAnimationEvents(*registry);
    return events ? static_cast<int>(events->sprite.size()) : 0;
}

int scriptAnimExSpriteEventAt(void* opaque, int index, SupersonicAnimationEvent* out) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return 0;
    const AnimationEvents* events = FindAnimationEvents(*registry);
    return events ? animExEventAt(*registry, events->sprite, index, out) : 0;
}

// ---- Authored parameters and per-entity scratch --------------------------
//
// A linear scan over a handful of named pairs, not a map. A script carries a
// few parameters, the vector is contiguous, and the names are short - a hash
// map would allocate per entity to save a comparison that costs nothing at this
// size. If a script ever carries fifty of these, revisit it then and not now.
float* findNamed(std::vector<std::pair<std::string, float>>& values, const char* name) {
    if (!name) return nullptr;
    for (auto& [key, value] : values) {
        if (key == name) return &value;
    }
    return nullptr;
}

float scriptParam(void* opaque, SupersonicEntity entity, const char* name, float fallback) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return fallback;
    const entt::entity handle = ScriptEngine::EntityOf(*registry, entity);
    if (handle == entt::null) return fallback;

    auto* script = registry->try_get<ScriptComponent>(handle);
    if (!script) return fallback;

    const float* found = findNamed(script->parameters, name);
    return found ? *found : fallback;
}

float scriptGetState(void* opaque, SupersonicEntity entity, const char* name, float fallback) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return fallback;
    const entt::entity handle = ScriptEngine::EntityOf(*registry, entity);
    if (handle == entt::null) return fallback;

    auto* script = registry->try_get<ScriptComponent>(handle);
    if (!script) return fallback;

    const float* found = findNamed(script->state, name);
    return found ? *found : fallback;
}

void scriptSetState(void* opaque, SupersonicEntity entity, const char* name, float value) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !name) return;
    const entt::entity handle = ScriptEngine::EntityOf(*registry, entity);
    if (handle == entt::null) return;

    auto* script = registry->try_get<ScriptComponent>(handle);
    if (!script) return;

    if (float* found = findNamed(script->state, name)) {
        *found = value;
        return;
    }
    // Bounded, so a script writing a name built from a counter cannot grow this
    // without limit - which is the shape of the bug that would only show up
    // after an hour of play.
    constexpr size_t kMaxStateEntries = 32;
    if (script->state.size() < kMaxStateEntries) {
        script->state.emplace_back(name, value);
    }
}

// ---- The world block -----------------------------------------------------
//
// Contacts and the command queue live in the registry's context, the same place
// AudioSystem keeps its engine pointer. That keeps ScriptEngine's own signature
// unchanged, and means anything holding the registry can reach them - including
// a game that links the library rather than driving the editor.

ContactTracker* trackerFor(entt::registry& registry) {
    auto* slot = registry.ctx().find<ContactTracker*>();
    return slot ? *slot : nullptr;
}

ScriptEngine::PendingCommands& commandsFor(entt::registry& registry) {
    if (auto* existing = registry.ctx().find<ScriptEngine::PendingCommands>()) {
        return *existing;
    }
    return registry.ctx().emplace<ScriptEngine::PendingCommands>();
}

int scriptContactCount(void* opaque, SupersonicEntity entity) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return 0;
    auto* tracker = trackerFor(*registry);
    if (!tracker) return 0;
    const entt::entity handle = ScriptEngine::EntityOf(*registry, entity);
    if (handle == entt::null) return 0;
    return static_cast<int>(tracker->CountFor(handle));
}

// contactAt and contactAtEx are one function: the extra three out pointers are the 14.5 detail, and contactAt passes none.
int contactAtDetail(void* opaque, SupersonicEntity entity, int index,
                    SupersonicEntity* outOther, float outNormal[3],
                    int* outPhase, int* outIsTrigger,
                    float outPoint[3], float* outImpulse, float* outApproachSpeed) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || index < 0) return 0;

    auto* tracker = trackerFor(*registry);
    if (!tracker) return 0;

    const entt::entity handle = ScriptEngine::EntityOf(*registry, entity);
    if (handle == entt::null) return 0;

    const auto* events = tracker->For(handle);
    if (!events || static_cast<size_t>(index) >= events->size()) return 0;

    const auto& event = (*events)[static_cast<size_t>(index)];
    // Every out pointer is optional, matching raycast: a script that only wants
    // to know WHO it touched should not have to declare three unused locals.
    //
    // The partner as a token, which is 0 when it no longer exists: an Exit can be about an
    // entity destroyed at the end of the previous tick, whose handle the tracker rebuilt from
    // its packed pair key. TokenOf refuses that handle before it reaches the id allocator, so a
    // script cannot name a destroyed partner and nothing is minted for it.
    if (outOther) *outOther = ScriptEngine::TokenOf(*registry, event.other);
    if (outNormal) {
        outNormal[0] = event.normal.x;
        outNormal[1] = event.normal.y;
        outNormal[2] = event.normal.z;
    }
    if (outPhase) *outPhase = static_cast<int>(event.phase);
    if (outIsTrigger) *outIsTrigger = event.isTrigger ? 1 : 0;
    if (outPoint) {
        outPoint[0] = event.point.x;
        outPoint[1] = event.point.y;
        outPoint[2] = event.point.z;
    }
    if (outImpulse) *outImpulse = event.impulse;
    if (outApproachSpeed) *outApproachSpeed = event.approachSpeed;
    return 1;
}

int scriptContactAt(void* opaque, SupersonicEntity entity, int index,
                    SupersonicEntity* outOther, float outNormal[3],
                    int* outPhase, int* outIsTrigger) {
    return contactAtDetail(opaque, entity, index, outOther, outNormal, outPhase, outIsTrigger, nullptr, nullptr, nullptr);
}

int scriptContactAtEx(void* opaque, SupersonicEntity entity, int index,
                      SupersonicEntity* outOther, float outNormal[3],
                      int* outPhase, int* outIsTrigger,
                      float outPoint[3], float* outImpulse, float* outApproachSpeed) {
    return contactAtDetail(opaque, entity, index, outOther, outNormal, outPhase, outIsTrigger, outPoint, outImpulse, outApproachSpeed);
}

// 14.19 (HP14). The surface of the other side of a contact, the same event contactAt reads at that index.
unsigned int scriptContactSurface(void* opaque, SupersonicEntity entity, int index) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || index < 0) return 0;

    auto* tracker = trackerFor(*registry);
    if (!tracker) return 0;

    const entt::entity handle = ScriptEngine::EntityOf(*registry, entity);
    if (handle == entt::null) return 0;

    const auto* events = tracker->For(handle);
    if (!events || static_cast<size_t>(index) >= events->size()) return 0;
    return (*events)[static_cast<size_t>(index)].surface;
}

// Bounded. A script spawning every frame without meaning to would otherwise
// fill memory before anyone noticed, and the symptom would be an
// out-of-memory crash rather than a scene full of crates.
// (The name is older than the tick that applies the queue: the cap is per tick, the queue being drained in every tick's `commands` step.)
constexpr size_t kMaxSpawnsPerFrame = 256;

void scriptSpawnPrefab(void* opaque, const char* prefabPath, const float position[3]) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !prefabPath) return;

    ScriptEngine::PendingCommands& queue = commandsFor(*registry);
    if (queue.spawns.size() >= kMaxSpawnsPerFrame) return;

    ScriptEngine::PendingCommands::Spawn spawn;
    spawn.prefabPath = prefabPath;
    if (position) spawn.position = glm::vec3(position[0], position[1], position[2]);
    // Reserved now, applied later: the entity does not exist until the end of the tick, but
    // its identity can already be decided. kNone in a registry that is not in use. This slot hands
    // it to nobody (spawnPrefabEx below does); here it makes the id the spawn will have a property
    // of the queue and not of whichever spawn happens to be applied first.
    spawn.reservedId = EntityIds::Reserve(*registry);
    queue.spawns.push_back(std::move(spawn));
}

// 14.6. The same queue, the same cap, the same id reserved when the spawn is queued, and the token for that id handed back: a
// script can name the thing it spawned before it exists (setActive it, setPosition it). The token names nothing until the
// end of the tick that asked - EntityOf finds no entity with that id yet - and the entity that is created there takes exactly that id
// (InstantiatePrefab's reservedId). A refusal is 0: no path, the cap, or ids that have run out; a spawn that is accepted and
// then fails (a prefab that is missing) leaves its token naming nothing for good.
//
// Handing a script a token for an entity-to-be puts the registry in use for stable ids, as handing it any other token does
// (TokenOf): a registry that was never in use would reserve nothing, and the answer would be a 0 that is not a refusal.
SupersonicEntity scriptSpawnPrefabEx(void* opaque, const char* prefabPath, const float position[3]) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !prefabPath || !*prefabPath) return SUPERSONIC_ENTITY_NONE;

    ScriptEngine::PendingCommands& queue = commandsFor(*registry);
    if (queue.spawns.size() >= kMaxSpawnsPerFrame) return SUPERSONIC_ENTITY_NONE;

    EntityIds::Attach(*registry);
    const EntityIds::Id reserved = EntityIds::Reserve(*registry);
    if (reserved == EntityIds::kNone) return SUPERSONIC_ENTITY_NONE;   // the ids ran out: it cannot be named, so it is not queued

    ScriptEngine::PendingCommands::Spawn spawn;
    spawn.prefabPath = prefabPath;
    if (position) spawn.position = glm::vec3(position[0], position[1], position[2]);
    spawn.reservedId = reserved;
    queue.spawns.push_back(std::move(spawn));
    return ScriptEngine::TokenFromId(*registry, reserved);
}

// 14.6. Queued, for the reason spawn, destroy and setPosition are: applied the moment it was asked, the first switch-off of a pass
// would be invisible to the systems that have already looked and visible to the scripts that run after it. The target is kept as
// an ID, not a handle, so a token returned by spawnPrefabEx in this very pass reaches the entity the same boundary creates; the
// scene the token belongs to is checked now (IdFromToken refuses another scene's) and the id is resolved when the op is applied.
void scriptSetActive(void* opaque, SupersonicEntity entity, int active) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return;
    const EntityIds::Id id = ScriptEngine::IdFromToken(*registry, entity);
    if (id == EntityIds::kNone) return;
    ScriptEngine::PendingCommands::ActivationOp op;
    op.id = id;
    op.active = active != 0;
    commandsFor(*registry).activations.push_back(op);
}

// 14.6. What the pass began with: nothing a script of this pass queued has been applied.
int scriptIsActive(void* opaque, SupersonicEntity entity) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return 0;
    const entt::entity handle = ScriptEngine::EntityOf(*registry, entity);
    if (handle == entt::null) return 0;
    return Activation::IsActive(*registry, handle) ? 1 : 0;
}

void scriptLoadScene(void* opaque, const char* scenePath) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !scenePath || !*scenePath) return;

    // Published by SupersonicApp, the way the contact tracker and the audio
    // engine are. Absent means nobody is driving a frame loop - a test
    // exercising scripts against a bare registry - and asking for a scene there
    // is a no-op rather than a crash.
    auto* slot = registry->ctx().find<SceneManager*>();
    if (!slot || !*slot) return;

    // Already deferred by the manager: RequestLoad records the wish and
    // ApplyPending performs it after the frame's iteration has finished. So
    // this needs no queue of its own, unlike spawn and destroy.
    (*slot)->RequestLoad(scenePath);
}

void scriptDestroyEntity(void* opaque, SupersonicEntity entity) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return;
    const entt::entity handle = ScriptEngine::EntityOf(*registry, entity);
    if (handle == entt::null) return;
    commandsFor(*registry).destroys.push_back(handle);
}

void scriptGetVelocity(void* opaque, SupersonicEntity entity, float outVelocity[3]) {
    if (!outVelocity) return;
    outVelocity[0] = outVelocity[1] = outVelocity[2] = 0.0f;

    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return;
    const entt::entity handle = ScriptEngine::EntityOf(*registry, entity);
    if (handle == entt::null) return;

    if (const auto* body = registry->try_get<RigidBodyComponent>(handle)) {
        outVelocity[0] = body->velocity.x;
        outVelocity[1] = body->velocity.y;
        outVelocity[2] = body->velocity.z;
    }
}

void scriptSetVelocity(void* opaque, SupersonicEntity entity, const float velocity[3]) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !velocity) return;
    const entt::entity handle = ScriptEngine::EntityOf(*registry, entity);
    if (handle == entt::null) return;

    if (auto* body = registry->try_get<RigidBodyComponent>(handle)) {
        body->velocity = glm::vec3(velocity[0], velocity[1], velocity[2]);
    }
}

void scriptAddForce(void* opaque, SupersonicEntity entity, const float force[3]) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !force) return;
    const entt::entity handle = ScriptEngine::EntityOf(*registry, entity);
    if (handle == entt::null) return;

    auto* body = registry->try_get<RigidBodyComponent>(handle);
    if (!body) return;

    // An impulse, not an accumulated force. There is no force accumulator on
    // the body and the solver reads velocity directly, so anything else would
    // misrepresent when it takes effect. Divided by mass, because a heavy thing
    // moving less is the part callers actually expect.
    const float inverseMass = body->mass > 0.0f ? 1.0f / body->mass : 0.0f;
    body->velocity += glm::vec3(force[0], force[1], force[2]) * inverseMass;
}

// ---- Positions, appended in 14.0 -------------------------------------------
//
// Reads come from the registry as it stands, and the registry holds the world as it stood
// when the script pass began: ScriptEngine::Update collects every script's result and writes
// the lot back after the last script. So these answer the same to every script in a pass,
// whatever order the scripts run in.

int scriptEntityValid(void* opaque, SupersonicEntity entity) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return 0;
    const entt::entity handle = ScriptEngine::EntityOf(*registry, entity);
    return (handle != entt::null && registry->valid(handle)) ? 1 : 0;
}

int scriptGetPosition(void* opaque, SupersonicEntity entity, float out[3]) {
    if (!out) return 0;
    out[0] = out[1] = out[2] = 0.0f;

    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return 0;
    const entt::entity handle = ScriptEngine::EntityOf(*registry, entity);
    if (handle == entt::null) return 0;

    const auto* transform = registry->try_get<TransformComponent>(handle);
    if (!transform) return 0;
    out[0] = transform->position.x;
    out[1] = transform->position.y;
    out[2] = transform->position.z;
    return 1;
}

// The world matrix of an entity, composed from the LOCAL transforms of it and its ancestors
// exactly as TransformSystem::UpdateWorldTransforms composes them: climb the parent chain with a
// guard against a cycle, then multiply from the topmost ancestor down, each by
// TransformComponent::getModelMatrix (which builds its rotation with DetMath::sincos and not
// with libm).
//
// It must NOT call TransformSystem::GetWorldMatrix. That returns the WorldTransformComponent
// cache first, which is filled once per frame (and PhysicsSystem documents it as one step stale
// inside a frame), so a tick that read it would answer from before the tick's own motion. And it
// must not use glm::rotate or std::sin: either would make the answer a function of the C
// runtime, which a replay cannot have. Cost is the depth of the chain.
//
// THE CYCLE GUARD IS THE SAME RULE AS THE TRANSFORM PASS'S (stop when the next parent is a node
// already in the chain) AND NOT THE SAME CODE, for a reason that pass does not share. It rescans the
// whole chain for every ancestor, which is the square of the depth, and gets away with it because it
// memoises: one climb per frame, the rest of the frame reads the cache. This function must not read
// that cache and memoises nothing, so every call pays the full climb, and a script asking about the
// bottom of one deep chain every tick paid the square of its depth every tick (64000 deep: 0.9 s a
// call). So a short chain, which is every chain a scene is built with, is scanned as before, and a
// long one carries a set beside the vector: the same answer, the depth in cost. The set is only ever
// asked whether a node is in it, never walked, so nothing here depends on its order.
constexpr size_t kLinearScanLimit = 32;

glm::mat4 composeWorldFromLocals(const entt::registry& registry, entt::entity entity) {
    std::vector<entt::entity> chain;
    chain.reserve(8);
    std::unordered_set<entt::entity> wide;   // chain's members, once it is past kLinearScanLimit
    entt::entity current = entity;
    while (current != entt::null) {
        chain.push_back(current);
        if (chain.size() == kLinearScanLimit + 1) wide.insert(chain.begin(), chain.end());
        else if (chain.size() > kLinearScanLimit + 1) wide.insert(current);

        const auto* hierarchy = registry.try_get<HierarchyComponent>(current);
        const entt::entity parent = hierarchy ? hierarchy->parent : entt::null;

        if (parent == entt::null || !registry.valid(parent) ||
            !registry.all_of<TransformComponent>(parent)) {
            break;
        }

        // A malformed cycle: stop when we come back to something already in the chain.
        bool seen = false;
        if (chain.size() <= kLinearScanLimit) {
            for (const entt::entity visited : chain) {
                if (visited == parent) { seen = true; break; }
            }
        } else {
            seen = wide.count(parent) != 0;
        }
        if (seen) break;

        current = parent;
    }

    glm::mat4 world(1.0f);
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        world = world * registry.get<TransformComponent>(*it).getModelMatrix();
    }
    return world;
}

int scriptGetWorldPosition(void* opaque, SupersonicEntity entity, float out[3]) {
    if (!out) return 0;
    out[0] = out[1] = out[2] = 0.0f;

    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return 0;
    const entt::entity handle = ScriptEngine::EntityOf(*registry, entity);
    if (handle == entt::null || !registry->all_of<TransformComponent>(handle)) return 0;

    const glm::mat4 world = composeWorldFromLocals(*registry, handle);
    out[0] = world[3][0];
    out[1] = world[3][1];
    out[2] = world[3][2];
    return 1;
}

void scriptSetPosition(void* opaque, SupersonicEntity entity, const float position[3]) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !position) return;
    const entt::entity handle = ScriptEngine::EntityOf(*registry, entity);
    if (handle == entt::null || !registry->all_of<TransformComponent>(handle)) return;

    // Queued, like spawn and destroy, and for a stronger reason than theirs: applied at once it
    // would make what a LATER script reads depend on whether this one ran first. The target's id
    // rides with the op because it is the sort key at the boundary and because the handle alone
    // could by then name another entity.
    ScriptEngine::PendingCommands::PositionOp op;
    op.entity = handle;
    op.id = EntityIds::Of(*registry, handle);
    op.position = glm::vec3(position[0], position[1], position[2]);
    commandsFor(*registry).positionOps.push_back(op);
}

// ---- The log block ----------------------------------------------------------

void scriptLogMessage(void*, int level, const char* text) {
    if (!text) return;
    // Anything below the first level is a trace and anything above the last an error, so a
    // plugin built against a newer header is logged rather than dropped.
    Log::Level mapped = Log::Level::Error;
    if (level <= SUPERSONIC_SCRIPT_LOG_TRACE) mapped = Log::Level::Trace;
    else if (level == SUPERSONIC_SCRIPT_LOG_INFO) mapped = Log::Level::Info;
    else if (level == SUPERSONIC_SCRIPT_LOG_WARNING) mapped = Log::Level::Warning;
    Log::Submit(mapped, "Script", text);
}

// ---- The lookup block, appended in 14.1 ----------------------------------------------------
//
// `opaque` is the registry. The reads answer from the registry as it stands - and group changes are
// queued to the tick boundary, so what they read is the same to every script of a pass. Several-entity
// answers are in EntityLookup's canonical order; the tokens are made in that order, which is the order
// the ids of entities that had none are handed out in.

SupersonicEntity scriptFindByName(void* opaque, const char* name) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !name) return SUPERSONIC_ENTITY_NONE;
    const entt::entity found = EntityLookup::FindByName(*registry, name);
    return found == entt::null ? SUPERSONIC_ENTITY_NONE : ScriptEngine::TokenOf(*registry, found);
}

// findAllByName and findInGroup answer alike: the entities, then the tokens of as many as fit, and the
// TOTAL as the result (like snprintf), so a caller can size a buffer by asking with capacity 0.
int writeTokens(entt::registry& registry, const std::vector<entt::entity>& found,
                SupersonicEntity* out, int capacity) {
    if (out && capacity > 0) {
        const size_t room = static_cast<size_t>(capacity);
        const size_t count = found.size() < room ? found.size() : room;
        for (size_t i = 0; i < count; ++i) out[i] = ScriptEngine::TokenOf(registry, found[i]);
    }
    const size_t total = found.size();
    return total > static_cast<size_t>(std::numeric_limits<int>::max())
               ? std::numeric_limits<int>::max()
               : static_cast<int>(total);
}

int scriptFindAllByName(void* opaque, const char* name, SupersonicEntity* out, int capacity) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !name) return 0;
    std::vector<entt::entity> found;
    EntityLookup::FindAllByName(*registry, name, found);
    return writeTokens(*registry, found, out, capacity);
}

int scriptGetName(void* opaque, SupersonicEntity entity, char* out, int capacity) {
    if (!out || capacity <= 0) return 0;
    out[0] = '\0';

    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return 0;
    const entt::entity handle = ScriptEngine::EntityOf(*registry, entity);
    if (handle == entt::null) return 0;
    const auto* tag = registry->try_get<TagComponent>(handle);
    if (!tag) return 0;
    return copyTextCutOnACharacter(tag->tag, out, capacity);
}

int scriptIsInGroup(void* opaque, SupersonicEntity entity, const char* group) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !group) return 0;
    const entt::entity handle = ScriptEngine::EntityOf(*registry, entity);
    if (handle == entt::null) return 0;
    return EntityLookup::InGroup(*registry, handle, group) ? 1 : 0;
}

int scriptFindInGroup(void* opaque, const char* group, SupersonicEntity* out, int capacity) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !group) return 0;
    std::vector<entt::entity> found;
    EntityLookup::FindInGroup(*registry, group, found);
    return writeTokens(*registry, found, out, capacity);
}

// Queued, and for the reason setPosition is: applied at once it would make what a LATER script reads
// depend on whether this one ran first, and the order scripts run in is pool order. The target's id
// rides with the op - the sort key at the boundary, and the check that the handle still holds the
// entity that was asked about. A token that names nothing, and a group with no name, queue nothing.
void queueGroupOp(void* opaque, SupersonicEntity entity, const char* group, bool add) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !group || !*group) return;
    const entt::entity handle = ScriptEngine::EntityOf(*registry, entity);
    if (handle == entt::null) return;

    ScriptEngine::PendingCommands::GroupOp op;
    op.entity = handle;
    op.id = EntityIds::Of(*registry, handle);
    op.name = group;
    op.add = add;
    commandsFor(*registry).groupOps.push_back(std::move(op));
}

void scriptAddToGroup(void* opaque, SupersonicEntity entity, const char* group) {
    queueGroupOp(opaque, entity, group, true);
}

void scriptRemoveFromGroup(void* opaque, SupersonicEntity entity, const char* group) {
    queueGroupOp(opaque, entity, group, false);
}

// ---- The events block, appended in 14.1 ----------------------------------------------------

// The names a script has emitted under, by their 32-bit id, so a collision between two different names
// can be reported when it is seen (a collision is a wrong match and never a crash, but a game would
// rather be told than debug it). Bounded: a script that built a name from a counter must not grow this
// without limit. Not state, not in the hash, and nothing reads it but the warning.
struct EmittedNames {
    struct Entry {
        std::string name;
        bool warned{false};
    };
    std::map<uint32_t, Entry> byId;
};

void noteEmittedName(entt::registry& registry, uint32_t id, const char* name) {
    constexpr size_t kMaxRemembered = 256;
    auto* known = registry.ctx().find<EmittedNames>();
    if (!known) known = &registry.ctx().emplace<EmittedNames>();
    auto it = known->byId.find(id);
    if (it == known->byId.end()) {
        if (known->byId.size() < kMaxRemembered) known->byId.emplace(id, EmittedNames::Entry{name, false});
        return;
    }
    if (it->second.name != name && !it->second.warned) {
        it->second.warned = true;
        SUPERSONIC_LOG_WARN("Script") << "The event names '" << it->second.name << "' and '" << name
                                       << "' have the same id (" << id << "); a listener cannot tell them apart. "
                                          "Rename one.";
    }
}

unsigned int scriptEventNameId(void*, const char* name) {
    return EventQueue::NameId(name ? name : "");
}

void scriptEventEmit(void* opaque, const char* name, SupersonicEntity source, SupersonicEntity target,
                     const float value[4]) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return;

    EventQueue::Event event;
    event.kind = EventQueue::kUser;
    event.name = EventQueue::NameId(name ? name : "");
    // The ids inside the tokens, and never the tokens: the queue and the hash hold no scene generation.
    // A token of another scene is 0 here, which is what it names.
    event.source = ScriptEngine::IdFromToken(*registry, source);
    event.target = ScriptEngine::IdFromToken(*registry, target);
    if (value) {
        for (int i = 0; i < 4; ++i) event.value[i] = value[i];
    }
    noteEmittedName(*registry, event.name, name ? name : "");
    // Refused (and counted, and logged) when this is not tick code; the queue says so.
    EventQueue::Emit(*registry, event);
}

int scriptEventCount(void* opaque) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return 0;
    const size_t count = EventQueue::Current(*registry).size();
    return count > static_cast<size_t>(std::numeric_limits<int>::max()) ? std::numeric_limits<int>::max()
                                                                         : static_cast<int>(count);
}

int scriptEventAt(void* opaque, int index, SupersonicEvent* out) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || !out || index < 0) return 0;
    const std::vector<EventQueue::Event>& current = EventQueue::Current(*registry);
    if (static_cast<size_t>(index) >= current.size()) return 0;

    const EventQueue::Event& event = current[static_cast<size_t>(index)];
    out->kind = event.kind;
    out->name = event.name;
    // Ids become this scene's tokens here and nowhere else. TokenFromId checks nothing about the entity,
    // so an ENTITY_DESTROYED event's source still carries its number.
    out->source = ScriptEngine::TokenFromId(*registry, event.source);
    out->target = ScriptEngine::TokenFromId(*registry, event.target);
    for (int i = 0; i < 4; ++i) out->value[i] = event.value[i];
    return 1;
}

// ---- The time block, appended in 14.2 ----------------------------------------------------------
//
// Three REQUESTS on the game's pacing dial, each of which expires by itself, and the rules a script is
// held to are applied here as well as in the dial: the dial's own rules key off whether a tick is running,
// and a script's do not depend on that. A script can slow time but never stop it, freeze it for a moment
// and hold the engine's systems for a counted number of ticks; it cannot pause, cannot hold without end
// and cannot read any of it back (see ScriptPluginApi.h, SupersonicScriptTime, for why).

void scriptSetTimeScale(void* opaque, float scale) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return;
    // The dial itself ignores a NaN and a negative number and holds the top at 16. What a script adds is the
    // FLOOR: zero is a request to stop, and a stop nothing in a tick could undo is what this block exists not
    // to make, so it lands on the slowest a tick may ask for. The dial applies the same floor to a request
    // made inside a tick, but a driver that runs scripts without marking one must not be able to stop time
    // through here, so the rule is stated at the door as well.
    const float floored = (scale >= 0.0f && scale < TimeControl::kMinTickScale) ? TimeControl::kMinTickScale : scale;
    TimeControl::Get(*registry).SetScale(floored);
}

void scriptRequestHitStop(void* opaque, float seconds) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry) return;
    TimeControl::Get(*registry).RequestHitStop(seconds);
}

void scriptRequestWorldHold(void* opaque, int ticks) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (!registry || ticks <= 0) return;
    TimeControl::Get(*registry).RequestWorldHold(static_cast<uint32_t>(ticks));
}

// ---- The random block, appended in 14.3 ---------------------------------------------------------
//
// Four draws from a named stream. The `opaque` is a RandomBinding (the world and the entity being updated), and
// the stream of "the entity's own" is keyed here, by the engine, from that entity's identity: a script passes a
// flag and never a salt or a handle. A binding with no world (MakeBlocks was given none) answers every draw
// with 0: there is nothing to draw in, and a draw must not invent a service in some other world.

RandomStream* rngStreamFor(void* opaque, const char* name, int perEntity) {
    const auto* binding = static_cast<const ScriptEngine::RandomBinding*>(opaque);
    if (binding == nullptr || binding->registry == nullptr) return nullptr;
    const uint64_t salt = perEntity != 0 ? RandomService::EntitySalt(*binding->registry, binding->entity) : 0u;
    return &RandomService::Get(*binding->registry).Stream(name != nullptr ? std::string_view(name) : std::string_view(), salt);
}

float scriptRngUnit(void* opaque, const char* stream, int perEntity) {
    RandomStream* s = rngStreamFor(opaque, stream, perEntity);
    return s != nullptr ? s->Unit() : 0.0f;
}

float scriptRngRange(void* opaque, const char* stream, int perEntity, float lo, float hi) {
    RandomStream* s = rngStreamFor(opaque, stream, perEntity);
    return s != nullptr ? s->Range(lo, hi) : lo;
}

int scriptRngIntRange(void* opaque, const char* stream, int perEntity, int lo, int hi) {
    RandomStream* s = rngStreamFor(opaque, stream, perEntity);
    return s != nullptr ? s->IntRange(lo, hi) : lo;
}

int scriptRngChance(void* opaque, const char* stream, int perEntity, float probability) {
    RandomStream* s = rngStreamFor(opaque, stream, perEntity);
    return (s != nullptr && s->Chance(probability)) ? 1 : 0;
}

// ---- The character block, appended in 14.8 ------------------------------------------------------------------------------------------
//
// move, moveKinematic, addImpulse, addImpulseAtPoint and trySetHeight act at once on the registry, on entities named by token. The `opaque` is a CharacterBinding (the world, the
// script's own context and the entity it is running as), which lives on Update's stack for the call it was built for.
//
// THE OWN-ENTITY RULE. Update copies a script's transform into its context before the call and writes the context back over the transform after the LAST script of the pass, so a
// move the engine makes to the script's OWN entity inside the call would be overwritten by the position the context still held. For the entity the script is running as, the call
// therefore PUSHES the context's position, rotation and scale into the transform first (a script that just edited ctx->position, a teleport, is where the controller starts from) and
// PULLS the position back into the context after (so the write-back at the end of the pass stores the moved value; the rotation and the scale are what the script left them, a call moves
// only the position). For any other entity the registry is written and nothing else
// is done; if that entity has a script of its own it copies its transform in at its own turn, which is pool order, and a script must not rely on it.

using CharacterBinding = ScriptEngine::CharacterBinding;

bool isOwn(const CharacterBinding* binding, entt::entity entity) {
    return binding->context != nullptr && entity == binding->self && binding->registry->all_of<TransformComponent>(entity);
}

void pushContext(const CharacterBinding* binding) {
    auto& transform = binding->registry->get<TransformComponent>(binding->self);
    const SupersonicScriptContext& ctx = *binding->context;
    transform.position = glm::vec3(ctx.position[0], ctx.position[1], ctx.position[2]);
    transform.rotation = glm::vec3(ctx.rotation[0], ctx.rotation[1], ctx.rotation[2]);
    transform.scale = glm::vec3(ctx.scale[0], ctx.scale[1], ctx.scale[2]);
}

void pullContext(const CharacterBinding* binding) {
    const auto& transform = binding->registry->get<TransformComponent>(binding->self);
    SupersonicScriptContext& ctx = *binding->context;
    ctx.position[0] = transform.position.x; ctx.position[1] = transform.position.y; ctx.position[2] = transform.position.z;
}

// The entity a character call is about, or null: the binding is whole, and the token names a live entity of this scene.
entt::entity characterTarget(const CharacterBinding* binding, SupersonicEntity token) {
    if (binding == nullptr || binding->registry == nullptr) return entt::null;
    return ScriptEngine::EntityOf(*binding->registry, token);
}

int scriptCharacterMove(void* opaque, SupersonicEntity token, const float velocity[3], float deltaTime, SupersonicCharacterState* out) {
    auto* binding = static_cast<CharacterBinding*>(opaque);
    const entt::entity entity = characterTarget(binding, token);
    if (entity == entt::null || velocity == nullptr) return 0;
    const bool own = isOwn(binding, entity);
    if (own) pushContext(binding);
    const CharacterMoveResult result = CharacterController::Move(*binding->registry, entity, glm::vec3(velocity[0], velocity[1], velocity[2]), deltaTime);
    if (own) pullContext(binding);
    if (result.refused) return 0;
    if (out != nullptr) {
        const auto& state = binding->registry->get<CharacterControllerComponent>(entity).state;
        out->grounded = state.grounded ? 1 : 0;
        out->onWall = state.onWall ? 1 : 0;
        out->onCeiling = state.onCeiling ? 1 : 0;
        out->ticksSinceGrounded = state.ticksSinceGrounded;
        out->floorNormal[0] = state.floorNormal.x; out->floorNormal[1] = state.floorNormal.y; out->floorNormal[2] = state.floorNormal.z;
        out->wallNormal[0] = state.wallNormal.x; out->wallNormal[1] = state.wallNormal.y; out->wallNormal[2] = state.wallNormal.z;
        out->floorVelocity[0] = state.floorVelocity.x; out->floorVelocity[1] = state.floorVelocity.y; out->floorVelocity[2] = state.floorVelocity.z;
        out->velocity[0] = result.velocity.x; out->velocity[1] = result.velocity.y; out->velocity[2] = result.velocity.z;
        out->floorEntity = ScriptEngine::TokenOf(*binding->registry, state.floorEntity);
    }
    return 1;
}

int scriptCharacterMoveKinematic(void* opaque, SupersonicEntity token, const float target[3], float deltaTime) {
    auto* binding = static_cast<CharacterBinding*>(opaque);
    const entt::entity entity = characterTarget(binding, token);
    if (entity == entt::null || target == nullptr) return 0;   // a target that is not finite is MoveKinematic's refusal
    const bool own = isOwn(binding, entity);
    if (own) pushContext(binding);
    const bool moved = PhysicsSystem::MoveKinematic(*binding->registry, entity, glm::vec3(target[0], target[1], target[2]), deltaTime);
    if (own) pullContext(binding);
    return moved ? 1 : 0;
}

int scriptCharacterAddImpulse(void* opaque, SupersonicEntity token, const float impulse[3]) {
    auto* binding = static_cast<CharacterBinding*>(opaque);
    const entt::entity entity = characterTarget(binding, token);
    if (entity == entt::null || impulse == nullptr) return 0;
    return PhysicsSystem::AddImpulse(*binding->registry, entity, glm::vec3(impulse[0], impulse[1], impulse[2])) ? 1 : 0;
}

int scriptCharacterAddImpulseAtPoint(void* opaque, SupersonicEntity token, const float impulse[3], const float point[3]) {
    auto* binding = static_cast<CharacterBinding*>(opaque);
    const entt::entity entity = characterTarget(binding, token);
    if (entity == entt::null || impulse == nullptr || point == nullptr) return 0;
    return PhysicsSystem::AddImpulseAtPoint(*binding->registry, entity, glm::vec3(impulse[0], impulse[1], impulse[2]), glm::vec3(point[0], point[1], point[2])) ? 1 : 0;
}

int scriptCharacterTrySetHeight(void* opaque, SupersonicEntity token, float newHeight) {
    auto* binding = static_cast<CharacterBinding*>(opaque);
    const entt::entity entity = characterTarget(binding, token);
    if (entity == entt::null) return 0;
    const bool own = isOwn(binding, entity);
    if (own) pushContext(binding);
    const bool changed = CharacterController::TrySetHeight(*binding->registry, entity, newHeight);
    if (own) pullContext(binding);
    return changed ? 1 : 0;
}

// ---- The audio block, appended in 14.9 --------------------------------------------------------------------------------
//
// Every call goes to the AUDIO LEDGER of the registry in `opaque` (core/AudioLedger.hpp) and never to an audio engine: a handle is a number the ledger mints, and isPlaying and
// wasFinished are answered from the tick clock and the clip's length, so a script may branch on them and a replay still reproduces. What this file adds to the ledger's own rules is only
// the translation of the ABI's plain types: a string is copied on entry (and refused when it is null, empty or longer than 4096 bytes), a group number that is not one of the sixteen is Sfx, a
// position that is not finite is refused, and a block built with no world behind it is inert.
//
// The calls that name a handle (and the two reads) use the ledger the registry HAS: a registry that no sound was ever played in has nothing a handle could name, and asking must not make one, so a game
// that never plays carries no ledger, as the ledger's own header requires. play, playAt and setGroupVolume are the commands that make it (a refused play does not).

constexpr size_t kMaxAudioPathBytes = 4096;

AudioLedger* audioLedgerOf(void* opaque) {
    auto* registry = static_cast<entt::registry*>(opaque);
    return registry ? registry->ctx().find<AudioLedger>() : nullptr;
}

// The path a script gave, copied; false for one that names nothing: null, empty, or not ended within the bound.
bool audioPathOf(const char* path, std::string& out) {
    if (path == nullptr || path[0] == '\0') return false;
    const void* end = std::memchr(path, 0, kMaxAudioPathBytes + 1);
    if (end == nullptr) return false;
    out.assign(path, static_cast<const char*>(end));
    return true;
}

// A group number from a script: one of the sixteen, or Sfx, as the ledger itself reads a group it was handed that is none.
uint8_t audioGroupOf(int group) {
    return group >= 0 && group < static_cast<int>(AudioGroups::kSlots) ? static_cast<uint8_t>(group) : AudioGroups::Sfx;
}

unsigned int scriptAudioPlay(void* opaque, const char* path, float volume, float pitch, int loop, int group) {
    std::string name;
    if (opaque == nullptr || !audioPathOf(path, name)) return 0;
    AudioPlayParams params;
    params.loop = loop != 0;
    params.volume = volume;
    params.pitch = pitch;
    params.group = audioGroupOf(group);
    return AudioLedger::For(*static_cast<entt::registry*>(opaque)).Play(name, params);
}

unsigned int scriptAudioPlayAt(void* opaque, const char* path, const float position[3], float volume, float pitch, int group) {
    std::string name;
    if (opaque == nullptr || position == nullptr || !audioPathOf(path, name)) return 0;
    if (!std::isfinite(position[0]) || !std::isfinite(position[1]) || !std::isfinite(position[2])) return 0;
    AudioPlayParams params;
    params.volume = volume;
    params.pitch = pitch;
    params.group = audioGroupOf(group);
    return AudioLedger::For(*static_cast<entt::registry*>(opaque)).PlayAt(name, glm::vec3(position[0], position[1], position[2]), params);
}

void scriptAudioStop(void* opaque, unsigned int handle, float fadeSeconds) {
    if (AudioLedger* ledger = audioLedgerOf(opaque)) ledger->Stop(handle, fadeSeconds);
}

void scriptAudioSetVolume(void* opaque, unsigned int handle, float volume, float fadeSeconds) {
    if (AudioLedger* ledger = audioLedgerOf(opaque)) ledger->SetVolume(handle, volume, fadeSeconds);
}

void scriptAudioSetPitch(void* opaque, unsigned int handle, float pitch) {
    if (AudioLedger* ledger = audioLedgerOf(opaque)) ledger->SetPitch(handle, pitch);
}

void scriptAudioPause(void* opaque, unsigned int handle, int paused) {
    if (AudioLedger* ledger = audioLedgerOf(opaque)) ledger->Pause(handle, paused != 0);
}

void scriptAudioSeek(void* opaque, unsigned int handle, float seconds) {
    if (AudioLedger* ledger = audioLedgerOf(opaque)) ledger->Seek(handle, seconds);
}

int scriptAudioIsPlaying(void* opaque, unsigned int handle) {
    const AudioLedger* ledger = audioLedgerOf(opaque);
    return ledger && ledger->IsPlaying(handle) ? 1 : 0;
}

int scriptAudioWasFinished(void* opaque, unsigned int handle) {
    const AudioLedger* ledger = audioLedgerOf(opaque);
    return ledger && ledger->WasFinished(handle) ? 1 : 0;
}

void scriptAudioSetGroupVolume(void* opaque, int group, float volume, float fadeSeconds) {
    if (opaque == nullptr || group < 0 || group >= static_cast<int>(AudioGroups::kSlots)) return;
    AudioLedger::For(*static_cast<entt::registry*>(opaque)).SetGroupVolume(static_cast<uint8_t>(group), volume, fadeSeconds);
}

} // namespace

extern "C" void builtinRotator(SupersonicScriptContext* ctx) {
    ctx->rotation[1] += 0.8f * ctx->deltaTime;
}

extern "C" void builtinOscillator(SupersonicScriptContext* ctx) {
    // Exact frame-to-frame delta of 0.5*sin(2t), applied relative to wherever
    // the entity already is. The old version snapped every oscillator to an
    // absolute world height; integrating sin() instead would change both the
    // amplitude and the phase the name implies, and accumulate float error.
    const float now = ctx->elapsed;
    const float previous = now - ctx->deltaTime;
    ctx->position[1] += (DetMath::sin(now * 2.0f) - DetMath::sin(previous * 2.0f)) * 0.5f;
}

extern "C" void builtinSpinner(SupersonicScriptContext* ctx) {
    ctx->rotation[0] += 0.4f * ctx->deltaTime;
    ctx->rotation[1] += 0.9f * ctx->deltaTime;
    ctx->rotation[2] += 0.2f * ctx->deltaTime;
}

extern "C" void builtinPulse(SupersonicScriptContext* ctx) {
    const float s = 1.0f + 0.15f * DetMath::sin(ctx->elapsed * 3.0f);
    ctx->scale[0] = s;
    ctx->scale[1] = s;
    ctx->scale[2] = s;
}

// TimedDestroyScript (S27): ends its own entity after `Lifetime` seconds, counted in TICKS of the fixed step.
//
// The count is the script's own STATE, one more each time it RUNS, and the end is the Nth run. It is not `elapsed`: a float of
// the world's seconds that loses a whole tick late in a long run, and an effect that ended a tick late is a different state hash.
// A script runs only when the simulation does (not in a held tick, not on a switched-off entity), so those ticks are not part of
// the effect's life either. The state is hashed (ScriptComponent::state is), so a recording and a checkpoint agree on it, and the
// destroy is the queued one every script has: applied at the end of the same tick, children with it, ENTITY_DESTROYED emitted.
// `TimedDestroyAt` (state, >= 0) ends it earlier than its lifetime says, and never later: the way an effect is told to finish.
extern "C" void builtinTimedDestroy(SupersonicScriptContext* ctx) {
    if (!ctx->data || !ctx->world || !ctx->world->destroyEntity) return;
    const SupersonicScriptData& data = *ctx->data;
    const SupersonicEntity self = ctx->entityId;
    const float lifetime = data.param(data.opaque, self, Effects::kLifetimeParameter, Effects::kDefaultLifetimeSeconds);
    float end = static_cast<float>(Effects::LifetimeTicks(lifetime, ctx->deltaTime));
    const float endAt = data.getState(data.opaque, self, Effects::kEndAtState, -1.0f);
    if (endAt >= 0.0f && endAt < end) end = endAt;   // a NaN is neither
    const float ran = data.getState(data.opaque, self, Effects::kTicksRunState, 0.0f) + 1.0f;
    data.setState(data.opaque, self, Effects::kTicksRunState, ran);
    if (ran >= end) ctx->world->destroyEntity(ctx->world->opaque, self);
}

} // namespace

void ScriptEngine::RegisterBuiltInScripts() {
    auto& registry = ScriptRegistry::Get();
    registry.Register("RotatorScript", &builtinRotator, ScriptRegistry::Origin::BuiltIn);
    registry.Register("OscillatorScript", &builtinOscillator, ScriptRegistry::Origin::BuiltIn);
    registry.Register("SpinnerScript", &builtinSpinner, ScriptRegistry::Origin::BuiltIn);
    registry.Register("PulseScript", &builtinPulse, ScriptRegistry::Origin::BuiltIn);
    registry.Register(Effects::kTimedDestroyScript, &builtinTimedDestroy, ScriptRegistry::Origin::BuiltIn);
}

// 14.15. The queue, the cap and the reserved id of spawnPrefabEx, with the caller's parameters kept beside the spawn: the effect is made in the `commands` step
// of the tick that asked (ApplyPendingCommands: Effects::Play), and the token handed back names nothing until then. A refusal is 0: no path, the cap (shared
// with spawnPrefab and spawnPrefabEx: 256 spawns a tick in all) or ids that have run out; a prefab that cannot be read, found at the end of the tick, leaves a
// token that names nothing for good.
SupersonicEntity ScriptEngine::QueueEffect(entt::registry& registry, const char* prefabPath, const glm::vec3& position, const Effects::Parameters* parameters) {
    if (!prefabPath || !*prefabPath) return SUPERSONIC_ENTITY_NONE;

    ScriptEngine::PendingCommands& queue = commandsFor(registry);
    if (queue.spawns.size() >= kMaxSpawnsPerFrame) return SUPERSONIC_ENTITY_NONE;

    EntityIds::Attach(registry);
    const EntityIds::Id reserved = EntityIds::Reserve(registry);
    if (reserved == EntityIds::kNone) return SUPERSONIC_ENTITY_NONE;

    ScriptEngine::PendingCommands::Spawn spawn;
    spawn.prefabPath = prefabPath;
    spawn.position = position;
    spawn.reservedId = reserved;
    if (parameters) {
        spawn.hasParameters = true;
        spawn.parameters = *parameters;
    }
    queue.spawns.push_back(std::move(spawn));
    return ScriptEngine::TokenFromId(registry, reserved);
}

// 14.15. Queued like every other command that changes the world, and kept as an ID so that an effect played in the same tick is found when the op is applied.
// 0 for a token of nothing in this scene (0, another scene's, one the engine did not make) and for a full queue (the spawn cap's number: a tick cannot ask
// for more stops than it could have played effects).
int ScriptEngine::QueueEffectStop(entt::registry& registry, SupersonicEntity token) {
    const EntityIds::Id id = ScriptEngine::IdFromToken(registry, token);
    if (id == EntityIds::kNone) return 0;

    ScriptEngine::PendingCommands& queue = commandsFor(registry);
    if (queue.stopEffects.size() >= kMaxSpawnsPerFrame) return 0;
    ScriptEngine::PendingCommands::StopEffectOp op;
    op.id = id;
    queue.stopEffects.push_back(op);
    return 1;
}

int ScriptEngine::QueueEffectOwner(entt::registry& registry, SupersonicEntity effect, SupersonicEntity owner) {
    ScriptEngine::PendingCommands::EffectOwnerOp op;
    op.effect = QueuedIdOf(registry, effect);
    if (op.effect == EntityIds::kNone) return 0;
    if (owner != SUPERSONIC_ENTITY_NONE) {
        // A token that names nothing is a refusal, never a clear: 0 is what takes an effect from its owner.
        op.owner = QueuedIdOf(registry, owner);
        if (op.owner == EntityIds::kNone) return 0;
    }

    ScriptEngine::PendingCommands& queue = commandsFor(registry);
    if (queue.effectOwners.size() >= kMaxSpawnsPerFrame) return 0;
    queue.effectOwners.push_back(op);
    return 1;
}

int ScriptEngine::QueueDecal(entt::registry& registry, SupersonicEntity on, const DecalSpawn& spawn) {
    ScriptEngine::PendingCommands::DecalOp op;
    if (on != SUPERSONIC_ENTITY_NONE) {
        // A token that names nothing is a refusal, never a decal on nothing: entt::null means "the world" to Decals::Place.
        op.on = QueuedIdOf(registry, on);
        if (op.on == EntityIds::kNone) return 0;
        op.world = false;
    }

    ScriptEngine::PendingCommands& queue = commandsFor(registry);
    if (queue.decals.size() >= kMaxSpawnsPerFrame) return 0;
    op.spawn = spawn;
    queue.decals.push_back(std::move(op));
    return 1;
}

int ScriptEngine::QueueRagdoll(entt::registry& registry, SupersonicEntity token, bool activate, const RagdollActivation& how) {
    const EntityIds::Id id = QueuedIdOf(registry, token);
    if (id == EntityIds::kNone) return 0;

    ScriptEngine::PendingCommands& queue = commandsFor(registry);
    if (queue.ragdolls.size() >= kMaxSpawnsPerFrame) return 0;
    ScriptEngine::PendingCommands::RagdollOp op;
    op.id = id;
    op.activate = activate;
    op.how = how;
    queue.ragdolls.push_back(std::move(op));
    return 1;
}

EntityIds::Id ScriptEngine::QueuedIdOf(const entt::registry& registry, SupersonicEntity token) {
    const EntityIds::Id id = IdFromToken(registry, token);
    if (id == EntityIds::kNone) return EntityIds::kNone;
    if (EntityIds::Find(registry, id) != entt::null) return id;
    // Not yet made: a spawn of this tick that will have it.
    if (const auto* queue = registry.ctx().find<PendingCommands>()) {
        for (const PendingCommands::Spawn& spawn : queue->spawns) {
            if (spawn.reservedId == id) return id;
        }
    }
    return EntityIds::kNone;
}

SupersonicEntity ScriptEngine::QueueProjectile(entt::registry& registry, const char* prefabPath, const glm::vec3& position, const glm::vec3& velocity, SupersonicEntity owner) {
    if (!prefabPath || !*prefabPath) return SUPERSONIC_ENTITY_NONE;

    ScriptEngine::PendingCommands& queue = commandsFor(registry);
    if (queue.spawns.size() >= kMaxSpawnsPerFrame) return SUPERSONIC_ENTITY_NONE;

    // Before the reserve, which this spawn's own id must not be one of.
    const EntityIds::Id shooter = QueuedIdOf(registry, owner);

    EntityIds::Attach(registry);
    const EntityIds::Id reserved = EntityIds::Reserve(registry);
    if (reserved == EntityIds::kNone) return SUPERSONIC_ENTITY_NONE;

    ScriptEngine::PendingCommands::Spawn spawn;
    spawn.prefabPath = prefabPath;
    spawn.position = position;
    spawn.reservedId = reserved;
    spawn.projectile = true;
    spawn.velocity = velocity;
    spawn.owner = shooter;
    queue.spawns.push_back(std::move(spawn));
    return ScriptEngine::TokenFromId(registry, reserved);
}

ScriptEngine::Blocks ScriptEngine::MakeBlocks(entt::registry& registry, RandomBinding* random, CharacterBinding* character) {
    // Positional, as it always was, and every member written: the header's order is the order
    // here. A member the header gains and this does not is a missing initialiser (-Wextra on
    // GCC and Clang, an error under SUPERSONIC_WERROR) and a silent nullptr on MSVC, which
    // test_scriptabi catches by reading every slot.
    return Blocks{
        SupersonicScriptInput{nullptr, scriptIsDown, scriptWasPressed, scriptWasReleased, scriptAxis,
                              scriptMouseDelta, scriptSetCursorMode, scriptCursorMode,
                              scriptPadConnected, scriptRumble, scriptVibrate},
        SupersonicScriptPhysics{&registry, scriptRaycast, scriptIsGrounded,
                                scriptRaycastEx, scriptIsGroundedEx, scriptLayerMask, scriptIgnoreCollision,
                                scriptRaycastAll, scriptOverlap, scriptShapeCast,
                                scriptSurfaceOf, scriptSurfaceId, scriptContactSurface, scriptRaycastSurface, scriptShapeCastSurface,
                                scriptRaycastHitboxes, scriptOverlapHitboxes},
        SupersonicScriptAnimation{&registry, scriptPlayClip, scriptIsPlayingClip},
        SupersonicScriptUI{&registry, scriptUiWasClicked, scriptUiIsHovered,
                           scriptUiSetText, scriptUiSetVisible, scriptUiSetFill,
                           scriptUiGetText, scriptUiWasSubmitted, scriptUiSetTextKey, scriptUiSetTextArg},
        SupersonicScriptData{&registry, scriptParam, scriptGetState, scriptSetState},
        SupersonicScriptWorld{&registry,
                              scriptContactCount, scriptContactAt,
                              scriptSpawnPrefab, scriptDestroyEntity,
                              scriptGetVelocity, scriptSetVelocity,
                              scriptAddForce, scriptLoadScene,
                              scriptEntityValid, scriptGetPosition,
                              scriptGetWorldPosition, scriptSetPosition,
                              scriptContactAtEx,
                              scriptSpawnPrefabEx, scriptSetActive, scriptIsActive},
        SupersonicScriptLog{nullptr, scriptLogMessage},
        SupersonicScriptLookup{&registry, scriptFindByName, scriptFindAllByName, scriptGetName,
                               scriptIsInGroup, scriptFindInGroup, scriptAddToGroup,
                               scriptRemoveFromGroup},
        SupersonicScriptEvents{&registry, scriptEventNameId, scriptEventEmit, scriptEventCount,
                               scriptEventAt},
        SupersonicScriptTime{&registry, scriptSetTimeScale, scriptRequestHitStop, scriptRequestWorldHold},
        SupersonicScriptRandom{random, scriptRngUnit, scriptRngRange, scriptRngIntRange, scriptRngChance},
        SupersonicScriptCharacter{character, scriptCharacterMove, scriptCharacterMoveKinematic, scriptCharacterAddImpulse,
                                  scriptCharacterAddImpulseAtPoint, scriptCharacterTrySetHeight},
        SupersonicScriptAudio{&registry, scriptAudioPlay, scriptAudioPlayAt, scriptAudioStop, scriptAudioSetVolume, scriptAudioSetPitch,
                              scriptAudioPause, scriptAudioSeek, scriptAudioIsPlaying, scriptAudioWasFinished, scriptAudioSetGroupVolume},
        SupersonicScriptWidgets{&registry, scriptWidgetsIsChecked, scriptWidgetsSetChecked, scriptWidgetsGetValue, scriptWidgetsSetValue,
                                scriptWidgetsWasChanged, scriptWidgetsSetEnabled, scriptWidgetsSetFocus, scriptWidgetsSetNavigation,
                                scriptWidgetsUiScale, scriptWidgetsSetUiScale, scriptWidgetsSetImage, scriptWidgetsSetNavigationOptions},
        SupersonicScriptAnimationEx{&registry, scriptAnimExTweenStart, scriptAnimExTweenStop, scriptAnimExTweenIsActive, scriptAnimExTweenIsFinished,
                                    scriptAnimExSpritePlay, scriptAnimExSpriteStop, scriptAnimExSpriteRestart, scriptAnimExSpriteSetFrame, scriptAnimExSpriteIsFinished,
                                    scriptAnimExSpriteEventCount, scriptAnimExSpriteEventAt},
        ScriptEmitterBlock::Make(registry),
        ScriptCameraBlock::Make(registry),   // 14.14
        ScriptEffectsBlock::Make(registry),   // 14.15
        ScriptGlobalsBlock::Make(registry),   // 14.16
        ScriptAnimationGraphBlock::Make(registry),   // 14.18
        ScriptProjectilesBlock::Make(registry),   // 14.19
        ScriptAimBlock::Make(registry),   // 14.19
        ScriptRagdollBlock::Make(registry),   // 14.19
        ScriptDecalsBlock::Make(registry),   // 14.19
        ScriptDebugBlock::Make(registry),   // 14.19
    };
}

namespace {

// How a token carries the scene. Bits 0-52 are the id, bits 53-62 this field, bit 63 zero. The
// field is 1 + generation % 1023: never 0, so a token is never made of an id alone, and a
// registry that has not loaded a scene (generation 0) is a different field from the first load
// (generation 1). After 1023 loads it wraps, so a token a thousand scenes old can name the
// entity of the same id again: accepted, as EnTT's 4096 versions are.
constexpr int kGenerationShift = 53;
constexpr uint64_t kGenerationFieldMax = 1023;

uint64_t generationFieldOf(const entt::registry& registry) {
    const auto* generation = registry.ctx().find<const SceneGeneration>();
    const uint64_t value = generation ? generation->value : 0;
    return 1 + value % kGenerationFieldMax;
}

} // namespace

SupersonicEntity ScriptEngine::TokenOf(entt::registry& registry, entt::entity entity) {
    // Validity FIRST. Assign on a handle that is not valid would emplace an IdComponent for an
    // entity that does not exist: an assert in a debug build and undefined behaviour in a
    // release one. A real caller hands this a dead handle - a contact Exit names a partner that
    // was destroyed at the end of the tick before - so the answer is 0, and the allocator is
    // not touched.
    if (entity == entt::null || !registry.valid(entity)) return SUPERSONIC_ENTITY_NONE;

    const EntityIds::Id id = EntityIds::Assign(registry, entity);
    if (id == EntityIds::kNone) return SUPERSONIC_ENTITY_NONE;   // the ids ran out: it cannot be named
    return (generationFieldOf(registry) << kGenerationShift) | id;
}

entt::entity ScriptEngine::EntityOf(const entt::registry& registry, SupersonicEntity token) {
    if (token == SUPERSONIC_ENTITY_NONE) return entt::null;

    const uint64_t field = token >> kGenerationShift;
    // 0 is no scene, and anything over 1023 has bit 63 set: neither is a token this engine made.
    if (field == 0 || field > kGenerationFieldMax) return entt::null;
    // A token of a scene that has since been replaced names nothing, even where an entity with
    // the same id exists in the new one: the id is only unique within one load.
    if (field != generationFieldOf(registry)) return entt::null;

    const EntityIds::Id id = token & EntityIds::kMax;
    if (id == EntityIds::kNone) return entt::null;

    const entt::entity entity = EntityIds::Find(registry, id);
    return (entity != entt::null && registry.valid(entity)) ? entity : entt::null;
}

SupersonicEntity ScriptEngine::TokenFromId(const entt::registry& registry, EntityIds::Id id) {
    if (id == EntityIds::kNone || id > EntityIds::kMax) return SUPERSONIC_ENTITY_NONE;
    return (generationFieldOf(registry) << kGenerationShift) | id;
}

EntityIds::Id ScriptEngine::IdFromToken(const entt::registry& registry, SupersonicEntity token) {
    if (token == SUPERSONIC_ENTITY_NONE) return EntityIds::kNone;
    const uint64_t field = token >> kGenerationShift;
    // The same three refusals as EntityOf: no scene, a bit that is not ours, another scene.
    if (field == 0 || field > kGenerationFieldMax || field != generationFieldOf(registry)) return EntityIds::kNone;
    return token & EntityIds::kMax;
}

void ScriptEngine::Update(entt::registry& registry, float deltaTime) {
    auto& scripts = ScriptRegistry::Get();

    // Every scripted entity, with or without a place in the world. Requiring a
    // transform meant a script on a HUD element never ran - and a HUD element
    // has no transform by design, because it lives in screen space - so
    // "when this button is clicked, do something" could not be written at all.
    auto view = registry.view<ScriptComponent>();
    // Read once for the pass. Absent - a registry nothing has stepped - reads
    // as zero, which is what a simulation that has not started should say.
    //
    // The WORLD's time, which does not count the ticks the world was held for (the clock's heldTicks):
    // scripts do not run while held, so a script's elapsed time would otherwise jump by the whole hold
    // when it ended, and an oscillator would be somewhere else. The same float as SecondsF() whenever
    // nothing was ever held, so no script's elapsed moves for a game that does not hold.
    float simulatedSeconds = 0.0f;
    if (const auto* clock = registry.ctx().find<SimulationClock>()) {
        simulatedSeconds = clock->WorldSecondsF();
    }

    // The lines the scripts of the tick before drew (14.19), which this tick's scripts replace. Absent in a world nobody shows (headless).
    DebugTickLayer* const debugLayer = registry.ctx().find<DebugTickLayer>();
    if (debugLayer != nullptr) debugLayer->shapes.Clear();

    // Scripts that ran, for SimCounts when somebody asked (a flow: it runs once per tick).
    SimCounts* const sim = registry.ctx().find<SimCounts>();

    // What each script left in its transform, held until the LAST script has run. Written back
    // one by one, a script's result was in the registry before the next script started, so what
    // a script read of another entity (a raycast against its collider, getPosition) depended on
    // whether that entity's script ran first - and the order is pool order, which depends on
    // how components were added, so a world restored from a file could resolve a tick
    // differently from the live one it was saved from. Held and written together, every script
    // in the pass sees the world as it stood when the pass began - except what the character
    // block moves (14.8: move and moveKinematic act at once, on purpose: the rider reads the lift).
    struct Result {
        entt::entity entity;
        glm::vec3 position;
        glm::vec3 rotation;
        glm::vec3 scale;
    };
    std::vector<Result> results;
    results.reserve(view.size());

    // A script on a switched-off entity does not run (core/Activation.hpp), exactly as one that is not enabled: the
    // script clock keeps running with the simulation and is not restarted when the entity comes back.
    const bool anyInactive = Activation::Any(registry);

    // Which script runs first decides which draws first from a shared random stream and which reserves the next spawn's id, so under
    // PhysicsSettings::canonicalScriptOrder (card HS18) they run by stable id; off, in the view's own order. No script adds or destroys a
    // ScriptComponent during the pass: spawns and destroys wait for the command step.
    for (auto entity : CanonicalOrder::Walk(registry, view, CanonicalOrder::Scripts(registry))) {
        auto* transform = registry.try_get<TransformComponent>(entity);
        auto& script = view.get<ScriptComponent>(entity);

        if (!script.isEnabled) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;

        // Per-entity clock, so oscillators can be rewound and phase-offset from
        // one another. A single file-static made that impossible.
        //
        // Advanced by SIMULATED time, not by the frame delta. It used to
        // accumulate the real time the last frame took to draw and then drive
        // std::sin off the result, which made every scripted motion in the
        // engine a function of the display's frame rate - the same scene run
        // twice did not do the same thing, and three runs of one binary over
        // one scene produced three different images.
        //
        // The offset is kept per entity so a script enabled mid-run starts from
        // zero rather than from whatever the world's clock had reached, which
        // is what "rewound and phase-offset" above was always about.
        if (!script.clockStarted) {
            script.clockStarted = true;
            script.clockOrigin = simulatedSeconds;
        }
        script.elapsed = simulatedSeconds - script.clockOrigin;

        // LightFlicker needs a component the flat script ABI does not carry, so
        // it stays native. The ABI covers transform scripts by design.
        if (script.scriptName == "LightFlickerScript") {
            if (auto* light = registry.try_get<LightComponent>(entity)) {
                if (!script.baselineCaptured) {
                    script.baseIntensity = light->intensity;
                    script.baselineCaptured = true;
                }
                const float flicker = 0.85f + 0.15f * DetMath::sin(script.elapsed * 11.0f)
                                                   * DetMath::sin(script.elapsed * 3.7f);
                light->intensity = script.baseIntensity * flicker;
                if (sim) ++sim->scriptsRun;
            }
            continue;
        }

        const auto* entry = scripts.Find(script.scriptName);
        if (!entry || !entry->update) {
            if (!script.warnedMissing) {
                SUPERSONIC_LOG_WARN("ScriptEngine") << "No script named '" << script.scriptName
                          << "' is registered; entity will not be driven." << std::endl;
                script.warnedMissing = true;
            }
            continue;
        }
        script.warnedMissing = false;

        // Flat POD in, flat POD out. Nothing with a C++ layout crosses into a
        // module that can be unloaded underneath us.
        SupersonicScriptContext ctx{};
        ctx.deltaTime = deltaTime;
        ctx.elapsed = script.elapsed;
        // The entity as a token: its stable id and the scene's generation. An entity with no
        // id is given one here, which puts a registry that was not in use in use.
        ctx.entityId = TokenOf(registry, entity);

        // Rebuilt per entity because they carry the registry pointer; the function pointers
        // themselves are constant. (They could be built once for the pass - they hold nothing
        // that changes - and that is a measurement for the speed suite, not a requirement.)
        // The random block's binding: this world and this entity, on the stack for the call.
        RandomBinding randomBinding{&registry, entity};
        // The character block acts on this world, through THIS context for this entity (the own-entity rule of the 14.8 entry).
        CharacterBinding characterBinding{&registry, &ctx, entity};
        const Blocks blocks = MakeBlocks(registry, &randomBinding, &characterBinding);
        ctx.input = &blocks.input;
        ctx.physics = &blocks.physics;
        ctx.animation = &blocks.animation;
        ctx.ui = &blocks.ui;
        ctx.data = &blocks.data;
        ctx.world = &blocks.world;
        ctx.log = &blocks.log;
        ctx.lookup = &blocks.lookup;
        ctx.events = &blocks.events;
        ctx.timeControl = &blocks.timeControl;
        ctx.rng = &blocks.rng;
        ctx.character = &blocks.character;
        ctx.audio = &blocks.audio;
        ctx.widgets = &blocks.widgets;
        ctx.animationEx = &blocks.animationEx;
        ctx.emitter = &blocks.emitter;
        ctx.camera = &blocks.camera;
        ctx.effects = &blocks.effects;
        ctx.globals = &blocks.globals;
        ctx.animGraph = &blocks.animGraph;
        ctx.projectiles = &blocks.projectiles;
        ctx.aim = &blocks.aim;
        ctx.ragdoll = &blocks.ragdoll;
        ctx.decals = &blocks.decals;
        ctx.debug = &blocks.debug;
        // What the last script set stays with it: each starts over the geometry (14.19, the debug block).
        if (debugLayer != nullptr) debugLayer->depthTested = false;
        // A transform-less entity is handed an identity one, so a script that
        // only touches the UI does not have to care.
        if (transform) {
            ctx.position[0] = transform->position.x;
            ctx.position[1] = transform->position.y;
            ctx.position[2] = transform->position.z;
            ctx.rotation[0] = transform->rotation.x;
            ctx.rotation[1] = transform->rotation.y;
            ctx.rotation[2] = transform->rotation.z;
            ctx.scale[0] = transform->scale.x;
            ctx.scale[1] = transform->scale.y;
            ctx.scale[2] = transform->scale.z;
        } else {
            ctx.scale[0] = 1.0f;
            ctx.scale[1] = 1.0f;
            ctx.scale[2] = 1.0f;
        }

        entry->update(&ctx);
        if (sim) ++sim->scriptsRun;

        // Nowhere to write the result back to for an entity with no place in
        // the world, which is exactly right: a HUD button that moved itself
        // would be moving something that does not exist. Held, not written (see Result).
        if (transform) {
            results.push_back(Result{entity,
                                     glm::vec3(ctx.position[0], ctx.position[1], ctx.position[2]),
                                     glm::vec3(ctx.rotation[0], ctx.rotation[1], ctx.rotation[2]),
                                     glm::vec3(ctx.scale[0], ctx.scale[1], ctx.scale[2])});
        }
    }

    // After the last script. The component is fetched again by entity rather than through the
    // pointer taken before the script ran: nothing a script can do adds or removes a component,
    // but a pointer held across a call into code the engine does not own is not worth being
    // right about by luck.
    for (const Result& result : results) {
        if (auto* transform = registry.try_get<TransformComponent>(result.entity)) {
            transform->position = result.position;
            transform->rotation = result.rotation;
            transform->scale = result.scale;
        }
    }
}


void ScriptEngine::ApplyPendingCommands(entt::registry& registry, size_t* outSpawned,
                                        size_t* outDestroyed) {
    if (outSpawned) *outSpawned = 0;
    if (outDestroyed) *outDestroyed = 0;

    auto* queue = registry.ctx().find<PendingCommands>();
    if (!queue || queue->Empty()) return;

    // Moved out before anything is applied. Instantiating a prefab or
    // destroying an entity runs engine code that can queue more commands, and
    // appending to a vector while iterating it is how that becomes a dangling
    // reference rather than an extra crate.
    PendingCommands work = std::move(*queue);
    queue->Clear();

    size_t spawned = 0;
    for (const auto& spawn : work.spawns) {
        if (spawn.hasParameters) {
            // An effect (14.15, playEffect): the same instantiate and the same placement, and then the caller's parameters on what was made.
            std::string message;
            const entt::entity effect = Effects::Play(registry, spawn.prefabPath, spawn.position, &spawn.parameters, spawn.reservedId, &message);
            if (effect == entt::null) {
                SUPERSONIC_LOG_WARN("ScriptEngine")
                    << "playEffect failed for " << spawn.prefabPath << ": " << message;
                continue;
            }
            ++spawned;
            continue;
        }
        SerializationResult result{};
        const entt::entity entity = PrefabSerializer::InstantiatePrefab(
            registry, spawn.prefabPath, &result, spawn.reservedId);
        if (entity == entt::null) {
            SUPERSONIC_LOG_WARN("ScriptEngine")
                << "spawnPrefab failed for " << spawn.prefabPath << ": " << result.message;
            continue;
        }
        if (spawn.projectile) {
            // A projectile has a place and a ProjectileComponent, whatever the prefab gave its root.
            registry.get_or_emplace<TransformComponent>(entity).position = spawn.position;
            auto& projectile = registry.get_or_emplace<ProjectileComponent>(entity);
            projectile.velocity = spawn.velocity;
            projectile.owner = EntityRef{spawn.owner};
        } else if (auto* transform = registry.try_get<TransformComponent>(entity)) {
            transform->position = spawn.position;
        }
        ++spawned;
    }

    // The effects the scripts of this tick asked to stop (14.15): after the spawns, so an effect played in this tick is found by the id its token
    // carried, and before everything that moves or removes an entity. In id order and once each, so two scripts that stop one effect, or the same
    // pair in another order, leave the same end tick whichever ran first. An id that names nothing by now (the effect has ended) is skipped.
    if (!work.stopEffects.empty()) {
        std::sort(work.stopEffects.begin(), work.stopEffects.end(),
                  [](const PendingCommands::StopEffectOp& a, const PendingCommands::StopEffectOp& b) { return a.id < b.id; });
        work.stopEffects.erase(std::unique(work.stopEffects.begin(), work.stopEffects.end(),
                                           [](const PendingCommands::StopEffectOp& a, const PendingCommands::StopEffectOp& b) { return a.id == b.id; }),
                               work.stopEffects.end());
        for (const PendingCommands::StopEffectOp& op : work.stopEffects) {
            const entt::entity root = EntityIds::Find(registry, op.id);
            if (root == entt::null || !registry.valid(root)) continue;
            Effects::Stop(registry, root);
        }
    }

    // Whose unit an effect is, for the fog of war (14.19): after the spawns and the stops and before the destroys, so that an effect played in this tick is found and the fog can still be asked about an
    // owner this boundary takes away. In the order asked, so the last asked wins; an effect that is gone, or an owner that is named and gone, changes nothing. Presentation: no hash, no event.
    for (const PendingCommands::EffectOwnerOp& op : work.effectOwners) {
        const entt::entity effect = EntityIds::Find(registry, op.effect);
        if (effect == entt::null || !registry.valid(effect)) continue;
        entt::entity owner = entt::null;
        if (op.owner != EntityIds::kNone) {
            owner = EntityIds::Find(registry, op.owner);
            if (owner == entt::null || !registry.valid(owner)) continue;
        }
        Effects::SetOwner(registry, effect, owner);
    }

    // setPosition, queued by the scripts of this tick. After every script's own write-back
    // (that was Update, which has returned), so a script's setPosition on itself overrides what
    // it wrote to ctx->position in the same tick; after the spawns, so a spawn's position is
    // settled before anything moves it; and before the destroys, so an entity that is about to
    // go is still there to be skipped for the right reason.
    //
    // CANONICAL ORDER: by the target's id, then by the bit patterns of the position's x, y and
    // z. Two scripts that disagree about one entity then resolve identically in every run and in
    // every pool order, because the greatest pattern is applied last and wins. The ids do not
    // depend on how components were added, and the bits are not a numeric order on purpose:
    // that is a rule that can be stated, and any order would do as long as it is one.
    if (!work.positionOps.empty()) {
        const auto bits = [](float value) {
            uint32_t pattern = 0;
            std::memcpy(&pattern, &value, sizeof(pattern));
            return pattern;
        };
        std::sort(work.positionOps.begin(), work.positionOps.end(),
                  [&bits](const PendingCommands::PositionOp& a, const PendingCommands::PositionOp& b) {
                      if (a.id != b.id) return a.id < b.id;
                      if (bits(a.position.x) != bits(b.position.x)) return bits(a.position.x) < bits(b.position.x);
                      if (bits(a.position.y) != bits(b.position.y)) return bits(a.position.y) < bits(b.position.y);
                      return bits(a.position.z) < bits(b.position.z);
                  });
        for (const PendingCommands::PositionOp& op : work.positionOps) {
            // Gone by now, or the handle recycled for another entity: skipped, not applied to
            // whatever holds the slot.
            if (!registry.valid(op.entity)) continue;
            if (EntityIds::Of(registry, op.entity) != op.id) continue;
            if (auto* transform = registry.try_get<TransformComponent>(op.entity)) {
                transform->position = op.position;
            }
        }
    }

    // The group changes the scripts of this tick asked for: after the spawns (which cannot invalidate
    // a handle) and before the destroys (so an entity that is about to go is still there to be
    // skipped for the right reason, and a destroy is not skipped for a group).
    //
    // CANONICAL ORDER, so the outcome does not depend on the order the scripts ran in (pool order,
    // which depends on how components were added): every ADD first, by the target's id and then the
    // name, and then every REMOVE the same way. Adds and removes of different names commute, and an
    // add and a remove of the SAME name on one entity end with the entity out of the group - the
    // remove is applied last - whichever script asked first. The whole handle breaks a tie between
    // two entities that have no id (a registry that is not in use, or one made by hand), and the
    // name breaks the last.
    if (!work.groupOps.empty()) {
        std::sort(work.groupOps.begin(), work.groupOps.end(),
                  [](const PendingCommands::GroupOp& a, const PendingCommands::GroupOp& b) {
                      if (a.add != b.add) return a.add;   // adds before removes
                      if (a.id != b.id) return a.id < b.id;
                      // The whole handle, so the order is total even between two ops queued with
                      // handles that share an index (one of them stale by the time it is applied).
                      const auto handleA = entt::to_integral(a.entity);
                      const auto handleB = entt::to_integral(b.entity);
                      if (handleA != handleB) return handleA < handleB;
                      return a.name < b.name;
                  });
        for (const PendingCommands::GroupOp& op : work.groupOps) {
            // Gone by now, or the handle recycled for another entity: skipped.
            if (!registry.valid(op.entity)) continue;
            if (EntityIds::Of(registry, op.entity) != op.id) continue;
            if (op.add) EntityLookup::AddToGroup(registry, op.entity, op.name);
            else EntityLookup::RemoveFromGroup(registry, op.entity, op.name);
        }
    }

    // The activation changes the scripts of this tick asked for (14.6): after the spawns, so a token a script was handed for a spawn
    // names an entity by now, and after setPosition, so a script that places an entity and switches it on is placed first (and
    // SetActive(true) then forgets that the entity was drawn where it was, so it appears where it was put); before the destroys, so
    // an entity that is about to go is still there to be skipped for the right reason.
    //
    // CANONICAL ORDER, so the outcome does not depend on the order the scripts ran in (pool order, which depends on how components
    // were added): every switch-ON first and then every switch-OFF, each by the target's id. Two scripts that disagree about one
    // entity leave it inactive whichever asked first, and a pass that asks for both ends on different entities applies each.
    // Targets are resolved by id, here, and not by the handle the script's token named: an entity that is gone is skipped, and one
    // that a spawn above has just created is found.
    if (!work.activations.empty()) {
        std::sort(work.activations.begin(), work.activations.end(),
                  [](const PendingCommands::ActivationOp& a, const PendingCommands::ActivationOp& b) {
                      if (a.active != b.active) return a.active;   // switch-ons before switch-offs
                      return a.id < b.id;
                  });
        for (const PendingCommands::ActivationOp& op : work.activations) {
            const entt::entity target = EntityIds::Find(registry, op.id);
            if (target == entt::null || !registry.valid(target)) continue;
            Activation::SetActive(registry, target, op.active);
        }
    }

    // The decals the scripts of this tick asked for (14.19), in the order asked: before the walk below, so that one placed on a surface that is going at this boundary is under it and goes with it. A surface that
    // is gone by now skips the op; Decals::Place refuses, as it does for C++, what it cannot lie on.
    for (PendingCommands::DecalOp& op : work.decals) {
        if (!op.world) {
            const entt::entity surface = EntityIds::Find(registry, op.on);
            if (surface == entt::null || !registry.valid(surface)) continue;
            op.spawn.on = surface;
        }
        Decals::Place(registry, op.spawn);
    }

    // A destroy takes the SUBTREE (14.6): the entity and everything under it, children first, each entity once however the roots
    // are listed - a child and its parent, the same entity twice, a descendant queued before its root. It used to promote the
    // children to roots where they stood (the editor still does, as "Delete (keep children)"). One walk of the hierarchy for every
    // destroy of the tick, as the per-destroy walk it replaced was, and none at all when nothing in the registry has a parent.
    std::vector<entt::entity> doomed;
    TransformSystem::CollectSubtrees(registry, work.destroys, doomed);

    // The ragdoll activations and deactivations the scripts of this tick asked for (14.19), in the order asked: after the spawns (a token a spawn returned names an entity by now), and after the walk
    // above so that nothing is made limp that is going at the end of this boundary (a ragdoll's bodies are entities of their own, not under the character, and would be left behind until the next tick's
    // cleanup). A target that is gone is skipped; RagdollSystem refuses, with its own line, what it refuses from C++.
    if (!work.ragdolls.empty()) {
        std::vector<entt::entity> going = doomed;
        std::sort(going.begin(), going.end());
        for (const PendingCommands::RagdollOp& op : work.ragdolls) {
            const entt::entity target = EntityIds::Find(registry, op.id);
            if (target == entt::null || !registry.valid(target) || std::binary_search(going.begin(), going.end(), target)) continue;
            if (op.activate) RagdollSystem::Activate(registry, target, op.how);
            else RagdollSystem::Deactivate(registry, target);
        }
    }

    // Only INSIDE a tick: this is the engine emitting from tick code, which is legal, and a call from
    // anywhere else (a suite, a game driving its own loop) is not an author's refused emit and must not
    // be counted as one.
    //
    // ENTITY_DESTROYED, for every entity this walk is about to destroy that HAS an id, emitted BEFORE any
    // of them goes so that each id can still be read: the event names an entity that, by the time anyone
    // reads it (next tick), no longer exists. Only a script's queued destroy gets here: a native
    // registry.destroy() and clear() do not, and clear() would flood the queue with every entity of the
    // scene it replaced.
    //
    // In ID order, once per entity, and not in the order the destroys were queued. That order is script
    // order, which is pool order, which depends on how components were added; and the queue's bound keeps
    // the FIRST 4096 events emitted, so with more destroys than that in one tick the events that survived
    // would depend on it, and so would the state hash - from an emit the author never wrote.
    if (EventQueue::InTick(registry) && !doomed.empty()) {
        std::vector<EntityIds::Id> named;
        named.reserve(doomed.size());
        for (const entt::entity entity : doomed) {
            if (!registry.valid(entity)) continue;
            if (const EntityIds::Id id = EntityIds::Of(registry, entity); id != EntityIds::kNone) named.push_back(id);
        }
        std::sort(named.begin(), named.end());
        // A script can queue the same entity twice and two scripts can destroy the same one: one event.
        named.erase(std::unique(named.begin(), named.end()), named.end());
        for (const EntityIds::Id id : named) {
            EventQueue::Event event;
            event.kind = EventQueue::kEntityDestroyed;
            event.source = id;
            EventQueue::Emit(registry, event);
        }
    }

    const size_t destroyed = TransformSystem::DestroySubtrees(registry, work.destroys);

    if (outSpawned) *outSpawned = spawned;
    if (outDestroyed) *outDestroyed = destroyed;
}

} // namespace Supersonic
