#include "editor/PlacementCommands.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <vector>

#include "core/CompoundCollider.hpp"
#include "core/Activation.hpp"
#include "core/EntityIds.hpp"
#include "core/ImageFile.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/SceneSerializer.hpp"
#include "core/TransformSystem.hpp"
#include "renderer/Frustum.hpp"

namespace Supersonic {
namespace Placement {

namespace {

bool isFinite3(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// The name an entity made from a file is given: the file's stem, "Asset" when it has none.
std::string stemOf(const std::string& path) {
    const std::string stem = std::filesystem::path(path).stem().string();
    return stem.empty() ? std::string("Asset") : stem;
}

// A ray long enough for any scene the editor opens, and short enough to be a number.
constexpr float kQueryRange = 100000.0f;

} // namespace

bool AssetKindForPayload(const char* payloadType, AssetKind& outKind) {
    if (payloadType == nullptr) return false;
    if (std::strcmp(payloadType, "SUPERSONIC_PREFAB") == 0) { outKind = AssetKind::Prefab; return true; }
    if (std::strcmp(payloadType, "SUPERSONIC_MESH") == 0) { outKind = AssetKind::Mesh; return true; }
    if (std::strcmp(payloadType, "SUPERSONIC_TEXTURE") == 0) { outKind = AssetKind::Texture; return true; }
    return false;
}

PlaceResult PlaceAsset(entt::registry& registry, AssetKind kind, const std::string& path, const glm::vec3& point) {
    PlaceResult result;
    if (path.empty()) {
        result.message = "Nothing to place: the dropped asset has no path.";
        return result;
    }
    if (!isFinite3(point)) {
        result.message = "Could not place " + path + ": the drop point is not a number.";
        return result;
    }

    if (kind == AssetKind::Prefab) {
        SerializationResult loaded;
        const entt::entity root = PrefabSerializer::InstantiatePrefab(registry, path, &loaded);
        result.message = loaded.message;
        if (root == entt::null) {
            if (result.message.empty()) result.message = "Could not place " + path + ".";
            return result;
        }
        // The root goes to the point; whatever hangs from it keeps its offsets, because they are local to it.
        registry.get_or_emplace<TransformComponent>(root).position = point;
        result.entity = root;
        result.ok = true;
        return result;
    }

    const entt::entity entity = registry.create();
    EntityIds::AssignIfInUse(registry, entity);
    registry.emplace<TagComponent>(entity, stemOf(path));
    registry.emplace<TransformComponent>(entity).position = point;

    MeshComponent mesh;
    MaterialComponent material;
    RenderableComponent renderable;
    if (kind == AssetKind::Mesh) {
        // The primitive is cleared, or the cube keeps being drawn (MeshRegistry keys on the file only when there is no primitive), and the
        // file's own material is taken once, on the next resolve: the inspector's model drop does the same, and for the same reason.
        mesh.primitiveType.clear();
        mesh.filePath = path;
        mesh.importMaterialOnResolve = true;
    } else {
        // A sprite, the way the fixtures write one (tests/fixtures/sprites_displayencoded.scene): a unit Quad with an unlit, transparent,
        // alpha-blended material whose edges are clamped. It takes the picture's shape: the longer side stays one unit and the other shrinks (the header alone is read;
        // a file that cannot be read gives the square).
        mesh.primitiveType = "Quad";
        material.albedoTexturePath = path;
        material.unlit = true;
        material.transparent = true;
        material.blend = MaterialComponent::BlendMode::Alpha;
        material.clampToEdge = true;
        renderable.castsShadow = false;
        int width = 0, height = 0;
        if (ImageFile::Size(path, &width, &height)) {
            const float longer = static_cast<float>(std::max(width, height));
            registry.get<TransformComponent>(entity).scale = glm::vec3(static_cast<float>(width) / longer, static_cast<float>(height) / longer, 1.0f);
        }
    }
    registry.emplace<MeshComponent>(entity, std::move(mesh));
    registry.emplace<MaterialComponent>(entity, std::move(material));
    registry.emplace<RenderableComponent>(entity, std::move(renderable));

    result.entity = entity;
    result.ok = true;
    return result;
}

bool LocalBounds(const entt::registry& registry, entt::entity entity, glm::vec3& outMin, glm::vec3& outMax) {
    if (entity == entt::null || !registry.valid(entity)) return false;

    glm::vec3 localMin(0.0f);
    glm::vec3 localMax(0.0f);
    if (const auto* renderable = registry.try_get<RenderableComponent>(entity)) {
        localMin = renderable->localBoundsMin;
        localMax = renderable->localBoundsMax;
    } else if (const auto* box = registry.try_get<BoxColliderComponent>(entity)) {
        localMin = box->center - box->size * 0.5f;
        localMax = box->center + box->size * 0.5f;
    } else if (const auto* capsule = registry.try_get<CapsuleColliderComponent>(entity)) {
        // The box round the capsule, as Raycast::PickEntity tests a drawn one.
        const glm::vec3 half(capsule->radius, std::max(capsule->height * 0.5f, capsule->radius), capsule->radius);
        localMin = capsule->center - half;
        localMax = capsule->center + half;
    } else if (const auto* sphere = registry.try_get<SphereColliderComponent>(entity)) {
        localMin = sphere->center - glm::vec3(sphere->radius);
        localMax = sphere->center + glm::vec3(sphere->radius);
    } else if (CompoundCollider::Active(registry, entity)) {
        if (!CompoundCollider::LocalBounds(registry.get<CompoundColliderComponent>(entity), localMin, localMax)) return false;
    } else {
        return false;
    }
    outMin = localMin;
    outMax = localMax;
    return true;
}

bool WorldBounds(const entt::registry& registry, entt::entity entity, glm::vec3& outMin, glm::vec3& outMax) {
    if (entity == entt::null || !registry.valid(entity) || !registry.all_of<TransformComponent>(entity)) return false;

    glm::vec3 localMin(0.0f);
    glm::vec3 localMax(0.0f);
    if (!LocalBounds(registry, entity, localMin, localMax)) return false;

    glm::vec3 worldMin(0.0f);
    glm::vec3 worldMax(0.0f);
    Frustum::TransformAABB(TransformSystem::GetWorldMatrix(registry, entity), localMin, localMax, worldMin, worldMax);
    if (!isFinite3(worldMin) || !isFinite3(worldMax)) return false;
    outMin = worldMin;
    outMax = worldMax;
    return true;
}

bool SceneBounds(const entt::registry& registry, glm::vec3& outMin, glm::vec3& outMax) {
    // Two passes over the same rule: what is DRAWN (a visible renderable, active in the hierarchy) is the picture a view is fitted to; a scene
    // that draws nothing (a level of trigger volumes and colliders) has no picture, and its solids are what there is to frame.
    for (const bool drawnOnly : {true, false}) {
        bool any = false;
        glm::vec3 lo(std::numeric_limits<float>::max());
        glm::vec3 hi(std::numeric_limits<float>::lowest());
        for (const entt::entity entity : registry.view<TransformComponent>()) {
            if (drawnOnly) {
                const auto* renderable = registry.try_get<RenderableComponent>(entity);
                if (renderable == nullptr || !renderable->isVisible) continue;
            }
            if (!Activation::IsActive(registry, entity)) continue;
            glm::vec3 entityLo(0.0f);
            glm::vec3 entityHi(0.0f);
            if (!WorldBounds(registry, entity, entityLo, entityHi)) continue;
            lo = glm::min(lo, entityLo);
            hi = glm::max(hi, entityHi);
            any = true;
        }
        if (any) {
            outMin = lo;
            outMax = hi;
            return true;
        }
    }
    return false;
}

bool SelectionCentre(const entt::registry& registry, entt::entity entity, glm::vec3& outCentre) {
    if (entity == entt::null || !registry.valid(entity) || !registry.all_of<TransformComponent>(entity)) return false;
    glm::vec3 lo(0.0f);
    glm::vec3 hi(0.0f);
    if (WorldBounds(registry, entity, lo, hi)) {
        outCentre = (lo + hi) * 0.5f;
        return true;
    }
    const glm::vec3 origin(TransformSystem::GetWorldMatrix(registry, entity)[3]);
    if (!isFinite3(origin)) return false;
    outCentre = origin;
    return true;
}

DropPoint DropPointUnderRay(entt::registry& registry, const CameraComponent& camera, const Ray& ray, bool snap, const glm::vec3& snapStep,
                            entt::entity ignore) {
    DropSurface collider;
    DropSurface bounds;

    const float length = glm::length(ray.direction);
    if (!IsPlaneView2D(camera) && std::isfinite(length) && length > 1e-6f && isFinite3(ray.origin)) {
        const glm::vec3 direction = ray.direction / length;

        // Not from inside: an eye inside a room's volume (or any solid a collider surrounds) would otherwise "hit" it at distance 0, the eye itself,
        // and every drop would land on the camera.
        QueryFilter filter;
        filter.ignore = ignore;
        filter.includeTriggers = false;
        filter.hitFromInside = false;
        const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, ray.origin, direction, kQueryRange, filter);
        if (hit.hit) {
            collider.hit = true;
            collider.point = hit.point;
            collider.normal = hit.normal;
        }

        // A drawn entity with no collider: the viewport's own pick, and where the ray enters the box round it.
        const entt::entity picked = Raycast::PickEntity(registry, Ray{ray.origin, direction});
        glm::vec3 lo(0.0f);
        glm::vec3 hi(0.0f);
        if (picked != entt::null && picked != ignore && WorldBounds(registry, picked, lo, hi)) {
            float tNear = 0.0f;
            float tFar = 0.0f;
            if (Raycast::IntersectRayAABB(ray.origin, direction, lo, hi, tNear, tFar) && tNear >= 0.0f) {
                bounds.hit = true;
                bounds.point = ray.origin + direction * tNear;
                bounds.normal = AabbEntryNormal(ray.origin, direction, lo, hi);
            }
        }
    }

