#include "core/Activation.hpp"
#include "core/DebugDraw.hpp"
#include "core/AiDebug.hpp"
#include "core/CompoundCollider.hpp"

#include <algorithm>
#include <cmath>
#include <locale>
#include <sstream>

#include "core/ColliderGeometry.hpp"
#include "core/Components.hpp"
#include "core/HitboxSystem.hpp"
#include "core/ConvexDecomposition.hpp"
#include "core/ConvexHullCache.hpp"
#include "core/Heightfield.hpp"
#include "core/TileGrid.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/MeshColliderCache.hpp"
#include "core/Joints.hpp"
#include "core/TransformSystem.hpp"

namespace Supersonic {

bool DebugDrawSettings::Shows(const entt::registry& registry, entt::entity entity) const {
    if (!selectedOnly) return true;
    return selected != entt::null && registry.valid(selected) && TransformSystem::IsDescendantOf(registry, entity, selected);
}

} // namespace Supersonic

namespace Supersonic::DebugDraw {

namespace {

// ---- Which collider an entity has, and where the solver puts it: core/ColliderGeometry.hpp (S22b moved it there unchanged, so that the
// editor's Collider tool and picking read the same rules) ----
using ColliderGeometry::BoxPlacement;
using ColliderGeometry::CapsulePlacement;
using ColliderGeometry::FieldPlacement;
using ColliderGeometry::Kind;
using ColliderGeometry::SpherePlacement;

Kind kindOf(const entt::registry& registry, entt::entity entity) { return ColliderGeometry::KindOf(registry, entity); }
bool isTriggerOf(const entt::registry& registry, entt::entity entity, Kind kind) { return ColliderGeometry::IsTrigger(registry, entity, kind); }
BoxPlacement placeBox(const glm::mat4& world, const BoxColliderComponent& box) { return ColliderGeometry::PlaceBox(world, box); }
SpherePlacement placeSphere(const glm::mat4& world, const SphereColliderComponent& sphere) { return ColliderGeometry::PlaceSphere(world, sphere); }
CapsulePlacement placeCapsule(const glm::mat4& world, const CapsuleColliderComponent& capsule) { return ColliderGeometry::PlaceCapsule(world, capsule); }
FieldPlacement placeField(const glm::mat4& world) { return ColliderGeometry::PlaceField(world); }

const glm::mat4* worldOf(const entt::registry& registry, entt::entity entity) {
    if (entity == entt::null || !registry.valid(entity)) return nullptr;
    const auto* world = registry.try_get<WorldTransformComponent>(entity);
    return world != nullptr ? &world->matrix : nullptr;
}

// The class colour: a trigger is a trigger whatever else it is; then no rigid body is level geometry; then kinematic, asleep,
// awake.
glm::vec4 classColour(const entt::registry& registry, entt::entity entity, bool trigger, const DebugDrawPalette& palette) {
    if (trigger) return palette.trigger;
    const auto* rigid = registry.try_get<RigidBodyComponent>(entity);
    if (rigid == nullptr) return palette.staticBody;
    if (rigid->isKinematic) return palette.kinematic;
    if (rigid->isSleeping) return palette.sleeping;
    return palette.dynamicBody;
}

// A TILE MAP (S35) is a collider that has no Kind: the Kind enum is the collider tool's, which has handles for each, and a map has none to drag. What the solver collides is its
// cells' EXPOSED edges (a face that a solid neighbour covers is not a surface: core/TileGrid.hpp), drawn in the map's plane, in the world through the entity's matrix. A map is a
// map only when nothing else on its entity is solid, which is what kindOf == None says.
bool isTileMapCollider(const entt::registry& registry, entt::entity entity) {
    return registry.all_of<TilemapColliderComponent, TilemapComponent>(entity) && kindOf(registry, entity) == Kind::None;
}

// Every segment of the outline, in the map's own space, as visit(from, to): a Solid cell's four edges, a OneWayTop's quarter-slab, a slope's hypotenuse and legs, each edge only
// where nothing covers it. Row-major, the order the solver walks the cells in.
template <typename Visitor>
void forEachTileSegment(const TilemapComponent& tiles, const TilemapColliderComponent& collider, Visitor&& visit) {
    TileGrid::ForEachCandidate(tiles, collider, TileGrid::LocalMin(tiles, collider), TileGrid::LocalMax(tiles, collider),
                               [&](uint32_t column, uint32_t row, const TileGrid::ShapeInfo& info) {
        const unsigned covered = TileGrid::CoveredFaces(tiles, collider, column, row, info);
        const float left = static_cast<float>(column), right = left + 1.0f;
        const float top = -static_cast<float>(row), bottom = top - 1.0f;
        const auto edge = [&](bool drawn, float x0, float y0, float x1, float y1) {
            if (drawn) visit(glm::vec3(x0, y0, 0.0f), glm::vec3(x1, y1, 0.0f));
        };
        switch (info.shape) {
        case TileShape::Solid:
            edge((covered & 1u) == 0u, left, bottom, left, top);
            edge((covered & 2u) == 0u, right, bottom, right, top);
            edge((covered & 4u) == 0u, left, top, right, top);
            edge((covered & 8u) == 0u, left, bottom, right, bottom);
            break;
        case TileShape::OneWayTop: {
            const float under = top - 0.25f;
            edge((covered & 1u) == 0u, left, under, left, top);
            edge((covered & 2u) == 0u, right, under, right, top);
            edge((covered & 4u) == 0u, left, top, right, top);
            edge(true, left, under, right, under);
            break;
        }
        case TileShape::Slope45: {
            // The right angle's corner is at the bottom (or the top, for a ceiling) on the side the flip names; the legs run from it along the cell's edges.
            const float cornerX = info.flipH ? left : right, farX = info.flipH ? right : left;
            const float cornerY = info.flipV ? top : bottom, farY = info.flipV ? bottom : top;
            edge((covered & (info.flipH ? 1u : 2u)) == 0u, cornerX, cornerY, cornerX, farY);
            edge((covered & (info.flipV ? 4u : 8u)) == 0u, cornerX, cornerY, farX, cornerY);
            edge(true, farX, cornerY, cornerX, farY);
            break;
        }
        case TileShape::Empty:
            break;
        }
    });
}

void drawTileMap(WorldShapes& shapes, const TilemapComponent& tiles, const TilemapColliderComponent& collider, const glm::mat4& world, const glm::vec4& colour, WorldShapePass pass) {
    // WHOLE OR NOT AT ALL, as a hull is: the room for every line is asked for first.
    size_t lines = 0;
    forEachTileSegment(tiles, collider, [&](const glm::vec3&, const glm::vec3&) { ++lines; });
    if (lines == 0 || !shapes.ReserveLines(lines)) return;
    forEachTileSegment(tiles, collider, [&](const glm::vec3& a, const glm::vec3& b) {
        shapes.AddLine(glm::vec3(world * glm::vec4(a, 1.0f)), glm::vec3(world * glm::vec4(b, 1.0f)), colour, pass);
    });
}

WorldShapePass passOf(const DebugDrawSettings& settings) {
    return settings.throughGeometry ? WorldShapePass::Overlay : WorldShapePass::DepthTested;
}

uint32_t linesSince(const WorldShapes& shapes, size_t before) {
    return static_cast<uint32_t>(shapes.LineCount() - before);
}

// ---- Drawing one collider ----

void drawHull(WorldShapes& shapes, const ConvexDecomposition& hull, const glm::mat4& world, const glm::vec4& colour,
              WorldShapePass pass) {
    // Every piece's edges between its vertices carried through the world matrix. The solver's hull origin works out to the
    // world origin (its body centre is the world origin plus the basis times the bounds' middle, and it subtracts the same
    // thing again), so a vertex is world * (v, 1).
    //
    // WHOLE OR NOT AT ALL: the buffer drops a shape whole, but a hull is many AddLine calls and each knows only its own two
    // vertices, so the room for all of its lines is asked for first. A hull cut off part-way is a picture of a collider that
    // is not there.
    size_t lines = 0;
    for (const ConvexHull& piece : hull.pieces()) {
        for (const ConvexHull::Edge& edge : piece.edges()) {
            if (edge.a < piece.vertices().size() && edge.b < piece.vertices().size()) ++lines;
        }
    }
    if (lines == 0 || !shapes.ReserveLines(lines)) return;

    for (const ConvexHull& piece : hull.pieces()) {
        const std::vector<glm::vec3>& vertices = piece.vertices();
        for (const ConvexHull::Edge& edge : piece.edges()) {
            if (edge.a >= vertices.size() || edge.b >= vertices.size()) continue;
            shapes.AddLine(glm::vec3(world * glm::vec4(vertices[edge.a], 1.0f)),
                           glm::vec3(world * glm::vec4(vertices[edge.b], 1.0f)), colour, pass);
        }
    }
}

// The vertices drawn along one axis: every `stride`-th, and always the last, so the far edge of the field is on the picture.
std::vector<uint32_t> netIndices(uint32_t count, uint32_t stride) {
    std::vector<uint32_t> indices;
    for (uint32_t i = 0; i < count; i += stride) indices.push_back(i);
    if (indices.empty() || indices.back() != count - 1) indices.push_back(count - 1);
    return indices;
}

void drawHeightfield(WorldShapes& shapes, const Heightfield& field, const glm::mat4& world, uint32_t stride,
                     const glm::vec4& colour, WorldShapePass pass) {
    if (!field.valid()) return;
    const FieldPlacement placed = placeField(world);
    const uint32_t width = field.width();
    const uint32_t depth = field.depth();

    // A net of every stride-th vertex both ways. The stride is widened until the net fits the per-entity budget, so a
    // 64 x 64 field cannot eat the buffer and a 2049 x 2049 one is a coarser net rather than nothing.
    stride = std::max(stride, 1u);
    const auto linesFor = [&](uint32_t s) {
        const uint64_t columns = netIndices(width, s).size();
        const uint64_t rows = netIndices(depth, s).size();
        return columns * (rows - 1) + rows * (columns - 1);
    };
    while (linesFor(stride) > kHeightfieldLineBudget && stride < std::max(width, depth)) stride *= 2;

    // Whole or not at all, as a hull is: the room for the net's every line first.
    if (!shapes.ReserveLines(static_cast<size_t>(linesFor(stride)))) return;

    const std::vector<uint32_t> columns = netIndices(width, stride);
    const std::vector<uint32_t> rows = netIndices(depth, stride);
    for (size_t c = 0; c < columns.size(); ++c) {
        for (size_t r = 0; r < rows.size(); ++r) {
            const glm::vec3 here = placed.at(field.VertexAt(columns[c], rows[r]));
            if (r + 1 < rows.size()) {
                shapes.AddLine(here, placed.at(field.VertexAt(columns[c], rows[r + 1])), colour, pass);
            }
            if (c + 1 < columns.size()) {
                shapes.AddLine(here, placed.at(field.VertexAt(columns[c + 1], rows[r])), colour, pass);
            }
        }
    }
}

// ---- A triangle mesh: its edges, each once, and on request the boxes of its tree's leaves ----

void drawMesh(WorldShapes& shapes, const TriangleMesh& mesh, const glm::mat4& world, bool bvh, const glm::vec4& colour, WorldShapePass pass) {
    const std::vector<TriangleMesh::Triangle>& triangles = mesh.triangles();
    // An edge between two triangles belongs to the lower one.
    const auto owned = [&triangles](uint32_t t, int k) {
        const uint32_t across = triangles[t].neighbour[static_cast<size_t>(k)];
        return across == TriangleMesh::kNoTriangle || across > t;
    };
    uint32_t edges = 0;
    for (uint32_t t = 0; t < triangles.size(); ++t) {
        for (int k = 0; k < 3; ++k) edges += owned(t, k) ? 1u : 0u;
    }
    const uint32_t stride = std::max((edges + DebugDraw::kMeshLineBudget - 1) / DebugDraw::kMeshLineBudget, 1u);
    const auto at = [&mesh, &world](uint32_t vertex) { return glm::vec3(world * glm::vec4(mesh.vertices()[vertex], 1.0f)); };
    uint32_t edge = 0;
    for (uint32_t t = 0; t < triangles.size(); ++t) {
        for (int k = 0; k < 3; ++k) {
            if (!owned(t, k) || edge++ % stride != 0) continue;
            shapes.AddLine(at(triangles[t].v[static_cast<size_t>(k)]), at(triangles[t].v[static_cast<size_t>((k + 1) % 3)]), colour, pass);
        }
    }
    if (!bvh) return;
    uint32_t leaves = 0;
    for (const TriangleMesh::Node& node : mesh.nodes()) leaves += node.count > 0 ? 1u : 0u;
    const uint32_t leafStride = std::max((leaves * 12u + DebugDraw::kMeshLineBudget - 1) / DebugDraw::kMeshLineBudget, 1u);
    glm::vec4 faint = colour;
    faint.a *= 0.35f;
    uint32_t leaf = 0;
    for (const TriangleMesh::Node& node : mesh.nodes()) {
        if (node.count == 0 || leaf++ % leafStride != 0) continue;
        const glm::vec3 half = (node.max - node.min) * 0.5f;
        glm::mat3 halfAxes(world);
        for (int axis = 0; axis < 3; ++axis) halfAxes[axis] *= half[axis];
        shapes.AddOrientedBox(glm::vec3(world * glm::vec4((node.min + node.max) * 0.5f, 1.0f)), halfAxes, faint, pass);
    }
}

// ---- A collider's world bounding box, for where a contact is drawn ----

struct Bounds {
    glm::vec3 min{0.0f};
    glm::vec3 max{0.0f};
};

void growBy(Bounds& bounds, const glm::vec3& point, bool& first) {
    if (first) {
        bounds.min = bounds.max = point;
        first = false;
    } else {
        bounds.min = glm::min(bounds.min, point);
        bounds.max = glm::max(bounds.max, point);
    }
}

// Null-safe, never throws: every component is looked up and a missing one is "no bounds", because the contact it is asked for
// may name an entity that has changed since the tick.
bool boundsOf(entt::registry& registry, entt::entity entity, Bounds& out) {
    if (entity == entt::null || !registry.valid(entity)) return false;
    const glm::mat4* world = worldOf(registry, entity);
    if (world == nullptr) return false;

    bool first = true;
    switch (kindOf(registry, entity)) {
    case Kind::Box: {
        const auto* box = registry.try_get<BoxColliderComponent>(entity);
        if (box == nullptr) return false;
        const BoxPlacement placed = placeBox(*world, *box);
        const glm::vec3 half = glm::abs(placed.halfAxes[0]) + glm::abs(placed.halfAxes[1]) + glm::abs(placed.halfAxes[2]);
        out = Bounds{placed.centre - half, placed.centre + half};
        return true;
    }
    case Kind::Sphere: {
        const auto* sphere = registry.try_get<SphereColliderComponent>(entity);
        if (sphere == nullptr) return false;
        const SpherePlacement placed = placeSphere(*world, *sphere);
        out = Bounds{placed.centre - glm::vec3(placed.radius), placed.centre + glm::vec3(placed.radius)};
        return true;
    }
    case Kind::Capsule: {
        const auto* capsule = registry.try_get<CapsuleColliderComponent>(entity);
        if (capsule == nullptr) return false;
        const CapsulePlacement placed = placeCapsule(*world, *capsule);
        out = Bounds{glm::min(placed.a, placed.b) - glm::vec3(placed.radius),
                     glm::max(placed.a, placed.b) + glm::vec3(placed.radius)};
        return true;
    }
    case Kind::Hull: {
        const auto* authored = registry.try_get<ConvexHullColliderComponent>(entity);
        if (authored == nullptr) return false;
        const ConvexDecomposition* hull = ConvexHullCache::For(registry).Get(registry, entity, *authored);
        if (hull == nullptr) return false;
        // The box of the hull's box: the eight corners of its local bounds through the world matrix.
        const glm::vec3 low = hull->boundsMin();
        const glm::vec3 high = hull->boundsMax();
        for (int corner = 0; corner < 8; ++corner) {
            const glm::vec3 local((corner & 1) ? high.x : low.x, (corner & 2) ? high.y : low.y, (corner & 4) ? high.z : low.z);
            growBy(out, glm::vec3(*world * glm::vec4(local, 1.0f)), first);
        }
        return true;
    }
    case Kind::Heightfield: {
        const auto* authored = registry.try_get<HeightfieldColliderComponent>(entity);
        if (authored == nullptr) return false;
        const Heightfield* field = HeightfieldCache::For(registry).View(*authored);
        if (field == nullptr || !field->valid()) return false;
        const FieldPlacement placed = placeField(*world);
        const glm::vec3 low = field->LocalMin();
        const glm::vec3 high = field->LocalMax();
        for (int corner = 0; corner < 8; ++corner) {
            const glm::vec3 local((corner & 1) ? high.x : low.x, (corner & 2) ? high.y : low.y, (corner & 4) ? high.z : low.z);
            growBy(out, placed.at(local), first);
        }
        return true;
    }
    case Kind::Mesh: {
        const auto* authored = registry.try_get<MeshColliderComponent>(entity);
        if (authored == nullptr) return false;
        const TriangleMesh* mesh = MeshColliderCache::For(registry).Get(registry, entity, *authored);
        if (mesh == nullptr) return false;
        const glm::vec3 low = mesh->boundsMin();
        const glm::vec3 high = mesh->boundsMax();
        for (int corner = 0; corner < 8; ++corner) {
            const glm::vec3 local((corner & 1) ? high.x : low.x, (corner & 2) ? high.y : low.y, (corner & 4) ? high.z : low.z);
            growBy(out, glm::vec3(*world * glm::vec4(local, 1.0f)), first);
        }
        return true;
    }
    case Kind::Compound: {
        const auto* compound = registry.try_get<CompoundColliderComponent>(entity);
        if (compound == nullptr) return false;
        for (std::size_t i = 0; i < CompoundCollider::Count(*compound); ++i) {
            const CompoundCollider::Placed placed = CompoundCollider::Place(compound->parts[i], *world);
            growBy(out, placed.centre - placed.halfExtent, first);
            growBy(out, placed.centre + placed.halfExtent, first);
        }
        return !first;
    }
    case Kind::None:
        break;
    }
    // A tile map has no Kind: its bounds are the grid's own box through the matrix, which is what a contact arrow's "middle of where the bounds overlap" needs of it.
    if (isTileMapCollider(registry, entity)) {
        const auto& tiles = registry.get<TilemapComponent>(entity);
        const auto& collider = registry.get<TilemapColliderComponent>(entity);
        if (!TileGrid::Valid(tiles, collider)) return false;
        const glm::vec3 low = TileGrid::LocalMin(tiles, collider);
        const glm::vec3 high = TileGrid::LocalMax(tiles, collider);
        for (int corner = 0; corner < 8; ++corner) {
            const glm::vec3 local((corner & 1) ? high.x : low.x, (corner & 2) ? high.y : low.y, (corner & 4) ? high.z : low.z);
            growBy(out, glm::vec3(*world * glm::vec4(local, 1.0f)), first);
        }
        return true;
    }
    return false;
}

glm::vec4 dimmed(glm::vec4 colour) {
    colour.a *= 0.35f;
    return colour;
}

glm::vec4 mixColour(const glm::vec4& from, const glm::vec4& to, float t) {
    // Exactly the end colours at the ends: from + (to - from) * 1 can be an ulp off `to`, and a fully strained joint should be
    // the broken colour, not nearly.
    if (!(t > 0.0f)) return from;
    if (t >= 1.0f) return to;
    return from + (to - from) * t;
}

// ---- The block's rows ----

struct Column {
    uint32_t median{0};
    uint32_t worst{0};
};

Column columnOf(const std::vector<DebugDrawStats>& frames, uint32_t DebugDrawStats::*field) {
    std::vector<uint32_t> values;
    values.reserve(frames.size());
    Column column;
    for (const DebugDrawStats& frame : frames) {
        values.push_back(frame.*field);
        column.worst = std::max(column.worst, frame.*field);
    }
    // The element at size / 2 of the sorted column, an upper median for an even count, as every other block takes it.
    const size_t middle = values.size() / 2;
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(middle), values.end());
    column.median = values[middle];
    return column;
}

} // namespace

