// The physics debug view: the shapes it draws and the pipelines that draw them.
//
// S22a makes the physics world visible: collider outlines, joint anchors and limits, and the last tick's contacts, written into
// the world-space shape buffer (core/WorldShapes.hpp) once a frame. Almost all of it is arithmetic, and the arithmetic is the
// kind that is wrong without anything saying so: an outline drawn half a cell off still looks like an outline. So the cases here
// hold the DRAWING to the SOLVER. A box is not checked against a formula for a box; probes are placed just outside and just
// inside each drawn face, and PhysicsSystem is asked, in one real step, whether they touch. That is what "draws exactly what
// the solver collides with" means, and it is the only check that keeps a later change to either side from making the picture
// lie.
//
// What is not here is the pixels (test_gpupass draws a line behind a sprite through the real renderer) and the app's frame loop
// (SupersonicApp::Run reaches no suite; the held list it feeds is a class of its own, tested here, and the 30 Hz smoke run
// of tools/check.sh validation covers the wiring).

#include "TestHarness.hpp"
#include "renderer/VulkanPipeline.hpp"

#include "core/Components.hpp"
#include "core/ConvexDecomposition.hpp"
#include "core/ConvexHullCache.hpp"
#include "core/DebugDraw.hpp"
#include "core/Heightfield.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/Joints.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationClock.hpp"
#include "core/StateHash.hpp"
#include "core/TransformSystem.hpp"
#include "core/WorldShapes.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <functional>
#include <limits>
#include <regex>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace Supersonic;

