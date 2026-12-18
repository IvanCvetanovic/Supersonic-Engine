#include "core/TweenSystem.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/Easing.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace Supersonic::TweenSystem {

namespace {

// Where the tween is in its run, as the eased fraction. `elapsed` is already normalised for the loop mode.
float fraction(const Tween& tween) {
    if (tween.finished || !(tween.duration > 0.0f)) return 1.0f;
    if (tween.loop == TweenLoop::PingPong && tween.elapsed > tween.duration) {
        return Easing::Evaluate(tween.easing, (2.0f * tween.duration - tween.elapsed) / tween.duration);
    }
    return Easing::Evaluate(tween.easing, tween.elapsed / tween.duration);
}

bool allFinite(const float* values, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i) {
        if (!std::isfinite(values[i])) return false;
    }
    return true;
}

// Writes the value to the entity's component. False when the entity has not got what the target writes.
bool write(entt::registry& registry, entt::entity entity, const Tween& tween, const float v[4]) {
    switch (tween.target) {
    case TweenTarget::Position:
        if (auto* transform = registry.try_get<TransformComponent>(entity)) {
            transform->position = glm::vec3(v[0], v[1], v[2]);
            return true;
        }
        return false;
    case TweenTarget::Rotation:
        if (auto* transform = registry.try_get<TransformComponent>(entity)) {
            transform->rotation = glm::vec3(v[0], v[1], v[2]);
            return true;
        }
        return false;
    case TweenTarget::Scale:
        if (auto* transform = registry.try_get<TransformComponent>(entity)) {
            transform->scale = glm::vec3(v[0], v[1], v[2]);
            return true;
        }
        return false;
    case TweenTarget::MaterialTint:
        if (auto* material = registry.try_get<MaterialComponent>(entity)) {
            material->albedoColor = glm::vec4(v[0], v[1], v[2], v[3]);
            return true;
        }
        return false;
    case TweenTarget::OrthoHeight:
        if (auto* camera = registry.try_get<CameraComponent>(entity)) {
            camera->orthoHeight = v[0];
            return true;
        }
        return false;
    case TweenTarget::StateValue:
        if (auto* script = registry.try_get<ScriptComponent>(entity)) {
            for (auto& entry : script->state) {
                if (entry.first == tween.name) {
                    entry.second = v[0];
                    return true;
                }
            }
            script->state.emplace_back(tween.name, v[0]);
            return true;
        }
        return false;
    }
    return false;
}

bool hasTarget(const entt::registry& registry, entt::entity entity, TweenTarget target) {
    switch (target) {
    case TweenTarget::Position:
    case TweenTarget::Rotation:
    case TweenTarget::Scale: return registry.all_of<TransformComponent>(entity);
    case TweenTarget::MaterialTint: return registry.all_of<MaterialComponent>(entity);
    case TweenTarget::OrthoHeight: return registry.all_of<CameraComponent>(entity);
    case TweenTarget::StateValue: return registry.all_of<ScriptComponent>(entity);
    }
    return false;
}

} // namespace

uint32_t ChannelCount(TweenTarget target) {
    switch (target) {
    case TweenTarget::Position:
    case TweenTarget::Rotation:
    case TweenTarget::Scale: return 3;
    case TweenTarget::MaterialTint: return 4;
    case TweenTarget::OrthoHeight:
    case TweenTarget::StateValue: return 1;
    }
    return 0;
}

float Advance(Tween& tween, float dt) {
    if (tween.finished) return 1.0f;
    if (!(tween.duration > 0.0f)) {
        tween.finished = true;
        return 1.0f;
    }
    if (dt > 0.0f) tween.elapsed += dt;
    switch (tween.loop) {
    case TweenLoop::Once:
        if (tween.elapsed >= tween.duration) {
            tween.elapsed = tween.duration;
            tween.finished = true;
            return 1.0f;
        }
        break;
    case TweenLoop::Loop:
        if (tween.elapsed >= tween.duration) tween.elapsed = std::fmod(tween.elapsed, tween.duration);
        break;
    case TweenLoop::PingPong: {
        const float period = 2.0f * tween.duration;
        if (tween.elapsed >= period) tween.elapsed = std::fmod(tween.elapsed, period);
        break;
    }
    }
    return fraction(tween);
}

void Sample(const Tween& tween, float e, float out[4]) {
    const uint32_t channels = ChannelCount(tween.target);
    for (uint32_t i = 0; i < 4; ++i) {
        out[i] = i < channels ? tween.from[i] * (1.0f - e) + tween.to[i] * e : 0.0f;
    }
}

