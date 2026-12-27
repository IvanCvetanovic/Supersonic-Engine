// The query layer of PhysicsSystem: Raycast, RaycastAll, the overlaps, the point query and IsGrounded.
//
// These used to sit at the end of PhysicsSystem.cpp, which is the solver. They are a different job - they
// READ the world and never move a thing in it - and S3 made them a good deal bigger, so they have a file of
// their own. Nothing here is shared with the solver but the narrowphase functions (CollisionSAT,
// CollisionHull, Heightfield), which is the point: a query that asks "do these touch?" asks it of the very
// function that decides whether the solver makes a contact.
//
// THE ONE PLACE THE TWO COULD DRIFT is where a collider is placed in the world. The solver's gather
// (PhysicsSystem.cpp, `collect` and the hull and terrain loops of Update) builds a body's centre, its
// frame, its scaled extents, a capsule's segment and a hull's basis and origin; `place` below repeats that
// arithmetic, expression for expression, because an edit to the solver's gather risks the pinned state hash
// (tests/test_determinism.cpp's kCanonical) and a shared function would be exactly that edit. The
// differential test in tests/test_queries.cpp holds the two to the same answer about what touches.
//
// ORDER. A walk visits colliders in the solver's gather order: boxes, capsules, spheres, hulls, terrain, tile maps.
// An entity with several colliders is visited once, as the first of Box, Capsule, Sphere, Heightfield, Hull, TileGrid -
// the hull loop skips an entity that has any of the others, the heightfield loop skips only a Box, a
// Capsule or a Sphere, so an entity with a hull AND a terrain is the terrain, and the tile loop (S35) skips an
// entity that has any collider of the rest, so a map is a map only when nothing else on its entity is solid. Every result that is a
// list is in that order (the overlaps), or sorted by distance with the gather index as the tie-break
// (RaycastAll), so it is the same on every machine and library for a given registry history.
//
// QUERIES ARE NOT THREAD-SAFE. A walk writes the placement memo into registry.ctx() and fills the hull and
// terrain caches, so two calls on one registry from two threads race. forEachShape also Trims the terrain cache
// before its terrain loop (a Trim invalidates every pointer the cache has handed out), so it must never
// be NESTED: a visit callback that calls another query would free a grid the outer walk still holds. A
// caller that wants a placed-shape test inside a walk (a shape cast, S3's X1) calls overlapAgainstPlaced.

#include "core/PhysicsSystem.hpp"

#include "core/Activation.hpp"
#include "core/BoundsGrid.hpp"
#include "core/CollisionHull.hpp"
#include "core/CollisionSAT.hpp"
#include "core/CompoundCollider.hpp"
#include "core/Components.hpp"
#include "core/ConvexDecomposition.hpp"
#include "core/CanonicalOrder.hpp"
#include "core/ConvexHullCache.hpp"
#include "core/FloatOrdering.hpp"
#include "core/Heightfield.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/MeshColliderCache.hpp"
#include "core/MeshContacts.hpp"
#include "core/PhysicsQueryIndex.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/RagdollSystem.hpp"
#include "core/RayGeometry.hpp"
#include "core/ShapeSweep.hpp"
#include "core/TileGrid.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <type_traits>

namespace Supersonic {

// This header does not include Components.hpp (it includes only <vector>, EnTT and GLM), so the number its
// filter defaults to is written there and held here.
static_assert(kQueryAllLayers == CollisionLayer::kAll, "QueryFilter's default mask is CollisionLayer::kAll");

namespace {

// ---- Copies of the solver's two placement helpers (PhysicsSystem.cpp, anonymous namespace) -------------

// Parent's world matrix, or identity. Read from the cache TransformSystem fills once per frame.
glm::mat4 parentWorldMatrix(const entt::registry& registry, entt::entity entity) {
    const auto* hierarchy = registry.try_get<HierarchyComponent>(entity);
    if (!hierarchy || hierarchy->parent == entt::null) return glm::mat4(1.0f);
    if (!registry.valid(hierarchy->parent)) return glm::mat4(1.0f);

    if (const auto* world = registry.try_get<WorldTransformComponent>(hierarchy->parent)) {
        return world->matrix;
    }
    return glm::mat4(1.0f);
}

// Axis-aligned world bounds of a local box under a transform: the centre through the matrix, the extent
// through its absolute basis. Conservative for rotation, which is what a broadphase bound wants.
void worldBounds(const glm::mat4& transform, const glm::vec3& localHalfExtent,
                 glm::vec3& outCentre, glm::vec3& outHalfExtent) {
    outCentre = glm::vec3(transform[3]);

    const glm::mat3 basis(transform);
    outHalfExtent = glm::vec3(
        std::abs(basis[0].x) * localHalfExtent.x + std::abs(basis[1].x) * localHalfExtent.y + std::abs(basis[2].x) * localHalfExtent.z,
        std::abs(basis[0].y) * localHalfExtent.x + std::abs(basis[1].y) * localHalfExtent.y + std::abs(basis[2].y) * localHalfExtent.z,
        std::abs(basis[0].z) * localHalfExtent.x + std::abs(basis[1].z) * localHalfExtent.y + std::abs(basis[2].z) * localHalfExtent.z);
}

bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool finite(const glm::mat3& m) { return finite(m[0]) && finite(m[1]) && finite(m[2]); }

// ---- The OLD query bodies, kept for QueryFilter::approximateShapes -------------------------------------
//
// Moved here unchanged from PhysicsSystem.cpp. They test a box as its world AABB, a capsule and a hull as the
// box that holds them, and a sphere with the far root when the origin is inside it; a tie goes to the LATER
// collider; a NaN collider is hit at distance 0. A game that holds goldens made with them keeps them while
// it moves, one call at a time.

// Slab test against a world-space AABB. Returns the entry distance, which is
// what a ray hit means - the exit is behind the surface.
bool rayHitsAabb(const glm::vec3& origin, const glm::vec3& direction,
                 const glm::vec3& boxMin, const glm::vec3& boxMax,
                 float maxDistance, float& outDistance, glm::vec3& outNormal) {
    float tMin = 0.0f;
    float tMax = maxDistance;
    int entryAxis = 0;
    float entrySign = 1.0f;

    for (int axis = 0; axis < 3; ++axis) {
        // A ray parallel to a slab either misses entirely or is unconstrained
        // by it; dividing would produce an infinity that poisons the compare.
        if (std::fabs(direction[axis]) < 1e-8f) {
            if (origin[axis] < boxMin[axis] || origin[axis] > boxMax[axis]) return false;
            continue;
        }

        const float inverse = 1.0f / direction[axis];
        float near = (boxMin[axis] - origin[axis]) * inverse;
        float far = (boxMax[axis] - origin[axis]) * inverse;
        float sign = -1.0f;
        if (near > far) { std::swap(near, far); sign = 1.0f; }

        if (near > tMin) {
            tMin = near;
            entryAxis = axis;
            entrySign = sign;
        }
        tMax = std::min(tMax, far);
        if (tMin > tMax) return false;
    }

    outDistance = tMin;
    outNormal = glm::vec3(0.0f);
    outNormal[entryAxis] = entrySign;
    return true;
}

bool rayHitsSphere(const glm::vec3& origin, const glm::vec3& direction,
                   const glm::vec3& centre, float radius,
                   float maxDistance, float& outDistance, glm::vec3& outNormal) {
    const glm::vec3 toCentre = centre - origin;
    const float projection = glm::dot(toCentre, direction);
    const float distanceSquared = glm::dot(toCentre, toCentre) - projection * projection;
    const float radiusSquared = radius * radius;
    if (distanceSquared > radiusSquared) return false;

    const float half = std::sqrt(radiusSquared - distanceSquared);
    float distance = projection - half;
    // Origin inside the sphere: the near root is behind us, so use the far one.
    if (distance < 0.0f) distance = projection + half;
    if (distance < 0.0f || distance > maxDistance) return false;

    outDistance = distance;
    const glm::vec3 point = origin + direction * distance;
    const glm::vec3 offset = point - centre;
    const float length = glm::length(offset);
    outNormal = length > 1e-6f ? offset / length : glm::vec3(0.0f, 1.0f, 0.0f);
    return true;
}

// ---- A collider, placed ---------------------------------------------------------------------------------

// The world-space shape of one collider, shared by every query.
struct QueryShape {
    // This was a bool called isSphere, which was fine while there were two answers. Terrain is a third and
    // cannot be either: its bounding box is the box the hills fit inside, and answering a query with that
    // would report solid ground for anything anywhere above the landscape. Capsule and Hull are S3's: the old
    // queries answered both as a Box, and the legacy bodies below still do. The first three keep their numbers
    // because the memo keys on them.
    enum class Kind { Box, Sphere, Heightfield, Capsule, Hull, TileGrid, Mesh };

    entt::entity entity{entt::null};
    Kind kind{Kind::Box};
    bool isTrigger{false};

    // The legacy outputs. centre is the collider's centre in the world (a hull's is the middle of its bounds);
    // halfExtent is the world AABB of the shape, or of the BOX that holds a capsule or a hull, which makes it
    // a superset of every kind's shape and what the overlaps pre-reject on; radius is a sphere's, from the scale.
    glm::vec3 centre{0.0f};
    glm::vec3 halfExtent{0.5f};
    float radius{0.5f};

    // A bound on the EXACT shape, as the half extent of its world AABB about `centre`: what the rays and the overlaps
    // reject on, for every kind but terrain (whose surface is not inside the world box of its matrix when the scale is
    // uneven). It is not halfExtent for a capsule - the box that holds a capsule is shorter than the capsule
    // when the height is under twice the radius, and then it is not a superset of the shape.
    glm::vec3 bounds{0.5f};

    // The EXACT outputs, from the solver's own arithmetic. For a box: the frame (axes: unit, orthonormal columns)
    // and the half extents along it, scale included. For a capsule: the same frame, `radius` (the capsule's own,
    // which the legacy body never reads for a Box) and the half length of the straight section along axes[1].
    // False for a placement the exact path cannot see: one with a non-finite number in it, or a box with a negative
    // size or a sphere or capsule with a negative radius (not a solid: a ray, a point and a probe of any size agree it is empty).
    glm::mat3 axes{1.0f};
    glm::vec3 localHalfExtent{0.5f};
    float halfSegment{0.0f};
    bool placeable{true};

    // A hull: its decomposition (fetched on every visit, never memoised: a pointer into the cache is good until
    // the next Trim, which only the solver's gather calls for hulls), the basis that carries rotation AND scale,
    // its inverse transpose, where the hull's own origin lands in the world, and whether the basis can be
    // inverted (the solver skips a hull whose basis it cannot).
    const ConvexDecomposition* hull{nullptr};
    glm::mat3 hullBasis{1.0f};
    glm::mat3 hullNormalBasis{1.0f};
    glm::vec3 hullOrigin{0.0f};
    bool hullUsable{false};

    // Terrain and tile maps: the grid, and the frame a query has to be taken into. A tile map (S35) has the map and its collider in place of the heightfield,
    // and the same frame: the entity's unit axes and its largest axis scale, so that a cell is a unit square.
    const Heightfield* field{nullptr};
    glm::vec3 fieldOrigin{0.0f};
    glm::mat3 fieldAxes{1.0f};
    float fieldScale{1.0f};
    const TilemapComponent* tiles{nullptr};
    const TilemapColliderComponent* tileCollider{nullptr};

    // A triangle mesh (HP11), placed by the walk for the length of this visit. It is a surface: nothing is inside it.
    const MeshCollision::Placed* mesh{nullptr};
    // What the collider says the asset's materials are made of (HP14).
    const std::vector<MeshSurface>* meshSurfaces{nullptr};

