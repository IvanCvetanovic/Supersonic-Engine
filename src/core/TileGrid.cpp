#include "core/TileGrid.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include "core/OneWay.hpp"
#include "core/RayGeometry.hpp"
#include "core/TilemapSystem.hpp"

namespace Supersonic {

namespace {

// How close two contacts have to be, and how well their normals have to agree, to be the same one (Heightfield's rule, with the normal added: two cells'
// contacts at one point with different normals are the two faces of a corner, not one contact reported twice).
constexpr float kSamePointSquared = 1.0e-8f;
constexpr float kSameNormalCos = 1.0f - 1.0e-6f;

// A run is FLAT when every candidate's normal is within this of the first's (a length, which for unit normals is the angle in radians: 20 milliradians, about a
// degree). The card's first number was 1e-4, and it was measured too tight: a body resting on a floor of cells is not exactly level (the solver leaves a few
// milliradians), and the narrowphase answers with the body's own face axis for some cells and the cell's for others, so the normals of one resting face differ by the
// body's tilt. At 1e-4 that resting crate was "not flat" on and off, was reduced to its deepest four instead of a spread, and was kicked awake every few seconds.
// A slope meeting a flat cell differs by 45 degrees, far past it.
constexpr float kFlatRun = 0.02f;

// Two depths this close (in cell units: a tenth of a millimetre of a cell a metre across) are equally deep, for choosing where the spread of a flat run starts.
constexpr float kDepthTie = 1.0e-4f;

// A cell's four faces, by the outward normal in the map plane and the neighbour across: left, right, top, bottom. A row is counted downwards, so the cell
// above is the row before.
constexpr int kLeft = 0, kRight = 1, kTop = 2, kBottom = 3;
constexpr int kFaceColumn[4] = {-1, 1, 0, 0};
constexpr int kFaceRow[4] = {0, 0, -1, 1};
constexpr float kFaceNormalX[4] = {-1.0f, 1.0f, 0.0f, 0.0f};
constexpr float kFaceNormalY[4] = {0.0f, 0.0f, 1.0f, -1.0f};
constexpr int kOpposite[4] = {kRight, kLeft, kBottom, kTop};

bool finite3(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// The faces of a cell that a neighbour can cover (a bit each): a Solid has four, a OneWayTop its two sides and its top (its underside faces the air of its own
// cell), a slope its two legs, the vertical one on the side the flip names and the horizontal one at the bottom, or at the top for a ceiling.
unsigned coverable(const TileGrid::ShapeInfo& info) {
    switch (info.shape) {
    case TileShape::Solid: return 0xFu;
    case TileShape::OneWayTop: return (1u << kLeft) | (1u << kRight) | (1u << kTop);
    case TileShape::Slope45: return (1u << (info.flipH ? kLeft : kRight)) | (1u << (info.flipV ? kTop : kBottom));
    case TileShape::Empty: break;
    }
    return 0u;
}

// Whether the neighbour at (column, row) covers ITS face `face` completely: a Solid cell does, so does a slope whose leg lies on it. A OneWayTop covers a
// quarter of a face and nothing else here does.
bool covers(const TilemapComponent& map, const TilemapColliderComponent& collider, int column, int row, int face) {
    if (column < 0 || row < 0 || column >= static_cast<int>(map.width) || row >= static_cast<int>(map.height)) return false;
    const TileGrid::ShapeInfo info = TileGrid::ShapeAt(map, collider, static_cast<uint32_t>(column), static_cast<uint32_t>(row));
    if (info.shape == TileShape::Solid) return true;
    if (info.shape == TileShape::Slope45) return (coverable(info) & (1u << face)) != 0u;
    return false;
}

// The faces of this cell that a neighbour covers, as a mask.
unsigned coveredFaces(const TilemapComponent& map, const TilemapColliderComponent& collider, uint32_t column, uint32_t row, const TileGrid::ShapeInfo& info) {
    unsigned mask = 0u;
    const unsigned can = coverable(info);
    for (int face = 0; face < 4; ++face) {
        if ((can & (1u << face)) == 0u) continue;
        if (covers(map, collider, static_cast<int>(column) + kFaceColumn[face], static_cast<int>(row) + kFaceRow[face], kOpposite[face])) mask |= 1u << face;
    }
    return mask;
}

// The four slope prisms (FlipH and FlipV pick the variant), built ONCE from literals as function-local statics, as CollisionHull::UnitCube is: the unit
// cell's lower-right half, its mirrors, one unit deep and centred on z = 0.
const ConvexHull& slopeHull(bool flipH, bool flipV) {
    static const ConvexHull hulls[4] = {
        [] { ConvexHull h; h.Build(std::vector<glm::vec3>{{0, 0, -0.5f}, {1, 0, -0.5f}, {1, 1, -0.5f}, {0, 0, 0.5f}, {1, 0, 0.5f}, {1, 1, 0.5f}}); return h; }(),
        [] { ConvexHull h; h.Build(std::vector<glm::vec3>{{1, 0, -0.5f}, {0, 0, -0.5f}, {0, 1, -0.5f}, {1, 0, 0.5f}, {0, 0, 0.5f}, {0, 1, 0.5f}}); return h; }(),
        [] { ConvexHull h; h.Build(std::vector<glm::vec3>{{0, 1, -0.5f}, {1, 1, -0.5f}, {1, 0, -0.5f}, {0, 1, 0.5f}, {1, 1, 0.5f}, {1, 0, 0.5f}}); return h; }(),
        [] { ConvexHull h; h.Build(std::vector<glm::vec3>{{1, 1, -0.5f}, {0, 1, -0.5f}, {0, 0, -0.5f}, {1, 1, 0.5f}, {0, 1, 0.5f}, {0, 0, 0.5f}}); return h; }(),
    };
    return hulls[(flipH ? 1 : 0) + (flipV ? 2 : 0)];
}

// What the narrowphase of one pair needs to know once, and what a contact is checked against.
struct Context {
    const TilemapComponent& map;
    const TilemapColliderComponent& collider;
    const TileGrid::Options& options;
    TileGrid::Manifold& out;

    // What this call (one shape, or one piece of a hull) has handed to `out` that is not a gap, and the answers it would give if it had none (see collideCell).
    int touching{0};
    static constexpr int kStaged = 32;
    TileGrid::Contact staged[kStaged];
    int stagedCount{0};

    Context(const TilemapComponent& mapIn, const TilemapColliderComponent& colliderIn, const TileGrid::Options& optionsIn, TileGrid::Manifold& outIn)
        : map(mapIn), collider(colliderIn), options(optionsIn), out(outIn) {}
};

// THE SEAM RULE for one contact, given the faces of its cell that a neighbour covers (a mask). False: the normal points out of a covered face, so the contact is on
// an internal face and is not a contact. True: the normal is corrected where the contact lies ON a covered face (a round shape's contact with the corner of the next
// cell leans toward the shape's centre; it keeps its place and loses the part of its normal that points out of the face, so that a ball crosses a seam as it crosses a
// floor), and `corrected` says so. The shape cast keeps a corrected hit (the corner is where the nearest of its hits can be); the narrowphase does not keep a
// corrected CONTACT (addCell).
bool seamRule(unsigned covered, uint32_t column, uint32_t row, const glm::vec3& position, glm::vec3& normal, bool* corrected = nullptr) {
    if (covered == 0u) return true;
    for (int face = 0; face < 4; ++face) {
        if ((covered & (1u << face)) != 0u && normal.x * kFaceNormalX[face] + normal.y * kFaceNormalY[face] >= TileGrid::kSeamCos) return false;
    }
    const float fx = static_cast<float>(column);
    const float fy = -static_cast<float>(row);
    const float reach = TileGrid::kSeamReach;
    for (int face = 0; face < 4; ++face) {
        if ((covered & (1u << face)) == 0u) continue;
        const float outward = normal.x * kFaceNormalX[face] + normal.y * kFaceNormalY[face];
        if (!(outward > 0.0f)) continue;
        bool onFace = false;
        if (face == kLeft || face == kRight) {
            const float x = fx + (face == kRight ? 1.0f : 0.0f);
            onFace = std::fabs(position.x - x) <= reach && position.y >= fy - 1.0f - reach && position.y <= fy + reach;
        } else {
            const float y = fy - (face == kBottom ? 1.0f : 0.0f);
            onFace = std::fabs(position.y - y) <= reach && position.x >= fx - reach && position.x <= fx + 1.0f + reach;
        }
        if (!onFace) continue;
        normal.x -= outward * kFaceNormalX[face];
        normal.y -= outward * kFaceNormalY[face];
        if (corrected != nullptr) *corrected = true;
        const float length = glm::length(normal);
        if (!(length > 1.0e-3f)) return false;
        normal /= length;
    }
    return true;
}

// One cell's manifold, as contacts: the normal turned to point out of the cell (the narrowphase speaks from the first shape toward the second), the seam rule
// applied, a OneWayTop cell asked whether the mover may be stopped by it, and each point handed to the manifold (or, for `stage`, held back: see collideCell).
// Returns how many points were kept.
int addCell(Context& context, uint32_t column, uint32_t row, const TileGrid::ShapeInfo& info, const CollisionSAT::Manifold& found, bool flip, unsigned covered,
            bool stage = false) {
    if (!found.colliding || found.pointCount == 0) return 0;
    const glm::vec3 normal = flip ? -found.normal : found.normal;
    if (!finite3(normal)) return 0;

    int added = 0;
    for (int i = 0; i < found.pointCount; ++i) {
        TileGrid::Contact contact;
        contact.position = found.points[i].position;
        contact.normal = normal;
        contact.penetration = found.points[i].penetration;
        contact.cell = row * context.map.width + column;
        // A contact that the rule had to CORRECT is the corner of this cell as the next cell's shape sees it: the closest point of THIS cell to a shape that is over the
        // neighbour, on the face they share. It is the neighbour's to answer (it has the shape's own foot, straight below it), and a ball that was given the corner as a
        // second support, off-centre and shallower, was turned by the pair of them and kicked sideways, where one static box does neither. So it is not kept.
        bool corrected = false;
        if (!seamRule(covered, column, row, contact.position, contact.normal, &corrected) || corrected) continue;

        if (info.shape == TileShape::OneWayTop && context.options.oneWay.active) {
            const TileGrid::OneWayInput& one = context.options.oneWay;
            const glm::vec3 moverThere = one.moverVelocity + glm::cross(one.moverSpin, contact.position - one.moverCentre);
            const glm::vec3 surfaceThere = one.surfaceVelocity + glm::cross(one.surfaceSpin, contact.position - one.surfaceCentre);
            if (!OneWay::AcceptsContact(glm::vec3(0.0f, 1.0f, 0.0f), contact.normal, moverThere - surfaceThere, contact.penetration, one.dt, one.embedLimit, one.riseSpeed)) continue;
        }
        if (stage) {
            if (context.stagedCount < Context::kStaged) context.staged[context.stagedCount++] = contact;
        } else {
            context.out.Add(contact);
            if (contact.penetration >= 0.0f) ++context.touching;
        }
        ++added;
    }
    return added;
}

// A Solid cell with each side that a neighbour covers pushed out by that neighbour's own square: the cell with its seams taken out, which has no covered face to be the
// cheapest way out of it. The neighbour is a Solid or a slope whose leg lies on the face (a slope is not a square, and the extension takes in its empty half too: but the shape
// that asks is INSIDE this cell, near the face, and what the extension is for is the exits on the other sides, which the extension does not move; a probe with the slope left
// out had a ball sunk in a solid cell beside a slope's leg fall through, with no contact, from 0.1 of the leg). False when no side is covered.
bool seamlessCell(const TilemapComponent& map, const TilemapColliderComponent& collider, uint32_t column, uint32_t row, unsigned covered, CollisionSAT::Obb& out) {
    float low[2] = {static_cast<float>(column), -static_cast<float>(row) - 1.0f};
    float high[2] = {static_cast<float>(column) + 1.0f, -static_cast<float>(row)};
    bool any = false;
    for (int face = 0; face < 4; ++face) {
        if ((covered & (1u << face)) == 0u) continue;
        const int neighbourColumn = static_cast<int>(column) + kFaceColumn[face];
        const int neighbourRow = static_cast<int>(row) + kFaceRow[face];
        if (neighbourColumn < 0 || neighbourRow < 0 || neighbourColumn >= static_cast<int>(map.width) || neighbourRow >= static_cast<int>(map.height)) continue;
        any = true;
        switch (face) {
        case kLeft: low[0] -= 1.0f; break;
        case kRight: high[0] += 1.0f; break;
        case kTop: high[1] += 1.0f; break;
        default: low[1] -= 1.0f; break;
        }
    }
    if (!any) return false;
    out = CollisionSAT::Obb{};
    out.centre = glm::vec3((low[0] + high[0]) * 0.5f, (low[1] + high[1]) * 0.5f, 0.0f);
    out.halfExtent = glm::vec3((high[0] - low[0]) * 0.5f, (high[1] - low[1]) * 0.5f, collider.thickness * 0.5f);
    return true;
}

// One cell against the shape: `collide(cellShape)` is the narrowphase (it speaks for the shape and the margin), the contacts go through the seam rule and into the
// manifold.
//
// THE WAY OUT. The narrowphase of one cell takes the cheapest way out of THAT cell, and for a shape that is sunk past the surface near a seam (a small body that is fast
// for its size ends a step with its centre under the floor, because the step integrates before it collides) the cheapest way out of the cell is the face it shares with
// its neighbour. The seam rule refuses that face, rightly, and with every cell refusing the shape had NO contact and fell through a solid floor, where a single box has
// its top. So a Solid cell that answered with a real overlap and was refused entirely is asked once more as the cell with its covered sides pushed out (seamlessCell):
// the faces left are the ones that are exposed, and the way out is the nearest of those. That answer is HELD BACK (staged) and used only if nothing else of this call
// touches (flushStaged): where another cell holds the shape, the answer the refusal left is the one the tests have always pinned, and it is not changed by a second
// opinion that only agrees with it at more points. The seam rule is applied to the second answer too (the pushed-out sides lie along covered faces, so a way out
// through one of them is refused again, and a contact that is the same as one already there is merged by the manifold).
template <typename Collide>
void collideCell(Context& context, uint32_t column, uint32_t row, const TileGrid::ShapeInfo& info, const TileGrid::CellShape& cell, bool flip, Collide&& collide) {
    const CollisionSAT::Manifold found = collide(cell);
    if (!found.colliding || found.pointCount == 0) return;
    const unsigned covered = context.options.seamRule ? coveredFaces(context.map, context.collider, column, row, info) : 0u;
    if (addCell(context, column, row, info, found, flip, covered) > 0) return;
    if (covered == 0u || info.shape != TileShape::Solid) return;
    bool overlapping = false;
    for (int i = 0; i < found.pointCount; ++i) overlapping = overlapping || found.points[i].penetration >= 0.0f;
    if (!overlapping) return;
    TileGrid::CellShape wider;
    wider.box = true;
    if (!seamlessCell(context.map, context.collider, column, row, covered, wider.obb)) return;
    addCell(context, column, row, info, collide(wider), flip, covered, true);
}

// The held-back answers of collideCell, handed to the manifold when this call found nothing that touches.
void flushStaged(Context& context) {
    if (context.touching > 0) return;
    for (int i = 0; i < context.stagedCount; ++i) context.out.Add(context.staged[i]);
}

// The cells a world-axis box reaches, expanded by the margin, then each non-empty one that the options do not skip handed to `perCell`.
template <typename PerCell>
void walkCells(const TilemapComponent& map, const TilemapColliderComponent& collider, const TileGrid::Options& options, glm::vec3 low, glm::vec3 high, float margin, PerCell&& perCell) {
    if (!(margin >= 0.0f)) margin = 0.0f;
    low -= glm::vec3(margin);
    high += glm::vec3(margin);
    TileGrid::ForEachCandidate(map, collider, low, high, [&](uint32_t column, uint32_t row, const TileGrid::ShapeInfo& info) {
        if (options.skipCount > 0) {
            const uint32_t cell = row * map.width + column;
            for (int i = 0; i < options.skipCount; ++i) {
                if (options.skipCells[i] == cell) return;
            }
        }
        perCell(column, row, info);
    });
}

} // namespace

// ---- The cells ---------------------------------------------------------------------------------------------------------------------------------------

TileGrid::ShapeInfo TileGrid::ShapeAt(const TilemapComponent& map, const TilemapColliderComponent& collider, uint32_t column, uint32_t row) {
    ShapeInfo info;
    const int32_t cell = map.At(column, row);
    if (TilemapComponent::IsEmpty(cell)) return info;
    info.shape = TileShape::Solid;
    const uint32_t index = TilemapComponent::AtlasIndex(cell);
    if (index < collider.shapes.size()) {
        const uint8_t value = collider.shapes[index];
        info.shape = value <= static_cast<uint8_t>(TileShape::Slope45) ? static_cast<TileShape>(value) : TileShape::Solid;
    }
    if (info.shape == TileShape::Empty) return info;
    info.flipH = TilemapComponent::FlipH(cell);
    info.flipV = TilemapComponent::FlipV(cell);
    return info;
}

bool TileGrid::Valid(const TilemapComponent& map, const TilemapColliderComponent& collider) {
    return map.width > 0 && map.height > 0 && map.withinCap() && std::isfinite(collider.thickness) && collider.thickness > 0.0f;
}

glm::vec3 TileGrid::LocalMin(const TilemapComponent& map, const TilemapColliderComponent& collider) {
    if (!Valid(map, collider)) return glm::vec3(0.0f);
    return glm::vec3(0.0f, -static_cast<float>(map.height), -collider.thickness * 0.5f);
}

glm::vec3 TileGrid::LocalMax(const TilemapComponent& map, const TilemapColliderComponent& collider) {
    if (!Valid(map, collider)) return glm::vec3(0.0f);
    return glm::vec3(static_cast<float>(map.width), 0.0f, collider.thickness * 0.5f);
}

bool TileGrid::CellRange(const TilemapComponent& map, glm::vec2 localMin, glm::vec2 localMax, uint32_t& column0, uint32_t& row0, uint32_t& column1, uint32_t& row1) {
    if (map.width == 0 || map.height == 0) return false;
    const float width = static_cast<float>(map.width);
    const float height = static_cast<float>(map.height);
    // Written as the negation of the overlap, so that a NaN edge is nothing.
    if (!(localMax.x >= 0.0f && localMin.x <= width && localMax.y >= -height && localMin.y <= 0.0f)) return false;
    const float lastColumn = width - 1.0f;
    const float lastRow = height - 1.0f;
    // A box that ends exactly on a cell's edge touches the cell beyond it, which is in the range: the edges belong to the cells they touch.
    column0 = static_cast<uint32_t>(std::min(std::max(std::floor(localMin.x), 0.0f), lastColumn));
    column1 = static_cast<uint32_t>(std::min(std::max(std::floor(localMax.x), 0.0f), lastColumn));
    row0 = static_cast<uint32_t>(std::min(std::max(std::floor(-localMax.y), 0.0f), lastRow));
    row1 = static_cast<uint32_t>(std::min(std::max(std::floor(-localMin.y), 0.0f), lastRow));
    return true;
}

bool TileGrid::CellShapeOf(const TilemapColliderComponent& collider, uint32_t column, uint32_t row, const ShapeInfo& info, CellShape& out) {
    const float x = static_cast<float>(column);
    const float y = static_cast<float>(row);
    const float half = collider.thickness * 0.5f;
    out = CellShape{};
    switch (info.shape) {
    case TileShape::Solid:
        out.box = true;
        out.obb.centre = glm::vec3(x + 0.5f, -(y + 0.5f), 0.0f);
        out.obb.halfExtent = glm::vec3(0.5f, 0.5f, half);
        return true;
    case TileShape::OneWayTop:
        out.box = true;
        out.obb.centre = glm::vec3(x + 0.5f, -(y + 0.125f), 0.0f);
        out.obb.halfExtent = glm::vec3(0.5f, 0.125f, half);
        return true;
    case TileShape::Slope45: {
        out.box = false;
        const glm::mat3 basis(glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, collider.thickness));
        return CollisionHull::MakeInstance(slopeHull(info.flipH, info.flipV), glm::vec3(x, -(y + 1.0f), 0.0f), basis, out.hull);
    }
    case TileShape::Empty: break;
    }
    return false;
}

bool TileGrid::IsSeamNormal(const TilemapComponent& map, const TilemapColliderComponent& collider, uint32_t column, uint32_t row, const ShapeInfo& info, const glm::vec3& normal) {
    const unsigned covered = coveredFaces(map, collider, column, row, info);
    for (int face = 0; face < 4; ++face) {
        if ((covered & (1u << face)) != 0u && normal.x * kFaceNormalX[face] + normal.y * kFaceNormalY[face] >= kSeamCos) return true;
    }
    return false;
}

unsigned TileGrid::CoveredFaces(const TilemapComponent& map, const TilemapColliderComponent& collider, uint32_t column, uint32_t row, const ShapeInfo& info) {
    return coveredFaces(map, collider, column, row, info);
}

bool TileGrid::ApplySeamRule(const TilemapComponent& map, const TilemapColliderComponent& collider, uint32_t column, uint32_t row, const ShapeInfo& info,
                             const glm::vec3& position, glm::vec3& normal) {
    return seamRule(coveredFaces(map, collider, column, row, info), column, row, position, normal);
}

bool TileGrid::ContainsPoint(const TilemapComponent& map, const TilemapColliderComponent& collider, const glm::vec3& point, uint32_t* cell) {
    if (!Valid(map, collider) || !finite3(point)) return false;
    if (!(std::fabs(point.z) <= collider.thickness * 0.5f)) return false;
    uint32_t column0 = 0, row0 = 0, column1 = 0, row1 = 0;
    if (!CellRange(map, glm::vec2(point.x, point.y), glm::vec2(point.x, point.y), column0, row0, column1, row1)) return false;
    for (uint32_t row = row0; row <= row1; ++row) {
        for (uint32_t column = column0; column <= column1; ++column) {
            const ShapeInfo info = ShapeAt(map, collider, column, row);
            if (info.shape == TileShape::Empty) continue;
            // In the cell's own square, y up from the cell's bottom.
            const float u = point.x - static_cast<float>(column);
            const float v = point.y + static_cast<float>(row) + 1.0f;
            if (!(u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f)) continue;
            bool inside = false;
            switch (info.shape) {
            case TileShape::Solid: inside = true; break;
            case TileShape::OneWayTop: inside = v >= 0.75f; break;
            case TileShape::Slope45: {
                const float x = info.flipH ? 1.0f - u : u;
                const float y = info.flipV ? 1.0f - v : v;
                inside = y <= x;
                break;
            }
            case TileShape::Empty: break;
            }
            if (!inside) continue;
            if (cell != nullptr) *cell = row * map.width + column;
            return true;
        }
    }
    return false;
}

// ---- The manifold ----------------------------------------------------------------------------------------------------------------------------------

void TileGrid::Manifold::Add(const Contact& contact) {
    // The same spot, reported by the two cells that share it: ONE contact, the deeper kept. The normal has to agree too: at the corner of a floor and a wall
    // two cells put a contact at one point with two normals, and those are two contacts.
    for (int i = 0; i < m_count; ++i) {
        const glm::vec3 apart = m_candidates[i].position - contact.position;
        if (glm::dot(apart, apart) > kSamePointSquared) continue;
        if (glm::dot(m_candidates[i].normal, contact.normal) < kSameNormalCos) continue;
        if (contact.penetration > m_candidates[i].penetration) m_candidates[i] = contact;
        return;
    }

    if (m_count < kCandidates) {
        m_candidates[m_count++] = contact;
        return;
    }

    // FULL. Dropping the later arrivals (the list's first version kept the first thirty-two) holds a body by the cells that were walked first, which are one end of its
    // footprint: a 1 m crate over cells of 1/32 m was held by the left half of it, tipped about that and fell through the map. So a full list is REDUCED to the points
    // that hold the run (what Finish keeps of it, which needs only the extremes of the points to come: Compact), and the newcomer takes a free place.
    Compact();
    m_candidates[m_count++] = contact;
}

namespace {

// Twice the area of the triangle (a, b, c) in the plane that drops axis `drop`, signed.
float cross2(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, int drop) {
    const int u = drop == 0 ? 1 : 0;
    const int v = drop == 2 ? 1 : 2;
    return (b[u] - a[u]) * (c[v] - a[v]) - (b[v] - a[v]) * (c[u] - a[u]);
}

// Twice the area of the convex hull of four points in that plane: the largest triangle of them, or a quadrilateral cut by a diagonal that has the other
// two on either side (the sum of its two triangles, which is the quadrilateral's area when it is convex).
float hullArea4(const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& p2, const glm::vec3& q, int drop) {
    const glm::vec3 point[4] = {p0, p1, p2, q};
    float best = 0.0f;
    for (int skip = 0; skip < 4; ++skip) {
        glm::vec3 t[3];
        int n = 0;
        for (int i = 0; i < 4; ++i) {
            if (i != skip) t[n++] = point[i];
        }
        best = std::max(best, std::fabs(cross2(t[0], t[1], t[2], drop)));
    }
    for (int diagonal = 1; diagonal < 4; ++diagonal) {
        // Point 0 and point `diagonal` are the diagonal's ends; the other two are what it separates.
        glm::vec3 other[2];
        int n = 0;
        for (int i = 1; i < 4; ++i) {
            if (i != diagonal) other[n++] = point[i];
        }
        const float sideA = cross2(point[0], point[diagonal], other[0], drop);
        const float sideB = cross2(point[0], point[diagonal], other[1], drop);
        if (sideA * sideB < 0.0f) best = std::max(best, std::fabs(sideA) + std::fabs(sideB));
    }
    return best;
}

bool lexicographicallyLess(const glm::vec3& a, const glm::vec3& b) {
    if (a.x != b.x) return a.x < b.x;
    if (a.y != b.y) return a.y < b.y;
    return a.z < b.z;
}

// The four of `count` (more than four) candidates that all touch, which a manifold keeps, as their indices in the order the solver is handed them.
int selectFour(const TileGrid::Contact* candidates, int count, int chosen[4]) {
    bool used[TileGrid::Manifold::kCandidates] = {};
    bool flat = true;
    for (int i = 1; i < count; ++i) {
        if (glm::length(candidates[i].normal - candidates[0].normal) > kFlatRun) { flat = false; break; }
    }

    if (!flat) {
        // Normals differ (a slope meeting a flat cell): the DEEPEST four, the earlier candidate on a tie. A spread over faces that face different ways has
        // no plane to be wide in.
        for (int slot = 0; slot < CollisionSAT::kMaxContactPoints; ++slot) {
            int best = -1;
            for (int i = 0; i < count; ++i) {
                if (used[i]) continue;
                if (best < 0 || candidates[i].penetration > candidates[best].penetration) best = i;
            }
            used[best] = true;
            chosen[slot] = best;
        }
        return CollisionSAT::kMaxContactPoints;
    }

    // A flat run: four points that SPREAD. The deepest first (a tie goes to the lowest position, x then y then z, then the earlier candidate), then the one
    // farthest from it, the one farthest from their line, and the one that makes the biggest quadrilateral.
    int pick[4] = {-1, -1, -1, -1};
    float deepest = candidates[0].penetration;
    for (int i = 1; i < count; ++i) deepest = std::max(deepest, candidates[i].penetration);
    for (int i = 0; i < count; ++i) {
        // Depths within kDepthTie of the deepest are a tie: a level face's points differ by the rounding of the clip, and "the deepest" of equal depths is whichever
        // one a float happened to favour, which is as likely to be a point in the middle of an edge as a corner, and a start there can leave a corner out of the four.
        if (candidates[i].penetration < deepest - kDepthTie) continue;
        if (pick[0] < 0 || lexicographicallyLess(candidates[i].position, candidates[pick[0]].position)) pick[0] = i;
    }
    used[pick[0]] = true;
    const glm::vec3 p0 = candidates[pick[0]].position;

    float farthest = -1.0f;
    for (int i = 0; i < count; ++i) {
        if (used[i]) continue;
        const glm::vec3 d = candidates[i].position - p0;
        const float squared = glm::dot(d, d);
        if (squared > farthest) { farthest = squared; pick[1] = i; }
    }
    used[pick[1]] = true;
    const glm::vec3 p1 = candidates[pick[1]].position;

    float wide = -1.0f;
    for (int i = 0; i < count; ++i) {
        if (used[i]) continue;
        const glm::vec3 c = glm::cross(p1 - p0, candidates[i].position - p0);
        const float squared = glm::dot(c, c);
        if (squared > wide) { wide = squared; pick[2] = i; }
    }
    used[pick[2]] = true;
    const glm::vec3 p2 = candidates[pick[2]].position;

    // The plane the run is wide in: the one that drops the normal's largest component.
    const glm::vec3 normal = glm::abs(candidates[0].normal);
    const int drop = (normal.x >= normal.y && normal.x >= normal.z) ? 0 : (normal.y >= normal.z ? 1 : 2);
    float area = -1.0f;
    for (int i = 0; i < count; ++i) {
        if (used[i]) continue;
        const float quad = hullArea4(p0, p1, p2, candidates[i].position, drop);
        if (quad > area) { area = quad; pick[3] = i; }
    }
    // In the order a face's clip polygon is walked (round the perimeter), not the order they were picked in: the solver applies a manifold's points one after the
    // other, and a level face resolved corner to opposite corner settles with a different residual from the same face resolved round its edge, which is the order a
    // box on a box reports. From the lowest point (a vertex of the quadrilateral, being the least), counterclockwise in the plane the run is wide in: three points
    // in a half-plane are ordered by the sign of a cross product, which is a strict order and needs no angle.
    int order[4] = {0, 1, 2, 3};
    int first = 0;
    for (int slot = 1; slot < 4; ++slot) {
        if (lexicographicallyLess(candidates[pick[slot]].position, candidates[pick[first]].position)) first = slot;
    }
    std::swap(order[0], order[first]);
    const glm::vec3 origin = candidates[pick[order[0]]].position;
    for (int i = 1; i < 4; ++i) {
        for (int j = i + 1; j < 4; ++j) {
            const float turn = cross2(origin, candidates[pick[order[i]]].position, candidates[pick[order[j]]].position, drop);
            // The sign that is counterclockwise depends on which axis was dropped (the plane's handedness), so the test is the signed area against the normal's sign.
            const float handed = (drop == 1) ? -turn : turn;
            if (handed < 0.0f) std::swap(order[i], order[j]);
        }
    }
    for (int slot = 0; slot < 4; ++slot) chosen[slot] = pick[order[slot]];
    return 4;
}

} // namespace

// A FULL list, reduced to what Finish would keep of it, so that the list can take more. What the candidates mean is decided as Finish decides it: where something touches
// the gaps are nothing (they are dropped); where nothing does there is exactly one gap that matters, the nearest (the earlier on a tie); and a list of touching points that
// is still full is the four that hold the run, left in the order they were added in (so that "the earlier candidate" is still the earlier). A pure function of the list.
void TileGrid::Manifold::Compact() {
    int touching = 0;
    for (int i = 0; i < m_count; ++i) {
        if (m_candidates[i].penetration >= 0.0f) ++touching;
    }
    if (touching == 0) {
        int nearest = 0;
        for (int i = 1; i < m_count; ++i) {
            if (m_candidates[i].penetration > m_candidates[nearest].penetration) nearest = i;
        }
        m_candidates[0] = m_candidates[nearest];
        m_count = 1;
        return;
    }
    int live = 0;
    for (int i = 0; i < m_count; ++i) {
        if (m_candidates[i].penetration >= 0.0f) m_candidates[live++] = m_candidates[i];
    }
    m_count = live;
    if (m_count < kCandidates) return;

    int chosen[4];
    const int kept = selectFour(m_candidates, m_count, chosen);
    for (int i = 1; i < 4; ++i) {   // by index: the order they were added in
        for (int j = i; j > 0 && chosen[j] < chosen[j - 1]; --j) std::swap(chosen[j], chosen[j - 1]);
    }
    Contact reduced[CollisionSAT::kMaxContactPoints];
    for (int i = 0; i < kept; ++i) reduced[i] = m_candidates[chosen[i]];
    for (int i = 0; i < kept; ++i) m_candidates[i] = reduced[i];
    m_count = kept;
}

void TileGrid::Manifold::Finish() {
    count = 0;
    speculative = false;
    if (m_count == 0) return;

    // What the candidates MEAN, once they are all in (Heightfield's rule): a shape touching one cell and merely near another is touching; only when nothing
    // touches is there a gap, and then exactly ONE survives, the nearest, because the solver's speculative path removes just enough approach velocity to land
    // on the surface and four of them would brake four times as hard.
    int touching = 0;
    for (int i = 0; i < m_count; ++i) {
        if (m_candidates[i].penetration >= 0.0f) ++touching;
    }
    if (touching == 0) {
        int nearest = 0;
        for (int i = 1; i < m_count; ++i) {
            if (m_candidates[i].penetration > m_candidates[nearest].penetration) nearest = i;
        }
        points[0] = m_candidates[nearest];
        // Where the one gap is, a shape that is about to land across several cells is not about to land on the first of them. The narrowphase of each cell answers a
        // speculative pair with one point between the two shapes' CENTRES, so the nearest cell's point is off to one side of a body that is falling flat, and the brake
        // applied there tips it on the way down (a wedge dropped on three cells landed 2 degrees off level; a cube dropped on two slope cells spun off the ramp). The
        // point is the shape's own reference point when it is known, so that the brake passes through its centre and turns it by nothing, and otherwise the mean of the
        // candidates that are as near as the nearest and face the same way, in the order they were added.
        glm::vec3 sum(0.0f);
        int agreeing = 0;
        for (int i = 0; i < m_count; ++i) {
            if (m_candidates[i].penetration < m_candidates[nearest].penetration - kDepthTie) continue;
            if (glm::length(m_candidates[i].normal - m_candidates[nearest].normal) > kFlatRun) continue;
            sum += m_candidates[i].position;
            ++agreeing;
        }
        points[0].position = hasReference ? reference : sum / static_cast<float>(agreeing);
        count = 1;
        speculative = true;
        return;
    }
    int live = 0;
    for (int i = 0; i < m_count; ++i) {
        if (m_candidates[i].penetration >= 0.0f) m_candidates[live++] = m_candidates[i];
    }
    m_count = live;

    if (m_count <= CollisionSAT::kMaxContactPoints) {
        for (int i = 0; i < m_count; ++i) points[i] = m_candidates[i];
        count = m_count;
        return;
    }

    int chosen[4];
    const int kept = selectFour(m_candidates, m_count, chosen);
    for (int slot = 0; slot < kept; ++slot) points[slot] = m_candidates[chosen[slot]];
    count = kept;
}

// ---- The narrowphase -------------------------------------------------------------------------------------------------------------------------------

void TileGrid::CollideObb(const TilemapComponent& map, const TilemapColliderComponent& collider, const CollisionSAT::Obb& box, const Options& options, Manifold& out) {
    if (!Valid(map, collider)) return;
    const glm::vec3 reach = glm::abs(box.axes[0]) * box.halfExtent.x + glm::abs(box.axes[1]) * box.halfExtent.y + glm::abs(box.axes[2]) * box.halfExtent.z;
    Context context(map, collider, options, out);
    if (!out.hasReference) { out.reference = box.centre; out.hasReference = true; }
    const CollisionHull::Instance probeHull = CollisionHull::InstanceFromObb(box);
    walkCells(map, collider, options, box.centre - reach, box.centre + reach, options.margin, [&](uint32_t column, uint32_t row, const ShapeInfo& info) {
        CellShape cell;
        if (!CellShapeOf(collider, column, row, info, cell)) return;
        // The narrowphase speaks from the probe (a) toward the cell (b): the contact's normal comes out of the cell, so it is turned round.
        collideCell(context, column, row, info, cell, true, [&](const CellShape& target) {
            return target.box ? CollisionSAT::CollideObbObb(box, target.obb, options.margin)
                              : (probeHull.hull != nullptr ? CollisionHull::CollideHullHull(probeHull, target.hull, options.margin, options.stableContactOrder)
                                                           : CollisionSAT::Manifold{});
        });
    });
    flushStaged(context);
}

void TileGrid::CollideCapsule(const TilemapComponent& map, const TilemapColliderComponent& collider, const glm::vec3& a, const glm::vec3& b, float radius, const Options& options,
                              Manifold& out) {
    if (!Valid(map, collider) || !finite3(a) || !finite3(b) || !(radius >= 0.0f) || !std::isfinite(radius)) return;
    Context context(map, collider, options, out);
    if (!out.hasReference) { out.reference = (a + b) * 0.5f; out.hasReference = true; }
    walkCells(map, collider, options, glm::min(a, b) - glm::vec3(radius), glm::max(a, b) + glm::vec3(radius), options.margin, [&](uint32_t column, uint32_t row, const ShapeInfo& info) {
        CellShape cell;
        if (!CellShapeOf(collider, column, row, info, cell)) return;
        // Both functions speak from the cell toward the capsule, which is the way a contact's normal points.
        collideCell(context, column, row, info, cell, false, [&](const CellShape& target) {
            return target.box ? CollisionSAT::CollideCapsuleObb(a, b, radius, target.obb, options.margin)
                              : CollisionHull::CollideCapsuleHull(a, b, radius, target.hull, options.margin);
        });
    });
    flushStaged(context);
}

void TileGrid::CollideHull(const TilemapComponent& map, const TilemapColliderComponent& collider, const CollisionHull::Instance& hull, const Options& options, Manifold& out) {
    if (!Valid(map, collider) || hull.hull == nullptr) return;
    // The bounds of the placed hull: its local box's eight corners through the basis.
    glm::vec3 low(std::numeric_limits<float>::max());
    glm::vec3 high(-std::numeric_limits<float>::max());
    const glm::vec3 lo = hull.hull->boundsMin();
    const glm::vec3 hi = hull.hull->boundsMax();
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec3 local((corner & 1) != 0 ? hi.x : lo.x, (corner & 2) != 0 ? hi.y : lo.y, (corner & 4) != 0 ? hi.z : lo.z);
        const glm::vec3 world = hull.origin + hull.basis * local;
        low = glm::min(low, world);
        high = glm::max(high, world);
    }
    Context context(map, collider, options, out);
    if (!out.hasReference) { out.reference = (low + high) * 0.5f; out.hasReference = true; }
    walkCells(map, collider, options, low, high, options.margin, [&](uint32_t column, uint32_t row, const ShapeInfo& info) {
        CellShape cell;
        if (!CellShapeOf(collider, column, row, info, cell)) return;
        if ((cell.box ? CollisionHull::InstanceFromObb(cell.obb) : cell.hull).hull == nullptr) return;
        // From the probe (a) toward the cell (b): turned round, as a box's.
        collideCell(context, column, row, info, cell, true, [&](const CellShape& piece) {
            const CollisionHull::Instance target = piece.box ? CollisionHull::InstanceFromObb(piece.obb) : piece.hull;
            return CollisionHull::CollideHullHull(hull, target, options.margin, options.stableContactOrder);
        });
    });
    flushStaged(context);
}

