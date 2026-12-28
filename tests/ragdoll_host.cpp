// RAGDOLLS ON THE REAL WINDOW (HP8, rows BK.HP8.02 to .05 of docs/planning/2026-12-05-local-testing-queue.md): a lit floor that is a floor collider (not the world ground
// plane), a humanoid (tests/fixtures/humanoid, tools/make_humanoid.py) walking in place under a Simulated animator, and keys that push it over, let one limb or the upper body
// go limp while the legs walk, stand it up again, kill it mid-flinch with a 0.3 s blend, put a character controller's capsule on a parent of it, drop ten or twenty ragdolls,
// switch RagdollSettings::keepLimbsOutOfLevel, and write its ragdoll definition to a file that can be edited while it runs. The app is a PACKAGED game whose world the layer
// builds in OnAttach. Not a suite and it asserts no time: test_ragdoll, test_hitboxes and test_simanimation hold what the calls compute; this is for a person's eyes.
//
// Run from the repository root (the model is found relative to it):
//   build/tests/ragdoll_host --window 1280x720            (Windows: build\tests\Release\ragdoll_host.exe --window 1280x720)
//
//   1  push it over (the direction changes each time)         H  the same, twice as hard
//   2  the left arm limp (from upperarm.L), legs walking       3  the upper body limp (from spine), legs walking
//   4  let go (RagdollSystem::Deactivate): back to the walk    5  flinch, then die: a whole ragdoll with blendSeconds 0.3
//   F  the flinch alone, then back to the walk                 6  character controller: its capsule on a parent of the model (again: off)
//   7  drop ten ragdolls in a few seconds    8  drop twenty    0  start over (every ragdoll gone, the figure walking)
//   L  keepLimbsOutOfLevel on and off                          G  use the definition file beside the model (writes it first), or the generated one
//   C  a narrow corridor    K  stand it on a moving lift       B  collider outlines    Z  quarter speed    P  pause
//   camera: hold the right mouse button to look; W A S D, Space and Left Shift move
//
// Environment: SUPERSONIC_RAGDOLL_HOST_AUTO=1 does all of the above from the tick's count, for an unattended run (`--hidden --fixed-step --frames 2900`; its G writes to
// the temporary folder and not beside the model). One `[RagdollHost]` line when the run ends: lengths in centimetres, times in seconds and milliseconds (the physics
// time is of one 60 Hz tick: a frame that ran none, as most do on a faster display, is not counted).

#include "core/AnimationLibrary.hpp"
#include "core/CharacterController.hpp"
#include "core/Components.hpp"
#include "core/DebugDraw.hpp"
#include "core/EngineLayer.hpp"
#include "core/GameRuntime.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/Profiler.hpp"
#include "core/Ragdoll.hpp"
#include "core/RagdollSystem.hpp"
#include "core/SimAnimator.hpp"
#include "core/SupersonicApp.hpp"
#include "core/TimeControl.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

using namespace Supersonic;

namespace {

constexpr const char* kModel = "tests/fixtures/humanoid/humanoid.gltf";
constexpr float kCapsuleHeight = 1.8f;
constexpr float kCapsuleRadius = 0.3f;
constexpr float kCapsuleSkin = 0.02f;        // CharacterControllerComponent's default skinWidth: the capsule floats this far above its floor
constexpr uint64_t kFlinchTicks = 36;        // the Flinch clip, 0.6 s
constexpr uint64_t kDieAfter = 6;            // a kill lands this long into the flinch
constexpr float kBlend = 0.3f;
constexpr uint64_t kRestedTicks = 90;        // a whole ragdoll that lived this long counts for the resting numbers
constexpr float kImpulse = 60.0f;            // N s, at the chest: a firm shove. H pushes twice as hard
constexpr float kLiftSize = 4.2f;            // wide enough that a figure pushed from its middle does not hang over the edge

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

enum class Act { Push, HardPush, ArmLimp, UpperLimp, LetGo, Die, Flinch, Capsule, Ten, Twenty, Reset, Limbs, Definition, Corridor, Lift, Colliders };

struct KeyBinding {
    const char* action;
    int key;
    Act act;
};

const KeyBinding kKeys[] = {
    {"Ragdoll.Push", Key::Num1, Act::Push},          {"Ragdoll.Hard", Key::H, Act::HardPush},       {"Ragdoll.Arm", Key::Num2, Act::ArmLimp},
    {"Ragdoll.Upper", Key::Num3, Act::UpperLimp},    {"Ragdoll.LetGo", Key::Num4, Act::LetGo},      {"Ragdoll.Die", Key::Num5, Act::Die},
    {"Ragdoll.Flinch", Key::F, Act::Flinch},         {"Ragdoll.Capsule", Key::Num6, Act::Capsule},  {"Ragdoll.Ten", Key::Num7, Act::Ten},
    {"Ragdoll.Twenty", Key::Num8, Act::Twenty},      {"Ragdoll.Reset", Key::Num0, Act::Reset},      {"Ragdoll.Limbs", Key::L, Act::Limbs},
    {"Ragdoll.Definition", Key::G, Act::Definition}, {"Ragdoll.Corridor", Key::C, Act::Corridor},   {"Ragdoll.Lift", Key::K, Act::Lift},
    {"Ragdoll.Colliders", Key::B, Act::Colliders},
};

// The unattended run: what is pressed at which tick.
struct Step {
    uint64_t tick;
    Act act;
};

const Step kScript[] = {
    // BK.HP8.05: an arm and the upper body limp while the legs walk, letting go, and dying mid-flinch.
    {90, Act::ArmLimp}, {210, Act::LetGo}, {240, Act::UpperLimp}, {360, Act::LetGo},
    // BK.HP8.02: pushed over.
    {390, Act::Push}, {660, Act::Reset}, {690, Act::Die}, {930, Act::Reset},
    // The same with the capsule on a parent of the model.
    {950, Act::Capsule}, {1010, Act::ArmLimp}, {1190, Act::LetGo}, {1200, Act::Die}, {1380, Act::Reset}, {1390, Act::Capsule},
    // keepLimbsOutOfLevel on, on the floor, the lift and the corridor.
    {1400, Act::Limbs}, {1420, Act::HardPush}, {1600, Act::Reset}, {1610, Act::Lift}, {1700, Act::Push}, {1900, Act::Reset}, {1910, Act::Lift},
    {1920, Act::Corridor}, {1980, Act::Push}, {2160, Act::Reset}, {2170, Act::Corridor}, {2180, Act::Limbs},
    // BK.HP8.03: the definition written and read back.
    {2200, Act::Definition}, {2230, Act::Push}, {2380, Act::Reset}, {2390, Act::Definition},
    // BK.HP8.04: ten, then twenty.
    {2420, Act::Ten}, {2660, Act::Twenty},
};

class RagdollHostLayer final : public EngineLayer {
public:
    const char* Name() const override { return "RagdollHost"; }

