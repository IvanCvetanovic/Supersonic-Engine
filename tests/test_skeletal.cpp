// Regression tests for skeletal animation.
//
// Run against assets/models/bender.gltf, a fixture authored to be awkward in the
// three ways this code most easily gets wrong:
//
//   - skin.joints lists the CHILD before its parent, so a loader that evaluates
//     in file order reads an uninitialised parent and poses garbage;
//   - JOINTS_0 is UNSIGNED_BYTE, which is never float - copying the float-only
//     guard the UV path uses leaves every index and weight at zero, and every
//     vertex collapses onto the origin with nothing logged anywhere;
//   - the skinned mesh node carries a non-identity transform, which the glTF
//     spec says must be IGNORED; baking it in double-transforms the mesh.
//
// bender_u16.gltf is the same rig with normalised UNSIGNED_SHORT weights.

#include "TestHarness.hpp"
#include "core/Activation.hpp"
#include "core/AnimationEvents.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/AnimationSystem.hpp"
#include "core/ClipEvents.hpp"
#include "core/Components.hpp"
#include "core/EventQueue.hpp"
#include "core/GltfLoader.hpp"
#include "core/SceneSerializer.hpp"

#include <glm/gtc/epsilon.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

using namespace Supersonic;

static const std::string kFixture = "assets/models/bender.gltf";
static const std::string kFixtureU16 = "assets/models/bender_u16.gltf";

static void testVertexLayoutIsWhatThePipelineDeclares() {
    // The static_asserts in Components.hpp cover the offsets; this covers the
    // attribute descriptions the pipeline is actually built from, which are what
    // a stale shader would silently disagree with.
    const auto attributes = Vertex::getAttributeDescriptions();
    CHECK_EQ(attributes.size(), size_t{7});

    CHECK_EQ(attributes[5].location, 5u);
    CHECK_MSG(attributes[5].format == vk::Format::eR8G8B8A8Uint,
              "joint indices must be an integer format, so the shader declares uvec4");
    CHECK_EQ(attributes[5].offset, static_cast<uint32_t>(offsetof(Vertex, jointIndices)));

    CHECK_EQ(attributes[6].location, 6u);
    CHECK_MSG(attributes[6].format == vk::Format::eR32G32B32A32Sfloat, "weights are float");

    CHECK_EQ(Vertex::getBindingDescription().stride, static_cast<uint32_t>(sizeof(Vertex)));
}

static void testFixtureLoads() {
    const GltfLoader::Scene scene = GltfLoader::Load(kFixture);
    CHECK_MSG(scene.ok, scene.error);
    CHECK_EQ(scene.submeshes.size(), size_t{1});
    CHECK_EQ(scene.skeletons.size(), size_t{1});
    CHECK_MSG(!scene.clips.empty(), "the fixture's animation must be imported");
    CHECK_EQ(scene.submeshes.front().skinIndex, 0);
}

static void testJointsAreReorderedParentBeforeChild() {
    const GltfLoader::Scene scene = GltfLoader::Load(kFixture);
    CHECK(scene.ok);
    if (scene.skeletons.empty()) return;

    const Skeleton& skeleton = scene.skeletons.front();
    CHECK_EQ(skeleton.joints.size(), size_t{2});

    for (size_t i = 0; i < skeleton.joints.size(); ++i) {
        const int32_t parent = skeleton.joints[i].parent;
        CHECK_MSG(parent < static_cast<int32_t>(i),
                  "joint " + std::to_string(i) + " must come after its parent, or a single "
                  "forward pass reads an uninitialised matrix");
    }

    // The fixture lists Upper (the child) first, so a loader that did not
    // reorder would leave "Upper" at index 0.
    CHECK_MSG(skeleton.joints[0].name == "Lower",
              "the root must be first after reordering, got '" + skeleton.joints[0].name + "'");
    CHECK_MSG(skeleton.joints[1].name == "Upper", "and the child second");
    CHECK_EQ(skeleton.joints[0].parent, -1);
    CHECK_EQ(skeleton.joints[1].parent, 0);
}

static void testJointIndicesAndWeightsAreRead() {
    const GltfLoader::Scene scene = GltfLoader::Load(kFixture);
    CHECK(scene.ok);
    if (scene.submeshes.empty()) return;

    const auto& vertices = scene.submeshes.front().mesh.vertices;
    CHECK_EQ(vertices.size(), size_t{12});

    float totalWeight = 0.0f;
    bool sawUpperJoint = false;
    for (const auto& v : vertices) {
        const float sum = v.jointWeights.x + v.jointWeights.y + v.jointWeights.z + v.jointWeights.w;
        totalWeight += sum;
        CHECK_MSG(std::fabs(sum - 1.0f) < 1e-3f, "weights must be renormalised to one");
        if (v.jointIndices.y == 1 && v.jointWeights.y > 0.0f) sawUpperJoint = true;
    }
    CHECK_MSG(totalWeight > 11.0f, "weights must not all be zero - that is the float-only-guard bug");
    CHECK_MSG(sawUpperJoint, "the second joint must actually influence something");

    // The middle ring blends the two joints half and half.
    CHECK_NEAR(vertices[4].jointWeights.x, 0.5f);
    CHECK_NEAR(vertices[4].jointWeights.y, 0.5f);
}

static void testNormalisedShortWeightsMatchFloatOnes() {
    const GltfLoader::Scene asFloat = GltfLoader::Load(kFixture);
    const GltfLoader::Scene asShort = GltfLoader::Load(kFixtureU16);
    CHECK(asFloat.ok);
    CHECK_MSG(asShort.ok, asShort.error);
    if (asFloat.submeshes.empty() || asShort.submeshes.empty()) return;

    const auto& a = asFloat.submeshes.front().mesh.vertices;
    const auto& b = asShort.submeshes.front().mesh.vertices;
    CHECK_EQ(a.size(), b.size());

    for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
        // Reading normalised shorts as raw floats would be off by orders of
        // magnitude, not by a rounding error.
        CHECK_MSG(std::fabs(a[i].jointWeights.x - b[i].jointWeights.x) < 1e-3f,
                  "normalised short weights must decode to the same values as float ones");
        CHECK_MSG(std::fabs(a[i].jointWeights.y - b[i].jointWeights.y) < 1e-3f, "same for the second influence");
    }
}

static void testSkinnedPrimitiveIgnoresItsNodeTransform() {
    // The fixture's mesh node sits at (5, 3, -2). The spec says a skinned mesh
    // node's own transform is ignored, so the vertices must still be around the
    // origin - baking it in would put them 5 units out and pose them relative to
    // a skeleton that is not there.
    const GltfLoader::Scene scene = GltfLoader::Load(kFixture);
    CHECK(scene.ok);
    if (scene.submeshes.empty()) return;

    const MeshData& mesh = scene.submeshes.front().mesh;
    CHECK_MSG(mesh.boundsMin.x > -1.0f && mesh.boundsMax.x < 1.0f,
              "a skinned primitive must not be baked into its node's world space");
    CHECK_MSG(mesh.boundsMax.y > 1.9f && mesh.boundsMax.y < 2.1f, "and must keep its own height");
}

static void testAllThreeInterpolationModesImport() {
    const GltfLoader::Scene scene = GltfLoader::Load(kFixture);
    CHECK(scene.ok);
    if (scene.clips.empty()) return;

    const AnimationClip& clip = scene.clips.front();
    CHECK_MSG(clip.name == "Bend", "clip name must survive import, got '" + clip.name + "'");
    CHECK_NEAR(clip.duration, 2.0f);
    CHECK_EQ(clip.channels.size(), size_t{3});

    bool linear = false, step = false, spline = false;
    for (const auto& channel : clip.channels) {
        if (channel.interpolation == AnimInterpolation::Linear) linear = true;
        if (channel.interpolation == AnimInterpolation::Step) step = true;
        if (channel.interpolation == AnimInterpolation::CubicSpline) spline = true;

        CHECK_MSG(channel.joint >= 0 && channel.joint < 2,
                  "every channel must be remapped onto a joint of this skin");
    }
    CHECK_MSG(linear, "LINEAR channel missing");
    CHECK_MSG(step, "STEP channel missing");
    CHECK_MSG(spline, "CUBICSPLINE channel missing");
}

static void testStepInterpolationHolds() {
    const GltfLoader::Scene scene = GltfLoader::Load(kFixture);
    CHECK(scene.ok);
    if (scene.clips.empty() || scene.skeletons.empty()) return;

    const Skeleton& skeleton = scene.skeletons.front();
    std::vector<glm::mat4> locals;

    // The STEP channel translates the root to y = 0.25 at t = 1 and back at
    // t = 2. Halfway between the keys it must still read the EARLIER value, not
    // an interpolated one.
    AnimationSystem::SampleClip(skeleton, scene.clips.front(), 1.5f, locals);
    CHECK_EQ(locals.size(), size_t{2});
    CHECK_NEAR(locals[0][3][1], 0.25f);

    AnimationSystem::SampleClip(skeleton, scene.clips.front(), 0.5f, locals);
    CHECK_MSG(std::fabs(locals[0][3][1]) < 1e-4f, "before the first key a STEP channel holds the first value");
}

