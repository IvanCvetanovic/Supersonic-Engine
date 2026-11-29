// THE SIMULATION DRIVER'S SUITE (HU17), created in C0 with what needs no driver.
//
// HU17 moves the tick loop and the frame's simulation steps out of SupersonicApp::Run into a driver with no window, device
// or audio, then builds a headless run on it. The first half must change NOTHING, and most of the pinned values never run
// the app's loop (kCanonical is runFor(240) on a bare registry, the GCC pin is a snapshot-restored world with no tick at all,
// physics_bench calls PhysicsSystem directly). So the proof is the OLD code, characterised before any src/ change, and this
// suite carries the half of that which runs on every compiler in every ctest, MSVC included:
//
//   1. LegacyFrame, a VERBATIM TRANSCRIPTION of the old frame (SupersonicApp::Run's simulate block and the lines that read or
//      follow it, and the three functions it calls), acting on its own copies of the pacer, the scratch vectors, the contact
//      tracker, the scene manager and the recording. It is FROZEN: it is the oracle the driver is compared with from C3 on, so
//      it is never edited to make a case pass. A disagreement between it and the driver is a finding about the driver, or about
//      the transcription, which is then shown by reading the old text - never an edit of the oracle to fit the new code. It is
//      deleted, with a reason in the commit and in UPGRADING, by the first card that changes the tick on purpose, and it is never
//      re-pinned to a new order.
//   2. Its own checks, which run now, before the driver exists: the transcription alone reproduces the checkpoints the REAL
//      app recorded (the four of MainScene, which settles H6 in unit form; the parented world at two frame cadences, K9 and
//      K10; and the interpolated worlds, K11a, K11b and K12), so the oracle is the app's loop and not a plausible copy of it;
//      and the RefreshingFrame control, which must differ on the parented world and agree on MainScene, or the world is blind.
//      The replay half (K15, K18a, K18b, the last checkpoint, K16a/H7), the scene-load half (K22) and the stall guard (the
//      replay stalled at tick 40 of 120 that tools/verify-replay-stall.sh measures on the app) are run too, each held to
//      what the real app did. WHAT IS TRANSCRIBED AND NOT RUN HERE, because no world this suite can build has an effect of it
//      that a hash, a trace column or a recorded value sees: the contact tracker's and the debug contact list's clears after a
//      load, the discard of queued clicks while paused, the debug contact memory's per-tick feed, SetSortedExits (no scene opts
//      in) and ScriptEngine::ApplyPendingCommands (only a plugin script queues one) - a mutant of each was run in the fix pass
//      of C0 and passes this suite - and the edit-mode clears and the discard of queued tick input, which were not mutated and
//      have no case. TimeStutter, RandomWalk and SignalDemo
//      need the plugin and are run by the corpus, not here. Their catchers are the driver's agreement with this oracle at C3
//      (which reads the old text where they disagree) and the corpus; a disagreement is read against the old text, never
//      resolved by editing the oracle.
//   3. The fixtures' own claims (tests/smoke/driver_parented.scene, driver_hull.scene): the corpus is only as good as the
//      worlds in it.
//   4. SOURCE-TEXT cases that pin the expressions Run hands the phases and the order of its phase calls, as the text spells them
//      at the commit under test (the old text until a stage moves a statement, then the text it moved them to). They check
//      spelling and order, not meaning, and are edited by every commit that moves a statement (precedent:
//      tests/test_debugdraw.cpp's feeds-the-held-list case). They are the named catchers of the mutants no corpus line reaches.
//   5. From C2 on, the driver-side cases of the pieces the app now calls: ComputeFrameDelta (core/FrameTiming.hpp), the frame's
//      delta arithmetic as a pure function, held bit for bit to LegacyFrameDelta over 10,000 generated frames. (The tick, from
//      C3, is held to LegacyFrame the same way.)
//
// Read from the repository root: the scenes and src/core/SupersonicApp.cpp resolve against it.

#include "TestHarness.hpp"

#include "trace/Extras.hpp"

#include "core/Application.hpp"
#include "core/Components.hpp"
#include "core/ContactTracker.hpp"
#include "core/ConvexHullCache.hpp"
#include "core/DebugDraw.hpp"
#include "core/EntityIds.hpp"
#include "core/EventQueue.hpp"
#include "core/FrameTiming.hpp"
#include "core/Input.hpp"
#include "core/InputRecording.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/LayerStack.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/PlayMode.hpp"
#include "core/SceneManager.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScriptEngine.hpp"
#include "core/SimulationClock.hpp"
#include "core/SpriteAnimationSystem.hpp"
#include "core/StateHash.hpp"
#include "core/TickPacer.hpp"
#include "core/TimeControl.hpp"
#include "core/TimeTravelDebugger.hpp"
#include "core/TransformSystem.hpp"
#include "core/UIInput.hpp"
#include "core/ViewportInfo.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

using namespace Supersonic;

namespace {

std::string readFile(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) return {};
    std::ostringstream out;
    out << file.rdbuf();
    return out.str();
}

// =============================================================================================================================
// THE FROZEN TRANSCRIPTION OF THE OLD FRAME
//
// Taken from src/core/SupersonicApp.cpp as it stands at commit 7b72507 (the S9 tip bc4adc2 plus the HU17 card; the source file
// is byte-for-byte the one of bc4adc2: `git hash-object` 642318ebbfc2fee84152e295d12cdcd1d00fdd56), dated 29 November 2026:
//   Run:      2041-2056 (the input discard, SyncScene, framePaused), 2058-2374 (the simulate block), 2379 (transform pass 1),
//             2411 (applyPendingSceneLoad), 2419-2425 (the edit-mode clears), 2447-2453 (the click discard, the tracker's
//             republish), 2459 (transform pass 2);
//   functions it calls: applyPendingSceneLoad 872-916, stepRecording 804-870, finishRecording 2742-2821 (the checkpoint
//             and compare half), and the frame-delta arithmetic 1733-1762 (LegacyFrameDelta).
// What is NOT transcribed, because it is not simulation and none of it writes anything the state hash or a trace column
// reads: the profile scopes (SUPERSONIC_PROFILE), AudioSystem::Update, AnimationSystem::Advance, ParticleSystem::Update
// (2339-2345: the hash folds no animator, clip or particle), the editor time-travel record (2370: `!m_manifest.isGame`, so a
// game never runs it), the editor wiring and BuildUI (2380-2399: they publish ViewportInfo and the camera's aspect, which a
// trace column reads and the hash does not), ImGui::Render, and the log lines. The three transform passes' CADENCE is kept,
// which is what H1 and the corpus are about.
// =============================================================================================================================

namespace legacy {

// Each was file-local to SupersonicApp.cpp (:74, :80, :84) and is a constant of its own here. The real ones are `inline constexpr` in
// core/FrameTiming.hpp (the clamp, since C2) and core/SimulationClock.hpp (the other two, since C1); the source-text case below reads
// the three declarations there, and the first check of testFrameTimingIsTheOldArithmeticBitForBit holds this clamp to the header's
// to the bit.
constexpr float kMaxFrameDelta = 0.10f;
constexpr float kFixedPhysicsStep = 1.0f / 60.0f;
constexpr float kDefaultGameTick = 1.0f / 60.0f;

// The members of SupersonicApp the transcribed lines read or write, each with the name it has there.
struct World {
    entt::registry registry;
    LayerStack m_layers;
    TickPacer m_pacer;
    ContactTracker m_contactTracker;
    SceneManager m_sceneManager;
    DebugContactMemory m_debugContacts;
    std::vector<PhysicsSystem::Contact> m_stepContacts;
    std::vector<PhysicsSystem::Contact> m_contacts;
    std::vector<PhysicsSystem::Contact> m_frameContacts;
    int m_perfTicks{0};

    std::unique_ptr<InputRecording> m_recording;
    std::unique_ptr<InputRecording> m_replay;
    bool m_replayDiverged{false};
    uint64_t m_replayDivergedAtTick{0};
    bool m_replayStalled{false};
    uint64_t m_replayStalledAtTick{0};

    // What Run reads from objects the transcription does not carry: m_playMode (ShouldSimulate, IsEditing) and the editor
    // layer's OnSceneLoaded hook, which it only counts.
    bool shouldSimulate{true};
    bool editing{false};
    int sceneLoadedHookCalls{0};
    SerializationResult lastHookResult{};