    // A part of a compound collider (HP12): its index, and its own surface id (0 takes the entity's). kNoPart for every other collider.
    uint32_t part{kNoPart};
    SurfaceId surface{kDefaultSurface};
};

// Everything the placement of a Box, Sphere, Capsule or Hull produces: what a memo slot holds.
struct Placed {
    glm::vec3 centre{0.0f};
    glm::vec3 halfExtent{0.0f};
    glm::vec3 bounds{0.0f};
    float radius{0.0f};
    glm::mat3 axes{1.0f};
    glm::vec3 localHalfExtent{0.0f};
    float halfSegment{0.0f};
    glm::mat3 hullBasis{1.0f};
    glm::mat3 hullNormalBasis{1.0f};
    glm::vec3 hullOrigin{0.0f};
    bool hullUsable{false};
    bool placeable{false};
};

// The surface a result reports: a compound part's own where it has one, else the entity's.
SurfaceId surfaceOfShape(const entt::registry& registry, const QueryShape& shape) {
    return shape.surface != kDefaultSurface ? shape.surface : PhysicsSystem::SurfaceOf(registry, shape.entity);
}

// The surface of the triangle of a mesh collider a query met (HP14): what the collider says the asset's material of that triangle is made of, else `fallback`, which is the entity's. Every
// other shape is `fallback`.
SurfaceId surfaceOfTriangle(const QueryShape& shape, uint32_t triangle, SurfaceId fallback) {
    if (shape.meshSurfaces == nullptr || shape.meshSurfaces->empty() || shape.mesh == nullptr || shape.mesh->mesh == nullptr) return fallback;
    const std::string& name = shape.mesh->mesh->material(triangle);
    if (name.empty()) return fallback;
    for (const MeshSurface& entry : *shape.meshSurfaces) {
        if (entry.name == name) return entry.surface;
    }
    return fallback;
}

// The placement, every output at once, so a slot first filled by an old-shape query is complete for an
// exact one. `localHalfExtent` and `localCenter` are what the collector hands over, as the legacy walk
// did: a box's size / 2, a capsule's (radius, height / 2, radius), a sphere's radius three times, a hull's
// (bounds max - bounds min) / 2 with the bounds' middle as the centre.
//
// Each expression is the solver's, in the solver's order (PhysicsSystem.cpp):
//   axes, scaled extents                : `collect`'s loop over the world matrix's columns
//   capsule radius / halfSegment        : `collect`, the Shape::Capsule branch
//   centre                              : worldBounds, then `body.centre += world * (localCenter, 0)`
//   hull basis, origin, normal basis    : the hull loop's `mat3(world)` and `centre - basis * wholeCentroid`,
//                                         and MakeInstance's `transpose(inverse(basis))` with its 1e-12 test
Placed place(QueryShape::Kind kind, const glm::vec3& localHalfExtent, const glm::vec3& localCenter,
             const glm::mat4& world) {
    Placed placed;
    worldBounds(world, localHalfExtent, placed.centre, placed.halfExtent);
    // What the overlaps reject on: the world AABB of the shape. Right as it stands for a box (the world AABB of the oriented box) and for a
    // hull (of the box that holds it); a sphere and a capsule set their own below.
    placed.bounds = placed.halfExtent;

    // The box's own frame. The columns of the world matrix carry rotation AND scale, so the length of each is
    // that axis's scale, and it comes out into the half extent or a scaled crate would be queried at its
    // unscaled size.
    for (int axis = 0; axis < 3; ++axis) {
        const glm::vec3 column = glm::vec3(world[axis]);
        const float length = glm::length(column);
        placed.axes[axis] = length > 1e-6f ? column / length : glm::vec3(axis == 0, axis == 1, axis == 2);
        placed.localHalfExtent[axis] = localHalfExtent[axis] * length;
    }

    // A hull's centre always takes the offset (the solver's loop adds it unconditionally); the others only
    // when there is one, as the legacy walk did, so a collider with no offset keeps its centre's exact bits.
    if (kind == QueryShape::Kind::Hull || localCenter != glm::vec3(0.0f)) {
        placed.centre += glm::vec3(world * glm::vec4(localCenter, 0.0f));
    }

    switch (kind) {
    case QueryShape::Kind::Sphere: {
        // From the SCALE, the third and last place that had to be told: a sphere's rotation-dependence is not
        // conservatism, it is the same object being a different size depending on which way it is facing.
        const glm::mat3 basis(world);
        const float scale = std::max({glm::length(basis[0]), glm::length(basis[1]), glm::length(basis[2])});
        placed.radius = localHalfExtent.x * scale;
        placed.halfExtent = glm::vec3(placed.radius);
        // NOT the box of the unscaled radius pushed through the world matrix, which is what `bounds` held until here: under an uneven scale
        // (1, 3, 2) that is 0.5 across on x for a sphere that is 1.5 across, and a probe touching it from the side was rejected.
        placed.bounds = glm::vec3(placed.radius);
        break;
    }
    case QueryShape::Kind::Capsule: {
        // localHalfExtent arrives as (radius, height / 2, radius) and is already through the per-axis scale:
        // a capsule has one radius, so the two lateral scales collapse to the larger, and one shorter than
        // twice its radius is a sphere (a segment of no length).
        placed.radius = std::max(placed.localHalfExtent.x, placed.localHalfExtent.z);
        const float halfHeight = std::max(placed.localHalfExtent.y, placed.radius);
        placed.halfSegment = std::max(halfHeight - placed.radius, 0.0f);
        // The exact bound of a capsule: the two end spheres, swept along the axis (the solver's own).
        placed.bounds = glm::abs(placed.axes[1]) * placed.halfSegment + glm::vec3(placed.radius);
        break;
    }
    case QueryShape::Kind::Hull: {
        placed.hullBasis = glm::mat3(world);
        // The whole decomposition's middle is where the hull-local origin must be measured from: every piece
        // shares one origin, so subtracting each piece's own centroid would stack them on top of each other.
        placed.hullOrigin = glm::vec3(placed.centre) - placed.hullBasis * localCenter;
        // CollisionHull::MakeInstance's own test: a basis flattened to nothing on some axis has no outside. And one whose determinant
        // overflows a float (a scale of 1e13 on every axis): its inverse underflows to nothing, and a hull no query can take a ray or a
        // point into is not there, which is what the solver's NaN would have made of it.
        const float determinant = glm::determinant(placed.hullBasis);
        placed.hullUsable = std::isfinite(determinant) && !(std::fabs(determinant) < 1.0e-12f);
        if (placed.hullUsable) placed.hullNormalBasis = glm::transpose(glm::inverse(placed.hullBasis));
        break;
    }
    default: break;
    }

    // Finite in everything the exact tests read. A NaN transform makes every comparison false, which the old
    // slab test read as a hit at distance 0 and the solver's broadphase reads as overlapping nothing; the exact
    // path follows the solver and does not see the collider. A negative extent is no solid either: RayObb and RayCapsule
    // refuse it, and the narrowphase would add it to the other shape's reach (a probe big enough found a box of size -2
    // that every ray, point and small probe agreed was not there), so the exact path does not see it.
    const bool negative = kind == QueryShape::Kind::Box ? (placed.localHalfExtent.x < 0.0f || placed.localHalfExtent.y < 0.0f ||
                                                          placed.localHalfExtent.z < 0.0f)
                                                       : ((kind == QueryShape::Kind::Sphere || kind == QueryShape::Kind::Capsule) &&
                                                          placed.radius < 0.0f);
    placed.placeable = !negative && finite(placed.centre) && finite(placed.halfExtent) && finite(placed.bounds) && std::isfinite(placed.radius) &&
                    finite(placed.axes) && finite(placed.localHalfExtent) && std::isfinite(placed.halfSegment) &&
                    (kind != QueryShape::Kind::Hull ||
                     (finite(placed.hullBasis) && finite(placed.hullNormalBasis) && finite(placed.hullOrigin)));
    return placed;
}

// What each collider's world-space shape was last computed FROM, and what it came to, so a query that finds
// the same inputs skips the work.
//
// Placing a shape is three DetMath sincos and a 4x4 product, and every query placed every collider again: a
// scene of three hundred colliders and two hundred and fifty queries a tick was seventy-five thousand
// placements a tick, nearly all of them of a body that had not moved since the query before. Keyed on
// EVERYTHING the placement reads - the collider's kind and extents, the transform's three triples, and the
// parent's world matrix as parentWorldMatrix hands it over - and compared byte for byte, so a slot is reused
// only when recomputing would give the same bits; a script that moves a transform between two queries, or
// edits a collider's size, misses and recomputes, which is what a cache keyed on the tick could not promise.
// Indexed by entity index, with the owner's handle checked, so a recycled index is a miss rather than
// somebody else's shape. Lives in the registry's context beside the hull and terrain caches, and like them is
// never part of the state hash: it holds nothing a tick could not recompute.
//
// S3 added OUTPUTS to the slot (the frame, the extents, a capsule's segment, a hull's basis and origin), not
// inputs: a hit or a miss is decided by exactly what it was, and every miss fills every output.
struct QueryShapeMemo {
    struct Inputs {
        uint32_t kind{0};
        glm::vec3 localHalfExtent{0.0f};
        glm::vec3 localCenter{0.0f};
        glm::vec3 position{0.0f};
        glm::vec3 rotation{0.0f};
        glm::vec3 scale{0.0f};
        glm::mat4 parentWorld{0.0f};
    };
    // Every member is four-byte aligned and the sizes add up, so there is no
    // padding for a byte compare to read garbage from.
    static_assert(sizeof(Inputs) == sizeof(uint32_t) + 5 * sizeof(glm::vec3) + sizeof(glm::mat4),
                  "QueryShapeMemo::Inputs must have no padding: it is compared with memcmp");

    struct Slot {
        entt::entity owner{entt::null};
        Inputs inputs;
        Placed placed;
    };
    std::vector<Slot> slots;

    Slot& SlotFor(entt::entity entity) {
        const auto index = static_cast<size_t>(entt::to_entity(entity));
        if (index >= slots.size()) slots.resize(index + 1);
        return slots[index];
    }

    static QueryShapeMemo& For(entt::registry& registry) {
        if (auto* existing = registry.ctx().find<QueryShapeMemo>()) return *existing;
        return registry.ctx().emplace<QueryShapeMemo>();
    }
};

// A ray against terrain, marched over the grid's cells in its own space.
//
// The alternative - the bounding box, which is what a box collider gets here and is right for it - is not an
// approximation of a landscape, it is the sky above it. PhysicsSystem::IsGrounded fires a ray downwards, so a
// bounding-box answer is a character reporting that it is standing on the ground while it falls past a mountain.
bool rayHitsHeightfield(const QueryShape& shape, const glm::vec3& origin, const glm::vec3& ray,
                        float maxDistance, float& outDistance, glm::vec3& outNormal) {
    if (!shape.field || maxDistance <= 0.0f) return false;

    const glm::mat3 intoField = glm::transpose(shape.fieldAxes);
    const float inverseScale = 1.0f / shape.fieldScale;

    const glm::vec3 localOrigin = intoField * (origin - shape.fieldOrigin) * inverseScale;
    // Rotation only, so the direction stays unit length and what comes back is
    // a distance in the grid's units.
    const glm::vec3 localRay = intoField * ray;

    float localDistance = 0.0f;
    glm::vec3 localNormal(0.0f, 1.0f, 0.0f);
    if (!shape.field->Raycast(localOrigin, localRay, maxDistance * inverseScale,
                              localDistance, localNormal)) {
        return false;
    }

    outDistance = localDistance * shape.fieldScale;
    outNormal = shape.fieldAxes * localNormal;
    return true;
}

// A ray against a tile map, in the map's own space (core/TileGrid.hpp): the cells are walked in the order the ray crosses them and tested exactly, so a ray over a
// gap falls through it, a ray along a floor meets the cell that ends it, and a slope is hit at its hypotenuse. A ray that begins inside a solid cell is at distance 0.
bool rayHitsTileGrid(const QueryShape& shape, const glm::vec3& origin, const glm::vec3& ray, float maxDistance, float& outDistance, glm::vec3& outNormal,
                     bool* outStartsInside) {
    if (!shape.tiles || !shape.tileCollider) return false;
    const glm::mat3 intoField = glm::transpose(shape.fieldAxes);
    const float inverseScale = 1.0f / shape.fieldScale;
    const glm::vec3 localOrigin = intoField * (origin - shape.fieldOrigin) * inverseScale;
    const glm::vec3 localRay = intoField * ray;
    float localDistance = 0.0f;
    glm::vec3 localNormal(0.0f, 1.0f, 0.0f);
    if (!TileGrid::Raycast(*shape.tiles, *shape.tileCollider, localOrigin, localRay, maxDistance * inverseScale, localDistance, localNormal, outStartsInside)) return false;
    outDistance = localDistance * shape.fieldScale;
    outNormal = shape.fieldAxes * localNormal;
    return true;
}

// One collider kind of one entity, placed and handed to `visit` as a QueryShape - once `wanted(entity, isTrigger, layer, collidesWith)` has said so, which is
// where a query's ignore, trigger and layer filters go: BEFORE the matrix work rather than after it. Each emitter applies the gather's precedence and the walk's
// checks itself, so the walk (forEachShape) and the index (core/PhysicsQueryIndex.hpp) hand out the same shape for the same collider by the same code. An
// entity that no longer has the collider is nothing.
//
// It used to build the whole list for every call, so a script's IsGrounded was one allocation and one
// placement per collider in the scene, per query, per tick, most of them for shapes the query then skipped and
// the rest for shapes nothing had moved. Same order, same shapes: a query that keeps its nearest hit as it
// goes sees exactly the sequence it saw, and the cache lookups a hull and a terrain make on the way are made
// as they were.
template <typename Wanted, typename Visit>
struct ShapeEmitter {
    ShapeEmitter(entt::registry& world, Wanted& wantedFilter, Visit& visitor)
        : registry(world), wanted(wantedFilter), visit(visitor), memo(QueryShapeMemo::For(world)), anyInactive(Activation::Any(world)) {}

    entt::registry& registry;
    Wanted& wanted;
    Visit& visit;
    QueryShapeMemo& memo;
    // An inactive collider is not in the world, so a ray, an overlap, a point query, a shape cast and a grounding check do not see it
    // (card S5). It is read ONCE for the whole walk, so a world that switches nothing off pays one branch here, and the test is made
    // before anything a switched-off collider would cost: a hull's cache entry is not built for it and a terrain's grid is not fetched.
    bool anyInactive;

    bool Inactive(entt::entity entity) const { return anyInactive && !Activation::IsActive(registry, entity); }

    void Collect(entt::entity entity, QueryShape::Kind kind, const glm::vec3& localHalfExtent, bool isTrigger, const glm::vec3& localCenter,
                 uint32_t layer, uint32_t collidesWith, const ConvexDecomposition* hull) {
        if (Inactive(entity)) return;
        if (!wanted(entity, isTrigger, layer, collidesWith)) return;
        const auto* transform = registry.try_get<TransformComponent>(entity);
        if (!transform) return;

        QueryShape shape;
        shape.entity = entity;
        shape.kind = kind;
        shape.isTrigger = isTrigger;
        shape.hull = hull;

        const glm::mat4 parentWorld = parentWorldMatrix(registry, entity);

        QueryShapeMemo::Inputs inputs;
        inputs.kind = static_cast<uint32_t>(kind);
        inputs.localHalfExtent = localHalfExtent;
        inputs.localCenter = localCenter;
        inputs.position = transform->position;
        inputs.rotation = transform->rotation;
        inputs.scale = transform->scale;
        inputs.parentWorld = parentWorld;

        QueryShapeMemo::Slot& slot = memo.SlotFor(entity);
        if (!(slot.owner == entity && std::memcmp(&slot.inputs, &inputs, sizeof(inputs)) == 0)) {
            slot.placed = place(kind, localHalfExtent, localCenter, parentWorld * transform->getModelMatrix());
            slot.owner = entity;
            slot.inputs = inputs;
        }

        const Placed& placed = slot.placed;
        shape.centre = placed.centre;
        shape.halfExtent = placed.halfExtent;
        shape.bounds = placed.bounds;
        shape.radius = placed.radius;
        shape.axes = placed.axes;
        shape.localHalfExtent = placed.localHalfExtent;
        shape.halfSegment = placed.halfSegment;
        shape.hullBasis = placed.hullBasis;
        shape.hullNormalBasis = placed.hullNormalBasis;
        shape.hullOrigin = placed.hullOrigin;
        shape.hullUsable = placed.hullUsable;
        shape.placeable = placed.placeable;
        visit(shape);
    }

    void Box(entt::entity entity) {
        const auto* box = registry.try_get<BoxColliderComponent>(entity);
        if (!box) return;
        Collect(entity, QueryShape::Kind::Box, box->size * 0.5f, box->isTrigger, box->center, box->layer, box->collidesWith, nullptr);
    }

    void Capsule(entt::entity entity) {
        if (registry.all_of<BoxColliderComponent>(entity)) return;
        const auto* capsule = registry.try_get<CapsuleColliderComponent>(entity);
        if (!capsule) return;
        Collect(entity, QueryShape::Kind::Capsule, glm::vec3(capsule->radius, capsule->height * 0.5f, capsule->radius), capsule->isTrigger,
                capsule->center, capsule->layer, capsule->collidesWith, nullptr);
    }

    void Sphere(entt::entity entity) {
        // Matching the solver, in the same order: an entity with more than one
        // collider is gathered once, or a query would report it against itself.
        if (registry.any_of<BoxColliderComponent, CapsuleColliderComponent>(entity)) return;
        const auto* sphere = registry.try_get<SphereColliderComponent>(entity);
        if (!sphere) return;
        Collect(entity, QueryShape::Kind::Sphere, glm::vec3(sphere->radius), sphere->isTrigger, sphere->center, sphere->layer, sphere->collidesWith, nullptr);
    }

    // Hulls. They were missing from the queries altogether until the Magic Portals spike found a body at rest on
    // one that IsGrounded said was standing on nothing; a hull is solid to the narrowphase, so it is solid here.
    void Hull(entt::entity entity) {
        if (registry.any_of<BoxColliderComponent, CapsuleColliderComponent, SphereColliderComponent,
                            HeightfieldColliderComponent>(entity)) {
            return;
        }
        if (Inactive(entity)) return;
        const auto* authored = registry.try_get<ConvexHullColliderComponent>(entity);
        if (!authored) return;
        // A pointer into the cache, valid until the next Trim and fetched on EVERY visit, as it always was.
        const ConvexDecomposition* hull = ConvexHullCache::For(registry).Get(registry, entity, *authored);
        if (!hull) return;
        const glm::vec3 localMin = hull->boundsMin();
        const glm::vec3 localMax = hull->boundsMax();
        Collect(entity, QueryShape::Kind::Hull, (localMax - localMin) * 0.5f, authored->isTrigger,
                (localMin + localMax) * 0.5f, authored->layer, authored->collidesWith, hull);
    }