    void OnAttach(entt::registry& registry) override {
        m_auto = envText("SUPERSONIC_RAGDOLL_HOST_AUTO") == "1";
        registry.ctx().emplace<RagdollSettings>();
        for (const KeyBinding& binding : kKeys) Input::BindActionKey(binding.action, binding.key);
        floorAndLights(registry);
        camera(registry);
        buildFigure(registry);
        hud(registry);
        std::printf("Ragdoll host: 1 push, H hard push, 2 arm limp, 3 upper body limp, 4 let go, 5 die, F flinch, 6 capsule, 7 ten, 8 twenty, 0 start over,\n"
                    "L keep limbs out of level, G definition file, C corridor, K lift, B colliders, Z slow, P pause; right mouse looks, WASD Space Shift fly.\n");
        std::fflush(stdout);
    }

    void OnFixedUpdate(entt::registry& registry, float dt) override {
        ++m_tick;
        ++m_ticksThisFrame;
        measure(registry);
        if (m_auto) {
            for (const Step& step : kScript) {
                if (step.tick == m_tick) act(registry, step.act);
            }
        } else {
            for (const KeyBinding& binding : kKeys) {
                if (Input::TickWasPressed(binding.action)) act(registry, binding.act);
            }
        }
        walkCapsule(registry, dt);
        if (m_flinchEnds != 0 && m_tick >= m_flinchEnds) {
            walk(registry);
            m_flinchEnds = 0;
        }
        if (m_dieAt != 0 && m_tick >= m_dieAt) die(registry);
        dropCrowd(registry);
    }

    void OnUpdate(entt::registry& registry, float dt) override {
        m_frameShown = m_frameShown * 0.95 + static_cast<double>(dt) * 1000.0 * 0.05;
        auto& dial = TimeControl::Get(registry);
        if (Input::WasKeyPressed(Key::P)) dial.SetPaused(!dial.paused);
        if (Input::WasKeyPressed(Key::Z)) dial.SetScale(dial.scale < 1.0f ? 1.0f : 0.25f);
        const size_t live = liveRagdolls(registry);
        // Physics runs in ticks, so the frame's zone is divided by its ticks. A frame with none (a faster display, Z, P) has nothing to say: counted as 0 it would
        // make the median 0 wherever such frames are the most.
        if (m_ticksThisFrame > 0) {
            const double physics = Profiler::Milliseconds(ProfileZone::Physics) / static_cast<double>(m_ticksThisFrame);
            if (live >= kSixLive) m_physicsAtSix.push_back(physics);
            m_physicsShown = m_physicsShown * 0.95 + physics * 0.05;
            m_ticksThisFrame = 0;
        }
        status(registry, live);
    }

    void OnDetach(entt::registry&) override {
        for (auto& [entity, track] : m_tracks) finish(entity, track);
        m_tracks.clear();
        std::sort(m_physicsAtSix.begin(), m_physicsAtSix.end());
        std::sort(m_settle.begin(), m_settle.end());
        const double atSix = m_physicsAtSix.empty() ? 0.0 : m_physicsAtSix[m_physicsAtSix.size() / 2];
        const double settle = m_settle.empty() ? 0.0 : m_settle[m_settle.size() / 2];
        std::printf("[RagdollHost] ticks=%llu full=%u partial=%u deaths=%u refused=%u bodiesMax=%zu liveMax=%zu frozenEarly=%u footStrideCm=%.1f limpFootStrideCm=%.1f "
                    "limpHandOffCm=%.1f capsuleShortCm=%.2f walkStepCm=%.1f deathStepCm=%.1f settleS=%.2f rested=%u over2cm=%u deepestRestCm=%.1f gapRestCm=%.1f "
                    "gapMaxCm=%.1f definitionWritten=%d liveSixFrames=%zu physicsMsAtSix=%.3f\n",
                    static_cast<unsigned long long>(m_tick), m_full, m_partial, m_deaths, m_refused, m_bodiesMax, m_liveMax, m_frozenEarly,
                    span(m_foot) * 100.0f, span(m_limpFoot) * 100.0f, m_handOff * 100.0f, m_capsuleShort * 100.0f, m_walkStep * 100.0f, m_deathStep * 100.0f, settle,
                    m_rested, m_over2cm, m_deepestRest * 100.0f, m_gapRest * 100.0f, m_gapMax * 100.0f, m_definitionWritten ? 1 : 0, m_physicsAtSix.size(), atSix);
        std::fflush(stdout);
        if (!m_autoDefinition.empty()) {
            std::error_code ignored;
            std::filesystem::remove(m_autoDefinition, ignored);
        }
    }

private:
    static constexpr size_t kSixLive = 6;

