#include "core/Activation.hpp"
#include "core/AnimationBudget.hpp"
#include "core/AnimationEvents.hpp"
#include "core/AnimationGraphSystem.hpp"
#include "core/AnimationSystem.hpp"
#include "core/ClipEvents.hpp"
#include "core/InverseKinematics.hpp"
#include "core/JobSystem.hpp"
#include "core/RandomService.hpp"
#include "core/RagdollSystem.hpp"
#include "core/RootMotion.hpp"
#include "core/SimAnimator.hpp"
#include "core/SimulationClock.hpp"
#include "core/EventQueue.hpp"
#include "core/Log.hpp"
#include "core/SocketSystem.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include "core/Components.hpp"
#include "core/SimCounts.hpp"
#include "renderer/Frustum.hpp"

namespace Supersonic {

namespace {

// Index of the last key at or before `time`, plus the fraction to the next one.
// Times outside the channel clamp to its ends rather than extrapolating.
size_t findKey(const std::vector<float>& times, float time, float& outT) {
    outT = 0.0f;
    if (times.size() < 2) return 0;

    // `!(time > front)` and not `time <= front`: the same for every number, and
    // for NaN - which is false against everything, so it used to fall through both
    // range checks into a search that answers "past the end", and the read of
    // times[next] below was one float off the vector. NaN lands on the first key.
    if (!(time > times.front())) return 0;
    if (time >= times.back()) return times.size() - 1;

    // Binary search: a channel can hold thousands of keys and this runs per
    // channel per frame.
    const auto upper = std::upper_bound(times.begin(), times.end(), time);
    const size_t next = static_cast<size_t>(upper - times.begin());
    const size_t current = next - 1;

    const float span = times[next] - times[current];
    outT = span > 1e-9f ? (time - times[current]) / span : 0.0f;
    return current;
}

// glTF cubic spline: p(t) = (2t^3-3t^2+1)p0 + (t^3-2t^2+t)m0 + (-2t^3+3t^2)p1 + (t^3-t^2)m1,
// with the tangents scaled by the key interval.
glm::vec4 cubicSpline(const glm::vec4& v0, const glm::vec4& outTangent0,
                      const glm::vec4& inTangent1, const glm::vec4& v1,
                      float t, float deltaTime) {
    const float t2 = t * t;
    const float t3 = t2 * t;
    return (2.0f * t3 - 3.0f * t2 + 1.0f) * v0
         + deltaTime * (t3 - 2.0f * t2 + t) * outTangent0
         + (-2.0f * t3 + 3.0f * t2) * v1
         + deltaTime * (t3 - t2) * inTangent1;
}

glm::vec4 sampleChannel(const AnimChannel& channel, float time) {
    if (channel.times.empty() || channel.values.empty()) return glm::vec4(0.0f);

    float t = 0.0f;
    const size_t key = findKey(channel.times, time, t);

    if (channel.interpolation == AnimInterpolation::CubicSpline) {
        // Three values per key: in-tangent, value, out-tangent.
        const size_t base = key * 3;
        if (base + 1 >= channel.values.size()) return channel.values.back();
        if (key + 1 >= channel.times.size() || base + 4 >= channel.values.size()) {
            return channel.values[base + 1];
        }
        const float deltaTime = channel.times[key + 1] - channel.times[key];
        return cubicSpline(channel.values[base + 1], channel.values[base + 2],
                           channel.values[base + 3], channel.values[base + 4], t, deltaTime);
    }

    if (key + 1 >= channel.times.size() || key + 1 >= channel.values.size()) {
        return channel.values[std::min(key, channel.values.size() - 1)];
    }

    // STEP holds the previous key's value until the next one, which is what
    // makes it useful for things that must not blend, like a visibility flip.
    if (channel.interpolation == AnimInterpolation::Step) return channel.values[key];

    return glm::mix(channel.values[key], channel.values[key + 1], t);
}

// `deterministic` (HP5) takes AnimationSystem::Nlerp between two linear keys where the frame path takes glm::slerp; every other case
// is the same arithmetic for both.
glm::quat sampleRotation(const AnimChannel& channel, float time, bool deterministic) {
    if (channel.times.empty() || channel.values.empty()) {
        return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    }

    float t = 0.0f;
    const size_t key = findKey(channel.times, time, t);

    // glTF stores quaternions xyzw; glm::quat is constructed wxyz.
    const auto toQuat = [](const glm::vec4& v) { return glm::quat(v.w, v.x, v.y, v.z); };

    if (channel.interpolation == AnimInterpolation::CubicSpline) {
        return glm::normalize(toQuat(sampleChannel(channel, time)));
    }

    if (key + 1 >= channel.times.size() || key + 1 >= channel.values.size()) {
        return glm::normalize(toQuat(channel.values[std::min(key, channel.values.size() - 1)]));
    }
    if (channel.interpolation == AnimInterpolation::Step) {
        return glm::normalize(toQuat(channel.values[key]));
    }

    // The tick's sampler takes the chord, renormalised, because the arc needs acos and sin (HP5).
    if (deterministic) return AnimationSystem::Nlerp(toQuat(channel.values[key]), toQuat(channel.values[key + 1]), t);

    // Spherical, not linear: lerping quaternions and renormalising takes the
    // chord rather than the arc, and the joint visibly slows in the middle of
    // every large rotation.
    return glm::normalize(glm::slerp(toQuat(channel.values[key]),
                                     toQuat(channel.values[key + 1]), t));
}

// The rest pose, then every channel that drives a marked joint (all of them when `needed` is null).
void samplePose(const Skeleton& skeleton, const AnimationClip& clip, float time, std::vector<JointPose>& outPose,
                const std::vector<uint8_t>* needed, bool deterministic) {
    const size_t jointCount = skeleton.joints.size();

    // Start from the rest pose: a clip is only required to drive the channels it
    // mentions, and anything it leaves alone keeps its authored transform.
    outPose.resize(jointCount);
    for (size_t i = 0; i < jointCount; ++i) {
        outPose[i].translation = skeleton.joints[i].restTranslation;
        outPose[i].rotation = skeleton.joints[i].restRotation;
        outPose[i].scale = skeleton.joints[i].restScale;
    }

    for (const auto& channel : clip.channels) {
        if (channel.joint < 0 || static_cast<size_t>(channel.joint) >= jointCount) continue;
        const auto joint = static_cast<size_t>(channel.joint);
        if (needed != nullptr && (joint >= needed->size() || (*needed)[joint] == 0)) continue;

        switch (channel.path) {
            case AnimPath::Translation:
                outPose[joint].translation = glm::vec3(sampleChannel(channel, time));
                break;
            case AnimPath::Scale:
                outPose[joint].scale = glm::vec3(sampleChannel(channel, time));
                break;
            case AnimPath::Rotation:
                outPose[joint].rotation = sampleRotation(channel, time, deterministic);
                break;
        }
    }
}

} // namespace

void AnimationSystem::SamplePose(const Skeleton& skeleton, const AnimationClip& clip, float time,
                                 std::vector<JointPose>& outPose) {
    samplePose(skeleton, clip, time, outPose, nullptr, false);
}

void AnimationSystem::BlendPoses(const std::vector<JointPose>& from,
                                 const std::vector<JointPose>& to,
                                 float weight,
                                 std::vector<JointPose>& outPose) {
    const float t = std::clamp(weight, 0.0f, 1.0f);
    const size_t count = std::min(from.size(), to.size());

    outPose.resize(count);
    for (size_t i = 0; i < count; ++i) {
        outPose[i].translation = glm::mix(from[i].translation, to[i].translation, t);
        outPose[i].scale = glm::mix(from[i].scale, to[i].scale, t);

        // glm::slerp already flips the target when the two quaternions face
        // opposite ways, which matters because q and -q are the same
        // orientation and slerping between them the long way sends a limb
        // swinging through the body on a transition nobody should notice.
        // test_blending pins that behaviour rather than trusting it silently.
        outPose[i].rotation = glm::normalize(glm::slerp(from[i].rotation, to[i].rotation, t));
    }
}

void AnimationSystem::PoseToLocals(const std::vector<JointPose>& pose,
                                   std::vector<glm::mat4>& outLocals) {
    outLocals.resize(pose.size());
    for (size_t i = 0; i < pose.size(); ++i) outLocals[i] = LocalFromPose(pose[i]);
}

glm::mat4 AnimationSystem::LocalFromPose(const JointPose& pose) {
    return glm::translate(glm::mat4(1.0f), pose.translation) * glm::mat4_cast(pose.rotation) * glm::scale(glm::mat4(1.0f), pose.scale);
}

glm::quat AnimationSystem::Nlerp(const glm::quat& a, const glm::quat& b, float t) {
    // Written out, so the order of the operations is this file's and not a library's: it is what makes the result the same bits on
    // every platform the engine builds for (contraction is off, -ffp-contract=off).
    const float dot = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
    const float u = 1.0f - t;
    const float v = dot < 0.0f ? -t : t;
    const float w = a.w * u + b.w * v;
    const float x = a.x * u + b.x * v;
    const float y = a.y * u + b.y * v;
    const float z = a.z * u + b.z * v;
    const float length = std::sqrt(w * w + x * x + y * y + z * z);
    if (!(length > 1.0e-6f)) return a;
    return glm::quat(w / length, x / length, y / length, z / length);
}

void AnimationSystem::SamplePoseDet(const Skeleton& skeleton, const AnimationClip& clip, float time, std::vector<JointPose>& outPose,
                                    const std::vector<uint8_t>* needed) {
    samplePose(skeleton, clip, time, outPose, needed, true);
}

void AnimationSystem::BlendPosesDet(const std::vector<JointPose>& from, const std::vector<JointPose>& to, float weight,
                                    std::vector<JointPose>& outPose) {
    const float t = std::clamp(weight, 0.0f, 1.0f);
    const size_t count = std::min(from.size(), to.size());
    outPose.resize(count);
    for (size_t i = 0; i < count; ++i) {
        outPose[i].translation = glm::mix(from[i].translation, to[i].translation, t);
        outPose[i].scale = glm::mix(from[i].scale, to[i].scale, t);
        outPose[i].rotation = Nlerp(from[i].rotation, to[i].rotation, t);
    }
}

void AnimationSystem::SampleClip(const Skeleton& skeleton, const AnimationClip& clip, float time,
                                 std::vector<glm::mat4>& outLocals) {
    std::vector<JointPose> pose;
    SamplePose(skeleton, clip, time, pose);
    PoseToLocals(pose, outLocals);
}

void AnimationSystem::ComposePose(const Skeleton& skeleton, const std::vector<glm::mat4>& locals,
                                  std::vector<glm::mat4>& outMatrices) {
    const size_t jointCount = skeleton.joints.size();
    outMatrices.resize(jointCount);

    // Model-space transform per joint, before the inverse bind is applied.
    // A scratch kept between calls rather than a vector made per animated
    // entity per frame - 64 bytes a joint, allocated and freed sixty times a
    // second per character. Assigned to the identity every call, as the fresh
    // vector was, so a joint listed before its parent reads what it always did.
    thread_local std::vector<glm::mat4> globals;
    globals.assign(jointCount, glm::mat4(1.0f));

    for (size_t i = 0; i < jointCount; ++i) {
        const Joint& joint = skeleton.joints[i];
        const glm::mat4 local = i < locals.size() ? locals[i] : glm::mat4(1.0f);

        // One forward pass with no recursion, which is only correct because the
        // loader reorders joints parent-before-child. A file listing a child
        // first would otherwise read an uninitialised parent here.
        const glm::mat4 parentGlobal = joint.parent >= 0
                                     ? globals[static_cast<size_t>(joint.parent)]
                                     : glm::mat4(1.0f);

        globals[i] = parentGlobal * joint.preTransform * local;

        // MODEL space, deliberately excluding the entity's world transform: the
        // vertex shader computes model * skin * position, so folding the world
        // matrix in here would apply it twice.
        outMatrices[i] = globals[i] * joint.inverseBind;
    }
}

glm::mat4 AnimationSystem::JointModelMatrix(const Skeleton& skeleton, const std::vector<glm::mat4>& jointMatrices, size_t joint) {
    if (joint >= skeleton.joints.size() || joint >= jointMatrices.size()) return glm::mat4(1.0f);
    // ComposePose stored globals[joint] * inverseBind[joint]; the inverse bind comes back off on the right.
    return jointMatrices[joint] * glm::inverse(skeleton.joints[joint].inverseBind);
}

void AnimationSystem::SyncSkeletons(entt::registry& registry, AnimationLibrary& library) {
    // A model that has clips gets something to play them with.
    //
    // Nothing used to add an AnimatorComponent, so importing a rig produced an
    // entity that COULD animate and did not - and the difference between those
    // two is invisible: the model is there, it is correct, it simply stands
    // still. The loop below only ever looked at entities that already had an
    // animator, so an imported character never reached it.
    //
    // THE EXCLUDE FILTER IS THE FEATURE, not an optimisation. An entity is
    // considered once, at the moment it has no animator; after that it is not
    // in this view at all. That is what makes a clip name cleared in the
    // inspector stay cleared, and a clip name the user chose stay chosen -
    // re-applying the file's first clip every frame would make the control
    // unusable while looking like it worked.
    //
    // Attaching is therefore a standing rule with a one-shot effect, and the
    // honest limit of that is written here rather than discovered: nothing can
    // currently remove a component, and if a remove button is ever added this
    // has to become a real one-shot or the button will appear not to work.
    //
    // The first clip is a STARTING POINT rather than an authority - the same
    // thing a file's material is, and for the same reason. A game names the
    // clip it wants; this is so a model dropped into the editor moves.
    const bool anyInactive = Activation::Any(registry);

    for (auto entity : registry.view<MeshComponent>(entt::exclude<AnimatorComponent>)) {
        const auto& mesh = registry.get<MeshComponent>(entity);
        if (mesh.filePath.empty()) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;

        // Acquire caches its misses, so a rigless mesh costs one map lookup a
        // frame here rather than a re-parse.
        const uint32_t skeletonID = library.Acquire(mesh.filePath);
        if (skeletonID == AnimationLibrary::kInvalidSkeleton) continue;

        const std::vector<AnimationClip>* clips = library.GetClips(skeletonID);
        if (clips == nullptr || clips->empty()) continue;

        auto& animator = registry.emplace<AnimatorComponent>(entity);
        animator.clipName = clips->front().name;
    }

    for (auto entity : registry.view<AnimatorComponent, MeshComponent>()) {
        // A switched-off model loads no skeleton (the first active frame pays); it is not drawn and does not animate.
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        const auto& mesh = registry.get<MeshComponent>(entity);

        const uint32_t skeletonID = library.Acquire(mesh.filePath);
        if (skeletonID == AnimationLibrary::kInvalidSkeleton) {
            if (registry.all_of<SkinnedMeshComponent>(entity)) {
                registry.remove<SkinnedMeshComponent>(entity);
            }
            continue;
        }

        auto& skin = registry.get_or_emplace<SkinnedMeshComponent>(entity);

        // The generation is half of the comparison, not decoration. A hot
        // reload replaces a rig's contents in place, so the id is unchanged and
        // an id-only test misses it entirely. The resize below catches a rig
        // whose joint COUNT changed and nothing else - re-export the same
        // skeleton with a corrected bind pose and every derived value here
        // silently keeps describing the old one.
        const uint32_t generation = library.GenerationOf(skeletonID);
        if (skin.skeletonID != skeletonID || skin.skeletonGeneration != generation) {
            const bool sameRigReloaded = skin.skeletonID == skeletonID;

            skin.skeletonID = skeletonID;
            skin.skeletonGeneration = generation;
            skin.jointMatrices.clear();
            // A different mesh has different bind bounds - and so does the same
            // mesh re-exported, which is exactly what a generation bump means.
            skin.bindBoundsCaptured = false;

            if (sameRigReloaded) {
                // A cross-fade is derived from a change of clipName and names
                // a clip by string. A re-export can rename or delete that clip,
                // which would leave the blend reading a clip that no longer
                // exists for as long as it had left to run.
                auto& animator = registry.get<AnimatorComponent>(entity);
                if (!animator.blendFromClip.empty() &&
                    !library.FindClip(skeletonID, animator.blendFromClip)) {
                    animator.blendFromClip.clear();
                    animator.blendRemaining = 0.0f;
                    animator.blendTotal = 0.0f;
                }
                // So the "no such clip" diagnostic is allowed to speak again:
                // the set of clips just changed, and whether the current name
                // still resolves is a different question than it was.
                animator.warnedMissing = false;
            }
        }

        const Skeleton* skeleton = library.GetSkeleton(skeletonID);
        if (skeleton && skin.jointMatrices.size() != skeleton->joints.size()) {
            skin.jointMatrices.assign(skeleton->joints.size(), glm::mat4(1.0f));
        }
    }
}

namespace {

// One clip's clock, wrapped or clamped. Shared by the playing clip and the
// outgoing one during a transition, which is what keeps the two in step.
float advanceClock(float time, float delta, float duration, bool loop) {
    float advanced = time + delta;
    if (loop) {
        advanced = std::fmod(advanced, duration);
        // fmod keeps the sign of the dividend, so playing backwards would
        // otherwise walk off into negative time and clamp to the first key.
        if (advanced < 0.0f) advanced += duration;
        return advanced;
    }
    return std::clamp(advanced, 0.0f, duration);
}

// Where the clip just switched to starts (HK2): `startPhase` of its duration, or with `keepPhase` the phase the outgoing clip had reached
// taken of the incoming one's. Wrapped or clamped as the clock is, so a loop's end is its beginning. A clip the rig does not have (or one with
// no duration) has no phase to take, and starts at zero, as a switch always did; an outgoing name it does not have leaves `startPhase`.
float switchStartTime(const AnimatorComponent& animator, const AnimationClip* incoming, const AnimationClip* outgoing) {
    if (incoming == nullptr || !(incoming->duration > 0.0f)) return 0.0f;
    float phase = animator.startPhase;
    if (animator.keepPhase && outgoing != nullptr && outgoing->duration > 0.0f) phase = animator.time / outgoing->duration;
    if (!std::isfinite(phase)) return 0.0f;
    return advanceClock(0.0f, phase * incoming->duration, incoming->duration, animator.loop);
}

} // namespace

// Starts a cross-fade when the requested clip differs from the one playing.
void AnimationSystem::BeginTransition(AnimatorComponent& animator, const AnimationLibrary& library, uint32_t skeletonID) {
    if (animator.clipName == animator.activeClip) return;

    const std::string outgoing = animator.activeClip;
    animator.activeClip = animator.clipName;

    // Adoption, not a change: an empty outgoing clip means nobody switched
    // away from anything. It happens on the first frame, and after every load,
    // Play, Stop and undo - activeClip is derived and so is not serialised,
    // while time is. Resetting the clock here would throw away the restored
    // pose, which is the whole reason time is persisted at all.
    if (outgoing.empty()) {
        animator.blendRemaining = 0.0f;
        animator.blendTotal = 0.0f;
        animator.blendFromClip.clear();
        return;
    }

    // Where the new clip starts: the beginning, unless the animator asks for a phase. Read before `time` is overwritten.
    const float start = switchStartTime(animator, library.FindClip(skeletonID, animator.clipName), library.FindClip(skeletonID, outgoing));

    // A real switch with blending turned off.
    if (animator.blendDuration <= 0.0f) {
        animator.blendRemaining = 0.0f;
        animator.blendTotal = 0.0f;
        animator.blendFromClip.clear();
        animator.time = start;
        return;
    }

    // Interrupting a transition blends from wherever it had got to, so
    // hammering a key does not snap back to the pose the first fade started
    // from. Approximated by fading from the clip that was winning, which is
    // the incoming one - the pose on screen is already mostly that.
    animator.blendFromClip = outgoing;
    animator.blendFromTime = animator.time;
    animator.blendTotal = animator.blendDuration;
    animator.blendRemaining = animator.blendDuration;
    animator.time = start;
}

namespace {

// What a pass keeps between frames for the joint overrides (HK2), in the registry's context, made by the first pass that meets one: where each
// entry's name was found last (for one rig at one generation), and the names a rig does not have, each said once.
struct OverrideState {
    struct Slot {
        uint32_t skeleton{0};
        uint32_t generation{0};
        std::string joint;
        int index{-1};
    };
    std::unordered_map<entt::entity, std::array<Slot, JointOverrideComponent::kMax>> slots;
    std::unordered_set<std::string> missing;   // "<skeleton id>/<name>"
    std::unordered_set<std::string> clipless;  // "<skeleton id>/<clip name>", an override that had no clip to lie over
};

// Lays `turn` over one joint's sampled pose: nothing for a weight of 0 or less (or not a number) or a rotation that is none, so that
// such an entry is as if it were not there.
void applyOverride(const JointOverride& turn, JointPose& joint) {
    if (!(turn.weight > 0.0f)) return;
    const float length2 = glm::dot(turn.rotation, turn.rotation);
    if (!std::isfinite(length2) || !(length2 > 1.0e-12f)) return;
    const glm::quat rotation = glm::normalize(turn.rotation);
    if (turn.mode == JointOverride::Mode::Replace) {
        joint.rotation = turn.weight >= 1.0f ? rotation : glm::normalize(glm::slerp(joint.rotation, rotation, turn.weight));
    } else {
        const glm::quat part = turn.weight >= 1.0f ? rotation : glm::slerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), rotation, turn.weight);
        joint.rotation = glm::normalize(joint.rotation * part);
    }
}