    void Terrain(entt::entity entity) {
        if (registry.any_of<BoxColliderComponent, CapsuleColliderComponent,
                            SphereColliderComponent>(entity)) return;
        if (Inactive(entity)) return;

        const auto* transform = registry.try_get<TransformComponent>(entity);
        const auto* terrain = registry.try_get<HeightfieldColliderComponent>(entity);
        if (!transform || !terrain) return;

        const Heightfield* field = HeightfieldCache::For(registry).Get(*terrain);
        if (!field) return;
        if (!wanted(entity, terrain->isTrigger, terrain->layer, terrain->collidesWith)) return;

        const glm::mat4 world = parentWorldMatrix(registry, entity) * transform->getModelMatrix();

        QueryShape shape;
        shape.entity = entity;
        shape.kind = QueryShape::Kind::Heightfield;
        shape.isTrigger = terrain->isTrigger;
        shape.field = field;
        shape.fieldOrigin = glm::vec3(world[3]);

        float largestScale = 0.0f;
        for (int axis = 0; axis < 3; ++axis) {
            const glm::vec3 column = glm::vec3(world[axis]);
            const float length = glm::length(column);
            shape.fieldAxes[axis] = length > 1e-6f ? column / length
                                                   : glm::vec3(axis == 0, axis == 1, axis == 2);
            largestScale = std::max(largestScale, length);
        }
        shape.fieldScale = largestScale > 1e-6f ? largestScale : 1.0f;

        // The bounds are filled in because they are what anything else reading this list - an editor gizmo, a debug
        // draw - expects to find. They are NOT what a query rejects on, for terrain: the surface a query asks about is
        // the grid at the LARGEST axis scale (`fieldScale`, uniform), while these are the world box of the true matrix, and
        // under an uneven scale (1, 3, 1) the first is far outside the second - 3683 of 4000 rays the old bodies hit were cut
        // off by it. The solver's own broadphase has that mismatch; the queries answer as they always did.
        const glm::vec3 localMin = field->LocalMin();
        const glm::vec3 localMax = field->LocalMax();
        worldBounds(world, (localMax - localMin) * 0.5f, shape.centre, shape.halfExtent);
        shape.centre += glm::vec3(world * glm::vec4((localMin + localMax) * 0.5f, 0.0f));

        shape.bounds = shape.halfExtent;
        shape.placeable = finite(shape.fieldOrigin) && finite(shape.fieldAxes) && std::isfinite(shape.fieldScale) &&
                       finite(shape.centre) && finite(shape.halfExtent);

        visit(shape);
    }

    // The bounds are the grid the narrowphase works in (the world box of the uniform-scale frame), which IS a superset of what a query asks about, so the queries may
    // reject on them, unlike terrain's.
    void Tiles(entt::entity entity) {
        if (registry.any_of<BoxColliderComponent, CapsuleColliderComponent, SphereColliderComponent, ConvexHullColliderComponent,
                            HeightfieldColliderComponent>(entity)) return;
        if (Inactive(entity)) return;

        const auto* transform = registry.try_get<TransformComponent>(entity);
        const auto* tiles = registry.try_get<TilemapComponent>(entity);
        const auto* collider = registry.try_get<TilemapColliderComponent>(entity);
        if (!transform || !tiles || !collider) return;

        if (!TileGrid::Valid(*tiles, *collider)) return;
        if (!wanted(entity, collider->isTrigger, collider->layer, collider->collidesWith)) return;

        const glm::mat4 world = parentWorldMatrix(registry, entity) * transform->getModelMatrix();

        QueryShape shape;
        shape.entity = entity;
        shape.kind = QueryShape::Kind::TileGrid;
        shape.isTrigger = collider->isTrigger;
        shape.tiles = tiles;
        shape.tileCollider = collider;
        shape.fieldOrigin = glm::vec3(world[3]);

        float largestScale = 0.0f;
        for (int axis = 0; axis < 3; ++axis) {
            const glm::vec3 column = glm::vec3(world[axis]);
            const float length = glm::length(column);
            shape.fieldAxes[axis] = length > 1e-6f ? column / length : glm::vec3(axis == 0, axis == 1, axis == 2);
            largestScale = std::max(largestScale, length);
        }
        shape.fieldScale = largestScale > 1e-6f ? largestScale : 1.0f;

        // The solver's own arithmetic (PhysicsSystem.cpp, the tile gather): the box of the grid in the uniform-scale frame.
        const glm::vec3 localMin = TileGrid::LocalMin(*tiles, *collider);
        const glm::vec3 localMax = TileGrid::LocalMax(*tiles, *collider);
        const glm::vec3 localCentre = (localMin + localMax) * 0.5f;
        const glm::vec3 localHalf = (localMax - localMin) * 0.5f * shape.fieldScale;
        shape.centre = shape.fieldOrigin + shape.fieldAxes * (localCentre * shape.fieldScale);
        shape.halfExtent = glm::abs(shape.fieldAxes[0]) * localHalf.x + glm::abs(shape.fieldAxes[1]) * localHalf.y + glm::abs(shape.fieldAxes[2]) * localHalf.z;
        shape.bounds = shape.halfExtent;
        shape.placeable = finite(shape.fieldOrigin) && finite(shape.fieldAxes) && std::isfinite(shape.fieldScale) && finite(shape.centre) && finite(shape.halfExtent);

        visit(shape);
    }

    void Mesh(entt::entity entity) {
        MeshColliderCache& cache = MeshColliderCache::For(registry);
        if (registry.any_of<BoxColliderComponent, CapsuleColliderComponent, SphereColliderComponent, ConvexHullColliderComponent,
                            HeightfieldColliderComponent, TilemapColliderComponent>(entity)) return;
        if (Inactive(entity)) return;

        const auto* transform = registry.try_get<TransformComponent>(entity);
        const auto* collider = registry.try_get<MeshColliderComponent>(entity);
        if (!transform || !collider) return;

        // Fetched before the filter, as terrain is, so that a walk that sees only some meshes does not leave the others to be trimmed.
        const TriangleMesh* triangles = cache.Get(registry, entity, *collider);
        if (!triangles) return;
        if (!wanted(entity, collider->isTrigger, collider->layer, collider->collidesWith)) return;

        const glm::mat4 world = parentWorldMatrix(registry, entity) * transform->getModelMatrix();
        MeshCollision::Placed placed;
        if (!MeshCollision::Place(*triangles, world, collider->doubleSided, placed)) return;

        QueryShape shape;
        shape.entity = entity;
        shape.kind = QueryShape::Kind::Mesh;
        shape.isTrigger = collider->isTrigger;
        shape.mesh = &placed;
        shape.meshSurfaces = &collider->surfaces;

        const glm::vec3 localMin = triangles->boundsMin();
        const glm::vec3 localMax = triangles->boundsMax();
        worldBounds(world, (localMax - localMin) * 0.5f, shape.centre, shape.halfExtent);
        shape.centre += glm::vec3(world * glm::vec4((localMin + localMax) * 0.5f, 0.0f));
        shape.bounds = shape.halfExtent;
        shape.placeable = finite(shape.centre) && finite(shape.halfExtent);

        visit(shape);
    }

