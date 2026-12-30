// THE CHECKPOINT MODE OF A SAVE SLOT (S20R, core/RuntimeState.hpp). `SnapshotMode::Runtime` adds a block to a slot that brings back what the scene codec does not: entity handles and
// pool order, the state a component holds between ticks, the clock, the random streams, the audio ledger, the contact memory and a game's own contributors. A restore then continues
// bit for bit (same build, tick step and inputs). The default, `Gameplay`, is what a slot was before the mode existed, and the first case here pins it: the text below was taken
// from the code as it stood before S20R was written and must not change with it.
//
// What runs a restored world against the original is the hash of every tick (the extended coverage too) and, at the end, the snapshot's text and the block the run would write.

#include "TestHarness.hpp"
#include "CheckpointWorlds.hpp"

#include "core/Application.hpp"
#include "core/AudioLedger.hpp"
#include "core/CameraFollow.hpp"
#include "core/CharacterController.hpp"
#include "core/ContactTracker.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/TimeControl.hpp"
#include "core/TransformSystem.hpp"
#include "core/TweenSystem.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/EntityLookup.hpp"
#include "core/EnvironmentSettings.hpp"
#include "core/EventQueue.hpp"
#include "core/Input.hpp"
#include "core/Json.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/RandomService.hpp"
#include "core/RuntimeState.hpp"
#include "core/SaveGame.hpp"
#include "core/SceneManager.hpp"
#include "core/SceneMembership.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScriptEngine.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/StateHash.hpp"
#include "core/VisionSystem.hpp"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <sstream>
#include <set>
#include <regex>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace Supersonic;
namespace fs = std::filesystem;
namespace sg = Supersonic::SaveGame;

namespace {

// ---- the runs -----------------------------------------------------------------------------------------------------------------------

// A host leaves the process's input and quit latch as it found them; the next one starts from a quiet frame.
void restProcess() {
    Input::IgnoreLiveDevices(false);
    Input::ClearBindings();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
    Input::BeginTickInput();
    Input::DiscardPendingTickInput();
    Application::ClearQuitRequest();
}

LaunchOptions headlessOptions(const fs::path& scene, float step = 1.0f / 60.0f) {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = scene.string();
    options.maxFrames = 100000;
    options.fixedDelta = step;
    return options;
}

fs::path scratch(const std::string& name) {
    const fs::path folder = fs::temp_directory_path() / ("ss_s20r_checkpoint_" + name);
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    return folder;
}

std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool contains(const std::string& haystack, const std::string& needle) { return haystack.find(needle) != std::string::npos; }

sg::WriteOptions runtimeOptions() {
    sg::WriteOptions options;
    options.mode = sg::SnapshotMode::Runtime;
    options.slot.name = "checkpoint";
    options.slot.savedAt = 1798000000.0;
    return options;
}

sg::RestoreOptions runtimeRestore() {
    sg::RestoreOptions options;
    options.mode = sg::SnapshotMode::Runtime;
    options.recover = false;
    return options;
}

// What a run is after its last tick, as far as a save can see it: the scene and the block it would write.
struct End {
    std::string scene;
    std::string block;
};

End endOf(SimulationHost& host) {
    End end;
    end.scene = SceneSerializer::SerializeSnapshot(host.Registry());
    std::string why;
    end.block = RuntimeState::Capture(host.Registry(), why);
    CHECK_MSG(why.empty(), why);
    return end;
}

struct Comparison {
    int first{-1};
    int differing{0};
    int compared{0};
};

Comparison compare(const std::vector<std::uint64_t>& a, const std::vector<std::uint64_t>& b, int from = 0) {
    Comparison result;
    const int shared = static_cast<int>(a.size() < b.size() ? a.size() : b.size());
    result.compared = shared - from;
    for (int i = from; i < shared; ++i) {
        if (a[static_cast<std::size_t>(i)] == b[static_cast<std::size_t>(i)]) continue;
        if (result.first < 0) result.first = i;
        ++result.differing;
    }
    return result;
}

// A game in a test: how its world is made, what it pushes and what it asks of the script registry. `before` runs before the save's tick count, `after` at every frame of both runs.
struct Game {
    std::function<void(const fs::path& full, const fs::path& start)> write;   // the world that is saved, and the one a restoring run starts in
    std::function<void()> before = [] {};                             // before a host is made: what its scene needs (a script)
    std::function<void(SimulationHost&)> setUp = [](SimulationHost&) {};
    float step{1.0f / 60.0f};
    // Asked of the original only, at the save and after the last frame: what a case claims to be saving in the middle of, so that a world that stops doing it fails the case.
    std::function<void(entt::registry&)> atSave;
    std::function<void(entt::registry&)> atEnd;
};

struct Run {
    std::vector<std::uint64_t> trail;   // the hash at the save (or after the restoring frame), then after each of `frames` frames
    End end;
    bool saved{false};
};

// `saveAt` frames, the slot, then `frames` more.
Run runOriginal(const Game& game, const fs::path& world, const fs::path& folder, int saveAt, int frames, const sg::WriteOptions& options = runtimeOptions()) {
    restProcess();
    Run run;
    {
        game.before();
        SimulationHost host(headlessOptions(world, game.step));
        game.setUp(host);
        host.RunFrames(saveAt);
        if (game.atSave) game.atSave(host.Registry());
        const sg::WriteResult written = sg::Write(folder, "checkpoint", host.Registry(), options);
        CHECK_MSG(written.ok, written.error);
        run.saved = written.ok;
        run.trail.push_back(host.Hash());
        for (int i = 0; i < frames; ++i) {
            host.RunFrames(1);
            run.trail.push_back(host.Hash());
        }
        run.end = endOf(host);
        if (game.atEnd) game.atEnd(host.Registry());
    }
    restProcess();
    return run;
}

// A fresh run in the start scene, the slot restored at the end of its first frame, then `frames` more.
Run runRestored(const Game& game, const fs::path& start, const fs::path& folder, int frames, const sg::RestoreOptions& options = runtimeRestore(),
                const std::function<void(SimulationHost&)>& after = {}) {
    restProcess();
    Run run;
    {
        game.before();
        SimulationHost host(headlessOptions(start, game.step));
        game.setUp(host);
        const sg::RestoreResult restored = sg::Restore(host.Registry(), folder, "checkpoint", options);
        CHECK_MSG(restored.queued, restored.error);
        run.saved = restored.queued;
        host.RunFrames(1);
        if (after) after(host);
        run.trail.push_back(host.Hash());
        for (int i = 0; i < frames; ++i) {
            host.RunFrames(1);
            run.trail.push_back(host.Hash());
        }
        run.end = endOf(host);
    }
    restProcess();
    return run;
}

// The oracle: saved at `saveAt`, restored into a fresh run, every tick's hash and the end equal; and the same slot written as Gameplay is NOT the same run (a comparison that could
// not fail would say nothing). `from` is the first place in the trail compared: a game's contributors load in the first tick after a restore, so the hash taken between the two
// does not yet hold their state.
void checkResumes(const char* what, const Game& game, int saveAt, int frames, int from = 0) {
    const fs::path root = scratch(what);
    const fs::path world = root / "world.scene";
    const fs::path start = root / "start.scene";
    game.write(world, start);

    const Run original = runOriginal(game, world, root / "runtime", saveAt, frames);
    const Run restored = runRestored(game, start, root / "runtime", frames);
    const Comparison same = compare(original.trail, restored.trail, from);
    CHECK_MSG(same.compared == frames + 1 - from && same.differing == 0,
              std::string(what) + ": saved at " + std::to_string(saveAt) + ", " + std::to_string(same.differing) + " of " + std::to_string(same.compared) + " hashes differ, the first at " +
                  std::to_string(same.first));
    CHECK_MSG(original.end.scene == restored.end.scene, std::string(what) + ": the scene at the end differs");
    CHECK_MSG(original.end.block == restored.end.block, std::string(what) + ": the block at the end differs:\n" + original.end.block + "\n" + restored.end.block);

    sg::WriteOptions gameplay = runtimeOptions();
    gameplay.mode = sg::SnapshotMode::Gameplay;
    const Run before = runOriginal(game, world, root / "gameplay", saveAt, frames, gameplay);
    sg::RestoreOptions asGameplay;
    asGameplay.recover = false;
    const Run after = runRestored(game, start, root / "gameplay", frames, asGameplay);
    CHECK_MSG(compare(before.trail, after.trail, from).differing > 0, std::string(what) + ": the Gameplay control brought the run back, so the comparison above proves nothing");
    std::error_code ec;
    fs::remove_all(root, ec);
}

// The measured world of test_savegame: five crates that sleep, a script's counter and timer, a random stream a layer draws from.
Game measuredGame() {
    Game game;
    game.write = [](const fs::path& world, const fs::path& start) {
        checkpointworlds::writeMeasuredWorld(world.string(), true);
        checkpointworlds::writeMeasuredWorld(start.string(), false);
    };
    game.before = [] { checkpointworlds::registerProbe(); };
    game.setUp = [](SimulationHost& host) {
        host.PushLayer(std::make_unique<checkpointworlds::DrifterLayer>());
    };
    return game;
}

// A small fixed world: a floor, a crate that is asleep, a script with a counter, a random stream that has been drawn from. Everything here has a fixed id and no asset.
void buildPinnedWorld(entt::registry& registry) {
    EntityIds::Attach(registry);
    const entt::entity floor = registry.create();
    registry.emplace<TagComponent>(floor, TagComponent{"Floor"});
    registry.emplace<TransformComponent>(floor).position = glm::vec3(0.0f, -0.5f, 0.0f);
    registry.emplace<BoxColliderComponent>(floor).size = glm::vec3(20.0f, 1.0f, 20.0f);
    EntityIds::Assign(registry, floor);

    const entt::entity crate = registry.create();
    registry.emplace<TagComponent>(crate, TagComponent{"Crate"});
    registry.emplace<TransformComponent>(crate).position = glm::vec3(1.0f, 0.5f, -0.25f);
    registry.emplace<BoxColliderComponent>(crate);
    RigidBodyComponent body;
    body.isSleeping = true;
    body.sleepTimer = 0.75f;
    body.sleepPosition = glm::vec3(1.0f, 0.5f, -0.25f);
    registry.emplace<RigidBodyComponent>(crate, body);
    ScriptComponent script;
    script.scriptName = "Counter";
    script.elapsed = 2.5f;
    script.state = {{"counter", 7.0f}};
    registry.emplace<ScriptComponent>(crate, script);
    EntityIds::Assign(registry, crate);

    registry.ctx().insert_or_assign(PhysicsSettings{});
    registry.ctx().insert_or_assign(EnvironmentSettings{});
    registry.ctx().insert_or_assign(SimulationClock{});
    (void)RandomService::Get(registry).Stream("pin").Unit();
}

SaveGame::SlotInfo pinnedSlot() {
    SaveGame::SlotInfo slot;
    slot.name = "pin";
    slot.playTime = 1.5;
    slot.scene = "assets/scenes/Pin.scene";
    slot.engineVersion = "pin-engine";
    slot.savedAt = 1798000000.0;
    return slot;
}

} // namespace

