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
#include "core/ComponentCodec.hpp"
#include "core/Easing.hpp"
#include "core/EntityIds.hpp"
#include "core/Json.hpp"
#include "core/LightSelection.hpp"
#include "core/Log.hpp"
#include "core/ParticleSystem.hpp"
#include "core/PlayMode.hpp"
#include "core/RenderSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SocketSystem.hpp"
#include "core/TransformSystem.hpp"
#include "core/SpriteEvents.hpp"
#include "core/StateHash.hpp"
#include "core/TweenComponent.hpp"
#include "core/TweenSystem.hpp"
#include "editor/InspectorPanel.hpp"
#include "renderer/Frustum.hpp"

#include <array>
#include <glm/gtc/epsilon.hpp>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <cstring>
#include <limits>
#include <map>
#include <sstream>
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

// --- HK1: who gets a palette slot when there is not room for everyone -------
//
// The palette holds a fixed number of matrices. When the active skins together fit, the assignment is the old one (registry order, first fit);
// when they do not, the ones on screen are served first. The camera looks down -z at x and y in [-5, 5].

namespace {

glm::mat4 paletteViewProjection(float centreX) {
    const glm::mat4 proj = glm::ortho(-5.0f, 5.0f, -5.0f, 5.0f, 0.1f, 100.0f);
    const glm::mat4 view = glm::lookAt(glm::vec3(centreX, 0.0f, 10.0f), glm::vec3(centreX, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    return proj * view;
}

Frustum paletteCamera(float centreX = 0.0f) { return Frustum::FromMatrix(paletteViewProjection(centreX)); }

// A skin of `joints` matrices at x, with the bounds and world matrix the draw would cull by. EnTT visits a pool back to front, so the LAST
// one made is served first under the old rule.
entt::entity placedSkin(entt::registry& registry, float x, size_t joints = 4) {
    const entt::entity entity = registry.create();
    registry.emplace<SkinnedMeshComponent>(entity).jointMatrices.assign(joints, glm::translate(glm::mat4(1.0f), glm::vec3(x, 0.0f, 0.0f)));
    registry.emplace<RenderableComponent>(entity);
    registry.emplace<WorldTransformComponent>(entity).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(x, 0.0f, 0.0f));
    return entity;
}

int32_t baseOf(const entt::registry& registry, entt::entity entity) {
    return registry.get<SkinnedMeshComponent>(entity).paletteBase;
}

// The assignment as it was before HK1, transcribed: registry order, first fit. The oracle for a scene that fits.
std::map<entt::entity, int32_t> oldAssignment(entt::registry& registry, std::vector<glm::mat4>& palette, uint32_t capacity) {
    std::map<entt::entity, int32_t> bases;
    palette.clear();
    uint32_t written = 0;
    for (auto entity : registry.view<SkinnedMeshComponent>()) {
        const auto& skin = registry.get<SkinnedMeshComponent>(entity);
        const auto count = static_cast<uint32_t>(skin.jointMatrices.size());
        if ((Activation::Any(registry) && !Activation::IsActive(registry, entity)) || count == 0 || written + count > capacity) {
            bases[entity] = -1;
            continue;
        }
        bases[entity] = static_cast<int32_t>(written);
        palette.insert(palette.end(), skin.jointMatrices.begin(), skin.jointMatrices.end());
        written += count;
    }
    return bases;
}

// A shadow pass that sees only this caster: what its palette base and matrix put into a cache signature.
uint64_t signatureOfSkin(const entt::registry& registry, entt::entity entity) {
    RenderSystem::ShadowCaster caster;
    caster.model = registry.get<WorldTransformComponent>(entity).matrix;
    caster.worldMin = glm::vec3(-1.0f);
    caster.worldMax = glm::vec3(1.0f);
    caster.indexCount = 36;
    caster.skinPaletteBase = baseOf(registry, entity);
    caster.skinJointCount = 4;
    const glm::mat4 light = glm::ortho(-50.0f, 50.0f, -50.0f, 50.0f, -100.0f, 100.0f);
    return RenderSystem::ShadowPassSignature({ caster }, light, Frustum::FromMatrix(light), 1469598103934665603ull);
}

} // namespace

static void testTheSkinsOnScreenTakeThePaletteFirst() {
    entt::registry registry;
    const entt::entity onScreen = placedSkin(registry, 0.0f);   // made first: served LAST by the old rule
    const entt::entity offScreen = placedSkin(registry, 40.0f);
    const entt::entity other = placedSkin(registry, -40.0f);

    std::vector<glm::mat4> palette;
    uint32_t dropped = 99;
    const Frustum camera = paletteCamera();

    // The control: without a view the old rule drops the one the camera is looking at.
    CHECK_EQ(AnimationSystem::GatherPalettes(registry, palette, 8, &dropped), uint32_t{8});
    CHECK_EQ(baseOf(registry, onScreen), -1);

    CHECK_EQ(AnimationSystem::GatherPalettes(registry, palette, 8, &dropped, &camera), uint32_t{8});
    CHECK_EQ(dropped, uint32_t{1});
    CHECK_EQ(baseOf(registry, onScreen), 0);
    CHECK_EQ(baseOf(registry, other), 4);       // the remaining room goes to the rest in registry order
    CHECK_EQ(baseOf(registry, offScreen), -1);
    CHECK_MSG(palette.size() == 8 && palette[0] == registry.get<SkinnedMeshComponent>(onScreen).jointMatrices[0],
              "the palette holds the served skins' matrices where their bases say");

    // Room for all three: everyone is served, exactly as without a view.
    CHECK_EQ(AnimationSystem::GatherPalettes(registry, palette, 12, &dropped, &camera), uint32_t{12});
    CHECK_EQ(dropped, uint32_t{0});
    CHECK_EQ(baseOf(registry, other), 0);
    CHECK_EQ(baseOf(registry, offScreen), 4);
    CHECK_EQ(baseOf(registry, onScreen), 8);
}

// The frame's other cameras (an overlay, a picture's) count as the main one does, each with the layers it draws; what no camera draws is served last.
static void testEveryCameraOfTheFrameServesItsSkinsFirst() {
    entt::registry registry;
    const entt::entity middle = placedSkin(registry, 0.0f);      // made first: served LAST by registry order
    const entt::entity portrait = placedSkin(registry, 40.0f);
    const entt::entity unseen = placedSkin(registry, -40.0f);
    std::vector<glm::mat4> palette;
    uint32_t dropped = 99;
    const Frustum camera = paletteCamera();
    std::vector<AnimationView::Also> others = {{paletteViewProjection(40.0f), glm::vec3(40.0f, 0.0f, 10.0f), 0xFFFFFFFFu}};

    CHECK_EQ(AnimationSystem::GatherPalettes(registry, palette, 8, &dropped, &camera, 0xFFFFFFFFu, others), uint32_t{8});
    CHECK_EQ(dropped, uint32_t{1});
    CHECK_EQ(baseOf(registry, portrait), 0);
    CHECK_EQ(baseOf(registry, middle), 4);
    CHECK_EQ(baseOf(registry, unseen), -1);

    // The other camera alone chooses too, with no main one.
    AnimationSystem::GatherPalettes(registry, palette, 4, &dropped, nullptr, 0xFFFFFFFFu, others);
    CHECK_EQ(baseOf(registry, portrait), 0);

    // It does not draw the portrait's layer: not seen. On a layer it does draw: seen.
    others[0].layerMask = 2u;
    AnimationSystem::GatherPalettes(registry, palette, 4, &dropped, &camera, 0xFFFFFFFFu, others);
    CHECK_EQ(baseOf(registry, middle), 0);
    CHECK_EQ(baseOf(registry, portrait), -1);
    registry.get<RenderableComponent>(portrait).renderLayers = 2u;
    AnimationSystem::GatherPalettes(registry, palette, 8, &dropped, &camera, 0xFFFFFFFFu, others);
    CHECK_EQ(baseOf(registry, portrait), 0);
    CHECK_EQ(baseOf(registry, middle), 4);

    // And the main camera draws the layers of its own mask only: with the middle skin off it, nobody sees it and registry order decides.
    registry.get<RenderableComponent>(middle).renderLayers = 4u;
    AnimationSystem::GatherPalettes(registry, palette, 4, &dropped, &camera, 1u);
    CHECK_EQ(baseOf(registry, unseen), 0);
    CHECK_EQ(baseOf(registry, middle), -1);
    AnimationSystem::GatherPalettes(registry, palette, 4, &dropped, &camera, 5u);
    CHECK_EQ(baseOf(registry, middle), 0);
}

// HK3. A unit drawn at an unskinned level of detail is a rigid mesh: it asks for no matrices, is not counted as left out, and leaves the palette
// to the units that are skinned. The control is the same crowd at the same level with the flag off.
static void testAUnitAtAnUnskinnedLevelTakesNoMatrices() {
    entt::registry registry;
    std::vector<entt::entity> crowd;
    for (int i = 0; i < 2000; ++i) {
        const entt::entity entity = registry.create();
        registry.emplace<SkinnedMeshComponent>(entity).jointMatrices.assign(5, glm::mat4(1.0f));
        registry.emplace<LodStateComponent>(entity).levels = {{50.0f, 1u, true}};
        crowd.push_back(entity);
    }
    const auto level = [&](uint32_t drawn) {
        for (const entt::entity entity : crowd) registry.get<LodStateComponent>(entity).level = drawn;
    };
    const auto bases = [&](int32_t expected) {
        return std::all_of(crowd.begin(), crowd.end(), [&](entt::entity e) { return (registry.get<SkinnedMeshComponent>(e).paletteBase >= 0) == (expected >= 0); });
    };
    std::vector<glm::mat4> palette;
    uint32_t dropped = 99;

    // Near: every unit is at its own mesh, and skinned.
    CHECK_EQ(AnimationSystem::GatherPalettes(registry, palette, 16384, &dropped), uint32_t{10000});
    CHECK_EQ(dropped, uint32_t{0});
    CHECK(bases(0));

    // Past the far level: none of them asks for a matrix, and none is "left out".
    level(1);
    CHECK_EQ(AnimationSystem::GatherPalettes(registry, palette, 16384, &dropped), uint32_t{0});
    CHECK_EQ(dropped, uint32_t{0});
    CHECK_MSG(palette.empty() && bases(-1), "every unit is drawn rigid");

    // THE CONTROL: the same level without the flag takes every matrix, so it is the flag that took them away.
    for (const entt::entity entity : crowd) registry.get<LodStateComponent>(entity).levels[0].unskinned = false;
    CHECK_EQ(AnimationSystem::GatherPalettes(registry, palette, 16384, &dropped), uint32_t{10000});
    CHECK(bases(0));

    // A rigid unit does not count towards the demand that lets a camera choose: with room for the two skinned ones, a camera moves nothing.
    entt::registry mixed;
    const entt::entity seen = placedSkin(mixed, 0.0f, 4);        // made first: in the view's order it is served LAST
    const entt::entity unseen = placedSkin(mixed, 40.0f, 4);
    const entt::entity rigid = placedSkin(mixed, 0.0f, 100);
    auto& state = mixed.emplace<LodStateComponent>(rigid);
    state.levels = {{1.0f, 1u, true}};
    state.level = 1;
    const Frustum camera = paletteCamera();
    CHECK_EQ(AnimationSystem::GatherPalettes(mixed, palette, 8, &dropped, &camera), uint32_t{8});
    CHECK_EQ(dropped, uint32_t{0});
    CHECK_EQ(baseOf(mixed, unseen), 0);
    CHECK_EQ(baseOf(mixed, seen), 4);
    CHECK_EQ(baseOf(mixed, rigid), -1);
}

static void testAPaletteThatFitsIsAssignedAsItAlwaysWas() {
    // The default is bit for bit: with every active skin fitting, a camera moves nothing. Off-screen skins are served FIRST by the old rule
    // here, so a rule that sorted them would show; an inactive skin and an empty one are not demand (with them counted the scene would not "fit").
    entt::registry registry;
    placedSkin(registry, 0.0f);
    placedSkin(registry, 1.0f, 6);
    placedSkin(registry, 0.0f, 0);
    const entt::entity off = placedSkin(registry, 2.0f);
    placedSkin(registry, 40.0f);
    placedSkin(registry, -40.0f, 3);
    Activation::SetActive(registry, off, false);

    const uint32_t demand = 4 + 6 + 4 + 3;
    std::vector<glm::mat4> expected, palette;
    const auto wanted = oldAssignment(registry, expected, demand);
    const Frustum camera = paletteCamera();
    uint32_t dropped = 99;
    CHECK_EQ(AnimationSystem::GatherPalettes(registry, palette, demand, &dropped, &camera), demand);
    CHECK_EQ(dropped, uint32_t{0});
    CHECK_EQ(palette.size(), expected.size());
    CHECK_MSG(std::memcmp(palette.data(), expected.data(), sizeof(glm::mat4) * expected.size()) == 0, "the palette bytes are the old ones");
    for (const auto& [entity, base] : wanted) CHECK_EQ(baseOf(registry, entity), base);
}

static void testAPanOfTheCameraDoesNotMoveABaseAndAnEdgeCrossingMovesExactlyThese() {
    // Over capacity, the assignment is by membership of the view and then registry order, never by distance: a camera that moves without any
    // skin crossing the frustum keeps every base, so no shadow pass is recorded again for it.
    entt::registry registry;
    const entt::entity s0 = placedSkin(registry, -3.0f);
    const entt::entity s1 = placedSkin(registry, 40.0f);
    const entt::entity s2 = placedSkin(registry, 1.0f);
    const entt::entity s3 = placedSkin(registry, 3.0f);
    const entt::entity s4 = placedSkin(registry, -40.0f);
    const std::array<entt::entity, 5> all{ s0, s1, s2, s3, s4 };

    std::vector<glm::mat4> palette;
    uint32_t dropped = 0;
    Frustum camera = paletteCamera(0.0f);
    AnimationSystem::GatherPalettes(registry, palette, 12, &dropped, &camera);
    CHECK_EQ(dropped, uint32_t{2});
    CHECK_EQ(baseOf(registry, s3), 0);
    CHECK_EQ(baseOf(registry, s2), 4);
    CHECK_EQ(baseOf(registry, s0), 8);
    CHECK_EQ(baseOf(registry, s1), -1);
    CHECK_EQ(baseOf(registry, s4), -1);
    std::array<uint64_t, 5> signatures{};
    for (size_t i = 0; i < all.size(); ++i) signatures[i] = signatureOfSkin(registry, all[i]);

    // A pan that reorders who is nearest and crosses no skin over an edge.
    camera = paletteCamera(1.5f);
    AnimationSystem::GatherPalettes(registry, palette, 12, &dropped, &camera);
    for (size_t i = 0; i < all.size(); ++i) CHECK_EQ(signatureOfSkin(registry, all[i]), signatures[i]);

    // s4 walks into view: it is made last, so it is served first, the others shift and s0 is the one left out. s1 is still out and does not move.
    registry.get<WorldTransformComponent>(s4).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(2.0f, 0.0f, 0.0f));
    AnimationSystem::GatherPalettes(registry, palette, 12, &dropped, &camera);
    CHECK_EQ(dropped, uint32_t{2});
    CHECK_EQ(baseOf(registry, s4), 0);
    CHECK_EQ(baseOf(registry, s3), 4);
    CHECK_EQ(baseOf(registry, s2), 8);
    CHECK_EQ(baseOf(registry, s0), -1);
    CHECK_EQ(baseOf(registry, s1), -1);
    size_t changed = 0;
    for (size_t i = 0; i < all.size(); ++i) changed += signatureOfSkin(registry, all[i]) != signatures[i] ? 1 : 0;
    CHECK_EQ(changed, size_t{4});
    CHECK_EQ(signatureOfSkin(registry, s1), signatures[1]);
}