    // THE ONE ADDITION OF THE CONTROL, not in the old text: RefreshingFrame sets it, and a refresh of the world matrices
    // then runs before every tick. LegacyFrame itself never sets it.
    bool refreshBeforeEveryTick{false};
};

// The frame's values as Run has them when it reaches the simulate block.
struct FrameIn {
    float deltaTime{0.0f};
    double clampedAway{0.0};
    bool stepping{false};
    bool nobodyWatching{false};   // m_options.maxFrames > 0
};

// 804-870, minus the log lines.
bool stepRecording(World& w, uint64_t tick) {
    const bool atCheckpoint = (tick % InputRecording::kDefaultCheckpointInterval) == 0;

    if (w.m_replay) {
        if (tick >= w.m_replay->ticks.size()) return false;

        if (atCheckpoint) {
            if (const ReplayCheckpoint* expected = w.m_replay->CheckpointAt(tick)) {
                const uint64_t actual = StateHash::Compute(w.registry);
                if (actual != expected->hash && !w.m_replayDiverged) {
                    w.m_replayDiverged = true;
                    w.m_replayDivergedAtTick = tick;
                }
            }
        }

        const Input::TickInput& recorded = w.m_replay->ticks[static_cast<size_t>(tick)];
        Input::BeginReplayedTick(recorded);
        UIInput::BeginReplayedTickClicks(w.registry, recorded.clicked);
        BeginReplayedTickViewport(w.registry, recorded);
        return true;
    }

    if (w.m_recording) {
        if (w.m_recording->ticks.empty()) w.m_recording->CaptureRunSeed(w.registry);

        if (atCheckpoint) {
            w.m_recording->checkpoints.push_back(ReplayCheckpoint{tick, StateHash::Compute(w.registry)});
        }

        Input::TickInput captured = Input::CaptureTickInput();
        captured.clicked = UIInput::ClicksThisTick(w.registry);
        CaptureViewportInto(w.registry, captured);
        w.m_recording->ticks.push_back(std::move(captured));
    }

    return true;
}

// 872-916, minus the log lines; `m_editorLayer->OnSceneLoaded` is counted, the editor layer being always present.
void applyPendingSceneLoad(World& w) {
    if (!w.m_sceneManager.HasPending()) return;

    SerializationResult result{};
    if (!w.m_sceneManager.ApplyPending(w.registry, result)) return;

    if (result.ok) {
        w.m_contactTracker.Clear();
        w.m_debugContacts.Clear();
    }

    ++w.sceneLoadedHookCalls;
    w.lastHookResult = result;

    w.m_pacer.Reset();
}

// 2041-2056, 2058-2374, 2379, 2411, 2419-2425, 2447-2453 and 2459, in the order they stand.
void LegacyFrame(World& w, const FrameIn& in) {
    entt::registry& m_registry = w.registry;
    const float deltaTime = in.deltaTime;
    const double clampedAway = in.clampedAway;
    const bool stepping = in.stepping;

    // 2036-2039
    TimeControl& timeControl = TimeControl::Get(m_registry);

    // 2041-2044
    if (!(w.shouldSimulate || stepping) || TimeTravelDebugger::IsRewinding() ||
        timeControl.DiscardsQueuedInput()) {
        Input::DiscardPendingTickInput();
    }

    // 2052
    w.m_layers.SyncScene(m_registry);

    // 2056
    bool framePaused = false;

    // 2058-2059
    if (w.shouldSimulate || stepping) {
    if (!TimeTravelDebugger::IsRewinding()) {
        // 2073-2080
        auto& clock = m_registry.ctx().contains<SimulationClock>()
                          ? m_registry.ctx().get<SimulationClock>()
                          : m_registry.ctx().emplace<SimulationClock>();
        const float gameTick = clock.fixedDelta > 0.0f ? clock.fixedDelta : kDefaultGameTick;

        const int physicsSubsteps = std::max(
            1, static_cast<int>(std::lround(gameTick / kFixedPhysicsStep)));
        const float physicsStep = gameTick / static_cast<float>(physicsSubsteps);

        // 2088-2091
        w.m_pacer.BeginFrame(timeControl, deltaTime, gameTick, clampedAway, stepping);
        clock.droppedSeconds += w.m_pacer.ClampDropped();
        framePaused = w.m_pacer.FramePaused();

        // 2097
        w.m_frameContacts.clear();

        while (w.m_pacer.NextTick()) {
            // THE CONTROL'S ONE ADDITION (see World::refreshBeforeEveryTick): not in the old text.
            if (w.refreshBeforeEveryTick) TransformSystem::UpdateWorldTransforms(m_registry);

            // 2116
            w.m_contacts.clear();

            // 2120
            InterpolationSystem::BeginTick(m_registry);

            // 2125, 2131
            Input::BeginTickInput();
            UIInput::BeginTickClicks(m_registry);

            // 2141
            if (!stepRecording(w, clock.tick)) break;

            // 2148
            const TimeControl::TickPlan tickPlan = w.m_pacer.BeginTick();

            // 2162
            EventQueue::BeginTick(m_registry, tickPlan.held);

            // 2164-2178
            if (tickPlan.runPhysics) {
                for (int sub = 0; sub < physicsSubsteps; ++sub) {
                    PhysicsSystem::Update(m_registry, physicsStep, &w.m_stepContacts);
                    if (sub + 1 < physicsSubsteps) {
                        w.m_contacts.insert(w.m_contacts.end(),
                                            w.m_stepContacts.begin(), w.m_stepContacts.end());
                    }
                }
            } else {
                w.m_stepContacts.clear();
            }

            // 2184, 2188
            ++clock.tick;
            if (tickPlan.held) ++clock.heldTicks;

            // 2199-2202
            if (tickPlan.runSprites) {
                SpriteAnimationSystem::Update(m_registry, gameTick);
            }

            // 2207-2210
            {
                w.m_layers.FixedUpdate(m_registry, gameTick);
            }

            // 2212, 2220-2221
            w.m_contacts.insert(w.m_contacts.end(), w.m_stepContacts.begin(), w.m_stepContacts.end());
            w.m_frameContacts.insert(w.m_frameContacts.end(),
                                     w.m_contacts.begin(), w.m_contacts.end());

            // 2228
            w.m_debugContacts.OnTick(w.m_contacts);

            // 2253-2259
            if (tickPlan.updateContacts) {
                const auto* physics = m_registry.ctx().find<PhysicsSettings>();
                w.m_contactTracker.SetSortedExits(physics != nullptr && physics->sortedContactExits);
                w.m_contactTracker.Update(w.m_contacts);
            } else {
                w.m_contactTracker.HoldTick();
            }

            // 2261
            if (tickPlan.runScripts) { ScriptEngine::Update(m_registry, gameTick); }

            // 2268
            ScriptEngine::ApplyPendingCommands(m_registry);

            // 2274
            EventQueue::EndTick(m_registry);

            // 2279
            InterpolationSystem::EndTick(m_registry);

            // 2286
            Input::EndReplayedTick();

            // 2288
            w.m_pacer.EndTick();

            // 2305
            if (w.m_sceneManager.HasPending()) break;
        }

        // 2310-2314
        w.m_pacer.EndFrame();
        clock.droppedSeconds += w.m_pacer.Dropped();
        w.m_perfTicks = w.m_pacer.Ticks();
        clock.alpha = w.m_pacer.Alpha();

        // 2323-2333
        if (w.m_replay && !w.m_replayStalled &&
            TickPacer::ReplayIsStalled(w.m_pacer.StalledFrames(), in.nobodyWatching, clock.tick,
                                       w.m_replay->ticks.size())) {
            w.m_replayStalled = true;
            w.m_replayStalledAtTick = clock.tick;
            Application::RequestQuit();
        }

        // 2337
        InterpolationSystem::Apply(m_registry, clock.alpha);

        // 2339-2345: audio, animation, particles (not simulation state; see the header of this block)

        // 2350
        { w.m_layers.Update(m_registry, deltaTime); }

        // 2370: the time-travel record, `!m_manifest.isGame`: never run by a game
    }
    }

    // 2379
    { TransformSystem::UpdateWorldTransforms(m_registry); }

    // 2380-2399: the editor wiring and BuildUI

    // 2411
    applyPendingSceneLoad(w);

    // 2419-2425
    if (w.editing) {
        w.m_contactTracker.Clear();
        w.m_frameContacts.clear();
        w.m_debugContacts.Clear();
    }

    // 2447-2449
    if (!w.shouldSimulate || framePaused || timeControl.DiscardsQueuedInput()) {
        UIInput::DiscardPendingClicks(m_registry);
    }

    // 2453
    m_registry.ctx().insert_or_assign<ContactTracker*>(&w.m_contactTracker);

    // 2459
    { TransformSystem::UpdateWorldTransforms(m_registry); }
}

// 2742-2760 and 2776-2790, the end of a run: the final checkpoint of a recording, and the final compare of a replay.
void finishRecording(World& w) {
    const auto* clock = w.registry.ctx().find<SimulationClock>();
    const uint64_t finalTick = clock ? clock->tick : 0;
    if (w.m_recording) {
        if (w.m_recording->CheckpointAt(finalTick) == nullptr) {
            w.m_recording->checkpoints.push_back(ReplayCheckpoint{finalTick, StateHash::Compute(w.registry)});
        }
        return;
    }
    if (w.m_replay && !w.m_replayDiverged) {
        if (const ReplayCheckpoint* expected = w.m_replay->CheckpointAt(finalTick)) {
            const uint64_t actual = StateHash::Compute(w.registry);
            if (actual != expected->hash) {
                w.m_replayDiverged = true;
                w.m_replayDivergedAtTick = finalTick;
            }
        }
    }
}

// 1733-1762: the frame's delta from two clock readings, for a run that is not --fixed-step (fixedDelta 0) and for one that is.
struct FrameDelta {
    float rawDelta{0.0f};
    float deltaTime{0.0f};
    double clampedAway{0.0};
};

FrameDelta LegacyFrameDelta(double currentTime, double lastTime, float fixedDelta) {
    FrameDelta out;
    out.rawDelta = static_cast<float>(currentTime - lastTime);
    out.deltaTime = fixedDelta > 0.0f ? fixedDelta : std::clamp(out.rawDelta, 0.0f, kMaxFrameDelta);
    out.clampedAway = (fixedDelta <= 0.0f && out.rawDelta > kMaxFrameDelta)
                          ? static_cast<double>(out.rawDelta - kMaxFrameDelta)
                          : 0.0;
    return out;
}

} // namespace legacy

// ---- a world to run the transcription over ----------------------------------------------------------------------------------

// What the app does between its constructor and its first frame, for a packaged game: the registry's ids, the two context
// pointers the layers read, the scene (which numbers its entities and replaces the clock), Play, and the recording.
struct Scenario {
    legacy::World world;
    PlayMode playMode;
    std::string error;
    float step{1.0f / 60.0f};
    int frames{0};
    bool nobodyWatching{false};   // --frames was given: the stall guard's "nobody to resume a pause"

    bool start(const std::string& scene, bool record = true) {
        ScriptEngine::RegisterBuiltInScripts();
        EntityIds::Attach(world.registry);
        world.registry.ctx().insert_or_assign<ContactTracker*>(&world.m_contactTracker);
        world.registry.ctx().insert_or_assign<SceneManager*>(&world.m_sceneManager);
        const SerializationResult loaded = SceneSerializer::Deserialize(world.registry, scene);
        if (!loaded.ok) {
            error = loaded.message;
            return false;
        }
        world.m_sceneManager.AdoptLoaded(scene);
        const SerializationResult started = playMode.Play(world.registry);
        if (!started.ok) {
            error = started.message;
            return false;
        }
        if (record) {
            world.m_recording = std::make_unique<InputRecording>();
            world.m_recording->scenePath = scene;
            const auto* clock = world.registry.ctx().find<SimulationClock>();
            world.m_recording->fixedDelta = clock && clock->fixedDelta > 0.0f ? clock->fixedDelta : legacy::kDefaultGameTick;
        }
        return true;
    }

    void push(std::unique_ptr<EngineLayer> layer) { world.m_layers.Push(std::move(layer), world.registry); }

    // `count` frames at the step, as a --fixed-step run feeds them: the delta is the step itself and nothing is clamped away.
    void frame(int count) {
        for (int i = 0; i < count; ++i) {
            legacy::FrameIn in;
            in.deltaTime = step;
            in.nobodyWatching = nobodyWatching;
            legacy::LegacyFrame(world, in);
            ++frames;
        }
    }

    uint64_t tick() const {
        const auto* clock = world.registry.ctx().find<SimulationClock>();
        return clock != nullptr ? clock->tick : 0;
    }

    // The recording's checkpoints as the pins read them, after the run's final one is added.
    std::string checkpoints() {
        legacy::finishRecording(world);
        std::string text;
        for (const ReplayCheckpoint& point : world.m_recording->checkpoints) {
            char hash[17];
            std::snprintf(hash, sizeof(hash), "%016llx", static_cast<unsigned long long>(point.hash));
            if (!text.empty()) text += ",";
            text += std::to_string(point.tick) + ":" + hash;
        }
        return text;
    }
};