// ---- The public pieces ----

glm::vec4 DistanceStrainColour(float length, float distance, const DebugDrawPalette& palette) {
    // A quarter of the joint's length off, either way, is fully strained: past that the picture has said what it can.
    const float scale = std::max(distance, 1e-3f);
    return mixColour(palette.joint, palette.jointBroken, std::fabs(length - distance) / scale * 4.0f);
}

bool JointAnchors(const entt::registry& registry, entt::entity joint, glm::vec3& outA, glm::vec3& outB, bool& outHasB) {
    const auto* authored = registry.try_get<JointComponent>(joint);
    const glm::mat4* worldA = authored != nullptr ? worldOf(registry, joint) : nullptr;
    if (worldA == nullptr) return false;

    // This end's anchor is a point ON the object: through the whole basis, scale included, from the world origin.
    outA = glm::vec3((*worldA)[3]) + glm::mat3(*worldA) * authored->anchor;

    outHasB = true;
    if (authored->connectedBody == entt::null) {
        // Anchored to a fixed point in the WORLD: the anchor is that point.
        outB = authored->connectedAnchor;
    } else if (const glm::mat4* worldB = worldOf(registry, authored->connectedBody)) {
        outB = glm::vec3((*worldB)[3]) + glm::mat3(*worldB) * authored->connectedAnchor;
    } else {
        // Names a body that is gone, or one with no transform: the solver ignores such a joint.
        outHasB = false;
        outB = outA;
    }
    return true;
}