    DropPoint point = ChooseDropPoint(camera, ray, collider, bounds);
    if (snap) point.point = SnapDrop(point.point, point.normal, snapStep);
    return point;
}

bool DropToGround(entt::registry& registry, entt::entity entity) {
    if (entity == entt::null || !registry.valid(entity) || !registry.all_of<TransformComponent>(entity)) return false;
    // The queries below read the resolved world matrices; this is one command, not a per-frame cost.
    TransformSystem::UpdateWorldTransforms(registry);

    // What falls is the entity and everything that hangs from it (a prefab is a root with children, and a group has no box of its own): the
    // box round all of it, less any child that is switched off (it is not in the picture, and a hidden one far below would pull the rest through
    // the floor). The root's own state is not asked: an entity the author switched off can still be put on the ground.
    glm::vec3 lo(std::numeric_limits<float>::max());
    glm::vec3 hi(std::numeric_limits<float>::lowest());
    bool any = false;
    for (const entt::entity member : registry.view<TransformComponent>()) {
        if (!TransformSystem::IsDescendantOf(registry, member, entity)) continue;
        bool off = false;
        for (entt::entity up = member; up != entity && up != entt::null; ) {
            if (registry.all_of<InactiveComponent>(up)) { off = true; break; }
            const auto* hierarchy = registry.try_get<HierarchyComponent>(up);
            up = hierarchy != nullptr ? hierarchy->parent : entt::null;
        }
        if (off) continue;
        glm::vec3 memberLo(0.0f);
        glm::vec3 memberHi(0.0f);
        if (!WorldBounds(registry, member, memberLo, memberHi)) continue;
        lo = glm::min(lo, memberLo);
        hi = glm::max(hi, memberHi);
        any = true;
    }
    if (!any) return false;
    const glm::vec3 bottom((lo.x + hi.x) * 0.5f, lo.y, (lo.z + hi.z) * 0.5f);

    // The first collider below the bottom centre that is NOT part of what falls (its own colliders are not the ground it lands on, or the
    // second press would sink it onto its own foot); the ground plane when there is none. Every hit is read, nearest first, and the subtree's
    // are skipped, so nothing is switched off and on again to hide it. A ray that starts inside a solid hits it at distance 0 and leaves the
    // entity where it is, as it must for one already sunk into a floor.
    float restY = 0.0f;
    QueryFilter filter;
    filter.includeTriggers = false;
    std::vector<PhysicsSystem::RayHit> hits;
    PhysicsSystem::RaycastAll(registry, bottom, glm::vec3(0.0f, -1.0f, 0.0f), kQueryRange, filter, hits);
    for (const PhysicsSystem::RayHit& hit : hits) {
        if (TransformSystem::IsDescendantOf(registry, hit.entity, entity)) continue;
        restY = hit.point.y;
        break;
    }

    // Down only: a thing already resting, or below the surface it would "drop" onto, is left where it is.
    const float delta = restY - bottom.y;
    if (!(delta < -1e-6f)) return false;

    TransformComponent& transform = registry.get<TransformComponent>(entity);
    glm::vec3 localDelta(0.0f, delta, 0.0f);
    if (const auto* hierarchy = registry.try_get<HierarchyComponent>(entity); hierarchy != nullptr && registry.valid(hierarchy->parent)) {
        // The move is a world-space one; the entity's position is local to its parent. Only the position changes, so the rotation and the
        // scale the entity has are not run through a decomposition and left a rounding error different.
        const glm::mat3 parentAxes(TransformSystem::GetWorldMatrix(registry, hierarchy->parent));
        const float determinant = glm::determinant(parentAxes);
        if (!std::isfinite(determinant) || std::fabs(determinant) < 1e-12f) return false;
        localDelta = glm::inverse(parentAxes) * localDelta;
    }
    transform.position += localDelta;
    TransformSystem::UpdateWorldTransforms(registry);
    return true;
}

} // namespace Placement
} // namespace Supersonic