static void testRotationInterpolatesSmoothly() {
    const GltfLoader::Scene scene = GltfLoader::Load(kFixture);
    CHECK(scene.ok);
    if (scene.clips.empty() || scene.skeletons.empty()) return;

    const Skeleton& skeleton = scene.skeletons.front();
    std::vector<glm::mat4> atZero, atHalf, atOne;

    AnimationSystem::SampleClip(skeleton, scene.clips.front(), 0.0f, atZero);
    AnimationSystem::SampleClip(skeleton, scene.clips.front(), 0.5f, atHalf);
    AnimationSystem::SampleClip(skeleton, scene.clips.front(), 1.0f, atOne);

    // The child joint rotates 0 -> 50 -> 0 degrees about Z. For a Z rotation the
    // first basis column is (cos, sin, 0), so its y component is sin of the
    // angle - once the column is normalised. Normalising is not optional here:
    // the CUBICSPLINE channel scales this same joint, and comparing the raw
    // element would be testing rotation and scale multiplied together.
    const auto rotationSine = [](const glm::mat4& m) {
        const glm::vec3 column(m[0]);
        const float length = glm::length(column);
        return length > 1e-6f ? column.y / length : 0.0f;
    };

    const float zero = rotationSine(atZero[1]);
    const float half = rotationSine(atHalf[1]);
    const float one = rotationSine(atOne[1]);

    CHECK_MSG(std::fabs(zero) < 1e-3f, "the first key is an identity rotation");
    CHECK_MSG(half > zero + 0.05f, "the pose must actually move between keys");
    CHECK_MSG(one > half, "and keep moving to the second key");
    CHECK_NEAR(one, std::sin(glm::radians(50.0f)));

    // And the spline channel really is driving the scale at that key: 1.3 on X
    // and Z, 1.0 on Y.
    CHECK_NEAR(glm::length(glm::vec3(atOne[1][0])), 1.3f);
    CHECK_NEAR(glm::length(glm::vec3(atOne[1][1])), 1.0f);
}

static void testPoseCompositionInheritsFromTheParent() {
    const GltfLoader::Scene scene = GltfLoader::Load(kFixture);
    CHECK(scene.ok);
    if (scene.clips.empty() || scene.skeletons.empty()) return;

    const Skeleton& skeleton = scene.skeletons.front();
    std::vector<glm::mat4> locals, matrices;

    // At t = 1 the root is translated 0.25 up by the STEP channel. The child sits
    // a unit above it, so with the inverse bind applied its matrix must carry the
    // parent's translation - that is the whole point of composing parent-first.
    AnimationSystem::SampleClip(skeleton, scene.clips.front(), 1.0f, locals);
    AnimationSystem::ComposePose(skeleton, locals, matrices);

    CHECK_EQ(matrices.size(), size_t{2});
    CHECK_NEAR(matrices[0][3][1], 0.25f);

    const glm::vec4 posed = matrices[1] * glm::vec4(0.0f, 1.0f, 0.0f, 1.0f);
    CHECK_MSG(posed.y > 1.0f, "the child joint must inherit the parent's rise");
}

static void testBindPoseIsTheIdentityAtRest() {
    // A rig with no animation applied must reproduce its bind pose exactly, or
    // every mesh is subtly deformed before anything has moved.
    const GltfLoader::Scene scene = GltfLoader::Load(kFixture);
    CHECK(scene.ok);
    if (scene.skeletons.empty()) return;

    const Skeleton& skeleton = scene.skeletons.front();
    std::vector<glm::mat4> locals(skeleton.joints.size());
    for (size_t i = 0; i < skeleton.joints.size(); ++i) {
        locals[i] = glm::translate(glm::mat4(1.0f), skeleton.joints[i].restTranslation)
                  * glm::mat4_cast(skeleton.joints[i].restRotation)
                  * glm::scale(glm::mat4(1.0f), skeleton.joints[i].restScale);
    }

    std::vector<glm::mat4> matrices;
    AnimationSystem::ComposePose(skeleton, locals, matrices);

    for (size_t j = 0; j < matrices.size(); ++j) {
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) {
                const float expected = (column == row) ? 1.0f : 0.0f;
                if (std::fabs(matrices[j][column][row] - expected) > 1e-4f) {
                    CHECK_MSG(false, "joint " + std::to_string(j) + " is not identity at bind pose");
                    return;
                }
            }
        }
    }
    CHECK(true);
}

static void testLibraryCachesHitsAndMisses() {
    AnimationLibrary library;

    const uint32_t first = library.Acquire(kFixture);
    CHECK_MSG(first != AnimationLibrary::kInvalidSkeleton, "the fixture has a rig");
    CHECK_EQ(library.Acquire(kFixture), first);
    CHECK_EQ(library.Size(), size_t{1});

    // A rigless file must be remembered as a miss, or it is re-parsed from disk
    // every frame for as long as it is in the scene.
    const uint32_t missing = library.Acquire("assets/models/monument.gltf");
    CHECK_EQ(missing, AnimationLibrary::kInvalidSkeleton);
    CHECK_EQ(library.Acquire("assets/models/monument.gltf"), AnimationLibrary::kInvalidSkeleton);
    CHECK_EQ(library.Size(), size_t{1});

    CHECK_MSG(library.FindClip(first, "Bend") != nullptr, "named lookup must find the clip");
    CHECK_MSG(library.FindClip(first, "") != nullptr, "an empty name falls back to the first clip");
    CHECK_MSG(library.FindClip(first, "NoSuchClip") == nullptr,
              "a mistyped name must leave the mesh in bind pose, not play something else");
}

static entt::entity makeAnimated(entt::registry& registry, AnimationLibrary& library) {
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Bender");
    registry.emplace<TransformComponent>(entity);
    auto& mesh = registry.emplace<MeshComponent>(entity);
    mesh.filePath = kFixture;
    registry.emplace<AnimatorComponent>(entity);
    registry.emplace<RenderableComponent>(entity);

    AnimationSystem::SyncSkeletons(registry, library);
    return entity;
}

static void testSyncSkeletonsResolvesTheRig() {
    entt::registry registry;
    AnimationLibrary library;
    const auto entity = makeAnimated(registry, library);

    CHECK_MSG(registry.all_of<SkinnedMeshComponent>(entity), "an animated mesh must gain a rig");
    const auto& skin = registry.get<SkinnedMeshComponent>(entity);
    CHECK_EQ(skin.jointMatrices.size(), size_t{2});

    // A mesh with no rig must lose the derived component rather than keep a
    // stale one.
    registry.get<MeshComponent>(entity).filePath = "assets/models/monument.gltf";
    AnimationSystem::SyncSkeletons(registry, library);
    CHECK_MSG(!registry.all_of<SkinnedMeshComponent>(entity),
              "switching to a rigless mesh must drop the skin");
}

static void testClockLoopsAndRunsBackwards() {
    entt::registry registry;
    AnimationLibrary library;
    const auto entity = makeAnimated(registry, library);

    auto& animator = registry.get<AnimatorComponent>(entity);
    animator.clipName = "Bend";
    animator.time = 1.9f;

    AnimationSystem::Advance(registry, library, 0.5f);
    CHECK_MSG(animator.time < 1.0f, "the clock must wrap at the end of the clip");
    CHECK_MSG(animator.time >= 0.0f, "and stay positive");

    // fmod keeps the sign of the dividend, so a negative speed walks off into
    // negative time unless the wrap adds the duration back.
    animator.time = 0.1f;
    animator.speed = -1.0f;
    AnimationSystem::Advance(registry, library, 0.5f);
    CHECK_MSG(animator.time > 1.0f, "playing backwards must wrap to the end, not clamp to zero");

    animator.loop = false;
    animator.speed = 1.0f;
    animator.time = 1.9f;
    AnimationSystem::Advance(registry, library, 5.0f);
    CHECK_NEAR(animator.time, 2.0f);
}

static void testPoseBoundsCoverTheAnimation() {
    entt::registry registry;
    AnimationLibrary library;
    const auto entity = makeAnimated(registry, library);

    auto& renderable = registry.get<RenderableComponent>(entity);
    renderable.localBoundsMin = glm::vec3(-0.35f, 0.0f, -0.35f);
    renderable.localBoundsMax = glm::vec3(0.35f, 2.0f, 0.35f);
    const glm::vec3 bindMax = renderable.localBoundsMax;

    auto& animator = registry.get<AnimatorComponent>(entity);
    animator.clipName = "Bend";
    animator.time = 1.0f;   // fully bent and raised
    AnimationSystem::EvaluatePoses(registry, library);

    CHECK_MSG(renderable.localBoundsMax.x > bindMax.x || renderable.localBoundsMin.x < -0.35f,
              "a bent pose reaches outside the bind-pose box, and the bounds must follow - "
              "otherwise the character vanishes mid-animation");
    CHECK_MSG(renderable.localBoundsMax.y >= bindMax.y, "the bounds must never shrink below bind pose");
}

