// A PLAYER'S VIEW ON THE REAL WINDOW: a room with a metal, a dirt and a concrete wall, a pillar and a lamp; a walking body with PlayerAimSystem, a recoil pattern and the camera
// feel; a weapon on its own render layer drawn by a second camera that keeps the colour and clears the depth, with view sway; shots that are projectiles with a muzzle flash,
// shell casings and the surfaces' impacts and decals; and a scope that is a third camera's picture in a round frame. The app is a PACKAGED game (the HUD draws in the window and the
// layer's tick runs) whose world the layer builds in OnAttach. Not a suite and it asserts no time: test_playeraim, test_charactercontroller, test_camerarig3d and test_projectiles
// hold what the calls compute; this is for a person's eyes and hands (docs/planning/2026-12-05-local-testing-queue.md).
//
//   mouse or right stick   look (run with --cursor-mode locked)            left button or right bumper   fire (held: automatic)
//   WASD or left stick     walk; Left Shift faster                        right button or left bumper   the scope
//   P / Escape / Start     pause                                          I invert pitch      V view sway      O the weapon clips into walls (its second camera off the depth clear, with the world camera's planes)
//   L                      decals go at 6 m or not at all (DecalSettings::maxDistance)
//
// Environment: SUPERSONIC_PLAYER_HOST_AUTO=1 (walks, turns and fires from the tick's count, so that a run with no hands shows it), _INTERPOLATE=1 (the camera has an
// InterpolatedCameraComponent), _RIG=1 (the camera is driven by a FirstPerson camera rig aimed at the body; a shot's kick is the rig's trauma too). One `[PlayerHost]`
// line when the run ends.
//
//   build/tests/player_view_host --cursor-mode locked --window 1280x720

#include "core/CameraFeel.hpp"
#include "core/CameraRig3D.hpp"
#include "core/CameraRig3DSystem.hpp"
#include "core/CharacterController.hpp"
#include "core/Components.hpp"
#include "core/Decals.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/GameRuntime.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/PlayerAim.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/SupersonicApp.hpp"
#include "core/TimeControl.hpp"
#include "core/ViewSway.hpp"
#include "core/WeaponEffects.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <memory>
#include <string>
#include <tuple>

using namespace Supersonic;

namespace {

constexpr uint32_t kWeaponLayer = 2u;     // bit 1: what only the second camera draws
constexpr uint32_t kPlayerBody = 1u << 5;  // the body's own collider, which the shots do not see
constexpr uint32_t kFireEvery = 6;         // ticks between two shots of a held trigger: ten a second
constexpr float kEye = 0.7f;               // above the body's middle
constexpr float kMuzzleSpeed = 60.0f;
constexpr float kWeaponNear = 0.03f;       // the weapon camera's own planes, good while it clears the depth and compares only with itself
constexpr float kWeaponFar = 10.0f;

// getenv is what MSVC calls unsafe (C4996, an error under /WX), so the Windows branch asks the other way.
std::string envText(const char* name) {
#ifdef _WIN32
    std::string out;
    char* text = nullptr;
    size_t length = 0;
    if (_dupenv_s(&text, &length, name) == 0 && text != nullptr) out = text;
    std::free(text);
    return out;
#else
    const char* text = std::getenv(name);
    return text != nullptr ? text : "";
#endif
}

bool flag(const char* name) { return envText(name) == "1"; }

class PlayerHostLayer final : public EngineLayer {
public:
    const char* Name() const override { return "PlayerHost"; }

    void OnAttach(entt::registry& registry) override {
        m_auto = flag("SUPERSONIC_PLAYER_HOST_AUTO");
        m_rig = flag("SUPERSONIC_PLAYER_HOST_RIG");
        room(registry);

        m_body = spawn(registry, "Body", {0.0f, 0.95f, 5.0f});
        RigidBodyComponent body;
        body.isKinematic = true;
        body.useGravity = false;
        registry.emplace<RigidBodyComponent>(m_body, body);
        CapsuleColliderComponent capsule;
        capsule.radius = 0.35f;
        capsule.height = 1.8f;
        capsule.layer = kPlayerBody;
        registry.emplace<CapsuleColliderComponent>(m_body, capsule);
        registry.emplace<CharacterControllerComponent>(m_body);

        m_camera = spawn(registry, "Player Camera", {0.0f, 1.65f, 5.0f});
        CameraComponent lens;
        lens.position = {0.0f, 1.65f, 5.0f};
        lens.fov = 65.0f;
        lens.isPrimary = true;
        lens.flyControlsEnabled = false;
        lens.renderLayerMask = kAllRenderLayers & ~kWeaponLayer;
        lens.updateCameraVectors();
        registry.emplace<CameraComponent>(m_camera, lens);
        PlayerAimSystem::Attach(registry, m_camera);
        RecoilComponent recoil;
        recoil.pattern = {{0.0f, 0.020f}, {0.003f, 0.018f}, {-0.004f, 0.015f}, {-0.009f, 0.011f}, {0.006f, 0.010f}, {0.012f, 0.008f}};
        registry.emplace<RecoilComponent>(m_camera, recoil);
        registry.emplace<CameraFeelComponent>(m_camera);
        if (flag("SUPERSONIC_PLAYER_HOST_INTERPOLATE")) registry.emplace<InterpolatedCameraComponent>(m_camera);
        if (m_rig) firstPersonRig(registry);

        weapon(registry);
        scope(registry);
        hud(registry);
    }

