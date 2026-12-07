#pragma once

#include <cstdint>

#include <glm/glm.hpp>

#include "core/CollisionHull.hpp"
#include "core/CollisionSAT.hpp"
#include "core/Components.hpp"

namespace Supersonic {

// A tilemap as something solid (card S35): the pure half, registry-free and Vulkan-free like Heightfield, which is its template.
//
// THE SHAPE OF THE PROBLEM. A tilemap is up to 65,536 unit cells and a body touches a handful of them. So the collider is ONE static proxy (the
// map's bounds) whose narrowphase asks only the cells under the shape (CellRange, and TileGrid::ForEachCandidate for anything that walks them), and
// each cell is one of four shapes the table says (TileShape): nothing, a unit cube, a quarter-cell slab, or a 45 degree triangular prism. The
// narrowphase is the solver's own (CollideObbObb, CollideCapsuleObb, CollideHullHull, CollideCapsuleHull): a cell is a box or a hull and is
// collided as one, so there is no tile-specific contact geometry to be wrong. What this module adds is what a ROW of boxes cannot have:
//   * THE SEAM RULE. A contact on a face that a solid neighbour covers is not a contact (a box sliding over two flat cells picks the second
//     cell's near vertical face as its smallest axis and stops dead, which is the ghost collision a row of separate box colliders has). A
//     contact AT such a face that leans out of it (a round shape's contact with the corner of the next cell, which is that cell's closest point
//     to a shape that is over the neighbour) is not kept either: the neighbour has the shape's own foot, and the corner as a second, off-centre
//     support turned a ball that landed past a seam (ApplySeamRule still projects such a hit, for the shape cast). A shape that is SUNK past the surface near
//     a seam (its centre under the floor: a fast small body ends a step there, the step integrating before it collides) has the shared face as
//     its cheapest way out of every cell, and with every cell refusing it would have no contact at all and fall through; a call that touches
//     nothing therefore asks the refused Solid cells again as cells with their covered sides pushed out (collideCell), and gets the way out
//     through what is exposed, as one static box would give.
//   * THE SPREAD. Cells are never merged, so a body that straddles several of them gets up to four contacts from EACH. They are reduced to four
//     that SPREAD across the run (Manifold::Finish), and not to the four that were met first, which would hold a box by one end of it with its
//     centre of mass outside them.
//
// SPACE. Everything here is in the map's own space, which is TilemapSystem's: cell (column, row) is the unit square from (column, -(row + 1)) to
// (column + 1, -row) (row 0 hangs from the origin and the map runs +x and down -y), extruded along z by `thickness` and centred on the plane z = 0.
// The caller takes the other shape in (and the normals and points back out), as PhysicsSystem does for a heightfield. Normals point OUT of the
// surface, toward the shape.
//
// DETERMINISM. A pure function of (cells, table, the shape): cells are walked in row-major order, the contacts of a cell are added in the
// order the narrowphase made them, every tie is broken by that order (the candidate's index), and the arithmetic is + - * / and sqrt only.
class TileGrid {
public:
    // The cell the contact came from, as row * width + column; kNoCell for a contact that is not from a cell.
    static constexpr uint32_t kNoCell = 0xFFFFFFFFu;

    // A contact whose normal is within this cosine (about 8 degrees) of a face that a solid neighbour covers is on an internal face.
    static constexpr float kSeamCos = 0.99f;

    // How far from a covered face's plane (in cell units) a contact position still counts as being on it.
    static constexpr float kSeamReach = 0.02f;

    // What a cell is: its shape and the flips that orient a slope.
    struct ShapeInfo {
        TileShape shape{TileShape::Empty};
        bool flipH{false};
        bool flipV{false};
    };

    // The shape of one cell. Empty for an empty cell, a cell outside the map, and an index the table says Empty for; an empty table and an index
    // past the table's end are Solid, and so is a table entry that is not one of the four shapes (a map that falls through the floor because
    // of a byte nobody wrote is worse than one that is solid where it should not be).
    static ShapeInfo ShapeAt(const TilemapComponent& map, const TilemapColliderComponent& collider, uint32_t column, uint32_t row);

    // The map's box in its own space: x from 0 to width, y from -height to 0, z within half the thickness of the plane. A map that is not
    // collidable (see Valid) has the empty box at the origin.
    static glm::vec3 LocalMin(const TilemapComponent& map, const TilemapColliderComponent& collider);
    static glm::vec3 LocalMax(const TilemapComponent& map, const TilemapColliderComponent& collider);

    // Whether the map can collide at all: at least one cell, within the cap, and a thickness that is a positive number.
    static bool Valid(const TilemapComponent& map, const TilemapColliderComponent& collider);