    struct Track {
        bool partial{false};
        uint64_t since{0};
        float deepest{0.0f};  // the lowest body below the floor it stands over, as of the last tick it had bodies
        float gap{0.0f};      // the widest a joint is parted, as of the same
        float gapWorst{0.0f}; // and at any tick so far
        bool frozen{false};
        bool capped{false};   // frozen by the body cap before it could have come to rest
        std::string how;      // what it was, for its line in an unattended run
    };

    struct Range {
        float low{1e9f};
        float high{-1e9f};
        void add(float v) {
            low = std::min(low, v);
            high = std::max(high, v);
        }
    };
    static float span(const Range& r) { return r.high >= r.low ? r.high - r.low : 0.0f; }

    // ---- the world ------------------------------------------------------------------------------------------------------------------

    static entt::entity spawn(entt::registry& registry, const char* name, const glm::vec3& position) {
        const entt::entity e = registry.create();
        registry.emplace<TagComponent>(e, TagComponent{name});
        registry.emplace<TransformComponent>(e).position = position;
        return e;
    }

    // A drawn box; with `solid`, a collider of the same size.
    static entt::entity box(entt::registry& registry, const char* name, const glm::vec3& centre, const glm::vec3& size, const glm::vec3& colour, bool solid = true) {
        const entt::entity e = spawn(registry, name, centre);
        registry.get<TransformComponent>(e).scale = size;
        registry.emplace<MeshComponent>(e).primitiveType = "Box";  // white corners: the colour is the material's
        registry.emplace<RenderableComponent>(e);
        registry.emplace<MaterialComponent>(e).albedoColor = glm::vec4(colour, 1.0f);
        if (solid) registry.emplace<BoxColliderComponent>(e);
        return e;
    }

    static void floorAndLights(entt::registry& registry) {
        box(registry, "Floor", {0.0f, -0.5f, 0.0f}, {30.0f, 1.0f, 30.0f}, {0.30f, 0.33f, 0.29f});
        for (int i = -5; i <= 5; ++i) {  // lines on it, to see movement and depth by
            box(registry, "Line", {static_cast<float>(i), 0.001f, 0.0f}, {0.015f, 0.002f, 10.0f}, {0.12f, 0.13f, 0.11f}, false);
            box(registry, "Line", {0.0f, 0.001f, static_cast<float>(i)}, {10.0f, 0.002f, 0.015f}, {0.12f, 0.13f, 0.11f}, false);
        }
        LightComponent sun;
        sun.direction = {0.35f, 1.0f, 0.6f};
        sun.intensity = 2.4f;
        registry.emplace<LightComponent>(spawn(registry, "Sun", {0.0f, 8.0f, 0.0f}), sun);
        LightComponent fill;
        fill.type = 1;
        fill.color = {0.75f, 0.82f, 1.0f};
        fill.intensity = 4.0f;
        fill.range = 9.0f;
        registry.emplace<LightComponent>(spawn(registry, "Fill", {-2.5f, 2.6f, 2.5f}), fill);
    }

    void camera(entt::registry& registry) {
        const glm::vec3 from{1.1f, 1.75f, 3.2f};
        const glm::vec3 at{0.0f, 0.75f, -0.3f};
        const glm::vec3 way = glm::normalize(at - from);
        const entt::entity e = spawn(registry, "Camera", from);
        CameraComponent lens;
        lens.position = from;
        lens.yaw = glm::degrees(std::atan2(way.z, way.x));
        lens.pitch = glm::degrees(std::asin(way.y));
        lens.fov = 52.0f;
        lens.isPrimary = true;
        lens.flyControlsEnabled = true;
        lens.updateCameraVectors();
        registry.emplace<CameraComponent>(e, lens);
    }

    static entt::entity humanoid(entt::registry& registry, const char* name, const glm::vec3& position, const glm::vec4& tint) {
        const entt::entity e = spawn(registry, name, position);
        registry.emplace<MeshComponent>(e).filePath = kModel;
        registry.emplace<RenderableComponent>(e);
        registry.emplace<MaterialComponent>(e).albedoColor = tint;
        AnimatorComponent animator;
        animator.clipName = "Walk";
        animator.simulated = true;
        registry.emplace<AnimatorComponent>(e, animator);
        registry.emplace<RagdollComponent>(e);
        return e;
    }

