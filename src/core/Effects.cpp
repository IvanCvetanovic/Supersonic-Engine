#include "core/Effects.hpp"

#include <cmath>
#include <utility>
#include <vector>

#include "core/Components.hpp"
#include "core/Log.hpp"
#include "core/ParticleSystem.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/SimulationClock.hpp"
#include "core/TransformSystem.hpp"
#include "core/VisionPresentation.hpp"

namespace Supersonic::Effects {

uint32_t LifetimeTicks(float seconds, float tickSeconds) {
    // `!(x > 0)` also reads a NaN as "not positive", so no comparison below meets one.
    if (!(tickSeconds > 0.0f) || !std::isfinite(tickSeconds)) return 1;
    if (!(seconds > 0.0f) || !std::isfinite(seconds)) return 1;
    // In double: the quotient of two floats is exact enough that "the nearest tick" does not depend on the platform's float
    // evaluation, and a seconds or a step the size of a denormal cannot overflow it into a value that cannot be cast.
    const double ticks = static_cast<double>(seconds) / static_cast<double>(tickSeconds) + 0.5;
    if (!(ticks < static_cast<double>(kMaxLifetimeTicks))) return kMaxLifetimeTicks;
    const uint32_t whole = static_cast<uint32_t>(std::floor(ticks));
    return whole < 1u ? 1u : whole;
}

uint32_t ScaleCount(uint32_t count, float scale) {
    if (!(scale > 0.0f) || !std::isfinite(scale)) return count;   // nonsense is no scale (a NaN is not above zero either)
    if (count == 0) return 0;
    // In double, as LifetimeTicks is: the product of a count and a float is exact enough that "the nearest whole number" is the same everywhere.
    const double scaled = std::floor(static_cast<double>(count) * static_cast<double>(scale) + 0.5);
    if (!(scaled < static_cast<double>(kMaxScaledCount))) return kMaxScaledCount;
    return scaled < 1.0 ? 1u : static_cast<uint32_t>(scaled);
}

uint32_t StopTicks(float particleLifetime, float tickSeconds) {
    if (!(tickSeconds > 0.0f) || !std::isfinite(tickSeconds)) return 1;
    if (!(particleLifetime > 0.0f) || !std::isfinite(particleLifetime)) return 1;
    // The ceiling of the quotient, less a hair: a lifetime that is a whole number of ticks in the author's head (one second at 50 Hz) is a
    // float quotient a millionth over it (1 / float(0.02) = 50.0000011), and that must not cost a tick of its own.
    constexpr double kHair = 1.0e-4;
    const double ticks = std::ceil(static_cast<double>(particleLifetime) / static_cast<double>(tickSeconds) - kHair);
    if (!(ticks < static_cast<double>(kMaxLifetimeTicks))) return kMaxLifetimeTicks;
    return ticks < 1.0 ? 1u : static_cast<uint32_t>(ticks);
}

namespace {

// A named float in a script's parameters or state (the vectors are a handful of pairs, as ScriptEngine's own findNamed reads them).
float* findNamed(std::vector<std::pair<std::string, float>>& values, const char* name) {
    for (auto& [key, value] : values) {
        if (key == name) return &value;
    }
    return nullptr;
}

// The engine's own cap on a script's state entries (ScriptEngine's scriptSetState): a write past it is dropped there, and is refused here.
constexpr size_t kMaxStateEntries = 32;

bool setState(ScriptComponent& script, const char* name, float value) {
    if (float* found = findNamed(script.state, name)) {
        *found = value;
        return true;
    }
    if (script.state.size() >= kMaxStateEntries) return false;
    script.state.emplace_back(name, value);
    return true;
}

// The length of a tick as the DRIVER reads it (SimulationDriver::Simulate: a clock step that is not a positive number is kDefaultGameTick, and that is what the
// scripts, the pacer and the recording are given), so that a lifetime counted here is counted in the unit the world ticks in. A world with no clock ticks at the default.
float tickSecondsOf(const entt::registry& registry) {
    const auto* clock = registry.ctx().find<SimulationClock>();
    return clock && clock->fixedDelta > 0.0f ? clock->fixedDelta : kDefaultGameTick;
}

bool finite4(const glm::vec4& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w);
}

// A lifetime that can be written into a parameter: the number itself when it is a usable one, one tick otherwise (LifetimeTicks reads both the same,
// and a NaN is not left in a scene snapshot or a save made while the effect is alive).
float usableSeconds(float seconds, float tickSeconds) {
    return (seconds > 0.0f && std::isfinite(seconds)) ? seconds : tickSeconds;
}

void tint(ParticleEmitterComponent& emitter, const glm::vec4& colour) {
    emitter.startColor = glm::vec4(colour.x, colour.y, colour.z, emitter.startColor.w * colour.w);
    emitter.endColor = glm::vec4(colour.x, colour.y, colour.z, emitter.endColor.w * colour.w);
}

void scaleCounts(ParticleEmitterComponent& emitter, float scale) {
    emitter.maxParticles = ScaleCount(emitter.maxParticles, scale);
    if (emitter.maxParticles > kMaxScaledCount) emitter.maxParticles = kMaxScaledCount;
    emitter.emitRate *= scale;
    for (EmitterBurst& burst : emitter.bursts) burst.count = ScaleCount(burst.count, scale);
}

// Gives `root` a TimedDestroyScript with `lifetimeSeconds`, or sets the Lifetime of the one it has. False (with the reason logged) for a root that
// has another script: that script ends it, or nothing does, and it is not this function's to replace.
bool giveLifetime(entt::registry& registry, entt::entity root, float lifetimeSeconds) {
    if (auto* script = registry.try_get<ScriptComponent>(root)) {
        if (script->scriptName != kTimedDestroyScript) {
            SUPERSONIC_LOG_WARN("Effects") << "a lifetime was asked for an effect whose root runs '" << script->scriptName
                                           << "'; it is left to end the effect itself";
            return false;
        }
        if (float* found = findNamed(script->parameters, kLifetimeParameter)) {
            *found = lifetimeSeconds;
        } else {
            script->parameters.emplace_back(kLifetimeParameter, lifetimeSeconds);
        }
        return true;
    }
    auto& script = registry.emplace<ScriptComponent>(root);
    script.scriptName = kTimedDestroyScript;
    script.isEnabled = true;
    script.parameters.emplace_back(kLifetimeParameter, lifetimeSeconds);
    return true;
}

} // namespace