static void testTheGameplayEnvelopeIsWhatItWasBeforeTheModeExisted() {
    entt::registry registry;
    buildPinnedWorld(registry);
    const SaveGame::Composed composed = SaveGame::Compose(SceneSerializer::SerializeSnapshot(registry), pinnedSlot(), "pin");
    CHECK_MSG(composed.ok && composed.warning.empty(), composed.error + composed.warning);
    const std::string expected = R"slot({
  "Version": 1,
  "Slot": {
    "Name": "pin",
    "PlayTime": 1.5,
    "Scene": "assets/scenes/Pin.scene",
    "EngineVersion": "pin-engine",
    "SavedAt": 1798000000
  },
  "Snapshot": {
    "Version": 3,
    "Scene": "MainScene",
    "NextEntityId": 3,
    "Physics": {
      "Gravity": [0, -9.81000042, 0],
      "GroundPlane": false,
      "GroundPlaneY": 0
    },
    "Simulation": {
      "TickRate": 59.9999962
    },
    "Environment": {
      "Hdri": "",
      "Intensity": 1
    },
    "Rendering": {
      "BloomThreshold": 1,
      "BloomSoftKnee": 0.5,
      "BloomIntensity": 0.550000012,
      "Exposure": 1,
      "FogDensity": 0,
      "FogColor": [0.550000012, 0.600000024, 0.680000007],
      "Background": "Sky",
      "BackgroundColor": [0.0860000029, 0.101999998, 0.133000001]
    },
    "Entities": [
      {
        "Id": 1,
        "Tag": "Floor",
        "Transform": {
          "Position": [0, -0.5, 0],
          "Rotation": [0, 0, 0],
          "Scale": [1, 1, 1]
        },
        "BoxCollider": {
          "Size": [20, 1, 20],
          "Center": [0, 0, 0],
          "IsTrigger": false,
          "Layer": 1,
          "CollidesWith": 4294967295
        },
        "HasRenderable": false
      },
      {
        "Id": 2,
        "Tag": "Crate",
        "Transform": {
          "Position": [1, 0.5, -0.25],
          "Rotation": [0, 0, 0],
          "Scale": [1, 1, 1]
        },
        "RigidBody": {
          "Velocity": [0, 0, 0],
          "Mass": 1,
          "UseGravity": true,
          "Restitution": 0.300000012,
          "Friction": 0.400000006,
          "LinearDamping": 0,
          "AngularVelocity": [0, 0, 0],
          "AngularDamping": 0.0500000007,
          "FreezeRotation": false,
          "LockPosition": [false, false, false],
          "LockRotation": [false, false, false],
          "AllowSleep": true,
          "IsKinematic": false
        },
        "BoxCollider": {
          "Size": [1, 1, 1],
          "Center": [0, 0, 0],
          "IsTrigger": false,
          "Layer": 1,
          "CollidesWith": 4294967295
        },
        "Script": {
          "Name": "Counter",
          "Enabled": true,
          "Parameters": {}
        },
        "HasRenderable": false
      }
    ]
  }
}

)slot";   // the writer's newline and Compose's own: both are part of the pinned bytes

    CHECK_MSG(composed.text == expected, "the Gameplay envelope of the pinned world moved:\n" + composed.text);
}

// ---- the worlds -----------------------------------------------------------------------------------------------------------------------

// Each world is built in code, written as a scene, and run by a host. What a layer does in it is keyed to the SimulationClock's tick (which a checkpoint carries), never to a counter
// of its own, so a restored run does the same things at the same ticks.
static std::uint64_t tickOf(const entt::registry& registry) {
    const SimulationClock* clock = registry.ctx().find<const SimulationClock>();
    return clock != nullptr ? clock->tick : 0;
}

static std::vector<entt::entity> allNamed(const entt::registry& registry, const char* tag) {
    std::vector<entt::entity> found;
    EntityLookup::FindAllByName(registry, tag, found);
    return found;
}

static entt::entity named(entt::registry& registry, const std::string& tag, const glm::vec3& at) {
    const entt::entity e = registry.create();
    registry.emplace<TagComponent>(e, TagComponent{tag});
    registry.emplace<TransformComponent>(e).position = at;
    EntityIds::AssignIfInUse(registry, e);
    return e;
}

static entt::entity box(entt::registry& registry, const std::string& tag, const glm::vec3& at, bool body, const glm::vec3& size = glm::vec3(1.0f)) {
    const entt::entity e = named(registry, tag, at);
    registry.emplace<BoxColliderComponent>(e).size = size;
    if (body) registry.emplace<RigidBodyComponent>(e);
    return e;
}

static void writeScene(entt::registry& registry, const fs::path& file) { CHECK(SceneSerializer::Serialize(registry, file.string()).ok); }

static void writeFloorOnly(const fs::path& file) {
    entt::registry registry;
    EntityIds::Attach(registry);
    box(registry, "Floor", glm::vec3(0.0f, -0.5f, 0.0f), false, glm::vec3(60.0f, 1.0f, 60.0f));
    writeScene(registry, file);
}

// HANDLES AND ORDERS: a stack of crates with the same x (the solver's order, which the pools give, breaks their ties), entities spawned and destroyed (the freed handles are reused, with their versions),
// and ghosts created with no id, which a restore must not give one.
struct ChurnLayer final : EngineLayer {
    const char* Name() const override { return "Churn"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const std::uint64_t tick = tickOf(registry);
        if (tick % 7 == 3) {
            const float x = RandomService::Get(registry).Stream("churn").Unit() * 4.0f - 2.0f;
            box(registry, "Spawn", glm::vec3(x, 6.0f, 2.0f), true);
        }
        if (tick % 11 == 5) {
            const std::vector<entt::entity> spawns = allNamed(registry, "Spawn");
            if (spawns.size() > 2) registry.destroy(spawns.front());
        }
        if (tick % 13 == 1) {
            for (const entt::entity ghost : allNamed(registry, "Ghost")) registry.destroy(ghost);
            const entt::entity ghost = registry.create();
            registry.emplace<TagComponent>(ghost, TagComponent{"Ghost"});
            registry.emplace<TransformComponent>(ghost).position = glm::vec3(static_cast<float>(tick), 20.0f, 0.0f);
        }
    }
};

static Game churnGame() {
    Game game;
    game.write = [](const fs::path& world, const fs::path& start) {
        entt::registry registry;
        EntityIds::Attach(registry);
        box(registry, "Floor", glm::vec3(0.0f, -0.5f, 0.0f), false, glm::vec3(30.0f, 1.0f, 30.0f));
        for (int i = 0; i < 6; ++i) box(registry, "Stacked", glm::vec3(0.0f, 0.51f + 1.01f * static_cast<float>(i), 0.0f), true);
        writeScene(registry, world);
        writeFloorOnly(start);
    };
    game.setUp = [](SimulationHost& host) { host.PushLayer(std::make_unique<ChurnLayer>()); };
    return game;
}

// COMPONENT RUNNING STATE: a moving platform with a pause, a character standing on it, a camera that follows the character and shakes, a tween, a joint that breaks under a
// weight, a flickering light, a script's own state, and interpolation both ways (the dynamic bodies' own and a camera's).
struct CharacterLayer final : EngineLayer {
    const char* Name() const override { return "Characters"; }
    void OnFixedUpdate(entt::registry& registry, float dt) override {
        const std::uint64_t tick = tickOf(registry);
        const entt::entity walker = EntityLookup::FindByName(registry, "Walker");
        if (walker != entt::null) CharacterController::Move(registry, walker, glm::vec3(0.15f, -4.0f, 0.0f), dt);
        const entt::entity camera = EntityLookup::FindByName(registry, "Camera");
        if (camera != entt::null) {
            if (tick == 1 && !registry.all_of<InterpolatedCameraComponent>(camera)) registry.emplace<InterpolatedCameraComponent>(camera);
            if (tick % 40 == 20) CameraFollowSystem::AddTrauma(registry, camera, 0.8f);
            if (tick == 15) registry.get<CameraFollowComponent>(camera).zoomTarget = 6.0f;   // a zoom the rig is still making at the save
        }
        const entt::entity tweened = EntityLookup::FindByName(registry, "Tweened");
        if (tweened != entt::null && tick == 10) {
            const float from[4] = {0.0f, 3.0f, -3.0f, 0.0f};
            const float to[4] = {4.0f, 5.0f, -3.0f, 0.0f};
            TweenSystem::Start(registry, tweened, TweenTarget::Position, 3, from, to, 0.75f, TweenLoop::PingPong);
        }
        const entt::entity weight = EntityLookup::FindByName(registry, "Weight");
        if (weight != entt::null && tick == 45) registry.get<RigidBodyComponent>(weight).velocity = glm::vec3(0.0f, -30.0f, 0.0f);
    }
};

