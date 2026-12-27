// THE 3D CAMERA RIG (HU18, core/CameraRig3D.hpp, core/CameraRig3DSystem.hpp): the maths, the scene, the tick, the blends, the push-in and the picture. No window and no
// device.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/Application.hpp"
#include "core/CameraFollow.hpp"
#include "core/CameraPresentation.hpp"
#include "core/CameraRig3D.hpp"
#include "core/CameraRig3DSystem.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/Input.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/LaunchOptions.hpp"
#include "core/PathFollowerSystem.hpp"
#include "core/PlayerAim.hpp"
#include "core/SaveGame.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SceneSwitch.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/SplineComponents.hpp"
#include "core/StateHash.hpp"
#include "core/TimeControl.hpp"
#include "core/TransformSystem.hpp"
#include "core/ViewportInfo.hpp"
#include "editor/CameraRig3DInspector.hpp"
#include "editor/EditHistory.hpp"

#include "imgui.h"
#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;
namespace cr = Supersonic::CameraRig3D;
namespace sg = Supersonic::SaveGame;
namespace fs = std::filesystem;

namespace {

uint32_t bits(float value) {
    uint32_t out = 0;
    std::memcpy(&out, &value, sizeof out);
    return out;
}

bool sameBits(const glm::vec3& a, const glm::vec3& b) { return bits(a.x) == bits(b.x) && bits(a.y) == bits(b.y) && bits(a.z) == bits(b.z); }

float gap(const glm::vec3& a, const glm::vec3& b) { return glm::length(a - b); }

entt::entity byTag(entt::registry& registry, const std::string& tag) {
    for (const entt::entity entity : registry.view<TagComponent>()) {
        if (registry.get<TagComponent>(entity).tag == tag) return entity;
    }
    return entt::null;
}

entt::entity makeEntity(entt::registry& registry, const std::string& tag, const glm::vec3& position = glm::vec3(0.0f)) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, tag);
    registry.emplace<TransformComponent>(entity).position = position;
    EntityIds::AssignIfInUse(registry, entity);
    return entity;
}

EntityRef ref(entt::registry& registry, entt::entity entity) { return EntityRef{EntityIds::Of(registry, entity)}; }

std::string with(std::string text, const std::string& from, const std::string& to) {
    const size_t at = text.find(from);
    CHECK_MSG(at != std::string::npos, "no " + from);
    if (at != std::string::npos) text.replace(at, from.size(), to);
    return text;
}

// ---- the maths --------------------------------------------------------------------------------------------------------------------

void testTheMathsIsTheCameras() {
    // The camera's own formula (libm) and this one (DetMath) agree to a rounding, and this one is PlayerAim's to the bit.
    for (const float yaw : {-90.0f, 0.0f, 37.5f, 123.25f, 179.0f, -179.0f, 720.0f}) {
        for (const float pitch : {-80.0f, -25.0f, 0.0f, 10.0f, 89.0f}) {
            const glm::vec3 mine = cr::Forward(yaw, pitch);
            CameraComponent camera;
            camera.yaw = yaw;
            camera.pitch = pitch;
            camera.updateCameraVectors();
            CHECK_MSG(gap(mine, camera.front) < 2e-6f, std::to_string(yaw) + " " + std::to_string(pitch));
            CHECK(sameBits(mine, PlayerAim::Forward(glm::radians(yaw), glm::radians(pitch))));
            CameraComponent det = camera;
            cr::SetBasis(det);
            CHECK(sameBits(det.front, mine));
            CHECK(std::fabs(glm::dot(det.front, det.right)) < 1e-6f && std::fabs(glm::dot(det.front, det.up)) < 1e-6f && std::fabs(glm::dot(det.right, det.up)) < 1e-6f);
            CHECK(std::fabs(glm::length(det.right) - 1.0f) < 1e-6f && std::fabs(glm::length(det.up) - 1.0f) < 1e-6f);
            CHECK(gap(det.right, camera.right) < 2e-6f && gap(det.up, camera.up) < 2e-6f);
        }
    }
    CHECK(gap(cr::Forward(-90.0f, 0.0f), {0.0f, 0.0f, -1.0f}) < 1e-6f);
    CHECK(gap(cr::Forward(0.0f, 0.0f), {1.0f, 0.0f, 0.0f}) < 1e-6f);
    // Straight down or up the basis keeps the yaw's right: nothing turns when the last fraction of a degree goes.
    for (const float yaw : {0.0f, 37.5f, 123.0f, -90.0f}) {
        for (const float pole : {-90.0f, 90.0f}) {
            CameraComponent at;
            at.yaw = yaw;
            at.pitch = pole;
            CameraComponent near = at;
            near.pitch = pole > 0.0f ? 89.999f : -89.999f;
            cr::SetBasis(at);
            cr::SetBasis(near);
            CHECK_MSG(gap(at.right, near.right) < 1e-3f && gap(at.up, near.up) < 1e-3f, std::to_string(yaw) + " " + std::to_string(pole));
        }
    }
}

void testLookingAt() {
    float yaw = 1.0f, pitch = 2.0f;
    CHECK(cr::LookAngles({0, 0, 0}, {0, 0, -5}, yaw, pitch));
    CHECK(std::fabs(yaw + 90.0f) < 1e-4f && std::fabs(pitch) < 1e-4f);
    CHECK(cr::LookAngles({1, 2, 3}, {6, 2, 3}, yaw, pitch));
    CHECK(std::fabs(yaw) < 1e-4f && std::fabs(pitch) < 1e-4f);
    CHECK(cr::LookAngles({0, 0, 0}, {0, 3, -3}, yaw, pitch));
    CHECK(std::fabs(pitch - 45.0f) < 1e-4f);
    const glm::vec3 from(-3.0f, 4.0f, 7.0f), to(2.0f, -1.0f, -2.0f);
    CHECK(cr::LookAngles(from, to, yaw, pitch));
    CHECK(gap(cr::Forward(yaw, pitch), glm::normalize(to - from)) < 1e-5f);
    yaw = 11.0f;
    pitch = 12.0f;
    CHECK(!cr::LookAngles(from, from, yaw, pitch));
    CHECK(!cr::LookAngles(from, {std::numeric_limits<float>::quiet_NaN(), 0, 0}, yaw, pitch));
    CHECK(yaw == 11.0f && pitch == 12.0f);   // untouched
}

void testBlendingPoses() {
    CHECK(cr::ShortestDegrees(170.0f, -170.0f) == 20.0f);
    CHECK(cr::ShortestDegrees(-170.0f, 170.0f) == -20.0f);
    CHECK(cr::ShortestDegrees(10.0f, 30.0f) == 20.0f);
    CHECK(cr::ShortestDegrees(30.0f, 10.0f) == -20.0f);
    CHECK(cr::ShortestDegrees(0.0f, 730.0f) == 10.0f);

    CameraRigPose from, to;
    from.position = {1, 2, 3};
    to.position = {5, -2, 3};
    from.yaw = 170.0f;
    to.yaw = -170.0f;
    from.pitch = -10.0f;
    to.pitch = 30.0f;
    from.fov = 40.0f;
    to.fov = 80.0f;
    from.orthoHeight = 4.0f;
    to.orthoHeight = 12.0f;
    const CameraRigPose half = cr::Blend(from, to, 0.5f);
    CHECK(gap(half.position, {3, 0, 3}) < 1e-6f);
    CHECK_MSG(std::fabs(half.yaw - 180.0f) < 1e-4f, std::to_string(half.yaw));   // through 180, not through 0 as a straight lerp would
    CHECK(std::fabs(half.pitch - 10.0f) < 1e-4f && std::fabs(half.fov - 60.0f) < 1e-4f && std::fabs(half.orthoHeight - 8.0f) < 1e-4f);
    CHECK(std::fabs((from.yaw + (to.yaw - from.yaw) * 0.5f) - 0.0f) < 1e-4f);   // CONTROL: the straight way is through 0
    const CameraRigPose start = cr::Blend(from, to, 0.0f);
    const CameraRigPose end = cr::Blend(from, to, 1.0f);
    CHECK(sameBits(start.position, from.position) && bits(start.yaw) == bits(from.yaw) && bits(start.fov) == bits(from.fov));
    CHECK(sameBits(end.position, to.position) && bits(end.yaw) == bits(to.yaw) && bits(end.fov) == bits(to.fov));

    CHECK(cr::BlendWeight(0, 30, 15) == 0.0f);
    CHECK(cr::BlendWeight(30, 30, 15) == 1.0f);
    CHECK(cr::BlendWeight(99, 30, 15) == 1.0f);
    CHECK(cr::BlendWeight(0, 0, 15) == 1.0f);
    CHECK(std::fabs(cr::BlendWeight(15, 30, 15) - 0.5f) < 1e-6f);
    CHECK(cr::BlendWeight(7, 30, 15) < 7.0f / 30.0f);   // an ease-in-out is behind a straight line early on
    CHECK(std::fabs(cr::BlendWeight(7, 30, 0) - 7.0f / 30.0f) < 1e-6f);   // linear
}

void testTheEdgeAndTheBounds() {
    const glm::vec2 size(800.0f, 600.0f);
    CHECK(cr::EdgePan({400, 300}, size, 8.0f) == glm::vec2(0, 0));
    CHECK(cr::EdgePan({2, 300}, size, 8.0f) == glm::vec2(-1, 0));
    CHECK(cr::EdgePan({799, 300}, size, 8.0f) == glm::vec2(1, 0));
    CHECK(cr::EdgePan({400, 3}, size, 8.0f) == glm::vec2(0, 1));    // the top of the screen is forward
    CHECK(cr::EdgePan({400, 598}, size, 8.0f) == glm::vec2(0, -1));
    CHECK(cr::EdgePan({1, 1}, size, 8.0f) == glm::vec2(-1, 1));
    CHECK(cr::EdgePan({-1, 300}, size, 8.0f) == glm::vec2(0, 0));   // outside the view
    CHECK(cr::EdgePan({400, 601}, size, 8.0f) == glm::vec2(0, 0));
    CHECK(cr::EdgePan({2, 300}, size, 0.0f) == glm::vec2(0, 0));
    CHECK(cr::EdgePan({2, 300}, {0.0f, 0.0f}, 8.0f) == glm::vec2(0, 0));

    CHECK(cr::ClampFocus({100, 5, -100}, {-10, -20}, {10, 20}) == glm::vec3(10, 5, -20));
    CHECK(cr::ClampFocus({1, 5, 2}, {-10, -20}, {10, 20}) == glm::vec3(1, 5, 2));
    CHECK(cr::ClampFocus({100, 0, 100}, {10, -20}, {-10, 20}) == glm::vec3(100, 0, 20));   // a backwards pair holds nothing on that axis
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(cr::ClampFocus({100, 0, 3}, {nan, -20}, {10, 20}) == glm::vec3(100, 0, 3));
}

// ---- the scene --------------------------------------------------------------------------------------------------------------------

// A rig with every authored field away from its default, and runtime state that must not be written.
CameraRig3DComponent fullRig() {
    CameraRig3DComponent rig;
    rig.mode = CameraRigMode::Rail;
    rig.priority = -7;
    rig.blendTicks = 17;
    rig.blendEase = 22;
    rig.offset = {0.5f, 1.0f / 3.0f, -2.0f};
    rig.lookOffset = {0.25f, 1.5f, 0.125f};
    rig.followYaw = true;
    rig.damping = 0.4f;
    rig.fov = 62.5f;
    rig.yaw = 33.0f;
    rig.pitch = -48.0f;
    rig.distance = 13.0f;
    rig.minDistance = 3.0f;
    rig.maxDistance = 90.0f;
    rig.minPitch = -70.0f;
    rig.maxPitch = 20.0f;
    rig.readsInput = false;
    rig.turnSpeed = 45.0f;
    rig.mouseSensitivity = 0.75f;
    rig.zoomStep = 2.5f;
    rig.panSpeed = 30.0f;
    rig.edgePan = false;
    rig.edgeMargin = 12.0f;
    rig.useBounds = true;
    rig.boundsMin = {-3.0f, -4.0f};
    rig.boundsMax = {5.0f, 6.0f};
    rig.confinePointer = true;
    rig.railSpeed = -2.5f;
    rig.railTracksTarget = false;
    rig.collision = true;
    rig.collisionRadius = 0.5f;
    rig.recoverTime = 0.75f;
    rig.collisionMask = 0x0000000Au;
    rig.shakeMaxOffset = 0.6f;
    rig.traumaDecay = 2.5f;
    rig.shakeFrequency = 9.0f;
    rig.shakeSeed = 4000000000u;
    rig.shakeAffectsPicking = true;
    rig.state.live = true;
    rig.state.initialised = true;
    rig.state.trauma = 0.5f;
    rig.state.blendTick = 3;
    rig.state.pivot = {9, 9, 9};
    return rig;
}

void checkAuthored(const CameraRig3DComponent& a, const CameraRig3DComponent& b) {
    CHECK(a.mode == b.mode && a.priority == b.priority && a.blendTicks == b.blendTicks && a.blendEase == b.blendEase);
    CHECK(sameBits(a.offset, b.offset) && sameBits(a.lookOffset, b.lookOffset) && a.followYaw == b.followYaw);
    CHECK(bits(a.damping) == bits(b.damping) && bits(a.fov) == bits(b.fov) && bits(a.yaw) == bits(b.yaw) && bits(a.pitch) == bits(b.pitch));
    CHECK(bits(a.distance) == bits(b.distance) && bits(a.minDistance) == bits(b.minDistance) && bits(a.maxDistance) == bits(b.maxDistance));
    CHECK(bits(a.minPitch) == bits(b.minPitch) && bits(a.maxPitch) == bits(b.maxPitch));
    CHECK(a.readsInput == b.readsInput && bits(a.turnSpeed) == bits(b.turnSpeed) && bits(a.mouseSensitivity) == bits(b.mouseSensitivity));
    CHECK(bits(a.zoomStep) == bits(b.zoomStep) && bits(a.panSpeed) == bits(b.panSpeed) && a.edgePan == b.edgePan && bits(a.edgeMargin) == bits(b.edgeMargin));
    CHECK(a.useBounds == b.useBounds && a.boundsMin == b.boundsMin && a.boundsMax == b.boundsMax && a.confinePointer == b.confinePointer);
    CHECK(bits(a.railSpeed) == bits(b.railSpeed) && a.railTracksTarget == b.railTracksTarget);
    CHECK(a.collision == b.collision && bits(a.collisionRadius) == bits(b.collisionRadius) && bits(a.recoverTime) == bits(b.recoverTime) && a.collisionMask == b.collisionMask);
    CHECK(bits(a.shakeMaxOffset) == bits(b.shakeMaxOffset) && bits(a.traumaDecay) == bits(b.traumaDecay) && bits(a.shakeFrequency) == bits(b.shakeFrequency));
    CHECK(a.shakeSeed == b.shakeSeed && a.shakeAffectsPicking == b.shakeAffectsPicking);
}

