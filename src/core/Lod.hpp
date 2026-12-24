#pragma once

#include <cstdint>
#include <span>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Components.hpp"
#include "core/Skeleton.hpp"

// Level of detail (HK3): WHICH mesh each entity with a LodComponent is drawn with this frame. Free of Vulkan, so that the choice is
// held by a suite and not by looking at a picture. The levels are resolved to mesh ids by RenderSystem::SyncResources, the choice is made
// here once a frame, and both gathers (the scene's and the shadow passes') and the joint palette read it, so a unit casts the shadow of the
// mesh it is drawn with.
namespace Supersonic::Lod {

// The level for a distance, from the one the entity was at: 0 is the entity's own mesh, k is levels[k - 1]. It goes UP when the distance
// reaches a level's switch distance, and DOWN again only below that distance times (1 - hysteresis), so a camera on a boundary does not
// switch back and forth. `levels` is in ascending order of distance. A distance that is not a number keeps the current level.
uint32_t Select(float distance, uint32_t current, std::span<const LodStateComponent::Level> levels, float hysteresis);

// Chooses the level of every entity with a resolved LodStateComponent, from the distance between `cameraPosition` and the centre of its
// bounds in the world. Once a frame, before the joint palette and the gathers. A switched-off entity keeps the level it had.
void Update(entt::registry& registry, const glm::vec3& cameraPosition);

// Whether a level's rig is the unit's: the same joints, in the same order, by name, parent and bind pose. The joint palette is built with
// the unit's own inverse binds and a level's vertices index into it, so anything else would pull the level apart.
bool RigMatches(const Skeleton& unit, const Skeleton& level);

} // namespace Supersonic::Lod
