#pragma once

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include <entt/entt.hpp>

#include "core/NavGrid.hpp"

namespace Supersonic {

class ConvexHullCache;
class FlowFieldCache;
class Heightfield;
class NavObstacles;
class WorldShapes;

// What StampColliders may be asked beyond "every box and sphere that is not a trigger", all of it off by default:
// a call that passes none of this stamps exactly the cells it always did (a test holds the grid's hash).
//
// At NAMESPACE scope and not nested in NavSystem, because it is the default argument of a member function of NavSystem
// and a nested class's default member initializers cannot be used there under clang (the reading ConvexDecomposition::Options
// documents); MSVC accepts the nested form and clang does not.
struct NavStampOptions {
    // WHICH COLLIDERS STAMP, by CollisionLayer: a collider is stamped when its layer shares a bit with this mask.
    // ALL ONES IS NO FILTER, so a collider on layer 0 (which `0 & anything` would drop) is stamped by the default and
    // by an explicit all-ones mask alike; any other mask is read as bits, and zero stamps nothing. This is the
    // layer a collider is ON, not what it collides with: a nav grid asks "what is solid ground-level scenery", which
    // is a thing about the collider and not about its filter against another.
    uint32_t layerMask{0xFFFFFFFFu};

    // THE HEIGHT WINDOW, in world units along the axis the grid does not lie in (y for XZ, z for XY): the span a
    // walker occupies, feet to head. A collider is stamped when the world box around it OVERLAPS this window - the
    // open interval, so a floor whose top is exactly at minHeight (a unit standing on it) and a bridge whose
    // underside is exactly at maxHeight (a unit walking beneath it) do not block. This is what lets a floor slab and a
    // bridge deck share cells with the road under them without either walling it.
    //
    // The defaults are minus and plus infinity: every collider overlaps them, so there is no window. NaN is no
    // window either (every comparison with it is false, so nothing is excluded); say infinity when you mean it.
    // AN INFINITE BOUND IS NOT COMPARED AT ALL, so even a collider whose own height is infinite (an entity whose
    // position has blown up) is stamped by the default, as it was by the call that read no height; a bound that is
    // finite sorts it out (a collider at plus infinity is above any window with a finite top).
    float minHeight{-std::numeric_limits<float>::infinity()};
    float maxHeight{std::numeric_limits<float>::infinity()};

    // CAPSULES stamped as the box around them (the footprint the capsule's world bounding box covers, rotated by
    // the entity), because some games' level geometry is capsules (a pillar, a rail). Off, because a capsule is
    // usually a character and walling the ground under one traps the units around it.
    bool capsules{false};

    // HULLS stamped as the box around their mesh's bounds, when the caller hands the cache that built them. Null (the
    // default) stamps no hull: the nav grid does not own a hull cache and this function takes the registry by const
    // reference, so the cache is the caller's to give (ConvexHullCache::For(registry) is the engine's one). A hull
    // that names its own source uses it; one that names none is the entity's own mesh; one that cannot be built (a
    // missing file, a flat sheet) stamps nothing and is not an error.
    ConvexHullCache* hulls{nullptr};

    // TRIANGLE-MESH COLLIDERS (MeshColliderComponent) are stamped by default, as boxes and spheres are, and this is the one
    // thing they need that a box does not: which of their triangles are GROUND. A triangle that faces up (up being the axis the
    // grid does not lie in; either way when the collider is double-sided) and whose rise over run is at most this many
    // thousandths is what a unit walks on and never blocks; every other triangle does. 1036 is 46 degrees, the
    // CharacterController's default floor angle, so that an exact 45 degree tile is ground; 1000 is 45 degrees and 577 is 30, as
    // NavTerrainOptions counts it.
    static constexpr uint32_t kDefaultMeshSlopeThousandths = 1036;
    uint32_t meshSlopeLimitThousandths{kDefaultMeshSlopeThousandths};
};

// What StampHeightfield may be told (HS4). With the defaults nothing is too steep and nothing is under water, so nothing is
// blocked: a game names the two limits its units have. At namespace scope, as NavStampOptions is.
struct NavTerrainOptions {
    static constexpr uint32_t kNoSlopeLimit = 0xFFFFFFFFu;
    static constexpr int32_t kNoWater = std::numeric_limits<int32_t>::min();

