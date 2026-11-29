#include "core/HeadlessRun.hpp"

#include <cstdio>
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

} // namespace Supersonic