bool HingeFrameOf(const entt::registry& registry, entt::entity joint, HingeFrame& out) {
    const auto* authored = registry.try_get<JointComponent>(joint);
    if (authored == nullptr || authored->type != JointComponent::Type::Hinge) return false;

    glm::vec3 anchorA(0.0f);
    glm::vec3 anchorB(0.0f);
    bool hasB = false;
    if (!JointAnchors(registry, joint, anchorA, anchorB, hasB) || !hasB) return false;

    const glm::mat3 basisA(*worldOf(registry, joint));
    glm::mat3 basisB(1.0f);
    const bool toWorld = authored->connectedBody == entt::null;
    if (!toWorld) basisB = glm::mat3(*worldOf(registry, authored->connectedBody));

    // The solver's own derivation (PhysicsSystem.cpp, where each joint's constraint is filled), of the parts the angle is
    // read from: the axis through this end's basis (up if it has no length), and a reference direction perpendicular to each
    // end's LOCAL axis, taken through that end's own basis so that it turns with its own body. The solver also derives the
    // other end's axis; Joints::HingeAngle measures about this end's alone, so it is not here (a line that nothing drawn reads
    // is a line no test can hold to the solver).
    Joints::Constraint constraint;
    const glm::vec3 axis = basisA * authored->axis;
    const float axisLength = glm::length(axis);
    constraint.axisA = axisLength > 1e-6f ? axis / axisLength : glm::vec3(0.0f, 1.0f, 0.0f);

    constraint.referenceA = glm::normalize(basisA * Joints::PerpendicularTo(authored->axis));
    const glm::vec3 localReferenceB = Joints::PerpendicularTo(authored->connectedAxis);
    constraint.referenceB = toWorld ? localReferenceB : glm::normalize(basisB * localReferenceB);

    out.anchor = anchorA;
    out.axis = constraint.axisA;
    out.referenceA = constraint.referenceA;
    out.referenceB = constraint.referenceB;
    out.angle = Joints::HingeAngle(constraint);
    out.useLimit = authored->useLimit;
    out.minAngle = std::min(authored->minAngle, authored->maxAngle);
    out.maxAngle = std::max(authored->minAngle, authored->maxAngle);
    return true;
}

