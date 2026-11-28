#pragma once

// WHAT A FRAME SAYS ABOUT ITSELF: the numbers a log line and an on-screen readout carry.
//
// A developer cannot attach a profiler to a player's phone, and the log of an installed Android app is in private storage no
// file manager shows. So when a phone is "too laggy" the only evidence is what the game itself writes down and lets the
// player send: how long the frames were, and how that time split between waiting for the GPU, the game's own work, recording
// the scene and the other parts of a frame (Profiler.hpp's zones). That separates a GPU-bound phone from a CPU-bound one, and
// the controller of DynamicResolution.hpp cannot do it by itself (it sees a frame's length, not what the frame waited for).
//
// This file is the arithmetic and the wording and nothing else - no Vulkan, no clock, no ImGui - so a test feeds it frames and
// reads the text. PerfOverlay.hpp is the part that shows it and shares it.

#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace Supersonic {

// The parts of one loop iteration a perf line splits it into, in the order of FramePerfSample::partMs.
// Wait is the CPU blocked on the GPU or the display (the fences and the acquire inside DrawFrame); Game is everything a
// game's layers did (their tick and their update); Scene is the recording and submitting of the scene's draws; Drain is
// time spent waiting for a queue or a device to go idle, which is a stall of its own wherever it happens (a texture's first
// use, a mesh upload, a resize) and is also counted inside the zone it happened in.
enum class PerfPart : std::size_t { Wait, Prepare, Shadow, Scene, Sync, Game, Transform, Ui, Drain, Count };

constexpr std::size_t kPerfPartCount = static_cast<std::size_t>(PerfPart::Count);

const char* PerfPartName(PerfPart part);

struct FramePerfSample {
    // The whole iteration, measured by the wall clock and not clamped (the simulation's own delta is clamped to 100 ms; a
    // readout must not be).
    float frameSeconds{0.0f};
    std::array<float, kPerfPartCount> partMs{};
    int ticks{0};    // simulation ticks the iteration ran
    int drains{0};   // idle waits it made

    // What the GPU's own timestamps said about a frame, when a read came back (renderer/GpuTimer.hpp, GameManifest::gpuTimers).
    // The read is of a frame two before the one this sample is of, so these are the GPU time of SOME recent frame and not of
    // this one, and a sample whose read did not come back has gpuValid false and these zero. Appended last, so no positional
    // initialiser written before they existed changes meaning.
    bool gpuValid{false};
    float gpuMs{0.0f};          // first stamp to last
    float gpuShadowMs{0.0f};
    float gpuSceneMs{0.0f};
    float gpuPostMs{0.0f};
};

struct FramePerfSummary {
    int frames{0};
    double seconds{0.0};
    float fps{0.0f};       // frames over seconds
    float medianMs{0.0f};
    float p95Ms{0.0f};
    float maxMs{0.0f};
    int over33{0};         // frames longer than 33.4 ms (under 30 fps)
    int over100{0};
    float ticksPerFrame{0.0f};
    int drains{0};
    std::array<float, kPerfPartCount> meanPartMs{};

    // The GPU time, as a mean over the frames that had a read (gpuFrames of the frames above); zero and gpuFrames 0 when
    // none did, which is every run without GameManifest::gpuTimers. NOT part of the frame's time and not a share of it.
    int gpuFrames{0};
    float gpuMs{0.0f};
    float gpuShadowMs{0.0f};
    float gpuSceneMs{0.0f};
    float gpuPostMs{0.0f};
};

// Frames gathered until a window of time is full. Take() summarises them and starts the next window.
class FramePerfWindow {
public:
    // A frame that is not a measurement (zero, negative) counts for nothing. A long one does count: a hitch is what a
    // readout is for.
    void Add(const FramePerfSample& sample);

    int Frames() const { return static_cast<int>(m_samples.size()); }
    double Seconds() const { return m_seconds; }
    bool Ready(double seconds, int minimumFrames = 10) const;

    FramePerfSummary Take();

private:
    std::vector<FramePerfSample> m_samples;
    double m_seconds{0.0};
};

// One log line for a summary, in the style of the engine's others: "Perf: 17.2 fps, frame 58.1 ms (p95 80, max 130, 40 over
// 33), wait 41.2 game 12.0 ...". `suffix` is the caller's own state (scale, sizes, present mode), appended after a comma.
// Short enough to survive a viewer that cuts a log line at 170 characters. When frames had a GPU read, ", gpu 8.2 (scene 6.1,
// shadow 1.2, post 0.9)" comes after the ticks and BEFORE the suffix; a run without GPU timers prints exactly what it always did.
// That segment is about 45 characters, ahead of the suffix, so a viewer that cuts at 170 loses that much more of the suffix (a
// suffix like "scale 0.50 800x360 of 1600x720, 4x, Mailbox" was already past 170): the price of asking for the timers, and the
// reason a game that sets gpuTimers puts what it must not lose at the front of its suffix.
std::string FormatPerfLine(const FramePerfSummary& summary, const std::string& suffix);

// The same numbers as the lines of an on-screen readout (three lines, none longer than 56 characters; a fourth, the GPU's
// time marked as not the frame's, only when frames had a GPU read, and held to the same 56 at the times of a real frame:
// no unit, and whole milliseconds from a hundred up).
std::vector<std::string> FormatPerfReadout(const FramePerfSummary& summary);

// A one-line verdict from the split, for a reader who does not want the numbers: where the frame's time went.
// "GPU or display bound" when the CPU waited for most of the frame; "CPU bound" when it barely waited; "mixed" between; and
// "stalls" when idle waits alone are a large share.
std::string PerfVerdict(const FramePerfSummary& summary);

} // namespace Supersonic