static void testOnlyWhatWouldBeDrawnIsOnScreen() {
    // A hidden skin and a switched-off one never take the first sweep, and room the first sweep leaves is filled by first fit.
    entt::registry registry;
    const entt::entity visible = placedSkin(registry, 0.0f);
    const entt::entity hidden = placedSkin(registry, 1.0f);
    const entt::entity off = placedSkin(registry, -1.0f);
    const entt::entity away = placedSkin(registry, 40.0f);
    registry.get<RenderableComponent>(hidden).isVisible = false;
    Activation::SetActive(registry, off, false);

    const Frustum camera = paletteCamera();
    std::vector<glm::mat4> palette;
    uint32_t dropped = 0;
    AnimationSystem::GatherPalettes(registry, palette, 8, &dropped, &camera);
    CHECK_EQ(baseOf(registry, visible), 0);
    CHECK_EQ(baseOf(registry, away), 4);
    CHECK_EQ(baseOf(registry, hidden), -1);
    CHECK_EQ(baseOf(registry, off), -1);
    CHECK_EQ(dropped, uint32_t{1});

    // A skin with no renderable or world matrix cannot be drawn: it is served in the second sweep, never ahead of a drawn one.
    const entt::entity bare = registry.create();
    registry.emplace<SkinnedMeshComponent>(bare).jointMatrices.assign(4, glm::mat4(1.0f));
    AnimationSystem::GatherPalettes(registry, palette, 4, &dropped, &camera);
    CHECK_EQ(baseOf(registry, visible), 0);
    CHECK_EQ(baseOf(registry, bare), -1);

    // A smaller skin later in the order fills the gap a bigger one could not, as before.
    entt::registry gap;
    const entt::entity small = placedSkin(gap, 40.0f, 2);
    const entt::entity middle = placedSkin(gap, -40.0f, 4);
    const entt::entity big = placedSkin(gap, 0.0f, 8);
    AnimationSystem::GatherPalettes(gap, palette, 10, &dropped, &camera);
    CHECK_EQ(baseOf(gap, big), 0);
    CHECK_EQ(baseOf(gap, middle), -1);
    CHECK_EQ(baseOf(gap, small), 8);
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

static void testTwoAnimatorsOnOneClipEachReportTheirOwnKeysAndAFullListCountsWhatItRefuses() {
    clearReloadDir();
    installRig(kFixture, "assets/models/bender.bin");
    writeText(ClipEvents::SidecarPath(kReloadRig), kBenderSidecar);
    {
        entt::registry registry;
        AnimationLibrary library;
        const auto first = makeAnimatedAt(registry, library, kReloadRig);
        const auto second = makeAnimatedAt(registry, library, kReloadRig);
        for (const auto e : {first, second}) {
            auto& animator = registry.get<AnimatorComponent>(e);
            animator.clipName = "Bend";
            animator.blendDuration = 0.0f;
            animator.time = 0.4f;
        }
        AnimationSystem::Advance(registry, library, 0.25f);
        const auto& list = skeletalList(registry);
        size_t ofFirst = 0, ofSecond = 0;
        for (const auto& event : list) {
            if (event.entity == first) ++ofFirst;
            if (event.entity == second) ++ofSecond;
        }
        CHECK_MSG(list.size() == 2u && ofFirst == 1u && ofSecond == 1u, "each animator reports the key its own clock crossed, once, and not the keys of the animator before it: " + std::to_string(list.size()));
    }
    {
        // A list that is full refuses the rest and counts them. 21 animators cross 200 keys each: 4200 asked for, 4096 held.
        std::string text = "{\"events\": [";
        for (int i = 0; i < 200; ++i) text += std::string(i ? "," : "") + "{\"clip\": \"Bend\", \"time\": 0.5, \"name\": \"k" + std::to_string(i) + "\"}";
        text += "]}";
        writeText(ClipEvents::SidecarPath(kReloadRig), text);
        entt::registry registry;
        AnimationLibrary library;
        for (int i = 0; i < 21; ++i) {
            const auto e = makeAnimatedAt(registry, library, kReloadRig);
            auto& animator = registry.get<AnimatorComponent>(e);
            animator.clipName = "Bend";
            animator.blendDuration = 0.0f;
            animator.time = 0.4f;
        }
        AnimationSystem::Advance(registry, library, 0.25f);
        const AnimationEvents* events = FindAnimationEvents(registry);
        CHECK_MSG(events != nullptr && events->skeletal.size() == kMaxEventsPerList, "the list holds its limit and no more: " + std::to_string(events ? events->skeletal.size() : 0));
        CHECK_MSG(events != nullptr && events->dropped == 21u * 200u - kMaxEventsPerList, "and says how many it refused: " + std::to_string(events ? events->dropped : 0));
        AnimationSystem::Advance(registry, library, 0.0f);
        CHECK_MSG(skeletalList(registry).empty(), "(and the next frame's list starts empty)");
    }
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

static void testAClipThatPlaysOnceReportsItsFinishWithNoSidecarAtAll() {
    // What the engine's text said until the review pass was "no sidecar, no list, no context". That holds for a clip that
    // LOOPS (AnimationSystem::Advance skips a clip with no keys when it loops) and not for one that plays once: its finish
    // is a list entry whether or not the model has a sidecar, so the context is made on the frame it arrives. Nothing
    // reads it, it is outside the hash, and the pose and the clock are as they were; this pins that and says it plainly.
    entt::registry registry;
    AnimationLibrary library;
    const auto entity = makeAnimated(registry, library);
    auto& animator = registry.get<AnimatorComponent>(entity);
    animator.clipName = "Bend";
    animator.blendDuration = 0.0f;
    animator.loop = false;
    for (int i = 0; i < 3; ++i) AnimationSystem::Advance(registry, library, 0.25f);
    CHECK_MSG(!animator.finished && FindAnimationEvents(registry) == nullptr, "before the end a once clip with no sidecar has made nothing");
    for (int i = 0; i < 40 && !animator.finished; ++i) AnimationSystem::Advance(registry, library, 0.25f);
    CHECK_MSG(animator.finished, "the clip arrived at its end");
    const auto& list = skeletalList(registry);
    CHECK_MSG(FindAnimationEvents(registry) != nullptr, "and the context exists now, with no sidecar");
    CHECK_EQ(list.size(), size_t{1});
    if (list.size() == 1) CHECK_MSG(list[0].kind == AnimationEvent::SkeletalFinished && list[0].entity == entity && list[0].clip == "Bend", "one SkeletalFinished, of this entity and its clip");
    AnimationSystem::Advance(registry, library, 0.25f);
    CHECK_MSG(skeletalList(registry).empty(), "parked at the end it reports nothing again");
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


// --- Sockets (S18, step 4) ---------------------------------------------------------------------------------------------------------
//
// Three claims. The joint matrix a socket reads is the one ComposePose composed (held by hand on a rig whose answer is arithmetic,
// and against a reference chain on the fixture's own clips); the pass puts a prop where `world * joint * offset` says, its children
// with it, in dependency order whatever the order the entities were made in, and leaves what cannot be placed where the transform
// pass put it; and Restore gives the next tick the matrices it would have had without a socket, bit for bit.

static bool matNear(const glm::mat4& a, const glm::mat4& b, float epsilon = 1e-4f) {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (!(std::fabs(a[c][r] - b[c][r]) <= epsilon)) return false;
    return true;
}

static bool matBits(const glm::mat4& a, const glm::mat4& b) {
    return std::memcmp(&a, &b, sizeof(glm::mat4)) == 0;
}

static std::string matText(const glm::mat4& m) {
    std::ostringstream out;
    for (int r = 0; r < 4; ++r) {
        out << "[";
        for (int c = 0; c < 4; ++c) out << m[c][r] << (c < 3 ? " " : "");
        out << "] ";
    }
    return out.str();
}

static glm::mat4 referenceGlobal(const Skeleton& skeleton, const std::vector<glm::mat4>& locals, size_t joint) {
    const Joint& j = skeleton.joints[joint];
    const glm::mat4 parent = j.parent >= 0 ? referenceGlobal(skeleton, locals, static_cast<size_t>(j.parent)) : glm::mat4(1.0f);
    return parent * j.preTransform * locals[joint];
}

static void testTheJointModelMatrixIsWhatComposePoseComposed() {
    // A rig whose answer is arithmetic. Joint 0 sits under a non-joint ancestor at z = 5, rests at x = 1 and is turned a quarter
    // turn about z; joint 1 is two units up its own y axis. So joint 1's origin is joint 0's, plus the quarter turn of (0, 2, 0).
    Skeleton skeleton;
    skeleton.joints.resize(2);
    skeleton.joints[0].parent = -1;
    skeleton.joints[0].preTransform = glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, 5));
    skeleton.joints[0].inverseBind = glm::inverse(glm::translate(glm::mat4(1.0f), glm::vec3(1, 0, 5)));
    skeleton.joints[1].parent = 0;
    skeleton.joints[1].inverseBind = glm::inverse(glm::translate(glm::mat4(1.0f), glm::vec3(1, 2, 5)));
    std::vector<glm::mat4> locals(2);
    locals[0] = glm::translate(glm::mat4(1.0f), glm::vec3(1, 0, 0)) *
                glm::rotate(glm::mat4(1.0f), glm::half_pi<float>(), glm::vec3(0, 0, 1));
    locals[1] = glm::translate(glm::mat4(1.0f), glm::vec3(0, 2, 0));
    std::vector<glm::mat4> composed;
    AnimationSystem::ComposePose(skeleton, locals, composed);

    const glm::mat4 g0 = AnimationSystem::JointModelMatrix(skeleton, composed, 0);
    const glm::mat4 g1 = AnimationSystem::JointModelMatrix(skeleton, composed, 1);
    CHECK_MSG(glm::length(glm::vec3(g0[3]) - glm::vec3(1, 0, 5)) < 1e-4f, "joint 0 is at its rest place under its ancestor: " + matText(g0));
    CHECK_MSG(glm::length(glm::vec3(g1[3]) - glm::vec3(-1, 0, 5)) < 1e-4f, "joint 1 is two units up the turned axis: (-1, 0, 5), got " + matText(g1));
    CHECK_MSG(glm::length(glm::vec3(g1[0]) - glm::vec3(0, 1, 0)) < 1e-4f, "and its x axis is turned to y");
    CHECK_MSG(matNear(g1, referenceGlobal(skeleton, locals, 1)), "the same matrix a chain of the locals gives");

    CHECK_MSG(matBits(AnimationSystem::JointModelMatrix(skeleton, composed, 7), glm::mat4(1.0f)), "a joint past the end is the identity");
    CHECK_MSG(matBits(AnimationSystem::JointModelMatrix(skeleton, std::vector<glm::mat4>(1), 1), glm::mat4(1.0f)), "so is one the list is too short for");

    // The fixture's own clips, at times that move both joints (the rig lists the child first in the file, which the loader fixes).
    AnimationLibrary library;
    const uint32_t id = library.Acquire(kFixture);
    const Skeleton* rig = library.GetSkeleton(id);
    CHECK_MSG(rig != nullptr, "the fixture has a rig");
    if (!rig) return;
    size_t compared = 0;
    for (const char* clipName : {"Bend", "Twist"}) {
        const AnimationClip* clip = library.FindClip(id, clipName);
        if (!clip) continue;
        for (const float t : {0.0f, 0.3f, 0.7f, 1.1f, 1.9f}) {
            std::vector<JointPose> pose;
            std::vector<glm::mat4> poseLocals;
            std::vector<glm::mat4> matrices;
            AnimationSystem::SamplePose(*rig, *clip, t, pose);
            AnimationSystem::PoseToLocals(pose, poseLocals);
            AnimationSystem::ComposePose(*rig, poseLocals, matrices);
            for (size_t j = 0; j < rig->joints.size(); ++j) {
                const glm::mat4 got = AnimationSystem::JointModelMatrix(*rig, matrices, j);
                const glm::mat4 want = referenceGlobal(*rig, poseLocals, j);
                ++compared;
                if (!matNear(got, want)) {
                    CHECK_MSG(false, std::string(clipName) + " at " + std::to_string(t) + " joint " + std::to_string(j) + ": got " + matText(got) + "wanted " + matText(want));
                    return;
                }
            }
        }
    }
    CHECK_MSG(compared >= 18, "the fixture was compared at several poses (" + std::to_string(compared) + ")");
}

struct SocketWorld {
    entt::registry registry;
    AnimationLibrary library;
};

static entt::entity makeSkinnedAt(SocketWorld& w, const std::string& rig, glm::vec3 position, float yaw, const char* clip, float time) {
    const auto entity = w.registry.create();
    w.registry.emplace<TagComponent>(entity, "Skinned");
    auto& transform = w.registry.emplace<TransformComponent>(entity);
    transform.position = position;
    transform.rotation = glm::vec3(0.0f, yaw, 0.0f);
    w.registry.emplace<MeshComponent>(entity).filePath = rig;
    auto& animator = w.registry.emplace<AnimatorComponent>(entity);
    animator.clipName = clip;
    animator.time = time;
    animator.blendDuration = 0.0f;
    w.registry.emplace<RenderableComponent>(entity);
    return entity;
}

static entt::entity makeProp(SocketWorld& w, entt::entity parent, const char* joint, glm::vec3 offset = glm::vec3(0.0f)) {
    const auto entity = w.registry.create();
    w.registry.emplace<TagComponent>(entity, "Prop");
    auto& transform = w.registry.emplace<TransformComponent>(entity);
    transform.position = glm::vec3(100.0f, 100.0f, 100.0f); // where it would be were it not attached: the pass must not read it
    if (parent != entt::null) w.registry.emplace<HierarchyComponent>(entity, parent);
    auto& attach = w.registry.emplace<BoneAttachComponent>(entity);
    attach.joint = joint;
    attach.offsetPosition = offset;
    return entity;
}

// What a frame does before the socket pass: the transform pass, the rigs, the poses.
static void frameUpToSockets(SocketWorld& w) {
    TransformSystem::UpdateWorldTransforms(w.registry);
    AnimationSystem::SyncSkeletons(w.registry, w.library);
    AnimationSystem::EvaluatePoses(w.registry, w.library);
}

static glm::mat4 worldOf(const entt::registry& registry, entt::entity e) { return registry.get<WorldTransformComponent>(e).matrix; }

// The joint's matrix in its entity's space, from the clip's own keys: independent of what the system composed.
static glm::mat4 jointOf(SocketWorld& w, entt::entity skinned, const char* jointName) {
    const auto& skin = w.registry.get<SkinnedMeshComponent>(skinned);
    const auto& animator = w.registry.get<AnimatorComponent>(skinned);
    const Skeleton* rig = w.library.GetSkeleton(skin.skeletonID);
    const AnimationClip* clip = w.library.FindClip(skin.skeletonID, animator.clipName);
    if (!rig || !clip) return glm::mat4(0.0f);
    std::vector<JointPose> pose;
    std::vector<glm::mat4> locals;
    AnimationSystem::SamplePose(*rig, *clip, animator.time, pose);
    AnimationSystem::PoseToLocals(pose, locals);
    const int index = SocketSystem::FindJoint(*rig, jointName);
    return index < 0 ? glm::mat4(0.0f) : referenceGlobal(*rig, locals, static_cast<size_t>(index));
}

static void testTheOffsetAndTheJointNameAreWhatTheyAreCalled() {
    BoneAttachComponent attach;
    attach.offsetPosition = glm::vec3(1.0f, 2.0f, 3.0f);
    attach.offsetRotation = glm::vec3(0.3f, 0.2f, 0.1f);
    attach.offsetScale = glm::vec3(1.0f, 2.0f, 0.5f);
    TransformComponent as;
    as.position = attach.offsetPosition;
    as.rotation = attach.offsetRotation;
    as.scale = attach.offsetScale;
    CHECK_MSG(matBits(SocketSystem::OffsetMatrix(attach), as.getModelMatrix()), "the offset is the TRS a TransformComponent of those numbers has, to the bit");
    CHECK_MSG(matNear(SocketSystem::OffsetMatrix(BoneAttachComponent{}), glm::mat4(1.0f), 0.0f), "and a default offset is the identity (as numbers: a zero angle makes a negative zero, which is the same number)");

    AnimationLibrary library;
    const uint32_t id = library.Acquire(kFixture);
    const Skeleton* rig = library.GetSkeleton(id);
    CHECK_MSG(rig != nullptr, "the fixture has a rig");
    if (!rig) return;
    const int lower = SocketSystem::FindJoint(*rig, "Lower");
    const int upper = SocketSystem::FindJoint(*rig, "Upper");
    CHECK_MSG(lower >= 0 && upper >= 0 && lower != upper, "both joints are found");
    if (lower >= 0 && upper >= 0) {
        CHECK_MSG(rig->joints[static_cast<size_t>(lower)].name == "Lower" && rig->joints[static_cast<size_t>(upper)].name == "Upper", "by name");
    }
    CHECK_EQ(SocketSystem::FindJoint(*rig, "Nowhere"), -1);
    CHECK_EQ(SocketSystem::FindJoint(*rig, ""), -1);
    CHECK_EQ(SocketSystem::FindJoint(*rig, "lower"), -1); // names are exact
}

static void testAPropRidesItsJointAndItsChildrenFollow() {
    SocketWorld w;
    const auto character = makeSkinnedAt(w, kFixture, glm::vec3(10.0f, 0.0f, 0.0f), 0.5f, "Bend", 1.0f);
    const auto prop = makeProp(w, character, "Upper", glm::vec3(0.1f, 0.2f, 0.3f));
    auto& attach = w.registry.get<BoneAttachComponent>(prop);
    attach.offsetRotation = glm::vec3(0.2f, 0.0f, 0.1f);
    attach.offsetScale = glm::vec3(1.0f, 2.0f, 1.0f);
    const auto child = w.registry.create();
    w.registry.emplace<TransformComponent>(child).position = glm::vec3(0.0f, 1.0f, 0.0f);
    w.registry.emplace<HierarchyComponent>(child, prop);
    const auto bystander = w.registry.create();
    w.registry.emplace<TransformComponent>(bystander).position = glm::vec3(3.0f, 4.0f, 5.0f);

    frameUpToSockets(w);
    const glm::mat4 beforeProp = worldOf(w.registry, prop);
    const glm::mat4 beforeChild = worldOf(w.registry, child);
    const glm::mat4 beforeBystander = worldOf(w.registry, bystander);
    const glm::mat4 beforeCharacter = worldOf(w.registry, character);

    const SocketResult result = SocketSystem::Apply(w.registry, w.library);
    CHECK_EQ(result.attached, 1u);
    CHECK_EQ(result.unresolved, 0u);

    const glm::mat4 want = worldOf(w.registry, character) * jointOf(w, character, "Upper") * SocketSystem::OffsetMatrix(attach);
    CHECK_MSG(matNear(worldOf(w.registry, prop), want), "the prop is at world * joint * offset: got " + matText(worldOf(w.registry, prop)) + "wanted " + matText(want));
    CHECK_MSG(!matNear(worldOf(w.registry, prop), beforeProp, 1e-2f), "and that is not where the transform pass had put it");
    const glm::mat4 wantChild = want * w.registry.get<TransformComponent>(child).getModelMatrix();
    CHECK_MSG(matNear(worldOf(w.registry, child), wantChild), "its child is placed relative to it, as the transform pass places a child");
    CHECK_MSG(!matNear(worldOf(w.registry, child), beforeChild, 1e-2f), "and moved with it");
    CHECK_MSG(matBits(worldOf(w.registry, bystander), beforeBystander), "an entity nobody attached is untouched, to the bit");
    CHECK_MSG(matBits(worldOf(w.registry, character), beforeCharacter), "so is the skinned entity");

    // Another pose is another place: the pass follows the joint, not the first frame it saw.
    w.registry.get<AnimatorComponent>(character).time = 0.4f;
    frameUpToSockets(w);
    SocketSystem::Apply(w.registry, w.library);
    const glm::mat4 want2 = worldOf(w.registry, character) * jointOf(w, character, "Upper") * SocketSystem::OffsetMatrix(attach);
    CHECK_MSG(matNear(worldOf(w.registry, prop), want2), "at 0.4 s the prop is where the joint is then");
    CHECK_MSG(!matNear(want, want2, 1e-3f), "which is not where it was (the clip moves this joint)");

    // And the lower joint is another joint.
    attach.joint = "Lower";
    frameUpToSockets(w);
    SocketSystem::Apply(w.registry, w.library);
    const glm::mat4 want3 = worldOf(w.registry, character) * jointOf(w, character, "Lower") * SocketSystem::OffsetMatrix(attach);
    CHECK_MSG(matNear(worldOf(w.registry, prop), want3), "a prop on the other joint is on the other joint");
}

static void testRestoreGivesTheNextTickTheMatricesItWouldHaveHad() {
    SocketWorld w;
    const auto character = makeSkinnedAt(w, kFixture, glm::vec3(1.0f, 2.0f, 3.0f), 0.25f, "Bend", 0.9f);
    const auto prop = makeProp(w, character, "Upper", glm::vec3(0.0f, 0.5f, 0.0f));
    const auto child = w.registry.create();
    w.registry.emplace<TransformComponent>(child).position = glm::vec3(0.0f, 1.0f, 0.0f);
    w.registry.emplace<HierarchyComponent>(child, prop);
    const auto grandchild = w.registry.create();
    w.registry.emplace<TransformComponent>(grandchild).position = glm::vec3(1.0f, 0.0f, 0.0f);
    w.registry.emplace<HierarchyComponent>(grandchild, child);

    frameUpToSockets(w);
    std::vector<std::pair<entt::entity, glm::mat4>> before;
    for (const auto e : w.registry.view<WorldTransformComponent>()) before.emplace_back(e, worldOf(w.registry, e));

    SocketSystem::Apply(w.registry, w.library);
    size_t moved = 0;
    for (const auto& [e, m] : before) if (!matBits(worldOf(w.registry, e), m)) ++moved;
    CHECK_MSG(moved == 3, "the prop, its child and its grandchild were rewritten (" + std::to_string(moved) + ")");

    SocketSystem::Restore(w.registry);
    size_t differ = 0;
    for (const auto& [e, m] : before) if (!matBits(worldOf(w.registry, e), m)) ++differ;
    CHECK_MSG(differ == 0, "after Restore every world matrix is what the transform pass left, bit for bit (" + std::to_string(differ) + " differ)");

    // A second Restore is nothing, and so is one with nothing applied; and a frame after a Restore places the prop again.
    SocketSystem::Restore(w.registry);
    differ = 0;
    for (const auto& [e, m] : before) if (!matBits(worldOf(w.registry, e), m)) ++differ;
    CHECK_MSG(differ == 0, "restoring twice puts nothing wrong");
    SocketSystem::Apply(w.registry, w.library);
    CHECK_MSG(!matBits(worldOf(w.registry, prop), worldOf(w.registry, character)), "a later Apply places the prop again");

    // An entity destroyed between the Apply and the Restore is skipped, and the rest is put back.
    glm::mat4 propBefore(0.0f);
    for (const auto& [e, m] : before) if (e == prop) propBefore = m;
    w.registry.destroy(grandchild);
    SocketSystem::Restore(w.registry);
    CHECK_MSG(matBits(worldOf(w.registry, prop), propBefore), "restoring past a destroyed entity puts the others back");
}

static void testAnAttachmentThatCannotBePlacedIsLeftWhereTheTransformPassPutIt() {
    SocketWorld w;
    EntityIds::Attach(w.registry);
    const auto character = makeSkinnedAt(w, kFixture, glm::vec3(5.0f, 0.0f, 0.0f), 0.0f, "Bend", 0.5f);
    EntityIds::Assign(w.registry, character);
    const auto plain = w.registry.create();
    w.registry.emplace<TransformComponent>(plain);

    const auto noJoint = makeProp(w, character, "Elbow");           // a joint the rig does not have
    const auto noTarget = makeProp(w, entt::null, "Upper");         // no parent and no id
    const auto danglingId = makeProp(w, entt::null, "Upper");
    w.registry.get<BoneAttachComponent>(danglingId).skinned.id = 424242;
    const auto noRig = makeProp(w, plain, "Upper");                 // a parent with no skeleton
    const auto selfRef = makeProp(w, entt::null, "Upper");
    EntityIds::Assign(w.registry, selfRef);
    w.registry.get<BoneAttachComponent>(selfRef).skinned.id = EntityIds::Of(w.registry, selfRef);
    const auto switchedOff = makeProp(w, character, "Upper");
    const auto notANumber = makeProp(w, character, "Upper"); // an offset a scene file can hold (1e999) and that makes no matrix
    w.registry.get<BoneAttachComponent>(notANumber).offsetPosition.x = std::numeric_limits<float>::infinity();
    const auto fine = makeProp(w, character, "Upper");

    frameUpToSockets(w);
    CHECK(Activation::SetActive(w.registry, switchedOff, false));
    const entt::entity unplaced[] = {noJoint, noTarget, danglingId, noRig, selfRef, switchedOff, notANumber};
    std::vector<glm::mat4> before;
    for (const auto e : unplaced) before.push_back(worldOf(w.registry, e));
    const SocketResult result = SocketSystem::Apply(w.registry, w.library);
    CHECK_EQ(result.attached, 1u);
    CHECK_EQ(result.unresolved, 6u); // the switched-off prop is not counted: nothing is drawn from it
    for (size_t i = 0; i < std::size(unplaced); ++i) {
        CHECK_MSG(matBits(worldOf(w.registry, unplaced[i]), before[i]), "an attachment that cannot be placed is left where it was (case " + std::to_string(i) + ")");
    }
    CHECK_MSG(matNear(worldOf(w.registry, fine), worldOf(w.registry, character) * jointOf(w, character, "Upper")), "and the one that can is placed beside them");

    // The explicit target, by id, is the same place as the hierarchy parent.
    const auto byId = makeProp(w, entt::null, "Upper");
    w.registry.get<BoneAttachComponent>(byId).skinned.id = EntityIds::Of(w.registry, character);
    frameUpToSockets(w);
    SocketSystem::Apply(w.registry, w.library);
    CHECK_MSG(matNear(worldOf(w.registry, byId), worldOf(w.registry, fine)), "a prop that names its skeleton by id is placed as one that is its child");
}

static void testAPropMayCarryASocketWhateverOrderTheyWereMadeIn() {
    // A character, a second skinned model hung on its upper joint (a prop with a skeleton), and a third thing on THAT one's lower
    // joint. The third's place depends on the second's final matrix, whichever of them the storage lists first.
    glm::mat4 result[2];
    for (int order = 0; order < 2; ++order) {
        SocketWorld w;
        EntityIds::Attach(w.registry);
        const auto character = makeSkinnedAt(w, kFixture, glm::vec3(2.0f, 0.0f, 0.0f), 0.3f, "Bend", 1.2f);
        entt::entity middle = entt::null;
        entt::entity last = entt::null;
        const auto makeMiddle = [&] {
            middle = makeSkinnedAt(w, kFixture, glm::vec3(0.0f), 0.0f, "Twist", 0.7f);
            w.registry.emplace<HierarchyComponent>(middle, character);
            auto& attach = w.registry.emplace<BoneAttachComponent>(middle);
            attach.joint = "Upper";
            attach.offsetPosition = glm::vec3(0.0f, 0.25f, 0.0f);
            EntityIds::Assign(w.registry, middle);
        };
        const auto makeLast = [&] {
            last = w.registry.create();
            w.registry.emplace<TransformComponent>(last);
            auto& attach = w.registry.emplace<BoneAttachComponent>(last);
            attach.joint = "Lower";
            attach.offsetPosition = glm::vec3(0.5f, 0.0f, 0.0f);
        };
        // The third thing is made BEFORE the second in the second run, so the two orders list their attachments differently.
        if (order == 0) { makeMiddle(); makeLast(); } else { makeLast(); makeMiddle(); }
        // `last` names `middle` by id (it has to exist first, so this follows both).
        w.registry.get<BoneAttachComponent>(last).skinned.id = EntityIds::Of(w.registry, middle);

        frameUpToSockets(w);
        const SocketResult placed = SocketSystem::Apply(w.registry, w.library);
        CHECK_EQ(placed.attached, 2u);

        const glm::mat4 middleWorld = worldOf(w.registry, character) * jointOf(w, character, "Upper") * SocketSystem::OffsetMatrix(w.registry.get<BoneAttachComponent>(middle));
        CHECK_MSG(matNear(worldOf(w.registry, middle), middleWorld), "the skinned prop sits on the character's joint");
        const glm::mat4 lastWorld = middleWorld * jointOf(w, middle, "Lower") * SocketSystem::OffsetMatrix(w.registry.get<BoneAttachComponent>(last));
        CHECK_MSG(matNear(worldOf(w.registry, last), lastWorld), "and the thing on its joint is where the prop's final matrix says (order " + std::to_string(order) + "): got " + matText(worldOf(w.registry, last)) + "wanted " + matText(lastWorld));
        result[order] = worldOf(w.registry, last);
    }
    CHECK_MSG(matBits(result[0], result[1]), "the creation order changes nothing, to the bit");
}

static void testAChildThatHasASocketOfItsOwnIsPlacedByThatSocket() {
    SocketWorld w;
    const auto character = makeSkinnedAt(w, kFixture, glm::vec3(0.0f), 0.0f, "Bend", 1.0f);
    const auto prop = makeProp(w, character, "Upper");
    const auto riding = makeProp(w, prop, "Lower"); // a child of the prop in the hierarchy, but on the OTHER joint of the character
    w.registry.get<BoneAttachComponent>(riding).skinned.id = EntityIds::kNone;
    // Its target is its hierarchy parent, the prop, which has no skeleton: unresolved, and so left to the transform pass and its parent.
    frameUpToSockets(w);
    const SocketResult result = SocketSystem::Apply(w.registry, w.library);
    CHECK_EQ(result.attached, 1u);
    CHECK_EQ(result.unresolved, 1u);
    CHECK_MSG(matNear(worldOf(w.registry, riding), worldOf(w.registry, prop) * w.registry.get<TransformComponent>(riding).getModelMatrix()),
              "an attachment that cannot be placed is carried by its parent like any child");

    // Now it can: give it the character by id. It is placed by its own socket and not by its parent's walk, in either order.
    EntityIds::Attach(w.registry);
    EntityIds::Assign(w.registry, character);
    w.registry.get<BoneAttachComponent>(riding).skinned.id = EntityIds::Of(w.registry, character);
    frameUpToSockets(w);
    const SocketResult both = SocketSystem::Apply(w.registry, w.library);
    CHECK_EQ(both.attached, 2u);
    const glm::mat4 want = worldOf(w.registry, character) * jointOf(w, character, "Lower") * SocketSystem::OffsetMatrix(w.registry.get<BoneAttachComponent>(riding));
    CHECK_MSG(matNear(worldOf(w.registry, riding), want), "a child with a socket of its own is placed by it, not by the prop it hangs under");
}

static void testACycleOfSocketsHangsAndMovesNothing() {
    SocketWorld w;
    EntityIds::Attach(w.registry);
    const auto a = makeSkinnedAt(w, kFixture, glm::vec3(1.0f, 0.0f, 0.0f), 0.0f, "Bend", 0.5f);
    const auto b = makeSkinnedAt(w, kFixture, glm::vec3(0.0f, 1.0f, 0.0f), 0.0f, "Bend", 0.5f);
    EntityIds::Assign(w.registry, a);
    EntityIds::Assign(w.registry, b);
    auto& attachA = w.registry.emplace<BoneAttachComponent>(a);
    attachA.joint = "Upper";
    attachA.skinned.id = EntityIds::Of(w.registry, b);
    auto& attachB = w.registry.emplace<BoneAttachComponent>(b);
    attachB.joint = "Upper";
    attachB.skinned.id = EntityIds::Of(w.registry, a);
    const auto bystander = makeProp(w, a, "Upper"); // an honest prop on a, whose skeleton is in the cycle

    frameUpToSockets(w);
    const glm::mat4 beforeA = worldOf(w.registry, a);
    const glm::mat4 beforeB = worldOf(w.registry, b);
    const SocketResult result = SocketSystem::Apply(w.registry, w.library); // must return
    CHECK_MSG(matBits(worldOf(w.registry, a), beforeA) && matBits(worldOf(w.registry, b), beforeB), "the two that name each other are left where the transform pass put them");
    CHECK_EQ(result.unresolved, 2u);
    CHECK_MSG(result.attached == 1u, "the prop on one of them is still placed");
    CHECK_MSG(matNear(worldOf(w.registry, bystander), beforeA * jointOf(w, a, "Upper")), "against the matrix the cycle left it");

    // A chain that is not a cycle but is deep: forty props each on the one before. It places all of them and does not overflow.
    SocketWorld chain;
    EntityIds::Attach(chain.registry);
    const auto root = makeSkinnedAt(chain, kFixture, glm::vec3(0.0f), 0.0f, "Bend", 0.5f);
    EntityIds::Assign(chain.registry, root);
    entt::entity previous = root;
    for (int i = 0; i < 40; ++i) {
        const auto link = makeSkinnedAt(chain, kFixture, glm::vec3(0.0f), 0.0f, "Bend", 0.5f);
        EntityIds::Assign(chain.registry, link);
        auto& attach = chain.registry.emplace<BoneAttachComponent>(link);
        attach.joint = "Upper";
        attach.skinned.id = EntityIds::Of(chain.registry, previous);
        previous = link;
    }
    frameUpToSockets(chain);
    const SocketResult placed = SocketSystem::Apply(chain.registry, chain.library);
    CHECK_EQ(placed.attached, 40u);
    CHECK_EQ(placed.unresolved, 0u);
}

static void testNoSocketsMeansNothingHappens() {
    SocketWorld w;
    const auto character = makeSkinnedAt(w, kFixture, glm::vec3(1.0f), 0.1f, "Bend", 0.5f);
    frameUpToSockets(w);
    const glm::mat4 before = worldOf(w.registry, character);
    const SocketResult result = SocketSystem::Apply(w.registry, w.library);
    CHECK_MSG(result.attached == 0 && result.unresolved == 0, "no attachment, no count");
    CHECK_MSG(matBits(worldOf(w.registry, character), before), "and no matrix changes");
    SocketSystem::Restore(w.registry);
    CHECK_MSG(matBits(worldOf(w.registry, character), before), "nor does a Restore with nothing applied");
}

static void testAReloadedRigMeansTheJointNamesAreLookedUpAgain() {
    // A joint's index is cached by (skeleton, generation). The same names in another order is exactly what a re-export does.
    clearReloadDir();
    installRig(kFixture, "assets/models/bender.bin");
    SocketWorld w;
    const auto character = makeSkinnedAt(w, kReloadRig, glm::vec3(0.0f), 0.0f, "Bend", 1.0f);
    const auto prop = makeProp(w, character, "Upper");
    frameUpToSockets(w);
    SocketSystem::Apply(w.registry, w.library);
    const glm::mat4 first = worldOf(w.registry, prop);
    CHECK_MSG(matNear(first, worldOf(w.registry, character) * jointOf(w, character, "Upper")), "before the reload the prop is on Upper");

    // The same file with the two joints' names swapped: what was Upper is now Lower.
    std::ifstream in(kFixture, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    std::string swapped = text.str();
    const auto replaceAll = [&](const std::string& from, const std::string& to) {
        for (size_t at = swapped.find(from); at != std::string::npos; at = swapped.find(from, at + to.size())) swapped.replace(at, from.size(), to);
    };
    replaceAll("\"name\": \"Lower\"", "\"name\": \"@@\"");
    replaceAll("\"name\": \"Upper\"", "\"name\": \"Lower\"");
    replaceAll("\"name\": \"@@\"", "\"name\": \"Upper\"");
    CHECK_MSG(swapped != text.str(), "the copy's names were swapped");
    writeText(kReloadRig, swapped);
    CHECK_MSG(w.library.Reload(kReloadRig), "the rig reloads");
    frameUpToSockets(w);
    SocketSystem::Apply(w.registry, w.library);
    const glm::mat4 second = worldOf(w.registry, prop);
    const glm::mat4 want = worldOf(w.registry, character) * jointOf(w, character, "Upper");
    CHECK_MSG(matNear(second, want), "after it the prop is on the joint now called Upper, found by name again");
    CHECK_MSG(!matNear(first, second, 1e-3f), "which is the other joint");
    clearReloadDir();
}

static void testTheBoneAttachRoundTripsAndABadOneIsDropped() {
    entt::registry source;
    const auto entity = source.create();
    source.emplace<TagComponent>(entity, "Sword");
    source.emplace<TransformComponent>(entity);
    auto& attach = source.emplace<BoneAttachComponent>(entity);
    attach.skinned.id = 77;
    attach.joint = "Hand \"R\"";
    attach.offsetPosition = glm::vec3(0.5f, -1.0f, 2.0f);
    attach.offsetRotation = glm::vec3(0.25f, 0.5f, 0.75f);
    attach.offsetScale = glm::vec3(2.0f, 1.0f, 0.5f);

    std::ostringstream out;
    out << "{\n";
    ComponentCodec::Write(source, entity, out, "  ");
    out << "}\n";
    Json::Value node;
    std::string error;
    CHECK_MSG(Json::Parse(out.str(), node, error), "the written component is valid JSON: " + error);
    entt::registry loaded;
    const auto restored = loaded.create();
    ComponentCodec::Read(loaded, restored, node);
    CHECK_MSG(loaded.all_of<BoneAttachComponent>(restored), "it came back");
    if (loaded.all_of<BoneAttachComponent>(restored)) {
        const auto& back = loaded.get<BoneAttachComponent>(restored);
        CHECK_MSG(back.skinned.id == 77 && back.joint == "Hand \"R\"", "the target and the joint, escapes included");
        CHECK_MSG(back.offsetPosition == attach.offsetPosition && back.offsetRotation == attach.offsetRotation && back.offsetScale == attach.offsetScale, "and the offset");
    }

    // An entity with none writes no key; one with the default target writes none for it (a prefab's form).
    entt::registry bare;
    const auto flat = bare.create();
    bare.emplace<TransformComponent>(flat);
    std::ostringstream flatOut;
    ComponentCodec::Write(bare, flat, flatOut, "  ");
    CHECK_MSG(flatOut.str().find("BoneAttach") == std::string::npos, "no component, no key: a scene written before this is what it was");
    auto& plain = bare.emplace<BoneAttachComponent>(flat);
    plain.joint = "Hand";
    std::ostringstream plainOut;
    ComponentCodec::Write(bare, flat, plainOut, "  ");
    CHECK_MSG(plainOut.str().find("Skinned") == std::string::npos, "an attachment to the hierarchy parent writes no Skinned key");

    // Hostile input: not an object, a joint that is not a string, offsets that are not vectors, a target that is not a number.
    for (const char* text : {"{\"BoneAttach\": 7}", "{\"BoneAttach\": [1]}", "{\"BoneAttach\": {\"Joint\": 5, \"Position\": 3, \"Rotation\": \"x\", \"Scale\": [1, 2], \"Skinned\": \"me\"}}",
                             "{\"BoneAttach\": {\"Joint\": \"Hand\", \"Skinned\": -4}}"}) {
        Json::Value hostile;
        CHECK_MSG(Json::Parse(text, hostile, error), "the hostile text parses: " + error);
        entt::registry registry;
        const auto e = registry.create();
        ComponentCodec::Read(registry, e, hostile);
        if (!registry.all_of<BoneAttachComponent>(e)) continue; // a value that is not an object reads as nothing (below)
        const auto& got = registry.get<BoneAttachComponent>(e);
        CHECK_MSG(got.skinned.id == EntityIds::kNone, std::string("a target that is no id is no target: ") + text);
        CHECK_MSG(got.offsetPosition == glm::vec3(0.0f) && got.offsetRotation == glm::vec3(0.0f) && got.offsetScale == glm::vec3(1.0f),
                  std::string("an offset that is not a vector of three numbers is the default: ") + text);
        CHECK_MSG(got.joint == "Hand" || got.joint.empty(), std::string("a joint that is not a string is no joint: ") + text);
    }
    {
        Json::Value notObject;
        CHECK(Json::Parse("{\"BoneAttach\": 7}", notObject, error));
        entt::registry registry;
        const auto e = registry.create();
        registry.emplace<BoneAttachComponent>(e).joint = "left over";
        ComponentCodec::Read(registry, e, notObject);
        CHECK_MSG(!registry.all_of<BoneAttachComponent>(e), "a value that is not an object leaves no component");
    }
}

static std::string readSource(const char* path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

static void testTheFrameRunsTheSocketsAfterThePosesAndPutsThemBackBeforeTheTick() {
    // What no suite can construct is the app's own frame, so the order is held in its text, the way test_simdriver holds the tick's.
    const std::string app = readSource("src/core/SupersonicApp.cpp");
    CHECK_MSG(!app.empty(), "the app's source is readable from the working directory");
    const size_t sync = app.find("RenderSystem::SyncResources(m_registry");
    const size_t poses = app.find("AnimationSystem::EvaluatePoses(m_registry");
    const size_t apply = app.find("SocketSystem::Apply(m_registry");
    const size_t restore = app.find("SocketSystem::Restore(m_registry");
    const size_t simulate = app.find("m_driver.PreSimulate(");
    const size_t loop = app.find("while (!m_window->ShouldClose() && !Application::QuitRequested())");
    CHECK_MSG(sync != std::string::npos && poses != std::string::npos && apply != std::string::npos && restore != std::string::npos && simulate != std::string::npos && loop != std::string::npos, "every statement named is in the app");
    if (sync == std::string::npos || poses == std::string::npos || apply == std::string::npos || restore == std::string::npos || simulate == std::string::npos || loop == std::string::npos) return;
    CHECK_MSG(sync < poses && poses < apply, "the socket pass is after the poses, which are after SyncResources");
    CHECK_MSG(loop < restore && restore < simulate, "the matrices are put back at the top of the frame, before the tick can read one");
    CHECK_MSG(app.find("SocketSystem::Apply(m_registry", apply + 1) == std::string::npos && app.find("SocketSystem::Restore(m_registry", restore + 1) == std::string::npos, "each once");
}


// ---- The inspector's S18 sections, through a headless ImGui frame ----
//
// A frame of the real InspectorPanel over entities that carry the new components, with no window and no device. What can be read
// from outside the panel is what it drew (the vertices of the frame) and what it did to the entity: so the checks are that a section
// that is there makes more picture than the entity without it, that the warnings appear for what cannot work (a joint the skeleton
// does not have, a key past the run) and not for what can, and that a frame in which nobody touched anything leaves every number
// of every component as it was to the bit (the degrees-and-back of the offset rotation would not). Clicking its buttons needs a
// pointer on a real window: docs/planning/2026-12-18-s18-local-handoff.md.

// --- what the mutation pass found alive (S18 closing) -------------------------------------------------------------------
//
// Seams the cases above stepped over, each found by planting the defect (docs/planning/2026-12-18-s18-mutants/): a clip with no keys that plays once, a clip that is gone, a hitch past
// the lap limit counted, a Load that replaces what the clips held, the two ways a pass can be repeated without the other half, a chain at the bound, a target that is switched off, a
// rig with no pose, and a joint with no name.

static void testAClipWithNoKeysStillReportsItsFinishAndALostClipIsNotFinished() {
    clearReloadDir();
    installRig(kFixture, "assets/models/bender.bin");
    writeText(ClipEvents::SidecarPath(kReloadRig), R"({"events": [{"clip": "Twist", "time": 0.5, "name": "twist"}]})"); // Bend has no key at all

    entt::registry registry;
    AnimationLibrary library;
    const auto entity = makeAnimatedAt(registry, library, kReloadRig);
    auto& animator = registry.get<AnimatorComponent>(entity);
    animator.clipName = "Bend";
    animator.blendDuration = 0.0f;
    animator.loop = false;
    AnimationSystem::Advance(registry, library, 0.1f); // adopts Bend
    animator.time = 1.9f;
    AnimationSystem::Advance(registry, library, 0.25f);
    CHECK_MSG(animator.finished, "the clock reached the end of a clip with no key");
    CHECK_MSG(skeletalList(registry).size() == 1 && skeletalList(registry)[0].kind == AnimationEvent::SkeletalFinished, "and its finish is reported all the same");

    // The clip is gone (a name the rig does not have): there is nothing it could be finished of.
    animator.clipName = "Nonesuch";
    AnimationSystem::Advance(registry, library, 0.1f);
    CHECK_MSG(!animator.finished, "an animator whose clip does not exist is not finished");
    clearReloadDir();
}

static void testAHitchPastTheLapLimitIsCounted() {
    clearReloadDir();
    installRig(kFixture, "assets/models/bender.bin");
    writeText(ClipEvents::SidecarPath(kReloadRig), kBenderSidecar);

    entt::registry registry;
    AnimationLibrary library;
    const auto entity = makeAnimatedAt(registry, library, kReloadRig);
    auto& animator = registry.get<AnimatorComponent>(entity);
    animator.clipName = "Bend";
    animator.blendDuration = 0.0f;
    animator.loop = true;
    AnimationSystem::Advance(registry, library, 0.1f); // adopts Bend
    AnimationSystem::Advance(registry, library, 100.0f); // fifty laps of a two second clip in one frame
    const AnimationEvents* events = FindAnimationEvents(registry);
    CHECK_MSG(events != nullptr && events->dropped == 1u, "a frame that went round more often than the limit says so, once: " + std::to_string(events != nullptr ? events->dropped : 99u));
    CHECK_MSG(!skeletalList(registry).empty(), "and lists the keys of the laps it did count");
    clearReloadDir();
}

static size_t clipEventsLogLines() {
    size_t count = 0;
    for (const auto& entry : Log::Snapshot()) {
        if (entry.category == "ClipEvents") ++count;
    }
    return count;
}

static void testTheSidecarSaysWhatIsWrongWithItOnceAndAMissingOneSaysNothing() {
    std::vector<AnimationClip> clips(1);
    clips[0].name = "Bend";
    clips[0].duration = 2.0f;

    // Text that is not JSON gets ONE sentence saying so (and no second one about a list it never reached); JSON with no list gets its own.
    ClipEvents::ApplyResult result = ClipEvents::Apply("this is not json", clips);
    CHECK_MSG(result.warnings.size() == 1u && result.warnings[0].find("not JSON") != std::string::npos, "text that is not JSON is told so, once");
    result = ClipEvents::Apply("{}", clips);
    CHECK_MSG(result.warnings.size() == 1u && result.warnings[0].find("no \"events\" list") != std::string::npos, "JSON with no list is told so");

    // Two clips that share a name: a key goes to the first, as a lookup by name finds it.
    std::vector<AnimationClip> twins(2);
    twins[0].name = "Walk";
    twins[0].duration = 2.0f;
    twins[1].name = "Walk";
    twins[1].duration = 2.0f;
    ClipEvents::Apply(R"({"events": [{"clip": "Walk", "time": 1.0, "name": "k"}]})", twins);
    CHECK_MSG(twins[0].events.size() == 1u && twins[1].events.empty(), "a key goes to the first clip of its name");

    // A model with no sidecar says nothing at all (it is the ordinary case); one with a sidecar says what it attached.
    Log::Clear();
    ClipEvents::Load("assets/models/there_is_no_such_model.gltf", clips);
    CHECK_MSG(clipEventsLogLines() == 0u, "a missing sidecar is not worth a line");
    clearReloadDir();
    installRig(kFixture, "assets/models/bender.bin");
    writeText(ClipEvents::SidecarPath(kReloadRig), kBenderSidecar);
    Log::Clear();
    ClipEvents::Load(kReloadRig, clips);
    CHECK_MSG(clipEventsLogLines() >= 1u, "and a sidecar that is there says what it did");
    clearReloadDir();

    // A move whose sum is not a number (a clock near the top of a float, a delta as large) crosses nothing, for a loop as for a clip that plays once.
    const auto keys = keysAt({0.0f, 0.5f, 1.0f});
    ClipEvents::CrossResult huge;
    const auto got = crossed(keys, 2.0f, true, 3.0e38f, 3.0e38f, &huge);
    CHECK_MSG(got.empty() && !huge.truncated && !huge.reachedEnd, "an advance that overflows crosses nothing and is not a hitch");
}

static void testALoadReplacesWhatTheClipsHeld() {
    std::vector<AnimationClip> clips(1);
    clips[0].name = "Bend";
    clips[0].duration = 2.0f;
    clips[0].events.push_back({1.0f, "left over"});
    ClipEvents::Load("assets/models/there_is_no_such_model.gltf", clips); // no sidecar beside it
    CHECK_MSG(clips[0].events.empty(), "a Load with no sidecar leaves the clips with no keys, not with the ones they had");
}

static void testAPassRepeatedWithoutItsOtherHalfPutsNothingStaleBack() {
    SocketWorld w;
    const auto character = makeSkinnedAt(w, kFixture, glm::vec3(1.0f, 2.0f, 3.0f), 0.25f, "Bend", 0.9f);
    const auto prop = makeProp(w, character, "Upper", glm::vec3(0.0f, 0.5f, 0.0f));

    // A frame that never restored: Apply runs a second time after the next transform pass has rewritten the matrices. What it saves is THIS frame's, and a Restore
    // puts those back - not the first Apply's, which are a frame old.
    frameUpToSockets(w);
    SocketSystem::Apply(w.registry, w.library);
    w.registry.get<TransformComponent>(character).position = glm::vec3(9.0f, 2.0f, 3.0f);
    frameUpToSockets(w);
    const glm::mat4 passed = worldOf(w.registry, prop);
    SocketSystem::Apply(w.registry, w.library);
    CHECK_MSG(!matBits(worldOf(w.registry, prop), passed), "(the second Apply placed the prop)");
    SocketSystem::Restore(w.registry);
    CHECK_MSG(matBits(worldOf(w.registry, prop), passed), "a Restore after a repeated Apply gives back what the transform pass left, not the matrix of the frame before");

    // And the other way round: a second Restore, after the next transform pass, writes nothing at all.
    w.registry.get<TransformComponent>(character).position = glm::vec3(-4.0f, 2.0f, 3.0f);
    frameUpToSockets(w);
    const glm::mat4 fresh = worldOf(w.registry, prop);
    SocketSystem::Restore(w.registry);
    CHECK_MSG(matBits(worldOf(w.registry, prop), fresh), "a Restore with nothing applied since the last one leaves the new matrices alone");
}

static void testAChainAtTheBoundIsPlacedAndOneLongerIsNot() {
    for (const int length : {64, 65}) {
        SocketWorld w;
        EntityIds::Attach(w.registry);
        const auto root = makeSkinnedAt(w, kFixture, glm::vec3(0.0f), 0.0f, "Bend", 0.5f);
        EntityIds::Assign(w.registry, root);
        entt::entity previous = root;
        for (int i = 0; i < length; ++i) {
            const auto link = makeSkinnedAt(w, kFixture, glm::vec3(0.0f), 0.0f, "Bend", 0.5f);
            EntityIds::Assign(w.registry, link);
            auto& attach = w.registry.emplace<BoneAttachComponent>(link);
            attach.joint = "Upper";
            attach.skinned.id = EntityIds::Of(w.registry, previous);
            previous = link;
        }
        frameUpToSockets(w);
        const SocketResult result = SocketSystem::Apply(w.registry, w.library);
        if (length == 64) {
            CHECK_MSG(result.attached == 64u && result.unresolved == 0u, "a chain of 64 sockets is the longest that is followed: " + std::to_string(result.attached) + " placed, " + std::to_string(result.unresolved) + " not");
        } else {
            CHECK_MSG(result.unresolved == 1u && result.attached == 64u, "one longer is cut at the bound, once, and the rest are placed: " + std::to_string(result.attached) + " placed, " + std::to_string(result.unresolved) + " not");
        }
    }
}

static size_t socketLogLines() {
    size_t count = 0;
    for (const auto& entry : Log::Snapshot()) {
        if (entry.category == "SocketSystem" && entry.message.find("cannot be attached") != std::string::npos) ++count;
    }
    return count;
}

static void testASocketThatCannotBePlacedIsNamedOnceUntilItResolvesOrIsTakenOff() {
    SocketWorld w;
    const auto character = makeSkinnedAt(w, kFixture, glm::vec3(1.0f, 0.0f, 0.0f), 0.0f, "Bend", 0.5f);
    makeProp(w, character, "Upper"); // one that works, so the pass has attachments to look after on every frame
    const auto bad = makeProp(w, character, "Elbow"); // a joint the rig does not have
    frameUpToSockets(w);
    Log::Clear();
    SocketSystem::Apply(w.registry, w.library);
    SocketSystem::Apply(w.registry, w.library);
    CHECK_MSG(socketLogLines() == 1u, "a socket that cannot be placed is named once, not on every frame: " + std::to_string(socketLogLines()));

    // It gets a joint that exists: placed, and forgotten. Broken again, it is named again.
    w.registry.get<BoneAttachComponent>(bad).joint = "Upper";
    SocketSystem::Apply(w.registry, w.library);
    CHECK_MSG(socketLogLines() == 1u, "(resolved: nothing new to say)");
    w.registry.get<BoneAttachComponent>(bad).joint = "Elbow";
    SocketSystem::Apply(w.registry, w.library);
    CHECK_MSG(socketLogLines() == 2u, "and when it breaks again it is named again: " + std::to_string(socketLogLines()));

    // Taken off and put back failing, it is a new story too.
    w.registry.remove<BoneAttachComponent>(bad);
    SocketSystem::Apply(w.registry, w.library);
    w.registry.emplace<BoneAttachComponent>(bad).joint = "Elbow";
    SocketSystem::Apply(w.registry, w.library);
    CHECK_MSG(socketLogLines() == 3u, "an attachment removed and added back is named again: " + std::to_string(socketLogLines()));
}

static void testASocketIsPlacedAfterTheNearestAttachmentThatPlacesItsTarget() {
    // x follows b; b is a hierarchy child of a (and carries a socket of its own, on the root); a is on the root too. x depends on b, the NEAREST of the two attachments on its
    // target's way up, and not on a: placed after a and before b it would hang from the matrix b had before it was moved.
    SocketWorld w;
    EntityIds::Attach(w.registry);
    const auto root = makeSkinnedAt(w, kFixture, glm::vec3(0.0f), 0.0f, "Bend", 0.5f);
    const auto a = makeSkinnedAt(w, kFixture, glm::vec3(1.0f, 0.0f, 0.0f), 0.0f, "Bend", 0.5f);
    const auto b = makeSkinnedAt(w, kFixture, glm::vec3(0.0f, 1.0f, 0.0f), 0.0f, "Bend", 0.5f);
    const auto x = makeSkinnedAt(w, kFixture, glm::vec3(0.0f, 0.0f, 1.0f), 0.0f, "Bend", 0.5f);
    for (const auto e : {root, a, b, x}) EntityIds::Assign(w.registry, e);
    w.registry.emplace<HierarchyComponent>(b, a);
    const auto attach = [&](entt::entity e, entt::entity target) {
        auto& component = w.registry.emplace<BoneAttachComponent>(e);
        component.joint = "Upper";
        component.skinned.id = EntityIds::Of(w.registry, target);
    };
    attach(a, root);
    attach(b, root);
    attach(x, b); // made last: the storage lists it first
    frameUpToSockets(w);
    const SocketResult result = SocketSystem::Apply(w.registry, w.library);
    CHECK_MSG(result.attached == 3u && result.unresolved == 0u, "all three are placed");
    CHECK_MSG(matNear(worldOf(w.registry, x), worldOf(w.registry, b) * jointOf(w, b, "Upper")), "x hangs from where b IS after it was placed");
}

static void testManyIndependentSocketsDoNotUseUpTheBoundOfAChain() {
    SocketWorld w;
    EntityIds::Attach(w.registry);
    const auto root = makeSkinnedAt(w, kFixture, glm::vec3(0.0f), 0.0f, "Bend", 0.5f);
    EntityIds::Assign(w.registry, root);
    const auto attach = [&](entt::entity e, entt::entity target) {
        auto& component = w.registry.emplace<BoneAttachComponent>(e);
        component.joint = "Upper";
        component.skinned.id = EntityIds::Of(w.registry, target);
    };
    const auto first = makeSkinnedAt(w, kFixture, glm::vec3(0.0f), 0.0f, "Bend", 0.5f);
    EntityIds::Assign(w.registry, first);
    attach(first, root);
    const auto second = makeSkinnedAt(w, kFixture, glm::vec3(0.0f), 0.0f, "Bend", 0.5f);
    EntityIds::Assign(w.registry, second);
    attach(second, first); // a pair that depends on one another, made BEFORE the crowd, so the pass meets the crowd first
    for (int i = 0; i < 70; ++i) {
        const auto lone = makeSkinnedAt(w, kFixture, glm::vec3(0.0f), 0.0f, "Bend", 0.5f);
        EntityIds::Assign(w.registry, lone);
        attach(lone, root);
    }
    frameUpToSockets(w);
    const SocketResult result = SocketSystem::Apply(w.registry, w.library);
    CHECK_MSG(result.attached == 72u && result.unresolved == 0u, "seventy lone sockets and a pair are all placed, however many were met first: " + std::to_string(result.attached) + " placed, " + std::to_string(result.unresolved) + " not");
}

static void testAChildWithNoTransformIsLeftAloneAndTheRestStillFollows() {
    SocketWorld w;
    const auto character = makeSkinnedAt(w, kFixture, glm::vec3(1.0f, 2.0f, 3.0f), 0.25f, "Bend", 0.9f);
    const auto prop = makeProp(w, character, "Upper");
    const auto bare = w.registry.create(); // a group with no transform of its own, hanging under the prop
    w.registry.emplace<HierarchyComponent>(bare, prop);
    const auto child = w.registry.create();
    w.registry.emplace<TransformComponent>(child).position = glm::vec3(0.0f, 1.0f, 0.0f);
    w.registry.emplace<HierarchyComponent>(child, prop);
    frameUpToSockets(w);
    const SocketResult result = SocketSystem::Apply(w.registry, w.library);
    CHECK_MSG(result.attached == 1u && w.registry.all_of<WorldTransformComponent>(child), "the prop is placed and nothing is asked of the entity with no transform");
    CHECK_MSG(matNear(worldOf(w.registry, child), worldOf(w.registry, prop) * w.registry.get<TransformComponent>(child).getModelMatrix()), "and the child that has one follows");
    CHECK_MSG(!w.registry.all_of<WorldTransformComponent>(bare), "(the bare one got no world matrix from it)");
    SocketSystem::Restore(w.registry);
}

static void testASocketIsNotPlacedOnASwitchedOffTargetOrARigWithNoPoseYet() {
    SocketWorld w;
    EntityIds::Attach(w.registry);
    const auto character = makeSkinnedAt(w, kFixture, glm::vec3(2.0f, 0.0f, 0.0f), 0.0f, "Bend", 0.5f);
    EntityIds::Assign(w.registry, character);
    const auto prop = makeProp(w, entt::null, "Upper"); // not its child: only the id ties them
    w.registry.get<BoneAttachComponent>(prop).skinned.id = EntityIds::Of(w.registry, character);
    frameUpToSockets(w);
    const glm::mat4 before = worldOf(w.registry, prop);

    CHECK(Activation::SetActive(w.registry, character, false));
    SocketResult result = SocketSystem::Apply(w.registry, w.library);
    CHECK_MSG(result.attached == 0u && result.unresolved == 1u && matBits(worldOf(w.registry, prop), before), "a prop does not follow a character that is switched off, and says it could not");
    CHECK(Activation::SetActive(w.registry, character, true));

    // A rig that has no pose yet (the first frame, before any evaluation): the joint matrices are not there, and the prop stays where it is.
    w.registry.get<SkinnedMeshComponent>(character).jointMatrices.clear();
    result = SocketSystem::Apply(w.registry, w.library);
    CHECK_MSG(result.attached == 0u && result.unresolved == 1u && matBits(worldOf(w.registry, prop), before), "nor does it follow a rig that has no pose yet");

    // A joint with no name is never found by an empty one.
    Skeleton unnamed;
    unnamed.joints.resize(1);
    CHECK_EQ(SocketSystem::FindJoint(unnamed, ""), -1);
    unnamed.joints[0].name = "Hand";
    CHECK_EQ(SocketSystem::FindJoint(unnamed, "Hand"), 0);
}

static void testAPickerListsEveryJointAndSaysWhichOnesANameCanReach() {
    // The Inspector's joint combo drew `Selectable(joint.name)` for every joint: a joint with no name was an empty label (nothing to
    // see or click, and clicking it wrote "", which names nothing), and two joints of one name were two widgets of one ImGui id
    // that both showed as selected. A socket finds a joint by NAME and the first of a name wins, so what a person can reach is
    // what FindJoint finds: the rest are listed under a label that says why, and cannot be chosen.
    Skeleton skeleton;
    skeleton.joints.resize(5);
    const char* const names[5] = {"Root", "Hand", "", "Hand", "Root"};
    for (size_t i = 0; i < 5; ++i) skeleton.joints[i].name = names[i];
    std::vector<SocketSystem::JointChoice> choices;
    for (size_t i = 0; i < 5; ++i) choices.push_back(SocketSystem::DescribeJoint(skeleton, i));

    CHECK_MSG(choices[0].targetable && choices[0].label == "Root", "the first Root is chosen by its name");
    CHECK_MSG(choices[1].targetable && choices[1].label == "Hand", "and so is the first Hand");
    CHECK_MSG(!choices[2].targetable && choices[2].label.find("unnamed") != std::string::npos && choices[2].label.find('2') != std::string::npos,
              "a joint with no name cannot be chosen (an empty name finds nothing) and is listed as unnamed, by its number: '" + choices[2].label + "'");
    CHECK_MSG(!choices[3].targetable && choices[3].label != "Hand" && choices[3].label.find("Hand") != std::string::npos,
              "a second Hand cannot be chosen (the name finds the first) and says it is not the first: '" + choices[3].label + "'");
    CHECK_MSG(!choices[4].targetable && choices[4].label != "Root", "nor can a second Root");
    for (size_t a = 0; a < 5; ++a) {
        for (size_t b = a + 1; b < 5; ++b) CHECK_MSG(choices[a].label != choices[b].label, "no two joints are listed under one label (one label is one ImGui id): " + std::to_string(a) + " and " + std::to_string(b));
    }
    for (size_t i = 0; i < 5; ++i) {
        CHECK_MSG(choices[i].targetable == (!skeleton.joints[i].name.empty() && SocketSystem::FindJoint(skeleton, skeleton.joints[i].name) == static_cast<int>(i)),
                  "targetable is exactly 'the name finds this joint': " + std::to_string(i));
    }
    CHECK_MSG(!SocketSystem::DescribeJoint(skeleton, 5).targetable && SocketSystem::DescribeJoint(skeleton, 5).label == "(no joint 5)", "an index past the joints is not read (no joint, no name), and is not chosen");
}

struct HeadlessInspectorContext {
    HeadlessInspectorContext() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 4000.0f); // tall, so that no section of one entity is scrolled out of the picture
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
    }
    ~HeadlessInspectorContext() { ImGui::DestroyContext(); }
    HeadlessInspectorContext(const HeadlessInspectorContext&) = delete;
    HeadlessInspectorContext& operator=(const HeadlessInspectorContext&) = delete;
};

// The vertices of the third frame of the inspector over `selected` (the first frames of a window are sized and hidden).
static size_t inspectorPicture(InspectorPanel& panel, entt::registry& registry, entt::entity selected) {
    size_t vertices = 0;
    for (int frame = 0; frame < 3; ++frame) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(700.0f, 3900.0f));
        panel.OnImGuiRender(registry, selected);
        ImGui::Render();
        const ImDrawData* data = ImGui::GetDrawData();
        vertices = 0;
        for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) vertices += static_cast<size_t>(data->CmdLists[list]->VtxBuffer.Size);
    }
    return vertices;
}