    void OnFixedUpdate(entt::registry& registry, float dt) override {
        ++m_tick;
        const bool fire = m_auto ? autoFiring() : Input::IsDown("Fire");
        if (m_cooldown > 0) --m_cooldown;
        if (fire && m_cooldown == 0) shoot(registry);
        if (m_auto) {
            auto& aim = registry.get<PlayerAimComponent>(m_camera);
            PlayerAimSystem::Look(aim, m_tick % 360 < 180 ? 0.004f : -0.004f, 0.0f);
        }
        PlayerAimSystem::Update(registry, dt);
        walk(registry, dt);
        CameraFeelSystem::Step(registry, dt);
        holdWeapon(registry);
    }

    void OnUpdate(entt::registry& registry, float) override {
        auto& dial = TimeControl::Get(registry);
        if (Input::WasPressed("Pause") || Input::WasKeyPressed(Key::P)) dial.SetPaused(!dial.paused);
        if (Input::WasKeyPressed(Key::I)) {
            auto& aim = registry.get<PlayerAimComponent>(m_camera);
            aim.invertPitch = !aim.invertPitch;
        }
        if (Input::WasKeyPressed(Key::V)) {
            auto& sway = registry.get<ViewSwayComponent>(m_overlay);
            const bool off = sway.lookLag > 0.0f || sway.moveLag > 0.0f;
            sway.lookLag = off ? 0.0f : ViewSwayComponent{}.lookLag;
            sway.moveLag = off ? 0.0f : ViewSwayComponent{}.moveLag;
        }
        if (Input::WasKeyPressed(Key::O)) {
            auto& overlay = registry.get<CameraComponent>(m_overlay);
            const auto& world = registry.get<CameraComponent>(m_camera);
            const bool intoWorld = overlay.clearMode == CameraClearMode::DepthOnly;
            overlay.clearMode = intoWorld ? CameraClearMode::None : CameraClearMode::DepthOnly;
            // With the depth kept, the weapon is tested against the world's, and depths compare only under the same near and far planes.
            overlay.nearPlane = intoWorld ? world.nearPlane : kWeaponNear;
            overlay.farPlane = intoWorld ? world.farPlane : kWeaponFar;
        }
        if (Input::WasKeyPressed(Key::L)) {
            auto& settings = DecalPool::For(registry).settings;
            settings.maxDistance = settings.maxDistance > 0.0f ? 0.0f : 6.0f;
        }
        const bool scoped = (m_auto && autoScoped()) || Input::IsDown("AltFire");
        registry.get<CameraComponent>(m_scope).enabled = scoped;
        for (entt::entity e : {m_scopeImage, m_scopeRing}) {
            if (auto* image = registry.try_get<UIImageComponent>(e)) image->visible = scoped;
            if (auto* shape = registry.try_get<UIShapeComponent>(e)) shape->visible = scoped;
        }
        status(registry);
    }

    void OnDetach(entt::registry& registry) override {
        const auto& body = registry.get<TransformComponent>(m_body);
        const auto& aim = registry.get<PlayerAimComponent>(m_camera);
        std::printf("[PlayerHost] ticks=%llu shots=%u body=%.2f,%.2f,%.2f yaw=%.3f pitch=%.3f decals=%zu rig=%d\n", static_cast<unsigned long long>(m_tick), m_shots,
                    body.position.x, body.position.y, body.position.z, aim.yaw, aim.pitch, DecalPool::For(registry).Live(), m_rig ? 1 : 0);
        std::fflush(stdout);
    }

private:
    bool autoFiring() const { return m_tick >= 30 && (m_tick / 90) % 2 == 0; }
    bool autoScoped() const { return (m_tick / 240) % 2 == 1; }