void makeRigScene(entt::registry& registry) {
    EntityIds::Attach(registry);
    const entt::entity camera = makeEntity(registry, "Camera");
    registry.emplace<CameraComponent>(camera).isPrimary = true;
    const entt::entity hero = makeEntity(registry, "Hero", {1, 2, 3});
    const entt::entity rail = makeEntity(registry, "Rail");
    registry.emplace<SplineComponent>(rail).points = {{0, 1, 0}, {4, 1, 0}};
    const entt::entity rig = makeEntity(registry, "Rig");
    auto& component = registry.emplace<CameraRig3DComponent>(rig, fullRig());
    component.camera = ref(registry, camera);
    component.target = ref(registry, hero);
    component.rail = ref(registry, rail);
}

void testTheSceneKeepsARig() {
    entt::registry registry;
    makeRigScene(registry);
    const std::string text = SceneSerializer::SerializeSnapshot(registry);
    entt::registry back;
    EntityIds::Attach(back);
    const SerializationResult loaded = SceneSerializer::DeserializeFromString(back, text);
    CHECK_MSG(loaded.ok, loaded.message);
    const entt::entity rig = byTag(back, "Rig");
    CHECK(rig != entt::null);
    if (rig == entt::null) return;
    const auto* read = back.try_get<CameraRig3DComponent>(rig);
    CHECK(read != nullptr);
    if (read == nullptr) return;
    const CameraRig3DComponent& sent = registry.get<CameraRig3DComponent>(byTag(registry, "Rig"));
    checkAuthored(*read, sent);
    CHECK(read->camera.Resolve(back) == byTag(back, "Camera"));
    CHECK(read->target.Resolve(back) == byTag(back, "Hero"));
    CHECK(read->rail.Resolve(back) == byTag(back, "Rail"));
    CHECK(!read->state.live && !read->state.initialised && read->state.trauma == 0.0f && read->state.blendTick == 0u);   // the runtime half starts from nothing
    CHECK(text.find("\"Trauma\"") == std::string::npos);

    // A default rig writes its mode and no field, and a world without one writes none of the words.
    entt::registry plain;
    EntityIds::Attach(plain);
    plain.emplace<CameraRig3DComponent>(makeEntity(plain, "Plain"));
    const std::string defaults = SceneSerializer::SerializeSnapshot(plain);
    CHECK(defaults.find("\"CameraRig3D\"") != std::string::npos && defaults.find("\"Mode\": \"follow\"") != std::string::npos);
    CHECK(defaults.find("\"Priority\"") == std::string::npos && defaults.find("\"Offset\"") == std::string::npos && defaults.find("\"Target\"") == std::string::npos);
    entt::registry empty;
    EntityIds::Attach(empty);
    makeEntity(empty, "Nothing");
    CHECK(SceneSerializer::SerializeSnapshot(empty).find("CameraRig3D") == std::string::npos);

    // Every mode has its own word.
    std::vector<std::string> words;
    for (uint8_t i = 0; i < kCameraRigModes; ++i) {
        entt::registry one;
        EntityIds::Attach(one);
        one.emplace<CameraRig3DComponent>(makeEntity(one, "One")).mode = static_cast<CameraRigMode>(i);
        const std::string written = SceneSerializer::SerializeSnapshot(one);
        entt::registry again;
        EntityIds::Attach(again);
        CHECK(SceneSerializer::DeserializeFromString(again, written).ok);
        const entt::entity entity = byTag(again, "One");
        CHECK(entity != entt::null && again.get<CameraRig3DComponent>(entity).mode == static_cast<CameraRigMode>(i));
        const size_t at = written.find("\"Mode\": ");
        words.push_back(written.substr(at, written.find('\n', at) - at));
    }
    for (size_t i = 0; i < words.size(); ++i) {
        for (size_t j = i + 1; j < words.size(); ++j) CHECK_MSG(words[i] != words[j], words[i]);
    }
}

void testAFileIsNotTrusted() {
    entt::registry registry;
    makeRigScene(registry);
    std::string text = SceneSerializer::SerializeSnapshot(registry);
    text = with(text, "\"rail\"", "\"drone\"");
    text = with(text, "\"BlendTicks\": 17", "\"BlendTicks\": -5");
    text = with(text, "\"BlendEase\": 22", "\"BlendEase\": 400");
    text = with(text, "\"Damping\": ", "\"Damping\": -1e300, \"Unused\": ");
    text = with(text, "\"Fov\": 62.5", "\"Fov\": \"wide\"");
    text = with(text, "\"Offset\": [", "\"Offset\": [1, 2], \"Unused2\": [");
    text = with(text, "\"Distance\": 13", "\"Distance\": 1e301");
    text = with(text, "\"CollisionRadius\": 0.5", "\"CollisionRadius\": 0");
    text = with(text, "\"ShakeFrequency\": 9", "\"ShakeFrequency\": -3");
    entt::registry back;
    EntityIds::Attach(back);
    const SerializationResult loaded = SceneSerializer::DeserializeFromString(back, text);
    CHECK_MSG(loaded.ok, loaded.message);
    const entt::entity rig = byTag(back, "Rig");
    CHECK(rig != entt::null);
    if (rig == entt::null) return;
    const CameraRig3DComponent& read = back.get<CameraRig3DComponent>(rig);
    const CameraRig3DComponent d;
    CHECK(read.mode == d.mode);                            // a word nobody knows
    CHECK(read.blendTicks == d.blendTicks);                // a negative count
    CHECK(read.blendEase == d.blendEase);                  // past the table
    CHECK(read.damping == d.damping && read.fov == d.fov && sameBits(read.offset, d.offset));
    CHECK(read.distance == d.distance && read.collisionRadius == d.collisionRadius && read.shakeFrequency == d.shakeFrequency);
    CHECK(read.priority == -7 && read.followYaw);          // and what was fine is kept
}

void testSceneSwitchSeesTheReferences() {
    entt::registry registry;
    makeRigScene(registry);
    const entt::entity rig = byTag(registry, "Rig");
    std::vector<EntityIds::Id> seen;
    SceneSwitch::ForEachReference(registry, rig, [&seen](EntityRef& reference) { seen.push_back(reference.id); });
    CHECK(seen.size() == 3u);
    for (const char* tag : {"Camera", "Hero", "Rail"}) {
        bool found = false;
        for (const EntityIds::Id id : seen) found = found || id == EntityIds::Of(registry, byTag(registry, tag));
        CHECK_MSG(found, tag);
    }
    seen.clear();
    SceneSwitch::ForEachReference(registry, byTag(registry, "Hero"), [&seen](EntityRef& reference) { seen.push_back(reference.id); });
    CHECK(seen.empty());   // CONTROL: an entity with no reference has none
}

void testTheHashSeesARig() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity camera = makeEntity(registry, "Camera");
    registry.emplace<CameraComponent>(camera);
    const uint64_t without = StateHash::Compute(registry);
    const entt::entity rig = makeEntity(registry, "Rig");
    const uint64_t noComponent = StateHash::Compute(registry);
    auto& component = registry.emplace<CameraRig3DComponent>(rig);
    const uint64_t atRest = StateHash::Compute(registry);
    CHECK(atRest != noComponent && without != noComponent);

    const auto differs = [&](void (*change)(CameraRig3DComponent&)) {
        const CameraRig3DComponent kept = component;
        change(component);
        const uint64_t changed = StateHash::Compute(registry);
        component = kept;
        return changed != atRest;
    };
    CHECK(differs([](CameraRig3DComponent& c) { c.state.live = true; }));
    CHECK(differs([](CameraRig3DComponent& c) { c.state.blendTick = 1; }));
    CHECK(differs([](CameraRig3DComponent& c) { c.state.blendFrom.yaw += 0.001f; }));
    CHECK(differs([](CameraRig3DComponent& c) { c.state.pose.position.x += 0.001f; }));
    CHECK(differs([](CameraRig3DComponent& c) { c.state.pivot.y += 0.001f; }));
    CHECK(differs([](CameraRig3DComponent& c) { c.state.pivotVelocity.z += 0.001f; }));
    CHECK(differs([](CameraRig3DComponent& c) { c.state.yaw += 0.001f; }));
    CHECK(differs([](CameraRig3DComponent& c) { c.state.distance += 0.001f; }));
    CHECK(differs([](CameraRig3DComponent& c) { c.state.boom -= 0.001f; }));
    CHECK(differs([](CameraRig3DComponent& c) { c.state.railDistance += 0.001f; }));
    CHECK(differs([](CameraRig3DComponent& c) { c.state.trauma += 0.001f; }));
    CHECK(differs([](CameraRig3DComponent& c) { c.priority += 1; }));
    CHECK(differs([](CameraRig3DComponent& c) { c.mode = CameraRigMode::Orbit; }));
    CHECK(differs([](CameraRig3DComponent& c) { c.target.id = 1234; }));
    CHECK(!differs([](CameraRig3DComponent&) {}));   // CONTROL: the same rig is the same number

    const uint64_t before = StateHash::Compute(registry);
    registry.emplace<RiggedCameraComponent>(camera).fov = 50.0f;
    const uint64_t rigged = StateHash::Compute(registry);
    CHECK(rigged != before);
    registry.get<RiggedCameraComponent>(camera).fov = 51.0f;
    const uint64_t wider = StateHash::Compute(registry);
    CHECK(wider != rigged);
    registry.get<RiggedCameraComponent>(camera).aimAngles = true;
    CHECK(StateHash::Compute(registry) != wider);
}


// ---- the tick: follow, takeovers and blends ----------------------------------------------------------------------------------------

constexpr float kTick = 1.0f / 60.0f;

// A camera (the primary) and a hero, ids in use; no rig yet.
struct World {
    entt::registry registry;
    entt::entity camera{entt::null};
    entt::entity hero{entt::null};
    World() {
        EntityIds::Attach(registry);
        camera = makeEntity(registry, "Camera", {0, 50, 0});
        auto& c = registry.emplace<CameraComponent>(camera);
        c.isPrimary = true;
        c.position = {0, 50, 0};
        c.fov = 55.0f;
        c.updateCameraVectors();
        hero = makeEntity(registry, "Hero");
    }
    CameraComponent& cam() { return registry.get<CameraComponent>(camera); }
    TransformComponent& heroTransform() { return registry.get<TransformComponent>(hero); }
    // A rig on an entity of its own that looks at the hero.
    entt::entity rig(const std::string& tag, int32_t priority = 0) {
        const entt::entity entity = makeEntity(registry, tag);
        auto& component = registry.emplace<CameraRig3DComponent>(entity);
        component.target = ref(registry, hero);
        component.priority = priority;
        component.damping = 0.0f;
        component.collision = false;
        return entity;
    }
    CameraRig3DComponent& get(entt::entity rig) { return registry.get<CameraRig3DComponent>(rig); }
    // A tick as the driver runs one: the interpolated pose goes back, the rigs step, the tick's pose is taken.
    void tick(float alpha = -1.0f) {
        InterpolationSystem::BeginTick(registry);
        CameraRig3DSystem::Update(registry, kTick);
        InterpolationSystem::EndTick(registry);
        if (alpha >= 0.0f) InterpolationSystem::Apply(registry, alpha);
    }
};

void testFollowTracksATarget() {
    World w;
    const entt::entity rig = w.rig("Rig");
    w.heroTransform().position = {1, 2, 3};
    w.tick();
    // The pivot is one above the hero and the camera two above and six behind it.
    CHECK(gap(w.cam().position, {1, 5, 9}) < 1e-5f);
    CHECK(std::fabs(w.cam().yaw + 90.0f) < 1e-4f);
    CHECK(std::fabs(w.cam().pitch - glm::degrees(std::atan2(-2.0f, 6.0f))) < 1e-4f);
    CHECK(sameBits(w.cam().front, cr::Forward(w.cam().yaw, w.cam().pitch)));
    CHECK(w.cam().fov == 55.0f);   // fov 0 leaves the camera's own
    CHECK(w.registry.all_of<RiggedCameraComponent>(w.camera) && w.registry.get<RiggedCameraComponent>(w.camera).fov == 55.0f);
    CHECK(w.registry.all_of<InterpolatedCameraComponent>(w.camera));
    CHECK(sameBits(w.registry.get<TransformComponent>(w.camera).position, w.cam().position));   // a root camera's transform follows
    CHECK(w.get(rig).state.live);

    w.heroTransform().position = {11, 2, 3};
    w.tick();
    CHECK_MSG(gap(w.cam().position, {11, 5, 9}) < 1e-5f, "with no damping it is there at once");
    CHECK(CameraRig3DSystem::LiveRig(w.registry, w.camera) == rig);
    CHECK(CameraRig3DSystem::CameraOf(w.registry, rig) == w.camera);

    // With damping it lags, and gets there.
    w.get(rig).damping = 0.2f;
    w.heroTransform().position = {31, 2, 3};
    w.tick();
    CHECK(w.cam().position.x > 11.0f && w.cam().position.x < 30.0f);
    for (int i = 0; i < 600; ++i) w.tick();
    CHECK(gap(w.cam().position, {31, 5, 9}) < 1e-3f);

    // An fov of the rig's own is written; a rig without one gives the authored fov back.
    w.get(rig).fov = 80.0f;
    w.tick();
    CHECK(w.cam().fov == 80.0f);
    w.get(rig).fov = 0.0f;
    w.tick();
    CHECK(w.cam().fov == 55.0f);
}

