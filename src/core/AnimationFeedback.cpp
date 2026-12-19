#include "core/AnimationFeedback.hpp"

#include <cmath>

#include "core/AnimationEvents.hpp"
#include "core/CameraFollow.hpp"
#include "core/Components.hpp"
#include "core/Log.hpp"
#include "core/RandomService.hpp"
#include "core/ScriptEngine.hpp"

namespace Supersonic {

PresentationCueQueue& PresentationCueQueue::For(entt::registry& registry) {
    if (auto* found = registry.ctx().find<PresentationCueQueue>()) return *found;
    return registry.ctx().emplace<PresentationCueQueue>();
}

PresentationCueQueue* PresentationCueQueue::Find(entt::registry& registry) {
    return registry.ctx().find<PresentationCueQueue>();
}

namespace AnimationFeedback {

Named Classify(std::string_view eventName) {
    if (eventName.size() > kCueEventPrefix.size() && eventName.substr(0, kCueEventPrefix.size()) == kCueEventPrefix) {
        return {Kind::Cue, eventName.substr(kCueEventPrefix.size())};
    }
    if (eventName.size() > kEffectEventPrefix.size() && eventName.substr(0, kEffectEventPrefix.size()) == kEffectEventPrefix) {
        return {Kind::Effect, eventName.substr(kEffectEventPrefix.size())};
    }
    return {};
}

namespace {

// Where an event is heard from or an effect is made: the entity's world position as it stands in this tick or frame, composed from the
// transforms (the cached world matrices are not current inside a tick). An entity whose position cannot be read is the origin; a position
// that is not a number is the origin too, so a request never carries a NaN.
glm::vec3 positionOf(const entt::registry& registry, entt::entity entity) {
    glm::vec3 position(0.0f);
    if (!CameraFollowSystem::WorldPosition(registry, entity, position)) return glm::vec3(0.0f);
    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) return glm::vec3(0.0f);
    return position;
}

void pushCue(entt::registry& registry, entt::entity entity, std::string_view path, uint64_t tick, bool frameCounter) {
    PresentationCueQueue& queue = PresentationCueQueue::For(registry);
    if (queue.requests.size() >= kMaxPresentationCues) {
        ++queue.dropped;
        return;
    }
    PresentationCueRequest request;
    request.cue.assign(path);
    request.position = positionOf(registry, entity);
    request.counter = tick;
    request.key = RandomService::EntitySalt(registry, entity);
    request.frameCounter = frameCounter;
    queue.requests.push_back(std::move(request));
}

} // namespace

void DispatchSprite(entt::registry& registry, uint64_t tick) {
    const AnimationEvents* events = FindAnimationEvents(registry);
    if (events == nullptr || events->sprite.empty()) return;

    bool warnedRefusal = false;
    for (const AnimationEvent& event : events->sprite) {
        // Only an authored key names anything: a Finished entry has no name, and the lists hold nothing else.
        if (event.kind != AnimationEvent::SpriteFrame) continue;
        const Named named = Classify(event.name);
        if (named.kind == Kind::None) continue;
        if (!registry.valid(event.entity)) continue;
        if (named.kind == Kind::Cue) {
            pushCue(registry, event.entity, named.path, tick, false);
            continue;
        }
        const std::string path(named.path);
        const SupersonicEntity token = ScriptEngine::QueueEffect(registry, path.c_str(), positionOf(registry, event.entity), nullptr);
        if (token == SUPERSONIC_ENTITY_NONE && !warnedRefusal) {
            warnedRefusal = true;
            SUPERSONIC_LOG_WARN("AnimationFeedback") << "an effect named by the sprite event '" << event.name
                                                     << "' was refused (the 256 spawns a tick are used, or the ids have run out)";
        }
    }
}

void DispatchSkeletal(entt::registry& registry) {
    const AnimationEvents* events = FindAnimationEvents(registry);
    if (events == nullptr || events->skeletal.empty()) return;

    for (const AnimationEvent& event : events->skeletal) {
        if (event.kind != AnimationEvent::SkeletalKey) continue;
        const Named named = Classify(event.name);
        if (named.kind == Kind::None) continue;
        if (!registry.valid(event.entity)) continue;
        if (named.kind == Kind::Cue) {
            pushCue(registry, event.entity, named.path, 0, true);
            continue;
        }
        // An effect from frame state: refused. It would make an entity on a frame, and the hash a function of how many frames were drawn.
        PresentationCueQueue& queue = PresentationCueQueue::For(registry);
        ++queue.refusedEffects;
        if (!queue.warnedSkeletalEffect) {
            queue.warnedSkeletalEffect = true;
            SUPERSONIC_LOG_WARN("AnimationFeedback")
                << "the skeletal event '" << event.name << "' names an effect, which a model's clip cannot start: a clip runs on the frame's clock, and an entity made from it "
                   "would make the state hash a function of the frame rate. Make the effect from simulation state (a tick script or a layer's OnFixedUpdate), or author the event on a sprite flipbook.";
        }
    }
}

} // namespace AnimationFeedback

} // namespace Supersonic
