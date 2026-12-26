// The crowd's animation budget (HS14, core/AnimationBudget.hpp): clips resolved to a slot, identical poses sampled once and held in one palette slot, quantised
// phases, level of detail by view and distance, and posing on the job system. Every answer is held against the pose the unbudgeted pass makes of the same
// entities, which is the oracle: with no budget nothing changes, and a shared unit is posed bit for bit as it would have been alone.

#include "TestHarness.hpp"

#include "core/AnimationBudget.hpp"
#include "core/AnimationGraphSystem.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/AnimationSystem.hpp"
#include "core/Components.hpp"
#include "core/InverseKinematics.hpp"
#include "core/JobSystem.hpp"
#include "renderer/Frustum.hpp"

#include <cstdint>
#include <cstring>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

using namespace Supersonic;

namespace {

constexpr uint32_t kJoints = 6;

Skeleton chainRig(uint32_t joints = kJoints) {
    Skeleton skeleton;
    skeleton.joints.resize(joints);
    for (uint32_t i = 0; i < joints; ++i) {
        Joint& joint = skeleton.joints[i];
        joint.name = "joint" + std::to_string(i);
        joint.parent = static_cast<int32_t>(i) - 1;
        joint.restTranslation = glm::vec3(0.0f, i == 0 ? 0.0f : 0.3f, 0.0f);
        joint.inverseBind = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -0.3f * static_cast<float>(i), 0.0f));
    }
    return skeleton;
}

// A clip that turns every joint about `axis` by up to `angle` radians and back over two seconds, so that different times are different poses.
AnimationClip swayClip(const std::string& name, const glm::vec3& axis, float angle, uint32_t joints = kJoints) {
    AnimationClip clip;
    clip.name = name;
    clip.duration = 2.0f;
    for (uint32_t i = 0; i < joints; ++i) {
        AnimChannel channel;
        channel.joint = static_cast<int32_t>(i);
        channel.path = AnimPath::Rotation;
        channel.interpolation = AnimInterpolation::Linear;
        channel.times = {0.0f, 1.0f, 2.0f};
        const glm::quat rest(1.0f, 0.0f, 0.0f, 0.0f);
        const glm::quat turned = glm::angleAxis(angle, glm::normalize(axis));
        channel.values = {glm::vec4(rest.x, rest.y, rest.z, rest.w), glm::vec4(turned.x, turned.y, turned.z, turned.w),
                          glm::vec4(rest.x, rest.y, rest.z, rest.w)};
        clip.channels.push_back(channel);
    }
    return clip;
}

std::vector<AnimationClip> twoClips() {
    return {swayClip("Wave", glm::vec3(0.0f, 0.0f, 1.0f), 0.3f), swayClip("Twist", glm::vec3(0.0f, 1.0f, 0.0f), 0.5f)};
}

uint32_t addRig(AnimationLibrary& library, const std::string& key = "chain", std::vector<AnimationClip> clips = twoClips()) {
    return library.Insert(key, chainRig(), std::move(clips));
}


// One animated unit as a test asks for it: what it plays, when, and what else is on it.
struct UnitSpec {
    std::string clip{"Wave"};
    float time{0.5f};
    float x{0.0f};
    bool loop{true};
    bool playing{true};
    uint64_t id{0};   // an IdComponent when not 0
    std::function<void(entt::registry&, entt::entity)> extra;
};

// A registry of units of one rig, built in the order of `specs`, each with a drawn box from -0.5 to 0.5.
struct Crowd {
    AnimationLibrary library;
    entt::registry registry;
    std::vector<entt::entity> units;
    uint32_t rig{0};

    explicit Crowd(const std::vector<UnitSpec>& specs) {
        rig = addRig(library);
        for (const UnitSpec& spec : specs) {
            const entt::entity unit = registry.create();
            auto& animator = registry.emplace<AnimatorComponent>(unit);
            animator.clipName = spec.clip;
            animator.activeClip = spec.clip;
            animator.time = spec.time;
            animator.loop = spec.loop;
            animator.playing = spec.playing;
            if (spec.id != 0) registry.emplace<IdComponent>(unit).value = spec.id;
            registry.emplace<SkinnedMeshComponent>(unit).skeletonID = rig;
            auto& renderable = registry.emplace<RenderableComponent>(unit);
            renderable.localBoundsMin = glm::vec3(-0.5f);
            renderable.localBoundsMax = glm::vec3(0.5f);
            registry.emplace<WorldTransformComponent>(unit).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(spec.x, 0.0f, 0.0f));
            if (spec.extra) spec.extra(registry, unit);
            units.push_back(unit);
        }
    }

    void pose() { AnimationSystem::EvaluatePoses(registry, library); }

    const std::vector<glm::mat4>& matrices(size_t i) { return registry.get<SkinnedMeshComponent>(units[i]).jointMatrices; }
    int32_t base(size_t i) { return registry.get<SkinnedMeshComponent>(units[i]).paletteBase; }
};

bool sameBytes(const std::vector<glm::mat4>& a, const std::vector<glm::mat4>& b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(glm::mat4)) == 0);
}

// Each unit's slice of the gathered palette is its own matrices, byte for byte.
bool sliceIsOwn(const std::vector<glm::mat4>& palette, int32_t base, const std::vector<glm::mat4>& own) {
    if (base < 0 || static_cast<size_t>(base) + own.size() > palette.size()) return false;
    return std::memcmp(palette.data() + base, own.data(), own.size() * sizeof(glm::mat4)) == 0;
}

uint32_t gather(entt::registry& registry, std::vector<glm::mat4>& palette, uint32_t capacity = 4096, uint32_t* dropped = nullptr) {
    return AnimationSystem::GatherPalettes(registry, palette, capacity, dropped, nullptr);
}

// Three states of four units each: the unit i plays state i / 4.
std::vector<UnitSpec> threeStates() {
    std::vector<UnitSpec> specs;
    for (int i = 0; i < 12; ++i) {
        UnitSpec spec;
        spec.clip = i / 4 == 2 ? "Twist" : "Wave";
        spec.time = i / 4 == 1 ? 1.25f : 0.5f;
        spec.x = static_cast<float>(i);
        specs.push_back(spec);
    }
    return specs;
}

} // namespace

// ResolveClip answers as FindClip does, however it got there.
static void testAClipSlotAnswersAsTheSearchDoes() {
    AnimationLibrary library;
    const uint32_t rig = addRig(library);
    SkinnedMeshComponent skin;
    skin.skeletonID = rig;

    const std::vector<std::string> names = {"Wave", "Twist", "", "Missing", "Twist", "Wave", "Missing", "", "Wave"};
    for (const std::string& name : names) {
        const AnimationClip* expected = library.FindClip(rig, name);
        CHECK_MSG(AnimationSystem::ResolveClip(library, skin, name) == expected, "the first ask of '" + name + "'");
        CHECK_MSG(AnimationSystem::ResolveClip(library, skin, name) == expected, "and the second of '" + name + "'");
    }
}