namespace {

// A pipeline-cache handle that is not null, so a test can tell that the one asked for is the one carried. Nothing uses it.
template <typename Handle>
Handle fakeHandle() {
    // A non-dispatchable handle is a pointer on a 64-bit target and an integer on a 32-bit one.
    if constexpr (std::is_pointer_v<Handle>) {
        return reinterpret_cast<Handle>(static_cast<std::uintptr_t>(0x1234));
    } else {
        return static_cast<Handle>(0x1234);
    }
}
vk::PipelineCache fakeCache() { return vk::PipelineCache(fakeHandle<VkPipelineCache>()); }

// ---- The two pipelines that draw the shape lists ----

void testTheTwoShapePipelinesDifferInTheDepthTestAlone() {
    // The overlay list is drawn by a pipeline that is the depth-tested one with the test turned off, and the two bind the same
    // scene descriptor set. A pipeline's layout includes that set's layout, so an overlay built without the compact scene set on
    // a device that chose it (the Vulkan 1.0 and 1.1 phones both games ship on) would be a layout the renderer refuses, or one
    // a GPU with few storage buffers does not accept; neither lavapipe nor either laptop would ever say so. The guard is that
    // both come from ONE function and that this holds them equal in everything else, for the flag both ways.
    const vk::PipelineCache cache = fakeCache();
    for (const bool compact : {false, true}) {
        for (const vk::SampleCountFlagBits samples : {vk::SampleCountFlagBits::e1, vk::SampleCountFlagBits::e4}) {
            const std::string which = std::string(compact ? "compact" : "full") + " scene set, " +
                                      (samples == vk::SampleCountFlagBits::e1 ? "1x" : "4x") + ": ";
            const VulkanPipelineOptions tested = WorldShapePipelineOptions(true, compact, samples, cache);
            const VulkanPipelineOptions overlay = WorldShapePipelineOptions(false, compact, samples, cache);

            CHECK_MSG(tested.depthTest && !overlay.depthTest, which + "the depth test is the one difference asked for");
            CHECK_MSG(!tested.depthWrite && !overlay.depthWrite, which + "neither writes depth: they annotate a world, they are not in it");
            CHECK_MSG(tested.compactSceneSet == compact && overlay.compactSceneSet == compact,
                      which + "both carry the scene-set choice they were asked for");
            CHECK_MSG(tested.samples == samples && overlay.samples == samples, which + "and the sample count of the pass they draw in");
            CHECK_MSG(tested.cache == cache && overlay.cache == cache, which + "and the pipeline cache");

            CHECK_MSG(tested.blendEnable == overlay.blendEnable && tested.blendEquation == overlay.blendEquation,
                      which + "blended the same way");
            CHECK_MSG(tested.cullMode == overlay.cullMode && tested.topology == overlay.topology &&
                          tested.useVertexInput == overlay.useVertexInput,
                      which + "no culling, one primitive, one vertex input");
            CHECK_MSG(tested.vertexBinding == overlay.vertexBinding && tested.vertexAttributes == overlay.vertexAttributes &&
                          tested.vertexAttributeCount == overlay.vertexAttributeCount,
                      which + "and the SAME vertex layout, not two descriptions of one");
            CHECK_MSG(tested.colorAttachmentCount == overlay.colorAttachmentCount && tested.depthBias == overlay.depthBias &&
                          tested.depthBiasConstant == overlay.depthBiasConstant && tested.depthBiasSlope == overlay.depthBiasSlope,
                      which + "the same attachments and no bias on either");
            CHECK_MSG(tested.pushConstantSize == overlay.pushConstantSize && tested.pushConstantStages == overlay.pushConstantStages &&
                          tested.spritesOnly == overlay.spritesOnly,
                      which + "the same push block and the same fragment specialisation");

            // What the pipeline has always been: blended lines, no culling, the position and colour vertex of WorldShapes.
            CHECK_MSG(tested.blendEnable && tested.blendEquation == BlendEquation::Mix, which + "alpha-blended (Mix)");
            CHECK_MSG(tested.cullMode == vk::CullModeFlags(vk::CullModeFlagBits::eNone), which + "a line has no facing");
            CHECK_MSG(tested.topology == vk::PrimitiveTopology::eLineList, which + "a line list");
            CHECK_MSG(tested.useVertexInput && tested.vertexBinding != nullptr && tested.vertexAttributes != nullptr &&
                          tested.vertexAttributeCount == 2,
                      which + "the position and colour layout");
            CHECK_MSG(tested.vertexBinding->stride == sizeof(WorldShapes::Vertex) &&
                          tested.vertexAttributes[0].offset == offsetof(WorldShapes::Vertex, position) &&
                          tested.vertexAttributes[1].offset == offsetof(WorldShapes::Vertex, color),
                      which + "that WorldShapes::Vertex really has");
        }
    }
}

void testEveryOtherPipelineKeepsTheDepthTestItHad() {
    // The field was added last so no positional initialiser changes meaning, and it defaults to ON: a pipeline that never
    // heard of it tests depth exactly as before.
    const VulkanPipelineOptions defaults{};
    CHECK_MSG(defaults.depthTest, "a default-constructed set of options still tests depth");
    CHECK_MSG(defaults.depthWrite, "and writes it, as it did");

    VulkanPipelineOptions positional{false, true};
    CHECK_MSG(positional.depthTest, "a positional initialiser that stopped at the field it was written for is unchanged");
    CHECK_MSG(!positional.depthWrite && positional.blendEnable, "and means what it meant");

    // The screen overlay has no depth attachment at all; its options are unchanged by a field it does not read.
    const VulkanPipelineOptions screen = ScreenOverlayPipelineOptions(nullptr, false);
    CHECK_MSG(screen.depthTest, "the screen overlay's options keep the default");
}

std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

void testTheRendererBuildsBothShapePipelinesFromThatFunctionAndNothingElse() {
    // The parity above is a property of the function. This is that the renderer uses it, with the choice the DEVICE made, for
    // both pipelines, and no longer carries a block of its own that a merge could resolve to the other side: the inline block
    // lost its compactSceneSet line exactly that way once (E0 resolved this file to main's side, and the line was in the
    // friction line). Read as text because the renderer builds nothing without a device.
    const std::string source = readFile("src/renderer/VulkanRenderer.cpp");
    CHECK_MSG(!source.empty(), "src/renderer/VulkanRenderer.cpp is read (the suite runs from the repository root)");

    const std::regex tested(R"(WorldShapePipelineOptions\(\s*true\s*,\s*compact\s*,)");
    const std::regex overlay(R"(WorldShapePipelineOptions\(\s*false\s*,\s*compact\s*,)");
    const auto count = [&](const std::regex& pattern) {
        return static_cast<int>(std::distance(std::sregex_iterator(source.begin(), source.end(), pattern), std::sregex_iterator()));
    };
    CHECK_MSG(count(tested) == 1, "one depth-tested pipeline, from the function, with the device's scene-set choice");
    CHECK_MSG(count(overlay) == 1, "and one overlay pipeline, the same way");
    CHECK_MSG(source.find("shapeOptions") == std::string::npos && source.find("kShapeBinding") == std::string::npos,
              "and the options block it used to build by hand is gone");
    CHECK_MSG(source.find("const bool compact = m_deviceRef.UsesCompactSceneSet();") != std::string::npos,
              "`compact` is the device's choice, the one every other pipeline is built with");
}

// ---- Helpers: reading a drawing back, and asking the solver about it ----

using Line = std::pair<glm::vec3, glm::vec3>;

std::vector<Line> linesOf(const WorldShapes& shapes) {
    std::vector<Line> lines;
    for (const auto* list : {&shapes.Vertices(), &shapes.OverlayVertices()}) {
        for (size_t i = 0; i + 1 < list->size(); i += 2) lines.emplace_back((*list)[i].position, (*list)[i + 1].position);
    }
    return lines;
}

std::vector<glm::vec3> pointsOf(const WorldShapes& shapes) {
    std::vector<glm::vec3> points;
    for (const auto* list : {&shapes.Vertices(), &shapes.OverlayVertices()}) {
        for (const WorldShapes::Vertex& vertex : *list) points.push_back(vertex.position);
    }
    return points;
}

std::vector<glm::vec3> distinct(const std::vector<glm::vec3>& points, float tolerance = 1e-4f) {
    std::vector<glm::vec3> out;
    for (const glm::vec3& p : points) {
        if (std::none_of(out.begin(), out.end(), [&](const glm::vec3& q) { return glm::length(p - q) <= tolerance; })) out.push_back(p);
    }
    return out;
}

glm::vec3 meanOf(const std::vector<glm::vec3>& points) {
    glm::vec3 sum(0.0f);
    for (const glm::vec3& p : points) sum += p;
    return points.empty() ? sum : sum / static_cast<float>(points.size());
}

bool near3(const glm::vec3& a, const glm::vec3& b, float eps = 1e-3f) { return glm::length(a - b) <= eps; }

constexpr float kProbeRadius = 0.05f;

void freeSpace(entt::registry& registry) {
    PhysicsSettings settings;
    settings.gravity = glm::vec3(0.0f);
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
}

entt::entity addTransformed(entt::registry& registry, const glm::vec3& position, const glm::vec3& rotation = glm::vec3(0.0f),
                            const glm::vec3& scale = glm::vec3(1.0f)) {
    const entt::entity entity = registry.create();
    TransformComponent& transform = registry.emplace<TransformComponent>(entity);
    transform.position = position;
    transform.rotation = rotation;
    transform.scale = scale;
    return entity;
}

// How many contacts of ONE real physics step involve `target`, with a small dynamic sphere probe at `centre`. The probe is
// the only thing that can move, in a world with no gravity, so what the step reports is whether the probe touches the
// target's collider - which is what "the outline is where the collider is" means.
int probeContacts(entt::registry& registry, entt::entity target, const glm::vec3& centre) {
    const entt::entity probe = registry.create();
    registry.emplace<TransformComponent>(probe).position = centre;
    registry.emplace<RigidBodyComponent>(probe).mass = 1.0f;
    registry.emplace<SphereColliderComponent>(probe).radius = kProbeRadius;

    std::vector<PhysicsSystem::Contact> contacts;
    PhysicsSystem::Update(registry, 1.0f / 60.0f, &contacts);
    int touching = 0;
    for (const PhysicsSystem::Contact& contact : contacts) {
        if ((contact.a == probe && contact.b == target) || (contact.a == target && contact.b == probe)) ++touching;
    }
    registry.destroy(probe);
    return touching;
}

// A probe 0.01 clear of a surface point `at` whose outward normal is `normal` touches nothing, and one 0.01 into it touches.
void holdSurfacePointToTheSolver(entt::registry& registry, entt::entity target, const glm::vec3& at, const glm::vec3& normal,
                                 const std::string& what) {
    const glm::vec3 n = glm::normalize(normal);
    const int outside = probeContacts(registry, target, at + n * (kProbeRadius + 0.01f));
    const int inside = probeContacts(registry, target, at + n * (kProbeRadius - 0.01f));
    CHECK_MSG(outside == 0, what + ": a probe 0.01 outside the drawn surface touches the collider (" + std::to_string(outside) + " contacts)");
    CHECK_MSG(inside >= 1, what + ": a probe 0.01 inside the drawn surface does not touch the collider");
}

DebugDrawSettings collidersOnly(bool through = true) {
    DebugDrawSettings settings;
    settings.colliders = true;
    settings.throughGeometry = through;
    return settings;
}

// ---- Colliders: the drawing is held to the solver ----

void testABoxIsDrawnWhereTheSolverCollidesWithIt() {
    // Rotated, non-uniformly scaled, parented to a rotated parent, and offset by its `center`: the case in which every rule a
    // box has (the columns of the world matrix, the offset through the whole matrix, half the size times the scale) has to be
    // right at once. The parent's scale is uniform: a rotated child under a non-uniform parent has a sheared matrix, which
    // no collider models.
    entt::registry registry;
    freeSpace(registry);
    const entt::entity parent = addTransformed(registry, glm::vec3(1.0f, 2.0f, 3.0f), glm::vec3(0.2f, 0.5f, -0.3f), glm::vec3(1.5f));
    const entt::entity box = addTransformed(registry, glm::vec3(0.3f, 0.4f, -0.2f), glm::vec3(0.1f, 0.4f, -0.3f),
                                            glm::vec3(1.0f, 2.0f, 0.5f));
    registry.emplace<HierarchyComponent>(box).parent = parent;
    BoxColliderComponent& collider = registry.emplace<BoxColliderComponent>(box);
    collider.size = glm::vec3(1.0f, 1.5f, 2.0f);
    collider.center = glm::vec3(0.2f, -0.1f, 0.3f);
    TransformSystem::UpdateWorldTransforms(registry);

    WorldShapes shapes;
    const DebugDrawStats stats = DebugDraw::Emit(registry, shapes, collidersOnly(), nullptr);
    CHECK_EQ(static_cast<int>(stats.colliderLines), 12);
    CHECK_MSG(shapes.Vertices().empty() && shapes.OverlayVertices().size() == 24, "through geometry by default: all in the overlay list");

    const std::vector<glm::vec3> corners = distinct(pointsOf(shapes));
    CHECK_EQ(static_cast<int>(corners.size()), 8);
    const glm::vec3 centre = meanOf(corners);

    // The box's three axes and half sizes, read off its edges: four parallel edges each.
    struct Axis { glm::vec3 direction; float half; int edges; };
    std::vector<Axis> axes;
    for (const Line& line : linesOf(shapes)) {
        const glm::vec3 along = line.second - line.first;
        const float length = glm::length(along);
        const glm::vec3 direction = along / length;
        bool placed = false;
        for (Axis& axis : axes) {
            if (glm::length(glm::cross(axis.direction, direction)) < 1e-3f && std::fabs(axis.half - length * 0.5f) < 1e-3f) {
                ++axis.edges;
                placed = true;
                break;
            }
        }
        if (!placed) axes.push_back({direction, length * 0.5f, 1});
    }
    CHECK_EQ(static_cast<int>(axes.size()), 3);
    for (const Axis& axis : axes) {
        CHECK_MSG(axis.edges == 4, "four edges along each axis");
        for (const float sign : {1.0f, -1.0f}) {
            holdSurfacePointToTheSolver(registry, box, centre + axis.direction * (sign * axis.half), axis.direction * sign,
                                        "box face at " + std::to_string(sign * axis.half));
        }
    }

    // And the offset counts: the centre of the drawing is the collider's, not the entity's origin.
    glm::mat4 world = registry.get<WorldTransformComponent>(box).matrix;
    CHECK_MSG(near3(centre, glm::vec3(world[3]) + glm::vec3(world * glm::vec4(collider.center, 0.0f))),
              "the drawing is centred where `center` carries the box, not on the entity's origin");
}

void testASphereIsDrawnAtTheLargestScaleAndACapsuleAtItsOwnAxis() {
    // A sphere under a non-uniform scale takes the LONGEST column for its radius (it errs by over-reporting), and a capsule
    // takes the larger lateral scale for its radius and the Y scale for its length, along the rotated Y column.
    {
        entt::registry registry;
        freeSpace(registry);
        const entt::entity sphere = addTransformed(registry, glm::vec3(1.0f, 0.0f, 2.0f), glm::vec3(0.3f, 0.2f, 0.1f), glm::vec3(1.0f, 3.0f, 2.0f));
        SphereColliderComponent& collider = registry.emplace<SphereColliderComponent>(sphere);
        collider.radius = 0.5f;
        collider.center = glm::vec3(0.1f, 0.2f, -0.1f);
        TransformSystem::UpdateWorldTransforms(registry);

        WorldShapes shapes;
        DebugDraw::Emit(registry, shapes, collidersOnly(), nullptr);
        const std::vector<glm::vec3> points = pointsOf(shapes);
        const glm::vec3 centre = meanOf(points);
        const float radius = glm::length(points.front() - centre);
        CHECK_MSG(std::fabs(radius - 1.5f) < 1e-3f, "radius 0.5 under scale (1, 3, 2) is 1.5: the longest column. Drawn " + std::to_string(radius));
        for (const glm::vec3 direction : {glm::vec3(1, 0, 0), glm::vec3(-1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, -1, 0),
                                          glm::vec3(0, 0, 1), glm::vec3(0, 0, -1)}) {
            holdSurfacePointToTheSolver(registry, sphere, centre + direction * radius, direction, "sphere");
        }
    }
    // Both ways round: the larger lateral scale is X in one and Z in the other, so a radius taken from only one of them is wrong in one.
    for (const glm::vec3 scale : {glm::vec3(1.5f, 2.0f, 1.0f), glm::vec3(1.0f, 2.0f, 1.5f)}) {
        entt::registry registry;
        freeSpace(registry);
        const entt::entity capsule = addTransformed(registry, glm::vec3(-1.0f, 0.5f, 0.0f), glm::vec3(0.3f, 0.1f, 0.6f), scale);
        CapsuleColliderComponent& collider = registry.emplace<CapsuleColliderComponent>(capsule);
        collider.radius = 0.4f;
        collider.height = 2.0f;
        collider.center = glm::vec3(0.1f, 0.2f, 0.0f);
        TransformSystem::UpdateWorldTransforms(registry);

        WorldShapes shapes;
        DebugDraw::Emit(registry, shapes, collidersOnly(), nullptr);

        // The four side lines are the longest: read the axis, the two ring centres and the radius off them.
        const std::vector<Line> lines = linesOf(shapes);
        float longest = 0.0f;
        for (const Line& line : lines) longest = std::max(longest, glm::length(line.second - line.first));
        std::vector<Line> sides;
        for (const Line& line : lines) {
            if (glm::length(line.second - line.first) > longest - 1e-3f) sides.push_back(line);
        }
        CHECK_EQ(static_cast<int>(sides.size()), 4);
        if (sides.size() != 4) return;
        const glm::vec3 axis = glm::normalize(sides[0].second - sides[0].first);
        glm::vec3 low(0.0f);
        glm::vec3 high(0.0f);
        for (const Line& side : sides) {
            const bool forward = glm::dot(side.second - side.first, axis) > 0.0f;
            low += forward ? side.first : side.second;
            high += forward ? side.second : side.first;
        }
        low *= 0.25f;
        high *= 0.25f;
        const bool firstForward = glm::dot(sides[0].second - sides[0].first, axis) > 0.0f;
        const glm::vec3 sideOffset = (firstForward ? sides[0].first : sides[0].second) - low;
        const float radius = glm::length(sideOffset);
        CHECK_MSG(std::fabs(radius - 0.6f) < 1e-3f, "radius 0.4 under lateral scales 1.5 and 1 is 0.6: the larger. Drawn " + std::to_string(radius));
        CHECK_MSG(std::fabs(glm::length(high - low) - 2.8f) < 1e-3f,
                  "half height 1 x 2 = 2, less the 0.6 cap, either side of the centre: a straight section of 2.8. Drawn " +
                      std::to_string(glm::length(high - low)));

        holdSurfacePointToTheSolver(registry, capsule, low - axis * radius, -axis, "capsule bottom cap");
        holdSurfacePointToTheSolver(registry, capsule, high + axis * radius, axis, "capsule top cap");
        holdSurfacePointToTheSolver(registry, capsule, (low + high) * 0.5f + glm::normalize(sideOffset) * radius,
                                    sideOffset, "capsule side");
    }
}

void testAHullIsDrawnWhereTheSolverCollidesWithIt() {
    // monument.gltf (test_convexhull's asset) as a hull collider, rotated and non-uniformly scaled. Every vertex drawn is a
    // vertex of the hull the solver collides with, so the farthest drawn vertex along a world axis is a surface point whatever
    // the shape: just outside it nothing touches, and just inside it the probe is on the hull.
    entt::registry registry;
    freeSpace(registry);
    const entt::entity entity = addTransformed(registry, glm::vec3(2.0f, 1.0f, -1.0f), glm::vec3(0.3f, -0.5f, 0.2f), glm::vec3(1.2f, 0.8f, 1.5f));
    ConvexHullColliderComponent& collider = registry.emplace<ConvexHullColliderComponent>(entity);
    collider.sourcePath = "assets/models/monument.gltf";
    TransformSystem::UpdateWorldTransforms(registry);

    WorldShapes shapes;
    const DebugDrawStats stats = DebugDraw::Emit(registry, shapes, collidersOnly(), nullptr);

    const ConvexDecomposition* hull = ConvexHullCache::For(registry).Get(registry, entity, collider);
    CHECK_MSG(hull != nullptr, "the asset builds a hull");
    if (hull == nullptr) return;
    size_t edges = 0;
    for (const ConvexHull& piece : hull->pieces()) edges += piece.edges().size();
    CHECK_MSG(edges > 0 && stats.colliderLines == edges, "one line per edge of every piece: " + std::to_string(stats.colliderLines) +
                                                             " drawn, " + std::to_string(edges) + " edges");

    const std::vector<glm::vec3> points = pointsOf(shapes);
    for (const glm::vec3 direction : {glm::vec3(1, 0, 0), glm::vec3(-1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, -1, 0),
                                      glm::vec3(0, 0, 1), glm::vec3(0, 0, -1)}) {
        glm::vec3 farthest = points.front();
        for (const glm::vec3& p : points) {
            if (glm::dot(p, direction) > glm::dot(farthest, direction)) farthest = p;
        }
        holdSurfacePointToTheSolver(registry, entity, farthest, direction, "hull extreme along " + std::to_string(direction.x) + "," +
                                                                              std::to_string(direction.y) + "," + std::to_string(direction.z));
    }
}

void testAHeightfieldIsDrawnWithOneUniformScale() {
    // NOT the box rule: origin = the world origin, axes = the NORMALISED columns, and ONE scale, the largest column's, for all
    // three axes (so the local space stays a heightfield). Under (1, 2, 3) the field is three times wider and three times as
    // tall, not one wide, two tall and three deep.
    entt::registry registry;
    freeSpace(registry);
    const glm::vec3 position(5.0f, -1.0f, 2.0f);
    const glm::vec3 rotation(0.2f, 0.4f, 0.0f);
    const glm::vec3 scale(1.0f, 2.0f, 3.0f);
    const entt::entity entity = addTransformed(registry, position, rotation, scale);
    HeightfieldColliderComponent& collider = registry.emplace<HeightfieldColliderComponent>(entity);   // 64 x 64, 0.6 high
    TransformSystem::UpdateWorldTransforms(registry);

    DebugDrawSettings settings = collidersOnly();
    settings.heightfieldStride = 4;
    WorldShapes shapes;
    const DebugDrawStats stats = DebugDraw::Emit(registry, shapes, settings, nullptr);

    const Heightfield* field = HeightfieldCache::For(registry).Get(collider);
    CHECK_MSG(field != nullptr && field->valid(), "the field builds");
    if (field == nullptr) return;
    const glm::mat4 world = registry.get<WorldTransformComponent>(entity).matrix;
    glm::mat3 axes;
    for (int i = 0; i < 3; ++i) axes[i] = glm::normalize(glm::vec3(world[i]));
    const float fieldScale = 3.0f;

    // A net of every 4th vertex, and the last: 17 x 17 vertices and 2 x 17 x 16 lines.
    std::vector<uint32_t> indices;
    for (uint32_t i = 0; i < 64; i += 4) indices.push_back(i);
    indices.push_back(63);
    CHECK_EQ(static_cast<int>(stats.colliderLines), 2 * 17 * 16);

    std::vector<glm::vec3> expected;
    for (const uint32_t x : indices) {
        for (const uint32_t z : indices) expected.push_back(glm::vec3(world[3]) + axes * (field->VertexAt(x, z) * fieldScale));
    }
    const std::vector<glm::vec3> drawn = distinct(pointsOf(shapes), 1e-3f);
    CHECK_EQ(static_cast<int>(drawn.size()), static_cast<int>(expected.size()));
    int matched = 0;
    for (const glm::vec3& vertex : drawn) {
        matched += std::any_of(expected.begin(), expected.end(), [&](const glm::vec3& e) { return glm::length(vertex - e) < 1e-3f; }) ? 1 : 0;
    }
    CHECK_MSG(matched == static_cast<int>(drawn.size()), "every drawn vertex is origin + axes * (VertexAt * 3): " +
                                                             std::to_string(matched) + " of " + std::to_string(drawn.size()));

    // The scale is one number: neighbouring drawn vertices four cells apart are 4 x 3 = 12 apart, in every direction.
    const glm::vec3 a = glm::vec3(world[3]) + axes * (field->VertexAt(8, 8) * fieldScale);
    const glm::vec3 b = glm::vec3(world[3]) + axes * (field->VertexAt(12, 8) * fieldScale);
    CHECK_MSG(std::fabs(glm::length(b - a) - 12.0f) < 0.2f, "four cells along x are 12 apart (one scale of 3), not 4 or 8: " +
                                                                std::to_string(glm::length(b - a)));

    // And the drawn surface's height is Heightfield::HeightAt times that scale, along the field's own up: vertex (32, 32) is at the
    // field's local origin in x and z, so its drawn point is the world origin plus the surface height there, times the scale,
    // along the normalised Y column. (HeightAt answers for any x and z; the vertex is one of the net's.)
    float height = 0.0f;
    CHECK_MSG(field->HeightAt(0.0f, 0.0f, height), "the field has a surface at its local origin");
    CHECK_MSG(std::fabs(height - field->VertexAt(32, 32).y) < 1e-4f, "and it is the height of vertex (32, 32)");
    const glm::vec3 surfaceAtOrigin = glm::vec3(world[3]) + axes[1] * (height * fieldScale);
    CHECK_MSG(std::any_of(drawn.begin(), drawn.end(), [&](const glm::vec3& vertex) { return glm::length(vertex - surfaceAtOrigin) < 1e-3f; }),
              "a vertex is drawn at the surface height times the scale above the origin along the field's up");
    CHECK_MSG(std::fabs(glm::dot(surfaceAtOrigin - glm::vec3(world[3]), axes[1]) - height * fieldScale) < 1e-3f, "by that much, and no more");
}

void testAFlatHeightfieldProbeLandsOnTheDrawnSurface() {
    // The solver agrees with the drawing about where a heightfield is: a flat field (no heights, so no slope for a probe to
    // catch on) under the same rotation and non-uniform scale, a probe on its up axis 0.01 above a drawn vertex and 0.01 below.
    entt::registry registry;
    freeSpace(registry);
    const entt::entity entity = addTransformed(registry, glm::vec3(5.0f, -1.0f, 2.0f), glm::vec3(0.2f, 0.4f, 0.0f), glm::vec3(1.0f, 2.0f, 3.0f));
    HeightfieldColliderComponent& collider = registry.emplace<HeightfieldColliderComponent>(entity);
    collider.width = 17;
    collider.depth = 17;
    collider.heightScale = 0.0f;
    TransformSystem::UpdateWorldTransforms(registry);

    WorldShapes shapes;
    DebugDraw::Emit(registry, shapes, collidersOnly(), nullptr);
    const std::vector<glm::vec3> drawn = pointsOf(shapes);
    CHECK_MSG(!drawn.empty(), "a flat field is drawn");
    if (drawn.empty()) return;

    const glm::mat4 world = registry.get<WorldTransformComponent>(entity).matrix;
    const glm::vec3 up = glm::normalize(glm::vec3(world[1]));
    // A drawn vertex near the middle, away from the field's edge.
    glm::vec3 chosen = drawn.front();
    float best = std::numeric_limits<float>::max();
    for (const glm::vec3& p : drawn) {
        const float away = glm::length(p - glm::vec3(world[3]));
        if (away < best) {
            best = away;
            chosen = p;
        }
    }
    holdSurfacePointToTheSolver(registry, entity, chosen, up, "heightfield");
}

void testOnlyTheColliderThatCollidesIsDrawn() {
    // An entity with two colliders collides as the first by the solver's precedence and never as the second, so a picture that
    // drew both would show a shape nothing collides with. Each combination draws exactly what the winner alone draws.
    const auto drawn = [](const std::function<void(entt::registry&, entt::entity)>& build) {
        entt::registry registry;
        const entt::entity entity = addTransformed(registry, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.2f, 0.1f, 0.3f), glm::vec3(1.0f, 1.5f, 2.0f));
        build(registry, entity);
        TransformSystem::UpdateWorldTransforms(registry);
        WorldShapes shapes;
        DebugDraw::Emit(registry, shapes, collidersOnly(), nullptr);
        return pointsOf(shapes);
    };
    const auto addBox = [](entt::registry& r, entt::entity e) { r.emplace<BoxColliderComponent>(e); };
    const auto addCapsule = [](entt::registry& r, entt::entity e) { r.emplace<CapsuleColliderComponent>(e); };
    const auto addSphere = [](entt::registry& r, entt::entity e) { r.emplace<SphereColliderComponent>(e).radius = 0.9f; };
    const auto addHull = [](entt::registry& r, entt::entity e) { r.emplace<ConvexHullColliderComponent>(e).sourcePath = "assets/models/monument.gltf"; };
    const auto addField = [](entt::registry& r, entt::entity e) { r.emplace<HeightfieldColliderComponent>(e).width = 9; };
    const auto samePoints = [](const std::vector<glm::vec3>& a, const std::vector<glm::vec3>& b) {
        if (a.size() != b.size() || a.empty()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            if (glm::length(a[i] - b[i]) > 1e-6f) return false;
        }
        return true;
    };

