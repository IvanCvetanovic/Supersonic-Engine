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
// What is not here is the pixels (test_gpupass draws a line behind a sprite through the real renderer, and a frame that is not
// drawn through the real DrawFrame) and the app's frame loop (SupersonicApp::Run reaches no suite; the held list it feeds is a
// class of its own, tested here, the place of the one statement that feeds it is read as text, and the 30 Hz smoke run of
// tools/check.sh validation covers the wiring).
//
// WHAT A PROBE CAN AND CANNOT SAY about a heightfield (see testAHeightfieldIsHeldToTheSolverInExtentAndInHeight): the solver's
// broad phase box for one is built from the per-axis world matrix and its narrow phase uses ONE scale, so under a non-uniform
// scale the sideways extent is probed only where the two agree.

#include "TestHarness.hpp"
#include "renderer/VulkanPipeline.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/ConvexDecomposition.hpp"
#include "core/ConvexHullCache.hpp"
#include "core/DebugDraw.hpp"
#include "core/EntityIds.hpp"
#include "core/ScriptDebugBlock.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptRegistry.hpp"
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
#include <filesystem>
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

// A source file of the checkout, read as text: without the CRs a Windows checkout with core.autocrlf=true holds it with, because the searches span lines.
std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    std::string source = text.str();
    source.erase(std::remove(source.begin(), source.end(), '\r'), source.end());
    return source;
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

// ---- The debug view and the heightfield cache's recency ----
//
// HeightfieldCache::Trim drops, past its caps, the grids nobody asked for in the span since the Trim before it: a step of the solver is one span. The debug view asks for the same grids once a
// frame and used to Trim as well, so a frame with it on counted as a step of its own: over the caps, the grids the step before had asked for and the view had not were built again (160 ms each
// for a 2049 x 2049 map), and a grid the view asked for stayed after the solver had stopped asking.

// Forty distinct fields of 8 x 8, more than the cache's cap of thirty-two: what a step of the solver asks for.
HeightfieldColliderComponent solversField(int i) {
    HeightfieldColliderComponent field;
    field.width = 8;
    field.depth = 8;
    field.heightScale = 1.0f + static_cast<float>(i) * 0.01f;
    return field;
}

void solverStep(HeightfieldCache& cache, int first, int count) {
    cache.Trim();
    for (int i = first; i < first + count; ++i) CHECK(cache.Get(solversField(i)) != nullptr);
}

void testDrawingDoesNotStepTheHeightfieldCachesRecency() {
    for (const bool theWholeWorld : {true, false}) {
        entt::registry registry;
        const entt::entity terrain = addTransformed(registry, glm::vec3(0.0f));
        registry.emplace<HeightfieldColliderComponent>(terrain).width = 9;   // a field of its own, none of the solver's forty
        TransformSystem::UpdateWorldTransforms(registry);
        HeightfieldCache& cache = HeightfieldCache::For(registry);
        solverStep(cache, 0, 40);
        const size_t built = cache.FieldBuilds();
        WorldShapes shapes;
        if (theWholeWorld) {
            CHECK(DebugDraw::EmitColliders(registry, shapes, collidersOnly()) > 0);
        } else {
            CHECK(DebugDraw::EmitColliderOf(registry, shapes, terrain, collidersOnly()) > 0);
        }
        const size_t builtByTheView = cache.FieldBuilds() - built;
        solverStep(cache, 0, 40);
        CHECK_MSG(cache.FieldBuilds() == built + builtByTheView,
                  std::string(theWholeWorld ? "EmitColliders" : "EmitColliderOf") + " between two steps: a field the step before asked for was built again (" +
                      std::to_string(cache.FieldBuilds() - built - builtByTheView) + " of them)");
    }
}

void testTheDebugViewsAskKeepsNoGridInTheSolversCache() {
    // The view shows field 0 (an entity of the world), and a box is in contact with it, so the contact arrow asks for its bounds too. The solver asks for it at the first step and not after.
    entt::registry registry;
    const entt::entity terrain = addTransformed(registry, glm::vec3(0.0f));
    registry.emplace<HeightfieldColliderComponent>(terrain, solversField(0));
    const entt::entity box = addTransformed(registry, glm::vec3(0.0f, 0.5f, 0.0f));
    registry.emplace<BoxColliderComponent>(box);
    TransformSystem::UpdateWorldTransforms(registry);
    HeightfieldCache& cache = HeightfieldCache::For(registry);
    DebugDrawSettings settings = collidersOnly();
    settings.contacts = true;
    PhysicsSystem::Contact touching;
    touching.a = box;
    touching.b = terrain;
    const std::vector<PhysicsSystem::Contact> contacts{touching};
    const auto draw = [&] {
        WorldShapes shapes;
        DebugDraw::Emit(registry, shapes, settings, &contacts);
    };
    solverStep(cache, 0, 40);
    draw();
    solverStep(cache, 1, 39);
    draw();
    cache.Trim();
    CHECK_MSG(cache.FieldCount() == 39, "the field the solver stopped asking for is gone, the view's asking does not keep it: " + std::to_string(cache.FieldCount()) + " held, 39 expected");
}

void testTheDebugViewsOwnGridsAreBoundedAndNotBuiltEveryFrame() {
    // Edit mode: no step ever runs. The view keeps what it shows, so an unchanged field is built once and not once a frame; and a Height Scale that is dragged, a new field every
    // frame, does not grow what it keeps. The Collider tool's outline of the selected entity (EmitColliderOf) is a pass of the view's too and bounds it alone.
    for (const bool theWholeWorld : {true, false}) {
        entt::registry registry;
        const entt::entity terrain = addTransformed(registry, glm::vec3(0.0f));
        registry.emplace<HeightfieldColliderComponent>(terrain).width = 9;
        TransformSystem::UpdateWorldTransforms(registry);
        HeightfieldCache& cache = HeightfieldCache::For(registry);
        const auto draw = [&] {
            WorldShapes shapes;
            CHECK((theWholeWorld ? DebugDraw::EmitColliders(registry, shapes, collidersOnly())
                                 : DebugDraw::EmitColliderOf(registry, shapes, terrain, collidersOnly())) > 0);
        };
        draw();
        const size_t built = cache.FieldBuilds();
        for (int frame = 0; frame < 10; ++frame) draw();
        CHECK_MSG(cache.FieldBuilds() == built, "an unchanged field was built again by " + std::to_string(cache.FieldBuilds() - built) + " of ten frames");
        size_t most = 0;
        for (int frame = 0; frame < 200; ++frame) {
            registry.get<HeightfieldColliderComponent>(terrain).heightScale = 1.0f + static_cast<float>(frame) * 0.001f;
            draw();
            most = std::max(most, cache.FieldCount() + cache.ViewedCount());
        }
        CHECK_MSG(most > 0 && most <= HeightfieldCache::kMaxFields, std::string(theWholeWorld ? "EmitColliders" : "EmitColliderOf") +
                  ": two hundred frames of a dragged Height Scale held " + std::to_string(most) + " grids at most");
    }
}

// `count` copies of the committed ramp: distinct paths, and so distinct pictures in the cache.
std::vector<std::string> rampCopies(const char* name, int count) {
    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() / "supersonic_test_debugdraw" / name;
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    fs::create_directories(folder, ignored);
    std::vector<std::string> paths;
    for (int i = 0; i < count; ++i) {
        const fs::path copy = folder / ("ramp" + std::to_string(i) + ".png");
        CHECK(fs::copy_file("tests/fixtures/heightmap/ramp16.png", copy, ignored));
        paths.push_back(copy.generic_string());
    }
    return paths;
}

// A terrain of its own whose surface is read from `path`.
entt::entity addFileTerrain(entt::registry& registry, const std::string& path) {
    const entt::entity entity = addTransformed(registry, glm::vec3(0.0f));
    registry.emplace<HeightfieldColliderComponent>(entity).sourcePath = path;
    return entity;
}

void testTheDebugViewsPicturesAreBoundedInEditMode() {
    // In edit mode no step runs and so no Trim does: every picture the view decoded was held for ever, one for every file a Source field passed through. The mesh sync and the
    // inspector's Source row ask a file's digest on every frame, which stamps the picture as asked, so the bound has to be one the view's passes keep.
    const std::vector<std::string> paths = rampCopies("edit", 40);
    for (const bool theWholeWorld : {true, false}) {
        entt::registry registry;
        const entt::entity terrain = addFileTerrain(registry, paths[0]);
        TransformSystem::UpdateWorldTransforms(registry);
        HeightfieldCache& cache = HeightfieldCache::For(registry);
        size_t most = 0;
        for (const std::string& path : paths) {
            auto& collider = registry.get<HeightfieldColliderComponent>(terrain);
            collider.sourcePath = path;
            HeightfieldCache::DigestOf(registry, collider);
            WorldShapes shapes;
            CHECK((theWholeWorld ? DebugDraw::EmitColliders(registry, shapes, collidersOnly())
                                 : DebugDraw::EmitColliderOf(registry, shapes, terrain, collidersOnly())) > 0);
            most = std::max(most, cache.ImageCount());
        }
        CHECK_MSG(most <= HeightfieldCache::kMaxImages + 1, std::string(theWholeWorld ? "EmitColliders" : "EmitColliderOf") + ": forty files passed through a Source field held " +
                  std::to_string(most) + " pictures at most");
        CHECK_EQ(cache.ImageDecodes(), paths.size());
    }
}