// Starts a scenario, and says why in a failing check when it cannot: a missing scene file must fail a case by name and never
// leave it running against an empty world.
bool started(Scenario& scenario, const std::string& scene, bool record = true) {
    const bool ok = scenario.start(scene, record);
    CHECK_MSG(ok, "the scenario starts from " + scene + ": " + scenario.error);
    return ok;
}

// The hash at every tick, in tick order, as a layer in the stack sees it (OnFixedUpdate runs after the tick's physics).
struct HashEveryTick final : EngineLayer {
    std::vector<uint64_t> hashes;
    std::vector<glm::mat4> parentModel;   // the live TransformComponent of the entity named `watch`, per tick
    std::string watch;
    const char* Name() const override { return "HashEveryTick"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        hashes.push_back(StateHash::Compute(registry));
        if (watch.empty()) return;
        for (const auto entity : registry.view<TagComponent, TransformComponent>()) {
            if (registry.get<TagComponent>(entity).tag == watch) {
                parentModel.push_back(registry.get<TransformComponent>(entity).getModelMatrix());
            }
        }
    }
};

entt::entity findByTag(entt::registry& registry, const std::string& tag) {
    for (const auto entity : registry.view<TagComponent>()) {
        if (registry.get<TagComponent>(entity).tag == tag) return entity;
    }
    return entt::null;
}

constexpr const char* kMainScene = "assets/scenes/MainScene.scene";
constexpr const char* kParented = "tests/smoke/driver_parented.scene";
constexpr const char* kHull = "tests/smoke/driver_hull.scene";

// What the unmodified app recorded for these runs (tests/trace/corpus.txt: K1, K9, K10, K11a, K11b, K12; GCC 13.3, Linux x64,
// lavapipe), and which the transcription must reproduce by itself.
constexpr const char* kK1 = "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0";
constexpr const char* kK9 = "0:d0fd46f96f7a3a71,60:767c2846df990bac,120:accb177e80e41b8c";
constexpr const char* kK10 = "0:d0fd46f96f7a3a71,60:dfc65f02ab21ca51,120:5848a79523936935,180:325d724db7d41158,240:02f71bf4caa743c6,287:cb469cd142cff4f1";
constexpr const char* kK11a = "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0,240:a325a94796efdb26,287:5ad917664ecb9e2a";
constexpr const char* kK11b = "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:dc4a67859e950593";
constexpr const char* kK12 = "0:d0fd46f96f7a3a71,60:3c6b860216f3ef26,120:b9cedab23f084d6e,180:7df787c3bb95fd89,240:0eafd067e0518dcf,287:6bebd6f7cb43fb22";

// ---- the fixtures hold what they claim ---------------------------------------------------------------------------------------

void testTheParentedFixtureContainsWhatItClaims() {
    // The corpus's H1 world (tests/smoke/driver_parented.scene): a parent AWAY from the origin and rotated, moved every tick by a
    // built-in script, a child of it with a STATIC collider (the path of PhysicsSystem.cpp's collect, which reads the parent's
    // cached world matrix), and a ball that lands on the child. If any of these is missing the world is blind to the one thing
    // it exists to show, and every corpus line over it reads green about nothing.
    entt::registry registry;
    EntityIds::Attach(registry);
    const SerializationResult loaded = SceneSerializer::Deserialize(registry, kParented);
    CHECK_MSG(loaded.ok, "driver_parented.scene loads: " + loaded.message);
    if (!loaded.ok) return;

    const entt::entity parent = findByTag(registry, "parent");
    const entt::entity child = findByTag(registry, "child");
    const entt::entity ball = findByTag(registry, "ball");
    CHECK_MSG(parent != entt::null, "an entity tagged 'parent'");
    CHECK_MSG(child != entt::null, "an entity tagged 'child'");
    CHECK_MSG(ball != entt::null, "an entity tagged 'ball'");
    if (parent == entt::null || child == entt::null || ball == entt::null) return;

    const auto* hierarchy = registry.try_get<HierarchyComponent>(child);
    CHECK_MSG(hierarchy != nullptr && hierarchy->parent == parent, "the child's parent is the parent");
    CHECK_MSG(registry.all_of<BoxColliderComponent>(child), "the child carries a collider");
    CHECK_MSG(!registry.all_of<RigidBodyComponent>(child), "and it is STATIC: no rigid body, so it is collected as level geometry");
    CHECK_MSG(registry.all_of<RigidBodyComponent>(ball) && registry.all_of<SphereColliderComponent>(ball),
              "the ball is a falling body with a collider");
    const auto* script = registry.try_get<ScriptComponent>(parent);
    CHECK_MSG(script != nullptr && script->scriptName == "OscillatorScript", "the parent is moved by the built-in OscillatorScript");

    const TransformComponent& start = registry.get<TransformComponent>(parent);
    CHECK_MSG(glm::length(start.position) > 1.0f, "the parent starts AWAY from the origin, so the identity matrix tick 1 reads differs from the real one");
    CHECK_MSG(glm::length(start.rotation) > 0.1f, "and rotated");

    // The claims that need ticks: run the transcription at a 0.04 frame (two to three ticks) and read what a layer reads.
    Scenario run;
    run.step = 0.04f;
    if (!started(run, kParented)) return;
    auto probe = std::make_unique<HashEveryTick>();
    probe->watch = "parent";
    HashEveryTick* watch = probe.get();
    run.push(std::move(probe));
    run.frame(1);
    CHECK_MSG(watch->parentModel.size() >= 2, "the first 0.04 frame runs at least two ticks: " + std::to_string(watch->parentModel.size()));
    if (watch->parentModel.size() >= 2) {
        CHECK_MSG(watch->parentModel[0] != watch->parentModel[1],
                  "the parent's LIVE TransformComponent model matrix differs between tick 1 and tick 2 of a 0.04 frame (the cache ticks 2 "
                  "and 3 of a frame read is stale by H1, and it is not this)");
    }
    run.step = 1.0f / 60.0f;
    Scenario slow;
    if (!started(slow, kParented)) return;
    auto probe2 = std::make_unique<HashEveryTick>();
    probe2->watch = "parent";
    HashEveryTick* watch2 = probe2.get();
    slow.push(std::move(probe2));
    slow.frame(3);
    CHECK_MSG(watch2->parentModel.size() == 3 && watch2->parentModel[0] != watch2->parentModel[1] && watch2->parentModel[1] != watch2->parentModel[2],
              "and it changes from one tick to the next at one tick a frame as well (a parent whose transform changes between ticks)");

    // And the ball DOES land on the child within the corpus's 120 frames: otherwise the platform's position never matters.
    Scenario long_;
    if (!started(long_, kParented)) return;
    bool touched = false;
    struct Touch final : EngineLayer {
        bool* flag; entt::entity child;
        Touch(bool* f, entt::entity c) : flag(f), child(c) {}
        const char* Name() const override { return "Touch"; }
        void OnFixedUpdate(entt::registry& registry, float) override {
            const auto* tracker = registry.ctx().find<ContactTracker*>();
            if (tracker == nullptr || *tracker == nullptr) return;
            const auto* list = (*tracker)->For(child);
            if (list == nullptr) return;
            for (const auto& event : *list) if (event.phase == ContactTracker::Phase::Enter) *flag = true;
        }
    };
    long_.push(std::make_unique<Touch>(&touched, findByTag(long_.world.registry, "child")));
    long_.frame(120);
    CHECK_MSG(touched, "the ball makes contact with the child's collider within 120 ticks (an Enter edge on the child)");

    // It STARTS in contact with the child's real, tilted top (a ball just inside it), so that the matrix the first tick reads is
    // decisive: with the identity (the cache is absent before tick 1) there is nothing under the ball, with the real matrix it
    // is already touching. A ball that fell from a height would reach the platform long after the cache was filled, and a
    // refresh before the first tick would change no hash.
    Scenario early;
    if (!started(early, kParented)) return;
    bool touchedEarly = false;
    early.push(std::make_unique<Touch>(&touchedEarly, findByTag(early.world.registry, "child")));
    early.frame(4);
    CHECK_MSG(touchedEarly, "the ball is touching the child within the first four ticks");
}

void testTheHullFixtureContainsWhatItClaims() {
    // The corpus's K21 world (tests/smoke/driver_hull.scene): a ball falling onto a STATIC glTF hull collider, which the solver
    // loads INSIDE a tick (ConvexHullCache::For(registry).Get from PhysicsSystem::Update, through JobSystem::Dispatch): the one
    // corpus line on which a pool in the app and inline dispatch headless could differ.
    entt::registry registry;
    EntityIds::Attach(registry);
    const SerializationResult loaded = SceneSerializer::Deserialize(registry, kHull);
    CHECK_MSG(loaded.ok, "driver_hull.scene loads: " + loaded.message);
    if (!loaded.ok) return;
    const entt::entity monument = findByTag(registry, "monument");
    const entt::entity ball = findByTag(registry, "ball");
    CHECK_MSG(monument != entt::null && ball != entt::null, "a monument and a ball");
    if (monument == entt::null || ball == entt::null) return;
    const auto* hull = registry.try_get<ConvexHullColliderComponent>(monument);
    CHECK_MSG(hull != nullptr && !hull->sourcePath.empty(), "the monument carries a ConvexHullCollider with a sourcePath");
    CHECK_MSG(hull != nullptr && hull->sourcePath == "assets/models/monument.gltf", "and it is the asset test_debugdraw's hull case uses");
    CHECK_MSG(!registry.all_of<RigidBodyComponent>(monument), "the hull is STATIC");
    CHECK_MSG(registry.all_of<RigidBodyComponent>(ball) && registry.all_of<SphereColliderComponent>(ball), "the ball is a falling body");

    Scenario run;
    if (!started(run, kHull)) return;
    bool touched = false;
    struct Touch final : EngineLayer {
        bool* flag; entt::entity hullEntity;
        Touch(bool* f, entt::entity h) : flag(f), hullEntity(h) {}
        const char* Name() const override { return "Touch"; }
        void OnFixedUpdate(entt::registry& registry, float) override {
            const auto* tracker = registry.ctx().find<ContactTracker*>();
            if (tracker == nullptr || *tracker == nullptr) return;
            const auto* list = (*tracker)->For(hullEntity);
            if (list == nullptr) return;
            for (const auto& event : *list) if (event.phase == ContactTracker::Phase::Enter) *flag = true;
        }
    };
    run.push(std::make_unique<Touch>(&touched, findByTag(run.world.registry, "monument")));
    run.frame(120);
    CHECK_MSG(touched, "the ball makes contact with the hull within 120 ticks (the hull was loaded inside a tick and collided with)");
    CHECK_MSG(ConvexHullCache::For(run.world.registry).Get(run.world.registry, findByTag(run.world.registry, "monument"),
                                                         run.world.registry.get<ConvexHullColliderComponent>(findByTag(run.world.registry, "monument"))) != nullptr,
              "and the hull cache holds the hull the tick built");
}

