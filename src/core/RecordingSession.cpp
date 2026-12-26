#include "core/DataAssetRegistry.hpp"
#include "core/RecordingSession.hpp"

#include "core/AtomicFile.hpp"
#include "core/AudioLedger.hpp"
#include "core/Components.hpp"
#include "core/Input.hpp"
#include "core/Log.hpp"
#include "core/SceneLoadInfo.hpp"
#include "core/SceneMembership.hpp"
#include "core/SimulationClock.hpp"
#include "core/StateHash.hpp"
#include "core/UIInput.hpp"
#include "core/ViewportInfo.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <ostream>
#include <utility>

namespace Supersonic {

// The three functions below were SupersonicApp::setUpRecording, ::stepRecording and ::finishRecording, moved here with their
// eight members (HU17, C1). The statements are the app's, in the app's order; what changed is only what the caller used to
// supply by being a SupersonicApp: the registry (a parameter), the record path (a parameter), the verdict stream (a
// parameter, std::cout from the app) and the bool each now returns.

// Open the recording, or the file being replayed, once the scene is loaded.
//
// AFTER the load and after Play, deliberately: the clock a replay pins and the
// tick-zero hash it checks are both properties of the world the run starts
// from, and neither exists until the scene is in the registry.
bool RecordingSession::SetUp(entt::registry& registry, const Paths& paths, const std::string& startupScene) {
    // A session that was handed a provider (SetInputProvider) is not set up to record or to replay afterwards: both make a provider of their own and would drop the one it was
    // handed without a word, as SetInputProvider refuses the same two sessions in the other order. A set-up that asks for neither is a plain run and touches no provider.
    if (m_providerInstalled && (!paths.replayPath.empty() || !paths.recordPath.empty())) {
        SUPERSONIC_LOG_ERROR("Replay") << "The session was handed an input provider (" << m_input->Kind() << ") and cannot also record or replay: the two make their own." << std::endl;
        return false;
    }

    // A recording or a replay starts from a ledger nobody has used: handles count from 1, as in the run that is recorded or replayed
    // (core/AudioLedger.hpp), and the tick-zero hash it takes or checks has nothing of an earlier run in it. The scene load and Play
    // that come before it in the app reset it too; a program that sets a session up on a world it did not just load is the one this is for.
    AudioLedger::Reset(registry);

    if (!paths.replayPath.empty()) {
        auto loaded = std::make_unique<InputRecording>(
            InputRecording::Load(paths.replayPath));
        if (!loaded->ok) {
            SUPERSONIC_LOG_ERROR("Replay") << loaded->error << std::endl;
            return false;
        }

        // The scene is a warning rather than a refusal. A replay pointed at the
        // wrong scene is caught properly by the tick-zero hash below, which
        // knows what the world actually is; the path only knows what it was
        // called, and a project that has renamed a level would fail here for no
        // reason.
        if (!loaded->scenePath.empty() && loaded->scenePath != startupScene) {
            SUPERSONIC_LOG_WARN("Replay")
                << "recorded against " << loaded->scenePath << " but running "
                << startupScene << "." << std::endl;
        }

        // THE STEP IS TAKEN FROM THE FILE, not from the scene. The scene
        // authors a rate and the recording knows the exact float the run
        // actually used; if a level has been retuned since, replaying it at the
        // new rate would produce a different number of ticks per second and
        // diverge for a reason that has nothing to do with the bug.
        auto& clock = registry.ctx().contains<SimulationClock>()
                          ? registry.ctx().get<SimulationClock>()
                          : registry.ctx().emplace<SimulationClock>();
        clock.fixedDelta = loaded->fixedDelta;

        // THE RUN SEED comes from the file, when the recorded run claimed one, and is PINNED here: before any
        // layer attaches (a layer is pushed after this constructor returns), so the game's own ClaimRunSeed in
        // OnAttach yields to it and gets the recorded seed back. A game that took its seed from entropy would
        // otherwise draw a different run in every replay and diverge at the first checkpoint after a draw. A
        // recording with no seed pins nothing and the root seed is the default, 0, which the recorded run had
        // too (it claimed none), and a game that claims one anyway meets a recording that did not need it.
        loaded->PinRunSeed(registry);
        if (loaded->hasSeed) SUPERSONIC_LOG_INFO("Replay") << "The run seed is pinned to the recorded one." << std::endl;
        if (!loaded->toggleActions.empty()) {
            std::string names;
            for (const std::string& name : loaded->toggleActions) names += (names.empty() ? "" : ", ") + name;
            SUPERSONIC_LOG_INFO("Replay") << "Recorded with switches (hold-to-toggle) on: " << names << ". The ticks hold what they made." << std::endl;
        }

        SUPERSONIC_LOG_INFO("Replay")
            << "Replaying " << loaded->ticks.size() << " tick(s) from "
            << paths.replayPath << " at " << (1.0f / loaded->fixedDelta) << " Hz."
            << std::endl;

        m_replay = std::move(loaded);
        m_input = std::make_unique<ReplayingInputProvider>(*m_replay);
        // What a data asset holds is what the whole run computes with (HU16): a change on disk is not taken until the next run.
        DataAssetRegistry::For(registry).Freeze();
        return true;
    }

    if (!paths.recordPath.empty()) {
        m_recording = std::make_unique<InputRecording>();
        m_recording->scenePath = startupScene;

        const auto* clock = registry.ctx().find<SimulationClock>();
        m_recording->fixedDelta = clock && clock->fixedDelta > 0.0f ? clock->fixedDelta
                                                                    : kDefaultGameTick;

        m_input = std::make_unique<RecordingInputProvider>(*m_recording);
        m_recorded = nullptr;
        m_countedTicks = 0;
        m_recordLimit = m_askedRecordLimit == 0 || m_askedRecordLimit > InputRecording::kMaxTicks ? InputRecording::kMaxTicks : m_askedRecordLimit;
        m_widgetLevels = 0;
        m_recordingClosed = false;
        DataAssetRegistry::For(registry).Freeze();

        SUPERSONIC_LOG_INFO("Record")
            << "Recording " << startupScene << " to " << paths.recordPath << "."
            << std::endl;
    }
    return true;
}

namespace {

// The run tick the registry's clock is at: the number of ticks the run has run, which a scene load does not restart.
uint64_t runTickOf(const entt::registry& registry) {
    const auto* clock = registry.ctx().find<const SimulationClock>();
    return clock != nullptr ? clock->runTick : 0;
}

std::string describe(const ReplaySceneLoad& load) {
    // X4: an additive load and an unload are lines of the same list (core/InputRecording.hpp).
    if (load.op == ReplaySceneLoad::Op::Additive) return "an additive scene " + load.path + " as scene " + std::to_string(load.sceneId);
    if (load.op == ReplaySceneLoad::Op::Unload) return "an unload of scene " + std::to_string(load.sceneId);
    std::string text = load.isNew ? "a New scene" : load.mode == LoadMode::Switch ? "a Switch" : "a Replace";
    if (!load.isNew) text += " of " + load.path;
    return text;
}

// What the run did, in the words of the divergence lines: "the run loaded a Replace of X" is pinned text, an unload is not a load.
std::string ran(const ReplaySceneLoad& load) {
    if (load.op == ReplaySceneLoad::Op::Unload) return "the run made " + describe(load);
    return "the run loaded " + describe(load);
}

} // namespace

// A data asset the run read, held to the recording's (HU16). One the recording does not list cannot be checked and is warned about once; a listed one this run
// did not read is no difference (a run may end before it gets there), unless it asked for it and could not read it, which the end of the run says.
void RecordingSession::checkDataAssets(const entt::registry& registry, uint64_t tick, bool final) {
    const DataAssetRegistry* data = DataAssetRegistry::Find(registry);
    if (!m_replay || data == nullptr) return;
    const std::vector<DataUse>& used = data->Used();
    const std::vector<ReplayDataAsset>& listed = m_replay->dataAssets;
    for (; m_nextDataUse < used.size(); ++m_nextDataUse) {
        const DataUse& use = used[m_nextDataUse];
        const auto found = std::find_if(listed.begin(), listed.end(), [&use](const ReplayDataAsset& asset) { return asset.path == use.path; });
        if (found == listed.end()) {
            SUPERSONIC_LOG_WARN("Replay") << "the run read the data asset " << use.path << ", which the recording does not list: it cannot be checked." << std::endl;
        } else if (found->hash != use.hash) {
            divergeOnSceneLoad(registry, tick, "the data asset " + use.path + " does not hold what the recording computed with");
        }
    }
    if (!final) return;
    for (const ReplayDataAsset& asset : listed) {
        if (data->Failed(asset.path)) divergeOnSceneLoad(registry, tick, "the recording computed with the data asset " + asset.path + ", which this run could not read");
    }
}

// The first divergence only, as the checkpoint compare keeps; the reason is in words because there is no pair of hashes to show (a load that is not in
// the file changes the world at THAT tick, and the first checkpoint that would have said so can be sixty ticks away). A data asset that is not the
// recording's is told the same way (checkDataAssets).
void RecordingSession::divergeOnSceneLoad(const entt::registry& registry, uint64_t tick, const std::string& why) {
    if (m_replayDiverged) return;
    m_replayDiverged = true;
    m_replayDivergedAtTick = tick;
    m_replayDivergedWhy = why;
    SUPERSONIC_LOG_ERROR("Replay") << "diverged at tick " << tick << ": " << why << "." << std::endl;
    reportDivergence(registry);
}

void RecordingSession::SetStateDump(std::string path, std::optional<uint64_t> tick) {
    m_dumpPath = std::move(path);
    m_dumpTick = tick;
    m_dumped = false;
    m_dumpRing.reset();
    if (!m_dumpPath.empty()) m_dumpRing.emplace();
}

void RecordingSession::noteStateAt(const entt::registry& registry, uint64_t tick) {
    if (!m_dumpRing) return;
    m_dumpRing->Record(registry, tick);
    if (m_dumpTick && *m_dumpTick == tick && !m_dumped) writeStateDump(registry, tick, "the state at tick " + std::to_string(tick));
}

void RecordingSession::reportDivergence(const entt::registry& registry) {
    if (m_dumpRing && !m_dumpTick) {
        // The state is the one the run stands in now, which for a checkpoint is the diverging tick's.
        const std::string what = m_replayDivergedWhy.empty() ? "expected " + std::to_string(m_replayExpectedHash) + ", got " + std::to_string(m_replayActualHash)
                                                              : m_replayDivergedWhy;
        writeStateDump(registry, runTickOf(registry), "replay diverged at tick " + std::to_string(m_replayDivergedAtTick) + ": " + what);
    }
    if (m_divergenceHook) m_divergenceHook(registry, Divergence{m_replayDivergedAtTick, m_replayExpectedHash, m_replayActualHash, m_replayDivergedWhy});
}

void RecordingSession::writeStateDump(const entt::registry& registry, uint64_t tick, const std::string& headline) {
    StateHash::StateBreakdown breakdown = StateHash::Breakdown(registry);
    breakdown.tick = tick;
    // Bytes as they are on every platform, so that two machines' files differ only where their runs do.
    AtomicFile file(m_dumpPath, true);
    bool written = file.IsOpen();
    if (written) {
        file.Stream() << "# " << headline << "\n" << StateHash::Dump(*m_dumpRing) << StateHash::Dump(breakdown);
        written = file.Commit();
    }
    m_dumped = true;
    if (written) {
        SUPERSONIC_LOG_INFO("StateDump") << "Wrote the state of tick " << tick << " to " << m_dumpPath << "." << std::endl;
    } else {
        SUPERSONIC_LOG_ERROR("StateDump") << "Could not write the state dump to " << m_dumpPath << "." << std::endl;
    }
}

// A scene load was just applied (S19): written down by a recording, compared by a replay.
//
// The tick is the run's, read from the clock the load carried over, and it is the NUMBER OF TICKS THAT HAD RUN: the load was applied between ticks
// (at the frame's end, or at the top of one), so the first tick of the new scene is the recorded tick with this index and the checkpoint at it is the
// new scene's.
void RecordingSession::NoteSceneLoaded(const entt::registry& registry) {
    const SceneLoadInfo* info = registry.ctx().find<const SceneLoadInfo>();
    if (info == nullptr) return;   // not a load the scene manager made: nothing to say about it
    const uint64_t tick = runTickOf(registry);
    // What a load is called in a recording: the scene file it opened, or, for a save slot restored through the scene manager (card S20, round 2), the label of the slot
    // ("saves/autosave.sav", relative to the user-data folder: never a machine's path, never the slot's bytes). A restore is a Replace, so the line is `load <tick> replace <label>`
    // and the checkpoint on or after it holds what the slot gave; a replay that has another slot of that name diverges at the first checkpoint it reaches.
    noteLoadLine(registry, tick, ReplaySceneLoad{tick, info->mode, info->isNew, info->isNew ? std::string{} : (info->isRestore ? info->slot : info->to)});
}

// An additive load or an unload was just applied (card X4): the same line of the same list as a load, read from the registry's LoadedScenes, which the operation left.
void RecordingSession::NoteSceneOperation(const entt::registry& registry) {
    const LoadedScenes* loaded = SceneMembership::Find(registry);
    if (loaded == nullptr || loaded->last.kind == SceneOperation::Kind::None) return;
    const uint64_t tick = runTickOf(registry);
    ReplaySceneLoad line;
    line.tick = tick;
    line.op = loaded->last.kind == SceneOperation::Kind::Additive ? ReplaySceneLoad::Op::Additive : ReplaySceneLoad::Op::Unload;
    line.sceneId = loaded->last.id;
    if (line.op == ReplaySceneLoad::Op::Additive) line.path = loaded->last.path;
    noteLoadLine(registry, tick, line);
}

void RecordingSession::noteLoadLine(const entt::registry& registry, uint64_t tick, const ReplaySceneLoad& load) {
    if (m_recording) {
        // A closed recording is over: what the run loads after it is none of it.
        if (!m_recordingClosed) m_recording->sceneLoads.push_back(load);
        return;
    }
    if (!m_replay || m_replayDiverged) return;

    const std::vector<ReplaySceneLoad>& listed = m_replay->sceneLoads;
    if (m_nextSceneLoad >= listed.size()) {
        divergeOnSceneLoad(registry, tick, ran(load) + " and the recording lists no more loads");
        return;
    }
    const ReplaySceneLoad& want = listed[m_nextSceneLoad];
    if (want.tick < tick) {
        // Listed earlier than it came: the run did not make the load the file lists at its tick (Step names it when it reaches that tick; this is the same
        // finding for a caller that never stepped through it).
        divergeOnSceneLoad(registry, want.tick, "the recording lists " + describe(want) + " at tick " + std::to_string(want.tick) +
                                          " and the run made none there (it " + (load.op == ReplaySceneLoad::Op::Unload ? "made " : "loaded ") + describe(load) + " at tick " + std::to_string(tick) + ")");
        return;
    }
    if (want.tick > tick) {
        divergeOnSceneLoad(registry, tick, ran(load) + " at tick " + std::to_string(tick) + " and the recording lists " + describe(want) +
                                     " at tick " + std::to_string(want.tick));
        return;
    }
    if (want.op != load.op || want.sceneId != load.sceneId || want.isNew != load.isNew || want.mode != load.mode) {
        divergeOnSceneLoad(registry, tick, ran(load) + " and the recording lists " + describe(want));
        return;
    }
    if (want.path != load.path) {
        // A name, not the world: the scene may have been renamed or moved since the recording, and the checkpoints are what say whether the world is
        // the same (as for the scene the whole replay was recorded against).
        SUPERSONIC_LOG_WARN("Replay") << "the load at tick " << tick << " opened " << load.path << " where the recording opened " << want.path << "." << std::endl;
    }
    ++m_nextSceneLoad;
}

// THE end-of-replay rule (HU17, C6), the comparison Step made inline: a tick at or past the recording's end has no recorded tick. Step asks it,
// and so does the loop of RunHeadless, so the cards that edit the rule edit one function.
bool RecordingSession::ReplayExhausted(uint64_t tick) const {
    return m_replay != nullptr && tick >= m_replay->ticks.size();
}

// One tick's worth of recording or replaying, at the top of the tick.
//
// Returns false when a replay has run out of recorded ticks, which is what
// stops the loop rather than letting it carry on feeding the run nothing and
// calling the result a reproduction.
// The recording's limits, looked at before a tick is taken: the ticks it keeps, and the widget levels as the reader counts them (one per widget per tick, which is what the
// provider is about to capture). At either it takes no more and the run is handed to the devices; what is kept is written by Finish.
bool RecordingSession::closeRecordingAtItsLimit(const entt::registry& registry) {
    // A tick a provider refused is asked again (SetRecordableInputProvider): its widgets are counted once.
    const uint64_t widgets = m_recording->ticks.size() < m_countedTicks
                                 ? 0
                                 : registry.view<const UIToggleComponent>().size() + registry.view<const UISliderComponent>().size();
    if (m_recording->ticks.size() < m_recordLimit && m_widgetLevels + widgets <= m_maxWidgetLevels) {
        m_widgetLevels += widgets;
        m_countedTicks = m_recording->ticks.size() + 1;
        return false;
    }
    m_recordingClosed = true;
    // A run fed by a provider goes on being fed by it; a captured one goes on reading the devices.
    if (m_recorded != nullptr) {
        m_input = m_recorded->Release();
        m_recorded = nullptr;
    } else {
        m_input = std::make_unique<LiveInputProvider>();
    }
    // No checkpoint at the end of what is kept: one taken here, at the top of a tick, would be compared after a replay's last frame, which is not the same moment
    // (a drawn pose, contacts not yet cleared). The periodic checkpoints before it are what a replay holds the file to. The data the run had read by now is the file's.
    if (const DataAssetRegistry* data = DataAssetRegistry::Find(registry)) {
        m_recording->dataAssets.clear();
        for (const DataUse& use : data->Used()) m_recording->dataAssets.push_back(ReplayDataAsset{use.path, use.hash});
    }
    SUPERSONIC_LOG_WARN("Record") << "The recording reached its limit at " << m_recording->ticks.size()
                                  << " tick(s) and takes no more; the run goes on and the file is written when it ends." << std::endl;
    return true;
}

bool RecordingSession::Step(entt::registry& registry, uint64_t tick) {
    // The checkpoint is taken BEFORE the tick runs, so checkpoint N is the
    // world after N ticks - which makes checkpoint zero the state the run
    // started from, and that is the one worth having. A mismatch there says
    // "this is not the scene that was recorded" instead of letting the run
    // diverge for four thousand ticks and reporting the symptom.
    const bool atCheckpoint = (tick % InputRecording::kDefaultCheckpointInterval) == 0;

    // Before the checkpoint, so that a dump made at a divergence holds the tick it was found at.
    if (!ReplayExhausted(tick)) noteStateAt(registry, tick);

    if (m_replay) {
        if (ReplayExhausted(tick)) return false;

        // A load the file lists at or before this tick that the run has not made: it diverged where the load was due, and the checkpoint that
        // would show it may be sixty ticks away. Looked at before the checkpoint, so a world that differs BECAUSE of the missing load says so in
        // words and not as a pair of hashes.
        if (!m_replayDiverged && m_nextSceneLoad < m_replay->sceneLoads.size() && m_replay->sceneLoads[m_nextSceneLoad].tick <= tick) {
            const ReplaySceneLoad& due = m_replay->sceneLoads[m_nextSceneLoad];
            divergeOnSceneLoad(registry, due.tick, "the recording lists " + describe(due) + " at tick " + std::to_string(due.tick) + " and the run made none by then");
        }

        // The data the run has read since the last tick, before the checkpoint for the same reason: in words, at the tick that found it.
        checkDataAssets(registry, tick, false);

        if (atCheckpoint) {
            if (const ReplayCheckpoint* expected = m_replay->CheckpointAt(tick)) {
                const uint64_t actual = StateHash::Compute(registry);
                if (actual != expected->hash && !m_replayDiverged) {
                    // Only the FIRST. After a divergence every later checkpoint
                    // disagrees as well, and the tick worth reporting is the one
                    // where the two runs stopped being the same.
                    m_replayDiverged = true;
                    m_replayDivergedAtTick = tick;
                    m_replayExpectedHash = expected->hash;
                    m_replayActualHash = actual;
                    SUPERSONIC_LOG_ERROR("Replay")
                        << "diverged at tick " << tick << ": expected " << expected->hash
                        << ", got " << actual << "." << std::endl;
                    reportDivergence(registry);
                }
            }
        }
    } else if (m_recording && !m_recordingClosed && !closeRecordingAtItsLimit(registry)) {
        // THE RUN SEED, taken once, on the first tick RECORDED: after every layer's OnAttach (where a game claims
        // one, RandomService::ClaimRunSeed) and before anything has drawn. It is the seed the game claimed, which
        // a replay pins and hands back to the game's own claim. Written only if one was claimed; a recording that
        // never needed one is the file it always was. Keyed on the recording having no tick yet and NOT on
        // `tick == 0`: a scene load starts the SCENE's clock over (SceneSerializer; the run's tick, which `tick` is now, does not restart), and a
        // seed taken again after one would not be the run's. A claim made after the
        // first tick is not recorded, and a game that reseeds mid-run does it from simulation state, which a
        // replay reproduces.
        if (m_recording->ticks.empty()) {
            m_recording->CaptureRunSeed(registry);
            m_recording->toggleActions = Input::ToggleActions();   // HU10: what the player had as switches, for whoever reads the file
        }

        if (atCheckpoint) {
            m_recording->checkpoints.push_back(
                ReplayCheckpoint{tick, StateHash::Compute(registry)});
        }

    }

    // THE INPUT HALF (S26, step 1): what this tick is handed, which the three kinds of run do differently and a provider says. The replayed tick is fed (a file's, or a
    // queue's), the recorded one is captured from what the devices and the widgets made of it, and a plain run's is left to the devices: whatever the provider was set up
    // as, in the order this function always did it, after the checkpoint above. A provider that has nothing for this tick refuses it and the loop breaks, as it does for
    // a replay that has run out.
    return m_input->BeginTick(registry, tick);
}

bool RecordingSession::SetInputProvider(std::unique_ptr<TickInputProvider> provider) {
    // A recording and a replay own theirs: the file one writes and the file the other reads are what their provider captured and fed.
    if (!provider || m_recording || m_replay) return false;
    m_input = std::move(provider);
    m_providerInstalled = true;
    return true;
}

bool RecordingSession::SetRecordableInputProvider(std::unique_ptr<TickInputProvider> provider) {
    if (!provider || m_replay) return false;
    if (!m_recording) return SetInputProvider(std::move(provider));
    if (!provider->Recordable()) return false;
    if (m_recordingClosed) {
        m_input = std::move(provider);
    } else {
        auto recorded = std::make_unique<RecordedInputProvider>(*m_recording, std::move(provider));
        m_recorded = recorded.get();
        m_input = std::move(recorded);
    }
    m_providerInstalled = true;
    return true;
}

const char* RecordingSession::InputKind() const {
    return m_input->Kind();
}

// Write the recording out, or say whether the replay reproduced.
//
// At the end of Run rather than at the end of each tick, because a recording is
// only useful whole - a file flushed per tick would cost a write at 60 Hz and
// still be truncated if the process died, which is the case the end marker
// already refuses to read.
bool RecordingSession::save(const std::string& recordPath) const {
    std::string error;
    if (!InputRecording::Save(*m_recording, recordPath, error)) {
        SUPERSONIC_LOG_ERROR("Record") << error << std::endl;
        return false;
    }
    SUPERSONIC_LOG_INFO("Record") << "Wrote " << m_recording->ticks.size() << " tick(s) and " << m_recording->checkpoints.size() << " checkpoint(s) to " << recordPath
                                  << "." << std::endl;
    return true;
}

bool RecordingSession::Finish(entt::registry& registry, const std::string& recordPath, std::ostream& out) {
    // The tick the run stopped at, which Step never reaches: the last one a dump can be asked for.
    noteStateAt(registry, runTickOf(registry));
    if (m_dumpRing && m_dumpTick && !m_dumped) {
        SUPERSONIC_LOG_WARN("StateDump") << "The run ended at tick " << runTickOf(registry) << " and the state of tick " << *m_dumpTick << " was not written." << std::endl;
    }

    if (m_recording) {
        if (m_recordingClosed) return save(recordPath);
        // A final checkpoint at whatever tick the run stopped on, so the end of
        // the session is checked even when it does not land on the interval.
        // Without it the last few seconds of every recording are unverified,
        // which is where a bug being recorded usually is.
        // The RUN's tick (S19): the scene's started again at every load, and a checkpoint is compared at the index of a recorded tick.
        const uint64_t finalTick = runTickOf(registry);
        if (m_recording->CheckpointAt(finalTick) == nullptr) {
            m_recording->checkpoints.push_back(
                ReplayCheckpoint{finalTick, StateHash::Compute(registry)});
        }

        // What the run computed with, as it was first read (the registry is frozen, so no later read says anything else).
        if (const DataAssetRegistry* data = DataAssetRegistry::Find(registry)) {
            m_recording->dataAssets.clear();
            for (const DataUse& use : data->Used()) m_recording->dataAssets.push_back(ReplayDataAsset{use.path, use.hash});
        }

        return save(recordPath);
    }

    if (m_replay) {
        // THE FINAL CHECKPOINT, which the tick loop can never reach.
        //
        // Step stops the loop the moment `tick` reaches the recorded
        // count, so a checkpoint written AT that count - which Finish
        // always writes, because the end of a session is where a bug being
        // recorded usually is - was compared against nothing. The run ended, the
        // most valuable checkpoint in the file went unread, and the verdict said
        // it reproduced.
        //
        // Found by corrupting it and watching a replay pass: the whole reason
        // tools/verify-replay corrupts the LAST checkpoint rather than the
        // first. The roadmap's own Done-when is "reproduces its final StateHash
        // byte for byte", and that was the one comparison not being made.
        const uint64_t finalTick = runTickOf(registry);

        // A load the file lists that the run reached the tick of and never made (a listed load past where a --frames prefix ended is not one: the
        // run did not get there).
        if (!m_replayDiverged && m_nextSceneLoad < m_replay->sceneLoads.size() && m_replay->sceneLoads[m_nextSceneLoad].tick <= finalTick) {
            const ReplaySceneLoad& due = m_replay->sceneLoads[m_nextSceneLoad];
            divergeOnSceneLoad(registry, due.tick, "the recording lists " + describe(due) + " at tick " + std::to_string(due.tick) + " and the run made none by then");
        }
        checkDataAssets(registry, finalTick, true);

        if (!m_replayDiverged) {
            if (const ReplayCheckpoint* expected = m_replay->CheckpointAt(finalTick)) {
                const uint64_t actual = StateHash::Compute(registry);
                if (actual != expected->hash) {
                    m_replayDiverged = true;
                    m_replayDivergedAtTick = finalTick;
                    m_replayExpectedHash = expected->hash;
                    m_replayActualHash = actual;
                    SUPERSONIC_LOG_ERROR("Replay")
                        << "diverged at tick " << finalTick << ": expected " << expected->hash
                        << ", got " << actual << "." << std::endl;
                    reportDivergence(registry);
                }
            }
        }

        if (m_replayDiverged) {
            // Plain stdout as well as the log, because this is the ANSWER the
            // run was asked for rather than a diagnostic about producing it -
            // the same argument the profiler summary makes in SupersonicApp.cpp.
            if (!m_replayDivergedWhy.empty()) {
                // A scene load that was not the file's: in words, because no two hashes were compared.
                out << "Replay diverged at tick " << m_replayDivergedAtTick << ": " << m_replayDivergedWhy << std::endl;
            } else {
                out << "Replay diverged at tick " << m_replayDivergedAtTick
                    << ": expected " << m_replayExpectedHash
                    << ", got " << m_replayActualHash << std::endl;
            }
        } else if (!m_replayStalled) {
            const uint64_t reached = finalTick;
            out << "Replay reproduced " << reached << " of "
                << m_replay->ticks.size() << " recorded tick(s) across "
                << m_replay->checkpoints.size() << " checkpoint(s)." << std::endl;
        }
        // A stalled run is not a reproduction of what it never ran, and it says so in its own words, beside a
        // divergence when there is one.
        if (m_replayStalled) {
            out << "Replay stalled at tick " << m_replayStalledAtTick << " of " << m_replay->ticks.size()
                << " recorded: the game was paused (or its time scale was 0) by code that runs per frame, and "
                   "nothing resumed it" << std::endl;
        }
    }
    return true;
}

} // namespace Supersonic
