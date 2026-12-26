#include "core/Activation.hpp"
#include "core/NavSystem.hpp"
#include "core/CompoundCollider.hpp"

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
#include "core/Heightfield.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/Log.hpp"
#include "core/MeshColliderCache.hpp"
#include "core/MeshContacts.hpp"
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

// ---- Triangle meshes (MeshColliderComponent) -----------------------------------------------------------------
//
// A mesh is a surface and not a solid, so the box rule does not serve it: a wall has no thickness, and no cell CENTRE is ever
// inside its footprint. A cell is blocked when the footprint of a triangle that is not ground CROSSES it, cells being
// [x, x + 1) by [y, y + 1) in cell units, so a wall on a grid line blocks the one column that line opens.

// Ground: a face that looks up (either way for a double-sided collider) and rises over its run by no more than the limit, in
// thousandths. `p` is in world space, wound so that its front is the cross product (MeshCollision::Triangle's promise).
bool meshGround(const glm::dvec3 (&p)[3], NavBounds::Plane plane, bool doubleSided, uint32_t limitThousandths) {
    const glm::dvec3 normal = glm::cross(p[1] - p[0], p[2] - p[0]);
    const bool xy = plane == NavBounds::Plane::XY;
    const double up = xy ? normal.z : normal.y;
    if (!(doubleSided ? up != 0.0 : up > 0.0)) return false;
    const double other = xy ? normal.y : normal.z;
    const double run = static_cast<double>(limitThousandths);
    return (normal.x * normal.x + other * other) * 1000000.0 <= run * run * (up * up);
}

// The part of a polygon on one side of a height: `z` is the height, `keepAbove` which side stays. At most one point more than
// came in. The points are (across, along, height).
int clipHeight(const glm::dvec3* in, int count, double bound, bool keepAbove, glm::dvec3* out) {
    int kept = 0;
    for (int i = 0; i < count; ++i) {
        const glm::dvec3& a = in[i];
        const glm::dvec3& b = in[(i + 1) % count];
        const double da = keepAbove ? a.z - bound : bound - a.z;
        const double db = keepAbove ? b.z - bound : bound - b.z;
        if (da >= 0.0) out[kept++] = a;
        if ((da > 0.0 && db < 0.0) || (da < 0.0 && db > 0.0)) out[kept++] = a + (b - a) * (da / (da - db));
    }
    return kept;
}

// Whether a footprint (a convex polygon on the grid, in cell units, possibly flat: a vertical face seen from above is a segment)
// meets the cell at (x, y), by the separating axis test over the grid's two axes and the polygon's edges. Where the footprint
// has width along an axis it must reach into the cell, so touching a neighbour at an edge or a corner is not being in it; where
// it is flat there, the line it lies on is in the cell that line opens.
// A turned mesh's vertices come out a float's rounding off the grid lines they were laid on (a quarter turn's cosine is not zero), which would
// move a wall on a line into the column beside it, or block both: within a thousandth of a cell of a line is on it.
double onLine(double at) {
    constexpr double kNear = 1.0 / 1024.0;
    const double line = std::round(at);
    return std::fabs(at - line) <= kNear ? line : at;
}

bool footprintInCell(const glm::dvec2* points, int count, double x, double y) {
    const auto spans = [&](double axisX, double axisY, bool alongGrid) {
        double low = std::numeric_limits<double>::max();
        double high = std::numeric_limits<double>::lowest();
        for (int i = 0; i < count; ++i) {
            const double at = axisX * points[i].x + axisY * points[i].y;
            low = std::min(low, at);
            high = std::max(high, at);
        }
        const double base = axisX * x + axisY * y;
        const double cellLow = base + std::min(0.0, axisX) + std::min(0.0, axisY);
        const double cellHigh = base + std::max(0.0, axisX) + std::max(0.0, axisY);
        if (high > low) return low < cellHigh && high > cellLow;
        return (alongGrid ? low >= cellLow : low > cellLow) && low < cellHigh;
    };
    if (!spans(1.0, 0.0, true) || !spans(0.0, 1.0, true)) return false;
    for (int i = 0; i < count; ++i) {
        const glm::dvec2 edge = points[(i + 1) % count] - points[i];
        // An edge along the grid is one of the two axes above; a point is no edge.
        if (edge.x == 0.0 || edge.y == 0.0) continue;
        if (!spans(-edge.y, edge.x, false)) return false;
    }
    return true;
}