static void testTheInspectorDrawsTheSocketTheSpriteEventsAndTheRunningTweens() {
    HeadlessInspectorContext context;
    SocketWorld w;
    InspectorPanel panel;
    panel.SetAnimationLibrary(&w.library);

    const auto character = makeSkinnedAt(w, kFixture, glm::vec3(0.0f), 0.0f, "Bend", 1.0f);
    AnimationSystem::SyncSkeletons(w.registry, w.library);
    CHECK_MSG(w.registry.all_of<SkinnedMeshComponent>(character), "the character has its rig");

    // --- A socket ---
    const auto bare = w.registry.create();
    w.registry.emplace<TagComponent>(bare, "Prop");
    w.registry.emplace<TransformComponent>(bare);
    const size_t withoutSocket = inspectorPicture(panel, w.registry, bare);
    CHECK_MSG(withoutSocket > 0, "the inspector drew the entity");

    auto& attach = w.registry.emplace<BoneAttachComponent>(bare);
    attach.joint = "Upper";
    attach.offsetPosition = glm::vec3(0.1f, 0.2f, 0.3f);
    attach.offsetRotation = glm::vec3(0.3f, 1.1f, -0.7f); // not a number that comes back from degrees as itself
    attach.offsetScale = glm::vec3(1.0f, 2.0f, 0.5f);
    w.registry.emplace<HierarchyComponent>(bare, character);
    const BoneAttachComponent before = attach;
    const size_t withSocket = inspectorPicture(panel, w.registry, bare);
    CHECK_MSG(withSocket > withoutSocket + 100, "a Bone Attach section is drawn (" + std::to_string(withSocket) + " vertices against " + std::to_string(withoutSocket) + ")");
    {
        const auto& after = w.registry.get<BoneAttachComponent>(bare);
        CHECK_MSG(after.joint == before.joint && after.skinned.id == before.skinned.id, "a frame nobody touched leaves the joint and the target as they were");
        CHECK_MSG(std::memcmp(&after.offsetPosition, &before.offsetPosition, sizeof(glm::vec3)) == 0 &&
                      std::memcmp(&after.offsetRotation, &before.offsetRotation, sizeof(glm::vec3)) == 0 &&
                      std::memcmp(&after.offsetScale, &before.offsetScale, sizeof(glm::vec3)) == 0,
                  "and the three offsets to the bit (the rotation goes through degrees on the screen and is written back only when edited)");
    }
    // A joint the skeleton does not have is said so; one it has is not.
    w.registry.get<BoneAttachComponent>(bare).joint = "Nowhere";
    const size_t unknownJoint = inspectorPicture(panel, w.registry, bare);
    CHECK_MSG(unknownJoint > withSocket, "a joint the rig does not have draws a warning the real one does not (" + std::to_string(unknownJoint) + " against " + std::to_string(withSocket) + ")");
    CHECK_MSG(w.registry.get<BoneAttachComponent>(bare).joint == "Nowhere", "and the name is kept, not snapped to another");
    // With no target at all the combo is a text box and a line saying so: still a section, still not an edit.
    w.registry.remove<HierarchyComponent>(bare);
    w.registry.get<BoneAttachComponent>(bare).joint = "Upper";
    const size_t noTarget = inspectorPicture(panel, w.registry, bare);
    CHECK_MSG(noTarget > withoutSocket && w.registry.get<BoneAttachComponent>(bare).joint == "Upper", "with no skinned entity to follow the section still draws, and keeps the joint name");
    // An id that names nothing is said so and is kept.
    w.registry.get<BoneAttachComponent>(bare).skinned.id = 7777;
    const size_t byId = inspectorPicture(panel, w.registry, bare);
    CHECK_MSG(byId > withoutSocket && w.registry.get<BoneAttachComponent>(bare).skinned.id == 7777, "an id that names no entity draws, and stays as typed");

    // --- A flipbook's events ---
    const auto sprite = w.registry.create();
    w.registry.emplace<TagComponent>(sprite, "Strip");
    w.registry.emplace<TransformComponent>(sprite);
    w.registry.emplace<MaterialComponent>(sprite);
    auto& flip = w.registry.emplace<SpriteAnimationComponent>(sprite);
    flip.columns = 4;
    flip.rows = 1;
    const size_t noTrack = inspectorPicture(panel, w.registry, sprite);
    CHECK_MSG(!w.registry.all_of<SpriteEventsComponent>(sprite), "drawing a flipbook makes no event list");
    auto& track = w.registry.emplace<SpriteEventsComponent>(sprite);
    track.events = {SpriteEventKey{1, "step"}, SpriteEventKey{3, "land"}};
    const size_t twoKeys = inspectorPicture(panel, w.registry, sprite);
    CHECK_MSG(twoKeys > noTrack + 50, "two keys draw two rows (" + std::to_string(twoKeys) + " against " + std::to_string(noTrack) + ")");
    w.registry.get<SpriteEventsComponent>(sprite).events[1].frame = 9; // past a run of four cells
    const size_t pastTheRun = inspectorPicture(panel, w.registry, sprite);
    CHECK_MSG(pastTheRun > twoKeys, "a key past the run draws its warning (" + std::to_string(pastTheRun) + " against " + std::to_string(twoKeys) + ")");
    {
        const auto& kept = w.registry.get<SpriteEventsComponent>(sprite).events;
        CHECK_MSG(kept.size() == 2 && kept[0].frame == 1 && kept[0].name == "step" && kept[1].frame == 9 && kept[1].name == "land", "a frame nobody touched leaves the keys as they were, the one past the run unclamped");
    }

    // --- Tweens that are running ---
    const auto tweened = w.registry.create();
    w.registry.emplace<TagComponent>(tweened, "Mover");
    w.registry.emplace<TransformComponent>(tweened);
    const size_t noTween = inspectorPicture(panel, w.registry, tweened);
    w.registry.emplace<TweenComponent>(tweened);
    CHECK_MSG(inspectorPicture(panel, w.registry, tweened) == noTween, "an empty tween list draws nothing");
    auto& tweens = w.registry.get<TweenComponent>(tweened);
    Tween first;
    first.id = 1;
    first.target = TweenTarget::Position;
    first.easing = 23;
    first.loop = TweenLoop::PingPong;
    first.duration = 2.0f;
    first.elapsed = 0.75f;
    Tween second;
    second.id = 2;
    second.target = TweenTarget::StateValue;
    second.name = "phase";
    second.duration = 1.0f;
    tweens.tweens = {first, second};
    tweens.nextId = 3;
    const size_t running = inspectorPicture(panel, w.registry, tweened);
    CHECK_MSG(running > noTween + 100, "two running tweens are listed (" + std::to_string(running) + " against " + std::to_string(noTween) + ")");
    CHECK_MSG(tweens.tweens.size() == 2 && tweens.tweens[0].elapsed == 0.75f && tweens.nextId == 3 && tweens.tweens[1].name == "phase", "and listing them changes none");
    // A tween whose numbers are out of range of the tables is shown, not indexed past them.
    tweens.tweens[0].target = static_cast<TweenTarget>(200);
    tweens.tweens[0].loop = static_cast<TweenLoop>(200);
    tweens.tweens[0].easing = 4000000000u;
    CHECK_MSG(inspectorPicture(panel, w.registry, tweened) > noTween, "a tween with numbers no table has still draws");
}