    // Ground STEEPER than this cannot be walked: rise over run in thousandths, so 1000 is 45 degrees and 577 is 30. Exactly at the
    // limit it can.
    uint32_t slopeLimitThousandths{kNoSlopeLimit};
    // Ground BELOW this world height, in whole millimetres, cannot be walked. A point exactly at it can.
    int32_t waterLevelMm{kNoWater};
    // How a cell is read. 0: a cell wholly on the terrain is judged by the terrain's own triangles, so that no sample is stepped
    // over, and a cell only partly on it in ceil(cellSize / terrain spacing) squares a side. A number: every cell in that many
    // squares a side, which can step over a sample between their corners. Either way at most 16 squares a side.
    uint32_t samplesPerCell{0};
    // Terrains on a layer sharing no bit with this are skipped by StampHeightfields; all ones is no filter.
    uint32_t layerMask{0xFFFFFFFFu};
};

// A route as a game asks for it: from where a unit stands to where it wants to be, in world positions, with everything the
// search and the smoothing made kept so a caller can draw, count or follow any of it. At NAMESPACE scope, as NavStampOptions is.
struct NavRoute {
    // False when nothing was found: a position outside the grid, one on a wall, or a goal walled off from the start. Every
    // list below is then empty and `cost` is NavGrid::kUnreachable.
    bool found{false};

    // What the route costs, as NavGrid::Path::cost says it: the sum of `step * Cost(the cell left)` over the cells the search
    // walked (the cells below, not the smoothed ones: smoothing never makes it dearer, test_nav holds that).
    uint32_t cost{NavGrid::kUnreachable};

    std::vector<NavGrid::Cell> cells;       // the search's path, start to goal inclusive: NavGrid::FindPath's
    std::vector<NavGrid::Cell> smoothed;    // the same path pulled taut: NavGrid::Smooth of `cells`, a subsequence of it
    std::vector<glm::vec3> waypoints;       // the middles of `smoothed`: where to walk, in order; the first is the start CELL's middle

    uint32_t expanded{0};                   // what the search did (NavGrid::Path's), for a game that watches its own budget
    uint32_t generated{0};
};

// The two things a nav grid needs from the world: what is in the way, and a
// way to look at it.
//
// Separate from NavGrid because neither of them is a search. Stamping walks a
// registry and Draw walks a shape list; the grid itself is arithmetic over
// integers, and keeping it that way is what lets the part that goes quietly
// wrong be checked without a scene.
//
// DELIBERATELY NOT A COMPONENT, and that is the decision this file exists to
// record. A nav grid could be authored on an entity, serialised, shown in the
// inspector - about five sites per field, on the engine's own reckoning - and
// nothing in either game in front of this engine would read it. Wolf Brigade
// is a lane RTS whose units walk lanes; HUSK brings nine hundred lines of its
// own navigation. So a game OWNS a NavGrid, the way it owns its match state,
// and puts it in the oracle through StateHash::RegisterContributor. If a scene
// ever needs to author one, that is the commit that adds the component, and it
// will have a caller to shape it.
class NavSystem {
public:
    // Marks every cell a collider covers as blocked.
    //
    // Boxes and spheres, because those are the shapes a level is blocked out
    // with. Capsules and hulls are not stamped unless `options` asks: a
    // capsule is usually a character - a thing that MOVES, and blocking the
    // grid under it would wall units in behind each other - and a hull is a
    // mesh whose footprint is a projection problem rather than a lookup, so
    // when asked for it is the box around its bounds (conservative, like every
    // shape here). A nav grid describes the level, not its inhabitants, and
    // `options` is how a game whose level IS capsules and hulls says so.
    //
    // `options` also filters by collision layer and by a height window (see
    // NavStampOptions); the default is no filter, and the same cells as ever.
    //
    // TRIGGERS ARE SKIPPED, whatever the shape. A trigger volume exists to be
    // walked into. So is an inactive entity (core/Activation.hpp).
    //
    // A TRIANGLE-MESH COLLIDER (MeshColliderComponent, HP11) is read triangle by
    // triangle, with the same layer mask, height window (each face cut to it),
    // trigger and activation rules. What is different is forced by a mesh being a
    // surface: a triangle that is ground (faces up and no steeper than
    // options.meshSlopeLimitThousandths) never blocks, and every other one blocks
    // each cell its footprint crosses, cells being [x, x + 1) in cell units (a
    // wall has no thickness, so no cell centre is ever inside it). A flat face at
    // head height that faces up (a table top) is ground to this rule, its sides
    // are not; a closed shape wider than two cells leaves enclosed cells open,
    // which no path reaches, unless its bottom face is in the window. A mesh on an
    // entity with another collider is not read, as the solver does not collide it.
    // The mesh is loaded through the registry's MeshColliderCache.
    //
    // A COMPOUND COLLIDER (HP12) that the solver uses is stamped part by part, each as the single collider of its shape would be, with the part's own layer and
    // trigger flag (a capsule part only with `options.capsules`).
    //
    // Additive: it blocks cells and never clears one, so several calls compose
    // and the caller decides when to start again with Fill. Returns how many
    // cells it blocked that were not already blocked.
    static uint32_t StampColliders(const entt::registry& registry, const NavBounds& bounds,
                                   NavGrid& grid, const NavStampOptions& options = NavStampOptions{});