    // A compound collider (HP12): one shape per part, in the order of the parts; `only` for one of them. No memo: its slot is one per entity.
    void Compound(entt::entity entity, std::size_t only = static_cast<std::size_t>(-1)) {
        const auto* compound = registry.try_get<CompoundColliderComponent>(entity);
        if (!compound || !CompoundCollider::Active(registry, entity) || Inactive(entity)) return;
        const auto* transform = registry.try_get<TransformComponent>(entity);
        if (!transform) return;

        const glm::mat4 world = parentWorldMatrix(registry, entity) * transform->getModelMatrix();
        const std::size_t count = CompoundCollider::Count(*compound);
        const std::size_t begin = only == static_cast<std::size_t>(-1) ? 0 : only;
        const std::size_t end = only == static_cast<std::size_t>(-1) ? count : std::min(only + 1, count);
        for (std::size_t i = begin; i < end; ++i) {
            const ColliderPart& part = compound->parts[i];
            if (!wanted(entity, part.isTrigger, part.layer, part.collidesWith)) continue;

            QueryShape::Kind kind = QueryShape::Kind::Box;
            glm::vec3 localHalfExtent = part.size * 0.5f;
            if (part.shape == ColliderPart::Shape::Sphere) {
                kind = QueryShape::Kind::Sphere;
                localHalfExtent = glm::vec3(part.radius);
            } else if (part.shape == ColliderPart::Shape::Capsule) {
                kind = QueryShape::Kind::Capsule;
                localHalfExtent = glm::vec3(part.radius, part.height * 0.5f, part.radius);
            }
            const Placed placed = place(kind, localHalfExtent, glm::vec3(0.0f), CompoundCollider::Place(part, world).world);

            QueryShape shape;
            shape.entity = entity;
            shape.kind = kind;
            shape.isTrigger = part.isTrigger;
            shape.part = static_cast<uint32_t>(i);
            shape.surface = part.surface;
            shape.centre = placed.centre;
            shape.halfExtent = placed.halfExtent;
            shape.bounds = placed.bounds;
            shape.radius = placed.radius;
            shape.axes = placed.axes;
            shape.localHalfExtent = placed.localHalfExtent;
            shape.halfSegment = placed.halfSegment;
            shape.placeable = placed.placeable;
            visit(shape);
        }
    }
};

// Walks every collider in the solver's gather order and hands each to the emitter of its kind.
template <typename Wanted, typename Visit>
void forEachShape(entt::registry& registry, Wanted&& wanted, Visit&& visit) {
    ShapeEmitter<std::remove_reference_t<Wanted>, std::remove_reference_t<Visit>> emit(registry, wanted, visit);
    // The walks below are the solver's gather walks, and in the same order (card HS18): the view's own, or stable ids when the scene asks, so that a tie and the
    // order of a list do not depend on how the registry came to hold what it holds.
    const bool canonical = CanonicalOrder::Physics(registry);
    const auto walk = [&](auto view) { return CanonicalOrder::Walk(registry, std::move(view), canonical); };

    for (auto entity : walk(registry.view<BoxColliderComponent>())) emit.Box(entity);
    for (auto entity : walk(registry.view<CapsuleColliderComponent>())) emit.Capsule(entity);
    for (auto entity : walk(registry.view<SphereColliderComponent>())) emit.Sphere(entity);
    for (auto entity : walk(registry.view<ConvexHullColliderComponent>())) emit.Hull(entity);

    // Terrain last, which is the order the solver gathers in.
    //
    // Same rule as the solver's gather: trimmed before the loop, because the shapes below hold pointers into
    // the cache for as long as the query runs.
    HeightfieldCache::For(registry).Trim();
    for (auto entity : walk(registry.view<HeightfieldColliderComponent>())) emit.Terrain(entity);

    // Tile maps last (S35), as the solver gathers them: an entity with any other collider is that and not a map.
    for (auto entity : walk(registry.view<TilemapColliderComponent>())) emit.Tiles(entity);

    // Triangle meshes last (HP11), as the solver gathers them.
    auto meshes = registry.view<MeshColliderComponent>();
    if (!meshes.empty()) MeshColliderCache::For(registry).Trim();
    for (auto entity : walk(meshes)) emit.Mesh(entity);

    // Compound colliders last (HP12), as the solver gathers them.
    for (auto entity : walk(registry.view<CompoundColliderComponent>())) emit.Compound(entity);
}

// ---- The legacy shape tests, as one switch ------------------------------------------------------------------

struct ShapeRay {
    bool hit{false};
    float distance{0.0f};
    glm::vec3 normal{0.0f};
    bool startsInside{false};
    // Of a mesh: the triangle that was hit.
    uint32_t triangle{TriangleMesh::kNoTriangle};
};

// The nearest triangle of a mesh, either face; a mesh has no inside to start in.
ShapeRay meshRay(const QueryShape& shape, const glm::vec3& origin, const glm::vec3& ray, float maxDistance) {
    ShapeRay out;
    uint32_t triangle = 0;
    out.hit = shape.mesh != nullptr && MeshCollision::Ray(*shape.mesh, origin, ray, maxDistance, out.distance, out.normal, triangle);
    if (out.hit) out.triangle = triangle;
    return out;
}

// The old per-shape tests: a Box, a Capsule and a Hull are the world AABB (the box that holds them, for the last
// two), a sphere is exact, terrain is the cell march. Nothing here marks an origin that is inside.
ShapeRay legacyShapeRay(const QueryShape& shape, const glm::vec3& origin, const glm::vec3& ray, float maxDistance) {
    ShapeRay out;
    switch (shape.kind) {
    case QueryShape::Kind::Sphere:
        out.hit = rayHitsSphere(origin, ray, shape.centre, shape.radius, maxDistance, out.distance, out.normal);
        break;
    case QueryShape::Kind::Heightfield:
        out.hit = rayHitsHeightfield(shape, origin, ray, maxDistance, out.distance, out.normal);
        break;
    case QueryShape::Kind::TileGrid:
        // A kind that did not exist before S35 has no old answer to keep: it is the cells, as every other query asks them.
        out.hit = rayHitsTileGrid(shape, origin, ray, maxDistance, out.distance, out.normal, &out.startsInside);
        break;
    case QueryShape::Kind::Mesh:
        // Nor did a mesh (HP11): it is its triangles, not their box.
        out = meshRay(shape, origin, ray, maxDistance);
        break;
    case QueryShape::Kind::Box:
    case QueryShape::Kind::Capsule:
    case QueryShape::Kind::Hull:
        out.hit = rayHitsAabb(origin, ray, shape.centre - shape.halfExtent,
                              shape.centre + shape.halfExtent, maxDistance, out.distance, out.normal);
        break;
    }
    return out;
}

// Whether a ray cannot reach a shape's bound. `bounds` is a superset of the shape, so a ray that never enters it never hits the shape, and the
// test is one slab pass over three axes - the cost the old queries paid for EVERY collider, now paid only to skip the exact test of the ones a ray
// is nowhere near (scene B of physics_bench, three hundred resting spheres and two hundred rays a step, was twice as slow without it). The
// bound is grown by an absolute 1e-4 so that rounding in the slab does not reject a ray the exact test would have hit (in a world a few kilometres
// across; further out a float cannot tell a graze from a miss in the exact test either), and a number that is not finite rejects nothing.
// The query index files these same corners in its grid and asks the same function (core/BoundsGrid.hpp), which is what makes it hand over every
// collider this test would let through.
constexpr float kRaySlack = 1e-4f;

bool rayMissesBounds(const QueryShape& shape, const glm::vec3& origin, const glm::vec3& ray, float maxDistance) {
    const glm::vec3 lo = shape.centre - shape.bounds - glm::vec3(kRaySlack);
    const glm::vec3 hi = shape.centre + shape.bounds + glm::vec3(kRaySlack);
    return !BoundsGrid::RayEnters(lo, hi, origin, ray, maxDistance);
}

// The exact tests. Every shape here is a solid with an inside, except terrain, which is a surface.
ShapeRay exactShapeRay(const QueryShape& shape, const glm::vec3& origin, const glm::vec3& ray, float maxDistance) {
    ShapeRay out;
    // Terrain is not pruned by its bounds (see where they are filled in): they are not a superset of its surface.
    if (shape.kind != QueryShape::Kind::Heightfield && rayMissesBounds(shape, origin, ray, maxDistance)) return out;
    RayGeometry::Hit hit;
    switch (shape.kind) {
    case QueryShape::Kind::Box:
        hit = RayGeometry::RayObb(origin, ray, maxDistance, shape.centre, shape.axes, shape.localHalfExtent);
        break;
    case QueryShape::Kind::Sphere:
        hit = RayGeometry::RayCapsule(origin, ray, maxDistance, shape.centre, shape.centre, shape.radius);
        break;
    case QueryShape::Kind::Capsule: {
        const glm::vec3 half = shape.axes[1] * shape.halfSegment;
        hit = RayGeometry::RayCapsule(origin, ray, maxDistance, shape.centre - half, shape.centre + half, shape.radius);
        break;
    }
    case QueryShape::Kind::Hull: {
        if (!shape.hull || !shape.hullUsable) return out;
        // One hit for the whole decomposition: its nearest piece. A ray that begins inside ANY piece begins
        // inside the collider (the boundaries between touching pieces are not surfaces).
        for (const ConvexHull& piece : shape.hull->pieces()) {
            CollisionHull::Instance placed;
            placed.hull = &piece;
            placed.origin = shape.hullOrigin;
            placed.basis = shape.hullBasis;
            placed.normalBasis = shape.hullNormalBasis;
            const RayGeometry::Hit pieceHit = RayGeometry::RayConvexPiece(origin, ray, maxDistance, placed);
            if (!pieceHit.hit) continue;
            if (pieceHit.startsInside) { hit = pieceHit; break; }
            if (!hit.hit || pieceHit.t < hit.t) hit = pieceHit;
        }
        break;
    }
    case QueryShape::Kind::Heightfield:
        out.hit = rayHitsHeightfield(shape, origin, ray, maxDistance, out.distance, out.normal);
        return out;
    case QueryShape::Kind::TileGrid:
        out.hit = rayHitsTileGrid(shape, origin, ray, maxDistance, out.distance, out.normal, &out.startsInside);
        return out;
    case QueryShape::Kind::Mesh:
        return meshRay(shape, origin, ray, maxDistance);
    }
    out.hit = hit.hit;
    out.distance = hit.t;
    out.normal = hit.normal;
    out.startsInside = hit.startsInside;
    return out;
}

// What +infinity is taken to be, as a range or a radius: past any distance a float world holds, and a number whose square is still a float.
constexpr float kUnbounded = 1e30f;

// What a ray's inputs have to be for there to be an answer, and the unit direction. +infinity is an unbounded ray.
bool prepareRay(const glm::vec3& origin, const glm::vec3& direction, float& maxDistance, glm::vec3& ray) {
    if (!finite(origin) || !finite(direction)) return false;
    // A NaN or a non-positive range is no range at all.
    if (!(maxDistance > 0.0f)) return false;
    if (std::isinf(maxDistance)) maxDistance = kUnbounded;

    const float length = glm::length(direction);
    // A zero-length direction has no meaning; normalising it would be a NaN that silently reports a hit at an
    // impossible distance. (A direction so large its length overflows is no direction either.)
    if (!(length >= 1e-8f) || !std::isfinite(length)) return false;
    ray = direction / length;
    return true;
}

// ---- Overlap: a probe against a placed collider -------------------------------------------------------------

// A PhysicsShape, placed: the solver's frame for it, its segment, and its world AABB.
struct Probe {
    PhysicsShape::Kind kind{PhysicsShape::Kind::Sphere};
    glm::vec3 centre{0.0f};
    glm::mat3 axes{1.0f};
    float radius{0.0f};
    float halfSegment{0.0f};
    glm::vec3 halfExtent{0.0f};
    glm::vec3 endA{0.0f};
    glm::vec3 endB{0.0f};
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
};

// The smallest half extent a box probe has: see makeProbe.
constexpr float kMinProbeHalfExtent = 1e-4f;

// False for a shape nobody can ask about: a non-finite number, a radius that is not positive, an extent below zero.
bool makeProbe(const PhysicsShape& shape, Probe& out) {
    if (!finite(shape.centre) || !finite(shape.orientation)) return false;
    out.kind = shape.kind;
    out.centre = shape.centre;
    for (int axis = 0; axis < 3; ++axis) {
        const glm::vec3 column = shape.orientation[axis];
        const float length = glm::length(column);
        out.axes[axis] = length > 1e-6f ? column / length : glm::vec3(axis == 0, axis == 1, axis == 2);
    }

    switch (shape.kind) {
    case PhysicsShape::Kind::Sphere:
        if (!(shape.radius > 0.0f) || !std::isfinite(shape.radius)) return false;
        out.radius = shape.radius;
        out.endA = out.endB = out.centre;
        out.boundsMin = out.centre - glm::vec3(out.radius);
        out.boundsMax = out.centre + glm::vec3(out.radius);
        return true;
    case PhysicsShape::Kind::Capsule: {
        if (!(shape.radius > 0.0f) || !std::isfinite(shape.radius)) return false;
        if (!(shape.height >= 0.0f) || !std::isfinite(shape.height)) return false;
        out.radius = shape.radius;
        // As the solver's capsule: a total height below twice the radius is a segment of no length.
        out.halfSegment = std::max(std::max(shape.height * 0.5f, out.radius) - out.radius, 0.0f);
        const glm::vec3 half = out.axes[1] * out.halfSegment;
        out.endA = out.centre - half;
        out.endB = out.centre + half;
        const glm::vec3 reach = glm::abs(out.axes[1]) * out.halfSegment + glm::vec3(out.radius);
        out.boundsMin = out.centre - reach;
        out.boundsMax = out.centre + reach;
        return true;
    }
    case PhysicsShape::Kind::Box: {
        if (!finite(shape.halfExtent)) return false;
        if (shape.halfExtent.x < 0.0f || shape.halfExtent.y < 0.0f || shape.halfExtent.z < 0.0f) return false;
        // At least a tenth of a millimetre on every axis: CollisionHull::MakeInstance cannot place a box whose basis determinant is under
        // 1e-12 (a plate, or a speck under 5e-5 on every axis), so such a probe found every collider but a hull. Grown the same for every
        // kind of collider, so that a probe finds what it finds whatever it is asked of.
        out.halfExtent = glm::max(shape.halfExtent, glm::vec3(kMinProbeHalfExtent));
        glm::vec3 reach(0.0f);
        for (int axis = 0; axis < 3; ++axis) reach += glm::abs(out.axes[axis]) * out.halfExtent[axis];
        out.boundsMin = out.centre - reach;
        out.boundsMax = out.centre + reach;
        return true;
    }
    }
    return false;
}

CollisionSAT::Obb obbOf(const Probe& probe) {
    CollisionSAT::Obb obb;
    obb.centre = probe.centre;
    obb.halfExtent = probe.halfExtent;
    obb.axes = probe.axes;
    return obb;
}

CollisionSAT::Obb obbOf(const QueryShape& shape) {
    CollisionSAT::Obb obb;
    obb.centre = shape.centre;
    obb.halfExtent = shape.localHalfExtent;
    obb.axes = shape.axes;
    return obb;
}

// The deepest of a manifold's points, which is what the solver calls the penetration.
float depthOf(const CollisionSAT::Manifold& manifold) {
    float deepest = manifold.points[0].penetration;
    for (int i = 1; i < manifold.pointCount; ++i) deepest = std::max(deepest, manifold.points[i].penetration);
    return std::max(deepest, 0.0f);
}

// What a sweep found, as the hit a caller is told of.
void fillHit(ShapeCastHit& out, const ShapeSweep::Result& result, uint32_t part, float length) {
    out.hit = true;
    out.part = part;
    out.fraction = result.t;
    out.distance = result.t * length;
    out.point = result.point;
    out.normal = ShapeSweep::UnitNormal(result.normal);
    out.converged = result.converged;
    out.iterations = result.iterations;
}

// ShapeCastOptions::acceptPart over a triangle mesh. A shape lies on many triangles at once, so the hook is asked inside the one sweep (and the one overlap test)
// of every triangle that could be the hit, rather than the mesh being cast again for each it refuses. The candidate is put as it would be reported.
struct MeshPartHook {
    const QueryShape* target{nullptr};
    const ShapeCastOptions* options{nullptr};
    const ShapeSweep::Caster* caster{nullptr};
    float length{0.0f};
    float tolerance{0.0f};
    uint32_t surface{0};
    std::vector<uint32_t> refused;   // by the overlap test: the sweep leaves them out

    bool Ask(ShapeCastHit& candidate) const {
        candidate.entity = target->entity;
        candidate.isTrigger = target->isTrigger;
        candidate.surface = surfaceOfTriangle(*target, candidate.part, static_cast<SurfaceId>(surface));
        return options->acceptPart(options->acceptUser, candidate);
    }

    static bool KeepHit(void* user, uint32_t triangle, const ShapeSweep::Result& result) {
        const MeshPartHook& hook = *static_cast<const MeshPartHook*>(user);
        ShapeCastHit candidate;
        fillHit(candidate, result, triangle, hook.length);
        return hook.Ask(candidate);
    }

    static void fillOverlap(ShapeCastHit& out, const ShapeSweep::Caster& caster, const glm::vec3& normal, float depth, uint32_t part, float tolerance) {
        out.hit = true;
        out.startsOverlapping = true;
        out.fraction = 0.0f;
        out.distance = 0.0f;
        out.penetration = depth;
        out.part = part;
        out.normal = ShapeSweep::UnitNormal(normal);
        out.point = ShapeSweep::ContactPoint(caster, glm::vec3(0.0f), out.normal, -depth, tolerance);
    }