// --- HK2, step 1: where a switched-to clip starts -------------------------------------------------------------------

// An entity playing `clip` of the fixture (Bend is 2 s, Twist 1.2 s), adopted by one advance so that the next change of clipName is a switch. No cross-fade unless asked.
static entt::entity playingAt(entt::registry& registry, AnimationLibrary& library, const char* clip, float time) {
    const auto entity = makeAnimatedAt(registry, library, kFixture);
    auto& animator = registry.get<AnimatorComponent>(entity);
    animator.clipName = clip;
    animator.blendDuration = 0.0f;
    animator.speed = 0.0f; // the clock stands still, so the start time is read exactly
    animator.time = time;
    AnimationSystem::Advance(registry, library, 0.1f);
    return entity;
}

// Switches to `clip` and advances once (a zero delta returns before a switch is seen, so it is not zero).
static float switchedTo(entt::registry& registry, AnimationLibrary& library, entt::entity entity, const char* clip) {
    registry.get<AnimatorComponent>(entity).clipName = clip;
    AnimationSystem::Advance(registry, library, 0.01f);
    return registry.get<AnimatorComponent>(entity).time;
}

static void testASwitchStartsAtThePhaseItIsAskedFor() {
    {
        entt::registry registry;
        AnimationLibrary library;
        const auto entity = playingAt(registry, library, "Twist", 0.3f);
        registry.get<AnimatorComponent>(entity).startPhase = 0.5f;
        CHECK_EQ(switchedTo(registry, library, entity, "Bend"), 1.0f);
    }
    {
        // The control: at the defaults a switch starts at zero, as it always did.
        entt::registry registry;
        AnimationLibrary library;
        const auto entity = playingAt(registry, library, "Twist", 0.3f);
        CHECK_EQ(switchedTo(registry, library, entity, "Bend"), 0.0f);
    }
    {
        // The clock runs on from the phase: with a speed of 1 the same switch reads the phase plus the advance.
        entt::registry registry;
        AnimationLibrary library;
        const auto entity = playingAt(registry, library, "Twist", 0.3f);
        auto& animator = registry.get<AnimatorComponent>(entity);
        animator.startPhase = 0.5f;
        animator.speed = 1.0f;
        CHECK_NEAR(switchedTo(registry, library, entity, "Bend"), 1.01f);
    }
    {
        // A cross-fade starts the incoming clip at the phase and keeps the outgoing one where it was.
        entt::registry registry;
        AnimationLibrary library;
        const auto entity = playingAt(registry, library, "Twist", 0.3f);
        auto& animator = registry.get<AnimatorComponent>(entity);
        animator.startPhase = 0.25f;
        animator.blendDuration = 0.5f;
        CHECK_EQ(switchedTo(registry, library, entity, "Bend"), 0.5f);
        CHECK_EQ(animator.blendFromTime, 0.3f);
        CHECK_MSG(animator.blendRemaining > 0.0f && animator.blendFromClip == "Twist", "the fade is running");
    }
}