void Current(const Tween& tween, float out[4]) { Sample(tween, fraction(tween), out); }

uint32_t Start(entt::registry& registry, entt::entity entity, TweenTarget target, uint32_t easing, const float from[4],
               const float to[4], float duration, TweenLoop loop, const char* name) {
    if (!registry.valid(entity)) return 0;
    if (static_cast<uint32_t>(target) >= kTweenTargetCount || static_cast<uint32_t>(loop) >= kTweenLoopCount) return 0;
    const uint32_t channels = ChannelCount(target);
    if (!allFinite(from, channels) || !allFinite(to, channels)) return 0;
    if (!std::isfinite(duration) || duration < 0.0f) return 0;
    // A cycle with no length has no value to hold: only a Once tween may be instant.
    if (loop != TweenLoop::Once && !(duration > 0.0f)) return 0;
    if (target == TweenTarget::StateValue && (name == nullptr || name[0] == '\0')) return 0;
    if (!hasTarget(registry, entity, target)) return 0;

    auto& component = registry.get_or_emplace<TweenComponent>(entity);
    if (component.tweens.size() >= kMaxTweensPerEntity) return 0;

    Tween tween;
    tween.id = component.nextId++;
    tween.target = target;
    tween.easing = easing;
    tween.loop = loop;
    for (uint32_t i = 0; i < channels; ++i) {
        tween.from[i] = from[i];
        tween.to[i] = to[i];
    }
    tween.duration = duration;
    if (target == TweenTarget::StateValue) tween.name = name;
    float value[4];
    if (duration > 0.0f) {
        Sample(tween, 0.0f, value);
    } else {
        // An instant tween is at its end at once, and finishes on this tick's step like any other.
        Sample(tween, 1.0f, value);
        tween.finished = true;
    }
    write(registry, entity, tween, value);
    const uint32_t id = tween.id;
    component.tweens.push_back(std::move(tween));
    return id;
}

uint32_t Stop(entt::registry& registry, entt::entity entity, uint32_t id) {
    if (!registry.valid(entity)) return 0;
    auto* component = registry.try_get<TweenComponent>(entity);
    if (component == nullptr) return 0;
    const size_t before = component->tweens.size();
    component->tweens.erase(std::remove_if(component->tweens.begin(), component->tweens.end(),
                                           [id](const Tween& tween) { return id == 0 || tween.id == id; }),
                            component->tweens.end());
    const auto stopped = static_cast<uint32_t>(before - component->tweens.size());
    if (component->tweens.empty()) registry.remove<TweenComponent>(entity);
    return stopped;
}

bool IsActive(const entt::registry& registry, entt::entity entity, uint32_t id) {
    if (!registry.valid(entity)) return false;
    const auto* component = registry.try_get<TweenComponent>(entity);
    if (component == nullptr) return false;
    for (const Tween& tween : component->tweens) {
        if (tween.id == id) return !tween.finished;
    }
    return false;
}

bool IsFinished(const entt::registry& registry, entt::entity entity, uint32_t id) {
    if (!registry.valid(entity)) return false;
    const auto* component = registry.try_get<TweenComponent>(entity);
    if (component == nullptr) return false;
    for (const Tween& tween : component->tweens) {
        if (tween.id == id) return tween.finished;
    }
    return false;
}

void Update(entt::registry& registry, float gameTick) {
    auto view = registry.view<TweenComponent>();
    if (view.begin() == view.end()) return;
    const bool anyInactive = Activation::Any(registry);
    std::vector<entt::entity> spent;
    for (const entt::entity entity : view) {
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        auto& component = view.get<TweenComponent>(entity);
        // What finished on the previous tick has been seen by now.
        component.tweens.erase(std::remove_if(component.tweens.begin(), component.tweens.end(),
                                              [](const Tween& tween) { return tween.finished; }),
                               component.tweens.end());
        for (Tween& tween : component.tweens) {
            const float e = Advance(tween, gameTick);
            float value[4];
            Sample(tween, e, value);
            // A target the entity has lost ends the tween where it is.
            if (!write(registry, entity, tween, value)) tween.finished = true;
        }
        if (component.tweens.empty()) spent.push_back(entity);
    }
    for (const entt::entity entity : spent) registry.remove<TweenComponent>(entity);
}

} // namespace Supersonic::TweenSystem