    const auto box = drawn([&](auto& r, auto e) { addBox(r, e); });
    const auto capsule = drawn([&](auto& r, auto e) { addCapsule(r, e); });
    const auto sphere = drawn([&](auto& r, auto e) { addSphere(r, e); });
    const auto field = drawn([&](auto& r, auto e) { addField(r, e); });
    CHECK_MSG(!box.empty() && !capsule.empty() && !sphere.empty() && !field.empty() && !samePoints(box, capsule) && !samePoints(box, sphere) &&
                  !samePoints(capsule, sphere),
              "the four winners are four different drawings");

    CHECK_MSG(samePoints(drawn([&](auto& r, auto e) { addBox(r, e); addCapsule(r, e); addSphere(r, e); }), box), "Box + Capsule + Sphere is the box");
    CHECK_MSG(samePoints(drawn([&](auto& r, auto e) { addCapsule(r, e); addSphere(r, e); }), capsule), "Capsule + Sphere is the capsule");
    CHECK_MSG(samePoints(drawn([&](auto& r, auto e) { addHull(r, e); addBox(r, e); }), box), "Hull + Box is the box");
    CHECK_MSG(samePoints(drawn([&](auto& r, auto e) { addField(r, e); addSphere(r, e); }), sphere), "Heightfield + Sphere is the sphere");
    CHECK_MSG(samePoints(drawn([&](auto& r, auto e) { addHull(r, e); addField(r, e); }), field), "Hull + Heightfield is the heightfield");