// A switch from Twist to Bend (2 s) with this phase and loop flag.
static float startOfBendAt(float phase, bool loop) {
    entt::registry registry;
    AnimationLibrary library;
    const auto entity = playingAt(registry, library, "Twist", 0.3f);
    auto& animator = registry.get<AnimatorComponent>(entity);
    animator.startPhase = phase;
    animator.loop = loop;
    return switchedTo(registry, library, entity, "Bend");
}

static void testAStartPhaseOutsideItsRangeWrapsOrClamps() {
    CHECK_EQ(startOfBendAt(1.25f, true), 0.5f);
    CHECK_EQ(startOfBendAt(-0.25f, true), 1.5f);
    CHECK_EQ(startOfBendAt(1.0f, true), 0.0f); // the end of a loop is its beginning
    CHECK_EQ(startOfBendAt(1.25f, false), 2.0f);
    CHECK_EQ(startOfBendAt(-0.25f, false), 0.0f);
    CHECK_EQ(startOfBendAt(1.0f, false), 2.0f);
    CHECK_EQ(startOfBendAt(std::numeric_limits<float>::quiet_NaN(), true), 0.0f);
    CHECK_EQ(startOfBendAt(std::numeric_limits<float>::infinity(), false), 0.0f);
}

static void testAKeptPhaseCarriesTheOutgoingClipsPhase() {
    {
        entt::registry registry;
        AnimationLibrary library;
        const auto entity = playingAt(registry, library, "Bend", 1.0f); // half way through 2 s
        registry.get<AnimatorComponent>(entity).keepPhase = true;
        CHECK_NEAR(switchedTo(registry, library, entity, "Twist"), 0.6f); // half way through 1.2 s
        CHECK_NEAR(switchedTo(registry, library, entity, "Bend"), 1.0f);  // and back
    }
    {
        // Kept, it wins over the start phase; and a cross-fade keeps the outgoing time, so both clips start in step.
        entt::registry registry;
        AnimationLibrary library;
        const auto entity = playingAt(registry, library, "Bend", 0.5f);
        auto& animator = registry.get<AnimatorComponent>(entity);
        animator.keepPhase = true;
        animator.startPhase = 0.9f;
        animator.blendDuration = 0.5f;
        CHECK_NEAR(switchedTo(registry, library, entity, "Twist"), 0.3f); // a quarter of 1.2 s
        CHECK_EQ(animator.blendFromTime, 0.5f);
        // Interrupted while fading, the phase kept is the winning clip's (the incoming one's) own.
        CHECK_NEAR(switchedTo(registry, library, entity, "Bend"), 0.5f);
    }
    {
        // An outgoing name the rig does not have has no phase to keep: the start phase applies.
        entt::registry registry;
        AnimationLibrary library;
        const auto entity = playingAt(registry, library, "Nope", 0.7f);
        auto& animator = registry.get<AnimatorComponent>(entity);
        animator.keepPhase = true;
        animator.startPhase = 0.5f;
        CHECK_EQ(switchedTo(registry, library, entity, "Bend"), 1.0f);
        // And a new name the rig does not have starts at zero (there is no duration to take a phase of).
        CHECK_EQ(switchedTo(registry, library, entity, "Gone"), 0.0f);
    }
}