// The overrides of one entity applied to its pose, in order, each to the joint its name finds. The name is looked up once per (rig,
// generation, name) and kept; a name the rig does not have is logged once and turns nothing.
void applyOverrides(entt::registry& registry, entt::entity entity, const JointOverrideComponent& overrides, const Skeleton& skeleton,
                    uint32_t skeletonID, uint32_t generation, std::vector<JointPose>& pose) {
    OverrideState* state = registry.ctx().find<OverrideState>();
    if (state == nullptr) state = &registry.ctx().emplace<OverrideState>();
    auto& slots = state->slots[entity];
    const uint32_t count = std::min(overrides.count, JointOverrideComponent::kMax);
    for (uint32_t i = 0; i < count; ++i) {
        const JointOverride& turn = overrides.overrides[i];
        OverrideState::Slot& slot = slots[i];
        if (slot.skeleton != skeletonID || slot.generation != generation || slot.joint != turn.joint) {
            slot.skeleton = skeletonID;
            slot.generation = generation;
            slot.joint = turn.joint;
            slot.index = SocketSystem::FindJoint(skeleton, turn.joint);
            if (slot.index < 0 && state->missing.insert(std::to_string(skeletonID) + "/" + turn.joint).second) {
                SUPERSONIC_LOG_WARN("AnimationSystem") << "No joint named '" << turn.joint << "' in the skeleton; its override turns nothing." << std::endl;
            }
        }
        if (slot.index < 0 || static_cast<size_t>(slot.index) >= pose.size()) continue;
        applyOverride(turn, pose[static_cast<size_t>(slot.index)]);
    }
}

} // namespace