    // The solver agrees: a box 1 across with a sphere of 3 beside it collides as the box. A probe 1.2 from the centre touches
    // the sphere and not the box.
    entt::registry registry;
    freeSpace(registry);
    const entt::entity both = addTransformed(registry, glm::vec3(0.0f));
    registry.emplace<BoxColliderComponent>(both);
    registry.emplace<SphereColliderComponent>(both).radius = 3.0f;
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK_MSG(probeContacts(registry, both, glm::vec3(1.2f, 0.0f, 0.0f)) == 0, "the solver collides it as the box: a probe 1.2 away touches nothing");
}

void testTheClassColoursAndThePass() {
    // A collider's colour is its class: trigger first, then no rigid body (level geometry), kinematic, asleep, awake. And the
    // pass: through geometry by default, depth-tested when asked.
    entt::registry registry;
    const DebugDrawPalette palette;
    const auto make = [&](const std::function<void(entt::registry&, entt::entity)>& decorate) {
        const entt::entity entity = addTransformed(registry, glm::vec3(0.0f));
        registry.emplace<BoxColliderComponent>(entity);
        decorate(registry, entity);
        TransformSystem::UpdateWorldTransforms(registry);
        WorldShapes shapes;
        DebugDraw::Emit(registry, shapes, collidersOnly(), nullptr, palette);
        const glm::vec4 colour = shapes.OverlayVertices().front().color;
        registry.destroy(entity);
        return colour;
    };
    CHECK_MSG(make([](auto&, auto) {}) == palette.staticBody, "no rigid body: static");
    CHECK_MSG(make([](auto& r, auto e) { r.template emplace<RigidBodyComponent>(e); }) == palette.dynamicBody, "awake: dynamic");
    CHECK_MSG(make([](auto& r, auto e) { r.template emplace<RigidBodyComponent>(e).isSleeping = true; }) == palette.sleeping, "asleep");
    CHECK_MSG(make([](auto& r, auto e) { r.template emplace<RigidBodyComponent>(e).isKinematic = true; }) == palette.kinematic, "kinematic");
    CHECK_MSG(make([](auto& r, auto e) { r.template get<BoxColliderComponent>(e).isTrigger = true; r.template emplace<RigidBodyComponent>(e); }) ==
                  palette.trigger,
              "a trigger is a trigger whatever else it is");
    for (const glm::vec4& colour : {palette.staticBody, palette.dynamicBody, palette.sleeping, palette.kinematic, palette.trigger,
                                    palette.joint, palette.jointBroken, palette.contact}) {
        CHECK_MSG(colour.r <= 0.8f && colour.g <= 0.8f && colour.b <= 0.8f, "display-intent values, no channel above 0.8");
    }

    // The pass.
    const entt::entity entity = addTransformed(registry, glm::vec3(0.0f));
    registry.emplace<BoxColliderComponent>(entity);
    TransformSystem::UpdateWorldTransforms(registry);
    WorldShapes through;
    DebugDraw::Emit(registry, through, collidersOnly(true), nullptr);
    WorldShapes tested;
    DebugDraw::Emit(registry, tested, collidersOnly(false), nullptr);
    CHECK_MSG(through.Vertices().empty() && !through.OverlayVertices().empty(), "throughGeometry: the overlay list");
    CHECK_MSG(!tested.Vertices().empty() && tested.OverlayVertices().empty(), "not: the depth-tested list");
}

// ---- Joints ----

