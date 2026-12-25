#include "core/SimAnimator.hpp"

#include "core/Activation.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/AnimationSystem.hpp"
#include "core/ClipEvents.hpp"
#include "core/Components.hpp"
#include "core/EventQueue.hpp"
#include "core/SimCounts.hpp"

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

    for (auto [entity, animator, mesh] : registry.view<AnimatorComponent, MeshComponent>().each()) {
        if (!animator.simulated) continue;
        // A switched-off model's clock does not run: it resumes where it was.
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        const std::uint32_t skeleton = library->Acquire(mesh.filePath);
        if (skeleton == AnimationLibrary::kInvalidSkeleton) continue;

        SimAnimatorComponent* state = registry.try_get<SimAnimatorComponent>(entity);
        const bool fresh = state == nullptr;
        if (fresh) state = &registry.emplace<SimAnimatorComponent>(entity);
        state->stepSeconds = 0.0f;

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
        noteEvents(registry, entity, *clip, animator.loop, before, after, crossings);
        remember();
    }
}

} // namespace Supersonic