static void testPoseBoundsNeverShrinkBelowTheBindBox() {
    // The claim the line above tries to make, moved somewhere it can fail.
    //
    // `localBoundsMax = glm::max(bindMax, posedMax)` is the implementation, so
    // asserting `localBoundsMax.y >= bindMax.y` against the box the same call
    // just read is true whatever the pose did - it cannot fail, and a check that
    // cannot fail is a check that is not being made. That one is left where it
    // is because it reads as an intention; this is the version with a way to go
    // wrong in it.
    //
    // A bind box far LARGER than anything the pose reaches. The union has to
    // keep it. An implementation that assigned the posed extent instead of
    // taking the maximum would shrink it to roughly the rig's own size, and
    // every character in the project would start being culled the moment its
    // authored bounds mattered - which is the failure the union exists for.
    entt::registry registry;
    AnimationLibrary library;
    const auto entity = makeAnimated(registry, library);

    auto& renderable = registry.get<RenderableComponent>(entity);
    renderable.localBoundsMin = glm::vec3(-50.0f);
    renderable.localBoundsMax = glm::vec3(50.0f);

    auto& animator = registry.get<AnimatorComponent>(entity);
    animator.clipName = "Bend";
    animator.time = 1.0f;
    AnimationSystem::EvaluatePoses(registry, library);

    CHECK_MSG(renderable.localBoundsMax.x >= 50.0f && renderable.localBoundsMax.y >= 50.0f &&
                  renderable.localBoundsMax.z >= 50.0f,
              "a pose smaller than the authored box must not shrink it");
    CHECK_MSG(renderable.localBoundsMin.x <= -50.0f && renderable.localBoundsMin.y <= -50.0f &&
                  renderable.localBoundsMin.z <= -50.0f,
              "at either end");
}

static void testPoseBoundsDoNotAccumulate() {
    // The pose bounds are the union of the bind box carried by each joint. Union
    // that into the CURRENT bounds and the result feeds back into itself, growing
    // a little every frame until the pick box swallows the space around the
    // character. Safe today only because SyncResources happens to reset the
    // bounds each frame - so the invariant is pinned here rather than left to
    // that ordering.
    entt::registry registry;
    AnimationLibrary library;
    const auto entity = makeAnimated(registry, library);

    auto& renderable = registry.get<RenderableComponent>(entity);
    renderable.localBoundsMin = glm::vec3(-0.35f, 0.0f, -0.35f);
    renderable.localBoundsMax = glm::vec3(0.35f, 2.0f, 0.35f);

    auto& animator = registry.get<AnimatorComponent>(entity);
    animator.clipName = "Bend";
    animator.time = 1.0f;

    AnimationSystem::EvaluatePoses(registry, library);
    const glm::vec3 firstMin = renderable.localBoundsMin;
    const glm::vec3 firstMax = renderable.localBoundsMax;

    for (int i = 0; i < 100; ++i) {
        AnimationSystem::EvaluatePoses(registry, library);
    }

    CHECK_MSG(glm::all(glm::epsilonEqual(renderable.localBoundsMin, firstMin, 1e-5f)),
              "evaluating the same pose again must not widen the bounds");
    CHECK_MSG(glm::all(glm::epsilonEqual(renderable.localBoundsMax, firstMax, 1e-5f)),
              "and the maximum must be just as stable");
}

static void testPaletteGatherPacksAndBoundsCheck() {
    entt::registry registry;
    AnimationLibrary library;
    makeAnimated(registry, library);
    makeAnimated(registry, library);

    std::vector<glm::mat4> palette;
    const uint32_t written = AnimationSystem::GatherPalettes(registry, palette, 1024);

    CHECK_EQ(written, 4u);   // two entities, two joints each
    CHECK_EQ(palette.size(), size_t{4});

    std::vector<int32_t> bases;
    for (auto entity : registry.view<SkinnedMeshComponent>()) {
        bases.push_back(registry.get<SkinnedMeshComponent>(entity).paletteBase);
    }
    CHECK_EQ(bases.size(), size_t{2});
    CHECK_MSG(bases[0] != bases[1], "each entity must get its own slice");

    // Too small to hold either entity: both must opt out rather than write past
    // the end of the buffer, which on a device without robustBufferAccess is a
    // device loss rather than a zeroed read.
    const uint32_t tiny = AnimationSystem::GatherPalettes(registry, palette, 1);
    CHECK_EQ(tiny, 0u);
    for (auto entity : registry.view<SkinnedMeshComponent>()) {
        CHECK_EQ(registry.get<SkinnedMeshComponent>(entity).paletteBase, -1);
    }
}

static void testMissingFileIsHandled() {
    AnimationLibrary library;
    CHECK_EQ(library.Acquire("assets/models/does_not_exist.gltf"), AnimationLibrary::kInvalidSkeleton);
    CHECK_EQ(library.Acquire(""), AnimationLibrary::kInvalidSkeleton);
    CHECK_MSG(library.GetSkeleton(AnimationLibrary::kInvalidSkeleton) == nullptr,
              "an invalid id must not index the entry list");
}

// --- Hot reloading a rig ----------------------------------------------------
//
// A rig is re-exported constantly while a character is being made, and the
// library cached the first parse for the life of the session - so the animator
// saved, alt-tabbed, and saw the skeleton from ten minutes ago.
//
// The fixtures name their buffer by a RELATIVE uri, so a copy has to bring the
// .bin along or the loader reads a rig with no data and every case below turns
// into "the file did not load", which passes for the wrong reason.

static const std::string kReloadDir = "test_animreload_tmp";
static const std::string kReloadRig = kReloadDir + "/rig.gltf";

static void installRig(const std::string& gltf, const std::string& bin) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(kReloadDir, ec);
    fs::copy_file(gltf, kReloadRig, fs::copy_options::overwrite_existing, ec);
    fs::copy_file(bin, kReloadDir + "/" + fs::path(bin).filename().string(),
                  fs::copy_options::overwrite_existing, ec);
}

static void clearReloadDir() {
    std::error_code ec;
    std::filesystem::remove_all(kReloadDir, ec);
}

static void testReloadKeepsTheIdAndBumpsTheGeneration() {
    clearReloadDir();
    installRig(kFixture, "assets/models/bender.bin");

    AnimationLibrary library;
    const uint32_t id = library.Acquire(kReloadRig);
    CHECK_MSG(id != AnimationLibrary::kInvalidSkeleton, "the copied rig must load");
    const uint32_t before = library.GenerationOf(id);

    // Re-exported. Same rig, same file name - which is the whole point: an id
    // cannot tell this apart from nothing having happened.
    installRig(kFixture, "assets/models/bender.bin");
    CHECK_MSG(library.Reload(kReloadRig), "a valid rig must reload");

    // Every SkinnedMeshComponent in the scene is holding this number.
    CHECK_EQ(library.Acquire(kReloadRig), id);
    CHECK_MSG(library.GenerationOf(id) > before,
              "the generation must move, or nothing derived from the rig rebuilds");

    clearReloadDir();
}

static void testReloadingARiglessFileClearsTheCachedMiss() {
    // The headline case. A mesh exported without its skin is cached as a miss
    // so it is not re-parsed every frame; adding the skin and exporting again
    // then does nothing at all until the editor restarts.
    clearReloadDir();
    installRig("assets/models/monument.gltf", "assets/models/monument.bin");

    AnimationLibrary library;
    CHECK_EQ(library.Acquire(kReloadRig), AnimationLibrary::kInvalidSkeleton);

    installRig(kFixture, "assets/models/bender.bin");
    CHECK_MSG(library.Reload(kReloadRig), "a file that has gained a rig must reload");

    const uint32_t id = library.Acquire(kReloadRig);
    CHECK_MSG(id != AnimationLibrary::kInvalidSkeleton, "the rig must now resolve");
    CHECK_MSG(library.FindClip(id, "Bend") != nullptr, "and its clips must be there");

    clearReloadDir();
}

static void testAReloadThatLosesTheRigKeepsTheOldOne() {
    // A .glb caught half-written parses as a file with no skin. Dropping the
    // rig there would put the character into bind pose and leave it there,
    // because the next poll sees a file that has stopped changing.
    clearReloadDir();
    installRig(kFixture, "assets/models/bender.bin");

    AnimationLibrary library;
    const uint32_t id = library.Acquire(kReloadRig);
    const size_t joints = library.GetSkeleton(id) ? library.GetSkeleton(id)->joints.size() : 0;
    CHECK_MSG(joints > 0, "the rig must have joints to begin with");

    installRig("assets/models/monument.gltf", "assets/models/monument.bin");
    CHECK_MSG(!library.Reload(kReloadRig), "losing the skin must report failure");
    CHECK_EQ(library.GetSkeleton(id) ? library.GetSkeleton(id)->joints.size() : 0, joints);
    CHECK_MSG(library.FindClip(id, "Bend") != nullptr, "and the clips must survive too");

    clearReloadDir();
}