// Once resolved, a name is not searched for again: a slot that names a LATER clip of the same name is taken, where a search would give the first.
static void testAResolvedSlotIsNotSearchedAgain() {
    AnimationLibrary library;
    const uint32_t rig = addRig(library, "twins",
                                {swayClip("A", glm::vec3(1, 0, 0), 0.1f), swayClip("Dup", glm::vec3(1, 0, 0), 0.2f), swayClip("Dup", glm::vec3(1, 0, 0), 0.3f)});
    SkinnedMeshComponent skin;
    skin.skeletonID = rig;
    const auto* clips = library.GetClips(rig);
    CHECK(clips != nullptr);
    if (clips == nullptr) return;

    CHECK_MSG(AnimationSystem::ResolveClip(library, skin, "Dup") == &(*clips)[1], "the first of the name");
    CHECK_EQ(skin.clipSlot, 1);
    skin.clipSlot = 2;
    CHECK_MSG(AnimationSystem::ResolveClip(library, skin, "Dup") == &(*clips)[2], "the slot is taken, not searched");

    // A slot that no longer names what is asked (another rig in the same place, a reload that reordered) is searched.
    skin.clipSlot = 0;
    CHECK_MSG(AnimationSystem::ResolveClip(library, skin, "Dup") == &(*clips)[1], "a stale slot is searched");
    skin.clipSlot = 1;
    skin.clipSlotGeneration += 1;
    skin.clipSlot = 2;
    CHECK_MSG(AnimationSystem::ResolveClip(library, skin, "Dup") == &(*clips)[1], "another generation is searched");
    skin.clipSlot = 40;
    CHECK_MSG(AnimationSystem::ResolveClip(library, skin, "Dup") == &(*clips)[1], "a slot past the end is searched");

    SkinnedMeshComponent none;
    CHECK_MSG(AnimationSystem::ResolveClip(library, none, "A") == nullptr, "no rig, no clip");
}

// The same units, the same states: with sharing three slices serve twelve units, and each slice is bit for bit what its unit is without sharing.
static void testSharedPosesMatchTheUnsharedOnes() {
    Crowd plain(threeStates());
    plain.pose();
    std::vector<glm::mat4> plainPalette;
    CHECK_EQ(gather(plain.registry, plainPalette), 12u * kJoints);

    Crowd shared(threeStates());
    AnimationBudget::Get(shared.registry).sharePoses = true;
    shared.pose();
    const AnimationBudgetStats stats = AnimationBudget::Get(shared.registry).stats;
    CHECK_EQ(stats.evaluated, 3u);
    CHECK_EQ(stats.shared, 9u);

    std::vector<glm::mat4> palette;
    CHECK_EQ(gather(shared.registry, palette), 3u * kJoints);
    CHECK_EQ(palette.size(), static_cast<size_t>(3u * kJoints));
    std::set<int32_t> bases;
    for (size_t i = 0; i < 12; ++i) {
        bases.insert(shared.base(i));
        CHECK_MSG(sliceIsOwn(palette, shared.base(i), plain.matrices(i)), "unit " + std::to_string(i) + " reads the pose it has alone");
        CHECK_MSG(sameBytes(shared.matrices(i), plain.matrices(i)), "and holds it");
        CHECK_EQ(shared.base(i), shared.base(i / 4 * 4));
    }
    CHECK_EQ(bases.size(), static_cast<size_t>(3));
    // The control of this oracle: different states really are different poses.
    CHECK(!sameBytes(plain.matrices(0), plain.matrices(4)));
    CHECK(!sameBytes(plain.matrices(0), plain.matrices(8)));
    // The posed bounds of a follower are the ones it has alone.
    for (size_t i = 0; i < 12; ++i) {
        const auto& a = plain.registry.get<RenderableComponent>(plain.units[i]);
        const auto& b = shared.registry.get<RenderableComponent>(shared.units[i]);
        CHECK_MSG(a.localBoundsMin == b.localBoundsMin && a.localBoundsMax == b.localBoundsMax, "bounds of unit " + std::to_string(i));
    }

    // And a registry with a default budget, or none, is served as before.
    Crowd untouched(threeStates());
    AnimationBudget::Get(untouched.registry);
    untouched.pose();
    std::vector<glm::mat4> again;
    CHECK_EQ(gather(untouched.registry, again), 12u * kJoints);
    CHECK(sameBytes(again, plainPalette));
    for (size_t i = 0; i < 12; ++i) CHECK_EQ(untouched.base(i), plain.base(i));
}

// What makes a unit its own: a time a millisecond off, a cross-fade, an override, IK, a graph, the tick. An override that turns nothing does not.
static void testWhatIsNotTheSameIsNotShared() {
    const auto blending = [](entt::registry& registry, entt::entity unit) {
        auto& animator = registry.get<AnimatorComponent>(unit);
        animator.blendFromClip = "Twist";
        animator.blendFromTime = 0.5f;
        animator.blendTotal = 0.5f;
        animator.blendRemaining = 0.25f;
    };
    const auto turned = [](entt::registry& registry, entt::entity unit) {
        auto& override = registry.emplace<JointOverrideComponent>(unit);
        override.count = 1;
        override.overrides[0].joint = "joint1";
        override.overrides[0].rotation = glm::angleAxis(0.7f, glm::vec3(1.0f, 0.0f, 0.0f));
    };
    const auto noOverride = [](entt::registry& registry, entt::entity unit) { registry.emplace<JointOverrideComponent>(unit); };
    const auto ik = [](entt::registry& registry, entt::entity unit) { registry.emplace<IKComponent>(unit); };
    const auto footIk = [](entt::registry& registry, entt::entity unit) { registry.emplace<FootIKComponent>(unit); };
    const auto graph = [](entt::registry& registry, entt::entity unit) { registry.emplace<AnimationGraphComponent>(unit).graphPath = "no/such.graph"; };
    const auto ticked = [](entt::registry& registry, entt::entity unit) { registry.get<AnimatorComponent>(unit).simulated = true; };
    const auto emptyGraph = [](entt::registry& registry, entt::entity unit) { registry.emplace<AnimationGraphComponent>(unit); };

    // Units 0 and 1 are a pair in the plain state; each of the others differs from them by one thing.
    std::vector<UnitSpec> specs(11);
    specs[2].time = 0.501f;
    specs[3].extra = blending;
    specs[4].extra = turned;
    specs[5].extra = noOverride;
    specs[6].extra = ik;
    specs[7].extra = footIk;
    specs[8].extra = graph;
    specs[9].extra = ticked;
    specs[10].extra = emptyGraph;

    Crowd plain(specs);
    plain.pose();
    Crowd shared(specs);
    AnimationBudget::Get(shared.registry).sharePoses = true;
    shared.pose();
    std::vector<glm::mat4> palette;
    gather(shared.registry, palette);

    for (size_t i = 0; i < specs.size(); ++i) {
        CHECK_MSG(sliceIsOwn(palette, shared.base(i), plain.matrices(i)), "unit " + std::to_string(i) + " reads its own pose");
    }
    // The pair and the two that change nothing (an override of count 0, a graph with no path) are one slot; each of the rest is its own.
    CHECK_EQ(shared.base(1), shared.base(0));
    CHECK_EQ(shared.base(5), shared.base(0));
    CHECK_EQ(shared.base(10), shared.base(0));
    std::set<int32_t> own;
    for (const size_t i : {size_t{2}, size_t{3}, size_t{4}, size_t{6}, size_t{7}, size_t{8}, size_t{9}}) {
        CHECK_MSG(shared.base(i) != shared.base(0), "unit " + std::to_string(i) + " has its own slot");
        own.insert(shared.base(i));
    }
    CHECK_EQ(own.size(), static_cast<size_t>(7));
}