static void testTheFirstAdoptionKeepsATimeAGameSet() {
    entt::registry registry;
    AnimationLibrary library;
    const auto entity = makeAnimatedAt(registry, library, kFixture);
    auto& animator = registry.get<AnimatorComponent>(entity);
    animator.clipName = "Bend";
    animator.startPhase = 0.5f;
    animator.keepPhase = true;
    animator.time = 0.3f;
    AnimationSystem::Advance(registry, library, 0.1f);
    CHECK_NEAR(animator.time, 0.4f);
}

// --- HK2, step 2: a joint's world transform, and an emitter at it -----------------------------------------------------

static bool vecNear(const glm::vec3& a, const glm::vec3& b, float tolerance = 1e-3f) { return glm::length(a - b) <= tolerance; }

static void testAJointsWorldTransformIsWhatASocketPropGets() {
    SocketWorld w;
    const auto character = makeSkinnedAt(w, kFixture, glm::vec3(10.0f, 1.0f, -2.0f), 0.5f, "Bend", 1.0f);
    const auto prop = makeProp(w, character, "Upper", glm::vec3(0.1f, 0.2f, 0.3f));
    auto& attach = w.registry.get<BoneAttachComponent>(prop);
    attach.offsetRotation = glm::vec3(0.2f, 0.0f, 0.1f);
    attach.offsetScale = glm::vec3(1.0f, 2.0f, 1.0f);
    frameUpToSockets(w);

    const auto byName = SocketSystem::JointWorld(w.registry, w.library, character, "Upper", SocketSystem::OffsetMatrix(attach));
    const Skeleton* rig = w.library.GetSkeleton(w.registry.get<SkinnedMeshComponent>(character).skeletonID);
    const auto byIndex = SocketSystem::JointWorld(w.registry, w.library, character, SocketSystem::FindJoint(*rig, "Upper"), SocketSystem::OffsetMatrix(attach));
    CHECK_MSG(byName.has_value() && byIndex.has_value(), "the joint is found by name and by index");
    SocketSystem::Apply(w.registry, w.library);
    if (byName) CHECK_MSG(matBits(*byName, worldOf(w.registry, prop)), "the query is what Apply gives a prop with the same offset: got " + matText(*byName) + "wanted " + matText(worldOf(w.registry, prop)));
    if (byName && byIndex) CHECK_MSG(matBits(*byName, *byIndex), "and by index the same");
    SocketSystem::Restore(w.registry);

    // With no offset, it is world * joint.
    const auto bare = SocketSystem::JointWorld(w.registry, w.library, character, "Lower");
    CHECK_MSG(bare && matNear(*bare, worldOf(w.registry, character) * jointOf(w, character, "Lower")), "no offset is the joint itself");

    // The pose it reads is the LAST evaluated one: moving the clock without evaluating changes nothing, evaluating does.
    w.registry.get<AnimatorComponent>(character).time = 0.4f;
    const auto stale = SocketSystem::JointWorld(w.registry, w.library, character, "Upper");
    AnimationSystem::EvaluatePoses(w.registry, w.library);
    const auto fresh = SocketSystem::JointWorld(w.registry, w.library, character, "Upper");
    CHECK_MSG(byName && stale && fresh && matNear(*stale, *byName * glm::inverse(SocketSystem::OffsetMatrix(attach))), "one frame behind: it reads the pose last composed");
    CHECK_MSG(stale && fresh && !matNear(*stale, *fresh, 1e-3f), "and the next pose is another place");
}

static size_t jointLogLines(const std::string& what) {
    size_t count = 0;
    for (const auto& entry : Log::Snapshot()) {
        if (entry.category == "SocketSystem" && entry.message.find(what) != std::string::npos) ++count;
    }
    return count;
}

static void testAJointThatIsNotThereAnswersNothingAndIsNamedOnce() {
    SocketWorld w;
    const auto character = makeSkinnedAt(w, kFixture, glm::vec3(0.0f), 0.0f, "Bend", 1.0f);
    const auto bystander = w.registry.create();
    w.registry.emplace<TransformComponent>(bystander);
    frameUpToSockets(w);
    Log::Clear();
    for (int i = 0; i < 3; ++i) CHECK(!SocketSystem::JointWorld(w.registry, w.library, character, "Nowhere").has_value());
    CHECK_MSG(jointLogLines("Nowhere") == 1u, "a joint that is not there is named once: " + std::to_string(jointLogLines("Nowhere")));
    for (int i = 0; i < 2; ++i) CHECK(!SocketSystem::JointWorld(w.registry, w.library, character, 7).has_value());
    CHECK_MSG(jointLogLines("7") == 1u, "and an index past the rig is too");
    CHECK(!SocketSystem::JointWorld(w.registry, w.library, character, -1).has_value());
    CHECK(!SocketSystem::JointWorld(w.registry, w.library, bystander, "Upper").has_value());   // no rig
    CHECK(!SocketSystem::JointWorld(w.registry, w.library, entt::null, "Upper").has_value());
    w.registry.emplace<InactiveComponent>(character);
    CHECK_MSG(!SocketSystem::JointWorld(w.registry, w.library, character, "Upper").has_value(), "a switched-off entity has no joint to ask for");
    w.registry.remove<InactiveComponent>(character);
    CHECK(SocketSystem::JointWorld(w.registry, w.library, character, "Upper").has_value());
}

// An entity with an emitter that spawns one particle where it is, at no speed but the engine's own drift.
static void addBurstEmitter(SocketWorld& w, entt::entity entity) {
    auto& emitter = w.registry.emplace<ParticleEmitterComponent>(entity);
    emitter.maxParticles = 1;
    emitter.emitRate = 0.0f;
    emitter.velocityRange = glm::vec3(0.0f);
    ParticleSystem::Burst(emitter, 1);
}

// Where the emitter's particle was born (the tiny step moves it by under a tenth of a millimetre).
static glm::vec3 bornAt(SocketWorld& w, entt::entity entity, const AnimationLibrary* library) {
    ParticleSystem::Update(w.registry, 1.0e-5f, library);
    const auto& emitter = w.registry.get<ParticleEmitterComponent>(entity);
    if (emitter.particles.empty() || !emitter.particles[0].active) return glm::vec3(1.0e6f);
    return emitter.particles[0].position;
}

static void testAnEmitterOnASocketSpawnsAtTheJoint() {
    for (const bool childOfProp : {false, true}) {
        SocketWorld w;
        const auto character = makeSkinnedAt(w, kFixture, glm::vec3(10.0f, 0.0f, 0.0f), 0.5f, "Bend", 1.0f);
        const auto prop = makeProp(w, character, "Upper", glm::vec3(0.1f, 0.2f, 0.3f));
        entt::entity source = prop;
        if (childOfProp) {
            source = w.registry.create();
            w.registry.emplace<TransformComponent>(source).position = glm::vec3(0.0f, 0.5f, 0.0f);
            w.registry.emplace<HierarchyComponent>(source, prop);
        }
        addBurstEmitter(w, source);
        frameUpToSockets(w);

        const glm::mat4 socket = worldOf(w.registry, character) * jointOf(w, character, "Upper") * SocketSystem::OffsetMatrix(w.registry.get<BoneAttachComponent>(prop));
        const glm::mat4 local = childOfProp ? w.registry.get<TransformComponent>(source).getModelMatrix() : glm::mat4(1.0f);
        const glm::vec3 want = glm::vec3((socket * local)[3]);
        const glm::vec3 got = bornAt(w, source, &w.library);
        CHECK_MSG(vecNear(got, want), std::string(childOfProp ? "a child of a socket prop" : "a socket prop") + " spawns at the joint: got " +
                                          std::to_string(got.x) + "," + std::to_string(got.y) + "," + std::to_string(got.z) + " wanted " +
                                          std::to_string(want.x) + "," + std::to_string(want.y) + "," + std::to_string(want.z));

        // The control, and the gap this closes: with no library the emitter is placed by its transforms, nowhere near the joint.
        auto& emitter = w.registry.get<ParticleEmitterComponent>(source);
        ParticleSystem::ResetRuntime(emitter);
        ParticleSystem::Burst(emitter, 1);
        CHECK_MSG(!vecNear(bornAt(w, source, nullptr), want, 1.0f), "without the library it is at the transforms' place, as it was");
    }
}

// The app's order: a tick makes the muzzle flash AFTER the frame's transform pass has run, and the particle update comes before the next
// one, so a prop (or what hangs under it) has no world matrix yet. It must still be born at the joint, not at its own transforms.
static void testASocketEmitterMadeThisFrameSpawnsAtTheJoint() {
    for (const int shape : {0, 1, 2}) {   // the prop itself; a child of an existing prop; a child made with its prop
        SocketWorld w;
        const auto character = makeSkinnedAt(w, kFixture, glm::vec3(10.0f, 0.0f, 0.0f), 0.5f, "Bend", 1.0f);
        entt::entity prop = entt::null;
        if (shape == 1) prop = makeProp(w, character, "Upper", glm::vec3(0.1f, 0.2f, 0.3f));
        frameUpToSockets(w);
        if (shape != 1) prop = makeProp(w, character, "Upper", glm::vec3(0.1f, 0.2f, 0.3f));
        entt::entity source = prop;
        if (shape != 0) {
            source = w.registry.create();
            w.registry.emplace<TransformComponent>(source).position = glm::vec3(0.0f, 0.5f, 0.0f);
            w.registry.emplace<HierarchyComponent>(source, prop);
        }
        addBurstEmitter(w, source);
        CHECK_MSG(!w.registry.all_of<WorldTransformComponent>(source), "this case is nothing if the new entity has a world matrix");

        const glm::mat4 socket = worldOf(w.registry, character) * jointOf(w, character, "Upper") * SocketSystem::OffsetMatrix(w.registry.get<BoneAttachComponent>(prop));
        const glm::mat4 local = shape != 0 ? w.registry.get<TransformComponent>(source).getModelMatrix() : glm::mat4(1.0f);
        const glm::vec3 want = glm::vec3((socket * local)[3]);
        const glm::vec3 got = bornAt(w, source, &w.library);
        CHECK_MSG(vecNear(got, want), "shape " + std::to_string(shape) + " spawns at the joint: got " + std::to_string(got.x) + "," +
                                          std::to_string(got.y) + "," + std::to_string(got.z) + " wanted " + std::to_string(want.x) + "," +
                                          std::to_string(want.y) + "," + std::to_string(want.z));
    }
}

static void testAnEmitterOnASocketTakesTheJointsOrientationToo() {
    SocketWorld w;
    const auto character = makeSkinnedAt(w, kFixture, glm::vec3(0.0f), 0.0f, "Bend", 1.0f);
    const auto prop = makeProp(w, character, "Upper");
    w.registry.get<BoneAttachComponent>(prop).offsetRotation = glm::vec3(1.3f, 0.0f, 0.0f);
    addBurstEmitter(w, prop);
    auto& emitter = w.registry.get<ParticleEmitterComponent>(prop);
    emitter.direction = EmitterDirection::Axis;
    emitter.directionAxis = glm::vec3(0.0f, 1.0f, 0.0f);
    emitter.speedMin = emitter.speedMax = 4.0f;
    frameUpToSockets(w);
    ParticleSystem::Update(w.registry, 1.0e-5f, &w.library);
    const glm::mat4 socket = worldOf(w.registry, character) * jointOf(w, character, "Upper") * SocketSystem::OffsetMatrix(w.registry.get<BoneAttachComponent>(prop));
    const glm::vec3 axis = glm::normalize(glm::vec3(socket[1]));
    CHECK_MSG(!emitter.particles.empty() && emitter.particles[0].active, "it spawned");
    if (emitter.particles.empty()) return;
    CHECK_MSG(glm::length(glm::cross(axis, glm::vec3(0.0f, 1.0f, 0.0f))) > 0.5f, "the socket's own up is well off the world's");
    CHECK_MSG(vecNear(emitter.particles[0].velocity, axis * 4.0f, 1e-2f), "the direction is the socket's: (" + std::to_string(emitter.particles[0].velocity.x) + "," +
                                                                             std::to_string(emitter.particles[0].velocity.y) + "," + std::to_string(emitter.particles[0].velocity.z) + ")");
}