    // The cells a local x/y box overlaps, clamped to the map (the box's edges belong to the cells they touch). False for a box wholly off the
    // map and for one with a NaN edge. At most (box width in cells + 2) x (box height in cells + 2): what makes a body's cost the cells under
    // it and not the map's size.
    static bool CellRange(const TilemapComponent& map, glm::vec2 localMin, glm::vec2 localMax, uint32_t& column0, uint32_t& row0,
                          uint32_t& column1, uint32_t& row1);

    // Every NON-EMPTY cell a local box reaches, row-major, as visit(column, row, ShapeInfo): the order the narrowphase walks them in, and the
    // one X1's sweep and S22a's outline drawing use, so that none of them knows how a cell is encoded. A box that cannot reach the slab in z
    // visits nothing.
    template <typename Visitor>
    static void ForEachCandidate(const TilemapComponent& map, const TilemapColliderComponent& collider, const glm::vec3& localMin,
                                 const glm::vec3& localMax, Visitor&& visit) {
        if (!Valid(map, collider)) return;
        const float half = collider.thickness * 0.5f;
        if (!(localMax.z >= -half && localMin.z <= half)) return;
        uint32_t column0 = 0, row0 = 0, column1 = 0, row1 = 0;
        if (!CellRange(map, glm::vec2(localMin.x, localMin.y), glm::vec2(localMax.x, localMax.y), column0, row0, column1, row1)) return;
        for (uint32_t row = row0; row <= row1; ++row) {
            for (uint32_t column = column0; column <= column1; ++column) {
                const ShapeInfo info = ShapeAt(map, collider, column, row);
                if (info.shape != TileShape::Empty) visit(column, row, info);
            }
        }
    }

    // The exact convex shape of one cell, which the narrowphase, the queries and the shape cast all use: an oriented box (a Solid cell, or the
    // slab of a OneWayTop) or a hull instance (a Slope45). False for an empty cell and for a thickness that makes a hull with no volume.
    struct CellShape {
        bool box{true};
        CollisionSAT::Obb obb;
        CollisionHull::Instance hull;
    };
    static bool CellShapeOf(const TilemapColliderComponent& collider, uint32_t column, uint32_t row, const ShapeInfo& info, CellShape& out);

    // THE SEAM RULE for one contact normal on one cell: whether it points out of a face that a solid neighbour covers, within kSeamCos. A Solid
    // neighbour covers the face it shares; so does a Slope45 whose leg lies on it. The faces a cell can have covered are its four (a Solid), its
    // left, right and top (a OneWayTop: its underside faces the air of its own cell) and the two legs of a slope.
    static bool IsSeamNormal(const TilemapComponent& map, const TilemapColliderComponent& collider, uint32_t column, uint32_t row,
                             const ShapeInfo& info, const glm::vec3& normal);

    // THE SEAM RULE for one contact (a cell, where it is, which way it points): false when the contact is no contact (its normal points out of a covered face, within
    // kSeamCos); otherwise true, with `normal` corrected: for every covered face the position lies on (within kSeamReach), the part of the normal that points out of that
    // face is removed and what is left made unit, so that a round shape's contact with the corner of the next cell leans no way a flat floor would not. False too when
    // nothing is left of it. The narrowphase applies it to every contact it makes; the shape cast applies it to its hit.
    static bool ApplySeamRule(const TilemapComponent& map, const TilemapColliderComponent& collider, uint32_t column, uint32_t row, const ShapeInfo& info,
                              const glm::vec3& position, glm::vec3& normal);

    // Which of a cell's faces a neighbour covers, as a mask (bit 0 left, 1 right, 2 top, 3 bottom): what the debug view leaves undrawn, because a face that is covered is not a surface.
    static unsigned CoveredFaces(const TilemapComponent& map, const TilemapColliderComponent& collider, uint32_t column, uint32_t row, const ShapeInfo& info);

    // Whether a local point is inside a cell's solid, and which cell. A point exactly on the line between two cells belongs to the cell on its RIGHT and BELOW (the left face and the top
    // of a solid cell are in it; its right face, its underside and its bottom-right corner are not, unless the cell beside or below is solid too): the range of cells for a point is the
    // one cell its floor falls in.
    static bool ContainsPoint(const TilemapComponent& map, const TilemapColliderComponent& collider, const glm::vec3& point,
                              uint32_t* cell = nullptr);

    // ---- Contacts -----------------------------------------------------------------------------------------------------------------

    struct Contact {
        glm::vec3 position{0.0f};
        glm::vec3 normal{0.0f, 1.0f, 0.0f};

        // Negative for a speculative contact: the shape is APART by that much and near enough to close the gap inside a step.
        float penetration{0.0f};

        // The cell it came from (row * width + column), which a controller and a query use to learn what it touched.
        uint32_t cell{kNoCell};
    };

    // The contacts of one pair, in two stages. Add collects candidates (up to kCandidates; the same point with the same normal is one, the
    // deeper kept; a list that is full is first REDUCED to what Finish would keep of it, so that no body is held by only the cells that were
    // walked first); Finish decides what they MEAN and reduces them to at most four. `count`, `points` and `speculative` are meaningful only
    // after Finish.
    struct Manifold {
        static constexpr int kCandidates = 32;