bool ContactPoint(entt::registry& registry, const PhysicsSystem::Contact& contact, glm::vec3& outPoint) {
    Bounds a;
    Bounds b;
    if (!boundsOf(registry, contact.a, a) || !boundsOf(registry, contact.b, b)) return false;

    // The middle of where the two boxes overlap. For two colliders that really touch it is a point of the touching patch; the
    // fallback is for a pair whose boxes do not meet (a hull's loose bounds, a speculative pair): the point between them.
    const glm::vec3 low = glm::max(a.min, b.min);
    const glm::vec3 high = glm::min(a.max, b.max);
    if (low.x <= high.x && low.y <= high.y && low.z <= high.z) {
        outPoint = (low + high) * 0.5f;
    } else {
        outPoint = (a.min + a.max + b.min + b.max) * 0.25f;
    }
    return true;
}

namespace {

// One collider's lines: the switch of EmitColliders' loop, by the entity's own effective kind. No activation test here: the loop asks
// it once for every entity, and a caller that draws one chosen entity (the editor's Collider tool, which shows an inactive selection
// dimmed) decides for itself.
void emitColliderLines(entt::registry& registry, WorldShapes& shapes, entt::entity entity, Kind kind,
                       const DebugDrawSettings& settings, const DebugDrawPalette& palette) {
    const WorldShapePass pass = passOf(settings);
    const glm::mat4& world = registry.get<WorldTransformComponent>(entity).matrix;
    const glm::vec4 colour = classColour(registry, entity, isTriggerOf(registry, entity, kind), palette);

    switch (kind) {
    case Kind::Box: {
        const BoxPlacement placed = placeBox(world, registry.get<BoxColliderComponent>(entity));
        shapes.AddOrientedBox(placed.centre, placed.halfAxes, colour, pass);
        break;
    }
    case Kind::Sphere: {
        const SpherePlacement placed = placeSphere(world, registry.get<SphereColliderComponent>(entity));
        shapes.AddSphere(placed.centre, placed.radius, colour, 24, pass);
        break;
    }
    case Kind::Capsule: {
        const CapsulePlacement placed = placeCapsule(world, registry.get<CapsuleColliderComponent>(entity));
        shapes.AddCapsule(placed.a, placed.b, placed.radius, colour, 24, pass);
        break;
    }
    case Kind::Hull: {
        const auto& authored = registry.get<ConvexHullColliderComponent>(entity);
        if (const ConvexDecomposition* hull = ConvexHullCache::For(registry).Get(registry, entity, authored)) {
            drawHull(shapes, *hull, world, colour, pass);
        }
        break;
    }
    case Kind::Heightfield: {
        const auto& authored = registry.get<HeightfieldColliderComponent>(entity);
        if (const Heightfield* field = HeightfieldCache::For(registry).View(authored)) {
            drawHeightfield(shapes, *field, world, settings.heightfieldStride, colour, pass);
        }
        break;
    }
    case Kind::Mesh: {
        const auto& authored = registry.get<MeshColliderComponent>(entity);
        if (const TriangleMesh* mesh = MeshColliderCache::For(registry).Get(registry, entity, authored)) {
            drawMesh(shapes, *mesh, world, settings.meshBvh, colour, pass);
        }
        break;
    }
    case Kind::Compound: {
        // Each part as the solver collides it, in its own trigger colour.
        const auto& compound = registry.get<CompoundColliderComponent>(entity);
        for (std::size_t i = 0; i < CompoundCollider::Count(compound); ++i) {
            const ColliderPart& part = compound.parts[i];
            const CompoundCollider::Placed placed = CompoundCollider::Place(part, world);
            const glm::vec4 partColour = classColour(registry, entity, part.isTrigger, palette);
            if (part.shape == ColliderPart::Shape::Sphere) {
                shapes.AddSphere(placed.centre, placed.radius, partColour, 24, pass);
            } else if (part.shape == ColliderPart::Shape::Capsule) {
                shapes.AddCapsule(placed.centre - placed.axes[1] * placed.halfSegment, placed.centre + placed.axes[1] * placed.halfSegment, placed.radius, partColour, 24, pass);
            } else {
                const glm::mat3 halfAxes(placed.axes[0] * placed.localHalfExtent.x, placed.axes[1] * placed.localHalfExtent.y, placed.axes[2] * placed.localHalfExtent.z);
                shapes.AddOrientedBox(placed.centre, halfAxes, partColour, pass);
            }
        }
        break;
    }
    case Kind::None:
        break;
    }
}

} // namespace