static void testALightOnASocketIsWhereTheSocketPutsIt() {
    SocketWorld w;
    const auto character = makeSkinnedAt(w, kFixture, glm::vec3(10.0f, 0.0f, 0.0f), 0.0f, "Bend", 1.0f);
    const auto lamp = makeProp(w, character, "Upper", glm::vec3(0.0f, 0.4f, 0.0f));
    w.registry.emplace<LightComponent>(lamp).type = static_cast<int>(LightType::Point);
    frameUpToSockets(w);
    const glm::vec3 transformsPlace = LightWorldPosition(w.registry, lamp);
    SocketSystem::Apply(w.registry, w.library);
    const auto asked = SocketSystem::JointWorld(w.registry, w.library, character, "Upper", SocketSystem::OffsetMatrix(w.registry.get<BoneAttachComponent>(lamp)));
    CHECK_MSG(asked && vecNear(LightWorldPosition(w.registry, lamp), glm::vec3((*asked)[3])), "the light is at the joint once the pass has run");
    CHECK_MSG(!vecNear(LightWorldPosition(w.registry, lamp), transformsPlace, 1.0f), "which is not where its transforms put it");
}

static void testAnEmitterThatRidesNoSocketIsPlacedAsItWas() {
    SocketWorld w;
    const auto character = makeSkinnedAt(w, kFixture, glm::vec3(10.0f, 0.0f, 0.0f), 0.0f, "Bend", 1.0f);
    const auto child = w.registry.create();   // under the skinned entity, riding nothing
    w.registry.emplace<TransformComponent>(child).position = glm::vec3(0.0f, 2.0f, 0.0f);
    w.registry.emplace<HierarchyComponent>(child, character);
    addBurstEmitter(w, child);
    const auto lost = makeProp(w, character, "Nowhere");  // a socket that cannot be placed: an ordinary child
    addBurstEmitter(w, lost);
    frameUpToSockets(w);
    CHECK_MSG(vecNear(bornAt(w, child, &w.library), glm::vec3(10.0f, 2.0f, 0.0f)), "a child of the unit, on no socket, is where the transforms put it");
    CHECK(!SocketSystem::SocketedWorld(w.registry, w.library, child).has_value());
    CHECK_MSG(vecNear(w.registry.get<ParticleEmitterComponent>(lost).particles.empty() ? glm::vec3(1.0e6f) : w.registry.get<ParticleEmitterComponent>(lost).particles[0].position,
                      glm::vec3(110.0f, 100.0f, 100.0f)), "and so is a prop whose joint the rig does not have");
    CHECK(!SocketSystem::SocketedWorld(w.registry, w.library, lost).has_value());
}

// Two and three levels under a socketed prop, each turned, so that only the order the transform pass composes in (parent first) is right: what
// Apply draws and what SocketedWorld answers.
static void testDescendantsOfASocketedPropComposeInOrder() {
    SocketWorld w;
    const auto character = makeSkinnedAt(w, kFixture, glm::vec3(10.0f, 0.0f, 0.0f), 0.5f, "Bend", 1.0f);
    const auto prop = makeProp(w, character, "Upper", glm::vec3(0.1f, 0.2f, 0.3f));
    std::array<entt::entity, 3> below{};
    entt::entity parent = prop;
    for (size_t i = 0; i < below.size(); ++i) {
        below[i] = w.registry.create();
        auto& transform = w.registry.emplace<TransformComponent>(below[i]);
        transform.position = glm::vec3(0.3f + 0.2f * static_cast<float>(i), 1.0f, -0.4f * static_cast<float>(i));
        transform.rotation = glm::vec3(0.4f, 0.9f * static_cast<float>(i + 1), 0.2f);
        transform.scale = glm::vec3(1.0f + 0.5f * static_cast<float>(i), 1.0f, 1.0f);
        w.registry.emplace<HierarchyComponent>(below[i], parent);
        parent = below[i];
    }
    frameUpToSockets(w);
    std::array<std::optional<glm::mat4>, 3> asked;
    for (size_t i = 0; i < below.size(); ++i) asked[i] = SocketSystem::SocketedWorld(w.registry, w.library, below[i]);
    SocketSystem::Apply(w.registry, w.library);
    glm::mat4 want = worldOf(w.registry, prop);
    for (size_t i = 0; i < below.size(); ++i) {
        want = want * w.registry.get<TransformComponent>(below[i]).getModelMatrix();
        const std::string depth = "level " + std::to_string(i + 1);
        CHECK_MSG(matNear(worldOf(w.registry, below[i]), want), depth + ": drawn at " + matText(worldOf(w.registry, below[i])) + "wanted " + matText(want));
        CHECK_MSG(asked[i] && matNear(*asked[i], want), depth + ": asked " + (asked[i] ? matText(*asked[i]) : std::string("nothing")) + "wanted " + matText(want));
    }
}

static void testASocketOnASocketAndACycleOfThemAreAnswered() {
    SocketWorld w;
    const auto character = makeSkinnedAt(w, kFixture, glm::vec3(5.0f, 0.0f, 0.0f), 0.3f, "Bend", 1.0f);
    // A skinned weapon held in the hand (its own rig, playing Twist), with a flash point on its joint.
    const auto weapon = makeProp(w, character, "Upper");
    w.registry.emplace<MeshComponent>(weapon).filePath = kFixture;
    auto& animator = w.registry.emplace<AnimatorComponent>(weapon);
    animator.clipName = "Twist";
    animator.time = 0.6f;
    animator.blendDuration = 0.0f;
    w.registry.emplace<RenderableComponent>(weapon);
    const auto flash = makeProp(w, weapon, "Upper", glm::vec3(0.0f, 0.3f, 0.0f));
    addBurstEmitter(w, flash);
    frameUpToSockets(w);

    const auto asked = SocketSystem::JointWorld(w.registry, w.library, weapon, "Upper", SocketSystem::OffsetMatrix(w.registry.get<BoneAttachComponent>(flash)));
    const auto placed = SocketSystem::SocketedWorld(w.registry, w.library, flash);
    const glm::vec3 born = bornAt(w, flash, &w.library);
    SocketSystem::Apply(w.registry, w.library);
    const glm::mat4 want = worldOf(w.registry, flash);
    CHECK_MSG(asked && matNear(*asked, want), "the joint of a socketed rig is where Apply draws it: " + (asked ? matText(*asked) : std::string("nothing")) + "wanted " + matText(want));
    CHECK_MSG(placed && matNear(*placed, want), "and so is the flash");
    CHECK_MSG(vecNear(born, glm::vec3(want[3])), "which the emitter spawns at");
    SocketSystem::Restore(w.registry);

    // A cycle: two props that follow each other. Nothing hangs, nothing is placed, the emitter is left to its transforms.
    SocketWorld c;
    const auto a = makeSkinnedAt(c, kFixture, glm::vec3(0.0f), 0.0f, "Bend", 1.0f);
    const auto b = makeSkinnedAt(c, kFixture, glm::vec3(0.0f), 0.0f, "Bend", 1.0f);
    EntityIds::Assign(c.registry, a);
    EntityIds::Assign(c.registry, b);
    c.registry.emplace<BoneAttachComponent>(a).joint = "Upper";
    c.registry.emplace<BoneAttachComponent>(b).joint = "Upper";
    c.registry.get<BoneAttachComponent>(a).skinned.id = EntityIds::Of(c.registry, b);
    c.registry.get<BoneAttachComponent>(b).skinned.id = EntityIds::Of(c.registry, a);
    addBurstEmitter(c, a);
    frameUpToSockets(c);
    CHECK(!SocketSystem::SocketedWorld(c.registry, c.library, a).has_value());
    CHECK(!SocketSystem::SocketedWorld(c.registry, c.library, b).has_value());
    CHECK_MSG(vecNear(bornAt(c, a, &c.library), glm::vec3(0.0f)), "the emitter is where its transform puts it");
}

// --- HK2, step 3: joint rotation overrides --------------------------------------------------------------------------

// The fixture posed by `clip` at `time` with rotations laid over it by name, composed here from the clip's own keys: what EvaluatePoses should make,
// built without it.
struct Turn {
    const char* joint;
    glm::quat rotation;
    bool replace;
    float weight;
};

static std::vector<glm::mat4> referencePose(const Skeleton& rig, const AnimationClip& clip, float time, const std::vector<Turn>& turns,
                                            std::vector<glm::mat4>* outLocals = nullptr) {
    std::vector<JointPose> pose;
    AnimationSystem::SamplePose(rig, clip, time, pose);
    for (const Turn& turn : turns) {
        const int i = SocketSystem::FindJoint(rig, turn.joint);
        if (i < 0) continue;
        JointPose& joint = pose[static_cast<size_t>(i)];
        const glm::quat q = glm::normalize(turn.rotation);
        if (turn.replace) joint.rotation = turn.weight >= 1.0f ? q : glm::normalize(glm::slerp(joint.rotation, q, turn.weight));
        else joint.rotation = glm::normalize(joint.rotation * (turn.weight >= 1.0f ? q : glm::slerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), q, turn.weight)));
    }
    std::vector<glm::mat4> locals;
    std::vector<glm::mat4> matrices;
    AnimationSystem::PoseToLocals(pose, locals);
    AnimationSystem::ComposePose(rig, locals, matrices);
    if (outLocals) *outLocals = locals;
    return matrices;
}

struct Turned {
    SocketWorld w;
    entt::entity character{entt::null};
    const Skeleton* rig{nullptr};
    const AnimationClip* clip{nullptr};
    int lower{-1};
    int upper{-1};

    explicit Turned(float time = 0.7f) {
        character = makeSkinnedAt(w, kFixture, glm::vec3(2.0f, 0.0f, 1.0f), 0.4f, "Bend", time);
        frameUpToSockets(w);
        const auto& skin = w.registry.get<SkinnedMeshComponent>(character);
        rig = w.library.GetSkeleton(skin.skeletonID);
        clip = w.library.FindClip(skin.skeletonID, "Bend");
        lower = SocketSystem::FindJoint(*rig, "Lower");
        upper = SocketSystem::FindJoint(*rig, "Upper");
    }
    const std::vector<glm::mat4>& pose() {
        AnimationSystem::EvaluatePoses(w.registry, w.library);
        return w.registry.get<SkinnedMeshComponent>(character).jointMatrices;
    }
    float time() { return w.registry.get<AnimatorComponent>(character).time; }
    JointOverrideComponent& override1(const char* joint, const glm::quat& q, JointOverride::Mode mode = JointOverride::Mode::Additive, float weight = 1.0f) {
        auto& overrides = w.registry.get_or_emplace<JointOverrideComponent>(character);
        overrides = JointOverrideComponent{};
        overrides.overrides[0] = JointOverride{joint, q, mode, weight};
        overrides.count = 1;
        return overrides;
    }
};

static bool posesEqualBits(const std::vector<glm::mat4>& a, const std::vector<glm::mat4>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (!matBits(a[i], b[i])) return false;
    return true;
}

static bool posesNear(const std::vector<glm::mat4>& a, const std::vector<glm::mat4>& b, float epsilon = 1e-4f) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (!matNear(a[i], b[i], epsilon)) return false;
    return true;
}

static void testNoOverrideAndAnEmptyOneAreTheClipBitForBit() {
    Turned t;
    CHECK_MSG(t.rig != nullptr && t.clip != nullptr && t.lower == 0 && t.upper == 1, "the fixture's chain is Lower then Upper");
    if (!t.rig || !t.clip) return;
    const auto reference = referencePose(*t.rig, *t.clip, t.time(), {});
    CHECK_MSG(posesEqualBits(t.pose(), reference), "with no component the pose is the clip's, to the bit");

    t.w.registry.emplace<JointOverrideComponent>(t.character);
    CHECK_MSG(posesEqualBits(t.pose(), reference), "an empty list changes nothing");

    const glm::quat quarter = glm::angleAxis(glm::half_pi<float>(), glm::vec3(0, 0, 1));
    t.override1("Upper", quarter, JointOverride::Mode::Additive, 0.0f);
    CHECK_MSG(posesEqualBits(t.pose(), reference), "weight 0 is as if it were not there");
    t.override1("Upper", quarter, JointOverride::Mode::Replace, -1.0f);
    CHECK_MSG(posesEqualBits(t.pose(), reference), "so is a weight below 0");
    t.override1("Upper", quarter, JointOverride::Mode::Additive, std::numeric_limits<float>::quiet_NaN());
    CHECK_MSG(posesEqualBits(t.pose(), reference), "and one that is not a number");
    t.override1("Upper", glm::quat(0.0f, 0.0f, 0.0f, 0.0f), JointOverride::Mode::Replace, 1.0f);
    CHECK_MSG(posesEqualBits(t.pose(), reference), "and a rotation that is none");
    t.override1("Upper", glm::quat(std::numeric_limits<float>::infinity(), 0.0f, 0.0f, 0.0f), JointOverride::Mode::Replace, 1.0f);
    CHECK_MSG(posesEqualBits(t.pose(), reference), "nor an infinite one");
    auto& overrides = t.override1("Upper", quarter);
    overrides.count = 0;
    CHECK_MSG(posesEqualBits(t.pose(), reference), "entries past the count are not read");
}

static void testAnAdditiveTurnMovesTheJointAndItsChildrenAndNotItsParent() {
    Turned t;
    if (!t.rig || !t.clip) return;
    const std::vector<glm::mat4> plain = t.pose();
    const glm::quat quarter = glm::angleAxis(glm::half_pi<float>(), glm::vec3(0, 0, 1));

    // On the child only.
    t.override1("Upper", quarter);
    const std::vector<glm::mat4> upper = t.pose();
    CHECK_MSG(matBits(upper[0], plain[0]), "the parent does not move");
    CHECK_MSG(!matNear(upper[1], plain[1], 1e-2f), "the joint does");
    CHECK_MSG(posesNear(upper, referencePose(*t.rig, *t.clip, t.time(), {{"Upper", quarter, false, 1.0f}})), "by the clip's rotation then this one");

    // On the parent: the child goes with it, and the offset to it turns by exactly a quarter turn about the parent's own z.
    t.override1("Lower", quarter);
    const std::vector<glm::mat4> lower = t.pose();
    const glm::mat4 lowerBefore = AnimationSystem::JointModelMatrix(*t.rig, plain, 0);
    const glm::mat4 lowerAfter = AnimationSystem::JointModelMatrix(*t.rig, lower, 0);
    const glm::vec3 offsetBefore = glm::vec3(AnimationSystem::JointModelMatrix(*t.rig, plain, 1)[3] - lowerBefore[3]);
    const glm::vec3 offsetAfter = glm::vec3(AnimationSystem::JointModelMatrix(*t.rig, lower, 1)[3] - lowerAfter[3]);
    const glm::vec3 axis = glm::normalize(glm::vec3(lowerBefore[2]));
    const glm::vec3 wantOffset = glm::vec3(glm::rotate(glm::mat4(1.0f), glm::half_pi<float>(), axis) * glm::vec4(offsetBefore, 0.0f));
    CHECK_MSG(glm::length(offsetAfter - wantOffset) < 1e-3f, "the child turns about the joint's z by a quarter turn: got " + std::to_string(offsetAfter.x) + "," +
                                                               std::to_string(offsetAfter.y) + "," + std::to_string(offsetAfter.z));
    CHECK_MSG(glm::length(offsetAfter - offsetBefore) > 0.5f, "which is a real move");
    CHECK_MSG(glm::length(glm::vec3(lowerAfter[3] - lowerBefore[3])) < 1e-5f, "the joint turns about its own origin");

    // ABOUT ITS OWN AXES: after the clip's rotation, not before it. An x turn over a clip that turns about z tells the two apart.
    const glm::quat tip = glm::angleAxis(0.9f, glm::vec3(1, 0, 0));
    t.override1("Upper", tip);
    const std::vector<glm::mat4> tipped = t.pose();
    CHECK_MSG(posesNear(tipped, referencePose(*t.rig, *t.clip, t.time(), {{"Upper", tip, false, 1.0f}})), "clip then turn");
    std::vector<JointPose> pose;
    std::vector<glm::mat4> locals;
    std::vector<glm::mat4> other;
    AnimationSystem::SamplePose(*t.rig, *t.clip, t.time(), pose);
    pose[1].rotation = glm::normalize(tip * pose[1].rotation);
    AnimationSystem::PoseToLocals(pose, locals);
    AnimationSystem::ComposePose(*t.rig, locals, other);
    CHECK_MSG(!matNear(tipped[1], other[1], 1e-2f), "not the turn then the clip");
}