static void writeComponentWorld(const fs::path& world) {
    entt::registry registry;
    EntityIds::Attach(registry);
    PhysicsSettings& physics = registry.ctx().emplace<PhysicsSettings>();
    physics.interpolateDynamicBodies = true;
    box(registry, "Floor", glm::vec3(0.0f, -0.5f, 0.0f), false, glm::vec3(60.0f, 1.0f, 60.0f));

    const entt::entity platform = box(registry, "Platform", glm::vec3(0.0f, 1.0f, 0.0f), true, glm::vec3(3.0f, 0.5f, 3.0f));
    registry.get<RigidBodyComponent>(platform).isKinematic = true;
    MovingPlatformComponent& path = registry.emplace<MovingPlatformComponent>(platform);
    path.waypoints = {glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(2.0f, 1.0f, 0.0f)};
    path.speed = 2.0f;
    path.pingPong = true;
    path.pauseTicks = 25;

    const entt::entity walker = named(registry, "Walker", glm::vec3(0.0f, 2.3f, 0.0f));
    registry.emplace<CapsuleColliderComponent>(walker);
    registry.emplace<RigidBodyComponent>(walker).isKinematic = true;
    registry.emplace<CharacterControllerComponent>(walker);

    const entt::entity camera = named(registry, "Camera", glm::vec3(0.0f, 2.0f, 8.0f));
    registry.emplace<CameraComponent>(camera).projection = CameraComponent::Projection::Orthographic;
    CameraFollowComponent& follow = registry.emplace<CameraFollowComponent>(camera);
    follow.target = EntityRef{EntityIds::Of(registry, walker)};

    named(registry, "Tweened", glm::vec3(0.0f, 3.0f, -3.0f));

    // A weight hung by a joint from a static anchor, which a shove at tick 45 breaks.
    const entt::entity anchor = box(registry, "Anchor", glm::vec3(-8.0f, 6.0f, 0.0f), false, glm::vec3(0.5f));
    const entt::entity weight = box(registry, "Weight", glm::vec3(-8.0f, 4.0f, 0.0f), true, glm::vec3(0.5f));
    JointComponent& joint = registry.emplace<JointComponent>(weight);
    joint.type = JointComponent::Type::Distance;
    joint.connectedBody = anchor;
    joint.distance = 2.0f;
    joint.breakForce = 200.0f;

    const entt::entity lamp = named(registry, "Lamp", glm::vec3(3.0f, 4.0f, 0.0f));
    registry.emplace<LightComponent>(lamp).intensity = 2.0f;
    registry.emplace<ScriptComponent>(lamp).scriptName = "LightFlickerScript";

    const entt::entity conductor = named(registry, "Conductor", glm::vec3(0.0f, 5.0f, 0.0f));
    registry.emplace<ScriptComponent>(conductor).scriptName = "SaveProbe";

    for (int i = 0; i < 3; ++i) box(registry, "Falling", glm::vec3(6.0f, 1.0f + 2.0f * static_cast<float>(i), 0.3f * static_cast<float>(i)), true);
    box(registry, "Resting", glm::vec3(10.0f, 0.501f, 0.0f), true);   // already on the floor: counting towards sleep at tick 25, asleep at 68
    writeScene(registry, world);
}

static Game componentGame(float step = 1.0f / 60.0f) {
    Game game;
    game.step = step;
    game.write = [](const fs::path& world, const fs::path& start) {
        writeComponentWorld(world);
        writeFloorOnly(start);
    };
    game.before = [] { checkpointworlds::registerProbe(); };
    game.setUp = [](SimulationHost& host) { host.PushLayer(std::make_unique<CharacterLayer>()); };
    return game;
}

// WORLD AND DRIVER MEMORY: contact events read back into a recorder (order included), an event every tick, a world hold, a collision exception, the audio ledger, an additive
// scene that is unloaded later, and a parented collider under a hand-interpolated parent.
struct MemoryLayer final : EngineLayer {
    std::string extra;   // the additive scene
    const char* Name() const override { return "Memory"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const std::uint64_t tick = tickOf(registry);
        const entt::entity recorder = EntityLookup::FindByName(registry, "Recorder");
        if (recorder == entt::null) return;
        glm::vec3& record = registry.get<TransformComponent>(recorder).position;
        for (const EventQueue::Event& event : EventQueue::Current(registry)) {
            if (event.kind == 1000) record.x += 1.0f;
            if (event.kind == EventQueue::kSceneLoaded) record.y += 1000.0f;
        }
        EventQueue::Event ping;
        ping.kind = 1000;
        EventQueue::Emit(registry, ping);

        // What the tracker says is touching, in the order it says it: entering and leaving are both counted, and the order folded in.
        if (auto* const* tracker = registry.ctx().find<ContactTracker*>()) {
            std::vector<entt::entity> readers = allNamed(registry, "Probe");
            readers.push_back(EntityLookup::FindByName(registry, "Sensor"));   // every probe leaves it at once: the order of its list is the order the exits were walked in
            for (const entt::entity self : readers) {
                const std::vector<ContactTracker::Event>* contacts = (*tracker)->For(self);
                if (contacts == nullptr) continue;
                for (const ContactTracker::Event& contact : *contacts) {
                    if (contact.phase == ContactTracker::Phase::Stay) continue;
                    // Whole numbers below 2^24, so exact; 131 has no short cycle mod 65521 (31 mod 9973 does, and two orders came out the same).
                    record.z = std::fmod(record.z * 131.0f + static_cast<float>(entt::to_integral(contact.other) % 997) + 1000.0f * static_cast<float>(contact.phase), 65521.0f);
                }
            }
        }

        if (tick == 5) {
            const entt::entity faller = EntityLookup::FindByName(registry, "Faller");
            const entt::entity shelf = EntityLookup::FindByName(registry, "Shelf");
            CHECK(PhysicsSystem::IgnoreCollision(registry, faller, shelf));
            AudioPlayParams loop;
            loop.loop = true;
            AudioLedger::For(registry).Play("assets/audio/ambient.wav", loop);
        }
        if (tick == 6) (*registry.ctx().find<SceneManager*>())->RequestAdditive(extra, 1);
        if (tick == 40) AudioLedger::For(registry).Play("assets/audio/ambient.wav", AudioPlayParams{});
        if (tick == 47) TimeControl::Get(registry).RequestWorldHold(9);
        if (tick == 80) {
            // Both probes leave the sensor in one tick (two exits at once, in the order the set is walked).
            const entt::entity sensor = EntityLookup::FindByName(registry, "Sensor");
            registry.get<TransformComponent>(sensor).position.x += 100.0f;
        }
        if (tick == 90) (*registry.ctx().find<SceneManager*>())->RequestUnload(1);
        if (tick == 95) AudioLedger::For(registry).Play("assets/audio/ambient.wav", AudioPlayParams{});
        const entt::entity carrier = EntityLookup::FindByName(registry, "Carrier");
        if (carrier != entt::null) registry.get<TransformComponent>(carrier).position.x = -6.0f + 0.03f * static_cast<float>(tick % 100);
    }
};

static void writeMemoryWorld(const fs::path& world, const fs::path& extra) {
    entt::registry registry;
    EntityIds::Attach(registry);
    PhysicsSettings& physics = registry.ctx().emplace<PhysicsSettings>();
    physics.interpolateDynamicBodies = true;
    CHECK(!physics.sortedContactExits);   // the unsorted walk, whose order the saved run's sets decide
    box(registry, "Floor", glm::vec3(0.0f, -0.5f, 0.0f), false, glm::vec3(60.0f, 1.0f, 60.0f));
    named(registry, "Recorder", glm::vec3(0.0f, 30.0f, 0.0f));
    const entt::entity sensor = box(registry, "Sensor", glm::vec3(4.0f, 0.5f, 0.0f), false, glm::vec3(16.0f, 2.0f, 4.0f));
    registry.get<BoxColliderComponent>(sensor).isTrigger = true;
    for (int i = 0; i < 12; ++i) box(registry, "Probe", glm::vec3(-2.0f + 1.05f * static_cast<float>(i), 0.6f + 0.02f * static_cast<float>(i % 3), 0.0f), true);
    box(registry, "Shelf", glm::vec3(0.0f, 3.0f, 8.0f), false, glm::vec3(2.0f, 0.4f, 2.0f));
    box(registry, "Faller", glm::vec3(0.0f, 9.0f, 8.0f), true);
    // A collider that is a child of a parent which is interpolated by hand and moved by the layer, with a ball resting on it.
    const entt::entity carrier = named(registry, "Carrier", glm::vec3(-6.0f, 2.0f, -6.0f));
    registry.emplace<InterpolatedTransformComponent>(carrier);
    const entt::entity ledge = box(registry, "Ledge", glm::vec3(0.0f), false, glm::vec3(3.0f, 0.3f, 3.0f));
    CHECK(TransformSystem::SetParent(registry, ledge, carrier));
    box(registry, "Rider", glm::vec3(-6.0f, 3.0f, -6.0f), true, glm::vec3(0.5f));
    writeScene(registry, world);

    entt::registry other;
    EntityIds::Attach(other);
    box(other, "Extra", glm::vec3(10.0f, 4.0f, 10.0f), true);
    box(other, "Extra", glm::vec3(10.0f, 6.0f, 10.0f), true);
    writeScene(other, extra);
}