// A shared palette fits where twelve slices did not; a group that does not fit drops each of its members, and a group is counted once when choosing.
static void testASharedCrowdAndTheCapacity() {
    Crowd plain(threeStates());
    plain.pose();
    std::vector<glm::mat4> palette;
    uint32_t dropped = 99;
    CHECK_EQ(gather(plain.registry, palette, 3u * kJoints, &dropped), 3u * kJoints);
    CHECK_EQ(dropped, 9u);

    Crowd shared(threeStates());
    AnimationBudget::Get(shared.registry).sharePoses = true;
    shared.pose();
    CHECK_EQ(gather(shared.registry, palette, 3u * kJoints, &dropped), 3u * kJoints);
    CHECK_EQ(dropped, 0u);
    CHECK_EQ(gather(shared.registry, palette, 2u * kJoints, &dropped), 2u * kJoints);
    CHECK_EQ(dropped, 4u);
    uint32_t unserved = 0;
    for (size_t i = 0; i < 12; ++i) unserved += shared.base(i) < 0 ? 1u : 0u;
    CHECK_EQ(unserved, 4u);

    // A view that sees only some of them does not change who is served when every group fits: demand is the groups', not the units'.
    std::vector<UnitSpec> specs = threeStates();
    for (size_t i = 8; i < 12; ++i) specs[i].x = 1000.0f;   // state C is behind the camera's edge
    Crowd far(specs);
    AnimationBudget::Get(far.registry).sharePoses = true;
    far.pose();
    const Frustum view = Frustum::FromMatrix(glm::ortho(-20.0f, 20.0f, -20.0f, 20.0f, -20.0f, 20.0f));
    std::vector<glm::mat4> unseen;
    gather(far.registry, unseen, 3u * kJoints);
    std::vector<int32_t> without;
    for (size_t i = 0; i < 12; ++i) without.push_back(far.base(i));
    AnimationSystem::GatherPalettes(far.registry, unseen, 3u * kJoints, &dropped, &view);
    CHECK_EQ(dropped, 0u);
    for (size_t i = 0; i < 12; ++i) CHECK_EQ(far.base(i), without[i]);
    // The control: when the groups do not fit, the view does decide.
    AnimationSystem::GatherPalettes(far.registry, unseen, 2u * kJoints, &dropped, &view);
    CHECK_EQ(far.base(8), -1);
    CHECK(far.base(0) >= 0 && far.base(4) >= 0);
}

// Groups are the pass's: one that is not shared any more is not, and matrices written over after the pass are drawn as written.
static void testGroupsDoNotOutliveThePass() {
    Crowd crowd(threeStates());
    AnimationBudget& budget = AnimationBudget::Get(crowd.registry);
    budget.sharePoses = true;
    crowd.pose();
    std::vector<glm::mat4> palette;
    CHECK_EQ(gather(crowd.registry, palette), 3u * kJoints);

    // A layer writes over one unit's matrices after the pass: it keeps a slot of its own, with what was written.
    auto& written = crowd.registry.get<SkinnedMeshComponent>(crowd.units[1]).jointMatrices;
    written[0][3][0] += 1.0f;
    const std::vector<glm::mat4> copy = written;
    CHECK_EQ(gather(crowd.registry, palette), 4u * kJoints);
    CHECK(sliceIsOwn(palette, crowd.base(1), copy));
    CHECK(crowd.base(1) != crowd.base(0));

    budget.sharePoses = false;
    crowd.pose();
    CHECK_EQ(gather(crowd.registry, palette), 12u * kJoints);
    CHECK_EQ(budget.stats.shared, 0u);

    // A unit that stops being shareable leaves its group: here the one the gather meets first (the last made) starts to blend, and the other two still share.
    Crowd three(std::vector<UnitSpec>(3));
    AnimationBudget& small = AnimationBudget::Get(three.registry);
    small.sharePoses = true;
    three.pose();
    CHECK_EQ(gather(three.registry, palette), kJoints);
    auto& animator = three.registry.get<AnimatorComponent>(three.units[2]);
    animator.blendFromClip = "Twist";
    animator.blendTotal = 0.5f;
    animator.blendRemaining = 0.25f;
    three.pose();
    CHECK_EQ(gather(three.registry, palette), 2u * kJoints);
    CHECK_EQ(three.base(0), three.base(1));
}

// The bucket rule by itself: the start of the bucket the phase is in, a loop wrapping and a clip played once reaching its end.
static void testTheBucketRule() {
    const auto at = [](float time, bool loop, uint32_t offset = 0) { return AnimationSystem::BucketedTime(time, 2.0f, loop, 4, offset); };
    CHECK_EQ(at(0.0f, true), 0.0f);
    CHECK_EQ(at(0.49f, true), 0.0f);
    CHECK_EQ(at(0.5f, true), 0.5f);
    CHECK_EQ(at(0.99f, true), 0.5f);
    CHECK_EQ(at(1.99f, true), 1.5f);
    CHECK_EQ(at(2.0f, true), 0.0f);
    CHECK_EQ(at(2.6f, true), 0.5f);
    CHECK_EQ(at(-0.01f, true), 1.5f);
    CHECK_EQ(at(-1.0e-9f, true), 1.5f);   // wraps to a phase that rounds to 1: the last bucket
    CHECK_EQ(at(2.0f, false), 2.0f);
    CHECK_EQ(at(1.99f, false), 1.5f);
    CHECK_EQ(at(5.0f, false), 2.0f);
    CHECK_EQ(at(-1.0f, false), 0.0f);
    CHECK_EQ(at(0.1f, true, 1), 0.5f);
    CHECK_EQ(at(1.6f, true, 1), 0.0f);
    CHECK_EQ(at(0.1f, false, 1), 0.0f);
    // No buckets, or a clip with no length, changes nothing.
    CHECK_EQ(AnimationSystem::BucketedTime(0.37f, 2.0f, true, 0, 3), 0.37f);
    CHECK_EQ(AnimationSystem::BucketedTime(0.37f, 0.0f, true, 4, 0), 0.37f);
}

// Each unit's pose against the same clip alone at `expected`, after a budget of four buckets.
void expectPosesOf(Crowd& crowd, const std::vector<UnitSpec>& expected) {
    Crowd plain(expected);
    plain.pose();
    for (size_t i = 0; i < expected.size(); ++i) {
        CHECK_MSG(sameBytes(crowd.matrices(i), plain.matrices(i)), "unit " + std::to_string(i) + " is posed at " + std::to_string(expected[i].time));
    }
}