uint32_t EmitColliders(entt::registry& registry, WorldShapes& shapes, const DebugDrawSettings& settings,
                       const DebugDrawPalette& palette) {
    const size_t before = shapes.LineCount();

    // Nothing is held across the loops below: the hull and terrain caches' pointers are valid until the next Trim, which the
    // solver calls at the top of a step, and this runs between steps. The terrain cache is asked through View, whose grids are
    // the view's own when the solver does not hold them, and trimmed by TrimViews: a descriptor that changes every frame (a
    // height slider dragged in the editor) does not grow it, and looking at terrain is no step of the solver's recency.
    HeightfieldCache::For(registry).TrimViews();

    // The debug view shows what the solver collides as, and an inactive collider is not in the world (core/Activation.hpp).
    const bool anyInactive = Activation::Any(registry);

    for (const entt::entity entity : registry.view<WorldTransformComponent>()) {
        const Kind kind = kindOf(registry, entity);
        if (kind == Kind::None) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        if (!settings.Shows(registry, entity)) continue;
        emitColliderLines(registry, shapes, entity, kind, settings, palette);
    }
    // The tile maps (S35), which have no Kind: the entities that carry a map's collider and no other.
    for (const entt::entity entity : registry.view<TilemapColliderComponent, WorldTransformComponent>()) {
        if (!isTileMapCollider(registry, entity)) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        if (!settings.Shows(registry, entity)) continue;
        const auto& collider = registry.get<TilemapColliderComponent>(entity);
        drawTileMap(shapes, registry.get<TilemapComponent>(entity), collider, registry.get<WorldTransformComponent>(entity).matrix,
                    classColour(registry, entity, collider.isTrigger, palette), passOf(settings));
    }
    return linesSince(shapes, before);
}