    // ---- Terrain (HS4) --------------------------------------------------------
    //
    // Blocks the cells of an XZ grid over ground a unit cannot stand on: steeper than the slope limit or below the water level
    // of `options`. The terrain is `field` placed by `world` as the solver places it (translation, the directions of the matrix's
    // columns, its LARGEST column length as the one scale), and it must be upright: a tilted or mirrored terrain stamps nothing
    // and says so in the log. It only ever blocks, and returns how many cells it blocked (a cell already a wall is not counted).
    //
    // Heights are quantised to whole millimetres and slopes compared in integers. With samplesPerCell 0, a cell wholly on the
    // terrain is judged by the triangles the solver collides that share some of it (more than an edge or a point), whatever the
    // offset, cell size or turn of the grid against the terrain: one too steep stops it, and so does one with ground below the
    // water inside the cell. A cell only partly on the terrain, and every cell when samplesPerCell is a number, is read in k x k
    // squares instead, the heights read once at their corners, each square cut in two as the terrain mesh cuts its cells; only
    // triangles wholly on the terrain are judged, so a cell off the terrain, or touching it only at an edge, is left as it is,
    // and a sample between the corners of such a cell can be stepped over.
    //
    // An XY grid stamps nothing: a terrain is a ground plane.
    static uint32_t StampHeightfield(const NavBounds& bounds, const Heightfield& field, const glm::mat4& world, NavGrid& grid,
                                     const NavTerrainOptions& options = {});

    // StampHeightfield for every terrain the solver would collide: a heightfield collider with a world transform, no box, capsule
    // or sphere collider on the same entity, not a trigger, not switched off and on the layer mask. UpdateWorldTransforms first,
    // as for StampColliders. The grids are read through HeightfieldCache::Read, so nothing is kept that was not there. A mesh
    // collider on the same entity changes nothing (the solver collides the heightfield); one on its own is not a terrain.
    static uint32_t StampHeightfields(entt::registry& registry, const NavBounds& bounds, NavGrid& grid,
                                      const NavTerrainOptions& options = {});

    // How much of a collider's footprint a cell must contain before the cell
    // counts as blocked... is a question this deliberately does not ask. A cell
    // whose CENTRE is inside the footprint is blocked, which is the cheap and
    // predictable rule; anything finer needs an agent radius to be meaningful,
    // and no caller has one yet.
    //
    // The consequence is written down rather than hidden: a wall thinner than
    // a cell can fall between two centres and not block anything. Choose a
    // cell size smaller than the thinnest wall in the level.
    static bool CellIsInsideBox(const NavBounds& bounds, uint32_t x, uint32_t y,
                                const glm::vec3& worldCenter, const glm::vec3& halfExtents);