// ---- the transcription reproduces what the real app recorded -----------------------------------------------------------------

void testLegacyFrameReproducesMainScenesFourCheckpoints() {
    // H6 in unit form (EXPECTED, and not measured by this case: tools/verify-replay.sh --packaged measured it on the real app).
    // The transcription's startup is a packaged game's (a registry with ids and nothing else, then the scene), so a failure
    // here points first at the transcription's startup and then at H6.
    Scenario run;
    if (!started(run, kMainScene)) return;
    run.frame(180);
    CHECK_EQ(static_cast<int>(run.tick()), 180);
    const std::string checkpoints = run.checkpoints();
    CHECK_MSG(checkpoints == kK1, "MainScene, 180 frames at 1/60: the four pins of tools/check.sh replay\n    got  " + checkpoints + "\n    want " + kK1);
}

void testLegacyFrameReproducesTheParentedWorldAtTwoCadences() {
    // The parented world is where the parent-cache cadence (H1) shows: the hash of the SAME tick differs between one tick a
    // frame and two or three, because ticks 2 and 3 of a frame read the matrix the previous frame left. The transcription
    // reproduces what the real app recorded for each (K9 and K10), so it IS the app's cadence and not a plausible copy of it.
    Scenario slow;
    if (!started(slow, kParented)) return;
    slow.frame(120);
    const std::string atSixty = slow.checkpoints();
    CHECK_MSG(atSixty == kK9, "driver_parented at 1/60 (K9)\n    got  " + atSixty + "\n    want " + kK9);

    Scenario quick;
    quick.step = 0.04f;
    if (!started(quick, kParented)) return;
    quick.frame(120);
    const std::string atFortyMs = quick.checkpoints();
    CHECK_MSG(atFortyMs == kK10, "driver_parented at 0.04 (K10)\n    got  " + atFortyMs + "\n    want " + kK10);

    // H1, said once and PINNED (a finding, not an endorsement): checkpoint 60 is the world after 60 ticks either way, and the two
    // cadences give two worlds. With the parent's matrix refreshed before every tick they would agree.
    CHECK_MSG(atSixty.find("60:767c2846df990bac") != std::string::npos && atFortyMs.find("60:dfc65f02ab21ca51") != std::string::npos &&
                  std::string("767c2846df990bac") != "dfc65f02ab21ca51",
              "the same tick of the same world hashes differently at the two frame cadences (H1)");
}

void testLegacyFrameReproducesTheInterpolatedWorlds() {
    // H3 (the final checkpoint hashes the DRAWN pose, which depends on alpha) and H1 x H3 (a child under an interpolated parent
    // reads the drawn pose of the previous frame): none of the app's pinned scenes has an InterpolatedTransformComponent. K11a, K11b
    // and K12 are the corpus lines that do, recorded from the real app, and the transcription must give the same numbers.
    {
        Scenario run;
        run.step = 0.04f;
        if (!started(run, kMainScene)) return;
        run.push(std::make_unique<Trace::InterpolateExtra>("*"));
        run.frame(120);
        const std::string got = run.checkpoints();
        CHECK_MSG(got == kK11a, "MainScene, interp:*, 0.04 (K11a)\n    got  " + got + "\n    want " + kK11a);
    }
    {
        Scenario run;
        if (!started(run, kMainScene)) return;
        run.push(std::make_unique<Trace::InterpolateExtra>("*"));
        run.frame(120);
        const std::string got = run.checkpoints();
        CHECK_MSG(got == kK11b, "MainScene, interp:*, 1/60 (K11b: the final checkpoint is of the drawn pose at alpha 0)\n    got  " + got + "\n    want " + kK11b);
    }
    {
        Scenario run;
        run.step = 0.04f;
        if (!started(run, kParented)) return;
        run.push(std::make_unique<Trace::InterpolateExtra>("parent"));
        run.frame(120);
        const std::string got = run.checkpoints();
        CHECK_MSG(got == kK12, "driver_parented, interp:parent, 0.04 (K12, H1 x H3)\n    got  " + got + "\n    want " + kK12);
    }
}

// ---- the oracle's negative control -------------------------------------------------------------------------------------------

void testTheRefreshingControlDiffersOnTheParentedWorldAndAgreesOnMainScene() {
    // A variant of the transcription that refreshes the world matrices before EVERY tick (the "helpful" refresh a driver might
    // add) must differ from LegacyFrame on the parented world, at BOTH frame cadences, and agree on MainScene, whose only parented
    // entity has no body and no collider. If it did not differ, the parented world would be blind to the very change it exists to
    // catch, and this case fails. At one tick a frame the refresh changes nothing but tick 1 (the cache is the parent's pose after
    // the previous tick either way); at 0.04 ticks 2 and 3 of a frame also read a stale cache, which the refresh then corrects.
    const auto hashesOf = [](const char* scene, float step, int frames, bool refreshing) {
        Scenario run;
        run.step = step;
        run.world.refreshBeforeEveryTick = refreshing;
        if (!started(run, scene, false)) return std::vector<uint64_t>{};
        auto probe = std::make_unique<HashEveryTick>();
        HashEveryTick* hashes = probe.get();
        run.push(std::move(probe));
        run.frame(frames);
        return hashes->hashes;
    };

    // Where the two first differ, in ticks, and kNever when they never do. NOT the size of the run: a check of "less than the
    // run's length" holds for every outcome, which this case once had at 0.04 (a mutant that made the refresh do nothing there
    // passed: found in the review of C0); the sentinel is what a check can fail on.
    constexpr size_t kNever = static_cast<size_t>(-1);
    const auto firstDifference = [&](float step) {
        const std::vector<uint64_t> legacyRun = hashesOf(kParented, step, 120, false);
        const std::vector<uint64_t> refreshedRun = hashesOf(kParented, step, 120, true);
        CHECK_MSG(!legacyRun.empty() && legacyRun.size() == refreshedRun.size(), "both ran the same number of ticks");
        size_t at = 0;
        while (at < legacyRun.size() && at < refreshedRun.size() && legacyRun[at] == refreshedRun[at]) ++at;
        return at < legacyRun.size() ? at : kNever;
    };
    const size_t atFortyMs = firstDifference(0.04f);
    CHECK_MSG(atFortyMs != kNever,
              "THE WORLD IS BLIND: a refresh before every tick left every tick's hash of the parented world as it was at 0.04");
    // And at ONE tick a frame, where a refresh before every tick is the same as a refresh before the tick loop (the "helpful
    // refresh" of M18, an extra transform pass before the ticks of frame 1): the ball starts in contact with the child, so the
    // matrix tick 1 reads (the identity, the cache being absent) against the real one decides whether the ball is touching, and the
    // hash differs from the first ticks. Without that the fixture is blind to this mutant in every hash and every pin, and only a
    // trace column (the world-matrix cache at tick 1) would see it.
    const size_t atSixty = firstDifference(1.0f / 60.0f);
    CHECK_MSG(atSixty != kNever && atSixty < 4,
              "a refresh before the first tick moves the hash of the parented world at one tick a frame, in its first ticks: first difference at tick index " +
                  (atSixty == kNever ? std::string("never") : std::to_string(atSixty)));

    const std::vector<uint64_t> legacyMain = hashesOf(kMainScene, 0.04f, 120, false);
    const std::vector<uint64_t> refreshedMain = hashesOf(kMainScene, 0.04f, 120, true);
    CHECK_MSG(legacyMain == refreshedMain, "and on MainScene, whose only parented entity has no body and no collider, the refresh changes nothing");
}

// ---- the oracle's replay and scene-load halves, held to what the real app did ---------------------------------------------------

// What a run of the transcription left behind, as the corpus's `final` row and the app's own log lines say it.
struct Outcome {
    bool ran{false};
    bool diverged{false};
    uint64_t divergedAt{0};
    uint64_t tick{0};
    uint64_t finalHash{0};
    std::vector<uint64_t> tickAfterFrame;   // the clock's tick at the end of each frame: the trace's F rows, column 3
};

std::string hex16(uint64_t value) {
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(value));
    return text;
}

// Records `scene` for `frames` frames through the transcription (with every entity interpolated when `interp`) and hands the
// recording back, its final checkpoint added as the app adds it.
bool recordRun(InputRecording& out, const char* scene, float step, int frames, bool interp) {
    Scenario run;
    run.step = step;
    if (!started(run, scene)) return false;
    if (interp) run.push(std::make_unique<Trace::InterpolateExtra>("*"));
    run.frame(frames);
    legacy::finishRecording(run.world);
    out = *run.world.m_recording;
    return true;
}

// Replays `recording` through the transcription's m_replay branch: the compare inside the tick loop, the break at the end of the
// recording, and the final compare after the last frame.
Outcome replayRun(const InputRecording& recording, const char* scene, float step, int frames, bool interp) {
    Outcome out;
    Scenario run;
    run.step = step;
    if (!started(run, scene, false)) return out;
    if (interp) run.push(std::make_unique<Trace::InterpolateExtra>("*"));
    run.world.m_replay = std::make_unique<InputRecording>(recording);
    for (int i = 0; i < frames; ++i) {
        run.frame(1);
        out.tickAfterFrame.push_back(run.tick());
    }
    legacy::finishRecording(run.world);
    out.ran = true;
    out.diverged = run.world.m_replayDiverged;
    out.divergedAt = run.world.m_replayDivergedAtTick;
    out.tick = run.tick();
    out.finalHash = StateHash::Compute(run.world.registry);
    return out;
}

void corruptCheckpoint(InputRecording& recording, uint64_t tick) {
    for (ReplayCheckpoint& point : recording.checkpoints) {
        if (point.tick == tick) point.hash = 0xdeadbeefdeadbeefull;
    }
}