static void testReloadingARigNobodyAcquiredDoesNothing() {
    // Reload is driven by a watcher that also reports textures, meshes and
    // materials, so it is handed paths of every kind.
    AnimationLibrary library;
    CHECK_MSG(!library.Reload(kFixture), "reloading an unknown path must be a no-op");
    CHECK_EQ(library.Size(), size_t{0});
}

static void testAReloadedRigRebuildsWhatWasDerivedFromIt() {
    clearReloadDir();
    installRig(kFixture, "assets/models/bender.bin");

    AnimationLibrary library;
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Bender");
    registry.emplace<TransformComponent>(entity);
    registry.emplace<MeshComponent>(entity).filePath = kReloadRig;
    registry.emplace<AnimatorComponent>(entity);

    AnimationSystem::SyncSkeletons(registry, library);
    auto& skin = registry.get<SkinnedMeshComponent>(entity);
    const uint32_t idBefore = skin.skeletonID;

    // Captured once and then trusted, which is what makes it dangerous: the
    // bind box belongs to the rig that was loaded when it was captured.
    skin.bindBoundsCaptured = true;

    installRig(kFixture, "assets/models/bender.bin");
    CHECK_MSG(library.Reload(kReloadRig), "the rig must reload");

    AnimationSystem::SyncSkeletons(registry, library);
    auto& after = registry.get<SkinnedMeshComponent>(entity);

    CHECK_EQ(after.skeletonID, idBefore);
    CHECK_MSG(!after.bindBoundsCaptured,
              "a re-exported rig must invalidate the bind bounds, which the id alone cannot say");
    CHECK_MSG(after.skeletonGeneration == library.GenerationOf(after.skeletonID),
              "the resolved rig must record the generation it was built from");

    clearReloadDir();
}

// --- a model that can animate should arrive animating ---------------------
//
// Nothing added an AnimatorComponent, so importing a rig produced an entity
// that COULD animate and did not - and the two look identical: the model is
// there, it is correct, it stands still. SyncSkeletons only ever looked at
// entities that already had an animator, so an imported character never
// reached it.

static void testAModelWithClipsIsGivenSomethingToPlayThemWith() {
    entt::registry registry;
    AnimationLibrary library;

    const entt::entity entity = registry.create();
    registry.emplace<MeshComponent>(entity).filePath = kFixture;

    CHECK_MSG(!registry.all_of<AnimatorComponent>(entity), "it starts with no animator");

    AnimationSystem::SyncSkeletons(registry, library);

    CHECK_MSG(registry.all_of<AnimatorComponent>(entity), "and is given one");
    if (!registry.all_of<AnimatorComponent>(entity)) return;

    // Attached AND aimed at something. An animator with no clip name is a
    // component that changes nothing, which is the same standing still it was
    // supposed to fix.
    const auto& animator = registry.get<AnimatorComponent>(entity);
    CHECK_MSG(!animator.clipName.empty(), "and it names a clip rather than sitting idle");

    const uint32_t id = library.Acquire(kFixture);
    const std::vector<AnimationClip>* clips = library.GetClips(id);
    CHECK_MSG(clips != nullptr && !clips->empty(), "the fixture really does have clips");
    if (clips && !clips->empty()) {
        CHECK_MSG(animator.clipName == clips->front().name, animator.clipName);
    }
}

static void testAMeshWithNoRigIsLeftAlone() {
    // The regression this could most easily cause: every static prop in the
    // project acquiring an animator, a clip it cannot play, and a per-frame
    // warning about it.
    entt::registry registry;
    AnimationLibrary library;

    const entt::entity crate = registry.create();
    registry.emplace<MeshComponent>(crate).primitiveType = "Cube";   // no file at all

    const entt::entity missing = registry.create();
    registry.emplace<MeshComponent>(missing).filePath = "assets/models/definitely_missing_71.gltf";

    AnimationSystem::SyncSkeletons(registry, library);

    CHECK_MSG(!registry.all_of<AnimatorComponent>(crate), "a primitive gets no animator");
    CHECK_MSG(!registry.all_of<AnimatorComponent>(missing), "and neither does a broken path");
}

static void testTheClipNameIsAStartingPointAndNotAnAuthority() {
    // The difference between a working feature and an annoying one. Attaching
    // is a standing rule, so it runs every frame - but the NAME is set only at
    // the moment of attachment, or a user clearing it in the inspector would
    // watch it come straight back.
    entt::registry registry;
    AnimationLibrary library;

    const entt::entity entity = registry.create();
    registry.emplace<MeshComponent>(entity).filePath = kFixture;

    AnimationSystem::SyncSkeletons(registry, library);
    CHECK_MSG(registry.all_of<AnimatorComponent>(entity), "attached on the first pass");
    if (!registry.all_of<AnimatorComponent>(entity)) return;

    registry.get<AnimatorComponent>(entity).clipName.clear();
    AnimationSystem::SyncSkeletons(registry, library);

    CHECK_MSG(registry.get<AnimatorComponent>(entity).clipName.empty(),
              "a cleared clip name stays cleared");

    // And a name the user chose is not overwritten either.
    registry.get<AnimatorComponent>(entity).clipName = "SomethingTheUserPicked";
    AnimationSystem::SyncSkeletons(registry, library);
    CHECK_MSG(registry.get<AnimatorComponent>(entity).clipName == "SomethingTheUserPicked",
              "and a chosen one is left alone");
}

// A clock that is not a number must sample somewhere that exists.
//
// findKey's two range checks (`time <= first`, `time >= last`) are both false for
// NaN, so a NaN time fell through to a binary search whose comparison is false for
// every key - and upper_bound answered "past the end", which the next line then
// read as a key. One float past the vector. A time gets to NaN honestly: a looping
// clip's fmod(infinity, duration) is NaN, and Speed or Time can be 1e999 in a scene.
static void testANonNumberTimeSamplesTheFirstKeyAndReadsNothingElse() {
    Skeleton skeleton;
    skeleton.joints.resize(1);

    AnimChannel channel;
    channel.joint = 0;
    channel.path = AnimPath::Translation;
    channel.interpolation = AnimInterpolation::Linear;
    channel.times = {0.0f, 1.0f, 2.0f};
    channel.values = {glm::vec4(0, 0, 0, 0), glm::vec4(10, 0, 0, 0), glm::vec4(20, 0, 0, 0)};

    AnimationClip clip;
    clip.name = "walk";
    clip.duration = 2.0f;
    clip.channels.push_back(channel);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    std::vector<JointPose> pose;
    AnimationSystem::SamplePose(skeleton, clip, nan, pose);
    CHECK_EQ(static_cast<int>(pose.size()), 1);
    if (pose.size() == 1) {
        CHECK_MSG(std::isfinite(pose[0].translation.x), "a NaN time does not produce a NaN pose");
        CHECK_NEAR(pose[0].translation.x, 0.0f);
    }

    // The two infinities already clamp to the ends, and must keep doing so.
    AnimationSystem::SamplePose(skeleton, clip, -inf, pose);
    if (pose.size() == 1) CHECK_NEAR(pose[0].translation.x, 0.0f);
    AnimationSystem::SamplePose(skeleton, clip, inf, pose);
    if (pose.size() == 1) CHECK_NEAR(pose[0].translation.x, 20.0f);

    // And the middle of a clip is what it was: this is a guard on the edge, not a
    // change to the interpolation.
    AnimationSystem::SamplePose(skeleton, clip, 0.5f, pose);
    if (pose.size() == 1) CHECK_NEAR(pose[0].translation.x, 5.0f);
    AnimationSystem::SamplePose(skeleton, clip, 1.5f, pose);
    if (pose.size() == 1) CHECK_NEAR(pose[0].translation.x, 15.0f);
}


// --- Clip events and finished (S18) ------------------------------------------------------------------------------------------------
//
// Skeletal events are the clock of a clip crossing an authored key, reported once a frame on the FRAME clock, and `finished` is a
// non-looping clip parked at its end. Two kinds of claim are held here. The arithmetic (`ClipEvents::Crossed`) is held against an
// oracle that does not share it: a clock stepped 1/256 of a second at a time, where a key is crossed when a step lands on it and
// there is no lap arithmetic to get wrong, and against the property that makes "once per pass" true however the frames fall (one
// advance and the same advance cut in two list the same keys). The system (`AnimationSystem::Advance`) is held on the fixture's
// own rig with a sidecar written beside a copy of it.

static float moveClock(float time, float delta, float duration, bool loop) {
    // AnimationSystem's advanceClock, transcribed (it is in an anonymous namespace there): the clock a test moves must be the
    // clock the system moves.
    float advanced = time + delta;
    if (loop) {
        advanced = std::fmod(advanced, duration);
        if (advanced < 0.0f) advanced += duration;
        return advanced;
    }
    return std::clamp(advanced, 0.0f, duration);
}

static std::vector<AnimationEventKey> keysAt(std::initializer_list<float> times) {
    std::vector<AnimationEventKey> keys;
    int n = 0;
    for (const float t : times) keys.push_back({t, "k" + std::to_string(n++)});
    return keys;
}