entt::entity Play(entt::registry& registry, const std::string& prefabPath, const glm::vec3& position, const Parameters* parameters,
                  EntityIds::Id reservedId, std::string* message) {
    SerializationResult result;
    std::vector<entt::entity> made;
    const entt::entity root = PrefabSerializer::InstantiatePrefab(registry, prefabPath, &result, reservedId, &made);
    if (root == entt::null) {
        if (message) *message = result.message;
        return entt::null;
    }
    if (auto* transform = registry.try_get<TransformComponent>(root)) transform->position = position;
    if (!parameters || parameters->flags == 0) return root;

    const float tick = tickSecondsOf(registry);
    if ((parameters->flags & kApplyColour) != 0 && finite4(parameters->colour)) {
        for (const entt::entity entity : made) {
            if (auto* emitter = registry.try_get<ParticleEmitterComponent>(entity)) tint(*emitter, parameters->colour);
        }
    }
    if ((parameters->flags & kApplyCountScale) != 0 && parameters->countScale > 0.0f && std::isfinite(parameters->countScale)) {
        for (const entt::entity entity : made) {
            if (auto* emitter = registry.try_get<ParticleEmitterComponent>(entity)) scaleCounts(*emitter, parameters->countScale);
        }
    }
    if ((parameters->flags & kApplyLifetime) != 0) {
        giveLifetime(registry, root, usableSeconds(parameters->lifetime, tick));
    }
    return root;
}

bool Stop(entt::registry& registry, entt::entity root) {
    if (root == entt::null || !registry.valid(root)) return false;

    // Every emitter of the subtree stops emitting, and the longest particle lifetime among them is how long the effect has left.
    std::vector<entt::entity> subtree;
    TransformSystem::CollectSubtree(registry, root, subtree);
    float longest = 0.0f;
    for (const entt::entity entity : subtree) {
        if (auto* emitter = registry.try_get<ParticleEmitterComponent>(entity)) {
            ParticleSystem::Stop(*emitter);
            if (emitter->particleLifetime > longest && std::isfinite(emitter->particleLifetime)) longest = emitter->particleLifetime;
        }
    }

    const float tick = tickSecondsOf(registry);
    const uint32_t ticks = StopTicks(longest, tick);

    auto* script = registry.try_get<ScriptComponent>(root);
    if (script && script->scriptName != kTimedDestroyScript) {
        SUPERSONIC_LOG_WARN("Effects") << "an effect whose root runs '" << script->scriptName
                                       << "' was stopped: its emitters stop, and that script is left to end it";
        return false;
    }
    if (!script) {
        // The lifetime it is given is far past any end Stop writes (the end wins: TimedDestroyAt is the sooner of the two), so that the stop is
        // the only end this root has. A count of ticks of the script's own, from its first run.
        script = &registry.emplace<ScriptComponent>(root);
        script->scriptName = kTimedDestroyScript;
        script->isEnabled = true;
        script->parameters.emplace_back(kLifetimeParameter, 2.0f * static_cast<float>(kMaxLifetimeTicks) * tick);
    }

    const float ran = [&] {
        const float* found = findNamed(script->state, kTicksRunState);
        return found ? *found : 0.0f;
    }();
    const float end = ran + static_cast<float>(ticks);
    // A second stop never lengthens the first: an end already written that is as soon is kept (the script also ends at its own Lifetime when
    // that comes first, which is the same rule one level down).
    const float* existing = findNamed(script->state, kEndAtState);
    if (existing && *existing >= 0.0f && *existing <= end) return true;
    return setState(*script, kEndAtState, end);
}

bool SetOwner(entt::registry& registry, entt::entity root, entt::entity owner) {
    if (root == entt::null || !registry.valid(root)) return false;
    if (owner == entt::null) {
        registry.remove<FogOwnerComponent>(root);
        return true;
    }
    if (!registry.valid(owner)) return false;
    registry.emplace_or_replace<FogOwnerComponent>(root, FogOwnerComponent{owner, FogHides(registry, owner)});
    return true;
}

} // namespace Supersonic::Effects