static Game memoryGame(const fs::path& extra, float step = 1.0f / 60.0f) {
    Game game;
    game.step = step;
    game.write = [extra](const fs::path& world, const fs::path& start) {
        writeMemoryWorld(world, extra);
        writeFloorOnly(start);
    };
    game.setUp = [extra](SimulationHost& host) {
        auto layer = std::make_unique<MemoryLayer>();
        layer->extra = extra.string();
        host.PushLayer(std::move(layer));
    };
    return game;
}

// A WORLD HELD BY NAME (SetWorldHeld, the pause menu's hold, not the counted one): the crates wait, the layer goes on spawning, and the release comes from the tick.
struct PauseLayer final : EngineLayer {
    const char* Name() const override { return "Pause"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const std::uint64_t tick = tickOf(registry);
        if (tick == 20) TimeControl::Get(registry).SetWorldHeld(true);
        if (tick == 50) TimeControl::Get(registry).SetWorldHeld(false);
    }
};

static Game pausedGame() {
    Game game = churnGame();
    game.setUp = [](SimulationHost& host) {
        host.PushLayer(std::make_unique<ChurnLayer>());
        host.PushLayer(std::make_unique<PauseLayer>());
    };
    return game;
}

// A SLOT TAKEN BEFORE THE FIRST TICK AFTER A LOAD (an autosave at level start): the SCENE_LOADED that tick owes travels with it.
struct ArrivalLayer final : EngineLayer {
    const char* Name() const override { return "Arrival"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const entt::entity recorder = EntityLookup::FindByName(registry, "Recorder");
        if (recorder == entt::null) return;
        for (const EventQueue::Event& event : EventQueue::Current(registry)) {
            if (event.kind == EventQueue::kSceneLoaded) registry.get<TransformComponent>(recorder).position.y += 1000.0f;
        }
    }
};

// ---- the contract ---------------------------------------------------------------------------------------------------------------------

static void testHandlesAndPoolOrdersComeBack() {
    checkResumes("churn", churnGame(), 30, 90);
    checkResumes("churn-later", churnGame(), 101, 60);
}

static void testComponentRunningStateComesBack() {
    const auto find = [](entt::registry& r, const char* name) { return EntityLookup::FindByName(r, name); };
    const auto broken = [find](entt::registry& r) { return r.get<JointComponent>(find(r, "Weight")).broken; };

    Game game = componentGame();
    game.atSave = [find, broken](entt::registry& r) {
        CHECK(TweenSystem::IsActive(r, find(r, "Tweened"), 1));
        CHECK(!broken(r));
        CHECK(r.get<CameraFollowComponent>(find(r, "Camera")).trauma > 0.0f);
        CHECK_MSG(r.get<CameraFollowComponent>(find(r, "Camera")).zoomVelocity != 0.0f, "not mid zoom");
        CHECK(r.get<CharacterControllerComponent>(find(r, "Walker")).state.grounded);
        CHECK(r.all_of<InterpolatedCameraComponent>(find(r, "Camera")));
        CHECK(r.ctx().get<SimulationClock>().tick >= 20);
        const RigidBodyComponent& resting = r.get<RigidBodyComponent>(find(r, "Resting"));
        CHECK_MSG(!resting.isSleeping && resting.sleepTimer > 0.0f, "not mid sleep count: " + std::to_string(resting.sleepTimer));
    };
    checkResumes("components", game, 25, 90);

    game.atSave = [find, broken](entt::registry& r) {
        CHECK(broken(r));
        CHECK_MSG(r.get<MovingPlatformComponent>(find(r, "Platform")).pauseLeft > 0, std::to_string(r.get<MovingPlatformComponent>(find(r, "Platform")).pauseLeft));
        CHECK(r.get<RigidBodyComponent>(find(r, "Resting")).isSleeping);
    };
    checkResumes("components-2", game, 68, 90);   // the joint broken, the platform waiting at an end

    Game uneven = componentGame(1.0f / 50.0f);   // a frame that leaves a remainder in the accumulator
    checkResumes("components-50hz", uneven, 33, 90);
}

// PROJECTILES (HP1) caught in flight: one inside the wall it has pierced, one with its one ricochet spent and another surface ahead, one with a lifetime half run. None of that is in the scene.
// A compound body at rest on the floor (HP12): its events name its parts, and the slot keeps them.
static Game compoundGame() {
    Game game;
    game.write = [](const fs::path& world, const fs::path& start) {
        entt::registry registry;
        EntityIds::Attach(registry);
        box(registry, "Floor", glm::vec3(0.0f, -0.5f, 0.0f), false, glm::vec3(60.0f, 1.0f, 60.0f));
        const entt::entity bench = named(registry, "Bench", glm::vec3(0.0f, 1.0f, 0.0f));
        auto& compound = registry.emplace<CompoundColliderComponent>(bench);
        ColliderPart top;
        top.center = glm::vec3(0.0f, 0.5f, 0.0f);
        top.size = glm::vec3(4.0f, 0.2f, 1.0f);
        ColliderPart left;
        left.center = glm::vec3(-1.5f, 0.0f, 0.0f);
        left.size = glm::vec3(0.4f, 0.8f, 1.0f);
        ColliderPart right = left;
        right.center.x = 1.5f;
        compound.parts = {top, left, right};
        registry.emplace<RigidBodyComponent>(bench).mass = 5.0f;
        writeScene(registry, world);
        writeFloorOnly(start);
    };
    return game;
}

static std::vector<ContactTracker::Event> eventsOf(entt::registry& registry, const char* name) {
    if (auto* const* tracker = registry.ctx().find<ContactTracker*>()) {
        if (const std::vector<ContactTracker::Event>* events = (*tracker)->For(EntityLookup::FindByName(registry, name))) return *events;
    }
    return {};
}

static void testACompoundAndItsContactsComeBack() {
    Game game = compoundGame();
    std::vector<ContactTracker::Event> saved;
    game.atSave = [&saved](entt::registry& r) { saved = eventsOf(r, "Floor"); };
    const fs::path root = scratch("compound");
    const fs::path world = root / "world.scene";
    const fs::path start = root / "start.scene";
    game.write(world, start);
    const Run original = runOriginal(game, world, root / "slot", 90, 40);
    std::vector<ContactTracker::Event> back;
    game.atSave = nullptr;
    const Run restored = runRestored(game, start, root / "slot", 40, runtimeRestore(), [&back](SimulationHost& host) { back = eventsOf(host.Registry(), "Floor"); });
    const Comparison same = compare(original.trail, restored.trail);
    CHECK_MSG(same.compared == 41 && same.differing == 0, "a resting compound resumed differently, first at " + std::to_string(same.first));
    CHECK(original.end.scene == restored.end.scene);
    CHECK(original.end.block == restored.end.block);

    // The events the slot put back are the saved ones, the parts included.
    CHECK_MSG(!saved.empty() && saved.front().part != kNoPart, "the floor's event does not name a part");
    CHECK_EQ(back.size(), saved.size());
    for (std::size_t i = 0; i < back.size() && i < saved.size(); ++i) {
        CHECK_EQ(back[i].part, saved[i].part);
        CHECK_EQ(back[i].selfPart, saved[i].selfPart);
    }
}

static Game projectileGame() {
    Game game;
    game.write = [](const fs::path& world, const fs::path& start) {
        entt::registry registry;
        EntityIds::Attach(registry);
        box(registry, "Floor", glm::vec3(0.0f, -0.5f, 0.0f), false, glm::vec3(60.0f, 1.0f, 60.0f));
        box(registry, "Block", glm::vec3(5.0f, 1.0f, 0.0f), false, glm::vec3(2.0f, 2.0f, 2.0f));
        box(registry, "Ceiling", glm::vec3(-3.0f, 3.25f, 0.0f), false, glm::vec3(1.0f, 0.5f, 1.0f));
        const auto shot = [&registry](const char* tag, const glm::vec3& at, const glm::vec3& velocity) -> ProjectileComponent& {
            auto& projectile = registry.emplace<ProjectileComponent>(named(registry, tag, at));
            projectile.velocity = velocity;
            projectile.gravityScale = 0.0f;
            return projectile;
        };
        shot("Piercing", glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(12.0f, 0.0f, 0.0f)).pierceCount = 1;
        shot("Ricochet", glm::vec3(-3.0f, 2.0f, 0.0f), glm::vec3(0.0f, -6.0f, 0.0f)).bounceCount = 1;
        shot("Short", glm::vec3(0.0f, 6.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f)).lifetimeTicks = 40;
        writeScene(registry, world);
        writeFloorOnly(start);
    };
    return game;
}