void testFollowYawTurnsTheOffset() {
    World w;
    const entt::entity rig = w.rig("Rig");
    w.get(rig).followYaw = true;
    w.heroTransform().rotation = {0.0f, glm::radians(-90.0f), 0.0f};   // its +Z (forward) is now -X
    w.tick();
    CHECK_MSG(gap(w.cam().position, {6, 3, 0}) < 1e-4f, "behind a hero facing -X is +X");
    w.get(rig).followYaw = false;
    w.tick();
    CHECK_MSG(gap(w.cam().position, {0, 3, 6}) < 1e-5f, "CONTROL: the world's offset ignores the turn");
}

// A unit a path follower turns along its travel (HU8) faces the way a followYaw rig and a first-person rig read it: the rig is behind it, and the eye looks ahead.
void testTheRigReadsAFollowersFacing() {
    for (const CameraRigMode mode : {CameraRigMode::Follow, CameraRigMode::FirstPerson}) {
        World w;
        const entt::entity rail = makeEntity(w.registry, "Rail");
        auto& spline = w.registry.emplace<SplineComponent>(rail);
        spline.type = SplineType::Polyline;
        spline.points = {{0, 0, 0}, {40, 0, 0}};
        auto& follower = w.registry.emplace<PathFollowerComponent>(w.hero);
        follower.spline = ref(w.registry, rail);
        follower.speed = 6.0f;
        follower.facing = PathFacing::Yaw;
        const entt::entity rig = w.rig("Rig");
        w.get(rig).mode = mode;
        w.get(rig).followYaw = true;
        for (int i = 0; i < 60; ++i) {
            PathFollowerSystem::Update(w.registry, kTick);
            w.tick();
        }
        CHECK_MSG(w.cam().front.x > 0.9f, std::to_string(static_cast<int>(mode)) + " " + std::to_string(w.cam().front.x));
        if (mode == CameraRigMode::Follow) CHECK_MSG(w.cam().position.x < w.heroTransform().position.x - 5.0f, std::to_string(w.cam().position.x));
    }
}

void testAnUnreadableTargetHolds() {
    World w;
    const entt::entity rig = w.rig("Rig");
    w.tick();
    const glm::vec3 kept = w.cam().position;
    w.heroTransform().position = {std::numeric_limits<float>::quiet_NaN(), 0, 0};
    w.tick();
    CHECK(sameBits(w.cam().position, kept));
    w.registry.destroy(w.hero);
    w.tick();
    CHECK(sameBits(w.cam().position, kept));
    // A rig that never saw its target does not take the camera at all.
    World v;
    const entt::entity lost = v.rig("Lost");
    v.get(lost).target.id = 999;
    v.tick();
    CHECK(v.cam().position == glm::vec3(0, 50, 0));
    CHECK(!v.get(lost).state.live && !v.registry.all_of<RiggedCameraComponent>(v.camera));
    (void)rig;
}

void testTheWinnerAndTheBlend() {
    World w;
    const entt::entity a = w.rig("A", 0);
    const entt::entity b = w.rig("B", -1);
    w.get(b).offset = {0, 10, 0.001f};
    w.get(b).lookOffset = {0, 0, 0};
    w.get(b).blendTicks = 4;
    w.get(b).blendEase = 0;   // linear
    w.tick();
    CHECK_MSG(gap(w.cam().position, {0, 3, 6}) < 1e-5f, "the first rig is cut to, not blended to");
    CHECK(w.get(a).state.live && !w.get(b).state.live);

    w.get(b).priority = 5;
    const glm::vec3 from = w.cam().position;
    const glm::vec3 to(0.0f, 10.0f, 0.001f);
    float last = 0.0f;
    for (int i = 1; i <= 4; ++i) {
        w.tick();
        const float along = glm::length(w.cam().position - from) / glm::length(to - from);
        CHECK_MSG(std::fabs(along - static_cast<float>(i) / 4.0f) < 1e-4f, "tick " + std::to_string(i) + ": " + std::to_string(along));
        CHECK(along > last);
        last = along;
    }
    CHECK(gap(w.cam().position, to) < 1e-5f);
    CHECK(w.get(b).state.live && !w.get(a).state.live);

    // Back again, half way, then b wins again: the blend starts from where the camera is.
    w.get(a).priority = 9;
    w.get(a).blendTicks = 4;
    w.get(a).blendEase = 0;
    w.tick();
    w.tick();
    const glm::vec3 half = w.cam().position;
    CHECK(gap(half, (to + from) * 0.5f) < 1e-3f);
    w.get(a).priority = -9;
    w.tick();
    CHECK(gap(w.cam().position, half + (to - half) * 0.25f) < 1e-3f);

    // blendTicks 0 is a cut.
    for (int i = 0; i < 6; ++i) w.tick();
    w.get(a).blendTicks = 0;
    w.get(a).priority = 9;
    w.tick();
    CHECK_MSG(gap(w.cam().position, from) < 1e-5f, "a cut");
    const auto* cut = w.registry.try_get<InterpolatedCameraComponent>(w.camera);
    CHECK(cut != nullptr && sameBits(cut->previous.position, cut->current.position));
}

void testTiesInactiveAndDestroyedRigs() {
    World w;
    const entt::entity low = w.rig("Low", 1);
    const entt::entity high = w.rig("High", 1);
    w.get(high).offset = {0, 0, 9};
    w.tick();
    CHECK_MSG(w.get(low).state.live && !w.get(high).state.live, "a tie goes to the lower stable id");
    w.get(high).priority = 2;
    w.get(high).blendTicks = 2;
    w.tick();
    w.tick();
    CHECK(w.get(high).state.live);
    Activation::SetActive(w.registry, high, false);
    const glm::vec3 atHigh = w.cam().position;
    w.tick();
    CHECK_MSG(w.get(low).state.live, "an inactive rig is not in the running");
    CHECK_MSG(glm::length(w.cam().position - atHigh) > 1e-4f && gap(w.cam().position, {0, 3, 6}) > 1e-4f, "and the one that takes over blends from where the camera is");
    Activation::SetActive(w.registry, high, true);
    for (int i = 0; i < 40; ++i) w.tick();
    CHECK(w.get(high).state.live);
    const glm::vec3 before = w.cam().position;
    w.registry.destroy(high);
    w.get(low).blendTicks = 10;
    w.tick();
    CHECK_MSG(glm::length(w.cam().position - before) < glm::length(glm::vec3(0, 3, 6) - before) * 0.5f, "a destroyed winner is blended from, not jumped over");
}

void testTraumaGoesWithTheCamera() {
    World w;
    const entt::entity a = w.rig("A", 0);
    const entt::entity b = w.rig("B", -1);
    CHECK_MSG(CameraRig3DSystem::AddTrauma(w.registry, w.camera, 0.5f), "before the first tick: the rig that will win");
    CHECK(w.get(a).state.trauma == 0.5f && w.get(b).state.trauma == 0.0f);
    w.tick();
    CHECK(std::fabs(w.get(a).state.trauma - (0.5f - 1.5f * kTick)) < 1e-6f);
    w.get(b).priority = 5;
    w.tick();
    CHECK(w.get(a).state.trauma == 0.0f);
    CHECK_MSG(std::fabs(w.get(b).state.trauma - (0.5f - 3.0f * kTick)) < 1e-6f, std::to_string(w.get(b).state.trauma));
    CHECK(CameraRig3DSystem::AddTrauma(w.registry, w.camera, 5.0f));
    CHECK(w.get(b).state.trauma == 1.0f);   // held to one, as S16's
    CHECK(!CameraRig3DSystem::AddTrauma(w.registry, w.hero, 0.5f));
}

// A rig that has stopped driving must not shake the picture for ever: with no target to pose from its trauma still fades, and switched off with nothing to take over it
// lets go of the camera.
void testAShakeEnds() {
    World w;
    const entt::entity rig = w.rig("Rig");
    w.tick();
    CHECK(CameraRig3DSystem::AddTrauma(w.registry, w.camera, 1.0f));
    w.registry.destroy(w.hero);
    const glm::vec3 kept = w.cam().position;
    w.tick();
    CHECK(std::fabs(w.get(rig).state.trauma - (1.0f - 1.5f * kTick)) < 1e-6f);
    for (int i = 0; i < 90; ++i) w.tick();
    CHECK(w.get(rig).state.trauma == 0.0f);
    CHECK_MSG(sameBits(w.cam().position, kept) && w.get(rig).state.live, "CONTROL: the camera stays where it was, still the rig's");

    World v;
    const entt::entity off = v.rig("Rig");
    v.tick();
    CHECK(CameraRig3DSystem::AddTrauma(v.registry, v.camera, 1.0f));
    const glm::vec3 at = v.cam().position;
    Activation::SetActive(v.registry, off, false);
    v.tick();
    CHECK_MSG(!v.get(off).state.live && v.get(off).state.trauma == 0.0f, "a switched-off rig with no successor lets go");
    CHECK(CameraRig3DSystem::LiveRig(v.registry, v.camera) == entt::null);
    CHECK(sameBits(v.cam().position, at));
    Activation::SetActive(v.registry, off, true);
    v.tick();
    CHECK_MSG(v.get(off).state.live && gap(v.cam().position, at) < 1e-5f, "and takes over again from where the camera is");

    // A higher rig that cannot pose blocks the live one; its shake still ends, and a new one ends too.
    World b;
    const entt::entity old = b.rig("Old");
    b.tick();
    CHECK(CameraRig3DSystem::AddTrauma(b.registry, b.camera, 1.0f));
    const entt::entity broken = b.rig("Broken", 5);
    b.get(broken).target = EntityRef{999999};
    b.tick();
    CHECK_MSG(b.get(old).state.live && !b.get(broken).state.live, "CONTROL: the blocked takeover");
    for (int i = 0; i < 90; ++i) b.tick();
    CHECK_MSG(b.get(old).state.trauma == 0.0f, std::to_string(b.get(old).state.trauma));
    CHECK(CameraRig3DSystem::AddTrauma(b.registry, b.camera, 0.5f));
    for (int i = 0; i < 90; ++i) b.tick();
    CHECK(b.get(old).state.trauma == 0.0f && b.get(broken).state.trauma == 0.0f);

    // A strategy rig that had asked for the pointer to stay in the window gives it back as it lets go.
    Input::SetCursorMode(CursorMode::Normal);
    World c;
    const entt::entity strategy = c.rig("Rig");
    c.get(strategy).mode = CameraRigMode::Rts;
    c.get(strategy).confinePointer = true;
    c.tick();
    CHECK(Input::RequestedCursorMode() == CursorMode::Confined);
    Activation::SetActive(c.registry, strategy, false);
    c.tick();
    CHECK(Input::RequestedCursorMode() == CursorMode::Normal);
    Input::SetCursorMode(CursorMode::Normal);
}

void testACutSnaps() {
    World w;
    const entt::entity rig = w.rig("Rig");
    w.get(rig).damping = 0.5f;
    w.tick();
    w.heroTransform().position = {100, 0, 0};
    CHECK(CameraRig3DSystem::Cut(w.registry, w.camera));
    w.tick();
    CHECK(gap(w.cam().position, {100, 3, 6}) < 1e-5f);
    const auto* interpolated = w.registry.try_get<InterpolatedCameraComponent>(w.camera);
    CHECK_MSG(interpolated != nullptr && sameBits(interpolated->previous.position, interpolated->current.position), "and the picture does not sweep there");
    CHECK(!CameraRig3DSystem::Cut(w.registry, w.hero));
}

// A cut goes with the camera: a rig that takes over in the same tick neither blends nor damps.
void testACutSurvivesAChangeOfRig() {
    World w;
    const entt::entity a = w.rig("A");
    w.get(a).damping = 0.5f;
    w.get(a).blendTicks = 30;
    const entt::entity elsewhere = makeEntity(w.registry, "Elsewhere", {100, 0, 0});
    const entt::entity b = w.rig("B", -1);
    w.get(b).target = ref(w.registry, elsewhere);
    w.get(b).blendTicks = 30;
    w.tick();
    w.get(b).priority = 10;
    CHECK(CameraRig3DSystem::Cut(w.registry, w.camera));
    w.tick();
    CHECK_MSG(gap(w.cam().position, {100, 3, 6}) < 1e-4f, std::to_string(w.cam().position.x));
    const auto* interpolated = w.registry.try_get<InterpolatedCameraComponent>(w.camera);
    CHECK(interpolated != nullptr && sameBits(interpolated->previous.position, interpolated->current.position));
    // CONTROL: without a cut the same takeover blends, and a cut does not stay behind to take the next one.
    w.get(b).priority = -1;
    w.tick();
    CHECK_MSG(w.cam().position.x > 90.0f, std::to_string(w.cam().position.x));
}

// ---- the unrigged camera keeps its bits ----------------------------------------------------------------------------------------------

void checkSameCamera(const CameraComponent& a, const CameraComponent& b) {
    CHECK(sameBits(a.position, b.position) && bits(a.yaw) == bits(b.yaw) && bits(a.pitch) == bits(b.pitch) && bits(a.fov) == bits(b.fov) && bits(a.orthoHeight) == bits(b.orthoHeight));
    CHECK(sameBits(a.front, b.front) && sameBits(a.right, b.right) && sameBits(a.up, b.up));
    const glm::mat4 va = a.getViewMatrix(), vb = b.getViewMatrix(), pa = a.getProjectionMatrix(), pb = b.getProjectionMatrix();
    CHECK(std::memcmp(&va, &vb, sizeof va) == 0 && std::memcmp(&pa, &pb, sizeof pa) == 0);
}