void testLegacyFrameReplaysWhatItRecordedAndCatchesACorruptedCheckpoint() {
    // The transcription's replay half (stepRecording's m_replay branch, the break at the end of the recording, finishRecording's
    // compare) was transcribed and run by no case. Held here to what the REAL app did on the same recordings, from the corpus's
    // base set: K15 (a replay of K1 run 60 frames past its end), K18a and K18b (checkpoints at 60, and at 60 and 120, rewritten
    // as deadbeefdeadbeef: "Replay diverged at tick 60", once, the run to its end), the last checkpoint rewritten (the third step
    // of tools/verify-replay.sh: "diverged at tick 180", which only finishRecording compares) and K16a (H7).
    InputRecording k1;
    if (!recordRun(k1, kMainScene, 1.0f / 60.0f, 180, false)) return;
    CHECK_MSG(k1.ticks.size() == 180 && k1.checkpoints.size() == 4, "K1 recorded through the transcription: 180 ticks, 4 checkpoints");

    {   // K15
        const Outcome out = replayRun(k1, kMainScene, 1.0f / 60.0f, 240, false);
        CHECK_MSG(out.ran && !out.diverged, "K15: a recording replayed through the transcription reproduces (no divergence)");
        CHECK_EQ(static_cast<int>(out.tick), 180);
        CHECK_MSG(hex16(out.finalHash) == "146038be260a03e0", "K15: the final hash is the recording's last checkpoint (the app's `final 180 146038be260a03e0`), got " + hex16(out.finalHash));
        // 180 frames of one tick, then 60 frames the replay has no tick for: the F rows of K15 at tick 180 are frame 179 and the 60 after it.
        int atTheEnd = 0;
        for (const uint64_t tick : out.tickAfterFrame) atTheEnd += tick == 180 ? 1 : 0;
        CHECK_MSG(atTheEnd == 61, "K15: 61 frames end at tick 180 (the one that ran it, and the 60 that had nothing left to run), got " + std::to_string(atTheEnd));
    }
    {   // K18a
        InputRecording corrupt = k1;
        corruptCheckpoint(corrupt, 60);
        const Outcome out = replayRun(corrupt, kMainScene, 1.0f / 60.0f, 180, false);
        CHECK_MSG(out.diverged && out.divergedAt == 60, "K18a: a checkpoint rewritten at tick 60 diverges AT 60 (the loop's own compare), got " + std::to_string(out.divergedAt));
        CHECK_EQ(static_cast<int>(out.tick), 180);
        CHECK_MSG(hex16(out.finalHash) == "146038be260a03e0", "K18a: and the run goes on to its end (the app's `final 180 146038be260a03e0`)");
    }
    {   // K18b
        InputRecording corrupt = k1;
        corruptCheckpoint(corrupt, 60);
        corruptCheckpoint(corrupt, 120);
        const Outcome out = replayRun(corrupt, kMainScene, 1.0f / 60.0f, 180, false);
        CHECK_MSG(out.diverged && out.divergedAt == 60, "K18b: with 60 and 120 both rewritten only the FIRST divergence is kept, got tick " + std::to_string(out.divergedAt));
    }
    {   // the last checkpoint: finishRecording's compare, the only one that sees it
        InputRecording corrupt = k1;
        corruptCheckpoint(corrupt, 180);
        const Outcome out = replayRun(corrupt, kMainScene, 1.0f / 60.0f, 180, false);
        CHECK_MSG(out.diverged && out.divergedAt == 180, "the last checkpoint rewritten is caught AT 180 by the final compare, got tick " + std::to_string(out.divergedAt));
    }
    {   // K16a, H7: a recording of an interpolated world ends on the DRAWN pose; its replay, run past the end, compares the other one
        InputRecording k11b;
        if (!recordRun(k11b, kMainScene, 1.0f / 60.0f, 120, true)) return;
        CHECK_MSG(k11b.ticks.size() == 120 && !k11b.checkpoints.empty() && hex16(k11b.checkpoints.back().hash) == "dc4a67859e950593",
                  "K11b recorded through the transcription: 120 ticks, the last checkpoint dc4a67859e950593");
        const Outcome out = replayRun(k11b, kMainScene, 1.0f / 60.0f, 240, true);
        CHECK_MSG(out.diverged && out.divergedAt == 120, "K16a (H7): the replay of an interpolated recording past its end diverges AT 120, got tick " + std::to_string(out.divergedAt));
        CHECK_MSG(hex16(out.finalHash) == "a2a03d74d31e2069", "K16a: with the app's `final 120 a2a03d74d31e2069`, got " + hex16(out.finalHash));
    }
}

void testLegacyFrameLoadsASceneWhereTheOldFrameDid() {
    // The scene-load half (the load-break, applyPendingSceneLoad, m_pacer.Reset(), the clock the loaded scene brings) was
    // transcribed and run by no case. Held to K22 of the base set, which asks for a load from MainScene at tick 8, the FIRST of
    // the two ticks frame 3 owes at 0.04: the old frame stops at 8 (the load-break; K13, the same path through TimeStutter, shows
    // it too, but needs the plugin, which this suite cannot load), the load is applied after the frame, and the new scene starts
    // from a pacer with nothing in it.
    Scenario run;
    run.step = 0.04f;
    if (!started(run, kMainScene, false)) return;
    struct TickSeen final : EngineLayer {
        std::vector<uint64_t> ticks;
        const char* Name() const override { return "TickSeen"; }
        void OnFixedUpdate(entt::registry& registry, float) override {
            const auto* clock = registry.ctx().find<SimulationClock>();
            if (clock != nullptr) ticks.push_back(clock->tick);
        }
    };
    auto seen = std::make_unique<TickSeen>();
    TickSeen* ticksSeen = seen.get();
    run.push(std::make_unique<Trace::LoadExtra>(8, kParented));
    run.push(std::move(seen));
    std::vector<uint64_t> tickAfterFrame;
    for (int i = 0; i < 60; ++i) {
        run.frame(1);
        tickAfterFrame.push_back(run.tick());
    }

    CHECK_EQ(run.world.sceneLoadedHookCalls, 1);
    // The trace's T rows: ticks 1 to 8 of MainScene, and then the loaded scene's 1, 2 (frame 4's first two): frame 3 ran ONE tick.
    const std::vector<uint64_t> wantSeen = {1, 2, 3, 4, 5, 6, 7, 8, 1, 2, 3, 4, 5, 6};
    CHECK_MSG(ticksSeen->ticks.size() >= wantSeen.size() && std::equal(wantSeen.begin(), wantSeen.end(), ticksSeen->ticks.begin()),
              "K22: the old frame stops at the tick that asked for the load (8, with 9 still owed), and the loaded scene's ticks start from 1");
    // The trace's F rows, column 3, are 2 4 7 8 | 2 4 7 9 11 14 16 19: the clock a layer reads in OnUpdate. Read here AFTER the whole
    // frame, the load having been applied, frame 3 ends on the loaded scene's clock (0), and the rest are a fresh pacer's 2, 4, 7,
    // 9, 11, 14, ... (K2's, which has no load): a pacer that kept what it owed would not give them.
    const std::vector<uint64_t> wantFrames = {2, 4, 7, 0, 2, 4, 7, 9, 11, 14, 16, 19};
    CHECK_MSG(tickAfterFrame.size() >= wantFrames.size() && std::equal(wantFrames.begin(), wantFrames.end(), tickAfterFrame.begin()),
              "K22: the clock at the end of frames 0 to 11 is 2 4 7 0 (the load applied) and then a fresh pacer's 2 4 7 9 11 14 16 19");
    CHECK_EQ(static_cast<int>(run.tick()), 134);
    const std::string finalHash = hex16(StateHash::Compute(run.world.registry));
    CHECK_MSG(finalHash == "e6a356e5f0aa161d", "K22: the final hash is the app's `final 134 e6a356e5f0aa161d`, got " + finalHash);
}

void testLegacyFrameStopsAReplayThatAPauseHasStalled() {
    // The stall guard (the transcription's 2323-2333: nobody watching, 600 stalled frames, recorded ticks left) was transcribed
    // and run by no case. Held to what the real app did on the same run, tools/verify-replay-stall.sh (recorded in the S7 card): a
    // 120-tick recording replayed with a layer that pauses from OnUpdate once the tick reaches 40 says "Replay stalled at tick 40
    // of 120" and asks to quit; the same pause at tick 120, after the last recorded tick, is an idle replay and is not a stall.
    struct PauseFromUpdate final : EngineLayer {
        uint64_t at;
        explicit PauseFromUpdate(uint64_t tick) : at(tick) {}
        const char* Name() const override { return "PauseFromUpdate"; }
        void OnUpdate(entt::registry& registry, float) override {
            const auto* clock = registry.ctx().find<SimulationClock>();
            if (clock != nullptr && clock->tick >= at) TimeControl::Get(registry).SetPaused(true);
        }
    };
    InputRecording recording;
    if (!recordRun(recording, kMainScene, 1.0f / 60.0f, 120, false)) return;
    CHECK_MSG(recording.ticks.size() == 120, "a recording of 120 ticks");

    const auto replayPausedAt = [&](uint64_t pauseAt, int frames, bool nobodyWatching) {
        Scenario run;
        run.nobodyWatching = nobodyWatching;
        if (!started(run, kMainScene, false)) return std::make_tuple(false, uint64_t{0}, false);
        run.push(std::make_unique<PauseFromUpdate>(pauseAt));
        run.world.m_replay = std::make_unique<InputRecording>(recording);
        run.frame(frames);
        const bool stalled = run.world.m_replayStalled;
        const uint64_t at = run.world.m_replayStalledAtTick;
        const bool quit = Application::QuitRequested();
        Application::ClearQuitRequest();   // the latch is the process's: the next case must not start with it set
        return std::make_tuple(stalled && quit, at, stalled);
    };
    {
        const auto [stopped, at, stalled] = replayPausedAt(40, 900, true);
        CHECK_MSG(stalled && stopped && at == 40, "paused at tick 40 with nobody watching: stalled AT 40 and a quit asked for, got tick " + std::to_string(at));
    }
    {
        const auto [stopped, at, stalled] = replayPausedAt(40, 900, false);
        CHECK_MSG(!stalled && !stopped && at == 0, "the same run with a person watching is never failed: it is theirs to resume");
    }
    {
        const auto [stopped, at, stalled] = replayPausedAt(120, 900, true);
        CHECK_MSG(!stalled && !stopped && at == 0, "paused at the LAST recorded tick: an idle replay, not a stalled one");
    }
}

void testLegacyFrameIsRepeatableInOneProcess() {
    // Run the same world twice in one process: the same hash at every tick. The transcription holds no global it does not
    // reset (the quit latch and the input snapshot are the process's, and a case that leaves them set ends the next one).
    CHECK_MSG(!Application::QuitRequested(), "the quit latch is clear");
    const auto hashes = [](float step) {
        Scenario run;
        run.step = step;
        if (!started(run, kParented, false)) return std::vector<uint64_t>{};
        auto probe = std::make_unique<HashEveryTick>();
        HashEveryTick* out = probe.get();
        run.push(std::move(probe));
        run.frame(60);
        return out->hashes;
    };
    CHECK_MSG(hashes(0.04f) == hashes(0.04f), "the parented world twice at 0.04: the same hash at every tick");
    CHECK_MSG(hashes(1.0f / 60.0f) == hashes(1.0f / 60.0f), "and at 1/60");
}

// ---- the frame-delta arithmetic, held to its own text ----------------------------------------------------------------------