static void testProjectilesInFlightComeBack() {
    Game game = projectileGame();
    game.atSave = [](entt::registry& r) {
        const auto of = [&r](const char* name) -> const ProjectileComponent& { return r.get<ProjectileComponent>(EntityLookup::FindByName(r, name)); };
        CHECK_MSG(of("Piercing").passed.size() == 1 && of("Piercing").pierced == 1, "not inside the wall it pierced");
        CHECK_MSG(of("Ricochet").bounced == 1, "not past its ricochet");
        CHECK(of("Short").ticksAlive == 25);
    };
    game.atEnd = [](entt::registry& r) {
        CHECK_MSG(EntityLookup::FindByName(r, "Ricochet") == entt::entity{entt::null} && EntityLookup::FindByName(r, "Short") == entt::entity{entt::null},
                  "the ricochet ran into the ceiling and the short one ran out, after the save");
    };
    checkResumes("projectiles", game, 25, 60);

    // THE CONTROL for the list: a slot without it resumes another run.
    const fs::path root = scratch("projectiles-list");
    const fs::path world = root / "world.scene";
    const fs::path start = root / "start.scene";
    game.write(world, start);
    const Run original = runOriginal(game, world, root / "slot", 25, 60);
    std::string text = slurp(root / "slot" / "checkpoint.sav");
    const std::size_t at = text.find("\"Projectiles\"");
    CHECK_MSG(at != std::string::npos, "no list in the slot");
    if (at != std::string::npos) {
        std::size_t end = text.find('[', at);
        for (int depth = 0; end < text.size(); ++end) {
            if (text[end] == '[') ++depth;
            if (text[end] == ']' && --depth == 0) break;
        }
        ++end;
        while (end < text.size() && (text[end] == ',' || std::isspace(static_cast<unsigned char>(text[end])))) ++end;   // and the comma that joined it to the next key
        text.erase(at, end - at);
        const fs::path folder = root / "cut";
        fs::create_directories(folder);
        std::ofstream(folder / "checkpoint.sav", std::ios::binary) << text;
        const Run restored = runRestored(game, start, folder, 60);
        CHECK_MSG(compare(original.trail, restored.trail).differing > 0, "a slot with the projectiles' running state cut out brought the same run back");
    }
    std::error_code ec;
    fs::remove_all(root, ec);
}

static void testAnIndefiniteWorldHoldComesBack() {
    Game game = pausedGame();
    game.atSave = [](entt::registry& r) { CHECK_MSG(TimeControl::Get(r).worldHeld && TimeControl::Get(r).holdTicksRemaining == 0, "not held by name"); };
    checkResumes("paused", game, 35, 60);
}

static void testAnOwedSceneLoadedComesBack() {
    const fs::path root = scratch("arrival");
    const fs::path world = root / "world.scene";
    Game game;
    game.write = [](const fs::path& full, const fs::path& start) {
        entt::registry registry;
        EntityIds::Attach(registry);
        box(registry, "Floor", glm::vec3(0.0f, -0.5f, 0.0f), false, glm::vec3(30.0f, 1.0f, 30.0f));
        named(registry, "Recorder", glm::vec3(0.0f, 30.0f, 0.0f));
        writeScene(registry, full);
        writeFloorOnly(start);
    };
    game.setUp = [](SimulationHost& host) { host.PushLayer(std::make_unique<ArrivalLayer>()); };
    const auto seenOnce = [](entt::registry& r) {
        const float y = r.get<TransformComponent>(EntityLookup::FindByName(r, "Recorder")).position.y;
        CHECK_MSG(y == 1030.0f, "SCENE_LOADED seen once: " + std::to_string(y));   // the recorder stands at 30
    };
    game.atEnd = seenOnce;
    game.write(world, root / "start.scene");
    const Run original = runOriginal(game, world, root / "slot", 0, 10);
    CHECK(contains(slurp(root / "slot" / "checkpoint.sav"), "\"SceneLoadedOwed\": true"));
    const Run restored = runRestored(game, root / "start.scene", root / "slot", 10, runtimeRestore(), [](SimulationHost&) {});
    const Comparison same = compare(original.trail, restored.trail);
    CHECK_MSG(same.compared == 11 && same.differing == 0, std::to_string(same.differing) + " of " + std::to_string(same.compared) + " hashes differ, the first at " + std::to_string(same.first));
    CHECK_MSG(original.end.scene == restored.end.scene, "the scene at the end differs");
    CHECK_MSG(original.end.block == restored.end.block, "the block at the end differs:\n" + original.end.block + "\n" + restored.end.block);
    std::error_code ec;
    fs::remove_all(root, ec);
}

static void testWorldAndDriverMemoryComesBack() {
    const fs::path extra = scratch("extra") / "extra.scene";
    const auto record = [](entt::registry& r) { return r.get<TransformComponent>(EntityLookup::FindByName(r, "Recorder")).position; };
    const auto faller = [](entt::registry& r) { return r.get<TransformComponent>(EntityLookup::FindByName(r, "Faller")).position.y; };

    Game game = memoryGame(extra);
    game.atSave = [](entt::registry& r) {
        CHECK(!EventQueue::Pending(r).empty());
        const LoadedScenes* scenes = SceneMembership::Find(r);
        CHECK(scenes != nullptr && scenes->scenes.size() == 1);
        CHECK(r.ctx().get<AudioLedger>().EntryCount() == 1);
        CHECK(!r.ctx().get<CollisionExceptions>().pairs.empty());
    };
    game.atEnd = [record, faller](entt::registry& r) {
        const glm::vec3 seen = record(r);
        CHECK_MSG(seen.y == 1030.0f, "SCENE_LOADED seen once: " + std::to_string(seen.y));   // the recorder stands at 30
        CHECK_MSG(seen.z != 0.0f, "no contact was entered or left");
        CHECK(faller(r) < 3.0f);   // through the shelf it is excepted from
        CHECK(SceneMembership::Find(r)->scenes.empty());
    };
    checkResumes("memory", game, 20, 90);        // before the hold and the two exits

    game.atSave = [](entt::registry& r) { CHECK(TimeControl::Get(r).holdTicksRemaining > 0); };
    game.atEnd = {};
    checkResumes("memory-held", game, 52, 90);   // mid hold

    // Every save around the tick the sensor leaves (twelve pairs exit at once): one of them makes the first tick after the restore the one that reports them, in the order the saved
    // run's sets were walked.
    game.atSave = {};
    for (int saveAt = 76; saveAt <= 92; ++saveAt) checkResumes("memory-exits", game, saveAt, 30);

    Game uneven = memoryGame(extra, 1.0f / 50.0f);
    checkResumes("memory-50hz", uneven, 66, 60);   // a parented collider under an interpolated parent at a step with a remainder
    std::error_code ec;
    fs::remove_all(extra.parent_path(), ec);
}

// The same slot restored into the world that wrote it, after it has gone on: nothing of the later frames may be left in what comes back.
static void checkRewinds(const char* what, const Game& game, int saveAt, int frames) {
    const fs::path root = scratch(what);
    const fs::path world = root / "world.scene";
    game.write(world, root / "start.scene");
    restProcess();
    {
        game.before();
        SimulationHost host(headlessOptions(world, game.step));
        game.setUp(host);
        host.RunFrames(saveAt);
        const sg::WriteResult written = sg::Write(root / "slot", "checkpoint", host.Registry(), runtimeOptions());
        CHECK_MSG(written.ok, written.error);
        std::vector<std::uint64_t> first{host.Hash()};
        for (int i = 0; i < frames; ++i) {
            host.RunFrames(1);
            first.push_back(host.Hash());
        }
        const End ended = endOf(host);
        host.RunFrames(17);
        const sg::RestoreResult restored = sg::Restore(host.Registry(), root / "slot", "checkpoint", runtimeRestore());
        CHECK_MSG(restored.queued, restored.error);
        host.RunFrames(1);
        std::vector<std::uint64_t> again{host.Hash()};
        for (int i = 0; i < frames; ++i) {
            host.RunFrames(1);
            again.push_back(host.Hash());
        }
        const Comparison same = compare(first, again);
        CHECK_MSG(same.differing == 0, std::string(what) + ": " + std::to_string(same.differing) + " hashes differ after a rewind, the first at " + std::to_string(same.first));
        const End endedAgain = endOf(host);
        CHECK_MSG(ended.scene == endedAgain.scene, std::string(what) + ": the scene at the end differs after a rewind");
        CHECK_MSG(ended.block == endedAgain.block, std::string(what) + ": the block at the end differs after a rewind:\n" + ended.block + "\n" + endedAgain.block);
    }
    restProcess();
    std::error_code ec;
    fs::remove_all(root, ec);
}

static void testARestoreIntoTheWorldThatWroteItRewinds() {
    checkRewinds("rewind-churn", churnGame(), 30, 60);
    checkRewinds("rewind-components", componentGame(), 25, 90);
    const fs::path extra = scratch("extra-rewind") / "extra.scene";
    checkRewinds("rewind-memory", memoryGame(extra), 52, 90);
    std::error_code ec;
    fs::remove_all(extra.parent_path(), ec);
}

// A game with state of its own: a counter that only the game knows (a StateHash contributor and its runtime partner) and a component of its own, whose values the partner carries and
// whose pool order RegisterStorage keeps.
struct Charge {
    int value{0};
};

struct ChargeGameState {
    int counter{0};
};

struct ChargeLayer final : EngineLayer {
    ChargeGameState* state{nullptr};
    const char* Name() const override { return "Charges"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const std::uint64_t tick = tickOf(registry);
        ++state->counter;
        if (tick % 9 == 2) {
            const entt::entity e = box(registry, "Charged", glm::vec3(static_cast<float>(tick % 5), 8.0f, 0.0f), true);
            registry.emplace<Charge>(e, Charge{state->counter});
        }
        if (tick % 23 == 7) {
            const std::vector<entt::entity> charged = allNamed(registry, "Charged");
            if (charged.size() > 3) registry.destroy(charged[1]);
        }
        // What the game makes of them depends on the order its own pool is walked in.
        int place = 0;
        for (const entt::entity e : registry.view<Charge>()) state->counter += (++place * registry.get<Charge>(e).value) % 7;
    }
};

