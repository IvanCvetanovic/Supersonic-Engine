#include "core/AudioReadout.hpp"

#include <algorithm>
#include <iomanip>
#include <locale>
#include <sstream>

namespace Supersonic {
namespace {

// A number with a fixed count of places and a point for the point, whatever the program's locale is.
std::string fixed(double value, int places) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(places) << value;
    return out.str();
}

// A count that may be unknown (-1): said as unknown, never as a healthy 0.
std::string counted(int64_t value) {
    return value < 0 ? std::string("unknown") : std::to_string(value);
}

std::string latency(double seconds) {
    return seconds < 0.0 ? std::string("unknown") : fixed(seconds * 1000.0, 1) + " ms";
}

// The meter's sides, one for a mono output.
std::string sides(const float (&values)[2], uint32_t channels) {
    std::string said = fixed(values[0], 3);
    if (channels >= 2) said += " " + fixed(values[1], 3);
    return said;
}

std::string milliseconds(uint64_t nanos) {
    return fixed(static_cast<double>(nanos) / 1.0e6, 3);
}

// The groups a duck rule holds down now, and by how much (HK17); empty while none is.
std::string duckLine(const AudioDiagnostics& d) {
    std::string line;
    for (const AudioGroupRow& group : d.groups) {
        if (group.duck < 1.0f) line += (line.empty() ? "duck " : ", ") + group.name + " " + fixed(group.duck, 2);
    }
    return line;
}

// What the run says of the engine as a whole: the perf report's and the [Audio] block's lines.
std::vector<std::string> summaryLines(const AudioDiagnostics& d) {
    if (!d.available) return {"unavailable: " + d.status};
    const uint64_t mean = d.cost.blocks ? d.cost.totalNanos / d.cost.blocks : 0;
    std::vector<std::string> lines = {
        "backend " + std::string(d.stream.backend) + ", " + std::to_string(d.sampleRate) + " Hz, " + std::to_string(d.channels) +
            " channel(s)" + (d.stale ? ", stale" : ""),
        "voices " + std::to_string(d.stats.voices) + ", peak " + std::to_string(d.stats.peakVoices) + " (virtual " +
            std::to_string(d.stats.virtualVoices) + "), stolen " + std::to_string(d.stats.stolen) + ", refused " +
            std::to_string(d.stats.refused) + ", virtualised " + std::to_string(d.stats.virtualised) + ", events dropped " +
            std::to_string(d.stats.eventsDropped),
        "master peak " + sides(d.master.peak, d.channels) + ", rms " + sides(d.master.rms, d.channels) + ", highest " +
            sides(d.master.highest, d.channels),
        "mix " + std::to_string(d.cost.blocks) + " blocks, " + std::to_string(d.cost.frames) + " frames, mean " + milliseconds(mean) +
            " ms, max " + milliseconds(d.cost.maxNanos) + " ms",
        FormatAudioStreamLine(d),
    };
    // Said only while there is something to say, so a game that uses neither reads as it did.
    for (std::string line : {FormatAudioLimiterLine(d), duckLine(d)}) {
        if (!line.empty()) lines.push_back(std::move(line));
    }
    return lines;
}

// The clip's file name, which is what a person recognises it by; a generated clip's name has no folder and is whole.
std::string fileNameOf(const std::string& path) {
    if (path.empty()) return "(unnamed)";
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string groupNameOf(const AudioDiagnostics& d, uint8_t slot) {
    for (const AudioGroupRow& group : d.groups) {
        if (group.group == slot) return group.name;
    }
    return "group " + std::to_string(static_cast<unsigned>(slot));
}

std::string voiceLine(const AudioDiagnostics& d, const AudioVoiceInfo& voice) {
    const auto seconds = [](double value) { return value < 0.0 ? std::string("?") : fixed(value, 1); };
    std::string line = fileNameOf(voice.path) + " (" + groupNameOf(d, voice.row.group) + ") vol " + fixed(voice.row.volume, 2) +
                       ", " + seconds(voice.row.positionSeconds) + " of " + seconds(voice.row.durationSeconds) + " s";
    if (voice.row.isVirtual) line += ", virtual";
    if (voice.row.paused) line += ", paused";
    return line;
}

} // namespace

std::string FormatAudioLimiterLine(const AudioDiagnostics& d) {
    if (d.stats.limitedFrames == 0) return {};
    return "limiter " + std::to_string(d.stats.limitedFrames) + " frames turned down, deepest " + fixed(d.stats.maxReductionDb, 1) + " dB";
}

std::string FormatAudioStreamLine(const AudioDiagnostics& d) {
    return "stream " + std::to_string(d.stream.callbacks) + " callbacks, underruns " + counted(d.stream.underruns) + ", glitches " +
           counted(d.stream.deviceGlitches) + ", latency " + latency(d.stream.latencySeconds);
}

bool AudioWorthReporting(const AudioDiagnostics& diagnostics) {
    return diagnostics.available && diagnostics.stats.peakVoices > 0;
}

std::string FormatAudioLine(const AudioDiagnostics& d) {
    if (!d.available) return "audio unavailable";
    return "audio " + std::string(d.stream.backend) + ": " + std::to_string(d.stats.voices) + " voices (peak " +
           std::to_string(d.stats.peakVoices) + "), master " + fixed(std::max(d.master.peak[0], d.master.peak[1]), 3) + ", mix max " +
           milliseconds(d.cost.maxNanos) + " ms, underruns " + counted(d.stream.underruns);
}

std::vector<std::string> FormatAudioReadout(const AudioDiagnostics& diagnostics, std::size_t maxVoiceRows) {
    std::vector<std::string> lines = summaryLines(diagnostics);
    const std::size_t shown = std::min(maxVoiceRows, diagnostics.voices.size());
    for (std::size_t i = 0; i < shown; ++i) lines.push_back(voiceLine(diagnostics, diagnostics.voices[i]));
    if (shown < diagnostics.voices.size()) lines.push_back("and " + std::to_string(diagnostics.voices.size() - shown) + " more");
    return lines;
}

std::string FormatAudioBlock(const AudioDiagnostics& diagnostics) {
    std::string block = "[Audio]\n";
    for (const std::string& line : summaryLines(diagnostics)) block += "  " + line + "\n";
    return block;
}

} // namespace Supersonic