void testJointAnchorsAreWhereTheSolverHoldsThem() {
    // A settled Point joint: the two anchors the picture draws are the two points the solver pulls together, so after 120
    // steps they coincide. And a hinge between two bodies. And a joint anchored to the world draws its far end at the world
    // point it was given.
    {
        entt::registry registry;
        const entt::entity body = addTransformed(registry, glm::vec3(0.3f, 2.0f, 0.0f));
        registry.emplace<RigidBodyComponent>(body).mass = 1.0f;
        registry.emplace<SphereColliderComponent>(body).radius = 0.25f;
        JointComponent& joint = registry.emplace<JointComponent>(body);
        joint.type = JointComponent::Type::Point;
        joint.anchor = glm::vec3(0.0f, 0.5f, 0.0f);
        joint.connectedAnchor = glm::vec3(0.0f, 3.0f, 0.0f);   // the world: no connected body
        TransformSystem::UpdateWorldTransforms(registry);

        glm::vec3 a(0.0f);
        glm::vec3 b(0.0f);
        bool hasB = false;
        CHECK_MSG(DebugDraw::JointAnchors(registry, body, a, b, hasB) && hasB, "the joint has two ends");
        CHECK_MSG(near3(b, glm::vec3(0.0f, 3.0f, 0.0f), 1e-6f), "a joint with no connected body draws its far end at connectedAnchor, a world point");
        CHECK_MSG(glm::length(a - b) > 0.4f, "and the near end starts off the point: the error the solver closes");

        for (int i = 0; i < 120; ++i) {
            PhysicsSystem::Update(registry, 1.0f / 60.0f);
            TransformSystem::UpdateWorldTransforms(registry);
        }
        DebugDraw::JointAnchors(registry, body, a, b, hasB);
        CHECK_MSG(glm::length(a - b) < 1e-2f, "after 120 steps the two drawn anchors coincide within 1e-2: " + std::to_string(glm::length(a - b)));
    }
    {
        entt::registry registry;
        freeSpace(registry);
        const entt::entity frame = addTransformed(registry, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(1.0f));
        registry.emplace<BoxColliderComponent>(frame);
        const entt::entity door = addTransformed(registry, glm::vec3(1.2f, 0.0f, 0.0f), glm::vec3(0.0f, 0.2f, 0.0f));
        registry.emplace<RigidBodyComponent>(door).mass = 1.0f;
        registry.emplace<BoxColliderComponent>(door).size = glm::vec3(1.0f, 2.0f, 0.1f);
        JointComponent& hinge = registry.emplace<JointComponent>(door);
        hinge.type = JointComponent::Type::Hinge;
        hinge.connectedBody = frame;
        hinge.anchor = glm::vec3(-0.5f, 0.0f, 0.0f);
        hinge.connectedAnchor = glm::vec3(0.5f, 0.0f, 0.0f);
        TransformSystem::UpdateWorldTransforms(registry);

        for (int i = 0; i < 120; ++i) {
            PhysicsSystem::Update(registry, 1.0f / 60.0f);
            TransformSystem::UpdateWorldTransforms(registry);
        }
        glm::vec3 a(0.0f);
        glm::vec3 b(0.0f);
        bool hasB = false;
        CHECK_MSG(DebugDraw::JointAnchors(registry, door, a, b, hasB) && hasB, "a hinge to a body has both ends");
        CHECK_MSG(glm::length(a - b) < 1e-2f, "a settled hinge: the anchors coincide within 1e-2: " + std::to_string(glm::length(a - b)));
    }
}

void testAHingeIsDrawnWithItsAxisItsLimitsAndWhereItIsNow() {
    // A door hinged to the world, turned 0.7 about Y, with limits -0.5 and 1.2. The angle the picture reads is Joints::
    // HingeAngle's (A relative to B about the axis), worked here by hand too: the references are (0, 0, -1) for B and that
    // turned by 0.7 for A, which is +0.7.
    entt::registry registry;
    const entt::entity door = addTransformed(registry, glm::vec3(2.0f, 1.0f, 0.5f), glm::vec3(0.0f, 0.7f, 0.0f));
    JointComponent& hinge = registry.emplace<JointComponent>(door);
    hinge.type = JointComponent::Type::Hinge;
    hinge.anchor = glm::vec3(-0.5f, 0.0f, 0.0f);
    hinge.connectedAnchor = glm::vec3(1.5f, 1.0f, 0.5f);
    hinge.axis = glm::vec3(0.0f, 1.0f, 0.0f);
    hinge.connectedAxis = glm::vec3(0.0f, 1.0f, 0.0f);
    hinge.useLimit = true;
    hinge.minAngle = -0.5f;
    hinge.maxAngle = 1.2f;
    TransformSystem::UpdateWorldTransforms(registry);

    DebugDraw::HingeFrame frame;
    CHECK_MSG(DebugDraw::HingeFrameOf(registry, door, frame), "a hinge has a frame");
    CHECK_MSG(near3(frame.axis, glm::vec3(0.0f, 1.0f, 0.0f), 1e-5f), "the world axis is up");
    CHECK_MSG(near3(frame.referenceB, glm::vec3(0.0f, 0.0f, -1.0f), 1e-5f), "the world end's reference is perpendicular to the axis: (0, 0, -1)");
    Joints::Constraint byHand;
    byHand.axisA = glm::vec3(0.0f, 1.0f, 0.0f);
    byHand.referenceB = glm::vec3(0.0f, 0.0f, -1.0f);
    byHand.referenceA = glm::vec3(-std::sin(0.7f), 0.0f, -std::cos(0.7f));   // (0, 0, -1) turned 0.7 about +Y
    CHECK_MSG(std::fabs(Joints::HingeAngle(byHand) - 0.7f) < 1e-4f, "the hand-built constraint reads 0.7: the convention is A relative to B, right-handed");
    CHECK_MSG(std::fabs(frame.angle - 0.7f) < 1e-4f, "and so does the frame the picture is drawn from: " + std::to_string(frame.angle));
    CHECK_MSG(frame.useLimit && std::fabs(frame.minAngle + 0.5f) < 1e-6f && std::fabs(frame.maxAngle - 1.2f) < 1e-6f, "with the limits as authored");

    DebugDrawSettings settings;
    settings.joints = true;
    WorldShapes shapes;
    const DebugDrawStats stats = DebugDraw::Emit(registry, shapes, settings, nullptr);
    CHECK_MSG(stats.jointLines > 0 && stats.colliderLines == 0 && stats.contactLines == 0, "joint lines only");

    // Read the arc and the spoke back from the lines: points in the plane of the hinge, at the arc's radius and the spoke's.
    const glm::vec3 anchor = frame.anchor;
    const auto angleOf = [&](const glm::vec3& p) {
        const glm::vec3 v = p - anchor;
        return std::atan2(glm::dot(glm::cross(frame.referenceB, v), frame.axis), glm::dot(frame.referenceB, v));
    };
    float lowest = 100.0f;
    float highest = -100.0f;
    int spokes = 0;
    float spokeAngle = 0.0f;
    for (const Line& line : linesOf(shapes)) {
        for (const glm::vec3 end : {line.first, line.second}) {
            const glm::vec3 offset = end - anchor;
            if (std::fabs(glm::dot(offset, frame.axis)) > 1e-4f) continue;   // not in the plane of the hinge
            const float distance = glm::length(offset);
            if (std::fabs(distance - DebugDraw::kHingeArcRadius) < 1e-3f) {
                lowest = std::min(lowest, angleOf(end));
                highest = std::max(highest, angleOf(end));
            } else if (std::fabs(distance - DebugDraw::kHingeSpokeLength) < 1e-3f) {
                ++spokes;
                spokeAngle = angleOf(end);
            }
        }
    }
    CHECK_MSG(std::fabs(lowest + 0.5f) < 2e-3f, "the arc starts at minAngle: " + std::to_string(lowest));
    CHECK_MSG(std::fabs(highest - 1.2f) < 2e-3f, "and ends at maxAngle: " + std::to_string(highest));
    CHECK_EQ(spokes, 1);
    CHECK_MSG(std::fabs(spokeAngle - 0.7f) < 2e-3f, "the spoke is at the hinge's angle, 0.7: " + std::to_string(spokeAngle));
}

void testAJointIsColouredByItsStateAndATornJointStillDraws() {
    const DebugDrawPalette palette;
    entt::registry registry;
    const entt::entity body = addTransformed(registry, glm::vec3(0.0f, 2.0f, 0.0f));
    JointComponent& joint = registry.emplace<JointComponent>(body);
    joint.type = JointComponent::Type::Point;
    joint.connectedAnchor = glm::vec3(0.0f, 3.0f, 0.0f);
    TransformSystem::UpdateWorldTransforms(registry);

    DebugDrawSettings settings;
    settings.joints = true;
    const auto firstColour = [&] {
        WorldShapes shapes;
        DebugDraw::Emit(registry, shapes, settings, nullptr, palette);
        return shapes.OverlayVertices().front().color;
    };
    CHECK_MSG(firstColour() == palette.joint, "a live joint is the joint colour");
    registry.get<JointComponent>(body).broken = true;
    CHECK_MSG(firstColour() == palette.jointBroken, "a broken joint is red");
    registry.get<JointComponent>(body).broken = false;
    registry.get<JointComponent>(body).enabled = false;
    const glm::vec4 off = firstColour();
    CHECK_MSG(off.r == palette.joint.r && off.a < palette.joint.a, "a disabled joint is the joint colour, dimmed");

    // A joint to a body that has been destroyed: the solver ignores it, and the picture shows where this end was.
    registry.get<JointComponent>(body).enabled = true;
    const entt::entity partner = addTransformed(registry, glm::vec3(1.0f, 2.0f, 0.0f));
    registry.get<JointComponent>(body).connectedBody = partner;
    TransformSystem::UpdateWorldTransforms(registry);
    registry.destroy(partner);
    WorldShapes shapes;
    const DebugDrawStats stats = DebugDraw::Emit(registry, shapes, settings, nullptr, palette);
    CHECK_EQ(static_cast<int>(stats.jointLines), 3);
}

