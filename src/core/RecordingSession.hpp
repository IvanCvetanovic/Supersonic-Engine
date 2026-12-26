#pragma once

#include "core/InputRecording.hpp"
#include "core/StateBreakdown.hpp"
#include "core/TickInputProvider.hpp"

#include <entt/entity/fwd.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <iosfwd>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace Supersonic {

// The run being written down, or the one being played back, and what a replay decided about itself.
//
// It lived in SupersonicApp (setUpRecording, stepRecording and finishRecording, with eight members), which builds a window, so
// nothing could construct it: the compare of a mid-run checkpoint, the rule that only the first divergence is kept, the branch
// for a replay file that will not load and the stall line were read by no suite and no script. It is here, with no window, device,
// audio or editor dependency, so that a suite can run it (tests/test_replay.cpp) and so that a host with no window can own one
// (HU17). The three functions and their members were MOVED, not rewritten: the text is the app's text with `m_registry` made
// the registry the caller passes, `m_options.recordPath` made the path Finish is given, and `std::cout` made the stream Finish is
// given (the app passes std::cout, and the verdict lines keep their words and their std::endl: tools/verify-replay.sh and the
// scripts around it grep them).
//
// At most one of recording and replaying is ever set - LaunchOptions refuses both, because a run recording the input it is
// being fed writes a file that agrees with itself by construction.
//
// ORDER IN A RUN, which the app's loop keeps: SetUp once, after the scene is loaded and Play has started, because the clock a
// replay pins and the tick-zero hash it checks are both properties of the world the run starts from; Step at the top of
// every tick, after the tick's input latches and before anything reads them; Finish once, after the loop.
class RecordingSession {
public:
    struct Paths {
        std::string replayPath;   // --replay: a file to play back; empty for none
        std::string recordPath;   // --record: where to write the run; empty for none
    };

    // What a replay found at its first divergence: the tick, the two hashes (both 0 when the reason is a scene load) and, for that
    // one, the reason in words.
    struct Divergence {
        uint64_t tick{0};
        uint64_t expected{0};
        uint64_t actual{0};
        std::string why;
    };

    // Called once, at the first divergence of a replay, with the world as it stands when the mismatch is found: at the top of the
    // divergence's tick for a checkpoint, and for a scene load when the run or the recording shows it (card HS17).
    using DivergenceHook = std::function<void(const entt::registry& registry, const Divergence& divergence)>;
    void SetDivergenceHook(DivergenceHook hook) { m_divergenceHook = std::move(hook); }

    // --state-dump and --state-dump-tick (card HS17): where to write what the state hash is made of (core/StateBreakdown.hpp), an empty
    // path for nowhere. With a tick the file is written when the run stands at that tick, in any run (the machine that does not diverge
    // makes its side this way); without one, at a replay's first divergence. The file holds the ring of the recent ticks' hashes and the
    // breakdown of the state. Called before the first Step, of any kind of run; while no path is set nothing is hashed for it.
    void SetStateDump(std::string path, std::optional<uint64_t> tick);

    // How far a recording goes, said before SetUp: the most ticks it keeps (--record-limit; 0 for no limit but the file's own, InputRecording::kMaxTicks) and the most
    // widget levels (what the reader takes, InputRecording::kMaxWidgetLevels; a suite passes a small one). At either the recording is closed and the run goes on, and
    // Finish writes what was kept. A replay ignores both.
    void SetRecordLimit(uint64_t ticks, uint64_t widgetLevels = InputRecording::kMaxWidgetLevels) {
        m_askedRecordLimit = ticks;
        m_maxWidgetLevels = widgetLevels;
    }

    // Open the recording, or the file being replayed, once the scene is loaded.
    //
    // AFTER the load and after Play, deliberately: the clock a replay pins and the tick-zero hash it checks are both
    // properties of the world the run starts from, and neither exists until the scene is in the registry.
    //
    // False for a replay file that did not load, which is logged as an error and leaves the run a plain one (the session
    // is then neither recording nor replaying, and every Step accepts), and for a record or replay path asked of a session that was handed an input provider (S26 review: see
    // SetInputProvider; also logged, also a plain run with its provider). A session with neither path is a plain run and is true.
    bool SetUp(entt::registry& registry, const Paths& paths, const std::string& startupScene);

    // One tick's worth of recording or replaying, at the top of the tick.
    //
    // Returns false when a replay has run out of recorded ticks, which is what stops the loop rather than letting it carry on
    // feeding the run nothing and calling the result a reproduction.
    //
    // `tick` is the RUN tick (SimulationClock::runTick), not the scene's: a scene load starts the scene's clock over and not the run,
    // and a recording is indexed by the run (the recorded tick, the checkpoint cadence, the end of a replay). Equal to the scene's tick
    // for a run that never loaded after it started, which is why no recording of one changed (card S19).
    bool Step(entt::registry& registry, uint64_t tick);

