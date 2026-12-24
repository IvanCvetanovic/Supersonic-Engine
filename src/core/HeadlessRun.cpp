#include "core/HeadlessRun.hpp"
#include "core/Assert.hpp"

#include "core/Application.hpp"
#include "core/LaunchOptions.hpp"
#include "core/RecordingSession.hpp"
#include "core/SimulationHost.hpp"
#include "platform/WindowBackend.hpp"

#include <cstdio>
#include <iostream>
#include <locale>
#include <sstream>

namespace Supersonic {

// THE VERDICT (HU17, C6), as one pure function of what a finished run knew, so that a suite holds each fact on its own and a process run needs only to
// feed it. The order is the one LaunchOptions::ReplayFailure says in: a divergence first (its tick and both hashes have been printed), then a stall.
// SHORT is the new word, and it is HERE and not in ReplayFailure: a person closing the window of a windowed replay must still exit 0 as today, and only a
// run nobody watches has to treat a third of a recording as not a pass.
HeadlessResult HeadlessVerdict(const HeadlessFacts& facts) {
    if (facts.diverged) return HeadlessResult::Diverged;
    // The stall guard sets the quit latch as well as the flag, so a stalled run is also a "quit before the end" and must not be read as a short one.
    if (facts.stalled) return HeadlessResult::Stalled;
    if (facts.quit) {
        // With --frames, the frames asked for are the end, and fewer frames than that is short. Without it a replay's end is its last recorded tick.
        if (facts.framesGiven) {
            if (facts.framesRun < facts.framesAsked) return HeadlessResult::Short;
        } else if (facts.replaying && facts.ticksReached < facts.recordedTicks) {
            return HeadlessResult::Short;
        }
    }
    return HeadlessResult::Ok;
}

const char* HeadlessResultName(HeadlessResult result) {
    switch (result) {
    case HeadlessResult::Ok: return "ok";
    case HeadlessResult::Diverged: return "diverged";
    case HeadlessResult::Stalled: return "stalled";
    case HeadlessResult::Short: return "short";
    }
    return "ok";
}

int HeadlessExitCode(HeadlessResult result) {
    return result == HeadlessResult::Ok ? 0 : 1;
}

// A replay a --frames ended is a prefix, which the windowed app counts as a pass (every checkpoint inside it was compared); what it must not be is
// silent about the ticks it never ran, since nobody is watching.
std::string HeadlessCutShortNote(const HeadlessFacts& facts) {
    if (!facts.replaying || !facts.framesGiven || facts.quit || facts.ticksReached >= facts.recordedTicks) return {};
    std::ostringstream note;
    note.imbue(std::locale::classic());
    note << "[Headless] note: --frames " << facts.framesAsked << " ended the replay at tick " << facts.ticksReached << " of " << facts.recordedTicks
         << ": recorded tick(s) " << facts.ticksReached << " to " << (facts.recordedTicks - 1)
         << " were not run (a prefix counts as a pass, as in the windowed app)";
    return note.str();
}

std::string FormatHeadlessLine(const HeadlessSummary& summary) {
    // The C locale and nine significant digits, which is what a float needs to come back as the same float through `--fixed-step <s>`.
    std::ostringstream line;
    line.imbue(std::locale::classic());
    line.precision(9);
    line << "[Headless] scene=" << summary.scene << " step=" << summary.step << " frames=" << summary.frames << " ticks=" << summary.ticks << " recorded=";
    if (summary.hasRecorded) {
        line << summary.recorded;
    } else {
        line << '-';
    }
    char hash[17];
    std::snprintf(hash, sizeof(hash), "%016llx", static_cast<unsigned long long>(summary.hash));
    line << " hash=" << hash << " result=" << HeadlessResultName(summary.result);
    return line.str();
}

// THE VERB (HU17, C6). The run, in the card's words: `frame = 0; while (!QuitRequested()) { frames given and frame >= frames: break; no --frames and the
// replay has no tick for the clock's tick: break; ++frame; RunFrame(step); }`, then the session's Finish.
//
// THE EXHAUSTION TEST IS AT THE TOP OF THE LOOP, not after the frame in which the recording ran out. That frame's successor would run
// InterpolationSystem::BeginTick (so `previous = current`), abandon the tick (the recording has none), and Apply at alpha 1 would write the CURRENT pose, where the
// recorded run's final checkpoint hashed the pose after Apply at alpha 0 (the pose BEFORE the last tick): on any world with an InterpolatedTransformComponent that is
// a false divergence, and Magic Portals' worlds have one. With --frames the run is exactly that many frames, like the windowed app, so a recorded run's frame count can
// always be matched; without it the recording ends the run, which equals the recorded run's frame count only for a recording made at one tick a frame (the file records
// no frame step and no frame count: a replay is valid at the step it was recorded at, and the step used is printed).
//
// It has a handler of its own: it runs before main's `try` (src/main.cpp) and a game's main may not have one, so a throw from the constructor, a layer's OnAttach or a tick
// would otherwise terminate the process. Every way out that is not the end of the run is 2, and says so on stderr in one line led by `[Headless]`.
int RunHeadless(const LaunchOptions& options, const GameManifest* manifest, const HeadlessAttach& attach, const HeadlessStreams& streams) {
    std::ostream& err = streams.err != nullptr ? *streams.err : std::cerr;
#if !SUPERSONIC_WINDOW_GLFW
    // A platform whose window is the platform's (Android, iOS): the run this replaces is the one that has none, and nothing here has been run on those targets.
    (void)options;
    (void)manifest;
    (void)attach;
    err << "[Headless] refused: --headless is not supported where the window is the platform's (this build has no desktop window system)" << std::endl;
    return 2;
#else
    // Declared here and not above: the branch above never writes the result line, and an unused reference is a warning (an error under SUPERSONIC_WERROR) there.
    std::ostream& out = streams.out != nullptr ? *streams.out : std::cout;
    try {
        // A game's main may build its options without the parser, whose refusal this repeats: with no --frames and no recording to play nothing ends the run.
        if (options.maxFrames <= 0 && options.replayPath.empty()) {
            err << "[Headless] refused: a headless run needs --frames <n> or --replay <file>: with no window there is nothing to close" << std::endl;
            return 2;
        }
        if (!options.recordPath.empty() && options.maxFrames <= 0) {
            err << "[Headless] refused: --record needs --frames <n>: a recording ends where the run does" << std::endl;
            return 2;
        }

        // --fail-on-ensure counts the failures of this run alone: the count is the process's and starts where it is.
        const std::uint64_t ensuresBefore = Assert::FailureCount();

        // The player's folder for this run, before the first layer attaches and resolves it. Idempotent.
        options.ApplyUserDataRoot();
        options.ApplyLogLevels();
        SimulationHost host(options, manifest);
        if (attach) attach(host);

        const bool framesGiven = options.maxFrames > 0;
        const float step = host.Step();
        long long frame = 0;
        while (!Application::QuitRequested()) {
            if (framesGiven && frame >= options.maxFrames) break;
            if (!framesGiven && host.ReplayExhausted()) break;
            ++frame;
            host.RunFrame(step);
        }

        // The session's own verdict lines first (unchanged words: the scripts grep them), and the file written for a recording.
        if (!host.Finish(out)) {
            err << "[Headless] the recording could not be written: " << options.recordPath << std::endl;
            return 2;
        }

        // What it knew, read AFTER Finish: its final compare can be what finds a divergence.
        HeadlessFacts facts;
        const RecordingSession& session = host.Session();
        facts.replaying = session.Replaying();
        facts.diverged = session.Diverged();
        facts.stalled = session.Stalled();
        facts.quit = Application::QuitRequested();
        facts.framesGiven = framesGiven;
        facts.framesAsked = options.maxFrames;
        facts.framesRun = frame;
        facts.ticksReached = host.Tick();
        facts.recordedTicks = session.ReplayTickCount();
        const HeadlessResult result = HeadlessVerdict(facts);

        HeadlessSummary summary;
        summary.scene = host.StartupScene();
        summary.step = step;
        summary.frames = frame;
        summary.ticks = facts.ticksReached;
        summary.hasRecorded = session.Replaying() || session.Recording();
        summary.recorded = session.Replaying() ? session.ReplayTickCount() : session.RecordingTickCount();
        summary.hash = host.Hash();
        summary.result = result;

        // The layers detach HERE, with the world whole and the hash already read, and inside this try: OnDetach is game code, so a throw from it is `[Headless] fatal:` and exit 2
        // with no result line (the run did not reach an end it can vouch for), where it was std::terminate out of the host's noexcept destructor after the line had been printed.
        host.Detach();

        out << FormatHeadlessLine(summary) << std::endl;
        if (const std::string note = HeadlessCutShortNote(facts); !note.empty()) err << note << std::endl;
        if (result == HeadlessResult::Diverged || result == HeadlessResult::Stalled) {
            err << "[Headless] " << LaunchOptions::ReplayFailure(result == HeadlessResult::Diverged, result == HeadlessResult::Stalled) << std::endl;
        } else if (result == HeadlessResult::Short) {
            err << "[Headless] the run was ended by a quit at frame " << frame << " (tick " << facts.ticksReached << ") before "
                << (framesGiven ? "the " + std::to_string(options.maxFrames) + " frames it was asked for"
                                : "the recording's last tick, " + std::to_string(facts.recordedTicks))
                << "; nobody is watching, so that is not a pass" << std::endl;
        }
        if (const std::uint64_t failed = Assert::FailureCount() - ensuresBefore; options.failOnEnsure && failed > 0) {
            err << "[Headless] " << failed << " ensure(s) failed; failing the run (--fail-on-ensure)" << std::endl;
            return 1;
        }
        return HeadlessExitCode(result);
    } catch (const HeadlessRefusal& refusal) {
        err << "[Headless] " << refusal.what() << std::endl;
        return 2;
    } catch (const std::exception& error) {
        err << "[Headless] fatal: " << error.what() << std::endl;
        return 2;
    } catch (...) {
        err << "[Headless] fatal: unknown exception" << std::endl;
        return 2;
    }
#endif
}

} // namespace Supersonic