static std::vector<uint32_t> crossed(const std::vector<AnimationEventKey>& keys, float duration, bool loop, float from,
                                     float delta, ClipEvents::CrossResult* result = nullptr) {
    std::vector<uint32_t> out;
    const ClipEvents::CrossResult r = ClipEvents::Crossed(keys, duration, loop, from, delta, out);
    if (result) *result = r;
    return out;
}

static std::string listText(const std::vector<uint32_t>& v) {
    std::string text = "[";
    for (size_t i = 0; i < v.size(); ++i) text += (i ? "," : "") + std::to_string(v[i]);
    return text + "]";
}

static void testTheSidecarIsNamedAfterTheFullModelPath() {
    CHECK_MSG(ClipEvents::SidecarPath("assets/models/hero.glb") == "assets/models/hero.glb.events.json",
              "the sidecar is the model's whole path with .events.json appended");
    CHECK_MSG(ClipEvents::SidecarPath("a.gltf") != ClipEvents::SidecarPath("a.glb"),
              "two models that differ only in their extension do not share a sidecar");
}

static void testApplyAttachesSortsAndDrops() {
    std::vector<AnimationClip> clips(2);
    clips[0].name = "Bend";
    clips[0].duration = 2.0f;
    clips[1].name = "Twist";
    clips[1].duration = 1.2f;
    // A clip that had keys from an earlier sidecar and is not named by this one is emptied (a reload that lost its entries).
    clips[1].events.push_back({0.1f, "old"});

    const std::string text = R"({"events": [
        {"clip": "Bend", "time": 1.5, "name": "late"},
        {"clip": "Bend", "time": 0.5, "name": "early"},
        {"clip": "Bend", "time": 0.5, "name": "early2"},
        {"clip": "Nope", "time": 0.1, "name": "unknown clip"},
        {"clip": "Bend", "time": -0.1, "name": "negative"},
        {"clip": "Bend", "time": 2.5, "name": "past the end"},
        {"clip": "Bend", "time": 0.2},
        {"clip": "Bend", "time": 0.2, "name": ""},
        {"clip": "Bend", "time": "soon", "name": "string time"},
        {"clip": "Bend", "time": 1e999, "name": "infinite"},
        {"time": 0.3, "name": "no clip"},
        7,
        {"clip": "Bend", "time": 2.0, "name": "end"}
    ]})";
    const ClipEvents::ApplyResult result = ClipEvents::Apply(text, clips);

    CHECK_MSG(result.parsed, "the text is a sidecar");
    CHECK_EQ(result.attached, size_t{4});
    CHECK_EQ(result.dropped, size_t{9});
    CHECK_EQ(result.warnings.size(), size_t{9});
    CHECK_EQ(clips[0].events.size(), size_t{4});
    if (clips[0].events.size() == 4) {
        CHECK_MSG(clips[0].events[0].name == "early" && clips[0].events[0].time == 0.5f, "sorted by time");
        CHECK_MSG(clips[0].events[1].name == "early2", "equal times keep the file's order");
        CHECK_MSG(clips[0].events[2].name == "late" && clips[0].events[2].time == 1.5f, "the later key after");
        CHECK_MSG(clips[0].events[3].name == "end" && clips[0].events[3].time == 2.0f, "a key AT the duration is kept");
    }
    CHECK_MSG(clips[1].events.empty(), "a clip the text does not mention is emptied");

    // Not a sidecar: nothing attaches, the clips are emptied, and the result says it did not parse.
    for (const char* bad : {"", "not json", "[1,2]", "{}", R"({"events": 5})", R"({"events": {"a": 1}})"}) {
        clips[0].events.push_back({0.1f, "x"});
        const ClipEvents::ApplyResult none = ClipEvents::Apply(bad, clips);
        CHECK_MSG(!none.parsed && none.attached == 0, std::string("not a sidecar: ") + bad);
        CHECK_MSG(clips[0].events.empty(), std::string("and the old keys are gone: ") + bad);
    }
    // An empty list IS a sidecar, and an empty one.
    const ClipEvents::ApplyResult empty = ClipEvents::Apply(R"({"events": []})", clips);
    CHECK_MSG(empty.parsed && empty.attached == 0 && empty.dropped == 0, "an empty list parses and attaches nothing");
}

static void testApplyCapsAClipAtTwoHundredAndFiftySixKeys() {
    std::vector<AnimationClip> clips(1);
    clips[0].name = "Walk";
    clips[0].duration = 10.0f;
    std::string text = R"({"events": [)";
    for (int i = 0; i < 300; ++i) {
        if (i) text += ",";
        text += R"({"clip": "Walk", "time": )" + std::to_string(static_cast<float>(i) / 40.0f) + R"(, "name": "k)" + std::to_string(i) + R"("})";
    }
    text += "]}";
    const ClipEvents::ApplyResult result = ClipEvents::Apply(text, clips);
    CHECK_EQ(result.attached, ClipEvents::kMaxEventsPerClip);
    CHECK_EQ(result.dropped, size_t{300} - ClipEvents::kMaxEventsPerClip);
    CHECK_EQ(clips[0].events.size(), ClipEvents::kMaxEventsPerClip);
}

static void testCrossedByHand() {
    // d = 2, keys (index: time) 0:0.0  1:0.5  2:1.0  3:1.0  4:2.0
    const auto keys = keysAt({0.0f, 0.5f, 1.0f, 1.0f, 2.0f});
    ClipEvents::CrossResult r;
    const auto is = [&](const std::vector<uint32_t>& got, std::vector<uint32_t> want, const char* what) {
        CHECK_MSG(got == want, std::string(what) + ": got " + listText(got) + ", wanted " + listText(want));
    };

    // Plays once, forward. The start is excluded and the end is included.
    is(crossed(keys, 2.0f, false, 0.0f, 0.5f), {1}, "0 to 0.5 reaches the key at 0.5, not the one at 0");
    is(crossed(keys, 2.0f, false, 0.5f, 0.5f), {2, 3}, "0.5 to 1.0 does not repeat 0.5 and reaches both keys at 1.0, in file order");
    is(crossed(keys, 2.0f, false, 0.0f, 0.0f), {}, "no time, no keys");
    is(crossed(keys, 2.0f, false, 1.5f, 1.0f, &r), {4}, "to the end reports the key at the duration");
    CHECK_MSG(r.reachedEnd, "and that the clip reached its end");
    is(crossed(keys, 2.0f, false, 2.0f, 1.0f, &r), {}, "a clock already at the end reports nothing");
    CHECK_MSG(!r.reachedEnd, "and does not reach it again");
    is(crossed(keys, 2.0f, false, 0.0f, 0.4f, &r), {}, "short of the first key");
    CHECK_MSG(!r.reachedEnd, "and not at the end");

    // Plays once, backward: the mirror image. The start is excluded, the end of the move included.
    is(crossed(keys, 2.0f, false, 1.0f, -0.5f), {1}, "1.0 back to 0.5 reaches 0.5 and not the keys it leaves at 1.0");
    is(crossed(keys, 2.0f, false, 1.0f, -0.25f), {}, "1.0 back to 0.75 reaches nothing");
    is(crossed(keys, 2.0f, false, 0.5f, -1.0f, &r), {0}, "back to the start reports the key at 0");
    CHECK_MSG(r.reachedEnd, "and that the clip reached the end it plays toward");
    is(crossed(keys, 2.0f, false, 1.5f, -0.75f), {3, 2}, "backward, keys at one time come in reverse file order");

    // A clock set outside the clip is clamped before it moves.
    is(crossed(keys, 2.0f, false, 5.0f, -1.0f), {}, "from 5 back 1 is 4: clamped to the end, no key crossed");
    is(crossed(keys, 2.0f, false, 5.0f, -4.0f), {3, 2}, "from 5 back 4 is 1: the clamped end, down to the keys at 1.0 (and not the one AT the end it left)");

    // Loops.
    is(crossed(keys, 2.0f, true, 1.75f, 0.5f), {4, 0}, "a wrap reports the key at the duration and then the one at 0, which are the same instant");
    is(crossed(keys, 2.0f, true, 0.0f, 0.0f), {}, "no time, no keys");
    is(crossed(keys, 2.0f, true, 0.25f, -0.5f), {0, 4}, "backward over the wrap: lap 0's key at 0 first, then lap -1's key at the duration");
    is(crossed(keys, 2.0f, true, 0.0f, 0.25f), {}, "a loop that merely starts at 0 does not report the key at 0");
    is(crossed(keys, 2.0f, true, 0.0f, 2.0f, &r), {1, 2, 3, 4, 0}, "one whole lap from 0 reports every key, ending on the wrap");
    CHECK_MSG(!r.reachedEnd, "a loop never reaches an end");

    // A frame that went round more than four times lists the last four laps and says so.
    const auto one = keysAt({0.5f});
    is(crossed(one, 2.0f, true, 0.0f, 8.0f, &r), {0, 0, 0, 0}, "round four times: the key of each pass");
    CHECK_MSG(!r.truncated, "four times round is not too many");
    is(crossed(one, 2.0f, true, 0.0f, 10.0f, &r), {0, 0, 0, 0}, "round five times: the last four passes are listed");
    CHECK_MSG(r.truncated, "and the result says more were gone round");
    is(crossed(one, 2.0f, true, 1.0f, -8.0f, &r), {0, 0, 0, 0}, "backward, round four times");
    CHECK_MSG(!r.truncated, "four times round backward is not too many");
    is(crossed(one, 2.0f, true, 1.0f, -10.0f, &r), {0, 0, 0, 0}, "backward, round five times: the last four");
    CHECK_MSG(r.truncated, "and it says so");

    // Things that report nothing and break nothing.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    is(crossed(keys, 2.0f, true, nan, 1.0f), {}, "a NaN clock");
    is(crossed(keys, 2.0f, true, 0.5f, nan), {}, "a NaN delta");
    is(crossed(keys, 2.0f, true, 0.5f, inf), {}, "an infinite delta");
    is(crossed(keys, 2.0f, false, 0.5f, -inf), {}, "a negative infinite delta");
    is(crossed(keys, 0.0f, true, 0.0f, 1.0f), {}, "a clip of no length");
    is(crossed(keys, -1.0f, false, 0.0f, 1.0f), {}, "a negative duration");
    is(crossed(keys, nan, false, 0.0f, 1.0f), {}, "a NaN duration");
    is(crossed({}, 2.0f, true, 0.0f, 3.0f, &r), {}, "no keys, no crossings");
    is(crossed({}, 2.0f, false, 1.0f, 3.0f, &r), {}, "no keys, no crossings (once)");
    CHECK_MSG(r.reachedEnd, "but a clip with no keys still reaches its end");
}