    static bool KeepContact(void* user, const MeshCollision::Contact& contact) {
        const MeshPartHook& hook = *static_cast<const MeshPartHook*>(user);
        ShapeCastHit candidate;
        fillOverlap(candidate, *hook.caster, contact.normal, contact.penetration, contact.triangle, hook.tolerance);
        return hook.Ask(candidate);
    }
};

// Does `probe` overlap the already-placed `target`, and which way out? The narrowphase function the solver picks
// for the pair of kinds, with margin 0: a touch counts, a gap does not, a speculative contact is not an overlap.
// `out.normal` moves the PROBE out of the target; `out.depth` is how far the narrowphase says.
//
// This is the function a shape CAST calls (X1), directly and never through forEachShape: forEachShape Trims the
// terrain cache, and a nested walk would free a grid the outer one holds.
bool overlapAgainstPlaced(const QueryShape& target, const Probe& probe, PhysicsSystem::OverlapHit& out, const uint32_t* skipCells = nullptr, int skipCount = 0,
                          MeshPartHook* meshParts = nullptr) {
    // Reject by the probe's AABB against the target's bounds (a superset of its shape, whatever the kind). The
    // narrowphase below is not free - a capsule against a hull is eight passes over every face - and most
    // colliders in a scene are nowhere near a probe. Written as the negation of the overlap so that a NaN
    // bound rejects, as the solver's broadphase does.
    // Not for terrain, whose bounds are not a superset of the surface a query asks about (QueryShape::bounds, where they are filled in).
    const glm::vec3 targetMin = target.centre - target.bounds;
    const glm::vec3 targetMax = target.centre + target.bounds;
    if (target.kind != QueryShape::Kind::Heightfield &&
        !(probe.boundsMax.x >= targetMin.x && targetMax.x >= probe.boundsMin.x &&
          probe.boundsMax.y >= targetMin.y && targetMax.y >= probe.boundsMin.y &&
          probe.boundsMax.z >= targetMin.z && targetMax.z >= probe.boundsMin.z)) {
        return false;
    }

    const bool probeIsBox = probe.kind == PhysicsShape::Kind::Box;

    switch (target.kind) {
    case QueryShape::Kind::Box: {
        if (probeIsBox) {
            // From the probe (a) toward the target (b): the probe leaves the other way.
            const CollisionSAT::Manifold manifold = CollisionSAT::CollideObbObb(obbOf(probe), obbOf(target), 0.0f);
            if (!manifold.colliding || manifold.pointCount == 0 || manifold.speculative) return false;
            out.normal = -manifold.normal;
            out.depth = depthOf(manifold);
            return true;
        }
        // The normal points from the BOX toward the capsule: the way the probe leaves.
        const CollisionSAT::Manifold manifold =
            CollisionSAT::CollideCapsuleObb(probe.endA, probe.endB, probe.radius, obbOf(target), 0.0f);
        if (!manifold.colliding || manifold.pointCount == 0 || manifold.speculative) return false;
        out.normal = manifold.normal;
        out.depth = depthOf(manifold);
        return true;
    }

    case QueryShape::Kind::Sphere:
    case QueryShape::Kind::Capsule: {
        const glm::vec3 half = target.axes[1] * (target.kind == QueryShape::Kind::Capsule ? target.halfSegment : 0.0f);
        const glm::vec3 targetA = target.centre - half;
        const glm::vec3 targetB = target.centre + half;
        if (probeIsBox) {
            // The target is the capsule and the probe the box: the normal points from the box (the probe) to it.
            const CollisionSAT::Manifold manifold =
                CollisionSAT::CollideCapsuleObb(targetA, targetB, target.radius, obbOf(probe), 0.0f);
            if (!manifold.colliding || manifold.pointCount == 0 || manifold.speculative) return false;
            out.normal = -manifold.normal;
            out.depth = depthOf(manifold);
            return true;
        }
        glm::vec3 normal(0.0f, 1.0f, 0.0f);
        float penetration = 0.0f;
        glm::vec3 point(0.0f);
        if (!CollisionSAT::CollideCapsuleCapsule(probe.endA, probe.endB, probe.radius, targetA, targetB, target.radius,
                                                  normal, penetration, point, 0.0f)) {
            return false;
        }
        if (penetration < 0.0f) return false;   // within the margin only: not an overlap
        out.normal = -normal;                   // a (the probe) toward b: the probe leaves the other way
        out.depth = penetration;
        return true;
    }

    case QueryShape::Kind::Hull: {
        if (!target.hull || !target.hullUsable) return false;
        bool found = false;
        float deepest = -std::numeric_limits<float>::max();
        glm::vec3 normal(0.0f, 1.0f, 0.0f);
        const CollisionHull::Instance probeBox = probeIsBox ? CollisionHull::InstanceFromObb(obbOf(probe)) : CollisionHull::Instance{};
        for (const ConvexHull& piece : target.hull->pieces()) {
            CollisionHull::Instance placed;
            if (!piece.valid()) continue;
            placed.hull = &piece;
            placed.origin = target.hullOrigin;
            placed.basis = target.hullBasis;
            placed.normalBasis = target.hullNormalBasis;

            CollisionSAT::Manifold manifold;
            if (probeIsBox) {
                if (!probeBox.hull) continue;
                // From the hull (a) toward the probe (b): the probe leaves along it.
                manifold = CollisionHull::CollideHullHull(placed, probeBox, 0.0f, false);
                // The SAT says they overlap and the clipper found no points: it happens for faces that are exactly parallel (an axis-aligned
                // probe against a prism: 2833 of the 93312 colliding pairs of a grid of boxes against a triangular prism), and then it is the
                // clip of the OTHER face against this one that has them. The solver drops such a pair for the tick; a probe that is
                // asked "do these touch" is not allowed to. If neither order has points the overlap stands, with nothing to say about how
                // deep (depth 0, the way out the SAT found).
                if (manifold.colliding && !manifold.speculative && manifold.pointCount == 0) {
                    CollisionSAT::Manifold swapped = CollisionHull::CollideHullHull(probeBox, placed, 0.0f, false);
                    if (swapped.colliding && !swapped.speculative && swapped.pointCount > 0) {
                        // From the probe (a) toward the hull (b): the probe leaves the other way.
                        swapped.normal = -swapped.normal;
                        manifold = swapped;
                    }
                }
            } else {
                // From the hull toward the capsule: the probe leaves along it.
                manifold = CollisionHull::CollideCapsuleHull(probe.endA, probe.endB, probe.radius, placed, 0.0f);
            }
            // (A capsule against a hull still needs its point: that narrowphase has never answered colliding without one.)
            if (!manifold.colliding || manifold.speculative || (manifold.pointCount == 0 && !probeIsBox)) continue;
            const float depth = manifold.pointCount == 0 ? 0.0f : depthOf(manifold);
            if (!found || depth > deepest) {
                found = true;
                deepest = depth;
                normal = manifold.normal;
            }
        }
        if (!found) return false;
        out.normal = normal;
        out.depth = deepest;
        return true;
    }

    case QueryShape::Kind::Heightfield: {
        if (!target.field) return false;
        // Into the grid's own space, where a cell is one unit across and the surface is the function Heightfield
        // knows how to answer for. The axes are orthonormal, so the transpose is the inverse.
        const glm::mat3 intoField = glm::transpose(target.fieldAxes);
        const float inverseScale = 1.0f / target.fieldScale;
        const auto toField = [&](const glm::vec3& position) {
            return intoField * (position - target.fieldOrigin) * inverseScale;
        };

        Heightfield::Manifold local;
        if (probeIsBox) {
            CollisionSAT::Obb box;
            box.centre = toField(probe.centre);
            box.halfExtent = probe.halfExtent * inverseScale;
            box.axes = intoField * probe.axes;
            local = target.field->CollideObb(box, 0.0f);
        } else {
            local = target.field->CollideCapsule(toField(probe.endA), toField(probe.endB),
                                                 probe.radius * inverseScale, 0.0f);
        }
        if (local.count == 0 || local.speculative) return false;

        // Out of the SURFACE toward the shape: the way the probe leaves. The deepest point speaks for the whole.
        int deepest = 0;
        for (int i = 1; i < local.count; ++i) {
            if (local.points[i].penetration > local.points[deepest].penetration) deepest = i;
        }
        out.normal = target.fieldAxes * local.points[deepest].normal;
        out.depth = std::max(local.points[deepest].penetration * target.fieldScale, 0.0f);
        return true;
    }

    case QueryShape::Kind::TileGrid: {
        if (!target.tiles || !target.tileCollider) return false;
        // The same frame change as terrain's, and the same narrowphase the solver collides the pair with, seam rule included, with no margin and no one-way rule: a query
        // is about the shapes, and a one-way tile is a slab to it.
        const glm::mat3 intoField = glm::transpose(target.fieldAxes);
        const float inverseScale = 1.0f / target.fieldScale;
        const auto toField = [&](const glm::vec3& position) {
            return intoField * (position - target.fieldOrigin) * inverseScale;
        };

        TileGrid::Manifold local;
        TileGrid::Options options;
        options.skipCells = skipCells;
        options.skipCount = skipCount;
        if (probeIsBox) {
            CollisionSAT::Obb box;
            box.centre = toField(probe.centre);
            box.halfExtent = probe.halfExtent * inverseScale;
            box.axes = intoField * probe.axes;
            TileGrid::CollideObb(*target.tiles, *target.tileCollider, box, options, local);
        } else {
            TileGrid::CollideCapsule(*target.tiles, *target.tileCollider, toField(probe.endA), toField(probe.endB), probe.radius * inverseScale, options, local);
        }
        local.Finish();
        if (local.count == 0 || local.speculative) return false;

        int deepest = 0;
        for (int i = 1; i < local.count; ++i) {
            if (local.points[i].penetration > local.points[deepest].penetration) deepest = i;
        }
        out.normal = target.fieldAxes * local.points[deepest].normal;
        out.depth = std::max(local.points[deepest].penetration * target.fieldScale, 0.0f);
        out.part = local.points[deepest].cell;
        return true;
    }

    case QueryShape::Kind::Mesh: {
        if (!target.mesh) return false;
        // The solver's own narrowphase with no margin, seam rule and side included.
        MeshCollision::Collector contacts;
        contacts.Skip(skipCells, skipCount);
        if (probeIsBox) {
            contacts.Hull(*target.mesh, CollisionHull::InstanceFromObb(obbOf(probe)), 0.0f);
        } else if (probe.kind == PhysicsShape::Kind::Sphere) {
            contacts.Sphere(*target.mesh, probe.centre, probe.radius, 0.0f);
        } else {
            contacts.Capsule(*target.mesh, probe.endA, probe.endB, probe.radius, 0.0f);
        }
        if (meshParts != nullptr) contacts.Refuse(&MeshPartHook::KeepContact, meshParts, meshParts->options->initialOverlapDepth, meshParts->refused);
        const MeshCollision::Manifold manifold = contacts.Reduce();
        if (manifold.count == 0 || manifold.points[0].penetration < 0.0f) return false;
        out.normal = manifold.points[0].normal;   // out of the mesh toward the probe: the way it leaves
        out.depth = manifold.points[0].penetration;
        out.part = manifold.points[0].triangle;
        return true;
    }
    }
    return false;
}

// Whether a point is in the placed collider. On the surface is in.
bool pointInPlaced(const QueryShape& target, const glm::vec3& point) {
    switch (target.kind) {
    case QueryShape::Kind::Box: {
        const glm::vec3 relative = point - target.centre;
        for (int axis = 0; axis < 3; ++axis) {
            if (!(std::fabs(glm::dot(relative, target.axes[axis])) <= target.localHalfExtent[axis])) return false;
        }
        return true;
    }
    case QueryShape::Kind::Sphere:
    case QueryShape::Kind::Capsule: {
        const glm::vec3 half = target.axes[1] * (target.kind == QueryShape::Kind::Capsule ? target.halfSegment : 0.0f);
        // Not CollisionSAT::ClosestPointOnSegment, which calls a segment under 1e-5 SQUARED length (3.2 mm) a point at its first end, so
        // the far end of a short capsule was out by up to 1.6 mm.
        const glm::vec3 from = target.centre - half;
        const glm::vec3 along = (target.centre + half) - from;
        const float lengthSquared = glm::dot(along, along);
        const float t = lengthSquared > 0.0f ? std::min(std::max(glm::dot(point - from, along) / lengthSquared, 0.0f), 1.0f) : 0.0f;
        const glm::vec3 delta = point - (from + along * t);
        return glm::dot(delta, delta) <= target.radius * target.radius;
    }
    case QueryShape::Kind::Hull: {
        if (!target.hull || !target.hullUsable) return false;
        // Into the hull's own space by the inverse of the basis: then it is behind every face of one piece or it is not.
        const glm::vec3 local = glm::transpose(target.hullNormalBasis) * (point - target.hullOrigin);
        for (const ConvexHull& piece : target.hull->pieces()) {
            if (!piece.valid()) continue;
            bool behindEvery = true;
            for (const ConvexHull::Face& face : piece.faces()) {
                if (!(glm::dot(face.normal, local) <= face.offset)) { behindEvery = false; break; }
            }
            if (behindEvery) return true;
        }
        return false;
    }
    case QueryShape::Kind::Heightfield: {
        if (!target.field) return false;
        const glm::mat3 intoField = glm::transpose(target.fieldAxes);
        const float inverseScale = 1.0f / target.fieldScale;
        // Under the surface and within the slab's thickness - which is what the sphere test of radius zero asks.
        return target.field->CollideSphere(intoField * (point - target.fieldOrigin) * inverseScale, 0.0f).count > 0;
    }
    case QueryShape::Kind::Mesh:
        return false;   // a surface has no inside
    case QueryShape::Kind::TileGrid: {
        if (!target.tiles || !target.tileCollider) return false;
        const glm::mat3 intoField = glm::transpose(target.fieldAxes);
        const float inverseScale = 1.0f / target.fieldScale;
        return TileGrid::ContainsPoint(*target.tiles, *target.tileCollider, intoField * (point - target.fieldOrigin) * inverseScale);
    }
    }
    return false;
}

// The filter, as the walk's `wanted` callback. `ignore` covers the limbs of a partial ragdoll of it, or of anything under it, too: they are that living
// character's own body (RagdollSystem::IsPartialLimbOf). A whole ragdoll is met as any other body.
struct Wanted {
    const QueryFilter& filter;
    const entt::registry& registry;
    bool operator()(entt::entity entity, bool isTrigger, uint32_t layer, uint32_t collidesWith) const {
        if (entity == filter.ignore) return false;
        if (isTrigger && !filter.includeTriggers) return false;
        if ((filter.layerMask & layer) == 0) return false;
        // The other half of the solver's two-sided rule: the target must collide with the mover's layer too.
        if (filter.moverLayer != 0 && (collidesWith & filter.moverLayer) == 0) return false;
        return filter.ignore == entt::null || !RagdollSystem::IsPartialLimbOf(registry, entity, filter.ignore);
    }
};

// ---- Where a query gets its colliders from --------------------------------------------------------------------
//
// A query asks its source for the colliders that can matter to it, naming the region it asks about, and gets them in walk order. The walk below hands over every
// one of them whatever the region; the index (PhysicsQueryIndex, further down) hands over the ones its grid cannot rule out. The query bodies are written once, over
// either, and do the same tests on what they are given.
struct WalkSource {
    entt::registry& registry;