    static entt::entity spawn(entt::registry& registry, const char* name, const glm::vec3& position) {
        const entt::entity e = registry.create();
        registry.emplace<TagComponent>(e, TagComponent{name});
        registry.emplace<TransformComponent>(e).position = position;
        return e;
    }

    static entt::entity box(entt::registry& registry, const char* name, const glm::vec3& centre, const glm::vec3& size, const glm::vec3& colour, SurfaceId surface) {
        const entt::entity e = spawn(registry, name, centre);
        registry.get<TransformComponent>(e).scale = size;
        registry.emplace<MeshComponent>(e).primitiveType = "Cube";
        registry.emplace<RenderableComponent>(e);
        registry.emplace<MaterialComponent>(e).albedoColor = glm::vec4(colour, 1.0f);
        registry.emplace<BoxColliderComponent>(e);
        registry.emplace<PhysicsMaterialComponent>(e).surface = surface;
        return e;
    }

    static void room(entt::registry& registry) {
        box(registry, "Floor", {0.0f, -0.5f, 0.0f}, {18.0f, 1.0f, 18.0f}, {0.35f, 0.35f, 0.37f}, 3);
        box(registry, "Metal Wall", {-4.5f, 1.5f, -6.0f}, {4.4f, 3.0f, 0.5f}, {0.55f, 0.60f, 0.68f}, 1);
        box(registry, "Dirt Bank", {0.0f, 1.5f, -6.0f}, {4.4f, 3.0f, 0.5f}, {0.50f, 0.36f, 0.22f}, 2);
        box(registry, "Concrete Wall", {4.5f, 1.5f, -6.0f}, {4.4f, 3.0f, 0.5f}, {0.66f, 0.66f, 0.62f}, 3);
        box(registry, "West", {-8.0f, 1.5f, 0.0f}, {0.5f, 3.0f, 14.0f}, {0.45f, 0.45f, 0.50f}, 3);
        box(registry, "East", {8.0f, 1.5f, 0.0f}, {0.5f, 3.0f, 14.0f}, {0.45f, 0.45f, 0.50f}, 3);
        box(registry, "Pillar", {2.0f, 1.5f, 0.0f}, {0.8f, 3.0f, 0.8f}, {0.75f, 0.70f, 0.55f}, 3);
        LightComponent sun;
        sun.direction = {0.3f, 1.0f, 0.5f};
        sun.intensity = 0.6f;
        registry.emplace<LightComponent>(spawn(registry, "Sun", {0.0f, 8.0f, 0.0f}), sun);
        LightComponent lamp;
        lamp.type = 1;
        lamp.color = {1.0f, 0.55f, 0.2f};
        lamp.intensity = 3.0f;
        lamp.range = 6.0f;
        registry.emplace<LightComponent>(spawn(registry, "Lamp", {-4.0f, 2.3f, 0.0f}), lamp);
        box(registry, "Lamp Post", {-4.0f, 1.1f, 0.0f}, {0.15f, 2.2f, 0.15f}, {0.2f, 0.2f, 0.2f}, 1);
    }

    void firstPersonRig(entt::registry& registry) {
        const entt::entity rigEntity = spawn(registry, "Rig", {0.0f, 0.0f, 0.0f});
        CameraRig3DComponent rig;
        rig.mode = CameraRigMode::FirstPerson;
        rig.camera.id = EntityIds::Assign(registry, m_camera);
        rig.target.id = EntityIds::Assign(registry, m_body);
        rig.lookOffset = {0.0f, kEye, 0.0f};
        rig.blendTicks = 0;
        rig.readsInput = false;
        registry.emplace<CameraRig3DComponent>(rigEntity, rig);
    }

    // The weapon hangs from two empties, a yaw then a pitch, placed each tick at the camera: a transform turns by X after Y, so one empty could not do both.
    void weapon(entt::registry& registry) {
        m_yaw = spawn(registry, "Weapon Yaw", {0.0f, 1.65f, 5.0f});
        m_pitch = spawn(registry, "Weapon Pitch", glm::vec3(0.0f));
        registry.emplace<HierarchyComponent>(m_pitch, HierarchyComponent{m_yaw});
        for (const auto& [name, at, size, colour] : {std::tuple{"Weapon", glm::vec3(0.17f, -0.15f, -0.6f), glm::vec3(0.05f, 0.065f, 0.4f), glm::vec3(0.12f, 0.13f, 0.15f)},
                                                    std::tuple{"Grip", glm::vec3(0.17f, -0.23f, -0.45f), glm::vec3(0.045f, 0.11f, 0.06f), glm::vec3(0.45f, 0.28f, 0.14f)}}) {
            const entt::entity part = spawn(registry, name, at);
            registry.get<TransformComponent>(part).scale = size;
            registry.emplace<HierarchyComponent>(part, HierarchyComponent{m_pitch});
            registry.emplace<MeshComponent>(part).primitiveType = "Cube";
            auto& renderable = registry.emplace<RenderableComponent>(part);
            renderable.renderLayers = kWeaponLayer;
            registry.emplace<MaterialComponent>(part).albedoColor = glm::vec4(colour, 1.0f);
        }
        m_overlay = spawn(registry, "Weapon Camera", {0.0f, 1.65f, 5.0f});
        CameraComponent lens;
        lens.fov = 55.0f;
        lens.nearPlane = kWeaponNear;
        lens.farPlane = kWeaponFar;
        lens.isPrimary = false;
        lens.flyControlsEnabled = false;
        lens.renderLayerMask = kWeaponLayer;
        lens.clearMode = CameraClearMode::DepthOnly;
        registry.emplace<CameraComponent>(m_overlay, lens);
        registry.emplace<ViewSwayComponent>(m_overlay);
    }