static void testAGamesOwnStateTravelsThroughItsHooks() {
    ChargeGameState state;
    StateHash::RegisterContributor("game.charges", [&state](const entt::registry& registry, StateHash::Mixer& out) {
        out.U64(static_cast<std::uint64_t>(state.counter));
        for (const entt::entity e : registry.view<const Charge>()) out.U64(static_cast<std::uint64_t>(registry.get<const Charge>(e).value));
    });
    RuntimeState::RegisterStorage<Charge>("game.Charge");
    int loads = 0;
    RuntimeState::RegisterContributor(
        "game.charges",
        [&state](const entt::registry& registry) {
            std::string out = std::to_string(state.counter);
            for (const entt::entity e : registry.view<const Charge>()) out += " " + std::to_string(entt::to_integral(e)) + " " + std::to_string(registry.get<const Charge>(e).value);
            return out;
        },
        [&state, &loads](entt::registry& registry, const std::string& bytes) {
            ++loads;
            std::istringstream in(bytes);
            if (!(in >> state.counter)) return false;
            std::uint32_t handle = 0;
            int value = 0;
            while (in >> handle >> value) {
                const entt::entity e = static_cast<entt::entity>(handle);
                if (!registry.valid(e)) return false;
                registry.emplace_or_replace<Charge>(e, Charge{value});
            }
            return true;
        });

    Game game;
    game.write = [](const fs::path& world, const fs::path& start) {
        writeFloorOnly(world);
        writeFloorOnly(start);
    };
    game.before = [&state] { state.counter = 0; };
    game.setUp = [&state](SimulationHost& host) {
        auto layer = std::make_unique<ChargeLayer>();
        layer->state = &state;
        host.PushLayer(std::move(layer));
    };
    game.atSave = [&state](entt::registry& r) {
        CHECK(state.counter > 0);
        CHECK(r.view<Charge>().size() > 3);
    };
    checkResumes("charges", game, 60, 60, 1);
    CHECK_MSG(loads == 1, std::to_string(loads));   // the partner loads once for the one Runtime restore: the Gameplay control must not call it

    RuntimeState::ClearContributors();
    RuntimeState::ClearStorages();
    StateHash::ClearContributors();
    StateHash::RegisterExtendedCoverage();
}

// What the block holds is used: each of these values changed in the file, and nothing else, makes a different run.
static void testEveryPartOfTheBlockIsUsed() {
    const fs::path root = scratch("used");
    const fs::path world = root / "world.scene";
    const fs::path start = root / "start.scene";
    const Game game = componentGame(1.0f / 50.0f);
    Game watched = game;
    watched.atSave = [](entt::registry& r) {
        const RuntimeState::DriverState driver = r.ctx().get<RuntimeState::DriverHooks>().capture();
        CHECK(driver.accumulator > 0.0f);
    };
    watched.write(world, start);
    const Run original = runOriginal(watched, world, root / "slot", 33, 60);
    const std::string whole = slurp(root / "slot" / "checkpoint.sav");

    // The text with the value that follows `key` (a quoted string or a number) replaced.
    const auto with = [&whole](const std::string& key, const std::string& value) {
        const std::size_t at = whole.find(key);
        CHECK_MSG(at != std::string::npos, key);
        if (at == std::string::npos) return whole;
        const std::size_t from = at + key.size();
        const std::size_t to = whole[from] == '"' ? whole.find('"', from + 1) + 1 : whole.find_first_of(",\n}]", from);
        return whole.substr(0, from) + value + whole.substr(to);
    };
    const auto differsWhen = [&](const char* what, const std::string& text) {
        CHECK_MSG(text != whole, std::string(what) + ": nothing was changed");
        const fs::path folder = root / what;
        fs::create_directories(folder);
        std::ofstream(folder / "checkpoint.sav", std::ios::binary) << text;
        const Run restored = runRestored(game, start, folder, 60);
        CHECK_MSG(compare(original.trail, restored.trail).differing > 0 || original.end.block != restored.end.block, std::string(what) + " is not used");
    };
    differsWhen("accumulator", with("\"Accumulator\": ", "\"00000000\""));
    differsWhen("tick", with("\"Tick\": ", "\"7\""));
    std::error_code ec;
    fs::remove_all(root, ec);
}

// Every component type the engine's headers declare has a rule that says how a checkpoint carries it, so one added later cannot be left out without anyone saying so.
static void testEveryComponentTypeHasAStorageRule() {
    std::set<std::string> ruled;
    std::set<entt::id_type> ids;
    std::set<std::string> names;
    for (const RuntimeState::StorageRule& rule : RuntimeState::EngineStorages()) {
        ruled.insert(rule.type);
        CHECK_MSG(ids.insert(rule.id).second, rule.type);
        CHECK_MSG(names.insert(rule.name).second, rule.name);
        const bool notCarried = rule.carry == RuntimeState::Carry::Derived || rule.carry == RuntimeState::Carry::Presentation;
        if (notCarried) CHECK_MSG(std::string(rule.why).size() > 10, rule.type);
    }
    const std::regex declared("^\\s*struct\\s+(\\w+Component)\\b\\s*(final\\s*)?(\\{.*)?$");
    int found = 0;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator("src")) {
        if (entry.path().extension() != ".hpp" && entry.path().extension() != ".h") continue;
        std::istringstream lines(slurp(entry.path()));
        for (std::string line; std::getline(lines, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::smatch match;
            if (!std::regex_match(line, match, declared)) continue;
            ++found;
            CHECK_MSG(ruled.count(match[1].str()) == 1, match[1].str() + " in " + entry.path().generic_string() + " has no rule in RuntimeState::EngineStorages()");
        }
    }
    CHECK_MSG(found >= 55, std::to_string(found) + " component types were found, so the scan is not looking where they are");
}

static void testARuntimeSlotResumesTheMeasuredWorldBitForBit() {
    checkResumes("measured", measuredGame(), checkpointworlds::kSaveAt, checkpointworlds::kContinue);
    // Early, while the crates are still falling and settling (mid sleep count, mid approach memory).
    checkResumes("early", measuredGame(), 1, 90);
    checkResumes("settling", measuredGame(), 37, 90);
}

// ---- refusals on restore ------------------------------------------------------------------------------------------------------------

// The slot `text` written into `folder` and restored as a checkpoint: refused, with `word` in the sentence, nothing queued.
static void restoreRefused(const fs::path& folder, const std::string& text, const std::string& word, SimulationHost& host) {
    CHECK(sg::WriteEnvelope(folder, "checkpoint", text).ok);
    const std::uint64_t before = host.Hash();
    const sg::RestoreResult restored = sg::Restore(host.Registry(), folder, "checkpoint", runtimeRestore());
    CHECK_MSG(!restored.queued && contains(restored.error, word), "expected a refusal about " + word + ", got: " + (restored.queued ? "queued" : restored.error));
    SceneManager* manager = *host.Registry().ctx().find<SceneManager*>();
    CHECK(!manager->HasPending());
    CHECK(host.Hash() == before);
}

// `text` with its first `from` replaced by `to`; a check that there was one, so that a changed layout cannot make a case pass for nothing.
static std::string altered(const std::string& text, const std::string& from, const std::string& to) {
    const std::size_t at = text.find(from);
    CHECK_MSG(at != std::string::npos, "the slot has no " + from);
    if (at == std::string::npos) return text;
    return text.substr(0, at) + to + text.substr(at + from.size());
}

static void testADamagedOrForeignBlockIsRefusedWithNothingQueued() {
    const fs::path root = scratch("refusals");
    const fs::path world = root / "world.scene";
    const fs::path start = root / "start.scene";
    const Game game = measuredGame();
    game.write(world, start);
    const Run original = runOriginal(game, world, root / "saves", 30, 1);
    CHECK(original.saved);
    const std::string whole = slurp(root / "saves" / "checkpoint.sav");
    CHECK(contains(whole, "\"Runtime\": {"));
    CHECK(contains(whole, "\"RuntimeVersion\": 1"));

    restProcess();
    {
        game.before();
        SimulationHost host(headlessOptions(start));
        game.setUp(host);
        host.RunFrames(1);
        const fs::path saves = root / "hostile";

        // A slot of the other kind.
        sg::WriteOptions gameplay = runtimeOptions();
        gameplay.mode = sg::SnapshotMode::Gameplay;
        CHECK(sg::Write(saves, "checkpoint", host.Registry(), gameplay).ok);
        const std::string plain = slurp(saves / "checkpoint.sav");
        CHECK(!contains(plain, "\"Runtime\""));
        restoreRefused(saves, plain, "holds no checkpoint", host);

        restoreRefused(saves, altered(whole, "\"RuntimeVersion\": 1", "\"RuntimeVersion\": 2"), "newer build", host);
        restoreRefused(saves, altered(whole, "\"RuntimeVersion\": 1", "\"RuntimeVersion\": \"one\""), "no version", host);
        // Missing parts.
        restoreRefused(saves, altered(whole, "\"Driver\": {", "\"Drivel\": {"), "not whole", host);
        restoreRefused(saves, altered(whole, "\"Bodies\": [", "\"Bodices\": ["), "not whole", host);
        restoreRefused(saves, altered(whole, "\"Alive\": ", "\"Alive\": 9"), "live entities", host);
        // A value that is not a finite number (the bit pattern of an infinity) where a float is expected.
        restoreRefused(saves, altered(whole, "\"Accumulator\": \"", "\"Accumulator\": \"7f800000\", \"Was\": \""), "finite", host);
        // An entity handle twice.
        restoreRefused(saves, altered(whole, "\"Packed\": [0, 1,", "\"Packed\": [0, 0,"), "one of each index", host);
        // A contributor nobody here registered.
        restoreRefused(saves, altered(whole, "\"Contributors\": {", "\"Contributors\": {\n      \"mystery\": \"00\""), "mystery", host);
    }
    restProcess();
    std::error_code ec;
    fs::remove_all(root, ec);
}

// ---- refusals on write --------------------------------------------------------------------------------------------------------------

namespace {
struct Mystery {
    int value{0};
};

// Asks for the save from inside a tick, once.
struct SaveInTick final : EngineLayer {
    fs::path folder;
    std::string said;
    bool asked{false};
    const char* Name() const override { return "SaveInTick"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        if (asked) return;
        asked = true;
        const sg::WriteResult result = sg::Write(folder, "tick", registry, runtimeOptions());
        said = result.ok ? "ok" : result.error;
    }
};
} // namespace

