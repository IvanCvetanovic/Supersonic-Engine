#pragma once

#include <array>
#include <string>
#include <vector>

#include "core/GpuTimings.hpp"
#include "core/Profiler.hpp"
#include "core/RenderSystem.hpp"
#include "core/SimCounts.hpp"

namespace Supersonic {

// THE TEXT A --frames RUN PRINTS WHEN IT EXITS, as pure functions of the samples it kept.
//
// The [Profiler] and [Counts] blocks were written out in line in SupersonicApp::Run, where their wording, the rule that leaves
// out a row that was zero all run, and the order of the rows could be looked at only by launching the engine on a device. Here
// they are strings: test_speed holds the wording, tools/speed.py parses exactly this text, and a block added to a run is a
// function added here and a line in Run().
//
// Each takes one entry per frame and prints the MEDIAN (the element at size/2 of the sorted column, an upper median for an even
// count) and the WORST, for the reason Run() gives: a mean is the number a single contended frame moves arbitrarily far.
// Every header is at the start of a line and every row is indented two spaces, so a parser ends a block at the next line that
// is not indented (tools/verify-frames.sh does, and is unaffected by a block added after [Counts]).
//
// A block is empty for no samples, except [Profiler], whose header was always printed, and [Gpu], which says it read nothing.
namespace RunReport {

using ZoneSample = std::array<double, Profiler::kZoneCount>;

// "release", or the Debug warning the profile carries: a Debug profile ranks the frame in an order a shipped game never sees.
const char* BuildConfigName();

// "[Profiler] CPU cost per frame over N frame(s), median and worst (<config>):" then one row per zone, in the zone order,
// "  Name: <median> ms (worst <worst> on frame <n>)". A zone whose median is under 0.005 ms and whose worst is under 0.05 ms
// is left out: it cost nothing, and a table of nothing buries the rows somebody came to read.
std::string FormatProfilerBlock(const std::vector<ZoneSample>& frames, const char* buildConfig);

// "[Counts] Per frame over N frame(s), median and worst:" then "  Name: <median> (worst <worst>)" for each RenderSystem::Stats
// counter that was not zero all run: Drawables drawn, culled, Blended, Draw calls, Pipeline binds, Mesh binds, Material binds,
// Particles, Shadow casters, Shadow culled, Skinned matrices, Shadow passes saved, Dropped draws (the draws the renderer refused
// because an instance buffer was full), the HUD image copies of HK13 (UI image uploads, UI upload bytes and UI uploads waiting),
// HK6's Depth prepass draws, Skinned dropped (the skinned models the joint palette had no room for), then, only in a scene with levels
// of detail, LOD 0 drawn, LOD 1 drawn, LOD 2 drawn, LOD 3+ drawn and Triangles drawn, and last Surface shader fallbacks (HK9) and
// Particle runs (HK14). An absent row is zero, which a reader may assume only after it has seen a row that is never absent in a run
// that drew something ("Drawables drawn").
std::string FormatCountsBlock(const std::vector<RenderSystem::Stats>& frames);

// "[Sim] Per frame over N frame(s), median and worst:" and the same rows for each SimCounts field, in the header's order,
// left out when zero all run.
std::string FormatSimBlock(const std::vector<SimCounts>& frames);

// "[Gpu] GPU time per frame over N frame(s) with a timestamp read, median and worst:" and one row per GpuZone (all of them,
// zero or not: the table is the point), "  Name: <median> ms (worst <worst> on frame <n>)", over the frames whose `valid` is
// set; `n` is the frame the timing is OF. With none valid: "[Gpu] No GPU timestamp was read" and, when given, ": <unavailable>".
std::string FormatGpuBlock(const std::vector<GpuTimings>& frames, const std::string& unavailable);

} // namespace RunReport

} // namespace Supersonic