void testADistanceJointIsColouredByItsStrain() {
    const DebugDrawPalette palette;
    CHECK_MSG(DebugDraw::DistanceStrainColour(2.0f, 2.0f, palette) == palette.joint, "at the length it holds: the joint colour");
    CHECK_MSG(DebugDraw::DistanceStrainColour(3.0f, 2.0f, palette) == palette.jointBroken, "stretched by half: fully strained");
    CHECK_MSG(DebugDraw::DistanceStrainColour(1.0f, 2.0f, palette) == palette.jointBroken, "squeezed by half: the same");
    const glm::vec4 slight = DebugDraw::DistanceStrainColour(2.1f, 2.0f, palette);
    CHECK_MSG(slight != palette.joint && slight != palette.jointBroken, "a little off its length is in between");
    CHECK_MSG(slight.r > palette.joint.r && slight.r < palette.jointBroken.r, "and nearer the joint colour than the broken one");

    // Through the emitter: the line of a Distance joint changes colour as its bodies are pulled apart.
    entt::registry registry;
    const entt::entity body = addTransformed(registry, glm::vec3(0.0f, 1.0f, 0.0f));
    JointComponent& joint = registry.emplace<JointComponent>(body);
    joint.type = JointComponent::Type::Distance;
    joint.distance = 2.0f;
    joint.connectedAnchor = glm::vec3(0.0f, 3.0f, 0.0f);
    DebugDrawSettings settings;
    settings.joints = true;
    const auto lineColour = [&](float gap) {
        registry.get<TransformComponent>(body).position = glm::vec3(0.0f, 3.0f - gap, 0.0f);
        TransformSystem::UpdateWorldTransforms(registry);
        WorldShapes shapes;
        DebugDraw::Emit(registry, shapes, settings, nullptr, palette);
        // The line between the two ends comes after the two crosses (three lines each).
        return shapes.OverlayVertices()[12].color;
    };
    const glm::vec4 held = lineColour(2.0f);
    const glm::vec4 pulled = lineColour(3.0f);
    CHECK_MSG(held == palette.joint, "held at its length: the joint colour");
    CHECK_MSG(pulled != held && pulled.r > held.r, "pulled apart by half: strained");
}

// ---- Contacts ----

PhysicsSystem::Contact stepOnce(entt::registry& registry, std::vector<PhysicsSystem::Contact>& all) {
    PhysicsSystem::Update(registry, 1.0f / 60.0f, &all);
    return all.empty() ? PhysicsSystem::Contact{} : all.front();
}

void testAContactIsAnArrowFromInsideTheOverlapAlongTheNormal() {
    // Two boxes overlapping by 0.2 on x: A dynamic at the origin, B static beside it.
    entt::registry registry;
    freeSpace(registry);
    const entt::entity a = addTransformed(registry, glm::vec3(0.0f));
    registry.emplace<RigidBodyComponent>(a).mass = 1.0f;
    registry.emplace<BoxColliderComponent>(a);
    const entt::entity b = addTransformed(registry, glm::vec3(0.8f, 0.0f, 0.0f));
    registry.emplace<BoxColliderComponent>(b);
    TransformSystem::UpdateWorldTransforms(registry);

    std::vector<PhysicsSystem::Contact> contacts;
    const PhysicsSystem::Contact contact = stepOnce(registry, contacts);
    CHECK_MSG(contacts.size() == 1, "the step reports the pair");
    TransformSystem::UpdateWorldTransforms(registry);   // the step moved A a little

    glm::vec3 point(0.0f);
    CHECK_MSG(DebugDraw::ContactPoint(registry, contact, point), "a contact between two live colliders has a point");

    // Where the two bounding boxes overlap (the box A is pushed out of B by the step, so read where they are now).
    const glm::vec3 aPosition = registry.get<TransformComponent>(a).position;
    const float low = 0.8f - 0.5f;
    const float high = aPosition.x + 0.5f;
    CHECK_MSG(point.x >= low - 1e-4f && point.x <= high + 1e-4f && std::fabs(point.y - aPosition.y * 0.5f) <= 0.5f + 1e-4f,
              "the point is inside the overlap of the two boxes' bounds: x " + std::to_string(point.x) + " in [" + std::to_string(low) + ", " +
                  std::to_string(high) + "]");

    WorldShapes shapes;
    DebugDrawSettings settings;
    settings.contacts = true;
    const DebugDrawStats stats = DebugDraw::Emit(registry, shapes, settings, &contacts);
    CHECK_EQ(static_cast<int>(stats.contactLines), 5);
    const std::vector<Line> arrow = linesOf(shapes);
    CHECK_MSG(near3(arrow[0].first, point, 1e-5f), "the arrow starts at the point");
    const glm::vec3 direction = glm::normalize(arrow[0].second - arrow[0].first);
    CHECK_MSG(near3(direction, contact.normal, 1e-4f), "and runs along the contact's normal");
    CHECK_MSG(std::fabs(glm::length(arrow[0].second - arrow[0].first) - (0.25f + std::max(contact.penetration, 0.0f))) < 1e-4f,
              "0.25 plus the penetration long");
    CHECK_MSG(shapes.OverlayVertices().front().color == DebugDrawPalette{}.contact, "in the contact colour");

    // contactScale lengthens it.
    settings.contactScale = 3.0f;
    WorldShapes scaled;
    DebugDraw::Emit(registry, scaled, settings, &contacts);
    CHECK_MSG(glm::length(linesOf(scaled)[0].second - linesOf(scaled)[0].first) > glm::length(arrow[0].second - arrow[0].first),
              "a larger contactScale is a longer arrow");

    // An empty held list draws nothing; no list at all draws nothing.
    WorldShapes none;
    const std::vector<PhysicsSystem::Contact> empty;
    CHECK_EQ(static_cast<int>(DebugDraw::Emit(registry, none, settings, &empty).contactLines), 0);
    CHECK_EQ(static_cast<int>(DebugDraw::Emit(registry, none, settings, nullptr).contactLines), 0);
    CHECK_MSG(none.Empty(), "and nothing was added");
}

void testATriggerContactUsesTheTriggerColour() {
    entt::registry registry;
    freeSpace(registry);
    const entt::entity body = addTransformed(registry, glm::vec3(0.0f));
    registry.emplace<RigidBodyComponent>(body).mass = 1.0f;
    registry.emplace<SphereColliderComponent>(body).radius = 0.5f;
    const entt::entity volume = addTransformed(registry, glm::vec3(0.2f, 0.0f, 0.0f), glm::vec3(0.0f), glm::vec3(4.0f));
    registry.emplace<BoxColliderComponent>(volume).isTrigger = true;
    TransformSystem::UpdateWorldTransforms(registry);

    std::vector<PhysicsSystem::Contact> contacts;
    stepOnce(registry, contacts);
    CHECK_MSG(!contacts.empty() && contacts.front().isTrigger, "the volume reports an overlap");
    DebugDrawSettings settings;
    settings.contacts = true;
    WorldShapes shapes;
    DebugDraw::Emit(registry, shapes, settings, &contacts);
    CHECK_MSG(!shapes.OverlayVertices().empty() && shapes.OverlayVertices().front().color == DebugDrawPalette{}.trigger,
              "a trigger contact is drawn in the trigger colour");
}

void testAContactWhosePartnerIsGoneDrawsNothingAndThrowsNothing() {
    // The held list names entities a script or the editor may have destroyed since the tick, and EnTT gives a recycled index a
    // new version: the guard is valid(), then try_get on everything.
    const auto build = [](entt::registry& registry, std::vector<entt::entity>& bodies) {
        freeSpace(registry);
        for (int i = 0; i < 3; ++i) {
            const entt::entity lower = addTransformed(registry, glm::vec3(static_cast<float>(i) * 10.0f, 0.0f, 0.0f));
            registry.emplace<RigidBodyComponent>(lower).mass = 1.0f;
            registry.emplace<BoxColliderComponent>(lower);
            const entt::entity upper = addTransformed(registry, glm::vec3(static_cast<float>(i) * 10.0f + 0.8f, 0.0f, 0.0f));
            registry.emplace<BoxColliderComponent>(upper);
            bodies.push_back(lower);
            bodies.push_back(upper);
        }
        TransformSystem::UpdateWorldTransforms(registry);
    };
    DebugDrawSettings settings;
    settings.contacts = true;

    {   // destroyed between the step and the emit
        entt::registry registry;
        std::vector<entt::entity> bodies;
        build(registry, bodies);
        std::vector<PhysicsSystem::Contact> contacts;
        PhysicsSystem::Update(registry, 1.0f / 60.0f, &contacts);
        CHECK_EQ(static_cast<int>(contacts.size()), 3);
        registry.destroy(bodies[2]);   // one of the middle pair
        glm::vec3 point(0.0f);
        bool anyGone = false;
        for (const PhysicsSystem::Contact& c : contacts) {
            if (!DebugDraw::ContactPoint(registry, c, point)) anyGone = true;
        }
        CHECK_MSG(anyGone, "ContactPoint says no for the pair with a destroyed body");
        WorldShapes shapes;
        const DebugDrawStats stats = DebugDraw::Emit(registry, shapes, settings, &contacts);
        CHECK_EQ(static_cast<int>(stats.contactLines), 10);   // two arrows of five lines: the others still draw
    }
    {   // destroyed, and its index recycled by something with a collider of its own
        entt::registry registry;
        std::vector<entt::entity> bodies;
        build(registry, bodies);
        std::vector<PhysicsSystem::Contact> contacts;
        PhysicsSystem::Update(registry, 1.0f / 60.0f, &contacts);
        const entt::entity gone = bodies[2];
        registry.destroy(gone);
        const entt::entity recycled = addTransformed(registry, glm::vec3(500.0f, 0.0f, 0.0f));
        registry.emplace<BoxColliderComponent>(recycled);
        CHECK_MSG(entt::to_entity(recycled) == entt::to_entity(gone) && recycled != gone, "the index was recycled under a new version");
        TransformSystem::UpdateWorldTransforms(registry);

        WorldShapes shapes;
        const DebugDrawStats stats = DebugDraw::Emit(registry, shapes, settings, &contacts);
        CHECK_EQ(static_cast<int>(stats.contactLines), 10);
        for (const glm::vec3& p : pointsOf(shapes)) {
            CHECK_MSG(p.x < 100.0f, "nothing is drawn at the entity that took the index");
        }
    }
    {   // a collider removed
        entt::registry registry;
        std::vector<entt::entity> bodies;
        build(registry, bodies);
        std::vector<PhysicsSystem::Contact> contacts;
        PhysicsSystem::Update(registry, 1.0f / 60.0f, &contacts);
        registry.remove<BoxColliderComponent>(bodies[3]);
        WorldShapes shapes;
        const DebugDrawStats stats = DebugDraw::Emit(registry, shapes, settings, &contacts);
        CHECK_EQ(static_cast<int>(stats.contactLines), 10);
    }
}