    // The figure as the switches have it now: alone on the floor, under a capsule, or on the lift.
    void buildFigure(entt::registry& registry) {
        std::string definition;
        if (m_figure != entt::null) {
            definition = registry.get<RagdollComponent>(m_figure).definitionPath;
            letGo(registry);
            end(m_figure);
            registry.destroy(m_figure);
        }
        for (entt::entity* e : {&m_capsule, &m_liftLook, &m_lift}) {
            if (*e != entt::null) registry.destroy(*e);
            *e = entt::null;
        }
        m_figure = humanoid(registry, "Humanoid", {0.0f, 0.0f, 0.0f}, glm::vec4(1.0f));
        registry.get<RagdollComponent>(m_figure).definitionPath = definition;
        if (m_useCapsule) {
            const float height = kCapsuleHeight * 0.5f + kCapsuleSkin;
            m_capsule = spawn(registry, "Living", {0.0f, height, 0.0f});
            RigidBodyComponent body;
            body.isKinematic = true;
            body.useGravity = false;
            registry.emplace<RigidBodyComponent>(m_capsule, body);
            CapsuleColliderComponent capsule;
            capsule.radius = kCapsuleRadius;
            capsule.height = kCapsuleHeight;
            registry.emplace<CapsuleColliderComponent>(m_capsule, capsule);
            registry.emplace<CharacterControllerComponent>(m_capsule);
            registry.emplace<HierarchyComponent>(m_figure, HierarchyComponent{m_capsule});
            registry.get<TransformComponent>(m_figure).position = {0.0f, -height, 0.0f};
        } else if (m_useLift) {
            const glm::vec3 size{kLiftSize, 0.1f, kLiftSize};
            m_lift = spawn(registry, "Lift", {0.0f, 0.05f, 0.0f});
            RigidBodyComponent body;
            body.isKinematic = true;
            body.useGravity = false;
            registry.emplace<RigidBodyComponent>(m_lift, body);
            registry.emplace<BoxColliderComponent>(m_lift).size = size;
            MovingPlatformComponent platform;
            platform.waypoints = {{0.0f, 0.05f, 0.0f}, {0.0f, 1.05f, 0.0f}};
            platform.speed = 0.35f;
            platform.pauseTicks = 45;
            registry.emplace<MovingPlatformComponent>(m_lift, platform);
            m_liftLook = box(registry, "Lift Look", {0.0f, 0.0f, 0.0f}, size, {0.55f, 0.42f, 0.18f}, false);
            registry.emplace<HierarchyComponent>(m_liftLook, HierarchyComponent{m_lift});
            registry.emplace<HierarchyComponent>(m_figure, HierarchyComponent{m_lift});
            registry.get<TransformComponent>(m_figure).position = {0.0f, size.y * 0.5f, 0.0f};
        }
        m_flinchEnds = 0;
        m_dieAt = 0;
        m_state = "walking";
    }

    void corridor(entt::registry& registry) {
        if (!m_walls.empty()) {
            for (entt::entity e : m_walls) registry.destroy(e);
            m_walls.clear();
            return;
        }
        for (float side : {-0.62f, 0.62f}) m_walls.push_back(box(registry, "Corridor Wall", {side, 0.4f, 0.0f}, {0.2f, 0.8f, 3.6f}, {0.45f, 0.45f, 0.52f}));
    }

    void hud(entt::registry& registry) {
        UITextComponent help;
        help.offset = {18.0f, 14.0f};
        help.fontSize = 17.0f;
        help.text = "1 push   H hard push   2 arm limp   3 upper body limp   4 let go   5 die (flinch, blend 0.3)   F flinch\n"
                    "6 capsule on a parent   7 ten ragdolls   8 twenty   0 start over   L keep limbs out of level   G definition file\n"
                    "C corridor   K lift   B colliders   Z slow   P pause      camera: right mouse looks, WASD Space Shift fly";
        registry.emplace<UITextComponent>(registry.create(), help);
        m_status = registry.create();
        UITextComponent line;
        line.anchor = UIAnchor::BottomLeft;
        line.offset = {18.0f, 14.0f};
        line.fontSize = 18.0f;
        registry.emplace<UITextComponent>(m_status, line);
    }

    // ---- what the keys do -----------------------------------------------------------------------------------------------------------

    void act(entt::registry& registry, Act what) {
        switch (what) {
            case Act::Push: push(registry, 1.0f); break;
            case Act::HardPush: push(registry, 2.0f); break;
            case Act::ArmLimp: limp(registry, "upperarm.L", "forearm.L", {35.0f, 15.0f, -10.0f}, "left arm limp (from upperarm.L)"); break;
            case Act::UpperLimp: limp(registry, "spine", "chest", {25.0f, 0.0f, -60.0f}, "upper body limp (from spine)"); break;
            case Act::LetGo:
                letGo(registry);
                break;
            case Act::Die:
                standUp(registry);
                flinch(registry);
                m_flinchEnds = 0;
                m_dieAt = m_tick + kDieAfter;
                m_state = "flinching, about to die";
                break;
            case Act::Flinch:
                standUp(registry);
                flinch(registry);
                m_flinchEnds = m_tick + kFlinchTicks;
                m_dieAt = 0;
                break;
            case Act::Capsule:
                m_useCapsule = !m_useCapsule;
                if (m_useCapsule) m_useLift = false;
                buildFigure(registry);
                break;
            case Act::Lift:
                m_useLift = !m_useLift;
                if (m_useLift) m_useCapsule = false;
                buildFigure(registry);
                break;
            case Act::Corridor: corridor(registry); break;
            case Act::Ten: m_drops += 10; m_dropEvery = 12; break;
            case Act::Twenty: m_drops += 20; m_dropEvery = 9; break;
            case Act::Reset:
                for (entt::entity e : m_crowd) {
                    RagdollSystem::Deactivate(registry, e);
                    end(e);
                    registry.destroy(e);
                }
                m_crowd.clear();
                m_drops = 0;
                buildFigure(registry);
                break;
            case Act::Limbs: {
                auto& settings = registry.ctx().get<RagdollSettings>();
                settings.keepLimbsOutOfLevel = !settings.keepLimbsOutOfLevel;
                break;
            }
            case Act::Definition: definition(registry); break;
            case Act::Colliders: {
                auto* view = registry.ctx().find<DebugDrawSettings>();
                if (view == nullptr) view = &registry.ctx().emplace<DebugDrawSettings>();
                view->colliders = !view->colliders;
                view->joints = view->colliders;
                break;
            }
        }
    }

    void walk(entt::registry& registry) {
        auto& animator = registry.get<AnimatorComponent>(m_figure);
        animator.clipName = "Walk";
        animator.loop = true;
        if (!RagdollSystem::IsRagdoll(registry, m_figure)) m_state = "walking";  // a limp arm's legs go back to the walk and the line still says the arm
    }