    // ---- Putting a grid in the oracle ---------------------------------------
    //
    // A game OWNS its grid (the class comment above), so the state hash cannot find it. A wall placed on one tick in a
    // recording and on another in its replay changes no component and moves no body, so the replay reproduces itself while the
    // map is not the map that was recorded - until a unit walks into the difference, which can be minutes later. These three
    // put the grid into the oracle through the mechanism a game's own state already uses (StateHash::RegisterContributor), so
    // that no game writes it again:
    //
    //   Publish(registry, "Nav", &grid)    names a grid in the registry's context. A POINTER and never an owner: the game owns
    //                                      the grid and keeps it alive while it is published; null withdraws the name.
    //   RegisterContributor("Nav")         once, at start-up, before the first recording or replay: the oracle then folds in
    //                                      the grid published under that name (NavGrid::Hash: every cost, the goals, and whether
    //                                      the field still matches them). A name nothing is published under folds nothing.
    //   Published(registry, "Nav")         what a name holds, or null.
    //
    // The cost of a hash is one pass over the grid (about 2.5 ms for a million cells, measured on the cloud box, and more on a busy one: a million cells is a few milliseconds, not one), paid at a checkpoint, which is a
    // second or so of game time apart in a recording; never per tick by the engine. Registering a contributor changes every hash
    // the world makes from then on (the count of contributors is part of it), so a game registers it for the runs it records AND
    // the runs it replays, as it does for anything of its own. The engine registers nothing: with no game calling this, every
    // hash, recording and checkpoint is what it was.
    static void Publish(entt::registry& registry, const std::string& name, const NavGrid* grid);
    static const NavGrid* Published(const entt::registry& registry, const std::string& name);

    // False when a contributor of that name is already registered (StateHash::RegisterContributor's rule).
    static bool RegisterContributor(const std::string& name);

    // The same for a game whose map is a NavCostMap and whose fields come from a FlowFieldCache (HS3): each is a pointer under a
    // name, kept alive by the game, null to withdraw, and the contributor of that name folds in whatever is published under it,
    // the grid first, then the map (NavCostMap::Hash: size, costs and change count), then the cache (FlowFieldCache::Hash). A
    // name with only a grid folds exactly what it did before.
    static void PublishCostMap(entt::registry& registry, const std::string& name, const NavCostMap* map);
    static const NavCostMap* PublishedCostMap(const entt::registry& registry, const std::string& name);
    static void PublishFlowFields(entt::registry& registry, const std::string& name, const FlowFieldCache* cache);
    static const FlowFieldCache* PublishedFlowFields(const entt::registry& registry, const std::string& name);

    // The obstacles standing on a grid (HS4), folded in after the cache (NavObstacles::Hash: what an unstamp will read).
    static void PublishObstacles(entt::registry& registry, const std::string& name, const NavObstacles* obstacles);
    static const NavObstacles* PublishedObstacles(const entt::registry& registry, const std::string& name);

    // ---- Finding and showing a route -----------------------------------------
    //
    // FindRoute is the whole pipeline in one call, for a game that has world positions and wants world positions back:
    // each end is put in its cell (NavBounds::CellAt, so the position's height in the plane's normal is ignored), the path is
    // searched (NavGrid::FindPath), pulled taut (NavGrid::Smooth) and turned into places (NavBounds::CellCenters). A position
    // outside the grid is not found, as a cell outside it is. The exact positions are NOT in the result: the first waypoint is the
    // middle of the start's cell and the last the middle of the goal's, and a unit that wants to finish on the very point it was
    // sent to replaces the last one itself.
    //
    // It reads the costs as they are now and never the field, as FindPath does, and changes nothing. `buffers` is FindPath's
    // scratch (null allocates for the one call).
    static NavRoute FindRoute(const NavGrid& grid, const NavBounds& bounds, const glm::vec3& from, const glm::vec3& to,
                              NavGrid::PathBuffers* buffers = nullptr);

    // Draws a list of cells as a route: a line from the middle of each cell to the middle of the next, and a ring of twelve
    // segments, a third of a cell across, round the middle of the last (so which end is the goal can be read). Call it twice to
    // show what smoothing did, once for NavRoute::cells and once for NavRoute::smoothed, in two colours. Nothing for an empty
    // list; the ring alone for one cell. The ring lies in the grid's plane, as Draw's own marks do.
    static void DrawPath(const NavBounds& bounds, const std::vector<NavGrid::Cell>& cells, WorldShapes& shapes,
                         const glm::vec4& colour = glm::vec4(1.0f, 0.85f, 0.2f, 0.95f));

    // Draws the grid into the world, for looking at rather than for shipping.
    //
    // Blocked cells get a cross, the outline gets a box, and where a field has
    // been built each passable cell gets a short line pointing the way it
    // flows. Lines only, because that is all WorldShapes has and all any of
    // this needs - see its header for why a filled shape is a different and
    // much larger problem.
    //
    // `stride` draws every nth cell, because a two-hundred-square grid is
    // forty thousand crosses and a viewport full of noise.
    static void Draw(const NavGrid& grid, const NavBounds& bounds, WorldShapes& shapes,
                     uint32_t stride = 1);
};

} // namespace Supersonic