// The front DetMath gives for a camera's angles, written out here and not taken from the rig's own function.
glm::vec3 detMathFront(const CameraComponent& camera) {
    float sinYaw = 0.0f, cosYaw = 1.0f, sinPitch = 0.0f, cosPitch = 1.0f;
    DetMath::sincos(glm::radians(camera.yaw), sinYaw, cosYaw);
    DetMath::sincos(glm::radians(camera.pitch), sinPitch, cosPitch);
    return glm::normalize(glm::vec3(cosYaw * cosPitch, sinPitch, sinYaw * cosPitch));
}

void testAnUnriggedCameraKeepsItsBits() {
    // A yaw at which libm and DetMath give different bits, so that the difference can be seen at all.
    float yaw = 0.0f;
    bool found = false;
    for (int i = 1; i < 3600 && !found; ++i) {
        CameraComponent probe;
        probe.yaw = static_cast<float>(i) * 0.1f + 0.033f;
        probe.pitch = -23.7f;
        probe.updateCameraVectors();
        CameraComponent det = probe;
        cr::SetBasis(det);
        if (!sameBits(probe.front, det.front)) {
            yaw = probe.yaw;
            found = true;
        }
    }
    CHECK_MSG(found, "there is a yaw at which the two differ");

    World w;
    // The unrigged orthographic camera a live game aims taps through: interpolated, on its own tick.
    const entt::entity other = makeEntity(w.registry, "Ortho");
    auto& ortho = w.registry.emplace<CameraComponent>(other);
    ortho.projection = CameraComponent::Projection::Orthographic;
    ortho.orthoHeight = 7.0f;
    ortho.yaw = yaw;
    ortho.pitch = -23.7f;
    ortho.position = {1, 2, 3};
    ortho.updateCameraVectors();
    w.registry.emplace<InterpolatedCameraComponent>(other);
    const CameraComponent authored = ortho;

    const entt::entity rig = w.rig("Rig");
    w.get(rig).camera = ref(w.registry, w.camera);
    // A following camera looks along whatever its offset says.
    for (int k = 1; k <= 8; ++k) {
        w.get(rig).offset = {static_cast<float>(k) * 0.37f, 2.3f, 6.0f};
        w.tick(0.5f);
        checkSameCamera(w.registry.get<CameraComponent>(other), authored);
        CHECK_MSG(sameBits(w.cam().front, detMathFront(w.cam())), "a following camera's basis is DetMath's");
    }
    // An orbiting one looks where its angles say, and is given the angles found above, at which the two libraries part. (Not every angle parts them: MSVC's sines agreed with
    // DetMath's at every one a following camera was made to look along.)
    CameraRig3DComponent& orbit = w.get(rig);
    orbit.mode = CameraRigMode::Orbit;
    orbit.blendTicks = 0;
    orbit.state.anglesSet = true;
    orbit.state.yaw = yaw;
    orbit.state.pitch = -23.7f;
    orbit.state.distance = 8.0f;
    for (int k = 0; k < 4; ++k) {
        w.tick(0.5f);
        checkSameCamera(w.registry.get<CameraComponent>(other), authored);
    }
    CHECK_MSG(bits(w.cam().yaw) == bits(yaw) && bits(w.cam().pitch) == bits(-23.7f), "the orbiting camera looks along the angles it was given");
    // CONTROL: the driven camera is DetMath, at the same angles, and differs from libm's.
    CameraComponent libm = w.cam();
    libm.updateCameraVectors();
    CameraComponent det = w.cam();
    cr::SetBasis(det);
    CHECK_MSG(sameBits(w.cam().front, det.front) && sameBits(w.cam().front, detMathFront(w.cam())), "a driven camera's basis is DetMath's, after an interpolated frame too");
    CHECK_MSG(!sameBits(w.cam().front, libm.front), "and here libm gives other bits");
    InterpolationSystem::BeginTick(w.registry);
    CameraComponent again = w.cam();
    cr::SetBasis(again);
    CHECK_MSG(sameBits(w.cam().front, again.front), "what a layer reads at the start of a tick is DetMath's");
    // The rig's own write, with no frame drawn after it: the reads above are of bases the interpolation built.
    w.tick();
    CHECK_MSG(bits(w.cam().yaw) == bits(yaw) && sameBits(w.cam().front, detMathFront(w.cam())), "and the tick itself writes DetMath's, at the same angles");
    checkSameCamera(w.registry.get<CameraComponent>(other), authored);
}

// ---- through the driver -------------------------------------------------------------------------------------------------------------

fs::path scratch(const std::string& name) {
    const uint64_t unique = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) ^ std::random_device{}();
    const fs::path folder = fs::temp_directory_path() / ("ss_hu18_" + name + "_" + std::to_string(unique));
    std::error_code ec;
    fs::create_directories(folder, ec);
    return folder;
}

void restProcess() {
    Application::ClearQuitRequest();
    Input::IgnoreLiveDevices(false);
}

LaunchOptions headlessOptions(const std::string& scene) {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = scene;
    options.maxFrames = 100000;
    options.fixedDelta = 1.0f / 60.0f;
    return options;
}

// Asks for a world hold at tick 5 and moves the hero two ticks later, while it holds.
class HoldLayer final : public EngineLayer {
public:
    const char* Name() const override { return "Hold"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        ++m_tick;
        if (m_tick == 5) TimeControl::Get(registry).RequestWorldHold(10);
        if (m_tick == 7) registry.get<TransformComponent>(byTag(registry, "Hero")).position.x += 40.0f;
    }

private:
    int m_tick{0};
};

void testTheDriverStepsTheRig() {
    const fs::path folder = scratch("driver");
    const fs::path file = folder / "follow.scene";
    {
        World w;
        const entt::entity rig = w.rig("Rig");
        w.get(rig).target = ref(w.registry, w.hero);
        auto& body = w.registry.emplace<RigidBodyComponent>(w.hero);
        body.gravityScale = 0.0f;
        body.velocity = {3.0f, 0.0f, 0.0f};
        const SerializationResult written = SceneSerializer::Serialize(w.registry, file.string());
        CHECK_MSG(written.ok, written.message);
    }
    restProcess();
    {
        SimulationHost host(headlessOptions(file.string()));
        entt::registry& registry = host.Registry();
        const entt::entity camera = byTag(registry, "Camera");
        const entt::entity hero = byTag(registry, "Hero");
        host.RunFrames(30);
        const float heroX = registry.get<TransformComponent>(hero).position.x;
        CHECK(heroX > 1.0f);
        CHECK_MSG(std::fabs(registry.get<CameraComponent>(camera).position.x - heroX) < 0.2f, "the camera follows the body the tick moved");
        CHECK(registry.all_of<RiggedCameraComponent>(camera));
    }
    restProcess();
    {
        SimulationHost host(headlessOptions(file.string()));
        host.PushLayer(std::make_unique<HoldLayer>());
        entt::registry& registry = host.Registry();
        const entt::entity camera = byTag(registry, "Camera");
        host.RunFrames(6);
        const glm::vec3 kept = registry.get<CameraComponent>(camera).position;
        host.RunFrames(6);
        CHECK(registry.get<TransformComponent>(byTag(registry, "Hero")).position.x > 39.0f);
        CHECK_MSG(sameBits(registry.get<CameraComponent>(camera).position, kept), "a held tick moves nothing");
        host.RunFrames(10);
        CHECK_MSG(registry.get<CameraComponent>(camera).position.x > 30.0f, "CONTROL: and it goes on when the hold ends");
    }
    restProcess();
    std::error_code ec;
    fs::remove_all(folder, ec);
}

// ---- orbit and RTS: the tick's input -----------------------------------------------------------------------------------------------

// One tick's input, as a replay feeds it, and a tick of the rigs with it.
void tickWith(World& w, const Input::TickInput& input) {
    Input::BeginReplayedTick(input);
    w.tick();
    Input::EndReplayedTick();
}

Input::TickInput axes(float lookX, float lookY, float moveX = 0.0f, float moveY = 0.0f) {
    Input::TickInput input;
    input.axes = {{"LookX", lookX}, {"LookY", lookY}, {"MoveX", moveX}, {"MoveY", moveY}};
    return input;
}

void testOrbit() {
    World w;
    const entt::entity rig = w.rig("Rig");
    CameraRig3DComponent& r = w.get(rig);
    r.mode = CameraRigMode::Orbit;
    r.lookOffset = {0, 1, 0};
    w.heroTransform().position = {1, 2, 3};
    w.tick();
    const glm::vec3 pivot(1, 3, 3);
    CHECK_MSG(gap(w.cam().position, pivot - cr::Forward(-90.0f, -25.0f) * 8.0f) < 1e-5f, "the authored angles and distance");
    CHECK(w.cam().yaw == -90.0f && w.cam().pitch == -25.0f && w.cam().position.z > pivot.z && w.cam().position.y > pivot.y);
    CHECK(sameBits(w.cam().front, cr::Forward(-90.0f, -25.0f)));

    // The sticks turn it at turnSpeed (degrees a second).
    tickWith(w, axes(1.0f, 0.0f));
    CHECK(std::fabs(w.cam().yaw - (-88.0f)) < 1e-4f && w.cam().pitch == -25.0f);
    tickWith(w, axes(0.0f, 1.0f));
    CHECK(std::fabs(w.cam().pitch - (-23.0f)) < 1e-4f);
    CHECK_MSG(gap(w.cam().position, pivot - cr::Forward(w.cam().yaw, w.cam().pitch) * 8.0f) < 1e-4f, "around the same pivot");

    // The mouse turns only while AltFire is held; screen y grows downwards.
    Input::TickInput drag = axes(0.0f, 0.0f);
    drag.mouseDelta = {10.0f, 5.0f};
    const float yawBefore = w.cam().yaw;
    tickWith(w, drag);
    CHECK_MSG(w.cam().yaw == yawBefore, "CONTROL: no button, no turn");
    drag.down = {"AltFire"};
    const float pitchBefore = w.cam().pitch;
    tickWith(w, drag);
    CHECK(std::fabs(w.cam().yaw - (yawBefore + 2.0f)) < 1e-4f);
    CHECK(std::fabs(w.cam().pitch - (pitchBefore - 1.0f)) < 1e-4f);

    // The wheel zooms, and both pitch and distance are held in their ranges.
    Input::TickInput wheel = axes(0.0f, 0.0f);
    wheel.scroll = 1.0f;
    tickWith(w, wheel);
    CHECK(std::fabs(glm::length(w.cam().position - pivot) - 7.0f) < 1e-4f);
    wheel.scroll = -100.0f;
    tickWith(w, wheel);
    CHECK(std::fabs(glm::length(w.cam().position - pivot) - 40.0f) < 1e-3f);
    wheel.scroll = 100.0f;
    tickWith(w, wheel);
    CHECK(std::fabs(glm::length(w.cam().position - pivot) - 2.0f) < 1e-4f);
    for (int i = 0; i < 200; ++i) tickWith(w, axes(0.0f, 1.0f));
    CHECK(std::fabs(w.cam().pitch - 60.0f) < 1e-4f);
    for (int i = 0; i < 200; ++i) tickWith(w, axes(0.0f, -1.0f));
    CHECK(std::fabs(w.cam().pitch - (-80.0f)) < 1e-4f);
    w.get(rig).maxPitch = 200.0f;
    for (int i = 0; i < 200; ++i) tickWith(w, axes(0.0f, 1.0f));
    CHECK_MSG(std::fabs(w.cam().pitch - 89.0f) < 1e-4f, "never past straight up");
    // The yaw stays within a half turn however long it is turned.
    for (int i = 0; i < 400; ++i) tickWith(w, axes(1.0f, 0.0f));
    CHECK(w.cam().yaw > -180.0f && w.cam().yaw <= 180.0f);

    // A rig that does not read input keeps what it had.
    w.get(rig).readsInput = false;
    const glm::vec3 kept = w.cam().position;
    drag.scroll = 3.0f;
    tickWith(w, axes(1.0f, 1.0f));
    tickWith(w, drag);
    CHECK_MSG(sameBits(w.cam().position, kept), "CONTROL: readsInput false ignores every input");
}

void testOrbitZoomsAnOrthographicCamera() {
    World w;
    w.cam().projection = CameraComponent::Projection::Orthographic;
    w.cam().orthoHeight = 10.0f;
    const entt::entity rig = w.rig("Rig");
    w.get(rig).mode = CameraRigMode::Orbit;
    w.tick();
    CHECK(w.cam().orthoHeight == 10.0f);
    Input::TickInput wheel = axes(0.0f, 0.0f);
    wheel.scroll = 4.0f;
    tickWith(w, wheel);
    CHECK_MSG(std::fabs(w.cam().orthoHeight - 5.0f) < 1e-4f, std::to_string(w.cam().orthoHeight));
    tickWith(w, axes(0.0f, 0.0f));
    CHECK_MSG(std::fabs(w.cam().orthoHeight - 5.0f) < 1e-4f, "scaled from the authored height, not from the last one");
    const auto* lens = w.registry.try_get<RiggedCameraComponent>(w.camera);
    CHECK(lens != nullptr && lens->orthoHeight == 10.0f);
}

// A rig that may zoom in to nothing (minDistance 0) does not zoom an orthographic camera to nothing, which no projection survives.
void testAnOrthographicZoomNeverReachesNothing() {
    for (const CameraRigMode mode : {CameraRigMode::Orbit, CameraRigMode::Rts}) {
        World w;
        w.cam().projection = CameraComponent::Projection::Orthographic;
        w.cam().orthoHeight = 12.0f;
        const entt::entity rig = w.rig("Rig");
        w.get(rig).mode = mode;
        w.get(rig).minDistance = 0.0f;
        w.tick();
        Input::TickInput wheel = axes(0.0f, 0.0f);
        wheel.scroll = 100.0f;
        tickWith(w, wheel);
        const float height = w.cam().orthoHeight;
        CHECK_MSG(height > 0.0f && height < 0.1f, std::to_string(height));
        const glm::mat4 projection = w.cam().getProjectionMatrix();
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) CHECK(std::isfinite(projection[c][r]));
        }
    }
}