        int count{0};
        Contact points[CollisionSAT::kMaxContactPoints];

        // True when NOTHING is touching and the single point kept is the nearest gap, which the shape may still cross this step.
        bool speculative{false};

        void Add(const Contact& contact);
        void Finish();

        // The shape's own reference point (its centre), which a speculative contact is placed at: the solver brakes a body that is about to land by applying one impulse
        // at the contact's position, and an impulse through the body's centre does not turn it. The cell narrowphases answer a gap with a point between the shapes'
        // centres, which for a body about to land across several cells is off to one side of it; a flat body dropped on a floor of tiles landed tilted by it. The Collide
        // functions set it from the shape they were given if the caller has not (a hull of several pieces is told by the caller, whose centre is the body's).
        glm::vec3 reference{0.0f};
        bool hasReference{false};

        // How many candidates are held (before Finish: the merge is applied, and a full list has been reduced).
        int candidates() const { return m_count; }

    private:
        void Compact();

        Contact m_candidates[kCandidates];
        int m_count{0};
    };

    // What one body brings to a OneWayTop cell, in the map's own units (cells, grid units a second): the mover's velocity and spin and where the spin is about, the
    // map's own (a kinematic map that moves: a lift of one-way cells), the step, how deep the mover may begin the step inside the slab and the speed above which it is
    // rising (OneWay::AcceptsContact). The rule asks about the mover's velocity RELATIVE to the surface at the contact, which is the mover's there less the map's
    // there (each body's velocity at a point is its centre's plus its spin crossed with the arm). Inactive unless `active`.
    struct OneWayInput {
        bool active{false};
        glm::vec3 moverVelocity{0.0f};      // of the mover's centre
        glm::vec3 moverSpin{0.0f};          // its spin, in the map's axes, about moverCentre
        glm::vec3 moverCentre{0.0f};
        glm::vec3 surfaceVelocity{0.0f};    // of the map's centre, as the solver takes it (zero for a map that nobody moves)
        glm::vec3 surfaceSpin{0.0f};
        glm::vec3 surfaceCentre{0.0f};
        float dt{0.0f};
        float embedLimit{0.0f};
        float riseSpeed{0.01f};             // OneWay::kRiseSpeed, in the map's units
    };

    struct Options {
        // The speculative margin, as CollisionSAT's: a gap up to this still gives a contact, with a negative penetration.
        float margin{0.0f};

        // PhysicsSettings::stableContactOrder, handed to CollideHullHull.
        bool stableContactOrder{false};

        // False turns the seam rule off (the tests' control: with it off a box catches on the seams of a flat floor).
        bool seamRule{true};

        OneWayInput oneWay;

        // Cells (row * width + column) the narrowphase leaves out of its walk: what a cast asks when it has refused a cell of the map and goes on to the cells behind it
        // (ShapeCastOptions::acceptPart). A left-out cell still counts as a neighbour to the seam rule (the cells that are refused are one-way slabs, which cover nothing).
        // Null and 0 for every caller that is not that.
        const uint32_t* skipCells{nullptr};
        int skipCount{0};
    };

    // The shape against the cells under it, ADDED to `out` (a hull of several pieces calls CollideHull once per piece against one manifold).
    // The caller calls out.Finish() when every shape has been added. A box is an oriented box in the map's space; a capsule is a segment and a
    // radius (a sphere is equal ends); a hull is placed in the map's space (CollisionHull::MakeInstance with the transform composed in).
    static void CollideObb(const TilemapComponent& map, const TilemapColliderComponent& collider, const CollisionSAT::Obb& box,
                           const Options& options, Manifold& out);
    static void CollideCapsule(const TilemapComponent& map, const TilemapColliderComponent& collider, const glm::vec3& a, const glm::vec3& b,
                               float radius, const Options& options, Manifold& out);
    static void CollideHull(const TilemapComponent& map, const TilemapColliderComponent& collider, const CollisionHull::Instance& hull,
                            const Options& options, Manifold& out);

    // The nearest solid along a local-space ray (`direction` unit length): the cells are walked in the order the ray crosses them (a grid
    // walk in the map's plane with the z slab, Amanatides and Woo) and each is tested exactly (a box slab, a OneWayTop slab, a slope's prism),
    // so the first cell that is hit is the nearest. A ray that begins inside a solid reports distance 0, the normal opposite the ray and
    // `startsInside`. A hit at exactly `maxDistance` counts. `cell` is the cell hit.
    static bool Raycast(const TilemapComponent& map, const TilemapColliderComponent& collider, const glm::vec3& origin,
                        const glm::vec3& direction, float maxDistance, float& outDistance, glm::vec3& outNormal,
                        bool* outStartsInside = nullptr, uint32_t* outCell = nullptr);
};

} // namespace Supersonic
