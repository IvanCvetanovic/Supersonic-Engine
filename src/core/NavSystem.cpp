#include "core/Activation.hpp"
#include "core/NavSystem.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "core/Components.hpp"
#include "core/ConvexHullCache.hpp"
#include "core/FlowFieldCache.hpp"
#include "core/NavObstacles.hpp"
#include "core/StateHash.hpp"
#include "core/WorldShapes.hpp"

namespace Supersonic {

namespace {

// The world-space axis-aligned box a collider occupies, from the entity's
// world matrix.
//
// AXIS ALIGNED, and that is a choice with a cost. A rotated crate blocks the
// cells its upright bounding box covers, which is more cells than the crate
// actually fills - so a unit walks a little further around it than it strictly
// must. The alternative is a per-cell test against an oriented box, which is
// the separating axis theorem the physics narrowphase already carries, run
// once per cell per collider. Cheaper to be slightly conservative, and being
// conservative is the SAFE direction: a nav grid that blocks too little sends
// units into walls, and one that blocks too much sends them around.
void WorldAabb(const glm::mat4& world, const glm::vec3& localCenter,
               const glm::vec3& halfExtents, glm::vec3& outCenter, glm::vec3& outHalf) {
    outCenter = glm::vec3(world * glm::vec4(localCenter, 1.0f));

    // The extent of a transformed box along each world axis is the sum of the
    // absolute contributions of the three local axes - the same arithmetic
    // Frustum::TransformAABB does, and for the same reason.
    const glm::vec3 axisX = glm::vec3(world[0]) * halfExtents.x;
    const glm::vec3 axisY = glm::vec3(world[1]) * halfExtents.y;
    const glm::vec3 axisZ = glm::vec3(world[2]) * halfExtents.z;

    outHalf = glm::vec3(std::fabs(axisX.x) + std::fabs(axisY.x) + std::fabs(axisZ.x),
                        std::fabs(axisX.y) + std::fabs(axisY.y) + std::fabs(axisZ.y),
                        std::fabs(axisX.z) + std::fabs(axisY.z) + std::fabs(axisZ.z));
}

// The rectangle of cells a world box can possibly touch, clamped to the grid.
// Returns false when it touches none, which is the ordinary case for most
// colliders in a level against any one grid.
bool CellRange(const NavBounds& bounds, const NavGrid& grid, const glm::vec3& center,
               const glm::vec3& half, uint32_t& minX, uint32_t& minY, uint32_t& maxX,
               uint32_t& maxY) {
    if (bounds.cellSize <= 0.0f) return false;

    // A grid that was never sized, or whose Resize was refused. Width() - 1 is
    // unsigned, so on an empty grid it is four billion and the clamp below
    // would bound the walk to the COLLIDER rather than to the grid - which is
    // a read off the end of an empty vector.
    if (grid.Width() == 0 || grid.Height() == 0) return false;

    const glm::vec3 local = center - bounds.origin;
    const float across = local.x;
    const float along = bounds.plane == NavBounds::Plane::XY ? -local.y : local.z;
    const float halfAcross = half.x;
    const float halfAlong = bounds.plane == NavBounds::Plane::XY ? half.y : half.z;

    const float loAcross = (across - halfAcross) / bounds.cellSize;
    const float hiAcross = (across + halfAcross) / bounds.cellSize;
    const float loAlong = (along - halfAlong) / bounds.cellSize;
    const float hiAlong = (along + halfAlong) / bounds.cellSize;

    if (hiAcross < 0.0f || hiAlong < 0.0f) return false;
    if (loAcross >= static_cast<float>(grid.Width())) return false;
    if (loAlong >= static_cast<float>(grid.Height())) return false;

    // Clamped in FLOAT before the cast. Flooring a negative number and casting
    // it to unsigned gives four billion, which passes every bounds check there
    // is and then reads off the end of the grid.
    minX = static_cast<uint32_t>(std::max(0.0f, std::floor(loAcross)));
    minY = static_cast<uint32_t>(std::max(0.0f, std::floor(loAlong)));
    maxX = static_cast<uint32_t>(std::min(static_cast<float>(grid.Width() - 1),
                                          std::floor(hiAcross)));
    maxY = static_cast<uint32_t>(std::min(static_cast<float>(grid.Height() - 1),
                                          std::floor(hiAlong)));
    return true;
}

} // namespace

bool NavSystem::CellIsInsideBox(const NavBounds& bounds, uint32_t x, uint32_t y,
                                const glm::vec3& worldCenter, const glm::vec3& halfExtents) {
    const glm::vec3 cell = bounds.CellCenter(x, y);

    // Only the two axes the grid lies in. The third is the one a nav grid has
    // no opinion about: a bridge over a road and the road under it occupy the
    // same cells, and a grid that tested height would block the road for a
    // bridge nothing walks on - or, worse, would need to know how tall a unit
    // is, which is where a grid stops being a grid and becomes a voxel world.
    const glm::vec3 delta = cell - worldCenter;
    if (bounds.plane == NavBounds::Plane::XY) {
        return std::fabs(delta.x) <= halfExtents.x && std::fabs(delta.y) <= halfExtents.y;
    }
    return std::fabs(delta.x) <= halfExtents.x && std::fabs(delta.z) <= halfExtents.z;
}

uint32_t NavSystem::StampColliders(const entt::registry& registry, const NavBounds& bounds,
                                   NavGrid& grid, const NavStampOptions& options) {
    uint32_t blocked = 0;

    // THE FILTERS, each a no-op at its default. All ones is no layer filter, which is not the same as the mask
    // "every bit": a collider on layer 0 shares no bit with anything and would be dropped by it. The window is tested
    // as two negated comparisons so that NaN, which compares false with everything, excludes nothing.
    static_assert(NavStampOptions{}.layerMask == CollisionLayer::kAll,
                  "the options' all-ones default is the collision layers' all");
    const bool filterLayers = options.layerMask != CollisionLayer::kAll;
    const auto onLayer = [&](uint32_t layer) { return !filterLayers || (layer & options.layerMask) != 0u; };

    const auto stamp = [&](const glm::vec3& center, const glm::vec3& half) {
        // THE HEIGHT is the axis the grid does not lie in: y on the ground plane, z on the flat one. A collider whose
        // box stands entirely at or below the window's bottom (a floor under a walker's feet) or at or above its top (a
        // bridge over its head) is not in the walker's way. Open at both ends: touching is not overlapping.
        //
        // A BOUND IS READ ONLY WHEN IT IS A BOUND: minus infinity at the bottom and plus infinity at the top are the
        // default and mean "no window", so they are not compared at all. Compared, they would drop a collider whose own
        // height is infinite (an entity whose position has blown up: `-inf <= -inf` is true), which the call that
        // reads no height at all has never done, and the default has to be that call to the cell. (NaN is no bound
        // either: `NaN > -inf` is false, as every comparison with it is.)
        constexpr float kInfinity = std::numeric_limits<float>::infinity();
        const float heightCentre = bounds.plane == NavBounds::Plane::XY ? center.z : center.y;
        const float heightHalf = bounds.plane == NavBounds::Plane::XY ? half.z : half.y;
        if (options.minHeight > -kInfinity && heightCentre + heightHalf <= options.minHeight) return;
        if (options.maxHeight < kInfinity && heightCentre - heightHalf >= options.maxHeight) return;

        uint32_t minX = 0, minY = 0, maxX = 0, maxY = 0;
        if (!CellRange(bounds, grid, center, half, minX, minY, maxX, maxY)) return;

        for (uint32_t y = minY; y <= maxY; ++y) {
            for (uint32_t x = minX; x <= maxX; ++x) {
                if (grid.Blocked(x, y)) continue;
                if (!CellIsInsideBox(bounds, x, y, center, half)) continue;
                grid.SetCost(x, y, NavGrid::kBlocked);
                ++blocked;
            }
        }
    };

    // An inactive collider is not in the world, so it stops walling the grid (core/Activation.hpp).
    const bool anyInactive = Activation::Any(registry);

    for (auto [entity, world, box] :
         registry.view<const WorldTransformComponent, const BoxColliderComponent>().each()) {
        if (box.isTrigger) continue;
        if (!onLayer(box.layer)) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        glm::vec3 center, half;
        WorldAabb(world.matrix, box.center, box.size * 0.5f, center, half);
        stamp(center, half);
    }

    for (auto [entity, world, sphere] :
         registry.view<const WorldTransformComponent, const SphereColliderComponent>().each()) {
        if (sphere.isTrigger) continue;
        if (!onLayer(sphere.layer)) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;

        // A sphere stamped as the BOX AROUND IT, deliberately: the cells a
        // sphere covers and the cells its bounding box covers differ only at
        // four corners, and a nav grid that is a little conservative sends a
        // unit around rather than through - which is the direction to be wrong
        // in.
        //
        // The radius is SCALED and the rotation DROPPED, which is the whole
        // difference between this and the box path above. Running a sphere
        // through the same corner-sum treats it as a local cube and then takes
        // the bounding box of that cube once it has been rotated, so a marker
        // turned forty-five degrees would block seventy per cent more ground
        // than the same marker square-on. That is a footprint that depends on
        // which way an entity is facing, for a shape with no facing.
        //
        // The longest of the three columns is the scale that grows the sphere
        // most, which is the conservative reading of a non-uniform scale - and
        // a sphere under one is not a sphere anyway.
        const glm::vec3 center = glm::vec3(world.matrix * glm::vec4(sphere.center, 1.0f));
        const float scale = std::max({ glm::length(glm::vec3(world.matrix[0])),
                                       glm::length(glm::vec3(world.matrix[1])),
                                       glm::length(glm::vec3(world.matrix[2])) });
        stamp(center, glm::vec3(sphere.radius * scale));
    }

    // CAPSULES, when asked: the box around the capsule, rotated and scaled by the entity. Its half-extent along its own
    // axis is half its total height, never less than the radius (a capsule shorter than its two caps is a sphere), and its
    // radius across; the bounding box of that, in the world, is the footprint and the height the window is read against.
    if (options.capsules) {
        for (auto [entity, world, capsule] :
             registry.view<const WorldTransformComponent, const CapsuleColliderComponent>().each()) {
            if (capsule.isTrigger) continue;
            if (!onLayer(capsule.layer)) continue;
            if (anyInactive && !Activation::IsActive(registry, entity)) continue;
            glm::vec3 center, half;
            WorldAabb(world.matrix, capsule.center,
                      glm::vec3(capsule.radius, std::max(capsule.height * 0.5f, capsule.radius), capsule.radius), center, half);
            stamp(center, half);
        }
    }

    // HULLS, when the caller hands the cache that builds them: the box around the hull's local bounds, carried through the
    // entity's world matrix. The source is the collider's own when it names one, else the entity's mesh (as the physics
    // resolves it, ConvexHullCache::Get(registry, entity, collider), which needs a registry it may write and this has not);
    // a hull that cannot be built, or has no source at all, stamps nothing. Nothing is ever loaded from a thread but the
    // caller's: this is the caller's cache, used on the caller's thread.
    if (options.hulls) {
        for (auto [entity, world, hull] :
             registry.view<const WorldTransformComponent, const ConvexHullColliderComponent>().each()) {
            if (hull.isTrigger) continue;
            if (!onLayer(hull.layer)) continue;
            if (anyInactive && !Activation::IsActive(registry, entity)) continue;

            const ConvexDecomposition* shape = nullptr;
            if (!hull.sourcePath.empty() || !hull.sourcePrimitive.empty()) {
                shape = options.hulls->Get(hull.sourcePrimitive, hull.sourcePath);
            } else if (const auto* mesh = registry.try_get<MeshComponent>(entity)) {
                shape = options.hulls->Get(mesh->primitiveType, mesh->filePath);
            }
            if (!shape || !shape->valid()) continue;

            const glm::vec3 localCenter = (shape->boundsMin() + shape->boundsMax()) * 0.5f;
            const glm::vec3 localHalf = (shape->boundsMax() - shape->boundsMin()) * 0.5f;
            glm::vec3 center, half;
            WorldAabb(world.matrix, localCenter, localHalf, center, half);
            stamp(center, half);
        }
    }

    return blocked;
}

namespace {

// What the Publish calls write into a registry's context: the grids, cost maps and field caches the game says are its maps, by
// name. Pointers, never owners (a game owns them), and defined here so that nothing else can read the directory without going
// through Published.
struct PublishedNavGrids {
    std::map<std::string, const NavGrid*> grids;
    std::map<std::string, const NavCostMap*> maps;
    std::map<std::string, const FlowFieldCache*> fields;
    std::map<std::string, const NavObstacles*> obstacles;
};

// A name set to a pointer, or withdrawn by null; the directory is made by the first thing published.
template <typename T>
void publishUnder(entt::registry& registry, std::map<std::string, const T*> PublishedNavGrids::* member, const std::string& name,
                  const T* value) {
    auto* directory = registry.ctx().find<PublishedNavGrids>();
    if (!value) {
        if (directory) (directory->*member).erase(name);
        return;
    }
    if (!directory) directory = &registry.ctx().emplace<PublishedNavGrids>();
    (directory->*member)[name] = value;
}

template <typename T>
const T* publishedUnder(const entt::registry& registry, std::map<std::string, const T*> PublishedNavGrids::* member,
                        const std::string& name) {
    const auto* directory = registry.ctx().find<PublishedNavGrids>();
    if (!directory) return nullptr;
    const auto found = (directory->*member).find(name);
    return found == (directory->*member).end() ? nullptr : found->second;
}

} // namespace

void NavSystem::Publish(entt::registry& registry, const std::string& name, const NavGrid* grid) {
    publishUnder(registry, &PublishedNavGrids::grids, name, grid);
}

const NavGrid* NavSystem::Published(const entt::registry& registry, const std::string& name) {
    return publishedUnder(registry, &PublishedNavGrids::grids, name);
}

void NavSystem::PublishCostMap(entt::registry& registry, const std::string& name, const NavCostMap* map) {
    publishUnder(registry, &PublishedNavGrids::maps, name, map);
}

const NavCostMap* NavSystem::PublishedCostMap(const entt::registry& registry, const std::string& name) {
    return publishedUnder(registry, &PublishedNavGrids::maps, name);
}

void NavSystem::PublishFlowFields(entt::registry& registry, const std::string& name, const FlowFieldCache* cache) {
    publishUnder(registry, &PublishedNavGrids::fields, name, cache);
}

const FlowFieldCache* NavSystem::PublishedFlowFields(const entt::registry& registry, const std::string& name) {
    return publishedUnder(registry, &PublishedNavGrids::fields, name);
}

void NavSystem::PublishObstacles(entt::registry& registry, const std::string& name, const NavObstacles* obstacles) {
    publishUnder(registry, &PublishedNavGrids::obstacles, name, obstacles);
}

const NavObstacles* NavSystem::PublishedObstacles(const entt::registry& registry, const std::string& name) {
    return publishedUnder(registry, &PublishedNavGrids::obstacles, name);
}

bool NavSystem::RegisterContributor(const std::string& name) {
    // The grid's own hash is the contribution: every cost, the goals, and whether the field still matches them. The name seeds
    // the contribution (StateHash does that), so two grids published under two names are two pieces of state. What a name has
    // nothing published under contributes nothing, which is what lets a game register once at start-up and publish when it has a
    // grid (a menu has none).
    return StateHash::RegisterContributor(name, [name](const entt::registry& registry, StateHash::Mixer& out) {
        const NavGrid* grid = NavSystem::Published(registry, name);
        if (grid) out.U64(grid->Hash());
        const NavCostMap* map = NavSystem::PublishedCostMap(registry, name);
        if (map) out.U64(map->Hash());
        const FlowFieldCache* cache = NavSystem::PublishedFlowFields(registry, name);
        if (cache) out.U64(cache->Hash());
        // Last, so that a name with none folds exactly what it did before they were added.
        const NavObstacles* obstacles = NavSystem::PublishedObstacles(registry, name);
        if (obstacles) out.U64(obstacles->Hash());
    });
}

NavRoute NavSystem::FindRoute(const NavGrid& grid, const NavBounds& bounds, const glm::vec3& from, const glm::vec3& to,
                              NavGrid::PathBuffers* buffers) {
    NavRoute route;
    uint32_t fromX = 0, fromY = 0, toX = 0, toY = 0;
    // An end outside the grid is not a cell, and no search begins for it (so the counts stay zero).
    if (!bounds.CellAt(from, grid.Width(), grid.Height(), fromX, fromY)) return route;
    if (!bounds.CellAt(to, grid.Width(), grid.Height(), toX, toY)) return route;

    const NavGrid::Cell start{ fromX, fromY };
    const NavGrid::Cell goal{ toX, toY };
    NavGrid::Path path = buffers ? grid.FindPath(start, goal, *buffers) : grid.FindPath(start, goal);
    route.expanded = path.expanded;
    route.generated = path.generated;
    if (!path.found) return route;

    route.found = true;
    route.cost = path.cost;
    route.smoothed = grid.Smooth(path.cells);
    route.waypoints = bounds.CellCenters(route.smoothed);
    route.cells = std::move(path.cells);
    return route;
}

void NavSystem::DrawPath(const NavBounds& bounds, const std::vector<NavGrid::Cell>& cells, WorldShapes& shapes,
                         const glm::vec4& colour) {
    if (cells.empty()) return;

    for (size_t i = 1; i < cells.size(); ++i) {
        shapes.AddLine(bounds.CellCenter(cells[i - 1].x, cells[i - 1].y), bounds.CellCenter(cells[i].x, cells[i].y), colour);
    }

    // The ring marks the END, so a path drawn without its direction still says which way it goes. It lies in the grid's plane.
    const glm::vec3 normal = bounds.plane == NavBounds::Plane::XY ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    shapes.AddCircle(bounds.CellCenter(cells.back().x, cells.back().y), bounds.cellSize / 3.0f, colour, 12, normal);
}

void NavSystem::Draw(const NavGrid& grid, const NavBounds& bounds, WorldShapes& shapes,
                     uint32_t stride) {
    if (grid.Width() == 0 || grid.Height() == 0) return;
    if (stride == 0) stride = 1;

    constexpr glm::vec4 kOutline(0.35f, 0.75f, 1.0f, 0.9f);
    constexpr glm::vec4 kWall(1.0f, 0.35f, 0.3f, 0.9f);
    constexpr glm::vec4 kFlow(0.4f, 1.0f, 0.55f, 0.9f);

    // Open ground that no goal can reach - walled off, or behind a corner the
    // strict diagonal rule refuses. Dimmer than a wall, because it is not one.
    constexpr glm::vec4 kStranded(0.85f, 0.7f, 0.25f, 0.75f);

    glm::vec3 min, max;
    bounds.WorldBounds(grid.Width(), grid.Height(), min, max);

    if (bounds.plane == NavBounds::Plane::XY) {
        // AddGroundRect is an XZ primitive and says so: it reads x and z from
        // the corners and flattens every one of them to a single height. On
        // the XY plane both corners share a z, so it would emit the bottom
        // edge, the bottom edge again backwards, and two segments of zero
        // length - one line where a rectangle was asked for, with the grid's
        // whole vertical extent thrown away. It would still report four lines,
        // which is why a count is not a picture.
        const glm::vec3 a(min.x, min.y, min.z);
        const glm::vec3 b(max.x, min.y, min.z);
        const glm::vec3 c(max.x, max.y, min.z);
        const glm::vec3 d(min.x, max.y, min.z);
        shapes.AddLine(a, b, kOutline);
        shapes.AddLine(b, c, kOutline);
        shapes.AddLine(c, d, kOutline);
        shapes.AddLine(d, a, kOutline);
    } else {
        shapes.AddGroundRect(min, max, kOutline);
    }

    const float half = bounds.cellSize * 0.4f;

    for (uint32_t y = 0; y < grid.Height(); y += stride) {
        for (uint32_t x = 0; x < grid.Width(); x += stride) {
            const glm::vec3 centre = bounds.CellCenter(x, y);

            // The two in-plane axes as world vectors, so one loop draws both
            // the ground case and the flat 2D one without asking which it is
            // in more than once.
            const glm::vec3 across(1.0f, 0.0f, 0.0f);
            const glm::vec3 along = bounds.plane == NavBounds::Plane::XY
                                        ? glm::vec3(0.0f, -1.0f, 0.0f)
                                        : glm::vec3(0.0f, 0.0f, 1.0f);

            if (grid.Blocked(x, y)) {
                shapes.AddLine(centre - across * half - along * half,
                               centre + across * half + along * half, kWall);
                shapes.AddLine(centre - across * half + along * half,
                               centre + across * half - along * half, kWall);
                continue;
            }

            if (!grid.FieldIsCurrent()) continue;

            const glm::vec3 normal = bounds.plane == NavBounds::Plane::XY
                                         ? glm::vec3(0.0f, 0.0f, 1.0f)
                                         : glm::vec3(0.0f, 1.0f, 0.0f);

            const glm::ivec2 flow = grid.FlowAt(x, y);
            if (flow.x == 0 && flow.y == 0) {
                // A goal, or a cell nothing reaches, and they are told apart
                // by the distance rather than by the flow - so both are drawn,
                // differently. An earlier version said that and then drew only
                // the goal, which left a cut-off region looking exactly like
                // ground the stride had skipped: the one question a nav
                // overlay is opened to answer, silently unanswerable.
                if (grid.DistanceAt(x, y) == 0) {
                    shapes.AddCircle(centre, half, kFlow, 12, normal);
                } else {
                    shapes.AddCircle(centre, half * 0.5f, kStranded, 8, normal);
                }
                continue;
            }

            // FROM THE CENTRE, not through it. A segment drawn symmetrically
            // about the cell centre is the same two points for a flow of
            // (1, 0) and one of (-1, 0), so the overlay could show which axis
            // a cell flowed along and never which way - which is the only
            // thing anybody looks at a flow field to see.
            const glm::vec3 direction =
                glm::normalize(across * static_cast<float>(flow.x) +
                               along * static_cast<float>(flow.y));
            shapes.AddLine(centre, centre + direction * half, kFlow);
        }
    }
}

} // namespace Supersonic