    // Write the recording out, or say whether the replay reproduced, on `out`. False when a recording did not save (it is
    // logged as well, and the run's exit status never depended on it); true otherwise.
    //
    // At the end of the run rather than at the end of each tick, because a recording is only useful whole - a file flushed per
    // tick would cost a write at 60 Hz and still be truncated if the process died, which is the case the end marker already
    // refuses to read.
    bool Finish(entt::registry& registry, const std::string& recordPath, std::ostream& out);

    // Whether a replay has no recorded tick for `tick`: THE one site of the end-of-replay rule, which Step asks (a tick at or past the
    // recording's end is refused, and the loop stops feeding the run nothing and calling it a reproduction) and which a loop with no
    // window asks at the top of each frame (RunHeadless). False when nothing is being replayed. One function, so that the cards that edit
    // the rule (S19's scene lines, S26's input source) edit it once and not a second copy in a caller.
    bool ReplayExhausted(uint64_t tick) const;

    // A scene load was just applied, successfully (SimulationDriver::ApplyPendingSceneLoad, after SceneManager::ApplyPending published
    // the SceneLoadInfo this reads, and after the loader carried the clock's runTick over). Recording: it is appended to the file's
    // `load` lines at the run tick. Replaying: it is compared with the next load the file lists, and the replay DIVERGES, at the
    // load's tick, when there is none left, when it came on another tick or in another mode; a different PATH is a warning only (the
    // scene's name is a label, the state hash is the proof). A plain run does nothing.
    void NoteSceneLoaded(const entt::registry& registry);

    // An additive load or an unload was just applied, successfully (card X4; SimulationDriver::ApplyPendingSceneLoad, after SceneManager::ApplyPendingOperation left it in the registry's
    // LoadedScenes::last). The same rules as NoteSceneLoaded, for the `load <tick> additive <id> <path>` and `unload <tick> <id>` lines: a recording appends the line, a replay compares it
    // with the next line the file lists and diverges AT the tick when it is not that one (the kind, the scene id or the tick differs; a different path is a warning only).
    void NoteSceneOperation(const entt::registry& registry);

    // Who hands each tick its input (core/TickInputProvider.hpp, S26): "live" for a plain run, "recording" and "replaying" once SetUp has made one of those, whatever
    // SetInputProvider installed for a plain run. SetInputProvider puts another source of input in (a queue the network fills) and is refused, false, for a session that is
    // recording or replaying (those two own their provider and the file it reads or writes) and for a null provider. The other order is refused too: SetUp, asked to record or to replay on a
    // session that was handed a provider, logs an error and returns false, and keeps the provider (one that asks for neither is a plain run and touches nothing).
    bool SetInputProvider(std::unique_ptr<TickInputProvider> provider);
    // The same for a game whose networked run may also be recorded (--record). A plain run is SetInputProvider. A recording takes a provider that says Recordable (the queue does) and
    // writes down what it hands each tick (RecordedInputProvider), so the file replays with no network; false, and the recording keeps its own, for one that does not. A replay refuses.
    // A recording that has reached its limit takes the provider as a plain run does.
    bool SetRecordableInputProvider(std::unique_ptr<TickInputProvider> provider);
    const char* InputKind() const;

    bool Recording() const { return m_recording != nullptr; }
    // Whether the recording reached its limit and takes no more ticks (it is still written by Finish).
    bool RecordingClosed() const { return m_recordingClosed; }
    bool Replaying() const { return m_replay != nullptr; }
    // How many ticks the file being replayed holds; 0 when nothing is being replayed.
    size_t ReplayTickCount() const { return m_replay ? m_replay->ticks.size() : 0; }
    // How many ticks a recording holds so far; 0 when nothing is being recorded. (The headless result line's `recorded=` for a recording.)
    size_t RecordingTickCount() const { return m_recording ? m_recording->ticks.size() : 0; }

    // Whether a --replay run disagreed with the hashes it was checked against, read by main() to choose the exit status
    // (a verification that reports failure only in its own log is one no CI job can act on), and the first disagreement: the
    // tick, the hash the file expected and the one the world had.
    bool Diverged() const { return m_replayDiverged; }
    uint64_t DivergedAtTick() const { return m_replayDivergedAtTick; }
    uint64_t ExpectedHash() const { return m_replayExpectedHash; }
    uint64_t ActualHash() const { return m_replayActualHash; }
    // WHY it diverged when the reason is not a pair of hashes (S19): a scene load the run made that the recording does not list, or listed
    // and the run never made, or in another mode or on another tick. Empty for a hash divergence (ExpectedHash and ActualHash are the
    // reason there), and for a replay that did not diverge. Finish prints "Replay diverged at tick T: <why>" for it.
    const std::string& DivergedWhy() const { return m_replayDivergedWhy; }