struct RtsWorld : World {
    entt::entity rts{entt::null};
    RtsWorld() {
        rts = this->rig("Rts");
        CameraRig3DComponent& r = get(rts);
        r.mode = CameraRigMode::Rts;
        r.lookOffset = {0, 0, 0};
        r.pitch = -50.0f;
        r.distance = 10.0f;
        heroTransform().position = {4, 0, 2};
        auto& view = registry.ctx().emplace<ViewportInfo>();
        view.rect.min = {100.0f, 50.0f};
        view.rect.max = {900.0f, 650.0f};
        view.pointerOverGame = true;
    }
    glm::vec3 focus() { return get(rts).state.pivot; }
    ViewportInfo& view() { return registry.ctx().get<ViewportInfo>(); }
};

Input::TickInput pointerAt(const glm::vec2& at) {
    Input::TickInput input = axes(0.0f, 0.0f);
    input.mousePosition = at;
    return input;
}

void testRtsPansZoomsAndRotates() {
    RtsWorld w;
    tickWith(w, pointerAt({500.0f, 350.0f}));
    CHECK(sameBits(w.focus(), {4, 0, 2}));
    CHECK(gap(w.cam().position, glm::vec3(4, 0, 2) - cr::Forward(-90.0f, -50.0f) * 10.0f) < 1e-5f);
    CHECK(w.cam().pitch == -50.0f && w.cam().yaw == -90.0f);
    // The target moves and the focus stays: an RTS camera is the player's.
    w.heroTransform().position = {40, 0, 40};
    tickWith(w, pointerAt({500.0f, 350.0f}));
    CHECK(sameBits(w.focus(), {4, 0, 2}));

    constexpr float kStep = 12.0f / 60.0f;   // panSpeed for a tick
    tickWith(w, axes(0.0f, 0.0f, 0.0f, 1.0f));
    CHECK_MSG(gap(w.focus(), {4, 0, 2 - kStep}) < 1e-5f, "forward is -Z at yaw -90");
    tickWith(w, axes(0.0f, 0.0f, 1.0f, 0.0f));
    CHECK(gap(w.focus(), {4 + kStep, 0, 2 - kStep}) < 1e-5f);
    const glm::vec3 before = w.focus();
    tickWith(w, axes(0.0f, 0.0f, 1.0f, 1.0f));
    CHECK_MSG(std::fabs(glm::length(w.focus() - before) - kStep) < 1e-5f, "a diagonal is no faster");

    // The edge of the game view pans too; the middle does not.
    const glm::vec3 still = w.focus();
    tickWith(w, pointerAt({500.0f, 350.0f}));
    CHECK(sameBits(w.focus(), still));
    tickWith(w, pointerAt({102.0f, 350.0f}));
    CHECK(gap(w.focus(), still + glm::vec3(-kStep, 0, 0)) < 1e-5f);
    const glm::vec3 after = w.focus();
    w.view().pointerOverGame = false;
    tickWith(w, pointerAt({102.0f, 350.0f}));
    CHECK_MSG(sameBits(w.focus(), after), "CONTROL: a pointer over a panel does not pan");
    w.view().pointerOverGame = true;
    tickWith(w, pointerAt({50.0f, 350.0f}));
    CHECK_MSG(sameBits(w.focus(), after), "CONTROL: nor one outside the view");
    w.get(w.rts).edgePan = false;
    tickWith(w, pointerAt({102.0f, 350.0f}));
    CHECK_MSG(sameBits(w.focus(), after), "CONTROL: nor with edgePan off");

    // LookX turns the view, and a pan follows it.
    for (int i = 0; i < 45; ++i) tickWith(w, axes(1.0f, 0.0f));   // 45 ticks of 2 degrees: +90
    CHECK(std::fabs(w.cam().yaw - 0.0f) < 1e-3f);
    const glm::vec3 turned = w.focus();
    tickWith(w, axes(0.0f, 0.0f, 0.0f, 1.0f));
    CHECK_MSG(gap(w.focus(), turned + glm::vec3(kStep, 0, 0)) < 1e-4f, "forward is now +X");
    // AltFire drags the yaw with the mouse.
    Input::TickInput drag = axes(0.0f, 0.0f);
    drag.down = {"AltFire"};
    drag.mouseDelta = {-10.0f, 0.0f};
    const float yaw = w.cam().yaw;
    tickWith(w, drag);
    CHECK(std::fabs(w.cam().yaw - (yaw - 2.0f)) < 1e-4f);

    // The wheel and LookY zoom, held in the range.
    Input::TickInput wheel = axes(0.0f, 0.0f);
    wheel.scroll = 2.0f;
    tickWith(w, wheel);
    CHECK(std::fabs(glm::length(w.cam().position - w.focus()) - 8.0f) < 1e-4f);
    tickWith(w, axes(0.0f, 1.0f));
    CHECK_MSG(std::fabs(glm::length(w.cam().position - w.focus()) - (8.0f - kStep)) < 1e-4f, "LookY zooms in at panSpeed");
    wheel.scroll = -500.0f;
    tickWith(w, wheel);
    CHECK(std::fabs(glm::length(w.cam().position - w.focus()) - 40.0f) < 1e-3f);
}

void testRtsBoundsFocusAndPointer() {
    RtsWorld w;
    CameraRig3DComponent& r = w.get(w.rts);
    r.useBounds = true;
    r.boundsMin = {0.0f, 0.0f};
    r.boundsMax = {6.0f, 3.0f};
    tickWith(w, pointerAt({500.0f, 350.0f}));
    for (int i = 0; i < 200; ++i) tickWith(w, axes(0.0f, 0.0f, 1.0f, 1.0f));
    CHECK(gap(w.focus(), {6, 0, 0}) < 1e-5f);
    for (int i = 0; i < 200; ++i) tickWith(w, axes(0.0f, 0.0f, -1.0f, -1.0f));
    CHECK(gap(w.focus(), {0, 0, 3}) < 1e-5f);
    CHECK(CameraRig3DSystem::Focus(w.registry, w.rts, {100, 5, -100}));
    tickWith(w, pointerAt({500.0f, 350.0f}));
    CHECK_MSG(gap(w.focus(), {6, 5, 0}) < 1e-5f, "a jump is held in the bounds too, at the height given");
    CHECK(gap(w.cam().position, w.focus() - cr::Forward(-90.0f, -50.0f) * 10.0f) < 1e-4f);
    CHECK(!CameraRig3DSystem::Focus(w.registry, w.camera, {0, 0, 0}));

    // readsInput false takes no input at all.
    r.readsInput = false;
    r.useBounds = false;
    const glm::vec3 kept = w.cam().position;
    Input::TickInput all = pointerAt({102.0f, 52.0f});
    all.axes = {{"LookX", 1.0f}, {"LookY", 1.0f}, {"MoveX", 1.0f}, {"MoveY", 1.0f}};
    all.scroll = 3.0f;
    all.mouseDelta = {9.0f, 9.0f};
    all.down = {"AltFire"};
    tickWith(w, all);
    CHECK(sameBits(w.cam().position, kept));
}

void testRtsConfinesThePointer() {
    Input::SetCursorMode(CursorMode::Hidden);
    {
        RtsWorld w;
        tickWith(w, pointerAt({500.0f, 350.0f}));
        CHECK_MSG(Input::RequestedCursorMode() == CursorMode::Hidden, "CONTROL: a rig that does not ask leaves the pointer alone");
    }
    {
        RtsWorld w;
        w.get(w.rts).confinePointer = true;
        tickWith(w, pointerAt({500.0f, 350.0f}));
        CHECK(Input::RequestedCursorMode() == CursorMode::Confined);
        Input::SetCursorMode(CursorMode::Hidden);
        tickWith(w, pointerAt({500.0f, 350.0f}));
        CHECK_MSG(Input::RequestedCursorMode() == CursorMode::Hidden, "once, on the takeover");
        const entt::entity other = w.rig("Follow", 5);
        w.get(other).blendTicks = 0;
        Input::SetCursorMode(CursorMode::Confined);
        tickWith(w, pointerAt({500.0f, 350.0f}));
        CHECK_MSG(Input::RequestedCursorMode() == CursorMode::Normal, "a rig without it that takes over gives the pointer back");
    }
    Input::SetCursorMode(CursorMode::Normal);
}

// ---- first person: composes with HP10 ----------------------------------------------------------------------------------------------

void testFirstPersonRidesTheTarget() {
    World w;
    const entt::entity rig = w.rig("Eye");
    CameraRig3DComponent& r = w.get(rig);
    r.mode = CameraRigMode::FirstPerson;
    r.lookOffset = {0, 1.5f, 0};
    r.pitch = -5.0f;
    w.heroTransform().position = {1, 2, 3};
    w.tick();
    CHECK_MSG(gap(w.cam().position, {1, 3.5f, 3}) < 1e-5f, "the eye is lookOffset above the target");
    CHECK(std::fabs(w.cam().yaw - 90.0f) < 1e-4f && w.cam().pitch == -5.0f);   // unturned, its front is +Z
    CHECK(sameBits(w.cam().front, cr::Forward(w.cam().yaw, w.cam().pitch)));
    // A turned target turns the eye, and the offset is in its frame: right of a hero facing -X is -Z.
    w.heroTransform().rotation = {0.0f, glm::radians(-90.0f), 0.0f};
    w.get(rig).lookOffset = {0.5f, 1.5f, 0.0f};
    w.tick();
    CHECK(gap(w.cam().position, {1, 3.5f, 2.5f}) < 1e-4f);
    CHECK_MSG(std::fabs(std::fabs(w.cam().yaw) - 180.0f) < 1e-3f, std::to_string(w.cam().yaw));
    CHECK(w.cam().front.x < -0.9f);
}

void testFirstPersonComposesWithTheAim() {
    World w;
    PlayerAimComponent& aim = PlayerAimSystem::Attach(w.registry, w.camera);
    PlayerAimSystem::Look(aim, 0.6f, 0.2f);
    PlayerAimSystem::MirrorCamera(w.registry, w.camera);
    const entt::entity rig = w.rig("Eye");
    w.get(rig).mode = CameraRigMode::FirstPerson;
    w.get(rig).lookOffset = {0, 1.5f, 0};
    w.heroTransform().position = {1, 0, 0};
    const CameraComponent aimed = w.cam();
    w.tick();
    CHECK(gap(w.cam().position, {1, 1.5f, 0}) < 1e-5f);
    CHECK_MSG(bits(w.cam().yaw) == bits(aimed.yaw) && bits(w.cam().pitch) == bits(aimed.pitch) && sameBits(w.cam().front, aimed.front) && sameBits(w.cam().right, aimed.right) && sameBits(w.cam().up, aimed.up),
              "the angles and the vectors are the aim's, to the bit: the rig writes where the eye is and nothing else");
    const auto* rigged = w.registry.try_get<RiggedCameraComponent>(w.camera);
    CHECK(rigged != nullptr && rigged->aimAngles);

    // The drawn picture: the position is between the ticks, the look is the newest (HP10's: no smoothing latency of its own).
    // The aim turns inside the tick, where a layer updates it.
    InterpolationSystem::BeginTick(w.registry);
    PlayerAimSystem::Look(w.registry.get<PlayerAimComponent>(w.camera), 0.4f, 0.0f);
    PlayerAimSystem::MirrorCamera(w.registry, w.camera);
    const float newest = w.cam().yaw;
    w.heroTransform().position = {3, 0, 0};
    CameraRig3DSystem::Update(w.registry, kTick);
    InterpolationSystem::EndTick(w.registry);
    InterpolationSystem::Apply(w.registry, 0.5f);
    CHECK_MSG(std::fabs(w.cam().position.x - 2.0f) < 1e-4f, std::to_string(w.cam().position.x));
    CHECK_MSG(w.cam().yaw == newest, "the look is not interpolated");

    // CONTROL: a camera that no aim drives takes the target's way, and is interpolated in it.
    w.registry.get<PlayerAimComponent>(w.camera).driveCamera = false;
    w.heroTransform().rotation = {0.0f, glm::radians(180.0f), 0.0f};   // its front (+Z) is -Z
    w.tick();
    CHECK(std::fabs(w.cam().yaw + 90.0f) < 1e-4f);
    const auto* after = w.registry.try_get<RiggedCameraComponent>(w.camera);
    CHECK(after != nullptr && !after->aimAngles);
    w.heroTransform().rotation = {0.0f, glm::radians(-90.0f), 0.0f};   // and now -X, a quarter turn across the half circle
    w.tick(0.5f);
    CHECK_MSG(std::fabs(w.cam().yaw - (-135.0f)) < 1e-2f || std::fabs(w.cam().yaw - (-225.0f)) < 1e-2f, std::to_string(w.cam().yaw));
}

// ---- the rail ------------------------------------------------------------------------------------------------------------------------

struct RailWorld : World {
    entt::entity rail{entt::null};
    entt::entity rig3d{entt::null};
    explicit RailWorld(bool closed = false) {
        rail = makeEntity(registry, "Rail");
        auto& spline = registry.emplace<SplineComponent>(rail);
        spline.type = SplineType::Polyline;
        spline.closed = closed;
        spline.points = {{0, 5, 0}, {10, 5, 0}, {10, 5, 10}};
        rig3d = this->rig("Rail camera");
        CameraRig3DComponent& r = get(rig3d);
        r.mode = CameraRigMode::Rail;
        r.rail = ref(registry, rail);
        r.lookOffset = {0, 0, 0};
        r.damping = 0.0f;
    }
};