namespace {

// Appends to this frame's skeletal list, making the registry's AnimationEvents on the first entry (a game that authors no event
// has no list), and counting what a full list refuses.
void pushSkeletal(entt::registry& registry, AnimationEvents*& events, AnimationEvent&& event) {
    if (events == nullptr) events = &registry.ctx().emplace<AnimationEvents>();
    if (events->skeletal.size() >= kMaxEventsPerList) {
        ++events->dropped;
        return;
    }
    events->skeletal.push_back(std::move(event));
}

// The graph of an entity that has one, or null: a component with no path leaves its animator as it was.
AnimationGraphComponent* drivenByGraph(entt::registry& registry, entt::entity entity) {
    AnimationGraphComponent* driven = registry.try_get<AnimationGraphComponent>(entity);
    return driven != nullptr && !driven->graphPath.empty() ? driven : nullptr;
}

// The pose of a graph (HP13) where its layers stand: between the last two ticks for one on the tick. False when the graph cannot be read, and the
// mesh stays in bind pose.
bool poseByGraph(entt::registry& registry, const AnimationLibrary& library, entt::entity entity, AnimationGraphComponent& driven,
                 std::uint32_t skeletonID, const Skeleton& skeleton, bool onTick, float alpha, std::vector<JointPose>& pose) {
    AnimationGraphLibrary& graphs = AnimationGraphLibrary::For(registry);
    const AnimationGraph* graph = graphs.Acquire(driven.graphPath);
    if (graph == nullptr) {
        if (!driven.warnedMissing) {
            SUPERSONIC_LOG_WARN("AnimationSystem") << "The animation graph '" << driven.graphPath << "' cannot be read; the mesh stays in bind pose."
                                                   << std::endl;
            driven.warnedMissing = true;
        }
        return false;
    }
    driven.warnedMissing = false;
    static const std::vector<AnimationClip> kNone;
    const std::vector<AnimationClip>* found = library.GetClips(skeletonID);
    const std::vector<AnimationClip>& clips = found != nullptr ? *found : kNone;
    if (const std::uint64_t digest = graphs.DigestOf(driven.graphPath); digest != driven.checkedClips) {
        for (const std::string& name : AnimationGraphSystem::MissingClips(*graph, clips)) {
            SUPERSONIC_LOG_WARN("AnimationSystem") << "The graph '" << driven.graphPath << "' names a clip this rig has none of: '" << name << "'."
                                                   << std::endl;
        }
        driven.checkedClips = digest;
    }
    // A clip whose root moves its body (HP6) is drawn in place, sample by sample.
    AnimationGraphSystem::SampleFilter inPlace;
    if (onTick && registry.all_of<RootMotionComponent>(entity)) {
        inPlace = [&](const AnimationClip& sampled, float time, std::vector<JointPose>& out) {
            RootMotionSystem::PoseInPlace(registry, library, entity, skeletonID, sampled, time, out);
        };
    }
    AnimationGraphSystem::Pose(*graph, skeleton, clips, driven, onTick ? AnimationGraphSystem::Between(driven, alpha) : driven.layers, pose,
                               nullptr, inPlace ? &inPlace : nullptr);
    return true;
}

// What a graph unit's pose is of besides its phases (HS14): the graph as it was read, each layer's state and the one fading out, and whether a state played once has
// reached its end. To a level of detail a change of this is a change of clip, and `fading` says that a layer is cross-fading. A blend parameter is not in it: it may
// change every frame, and a held unit takes it up when its turn comes.
uint64_t graphPoseKey(entt::registry& registry, const AnimationGraphComponent& driven, bool& fading) {
    AnimationGraphLibrary& graphs = AnimationGraphLibrary::For(registry);
    const AnimationGraph* graph = graphs.Acquire(driven.graphPath);
    const std::hash<std::string> hashed;
    uint64_t key = RandomService::Mix64(hashed(driven.graphPath) ^ graphs.DigestOf(driven.graphPath));
    fading = false;
    for (size_t i = 0; i < driven.layers.size(); ++i) {
        const AnimationGraphLayerState& at = driven.layers[i];
        bool ended = false;
        if (graph != nullptr && i < graph->layers.size()) {
            const int state = graph->layers[i].findState(at.state);
            ended = state >= 0 && !graph->layers[i].states[static_cast<size_t>(state)].loop && at.phase >= 1.0;
        }
        fading = fading || !at.from.empty();
        key = RandomService::Mix64(key ^ hashed(at.state));
        key = RandomService::Mix64(key ^ (hashed(at.from) + (ended ? 1u : 0u)));
    }
    return key;
}

// The posed box, over the bind box the renderable was captured with.
void applyPosedBounds(RenderableComponent& renderable, const SkinnedMeshComponent& skin) {
    if (!skin.posedBoundsValid || !skin.bindBoundsCaptured) return;
    renderable.localBoundsMin = glm::min(skin.bindBoundsMin, skin.posedBoundsMin);
    renderable.localBoundsMax = glm::max(skin.bindBoundsMax, skin.posedBoundsMax);
}

// Widen the render bounds to the posed extent.
//
// Culling reads RenderableComponent's local bounds, which SyncResources
// refreshes from the STATIC mesh - the bind pose. An arm raised above
// that box makes the whole character disappear the moment the bind-pose
// AABB leaves the frustum, which is the exact failure the frustum tests
// exist to prevent, arriving through a different door.
void widenPosedBounds(RenderableComponent* renderable, SkinnedMeshComponent& skin) {
    if (renderable != nullptr) {
        // Captured once, and every union goes against the captured value
        // rather than the widened one - so calling this twice in a frame, or
        // in any order relative to SyncResources, gives the same answer
        // instead of inflating a little more each time.
        if (!skin.bindBoundsCaptured) {
            skin.bindBoundsMin = renderable->localBoundsMin;
            skin.bindBoundsMax = renderable->localBoundsMax;
            skin.bindBoundsCaptured = true;
        }

        const glm::vec3 bindMin = skin.bindBoundsMin;
        const glm::vec3 bindMax = skin.bindBoundsMax;

        glm::vec3 posedMin(std::numeric_limits<float>::max());
        glm::vec3 posedMax(std::numeric_limits<float>::lowest());

        for (const glm::mat4& matrix : skin.jointMatrices) {
            // Conservative: the bind box carried by each joint. Looser than
            // a true posed hull, and loose is the safe direction - an
            // over-large bound costs a draw call, an under-large one loses
            // the character.
            const glm::vec3 centre = (bindMin + bindMax) * 0.5f;
            const glm::vec3 extent = (bindMax - bindMin) * 0.5f;

            const glm::vec3 worldCentre = glm::vec3(matrix * glm::vec4(centre, 1.0f));
            const glm::mat3 basis(matrix);
            const glm::vec3 worldExtent(
                std::abs(basis[0].x) * extent.x + std::abs(basis[1].x) * extent.y + std::abs(basis[2].x) * extent.z,
                std::abs(basis[0].y) * extent.x + std::abs(basis[1].y) * extent.y + std::abs(basis[2].y) * extent.z,
                std::abs(basis[0].z) * extent.x + std::abs(basis[1].z) * extent.y + std::abs(basis[2].z) * extent.z);

            posedMin = glm::min(posedMin, worldCentre - worldExtent);
            posedMax = glm::max(posedMax, worldCentre + worldExtent);
        }

        skin.posedBoundsValid = posedMax.x >= posedMin.x;
        if (skin.posedBoundsValid) {
            skin.posedBoundsMin = posedMin;
            skin.posedBoundsMax = posedMax;
            applyPosedBounds(*renderable, skin);
        }
    }
}

// What makes two units' poses one (HS14): the clip (which names the rig) and the exact time it is sampled at.
struct PoseKey {
    const AnimationClip* clip{nullptr};
    uint32_t time{0};
    bool operator==(const PoseKey& other) const = default;
};
struct PoseKeyHash {
    size_t operator()(const PoseKey& key) const {
        return std::hash<const void*>{}(key.clip) ^ (static_cast<size_t>(key.time) * 0x9E3779B97F4A7C15ull);
    }
};
// The first unit of a key, which the rest copy, and the group they are all in (1 and up; 0 is a unit on its own).
struct SharedPose {
    entt::entity source{entt::null};
    uint32_t group{0};
    bool posedNow{false};   // the source was posed by this pass: only then may another copy it (a held one may have been written over)
};

// How many buckets a spread unit is moved by: a mix of its stable id, else of its entity index, so the same unit is moved by the same number every frame.
uint32_t spreadOffset(entt::registry& registry, entt::entity entity, uint32_t buckets) {
    const IdComponent* id = registry.try_get<IdComponent>(entity);
    const uint64_t key = id != nullptr && id->value != 0 ? id->value : static_cast<uint64_t>(entt::to_entity(entity)) + 1;
    return static_cast<uint32_t>(RandomService::Mix64(key * RandomService::kGamma) % buckets);
}

// `time` moved on by `offset` of the `buckets` in a loop of `duration`, wrapped into it; unchanged with no offset.
float spreadTime(float time, float duration, uint32_t buckets, uint32_t offset) {
    if (offset == 0 || !(duration > 0.0f) || !std::isfinite(time)) return time;
    const float phase = (time + duration * (static_cast<float>(offset) / static_cast<float>(buckets))) / duration;
    return duration * (phase - std::floor(phase));
}

// Of two intervals, the one that poses less often: 0 is never.
uint32_t slowerInterval(uint32_t a, uint32_t b) {
    return a == 0 || b == 0 ? 0u : std::max(a, b);
}

// Of two intervals, the one that poses more often: 0 is never.
uint32_t fasterInterval(uint32_t a, uint32_t b) {
    return a == 0 || b == 0 ? std::max(a, b) : std::min(a, b);
}

// How often the budget poses this unit (core/AnimationBudget.hpp): 1 without a camera to judge by, or without anything to draw it by. `others` are the frustums of
// the view's other cameras, in its order.
uint32_t poseInterval(const AnimationBudget& budget, const AnimationView* view, const Frustum& frustum, const std::vector<Frustum>& others, entt::registry& registry,
                      entt::entity entity, const SkinnedMeshComponent& skin) {
    if (view == nullptr) return 1;
    const auto* renderable = registry.try_get<RenderableComponent>(entity);
    const auto* world = registry.try_get<WorldTransformComponent>(entity);
    if (renderable == nullptr || world == nullptr) return 1;

    glm::vec3 low = renderable->localBoundsMin;
    glm::vec3 high = renderable->localBoundsMax;
    if (skin.posedBoundsValid) {
        low = glm::min(low, skin.posedBoundsMin);
        high = glm::max(high, skin.posedBoundsMax);
    }
    glm::vec3 worldMin, worldMax;
    Frustum::TransformAABB(world->matrix, low, high, worldMin, worldMax);

    const auto byDistanceFrom = [&](const glm::vec3& eye, uint32_t interval) {
        const float distance = glm::length(eye - glm::clamp(eye, worldMin, worldMax));
        const AnimationTier* beyond = nullptr;
        for (const AnimationTier& tier : budget.tiers) {
            if (distance > tier.distance && (beyond == nullptr || tier.distance > beyond->distance)) beyond = &tier;
        }
        return beyond != nullptr ? slowerInterval(interval, beyond->interval) : interval;
    };
    uint32_t interval = byDistanceFrom(view->position, renderable->isVisible && frustum.IntersectsAABB(worldMin, worldMax) ? 1u : budget.offscreenInterval);
    for (std::size_t i = 0; renderable->isVisible && i < others.size(); ++i) {
        const AnimationView::Also& other = view->also[i];
        if ((renderable->renderLayers & other.layerMask) == 0u || !others[i].IntersectsAABB(worldMin, worldMax)) continue;
        interval = fasterInterval(interval, byDistanceFrom(other.position, 1u));
    }
    return interval;
}

// Whether something on the entity makes its pose its own, whatever its clip and time are.
bool posedByItself(entt::registry& registry, entt::entity entity) {
    if (const auto* turned = registry.try_get<JointOverrideComponent>(entity); turned && turned->count > 0) return true;
    return registry.any_of<IKComponent, FootIKComponent>(entity);
}

// One unit for a job (HS14): everything it reads resolved beforehand, so that a job touches no registry, and writes only its own unit.
struct PoseJob {
    const Skeleton* skeleton{nullptr};
    const AnimationClip* clip{nullptr};
    const AnimationClip* previous{nullptr};   // the clip being faded out of, or null
    float time{0.0f};
    float fromTime{0.0f};
    float weight{0.0f};
    SkinnedMeshComponent* skin{nullptr};
    RenderableComponent* renderable{nullptr};
};

void poseByJob(const PoseJob& job) {
    thread_local std::vector<JointPose> pose, previousPose, blended;
    thread_local std::vector<glm::mat4> locals;
    AnimationSystem::SamplePose(*job.skeleton, *job.clip, job.time, pose);
    if (job.previous != nullptr) {
        AnimationSystem::SamplePose(*job.skeleton, *job.previous, job.fromTime, previousPose);
        AnimationSystem::BlendPoses(previousPose, pose, job.weight, blended);
        pose.swap(blended);
    }
    AnimationSystem::PoseToLocals(pose, locals);
    AnimationSystem::ComposePose(*job.skeleton, locals, job.skin->jointMatrices);
    widenPosedBounds(job.renderable, *job.skin);
}

// What follows sampling, for a clip's pose and a graph's: the overrides, the palette and the bounds that hold the posed mesh.
void finishPose(entt::registry& registry, const AnimationLibrary& library, entt::entity entity, const Skeleton& skeleton, SkinnedMeshComponent& skin,
                std::vector<JointPose>& pose, std::vector<glm::mat4>& locals, SimCounts* sim) {
    // A layer's joint rotations (HK2), over the clip and its cross-fade and before anything reads the pose: the palette, the sockets
    // and the bounds below follow. An entity with none takes the path it always did (one try_get).
    if (const auto* turned = registry.try_get<JointOverrideComponent>(entity)) {
        applyOverrides(registry, entity, *turned, skeleton, skin.skeletonID, library.GenerationOf(skin.skeletonID), pose);
    }

    // Inverse kinematics (HP6), over the clip and the overrides: a hand on a rail, feet on a step. The picture's alone.
    if (registry.any_of<IKComponent, FootIKComponent>(entity)) InverseKinematics::Apply(registry, entity, skeleton, pose, &library);

    AnimationSystem::PoseToLocals(pose, locals);
    AnimationSystem::ComposePose(skeleton, locals, skin.jointMatrices);
    if (sim) ++sim->posesEvaluated;

    widenPosedBounds(registry.try_get<RenderableComponent>(entity), skin);
}

// A ragdoll's palette (HP8): the pose its bodies have, or the one it was frozen in.
void poseByRagdoll(entt::registry& registry, entt::entity entity, const Skeleton& skeleton, SkinnedMeshComponent& skin, std::vector<glm::mat4>& model,
                   SimCounts* sim) {
    // Its pose is its bodies', not the one a level of detail remembers (HS14): without this a ragdoll that is taken off while the unit is not at its turn would be left in
    // the heap's pose.
    skin.poseStamp.skeleton = 0xFFFFFFFFu;
    if (!RagdollSystem::ModelPose(registry, entity, skeleton, model)) {
        skin.jointMatrices.assign(skeleton.joints.size(), glm::mat4(1.0f));  // a rig that changed under it: the bind pose
        return;
    }
    skin.jointMatrices.resize(skeleton.joints.size());
    for (std::size_t i = 0; i < skeleton.joints.size(); ++i) skin.jointMatrices[i] = model[i] * skeleton.joints[i].inverseBind;
    if (sim) ++sim->posesEvaluated;
    widenPosedBounds(registry.try_get<RenderableComponent>(entity), skin);
}

} // namespace