static void testQuantisedPhases() {
    std::vector<UnitSpec> specs(7);
    specs[0].time = 0.05f;
    specs[1].time = 0.49f;
    specs[2].time = 0.51f;
    specs[3].time = 2.01f;    // wraps to the first bucket
    specs[4].time = 1.99f;
    specs[4].loop = false;    // played once: the last bucket
    specs[5].time = 2.0f;
    specs[5].loop = false;    // and at its end
    specs[6].time = 0.3f;
    specs[6].playing = false; // parked by a game: drawn where it is
    Crowd crowd(specs);
    AnimationBudget& budget = AnimationBudget::Get(crowd.registry);
    budget.sharePoses = true;
    budget.phaseBuckets = 4;
    crowd.pose();

    std::vector<UnitSpec> expected = specs;
    expected[0].time = expected[1].time = expected[3].time = 0.0f;
    expected[2].time = 0.5f;
    expected[4].time = 1.5f;
    expected[5].time = 2.0f;
    expectPosesOf(crowd, expected);
    CHECK_EQ(budget.stats.evaluated, 5u);
    CHECK_EQ(budget.stats.shared, 2u);
    // The clock is left alone: only what is sampled is quantised.
    CHECK_EQ(crowd.registry.get<AnimatorComponent>(crowd.units[1]).time, 0.49f);

    // The control: with no buckets the seven are seven, and posed where they stand.
    budget.phaseBuckets = 0;
    crowd.pose();
    expectPosesOf(crowd, specs);
    CHECK_EQ(budget.stats.shared, 0u);

    // Without sharing there is nothing to quantise for.
    budget.phaseBuckets = 4;
    budget.sharePoses = false;
    crowd.pose();
    expectPosesOf(crowd, specs);
}

// Spread: a crowd that spawned in step does not march in step, each unit a whole number of buckets off by its stable id, and the same number every frame.
static void testSpreadPhases() {
    std::vector<UnitSpec> specs(40);
    for (size_t i = 0; i < specs.size(); ++i) specs[i].id = i + 1;
    specs[39].loop = false;
    specs[39].time = 0.1f;

    Crowd crowd(specs);
    AnimationBudget& budget = AnimationBudget::Get(crowd.registry);
    budget.sharePoses = true;
    budget.phaseBuckets = 8;
    budget.spreadPhases = true;
    crowd.pose();
    std::vector<glm::mat4> palette;
    const uint32_t spreadCount = gather(crowd.registry, palette) / kJoints;
    CHECK_MSG(spreadCount >= 5 && spreadCount <= 9, "eight buckets of looping units and one played once, got " + std::to_string(spreadCount));
    std::vector<std::vector<glm::mat4>> first;
    for (size_t i = 0; i < specs.size(); ++i) first.push_back(crowd.matrices(i));
    crowd.pose();
    for (size_t i = 0; i < specs.size(); ++i) CHECK_MSG(sameBytes(crowd.matrices(i), first[i]), "the same offset next frame");

    // Stable by id: the same ids in another registry, made in another order, are posed the same.
    std::vector<UnitSpec> reversed(specs.rbegin(), specs.rend());
    Crowd other(reversed);
    AnimationBudget::Get(other.registry) = budget;
    other.pose();
    for (size_t i = 0; i < specs.size(); ++i) CHECK_MSG(sameBytes(other.matrices(specs.size() - 1 - i), first[i]), "id " + std::to_string(i + 1));

    // A clip played once is not moved: it is posed at its own bucket's start.
    std::vector<UnitSpec> start(1);
    start[0].time = 0.0f;
    Crowd alone(start);
    alone.pose();
    CHECK(sameBytes(first[39], alone.matrices(0)));

    // The control: without spread the looping ones are one, and the one played once its own.
    budget.spreadPhases = false;
    crowd.pose();
    CHECK_EQ(gather(crowd.registry, palette) / kJoints, 2u);
}

// The largest difference of any matrix element, for two poses that should be the same but for rounding.
float furthest(const std::vector<glm::mat4>& a, const std::vector<glm::mat4>& b) {
    if (a.size() != b.size()) return 1000.0f;
    float most = 0.0f;
    for (size_t i = 0; i < a.size(); ++i) {
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) most = std::max(most, std::abs(a[i][c][r] - b[i][c][r]));
        }
    }
    return most;
}