void testTheDebugViewKeepsThePicturesSomebodyStillAsksFor() {
    // More files than the cap, all in the world: none of their pictures goes, and none is read twice, whoever does the asking.
    const std::vector<std::string> paths = rampCopies("kept", 12);
    {
        // The view alone, over frames of edit mode.
        entt::registry registry;
        for (const std::string& path : paths) addFileTerrain(registry, path);
        TransformSystem::UpdateWorldTransforms(registry);
        HeightfieldCache& cache = HeightfieldCache::For(registry);
        for (int frame = 0; frame < 8; ++frame) {
            WorldShapes shapes;
            CHECK(DebugDraw::EmitColliders(registry, shapes, collidersOnly()) > 0);
        }
        CHECK_MSG(cache.ImageCount() == paths.size() && cache.ImageDecodes() == paths.size(),
                  "a terrain on screen keeps its picture: " + std::to_string(cache.ImageCount()) + " held, " + std::to_string(cache.ImageDecodes()) + " reads");
    }
    {
        // The solver asks for every one by a grid hit, and the Collider tool shows one. No digest is asked, so the hit is all that keeps the others.
        entt::registry registry;
        std::vector<entt::entity> terrains;
        for (const std::string& path : paths) terrains.push_back(addFileTerrain(registry, path));
        TransformSystem::UpdateWorldTransforms(registry);
        HeightfieldCache& cache = HeightfieldCache::For(registry);
        for (int frame = 0; frame < 8; ++frame) {
            cache.Trim();
            for (const entt::entity terrain : terrains) CHECK(cache.Get(registry.get<HeightfieldColliderComponent>(terrain)) != nullptr);
            WorldShapes shapes;
            CHECK(DebugDraw::EmitColliderOf(registry, shapes, terrains[0], collidersOnly()) > 0);
        }
        CHECK_MSG(cache.ImageCount() == paths.size() && cache.ImageDecodes() == paths.size(),
                  "a grid the solver asks for keeps its picture through the view's passes: " + std::to_string(cache.ImageCount()) + " held");
    }
    {
        // The state hash asks a switched-off terrain's file on every tick, and the view does not show it.
        entt::registry registry;
        std::vector<entt::entity> terrains;
        for (const std::string& path : paths) terrains.push_back(addFileTerrain(registry, path));
        TransformSystem::UpdateWorldTransforms(registry);
        for (size_t i = 0; i < 6; ++i) Activation::SetActive(registry, terrains[i], false);
        HeightfieldCache& cache = HeightfieldCache::For(registry);
        for (int frame = 0; frame < 8; ++frame) {
            cache.Trim();
            for (const entt::entity terrain : terrains) HeightfieldCache::DigestOf(registry, registry.get<HeightfieldColliderComponent>(terrain));
            WorldShapes shapes;
            CHECK(DebugDraw::EmitColliders(registry, shapes, collidersOnly()) > 0);
        }
        CHECK_MSG(cache.ImageDecodes() == paths.size(), "a file the hash asks on every tick is not read again: " + std::to_string(cache.ImageDecodes()) + " reads");
    }
    {
        // What the view looks at is not thereby the solver's: a file the solver stopped asking for goes at its Trim, past the cap, although the view still shows it.
        entt::registry registry;
        std::vector<entt::entity> terrains;
        for (size_t i = 0; i < HeightfieldCache::kMaxImages + 1; ++i) terrains.push_back(addFileTerrain(registry, paths[i]));
        TransformSystem::UpdateWorldTransforms(registry);
        HeightfieldCache& cache = HeightfieldCache::For(registry);
        const auto step = [&](size_t count) {
            cache.Trim();
            for (size_t i = 0; i < count; ++i) CHECK(cache.Get(registry.get<HeightfieldColliderComponent>(terrains[i])) != nullptr);
            WorldShapes shapes;
            CHECK(DebugDraw::EmitColliders(registry, shapes, collidersOnly()) > 0);
        };
        step(HeightfieldCache::kMaxImages + 1);
        step(HeightfieldCache::kMaxImages);
        cache.Trim();
        CHECK_MSG(cache.ImageCount() == HeightfieldCache::kMaxImages, "the file the solver stopped asking for is gone: " + std::to_string(cache.ImageCount()) + " held");
    }
}

void testTheDebugViewAndTheCollidersToolTogetherBuildNothingTwice() {
    // The debug view and the Collider tool both draw in one frame of the editor: two passes. Past the caps a window of one pass let go of everything the other pass had not
    // looked at, and it was built (or read from disk) again on every frame.
    const std::vector<std::string> paths = rampCopies("both", 12);
    entt::registry registry;
    std::vector<entt::entity> terrains;
    for (int i = 0; i < 40; ++i) {
        const entt::entity terrain = addTransformed(registry, glm::vec3(0.0f));
        registry.emplace<HeightfieldColliderComponent>(terrain, solversField(i));
        terrains.push_back(terrain);
    }
    for (const std::string& path : paths) terrains.push_back(addFileTerrain(registry, path));
    TransformSystem::UpdateWorldTransforms(registry);
    HeightfieldCache& cache = HeightfieldCache::For(registry);
    size_t built = 0;
    for (int frame = 0; frame < 6; ++frame) {
        for (size_t i = 40; i < terrains.size(); ++i) HeightfieldCache::DigestOf(registry, registry.get<HeightfieldColliderComponent>(terrains[i]));   // the mesh sync
        WorldShapes tool;
        CHECK(DebugDraw::EmitColliderOf(registry, tool, terrains[0], collidersOnly()) > 0);
        WorldShapes view;
        CHECK(DebugDraw::EmitColliders(registry, view, collidersOnly()) > 0);
        if (frame == 0) built = cache.FieldBuilds();
    }
    CHECK_MSG(cache.FieldBuilds() == built, "fields were built again by " + std::to_string(cache.FieldBuilds() - built) + " in five frames of both passes");
    CHECK_MSG(cache.ImageDecodes() == paths.size() && cache.ImageCount() == paths.size(),
              "and no picture was read again: " + std::to_string(cache.ImageDecodes()) + " reads, " + std::to_string(cache.ImageCount()) + " held");
}

void testTheDebugViewsGridsAreBoundedInBytes() {
    // Eight 2049 x 2049 grids are past the 128 MiB budget, a count far under the cap of 32: a Height Scale dragged over such a map must not climb past them.
    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() / "supersonic_test_debugdraw" / "bytes";
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    fs::create_directories(folder, ignored);
    const std::string path = (folder / "big.r16").generic_string();
    {
        const std::vector<char> samples(size_t{2049} * 2049 * 2, 0x20);
        std::ofstream out(path, std::ios::binary);
        out.write(samples.data(), static_cast<std::streamsize>(samples.size()));
    }
    entt::registry registry;
    HeightfieldCache& cache = HeightfieldCache::For(registry);
    HeightfieldColliderComponent collider;
    collider.sourcePath = path;
    collider.width = 2049;
    collider.depth = 2049;
    size_t most = 0;
    for (int pass = 0; pass < 20; ++pass) {
        cache.TrimViews();
        collider.heightScale = 1.0f + static_cast<float>(pass);
        CHECK(cache.View(collider) != nullptr);
        most = std::max(most, cache.ViewedCount());
    }
    CHECK_MSG(most > 0 && uint64_t{most} * 2049 * 2049 * sizeof(float) <= HeightfieldCache::kMaxFieldBytes + uint64_t{2049} * 2049 * sizeof(float),
              "twenty passes of a dragged Height Scale over a 2049 x 2049 map held " + std::to_string(most) + " grids");
    CHECK_EQ(cache.ImageDecodes(), size_t{1});
    fs::remove_all(folder, ignored);
}