uint32_t EmitColliderOf(entt::registry& registry, WorldShapes& shapes, entt::entity entity, const DebugDrawSettings& settings,
                        const DebugDrawPalette& palette) {
    const size_t before = shapes.LineCount();
    if (entity == entt::null || !registry.valid(entity) || !registry.all_of<WorldTransformComponent>(entity)) return 0;
    const Kind kind = kindOf(registry, entity);
    if (kind == Kind::None) {
        if (!isTileMapCollider(registry, entity)) return 0;
        const auto& collider = registry.get<TilemapColliderComponent>(entity);
        drawTileMap(shapes, registry.get<TilemapComponent>(entity), collider, registry.get<WorldTransformComponent>(entity).matrix,
                    classColour(registry, entity, collider.isTrigger, palette), passOf(settings));
        return linesSince(shapes, before);
    }
    // As EmitColliders does, and for the same reason: a tool that draws the selected field every frame while a height slider is dragged would
    // otherwise grow the view's grids without a bound.
    HeightfieldCache::For(registry).TrimViews();
    emitColliderLines(registry, shapes, entity, kind, settings, palette);
    return linesSince(shapes, before);
}

uint32_t EmitJoints(entt::registry& registry, WorldShapes& shapes, const DebugDrawSettings& settings,
                    const DebugDrawPalette& palette) {
    const size_t before = shapes.LineCount();
    const WorldShapePass pass = passOf(settings);
    constexpr float kAnchorHalf = 0.08f;

    const bool anyInactive = Activation::Any(registry);

    for (const entt::entity entity : registry.view<JointComponent>()) {
        const auto& joint = registry.get<JointComponent>(entity);
        // A joint with an end that is switched off is ignored by the solver, so it is not drawn.
        if (anyInactive && (!Activation::IsActive(registry, entity) ||
                            (joint.connectedBody != entt::null && registry.valid(joint.connectedBody) &&
                             !Activation::IsActive(registry, joint.connectedBody)))) {
            continue;
        }
        // A joint belongs to both of its ends: selecting either shows it.
        if (!settings.Shows(registry, entity) && !settings.Shows(registry, joint.connectedBody)) continue;
        glm::vec3 anchorA(0.0f);
        glm::vec3 anchorB(0.0f);
        bool hasB = false;
        if (!JointAnchors(registry, entity, anchorA, anchorB, hasB)) continue;

        // Red once it has let go, dim while it is switched off.
        glm::vec4 colour = joint.broken ? palette.jointBroken : palette.joint;
        if (!joint.enabled) colour = dimmed(colour);

        shapes.AddCross(anchorA, kAnchorHalf, colour, pass);
        if (!hasB) continue;   // the solver ignores a joint to a body that is gone: this end alone says where it was
        shapes.AddCross(anchorB, kAnchorHalf, colour, pass);

        // The line between the two ends, when they differ: the error the solver is closing, live. For a Distance joint it is
        // the rod, coloured by how far from its length it is held.
        const float length = glm::length(anchorB - anchorA);
        if (length > 1e-4f) {
            glm::vec4 lineColour = colour;
            if (joint.type == JointComponent::Type::Distance && joint.enabled && !joint.broken) {
                lineColour = DistanceStrainColour(length, std::max(joint.distance, 0.0f), palette);
            }
            shapes.AddLine(anchorA, anchorB, lineColour, pass);
        }

        if (joint.type == JointComponent::Type::Hinge) {
            HingeFrame frame;
            if (!HingeFrameOf(registry, entity, frame)) continue;
            shapes.AddArrow(anchorA, anchorA + frame.axis * kHingeAxisLength, colour, 0.12f, pass);

            // The limits, and where the hinge is now: from the OTHER end's reference, turning right-handed about the axis,
            // which is how Joints::HingeAngle measures (A relative to B).
            if (frame.useLimit) {
                shapes.AddArc(anchorA, kHingeArcRadius, frame.axis, frame.referenceB, frame.minAngle, frame.maxAngle,
                              colour, 24, pass);
            }
            glm::vec3 reference = frame.referenceB - frame.axis * glm::dot(frame.referenceB, frame.axis);
            const float referenceLength = glm::length(reference);
            if (referenceLength > 1e-6f) {
                reference /= referenceLength;
                const glm::vec3 turned = reference * std::cos(frame.angle) + glm::cross(frame.axis, reference) * std::sin(frame.angle);
                shapes.AddLine(anchorA, anchorA + turned * kHingeSpokeLength, colour, pass);
            }
        }
    }
    return linesSince(shapes, before);
}

