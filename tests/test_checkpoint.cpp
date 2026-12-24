// THE CHECKPOINT MODE OF A SAVE SLOT (S20R, core/RuntimeState.hpp). `SnapshotMode::Runtime` adds a block to a slot that brings back what the scene codec does not: entity handles and
// pool order, the state a component holds between ticks, the clock, the random streams, the audio ledger, the contact memory and a game's own contributors. A restore then continues
// bit for bit (same build, tick step and inputs). The default, `Gameplay`, is what a slot was before the mode existed, and the first case here pins it: the text below was taken
// from the code as it stood before S20R was written and must not change with it.
//
// What runs a restored world against the original is the hash of every tick (the extended coverage too) and, at the end, the snapshot's text and the block the run would write.

#include "TestHarness.hpp"
#include "CheckpointWorlds.hpp"

#include "core/Application.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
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
#include "core/SceneSerializer.hpp"
#include "core/ScriptEngine.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/StateHash.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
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

Comparison compare(const std::vector<std::uint64_t>& a, const std::vector<std::uint64_t>& b) {
    Comparison result;
    result.compared = static_cast<int>(a.size() < b.size() ? a.size() : b.size());
    for (int i = 0; i < result.compared; ++i) {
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
        const sg::WriteResult written = sg::Write(folder, "checkpoint", host.Registry(), options);
        CHECK_MSG(written.ok, written.error);
        run.saved = written.ok;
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
// not fail would say nothing). `differs` false skips that control, for a world the Gameplay slot happens to bring back.
void checkResumes(const char* what, const Game& game, int saveAt, int frames, bool differs = true) {
    const fs::path root = scratch(what);
    const fs::path world = root / "world.scene";
    const fs::path start = root / "start.scene";
    game.write(world, start);

    const Run original = runOriginal(game, world, root / "runtime", saveAt, frames);
    const Run restored = runRestored(game, start, root / "runtime", frames);
    const Comparison same = compare(original.trail, restored.trail);
    CHECK_MSG(same.compared == frames + 1 && same.differing == 0,
              std::string(what) + ": saved at " + std::to_string(saveAt) + ", " + std::to_string(same.differing) + " of " + std::to_string(same.compared) + " hashes differ, the first at " +
                  std::to_string(same.first));
    CHECK_MSG(original.end.scene == restored.end.scene, std::string(what) + ": the scene at the end differs");
    CHECK_MSG(original.end.block == restored.end.block, std::string(what) + ": the block at the end differs:\n" + original.end.block + "\n" + restored.end.block);

    if (differs) {
        sg::WriteOptions gameplay = runtimeOptions();
        gameplay.mode = sg::SnapshotMode::Gameplay;
        const Run before = runOriginal(game, world, root / "gameplay", saveAt, frames, gameplay);
        sg::RestoreOptions asGameplay;
        asGameplay.recover = false;
        const Run after = runRestored(game, start, root / "gameplay", frames, asGameplay);
        CHECK_MSG(compare(before.trail, after.trail).differing > 0, std::string(what) + ": the Gameplay control brought the run back, so the comparison above proves nothing");
    }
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

// ---- the contract ---------------------------------------------------------------------------------------------------------------------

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

static void runTests() {
    // The widest oracle the engine has: what a tick writes and a later tick reads is in the hash too.
    StateHash::RegisterExtendedCoverage();
    testTheGameplayEnvelopeIsWhatItWasBeforeTheModeExisted();
    testARuntimeSlotResumesTheMeasuredWorldBitForBit();
    testADamagedOrForeignBlockIsRefusedWithNothingQueued();
    testAWriteThatCouldNotBeRestoredIsRefused();
}

constexpr int kMinChecks = 124;
TEST_MAIN("test_checkpoint", kMinChecks)