const AnimationClip* AnimationSystem::ResolveClip(const AnimationLibrary& library, SkinnedMeshComponent& skin, const std::string& name) {
    const std::vector<AnimationClip>* clips = library.GetClips(skin.skeletonID);
    if (clips == nullptr || clips->empty()) return nullptr;
    if (name.empty()) return &clips->front();

    const uint32_t generation = library.GenerationOf(skin.skeletonID);
    if (skin.clipSlot >= 0 && static_cast<size_t>(skin.clipSlot) < clips->size() && skin.clipSlotSkeleton == skin.skeletonID &&
        skin.clipSlotGeneration == generation && (*clips)[static_cast<size_t>(skin.clipSlot)].name == name) {
        return &(*clips)[static_cast<size_t>(skin.clipSlot)];
    }

    const AnimationClip* found = library.FindClip(skin.skeletonID, name);
    skin.clipSlot = found != nullptr ? static_cast<int32_t>(found - clips->data()) : -1;
    skin.clipSlotSkeleton = skin.skeletonID;
    skin.clipSlotGeneration = generation;
    return found;
}

float AnimationSystem::BucketedTime(float time, float duration, bool loop, uint32_t buckets, uint32_t offset) {
    if (buckets == 0 || !(duration > 0.0f) || !std::isfinite(time)) return time;
    const float count = static_cast<float>(buckets);
    float phase = time / duration;
    phase = loop ? phase - std::floor(phase) : std::clamp(phase, 0.0f, 1.0f);
    uint64_t bucket = static_cast<uint64_t>(phase * count);
    if (loop) {
        // A time a hair below 0 wraps to a phase that rounds to 1: it is in the last bucket, not the first.
        bucket = (std::min<uint64_t>(bucket, buckets - 1) + offset) % buckets;
    } else {
        bucket = std::min<uint64_t>(bucket, buckets);
    }
    return duration * (static_cast<float>(bucket) / count);
}