    template <typename Wanted, typename Visit>
    void All(Wanted&& wanted, Visit&& visit) const { forEachShape(registry, wanted, visit); }
    template <typename Wanted, typename Visit>
    void Ray(const glm::vec3&, const glm::vec3&, float, Wanted&& wanted, Visit&& visit) const { All(wanted, visit); }
    template <typename Wanted, typename Visit>
    void Box(const glm::vec3&, const glm::vec3&, Wanted&& wanted, Visit&& visit) const { All(wanted, visit); }
    template <typename Wanted, typename Visit>
    void Swept(const Probe&, const glm::vec3&, Wanted&& wanted, Visit&& visit) const { All(wanted, visit); }
};

// ---- The old Raycast and OverlapSphere, with the filter's name for each argument ----------------------------

template <typename Source>
PhysicsSystem::RayHit legacyRaycast(const Source& source, const glm::vec3& origin, const glm::vec3& direction,
                                    float maxDistance, const QueryFilter& filter) {
    entt::registry& registry = source.registry;
    PhysicsSystem::RayHit result;

    const float length = glm::length(direction);
    // A zero-length direction has no meaning; normalising it would be a NaN
    // that silently reports a hit at an impossible distance.
    if (length < 1e-8f || maxDistance <= 0.0f) return result;
    const glm::vec3 ray = direction / length;

    float nearest = maxDistance;
    source.All(Wanted{filter, registry}, [&](const QueryShape& shape) {
        const ShapeRay test = legacyShapeRay(shape, origin, ray, nearest);
        if (!test.hit || test.distance > nearest) return;
        // Parts of one compound at exactly the same distance: the first of them keeps the hit.
        if (shape.part != kNoPart && result.hit && test.distance == nearest && result.entity == shape.entity) return;

        nearest = test.distance;
        result.hit = true;
        result.entity = shape.entity;
        result.distance = test.distance;
        result.point = origin + ray * test.distance;
        result.normal = test.normal;
        result.isTrigger = shape.isTrigger;
        result.surface = surfaceOfTriangle(shape, test.triangle, surfaceOfShape(registry, shape));
        result.part = shape.part;
    });
    return result;
}

template <typename Source>
void legacyOverlapSphere(const Source& source, const glm::vec3& centre, float radius,
                         std::vector<entt::entity>& outEntities, const QueryFilter& filter) {
    if (radius <= 0.0f) return;

    const auto reaches = [&](const QueryShape& shape) {
        if (shape.kind == QueryShape::Kind::Sphere) {
            const float reach = radius + shape.radius;
            if (glm::dot(shape.centre - centre, shape.centre - centre) <= reach * reach) {
                outEntities.push_back(shape.entity);
            }
            return;
        }

        if (shape.kind == QueryShape::Kind::Heightfield) {
            // Against the SURFACE, for the same reason the ray is: an overlap
            // against a landscape's bounding box reports the whole sky above it.
            if (!shape.field) return;
            const glm::mat3 intoField = glm::transpose(shape.fieldAxes);
            const float inverseScale = 1.0f / shape.fieldScale;
            const glm::vec3 local = intoField * (centre - shape.fieldOrigin) * inverseScale;
            if (shape.field->CollideSphere(local, radius * inverseScale).count > 0) {
                outEntities.push_back(shape.entity);
            }
            return;
        }

        if (shape.kind == QueryShape::Kind::Mesh) {
            // Its triangles, not their box (HP11).
            Probe probe;
            PhysicsSystem::OverlapHit hit;
            if (makeProbe(PhysicsShape::MakeSphere(centre, radius), probe) && overlapAgainstPlaced(shape, probe, hit)) outEntities.push_back(shape.entity);
            return;
        }

        // Closest point on the box to the sphere's centre - exact, unlike
        // treating the sphere as its own box, which over-reports at corners.
        const glm::vec3 closest = glm::clamp(centre, shape.centre - shape.halfExtent,
                                             shape.centre + shape.halfExtent);
        const glm::vec3 delta = centre - closest;
        if (glm::dot(delta, delta) <= radius * radius) {
            outEntities.push_back(shape.entity);
        }
    };

    entt::entity last{entt::null};   // a compound's parts come one after another: it is listed once
    source.All(Wanted{filter, source.registry}, [&](const QueryShape& shape) {
        if (shape.part != kNoPart && shape.entity == last) return;
        const std::size_t before = outEntities.size();
        reaches(shape);
        if (shape.part != kNoPart && outEntities.size() != before) last = shape.entity;
    });
}

} // namespace

// ---- QueryFilter and PhysicsShape ---------------------------------------------------------------------------

QueryFilter QueryFilter::ForMover(const entt::registry& registry, entt::entity mover) {
    QueryFilter filter;
    filter.ignore = mover;
    if (!registry.valid(mover)) return filter;

    // The mover's collider, as the solver gathers it: Box, Capsule, Sphere, then Heightfield and Hull.
    uint32_t layer = 0;
    uint32_t collidesWith = 0;
    bool found = true;
    if (const auto* box = registry.try_get<BoxColliderComponent>(mover)) { layer = box->layer; collidesWith = box->collidesWith; }
    else if (const auto* capsule = registry.try_get<CapsuleColliderComponent>(mover)) { layer = capsule->layer; collidesWith = capsule->collidesWith; }
    else if (const auto* sphere = registry.try_get<SphereColliderComponent>(mover)) { layer = sphere->layer; collidesWith = sphere->collidesWith; }
    else if (const auto* terrain = registry.try_get<HeightfieldColliderComponent>(mover)) { layer = terrain->layer; collidesWith = terrain->collidesWith; }
    else if (const auto* hull = registry.try_get<ConvexHullColliderComponent>(mover)) { layer = hull->layer; collidesWith = hull->collidesWith; }
    else if (const auto* grid = registry.try_get<TilemapColliderComponent>(mover)) { layer = grid->layer; collidesWith = grid->collidesWith; }
    else if (const auto* mesh = registry.try_get<MeshColliderComponent>(mover)) { layer = mesh->layer; collidesWith = mesh->collidesWith; }
    else if (const auto* compound = registry.try_get<CompoundColliderComponent>(mover); compound != nullptr && CompoundCollider::Count(*compound) > 0) {
        // A compound moves as its first solid part (its first part if all are triggers).
        const ColliderPart* first = &compound->parts.front();
        for (std::size_t i = 0; i < CompoundCollider::Count(*compound); ++i) {
            if (!compound->parts[i].isTrigger) {
                first = &compound->parts[i];
                break;
            }
        }
        layer = first->layer;
        collidesWith = first->collidesWith;
    }
    else found = false;

    if (found) {
        // The solver pairs two bodies only when each one's collidesWith meets the other's layer, and no mask meets layer 0: a mover on it
        // touches nothing, so its filter sees nothing. (moverLayer = 0 cannot say so: the filter reads it as "no restriction".)
        filter.layerMask = layer != 0u ? collidesWith : 0u;
        filter.moverLayer = layer;
    }
    return filter;
}

PhysicsShape PhysicsShape::MakeSphere(glm::vec3 centre, float radius) {
    PhysicsShape shape;
    shape.kind = Kind::Sphere;
    shape.centre = centre;
    shape.radius = radius;
    return shape;
}

PhysicsShape PhysicsShape::MakeCapsule(glm::vec3 centre, const glm::mat3& orientation, float radius, float height) {
    PhysicsShape shape;
    shape.kind = Kind::Capsule;
    shape.centre = centre;
    shape.orientation = orientation;
    shape.radius = radius;
    shape.height = height;
    return shape;
}

PhysicsShape PhysicsShape::MakeBox(glm::vec3 centre, const glm::mat3& orientation, glm::vec3 halfExtent) {
    PhysicsShape shape;
    shape.kind = Kind::Box;
    shape.centre = centre;
    shape.orientation = orientation;
    shape.halfExtent = halfExtent;
    return shape;
}

bool PhysicsShape::OfEntity(const entt::registry& registry, entt::entity entity, PhysicsShape& out) {
    if (!registry.valid(entity)) return false;
    const auto* transform = registry.try_get<TransformComponent>(entity);
    if (!transform) return false;

    // Box, then Capsule, then Sphere: the precedence of the solver's gather.
    QueryShape::Kind kind = QueryShape::Kind::Box;
    glm::vec3 localHalfExtent(0.0f);
    glm::vec3 localCenter(0.0f);
    if (const auto* box = registry.try_get<BoxColliderComponent>(entity)) {
        localHalfExtent = box->size * 0.5f;
        localCenter = box->center;
    } else if (const auto* capsule = registry.try_get<CapsuleColliderComponent>(entity)) {
        kind = QueryShape::Kind::Capsule;
        localHalfExtent = glm::vec3(capsule->radius, capsule->height * 0.5f, capsule->radius);
        localCenter = capsule->center;
    } else if (const auto* sphere = registry.try_get<SphereColliderComponent>(entity)) {
        kind = QueryShape::Kind::Sphere;
        localHalfExtent = glm::vec3(sphere->radius);
        localCenter = sphere->center;
    } else {
        return false;
    }

    const Placed placed = place(kind, localHalfExtent, localCenter,
                                parentWorldMatrix(registry, entity) * transform->getModelMatrix());
    PhysicsShape shape;
    shape.centre = placed.centre;
    shape.orientation = placed.axes;
    switch (kind) {
    case QueryShape::Kind::Box:
        shape.kind = Kind::Box;
        shape.halfExtent = placed.localHalfExtent;
        break;
    case QueryShape::Kind::Capsule:
        shape.kind = Kind::Capsule;
        shape.radius = placed.radius;
        shape.height = 2.0f * (placed.halfSegment + placed.radius);
        break;
    default:
        shape.kind = Kind::Sphere;
        shape.radius = placed.radius;
        break;
    }
    out = shape;
    return true;
}

// ---- The query bodies, over a source ----------------------------------------------------------------------------

namespace {

template <typename Source>
PhysicsSystem::RayHit raycastQuery(const Source& source, const glm::vec3& origin, const glm::vec3& direction, float maxDistance, const QueryFilter& filter) {
    entt::registry& registry = source.registry;
    if (filter.approximateShapes) return legacyRaycast(source, origin, direction, maxDistance, filter);

    PhysicsSystem::RayHit result;
    glm::vec3 ray(0.0f);
    if (!prepareRay(origin, direction, maxDistance, ray)) return result;

    // The nearest hit so far, which is also the range a later shape is asked to beat.
    float nearest = maxDistance;
    source.Ray(origin, ray, maxDistance, Wanted{filter, registry}, [&](const QueryShape& shape) {
        if (!shape.placeable) return;
        const ShapeRay test = exactShapeRay(shape, origin, ray, nearest);
        if (!test.hit) return;
        if (test.startsInside && !filter.hitFromInside) return;

        // A tie goes to the collider gathered FIRST, so a later one at exactly the same distance does not
        // replace it. (A hit exactly AT maxDistance still counts: `nearest` starts there and only `>` rejects.)
        if (test.distance > nearest || (test.distance == nearest && result.hit)) return;

        nearest = test.distance;
        result.hit = true;
        result.entity = shape.entity;
        result.distance = test.distance;
        result.point = origin + ray * test.distance;
        result.normal = test.normal;
        result.startsInside = test.startsInside;
        result.isTrigger = shape.isTrigger;
        result.surface = surfaceOfTriangle(shape, test.triangle, surfaceOfShape(registry, shape));
        result.part = shape.part;
    });
    return result;
}

template <typename Source>
void raycastAllQuery(const Source& source, const glm::vec3& origin, const glm::vec3& direction, float maxDistance, const QueryFilter& filter,
                     std::vector<PhysicsSystem::RayHit>& out, size_t maxHits) {
    entt::registry& registry = source.registry;
    glm::vec3 ray(0.0f);
    if (!prepareRay(origin, direction, maxDistance, ray)) return;

    struct Candidate {
        PhysicsSystem::RayHit hit;
        size_t order{0};   // the position in the walk: the tie-break
        bool compound{false};
    };
    std::vector<Candidate> candidates;

    size_t order = 0;
    const auto visit = [&](const QueryShape& shape) {
        const size_t index = order++;
        if (!filter.approximateShapes && !shape.placeable) return;
        const ShapeRay test = filter.approximateShapes ? legacyShapeRay(shape, origin, ray, maxDistance)
                                                       : exactShapeRay(shape, origin, ray, maxDistance);
        if (!test.hit) return;
        if (test.startsInside && !filter.hitFromInside) return;

        Candidate candidate;
        candidate.order = index;
        candidate.hit.hit = true;
        candidate.hit.entity = shape.entity;
        candidate.hit.distance = test.distance;
        candidate.hit.point = origin + ray * test.distance;
        candidate.hit.normal = test.normal;
        candidate.hit.startsInside = test.startsInside;
        candidate.hit.isTrigger = shape.isTrigger;
        candidate.hit.surface = surfaceOfTriangle(shape, test.triangle, surfaceOfShape(registry, shape));
        candidate.hit.part = shape.part;
        candidate.compound = shape.part != kNoPart;
        candidates.push_back(candidate);
    };
    // The old shapes are not bounded by the boxes an index files, so they are asked of every collider.
    if (filter.approximateShapes) source.All(Wanted{filter, registry}, visit);
    else source.Ray(origin, ray, maxDistance, Wanted{filter, registry}, visit);

    // A STRICT TOTAL ORDER: ascending distance with a NaN last, and the position in the walk to break a tie. Not
    // std::sort's stability, which it does not have (the cautionary tale is SweepAndPrune's comment).
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (AscendingNaNLast(a.hit.distance, b.hit.distance)) return true;
        if (AscendingNaNLast(b.hit.distance, a.hit.distance)) return false;
        return a.order < b.order;
    });

    const size_t keep = maxHits != 0 ? std::min(maxHits, candidates.size()) : candidates.size();
    out.reserve(out.size() + keep);
    const size_t first = out.size();
    size_t kept = 0;
    for (const Candidate& candidate : candidates) {
        if (kept >= keep) break;
        // One hit per entity: a compound's nearest part speaks for it.
        if (candidate.compound && std::any_of(out.begin() + static_cast<std::ptrdiff_t>(first), out.end(), [&](const PhysicsSystem::RayHit& hit) { return hit.entity == candidate.hit.entity; })) continue;
        out.push_back(candidate.hit);
        ++kept;
    }
}

// ---- The overlaps ------------------------------------------------------------------------------------------

template <typename Source>
void overlapShapeQuery(const Source& source, const PhysicsShape& shape, std::vector<entt::entity>& outEntities, const QueryFilter& filter);

template <typename Source>
void overlapSphereQuery(const Source& source, const glm::vec3& centre, float radius, std::vector<entt::entity>& outEntities, const QueryFilter& filter) {
    if (filter.approximateShapes) {
        legacyOverlapSphere(source, centre, radius, outEntities, filter);
        return;
    }
    // +infinity is an unbounded sphere, as it is an unbounded ray, and as it was before S3 (`inf * inf` is inf, so everything was within
    // reach); a shape probe refuses a non-finite radius, so it is turned into the number that stands for it here. A NaN and -infinity are
    // still nothing.
    if (radius > 0.0f && std::isinf(radius)) radius = kUnbounded;
    // A sphere is a capsule of no length, so this is the same walk as any other probe.
    overlapShapeQuery(source, PhysicsShape::MakeSphere(centre, radius), outEntities, filter);
}

template <typename Source>
void overlapShapeQuery(const Source& source, const PhysicsShape& shape, std::vector<entt::entity>& outEntities, const QueryFilter& filter) {
    Probe probe;
    if (!makeProbe(shape, probe)) return;

    entt::entity last{entt::null};
    source.Box(probe.boundsMin, probe.boundsMax, Wanted{filter, source.registry}, [&](const QueryShape& target) {
        if (!target.placeable) return;
        if (target.part != kNoPart && target.entity == last) return;
        PhysicsSystem::OverlapHit hit;
        if (overlapAgainstPlaced(target, probe, hit)) {
            outEntities.push_back(target.entity);
            if (target.part != kNoPart) last = target.entity;
        }
    });
}

template <typename Source>
void overlapShapeHitsQuery(const Source& source, const PhysicsShape& shape, std::vector<PhysicsSystem::OverlapHit>& out, const QueryFilter& filter) {
    entt::registry& registry = source.registry;
    Probe probe;
    if (!makeProbe(shape, probe)) return;

    entt::entity last{entt::null};
    source.Box(probe.boundsMin, probe.boundsMax, Wanted{filter, registry}, [&](const QueryShape& target) {
        if (!target.placeable) return;
        PhysicsSystem::OverlapHit hit;
        if (!overlapAgainstPlaced(target, probe, hit)) return;
        hit.entity = target.entity;
        hit.isTrigger = target.isTrigger;
        hit.surface = surfaceOfTriangle(target, hit.part, surfaceOfShape(registry, target));
        if (target.part != kNoPart) {
            hit.part = target.part;
            // One hit per entity, the deepest part (the earlier one when two are as deep).
            if (target.entity == last) {
                if (hit.depth > out.back().depth) out.back() = hit;
                return;
            }
            last = target.entity;
        }
        out.push_back(hit);
    });
}

template <typename Source>
void overlapPointQuery(const Source& source, const glm::vec3& point, std::vector<entt::entity>& outEntities, const QueryFilter& filter) {
    if (!finite(point)) return;

    entt::entity last{entt::null};
    source.Box(point, point, Wanted{filter, source.registry}, [&](const QueryShape& target) {
        if (!target.placeable) return;
        if (target.part != kNoPart && target.entity == last) return;
        // The same pre-reject as the shape overlaps, for the same reason, and the same NaN-safe spelling.
        const glm::vec3 min = target.centre - target.bounds;
        const glm::vec3 max = target.centre + target.bounds;
        if (target.kind != QueryShape::Kind::Heightfield &&
            !(point.x >= min.x && point.x <= max.x && point.y >= min.y && point.y <= max.y &&
              point.z >= min.z && point.z <= max.z)) {
            return;
        }
        if (pointInPlaced(target, point)) {
            outEntities.push_back(target.entity);
            if (target.part != kNoPart) last = target.entity;
        }
    });
}

} // namespace

// ---- Raycast ------------------------------------------------------------------------------------------------

PhysicsSystem::RayHit PhysicsSystem::Raycast(entt::registry& registry, const glm::vec3& origin,
                                             const glm::vec3& direction, float maxDistance,
                                             entt::entity ignore, bool includeTriggers,
                                             uint32_t layerMask) {
    QueryFilter filter;
    filter.layerMask = layerMask;
    filter.ignore = ignore;
    filter.includeTriggers = includeTriggers;
    return Raycast(registry, origin, direction, maxDistance, filter);
}

PhysicsSystem::RayHit PhysicsSystem::Raycast(entt::registry& registry, const glm::vec3& origin,
                                             const glm::vec3& direction, float maxDistance, entt::null_t) {
    return Raycast(registry, origin, direction, maxDistance, entt::entity{entt::null});
}

void PhysicsSystem::OverlapSphere(entt::registry& registry, const glm::vec3& centre, float radius,
                                  std::vector<entt::entity>& outEntities, entt::entity ignore,
                                  bool includeTriggers, uint32_t layerMask) {
    QueryFilter filter;
    filter.layerMask = layerMask;
    filter.ignore = ignore;
    filter.includeTriggers = includeTriggers;
    OverlapSphere(registry, centre, radius, outEntities, filter);
}

void PhysicsSystem::OverlapSphere(entt::registry& registry, const glm::vec3& centre, float radius,
                                  std::vector<entt::entity>& outEntities, entt::null_t) {
    OverlapSphere(registry, centre, radius, outEntities, entt::entity{entt::null});
}

PhysicsSystem::RayHit PhysicsSystem::Raycast(entt::registry& registry, const glm::vec3& origin,
                                             const glm::vec3& direction, float maxDistance,
                                             const QueryFilter& filter) {
    return raycastQuery(WalkSource{registry}, origin, direction, maxDistance, filter);
}

void PhysicsSystem::RaycastAll(entt::registry& registry, const glm::vec3& origin, const glm::vec3& direction,
                               float maxDistance, const QueryFilter& filter, std::vector<RayHit>& out,
                               size_t maxHits) {
    raycastAllQuery(WalkSource{registry}, origin, direction, maxDistance, filter, out, maxHits);
}

void PhysicsSystem::OverlapSphere(entt::registry& registry, const glm::vec3& centre, float radius,
                                  std::vector<entt::entity>& outEntities, const QueryFilter& filter) {
    overlapSphereQuery(WalkSource{registry}, centre, radius, outEntities, filter);
}