// A tiny deterministic generator for the property cases; nothing about the engine's own random service is wanted here.
struct Lcg {
    uint64_t s;
    uint32_t next() {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<uint32_t>(s >> 33);
    }
    int range(int lo, int hi) { return lo + static_cast<int>(next() % static_cast<uint32_t>(hi - lo + 1)); }
};

// The oracle: the clock is moved 1/256 of a second at a time (every number in these cases is a multiple of it, so every sum is
// exact) and a key is crossed in a step when the step lands on it. A looping clip lands on 0 when it reaches the duration, and
// the keys at the duration and at 0 are both crossed there (lap order); there is no lap arithmetic here.
struct Oracle {
    std::vector<uint32_t> keys;
    bool reachedEnd{false};
};

static Oracle steppedOracle(const std::vector<AnimationEventKey>& events, float d, bool loop, float from, float delta) {
    Oracle out;
    const float step = 1.0f / 256.0f;
    const auto firing = [&](float at, bool ascending) {
        if (ascending) {
            for (uint32_t i = 0; i < events.size(); ++i) if (events[i].time == at) out.keys.push_back(i);
        } else {
            for (uint32_t i = static_cast<uint32_t>(events.size()); i-- > 0;) if (events[i].time == at) out.keys.push_back(i);
        }
    };
    const int steps = static_cast<int>(std::fabs(delta) * 256.0f + 0.5f);
    const bool forward = delta > 0.0f;
    float pos = loop ? from : std::clamp(from, 0.0f, d);
    const float start = pos;
    for (int i = 0; i < steps; ++i) {
        if (forward) {
            float next = pos + step;
            if (!loop) {
                next = std::min(next, d);
                if (next > pos) firing(next, true);
            } else if (next < d) {
                firing(next, true);
            } else {
                firing(d, true);   // lap n's key at the duration ...
                firing(0.0f, true); // ... and lap n+1's key at 0, the same instant
                next = 0.0f;
            }
            pos = next;
        } else {
            float next = pos - step;
            if (!loop) {
                next = std::max(next, 0.0f);
                if (next < pos) firing(next, false);
            } else if (next > 0.0f) {
                firing(next, false);
            } else if (next == 0.0f) {
                firing(0.0f, false); // lap n's key at 0 ...
                firing(d, false);    // ... and lap n-1's key at the duration
            } else {
                next += d;           // from exactly 0: the clock goes to the end of the lap before
                firing(next, false);
            }
            pos = next;
        }
    }
    if (!loop && forward) out.reachedEnd = pos == d && start < d;
    if (!loop && !forward && steps > 0) out.reachedEnd = pos == 0.0f && start > 0.0f;
    return out;
}

static std::vector<AnimationEventKey> randomKeys(Lcg& rng, float d) {
    std::vector<AnimationEventKey> keys;
    const int count = rng.range(0, 8);
    const int top = static_cast<int>(d * 256.0f);
    for (int i = 0; i < count; ++i) {
        int slot = rng.range(0, top);
        // Make the two ends and the middle of the clip common: they are where the arithmetic is wrong.
        const int pick = rng.range(0, 9);
        if (pick == 0) slot = 0;
        if (pick == 1) slot = top;
        keys.push_back({static_cast<float>(slot) / 256.0f, "k" + std::to_string(i)});
    }
    std::stable_sort(keys.begin(), keys.end(), [](const AnimationEventKey& a, const AnimationEventKey& b) { return a.time < b.time; });
    return keys;
}

static void testCrossedAgreesWithASteppedClock() {
    Lcg rng{0x5eed18};
    size_t compared = 0;
    size_t nonEmpty = 0;
    size_t ends = 0;
    for (int n = 0; n < 4000; ++n) {
        const bool loop = (n & 1) != 0;
        const float d = static_cast<float>(rng.range(16, 640)) / 256.0f;
        const auto keys = randomKeys(rng, d);
        const int top = static_cast<int>(d * 256.0f);
        const float from = static_cast<float>(loop ? rng.range(0, top - 1) : rng.range(0, top)) / 256.0f;
        const int reach = static_cast<int>(2.5f * d * 256.0f);
        float delta = static_cast<float>(rng.range(-reach, reach)) / 256.0f;
        if (rng.range(0, 7) == 0) delta = 0.0f;

        ClipEvents::CrossResult r;
        const std::vector<uint32_t> got = crossed(keys, d, loop, from, delta, &r);
        const Oracle want = steppedOracle(keys, d, loop, from, delta);
        ++compared;
        if (!want.keys.empty()) ++nonEmpty;
        if (want.reachedEnd) ++ends;
        if (got != want.keys || r.reachedEnd != want.reachedEnd || r.truncated) {
            CHECK_MSG(false, std::string("case ") + std::to_string(n) + (loop ? " loop" : " once") + ": d=" + std::to_string(d) + " from=" + std::to_string(from) +
                                 " delta=" + std::to_string(delta) + ": got " + listText(got) + (r.reachedEnd ? " end" : "") + (r.truncated ? " truncated" : "") +
                                 ", the stepped clock says " + listText(want.keys) + (want.reachedEnd ? " end" : ""));
            return;
        }
    }
    CHECK_MSG(compared == 4000 && nonEmpty > 1500 && ends > 100, "the cases are not empty ones (non-empty " + std::to_string(nonEmpty) + ", ends " + std::to_string(ends) + ")");
}

static void testCuttingAnAdvanceInTwoListsTheSameKeys() {
    // However the frames fall, a key is reported once per pass over it: one advance and the same time cut in two give the same list.
    Lcg rng{0xc07};
    size_t nonEmpty = 0;
    for (int n = 0; n < 4000; ++n) {
        const bool loop = (n & 1) != 0;
        const float d = static_cast<float>(rng.range(16, 640)) / 256.0f;
        const auto keys = randomKeys(rng, d);
        const int top = static_cast<int>(d * 256.0f);
        const float from = static_cast<float>(loop ? rng.range(0, top - 1) : rng.range(0, top)) / 256.0f;
        const int reach = static_cast<int>(1.2f * d * 256.0f);
        const int sign = rng.range(0, 1) ? 1 : -1;
        const float a = static_cast<float>(sign * rng.range(0, reach)) / 256.0f;
        const float b = static_cast<float>(sign * rng.range(0, reach)) / 256.0f;

        ClipEvents::CrossResult whole, first, second;
        const auto together = crossed(keys, d, loop, from, a + b, &whole);
        auto split = crossed(keys, d, loop, from, a, &first);
        const float middle = moveClock(from, a, d, loop);
        const auto rest = crossed(keys, d, loop, middle, b, &second);
        split.insert(split.end(), rest.begin(), rest.end());
        if (!together.empty()) ++nonEmpty;
        if (together != split || whole.reachedEnd != (first.reachedEnd || second.reachedEnd) || whole.truncated || first.truncated || second.truncated) {
            CHECK_MSG(false, std::string("case ") + std::to_string(n) + (loop ? " loop" : " once") + ": d=" + std::to_string(d) + " from=" + std::to_string(from) +
                                 " a=" + std::to_string(a) + " b=" + std::to_string(b) + ": together " + listText(together) + ", in two " + listText(split));
            return;
        }
    }
    CHECK_MSG(nonEmpty > 1500, "the cases are not empty ones (" + std::to_string(nonEmpty) + ")");
}

