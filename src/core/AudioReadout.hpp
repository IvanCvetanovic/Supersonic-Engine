#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "core/AudioTypes.hpp"

namespace Supersonic {

// The words an AudioDiagnostics is said in (S34): the perf overlay and report, the perf log line and the `[Audio]` block of a run.
// Pure functions of the struct, so a test holds them to exact strings. Numbers are written with a point whatever the locale says.

// Whether there is anything to say: an output, and at least one voice since the engine was made. A game that never played a sound
// sees no change in its report or its log line.
bool AudioWorthReporting(const AudioDiagnostics& diagnostics);

// One line for the perf log.
std::string FormatAudioLine(const AudioDiagnostics& diagnostics);

// For the report and the overlay: the engine's summary, then one line a voice up to `maxVoiceRows`, then "and N more".
std::vector<std::string> FormatAudioReadout(const AudioDiagnostics& diagnostics, std::size_t maxVoiceRows = 6);

// What the master limiter did over the run (HK17), as one line; empty while it has turned nothing down.
std::string FormatAudioLimiterLine(const AudioDiagnostics& diagnostics);

// What the device says of its stream, as one line (the summary's last, and the editor's).
std::string FormatAudioStreamLine(const AudioDiagnostics& diagnostics);

// The `[Audio]` block a run prints at its end: the summary lines, indented two spaces, with no voice lines.
std::string FormatAudioBlock(const AudioDiagnostics& diagnostics);

} // namespace Supersonic
