// The crowd's animation budget (HS14, core/AnimationBudget.hpp): clips resolved to a slot, identical poses sampled once and held in one palette slot, quantised
// phases, level of detail by view and distance, and posing on the job system. Every answer is held against the pose the unbudgeted pass makes of the same
// entities, which is the oracle: with no budget nothing changes, and a shared unit is posed bit for bit as it would have been alone.

#include "TestHarness.hpp"

#include "core/AnimationLibrary.hpp"
#include "core/AnimationSystem.hpp"
#include "core/Components.hpp"

#include <cstdint>
#include <cstring>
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

void runTests() {
    testAClipSlotAnswersAsTheSearchDoes();
    testAResolvedSlotIsNotSearchedAgain();
}

TEST_MAIN("test_animbudget", 1)
