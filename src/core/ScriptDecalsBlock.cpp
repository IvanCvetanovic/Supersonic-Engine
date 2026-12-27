#include "core/ScriptDecalsBlock.hpp"

#include "core/Decals.hpp"
#include "core/ScriptEngine.hpp"

#include <glm/glm.hpp>

#include <cmath>

namespace Supersonic {

namespace ScriptDecalsBlock {

namespace {

// The record's blend numbers are MaterialComponent::BlendMode's, so the conversion is a cast and the two can not drift.
static_assert(static_cast<int>(MaterialComponent::BlendMode::Alpha) == 0 && static_cast<int>(MaterialComponent::BlendMode::Additive) == 1 &&
                  static_cast<int>(MaterialComponent::BlendMode::Premultiplied) == 2,
              "the ABI's decal blend numbers are the engine's");

// A null opaque (a plugin that calls with the pointer it was never given) answers 0 and does nothing.
entt::registry* registryOf(void* opaque) { return static_cast<entt::registry*>(opaque); }

int place(void* opaque, const SupersonicDecal* decal, const char* materialPath, SupersonicEntity on) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr || decal == nullptr) return 0;

    constexpr unsigned int kKnown = SUPERSONIC_DECAL_HAS_LIFETIME | SUPERSONIC_DECAL_HAS_FADE | SUPERSONIC_DECAL_UNLIT;
    if ((decal->flags & ~kKnown) != 0u || decal->blend > static_cast<unsigned int>(MaterialComponent::BlendMode::Premultiplied)) return 0;
    const glm::vec3 point(decal->point[0], decal->point[1], decal->point[2]);
    const glm::vec3 normal(decal->normal[0], decal->normal[1], decal->normal[2]);
    const glm::vec4 color(decal->color[0], decal->color[1], decal->color[2], decal->color[3]);
    const float length = glm::length(normal);
    if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z) || !(length > 0.0f) || !std::isfinite(length) || !std::isfinite(decal->size) || decal->size < 0.0f ||
        !std::isfinite(decal->roll) || !std::isfinite(color.r) || !std::isfinite(color.g) || !std::isfinite(color.b) || !std::isfinite(color.a)) {
        return 0;
    }

    DecalSpawn spawn;
    if (materialPath != nullptr) spawn.material = materialPath;
    spawn.point = point;
    spawn.normal = normal;
    spawn.size = decal->size;
    spawn.roll = decal->roll;
    if (decal->flags & SUPERSONIC_DECAL_HAS_LIFETIME) spawn.lifetimeTicks = decal->lifetimeTicks;
    if (decal->flags & SUPERSONIC_DECAL_HAS_FADE) spawn.fadeTicks = decal->fadeTicks;
    spawn.color = color;
    spawn.blend = static_cast<MaterialComponent::BlendMode>(decal->blend);
    spawn.unlit = (decal->flags & SUPERSONIC_DECAL_UNLIT) != 0u;
    return ScriptEngine::QueueDecal(*registry, on, spawn);
}

int setMaxDistance(void* opaque, float metres) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr || !std::isfinite(metres)) return 0;
    DecalPool::For(*registry).settings.maxDistance = metres > 0.0f ? metres : 0.0f;
    return 1;
}

} // namespace

SupersonicScriptDecals Make(entt::registry& registry) {
    return SupersonicScriptDecals{&registry, &place, &setMaxDistance};
}

} // namespace ScriptDecalsBlock

} // namespace Supersonic