// A spread unit is moved along its loop by its own offset in every state it is drawn in: a cross-fade from start to end, a pause, an override, IK. Were the offset
// only in the shared state, each of these would drop it on the way in and put it back on the way out: a pop to another point of the loop. The clock is held at a
// bucket's start, where quantising changes nothing, so a unit that changes state is compared with itself marching.
static void testASpreadUnitKeepsItsPlaceInEveryState() {
    std::vector<UnitSpec> specs(16);
    for (size_t i = 0; i < specs.size(); ++i) specs[i].id = i + 1;   // 0.5 of 2 s: the start of bucket 2 of 8
    specs[15].loop = false;                                          // a clip played once is not moved in any state
    Crowd crowd(specs);
    AnimationBudget& budget = AnimationBudget::Get(crowd.registry);
    budget.sharePoses = true;
    budget.phaseBuckets = 8;
    budget.spreadPhases = true;

    // Every unit playing `clip` at 0.5 with nothing else on it, and the poses it then has. All but the last loop, unless `loops` is off.
    bool loops = true;
    const auto marching = [&](const std::string& clip) {
        for (const entt::entity unit : crowd.units) {
            auto& animator = crowd.registry.get<AnimatorComponent>(unit);
            animator.loop = loops && unit != crowd.units.back();
            animator.clipName = animator.activeClip = clip;
            animator.time = 0.5f;
            animator.playing = true;
            animator.blendRemaining = animator.blendTotal = 0.0f;
            animator.blendFromClip.clear();
            crowd.registry.remove<JointOverrideComponent, IKComponent, FootIKComponent>(unit);
        }
        crowd.pose();
        std::vector<std::vector<glm::mat4>> poses;
        for (size_t i = 0; i < crowd.units.size(); ++i) poses.push_back(crowd.matrices(i));
        return poses;
    };
    const auto wave = marching("Wave");
    const auto twist = marching("Twist");
    std::set<size_t> distinct;
    for (size_t i = 0; i < wave.size(); ++i) {
        size_t first = 0;
        while (!sameBytes(wave[first], wave[i])) ++first;
        distinct.insert(first);
    }
    CHECK_MSG(distinct.size() >= 4, "the units are moved by different offsets, got " + std::to_string(distinct.size()) + " poses");

    // The state is put on every unit, posed, and held against what it was.
    const auto in = [&](const std::string& state, const std::function<void(entt::entity)>& put, const std::vector<std::vector<glm::mat4>>& expected, float within) {
        marching("Wave");
        for (const entt::entity unit : crowd.units) put(unit);
        crowd.pose();
        for (size_t i = 0; i < crowd.units.size(); ++i) {
            CHECK_MSG(furthest(crowd.matrices(i), expected[i]) <= within,
                      state + " moves unit " + std::to_string(i + 1) + " by " + std::to_string(furthest(crowd.matrices(i), expected[i])));
        }
    };
    const auto animator = [&](entt::entity unit) -> AnimatorComponent& { return crowd.registry.get<AnimatorComponent>(unit); };
    in("a pause", [&](entt::entity unit) { animator(unit).playing = false; }, wave, 0.0f);
    in("an override that turns nothing", [&](entt::entity unit) {
        auto& override = crowd.registry.emplace<JointOverrideComponent>(unit);
        override.count = 1;
        override.overrides[0].joint = "no_such_joint";
    }, wave, 0.0f);
    in("IK", [&](entt::entity unit) { crowd.registry.emplace<IKComponent>(unit); }, wave, 0.0f);
    in("foot IK", [&](entt::entity unit) { crowd.registry.emplace<FootIKComponent>(unit); }, wave, 0.0f);

    // A cross-fade out of Wave into Twist: at its first frame the pose is Wave's as it marched (weight 0), at its last Twist's as it will march (weight 1).
    const auto fading = [&](entt::entity unit, float time, float fromTime, float remaining) {
        auto& a = animator(unit);
        a.clipName = a.activeClip = "Twist";
        a.time = time;
        a.blendFromClip = "Wave";
        a.blendFromTime = fromTime;
        a.blendTotal = 0.5f;
        a.blendRemaining = remaining;
    };
    const auto starting = [&](entt::entity unit) { fading(unit, 0.0f, 0.5f, 0.5f); };
    const auto ending = [&](entt::entity unit) { fading(unit, 0.5f, 1.25f, 1.0e-30f); };
    in("the start of a cross-fade", starting, wave, 1.0e-4f);
    in("the end of a cross-fade", ending, twist, 1.0e-4f);

    // From a loop into a clip played once (a walk into a death) and back, the loop flag changing with the clip: the side faded from stays where it was drawn, on
    // the first frame of the fade and on those after it.
    const auto switched = [&](const std::string& state, bool fromALoop) {
        loops = fromALoop;
        const auto drawn = marching("Wave");
        for (const entt::entity unit : crowd.units) {
            fading(unit, 0.0f, 0.5f, 0.5f);
            animator(unit).loop = !fromALoop && unit != crowd.units.back();
        }
        for (int frame = 0; frame < 2; ++frame) {
            crowd.pose();
            for (size_t i = 0; i < crowd.units.size(); ++i) {
                CHECK_MSG(furthest(crowd.matrices(i), drawn[i]) <= 1.0e-4f,
                          state + " moves unit " + std::to_string(i + 1) + " by " + std::to_string(furthest(crowd.matrices(i), drawn[i])) + " on frame " + std::to_string(frame));
            }
        }
        loops = true;
    };
    switched("a cross-fade into a clip played once", true);
    switched("a cross-fade out of a clip played once", false);
    // With the phases switched off in the middle of a run, a fade takes nothing from what was drawn before: every unit fades from the clip where it is.
    for (const uint32_t buckets : {0u, 8u}) {
        marching("Wave");
        budget.phaseBuckets = buckets;
        budget.spreadPhases = false;
        for (const entt::entity unit : crowd.units) fading(unit, 0.0f, 0.5f, 0.5f);
        crowd.pose();
        for (size_t i = 0; i < crowd.units.size(); ++i) {
            CHECK_MSG(furthest(crowd.matrices(i), wave.back()) <= 1.0e-4f,
                      "unit " + std::to_string(i + 1) + " is not where the clip is with " + std::to_string(buckets) + " buckets and no spread");
        }
        budget.phaseBuckets = 8;
        budget.spreadPhases = true;
    }

    // The units posed by jobs are moved the same.
    JobSystem::Initialize(3);
    budget.parallel = true;
    in("the start of a cross-fade on the jobs", starting, wave, 1.0e-4f);
    in("the end of a cross-fade on the jobs", ending, twist, 1.0e-4f);
    CHECK(budget.stats.parallel > 0u);
    switched("a cross-fade into a clip played once, on the jobs", true);
    switched("a cross-fade out of a clip played once, on the jobs", false);
    in("a pause on the jobs", [&](entt::entity unit) { animator(unit).playing = false; }, wave, 0.0f);
    budget.parallel = false;
    JobSystem::Shutdown();
}

// A crowd seen by an orthographic camera looking down -Z from the origin that sees from -20 to 20 across; the unit at x is `x` from it.
void seeFromOrigin(entt::registry& registry) {
    registry.ctx().insert_or_assign<AnimationView>(
        AnimationView{glm::ortho(-20.0f, 20.0f, -20.0f, 20.0f, -20.0f, 20.0f), glm::vec3(0.0f)});
}

void setTime(Crowd& crowd, float time) {
    for (const entt::entity unit : crowd.units) crowd.registry.get<AnimatorComponent>(unit).time = time;
}

// Whether unit i shows the pose of its clip at `time`.
bool showsTime(Crowd& crowd, size_t i, float time) {
    std::vector<UnitSpec> one(1);
    one[0].time = time;
    one[0].clip = crowd.registry.get<AnimatorComponent>(crowd.units[i]).clipName;
    Crowd plain(one);
    plain.pose();
    return sameBytes(crowd.matrices(i), plain.matrices(0));
}

// Unit 0 is seen, units 1 and 2 are far to the side.
std::vector<UnitSpec> oneSeenTwoNot() {
    std::vector<UnitSpec> specs(3);
    specs[1].x = 1000.0f;
    specs[2].x = 1001.0f;
    return specs;
}

static void testAnUnseenUnitHoldsItsPose() {
    Crowd crowd(oneSeenTwoNot());
    AnimationBudget& budget = AnimationBudget::Get(crowd.registry);
    budget.offscreenInterval = 0;

    // No camera seen yet: all are posed, every frame.
    setTime(crowd, 0.25f);
    crowd.pose();
    setTime(crowd, 0.5f);
    crowd.pose();
    CHECK_EQ(budget.stats.held, 0u);
    CHECK_EQ(budget.stats.evaluated, 3u);
    CHECK(showsTime(crowd, 1, 0.5f));

    seeFromOrigin(crowd.registry);
    setTime(crowd, 0.75f);
    crowd.pose();
    CHECK_EQ(budget.stats.held, 2u);
    CHECK_EQ(budget.stats.evaluated, 1u);
    CHECK(showsTime(crowd, 0, 0.75f));
    CHECK(showsTime(crowd, 1, 0.5f));
    CHECK(showsTime(crowd, 2, 0.5f));

    // The control: an interval of 1 is every frame.
    budget.offscreenInterval = 1;
    crowd.pose();
    CHECK(showsTime(crowd, 1, 0.75f));

    // A unit never posed by the budget is posed whatever its interval.
    Crowd fresh(oneSeenTwoNot());
    AnimationBudget::Get(fresh.registry).offscreenInterval = 0;
    seeFromOrigin(fresh.registry);
    fresh.pose();
    CHECK_EQ(AnimationBudget::Get(fresh.registry).stats.evaluated, 3u);
    CHECK(showsTime(fresh, 1, 0.5f));
}