// --- The system, on the fixture's own rig -----------------------------------------------------------------------------------------

static void writeText(const std::string& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

static const char* const kBenderSidecar = R"({"events": [
    {"clip": "Bend",  "time": 0.5, "name": "step"},
    {"clip": "Bend",  "time": 1.5, "name": "step"},
    {"clip": "Bend",  "time": 2.0, "name": "landed"},
    {"clip": "Twist", "time": 0.5, "name": "twist"},
    {"clip": "Ghost", "time": 0.1, "name": "dropped"}
]})";

// A copy of the fixture's rig in the scratch folder, with a sidecar beside it (or none).
static entt::entity makeAnimatedAt(entt::registry& registry, AnimationLibrary& library, const std::string& path) {
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Bender");
    registry.emplace<TransformComponent>(entity);
    registry.emplace<MeshComponent>(entity).filePath = path;
    registry.emplace<AnimatorComponent>(entity);
    registry.emplace<RenderableComponent>(entity);
    AnimationSystem::SyncSkeletons(registry, library);
    return entity;
}

static const std::vector<AnimationEvent>& skeletalList(const entt::registry& registry) {
    static const std::vector<AnimationEvent> kNone;
    const AnimationEvents* events = FindAnimationEvents(registry);
    return events ? events->skeletal : kNone;
}

static void testTheLibraryLoadsTheSidecarWithTheRigAndAReloadReadsItAgain() {
    clearReloadDir();
    installRig(kFixture, "assets/models/bender.bin");
    writeText(ClipEvents::SidecarPath(kReloadRig), kBenderSidecar);

    AnimationLibrary library;
    const uint32_t id = library.Acquire(kReloadRig);
    CHECK_MSG(id != AnimationLibrary::kInvalidSkeleton, "the copied rig loads");
    const AnimationClip* bend = library.FindClip(id, "Bend");
    const AnimationClip* twist = library.FindClip(id, "Twist");
    CHECK_MSG(bend && twist, "both clips are there");
    if (bend && twist) {
        CHECK_EQ(bend->events.size(), size_t{3});
        CHECK_EQ(twist->events.size(), size_t{1});
        if (bend->events.size() == 3) CHECK_MSG(bend->events[2].name == "landed" && bend->events[2].time == 2.0f, "the keys are on their clip, sorted");
    }

    // The sidecar is edited and the rig is reloaded: the keys follow, and the id stays.
    writeText(ClipEvents::SidecarPath(kReloadRig), R"({"events": [{"clip": "Twist", "time": 1.0, "name": "late twist"}]})");
    CHECK_MSG(library.Reload(kReloadRig), "the rig reloads");
    CHECK_EQ(library.Acquire(kReloadRig), id);
    bend = library.FindClip(id, "Bend");
    twist = library.FindClip(id, "Twist");
    CHECK_MSG(bend && bend->events.empty(), "Bend lost its keys with the edit");
    CHECK_MSG(twist && twist->events.size() == 1 && twist->events[0].name == "late twist", "Twist has the new one");

    // The sidecar is deleted: a reload leaves the clips with no keys.
    std::error_code ec;
    std::filesystem::remove(ClipEvents::SidecarPath(kReloadRig), ec);
    CHECK_MSG(library.Reload(kReloadRig), "the rig reloads without a sidecar");
    twist = library.FindClip(id, "Twist");
    CHECK_MSG(twist && twist->events.empty(), "and the keys are gone");

    // A model that never had one has clips with no keys.
    AnimationLibrary plain;
    const uint32_t plainId = plain.Acquire(kFixture);
    const AnimationClip* plainBend = plain.FindClip(plainId, "Bend");
    CHECK_MSG(plainBend && plainBend->events.empty(), "no sidecar, no keys");
    clearReloadDir();
}

static void testAdvanceListsTheKeysThisFramesClockCrossed() {
    clearReloadDir();
    installRig(kFixture, "assets/models/bender.bin");
    writeText(ClipEvents::SidecarPath(kReloadRig), kBenderSidecar);

    entt::registry registry;
    AnimationLibrary library;
    const auto entity = makeAnimatedAt(registry, library, kReloadRig);
    auto& animator = registry.get<AnimatorComponent>(entity);
    animator.clipName = "Bend";
    animator.blendDuration = 0.0f;

    AnimationSystem::Advance(registry, library, 0.25f);
    CHECK_MSG(skeletalList(registry).empty(), "0 to 0.25: short of the key at 0.5");
    AnimationSystem::Advance(registry, library, 0.25f);
    const auto& list = skeletalList(registry);
    CHECK_EQ(list.size(), size_t{1});
    if (list.size() == 1) {
        CHECK_MSG(list[0].kind == AnimationEvent::SkeletalKey && list[0].entity == entity, "a key of the entity");
        CHECK_MSG(list[0].name == "step" && list[0].clip == "Bend", "named, with its clip");
        CHECK_MSG(list[0].time == 0.5f, "and the key's own time");
        CHECK_MSG(list[0].nameId == EventQueue::NameId("step") && list[0].nameId != 0, "with the id the event queue knows the name by");
    }
    AnimationSystem::Advance(registry, library, 0.25f);
    CHECK_MSG(skeletalList(registry).empty(), "the list is of THIS frame: the next one, with no key, is empty");

    // A frame that moves no time clears the list and reports nothing (the early return must not leave last frame's keys behind).
    animator.time = 0.4f;
    AnimationSystem::Advance(registry, library, 0.25f);
    CHECK_MSG(skeletalList(registry).size() == 1, "0.4 to 0.65 crosses the key at 0.5");
    AnimationSystem::Advance(registry, library, 0.0f);
    CHECK_MSG(skeletalList(registry).empty(), "a frame that advances nothing has no events, and does not keep the last frame's");

    // The clip loops: the key at 2.0 is crossed on the wrap, and the wrap is not reported twice.
    animator.time = 1.75f;
    AnimationSystem::Advance(registry, library, 0.5f);
    CHECK_MSG(skeletalList(registry).size() == 1 && skeletalList(registry)[0].name == "landed", "1.75 to 2.25 (wrapping to 0.25) crosses 2.0");
    CHECK_NEAR(animator.time, 0.25f);
    AnimationSystem::Advance(registry, library, 0.25f);
    CHECK_MSG(skeletalList(registry).size() == 1 && skeletalList(registry)[0].name == "step", "and the next frame reaches the key at 0.5 as a new pass");

    // Backward: the mirror image, and a key is crossed on the way back.
    animator.time = 1.0f;
    animator.speed = -1.0f;
    AnimationSystem::Advance(registry, library, 0.6f);
    CHECK_MSG(skeletalList(registry).size() == 1 && skeletalList(registry)[0].time == 0.5f, "1.0 back to 0.4 crosses the key at 0.5");

    // Speed scales what the clock crosses: twice the speed covers twice the clip in a frame.
    animator.speed = 2.0f;
    animator.time = 0.0f;
    AnimationSystem::Advance(registry, library, 0.5f);
    CHECK_MSG(skeletalList(registry).size() == 1 && skeletalList(registry)[0].time == 0.5f, "speed 2 for half a second is a whole second of clip");

    // A paused animator crosses nothing.
    animator.playing = false;
    animator.time = 0.4f;
    AnimationSystem::Advance(registry, library, 0.5f);
    CHECK_MSG(skeletalList(registry).empty() && animator.time == 0.4f, "a paused animator reports nothing and does not move");
    animator.playing = true;

    // A switched-off model's clock does not run, and so reports nothing.
    animator.speed = 1.0f;
    animator.time = 0.4f;
    CHECK(Activation::SetActive(registry, entity, false));
    AnimationSystem::Advance(registry, library, 0.25f);
    CHECK_MSG(skeletalList(registry).empty() && animator.time == 0.4f, "a switched-off entity reports nothing");
    CHECK(Activation::SetActive(registry, entity, true));
    clearReloadDir();
}

static void testAModelWithNoEventsMakesNoList() {
    // The context is made by the first entry and not before: a game that never authors an event has no list and no cost.
    entt::registry registry;
    AnimationLibrary library;
    const auto entity = makeAnimated(registry, library);
    registry.get<AnimatorComponent>(entity).clipName = "Bend";
    for (int i = 0; i < 40; ++i) AnimationSystem::Advance(registry, library, 0.25f);
    CHECK_MSG(FindAnimationEvents(registry) == nullptr, "no sidecar, no context");
}