void PhysicsSystem::OverlapShape(entt::registry& registry, const PhysicsShape& shape,
                                 std::vector<entt::entity>& outEntities, const QueryFilter& filter) {
    overlapShapeQuery(WalkSource{registry}, shape, outEntities, filter);
}

void PhysicsSystem::OverlapShapeHits(entt::registry& registry, const PhysicsShape& shape,
                                     std::vector<OverlapHit>& out, const QueryFilter& filter) {
    overlapShapeHitsQuery(WalkSource{registry}, shape, out, filter);
}

void PhysicsSystem::OverlapPoint(entt::registry& registry, const glm::vec3& point,
                                 std::vector<entt::entity>& outEntities, const QueryFilter& filter) {
    overlapPointQuery(WalkSource{registry}, point, outEntities, filter);
}

// ---- Shape casts (X1) ---------------------------------------------------------------------------------------
//
// ShapeCast and ShapeCastAll walk the same placement the other queries do (forEachShape: the solver's order, the memo, the filter), reject a
// collider the swept bounds of the shape cannot reach, and hand each survivor to the pure module (core/ShapeSweep) piece by piece. The shape
// of the walk is S3's, and so is its one hazard: forEachShape Trims the terrain cache before its terrain loop, which invalidates every
// grid pointer a walk in progress holds, so NOTHING IN A VISIT MAY START ANOTHER WALK. The initial-overlap test is therefore
// overlapAgainstPlaced on the target the visit already has, and the accept hook is documented as unable to call a query. A cast against 40
// terrains of distinct descriptors (tests/test_shapecast.cpp) is the guard, under ASan.

static_assert(ShapeSweep::kToleranceFloor == kShapeCastTolerance, "PhysicsSystem.hpp's tolerance floor and the sweep module's are one number");

namespace {

ShapeSweep::Caster casterOf(const Probe& probe) {
    ShapeSweep::Caster caster;
    if (probe.kind == PhysicsShape::Kind::Box) {
        caster.box = true;
        caster.obb = obbOf(probe);
    } else {
        caster.endA = probe.endA;
        caster.endB = probe.endB;
        caster.radius = probe.radius;
    }
    return caster;
}

float largestAbsolute(const glm::vec3& v) {
    return std::max(std::fabs(v.x), std::max(std::fabs(v.y), std::fabs(v.z)));
}

// What one target of a cast says: false for no hit (and for an overlapped target a caller asked not to see). `skipCells` are the cells of a tile map that are left out of it
// (ShapeCastOptions::acceptPart refused them).
bool castAgainstOnce(const QueryShape& target, const Probe& probe, const ShapeSweep::Caster& caster, const glm::vec3& motion, float length,
                     const ShapeCastOptions& options, ShapeCastHit& out, const uint32_t* skipCells, int skipCount, uint32_t surface) {
    // The scale-aware tolerance: the largest coordinate the pair can have, the shape's bounds at both ends of the motion and the target's.
    const glm::vec3 endMin = probe.boundsMin + motion;
    const glm::vec3 endMax = probe.boundsMax + motion;
    const float largest = std::max(std::max(std::max(largestAbsolute(probe.boundsMin), largestAbsolute(probe.boundsMax)),
                                            std::max(largestAbsolute(endMin), largestAbsolute(endMax))),
                                   largestAbsolute(target.centre) + largestAbsolute(target.bounds));
    const float tolerance = ShapeSweep::Tolerance(largest);
    if (!std::isfinite(tolerance)) return false;

    // The shape's swept bounds against the target's: a collider the motion cannot reach costs this and nothing else. Not for terrain, whose bounds
    // are not a superset of the surface a query asks about (QueryShape::bounds), and which bounds its own work by the cell range.
    if (target.kind != QueryShape::Kind::Heightfield) {
        const glm::vec3 sweptMin = glm::min(probe.boundsMin, endMin) - glm::vec3(tolerance);
        const glm::vec3 sweptMax = glm::max(probe.boundsMax, endMax) + glm::vec3(tolerance);
        const glm::vec3 targetMin = target.centre - target.bounds;
        const glm::vec3 targetMax = target.centre + target.bounds;
        if (!(sweptMax.x >= targetMin.x && targetMax.x >= sweptMin.x && sweptMax.y >= targetMin.y && targetMax.y >= sweptMin.y &&
              sweptMax.z >= targetMin.z && targetMax.z >= sweptMin.z)) {
            return false;
        }
    }

    out = ShapeCastHit{};
    out.entity = target.entity;
    out.isTrigger = target.isTrigger;

    // A shape that starts deeper in the target than the resting band is OVERLAPPING it: reported at fraction 0 with the way out, or skipped. A shape
    // within the band is resting on it, and its motion is swept (a cast into the surface hits at distance 0, along it or away from it does not).
    MeshPartHook parts{&target, &options, &caster, length, tolerance, surface, {}};
    MeshPartHook* meshParts = target.kind == QueryShape::Kind::Mesh && options.acceptPart != nullptr ? &parts : nullptr;
    PhysicsSystem::OverlapHit overlap;
    if (overlapAgainstPlaced(target, probe, overlap, skipCells, skipCount, meshParts) && overlap.depth > options.initialOverlapDepth) {
        if (!options.reportInitialOverlap) return false;
        MeshPartHook::fillOverlap(out, caster, overlap.normal, overlap.depth, overlap.part, tolerance);
        return true;
    }

    ShapeSweep::Result result;
    uint32_t part = kNoPart;
    switch (target.kind) {
    case QueryShape::Kind::Box:
        result = ShapeSweep::SweepObb(caster, motion, obbOf(target), tolerance);
        break;
    case QueryShape::Kind::Sphere:
    case QueryShape::Kind::Capsule: {
        const glm::vec3 half = target.axes[1] * (target.kind == QueryShape::Kind::Capsule ? target.halfSegment : 0.0f);
        result = ShapeSweep::SweepRound(caster, motion, target.centre - half, target.centre + half, target.radius, tolerance);
        break;
    }
    case QueryShape::Kind::Hull: {
        if (!target.hull || !target.hullUsable) return false;
        // One hit for the whole decomposition: its nearest piece, the first of two that tie.
        for (const ConvexHull& piece : target.hull->pieces()) {
            if (!piece.valid()) continue;
            CollisionHull::Instance placed;
            placed.hull = &piece;
            placed.origin = target.hullOrigin;
            placed.basis = target.hullBasis;
            placed.normalBasis = target.hullNormalBasis;
            const ShapeSweep::Result pieceResult = ShapeSweep::SweepHullPiece(caster, motion, placed, tolerance);
            if (pieceResult.hit && (!result.hit || pieceResult.t < result.t)) result = pieceResult;
        }
        break;
    }
    case QueryShape::Kind::Heightfield: {
        if (!target.field) return false;
        // Into the grid's own space, where the surface is the function Heightfield knows, as every terrain query does it; the fraction is the same
        // there and the rest is taken back out.
        const glm::mat3 intoField = glm::transpose(target.fieldAxes);
        const float inverseScale = 1.0f / target.fieldScale;
        const auto toField = [&](const glm::vec3& position) { return intoField * (position - target.fieldOrigin) * inverseScale; };
        ShapeSweep::Caster local;
        local.box = caster.box;
        if (caster.box) {
            local.obb.centre = toField(caster.obb.centre);
            local.obb.halfExtent = caster.obb.halfExtent * inverseScale;
            local.obb.axes = intoField * caster.obb.axes;
        } else {
            local.endA = toField(caster.endA);
            local.endB = toField(caster.endB);
            local.radius = caster.radius * inverseScale;
        }
        const glm::vec3 localMotion = intoField * motion * inverseScale;
        if (!(glm::length(localMotion) >= 1.0e-8f)) return false;
        ShapeSweep::Result local_result = ShapeSweep::SweepTerrain(local, localMotion, *target.field, tolerance * inverseScale);
        if (local_result.hit) {
            result = local_result;
            result.normal = target.fieldAxes * local_result.normal;
            result.point = target.fieldOrigin + target.fieldAxes * (local_result.point * target.fieldScale);
        }
        break;
    }
    case QueryShape::Kind::TileGrid: {
        if (!target.tiles || !target.tileCollider) return false;
        // Into the map's own space, as terrain's is, and swept cell by cell: the cells under the swept box (TileGrid::ForEachCandidate, row-major, the order the solver
        // collides them in), each against the exact shape the solver collides (a box, a slab, a slope's prism). A hit on a face that a solid neighbour covers is no hit (the
        // seam rule: a shape resting on one cell and cast along the floor would otherwise meet the next cell's near face at the seam and stop); it is not the nearest hit
        // of the map in any case, because the shape touching that interior face is already touching the surface in front of it.
        const glm::mat3 intoField = glm::transpose(target.fieldAxes);
        const float inverseScale = 1.0f / target.fieldScale;
        const auto toField = [&](const glm::vec3& position) { return intoField * (position - target.fieldOrigin) * inverseScale; };
        ShapeSweep::Caster local;
        local.box = caster.box;
        glm::vec3 low(0.0f), high(0.0f);
        if (caster.box) {
            local.obb.centre = toField(caster.obb.centre);
            local.obb.halfExtent = caster.obb.halfExtent * inverseScale;
            local.obb.axes = intoField * caster.obb.axes;
            const glm::vec3 reach = glm::abs(local.obb.axes[0]) * local.obb.halfExtent.x + glm::abs(local.obb.axes[1]) * local.obb.halfExtent.y +
                                    glm::abs(local.obb.axes[2]) * local.obb.halfExtent.z;
            low = local.obb.centre - reach;
            high = local.obb.centre + reach;
        } else {
            local.endA = toField(caster.endA);
            local.endB = toField(caster.endB);
            local.radius = caster.radius * inverseScale;
            low = glm::min(local.endA, local.endB) - glm::vec3(local.radius);
            high = glm::max(local.endA, local.endB) + glm::vec3(local.radius);
        }
        const glm::vec3 localMotion = intoField * motion * inverseScale;
        if (!(glm::length(localMotion) >= 1.0e-8f)) return false;
        const float localTolerance = tolerance * inverseScale;
        const glm::vec3 sweptLow = glm::min(low, low + localMotion) - glm::vec3(localTolerance);
        const glm::vec3 sweptHigh = glm::max(high, high + localMotion) + glm::vec3(localTolerance);

        ShapeSweep::Result nearest;
        TileGrid::ForEachCandidate(*target.tiles, *target.tileCollider, sweptLow, sweptHigh, [&](uint32_t column, uint32_t row, const TileGrid::ShapeInfo& info) {
            for (int i = 0; i < skipCount; ++i) {
                if (skipCells[i] == row * target.tiles->width + column) return;
            }
            TileGrid::CellShape cell;
            if (!TileGrid::CellShapeOf(*target.tileCollider, column, row, info, cell)) return;
            ShapeSweep::Result swept = cell.box ? ShapeSweep::SweepObb(local, localMotion, cell.obb, localTolerance)
                                                : ShapeSweep::SweepHullPiece(local, localMotion, cell.hull, localTolerance);
            if (!swept.hit) return;
            // The seam rule on the hit: a hit on a covered face is no hit, and a hit at a covered face's corner leans no way the floor does not (a round shape resting on
            // one cell and cast along the floor touches the next cell's corner with a normal tilted by a sinking's worth of x). The motion then slides along what is left of it.
            glm::vec3 hitNormal = swept.normal;
            if (!TileGrid::ApplySeamRule(*target.tiles, *target.tileCollider, column, row, info, swept.point, hitNormal)) return;
            if (glm::dot(localMotion, hitNormal) >= -ShapeSweep::kGrazingCos * glm::length(localMotion)) return;
            swept.normal = hitNormal;
            // The nearest, the earlier cell on a tie (a strict compare, in row-major order).
            if (!nearest.hit || swept.t < nearest.t) {
                nearest = swept;
                part = row * target.tiles->width + column;
            }
        });
        if (nearest.hit) {
            result = nearest;
            result.normal = target.fieldAxes * nearest.normal;
            result.point = target.fieldOrigin + target.fieldAxes * (nearest.point * target.fieldScale);
        }
        break;
    }
    case QueryShape::Kind::Mesh: {
        if (!target.mesh) return false;
        uint32_t triangle = 0;
        result = MeshCollision::Sweep(*target.mesh, caster, motion, tolerance, triangle, parts.refused.data(), static_cast<int>(parts.refused.size()), nullptr,
                                      nullptr, meshParts != nullptr ? &MeshPartHook::KeepHit : nullptr, meshParts);
        if (result.hit) part = triangle;
        break;
    }
    }
    if (!result.hit) return false;

    fillHit(out, result, part, length);
    return true;
}

// One target of a cast. A TILE MAP is more than one surface, and the hit is its nearest cell: where the caller has a hook for ONE PART of a map (ShapeCastOptions::acceptPart)
// that cell is asked first, and a cell it refuses is left out of the map, which is cast again, so that a one-way slab that is being passed does not take with it every solid
// cell behind it. A TRIANGLE MESH has its triangles asked inside the one cast (MeshPartHook). Every other target, and these with no such hook, is the one cast.
bool castAgainst(const entt::registry& registry, const QueryShape& target, const Probe& probe, const ShapeSweep::Caster& caster, const glm::vec3& motion, float length,
                 const ShapeCastOptions& options, ShapeCastHit& out) {
    // The surface is read only for a target that was hit, and before either hook is asked (HP14).
    const uint32_t surface = surfaceOfShape(registry, target);
    if (target.kind != QueryShape::Kind::TileGrid || options.acceptPart == nullptr) {
        if (!castAgainstOnce(target, probe, caster, motion, length, options, out, nullptr, 0, surface)) return false;
        out.surface = surfaceOfTriangle(target, out.part, static_cast<SurfaceId>(surface));
        if (target.part != kNoPart) out.part = target.part;
        return true;
    }
    uint32_t refused[ShapeCastOptions::kMaxRefusedParts];
    int refusedCount = 0;
    for (;;) {
        ShapeCastHit hit;
        if (!castAgainstOnce(target, probe, caster, motion, length, options, hit, refused, refusedCount, surface)) return false;
        hit.surface = static_cast<SurfaceId>(surface);
        if (hit.part == kNoPart || options.acceptPart(options.acceptUser, hit)) {
            out = hit;
            return true;
        }
        if (refusedCount >= ShapeCastOptions::kMaxRefusedParts) return false;
        refused[refusedCount++] = hit.part;
    }
}

// ShapeCastAll over a source.
template <typename Source>
void shapeCastAllQuery(const Source& source, const PhysicsShape& shape, const glm::vec3& motion, const QueryFilter& filter, const ShapeCastOptions& options,
                       std::vector<ShapeCastHit>& out, size_t maxHits) {
    entt::registry& registry = source.registry;
    Probe probe;
    if (!makeProbe(shape, probe)) return;
    // Raycast's degenerate rule: a motion that is not finite, or shorter than 1e-8, is no motion.
    if (!finite(motion)) return;
    const float length = glm::length(motion);
    if (!(length >= 1e-8f) || !std::isfinite(length)) return;

    const ShapeSweep::Caster caster = casterOf(probe);

    // The band the scene's settings call resting, unless the caller named its own (a negative default is "the scene's").
    ShapeCastOptions effective = options;
    if (effective.initialOverlapDepth < 0.0f) effective.initialOverlapDepth = PhysicsSystem::RestingBand(registry);

    struct Candidate {
        ShapeCastHit hit;
        size_t order{0};   // the position in the walk: the tie-break
        bool compound{false};
    };
    std::vector<Candidate> candidates;

    size_t order = 0;
    source.Swept(probe, motion, Wanted{filter, registry}, [&](const QueryShape& target) {
        const size_t index = order++;
        if (!target.placeable) return;
        Candidate candidate;
        candidate.order = index;
        candidate.compound = target.part != kNoPart;
        if (!castAgainst(registry, target, probe, caster, motion, length, effective, candidate.hit)) return;
        candidates.push_back(candidate);
    });

    // A STRICT TOTAL ORDER, as RaycastAll's: ascending fraction with a NaN last, and the position in the walk to break a tie.
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (AscendingNaNLast(a.hit.fraction, b.hit.fraction)) return true;
        if (AscendingNaNLast(b.hit.fraction, a.hit.fraction)) return false;
        return a.order < b.order;
    });

    // The accept hook is asked nearest first; a rejected candidate is skipped, and each target is one candidate, so it is not swept again. A compound is one hit: its
    // nearest part that is accepted.
    size_t kept = 0;
    const size_t firstOut = out.size();
    for (const Candidate& candidate : candidates) {
        if (maxHits != 0 && kept >= maxHits) break;
        if (candidate.compound && std::any_of(out.begin() + static_cast<std::ptrdiff_t>(firstOut), out.end(), [&](const ShapeCastHit& hit) { return hit.entity == candidate.hit.entity; })) continue;
        if (options.accept != nullptr && !options.accept(options.acceptUser, candidate.hit)) continue;
        out.push_back(candidate.hit);
        ++kept;
    }
}

} // namespace