// An overlay camera or a picture something shows is a view too (HP2, HP3 with HS14): a unit it sees is posed as often as that view would pose it.
static void testAUnitAnotherViewSeesIsPosedForIt() {
    Crowd crowd(oneSeenTwoNot());
    AnimationBudget& budget = AnimationBudget::Get(crowd.registry);
    budget.offscreenInterval = 0;
    for (const entt::entity unit : crowd.units) crowd.registry.get<RenderableComponent>(unit).renderLayers = 0x2u;
    setTime(crowd, 0.5f);
    crowd.pose();

    // The other view is where units 1 and 2 are, and draws layer 2.
    const auto look = [&](uint32_t layerMask) {
        seeFromOrigin(crowd.registry);
        AnimationView& view = crowd.registry.ctx().get<AnimationView>();
        view.also.push_back({glm::ortho(980.0f, 1020.0f, -20.0f, 20.0f, -20.0f, 20.0f), glm::vec3(1000.0f, 0.0f, 0.0f), layerMask});
    };
    setTime(crowd, 0.75f);
    look(0x2u);
    crowd.pose();
    CHECK_EQ(budget.stats.held, 0u);
    CHECK(showsTime(crowd, 1, 0.75f));
    CHECK(showsTime(crowd, 2, 0.75f));

    // CONTROL: a view that does not draw their layer is no view of them.
    setTime(crowd, 1.0f);
    look(0x4u);
    crowd.pose();
    CHECK_EQ(budget.stats.held, 2u);
    CHECK(showsTime(crowd, 1, 0.75f));

    // A distance tier is measured from the view that sees: far from the main camera and near the other one is near.
    budget.tiers = {{50.0f, 0}};
    setTime(crowd, 1.25f);
    look(0x2u);
    crowd.pose();
    CHECK_EQ(budget.stats.held, 0u);
    CHECK(showsTime(crowd, 1, 1.25f));
}

static void testIntervalsTakeTurns() {
    Crowd crowd(oneSeenTwoNot());
    AnimationBudget& budget = AnimationBudget::Get(crowd.registry);
    budget.offscreenInterval = 4;
    seeFromOrigin(crowd.registry);
    crowd.pose();

    int posed[3] = {0, 0, 0};
    int together = 0;
    for (int step = 1; step <= 8; ++step) {
        const float time = 0.5f + 0.01f * static_cast<float>(step);
        setTime(crowd, time);
        crowd.pose();
        int off = 0;
        for (size_t i = 0; i < 3; ++i) {
            if (showsTime(crowd, i, time)) {
                ++posed[i];
                if (i != 0) ++off;
            }
        }
        together += off == 2 ? 1 : 0;
    }
    CHECK_EQ(posed[0], 8);
    CHECK_EQ(posed[1], 2);
    CHECK_EQ(posed[2], 2);
    CHECK_MSG(together == 0, "two units of consecutive index are not posed on the same frame");
}

static void testDistanceTiers() {
    std::vector<UnitSpec> specs(3);
    specs[0].x = 5.0f;
    specs[1].x = 12.0f;
    specs[2].x = 18.0f;
    Crowd crowd(specs);
    AnimationBudget& budget = AnimationBudget::Get(crowd.registry);
    budget.tiers = {{15.0f, 0u}, {8.0f, 2u}};   // the farther tier first: the order they are listed in does not matter
    seeFromOrigin(crowd.registry);
    crowd.pose();
    int posed[3] = {0, 0, 0};
    for (int step = 1; step <= 6; ++step) {
        const float time = 0.5f + 0.01f * static_cast<float>(step);
        setTime(crowd, time);
        crowd.pose();
        for (size_t i = 0; i < 3; ++i) posed[i] += showsTime(crowd, i, time) ? 1 : 0;
    }
    CHECK_EQ(posed[0], 6);
    CHECK_EQ(posed[1], 3);
    CHECK_EQ(posed[2], 0);

    // The off-screen interval and the tier's: the slower wins. Unit 1 is turned invisible.
    budget.offscreenInterval = 3;
    crowd.registry.get<RenderableComponent>(crowd.units[1]).isVisible = false;
    int hidden = 0;
    for (int step = 1; step <= 6; ++step) {
        const float time = 0.8f + 0.01f * static_cast<float>(step);
        setTime(crowd, time);
        crowd.pose();
        hidden += showsTime(crowd, 1, time) ? 1 : 0;
    }
    CHECK_EQ(hidden, 2);
}

// Whatever its interval a unit is posed when what it plays changes, while it fades to it, and once when a clip played once ends.
static void testWhatForcesAPose() {
    std::vector<UnitSpec> specs(2);
    specs[0].x = 1000.0f;
    specs[1].x = 1001.0f;
    specs[1].loop = false;
    Crowd crowd(specs);
    AnimationBudget& budget = AnimationBudget::Get(crowd.registry);
    budget.offscreenInterval = 0;
    seeFromOrigin(crowd.registry);
    crowd.pose();
    AnimationSystem::Advance(crowd.registry, crowd.library, 0.1f);
    crowd.pose();
    CHECK_EQ(budget.stats.held, 2u);

    // A change of clip: posed while it fades and once it has, then held.
    crowd.registry.get<AnimatorComponent>(crowd.units[0]).clipName = "Twist";
    crowd.registry.get<AnimatorComponent>(crowd.units[0]).blendDuration = 0.2f;
    int posedFrames = 0;
    float lastPosed = -1.0f;
    for (int frame = 0; frame < 6; ++frame) {
        AnimationSystem::Advance(crowd.registry, crowd.library, 0.1f);
        crowd.pose();
        if (budget.stats.evaluated >= 1u) {
            ++posedFrames;
            lastPosed = crowd.registry.get<AnimatorComponent>(crowd.units[0]).time;
        }
    }
    CHECK_MSG(posedFrames >= 2 && posedFrames <= 3, "got " + std::to_string(posedFrames));
    CHECK_EQ(budget.stats.held, 2u);
    // The new clip, without the old one, at the time of its last posing: not at the clock's, which has run on.
    CHECK(showsTime(crowd, 0, lastPosed));
    CHECK(!showsTime(crowd, 0, crowd.registry.get<AnimatorComponent>(crowd.units[0]).time));

    // A change with no cross-fade is posed once too.
    crowd.registry.get<AnimatorComponent>(crowd.units[0]).clipName = "Wave";
    crowd.registry.get<AnimatorComponent>(crowd.units[0]).blendDuration = 0.0f;
    AnimationSystem::Advance(crowd.registry, crowd.library, 0.1f);
    crowd.pose();
    CHECK_EQ(budget.stats.evaluated, 1u);
    CHECK(showsTime(crowd, 0, crowd.registry.get<AnimatorComponent>(crowd.units[0]).time));
    crowd.pose();
    CHECK_EQ(budget.stats.held, 2u);

    // A clip played once, run to its end: the end pose is shown, and then it holds.
    for (int frame = 0; frame < 25; ++frame) {
        AnimationSystem::Advance(crowd.registry, crowd.library, 0.1f);
        crowd.pose();
    }
    CHECK(crowd.registry.get<AnimatorComponent>(crowd.units[1]).finished);
    CHECK(showsTime(crowd, 1, 2.0f));
    CHECK_EQ(budget.stats.held, 2u);
}