    void scope(entt::registry& registry) {
        m_scope = spawn(registry, "Scope Camera", {0.0f, 1.65f, 5.0f});
        CameraComponent lens;
        lens.fov = 14.0f;
        lens.isPrimary = false;
        lens.flyControlsEnabled = false;
        lens.renderLayerMask = kAllRenderLayers & ~kWeaponLayer;
        lens.targetTexture = "scope";
        lens.targetWidth = 384;
        lens.targetHeight = 384;
        lens.targetFollowsMain = true;
        lens.enabled = false;
        registry.emplace<CameraComponent>(m_scope, lens);
    }

    void hud(entt::registry& registry) {
        m_scopeImage = registry.create();
        UIImageComponent image;
        image.anchor = UIAnchor::Center;
        image.offset = {0.0f, 0.0f};
        image.size = {520.0f, 520.0f};
        image.cornerRadius = 260.0f;   // round
        image.path = "rt:scope";
        image.visible = false;
        registry.emplace<UIImageComponent>(m_scopeImage, image);
        m_scopeRing = shape(registry, UIShapeComponent::Kind::Ring, 260.0f, 14.0f, {0.02f, 0.02f, 0.02f, 1.0f});
        registry.get<UIShapeComponent>(m_scopeRing).visible = false;
        shape(registry, UIShapeComponent::Kind::Disc, 3.0f, 1.0f, {1.0f, 0.95f, 0.6f, 0.95f});

        UITextComponent help;
        help.offset = {24.0f, 20.0f};
        help.fontSize = 18.0f;
        help.text = "Mouse/stick look (--cursor-mode locked)  WASD walk, Shift faster  LMB/RB fire  RMB/LB scope\n"
                    "P/Esc/Start pause  I invert  V view sway  O weapon clips  L decals at 6 m";
        registry.emplace<UITextComponent>(registry.create(), help);
        m_status = registry.create();
        UITextComponent line;
        line.anchor = UIAnchor::BottomLeft;
        line.offset = {24.0f, 20.0f};
        line.fontSize = 18.0f;
        registry.emplace<UITextComponent>(m_status, line);
    }

    static entt::entity shape(entt::registry& registry, UIShapeComponent::Kind kind, float radius, float thickness, const glm::vec4& colour) {
        const entt::entity e = registry.create();
        UIShapeComponent ui;
        ui.kind = kind;
        ui.worldSpace = false;
        ui.anchor = UIAnchor::Center;
        ui.radius = radius;
        ui.thickness = thickness;
        ui.segments = 64;
        ui.color = colour;
        registry.emplace<UIShapeComponent>(e, ui);
        return e;
    }