void testTheHeldListIsTheLastTicksAndIsClearedWhereTheWorldIsGone() {
    PhysicsSystem::Contact first;
    first.penetration = 0.1f;
    PhysicsSystem::Contact second;
    second.penetration = 0.2f;
    second.isTrigger = true;

    DebugContactMemory memory;
    CHECK_MSG(memory.Held().empty(), "nothing before the first tick");
    memory.OnTick({first});
    CHECK_EQ(static_cast<int>(memory.Held().size()), 1);
    // Frames that run no tick do not call it: the held list is still the last tick's, as often as it is read.
    CHECK_MSG(memory.Held().size() == 1 && memory.Held()[0].penetration == 0.1f, "no tick, no tick: still A");
    CHECK_MSG(memory.Held().size() == 1 && memory.Held()[0].penetration == 0.1f, "and still");
    memory.OnTick({second, first});
    CHECK_MSG(memory.Held().size() == 2 && memory.Held()[0].penetration == 0.2f && memory.Held()[1].penetration == 0.1f,
              "the next tick REPLACES it: exactly that tick's, not appended to the last");
    memory.OnTick({});
    CHECK_MSG(memory.Held().empty(), "a tick with no contacts is a tick with none: replaced by nothing");

    memory.OnTick({first});
    memory.Clear();
    CHECK_MSG(memory.Held().empty(), "Clear (a Stop, a scene load) empties it");

    // The emitter draws nothing from a cleared list.
    entt::registry registry;
    WorldShapes shapes;
    DebugDrawSettings settings;
    settings.contacts = true;
    CHECK_EQ(static_cast<int>(DebugDraw::Emit(registry, shapes, settings, &memory.Held()).contactLines), 0);
}

void testASceneAtThirtyHertzReportsAContactOnEveryTick() {
    // The premise of the 30 Hz smoke in tools/check.sh validation: tests/smoke/debugdraw_30hz.scene, stepped as the app steps
    // it (two physics substeps of 1/60 to a 1/30 tick, the tick's contacts the substeps' together), has a contact on EVERY
    // tick. A frame at 60 fps then runs a tick every other frame, and the held list is what the other frames draw.
    entt::registry registry;
    const SerializationResult loaded = SceneSerializer::Deserialize(registry, "tests/smoke/debugdraw_30hz.scene");
    CHECK_MSG(loaded.ok, "the smoke scene loads: " + loaded.message);
    if (!loaded.ok) return;
    const auto* clock = registry.ctx().find<SimulationClock>();
    CHECK_MSG(clock != nullptr && std::fabs(clock->fixedDelta - 1.0f / 30.0f) < 1e-6f, "it is authored at a tick rate of 30");
    if (clock == nullptr) return;
    TransformSystem::UpdateWorldTransforms(registry);

    const int substeps = std::max(1, static_cast<int>(std::lround(clock->fixedDelta / (1.0f / 60.0f))));
    CHECK_EQ(substeps, 2);
    DebugContactMemory memory;
    int ticksWithAContact = 0;
    constexpr int kTicks = 60;
    for (int tick = 0; tick < kTicks; ++tick) {
        std::vector<PhysicsSystem::Contact> tickContacts;
        std::vector<PhysicsSystem::Contact> step;
        for (int sub = 0; sub < substeps; ++sub) {
            PhysicsSystem::Update(registry, clock->fixedDelta / static_cast<float>(substeps), &step);
            tickContacts.insert(tickContacts.end(), step.begin(), step.end());
        }
        memory.OnTick(tickContacts);
        ticksWithAContact += tickContacts.empty() ? 0 : 1;
    }
    CHECK_MSG(ticksWithAContact == kTicks, "a contact on every one of 60 ticks: " + std::to_string(ticksWithAContact));
    CHECK_MSG(!memory.Held().empty() && memory.Held().front().isTrigger, "and it is the trigger's");
}

// ---- Off costs nothing, on moves nothing ----

void testOffDrawsNothingAndOnDrawsExactlyWhatItReports() {
    entt::registry registry;
    for (int i = 0; i < 1000; ++i) {
        const entt::entity entity = addTransformed(registry, glm::vec3(static_cast<float>(i), 0.0f, 0.0f));
        registry.emplace<BoxColliderComponent>(entity);
    }
    TransformSystem::UpdateWorldTransforms(registry);

    WorldShapes off;
    const DebugDrawStats nothing = DebugDraw::Emit(registry, off, DebugDrawSettings{}, nullptr);
    CHECK_MSG(off.Empty() && nothing.TotalLines() == 0 && nothing.droppedVertices == 0, "default settings emit zero vertices");

    WorldShapes shapes;
    const DebugDrawStats stats = DebugDraw::Emit(registry, shapes, collidersOnly(), nullptr);
    CHECK_EQ(static_cast<int>(stats.colliderLines), 12000);
    CHECK_EQ(static_cast<int>(shapes.LineCount()), 12000);
    CHECK_MSG(stats.jointLines == 0 && stats.contactLines == 0 && stats.scriptLines == 0 && stats.droppedVertices == 0,
              "the stats say what was added, per class, and what was refused");

    // A switch off draws nothing of its class.
    WorldShapes jointsOnly;
    DebugDrawSettings joints;
    joints.joints = true;
    CHECK_MSG(DebugDraw::Emit(registry, jointsOnly, joints, nullptr).TotalLines() == 0 && jointsOnly.Empty(), "colliders off: no collider lines");
}

void testAHeightfieldStaysUnderItsLineBudgetAndTheBufferKeepsWholeShapes() {
    entt::registry registry;
    const entt::entity field = addTransformed(registry, glm::vec3(0.0f));
    registry.emplace<HeightfieldColliderComponent>(field);   // 64 x 64
    TransformSystem::UpdateWorldTransforms(registry);

    DebugDrawSettings settings = collidersOnly();
    for (const uint32_t stride : {1u, 2u, 4u, 16u}) {
        settings.heightfieldStride = stride;
        WorldShapes shapes;
        const DebugDrawStats stats = DebugDraw::Emit(registry, shapes, settings, nullptr);
        CHECK_MSG(stats.colliderLines > 0 && stats.colliderLines <= DebugDraw::kHeightfieldLineBudget,
                  "stride " + std::to_string(stride) + " draws " + std::to_string(stats.colliderLines) + " lines, within the budget");
    }

    // A 2049 x 2049 field is a coarser net, not 8 million lines.
    registry.get<HeightfieldColliderComponent>(field).width = 257;
    registry.get<HeightfieldColliderComponent>(field).depth = 257;
    settings.heightfieldStride = 1;
    WorldShapes big;
    const DebugDrawStats bigStats = DebugDraw::Emit(registry, big, settings, nullptr);
    CHECK_MSG(bigStats.colliderLines > 0 && bigStats.colliderLines <= DebugDraw::kHeightfieldLineBudget,
              "a 257 x 257 field at stride 1 is still within the budget: " + std::to_string(bigStats.colliderLines));

    // Overflow: a buffer nearly full refuses a whole box and counts it, and the picture it keeps is whole shapes.
    entt::registry boxes;
    for (int i = 0; i < 5; ++i) {
        boxes.emplace<BoxColliderComponent>(addTransformed(boxes, glm::vec3(static_cast<float>(i), 0.0f, 0.0f)));
    }
    TransformSystem::UpdateWorldTransforms(boxes);
    WorldShapes crowded;
    while (crowded.Vertices().size() + 2 * 12 * 2 + 2 <= WorldShapes::kMaxVertices) {
        crowded.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f));
    }
    const size_t before = crowded.Vertices().size();
    const DebugDrawStats refused = DebugDraw::Emit(boxes, crowded, collidersOnly(), nullptr);
    CHECK_MSG(refused.colliderLines == 24 && refused.droppedVertices == 3 * 24,
              "room for two boxes and a bit: two drawn, three refused and counted whole: " + std::to_string(refused.colliderLines) + " lines, " +
                  std::to_string(refused.droppedVertices) + " dropped");
    CHECK_MSG(crowded.Vertices().size() + crowded.OverlayVertices().size() <= WorldShapes::kMaxVertices &&
                  crowded.OverlayVertices().size() % 24 == 0 && crowded.Vertices().size() == before,
              "the ceiling held, and the overlay holds whole boxes");
}