// A Runtime write refused with `word`, and the old file as it was.
static void writeRefused(const fs::path& folder, SimulationHost& host, const std::string& word) {
    const std::string before = slurp(folder / "checkpoint.sav");
    const sg::WriteResult result = sg::Write(folder, "checkpoint", host.Registry(), runtimeOptions());
    CHECK_MSG(!result.ok && contains(result.error, word), "expected a refusal about " + word + ", got: " + (result.ok ? "ok" : result.error));
    CHECK(slurp(folder / "checkpoint.sav") == before);
}

static void testAWriteThatCouldNotBeRestoredIsRefused() {
    const fs::path root = scratch("write-refusals");
    const fs::path world = root / "world.scene";
    const fs::path start = root / "start.scene";
    const Game game = measuredGame();
    game.write(world, start);
    restProcess();
    {
        game.before();
        SimulationHost host(headlessOptions(world));
        game.setUp(host);
        auto layer = std::make_unique<SaveInTick>();
        layer->folder = root / "saves";
        SaveInTick& inTick = *layer;
        host.PushLayer(std::move(layer));
        host.RunFrames(2);
        CHECK_MSG(contains(inTick.said, "inside one"), inTick.said);
        CHECK(!fs::exists(root / "saves" / "tick.sav"));

        entt::registry& registry = host.Registry();
        CHECK(sg::Write(root / "saves", "checkpoint", registry, runtimeOptions()).ok);

        // A velocity that is not a number.
        const entt::entity crate = EntityLookup::FindByName(registry, "Crate 0");
        CHECK(crate != entt::null);
        const float speed = registry.get<RigidBodyComponent>(crate).velocity.x;
        registry.get<RigidBodyComponent>(crate).velocity.x = std::numeric_limits<float>::quiet_NaN();
        writeRefused(root / "saves", host, "finite");
        registry.get<RigidBodyComponent>(crate).velocity.x = speed;
        CHECK(sg::Write(root / "saves", "checkpoint", registry, runtimeOptions()).ok);

        // Commands waiting.
        auto* commands = registry.ctx().find<ScriptEngine::PendingCommands>();
        if (commands == nullptr) commands = &registry.ctx().emplace<ScriptEngine::PendingCommands>();
        commands->destroys.push_back(crate);
        writeRefused(root / "saves", host, "commands");
        commands->destroys.clear();

        // A load waiting.
        SceneManager* manager = *registry.ctx().find<SceneManager*>();
        manager->RequestLoad(start.string());
        writeRefused(root / "saves", host, "waiting to be applied");
        manager->RequestNew();   // replaces the load; the run is not advanced, so nothing is applied
        writeRefused(root / "saves", host, "waiting to be applied");
    }
    restProcess();
    {
        // A component storage nobody has said anything about, and the two ways out of it.
        game.before();
        SimulationHost host(headlessOptions(world));
        game.setUp(host);
        host.RunFrames(2);
        entt::registry& registry = host.Registry();
        CHECK(sg::Write(root / "saves", "checkpoint", registry, runtimeOptions()).ok);
        const entt::entity crate = EntityLookup::FindByName(registry, "Crate 1");
        registry.emplace<Mystery>(crate, Mystery{7});
        writeRefused(root / "saves", host, "Mystery");
        RuntimeState::RegisterStorage<Mystery>("game.Mystery");
        CHECK(sg::Write(root / "saves", "checkpoint", registry, runtimeOptions()).ok);
        CHECK(contains(slurp(root / "saves" / "checkpoint.sav"), "game.Mystery"));
        RuntimeState::ClearStorages();
        writeRefused(root / "saves", host, "Mystery");
        registry.remove<Mystery>(crate);

        // A state hash contributor with no partner that could bring its state back.
        int counted = 0;
        StateHash::RegisterContributor("counted", [&counted](const entt::registry&, StateHash::Mixer& out) { out.U64(static_cast<std::uint64_t>(counted)); });
        writeRefused(root / "saves", host, "counted");
        RuntimeState::RegisterContributor(
            "counted", [&counted](const entt::registry&) { return std::to_string(counted); },
            [&counted](entt::registry&, const std::string& bytes) {
                counted = std::stoi(bytes);
                return true;
            });
        CHECK(sg::Write(root / "saves", "checkpoint", registry, runtimeOptions()).ok);
        RuntimeState::ClearContributors();
        StateHash::ClearContributors();
        StateHash::RegisterExtendedCoverage();
    }
    restProcess();
    {
        // No driver: nothing holds what a driver holds, and a restore could not be applied by one.
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity e = registry.create();
        registry.emplace<TagComponent>(e, TagComponent{"alone"});
        const sg::WriteResult result = sg::Write(root / "bare", "checkpoint", registry, runtimeOptions());
        CHECK_MSG(!result.ok && contains(result.error, "simulation driver"), result.ok ? "ok" : result.error);
        CHECK(sg::Write(root / "bare", "checkpoint", registry).ok);   // the default mode needs none
    }
    std::error_code ec;
    fs::remove_all(root, ec);
}

// A MOVING PLATFORM'S PATH. The snapshot writes every waypoint, and the reader keeps the first 4096 (a file can make the list as long as it likes), so a checkpoint of a longer path came
// back shorter and said nothing but a log line. A platform can only get one that long from code, and such a checkpoint is refused; the list that fits comes back whole.
static void testAPlatformPathTheReaderWouldCutIsRefused() {
    const fs::path root = scratch("long-path");
    const fs::path world = root / "world.scene";
    const fs::path start = root / "start.scene";
    const Game game = measuredGame();
    game.write(world, start);
    restProcess();
    {
        game.before();
        SimulationHost host(headlessOptions(world));
        game.setUp(host);
        host.RunFrames(2);
        entt::registry& registry = host.Registry();
        const entt::entity crate = EntityLookup::FindByName(registry, "Crate 0");
        CHECK(crate != entt::null);
        MovingPlatformComponent& path = registry.emplace<MovingPlatformComponent>(crate);
        for (std::size_t i = 0; i < 4096; ++i) path.waypoints.push_back(glm::vec3(static_cast<float>(i), 0.0f, 0.0f));
        CHECK(sg::Write(root / "saves", "checkpoint", registry, runtimeOptions()).ok);

        path.waypoints.push_back(glm::vec3(4096.0f, 0.0f, 0.0f));
        writeRefused(root / "saves", host, "waypoints");
        CHECK(sg::Write(root / "gameplay", "checkpoint", registry).ok);   // the default mode is a scene, as it was
    }
    restProcess();
    {
        // The one that was written comes back whole.
        game.before();
        SimulationHost host(headlessOptions(start));
        game.setUp(host);
        const sg::RestoreResult restored = sg::Restore(host.Registry(), root / "saves", "checkpoint", runtimeRestore());
        CHECK_MSG(restored.queued, restored.error);
        host.RunFrames(1);
        std::size_t kept = 0;
        for (auto [e, platform] : host.Registry().view<MovingPlatformComponent>().each()) kept = platform.waypoints.size();
        CHECK_EQ(kept, std::size_t{4096});
    }
    restProcess();
    std::error_code ec;
    fs::remove_all(root, ec);
}

// EVERY NUMBER THE SCENE WOULD WRITE DIFFERENTLY. finiteWorld() (RuntimeState.cpp) names the ones it looks at; every other value of the world travels as text in the snapshot, where one
// that is not finite (or, for a camera rig, not one its field allows) is written as another: the largest float, zero or the default. A checkpoint that did would restore a different
// world, so the Write is refused, says why (naming the field where the codec knows it), leaves the old file alone, and the default (Gameplay) mode writes what it always did.
static void testANumberTheSceneCannotHoldIsRefused() {
    const fs::path root = scratch("write-substituted");
    const fs::path world = root / "world.scene";
    const fs::path start = root / "start.scene";
    const Game game = measuredGame();
    game.write(world, start);
    restProcess();
    {
        game.before();
        SimulationHost host(headlessOptions(world));
        game.setUp(host);
        host.RunFrames(2);
        entt::registry& registry = host.Registry();
        CHECK(sg::Write(root / "saves", "checkpoint", registry, runtimeOptions()).ok);

        const entt::entity crate = EntityLookup::FindByName(registry, "Crate 0");
        CHECK(crate != entt::null);
        const float inf = std::numeric_limits<float>::infinity();
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const auto refused = [&](const char* what, const std::function<void()>& spoil, const std::function<void()>& heal, const std::string& named = {}) {
            spoil();
            const std::string before = slurp(root / "saves" / "checkpoint.sav");
            const sg::WriteResult result = sg::Write(root / "saves", "checkpoint", registry, runtimeOptions());
            CHECK_MSG(!result.ok && contains(result.error, "cannot hold"), std::string(what) + ": " + (result.ok ? "ok" : result.error));
            CHECK_MSG(named.empty() || contains(result.error, named), std::string(what) + " is not named: " + result.error);
            CHECK(slurp(root / "saves" / "checkpoint.sav") == before);
            CHECK_MSG(sg::Write(root / "gameplay", "checkpoint", registry).ok, std::string(what) + ": the default mode writes it as before");
            heal();
            const sg::WriteResult healed = sg::Write(root / "saves", "checkpoint", registry, runtimeOptions());
            CHECK_MSG(healed.ok, std::string(what) + " healed: " + healed.error);
        };
        const auto field = [&](const char* what, float& value, float bad, const std::string& named = {}) {
            const float was = value;
            refused(what, [&value, bad] { value = bad; }, [&value, was] { value = was; }, named);
        };
        RigidBodyComponent& body = registry.get<RigidBodyComponent>(crate);
        BoxColliderComponent& collider = registry.get<BoxColliderComponent>(crate);
        field("max fall speed", body.maxFallSpeed, inf, "MaxFallSpeed");
        field("max linear speed", body.maxLinearSpeed, inf, "MaxLinearSpeed");
        field("friction", body.friction, nan);
        field("restitution", body.restitution, inf);
        field("linear damping", body.linearDamping, inf);
        field("collider size", collider.size.x, inf);

        PhysicsSettings* settings = registry.ctx().find<PhysicsSettings>();
        CHECK(settings != nullptr);
        if (settings != nullptr) field("gravity", settings->gravity.x, nan);

        // A light (ComponentCodec names it) and a camera rig, whose writer puts the default in place of a value its field does not allow, finite or not.
        const entt::entity extra = registry.create();
        EntityIds::AssignIfInUse(registry, extra);
        registry.emplace<TagComponent>(extra, TagComponent{"Extra"});
        registry.emplace<TransformComponent>(extra);
        Light2DComponent& light = registry.emplace<Light2DComponent>(extra);
        field("light intensity", light.intensity, inf, "Light2DComponent.intensity");
        CameraFollowComponent& rig = registry.emplace<CameraFollowComponent>(extra);
        field("rig smooth time below zero", rig.smoothTime, -1.0f);
        field("rig zoom smooth time", rig.zoomSmoothTime, nan);
        field("rig frequency of zero", rig.shakeFrequency, 0.0f);
    }
    restProcess();
    std::error_code ec;
    fs::remove_all(root, ec);
}