void testTheDebugViewsOwnGridsGiveWayToTheSolversAndToAChangedFile() {
    for (const bool fromFile : {false, true}) {
        entt::registry registry;
        const entt::entity terrain = addTransformed(registry, glm::vec3(0.0f));
        HeightfieldColliderComponent& collider = registry.emplace<HeightfieldColliderComponent>(terrain);
        collider.width = 9;
        if (fromFile) collider.sourcePath = "tests/fixtures/heightmap/ramp16.png";
        TransformSystem::UpdateWorldTransforms(registry);
        HeightfieldCache& cache = HeightfieldCache::For(registry);
        const auto draw = [&] {
            WorldShapes shapes;
            CHECK(DebugDraw::EmitColliders(registry, shapes, collidersOnly()) > 0);
        };
        draw();
        CHECK_MSG(cache.ViewedCount() == 1 && cache.FieldCount() == 0, "the view made the field for itself");
        if (fromFile) {
            // A file the watcher says changed goes from what the view holds too.
            CHECK_EQ(cache.Invalidate("tests/fixtures/heightmap/ramp16.png"), size_t{2});   // the picture and the view's grid
            CHECK_EQ(cache.ViewedCount(), size_t{0});
        } else {
            // A step takes the field up: the view lets its own copy go and shows the solver's, without building it again.
            cache.Trim();
            CHECK(cache.Get(collider) != nullptr);
            const size_t built = cache.FieldBuilds();
            draw();
            CHECK_MSG(cache.FieldBuilds() == built, "the view built a field the solver already held");
            CHECK_MSG(cache.ViewedCount() == 0, "the view kept a second copy of the field the solver holds");
        }
    }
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

void testAHeightfieldIsHeldToTheSolverInExtentAndInHeight() {
    // The guard for the heightfield's ONE-uniform-scale rule, which the other heightfield case holds only to its own copy of the
    // formula. Under rotation (0.2, 0.4, 0):
    //  * a FLAT field, whose surface is the same plane at any scale, is held by its EDGES: a probe 0.01 inside the middle of an
    //    edge touches and one just outside (a radius and 0.01 away) does not. A drawing at the wrong scale, about the wrong
    //    origin or along the wrong axes has its edge somewhere the solver's is not, and one of the two probes is wrong.
    //  * a field with HILLS is held by its HEIGHT under scale (1, 2, 3): a probe 0.01 above the highest drawn vertex that is clear
    //    of the edge and on gentle ground touches nothing and one 0.01 into it does. Heights drawn at the wrong scale, or at the
    //    entity's Y scale (2) rather than the largest column's (3), put that vertex below where the solver's surface is.
    // WHAT IS NOT HELD HERE, and why: the SIDEWAYS extent under a non-uniform scale, along an axis whose scale is not the largest.
    // The solver's narrow phase is one scale (the field the drawing shows), but its broad phase box for a heightfield is built
    // from the per-axis world matrix, so a body beyond that box is never tested: under (1, 2, 3) the solver collides in x only out
    // to 1 x the field's half size (measured: contacts from -8.5 to 7.5 where the one-scale field spans -25.5 to 22.5). A probe
    // there would be asking the solver about a broad phase, so the sideways edges are probed under a UNIFORM scale, and under
    // (1, 2, 3) only along z, the axis that is the largest.
    const glm::vec3 position(5.0f, -1.0f, 2.0f);
    const glm::vec3 rotation(0.2f, 0.4f, 0.0f);
    const auto columnsOf = [](const glm::mat4& world) {
        glm::mat3 axes;
        for (int i = 0; i < 3; ++i) axes[i] = glm::normalize(glm::vec3(world[i]));
        return axes;
    };
    const auto farthestAlong = [](const std::vector<glm::vec3>& points, const glm::vec3& direction) {
        glm::vec3 farthest = points.front();
        for (const glm::vec3& p : points) {
            if (glm::dot(p, direction) > glm::dot(farthest, direction)) farthest = p;
        }
        return farthest;
    };

    // The edges of a flat field under `scale`: the plane in the middle, and each of `edges` (0 and 1 are the field's x edges, 2 and 3
    // its z edges).
    const auto holdAFlatFieldsEdges = [&](const glm::vec3& scale, const std::vector<int>& edges, const std::string& name) {
        entt::registry registry;
        freeSpace(registry);
        const entt::entity entity = addTransformed(registry, position, rotation, scale);
        HeightfieldColliderComponent& collider = registry.emplace<HeightfieldColliderComponent>(entity);
        collider.width = 17;
        collider.depth = 17;
        collider.heightScale = 0.0f;
        TransformSystem::UpdateWorldTransforms(registry);

        WorldShapes shapes;
        DebugDraw::Emit(registry, shapes, collidersOnly(), nullptr);
        const std::vector<glm::vec3> drawn = pointsOf(shapes);
        CHECK_MSG(!drawn.empty(), name + ": a flat field is drawn");
        if (drawn.empty()) return;

        const glm::mat3 axes = columnsOf(registry.get<WorldTransformComponent>(entity).matrix);
        const glm::vec3 up = axes[1];
        // The net's vertices are symmetric about its middle vertex, which is the mean, and on the surface (it is flat).
        const glm::vec3 middle = meanOf(drawn);

        // The plane, in the middle of the field: 0.01 above it nothing touches and 0.01 into it the probe does.
        holdSurfacePointToTheSolver(registry, entity, middle, up, name + ", its plane");

        const float skim = kProbeRadius - 0.01f;   // a centre this far above the plane touches it, wherever it is over the field
        const glm::vec3 directions[4] = {axes[0], -axes[0], axes[2], -axes[2]};
        for (const int which : edges) {
            const glm::vec3 outward = directions[which];
            // The middle of that edge, not a corner: a probe exactly on a corner is on the boundary of the cell range, and which
            // side of it rounding puts the probe on is not what is being asked.
            const glm::vec3 edge = middle + outward * glm::dot(farthestAlong(drawn, outward) - middle, outward);
            const std::string label = name + ", the edge towards " + (which < 2 ? "x" : "z") + (which % 2 == 0 ? "+" : "-");
            const int inside = probeContacts(registry, entity, edge - outward * 0.01f + up * skim);
            const int outside = probeContacts(registry, entity, edge + outward * (kProbeRadius + 0.01f) + up * skim);
            CHECK_MSG(inside >= 1, label + ": a probe 0.01 inside the drawn edge does not touch the field");
            CHECK_MSG(outside == 0, label + ": a probe just outside the drawn edge touches the field (" + std::to_string(outside) +
                                        " contacts): the solver's field is wider than the drawing");
        }
    };
    holdAFlatFieldsEdges(glm::vec3(3.0f), {0, 1, 2, 3}, "flat heightfield, uniform scale 3");
    holdAFlatFieldsEdges(glm::vec3(1.0f, 2.0f, 3.0f), {2, 3}, "flat heightfield, scale (1, 2, 3)");

    {   // the height of a field with hills
        entt::registry registry;
        freeSpace(registry);
        const entt::entity entity = addTransformed(registry, position, rotation, glm::vec3(1.0f, 2.0f, 3.0f));
        HeightfieldColliderComponent& collider = registry.emplace<HeightfieldColliderComponent>(entity);
        collider.width = 17;
        collider.depth = 17;   // heightScale 0.6, the default
        TransformSystem::UpdateWorldTransforms(registry);

        DebugDrawSettings settings = collidersOnly();
        settings.heightfieldStride = 1;   // every vertex is drawn
        WorldShapes shapes;
        DebugDraw::Emit(registry, shapes, settings, nullptr);

        const Heightfield* field = HeightfieldCache::For(registry).Get(collider);
        CHECK_MSG(field != nullptr && field->valid(), "the field builds");
        if (field == nullptr) return;

        // The highest vertex two cells or more from every edge. Not a vertex on the edge (a probe over the boundary is not a
        // question about heights), and the steepest rise from it to a neighbour is checked to be gentle, so that a probe a
        // radius and 0.01 above it cannot reach a rising slope beside it.
        uint32_t crestX = 2;
        uint32_t crestZ = 2;
        for (uint32_t z = 2; z + 2 < field->depth(); ++z) {
            for (uint32_t x = 2; x + 2 < field->width(); ++x) {
                if (field->VertexAt(x, z).y > field->VertexAt(crestX, crestZ).y) {
                    crestX = x;
                    crestZ = z;
                }
            }
        }
        const glm::vec3 crestLocal = field->VertexAt(crestX, crestZ);
        float steepest = 0.0f;
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dz == 0) continue;
                const glm::vec3 beside = field->VertexAt(crestX + dx, crestZ + dz);
                steepest = std::max(steepest, (beside.y - crestLocal.y) / glm::length(glm::vec2(beside.x - crestLocal.x, beside.z - crestLocal.z)));
            }
        }
        CHECK_MSG(crestLocal.y > 0.3f, "the crest is well above the field's origin plane, so a wrong scale puts it far off: " +
                                           std::to_string(crestLocal.y));
        CHECK_MSG(steepest < 0.4f, "and the ground beside it never rises more than 0.4 (22 degrees) from it: " + std::to_string(steepest));

        // The DRAWN vertex nearest to where that vertex belongs under the card's placement; it has to be there for the probe to be
        // about the drawing at all.
        const glm::mat4 world = registry.get<WorldTransformComponent>(entity).matrix;
        const glm::mat3 axes = columnsOf(world);
        const glm::vec3 expected = glm::vec3(world[3]) + axes * (crestLocal * 3.0f);
        const std::vector<glm::vec3> drawn = pointsOf(shapes);
        glm::vec3 nearest = drawn.front();
        for (const glm::vec3& p : drawn) {
            if (glm::length(p - expected) < glm::length(nearest - expected)) nearest = p;
        }
        CHECK_MSG(glm::length(nearest - expected) < 1e-3f, "a vertex is drawn where the crest belongs: " + std::to_string(glm::length(nearest - expected)) + " off");
        holdSurfacePointToTheSolver(registry, entity, nearest, axes[1], "heightfield, above its drawn crest");
    }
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

// What a hinge's drawing says, read back from the lines alone: the angles, measured from the frame's referenceB and right-handed about its
// axis, of the arc's two ends (points in the plane of the hinge at the arc's radius from the anchor) and of the spoke (a point at the
// spoke's length).
struct HingeReading {
    float lowest{100.0f};
    float highest{-100.0f};
    int spokes{0};
    float spokeAngle{0.0f};
};

HingeReading readHingeBack(const WorldShapes& shapes, const DebugDraw::HingeFrame& frame) {
    const glm::vec3 anchor = frame.anchor;
    const auto angleOf = [&](const glm::vec3& p) {
        const glm::vec3 v = p - anchor;
        return std::atan2(glm::dot(glm::cross(frame.referenceB, v), frame.axis), glm::dot(frame.referenceB, v));
    };
    HingeReading reading;
    for (const Line& line : linesOf(shapes)) {
        for (const glm::vec3 end : {line.first, line.second}) {
            const glm::vec3 offset = end - anchor;
            if (std::fabs(glm::dot(offset, frame.axis)) > 1e-4f) continue;   // not in the plane of the hinge
            const float distance = glm::length(offset);
            if (std::fabs(distance - DebugDraw::kHingeArcRadius) < 1e-3f) {
                reading.lowest = std::min(reading.lowest, angleOf(end));
                reading.highest = std::max(reading.highest, angleOf(end));
            } else if (std::fabs(distance - DebugDraw::kHingeSpokeLength) < 1e-3f) {
                ++reading.spokes;
                reading.spokeAngle = angleOf(end);
            }
        }
    }
    return reading;
}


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

    const HingeReading drawn = readHingeBack(shapes, frame);
    const float lowest = drawn.lowest;
    const float highest = drawn.highest;
    const int spokes = drawn.spokes;
    const float spokeAngle = drawn.spokeAngle;
    CHECK_MSG(std::fabs(lowest + 0.5f) < 2e-3f, "the arc starts at minAngle: " + std::to_string(lowest));
    CHECK_MSG(std::fabs(highest - 1.2f) < 2e-3f, "and ends at maxAngle: " + std::to_string(highest));
    CHECK_EQ(spokes, 1);
    CHECK_MSG(std::fabs(spokeAngle - 0.7f) < 2e-3f, "the spoke is at the hinge's angle, 0.7: " + std::to_string(spokeAngle));
}