void testTheRailTracksTheTarget() {
    RailWorld w;
    w.heroTransform().position = {4, 0, -3};
    w.tick();
    CHECK_MSG(gap(w.cam().position, {4, 5, 0}) < 1e-4f, "the point of the rail nearest the target");
    CHECK(std::fabs(w.cam().yaw + 90.0f) < 1e-3f);   // looking along -Z, down at the target
    w.heroTransform().position = {13, 0, 7};
    w.tick();
    CHECK(gap(w.cam().position, {10, 5, 7}) < 1e-4f);
    CHECK(sameBits(w.cam().front, cr::Forward(w.cam().yaw, w.cam().pitch)));
    const glm::vec3 to = glm::normalize(glm::vec3(13, 0, 7) - w.cam().position);
    CHECK_MSG(glm::length(to - w.cam().front) < 1e-4f, "it looks at the target");

    // Damping eases it along the rail.
    w.get(w.rig3d).damping = 0.3f;
    w.heroTransform().position = {0, 0, 0};
    w.tick();
    CHECK(glm::length(w.cam().position - glm::vec3(0, 5, 0)) > 1.0f);
    for (int i = 0; i < 900; ++i) w.tick();
    CHECK(gap(w.cam().position, {0, 5, 0}) < 1e-2f);
}

void testTheRailAdvances() {
    RailWorld w;
    w.get(w.rig3d).railTracksTarget = false;
    w.get(w.rig3d).railSpeed = 6.0f;   // 0.1 a tick
    w.get(w.rig3d).target.id = 999;    // no target: it looks along the way
    w.tick();
    CHECK(gap(w.cam().position, {0.1f, 5, 0}) < 1e-4f);
    for (int i = 0; i < 9; ++i) w.tick();
    CHECK(gap(w.cam().position, {1, 5, 0}) < 1e-4f);
    CHECK_MSG(glm::length(w.cam().front - glm::vec3(1, 0, 0)) < 1e-4f, "along the tangent");
    CHECK(CameraRig3DSystem::Cut(w.registry, w.camera));
    w.tick();
    CHECK_MSG(gap(w.cam().position, {1.1f, 5, 0}) < 1e-4f, "a cut does not start the fly-through again");
    // CONTROL: a rig that gives the camera up and takes it again does start over.
    Activation::SetActive(w.registry, w.rig3d, false);
    w.tick();
    Activation::SetActive(w.registry, w.rig3d, true);
    w.tick();
    CHECK_MSG(std::fabs(w.get(w.rig3d).state.railDistance - 0.1f) < 1e-4f, std::to_string(w.get(w.rig3d).state.railDistance));   // the camera itself blends back to it
    for (int i = 0; i < 400; ++i) w.tick();
    CHECK_MSG(gap(w.cam().position, {10, 5, 10}) < 1e-4f, "an open rail stops at its end");

    RailWorld closed(true);
    closed.get(closed.rig3d).railTracksTarget = false;
    closed.get(closed.rig3d).railSpeed = 6.0f;
    closed.get(closed.rig3d).target.id = 999;
    const float length = PathFollowerSystem::SplineInWorld(closed.registry, closed.rail).Length();
    const int round = static_cast<int>(std::lround(length / 0.1f));
    for (int i = 0; i < round + 5; ++i) closed.tick();
    CHECK_MSG(glm::length(closed.cam().position - glm::vec3(0, 5, 0)) < 1.0f, "a closed rail goes round again");
    CHECK(glm::length(closed.cam().position - glm::vec3(0, 5, 0)) > 0.1f);

    // CONTROL: no rail, no spline or an empty one: the rig takes nothing and moves nothing.
    RailWorld empty;
    empty.registry.get<SplineComponent>(empty.rail).points.clear();
    empty.tick();
    CHECK(empty.cam().position == glm::vec3(0, 50, 0) && !empty.get(empty.rig3d).state.live);
    RailWorld none;
    none.get(none.rig3d).rail.id = 0;
    none.tick();
    CHECK(none.cam().position == glm::vec3(0, 50, 0));
}

// ---- push-in -----------------------------------------------------------------------------------------------------------------------

entt::entity box(World& w, const std::string& tag, const glm::vec3& at, const glm::vec3& size, bool trigger = false, uint32_t layer = CollisionLayer::kDefault) {
    const entt::entity entity = makeEntity(w.registry, tag, at);
    auto& collider = w.registry.emplace<BoxColliderComponent>(entity);
    collider.size = size;
    collider.isTrigger = trigger;
    collider.layer = layer;
    return entity;
}

entt::entity pushRig(World& w, CameraRigMode mode = CameraRigMode::Follow) {
    const entt::entity rig = w.rig("Rig");
    CameraRig3DComponent& r = w.get(rig);
    r.mode = mode;
    r.collision = true;
    r.collisionRadius = 0.25f;
    r.recoverTime = 0.25f;
    return rig;
}

void testAWallPullsTheCameraIn() {
    World w;
    const entt::entity rig = pushRig(w);
    const entt::entity wall = box(w, "Wall", {0, 2, 3}, {10, 15, 0.5f});
    w.tick();
    // The wall's near face is z 2.75: the sphere stops with its centre a radius short of it.
    CHECK_MSG(std::fabs(w.cam().position.z - 2.5f) < 0.02f, std::to_string(w.cam().position.z));
    CHECK(std::fabs(w.cam().position.y - (1.0f + 2.0f * w.cam().position.z / 6.0f)) < 1e-4f);   // along the boom
    CHECK_MSG(std::fabs(w.cam().pitch - glm::degrees(std::atan2(-2.0f, 6.0f))) < 0.01f, "and still looking at the pivot");
    w.get(rig).collision = false;
    w.tick();
    CHECK_MSG(gap(w.cam().position, {0, 3, 6}) < 1e-5f, "CONTROL: with no collision it is through the wall");

    // It eases back out with a half-life when the wall goes, and comes in at once when it comes back.
    w.get(rig).collision = true;
    w.tick();
    const float in = w.cam().position.z;
    w.registry.destroy(wall);
    w.tick();
    CHECK(w.cam().position.z > in && w.cam().position.z < 3.0f);
    for (int i = 0; i < 14; ++i) w.tick();   // 15 ticks: one half-life
    const float boomIn = in / 6.0f;
    CHECK_MSG(std::fabs(w.cam().position.z - 6.0f * (1.0f - (1.0f - boomIn) * 0.5f)) < 0.02f, std::to_string(w.cam().position.z));
    for (int i = 0; i < 200; ++i) w.tick();
    CHECK(gap(w.cam().position, {0, 3, 6}) < 1e-3f);
    box(w, "Wall again", {0, 2, 3}, {10, 15, 0.5f});
    w.tick();
    CHECK(std::fabs(w.cam().position.z - 2.5f) < 0.02f);
}

// A heightfield the camera's sphere starts inside at the pivot (the target stands on it) is still an obstacle further along the boom.
void testAPushThroughTheGroundTheTargetStandsOn() {
    const fs::path folder = scratch("ground");
    const fs::path file = folder / "hill.r16";
    const fs::path flat = folder / "flat.r16";
    for (const bool hill : {true, false}) {
        std::ofstream out(hill ? file : flat, std::ios::binary);
        for (int row = 0; row < 64; ++row) {
            for (int column = 0; column < 64; ++column) {
                const uint16_t height = hill && row >= 35 ? 0xFFFF : 0;   // a cliff 3 m high beyond z = 3.5
                out.put(static_cast<char>(height & 0xFF));
                out.put(static_cast<char>(height >> 8));
            }
        }
    }
    for (const float above : {0.0f, 0.10f, 0.20f}) {
        World w;
        const entt::entity rig = pushRig(w);
        w.get(rig).lookOffset = {0.0f, above, 0.0f};
        w.get(rig).offset = {0.0f, 1.0f, 6.0f};
        const entt::entity ground = makeEntity(w.registry, "Ground", {0, 0, 0});
        auto& field = w.registry.emplace<HeightfieldColliderComponent>(ground);
        field.sourcePath = file.string();
        field.width = 64;
        field.depth = 64;
        field.heightScale = 3.0f;
        w.tick();
        CHECK_MSG(w.cam().position.z < 3.2f && w.cam().position.z > 0.5f, std::to_string(above) + " " + std::to_string(w.cam().position.z));
        // CONTROL: on the same ground without the cliff the boom is whole.
        field.sourcePath = flat.string();
        for (int i = 0; i < 120; ++i) w.tick();
        CHECK_MSG(w.cam().position.z > 5.9f, std::to_string(w.cam().position.z));
    }
    std::error_code ec;
    fs::remove_all(folder, ec);
}

// A wall beside the boom that the camera's sphere already overlaps does not collapse it: the boom goes along the wall.
void testAWallBesideTheBoomDoesNotCollapseIt() {
    for (const float face : {0.30f, 0.24f, 0.20f, 0.05f, 0.012f}) {
        World w;
        pushRig(w);
        box(w, "Wall", {face + 0.25f, 1, 3}, {0.5f, 6, 12});
        w.tick();
        CHECK_MSG(gap(w.cam().position, {0, 3, 6}) < 1e-4f, std::to_string(face) + " " + std::to_string(w.cam().position.z));
    }
    // CONTROL: the same wall across the boom pushes.
    World w;
    pushRig(w);
    box(w, "Across", {0, 2, 3}, {6, 6, 0.5f});
    w.tick();
    CHECK(w.cam().position.z < 2.6f);
}

// The body the target is a part of is the target's: a head on a character is not blocked by the character's own capsule.
void testTheCharacterTheTargetIsPartOfDoesNotPush() {
    for (const bool controller : {false, true}) {
        World w;
        const entt::entity rig = pushRig(w);
        w.heroTransform().position = {0, 1, 0};
        auto& capsule = w.registry.emplace<CapsuleColliderComponent>(w.hero);
        capsule.radius = 0.4f;
        capsule.height = 2.0f;
        if (controller) w.registry.emplace<CharacterControllerComponent>(w.hero);
        const entt::entity head = makeEntity(w.registry, "Head", {0, 0.5f, 0});
        w.registry.emplace<HierarchyComponent>(head).parent = w.hero;
        w.get(rig).target = ref(w.registry, head);
        w.get(rig).lookOffset = {0.0f, 0.0f, 0.0f};
        w.tick();
        CHECK_MSG(gap(w.cam().position, {0, 3.5f, 6}) < 1e-4f, std::to_string(controller) + " " + std::to_string(w.cam().position.z));
        // Looking up from behind and below, the boom crosses the capsule: a character's own is passed, a body that only held the pivot is not looked for twice.
        if (controller) {
            w.get(rig).offset = {0.0f, -2.0f, 0.4f};
            w.tick();
            CHECK_MSG(gap(w.cam().position, {0, -0.5f, 0.4f}) < 1e-4f, std::to_string(w.cam().position.y));
        }
    }
    // CONTROL: an ancestor that is not the target's body (a platform it stands on) still pushes.
    World w;
    pushRig(w);
    const entt::entity platform = makeEntity(w.registry, "Platform", {0, 0, 0});
    auto& wall = w.registry.emplace<BoxColliderComponent>(platform);
    wall.center = {0, 2, 3};
    wall.size = {6, 6, 0.5f};
    w.registry.emplace<HierarchyComponent>(w.hero).parent = platform;
    w.tick();
    CHECK_MSG(w.cam().position.z < 2.6f, std::to_string(w.cam().position.z));
}

void testWhatPushesTheCameraAndWhatDoesNot() {
    {
        World w;
        const entt::entity rig = pushRig(w);
        box(w, "Trigger", {0, 2, 3}, {10, 15, 0.5f}, true);
        w.tick();
        CHECK_MSG(gap(w.cam().position, {0, 3, 6}) < 1e-5f, "a trigger does not push");
        box(w, "Other layer", {0, 2, 2}, {10, 15, 0.5f}, false, 2u);
        w.get(rig).collisionMask = ~2u;
        w.tick();
        CHECK(gap(w.cam().position, {0, 3, 6}) < 1e-5f);
        w.get(rig).collisionMask = 0xFFFFFFFFu;
        w.tick();
        CHECK_MSG(w.cam().position.z < 2.0f, "CONTROL: the layer is there");
    }
    {
        World w;
        pushRig(w);
        auto& own = w.registry.emplace<SphereColliderComponent>(w.hero);
        own.radius = 1.5f;
        own.center = {0, 1, 1};
        const entt::entity cape = box(w, "Cape", {0, 2, 2}, {4, 4, 0.5f});
        w.registry.emplace<HierarchyComponent>(cape).parent = w.hero;
        w.tick();
        CHECK_MSG(gap(w.cam().position, {0, 3, 6}) < 1e-5f, "neither the target's collider nor anything under it");
        w.registry.remove<HierarchyComponent>(cape);
        w.tick();
        CHECK_MSG(w.cam().position.z < 2.0f, "CONTROL: the same box, not under the target, pushes");
    }
    {
        World w;
        pushRig(w);
        const entt::entity behind = box(w, "Behind", {0, 1, -0.4f}, {1, 1, 1});
        w.tick();
        CHECK_MSG(gap(w.cam().position, {0, 3, 6}) < 1e-4f, "a start the cast is leaving is no obstacle");
        w.registry.get<TransformComponent>(behind).position.z = 0.4f;
        w.tick();
        CHECK_MSG(glm::length(w.cam().position - glm::vec3(0, 1, 0)) < 1e-4f, "CONTROL: one it is going into holds the camera at the pivot");
    }
}

void testWhichModesPushIn() {
    for (const CameraRigMode mode : {CameraRigMode::Orbit, CameraRigMode::Rts}) {
        World w;
        const entt::entity rig = pushRig(w, mode);
        w.get(rig).yaw = -90.0f;
        w.get(rig).pitch = -25.0f;
        w.get(rig).lookOffset = {0, 1, 0};
        box(w, "Wall", {0, 2, 3}, {10, 15, 0.5f});
        w.tick();
        CHECK_MSG(std::fabs(w.cam().position.z - 2.5f) < 0.02f, std::to_string(static_cast<int>(mode)) + " " + std::to_string(w.cam().position.z));
    }
    World w;
    const entt::entity rig = pushRig(w, CameraRigMode::FirstPerson);
    w.get(rig).lookOffset = {0, 1, 0};
    box(w, "Wall", {0, 1, 0}, {0.1f, 0.1f, 0.1f});
    w.tick();
    CHECK_MSG(gap(w.cam().position, {0, 1, 0}) < 1e-5f, "first person has no boom");
}