// A SLOT CARRIED BETWEEN BUILDS OR MACHINES (information, not a promise: the card's D5 promises the same build). SUPERSONIC_CHECKPOINT_SLOT=write:<folder> saves two worlds there with the
// hash of every tick that followed; SUPERSONIC_CHECKPOINT_SLOT=check:<folder>, run by another build, restores them and says whether its hashes are those. Exit 0 they agree, 2 they do not,
// 1 the check itself could not be made.
static int crossMachine(const std::string& spec) {
    const std::size_t colon = spec.find(':');
    const std::string verb = spec.substr(0, colon);
    const fs::path folder = colon == std::string::npos ? fs::path() : fs::path(spec.substr(colon + 1));
    if ((verb != "write" && verb != "check") || folder.empty()) {
        std::printf("SUPERSONIC_CHECKPOINT_SLOT wants write:<folder> or check:<folder>\n");
        return 1;
    }
    StateHash::RegisterExtendedCoverage();
    const std::pair<const char*, Game> worlds[] = {{"measured", measuredGame()}, {"components", componentGame()}};
    bool agree = true;
    for (const auto& [name, game] : worlds) {
        const fs::path work = scratch(name);
        game.write(work / "world.scene", work / "start.scene");
        const fs::path slot = folder / name;
        if (verb == "write") {
            fs::create_directories(slot);
            const Run original = runOriginal(game, work / "world.scene", slot, 68, 60);
            if (!original.saved) return 1;
            std::ofstream trail(slot / "trail.txt");
            for (const std::uint64_t hash : original.trail) trail << std::hex << hash << "\n";
            std::printf("[Checkpoint] %s: written to %s\n", name, slot.generic_string().c_str());
        } else {
            std::istringstream lines(slurp(slot / "trail.txt"));
            std::vector<std::uint64_t> saved;
            for (std::uint64_t hash = 0; lines >> std::hex >> hash;) saved.push_back(hash);
            const Run restored = saved.empty() ? Run{} : runRestored(game, work / "start.scene", slot, static_cast<int>(saved.size()) - 1);
            if (!restored.saved) {
                std::printf("[Checkpoint] %s: could not be restored from %s\n", name, slot.generic_string().c_str());
                return 1;
            }
            const Comparison same = compare(saved, restored.trail);
            std::printf("[Checkpoint] %s: %d of %d hashes differ%s\n", name, same.differing, same.compared,
                        same.differing > 0 ? (", the first at " + std::to_string(same.first)).c_str() : "");
            agree = agree && same.differing == 0;
        }
        std::error_code ec;
        fs::remove_all(work, ec);
    }
    return agree ? 0 : 2;
}

// VISION (HS12): watchers walking past blockers and a wall, the store configured and updated by the game's layer, looking again in turns, one of them destroyed after the save. The
// explored cells and the turns are memory no component holds, so a Gameplay save does not bring them back and the Runtime block must.
struct VisionWalkLayer final : EngineLayer {
    const char* Name() const override { return "VisionWalk"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        VisionConfig config;
        config.bounds.origin = glm::vec3(-20.0f, 0.0f, -20.0f);
        config.width = 40;
        config.height = 40;
        config.period = 5;
        CHECK(VisionSystem::Configure(registry, config));
        const std::uint64_t tick = tickOf(registry);
        for (const entt::entity e : registry.view<VisionComponent>()) {
            TransformComponent& transform = registry.get<TransformComponent>(e);
            if (registry.get<VisionComponent>(e).team == 1) transform.position.x = 8.0f - 0.25f * static_cast<float>(tick % 48);
            else transform.position.z = -12.0f + 0.25f * static_cast<float>(tick % 80);
        }
        if (tick == 12) VisionSystem::SetWall(registry, 16, 13, 2.0f);   // before the save: its digest is in the hash and not in the bytes
        if (tick == 30) VisionSystem::SetWall(registry, 22, 20, 3.0f);
        const entt::entity scout = EntityLookup::FindByName(registry, "Scout");
        if (scout != entt::null && tick == 40) registry.destroy(scout);
        VisionSystem::Update(registry);
    }
};

static Game visionGame() {
    Game game;
    game.write = [](const fs::path& world, const fs::path& start) {
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity scout = named(registry, "Scout", glm::vec3(-8.0f, 0.0f, -12.0f));
        registry.emplace<VisionComponent>(scout, VisionComponent{0, 7.0f, 1.7f});
        const entt::entity guard = named(registry, "Guard", glm::vec3(2.0f, 0.0f, -6.0f));
        registry.emplace<VisionComponent>(guard, VisionComponent{0, 9.0f, 1.7f});
        for (int i = 0; i < 3; ++i) {
            const entt::entity raider = named(registry, "Raider", glm::vec3(8.0f, 0.0f, -6.0f + 4.0f * static_cast<float>(i)));
            registry.emplace<VisionComponent>(raider, VisionComponent{1, 6.0f, 1.7f});
        }
        const entt::entity tower = named(registry, "Tower", glm::vec3(0.0f, 0.0f, -2.0f));
        registry.emplace<VisionBlockerComponent>(tower, VisionBlockerComponent{glm::vec2(0.6f, 3.0f), 4.0f});
        registry.emplace<VisionComponent>(tower, VisionComponent{0, 5.0f, 5.0f});
        writeScene(registry, world);
        writeFloorOnly(start);
    };
    game.setUp = [](SimulationHost& host) { host.PushLayer(std::make_unique<VisionWalkLayer>()); };
    return game;
}

static void testVisionComesBack() {
    Game game = visionGame();
    game.atSave = [](entt::registry& registry) {
        const VisionState* state = VisionSystem::Find(registry);
        CHECK(state != nullptr && state->Watchers().size() == 6 && state->Blockers().size() == 1);
        if (state == nullptr) return;
        std::size_t stale = 0;
        for (const VisionState::Watcher& w : state->Watchers()) stale += w.stale || w.digest == 0 ? 1 : 0;
        std::size_t explored = 0;
        for (int y = 0; y < 40; ++y)
            for (int x = 0; x < 40; ++x) explored += state->Grid().Explored(0, x, y) && !state->Grid().Visible(0, x, y) ? 1 : 0;
        CHECK_MSG(explored > 20, "cells explored and no longer seen at the save: " + std::to_string(explored));
        CHECK_MSG(stale > 0, "watchers waiting for their turn to look at the save: " + std::to_string(stale));
    };
    game.atEnd = [](entt::registry& registry) {
        const VisionState* state = VisionSystem::Find(registry);
        CHECK(state != nullptr && state->Watchers().size() == 5 && state->Updates() > 60);
    };
    checkResumes("vision", game, 23, 70);
}

static void runTests() {
    const ::test::OwnTempFolder ownTemp("checkpoint");
    // The widest oracle the engine has: what a tick writes and a later tick reads is in the hash too.
    StateHash::RegisterExtendedCoverage();
    testTheGameplayEnvelopeIsWhatItWasBeforeTheModeExisted();
    testARuntimeSlotResumesTheMeasuredWorldBitForBit();
    testHandlesAndPoolOrdersComeBack();
    testComponentRunningStateComesBack();
    testWorldAndDriverMemoryComesBack();
    testAnIndefiniteWorldHoldComesBack();
    testProjectilesInFlightComeBack();
    testACompoundAndItsContactsComeBack();
    testAnOwedSceneLoadedComesBack();
    testVisionComesBack();
    testARestoreIntoTheWorldThatWroteItRewinds();
    testAGamesOwnStateTravelsThroughItsHooks();
    testEveryPartOfTheBlockIsUsed();
    testEveryComponentTypeHasAStorageRule();
    testADamagedOrForeignBlockIsRefusedWithNothingQueued();
    testAWriteThatCouldNotBeRestoredIsRefused();
    testANumberTheSceneCannotHoldIsRefused();
    testAPlatformPathTheReaderWouldCutIsRefused();
}

constexpr int kMinChecks = 867;
int main() {
    if (const std::optional<std::string> slot = ::test::environmentValue("SUPERSONIC_CHECKPOINT_SLOT")) return crossMachine(*slot);
    ::test::noModalDialogs();
    runTests();
    return ::test::summary("test_checkpoint", kMinChecks);
}
