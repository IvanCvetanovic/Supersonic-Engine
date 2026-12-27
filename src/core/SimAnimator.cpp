#include "core/SimAnimator.hpp"

#include "core/Activation.hpp"
#include "core/AnimationGraphSystem.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/AnimationSystem.hpp"
#include "core/ClipEvents.hpp"
#include "core/Components.hpp"
#include "core/EventQueue.hpp"
#include "core/RagdollSystem.hpp"
#include "core/RootMotion.hpp"
#include "core/SimCounts.hpp"
#include "core/SocketSystem.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

namespace Supersonic {

namespace {

// Where an unwrapped clock is on a clip: wrapped for a loop, clamped for a clip that plays once, computed in double so that a count
// of ticks gives the same value however long the run has been.
float clockAt(double time, float duration, bool loop) {
    if (!std::isfinite(time)) return 0.0f;
    const double d = static_cast<double>(duration);
    if (!loop) return static_cast<float>(std::clamp(time, 0.0, d));
    double wrapped = std::fmod(time, d);
    if (wrapped < 0.0) wrapped += d;
    const float result = static_cast<float>(wrapped);
    return result < duration ? result : 0.0f;   // the loop's end is its beginning
}

// Where the clock stands on the unwrapped line the keys are crossed on: the float the animator HOLDS (clockAt's), put back on its lap. The
// keys are crossed by that time, which is the one the game reads and the one a count started again begins from (a speed written, a loop
// switched), because the double a tick works it out from can lie the other side of a key from it: a key would be dropped at that seam.
// Never decreasing in `time`, so a move forwards is never crossed backwards.
double heldAt(double time, float duration, bool loop) {
    if (!std::isfinite(time)) return time;
    if (!loop) return static_cast<double>(clockAt(time, duration, false));
    const double d = static_cast<double>(duration);
    double wrapped = std::fmod(time, d);
    if (wrapped < 0.0) wrapped += d;
    // The lap from the remainder, not from a second division, which could round up to the next lap. A float time equal to the duration
    // is the next lap's zero, which clockAt answers as 0.
    return std::round((time - wrapped) / d) * d + static_cast<double>(static_cast<float>(wrapped));
}

// By bits: a value written from outside is seen even when it compares equal (a -0.0 for a 0.0), and a NaN is not new every tick.
bool differs(float a, float b) { return std::memcmp(&a, &b, sizeof(float)) != 0; }

AnimationLibrary* libraryOf(entt::registry& registry) {
    AnimationLibrary* const* published = registry.ctx().find<AnimationLibrary*>();
    return published != nullptr ? *published : nullptr;
}

// The tick state of an animator that is no longer simulated (or lost its animator) goes.
void forgetUnmarked(entt::registry& registry) {
    const auto* states = std::as_const(registry).storage<SimAnimatorComponent>();
    if (states == nullptr || states->empty()) return;
    std::vector<entt::entity> gone;
    for (const entt::entity entity : registry.view<SimAnimatorComponent>()) {
        const auto* animator = registry.try_get<AnimatorComponent>(entity);
        if (animator == nullptr || !animator->simulated) gone.push_back(entity);
    }
    registry.remove<SimAnimatorComponent>(gone.begin(), gone.end());
}

void note(SimAnimationEvents& list, AnimationEvent&& event) {
    if (list.pending.size() >= kMaxEventsPerList) {
        ++list.dropped;
        return;
    }
    list.pending.push_back(std::move(event));
}

// The keys this tick's move crossed, and the arrival at the end of a clip that plays once, kept for the frame to list.
void noteEvents(entt::registry& registry, entt::entity entity, const AnimationClip& clip, bool loop, double from, double to,
                std::vector<std::uint32_t>& crossings) {
    if (clip.events.empty() && loop) return;
    crossings.clear();
    const ClipEvents::CrossResult crossed = ClipEvents::CrossedBetween(clip.events, clip.duration, loop, from, to, crossings);
    if (crossings.empty() && !crossed.reachedEnd && !crossed.truncated) return;
    SimAnimationEvents* list = registry.ctx().find<SimAnimationEvents>();
    if (list == nullptr) list = &registry.ctx().emplace<SimAnimationEvents>();
    for (const std::uint32_t index : crossings) {
        const AnimationEventKey& key = clip.events[index];
        AnimationEvent event;
        event.entity = entity;
        event.kind = AnimationEvent::SkeletalKey;
        event.nameId = EventQueue::NameId(key.name);
        event.time = key.time;
        event.name = key.name;
        event.clip = clip.name;
        note(*list, std::move(event));
    }
    if (crossed.truncated) ++list->dropped;
    if (crossed.reachedEnd) {
        AnimationEvent event;
        event.entity = entity;
        event.kind = AnimationEvent::SkeletalFinished;
        event.clip = clip.name;
        note(*list, std::move(event));
    }
}

// The graph of an entity whose animator a graph drives (HP13), or null.
AnimationGraphComponent* drivenByGraph(entt::registry& registry, entt::entity entity) {
    AnimationGraphComponent* driven = registry.try_get<AnimationGraphComponent>(entity);
    return driven != nullptr && !driven->graphPath.empty() ? driven : nullptr;
}

// One tick of a graph: its state machine, and its events kept for the frame as a clip's are.
void tickGraph(entt::registry& registry, AnimationLibrary& library, entt::entity entity, AnimatorComponent& animator, const std::string& rig,
               AnimationGraphComponent& driven, float tickSeconds, SimCounts* counts, std::vector<AnimationGraphEvent>& events) {
    animator.finished = false;
    if (!animator.playing) return;
    const std::uint32_t skeleton = library.Acquire(rig);
    const std::vector<AnimationClip>* clips = library.GetClips(skeleton);
    const AnimationGraph* graph = AnimationGraphLibrary::For(registry).Acquire(driven.graphPath);
    if (clips == nullptr || graph == nullptr) return;
    events.clear();
    AnimationGraphSystem::Step(*graph, *clips, driven, static_cast<double>(animator.speed), static_cast<double>(tickSeconds), &events);
    if (counts != nullptr) ++counts->animatorsAdvanced;
    if (events.empty()) return;
    SimAnimationEvents* list = registry.ctx().find<SimAnimationEvents>();
    if (list == nullptr) list = &registry.ctx().emplace<SimAnimationEvents>();
    for (const AnimationGraphEvent& event : events) note(*list, AnimationGraphSystem::ToAnimationEvent(entity, event));
}

void anchor(SimAnimatorComponent& state, const AnimatorComponent& animator, float tickSeconds) {
    state.ticks = 0;
    state.anchorTime = animator.time;
    state.anchorFromTime = animator.blendFromTime;
    state.anchorRemaining = animator.blendRemaining;
    state.anchorSpeed = animator.speed;
    state.anchorDelta = tickSeconds;
    state.anchorLoop = animator.loop;
}

} // namespace

void SimAnimationSystem::Hold(entt::registry& registry) {
    if (const auto* graphs = std::as_const(registry).storage<AnimationGraphComponent>(); graphs != nullptr && !graphs->empty()) {
        for (auto [entity, driven, animator] : registry.view<AnimationGraphComponent, AnimatorComponent>().each()) {
            if (!animator.simulated) continue;
            driven.previous = driven.layers;
            driven.moved.clear();
        }
    }
    const auto* states = std::as_const(registry).storage<SimAnimatorComponent>();
    if (states == nullptr || states->empty()) return;
    for (auto [entity, state] : registry.view<SimAnimatorComponent>().each()) state.stepSeconds = 0.0f;
}

void SimAnimationSystem::Tick(entt::registry& registry, float tickSeconds) {
    forgetUnmarked(registry);

    // A registry with no animator is not touched, not even by the storage a view would make.
    const auto* animators = std::as_const(registry).storage<AnimatorComponent>();
    if (animators == nullptr || animators->empty()) return;
    AnimationLibrary* library = libraryOf(registry);
    if (library == nullptr) return;

    const bool anyInactive = Activation::Any(registry);
    SimCounts* const counts = registry.ctx().find<SimCounts>();
    std::vector<std::uint32_t> crossings;
    std::vector<AnimationGraphEvent> graphEvents;

    for (auto [entity, animator, mesh] : registry.view<AnimatorComponent, MeshComponent>().each()) {
        if (!animator.simulated) continue;
        if (AnimationGraphComponent* driven = drivenByGraph(registry, entity)) {
            // A graph (HP13) in place of the clip: no clock of the clip's is kept, and until it moves there is nothing to draw between.
            registry.remove<SimAnimatorComponent>(entity);
            driven->previous = driven->layers;
            driven->moved.clear();
            if (anyInactive && !Activation::IsActive(registry, entity)) continue;
            tickGraph(registry, *library, entity, animator, mesh.filePath, *driven, tickSeconds, counts, graphEvents);
            continue;
        }
        SimAnimatorComponent* state = registry.try_get<SimAnimatorComponent>(entity);
        // Until this tick moves its clocks there is nothing to draw between.
        if (state != nullptr) state->stepSeconds = 0.0f;
        // A switched-off model's clock does not run: it resumes where it was.
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        const std::uint32_t skeleton = library->Acquire(mesh.filePath);
        if (skeleton == AnimationLibrary::kInvalidSkeleton) continue;

        const bool fresh = state == nullptr;
        if (fresh) state = &registry.emplace<SimAnimatorComponent>(entity);

        // The frame path's rule for a change of clip, on the tick.
        const bool switched = animator.clipName != animator.activeClip;
        if (switched) AnimationSystem::BeginTransition(animator, *library, skeleton);

        if (fresh || switched || differs(animator.time, state->lastTime) || differs(animator.blendFromTime, state->lastFromTime) ||
            differs(animator.blendRemaining, state->lastRemaining) || differs(animator.speed, state->anchorSpeed) ||
            animator.loop != state->anchorLoop || differs(tickSeconds, state->anchorDelta)) {
            anchor(*state, animator, tickSeconds);
        }

        const auto remember = [&] {
            state->lastTime = animator.time;
            state->lastFromTime = animator.blendFromTime;
            state->lastRemaining = animator.blendRemaining;
        };

        if (!animator.playing) {
            remember();
            continue;
        }

        ++state->ticks;
        const double dt = static_cast<double>(tickSeconds);
        const double speed = static_cast<double>(animator.speed);
        const double elapsed = static_cast<double>(state->ticks) * dt;
        const double moved = elapsed * speed;

        // The outgoing clip keeps running for the length of the fade, and the fade is real seconds, not scaled by the speed.
        if (animator.blendRemaining > 0.0f) {
            if (const AnimationClip* previous = library->FindClip(skeleton, animator.blendFromClip);
                previous != nullptr && previous->duration > 0.0f) {
                animator.blendFromTime = clockAt(static_cast<double>(state->anchorFromTime) + moved, previous->duration, animator.loop);
            }
            animator.blendRemaining = std::max(0.0f, static_cast<float>(static_cast<double>(state->anchorRemaining) - elapsed));
        }

        const AnimationClip* clip = library->FindClip(skeleton, animator.clipName);
        if (clip == nullptr || !(clip->duration > 0.0f)) {
            animator.finished = false;
            remember();
            continue;
        }

        const double before = static_cast<double>(state->anchorTime) + static_cast<double>(state->ticks - 1) * dt * speed;
        const double after = static_cast<double>(state->anchorTime) + moved;
        animator.time = clockAt(after, clip->duration, animator.loop);
        if (counts != nullptr) ++counts->animatorsAdvanced;
        animator.finished = !animator.loop && ((animator.speed > 0.0f && animator.time >= clip->duration) ||
                                               (animator.speed < 0.0f && animator.time <= 0.0f));
        state->stepSeconds = tickSeconds;
        noteEvents(registry, entity, *clip, animator.loop, heldAt(before, clip->duration, animator.loop),
                   heldAt(after, clip->duration, animator.loop), crossings);
        remember();
    }
}

SimAnimationSystem::TickSpan SimAnimationSystem::LastSpan(const SimAnimatorComponent& state, float duration, float outgoingDuration,
                                                        bool loop) {
    TickSpan span;
    if (state.ticks == 0) return span;
    // The very sums Tick makes, so that what root motion moves over is what the clock moved over.
    const double dt = static_cast<double>(state.anchorDelta);
    const double speed = static_cast<double>(state.anchorSpeed);
    const double before = static_cast<double>(state.ticks - 1) * dt * speed;
    const double after = static_cast<double>(state.ticks) * dt * speed;
    if (duration > 0.0f) {
        span.from = heldAt(static_cast<double>(state.anchorTime) + before, duration, loop);
        span.to = heldAt(static_cast<double>(state.anchorTime) + after, duration, loop);
    }
    if (outgoingDuration > 0.0f) {
        span.outgoingFrom = heldAt(static_cast<double>(state.anchorFromTime) + before, outgoingDuration, loop);
        span.outgoingTo = heldAt(static_cast<double>(state.anchorFromTime) + after, outgoingDuration, loop);
    }
    return span;
}

SimAnimationSystem::RenderClock SimAnimationSystem::RenderAt(const AnimatorComponent& animator, const SimAnimatorComponent* state,
                                                            float duration, float fromDuration, float alpha) {
    RenderClock now{animator.time, animator.blendFromTime, animator.blendRemaining};
    // Nothing to draw between: the last tick did not move the clocks, or something wrote to them since (a scrub, a restart).
    if (state == nullptr || state->stepSeconds == 0.0f || !(alpha < 1.0f) || state->ticks == 0 || differs(animator.time, state->lastTime) ||
        differs(animator.blendFromTime, state->lastFromTime) || differs(animator.blendRemaining, state->lastRemaining)) {
        return now;
    }
    const double elapsed = (static_cast<double>(state->ticks - 1) + static_cast<double>(std::max(0.0f, alpha))) * static_cast<double>(state->anchorDelta);
    const double moved = elapsed * static_cast<double>(state->anchorSpeed);
    RenderClock at = now;
    if (duration > 0.0f) at.time = clockAt(static_cast<double>(state->anchorTime) + moved, duration, state->anchorLoop);
    if (state->anchorRemaining > 0.0f) {
        if (fromDuration > 0.0f) at.fromTime = clockAt(static_cast<double>(state->anchorFromTime) + moved, fromDuration, state->anchorLoop);
        at.remaining = std::max(0.0f, static_cast<float>(static_cast<double>(state->anchorRemaining) - elapsed));
    }
    return at;
}

std::size_t SimAnimationSystem::JointModelMatrices(entt::registry& registry, entt::entity entity, const std::uint32_t* joints,
                                                   std::size_t count, glm::mat4* out) {
    if (joints == nullptr || out == nullptr || count == 0 || !registry.valid(entity)) return 0;
    // A ragdoll's joints are where its bodies are (HP8), animator or not.
    if (registry.all_of<RagdollStateComponent>(entity)) {
        std::vector<glm::mat4> model;
        if (!RagdollSystem::ModelPose(registry, entity, model)) return 0;
        for (std::size_t i = 0; i < count; ++i) {
            if (joints[i] >= model.size()) return 0;
        }
        for (std::size_t i = 0; i < count; ++i) out[i] = model[joints[i]];
        return count;
    }
    return AnimatedModelMatrices(registry, entity, joints, count, out);
}

std::size_t SimAnimationSystem::AnimatedModelMatrices(entt::registry& registry, entt::entity entity, const std::uint32_t* joints,
                                                      std::size_t count, glm::mat4* out) {
    if (joints == nullptr || out == nullptr || count == 0 || !registry.valid(entity)) return 0;
    const auto* animator = registry.try_get<AnimatorComponent>(entity);
    const auto* mesh = registry.try_get<MeshComponent>(entity);
    AnimationLibrary* library = libraryOf(registry);
    if (animator == nullptr || !animator->simulated || mesh == nullptr || library == nullptr) return 0;
    const std::uint32_t id = library->Acquire(mesh->filePath);
    const Skeleton* skeleton = library->GetSkeleton(id);
    if (skeleton == nullptr || skeleton->empty()) return 0;

    // The asked joints and everything above them, and nothing else is sampled.
    const std::size_t jointCount = skeleton->joints.size();
    std::vector<std::uint8_t> needed(jointCount, 0);
    for (std::size_t i = 0; i < count; ++i) {
        if (joints[i] >= jointCount) return 0;
        needed[joints[i]] = 1;
    }
    // Parents come before children (the loader orders them), so one walk back marks every ancestor.
    for (std::size_t i = jointCount; i-- > 0;) {
        const int parent = skeleton->joints[i].parent;
        if (needed[i] != 0 && parent >= 0) needed[static_cast<std::size_t>(parent)] = 1;
    }

    // The clip the last tick played; one not ticked yet is at its own clock.
    const bool ticked = registry.all_of<SimAnimatorComponent>(entity);
    AnimationGraphComponent* driven = drivenByGraph(registry, entity);
    const AnimationClip* clip = driven != nullptr ? nullptr : library->FindClip(id, ticked ? animator->activeClip : animator->clipName);
    std::vector<JointPose> pose;
    bool posed = clip != nullptr;
    if (driven != nullptr) {
        // A graph's pose where its layers are (HP13); one that cannot be read leaves the bind pose, as the picture does.
        const AnimationGraph* graph = AnimationGraphLibrary::For(registry).Acquire(driven->graphPath);
        const std::vector<AnimationClip>* clips = library->GetClips(id);
        if (graph != nullptr && clips != nullptr) {
            // A clip whose root moves its body (HP6) is posed in place, sample by sample.
            AnimationGraphSystem::SampleFilter inPlace;
            if (registry.all_of<RootMotionComponent>(entity)) {
                inPlace = [&registry, library, entity, id](const AnimationClip& sampled, float time, std::vector<JointPose>& into) {
                    RootMotionSystem::PoseInPlace(registry, *library, entity, id, sampled, time, into);
                };
            }
            AnimationGraphSystem::Pose(*graph, *skeleton, *clips, *driven, driven->layers, pose, &needed, inPlace ? &inPlace : nullptr);
            posed = true;
        }
    } else if (clip != nullptr) {
        AnimationSystem::SamplePoseDet(*skeleton, *clip, animator->time, pose, &needed);
        RootMotionSystem::PoseInPlace(registry, *library, entity, id, *clip, animator->time, pose);
        if (animator->blendRemaining > 0.0f && animator->blendTotal > 0.0f) {
            if (const AnimationClip* previous = library->FindClip(id, animator->blendFromClip)) {
                std::vector<JointPose> from;
                std::vector<JointPose> blended;
                AnimationSystem::SamplePoseDet(*skeleton, *previous, animator->blendFromTime, from, &needed);
                RootMotionSystem::PoseInPlace(registry, *library, entity, id, *previous, animator->blendFromTime, from);
                AnimationSystem::BlendPosesDet(from, pose, 1.0f - (animator->blendRemaining / animator->blendTotal), blended);
                pose.swap(blended);
            }
        }
    }

    // ComposePose's own operations, for the marked joints: the same bits as the matrices the picture composes.
    std::vector<glm::mat4> globals(jointCount, glm::mat4(1.0f));
    for (std::size_t i = 0; i < jointCount; ++i) {
        if (needed[i] == 0) continue;
        const Joint& joint = skeleton->joints[i];
        if (!posed) {
            globals[i] = glm::inverse(joint.inverseBind);   // the bind pose, as an identity palette shows it
            continue;
        }
        const glm::mat4 parentGlobal = joint.parent >= 0 ? globals[static_cast<std::size_t>(joint.parent)] : glm::mat4(1.0f);
        globals[i] = parentGlobal * joint.preTransform * AnimationSystem::LocalFromPose(pose[i]);
    }
    for (std::size_t i = 0; i < count; ++i) out[i] = globals[joints[i]];
    return count;
}

std::optional<glm::mat4> SimAnimationSystem::JointWorld(entt::registry& registry, entt::entity entity, const std::string& joint) {
    AnimationLibrary* library = libraryOf(registry);
    if (library == nullptr || !registry.valid(entity)) return std::nullopt;
    const auto* mesh = registry.try_get<MeshComponent>(entity);
    if (mesh == nullptr) return std::nullopt;
    const Skeleton* skeleton = library->GetSkeleton(library->Acquire(mesh->filePath));
    if (skeleton == nullptr) return std::nullopt;
    const int index = SocketSystem::FindJoint(*skeleton, joint);
    if (index < 0) return std::nullopt;
    const std::uint32_t asked = static_cast<std::uint32_t>(index);
    glm::mat4 model(1.0f);
    if (JointModelMatrices(registry, entity, &asked, 1, &model) != 1) return std::nullopt;
    return TransformSystem::CurrentWorldMatrix(registry, entity) * model;
}

} // namespace Supersonic