uint32_t EmitContacts(entt::registry& registry, WorldShapes& shapes, const DebugDrawSettings& settings,
                      const std::vector<PhysicsSystem::Contact>& contacts, const DebugDrawPalette& palette) {
    const size_t before = shapes.LineCount();
    const WorldShapePass pass = passOf(settings);

    for (const PhysicsSystem::Contact& contact : contacts) {
        // A contact whose partner has gone (destroyed by a script or the editor since the tick, or its handle recycled)
        // draws nothing, and the others still do.
        if (!settings.Shows(registry, contact.a) && !settings.Shows(registry, contact.b)) continue;
        glm::vec3 point(0.0f);
        if (!ContactPoint(registry, contact, point)) continue;

        const glm::vec4 colour = contact.isTrigger ? palette.trigger : palette.contact;
        const float length = 0.25f + std::max(contact.penetration, 0.0f) * settings.contactScale;
        shapes.AddArrow(point, point + contact.normal * length, colour, 0.1f, pass);
    }
    return linesSince(shapes, before);
}

namespace {

// HP7: the zones as the ray query sees them now.
uint32_t emitHitboxLines(entt::registry& registry, WorldShapes& shapes, const DebugDrawSettings& settings, const DebugDrawPalette& palette) {
    const size_t before = shapes.LineCount();
    std::vector<HitShape> zones;
    HitboxSystem::Gather(registry, zones);
    const WorldShapePass pass = passOf(settings);
    for (const HitShape& zone : zones) {
        if (!settings.Shows(registry, zone.entity)) continue;
        switch (zone.shape) {
        case HitboxShape::Sphere:
            shapes.AddSphere(zone.centre, zone.radius, palette.hitbox, 24, pass);
            break;
        case HitboxShape::Capsule:
            shapes.AddCapsule(zone.endA, zone.endB, zone.radius, palette.hitbox, 24, pass);
            break;
        case HitboxShape::Box:
            shapes.AddOrientedBox(zone.centre,
                                  glm::mat3(zone.axes[0] * zone.halfExtent.x, zone.axes[1] * zone.halfExtent.y, zone.axes[2] * zone.halfExtent.z),
                                  palette.hitbox, pass);
            break;
        }
    }
    return linesSince(shapes, before);
}

} // namespace

