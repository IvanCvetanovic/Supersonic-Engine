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
//      need the plugin and are run by the corpus, not here. Their catchers were to be the driver's agreement with this oracle at C3
//      (which reads the old text where they disagree) and the corpus; a disagreement is read against the old text, never
//      resolved by editing the oracle. THAT PROMISE WAS FALSE OF TWO OF THEM, and C3's review showed it with mutants: no scene opts in
//      to sorted contact exits and no world of the oracle's holds the world while a pair touches, so neither the agreement nor the
//      corpus could see the tracker's switch or its held-tick branch go wrong (X53 to X55). They are held by driver-only cases
//      (testTheScenesChoiceOfExitOrderReachesTheTrackerEveryTick, testAHeldTickTellsTheTrackerNothingStartedAndNothingStopped) and by a
//      comparison world that opts in, whose `exits` column says which order the tracker was left in.
//   3. The fixtures' own claims (tests/smoke/driver_parented.scene, driver_hull.scene): the corpus is only as good as the
//      worlds in it.
//   4. SOURCE-TEXT cases that pin the expressions Run hands the phases and the order of its phase calls, as the text spells them
//      at the commit under test (the old text until a stage moves a statement, then the text it moved them to: the tick's own
//      twenty steps, as twenty-six markers with the frame's own, are read in SimulationDriver.cpp since C3). They check
//      spelling and order, not meaning, and are edited by every commit that moves a statement (precedent:
//      tests/test_debugdraw.cpp's feeds-the-held-list case). They are the named catchers of the mutants no corpus line reaches.
//   5. From C2 on, the driver-side cases of the pieces the app now calls: ComputeFrameDelta (core/FrameTiming.hpp), the frame's
//      delta arithmetic as a pure function, held bit for bit to LegacyFrameDelta over 10,000 generated frames; and, from C3, the
//      tick itself: SimulationDriver::Simulate (core/SimulationDriver.hpp) is held to LegacyFrame world by world (everything
//      observable compared, the recording byte for byte), reproduces the six pins the real app recorded, and has one case for each
//      thing only a driver can show (the section "THE DRIVER (C3)" below says which). From C4 the other phases of the frame that need no
//      window (PreSimulate, Interpolate, UpdateLayers, ResolveWorldTransforms, ApplyPendingSceneLoad, CloseFrameInput) are the driver's
//      too, each lifted out of Run at the statement where it stood; the suite's `appFrame` is Run's wiring around them, one call per
//      phase, for the worlds that need an editor operand (a Step, a Pause, edit mode, a Stop between the tick and the click discard),
//      and the section "THE FRAME'S OTHER PHASES (C4)" has one case each. The driver's own composite, RunFrame, is held to the same transcription in every
//      world whose frames have the operands it fixes, and a source-text case requires Run's phase calls and its own equal. The corpus and the
//      source-text cases are what hold Run's own.
//   6. From C5 the constructor's startup is shared code: SimulationDriver::PublishContext, LoadStartupWorld (core/StartupWorld.hpp) and ScriptPluginPath, moved out
//      of the app word for word. Every equal-run world below STARTS through the first two (startDriverWorld) and is held to the oracle's hand-written start
//      (Scenario::start, untouched), the section "THE SHARED STARTUP (C5)" has what only they can show (what LoadStartupWorld returns, what it logs, the
//      order of Attach and the load as a hash), and a source-text case holds the constructor's order of calls, which no unit can construct.
//
// Read from the repository root: the scenes and src/core/SupersonicApp.cpp resolve against it.

#include "TestHarness.hpp"

#include "trace/Extras.hpp"
#include "trace/TraceLayer.hpp"

#include "core/Application.hpp"
#include "core/Assert.hpp"
#include "core/AssetPrefetch.hpp"
#include "core/AssetRefs.hpp"
#include "core/AssetWatcher.hpp"
#include "core/Components.hpp"
#include "core/ContactTracker.hpp"
#include "core/ConvexHullCache.hpp"
#include "core/DebugDraw.hpp"
#include "core/EcsUtils.hpp"
#include "core/CameraFollow.hpp"
#include "core/EntityIds.hpp"
#include "core/EventQueue.hpp"
#include "core/FrameTiming.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/AnimationSystem.hpp"
#include "core/GpuTimings.hpp"
#include "core/HeadlessRun.hpp"
#include "core/JobSystem.hpp"
#include "core/RenderSystem.hpp"
#include "core/SimulationHost.hpp"
#include "core/Input.hpp"
#include "core/InputRecording.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/LayerStack.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/MovingPlatformSystem.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/Log.hpp"
#include "core/PlayMode.hpp"
#include "core/RecordingSession.hpp"
#include "core/SceneManager.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimCounts.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptPluginApi.h"
#include "core/ScriptPluginPath.hpp"
#include "core/ScriptRegistry.hpp"
#include "core/SimulationDriver.hpp"
#include "core/SimulationClock.hpp"
#include "core/AnimationEvents.hpp"
#include "core/AnimationFeedback.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/SpriteAnimationSystem.hpp"
#include "core/SpriteEvents.hpp"
#include "core/StartupWorld.hpp"
#include "core/StateHash.hpp"
#include "core/TickPacer.hpp"
#include "core/TimeControl.hpp"
#include "core/TimeTravelDebugger.hpp"
#include "core/TransformSystem.hpp"
#include "core/Easing.hpp"
#include "core/TweenSystem.hpp"
#include "core/UIInput.hpp"
#include "core/ViewportInfo.hpp"
#include "core/WindowControl.hpp"
#include "core/WorldShapes.hpp"
#include "core/RenderScaleControl.hpp"
#include "core/ScreenOverlay.hpp"
#include "platform/ExecutablePath.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <new>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace Supersonic {
// Named here, never defined or used as a value: the host publishes none of the renderer's registries, and the case that says so asks the context for
// the pointer types by name.
class MeshRegistry;
class TextureRegistry;
class UIImageStore;
} // namespace Supersonic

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

// =============================================================================================================================
// THE DRIVER (C3): SimulationDriver::Simulate held to the frozen transcription, and the cases of what only a driver can show
//
// From C3 the tick is `SimulationDriver::Simulate` (core/SimulationDriver.hpp), the old block moved out of SupersonicApp::Run, and from C4
// the frame's other phases that need no window are the driver's too. What a world with an editor operand needs is a frame with the
// editor's gates around the phases, which only Run has: `appFrame` below is Run's text around the phases, one call per phase, in Run's order.
// It is a copy of Run's wiring and says so; what holds Run's REAL wiring is the corpus (the traces of the unmodified app) and the
// source-text cases, which read Run.
//
// What the cases below hold:
//   - THE DRIVER EQUALS THE FROZEN LegacyFrame, world by world: the same registry, the same layers, the same input, once
//     through the transcription and once through the driver, and every observable compared: the trace layer's T and F lines (the
//     hash, the tick length handed to a layer, the world-matrix cache the tick's physics read, the tracker's events, the events
//     delivered, the dial, alpha, the dropped seconds, the held ticks, the drawn pose), a clock probe's own columns, the owners'
//     state after every frame (the frame's contacts, the debug view's held list, the pacer's alpha, accumulator, dropped and
//     stalled counts, the paused flag, the input latches, the quit latch), the recording the run wrote byte for byte, and the
//     verdicts a replay reached. A disagreement is a finding about the driver or about the transcription, read against the OLD
//     text of Run; it is never an edit of the oracle.
//   - the driver alone reproduces what the REAL app recorded (the corpus pins K1, K9, K10, K11a, K11b, K12);
//   - what a driver is for, one case each: the tick's steps in the app's order, the latches that hand an edge to one tick, a
//     scene replaced before the first tick, the tracker seeing one tick's contacts however the frame ran, a replay that runs out
//     abandoning the tick, a scene load ending the frame's ticks, the tick length read once a frame, the stale parent matrix
//     (H1), the not-paused default, the stall guard, the sinks fed every tick, and nothing read before it is written.
// =============================================================================================================================

namespace fs = std::filesystem;

fs::path scratchDirectory() {
    const fs::path directory = fs::temp_directory_path() / "supersonic_simdriver_test";
    std::error_code ec;
    fs::create_directories(directory, ec);
    return directory;
}

std::string readTextFile(const fs::path& path) { return readFile(path.string()); }

// The clock's tick, or 0 for a world with no clock yet (the driver creates it on its first frame, so a driver that did nothing leaves
// none, and a case must FAIL on that rather than dereference it).
uint64_t clockTick(const entt::registry& registry) {
    const auto* clock = registry.ctx().find<SimulationClock>();
    return clock != nullptr ? clock->tick : 0;
}


// The devices at rest, with nothing bound and nothing latched. Every run begins and ends here: the input snapshot, the latches and
// the quit latch are the process's, and a case that leaves one set starts the next one in a different world.
void restInput() {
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

// A live key and the pointer, as one polled frame hands them to Input::Update.
void pressAndMove(bool pressed, float mouseX) {
    RawInputState state{};
    state.keys[Key::Space] = pressed;
    state.mousePosition = glm::vec2(mouseX, 40.0f);
    Input::Update(state);
}

// The scene's switch for the order of the tracker's Exit events, set the way the scene file's "SortedContactExits" key sets it: in the
// registry's context, which the tick reads at its top.
void setSortedExits(entt::registry& registry, bool on) {
    PhysicsSettings& settings =
        registry.ctx().contains<PhysicsSettings>() ? registry.ctx().get<PhysicsSettings>() : registry.ctx().emplace<PhysicsSettings>();
    settings.sortedContactExits = on;
}

// What SupersonicApp owns for the driver to borrow, in the app's order, and the driver LAST (so it is destroyed first). The
// recording session and the driver sit in storage the world owns, so that a case can fill that storage with a pattern before they
// are constructed (nothing may be read before it is written).
struct DriverWorld {
    entt::registry registry;
    LayerStack layers;
    TickPacer pacer;
    ContactTracker contactTracker;
    SceneManager sceneManager;
    PlayMode playMode;
    int perfTicks{0};
    bool shouldSimulate{true};
    bool editing{false};
    int sceneLoadedHookCalls{0};
    SerializationResult lastHookResult{};
    // What a case wants run at the moment the scene-loaded hook is called (the editor's OnSceneLoaded stands there in the app): the
    // hook reads it when it is CALLED, so a case may install it after the driver was built, as the app's lambda reads m_editorLayer.
    std::function<void(const SerializationResult&)> atTheHook;
    std::string error;

    alignas(RecordingSession) unsigned char sessionStorage[sizeof(RecordingSession)];
    RecordingSession* session{nullptr};
    alignas(SimulationDriver) unsigned char driverStorage[sizeof(SimulationDriver)];
    SimulationDriver* driver{nullptr};

    explicit DriverWorld(int fill = -1) {
        if (fill >= 0) {
            std::memset(sessionStorage, fill, sizeof(sessionStorage));
            std::memset(driverStorage, fill, sizeof(driverStorage));
        }
        // DEFAULT-initialised, not value-initialised: `new (p) T()` of a type with no user-provided constructor would zero the
        // storage first and hide a member that has no initialiser of its own.
        session = new (sessionStorage) RecordingSession;
        // The editor layer's OnSceneLoaded is counted, as the transcription counts it: a lambda that uses what it captures (this), the way
        // the app's does (Clang's -Wunused-lambda-capture) and that reads the member it stands for AT CALL TIME.
        driver = new (driverStorage) SimulationDriver(
            SimulationDriver::Parts{registry, layers, pacer, contactTracker, sceneManager, *session},
            [this](const SerializationResult& result) {
                ++sceneLoadedHookCalls;
                lastHookResult = result;
                if (atTheHook) atTheHook(result);
            });
    }
    ~DriverWorld() {
        driver->~SimulationDriver();
        session->~RecordingSession();
    }
    DriverWorld(const DriverWorld&) = delete;
    DriverWorld& operator=(const DriverWorld&) = delete;
};

// A packaged game's start, as the app's constructor does it and as Scenario::start transcribes it for the oracle: the registry's ids, the two
// context pointers the layers read, the scene, Play, and then the recording session (SetUp is the last thing the app's constructor does).
// Since C5 the middle of it is the app's own code: SimulationDriver::PublishContext and LoadStartupWorld, which the constructor calls, so
// every equal-run world below starts the way the app starts and is held to the oracle's hand-written start (Scenario::start, which is
// untouched). A load that failed or a Play that failed is what the caller sees, and the app's carrying on past either is not this suite's.
bool startDriverWorld(DriverWorld& w, const std::string& scene, const RecordingSession::Paths& paths) {
    ScriptEngine::RegisterBuiltInScripts();
    EntityIds::Attach(w.registry);
    w.driver->PublishContext();
    const StartupWorldResult startup = LoadStartupWorld(w.registry, w.sceneManager, w.playMode, scene, true);
    if (!startup.attempted) {
        w.error = "the startup world was not attempted";
        return false;
    }
    if (!startup.loaded.ok) {
        w.error = startup.loaded.message;
        return false;
    }
    if (!startup.started.ok) {
        w.error = startup.started.message;
        return false;
    }
    if (!w.session->SetUp(w.registry, paths, scene)) {
        w.error = "the replay file did not load";
        return false;
    }
    return true;
}

// RUN'S FRAME AS THE APP SPELLS IT, with the editor's operands: since C4 one call of the driver per phase, in Run's order. The two gates
// (`ShouldSimulate() || stepping`, then not rewinding) and the edit-mode clears are the app's and stay Run's, so a world that needs an
// editor operand (a Step, a Pause, edit mode, a Stop between the tick and the click discard) can only be run through this copy of Run's
// text around the phases; what holds Run's own is the corpus and the source-text cases. A world with none of those operands is run
// through RunFrame as well (the driver's own composite, `runFrame` below), and held to the same transcription.
void appFrame(DriverWorld& w, const legacy::FrameIn& in) {
    entt::registry& registry = w.registry;
    TimeControl& timeControl = TimeControl::Get(registry);

    w.driver->PreSimulate(!(w.shouldSimulate || in.stepping) || TimeTravelDebugger::IsRewinding() || timeControl.DiscardsQueuedInput());

    if (w.shouldSimulate || in.stepping) {
    if (!TimeTravelDebugger::IsRewinding()) {
        w.driver->Simulate({in.deltaTime, in.clampedAway, in.stepping, in.nobodyWatching});
        w.perfTicks = w.pacer.Ticks();
        w.driver->Interpolate();
        w.driver->UpdateLayers(in.deltaTime);
    }
    }

    w.driver->ResolveWorldTransforms();

    w.driver->ApplyPendingSceneLoad();

    if (w.editing) {
        w.contactTracker.Clear();
        w.driver->ClearContactViews();
    }

    w.driver->CloseFrameInput(w.shouldSimulate);

    w.driver->ResolveWorldTransforms();
}

// THE DRIVER'S OWN FRAME (C4): the one definition of the frame minus presentation. The editor's operands are fixed to what a headless run has
// (playing, not stepping, nothing thrown away by a clamp, nobody watching), so a world that varies one of them cannot go through it, and the
// frame's perf sample is the app's, so the suite reads the pacer's tick count where the app would have stored `m_perfTicks`.
void runFrame(DriverWorld& w, const legacy::FrameIn& in) {
    w.driver->RunFrame(in.deltaTime);
    w.perfTicks = w.pacer.Ticks();
}

// A frame of a driver world, one way or the other: the suite's copy of Run's wiring, or the driver's own composite.
using FrameFn = void (*)(DriverWorld&, const legacy::FrameIn&);

// ---- one run, observed the same way through either program -----------------------------------------------------------------

struct Ran {
    bool started{false};
    std::string trace;                  // the layers' own lines: H, S, T, F (the frozen TraceLayer) and K (a clock probe)
    std::vector<std::string> frames;    // what each frame left in the owners
    std::string end;                    // the verdicts and the final state
    std::string file;                   // the recording the run wrote, byte for byte, when it recorded
};

// The one question the owners' state is asked after every frame: both programs answer it the same way.
std::string contactsText(entt::registry& registry, const std::vector<PhysicsSystem::Contact>& list) {
    Trace::Digest digest;
    for (const PhysicsSystem::Contact& contact : list) {
        digest.U64(registry.valid(contact.a) ? Trace::IdentityOf(registry, contact.a) : 0);
        digest.U64(registry.valid(contact.b) ? Trace::IdentityOf(registry, contact.b) : 0);
        for (int axis = 0; axis < 3; ++axis) digest.Float(contact.normal[axis]);
        digest.Float(contact.penetration);
        digest.U32(contact.isTrigger ? 1u : 0u);
    }
    return std::to_string(list.size()) + "/" + Trace::Hex16(digest.Value());
}

// Which order the tracker puts its Exit events in, as the tick that ended the frame left it: the scene's switch (PhysicsSettings::
// sortedContactExits) is applied to the tracker at the top of every tick that feeds it, so a driver that never applied it, or applied
// it once, leaves the other value here.
std::string exitOrderText(entt::registry& registry) {
    const auto* tracker = registry.ctx().find<ContactTracker*>();
    if (tracker == nullptr || *tracker == nullptr) return "none";
    return (*tracker)->SortedExits() ? "sorted" : "set-order";
}

std::string inputText() {
    const glm::vec2 delta = Input::TickMouseDelta();
    return std::string(Input::TickWasPressed("Fire") ? "1" : "0") + (Input::TickWasReleased("Fire") ? "1" : "0") + ":" +
           Trace::Hex8(Trace::FloatBits(delta.x)) + ":" + Trace::Hex8(Trace::FloatBits(delta.y)) + ":" +
           Trace::Hex8(Trace::FloatBits(Input::TickScroll())) + ":" + (Input::ReplayingTick() ? "1" : "0");
}

// How many buttons have a click waiting for a tick: what the frame's last statement of input (the click discard) decides.
size_t pendingClicksOf(entt::registry& registry) {
    size_t pending = 0;
    for (const entt::entity entity : registry.view<UIButtonComponent>()) pending += registry.get<UIButtonComponent>(entity).clickPending ? 1 : 0;
    return pending;
}

std::string describeFrame(int frame, entt::registry& registry, const TickPacer& pacer, int perfTicks, bool framePaused,
                          const std::vector<PhysicsSystem::Contact>& frameContacts,
                          const std::vector<PhysicsSystem::Contact>& held) {
    const auto* clock = registry.ctx().find<SimulationClock>();
    std::string text = "frame " + std::to_string(frame);
    if (clock != nullptr) {
        text += " clock tick=" + std::to_string(clock->tick) + " held=" + std::to_string(clock->heldTicks) +
                " dropped=" + Trace::Hex16(Trace::DoubleBits(clock->droppedSeconds)) +
                " alpha=" + Trace::Hex8(Trace::FloatBits(clock->alpha)) +
                " fixed=" + Trace::Hex8(Trace::FloatBits(clock->fixedDelta));
    }
    text += " | pacer ticks=" + std::to_string(pacer.Ticks()) + " alpha=" + Trace::Hex8(Trace::FloatBits(pacer.Alpha())) +
            " dropped=" + Trace::Hex16(Trace::DoubleBits(pacer.Dropped())) +
            " clampDropped=" + Trace::Hex16(Trace::DoubleBits(pacer.ClampDropped())) +
            " owed=" + Trace::Hex8(Trace::FloatBits(pacer.Accumulator())) + " stalledFrames=" + std::to_string(pacer.StalledFrames()) +
            " budgetCut=" + (pacer.BudgetCut() ? "1" : "0") + " paused=" + (framePaused ? "1" : "0") +
            " | perfTicks=" + std::to_string(perfTicks) + " | frameContacts " + contactsText(registry, frameContacts) +
            " | held " + contactsText(registry, held) + " | tracker " + Trace::Contacts(registry) + " exits " + exitOrderText(registry) + " | input " + inputText() +
            " | clicks " + std::to_string(pendingClicksOf(registry)) + " | quit " + (Application::QuitRequested() ? "1" : "0");
    Application::ClearQuitRequest();
    return text;
}

std::string endText(entt::registry& registry, bool diverged, uint64_t divergedAt, bool stalled, uint64_t stalledAt, int hookCalls) {
    const auto* clock = registry.ctx().find<SimulationClock>();
    return "diverged=" + std::string(diverged ? "1" : "0") + "@" + std::to_string(divergedAt) + " stalled=" + (stalled ? "1" : "0") + "@" +
           std::to_string(stalledAt) + " hook=" + std::to_string(hookCalls) + " tick=" + std::to_string(clock != nullptr ? clock->tick : 0) +
           " hash=" + Trace::Hex16(StateHash::Compute(registry));
}

struct Rig {
    virtual ~Rig() = default;
    virtual entt::registry& registry() = 0;
    virtual void push(std::unique_ptr<EngineLayer> layer) = 0;
    virtual bool start(const std::string& scene, const std::string& recordPath, const std::string& replayPath, std::string& error) = 0;
    virtual void setShouldSimulate(bool on) = 0;
    virtual void setEditing(bool on) = 0;
    virtual void frame(const legacy::FrameIn& in) = 0;
    virtual std::string frameState(int frame) = 0;
    virtual void finish(const std::string& recordPath, Ran& ran) = 0;
};

// THE ORACLE: the frozen transcription, over the rig of C0's own checks.
struct LegacyRig final : Rig {
    Scenario s;
    bool framePaused{false};

    entt::registry& registry() override { return s.world.registry; }
    void push(std::unique_ptr<EngineLayer> layer) override { s.push(std::move(layer)); }
    bool start(const std::string& scene, const std::string& recordPath, const std::string& replayPath, std::string& error) override {
        if (!s.start(scene, !recordPath.empty())) {
            error = s.error;
            return false;
        }
        if (!replayPath.empty()) {
            InputRecording loaded = InputRecording::Load(replayPath);
            if (!loaded.ok) {
                error = loaded.error;
                return false;
            }
            s.world.m_replay = std::make_unique<InputRecording>(std::move(loaded));
        }
        return true;
    }
    void setShouldSimulate(bool on) override { s.world.shouldSimulate = on; }
    void setEditing(bool on) override { s.world.editing = on; }
    void frame(const legacy::FrameIn& in) override {
        // The transcription keeps its paused flag in a local; whether its block ran is the gate's own answer.
        const bool blockRan = (s.world.shouldSimulate || in.stepping) && !TimeTravelDebugger::IsRewinding();
        legacy::LegacyFrame(s.world, in);
        framePaused = blockRan ? s.world.m_pacer.FramePaused() : false;
    }
    std::string frameState(int frame) override {
        return describeFrame(frame, s.world.registry, s.world.m_pacer, s.world.m_perfTicks, framePaused, s.world.m_frameContacts,
                             s.world.m_debugContacts.Held());
    }
    void finish(const std::string&, Ran& ran) override {
        legacy::finishRecording(s.world);
        if (s.world.m_recording) ran.file = InputRecording::Write(*s.world.m_recording);
        ran.end = endText(s.world.registry, s.world.m_replayDiverged, s.world.m_replayDivergedAtTick, s.world.m_replayStalled,
                          s.world.m_replayStalledAtTick, s.world.sceneLoadedHookCalls);
    }
};

// THE DRIVER, in the frame Run has around it.
struct DriverRig final : Rig {
    DriverWorld w;
    // Which of the driver's two frames this rig runs: the suite's copy of Run's wiring (appFrame) or the driver's own composite (RunFrame).
    bool viaRunFrame{false};
    // What the plan says about the run, so the rig can tell whether RunFrame could take every frame of it: live input staged between frames is
    // overwritten by the snapshot RunFrame feeds. (A replay with somebody watching is stall-guarded differently, since RunFrame says nobody is: its
    // world is compared with the oracle run with nobody watching, below.)
    bool planStagesLiveInput{false};
    size_t framesRunFrameCannotTake{0};

    entt::registry& registry() override { return w.registry; }
    void push(std::unique_ptr<EngineLayer> layer) override { w.layers.Push(std::move(layer), w.registry); }
    bool start(const std::string& scene, const std::string& recordPath, const std::string& replayPath, std::string& error) override {
        if (!startDriverWorld(w, scene, {replayPath, recordPath})) {
            error = w.error;
            return false;
        }
        return true;
    }
    void setShouldSimulate(bool on) override { w.shouldSimulate = on; }
    void setEditing(bool on) override { w.editing = on; }
    void frame(const legacy::FrameIn& in) override {
        const bool runFrameTakesIt = !in.stepping && in.clampedAway == 0.0 && w.shouldSimulate && !w.editing && !planStagesLiveInput;
        framesRunFrameCannotTake += runFrameTakesIt ? 0 : 1;
        if (viaRunFrame) {
            runFrame(w, in);
        } else {
            appFrame(w, in);
        }
    }
    std::string frameState(int frame) override {
        return describeFrame(frame, w.registry, w.pacer, w.perfTicks, w.driver->FramePaused(), w.driver->FrameContacts(),
                             w.driver->DebugContacts().Held());
    }
    void finish(const std::string& recordPath, Ran& ran) override {
        std::ostringstream said;
        w.session->Finish(w.registry, recordPath, said);
        if (w.session->Recording()) ran.file = readTextFile(recordPath);
        // The tick a stall stopped at is in the verdict line, which is where the session says it.
        uint64_t stalledAt = 0;
        const std::string text = said.str();
        const std::string marker = "Replay stalled at tick ";
        if (const size_t at = text.find(marker); at != std::string::npos) stalledAt = std::strtoull(text.c_str() + at + marker.size(), nullptr, 10);
        ran.end = endText(w.registry, w.session->Diverged(), w.session->DivergedAtTick(), w.session->Stalled(), stalledAt,
                          w.sceneLoadedHookCalls);
    }
};

// A layer that writes the clock's own fields and the dial's published ones after every tick's physics, into the same stream the
// trace layer writes (its columns are the trace's; these are the ones the trace does not carry).
struct ClockProbe final : EngineLayer {
    std::ostream* out;
    explicit ClockProbe(std::ostream* stream) : out(stream) {}
    const char* Name() const override { return "ClockProbe"; }
    void OnFixedUpdate(entt::registry& registry, float fixedDelta) override {
        const auto* clock = registry.ctx().find<SimulationClock>();
        const TimeControl* dial = TimeControl::Find(registry);
        if (clock == nullptr || dial == nullptr) return;
        *out << "K " << clock->tick << " " << clock->heldTicks << " " << Trace::Hex16(Trace::DoubleBits(clock->droppedSeconds)) << " "
             << Trace::Hex8(Trace::FloatBits(clock->alpha)) << " " << Trace::Hex8(Trace::FloatBits(fixedDelta)) << " "
             << Trace::Hex8(Trace::FloatBits(clock->fixedDelta)) << " " << Trace::Hex8(Trace::FloatBits(dial->unscaledDelta)) << " "
             << Trace::Hex8(Trace::FloatBits(dial->effectiveScale)) << " " << Trace::Hex16(Trace::DoubleBits(dial->unscaledSeconds)) << " "
             << dial->refusedRequests << " " << dial->holdTicksRemaining << " " << Trace::Hex8(Trace::FloatBits(dial->hitStopRemaining))
             << '\n';
    }
};

// A layer that asks the dial for things from inside a tick, at the tick the clock then reads (the clock is already advanced when
// a layer runs, so tick 1 is the first tick of the run).
struct AskFromTick final : EngineLayer {
    std::vector<std::pair<uint64_t, std::function<void(TimeControl&)>>> asks;
    const char* Name() const override { return "AskFromTick"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const auto* clock = registry.ctx().find<SimulationClock>();
        if (clock == nullptr) return;
        for (auto& [tick, ask] : asks) {
            if (tick == clock->tick) ask(TimeControl::Get(registry));
        }
    }
};

// A layer that pauses the game from OnUpdate once the clock reaches a tick: per-frame code, which the dial accepts.
struct PauseFromUpdate final : EngineLayer {
    uint64_t at;
    explicit PauseFromUpdate(uint64_t tick) : at(tick) {}
    const char* Name() const override { return "PauseFromUpdateLayer"; }
    void OnUpdate(entt::registry& registry, float) override {
        const auto* clock = registry.ctx().find<SimulationClock>();
        if (clock != nullptr && clock->tick >= at) TimeControl::Get(registry).SetPaused(true);
    }
};

// A button that is clicked from OnUpdate, after the frame's ticks: the click discard at the end of the frame is the only thing that can drop it.
struct ClickFromUpdate final : EngineLayer {
    entt::entity button{entt::null};
    const char* Name() const override { return "ClickFromUpdate"; }
    void OnAttach(entt::registry& registry) override {
        button = registry.create();
        registry.emplace<UIButtonComponent>(button);
        EntityIds::Assign(registry, button);
    }
    void OnUpdate(entt::registry& registry, float) override { registry.get<UIButtonComponent>(button).clickPending = true; }
};

// The game's own pause menu closing itself in the frame it was opened in: resumes the dial from OnUpdate, whenever it finds it paused.
struct ResumeFromUpdate final : EngineLayer {
    const char* Name() const override { return "ResumeFromUpdate"; }
    void OnUpdate(entt::registry& registry, float) override { TimeControl::Get(registry).SetPaused(false); }
};

// The editor's Stop, pressed in the UI after the frame's ticks ran: from tick `at` on the play state the click discard reads is false, though
// the gate at the top of the frame, which reads it too, was already passed.
struct StopFromUpdate final : EngineLayer {
    uint64_t at;
    std::function<void()> stop;
    bool done{false};
    StopFromUpdate(uint64_t tick, std::function<void()> action) : at(tick), stop(std::move(action)) {}
    const char* Name() const override { return "StopFromUpdate"; }
    void OnUpdate(entt::registry& registry, float) override {
        const auto* clock = registry.ctx().find<SimulationClock>();
        if (!done && clock != nullptr && clock->tick >= at) {
            done = true;
            stop();
        }
    }
};

using LayerMaker = std::function<std::vector<std::unique_ptr<EngineLayer>>()>;

// One world to run through both programs. `layers` is called once per program, so each gets its own instances.
struct Plan {
    std::string name;
    std::string scene{kMainScene};
    float step{1.0f / 60.0f};
    int frames{120};
    bool record{false};
    std::string replay;                  // the file a run replays
    bool nobodyWatching{false};
    // The plan stages live input between frames (a key, the pointer): RunFrame feeds Input the away snapshot, which overwrites it, so the world
    // is run through the suite's copy of Run's wiring only.
    bool stagesLiveInput{false};
    size_t minTicks{1};                  // the oracle must have run at least this many ticks, or the world is blind
    LayerMaker layers;
    // Layers that need the rig they are pushed into (to press the editor's Stop from inside a frame): built once per program, after `layers`.
    std::function<std::vector<std::unique_ptr<EngineLayer>>(Rig&)> rigLayers;
    std::function<void(Rig&, int, legacy::FrameIn&)> beforeFrame;
    // What the oracle's own run must have shown, or the world is blind to what it is for (a check of the world, not of the driver).
    std::function<void(const std::vector<std::string>& oracleFrames)> blindnessGuard;
};

Plan makePlan(const char* name, const char* scene, float step, int frames) {
    Plan plan;
    plan.name = name;
    plan.scene = scene;
    plan.step = step;
    plan.frames = frames;
    return plan;
}

LayerMaker interpolated(const char* target) {
    return [target]() {
        std::vector<std::unique_ptr<EngineLayer>> layers;
        layers.push_back(std::make_unique<Trace::InterpolateExtra>(target));
        return layers;
    };
}

Ran runPlan(Rig& rig, const Plan& plan, const std::string& tag) {
    Ran ran;
    restInput();
    std::ostringstream trace;
    const fs::path recordPath = plan.record ? scratchDirectory() / ("run_" + tag + ".replay") : fs::path{};
    std::error_code ec;
    if (plan.record) fs::remove(recordPath, ec);
    std::string error;
    if (!rig.start(plan.scene, recordPath.string(), plan.replay, error)) {
        CHECK_MSG(false, plan.name + ": the " + tag + " starts from " + plan.scene + ": " + error);
        restInput();
        return ran;
    }
    ran.started = true;
    if (plan.layers) {
        for (auto& layer : plan.layers()) rig.push(std::move(layer));
    }
    if (plan.rigLayers) {
        for (auto& layer : plan.rigLayers(rig)) rig.push(std::move(layer));
    }
    rig.push(std::make_unique<ClockProbe>(&trace));
    rig.push(std::make_unique<Trace::TraceLayer>(&trace));
    for (int i = 0; i < plan.frames; ++i) {
        legacy::FrameIn in;
        in.deltaTime = plan.step;
        in.nobodyWatching = plan.nobodyWatching;
        if (plan.beforeFrame) plan.beforeFrame(rig, i, in);
        rig.frame(in);
        ran.frames.push_back(rig.frameState(i));
    }
    rig.finish(recordPath.string(), ran);
    ran.trace = trace.str();
    restInput();
    return ran;
}

size_t countLines(const std::string& text, const std::string& prefix) {
    size_t count = 0;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) count += line.rfind(prefix, 0) == 0 ? 1 : 0;
    return count;
}

std::string clipped(const std::string& text) { return text.size() > 260 ? text.substr(0, 260) + "..." : text; }

// The first line at which two texts differ, with both, for a message that names it.
std::string firstDifference(const std::string& oracle, const std::string& driver) {
    std::istringstream a(oracle);
    std::istringstream b(driver);
    std::string left;
    std::string right;
    for (size_t line = 1;; ++line) {
        const bool haveLeft = static_cast<bool>(std::getline(a, left));
        const bool haveRight = static_cast<bool>(std::getline(b, right));
        if (!haveLeft && !haveRight) return "(no differing line)";
        if (!haveLeft) left = "(the oracle has no line " + std::to_string(line) + ")";
        if (!haveRight) right = "(the driver has no line " + std::to_string(line) + ")";
        if (left != right) return "line " + std::to_string(line) + "\n    oracle: " + clipped(left) + "\n    driver: " + clipped(right);
    }
}

std::string firstDifference(const std::vector<std::string>& oracle, const std::vector<std::string>& driver) {
    for (size_t i = 0; i < std::max(oracle.size(), driver.size()); ++i) {
        const std::string left = i < oracle.size() ? oracle[i] : "(none)";
        const std::string right = i < driver.size() ? driver[i] : "(none)";
        if (left != right) return "frame " + std::to_string(i) + "\n    oracle: " + clipped(left) + "\n    driver: " + clipped(right);
    }
    return "(no differing frame)";
}

// How many worlds were put through both programs, so that a world dropped from a case (a plan removed in an edit, a loop that no
// longer runs) fails the count below instead of passing by running less.
size_t g_worldsCompared = 0;

// How many of those worlds the driver's own composite could take (every frame of them has the editor's operands RunFrame fixes), and how
// many it could not: both floors are checked below, so a world that stops being RunFrame-compatible, or a RunFrame leg that stops running, is
// a failure by count.
size_t g_worldsComparedViaRunFrame = 0;
size_t g_worldsRunFrameCannotTake = 0;

// THE ONE NAMED EXCEPTION TO "THE DRIVER EQUALS THE ORACLE" (S1): the contact tracker, and the contact fold and the debug view's copy it is fed from, stand ABOVE the layers in
// the driver's tick and below them in the frozen transcription (`LegacyFrame`, which is the OLD behaviour and is not edited). A layer's FixedUpdate therefore reads THIS
// tick's Enter, Stay and Exit where the oracle's read the tick before's, and the trace layer writes what it reads into the `trk` column of every T row. That column is the
// ONLY thing the move can change in a trace (the tracker is outside the state hash, the scripts that read it stand after it either way, and every other column, every
// frame's state, the run's end and the recording are compared exactly as before). So:
//   * in a world with nothing but its scene and its layers (no editor operand, no live input, no scene replacement: the tracker is only ever fed by a tick), the driver's
//     `trk` of a tick must be the oracle's of the NEXT tick of its frame, and for the last tick of a frame what the frame left in the tracker (the frame's own `tracker`
//     text, which both programs write): the moved behaviour, to the digit;
//   * in any other world (a frame that clears the tracker, a scene replaced between ticks) the column is not compared, and every other column is.
std::vector<std::string> splitFields(const std::string& line) {
    std::vector<std::string> fields;
    std::istringstream in(line);
    for (std::string field; in >> field;) fields.push_back(field);
    return fields;
}

std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) lines.push_back(line);
    return lines;
}

std::string trackerOfFrameText(const std::string& frameText) {
    const size_t at = frameText.find(" | tracker ");
    const size_t end = frameText.find(" exits ", at == std::string::npos ? 0 : at);
    if (at == std::string::npos || end == std::string::npos) return "?";
    return frameText.substr(at + std::string(" | tracker ").size(), end - at - std::string(" | tracker ").size());
}

// `trace` with the `trk` field of each T row replaced: by `*` where nothing is compared, or by the expected one.
std::string withTrackerColumn(const std::string& trace, const std::vector<std::string>& column) {
    std::vector<std::string> lines = splitLines(trace);
    size_t row = 0;
    for (std::string& line : lines) {
        if (line.rfind("T ", 0) != 0) continue;
        std::vector<std::string> fields = splitFields(line);
        if (fields.size() >= 7 && row < column.size()) fields[6] = column[row];
        ++row;
        std::string joined;
        for (const std::string& field : fields) joined += (joined.empty() ? "" : " ") + field;
        line = joined;
    }
    std::string text;
    for (const std::string& line : lines) text += line + "\n";
    return text;
}

// What the driver's `trk` column must read in this world, row by row, or empty for a world where it is not compared.
std::vector<std::string> movedTrackerColumn(const Plan& plan, const Ran& oracle) {
    if (plan.beforeFrame || plan.rigLayers || plan.stagesLiveInput || plan.blindnessGuard) return {};
    const std::vector<std::string> lines = splitLines(oracle.trace);
    std::vector<std::vector<std::string>> rows;
    for (const std::string& line : lines) {
        if (line.rfind("S ", 0) == 0) return {};   // a scene was replaced mid-run: the tracker was cleared between ticks
        if (line.rfind("T ", 0) != 0) continue;
        std::vector<std::string> fields = splitFields(line);
        if (fields.size() < 7) return {};
        rows.push_back(std::move(fields));
    }
    std::vector<std::string> column;
    for (size_t i = 0; i < rows.size(); ++i) {
        if (i + 1 < rows.size() && rows[i + 1][1] == rows[i][1]) {
            column.push_back(rows[i + 1][6]);   // the next tick of the same frame read what this tick's fold left
        } else {
            const size_t frame = static_cast<size_t>(std::strtoull(rows[i][1].c_str(), nullptr, 10));
            if (frame >= oracle.frames.size()) return {};
            column.push_back(trackerOfFrameText(oracle.frames[frame]));
        }
    }
    return column;
}

// How many comparisons held the moved tracker column to the shifted expectation (and how many of its rows said something was touching), and how many could not: floors,
// checked after the worlds ran, so that an exception that quietly became "never compared" (a blanket mask) fails by count.
size_t g_trackerColumnsCompared = 0;
size_t g_trackerColumnsNotCompared = 0;
size_t g_trackerRowsWithContacts = 0;

// One run of the driver against the oracle's.
void compareRuns(const Plan& plan, const Ran& oracle, const Ran& other, const char* who) {
    const std::string label = plan.name + " [" + who + "]";
    const std::vector<std::string> moved = movedTrackerColumn(plan, oracle);
    if (moved.empty()) {
        ++g_trackerColumnsNotCompared;
    } else {
        ++g_trackerColumnsCompared;
        for (const std::string& column : moved) g_trackerRowsWithContacts += column.rfind("0/0/0/", 0) == 0 ? 0 : 1;
    }
    size_t tRows = 0;
    for (const std::string& line : splitLines(oracle.trace)) tRows += line.rfind("T ", 0) == 0 ? 1 : 0;
    const std::vector<std::string> masked(tRows, "*");
    const std::string oracleTrace = withTrackerColumn(oracle.trace, moved.empty() ? masked : moved);
    const std::string driverTrace = withTrackerColumn(other.trace, moved.empty() ? masked : std::vector<std::string>());
    CHECK_MSG(oracleTrace == driverTrace, label + ": the trace (H, S, T, F and K lines) is the oracle's, with the tracker column of the T rows moved as S1 moved it" +
                                              (moved.empty() ? " (not compared in this world)" : " (compared, one tick earlier)") + ", first difference at " + firstDifference(oracleTrace, driverTrace));
    CHECK_MSG(oracle.frames == other.frames, label + ": what every frame left in the owners is the oracle's, first difference at " + firstDifference(oracle.frames, other.frames));
    CHECK_MSG(oracle.end == other.end, label + ": the run's end is the oracle's\n    oracle: " + oracle.end + "\n    driver: " + other.end);
    CHECK_MSG(oracle.file == other.file, label + ": the recording the run wrote is the oracle's, byte for byte, first difference at " + firstDifference(oracle.file, other.file));
}

// THE COMPARISON: one world through the transcription and through the driver, in the frame Run has around it; and, where every frame of the
// world has the operands RunFrame fixes, once more through RunFrame (the headless composite), which must equal the transcription run with the
// same operands: nobody watching, which only matters to a replay a layer has paused (the stall guard), and is the plan's own where it says so.
void expectSameRun(const Plan& plan) {
    ++g_worldsCompared;
    LegacyRig oracle;
    DriverRig driver;
    driver.planStagesLiveInput = plan.stagesLiveInput;
    const Ran a = runPlan(oracle, plan, "oracle");
    const Ran b = runPlan(driver, plan, "driver");
    if (!a.started || !b.started) return;
    const size_t ticks = countLines(a.trace, "T ");
    if (plan.blindnessGuard) plan.blindnessGuard(a.frames);
    CHECK_MSG(ticks >= plan.minTicks, plan.name + ": the world is blind: the oracle ran " + std::to_string(ticks) + " tick(s), and at least " +
                                         std::to_string(plan.minTicks) + " are what it is for");
    compareRuns(plan, a, b, "Run's wiring");
    if (driver.framesRunFrameCannotTake != 0) {
        ++g_worldsRunFrameCannotTake;
        return;
    }
    ++g_worldsComparedViaRunFrame;
    // RunFrame says nobody is watching. For a world that says somebody is, and has a replay, the oracle is run again with nobody watching.
    Ran headless = a;
    if (!plan.nobodyWatching && !plan.replay.empty()) {
        Plan unwatched = plan;
        unwatched.nobodyWatching = true;
        LegacyRig second;
        headless = runPlan(second, unwatched, "oracle_unwatched");
        if (!headless.started) return;
    }
    DriverRig composite;
    composite.viaRunFrame = true;
    composite.planStagesLiveInput = plan.stagesLiveInput;
    const Ran c = runPlan(composite, plan, "runframe");
    if (!c.started) return;
    CHECK_MSG(composite.framesRunFrameCannotTake == 0, plan.name + ": RunFrame took every frame of the world (as the first run said it could)");
    compareRuns(plan, headless, c, "RunFrame");
}

// The checkpoints of a recording as the pins spell them.
std::string checkpointsOf(const std::string& recordingText) {
    const InputRecording recording = InputRecording::Parse(recordingText, "a run");
    std::string text;
    for (const ReplayCheckpoint& point : recording.checkpoints) {
        if (!text.empty()) text += ",";
        text += std::to_string(point.tick) + ":" + Trace::Hex16(point.hash);
    }
    return text;
}

// A recording made through the oracle (the transcription), written to the scratch folder with the checkpoints at `corrupt`
// rewritten, for a replay of either program to read. Empty when the recording could not be made.
std::string recordedByTheOracle(const char* tag, const char* scene, float step, int frames, const LayerMaker& layers,
                                const std::vector<uint64_t>& corrupt = {}) {
    Plan plan = makePlan(tag, scene, step, frames);
    plan.record = true;
    plan.layers = layers;
    LegacyRig oracle;
    const Ran ran = runPlan(oracle, plan, std::string("rec_") + tag);
    if (!ran.started) return {};
    InputRecording recording = InputRecording::Parse(ran.file, tag);
    CHECK_MSG(recording.ok, std::string("the oracle's recording of ") + tag + " parses: " + recording.error);
    for (const uint64_t tick : corrupt) corruptCheckpoint(recording, tick);
    const fs::path path = scratchDirectory() / (std::string("in_") + tag + ".replay");
    std::string error;
    CHECK_MSG(InputRecording::Save(recording, path.string(), error), std::string("the recording is written: ") + error);
    return path.string();
}

// ---- the driver equals the frozen transcription, world by world ---------------------------------------------------------------

// A world at the three cadences the card names: one tick a frame, one and a half, and two.
void atEveryCadence(const char* name, const char* scene, int frames, const std::function<void(Plan&)>& adjust = {}) {
    struct Cadence { const char* label; float step; };
    for (const Cadence cadence : {Cadence{"1 tick a frame", 1.0f / 60.0f}, Cadence{"1.5 ticks a frame", 0.025f}, Cadence{"2 ticks a frame", 1.0f / 30.0f}}) {
        Plan plan = makePlan((std::string(name) + ", " + cadence.label).c_str(), scene, cadence.step, frames);
        if (adjust) adjust(plan);
        expectSameRun(plan);
    }
}

void testTheDriverEqualsTheFrozenLegacyFrameOnMainScene() {
    // MainScene is what the four replay pins run: a floor, bodies, a script, a parented entity with no collider. At the three
    // cadences, recording (so the recording file is compared too), and at the corpus's own frame steps: K2 (0.04: two or three ticks a
    // frame and an alpha that is not 0) and K3 (a frame of 0.10 s, six ticks owed: the cap of 5 and the write-off).
    atEveryCadence("MainScene", kMainScene, 120, [](Plan& plan) { plan.record = true; plan.minTicks = 100; });
    {
        Plan plan = makePlan("MainScene K2 (0.04)", kMainScene, 0.04f, 120);
        plan.record = true;
        plan.minTicks = 250;
        expectSameRun(plan);
    }
    {
        Plan plan = makePlan("MainScene K3 (0.10: the cap of 5)", kMainScene, 0.10f, 90);
        plan.minTicks = 400;
        expectSameRun(plan);
    }
}

void testTheDriverReproducesWhatTheRealAppRecorded() {
    // The oracle reproduces the pins by itself (above, from C0); this is the driver alone against the same numbers, which the
    // unmodified app recorded: K1, K9, K10, K11a, K11b and K12 (tests/trace/corpus.txt). The driver is the app's loop.
    struct Pin { const char* name; const char* scene; float step; int frames; LayerMaker layers; const char* want; };
    const Pin pins[] = {
        {"K1 MainScene 1/60", kMainScene, 1.0f / 60.0f, 180, nullptr, kK1},
        {"K9 driver_parented 1/60 (H1)", kParented, 1.0f / 60.0f, 120, nullptr, kK9},
        {"K10 driver_parented 0.04 (H1)", kParented, 0.04f, 120, nullptr, kK10},
        {"K11a MainScene interp:* 0.04 (H3)", kMainScene, 0.04f, 120, interpolated("*"), kK11a},
        {"K11b MainScene interp:* 1/60 (H3: the final hash is of the drawn pose)", kMainScene, 1.0f / 60.0f, 120, interpolated("*"), kK11b},
        {"K12 driver_parented interp:parent 0.04 (H1 x H3)", kParented, 0.04f, 120, interpolated("parent"), kK12},
    };
    for (const Pin& pin : pins) {
        Plan plan = makePlan(pin.name, pin.scene, pin.step, pin.frames);
        plan.record = true;
        plan.layers = pin.layers;
        DriverRig driver;
        const Ran ran = runPlan(driver, plan, "pin");
        if (!ran.started) continue;
        const std::string got = checkpointsOf(ran.file);
        CHECK_MSG(got == pin.want, std::string(pin.name) + ": the driver's checkpoints are what the unmodified app recorded\n    got  " + got + "\n    want " + pin.want);
    }
}

void testTheDriverEqualsTheFrozenLegacyFrameOnTheParentedAndInterpolatedWorlds() {
    // H1 (the parent's world matrix a tick's physics reads is the one the previous frame left), H3 (a final checkpoint hashes the
    // drawn pose) and H1 x H3 (a child under an interpolated parent reads the drawn pose of the last frame): invisible to every
    // pin, and read by the world matrix cache column of the trace, the drawn-pose column and the recording's final checkpoint.
    // A driver that refreshed the cache, dropped or moved Apply, or read alpha from anywhere else would show here.
    atEveryCadence("driver_parented", kParented, 120, [](Plan& plan) { plan.record = true; plan.minTicks = 100; });
    atEveryCadence("MainScene with every entity interpolated", kMainScene, 120, [](Plan& plan) {
        plan.record = true;
        plan.layers = interpolated("*");
        plan.minTicks = 100;
    });
    atEveryCadence("driver_parented with the parent interpolated", kParented, 120, [](Plan& plan) {
        plan.record = true;
        plan.layers = interpolated("parent");
        plan.minTicks = 100;
    });
}

void testTheDriverEqualsTheFrozenLegacyFrameWhateverTheDialAsks() {
    // What a game's pacing requests do to a frame: a hit-stop asked for inside a tick (it ends the frame's ticks, with ticks still
    // owed), a counted hold, an indefinite hold released by a layer, a paused game, and a time scale of 2 and of 0.5 (the cap
    // rises above 1, and no wall clock is set, so the budget is off and the tick count is a function of tick counts alone).
    const auto asking = [](std::vector<std::pair<uint64_t, std::function<void(TimeControl&)>>> asks) {
        return [asks]() {
            auto layer = std::make_unique<AskFromTick>();
            layer->asks = asks;
            std::vector<std::unique_ptr<EngineLayer>> layers;
            layers.push_back(std::move(layer));
            return layers;
        };
    };
    atEveryCadence("a hit-stop asked for in tick 8", kMainScene, 120, [&](Plan& plan) {
        plan.layers = asking({{8, [](TimeControl& dial) { dial.RequestHitStop(0.1f); }}, {60, [](TimeControl& dial) { dial.RequestHitStop(0.05f); }}});
        plan.minTicks = 60;
    });
    atEveryCadence("a counted hold of 20 ticks asked for in tick 10", kMainScene, 120, [&](Plan& plan) {
        plan.layers = asking({{10, [](TimeControl& dial) { dial.RequestWorldHold(20); }}});
        plan.minTicks = 60;
    });
    atEveryCadence("an indefinite hold from tick 12 to tick 40", kMainScene, 120, [&](Plan& plan) {
        plan.layers = asking({{12, [](TimeControl& dial) { dial.SetWorldHeld(true); }}, {40, [](TimeControl& dial) { dial.SetWorldHeld(false); }}});
        plan.minTicks = 60;
    });
    {
        Plan plan = makePlan("a paused game (frames 20 to 59)", kMainScene, 1.0f / 60.0f, 120);
        plan.minTicks = 60;
        plan.beforeFrame = [](Rig& rig, int frame, legacy::FrameIn&) { TimeControl::Get(rig.registry()).SetPaused(frame >= 20 && frame < 60); };
        expectSameRun(plan);
    }
    {
        Plan plan = makePlan("a paused game at 0.04", kMainScene, 0.04f, 120);
        plan.minTicks = 60;
        plan.beforeFrame = [](Rig& rig, int frame, legacy::FrameIn&) { TimeControl::Get(rig.registry()).SetPaused(frame >= 20 && frame < 60); };
        expectSameRun(plan);
    }
    for (const float scale : {2.0f, 0.5f, 0.0f}) {
        Plan plan = makePlan(("a time scale of " + std::to_string(scale)).c_str(), kMainScene, 1.0f / 60.0f, 120);
        plan.minTicks = scale > 0.0f ? 40 : 0;
        plan.beforeFrame = [scale](Rig& rig, int frame, legacy::FrameIn&) {
            if (frame == 0) TimeControl::Get(rig.registry()).SetScale(scale);
        };
        expectSameRun(plan);
    }
}

void testTheDriverEqualsTheFrozenLegacyFrameWhateverTheFrameIsHandedAndWhateverALayerWrites() {
    // The values Run hands the block (the delta, what the clamp threw away, whether the editor stepped) and what a layer writes
    // into the clock: a 20 Hz scene (three physics substeps a tick), a 30 Hz one (two), a layer that edits the tick length in
    // tick 10 (read once a frame: K14), a frame handed 0.05 s the clamp threw away at three time scales (the dropped seconds are
    // scaled by the dial's, per tick and per frame), and the editor's Step on a paused game, which runs exactly one tick.
    {
        Plan plan = makePlan("a 20 Hz scene (three substeps)", kMainScene, 1.0f / 20.0f, 60);
        plan.minTicks = 20;
        plan.layers = []() {
            std::vector<std::unique_ptr<EngineLayer>> layers;
            layers.push_back(std::make_unique<Trace::ClockEditExtra>(0, 0.05f));
            return layers;
        };
        expectSameRun(plan);
    }
    {
        Plan plan = makePlan("the 30 Hz smoke scene (two substeps, a tick every other frame)", "tests/smoke/debugdraw_30hz.scene", 1.0f / 60.0f, 120);
        plan.minTicks = 50;
        expectSameRun(plan);
    }
    {
        Plan plan = makePlan("K14: a layer edits clock.fixedDelta in tick 10", kMainScene, 0.04f, 120);
        plan.minTicks = 90;   // the tick is 0.05 s after tick 10, so 120 frames of 0.04 s run about a hundred of them
        plan.layers = []() {
            std::vector<std::unique_ptr<EngineLayer>> layers;
            layers.push_back(std::make_unique<Trace::ClockEditExtra>(10, 0.05f));
            return layers;
        };
        expectSameRun(plan);
    }
    {
        // A tick of 0 is no tick length: the driver falls back to the default (1/60) for any step that is not above zero, and the
        // clock still says 0 (it is the layer's to fix). The tick length is read once a frame, so the frame after the write is the
        // first one at the fallback.
        Plan plan = makePlan("a layer writes a clock step of 0 in tick 5 (the default tick is used)", kMainScene, 1.0f / 60.0f, 120);
        plan.minTicks = 100;
        plan.layers = []() {
            std::vector<std::unique_ptr<EngineLayer>> layers;
            layers.push_back(std::make_unique<Trace::ClockEditExtra>(5, 0.0f));
            return layers;
        };
        expectSameRun(plan);
    }
    {
        // A 240 Hz tick is a quarter of the solver's step: the quotient rounds to 0 substeps, and the floor of one makes the solver run
        // once at the tick's own length (without it the solver would not run at all).
        Plan plan = makePlan("a 240 Hz tick (a quarter of a solver step: one substep, at the tick's length)", kMainScene, 1.0f / 240.0f, 400);
        plan.minTicks = 300;
        plan.layers = []() {
            std::vector<std::unique_ptr<EngineLayer>> layers;
            layers.push_back(std::make_unique<Trace::ClockEditExtra>(0, 1.0f / 240.0f));
            return layers;
        };
        expectSameRun(plan);
    }
    {
        // The scene's switch for the order of the tracker's Exit events is applied at the top of every tick that feeds the tracker: on
        // from the first frame, off again at frame 70 (so a driver that applied it once, or never, is a different `exits` column).
        Plan plan = makePlan("a scene that asks for sorted contact exits, and one that switches them off again", kMainScene, 1.0f / 60.0f, 120);
        plan.record = true;
        plan.minTicks = 100;
        plan.beforeFrame = [](Rig& rig, int frame, legacy::FrameIn&) {
            if (frame == 0) setSortedExits(rig.registry(), true);
            if (frame == 70) setSortedExits(rig.registry(), false);
        };
        expectSameRun(plan);
    }
    for (const float scale : {1.0f, 0.5f, 2.0f}) {
        Plan plan = makePlan(("a frame handed clampedAway 0.05 at a time scale of " + std::to_string(scale)).c_str(), kMainScene, 0.10f, 60);
        plan.minTicks = 100;
        plan.beforeFrame = [scale](Rig& rig, int frame, legacy::FrameIn& in) {
            if (frame == 0) TimeControl::Get(rig.registry()).SetScale(scale);
            if (frame % 7 == 3) in.clampedAway = 0.05;
        };
        expectSameRun(plan);
    }
    {
        Plan plan = makePlan("the editor paused, Step on every fourth frame", kMainScene, 1.0f / 60.0f, 120);
        plan.minTicks = 20;
        plan.beforeFrame = [](Rig& rig, int frame, legacy::FrameIn& in) {
            const bool paused = frame >= 10 && frame < 90;
            rig.setShouldSimulate(!paused);
            in.stepping = paused && frame % 4 == 0;
        };
        expectSameRun(plan);
    }
    {
        // The frame is SHORTER than the tick (a 144 Hz display against a 60 Hz game), so what a Step runs is decided by the flag and not by
        // the time the frame owed: with the flag not handed to the pacer a press runs no tick at all (the original bug, "at 144 Hz most
        // presses ran none"), which a frame as long as the tick, as in the world above, cannot tell.
        Plan plan = makePlan("the editor paused, Step on every fourth frame, at a frame shorter than the tick (144 Hz)", kMainScene, 1.0f / 144.0f, 120);
        plan.minTicks = 20;
        plan.beforeFrame = [](Rig& rig, int frame, legacy::FrameIn& in) {
            const bool paused = frame >= 10 && frame < 90;
            rig.setShouldSimulate(!paused);
            in.stepping = paused && frame % 4 == 0;
        };
        expectSameRun(plan);
    }
    {
        // The click discard at the end of the frame (CloseFrameInput) and what it reads: a click made in OnUpdate, after the ticks, is
        // dropped when the editor is not playing (Stop pressed in the UI AFTER the frame's gate was passed: the argument is read after the
        // UI), when the game's dial was paused as the frame's ticks were paced (also when a layer resumed it since: the state the frame BEGAN
        // with), and kept otherwise. Each is a world whose frames' `clicks` column says which.
        const auto clicking = [](std::vector<std::unique_ptr<EngineLayer>> more) {
            std::vector<std::unique_ptr<EngineLayer>> layers;
            layers.push_back(std::make_unique<ClickFromUpdate>());
            for (auto& layer : more) layers.push_back(std::move(layer));
            return layers;
        };
        const auto hasFramesWith = [](const std::vector<std::string>& frames, const char* needle) {
            size_t count = 0;
            for (const std::string& frame : frames) count += frame.find(needle) != std::string::npos ? 1 : 0;
            return count;
        };
        {
            Plan plan = makePlan("a click made in OnUpdate every frame (nothing discards it)", kMainScene, 1.0f / 60.0f, 60);
            plan.minTicks = 50;
            plan.layers = [clicking]() { return clicking({}); };
            plan.blindnessGuard = [hasFramesWith](const std::vector<std::string>& frames) {
                CHECK_MSG(hasFramesWith(frames, " clicks 1 ") == frames.size(), "a click made after the ticks is waiting after EVERY frame the click discard keeps it (the control)");
            };
            expectSameRun(plan);
        }
        {
            Plan plan = makePlan("a click made in OnUpdate while the game's dial is paused (frames 20 to 39)", kMainScene, 1.0f / 60.0f, 60);
            plan.minTicks = 20;
            plan.layers = [clicking]() { return clicking({}); };
            plan.beforeFrame = [](Rig& rig, int frame, legacy::FrameIn&) { TimeControl::Get(rig.registry()).SetPaused(frame >= 20 && frame < 40); };
            plan.blindnessGuard = [hasFramesWith](const std::vector<std::string>& frames) {
                CHECK_MSG(hasFramesWith(frames, " clicks 0 ") == 20 && hasFramesWith(frames, " clicks 1 ") == 40,
                          "the click is dropped after exactly the twenty frames the game was paused in and kept after the other forty");
            };
            expectSameRun(plan);
        }
        {
            Plan plan = makePlan("a pause menu that resumes the game in the frame it paused it (the state the frame BEGAN with)", kMainScene, 1.0f / 60.0f, 60);
            plan.minTicks = 20;
            plan.layers = [clicking]() { return clicking([]() { std::vector<std::unique_ptr<EngineLayer>> more; more.push_back(std::make_unique<ResumeFromUpdate>()); return more; }()); };
            plan.beforeFrame = [](Rig& rig, int frame, legacy::FrameIn&) {
                if (frame >= 20 && frame < 40) TimeControl::Get(rig.registry()).SetPaused(true);
            };
            plan.blindnessGuard = [hasFramesWith](const std::vector<std::string>& frames) {
                CHECK_MSG(hasFramesWith(frames, " clicks 0 ") == 20 && hasFramesWith(frames, " clicks 1 ") == 40,
                          "the click is dropped in the twenty frames that BEGAN paused though the dial reads running at the end of them");
            };
            expectSameRun(plan);
        }
        {
            // A STOP REQUESTED BETWEEN Simulate AND CloseFrameInput: the play state is read by the gate at the top of the frame (open) and again by the click
            // discard after the UI (closed). The frames after it run no tick; play is pressed again at frame 50.
            Plan plan = makePlan("a Stop requested between Simulate and CloseFrameInput (the discard reads the live play state)", kMainScene, 1.0f / 60.0f, 80);
            plan.minTicks = 40;
            plan.layers = [clicking]() { return clicking({}); };
            plan.rigLayers = [](Rig& rig) {
                std::vector<std::unique_ptr<EngineLayer>> layers;
                layers.push_back(std::make_unique<StopFromUpdate>(20, [&rig]() { rig.setShouldSimulate(false); }));
                return layers;
            };
            plan.beforeFrame = [](Rig& rig, int frame, legacy::FrameIn&) {
                if (frame == 50) rig.setShouldSimulate(true);
            };
            plan.blindnessGuard = [hasFramesWith](const std::vector<std::string>& frames) {
                // Frames 0 to 18 keep the click; frame 19 (the frame whose tick reaches 20) runs with the gate open and ends with the click DROPPED;
                // frames 20 to 49 run no tick; play again from frame 50 keeps it.
                CHECK_MSG(hasFramesWith(frames, " clicks 0 ") == 31 && hasFramesWith(frames, " clicks 1 ") == 49,
                          "the click is dropped by the frame the Stop was pressed in and the frames after it, kept before and after");
            };
            expectSameRun(plan);
        }
    }
    {
        Plan plan = makePlan("the editor in edit mode for twenty frames (the contact views are cleared)", kMainScene, 1.0f / 60.0f, 120);
        plan.minTicks = 60;
        plan.beforeFrame = [](Rig& rig, int frame, legacy::FrameIn&) {
            const bool editing = frame >= 30 && frame < 50;
            rig.setEditing(editing);
            rig.setShouldSimulate(!editing);
        };
        expectSameRun(plan);
    }
}

void testTheDriverEqualsTheFrozenLegacyFrameWhenAViewHoldsContacts() {
    // The 30 Hz smoke scene has a trigger overlap on EVERY tick, so the frame's contact list and the debug view's held list hold a contact
    // whenever a frame ends: what edit mode clears (both, in that order), what a load clears (the held list) and what a frame with no
    // tick leaves alone are then visible in the owners' state after each frame. MainScene has a contact on one tick only, so its
    // edit-mode world clears two empty lists.
    {
        Plan plan = makePlan("the 30 Hz smoke scene, edit mode for twenty frames with a contact on screen", "tests/smoke/debugdraw_30hz.scene", 1.0f / 60.0f, 120);
        plan.minTicks = 20;
        plan.beforeFrame = [](Rig& rig, int frame, legacy::FrameIn&) {
            const bool editing = frame >= 40 && frame < 60;
            rig.setEditing(editing);
            rig.setShouldSimulate(!editing);
        };
        expectSameRun(plan);
    }
    {
        Plan plan = makePlan("the 30 Hz smoke scene, a load asked for by tick 15 with a contact on screen", "tests/smoke/debugdraw_30hz.scene", 1.0f / 60.0f, 90);
        plan.minTicks = 20;
        plan.layers = []() {
            std::vector<std::unique_ptr<EngineLayer>> layers;
            layers.push_back(std::make_unique<Trace::LoadExtra>(15, kMainScene));
            return layers;
        };
        expectSameRun(plan);
    }
    {
        // A tick of 0.11 s is 6.6 solver steps: seven, where truncating the quotient would run six.
        Plan plan = makePlan("a 9 Hz tick (0.11 s: seven solver steps)", kMainScene, 0.11f, 60);
        plan.minTicks = 25;
        plan.layers = []() {
            std::vector<std::unique_ptr<EngineLayer>> layers;
            layers.push_back(std::make_unique<Trace::ClockEditExtra>(0, 0.11f));
            return layers;
        };
        expectSameRun(plan);
    }
}

void testTheDriverEqualsTheFrozenLegacyFrameOnTheHullAndALoad() {
    {
        Plan plan = makePlan("K21: a ball onto a hull collider loaded inside a tick", kHull, 1.0f / 60.0f, 120);
        plan.record = true;
        plan.minTicks = 100;
        expectSameRun(plan);
    }
    {
        // K22: a load asked for on the first of the two ticks a frame owes. The load-break ends that frame's ticks, the load is applied
        // at frame scope, the pacer is reset, and the new scene's clock starts from 0 (the S line carries tick 0 in the corpus).
        Plan plan = makePlan("K22: a load asked for by tick 8 of MainScene", kMainScene, 0.04f, 60);
        plan.minTicks = 60;
        plan.layers = []() {
            std::vector<std::unique_ptr<EngineLayer>> layers;
            layers.push_back(std::make_unique<Trace::LoadExtra>(8, kParented));
            return layers;
        };
        expectSameRun(plan);
    }
    {
        Plan plan = makePlan("a load asked for by tick 1, at one tick a frame, then a second one", kMainScene, 1.0f / 60.0f, 60);
        plan.minTicks = 30;
        plan.layers = []() {
            std::vector<std::unique_ptr<EngineLayer>> layers;
            layers.push_back(std::make_unique<Trace::LoadExtra>(1, kHull));
            return layers;
        };
        expectSameRun(plan);
    }
}

void testTheDriverEqualsTheFrozenLegacyFrameOnAReplay() {
    // The replay half: a recording replayed past its end (K15: the break at the top of the tick on every frame after tick 180), a
    // checkpoint rewritten mid-run and then two of them (K18a, K18b: the first divergence is the one kept), the last checkpoint
    // rewritten (only the verdict compares it), H7 (K16a: an interpolated recording replayed past its end diverges at its last
    // tick) and a replay at another cadence than the one it was recorded at (the file holds ticks, not frames).
    const std::string k1 = recordedByTheOracle("K1", kMainScene, 1.0f / 60.0f, 180, nullptr);
    if (k1.empty()) return;
    {
        Plan plan = makePlan("K15: MainScene's recording replayed 60 frames past its end", kMainScene, 1.0f / 60.0f, 240);
        plan.replay = k1;
        plan.minTicks = 180;
        expectSameRun(plan);
    }
    {
        // The latches of an abandoned tick (the old code's facts, not endorsed): a live key toggled while the replay runs, and on
        // after it has run out, is handed to the tick BeginTickInput ran for and is gone: the input column of every frame says so.
        Plan plan = makePlan("K15 with a live key toggled through and after the replay", kMainScene, 1.0f / 60.0f, 240);
        plan.replay = k1;
        plan.stagesLiveInput = true;
        plan.minTicks = 180;
        plan.beforeFrame = [](Rig&, int frame, legacy::FrameIn&) {
            if (frame == 0) {
                Input::BindActionKey("Fire", Key::Space);
                pressAndMove(false, 10.0f);
            } else if (frame >= 100) {
                pressAndMove((frame / 3) % 2 == 0, 10.0f + static_cast<float>(frame));
            }
        };
        expectSameRun(plan);
    }
    {
        Plan plan = makePlan("MainScene's recording replayed at 0.04", kMainScene, 0.04f, 120);
        plan.replay = k1;
        plan.minTicks = 100;
        expectSameRun(plan);
    }
    {
        Plan plan = makePlan("K18a: checkpoint 60 rewritten", kMainScene, 1.0f / 60.0f, 180);
        plan.replay = recordedByTheOracle("K18a", kMainScene, 1.0f / 60.0f, 180, nullptr, {60});
        plan.minTicks = 180;
        if (!plan.replay.empty()) expectSameRun(plan);
    }
    {
        Plan plan = makePlan("K18b: checkpoints 60 and 120 rewritten (the first is the one kept)", kMainScene, 1.0f / 60.0f, 180);
        plan.replay = recordedByTheOracle("K18b", kMainScene, 1.0f / 60.0f, 180, nullptr, {60, 120});
        plan.minTicks = 180;
        if (!plan.replay.empty()) expectSameRun(plan);
    }
    {
        Plan plan = makePlan("the last checkpoint rewritten (only the final compare sees it)", kMainScene, 1.0f / 60.0f, 180);
        plan.replay = recordedByTheOracle("last", kMainScene, 1.0f / 60.0f, 180, nullptr, {180});
        plan.minTicks = 180;
        if (!plan.replay.empty()) expectSameRun(plan);
    }
    {
        Plan plan = makePlan("K16a (H7): an interpolated recording replayed past its end", kMainScene, 1.0f / 60.0f, 240);
        plan.replay = recordedByTheOracle("K11b", kMainScene, 1.0f / 60.0f, 120, interpolated("*"));
        plan.layers = interpolated("*");
        plan.minTicks = 120;
        if (!plan.replay.empty()) expectSameRun(plan);
    }
    {
        Plan plan = makePlan("the parented world's recording replayed at another cadence (H1)", kParented, 0.04f, 120);
        plan.replay = recordedByTheOracle("K9", kParented, 1.0f / 60.0f, 120, nullptr);
        plan.minTicks = 100;
        if (!plan.replay.empty()) expectSameRun(plan);
    }
    {
        // The stall guard: a 120-tick recording replayed with a layer that pauses from OnUpdate once the clock reaches tick 40, run
        // for 700 frames with nobody watching (--frames), is stalled at tick 40 and asks to quit; the same pause at the LAST tick is an
        // idle replay, and the same run with a person watching is never failed.
        const std::string recording = recordedByTheOracle("stall", kMainScene, 1.0f / 60.0f, 120, nullptr);
        if (recording.empty()) return;
        for (const bool watched : {false, true}) {
            for (const uint64_t pauseAt : {uint64_t{40}, uint64_t{120}}) {
                Plan plan = makePlan(("a replay paused from OnUpdate at tick " + std::to_string(pauseAt) + (watched ? ", watched" : ", nobody watching")).c_str(),
                                     kMainScene, 1.0f / 60.0f, 700);
                plan.replay = recording;
                plan.nobodyWatching = !watched;
                plan.minTicks = 40;
                plan.layers = [pauseAt]() {
                    std::vector<std::unique_ptr<EngineLayer>> layers;
                    layers.push_back(std::make_unique<PauseFromUpdate>(pauseAt));
                    return layers;
                };
                expectSameRun(plan);
            }
        }
    }
}

void testRunFrameWasComparedInEveryWorldItCouldTake() {
    // Read after the worlds above. RunFrame fixes the editor's operands (playing, not stepping, nothing clamped away, nobody watching, the
    // away snapshot for the devices), so the worlds that vary one (a Step, an editor Pause, edit mode, a Stop between the tick and the click
    // discard, a frame handed clamped time, live input staged between frames) are run through the suite's
    // copy of Run's wiring only, and every other world is run through RunFrame as well and held to the same transcription. Both counts are
    // floors, so a world dropped from either shows here.
    CHECK_MSG(g_worldsComparedViaRunFrame >= 53, "worlds compared with the frozen transcription through RunFrame: " + std::to_string(g_worldsComparedViaRunFrame) + " (at least 53 are expected)");
    CHECK_MSG(g_worldsRunFrameCannotTake >= 9, "worlds RunFrame could not take (an editor operand): " + std::to_string(g_worldsRunFrameCannotTake) + " (at least 9 are expected)");
}

void testTheMovedTrackerColumnWasHeldToTheShiftedExpectation() {
    // Read after the cases above (S1). compareRuns holds the `trk` column of the T rows to what the oracle's NEXT tick read (the moved behaviour, to the digit) in every
    // world that has only a scene and layers, and does not compare it in the others; both counts are floors, and the rows that said something was touching are too, so
    // that a world set that never touches anything, or a predicate that stopped being met, fails here by name.
    CHECK_MSG(g_trackerColumnsCompared >= 70, "comparisons that held the tracker column to the shifted expectation: " + std::to_string(g_trackerColumnsCompared) + " (at least 70 are expected)");
    CHECK_MSG(g_trackerRowsWithContacts >= 6000, "of whose rows some said something was touching: " + std::to_string(g_trackerRowsWithContacts) + " (at least 6000 are expected)");
    CHECK_MSG(g_trackerColumnsNotCompared >= 20, "and the worlds that clear the tracker or replace the scene between ticks are the ones that do not: " + std::to_string(g_trackerColumnsNotCompared));
}

void testTheDriverWasComparedInEveryWorld() {
    // Read after the cases above. The count is the number of worlds that were run through the transcription AND the driver; it is a
    // floor, so a world added later raises it, and a case that stops running its worlds fails here by name.
    CHECK_MSG(g_worldsCompared >= 62, "worlds compared with the frozen transcription: " + std::to_string(g_worldsCompared) + " (at least 62 are expected)");
}

// ---- what only a driver can show ----------------------------------------------------------------------------------------------

// A world built in code: a ball that passes through a trigger volume and a victim for a script to destroy, each with a stable id.
// The ball has no gravity, so where it is after k steps is a pure function of k: a reference registry stepped by the solver
// alone says where the driver's tick must have put it. `startX` is where the ball begins (a ball that begins inside the volume
// overlaps it on every tick).
struct PassingWorld {
    entt::entity ball{entt::null};
    entt::entity volume{entt::null};
    entt::entity victim{entt::null};
    entt::entity sprite{entt::null};   // a flipbook on the tick's clock: where a layer reads it says whether the sprites ran first
};

PassingWorld buildPassingWorld(entt::registry& registry, float startX, float speed) {
    PassingWorld world;
    EntityIds::Attach(registry);
    world.ball = registry.create();
    registry.emplace<TagComponent>(world.ball, "ball");
    registry.emplace<TransformComponent>(world.ball).position = glm::vec3(startX, 0.0f, 0.0f);
    {
        auto& body = registry.emplace<RigidBodyComponent>(world.ball);
        body.useGravity = false;
        body.velocity = glm::vec3(speed, 0.0f, 0.0f);
    }
    registry.emplace<SphereColliderComponent>(world.ball).radius = 0.5f;
    world.volume = registry.create();
    registry.emplace<TagComponent>(world.volume, "volume");
    registry.emplace<TransformComponent>(world.volume).scale = glm::vec3(4.0f);
    registry.emplace<BoxColliderComponent>(world.volume).isTrigger = true;
    world.victim = registry.create();
    registry.emplace<TagComponent>(world.victim, "victim");
    registry.emplace<TransformComponent>(world.victim).position = glm::vec3(0.0f, 50.0f, 0.0f);
    world.sprite = registry.create();
    registry.emplace<TagComponent>(world.sprite, "sprite");
    registry.emplace<TransformComponent>(world.sprite).position = glm::vec3(0.0f, -50.0f, 0.0f);
    {
        auto& animation = registry.emplace<SpriteAnimationComponent>(world.sprite);
        animation.columns = 4;
        animation.framesPerSecond = 20.0f;
    }
    for (const entt::entity entity : {world.ball, world.volume, world.victim, world.sprite}) EntityIds::Assign(registry, entity);
    TransformSystem::UpdateWorldTransforms(registry);
    return world;
}

// The world of a DriverWorld, built in code instead of read from a scene: the two context pointers the layers read, and Play.
PassingWorld startPassingWorld(DriverWorld& w, float startX, float speed) {
    w.registry.ctx().insert_or_assign<ContactTracker*>(&w.contactTracker);
    w.registry.ctx().insert_or_assign<SceneManager*>(&w.sceneManager);
    return buildPassingWorld(w.registry, startX, speed);
}

size_t trackedEvents(entt::registry& registry, entt::entity entity) {
    const auto* tracker = registry.ctx().find<ContactTracker*>();
    return tracker != nullptr && *tracker != nullptr ? (*tracker)->CountFor(entity) : 0;
}

// ---- the tick's steps, in the app's order -------------------------------------------------------------------------------------

// What the layer and the script read, at each tick they run in. The script cannot read the clock, so its rows are matched to the
// layer's by their order: both run once a tick, the layer first.
struct LayerRow {
    uint64_t tick{0};
    float x{0.0f};
    uint32_t spriteFrame{0};
    uint32_t spriteElapsedBits{0};
    size_t tracked{0};
    size_t delivered{0};
    bool sawDestroyed{false};
    bool sawProbeEvent{false};
    bool emitAccepted{false};
    bool inTick{false};
    bool dialInTick{false};
};
struct ScriptRow {
    float x{0.0f};
    int contacts{0};
    int delivered{0};
};

SupersonicEntity g_orderBall = 0;
SupersonicEntity g_orderVictim = 0;
std::vector<ScriptRow> g_scriptRows;

void orderScript(SupersonicScriptContext* context) {
    ScriptRow row;
    float position[3] = {0.0f, 0.0f, 0.0f};
    context->world->getPosition(context->world->opaque, g_orderBall, position);
    row.x = position[0];
    row.contacts = context->world->contactCount(context->world->opaque, g_orderBall);
    row.delivered = context->events->count(context->events->opaque);
    g_scriptRows.push_back(row);
    // The script asks for the victim's destruction in its fifth run: queued, applied by ApplyPendingCommands inside this tick.
    if (g_scriptRows.size() == 5) context->world->destroyEntity(context->world->opaque, g_orderVictim);
}

// S35: a MovingPlatformComponent is moved ONCE per game tick, BEFORE the solver's steps and inside the tick's physics step: a platform at 1 m/s is 1/60 m further each tick; a crate on
// it, which the solver steps after the platform moved, rides it; and a held tick (the world hold) moves neither. The tick's twenty step names are unchanged (the check of ARCHITECTURE.md 8f
// is `tools/check.sh docs`): the call is a statement inside the physics step's own block.
struct HoldAsker final : EngineLayer {
    uint32_t atTick{0};
    uint32_t ticks{0};
    const char* Name() const override { return "HoldAsker"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        if (clockTick(registry) == atTick) TimeControl::Get(registry).RequestWorldHold(ticks);
    }
};

void testAMovingPlatformIsMovedOncePerTickBeforeThePhysicsStepsAndNotInAHeldTick() {
    restInput();
    DriverWorld w;
    const entt::entity platform = w.registry.create();
    w.registry.emplace<TransformComponent>(platform);
    w.registry.emplace<RigidBodyComponent>(platform).isKinematic = true;
    w.registry.emplace<BoxColliderComponent>(platform).size = glm::vec3(4.0f, 0.5f, 4.0f);
    auto& path = w.registry.emplace<MovingPlatformComponent>(platform);
    path.waypoints = {glm::vec3(0.0f), glm::vec3(100.0f, 0.0f, 0.0f)};
    path.speed = 1.0f;
    const entt::entity crate = w.registry.create();
    w.registry.emplace<TransformComponent>(crate).position = glm::vec3(0.0f, 0.77f, 0.0f);
    w.registry.emplace<RigidBodyComponent>(crate).restitution = 0.0f;
    w.registry.emplace<BoxColliderComponent>(crate);
    // A second crate that is ALREADY resting on the platform (its half-height 0.5 on a top at 0.25): in the first tick the solver finds it touching, so what the platform's surface is doing in that
    // tick is what friction hands it. A platform moved AFTER the solver's steps instead of before them has not been given its velocity yet in tick 1 and hands it nothing.
    const entt::entity sitter = w.registry.create();
    w.registry.emplace<TransformComponent>(sitter).position = glm::vec3(1.5f, 0.75f, 0.0f);
    w.registry.emplace<RigidBodyComponent>(sitter).restitution = 0.0f;
    w.registry.emplace<BoxColliderComponent>(sitter);
    auto holder = std::make_unique<HoldAsker>();
    holder->atTick = 30;
    holder->ticks = 20;
    w.layers.Push(std::move(holder), w.registry);

    legacy::FrameIn in;
    in.deltaTime = 1.0f / 60.0f;
    std::vector<float> platformX;
    float sitterSpeedAfterTickOne = 0.0f;
    for (int frame = 0; frame < 80; ++frame) {
        appFrame(w, in);
        platformX.push_back(w.registry.get<TransformComponent>(platform).position.x);
        if (frame == 0) sitterSpeedAfterTickOne = w.registry.get<RigidBodyComponent>(sitter).velocity.x;
    }
    restInput();
    CHECK_MSG(sitterSpeedAfterTickOne > 0.01f, "the solver of the FIRST tick already sees the platform's surface moving (the platform is moved before the substeps): the crate resting on it has " + std::to_string(sitterSpeedAfterTickOne) + " m/s");
    // The first 30 ticks: 1/60 m each, to float arithmetic, once a tick and not once a solver step (a tick here is one step: the 20 Hz case is test_tilecollision's, through tick()).
    CHECK_MSG(std::fabs(platformX[9] - 10.0f / 60.0f) < 1.0e-4f && std::fabs(platformX[29] - 0.5f) < 2.0e-4f, "the platform is 1/60 m further each tick: x after 10 ticks " + std::to_string(platformX[9]) + ", after 30 " + std::to_string(platformX[29]));
    // The hold was asked for in tick 30 and takes effect on tick 31: twenty ticks in which the platform does not move.
    bool still = true;
    for (int i = 30; i < 50; ++i) still = still && platformX[static_cast<size_t>(i)] == platformX[29];
    CHECK_MSG(still, "a held tick moves no platform: x stays " + std::to_string(platformX[29]) + " for the twenty ticks of the hold");
    CHECK_MSG(platformX[79] > platformX[49] + 0.45f, "and it goes on after: x " + std::to_string(platformX[79]));
    // The crate was stepped after the platform moved: it rode along (within the offset a rider settles into) and did not fall off the back.
    const float offset = w.registry.get<TransformComponent>(crate).position.x - platformX[79];
    CHECK_MSG(std::fabs(offset) < 0.5f && w.registry.get<TransformComponent>(crate).position.y > 0.4f, "the crate rides it: offset " + std::to_string(offset));
}

// HP1: what a layer reads of this tick's projectile hits, each tick it runs in.
struct HitProbe final : EngineLayer {
    std::vector<std::pair<uint64_t, size_t>> rows;   // (clock tick, hits)
    const char* Name() const override { return "HitProbe"; }
    void OnFixedUpdate(entt::registry& registry, float) override { rows.emplace_back(clockTick(registry), ProjectileSystem::Hits(registry).size()); }
};

// HP1: projectiles are moved once a game tick, after the solver's steps and inside the physics step's own block, so a layer of the same tick reads the hits; a held tick (the world hold) moves none and its
// list is empty; and the tick's twenty step names are unchanged.
void testProjectilesMoveInThePhysicsStepAndNotInAHeldTick() {
    restInput();
    DriverWorld w;
    const auto wall = [&w](const glm::vec3& centre) {
        const entt::entity entity = w.registry.create();
        w.registry.emplace<TransformComponent>(entity).position = centre;
        w.registry.emplace<BoxColliderComponent>(entity).size = glm::vec3(0.02f, 1.0f, 1.0f);
    };
    wall(glm::vec3(0.5f, 0.0f, 0.0f));
    wall(glm::vec3(1.2f, 5.0f, 0.0f));
    const auto shoot = [&w](const glm::vec3& from) {
        const entt::entity entity = w.registry.create();
        w.registry.emplace<TransformComponent>(entity).position = from;
        auto& projectile = w.registry.emplace<ProjectileComponent>(entity);
        projectile.velocity = glm::vec3(6.0f, 0.0f, 0.0f);
        projectile.gravityScale = 0.0f;
        projectile.radius = 0.02f;
        return entity;
    };
    // 0.1 m a tick: the near one meets its wall (contact at 0.47) in the fifth tick that moves it, the far one (contact at 1.17) in the twelfth.
    const entt::entity near = shoot(glm::vec3(0.0f));
    const entt::entity far = shoot(glm::vec3(0.0f, 5.0f, 0.0f));
    auto holder = std::make_unique<HoldAsker>();
    holder->atTick = 5;
    holder->ticks = 10;
    auto probe = std::make_unique<HitProbe>();
    HitProbe* read = probe.get();
    w.layers.Push(std::move(holder), w.registry);
    w.layers.Push(std::move(probe), w.registry);

    legacy::FrameIn in;
    in.deltaTime = 1.0f / 60.0f;
    std::vector<float> farX;
    for (int frame = 0; frame < 30; ++frame) {
        appFrame(w, in);
        farX.push_back(w.registry.valid(far) ? w.registry.get<TransformComponent>(far).position.x : -1.0f);
    }
    restInput();
    CHECK_MSG(!w.registry.valid(near) && !w.registry.valid(far), "both are destroyed, by the tick's commands step");
    std::vector<uint64_t> hitTicks;
    for (const auto& [tick, count] : read->rows) {
        if (count != 0) hitTicks.push_back(tick);
        CHECK(count <= 1u);
    }
    // Tick 5 moves the near one into its wall (the hold it asks for starts at tick 6, ten ticks); the far one has moved five times by then and needs seven more: ticks 16 to 22.
    CHECK_MSG(hitTicks == (std::vector<uint64_t>{5u, 22u}), "hits at " + std::to_string(hitTicks.size()) + " ticks, first " + std::to_string(hitTicks.empty() ? 0u : hitTicks.front()) +
                                                                " last " + std::to_string(hitTicks.empty() ? 0u : hitTicks.back()));
    bool still = true;
    for (int i = 5; i < 15; ++i) still = still && farX[static_cast<size_t>(i)] == farX[4];
    CHECK_MSG(still && std::fabs(farX[4] - 0.5f) < 1.0e-4f, "a held tick moves no projectile: x " + std::to_string(farX[4]));
}

// What a layer reads of a tween, each tick it runs in.
struct TweenRow {
    uint64_t tick{0};
    uint32_t xBits{0};
    bool active{false};
    bool finished{false};
};

struct TweenProbe final : EngineLayer {
    entt::entity target{entt::null};
    uint32_t id{0};
    std::vector<TweenRow> rows;
    const char* Name() const override { return "TweenProbe"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        TweenRow row;
        row.tick = clockTick(registry);
        row.xBits = Trace::FloatBits(registry.get<TransformComponent>(target).position.x);
        row.active = TweenSystem::IsActive(registry, target, id);
        row.finished = TweenSystem::IsFinished(registry, target, id);
        rows.push_back(row);
    }
};

void testATweenStepsOnceATickWithTheFlipbooksAndStandsStillInAHeldTick() {
    // S18. The tween's step is inside the sprites step: once a tick, before the layers (the layer of tick k reads the value k updates give, bit
    // for bit), never in a held tick (the layers still run, and read the value the last real tick left), and the tick it completes is
    // the one in which the layer sees `finished`, the next the one in which the tween is gone. The reference is a registry stepped by the tween
    // system alone, once per tick that was not held.
    restInput();
    DriverWorld w;
    const entt::entity target = w.registry.create();
    w.registry.emplace<TransformComponent>(target);
    const float from[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const float to[4] = {60.0f, 0.0f, 0.0f, 0.0f};
    const uint32_t id = TweenSystem::Start(w.registry, target, TweenTarget::Position, Easing::Kind(Easing::Quad, Easing::InOut), from, to, 0.5f, TweenLoop::Once);
    CHECK_EQ(id, 1u);
    auto holder = std::make_unique<HoldAsker>();
    holder->atTick = 10;
    holder->ticks = 5;
    w.layers.Push(std::move(holder), w.registry);
    auto probeOwner = std::make_unique<TweenProbe>();
    TweenProbe* probe = probeOwner.get();
    probe->target = target;
    probe->id = id;
    w.layers.Push(std::move(probeOwner), w.registry);

    entt::registry reference;
    const entt::entity referenceTarget = reference.create();
    reference.emplace<TransformComponent>(referenceTarget);
    TweenSystem::Start(reference, referenceTarget, TweenTarget::Position, Easing::Kind(Easing::Quad, Easing::InOut), from, to, 0.5f, TweenLoop::Once);
    std::vector<TweenRow> expected;
    for (int tick = 1; tick <= 50; ++tick) {
        const bool held = tick >= 11 && tick <= 15;
        if (!held) TweenSystem::Update(reference, 1.0f / 60.0f);
        TweenRow row;
        row.tick = static_cast<uint64_t>(tick);
        row.xBits = Trace::FloatBits(reference.get<TransformComponent>(referenceTarget).position.x);
        row.active = TweenSystem::IsActive(reference, referenceTarget, id);
        row.finished = TweenSystem::IsFinished(reference, referenceTarget, id);
        expected.push_back(row);
    }

    legacy::FrameIn in;
    in.deltaTime = 1.0f / 60.0f;
    for (int frame = 0; frame < 50; ++frame) appFrame(w, in);
    restInput();

    CHECK_MSG(probe->rows.size() == 50, "the layer ran in each of fifty ticks: " + std::to_string(probe->rows.size()));
    if (probe->rows.size() != 50) return;
    bool same = true;
    size_t firstDifference = 0;
    for (size_t k = 0; k < 50 && same; ++k) {
        same = probe->rows[k].xBits == expected[k].xBits && probe->rows[k].active == expected[k].active && probe->rows[k].finished == expected[k].finished;
        if (!same) firstDifference = k + 1;
    }
    CHECK_MSG(same, "the layer reads, in every tick, what the tween system alone gives after that many un-held ticks (first difference at tick " + std::to_string(firstDifference) + ")");
    bool stillWhileHeld = true;
    for (size_t k = 10; k < 15; ++k) stillWhileHeld = stillWhileHeld && probe->rows[k].xBits == probe->rows[9].xBits;
    CHECK_MSG(stillWhileHeld && probe->rows[9].xBits != probe->rows[8].xBits, "a held tick moves nothing: the five ticks of the hold read tick ten's value, which was still on the way");
    size_t finishedTicks = 0;
    for (const TweenRow& row : probe->rows) finishedTicks += row.finished ? 1u : 0u;
    CHECK_MSG(finishedTicks == 1, "`finished` is seen in exactly one tick: " + std::to_string(finishedTicks));
    CHECK_MSG(probe->rows[49].xBits == Trace::FloatBits(60.0f) && !probe->rows[49].active && !probe->rows[49].finished, "after it the entity is on the target and the tween is gone");
    CHECK_MSG(!w.registry.all_of<TweenComponent>(target), "and so is its component, so the entity hashes as before");
}

// What a layer reads of the sprite events, each tick it runs in: the names of this tick's list, in order.
struct SpriteEventProbe final : EngineLayer {
    std::vector<std::string> rows;
    const char* Name() const override { return "SpriteEventProbe"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        std::string joined;
        if (const AnimationEvents* events = FindAnimationEvents(registry)) {
            for (const AnimationEvent& event : events->sprite) joined += (event.kind == AnimationEvent::SpriteFinished ? std::string("END") : event.name) + ",";
        }
        rows.push_back(joined);
    }
};

void testSpriteEventsAreThisTicksAndAHeldTickHasNone() {
    // S18. The pass runs in the sprites step before the layers: the layer of tick k reads the events of the step that took the flipbook to its
    // tick-k cell, never the previous tick's and (the pass is skipped, the list cleared) nothing in a held tick. The reference steps the same
    // flipbook with the pass and the system alone, calling Clear for the ticks the world was held.
    restInput();
    DriverWorld w;
    const entt::entity sprite = w.registry.create();
    w.registry.emplace<TransformComponent>(sprite);
    {
        auto& animation = w.registry.emplace<SpriteAnimationComponent>(sprite);
        animation.columns = 4;
        animation.framesPerSecond = 60.0f;
        animation.loop = false;
        SpriteEventsComponent track;
        track.events = {{1, "one"}, {2, "two"}, {3, "three"}};
        w.registry.emplace<SpriteEventsComponent>(sprite, std::move(track));
    }
    auto holder = std::make_unique<HoldAsker>();
    holder->atTick = 1;
    holder->ticks = 3;
    w.layers.Push(std::move(holder), w.registry);
    auto probeOwner = std::make_unique<SpriteEventProbe>();
    SpriteEventProbe* probe = probeOwner.get();
    w.layers.Push(std::move(probeOwner), w.registry);

    entt::registry reference;
    {
        const entt::entity e = reference.create();
        auto& animation = reference.emplace<SpriteAnimationComponent>(e);
        animation.columns = 4;
        animation.framesPerSecond = 60.0f;
        animation.loop = false;
        SpriteEventsComponent track;
        track.events = {{1, "one"}, {2, "two"}, {3, "three"}};
        reference.emplace<SpriteEventsComponent>(e, std::move(track));
    }
    std::vector<std::string> expected;
    for (int tick = 1; tick <= 12; ++tick) {
        const bool held = tick >= 2 && tick <= 4;
        if (held) {
            SpriteEvents::Clear(reference);
        } else {
            SpriteEvents::Collect(reference, 1.0f / 60.0f);
            SpriteAnimationSystem::Update(reference, 1.0f / 60.0f);
        }
        std::string joined;
        if (const AnimationEvents* events = FindAnimationEvents(reference)) {
            for (const AnimationEvent& event : events->sprite) joined += (event.kind == AnimationEvent::SpriteFinished ? std::string("END") : event.name) + ",";
        }
        expected.push_back(joined);
    }
    legacy::FrameIn in;
    in.deltaTime = 1.0f / 60.0f;
    for (int frame = 0; frame < 12; ++frame) appFrame(w, in);
    restInput();

    CHECK_MSG(probe->rows.size() == 12, "the layer ran in each of twelve ticks");
    if (probe->rows.size() != 12) return;
    CHECK_MSG(probe->rows == expected, "the layer reads, every tick, what the pass and the system alone give (held ticks empty)");
    CHECK_MSG(probe->rows[0] == "one," && probe->rows[1].empty() && probe->rows[2].empty() && probe->rows[3].empty() && probe->rows[4] == "two,",
              "tick 1 entered cell 1; the three held ticks have none; tick 5 enters cell 2");
    CHECK_MSG(probe->rows[5] == "three," && probe->rows[6] == "END,", "then 3, and the tick after the last cell's period the run finishes");
}

// What a layer sees of the effects an animation event made: how many entities tagged "Spark" exist when it runs, each tick.
struct SparkCountProbe final : EngineLayer {
    std::vector<int> rows;
    const char* Name() const override { return "SparkCountProbe"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        int count = 0;
        for (const auto entity : registry.view<TagComponent>()) count += registry.get<TagComponent>(entity).tag == "Spark" ? 1 : 0;
        rows.push_back(count);
    }
};

void testASpriteEventNamedFxMakesItsEffectInTheTicksCommandsAndAHeldTickMakesNone() {
    // S27, step 4. The glue is the sprites block's last statement: an event `fx:<prefab>` of tick k queues a spawn that tick k's `commands` step applies, so the
    // layer of tick k + 1 sees the effect and the layer of tick k does not; and a held tick runs none of the block, so it makes nothing. The flipbook enters cell 1
    // on tick 1 and cell 2 on tick 5 (ticks 2 to 4 are held), each cell naming the effect once.
    const std::string prefabPath = "test_simdriver_glue_spark.prefab";
    std::remove(prefabPath.c_str());
    {
        entt::registry source;
        const entt::entity root = source.create();
        source.emplace<TagComponent>(root, "Spark");
        source.emplace<TransformComponent>(root);
        CHECK_MSG(PrefabSerializer::SavePrefab(source, root, prefabPath).ok, "the effect's prefab is written");
    }
    restInput();
    DriverWorld w;
    const entt::entity sprite = w.registry.create();
    w.registry.emplace<TransformComponent>(sprite).position = glm::vec3(3.0f, 0.0f, 0.0f);
    {
        auto& animation = w.registry.emplace<SpriteAnimationComponent>(sprite);
        animation.columns = 4;
        animation.framesPerSecond = 60.0f;
        animation.loop = false;
        SpriteEventsComponent track;
        track.events = {{1, "fx:" + prefabPath}, {2, "fx:" + prefabPath}, {3, "fx_not_a_prefix"}};
        w.registry.emplace<SpriteEventsComponent>(sprite, std::move(track));
    }
    auto holder = std::make_unique<HoldAsker>();
    holder->atTick = 1;
    holder->ticks = 3;
    w.layers.Push(std::move(holder), w.registry);
    auto probeOwner = std::make_unique<SparkCountProbe>();
    SparkCountProbe* probe = probeOwner.get();
    w.layers.Push(std::move(probeOwner), w.registry);

    legacy::FrameIn in;
    in.deltaTime = 1.0f / 60.0f;
    for (int frame = 0; frame < 9; ++frame) appFrame(w, in);
    restInput();
    std::remove(prefabPath.c_str());

    CHECK_MSG(probe->rows.size() == 9, "the layer ran in each of nine ticks");
    if (probe->rows.size() != 9) return;
    const std::vector<int> expected = {0, 1, 1, 1, 1, 2, 2, 2, 2};
    CHECK_MSG(probe->rows == expected, "tick 1's layer sees none, tick 2's sees the effect tick 1 made, the held ticks add none, tick 5 enters cell 2 and tick 6's layer sees two");
    int effects = 0;
    glm::vec3 where(0.0f);
    for (const auto entity : w.registry.view<TagComponent>()) {
        if (w.registry.get<TagComponent>(entity).tag != "Spark") continue;
        ++effects;
        where = w.registry.get<TransformComponent>(entity).position;
    }
    CHECK_MSG(effects == 2 && where == glm::vec3(3.0f, 0.0f, 0.0f), "two effects, at the flipbook entity's position");
}

struct OrderProbe final : EngineLayer {
    std::vector<LayerRow> rows;
    std::vector<bool> updateEmitAccepted;
    std::vector<bool> updateInTick;
    std::vector<bool> updateDialInTick;
    entt::entity ball{entt::null};
    entt::entity sprite{entt::null};
    const char* Name() const override { return "OrderProbe"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        LayerRow row;
        row.tick = clockTick(registry);
        row.x = registry.get<TransformComponent>(ball).position.x;
        row.spriteFrame = registry.get<SpriteAnimationComponent>(sprite).frame;
        row.spriteElapsedBits = Trace::FloatBits(registry.get<SpriteAnimationComponent>(sprite).elapsed);
        row.tracked = trackedEvents(registry, ball);
        const auto& current = EventQueue::Current(registry);
        row.delivered = current.size();
        for (const EventQueue::Event& event : current) {
            row.sawDestroyed = row.sawDestroyed || event.kind == EventQueue::kEntityDestroyed;
            row.sawProbeEvent = row.sawProbeEvent || (event.kind == EventQueue::kUser && event.name == EventQueue::NameId("order_probe"));
        }
        row.inTick = EventQueue::InTick(registry);
        row.dialInTick = TimeControl::Get(registry).inTick;
        if (row.tick == 3) {
            EventQueue::Event event{};
            event.name = EventQueue::NameId("order_probe");
            row.emitAccepted = EventQueue::Emit(registry, event);
        }
        rows.push_back(row);
    }
    void OnUpdate(entt::registry& registry, float) override {
        EventQueue::Event event{};
        event.name = EventQueue::NameId("order_probe_late");
        updateEmitAccepted.push_back(EventQueue::Emit(registry, event));
        updateInTick.push_back(EventQueue::InTick(registry));
        updateDialInTick.push_back(TimeControl::Get(registry).inTick);
    }
};

void testATickRunsItsStepsInTheAppsOrder() {
    // The tick's order, as the layer and a script read it. Physics comes first: the layer sees the ball where k solver steps put
    // it (a reference registry stepped by the solver alone), and the clock has already counted the tick. The layer reads the
    // tracker as of THIS tick, as the script does (S1: the fold of the contacts into it comes before the layers). Events
    // emitted in tick k are delivered in tick k+1, and the layer may emit (the queue is open). A script's queued destroy is applied
    // inside the tick that asked and its ENTITY_DESTROYED reaches the NEXT tick's layer. After the tick, the queue is closed: Emit
    // from OnUpdate is refused and the dial is not in a tick. (S6 recorded that "EndTick removed" was caught by no gate; the K
    // column of the corpus is one, and this is the other.)
    restInput();
    ScriptRegistry::Get().Register("SimDriverOrderProbe", &orderScript, ScriptRegistry::Origin::Plugin);
    DriverWorld w;
    const PassingWorld world = startPassingWorld(w, -3.0f, 3.0f);
    const entt::entity scripted = w.registry.create();
    w.registry.emplace<TagComponent>(scripted, "scripted");
    w.registry.emplace<TransformComponent>(scripted);
    w.registry.emplace<ScriptComponent>(scripted).scriptName = "SimDriverOrderProbe";
    EntityIds::Assign(w.registry, scripted);
    g_orderBall = ScriptEngine::TokenOf(w.registry, world.ball);
    g_orderVictim = ScriptEngine::TokenOf(w.registry, world.victim);
    g_scriptRows.clear();

    auto probeOwner = std::make_unique<OrderProbe>();
    OrderProbe* probe = probeOwner.get();
    probe->ball = world.ball;
    probe->sprite = world.sprite;
    w.layers.Push(std::move(probeOwner), w.registry);

    // The reference: the same ball and trigger, stepped by the solver alone, one step per tick, and the same flipbook, stepped by the
    // sprite system alone.
    entt::registry reference;
    const PassingWorld referenceWorld = buildPassingWorld(reference, -3.0f, 3.0f);
    std::vector<float> referenceX;
    std::vector<std::pair<uint32_t, uint32_t>> referenceSprite;
    for (int step = 0; step < 40; ++step) {
        PhysicsSystem::Update(reference, 1.0f / 60.0f);
        SpriteAnimationSystem::Update(reference, 1.0f / 60.0f);
        referenceX.push_back(reference.get<TransformComponent>(referenceWorld.ball).position.x);
        const auto& animation = reference.get<SpriteAnimationComponent>(referenceWorld.sprite);
        referenceSprite.emplace_back(animation.frame, Trace::FloatBits(animation.elapsed));
    }

    legacy::FrameIn in;
    in.deltaTime = 1.0f / 60.0f;
    bool victimAliveBeforeTheFifth = true;
    bool victimGoneAfterTheFifth = false;
    for (int frame = 0; frame < 40; ++frame) {
        appFrame(w, in);
        if (frame == 3) victimAliveBeforeTheFifth = w.registry.valid(world.victim);
        if (frame == 4) victimGoneAfterTheFifth = !w.registry.valid(world.victim);
    }
    ScriptRegistry::Get().UnregisterPluginScripts();
    restInput();

    CHECK_MSG(probe->rows.size() == 40 && g_scriptRows.size() == 40, "a layer row and a script row for each of the forty ticks: " + std::to_string(probe->rows.size()) +
                                                                          " and " + std::to_string(g_scriptRows.size()));
    if (probe->rows.size() != 40 || g_scriptRows.size() != 40) return;

    bool ticksCounted = true;
    bool physicsFirst = true;
    bool spritesFirst = true;
    bool scriptSawTheLayersWorld = true;
    for (size_t k = 0; k < 40; ++k) {
        ticksCounted = ticksCounted && probe->rows[k].tick == k + 1;
        physicsFirst = physicsFirst && probe->rows[k].x == referenceX[k];
        spritesFirst = spritesFirst && probe->rows[k].spriteFrame == referenceSprite[k].first &&
                       probe->rows[k].spriteElapsedBits == referenceSprite[k].second;
        scriptSawTheLayersWorld = scriptSawTheLayersWorld && g_scriptRows[k].x == probe->rows[k].x;
    }
    CHECK_MSG(ticksCounted, "the clock has already counted the tick when the layer runs: tick k reads k");
    CHECK_MSG(physicsFirst, "physics runs BEFORE the layer: the layer sees the ball where k solver steps put it, bit for bit");
    CHECK_MSG(spritesFirst, "the sprite flipbooks run BEFORE the layer too (a game that reads a sprite's frame in its own FixedUpdate reads this tick's): the layer sees the frame and the carried time k updates give, bit for bit (M1)");
    CHECK_MSG(scriptSawTheLayersWorld, "and the script, later in the same tick, reads the same position");

    // The tracker: since S1 the layer and the script read the SAME tick's fold. The contact fold, the debug view's copy and the tracker stand above the layers; before it
    // the layer read what the PREVIOUS tick's fold left (a tick behind the script of its own tick), which the frozen transcription still does (see compareRuns).
    size_t firstContact = 0;
    for (size_t k = 0; k < 40 && firstContact == 0; ++k) {
        if (g_scriptRows[k].contacts > 0) firstContact = k + 1;
    }
    CHECK_MSG(firstContact > 1, "the ball reaches the volume during the run (the script sees its first contact at tick " + std::to_string(firstContact) + ")");
    if (firstContact > 1) {
        CHECK_MSG(probe->rows[firstContact - 2].tracked == 0, "the layer sees nothing the tick before the first contact");
        CHECK_MSG(probe->rows[firstContact - 1].tracked > 0,
                  "the layer SEES this tick's contact: the tracker is updated before the layers (S1: it was a tick later, after them, by the fold)");
        bool sameTick = true;
        for (size_t k = 0; k < 40; ++k) sameTick = sameTick && probe->rows[k].tracked == static_cast<size_t>(g_scriptRows[k].contacts);
        CHECK_MSG(sameTick, "for every tick, the layer's tracker is the script's of the same tick");
    }

    // The event queue: opened before the layers, closed after the commands.
    CHECK_MSG(probe->rows[2].emitAccepted, "Emit is legal in the layer (tick 3)");
    CHECK_MSG(!probe->rows[2].sawProbeEvent && probe->rows[2].delivered == 0 && probe->rows[3].sawProbeEvent,
              "an event emitted in tick 3 is not in tick 3's delivery and is in tick 4's");
    CHECK_MSG(probe->rows[2].inTick && probe->rows[2].dialInTick, "the queue is open and the dial is in a tick while the layer runs");
    CHECK_MSG(g_scriptRows[3].delivered == 1, "and the script of tick 4 is delivered the same event");
    CHECK_MSG(victimAliveBeforeTheFifth && victimGoneAfterTheFifth, "a script's queued destroy is applied inside the tick that asked (alive after tick 4, gone after tick 5)");
    CHECK_MSG(!probe->rows[4].sawDestroyed && probe->rows[5].sawDestroyed,
              "ENTITY_DESTROYED, emitted by the commands of tick 5, reaches the layer of tick 6 and not of tick 5");
    // One OnUpdate a frame (a frame whose OnUpdate never ran has no row, and the case must FAIL on that and not index past the end).
    bool closedAfterwards = probe->updateEmitAccepted.size() == 40 && probe->updateInTick.size() == 40 && probe->updateDialInTick.size() == 40;
    for (size_t frame = 0; closedAfterwards && frame < 40; ++frame) {
        closedAfterwards = !probe->updateEmitAccepted[frame] && !probe->updateInTick[frame] && !probe->updateDialInTick[frame];
    }
    CHECK_MSG(closedAfterwards, "after the tick the queue is closed (Emit from OnUpdate is refused) and the dial is out of the tick, on every frame");
}

// ---- the input latches ----------------------------------------------------------------------------------------------------------

struct LatchRow {
    uint64_t tick{0};
    bool pressed{false};
    glm::vec2 mouse{0.0f};
    bool clicked{false};
};
struct LatchProbe final : EngineLayer {
    entt::entity button{entt::null};
    std::vector<LatchRow> rows;
    std::vector<glm::vec2> mouseAfterTheTick;   // what OnUpdate reads: the tick's latched movement, once the tick is over
    const char* Name() const override { return "LatchProbe"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        LatchRow row;
        row.tick = clockTick(registry);
        row.pressed = Input::TickWasPressed("Fire");
        row.mouse = Input::TickMouseDelta();
        row.clicked = registry.get<UIButtonComponent>(button).clickedThisTick;
        rows.push_back(row);
    }
    void OnUpdate(entt::registry&, float) override { mouseAfterTheTick.push_back(Input::TickMouseDelta()); }
};

void testTheInputLatchesHandOneTickEachEdge() {
    // The only gates on Input::BeginTickInput, UIInput::BeginTickClicks, their order against RecordingSession::Step, and
    // Input::EndReplayedTick: no corpus scene reads input inside a tick (M4, M20 and M21). A press, a mouse movement and a UI click
    // are made between frames; the FIRST tick that asks gets each edge and no other does. A frame that runs no tick keeps them for
    // the next tick that asks; a frame that runs two hands them to the first only. They are recorded in the tick that read them
    // (the two latches run BEFORE the capture), and a replay hands the same tick the same edge, with the live devices at rest.
    const fs::path file = scratchDirectory() / "latches.replay";
    std::error_code ec;
    fs::remove(file, ec);
    std::vector<LatchRow> recorded;
    {
        restInput();
        Input::BindActionKey("Fire", Key::Space);
        pressAndMove(false, 10.0f);   // an action seen for the first time is seeded with what it reads: this is the first look
        Input::BeginTickInput();
        Input::DiscardPendingTickInput();

        DriverWorld w;
        if (!startDriverWorld(w, kMainScene, {"", file.string()})) {
            CHECK_MSG(false, "the latch world starts: " + w.error);
            restInput();
            return;
        }
        const entt::entity button = w.registry.create();
        w.registry.emplace<UIButtonComponent>(button);
        EntityIds::Assign(w.registry, button);
        auto probeOwner = std::make_unique<LatchProbe>();
        LatchProbe* probe = probeOwner.get();
        probe->button = button;
        w.layers.Push(std::move(probeOwner), w.registry);

        legacy::FrameIn none;
        none.deltaTime = 0.005f;     // no tick is owed
        legacy::FrameIn one;
        one.deltaTime = 1.0f / 60.0f;
        legacy::FrameIn two;
        two.deltaTime = 1.0f / 30.0f;

        // Frame 0: a press and a movement, and a frame that runs NO tick: the edges wait.
        pressAndMove(true, 25.0f);
        appFrame(w, none);
        CHECK_MSG(probe->rows.empty(), "a frame of 0.005 s runs no tick (the premise of this case)");
        // Frame 1: the press is released (an edge of its own), and one tick runs: it is handed what waited.
        pressAndMove(false, 25.0f);
        appFrame(w, one);
        CHECK_MSG(probe->rows.size() == 1 && probe->rows[0].pressed, "the tick of the next frame is handed the press the frame before it could not");
        CHECK_MSG(probe->rows.size() == 1 && probe->rows[0].mouse.x == 15.0f && probe->rows[0].mouse.y == 0.0f,
                  "and the movement since the last tick asked, whole (15 pixels)");
        // Frame 2: a fresh press, a movement and a click, and TWO ticks: the first tick takes all three, the second none.
        w.registry.get<UIButtonComponent>(button).clickPending = true;
        pressAndMove(true, 40.0f);
        appFrame(w, two);
        CHECK_MSG(probe->rows.size() == 3, "a frame of 1/30 s runs two ticks");
        if (probe->rows.size() == 3) {
            CHECK_MSG(probe->rows[1].pressed && probe->rows[1].mouse.x == 15.0f && probe->rows[1].clicked,
                      "the first tick of a frame is handed the press, the movement and the click");
            CHECK_MSG(!probe->rows[2].pressed && probe->rows[2].mouse == glm::vec2(0.0f) && !probe->rows[2].clicked,
                      "the second tick of the same frame is handed none of them: an edge reaches one tick");
        }
        recorded = probe->rows;
        std::ostringstream said;
        w.session->Finish(w.registry, file.string(), said);
    }
    restInput();

    // THE REPLAY, with the devices at rest: tick 1 is handed the press, tick 2 the movement and the click, tick 3 nothing.
    const InputRecording loaded = InputRecording::Load(file.string());
    CHECK_MSG(loaded.ok && loaded.ticks.size() == 3, "the recording holds three ticks: " + loaded.error);
    {
        Input::BindActionKey("Fire", Key::Space);
        pressAndMove(false, 10.0f);
        Input::BeginTickInput();
        Input::DiscardPendingTickInput();
        DriverWorld w;
        if (!startDriverWorld(w, kMainScene, {file.string(), ""})) {
            CHECK_MSG(false, "the replay world starts: " + w.error);
            restInput();
            return;
        }
        const entt::entity button = w.registry.create();
        w.registry.emplace<UIButtonComponent>(button);
        EntityIds::Assign(w.registry, button);
        auto probeOwner = std::make_unique<LatchProbe>();
        LatchProbe* probe = probeOwner.get();
        probe->button = button;
        w.layers.Push(std::move(probeOwner), w.registry);
        legacy::FrameIn one;
        one.deltaTime = 1.0f / 60.0f;
        for (int frame = 0; frame < 3; ++frame) appFrame(w, one);
        CHECK_MSG(probe->rows.size() == 3, "three ticks replayed");
        if (probe->rows.size() == 3 && recorded.size() == 3) {
            for (size_t k = 0; k < 3; ++k) {
                CHECK_MSG(probe->rows[k].tick == recorded[k].tick && probe->rows[k].pressed == recorded[k].pressed &&
                              probe->rows[k].mouse == recorded[k].mouse && probe->rows[k].clicked == recorded[k].clicked,
                          "tick " + std::to_string(k + 1) + " of the replay is handed the press, the movement and the click the SAME tick read when it was recorded");
            }
            CHECK_MSG(recorded[0].pressed && recorded[1].pressed && !recorded[2].pressed && recorded[0].mouse.x == 15.0f &&
                          recorded[1].mouse.x == 15.0f && recorded[2].mouse == glm::vec2(0.0f) && !recorded[0].clicked && recorded[1].clicked &&
                          !recorded[2].clicked,
                      "(and what was recorded is what the recording run's ticks read: the press in ticks 1 and 2, the click in tick 2)");
        }
        bool restAfterwards = true;
        for (const glm::vec2& delta : probe->mouseAfterTheTick) restAfterwards = restAfterwards && delta == glm::vec2(0.0f);
        CHECK_MSG(restAfterwards, "a replayed tick's movement is not left standing for the frame's own code: TickMouseDelta reads zero in OnUpdate (EndReplayedTick)");
        CHECK_MSG(!w.session->Diverged(), "and the replay reproduces what it recorded");
    }
    restInput();
}

// ---- a scene replaced before the frame's first tick (the probe; the case is PreSimulate's, below, with the frame's other phases) -----

struct AnnounceProbe final : EngineLayer {
    std::vector<std::string> log;
    const char* Name() const override { return "AnnounceProbe"; }
    void OnSceneChanged(entt::registry&) override { log.push_back("scene"); }
    void OnFixedUpdate(entt::registry&, float) override { log.push_back("tick"); }
};

// ---- the tracker sees one tick's contacts, whatever the frame ran ------------------------------------------------------------

// How many Enter, Stay and Exit events the tracker holds for one entity, read through the registry as a layer reads them.
std::array<int, 3> trackerPhases(entt::registry& registry, entt::entity entity) {
    std::array<int, 3> counts{0, 0, 0};
    const auto* tracker = registry.ctx().find<ContactTracker*>();
    if (tracker != nullptr && *tracker != nullptr) {
        if (const auto* events = (*tracker)->For(entity)) {
            for (const ContactTracker::Event& event : *events) {
                if (event.phase == ContactTracker::Phase::Enter) ++counts[0];
                if (event.phase == ContactTracker::Phase::Stay) ++counts[1];
                if (event.phase == ContactTracker::Phase::Exit) ++counts[2];
            }
        }
    }
    return counts;
}

struct TrackerProbe final : EngineLayer {
    entt::entity ball{entt::null};
    std::vector<std::array<int, 3>> before;   // [tick - 1]: Enter, Stay, Exit as the tracker held them when this tick began
    const char* Name() const override { return "TrackerProbe"; }
    void OnFixedUpdate(entt::registry& registry, float) override { before.push_back(trackerPhases(registry, ball)); }
};

// S1: the tick hands the tracker the pairs the solver saw coming, so an Enter says how fast the pair was closing BEFORE the solver braked it.
// A restitution-0 ball dropped on a restitution-0 floor is braked to the gap in the step before it touches, so the first overlap reads a speed of a few
// tenths of a metre a second against an impact of 7.7; the tracker keeps the larger. At a tick of 1/60 (one solver step a tick) and at 1/20 (three: the
// approaching list of every substep is kept, the last included, which the contacts' last substep is not until the fold). And at 1/240 and 1/480 from the heights where
// the memory of a fixed 32 ticks was forgotten before the ball landed (the review's probe, test_physics's sweep): the driver tells the tracker the tick's length, so the
// window is half a second and not 32 ticks (SetTickSeconds, the same place as SetSortedExits).
void testTheTickHandsTheTrackerThePairsTheSolverSawComing() {
    struct Drop {
        float tickLength;
        float height;
        int memoryTicks;
    };
    for (const Drop drop : {Drop{1.0f / 60.0f, 3.0f, 32}, Drop{1.0f / 20.0f, 3.0f, 32}, Drop{1.0f / 240.0f, 40.6f, 120}, Drop{1.0f / 480.0f, 20.8f, 240}, Drop{1.0f / 480.0f, 11.8f, 240}}) {
        const float tickLength = drop.tickLength;
        restInput();
        DriverWorld w;
        w.registry.ctx().insert_or_assign<ContactTracker*>(&w.contactTracker);
        w.registry.ctx().insert_or_assign<SceneManager*>(&w.sceneManager);
        EntityIds::Attach(w.registry);
        const entt::entity floor = w.registry.create();
        w.registry.emplace<TransformComponent>(floor).position = glm::vec3(0.0f, -0.5f, 0.0f);
        w.registry.get<TransformComponent>(floor).scale = glm::vec3(40.0f, 1.0f, 40.0f);
        w.registry.emplace<BoxColliderComponent>(floor);
        w.registry.emplace<PhysicsMaterialComponent>(floor).restitution = 0.0f;
        const entt::entity ball = w.registry.create();
        w.registry.emplace<TransformComponent>(ball).position = glm::vec3(0.0f, 0.5f + drop.height, 0.0f);
        {
            auto& body = w.registry.emplace<RigidBodyComponent>(ball);
            body.restitution = 0.0f;
            body.allowSleep = false;
        }
        w.registry.emplace<SphereColliderComponent>(ball).radius = 0.5f;
        EntityIds::Assign(w.registry, floor);
        EntityIds::Assign(w.registry, ball);
        w.registry.ctx().emplace<SimulationClock>().fixedDelta = tickLength;

        legacy::FrameIn in;
        in.deltaTime = tickLength;
        float entered = -1.0f;
        for (int frame = 0; frame < static_cast<int>(4.0f / tickLength) && entered < 0.0f; ++frame) {
            appFrame(w, in);
            if (const auto* events = w.contactTracker.For(ball)) {
                for (const auto& event : *events) {
                    if (event.phase == ContactTracker::Phase::Enter && event.other == floor) entered = event.approachSpeed;
                }
            }
        }
        restInput();
        const float truth = std::sqrt(2.0f * 9.81f * drop.height);
        CHECK_MSG(entered > 0.0f, "the ball landed and the tracker reported its Enter (tick " + std::to_string(tickLength) + ")");
        CHECK_MSG(std::fabs(entered - truth) < 0.06f * truth,
                  "the Enter carries the speed from before the brake: " + std::to_string(entered) + " against " + std::to_string(truth) + " (tick " + std::to_string(tickLength) + ", from " +
                      std::to_string(drop.height) + " m)");
        CHECK_MSG(w.contactTracker.ApproachMemoryTicks() == drop.memoryTicks,
                  "the driver told the tracker the tick's length: a window of " + std::to_string(w.contactTracker.ApproachMemoryTicks()) + " ticks, not " + std::to_string(drop.memoryTicks) +
                      " (tick " + std::to_string(tickLength) + ")");
    }
}

// A layer that puts the mover back at the start of a slow approach once the fast one is over (a teleport and a velocity, written from the layers' own step).
struct SlowSecondApproach final : EngineLayer {
    entt::entity mover{entt::null};
    uint64_t at{0};
    const char* Name() const override { return "SlowSecondApproach"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        if (clockTick(registry) != at) return;
        registry.get<TransformComponent>(mover).position = glm::vec3(8.2f, 0.0f, 0.0f);
        registry.get<RigidBodyComponent>(mover).velocity = glm::vec3(1.0f, 0.0f, 0.0f);
    }
};

// S1: the approaching list is the TICK's, cleared with the physics step, and not the run's. A body passes through a trigger at 30 m/s (it is on the approaching list for a
// tick on the way in); long after it has gone, it is put back at the start of a slow approach and enters again at 1 m/s. The second Enter must say about 1, not the 30
// of the first: a list that kept the old records would renew the first approach's memory for ever.
void testTheApproachingListBelongsToTheTickThatMadeIt() {
    restInput();
    DriverWorld w;
    w.registry.ctx().insert_or_assign<ContactTracker*>(&w.contactTracker);
    w.registry.ctx().insert_or_assign<SceneManager*>(&w.sceneManager);
    EntityIds::Attach(w.registry);
    const entt::entity zone = w.registry.create();
    w.registry.emplace<TransformComponent>(zone).position = glm::vec3(10.0f, 0.0f, 0.0f);
    w.registry.get<TransformComponent>(zone).scale = glm::vec3(2.0f);
    w.registry.emplace<BoxColliderComponent>(zone).isTrigger = true;
    const entt::entity mover = w.registry.create();
    w.registry.emplace<TransformComponent>(mover).position = glm::vec3(7.6f, 0.0f, 0.0f);
    {
        auto& body = w.registry.emplace<RigidBodyComponent>(mover);
        body.useGravity = false;
        body.allowSleep = false;
        body.velocity = glm::vec3(30.0f, 0.0f, 0.0f);
    }
    w.registry.emplace<BoxColliderComponent>(mover);
    EntityIds::Assign(w.registry, zone);
    EntityIds::Assign(w.registry, mover);
    auto layerOwner = std::make_unique<SlowSecondApproach>();
    layerOwner->mover = mover;
    layerOwner->at = 30;
    w.layers.Push(std::move(layerOwner), w.registry);

    legacy::FrameIn in;
    in.deltaTime = 1.0f / 60.0f;
    std::vector<float> enters;
    for (int frame = 0; frame < 120; ++frame) {
        appFrame(w, in);
        if (const auto* events = w.contactTracker.For(mover)) {
            for (const auto& event : *events) {
                if (event.phase == ContactTracker::Phase::Enter && event.other == zone) enters.push_back(event.approachSpeed);
            }
        }
    }
    restInput();
    CHECK_MSG(enters.size() == 2, "the mover enters the zone twice, fast and then slowly: " + std::to_string(enters.size()));
    if (enters.size() != 2) return;
    CHECK_MSG(enters[0] > 20.0f, "the first Enter reads the speed it came at: " + std::to_string(enters[0]));
    CHECK_MSG(enters[1] < 5.0f, "the second reads its own slow approach, not the first's memory: " + std::to_string(enters[1]));
}

// A layer that records, every tick, what the tracker says of one entity and how many Stay and Exit events it holds for ANY entity, and asks for another scene on one tick.
struct LoadOnATick final : EngineLayer {
    struct Row {
        uint64_t tick{0};
        std::array<int, 3> ball{0, 0, 0};
        int stayOrExitAnywhere{0};
        size_t trackedEntities{0};
    };
    entt::entity ball{entt::null};
    uint64_t at{0};
    std::string scene;
    std::vector<Row> rows;
    const char* Name() const override { return "LoadOnATick"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        Row row;
        row.tick = clockTick(registry);
        row.ball = trackerPhases(registry, ball);
        if (const auto* tracker = registry.ctx().find<ContactTracker*>(); tracker != nullptr && *tracker != nullptr) {
            row.trackedEntities = (*tracker)->TrackedEntityCount();
            for (const entt::entity entity : registry.view<TransformComponent>()) {
                if (const auto* events = (*tracker)->For(entity)) {
                    for (const ContactTracker::Event& event : *events) row.stayOrExitAnywhere += event.phase == ContactTracker::Phase::Enter ? 0 : 1;
                }
            }
        }
        rows.push_back(row);
        if (row.tick == at) registry.ctx().get<SceneManager*>()->RequestLoad(scene);
    }
};

// S1 (review): the tracker moved above the layers, and a load is applied at the end of the frame the tick asked for it in. The boundary between the two was held only by worlds
// in which nothing touched at the load (the corpus's K13 and K22 read 0/0/0/0 on the last tick before theirs, and compareRuns does not compare the tracker column in a world
// that replaces its scene). Here a pair IS touching on the tick that asks for the load: the layer that asks reads that tick's events (a Stay, the pair having entered three
// ticks before), the load clears the tracker after the frame, and the first tick of the new scene delivers no Stay and no Exit for anything the old scene had: what was
// touching in the level just left is not touching in this one.
void testALoadAskedForOnATickWithAPairTouchingKeepsThatTicksEventsAndClearsTheRestAfter() {
    restInput();
    DriverWorld w;
    w.registry.ctx().insert_or_assign<ContactTracker*>(&w.contactTracker);
    w.registry.ctx().insert_or_assign<SceneManager*>(&w.sceneManager);
    EntityIds::Attach(w.registry);
    const entt::entity floor = w.registry.create();
    w.registry.emplace<TransformComponent>(floor).position = glm::vec3(0.0f, -0.5f, 0.0f);
    w.registry.get<TransformComponent>(floor).scale = glm::vec3(40.0f, 1.0f, 40.0f);
    w.registry.emplace<BoxColliderComponent>(floor);
    const entt::entity ball = w.registry.create();
    w.registry.emplace<TransformComponent>(ball).position = glm::vec3(0.0f, 0.48f, 0.0f);   // 0.02 into the floor: touching from the first step
    w.registry.emplace<RigidBodyComponent>(ball).allowSleep = false;
    w.registry.emplace<SphereColliderComponent>(ball).radius = 0.5f;
    EntityIds::Assign(w.registry, floor);
    EntityIds::Assign(w.registry, ball);
    auto probeOwner = std::make_unique<LoadOnATick>();
    LoadOnATick* probe = probeOwner.get();
    probe->ball = ball;
    probe->at = 4;
    probe->scene = kParented;
    w.layers.Push(std::move(probeOwner), w.registry);

    legacy::FrameIn in;
    in.deltaTime = 1.0f / 60.0f;
    for (int frame = 0; frame < 4; ++frame) appFrame(w, in);
    CHECK_MSG(probe->rows.size() == 4, "the premise: four ticks ran, one a frame: " + std::to_string(probe->rows.size()));
    if (probe->rows.size() != 4) {
        restInput();
        return;
    }
    const std::array<int, 3> kEnterOnly{1, 0, 0};
    const std::array<int, 3> kStayOnly{0, 1, 0};
    const std::array<int, 3> kNothing{0, 0, 0};
    CHECK_MSG(probe->rows[0].ball == kEnterOnly, "the pair enters on the first tick");
    CHECK_MSG(probe->rows[3].tick == 4 && probe->rows[3].ball == kStayOnly,
              "and on the tick that asks for the load, the layer that asks reads THAT tick's events: a Stay (the tracker is above the layers)");
    CHECK_MSG(!w.sceneManager.HasPending() && findByTag(w.registry, "parent") != entt::null,
              "the load was applied at the end of that frame: the new scene is in and nothing is pending");
    CHECK_MSG(w.contactTracker.TrackedEntityCount() == 0, "and the tracker was cleared by it, after the layer had read: " + std::to_string(w.contactTracker.TrackedEntityCount()) + " entities tracked");
    appFrame(w, in);
    CHECK_MSG(probe->rows.size() == 5, "the new scene's first tick ran");
    if (probe->rows.size() == 5) {
        CHECK_MSG(probe->rows[4].ball == kNothing, "the first tick of the new scene says nothing of the old scene's pair (not an Exit for the ball that was touching)");
        CHECK_MSG(probe->rows[4].stayOrExitAnywhere == 0, "and no entity of the new scene reads a Stay or an Exit: nothing was touching before this tick (" + std::to_string(probe->rows[4].stayOrExitAnywhere) + ")");
    }
    restInput();
}

// S19 (review pass, finding 1): a layer that moves an interpolated platform every tick, hashes the world after every tick and asks for a SWITCH on one of them. The platform is the
// parent of a kept entity, so the Switch re-roots that entity at its world placement; the frame the load is applied in has drawn the platform at ITS alpha, and the placement
// must not depend on it.
struct PlatformMover final : EngineLayer {
    entt::entity platform{entt::null};
    uint64_t at{0};
    std::string scene;
    std::vector<uint64_t> hashes;
    float platformXWhenAsked{0.0f};   // where the simulation had the platform on the tick that asked
    const char* Name() const override { return "PlatformMover"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        if (registry.valid(platform)) registry.get<TransformComponent>(platform).position.x += 0.1f;
        hashes.push_back(StateHash::Compute(registry));
        if (hashes.size() == at) {
            platformXWhenAsked = registry.get<TransformComponent>(platform).position.x;
            registry.ctx().get<SceneManager*>()->RequestLoad(scene, LoadMode::Switch);
        }
    }
};

void testASwitchThatReRootsAKeptEntityLeavesTheSameWorldAtAnyFrameStep() {
    // A recording is a list of ticks and a replay may be run at any frame step, so what a load writes into the world must be a function of the ticks and never of the frame it was applied in.
    // The same world is run at six frame steps through the driver's frame (the app's own order: the frame's interpolation is drawn BEFORE the load is applied); the state hash of
    // every tick, across the load, must be the same at every step. One step is exactly one tick a frame (the draw is at alpha 0), the others fall at an alpha of their own.
    const fs::path level = scratchDirectory() / "s19_reroot_level.scene";
    {
        entt::registry source;
        EntityIds::Attach(source);
        const entt::entity entity = source.create();
        source.emplace<TagComponent>(entity, "NextLevel");
        source.emplace<TransformComponent>(entity);
        EntityIds::Assign(source, entity);
        CHECK_MSG(SceneSerializer::Serialize(source, level.string()).ok, "the next level is written");
    }
    struct Result {
        std::vector<uint64_t> hashes;
        bool switched{false};
        float keptX{0.0f};           // where the kept entity stands when the run ends
        float expectedKeptX{0.0f};   // the platform's x on the tick that asked, plus the kept entity's local 1: its world placement then, which a root keeps
    };
    const auto run = [&level](float frameStep, bool keptInterpolated) {
        restInput();
        DriverWorld w;
        w.registry.ctx().insert_or_assign<ContactTracker*>(&w.contactTracker);
        w.registry.ctx().insert_or_assign<SceneManager*>(&w.sceneManager);
        EntityIds::Attach(w.registry);
        const entt::entity platform = w.registry.create();
        w.registry.emplace<TagComponent>(platform, "Platform");
        w.registry.emplace<TransformComponent>(platform).position = glm::vec3(10.0f, 0.0f, 0.0f);
        w.registry.emplace<InterpolatedTransformComponent>(platform);
        const entt::entity kept = w.registry.create();
        w.registry.emplace<TagComponent>(kept, "Player");
        w.registry.emplace<TransformComponent>(kept).position = glm::vec3(1.0f, 0.0f, 0.0f);
        w.registry.emplace<HierarchyComponent>(kept, platform);
        w.registry.emplace<PersistOnLoadComponent>(kept);
        if (keptInterpolated) w.registry.emplace<InterpolatedTransformComponent>(kept);
        EntityIds::Assign(w.registry, platform);
        EntityIds::Assign(w.registry, kept);
        auto moverOwner = std::make_unique<PlatformMover>();
        PlatformMover* mover = moverOwner.get();
        mover->platform = platform;
        mover->at = 46;
        mover->scene = level.string();
        w.layers.Push(std::move(moverOwner), w.registry);

        legacy::FrameIn in;
        in.deltaTime = frameStep;
        for (int frame = 0; frame < 400 && mover->hashes.size() < 140; ++frame) appFrame(w, in);
        Result result;
        result.hashes = mover->hashes;
        result.switched = findByTag(w.registry, "NextLevel") != entt::null && w.registry.valid(kept) && !w.registry.valid(platform) &&
                          w.registry.get<HierarchyComponent>(kept).parent == entt::null;
        result.keptX = w.registry.valid(kept) ? w.registry.get<TransformComponent>(kept).position.x : 0.0f;
        result.expectedKeptX = mover->platformXWhenAsked + 1.0f;
        restInput();
        return result;
    };
    for (const bool keptInterpolated : {false, true}) {
        const std::string which = keptInterpolated ? "an interpolated platform under an interpolated kept entity" : "an interpolated platform under a plain kept entity";
        const Result reference = run(1.0f / 60.0f, keptInterpolated);
        CHECK_MSG(reference.switched && reference.hashes.size() >= 140, which + ": the reference run switched levels and ran its ticks (" + std::to_string(reference.hashes.size()) + ")");
        CHECK_MSG(reference.keptX == reference.expectedKeptX,
                  which + ": the kept entity stands where it stood in the world on the tick that asked, " + std::to_string(reference.expectedKeptX) + " (found " + std::to_string(reference.keptX) + ")");
        for (const float step : {0.0249f, 0.05f, 0.0123f, 0.0151f, 0.0199f, 0.0333f}) {
            const Result other = run(step, keptInterpolated);
            CHECK_MSG(other.switched && other.hashes.size() >= 140, which + ": the run at a frame step of " + std::to_string(step) + " switched levels too");
            CHECK_MSG(other.keptX == other.expectedKeptX, which + ": and at a frame step of " + std::to_string(step) + " the kept entity stands where it stood (found " + std::to_string(other.keptX) + ", wanted " + std::to_string(other.expectedKeptX) + ")");
            size_t firstDifference = 0;
            const size_t common = std::min(reference.hashes.size(), other.hashes.size());
            while (firstDifference < common && reference.hashes[firstDifference] == other.hashes[firstDifference]) ++firstDifference;
            CHECK_MSG(firstDifference == common,
                      which + ": the world after every tick is the same at a frame step of " + std::to_string(step) + " as at 1/60 (the first difference is at tick " +
                          std::to_string(firstDifference + 1) + " of " + std::to_string(common) + "; the load was asked for on tick 46)");
        }
    }
    std::error_code ec;
    fs::remove(level, ec);
}

// A layer whose state is a function of EVERY field of EVERY event the tracker holds: it folds the phase, the partner, the normal, the trigger flag, the point, the impulse and
// the approach speed of each into a running digest, and writes the digest into a marker entity's position (so the state hash reads it), and it moves a kinematic body across a
// trigger by position and velocity, as a game that owns a mover does. The point of it is a recording that depends on what S1 put in the events.
struct EventDigestLayer final : EngineLayer {
    entt::entity marker{entt::null};
    entt::entity mover{entt::null};
    uint64_t digest{14695981039346656037ull};
    int events{0};
    int withApproach{0};
    int withImpulse{0};
    int triggerExits{0};
    int triggerEnters{0};
    std::vector<uint64_t> hashAtTick;   // the world's state hash at the end of each tick's layer step, index tick - 1
    const char* Name() const override { return "EventDigestLayer"; }
    void fold(uint32_t value) {
        digest ^= value;
        digest *= 1099511628211ull;
    }
    void foldFloat(float value) {
        uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        fold(bits);
    }
    void OnFixedUpdate(entt::registry& registry, float step) override {
        if (const auto* found = registry.ctx().find<ContactTracker*>(); found != nullptr && *found != nullptr) {
            for (const entt::entity entity : registry.view<TransformComponent>()) {
                const auto* list = (*found)->For(entity);
                if (list == nullptr) continue;
                for (const ContactTracker::Event& event : *list) {
                    ++events;
                    fold(static_cast<uint32_t>(entt::to_entity(entity)));
                    fold(static_cast<uint32_t>(entt::to_entity(event.other)));
                    fold(static_cast<uint32_t>(event.phase));
                    fold(event.isTrigger ? 1u : 0u);
                    for (int axis = 0; axis < 3; ++axis) foldFloat(event.normal[axis]);
                    for (int axis = 0; axis < 3; ++axis) foldFloat(event.point[axis]);
                    foldFloat(event.impulse);
                    foldFloat(event.approachSpeed);
                    withApproach += event.approachSpeed > 0.0f ? 1 : 0;
                    withImpulse += event.impulse > 0.0f ? 1 : 0;
                    triggerEnters += event.isTrigger && event.phase == ContactTracker::Phase::Enter ? 1 : 0;
                    triggerExits += event.isTrigger && event.phase == ContactTracker::Phase::Exit ? 1 : 0;
                }
            }
        }
        // The mover crosses the zone at 4 m/s: its position and its velocity written each tick, so a closing speed exists on the Enter.
        auto& transform = registry.get<TransformComponent>(mover);
        transform.position.x += 4.0f * step;
        registry.get<RigidBodyComponent>(mover).velocity = glm::vec3(4.0f, 0.0f, 0.0f);
        // 20 bits of the digest in each coordinate: exact as a float, so the state hash reads what the events were.
        glm::vec3& at = registry.get<TransformComponent>(marker).position;
        at = glm::vec3(static_cast<float>(digest & 0xFFFFFu), static_cast<float>((digest >> 20) & 0xFFFFFu), static_cast<float>((digest >> 40) & 0xFFFFFu));
        hashAtTick.push_back(StateHash::Compute(registry));
    }
};

// S1 (review): no committed gate held a run whose HASHED state depends on the events' new fields. The trace's `trk` column digests the phase and the partners and nothing
// else, and the pinned scenes' layers and scripts read no tracker, so a change to the point, the impulse, the closing speed, the normal or the trigger flag of an event, or
// to what a kinematic mover reports, or to those at another frame cadence, would have moved no pin. This runs one world (a restitution-0 ball landing, a kinematic mover
// crossing a static trigger, a layer that folds every field of every event into the hash) at four frame steps, one to three ticks a frame and a tick and a half, and in the
// app's wiring and in the driver's own frame: the digest and the world's state hash must be the same for all eight, and the run must have held what it is for.
void testAWorldWhoseHashDependsOnEveryFieldOfTheEventsIsTheSameAtAnyCadenceInBothWirings() {
    struct Outcome {
        std::vector<uint64_t> hashAtTick;
        int events{0};
        int withApproach{0};
        int withImpulse{0};
        int triggerEnters{0};
        int triggerExits{0};
        uint64_t digest{0};
    };
    const auto run = [](float frameStep, int frames, FrameFn frame) {
        restInput();
        DriverWorld w;
        w.registry.ctx().insert_or_assign<ContactTracker*>(&w.contactTracker);
        w.registry.ctx().insert_or_assign<SceneManager*>(&w.sceneManager);
        EntityIds::Attach(w.registry);
        const entt::entity floor = w.registry.create();
        w.registry.emplace<TransformComponent>(floor).position = glm::vec3(0.0f, -0.5f, 0.0f);
        w.registry.get<TransformComponent>(floor).scale = glm::vec3(40.0f, 1.0f, 40.0f);
        w.registry.emplace<BoxColliderComponent>(floor);
        w.registry.emplace<PhysicsMaterialComponent>(floor).restitution = 0.0f;
        const entt::entity ball = w.registry.create();
        w.registry.emplace<TransformComponent>(ball).position = glm::vec3(0.0f, 3.0f, 0.0f);
        {
            auto& body = w.registry.emplace<RigidBodyComponent>(ball);
            body.restitution = 0.0f;
            body.allowSleep = false;
        }
        w.registry.emplace<SphereColliderComponent>(ball).radius = 0.5f;
        const entt::entity zone = w.registry.create();
        w.registry.emplace<TransformComponent>(zone).position = glm::vec3(6.0f, 6.0f, 0.0f);
        w.registry.get<TransformComponent>(zone).scale = glm::vec3(2.0f);
        w.registry.emplace<BoxColliderComponent>(zone).isTrigger = true;
        const entt::entity mover = w.registry.create();
        w.registry.emplace<TransformComponent>(mover).position = glm::vec3(1.0f, 6.0f, 0.0f);
        {
            auto& body = w.registry.emplace<RigidBodyComponent>(mover);
            body.isKinematic = true;
            body.useGravity = false;
            body.allowSleep = false;
        }
        w.registry.emplace<BoxColliderComponent>(mover);
        const entt::entity marker = w.registry.create();
        w.registry.emplace<TransformComponent>(marker).position = glm::vec3(0.0f, 20.0f, 50.0f);
        for (const entt::entity entity : {floor, ball, zone, mover, marker}) EntityIds::Assign(w.registry, entity);
        auto layerOwner = std::make_unique<EventDigestLayer>();
        EventDigestLayer* layer = layerOwner.get();
        layer->marker = marker;
        layer->mover = mover;
        w.layers.Push(std::move(layerOwner), w.registry);

        legacy::FrameIn in;
        in.deltaTime = frameStep;
        for (int i = 0; i < frames; ++i) frame(w, in);
        Outcome out;
        out.hashAtTick = layer->hashAtTick;
        out.digest = layer->digest;
        out.events = layer->events;
        out.withApproach = layer->withApproach;
        out.withImpulse = layer->withImpulse;
        out.triggerEnters = layer->triggerEnters;
        out.triggerExits = layer->triggerExits;
        restInput();
        return out;
    };
    // About 2.5 s of ticks however the frames are cut: the pacer's accumulator rounds, so a frame of 0.05 s runs 149 ticks in 50 frames and not 150, and what is compared is
    // the state hash at the end of EVERY tick the runs have in common, not the last.
    struct Cadence {
        float step;
        int frames;
    };
    std::vector<Outcome> outcomes;
    std::vector<std::string> names;
    for (const Cadence cadence : {Cadence{1.0f / 60.0f, 150}, Cadence{1.0f / 30.0f, 75}, Cadence{0.05f, 50}, Cadence{0.025f, 100}}) {
        for (const bool viaRunFrame : {false, true}) {
            outcomes.push_back(run(cadence.step, cadence.frames, viaRunFrame ? runFrame : appFrame));
            names.push_back("a frame of " + std::to_string(cadence.step) + " s through " + (viaRunFrame ? "RunFrame" : "the app's wiring"));
        }
    }
    const Outcome& first = outcomes.front();
    CHECK_MSG(first.hashAtTick.size() == 150, "the premise: the first run was 150 ticks long (" + std::to_string(first.hashAtTick.size()) + ")");
    CHECK_MSG(first.events >= 20 && first.withApproach >= 2 && first.withImpulse >= 1 && first.triggerEnters >= 1 && first.triggerExits >= 1,
              "and held what it is for: events " + std::to_string(first.events) + ", with a closing speed " + std::to_string(first.withApproach) + ", with an impulse " +
                  std::to_string(first.withImpulse) + ", trigger Enters " + std::to_string(first.triggerEnters) + " and Exits " + std::to_string(first.triggerExits));
    // THE PINS: the digest of the events and the world's state hash at the end of tick 150, recorded at this commit by GCC 13.3 and AGREED by Clang 18.1.3 (the fields are
    // plain float arithmetic with no libm, which is what the card claims). They are NEW pins, so ADDING them is not re-pinning one; a value that moves with a change that
    // means to move what a contact carries goes in UPGRADING.md with the old and the new, and MSVC, a second CPU and libc++ have not run it: a difference there is a
    // cross-compiler finding, never a value to move.
    constexpr uint64_t kRecordedDigest = 0x0d6c0d7392358dedull;
    constexpr uint64_t kRecordedHashAtTick150 = 0x11022f846c5e53dbull;
    CHECK_MSG(first.digest == kRecordedDigest, "the events' digest is the recorded one: " + Trace::Hex16(first.digest) + " against " + Trace::Hex16(kRecordedDigest));
    CHECK_MSG(first.hashAtTick.size() == 150 && first.hashAtTick.back() == kRecordedHashAtTick150,
              "and so is the world's state hash at the end of tick 150: " + (first.hashAtTick.empty() ? std::string("no ticks") : Trace::Hex16(first.hashAtTick.back())) + " against " + Trace::Hex16(kRecordedHashAtTick150));
    for (size_t i = 1; i < outcomes.size(); ++i) {
        const size_t common = std::min(outcomes[i].hashAtTick.size(), first.hashAtTick.size());
        CHECK_MSG(common >= 140, names[i] + " ran " + std::to_string(outcomes[i].hashAtTick.size()) + " ticks, which is not about 150");
        size_t firstDifferent = common;
        for (size_t tick = 0; tick < common; ++tick) {
            if (outcomes[i].hashAtTick[tick] != first.hashAtTick[tick]) {
                firstDifferent = tick;
                break;
            }
        }
        CHECK_MSG(firstDifferent == common,
                  names[i] + ": the world's state hash, which reads every field of every event through the marker, is the first run's at the end of every tick; it first differs at tick " + std::to_string(firstDifferent + 1));
        if (outcomes[i].hashAtTick.size() == first.hashAtTick.size()) {
            CHECK_MSG(outcomes[i].digest == first.digest && outcomes[i].events == first.events, names[i] + ": and so is the digest of the events and their number");
        }
    }
    CHECK_MSG(first.digest != 14695981039346656037ull, "the digest moved off its start: the layer read events");
}

void testTheTrackerSeesOneTicksContactsWhateverTheFrameRan() {
    // The comment above the tick's first statement records the bug: the contact list was cleared per FRAME while the tracker ran per
    // tick, so the second tick of a frame was handed the first one's contacts as well, and a pair that touched on one tick and came
    // apart on the next never reported Exit if both ticks fell in one frame. A ball passes through a trigger volume: one Enter, a run
    // of Stays and one Exit, which must be the SAME per-tick sequence at one tick a frame, at two, at two or three, and at five.
    constexpr size_t kTicks = 150;
    std::vector<std::vector<std::array<int, 3>>> sequences;
    for (const float step : {1.0f / 60.0f, 1.0f / 30.0f, 0.05f, 0.08f}) {
        restInput();
        DriverWorld w;
        const PassingWorld world = startPassingWorld(w, -3.0f, 3.0f);
        auto probeOwner = std::make_unique<TrackerProbe>();
        TrackerProbe* probe = probeOwner.get();
        probe->ball = world.ball;
        w.layers.Push(std::move(probeOwner), w.registry);
        legacy::FrameIn in;
        in.deltaTime = step;
        for (int frame = 0; frame < 400 && probe->before.size() < kTicks; ++frame) appFrame(w, in);
        CHECK_MSG(probe->before.size() >= kTicks, "the run reaches " + std::to_string(kTicks) + " ticks at a frame step of " + std::to_string(step));
        probe->before.resize(std::min(probe->before.size(), kTicks));
        sequences.push_back(probe->before);
        restInput();
    }
    int enters = 0;
    int exits = 0;
    int stays = 0;
    for (const auto& counts : sequences.front()) {
        enters += counts[0];
        stays += counts[1];
        exits += counts[2];
    }
    CHECK_MSG(enters == 1 && exits == 1 && stays > 50, "the ball enters the volume once, stays, and leaves once (the premise): enter " + std::to_string(enters) +
                                                           " stay " + std::to_string(stays) + " exit " + std::to_string(exits));
    for (size_t i = 1; i < sequences.size(); ++i) {
        CHECK_MSG(sequences[i] == sequences.front(), "the tracker's Enter, Stay and Exit, tick by tick, are the same at frame step #" + std::to_string(i) +
                                                         " as at one tick a frame");
    }
}

// A layer that reads the ball's tracker events in every tick (THIS tick's fold since S1: the tracker stands above the layers) and asks
// for one world hold: the tick `holdFrom` asks (so the next one is the first held tick), the tick `holdTo` releases it (and is held itself).
struct HoldingTrackerProbe final : EngineLayer {
    entt::entity ball{entt::null};
    uint64_t holdFrom{0};   // 0: no hold
    uint64_t holdTo{0};
    std::vector<std::array<int, 3>> before;   // [tick - 1]: Enter, Stay, Exit
    const char* Name() const override { return "HoldingTrackerProbe"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        before.push_back(trackerPhases(registry, ball));
        const uint64_t tick = clockTick(registry);
        if (holdFrom != 0 && tick == holdFrom) TimeControl::Get(registry).SetWorldHeld(true);
        if (holdFrom != 0 && tick == holdTo) TimeControl::Get(registry).SetWorldHeld(false);
    }
};

void testAHeldTickTellsTheTrackerNothingStartedAndNothingStopped() {
    // The tracker is fed a tick's contacts; a HELD tick (a world hold) ran no physics, and an empty list handed to it would report an Exit
    // for every pair that is merely held (the statement's own comment). It is told it is held instead (HoldTick): every pair that was touching
    // is a Stay, an Exit already delivered is not delivered again, and an Enter is not either. The ball passes through a trigger volume
    // (one Enter, a run of Stays, one Exit); the same run is made three times, with no hold, with one that starts the tick AFTER the layer reads the Enter
    // and with one that starts the tick after it reads the Exit. A layer reads the tracker in each tick, after that tick's fold (S1: before it the
    // fold came after the layers and a layer read the tick before's), so it reads the Enter in the tick that found it, and a held tick tells the
    // tracker before the layers run: it reads the Stay a held Enter became, or nothing where an Exit was. (X53: the tracker is fed the empty list
    // of a held tick; X55: it is told nothing.) The hold is asked for by the tick that reads the edge, so the world's history up to there is the
    // unheld run's, and the ticks read below are numbered as that run numbers them.
    constexpr size_t kTicks = 160;
    const auto run = [](uint64_t holdFrom, uint64_t holdTo) {
        restInput();
        std::vector<std::array<int, 3>> readings;
        DriverWorld w;
        const PassingWorld world = startPassingWorld(w, -3.0f, 3.0f);
        auto probeOwner = std::make_unique<HoldingTrackerProbe>();
        HoldingTrackerProbe* probe = probeOwner.get();
        probe->ball = world.ball;
        probe->holdFrom = holdFrom;
        probe->holdTo = holdTo;
        w.layers.Push(std::move(probeOwner), w.registry);
        legacy::FrameIn in;
        in.deltaTime = 1.0f / 60.0f;
        for (int frame = 0; frame < 400 && probe->before.size() < kTicks; ++frame) appFrame(w, in);
        readings = probe->before;
        restInput();
        return readings;
    };
    const auto at = [](const std::vector<std::array<int, 3>>& readings, uint64_t tick) {
        return tick >= 1 && tick <= readings.size() ? readings[tick - 1] : std::array<int, 3>{-1, -1, -1};
    };
    const auto total = [](const std::vector<std::array<int, 3>>& readings, size_t phase) {
        int sum = 0;
        for (const auto& counts : readings) sum += counts[phase];
        return sum;
    };

    const std::vector<std::array<int, 3>> unheld = run(0, 0);
    uint64_t enterRead = 0;
    uint64_t exitRead = 0;
    for (size_t i = 0; i < unheld.size(); ++i) {
        if (enterRead == 0 && unheld[i][0] > 0) enterRead = i + 1;
        if (exitRead == 0 && unheld[i][2] > 0) exitRead = i + 1;
    }
    CHECK_MSG(unheld.size() >= kTicks && enterRead >= 3 && exitRead > enterRead + 20 && total(unheld, 0) == 1 && total(unheld, 2) == 1,
              "the premise: the ball enters the volume once (read at tick " + std::to_string(enterRead) + ") and leaves it once (read at tick " +
                  std::to_string(exitRead) + ")");
    if (enterRead < 3 || exitRead <= enterRead + 20) return;

    // A hold asked for by the tick that reads the Enter: the two ticks after it are held, and the second releases it.
    const std::vector<std::array<int, 3>> overTheEnter = run(enterRead, enterRead + 2);
    const std::array<int, 3> enter{1, 0, 0};
    const std::array<int, 3> stay{0, 1, 0};
    const std::array<int, 3> nothing{0, 0, 0};
    CHECK_MSG(at(overTheEnter, enterRead) == enter, "the tick that finds the Enter reads it, and asks for the hold (the held ticks are the two after it)");
    CHECK_MSG(at(overTheEnter, enterRead + 1) == stay,
              "a held tick turns a pair that is touching into a Stay, before the layer runs: it reads a Stay, not the Enter again (X55) and not an Exit (X53)");
    CHECK_MSG(at(overTheEnter, enterRead + 2) == stay, "and the second held tick leaves the same (X53: nothing, the empty list wiped the pair)");
    CHECK_MSG(at(overTheEnter, enterRead + 3) == stay,
              "the first real tick after the hold diffs against the pairs the hold began with: still touching, so a Stay and not a second Enter (X53)");
    CHECK_MSG(total(overTheEnter, 0) == 1 && total(overTheEnter, 2) == 1,
              "across the hold the pair enters once and leaves once: an edge is delivered by the tick that found it and by no held one (" +
                  std::to_string(total(overTheEnter, 0)) + " enter(s), " + std::to_string(total(overTheEnter, 2)) + " exit(s))");

    // A hold asked for by the tick that reads the Exit.
    const std::vector<std::array<int, 3>> overTheExit = run(exitRead, exitRead + 2);
    const std::array<int, 3> exitOnly{0, 0, 1};
    CHECK_MSG(at(overTheExit, exitRead) == exitOnly, "the tick that finds the Exit reads it, and asks for the hold");
    CHECK_MSG(at(overTheExit, exitRead + 1) == nothing, "a held tick does not deliver an Exit again: the pair is gone and nothing says so twice (X55)");
    CHECK_MSG(at(overTheExit, exitRead + 2) == nothing, "nor does the second one");
    CHECK_MSG(total(overTheExit, 0) == 1 && total(overTheExit, 2) == 1,
              "and across it the pair still enters once and leaves once (" + std::to_string(total(overTheExit, 0)) + " enter(s), " +
                  std::to_string(total(overTheExit, 2)) + " exit(s))");
}

void testTheScenesChoiceOfExitOrderReachesTheTrackerEveryTick() {
    // PhysicsSettings::sortedContactExits is read at the top of every tick that feeds the tracker, "so a scene loaded with it on (or switched off)
    // takes effect at once". No scene or fixture in the repository opts in, so the corpus never sees it and the worlds of the transcription see
    // it only through the `exits` column of what a frame left; this reads the tracker's own mode after single ticks, with and without the
    // settings in the registry's context (X54: never applied).
    restInput();
    DriverWorld w;
    startPassingWorld(w, -3.0f, 3.0f);
    legacy::FrameIn in;
    in.deltaTime = 1.0f / 60.0f;
    CHECK_MSG(!w.contactTracker.SortedExits(), "a tracker begins in the order every recording on disk was made against");
    appFrame(w, in);
    CHECK_MSG(clockTick(w.registry) == 1 && !w.registry.ctx().contains<PhysicsSettings>() && !w.contactTracker.SortedExits(),
              "a tick of a world with no PhysicsSettings in its context leaves the old order (and does not read through a null)");
    setSortedExits(w.registry, true);
    appFrame(w, in);
    CHECK_MSG(clockTick(w.registry) == 2 && w.contactTracker.SortedExits(), "a scene that opts in has sorted exits from the very next tick");
    appFrame(w, in);
    CHECK_MSG(w.contactTracker.SortedExits(), "and keeps them (the switch is read every tick, not once)");
    setSortedExits(w.registry, false);
    appFrame(w, in);
    CHECK_MSG(clockTick(w.registry) == 4 && !w.contactTracker.SortedExits(), "a scene that switches them off has the old order from the next tick");
    restInput();
}

// ---- a replay that runs out, a load asked for by a tick, and the tick's length ------------------------------------------------

void testAReplayThatRunsOutAbandonsTheTickCleanly() {
    // The replay runs out of recorded ticks at the top of a tick, after the two input latches and before the pacer's BeginTick: the
    // tick is abandoned. Nothing is charged to the pacer, the dial is not left in a tick, the event queue was never opened, the clock
    // does not move and nothing the hash reads changes. What the latches did before the break is what the old code did and is not
    // endorsed: the press made while the replay was running out is handed to the tick that never ran and is gone.
    const std::string recording = recordedByTheOracle("abandon", kMainScene, 1.0f / 60.0f, 60, nullptr);
    if (recording.empty()) return;
    restInput();
    Input::BindActionKey("Fire", Key::Space);
    pressAndMove(false, 10.0f);
    Input::BeginTickInput();
    Input::DiscardPendingTickInput();
    DriverWorld w;
    if (!startDriverWorld(w, kMainScene, {recording, ""})) {
        CHECK_MSG(false, "the replay world starts: " + w.error);
        restInput();
        return;
    }
    legacy::FrameIn in;
    in.deltaTime = 1.0f / 60.0f;
    for (int frame = 0; frame < 60; ++frame) appFrame(w, in);
    CHECK_MSG(clockTick(w.registry) == 60 && !w.session->Diverged(), "the recording is replayed to its end and reproduces");
    const uint64_t hashAtTheEnd = StateHash::Compute(w.registry);

    pressAndMove(true, 10.0f);   // a live press, with nothing recorded to hand it to
    for (int frame = 0; frame < 3; ++frame) {
        appFrame(w, in);
        CHECK_MSG(w.pacer.Ticks() == 0, "an abandoned tick is not charged to the pacer (frame " + std::to_string(frame) + ")");
        CHECK_MSG(!TimeControl::Get(w.registry).inTick, "the dial is not left inside a tick");
        CHECK_MSG(!EventQueue::InTick(w.registry) && !EventQueue::Emit(w.registry, EventQueue::Event{}), "the event queue was never opened for it: Emit is refused");
        CHECK_MSG(clockTick(w.registry) == 60, "the clock does not move");
        CHECK_MSG(StateHash::Compute(w.registry) == hashAtTheEnd, "and nothing the hash reads changes");
        CHECK_MSG(!w.session->Stalled() && !Input::ReplayingTick(), "the replay is not stalled and no tick is being replayed");
        // The latch: BeginTickInput ran for the abandoned tick, so the press was handed to it (and nothing consumed it) on the first
        // frame, and is gone on the second.
        CHECK_MSG(Input::TickWasPressed("Fire") == (frame == 0), "the live press is handed to the abandoned tick once and is not left pending (frame " + std::to_string(frame) + ")");
    }
    restInput();
}

void testASceneLoadRequestedByATickEndsThatFramesTicks() {
    // K22: a load asked for by tick 8, the first of the two ticks that frame owes at 0.04. The tick that asked is the frame's last,
    // the load is NOT applied by Simulate (it waits for frame scope, below the UI, because clearing a registry while a panel iterates
    // it is the crash that placement avoids), the pacer is charged for the one tick, and what the frame still owed is not run.
    restInput();
    DriverWorld w;
    if (!startDriverWorld(w, kMainScene, {})) {
        CHECK_MSG(false, "the world starts: " + w.error);
        return;
    }
    w.layers.Push(std::make_unique<Trace::LoadExtra>(8, kParented), w.registry);
    legacy::FrameIn in;
    in.deltaTime = 0.04f;
    for (int frame = 0; frame < 3; ++frame) appFrame(w, in);
    CHECK_EQ(static_cast<int>(clockTick(w.registry)), 7);
    w.driver->PreSimulate(false);
    w.driver->Simulate({in.deltaTime, 0.0, false, false});
    CHECK_MSG(clockTick(w.registry) == 8, "the frame stops at the tick that asked for the load (8), not at the ninth it owed");
    CHECK_MSG(w.pacer.Ticks() == 1, "and the pacer was charged for that one tick");
    CHECK_MSG(w.sceneManager.HasPending(), "the load is still pending: Simulate does not apply it");
    CHECK_MSG(w.pacer.Accumulator() > 0.0f, "(a tick is still owed: the break is not a drain of the accumulator)");
    w.driver->ApplyPendingSceneLoad();
    CHECK_MSG(w.sceneLoadedHookCalls == 1 && !w.sceneManager.HasPending() && findByTag(w.registry, "parent") != entt::null,
              "the load is applied at frame scope and the new scene is in");
    // The next frame's ticks are the new scene's: the clock was replaced, and the pacer reset forgot what was owed.
    appFrame(w, in);
    CHECK_MSG(clockTick(w.registry) <= 3, "the new scene starts from tick 0: the next frame runs its first ticks (clock " +
                                                                    std::to_string(clockTick(w.registry)) + ")");
    restInput();
}

struct FixedDeltaProbe final : EngineLayer {
    std::vector<std::pair<uint64_t, uint32_t>> seen;   // tick, the bits of the tick length this tick was handed
    const char* Name() const override { return "FixedDeltaProbe"; }
    void OnFixedUpdate(entt::registry& registry, float fixedDelta) override {
        seen.emplace_back(clockTick(registry), Trace::FloatBits(fixedDelta));
    }
};

void testTheTickLengthIsReadOncePerFrame() {
    // A layer writes `clock.fixedDelta` in tick 1. The frame took the tick's length once, before its first tick, so the frame's
    // remaining ticks are handed the OLD float and the next frame's first tick the new one. At one tick a frame the two readings
    // (once a frame, once a tick) are the same, which is why this needs a frame of two or more (M9).
    restInput();
    DriverWorld w;
    if (!startDriverWorld(w, kMainScene, {})) {
        CHECK_MSG(false, "the world starts: " + w.error);
        return;
    }
    w.layers.Push(std::make_unique<Trace::ClockEditExtra>(1, 0.05f), w.registry);
    auto probeOwner = std::make_unique<FixedDeltaProbe>();
    FixedDeltaProbe* probe = probeOwner.get();
    w.layers.Push(std::move(probeOwner), w.registry);
    legacy::FrameIn in;
    in.deltaTime = 0.04f;
    appFrame(w, in);
    CHECK_MSG(probe->seen.size() >= 2, "the first frame runs two ticks (the premise)");
    // The new tick is longer than a frame's delta, so the frames after the edit run no tick until enough time has been owed: go on
    // until there is a tick at the new length, and FAIL if there never is (a silent return here once hid every check below it).
    for (int frame = 0; frame < 6 && probe->seen.size() < 3; ++frame) appFrame(w, in);
    CHECK_MSG(probe->seen.size() >= 3, "a later frame runs a tick at the new length (" + std::to_string(probe->seen.size()) + " ticks in all)");
    if (probe->seen.size() < 3) {
        restInput();
        return;
    }
    const uint32_t oldBits = Trace::FloatBits(1.0f / 60.0f);
    const uint32_t newBits = Trace::FloatBits(0.05f);
    CHECK_MSG(probe->seen[0].second == oldBits && probe->seen[1].second == oldBits,
              "the tick that wrote the new length and the tick after it in the same frame are both handed the old one");
    CHECK_MSG(probe->seen[2].second == newBits, "and the next frame's first tick is handed the new one");
    restInput();
}

void testTheTickLengthDecidesTheSolversSteps() {
    // The tick's length is the clock's `fixedDelta`, and the solver runs at its own rate inside it. A tick SHORTER than half a solver step (a
    // 240 Hz game: a quarter) still runs the solver once, at the tick's own length: the substep count has a floor of one, because the quotient
    // rounds to 0 and 0 substeps is a world that never moves (X58). A step that is not above zero (a layer wrote 0, a negative number, NaN)
    // is no length: the default (1/60) is used, the layers are handed it and the solver steps by it (X56: the clock's 0 is used as it
    // stands, X57: 0 counts as a length). A ball with no gravity is where k steps put it whatever else happens, so a reference registry stepped by
    // the solver alone says where each run's ball must be. (The oracle comparison has a world of each; these hold the MEANING.)
    struct Result {
        std::vector<uint32_t> handed;   // the bits of the tick length each tick's layers were handed
        uint64_t ticks{0};
        float x{0.0f};
        float referenceX{0.0f};
        uint32_t spriteBits{0};          // the flipbook's carried time after the run, and the frame it shows
        uint32_t spriteFrame{0};
        uint32_t referenceSpriteBits{0};
        uint32_t referenceSpriteFrame{0};
    };
    // `tickLength` is the length the tick must run at and `substeps` the solver steps it must take (of tickLength / substeps each).
    const auto run = [](float clockStep, float frameStep, float tickLength, int substeps, int frames) {
        restInput();
        Result result;
        DriverWorld w;
        const PassingWorld world = startPassingWorld(w, -3.0f, 3.0f);
        auto& clock = w.registry.ctx().contains<SimulationClock>() ? w.registry.ctx().get<SimulationClock>() : w.registry.ctx().emplace<SimulationClock>();
        clock.fixedDelta = clockStep;
        auto probeOwner = std::make_unique<FixedDeltaProbe>();
        FixedDeltaProbe* probe = probeOwner.get();
        w.layers.Push(std::move(probeOwner), w.registry);
        legacy::FrameIn in;
        in.deltaTime = frameStep;
        for (int frame = 0; frame < frames; ++frame) appFrame(w, in);
        result.ticks = clockTick(w.registry);
        result.x = w.registry.get<TransformComponent>(world.ball).position.x;
        result.spriteBits = Trace::FloatBits(w.registry.get<SpriteAnimationComponent>(world.sprite).elapsed);
        result.spriteFrame = w.registry.get<SpriteAnimationComponent>(world.sprite).frame;
        for (const auto& seen : probe->seen) result.handed.push_back(seen.second);
        // The same ball and flipbook, stepped by the solver and the sprite system alone: `substeps` solver steps of tickLength / substeps
        // and one flipbook step of the whole tick, per tick.
        entt::registry reference;
        const PassingWorld referenceWorld = buildPassingWorld(reference, -3.0f, 3.0f);
        const float solverStep = tickLength / static_cast<float>(substeps);
        for (uint64_t tick = 0; tick < result.ticks; ++tick) {
            for (int step = 0; step < substeps; ++step) PhysicsSystem::Update(reference, solverStep);
            SpriteAnimationSystem::Update(reference, tickLength);
        }
        result.referenceX = reference.get<TransformComponent>(referenceWorld.ball).position.x;
        result.referenceSpriteBits = Trace::FloatBits(reference.get<SpriteAnimationComponent>(referenceWorld.sprite).elapsed);
        result.referenceSpriteFrame = reference.get<SpriteAnimationComponent>(referenceWorld.sprite).frame;
        restInput();
        return result;
    };
    const uint32_t defaultBits = Trace::FloatBits(kDefaultGameTick);

    const float shortTick = 1.0f / 240.0f;
    // (57 and 59 frames, not a round number: a flipbook stepped by whole frame times ends where it began, and would show nothing.)
    const Result fast = run(shortTick, shortTick, shortTick, 1, 57);
    CHECK_MSG(fast.ticks == 57, "a 240 Hz clock fed 1/240 s a frame runs a tick a frame (" + std::to_string(fast.ticks) + " in 57 frames)");
    CHECK_MSG(fast.handed.size() == fast.ticks && std::all_of(fast.handed.begin(), fast.handed.end(), [&](uint32_t bits) { return bits == Trace::FloatBits(shortTick); }),
              "and its layers are handed 1/240 on every tick");
    CHECK_MSG(fast.x > -3.0f && fast.x == fast.referenceX,
              "and the solver ran once a tick, at the tick's own length: the ball is where 57 steps of 1/240 put it (" + std::to_string(fast.x) +
                  ", the reference " + std::to_string(fast.referenceX) + ")");
    CHECK_MSG(fast.spriteBits == fast.referenceSpriteBits && fast.spriteFrame == fast.referenceSpriteFrame && (fast.spriteBits != 0 || fast.spriteFrame != 0),
              "and the flipbooks were stepped by 1/240 a tick, the tick's own length");

    // A 20 Hz tick is three solver steps of a third of it: the solver is stepped by the substep, the layers and the flipbooks by the TICK.
    const Result slow = run(0.05f, 0.05f, 0.05f, 3, 59);
    CHECK_MSG(slow.ticks == 59 && slow.handed.size() == slow.ticks && std::all_of(slow.handed.begin(), slow.handed.end(), [&](uint32_t bits) { return bits == Trace::FloatBits(0.05f); }),
              "a 20 Hz clock fed 0.05 s a frame runs a tick a frame and its layers are handed 0.05 on every tick");
    CHECK_MSG(slow.x > -3.0f && slow.x == slow.referenceX, "and the solver ran three steps of a third of the tick (" + std::to_string(slow.x) + ", the reference " +
                                                                std::to_string(slow.referenceX) + ")");
    CHECK_MSG(slow.spriteBits == slow.referenceSpriteBits && slow.spriteFrame == slow.referenceSpriteFrame && (slow.spriteBits != 0 || slow.spriteFrame != 0),
              "and the flipbooks were stepped by the whole tick, 0.05, and not by a solver step (X71)");

    const struct { const char* what; float step; } notALength[] = {
        {"a step of 0", 0.0f},
        {"a negative step", -0.5f},
        {"a step that is not a number", std::numeric_limits<float>::quiet_NaN()},
    };
    for (const auto& bad : notALength) {
        const Result fallback = run(bad.step, kDefaultGameTick, kDefaultGameTick, 1, 60);
        CHECK_MSG(fallback.ticks == 60, std::string(bad.what) + " in the clock: the default tick is used, a tick a frame at 1/60 (" + std::to_string(fallback.ticks) + " in 60 frames)");
        CHECK_MSG(fallback.handed.size() == fallback.ticks && std::all_of(fallback.handed.begin(), fallback.handed.end(), [&](uint32_t bits) { return bits == defaultBits; }),
                  std::string(bad.what) + ": the layers are handed the default tick, 1/60");
        CHECK_MSG(fallback.x > -3.0f && fallback.x == fallback.referenceX,
                  std::string(bad.what) + ": the solver steps by 1/60, and the ball is where 60 steps put it (" + std::to_string(fallback.x) + ", the reference " +
                      std::to_string(fallback.referenceX) + ")");
    }
}

// ---- H1, the parent matrix the physics reads is the one the last frame left ----------------------------------------------------

std::string matrixDigest(const glm::mat4& matrix) {
    Trace::Digest digest;
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) digest.Float(matrix[column][row]);
    }
    return Trace::Hex16(digest.Value());
}

struct CacheProbe final : EngineLayer {
    struct Row {
        size_t frame{0};
        bool present{false};
        std::string cache;
        std::string live;
    };
    entt::entity parent{entt::null};
    std::vector<Row> rows;
    std::vector<std::string> liveAtTheEndOfTheFrame;
    // The parent's AUTHORITATIVE pose at the same moment, for an interpolated parent (the component's current pose); the live one otherwise.
    std::vector<std::string> authoritativeAtTheEndOfTheFrame;
    size_t frame{0};
    const char* Name() const override { return "CacheProbe"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        Row row;
        row.frame = frame;
        row.present = registry.all_of<WorldTransformComponent>(parent);
        row.cache = row.present ? matrixDigest(registry.get<WorldTransformComponent>(parent).matrix) : "-";
        row.live = matrixDigest(registry.get<TransformComponent>(parent).getModelMatrix());
        rows.push_back(row);
    }
    void OnUpdate(entt::registry& registry, float) override {
        liveAtTheEndOfTheFrame.push_back(matrixDigest(registry.get<TransformComponent>(parent).getModelMatrix()));
        std::string authoritative = liveAtTheEndOfTheFrame.back();
        if (const auto* interp = registry.try_get<InterpolatedTransformComponent>(parent); interp != nullptr && interp->captured) {
            TransformComponent pose = registry.get<TransformComponent>(parent);
            pose.position = interp->currentPosition;
            pose.rotation = interp->currentRotation;
            pose.scale = interp->currentScale;
            authoritative = matrixDigest(pose.getModelMatrix());
        }
        authoritativeAtTheEndOfTheFrame.push_back(authoritative);
        ++frame;
    }
};

void testTheParentMatrixThePhysicsReadsIsTheOneTheLastFrameLeft() {
    // H1, in unit form, on the parented fixture at two to three ticks a frame (a finding, pinned and not repaired). PhysicsSystem
    // reads a parent's matrix from the cache the frame's transform passes fill; nothing refreshes it inside a tick, so: absent before
    // tick 1 of frame 1; the first tick of a later frame reads what the LAST frame's second pass left (the parent's live pose at the
    // end of that frame); and ticks 2 and 3 of a frame read the same stale matrix as tick 1 while the live pose has moved on. A driver
    // that refreshed the cache before the ticks, or between them, would make every one of these false (M18).
    const auto run = [](bool helpfulRefresh, CacheProbe*& out, std::unique_ptr<DriverWorld>& world) {
        restInput();
        world = std::make_unique<DriverWorld>();
        if (!startDriverWorld(*world, kParented, {})) return false;
        auto probeOwner = std::make_unique<CacheProbe>();
        out = probeOwner.get();
        out->parent = findByTag(world->registry, "parent");
        world->layers.Push(std::move(probeOwner), world->registry);
        legacy::FrameIn in;
        in.deltaTime = 0.04f;
        for (int frame = 0; frame < 8; ++frame) {
            if (helpfulRefresh) TransformSystem::UpdateWorldTransforms(world->registry);
            appFrame(*world, in);
        }
        return true;
    };
    CacheProbe* probe = nullptr;
    std::unique_ptr<DriverWorld> world;
    if (!run(false, probe, world)) {
        CHECK_MSG(false, "the parented world starts");
        return;
    }
    CHECK_MSG(probe->parent != entt::null && probe->rows.size() >= 15, "the parent is found and ticks run");
    if (probe->parent == entt::null || probe->rows.size() < 15) return;

    CHECK_MSG(!probe->rows[0].present, "the cache is ABSENT before tick 1 of frame 1: a parented body reads the identity matrix");
    size_t checkedFirstTicks = 0;
    size_t checkedLaterTicks = 0;
    bool movedOn = false;
    for (size_t i = 1; i < probe->rows.size(); ++i) {
        const CacheProbe::Row& row = probe->rows[i];
        const CacheProbe::Row& before = probe->rows[i - 1];
        if (row.frame != before.frame) {
            // The first tick of a later frame: the last frame's second pass.
            CHECK_MSG(row.frame >= 1 && row.frame - 1 < probe->liveAtTheEndOfTheFrame.size() && row.present && row.cache == probe->liveAtTheEndOfTheFrame[row.frame - 1],
                      "the first tick of frame " + std::to_string(row.frame) + " reads the parent's pose at the END of the frame before it");
            ++checkedFirstTicks;
        } else {
            CHECK_MSG(row.cache == before.cache, "ticks of one frame read the SAME matrix: frame " + std::to_string(row.frame) + ", tick " + std::to_string(i + 1));
            movedOn = movedOn || row.live != before.live;
            ++checkedLaterTicks;
        }
    }
    CHECK_MSG(checkedFirstTicks >= 5 && checkedLaterTicks >= 5, "both kinds of tick were checked");
    CHECK_MSG(movedOn, "while the parent's live pose moves between those ticks (the world is not blind to a refresh)");

    // THE CONTROL: a refresh before every frame's ticks (the "helpful" one) changes what tick 1 reads, so the probe sees it.
    CacheProbe* refreshed = nullptr;
    std::unique_ptr<DriverWorld> refreshedWorld;
    if (run(true, refreshed, refreshedWorld) && refreshed != nullptr && !refreshed->rows.empty()) {
        CHECK_MSG(refreshed->rows[0].present && refreshed->rows[0].cache != probe->rows[0].cache,
                  "a refresh before the first tick makes the cache present at tick 1: the case can see the refresh it exists to forbid");
    } else {
        CHECK_MSG(false, "the control world (a refresh before every frame's ticks) starts and runs ticks: without it the case cannot show that it sees the refresh it forbids");
    }
    restInput();
}

// ---- the paused flag, and the stall guard ------------------------------------------------------------------------------------

void testAFrameWhoseSimulateBlockDidNotRunReportsNotPaused() {
    // The original declares `bool framePaused = false;` precisely so that a frame whose block did not run reads false where the
    // click discard reads it. The driver's flag has an initialiser, is cleared at the statement where the local was declared, and is
    // set only by Simulate. And what it is FOR: the discard drops a click made in a pause menu even when the menu's own OnUpdate
    // resumed the game earlier in the same frame, which the live dial no longer says.
    restInput();
    DriverWorld w;
    if (!startDriverWorld(w, kMainScene, {})) {
        CHECK_MSG(false, "the world starts: " + w.error);
        return;
    }
    CHECK_MSG(!w.driver->FramePaused(), "a driver that has run nothing reads not paused");
    TimeControl::Get(w.registry).SetPaused(true);
    w.driver->Simulate({1.0f / 60.0f, 0.0, false, false});
    CHECK_MSG(w.driver->FramePaused(), "a block that ran with the dial paused says so");
    w.driver->ClearFramePaused();
    CHECK_MSG(!w.driver->FramePaused(), "ClearFramePaused is the declaration of the local: the flag reads false again");
    // Since C4 PreSimulate makes that call (where the local was declared: after SyncScene, before the gate), with either argument: a frame
    // that runs PreSimulate and no Simulate (the editor's Pause, a scrub) reads not paused though the dial is paused LIVE, and the click
    // discard then reads the live conditions only.
    w.driver->Simulate({1.0f / 60.0f, 0.0, false, false});
    CHECK_MSG(w.driver->FramePaused(), "(the premise) the flag is set again by a block that ran paused");
    for (const bool discard : {true, false}) {
        w.driver->PreSimulate(discard);
        CHECK_MSG(!w.driver->FramePaused(), std::string(discard ? "PreSimulate(true)" : "PreSimulate(false)") + " clears the flag, and no Simulate follows: the frame reads not paused");
        w.driver->Simulate({1.0f / 60.0f, 0.0, false, false});
    }
    w.driver->PreSimulate(true);
    TimeControl::Get(w.registry).SetPaused(false);
    {
        const entt::entity probeButton = w.registry.create();
        w.registry.emplace<UIButtonComponent>(probeButton).clickPending = true;
        EntityIds::Assign(w.registry, probeButton);
        w.driver->CloseFrameInput(true);
        CHECK_MSG(w.registry.get<UIButtonComponent>(probeButton).clickPending, "no block ran and the dial is running: CloseFrameInput keeps the click (the live conditions only)");
        TimeControl::Get(w.registry).SetPaused(true);
        w.driver->CloseFrameInput(true);
        CHECK_MSG(!w.registry.get<UIButtonComponent>(probeButton).clickPending, "and with the dial paused live it drops it, though the frame's flag reads not paused");
        TimeControl::Get(w.registry).SetPaused(false);
        w.registry.destroy(probeButton);
    }

    // A frame whose gate is closed (the editor's Pause) runs no block, and reads false whatever the dial says.
    w.shouldSimulate = false;
    legacy::FrameIn in;
    in.deltaTime = 1.0f / 60.0f;
    appFrame(w, in);
    CHECK_MSG(!w.driver->FramePaused(), "a frame whose simulate block did not run reports not paused, though the dial IS paused");
    w.shouldSimulate = true;

    // The click discard reads it: a click pending, the dial paused at the start of the frame and resumed by a layer's OnUpdate.
    w.layers.Push(std::make_unique<ResumeFromUpdate>(), w.registry);
    const entt::entity button = w.registry.create();
    w.registry.emplace<UIButtonComponent>(button);
    EntityIds::Assign(w.registry, button);
    w.registry.get<UIButtonComponent>(button).clickPending = true;
    TimeControl::Get(w.registry).SetPaused(true);
    appFrame(w, in);
    CHECK_MSG(w.driver->FramePaused() && !TimeControl::Get(w.registry).paused, "the frame began paused and a layer resumed it");
    CHECK_MSG(!w.registry.get<UIButtonComponent>(button).clickPending, "so the click made in the pause menu is dropped, not handed to the first tick after it");
    // And the control: not paused at the start, the same click survives a frame that runs no tick.
    w.registry.get<UIButtonComponent>(button).clickPending = true;
    legacy::FrameIn quiet;
    quiet.deltaTime = 0.001f;
    appFrame(w, quiet);
    CHECK_MSG(!w.driver->FramePaused() && w.registry.get<UIButtonComponent>(button).clickPending, "a frame that began running keeps the pending click for the next tick");
    restInput();
}

size_t loggedTimes(const std::string& category, const std::string& needle) {
    size_t count = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.category == category && entry.message.find(needle) != std::string::npos) ++count;
    }
    return count;
}

void testTheStallGuardEndsAWatchedFreeRunAndSaysWhy() {
    // A layer pauses the game from OnUpdate (per-frame code, which the dial accepts) while a recording of 120 ticks is replayed.
    // With nobody watching (--frames) the replay is STALLED after kReplayStallFrames frames in a row with nothing running, ends,
    // and asks the process to quit; with a person watching it is never failed; and a replay that has run out is idle, not stalled.
    const std::string recording = recordedByTheOracle("stallguard", kMainScene, 1.0f / 60.0f, 120, nullptr);
    if (recording.empty()) return;
    const auto replayWithAPauseAt = [&](uint64_t pauseAt, bool nobodyWatching, int frames, int& stalledAfterFrame, int& pausedAfterFrame,
                                        size_t& logLines, std::string& verdict, bool& quit) {
        restInput();
        const size_t before = loggedTimes("Replay", "stalled at tick");
        DriverWorld w;
        stalledAfterFrame = -1;
        pausedAfterFrame = -1;
        quit = false;
        if (!startDriverWorld(w, kMainScene, {recording, ""})) {
            CHECK_MSG(false, "the replay world starts: " + w.error);
            return;
        }
        w.layers.Push(std::make_unique<PauseFromUpdate>(pauseAt), w.registry);
        legacy::FrameIn in;
        in.deltaTime = 1.0f / 60.0f;
        in.nobodyWatching = nobodyWatching;
        for (int frame = 0; frame < frames; ++frame) {
            appFrame(w, in);
            if (pausedAfterFrame < 0 && TimeControl::Get(w.registry).paused) pausedAfterFrame = frame;
            if (stalledAfterFrame < 0 && w.session->Stalled()) {
                stalledAfterFrame = frame;
                quit = Application::QuitRequested();
                Application::ClearQuitRequest();   // the latch is the process's: the next case must not start with it set
            }
        }
        std::ostringstream said;
        w.session->Finish(w.registry, "", said);
        verdict = said.str();
        logLines = loggedTimes("Replay", "stalled at tick") - before;
        Application::ClearQuitRequest();
        restInput();
    };

    int stalledAfter = -1;
    int pausedAfter = -1;
    size_t lines = 0;
    std::string verdict;
    bool quit = false;
    replayWithAPauseAt(40, true, 700, stalledAfter, pausedAfter, lines, verdict, quit);
    CHECK_MSG(pausedAfter >= 0, "the layer paused the game (the premise)");
    CHECK_MSG(stalledAfter == pausedAfter + static_cast<int>(TickPacer::kReplayStallFrames),
              "stalled exactly kReplayStallFrames frames after the pause (paused after frame " + std::to_string(pausedAfter) + ", stalled after " +
                  std::to_string(stalledAfter) + ")");
    CHECK_MSG(quit, "and the process is asked to quit, in the frame it was noted");
    CHECK_MSG(lines == 1, "and it says why, once, in the log: 'stalled at tick 40 of 120' (" + std::to_string(lines) + " lines)");
    CHECK_MSG(verdict.find("Replay stalled at tick 40 of 120 recorded") != std::string::npos && verdict.find("reproduced") == std::string::npos,
              "and the verdict on stdout is not a reproduction: " + verdict);

    replayWithAPauseAt(40, false, 700, stalledAfter, pausedAfter, lines, verdict, quit);
    CHECK_MSG(stalledAfter < 0 && !quit && lines == 0, "with a person watching, the same replay is never stalled and never asks to quit");

    replayWithAPauseAt(120, true, 700, stalledAfter, pausedAfter, lines, verdict, quit);
    CHECK_MSG(stalledAfter < 0 && !quit && lines == 0, "paused at the LAST recorded tick the replay is idle, not stalled");
}

// ---- the sinks, fed every tick ------------------------------------------------------------------------------------------------

struct HoldFromTick final : EngineLayer {
    size_t holdFrom{0};
    size_t holdTo{0};
    entt::entity sprite{entt::null};       // a flipbook, read after the tick's sprite pass
    std::vector<size_t> currentAtTick;     // [tick - 1]: how many events this tick was delivered
    std::vector<size_t> pendingAtTick;     // [tick - 1]: how many are waiting for a later tick
    std::vector<uint32_t> spriteAtTick;    // [tick - 1]: the bits of the flipbook's carried time
    const char* Name() const override { return "HoldFromTick"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const uint64_t tick = clockTick(registry);
        currentAtTick.push_back(EventQueue::Current(registry).size());
        pendingAtTick.push_back(EventQueue::Pending(registry).size());
        if (sprite != entt::null) spriteAtTick.push_back(Trace::FloatBits(registry.get<SpriteAnimationComponent>(sprite).elapsed));
        if (tick == holdFrom) {
            // Said in the same tick that asks for the hold: the event waits for the first tick that delivers.
            EventQueue::Event event{};
            event.name = EventQueue::NameId("kept_through_the_hold");
            EventQueue::Emit(registry, event);
            TimeControl::Get(registry).SetWorldHeld(true);
        }
        if (tick == holdTo) TimeControl::Get(registry).SetWorldHeld(false);
    }
};

void testTheSinksAreFedEveryTick() {
    // The frame's contact list is cleared at the start of Simulate and holds every tick's contacts when the frame ends; the debug
    // view's holds the LAST tick's (the behavioural form of the source-text case in test_debugdraw). A frame with no tick has an empty
    // frame list and keeps the debug list. A HELD tick (a world hold) clears the step contacts, so neither list holds anything from
    // it (M13: a held tick feeds the tracker nothing, so no trace column sees this), and the events a layer emitted in the tick that
    // asked for the hold are kept pending through it and delivered by the first tick after (M12).
    restInput();
    DriverWorld w;
    const PassingWorld passing = startPassingWorld(w, 0.0f, 0.1f);   // the ball starts inside the volume and overlaps it on every tick
    auto holdOwner = std::make_unique<HoldFromTick>();
    HoldFromTick* hold = holdOwner.get();
    hold->sprite = passing.sprite;
    hold->holdFrom = 12;
    hold->holdTo = 14;
    w.layers.Push(std::move(holdOwner), w.registry);
    legacy::FrameIn two;
    two.deltaTime = 1.0f / 30.0f;
    legacy::FrameIn one;
    one.deltaTime = 1.0f / 60.0f;
    legacy::FrameIn none;
    none.deltaTime = 0.005f;

    const auto perTick = [&](const SimulationDriver& driver) {
        return std::make_pair(driver.FrameContacts().size(), driver.DebugContacts().Held().size());
    };
    appFrame(w, two);   // two ticks, one contact each
    CHECK_MSG(perTick(*w.driver) == std::make_pair(size_t{2}, size_t{1}), "a frame of two ticks: the frame's list holds both ticks' contacts, the debug list the last tick's");
    appFrame(w, one);
    CHECK_MSG(perTick(*w.driver) == std::make_pair(size_t{1}, size_t{1}), "a frame of one tick: one in each");
    appFrame(w, none);
    CHECK_MSG(perTick(*w.driver) == std::make_pair(size_t{0}, size_t{1}),
              "a frame that ran no tick: the frame's list is cleared at the start of Simulate, and the debug list keeps the last tick's (the view does not blink)");
    // Ticks so far: 2 + 1 = 3. Run singly up to tick 11, then tick 12 asks for a hold (in the layer, after its physics), 13 and 14 are
    // held (14 releases it), and 15 runs again.
    for (int guard = 0; guard < 40 && clockTick(w.registry) < 11; ++guard) appFrame(w, one);
    appFrame(w, one);   // tick 12: asks for the hold; it is not held itself
    CHECK_MSG(perTick(*w.driver) == std::make_pair(size_t{1}, size_t{1}), "the tick that asks for a hold still runs: one contact");
    appFrame(w, one);   // tick 13: held
    CHECK_MSG(perTick(*w.driver) == std::make_pair(size_t{0}, size_t{0}),
              "a HELD tick feeds neither list: the solver did not run and the last step's contacts are not carried into it (M13)");
    CHECK_MSG(hold->currentAtTick.size() > 12 && hold->pendingAtTick.size() > 12, "the layer ran through tick 13 (" + std::to_string(hold->currentAtTick.size()) + " ticks)");
    CHECK_MSG(hold->currentAtTick.size() > 12 && hold->currentAtTick[12] == 0 && hold->pendingAtTick[12] == 1,
              "and a held tick delivers nothing and keeps what is pending: the event emitted in the tick that asked is still waiting (M12)");
    appFrame(w, one);   // tick 14: held, releases the hold
    CHECK_MSG(perTick(*w.driver) == std::make_pair(size_t{0}, size_t{0}), "the second held tick: still none");
    appFrame(w, one);   // tick 15
    CHECK_MSG(perTick(*w.driver) == std::make_pair(size_t{1}, size_t{1}), "the first tick after the hold feeds both lists again");
    CHECK_MSG(hold->currentAtTick.size() > 14 && hold->currentAtTick[14] == 1, "and delivers the event that waited through the hold");
    // The flipbooks do not run under a hold (the world's own time does not advance: SimulationClock::WorldSeconds), so the carried time a layer
    // reads in the two held ticks is the one tick 12 left, and the first tick after them carries on from it (X66: the flipbooks run held).
    CHECK_MSG(hold->spriteAtTick.size() > 14 && hold->spriteAtTick[11] != hold->spriteAtTick[10] && hold->spriteAtTick[12] == hold->spriteAtTick[11] &&
                  hold->spriteAtTick[13] == hold->spriteAtTick[11] && hold->spriteAtTick[14] != hold->spriteAtTick[13],
              "a flipbook advances in tick 12, stands still through the two held ticks (13 and 14) and advances again in tick 15");
    restInput();
}

// ---- nothing is read before it is written ---------------------------------------------------------------------------------------

struct HashLayer final : EngineLayer {
    std::vector<uint64_t> hashes;
    const char* Name() const override { return "HashLayer"; }
    void OnFixedUpdate(entt::registry& registry, float) override { hashes.push_back(StateHash::Compute(registry)); }
};

void testNothingIsReadBeforeItIsWritten() {
    // ASan does not see an uninitialised read and -ftrivial-auto-var-init does not reach member storage, so this is the unit-level
    // half of the check: the driver and the recording session are constructed (placement new, default-initialised) in storage first
    // filled with 0xA5 and then with 0x00, and the same world is run through each, recording. The hashes of every tick, the recording
    // and the verdict must be equal, and the flags a frame reads must read as a quiet frame before anything has run.
    struct Outcome {
        std::vector<uint64_t> hashes;
        std::string file;
        std::string end;
        bool quietBeforeTheFirstFrame{false};
    };
    const auto run = [](int fill, FrameFn frame_) {
        restInput();
        Outcome out;
        const fs::path path = scratchDirectory() / ("fill_" + std::to_string(fill) + ".replay");
        std::error_code ec;
        fs::remove(path, ec);
        DriverWorld w(fill);
        w.driver->SetVirtualView(640, 360);
        out.quietBeforeTheFirstFrame = !w.driver->FramePaused() && w.driver->FrameContacts().empty() && w.driver->DebugContacts().Held().empty() &&
                                       !w.session->Recording() && !w.session->Replaying() && !w.session->Diverged() && !w.session->Stalled() &&
                                       w.session->ReplayTickCount() == 0;
        if (!startDriverWorld(w, kMainScene, {"", path.string()})) {
            CHECK_MSG(false, "the world starts: " + w.error);
            return out;
        }
        auto probeOwner = std::make_unique<HashLayer>();
        HashLayer* hashes = probeOwner.get();
        w.layers.Push(std::move(probeOwner), w.registry);
        legacy::FrameIn in;
        in.deltaTime = 0.04f;
        for (int frame = 0; frame < 60; ++frame) frame_(w, in);
        std::ostringstream said;
        w.session->Finish(w.registry, path.string(), said);
        out.hashes = hashes->hashes;
        out.file = readTextFile(path);
        out.end = endText(w.registry, w.session->Diverged(), w.session->DivergedAtTick(), w.session->Stalled(), 0, w.sceneLoadedHookCalls);
        restInput();
        return out;
    };
    const Outcome plain = run(-1, appFrame);
    const Outcome patterned = run(0xA5, appFrame);
    const Outcome zeroed = run(0x00, appFrame);
    // And through RunFrame, with a virtual view: the members it added (the view's extent) are read before they are written by nothing either.
    const Outcome composite = run(-1, runFrame);
    const Outcome compositePatterned = run(0xA5, runFrame);
    const Outcome compositeZeroed = run(0x00, runFrame);
    CHECK_MSG(plain.hashes.size() >= 100, "the world ticked (" + std::to_string(plain.hashes.size()) + ")");
    for (const Outcome* out : {&plain, &patterned, &zeroed}) {
        CHECK_MSG(out->quietBeforeTheFirstFrame, "before its first frame a driver and a session read as quiet: nothing paused, no contacts, nothing recorded, replayed, diverged or stalled");
    }
    CHECK_MSG(patterned.hashes == plain.hashes && zeroed.hashes == plain.hashes, "the hash of every tick is the same whatever the storage held before the objects were built");
    CHECK_MSG(patterned.file == plain.file && zeroed.file == plain.file, "and so is the recording the run wrote");
    CHECK_MSG(patterned.end == plain.end && zeroed.end == plain.end, "and the run's end");
    CHECK_MSG(composite.hashes.size() >= 100 && compositePatterned.hashes == composite.hashes && compositeZeroed.hashes == composite.hashes,
              "RunFrame, with a virtual view: the hash of every tick is the same whatever the storage held");
    CHECK_MSG(compositePatterned.file == composite.file && compositeZeroed.file == composite.file && compositePatterned.end == composite.end &&
                  compositeZeroed.end == composite.end,
              "and so are its recording and its end");
    for (const Outcome* out : {&composite, &compositePatterned, &compositeZeroed}) {
        CHECK_MSG(out->quietBeforeTheFirstFrame, "before its first frame a driver that will run RunFrame reads as quiet too");
    }
}

// =============================================================================================================================
// THE FRAME'S OTHER PHASES (C4): PreSimulate, Interpolate, UpdateLayers, ResolveWorldTransforms, ApplyPendingSceneLoad and
// CloseFrameInput, each lifted out of SupersonicApp::Run at the statement where it stood
//
// Each case holds what a phase DOES when it is called. What `Run` hands each one (the discard expression, the editor's play state read
// after the UI) and the order Run calls them in are the source-text cases' (and, for the values no K line varies, the editor session's).
// The cases about the frame's ORDER take the frame as a function, so that the suite's copy of Run's text (appFrame) and the driver's own
// composite (RunFrame, called by `runFrame`) are both held to them.
// =============================================================================================================================


// A button with a stable id: what the click latch and the click discard act on.
entt::entity addButton(entt::registry& registry) {
    const entt::entity button = registry.create();
    registry.emplace<UIButtonComponent>(button);
    EntityIds::Assign(registry, button);
    return button;
}

// ---- PreSimulate: the input discard, SyncScene and the paused flag's clear ---------------------------------------------------

void testAPausedFrameDiscardsWhatNothingWillConsume() {
    // PreSimulate's argument is the expression Run evaluates at the statement where the discard stood: true when nothing is going to
    // consume this frame's input edges (the editor's Pause, a scrub, the game's own pause menu). What the app's expression MEANS is the
    // editor session's and the source-text case's; what PreSimulate does with it is held here. A press and a mouse movement made while
    // nothing was going to consume them are not handed to the first tick after the resume (the original bug: a character that jumped
    // and fired on frame one from input given a minute earlier); with the argument false they ARE handed to the first tick, which is
    // the control that shows the discard is the only thing that dropped them.
    for (const bool discard : {true, false}) {
        restInput();
        Input::BindActionKey("Fire", Key::Space);
        pressAndMove(false, 10.0f);   // an action seen for the first time is seeded with what it reads: this is the first look
        Input::BeginTickInput();
        Input::DiscardPendingTickInput();

        DriverWorld w;
        if (!startDriverWorld(w, kMainScene, {})) {
            CHECK_MSG(false, "the world starts: " + w.error);
            restInput();
            return;
        }
        auto probeOwner = std::make_unique<LatchProbe>();
        LatchProbe* probe = probeOwner.get();
        probe->button = addButton(w.registry);
        w.layers.Push(std::move(probeOwner), w.registry);

        pressAndMove(true, 25.0f);   // made while nothing was going to consume it
        w.driver->PreSimulate(discard);
        w.driver->Simulate({1.0f / 60.0f, 0.0, false, false});
        const std::string which = discard ? "PreSimulate(true)" : "PreSimulate(false)";
        CHECK_MSG(probe->rows.size() == 1, which + ": one tick runs");
        if (probe->rows.size() != 1) {
            restInput();
            return;
        }
        CHECK_MSG(probe->rows[0].pressed == !discard, which + (discard ? ": the press queued while paused is NOT handed to the first tick after the resume"
                                                                       : ": the press is handed to the first tick (the control: nothing discarded it)"));
        CHECK_MSG((probe->rows[0].mouse == glm::vec2(15.0f, 0.0f)) == !discard && (probe->rows[0].mouse == glm::vec2(0.0f)) == discard,
                  which + (discard ? ": and neither is the movement" : ": and so is the movement, whole (15 pixels)"));
        restInput();
    }
}

struct AnnounceFrame { const char* who; FrameFn frame; };

void announcedBeforeTheFirstTick(const AnnounceFrame& how) {
    // A layer is told its scene was replaced ONCE, however many replacements there were, before the first tick that could read a stale
    // handle. The call is PreSimulate's (LayerStack::SyncScene), which the frame makes before Simulate: here the frame is `how.frame`
    // (the suite's copy of Run's wiring, and RunFrame once it exists), and PreSimulate and Simulate are also called alone, so that a
    // call that moved below the tick (M14) is a visible change of order: Simulate alone announces nothing, PreSimulate alone announces
    // and runs no tick. WHAT THE REAL Run CALLS, and in what order, is the source-text order case's and K13's S line.
    const std::string who = std::string(how.who) + ": ";
    restInput();
    DriverWorld w;
    if (!startDriverWorld(w, kMainScene, {})) {
        CHECK_MSG(false, who + "the world starts: " + w.error);
        return;
    }
    auto probeOwner = std::make_unique<AnnounceProbe>();
    AnnounceProbe* probe = probeOwner.get();
    w.layers.Push(std::move(probeOwner), w.registry);
    legacy::FrameIn in;
    in.deltaTime = 1.0f / 60.0f;
    how.frame(w, in);
    CHECK_MSG(probe->log == std::vector<std::string>{"tick"}, who + "a layer pushed into the scene is not told of it: it ticks");

    // The scene is replaced twice between frames (a load applied at frame scope, then an undo): the next frame announces it once, and
    // BEFORE the tick.
    CHECK_MSG(SceneSerializer::Deserialize(w.registry, kParented).ok && SceneSerializer::Deserialize(w.registry, kMainScene).ok, who + "the scene is replaced twice");
    probe->log.clear();
    how.frame(w, in);
    CHECK_MSG(probe->log == (std::vector<std::string>{"scene", "tick"}),
              who + "the layer is told once, before its first tick of the new scene (got " + std::to_string(probe->log.size()) + " entries)");

    // Simulate alone, with no PreSimulate before it, announces nothing; PreSimulate alone announces and runs no tick.
    CHECK_MSG(SceneSerializer::Deserialize(w.registry, kParented).ok, who + "the scene is replaced again");
    probe->log.clear();
    w.driver->Simulate({in.deltaTime, 0.0, false, false});
    CHECK_MSG(probe->log == std::vector<std::string>{"tick"}, who + "Simulate does not announce a replaced scene by itself: the tick ran first");
    w.driver->PreSimulate(false);
    CHECK_MSG(probe->log == (std::vector<std::string>{"tick", "scene"}), who + "and PreSimulate, called afterwards, announces it after that tick, and runs no tick of its own");
    CHECK_MSG(SceneSerializer::Deserialize(w.registry, kMainScene).ok, who + "the scene is replaced once more");
    probe->log.clear();
    w.driver->PreSimulate(false);
    w.driver->Simulate({in.deltaTime, 0.0, false, false});
    CHECK_MSG(probe->log == (std::vector<std::string>{"scene", "tick"}), who + "PreSimulate before Simulate: the announcement precedes the tick");
    restInput();
}

void testASceneReplacedLastFrameIsAnnouncedBeforeTheFirstTick() {
    // C3 wrote this case with the suite's own three statements of Run's, and said that C4 would re-point it: it now goes through
    // SimulationDriver::PreSimulate, which holds the real SyncScene call.
    announcedBeforeTheFirstTick({"the app's frame (the suite's copy of Run's wiring)", appFrame});
    announcedBeforeTheFirstTick({"RunFrame", runFrame});
}

// ---- ApplyPendingSceneLoad ------------------------------------------------------------------------------------------------------

// How many entries of the log ring have this level, category and exact message: the load's two log lines are what an owner reads in the log to
// know a load happened or failed, and nothing in a world's state shows them.
size_t loggedExactly(Log::Level level, const std::string& category, const std::string& message) {
    size_t count = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.level == level && entry.category == category && entry.message == message) ++count;
    }
    return count;
}

size_t countTransforms(entt::registry& registry) {
    size_t count = 0;
    for (const entt::entity entity : registry.view<TransformComponent>()) {
        (void)entity;
        ++count;
    }
    return count;
}

// A world with the state a load clears or keeps: the 30 Hz smoke scene holds a trigger overlap on every tick, so after a few frames the
// tracker holds events and the debug view's held list holds the last tick's contacts, and a frame of 0.025 s leaves the pacer owed half a
// tick.
struct LoadWorld {
    DriverWorld w;
    bool started{false};
    explicit LoadWorld(const char* scene = "tests/smoke/debugdraw_30hz.scene") {
        started = startDriverWorld(w, scene, {});
        if (!started) return;
        legacy::FrameIn in;
        in.deltaTime = 0.025f;
        for (int frame = 0; frame < 6; ++frame) appFrame(w, in);
    }
    bool holdsState() const {
        return w.contactTracker.TrackedEntityCount() > 0 && !w.driver->DebugContacts().Held().empty() && w.pacer.Accumulator() > 0.0f;
    }
};

void testApplyPendingSceneLoadClearsAndResetsInOrder() {
    // The load is the frame's, applied below the UI (a panel that iterates the registry while a load clears it is the crash that
    // placement avoids). What it does, in this order: apply; on success log, clear the tracker (what was touching in the level just left
    // is not touching in this one) and the debug view's held list; on failure only log; then the host's hook, once, with the result,
    // whether the load worked or not; then the pacer is reset, so the new scene starts from a whole tick and the time the old one
    // was owed is not spent in it. Nothing pending does nothing at all, and the hook is not called.
    restInput();
    {
        // NOTHING PENDING: no clear, no reset, no hook.
        LoadWorld world;
        if (!world.started) {
            CHECK_MSG(false, "the load world starts: " + world.w.error);
            return;
        }
        DriverWorld& w = world.w;
        CHECK_MSG(world.holdsState(), "(the premise) after six frames the tracker holds events, the held list holds the last tick's contacts, and the pacer is owed time");
        const std::string tracker = Trace::Contacts(w.registry);
        const size_t held = w.driver->DebugContacts().Held().size();
        const float owed = w.pacer.Accumulator();
        w.driver->ApplyPendingSceneLoad();
        CHECK_MSG(w.sceneLoadedHookCalls == 0, "nothing pending: the hook is not called");
        CHECK_MSG(Trace::Contacts(w.registry) == tracker && w.driver->DebugContacts().Held().size() == held,
                  "nothing pending: the tracker and the held list are left alone");
        CHECK_MSG(w.pacer.Accumulator() == owed && owed > 0.0f, "nothing pending: the pacer is not reset");
    }
    {
        // A LOAD THAT WORKS: what the hook sees is the state AFTER the clears and BEFORE the reset, in that order.
        LoadWorld world;
        if (!world.started) {
            CHECK_MSG(false, "the load world starts: " + world.w.error);
            return;
        }
        DriverWorld& w = world.w;
        struct Seen { size_t tracked{99}; size_t held{99}; float owed{-1.0f}; bool ok{false}; std::string message; };
        Seen seen;
        w.atTheHook = [&](const SerializationResult& result) {
            seen.tracked = w.contactTracker.TrackedEntityCount();
            seen.held = w.driver->DebugContacts().Held().size();
            seen.owed = w.pacer.Accumulator();
            seen.ok = result.ok;
            seen.message = result.message;
        };
        w.sceneManager.RequestLoad(kParented);
        w.driver->ApplyPendingSceneLoad();
        CHECK_MSG(w.sceneLoadedHookCalls == 1, "a load that worked: the hook is called once (" + std::to_string(w.sceneLoadedHookCalls) + ")");
        CHECK_MSG(!w.lastHookResult.message.empty() && loggedExactly(Log::Level::Info, "SupersonicApp", w.lastHookResult.message) >= 1 &&
                      loggedExactly(Log::Level::Error, "SupersonicApp", w.lastHookResult.message) == 0,
                  "and the load's own message is logged at Info, in the category the app logged it in, and not as an error");
        CHECK_MSG(seen.ok && !seen.message.empty() && w.lastHookResult.ok, "and is handed the result of the load: ok, with its message");
        CHECK_MSG(seen.tracked == 0, "the tracker was cleared BEFORE the hook (" + std::to_string(seen.tracked) + " tracked entities were left)");
        CHECK_MSG(seen.held == 0, "and so was the held list");
        CHECK_MSG(seen.owed > 0.0f, "and the pacer was NOT yet reset when the hook ran: the reset is after it (owed " + std::to_string(seen.owed) + ")");
        CHECK_MSG(w.pacer.Accumulator() == 0.0f, "and it is reset by the time the call returns: the new scene starts from a whole tick");
        CHECK_MSG(!w.sceneManager.HasPending() && findByTag(w.registry, "parent") != entt::null, "the new scene is in, and nothing is pending any more");
        CHECK_MSG(w.contactTracker.TrackedEntityCount() == 0 && w.driver->DebugContacts().Held().empty(), "the tracker and the held list stay cleared");
        w.driver->ApplyPendingSceneLoad();
        CHECK_MSG(w.sceneLoadedHookCalls == 1, "a second call with nothing pending does not call the hook again");
    }
    {
        // A NEW SCENE (RequestNew) is a success of its own: its message is 'New scene.', the registry is the empty scene's.
        LoadWorld world;
        if (!world.started) {
            CHECK_MSG(false, "the load world starts: " + world.w.error);
            return;
        }
        DriverWorld& w = world.w;
        w.sceneManager.RequestNew();
        w.driver->ApplyPendingSceneLoad();
        CHECK_MSG(w.sceneLoadedHookCalls == 1 && w.lastHookResult.ok && w.lastHookResult.message == "New scene.", "a new scene: the hook is called once with 'New scene.'");
        CHECK_MSG(w.contactTracker.TrackedEntityCount() == 0 && w.driver->DebugContacts().Held().empty() && w.pacer.Accumulator() == 0.0f,
                  "and the tracker, the held list and the pacer are cleared as for a load");
    }
    {
        // A LOAD THAT FAILS leaves the old scene open, so what describes it stays (the tracker and the held list), the failure is
        // reported to the hook all the same (the editor's selection and undo stack are reset by a load it may not have asked for), and the
        // pacer is reset all the same.
        LoadWorld world;
        if (!world.started) {
            CHECK_MSG(false, "the load world starts: " + world.w.error);
            return;
        }
        DriverWorld& w = world.w;
        const std::string tracker = Trace::Contacts(w.registry);
        const size_t held = w.driver->DebugContacts().Held().size();
        const size_t entities = countTransforms(w.registry);
        struct Seen { size_t tracked{99}; size_t held{99}; float owed{-1.0f}; };
        Seen seen;
        w.atTheHook = [&](const SerializationResult&) {
            seen.tracked = w.contactTracker.TrackedEntityCount();
            seen.held = w.driver->DebugContacts().Held().size();
            seen.owed = w.pacer.Accumulator();
        };
        w.sceneManager.RequestLoad("tests/smoke/there_is_no_such_scene.scene");
        w.driver->ApplyPendingSceneLoad();
        CHECK_MSG(w.sceneLoadedHookCalls == 1 && !w.lastHookResult.ok && !w.lastHookResult.message.empty(),
                  "a load that failed: the hook is still called once, with the failure and its message");
        CHECK_MSG(loggedExactly(Log::Level::Error, "SupersonicApp", w.lastHookResult.message) >= 1 &&
                      loggedExactly(Log::Level::Info, "SupersonicApp", w.lastHookResult.message) == 0,
                  "and the failure is logged as an ERROR, in the app's category, and not as a load that worked");
        CHECK_MSG(Trace::Contacts(w.registry) == tracker && w.contactTracker.TrackedEntityCount() > 0 && seen.tracked == w.contactTracker.TrackedEntityCount(),
                  "the tracker is KEPT: the old scene is still open");
        CHECK_MSG(w.driver->DebugContacts().Held().size() == held && held > 0 && seen.held == held, "and so is the held list");
        CHECK_MSG(seen.owed > 0.0f && w.pacer.Accumulator() == 0.0f, "the pacer is reset after the hook all the same");
        CHECK_MSG(countTransforms(w.registry) == entities && entities > 0, "and the registry is the old scene's, untouched");
        CHECK_MSG(!w.sceneManager.HasPending(), "the failed request is spent: nothing is pending");
    }
    restInput();
}

void testTheLoadInfoIsPublishedBeforeTheHookAndTheNextFramesLayerReadsIt() {
    // S19, step 1. SceneManager::ApplyPending publishes a SceneLoadInfo for a load that worked; the driver's statements after it are
    // the ones above, so by the time the host's hook runs the info is there (the editor reads it as it reads the result) and the
    // tracker is already cleared; a layer is told by the NEXT frame's PreSimulate (the only caller of SyncScene) and finds the info of
    // that very load; a load that fails publishes nothing and tells nobody.
    restInput();
    LoadWorld world;
    if (!world.started) {
        CHECK_MSG(false, "the load world starts: " + world.w.error);
        return;
    }
    DriverWorld& w = world.w;
    struct Reader : EngineLayer {
        const char* Name() const override { return "load-info-reader"; }
        void OnSceneChanged(entt::registry& registry) override {
            ++told;
            const auto* info = registry.ctx().find<const SceneLoadInfo>();
            const auto* generation = registry.ctx().find<const SceneGeneration>();
            matched = info != nullptr && generation != nullptr && info->generation == generation->value;
            to = matched ? info->to : std::string();
        }
        int told{0};
        bool matched{false};
        std::string to;
    };
    auto owned = std::make_unique<Reader>();
    Reader* reader = owned.get();
    w.layers.Push(std::move(owned), w.registry);

    struct Seen { bool hasInfo{false}; std::string to; std::string message; size_t tracked{99}; uint64_t generation{0}; uint64_t infoGeneration{1}; };
    Seen seen;
    w.atTheHook = [&](const SerializationResult&) {
        const auto* info = w.registry.ctx().find<const SceneLoadInfo>();
        seen.hasInfo = info != nullptr;
        if (info != nullptr) {
            seen.to = info->to;
            seen.message = info->message;
            seen.infoGeneration = info->generation;
        }
        seen.tracked = w.contactTracker.TrackedEntityCount();
        seen.generation = w.registry.ctx().get<SceneGeneration>().value;
    };
    w.sceneManager.RequestLoad(kParented);
    w.driver->ApplyPendingSceneLoad();
    CHECK_MSG(seen.hasInfo && seen.to == kParented, "the hook runs with the info already published, and it names the scene that is open ('" + seen.to + "')");
    CHECK_MSG(seen.message == w.lastHookResult.message && !seen.message.empty() && seen.infoGeneration == seen.generation,
              "the info is the load's own: the message the hook is handed, and the generation the load produced");
    CHECK_MSG(seen.tracked == 0, "and the tracker was cleared before the hook as well (" + std::to_string(seen.tracked) + " tracked)");
    CHECK_MSG(reader->told == 0, "a layer is not told inside the load: the frame's PreSimulate does that");

    legacy::FrameIn in;
    in.deltaTime = 0.025f;
    appFrame(w, in);
    CHECK_MSG(reader->told == 1 && reader->matched && reader->to == kParented,
              "the next frame tells the layer once, and the info it finds is the load's (told " + std::to_string(reader->told) + ", to '" + reader->to + "')");

    // A load that fails: nothing published, nobody told, and the manager says so.
    w.sceneManager.RequestLoad("tests/smoke/there_is_no_such_scene.scene");
    w.driver->ApplyPendingSceneLoad();
    CHECK_MSG(seen.to == kParented && w.sceneManager.LastLoadFailed(), "a failed load leaves the info of the one that worked and is the manager's to report");
    appFrame(w, in);
    CHECK_MSG(reader->told == 1, "and tells no layer");
    restInput();
}

void testASceneLoadForgetsTheNavigationFocus() {
    // S14, stage 4. UINavigationState is a handle in the registry's CONTEXT, which a scene load's registry.clear() does not touch, and a loader that makes entities with the handles
    // it was given can put a different element under the very same handle. The load forgets it (UIInput::ResetNavigation) once the new scene is in; a load that failed leaves
    // the old scene open and so leaves its focus; a registry that never navigated is not given a state by a load.
    restInput();
    {
        LoadWorld world;
        if (!world.started) {
            CHECK_MSG(false, "the load world starts: " + world.w.error);
            return;
        }
        DriverWorld& w = world.w;
        UICanvas::UINavigationState state;
        state.focused = w.registry.view<TransformComponent>().front();
        state.ringVisible = true;
        w.registry.ctx().insert_or_assign(state);
        w.registry.ctx().insert_or_assign(UICanvas::UINavInput{});

        w.driver->ApplyPendingSceneLoad();
        CHECK_MSG(w.registry.ctx().get<UICanvas::UINavigationState>().focused != entt::null, "nothing pending: the focus is left alone");

        w.sceneManager.RequestLoad("tests/smoke/there_is_no_such_scene.scene");
        w.driver->ApplyPendingSceneLoad();
        const auto& kept = w.registry.ctx().get<UICanvas::UINavigationState>();
        CHECK_MSG(kept.focused != entt::null && kept.ringVisible, "a load that failed leaves the old scene open and its focus with it");

        UICanvas::UINavInput waiting;
        waiting.down = true;
        w.registry.ctx().insert_or_assign(waiting);
        w.sceneManager.RequestLoad(kParented);
        w.driver->ApplyPendingSceneLoad();
        const auto& after = w.registry.ctx().get<UICanvas::UINavigationState>();
        CHECK_MSG(after.focused == entt::null && !after.ringVisible, "a load that worked forgets the focus and the ring");
        CHECK_MSG(!w.registry.ctx().get<UICanvas::UINavInput>().down, "and an input that was waiting for the next frame, which was the old scene's");

        state.focused = w.registry.view<TransformComponent>().front();
        state.ringVisible = true;
        w.registry.ctx().insert_or_assign(state);
        w.sceneManager.RequestNew();
        w.driver->ApplyPendingSceneLoad();
        CHECK_MSG(w.registry.ctx().get<UICanvas::UINavigationState>().focused == entt::null, "and so does a new scene");
    }
    {
        LoadWorld world;
        if (!world.started) {
            CHECK_MSG(false, "the load world starts: " + world.w.error);
            return;
        }
        DriverWorld& w = world.w;
        w.sceneManager.RequestLoad(kParented);
        w.driver->ApplyPendingSceneLoad();
        CHECK_MSG(w.registry.ctx().find<UICanvas::UINavigationState>() == nullptr && w.registry.ctx().find<UICanvas::UINavInput>() == nullptr,
                  "a game that never navigated has no state made for it by a load");
    }
    restInput();
}

void testTheSceneLoadedHookIsReadWhenItIsCalled() {
    // The app's hook is a lambda that reads m_editorLayer AT CALL TIME: the editor layer is made later in the constructor than the
    // driver is built, and a lambda that had captured `m_editorLayer.get()` when the driver was built would hold a null, and the null
    // guard of the original (`if (m_editorLayer)`) would turn that into silence: the editor's selection and undo stack stale after a
    // load, with no hash, trace or test to show it. Here a driver is built with a hook that reads `late` when it is called, and `late` is
    // created, replaced and destroyed after the driver exists.
    restInput();
    DriverWorld w;
    if (!startDriverWorld(w, kMainScene, {})) {
        CHECK_MSG(false, "the world starts: " + w.error);
        return;
    }
    struct Late { int calls{0}; SerializationResult last; };
    std::unique_ptr<Late> late;
    SimulationDriver driver(SimulationDriver::Parts{w.registry, w.layers, w.pacer, w.contactTracker, w.sceneManager, *w.session},
                            [&late](const SerializationResult& result) {
                                if (late) {
                                    ++late->calls;
                                    late->last = result;
                                }
                            });
    // Before the editor layer exists: the load is applied, the hook finds nobody, nothing crashes, and the pacer is reset.
    w.sceneManager.RequestLoad(kParented);
    driver.ApplyPendingSceneLoad();
    CHECK_MSG(findByTag(w.registry, "parent") != entt::null && !w.sceneManager.HasPending(), "a load with no editor layer yet is applied");
    // The editor layer arrives AFTER the driver was built; the next load must reach it.
    late = std::make_unique<Late>();
    w.sceneManager.RequestLoad(kMainScene);
    driver.ApplyPendingSceneLoad();
    CHECK_MSG(late->calls == 1 && late->last.ok, "a layer that exists only after the driver was built is handed the load: the hook reads it when it is called");
    // A failed load is handed to it too.
    w.sceneManager.RequestLoad("tests/smoke/there_is_no_such_scene.scene");
    driver.ApplyPendingSceneLoad();
    CHECK_MSG(late->calls == 2 && !late->last.ok, "and so is a failed one");
    // And the editor layer going away again is silence, not a crash.
    late.reset();
    w.sceneManager.RequestLoad(kParented);
    driver.ApplyPendingSceneLoad();
    CHECK_MSG(findByTag(w.registry, "parent") != entt::null, "with the layer gone the next load is applied without a hook to call");
    // A driver built with no hook at all (a headless host has no editor) loads as well.
    SimulationDriver bare(SimulationDriver::Parts{w.registry, w.layers, w.pacer, w.contactTracker, w.sceneManager, *w.session});
    w.sceneManager.RequestLoad(kMainScene);
    bare.ApplyPendingSceneLoad();
    CHECK_MSG(findByTag(w.registry, "parent") == entt::null && !w.sceneManager.HasPending(), "a driver with no hook at all applies the load and calls nobody");
    restInput();
}

// ---- CloseFrameInput: the click discard and the tracker's republish ---------------------------------------------------------------

void testCloseFrameInputDropsClicksNothingWillConsumeAndRepublishesTheTracker() {
    // Clicks are computed by the UI pass inside BuildUI, which runs AFTER the tick loop, so the discard sits at the END of the frame and
    // reads the play state AS THE UI LEFT IT (the editor can press Stop there: that is why the app hands its argument read after the
    // UI) and the state the frame BEGAN with (a menu's own OnUpdate may have resumed the game earlier in the same frame) and the dial as
    // it stands. A hit-stop and a scale of 0 keep a click, as they keep a key. Then the tracker's pointer is published again, because
    // a scene load clears the registry and a stale context entry is worse than a missing one.
    restInput();
    DriverWorld w;
    if (!startDriverWorld(w, kMainScene, {})) {
        CHECK_MSG(false, "the world starts: " + w.error);
        return;
    }
    const entt::entity button = addButton(w.registry);
    const auto pendingAfter = [&](bool shouldSimulateNow) {
        w.registry.get<UIButtonComponent>(button).clickPending = true;
        w.driver->CloseFrameInput(shouldSimulateNow);
        return w.registry.get<UIButtonComponent>(button).clickPending;
    };
    TimeControl& dial = TimeControl::Get(w.registry);
    CHECK_MSG(pendingAfter(true), "playing, not paused, the dial running: a click waits for the next tick (the control: nothing discards it)");
    CHECK_MSG(!pendingAfter(false), "the editor is not playing (Stop pressed in the UI, or the editor's Pause): the click is dropped");
    dial.RequestHitStop(0.1f);
    CHECK_MSG(pendingAfter(true), "a hit-stop keeps a click for the first tick after it, as it keeps a key");
    dial.SetPaused(true);
    CHECK_MSG(!pendingAfter(true), "the game's own pause (the dial as it stands) drops it");
    dial.SetPaused(false);
    CHECK_MSG(pendingAfter(true), "and resumed, it is kept again");

    // The state the frame BEGAN with: paused when the ticks were paced, resumed by a layer's OnUpdate before the click discard.
    dial.SetPaused(true);
    w.driver->Simulate({1.0f / 60.0f, 0.0, false, false});
    CHECK_MSG(w.driver->FramePaused(), "(the premise) the frame began paused");
    dial.SetPaused(false);
    CHECK_MSG(!pendingAfter(true), "paused at the start of the frame and resumed since: the click made in the pause menu is still dropped");
    w.driver->PreSimulate(false);
    CHECK_MSG(!w.driver->FramePaused() && pendingAfter(true), "and the next frame, which began running, keeps it");

    // Text fields: an Enter pressed in the same stretch is dropped with the clicks.
    const entt::entity field = w.registry.create();
    w.registry.emplace<UITextFieldComponent>(field).submitPending = true;
    EntityIds::Assign(w.registry, field);
    w.driver->CloseFrameInput(false);
    CHECK_MSG(!w.registry.get<UITextFieldComponent>(field).submitPending, "an Enter nothing will consume is dropped with the clicks");

    // The tracker's pointer is published again, whatever the registry's context held: absent, or another tracker's.
    w.registry.ctx().erase<ContactTracker*>();
    w.driver->CloseFrameInput(true);
    const auto* found = w.registry.ctx().find<ContactTracker*>();
    CHECK_MSG(found != nullptr && *found == &w.contactTracker, "the tracker's pointer is republished when the context lost it");
    ContactTracker other;
    w.registry.ctx().insert_or_assign<ContactTracker*>(&other);
    w.driver->CloseFrameInput(true);
    found = w.registry.ctx().find<ContactTracker*>();
    CHECK_MSG(found != nullptr && *found == &w.contactTracker, "and when it held a stale one");
    restInput();
}

// ---- A widget that changed is an event, the tick after, and a replay hears the recorded ones (S14, stage 3) -------------------------------

struct ValueEventProbe final : EngineLayer {
    std::vector<std::vector<EventQueue::Event>> delivered;   // [tick]: the events that tick was delivered
    const char* Name() const override { return "ValueEventProbe"; }
    void OnFixedUpdate(entt::registry& registry, float) override { delivered.push_back(EventQueue::Current(registry)); }
};

// What a frame of the UI pass leaves when a person used the widgets: a toggle checked and a slider moved, each with the change held for the next tick.
struct ValueWidgets {
    entt::entity toggle{entt::null};
    entt::entity slider{entt::null};
};

ValueWidgets addValueWidgets(entt::registry& registry) {
    ValueWidgets widgets;
    widgets.toggle = registry.create();
    registry.emplace<UIToggleComponent>(widgets.toggle);
    EntityIds::Assign(registry, widgets.toggle);
    widgets.slider = registry.create();
    registry.emplace<UISliderComponent>(widgets.slider);
    EntityIds::Assign(registry, widgets.slider);
    return widgets;
}

void testAChangedWidgetIsAnEventTheTickAfterAndAReplayHearsTheRecordedOnes() {
    // The edges come from BeginTickClicks (live) or from the file (a replay), and EmitValueChangedEvents turns them into UI_VALUE_CHANGED inside the tick's layers step. So the
    // event is the tick's, it is delivered a tick later (rule 1 of the queue), it is part of the pending state the checkpoint hashes, and a replay emits exactly what the
    // recording did whatever the watcher's mouse does between ticks.
    constexpr size_t kFrames = 7;
    const fs::path file = scratchDirectory() / "widget_events.replay";
    std::error_code ec;
    fs::remove(file, ec);
    legacy::FrameIn one;
    one.deltaTime = 1.0f / 60.0f;

    restInput();
    std::vector<std::vector<EventQueue::Event>> recorded;
    std::vector<uint64_t> ids;
    {
        DriverWorld w;
        if (!startDriverWorld(w, kMainScene, {"", file.string()})) {
            CHECK_MSG(false, "the recording world starts: " + w.error);
            return;
        }
        const ValueWidgets widgets = addValueWidgets(w.registry);
        ids = {EntityIds::Of(w.registry, widgets.toggle), EntityIds::Of(w.registry, widgets.slider)};
        auto probeOwner = std::make_unique<ValueEventProbe>();
        ValueEventProbe* probe = probeOwner.get();
        w.layers.Push(std::move(probeOwner), w.registry);
        for (size_t frame = 0; frame < kFrames; ++frame) {
            if (frame == 1) {   // the UI pass checked the toggle between frame 0's tick and frame 1's
                auto& toggle = w.registry.get<UIToggleComponent>(widgets.toggle);
                toggle.checked = true;
                toggle.changedPending = true;
            }
            if (frame == 3) {
                auto& slider = w.registry.get<UISliderComponent>(widgets.slider);
                slider.value = 0.8f;
                slider.changedPending = true;
            }
            appFrame(w, one);
        }
        std::ostringstream said;
        CHECK_MSG(w.session->Finish(w.registry, file.string(), said), "the recording is written");
        recorded = probe->delivered;
        CHECK_MSG(recorded.size() == kFrames, "a tick a frame");
        if (recorded.size() == kFrames) {
            // The toggle was heard by tick 1 and is delivered to tick 2; the slider's by tick 3, delivered to tick 4; nothing else.
            // (The first tick of a world is also delivered the SCENE_LOADED the queue makes up, which is not one of these.)
            const auto valueEvents = [&](size_t tick) {
                std::vector<EventQueue::Event> mine;
                for (const EventQueue::Event& event : recorded[tick]) {
                    if (event.kind == EventQueue::kUiValueChanged) mine.push_back(event);
                }
                return mine;
            };
            for (size_t tick = 0; tick < kFrames; ++tick) {
                const size_t wanted = (tick == 2 || tick == 4) ? 1 : 0;
                CHECK_MSG(valueEvents(tick).size() == wanted, "tick " + std::to_string(tick) + " is delivered " + std::to_string(wanted) + " value event(s), the tick after the tick that heard the change");
            }
            if (valueEvents(2).size() == 1 && valueEvents(4).size() == 1) {
                const EventQueue::Event toggled = valueEvents(2)[0];
                CHECK_MSG(toggled.kind == EventQueue::kUiValueChanged && toggled.name == 0 && toggled.source == ids[0] && toggled.target == 0 &&
                              toggled.value[0] == 1.0f && toggled.value[1] == 0.0f,
                          "the toggle's event names the toggle, says 1 (checked) and that it is a toggle");
                const EventQueue::Event slid = valueEvents(4)[0];
                CHECK_MSG(slid.kind == EventQueue::kUiValueChanged && slid.source == ids[1] && slid.value[0] == 0.8f && slid.value[1] == 1.0f,
                          "the slider's event names the slider, says its value and that it is a slider");
            }
        }
        CHECK_MSG(EventQueue::Pending(w.registry).empty(), "and nothing is left waiting at the end");
    }
    const InputRecording back = InputRecording::Load(file.string());
    CHECK_MSG(back.ok && back.ticks.size() == kFrames, "the recording reads back: " + back.error);
    const std::string text = readTextFile(file);
    CHECK_MSG(text.rfind("SUPERSONICREPLAY 3\n", 0) == 0 && text.find(" uiv ") != std::string::npos, "and it is a version 3 file with the widgets' values in it");

    // The replay: the same widgets, and a live pointer that drags the slider and clicks the toggle between EVERY two ticks.
    restInput();
    {
        DriverWorld w;
        if (!startDriverWorld(w, kMainScene, {file.string(), ""})) {
            CHECK_MSG(false, "the replay world starts: " + w.error);
            return;
        }
        const ValueWidgets widgets = addValueWidgets(w.registry);
        CHECK_MSG(EntityIds::Of(w.registry, widgets.toggle) == ids[0] && EntityIds::Of(w.registry, widgets.slider) == ids[1], "the replay's widgets have the recording's ids");
        auto probeOwner = std::make_unique<ValueEventProbe>();
        ValueEventProbe* probe = probeOwner.get();
        w.layers.Push(std::move(probeOwner), w.registry);
        for (size_t frame = 0; frame < kFrames; ++frame) {
            auto& toggle = w.registry.get<UIToggleComponent>(widgets.toggle);
            auto& slider = w.registry.get<UISliderComponent>(widgets.slider);
            toggle.checked = frame % 2 == 0;
            toggle.changedPending = true;
            slider.value = 0.99f;
            slider.changedPending = true;
            appFrame(w, one);
        }
        CHECK_MSG(probe->delivered.size() == kFrames, "the replay ran every recorded tick");
        bool same = probe->delivered.size() == recorded.size();
        for (size_t tick = 0; same && tick < recorded.size(); ++tick) {
            same = probe->delivered[tick].size() == recorded[tick].size();
            for (size_t i = 0; same && i < recorded[tick].size(); ++i) {
                same = std::memcmp(&probe->delivered[tick][i], &recorded[tick][i], sizeof(EventQueue::Event)) == 0;
            }
        }
        CHECK_MSG(same, "the replay is delivered the very events the recording was, on the very ticks, whatever the live mouse did");
        std::ostringstream verdict;
        CHECK_MSG(w.session->Finish(w.registry, "", verdict) && !w.session->Diverged(), "and the checkpoints agree: the pending events are in the hash and the replay's match the run's: " + verdict.str());
    }
    restInput();
}

// ---- UpdateLayers and ResolveWorldTransforms --------------------------------------------------------------------------------

struct UpdateProbe final : EngineLayer {
    std::vector<uint32_t> deltaBits;
    std::vector<glm::vec3> ballAtUpdate;
    entt::entity ball{entt::null};
    int ticks{0};
    const char* Name() const override { return "UpdateProbe"; }
    void OnFixedUpdate(entt::registry&, float) override { ++ticks; }
    void OnUpdate(entt::registry& registry, float deltaTime) override {
        deltaBits.push_back(Trace::FloatBits(deltaTime));
        if (ball != entt::null) ballAtUpdate.push_back(registry.get<TransformComponent>(ball).position);
    }
};

void testUpdateLayersHandsTheLayersTheDeltaTheFrameWasFed() {
    // The per-frame half of the layers, with the raw delta the frame was fed (not the tick's, not the dial's): the bits it was handed are
    // the bits it reads. A layer's OnUpdate is not part of the tick (Simulate does not call it), and it runs once however many ticks the
    // frame ran, or none.
    restInput();
    DriverWorld w;
    if (!startDriverWorld(w, kMainScene, {})) {
        CHECK_MSG(false, "the world starts: " + w.error);
        return;
    }
    auto probeOwner = std::make_unique<UpdateProbe>();
    UpdateProbe* probe = probeOwner.get();
    w.layers.Push(std::move(probeOwner), w.registry);
    const float delta = 0.0123f;
    w.driver->Simulate({delta, 0.0, false, false});
    CHECK_MSG(probe->deltaBits.empty(), "Simulate does not call the layers' OnUpdate");
    w.driver->UpdateLayers(delta);
    w.driver->UpdateLayers(0.5f);
    CHECK_MSG(probe->deltaBits.size() == 2 && probe->deltaBits[0] == Trace::FloatBits(delta) && probe->deltaBits[1] == Trace::FloatBits(0.5f),
              "UpdateLayers calls every layer's OnUpdate once a call, with the delta it was handed, bit for bit");
    CHECK_MSG(probe->ticks == 0, "and runs no tick");
    restInput();
}

void everyFrameResolvesTheWorldMatricesTwiceAndALoadedSceneHasACacheByTheEndOfIt(const AnnounceFrame& how) {
    // The frame resolves the parent/child graph twice, on purpose (CONTRIBUTING.md): once before the editor runs, so the gizmo and picking
    // see this frame's matrices, and once after the UI, because the editor may have moved, reparented or created entities and rendering
    // reads the matrices. `[Sim] transformPasses` counts each call (tools/check.sh speed holds the count over four scenes: an added or a
    // dropped pass). And a scene loaded in frame N has a cache by the END of frame N only because the second pass is after the load: the
    // first one ran on the scene that was just left (M17).
    const std::string who = std::string(how.who) + ": ";
    restInput();
    DriverWorld w;
    if (!startDriverWorld(w, kMainScene, {})) {
        CHECK_MSG(false, who + "the world starts: " + w.error);
        return;
    }
    w.registry.ctx().emplace<SimCounts>();
    w.layers.Push(std::make_unique<Trace::LoadExtra>(8, kParented), w.registry);
    legacy::FrameIn in;
    in.deltaTime = 0.04f;
    bool loadedInThisFrame = false;
    int framesChecked = 0;
    for (int frame = 0; frame < 6; ++frame) {
        const uint32_t before = w.registry.ctx().get<SimCounts>().transformPasses;
        const bool hadParent = findByTag(w.registry, "parent") != entt::null;
        how.frame(w, in);
        const uint32_t after = w.registry.ctx().get<SimCounts>().transformPasses;
        CHECK_MSG(after - before == 2, who + "frame " + std::to_string(frame) + " resolved the world matrices " + std::to_string(after - before) + " time(s): exactly two passes");
        ++framesChecked;
        if (!hadParent && findByTag(w.registry, "parent") != entt::null) {
            loadedInThisFrame = true;
            size_t missing = 0;
            size_t seen = 0;
            for (const entt::entity entity : w.registry.view<TransformComponent>()) {
                ++seen;
                missing += w.registry.all_of<WorldTransformComponent>(entity) ? 0 : 1;
            }
            CHECK_MSG(seen > 0 && missing == 0,
                      who + "the scene loaded in this frame has a world matrix on every entity by the end of the frame (" + std::to_string(missing) + " of " + std::to_string(seen) + " have none)");
            break;
        }
    }
    CHECK_MSG(loadedInThisFrame && framesChecked >= 2, who + "the load was applied inside the frames run (the premise)");
    restInput();
}

void testEveryFrameResolvesTheWorldMatricesTwiceAndALoadedSceneHasACacheByTheEndOfIt() {
    everyFrameResolvesTheWorldMatricesTwiceAndALoadedSceneHasACacheByTheEndOfIt({"the app's frame (the suite's copy of Run's wiring)", appFrame});
    everyFrameResolvesTheWorldMatricesTwiceAndALoadedSceneHasACacheByTheEndOfIt({"RunFrame", runFrame});
}

// ---- Interpolate: H3 and H1 x H3 in unit form -----------------------------------------------------------------------------------

struct PoseProbe final : EngineLayer {
    entt::entity ball{entt::null};
    std::vector<uint64_t> hashInTick;                 // after that tick's physics
    std::vector<uint64_t> hashAtUpdate;               // in OnUpdate, once a frame, after Interpolate
    std::vector<glm::vec3> positionAtUpdate;
    const char* Name() const override { return "PoseProbe"; }
    void OnFixedUpdate(entt::registry& registry, float) override { hashInTick.push_back(StateHash::Compute(registry)); }
    void OnUpdate(entt::registry& registry, float) override {
        hashAtUpdate.push_back(StateHash::Compute(registry));
        positionAtUpdate.push_back(registry.get<TransformComponent>(ball).position);
    }
};

void theFinalHashIsOfTheDrawnPose(const AnnounceFrame& how) {
    // H3 (a finding, pinned and not repaired). InterpolationSystem::BeginTick puts the authoritative pose back before every tick, so a
    // hash taken INSIDE a tick (every recorded checkpoint) is the same with or without an interpolated entity; but the frame ends with
    // Interpolate, which writes the DRAWN pose (previous + (current - previous) * alpha) into the very TransformComponent the hash folds,
    // so a hash taken after the frame is of the picture. `finishRecording`'s final checkpoint is taken there. Two identical worlds, one
    // ball with an InterpolatedTransformComponent and one without, at 1.5 ticks a frame (alpha 0.5 and 0 in turn): the same hashes in
    // every tick, a different hash after every frame that ran a tick, and a layer's OnUpdate already reads the drawn pose (Interpolate
    // is before the layers, M15).
    const std::string who = std::string(how.who) + ": ";
    restInput();
    DriverWorld plain;
    DriverWorld drawn;
    const PassingWorld pw = startPassingWorld(plain, -30.0f, 5.0f);
    const PassingWorld dw = startPassingWorld(drawn, -30.0f, 5.0f);
    drawn.registry.emplace<InterpolatedTransformComponent>(dw.ball);
    auto plainProbe = std::make_unique<PoseProbe>();
    plainProbe->ball = pw.ball;
    auto drawnProbe = std::make_unique<PoseProbe>();
    drawnProbe->ball = dw.ball;
    PoseProbe* plainRows = plainProbe.get();
    PoseProbe* drawnRows = drawnProbe.get();
    plain.layers.Push(std::move(plainProbe), plain.registry);
    drawn.layers.Push(std::move(drawnProbe), drawn.registry);
    // Two cadences: a frame as long as the tick (alpha 0: the drawn pose is the one BEFORE the last tick, one tick stale) and 1.5 ticks a frame
    // (alpha 0.5 after a frame of one tick; after the frame of two, whatever float arithmetic leaves of the remainder).
    size_t framesWithATick = 0;
    size_t framesThatShouldDiffer = 0;
    size_t framesThatDiffer = 0;
    size_t framesAtAlphaZero = 0;
    size_t framesAtAlphaHalf = 0;
    bool drawnBetween = true;
    bool updateSawTheDrawnPose = true;
    std::string firstBadFrame;
    for (int frame = 0; frame < 60; ++frame) {
        legacy::FrameIn in;
        in.deltaTime = frame < 20 ? 1.0f / 60.0f : 0.025f;
        how.frame(plain, in);
        how.frame(drawn, in);
        if (drawn.pacer.Ticks() == 0) continue;
        ++framesWithATick;
        const auto& interp = drawn.registry.get<InterpolatedTransformComponent>(dw.ball);
        const glm::vec3 position = drawn.registry.get<TransformComponent>(dw.ball).position;
        const float alpha = drawn.pacer.Alpha();
        const bool differs = StateHash::Compute(plain.registry) != StateHash::Compute(drawn.registry);
        // Below a whole tick's remainder the picture is not the authoritative pose, and the hash of it is not the plain world's. (Except in the
        // entity's very first tick, when there is no previous state to come from: the two ends are the same, and the picture sits still.)
        if (alpha < 0.99f && interp.previousPosition != interp.currentPosition) {
            ++framesThatShouldDiffer;
            framesThatDiffer += differs ? 1 : 0;
        }
        framesAtAlphaZero += alpha == 0.0f ? 1 : 0;
        const float expected = interp.previousPosition.x + (interp.currentPosition.x - interp.previousPosition.x) * alpha;
        const bool between = position.x >= interp.previousPosition.x - 1e-6f && position.x <= interp.currentPosition.x + 1e-6f && std::fabs(position.x - expected) < 1e-4f;
        if (!between && firstBadFrame.empty()) {
            firstBadFrame = "frame " + std::to_string(frame) + ": alpha " + std::to_string(alpha) + ", previous " + std::to_string(interp.previousPosition.x) +
                            ", current " + std::to_string(interp.currentPosition.x) + ", drawn " + std::to_string(position.x);
        }
        drawnBetween = drawnBetween && between;
        if (alpha > 0.4f && alpha < 0.6f) {
            ++framesAtAlphaHalf;
            drawnBetween = drawnBetween && position.x != interp.currentPosition.x && position.x != interp.previousPosition.x;
        }
        updateSawTheDrawnPose = updateSawTheDrawnPose && !drawnRows->positionAtUpdate.empty() && drawnRows->positionAtUpdate.back() == position;
    }
    CHECK_MSG(framesWithATick >= 50 && framesAtAlphaZero >= 15 && framesAtAlphaHalf >= 10,
              who + "the world ran ticks at alpha 0 and at alpha 0.5 (the premise): " + std::to_string(framesWithATick) + " frames with a tick, " + std::to_string(framesAtAlphaZero) +
                  " at alpha 0, " + std::to_string(framesAtAlphaHalf) + " at alpha 0.5");
    CHECK_MSG(plainRows->hashInTick.size() >= 60 && plainRows->hashInTick == drawnRows->hashInTick,
              who + "the hash taken inside every tick is the same with and without the interpolated component: the tick reads the authoritative pose");
    CHECK_MSG(framesThatShouldDiffer >= 30 && framesThatDiffer == framesThatShouldDiffer,
              who + "the hash after a frame is of the DRAWN pose: it differs from the plain world's after every frame whose alpha is below a whole tick (" +
                  std::to_string(framesThatDiffer) + " of " + std::to_string(framesThatShouldDiffer) + ")");
    CHECK_MSG(drawnBetween, who + "and the drawn pose is previous + (current - previous) * alpha: halfway at alpha 0.5, the pose before the last tick at alpha 0 (" + firstBadFrame + ")");
    CHECK_MSG(updateSawTheDrawnPose, who + "a layer's OnUpdate already reads the drawn pose: Interpolate is before the layers' OnUpdate");
    CHECK_MSG(plainRows->hashAtUpdate.size() >= 25 && plainRows->hashAtUpdate != drawnRows->hashAtUpdate, who + "(and so are the hashes a layer takes in OnUpdate)");
    restInput();
}

void testTheFinalHashIsOfTheDrawnPose() {
    theFinalHashIsOfTheDrawnPose({"the app's frame (the suite's copy of Run's wiring)", appFrame});
    theFinalHashIsOfTheDrawnPose({"RunFrame", runFrame});
}

void aChildUnderAnInterpolatedParentReadsTheDrawnPoseOfTheLastFrame(const AnnounceFrame& how) {
    // H1 x H3 (a finding, pinned and not repaired; an endorsement of nothing). The parent matrix a tick's physics reads is the cache the
    // last frame's SECOND transform pass left (H1), and Interpolate writes the drawn pose before BOTH passes, while BeginTick restores
    // only the TransformComponent and never the cache: so a child collider under an INTERPOLATED parent is simulated, in the next frame's
    // ticks, from the parent's drawn pose of the last frame, which depends on the alpha that frame ended with, that is on the frame's
    // cadence. At 1/60 the alpha is 0 and the effect hides (it draws the pose before the last tick, one tick stale); at any other cadence
    // the cache is a pose the parent was never at in a tick. Held here by what the first tick of each frame reads (the drawn pose, never
    // the authoritative one) and by the result: the same world with the parent interpolated and without, at the same cadence, puts the
    // ball somewhere else.
    const std::string who = std::string(how.who) + ": ";
    struct Run {
        CacheProbe* probe{nullptr};
        std::map<uint64_t, glm::vec3> ballAtTick;
        bool started{false};
    };
    struct BallProbe final : EngineLayer {
        entt::entity ball{entt::null};
        std::map<uint64_t, glm::vec3>* at{nullptr};
        const char* Name() const override { return "BallProbe"; }
        void OnFixedUpdate(entt::registry& registry, float) override { (*at)[clockTick(registry)] = registry.get<TransformComponent>(ball).position; }
    };
    const auto run = [&](bool interpolateTheParent, float step, int frames, Run& out, std::unique_ptr<DriverWorld>& world) {
        restInput();
        world = std::make_unique<DriverWorld>();
        if (!startDriverWorld(*world, kParented, {})) return;
        out.started = true;
        if (interpolateTheParent) world->layers.Push(std::make_unique<Trace::InterpolateExtra>("parent"), world->registry);
        auto probeOwner = std::make_unique<CacheProbe>();
        out.probe = probeOwner.get();
        out.probe->parent = findByTag(world->registry, "parent");
        world->layers.Push(std::move(probeOwner), world->registry);
        auto ballOwner = std::make_unique<BallProbe>();
        ballOwner->ball = findByTag(world->registry, "ball");
        ballOwner->at = &out.ballAtTick;
        world->layers.Push(std::move(ballOwner), world->registry);
        legacy::FrameIn in;
        in.deltaTime = step;
        for (int frame = 0; frame < frames; ++frame) how.frame(*world, in);
    };
    Run interpolated;
    Run plain;
    std::unique_ptr<DriverWorld> interpolatedWorld;
    std::unique_ptr<DriverWorld> plainWorld;
    run(true, 0.04f, 120, interpolated, interpolatedWorld);
    run(false, 0.04f, 120, plain, plainWorld);
    if (!interpolated.started || !plain.started || interpolated.probe->parent == entt::null) {
        CHECK_MSG(false, who + "the parented world starts");
        return;
    }
    const CacheProbe& probe = *interpolated.probe;
    CHECK_MSG(probe.rows.size() >= 100 && !probe.rows[0].present, who + "the cache is absent before tick 1 of frame 1, as for any parented world (H1)");
    size_t firstTicks = 0;
    size_t drawnNotAuthoritative = 0;
    for (size_t i = 1; i < probe.rows.size(); ++i) {
        if (probe.rows[i].frame == probe.rows[i - 1].frame) continue;
        const size_t previousFrame = probe.rows[i].frame - 1;
        const bool haveTheFrame = previousFrame < probe.liveAtTheEndOfTheFrame.size() && previousFrame < probe.authoritativeAtTheEndOfTheFrame.size();
        CHECK_MSG(haveTheFrame && probe.rows[i].present && probe.rows[i].cache == probe.liveAtTheEndOfTheFrame[previousFrame],
                  who + "the first tick of frame " + std::to_string(probe.rows[i].frame) + " reads the parent's DRAWN pose of the frame before it");
        ++firstTicks;
        drawnNotAuthoritative += haveTheFrame && probe.rows[i].cache != probe.authoritativeAtTheEndOfTheFrame[previousFrame] ? 1 : 0;
    }
    CHECK_MSG(firstTicks >= 40, who + "enough frames were read (" + std::to_string(firstTicks) + ")");
    CHECK_MSG(drawnNotAuthoritative >= firstTicks / 2,
              who + "and that is NOT the authoritative pose the parent ended the frame's ticks at, in most frames (" + std::to_string(drawnNotAuthoritative) + " of " + std::to_string(firstTicks) +
                  "): the cache holds a pose the parent was never at in a tick (THE FINDING: its physics depends on the last frame's alpha)");

    // THE RESULT: the ball falls onto the child's collider, so where it is at the same tick says what the collider's matrix was.
    size_t compared = 0;
    size_t different = 0;
    for (const auto& [tick, position] : interpolated.ballAtTick) {
        const auto other = plain.ballAtTick.find(tick);
        if (other == plain.ballAtTick.end()) continue;
        ++compared;
        different += other->second != position ? 1 : 0;
    }
    CHECK_MSG(compared >= 100, who + "the two runs share their ticks (" + std::to_string(compared) + ")");
    CHECK_MSG(different > 0, who + "the ball is somewhere else at the same tick when the parent is interpolated than when it is not: physics read the drawn pose (" +
                                 std::to_string(different) + " of " + std::to_string(compared) + " ticks differ)");
    restInput();
}

void testAChildUnderAnInterpolatedParentReadsTheDrawnPoseOfTheLastFrame() {
    aChildUnderAnInterpolatedParentReadsTheDrawnPoseOfTheLastFrame({"the app's frame (the suite's copy of Run's wiring)", appFrame});
    aChildUnderAnInterpolatedParentReadsTheDrawnPoseOfTheLastFrame({"RunFrame", runFrame});
}

// ---- RunFrame: the headless composite --------------------------------------------------------------------------------------------

struct ViewProbe final : EngineLayer {
    struct Seen {
        bool present{false};
        glm::vec2 min{0.0f};
        glm::vec2 max{0.0f};
        bool over{false};
        float aspect{0.0f};
        bool hasCamera{false};
    };
    std::vector<Seen> inTick;      // in every tick, after that tick's physics
    std::vector<Seen> atUpdate;    // in the layers' OnUpdate, once a frame
    static Seen look(entt::registry& registry) {
        Seen seen;
        if (const auto* view = registry.ctx().find<ViewportInfo>()) {
            seen.present = true;
            seen.min = view->rect.min;
            seen.max = view->rect.max;
            seen.over = view->pointerOverGame;
        }
        const entt::entity camera = FindPrimaryCamera(registry);
        if (camera != entt::null) {
            seen.hasCamera = true;
            seen.aspect = registry.get<CameraComponent>(camera).aspect;
        }
        return seen;
    }
    const char* Name() const override { return "ViewProbe"; }
    void OnFixedUpdate(entt::registry& registry, float) override { inTick.push_back(look(registry)); }
    void OnUpdate(entt::registry& registry, float) override { atUpdate.push_back(look(registry)); }
};

void testTheVirtualViewIsPublishedAfterTheTicksOfTheFirstFrame() {
    // The editor publishes where the game is (ViewportInfo) and the primary camera's aspect inside BuildUI, which runs after the frame's first
    // transform pass and before the scene load; a headless frame has no BuildUI, so RunFrame makes the same two writes (PublishVirtualViewport)
    // at the same place when a virtual view is configured: tick 1 of frame 1 sees none, as in the app, and the layers' OnUpdate of frame 1 (before the
    // pass) none either; from the end of frame 1 on both are there. They are published BEFORE the scene load, so the camera of a scene loaded in a
    // frame has its authored aspect until the next frame publishes. A driver with no view configured publishes nothing.
    restInput();
    {
        DriverWorld w;
        if (!startDriverWorld(w, kMainScene, {})) {
            CHECK_MSG(false, "the world starts: " + w.error);
            return;
        }
        w.driver->SetVirtualView(800, 400);
        auto probeOwner = std::make_unique<ViewProbe>();
        ViewProbe* probe = probeOwner.get();
        w.layers.Push(std::move(probeOwner), w.registry);
        w.layers.Push(std::make_unique<Trace::LoadExtra>(8, kMainScene), w.registry);
        legacy::FrameIn in;
        in.deltaTime = 0.04f;
        const float authored = 16.0f / 9.0f;
        std::vector<ViewProbe::Seen> after;
        std::vector<int> hooks;
        for (int frame = 0; frame < 6; ++frame) {
            runFrame(w, in);
            after.push_back(ViewProbe::look(w.registry));
            hooks.push_back(w.sceneLoadedHookCalls);
        }
        CHECK_MSG(probe->inTick.size() >= 6 && !probe->inTick[0].present && probe->inTick[0].hasCamera && probe->inTick[0].aspect == authored,
                  "tick 1 of frame 1 sees no viewport, and the camera has its authored aspect: the virtual view is published after the ticks");
        CHECK_MSG(!probe->atUpdate.empty() && !probe->atUpdate[0].present && probe->atUpdate[0].aspect == authored,
                  "the layers' OnUpdate of frame 1 sees none either: it runs before the first transform pass, and the publish is after it");
        CHECK_MSG(after[0].present && after[0].min == glm::vec2(0.0f) && after[0].max == glm::vec2(800.0f, 400.0f) && after[0].over && after[0].aspect == 2.0f,
                  "at the end of frame 1 the viewport is (0,0)-(800,400), the pointer is over the game, and the primary camera's aspect is 800 / 400");
        CHECK_MSG(probe->atUpdate.size() >= 2 && probe->atUpdate[1].present && probe->atUpdate[1].aspect == 2.0f, "and frame 2's OnUpdate sees both");
        size_t firstLoadFrame = hooks.size();
        for (size_t frame = 1; frame < hooks.size(); ++frame) {
            if (hooks[frame] > hooks[frame - 1] && firstLoadFrame == hooks.size()) firstLoadFrame = frame;
        }
        CHECK_MSG(firstLoadFrame + 1 < after.size(), "a scene load was applied inside the frames run (the premise)");
        if (firstLoadFrame + 1 < after.size()) {
            CHECK_MSG(after[firstLoadFrame].present && after[firstLoadFrame].aspect == authored,
                      "in the frame that applied a load the viewport survives (the context is left alone) and the NEW scene's camera has its authored aspect: the publish was before the load");
            CHECK_MSG(after[firstLoadFrame + 1].aspect == 2.0f, "and the next frame publishes it again");
        }
    }
    {
        // No view configured: nothing is published, and a size below one pixel is none.
        for (const std::pair<int, int>& extent : {std::pair<int, int>{0, 0}, std::pair<int, int>{800, 0}, std::pair<int, int>{-5, 400}}) {
            DriverWorld w;
            if (!startDriverWorld(w, kMainScene, {})) {
                CHECK_MSG(false, "the world starts: " + w.error);
                return;
            }
            w.driver->SetVirtualView(extent.first, extent.second);
            legacy::FrameIn in;
            in.deltaTime = 1.0f / 60.0f;
            for (int frame = 0; frame < 3; ++frame) runFrame(w, in);
            const ViewProbe::Seen seen = ViewProbe::look(w.registry);
            CHECK_MSG(!seen.present && seen.aspect == 16.0f / 9.0f,
                      "a virtual view of " + std::to_string(extent.first) + " by " + std::to_string(extent.second) + " publishes nothing and leaves the camera alone");
        }
        DriverWorld w;
        if (!startDriverWorld(w, kMainScene, {})) {
            CHECK_MSG(false, "the world starts: " + w.error);
            return;
        }
        legacy::FrameIn in;
        in.deltaTime = 1.0f / 60.0f;
        for (int frame = 0; frame < 3; ++frame) runFrame(w, in);
        CHECK_MSG(!ViewProbe::look(w.registry).present, "a driver whose view was never set publishes none");
    }
    restInput();
}

void testPublishVirtualViewportMakesTheEditorsTwoWrites() {
    // The two writes EditorLayer makes when the game is a window: the primary camera's aspect (width over height) and ViewportInfo, the whole
    // rectangle from the origin, with the pointer over the game. Called twice with other sizes it replaces both, and with no camera it still
    // publishes the rectangle.
    entt::registry registry;
    PublishVirtualViewport(registry, 640.0f, 360.0f);
    const auto* view = registry.ctx().find<ViewportInfo>();
    CHECK_MSG(view != nullptr && view->rect.min == glm::vec2(0.0f) && view->rect.max == glm::vec2(640.0f, 360.0f) && view->pointerOverGame,
              "with no camera the rectangle is still published: (0,0)-(640,360), the pointer over the game");
    const entt::entity first = registry.create();
    registry.emplace<CameraComponent>(first).isPrimary = false;
    const entt::entity primary = registry.create();
    registry.emplace<CameraComponent>(primary).isPrimary = true;
    PublishVirtualViewport(registry, 800.0f, 400.0f);
    view = registry.ctx().find<ViewportInfo>();
    CHECK_MSG(view != nullptr && view->rect.max == glm::vec2(800.0f, 400.0f), "called again it replaces the rectangle");
    CHECK_MSG(registry.get<CameraComponent>(primary).aspect == 2.0f, "and writes the primary camera's aspect, width over height");
    CHECK_MSG(registry.get<CameraComponent>(first).aspect == 16.0f / 9.0f, "and no other camera's");
}

void testRunFrameFeedsTheDevicesTheAwaySnapshot() {
    // RunFrame stands where Run polls the devices: it calls Input::Update once, with a snapshot of nothing held and the pointer where
    // RawInputState puts it, which under IgnoreLiveDevices (what a headless host sets, as a --hidden window does) is the away snapshot, the
    // pointer at (-1, -1). A frame that did not call it would leave the pointer where the last Update put it.
    restInput();
    DriverWorld w;
    if (!startDriverWorld(w, kMainScene, {})) {
        CHECK_MSG(false, "the world starts: " + w.error);
        return;
    }
    legacy::FrameIn in;
    in.deltaTime = 1.0f / 60.0f;
    pressAndMove(false, 77.0f);
    CHECK_MSG(Input::MousePosition().x == 77.0f, "(the premise) the pointer was staged at x = 77");
    runFrame(w, in);
    CHECK_MSG(Input::MousePosition() == RawInputState{}.mousePosition, "RunFrame fed Input::Update the rest snapshot: the staged pointer is gone");
    Input::IgnoreLiveDevices(true);
    pressAndMove(true, 55.0f);
    runFrame(w, in);
    CHECK_MSG(Input::MousePosition() == Input::PointerAway(), "under IgnoreLiveDevices the pointer is the away one, (-1, -1)");
    Input::IgnoreLiveDevices(false);
    restInput();
}

void testRunFrameDiscardsWhatAPausedGameWillNotConsumeAndOnlyThat() {
    // RunFrame hands PreSimulate the game's own pause and nothing else (the editor is always playing and never scrubbing in a headless run):
    // a press made while the dial is paused is dropped (it must not reach the first tick after the resume), and a press made while the game
    // runs is handed to the first tick. The equal-run worlds stage no input between frames (the transcription's frames are told nothing of it),
    // so this is the case that holds the argument by behaviour.
    for (const bool paused : {true, false}) {
        restInput();
        Input::BindActionKey("Fire", Key::Space);
        pressAndMove(false, 10.0f);   // an action seen for the first time is seeded with what it reads: this is the first look
        Input::BeginTickInput();
        Input::DiscardPendingTickInput();

        DriverWorld w;
        if (!startDriverWorld(w, kMainScene, {})) {
            CHECK_MSG(false, "the world starts: " + w.error);
            restInput();
            return;
        }
        auto probeOwner = std::make_unique<LatchProbe>();
        LatchProbe* probe = probeOwner.get();
        probe->button = addButton(w.registry);
        w.layers.Push(std::move(probeOwner), w.registry);
        legacy::FrameIn in;
        in.deltaTime = 1.0f / 60.0f;
        TimeControl::Get(w.registry).SetPaused(paused);
        pressAndMove(true, 25.0f);
        runFrame(w, in);
        if (paused) {
            CHECK_MSG(probe->rows.empty(), "a paused game runs no tick in RunFrame");
            TimeControl::Get(w.registry).SetPaused(false);
            runFrame(w, in);
        }
        const std::string which = paused ? "paused" : "running";
        CHECK_MSG(probe->rows.size() == 1, which + ": the first tick runs");
        if (probe->rows.size() == 1) {
            CHECK_MSG(probe->rows[0].pressed == !paused, which + (paused ? ": the press made while paused is not handed to the first tick after the resume"
                                                                         : ": the press is handed to the first tick (the control)"));
        }
        restInput();
    }
}

void republishesTheTrackerAfterTheLoad(const AnnounceFrame& how) {
    // The click discard and the tracker's republish close the frame's input AFTER the scene load, never before it: a load clears the registry and
    // a stale context entry is worse than a missing one, so the pointer is published again once the load is done. The hook is called by the
    // load, before the frame's close: with the entry erased before the frame, the hook sees it ABSENT and the frame leaves it published.
    const std::string who = std::string(how.who) + ": ";
    restInput();
    DriverWorld w;
    if (!startDriverWorld(w, kMainScene, {})) {
        CHECK_MSG(false, who + "the world starts: " + w.error);
        return;
    }
    bool presentAtTheHook = true;
    bool hooked = false;
    w.atTheHook = [&](const SerializationResult&) {
        hooked = true;
        presentAtTheHook = w.registry.ctx().find<ContactTracker*>() != nullptr;
    };
    legacy::FrameIn in;
    in.deltaTime = 1.0f / 60.0f;
    how.frame(w, in);
    w.registry.ctx().erase<ContactTracker*>();
    w.sceneManager.RequestLoad(kParented);
    how.frame(w, in);
    CHECK_MSG(hooked && !presentAtTheHook, who + "the load is applied before the frame's input is closed: the hook finds the tracker's pointer not yet republished");
    const auto* found = w.registry.ctx().find<ContactTracker*>();
    CHECK_MSG(found != nullptr && *found == &w.contactTracker, who + "and the frame leaves it published");
    restInput();
}

void testTheTrackerIsRepublishedAfterTheLoad() {
    republishesTheTrackerAfterTheLoad({"the app's frame (the suite's copy of Run's wiring)", appFrame});
    republishesTheTrackerAfterTheLoad({"RunFrame", runFrame});
}

void testRunFrameFeedsAFrameThatCannotBeFedNothing() {
    // RunFrame is the headless host's frame, and its caller chooses the delta. Run's own frame takes its delta from ComputeFrameDelta, which clamps
    // a free-running one to [0, 0.10 s], and --fixed-step is bounded to (0, 1] by LaunchOptions; a caller of the library has neither guard. A
    // NaN handed to Simulate is added to the pacer's accumulator and never leaves it (every comparison with it is false, so no tick runs again for
    // the rest of the run, and the clock's alpha is NaN), a negative number owes the world a debt of ticks it then does not run, and an infinity
    // is dropped as infinite seconds. So a delta that is not finite, or is below zero, is a frame of 0 seconds, as if the host had handed 0. This
    // is NOT the 0.10 s clamp: a fixed step above 0.1 s is a legitimate delta here and passes untouched. Each bad value is run beside a control
    // handed 0 in the same frame; every frame of the two must read the same, to the bit, and the world must go on running afterwards.
    const std::pair<const char*, float> badDeltas[] = {
        {"NaN", std::numeric_limits<float>::quiet_NaN()},
        {"-5", -5.0f},
        {"-0.0001", -0.0001f},
        {"+infinity", std::numeric_limits<float>::infinity()},
        {"-infinity", -std::numeric_limits<float>::infinity()},
    };
    for (const auto& [name, value] : badDeltas) {
        const std::string who = std::string("a delta of ") + name + ": ";
        restInput();
        DriverWorld handedBad;
        DriverWorld handedZero;
        if (!startDriverWorld(handedBad, kMainScene, {}) || !startDriverWorld(handedZero, kMainScene, {})) {
            CHECK_MSG(false, who + "the worlds start: " + handedBad.error + handedZero.error);
            restInput();
            return;
        }
        // Two bad frames, not one: a host that does it does it again, and the driver says so once, not every frame.
        const auto isBadFrame = [](int frame) { return frame == 5 || frame == 20; };
        const int frames = 125;
        const size_t saidBefore = loggedTimes("SimulationDriver", "RunFrame was handed a delta");
        bool same = true;
        std::string firstDifference;
        for (int frame = 0; frame < frames && same; ++frame) {
            legacy::FrameIn inBad;
            legacy::FrameIn inZero;
            inBad.deltaTime = isBadFrame(frame) ? value : 1.0f / 60.0f;
            inZero.deltaTime = isBadFrame(frame) ? 0.0f : 1.0f / 60.0f;
            runFrame(handedBad, inBad);
            runFrame(handedZero, inZero);
            const std::string a = describeFrame(frame, handedBad.registry, handedBad.pacer, handedBad.perfTicks, handedBad.driver->FramePaused(),
                                                handedBad.driver->FrameContacts(), handedBad.driver->DebugContacts().Held());
            const std::string b = describeFrame(frame, handedZero.registry, handedZero.pacer, handedZero.perfTicks, handedZero.driver->FramePaused(),
                                                handedZero.driver->FrameContacts(), handedZero.driver->DebugContacts().Held());
            if (a != b) {
                same = false;
                firstDifference = "frame " + std::to_string(frame) + "\n    handed the bad delta: " + a + "\n    handed 0:             " + b;
            }
            if (isBadFrame(frame)) {
                CHECK_MSG(handedBad.perfTicks == 0 && handedZero.perfTicks == 0,
                          who + "the frame that was handed it ran no tick, as a frame of 0 seconds does not (the premise)");
            }
        }
        CHECK_MSG(same, who + "every frame reads as if the host had handed 0 for it, to the bit; first difference at " + firstDifference);
        CHECK_MSG(loggedTimes("SimulationDriver", "RunFrame was handed a delta") - saidBefore == 1,
                  who + "and the driver says so once, in the log, however many frames it was handed it in (" +
                      std::to_string(loggedTimes("SimulationDriver", "RunFrame was handed a delta") - saidBefore) + " lines)");
        const auto* clock = handedBad.registry.ctx().find<SimulationClock>();
        CHECK_MSG(clock != nullptr && clock->tick >= 100 && std::isfinite(clock->alpha) && std::isfinite(handedBad.pacer.Accumulator()) &&
                      std::isfinite(handedBad.pacer.Alpha()),
                  who + "and the world goes on running, with a finite accumulator and alpha: " +
                      (clock == nullptr ? std::string("no clock") : "tick " + std::to_string(clock->tick)));
        const auto* control = handedZero.registry.ctx().find<SimulationClock>();
        CHECK_MSG(clock != nullptr && control != nullptr && clock->tick == control->tick &&
                      StateHash::Compute(handedBad.registry) == StateHash::Compute(handedZero.registry),
                  who + "ending on the control's tick and the control's state hash");
    }
    {
        // What it must NOT do: a legitimate delta is fed as it is. 0.5 s is finite and positive (a fixed step may be as long as 1 s), so it is not clamped
        // to 0.10 s: the pacer's own cap of five ticks a frame applies, as it always did, and the 25 ticks it did not run are counted as dropped (about
        // 0.42 s; a delta clamped to 0.10 s would have dropped one tick, about 0.017 s).
        restInput();
        DriverWorld w;
        if (!startDriverWorld(w, kMainScene, {})) {
            CHECK_MSG(false, "the world starts: " + w.error);
            restInput();
            return;
        }
        legacy::FrameIn in;
        in.deltaTime = 0.5f;
        runFrame(w, in);
        CHECK_MSG(w.perfTicks == 5 && w.pacer.Dropped() > 0.3,
                  "a delta of 0.5 s is fed whole, not clamped to 0.10 s: five ticks, which is the pacer's own cap, and the rest counted as dropped (ticks " +
                      std::to_string(w.perfTicks) + ", dropped " + std::to_string(w.pacer.Dropped()) + " s)");
    }
    restInput();
}

// ---- THE SHARED STARTUP (C5) --------------------------------------------------------------------------------------------------------
//
// What the app's constructor did to start a world, MOVED (HU17, C5): the two pointers it publishes for the layers (SimulationDriver::PublishContext), the
// scene load with Play (LoadStartupWorld) and the plugin's path (ScriptPluginPath). The constructor now calls them; the headless host of C6 calls the same
// three. The equal-run worlds above start through the first two (startDriverWorld) and are held to the oracle's hand-written start, so a wrong move shows
// as a moved hash there; the cases below hold what only these functions can show, and the source-text case after them holds the constructor's ORDER of calls,
// which no unit can construct (EntityIds::Attach before the load decides, for a scene file that carries no ids, how the load numbers entities and how the hash
// seeds them: checkpoint 0 of MainScene and of the tests/smoke scenes; a scene file that carries ids, as TimeStutter, RandomWalk and SignalDemo do, does not see the swap).

// The pointers the app publishes at its start besides the two PublishContext makes, which a driver must not make for it. The context cannot be enumerated, so
// these are the ones a mutant could plausibly add.
void expectNoOtherPointerIsPublished(entt::registry& registry, const std::string& when) {
    CHECK_MSG(!registry.ctx().contains<WindowControl*>() && !registry.ctx().contains<RenderScaleControl*>() && !registry.ctx().contains<WorldShapes*>() &&
                  !registry.ctx().contains<ScreenOverlay*>(),
              when + ": none of the window's, the size control's, the world shapes' or the screen overlay's pointers is published (they are the app's, not the driver's)");
}

void testPublishContextPublishesTheTrackerAndTheSceneManagerAndNothingElse() {
    DriverWorld w;
    entt::registry& registry = w.registry;
    CHECK_MSG(!registry.ctx().contains<ContactTracker*>() && !registry.ctx().contains<SceneManager*>(), "a fresh registry holds neither pointer (the case starts from nothing)");

    w.driver->PublishContext();
    const auto* tracker = registry.ctx().find<ContactTracker*>();
    const auto* manager = registry.ctx().find<SceneManager*>();
    CHECK_MSG(tracker != nullptr && *tracker == &w.contactTracker, "PublishContext publishes the tracker the driver borrows, as ContactTracker*");
    CHECK_MSG(manager != nullptr && *manager == &w.sceneManager, "PublishContext publishes the scene manager the driver borrows, as SceneManager*");
    expectNoOtherPointerIsPublished(registry, "after PublishContext");
    CHECK_MSG(!registry.ctx().contains<SimulationClock>() && !registry.ctx().contains<TimeControl>() && !EntityIds::InUse(registry),
              "and it makes nothing else: no clock, no dial, and the registry is not put in use (EntityIds::Attach is the app's own call, BEFORE the load)");

    // Called again it is the same two entries, and it takes back an entry somebody replaced or removed (a game that published its own is not the app's case:
    // the app publishes once, at its start, and the frame republishes the tracker alone).
    w.driver->PublishContext();
    const auto* again = registry.ctx().find<ContactTracker*>();
    CHECK_MSG(again != nullptr && *again == &w.contactTracker, "called twice it is the same entry");
    ContactTracker stale;
    SceneManager staleManager;
    registry.ctx().insert_or_assign<ContactTracker*>(&stale);
    registry.ctx().insert_or_assign<SceneManager*>(&staleManager);
    w.driver->PublishContext();
    const auto* afterTracker = registry.ctx().find<ContactTracker*>();
    const auto* afterManager = registry.ctx().find<SceneManager*>();
    CHECK_MSG(afterTracker != nullptr && *afterTracker == &w.contactTracker && afterManager != nullptr && *afterManager == &w.sceneManager,
              "an entry that points elsewhere is replaced by the driver's own (insert_or_assign, as the constructor wrote it)");
    registry.ctx().erase<ContactTracker*>();
    registry.ctx().erase<SceneManager*>();
    w.driver->PublishContext();
    CHECK_MSG(registry.ctx().contains<ContactTracker*>() && registry.ctx().contains<SceneManager*>(), "an erased entry comes back");
}

void testCloseFrameInputRepublishesTheTrackerAloneAndNeverTheSceneManager() {
    // THE POINT OF A SEPARATE PublishContext: the frame republishes the tracker after a load (a load clears the registry, and a stale context entry is
    // worse than a missing one) and has never published the scene manager, so no pointer is published at a moment it was not. A CloseFrameInput that called
    // PublishContext would publish the second one every frame, over whatever a game had put there.
    DriverWorld w;
    entt::registry& registry = w.registry;
    w.driver->CloseFrameInput(true);
    const auto* tracker = registry.ctx().find<ContactTracker*>();
    CHECK_MSG(tracker != nullptr && *tracker == &w.contactTracker, "CloseFrameInput publishes the tracker");
    CHECK_MSG(!registry.ctx().contains<SceneManager*>(), "and NOT the scene manager: a registry that holds none still holds none after the frame's close");
    expectNoOtherPointerIsPublished(registry, "after CloseFrameInput");

    SceneManager theGamesOwn;
    registry.ctx().insert_or_assign<SceneManager*>(&theGamesOwn);
    w.driver->CloseFrameInput(true);
    const auto* manager = registry.ctx().find<SceneManager*>();
    CHECK_MSG(manager != nullptr && *manager == &theGamesOwn, "a scene manager somebody published is left where it is by the frame's close");

    ContactTracker stale;
    registry.ctx().insert_or_assign<ContactTracker*>(&stale);
    w.driver->CloseFrameInput(true);
    const auto* republished = registry.ctx().find<ContactTracker*>();
    CHECK_MSG(republished != nullptr && *republished == &w.contactTracker, "and a stale tracker pointer is replaced by the driver's, every frame");
}

// The first checkpoint of a pin's spelling ("0:<hex>,60:..."): the hash of the world at tick 0, before any tick, which is what the startup leaves.
std::string checkpointZeroOf(const char* pins) {
    const std::string text = pins;
    const size_t colon = text.find(':');
    return colon == std::string::npos ? std::string() : text.substr(colon + 1, 16);
}

// What a startup leaves, for the cases below: a registry, the scene manager and the play state the app owns, and nothing else.
struct StartupRig {
    entt::registry registry;
    SceneManager manager;
    PlayMode play;
};

size_t liveEntities(entt::registry& registry) { return registry.storage<entt::entity>().free_list(); }

void testLoadStartupWorldReturnsWhatTheLoadAndPlayReturned() {
    ScriptEngine::RegisterBuiltInScripts();
    const std::string noScene = "No startup scene; the game builds its own world.";
    const std::string playing = "Playing. Stop restores the scene as it was.";
    const std::string fallback = "Falling back to the built-in scene.";

    {
        // Neither a game nor a --scene: the world is left as the caller built it, and nothing is said. (The app passes the scene it has and the gate's answer.)
        StartupRig rig;
        Log::Clear();
        rig.manager.MarkDirty();
        const StartupWorldResult r = LoadStartupWorld(rig.registry, rig.manager, rig.play, kMainScene, false);
        CHECK_MSG(!r.attempted, "with neither a game nor a --scene nothing was attempted");
        CHECK_MSG(liveEntities(rig.registry) == 0 && !rig.play.IsPlaying() && !rig.play.HasSnapshot(), "and nothing was loaded, nothing played and nothing snapshotted, though a scene was named");
        CHECK_MSG(rig.manager.IsDirty() && rig.manager.CurrentPath() == SceneManager::kDefaultScene, "and the scene manager was not told of a scene");
        CHECK_MSG(Log::Snapshot().empty(), "and nothing was logged");
    }
    {
        // A game whose world comes from a layer has no scene file, and that is a shape and not a misconfiguration: the load is skipped, the message says so,
        // Play still runs, and the registry's own entities are numbered by it BEFORE its snapshot (EntityIds::AssignAll).
        StartupRig rig;
        Log::Clear();
        EntityIds::Attach(rig.registry);
        const entt::entity own = rig.registry.create();
        rig.registry.emplace<TransformComponent>(own);
        rig.manager.MarkDirty();
        const StartupWorldResult r = LoadStartupWorld(rig.registry, rig.manager, rig.play, "", true);
        CHECK_MSG(r.attempted, "a game with no scene is attempted");
        CHECK_MSG(r.loaded.ok && r.loaded.message == noScene, "its load is a success that says the game builds its own world, not a parse failure");
        CHECK_MSG(r.started.ok && r.started.message == playing, "and Play's own answer is the one returned");
        CHECK_MSG(rig.play.IsPlaying() && rig.play.HasSnapshot(), "it is in Play with a snapshot");
        CHECK_MSG(rig.manager.IsDirty() && rig.manager.CurrentPath() == SceneManager::kDefaultScene, "no scene was opened, so the manager adopted none");
        CHECK_MSG(EntityIds::Of(rig.registry, own) != EntityIds::kNone, "Play numbered the game's own entity before it took its snapshot (AssignAll)");
        CHECK_MSG(loggedExactly(Log::Level::Info, "SupersonicApp", noScene) == 1 && loggedExactly(Log::Level::Error, "SupersonicApp", fallback) == 0,
                  "it said so once, at Info, in the app's category, and did not say it fell back");
    }
    // A scene: loaded, adopted by the manager, then Play. Its hash is checkpoint 0 of the pin the unmodified app recorded for the same scene (the
    // registry's ids attached first, as the constructor does), and Stop restores the very world that was loaded.
    struct SceneLeg { const char* scene; const char* pins; };
    for (const SceneLeg& leg : {SceneLeg{kMainScene, kK1}, SceneLeg{kParented, kK9}}) {
        StartupRig rig;
        Log::Clear();
        EntityIds::Attach(rig.registry);
        rig.manager.MarkDirty();
        const StartupWorldResult r = LoadStartupWorld(rig.registry, rig.manager, rig.play, leg.scene, true);
        const std::string who = std::string(leg.scene) + ": ";
        CHECK_MSG(r.attempted && r.loaded.ok && !r.loaded.message.empty(), who + "attempted, and the load's own answer is returned");
        CHECK_MSG(r.started.ok && r.started.message == playing, who + "and Play's");
        CHECK_MSG(rig.manager.CurrentPath() == leg.scene && !rig.manager.IsDirty(), who + "the manager names the scene that is open, clean (AdoptLoaded)");
        CHECK_MSG(rig.play.IsPlaying() && rig.play.HasSnapshot() && liveEntities(rig.registry) > 0, who + "in Play, with a snapshot, over a loaded world");
        size_t withoutAnId = 0;
        for (const entt::entity entity : rig.registry.view<TransformComponent>()) {
            if (EntityIds::Of(rig.registry, entity) == EntityIds::kNone) ++withoutAnId;
        }
        CHECK_MSG(withoutAnId == 0, who + "every entity has its stable id, as the registry was put in use before the load");
        const std::string zero = checkpointZeroOf(leg.pins);
        CHECK_MSG(hex16(StateHash::Compute(rig.registry)) == zero, who + "the world's hash is checkpoint 0 of the pin the unmodified app recorded\n    got  " +
                                                                     hex16(StateHash::Compute(rig.registry)) + "\n    want " + zero);
        CHECK_MSG(loggedExactly(Log::Level::Info, "SupersonicApp", r.loaded.message) == 1 && loggedExactly(Log::Level::Error, "SupersonicApp", fallback) == 0,
                  who + "the load's message is logged once at Info in the app's category, and the fallback is not announced");
        const size_t entities = liveEntities(rig.registry);
        const SerializationResult stopped = rig.play.Stop(rig.registry);
        CHECK_MSG(stopped.ok && liveEntities(rig.registry) == entities && hex16(StateHash::Compute(rig.registry)) == zero,
                  who + "Stop restores the world that was loaded (the snapshot was taken after the load and after the numbering)");
    }
    {
        // The control that the pin above is not blind to the order: the same scene with the ids attached AFTER the load is another world (the load numbers
        // entities by the registry's use, and the hash seeds them by id), which is why EntityIds::Attach is the constructor's statement BEFORE the call, and
        // MainScene's checkpoint 0 is what catches the two swapped (M31). Only a scene file that carries no ids sees it: TimeStutter, RandomWalk and SignalDemo
        // have a NextEntityId, which puts the registry in use by itself, so the order of the pair does not move their pins (the corpus's K4, K6 and K7).
        StartupRig late;
        const StartupWorldResult r = LoadStartupWorld(late.registry, late.manager, late.play, kMainScene, true);
        EntityIds::Attach(late.registry);
        CHECK_MSG(r.attempted && r.loaded.ok, "the control loads the same scene");
        CHECK_MSG(hex16(StateHash::Compute(late.registry)) != checkpointZeroOf(kK1), "and with the ids attached after the load its hash is NOT the app's checkpoint 0: the order is observable");
    }
    {
        // A scene that is not there: the failure is logged at Info with the loader's words and again at Error as a fall back, the manager adopts nothing,
        // and the app CARRIES ON to Play (what it has always done: it ignores both answers). The host of C6 reads them and refuses.
        StartupRig rig;
        Log::Clear();
        EntityIds::Attach(rig.registry);
        rig.manager.MarkDirty();
        const StartupWorldResult r = LoadStartupWorld(rig.registry, rig.manager, rig.play, "tests/smoke/there_is_no_such_scene.scene", true);
        CHECK_MSG(r.attempted && !r.loaded.ok && !r.loaded.message.empty(), "a missing scene is attempted and its failure is returned");
        CHECK_MSG(loggedExactly(Log::Level::Info, "SupersonicApp", r.loaded.message) == 1, "its message is logged at Info, as the app always did");
        CHECK_MSG(loggedExactly(Log::Level::Error, "SupersonicApp", fallback) == 1, "and the fall back is announced once, at Error");
        CHECK_MSG(rig.manager.IsDirty() && rig.manager.CurrentPath() == SceneManager::kDefaultScene, "the manager adopted nothing (AdoptLoaded is only for a load that worked)");
        CHECK_MSG(r.started.ok && rig.play.IsPlaying(), "and the start went on to Play regardless, which is what the app does today");
    }
    {
        // Play's answer is whatever Play said: a play state that is already running answers "Already playing." and the startup returns that, not a constant.
        StartupRig rig;
        EntityIds::Attach(rig.registry);
        const SerializationResult first = rig.play.Play(rig.registry);
        const StartupWorldResult r = LoadStartupWorld(rig.registry, rig.manager, rig.play, "", true);
        CHECK_MSG(first.ok && r.started.ok && r.started.message == "Already playing.", "Play's own answer is returned, whatever it is");
    }
    {
        // The load leaves the registry's context alone, so the two pointers published BEFORE it are still there after it (the constructor publishes them first).
        DriverWorld w;
        EntityIds::Attach(w.registry);
        w.driver->PublishContext();
        const StartupWorldResult r = LoadStartupWorld(w.registry, w.sceneManager, w.playMode, kMainScene, true);
        const auto* tracker = w.registry.ctx().find<ContactTracker*>();
        const auto* manager = w.registry.ctx().find<SceneManager*>();
        CHECK_MSG(r.attempted && r.loaded.ok && tracker != nullptr && *tracker == &w.contactTracker && manager != nullptr && *manager == &w.sceneManager,
                  "published before the load, both pointers are still published after the load and after Play");
    }
}

// The plugin's name on this platform, as ScriptPluginPath spells it.
const char* scriptPluginName() {
#if defined(_WIN32)
    return "GameScripts.dll";
#elif defined(__APPLE__)
    return "GameScripts.dylib";
#else
    return "GameScripts.so";
#endif
}

// Sets the working directory for the life of the object and puts it back.
struct WorkingDirectory {
    fs::path before;
    explicit WorkingDirectory(const fs::path& to) {
        std::error_code ec;
        before = fs::current_path(ec);
        fs::current_path(to, ec);
    }
    ~WorkingDirectory() {
        std::error_code ec;
        fs::current_path(before, ec);
    }
};

void testScriptPluginPathLooksBesideTheExecutableThenTheBuildTreesThenGivesTheName() {
    // Moved verbatim out of SupersonicApp.cpp's anonymous namespace. The order is the point: beside the running executable FIRST (checking build/Debug before
    // build/Release once made a Release build load a stale Debug plugin), then the two build trees under the working directory, Release before Debug, then
    // the bare name. What a run CAN show depends on the tree: where the build has put a plugin beside the test binary (the corpus's host needs one, and the build
    // copies it into the tests' folder, so every tree built whole is one) the working-directory legs cannot be reached from here, and the case says NOT CHECKED
    // for them; where it has not (a tree built for one suite, or this binary copied alone into a folder), they are, and the beside leg is made with a file that
    // is removed again. The source-text case holds the order of the legs' text in every tree.
    //
    // HOW MANY legs a tree lets the case reach is what varies, so the legs are compared one by one and reported in ONE check: the case makes the same two checks
    // in every tree, which is what lets it sit in the driver-only list's exact floor (a call dropped from runTests() fails that floor by name; before it
    // was counted by nothing, and the whole-suite floor had 86 checks of room under it).
    const fs::path exe = ExecutablePath();
    CHECK_MSG(!exe.empty(), "the running executable is known on this platform");
    if (exe.empty()) return;
    const fs::path beside = exe.parent_path() / scriptPluginName();
    std::error_code ec;
    const bool besideExistedAtTheStart = fs::exists(beside, ec);

    const fs::path root = scratchDirectory() / "script_plugin_path";
    fs::remove_all(root, ec);
    const fs::path empty = root / "empty";
    const fs::path debugOnly = root / "debug_only";
    const fs::path both = root / "both";
    for (const fs::path& directory : {empty, debugOnly / "build" / "Debug", both / "build" / "Release", both / "build" / "Debug"}) fs::create_directories(directory, ec);
    for (const fs::path& file : {debugOnly / "build" / "Debug" / scriptPluginName(), both / "build" / "Release" / scriptPluginName(), both / "build" / "Debug" / scriptPluginName()}) {
        std::ofstream(file).put('x');
    }

    const std::string name = scriptPluginName();
    int legsReached = 0;
    std::string wrong;
    const auto leg = [&](const std::string& want, const std::string& what) {
        ++legsReached;
        const std::string got = ScriptPluginPath().string();
        if (got != want) wrong += "\n    " + what + "\n      got  " + got + "\n      want " + want;
    };
    {
        WorkingDirectory here(both);
        if (besideExistedAtTheStart) {
            leg(beside.string(), "a plugin beside the executable wins over both build trees of the working directory");
        } else {
            leg("build/Release/" + name, "with no plugin beside the executable the Release tree comes before the Debug one");
        }
    }
    if (!besideExistedAtTheStart) {
        {
            WorkingDirectory here(debugOnly);
            leg("build/Debug/" + name, "with only a Debug tree under the working directory it is the Debug one");
        }
        {
            WorkingDirectory here(empty);
            leg(name, "and with none at all it is the bare name, which the loader reports as not found");
        }
        // The beside leg, made: an empty file beside the test binary for the length of the check (the directory may be read-only, which says so).
        bool made = false;
        {
            std::ofstream file(beside);
            made = file.is_open();
        }
        if (made) {
            WorkingDirectory here(both);
            leg(beside.string(), "a plugin beside the executable wins over both build trees of the working directory");
            fs::remove(beside, ec);
        } else {
            std::printf("test_simdriver: ScriptPluginPath's beside leg NOT CHECKED here: the folder beside the test binary is not writable\n");
        }
    } else {
        std::printf("test_simdriver: ScriptPluginPath's working-directory legs (Release before Debug, the Debug tree, the bare name) NOT CHECKED here: a plugin is already "
                    "beside the test binary and the build owns it (the source-text case holds their order; copy the binary alone into a folder to run them)\n");
    }
    fs::remove_all(root, ec);
    CHECK_MSG(wrong.empty(), "ScriptPluginPath answered otherwise on " + std::to_string(legsReached) + " leg(s) reached here:" + wrong);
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

// The text of SimulationDriver::Simulate, from its signature to the next function of the file at column zero.
std::string textOfSimulate(const std::string& source) {
    const size_t begin = source.find(squeezed("void SimulationDriver::Simulate(const FrameInput& in) {"));
    if (begin == std::string::npos) return {};
    const size_t end = source.find("void SimulationDriver::", begin + 10);
    return source.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
}

// The text of one function of SimulationDriver.cpp (comments already removed and whitespace squeezed), from its signature to the next
// function of the file at column zero.
std::string textOfDriverFunction(const std::string& squeezedDriverSource, const char* signature) {
    const size_t begin = squeezedDriverSource.find(squeezed(signature));
    if (begin == std::string::npos) return {};
    const size_t end = squeezedDriverSource.find("void SimulationDriver::", begin + 10);
    return squeezedDriverSource.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
}

// The frame's phase calls of a text, in the order they stand: the names of the driver's phases that Run and RunFrame both call, found as whole
// identifiers followed by a parenthesis (so `Simulate(` is not found inside `PreSimulate(`).
std::vector<std::pair<size_t, std::string>> phaseCallsWithPositionsOf(const std::string& text) {
    static const char* const names[] = {"PreSimulate", "Simulate", "Interpolate", "UpdateLayers", "ResolveWorldTransforms", "ApplyPendingSceneLoad", "CloseFrameInput"};
    std::vector<std::pair<size_t, std::string>> found;
    for (const char* name : names) {
        const std::string needle = std::string(name) + "(";
        for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) {
            const char before = at == 0 ? ' ' : text[at - 1];
            const bool identifier = (before >= 'a' && before <= 'z') || (before >= 'A' && before <= 'Z') || (before >= '0' && before <= '9') || before == '_';
            if (!identifier) found.emplace_back(at, name);
        }
    }
    std::sort(found.begin(), found.end());
    return found;
}

std::vector<std::string> phaseCallsOf(const std::string& text) {
    std::vector<std::string> calls;
    for (const auto& item : phaseCallsWithPositionsOf(text)) calls.push_back(item.second);
    return calls;
}

// How many braces are open at every offset of `text` (comments already removed): depth[i] is the depth just BEFORE the character at i, and the
// last element is the depth at the end. String and character literals are skipped, so a brace inside a message does not count; the caller
// checks that a function's text ends balanced, which is what shows this reader was not thrown by a literal it did not understand.
std::vector<int> braceDepths(const std::string& text) {
    std::vector<int> depth(text.size() + 1, 0);
    int open = 0;
    char quote = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        depth[i] = open;
        const char c = text[i];
        if (quote != 0) {
            if (c == '\\' && i + 1 < text.size()) {
                ++i;
                depth[i] = open;
            } else if (c == quote) {
                quote = 0;
            }
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '{') {
            ++open;
        } else if (c == '}') {
            --open;
        }
    }
    depth[text.size()] = open;
    return depth;
}

std::string joined(const std::vector<std::string>& items) {
    std::string text;
    for (const std::string& item : items) text += (text.empty() ? "" : ", ") + item;
    return text.empty() ? "(none)" : text;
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
    // keeps the one answer whole, reading its three fields once each: the perf sample and the resolution controller are handed the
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
    has(run, "m_dynamicResolution->ObserveFrame(rawDelta, frameWaitSeconds)",
        "the resolution controller reads the one rawDelta, the limiter's wait included (it is told the cap instead)");
    CHECK_MSG(countOf(run, "ComputeFrameDelta(") == 1 && countOf(run, "lastTime = currentTime;") == 1,
              "one call and one replacement of the earlier reading in Run");
    CHECK_MSG(run.find("currentTime - lastTime") == std::string::npos && run.find("std::clamp(") == std::string::npos &&
                  run.find("kMaxFrameDelta") == std::string::npos && countOf(run, "frameDelta.") == 3,
              "and none of the arithmetic is left in Run: no subtraction of the two readings, no clamp, and the answer read only for its three fields");
    {
        const size_t call = run.find("ComputeFrameDelta(");
        const size_t sample = run.find(squeezed("perfSample.frameSeconds = rawDelta;"));
        const size_t controller = run.find(squeezed("m_dynamicResolution->ObserveFrame(rawDelta, frameWaitSeconds)"));
        const size_t poll = run.find(squeezed("InputPolling::Poll(*m_window);"));
        CHECK_MSG(call != std::string::npos && call < sample && sample < controller && controller < poll,
                  "the delta is taken first in the iteration, then read by the perf sample, then by the controller, before the devices are polled");
    }

    // The input discard, SyncScene and the paused flag's clear are PreSimulate's since C4 (HU17): Run hands it the ORIGINAL expression of the
    // old lines 2041-2044, evaluated at the statement where the discard stood, so there is no De Morgan rewrite of it and no earlier read
    // of ShouldSimulate() (M26: without the dial's pause; M24: `stepping` handed as false).
    has(run, "m_driver.PreSimulate(!(m_playMode.ShouldSimulate() || stepping) || TimeTravelDebugger::IsRewinding() || timeControl.DiscardsQueuedInput());",
        "PreSimulate is handed the discard expression: nothing is going to consume this frame's input edges (editor pause, a scrub, the game's pause)");
    has(run, "const bool stepping = m_playMode.ConsumeSingleStep();", "stepping is the editor's Step, read once, before the discard (M24)");
    has(run, "TimeControl& timeControl = TimeControl::Get(m_registry);", "the dial's reference Run keeps for the code outside the driver");
    CHECK_MSG(countOf(run, "m_driver.PreSimulate(") == 1, "one call of PreSimulate in Run");
    {
        const size_t stepping = run.find(squeezed("const bool stepping = m_playMode.ConsumeSingleStep();"));
        const size_t dial = run.find(squeezed("TimeControl& timeControl = TimeControl::Get(m_registry);"));
        const size_t pre = run.find(squeezed("m_driver.PreSimulate("));
        const size_t gate = run.find(squeezed("if (m_playMode.ShouldSimulate() || stepping) {"));
        CHECK_MSG(stepping != std::string::npos && stepping < dial && dial < pre && pre < gate,
                  "Run reads stepping, takes the dial, calls PreSimulate and only then opens the editor's gate: the discard is evaluated where it stood, before the gate");
    }
    CHECK_MSG(run.find("Input::DiscardPendingTickInput(") == std::string::npos && run.find("m_layers.SyncScene(") == std::string::npos &&
                  run.find("m_driver.ClearFramePaused(") == std::string::npos,
              "and none of PreSimulate's three statements is in Run any more: the discard, SyncScene and the paused flag's clear are the driver's");
    // The paused flag is the driver's since C3: PreSimulate clears it where the local was declared, and Run holds no local of it.
    CHECK_MSG(run.find("bool framePaused") == std::string::npos && run.find("framePaused =") == std::string::npos,
              "Run holds no local of the paused flag: only the driver writes it");

    // THE CALL (C3). What the frame hands the driver, in the order of FrameInput's fields: the delta the simulation is fed, what the clamp
    // threw away, whether the editor stepped, and whether nobody is watching (--frames). No corpus line varies the last three (M23: 0
    // handed as clampedAway; M24: false handed as stepping; and a `true` handed as nobodyWatching would fail every watched replay),
    // so this spelling is what holds them. The perf sample's tick count is read straight after it, from the same pacer, and the call
    // is inside the editor's two gates, which stay in Run.
    has(run, "if (m_playMode.ShouldSimulate() || stepping) { if (!TimeTravelDebugger::IsRewinding()) { m_driver.Simulate({deltaTime, clampedAway, stepping, m_options.maxFrames > 0}); m_perfTicks = m_pacer.Ticks();",
        "the driver's call, handed deltaTime, clampedAway, stepping and --frames, inside the two gates, with the perf sample's tick count read right after it");
    CHECK_MSG(countOf(run, "m_driver.Simulate(") == 1, "one call of the driver's tick in Run");
    // The frame is drawn between the last two ticks, by the alpha the pacer ended the frame with (the float the block used to store in
    // clock.alpha): Interpolate() reads it from the pacer, and Run calls it straight after the perf sample (M15: after the layers).
    has(run, "m_perfTicks = m_pacer.Ticks(); m_driver.Interpolate();", "the frame is drawn between the last two ticks: Interpolate is called right after the perf sample");
    has(run, "m_driver.UpdateLayers(deltaTime);", "the layers' OnUpdate is handed the frame's delta, not the tick's");
    CHECK_MSG(run.find("InterpolationSystem::Apply(") == std::string::npos && run.find("m_layers.Update(") == std::string::npos,
              "and neither statement is in Run any more");

    // THE USE SITES OF THE DRIVER'S VIEWS, spelled as the moved members were used: the editor's contact count is the frame's list, the
    // debug view draws the held list (the last tick's), and the edit-mode clear clears both views and the tracker. (A successful scene
    // load clears the held list inside ApplyPendingSceneLoad since C4, held by the case of that function.) No corpus line, pin or picture
    // sees any of them (the editor is run by nobody here), so the spelling is what holds them.
    has(all, "m_editorLayer->SetContacts(m_driver.FrameContacts());", "the editor's contact count is the FRAME's list (X47: handed nothing)");
    has(all, "DebugDraw::Emit(m_registry, m_worldShapes, *debugView, &m_driver.DebugContacts().Held())", "the debug view draws the last tick's list (X48: the frame's)");
    has(all, "m_contactTracker.Clear(); m_driver.ClearContactViews(); }", "the edit-mode clear: the tracker, then the two views (X45)");

    // What the block moved out of Run: none of its statements, none of the members it wrote, are in Run's text any more.
    for (const char* moved : {"m_pacer.BeginFrame(", "m_pacer.NextTick(", "m_pacer.BeginTick(", "m_pacer.EndTick(", "m_pacer.EndFrame(", "m_frameContacts", "m_debugContacts", "m_stepContacts",
                              "m_contacts.", "m_recordingSession.Step(", "m_recordingSession.NoteStalled(", "TickPacer::ReplayIsStalled(", "EventQueue::BeginTick(", "PhysicsSystem::Update(",
                              "ScriptEngine::Update(", "InterpolationSystem::BeginTick(", "InterpolationSystem::EndTick(", "Input::BeginTickInput(", "UIInput::BeginTickClicks("}) {
        CHECK_MSG(run.find(moved) == std::string::npos, std::string("the block's statement `") + moved + "` is not in Run any more: it is the driver's");
    }

    // The statements that moved are where they were, spelled with the driver's own names, in SimulationDriver.cpp: the pacer's call and
    // the values it is handed, the replay's early break, the load-break and the stall guard's 'nobody is watching' (--frames, handed in).
    const std::string driverSource = withoutComments(readFile("src/core/SimulationDriver.cpp"));
    CHECK_MSG(!driverSource.empty(), "src/core/SimulationDriver.cpp is read");
    const std::string simulate = textOfSimulate(driverSource);
    CHECK_MSG(!simulate.empty(), "SimulationDriver::Simulate is found");
    has(simulate, "m_p.pacer.BeginFrame(timeControl, in.deltaTime, gameTick, in.clampedAway, in.stepping);",
        "the pacer is handed the frame's delta, the tick, what the clamp threw away and whether the editor stepped (M23, M24)");
    has(simulate, "m_framePaused = m_p.pacer.FramePaused();", "the dial's pause as the frame's pacing saw it");
    has(simulate, "if (!m_p.recording.Step(m_p.registry, clock.runTick)) break;", "a replay out of ticks leaves the loop here, after the two latches and before the pacer's BeginTick, "
        "and the tick it is indexed by is the RUN's (S19: a scene load starts the scene's tick over, and a recording that crossed one was indexed by a number that had restarted)");
    has(simulate, "if (m_p.sceneManager.HasPending()) break;", "a load asked for by a tick ends the frame's ticks");
    has(simulate, "TickPacer::ReplayIsStalled(m_p.pacer.StalledFrames(), in.nobodyWatching, clock.runTick, m_p.recording.ReplayTickCount())",
        "the stall guard's 'nobody is watching' is what Run hands in: --frames");
    has(simulate, "m_p.recording.NoteStalled(clock.runTick);", "and the stall is noted on the session, at the run's tick like the recorded ticks it is compared with");
    has(simulate, "++clock.tick; ++clock.runTick; if (tickPlan.held) ++clock.heldTicks;",
        "the clock step counts the scene's tick, then the run's (S19), then the held one: a held tick is counted by both, and nothing else counts the run");
    // The statements the tick is built from that no comparison world can vary (the tick length's fallback and the solver's substeps are
    // held by testTheTickLengthDecidesTheSolversSteps and its worlds; these are the spelling of the same statements, so that an edit shows
    // here first and a reader finds the reason): the default is used for a step that is not above zero, the substep count has a floor of one
    // and rounds to nearest, and the tracker is fed on a tick that runs the engine's physics and told it is held on one that does not.
    has(simulate, "const float gameTick = clock.fixedDelta > 0.0f ? clock.fixedDelta : kDefaultGameTick;",
        "a clock step that is not above zero is no tick length: the default is used (X56, X57)");
    // S32: the solver's rate is the scene's (PhysicsSettings::solver.stepHz), so the substep count is SolverSettings::Substeps of the tick, which holds the
    // old expression for the default rate (test_physics: testStepSettingSplitsATickIntoSubsteps compares it to the old statement for ten ticks, bit for bit, and
    // the cases of this suite hold the meaning: testTheTickLengthDecidesTheSolversSteps and testTheScenesSolverRateSplitsTheTickInTheDriverAndInTheHeadlessHost).
    has(simulate, "const SolverSettings::Substep solverPlan = (physicsSettings != nullptr ? physicsSettings->solver : SolverSettings{}).Substeps(gameTick);",
        "the solver's substeps are the tick shared out at the scene's rate, rounded, and never fewer than one (X51, X58, S32); a world with no settings in its context is the defaults");
    has(simulate, "const int physicsSubsteps = solverPlan.count;", "the count the plan says");
    has(simulate, "const float physicsStep = solverPlan.step;", "and the step each substep takes is the tick shared out");
    CHECK_MSG(simulate.find("kFixedPhysicsStep") == std::string::npos, "and the driver does not divide by the constant any more: the default rate is the settings' own (S32)");
    has(simulate,
        "if (tickPlan.updateContacts) { const auto* physics = m_p.registry.ctx().find<PhysicsSettings>(); "
        "m_p.contactTracker.SetSortedExits(physics != nullptr && physics->sortedContactExits); "
        "m_p.contactTracker.SetCanonicalExits(physics != nullptr && physics->canonicalOrder); m_p.contactTracker.SetTickSeconds(gameTick); "
        "m_p.contactTracker.Update(m_contacts, m_approaching); } else { m_p.contactTracker.HoldTick(); }",
        "the tracker is fed the tick's contacts, under the scene's choice of exit order and told the tick's length (its approach memory is a time), when the tick ran the engine's physics, and told it is held when not (X53, X54, X55, review)");
    CHECK_MSG(simulate.find("m_options") == std::string::npos && simulate.find("m_registry") == std::string::npos && simulate.find("m_pacer") == std::string::npos,
              "no member of the app is named in the driver's tick: the app's options and registry are reached through what it was handed");
    CHECK_MSG(countOf(simulate, "break;") == 2, "and the tick still has its two breaks");

    // The scene load and the click discard, which are the driver's since C4 (ApplyPendingSceneLoad, CloseFrameInput): Run calls the load
    // after the UI, then makes the edit-mode clears, then hands CloseFrameInput the play state READ NOW, after the call that builds the UI
    // and after the load and the clears (M25: read before the UI, where the editor can still press Stop), and then renders ImGui.
    has(run, "m_driver.ApplyPendingSceneLoad();", "a queued scene load is applied below the UI");
    has(run, "m_driver.CloseFrameInput(m_playMode.ShouldSimulate());",
        "clicks nothing will consume are dropped by the live ShouldSimulate(), read here (M25), and the tracker is republished");
    CHECK_MSG(countOf(run, "m_driver.ApplyPendingSceneLoad(") == 1 && countOf(run, "m_driver.CloseFrameInput(") == 1, "one call of each in Run");
    {
        const size_t ui = run.find(squeezed("m_editorLayer->BuildUI("));
        const size_t load = run.find(squeezed("m_driver.ApplyPendingSceneLoad();"));
        const size_t edit = run.find(squeezed("m_contactTracker.Clear(); m_driver.ClearContactViews(); }"));
        const size_t close = run.find(squeezed("m_driver.CloseFrameInput(m_playMode.ShouldSimulate());"));
        const size_t render = run.find(squeezed("ImGui::Render();"));
        CHECK_MSG(ui != std::string::npos && ui < load && load < edit && edit < close && close < render,
                  "CloseFrameInput(m_playMode.ShouldSimulate()) is after the call that builds the UI, after ApplyPendingSceneLoad and the edit-mode clears, and before ImGui::Render");
    }
    CHECK_MSG(run.find("UIInput::DiscardPendingClicks(") == std::string::npos && run.find("insert_or_assign<ContactTracker*>") == std::string::npos &&
                  run.find("applyPendingSceneLoad(") == std::string::npos && run.find("m_pacer.Reset(") == std::string::npos,
              "and none of the statements that moved is in Run any more: the click discard, the tracker's republish, the load and the pacer's reset");
    CHECK_MSG(run.find("TransformSystem::UpdateWorldTransforms(") == std::string::npos && countOf(run, "m_driver.ResolveWorldTransforms();") == 2,
              "the two transform passes are the driver's ResolveWorldTransforms, called twice in Run");

    // THE PHASES, in the driver's text (C4): each is the statements it was, spelled with the driver's names. `functionText` is one function of
    // SimulationDriver.cpp, from its signature to the next function at column zero.
    const std::string& driverText = driverSource;
    const auto functionText = [&](const char* signature) {
        const size_t begin = driverText.find(squeezed(signature));
        if (begin == std::string::npos) return std::string();
        const size_t end = driverText.find("void SimulationDriver::", begin + 10);
        return driverText.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
    };
    const std::string pre = functionText("void SimulationDriver::PreSimulate(bool discard) {");
    CHECK_MSG(!pre.empty(), "SimulationDriver::PreSimulate is found");
    has(pre,
        "if (discard) { Input::DiscardPendingTickInput(); } m_p.layers.SyncScene(m_p.registry); "
        "if (m_restored != nullptr) { RuntimeState::ApplyContributors(m_p.registry, *m_restored); m_restored.reset(); } ClearFramePaused(); }",
        "PreSimulate: the discard when told to, then SyncScene, then a restored checkpoint's contributors (S20R: a deliberate edit of this marker), then the paused flag's clear (M14, X35)");
    const std::string interpolate = functionText("void SimulationDriver::Interpolate() {");
    has(interpolate, "InterpolationSystem::Apply(m_p.registry, m_p.pacer.Alpha()); }", "Interpolate: Apply, handed the pacer's alpha (X39: zero)");
    const std::string layers = functionText("void SimulationDriver::UpdateLayers(float deltaTime) {");
    has(layers, "{ SUPERSONIC_PROFILE(GameLayers); m_p.layers.Update(m_p.registry, deltaTime); } }", "UpdateLayers: the layers' OnUpdate inside the GameLayers scope, handed the frame's delta");
    const std::string resolve = functionText("void SimulationDriver::ResolveWorldTransforms() {");
    has(resolve, "{ SUPERSONIC_PROFILE(Transform); TransformSystem::UpdateWorldTransforms(m_p.registry); } }", "ResolveWorldTransforms: one pass inside the Transform scope");
    const std::string load = functionText("void SimulationDriver::ApplyPendingSceneLoad() {");
    CHECK_MSG(!load.empty(), "SimulationDriver::ApplyPendingSceneLoad is found");
    has(load,
        "if (!m_p.sceneManager.HasPending()) return; SerializationResult result{}; if (!m_p.sceneManager.ApplyPending(m_p.registry, result)) { applyPendingSceneOperations(m_p.sceneManager, m_p.registry, m_p.recording); return; } "
        "if (result.ok) { SUPERSONIC_LOG_INFO(\"SupersonicApp\") << result.message; m_p.contactTracker.Clear(); ClearDebugContacts(); UIInput::ResetNavigation(m_p.registry); m_p.recording.NoteSceneLoaded(m_p.registry); } else { "
        "SUPERSONIC_LOG_ERROR(\"SupersonicApp\") << result.message; } if (m_onSceneLoaded) { m_onSceneLoaded(result); } m_p.pacer.Reset(); "
        "if (std::shared_ptr<const RuntimeState::Block> restored = m_p.sceneManager.TakeRestoredRuntime()) { const RuntimeState::DriverState& driver = RuntimeState::Driver(*restored); "
        "m_p.contactTracker.Restore(driver.contacts); m_p.pacer.RestoreAccumulator(driver.accumulator); InterpolationSystem::Apply(m_p.registry, RuntimeState::Alpha(*restored)); m_restored = std::move(restored); } "
        "applyPendingSceneOperations(m_p.sceneManager, m_p.registry, m_p.recording); }",
        "ApplyPendingSceneLoad: nothing pending and an unapplied request return before anything, a success clears the tracker and the held list and forgets the navigation focus "
        "(S14, stage 4: a deliberate edit of this marker) and tells the recording session of the load, last of the success branch (S19, step 2: the same), a failure only logs, the hook is called once with the result either way, and the pacer is reset (X46, M19), with the additive loads and unloads asked for beside it applied after it, and alone when no load was due (X4, step 1: a deliberate edit of this marker, neither of them resets anything). A restored checkpoint's driver half is put back after that reset (S20R: a deliberate edit of this marker)");
    const std::string close = functionText("void SimulationDriver::CloseFrameInput(bool shouldSimulateNow) {");
    has(close,
        "if (!shouldSimulateNow || m_framePaused || TimeControl::Get(m_p.registry).DiscardsQueuedInput()) { UIInput::DiscardPendingClicks(m_p.registry); } "
        "m_p.registry.ctx().insert_or_assign<ContactTracker*>(&m_p.contactTracker); }",
        "CloseFrameInput: the click discard on the play state it is handed, the paused flag and the dial as it stands, then the tracker's republish (M25, M26, X49)");

    // THE HOOK, in SupersonicApp.hpp: a lambda that captures `this` and reads m_editorLayer when it is CALLED. The editor layer is made later in the
    // constructor than the driver, so a capture of `m_editorLayer.get()` taken when the driver was built would be null, and the original's null
    // guard would turn that into silence (selection and undo stale after a load: no hash, trace or case shows it, the editor session does).
    const std::string header = withoutComments(readFile("src/core/SupersonicApp.hpp"));
    CHECK_MSG(!header.empty(), "src/core/SupersonicApp.hpp is read");
    // S13 adds one statement ahead of the editor's: a loaded scene's HUD pictures are read through the registry's resolver at the load
    // (UISystem::PrefetchImages), on a success only, in a game as well as in the editor. The editor's own half is as it was.
    has(header,
        "[this](const SerializationResult& result) { if (result.ok) UISystem::PrefetchImages(m_registry); if (m_editorLayer) { m_editorLayer->OnSceneLoaded(m_registry, result); } }",
        "the scene-loaded hook is a lambda that captures this, prefetches the scene's HUD images on a success and reads m_editorLayer when it is called");
    CHECK_MSG(header.find("m_editorLayer.get()") == std::string::npos && header.find("[&") == std::string::npos && header.find("[=") == std::string::npos,
              "and captures nothing else: not the editor layer's pointer taken early, not by default");
    CHECK_MSG(header.find("applyPendingSceneLoad") == std::string::npos && all.find("applyPendingSceneLoad") == std::string::npos,
              "and SupersonicApp no longer has a function of its own for the load");
}

// The markers of the frame's phases, in the order they are called, and what each is. A marker is the first occurrence AFTER the
// previous one, so a marker moved above its predecessor is not found where it is expected.
struct Phase { const char* marker; const char* name; };

// The frame, in SupersonicApp::Run: the tick is ONE call of the driver since C3, and since C4 every other phase that needs no window is a call
// of the driver too, at the statement where it stood.
const std::vector<Phase>& runPhases() {
    static const std::vector<Phase> phases = {
        {"InputPolling::Poll(*m_window);", "poll the devices once"},
        {"const bool stepping = m_playMode.ConsumeSingleStep();", "stepping"},
        {"m_driver.PreSimulate(", "PreSimulate: input discard, SyncScene, paused flag"},
        {"m_driver.Simulate(", "the tick (SimulationDriver::Simulate)"},
        {"m_perfTicks = m_pacer.Ticks();", "the perf sample's tick count"},
        {"m_driver.Interpolate();", "Interpolate"},
        {"AudioSystem::Update(", "audio"},
        {"AnimationSystem::Advance(", "animation"},
        {"ParticleSystem::Update(", "particles"},
        {"m_driver.UpdateLayers(deltaTime);", "layers OnUpdate"},
        {"m_driver.ResolveWorldTransforms();", "transform pass 1"},
        {"m_editorLayer->BuildUI(", "BuildUI"},
        {"m_driver.ApplyPendingSceneLoad();", "apply a pending scene load"},
        {"m_contactTracker.Clear();", "edit-mode clear"},
        {"m_driver.ClearContactViews();", "edit-mode clear of the contact views"},
        {"m_driver.CloseFrameInput(m_playMode.ShouldSimulate());", "click discard and tracker republish"},
        {"ImGui::Render();", "ImGui::Render"},
        {"m_driver.ResolveWorldTransforms();", "transform pass 2"},
    };
    return phases;
}

// The tick's twenty named steps and the frame around them, in SimulationDriver::Simulate: the same order the old text of Run had
// (the markers are the old ones with the driver's names), searched in the text of the function that holds them now.
const std::vector<Phase>& driverPhases() {
    static const std::vector<Phase> phases = {
        {"m_p.pacer.BeginFrame(", "pacer BeginFrame"},
        {"m_frameContacts.clear();", "frame contacts cleared"},
        {"while (m_p.pacer.NextTick()) {", "the tick loop"},
        {"m_contacts.clear();", "tick: contacts-clear"},
        {"InterpolationSystem::BeginTick(m_p.registry);", "tick: interp-begin"},
        {"Input::BeginTickInput();", "tick: input latch"},
        {"UIInput::BeginTickClicks(m_p.registry);", "tick: click latch"},
        {"if (!m_p.recording.Step(m_p.registry, clock.runTick)) break;", "tick: input-phase (RecordingSession::Step)"},
        {"m_p.pacer.BeginTick();", "tick: pacer BeginTick (plan)"},
        {"EventQueue::BeginTick(m_p.registry, tickPlan.held);", "tick: events-begin"},
        {"PhysicsSystem::Update(m_p.registry, physicsStep, &m_stepContacts, &m_stepApproaching);", "tick: physics"},
        {"++clock.tick;", "tick: clock"},
        {"SpriteAnimationSystem::Update(m_p.registry, gameTick);", "tick: sprites"},
        {"m_frameContacts.insert(", "tick: contacts-fold"},
        {"m_debugContacts.OnTick(m_contacts);", "tick: debug-contacts"},
        {"m_p.contactTracker.Update(m_contacts, m_approaching);", "tick: tracker"},
        {"m_p.layers.FixedUpdate(m_p.registry, gameTick);", "tick: layers"},
        {"ScriptEngine::Update(m_p.registry, gameTick);", "tick: scripts"},
        {"ScriptEngine::ApplyPendingCommands(m_p.registry);", "tick: commands"},
        {"EventQueue::EndTick(m_p.registry);", "tick: events-end"},
        {"InterpolationSystem::EndTick(m_p.registry);", "tick: interp-end"},
        {"Input::EndReplayedTick();", "tick: input-end"},
        {"m_p.pacer.EndTick();", "tick: pace"},
        {"if (m_p.sceneManager.HasPending()) break;", "tick: load-break"},
        {"m_p.pacer.EndFrame();", "pacer EndFrame"},
        {"TickPacer::ReplayIsStalled(", "stall guard"},
    };
    return phases;
}

// The four profile scopes the tick opens, each with the statement it brackets, in the order the tick opens them: `tools/speed.py` and the
// `[Profiler]` block attribute a frame's time by these zones, a dropped or re-zoned scope moves a cost into another row with every value
// the corpus and the hash read unchanged, and a time is no pass or fail (so no case can read one). Their spelling is the pin. They are
// not in driverPhases(): that list is the tick's twenty steps and the frame's markers around them (26 in all), which the card counts.
const std::vector<Phase>& driverScopes() {
    static const std::vector<Phase> phases = {
        {"SUPERSONIC_PROFILE(Physics); PhysicsSystem::Update(m_p.registry, physicsStep, &m_stepContacts, &m_stepApproaching);", "scope: Physics around the solver"},
        {"SUPERSONIC_PROFILE(Sprites); SpriteAnimationSystem::Update(m_p.registry, gameTick);", "scope: Sprites around the flipbooks"},
        {"SUPERSONIC_PROFILE(GameLayers); UIInput::EmitValueChangedEvents(m_p.registry); m_p.layers.FixedUpdate(m_p.registry, gameTick); }", "scope: GameLayers around the layers' tick (and, since S14, the UI's own value events, emitted first)"},
        {"{ SUPERSONIC_PROFILE(Scripts); ScriptEngine::Update(m_p.registry, gameTick); }", "scope: Scripts around the script pass"},
    };
    return phases;
}

// Whether `phases` are all found in `text`, in order, from `at`; `found` is the list for a message.
bool phasesInOrder(const std::string& text, size_t at, const std::vector<Phase>& phases, std::string& found) {
    bool inOrder = true;
    const char* previous = "the start";
    for (const Phase& phase : phases) {
        const size_t next = text.find(squeezed(phase.marker), at);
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
    return inOrder;
}

void testTheTweenStepIsInsideTheSpritesBlockAfterTheFlipbooksAndBeforeTheLayers() {
    // SOURCE TEXT, as driverPhases() is: the tween step is a statement inside the sprites step's block, not a twenty-first step (the table of
    // ARCHITECTURE.md 8f and tools/verify-tick-steps.sh would refuse one), after the flipbooks and before the layers.
    const std::string driverSource = withoutComments(readFile("src/core/SimulationDriver.cpp"));
    const std::string simulate = textOfSimulate(driverSource);
    CHECK_MSG(!simulate.empty(), "SimulationDriver::Simulate is found");
    const std::string block = squeezed("if (tickPlan.runSprites) {");
    const size_t open = simulate.find(block);
    CHECK_MSG(open != std::string::npos, "the sprites step's block is found");
    if (open == std::string::npos) return;
    const size_t close = simulate.find('}', open);
    const std::string inside = simulate.substr(open, close - open);
    const size_t flip = inside.find(squeezed("SpriteAnimationSystem::Update(m_p.registry, gameTick);"));
    const size_t tween = inside.find(squeezed("TweenSystem::Update(m_p.registry, gameTick);"));
    CHECK_MSG(flip != std::string::npos && tween != std::string::npos && flip < tween, "the tween step stands inside the sprites block, after the flipbooks");
    size_t count = 0;
    for (size_t at = simulate.find("TweenSystem::Update("); at != std::string::npos; at = simulate.find("TweenSystem::Update(", at + 1)) ++count;
    CHECK_EQ(static_cast<int>(count), 1);
    CHECK_MSG(simulate.find("TweenSystem::Update(") < simulate.find("m_p.layers.FixedUpdate("), "and before the layers");
}

void testTheSpriteGlueIsTheSpritesBlocksLastStatementAndTheSkeletalOneFollowsTheAnimationAdvance() {
    // SOURCE TEXT (S27, step 4). `AnimationFeedback::DispatchSprite` is a statement inside the sprites step's block, after the tween and before the layers, once, and not
    // in the else branch that clears the list for a held tick; `DispatchSkeletal` follows `AnimationSystem::Advance` in the frame and comes before the particles.
    const std::string driverSource = withoutComments(readFile("src/core/SimulationDriver.cpp"));
    const std::string simulate = textOfSimulate(driverSource);
    CHECK_MSG(!simulate.empty(), "SimulationDriver::Simulate is found");
    const size_t open = simulate.find(squeezed("if (tickPlan.runSprites) {"));
    CHECK_MSG(open != std::string::npos, "the sprites step's block is found");
    if (open == std::string::npos) return;
    const size_t close = simulate.find('}', open);
    const std::string inside = simulate.substr(open, close - open);
    const size_t tween = inside.find(squeezed("TweenSystem::Update(m_p.registry, gameTick);"));
    const size_t glue = inside.find(squeezed("AnimationFeedback::DispatchSprite(m_p.registry, clock.tick);"));
    CHECK_MSG(tween != std::string::npos && glue != std::string::npos && tween < glue, "the glue stands inside the sprites block, after the tween");
    CHECK_MSG(inside.find("AnimationFeedback::DispatchSprite(", glue + 1) == std::string::npos, "once in the block");
    const size_t elseEnd = simulate.find('}', close + 1);
    const std::string elseBranch = simulate.substr(close, elseEnd == std::string::npos ? std::string::npos : elseEnd - close);
    CHECK_MSG(elseBranch.find("SpriteEvents::Clear(") != std::string::npos && elseBranch.find("DispatchSprite") == std::string::npos, "the held tick's branch clears the list and dispatches nothing");
    size_t count = 0;
    for (size_t at = simulate.find("DispatchSprite("); at != std::string::npos; at = simulate.find("DispatchSprite(", at + 1)) ++count;
    CHECK_EQ(static_cast<int>(count), 1);
    CHECK_MSG(simulate.find("DispatchSprite(") < simulate.find("m_p.layers.FixedUpdate("), "and before the layers");

    const std::string appSource = withoutComments(textOfRun(readFile("src/core/SupersonicApp.cpp")));
    CHECK_MSG(!appSource.empty(), "SupersonicApp::Run is found");
    const size_t advance = appSource.find("AnimationSystem::Advance(");
    const size_t skeletal = appSource.find(squeezed("AnimationFeedback::DispatchSkeletal(m_registry);"));
    const size_t particles = appSource.find("ParticleSystem::Update(");
    const size_t audio = appSource.find("AudioSystem::Update(");
    CHECK_MSG(audio != std::string::npos && advance != std::string::npos && skeletal != std::string::npos && particles != std::string::npos &&
                  audio < advance && advance < skeletal && skeletal < particles,
              "the frame is the audio update, the animation advance, the skeletal glue, the particles");
    size_t skeletalCount = 0;
    for (size_t at = appSource.find("DispatchSkeletal("); at != std::string::npos; at = appSource.find("DispatchSkeletal(", at + 1)) ++skeletalCount;
    CHECK_EQ(static_cast<int>(skeletalCount), 1);
}

void testRunAndRunFrameCallThePhasesInOneOrder() {
    // SOURCE TEXT. The order of the frame's phase calls in SupersonicApp::Run (the tick is one call of the driver since C3) and of the
    // tick's twenty named steps inside SimulationDriver::Simulate, as the text has them. Written in C0 against Run alone, with the tick
    // inline; C3 moved the tick's markers to the driver's text, unchanged in order and in number; C4 adds RunFrame, extracts the
    // ordered phase calls of both and requires them equal modulo the omissions the contract lists. A marker found only BEFORE its
    // predecessor, or not at all, is a statement that moved: the catcher, by spelling and order and not by meaning, of M14 (SyncScene
    // moved), M15 (Interpolate after the layers), M16 and M17 (a transform pass dropped or moved) and M18 (an extra pass before the
    // ticks), which every pin is blind to.
    const std::string source = readFile("src/core/SupersonicApp.cpp");
    CHECK_MSG(!source.empty(), "src/core/SupersonicApp.cpp is read");
    if (source.empty()) return;
    const std::string run = withoutComments(textOfRun(source));
    CHECK_MSG(!run.empty(), "SupersonicApp::Run is found");

    // Only the part of Run after the polling: the prologue has its own `m_contactTracker.Clear()`-shaped lines elsewhere.
    const size_t at = run.find(squeezed("InputPolling::Poll(*m_window);"));
    CHECK_MSG(at != std::string::npos, "the frame's poll is found");
    if (at == std::string::npos) return;

    std::string found;
    CHECK_MSG(phasesInOrder(run, at, runPhases(), found), "the phases of Run, in the order they must be found:\n" + found);

    // The tick's steps, in the driver's text.
    const std::string driverSource = withoutComments(readFile("src/core/SimulationDriver.cpp"));
    CHECK_MSG(!driverSource.empty(), "src/core/SimulationDriver.cpp is read");
    const std::string simulate = textOfSimulate(driverSource);
    CHECK_MSG(!simulate.empty(), "SimulationDriver::Simulate is found");
    std::string driverFound;
    CHECK_MSG(phasesInOrder(simulate, 0, driverPhases(), driverFound), "the steps of the tick in SimulationDriver::Simulate, in the order they must be found:\n" + driverFound);

    std::string scopesFound;
    CHECK_MSG(phasesInOrder(simulate, 0, driverScopes(), scopesFound), "the profile scopes of the tick, in the order they must be found:\n" + scopesFound);
    size_t scopes = 0;
    for (size_t pos = simulate.find("SUPERSONIC_PROFILE("); pos != std::string::npos; pos = simulate.find("SUPERSONIC_PROFILE(", pos + 1)) ++scopes;
    CHECK_EQ(static_cast<int>(scopes), 4);

    // The pass count: two transform passes in Run (the driver's ResolveWorldTransforms, since C4), never a third (M18's "helpful refresh" is a call
    // that is not a marker), and none in the driver's tick (a refresh inside the tick is H1's repair, which this card does not make).
    size_t passes = 0;
    for (size_t pos = run.find("m_driver.ResolveWorldTransforms("); pos != std::string::npos; pos = run.find("m_driver.ResolveWorldTransforms(", pos + 1)) ++passes;
    CHECK_EQ(static_cast<int>(passes), 2);
    CHECK_MSG(run.find("UpdateWorldTransforms") == std::string::npos, "Run calls no transform pass of its own: both are ResolveWorldTransforms");
    CHECK_MSG(simulate.find("UpdateWorldTransforms") == std::string::npos && simulate.find("InterpolationSystem::Apply") == std::string::npos,
              "the driver's tick refreshes no world matrix and draws no interpolated pose: both are the frame's");
    size_t applies = 0;
    for (size_t pos = run.find("m_driver.Interpolate("); pos != std::string::npos; pos = run.find("m_driver.Interpolate(", pos + 1)) ++applies;
    CHECK_EQ(static_cast<int>(applies), 1);

    // RUN AND RUNFRAME ARE TWO STATEMENTS OF ONE ORDER (C4). RunFrame is the ONE definition of the frame minus presentation, written for a caller
    // with no window; Run is the app's frame. The phase calls of the two, in the order they stand, must be equal MODULO THE OMISSIONS THE
    // CONTRACT LISTS: audio, animation and particles, the time-travel record, camera input, the editor wiring and BuildUI, the edit-mode clears,
    // material sync, the UI input pass and ImGui::Render are Run's alone (each is checked to be in Run and NOT in RunFrame, so the list is the
    // contract and not a guess), and RunFrame's alone are the call that feeds the devices (Run polls them) and the virtual view (where BuildUI
    // publishes the real one). A later card that edits the order in one and not the other fails here, printing both lists.
    const std::string frameText = textOfDriverFunction(driverSource, "void SimulationDriver::RunFrame(float deltaTime) {");
    CHECK_MSG(!frameText.empty(), "SimulationDriver::RunFrame is found");
    const std::vector<std::string> inRun = phaseCallsOf(run.substr(at));
    const std::vector<std::string> inFrame = phaseCallsOf(frameText);
    CHECK_MSG(inRun == inFrame, "Run and RunFrame call the frame's phases in one order:\n    Run:      " + joined(inRun) + "\n    RunFrame: " + joined(inFrame));
    CHECK_MSG(inRun.size() == 8 && inRun.front() == "PreSimulate" && inRun.back() == "ResolveWorldTransforms",
              "and that order is the eight calls the card names: PreSimulate, Simulate, Interpolate, UpdateLayers, ResolveWorldTransforms, ApplyPendingSceneLoad, CloseFrameInput, ResolveWorldTransforms (found: " +
                  joined(inRun) + ")");
    // The sprite uv apply (SpriteAnimationSystem::Apply) is the contract's tenth omission and was checked by nothing until the fix pass: a RunFrame that called
    // it would have written the material fields no hash folds, and left every world, trace and pin where they were.
    for (const char* omitted : {"AudioSystem::Update(", "AnimationSystem::Advance(", "ParticleSystem::Update(", "TimeTravelDebugger::RecordFrame(", "CameraSystem::Update(",
                                "m_editorLayer->BuildUI(", "m_contactTracker.Clear();", "MaterialSystem::Sync(", "SpriteAnimationSystem::Apply(", "ImGui::Render("}) {
        CHECK_MSG(run.find(omitted) != std::string::npos, std::string("an omission the contract lists is in Run (and so is a real difference): ") + omitted);
        CHECK_MSG(frameText.find(omitted) == std::string::npos, std::string("and RunFrame does not do it: ") + omitted);
    }
    // UIInput::Update, the contract's last omission, is not a statement of Run: the editor's BuildUI reaches it through UISystem::Render, so it cannot be
    // held the way the ten above are (present in Run, absent from RunFrame). What is held is the two halves of the claim: RunFrame runs no UI pass, and the
    // call is where the contract says it is, in the UI pass (src/core/UISystem.cpp). Clicks reach a headless run only from a replay.
    CHECK_MSG(frameText.find("UIInput::Update(") == std::string::npos && frameText.find("UISystem::") == std::string::npos, "RunFrame runs no UI pass either (UIInput::Update is inside BuildUI)");
    {
        const std::string uiPass = withoutComments(readFile("src/core/UISystem.cpp"));
        CHECK_MSG(uiPass.find("UIInput::Update(") != std::string::npos, "UIInput::Update is the UI pass's: src/core/UISystem.cpp calls it, which is where the contract says it stands");
    }

    // WHERE THE EDITOR'S GATE'S BRACES ARE (the fix pass). Everything above holds the TEXTUAL order, which any placement of the two braces of the gate
    // (`if (ShouldSimulate() || stepping) { if (!IsRewinding()) {`) that keeps the text in order satisfies, and the card's invariant is about the braces:
    // edit mode, an editor Pause and a time-travel scrub call no phase between PreSimulate and the first transform pass, and every other phase is called
    // on every frame. So the brace depth of each call is read. Simulate, Interpolate and UpdateLayers stand two levels inside the gate and the gate does not
    // close between them; PreSimulate, both transform passes, the load and the click discard stand at the loop's own level. The mutants it holds: UpdateLayers
    // moved out of the gate (game layers would run in edit mode, under an editor Pause and while the debugger scrubs), the first pass moved into it (edit
    // mode and a scrub would skip the pass the editor's gizmo reads), a load or a click discard that waits for the play state (an editor in edit mode would
    // never apply a queued load). No packaged-game corpus line reaches any of them: a packaged game is always playing and never rewinds.
    {
        const std::vector<int> depth = braceDepths(run);
        CHECK_MSG(depth.back() == 0, "Run's text ends with its braces balanced (the depth reader was not thrown by a literal): " + std::to_string(depth.back()));
        const auto positionOf = [&](const char* call, bool last) {
            return last ? run.rfind(call) : run.find(call);
        };
        const size_t pre = positionOf("m_driver.PreSimulate(", false);
        const size_t simulateCall = positionOf("m_driver.Simulate(", false);
        const size_t interpolate = positionOf("m_driver.Interpolate(", false);
        const size_t layers = positionOf("m_driver.UpdateLayers(", false);
        const size_t pass1 = positionOf("m_driver.ResolveWorldTransforms(", false);
        const size_t load = positionOf("m_driver.ApplyPendingSceneLoad(", false);
        const size_t close = positionOf("m_driver.CloseFrameInput(", false);
        const size_t pass2 = positionOf("m_driver.ResolveWorldTransforms(", true);
        const bool allFound = pre != std::string::npos && simulateCall != std::string::npos && interpolate != std::string::npos && layers != std::string::npos &&
                           pass1 != std::string::npos && load != std::string::npos && close != std::string::npos && pass2 != std::string::npos && pass1 != pass2;
        CHECK_MSG(allFound, "the eight phase calls are found in Run, for their depths");
        if (allFound) {
            const int level = depth[pre];
            const auto atDepth = [&](size_t position, int expected, const char* what) {
                CHECK_MSG(depth[position] == expected, std::string(what) + ": brace depth " + std::to_string(depth[position] - level) + " relative to PreSimulate's, expected " +
                                                           std::to_string(expected - level));
            };
            atDepth(pass1, level, "the first transform pass is OUTSIDE the editor's gate (edit mode, an editor Pause and a scrub still run it: X100)");
            atDepth(load, level, "ApplyPendingSceneLoad is called on every frame, in edit mode too (X101)");
            atDepth(close, level, "CloseFrameInput is called on every frame (X102)");
            atDepth(pass2, level, "the second transform pass is outside the gate");
            atDepth(simulateCall, level + 2, "Simulate is inside both of the editor's gates");
            atDepth(interpolate, level + 2, "Interpolate is inside both of the editor's gates");
            atDepth(layers, level + 2, "UpdateLayers is inside both of the editor's gates: the layers' OnUpdate does not run in edit mode, under an editor Pause or while the debugger scrubs (X99)");
            int shallowest = level + 2;
            for (size_t i = simulateCall; i <= layers; ++i) shallowest = std::min(shallowest, depth[i]);
            CHECK_MSG(shallowest == level + 2, "and the gate does not close between Simulate and UpdateLayers (a gate closed and opened again would let the three calls agree)");
        }
        // RunFrame has no gate: every phase is a statement of its own body, called every frame, in a frame that is playing, not rewinding and not editing.
        const std::vector<int> frameDepth = braceDepths(frameText);
        CHECK_MSG(frameDepth.back() == 0, "RunFrame's text ends with its braces balanced: " + std::to_string(frameDepth.back()));
        for (const auto& call : phaseCallsWithPositionsOf(frameText)) {
            CHECK_MSG(frameDepth[call.first] == 1, "RunFrame calls " + call.second + " unconditionally, at the top level of its body (depth " + std::to_string(frameDepth[call.first]) + ")");
        }
    }
    // What RunFrame does that Run does not, and where it stands: the devices (`Input::Update(RawInputState{})`, the slot of InputPolling::Poll) first, and
    // the virtual view after the first transform pass and before the load, exactly where BuildUI publishes the real one.
    {
        const size_t update = frameText.find(squeezed("Input::Update(RawInputState{});"));
        const size_t pre = frameText.find("PreSimulate(");
        const size_t pass1 = frameText.find("ResolveWorldTransforms(");
        const size_t publish = frameText.find("PublishVirtualViewport(");
        const size_t load = frameText.find("ApplyPendingSceneLoad(");
        CHECK_MSG(update != std::string::npos && update < pre, "RunFrame feeds the devices (the away snapshot) before anything else, where Run polls them");
        CHECK_MSG(pass1 != std::string::npos && pass1 < publish && publish < load,
                  "RunFrame publishes the virtual view after the first transform pass and before the scene load");
        const size_t poll = run.find(squeezed("InputPolling::Poll(*m_window);"));
        const size_t runPre = run.find("m_driver.PreSimulate(");
        const size_t runPass1 = run.find("m_driver.ResolveWorldTransforms(");
        const size_t ui = run.find("m_editorLayer->BuildUI(");
        const size_t runLoad = run.find("m_driver.ApplyPendingSceneLoad(");
        CHECK_MSG(poll < runPre && runPass1 < ui && ui < runLoad, "and Run has its counterparts in the same places: the poll before PreSimulate, BuildUI between the first pass and the load");
    }
}

// S16: the 2D camera rig's step is a statement of the `commands` step's block, after ApplyPendingCommands (and the audio ledger's tick) and before the events end, behind the same
// world-time gate. It is not one of the twenty names (driverPhases() is those and the frame's), so its place is held here: by the text, and by what a real tick does with it. A rig that ran
// BEFORE the commands read a target a script had just destroyed as if it were still there (the camera took one more step towards it), and one that ran outside the gate moved the camera in a tick
// that passes no world time. The mutants of both survived every other gate (tests/test_camera2d.cpp cannot see the driver's order).
SupersonicEntity g_camKillTarget = 0;
int g_camKillRuns = 0;
void cameraKillerScript(SupersonicScriptContext* context) {
    if (++g_camKillRuns == 10) context->world->destroyEntity(context->world->opaque, g_camKillTarget);
}
struct CameraTargetMover final : EngineLayer {
    entt::entity target{entt::null};
    const char* Name() const override { return "CameraTargetMover"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        if (registry.valid(target)) registry.get<TransformComponent>(target).position.x += 1.0f;
    }
};
void testTheCameraRigStepsAfterTheCommandsAndInsideTheWorldTimeGate() {
    // The text: ApplyPendingCommands, then the rig (behind `tickPlan.runScripts`), then the events end.
    const std::string simulate = textOfSimulate(withoutComments(readFile("src/core/SimulationDriver.cpp")));
    CHECK_MSG(!simulate.empty(), "SimulationDriver::Simulate is found");
    const std::string rigStatement = squeezed("if (tickPlan.runScripts) CameraFollowSystem::Update(m_p.registry, gameTick);");
    const size_t commandsAt = simulate.find(squeezed("ScriptEngine::ApplyPendingCommands(m_p.registry);"));
    const size_t rigAt = simulate.find(rigStatement);
    const size_t endAt = simulate.find(squeezed("EventQueue::EndTick(m_p.registry);"));
    CHECK_MSG(commandsAt != std::string::npos && rigAt != std::string::npos && endAt != std::string::npos && commandsAt < rigAt && rigAt < endAt,
              "the rig's step stands between ApplyPendingCommands and EventQueue::EndTick, behind the runScripts gate");
    CHECK_MSG(simulate.find(rigStatement, rigAt + 1) == std::string::npos, "and only once");

    // The behaviour: a camera that lags a target a layer moves one unit a tick; in tick 10 a script destroys the target (queued, applied by the commands step of that tick).
    restInput();
    ScriptRegistry::Get().Register("SimDriverCameraKiller", &cameraKillerScript, ScriptRegistry::Origin::Plugin);
    DriverWorld w;
    EntityIds::Attach(w.registry);
    const entt::entity target = w.registry.create();
    w.registry.emplace<TransformComponent>(target);
    EntityIds::Assign(w.registry, target);
    const entt::entity camera = w.registry.create();
    {
        auto& view = w.registry.emplace<CameraComponent>(camera);
        view.projection = CameraComponent::Projection::Orthographic;
        view.isPrimary = true;
        auto& rig = w.registry.emplace<CameraFollowComponent>(camera);
        rig.target.id = EntityIds::Of(w.registry, target);
        rig.model = CameraFollowComponent::Model::Lag;
        rig.smoothTime = 0.5f;
    }
    const entt::entity scripted = w.registry.create();
    w.registry.emplace<TransformComponent>(scripted);
    w.registry.emplace<ScriptComponent>(scripted).scriptName = "SimDriverCameraKiller";
    EntityIds::Assign(w.registry, scripted);
    g_camKillTarget = ScriptEngine::TokenOf(w.registry, target);
    g_camKillRuns = 0;
    auto mover = std::make_unique<CameraTargetMover>();
    mover->target = target;
    w.layers.Push(std::move(mover), w.registry);

    legacy::FrameIn in;
    in.deltaTime = 1.0f / 60.0f;
    std::vector<float> cameraX;
    for (int frame = 0; frame < 14; ++frame) {
        appFrame(w, in);
        cameraX.push_back(w.registry.get<CameraFollowComponent>(camera).position.x);   // the rig's own state: CameraComponent holds the frame's interpolated pose
    }
    const bool targetGone = !w.registry.valid(target);
    ScriptRegistry::Get().UnregisterPluginScripts();
    restInput();

    CHECK_MSG(targetGone && g_camKillRuns == 14, "the script ran once a tick and destroyed the target in its tenth run");
    CHECK_MSG(cameraX[7] > cameraX[6] && cameraX[8] > cameraX[7], "while the target lives the camera lags towards it, tick by tick: " + std::to_string(cameraX[6]) + ", " + std::to_string(cameraX[7]) + ", " + std::to_string(cameraX[8]));
    CHECK_MSG(cameraX[9] == cameraX[8], "in the tick whose script destroyed it the rig reads the target as it now is (gone) and holds the camera: " + std::to_string(cameraX[8]) + " then " + std::to_string(cameraX[9]));
    CHECK_MSG(cameraX[13] == cameraX[9], "and it stays held");
}

void testRunFrameHandsThePhasesWhatTheyAreMeantToGet() {
    // SOURCE TEXT, spelling and not meaning. What RunFrame hands the phases are the editor's operands fixed to what a headless run has: the discard is
    // only the game's own pause (the editor is always playing and never scrubbing), the tick is handed the frame's delta, nothing thrown away by a
    // clamp, no Step, and NOBODY WATCHING (so a replay a layer has paused ends as a stalled one, as under --frames), and the play state the click
    // discard reads is true. Run's own are held by testRunHandsThePhasesWhatTheyAreMeantToGet.
    const std::string driverSource = withoutComments(readFile("src/core/SimulationDriver.cpp"));
    CHECK_MSG(!driverSource.empty(), "src/core/SimulationDriver.cpp is read");
    const std::string frame = textOfDriverFunction(driverSource, "void SimulationDriver::RunFrame(float deltaTime) {");
    CHECK_MSG(!frame.empty(), "SimulationDriver::RunFrame is found");
    const auto has = [&](const std::string& needle, const std::string& what) {
        CHECK_MSG(frame.find(squeezed(needle)) != std::string::npos, what + "\n    missing: " + needle);
    };
    has("Input::Update(RawInputState{});", "the devices are fed a snapshot of nothing held (the away snapshot under IgnoreLiveDevices), once");
    has("PreSimulate(TimeControl::Get(m_p.registry).DiscardsQueuedInput());", "the discard is the game's own pause and nothing else");
    has("Simulate({deltaTime, 0.0, false, true});", "the tick is handed the frame's delta, no clamped time, no Step, and nobody watching");
    has("Interpolate();", "the pose is drawn");
    has("UpdateLayers(deltaTime);", "the layers' OnUpdate is handed the frame's delta");
    has("if (m_viewWidth >= 1 && m_viewHeight >= 1) { PublishVirtualViewport(m_p.registry, static_cast<float>(m_viewWidth), static_cast<float>(m_viewHeight)); }",
        "the virtual view is published only when one is configured, with the whole extent");
    has("CloseFrameInput(true);", "the play state the click discard reads is always true");
    CHECK_MSG(frame.find("m_options") == std::string::npos && frame.find("m_playMode") == std::string::npos && frame.find("SetWallClock") == std::string::npos,
              "RunFrame reads no option and no play state, and sets no wall clock on the pacer: that is what makes it virtual time");
    size_t simulates = 0;
    for (size_t pos = frame.find(" Simulate("); pos != std::string::npos; pos = frame.find(" Simulate(", pos + 1)) ++simulates;
    CHECK_MSG(simulates == 1, "and the tick is one call");
}

// The text of one function of a file at column zero, from its signature (squeezed) to the first line that starts a new top-level thing: `until` is a
// squeezed marker that follows it.
std::string textBetween(const std::string& text, const std::string& begin, const std::string& until) {
    const size_t from = text.find(squeezed(begin));
    if (from == std::string::npos) return {};
    const size_t to = until.empty() ? std::string::npos : text.find(squeezed(until), from + 1);
    return text.substr(from, to == std::string::npos ? std::string::npos : to - from);
}

void testTheConstructorStartsTheWorldInTheAppsOrder() {
    // SOURCE TEXT (C5), spelling and order and not meaning. The constructor's startup, as it calls the shared pieces: the plugin's path, the driver's two
    // pointers, the registry's ids BEFORE the load, the asset scan, the scene load with Play, and the recording session last. The order is the whole of the
    // risk of this stage: EntityIds::Attach before the load decides how the load numbers entities and how the hash seeds them, so a swapped pair moves checkpoint
    // 0 of every scene whose file carries no ids (MainScene and the tests/smoke scenes; M31: Attach after the load; the three scenes that carry a NextEntityId
    // do not see it), and a Play before the manager adopts the scene, or a load before the pointers are published, is
    // visible to nothing a hash reads, so only this text holds it. The moved statements are read in their new files.
    const std::string source = readFile("src/core/SupersonicApp.cpp");
    CHECK_MSG(!source.empty(), "src/core/SupersonicApp.cpp is read");
    if (source.empty()) return;
    const size_t begin = source.find("SupersonicApp::SupersonicApp(");
    const size_t end = source.find("\nvoid SupersonicApp::PushLayer(", begin == std::string::npos ? 0 : begin);
    CHECK_MSG(begin != std::string::npos && end != std::string::npos, "the constructor is found");
    if (begin == std::string::npos || end == std::string::npos) return;
    const std::string ctor = withoutComments(source.substr(begin, end - begin));
    const std::string all = withoutComments(source);
    const auto countOf = [](const std::string& haystack, const std::string& needle) {
        size_t count = 0;
        for (size_t at = haystack.find(needle); at != std::string::npos; at = haystack.find(needle, at + 1)) ++count;
        return count;
    };

    // The calls, in the order the constructor makes them. Each marker is searched AFTER the one before it.
    static const Phase startup[] = {
        {"ScriptEngine::RegisterBuiltInScripts(); m_hotReload = std::make_unique<HotReloadEngine>(); const std::filesystem::path plugin = ScriptPluginPath(); "
         "if (GameRuntime::WantsScriptPlugin(m_manifest)) m_hotReload->WatchPlugin(plugin); else GameRuntime::WarnOfAPluginNotLoaded(plugin);", "the built-in scripts, then the plugin at the shared path"},
        {"m_driver.PublishContext();", "the driver publishes the tracker and the scene manager"},
        {"m_registry.ctx().insert_or_assign<WindowControl*>(", "the window's pointer, which stays the app's"},
        {"EntityIds::Attach(m_registry);", "the registry's ids, BEFORE the load"},
        {"AssetDatabase::Instance().Scan(\"assets\")", "the asset scan, before the first scene is read"},
        {"if (!m_manifest.isGame) initECS();", "the editor's demo scene"},
        {"const std::string startupScene = m_options.scenePath.empty() ? m_manifest.startupScene : m_options.scenePath;", "the scene the run starts in"},
        {"LoadStartupWorld(m_registry, m_sceneManager, m_playMode, startupScene, m_manifest.isGame || !m_options.scenePath.empty());", "the scene load, Play and what they log"},
        {"m_recordingSession.SetUp(m_registry, {m_options.replayPath, m_options.recordPath}, startupScene);", "the recording session, last"},
    };
    std::string found;
    const bool inOrder = phasesInOrder(ctor, 0, std::vector<Phase>(std::begin(startup), std::end(startup)), found);
    CHECK_MSG(inOrder, "the constructor's startup calls are in the app's order\n" + found);

    CHECK_MSG(countOf(ctor, "m_driver.PublishContext(") == 1 && countOf(ctor, "LoadStartupWorld(") == 1 && countOf(ctor, "EntityIds::Attach(") == 1 && countOf(ctor, "ScriptPluginPath(") == 1,
              "one call each of PublishContext, LoadStartupWorld, EntityIds::Attach and ScriptPluginPath");
    // The result is ignored, as it always was: the call is a statement of its own after the previous statement's semicolon, and nothing reads what it returns
    // (the app logs "Falling back to the built-in scene" and carries on; the host of C6 is the caller that refuses).
    {
        const std::string call = "LoadStartupWorld(";
        const size_t at = ctor.find(call);
        const bool statement = at != std::string::npos && at >= 2 && ctor.compare(at - 2, 2, "; ") == 0;
        const size_t close = at == std::string::npos ? at : ctor.find(");", at);
        CHECK_MSG(statement && close != std::string::npos && ctor.compare(close, 3, "); ") == 0, "LoadStartupWorld is a statement whose answer nothing reads");
    }
    for (const char* moved : {"insert_or_assign<ContactTracker*>", "insert_or_assign<SceneManager*>", "AdoptLoaded(", "SceneSerializer::Deserialize(", "Falling back to the built-in scene",
                              "m_playMode.Play(", "scriptPluginPath", "std::filesystem::path ScriptPluginPath("}) {
        CHECK_MSG(all.find(moved) == std::string::npos, std::string("the statement `") + moved + "` is not in SupersonicApp.cpp any more: it moved to the driver, the startup or the plugin's path");
    }

    // The driver's two pointers, in this order (the second is independent of the first, so a swap is invisible to behaviour; the text holds it), and
    // nothing else: the frame's republish stays the tracker alone (held by the CloseFrameInput text above).
    const std::string driverSource = withoutComments(readFile("src/core/SimulationDriver.cpp"));
    const std::string publish = textBetween(driverSource, "void SimulationDriver::PublishContext() {", "void SimulationDriver::");
    CHECK_MSG(!publish.empty(), "SimulationDriver::PublishContext is found");
    CHECK_MSG(publish == squeezed("void SimulationDriver::PublishContext() { m_p.registry.ctx().insert_or_assign<ContactTracker*>(&m_p.contactTracker); "
                                  "m_p.registry.ctx().insert_or_assign<SceneManager*>(&m_p.sceneManager); }") + " ",
              "PublishContext is the tracker's publish and then the scene manager's, and nothing else\n    got: " + publish);

    // The startup block as it was, one statement after another: the gate, the load of a scene that is named (a game with none builds its own world), the log
    // of its message, the fall back announced for a failure and the manager told of a success (AdoptLoaded), and only then Play, whose own failure is logged.
    const std::string startupSource = withoutComments(readFile("src/core/StartupWorld.cpp"));
    CHECK_MSG(!startupSource.empty(), "src/core/StartupWorld.cpp is read");
    const std::string load = textBetween(startupSource, "StartupWorldResult LoadStartupWorld(", "");
    CHECK_MSG(!load.empty(), "LoadStartupWorld is found");
    static const Phase block[] = {
        {"if (hasSceneOrIsGame) {", "the gate: a game, or a --scene"},
        {"const bool hasScene = !startupScene.empty();", "a scene is named"},
        {"SerializationResult loaded{true, \"No startup scene; the game builds its own world.\"};", "a game with none builds its own world"},
        {"if (hasScene) loaded = SceneSerializer::Deserialize(registry, startupScene);", "the load"},
        {"SUPERSONIC_LOG_INFO(\"SupersonicApp\") << loaded.message << std::endl;", "its message, at Info"},
        {"if (!loaded.ok) { SUPERSONIC_LOG_ERROR(\"SupersonicApp\") << \"Falling back to the built-in scene.\" << std::endl; }", "a failure is announced"},
        {"else if (hasScene) { sceneManager.AdoptLoaded(startupScene); }", "a success is adopted by the manager"},
        {"const auto started = playMode.Play(registry);", "Play, AFTER the manager adopted the scene"},
        {"if (!started.ok) { SUPERSONIC_LOG_ERROR(\"SupersonicApp\") << started.message << std::endl; }", "Play's failure is logged"},
    };
    std::string blockFound;
    CHECK_MSG(phasesInOrder(load, 0, std::vector<Phase>(std::begin(block), std::end(block)), blockFound), "LoadStartupWorld's statements are in the order the constructor had them\n" + blockFound);
    CHECK_MSG(countOf(load, "AdoptLoaded(") == 1 && countOf(load, ".Play(") == 1 && countOf(load, "SceneSerializer::Deserialize(") == 1, "one load, one adoption and one Play");

    // The plugin's path, in its own file: beside the running executable first, then the build trees under the working directory, Release before Debug,
    // then the bare name. (A unit case holds the legs a tree lets it reach; this holds the rest.)
    const std::string pluginSource = withoutComments(readFile("src/core/ScriptPluginPath.cpp"));
    CHECK_MSG(!pluginSource.empty(), "src/core/ScriptPluginPath.cpp is read");
    static const Phase legs[] = {
        {"std::filesystem::path ScriptPluginPath() {", "the function, in namespace Supersonic and not in an anonymous one"},
        {"#if defined(_WIN32) constexpr const char* name = \"GameScripts.dll\"; #elif defined(__APPLE__) constexpr const char* name = \"GameScripts.dylib\"; #else constexpr const char* name = \"GameScripts.so\"; #endif",
         "the plugin's name on each platform (the lines this platform does not compile are read here)"},
        {"const std::filesystem::path exePath = ExecutablePath();", "the running executable"},
        {"const std::filesystem::path beside = exePath.parent_path() / name; if (std::filesystem::exists(beside, ec)) return beside;", "beside it, first"},
        {"for (const char* config : {\"build/Release/\", \"build/Debug/\"}) {", "then Release, then Debug, under the working directory"},
        {"const std::filesystem::path candidate = std::filesystem::path(config) / name; if (std::filesystem::exists(candidate, ec)) return candidate;", "the first that exists"},
        {"return name;", "and the bare name last"},
    };
    std::string legsFound;
    CHECK_MSG(phasesInOrder(pluginSource, 0, std::vector<Phase>(std::begin(legs), std::end(legs)), legsFound), "ScriptPluginPath's legs are in the order they were\n" + legsFound);
    const std::string pluginHeader = withoutComments(readFile("src/core/ScriptPluginPath.hpp"));
    CHECK_MSG(pluginHeader.find("std::filesystem::path ScriptPluginPath();") != std::string::npos, "and the header declares it");
}

void testTheHostsConstructorIsTheAppsInTheAppsOrderMinusWhatNeedsAWindow() {
    // SOURCE TEXT (C6), spelling and order and not meaning. SimulationHost's constructor, statement for statement against SupersonicApp's and in the app's order: the options'
    // warnings, the manifest, the asset root for a game, the default bindings (before any layer binds its own), the built-in scripts and the plugin IN PLACE, the devices
    // answered as a hidden window answers them, the driver's two pointers, the registry's ids BEFORE the load (a determinism property: StartupWorld.hpp says why), the asset scan,
    // the scene load and Play, and the recording session LAST (it pins the tick length and the seed from a replay file before any layer attaches). What it leaves out is
    // listed in the header, each with why it cannot move a hash, and is read ABSENT here: a start that quietly grew a job system or an audio engine would no longer be the
    // one the pins were held to.
    const std::string hostSource = withoutComments(readFile("src/core/SimulationHost.cpp"));
    CHECK_MSG(!hostSource.empty(), "src/core/SimulationHost.cpp is read");
    const std::string ctor = textBetween(hostSource, "SimulationHost::SimulationHost(const LaunchOptions& options, const GameManifest* manifest) : m_options(options) {", "SimulationHost::~SimulationHost()");
    CHECK_MSG(!ctor.empty(), "the constructor is found");
    static const Phase startup[] = {
        {"for (const std::string& warning : m_options.warnings) { SUPERSONIC_LOG_WARN(\"LaunchOptions\") << warning; }", "the options' warnings, said first"},
        {"m_manifest = manifest ? *manifest : GameRuntime::Load();", "the manifest: a declared one wins and skips the lookup"},
        {"if (!GameRuntime::MountPack(m_manifest.pack, ExecutableDirectory(), m_pack, packHoldsAssets, why)) throw HeadlessRefusal(why);", "a game's pack is mounted before anything reads, and one that cannot be is a refusal (HU12)"},
        {"if (m_manifest.isGame) { const AssetRootChoice anchored = AnchorAssetRoot(packHoldsAssets);", "a game anchors its asset root, its pack counting as its assets"},
        {"GameRuntime::ResolveWindowSize(m_manifest, m_options.windowWidth, m_options.windowHeight, viewWidth, viewHeight); m_driver.SetVirtualView(", "the virtual view's size"},
        {"Input::LoadDefaultBindings();", "the default bindings, before any layer binds its own"},
        {"ScriptEngine::RegisterBuiltInScripts(); const std::filesystem::path plugin = ScriptPluginPath(); if (!GameRuntime::WantsScriptPlugin(m_manifest)) GameRuntime::WarnOfAPluginNotLoaded(plugin); "
         "else if (setsUpBindings || ScriptRegistry::Get().PluginScriptCount() == 0) m_hotReload.LoadInPlace(plugin);", "the built-in scripts, then the plugin IN PLACE at the shared path (not again by a host beside one that has its scripts in the registry)"},
        {"Input::IgnoreLiveDevices(true); Input::SetWindowFocused(false);", "answer as a hidden window does: no live devices, no focus"},
        {"m_driver.PublishContext();", "the driver publishes the tracker and the scene manager"},
        {"m_registry.ctx().insert_or_assign<AnimationLibrary*>(&m_animationLibrary);", "the rigs for the animators that run on the tick (HP5)"},
        {"EntityIds::Attach(m_registry);", "the registry's ids, BEFORE the load"},
        {"AssetDatabase::Instance().Scan(\"assets\")", "the asset scan, before the first scene is read"},
        {"m_startupScene = m_options.scenePath.empty() ? m_manifest.startupScene : m_options.scenePath;", "the scene the run starts in"},
        {"LoadStartupWorld(m_registry, m_sceneManager, m_playMode, m_startupScene, m_manifest.isGame || !m_options.scenePath.empty());", "the scene load, Play and what they log"},
        {"if (!world.attempted) { throw HeadlessRefusal(", "nothing attempted is a refusal"},
        {"if (!world.loaded.ok) { throw HeadlessRefusal(", "a scene that did not load is a refusal"},
        {"if (!world.started.ok) { throw HeadlessRefusal(", "a Play that failed is a refusal"},
        {"if (!script.isEnabled) continue;", "a disabled script is skipped, as ScriptEngine skips it before the lookup (the app is silent about it)"},
        {"if (!Activation::IsActive(m_registry, entity)) continue;", "so is one on a switched-off entity, which ScriptEngine::Update skips before the lookup as well"},
        {"ScriptRegistry::Get().Find(script.scriptName) == nullptr", "a scene that names a script nobody registered is looked for AFTER the load"},
        {"m_session.SetUp(m_registry, {m_options.replayPath, m_options.recordPath}, m_startupScene)", "the recording session, last of the world's start"},
        {"m_session.Replaying() && m_session.ReplayTickCount() == 0", "a replay with no tick is a refusal"},
        {"std::filesystem::create_directories(target.parent_path(), ec);", "a recording that cannot be written is found before the first frame"},
    };
    std::string found;
    const bool inOrder = phasesInOrder(ctor, 0, std::vector<Phase>(std::begin(startup), std::end(startup)), found);
    CHECK_MSG(inOrder, "the host's constructor is in the app's order\n" + found);

    const auto countOf = [](const std::string& haystack, const std::string& needle) {
        size_t count = 0;
        for (size_t at = haystack.find(needle); at != std::string::npos; at = haystack.find(needle, at + 1)) ++count;
        return count;
    };
    CHECK_MSG(countOf(ctor, "m_driver.PublishContext(") == 1 && countOf(ctor, "LoadStartupWorld(") == 1 && countOf(ctor, "EntityIds::Attach(") == 1 && countOf(ctor, "LoadInPlace(") == 1,
              "one call each of PublishContext, LoadStartupWorld, EntityIds::Attach and LoadInPlace");
    // NOT DONE, each of them: no workers, no demo scene, no audio, no frame-clock animation, no material library, no counters, no time-travel recorder, no watcher, no watching of
    // the plugin, no ctx pointer of the renderer's or the window's. Published: the driver's two, and (HP5) the rig library the simulated animators' tick reads.
    CHECK_MSG(countOf(hostSource, "insert_or_assign") == 1 && countOf(hostSource, "insert_or_assign<AnimationLibrary*>(") == 1,
              "one thing is published beside the driver's two, and it is the rig library");
    for (const char* absent : {"JobSystem::Initialize", "initECS", "AudioEngine", "AudioSystem::Attach", "AnimationSystem", "MaterialLibrary", "SimCounts", "TimeTravelDebugger", "AssetWatcher",
                               "WatchPlugin", ".Poll(", "ReloadNow", "emplace<", "MeshRegistry", "TextureRegistry", "WindowControl", "ScreenOverlay", "SelfCheck"}) {
        CHECK_MSG(hostSource.find(absent) == std::string::npos, std::string("`") + absent + "` is not in SimulationHost.cpp: it is something a host with no window does not do");
    }

    // The destructor mirrors the app's: the layers FIRST (OnDetach still sees entities), then the registry, then the two pointers it holds to members that go below.
    // The destructor detaches through Detach() (OnDetach is game code and a destructor is noexcept, so what it throws stops there), and only then clears the registry and erases
    // the two pointers it holds; Detach is LayerStack::Clear with the registry, once.
    const std::string dtor = textBetween(hostSource, "SimulationHost::~SimulationHost() {", "SimulationHost::Detach()");
    CHECK_MSG(dtor.rfind(squeezed("SimulationHost::~SimulationHost() { try { Detach(); } catch (const std::exception& error) { "), 0) == 0 &&
                  dtor.find(squeezed("} catch (...) { ")) != std::string::npos &&
                  dtor.find(squeezed("} m_registry.clear(); m_registry.ctx().erase<ContactTracker*>(); m_registry.ctx().erase<SceneManager*>(); m_registry.ctx().erase<AnimationLibrary*>(); }")) != std::string::npos &&
                  dtor.find("m_layers.Clear") == std::string::npos,
              "the destructor detaches inside a try, then clears the registry, then erases the two pointers\n    got: " + dtor);
    const std::string detach = textBetween(hostSource, "void SimulationHost::Detach() {", "void SimulationHost::PushLayer(");
    CHECK_MSG(detach == squeezed("void SimulationHost::Detach() { if (m_detached) return; m_detached = true; m_layers.Clear(&m_registry); }") + " ",
              "Detach is LayerStack::Clear with the registry, once, the flag set BEFORE the call\n    got: " + detach);
    // PushLayer is LayerStack::Push and nothing more.
    const std::string push = textBetween(hostSource, "void SimulationHost::PushLayer(", "void SimulationHost::RunFrame(");
    CHECK_MSG(push == squeezed("void SimulationHost::PushLayer(std::unique_ptr<EngineLayer> layer) { m_layers.Push(std::move(layer), m_registry); }") + " ",
              "PushLayer is LayerStack::Push and nothing more\n    got: " + push);
    CHECK_MSG(hostSource.find(squeezed("bool SimulationHost::ReplayExhausted() const { return m_session.ReplayExhausted(Tick()); }")) != std::string::npos,
              "the host asks the session's one rule, at the clock's tick");

    // The members, in the order they die: the live-host guard first (so it is given back last, and by a constructor that threw), the tracker before the registry that holds a
    // raw pointer to it, the plugin before the registry whose scripts point into it, and the driver LAST so it is destroyed first.
    const std::string header = withoutComments(readFile("src/core/SimulationHost.hpp"));
    CHECK_MSG(!header.empty(), "src/core/SimulationHost.hpp is read");
    static const Phase members[] = {
        {"} m_live;", "the guard, first"},
        {"ContactTracker m_contactTracker;", "the tracker"},
        {"LaunchOptions m_options;", "the options"},
        {"SceneManager m_sceneManager;", "the scene manager"},
        {"HotReloadEngine m_hotReload;", "the plugin"},
        {"PlayMode m_playMode;", "Play"},
        {"GameManifest m_manifest;", "the manifest"},
        {"entt::registry m_registry;", "the registry, after the tracker and the plugin"},
        {"LayerStack m_layers;", "the layers"},
        {"TickPacer m_pacer;", "the pacer"},
        {"RecordingSession m_session;", "the recording session"},
        {"SimulationDriver m_driver{", "the driver, LAST"},
    };
    std::string memberFound;
    CHECK_MSG(phasesInOrder(header, 0, std::vector<Phase>(std::begin(members), std::end(members)), memberFound), "the members are declared in the order they must die in\n" + memberFound);
}

void testRunHeadlessRunsTheCardsLoopAndReadsItsVerdictAfterFinish() {
    // SOURCE TEXT (C6). The loop: `while (!QuitRequested()) { frames given and frame >= frames: break; no --frames and the replay has no tick for the clock's tick: break; ++frame;
    // RunFrame(step); }`, then the session's Finish, and only then what the run knew (the final compare in Finish can be what finds a divergence). The exhaustion test is at the
    // TOP: after the frame in which the recording ran out, the successor frame would draw the CURRENT pose where the recorded final checkpoint hashed the one before the last tick.
    // Every way out that is not the end of the run is 2 and has a handler of its own, in the order a refusal, an exception and anything else are told apart.
    const std::string source = withoutComments(readFile("src/core/HeadlessRun.cpp"));
    CHECK_MSG(!source.empty(), "src/core/HeadlessRun.cpp is read");
    const std::string run = textBetween(source, "int RunHeadless(const LaunchOptions& options,", "");
    CHECK_MSG(!run.empty(), "RunHeadless is found");
    static const Phase order[] = {
        {"SimulationHost host(options, manifest);", "the host is built"},
        {"if (attach) attach(host);", "the game's layers are pushed after it, before the first frame"},
        {"while (!Application::QuitRequested()) { if (framesGiven && frame >= options.maxFrames) break; if (!framesGiven && host.ReplayExhausted()) break; ++frame; host.RunFrame(step); }",
         "the card's loop, the exhaustion test at the top"},
        {"host.Finish(out)", "the session's verdict lines, first"},
        {"facts.diverged = session.Diverged();", "what the run knew is read AFTER Finish"},
        {"HeadlessVerdict(facts)", "the verdict"},
        {"host.Hash()", "the hash, after the last frame's last phase"},
        {"host.Detach();", "the layers detach inside the try, after the hash is read and before the result line (OnDetach is game code that may throw)"},
        {"FormatHeadlessLine(summary)", "the one result line"},
        {"catch (const HeadlessRefusal& refusal)", "a refusal is told apart ..."},
        {"catch (const std::exception& error)", "... from an exception ..."},
        {"catch (...)", "... from anything else"},
    };
    std::string found;
    CHECK_MSG(phasesInOrder(run, 0, std::vector<Phase>(std::begin(order), std::end(order)), found), "RunHeadless's statements are in the order the card gives\n" + found);
    size_t asked = 0;
    for (size_t at = run.find("ReplayExhausted("); at != std::string::npos; at = run.find("ReplayExhausted(", at + 1)) ++asked;
    CHECK_MSG(asked == 1, "the rule is asked once, at the top of the loop");
    CHECK_MSG(run.find("host.RunFrame(step); if") == std::string::npos && run.find("host.RunFrame(step); }") != std::string::npos,
              "and nothing is tested after the frame it ran");
    CHECK_MSG(run.find("return 2;") != std::string::npos && run.find("HeadlessExitCode(result)") != std::string::npos, "the status is 2 for a refusal or a crash, and the verdict's otherwise");
    CHECK_MSG(run.find("LaunchOptions::ReplayFailure(") != std::string::npos,
              "a diverged or stalled replay is told in ReplayFailure's own words, and that function is not extended: it has no `short`, which is HeadlessVerdict's");
}

void testASupersonicAppRefusesAHeadlessRunBeforeAnythingIsBuilt() {
    // SOURCE TEXT (C6), spelling and position and not meaning. The app's constructor refuses `--headless` (a program that constructs a SupersonicApp has built a
    // window) by THROWING, and the throw is the FIRST STATEMENT OF ITS BODY: before the log line, before the manifest, before the workers. A throw after
    // JobSystem::Initialize() is the hang tools/verify-failed-start.sh was written for, and one after the log line is a start that says it is initializing and
    // then dies on an option it was never going to run. The sentence is LaunchOptions::AppRefusal's, held by test_launchoptions; here is where it is called.
    const std::string source = readFile("src/core/SupersonicApp.cpp");
    CHECK_MSG(!source.empty(), "src/core/SupersonicApp.cpp is read");
    if (source.empty()) return;
    const size_t begin = source.find("SupersonicApp::SupersonicApp(");
    const size_t end = source.find("\nvoid SupersonicApp::PushLayer(", begin == std::string::npos ? 0 : begin);
    CHECK_MSG(begin != std::string::npos && end != std::string::npos, "the constructor is found");
    if (begin == std::string::npos || end == std::string::npos) return;
    const std::string ctor = withoutComments(source.substr(begin, end - begin));
    const std::string head = squeezed(
        "SupersonicApp::SupersonicApp(const LaunchOptions& options, const GameManifest* manifest) : m_options(options) { "
        "if (const std::string refusal = LaunchOptions::AppRefusal(options); !refusal.empty()) throw std::runtime_error(refusal); ");
    CHECK_MSG(ctor.compare(0, head.size(), head) == 0,
              "the body's first statement throws what AppRefusal says, and nothing comes before it\n    constructor begins: " + ctor.substr(0, 400));
    const auto after = [&](const char* needle) { return ctor.find(needle, head.size()); };
    CHECK_MSG(after("SUPERSONIC_LOG_INFO(\"SupersonicApp\") << \"Initializing Engine Subsystems...\"") != std::string::npos &&
                  after("JobSystem::Initialize();") != std::string::npos &&
                  after("SUPERSONIC_LOG_INFO(\"SupersonicApp\") << \"Initializing Engine Subsystems...\"") < after("JobSystem::Initialize();"),
              "the log line and the workers' start both come after it");
    size_t calls = 0;
    for (size_t at = ctor.find("AppRefusal("); at != std::string::npos; at = ctor.find("AppRefusal(", at + 1)) ++calls;
    CHECK_MSG(calls == 1, "and it is asked once");
    CHECK_MSG(source.find("#include <stdexcept>") != std::string::npos, "std::runtime_error is included by the file that throws it");
}

void testTheEndOfAReplayHasOneSiteAndTheSessionsStepAsksIt() {
    // SOURCE TEXT (C6). `RecordingSession::ReplayExhausted` is THE rule: a tick at or past the recording's end has no recorded tick. Step asks it, and so does the
    // loop of RunHeadless (its own case, below); a second copy of the comparison would be the thing S19's scene lines and S26's input source edit without knowing, and
    // no behaviour tells a copy from the function when both say the same today.
    const std::string session = withoutComments(readFile("src/core/RecordingSession.cpp"));
    CHECK_MSG(!session.empty(), "src/core/RecordingSession.cpp is read");
    const auto countOf = [](const std::string& haystack, const std::string& needle) {
        size_t count = 0;
        for (size_t at = haystack.find(needle); at != std::string::npos; at = haystack.find(needle, at + 1)) ++count;
        return count;
    };
    CHECK_MSG(session.find(squeezed("bool RecordingSession::ReplayExhausted(uint64_t tick) const { return m_replay != nullptr && tick >= m_replay->ticks.size(); }")) !=
                  std::string::npos,
              "the rule is one comparison, in one function");
    CHECK_MSG(countOf(session, "m_replay->ticks.size()") == 3, "and the file reads the recording's tick count three times: the rule, and the two lines of the verdict that print it");
    const size_t step = session.find("bool RecordingSession::Step(");
    const size_t finish = session.find("bool RecordingSession::Finish(");
    CHECK_MSG(step != std::string::npos && finish != std::string::npos && step < finish, "Step is found");
    if (step == std::string::npos || finish == std::string::npos || step > finish) return;
    const std::string stepText = session.substr(step, finish - step);
    CHECK_MSG(stepText.find(squeezed("if (m_replay) { if (ReplayExhausted(tick)) return false;")) != std::string::npos,
              "Step's replay branch opens by asking it, and refusing the tick");
    CHECK_MSG(stepText.find(">= m_replay->ticks.size()") == std::string::npos, "and Step has no comparison of its own");
    CHECK_MSG(countOf(session, ">= m_replay->ticks.size()") == 1, "the comparison is in the file exactly once");
}

void testATickIsFedInOnePlaceAndTheSessionAsksItsProviderOnceAfterTheHashHalf() {
    // SOURCE TEXT (S26, step 1), spelling and position and not meaning. `RecordingSession::Step` used to hand a tick its input in two branches, one for a replay (the four
    // `BeginReplayed*` calls) and one for a recording (the capture); S26 moved them into providers (core/TickInputProvider.cpp) so that a fourth source of input, the network's,
    // is a class and not a third branch. What no behaviour tells apart from a copy is a SECOND feeding of a tick: a site that fed a tick by hand would be handed the same ticks
    // today and drift the day the feed changes. So the feed has ONE function, called from the replaying provider and the queue and from nowhere else in src/, the session no longer
    // names any of the calls, and Step ends by asking its provider, after the hash half and after nothing.
    const std::string session = withoutComments(readFile("src/core/RecordingSession.cpp"));
    const std::string provider = withoutComments(readFile("src/core/TickInputProvider.cpp"));
    CHECK_MSG(!session.empty() && !provider.empty(), "RecordingSession.cpp and TickInputProvider.cpp are read");
    const auto countOf = [](const std::string& haystack, const std::string& needle) {
        size_t count = 0;
        for (size_t at = haystack.find(needle); at != std::string::npos; at = haystack.find(needle, at + 1)) ++count;
        return count;
    };
    for (const char* moved : {"BeginReplayedTick", "CaptureTickInput", "CaptureViewportInto", "ClicksThisTick", "ValuesThisTick", "BeginReplayedTickViewport"}) {
        CHECK_MSG(session.find(moved) == std::string::npos, std::string("RecordingSession.cpp no longer names `") + moved + "`: it is a provider's");
    }
    // The feed: one function, the four calls in the order a replayed tick has always been fed in.
    const std::string feed = textBetween(provider, "void FeedTick(entt::registry& registry, const Input::TickInput& input) {", "bool LiveInputProvider::BeginTick(");
    static const Phase feedOrder[] = {
        {"Input::BeginReplayedTick(input);", "the actions and axes"},
        {"UIInput::BeginReplayedTickClicks(registry, input.clicked);", "the clicks"},
        {"UIInput::BeginReplayedTickValues(registry, input.uiValues);", "the toggles' and sliders' values and edges"},
        {"BeginReplayedTickViewport(registry, input);", "the rectangle the picture was in"},
    };
    std::string found;
    CHECK_MSG(!feed.empty() && phasesInOrder(feed, 0, std::vector<Phase>(std::begin(feedOrder), std::end(feedOrder)), found), "FeedTick feeds in the replay's order\n" + found);
    CHECK_MSG(countOf(provider, "Input::BeginReplayedTick(") == 1, "the feed of the actions is written once in the provider file");
    CHECK_MSG(countOf(provider, "FeedTick(registry,") == 2, "and FeedTick is called by the replaying provider and the queue, and by no one else in the file");
    // No other file in src/ feeds a tick: Input's own definition and the provider's file are the two that name the call.
    size_t other = 0;
    std::string offender;
    for (const auto& entry : fs::recursive_directory_iterator("src")) {
        if (!entry.is_regular_file()) continue;
        const std::string ext = entry.path().extension().string();
        if (ext != ".cpp" && ext != ".hpp") continue;
        const std::string name = entry.path().filename().string();
        if (name == "Input.cpp" || name == "Input.hpp" || name == "TickInputProvider.cpp") continue;
        const std::string text = withoutComments(readFile(entry.path().string()));
        if (text.find("Input::BeginReplayedTick(") != std::string::npos || text.find("UIInput::BeginReplayedTickClicks(") != std::string::npos) {
            ++other;
            offender = entry.path().string();
        }
    }
    CHECK_MSG(other == 0, "no other file of src/ feeds a tick by hand: " + offender);
    // Step: the hash half, then the provider, last.
    const size_t step = session.find("bool RecordingSession::Step(");
    const size_t setIn = session.find("bool RecordingSession::SetInputProvider(");
    CHECK_MSG(step != std::string::npos && setIn != std::string::npos && step < setIn, "Step and SetInputProvider are found");
    if (step == std::string::npos || setIn == std::string::npos || step > setIn) return;
    const std::string stepText = session.substr(step, setIn - step);
    CHECK_MSG(countOf(stepText, "m_input->BeginTick(registry, tick)") == 1, "Step asks its provider once");
    const std::string lastStatement = squeezed("return m_input->BeginTick(registry, tick); }");
    std::string trimmed = stepText;
    while (!trimmed.empty() && trimmed.back() == ' ') trimmed.pop_back();
    CHECK_MSG(trimmed.size() >= lastStatement.size() && trimmed.compare(trimmed.size() - lastStatement.size(), lastStatement.size(), lastStatement) == 0, "and as its last statement");
    CHECK_MSG(stepText.find("StateHash::Compute(registry)") < stepText.find("m_input->BeginTick"), "after the checkpoints it takes and compares");
    CHECK_MSG(stepText.find("CaptureRunSeed(registry)") < stepText.find("m_input->BeginTick"), "and after the run seed");
    // And the tick step is the one statement it was (ARCHITECTURE.md 8f): the session is still asked once per tick, in `input-phase`.
    const std::string driver = withoutComments(readFile("src/core/SimulationDriver.cpp"));
    CHECK_MSG(countOf(driver, "if (!m_p.recording.Step(m_p.registry, clock.runTick)) break;") == 1, "the driver asks the session once per tick, as it always did");
}
} // namespace

// =============================================================================================================================
// THE HEADLESS HOST (C6): SimulationHost, RunHeadless and what they refuse
// =============================================================================================================================
//
// These run the host IN PROCESS, from the repository root, with no window, no device and no audio (this suite links none): RunHeadless is called as
// SupersonicHeadless calls it, with the two streams it writes to read back. They are driver-only cases (the floor counts their checks). The process is
// the host's global state, so each case begins at `restInput()` (the quit latch clear, the devices at rest) and ends there, and the host's own
// constructor resets none of it: that is the contract (core/SimulationHost.hpp), and the case that runs a world twice depends on it.
//
// What runs the REAL binary instead is tools/verify-replay.sh --headless (the four pins and both corrupted-checkpoint controls through
// SupersonicHeadless) and the exit-code table of the stage's evidence; a case that needs the script plugin runs when one sits beside this test
// binary (the build copies it there for the trace host) and says NOT CHECKED when it does not, which is a leg not run and never a pass.

namespace {

// The process as every case of this section begins and ends it: the devices at rest AND live again. The host's constructor ignores the live devices and unfocuses the
// window (as a hidden window does), and restInput() does not undo the first, so a case that left it set would hand the next suite case a world whose pointer is away.
void restHeadlessProcess() {
    Input::IgnoreLiveDevices(false);
    restInput();
}

// A manifest that is not a game and names nothing: the host then reads no game.manifest from beside the test, and --scene is what starts the world.
GameManifest editorManifest() { return GameManifest{}; }

LaunchOptions headlessOptions(const std::string& scene, int frames, float step = 1.0f / 60.0f) {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = scene;
    options.maxFrames = frames;
    options.fixedDelta = step;
    return options;
}

struct HeadlessOutcome {
    int code{-1};
    std::string out;
    std::string err;
};

// RunHeadless as a program calls it, the two streams captured. The process-global state it touches is given back at rest: the host's constructor
// ignores the live devices and unfocuses the window, and a run that ended by the quit latch left it set.
HeadlessOutcome runHeadlessCapturing(const LaunchOptions& options, const HeadlessAttach& attach = {}, const GameManifest* declared = nullptr) {
    restHeadlessProcess();
    std::ostringstream out;
    std::ostringstream err;
    const GameManifest manifest = editorManifest();
    HeadlessOutcome outcome;
    outcome.code = RunHeadless(options, declared != nullptr ? declared : &manifest, attach, HeadlessStreams{&out, &err});
    outcome.out = out.str();
    outcome.err = err.str();
    Input::IgnoreLiveDevices(false);
    restHeadlessProcess();
    return outcome;
}

// The value of `key=` in the `[Headless]` line of an output, or empty when there is no such line.
std::string headlessField(const std::string& text, const std::string& key) {
    const size_t line = text.find("[Headless] scene=");
    if (line == std::string::npos) return {};
    const size_t at = text.find(" " + key + "=", line);
    if (at == std::string::npos) return {};
    const size_t from = at + key.size() + 2;
    const size_t to = text.find_first_of(" \n", from);
    return text.substr(from, to == std::string::npos ? std::string::npos : to - from);
}

// `tick:hash,tick:hash,...` of the checkpoints a recording file holds, in file order: the form every pin in tools/check.sh is written in.
std::string checkpointsOfFile(const fs::path& path) {
    std::istringstream lines(readTextFile(path));
    std::string line;
    std::string out;
    while (std::getline(lines, line)) {
        if (line.rfind("checkpoint ", 0) != 0) continue;
        std::istringstream words(line);
        std::string word;
        std::string tick;
        std::string hash;
        words >> word >> tick >> hash;
        if (!out.empty()) out += ",";
        out += tick + ":" + hash;
    }
    return out;
}

// A copy of a recording with the checkpoint lines at `ticks` rewritten to a hash that is nobody's.
fs::path corruptedCopy(const fs::path& recording, const std::vector<std::string>& ticks, const std::string& name) {
    std::istringstream lines(readTextFile(recording));
    std::ostringstream out;
    std::string line;
    while (std::getline(lines, line)) {
        bool rewrite = false;
        for (const std::string& tick : ticks) rewrite = rewrite || line.rfind("checkpoint " + tick + " ", 0) == 0;
        out << (rewrite ? "checkpoint " + line.substr(11, line.find(' ', 11) - 11) + " deadbeefdeadbeef" : line) << '\n';
    }
    const fs::path target = scratchDirectory() / name;
    std::ofstream(target, std::ios::binary | std::ios::trunc) << out.str();
    return target;
}

bool pluginBesideTheTest() {
    std::error_code ec;
    return fs::exists(ScriptPluginPath(), ec);
}

// How many of the cases that need the script plugin actually ran their legs in this process. How many checks they make depends on the tree (a leg not run is one
// `NOT CHECKED` line and no checks of its own), so they are NOT in the exact driver-only count; testThePluginCasesRanWhereAPluginIsBesideTheTest holds that each ran where
// it could, and that the list still names both.
int g_pluginCasesRun = 0;
constexpr int kPluginCases = 5;

constexpr const char* kMainScenePin = "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0";

// Records `scene` headless for `frames` frames at `step`, to a file named `tag` in the scratch folder, and returns it (empty on a failure the case reports).
fs::path recordHeadless(const std::string& scene, int frames, const std::string& tag, float step = 1.0f / 60.0f, const HeadlessAttach& attach = {},
                        HeadlessOutcome* outcome = nullptr) {
    const fs::path file = scratchDirectory() / (tag + ".replay");
    std::error_code ec;
    fs::remove(file, ec);
    LaunchOptions options = headlessOptions(scene, frames, step);
    options.recordPath = file.string();
    const HeadlessOutcome ran = runHeadlessCapturing(options, attach);
    if (outcome != nullptr) *outcome = ran;
    CHECK_MSG(ran.code == 0, tag + ": a headless recording exits 0\n    stdout: " + ran.out + "\n    stderr: " + ran.err);
    return ran.code == 0 ? file : fs::path{};
}

HeadlessOutcome replayHeadless(const std::string& scene, const fs::path& recording, int frames, float step = 1.0f / 60.0f, const HeadlessAttach& attach = {}) {
    LaunchOptions options = headlessOptions(scene, frames, step);
    options.replayPath = recording.string();
    return runHeadlessCapturing(options, attach);
}

void testHeadlessReproducesMainSceneCheckpoints() {
    // THE H6 GO / NO-GO AS A UNIT CASE. The four checkpoints the pinned replay of MainScene has had since the unmodified app first recorded them, as a PACKAGED game
    // and in editor mode, are what a run with no window, no device and no audio records: 180 frames, `--record`. A headless run that does not reproduce
    // them is a finding about the host (or about what the pins were recorded by), never a value to move.
    restHeadlessProcess();
    HeadlessOutcome run;
    const fs::path file = recordHeadless(kMainScene, 180, "headless_mainscene", 1.0f / 60.0f, {}, &run);
    if (file.empty()) return;
    CHECK_MSG(checkpointsOfFile(file) == kMainScenePin, "the recording holds the pinned checkpoints\n    got: " + checkpointsOfFile(file));
    CHECK_MSG(headlessField(run.out, "result") == "ok" && headlessField(run.out, "frames") == "180" && headlessField(run.out, "ticks") == "180" &&
                  headlessField(run.out, "recorded") == "180",
              "and the result line says what ran: " + run.out);
    CHECK_MSG(headlessField(run.out, "hash") == "146038be260a03e0", "its hash is the last checkpoint's, which the file holds as the final one: " + run.out);
    CHECK_MSG(headlessField(run.out, "scene") == kMainScene && headlessField(run.out, "step") == "0.0166666675", "with the scene and the step it used: " + run.out);
    CHECK_MSG(run.err.empty(), "and nothing on stderr: " + run.err);

    // Replayed headless, at the same frame count, it reproduces.
    const HeadlessOutcome replay = replayHeadless(kMainScene, file, 180);
    CHECK_MSG(replay.code == 0, "the replay exits 0\n    stdout: " + replay.out + "\n    stderr: " + replay.err);
    CHECK_MSG(replay.out.find("Replay reproduced 180 of 180 recorded tick(s) across 4 checkpoint(s).") != std::string::npos,
              "in the words verify-replay.sh greps: " + replay.out);
    CHECK_MSG(headlessField(replay.out, "result") == "ok" && headlessField(replay.out, "hash") == "146038be260a03e0", "with the same final hash: " + replay.out);
    // The session's lines come first, then the one result line, and there is one of them.
    CHECK_MSG(replay.out.find("Replay reproduced") < replay.out.find("[Headless] scene="), "the session's verdict, then the result line");
    CHECK_MSG(replay.out.find("[Headless]", replay.out.find("[Headless]") + 1) == std::string::npos, "and one result line");
    restHeadlessProcess();
}

void testHeadlessReproducesThePinsOfTheScenesThatNeedThePlugin() {
    // TimeStutter, RandomWalk and SignalDemo run the sample plugin's scripts (a hit-stop, a draw from a stream, an event queue), so they need GameScripts beside this
    // test (the build copies it there for the trace host). Without it the case says NOT CHECKED: a leg not run, and never a pass.
    if (!pluginBesideTheTest()) {
        ::test::notChecked("the script plugin is not beside this test binary, so TimeStutter, RandomWalk and SignalDemo were not run headless in process (tools/verify-replay.sh --headless runs them through the real SupersonicHeadless)");
        return;
    }
    ++g_pluginCasesRun;
    struct Pin {
        const char* scene;
        const char* tag;
        const char* checkpoints;
        const char* ticks;
    };
    static const Pin pins[] = {
        {"assets/scenes/TimeStutter.scene", "headless_timestutter", "0:6b1ecbde79b924fa,60:2b227727a80e7ed2,105:ca98dbe68e95102f", "105"},
        {"assets/scenes/RandomWalk.scene", "headless_randomwalk", "0:f465c7a6937e3500,60:90f318ef7d4b0dbe,120:9aeeb8985b0e3984,180:aaa6b04ec8e48823", "180"},
        {"assets/scenes/SignalDemo.scene", "headless_signaldemo", "0:6cc46ebd12855acd,60:5ea63bf26c504a49,120:bfefa06d65932525,180:92bb440d1eb04573", "180"},
    };
    for (const Pin& pin : pins) {
        HeadlessOutcome run;
        const fs::path file = recordHeadless(pin.scene, 180, pin.tag, 1.0f / 60.0f, {}, &run);
        if (file.empty()) continue;
        CHECK_MSG(checkpointsOfFile(file) == pin.checkpoints, std::string(pin.scene) + ": the recording holds the pinned checkpoints\n    got: " + checkpointsOfFile(file));
        CHECK_MSG(headlessField(run.out, "ticks") == pin.ticks && headlessField(run.out, "result") == "ok", std::string(pin.scene) + ": " + run.out);
        const HeadlessOutcome replay = replayHeadless(pin.scene, file, 180);
        CHECK_MSG(replay.code == 0 && replay.out.find(std::string("Replay reproduced ") + pin.ticks + " of " + pin.ticks) != std::string::npos,
                  std::string(pin.scene) + ": replays headless\n    stdout: " + replay.out + "\n    stderr: " + replay.err);
    }
    restHeadlessProcess();
}

void testHeadlessCatchesACorruptedCheckpoint() {
    // THE IN-PROCESS NEGATIVE CONTROL of the case above (and of tools/verify-replay.sh's two): a replay that holds a checkpoint nobody's world has must FAIL, at that
    // tick, and exit 1, or "reproduced" proves nothing. The last checkpoint is compared by the session's Finish and the middle ones by the loop's own compare.
    restHeadlessProcess();
    const fs::path file = recordHeadless(kMainScene, 180, "headless_corrupt_source");
    if (file.empty()) return;
    const HeadlessOutcome last = replayHeadless(kMainScene, corruptedCopy(file, {"180"}, "headless_corrupt_last.replay"), 180);
    CHECK_MSG(last.code == 1, "a corrupted LAST checkpoint exits 1\n    stdout: " + last.out + "\n    stderr: " + last.err);
    CHECK_MSG(last.out.find("Replay diverged at tick 180") != std::string::npos && headlessField(last.out, "result") == "diverged",
              "and names tick 180 and `diverged`: " + last.out);
    CHECK_MSG(last.err.find("[Headless] The replay did not reproduce") != std::string::npos, "with the reason on stderr (ReplayFailure's own words): " + last.err);

    const HeadlessOutcome mid = replayHeadless(kMainScene, corruptedCopy(file, {"60", "120"}, "headless_corrupt_mid.replay"), 180);
    CHECK_MSG(mid.code == 1, "corrupted checkpoints at 60 and 120 exit 1\n    stdout: " + mid.out);
    CHECK_MSG(mid.out.find("Replay diverged at tick 60") != std::string::npos && mid.out.find("Replay diverged at tick 120") == std::string::npos,
              "the FIRST divergence is the one kept: " + mid.out);
    CHECK_MSG(headlessField(mid.out, "ticks") == "180", "and the run went on to the end: " + mid.out);

    // A faithful replay of the same file is the control that this is the corruption's doing.
    const HeadlessOutcome good = replayHeadless(kMainScene, file, 180);
    CHECK_MSG(good.code == 0 && headlessField(good.out, "result") == "ok", "the unmodified file exits 0: " + good.out);
    restHeadlessProcess();
}

void testHeadlessStopsAtTheTopOfTheLoopWhenTheReplayEnds() {
    // With no --frames the RECORDING ends the run, and the test is at the TOP of the frame: the run stops at frame 180 and not 181, with the world as the recording's last
    // tick left it. A frame run after the last recorded tick would restore the interpolation's previous pose, abandon the tick and draw the CURRENT pose where the
    // recorded final checkpoint hashed the pose before the last tick: a false divergence on any world with an InterpolatedTransformComponent.
    restHeadlessProcess();
    const fs::path plain = recordHeadless(kMainScene, 180, "headless_top_plain");
    if (plain.empty()) return;
    const HeadlessOutcome ended = replayHeadless(kMainScene, plain, 0);
    CHECK_MSG(ended.code == 0 && headlessField(ended.out, "frames") == "180" && headlessField(ended.out, "ticks") == "180",
              "no --frames: 180 frames, not 181: " + ended.out + ended.err);
    CHECK_MSG(headlessField(ended.out, "hash") == "146038be260a03e0" && headlessField(ended.out, "result") == "ok", "with the recorded final hash: " + ended.out);

    // THE INTERPOLATED WORLD, which MainScene is not: every entity carries the runtime-only component, as corpus lines K11a and K11b add it, and the final checkpoint
    // hashes the DRAWN pose (H3). Recorded headless at one tick a frame (K11b: tick 120's hash is dc4a67859e950593, the value the windowed app recorded) ...
    const HeadlessAttach interpolate = [](SimulationHost& host) { host.PushLayer(std::make_unique<Trace::InterpolateExtra>("*")); };
    HeadlessOutcome recorded;
    const fs::path file = recordHeadless(kMainScene, 120, "headless_top_interp", 1.0f / 60.0f, interpolate, &recorded);
    if (file.empty()) return;
    CHECK_MSG(checkpointsOfFile(file) == "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:dc4a67859e950593",
              "the headless recording of the interpolated world holds the checkpoints the windowed app recorded (K11b)\n    got: " + checkpointsOfFile(file));
    // ... replays headless with no --frames, stopping at the top of the loop, with the drawn pose's hash.
    const HeadlessOutcome top = replayHeadless(kMainScene, file, 0, 1.0f / 60.0f, interpolate);
    CHECK_MSG(top.code == 0 && headlessField(top.out, "frames") == "120" && headlessField(top.out, "hash") == "dc4a67859e950593",
              "an interpolated replay with no --frames ends at frame 120 and reproduces: " + top.out + top.err);
    // The same, at a step of 0.04 (K11a): two or three ticks a frame, alpha not 0, and the replay still ends where the recording does.
    HeadlessOutcome slowRecorded;
    const fs::path slow = recordHeadless(kMainScene, 120, "headless_top_interp_slow", 0.04f, interpolate, &slowRecorded);
    if (!slow.empty()) {
        CHECK_MSG(checkpointsOfFile(slow) ==
                      "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0,240:a325a94796efdb26,287:5ad917664ecb9e2a",
                  "at 0.04 the headless recording holds the pin of K11a\n    got: " + checkpointsOfFile(slow));
        const HeadlessOutcome slowReplay = replayHeadless(kMainScene, slow, 0, 0.04f, interpolate);
        CHECK_MSG(slowReplay.code == 0 && headlessField(slowReplay.out, "frames") == "120" && headlessField(slowReplay.out, "ticks") == "287",
                  "and replays to its end: " + slowReplay.out + slowReplay.err);
    }

    // H7, PINNED AND NOT REPAIRED: the same interpolated recording replayed at `--frames 240` runs past its end, as the windowed app does (K16), and the extra frames'
    // BeginTick restores the authoritative pose, so the drawn one at alpha 1 is not the one the recording's last Apply drew: it diverges at the final checkpoint.
    const HeadlessOutcome past = replayHeadless(kMainScene, file, 240, 1.0f / 60.0f, interpolate);
    CHECK_MSG(past.code == 1 && past.out.find("Replay diverged at tick 120") != std::string::npos && headlessField(past.out, "result") == "diverged",
              "H7: a replay of an interpolated recording run past its end diverges at its final checkpoint, as the windowed app's does (a finding, not an endorsement): " +
                  past.out + past.err);
    CHECK_MSG(headlessField(past.out, "frames") == "240", "having run the 240 frames it was asked for: " + past.out);
    restHeadlessProcess();
}

void testAReplayCutShortByFramesIsAPrefixThatPassesAndSaysWhatItDidNotRun() {
    restHeadlessProcess();
    const fs::path file = recordHeadless(kMainScene, 180, "headless_prefix");
    if (file.empty()) return;
    const HeadlessOutcome prefix = replayHeadless(kMainScene, file, 100);
    CHECK_MSG(prefix.code == 0 && headlessField(prefix.out, "result") == "ok" && headlessField(prefix.out, "frames") == "100" && headlessField(prefix.out, "ticks") == "100",
              "a prefix of a recording is the windowed rule, exit 0: " + prefix.out);
    CHECK_MSG(prefix.out.find("Replay reproduced 100 of 180 recorded tick(s)") != std::string::npos, "in the windowed app's words: " + prefix.out);
    CHECK_MSG(prefix.err.find("[Headless] note: --frames 100 ended the replay at tick 100 of 180") != std::string::npos &&
                  prefix.err.find("100 to 179") != std::string::npos,
              "and stderr says which ticks it did not run: " + prefix.err);
    // The whole replay says nothing of the kind.
    const HeadlessOutcome whole = replayHeadless(kMainScene, file, 180);
    CHECK_MSG(whole.err.empty(), "a replay that ran all its ticks has no note: " + whole.err);
    restHeadlessProcess();
}

// =============================================================================================================================
// S19, STEP 2: A RUN THAT LOADS A SCENE, recorded and replayed through the real driver, with no window
// =============================================================================================================================
//
// The two-scene run: MainScene for the first 40 ticks, then a layer's request (Trace::LoadExtra, the frozen layer the corpus uses, which asks when the clock reads
// its tick) opens tests/smoke/driver_parented.scene at the end of that frame, so the load is applied at RUN tick 40 and the scene's own clock starts again at 0. The
// recording is indexed, checkpointed and ended by the run's tick (SimulationClock::runTick), and carries one `load` line.
const HeadlessAttach crossingLoader(uint64_t atSceneTick) {
    return [atSceneTick](SimulationHost& host) { host.PushLayer(std::make_unique<Trace::LoadExtra>(atSceneTick, kParented)); };
}

// The checkpoints this run records, RECORDED by this item (S19 step 2) and not predicted: no value of an earlier build, since no earlier build wrote a recording that crossed a
// load that a later one reads. Tick 0 is MainScene's own pin; 60 and 100 are the new scene's, at the RUN's ticks. The value at 100 is the run's final hash.
constexpr const char* kCrossingPin = "0:4b4f6070b2b09b25,60:94568de850e94d2c,100:f2badbc0f2afe701";

void testARunThatLoadsASceneIsRecordedAndReplayedByTheRunsTick() {
    restHeadlessProcess();
    HeadlessOutcome run;
    const fs::path file = recordHeadless(kMainScene, 100, "headless_crossing", 1.0f / 60.0f, crossingLoader(40), &run);
    if (file.empty()) return;
    const std::string text = readTextFile(file);
    CHECK_MSG(text.rfind("SUPERSONICREPLAY 3\n", 0) == 0 && text.find(std::string("\nload 40 replace ") + kParented + "\n") != std::string::npos,
              "the recording is version 3 and holds the one load, at the run's tick 40, with the scene it opened:\n" + text.substr(0, 400));
    CHECK_MSG(headlessField(run.out, "frames") == "100" && headlessField(run.out, "ticks") == "100" && headlessField(run.out, "recorded") == "100" &&
                  headlessField(run.out, "result") == "ok",
              "the result line counts the RUN's ticks (100), not the new scene's (60): " + run.out);
    CHECK_MSG(checkpointsOfFile(file) == kCrossingPin, "the checkpoints are at the run's ticks 0, 60 and 100 (the final one used to be at the scene's tick, 60: found)\n    got: " + checkpointsOfFile(file));
    const std::string finalHash = headlessField(run.out, "hash");
    CHECK_MSG(!finalHash.empty() && checkpointsOfFile(file).size() >= finalHash.size() &&
                  checkpointsOfFile(file).compare(checkpointsOfFile(file).size() - finalHash.size(), finalHash.size(), finalHash) == 0,
              "and the last of them is the hash the run ended on: " + finalHash);

    // THE REPLAY reproduces it, through the same layer, and says it reached the run's tick 100.
    const HeadlessOutcome replay = replayHeadless(kMainScene, file, 0, 1.0f / 60.0f, crossingLoader(40));
    CHECK_MSG(replay.code == 0 && headlessField(replay.out, "result") == "ok" && headlessField(replay.out, "ticks") == "100" && headlessField(replay.out, "frames") == "100" &&
                  headlessField(replay.out, "hash") == finalHash,
              "a replay with no --frames ends where the recording does, at run tick 100, on the same hash: " + replay.out + replay.err);
    CHECK_MSG(replay.out.find("Replay reproduced 100 of 100 recorded tick(s) across 3 checkpoint(s)") != std::string::npos, "in the windowed app's words: " + replay.out);

    // THE CONTROLS THAT MATTER: a checkpoint after the load, corrupted, is caught at its tick, and so are the final one and the first.
    const HeadlessOutcome mid = replayHeadless(kMainScene, corruptedCopy(file, {"60"}, "headless_crossing_mid.replay"), 100, 1.0f / 60.0f, crossingLoader(40));
    CHECK_MSG(mid.code == 1 && mid.out.find("Replay diverged at tick 60: expected ") != std::string::npos && headlessField(mid.out, "result") == "diverged",
              "a corrupted checkpoint after the load fails at tick 60 (the first tick of the interval that is the run's, not the scene's): " + mid.out);
    const HeadlessOutcome last = replayHeadless(kMainScene, corruptedCopy(file, {"100"}, "headless_crossing_last.replay"), 100, 1.0f / 60.0f, crossingLoader(40));
    CHECK_MSG(last.code == 1 && last.out.find("Replay diverged at tick 100: expected ") != std::string::npos, "the final checkpoint's, at 100: " + last.out);
    const HeadlessOutcome first = replayHeadless(kMainScene, corruptedCopy(file, {"0"}, "headless_crossing_first.replay"), 100, 1.0f / 60.0f, crossingLoader(40));
    CHECK_MSG(first.code == 1 && first.out.find("Replay diverged at tick 0: expected ") != std::string::npos, "and the first's, before the load: " + first.out);

    // A PREFIX that ends before the load reproduces (the run did not get there), and one that ends after it does too.
    const HeadlessOutcome before = replayHeadless(kMainScene, file, 30, 1.0f / 60.0f, crossingLoader(40));
    CHECK_MSG(before.code == 0 && headlessField(before.out, "result") == "ok" && headlessField(before.out, "ticks") == "30",
              "a --frames prefix that ends before the load is a prefix, not a missed load: " + before.out + before.err);
    const HeadlessOutcome after = replayHeadless(kMainScene, file, 70, 1.0f / 60.0f, crossingLoader(40));
    CHECK_MSG(after.code == 0 && headlessField(after.out, "result") == "ok" && headlessField(after.out, "ticks") == "70", "and one that ends after it: " + after.out + after.err);

    // THE LOAD IS PART OF WHAT IS REPLAYED. A world that never makes it diverges at the tick it was due (40), in words and with no pair of hashes, and the exit status is 1; one that makes it
    // on another tick diverges at the tick it happened; and a recording that never loaded replayed by a world that does diverges at the load too.
    const HeadlessOutcome never = replayHeadless(kMainScene, file, 100);
    CHECK_MSG(never.code == 1 && never.out.find(std::string("Replay diverged at tick 40: the recording lists a Replace of ") + kParented + " at tick 40 and the run made none by then") != std::string::npos &&
                  never.out.find("expected") == std::string::npos && headlessField(never.out, "result") == "diverged",
              "a replay in a world that never loads: " + never.out + never.err);
    const HeadlessOutcome early = replayHeadless(kMainScene, file, 100, 1.0f / 60.0f, crossingLoader(30));
    CHECK_MSG(early.code == 1 && early.out.find("Replay diverged at tick 30: the run loaded a Replace of ") != std::string::npos, "a load ten ticks early is a divergence at tick 30: " + early.out + early.err);
    const fs::path flat = recordHeadless(kMainScene, 100, "headless_crossing_flat");
    if (!flat.empty()) {
        CHECK_MSG(readTextFile(flat).rfind("SUPERSONICREPLAY 2\n", 0) == 0 && checkpointsOfFile(flat).rfind("0:4b4f6070b2b09b25,60:d6a63d7ced40b341,100:", 0) == 0,
                  "the same run that loads nothing is the version 2 file it always was, with MainScene's own checkpoints: " + checkpointsOfFile(flat));
        const HeadlessOutcome unlisted = replayHeadless(kMainScene, flat, 100, 1.0f / 60.0f, crossingLoader(40));
        CHECK_MSG(unlisted.code == 1 && unlisted.out.find("Replay diverged at tick 40: the run loaded a Replace of ") != std::string::npos &&
                      unlisted.out.find("the recording lists no more loads") != std::string::npos,
                  "and a recording that lists no load, replayed by a world that makes one, diverges at the load: " + unlisted.out + unlisted.err);
    }
    restHeadlessProcess();
}

// =============================================================================================================================
// X4, STEP 1: A RUN THAT OPENS A SCENE BESIDE ITS OWN AND CLOSES IT AGAIN, recorded and replayed through the real driver, with no window
// =============================================================================================================================
//
// A layer of this suite's own (Trace::LoadExtra is frozen and asks only for a primary load): when the clock reads `loadAt` it asks the scene manager for a small scene of its own (below) as
// scene 1, and when it reads `unloadAt` for scene 1 to go. The driver applies each at the end of the frame the request was made in, as it does a Replace, so the recording carries
// `load 40 additive 1 <path>` and `unload 70 1` and the checkpoint at 60 is taken with the scene's entities in the world.
class AdditiveExtra final : public EngineLayer {
public:
    AdditiveExtra(std::string path, uint64_t loadAt, uint64_t unloadAt) : m_path(std::move(path)), m_loadAt(loadAt), m_unloadAt(unloadAt) {}
    const char* Name() const override { return "AdditiveExtra"; }

    void OnFixedUpdate(entt::registry& registry, float) override {
        const auto* clock = registry.ctx().find<SimulationClock>();
        const auto* manager = registry.ctx().find<SceneManager*>();
        if (clock == nullptr || manager == nullptr || *manager == nullptr) return;
        if (!m_loaded && clock->tick >= m_loadAt) {
            (*manager)->RequestAdditive(m_path, 1);
            m_loaded = true;
        }
        if (m_loaded && !m_unloaded && m_unloadAt != 0 && clock->tick >= m_unloadAt) {
            (*manager)->RequestUnload(1);
            m_unloaded = true;
        }
    }

private:
    std::string m_path;
    uint64_t m_loadAt;
    uint64_t m_unloadAt;
    bool m_loaded{false};
    bool m_unloaded{false};
};

// A scene to open beside MainScene: a static floor and a ball that falls onto it, no parent anywhere, so what it does does not depend on how the frames are cut (a PARENTED collider does,
// by the cache physics reads: H1 of the card HU17, and why this is not tests/smoke/driver_parented.scene).
const std::string& extrasScene() {
    static const std::string path = [] {
        entt::registry source;
        const auto floor = source.create();
        source.emplace<TagComponent>(floor, "x4_floor");
        source.emplace<TransformComponent>(floor, glm::vec3(30.0f, -1.0f, 0.0f));
        source.emplace<BoxColliderComponent>(floor);
        const auto ball = source.create();
        source.emplace<TagComponent>(ball, "x4_ball");
        source.emplace<TransformComponent>(ball, glm::vec3(30.0f, 6.0f, 0.0f));
        source.emplace<RigidBodyComponent>(ball);
        source.emplace<SphereColliderComponent>(ball);
        fs::create_directories(scratchDirectory());
        const fs::path file = scratchDirectory() / "x4_extras.scene";
        CHECK_MSG(SceneSerializer::Serialize(source, file.string()).ok, "the extras scene is written");
        return file.string();
    }();
    return path;
}

HeadlessAttach additiveLoader(uint64_t loadAt, uint64_t unloadAt) {
    return [loadAt, unloadAt](SimulationHost& host) { host.PushLayer(std::make_unique<AdditiveExtra>(extrasScene(), loadAt, unloadAt)); };
}

void testARunThatOpensAndClosesASceneBesideItsOwnIsRecordedAndReplayedByTheRunsTick() {
    restHeadlessProcess();
    HeadlessOutcome run;
    const fs::path file = recordHeadless(kMainScene, 100, "headless_additive", 1.0f / 60.0f, additiveLoader(40, 70), &run);
    if (file.empty()) return;
    const std::string text = readTextFile(file);
    CHECK_MSG(text.rfind("SUPERSONICREPLAY 3\n", 0) == 0 && text.find(std::string("\nload 40 additive 1 ") + extrasScene() + "\n") != std::string::npos &&
                  text.find("\nunload 70 1\n") != std::string::npos && text.find("\nload 40 replace") == std::string::npos,
              "the recording is version 3 and holds the additive load at the run's tick 40 and the unload at 70, and no Replace:\n" + text.substr(0, 400));
    CHECK_MSG(headlessField(run.out, "frames") == "100" && headlessField(run.out, "ticks") == "100" && headlessField(run.out, "recorded") == "100" && headlessField(run.out, "result") == "ok",
              "the result line counts the run's ticks, which an additive load does not start over: " + run.out);
    const std::string finalHash = headlessField(run.out, "hash");
    CHECK_MSG(checkpointsOfFile(file).rfind("0:4b4f6070b2b09b25,60:", 0) == 0, "the checkpoint at tick 0 is MainScene's own (the layer has asked for nothing yet): " + checkpointsOfFile(file));
    CHECK_MSG(!finalHash.empty() && checkpointsOfFile(file).size() >= finalHash.size() &&
                  checkpointsOfFile(file).compare(checkpointsOfFile(file).size() - finalHash.size(), finalHash.size(), finalHash) == 0,
              "and the last is the hash the run ended on: " + finalHash);
    // The two hashes of MainScene's run at ticks 60 and 100 are not the ones this run recorded: the scene beside it was in the world at 60, and its ids are burned at 100.
    const std::string flatPin = "0:4b4f6070b2b09b25,60:d6a63d7ced40b341";
    CHECK_MSG(checkpointsOfFile(file).rfind(flatPin, 0) != 0, "the run beside a second scene is not MainScene's run: " + checkpointsOfFile(file));

    // THE REPLAY reproduces it, through the same layer, at the same pacing and at another: the loads are keyed by the run's tick, so two ticks a frame meet them at the same tick.
    const HeadlessOutcome replay = replayHeadless(kMainScene, file, 0, 1.0f / 60.0f, additiveLoader(40, 70));
    CHECK_MSG(replay.code == 0 && headlessField(replay.out, "result") == "ok" && headlessField(replay.out, "ticks") == "100" && headlessField(replay.out, "hash") == finalHash &&
                  replay.out.find("Replay reproduced 100 of 100 recorded tick(s) across 3 checkpoint(s)") != std::string::npos,
              "a replay reproduces it on the same hash: " + replay.out + replay.err);
    const HeadlessOutcome slower = replayHeadless(kMainScene, file, 0, 1.0f / 30.0f, additiveLoader(40, 70));
    CHECK_MSG(slower.code == 0 && headlessField(slower.out, "result") == "ok" && headlessField(slower.out, "ticks") == "100" && headlessField(slower.out, "hash") == finalHash,
              "and at two ticks a frame, since the lines are the run's ticks and not the frame's: " + slower.out + slower.err);

    // THE CONTROLS THAT MATTER: the checkpoint at 60 is taken with the scene loaded, the last one after its unload, the first before either.
    const HeadlessOutcome mid = replayHeadless(kMainScene, corruptedCopy(file, {"60"}, "headless_additive_mid.replay"), 100, 1.0f / 60.0f, additiveLoader(40, 70));
    CHECK_MSG(mid.code == 1 && mid.out.find("Replay diverged at tick 60: expected ") != std::string::npos && headlessField(mid.out, "result") == "diverged",
              "a corrupted checkpoint with the scene in the world fails at tick 60: " + mid.out);
    const HeadlessOutcome last = replayHeadless(kMainScene, corruptedCopy(file, {"100"}, "headless_additive_last.replay"), 100, 1.0f / 60.0f, additiveLoader(40, 70));
    CHECK_MSG(last.code == 1 && last.out.find("Replay diverged at tick 100: expected ") != std::string::npos, "the final one, after the unload, at 100: " + last.out);

    // THE OPERATIONS ARE PART OF WHAT IS REPLAYED, in words and with no pair of hashes: a world that never opens the scene, one that opens it ten ticks early, one that never closes it.
    const HeadlessOutcome never = replayHeadless(kMainScene, file, 100);
    CHECK_MSG(never.code == 1 && never.out.find(std::string("Replay diverged at tick 40: the recording lists an additive scene ") + extrasScene() + " as scene 1 at tick 40 and the run made none by then") != std::string::npos &&
                  never.out.find("expected") == std::string::npos,
              "a replay in a world that never opens the scene: " + never.out + never.err);
    const HeadlessOutcome early = replayHeadless(kMainScene, file, 100, 1.0f / 60.0f, additiveLoader(30, 70));
    CHECK_MSG(early.code == 1 && early.out.find("Replay diverged at tick 30: the run loaded an additive scene ") != std::string::npos, "an additive load ten ticks early diverges at tick 30: " + early.out + early.err);
    const HeadlessOutcome stays = replayHeadless(kMainScene, file, 100, 1.0f / 60.0f, additiveLoader(40, 0));
    CHECK_MSG(stays.code == 1 && stays.out.find("Replay diverged at tick 70: the recording lists an unload of scene 1 at tick 70 and the run made none by then") != std::string::npos,
              "a scene that is never closed diverges at the tick the unload was due: " + stays.out + stays.err);

    // A prefix that ends between the two is a prefix, and so is one that ends before the first.
    const HeadlessOutcome between = replayHeadless(kMainScene, file, 55, 1.0f / 60.0f, additiveLoader(40, 70));
    CHECK_MSG(between.code == 0 && headlessField(between.out, "result") == "ok" && headlessField(between.out, "ticks") == "55", "a --frames prefix between the two: " + between.out + between.err);

    // A run that opens nothing is the version 2 file it always was, with MainScene's own checkpoints; a layer that asks for a scene that is not there leaves no line behind it.
    const fs::path flat = recordHeadless(kMainScene, 100, "headless_additive_flat");
    if (!flat.empty()) {
        CHECK_MSG(readTextFile(flat).rfind("SUPERSONICREPLAY 2\n", 0) == 0 && checkpointsOfFile(flat).rfind(flatPin, 0) == 0, "the same run that opens nothing is MainScene's version 2 file: " + checkpointsOfFile(flat));
        const HeadlessOutcome unlisted = replayHeadless(kMainScene, flat, 100, 1.0f / 60.0f, additiveLoader(40, 70));
        CHECK_MSG(unlisted.code == 1 && unlisted.out.find("Replay diverged at tick 40: the run loaded an additive scene ") != std::string::npos &&
                      unlisted.out.find("the recording lists no more loads") != std::string::npos,
                  "and a recording that lists none, replayed by a world that opens one, diverges at the load: " + unlisted.out + unlisted.err);
    }
    restHeadlessProcess();
}

// X4, step 5: Prepare and the decode cache are not the simulation. A layer of this suite's own prepares a level, asks about it from inside a tick (refused: it is a number that depends on the machine's speed), and a
// few ticks later asks for the load; the recording of the run is byte for byte the same whether the cache is off, on with no pool (the decodes are over when Prepare returns), on with two workers and
// decoders that sleep (the load waits for them), or on with decoders that fail (the registries would decode for themselves). The same file is then replayed by a run with the cache on.
class PrepareExtra final : public EngineLayer {
public:
    PrepareExtra(std::string path, uint64_t prepareAt, uint64_t loadAt, std::shared_ptr<int> answers)
        : m_path(std::move(path)), m_prepareAt(prepareAt), m_loadAt(loadAt), m_answers(std::move(answers)) {}
    const char* Name() const override { return "PrepareExtra"; }

    void OnFixedUpdate(entt::registry& registry, float) override {
        const auto* clock = registry.ctx().find<SimulationClock>();
        const auto* manager = registry.ctx().find<SceneManager*>();
        if (clock == nullptr || manager == nullptr || *manager == nullptr) return;
        if (!m_prepared && clock->tick >= m_prepareAt) {
            (void)(*manager)->Prepare(m_path);
            m_prepared = true;
        }
        if (m_prepared) {
            // Inside a tick these answer "unavailable" whatever the workers have done, so nothing in the world can depend on how far they got.
            const SceneManager::PrepareProgress progress = (*manager)->Progress(m_path);
            if (progress.available || (*manager)->IsPrepared(m_path)) ++*m_answers;
        }
        if (!m_asked && clock->tick >= m_loadAt) {
            (*manager)->RequestLoad(m_path);
            m_asked = true;
        }
    }

private:
    std::string m_path;
    uint64_t m_prepareAt;
    uint64_t m_loadAt;
    std::shared_ptr<int> m_answers;
    bool m_prepared{false};
    bool m_asked{false};
};

// A level with a model, two pictures, a clip and a static floor and a ball: assets that do not exist on disk (the headless host has no registry to ask for them; the decode cache is handed fake decoders).
const std::string& preparedLevel() {
    static const std::string path = [] {
        entt::registry source;
        const auto floor = source.create();
        source.emplace<TagComponent>(floor, "x4_level_floor");
        source.emplace<TransformComponent>(floor, glm::vec3(0.0f, -1.0f, 0.0f));
        source.emplace<BoxColliderComponent>(floor);
        source.emplace<MeshComponent>(floor).filePath = "x4/proof/wall.glb";
        MaterialComponent& material = source.emplace<MaterialComponent>(floor);
        material.albedoTexturePath = "x4/proof/wall.png";
        material.normalTexturePath = "x4/proof/wall_n.png";
        const auto ball = source.create();
        source.emplace<TagComponent>(ball, "x4_level_ball");
        source.emplace<TransformComponent>(ball, glm::vec3(0.0f, 6.0f, 0.0f));
        source.emplace<RigidBodyComponent>(ball);
        source.emplace<SphereColliderComponent>(ball);
        source.emplace<AudioSourceComponent>(ball).soundFile = "x4/proof/hum.wav";
        fs::create_directories(scratchDirectory());
        const fs::path file = scratchDirectory() / "x4_prepared_level.scene";
        CHECK_MSG(SceneSerializer::Serialize(source, file.string()).ok, "the prepared level is written");
        return file.string();
    }();
    return path;
}

// `answers` counts the times the layer was told a number by Progress or IsPrepared from inside a tick: the contract is that it is never told one.
HeadlessAttach preparingLayer(uint64_t prepareAt, uint64_t loadAt, const std::shared_ptr<int>& answers) {
    return [prepareAt, loadAt, answers](SimulationHost& host) { host.PushLayer(std::make_unique<PrepareExtra>(preparedLevel(), prepareAt, loadAt, answers)); };
}

void testPreparingALevelChangesNothingTheRunRecordsWhateverTheDecodersDo() {
    restHeadlessProcess();
    AssetPrefetch& cache = AssetPrefetch::Get();
    cache.ResetForTest();

    // The control: the same layer, asking for the load at tick 60 and never preparing (its prepare tick is out of the run).
    const auto answers = std::make_shared<int>(0);
    HeadlessOutcome controlRun;
    const fs::path control = recordHeadless(kMainScene, 120, "headless_prepare_control", 1.0f / 60.0f, preparingLayer(1000000, 60, answers), &controlRun);
    if (control.empty()) return;
    const std::string controlText = readTextFile(control);
    CHECK_MSG(controlText.find("\nload 60 replace " + preparedLevel() + "\n") != std::string::npos || controlText.find("\nload 60 ") != std::string::npos,
              "the control run's recording holds the load at tick 60: " + controlText.substr(0, 300));
    const std::string controlHash = headlessField(controlRun.out, "hash");
    CHECK_MSG(headlessField(controlRun.out, "result") == "ok" && !controlHash.empty(), "and the control ended well: " + controlRun.out);

    struct Mode {
        const char* tag;
        bool cacheOn;
        unsigned workers;
        bool sleeps;
        bool fails;
    };
    const Mode modes[] = {
        {"off", false, 0, false, false},
        {"inline", true, 0, false, false},
        {"pool-sleeping", true, 2, true, false},
        {"pool-failing", true, 2, false, true},
    };
    for (const Mode& mode : modes) {
        cache.ResetForTest();
        if (mode.workers > 0) JobSystem::Initialize(mode.workers);
        cache.SetEnabled(mode.cacheOn);
        PrefetchDecoders decoders;
        decoders.image = [&mode](const std::string&, DecodedImage& out) {
            if (mode.sleeps) std::this_thread::sleep_for(std::chrono::milliseconds(25));
            if (mode.fails) return false;
            out.rgba.assign(16, 1);
            out.width = 2;
            out.height = 2;
            out.channels = 4;
            return true;
        };
        decoders.mesh = [&mode](const std::string&, GltfLoader::Scene& out) {
            if (mode.sleeps) std::this_thread::sleep_for(std::chrono::milliseconds(25));
            if (mode.fails) return false;
            out.ok = true;
            return true;
        };
        decoders.clip = [&mode](const std::string&, AudioClip&, std::string& error) {
            if (mode.sleeps) std::this_thread::sleep_for(std::chrono::milliseconds(25));
            if (mode.fails) { error = "x4 fake failure"; return false; }
            return true;
        };
        cache.SetDecoders(decoders);

        HeadlessOutcome run;
        const std::string tag = std::string("headless_prepare_") + mode.tag;
        const fs::path file = recordHeadless(kMainScene, 120, tag, 1.0f / 60.0f, preparingLayer(50, 60, answers), &run);
        if (!file.empty()) {
            CHECK_MSG(readTextFile(file) == controlText, std::string(mode.tag) + ": the recording is byte for byte the control's (the same load line, the same checkpoints)");
            CHECK_MSG(headlessField(run.out, "hash") == controlHash && headlessField(run.out, "result") == "ok", std::string(mode.tag) + ": and the run ends on the control's hash: " + run.out);
            const AssetPrefetch::Counts counts = cache.GetCounts();
            if (mode.cacheOn && !mode.fails) CHECK_MSG(counts.requested == 4, std::string(mode.tag) + ": the cache did decode the four assets of the level (model, two pictures, clip): " + std::to_string(counts.requested));
            if (!mode.cacheOn) CHECK_MSG(counts.requested == 0, std::string(mode.tag) + ": with the cache off nothing was decoded");
            // The same recording, replayed by a run that prepares and has the cache in this mode, reproduces: the file does not know the cache exists.
            const HeadlessOutcome replay = replayHeadless(kMainScene, file, 0, 1.0f / 60.0f, preparingLayer(50, 60, answers));
            CHECK_MSG(replay.code == 0 && headlessField(replay.out, "hash") == controlHash, std::string(mode.tag) + ": and a replay of it reproduces on the same hash: " + replay.out + replay.err);
        }
        cache.SetEnabled(false);
        if (mode.workers > 0) {
            JobSystem::Wait();
            JobSystem::Shutdown();
        }
        cache.ResetForTest();
        restHeadlessProcess();
    }

    // The control's file, replayed by a run that prepares with the cache ON and workers: the file was made by a run that never prepared.
    cache.ResetForTest();
    JobSystem::Initialize(2);
    cache.SetEnabled(true);
    const HeadlessOutcome crossed = replayHeadless(kMainScene, control, 0, 1.0f / 60.0f, preparingLayer(50, 60, answers));
    CHECK_MSG(crossed.code == 0 && headlessField(crossed.out, "hash") == controlHash, "a recording made by a run that never prepared is reproduced by one that prepares with the cache on: " + crossed.out + crossed.err);
    cache.SetEnabled(false);
    JobSystem::Wait();
    JobSystem::Shutdown();
    cache.ResetForTest();
    CHECK_MSG(*answers == 0, "and in none of the runs was the layer told a number from inside a tick (" + std::to_string(*answers) + " answers)");
    restHeadlessProcess();
}

void testHeadlessRefusesWhatItCannotRun() {
    // EVERY FAILURE THE APP LOGS AND GOES ON FROM, which a run nobody watches must not: exit 2 ("could not run"), one line on stderr led by `[Headless]`, and NO result line (a
    // verifier that finds none knows the run never happened, whatever the code says).
    restHeadlessProcess();
    const auto refused = [&](const std::string& what, const HeadlessOutcome& run, const std::string& needle) {
        CHECK_MSG(run.code == 2, what + ": exits 2\n    stdout: " + run.out + "\n    stderr: " + run.err);
        CHECK_MSG(run.err.rfind("[Headless] ", 0) == 0 && run.err.find(needle) != std::string::npos, what + ": one line led by [Headless], saying `" + needle + "`: " + run.err);
        CHECK_MSG(run.out.find("[Headless] scene=") == std::string::npos, what + ": and no result line: " + run.out);
        CHECK_MSG(std::count(run.err.begin(), run.err.end(), '\n') == 1, what + ": exactly one line on stderr: " + run.err);
    };

    refused("a scene that does not exist", runHeadlessCapturing(headlessOptions("tests/smoke/there_is_no_such_scene.scene", 5)), "the scene did not load");

    LaunchOptions noScene = headlessOptions("", 5);
    refused("no --scene, no manifest scene and not a game", runHeadlessCapturing(noScene), "nothing to run");

    LaunchOptions noReplay = headlessOptions(kMainScene, 5);
    noReplay.replayPath = (scratchDirectory() / "there_is_no_such_recording.replay").string();
    refused("an unreadable replay", runHeadlessCapturing(noReplay), "the replay file did not load");

    {   // a replay that holds no tick
        const fs::path empty = scratchDirectory() / "headless_empty.replay";
        InputRecording none;
        none.scenePath = kMainScene;
        std::string error;
        CHECK_MSG(InputRecording::Save(none, empty.string(), error), "the empty recording is written: " + error);
        LaunchOptions options = headlessOptions(kMainScene, 5);
        options.replayPath = empty.string();
        refused("a replay with no recorded tick", runHeadlessCapturing(options), "holds no recorded tick");
    }
    {   // a recording that cannot be written: its folder is a FILE
        const fs::path blocker = scratchDirectory() / "headless_blocker";
        { std::ofstream(blocker, std::ios::binary | std::ios::trunc) << "not a folder"; }
        LaunchOptions options = headlessOptions(kMainScene, 5);
        options.recordPath = (blocker / "run.replay").string();
        refused("an unwritable record path", runHeadlessCapturing(options), "the recording cannot be written");
    }
    {   // a scene that names a script nobody registered
        const fs::path scene = scratchDirectory() / "headless_unregistered_script.scene";
        entt::registry authored;
        const entt::entity entity = authored.create();
        authored.emplace<TransformComponent>(entity);
        authored.emplace<ScriptComponent>(entity).scriptName = "HeadlessNoSuchScriptAnywhere";
        CHECK_MSG(SceneSerializer::Serialize(authored, scene.string()).ok, "the scene is written");
        const HeadlessOutcome run = runHeadlessCapturing(headlessOptions(scene.string(), 5));
        refused("a scene whose script is not registered", run, "No script named 'HeadlessNoSuchScriptAnywhere'");
        CHECK_MSG(run.err.find("is registered") != std::string::npos, "in the words verify-replay.sh maps to NOT CHECKED: " + run.err);
        // Every name it lacks is said, once each and in order, so that a plugin missing two scripts is not read as one missing.
        entt::registry authoredTwo;
        for (const char* name : {"HeadlessNoSuchScriptElsewhere", "HeadlessNoSuchScriptAnywhere", "HeadlessNoSuchScriptElsewhere"}) {
            const entt::entity scripted = authoredTwo.create();
            authoredTwo.emplace<TransformComponent>(scripted);
            authoredTwo.emplace<ScriptComponent>(scripted).scriptName = name;
        }
        const fs::path two = scratchDirectory() / "headless_two_unregistered_scripts.scene";
        CHECK_MSG(SceneSerializer::Serialize(authoredTwo, two.string()).ok, "the second scene is written");
        const HeadlessOutcome both = runHeadlessCapturing(headlessOptions(two.string(), 5));
        refused("a scene with two scripts that are not registered", both, "the scene names 'HeadlessNoSuchScriptAnywhere', 'HeadlessNoSuchScriptElsewhere'");
    }
    {   // a programmatic caller that skipped the parser: nothing would end the run, so it is refused as the parser refuses it
        LaunchOptions endless = headlessOptions(kMainScene, 0);
        refused("no --frames and no --replay", runHeadlessCapturing(endless), "needs --frames");
    }
    {   // and one that skipped the parser's own rule too: a recording and a replay together, with no frame count, is not a run (the replay would win and the recording be dropped)
        LaunchOptions both = headlessOptions(kMainScene, 0);
        both.recordPath = (scratchDirectory() / "headless_both.replay").string();
        both.replayPath = (scratchDirectory() / "headless_both_in.replay").string();
        refused("a recording and a replay with no frame count", runHeadlessCapturing(both), "--record needs --frames");
        CHECK_MSG(!fs::exists(both.recordPath), "and nothing was written");
    }

    {   // a recording whose folder does not exist yet is NOT refused: what InputRecording::Save would do (it makes the folder) is what the probe does, and the file is there at the end
        const fs::path folder = scratchDirectory() / "headless_new_folder";
        std::error_code removed;
        fs::remove_all(folder, removed);
        LaunchOptions options = headlessOptions(kMainScene, 5);
        options.recordPath = (folder / "nested" / "run.replay").string();
        const HeadlessOutcome run = runHeadlessCapturing(options);
        CHECK_MSG(run.code == 0 && fs::exists(options.recordPath), "a record path in folders that are not there yet is made and written: " + run.err);
    }

    // And a good run is the control that the refusals are the refusals' doing: it prints a result line and exits 0, with nothing on stderr.
    const HeadlessOutcome fine = runHeadlessCapturing(headlessOptions(kMainScene, 5));
    CHECK_MSG(fine.code == 0 && fine.out.find("[Headless] scene=") != std::string::npos && fine.err.empty(), "a run that can run exits 0 with its line: " + fine.out + fine.err);
    restHeadlessProcess();
}

void testHeadlessAStalledReplayIsExitOneAndSaysStalledNotShort() {
    // A layer's OnUpdate pauses the game from simulation state ("the player died") and nothing resumes it: no tick runs, so the replay would sit still and end as "reproduced X of N"
    // with exit 0. The stall guard (TickPacer::ReplayIsStalled, which RunFrame arms because nobody is watching) stops it after 600 frames and sets the quit latch, and the run is
    // `stalled`, exit 1: the quit latch the guard set is NOT a quit of the game's, so it must not read as `short`.
    restHeadlessProcess();
    const fs::path file = recordHeadless(kMainScene, 120, "headless_stall_source");
    if (file.empty()) return;
    const HeadlessOutcome stalled = replayHeadless(kMainScene, file, 0, 1.0f / 60.0f, [](SimulationHost& host) { host.PushLayer(std::make_unique<PauseFromUpdate>(40)); });
    CHECK_MSG(stalled.code == 1 && headlessField(stalled.out, "result") == "stalled", "a replay a pause stopped exits 1 as `stalled`, not as `short`: " + stalled.out + stalled.err);
    CHECK_MSG(stalled.out.find("Replay stalled at tick 40 of 120 recorded") != std::string::npos && stalled.out.find("Replay reproduced") == std::string::npos,
              "in the session's words, and without saying it reproduced: " + stalled.out);
    CHECK_MSG(stalled.err.find("[Headless] The replay stopped advancing") != std::string::npos, "with the reason on stderr (ReplayFailure's words): " + stalled.err);
    CHECK_MSG(headlessField(stalled.out, "ticks") == "40", "at the tick it stopped at: " + stalled.out);
    // The same replay with nothing pausing is the control that the stall is the layer's doing.
    const HeadlessOutcome fine = replayHeadless(kMainScene, file, 0);
    CHECK_MSG(fine.code == 0 && headlessField(fine.out, "result") == "ok", "unpaused it reproduces: " + fine.out + fine.err);
    restHeadlessProcess();
}

struct ProbeSeen {
    glm::vec2 pointer{1234.0f, 1234.0f};
    CursorMode mode{CursorMode::Locked};
    bool focused{true};
    bool saw{false};
    CursorMode requested{CursorMode::Normal};
};

struct InputProbeLayer final : EngineLayer {
    explicit InputProbeLayer(std::shared_ptr<ProbeSeen> seen) : m_seen(std::move(seen)) {}
    const char* Name() const override { return "HeadlessInputProbe"; }
    void OnAttach(entt::registry&) override {
        // A game asks for the pointer to be locked; a window that is not focused never grants it.
        Input::SetCursorMode(CursorMode::Locked);
    }
    void OnFixedUpdate(entt::registry&, float) override {
        m_seen->pointer = Input::MousePosition();
        m_seen->mode = Input::EffectiveCursorMode();
        m_seen->focused = Input::WindowFocused();
        m_seen->requested = Input::RequestedCursorMode();
        m_seen->saw = true;
    }
    std::shared_ptr<ProbeSeen> m_seen;
};

void testHeadlessInputIsAwayAndTheWindowIsUnfocused() {
    // A run with no window answers as a HIDDEN window does: the live pointer and pad are not read (the pointer is at (-1, -1)), and the window never has focus, so the
    // cursor mode a game asks for never takes hold (the effective mode stays Normal). Trace columns `ptr` and `cur` carry the same two facts for a windowed run.
    restHeadlessProcess();
    auto seen = std::make_shared<ProbeSeen>();
    const HeadlessOutcome run = runHeadlessCapturing(headlessOptions(kMainScene, 5), [seen](SimulationHost& host) {
        host.PushLayer(std::make_unique<InputProbeLayer>(seen));
    });
    CHECK_MSG(run.code == 0 && seen->saw, "the run ticked: " + run.out + run.err);
    CHECK_MSG(seen->pointer == Input::PointerAway(), "the pointer is the away one, (-1, -1), not wherever a mouse is");
    CHECK_MSG(!seen->focused, "the window is unfocused");
    CHECK_MSG(seen->requested == CursorMode::Locked, "the game's request for a locked pointer was heard ...");
    CHECK_MSG(seen->mode == CursorMode::Normal, "... and is not in force: an unfocused window is never granted it");
    restHeadlessProcess();
}

void testTheCtxContractOfAHeadlessHost() {
    // What a layer finds in the registry's context: the two pointers the driver publishes and the registry in use for stable ids, and NOTHING the window or the renderer
    // owns, so a layer must `find<>` them (both live games' layers do, in the sites sampled) and one that dereferences one unguarded in OnFixedUpdate would crash here.
    restHeadlessProcess();
    const GameManifest manifest = editorManifest();
    SimulationHost host(headlessOptions(kMainScene, 5), &manifest);
    auto& ctx = host.Registry().ctx();
    CHECK_MSG(ctx.contains<ContactTracker*>() && ctx.contains<SceneManager*>(), "the contact tracker and the scene manager are published");
    CHECK_MSG(EntityIds::InUse(host.Registry()), "and the registry is in use for stable ids (Attach ran before the load)");
    CHECK_MSG(!ctx.contains<MeshRegistry*>() && !ctx.contains<TextureRegistry*>() && !ctx.contains<UIImageStore*>(), "no registry of the renderer's is published");
    CHECK_MSG(!ctx.contains<WindowControl*>() && !ctx.contains<RenderScaleControl*>() && !ctx.contains<ScreenOverlay*>() && !ctx.contains<WorldShapes*>(),
              "nor the window's, the scale's, the screen overlay's or the world shapes'");
    CHECK_MSG(!ctx.contains<const RenderSystem::Stats*>() && !ctx.contains<const GpuTimings*>(), "nor the render counters or the GPU's times");
    CHECK_MSG(!ctx.contains<DebugDrawSettings>() && !ctx.contains<DebugDrawStats>() && !ctx.contains<SimCounts>(), "nor the debug view's settings, nor a counter nobody reads here");
    // Both pointers are what they say they are.
    const auto* manager = ctx.find<SceneManager*>();
    const auto* tracker = ctx.find<ContactTracker*>();
    CHECK_MSG(manager != nullptr && *manager != nullptr && tracker != nullptr && *tracker != nullptr, "and neither is null");
    host.RunFrames(2);
    CHECK_MSG(ctx.contains<ContactTracker*>(), "the tracker is still there after frames");
    // The default input bindings are loaded (the app does it before any layer binds its own), which the bindings the case began with, none, cannot be.
    const auto& actions = Input::ActionNames();
    const auto& axes = Input::AxisNames();
    CHECK_MSG(std::find(actions.begin(), actions.end(), std::string("Jump")) != actions.end() && std::find(axes.begin(), axes.end(), std::string("MoveX")) != axes.end(),
              "and the default input bindings are loaded: the host starts from them, as the app does");
    restHeadlessProcess();
}

struct ViewSeenLayer final : EngineLayer {
    explicit ViewSeenLayer(std::shared_ptr<std::vector<int>> ticks, std::shared_ptr<UIRect> rect) : m_ticks(std::move(ticks)), m_rect(std::move(rect)) {}
    const char* Name() const override { return "HeadlessViewProbe"; }
    void OnFixedUpdate(entt::registry& registry, float) override { m_ticks->push_back(registry.ctx().contains<ViewportInfo>() ? 1 : 0); }
    void OnUpdate(entt::registry& registry, float) override {
        if (const auto* view = registry.ctx().find<ViewportInfo>()) *m_rect = view->rect;
    }
    std::shared_ptr<std::vector<int>> m_ticks;
    std::shared_ptr<UIRect> m_rect;
};

void testTheVirtualViewIsPublishedAfterTheTicksOfTheFirstFrameAndSizedByTheOptionsThenTheManifest() {
    restHeadlessProcess();
    const auto run = [&](const LaunchOptions& options, const GameManifest& manifest, std::vector<int>& ticks, UIRect& rect) {
        auto seenTicks = std::make_shared<std::vector<int>>();
        auto seenRect = std::make_shared<UIRect>();
        SimulationHost host(options, &manifest);
        host.PushLayer(std::make_unique<ViewSeenLayer>(seenTicks, seenRect));
        host.RunFrames(3);
        ticks = *seenTicks;
        rect = *seenRect;
        restHeadlessProcess();
    };
    std::vector<int> ticks;
    UIRect rect;
    LaunchOptions sized = headlessOptions(kMainScene, 3);
    sized.windowWidth = 640;
    sized.windowHeight = 360;
    run(sized, editorManifest(), ticks, rect);
    CHECK_MSG(ticks.size() == 3 && ticks[0] == 0 && ticks[1] == 1 && ticks[2] == 1,
              "tick 1 of frame 1 sees no view (the editor publishes it in BuildUI, after the ticks) and every later tick does");
    CHECK_MSG(rect.min == glm::vec2(0.0f) && rect.max == glm::vec2(640.0f, 360.0f), "--window 640x360 is the virtual view: (0,0)-(640,360)");

    GameManifest manifest = editorManifest();
    manifest.width = 800;
    manifest.height = 450;
    run(headlessOptions(kMainScene, 3), manifest, ticks, rect);
    CHECK_MSG(rect.max == glm::vec2(800.0f, 450.0f), "with no --window, the manifest's size");
    run(sized, manifest, ticks, rect);
    CHECK_MSG(rect.max == glm::vec2(640.0f, 360.0f), "and --window wins over the manifest, as it does for the window");
    run(headlessOptions(kMainScene, 3), editorManifest(), ticks, rect);
    CHECK_MSG(rect.max == glm::vec2(1280.0f, 720.0f), "and with neither, 1280x720");
}

void testTheSameWorldTwiceInOneProcessGivesTheSameHash() {
    // SEQUENTIAL REUSE (construct, run, destroy, construct) is supported, and the constructor resets no process global: this case clears the quit latch itself and
    // asserts it clear first. Two hosts of the same world give the same hash, and so does a third after a host that was refused.
    restHeadlessProcess();
    CHECK_MSG(!Application::QuitRequested(), "the quit latch is clear before the case");
    const GameManifest manifest = editorManifest();
    uint64_t first = 0;
    uint64_t second = 0;
    {
        SimulationHost host(headlessOptions(kMainScene, 120), &manifest);
        CHECK_EQ(host.RunFrames(120), 120);
        first = host.Hash();
        CHECK_EQ(host.Tick(), uint64_t{120});
    }
    restHeadlessProcess();
    {
        SimulationHost host(headlessOptions(kMainScene, 120), &manifest);
        host.RunFrames(120);
        second = host.Hash();
    }
    restHeadlessProcess();
    CHECK_MSG(first == second && first != 0, "the same world twice in one process: " + std::to_string(first) + " and " + std::to_string(second));
    // A host whose constructor threw (a scene that is not there) gives the process back to the next.
    try {
        SimulationHost refused(headlessOptions("tests/smoke/there_is_no_such_scene.scene", 5), &manifest);
        CHECK_MSG(false, "a scene that is not there is refused");
    } catch (const HeadlessRefusal&) {
    }
    restHeadlessProcess();
    SimulationHost after(headlessOptions(kMainScene, 120), &manifest);
    after.RunFrames(120);
    CHECK_MSG(after.Hash() == first, "and the host after a refused one is the same world again");
    restHeadlessProcess();
}

// =============================================================================================================================
// PEERS: TWO HOSTS IN ONE PROCESS (S26, the central design question)
// =============================================================================================================================
//
// THE QUESTION. Input is process-global (core/Input.cpp: 42 file-scope statics and 309 `Input::` call sites in 43 files of src and plugins), and until S26 a second live
// SimulationHost was refused for it. Two peers of a networked game are two worlds that must each be handed THEIR OWN input. Option A would make Input per registry, a week of
// work through every site; option B keeps it global and relies on the one property that makes it harmless: a tick that is FED reads only what it was handed (the bracketed
// replay swap, `Input::BeginReplayedTick` to `EndReplayedTick`), never the devices, and a host ignores the live devices anyway. Two hosts then take turns by FRAME (a frame
// runs its ticks to the end, so the brackets never overlap), each is fed by its own provider, and the one thing they share, the bindings, is shared on purpose. The cases below
// are the evidence for B: each peer's hash at every tick is, tick by tick, the hash of the same host run alone, however the frames are interleaved and whatever the live devices
// are doing; a peer handed other input lands elsewhere (so the equality is the feeding's doing); the second host sets nothing up again and a host that asks for other bindings
// is refused with the first untouched. What B does NOT cover is listed in the last two cases: the plugin's scripts and the quit latch are process-global too.

// A case whose hosts may be refused by the guard (the thing under test) reports that as a failure of the case and gives the process back, and does not end the suite with
// an uncaught exception: a refusal where an acceptance was meant is a finding about the guard, and the other cases still run.
template <class Body>
void guardedCase(const char* name, Body body) {
    try {
        body();
    } catch (const std::exception& error) {
        CHECK_MSG(false, std::string(name) + " threw: " + error.what());
    }
    restHeadlessProcess();
}

// A layer that gives a world something to do with the input it is handed: each tick it moves the entity tagged `tag` along x by MoveX, and writes down the hash after the move.
struct PeerMover final : EngineLayer {
    PeerMover(std::string tag, std::shared_ptr<std::vector<uint64_t>> trail) : m_tag(std::move(tag)), m_trail(std::move(trail)) {}
    const char* Name() const override { return "PeerMover"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const entt::entity entity = findByTag(registry, m_tag);
        if (entity != entt::null) registry.get<TransformComponent>(entity).position.x += Input::GetAxis("MoveX") * 0.05f;
        m_trail->push_back(StateHash::Compute(registry));
    }
    std::string m_tag;
    std::shared_ptr<std::vector<uint64_t>> m_trail;
};

// What peer `which` presses on tick `tick`: two sequences that differ on most ticks.
float peerInput(int which, uint64_t tick) {
    if (which == 0) return tick % 7 < 3 ? 1.0f : -0.5f;
    return tick % 5 == 0 ? 0.25f : 0.0f;
}

struct Peer {
    std::unique_ptr<SimulationHost> host;
    QueuedInputProvider* queue{nullptr};
    std::shared_ptr<std::vector<uint64_t>> trail{std::make_shared<std::vector<uint64_t>>()};
};

// A host of `scene` (in `manifest`) whose ticks are handed by a queue holding `ticks` ticks of peer `fedAs`'s input, and a PeerMover on the tag `moves`.
Peer makePeer(const GameManifest& manifest, const char* scene, int fedAs, int ticks, const char* moves = "Textured Cube") {
    Peer peer;
    peer.host = std::make_unique<SimulationHost>(headlessOptions(scene, ticks), &manifest);
    auto queue = std::make_unique<QueuedInputProvider>();
    peer.queue = queue.get();
    CHECK_MSG(peer.host->Session().SetInputProvider(std::move(queue)), "a plain host takes a queue");
    for (int tick = 0; tick < ticks; ++tick) {
        Input::TickInput input;
        input.axes.emplace_back("MoveX", peerInput(fedAs, static_cast<uint64_t>(tick)));
        CHECK_MSG(peer.queue->Push(static_cast<uint64_t>(tick), std::move(input)), "a tick is queued");
    }
    peer.host->PushLayer(std::make_unique<PeerMover>(moves, peer.trail));
    return peer;
}

// The trail of a host run ALONE for `ticks` frames, fed as peer `fedAs`.
std::vector<uint64_t> soloTrail(const GameManifest& manifest, const char* scene, int fedAs, int ticks) {
    restHeadlessProcess();
    Peer peer = makePeer(manifest, scene, fedAs, ticks);
    for (int frame = 0; frame < ticks; ++frame) peer.host->RunFrame(peer.host->Step());
    CHECK_EQ(peer.host->Tick(), static_cast<uint64_t>(ticks));
    return *peer.trail;
}

void testTwoPeersInOneProcessRunTheirOwnInputAndEachTrailIsTheSoloOneBody() {
    // The evidence for option B. 120 ticks of MainScene, peer 0 and peer 1 fed different input, taking turns frame by frame with the live devices pressed between the frames.
    constexpr int kTicks = 120;
    const GameManifest manifest = editorManifest();
    const std::vector<uint64_t> solo0 = soloTrail(manifest, kMainScene, 0, kTicks);
    const std::vector<uint64_t> solo1 = soloTrail(manifest, kMainScene, 1, kTicks);
    CHECK_MSG(solo0.size() == static_cast<size_t>(kTicks) && solo1.size() == static_cast<size_t>(kTicks), "a trail has a hash for every tick");
    CHECK_MSG(solo0.front() != solo1.front() || solo0[1] != solo1[1], "the two inputs make two worlds from the first ticks on");
    CHECK_MSG(solo0.back() != solo1.back(), "the two peers' worlds end elsewhere: the world is sensitive to what it was handed, so the equality below can fail");

    // A and B alternate; A runs two frames to B's one; and an irregular schedule from a generator of the test's own. Every peer runs exactly kTicks frames in all.
    std::vector<int> irregular;
    {
        uint64_t state = 0x1234567;
        int left[2] = {kTicks, kTicks};
        while (left[0] + left[1] > 0) {
            state ^= state << 13; state ^= state >> 7; state ^= state << 17;
            int who = static_cast<int>(state & 1);
            if (left[who] == 0) who = 1 - who;
            --left[who];
            irregular.push_back(who);
        }
    }
    const std::vector<std::pair<const char*, std::vector<int>>> schedules = {
        {"alternating", [&] { std::vector<int> v; for (int i = 0; i < kTicks; ++i) { v.push_back(0); v.push_back(1); } return v; }()},
        {"two to one, then the rest", [&] { std::vector<int> v; int a = 0, b = 0; while (a < kTicks || b < kTicks) { for (int k = 0; k < 2 && a < kTicks; ++k, ++a) v.push_back(0); if (b < kTicks) { v.push_back(1); ++b; } } return v; }()},
        {"irregular", irregular},
    };
    for (const auto& schedule : schedules) {
        restHeadlessProcess();
        Peer a = makePeer(manifest, kMainScene, 0, kTicks);
        Peer b = makePeer(manifest, kMainScene, 1, kTicks);
        for (const int who : schedule.second) {
            // A key held and the pointer moved, between the frames. THIS IS NOT EVIDENCE ABOUT THE PEERS (S26 review: it was claimed as such): a host ignores the live devices
            // (the flag its constructor sets makes Input::Update take the away snapshot) and RunFrame feeds a snapshot of nothing held first thing in any case, so the press is gone
            // before a tick could read it; the premise case below measures both. The lines stay as a tripwire for a RunFrame that stopped doing that.
            RawInputState live{};
            live.keys[Key::D] = true;
            live.mousePosition = glm::vec2(300.0f, 200.0f);
            Input::Update(live);
            Peer& peer = who == 0 ? a : b;
            peer.host->RunFrame(peer.host->Step());
            CHECK_MSG(!Input::ReplayingTick(), "no replayed tick is left standing between two hosts' frames");
        }
        CHECK_MSG(*a.trail == solo0, std::string("peer 0 beside another host, ") + schedule.first + ": its hash at every tick is the solo run's");
        CHECK_MSG(*b.trail == solo1, std::string("peer 1 beside another host, ") + schedule.first + ": its hash at every tick is the solo run's");
        CHECK_MSG(a.host->Hash() != b.host->Hash(), std::string("and the two worlds are two worlds, ") + schedule.first);
        CHECK_MSG(a.queue->Handed() == static_cast<uint64_t>(kTicks) && b.queue->Handed() == static_cast<uint64_t>(kTicks) && a.queue->Missed() == 0 && b.queue->Missed() == 0,
                  "every queued tick was handed once and none was asked for in vain");
    }

    // THE CONTROL: a peer fed the other one's input lands on the other one's trail, whoever it is: the trail is the input's and not the host's.
    restHeadlessProcess();
    Peer a = makePeer(manifest, kMainScene, 1, kTicks);
    Peer b = makePeer(manifest, kMainScene, 0, kTicks);
    for (int frame = 0; frame < kTicks; ++frame) {
        a.host->RunFrame(a.host->Step());
        b.host->RunFrame(b.host->Step());
    }
    CHECK_MSG(*a.trail == solo1 && *b.trail == solo0, "swapping what the two hosts are fed swaps their trails");
    restHeadlessProcess();
}

// What the pressed key of the case above can and cannot do, measured (S26 review: the case's "live devices pressed" leg was vacuous and said it was evidence). Outside a host the key is
// real: lowered, the flag lets a press through and GetAxis reads it. Inside one it is not: the flag a host sets turns the update into the away snapshot, and RunFrame's own
// first statement feeds a snapshot of nothing held, which wipes a press whatever the flag is. So no live device reaches a tick of a host, by the host's design and not by the queue.
// This describes what is, so it cannot fail first; a RunFrame that stopped feeding the snapshot is what it would catch (the mutation pass removes that statement).
void testAPressedKeyBetweenFramesNeverReachesAHostsTickBody() {
    restHeadlessProcess();
    const GameManifest manifest = editorManifest();
    RawInputState live{};
    live.keys[Key::D] = true;

    {
        SimulationHost bindings(headlessOptions(kMainScene, 1), &manifest);   // the first host loads the default bindings, MoveX among them; it runs nothing
        Input::IgnoreLiveDevices(false);
        Input::Update(live);
        CHECK_MSG(Input::IsKeyDown(Key::D) && Input::GetAxis("MoveX") == 1.0f, "between frames, with the live devices read, a held D is down and MoveX is 1: the press is real");
        Input::IgnoreLiveDevices(true);
        Input::Update(live);
        CHECK_MSG(!Input::IsKeyDown(Key::D) && Input::GetAxis("MoveX") == 0.0f, "with the live devices ignored the same update is the away snapshot: nothing is down");
    }
    restHeadlessProcess();

    // A plain host (the LIVE provider) reads the process's input as RunFrame left it. D is pressed between every two frames, with the flag lowered so that the press stands until the
    // frame: the host's tick must read nothing held, because the frame fed the snapshot of nothing first.
    const std::vector<uint64_t> quiet = [&] {
        restHeadlessProcess();
        SimulationHost host(headlessOptions(kMainScene, 12), &manifest);
        auto trail = std::make_shared<std::vector<uint64_t>>();
        host.PushLayer(std::make_unique<PeerMover>("Textured Cube", trail));
        for (int frame = 0; frame < 12; ++frame) host.RunFrame(host.Step());
        return *trail;
    }();
    restHeadlessProcess();
    SimulationHost host(headlessOptions(kMainScene, 12), &manifest);
    auto trail = std::make_shared<std::vector<uint64_t>>();
    host.PushLayer(std::make_unique<PeerMover>("Textured Cube", trail));
    for (int frame = 0; frame < 12; ++frame) {
        Input::IgnoreLiveDevices(false);
        Input::Update(live);
        CHECK_MSG(Input::IsKeyDown(Key::D), "D is down between the frames, with the flag lowered");
        host.RunFrame(host.Step());
    }
    CHECK_MSG(*trail == quiet && trail->size() == 12, "a plain host whose D is held between every two frames has the trail of one whose D never was: RunFrame feeds nothing held, and no tick sees the press");
    restHeadlessProcess();
}

void testAPressedKeyBetweenFramesNeverReachesAHostsTick() { guardedCase("testAPressedKeyBetweenFramesNeverReachesAHostsTick", testAPressedKeyBetweenFramesNeverReachesAHostsTickBody); }

void testTwoPeersInOneProcessRunTheirOwnInputAndEachTrailIsTheSoloOne() { guardedCase("testTwoPeersInOneProcessRunTheirOwnInputAndEachTrailIsTheSoloOne", testTwoPeersInOneProcessRunTheirOwnInputAndEachTrailIsTheSoloOneBody); }

void testASecondHostWithTheSameBindingsSharesThemAndOneWithOthersIsRefusedBody() {
    restHeadlessProcess();
    const GameManifest manifest = editorManifest();
    {
        SimulationHost first(headlessOptions(kMainScene, 5), &manifest);
        // What a game's layer does in OnAttach: add a binding of its own on top of the defaults the first host loaded.
        Input::BindActionKey("PeerProbe", Key::K);
        const auto has = [](const std::string& name) {
            const auto& names = Input::ActionNames();
            return std::find(names.begin(), names.end(), name) != names.end();
        };
        CHECK_MSG(has("PeerProbe") && has("Jump"), "the first host's world has the defaults and its layer's binding");
        {
            SimulationHost second(headlessOptions(kMainScene, 5), &manifest);   // the same bindings: accepted
            CHECK_MSG(has("PeerProbe"), "and a second host with the same bindings does not set them up again (a second LoadDefaultBindings would erase the first one's layer's)");
            CHECK_EQ(first.RunFrames(5), 5);
            CHECK_EQ(second.RunFrames(5), 5);

            // A host that asks for other bindings is refused, with the two hosts above still whole.
            GameManifest other = manifest;
            other.title = "Another Game";
            bool refused = false;
            std::string what;
            try {
                SimulationHost third(headlessOptions(kMainScene, 5), &other);
            } catch (const std::logic_error& error) {
                refused = true;
                what = error.what();
            }
            CHECK_MSG(refused, "a host with other bindings, beside two with these, is a std::logic_error");
            CHECK_MSG(what.find("already alive") != std::string::npos && what.find("bindings") != std::string::npos && what.find("Another Game") != std::string::npos, "that says why and what it asked for: " + what);
            GameManifest game = manifest;
            game.isGame = true;
            bool refusedGame = false;
            try {
                SimulationHost fourth(headlessOptions(kMainScene, 5), &game);
            } catch (const std::logic_error&) {
                refusedGame = true;
            }
            CHECK_MSG(refusedGame, "so is one that is a game where these are not");
            GameManifest mapped = manifest;
            mapped.inputMap = "assets/input/default.inputmap";
            bool refusedMap = false;
            try {
                SimulationHost fifth(headlessOptions(kMainScene, 5), &mapped);
            } catch (const std::logic_error&) {
                refusedMap = true;
            }
            CHECK_MSG(refusedMap, "and one that names another input map");
            CHECK_MSG(has("PeerProbe") && first.RunFrames(1) == 1 && second.RunFrames(1) == 1, "and the refusals changed nothing: the bindings stand and both hosts run");
        }
        // One of the two is gone: the other is still alive, so the bindings are still the first's and another set is still refused.
        GameManifest other = manifest;
        other.title = "Another Game";
        bool refused = false;
        try {
            SimulationHost late(headlessOptions(kMainScene, 5), &other);
        } catch (const std::logic_error&) {
            refused = true;
        }
        CHECK_MSG(refused, "with one of the two hosts gone and one alive, other bindings are still refused");
    }
    // Both gone: the process is free again, and the next host may ask for any bindings.
    GameManifest other = manifest;
    other.title = "Another Game";
    SimulationHost after(headlessOptions(kMainScene, 5), &other);
    CHECK_EQ(after.RunFrames(5), 5);
    restHeadlessProcess();
}

void testASecondHostWithTheSameBindingsSharesThemAndOneWithOthersIsRefused() { guardedCase("testASecondHostWithTheSameBindingsSharesThemAndOneWithOthersIsRefused", testASecondHostWithTheSameBindingsSharesThemAndOneWithOthersIsRefusedBody); }

void testRunHeadlessBesideALiveHostSharesItsBindingsOrIsExitTwoBody() {
    restHeadlessProcess();
    const GameManifest manifest = editorManifest();
    SimulationHost live(headlessOptions(kMainScene, 5), &manifest);
    CHECK_EQ(live.RunFrames(5), 5);
    // The same bindings: the run is a peer, and exits as any run does.
    const HeadlessOutcome peer = runHeadlessCapturing(headlessOptions(kMainScene, 5));
    CHECK_MSG(peer.code == 0 && headlessField(peer.out, "result") == "ok", "RunHeadless beside a live host with the same bindings runs: " + peer.out + peer.err);
    // Other bindings: the guard answers as a fatal error, exit 2, with no result line.
    GameManifest other = manifest;
    other.title = "Another Game";
    const HeadlessOutcome refused = runHeadlessCapturing(headlessOptions(kMainScene, 5), {}, &other);
    CHECK_MSG(refused.code == 2 && refused.err.find("[Headless] fatal:") != std::string::npos && refused.err.find("already alive") != std::string::npos &&
                  refused.out.find("[Headless] scene=") == std::string::npos,
              "RunHeadless beside a live host with other bindings exits 2, fatal: " + refused.err + refused.out);
    CHECK_MSG(live.RunFrames(1) == 1, "and the live host is still a host");
    restHeadlessProcess();
}

void testRunHeadlessBesideALiveHostSharesItsBindingsOrIsExitTwo() { guardedCase("testRunHeadlessBesideALiveHostSharesItsBindingsOrIsExitTwo", testRunHeadlessBesideALiveHostSharesItsBindingsOrIsExitTwoBody); }

void testTheQuitLatchIsTheProcessesAndStopsEveryHostThatAsksItBody() {
    // What option B shares and cannot split: Application's quit latch. A layer of either peer that asks to quit stops BOTH hosts' RunFrames until someone clears it. A session of peers
    // clears it itself (the host's constructor resets no process global, and says so) and ends a peer by not running it, never by the latch.
    restHeadlessProcess();
    const GameManifest manifest = editorManifest();
    SimulationHost a(headlessOptions(kMainScene, 5), &manifest);
    SimulationHost b(headlessOptions(kMainScene, 5), &manifest);
    CHECK_EQ(a.RunFrames(3), 3);
    Application::RequestQuit();
    CHECK_MSG(a.RunFrames(3) == 0 && b.RunFrames(3) == 0, "a quit asked of the process stops every host");
    Application::ClearQuitRequest();
    CHECK_MSG(a.RunFrames(2) == 2 && b.RunFrames(2) == 2, "and both run again once it is cleared");
    restHeadlessProcess();
}

void testTheQuitLatchIsTheProcessesAndStopsEveryHostThatAsksIt() { guardedCase("testTheQuitLatchIsTheProcessesAndStopsEveryHostThatAsksIt", testTheQuitLatchIsTheProcessesAndStopsEveryHostThatAsksItBody); }

void testARefusedTickHasSpentTheFramesLatchesBody() {
    // A LIMIT, MEASURED (S26 review, the contract in core/TickInputProvider.hpp). The driver latches the frame's pending edges before it asks the session's provider for the tick, so a
    // tick the provider refuses (a queue that has not been handed it yet) has already moved a widget's pending click into per-tick state that no tick reads, and the next attempt latches
    // again from what is pending by then: the click that happened before the refusal is spent. A fed tick reads only what it was handed, so a host that feeds every tick loses nothing by it; what
    // would lose is whatever samples the local player's devices from the latched edges of a tick that may be refused, which round 2 of S26 must not do. If this case ever fails, the refusal
    // is made before the latch and the header's paragraph is lifted.
    restHeadlessProcess();
    const GameManifest manifest = editorManifest();
    SimulationHost host(headlessOptions(kMainScene, 10), &manifest);
    auto queue = std::make_unique<QueuedInputProvider>();
    QueuedInputProvider* const raw = queue.get();
    CHECK_MSG(host.Session().SetInputProvider(std::move(queue)), "a plain host takes a queue");
    const entt::entity button = host.Registry().create();
    host.Registry().emplace<UIButtonComponent>(button);
    host.Registry().get<UIButtonComponent>(button).clickPending = true;

    const uint64_t before = host.Hash();
    host.RunFrame(host.Step());
    CHECK_MSG(host.Tick() == 0 && raw->Missed() == 1, "the queue holds no tick, so the tick is refused and the world does not advance");
    CHECK_MSG(host.Hash() == before, "and the hash is the one it was");
    CHECK_MSG(!host.Registry().get<UIButtonComponent>(button).clickPending && host.Registry().get<UIButtonComponent>(button).clickedThisTick,
              "but the refused tick had already latched the click: it is no longer pending, and it is this tick's");
    host.RunFrame(host.Step());
    CHECK_MSG(raw->Missed() == 2 && !host.Registry().get<UIButtonComponent>(button).clickPending && !host.Registry().get<UIButtonComponent>(button).clickedThisTick,
              "the next attempt latched again from nothing: the click is gone, and no tick will be told of it");
    CHECK_MSG(raw->Push(0, Input::TickInput{}), "the tick arrives");
    host.RunFrame(host.Step());
    CHECK_MSG(host.Tick() == 1 && !host.Registry().get<UIButtonComponent>(button).clickedThisTick, "and the tick that runs is not told of it");
    restHeadlessProcess();
}

void testARefusedTickHasSpentTheFramesLatches() { guardedCase("testARefusedTickHasSpentTheFramesLatches", testARefusedTickHasSpentTheFramesLatchesBody); }

// WHAT A STALL HISTORY CAN AND CANNOT CHANGE (S26 round 2, review pass: the lockstep session decides WHEN a tick runs, and this is the real driver's answer to whether that is ALL it decides).
// A queue is filled by a schedule of arrivals, and the host's frames are of other lengths, so that the same ticks are run with refused ticks, frames of no tick and frames of a burst of them; the
// trail of one hash a tick is then held against the host's own with every tick queued before the first frame and frames of one tick each. The proof of test_netlink folds a synthetic world, which cannot
// see what a real world does, so this is the only place the claim "the wall clock never reaches what a tick computes" is held against the real driver.
struct StallRun {
    std::vector<uint64_t> trail;
    uint64_t finalHash{0};
    uint64_t frames{0};
    uint64_t refusedFrames{0};   // frames in which the queue was asked for a tick it did not hold
};

// `seed` 0: every tick queued first, a frame of one tick each. Another seed: per frame one of six lengths (a sixtieth, a thirtieth, a hundred-and-forty-fourth, a hundredth, a twentieth) and 0, 1 or 4 more
// ticks queued, so a frame often finds nothing and then runs the pacer's catch-up. Whatever is left when the frame budget is spent is queued at once.
StallRun runStalled(const GameManifest& manifest, const char* scene, int ticks, uint64_t seed, const char* interpolate) {
    restHeadlessProcess();
    StallRun run;
    SimulationHost host(headlessOptions(scene, ticks), &manifest);
    auto queue = std::make_unique<QueuedInputProvider>();
    QueuedInputProvider* const raw = queue.get();
    CHECK_MSG(host.Session().SetInputProvider(std::move(queue)), "a plain host takes a queue");
    if (interpolate != nullptr) host.PushLayer(std::make_unique<Trace::InterpolateExtra>(interpolate));
    auto trail = std::make_shared<std::vector<uint64_t>>();
    host.PushLayer(std::make_unique<PeerMover>("Textured Cube", trail));
    int queued = 0;
    bool everyPushTaken = true;
    const auto queueMore = [&](int n) {
        for (; n > 0 && queued < ticks; --n, ++queued) {
            Input::TickInput input;
            input.axes.emplace_back("MoveX", peerInput(0, static_cast<uint64_t>(queued)));
            if (!raw->Push(static_cast<uint64_t>(queued), std::move(input))) everyPushTaken = false;
        }
    };
    if (seed == 0) {
        queueMore(ticks);
        for (int frame = 0; frame < ticks; ++frame) host.RunFrame(host.Step());
        run.frames = static_cast<uint64_t>(ticks);
    } else {
        uint64_t state = seed * 0x9E3779B97F4A7C15ull | 1ull;
        const auto draw = [&] { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state; };
        const float lengths[6] = {1.0f / 60.0f, 1.0f / 30.0f, 1.0f / 144.0f, 1.0f / 100.0f, 1.0f / 20.0f, 1.0f / 60.0f};
        const int arrivals[6] = {0, 0, 0, 1, 1, 4};   // fewer ticks arrive than the frames can run, in a trickle and a burst: the queue is empty at the top of many frames
        const int budget = ticks * 6;
        int frames = 0;
        while (host.Tick() < static_cast<uint64_t>(ticks) && frames < budget) {
            queueMore(arrivals[draw() % 6]);
            const uint64_t missedBefore = raw->Missed();
            host.RunFrame(lengths[draw() % 6]);
            if (raw->Missed() > missedBefore) ++run.refusedFrames;
            ++frames;
        }
        queueMore(ticks);
        while (host.Tick() < static_cast<uint64_t>(ticks) && frames < budget * 4) {
            host.RunFrame(host.Step());
            ++frames;
        }
        run.frames = static_cast<uint64_t>(frames);
    }
    CHECK_MSG(everyPushTaken && host.Tick() == static_cast<uint64_t>(ticks) && raw->Handed() == static_cast<uint64_t>(ticks), "every tick was queued, run once and handed once");
    run.trail = *trail;
    run.finalHash = host.Hash();
    restHeadlessProcess();
    return run;
}

void testAStallHistoryChangesWhenATickRunsAndNotWhatItComputesBody() {
    constexpr int kTicks = 120;
    const GameManifest manifest = editorManifest();
    const uint64_t seeds[] = {1, 2, 3, 4, 5, 6};

    // MainScene, the world every pin is over: refused ticks, frames of other lengths and bursts leave the hash of EVERY tick, and the world's last hash, the solo run's.
    const StallRun solo = runStalled(manifest, kMainScene, kTicks, 0, nullptr);
    CHECK_MSG(solo.trail.size() == static_cast<size_t>(kTicks), "a trail has a hash for every tick");
    for (const uint64_t seed : seeds) {
        const StallRun run = runStalled(manifest, kMainScene, kTicks, seed, nullptr);
        CHECK_MSG(run.refusedFrames > 0, "seed " + std::to_string(seed) + ": the queue really did refuse a tick (a stall happened)");
        CHECK_MSG(run.frames != solo.frames, "and the frames were not the solo run's");
        CHECK_MSG(run.trail == solo.trail, "seed " + std::to_string(seed) + ": MainScene's hash at every tick is the unstalled run's");
        CHECK_MSG(run.finalHash == solo.finalHash, "seed " + std::to_string(seed) + ": and so is the world after the last frame");
    }

    // H3, MEASURED (the card's limit, held and not repaired): with the entities interpolated the hash taken INSIDE each tick is still the same, and the hash taken after the last FRAME is of the
    // drawn pose, which is the last frame's alpha. A desync check of a lockstep run compares checkpoints taken inside the tick, never the host's hash after RunFrame.
    const StallRun soloDrawn = runStalled(manifest, kMainScene, kTicks, 0, "*");
    bool afterTheLastFrameDiffers = false;
    for (const uint64_t seed : seeds) {
        const StallRun run = runStalled(manifest, kMainScene, kTicks, seed, "*");
        CHECK_MSG(run.trail == soloDrawn.trail, "seed " + std::to_string(seed) + ": interpolated, the hash inside every tick is still the unstalled run's");
        if (run.finalHash != soloDrawn.finalHash) afterTheLastFrameDiffers = true;
    }
    CHECK_MSG(afterTheLastFrameDiffers, "H3: the hash after the last frame of an interpolated world depends on the frames that led to it (if this fails, H3 was repaired: lift the paragraph in LockstepSession.hpp)");

    // H1, MEASURED: a collider under a parent that moves reads the parent's world matrix as the last FRAME left it, so the same ticks in other frames are another world. This is the control of the
    // comparison above: it can fail, and on this scene it does. A lockstep game is not safe over such a world until H1 is repaired (HU17).
    const StallRun soloParented = runStalled(manifest, kParented, kTicks, 0, nullptr);
    int parentedDiffers = 0;
    for (const uint64_t seed : seeds) {
        const StallRun run = runStalled(manifest, kParented, kTicks, seed, nullptr);
        if (run.trail != soloParented.trail) ++parentedDiffers;
    }
    CHECK_MSG(parentedDiffers > 0, "H1: a parented collider's world is not the same one at another frame cadence (if this fails, H1 was repaired: lift the paragraph in LockstepSession.hpp)");
    std::printf("[stall] H1 driver_parented: %d of %zu stall histories gave another trail than the unstalled run; MainScene gave none; H3: final hash differs %s\n", parentedDiffers, sizeof(seeds) / sizeof(seeds[0]),
                afterTheLastFrameDiffers ? "yes" : "no");
}

void testAStallHistoryChangesWhenATickRunsAndNotWhatItComputes() {
    guardedCase("testAStallHistoryChangesWhenATickRunsAndNotWhatItComputes", testAStallHistoryChangesWhenATickRunsAndNotWhatItComputesBody);
}

void testThePluginsScriptsBelongToTheProcessAndTheHostThatLoadedThemTakesThemAlongWithItBody() {
    // THE LIMIT OF OPTION B, measured. ScriptRegistry is process-global like Input, and HotReloadEngine::unload (run by the destructor of the host that loaded the plugin, in
    // place) unregisters EVERY plugin script. Two hosts of a world whose scripts come from the plugin run side by side (both alive, each trail the solo one). The host built
    // beside a live one does not open the plugin again (it finds the scripts in the registry), so it owns nothing and takes nothing when it goes; the host that LOADED the plugin
    // takes the other's scripts with it when it goes first: the survivor's world stops being the solo one from its next tick. So in-process peers of a plugin world are for peers
    // that end together or end in the order they were built (a lockstep session ends its peers together); a plugin game's peers are processes (round 3 of S26).
    if (!pluginBesideTheTest()) {
        ::test::notChecked("the plugin's scripts under two hosts need GameScripts beside the test binary");
        return;
    }
    ++g_pluginCasesRun;
    constexpr int kTicks = 60;
    constexpr const char* kWalk = "assets/scenes/RandomWalk.scene";
    const GameManifest manifest = editorManifest();
    // RandomWalk's six walkers draw from their own streams in a plugin script and read no input; the queue hands empty ticks.
    const auto soloHashes = [&](int frames) {
        restHeadlessProcess();
        SimulationHost host(headlessOptions(kWalk, frames), &manifest);
        std::vector<uint64_t> hashes;
        for (int frame = 0; frame < frames; ++frame) {
            host.RunFrame(host.Step());
            hashes.push_back(host.Hash());
        }
        return hashes;
    };
    const std::vector<uint64_t> solo = soloHashes(kTicks);
    CHECK_MSG(solo.size() == static_cast<size_t>(kTicks) && solo[10] != solo[kTicks - 1], "the plugin's walkers move the world");

    restHeadlessProcess();
    std::vector<uint64_t> a, b;
    {
        SimulationHost first(headlessOptions(kWalk, kTicks), &manifest);
        SimulationHost second(headlessOptions(kWalk, kTicks), &manifest);
        for (int frame = 0; frame < kTicks; ++frame) {
            first.RunFrame(first.Step());
            second.RunFrame(second.Step());
            a.push_back(first.Hash());
            b.push_back(second.Hash());
        }
    }
    CHECK_MSG(a == solo && b == solo, "two hosts of a plugin world, both alive, each run the solo world");

    // The same on a world with events and a group, which MainScene and RandomWalk have neither of: SignalDemo's emitter pings every 30 ticks, two listeners keep a tally and an entity is
    // destroyed by name on tick 119, all of it in plugin scripts, so the pending events and the group names are in the hash the trail takes every tick.
    {
        constexpr const char* kSignal = "assets/scenes/SignalDemo.scene";
        constexpr int kSignalTicks = 180;
        restHeadlessProcess();
        std::vector<uint64_t> signalSolo;
        {
            SimulationHost host(headlessOptions(kSignal, kSignalTicks), &manifest);
            for (int frame = 0; frame < kSignalTicks; ++frame) {
                host.RunFrame(host.Step());
                signalSolo.push_back(host.Hash());
            }
        }
        CHECK_MSG(signalSolo.size() == static_cast<size_t>(kSignalTicks) && signalSolo[10] != signalSolo[kSignalTicks - 1], "SignalDemo's events and listeners move the world");
        restHeadlessProcess();
        std::vector<uint64_t> first, second;
        {
            SimulationHost one(headlessOptions(kSignal, kSignalTicks), &manifest);
            SimulationHost two(headlessOptions(kSignal, kSignalTicks), &manifest);
            for (int frame = 0; frame < kSignalTicks; ++frame) {
                one.RunFrame(one.Step());
                two.RunFrame(two.Step());
                first.push_back(one.Hash());
                second.push_back(two.Hash());
            }
        }
        CHECK_MSG(first == signalSolo && second == signalSolo, "two hosts of a world with events and a group, both alive, each run the solo world, tick by tick");
    }

    // THE PEER GOES FIRST: it loaded nothing, so `second`, the host that loaded the plugin, runs on as the solo world.
    restHeadlessProcess();
    std::vector<uint64_t> survivor;
    {
        SimulationHost loader(headlessOptions(kWalk, kTicks), &manifest);
        {
            SimulationHost peer(headlessOptions(kWalk, kTicks), &manifest);
            for (int frame = 0; frame < 30; ++frame) {
                peer.RunFrame(peer.Step());
                loader.RunFrame(loader.Step());
                survivor.push_back(loader.Hash());
            }
        }
        for (int frame = 30; frame < kTicks; ++frame) {
            loader.RunFrame(loader.Step());
            survivor.push_back(loader.Hash());
        }
    }
    CHECK_MSG(survivor == solo, "a peer that goes first takes nothing: the host that loaded the plugin is the solo world to the end");

    // THE HOST THAT LOADED IT GOES FIRST: `peer` runs on after it, and its scripts went with it.
    restHeadlessProcess();
    survivor.clear();
    {
        auto loader = std::make_unique<SimulationHost>(headlessOptions(kWalk, kTicks), &manifest);
        SimulationHost peer(headlessOptions(kWalk, kTicks), &manifest);
        for (int frame = 0; frame < 30; ++frame) {
            loader->RunFrame(loader->Step());
            peer.RunFrame(peer.Step());
            survivor.push_back(peer.Hash());
        }
        loader.reset();
        for (int frame = 30; frame < kTicks; ++frame) {
            peer.RunFrame(peer.Step());
            survivor.push_back(peer.Hash());
        }
    }
    CHECK_MSG(std::equal(survivor.begin(), survivor.begin() + 30, solo.begin()), "the peer is the solo world while the host that loaded the plugin is alive");
    CHECK_MSG(!std::equal(survivor.begin() + 30, survivor.end(), solo.begin() + 30),
              "and is not once that host is gone: its scripts went with it (a limit of the registry that is process-global; if this ever fails, the registry is per host and the card's limit is lifted)");

    // THE NEXT HOST LOADS AGAIN (the other half of the constructor's condition, found by the mutation pass: a version that let only the host that sets the bindings up load the plugin was
    // killed by the constructor's source text alone). With the loader gone and a peer alive, no plugin script is registered, so a host built now opens the plugin itself and runs the solo world.
    restHeadlessProcess();
    std::vector<uint64_t> next;
    {
        auto loader = std::make_unique<SimulationHost>(headlessOptions(kWalk, kTicks), &manifest);
        SimulationHost peer(headlessOptions(kWalk, kTicks), &manifest);
        loader.reset();
        CHECK_MSG(ScriptRegistry::Get().PluginScriptCount() == 0, "the loader's going left no plugin script registered, with a peer alive");
        SimulationHost again(headlessOptions(kWalk, kTicks), &manifest);
        CHECK_MSG(ScriptRegistry::Get().PluginScriptCount() > 0, "and a host built then loads the plugin again");
        for (int frame = 0; frame < kTicks; ++frame) {
            again.RunFrame(again.Step());
            next.push_back(again.Hash());
        }
    }
    CHECK_MSG(next == solo, "which is the solo world, tick by tick");
    restHeadlessProcess();
    ScriptRegistry::Get().UnregisterPluginScripts();
}

void testThePluginsScriptsBelongToTheProcessAndTheHostThatLoadedThemTakesThemAlongWithIt() { guardedCase("testThePluginsScriptsBelongToTheProcessAndTheHostThatLoadedThemTakesThemAlongWithIt", testThePluginsScriptsBelongToTheProcessAndTheHostThatLoadedThemTakesThemAlongWithItBody); }

void testAHostRefusedForOtherBindingsTakesNothingOfALiveHostsPluginWorldBody() {
    // S26 review. The refusal of a second host that asks for other bindings is made in the constructor's body, after every member exists, so the host's HotReloadEngine is destroyed by the
    // unwinding. It had opened nothing, but its destructor unregistered every plugin script of the process, so a refusal that the header calls harmless ("the first still whole") ended the live
    // host's world: from its next tick the scene's scripts were not found and it stopped being the solo run. The same through RunHeadless (exit 2). And a host with the SAME bindings, which the
    // rule accepts, that fails to build after its plugin step (a scene that is not there) did the same, because it had opened the plugin again: a host beside one that has the plugin's scripts
    // in the registry opens nothing. Only the host that loaded the plugin takes its scripts away when it goes (the case above is that limit).
    if (!pluginBesideTheTest()) {
        ::test::notChecked("the plugin's scripts beside a refused host need GameScripts beside the test binary");
        return;
    }
    ++g_pluginCasesRun;
    constexpr int kTicks = 60;
    constexpr int kLeg = 12;   // frames between two attempts
    constexpr const char* kWalk = "assets/scenes/RandomWalk.scene";
    const GameManifest manifest = editorManifest();
    restHeadlessProcess();
    std::vector<uint64_t> solo;
    {
        SimulationHost host(headlessOptions(kWalk, kTicks), &manifest);
        for (int frame = 0; frame < kTicks; ++frame) {
            host.RunFrame(host.Step());
            solo.push_back(host.Hash());
        }
    }
    CHECK_MSG(solo.size() == static_cast<size_t>(kTicks) && solo[10] != solo[kTicks - 1], "the plugin's walkers move the world");

    restHeadlessProcess();
    GameManifest other = manifest;
    other.title = "Another Game";
    std::vector<uint64_t> trail;
    const auto runLeg = [&](SimulationHost& live) {
        for (int frame = 0; frame < kLeg; ++frame) {
            live.RunFrame(live.Step());
            trail.push_back(live.Hash());
        }
    };
    const auto scriptThere = [] { return ScriptRegistry::Get().Find("RandomWalkScript") != nullptr; };
    {
        SimulationHost live(headlessOptions(kWalk, kTicks), &manifest);
        CHECK_MSG(scriptThere(), "the live host's world has its plugin script");
        runLeg(live);

        bool refused = false;
        try {
            SimulationHost third(headlessOptions(kWalk, kTicks), &other);
        } catch (const std::logic_error&) {
            refused = true;
        }
        CHECK_MSG(refused, "a host with other bindings is refused");
        CHECK_MSG(scriptThere(), "and the refusal left the live host's plugin script registered");
        runLeg(live);

        // The same through RunHeadless: exit 2. (It gives the devices back at rest, which a world that reads no input does not see.)
        const HeadlessOutcome refusedRun = runHeadlessCapturing(headlessOptions(kWalk, 5), {}, &other);
        CHECK_MSG(refusedRun.code == 2 && refusedRun.err.find("already alive") != std::string::npos, "RunHeadless with other bindings beside the live host is exit 2: " + refusedRun.err);
        CHECK_MSG(scriptThere(), "and left the plugin script registered too");
        runLeg(live);

        // A peer with the same bindings that cannot be built: its scene is not there, which is found AFTER the plugin step.
        bool failed = false;
        try {
            SimulationHost peer(headlessOptions("assets/scenes/NoSuchScene.scene", 5), &manifest);
        } catch (const HeadlessRefusal&) {
            failed = true;
        }
        CHECK_MSG(failed, "a peer whose scene is not there is a HeadlessRefusal");
        CHECK_MSG(scriptThere(), "and the live host's plugin script is still registered after it");
        runLeg(live);

        const HeadlessOutcome failedRun = runHeadlessCapturing(headlessOptions("assets/scenes/NoSuchScene.scene", 5));
        CHECK_MSG(failedRun.code == 2 && failedRun.err.find("the scene did not load") != std::string::npos, "RunHeadless of a scene that is not there beside the live host is exit 2: " + failedRun.err);
        CHECK_MSG(scriptThere(), "and the plugin script is still registered after that");
        runLeg(live);
    }
    CHECK_EQ(trail.size(), solo.size());
    for (int leg = 0; leg * kLeg < kTicks && trail.size() == solo.size(); ++leg) {
        const auto from = static_cast<std::ptrdiff_t>(leg * kLeg);
        static const char* const after[] = {"before any attempt", "after a host with other bindings was refused", "after RunHeadless with other bindings was refused",
                                            "after a peer whose scene was not there failed to build", "after RunHeadless of a scene that was not there"};
        CHECK_MSG(std::equal(trail.begin() + from, trail.begin() + from + kLeg, solo.begin() + from), std::string("the live host is the solo run ") + after[leg]);
    }
    restHeadlessProcess();
    ScriptRegistry::Get().UnregisterPluginScripts();
}

void testAHostRefusedForOtherBindingsTakesNothingOfALiveHostsPluginWorld() { guardedCase("testAHostRefusedForOtherBindingsTakesNothingOfALiveHostsPluginWorld", testAHostRefusedForOtherBindingsTakesNothingOfALiveHostsPluginWorldBody); }

struct ThrowFromLayer final : EngineLayer {
    ThrowFromLayer(bool inAttach, uint64_t atTick, int kind) : m_inAttach(inAttach), m_atTick(atTick), m_kind(kind) {}
    const char* Name() const override { return "HeadlessThrower"; }
    void raise() const {
        if (m_kind == 1) throw 42;   // not a std::exception
        throw std::runtime_error("boom from a layer");
    }
    void OnAttach(entt::registry&) override {
        if (m_inAttach) raise();
    }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const auto* clock = registry.ctx().find<SimulationClock>();
        if (!m_inAttach && clock != nullptr && clock->tick == m_atTick) raise();
    }
    bool m_inAttach;
    uint64_t m_atTick;
    int m_kind;
};

void testHeadlessExceptionsAreExitTwo() {
    // RunHeadless runs before main's `try`, so it owns one: an exception from a layer's OnAttach or from a tick is `[Headless] fatal: <what>` and exit 2, whatever
    // was thrown, and no result line (the run did not reach its end). The host is destroyed on the way out (its destructor detaches the layers).
    restHeadlessProcess();
    const auto thrower = [](bool inAttach, uint64_t atTick, int kind) {
        return [=](SimulationHost& host) { host.PushLayer(std::make_unique<ThrowFromLayer>(inAttach, atTick, kind)); };
    };
    const HeadlessOutcome attach = runHeadlessCapturing(headlessOptions(kMainScene, 30), thrower(true, 0, 0));
    CHECK_MSG(attach.code == 2 && attach.err == "[Headless] fatal: boom from a layer\n" && attach.out.find("[Headless] scene=") == std::string::npos,
              "OnAttach throws: " + attach.err + attach.out);
    const HeadlessOutcome tick = runHeadlessCapturing(headlessOptions(kMainScene, 30), thrower(false, 5, 0));
    CHECK_MSG(tick.code == 2 && tick.err == "[Headless] fatal: boom from a layer\n" && tick.out.find("[Headless] scene=") == std::string::npos,
              "OnFixedUpdate throws at tick 5: " + tick.err + tick.out);
    {   // a run that died has written no recording: the probe that the path can be written leaves nothing behind, and nothing else writes it
        LaunchOptions recording = headlessOptions(kMainScene, 30);
        recording.recordPath = (scratchDirectory() / "headless_died.replay").string();
        std::error_code removed;
        fs::remove(recording.recordPath, removed);
        const HeadlessOutcome died = runHeadlessCapturing(recording, thrower(false, 5, 0));
        CHECK_MSG(died.code == 2 && !fs::exists(recording.recordPath), "a run that died leaves no recording at its path (not even an empty one): " + died.err);
    }
    const HeadlessOutcome odd = runHeadlessCapturing(headlessOptions(kMainScene, 30), thrower(false, 5, 1));
    CHECK_MSG(odd.code == 2 && odd.err == "[Headless] fatal: unknown exception\n", "a thrown int is `unknown exception`: " + odd.err);
    // The process is whole afterwards: a host can be built (the guard was given back through the unwinding), and a run exits 0.
    const HeadlessOutcome fine = runHeadlessCapturing(headlessOptions(kMainScene, 30));
    CHECK_MSG(fine.code == 0, "the next run exits 0: " + fine.err);
    restHeadlessProcess();
}

void testHeadlessARecordingThatCannotBeWrittenAtTheEndIsExitTwoWithNoResultLine() {
    // The probe in the constructor finds a path that cannot be written BEFORE the run; this is the one it cannot find: a path that was writable then and is not when the run ends
    // (a disk that filled, a folder that went). Here a directory is made where the file is to go, once the host is built and the probe has removed its own file. Finish says it
    // could not save, and the run ends with 2 and the reason, with no result line: the run did not reach an end it can vouch for.
    restHeadlessProcess();
    LaunchOptions recording = headlessOptions(kMainScene, 5);
    recording.recordPath = (scratchDirectory() / "headless_unwritable_at_the_end.replay").string();
    std::error_code removed;
    fs::remove_all(recording.recordPath, removed);
    const HeadlessOutcome run = runHeadlessCapturing(recording, [&](SimulationHost&) { std::error_code made; fs::create_directories(recording.recordPath, made); });
    CHECK_MSG(run.code == 2, "a recording that could not be written is exit 2: " + run.err);
    CHECK_MSG(run.err.find("[Headless] the recording could not be written: " + recording.recordPath) != std::string::npos, "and says which path: " + run.err);
    CHECK_MSG(run.out.find("[Headless] scene=") == std::string::npos, "with no result line, since the run is not one it can vouch for: " + run.out);
    fs::remove_all(recording.recordPath, removed);
    restHeadlessProcess();
}

struct QuitAtTickLayer final : EngineLayer {
    explicit QuitAtTickLayer(uint64_t tick) : m_tick(tick) {}
    const char* Name() const override { return "HeadlessQuitter"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const auto* clock = registry.ctx().find<SimulationClock>();
        if (clock != nullptr && clock->tick == m_tick) Application::RequestQuit();
    }
    uint64_t m_tick;
};

void testHeadlessAQuitBeforeTheEndIsShortAndNotAPass() {
    // Nobody watches a headless run, so a game that quits at tick 40 of a 180-tick replay has not reproduced it: `result=short`, exit 1. (LaunchOptions::ReplayFailure is
    // not extended: a person closing a windowed replay still exits 0.) A quit in the LAST tick lost nothing, and the stall guard's own quit is `stalled`, not `short`.
    restHeadlessProcess();
    const fs::path file = recordHeadless(kMainScene, 180, "headless_quit_source");
    if (file.empty()) return;
    const auto quitAt = [](uint64_t tick) { return [=](SimulationHost& host) { host.PushLayer(std::make_unique<QuitAtTickLayer>(tick)); }; };

    const HeadlessOutcome early = replayHeadless(kMainScene, file, 0, 1.0f / 60.0f, quitAt(40));
    CHECK_MSG(early.code == 1 && headlessField(early.out, "result") == "short" && headlessField(early.out, "ticks") == "40",
              "a replay quit at tick 40 of 180 is short, exit 1: " + early.out + early.err);
    CHECK_MSG(early.err.find("[Headless] the run was ended by a quit at frame 40") != std::string::npos && early.err.find("not a pass") != std::string::npos,
              "and says so on stderr: " + early.err);
    const HeadlessOutcome framed = replayHeadless(kMainScene, file, 100, 1.0f / 60.0f, quitAt(40));
    CHECK_MSG(framed.code == 1 && headlessField(framed.out, "result") == "short" && headlessField(framed.out, "frames") == "40",
              "with --frames 100 it is short too: " + framed.out + framed.err);
    const HeadlessOutcome last = replayHeadless(kMainScene, file, 0, 1.0f / 60.0f, quitAt(180));
    CHECK_MSG(last.code == 0 && headlessField(last.out, "result") == "ok", "a quit in the last recorded tick lost nothing: " + last.out + last.err);
    const HeadlessOutcome lastFrame = replayHeadless(kMainScene, file, 100, 1.0f / 60.0f, quitAt(100));
    CHECK_MSG(lastFrame.code == 0 && headlessField(lastFrame.out, "result") == "ok", "nor does a quit in the last frame asked for: " + lastFrame.out + lastFrame.err);

    // A recording is the same: a quit before its --frames is short, and the recording is still written (the run is what it is up to there).
    LaunchOptions recording = headlessOptions(kMainScene, 60);
    recording.recordPath = (scratchDirectory() / "headless_quit_recording.replay").string();
    const HeadlessOutcome shortRecording = runHeadlessCapturing(recording, quitAt(10));
    CHECK_MSG(shortRecording.code == 1 && headlessField(shortRecording.out, "result") == "short", "a recording quit before its frames is short: " + shortRecording.out);
    CHECK_MSG(fs::exists(recording.recordPath), "and what it recorded is written");
    restHeadlessProcess();
}

void testRunFramesAndRunUntilStopWhenTheGameQuitsAndAskTheirPredicateBetweenFrames() {
    // The host's own loops, which a game's headless driver uses where RunHeadless is not the shape it wants: `RunFrames(n)` is n frames at the run's step, `RunUntil(done, maxFrames)`
    // evaluates `done` BETWEEN frames (before the first and after each, so it never starts a frame once true), and both stop at once when the game has asked to quit.
    restHeadlessProcess();
    const GameManifest manifest = editorManifest();
    SimulationHost host(headlessOptions(kMainScene, 100), &manifest);
    CHECK_EQ(host.RunFrames(10), 10);
    CHECK_EQ(host.Tick(), uint64_t{10});
    CHECK_EQ(host.RunFrames(0), 0);
    CHECK_MSG(host.RunUntil([](const SimulationHost&) { return true; }, 50) == 0 && host.Tick() == 10, "a predicate already true starts no frame");
    CHECK_MSG(host.RunUntil([](const SimulationHost& state) { return state.Tick() >= 25; }, 50) == 15 && host.Tick() == 25,
              "the predicate is read after each frame and the run stops on the frame that made it true, not a frame later");
    CHECK_MSG(host.RunUntil([](const SimulationHost&) { return false; }, 7) == 7 && host.Tick() == 32, "a predicate that never holds is bounded by maxFrames");
    CHECK_MSG(host.RunUntil({}, 3) == 3 && host.Tick() == 35, "and an empty predicate is never true");
    host.PushLayer(std::make_unique<QuitAtTickLayer>(40));
    CHECK_MSG(host.RunFrames(100) == 5 && host.Tick() == 40, "RunFrames stops at the frame in which the game quit (tick 35 to 40, not 100 frames)");
    CHECK_MSG(Application::QuitRequested() && host.RunFrames(5) == 0 && host.RunUntil([](const SimulationHost&) { return false; }, 5) == 0 && host.Tick() == 40,
              "and runs nothing while the latch is set: the host does not clear it");
    restHeadlessProcess();
}

struct DetachProbe final : EngineLayer {
    struct Seen {
        bool detached{false};
        size_t entities{0};
        bool trackerPublished{false};
    };
    explicit DetachProbe(std::shared_ptr<Seen> seen) : m_seen(std::move(seen)) {}
    const char* Name() const override { return "HeadlessDetachProbe"; }
    void OnDetach(entt::registry& registry) override {
        m_seen->detached = true;
        m_seen->entities = registry.view<TransformComponent>().size();
        m_seen->trackerPublished = registry.ctx().contains<ContactTracker*>();
    }
    std::shared_ptr<Seen> m_seen;
};

void testAHostDetachesItsLayersWhileTheWorldIsWhole() {
    // The destructor mirrors the app's: the layers go FIRST, so that OnDetach still sees entities (a layer holding handles can use them there) and the pointers the context holds.
    restHeadlessProcess();
    auto seen = std::make_shared<DetachProbe::Seen>();
    {
        const GameManifest manifest = editorManifest();
        SimulationHost host(headlessOptions(kMainScene, 5), &manifest);
        host.PushLayer(std::make_unique<DetachProbe>(seen));
        CHECK_MSG(!seen->detached, "a layer is not detached while the host lives");
        host.RunFrames(2);
    }
    CHECK_MSG(seen->detached, "the host's destructor detaches its layers");
    CHECK_MSG(seen->entities > 0 && seen->trackerPublished, "and does it while the registry still holds the world and the contact tracker's pointer");
    restHeadlessProcess();
}

// Game code that throws when the host takes its layers down: OnDetach runs from SimulationHost's destructor, which is noexcept, so a throw there was std::terminate AFTER the
// result line had been printed (exit 134, neither 0, 1 nor 2). `kind` 0 throws a std::runtime_error, 1 an int; `calls` counts how often the host asked.
struct DetachThrower final : EngineLayer {
    DetachThrower(std::shared_ptr<int> calls, int kind) : m_calls(std::move(calls)), m_kind(kind) {}
    const char* Name() const override { return "HeadlessDetachThrower"; }
    void OnDetach(entt::registry&) override {
        ++*m_calls;
        if (m_kind == 1) throw 42;
        throw std::runtime_error("detach threw");
    }
    std::shared_ptr<int> m_calls;
    int m_kind;
};

void testALayerWhoseDetachThrowsIsExitTwoAndNeverATerminate() {
    // RunHeadless's table is whole: "every way out that is not the end of the run is 2". OnDetach is game code, so the host detaches the layers BEFORE the verdict line, inside the
    // verb's own try (SimulationHost::Detach), and a throw is `[Headless] fatal: <what>`, exit 2, no result line. The destructor then does not ask a second time, and
    // swallows what a caller that never detached would have let out (a throw out of it is std::terminate): this case would have taken the whole suite down before.
    restHeadlessProcess();
    const GameManifest manifest = editorManifest();
    {   // the host's own Detach: the caller sees the throw, the layer was asked once, and neither a second Detach nor the destructor asks again
        auto calls = std::make_shared<int>(0);
        {
            SimulationHost host(headlessOptions(kMainScene, 5), &manifest);
            host.PushLayer(std::make_unique<DetachThrower>(calls, 0));
            CHECK_EQ(host.RunFrames(2), 2);
            std::string what;
            try {
                host.Detach();
            } catch (const std::exception& error) {
                what = error.what();
            }
            CHECK_MSG(what == "detach threw", "Detach lets what OnDetach threw reach the caller: `" + what + "`");
            CHECK_EQ(*calls, 1);
            bool again = false;
            try {
                host.Detach();
            } catch (...) {
                again = true;
            }
            CHECK_MSG(!again && *calls == 1, "a second Detach does nothing (a layer that threw is not asked again)");
        }
        CHECK_MSG(*calls == 1, "and the destructor does not ask it a third time, nor lets anything out of it");
    }
    {   // a host that was never detached: the destructor detaches, a throw stops there (logged, as an error), and the process takes another host
        auto calls = std::make_shared<int>(0);
        Log::Clear();
        {
            SimulationHost host(headlessOptions(kMainScene, 5), &manifest);
            host.PushLayer(std::make_unique<DetachThrower>(calls, 1));
            host.RunFrames(2);
        }
        CHECK_MSG(*calls == 1, "a throw out of the destructor's own detaching is swallowed, once");
        CHECK_MSG(loggedExactly(Log::Level::Error, "SimulationHost", "a layer's OnDetach threw something that is not a std::exception while the host was being destroyed") == 1,
                  "and said once, as an error, by the host");
        Log::Clear();
        {
            SimulationHost host(headlessOptions(kMainScene, 5), &manifest);
            host.PushLayer(std::make_unique<DetachThrower>(calls, 0));
        }
        CHECK_MSG(loggedExactly(Log::Level::Error, "SimulationHost", "a layer's OnDetach threw while the host was being destroyed: detach threw") == 1,
                  "a std::exception is said with its what()");
        SimulationHost next(headlessOptions(kMainScene, 5), &manifest);
        CHECK_MSG(next.RunFrames(3) == 3, "and the guard was given back: the process takes another host");
    }
    restHeadlessProcess();
    for (const int kind : {0, 1}) {
        auto calls = std::make_shared<int>(0);
        const HeadlessOutcome run = runHeadlessCapturing(headlessOptions(kMainScene, 30), [&](SimulationHost& host) { host.PushLayer(std::make_unique<DetachThrower>(calls, kind)); });
        const std::string want = kind == 0 ? "[Headless] fatal: detach threw\n" : "[Headless] fatal: unknown exception\n";
        CHECK_MSG(run.code == 2 && run.err == want && run.out.find("[Headless] scene=") == std::string::npos,
                  std::string("an OnDetach that throws ") + (kind == 0 ? "a std::runtime_error" : "an int") + " is `fatal`, exit 2 and no result line\n    stdout: " + run.out + "\n    stderr: " + run.err);
        CHECK_MSG(*calls == 1, "and the layer was asked once, not again by the host's destructor");
    }
    const HeadlessOutcome fine = runHeadlessCapturing(headlessOptions(kMainScene, 30));
    CHECK_MSG(fine.code == 0 && fine.err.empty(), "the next run exits 0: " + fine.err);
    restHeadlessProcess();
}

// A layer that leaves the world different when it goes: OnDetach moves every transform. What a windowed final checkpoint holds is the world BEFORE this runs (the app's
// Finish compares before its destructor), so the hash a headless run prints must be that one.
struct DetachMovesTheWorld final : EngineLayer {
    const char* Name() const override { return "HeadlessDetachMover"; }
    void OnDetach(entt::registry& registry) override {
        for (const auto entity : registry.view<TransformComponent>()) registry.get<TransformComponent>(entity).position = glm::vec3(999.0f, 999.0f, 999.0f);
    }
};

void testTheHashOnTheResultLineIsTheWorldBeforeTheLayersDetach() {
    // THE HASH IS READ BEFORE Detach (HeadlessRun.cpp): `host.Hash()` is what a windowed run's final checkpoint holds, the world after the last frame's last phase, and a layer's
    // OnDetach is the app's teardown, which comes after the compare. A Detach moved above the hash read would print the world a layer left behind it, and nothing but the text of
    // the function and this case would say so (a layer that only LOOKS at the registry, as every other case here, leaves the hash as it was).
    restHeadlessProcess();
    const HeadlessOutcome plain = runHeadlessCapturing(headlessOptions(kMainScene, 30));
    const HeadlessOutcome moved = runHeadlessCapturing(headlessOptions(kMainScene, 30), [](SimulationHost& host) { host.PushLayer(std::make_unique<DetachMovesTheWorld>()); });
    CHECK_MSG(plain.code == 0 && moved.code == 0, "both runs reach their end: " + plain.err + moved.err);
    CHECK_MSG(!headlessField(plain.out, "hash").empty() && headlessField(plain.out, "hash") == headlessField(moved.out, "hash"),
              "a layer that moves every transform in OnDetach leaves the printed hash as the world was at the end of the last frame: " + headlessField(plain.out, "hash") + " and " +
                  headlessField(moved.out, "hash"));
    // The control: the same layer's move IS visible to the hash, so the equality above is not an accident of a hash that cannot see a transform.
    const GameManifest manifest = editorManifest();
    SimulationHost host(headlessOptions(kMainScene, 30), &manifest);
    host.RunFrames(30);
    const uint64_t before = host.Hash();
    host.PushLayer(std::make_unique<DetachMovesTheWorld>());
    host.Detach();
    CHECK_MSG(host.Hash() != before, "(the control) the same layer's OnDetach does change what the registry hashes to");
    restHeadlessProcess();
}

void testADisabledScriptNobodyRegisteredIsNotRefusedBecauseTheAppDoesNotWarnAboutIt() {
    // The refusal for "a scene that names a script nobody registered" stands where the windowed app WARNS and runs on (ScriptEngine's Update looks the name up only for an
    // ENABLED script: a disabled one is skipped before the lookup, so nothing is said). A disabled one is not refused here either: a refusal where the app says nothing is a
    // headless run that cannot start a scene the windowed app runs without a word.
    restHeadlessProcess();
    const auto sceneWith = [&](const char* file, std::initializer_list<std::pair<const char*, bool>> scripts) {
        entt::registry authored;
        for (const auto& [name, enabled] : scripts) {
            const entt::entity entity = authored.create();
            authored.emplace<TransformComponent>(entity);
            auto& script = authored.emplace<ScriptComponent>(entity);
            script.scriptName = name;
            script.isEnabled = enabled;
        }
        const fs::path scene = scratchDirectory() / file;
        CHECK_MSG(SceneSerializer::Serialize(authored, scene.string()).ok, std::string("the scene ") + file + " is written");
        return scene.string();
    };
    const HeadlessOutcome disabled = runHeadlessCapturing(headlessOptions(sceneWith("headless_disabled_unregistered.scene", {{"HeadlessNoSuchScriptDisabled", false}}), 5));
    CHECK_MSG(disabled.code == 0 && disabled.err.empty() && disabled.out.find("[Headless] scene=") != std::string::npos,
              "a disabled script that nobody registered does not stop the run\n    stdout: " + disabled.out + "\n    stderr: " + disabled.err);
    // Beside an enabled one it is the enabled one that is named, and only that one.
    const HeadlessOutcome mixed = runHeadlessCapturing(
        headlessOptions(sceneWith("headless_disabled_and_enabled.scene", {{"HeadlessNoSuchScriptDisabled", false}, {"HeadlessNoSuchScriptEnabled", true}}), 5));
    CHECK_MSG(mixed.code == 2 && mixed.err.find("'HeadlessNoSuchScriptEnabled'") != std::string::npos && mixed.err.find("HeadlessNoSuchScriptDisabled") == std::string::npos,
              "an enabled one beside it is refused, and the refusal names that one alone: " + mixed.err);
    // A name once is said once: the sentence does not repeat a lone name in a list of the names the scene has.
    CHECK_MSG(mixed.err.find("the scene names") == std::string::npos, "and a lone name is not repeated in a list: " + mixed.err);
    restHeadlessProcess();
}

void testAScriptOnASwitchedOffEntityNobodyRegisteredIsNotRefusedEither() {
    // The same rule as a disabled script, for the same reason (card S5, review finding): ScriptEngine::Update skips an entity that is switched off
    // BEFORE it looks the script's name up, so the windowed app says nothing about an unregistered script on one, and a headless refusal where the app is
    // silent would stop a scene the app runs without a word. The entity is inactive by its own flag, and (the second scene) by its parent's.
    restHeadlessProcess();
    const auto sceneWith = [&](const char* file, bool parentOff, bool childOff, bool sceneNamesIt) {
        entt::registry authored;
        const entt::entity parent = authored.create();
        authored.emplace<TransformComponent>(parent);
        if (parentOff) authored.emplace<InactiveComponent>(parent);
        const entt::entity entity = authored.create();
        authored.emplace<TransformComponent>(entity);
        authored.emplace<HierarchyComponent>(entity, parent);
        auto& script = authored.emplace<ScriptComponent>(entity);
        script.scriptName = sceneNamesIt ? "HeadlessNoSuchScriptSwitchedOff" : "";
        if (childOff) authored.emplace<InactiveComponent>(entity);
        const fs::path scene = scratchDirectory() / file;
        CHECK_MSG(SceneSerializer::Serialize(authored, scene.string()).ok, std::string("the scene ") + file + " is written");
        return scene.string();
    };
    const HeadlessOutcome ownFlag = runHeadlessCapturing(headlessOptions(sceneWith("headless_inactive_unregistered.scene", false, true, true), 5));
    CHECK_MSG(ownFlag.code == 0 && ownFlag.err.empty() && ownFlag.out.find("[Headless] scene=") != std::string::npos,
              "an unregistered script on an entity that is switched off does not stop the run\n    stdout: " + ownFlag.out + "\n    stderr: " + ownFlag.err);
    const HeadlessOutcome parentFlag = runHeadlessCapturing(headlessOptions(sceneWith("headless_inactive_parent_unregistered.scene", true, false, true), 5));
    CHECK_MSG(parentFlag.code == 0 && parentFlag.err.empty() && parentFlag.out.find("[Headless] scene=") != std::string::npos,
              "nor does one on an entity that hangs from a switched-off parent\n    stdout: " + parentFlag.out + "\n    stderr: " + parentFlag.err);
    // The control: the same entity with nothing switched off IS refused, so the two passes above prove the skip and not a scene that never reached the check.
    const HeadlessOutcome active = runHeadlessCapturing(headlessOptions(sceneWith("headless_active_unregistered.scene", false, false, true), 5));
    CHECK_MSG(active.code == 2 && active.err.find("No script named 'HeadlessNoSuchScriptSwitchedOff'") != std::string::npos,
              "(the control) the same script on an entity that is on is refused, as ever\n    stdout: " + active.out + "\n    stderr: " + active.err);
    restHeadlessProcess();
}

// --fail-on-ensure (S29): a failed ENSURE fails a headless run only when asked to. The harness counts a failed ENSURE as a failure of this suite, so the case
// installs a handler of its own while it provokes one.
struct EnsureFromUpdate final : EngineLayer {
    const char* Name() const override { return "EnsureFromUpdate"; }
    void OnUpdate(entt::registry&, float) override { (void)SUPERSONIC_ENSURE(!"provoked by the suite"); }
};

// A packaged game loads the script plugin only when its manifest asks (S30). The refusal of a scene whose scripts are not registered says which key is missing, plugin
// beside the test or not; with the key the same game runs its plugin's scripts.
void testAGameLoadsTheScriptPluginOnlyWhenItsManifestAsks() {
    GameManifest game = editorManifest();
    game.isGame = true;
    game.title = "script plugin";
    constexpr const char* kWalk = "assets/scenes/RandomWalk.scene";
    const HeadlessOutcome refused = runHeadlessCapturing(headlessOptions(kWalk, 5), {}, &game);
    CHECK_MSG(refused.code == 2 && refused.err.find("No script named '") != std::string::npos, "a game that does not ask runs no plugin script, and is refused: " + refused.err);
    CHECK_MSG(refused.err.find("\"ScriptPlugin\": true") != std::string::npos, "and is told what its game.manifest needs: " + refused.err);

    if (!pluginBesideTheTest()) {
        ::test::notChecked("a game asking for the plugin needs GameScripts beside the test binary");
        return;
    }
    ++g_pluginCasesRun;
    game.scriptPlugin = true;
    const HeadlessOutcome ran = runHeadlessCapturing(headlessOptions(kWalk, 5), {}, &game);
    CHECK_MSG(ran.code == 0 && ran.out.find("result=ok") != std::string::npos, "a game that asks loads it and runs: " + ran.err);
}

void testAFailedEnsureFailsAHeadlessRunOnlyWhenAskedTo() {
    const Assert::Handler harness = Assert::SetHandler([](const Assert::Failure&) {});
    const HeadlessAttach failing = [](SimulationHost& host) { host.PushLayer(std::make_unique<EnsureFromUpdate>()); };
    LaunchOptions options = headlessOptions(kMainScene, 5);
    const HeadlessOutcome tolerant = runHeadlessCapturing(options, failing);
    CHECK_MSG(tolerant.code == 0, "without the flag a failed ensure changes no exit status: " + tolerant.err);
    options.failOnEnsure = true;
    const HeadlessOutcome strict = runHeadlessCapturing(options, failing);
    CHECK_EQ(strict.code, 1);
    CHECK_MSG(strict.out.find("result=ok") != std::string::npos, "the result line keeps its words: " + strict.out);
    CHECK_MSG(strict.err.find("--fail-on-ensure") != std::string::npos, "and stderr says why: " + strict.err);
    // Only a rise during the run counts: the failures of the runs before do not fail this one.
    const HeadlessOutcome clean = runHeadlessCapturing(options);
    CHECK_MSG(clean.code == 0, "a run with no failure is not failed: " + clean.err);
    Assert::SetHandler(harness);
}

void testAStepThatTheParserWouldRefuseIsRefusedByTheHost() {
    // A caller that builds LaunchOptions without the parser gets the parser's rule from the host: a step that is set is in (0, 1] seconds, and 0 is "none given" (1/60). An
    // infinite step is fed to a frame as 0 s (RunFrame says so), so no tick ever runs: with a replay and no --frames the run never ends, and nothing is paused for the stall guard
    // to see (found by a probe that was killed after eight seconds).
    restHeadlessProcess();
    const auto refusedStep = [&](const char* what, float step) {
        LaunchOptions options = headlessOptions(kMainScene, 5);
        options.fixedDelta = step;
        const HeadlessOutcome run = runHeadlessCapturing(options);
        CHECK_MSG(run.code == 2 && run.err.rfind("[Headless] ", 0) == 0 && run.err.find("--fixed-step wants a step in (0, 1] seconds") != std::string::npos &&
                      run.out.find("[Headless] scene=") == std::string::npos,
                  std::string(what) + " is refused with the parser's words, exit 2 and no result line\n    stdout: " + run.out + "\n    stderr: " + run.err);
        CHECK_MSG(std::count(run.err.begin(), run.err.end(), '\n') == 1, std::string(what) + ": exactly one line on stderr: " + run.err);
    };
    refusedStep("an infinite step", std::numeric_limits<float>::infinity());
    refusedStep("a NaN step", std::numeric_limits<float>::quiet_NaN());
    refusedStep("a negative step", -0.5f);
    refusedStep("a step above a second", 2.0f);
    // It says what it was handed, in the C locale whatever the global one is (a game that sets one must still get one sentence a script can read).
    const auto saidFor = [&](float step) {
        LaunchOptions options = headlessOptions(kMainScene, 5);
        options.fixedDelta = step;
        return runHeadlessCapturing(options).err;
    };
    CHECK_MSG(saidFor(std::numeric_limits<float>::infinity()).find(", got inf") != std::string::npos, "an infinite step is said as `got inf`");
    CHECK_MSG(saidFor(2.0f).find(", got 2\n") != std::string::npos, "and a step of two as `got 2`");
    {
        struct CommaPunct : std::numpunct<char> {
            char do_decimal_point() const override { return ','; }
        };
        const std::locale before = std::locale::global(std::locale(std::locale::classic(), new CommaPunct));
        const std::string said = saidFor(-0.5f);
        std::locale::global(before);
        CHECK_MSG(said.find(", got -0.5\n") != std::string::npos, "and in the classic locale, not the global one's comma: " + said);
    }
    {   // the endless case itself: a replay and no frames. Refused before anything runs, so there is no loop to hang in.
        const HeadlessOutcome recorded = [&]() {
            LaunchOptions options = headlessOptions(kMainScene, 30);
            options.recordPath = (scratchDirectory() / "headless_step_refusal.replay").string();
            return runHeadlessCapturing(options);
        }();
        CHECK_MSG(recorded.code == 0, "the recording this leg replays is made: " + recorded.err);
        LaunchOptions options = headlessOptions(kMainScene, 0);
        options.replayPath = (scratchDirectory() / "headless_step_refusal.replay").string();
        options.fixedDelta = std::numeric_limits<float>::infinity();
        const HeadlessOutcome run = runHeadlessCapturing(options);
        CHECK_MSG(run.code == 2 && run.err.find("--fixed-step wants a step in (0, 1] seconds") != std::string::npos, "an infinite step with a replay and no --frames returns, exit 2: " + run.err);
    }
    // The edges that ARE steps: one second, a tiny one, and none given.
    for (const float step : {1.0f, 0.001f}) {
        const HeadlessOutcome run = runHeadlessCapturing(headlessOptions(kMainScene, 2, step));
        CHECK_MSG(run.code == 0, "a step of " + std::to_string(step) + " is taken: " + run.err);
    }
    LaunchOptions none = headlessOptions(kMainScene, 2);
    none.fixedDelta = 0.0f;
    const HeadlessOutcome unset = runHeadlessCapturing(none);
    CHECK_MSG(unset.code == 0 && headlessField(unset.out, "step") == "0.0166666675", "no step given is 1/60: " + unset.out + unset.err);
    restHeadlessProcess();
}

void testRunHeadlessResetsNoProcessGlobalAndAQuitLatchedBeforeItIsHonoured() {
    // RunHeadless is the verb a game's main calls, and like the host's constructor it resets nothing the process owns: the quit latch (Application), the Input statics, the script
    // registry. A quit latched before it runs is therefore a run of no frames that ends `short`, loudly (exit 1 and a line that says where it was ended): the second of two runs in one
    // process after a run a layer ended by a quit, which a caller clears between (ClearQuitRequest) as the cases here do.
    restHeadlessProcess();
    Application::RequestQuit();
    std::ostringstream out;
    std::ostringstream err;
    const GameManifest manifest = editorManifest();
    const int code = RunHeadless(headlessOptions(kMainScene, 20), &manifest, {}, HeadlessStreams{&out, &err});
    CHECK_MSG(code == 1 && headlessField(out.str(), "frames") == "0" && headlessField(out.str(), "result") == "short" && err.str().find("ended by a quit at frame 0") != std::string::npos,
              "a latch set before the run ends it at frame 0 as `short`, and says so\n    stdout: " + out.str() + "\n    stderr: " + err.str());
    CHECK_MSG(Application::QuitRequested(), "and the run did not clear it: that is the caller's");
    Input::IgnoreLiveDevices(false);
    restHeadlessProcess();
    const HeadlessOutcome after = runHeadlessCapturing(headlessOptions(kMainScene, 20));
    CHECK_MSG(after.code == 0 && headlessField(after.out, "frames") == "20", "cleared, the next run goes the whole way: " + after.out + after.err);
}

void testAGameManifestStartsItsOwnSceneAndAnchorsItsAssetsAndTheBuiltInsAreRegistered() {
    // A GAME (`isGame`) needs no --scene: the manifest names the one it starts in, and the host anchors the asset root (the working directory holds assets/shaders here, so it stays
    // where it is and says so, once, in the host's own category), and registers the built-in scripts (a second registration of a name is said as a replacement, which is how an in-process
    // suite sees it).
    restHeadlessProcess();
    GameManifest game = editorManifest();
    game.isGame = true;
    game.startupScene = kMainScene;
    LaunchOptions options = headlessOptions("", 60);
    Log::Clear();
    std::ostringstream out;
    std::ostringstream err;
    const int code = RunHeadless(options, &game, {}, HeadlessStreams{&out, &err});
    CHECK_MSG(code == 0 && headlessField(out.str(), "scene") == kMainScene && headlessField(out.str(), "ticks") == "60", "the manifest's scene is run: " + out.str() + err.str());
    CHECK_MSG(headlessField(out.str(), "hash") == "d6a63d7ced40b341", "to MainScene's checkpoint at tick 60 (a game starts from a fresh registry, as the pins were held to): " + out.str());
    int anchored = 0;
    int builtIns = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.category == "SimulationHost" && entry.message.find("they resolve from") != std::string::npos) ++anchored;
        if (entry.category == "ScriptRegistry" && entry.message.find("RotatorScript") != std::string::npos) ++builtIns;
    }
    CHECK_MSG(anchored == 1, "the asset root is anchored once and said once, by the branch that applies: " + std::to_string(anchored));
    CHECK_MSG(builtIns >= 1, "the built-in scripts are registered by the host: " + std::to_string(builtIns));
    restHeadlessProcess();
}

// A scripted entity over a rigged mesh, which the ABI's animation block reads an AnimatorComponent of. The windowed app's per-frame animation system makes that component; a
// headless run never runs it.
void headlessAnimationProbeScript(SupersonicScriptContext* context) {
    // The script asks the engine to play a clip, then whether it is playing, and writes the answer where the case can read it: position.x is 1 when the
    // engine says the clip is playing.
    context->animation->play(context->animation->opaque, context->entityId, "Run");
    context->position[0] = context->animation->isPlaying(context->animation->opaque, context->entityId, "Run") != 0 ? 1.0f : 0.0f;
}

void testTheAnimationAbiIsAbsentHeadless() {
    // THE SCRIPT ABI'S ANIMATION BLOCK is presentation-dependent: `play` and `isPlaying` read an AnimatorComponent that the per-frame animation system makes for a rigged
    // mesh (AnimationSystem::SyncSkeletons), which a host with no animation library never runs. Headless, `play` does nothing and `isPlaying` answers 0, and StateHash folds no
    // animator, so a script that branches on it and writes hashed state drifts headless only. The contract says so; this measures it. THE CONTROL: the same script over the
    // same rigged world, with the animation system run once as the windowed frame runs it, reads 1, so a 0 is "absent" and not a broken probe.
    ScriptRegistry::Get().Register("HeadlessAnimationProbe", &headlessAnimationProbeScript, ScriptRegistry::Origin::BuiltIn);
    const fs::path scene = scratchDirectory() / "headless_animation.scene";
    {
        entt::registry authored;
        const entt::entity entity = authored.create();
        authored.emplace<TagComponent>(entity).tag = "Rigged";
        authored.emplace<TransformComponent>(entity);
        authored.emplace<MeshComponent>(entity).filePath = "assets/models/bender.gltf";
        authored.emplace<ScriptComponent>(entity).scriptName = "HeadlessAnimationProbe";
        CHECK_MSG(SceneSerializer::Serialize(authored, scene.string()).ok, "the scene is written");
    }
    const GameManifest manifest = editorManifest();
    const auto positionX = [](SimulationHost& host) {
        const entt::entity scripted = host.Registry().view<ScriptComponent>().front();
        return scripted == entt::null ? -1.0f : host.Registry().get<TransformComponent>(scripted).position.x;
    };
    const auto animators = [](SimulationHost& host) {
        size_t count = 0;
        for ([[maybe_unused]] const auto entity : host.Registry().view<AnimatorComponent>()) ++count;
        return count;
    };
    restHeadlessProcess();
    {
        SimulationHost host(headlessOptions(scene.string(), 10), &manifest);
        host.RunFrames(10);
        CHECK_MSG(positionX(host) == 0.0f, "headless: the clip the script asked for is not playing");
        CHECK_MSG(animators(host) == 0, "and nothing made an animator for the rigged mesh: the animation system does not run");
    }
    restHeadlessProcess();
    {
        SimulationHost host(headlessOptions(scene.string(), 10), &manifest);
        AnimationLibrary library;
        AnimationSystem::SyncSkeletons(host.Registry(), library);
        CHECK_MSG(animators(host) == 1, "(the control) the animation system's sync, run once as the windowed frame runs it, makes the animator for the rigged mesh");
        host.RunFrames(10);
        CHECK_MSG(positionX(host) == 1.0f, "(the control) and then the same script reads 1");
    }
    restHeadlessProcess();
}

void testTheHullColliderLoadsTheSameHeadless() {
    // K21 IN UNIT FORM. A hull collider is loaded from INSIDE a tick (ConvexHullCache::For(registry).Get(...) from PhysicsSystem::Update), through the glTF loader's
    // tangent generation, which dispatches per-vertex jobs. The windowed app has the job system's workers; a headless host starts none, so Dispatch runs inline. The same world,
    // run with a pool up and with none, ends in the same hash.
    //
    // WHAT THIS CASE DOES NOT HOLD (the C6 review): that a pool changes no byte of a tangent. The model (assets/models/monument.gltf) has 48 vertices, which is ONE group of
    // the 2048 computeTangents hands Dispatch, and a dispatch of one group runs inline even with a pool up (JobSystem::Dispatch), so the two runs below execute the same
    // code on the same thread; and the collider reads vertex POSITIONS alone, so its hash could not see a tangent in any case. What this case holds is that a hull collider
    // loaded inside a tick WORKS in a host with no job system and gives the world the windowed app's pool gives. The pool-versus-inline bytes of a tangent over a mesh of
    // several groups are test_meshgen's testLargeMeshIsIdenticalWithAndWithoutWorkers (16,384 vertices, eight groups, tangents compared).
    restHeadlessProcess();
    const GameManifest manifest = editorManifest();
    const std::string scene = "tests/smoke/driver_hull.scene";
    CHECK_MSG(!JobSystem::IsInitialized(), "(the premise) this suite runs with no job system, as a headless host does");
    uint64_t inlineHash = 0;
    {
        SimulationHost host(headlessOptions(scene, 120), &manifest);
        CHECK_EQ(host.RunFrames(120), 120);
        inlineHash = host.Hash();
    }
    restHeadlessProcess();
    uint64_t pooledHash = 0;
    JobSystem::Initialize(4);
    CHECK_MSG(JobSystem::IsInitialized(), "(the control) a pool is up for the second run");
    {
        SimulationHost host(headlessOptions(scene, 120), &manifest);
        host.RunFrames(120);
        pooledHash = host.Hash();
    }
    JobSystem::Shutdown();
    restHeadlessProcess();
    CHECK_MSG(inlineHash != 0 && inlineHash == pooledHash, "the hull world ends in one hash with no pool and with four workers: " + std::to_string(inlineHash) + " and " + std::to_string(pooledHash));
}

void testTheHostWritesNothingBesideThePlugin() {
    // THE PLUGIN IS LOADED IN PLACE: opened from its own path, with no shadow copy beside it (so two headless processes started together beside one plugin share no file
    // name, and a read-only plugin folder loads), and nothing deleted at the end. Needs a plugin beside this test binary; without one it says NOT CHECKED.
    if (!pluginBesideTheTest()) {
        ::test::notChecked("the script plugin is not beside this test binary, so the host's load in place was not run");
        return;
    }
    ++g_pluginCasesRun;
    const fs::path plugin = ScriptPluginPath();
    const fs::path folder = plugin.parent_path().empty() ? fs::path(".") : plugin.parent_path();
    // Only the names that begin with the plugin's own stem are listed: a copy the host would make is `<stem>.loaded<serial><ext>` or `<stem>...staged`, and the folder is
    // the test binaries' folder, where the suites that run beside this one under `ctest -j` keep temporary files of their own (a tree-prefab or a query suite writing and
    // removing an OBJ) which would otherwise change the listing between its two reads and fail this case for a reason that is not the host's.
    const std::string stem = plugin.stem().string();
    const auto listing = [&]() {
        std::vector<std::string> names;
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(folder, ec)) {
            const std::string name = entry.path().filename().string();
            if (name.compare(0, stem.size(), stem) == 0) names.push_back(name);
        }
        std::sort(names.begin(), names.end());
        return names;
    };
    const auto before = listing();
    const auto writeTime = fs::last_write_time(plugin);
    restHeadlessProcess();
    {
        const GameManifest manifest = editorManifest();
        SimulationHost host(headlessOptions("assets/scenes/TimeStutter.scene", 30), &manifest);
        CHECK_MSG(ScriptRegistry::Get().Find("TimeStutterScript") != nullptr, "the plugin's scripts are registered");
        CHECK_MSG(listing() == before, "the folder holds exactly what it did: no `.loaded` copy, no `.staged` one");
        host.RunFrames(30);
    }
    restHeadlessProcess();
    CHECK_MSG(ScriptRegistry::Get().Find("TimeStutterScript") == nullptr, "the host takes the plugin's scripts with it when it goes");
    CHECK_MSG(listing() == before && fs::exists(plugin) && fs::last_write_time(plugin) == writeTime, "and the plugin is where it was, untouched, and the folder as it was");
}

void testThePluginCasesRanWhereAPluginIsBesideTheTest() {
    // A case that needs the plugin and finds none says NOT CHECKED and runs nothing, which is a leg not run and never a pass; one that was dropped from the list says nothing at
    // all. Where a plugin sits beside this binary (the build puts one there for the trace host) both ran, and where none does neither did: any other count is a case lost.
    CHECK_MSG(g_pluginCasesRun == (pluginBesideTheTest() ? kPluginCases : 0),
              "the cases that need the script plugin ran " + std::to_string(g_pluginCasesRun) + " time(s) (" + std::to_string(pluginBesideTheTest() ? kPluginCases : 0) +
                  " are expected in this tree: a case was dropped from the list)");
}

void testTheScenesSolverRateSplitsTheTickInTheDriverAndInTheHeadlessHost() {
    // S32: the solver's step rate is a setting of the scene (PhysicsSettings::solver.stepHz), applied where the physics step is computed, in
    // SimulationDriver::Simulate, so that the windowed app and the headless host (which share it) both get it. A falling ball with nothing to hit
    // is where `substeps` solver steps of tick / substeps put it whatever else happens, and a reference registry stepped by the solver alone says
    // where it must be: bit for bit. (Gravity makes the substep count visible: two half-steps do not fall as one step does.)
    struct Result {
        uint64_t ticks{0};
        std::vector<uint32_t> world;
        std::vector<uint32_t> reference;
        float y{0.0f};
    };
    const auto bits = [](entt::registry& registry, entt::entity ball) {
        const auto& transform = registry.get<TransformComponent>(ball);
        const auto& body = registry.get<RigidBodyComponent>(ball);
        return std::vector<uint32_t>{Trace::FloatBits(transform.position.x), Trace::FloatBits(transform.position.y), Trace::FloatBits(body.velocity.y)};
    };
    // `substeps` is the solver steps the tick must take, of tickLength / substeps each.
    const auto run = [&](float stepHz, float clockStep, float tickLength, int substeps, int frames) {
        restInput();
        Result result;
        DriverWorld w;
        const PassingWorld world = startPassingWorld(w, -3.0f, 3.0f);
        w.registry.get<RigidBodyComponent>(world.ball).useGravity = true;
        PhysicsSettings settings;
        settings.solver.stepHz = stepHz;
        w.registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
        auto& clock = w.registry.ctx().contains<SimulationClock>() ? w.registry.ctx().get<SimulationClock>() : w.registry.ctx().emplace<SimulationClock>();
        clock.fixedDelta = clockStep;
        legacy::FrameIn in;
        in.deltaTime = clockStep;
        for (int frame = 0; frame < frames; ++frame) appFrame(w, in);
        result.ticks = clockTick(w.registry);
        result.world = bits(w.registry, world.ball);
        result.y = w.registry.get<TransformComponent>(world.ball).position.y;
        entt::registry reference;
        const PassingWorld referenceWorld = buildPassingWorld(reference, -3.0f, 3.0f);
        reference.get<RigidBodyComponent>(referenceWorld.ball).useGravity = true;
        const float solverStep = tickLength / static_cast<float>(substeps);
        for (uint64_t tick = 0; tick < result.ticks; ++tick) {
            for (int step = 0; step < substeps; ++step) PhysicsSystem::Update(reference, solverStep);
        }
        result.reference = bits(reference, referenceWorld.ball);
        restInput();
        return result;
    };
    const float sixtieth = 1.0f / 60.0f;

    const Result at60 = run(60.0f, sixtieth, sixtieth, 1, 30);
    CHECK_MSG(at60.ticks == 30 && at60.world == at60.reference, "at the default 60 Hz a 60 Hz tick is one solver step of 1/60 (the world is the reference's, every bit)");
    const Result at120 = run(120.0f, sixtieth, sixtieth, 2, 30);
    CHECK_MSG(at120.ticks == 30 && at120.world == at120.reference, "at 120 Hz it is two steps of 1/120");
    CHECK_MSG(at120.world != at60.world, "and that is not the world of one step of 1/60 (the premise: the rate reaches the solver)");
    const Result at90 = run(90.0f, sixtieth, sixtieth, 2, 30);
    CHECK_MSG(at90.world == at90.reference && at90.world == at120.world, "90 Hz under a 60 Hz tick rounds to two steps and is the 120 Hz world");
    const Result slow = run(30.0f, sixtieth, sixtieth, 1, 30);
    CHECK_MSG(slow.world == at60.world, "a rate below the tick's own is still one step of the tick: it cannot make the solver slower than the game");
    const Result twenty = run(120.0f, 0.05f, 0.05f, 6, 30);
    CHECK_MSG(twenty.ticks == 30 && twenty.world == twenty.reference, "a 20 Hz tick at 120 Hz is six steps of 1/120");
    const Result twentyDefault = run(60.0f, 0.05f, 0.05f, 3, 30);
    CHECK_MSG(twentyDefault.world == twentyDefault.reference && twentyDefault.world != twenty.world, "and at the default it is the three 1/60 steps it always was");
    const Result broken = run(std::numeric_limits<float>::quiet_NaN(), sixtieth, sixtieth, 1, 30);
    CHECK_MSG(broken.ticks == 30 && broken.world == at60.world, "a NaN rate is 60 Hz");
    const Result absurd = run(1.0e9f, sixtieth, sixtieth, 8, 30);
    CHECK_MSG(absurd.world == absurd.reference, "and an absurd one is the 480 Hz ceiling: eight steps");

    // THE HEADLESS HOST. A scene file carries the rate (the key is StepHz), the host loads it and runs the same tick, and the ball is where the
    // reference registry loaded from the same file and stepped by the solver alone puts it.
    restHeadlessProcess();
    const fs::path scenePath = scratchDirectory() / "solver_rate.scene";
    const auto write = [&](float stepHz) {
        entt::registry source;
        const auto ball = source.create();
        source.emplace<TagComponent>(ball, "ball");
        source.emplace<TransformComponent>(ball).position = glm::vec3(0.0f, 20.0f, 0.0f);
        source.emplace<RigidBodyComponent>(ball).allowSleep = false;
        PhysicsSettings settings;
        settings.solver.stepHz = stepHz;
        source.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
        return SceneSerializer::Serialize(source, scenePath.string()).ok;
    };
    const auto hostRun = [&](float stepHz, int substeps) {
        Result result;
        CHECK_MSG(write(stepHz), "the scene is written");
        const GameManifest manifest = editorManifest();
        SimulationHost host(headlessOptions(scenePath.string(), 30), &manifest);
        CHECK_EQ(host.RunFrames(30), 30);
        result.ticks = host.Tick();
        entt::entity ball = entt::null;
        for (const auto entity : host.Registry().view<RigidBodyComponent>()) ball = entity;
        if (ball != entt::null) result.world = bits(host.Registry(), ball);
        entt::registry reference;
        CHECK(SceneSerializer::Deserialize(reference, scenePath.string()).ok);
        entt::entity referenceBall = entt::null;
        for (const auto entity : reference.view<RigidBodyComponent>()) referenceBall = entity;
        const float solverStep = sixtieth / static_cast<float>(substeps);
        for (uint64_t tick = 0; tick < result.ticks; ++tick) {
            for (int step = 0; step < substeps; ++step) PhysicsSystem::Update(reference, solverStep);
        }
        if (referenceBall != entt::null) result.reference = bits(reference, referenceBall);
        return result;
    };
    const Result headless60 = hostRun(60.0f, 1);
    const Result headless120 = hostRun(120.0f, 2);
    restHeadlessProcess();
    std::error_code ec;
    fs::remove(scenePath, ec);
    CHECK_MSG(!headless60.world.empty() && headless60.ticks == 30 && headless60.world == headless60.reference, "headless at the default: one 1/60 step a tick, the reference's world");
    CHECK_MSG(!headless120.world.empty() && headless120.world == headless120.reference, "headless with StepHz 120 in the scene: two 1/120 steps a tick, the reference's world");
    CHECK_MSG(headless120.world != headless60.world, "and that is not the 60 Hz world (the scene's rate reached the host's physics step)");
}

// Game code assigning the solver's rate from inside a tick, as a layer's OnFixedUpdate does: the clock is already advanced when a layer runs, so
// the tick it names is the one that has just been simulated.
struct RateFromTick final : EngineLayer {
    uint64_t at;
    float hz;
    RateFromTick(uint64_t tick, float rate) : at(tick), hz(rate) {}
    const char* Name() const override { return "RateFromTick"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const auto* clock = registry.ctx().find<SimulationClock>();
        auto* settings = registry.ctx().find<PhysicsSettings>();
        if (clock != nullptr && settings != nullptr && clock->tick == at) settings->solver.stepHz = hz;
    }
};

void testASolverRateSetInsideATickAppliesFromTheNextTickWhateverTheFrameHolds() {
    // S32 REVIEW. The solver's plan (how many steps a tick takes, and how long each is) is read from the settings in the registry's context
    // EVERY TICK, right before the solver, and not once at the top of the frame. Read once a frame, a rate that game code assigned in tick k took
    // effect at the next FRAME, so tick k+1 was stepped at the old rate when it fell in the same frame as k and at the new one when it opened the
    // next: the physics of a tick was a function of how many ticks the frame happened to hold, which is the leak this repository treats as a
    // bug (a replay records ticks and not frames, so a replay at another cadence would diverge). The same six ticks, grouped into frames of 1, 2
    // and 3 (a frame runs five ticks at most, so six in one frame is not a grouping the pacer allows), must be one world, and it must be the world of a reference registry stepped by the solver alone: ticks up to the one that wrote
    // the rate at 60 Hz (one step of 1/60) and the ticks after it at 120 Hz (two steps of 1/120). Two ticks (1 and 3) are written from, one
    // at the end of a frame of two and one at its start.
    const float sixtieth = 1.0f / 60.0f;
    const auto bits = [](entt::registry& registry, entt::entity ball) {
        const auto& transform = registry.get<TransformComponent>(ball);
        const auto& body = registry.get<RigidBodyComponent>(ball);
        return std::vector<uint32_t>{Trace::FloatBits(transform.position.x), Trace::FloatBits(transform.position.y), Trace::FloatBits(body.velocity.y)};
    };
    constexpr int kTicks = 6;
    struct Result {
        uint64_t ticks{0};
        std::vector<uint32_t> world;
    };
    const auto run = [&](int ticksPerFrame, uint64_t writeAt) {
        restInput();
        Result result;
        DriverWorld w;
        const PassingWorld world = startPassingWorld(w, -3.0f, 3.0f);
        w.registry.get<RigidBodyComponent>(world.ball).useGravity = true;
        w.registry.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});
        auto& clock = w.registry.ctx().contains<SimulationClock>() ? w.registry.ctx().get<SimulationClock>() : w.registry.ctx().emplace<SimulationClock>();
        clock.fixedDelta = sixtieth;
        w.layers.Push(std::make_unique<RateFromTick>(writeAt, 120.0f), w.registry);
        legacy::FrameIn in;
        in.deltaTime = sixtieth * static_cast<float>(ticksPerFrame);
        for (int frame = 0; frame < kTicks / ticksPerFrame; ++frame) appFrame(w, in);
        result.ticks = clockTick(w.registry);
        result.world = bits(w.registry, world.ball);
        restInput();
        return result;
    };
    // Where six ticks put the ball when the rate is 60 Hz up to tick `writeAt` and 120 Hz after it (kTicks: 60 Hz throughout).
    const auto reference = [&](uint64_t writeAt) {
        entt::registry registry;
        const PassingWorld world = buildPassingWorld(registry, -3.0f, 3.0f);
        registry.get<RigidBodyComponent>(world.ball).useGravity = true;
        for (uint64_t tick = 1; tick <= kTicks; ++tick) {
            const int steps = tick <= writeAt ? 1 : 2;
            for (int step = 0; step < steps; ++step) PhysicsSystem::Update(registry, sixtieth / static_cast<float>(steps));
        }
        return bits(registry, world.ball);
    };
    const std::vector<uint32_t> never = reference(kTicks);
    for (const uint64_t writeAt : {uint64_t{1}, uint64_t{3}}) {
        const std::vector<uint32_t> expected = reference(writeAt);
        CHECK_MSG(expected != never, "(the premise) a rate written in tick " + std::to_string(writeAt) + " changes the world: two steps of 1/120 do not fall as one of 1/60 does");
        for (const int ticksPerFrame : {1, 2, 3}) {
            const Result result = run(ticksPerFrame, writeAt);
            CHECK_MSG(result.ticks == kTicks, "(the premise) " + std::to_string(ticksPerFrame) + " tick(s) a frame is " + std::to_string(kTicks) + " ticks in all (" + std::to_string(result.ticks) + ")");
            CHECK_MSG(result.world == expected, "a rate written in tick " + std::to_string(writeAt) + " applies from the next tick whether the frame holds " + std::to_string(ticksPerFrame) +
                                                    " tick(s) or not: the world is the reference's, every bit");
        }
    }
}

} // namespace

namespace {

// The driver-only cases and the source-text cases are not worlds, so g_worldsCompared cannot count them: a case dropped from the list
// below would simply not run, and the suite would still pass. They are counted by the checks they make instead (the harness's own
// counter), each against the number they made when the case was last edited: a floor, so a check added raises nothing until the number here
// is raised with it (EXACTLY: a floor with room under it lets a small case fall out of the list unseen; at the tip the review read, the two
// numbers were the counts to the check, 534 and 133, which `floors-at-the-review-tip.txt` of the fix pass measured), and a case taken
// out of the list fails it by name. 565 and 155 were the C4 fix pass's: the delta case added 31 to the first, the depth checks, the sprite
// uv omission and the UI pass's call 22 to the second. 614 and 177 are C5's: the three startup cases (PublishContext, the frame's close, LoadStartupWorld) add 49 to
// the first, and the constructor's order case (with the moved texts) adds 22 to the second. 616 is C5's fix pass: the plugin path's case was in neither list (how many of
// its legs a tree lets it reach depends on whether the build put a plugin beside the test binary, so its checks were 2 in a whole tree and 5 in one with none, and no floor
// could count them), and dropping its call from runTests() failed nothing; it now reports its legs in one check, makes two checks in every tree, and joins this list.
// C6 raises the source-text floor to 190 with its first commit (the app's refusal as the constructor's first statement, 6 checks, and the end-of-replay rule's one site, 7), and the
// driver-only floor to 734 (740 with the stalled-replay case, C6's third commit, and 750 with the case of RunFrames and RunUntil and the died-leaves-no-recording leg, C6's fourth) and the source-text floor to 225 with the host: the headless cases add 118 driver-only checks (the two that need the plugin are outside it, whose counts
// depend on the tree, and testThePluginCasesRanWhereAPluginIsBesideTheTest holds that each ran where it could) and the constructor's order, the loop's shape, the destructor and PushLayer add 35. The statement sweep of the host's own functions then showed five statements that nothing held, and the cases that hold them raise the driver-only floor to 772 (the other floor stays 225: none is a source-text case): the default input bindings and the built-in scripts being there after the constructor, a record path in folders that are not there yet, two scripts that are not registered named once each and in order, the layers detaching while the registry still holds the world, and a game manifest starting its own scene with the asset root anchored once and said once, and a recording that cannot be written when the run ends (exit 2, no result line). C6's fix pass raises them to 813 and 226 (both still EXACT: a floor of one more fails each, as the pass's control showed): a layer whose OnDetach throws, a disabled script nobody registered, a step the parser would refuse, a quit latched before the run and the hash read before the layers detach add 36 to the first, and the checks the statement sweep of the new statements asked for (what the destructor logs, the number in the step's refusal and the locale it is said in) 5 more, and the destructor's pin, now two (the destructor and Detach), 1 to the second.
// S32 raises the driver-only floor from 813 to 831 (the case of the scene's solver rate in the driver and in the headless host: 18 checks) and the source-text floor from 226 to 228 (the substep
// statements are three `has` lines where they were two, and one check that the driver no longer divides by the constant), and the suite's own floor from 1774 to 1794: the count in a tree with no plugin
// beside the binary (1808 where there is one).
// The S32 review raises the driver-only floor from 831 to 845 (the case of a solver rate written from inside a tick: 14 checks) and the suite's own from 1794 to 1808 (1822 where there is a plugin).
// S1 (the tracker above the layers, the approaching list, the pair rule's driver cases) took the suite to 1818 checks with no plugin beside the binary (1832 with one) and left its floor at 1808; its review pass
// (the approach memory's tick length, the load boundary, the world whose hash reads every field of every event) makes it 1859 with none (1873 with one) and the floor is that: 1808 to 1859. The driver-only and source-text floors
// are unmoved (the new cases stand before the driver-only ones in runTests, and the one marker that changed is a changed string, not a new check).
// S5's fix pass raised the driver-only floor from 813 to 819 on its own branch (and so the integrated one from 845 to 851): the case of a script on a switched-off entity that nobody registered (three scenes written, three
// outcomes read) adds six, and the source-text floor stays 226 (its row joins the constructor's order list, which is one case).
// At the integration of Wave 1's first lanes the driver-only count was MEASURED: 893 in lane A's tree (S32 and S1) against a floor of 845, and 899 in the tree with S5's six on top; the floor is that, 851 to 899.
// S1's note said its new cases stand before the driver-only ones in runTests; they stand after the marker, inside the window, and its floor was left 48 under the work it holds. A floor that is raised is stricter;
// nothing was lowered to get here.
// S35's case of a moving platform in the tick (HoldAsker, five checks: the fifth is the mutant that moves the platform after the solver) makes it 904, and the suite 1870 with no plugin beside the binary
// (1884 where there is one): both floors are that. (The first version of S35 wrote 1884 as the floor and called it the no-plugin count; a tests-on tree built with SUPERSONIC_BUILD_SCRIPT_PLUGIN=OFF makes 1870 and
// failed where it used to end Skipped. The review pass measured it, copying the binary to a folder of its own.)
void testTheDriverOnlyCasesWereRun(int checks) {
    constexpr int kDriverOnlyChecks = 939;   // 922 + the seventeen checks of the S19 two-scene case (none of them needs the plugin)
    CHECK_MSG(checks >= kDriverOnlyChecks, "the driver-only cases made " + std::to_string(checks) + " checks (at least " + std::to_string(kDriverOnlyChecks) +
                                               " are expected: a case was dropped from the list, or lost checks)");
}

// S14: the two call sites nothing but the real app can run. The pre-tick ownership pass is called by SupersonicApp::Run (a suite cannot construct the app, so the order
// it is called in is read from the text: after the devices are polled, before PreSimulate and the tick, with the engine's own pointer snapshot and not ImGui's), and the
// editor's pick and tile brush are handed the guard by EditorLayer (ImGui::IsItemClicked cannot be driven without a window). Spelling, never meaning: the unit cases of
// test_uiinput and test_uilayer hold what the pass DECIDES.
void testThePreTickOwnershipPassStandsBetweenThePollAndTheTickAndTheEditorIsGuarded() {
    const std::string source = readFile("src/core/SupersonicApp.cpp");
    CHECK_MSG(!source.empty(), "src/core/SupersonicApp.cpp is read (the suite runs from the repository root)");
    const std::string editor = withoutComments(readFile("src/editor/EditorLayer.cpp"));
    CHECK_MSG(!editor.empty(), "src/editor/EditorLayer.cpp is read");
    if (source.empty() || editor.empty()) return;
    const std::string run = withoutComments(textOfRun(source));
    CHECK_MSG(!run.empty(), "SupersonicApp::Run is found");

    const size_t poll = run.find(squeezed("InputPolling::Poll(*m_window);"));
    const size_t pass = run.find(squeezed("UISystem::ResolvePointerOwner(m_registry, ImGui::GetFont(), Input::MousePosition(),"));
    const size_t preSimulate = run.find(squeezed("m_driver.PreSimulate("));
    const size_t simulate = run.find(squeezed("m_driver.Simulate("));
    CHECK_MSG(poll != std::string::npos && pass != std::string::npos && preSimulate != std::string::npos && simulate != std::string::npos,
              "the poll, the ownership pass, PreSimulate and Simulate are all in Run");
    CHECK_MSG(poll < pass && pass < preSimulate && preSimulate < simulate,
              "the ownership pass runs after the devices are polled and before PreSimulate (which may discard what it latched) and the tick that reads what it folded");
    CHECK_MSG(run.find(squeezed("Input::IsMouseButtonDown(MouseButton::Left),"), pass) != std::string::npos &&
                  run.find(squeezed("Input::EffectiveCursorMode() != CursorMode::Locked);"), pass) != std::string::npos,
              "and it is handed the engine's snapshot (the left button and the cursor mode), not ImGui's");
    size_t calls = 0;
    for (size_t at = run.find("UISystem::ResolvePointerOwner("); at != std::string::npos; at = run.find("UISystem::ResolvePointerOwner(", at + 1)) ++calls;
    CHECK_MSG(calls == 1, "once per frame, from one place");

    CHECK_MSG(editor.find(squeezed("const bool uiOwnsTheClick = UIInput::PointerOwner(registry).owned;")) != std::string::npos,
              "the editor reads who owns the pointer from the registry's ownership");
    CHECK_MSG(editor.find(squeezed("paintTiles(registry, selectedEntity, imageHovered && !uiOwnsTheClick,")) != std::string::npos,
              "and the tile brush is not handed a click that began on UI");
    CHECK_MSG(editor.find(squeezed("ImGui::IsItemClicked(ImGuiMouseButton_Left) && !uiOwnsTheClick")) != std::string::npos,
              "nor does the pick take one");

    // Stage 3: the tick's own emission of UI_VALUE_CHANGED stands inside the layers step, before the layers' FixedUpdate, and in no other place. A suite drives the driver, so
    // the BEHAVIOUR is held above; this is the order, which a layer that reads its delivered events cannot show (the events it reads were emitted a tick earlier).
    const std::string driver = withoutComments(readFile("src/core/SimulationDriver.cpp"));
    CHECK_MSG(!driver.empty(), "src/core/SimulationDriver.cpp is read");
    const size_t emit = driver.find(squeezed("UIInput::EmitValueChangedEvents(m_p.registry);"));
    const size_t layers = driver.find(squeezed("m_p.layers.FixedUpdate(m_p.registry, gameTick);"));
    const size_t profile = driver.rfind(squeezed("SUPERSONIC_PROFILE(GameLayers);"), layers);
    CHECK_MSG(emit != std::string::npos && layers != std::string::npos && profile != std::string::npos && profile < emit && emit < layers,
              "UI_VALUE_CHANGED is emitted inside the GameLayers scope, before the layers' FixedUpdate");
    size_t emits = 0;
    for (size_t at = driver.find("UIInput::EmitValueChangedEvents("); at != std::string::npos; at = driver.find("UIInput::EmitValueChangedEvents(", at + 1)) ++emits;
    CHECK_MSG(emits == 1, "from one place");
}

// S14, stage 4: the two places nothing but the real app and the real editor can run. SupersonicApp assigns the game's-input hold from the navigation state EVERY frame, before
// the devices are polled (Input::Update reads it, so an assignment after the poll would hold a frame late and one that only raised a flag would never be lowered), and
// the editor publishes the navigation's input once per game-view pass, immediately before the UI pass that consumes it: always in a packaged game, and in the editor only
// while a game is playing in a viewport that has the keyboard. Spelling and order, never meaning: test_uinav and test_input hold what each DECIDES.
void testTheAppHoldsTheGamesInputForTheNavigationAndTheEditorPublishesItBeforeTheUiPass() {
    const std::string source = readFile("src/core/SupersonicApp.cpp");
    CHECK_MSG(!source.empty(), "src/core/SupersonicApp.cpp is read (the suite runs from the repository root)");
    const std::string editor = withoutComments(readFile("src/editor/EditorLayer.cpp"));
    CHECK_MSG(!editor.empty(), "src/editor/EditorLayer.cpp is read");
    if (source.empty() || editor.empty()) return;
    const std::string run = withoutComments(textOfRun(source));
    CHECK_MSG(!run.empty(), "SupersonicApp::Run is found");

    const size_t hold = run.find(squeezed("Input::SetNavigationCaptureActive(UIInput::NavigationCapturesGameInput(m_registry));"));
    const size_t text = run.find(squeezed("Input::SetTextCaptureActive(UIInput::AnyTextFieldFocused(m_registry));"));
    const size_t poll = run.find(squeezed("InputPolling::Poll(*m_window);"));
    CHECK_MSG(hold != std::string::npos && text != std::string::npos && poll != std::string::npos, "the two assignments and the poll are all in Run");
    CHECK_MSG(text < hold && hold < poll, "the hold is assigned beside the text capture and before the devices are polled");
    size_t holds = 0;
    for (size_t at = run.find("Input::SetNavigationCaptureActive("); at != std::string::npos; at = run.find("Input::SetNavigationCaptureActive(", at + 1)) ++holds;
    CHECK_MSG(holds == 1, "once per frame, from one place, and an assignment (nothing else lowers it)");

    // The editor: the packaged-game pass publishes unconditionally, the editor's pass only while a game is playing with the keyboard in the viewport, each directly before its Render.
    const size_t game = editor.find(squeezed("UIInput::PublishNavigationInput(registry, true);"));
    const size_t gameRender = editor.find(squeezed("UISystem::Render(registry, gameRect, uiPointer(true), uiKeyboard(true), uiViewProj);"));
    CHECK_MSG(game != std::string::npos && gameRender != std::string::npos && game < gameRender, "a packaged game publishes the navigation's input before its UI pass");
    const std::string between = game < gameRender ? editor.substr(game, gameRender - game) : std::string();
    CHECK_MSG(between == squeezed("UIInput::PublishNavigationInput(registry, true);") + " ", "and nothing stands between the publication and the pass that consumes it");
    const size_t viewport = editor.find(squeezed("UIInput::PublishNavigationInput(registry, m_viewportFocused && m_playMode && !m_playMode->IsEditing());"));
    const size_t viewportRender = editor.find(squeezed("UISystem::Render(registry, gameRect, uiPointer(uiOwnsPointer),"));
    CHECK_MSG(viewport != std::string::npos && viewportRender != std::string::npos && viewport < viewportRender,
              "the editor publishes only while the viewport has the keyboard and a game is playing, before its UI pass");
    size_t publications = 0;
    for (size_t at = editor.find("UIInput::PublishNavigationInput("); at != std::string::npos; at = editor.find("UIInput::PublishNavigationInput(", at + 1)) ++publications;
    CHECK_MSG(publications == 2, "and from those two places only");
}

void testTheAppWatchesThePicturesOfAButtonSkinAToggleAndASliderOnDisk() {
    // S14: an edited PNG of a skin, a toggle's two pictures or a slider's three reloads in the HUD like a mesh's texture does, because the app asks the asset watcher to watch it. A
    // statement of the six that went missing broke nothing a suite could see: the picture is still drawn, it just never reloads. The repoint itself (AssetRepointer) is held by
    // test_assetdatabase.
    //
    // S31 moved the asking out of Run, where it was one statement a picture, into the table every path of a scene is listed in (AssetRefs): the frame's sweep is ONE call of
    // AssetRefs::WatchAll, and what this holds is that the call is in Run, once, and that the table asks for each of the twelve pictures (the HUD image, the skin's five, the
    // toggle's two, the slider's three and the hull's source), once each, through the real function. test_assetwatcher holds the whole table.
    const std::string source = readFile("src/core/SupersonicApp.cpp");
    CHECK_MSG(!source.empty(), "src/core/SupersonicApp.cpp is read (the suite runs from the repository root)");
    if (source.empty()) return;
    const std::string run = withoutComments(textOfRun(source));
    CHECK_MSG(!run.empty(), "SupersonicApp::Run is found");

    const std::string call = squeezed("AssetRefs::WatchAll(m_registry, m_assetWatcher,");
    const size_t at = run.find(call);
    CHECK_MSG(at != std::string::npos, "Run sweeps the registry into the asset watcher through the table");
    CHECK_MSG(at == std::string::npos || run.find(call, at + 1) == std::string::npos, "and once");

    struct Picture {
        const char* component;
        const char* field;
        void (*assign)(entt::registry&, entt::entity, const std::string&);
    };
    const Picture pictures[] = {
        {"UIImageComponent", "path", [](entt::registry& r, entt::entity e, const std::string& p) { r.emplace<UIImageComponent>(e).path = p; }},
        {"UIButtonComponent", "skin.normal", [](entt::registry& r, entt::entity e, const std::string& p) { r.emplace<UIButtonComponent>(e).skin.normal = p; }},
        {"UIButtonComponent", "skin.hover", [](entt::registry& r, entt::entity e, const std::string& p) { r.emplace<UIButtonComponent>(e).skin.hover = p; }},
        {"UIButtonComponent", "skin.pressed", [](entt::registry& r, entt::entity e, const std::string& p) { r.emplace<UIButtonComponent>(e).skin.pressed = p; }},
        {"UIButtonComponent", "skin.disabled", [](entt::registry& r, entt::entity e, const std::string& p) { r.emplace<UIButtonComponent>(e).skin.disabled = p; }},
        {"UIButtonComponent", "skin.focused", [](entt::registry& r, entt::entity e, const std::string& p) { r.emplace<UIButtonComponent>(e).skin.focused = p; }},
        {"UIToggleComponent", "onImage", [](entt::registry& r, entt::entity e, const std::string& p) { r.emplace<UIToggleComponent>(e).onImage = p; }},
        {"UIToggleComponent", "offImage", [](entt::registry& r, entt::entity e, const std::string& p) { r.emplace<UIToggleComponent>(e).offImage = p; }},
        {"UISliderComponent", "trackImage", [](entt::registry& r, entt::entity e, const std::string& p) { r.emplace<UISliderComponent>(e).trackImage = p; }},
        {"UISliderComponent", "fillImage", [](entt::registry& r, entt::entity e, const std::string& p) { r.emplace<UISliderComponent>(e).fillImage = p; }},
        {"UISliderComponent", "handleImage", [](entt::registry& r, entt::entity e, const std::string& p) { r.emplace<UISliderComponent>(e).handleImage = p; }},
        {"ConvexHullColliderComponent", "sourcePath", [](entt::registry& r, entt::entity e, const std::string& p) { r.emplace<ConvexHullColliderComponent>(e).sourcePath = p; }},
    };
    for (const Picture& picture : pictures) {
        const std::string name = std::string(picture.component) + "::" + picture.field;
        bool listed = false;
        for (const AssetRefRow& row : AssetRefs::Table()) listed = listed || (std::string(row.component) == picture.component && std::string(row.field) == picture.field);
        CHECK_MSG(listed, name + " is a row of the table");

        entt::registry registry;
        picture.assign(registry, registry.create(), "assets/ui/watched.png");
        AssetWatcher watcher;
        AssetRefs::WatchAll(registry, watcher, AssetRefs::WatchPolicy{});
        CHECK_MSG(watcher.WatchedCount() == 1 && watcher.WatchedPaths()[0] == "assets/ui/watched.png", name + " is watched, once, when the sweep runs");
    }
}

// S31's review pass: the editor's half of the asset watching, which only the real app runs. test_assetwatcher holds what each piece DECIDES (the table, the overlay
// policy, the seam, the open scene's rule); nothing a suite can construct holds that the app asks for it: `.bulk` and `.meta` of the policy are the manifest's own
// answers (a swap, or a literal `true`, makes a packaged game watch a `.meta` per picture or an overlay of hundreds of lightmaps, and changes nothing a suite sees), the
// scene file is watched and its saves acknowledged in the editor only, the sweep is asked for on a drag-drop's end and a scene load and nowhere else, the prefab folder
// is watched, and the open scene's answer goes through the editor's own question, the pure announcement, and the status line only when the announcement has words. Spelling,
// never meaning; each statement once, in the order the callback runs them.
void testTheEditorsAssetWatchingIsWiredTheWayTheCardSays() {
    const std::string source = readFile("src/core/SupersonicApp.cpp");
    CHECK_MSG(!source.empty(), "src/core/SupersonicApp.cpp is read (the suite runs from the repository root)");
    if (source.empty()) return;
    const std::string run = withoutComments(textOfRun(source));
    CHECK_MSG(!run.empty(), "SupersonicApp::Run is found");
    const size_t begin = source.find("SupersonicApp::SupersonicApp(");
    const size_t end = source.find("\nvoid SupersonicApp::PushLayer(", begin == std::string::npos ? 0 : begin);
    CHECK_MSG(begin != std::string::npos && end != std::string::npos, "the constructor is found");
    if (run.empty() || begin == std::string::npos || end == std::string::npos) return;
    const std::string ctor = withoutComments(source.substr(begin, end - begin));

    const auto countOf = [](const std::string& haystack, const std::string& needle) {
        size_t count = 0;
        for (size_t at = haystack.find(needle); at != std::string::npos; at = haystack.find(needle, at + 1)) ++count;
        return count;
    };
    const auto once = [&](const std::string& text, const std::string& statement) { return countOf(text, squeezed(statement)) == 1; };

    // The sweep: the policy is the manifest's two answers, the table is read through the one call, and the sweep is asked for in two places beside its first frame and its
    // cadence (a scene load, which every load bumps, and a drag-drop's end).
    const std::string watchAll =
        "AssetRefs::WatchAll(m_registry, m_assetWatcher, AssetRefs::WatchPolicy{.bulk = m_manifest.assetWatchOverlays, .meta = !m_manifest.isGame});";
    CHECK_MSG(once(run, watchAll), "the sweep's policy is the manifest's: the overlay when the game asks, the .meta sidecars in the editor only");
    CHECK_MSG(once(run, "if (m_manifest.assetWatching && m_assetSweepPacer.Due()) { SUPERSONIC_PROFILE(AssetWatch);"),
              "the sweep runs when the game watches assets and the pacer says it is due, inside the AssetWatch zone");
    CHECK_MSG(once(run, "if (m_dragDropWasActive && !dragDropActive) m_assetSweepPacer.Request();"), "a drag-drop's end asks for a sweep");
    // What the signal answers to (a primary load's generation, an additive operation's count) is test_sceneload's, by behaviour; this holds that the frame asks it and asks for the sweep on its yes.
    CHECK_MSG(once(run, "if (m_sweepSignal.Moved(m_registry)) m_assetSweepPacer.Request();"), "a scene load, a primary or an additive one, asks for a sweep");
    CHECK_MSG(countOf(run, "m_assetSweepPacer.Request(") == 2 && countOf(run, "m_assetSweepPacer.Due(") == 1, "and those are the only two requests, and the pacer is asked once");
    CHECK_MSG(once(run, "if (m_manifest.assetWatching) { SUPERSONIC_PROFILE(AssetWatch); m_assetWatcher.Poll(); }"), "the poll is one call a frame, inside the AssetWatch zone, for a game that watches");
    CHECK_MSG(once(run, "if (!m_manifest.isGame) { const std::string& open = m_sceneManager.CurrentPath(); if (open != m_watchedScenePath) { if (!m_watchedScenePath.empty()) "
                        "m_assetWatcher.Forget(m_watchedScenePath); m_watchedScenePath = open; } if (!open.empty()) m_assetWatcher.Watch(open); }"),
              "the open scene's file is watched in the editor only, the previous one forgotten when another is opened");
    {
        const size_t due = run.find(squeezed("m_assetSweepPacer.Due()"));
        const size_t sweep = run.find(squeezed(watchAll));
        const size_t scene = run.find(squeezed("const std::string& open = m_sceneManager.CurrentPath();"));
        const size_t sync = run.find(squeezed("RenderSystem::SyncResources(m_registry,"));
        CHECK_MSG(due != std::string::npos && sweep != std::string::npos && scene != std::string::npos && sync != std::string::npos && due < sweep && sweep < scene && scene < sync,
                  "the sweep and the scene's watch are inside the due block and before the resources are synced");
    }

    // The constructor: the prefab folder, the callback and what it asks in order, the acknowledged saves and the import panel's hook.
    CHECK_MSG(once(ctor, "m_assetWatcher.WatchDirectory(\"assets/prefabs\", \".prefab\");"), "the prefab folder is watched, for the extension its files have");
    CHECK_MSG(once(ctor, "if (!m_manifest.isGame) m_sceneManager.SetSavedHook([this](const std::string& path) { m_assetWatcher.Acknowledge(path); });"),
              "the editor's own scene saves are acknowledged, in the editor only");
    CHECK_MSG(once(ctor, "if (m_editorLayer) m_editorLayer->SetAssetReloadHook(AssetReload::AfterTheEnginesOwnMetaWrite(m_assetWatcher, reloadAsset));"),
              "the Texture Import panel's own .meta write is acknowledged through the seam's function");
    static const Phase callback[] = {
        {"m_assetWatcher.SetCallback([this, reloadAsset](const std::string& path) { reloadAsset(path); if (m_manifest.isGame) return;", "the callback reloads the path, then a game stops"},
        {"OpenSceneChange change = DecideOpenSceneChange(path, open, m_sceneManager.IsDirty(), !m_playMode.IsEditing());", "the pure rule decides from the flag and the play state"},
        {"if (change == OpenSceneChange::Reload && m_editorLayer && m_editorLayer->HasUnsavedEdits(m_registry)) change = OpenSceneChange::KeptBecauseEdited;",
         "a reload is asked of the editor first: an edit the flag has not heard of keeps the scene"},
        {"if (change == OpenSceneChange::Ignore) return;", "another file is none of its business"},
        {"const OpenSceneAnnouncement said = AnnounceOpenSceneChange(change, open);", "the words are the pure function's"},
        {"if (change == OpenSceneChange::Reload) m_sceneManager.RequestLoad(open);", "the load is queued, not made here"},
        {"if (m_editorLayer && !said.statusLine.empty()) m_editorLayer->SetStatus(said.statusLine, said.statusIsError);",
         "the status line is written only when the announcement has words (a playing scene's has none: the line moves the viewport)"},
    };
    std::string found;
    CHECK_MSG(phasesInOrder(ctor, 0, std::vector<Phase>(std::begin(callback), std::end(callback)), found), "the open scene's callback asks in its order\n" + found);
    CHECK_MSG(countOf(ctor, "SetStatus(") == 1 && countOf(ctor, "HasUnsavedEdits(") == 1 && countOf(ctor, "DecideOpenSceneChange(") == 1 && countOf(ctor, "RequestLoad(") == 1,
              "the status line, the editor's question, the rule and the load are each asked in this one place");

    // The controls: each statement is found by its spelling, so a changed one is not found. A policy with a literal, a second request for a sweep, and a status line written
    // unconditionally must each read as a failed hold, or the holds above could not fail.
    std::string literalMeta = run;
    const size_t metaAt = literalMeta.find(".meta = !m_manifest.isGame");
    if (metaAt != std::string::npos) literalMeta.replace(metaAt, std::string(".meta = !m_manifest.isGame").size(), ".meta = true");
    CHECK_MSG(metaAt != std::string::npos && !once(literalMeta, watchAll), "control: a `.meta = true` is not the policy");
    CHECK_MSG(countOf(run + run, squeezed("m_assetSweepPacer.Request(")) == 4 && !once(run + run, "if (m_dragDropWasActive && !dragDropActive) m_assetSweepPacer.Request();"),
              "control: a statement present twice is not `once`");
    std::string unconditional = ctor;
    const size_t statusAt = unconditional.find("if (m_editorLayer && !said.statusLine.empty()) ");
    if (statusAt != std::string::npos) unconditional.erase(statusAt, std::string("if (m_editorLayer && !said.statusLine.empty()) ").size());
    std::string controlFound;
    CHECK_MSG(statusAt != std::string::npos && !phasesInOrder(unconditional, 0, std::vector<Phase>(std::begin(callback), std::end(callback)), controlFound),
              "control: a status line written without the announcement's say is not the callback");
}

void testTheSourceTextCasesWereRun(int checks) {
    constexpr int kSourceTextChecks = 297;   // 277 + the clock step's statement order (S19, step 2) + 19 for S31's wiring held to its spelling (the review pass; measured on the merged tree)
    CHECK_MSG(checks >= kSourceTextChecks, "the source-text cases made " + std::to_string(checks) + " checks (at least " + std::to_string(kSourceTextChecks) +
                                               " are expected: a case was dropped from the list, or lost checks)");
}

} // namespace

static void runTests() {
    const ::test::OwnTempFolder ownTemp("simdriver");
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
    testTheDriverEqualsTheFrozenLegacyFrameOnMainScene();
    testTheDriverReproducesWhatTheRealAppRecorded();
    testTheDriverEqualsTheFrozenLegacyFrameOnTheParentedAndInterpolatedWorlds();
    testTheDriverEqualsTheFrozenLegacyFrameWhateverTheDialAsks();
    testTheDriverEqualsTheFrozenLegacyFrameWhateverTheFrameIsHandedAndWhateverALayerWrites();
    testTheDriverEqualsTheFrozenLegacyFrameWhenAViewHoldsContacts();
    testTheDriverEqualsTheFrozenLegacyFrameOnTheHullAndALoad();
    testTheDriverEqualsTheFrozenLegacyFrameOnAReplay();
    testTheMovedTrackerColumnWasHeldToTheShiftedExpectation();
    testTheDriverWasComparedInEveryWorld();
    testRunFrameWasComparedInEveryWorldItCouldTake();
    testHeadlessReproducesThePinsOfTheScenesThatNeedThePlugin();
    testTheHostWritesNothingBesideThePlugin();
    const int checksBeforeTheDriverOnlyCases = ::test::g_checks;
    testScriptPluginPathLooksBesideTheExecutableThenTheBuildTreesThenGivesTheName();
    testATickRunsItsStepsInTheAppsOrder();
    testAMovingPlatformIsMovedOncePerTickBeforeThePhysicsStepsAndNotInAHeldTick();
    testProjectilesMoveInThePhysicsStepAndNotInAHeldTick();
    testATweenStepsOnceATickWithTheFlipbooksAndStandsStillInAHeldTick();
    testSpriteEventsAreThisTicksAndAHeldTickHasNone();
    testASpriteEventNamedFxMakesItsEffectInTheTicksCommandsAndAHeldTickMakesNone();
    testTheTweenStepIsInsideTheSpritesBlockAfterTheFlipbooksAndBeforeTheLayers();
    testTheSpriteGlueIsTheSpritesBlocksLastStatementAndTheSkeletalOneFollowsTheAnimationAdvance();
    testTheInputLatchesHandOneTickEachEdge();
    testAPausedFrameDiscardsWhatNothingWillConsume();
    testASceneReplacedLastFrameIsAnnouncedBeforeTheFirstTick();
    testApplyPendingSceneLoadClearsAndResetsInOrder();
    testTheLoadInfoIsPublishedBeforeTheHookAndTheNextFramesLayerReadsIt();
    testASceneLoadForgetsTheNavigationFocus();
    testTheSceneLoadedHookIsReadWhenItIsCalled();
    testCloseFrameInputDropsClicksNothingWillConsumeAndRepublishesTheTracker();
    testAChangedWidgetIsAnEventTheTickAfterAndAReplayHearsTheRecordedOnes();
    testUpdateLayersHandsTheLayersTheDeltaTheFrameWasFed();
    testEveryFrameResolvesTheWorldMatricesTwiceAndALoadedSceneHasACacheByTheEndOfIt();
    testTheFinalHashIsOfTheDrawnPose();
    testTheVirtualViewIsPublishedAfterTheTicksOfTheFirstFrame();
    testPublishVirtualViewportMakesTheEditorsTwoWrites();
    testRunFrameFeedsTheDevicesTheAwaySnapshot();
    testRunFrameDiscardsWhatAPausedGameWillNotConsumeAndOnlyThat();
    testTheTrackerIsRepublishedAfterTheLoad();
    testRunFrameFeedsAFrameThatCannotBeFedNothing();
    testAChildUnderAnInterpolatedParentReadsTheDrawnPoseOfTheLastFrame();
    testTheTrackerSeesOneTicksContactsWhateverTheFrameRan();
    testTheTickHandsTheTrackerThePairsTheSolverSawComing();
    testTheApproachingListBelongsToTheTickThatMadeIt();
    testALoadAskedForOnATickWithAPairTouchingKeepsThatTicksEventsAndClearsTheRestAfter();
    testASwitchThatReRootsAKeptEntityLeavesTheSameWorldAtAnyFrameStep();
    testAWorldWhoseHashDependsOnEveryFieldOfTheEventsIsTheSameAtAnyCadenceInBothWirings();
    testAHeldTickTellsTheTrackerNothingStartedAndNothingStopped();
    testTheScenesChoiceOfExitOrderReachesTheTrackerEveryTick();
    testAReplayThatRunsOutAbandonsTheTickCleanly();
    testASceneLoadRequestedByATickEndsThatFramesTicks();
    testTheTickLengthIsReadOncePerFrame();
    testTheTickLengthDecidesTheSolversSteps();
    testTheParentMatrixThePhysicsReadsIsTheOneTheLastFrameLeft();
    testAFrameWhoseSimulateBlockDidNotRunReportsNotPaused();
    testTheStallGuardEndsAWatchedFreeRunAndSaysWhy();
    testTheSinksAreFedEveryTick();
    testNothingIsReadBeforeItIsWritten();
    testPublishContextPublishesTheTrackerAndTheSceneManagerAndNothingElse();
    testCloseFrameInputRepublishesTheTrackerAloneAndNeverTheSceneManager();
    testLoadStartupWorldReturnsWhatTheLoadAndPlayReturned();
    testHeadlessReproducesMainSceneCheckpoints();
    testHeadlessCatchesACorruptedCheckpoint();
    testHeadlessStopsAtTheTopOfTheLoopWhenTheReplayEnds();
    testAReplayCutShortByFramesIsAPrefixThatPassesAndSaysWhatItDidNotRun();
    testARunThatLoadsASceneIsRecordedAndReplayedByTheRunsTick();
    testARunThatOpensAndClosesASceneBesideItsOwnIsRecordedAndReplayedByTheRunsTick();   // X4, step 1
    testPreparingALevelChangesNothingTheRunRecordsWhateverTheDecodersDo();   // X4, step 5
    testHeadlessRefusesWhatItCannotRun();
    testHeadlessInputIsAwayAndTheWindowIsUnfocused();
    testTheCtxContractOfAHeadlessHost();
    testTheVirtualViewIsPublishedAfterTheTicksOfTheFirstFrameAndSizedByTheOptionsThenTheManifest();
    testTheSameWorldTwiceInOneProcessGivesTheSameHash();
    testTwoPeersInOneProcessRunTheirOwnInputAndEachTrailIsTheSoloOne();   // S26: the central design question
    testAPressedKeyBetweenFramesNeverReachesAHostsTick();
    testASecondHostWithTheSameBindingsSharesThemAndOneWithOthersIsRefused();
    testRunHeadlessBesideALiveHostSharesItsBindingsOrIsExitTwo();
    testTheQuitLatchIsTheProcessesAndStopsEveryHostThatAsksIt();
    testARefusedTickHasSpentTheFramesLatches();
    testAStallHistoryChangesWhenATickRunsAndNotWhatItComputes();   // S26 round 2 review: H1 and H3 against the real driver
    testThePluginsScriptsBelongToTheProcessAndTheHostThatLoadedThemTakesThemAlongWithIt();
    testAHostRefusedForOtherBindingsTakesNothingOfALiveHostsPluginWorld();
    testHeadlessExceptionsAreExitTwo();
    testHeadlessARecordingThatCannotBeWrittenAtTheEndIsExitTwoWithNoResultLine();
    testHeadlessAQuitBeforeTheEndIsShortAndNotAPass();
    testHeadlessAStalledReplayIsExitOneAndSaysStalledNotShort();
    testRunFramesAndRunUntilStopWhenTheGameQuitsAndAskTheirPredicateBetweenFrames();
    testAHostDetachesItsLayersWhileTheWorldIsWhole();
    testALayerWhoseDetachThrowsIsExitTwoAndNeverATerminate();
    testTheHashOnTheResultLineIsTheWorldBeforeTheLayersDetach();
    testADisabledScriptNobodyRegisteredIsNotRefusedBecauseTheAppDoesNotWarnAboutIt();
    testAScriptOnASwitchedOffEntityNobodyRegisteredIsNotRefusedEither();
    testAStepThatTheParserWouldRefuseIsRefusedByTheHost();
    testRunHeadlessResetsNoProcessGlobalAndAQuitLatchedBeforeItIsHonoured();
    testAGameManifestStartsItsOwnSceneAndAnchorsItsAssetsAndTheBuiltInsAreRegistered();
    testTheAnimationAbiIsAbsentHeadless();
    testTheHullColliderLoadsTheSameHeadless();
    testTheScenesSolverRateSplitsTheTickInTheDriverAndInTheHeadlessHost();
    testASolverRateSetInsideATickAppliesFromTheNextTickWhateverTheFrameHolds();
    testAFailedEnsureFailsAHeadlessRunOnlyWhenAskedTo();
    testAGameLoadsTheScriptPluginOnlyWhenItsManifestAsks();
    testThePluginCasesRanWhereAPluginIsBesideTheTest();
    testTheDriverOnlyCasesWereRun(::test::g_checks - checksBeforeTheDriverOnlyCases);
    const int checksBeforeTheSourceTextCases = ::test::g_checks;
    testRunHandsThePhasesWhatTheyAreMeantToGet();
    testRunAndRunFrameCallThePhasesInOneOrder();
    testTheCameraRigStepsAfterTheCommandsAndInsideTheWorldTimeGate();
    testRunFrameHandsThePhasesWhatTheyAreMeantToGet();
    testTheConstructorStartsTheWorldInTheAppsOrder();
    testTheHostsConstructorIsTheAppsInTheAppsOrderMinusWhatNeedsAWindow();
    testRunHeadlessRunsTheCardsLoopAndReadsItsVerdictAfterFinish();
    testASupersonicAppRefusesAHeadlessRunBeforeAnythingIsBuilt();
    testTheEndOfAReplayHasOneSiteAndTheSessionsStepAsksIt();
    testATickIsFedInOnePlaceAndTheSessionAsksItsProviderOnceAfterTheHashHalf();   // S26, step 1
    testThePreTickOwnershipPassStandsBetweenThePollAndTheTickAndTheEditorIsGuarded();
    testTheAppHoldsTheGamesInputForTheNavigationAndTheEditorPublishesItBeforeTheUiPass();
    testTheAppWatchesThePicturesOfAButtonSkinAToggleAndASliderOnDisk();
    testTheEditorsAssetWatchingIsWiredTheWayTheCardSays();
    testTheSourceTextCasesWereRun(::test::g_checks - checksBeforeTheSourceTextCases);
}

// The floor is the harness's guard against a suite that quietly ran less. It was 40 while the suite was 163 checks, 650 of 685 after C3, 870 of 919 after the phases, 1310 of 1389 after RunFrame, 1330 of 1400 after the stage's mutants, 1370 of 1453 after C4's fix pass, and was 1440 of 1526 after C5 (the startup cases; the same number in every tree since the fix pass, where it was 1529 in a tree with no plugin beside the test binary), was 1660 of 1746 after C6 (the headless cases and the cases its statement sweep asked for; 1732 in a tree with no plugin beside the test binary, where the two plugin cases and the guard's expectation of them are the difference), and is 1774 after C6's fix pass: the count in a tree with NO plugin beside the binary (1788 where there is one), the number every tree makes at least, with the five cases of the pass (a throwing OnDetach, the hash before the detach, a disabled script, a step the parser would refuse, a latched quit) in it: the
// worlds, the driver-only cases and the source-text cases each have a count of their own above, and this one catches the rest.
// S5's fix pass: 1780, the six checks above (the count in a tree with NO plugin beside the binary; 1794 where there is one).
// At the integrated line (S32, S1 and S5 together, measured): 1865 with no plugin beside the binary, 1879 where there is one; S1's 1859 plus S5's six.
// With S35's five: 1870 with no plugin beside the binary, 1884 where there is one (measured both ways at the review pass); the floor is the first.
// S14's source-text case (the pre-tick ownership pass and the editor's guard): ten checks, so 1880 with no plugin beside the binary and 1894 where there is one.
// S14's stage 3 (UI_VALUE_CHANGED from the tick: one driver case, eighteen checks, and the emission's place in the source text, three): 1901 with no plugin beside the binary and 1915 where there is one.
// S14's stage 4 (a scene load forgets the navigation focus: one driver case of six checks, and the ApplyPendingSceneLoad marker's new statement): 1907 with no plugin beside the binary and 1921 where there is one (the stage's
// commit wrote 1921, the count WITH the plugin, as the floor: a tree built without the plugin would have failed it; measured at its review, by copying the binary to a folder of its own).
// And its source-text case of the app's hold and the editor's publication (ten checks): 1917 with no plugin beside the binary, 1931 where there is one, and the floor is the first.
// And the review pass's source-text case of the six hot-reload Watch statements of a skin, a toggle and a slider (26 checks: twelve statements, each found in order and found once): 1943 with no plugin and 1957 where there is one.
// And S18's three cases (a tween steps once a tick with the flipbooks and stands still in a held tick; a sprite event is this tick's and a held tick has none; the tween step is inside the sprites block):
// 1959 with no plugin beside the binary and 1973 where there is one (measured both ways at the review pass of S18, by copying the binary to a folder of its own), and the floor is the first. It was left at
// 1943, the count before them, until then: sixteen checks could have fallen out of runTests() and stayed green.
// And the Wave 3 merge (S15, S16, S17 and X6 on top of S18): 1966 with no plugin beside the binary and 1980 where there is one (measured both ways at the merge, by copying the binary to a folder of its own), and the floor was the first.
// And S27's step 4 (a sprite event named `fx:` makes its effect in the tick's `commands` step and a held tick makes none; the glue statement's place in the sprites block): fourteen checks, so 1980 with no plugin beside the binary
// and 1994 where there is one (measured both ways at the review pass of S27, by copying the binary to a folder of its own), and the floor is the first, as it was before: 1980, which is the count with no plugin.
// And S19's step 1 (the load info is published before the hook runs and the next frame's layer reads it; a failed load leaves it and sets the failure flag): seven checks, so 1987 with no plugin beside the binary
// and 2001 where there is one (measured both ways, by copying the binary to a folder of its own), and the floor is the first.
// And S19's step 2 (a run that crosses a load is recorded and replayed by the run's tick, through the real driver: seventeen checks, none of them needing the plugin, and the clock step's statement order in the
// source-text window): eighteen more, so 2005 with no plugin beside the binary and 2019 where there is one, and the floor is the first.
// And the S19 review pass's one case (a Switch that re-roots a kept entity under an interpolated platform leaves the same world at any frame step: seven frame steps, two kinds of kept entity, the hash of every
// tick compared, 41 checks and none of them needing the plugin): 2046 with no plugin beside the binary and 2060 where there is one (measured both ways, by copying the binary to a folder of its own), and the floor is the first.
// And the review pass of S31 (the editor's asset-watching wiring held to its spelling: the policy's two answers, the sweep's two requests, the prefab folder, the editor-only scene watch
// and saved hook, the open scene's callback in its order; nineteen checks): 2001 with no plugin beside the binary and 2015 where there is one (measured both ways, by copying the binary
// to a folder of its own), and the floor is the first.
// (Wave 4 integration: S19's floor 2046 plus the 19 checks of S31's review pass that need no plugin, measured on the merged tree: 2067 with no plugin beside the binary, 2081 where there is one.)
// X4, step 1 (an additive load and an unload through the real driver: the recording, the replay at one and two ticks a frame, the corrupted checkpoints, four ways a replay makes another run; eighteen
// checks): 2085 with no plugin beside the binary and 2099 where there is one (measured both ways, by copying the binary to a folder of its own), and the floor is the first.
// X4, step 5 (a level prepared, asked about from inside a tick and loaded, through the real driver with the decode cache off, inline, on workers with sleeping decoders and with failing ones: the five
// recordings byte for byte the control's, the replays and a cross-replay reproducing, no answer given to a layer inside a tick; fourteen checks, none needing the plugin): 2110 with no plugin
// beside the binary and 2124 where there is one (measured both ways, by copying the binary to a folder of its own), and the floor is the first.
// S26, step 1 (the input provider and the second host): the case that holds a tick is fed in one place and the session asks its provider once, after the hash half (seventeen checks); the peers
// evidence, in which two hosts of MainScene take turns by frame under three schedules with the live devices pressed and each trail is the solo run's, a control that swaps what they are fed, the second
// host that shares the bindings and the ones that ask for others, RunHeadless beside a live host both ways and the quit latch (about two thousand checks, none needing the plugin, most of them one per
// queued tick); and the plugin's limit, which needs the plugin: 4088 with no plugin beside the binary and 4105 where there is one (measured both ways, by copying the binary to a folder of its own), and the
// floor is the first.
// S26's review pass: the plugin's scripts belong to the host that loaded them (two plugin cases, one of them new, with SignalDemo's events and group in the both-alive leg; the plugin's cases are four now),
// the case that measures what a refused tick has spent, and the case that measures that a pressed key reaches no host's tick: 4111 with no plugin beside the binary and 4146 where there is one
// (measured both ways, by copying the binary to a folder of its own), and the floor is the first. The mutation pass's leg of the plugin's ownership case (a host built after the loader is gone
// loads the plugin again) needs the plugin, so it is three more checks where there is one: 4149, and 4111 without.
// S26 round 2's review pass: the case that runs a real host through six stall histories (refused ticks, frames of other lengths, bursts) against the unstalled run: MainScene's hash at every tick equal, H3 and H1
// measured as the limits they are (75 checks, none needing the plugin): 4186 with no plugin beside the binary and 4224 where there is one (measured both ways, by copying the binary to a folder of its own), and the floor is the first.
// S29: the case that shows --fail-on-ensure failing a headless run only when asked (5 checks): 4191 with no plugin beside the binary and 4229 where there is one.
// S30: a game asking for the script plugin (two checks that need no plugin, and one more, a fifth plugin case, where there is one): 4194 with no plugin beside the binary (measured by copying the
// binary to a folder of its own) and 4232 where there is one, and the floor is the first.
// HP1: projectiles move in the physics step and not in a held tick (33 checks, none needing the plugin): 4227 with no plugin beside the binary and 4265 where there is one, and the floor is the first.
TEST_MAIN("test_simdriver", 4227)