// Blocks what one placed mesh stands on, and returns how many cells it blocked.
uint32_t stampMesh(const NavBounds& bounds, NavGrid& grid, const NavStampOptions& options, const MeshCollision::Placed& placed,
                   bool doubleSided) {
    if (!(bounds.cellSize > 0.0f) || grid.Width() == 0 || grid.Height() == 0) return 0;
    const bool xy = bounds.plane == NavBounds::Plane::XY;
    constexpr float kInfinity = std::numeric_limits<float>::infinity();
    const bool above = options.minHeight > -kInfinity;
    const bool below = options.maxHeight < kInfinity;
    const double side = bounds.cellSize;
    const uint32_t triangles = static_cast<uint32_t>(placed.mesh->triangles().size());

    uint32_t blocked = 0;
    for (uint32_t index = 0; index < triangles; ++index) {
        MeshCollision::WorldTriangle triangle;
        if (!MeshCollision::Triangle(placed, index, triangle)) continue;

        const glm::dvec3 world[3] = { triangle.p[0], triangle.p[1], triangle.p[2] };
        if (meshGround(world, bounds.plane, doubleSided, options.meshSlopeLimitThousandths)) continue;

        glm::dvec3 polygon[8];
        bool finite = true;
        double lowest = std::numeric_limits<double>::max();
        double highest = std::numeric_limits<double>::lowest();
        for (int k = 0; k < 3; ++k) {
            const glm::dvec3 local = world[k] - glm::dvec3(bounds.origin);
            polygon[k] = glm::dvec3(local.x / side, (xy ? -local.y : local.z) / side, xy ? world[k].z : world[k].y);
            finite = finite && std::isfinite(polygon[k].x) && std::isfinite(polygon[k].y) && std::isfinite(polygon[k].z);
            lowest = std::min(lowest, polygon[k].z);
            highest = std::max(highest, polygon[k].z);
        }
        if (!finite) continue;
        // THE BAND, as for the other shapes: open at both ends, a bound at infinity not compared. A triangle that is in it is cut
        // to it, since only the part of a face between a walker's feet and head is in its way.
        if (above && highest <= options.minHeight) continue;
        if (below && lowest >= options.maxHeight) continue;
        int count = 3;
        glm::dvec3 cut[8];
        if (above) {
            count = clipHeight(polygon, count, options.minHeight, true, cut);
            std::copy(cut, cut + count, polygon);
        }
        if (below) {
            count = clipHeight(polygon, count, options.maxHeight, false, cut);
            std::copy(cut, cut + count, polygon);
        }
        if (count == 0) continue;

        glm::dvec2 footprint[8];
        glm::dvec2 low(std::numeric_limits<double>::max());
        glm::dvec2 high(std::numeric_limits<double>::lowest());
        for (int i = 0; i < count; ++i) {
            footprint[i] = glm::dvec2(onLine(polygon[i].x), onLine(polygon[i].y));
            low = glm::min(low, footprint[i]);
            high = glm::max(high, footprint[i]);
        }
        if (high.x < 0.0 || high.y < 0.0 || low.x >= grid.Width() || low.y >= grid.Height()) continue;
        const uint32_t minX = static_cast<uint32_t>(std::max(0.0, std::floor(low.x)));
        const uint32_t minY = static_cast<uint32_t>(std::max(0.0, std::floor(low.y)));
        const uint32_t maxX = static_cast<uint32_t>(std::min<double>(grid.Width() - 1, std::floor(high.x)));
        const uint32_t maxY = static_cast<uint32_t>(std::min<double>(grid.Height() - 1, std::floor(high.y)));
        for (uint32_t y = minY; y <= maxY; ++y) {
            for (uint32_t x = minX; x <= maxX; ++x) {
                if (grid.Blocked(x, y) || !footprintInCell(footprint, count, x, y)) continue;
                grid.SetCost(x, y, NavGrid::kBlocked);
                ++blocked;
            }
        }
    }
    return blocked;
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

    // COMPOUNDS (HP12): each part by the rules of the single collider of its shape, above, on its own layer and trigger flag; only where the solver uses the compound.
    for (auto [entity, world, compound] :
         registry.view<const WorldTransformComponent, const CompoundColliderComponent>().each()) {
        if (!CompoundCollider::Active(registry, entity)) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        for (std::size_t i = 0; i < CompoundCollider::Count(compound); ++i) {
            const ColliderPart& part = compound.parts[i];
            if (part.isTrigger || !onLayer(part.layer)) continue;
            if (part.shape == ColliderPart::Shape::Capsule && !options.capsules) continue;
            const CompoundCollider::Placed placed = CompoundCollider::Place(part, world.matrix);
            if (part.shape == ColliderPart::Shape::Sphere) {
                // The box round the sphere, its rotation dropped and its radius scaled by the longest column, as a sphere collider's.
                const float scale = std::max({ glm::length(glm::vec3(world.matrix[0])),
                                               glm::length(glm::vec3(world.matrix[1])),
                                               glm::length(glm::vec3(world.matrix[2])) });
                stamp(placed.centre, glm::vec3(part.radius * scale));
                continue;
            }
            glm::vec3 center, half;
            const glm::vec3 localHalf = part.shape == ColliderPart::Shape::Capsule
                                            ? glm::vec3(part.radius, std::max(part.height * 0.5f, part.radius), part.radius)
                                            : part.size * 0.5f;
            WorldAabb(placed.world, glm::vec3(0.0f), localHalf, center, half);
            stamp(center, half);
        }
    }

    // TRIANGLE MESHES, last: level geometry, stamped by default as boxes and spheres are (see the helpers above and
    // NavStampOptions::meshSlopeLimitThousandths). An entity with another collider is collided as that and not as a mesh
    // (PhysicsSystem's gather), so it is stamped as that and not as a mesh.
    for (auto [entity, world, collider] :
         registry.view<const WorldTransformComponent, const MeshColliderComponent>().each()) {
        if (collider.isTrigger) continue;
        if (!onLayer(collider.layer)) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        if (registry.any_of<BoxColliderComponent, CapsuleColliderComponent, SphereColliderComponent, ConvexHullColliderComponent,
                            HeightfieldColliderComponent, TilemapColliderComponent>(entity)) continue;

        // The one const_cast, for a cache that is not state (MeshColliderCache::DigestOf does the same): asking it loads what
        // is not loaded, and the answer is the same cold or warm.
        auto& mutableRegistry = const_cast<entt::registry&>(registry);
        const TriangleMesh* mesh = MeshColliderCache::For(mutableRegistry).Get(mutableRegistry, entity, collider);
        if (!mesh) continue;
        MeshCollision::Placed placed;
        if (!MeshCollision::Place(*mesh, world.matrix, collider.doubleSided, placed)) continue;
        blocked += stampMesh(bounds, grid, options, placed, collider.doubleSided);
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

namespace {

// Whether a triangle rising `gx` along one leg and `gz` along the other, both legs `runMm` long, is steeper than `limit`
// thousandths: gx^2 + gz^2 against (limit * run / 1000)^2, exact in 64 bits. A difference of two clamped heights is at most
// 2e9 mm, so the sum of squares is at most 8e18 and a right side of 2.9e12 / 1000 squared or more is never exceeded.
bool steeperThan(int64_t gx, int64_t gz, uint64_t runMm, uint32_t limit) {
    if (limit == NavTerrainOptions::kNoSlopeLimit) return false;
    const uint64_t product = static_cast<uint64_t>(limit) * runMm;   // below 2^32 * 1e9
    if (product >= 2'900'000'000'000ull) return false;
    const uint64_t whole = product / 1000;
    const uint64_t rest = product % 1000;
    // floor((product / 1000)^2), in parts that fit
    const uint64_t threshold = whole * whole + (2 * whole * rest * 1000 + rest * rest) / 1000000;
    return static_cast<uint64_t>(gx * gx) + static_cast<uint64_t>(gz * gz) > threshold;
}

constexpr uint32_t kMaxSamplesPerCell = 16;
constexpr int64_t kMaxHeightMm = 1'000'000'000;
// A lattice point within a thousandth of a terrain unit outside the edge is on it: a turned terrain's edge is not exact.
constexpr float kEdgeSlack = 1e-3f;
// A nav cell and a terrain triangle that share less than this (in terrain units squared, less for cells smaller than a unit) only
// touch: a turned or off-by-a-float edge must not make a neighbour out of one.
constexpr double kTouchingArea = 1e-4;

// The part of a triangle inside a convex quad, both on the ground plane in terrain units: its corners in order into `out` (at
// most seven), how many returned. The quad's corners turn from x towards z, as a nav cell's do on a terrain that is not mirrored.
int clipToQuad(const glm::dvec2 (&triangle)[3], const glm::dvec2 (&quad)[4], glm::dvec2 (&out)[8]) {
    glm::dvec2 in[8];
    int count = 3;
    for (int i = 0; i < 3; ++i) out[i] = triangle[i];
    for (int edge = 0; edge < 4 && count > 0; ++edge) {
        const glm::dvec2 from = quad[edge];
        const glm::dvec2 along = quad[(edge + 1) % 4] - from;
        const auto inside = [&](const glm::dvec2& p) { return along.x * (p.y - from.y) - along.y * (p.x - from.x); };
        const int before = count;
        for (int i = 0; i < before; ++i) in[i] = out[i];
        count = 0;
        for (int i = 0; i < before; ++i) {
            const glm::dvec2 a = in[i];
            const glm::dvec2 b = in[(i + 1) % before];
            const double da = inside(a);
            const double db = inside(b);
            if (da >= 0.0 && count < 8) out[count++] = a;
            if (((da > 0.0 && db < 0.0) || (da < 0.0 && db > 0.0)) && count < 8) out[count++] = a + (b - a) * (da / (da - db));
        }
    }
    return count;
}

double areaOf(const glm::dvec2* points, int count) {
    double twice = 0.0;
    for (int i = 0; i < count; ++i) {
        const glm::dvec2& a = points[i];
        const glm::dvec2& b = points[(i + 1) % count];
        twice += a.x * b.y - b.x * a.y;
    }
    return std::fabs(twice) * 0.5;
}

} // namespace

uint32_t NavSystem::StampHeightfield(const NavBounds& bounds, const Heightfield& field, const glm::mat4& world, NavGrid& grid,
                                     const NavTerrainOptions& options) {
    if (bounds.plane != NavBounds::Plane::XZ || !(bounds.cellSize > 0.0f) || !field.valid() || grid.CellCount() == 0) return 0;

    // The terrain's place, as the solver reads it (PhysicsSystem's gather): translation, the columns' directions, and the largest
    // column length for all three axes.
    const glm::vec3 origin(world[3]);
    glm::vec3 axes[3];
    float largest = 0.0f;
    for (int axis = 0; axis < 3; ++axis) {
        const glm::vec3 column(world[axis]);
        const float length = glm::length(column);
        axes[axis] = length > 1e-6f ? column / length : glm::vec3(axis == 0, axis == 1, axis == 2);
        largest = std::max(largest, length);
    }
    const float scale = largest > 1e-6f ? largest : 1.0f;

    // Upright: up is up, the two ground axes are level and square to one another, so the transpose takes a world point back, and
    // the three are right-handed: a mirror in the ground plane passes the other tests and cuts every cell along the other diagonal.
    const bool upright = axes[1].y >= 1.0f - 1e-6f && std::fabs(axes[0].y) <= 1e-3f && std::fabs(axes[2].y) <= 1e-3f &&
                         std::fabs(glm::dot(axes[0], axes[2])) <= 1e-3f && glm::dot(glm::cross(axes[0], axes[1]), axes[2]) > 0.0f;
    if (!upright) {
        SUPERSONIC_LOG_WARN("NavSystem") << "a terrain that is tilted, mirrored or sheared is not stamped: only an upright one is.";
        return 0;
    }

    const float localMinX = -static_cast<float>(field.width()) * 0.5f;
    const float localMaxX = static_cast<float>(field.width()) * 0.5f - 1.0f;
    const float localMinZ = -static_cast<float>(field.depth()) * 0.5f;
    const float localMaxZ = static_cast<float>(field.depth()) * 0.5f - 1.0f;

    // The cells the terrain can reach, from the box around its four corners.
    glm::vec2 low(std::numeric_limits<float>::max());
    glm::vec2 high(std::numeric_limits<float>::lowest());
    for (const float lx : { localMinX, localMaxX }) {
        for (const float lz : { localMinZ, localMaxZ }) {
            const glm::vec3 corner = origin + (axes[0] * lx + axes[2] * lz) * scale;
            low = glm::min(low, glm::vec2(corner.x, corner.z));
            high = glm::max(high, glm::vec2(corner.x, corner.z));
        }
    }
    const glm::vec3 center((low.x + high.x) * 0.5f, origin.y, (low.y + high.y) * 0.5f);
    const glm::vec3 half((high.x - low.x) * 0.5f, 0.0f, (high.y - low.y) * 0.5f);
    uint32_t minX = 0, minY = 0, maxX = 0, maxY = 0;
    if (!CellRange(bounds, grid, center, half, minX, minY, maxX, maxY)) return 0;

    // Squares per cell side: enough that no terrain sample is stepped over, unless the caller says.
    uint32_t squares = options.samplesPerCell;
    if (squares == 0) {
        const double wanted = std::ceil(static_cast<double>(bounds.cellSize) / (scale * Heightfield::kCellSize) - 1e-4);
        squares = wanted >= kMaxSamplesPerCell ? kMaxSamplesPerCell : (wanted > 1.0 ? static_cast<uint32_t>(wanted) : 1u);
    }
    squares = std::clamp(squares, 1u, kMaxSamplesPerCell);
    const float step = bounds.cellSize / static_cast<float>(squares);
    const double runMillimetres = std::floor(static_cast<double>(bounds.cellSize) * 1000.0 / squares + 0.5);
    const uint64_t runMm = static_cast<uint64_t>(std::clamp(runMillimetres, 1.0, static_cast<double>(kMaxHeightMm)));

    // A terrain point's world height in whole millimetres; false for a height that is not a number.
    const auto millimetresOf = [&](float localX, float height, float localZ, int64_t& outMm) {
        const float worldY = origin.y + scale * (axes[0].y * localX + axes[1].y * height + axes[2].y * localZ);
        if (std::isnan(worldY)) return false;
        const double millimetres = std::floor(static_cast<double>(worldY) * 1000.0 + 0.5);
        outMm = static_cast<int64_t>(
            std::clamp(millimetres, -static_cast<double>(kMaxHeightMm), static_cast<double>(kMaxHeightMm)));
        return true;
    };

    // Where a lattice point is on the terrain, in its own units; false where the terrain is not.
    const auto placeOf = [&](int64_t latticeX, int64_t latticeZ, float& localX, float& localZ) {
        const glm::vec3 delta(bounds.origin.x + static_cast<float>(latticeX) * step - origin.x, 0.0f,
                              bounds.origin.z + static_cast<float>(latticeZ) * step - origin.z);
        localX = glm::dot(delta, axes[0]) / scale;
        localZ = glm::dot(delta, axes[2]) / scale;
        // Written so that a NaN is off the terrain.
        if (!(localX >= localMinX - kEdgeSlack && localX <= localMaxX + kEdgeSlack)) return false;
        if (!(localZ >= localMinZ - kEdgeSlack && localZ <= localMaxZ + kEdgeSlack)) return false;
        localX = std::clamp(localX, localMinX, localMaxX);
        localZ = std::clamp(localZ, localMinZ, localMaxZ);
        return true;
    };

    // The height of one lattice point in whole millimetres, or nothing where the terrain is not.
    const auto sample = [&](int64_t latticeX, int64_t latticeZ, int64_t& outMm) {
        float localX = 0.0f;
        float localZ = 0.0f;
        float height = 0.0f;
        return placeOf(latticeX, latticeZ, localX, localZ) && field.HeightAt(localX, localZ, height) &&
               millimetresOf(localX, height, localZ, outMm);
    };

    const uint32_t points = squares + 1;
    std::vector<int64_t> heightsMm(static_cast<size_t>(points) * points);
    std::vector<uint8_t> present(heightsMm.size());
    const int64_t waterMm = options.waterLevelMm;

    // Whether one triangle, by the lattice indices of its corners (the first at the right angle), stops a walker: a corner under
    // water, or a face too steep. A triangle not wholly on the terrain stops nobody.
    const auto stops = [&](size_t corner, size_t alongX, size_t alongZ) {
        if (!present[corner] || !present[alongX] || !present[alongZ]) return false;
        if (heightsMm[corner] < waterMm || heightsMm[alongX] < waterMm || heightsMm[alongZ] < waterMm) return true;
        return steeperThan(heightsMm[alongX] - heightsMm[corner], heightsMm[alongZ] - heightsMm[corner], runMm,
                           options.slopeLimitThousandths);
    };

    // A cell wholly on the terrain, when the caller leaves the sampling to us: the terrain's own triangles that share some of it,
    // as the solver cuts them. No lattice lines up with them for every offset and turn, so none is used. False in `whole` when the
    // cell is not wholly on the terrain.
    const uint64_t terrainRunMm = static_cast<uint64_t>(std::clamp(
        std::floor(static_cast<double>(scale) * Heightfield::kCellSize * 1000.0 + 0.5), 1.0, static_cast<double>(kMaxHeightMm)));
    const double cellSide = std::min(1.0, static_cast<double>(bounds.cellSize) / (static_cast<double>(scale) * Heightfield::kCellSize));
    const double touching = kTouchingArea * cellSide * cellSide;
    const auto trianglesStop = [&](uint32_t x, uint32_t y, bool& whole) {
        glm::dvec2 quad[4];
        glm::vec3 low3(std::numeric_limits<float>::max());
        glm::vec3 high3(std::numeric_limits<float>::lowest());
        // Round the cell: the corners in lattice steps of a whole cell.
        constexpr int kRound[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
        for (int i = 0; i < 4; ++i) {
            float localX = 0.0f;
            float localZ = 0.0f;
            whole = placeOf((static_cast<int64_t>(x) + kRound[i][0]) * squares, (static_cast<int64_t>(y) + kRound[i][1]) * squares,
                            localX, localZ);
            if (!whole) return false;
            quad[i] = glm::dvec2(localX, localZ);
            low3 = glm::min(low3, glm::vec3(localX, 0.0f, localZ));
            high3 = glm::max(high3, glm::vec3(localX, 0.0f, localZ));
        }
        // The box is drawn in by less than a touching strip is wide, so that a cell on the terrain's own lines looks at no
        // neighbour.
        const float inset = static_cast<float>(touching);
        bool stop = false;
        field.ForEachTriangle(low3 + glm::vec3(inset), high3 - glm::vec3(inset), [&](const glm::vec3* corners, uint32_t, uint32_t,
                                                                                  int which) {
            if (stop) return;
            // The corner at the right angle and the ones a leg away along x and along z (Heightfield's (TL, BL, TR), (TR, BL, BR)).
            const glm::vec3& corner = corners[which == 0 ? 0 : 2];
            const glm::vec3& alongX = corners[which == 0 ? 2 : 1];
            const glm::vec3& alongZ = corners[which == 0 ? 1 : 0];
            int64_t cornerMm = 0;
            int64_t xMm = 0;
            int64_t zMm = 0;
            if (!millimetresOf(corner.x, corner.y, corner.z, cornerMm) || !millimetresOf(alongX.x, alongX.y, alongX.z, xMm) ||
                !millimetresOf(alongZ.x, alongZ.y, alongZ.z, zMm)) {
                return;
            }
            // Most triangles could stop nobody anywhere, and are not clipped.
            const bool steep = steeperThan(xMm - cornerMm, zMm - cornerMm, terrainRunMm, options.slopeLimitThousandths);
            if (!steep && std::min({ cornerMm, xMm, zMm }) >= waterMm) return;

            const glm::dvec2 triangle[3] = { { corner.x, corner.z }, { alongX.x, alongX.z }, { alongZ.x, alongZ.z } };
            glm::dvec2 shared[8];
            const int count = clipToQuad(triangle, quad, shared);
            if (count < 3 || areaOf(shared, count) <= touching) return;
            stop = steep;
            // The lowest ground the cell shares with a triangle that reaches the water is at a corner of what they share.
            for (int i = 0; i < count && !stop; ++i) {
                const double u = (shared[i].x - corner.x) / (static_cast<double>(alongX.x) - corner.x);
                const double v = (shared[i].y - corner.z) / (static_cast<double>(alongZ.z) - corner.z);
                const double height = static_cast<double>(cornerMm) + u * static_cast<double>(xMm - cornerMm) +
                                      v * static_cast<double>(zMm - cornerMm);
                stop = std::floor(height + 0.5) < static_cast<double>(waterMm);
            }
        });
        return stop;
    };

    uint32_t blocked = 0;
    for (uint32_t y = minY; y <= maxY; ++y) {
        for (uint32_t x = minX; x <= maxX; ++x) {
            if (grid.Blocked(x, y)) continue;
            if (options.samplesPerCell == 0) {
                bool whole = false;
                const bool stop = trianglesStop(x, y, whole);
                if (whole) {
                    if (!stop) continue;
                    grid.SetCost(x, y, NavGrid::kBlocked);
                    ++blocked;
                    continue;
                }
            }
            for (uint32_t b = 0; b < points; ++b) {
                for (uint32_t a = 0; a < points; ++a) {
                    const size_t i = static_cast<size_t>(b) * points + a;
                    heightsMm[i] = 0;
                    present[i] = sample(static_cast<int64_t>(x) * squares + a, static_cast<int64_t>(y) * squares + b,
                                        heightsMm[i]);
                }
            }
            bool stop = false;
            for (uint32_t b = 0; b < squares && !stop; ++b) {
                for (uint32_t a = 0; a < squares && !stop; ++a) {
                    const size_t topLeft = static_cast<size_t>(b) * points + a;
                    const size_t topRight = topLeft + 1;
                    const size_t bottomLeft = topLeft + points;
                    const size_t bottomRight = bottomLeft + 1;
                    // The two triangles of the square, cut as the terrain cuts its cells (TL BL TR and TR BL BR); the second's
                    // right angle is the bottom right, its legs running back, which changes only the signs of the rises.
                    stop = stops(topLeft, topRight, bottomLeft) || stops(bottomRight, bottomLeft, topRight);
                }
            }
            if (!stop) continue;
            grid.SetCost(x, y, NavGrid::kBlocked);
            ++blocked;
        }
    }
    return blocked;
}

uint32_t NavSystem::StampHeightfields(entt::registry& registry, const NavBounds& bounds, NavGrid& grid,
                                      const NavTerrainOptions& options) {
    const bool filterLayers = options.layerMask != CollisionLayer::kAll;
    const bool anyInactive = Activation::Any(registry);
    HeightfieldCache& cache = HeightfieldCache::For(registry);
    uint32_t blocked = 0;
    for (auto [entity, world, terrain] :
         registry.view<const WorldTransformComponent, const HeightfieldColliderComponent>().each()) {
        if (terrain.isTrigger) continue;
        if (filterLayers && (terrain.layer & options.layerMask) == 0u) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        // The solver collides such an entity as the box, capsule or sphere it also has.
        if (registry.any_of<BoxColliderComponent, CapsuleColliderComponent, SphereColliderComponent>(entity)) continue;
        // Read, not Get: a reader keeps nothing, and the grid is used before the next is asked for.
        const Heightfield* field = cache.Read(terrain);
        if (!field) continue;
        blocked += StampHeightfield(bounds, *field, world.matrix, grid, options);
    }
    return blocked;
}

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