    void flinch(entt::registry& registry) {
        auto& animator = registry.get<AnimatorComponent>(m_figure);
        animator.clipName = "Flinch";
        animator.loop = false;
        animator.time = 0.0f;
        m_state = "flinching";
    }

    // The capsule is the living character's: a game switches it off when the character dies, or the bodies would stand against it.
    void capsuleSolid(entt::registry& registry, bool solid) {
        if (m_capsule != entt::null) registry.get<CapsuleColliderComponent>(m_capsule).isTrigger = !solid;
        m_capsuleWalks = solid;
    }

    void letGo(entt::registry& registry) {
        if (RagdollSystem::Deactivate(registry, m_figure)) end(m_figure);
        capsuleSolid(registry, true);
        m_dieAt = 0;
        m_flinchEnds = 0;
        walk(registry);
    }

    // A figure that lies (a whole ragdoll, frozen or not) is stood up before anything else is done to it, so that no key does nothing.
    void standUp(entt::registry& registry) {
        if (RagdollSystem::IsRagdoll(registry, m_figure) && !RagdollSystem::IsPartial(registry, m_figure)) letGo(registry);
    }

    glm::vec3 jointAt(entt::registry& registry, const char* joint) {
        const auto world = SimAnimationSystem::JointWorld(registry, m_figure, joint);
        return world ? glm::vec3((*world)[3]) : glm::vec3(0.0f, 1.0f, 0.0f);
    }

    void push(entt::registry& registry, float strength) {
        if (RagdollSystem::IsRagdoll(registry, m_figure)) letGo(registry);
        static const struct {
            glm::vec3 way;
            const char* name;
        } kWays[] = {{{0.0f, 0.15f, -1.0f}, "from the front"}, {{1.0f, 0.15f, 0.0f}, "to its left"}, {{0.0f, 0.15f, 1.0f}, "from behind"}, {{-1.0f, 0.15f, 0.0f}, "to its right"}};
        const auto& direction = kWays[m_pushes++ % 4];
        RagdollActivation activation;
        activation.impulse = direction.way * (kImpulse * strength);
        activation.impulsePoint = jointAt(registry, "chest");
        capsuleSolid(registry, false);
        if (activate(registry, m_figure, activation)) {
            m_state = std::string("pushed ") + direction.name + (strength > 1.0f ? ", hard" : "");
            m_flinchEnds = 0;  // a flinch or a death still to come belongs to the figure that stood
            m_dieAt = 0;
        } else {
            capsuleSolid(registry, true);
        }
    }

    void limp(entt::registry& registry, const char* from, const char* at, const glm::vec3& impulse, const char* state) {
        if (RagdollSystem::IsRagdoll(registry, m_figure)) letGo(registry);
        RagdollActivation activation;
        activation.from = from;
        activation.impulse = impulse;
        activation.impulsePoint = jointAt(registry, at);
        if (activate(registry, m_figure, activation)) m_state = state;
    }

    void die(entt::registry& registry) {
        m_dieAt = 0;
        RagdollActivation activation;
        activation.blendSeconds = kBlend;
        activation.impulse = {0.0f, 10.0f, -35.0f};
        activation.impulsePoint = jointAt(registry, "chest");
        capsuleSolid(registry, false);
        if (activate(registry, m_figure, activation)) {
            ++m_deaths;
            m_deathWindow = m_tick + static_cast<uint64_t>(kBlend * 60.0f) + 6;
            m_state = "dead (blended over 0.3 s)";
        }
    }

    bool activate(entt::registry& registry, entt::entity who, const RagdollActivation& activation) {
        if (!RagdollSystem::Activate(registry, who, activation)) {
            ++m_refused;
            return false;
        }
        end(who);
        const bool partial = RagdollSystem::IsPartial(registry, who);
        (partial ? m_partial : m_full) += 1;
        Track track;
        track.partial = partial;
        track.since = m_tick;
        track.how = who == m_figure ? "the figure" : "one of the crowd";
        if (who == m_figure && activation.blendSeconds > 0.0f) track.how += ", death";
        if (who == m_figure && m_capsule != entt::null) track.how += ", capsule";
        if (who == m_figure && m_lift != entt::null) track.how += ", lift";
        if (who == m_figure && !m_walls.empty()) track.how += ", corridor";
        if (registry.ctx().get<RagdollSettings>().keepLimbsOutOfLevel) track.how += ", limbs kept out";
        m_tracks[who] = std::move(track);
        return true;
    }

    void definition(entt::registry& registry) {
        auto& component = registry.get<RagdollComponent>(m_figure);
        if (!component.definitionPath.empty()) {
            component.definitionPath.clear();
            return;
        }
        std::string path = std::filesystem::path(kModel).replace_extension(".ragdoll").generic_string();
        std::error_code ignored;
        if (m_auto) {
            path = (std::filesystem::temp_directory_path(ignored) / "supersonic_ragdoll_host.ragdoll").generic_string();
            std::filesystem::remove(path, ignored);
            m_autoDefinition = path;
        }
        if (!std::filesystem::exists(path, ignored)) {
            const Skeleton* rig = skeleton(registry, m_figure);
            std::string error = "the rig is not loaded yet";
            if (rig == nullptr || !Ragdoll::SaveGenerated(*rig, path, error)) {
                std::printf("Ragdoll host: no definition written: %s\n", error.c_str());
                return;
            }
            std::printf("Ragdoll host: wrote %s\n", path.c_str());
        }
        component.definitionPath = path;
        m_definitionWritten = RagdollLibrary::For(registry).Acquire(path) != nullptr;
    }

