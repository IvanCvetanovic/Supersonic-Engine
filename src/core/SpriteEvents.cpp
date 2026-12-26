#include "core/SpriteEvents.hpp"

#include "core/Activation.hpp"
#include "core/CanonicalOrder.hpp"
#include "core/EntityIds.hpp"
#include "core/EventQueue.hpp"

#include <algorithm>

namespace Supersonic::SpriteEvents {

namespace {

// SpriteAnimationSystem.cpp's kMaxStepsPerAdvance, which is private to it: the step budget past which Advance stops
// stepping and finishes in closed form. test_sprite runs rates around it and holds the two together.
constexpr int kStepBudget = 1024;

} // namespace

void Advance(const SpriteAnimationComponent& before, float fixedDelta, Step& out) {
    out.after = before;
    out.entered.clear();
    out.finished = false;
    out.truncated = false;
    SpriteAnimationComponent& sprite = out.after;

    // The early-outs of SpriteAnimationSystem::Advance, in its order.
    if (!sprite.playing) return;
    if (fixedDelta <= 0.0f) return;
    if (sprite.framesPerSecond <= 0.0f) return;
    const uint32_t count = sprite.resolvedFrameCount();
    if (count == 0) return;
    if (count == 1) {
        sprite.frame = 0;
        return;
    }
    const float secondsPerFrame = 1.0f / sprite.framesPerSecond;
    sprite.elapsed += fixedDelta;
    if (!(secondsPerFrame > 0.0f)) return;

    int budget = kStepBudget;
    while (sprite.elapsed >= secondsPerFrame) {
        if (budget-- == 0) {
            out.truncated = true;
            return;
        }
        sprite.elapsed -= secondsPerFrame;
        if (sprite.frame + 1 < count) {
            ++sprite.frame;
            out.entered.push_back(sprite.frame);
            continue;
        }
        if (sprite.loop) {
            sprite.frame = 0;
            out.entered.push_back(0);
            continue;
        }
        sprite.playing = false;
        sprite.elapsed = 0.0f;
        out.finished = true;
        return;
    }
}

bool IsFinished(const SpriteAnimationComponent& sprite) {
    if (sprite.loop || sprite.playing) return false;
    const uint32_t count = sprite.resolvedFrameCount();
    return count > 1 && sprite.frame == count - 1;
}

void Clear(entt::registry& registry) {
    if (auto* events = registry.ctx().find<AnimationEvents>()) events->sprite.clear();
}

void Collect(entt::registry& registry, float fixedDelta) {
    auto view = registry.view<SpriteEventsComponent, SpriteAnimationComponent>();
    if (view.begin() == view.end()) {
        Clear(registry);
        return;
    }
    AnimationEvents* events = registry.ctx().find<AnimationEvents>();
    if (events == nullptr) events = &registry.ctx().emplace<AnimationEvents>();
    events->sprite.clear();

    const bool anyInactive = Activation::Any(registry);
    Step step;
    auto push = [&](AnimationEvent&& event) {
        if (events->sprite.size() >= kMaxEventsPerList) {
            ++events->dropped;
            return;
        }
        events->sprite.push_back(std::move(event));
    };
    // Which entities a FULL list refuses is decided by the order of this walk: the view's own, or stable ids under PhysicsSettings::canonicalOrder (card HS18).
    for (const entt::entity entity : CanonicalOrder::Walk(registry, view, CanonicalOrder::Physics(registry))) {
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        const SpriteEventsComponent& track = view.get<SpriteEventsComponent>(entity);
        Advance(view.get<SpriteAnimationComponent>(entity), fixedDelta, step);
        if (step.truncated) ++events->dropped;
        for (const uint32_t cell : step.entered) {
            for (const SpriteEventKey& key : track.events) {
                if (key.frame != cell) continue;
                AnimationEvent event;
                event.entity = entity;
                event.kind = AnimationEvent::SpriteFrame;
                event.nameId = EventQueue::NameId(key.name);
                event.frame = cell;
                event.name = key.name;
                push(std::move(event));
            }
        }
        if (step.finished) {
            AnimationEvent event;
            event.entity = entity;
            event.kind = AnimationEvent::SpriteFinished;
            event.frame = step.after.frame;
            push(std::move(event));
        }
    }

    // The walk above is in the view's order, which is a property of how components were added and removed and not of the world: a script that acts on the n'th event would
    // act on another one in a world that holds the same entities made in another order (a scene read from a file is not the live registry it was saved from). So the list is put
    // in the entities' own order, EntityIds::Before (S2's tie-break: by stable id, an id before none, then by handle), and a stable sort keeps one entity's events in the order they
    // fired. It orders what is listed: when the list is FULL, which entries were refused is the walk's (`dropped` counts them), and only canonicalOrder makes the walk independent of history.
    if (events->sprite.size() > 1) {
        std::stable_sort(events->sprite.begin(), events->sprite.end(),
                         [&registry](const AnimationEvent& a, const AnimationEvent& b) { return EntityIds::Before(registry, a.entity, b.entity); });
    }
}

} // namespace Supersonic::SpriteEvents
