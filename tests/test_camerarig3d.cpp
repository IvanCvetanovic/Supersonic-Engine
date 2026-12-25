// THE 3D CAMERA RIG (HU18, core/CameraRig3D.hpp, core/CameraRig3DSystem.hpp): the maths, the scene, the tick, the blends, the push-in and the picture. No window and no
// device.

#include "TestHarness.hpp"

#include "core/CameraRig3D.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/PlayerAim.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SceneSwitch.hpp"
#include "core/SplineComponents.hpp"
#include "core/StateHash.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

using namespace Supersonic;
namespace cr = Supersonic::CameraRig3D;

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
    CHECK(StateHash::Compute(registry) != rigged);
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
}

}   // namespace

TEST_MAIN("test_camerarig3d", 1)