void testLegacyFrameDeltaIsTheOldArithmetic() {
    // The function C2 will extract, as it is in Run now. A few values the arithmetic is read to give: a --fixed-step run (the step
    // itself, nothing clamped away), a normal free-running frame, a hitch longer than the clamp (its excess is reported and never
    // reaches the accumulator), a zero delta and a clock that went backwards (clamped to zero).
    using legacy::LegacyFrameDelta;
    {
        const auto delta = LegacyFrameDelta(10.5, 10.0, 1.0f / 60.0f);
        CHECK_MSG(delta.deltaTime == 1.0f / 60.0f && delta.clampedAway == 0.0, "fixed step: the step, and nothing clamped away however long the frame really was");
        CHECK_MSG(delta.rawDelta == static_cast<float>(0.5), "and the raw delta is still read");
    }
    {
        const auto delta = LegacyFrameDelta(1.0 + 0.016, 1.0, 0.0f);
        CHECK_MSG(delta.deltaTime == static_cast<float>(1.016 - 1.0) && delta.clampedAway == 0.0, "free-running, a normal frame: the raw delta");
    }
    {
        const auto delta = LegacyFrameDelta(2.15, 2.0, 0.0f);
        CHECK_MSG(delta.deltaTime == legacy::kMaxFrameDelta, "free-running, a 0.15 s hitch: clamped to kMaxFrameDelta");
        CHECK_MSG(delta.clampedAway == static_cast<double>(static_cast<float>(2.15 - 2.0) - legacy::kMaxFrameDelta), "and the excess is reported, as a double of a float difference");
    }
    {
        const auto zero = LegacyFrameDelta(3.0, 3.0, 0.0f);
        CHECK_MSG(zero.deltaTime == 0.0f && zero.clampedAway == 0.0, "a zero delta stays zero");
        const auto back = LegacyFrameDelta(2.9, 3.0, 0.0f);
        CHECK_MSG(back.deltaTime == 0.0f && back.clampedAway == 0.0 && back.rawDelta < 0.0f, "a clock that went backwards is clamped to zero, its raw delta kept");
    }
}

// ---- C2: the function the arithmetic became, held to the arithmetic ---------------------------------------------------------

// A generator whose sequence is the same on every compiler and every standard library (std::uniform_real_distribution is
// implementation defined). The constants are the ones test_timecontrol's pump and test_gameruntime's E50 jitter use; the HIGH
// bits are read, because the low bits of this generator alternate.
struct FrameLcg {
    uint32_t state;
    uint32_t NextBits() {
        state = state * 1664525u + 1013904223u;
        return state;
    }
    double Next01() { return static_cast<double>(NextBits() >> 8) / 16777216.0; }   // [0, 1)
};

uint32_t bitsOf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}

uint64_t bitsOf(double value) {
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}

// Which of the three fields of the two answers differ in their bits (a NaN or a signed zero is a difference here, as it would
// be to the pacer or to a trace).
struct FieldMisses {
    bool rawDelta{false};
    bool deltaTime{false};
    bool clampedAway{false};
    bool Any() const { return rawDelta || deltaTime || clampedAway; }
};

FieldMisses compareWithTheOldArithmetic(const FrameDelta& now, const legacy::FrameDelta& old) {
    FieldMisses misses;
    misses.rawDelta = bitsOf(now.rawDelta) != bitsOf(old.rawDelta);
    misses.deltaTime = bitsOf(now.deltaTime) != bitsOf(old.deltaTime);
    misses.clampedAway = bitsOf(now.clampedAway) != bitsOf(old.clampedAway);
    return misses;
}

void testFrameTimingIsTheOldArithmeticBitForBit() {
    // 10,000 frames, held to LegacyFrameDelta (the arithmetic of SupersonicApp::Run as it was before C2, copied verbatim above)
    // in all three fields, bit for bit. Four clocks that have run for different lengths of time (the cast to float comes AFTER
    // the double subtraction: a function that cast each reading first would agree near zero and disagree after an hour, which
    // is what the later clocks are for), each of 2500 frames of every shape the arithmetic has a branch for: a normal frame of
    // 0 to 0.25 s (both sides of the 0.10 s clamp), a frame of no time, a clock that went backwards, the 0.15 s hitch, a frame
    // of exactly the clamp, a window dragged for 0.5 to 3 s; each under all three steps, 0 (free-running), 1/60 and 0.04.
    CHECK_MSG(bitsOf(kMaxFrameDelta) == bitsOf(legacy::kMaxFrameDelta), "the clamp is the old clamp, 0.10 s, to the bit");

    const float steps[] = {0.0f, 1.0f / 60.0f, 0.04f};
    const double starts[] = {0.0, 123.456789, 3600.0 + 1.0 / 3.0, 1.0e6 + 0.1};
    constexpr int kFramesPerClock = 2500;
    constexpr int kExpectedFrames = 4 * kFramesPerClock;

    FrameLcg lcg{20261129u};
    int frames = 0;
    int rawMisses = 0, deltaMisses = 0, clampedMisses = 0;
    std::string firstMiss;

    // What the stream held, counted from the OLD arithmetic's answers (so a function that answers zeros cannot also empty the
    // counts and pass a check of them): a test that never reaches a branch holds nothing about it.
    int freeRunning = 0, fixedStep = 0, clampedFrames = 0, hitches = 0, backwards = 0, noTime = 0, longFrames = 0;
    int fixedStepOnALongFrame = 0, atTheClamp = 0, belowTheClamp = 0;

    for (int clockIndex = 0; clockIndex < 4; ++clockIndex) {
        double last = starts[clockIndex];
        for (int i = 0; i < kFramesPerClock; ++i) {
            double elapsed = lcg.Next01() * 0.25;
            if (i % 53 == 0) elapsed = 0.5 + lcg.Next01() * 2.5;
            else if (i % 41 == 0) elapsed = 0.15;
            else if (i % 29 == 0) elapsed = -(0.0005 + lcg.Next01() * 0.02);
            else if (i % 17 == 0) elapsed = 0.0;
            else if (i % 11 == 0) elapsed = static_cast<double>(kMaxFrameDelta);
            const float fixedDelta = steps[(i + clockIndex) % 3];
            const double current = last + elapsed;

            const legacy::FrameDelta old = legacy::LegacyFrameDelta(current, last, fixedDelta);
            const FrameDelta now = ComputeFrameDelta(current, last, fixedDelta);
            const FieldMisses misses = compareWithTheOldArithmetic(now, old);
            if (misses.Any() && firstMiss.empty()) {
                char line[400];
                std::snprintf(line, sizeof line,
                              "clock %d frame %d: current %.17g last %.17g fixed %.9g: raw %.9g (%08x) wanted %.9g (%08x), delta %.9g (%08x) wanted %.9g (%08x), "
                              "clamped %.17g (%016llx) wanted %.17g (%016llx)",
                              clockIndex, i, current, last, static_cast<double>(fixedDelta), static_cast<double>(now.rawDelta), bitsOf(now.rawDelta),
                              static_cast<double>(old.rawDelta), bitsOf(old.rawDelta), static_cast<double>(now.deltaTime), bitsOf(now.deltaTime),
                              static_cast<double>(old.deltaTime), bitsOf(old.deltaTime), now.clampedAway,
                              static_cast<unsigned long long>(bitsOf(now.clampedAway)), old.clampedAway, static_cast<unsigned long long>(bitsOf(old.clampedAway)));
                firstMiss = line;
            }
            rawMisses += misses.rawDelta ? 1 : 0;
            deltaMisses += misses.deltaTime ? 1 : 0;
            clampedMisses += misses.clampedAway ? 1 : 0;

            ++frames;
            if (fixedDelta > 0.0f) {
                ++fixedStep;
                if (old.rawDelta > legacy::kMaxFrameDelta) ++fixedStepOnALongFrame;
            } else {
                ++freeRunning;
                if (old.clampedAway > 0.0) ++clampedFrames;
                if (old.rawDelta < 0.0f) ++backwards;
                if (old.rawDelta == 0.0f) ++noTime;
                if (old.rawDelta == legacy::kMaxFrameDelta) ++atTheClamp;
                if (old.rawDelta > 0.0f && old.rawDelta < legacy::kMaxFrameDelta) ++belowTheClamp;
                if (elapsed == 0.15) ++hitches;
                if (old.rawDelta > 0.5f) ++longFrames;
            }
            last = current;
        }
    }

    CHECK_EQ(frames, kExpectedFrames);
    CHECK_MSG(rawMisses == 0, "rawDelta equals the old one to the bit on every frame (" + std::to_string(rawMisses) + " differ). First: " + firstMiss);
    CHECK_MSG(deltaMisses == 0, "deltaTime equals the old one to the bit on every frame (" + std::to_string(deltaMisses) + " differ). First: " + firstMiss);
    CHECK_MSG(clampedMisses == 0, "clampedAway equals the old one to the bit on every frame (" + std::to_string(clampedMisses) + " differ). First: " + firstMiss);

    // The stream reached every branch, under every step: a stream of 10,000 normal frames would pass a function that got the
    // clamp, the sign or the fixed step wrong.
    CHECK_MSG(fixedStep > 3000 && freeRunning > 3000, "both the fixed steps and the free-running clock were driven");
    CHECK_MSG(clampedFrames > 500, "free-running frames longer than the clamp, whose excess is reported, were driven: " + std::to_string(clampedFrames));
    CHECK_MSG(belowTheClamp > 500, "free-running frames shorter than the clamp, which pass through unchanged, were driven: " + std::to_string(belowTheClamp));
    CHECK_MSG(hitches > 20 && longFrames > 20, "the 0.15 s hitch and the window dragged for seconds were driven");
    CHECK_MSG(backwards > 20 && noTime > 20, "a clock that went backwards and a frame of no time were driven");
    CHECK_MSG(atTheClamp > 20, "frames of exactly the clamp were driven: nothing is clamped away at the boundary itself");
    CHECK_MSG(fixedStepOnALongFrame > 100, "a fixed step on a frame longer than the clamp was driven: the step is fed and nothing is clamped away");
}