void PhysicsSystem::ShapeCastAll(entt::registry& registry, const PhysicsShape& shape, const glm::vec3& motion, const QueryFilter& filter,
                                 const ShapeCastOptions& options, std::vector<ShapeCastHit>& out, size_t maxHits) {
    shapeCastAllQuery(WalkSource{registry}, shape, motion, filter, options, out, maxHits);
}

float PhysicsSystem::RestingBand(const entt::registry& registry) {
    const PhysicsSettings* stored = registry.ctx().find<const PhysicsSettings>();
    if (stored == nullptr) return kShapeCastRestDepth;

    const SolverSettings solver = stored->solver.Sanitised();
    // The gravity the solver would use, with a value that is not a number read as the default's: the solver does not sanitise it, and a band that is NaN
    // would be a cast that is never an overlap.
    const float gravity = std::isfinite(glm::length(stored->gravity)) ? glm::length(stored->gravity) : 9.81f;
    const float step = 1.0f / solver.stepHz;
    // A correction of 0 works nothing out, and a sunk body goes on sinking: the factor is capped (at 0.05 it is 19).
    const float correction = std::max(solver.correction, 0.05f);
    const float resting = solver.slop + ((1.0f - correction) / correction) * gravity * step * step;
    const float band = 2.0f * resting;   // every input is finite and bounded by now, so is this; and a NaN would lose to the constant in the max
    return std::min(std::max(kShapeCastRestDepth, band), 1.0f);
}

ShapeCastHit PhysicsSystem::ShapeCast(entt::registry& registry, const PhysicsShape& shape, const glm::vec3& motion, const QueryFilter& filter,
                                      const ShapeCastOptions& options) {
    std::vector<ShapeCastHit> hits;
    ShapeCastAll(registry, shape, motion, filter, options, hits, 1);
    return hits.empty() ? ShapeCastHit{} : hits.front();
}

// ---- IsGrounded ---------------------------------------------------------------------------------------------

namespace {
template <typename Source>
bool isGroundedQuery(const Source& source, const glm::vec3& footPosition, float distance, const QueryFilter& filter);
} // namespace

bool PhysicsSystem::IsGrounded(entt::registry& registry, const glm::vec3& footPosition,
                               float distance, entt::entity ignore, uint32_t layerMask) {
    QueryFilter filter;
    filter.layerMask = layerMask;
    filter.ignore = ignore;
    return IsGrounded(registry, footPosition, distance, filter);
}

bool PhysicsSystem::IsGrounded(entt::registry& registry, const glm::vec3& footPosition,
                               float distance, entt::null_t) {
    return IsGrounded(registry, footPosition, distance, entt::entity{entt::null});
}

bool PhysicsSystem::IsGrounded(entt::registry& registry, const glm::vec3& footPosition,
                               float distance, const QueryFilter& filter) {
    return isGroundedQuery(WalkSource{registry}, footPosition, distance, filter);
}

namespace {

template <typename Source>
bool isGroundedQuery(const Source& source, const glm::vec3& footPosition, float distance, const QueryFilter& filter) {
    entt::registry& registry = source.registry;
    // The world ground plane counts when the scene has one, since the solver
    // treats it as solid even though no entity represents it. It must be asked
    // about rather than assumed: reporting solid ground on a plane that is
    // switched off is a character standing on nothing, and this check lives in
    // another file from the clamp it has to agree with (PhysicsSystem.cpp).
    if (const auto* settings = registry.ctx().find<PhysicsSettings>()) {
        if (settings->hasGroundPlane && footPosition.y - distance <= settings->groundPlaneY) {
            return true;
        }
    }

    // A foot the solver left a few millimetres inside the ground (its slop) is standing on it, whatever the
    // caller's filter says about rays that begin inside a solid.
    QueryFilter down = filter;
    down.hitFromInside = true;
    return raycastQuery(source, footPosition, glm::vec3(0.0f, -1.0f, 0.0f), distance, down).hit;
}

} // namespace

// ---- The query index (HS2) ----------------------------------------------------------------------------------
//
// The index files what the walk emits and, for a query, hands the SAME bodies above the colliders whose filed box the query could accept, in walk order, through the
// same emitters. So an answer can differ from the walk's only if the grid left out a collider a body would not have rejected. Each box below is at least as large as
// the test it stands in for:
//   a ray            the slab of rayMissesBounds, over the same corners, asked through the same function (BoundsGrid::RayEnters);
//   an overlap       overlapAgainstPlaced's probe box against centre +- bounds;
//   a point          overlapPointQuery's centre +- bounds;
//   a cast           castAgainstOnce's swept box, grown by the tolerance of the largest coordinate FILED, which is no smaller than any one target's.
// Terrain is asked about whatever a query's box is (its bounds are no superset of its surface), and so is every collider by the legacy queries of
// `approximateShapes`, whose shapes these boxes do not hold.

namespace {

// Which emitter finds a shape again.
enum class Indexed : uint8_t { Box, Capsule, Sphere, Hull, Terrain, Tiles, Mesh, Part };

Indexed indexedKind(const QueryShape& shape) {
    if (shape.part != kNoPart) return Indexed::Part;   // a compound's: the only emitter that names a part
    switch (shape.kind) {
    case QueryShape::Kind::Box: return Indexed::Box;
    case QueryShape::Kind::Sphere: return Indexed::Sphere;
    case QueryShape::Kind::Capsule: return Indexed::Capsule;
    case QueryShape::Kind::Hull: return Indexed::Hull;
    case QueryShape::Kind::Heightfield: return Indexed::Terrain;
    case QueryShape::Kind::TileGrid: return Indexed::Tiles;
    case QueryShape::Kind::Mesh: return Indexed::Mesh;
    }
    return Indexed::Box;
}

} // namespace

// The walk of the query bodies above, over an index instead of the registry's views.
struct IndexSource {
    PhysicsQueryIndex& index;
    entt::registry& registry;

    template <typename Wanted, typename Visit>
    void All(Wanted&& wanted, Visit&& visit) const {
        ShapeEmitter<std::remove_reference_t<Wanted>, std::remove_reference_t<Visit>> emitter(registry, wanted, visit);
        index.m_stats = {index.m_entries.size(), 0, 0};
        for (const PhysicsQueryIndex::Entry& entry : index.m_entries) emit(emitter, entry);
    }

    template <typename Wanted, typename Visit>
    void Ray(const glm::vec3& origin, const glm::vec3& ray, float range, Wanted&& wanted, Visit&& visit) const {
        Found([&](std::vector<uint32_t>& out, BoundsGrid::Stats& stats) { index.m_grid.AlongRay(origin, ray, range, out, &stats); }, wanted, visit);
    }

    template <typename Wanted, typename Visit>
    void Box(const glm::vec3& lo, const glm::vec3& hi, Wanted&& wanted, Visit&& visit) const {
        Found([&](std::vector<uint32_t>& out, BoundsGrid::Stats& stats) { index.m_grid.Overlapping(lo, hi, out, &stats); }, wanted, visit);
    }

    template <typename Wanted, typename Visit>
    void Swept(const Probe& probe, const glm::vec3& motion, Wanted&& wanted, Visit&& visit) const {
        const glm::vec3 endMin = probe.boundsMin + motion;
        const glm::vec3 endMax = probe.boundsMax + motion;
        const float largest = std::max(std::max(std::max(largestAbsolute(probe.boundsMin), largestAbsolute(probe.boundsMax)),
                                                std::max(largestAbsolute(endMin), largestAbsolute(endMax))),
                                       index.m_largestTarget);
        const glm::vec3 grown(ShapeSweep::Tolerance(largest));
        Box(glm::min(probe.boundsMin, endMin) - grown, glm::max(probe.boundsMax, endMax) + grown, wanted, visit);
    }

private:
    template <typename Query, typename Wanted, typename Visit>
    void Found(const Query& query, Wanted& wanted, Visit& visit) const {
        std::vector<uint32_t> items;
        items.swap(index.m_found);   // the scratch, by hand: a hook that asked a second query would otherwise rewrite the list being walked
        BoundsGrid::Stats stats;
        query(items, stats);
        index.m_stats = {items.size(), stats.itemsTested, stats.cellsVisited};
        ShapeEmitter<Wanted, Visit> emitter(registry, wanted, visit);
        for (const uint32_t item : items) emit(emitter, index.m_entries[index.m_entryOfItem[item]]);
        index.m_found.swap(items);
    }

    template <typename Emitter>
    void emit(Emitter& emitter, const PhysicsQueryIndex::Entry& entry) const {
        if (!registry.valid(entry.entity)) return;
        switch (static_cast<Indexed>(entry.kind)) {
        case Indexed::Box: emitter.Box(entry.entity); break;
        case Indexed::Capsule: emitter.Capsule(entry.entity); break;
        case Indexed::Sphere: emitter.Sphere(entry.entity); break;
        case Indexed::Hull: emitter.Hull(entry.entity); break;
        case Indexed::Terrain: emitter.Terrain(entry.entity); break;
        case Indexed::Tiles: emitter.Tiles(entry.entity); break;
        case Indexed::Mesh: emitter.Mesh(entry.entity); break;
        case Indexed::Part: emitter.Compound(entry.entity, entry.part); break;
        }
    }
};

void PhysicsQueryIndex::Clear() {
    m_registry = nullptr;
    m_entries.clear();
    m_entryOfItem.clear();
    m_grid.Build({});
    m_largestTarget = 0.0f;
    m_stats = {};
}

void PhysicsQueryIndex::Build(entt::registry& registry) {
    Clear();
    m_registry = &registry;
    std::vector<BoundsGrid::Item> items;
    forEachShape(
        registry, [](entt::entity, bool, uint32_t, uint32_t) { return true; },
        [&](const QueryShape& shape) {
            const auto at = static_cast<uint32_t>(m_entries.size());
            m_entries.push_back(Entry{shape.entity, shape.part != kNoPart ? shape.part : 0u, static_cast<uint8_t>(indexedKind(shape))});
            // A shape with no finite place is met by the legacy queries alone, which ask about every entry.
            if (!shape.placeable) return;
            BoundsGrid::Item item;
            item.lo = shape.centre - shape.bounds - glm::vec3(kRaySlack);
            item.hi = shape.centre + shape.bounds + glm::vec3(kRaySlack);
            item.always = shape.kind == QueryShape::Kind::Heightfield;
            items.push_back(item);
            m_entryOfItem.push_back(at);
            m_largestTarget = std::max(m_largestTarget, largestAbsolute(shape.centre) + largestAbsolute(shape.bounds));
        });
    m_grid.Build(std::move(items));
}

PhysicsSystem::RayHit PhysicsQueryIndex::Raycast(const glm::vec3& origin, const glm::vec3& direction, float maxDistance, const QueryFilter& filter) {
    m_stats = {};
    if (!m_registry) return {};
    return raycastQuery(IndexSource{*this, *m_registry}, origin, direction, maxDistance, filter);
}

void PhysicsQueryIndex::RaycastAll(const glm::vec3& origin, const glm::vec3& direction, float maxDistance, const QueryFilter& filter,
                                   std::vector<PhysicsSystem::RayHit>& out, size_t maxHits) {
    m_stats = {};
    if (m_registry) raycastAllQuery(IndexSource{*this, *m_registry}, origin, direction, maxDistance, filter, out, maxHits);
}

void PhysicsQueryIndex::OverlapSphere(const glm::vec3& centre, float radius, std::vector<entt::entity>& outEntities, const QueryFilter& filter) {
    m_stats = {};
    if (m_registry) overlapSphereQuery(IndexSource{*this, *m_registry}, centre, radius, outEntities, filter);
}

void PhysicsQueryIndex::OverlapShape(const PhysicsShape& shape, std::vector<entt::entity>& outEntities, const QueryFilter& filter) {
    m_stats = {};
    if (m_registry) overlapShapeQuery(IndexSource{*this, *m_registry}, shape, outEntities, filter);
}

void PhysicsQueryIndex::OverlapShapeHits(const PhysicsShape& shape, std::vector<PhysicsSystem::OverlapHit>& out, const QueryFilter& filter) {
    m_stats = {};
    if (m_registry) overlapShapeHitsQuery(IndexSource{*this, *m_registry}, shape, out, filter);
}

void PhysicsQueryIndex::OverlapPoint(const glm::vec3& point, std::vector<entt::entity>& outEntities, const QueryFilter& filter) {
    m_stats = {};
    if (m_registry) overlapPointQuery(IndexSource{*this, *m_registry}, point, outEntities, filter);
}

void PhysicsQueryIndex::ShapeCastAll(const PhysicsShape& shape, const glm::vec3& motion, const QueryFilter& filter, const ShapeCastOptions& options,
                                     std::vector<ShapeCastHit>& out, size_t maxHits) {
    m_stats = {};
    if (m_registry) shapeCastAllQuery(IndexSource{*this, *m_registry}, shape, motion, filter, options, out, maxHits);
}

ShapeCastHit PhysicsQueryIndex::ShapeCast(const PhysicsShape& shape, const glm::vec3& motion, const QueryFilter& filter, const ShapeCastOptions& options) {
    std::vector<ShapeCastHit> hits;
    ShapeCastAll(shape, motion, filter, options, hits, 1);
    return hits.empty() ? ShapeCastHit{} : hits.front();
}

bool PhysicsQueryIndex::IsGrounded(const glm::vec3& footPosition, float distance, const QueryFilter& filter) {
    m_stats = {};
    return m_registry && isGroundedQuery(IndexSource{*this, *m_registry}, footPosition, distance, filter);
}

} // namespace Supersonic