// ---- The ray ---------------------------------------------------------------------------------------------------------------------------------------

bool TileGrid::Raycast(const TilemapComponent& map, const TilemapColliderComponent& collider, const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
                       float& outDistance, glm::vec3& outNormal, bool* outStartsInside, uint32_t* outCell) {
    if (!Valid(map, collider) || !finite3(origin) || !finite3(direction) || !(maxDistance >= 0.0f)) return false;

    // The ray's span inside the map's box (the slab method), clipped to [0, maxDistance]: where the cell walk begins and where it ends.
    const glm::vec3 low = LocalMin(map, collider);
    const glm::vec3 high = LocalMax(map, collider);
    float enter = 0.0f;
    float leave = maxDistance;
    for (int axis = 0; axis < 3; ++axis) {
        if (std::fabs(direction[axis]) < 1.0e-8f) {
            if (origin[axis] < low[axis] || origin[axis] > high[axis]) return false;
            continue;
        }
        const float inverse = 1.0f / direction[axis];
        float tNear = (low[axis] - origin[axis]) * inverse;
        float tFar = (high[axis] - origin[axis]) * inverse;
        if (tNear > tFar) std::swap(tNear, tFar);
        enter = std::max(enter, tNear);
        leave = std::min(leave, tFar);
        if (!(enter <= leave)) return false;
    }

    const glm::vec3 start = origin + direction * enter;
    const float lastColumn = static_cast<float>(map.width) - 1.0f;
    const float lastRow = static_cast<float>(map.height) - 1.0f;
    int column = static_cast<int>(std::min(std::max(std::floor(start.x), 0.0f), lastColumn));
    int row = static_cast<int>(std::min(std::max(std::floor(-start.y), 0.0f), lastRow));

    // Amanatides and Woo: the distance to the next vertical and horizontal cell boundary, and the distance between boundaries along each axis.
    const float infinity = std::numeric_limits<float>::infinity();
    const int stepColumn = direction.x > 0.0f ? 1 : -1;
    const int stepRow = direction.y > 0.0f ? -1 : 1;   // up the screen is the row before
    float untilX = infinity, untilY = infinity;
    const float deltaX = std::fabs(direction.x) >= 1.0e-8f ? std::fabs(1.0f / direction.x) : infinity;
    const float deltaY = std::fabs(direction.y) >= 1.0e-8f ? std::fabs(1.0f / direction.y) : infinity;
    if (deltaX != infinity) untilX = ((direction.x > 0.0f ? static_cast<float>(column + 1) : static_cast<float>(column)) - origin.x) / direction.x;
    if (deltaY != infinity) untilY = ((direction.y > 0.0f ? -static_cast<float>(row) : -static_cast<float>(row + 1)) - origin.y) / direction.y;

    const int limit = static_cast<int>(map.width) + static_cast<int>(map.height) + 4;
    for (int visited = 0; visited < limit; ++visited) {
        const ShapeInfo info = ShapeAt(map, collider, static_cast<uint32_t>(column), static_cast<uint32_t>(row));
        if (info.shape != TileShape::Empty) {
            CellShape cell;
            if (CellShapeOf(collider, static_cast<uint32_t>(column), static_cast<uint32_t>(row), info, cell)) {
                const RayGeometry::Hit hit = cell.box ? RayGeometry::RayObb(origin, direction, maxDistance, cell.obb.centre, cell.obb.axes, cell.obb.halfExtent)
                                                      : RayGeometry::RayConvexPiece(origin, direction, maxDistance, cell.hull);
                if (hit.hit) {
                    outDistance = hit.t;
                    outNormal = hit.normal;
                    if (outStartsInside != nullptr) *outStartsInside = hit.startsInside;
                    if (outCell != nullptr) *outCell = static_cast<uint32_t>(row) * map.width + static_cast<uint32_t>(column);
                    return true;
                }
            }
        }
        // The next cell along the ray: the nearer boundary, the vertical one first on a tie (the cell the corner touches is visited, not skipped).
        if (untilX <= untilY) {
            if (!(untilX <= leave)) break;
            column += stepColumn;
            untilX += deltaX;
        } else {
            if (!(untilY <= leave)) break;
            row += stepRow;
            untilY += deltaY;
        }
        if (column < 0 || row < 0 || column >= static_cast<int>(map.width) || row >= static_cast<int>(map.height)) break;
    }
    return false;
}

} // namespace Supersonic
