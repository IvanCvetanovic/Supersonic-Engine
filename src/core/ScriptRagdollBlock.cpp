#include "core/ScriptRagdollBlock.hpp"

#include "core/RagdollSystem.hpp"
#include "core/ScriptEngine.hpp"

#include <glm/glm.hpp>

#include <cmath>
#include <cstddef>

namespace Supersonic {

namespace ScriptRagdollBlock {

namespace {

constexpr std::size_t kMaxJointName = 256;

bool finite(const float v[3]) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }
glm::vec3 vectorOf(const float v[3]) { return glm::vec3(v[0], v[1], v[2]); }

// A null opaque (a plugin that calls with the pointer it was never given) answers 0 and queues nothing.
entt::registry* registryOf(void* opaque) { return static_cast<entt::registry*>(opaque); }

int activate(void* opaque, SupersonicEntity character, const SupersonicRagdollActivation* how, const char* fromJoint) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr) return 0;

    RagdollActivation activation;
    if (how != nullptr) {
        constexpr unsigned int kKnown = SUPERSONIC_RAGDOLL_HAS_VELOCITY | SUPERSONIC_RAGDOLL_HAS_IMPULSE_POINT;
        // Every float, the ignored ones too: a NaN anywhere is a script that lost track of its numbers, and nothing is done for it.
        if ((how->flags & ~kKnown) != 0u || !finite(how->velocity) || !finite(how->impulse) || !finite(how->impulsePoint) || !std::isfinite(how->blendSeconds) ||
            how->blendSeconds < 0.0f) {
            return 0;
        }
        if (how->flags & SUPERSONIC_RAGDOLL_HAS_VELOCITY) activation.velocity = vectorOf(how->velocity);
        activation.impulse = vectorOf(how->impulse);
        if (how->flags & SUPERSONIC_RAGDOLL_HAS_IMPULSE_POINT) activation.impulsePoint = vectorOf(how->impulsePoint);
        activation.blendSeconds = how->blendSeconds;
    }
    if (fromJoint != nullptr) {
        std::size_t length = 0;
        while (length <= kMaxJointName && fromJoint[length] != '\0') ++length;
        if (length > kMaxJointName) return 0;
        activation.from.assign(fromJoint, length);
    }
    return ScriptEngine::QueueRagdoll(*registry, character, true, activation);
}

int deactivate(void* opaque, SupersonicEntity character) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr) return 0;
    return ScriptEngine::QueueRagdoll(*registry, character, false, RagdollActivation{});
}

int isRagdoll(void* opaque, SupersonicEntity character) {
    const entt::registry* registry = registryOf(opaque);
    if (registry == nullptr) return 0;
    const entt::entity entity = ScriptEngine::EntityOf(*registry, character);
    return entity != entt::null && RagdollSystem::IsRagdoll(*registry, entity) ? 1 : 0;
}

int isPartial(void* opaque, SupersonicEntity character) {
    const entt::registry* registry = registryOf(opaque);
    if (registry == nullptr) return 0;
    const entt::entity entity = ScriptEngine::EntityOf(*registry, character);
    return entity != entt::null && RagdollSystem::IsPartial(*registry, entity) ? 1 : 0;
}

} // namespace

SupersonicScriptRagdoll Make(entt::registry& registry) {
    return SupersonicScriptRagdoll{&registry, &activate, &deactivate, &isRagdoll, &isPartial};
}

} // namespace ScriptRagdollBlock

} // namespace Supersonic
