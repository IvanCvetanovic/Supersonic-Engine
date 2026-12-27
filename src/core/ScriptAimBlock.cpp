#include "core/ScriptAimBlock.hpp"

#include "core/PlayerAim.hpp"
#include "core/ScriptEngine.hpp"

#include <cmath>

namespace Supersonic {

namespace ScriptAimBlock {

namespace {

// The registry and the entity of a call: false for a null opaque and for a token that names nothing.
bool targetOf(void* opaque, SupersonicEntity token, entt::registry*& registry, entt::entity& entity) {
    registry = static_cast<entt::registry*>(opaque);
    if (registry == nullptr) return false;
    entity = ScriptEngine::EntityOf(*registry, token);
    return entity != entt::null;
}

void write(float out[3], const glm::vec3& v) {
    out[0] = v.x;
    out[1] = v.y;
    out[2] = v.z;
}

int angles(void* opaque, SupersonicEntity token, float* outYaw, float* outPitch) {
    entt::registry* registry = nullptr;
    entt::entity entity = entt::null;
    if (!targetOf(opaque, token, registry, entity)) return 0;
    const auto* aim = registry->try_get<PlayerAimComponent>(entity);
    if (aim == nullptr) return 0;
    if (outYaw != nullptr) *outYaw = aim->yaw;
    if (outPitch != nullptr) *outPitch = aim->pitch;
    return 1;
}

int look(void* opaque, SupersonicEntity token, float yawRight, float pitchUp) {
    entt::registry* registry = nullptr;
    entt::entity entity = entt::null;
    // A part that is not finite refuses the whole call: C++'s Look would take the other one alone.
    if (!std::isfinite(yawRight) || !std::isfinite(pitchUp) || !targetOf(opaque, token, registry, entity)) return 0;
    auto* aim = registry->try_get<PlayerAimComponent>(entity);
    if (aim == nullptr) return 0;
    PlayerAimSystem::Look(*aim, yawRight, pitchUp);
    PlayerAimSystem::MirrorCamera(*registry, entity);
    return 1;
}

int kick(void* opaque, SupersonicEntity token, float pitchUp, float yawRight) {
    entt::registry* registry = nullptr;
    entt::entity entity = entt::null;
    if (!std::isfinite(pitchUp) || !std::isfinite(yawRight) || !targetOf(opaque, token, registry, entity)) return 0;
    return PlayerAimSystem::Kick(*registry, entity, pitchUp, yawRight) ? 1 : 0;
}

int fire(void* opaque, SupersonicEntity token, float scale) {
    entt::registry* registry = nullptr;
    entt::entity entity = entt::null;
    if (!targetOf(opaque, token, registry, entity)) return 0;
    return PlayerAimSystem::Fire(*registry, entity, scale) ? 1 : 0;   // a scale that is not finite is Fire's to refuse
}

int direction(void* opaque, SupersonicEntity token, float outDirection[3]) {
    entt::registry* registry = nullptr;
    entt::entity entity = entt::null;
    if (outDirection == nullptr || !targetOf(opaque, token, registry, entity)) return 0;
    glm::vec3 out(0.0f);
    if (!PlayerAimSystem::Direction(*registry, entity, out)) return 0;
    write(outDirection, out);
    return 1;
}

int spread(void* opaque, SupersonicEntity token, float halfAngle, float outDirection[3]) {
    entt::registry* registry = nullptr;
    entt::entity entity = entt::null;
    // Refused before anything is drawn: a refusal leaves the stream where it was.
    if (outDirection == nullptr || !std::isfinite(halfAngle) || !targetOf(opaque, token, registry, entity)) return 0;
    glm::vec3 out(0.0f);
    if (!PlayerAimSystem::Spread(*registry, entity, halfAngle, out)) return 0;
    write(outDirection, out);
    return 1;
}

} // namespace

SupersonicScriptAim Make(entt::registry& registry) {
    return SupersonicScriptAim{&registry, &angles, &look, &kick, &fire, &direction, &spread};
}

} // namespace ScriptAimBlock

} // namespace Supersonic