// ---- shake: in the picture, not in the camera --------------------------------------------------------------------------------------

void testShakeIsPresentationOnly() {
    World w;
    const entt::entity rig = w.rig("Rig");
    CameraRig3DComponent& r = w.get(rig);
    r.shakeMaxOffset = 0.5f;
    r.shakeFrequency = 11.0f;
    r.shakeSeed = 7;
    r.traumaDecay = 0.0f;
    auto& clock = w.registry.ctx().emplace<SimulationClock>();
    clock.tick = 41;
    clock.alpha = 0.25f;
    w.tick();
    CHECK(CameraRig3DSystem::AddTrauma(w.registry, w.camera, 1.0f));
    const CameraComponent kept = w.cam();
    const CameraComponent drawn = CameraPresentation::Make(w.registry, w.camera, w.cam(), 1280, 720);
    checkSameCamera(w.cam(), kept);   // the camera itself is never written
    const double t = (41.0 - 1.0 + 0.25) * static_cast<double>(clock.fixedDelta);
    const glm::vec2 offset = CameraFollow::ShakeOffset(7, 1.0f, 0.5f, 11.0f, t);
    CHECK(std::fabs(offset.x) + std::fabs(offset.y) > 0.01f);
    CHECK_MSG(gap(drawn.position, kept.position + kept.right * offset.x + kept.up * offset.y) < 1e-6f, "moved by ShakeOffset along the camera's right and up");
    CHECK(sameBits(drawn.front, kept.front));
    checkSameCamera(CameraPresentation::PickingCamera(w.registry, w.camera, w.cam(), 1280, 720), kept);
    w.get(rig).shakeAffectsPicking = true;
    CHECK_MSG(sameBits(CameraPresentation::PickingCamera(w.registry, w.camera, w.cam(), 1280, 720).position, drawn.position), "CONTROL: asked to, the ray shakes too");
    w.get(rig).state.trauma = 0.0f;
    checkSameCamera(CameraPresentation::Make(w.registry, w.camera, w.cam(), 1280, 720), kept);
    // CONTROL: a rig that is not driving the camera shakes nothing.
    w.get(rig).state.trauma = 1.0f;
    w.get(rig).state.live = false;
    checkSameCamera(CameraPresentation::Make(w.registry, w.camera, w.cam(), 1280, 720), kept);
}

// ---- the editor ----------------------------------------------------------------------------------------------------------------------

struct HeadlessImGui {
    HeadlessImGui() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 2000.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
    }
    ~HeadlessImGui() { ImGui::DestroyContext(); }
    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;
};

// One frame with the section in a window; `vertices` is how much it drew.
bool drawInspector(entt::registry& registry, entt::entity entity, int& vertices) {
    ImGui::NewFrame();
    ImGui::SetNextWindowSize(ImVec2(500.0f, 1900.0f));
    ImGui::Begin("Inspector");
    const bool edited = CameraRig3DInspector::Draw(registry, entity);
    ImGui::End();
    ImGui::Render();
    vertices = ImGui::GetDrawData() != nullptr ? ImGui::GetDrawData()->TotalVtxCount : 0;
    return edited;
}

void testTheInspectorChangesNothingUntouched() {
    HeadlessImGui imgui;
    int plain = 0;
    int drawn[kCameraRigModes] = {};
    for (int mode = 0; mode < kCameraRigModes; ++mode) {
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity rig = makeEntity(registry, "Rig");
        const entt::entity hero = makeEntity(registry, "Hero");
        auto& component = registry.emplace<CameraRig3DComponent>(rig, fullRig());
        component.mode = static_cast<CameraRigMode>(mode);
        component.target = ref(registry, hero);
        const std::string before = SceneSerializer::SerializeSnapshot(registry);
        CHECK_MSG(!drawInspector(registry, rig, drawn[mode]), "mode " + std::to_string(mode));
        CHECK_MSG(SceneSerializer::SerializeSnapshot(registry) == before, "mode " + std::to_string(mode) + " wrote something untouched");
        CHECK(drawn[mode] > 500);
        // CONTROL: the comparison sees a change.
        registry.get<CameraRig3DComponent>(rig).priority += 1;
        CHECK(SceneSerializer::SerializeSnapshot(registry) != before);
        CHECK_MSG(!drawInspector(registry, hero, plain), "an entity with no rig");
        CHECK(!registry.all_of<CameraRig3DComponent>(hero));
    }
    CHECK_MSG(drawn[static_cast<int>(CameraRigMode::Rts)] > drawn[static_cast<int>(CameraRigMode::FirstPerson)], "a mode shows the fields it uses");
}

void testUndoTakesARigOutAndBringsItBack() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity rig = makeEntity(registry, "Rig");
    EditHistory history;
    history.Reset(registry);
    registry.emplace<CameraRig3DComponent>(rig);   // what Add Component does
    CHECK(history.CommitIfChanged(registry));
    CHECK(history.Undo(registry));
    CHECK(byTag(registry, "Rig") != entt::null && !registry.all_of<CameraRig3DComponent>(byTag(registry, "Rig")));
    CHECK(history.Redo(registry));
    entt::entity back = byTag(registry, "Rig");
    CHECK(back != entt::null && registry.all_of<CameraRig3DComponent>(back));
    if (back == entt::null || !registry.all_of<CameraRig3DComponent>(back)) return;
    registry.get<CameraRig3DComponent>(back).mode = CameraRigMode::Orbit;
    registry.get<CameraRig3DComponent>(back).distance = 12.5f;
    CHECK(history.CommitIfChanged(registry));
    registry.remove<CameraRig3DComponent>(back);   // what Remove Component does
    CHECK(history.CommitIfChanged(registry));
    CHECK(history.Undo(registry));
    back = byTag(registry, "Rig");
    CHECK(back != entt::null && registry.all_of<CameraRig3DComponent>(back) && registry.get<CameraRig3DComponent>(back).distance == 12.5f &&
          registry.get<CameraRig3DComponent>(back).mode == CameraRigMode::Orbit);
}

// ---- the demo scene ------------------------------------------------------------------------------------------------------------------

constexpr const char* kDemo = "tests/smoke/camerarig3d.scene";
constexpr uint32_t kDemoFrames = 180;

