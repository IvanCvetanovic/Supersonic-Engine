#pragma once

// S23: the placement operations that need a registry (PlacementMath.hpp is the arithmetic that does not).
//
// Editor-only, like everything under src/editor: nothing here is in the tick, and a packaged game's BuildUI returns before any of it runs
// (the window-less SupersonicHeadless links none of it: `nm` finds no Placement:: symbol in it, and tools/verify-headless-link.sh holds that
// no src/editor/ header is in the closure of its driver and that it defines no Supersonic::EditorLayer symbol).

#include <string>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Components.hpp"
#include "core/Raycast.hpp"
#include "editor/PlacementMath.hpp"

namespace Supersonic {
namespace Placement {

// What the viewport accepts from the content browser (its drag payloads, ContentBrowserPanel.cpp).
enum class AssetKind { Prefab, Mesh, Texture };

// The kind for a drag payload type ("SUPERSONIC_PREFAB", "SUPERSONIC_MESH", "SUPERSONIC_TEXTURE"); false for any other type (audio,
// material and scene payloads are not placed in the viewport).
bool AssetKindForPayload(const char* payloadType, AssetKind& outKind);

struct PlaceResult {
    entt::entity entity{entt::null};
    bool ok{false};
    std::string message;
};

// Puts an asset into the scene with its origin at `point` (world space; the entity it makes has no parent).
//   Prefab:  PrefabSerializer::InstantiatePrefab, then the root's position is `point` (the rest of the tree keeps its offsets).
//   Mesh:    one entity tagged with the file's stem, a MeshComponent naming the file (the primitive cleared, as the inspector's drop
//            does) with importMaterialOnResolve, a default material and a RenderableComponent.
//   Texture: one entity tagged with the file's stem, a 1 x 1 Quad (the size the sprite fixtures use) scaled to the picture's shape
//            (the longer side stays 1), an unlit, transparent, alpha-blended, clamped material whose albedo texture is the file.
// A file that is not there for a prefab is a result with ok = false, a message and no entity; a mesh reads nothing at placement and a
// texture only its header (one that cannot be read is placed square; the renderer resolves the file on the next frame, as it does for
// any entity). Every entity made gets an id (EntityIds::AssignIfInUse).
// It does not select, commit history or mark the scene dirty: that is the caller's, once, so that a drop is ONE undo step.
PlaceResult PlaceAsset(entt::registry& registry, AssetKind kind, const std::string& path, const glm::vec3& point);

// The box an entity occupies in its OWN space: its render bounds, else its collider's (a box, a capsule's box, a sphere's, or the box round a compound's parts).
// False when it has neither. The gizmo's Center pivot reads this; WorldBounds is this under the world matrix.
bool LocalBounds(const entt::registry& registry, entt::entity entity, glm::vec3& outMin, glm::vec3& outMax);

// The world-space box an entity occupies: its render bounds, else its collider's, under the world matrix. False when it has neither.
bool WorldBounds(const entt::registry& registry, entt::entity entity, glm::vec3& outMin, glm::vec3& outMax);

// The box round everything DRAWN that is active in the hierarchy (a renderable that is visible and not switched off, by WorldBounds): what
// "frame all" fits the camera to. A thing switched off or hidden is not in the picture, and a view fitted to it would frame nothing visible.
// A scene that draws nothing (trigger volumes and colliders only) has no picture, so then the box round every entity that has WorldBounds
// and is active. False, with the outputs untouched, when nothing has bounds.
bool SceneBounds(const entt::registry& registry, glm::vec3& outMin, glm::vec3& outMax);

// Where the entity IS for the camera to turn about: the centre of its WorldBounds, else its world origin. False for an entity with no
// transform or a position that is not finite.
bool SelectionCentre(const entt::registry& registry, entt::entity entity, glm::vec3& outCentre);

// The drop point under a ray: the collider hit (PhysicsSystem::Raycast, triggers off, `ignore` skipped, a solid the ray begins inside
// skipped too, so an eye inside a room's volume drops on what is beyond it and not on itself) and the first drawn entity's bounds
// (Raycast::PickEntity, and the ray's entry into that entity's world box; none when that entity is `ignore`), whichever is nearer, then
// the ground (within the camera's far plane), a Left or Right view's plane x = 0 and the distance ahead (ChooseDropPoint). Rounded by
// SnapDrop when `snap` is set. In a plane view the queries are not asked at all. Reads the world matrices as they stand (the editor
// resolves them every frame before the UI).
DropPoint DropPointUnderRay(entt::registry& registry, const CameraComponent& camera, const Ray& ray, bool snap, const glm::vec3& snapStep,
                            entt::entity ignore = entt::null);

// Moves the entity, and everything that hangs from it, straight down until the bottom of the box round the lot (the union of their
// WorldBounds, less any child that is switched off) rests on the first collider below its centre that is not part of it
// (`PhysicsSystem::RaycastAll`, the subtree's own colliders skipped, triggers off), or on y = 0 when there is none. Returns whether it
// moved. An entity with no bounds anywhere in its subtree, no transform, or no room to move (already resting, or the surface is above
// it) is left alone, which makes a second press a no-op. Only the entity's own position changes (the rotation and the scale of it and
// of its parent are untouched): a child's local move is the world move run back through its parent's axes.
bool DropToGround(entt::registry& registry, entt::entity entity);

} // namespace Placement
} // namespace Supersonic