void testDrawingNeverMovesTheSimulation() {
    // 120 steps of a scene with the emitter running after every step give the SAME state hash and the same bits as the run
    // without it. It only reads the registry; this is the test that says so for the solver, the caches and the hash.
    const auto run = [](bool emit, uint64_t& hash, uint64_t& bits) {
        entt::registry registry;
        PhysicsSettings settings;
        settings.hasGroundPlane = true;
        registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
        for (int i = 0; i < 6; ++i) {
            const entt::entity box = addTransformed(registry, glm::vec3(0.1f * static_cast<float>(i), 0.6f + 1.1f * static_cast<float>(i), 0.0f));
            registry.emplace<RigidBodyComponent>(box).mass = 1.0f;
            registry.emplace<BoxColliderComponent>(box);
        }
        const entt::entity ball = addTransformed(registry, glm::vec3(0.3f, 9.0f, 0.1f));
        registry.emplace<RigidBodyComponent>(ball).mass = 2.0f;
        registry.emplace<SphereColliderComponent>(ball).radius = 0.5f;
        const entt::entity hull = addTransformed(registry, glm::vec3(4.0f, 3.0f, 0.0f), glm::vec3(0.1f, 0.2f, 0.3f));
        registry.emplace<RigidBodyComponent>(hull).mass = 1.0f;
        registry.emplace<ConvexHullColliderComponent>(hull).sourcePrimitive = "Cube";
        const entt::entity swing = addTransformed(registry, glm::vec3(-3.0f, 2.0f, 0.0f));
        registry.emplace<RigidBodyComponent>(swing).mass = 1.0f;
        registry.emplace<SphereColliderComponent>(swing).radius = 0.25f;
        JointComponent& rope = registry.emplace<JointComponent>(swing);
        rope.type = JointComponent::Type::Distance;
        rope.distance = 1.5f;
        rope.connectedAnchor = glm::vec3(-3.0f, 3.5f, 0.0f);
        TransformSystem::UpdateWorldTransforms(registry);

        WorldShapes shapes;
        DebugDrawSettings view;
        view.colliders = view.joints = view.contacts = true;
        std::vector<PhysicsSystem::Contact> contacts;
        for (int step = 0; step < 120; ++step) {
            PhysicsSystem::Update(registry, 1.0f / 60.0f, &contacts);
            TransformSystem::UpdateWorldTransforms(registry);
            if (emit) {
                DebugDraw::Emit(registry, shapes, view, &contacts);
                shapes.Clear();
            }
        }
        hash = StateHash::Compute(registry);
        bits = 1469598103934665603ull;
        for (auto [entity, transform, body] : registry.view<TransformComponent, RigidBodyComponent>().each()) {
            for (const float value : {transform.position.x, transform.position.y, transform.position.z, transform.rotation.x, transform.rotation.y,
                                      transform.rotation.z, body.velocity.x, body.velocity.y, body.velocity.z}) {
                uint32_t word = 0;
                std::memcpy(&word, &value, sizeof word);
                bits = (bits ^ word) * 1099511628211ull;
            }
        }
    };
    uint64_t hashWith = 0;
    uint64_t hashWithout = 0;
    uint64_t bitsWith = 0;
    uint64_t bitsWithout = 0;
    run(true, hashWith, bitsWith);
    run(false, hashWithout, bitsWithout);
    CHECK_MSG(hashWith == hashWithout, "the state hash is the same with the emitter on");
    CHECK_MSG(bitsWith == bitsWithout, "and so is every position, rotation and velocity, to the bit");
    CHECK_MSG(hashWith != 0 && bitsWith != 1469598103934665603ull, "and the scene was a real one that moved");
}

void testAnEntityWithoutAWorldMatrixIsSkippedAndNothingIsWritten() {
    // Edit mode before the first transform pass, a scene mid-load: no WorldTransformComponent, so no collider to place. Skipped
    // without a throw, and the emitter adds nothing to the registry.
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<BoxColliderComponent>(entity);
    const auto before = registry.storage<WorldTransformComponent>().size();
    WorldShapes shapes;
    const DebugDrawStats stats = DebugDraw::Emit(registry, shapes, collidersOnly(), nullptr);
    CHECK_MSG(stats.TotalLines() == 0 && shapes.Empty(), "nothing is drawn for an entity with no world matrix");
    CHECK_MSG(registry.storage<WorldTransformComponent>().size() == before, "and no component was added: the emitter only reads");
}

void testTheDebugDrawBlockPrintsMedianWorstAndTheFramesWithContacts() {
    DebugDrawSettings all;
    all.colliders = all.joints = all.contacts = true;
    std::vector<DebugDrawStats> frames(5);
    const uint32_t colliderLines[5] = {120, 120, 130, 120, 400};
    const uint32_t contactLines[5] = {0, 5, 5, 0, 10};
    for (size_t i = 0; i < frames.size(); ++i) {
        frames[i].colliderLines = colliderLines[i];
        frames[i].contactLines = contactLines[i];
        frames[i].jointLines = 6;
    }
    const std::string text = DebugDraw::FormatDebugDrawBlock(frames, all);
    CHECK_MSG(text.rfind("[DebugDraw] Lines per frame over 5 frame(s), median and worst:\n", 0) == 0, "the header names the frame count: " + text);
    CHECK_MSG(text.find("\n  Collider lines: 120 (worst 400)\n") != std::string::npos, "the median and the worst of the colliders: " + text);
    CHECK_MSG(text.find("\n  Joint lines: 6 (worst 6)\n") != std::string::npos, "joints");
    CHECK_MSG(text.find("\n  Contact lines: 5 (worst 10)\n") != std::string::npos, "contacts");
    CHECK_MSG(text.find("\n  Frames with contact lines: 3 of 5\n") != std::string::npos, "and the frames that had any: " + text);
    CHECK_MSG(text.find("Dropped vertices") == std::string::npos, "no dropped row when nothing was dropped");

    frames[2].droppedVertices = 48;
    CHECK_MSG(DebugDraw::FormatDebugDrawBlock(frames, all).find("\n  Dropped vertices: 0 (worst 48)\n") != std::string::npos,
              "a frame that dropped some puts the row in");

    // Only the classes that were on have rows; nothing at all when none was, or with no frames.
    DebugDrawSettings collidersOnlySettings;
    collidersOnlySettings.colliders = true;
    const std::string only = DebugDraw::FormatDebugDrawBlock(frames, collidersOnlySettings);
    CHECK_MSG(only.find("Collider lines") != std::string::npos && only.find("Joint lines") == std::string::npos &&
                  only.find("Contact lines") == std::string::npos && only.find("Frames with contact lines") == std::string::npos,
              "only the class that was on");
    CHECK_MSG(DebugDraw::FormatDebugDrawBlock(frames, DebugDrawSettings{}).empty(), "no flag on prints nothing");
    CHECK_MSG(DebugDraw::FormatDebugDrawBlock({}, all).empty(), "and no frames print nothing");
}

} // namespace

static void runTests() {
    testTheTwoShapePipelinesDifferInTheDepthTestAlone();
    testEveryOtherPipelineKeepsTheDepthTestItHad();
    testTheRendererBuildsBothShapePipelinesFromThatFunctionAndNothingElse();
    testABoxIsDrawnWhereTheSolverCollidesWithIt();
    testASphereIsDrawnAtTheLargestScaleAndACapsuleAtItsOwnAxis();
    testAHullIsDrawnWhereTheSolverCollidesWithIt();
    testAHeightfieldIsDrawnWithOneUniformScale();
    testAFlatHeightfieldProbeLandsOnTheDrawnSurface();
    testOnlyTheColliderThatCollidesIsDrawn();
    testTheClassColoursAndThePass();
    testJointAnchorsAreWhereTheSolverHoldsThem();
    testAHingeIsDrawnWithItsAxisItsLimitsAndWhereItIsNow();
    testAJointIsColouredByItsStateAndATornJointStillDraws();
    testADistanceJointIsColouredByItsStrain();
    testAContactIsAnArrowFromInsideTheOverlapAlongTheNormal();
    testATriggerContactUsesTheTriggerColour();
    testAContactWhosePartnerIsGoneDrawsNothingAndThrowsNothing();
    testTheHeldListIsTheLastTicksAndIsClearedWhereTheWorldIsGone();
    testASceneAtThirtyHertzReportsAContactOnEveryTick();
    testOffDrawsNothingAndOnDrawsExactlyWhatItReports();
    testAHeightfieldStaysUnderItsLineBudgetAndTheBufferKeepsWholeShapes();
    testDrawingNeverMovesTheSimulation();
    testAnEntityWithoutAWorldMatrixIsSkippedAndNothingIsWritten();
    testTheDebugDrawBlockPrintsMedianWorstAndTheFramesWithContacts();
}

TEST_MAIN("test_debugdraw", 40)