// A rig that changes under a held unit (another rig, or the same one reloaded) is posed again.
static void testARigChangePosesAgain() {
    AnimationLibrary library;
    const uint32_t first = addRig(library, "first");
    const uint32_t second = addRig(library, "second");
    entt::registry registry;
    const entt::entity unit = registry.create();
    registry.emplace<AnimatorComponent>(unit).clipName = "Wave";
    registry.emplace<SkinnedMeshComponent>(unit).skeletonID = first;
    registry.emplace<RenderableComponent>(unit);
    registry.emplace<WorldTransformComponent>(unit).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(1000.0f, 0.0f, 0.0f));
    AnimationBudget& budget = AnimationBudget::Get(registry);
    budget.offscreenInterval = 0;
    seeFromOrigin(registry);
    AnimationSystem::EvaluatePoses(registry, library);
    AnimationSystem::EvaluatePoses(registry, library);
    CHECK_EQ(budget.stats.held, 1u);
    registry.get<SkinnedMeshComponent>(unit).skeletonID = second;
    AnimationSystem::EvaluatePoses(registry, library);
    CHECK_EQ(budget.stats.evaluated, 1u);
    AnimationSystem::EvaluatePoses(registry, library);
    CHECK_EQ(budget.stats.held, 1u);

    const uint32_t reloaded = library.Acquire("assets/models/bender.gltf");
    registry.get<SkinnedMeshComponent>(unit).skeletonID = reloaded;
    registry.get<AnimatorComponent>(unit).clipName = "Bend";
    AnimationSystem::EvaluatePoses(registry, library);
    AnimationSystem::EvaluatePoses(registry, library);
    CHECK_EQ(budget.stats.held, 1u);
    CHECK(library.Reload("assets/models/bender.gltf"));
    AnimationSystem::EvaluatePoses(registry, library);
    CHECK_EQ(budget.stats.evaluated, 1u);
}

// A held unit's posed bounds are put back over the box SyncResources resets, and what a held unit holds is never copied by one that is posed.
static void testHeldUnitsKeepBoundsAndGiveNothing() {
    std::vector<UnitSpec> specs(2);
    specs[1].x = 1000.0f;   // the last made, so met first
    Crowd crowd(specs);
    AnimationBudget& budget = AnimationBudget::Get(crowd.registry);
    budget.offscreenInterval = 0;
    budget.sharePoses = true;
    seeFromOrigin(crowd.registry);
    crowd.pose();
    const auto posed = crowd.registry.get<RenderableComponent>(crowd.units[1]);
    CHECK(posed.localBoundsMax.y > 0.5f);   // the control: the pose widened it

    auto& reset = crowd.registry.get<RenderableComponent>(crowd.units[1]);
    reset.localBoundsMin = glm::vec3(-0.5f);
    reset.localBoundsMax = glm::vec3(0.5f);
    // A layer writes over the held unit's matrices.
    crowd.registry.get<SkinnedMeshComponent>(crowd.units[1]).jointMatrices[0][3][0] += 5.0f;
    crowd.pose();
    CHECK_EQ(budget.stats.held, 1u);
    CHECK_EQ(budget.stats.evaluated, 1u);
    CHECK_EQ(budget.stats.shared, 0u);
    CHECK(showsTime(crowd, 0, 0.5f));
    const auto& held = crowd.registry.get<RenderableComponent>(crowd.units[1]);
    CHECK(held.localBoundsMin == posed.localBoundsMin && held.localBoundsMax == posed.localBoundsMax);
    std::vector<glm::mat4> palette;
    CHECK_EQ(gather(crowd.registry, palette), 2u * kJoints);

    // Untouched, a held unit and a posed one at the same time are one slice.
    Crowd pair(std::vector<UnitSpec>(2));
    pair.registry.get<WorldTransformComponent>(pair.units[1]).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(1000.0f, 0.0f, 0.0f));
    AnimationBudget& both = AnimationBudget::Get(pair.registry);
    both.offscreenInterval = 0;
    both.sharePoses = true;
    seeFromOrigin(pair.registry);
    pair.pose();
    pair.pose();
    CHECK_EQ(both.stats.held, 1u);
    CHECK_EQ(gather(pair.registry, palette), kJoints);
}

// A unit on a graph holds its pose while its graph stands where it was. A change of graph or of a layer's state, a layer cross-fading and the end of a state played
// once are posed whatever its turn, as a clip's are. A twin with no budget says what each posing should show.
static void testAGraphUnitHoldsItsPoseUntilItsStateChanges() {
    const std::string text = R"({ "Version": 1, "Parameters": [ { "Name": "turn", "Type": "Trigger" }, { "Name": "die", "Type": "Trigger" } ],
        "Layers": [ { "Name": "Base", "States": [ { "Name": "Walk", "Clip": "Wave" }, { "Name": "Turn", "Clip": "Twist" }, { "Name": "Die", "Clip": "Twist", "Loop": false } ],
        "Transitions": [ { "From": "Walk", "To": "Turn", "When": [ { "Param": "turn" } ], "Duration": 0.2 }, { "From": "Turn", "To": "Die", "When": [ { "Param": "die" } ] } ] } ] })";
    const std::string other = R"({ "Version": 1, "Layers": [ { "Name": "Base", "States": [ { "Name": "Spin", "Clip": "Twist" } ] } ] })";
    const auto graphUnit = [&] {
        std::vector<UnitSpec> specs(1);
        specs[0].x = 1000.0f;   // unseen
        specs[0].extra = [](entt::registry& registry, entt::entity unit) { registry.emplace<AnimationGraphComponent>(unit).graphPath = "lod.graph"; };
        return specs;
    };
    Crowd crowd(graphUnit());
    Crowd twin(graphUnit());
    for (Crowd* c : {&crowd, &twin}) {
        CHECK(AnimationGraphLibrary::For(c->registry).Insert("lod.graph", text));
        CHECK(AnimationGraphLibrary::For(c->registry).Insert("other.graph", other));
    }
    AnimationBudget& budget = AnimationBudget::Get(crowd.registry);
    budget.offscreenInterval = 0;
    seeFromOrigin(crowd.registry);
    const auto component = [](Crowd& c) -> AnimationGraphComponent& { return c.registry.get<AnimationGraphComponent>(c.units[0]); };

    // One frame on both, and what the pass did with the unit.
    const auto frame = [&](float dt) {
        AnimationSystem::Advance(crowd.registry, crowd.library, dt);
        AnimationSystem::Advance(twin.registry, twin.library, dt);
        crowd.pose();
        twin.pose();
    };
    const auto posed = [&](const std::string& why) {
        CHECK_MSG(budget.stats.evaluated == 1u && budget.stats.held == 0u, why + ": posed");
        CHECK_MSG(sameBytes(crowd.matrices(0), twin.matrices(0)), why + ": as the twin with no budget");
    };
    const auto heldThrough = [&](float dt, const std::string& why) {
        const std::vector<glm::mat4> before = crowd.matrices(0);
        frame(dt);
        CHECK_MSG(budget.stats.evaluated == 0u && budget.stats.held == 1u, why + ": held");
        CHECK_MSG(sameBytes(crowd.matrices(0), before), why + ": its matrices are what they were");
        CHECK_MSG(!sameBytes(crowd.matrices(0), twin.matrices(0)), why + ": the twin moved on (the control)");
    };

    frame(0.1f);
    posed("never posed");
    heldThrough(0.1f, "walking off screen");

    // A transition and its cross-fade are on time, and the end of the fade is posed once more.
    for (Crowd* c : {&crowd, &twin}) AnimationGraphSystem::SetParameter(component(*c), "turn", 1.0);
    frame(0.05f);
    CHECK(component(crowd).layers[0].from == "Walk");
    posed("a transition starting");
    frame(0.05f);
    posed("cross-fading");
    frame(0.2f);
    CHECK(component(crowd).layers[0].from.empty());
    posed("the fade over");
    heldThrough(0.1f, "turning off screen");

    // An instant change of state is posed once, and so is the end of a state played once.
    for (Crowd* c : {&crowd, &twin}) AnimationGraphSystem::SetParameter(component(*c), "die", 1.0);
    frame(0.05f);
    CHECK(component(crowd).layers[0].state == "Die");
    posed("an instant change of state");
    heldThrough(0.5f, "dying off screen");
    frame(3.0f);
    CHECK_EQ(component(crowd).layers[0].phase, 1.0);
    posed("the state played once at its end");
    frame(0.5f);
    CHECK_EQ(budget.stats.held, 1u);
    CHECK_EQ(budget.stats.evaluated, 0u);

    // Another graph, and the same graph read again as something else.
    for (Crowd* c : {&crowd, &twin}) component(*c).graphPath = "other.graph";
    frame(0.1f);
    posed("another graph");
    heldThrough(0.1f, "spinning off screen");
    for (Crowd* c : {&crowd, &twin}) CHECK(AnimationGraphLibrary::For(c->registry).Insert("other.graph", text));
    frame(0.0f);
    posed("the graph read again");
}