    // Ten or twenty more: each walks where it will fall from for a moment (its rig is loaded by the frame after it is made), then is pushed over.
    void dropCrowd(entt::registry& registry) {
        if (m_drops > 0 && m_tick % m_dropEvery == 0) {
            --m_drops;
            const unsigned n = m_dropped++;
            const unsigned slot = n % 30;
            const glm::vec3 at{-4.5f + static_cast<float>(slot % 10), 0.0f, -1.8f - 1.3f * static_cast<float>(slot / 10)};
            const glm::vec4 tint{0.65f + 0.1f * static_cast<float>(n % 4), 0.65f + 0.1f * static_cast<float>((n + 1) % 4), 0.65f + 0.1f * static_cast<float>((n + 2) % 4), 1.0f};
            const entt::entity e = humanoid(registry, "Crowd", at, tint);
            registry.get<AnimatorComponent>(e).time = 0.2f * static_cast<float>(n % 5);
            registry.get<RagdollComponent>(e).definitionPath = registry.get<RagdollComponent>(m_figure).definitionPath;
            m_crowd.push_back(e);
            m_waiting.push_back({e, m_tick + 20, n});
        }
        for (size_t i = 0; i < m_waiting.size();) {
            const Waiting waiting = m_waiting[i];
            if (!registry.valid(waiting.who)) {
                m_waiting.erase(m_waiting.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            if (m_tick < waiting.at) {
                ++i;
                continue;
            }
            static const glm::vec3 kWays[] = {{1.0f, 0.5f, 0.0f}, {0.0f, 0.5f, -1.0f}, {-1.0f, 0.5f, 0.0f}, {0.0f, 0.5f, 1.0f}, {0.7f, 0.6f, 0.7f}, {-0.7f, 0.6f, -0.7f}};
            RagdollActivation activation;
            activation.impulse = kWays[waiting.number % 6] * 60.0f;
            activate(registry, waiting.who, activation);
            m_waiting.erase(m_waiting.begin() + static_cast<std::ptrdiff_t>(i));
        }
    }

    // Back and forth, so that a limb that hangs in the capsule's way would show by stopping it.
    void walkCapsule(entt::registry& registry, float dt) {
        if (m_capsule == entt::null || !m_capsuleWalks) return;
        const float along = (m_tick % 360 < 180) ? 0.45f : -0.45f;
        const float before = registry.get<TransformComponent>(m_capsule).position.x;
        CharacterController::Move(registry, m_capsule, {along, -3.0f, 0.0f}, dt);
        if (RagdollSystem::IsPartial(registry, m_figure)) {
            const float went = registry.get<TransformComponent>(m_capsule).position.x - before;
            m_capsuleShort += std::max(0.0f, std::abs(along * dt) - std::abs(went));
        }
    }

    // ---- the numbers ----------------------------------------------------------------------------------------------------------------

    static const Skeleton* skeleton(entt::registry& registry, entt::entity who) {
        auto* const* library = registry.ctx().find<AnimationLibrary*>();
        const auto* skin = registry.try_get<SkinnedMeshComponent>(who);
        return library != nullptr && *library != nullptr && skin != nullptr ? (*library)->GetSkeleton(skin->skeletonID) : nullptr;
    }

    static glm::mat4 worldOf(const entt::registry& registry, entt::entity e) {
        glm::mat4 world = registry.get<TransformComponent>(e).getModelMatrix();
        const auto* parent = registry.try_get<HierarchyComponent>(e);
        if (parent != nullptr && parent->parent != entt::null && registry.valid(parent->parent)) world = worldOf(registry, parent->parent) * world;
        return world;
    }

    static size_t liveRagdolls(entt::registry& registry) {
        size_t live = 0;
        for (auto [e, state] : registry.view<RagdollStateComponent>().each()) {
            (void)e;
            if (!state.frozen) ++live;
        }
        return live;
    }

    // The top of what the figure stands over: the lift's when it is over the lift, the floor's otherwise.
    float floorUnder(const entt::registry& registry, const glm::vec3& point) const {
        if (m_lift != entt::null) {
            const glm::vec3 lift = registry.get<TransformComponent>(m_lift).position;
            if (std::abs(point.x - lift.x) < kLiftSize * 0.5f && std::abs(point.z - lift.z) < kLiftSize * 0.5f && point.y > lift.y - 0.2f) return lift.y + 0.05f;
        }
        return 0.0f;
    }

    // How far the lowest of a ragdoll's bodies reaches below the floor under it.
    float deepest(const entt::registry& registry, const RagdollStateComponent& state) const {
        float worst = 0.0f;
        for (const RagdollLink& link : state.links) {
            if (!registry.valid(link.body)) continue;
            const glm::mat4 m = registry.get<TransformComponent>(link.body).getModelMatrix();
            glm::vec3 centre{0.0f};
            float low = 0.0f;
            if (const auto* capsule = registry.try_get<CapsuleColliderComponent>(link.body)) {
                centre = glm::vec3(m * glm::vec4(capsule->center, 1.0f));
                const float half = std::max(capsule->height * 0.5f - capsule->radius, 0.0f);
                low = centre.y - std::abs(glm::normalize(glm::vec3(m[1])).y) * half - capsule->radius;
            } else if (const auto* solid = registry.try_get<BoxColliderComponent>(link.body)) {
                centre = glm::vec3(m * glm::vec4(solid->center, 1.0f));
                low = centre.y - 0.5f * (std::abs(m[0].y) * solid->size.x + std::abs(m[1].y) * solid->size.y + std::abs(m[2].y) * solid->size.z);
            } else {
                continue;
            }
            worst = std::max(worst, floorUnder(registry, centre) - low);
        }
        return worst;
    }

    // How far the widest joint has parted: where each bone's joint is, against where its parent bone, as it lies now, would have it.
    static float widestGap(entt::registry& registry, entt::entity who, const RagdollStateComponent& state, const Skeleton& rig) {
        std::vector<glm::mat4> pose;
        if (!RagdollSystem::ModelPose(registry, who, rig, pose) || state.rest.size() != pose.size()) return 0.0f;
        std::vector<bool> bone(pose.size(), false);
        for (const RagdollLink& link : state.links) bone[link.joint] = true;
        float widest = 0.0f;
        for (const RagdollLink& link : state.links) {
            glm::mat4 hangs = state.rest[link.joint];
            int parent = rig.joints[link.joint].parent;
            while (parent >= 0 && !bone[static_cast<size_t>(parent)]) {
                hangs = state.rest[static_cast<size_t>(parent)] * hangs;
                parent = rig.joints[static_cast<size_t>(parent)].parent;
            }
            if (parent < 0) continue;  // the first bone
            const glm::vec3 expected = glm::vec3((pose[static_cast<size_t>(parent)] * hangs)[3]);
            widest = std::max(widest, glm::length(expected - glm::vec3(pose[link.joint][3])));
        }
        return widest;
    }

    // A ragdoll's numbers are taken when it is gone: deactivated, its entity destroyed, or the run over.
    void finish(entt::entity who, const Track& track) {
        (void)who;
        if (track.partial || track.capped || m_tick < track.since + kRestedTicks) return;
        if (m_auto) {
            std::printf("[RagdollHost] rested (%s, tick %llu): in the floor %.1f cm, joints parted %.1f cm, widest on the way %.1f cm\n", track.how.c_str(),
                        static_cast<unsigned long long>(track.since), track.deepest * 100.0f, track.gap * 100.0f, track.gapWorst * 100.0f);
        }
        ++m_rested;
        if (track.deepest > 0.02f) ++m_over2cm;
        m_deepestRest = std::max(m_deepestRest, track.deepest);
        m_gapRest = std::max(m_gapRest, track.gap);
        m_lastDeepest = track.deepest;
        m_lastGap = track.gap;
    }

    void end(entt::entity who) {
        const auto found = m_tracks.find(who);
        if (found == m_tracks.end()) return;
        finish(who, found->second);
        m_tracks.erase(found);
    }

    void measure(entt::registry& registry) {
        m_bodiesMax = std::max(m_bodiesMax, RagdollSystem::BodyCount(registry));
        m_liveMax = std::max(m_liveMax, liveRagdolls(registry));
        for (auto& [who, track] : m_tracks) {
            const auto* state = registry.try_get<RagdollStateComponent>(who);
            if (state == nullptr || track.partial) continue;
            if (state->frozen) {
                if (track.frozen) continue;
                track.frozen = true;
                const float after = static_cast<float>(m_tick - track.since) / 60.0f;
                if (after < registry.get<RagdollComponent>(who).freezeAfter) {  // the cap: it cannot have slept that long
                    track.capped = true;
                    ++m_frozenEarly;
                } else {
                    m_settle.push_back(after);
                }
                continue;
            }
            const Skeleton* rig = skeleton(registry, who);
            if (rig == nullptr) continue;
            track.deepest = deepest(registry, *state);
            if (state->blendSeconds <= 0.0f) {
                track.gap = widestGap(registry, who, *state, *rig);
                track.gapWorst = std::max(track.gapWorst, track.gap);
                m_gapMax = std::max(m_gapMax, track.gap);
            }
        }
        measureFigure(registry);
    }

    void measureFigure(entt::registry& registry) {
        const Skeleton* rig = skeleton(registry, m_figure);
        if (rig == nullptr) return;
        std::vector<std::uint32_t> all(rig->joints.size());
        for (std::uint32_t i = 0; i < all.size(); ++i) all[i] = i;
        std::vector<glm::mat4> animated(rig->joints.size());
        if (SimAnimationSystem::AnimatedModelMatrices(registry, m_figure, all.data(), all.size(), animated.data()) != all.size()) return;
        std::vector<glm::mat4> shown = animated;
        const bool ragdoll = RagdollSystem::IsRagdoll(registry, m_figure);
        if (ragdoll && !RagdollSystem::ModelPose(registry, m_figure, *rig, shown)) return;
        const auto joint = [rig](const char* name) {
            for (size_t i = 0; i < rig->joints.size(); ++i) {
                if (rig->joints[i].name == name) return i;
            }
            return size_t{0};
        };
        const size_t foot = joint("foot.L"), hand = joint("hand.L"), other = joint("hand.R"), head = joint("head_end");
        const bool partial = ragdoll && RagdollSystem::IsPartial(registry, m_figure);
        if (!ragdoll) m_foot.add(shown[foot][3].z);
        if (partial) {
            m_limpFoot.add(shown[foot][3].z);
            m_handOff = std::max(m_handOff, glm::length(glm::vec3(shown[hand][3]) - glm::vec3(animated[hand][3])));
        }
        // How far the head or a hand moves in one tick: walking, and over the blend into a death (a pop would be a step far past the rest).
        const glm::mat4 world = worldOf(registry, m_figure);
        const glm::vec3 now[3] = {glm::vec3(world * shown[head][3]), glm::vec3(world * shown[hand][3]), glm::vec3(world * shown[other][3])};
        // (Not across a switch between the bodies' pose and the walk: letting go is a snap back, and is meant to be.)
        if (m_haveLast && m_lastFigure == m_figure && (ragdoll == m_lastRagdoll || m_tick <= m_deathWindow)) {
            float step = 0.0f;
            for (int i = 0; i < 3; ++i) step = std::max(step, glm::length(now[i] - m_last[i]));
            if (m_tick <= m_deathWindow) m_deathStep = std::max(m_deathStep, step);
            else if (!ragdoll && m_state == "walking" && m_capsule == entt::null && m_lift == entt::null) m_walkStep = std::max(m_walkStep, step);
        }
        for (int i = 0; i < 3; ++i) m_last[i] = now[i];
        m_haveLast = true;
        m_lastFigure = m_figure;
        m_lastRagdoll = ragdoll;
    }

    void status(entt::registry& registry, size_t live) {
        size_t frozen = 0;
        for (auto [e, state] : registry.view<RagdollStateComponent>().each()) {
            (void)e;
            if (state.frozen) ++frozen;
        }
        const auto& settings = registry.ctx().get<RagdollSettings>();
        const auto* state = registry.try_get<RagdollStateComponent>(m_figure);
        std::string line = m_state;
        if (state != nullptr && state->frozen) line += "  (frozen: its bodies are gone, the pose holds)";
        if (m_capsule != entt::null) line += "   [capsule on a parent]";
        if (m_lift != entt::null) line += "   [on the lift]";
        // The figure's own numbers while it is a whole ragdoll (partial ones are not measured), else those of the last one that came to rest, said as that.
        const auto tracked = m_tracks.find(m_figure);
        const bool whole = tracked != m_tracks.end() && !tracked->second.partial;
        char depths[160] = "floor and joint numbers: from the first whole ragdoll";
        if (whole || m_rested > 0) {
            std::snprintf(depths, sizeof(depths), "%slowest body in the floor %.1f cm, widest joint parted %.1f cm", whole ? "" : "last ragdoll at rest: ",
                          (whole ? tracked->second.deepest : m_lastDeepest) * 100.0f, (whole ? tracked->second.gap : m_lastGap) * 100.0f);
        }
        char numbers[640];
        std::snprintf(numbers, sizeof(numbers),
                      "\nragdolls: %zu live, %zu frozen, %zu bodies of %u    physics %.2f ms a tick, frame %.1f ms%s%s\n%s    "
                      "keep limbs out of level: %s    definition: %s",
                      live, frozen, RagdollSystem::BodyCount(registry), settings.maxBodies, m_physicsShown, m_frameShown, TimeControl::Get(registry).scale < 1.0f ? "   QUARTER SPEED" : "",
                      TimeControl::Get(registry).paused ? "   PAUSED" : "", depths, settings.keepLimbsOutOfLevel ? "ON" : "off",
                      registry.get<RagdollComponent>(m_figure).definitionPath.empty() ? "generated" : registry.get<RagdollComponent>(m_figure).definitionPath.c_str());
        registry.get<UITextComponent>(m_status).text = line + numbers;
    }

    struct Waiting {
        entt::entity who;
        uint64_t at;
        unsigned number;
    };

    bool m_auto{false};
    bool m_useCapsule{false};
    bool m_useLift{false};
    bool m_capsuleWalks{true};
    uint64_t m_tick{0};
    unsigned m_ticksThisFrame{0};
    uint64_t m_flinchEnds{0};
    uint64_t m_dieAt{0};
    uint64_t m_deathWindow{0};
    entt::entity m_figure{entt::null};
    entt::entity m_capsule{entt::null};
    entt::entity m_lift{entt::null};
    entt::entity m_liftLook{entt::null};
    entt::entity m_status{entt::null};
    std::vector<entt::entity> m_walls;
    std::vector<entt::entity> m_crowd;
    std::vector<Waiting> m_waiting;
    unsigned m_drops{0};
    unsigned m_dropped{0};
    uint64_t m_dropEvery{12};
    std::map<entt::entity, Track> m_tracks;
    std::string m_state{"walking"};
    std::string m_autoDefinition;

    unsigned m_pushes{0}, m_full{0}, m_partial{0}, m_deaths{0}, m_refused{0}, m_frozenEarly{0}, m_rested{0}, m_over2cm{0};
    size_t m_bodiesMax{0}, m_liveMax{0};
    Range m_foot, m_limpFoot;
    float m_handOff{0.0f}, m_capsuleShort{0.0f}, m_walkStep{0.0f}, m_deathStep{0.0f}, m_deepestRest{0.0f}, m_gapRest{0.0f}, m_gapMax{0.0f};
    float m_lastDeepest{0.0f}, m_lastGap{0.0f};
    bool m_haveLast{false};
    bool m_lastRagdoll{false};
    bool m_definitionWritten{false};
    glm::vec3 m_last[3]{};
    entt::entity m_lastFigure{entt::null};
    std::vector<double> m_physicsAtSix;
    std::vector<float> m_settle;
    double m_physicsShown{0.0};
    double m_frameShown{0.0};
};

}  // namespace

int main(int argc, char** argv) {
    const LaunchOptions options = LaunchOptions::Parse(argc, argv);
    if (!options.error.empty() || options.headless) {
        std::fprintf(stderr, "[Host] %s\n", options.headless ? "this host draws a window; --headless does not apply to it" : options.error.c_str());
        return 2;
    }
    if (!std::filesystem::exists(kModel)) {
        std::fprintf(stderr, "[Host] %s is not here: run from the repository root\n", kModel);
        return 2;
    }
    GameManifest manifest;
    manifest.isGame = true;
    manifest.startupScene.clear();
    manifest.title = "Ragdolls";
    try {
        SupersonicApp app(options, &manifest);
        app.PushLayer(std::make_unique<RagdollHostLayer>());
        app.Run();
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[Host] fatal: %s\n", error.what());
        return 1;
    }
}