static void testTheOutgoingClipOfACrossFadeFiresNothing() {
    clearReloadDir();
    installRig(kFixture, "assets/models/bender.bin");
    writeText(ClipEvents::SidecarPath(kReloadRig), kBenderSidecar);

    entt::registry registry;
    AnimationLibrary library;
    const auto entity = makeAnimatedAt(registry, library, kReloadRig);
    auto& animator = registry.get<AnimatorComponent>(entity);
    animator.clipName = "Bend";
    animator.blendDuration = 0.25f;
    AnimationSystem::Advance(registry, library, 0.1f); // adopts Bend
    animator.time = 0.45f;

    // Twist's key is at 0.5 and its clock starts at 0, so nothing of Twist crosses in 0.1 s; Bend, the outgoing clip, runs
    // from 0.45 to 0.55 under the fade and crosses ITS key at 0.5, which must not be reported: its pose is a fading remnant.
    animator.clipName = "Twist";
    AnimationSystem::Advance(registry, library, 0.1f);
    CHECK_MSG(animator.blendRemaining > 0.0f && animator.blendFromClip == "Bend", "the fade is on, from Bend");
    CHECK_MSG(skeletalList(registry).empty(), "and the clip fading out reports nothing");

    // The incoming one reports its own.
    AnimationSystem::Advance(registry, library, 0.45f); // Twist 0.1 -> 0.55
    CHECK_MSG(skeletalList(registry).size() == 1 && skeletalList(registry)[0].clip == "Twist", "the incoming clip's key is reported");
    clearReloadDir();
}

static void testAClipThatPlaysOnceFinishes() {
    clearReloadDir();
    installRig(kFixture, "assets/models/bender.bin");
    writeText(ClipEvents::SidecarPath(kReloadRig), kBenderSidecar);

    entt::registry registry;
    AnimationLibrary library;
    const auto entity = makeAnimatedAt(registry, library, kReloadRig);
    auto& animator = registry.get<AnimatorComponent>(entity);
    animator.clipName = "Bend";
    animator.blendDuration = 0.0f;
    animator.loop = false;

    CHECK_MSG(!animator.finished, "a fresh animator is not finished");
    animator.time = 1.5f;
    AnimationSystem::Advance(registry, library, 0.25f);
    CHECK_MSG(!animator.finished && skeletalList(registry).empty(), "at 1.75, with the key at 1.5 behind it, not yet");

    AnimationSystem::Advance(registry, library, 0.5f);
    const auto& list = skeletalList(registry);
    CHECK_MSG(animator.finished, "the clock reached the end");
    CHECK_MSG(animator.playing, "and `playing` is left alone: a finished clip holds its last pose");
    CHECK_EQ(list.size(), size_t{2});
    if (list.size() == 2) {
        CHECK_MSG(list[0].kind == AnimationEvent::SkeletalKey && list[0].name == "landed", "the key at the duration first");
        CHECK_MSG(list[1].kind == AnimationEvent::SkeletalFinished && list[1].entity == entity, "then the finish");
        CHECK_MSG(list[1].clip == "Bend" && list[1].name.empty() && list[1].nameId == 0, "named by its clip only");
    }

    AnimationSystem::Advance(registry, library, 0.25f);
    CHECK_MSG(animator.finished && skeletalList(registry).empty(), "parked at the end it stays finished and reports nothing again");

    // Rewound by hand: finished clears at the next advance, and the finish is reported again when it gets there.
    animator.time = 0.5f;
    AnimationSystem::Advance(registry, library, 0.25f);
    CHECK_MSG(!animator.finished, "rewound, it is no longer finished");
    AnimationSystem::Advance(registry, library, 5.0f);
    CHECK_MSG(animator.finished && skeletalList(registry).size() >= 1 && skeletalList(registry).back().kind == AnimationEvent::SkeletalFinished, "and it finishes again");

    // A new clip, restarted at 0, is not finished.
    animator.clipName = "Twist";
    AnimationSystem::Advance(registry, library, 0.1f);
    CHECK_MSG(!animator.finished, "a change of clip starts it again");

    // Backward, the end it plays toward is 0.
    animator.speed = -1.0f;
    animator.time = 0.3f;
    AnimationSystem::Advance(registry, library, 0.5f);
    CHECK_MSG(animator.finished && animator.time == 0.0f, "playing backward it finishes at 0");
    CHECK_MSG(!skeletalList(registry).empty() && skeletalList(registry).back().kind == AnimationEvent::SkeletalFinished, "and says so");

    // A looping clip is never finished, however long it runs.
    animator.loop = true;
    animator.speed = 1.0f;
    for (int i = 0; i < 30; ++i) AnimationSystem::Advance(registry, library, 0.3f);
    CHECK_MSG(!animator.finished, "a loop never finishes");

    // A clock set at the end by hand is finished at the next advance, and no finish is reported (it did not move there).
    animator.loop = false;
    animator.clipName = "Bend";
    AnimationSystem::Advance(registry, library, 0.01f); // the change of clip
    animator.time = 2.0f;
    AnimationSystem::Advance(registry, library, 0.25f);
    CHECK_MSG(animator.finished, "a clock set at the end is finished");
    CHECK_MSG(skeletalList(registry).empty(), "and no finish is reported for a move it did not make");
    clearReloadDir();
}


static void testTheTwoListsAreIndependentAndALoadEmptiesBoth() {
    entt::registry registry;
    AnimationLibrary library;
    auto& lists = registry.ctx().emplace<AnimationEvents>();
    AnimationEvent sprite;
    sprite.kind = AnimationEvent::SpriteFrame;
    sprite.name = "from a tick";
    lists.sprite.push_back(sprite);
    AnimationEvent skeletal;
    skeletal.kind = AnimationEvent::SkeletalKey;
    skeletal.name = "from a frame";
    lists.skeletal.push_back(skeletal);
    lists.dropped = 7;

    // The frame's advance owns the skeletal list and leaves the tick's alone (they are on two clocks).
    AnimationSystem::Advance(registry, library, 0.25f);
    CHECK_MSG(lists.skeletal.empty(), "an advance replaces the skeletal list");
    CHECK_MSG(lists.sprite.size() == 1 && lists.sprite[0].name == "from a tick", "and does not touch the sprite list");

    // A scene load names a world that is not the one the entries were made in: both lists are emptied, the count stays.
    lists.skeletal.push_back(skeletal);
    entt::registry empty;
    const std::string text = SceneSerializer::SerializeToString(empty);
    const SerializationResult loaded = SceneSerializer::DeserializeFromString(registry, text);
    CHECK_MSG(loaded.ok, "the scene loads: " + loaded.message);
    const AnimationEvents* after = FindAnimationEvents(registry);
    CHECK_MSG(after != nullptr, "the context is still there");
    if (after) {
        CHECK_MSG(after->sprite.empty() && after->skeletal.empty(), "a load empties both lists");
        CHECK_EQ(after->dropped, 7u);
    }

    // And a load makes none: a registry that never had a list has none after one.
    entt::registry fresh;
    CHECK(SceneSerializer::DeserializeFromString(fresh, text).ok);
    CHECK_MSG(FindAnimationEvents(fresh) == nullptr, "a load does not make the context");
}

static void runTests() {
    testAModelWithClipsIsGivenSomethingToPlayThemWith();
    testAMeshWithNoRigIsLeftAlone();
    testTheClipNameIsAStartingPointAndNotAnAuthority();
    testVertexLayoutIsWhatThePipelineDeclares();
    testFixtureLoads();
    testJointsAreReorderedParentBeforeChild();
    testJointIndicesAndWeightsAreRead();
    testNormalisedShortWeightsMatchFloatOnes();
    testSkinnedPrimitiveIgnoresItsNodeTransform();
    testAllThreeInterpolationModesImport();
    testStepInterpolationHolds();
    testRotationInterpolatesSmoothly();
    testPoseCompositionInheritsFromTheParent();
    testBindPoseIsTheIdentityAtRest();
    testLibraryCachesHitsAndMisses();
    testSyncSkeletonsResolvesTheRig();
    testClockLoopsAndRunsBackwards();
    testANonNumberTimeSamplesTheFirstKeyAndReadsNothingElse();
    testPoseBoundsCoverTheAnimation();
    testPoseBoundsNeverShrinkBelowTheBindBox();
    testPoseBoundsDoNotAccumulate();
    testPaletteGatherPacksAndBoundsCheck();
    testMissingFileIsHandled();
    testReloadKeepsTheIdAndBumpsTheGeneration();
    testReloadingARiglessFileClearsTheCachedMiss();
    testAReloadThatLosesTheRigKeepsTheOldOne();
    testReloadingARigNobodyAcquiredDoesNothing();
    testAReloadedRigRebuildsWhatWasDerivedFromIt();
    testTheSidecarIsNamedAfterTheFullModelPath();
    testApplyAttachesSortsAndDrops();
    testApplyCapsAClipAtTwoHundredAndFiftySixKeys();
    testCrossedByHand();
    testCrossedAgreesWithASteppedClock();
    testCuttingAnAdvanceInTwoListsTheSameKeys();
    testTheLibraryLoadsTheSidecarWithTheRigAndAReloadReadsItAgain();
    testAdvanceListsTheKeysThisFramesClockCrossed();
    testAModelWithNoEventsMakesNoList();
    testTheOutgoingClipOfACrossFadeFiresNothing();
    testAClipThatPlaysOnceFinishes();
    testTheTwoListsAreIndependentAndALoadEmptiesBoth();
    clearReloadDir();
}

TEST_MAIN("test_skeletal", 270)
