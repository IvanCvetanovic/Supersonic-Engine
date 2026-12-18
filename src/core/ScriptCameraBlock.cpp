#include "core/ScriptCameraBlock.hpp"

#include "core/CameraFollow.hpp"
#include "core/EcsUtils.hpp"
#include "core/ScriptEngine.hpp"

#include <cmath>

namespace Supersonic {

namespace ScriptCameraBlock {

namespace {

// A null opaque (a plugin that calls with the pointer it was never given) answers 0 and writes nothing, as the widgets block does.
entt::registry* registryOf(void* opaque) { return static_cast<entt::registry*>(opaque); }

// The camera a call names: the token 0 is the primary camera (the one the picture is made from), any other token an entity of the registry as ScriptEngine::EntityOf
// resolves it (a destroyed entity, a token from before a scene replacement and a number nobody minted are all entt::null). Whether it HAS a rig is the setters' to say.
entt::entity cameraOf(entt::registry& registry, SupersonicEntity token) {
    if (token == 0) return FindPrimaryCamera(registry);
    return ScriptEngine::EntityOf(registry, token);
}

int shake(void* opaque, SupersonicEntity camera, float amount) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr || !std::isfinite(amount) || !(amount > 0.0f)) return 0;
    return CameraFollowSystem::AddTrauma(*registry, cameraOf(*registry, camera), amount) ? 1 : 0;
}

int setTarget(void* opaque, SupersonicEntity camera, SupersonicEntity target) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr) return 0;
    const entt::entity rig = cameraOf(*registry, camera);
    // The token 0 clears. A token that names nothing is a mistake, not a clear: the rig keeps what it had.
    entt::entity goal = entt::null;
    if (target != 0) {
        goal = ScriptEngine::EntityOf(*registry, target);
        if (goal == entt::null) return 0;
    }
    return CameraFollowSystem::SetTarget(*registry, rig, goal) ? 1 : 0;
}

int setZoom(void* opaque, SupersonicEntity camera, float orthoHeight) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr || !std::isfinite(orthoHeight) || orthoHeight < 0.0f) return 0;
    return CameraFollowSystem::SetZoom(*registry, cameraOf(*registry, camera), orthoHeight) ? 1 : 0;
}

int cut(void* opaque, SupersonicEntity camera) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr) return 0;
    return CameraFollowSystem::Cut(*registry, cameraOf(*registry, camera)) ? 1 : 0;
}

} // namespace

SupersonicScriptCamera Make(entt::registry& registry) {
    return SupersonicScriptCamera{&registry, &shake, &setTarget, &setZoom, &cut};
}

} // namespace ScriptCameraBlock

} // namespace Supersonic