    // Whether a --replay run with --frames STOPPED ADVANCING, with recorded ticks left: the game was paused (or its time scale
    // set to 0) from per-frame code and nothing resumed it (TickPacer::ReplayIsStalled decides, SimulationDriver::Simulate asks). Noted
    // by the app's stall guard, with the tick it stopped at; Finish then says so in its own words.
    bool Stalled() const { return m_replayStalled; }
    void NoteStalled(uint64_t tick) {
        m_replayStalled = true;
        m_replayStalledAtTick = tick;
    }

private:
    // The run being written down, or the one being played back. At most one is ever set.
    std::unique_ptr<InputRecording> m_recording{};
    std::unique_ptr<InputRecording> m_replay{};
    // The limits of a recording (Paths), the levels kept so far, and whether it has stopped at one of them.
    uint64_t m_askedRecordLimit{0};
    uint64_t m_recordLimit{InputRecording::kMaxTicks};
    uint64_t m_maxWidgetLevels{InputRecording::kMaxWidgetLevels};
    uint64_t m_widgetLevels{0};
    // One past the last recorded tick whose widgets m_widgetLevels holds.
    size_t m_countedTicks{0};
    bool m_recordingClosed{false};
    // True when the recording has just stopped at one of its limits (or counts the tick about to be taken and returns false).
    bool closeRecordingAtItsLimit(const entt::registry& registry);
    bool save(const std::string& recordPath) const;
    // Who hands each tick its input. Live until SetUp makes a recording or a replay, or SetInputProvider installs another. The two files above are borrowed by theirs.
    std::unique_ptr<TickInputProvider> m_input{std::make_unique<LiveInputProvider>()};
    // m_input, when it is a provider being recorded: what the limit unwraps.
    RecordedInputProvider* m_recorded{nullptr};
    // SetInputProvider put one in, which a later SetUp to record or replay would silently replace.
    bool m_providerInstalled{false};

    // The first checkpoint a replay disagreed with, and whether there was one.
    //
    // Kept rather than acted on immediately: the run carries on to the end so the log shows how far the divergence spread, and
    // the exit status is decided once at the bottom. Reporting only the FIRST is the useful part - after a divergence every
    // later checkpoint disagrees too, and the tick that matters is the one where the two runs stopped being the same.
    bool m_replayDiverged{false};
    uint64_t m_replayDivergedAtTick{0};
    uint64_t m_replayExpectedHash{0};
    uint64_t m_replayActualHash{0};
    std::string m_replayDivergedWhy;
    DivergenceHook m_divergenceHook;

    // --state-dump (card HS17): the file, the tick it is asked for (none: at the first divergence), the recent ticks' hashes, kept
    // only while a file is asked for, and whether it has been written.
    std::string m_dumpPath;
    std::optional<uint64_t> m_dumpTick;
    std::optional<StateHash::HashRing> m_dumpRing;
    bool m_dumped{false};

    // The run stands at `tick`: kept in the ring, and written when it is the tick asked for. Nothing without a file to write.
    void noteStateAt(const entt::registry& registry, uint64_t tick);
    // Tells the hook and writes the file asked for at a divergence. Once, for the first one.
    void reportDivergence(const entt::registry& registry);
    void writeStateDump(const entt::registry& registry, uint64_t tick, const std::string& headline);

    // The first `load` line of the file being replayed that no applied load has matched yet (S19).
    // How many of the registry's used data assets (core/DataAssetRegistry.hpp) a replay has compared with the file's.
    size_t m_nextDataUse{0};
    // Holds the data assets the run has read since the last call to the file's, and `final`: a listed one it asked for and could not read.
    void checkDataAssets(const entt::registry& registry, uint64_t tick, bool final);

    size_t m_nextSceneLoad{0};

    // Keeps the FIRST divergence, as the checkpoint compare does, with its reason in words.
    void divergeOnSceneLoad(const entt::registry& registry, uint64_t tick, const std::string& why);

    // The comparison NoteSceneLoaded and NoteSceneOperation share: `load` is what the run just did, at `tick`.
    void noteLoadLine(const entt::registry& registry, uint64_t tick, const ReplaySceneLoad& load);

    // A --frames replay that a per-frame pause stopped, and the tick it stopped at (Stalled).
    bool m_replayStalled{false};
    uint64_t m_replayStalledAtTick{0};
};

} // namespace Supersonic