    void walk(entt::registry& registry, float dt) {
        const float yaw = registry.get<PlayerAimComponent>(m_camera).yaw;
        const glm::vec3 forward = PlayerAim::Forward(yaw, 0.0f);
        const glm::vec3 right = glm::normalize(glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
        glm::vec2 move = Input::GetVector("MoveX", "MoveY");
        if (m_auto) move = glm::vec2(m_tick % 480 < 240 ? 0.5f : -0.5f, m_tick % 480 < 120 ? 1.0f : 0.0f);
        const float speed = Input::IsDown("Sprint") ? 5.5f : 3.0f;
        const glm::vec3 wanted = (forward * move.y + right * move.x) * speed + glm::vec3(0.0f, -3.0f, 0.0f);
        const glm::vec3 moved = CharacterController::Move(registry, m_body, wanted, dt).moved;
        CameraFeelSystem::Walk(registry, m_camera, glm::length(glm::vec2(moved.x, moved.z)));
        const glm::vec3 eye = registry.get<TransformComponent>(m_body).position + glm::vec3(0.0f, kEye, 0.0f);
        if (!m_rig) registry.get<CameraComponent>(m_camera).position = eye;
    }

    void holdWeapon(entt::registry& registry) {
        const CameraComponent& camera = registry.get<CameraComponent>(m_camera);
        auto& yaw = registry.get<TransformComponent>(m_yaw);
        yaw.position = camera.position;
        yaw.rotation = glm::vec3(0.0f, glm::radians(-(camera.yaw + 90.0f)), 0.0f);
        registry.get<TransformComponent>(m_pitch).rotation = glm::vec3(glm::radians(camera.pitch), 0.0f, 0.0f);
        for (entt::entity e : {m_overlay, m_scope}) {
            auto& other = registry.get<CameraComponent>(e);
            other.position = camera.position;
            other.yaw = camera.yaw;
            other.pitch = camera.pitch;
            other.updateCameraVectors();
        }
    }

    // A projectile from the muzzle towards the point the view looks at 30 m off, with a flash, a casing and whatever the struck surface says.
    void shoot(entt::registry& registry) {
        const CameraComponent& camera = registry.get<CameraComponent>(m_camera);
        glm::vec3 aimed;
        if (!PlayerAimSystem::Spread(registry, m_camera, 0.006f, aimed)) return;
        const glm::vec3 muzzle = camera.position + camera.front * 0.82f + camera.right * 0.17f - camera.up * 0.15f;
        const glm::vec3 velocity = glm::normalize(camera.position + aimed * 30.0f - muzzle) * kMuzzleSpeed;

        const entt::entity shot = spawn(registry, "Shot", muzzle);
        ProjectileComponent projectile;
        projectile.velocity = velocity;
        projectile.gravityScale = 0.0f;
        projectile.radius = 0.02f;
        projectile.lifetimeTicks = 90;
        projectile.layerMask = ~kPlayerBody;
        projectile.pushMass = 0.05f;
        registry.emplace<ProjectileComponent>(shot, projectile);
        WeaponFeedbackComponent feedback;
        feedback.muzzlePrefab = "assets/prefabs/weapons/muzzle_flash.prefab";
        feedback.surfaceTable = "assets/materials/weapons.surfaces";
        feedback.casingPrefab = "assets/prefabs/weapons/casing.prefab";
        registry.emplace<WeaponFeedbackComponent>(shot, feedback);

        PlayerAimSystem::Fire(registry, m_camera);
        CameraFeelSystem::AddTrauma(registry, m_camera, 0.25f);
        CameraFeelSystem::AddFovKick(registry, m_camera, 1.5f);
        if (m_rig) CameraRig3DSystem::AddTrauma(registry, m_camera, 0.2f);
        ++m_shots;
        m_cooldown = kFireEvery;
    }

    void status(entt::registry& registry) {
        const auto& settings = DecalPool::For(registry).settings;
        const auto& overlay = registry.get<CameraComponent>(m_overlay);
        registry.get<UITextComponent>(m_status).text = "shots " + std::to_string(m_shots) + "   decals go at " +
            (settings.maxDistance > 0.0f ? "6 m" : "no distance") + "   weapon " + (overlay.clearMode == CameraClearMode::DepthOnly ? "over the world" : "in the world") +
            (TimeControl::Get(registry).paused ? "   PAUSED" : "");
    }

    bool m_auto{false};
    bool m_rig{false};
    uint64_t m_tick{0};
    uint32_t m_cooldown{0};
    uint32_t m_shots{0};
    entt::entity m_body{entt::null};
    entt::entity m_camera{entt::null};
    entt::entity m_yaw{entt::null};
    entt::entity m_pitch{entt::null};
    entt::entity m_overlay{entt::null};
    entt::entity m_scope{entt::null};
    entt::entity m_scopeImage{entt::null};
    entt::entity m_scopeRing{entt::null};
    entt::entity m_status{entt::null};
};

}  // namespace

int main(int argc, char** argv) {
    const LaunchOptions options = LaunchOptions::Parse(argc, argv);
    if (!options.error.empty() || options.headless) {
        std::fprintf(stderr, "[Host] %s\n", options.headless ? "this host draws a window; --headless does not apply to it" : options.error.c_str());
        return 2;
    }
    GameManifest manifest;
    manifest.isGame = true;
    manifest.startupScene.clear();
    manifest.title = "Player view";
    try {
        SupersonicApp app(options, &manifest);
        app.PushLayer(std::make_unique<PlayerHostLayer>());
        app.Run();
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[Host] fatal: %s\n", error.what());
        return 1;
    }
}