void AnimationSystem::Advance(entt::registry& registry, const AnimationLibrary& library,
                              float deltaTime) {
    // The list is of THIS frame (S18, core/AnimationEvents.hpp): last frame's is gone before anything can return, so a frame that
    // moves no time (a held world, a hit-stop, a zero delta) reports no event rather than the previous frame's.
    AnimationEvents* events = registry.ctx().find<AnimationEvents>();
    if (events != nullptr) events->skeletal.clear();

    // What the simulated animators' ticks crossed since the last frame (HP5): listed once, even by a frame that moves no time.
    if (SimAnimationEvents* ticked = registry.ctx().find<SimAnimationEvents>()) {
        for (AnimationEvent& event : ticked->pending) {
            // One whose entity went since (a death, a level change) is nobody's to hear.
            if (registry.valid(event.entity)) pushSkeletal(registry, events, std::move(event));
        }
        if (ticked->dropped != 0 && events != nullptr) events->dropped += ticked->dropped;
        ticked->pending.clear();
        ticked->dropped = 0;
    }

    if (deltaTime == 0.0f) return;

    // Animators whose clock moved, for SimCounts when somebody asked (a flow).
    SimCounts* const sim = registry.ctx().find<SimCounts>();

    const bool anyInactive = Activation::Any(registry);

    // The keys one animator's clock crossed, reused across animators.
    std::vector<uint32_t> crossings;
    std::vector<AnimationGraphEvent> graphEvents;

    for (auto entity : registry.view<AnimatorComponent, SkinnedMeshComponent>()) {
        // A switched-off model's clock does not run: it resumes where it was.
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        auto& animator = registry.get<AnimatorComponent>(entity);
        // A simulated animator's clock is the tick's (HP5).
        if (animator.simulated) continue;
        auto& skin = registry.get<SkinnedMeshComponent>(entity);

        // A graph (HP13) runs in place of the clip, and the animator's own clip and cross-fade are not touched.
        if (AnimationGraphComponent* driven = drivenByGraph(registry, entity)) {
            animator.finished = false;
            const std::vector<AnimationClip>* clips = library.GetClips(skin.skeletonID);
            if (!animator.playing || clips == nullptr) continue;
            const AnimationGraph* graph = AnimationGraphLibrary::For(registry).Acquire(driven->graphPath);
            if (graph == nullptr) continue;
            graphEvents.clear();
            AnimationGraphSystem::Step(*graph, *clips, *driven, animator.speed, deltaTime, &graphEvents);
            if (sim) ++sim->animatorsAdvanced;
            for (const AnimationGraphEvent& event : graphEvents) pushSkeletal(registry, events, AnimationGraphSystem::ToAnimationEvent(entity, event));
            continue;
        }

        // Noticed here rather than pushed by whoever assigns the clip, so a
        // change transitions the same way whether it came from the inspector,
        // a script or a scene load.
        BeginTransition(animator, library, skin.skeletonID);

        if (!animator.playing) continue;

        // The outgoing clip keeps running for the length of the fade. Freezing
        // it instead makes a character stop dead and slide into the new
        // animation, which reads worse than no blending at all.
        if (animator.blendRemaining > 0.0f) {
            if (const AnimationClip* previous =
                    library.FindClip(skin.skeletonID, animator.blendFromClip);
                previous && previous->duration > 0.0f) {
                animator.blendFromTime = advanceClock(animator.blendFromTime,
                                                      deltaTime * animator.speed,
                                                      previous->duration, animator.loop);
            }
            // Real time, not scaled by speed: a transition is a presentation
            // choice measured in seconds, and tying it to playback rate makes a
            // slowed-down animation take proportionally longer to blend in.
            animator.blendRemaining = std::max(0.0f, animator.blendRemaining - std::abs(deltaTime));
        }

        const AnimationClip* clip = ResolveClip(library, skin, animator.clipName);
        if (!clip || clip->duration <= 0.0f) {
            animator.finished = false;
            continue;
        }

        const float before = animator.time;
        const float delta = deltaTime * animator.speed;
        animator.time = advanceClock(before, delta, clip->duration, animator.loop);
        if (sim) ++sim->animatorsAdvanced;

        // Finished (S18): a clip that plays once and is parked at the end it plays toward. Derived here, every advance, so a
        // restart, a change of clip or a loop switched on clears it without anyone having to remember to.
        animator.finished = !animator.loop && ((animator.speed > 0.0f && animator.time >= clip->duration) ||
                                               (animator.speed < 0.0f && animator.time <= 0.0f));

        // The keys the clock crossed, and the finish of a clip that has just reached its end (the clip's own clock only: the
        // outgoing clip of a cross-fade is a fading remnant and reports nothing). Presentation, see core/AnimationEvents.hpp.
        if (clip->events.empty() && animator.loop) continue;
        crossings.clear();
        const ClipEvents::CrossResult crossed = ClipEvents::Crossed(clip->events, clip->duration, animator.loop, before, delta, crossings);
        for (const uint32_t index : crossings) {
            const AnimationEventKey& key = clip->events[index];
            AnimationEvent event;
            event.entity = entity;
            event.kind = AnimationEvent::SkeletalKey;
            event.nameId = EventQueue::NameId(key.name);
            event.time = key.time;
            event.name = key.name;
            event.clip = clip->name;
            pushSkeletal(registry, events, std::move(event));
        }
        if (crossed.truncated && events != nullptr) ++events->dropped;
        if (crossed.reachedEnd) {
            AnimationEvent event;
            event.entity = entity;
            event.kind = AnimationEvent::SkeletalFinished;
            event.clip = clip->name;
            pushSkeletal(registry, events, std::move(event));
        }
    }
}