void testFrameTimingAnswersTheCornersTheOldArithmeticDid() {
    // The corners the stream above reaches only by chance or not at all, each held to the old arithmetic AND to the value it is
    // read to give (so the oracle and the function are not both wrong the same way).
    const auto sameAsOld = [](double current, double last, float fixedDelta, const std::string& what) {
        const FrameDelta now = ComputeFrameDelta(current, last, fixedDelta);
        const legacy::FrameDelta old = legacy::LegacyFrameDelta(current, last, fixedDelta);
        CHECK_MSG(!compareWithTheOldArithmetic(now, old).Any(), what);
        return now;
    };

    {
        // The boundary: a frame of exactly the clamp is not clamped, and nothing is reported as thrown away.
        const FrameDelta atClamp = sameAsOld(8.0 + static_cast<double>(kMaxFrameDelta), 8.0, 0.0f, "a free-running frame of exactly the clamp");
        CHECK_MSG(atClamp.rawDelta == kMaxFrameDelta && atClamp.deltaTime == kMaxFrameDelta && atClamp.clampedAway == 0.0,
                  "exactly the clamp: it passes through and nothing is clamped away");
        // One float step above it: the clamp and an excess of one ulp, as a double of the float difference.
        const float justOver = std::nextafter(kMaxFrameDelta, 1.0f);
        const FrameDelta over = sameAsOld(8.0 + static_cast<double>(justOver), 8.0, 0.0f, "a free-running frame one float above the clamp");
        CHECK_MSG(over.deltaTime == kMaxFrameDelta && over.clampedAway == static_cast<double>(justOver - kMaxFrameDelta) && over.clampedAway > 0.0,
                  "one ulp over the clamp: clamped to it, the excess reported (not rounded away)");
    }
    {
        // A fixed step: the step is fed, however long the frame really was, and the raw delta is still handed back (the perf
        // sample and the limiter read it under --fixed-step too).
        const FrameDelta fixed = sameAsOld(500.75, 500.0, 0.04f, "a fixed step on a frame of three quarters of a second");
        CHECK_MSG(fixed.deltaTime == 0.04f && fixed.clampedAway == 0.0 && fixed.rawDelta == 0.75f,
                  "fixed step: the step, nothing clamped away, the raw delta kept");
    }
    {
        // Not a step at all: a negative or NaN fixedDelta is a free-running clock by the old spelling (`> 0` for the step, `<= 0`
        // for the clamp). For NaN the two conditions are not complements: the delta is clamped and nothing is reported. The
        // function keeps the spelling, so the corner is the same, and a "tidier" rewrite of one half is seen here.
        const FrameDelta negative = sameAsOld(2.15, 2.0, -1.0f, "a negative fixed step");
        CHECK_MSG(negative.deltaTime == kMaxFrameDelta && negative.clampedAway > 0.0, "a negative fixed step is a free-running clock");
        const FrameDelta nan = sameAsOld(2.15, 2.0, std::numeric_limits<float>::quiet_NaN(), "a NaN fixed step");
        CHECK_MSG(nan.deltaTime == kMaxFrameDelta && nan.clampedAway == 0.0, "a NaN fixed step: clamped, and (as the old spelling has it) nothing reported");
    }
    {
        // The cast is after the subtraction: two readings an hour into a run, 16 ms apart, are 16 ms apart as a float. Cast to
        // float first, each is a multiple of 2^-12 s (a float near 3600 has a spacing of 244 microseconds), and they come out
        // 15.87 ms or 16.11 ms apart, outside the bounds below.
        const double base = 3600.123456789;
        const FrameDelta hour = sameAsOld(base + 0.016, base, 0.0f, "a frame an hour into a run");
        CHECK_MSG(hour.rawDelta == static_cast<float>((base + 0.016) - base) && hour.rawDelta > 0.0159f && hour.rawDelta < 0.0161f,
                  "the elapsed time is taken in double and cast once: 16 ms an hour in is still 16 ms");
    }
    {
        // A clock that went backwards: the raw delta keeps its sign (the perf sample and the limiter see it), the simulation is fed 0.
        const FrameDelta back = sameAsOld(9.99, 10.0, 0.0f, "a clock that went backwards");
        CHECK_MSG(back.rawDelta < 0.0f && back.deltaTime == 0.0f && back.clampedAway == 0.0, "backwards: the sign kept in the raw delta, 0 fed to the simulation");
    }
    {
        // It is a pure function of its three arguments: the same call twice is the same answer, bit for bit.
        const FrameDelta a = ComputeFrameDelta(77.7, 77.65, 0.0f);
        const FrameDelta b = ComputeFrameDelta(77.7, 77.65, 0.0f);
        CHECK_MSG(bitsOf(a.rawDelta) == bitsOf(b.rawDelta) && bitsOf(a.deltaTime) == bitsOf(b.deltaTime) && bitsOf(a.clampedAway) == bitsOf(b.clampedAway),
                  "the same arguments, the same answer: no clock is read inside");
    }
}

// ---- the source-text cases ---------------------------------------------------------------------------------------------------

// Runs of whitespace (and a comment's slashes at a line start) reduced to single spaces, so a statement that wraps across lines
// is one string. Comments are NOT removed: the cases look for statements and the text between them is skipped by `find`.
std::string squeezed(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    bool space = false;
    for (const char c : text) {
        if (c == ' ' || c == '\n' || c == '\t' || c == '\r') {
            space = true;
        } else {
            if (space && !out.empty()) out.push_back(' ');
            space = false;
            out.push_back(c);
        }
    }
    return out;
}

// `source` with every `//` comment removed to the end of its line, whitespace squeezed. What a statement's spelling is read from.
std::string withoutComments(const std::string& text) {
    std::string out;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        const size_t slashes = line.find("//");
        out += slashes == std::string::npos ? line : line.substr(0, slashes);
        out += '\n';
    }
    return squeezed(out);
}

// The text of SupersonicApp::Run, from its signature to the end of the file's function (the next function at column zero).
std::string textOfRun(const std::string& source) {
    const size_t begin = source.find("void SupersonicApp::Run() {");
    if (begin == std::string::npos) return {};
    const size_t end = source.find("\nvoid SupersonicApp::", begin + 10);
    return source.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
}

void testRunHandsThePhasesWhatTheyAreMeantToGet() {
    // SOURCE TEXT, spelling and not meaning (precedent: test_debugdraw's feeds-the-held-list case). What SupersonicApp::Run hands
    // the simulate block and what it does after it, as the text spells them at the commit under test: the call of
    // ComputeFrameDelta and the one rawDelta the perf sample and the limiter both read (the old inline arithmetic until C2), the
    // input discard's expression, the pacer's own BeginFrame call, the stall guard's `maxFrames > 0`, the replay's early break, the click
    // discard's expression, and the three constants the transcription above copies. They are the catchers of the
    // mutants no corpus line reaches (M23, M24, M26 to M28): no K line varies `clampedAway`, `stepping` or the editor's
    // operands, so a Run that handed 0, false or true for any of them leaves every pin, probe, trace and picture green.
    // EDITED BY EVERY COMMIT THAT MOVES A STATEMENT (C2 moves the arithmetic into ComputeFrameDelta, C3 the pacer call and the
    // loop into Simulate, C4 the discard and the clicks into PreSimulate and CloseFrameInput), as test_debugdraw's is.
    const std::string source = readFile("src/core/SupersonicApp.cpp");
    CHECK_MSG(!source.empty(), "src/core/SupersonicApp.cpp is read (the suite runs from the repository root)");
    if (source.empty()) return;
    const std::string run = withoutComments(textOfRun(source));
    CHECK_MSG(!run.empty(), "SupersonicApp::Run is found");
    const std::string all = withoutComments(source);

    const auto has = [&](const std::string& haystack, const std::string& needle, const std::string& what) {
        CHECK_MSG(haystack.find(squeezed(needle)) != std::string::npos, what + "\n    missing: " + needle);
    };

    // The three constants LegacyFrame copies. The clamp moved into core/FrameTiming.hpp in C2, beside the function that reads
    // it; the solver's step and the default game tick moved to core/SimulationClock.hpp in C1, because RecordingSession needs the
    // second (the step a recording falls back to when the world has no clock) and a source file of its own cannot read the app's
    // anonymous namespace. The text is the same text, `inline` added, in its new file.
    const std::string timingHeader = withoutComments(readFile("src/core/FrameTiming.hpp"));
    CHECK_MSG(!timingHeader.empty(), "src/core/FrameTiming.hpp is read");
    has(timingHeader, "inline constexpr float kMaxFrameDelta = 0.10f;", "the clamp (FrameTiming.hpp)");
    const std::string clockHeader = withoutComments(readFile("src/core/SimulationClock.hpp"));
    CHECK_MSG(!clockHeader.empty(), "src/core/SimulationClock.hpp is read");
    has(clockHeader, "inline constexpr float kFixedPhysicsStep = 1.0f / 60.0f;", "the solver's step (SimulationClock.hpp)");
    has(clockHeader, "inline constexpr float kDefaultGameTick = 1.0f / 60.0f;", "the default game tick (SimulationClock.hpp)");
    CHECK_MSG(all.find("constexpr float kMaxFrameDelta") == std::string::npos && all.find("constexpr float kFixedPhysicsStep") == std::string::npos &&
                  all.find("constexpr float kDefaultGameTick") == std::string::npos,
              "and SupersonicApp.cpp no longer declares a second copy of any of the three");

    // The frame-delta arithmetic moved into ComputeFrameDelta (C2). Run makes ONE call with the two clock readings and the
    // authored step, replaces the earlier reading at once (M27: the two readings swapped; M28: the replacement dropped), and
    // keeps the one answer whole, reading its three fields once each: the perf sample and the limiter's work seconds are handed the
    // SAME rawDelta (the clamp has worked on it inside the function), so no site recomputes it (after `lastTime = currentTime` a
    // recomputation is 0). The free-running branch of the arithmetic (no --fixed-step) is taken by no pin, replay, trace, picture
    // or speed run, and by four launches of tools/check.sh validation that look at nothing it computes, so this spelling and
    // LegacyFrameDelta's agreement with the function are what hold it.
    const auto countOf = [](const std::string& haystack, const std::string& needle) {
        size_t count = 0;
        for (size_t at = haystack.find(needle); at != std::string::npos; at = haystack.find(needle, at + 1)) ++count;
        return count;
    };
    has(run, "ComputeFrameDelta(currentTime, lastTime, m_options.fixedDelta); lastTime = currentTime;",
        "the frame's delta is ComputeFrameDelta of the later reading, the earlier one and the authored step, and the earlier reading is replaced at once (M27, M28)");
    has(run, "const FrameDelta frameDelta = ComputeFrameDelta(", "the answer is kept whole, one value");
    has(run, "const float rawDelta = frameDelta.rawDelta;", "the raw delta is the answer's");
    has(run, "const float deltaTime = frameDelta.deltaTime;", "a --fixed-step run is fed the step; a free-running one the clamped raw delta: the answer's");
    has(run, "const double clampedAway = frameDelta.clampedAway;", "the time the clamp threw away, in seconds, and 0 under --fixed-step: the answer's (M23's clampedAway handed as 0)");
    has(run, "perfSample.frameSeconds = rawDelta;", "the perf sample reads the one rawDelta, unclamped: the readout must say what the player saw");
    has(run, "m_limiter.WorkSeconds(rawDelta)", "the limiter's work seconds read the one rawDelta");
    CHECK_MSG(countOf(run, "ComputeFrameDelta(") == 1 && countOf(run, "lastTime = currentTime;") == 1,
              "one call and one replacement of the earlier reading in Run");
    CHECK_MSG(run.find("currentTime - lastTime") == std::string::npos && run.find("std::clamp(") == std::string::npos &&
                  run.find("kMaxFrameDelta") == std::string::npos && countOf(run, "frameDelta.") == 3,
              "and none of the arithmetic is left in Run: no subtraction of the two readings, no clamp, and the answer read only for its three fields");
    {
        const size_t call = run.find("ComputeFrameDelta(");
        const size_t sample = run.find(squeezed("perfSample.frameSeconds = rawDelta;"));
        const size_t limiter = run.find(squeezed("m_limiter.WorkSeconds(rawDelta)"));
        const size_t poll = run.find(squeezed("InputPolling::Poll(*m_window);"));
        CHECK_MSG(call != std::string::npos && call < sample && sample < limiter && limiter < poll,
                  "the delta is taken first in the iteration, then read by the perf sample, then by the limiter, before the devices are polled");
    }

    // The input discard: the ORIGINAL expression of lines 2041-2044 (M26: without the dial's pause).
    has(run, "if (!(m_playMode.ShouldSimulate() || stepping) || TimeTravelDebugger::IsRewinding() || timeControl.DiscardsQueuedInput()) { Input::DiscardPendingTickInput(); }",
        "the discard expression: nothing is going to consume this frame's input edges (editor pause, a scrub, the game's pause)");
    has(run, "const bool stepping = m_playMode.ConsumeSingleStep();", "stepping is the editor's Step, read once, before the discard (M24)");
    has(run, "bool framePaused = false;", "the paused flag is false for a frame whose simulate block did not run");

    // The pacer's call and the values it is handed (moved into Simulate by C3).
    has(run, "m_pacer.BeginFrame(timeControl, deltaTime, gameTick, clampedAway, stepping);",
        "the pacer is handed the frame's delta, the tick, what the clamp threw away and whether the editor stepped (M23, M24)");
    has(run, "framePaused = m_pacer.FramePaused();", "the dial's pause as the frame's pacing saw it");
    has(run, "if (!m_recordingSession.Step(m_registry, clock.tick)) break;", "a replay out of ticks leaves the loop here, after the two latches and before the pacer's BeginTick");
    has(run, "if (m_sceneManager.HasPending()) break;", "a load asked for by a tick ends the frame's ticks");
    has(run, "TickPacer::ReplayIsStalled(m_pacer.StalledFrames(), m_options.maxFrames > 0, clock.tick, m_recordingSession.ReplayTickCount())",
        "the stall guard's 'nobody is watching' is --frames");

    // The click discard after the UI: the live play state AND the state the frame began with.
    has(run, "if (!m_playMode.ShouldSimulate() || framePaused || timeControl.DiscardsQueuedInput()) { UIInput::DiscardPendingClicks(m_registry); }",
        "clicks nothing will consume are dropped, by the live ShouldSimulate() and the state the frame BEGAN with (M25)");
    has(run, "m_registry.ctx().insert_or_assign<ContactTracker*>(&m_contactTracker);", "the tracker is republished after a load");
}