DebugDrawStats Emit(entt::registry& registry, WorldShapes& shapes, const DebugDrawSettings& settings,
                    const std::vector<PhysicsSystem::Contact>* held, const DebugDrawPalette& palette) {
    DebugDrawStats stats;
    const size_t droppedBefore = shapes.DroppedVertices();

    if (settings.colliders) stats.colliderLines = EmitColliders(registry, shapes, settings, palette);
    if (settings.joints) stats.jointLines = EmitJoints(registry, shapes, settings, palette);
    if (settings.contacts && held != nullptr) stats.contactLines = EmitContacts(registry, shapes, settings, *held, palette);
    if (settings.hitboxes) stats.hitboxLines = emitHitboxLines(registry, shapes, settings, palette);
    if (settings.ai) stats.aiLines = AiDebug::Emit(registry, shapes, settings, palette);

    stats.droppedVertices = static_cast<uint32_t>(shapes.DroppedVertices() - droppedBefore);
    return stats;
}

std::string FormatDebugDrawBlock(const std::vector<DebugDrawStats>& frames, const DebugDrawSettings& settings) {
    if (!settings.Any() || frames.empty()) return {};

    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "[DebugDraw] Lines per frame over " << frames.size() << " frame(s), median and worst:\n";

    const auto row = [&](const char* name, uint32_t DebugDrawStats::*field) {
        const Column column = columnOf(frames, field);
        out << "  " << name << ": " << column.median << " (worst " << column.worst << ")\n";
    };
    if (settings.colliders) row("Collider lines", &DebugDrawStats::colliderLines);
    if (settings.joints) row("Joint lines", &DebugDrawStats::jointLines);
    if (settings.contacts) row("Contact lines", &DebugDrawStats::contactLines);
    if (settings.hitboxes) row("Hitbox lines", &DebugDrawStats::hitboxLines);
    if (settings.ai) row("AI lines", &DebugDrawStats::aiLines);

    // Left out when nothing was refused, as every other row that is zero all run is: its presence is the finding.
    if (columnOf(frames, &DebugDrawStats::droppedVertices).worst > 0) row("Dropped vertices", &DebugDrawStats::droppedVertices);

    if (settings.contacts) {
        size_t withContacts = 0;
        for (const DebugDrawStats& frame : frames) withContacts += frame.contactLines > 0 ? 1 : 0;
        out << "  Frames with contact lines: " << withContacts << " of " << frames.size() << "\n";
    }
    return out.str();
}

} // namespace Supersonic::DebugDraw