void AnimationSystem::EvaluatePoses(entt::registry& registry, const AnimationLibrary& library) {
    // Reused across entities rather than allocated per entity per frame.
    std::vector<glm::mat4> locals;
    std::vector<JointPose> pose;
    std::vector<JointPose> previousPose;
    std::vector<JointPose> blended;

    // Poses sampled and composed, for SimCounts when somebody asked (a flow).
    SimCounts* const sim = registry.ctx().find<SimCounts>();

    const bool anyInactive = Activation::Any(registry);

    // Where between the last two ticks the frame is, for the animators on the tick (HP5); 1 (the last tick) without a clock.
    const SimulationClock* const clock = registry.ctx().find<SimulationClock>();
    const float alpha = clock != nullptr ? clock->alpha : 1.0f;

    // Entries for entities that are gone, or no longer turned, are forgotten (a context lookup when no override was ever met).
    if (OverrideState* state = registry.ctx().find<OverrideState>()) {
        std::erase_if(state->slots, [&](const auto& entry) {
            return !registry.valid(entry.first) || !registry.all_of<JointOverrideComponent>(entry.first);
        });
    }

    // The crowd's budget (HS14). The groups are this pass's: whatever the last one left is taken off first.
    AnimationBudget* const budget = registry.ctx().find<AnimationBudget>();
    if (budget != nullptr) {
        budget->stats = {};
        for (auto [entity, skin] : registry.view<SkinnedMeshComponent>().each()) {
            if (skin.poseGroup != 0) skin.poseGroup = 0;
        }
    }
    const bool share = budget != nullptr && budget->sharePoses;
    std::unordered_map<PoseKey, SharedPose, PoseKeyHash> groups;

    // Posing on the job system: the plain units are gathered and posed together after the loop, and a follower copies after that. Not with IK anywhere, since a solver
    // may read another unit's drawn joints through a socket, and which it would read would depend on which thread got there first.
    const bool threaded = budget != nullptr && budget->parallel && JobSystem::IsInitialized() && registry.view<IKComponent>().empty() &&
                          registry.view<FootIKComponent>().empty();
    std::vector<PoseJob> jobs;
    std::vector<std::pair<entt::entity, entt::entity>> followers;   // (the unit, the one it copies)

    // Level of detail: whose turn it is, and the camera the last frame was drawn with (none without a renderer, and then everyone is posed).
    const bool detail = budget != nullptr && budget->LevelsOfDetail();
    const uint32_t frame = detail ? budget->frame++ : 0u;
    const AnimationView* const view = detail ? registry.ctx().find<AnimationView>() : nullptr;
    const Frustum frustum = view != nullptr ? Frustum::FromMatrix(view->viewProjection) : Frustum{};
    std::vector<Frustum> otherFrustums;
    if (view != nullptr) {
        for (const AnimationView::Also& other : view->also) otherFrustums.push_back(Frustum::FromMatrix(other.viewProjection));
    }

    // Puts a unit into its pose's group; `posed` when its matrices are this pass's. Returns the unit to copy them from instead, or null.
    const auto joinGroup = [&](entt::entity entity, SkinnedMeshComponent& skin, const PoseKey& key, bool posed) -> entt::entity {
        const auto [found, first] = groups.try_emplace(key);
        SharedPose& group = found->second;
        if (first) {
            group.group = static_cast<uint32_t>(groups.size());
            group.source = entity;
            group.posedNow = posed;
        }
        skin.poseGroup = group.group;
        if (!first && group.posedNow) return group.source;
        if (!first && posed) {
            group.source = entity;
            group.posedNow = true;
        }
        return entt::null;
    };

    // Whether the unit keeps the pose it has: never posed, another rig, clip or graph state, a cross-fade and a clip that has just ended are posed whatever its turn.
    const auto holds = [&](entt::entity entity, const AnimatorComponent& animator, SkinnedMeshComponent& skin, size_t joints, int32_t clip, float time,
                           bool blending, uint64_t graph) {
        const SkinnedMeshComponent::PoseStamp& stamp = skin.poseStamp;
        if (stamp.skeleton != skin.skeletonID || stamp.generation != library.GenerationOf(skin.skeletonID) || stamp.clip != clip || stamp.graph != graph ||
            skin.jointMatrices.size() != joints || !stamp.settled || blending) {
            return false;
        }
        if (clip >= 0 && !animator.loop && animator.finished && stamp.timeBits != std::bit_cast<uint32_t>(time)) return false;
        const uint32_t interval = poseInterval(*budget, view, frustum, otherFrustums, registry, entity, skin);
        return interval != 1 && (interval == 0 || (frame + entt::to_entity(entity)) % interval != 0);
    };
    const auto keep = [&](entt::entity entity, SkinnedMeshComponent& skin) {
        if (auto* renderable = registry.try_get<RenderableComponent>(entity)) applyPosedBounds(*renderable, skin);
        ++budget->stats.held;
    };

    // A ragdoll is posed by its bodies, with an animator or without one.
    const auto* ragdolls = std::as_const(registry).storage<RagdollStateComponent>();
    if (ragdolls != nullptr && !ragdolls->empty()) {
        std::vector<glm::mat4> model;
        for (auto entity : registry.view<RagdollStateComponent, SkinnedMeshComponent>()) {
            if (anyInactive && !Activation::IsActive(registry, entity)) continue;
            auto& skin = registry.get<SkinnedMeshComponent>(entity);
            const Skeleton* skeleton = library.GetSkeleton(skin.skeletonID);
            if (!skeleton || skeleton->empty()) continue;
            poseByRagdoll(registry, entity, *skeleton, skin, model, sim);
        }
    }

    for (auto entity : registry.view<AnimatorComponent, SkinnedMeshComponent>()) {
        // Nothing is drawn from a switched-off model, so no pose is built for it.
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        if (ragdolls != nullptr && ragdolls->contains(entity)) continue;
        auto& animator = registry.get<AnimatorComponent>(entity);
        auto& skin = registry.get<SkinnedMeshComponent>(entity);

        const Skeleton* skeleton = library.GetSkeleton(skin.skeletonID);
        if (!skeleton || skeleton->empty()) continue;

        if (AnimationGraphComponent* driven = drivenByGraph(registry, entity)) {
            bool fading = false;
            const uint64_t graphKey = detail ? graphPoseKey(registry, *driven, fading) : 0u;
            if (detail && holds(entity, animator, skin, skeleton->joints.size(), -1, 0.0f, fading, graphKey)) {
                keep(entity, skin);
                continue;
            }
            if (poseByGraph(registry, library, entity, *driven, skin.skeletonID, *skeleton, animator.simulated, alpha, pose)) {
                finishPose(registry, library, entity, *skeleton, skin, pose, locals, sim);
                if (budget != nullptr) {
                    ++budget->stats.evaluated;
                    skin.poseStamp = {skin.skeletonID, library.GenerationOf(skin.skeletonID), -1, 0u, false, !fading, graphKey};
                }
            } else {
                skin.jointMatrices.assign(skeleton->joints.size(), glm::mat4(1.0f));
                skin.poseStamp.skeleton = 0xFFFFFFFFu;
            }
            continue;
        }

        // A simulated animator (HP5) is drawn as the simulation has it: the clip its tick is playing (not one asked for since),
        // sampled with the deterministic sampler, between the last two ticks.
        const bool onTick = animator.simulated;
        const SimAnimatorComponent* tickState = onTick ? registry.try_get<SimAnimatorComponent>(entity) : nullptr;
        const std::string& shown = tickState != nullptr ? animator.activeClip : animator.clipName;

        const AnimationClip* clip = ResolveClip(library, skin, shown);
        if (!clip) {
            if (!animator.warnedMissing && !shown.empty()) {
                SUPERSONIC_LOG_WARN("AnimationSystem") << "No clip named '" << shown
                          << "'; the mesh stays in bind pose." << std::endl;
                animator.warnedMissing = true;
            }
            // An override lies over a clip, so it turns nothing here; said once, or a turret that will not aim is a puzzle.
            if (const auto* turned = registry.try_get<JointOverrideComponent>(entity); turned && turned->count > 0) {
                OverrideState* state = registry.ctx().find<OverrideState>();
                if (state == nullptr) state = &registry.ctx().emplace<OverrideState>();
                if (state->clipless.insert(std::to_string(skin.skeletonID) + "/" + shown).second) {
                    SUPERSONIC_LOG_WARN("AnimationSystem") << "A joint override turns nothing: it has no clip to lie over (no clip named '"
                              << shown << "')." << std::endl;
                }
            }
            // Bind pose, which is what the identity palette produces.
            skin.jointMatrices.assign(skeleton->joints.size(), glm::mat4(1.0f));
            skin.poseStamp.skeleton = 0xFFFFFFFFu;
            continue;
        }
        animator.warnedMissing = false;

        SimAnimationSystem::RenderClock at{animator.time, animator.blendFromTime, animator.blendRemaining};
        if (tickState != nullptr) {
            const AnimationClip* fading = animator.blendFromClip.empty() ? nullptr : library.FindClip(skin.skeletonID, animator.blendFromClip);
            at = SimAnimationSystem::RenderAt(animator, tickState, clip->duration, fading != nullptr ? fading->duration : 0.0f, alpha);
        }

        const bool blending = at.remaining > 0.0f && animator.blendTotal > 0.0f;
        const bool shareable = share && !onTick && !blending && !posedByItself(registry, entity);
        // A spread unit is moved along its loop by its own offset in EVERY state it is drawn in (blending, paused, turned or solved), or it would pop to another
        // point of the loop when a cross-fade starts or ends, when it is paused and when an override or IK is put on it. A tick's unit is never moved: hit zones
        // are read there.
        uint32_t offset = 0;
        if (share && !onTick && animator.loop && budget->phaseBuckets > 0 && budget->spreadPhases) offset = spreadOffset(registry, entity, budget->phaseBuckets);
        if (shareable && budget->phaseBuckets > 0 && animator.playing) {
            at.time = BucketedTime(at.time, clip->duration, animator.loop, budget->phaseBuckets, offset);
        } else if (offset != 0) {
            at.time = spreadTime(at.time, clip->duration, budget->phaseBuckets, offset);
        }
        const int32_t clipIndex = budget != nullptr ? static_cast<int32_t>(clip - library.GetClips(skin.skeletonID)->data()) : -1;
        // The side a cross-fade comes from keeps the offset it was last DRAWN with, which is another than this clip's when the fade changes `loop` (a walk into a
        // death, and back): the stamp's clip is the old one on the fade's first frame, and after it the stamp remembers.
        uint32_t fromOffset = 0;
        if (blending && share && !onTick && budget->phaseBuckets > 0 && budget->spreadPhases) {
            const SkinnedMeshComponent::PoseStamp& last = skin.poseStamp;
            fromOffset = last.skeleton != skin.skeletonID ? offset : (last.clip == clipIndex ? last.fromOffset : last.offset);
            const AnimationClip* previous = fromOffset != 0 ? library.FindClip(skin.skeletonID, animator.blendFromClip) : nullptr;
            if (previous != nullptr) at.fromTime = spreadTime(at.fromTime, previous->duration, budget->phaseBuckets, fromOffset);
        }

        // Not its turn (level of detail): it keeps the pose it has, and stands in its group by the time that pose is of.
        if (detail && holds(entity, animator, skin, skeleton->joints.size(), clipIndex, at.time, blending, 0u)) {
            keep(entity, skin);
            if (share && skin.poseStamp.shareable) joinGroup(entity, skin, PoseKey{clip, skin.poseStamp.timeBits}, false);
            continue;
        }
        const auto stampPose = [&] {
            if (budget == nullptr) return;
            skin.poseStamp = {skin.skeletonID, library.GenerationOf(skin.skeletonID), clipIndex, std::bit_cast<uint32_t>(at.time), shareable, !blending, 0u, offset, fromOffset};
        };

        // Another unit that samples this clip at this very time has the same pose: copy it and stop.
        if (shareable) {
            const entt::entity source = joinGroup(entity, skin, PoseKey{clip, std::bit_cast<uint32_t>(at.time)}, true);
            if (source != entt::null) {
                if (threaded) {
                    followers.emplace_back(entity, source);
                } else {
                    skin.jointMatrices = registry.get<SkinnedMeshComponent>(source).jointMatrices;
                    widenPosedBounds(registry.try_get<RenderableComponent>(entity), skin);
                }
                stampPose();
                ++budget->stats.shared;
                continue;
            }
        }

        if (threaded && !onTick && !posedByItself(registry, entity)) {
            PoseJob job{skeleton, clip, nullptr, at.time, at.fromTime, 0.0f, &skin, registry.try_get<RenderableComponent>(entity)};
            if (blending) {
                job.previous = library.FindClip(skin.skeletonID, animator.blendFromClip);
                job.weight = 1.0f - (at.remaining / animator.blendTotal);
            }
            jobs.push_back(job);
            ++budget->stats.evaluated;
            ++budget->stats.parallel;
            if (sim) ++sim->posesEvaluated;
            stampPose();
            continue;
        }

        if (onTick) SamplePoseDet(*skeleton, *clip, at.time, pose);
        else SamplePose(*skeleton, *clip, at.time, pose);
        // A clip whose root moves its body (HP6) is drawn in place: the body has been moved by it.
        if (onTick) RootMotionSystem::PoseInPlace(registry, library, entity, skin.skeletonID, *clip, at.time, pose);

        if (blending) {
            if (const AnimationClip* previous =
                    library.FindClip(skin.skeletonID, animator.blendFromClip)) {
                if (onTick) SamplePoseDet(*skeleton, *previous, at.fromTime, previousPose);
                else SamplePose(*skeleton, *previous, at.fromTime, previousPose);
                if (onTick) RootMotionSystem::PoseInPlace(registry, library, entity, skin.skeletonID, *previous, at.fromTime, previousPose);

                // Weight runs 0 to 1 as the remaining time runs down, so the
                // incoming clip arrives at full strength exactly when the
                // transition ends.
                const float weight = 1.0f - (at.remaining / animator.blendTotal);
                if (onTick) BlendPosesDet(previousPose, pose, weight, blended);
                else BlendPoses(previousPose, pose, weight, blended);
                pose.swap(blended);
            }
        }

        finishPose(registry, library, entity, *skeleton, skin, pose, locals, sim);
        if (budget != nullptr) {
            ++budget->stats.evaluated;
            stampPose();
        }
    }

    if (!jobs.empty()) {
        JobSystem::Dispatch(static_cast<uint32_t>(jobs.size()), 16, [&jobs](JobSystem::JobArgs args) { poseByJob(jobs[args.jobIndex]); }).Wait();
    }
    for (const auto& [entity, source] : followers) {
        auto& skin = registry.get<SkinnedMeshComponent>(entity);
        skin.jointMatrices = registry.get<SkinnedMeshComponent>(source).jointMatrices;
        widenPosedBounds(registry.try_get<RenderableComponent>(entity), skin);
    }
}