// The markers of the frame's phases, in the order Run calls them, and what each is. A marker is the first occurrence AFTER the
// previous one, so a marker moved above its predecessor is not found where it is expected.
struct Phase { const char* marker; const char* name; };

const std::vector<Phase>& oldRunPhases() {
    static const std::vector<Phase> phases = {
        {"InputPolling::Poll(*m_window);", "poll the devices once"},
        {"const bool stepping = m_playMode.ConsumeSingleStep();", "stepping"},
        {"Input::DiscardPendingTickInput();", "input discard"},
        {"m_layers.SyncScene(m_registry);", "SyncScene"},
        {"bool framePaused = false;", "framePaused cleared"},
        {"m_pacer.BeginFrame(", "pacer BeginFrame"},
        {"m_frameContacts.clear();", "frame contacts cleared"},
        {"while (m_pacer.NextTick()) {", "the tick loop"},
        {"m_contacts.clear();", "tick: contacts-clear"},
        {"InterpolationSystem::BeginTick(m_registry);", "tick: interp-begin"},
        {"Input::BeginTickInput();", "tick: input latch"},
        {"UIInput::BeginTickClicks(m_registry);", "tick: click latch"},
        {"if (!m_recordingSession.Step(m_registry, clock.tick)) break;", "tick: input-phase (RecordingSession::Step)"},
        {"m_pacer.BeginTick();", "tick: pacer BeginTick (plan)"},
        {"EventQueue::BeginTick(m_registry, tickPlan.held);", "tick: events-begin"},
        {"PhysicsSystem::Update(m_registry, physicsStep, &m_stepContacts);", "tick: physics"},
        {"++clock.tick;", "tick: clock"},
        {"SpriteAnimationSystem::Update(m_registry, gameTick);", "tick: sprites"},
        {"m_layers.FixedUpdate(m_registry, gameTick);", "tick: layers"},
        {"m_frameContacts.insert(", "tick: contacts-fold"},
        {"m_debugContacts.OnTick(m_contacts);", "tick: debug-contacts"},
        {"m_contactTracker.Update(m_contacts);", "tick: tracker"},
        {"ScriptEngine::Update(m_registry, gameTick);", "tick: scripts"},
        {"ScriptEngine::ApplyPendingCommands(m_registry);", "tick: commands"},
        {"EventQueue::EndTick(m_registry);", "tick: events-end"},
        {"InterpolationSystem::EndTick(m_registry);", "tick: interp-end"},
        {"Input::EndReplayedTick();", "tick: input-end"},
        {"m_pacer.EndTick();", "tick: pace"},
        {"if (m_sceneManager.HasPending()) break;", "tick: load-break"},
        {"m_pacer.EndFrame();", "pacer EndFrame"},
        {"TickPacer::ReplayIsStalled(", "stall guard"},
        {"InterpolationSystem::Apply(m_registry, clock.alpha);", "Apply"},
        {"AudioSystem::Update(", "audio"},
        {"AnimationSystem::Advance(", "animation"},
        {"ParticleSystem::Update(", "particles"},
        {"m_layers.Update(m_registry, deltaTime);", "layers OnUpdate"},
        {"TransformSystem::UpdateWorldTransforms(m_registry);", "transform pass 1"},
        {"m_editorLayer->BuildUI(", "BuildUI"},
        {"applyPendingSceneLoad();", "apply a pending scene load"},
        {"m_contactTracker.Clear();", "edit-mode clear"},
        {"UIInput::DiscardPendingClicks(m_registry);", "click discard"},
        {"insert_or_assign<ContactTracker*>(&m_contactTracker);", "tracker republish"},
        {"ImGui::Render();", "ImGui::Render"},
        {"TransformSystem::UpdateWorldTransforms(m_registry);", "transform pass 2"},
    };
    return phases;
}

void testRunCallsThePhasesInOneOrder() {
    // SOURCE TEXT. The order of the frame's phase calls in SupersonicApp::Run, as the old text has them (the twenty named steps of
    // the tick, and the frame's around it). Written in C0 against Run alone; C4 adds RunFrame, extracts the ordered phase calls of
    // both and requires them equal modulo the omissions the contract lists. A marker found only BEFORE its predecessor, or not at
    // all, is a statement that moved: the catcher, by spelling and order and not by meaning, of M14 (SyncScene moved), M15
    // (Interpolate after the layers), M16 and M17 (a transform pass dropped or moved) and M18 (an extra pass before the ticks), which
    // every pin is blind to.
    const std::string source = readFile("src/core/SupersonicApp.cpp");
    CHECK_MSG(!source.empty(), "src/core/SupersonicApp.cpp is read");
    if (source.empty()) return;
    const std::string run = withoutComments(textOfRun(source));
    CHECK_MSG(!run.empty(), "SupersonicApp::Run is found");

    // Only the part of Run after the polling: the prologue has its own `m_contactTracker.Clear()`-shaped lines elsewhere.
    size_t at = run.find(squeezed("InputPolling::Poll(*m_window);"));
    CHECK_MSG(at != std::string::npos, "the frame's poll is found");
    if (at == std::string::npos) return;

    std::string found;
    bool inOrder = true;
    const char* previous = "the poll";
    for (const Phase& phase : oldRunPhases()) {
        const size_t next = run.find(squeezed(phase.marker), at);
        if (next == std::string::npos) {
            inOrder = false;
            // A marker not found AFTER its predecessor is either gone or moved above it - or its predecessor moved below it, which
            // is the likelier reading when many follow: the first line of this kind names the statement to look at.
            found += std::string("  NOT FOUND AFTER '") + previous + "' (gone, moved above it, or '" + previous + "' moved below it): " +
                     phase.name + "   [" + phase.marker + "]\n";
            continue;
        }
        found += std::string("  ") + phase.name + "\n";
        at = next + 1;
        previous = phase.name;
    }
    CHECK_MSG(inOrder, "the phases of Run, in the order they must be found:\n" + found);

    // The pass count: two transform passes in Run, never a third (M18's "helpful refresh" is a call that is not a marker).
    size_t passes = 0;
    for (size_t pos = run.find("TransformSystem::UpdateWorldTransforms("); pos != std::string::npos;
         pos = run.find("TransformSystem::UpdateWorldTransforms(", pos + 1)) ++passes;
    CHECK_EQ(static_cast<int>(passes), 2);
    size_t applies = 0;
    for (size_t pos = run.find("InterpolationSystem::Apply("); pos != std::string::npos; pos = run.find("InterpolationSystem::Apply(", pos + 1)) ++applies;
    CHECK_EQ(static_cast<int>(applies), 1);
}

} // namespace

static void runTests() {
    testTheParentedFixtureContainsWhatItClaims();
    testTheHullFixtureContainsWhatItClaims();
    testLegacyFrameDeltaIsTheOldArithmetic();
    testFrameTimingIsTheOldArithmeticBitForBit();
    testFrameTimingAnswersTheCornersTheOldArithmeticDid();
    testLegacyFrameReproducesMainScenesFourCheckpoints();
    testLegacyFrameReproducesTheParentedWorldAtTwoCadences();
    testLegacyFrameReproducesTheInterpolatedWorlds();
    testTheRefreshingControlDiffersOnTheParentedWorldAndAgreesOnMainScene();
    testLegacyFrameReplaysWhatItRecordedAndCatchesACorruptedCheckpoint();
    testLegacyFrameLoadsASceneWhereTheOldFrameDid();
    testLegacyFrameStopsAReplayThatAPauseHasStalled();
    testLegacyFrameIsRepeatableInOneProcess();
    testRunHandsThePhasesWhatTheyAreMeantToGet();
    testRunCallsThePhasesInOneOrder();
}

TEST_MAIN("test_simdriver", 40)