void testABodyToBodyHingeIsDrawnWhereTheSolverHoldsIt() {
    // The connected END of a hinge between two bodies: the anchor through the other body's whole basis (rotation and scale), and
    // the other body's reference direction turning with the other body. Magic Portals builds every hinge this way (a door and
    // its frame), and the world-anchored case above has no connected body at all. The frame is rotated 0.6 about Y and scaled
    // (1.5, 2, 0.8); the door is rotated 1.0 about Y and scaled (2, 1, 1), so the two scales and the two turns are all different.
    const auto build = [](entt::registry& registry, entt::entity& door, entt::entity& frame) {
        freeSpace(registry);
        frame = addTransformed(registry, glm::vec3(1.2f, 0.5f, -0.3f), glm::vec3(0.0f, 0.6f, 0.0f), glm::vec3(1.5f, 2.0f, 0.8f));
        door = addTransformed(registry, glm::vec3(2.0f, 0.5f, 0.6f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(2.0f, 1.0f, 1.0f));
        registry.emplace<RigidBodyComponent>(door).mass = 1.0f;
        registry.emplace<BoxColliderComponent>(door).size = glm::vec3(1.0f, 2.0f, 0.1f);
        JointComponent& hinge = registry.emplace<JointComponent>(door);
        hinge.type = JointComponent::Type::Hinge;
        hinge.connectedBody = frame;
        hinge.anchor = glm::vec3(-0.5f, 0.0f, 0.0f);
        hinge.connectedAnchor = glm::vec3(0.5f, 0.0f, 0.2f);
        hinge.axis = glm::vec3(0.0f, 1.0f, 0.0f);
        hinge.connectedAxis = glm::vec3(0.0f, 1.0f, 0.0f);
        hinge.useLimit = true;
        hinge.minAngle = -0.5f;
        hinge.maxAngle = 1.2f;
        TransformSystem::UpdateWorldTransforms(registry);
    };

    {   // the angle, the arc and the spoke, before anything moves: worked by hand
        entt::registry registry;
        entt::entity door = entt::null;
        entt::entity frameBody = entt::null;
        build(registry, door, frameBody);

        DebugDraw::HingeFrame frame;
        CHECK_MSG(DebugDraw::HingeFrameOf(registry, door, frame), "a hinge between two bodies has a frame");
        CHECK_MSG(near3(frame.axis, glm::vec3(0.0f, 1.0f, 0.0f), 1e-5f), "the axis is up");
        // The door's reference is (0, 0, -1) turned 1.0 about Y, the frame's the same turned 0.6: whatever the scales.
        CHECK_MSG(near3(frame.referenceA, glm::vec3(-std::sin(1.0f), 0.0f, -std::cos(1.0f)), 1e-4f), "the door's reference turns with the door");
        CHECK_MSG(near3(frame.referenceB, glm::vec3(-std::sin(0.6f), 0.0f, -std::cos(0.6f)), 1e-4f),
                  "and the frame's with the FRAME: (0, 0, -1) turned 0.6, not 1.0. Drawn (" + std::to_string(frame.referenceB.x) + ", " +
                      std::to_string(frame.referenceB.y) + ", " + std::to_string(frame.referenceB.z) + ")");
        CHECK_MSG(std::fabs(frame.angle - 0.4f) < 1e-4f, "the hinge reads the door relative to the frame: 1.0 - 0.6 = 0.4: " + std::to_string(frame.angle));

        DebugDrawSettings settings;
        settings.joints = true;
        WorldShapes shapes;
        DebugDraw::Emit(registry, shapes, settings, nullptr);
        const HingeReading drawn = readHingeBack(shapes, frame);
        CHECK_MSG(std::fabs(drawn.lowest + 0.5f) < 2e-3f, "the arc starts at minAngle, measured from the frame's reference: " + std::to_string(drawn.lowest));
        CHECK_MSG(std::fabs(drawn.highest - 1.2f) < 2e-3f, "and ends at maxAngle: " + std::to_string(drawn.highest));
        CHECK_EQ(drawn.spokes, 1);
        CHECK_MSG(std::fabs(drawn.spokeAngle - 0.4f) < 2e-3f, "the spoke is at 0.4: " + std::to_string(drawn.spokeAngle));
    }
    {   // the two anchors, where the solver brings them: the connected one through the frame's scaled and turned basis
        entt::registry registry;
        entt::entity door = entt::null;
        entt::entity frameBody = entt::null;
        build(registry, door, frameBody);

        glm::vec3 a(0.0f);
        glm::vec3 b(0.0f);
        bool hasB = false;
        CHECK_MSG(DebugDraw::JointAnchors(registry, door, a, b, hasB) && hasB, "the joint has two ends");
        // By hand: the frame's origin plus (0.5, 0, 0.2) scaled by (1.5, 2, 0.8) and turned 0.6 about Y.
        const glm::vec3 scaled(0.75f, 0.0f, 0.16f);
        const glm::vec3 turned(scaled.x * std::cos(0.6f) + scaled.z * std::sin(0.6f), 0.0f, -scaled.x * std::sin(0.6f) + scaled.z * std::cos(0.6f));
        CHECK_MSG(near3(b, glm::vec3(1.2f, 0.5f, -0.3f) + turned, 1e-4f),
                  "the connected end is the frame's origin plus its anchor through the frame's whole basis: (" + std::to_string(b.x) + ", " +
                      std::to_string(b.y) + ", " + std::to_string(b.z) + ")");
        // And the door's end: (-0.5, 0, 0) scaled by 2 in x and turned 1.0.
        CHECK_MSG(near3(a, glm::vec3(2.0f, 0.5f, 0.6f) + glm::vec3(-1.0f * std::cos(1.0f), 0.0f, 1.0f * std::sin(1.0f)), 1e-4f),
                  "the door's end is through the door's scaled and turned basis: (" + std::to_string(a.x) + ", " + std::to_string(a.y) + ", " +
                      std::to_string(a.z) + ")");

        for (int i = 0; i < 180; ++i) {
            PhysicsSystem::Update(registry, 1.0f / 60.0f);
            TransformSystem::UpdateWorldTransforms(registry);
        }
        DebugDraw::JointAnchors(registry, door, a, b, hasB);
        CHECK_MSG(glm::length(a - b) < 1e-2f, "after 180 steps the solver has brought the drawn anchors together, within 1e-2: " +
                                                 std::to_string(glm::length(a - b)));
        CHECK_MSG(glm::length(b - (glm::vec3(1.2f, 0.5f, -0.3f) + turned)) < 1e-4f, "the frame is static, so its end is where it was");
    }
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

    // Where the two bounding boxes overlap (the box A is pushed out of B by the step, so read where they are now): the point is the
    // CENTRE of that overlap, on all three axes.
    const glm::vec3 aPosition = registry.get<TransformComponent>(a).position;
    const glm::vec3 overlapLow = glm::max(aPosition - glm::vec3(0.5f), glm::vec3(0.8f - 0.5f, -0.5f, -0.5f));
    const glm::vec3 overlapHigh = glm::min(aPosition + glm::vec3(0.5f), glm::vec3(0.8f + 0.5f, 0.5f, 0.5f));
    CHECK_MSG(overlapLow.x <= overlapHigh.x && overlapLow.y <= overlapHigh.y && overlapLow.z <= overlapHigh.z, "the two boxes' bounds overlap");
    CHECK_MSG(near3(point, (overlapLow + overlapHigh) * 0.5f, 1e-4f),
              "the point is the centre of the overlap of the two boxes' bounds, on every axis: (" + std::to_string(point.x) + ", " +
                  std::to_string(point.y) + ", " + std::to_string(point.z) + ")");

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

// The contact the step reported between two entities.
bool contactBetween(const std::vector<PhysicsSystem::Contact>& contacts, entt::entity a, entt::entity b, PhysicsSystem::Contact& out) {
    for (const PhysicsSystem::Contact& contact : contacts) {
        if ((contact.a == a && contact.b == b) || (contact.a == b && contact.b == a)) {
            out = contact;
            return true;
        }
    }
    return false;
}

void testAContactIsDrawnFromTheCentreOfTheOverlapForEveryKindOfCollider() {
    // ContactPoint is the centre of the intersection of the two colliders' world bounding boxes, and every kind of collider has a
    // bounding box of its own to get wrong: a sphere's, a capsule's (its two ends and a radius), a hull's (the corners of its
    // local box through the world matrix) and a heightfield's (its local box placed by the field's own rule). Each case is a
    // dynamic body sunk 0.05 into a static one, one real step, and the expected point is worked out here from the geometry and
    // the entities' world matrices after the step.
    const glm::vec3 floorLow(-5.0f, -0.5f, -5.0f);
    const glm::vec3 floorHigh(5.0f, 0.5f, 5.0f);   // a box 10 x 1 x 10 at the origin: its top is y = 0.5
    const auto centreOfOverlap = [](const glm::vec3& lowA, const glm::vec3& highA, const glm::vec3& lowB, const glm::vec3& highB) {
        return (glm::max(lowA, lowB) + glm::min(highA, highB)) * 0.5f;
    };
    // One step in free space, the world matrices brought up to date as the app does before it draws, then the point.
    const auto pointOf = [&](entt::registry& registry, entt::entity body, entt::entity other, glm::vec3& point, const std::string& what) {
        std::vector<PhysicsSystem::Contact> contacts;
        PhysicsSystem::Update(registry, 1.0f / 60.0f, &contacts);
        TransformSystem::UpdateWorldTransforms(registry);
        PhysicsSystem::Contact contact;
        CHECK_MSG(contactBetween(contacts, body, other, contact), what + ": the step reports the pair");
        if (!contactBetween(contacts, body, other, contact)) return false;
        CHECK_MSG(DebugDraw::ContactPoint(registry, contact, point), what + ": the contact has a point");
        return true;
    };
    const auto addFloor = [&](entt::registry& registry) {
        const entt::entity floor = addTransformed(registry, glm::vec3(0.0f));
        registry.emplace<BoxColliderComponent>(floor).size = glm::vec3(10.0f, 1.0f, 10.0f);
        return floor;
    };

    {   // a ball on a floor: the touching patch is under the ball, not at the middle of the floor
        entt::registry registry;
        freeSpace(registry);
        const entt::entity floor = addFloor(registry);
        const entt::entity ball = addTransformed(registry, glm::vec3(0.3f, 0.5f + 0.5f - 0.05f, -0.2f));
        registry.emplace<RigidBodyComponent>(ball).mass = 1.0f;
        registry.emplace<SphereColliderComponent>(ball).radius = 0.5f;
        TransformSystem::UpdateWorldTransforms(registry);
        glm::vec3 point(0.0f);
        if (pointOf(registry, ball, floor, point, "a ball on a floor")) {
            const glm::vec3 centre = registry.get<TransformComponent>(ball).position;
            const glm::vec3 expected = centreOfOverlap(centre - glm::vec3(0.5f), centre + glm::vec3(0.5f), floorLow, floorHigh);
            CHECK_MSG(near3(point, expected, 1e-3f), "a ball on a floor: the centre of the overlap, under the ball (" + std::to_string(point.x) +
                                                       ", " + std::to_string(point.y) + ", " + std::to_string(point.z) + ")");
            CHECK_MSG(std::fabs(point.x - centre.x) < 1e-3f && std::fabs(point.z - centre.z) < 1e-3f && point.y > centre.y - 0.5f - 1e-3f &&
                          point.y < 0.5f + 1e-3f,
                      "and that is the touching patch: under the ball's middle, between its bottom and the floor's top");
        }
    }
    {   // a capsule stood on a floor, scaled in y and with an offset centre
        entt::registry registry;
        freeSpace(registry);
        const entt::entity floor = addFloor(registry);
        const entt::entity capsule = addTransformed(registry, glm::vec3(-1.0f, 1.5f, 0.7f), glm::vec3(0.0f), glm::vec3(1.0f, 1.5f, 1.0f));
        registry.emplace<RigidBodyComponent>(capsule).mass = 1.0f;
        CapsuleColliderComponent& collider = registry.emplace<CapsuleColliderComponent>(capsule);
        collider.radius = 0.3f;
        collider.height = 1.6f;                       // 2.4 tall under the y scale: half 1.2, a straight section of 0.9 either side
        collider.center = glm::vec3(0.1f, 0.1f, 0.0f);   // 0.1 across and 0.15 up once scaled
        TransformSystem::UpdateWorldTransforms(registry);
        glm::vec3 point(0.0f);
        if (pointOf(registry, capsule, floor, point, "a capsule on a floor")) {
            const glm::vec3 position = registry.get<TransformComponent>(capsule).position;
            const glm::vec3 centre = position + glm::vec3(0.1f, 0.15f, 0.0f);
            const glm::vec3 half(0.3f, 1.2f, 0.3f);
            CHECK_MSG(near3(point, centreOfOverlap(centre - half, centre + half, floorLow, floorHigh), 1e-3f),
                      "a capsule on a floor: the centre of the overlap of its box and the floor's (" + std::to_string(point.x) + ", " +
                          std::to_string(point.y) + ", " + std::to_string(point.z) + ")");
        }
    }
    {   // a rotated, scaled hull with a corner sunk into the floor
        entt::registry registry;
        freeSpace(registry);
        const entt::entity floor = addFloor(registry);
        const entt::entity hull = addTransformed(registry, glm::vec3(1.0f, 3.0f, -1.0f), glm::vec3(0.3f, 0.4f, 0.2f), glm::vec3(1.2f, 0.8f, 1.5f));
        registry.emplace<RigidBodyComponent>(hull).mass = 1.0f;
        ConvexHullColliderComponent& collider = registry.emplace<ConvexHullColliderComponent>(hull);
        collider.sourcePrimitive = "Cube";
        TransformSystem::UpdateWorldTransforms(registry);
        const ConvexDecomposition* decomposition = ConvexHullCache::For(registry).Get(registry, hull, collider);
        CHECK_MSG(decomposition != nullptr && near3(decomposition->boundsMin(), glm::vec3(-0.5f), 1e-4f) &&
                      near3(decomposition->boundsMax(), glm::vec3(0.5f), 1e-4f),
                  "the Cube hull is the unit cube about the origin (the corners below are worked out from that)");
        // The eight corners through the world matrix, and the entity lowered until the lowest is 0.05 into the floor.
        const auto cornersOf = [&] {
            std::vector<glm::vec3> corners;
            const glm::mat4 world = registry.get<WorldTransformComponent>(hull).matrix;
            for (int corner = 0; corner < 8; ++corner) {
                corners.push_back(glm::vec3(world * glm::vec4((corner & 1) ? 0.5f : -0.5f, (corner & 2) ? 0.5f : -0.5f, (corner & 4) ? 0.5f : -0.5f, 1.0f)));
            }
            return corners;
        };
        float lowest = 1e9f;
        for (const glm::vec3& corner : cornersOf()) lowest = std::min(lowest, corner.y);
        registry.get<TransformComponent>(hull).position.y += (0.5f - 0.05f) - lowest;
        TransformSystem::UpdateWorldTransforms(registry);
        glm::vec3 point(0.0f);
        if (pointOf(registry, hull, floor, point, "a hull on a floor")) {
            glm::vec3 low(1e9f);
            glm::vec3 high(-1e9f);
            for (const glm::vec3& corner : cornersOf()) {
                low = glm::min(low, corner);
                high = glm::max(high, corner);
            }
            CHECK_MSG(near3(point, centreOfOverlap(low, high, floorLow, floorHigh), 1e-3f),
                      "a hull on a floor: the centre of the overlap of its corners' box and the floor's (" + std::to_string(point.x) + ", " +
                          std::to_string(point.y) + ", " + std::to_string(point.z) + ")");
        }
    }
    {   // a ball on a heightfield, scaled and moved: the field's box is its local box placed by the field's own rule
        entt::registry registry;
        freeSpace(registry);
        const entt::entity field = addTransformed(registry, glm::vec3(3.0f, 1.0f, -2.0f), glm::vec3(0.0f), glm::vec3(2.0f));
        HeightfieldColliderComponent& collider = registry.emplace<HeightfieldColliderComponent>(field);
        collider.width = 9;
        collider.depth = 9;
        collider.heightScale = 0.0f;   // flat: the surface is the plane y = 1, from x -6 to 10 and z -11 to 5
        const entt::entity ball = addTransformed(registry, glm::vec3(3.1f, 1.0f + 0.5f - 0.05f, -2.1f));
        registry.emplace<RigidBodyComponent>(ball).mass = 1.0f;
        registry.emplace<SphereColliderComponent>(ball).radius = 0.5f;
        TransformSystem::UpdateWorldTransforms(registry);
        glm::vec3 point(0.0f);
        if (pointOf(registry, ball, field, point, "a ball on a heightfield")) {
            const glm::vec3 centre = registry.get<TransformComponent>(ball).position;
            // Four thick, scaled by the one scale of 2: the field's box reaches 8 below the plane.
            const glm::vec3 expected = centreOfOverlap(centre - glm::vec3(0.5f), centre + glm::vec3(0.5f), glm::vec3(-6.0f, 1.0f - 8.0f, -11.0f),
                                                       glm::vec3(10.0f, 1.0f, 5.0f));
            CHECK_MSG(near3(point, expected, 1e-3f), "a ball on a heightfield: the centre of the overlap, under the ball (" + std::to_string(point.x) +
                                                       ", " + std::to_string(point.y) + ", " + std::to_string(point.z) + ")");
        }
    }
    {   // two colliders whose boxes do not meet (a speculative pair, a hull's loose bounds): the point between them
        entt::registry registry;
        const entt::entity a = addTransformed(registry, glm::vec3(0.0f));
        registry.emplace<BoxColliderComponent>(a);
        const entt::entity b = addTransformed(registry, glm::vec3(3.0f, 1.0f, -2.0f), glm::vec3(0.0f), glm::vec3(2.0f));
        registry.emplace<BoxColliderComponent>(b);
        TransformSystem::UpdateWorldTransforms(registry);
        PhysicsSystem::Contact apart;
        apart.a = a;
        apart.b = b;
        glm::vec3 point(0.0f);
        CHECK_MSG(DebugDraw::ContactPoint(registry, apart, point), "a pair whose boxes do not meet still has a point");
        CHECK_MSG(near3(point, glm::vec3(1.5f, 0.5f, -1.0f), 1e-5f), "halfway between the two centres: (" + std::to_string(point.x) + ", " +
                                                                        std::to_string(point.y) + ", " + std::to_string(point.z) + ")");
    }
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

void testTheAppFeedsTheHeldListOnEveryTickWhateverTheSwitchSays() {
    // The wiring that the tick has and no suite reaches through a window (it needs a window and a device), read as text, as the
    // renderer's pipeline construction is: the held list is replaced at the end of EVERY tick, straight after the tick's contacts are
    // folded into the frame's, and not only while the contacts switch is on. The tick is SimulationDriver::Simulate since HU17's C3
    // (it was inline in SupersonicApp::Run), whose members keep their names so that this expression does not change; the
    // behavioural form of the same claim is test_simdriver's testTheSinksAreFedEveryTick. Gated on the switch, a list fed while it was on went on
    // being drawn, stale, when it was switched off and on again (ghost arrows at positions worked out from the bodies' CURRENT
    // bounds), and a switch turned on while the simulation was paused drew that old list - or nothing - for the whole pause
    // instead of the frozen last tick a paused simulation is meant to show. Off, the cost is one copy of a vector per tick.
    const std::string source = readFile("src/core/SimulationDriver.cpp");
    CHECK_MSG(!source.empty(), "src/core/SimulationDriver.cpp is read (the suite runs from the repository root)");
    const std::regex feeds(R"(m_frameContacts\.insert\([^;]*\);\s*(//[^\n]*\s*)*m_debugContacts\.OnTick\(m_contacts\);)");
    CHECK_MSG(std::regex_search(source, feeds),
              "m_debugContacts.OnTick(m_contacts) follows the fold into m_frameContacts directly, with no condition between: every tick feeds it");
    size_t calls = 0;
    for (size_t at = source.find("m_debugContacts.OnTick("); at != std::string::npos; at = source.find("m_debugContacts.OnTick(", at + 1)) ++calls;
    CHECK_EQ(static_cast<int>(calls), 1);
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

void testAHullAndAHeightfieldAreKeptWholeOrDroppedWholeAtTheCeiling() {
    // A hull and a heightfield are a hundred lines or a few thousand, each one AddLine call, and the buffer only knows about lines:
    // a collider that does not fit used to be cut off part-way (the first lines that did, a wireframe with the rest missing),
    // counted in the dropped total but drawn as if it were the collider. The emitter now asks for the room for ALL of a
    // collider's lines first, and when there is not enough the whole of it is refused and counted.
    entt::registry registry;
    const entt::entity hull = addTransformed(registry, glm::vec3(0.0f));
    registry.emplace<ConvexHullColliderComponent>(hull).sourcePrimitive = "Cube";
    const entt::entity field = addTransformed(registry, glm::vec3(20.0f, 0.0f, 0.0f));
    HeightfieldColliderComponent& terrain = registry.emplace<HeightfieldColliderComponent>(field);
    terrain.width = 33;
    terrain.depth = 33;
    TransformSystem::UpdateWorldTransforms(registry);

    // `room` lines left under the ceiling, in the depth-tested list.
    const auto crowdedTo = [](size_t room) {
        WorldShapes crowded;
        while (crowded.Vertices().size() + 2 * room + 2 <= WorldShapes::kMaxVertices) {
            crowded.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f));
        }
        return crowded;
    };
    for (const entt::entity collider : {hull, field}) {
        const std::string what = collider == hull ? "a hull" : "a heightfield";
        // What it takes: the same scene with only this collider's entity drawn, into an empty buffer.
        entt::registry alone;
        const entt::entity copy = addTransformed(alone, registry.get<TransformComponent>(collider).position);
        if (collider == hull) {
            alone.emplace<ConvexHullColliderComponent>(copy).sourcePrimitive = "Cube";
        } else {
            alone.emplace<HeightfieldColliderComponent>(copy) = registry.get<HeightfieldColliderComponent>(collider);
        }
        TransformSystem::UpdateWorldTransforms(alone);
        WorldShapes empty;
        const size_t lines = DebugDraw::Emit(alone, empty, collidersOnly(), nullptr).colliderLines;
        CHECK_MSG(lines >= 12, what + " is drawn in " + std::to_string(lines) + " lines");

        // Room for all but one of its lines: drawn whole or not at all, and the refusal is counted as its whole vertices.
        WorldShapes tight = crowdedTo(lines - 1);
        const size_t before = tight.Vertices().size();
        const DebugDrawStats refused = DebugDraw::Emit(alone, tight, collidersOnly(), nullptr);
        CHECK_MSG(refused.colliderLines == 0 && tight.OverlayVertices().empty() && tight.Vertices().size() == before,
                  what + " with room for all but one line draws none of itself: " + std::to_string(refused.colliderLines) + " lines, " +
                      std::to_string(tight.OverlayVertices().size()) + " overlay vertices");
        CHECK_MSG(refused.droppedVertices == 2 * lines, what + " is counted as the whole of what was refused: " +
                                                            std::to_string(refused.droppedVertices) + " against " + std::to_string(2 * lines));

        // Room for exactly all of it: drawn, nothing refused.
        WorldShapes exact = crowdedTo(lines);
        const DebugDrawStats fits = DebugDraw::Emit(alone, exact, collidersOnly(), nullptr);
        CHECK_MSG(fits.colliderLines == lines && fits.droppedVertices == 0 && exact.OverlayVertices().size() == 2 * lines,
                  what + " with room for exactly its lines is drawn whole and nothing is counted: " + std::to_string(fits.colliderLines) + " lines, " +
                      std::to_string(fits.droppedVertices) + " dropped");
    }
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

void testTheGroundPlaneHasNoEntityAndIsNotDrawn() {
    // PhysicsSettings::hasGroundPlane is a solver collider with no entity (and no Contact: the plane is resolved against a body's
    // bounds directly), so the view has nothing to draw it from. A KNOWN LIMIT written in DebugDraw.hpp, ARCHITECTURE section 7n
    // and the ledger; this pins that those words are still true, so drawing the plane is a decision that edits them and this.
    entt::registry registry;
    PhysicsSettings settings;
    settings.hasGroundPlane = true;
    settings.groundPlaneY = 0.0f;
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
    const entt::entity ball = addTransformed(registry, glm::vec3(0.0f, 0.5f, 0.0f));
    registry.emplace<RigidBodyComponent>(ball).mass = 1.0f;
    registry.emplace<SphereColliderComponent>(ball).radius = 0.5f;
    TransformSystem::UpdateWorldTransforms(registry);

    std::vector<PhysicsSystem::Contact> contacts;
    PhysicsSystem::Update(registry, 1.0f / 60.0f, &contacts);
    CHECK_MSG(contacts.empty(), "a ball resting on the ground plane reports no contact: the plane is not a body");

    DebugDrawSettings all;
    all.colliders = all.joints = all.contacts = true;
    WorldShapes shapes;
    TransformSystem::UpdateWorldTransforms(registry);
    const DebugDrawStats stats = DebugDraw::Emit(registry, shapes, all, &contacts);
    CHECK_MSG(stats.colliderLines > 0 && stats.contactLines == 0, "the ball is outlined and nothing is drawn for the plane or a contact with it: " +
                                                                         std::to_string(stats.colliderLines) + " collider lines");
    const std::vector<glm::vec3> drawn = pointsOf(shapes);
    CHECK_MSG(std::all_of(drawn.begin(), drawn.end(), [](const glm::vec3& p) { return std::fabs(p.x) <= 0.51f && std::fabs(p.z) <= 0.51f; }),
              "every line is within the ball: nothing is drawn out to the plane's extent");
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

// ---- The tick layer: what a script draws through the ABI's debug block (14.19) ----

int g_debugTick = 0;

// Each script draws a line over the geometry, then asks for the depth test and draws one more: the flag must be the script's own.
void debugLinesScript(SupersonicScriptContext* ctx) {
    const SupersonicScriptDebug* debug = ctx->debug;
    if (debug == nullptr) return;
    const float from[3] = {0.0f, 0.0f, 0.0f};
    const float to[3] = {static_cast<float>(g_debugTick), 1.0f, 0.0f};
    const float red[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    debug->line(debug->opaque, from, to, red);
    debug->setDepthTested(debug->opaque, 1);
    debug->line(debug->opaque, from, to, red);
}

void testTheTickLayerKeepsTheLastTicksShapes() {
    ScriptRegistry::Get().Register("DebugLines", &debugLinesScript, ScriptRegistry::Origin::Plugin);
    const auto build = [](entt::registry& registry) {
        EntityIds::Attach(registry);
        for (int i = 0; i < 2; ++i) {
            const entt::entity entity = registry.create();
            registry.emplace<TransformComponent>(entity);
            registry.emplace<ScriptComponent>(entity).scriptName = "DebugLines";
        }
    };
    entt::registry registry;
    build(registry);
    registry.ctx().insert_or_assign<DebugTickLayer>(DebugTickLayer{});
    DebugTickLayer& layer = registry.ctx().get<DebugTickLayer>();

    // A frame of `ticks` ticks and then what the app does: the layer into an empty frame.
    g_debugTick = 0;
    WorldShapes frame;
    DebugDrawStats stats;
    const auto run = [&](int ticks) {
        for (int i = 0; i < ticks; ++i) {
            ++g_debugTick;
            ScriptEngine::Update(registry, 1.0f / 60.0f);
        }
        frame.Clear();
        stats = DebugDrawStats{};
        ScriptDebugBlock::AppendTo(layer, frame, stats);
    };
    const auto lastX = [&] { return frame.Vertices().empty() ? -1.0f : frame.Vertices().back().position.x; };

    run(1);
    CHECK_EQ(static_cast<int>(frame.OverlayVertices().size()), 4);
    CHECK_MSG(static_cast<int>(frame.Vertices().size()) == 4, "the depth flag of one script does not leak into the next");
    CHECK_EQ(static_cast<int>(stats.scriptLines), 4);
    CHECK_EQ(static_cast<int>(stats.TotalLines()), 4);
    CHECK_EQ(lastX(), 1.0f);
    run(0);
    CHECK_EQ(static_cast<int>(stats.scriptLines), 4);
    CHECK_MSG(lastX() == 1.0f, "a frame with no tick keeps the last tick's lines");
    run(3);
    CHECK_MSG(stats.scriptLines == 4u, "three ticks show the last one's lines, not three ticks' worth");
    CHECK_EQ(lastX(), 4.0f);
    for (const entt::entity entity : registry.view<ScriptComponent>()) registry.get<ScriptComponent>(entity).isEnabled = false;
    run(1);
    CHECK_MSG(stats.scriptLines == 0u && frame.Empty(), "a tick in which no script draws takes the lines away");

    // A world with no layer (headless): the calls are no-ops, and what the tick computes is the same.
    entt::registry shown, headless;
    build(shown);
    build(headless);
    shown.ctx().insert_or_assign<DebugTickLayer>(DebugTickLayer{});
    ScriptEngine::Update(shown, 1.0f / 60.0f);
    ScriptEngine::Update(headless, 1.0f / 60.0f);
    CHECK(headless.ctx().find<DebugTickLayer>() == nullptr);
    CHECK_EQ(StateHash::Compute(shown), StateHash::Compute(headless));

    // A frame whose buffer is full takes none of them, and says how many it refused.
    for (const entt::entity entity : registry.view<ScriptComponent>()) registry.get<ScriptComponent>(entity).isEnabled = true;
    run(1);
    WorldShapes full;
    for (size_t i = 0; i < WorldShapes::kMaxVertices / 2; ++i) full.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f));
    DebugDrawStats refused;
    ScriptDebugBlock::AppendTo(layer, full, refused);
    CHECK_EQ(static_cast<int>(refused.scriptLines), 0);
    CHECK_EQ(static_cast<int>(refused.droppedVertices), 8);
}

void testAScriptDrawsEveryShapeAndNothingForBadInput() {
    entt::registry registry;
    registry.ctx().insert_or_assign<DebugTickLayer>(DebugTickLayer{});
    WorldShapes& shapes = registry.ctx().get<DebugTickLayer>().shapes;
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptDebug& debug = blocks.debug;
    void* const world = debug.opaque;

    const float a[3] = {0.0f, 0.0f, 0.0f};
    const float b[3] = {1.0f, 2.0f, 3.0f};
    const float up[3] = {0.0f, 1.0f, 0.0f};
    const float zero[3] = {0.0f, 0.0f, 0.0f};
    const float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float bad[3] = {0.0f, nan, 0.0f};
    const float badColor[4] = {1.0f, 1.0f, inf, 1.0f};

    // Each shape draws what WorldShapes draws for it, in the overlay list.
    const auto lines = [&] {
        const size_t count = shapes.OverlayVertices().size() / 2;
        shapes.Clear();
        return static_cast<int>(count);
    };
    debug.line(world, a, b, white);
    CHECK_EQ(lines(), 1);
    debug.circle(world, a, 1.0f, up, white);
    CHECK_EQ(lines(), 32);
    debug.box(world, a, b, white);
    CHECK_EQ(lines(), 12);
    debug.sphere(world, a, 1.0f, white);
    CHECK_EQ(lines(), 72);
    WorldShapes capsule;
    capsule.AddCapsule(glm::vec3(0.0f), glm::vec3(1.0f, 2.0f, 3.0f), 0.5f, glm::vec4(1.0f), 24, WorldShapePass::Overlay);
    debug.capsule(world, a, b, 0.5f, white);
    CHECK_EQ(shapes.OverlayVertices().size(), capsule.OverlayVertices().size());
    CHECK(lines() > 20);

    // Nothing for a null pointer, a number that is not finite, a radius not above 0 or a zero normal.
    debug.line(nullptr, a, b, white);
    debug.line(world, nullptr, b, white);
    debug.line(world, a, nullptr, white);
    debug.line(world, a, b, nullptr);
    debug.line(world, bad, b, white);
    debug.line(world, a, b, badColor);
    debug.circle(world, a, 0.0f, up, white);
    debug.circle(world, a, -1.0f, up, white);
    debug.circle(world, a, nan, up, white);
    debug.circle(world, a, 1.0f, zero, white);
    debug.circle(world, a, 1.0f, nullptr, white);
    debug.circle(world, bad, 1.0f, up, white);
    debug.box(world, bad, b, white);
    debug.box(world, a, nullptr, white);
    debug.sphere(world, a, inf, white);
    debug.sphere(world, nullptr, 1.0f, white);
    debug.capsule(world, a, bad, 1.0f, white);
    debug.capsule(world, a, b, 0.0f, white);
    CHECK(shapes.Empty());
    CHECK_EQ(static_cast<int>(shapes.DroppedVertices()), 0);

    debug.setDepthTested(nullptr, 1);
    debug.setDepthTested(world, 1);
    debug.line(world, a, b, white);
    CHECK_EQ(static_cast<int>(shapes.Vertices().size()), 2);
    CHECK(shapes.OverlayVertices().empty());

    // And with no layer at all, every call does nothing.
    entt::registry none;
    const ScriptEngine::Blocks bare = ScriptEngine::MakeBlocks(none);
    bare.debug.line(bare.debug.opaque, a, b, white);
    bare.debug.circle(bare.debug.opaque, a, 1.0f, up, white);
    bare.debug.box(bare.debug.opaque, a, b, white);
    bare.debug.sphere(bare.debug.opaque, a, 1.0f, white);
    bare.debug.capsule(bare.debug.opaque, a, b, 1.0f, white);
    bare.debug.setDepthTested(bare.debug.opaque, 1);
    CHECK(none.ctx().find<DebugTickLayer>() == nullptr);
}

void testTheAppShowsTheTickLayerAndTheDriverEmptiesIt() {
    // The wiring no suite reaches through a window, read as text: the windowed app publishes the layer and appends it to the frame before DrawFrame, and the driver empties it where it empties the held contacts.
    const std::string app = readFile("src/core/SupersonicApp.cpp");
    CHECK_MSG(!app.empty(), "src/core/SupersonicApp.cpp is read (the suite runs from the repository root)");
    CHECK(app.find("insert_or_assign<DebugTickLayer>(") != std::string::npos);
    const size_t appended = app.find("ScriptDebugBlock::AppendTo(*ticked, m_worldShapes, *drawn)");
    const size_t drawn = app.find("m_renderer->DrawFrame(m_registry,");
    CHECK(appended != std::string::npos && drawn != std::string::npos && appended < drawn);
    const std::string driver = readFile("src/core/SimulationDriver.cpp");
    const size_t clear = driver.find("void SimulationDriver::ClearDebugContacts() {");
    CHECK(clear != std::string::npos);
    CHECK(driver.find("find<DebugTickLayer>()) drawn->shapes.Clear();", clear) != std::string::npos);
    CHECK_MSG(driver.find("void SimulationDriver::ClearContactViews() {\n    ClearDebugContacts();") != std::string::npos, "Stop and the edit mode clear through the same function");
}

} // namespace

static void testAnInactiveColliderAndJointAreNotDrawn() {
    // The debug view shows what the solver collides as, and an inactive collider is not in the world (core/Activation.hpp); a joint
    // with an end switched off is ignored by the solver, so it is not drawn either.
    entt::registry registry;
    freeSpace(registry);
    const entt::entity box = addTransformed(registry, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(1.0f));
    registry.emplace<BoxColliderComponent>(box);
    const entt::entity hanging = addTransformed(registry, glm::vec3(4.0f, 0.0f, 0.0f), glm::vec3(0.0f), glm::vec3(1.0f));
    registry.emplace<RigidBodyComponent>(hanging);
    registry.emplace<JointComponent>(hanging);   // to a point in the world
    TransformSystem::UpdateWorldTransforms(registry);

    DebugDrawSettings settings = collidersOnly();
    settings.joints = true;
    WorldShapes shapes;
    const DebugDrawStats on = DebugDraw::Emit(registry, shapes, settings, nullptr);
    CHECK_MSG(on.colliderLines > 0 && on.jointLines > 0, "both are drawn while they are in the world");

    Activation::SetActive(registry, box, false);
    Activation::SetActive(registry, hanging, false);
    WorldShapes again;
    const DebugDrawStats off = DebugDraw::Emit(registry, again, settings, nullptr);
    CHECK_EQ(off.colliderLines, 0u);
    CHECK_EQ(off.jointLines, 0u);
}

// S35: a tile map is drawn as what the solver collides, its EXPOSED edges: the outline of a block, not the grid; a slope as its hypotenuse and its uncovered legs; a one-way
// slab as its four edges; a map that another collider on its entity overrules not at all; and it is drawn where its entity's matrix puts it.
// What the first tile outline test did not hold: a slope's legs when nothing covers them (the covered ones were all it saw), the selected map the collider tool draws (EmitColliderOf), a
// map that is switched off, a map that does not fit the room that is left (whole or not at all, as a hull is) and a map with nothing in it.
static void testATileMapsOutlineIsEachOrientationsLegsAndIsWholeOrNotAtAll() {
    const auto mapWith = [](entt::registry& registry, const std::vector<int32_t>& cells, uint32_t width, uint32_t height) {
        const auto map = registry.create();
        registry.emplace<TransformComponent>(map);
        auto& tiles = registry.emplace<TilemapComponent>(map);
        tiles.atlasColumns = 3;
        tiles.Resize(width, height);
        for (uint32_t i = 0; i < cells.size(); ++i) tiles.Set(i % width, i / width, cells[i]);
        registry.emplace<TilemapColliderComponent>(map).shapes = {static_cast<uint8_t>(TileShape::Solid), static_cast<uint8_t>(TileShape::OneWayTop), static_cast<uint8_t>(TileShape::Slope45)};
        TransformSystem::UpdateWorldTransforms(registry);
        return map;
    };
    const int32_t E = TilemapComponent::kEmpty;
    // Four lone slopes, one of each orientation, with a gap between them: each is its two legs and its hypotenuse, 3 lines, whichever way it faces.
    {
        entt::registry registry;
        const auto map = mapWith(registry, {TilemapComponent::MakeCell(2), E, TilemapComponent::MakeCell(2, true, false), E, TilemapComponent::MakeCell(2, false, true), E, TilemapComponent::MakeCell(2, true, true)}, 7, 1);
        WorldShapes shapes;
        const DebugDrawStats stats = DebugDraw::Emit(registry, shapes, collidersOnly(), nullptr);
        CHECK_MSG(stats.colliderLines == 12u, "four lone slopes of the four orientations are three lines each: " + std::to_string(stats.colliderLines));
        // The selected map, as the collider tool draws it: the same lines, and nothing for an entity that is not a collider.
        WorldShapes selected;
        CHECK_EQ(DebugDraw::EmitColliderOf(registry, selected, map, collidersOnly()), 12u);
        const auto plain = registry.create();
        registry.emplace<TransformComponent>(plain);
        TransformSystem::UpdateWorldTransforms(registry);
        WorldShapes nothing;
        CHECK_MSG(DebugDraw::EmitColliderOf(registry, nothing, plain, collidersOnly()) == 0u && nothing.LineCount() == 0u, "an entity with no collider has no outline");
        // Switched off, it is not in the world and not in the picture.
        Activation::SetActive(registry, map, false);
        WorldShapes off;
        CHECK_MSG(DebugDraw::Emit(registry, off, collidersOnly(), nullptr).colliderLines == 0u, "a switched-off map is not drawn");
        Activation::SetActive(registry, map, true);
    }
    // A map with no solid cell has nothing to draw and is not an error.
    {
        entt::registry registry;
        mapWith(registry, {E, E, E, E}, 2, 2);
        WorldShapes shapes;
        CHECK_EQ(DebugDraw::Emit(registry, shapes, collidersOnly(), nullptr).colliderLines, 0u);
    }
    // Whole or not at all: room for all but one of its lines draws none of it (and counts the refusal), room for exactly its lines draws it.
    {
        entt::registry registry;
        mapWith(registry, {TilemapComponent::MakeCell(0), TilemapComponent::MakeCell(0), TilemapComponent::MakeCell(2)}, 3, 1);
        WorldShapes empty;
        const size_t lines = DebugDraw::Emit(registry, empty, collidersOnly(), nullptr).colliderLines;
        CHECK_MSG(lines == 9u, "two solid cells side by side are six unit edges, the slope beside them three: " + std::to_string(lines));
        const auto crowdedTo = [](size_t room) {
            WorldShapes crowded;
            while (crowded.Vertices().size() + 2 * room + 2 <= WorldShapes::kMaxVertices) crowded.AddLine(glm::vec3(0.0f), glm::vec3(1.0f), glm::vec4(1.0f));
            return crowded;
        };
        WorldShapes tight = crowdedTo(lines - 1);
        const size_t before = tight.Vertices().size();
        const DebugDrawStats refused = DebugDraw::Emit(registry, tight, collidersOnly(), nullptr);
        CHECK_MSG(refused.colliderLines == 0 && tight.OverlayVertices().empty() && tight.Vertices().size() == before && refused.droppedVertices == 2 * lines,
                  "a map with room for all but one of its lines draws none of itself and is counted whole: " + std::to_string(refused.droppedVertices));
        WorldShapes exact = crowdedTo(lines);
        const DebugDrawStats fits = DebugDraw::Emit(registry, exact, collidersOnly(), nullptr);
        CHECK_MSG(fits.colliderLines == lines && fits.droppedVertices == 0, "and with room for exactly its lines it is drawn: " + std::to_string(fits.colliderLines));
    }
    // A contact with a map that cannot collide (no cells) has no arrow: the map has no bounds to take the middle of.
    {
        entt::registry registry;
        const auto map = mapWith(registry, {E}, 1, 1);
        registry.get<TilemapColliderComponent>(map).thickness = 0.0f;
        const auto crate = registry.create();
        registry.emplace<TransformComponent>(crate);
        registry.emplace<BoxColliderComponent>(crate);
        registry.emplace<RigidBodyComponent>(crate);
        TransformSystem::UpdateWorldTransforms(registry);
        PhysicsSystem::Contact contact;
        contact.a = map;
        contact.b = crate;
        glm::vec3 where(0.0f);
        CHECK_MSG(!DebugDraw::ContactPoint(registry, contact, where), "a map of no thickness has no bounds, and a contact with it no arrow");
    }
}

static void testATileMapIsDrawnAsItsExposedEdges() {
    entt::registry registry;
    const auto map = registry.create();
    registry.emplace<TransformComponent>(map).position = glm::vec3(10.0f, 5.0f, 0.0f);
    auto& tiles = registry.emplace<TilemapComponent>(map);
    tiles.atlasColumns = 3;
    tiles.Resize(6, 3);
    // A 2 x 2 block at columns 0 and 1 (rows 0 and 1), a one-way slab at column 3 row 0, a slope (rises to the right) at column 4 row 0 and another on top of nothing at column 5 row 2.
    for (uint32_t row = 0; row < 2; ++row) {
        for (uint32_t column = 0; column < 2; ++column) tiles.Set(column, row, TilemapComponent::MakeCell(0));
    }
    tiles.Set(3, 0, TilemapComponent::MakeCell(1));
    tiles.Set(4, 0, TilemapComponent::MakeCell(2));
    tiles.Set(5, 0, TilemapComponent::MakeCell(0));
    auto& collider = registry.emplace<TilemapColliderComponent>(map);
    collider.shapes = {static_cast<uint8_t>(TileShape::Solid), static_cast<uint8_t>(TileShape::OneWayTop), static_cast<uint8_t>(TileShape::Slope45)};
    TransformSystem::UpdateWorldTransforms(registry);

    WorldShapes shapes;
    const DebugDrawStats stats = DebugDraw::Emit(registry, shapes, collidersOnly(), nullptr);
    // The block: its perimeter, 8 unit edges (not 16: the four it shares are not surfaces). The slab: 4. The slope: the hypotenuse, the bottom leg, and its right leg is covered by
    // the solid cell beside it, so 2. The solid cell at column 5: its left face is covered by the slope's leg, so 3.
    CHECK_MSG(static_cast<int>(stats.colliderLines) == 8 + 4 + 2 + 3, "the exposed edges of the cells: " + std::to_string(stats.colliderLines));
    // Where the entity's matrix puts it: the block's corner at the map's origin is at (10, 5), and its far corner two cells away along +x and down -y.
    bool sawOrigin = false, sawFar = false;
    for (const glm::vec3& p : pointsOf(shapes)) {
        if (glm::length(p - glm::vec3(10.0f, 5.0f, 0.0f)) < 1e-4f) sawOrigin = true;
        if (glm::length(p - glm::vec3(12.0f, 3.0f, 0.0f)) < 1e-4f) sawFar = true;
    }
    CHECK_MSG(sawOrigin && sawFar, "through the entity's matrix");

    // A box on the same entity overrules the map: only the box is drawn.
    registry.emplace<BoxColliderComponent>(map);
    WorldShapes boxOnly;
    const DebugDrawStats withBox = DebugDraw::Emit(registry, boxOnly, collidersOnly(), nullptr);
    CHECK_EQ(static_cast<int>(withBox.colliderLines), 12);
    registry.remove<BoxColliderComponent>(map);

    // And the contact arrow of a body on the map has a place to start: the map's bounds are known.
    const auto crate = registry.create();
    registry.emplace<TransformComponent>(crate).position = glm::vec3(10.5f, 5.5f, 0.0f);
    registry.emplace<BoxColliderComponent>(crate);
    registry.emplace<RigidBodyComponent>(crate);
    TransformSystem::UpdateWorldTransforms(registry);
    PhysicsSystem::Contact contact;
    contact.a = map;
    contact.b = crate;
    glm::vec3 where(0.0f);
    CHECK_MSG(DebugDraw::ContactPoint(registry, contact, where), "a contact with a tile map is drawn from the middle of where the bounds overlap");
    // The map's bounds are x 10 to 16, y 2 to 5 and z -1 to 1 (6 x 3 cells, the collider's thickness of 2 about the plane), the crate's x 10 to 11, y 5 to 6 and z -0.5 to 0.5: they overlap on the
    // edge y = 5, between x 10 and 11, and between z -0.5 and 0.5; the middle of that is (10.5, 5, 0).
    CHECK_MSG(glm::length(where - glm::vec3(10.5f, 5.0f, 0.0f)) < 0.02f, "from the middle of the overlap, which is (10.5, 5, 0): (" + std::to_string(where.x) + ", " + std::to_string(where.y) + ", " + std::to_string(where.z) + ")");
}

// ---- "Selected only" ----

// A scene with something of every class that a selection can pick out: a parent box with a child and a grandchild under it (5 units apart on x), a
// box on its own at y 20, a tile map at y -20, and a jointed pair of its own.
struct SelectionScene {
    entt::registry registry;
    entt::entity parent{entt::null};
    entt::entity child{entt::null};
    entt::entity grandchild{entt::null};
    entt::entity other{entt::null};
    entt::entity map{entt::null};
    entt::entity jointed{entt::null};   // carries the joint
    entt::entity partner{entt::null};   // the joint's connected body

    SelectionScene() {
        parent = box(glm::vec3(0.0f));
        child = box(glm::vec3(5.0f, 0.0f, 0.0f));
        registry.emplace<HierarchyComponent>(child).parent = parent;
        grandchild = box(glm::vec3(5.0f, 0.0f, 0.0f));
        registry.emplace<HierarchyComponent>(grandchild).parent = child;
        other = box(glm::vec3(0.0f, 20.0f, 0.0f));

        map = registry.create();
        registry.emplace<TransformComponent>(map).position = glm::vec3(0.0f, -20.0f, 0.0f);
        auto& tiles = registry.emplace<TilemapComponent>(map);
        tiles.atlasColumns = 1;
        tiles.Resize(1, 1);
        tiles.Set(0, 0, TilemapComponent::MakeCell(0));
        registry.emplace<TilemapColliderComponent>(map).shapes = {static_cast<uint8_t>(TileShape::Solid)};

        jointed = box(glm::vec3(30.0f, 0.0f, 0.0f));
        partner = box(glm::vec3(34.0f, 0.0f, 0.0f));
        JointComponent& joint = registry.emplace<JointComponent>(jointed);
        joint.type = JointComponent::Type::Point;
        joint.connectedBody = partner;
        TransformSystem::UpdateWorldTransforms(registry);
    }

    entt::entity box(const glm::vec3& at) {
        const entt::entity entity = addTransformed(registry, at);
        registry.emplace<BoxColliderComponent>(entity);
        return entity;
    }
};

DebugDrawSettings selectionOf(entt::entity selected) {
    DebugDrawSettings settings = collidersOnly();
    settings.selectedOnly = true;
    settings.selected = selected;
    return settings;
}

void testSelectedOnlyIsOffByDefaultAndTheSelectionIsNotReadWhileItIsOff() {
    const DebugDrawSettings defaults;
    CHECK_MSG(!defaults.selectedOnly && defaults.selected == entt::null, "off by default: nothing a game or a scene did before draws less");

    SelectionScene scene;
    DebugDrawSettings everything = collidersOnly();
    everything.selected = scene.other;
    WorldShapes shapes;
    // Six boxes (parent, child, grandchild, other, jointed, partner) of 12 lines and the tile map's four edges.
    CHECK_EQ(static_cast<int>(DebugDraw::Emit(scene.registry, shapes, everything, nullptr).colliderLines), 6 * 12 + 4);
}

void testSelectedOnlyDrawsTheSelectionAndEverythingUnderIt() {
    SelectionScene scene;
    const auto drawn = [&](entt::entity selected, WorldShapes& shapes) {
        return static_cast<int>(DebugDraw::Emit(scene.registry, shapes, selectionOf(selected), nullptr).colliderLines);
    };
    const auto within = [](const WorldShapes& shapes, float lowX, float highX, float lowY, float highY) {
        for (const glm::vec3& p : pointsOf(shapes)) {
            if (p.x < lowX || p.x > highX || p.y < lowY || p.y > highY) return false;
        }
        return true;
    };
    {
        WorldShapes shapes;
        CHECK_EQ(drawn(scene.parent, shapes), 3 * 12);   // the parent, the child and the grandchild
        CHECK_MSG(within(shapes, -0.6f, 10.6f, -0.6f, 0.6f), "and nothing that is not under it");
    }
    {
        WorldShapes shapes;
        CHECK_EQ(drawn(scene.child, shapes), 2 * 12);
        CHECK_MSG(within(shapes, 4.4f, 10.6f, -0.6f, 0.6f), "not the parent of the selection");
    }
    {
        WorldShapes shapes;
        CHECK_EQ(drawn(scene.grandchild, shapes), 12);
        CHECK_MSG(within(shapes, 9.4f, 10.6f, -0.6f, 0.6f), "a leaf is itself alone");
    }
    {
        WorldShapes shapes;
        CHECK_EQ(drawn(scene.other, shapes), 12);
        CHECK_MSG(within(shapes, -0.6f, 0.6f, 19.4f, 20.6f), "the box that was selected");
    }
    {
        WorldShapes shapes;
        CHECK_EQ(drawn(scene.map, shapes), 4);   // a tile map has no Kind and is filtered as any collider
    }
    {
        WorldShapes shapes;
        CHECK_MSG(drawn(entt::null, shapes) == 0 && shapes.Empty(), "nothing selected: nothing drawn");
    }
    {
        const entt::entity gone = scene.registry.create();
        scene.registry.destroy(gone);
        WorldShapes shapes;
        CHECK_MSG(drawn(gone, shapes) == 0 && shapes.Empty(), "a selection that has been destroyed draws nothing");
    }
}

void testSelectedOnlyFiltersJointsAndContacts() {
    SelectionScene scene;
    DebugDrawSettings settings = selectionOf(scene.jointed);
    settings.colliders = false;
    settings.joints = true;
    const auto joints = [&](entt::entity selected) {
        settings.selected = selected;
        WorldShapes shapes;
        return static_cast<int>(DebugDraw::Emit(scene.registry, shapes, settings, nullptr).jointLines);
    };
    const int whole = joints(scene.jointed);
    CHECK_MSG(whole > 0, "the body that carries the joint");
    CHECK_MSG(joints(scene.partner) == whole, "and the body it is connected to");
    CHECK_EQ(joints(scene.other), 0);
    CHECK_EQ(joints(entt::null), 0);

    PhysicsSystem::Contact contact;
    contact.a = scene.parent;
    contact.b = scene.other;
    contact.normal = glm::vec3(0.0f, 1.0f, 0.0f);
    const std::vector<PhysicsSystem::Contact> held{contact};
    settings.joints = false;
    settings.contacts = true;
    const auto arrows = [&](entt::entity selected) {
        settings.selected = selected;
        WorldShapes shapes;
        return static_cast<int>(DebugDraw::Emit(scene.registry, shapes, settings, &held).contactLines);
    };
    const int one = arrows(scene.parent);
    CHECK_MSG(one > 0, "a contact of the selection");
    CHECK_MSG(arrows(scene.other) == one, "from either side");
    CHECK_EQ(arrows(scene.child), 0);   // the contact is with the parent, which is not under the child
    CHECK_EQ(arrows(scene.jointed), 0);

    // A contact of something under the selection is the selection's.
    contact.a = scene.grandchild;
    const std::vector<PhysicsSystem::Contact> deeper{contact};
    settings.selected = scene.parent;
    WorldShapes shapes;
    CHECK_EQ(static_cast<int>(DebugDraw::Emit(scene.registry, shapes, settings, &deeper).contactLines), one);
}

static void runTests() {
    const ::test::OwnTempFolder ownTemp("debugdraw");
    testTheTwoShapePipelinesDifferInTheDepthTestAlone();
    testEveryOtherPipelineKeepsTheDepthTestItHad();
    testTheRendererBuildsBothShapePipelinesFromThatFunctionAndNothingElse();
    testABoxIsDrawnWhereTheSolverCollidesWithIt();
    testASphereIsDrawnAtTheLargestScaleAndACapsuleAtItsOwnAxis();
    testAHullIsDrawnWhereTheSolverCollidesWithIt();
    testAHeightfieldIsDrawnWithOneUniformScale();
    testAHeightfieldIsHeldToTheSolverInExtentAndInHeight();
    testATileMapIsDrawnAsItsExposedEdges();
    testATileMapsOutlineIsEachOrientationsLegsAndIsWholeOrNotAtAll();
    testOnlyTheColliderThatCollidesIsDrawn();
    testTheClassColoursAndThePass();
    testJointAnchorsAreWhereTheSolverHoldsThem();
    testAHingeIsDrawnWithItsAxisItsLimitsAndWhereItIsNow();
    testABodyToBodyHingeIsDrawnWhereTheSolverHoldsIt();
    testAJointIsColouredByItsStateAndATornJointStillDraws();
    testADistanceJointIsColouredByItsStrain();
    testAContactIsAnArrowFromInsideTheOverlapAlongTheNormal();
    testAContactIsDrawnFromTheCentreOfTheOverlapForEveryKindOfCollider();
    testATriggerContactUsesTheTriggerColour();
    testAContactWhosePartnerIsGoneDrawsNothingAndThrowsNothing();
    testTheHeldListIsTheLastTicksAndIsClearedWhereTheWorldIsGone();
    testTheAppFeedsTheHeldListOnEveryTickWhateverTheSwitchSays();
    testASceneAtThirtyHertzReportsAContactOnEveryTick();
    testOffDrawsNothingAndOnDrawsExactlyWhatItReports();
    testAHeightfieldStaysUnderItsLineBudgetAndTheBufferKeepsWholeShapes();
    testAHullAndAHeightfieldAreKeptWholeOrDroppedWholeAtTheCeiling();
    testDrawingNeverMovesTheSimulation();
    testTheGroundPlaneHasNoEntityAndIsNotDrawn();
    testAnEntityWithoutAWorldMatrixIsSkippedAndNothingIsWritten();
    testTheDebugDrawBlockPrintsMedianWorstAndTheFramesWithContacts();
    testAnInactiveColliderAndJointAreNotDrawn();
    testDrawingDoesNotStepTheHeightfieldCachesRecency();
    testTheDebugViewsAskKeepsNoGridInTheSolversCache();
    testTheDebugViewsOwnGridsAreBoundedAndNotBuiltEveryFrame();
    testTheDebugViewsOwnGridsGiveWayToTheSolversAndToAChangedFile();
    testTheDebugViewsPicturesAreBoundedInEditMode();
    testTheDebugViewKeepsThePicturesSomebodyStillAsksFor();
    testTheDebugViewAndTheCollidersToolTogetherBuildNothingTwice();
    testTheDebugViewsGridsAreBoundedInBytes();
    testSelectedOnlyIsOffByDefaultAndTheSelectionIsNotReadWhileItIsOff();
    testSelectedOnlyDrawsTheSelectionAndEverythingUnderIt();
    testSelectedOnlyFiltersJointsAndContacts();
    testTheTickLayerKeepsTheLastTicksShapes();
    testAScriptDrawsEveryShapeAndNothingForBadInput();
    testTheAppShowsTheTickLayerAndTheDriverEmptiesIt();
}

TEST_MAIN("test_debugdraw", 360)