// Three hundred units of every kind: plain ones of two clips at many times, some blending, some turned by an override, some on the tick.
std::vector<UnitSpec> mixedCrowd() {
    std::vector<UnitSpec> specs;
    for (int i = 0; i < 300; ++i) {
        UnitSpec spec;
        spec.clip = i % 3 == 0 ? "Twist" : "Wave";
        spec.time = 0.013f * static_cast<float>(i % 97);
        spec.x = static_cast<float>(i % 11);
        spec.id = static_cast<uint64_t>(i) + 1;
        if (i % 13 == 5) {
            spec.extra = [](entt::registry& registry, entt::entity unit) {
                auto& animator = registry.get<AnimatorComponent>(unit);
                animator.blendFromClip = "Twist";
                animator.blendFromTime = 0.7f;
                animator.blendTotal = 0.4f;
                animator.blendRemaining = 0.1f;
            };
        }
        if (i % 29 == 7) {
            spec.extra = [](entt::registry& registry, entt::entity unit) {
                auto& override = registry.emplace<JointOverrideComponent>(unit);
                override.count = 1;
                override.overrides[0].joint = "joint2";
                override.overrides[0].rotation = glm::angleAxis(0.4f, glm::vec3(0.0f, 0.0f, 1.0f));
            };
        }
        if (i % 41 == 9) spec.extra = [](entt::registry& registry, entt::entity unit) { registry.get<AnimatorComponent>(unit).simulated = true; };
        specs.push_back(spec);
    }
    return specs;
}

static void testPosingOnTheJobSystem() {
    Crowd serial(mixedCrowd());
    AnimationBudget& plain = AnimationBudget::Get(serial.registry);
    plain.sharePoses = true;
    plain.phaseBuckets = 16;
    serial.pose();
    CHECK_EQ(plain.stats.parallel, 0u);

    JobSystem::Initialize(3);
    Crowd jobs(mixedCrowd());
    AnimationBudget& budget = AnimationBudget::Get(jobs.registry);
    budget = plain;
    budget.parallel = true;
    jobs.pose();
    CHECK_MSG(budget.stats.parallel > 0u && budget.stats.parallel < budget.stats.evaluated, "plain units by jobs, the others here");
    CHECK_EQ(budget.stats.evaluated, plain.stats.evaluated);
    CHECK_EQ(budget.stats.shared, plain.stats.shared);
    for (size_t i = 0; i < serial.units.size(); ++i) {
        CHECK_MSG(sameBytes(jobs.matrices(i), serial.matrices(i)), "unit " + std::to_string(i));
        const auto& a = serial.registry.get<RenderableComponent>(serial.units[i]);
        const auto& b = jobs.registry.get<RenderableComponent>(jobs.units[i]);
        CHECK_MSG(a.localBoundsMin == b.localBoundsMin && a.localBoundsMax == b.localBoundsMax, "bounds of unit " + std::to_string(i));
    }
    std::vector<glm::mat4> ours, theirs;
    CHECK_EQ(gather(jobs.registry, ours, 100000), gather(serial.registry, theirs, 100000));
    CHECK(sameBytes(ours, theirs));

    // Frame after frame, with the clocks moving.
    for (int frame = 0; frame < 5; ++frame) {
        AnimationSystem::Advance(serial.registry, serial.library, 0.07f);
        AnimationSystem::Advance(jobs.registry, jobs.library, 0.07f);
        serial.pose();
        jobs.pose();
        bool same = true;
        for (size_t i = 0; i < serial.units.size(); ++i) same = same && sameBytes(jobs.matrices(i), serial.matrices(i));
        CHECK_MSG(same, "frame " + std::to_string(frame));
    }

    // Any IK anywhere keeps the whole pass on this thread.
    jobs.registry.emplace<IKComponent>(jobs.units[0]);
    jobs.pose();
    CHECK_EQ(budget.stats.parallel, 0u);
    CHECK(budget.stats.evaluated > 0u);
    jobs.registry.remove<IKComponent>(jobs.units[0]);
    jobs.registry.emplace<FootIKComponent>(jobs.units[0]);
    jobs.pose();
    CHECK_EQ(budget.stats.parallel, 0u);
    jobs.registry.remove<FootIKComponent>(jobs.units[0]);
    jobs.pose();
    CHECK(budget.stats.parallel > 0u);
    JobSystem::Shutdown();

    // And without a job system it is the serial pass.
    jobs.pose();
    CHECK_EQ(budget.stats.parallel, 0u);
}

void runTests() {
    testAClipSlotAnswersAsTheSearchDoes();
    testAResolvedSlotIsNotSearchedAgain();
    testSharedPosesMatchTheUnsharedOnes();
    testWhatIsNotTheSameIsNotShared();
    testASharedCrowdAndTheCapacity();
    testGroupsDoNotOutliveThePass();
    testTheBucketRule();
    testQuantisedPhases();
    testSpreadPhases();
    testASpreadUnitKeepsItsPlaceInEveryState();
    testAnUnseenUnitHoldsItsPose();
    testAUnitAnotherViewSeesIsPosedForIt();
    testIntervalsTakeTurns();
    testDistanceTiers();
    testWhatForcesAPose();
    testARigChangePosesAgain();
    testHeldUnitsKeepBoundsAndGiveNothing();
    testAGraphUnitHoldsItsPoseUntilItsStateChanges();
    testPosingOnTheJobSystem();
}

TEST_MAIN("test_animbudget", 900)