static void testReplaceDropsTheClipsRotationAndWeightsBlend() {
    Turned t;
    if (!t.rig || !t.clip) return;
    const std::vector<glm::mat4> plain = t.pose();
    const glm::quat none(1.0f, 0.0f, 0.0f, 0.0f);
    const glm::quat tip = glm::angleAxis(0.9f, glm::vec3(1, 0, 0));
    t.override1("Upper", none, JointOverride::Mode::Replace);
    CHECK_MSG(posesNear(t.pose(), referencePose(*t.rig, *t.clip, t.time(), {{"Upper", none, true, 1.0f}})), "replaced by the identity");
    CHECK_MSG(!matNear(t.pose()[1], plain[1], 1e-2f), "which drops the clip's bend");
    t.override1("Upper", tip, JointOverride::Mode::Replace);
    const std::vector<glm::mat4> replaced = t.pose();
    CHECK_MSG(posesNear(replaced, referencePose(*t.rig, *t.clip, t.time(), {{"Upper", tip, true, 1.0f}})), "replaced by a turn");
    t.override1("Upper", tip, JointOverride::Mode::Additive);
    CHECK_MSG(!matNear(t.pose()[1], replaced[1], 1e-2f), "which is not the additive one");
    for (const bool replace : {false, true}) {
        const auto mode = replace ? JointOverride::Mode::Replace : JointOverride::Mode::Additive;
        t.override1("Upper", tip, mode, 0.5f);
        const std::vector<glm::mat4> half = t.pose();
        CHECK_MSG(posesNear(half, referencePose(*t.rig, *t.clip, t.time(), {{"Upper", tip, replace, 0.5f}})), "half way");
        CHECK_MSG(!matNear(half[1], plain[1], 1e-2f), "and it moved");
        t.override1("Upper", tip, mode, 1.0f);
        CHECK_MSG(!matNear(half[1], t.pose()[1], 1e-2f), "and not all the way");
        t.override1("Upper", tip, mode, 7.0f);
        CHECK_MSG(posesEqualBits(t.pose(), referencePose(*t.rig, *t.clip, t.time(), {{"Upper", tip, replace, 1.0f}})), "more than all of it is all of it");
    }

    // Two on one joint apply in the order listed.
    auto& overrides = t.w.registry.get_or_emplace<JointOverrideComponent>(t.character);
    overrides = JointOverrideComponent{};
    overrides.overrides[0] = JointOverride{"Upper", tip, JointOverride::Mode::Replace, 1.0f};
    overrides.overrides[1] = JointOverride{"Upper", glm::angleAxis(0.5f, glm::vec3(0, 1, 0)), JointOverride::Mode::Additive, 1.0f};
    overrides.count = 2;
    CHECK_MSG(posesNear(t.pose(), referencePose(*t.rig, *t.clip, t.time(),
                                                {{"Upper", tip, true, 1.0f}, {"Upper", glm::angleAxis(0.5f, glm::vec3(0, 1, 0)), false, 1.0f}})),
              "replace then add");
    // A count past the list is the whole list and no more.
    overrides.count = 1000;
    CHECK_MSG(!t.pose().empty(), "and does not read past it");
}

static void testAnOverrideAppliesAfterTheCrossFadeAndTheSocketsAndBoundsFollow() {
    {
        Turned t;
        if (!t.rig) return;
        auto& animator = t.w.registry.get<AnimatorComponent>(t.character);
        AnimationSystem::Advance(t.w.registry, t.w.library, 0.001f);   // adopt Bend, so the change below is a switch
        animator.clipName = "Twist";
        animator.blendDuration = 1.0f;
        AnimationSystem::Advance(t.w.registry, t.w.library, 0.4f);
        CHECK_MSG(animator.blendRemaining > 0.0f, "a fade is running");
        const std::vector<glm::mat4> fading = t.pose();
        const glm::quat tip = glm::angleAxis(0.9f, glm::vec3(1, 0, 0));
        t.override1("Upper", tip);
        const std::vector<glm::mat4> turned = t.pose();
        std::vector<JointPose> from, to, blended;
        const AnimationClip* bend = t.w.library.FindClip(t.w.registry.get<SkinnedMeshComponent>(t.character).skeletonID, "Bend");
        const AnimationClip* twist = t.w.library.FindClip(t.w.registry.get<SkinnedMeshComponent>(t.character).skeletonID, "Twist");
        AnimationSystem::SamplePose(*t.rig, *twist, animator.time, to);
        AnimationSystem::SamplePose(*t.rig, *bend, animator.blendFromTime, from);
        AnimationSystem::BlendPoses(from, to, 1.0f - animator.blendRemaining / animator.blendTotal, blended);
        blended[1].rotation = glm::normalize(blended[1].rotation * tip);
        std::vector<glm::mat4> locals, want;
        AnimationSystem::PoseToLocals(blended, locals);
        AnimationSystem::ComposePose(*t.rig, locals, want);
        CHECK_MSG(posesNear(turned, want), "the turn is over the blended pose");
        CHECK_MSG(!posesNear(turned, fading, 1e-2f), "and it shows");
    }
    {
        Turned t;
        if (!t.rig) return;
        const auto prop = makeProp(t.w, t.character, "Upper", glm::vec3(0.0f, 0.6f, 0.0f));
        TransformSystem::UpdateWorldTransforms(t.w.registry);
        t.pose();
        SocketSystem::Apply(t.w.registry, t.w.library);
        const glm::mat4 before = worldOf(t.w.registry, prop);
        SocketSystem::Restore(t.w.registry);
        auto& renderable = t.w.registry.get<RenderableComponent>(t.character);
        const glm::vec3 boundsMin = renderable.localBoundsMin, boundsMax = renderable.localBoundsMax;

        t.override1("Upper", glm::angleAxis(2.2f, glm::vec3(0, 0, 1)));
        const std::vector<glm::mat4> turned = t.pose();
        SocketSystem::Apply(t.w.registry, t.w.library);
        const glm::mat4 after = worldOf(t.w.registry, prop);
        CHECK_MSG(!matNear(before, after, 1e-2f), "a prop on the joint moves with it");
        CHECK_MSG(matNear(after, worldOf(t.w.registry, t.character) * AnimationSystem::JointModelMatrix(*t.rig, turned, 1) *
                              SocketSystem::OffsetMatrix(t.w.registry.get<BoneAttachComponent>(prop))),
                  "to where the turned joint is");
        SocketSystem::Restore(t.w.registry);
        CHECK_MSG(renderable.localBoundsMin != boundsMin || renderable.localBoundsMax != boundsMax, "and the render bounds follow the turned pose");
    }
}

static void testAnOverrideIsResolvedByNameAndOneThatIsNoJointIsNamedOnce() {
    Turned t;
    if (!t.rig) return;
    const std::vector<glm::mat4> plain = t.pose();
    const glm::quat tip = glm::angleAxis(0.9f, glm::vec3(1, 0, 0));
    const auto logged = [](const std::string& what) {
        size_t count = 0;
        for (const auto& entry : Log::Snapshot())
            if (entry.category == "AnimationSystem" && entry.message.find(what) != std::string::npos) ++count;
        return count;
    };
    Log::Clear();
    t.override1("Elbow", tip);
    for (int i = 0; i < 3; ++i) CHECK_MSG(posesEqualBits(t.pose(), plain), "a name that is no joint turns nothing");
    CHECK_MSG(logged("Elbow") == 1u, "and is named once: " + std::to_string(logged("Elbow")));
    // The layer rewrites the list: a new name is looked up, an old one is still not named again.
    t.override1("Upper", tip);
    CHECK_MSG(!matNear(t.pose()[1], plain[1], 1e-2f), "a changed name is resolved");
    t.override1("Elbow", tip);
    t.pose();
    CHECK_MSG(logged("Elbow") == 1u, "and the bad one is not said again");
    t.override1("Lower", tip);
    CHECK_MSG(!matNear(t.pose()[0], plain[0], 1e-2f), "a name moved to the other joint turns that one");

    // A reloaded rig (a new generation) is looked up again.
    clearReloadDir();
    installRig(kFixture, "assets/models/bender.bin");
    const auto other = makeAnimatedAt(t.w.registry, t.w.library, kReloadRig);
    t.w.registry.get<AnimatorComponent>(other).clipName = "Bend";
    t.w.registry.emplace<JointOverrideComponent>(other).overrides[0] = JointOverride{"Upper", tip, JointOverride::Mode::Additive, 1.0f};
    t.w.registry.get<JointOverrideComponent>(other).count = 1;
    AnimationSystem::EvaluatePoses(t.w.registry, t.w.library);
    CHECK(t.w.library.Reload(kReloadRig));
    AnimationSystem::SyncSkeletons(t.w.registry, t.w.library);
    AnimationSystem::EvaluatePoses(t.w.registry, t.w.library);
    CHECK_MSG(!matNear(t.w.registry.get<SkinnedMeshComponent>(other).jointMatrices[1], plain[1], 1e-2f), "still turned after a reload");
    // Taken off, the entity is the clip's again.
    t.w.registry.remove<JointOverrideComponent>(t.character);
    CHECK_MSG(posesEqualBits(t.pose(), plain), "with the component off the pose is the clip's again");
}

// An override lies over a clip. An animator naming no clip the rig has (a mistyped name; an empty one means the first) stays in bind pose, override
// or not, and says so once for that name.
static void testAnOverrideWithoutAClipSaysSoOnce() {
    Turned t;
    if (!t.rig) return;
    const std::vector<glm::mat4> turnedByClip = t.pose();
    const glm::quat tip = glm::angleAxis(0.9f, glm::vec3(1, 0, 0));
    const auto logged = [] {
        size_t count = 0;
        for (const auto& entry : Log::Snapshot())
            if (entry.category == "AnimationSystem" && entry.message.find("turns nothing: it has no clip") != std::string::npos) ++count;
        return count;
    };
    Log::Clear();
    for (const char* clip : {"Nope", "Other"}) {
        t.w.registry.get<AnimatorComponent>(t.character).clipName = clip;
        t.override1("Upper", tip);
        for (int i = 0; i < 3; ++i) {
            const std::vector<glm::mat4> pose = t.pose();
            for (const glm::mat4& joint : pose) CHECK_MSG(matNear(joint, glm::mat4(1.0f)), "bind pose, override or not");
        }
    }
    CHECK_MSG(logged() == 2u, "said once for each name: " + std::to_string(logged()));
    // No override, or an empty one, is nothing to say.
    Log::Clear();
    t.w.registry.get<AnimatorComponent>(t.character).clipName = "Third";
    t.w.registry.get<JointOverrideComponent>(t.character) = JointOverrideComponent{};
    t.pose();
    t.w.registry.remove<JointOverrideComponent>(t.character);
    t.pose();
    CHECK_MSG(logged() == 0u, "nothing to say without an override: " + std::to_string(logged()));
    t.w.registry.get<AnimatorComponent>(t.character).clipName = "Bend";
    CHECK(posesNear(t.pose(), turnedByClip));
}

static void testAnOverrideIsNotStateAndIsNotSaved() {
    Turned t;
    if (!t.rig) return;
    const std::string saved = SceneSerializer::SerializeToString(t.w.registry);
    const uint64_t bare = StateHash::Compute(t.w.registry);
    t.override1("Upper", glm::angleAxis(0.9f, glm::vec3(1, 0, 0)));
    t.pose();
    CHECK_MSG(StateHash::Compute(t.w.registry) == bare, "an override is not state: the hash does not see it");
    CHECK_MSG(SceneSerializer::SerializeToString(t.w.registry) == saved, "and a scene does not hold it");
    // The control: a running tween on the same entity is state, so the hash can see such a thing.
    const float from[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const float to[4] = {5.0f, 0.0f, 0.0f, 0.0f};
    TweenSystem::Start(t.w.registry, t.character, TweenTarget::Position, Easing::kLinear, from, to, 1.0f, TweenLoop::Once);
    CHECK_MSG(StateHash::Compute(t.w.registry) != bare, "(control) a tween is");

    PlayMode play;
    CHECK(play.Play(t.w.registry).ok);
    CHECK_MSG(t.w.registry.storage<JointOverrideComponent>().size() == 1u, "(the override is on while playing)");
    CHECK(play.Stop(t.w.registry).ok);
    CHECK_MSG(t.w.registry.storage<JointOverrideComponent>().size() == 0u, "and gone after a Stop");
}

static void testALayerAsksWithoutHoldingTheRigs() {
    SocketWorld w;
    const auto character = makeSkinnedAt(w, kFixture, glm::vec3(3.0f, 0.0f, 0.0f), 0.2f, "Bend", 0.8f);
    frameUpToSockets(w);
    CHECK_MSG(!SocketSystem::JointWorld(w.registry, character, "Upper"), "with no rigs published there is no answer");
    CHECK_MSG(!SocketSystem::JointWorld(w.registry, character, 1), "by name or by number");
    w.registry.ctx().insert_or_assign<const AnimationLibrary*>(&w.library);
    const glm::mat4 offset = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.3f, 0.0f));
    const auto byName = SocketSystem::JointWorld(w.registry, character, "Upper", offset);
    const auto explicitly = SocketSystem::JointWorld(w.registry, w.library, character, "Upper", offset);
    CHECK_MSG(byName && explicitly && matBits(*byName, *explicitly), "published, a layer gets the same answer");
    const auto byIndex = SocketSystem::JointWorld(w.registry, character, 1, offset);
    CHECK_MSG(byIndex && byName && matBits(*byIndex, *byName), "by number too");
    const auto plain = SocketSystem::JointWorld(w.registry, character, "Upper");
    CHECK_MSG(plain && byName && !matNear(*plain, *byName, 1e-2f), "the offset is read");
    w.registry.ctx().insert_or_assign<const AnimationLibrary*>(nullptr);
    CHECK_MSG(!SocketSystem::JointWorld(w.registry, character, "Upper"), "and a null one is none");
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
    testTheSkinsOnScreenTakeThePaletteFirst();
    testEveryCameraOfTheFrameServesItsSkinsFirst();
    testAUnitAtAnUnskinnedLevelTakesNoMatrices();
    testAPaletteThatFitsIsAssignedAsItAlwaysWas();
    testAPanOfTheCameraDoesNotMoveABaseAndAnEdgeCrossingMovesExactlyThese();
    testOnlyWhatWouldBeDrawnIsOnScreen();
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
    testTwoAnimatorsOnOneClipEachReportTheirOwnKeysAndAFullListCountsWhatItRefuses();
    testAModelWithNoEventsMakesNoList();
    testAClipThatPlaysOnceReportsItsFinishWithNoSidecarAtAll();
    testTheOutgoingClipOfACrossFadeFiresNothing();
    testAClipThatPlaysOnceFinishes();
    testTheTwoListsAreIndependentAndALoadEmptiesBoth();
    testTheJointModelMatrixIsWhatComposePoseComposed();
    testTheOffsetAndTheJointNameAreWhatTheyAreCalled();
    testAPropRidesItsJointAndItsChildrenFollow();
    testRestoreGivesTheNextTickTheMatricesItWouldHaveHad();
    testAnAttachmentThatCannotBePlacedIsLeftWhereTheTransformPassPutIt();
    testAPropMayCarryASocketWhateverOrderTheyWereMadeIn();
    testAChildThatHasASocketOfItsOwnIsPlacedByThatSocket();
    testACycleOfSocketsHangsAndMovesNothing();
    testNoSocketsMeansNothingHappens();
    testAReloadedRigMeansTheJointNamesAreLookedUpAgain();
    testTheBoneAttachRoundTripsAndABadOneIsDropped();
    testTheFrameRunsTheSocketsAfterThePosesAndPutsThemBackBeforeTheTick();
    testAClipWithNoKeysStillReportsItsFinishAndALostClipIsNotFinished();
    testAHitchPastTheLapLimitIsCounted();
    testALoadReplacesWhatTheClipsHeld();
    testTheSidecarSaysWhatIsWrongWithItOnceAndAMissingOneSaysNothing();
    testAPassRepeatedWithoutItsOtherHalfPutsNothingStaleBack();
    testAChainAtTheBoundIsPlacedAndOneLongerIsNot();
    testASocketIsNotPlacedOnASwitchedOffTargetOrARigWithNoPoseYet();
    testASocketThatCannotBePlacedIsNamedOnceUntilItResolvesOrIsTakenOff();
    testASocketIsPlacedAfterTheNearestAttachmentThatPlacesItsTarget();
    testManyIndependentSocketsDoNotUseUpTheBoundOfAChain();
    testAChildWithNoTransformIsLeftAloneAndTheRestStillFollows();
    testAPickerListsEveryJointAndSaysWhichOnesANameCanReach();
    testTheInspectorDrawsTheSocketTheSpriteEventsAndTheRunningTweens();
    testASwitchStartsAtThePhaseItIsAskedFor();
    testAStartPhaseOutsideItsRangeWrapsOrClamps();
    testAKeptPhaseCarriesTheOutgoingClipsPhase();
    testTheFirstAdoptionKeepsATimeAGameSet();
    testAJointsWorldTransformIsWhatASocketPropGets();
    testAJointThatIsNotThereAnswersNothingAndIsNamedOnce();
    testAnEmitterOnASocketSpawnsAtTheJoint();
    testASocketEmitterMadeThisFrameSpawnsAtTheJoint();
    testAnEmitterOnASocketTakesTheJointsOrientationToo();
    testAnEmitterThatRidesNoSocketIsPlacedAsItWas();
    testALightOnASocketIsWhereTheSocketPutsIt();
    testALayerAsksWithoutHoldingTheRigs();
    testDescendantsOfASocketedPropComposeInOrder();
    testASocketOnASocketAndACycleOfThemAreAnswered();
    testNoOverrideAndAnEmptyOneAreTheClipBitForBit();
    testAnAdditiveTurnMovesTheJointAndItsChildrenAndNotItsParent();
    testReplaceDropsTheClipsRotationAndWeightsBlend();
    testAnOverrideAppliesAfterTheCrossFadeAndTheSocketsAndBoundsFollow();
    testAnOverrideIsResolvedByNameAndOneThatIsNoJointIsNamedOnce();
    testAnOverrideWithoutAClipSaysSoOnce();
    testAnOverrideIsNotStateAndIsNotSaved();
    clearReloadDir();
}

// (Wave 6 integration: the gather lane counted 530 on its own tree and the av lane 611, so the two together are 465 + 65 + 146 = 676.)
// HK2 step 1: the start phase and keep-phase cases add twenty-two, 465 to 487; step 2: the joint query and the socket emitter add thirty-seven, 487 to 524; step 3: the overrides add
// fifty-four, 524 to 578; a layer asking through the published rigs adds six, 578 to 584.
TEST_MAIN("test_skeletal", 676)