uint32_t AnimationSystem::GatherPalettes(entt::registry& registry,
                                         std::vector<glm::mat4>& outPalette,
                                         uint32_t capacity,
                                         uint32_t* dropped,
                                         const Frustum* priority,
                                         uint32_t priorityLayers,
                                         std::span<const AnimationView::Also> others) {
    outPalette.clear();
    uint32_t written = 0;
    uint32_t leftOut = 0;

    const bool anyInactive = Activation::Any(registry);
    const auto view = registry.view<SkinnedMeshComponent>();

    // A unit drawn at an unskinned level of detail (HK3) is a rigid mesh: it asks for no matrices and nothing of it is "left out".
    const bool anyLevels = !registry.view<LodStateComponent>().empty();
    const auto rigid = [&](entt::entity entity) {
        if (!anyLevels) return false;
        const auto* state = registry.try_get<LodStateComponent>(entity);
        return state != nullptr && state->Current() != nullptr && state->Current()->unskinned;
    };

    // Units of one pose group (HS14) read one slice: the first of a group that is served is the one the rest copy the base of.
    const AnimationBudget* const budget = registry.ctx().find<AnimationBudget>();
    const bool share = budget != nullptr && budget->sharePoses;
    std::vector<entt::entity> groupSource;

    const auto serve = [&](entt::entity entity) {
        auto& skin = view.get<SkinnedMeshComponent>(entity);
        const auto count = static_cast<uint32_t>(skin.jointMatrices.size());

        // A switched-off skin is not drawn, so it spends none of the palette's capacity (it used to, in pool order, and
        // starved an active skin behind it). -1 draws unskinned, as the over-capacity branch below does.
        if ((anyInactive && !Activation::IsActive(registry, entity)) || rigid(entity)) {
            skin.paletteBase = -1;
            return;
        }

        const uint32_t group = share ? skin.poseGroup : 0u;
        if (group != 0) {
            if (group >= groupSource.size()) groupSource.resize(group + 1, entt::null);
            if (groupSource[group] == entt::null) {
                groupSource[group] = entity;
            } else {
                const auto& source = view.get<SkinnedMeshComponent>(groupSource[group]);
                // Byte for byte, so that a unit written over after the pose pass (a layer) is drawn as it was written, in a slot of its own.
                if (source.jointMatrices.size() == count &&
                    std::memcmp(source.jointMatrices.data(), skin.jointMatrices.data(), count * sizeof(glm::mat4)) == 0) {
                    skin.paletteBase = source.paletteBase;
                    if (skin.paletteBase < 0 && count != 0) ++leftOut;
                    return;
                }
            }
        }

        if (count == 0 || written + count > capacity) {
            // -1 draws unskinned. The alternative is reading past the end of the
            // buffer, and robustBufferAccess is not enabled on this device, so
            // that is a device loss rather than a zeroed read. Counted when it is
            // ROOM that was lacking: an unskinned draw looks like a frozen unit.
            if (count != 0) ++leftOut;
            skin.paletteBase = -1;
            return;
        }

        skin.paletteBase = static_cast<int32_t>(written);
        outPalette.insert(outPalette.end(), skin.jointMatrices.begin(), skin.jointMatrices.end());
        written += count;
    };

    // Is there a choice to make? Only when a camera is given and the skins that would be served do not all fit (HK1).
    bool choose = false;
    if (priority != nullptr || !others.empty()) {
        uint64_t demand = 0;
        std::vector<bool> counted;
        for (auto entity : view) {
            if ((anyInactive && !Activation::IsActive(registry, entity)) || rigid(entity)) continue;
            const auto& skin = view.get<SkinnedMeshComponent>(entity);
            // A pose group takes one slice, so it is asked for once.
            if (share && skin.poseGroup != 0) {
                if (skin.poseGroup >= counted.size()) counted.resize(skin.poseGroup + 1, false);
                if (counted[skin.poseGroup]) continue;
                counted[skin.poseGroup] = true;
            }
            demand += skin.jointMatrices.size();
        }
        choose = demand > capacity;
    }

    if (!choose) {
        for (auto entity : view) serve(entity);
    } else {
        // Posed bounds, as the draw culls them. A skin no camera can see is served after every skin one can, in the same order,
        // and by membership only, so that a base moves only when a skin crosses a frustum. One that cannot be drawn (hidden,
        // switched off, or without a renderable or a transform) is in the second pass too.
        std::vector<Frustum> otherFrustums;
        for (const AnimationView::Also& other : others) otherFrustums.push_back(Frustum::FromMatrix(other.viewProjection));
        const auto onScreen = [&](entt::entity entity) {
            const auto* renderable = registry.try_get<RenderableComponent>(entity);
            const auto* world = registry.try_get<WorldTransformComponent>(entity);
            if (renderable == nullptr || world == nullptr || !renderable->isVisible) return false;
            if (anyInactive && !Activation::IsActive(registry, entity)) return false;
            glm::vec3 worldMin, worldMax;
            Frustum::TransformAABB(world->matrix, renderable->localBoundsMin, renderable->localBoundsMax, worldMin, worldMax);
            const auto draws = [&](const Frustum& frustum, uint32_t layers) {
                return (renderable->renderLayers & layers) != 0u && frustum.IntersectsAABB(worldMin, worldMax);
            };
            if (priority != nullptr && draws(*priority, priorityLayers)) return true;
            for (std::size_t i = 0; i < others.size(); ++i) {
                if (draws(otherFrustums[i], others[i].layerMask)) return true;
            }
            return false;
        };
        for (auto entity : view) {
            if (onScreen(entity)) serve(entity);
        }
        for (auto entity : view) {
            if (!onScreen(entity)) serve(entity);
        }
    }
    if (dropped != nullptr) *dropped = leftOut;
    return written;
}

} // namespace Supersonic