std::string readText(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// The hero walks a loop past a pillar: the follow rig drives the primary camera, the pillar pulls it in while the hero is behind it, and it eases back out.
void testTheDemoSceneRuns() {
    restProcess();
    {
        SimulationHost host(headlessOptions(kDemo));
        host.RunFrames(2);
        entt::registry& registry = host.Registry();
        const entt::entity follow = byTag(registry, "FollowRig");
        const entt::entity camera = byTag(registry, "Main Camera");
        CHECK(follow != entt::null && camera != entt::null);
        if (follow == entt::null || camera == entt::null) return;
        CHECK(CameraRig3DSystem::LiveRig(registry, camera) == follow);
        const float nearBoom = registry.get<CameraRig3DComponent>(follow).state.boom;
        CHECK_MSG(nearBoom < 0.9f, "the pillar pulls the camera in at the start: " + std::to_string(nearBoom));
        host.RunFrames(118);
        const float farBoom = registry.get<CameraRig3DComponent>(follow).state.boom;
        CHECK_MSG(farBoom > 0.99f, "and it eases back out: " + std::to_string(farBoom));
        const glm::vec3 eye = registry.get<CameraComponent>(camera).position;
        const glm::vec3 hero = registry.get<TransformComponent>(byTag(registry, "Hero")).position;
        CHECK_MSG(glm::length(eye - hero) > 4.0f && glm::length(eye - hero) < 9.0f, "the camera follows the hero");
    }
    restProcess();
}

void testAReplayIsHeldToTheRigs() {
    const fs::path folder = scratch("replay");
    const std::string file = (folder / "camerarig3d.replay").string();
    restProcess();
    uint64_t live = 0;
    {
        LaunchOptions options = headlessOptions(kDemo);
        options.recordPath = file;
        options.maxFrames = kDemoFrames;
        SimulationHost host(options);
        host.RunFrames(kDemoFrames);
        live = host.Hash();
        std::ostringstream out;
        host.Finish(out);
    }
    restProcess();
    {
        LaunchOptions options = headlessOptions(kDemo);
        options.replayPath = file;
        SimulationHost host(options);
        host.RunFrames(kDemoFrames);
        std::ostringstream out;
        host.Finish(out);
        CHECK_MSG(!host.Session().Diverged(), "diverged at " + std::to_string(host.Session().DivergedAtTick()));
        CHECK_MSG(out.str().find("Replay reproduced 180 of 180") != std::string::npos, out.str());
        CHECK(host.Hash() == live);
    }
    // CONTROLS: an authored number and the collision switch are in no hash, the camera they move is. Both are caught at the first checkpoint after the rigs start.
    struct Change {
        const char* from;
        const char* to;
    };
    for (const Change change : {Change{"\"Damping\": 0.2", "\"Damping\": 0.25"}, Change{"\"Collision\": true", "\"Collision\": false"}}) {
        const std::string text = with(readText(kDemo), change.from, change.to);
        const fs::path other = folder / "changed.scene";
        {
            std::ofstream out(other, std::ios::binary);
            out << text;
        }
        restProcess();
        LaunchOptions options = headlessOptions(other.string());
        options.replayPath = file;
        SimulationHost host(options);
        host.RunFrames(kDemoFrames);
        CHECK_MSG(host.Session().Diverged(), std::string(change.to) + " did not diverge");
        CHECK_MSG(host.Session().DivergedAtTick() == 60u, std::string(change.to) + " at " + std::to_string(host.Session().DivergedAtTick()));
    }
    restProcess();
    std::error_code ec;
    fs::remove_all(folder, ec);
}

// The follow rig is switched off at tick 60, so the rail rig takes the camera over in a 30-tick blend; a Runtime save at tick 77 is in the middle of it.
void testASaveMidBlendGoesOn() {
    const fs::path folder = scratch("slot");
    sg::WriteOptions write;
    write.mode = sg::SnapshotMode::Runtime;
    write.slot.name = "blend";
    write.slot.savedAt = 1798000000.0;
    sg::RestoreOptions read;
    read.mode = sg::SnapshotMode::Runtime;
    read.recover = false;

    restProcess();
    uint64_t savedHash = 0, midHash = 0, endHash = 0;
    {
        SimulationHost host(headlessOptions(kDemo));
        host.RunFrames(60);
        Activation::SetActive(host.Registry(), byTag(host.Registry(), "FollowRig"), false);
        host.RunFrames(17);
        const CameraRigState& rail = host.Registry().get<CameraRig3DComponent>(byTag(host.Registry(), "RailRig")).state;
        CHECK_MSG(rail.live && rail.blendTick > 0 && rail.blendTick < rail.blendTicks, "the save is in the middle of a blend");
        const sg::WriteResult written = sg::Write(folder, "blend", host.Registry(), write);
        CHECK_MSG(written.ok, written.error);
        savedHash = host.Hash();
        host.RunFrames(3);
        midHash = host.Hash();
        host.RunFrames(100);
        endHash = host.Hash();
    }
    for (const bool nudge : {false, true}) {
        restProcess();
        SimulationHost host(headlessOptions(kDemo));
        const sg::RestoreResult restored = sg::Restore(host.Registry(), folder, "blend", read);
        CHECK_MSG(restored.queued, restored.error);
        host.RunFrames(1);
        if (!nudge) CHECK_MSG(host.Hash() == savedHash, "the restored world hashes as the saved one");
        if (nudge) {
            // CONTROL: the blend four ticks behind is another run while it lasts.
            auto& rail = host.Registry().get<CameraRig3DComponent>(byTag(host.Registry(), "RailRig"));
            rail.state.blendTick -= 4;
        }
        host.RunFrames(3);
        CHECK_MSG(nudge ? host.Hash() != midHash : host.Hash() == midHash, nudge ? "the nudge is seen" : "the restored blend goes on as the saved one");
        if (!nudge) {
            host.RunFrames(100);
            CHECK_MSG(host.Hash() == endHash, "and to the end");
        }
    }
    restProcess();
    std::error_code ec;
    fs::remove_all(folder, ec);
}

// ---- the authored lens of a driven camera is not rewritten by a save --------------------------------------------------------------

// What a scene written now holds, loaded into a fresh world.
void reload(const entt::registry& from, entt::registry& into) {
    const std::string text = SceneSerializer::SerializeSnapshot(const_cast<entt::registry&>(from));
    EntityIds::Attach(into);
    const SerializationResult loaded = SceneSerializer::DeserializeFromString(into, text);
    CHECK_MSG(loaded.ok, loaded.message);
}

void testAGameplaySaveKeepsTheAuthoredLens() {
    // An orthographic zoom does not compound over save and load.
    World w;
    w.cam().projection = CameraComponent::Projection::Orthographic;
    w.cam().orthoHeight = 10.0f;
    const entt::entity rig = w.rig("Rig");
    w.get(rig).mode = CameraRigMode::Orbit;
    w.tick();
    Input::TickInput wheel = axes(0.0f, 0.0f);
    wheel.scroll = 4.0f;
    tickWith(w, wheel);
    CHECK_MSG(std::fabs(w.cam().orthoHeight - 5.0f) < 1e-4f, "CONTROL: zoomed in to half");
    entt::registry back;
    reload(w.registry, back);
    const entt::entity camera = byTag(back, "Camera");
    CHECK_MSG(back.get<CameraComponent>(camera).orthoHeight == 10.0f, std::to_string(back.get<CameraComponent>(camera).orthoHeight));
    restProcess();
    InterpolationSystem::BeginTick(back);
    CameraRig3DSystem::Update(back, kTick);
    InterpolationSystem::EndTick(back);
    CHECK_MSG(back.get<CameraComponent>(camera).orthoHeight == 10.0f, "the first tick after the load does not zoom the zoom");

    // A rig's field of view is not made the camera's own.
    World v;
    const entt::entity lens = v.rig("Rig");
    v.get(lens).fov = 30.0f;
    v.tick();
    CHECK(v.cam().fov == 30.0f);
    entt::registry again;
    reload(v.registry, again);
    CHECK_MSG(again.get<CameraComponent>(byTag(again, "Camera")).fov == 55.0f, std::to_string(again.get<CameraComponent>(byTag(again, "Camera")).fov));

    // A lens the game set itself, on a camera no rig writes, is the game's and is saved.
    World u;
    const entt::entity gone = u.rig("Rig");
    u.get(gone).fov = 30.0f;
    u.tick();
    Activation::SetActive(u.registry, gone, false);
    u.tick();
    u.cam().fov = 70.0f;
    entt::registry third;
    reload(u.registry, third);
    CHECK_MSG(third.get<CameraComponent>(byTag(third, "Camera")).fov == 70.0f, "CONTROL: a value written after the rig is kept");
}

void testARuntimeSaveKeepsTheLensTheCameraHad() {
    const fs::path folder = scratch("lens");
    sg::WriteOptions write;
    write.mode = sg::SnapshotMode::Runtime;
    write.slot.name = "lens";
    write.slot.savedAt = 1798000000.0;
    sg::RestoreOptions read;
    read.mode = sg::SnapshotMode::Runtime;
    read.recover = false;

    restProcess();
    {
        SimulationHost host(headlessOptions(kDemo));
        entt::registry& registry = host.Registry();
        registry.get<CameraRig3DComponent>(byTag(registry, "FollowRig")).fov = 30.0f;
        host.RunFrames(5);
        // Every rig switched off: nothing writes the camera any more, so what it has is what a restore has to put back.
        for (const char* tag : {"FollowRig", "RailRig", "OrbitRig"}) Activation::SetActive(registry, byTag(registry, tag), false);
        host.RunFrames(2);
        const entt::entity camera = byTag(registry, "Main Camera");
        CHECK_MSG(registry.get<CameraComponent>(camera).fov == 30.0f, "CONTROL: the camera holds the rig's field of view");
        registry.remove<InterpolatedCameraComponent>(camera);   // so that only the checkpoint's own record can put it back
        const sg::WriteResult written = sg::Write(folder, "lens", registry, write);
        CHECK_MSG(written.ok, written.error);
    }
    restProcess();
    {
        SimulationHost host(headlessOptions(kDemo));
        const sg::RestoreResult restored = sg::Restore(host.Registry(), folder, "lens", read);
        CHECK_MSG(restored.queued, restored.error);
        host.RunFrames(1);
        const entt::entity camera = byTag(host.Registry(), "Main Camera");
        CHECK_MSG(host.Registry().get<CameraComponent>(camera).fov == 30.0f, std::to_string(host.Registry().get<CameraComponent>(camera).fov));
        const auto* lens = host.Registry().try_get<RiggedCameraComponent>(camera);
        CHECK(lens != nullptr && lens->fov != 30.0f);
        // And a later plain save still writes the camera's own.
        entt::registry later;
        reload(host.Registry(), later);
        CHECK(lens != nullptr && later.get<CameraComponent>(byTag(later, "Main Camera")).fov == lens->fov);
    }
    restProcess();
    std::error_code ec;
    fs::remove_all(folder, ec);
}

// ---- a blend whose goal keeps turning does not flip ---------------------------------------------------------------------------------

// The offset that makes a follow rig look along `yaw` degrees at its pivot, six behind it.
glm::vec3 offsetLooking(float yaw) { return glm::vec3(-std::cos(glm::radians(yaw)) * 6.0f, 2.0f, -std::sin(glm::radians(yaw)) * 6.0f); }

void testABlendKeepsTurningTheSameWay() {
    for (const float way : {1.0f, -1.0f}) {
        World w;
        w.rig("Old");
        w.tick();
        const float from = w.cam().yaw;
        const entt::entity next = w.rig("Next", 1);
        w.get(next).blendTicks = 60;
        w.get(next).blendEase = 0;   // linear
        float goal = from + way * 150.0f;
        float last = from;
        float largest = 0.0f;
        for (int tick = 0; tick < 70; ++tick) {
            // The goal goes through the point opposite where the blend started.
            w.get(next).offset = offsetLooking(goal);
            w.tick();
            largest = std::max(largest, std::fabs(cr::ShortestDegrees(last, w.cam().yaw)));
            last = w.cam().yaw;
            if (tick < 30) goal += way * 2.0f;
        }
        CHECK_MSG(largest < 10.0f, "the largest step of the blend's yaw was " + std::to_string(largest));
        CHECK_MSG(std::fabs(cr::ShortestDegrees(w.cam().yaw, goal)) < 0.01f, "and it ends at the goal");
    }
}

// A checkpoint taken while a blend has turned more than half a circle goes on the same way round.
void testACheckpointKeepsTheWayABlendTurns() {
    const fs::path folder = scratch("turn");
    const fs::path file = folder / "turn.scene";
    {
        World w;
        w.rig("Old");
        const entt::entity next = w.rig("Next", 1);
        w.get(next).blendTicks = 200;
        w.get(next).blendEase = 0;
        Activation::SetActive(w.registry, next, false);
        const SerializationResult written = SceneSerializer::Serialize(w.registry, file.string());
        CHECK_MSG(written.ok, written.message);
    }
    sg::WriteOptions write;
    write.mode = sg::SnapshotMode::Runtime;
    write.slot.name = "turn";
    write.slot.savedAt = 1798000000.0;
    sg::RestoreOptions read;
    read.mode = sg::SnapshotMode::Runtime;
    read.recover = false;

    restProcess();
    float after = 0.0f;
    uint64_t afterHash = 0;
    {
        SimulationHost host(headlessOptions(file.string()));
        entt::registry& registry = host.Registry();
        host.RunFrames(2);
        const entt::entity camera = byTag(registry, "Camera");
        const float from = registry.get<CameraComponent>(camera).yaw;
        Activation::SetActive(registry, byTag(registry, "Next"), true);
        for (int i = 0; i < 30; ++i) {
            registry.get<CameraRig3DComponent>(byTag(registry, "Next")).offset = offsetLooking(from + 150.0f + 2.0f * static_cast<float>(i));
            host.RunFrames(1);
        }
        const CameraRigState& state = registry.get<CameraRig3DComponent>(byTag(registry, "Next")).state;
        CHECK_MSG(state.blendTick < state.blendTicks && std::fabs(state.blendTurn) > 180.0f, "CONTROL: the blend has turned past half a circle");
        const sg::WriteResult written = sg::Write(folder, "turn", registry, write);
        CHECK_MSG(written.ok, written.error);
        host.RunFrames(10);
        after = registry.get<CameraComponent>(camera).yaw;
        afterHash = host.Hash();
    }
    restProcess();
    {
        SimulationHost host(headlessOptions(file.string()));
        const sg::RestoreResult restored = sg::Restore(host.Registry(), folder, "turn", read);
        CHECK_MSG(restored.queued, restored.error);
        host.RunFrames(1);
        host.RunFrames(10);
        const float yaw = host.Registry().get<CameraComponent>(byTag(host.Registry(), "Camera")).yaw;
        CHECK_MSG(bits(yaw) == bits(after), std::to_string(yaw) + " against " + std::to_string(after));
        CHECK(host.Hash() == afterHash);
    }
    restProcess();
    std::error_code ec;
    fs::remove_all(folder, ec);
}

// A cut asked for and not made yet is in a checkpoint: the restored run cuts too.
void testACheckpointKeepsACutThatIsWaiting() {
    const fs::path folder = scratch("cut");
    const fs::path file = folder / "cut.scene";
    {
        World w;
        w.rig("First");
        const entt::entity elsewhere = makeEntity(w.registry, "Elsewhere", {100, 0, 0});
        const entt::entity next = w.rig("Next", -1);
        w.get(next).target = ref(w.registry, elsewhere);
        w.get(next).blendTicks = 30;
        const SerializationResult written = SceneSerializer::Serialize(w.registry, file.string());
        CHECK_MSG(written.ok, written.message);
    }
    sg::WriteOptions write;
    write.mode = sg::SnapshotMode::Runtime;
    write.slot.name = "cut";
    write.slot.savedAt = 1798000000.0;
    sg::RestoreOptions read;
    read.mode = sg::SnapshotMode::Runtime;
    read.recover = false;

    restProcess();
    glm::vec3 after(0.0f);
    uint64_t afterHash = 0;
    {
        SimulationHost host(headlessOptions(file.string()));
        entt::registry& registry = host.Registry();
        host.RunFrames(2);
        const entt::entity camera = byTag(registry, "Camera");
        registry.get<CameraRig3DComponent>(byTag(registry, "Next")).priority = 10;
        CHECK(CameraRig3DSystem::Cut(registry, camera));
        const sg::WriteResult written = sg::Write(folder, "cut", registry, write);
        CHECK_MSG(written.ok, written.error);
        host.RunFrames(1);
        after = registry.get<CameraComponent>(camera).position;
        afterHash = host.Hash();
        CHECK_MSG(gap(after, {100, 3, 6}) < 1e-4f, std::to_string(after.x));
    }
    restProcess();
    {
        SimulationHost host(headlessOptions(file.string()));
        const sg::RestoreResult restored = sg::Restore(host.Registry(), folder, "cut", read);
        CHECK_MSG(restored.queued, restored.error);
        host.RunFrames(2);   // the first applies the slot
        CHECK_MSG(sameBits(host.Registry().get<CameraComponent>(byTag(host.Registry(), "Camera")).position, after),
                  std::to_string(host.Registry().get<CameraComponent>(byTag(host.Registry(), "Camera")).position.x));
        CHECK(host.Hash() == afterHash);
    }
    restProcess();
    std::error_code ec;
    fs::remove_all(folder, ec);
}

// The confined pointer is the process's and not in a checkpoint: a restore asks for it again for the rig that asked for it.
void testACheckpointAsksForTheConfinedPointerAgain() {
    const fs::path folder = scratch("pointer");
    const fs::path file = folder / "strategy.scene";
    const fs::path menu = folder / "menu.scene";
    {
        World w;
        const entt::entity rig = w.rig("Rig");
        w.get(rig).mode = CameraRigMode::Rts;
        w.get(rig).confinePointer = true;
        CHECK(SceneSerializer::Serialize(w.registry, file.string()).ok);
        World m;
        CHECK(SceneSerializer::Serialize(m.registry, menu.string()).ok);
    }
    sg::WriteOptions write;
    write.mode = sg::SnapshotMode::Runtime;
    write.slot.name = "pointer";
    write.slot.savedAt = 1798000000.0;
    sg::RestoreOptions read;
    read.mode = sg::SnapshotMode::Runtime;
    read.recover = false;

    restProcess();
    {
        SimulationHost host(headlessOptions(file.string()));
        host.RunFrames(2);
        CHECK(Input::RequestedCursorMode() == CursorMode::Confined);
        const sg::WriteResult written = sg::Write(folder, "pointer", host.Registry(), write);
        CHECK_MSG(written.ok, written.error);
    }
    restProcess();
    Input::SetCursorMode(CursorMode::Normal);
    {
        SimulationHost host(headlessOptions(menu.string()));
        host.RunFrames(2);
        CHECK_MSG(Input::RequestedCursorMode() == CursorMode::Normal, "CONTROL: the menu asks for nothing");
        const sg::RestoreResult restored = sg::Restore(host.Registry(), folder, "pointer", read);
        CHECK_MSG(restored.queued, restored.error);
        host.RunFrames(3);
        CHECK(Input::RequestedCursorMode() == CursorMode::Confined);
    }
    Input::SetCursorMode(CursorMode::Normal);
    restProcess();
    std::error_code ec;
    fs::remove_all(folder, ec);
}

void runTests() {
    testTheMathsIsTheCameras();
    testLookingAt();
    testBlendingPoses();
    testTheEdgeAndTheBounds();
    testTheSceneKeepsARig();
    testAFileIsNotTrusted();
    testSceneSwitchSeesTheReferences();
    testTheHashSeesARig();
    testFollowTracksATarget();
    testFollowYawTurnsTheOffset();
    testTheRigReadsAFollowersFacing();
    testAnUnreadableTargetHolds();
    testTheWinnerAndTheBlend();
    testTiesInactiveAndDestroyedRigs();
    testTraumaGoesWithTheCamera();
    testAShakeEnds();
    testACutSnaps();
    testACutSurvivesAChangeOfRig();
    testAnUnriggedCameraKeepsItsBits();
    testTheDriverStepsTheRig();
    testOrbit();
    testOrbitZoomsAnOrthographicCamera();
    testAnOrthographicZoomNeverReachesNothing();
    testRtsPansZoomsAndRotates();
    testRtsBoundsFocusAndPointer();
    testRtsConfinesThePointer();
    testFirstPersonRidesTheTarget();
    testFirstPersonComposesWithTheAim();
    testTheRailTracksTheTarget();
    testTheRailAdvances();
    testAWallPullsTheCameraIn();
    testWhatPushesTheCameraAndWhatDoesNot();
    testAPushThroughTheGroundTheTargetStandsOn();
    testAWallBesideTheBoomDoesNotCollapseIt();
    testTheCharacterTheTargetIsPartOfDoesNotPush();
    testWhichModesPushIn();
    testShakeIsPresentationOnly();
    testTheInspectorChangesNothingUntouched();
    testUndoTakesARigOutAndBringsItBack();
    testTheDemoSceneRuns();
    testAReplayIsHeldToTheRigs();
    testASaveMidBlendGoesOn();
    testAGameplaySaveKeepsTheAuthoredLens();
    testARuntimeSaveKeepsTheLensTheCameraHad();
    testABlendKeepsTurningTheSameWay();
    testACheckpointKeepsTheWayABlendTurns();
    testACheckpointKeepsACutThatIsWaiting();
    testACheckpointAsksForTheConfinedPointerAgain();
}

}   // namespace

TEST_MAIN("test_camerarig3d", 580)
