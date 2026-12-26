#include "core/RunReport.hpp"

#include <algorithm>
#include <locale>
#include <sstream>

namespace Supersonic::RunReport {

namespace {

// A stream that formats as std::cout did when these blocks were printed in line: default precision, no grouping, whatever the
// process's global locale says about a decimal point not being allowed to change a number a script parses.
std::ostringstream makeStream() {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    return out;
}

template <typename Sample, typename Field>
struct Row {
    const char* name;
    Field Sample::*field;
};

// Median and worst of one counter over the frames, and whether the row is printed (not zero all run).
template <typename Sample>
void appendCounterRows(std::ostringstream& out, const std::vector<Sample>& frames,
                       const std::vector<Row<Sample, uint32_t>>& rows) {
    std::vector<uint32_t> column;
    column.reserve(frames.size());
    for (const auto& row : rows) {
        column.clear();
        uint32_t worst = 0;
        for (const Sample& frame : frames) {
            column.push_back(frame.*row.field);
            worst = std::max(worst, frame.*row.field);
        }

        const std::size_t middle = column.size() / 2;
        std::nth_element(column.begin(), column.begin() + static_cast<std::ptrdiff_t>(middle), column.end());

        // A counter that stayed at zero all run is left out, as a zone that cost nothing is. Printing nine zeroes for a scene
        // with no shadows and no particles buries the two numbers somebody came to read.
        if (column[middle] == 0 && worst == 0) continue;

        out << "  " << row.name << ": " << column[middle] << " (worst " << worst << ")\n";
    }
}

} // namespace

// The build configuration, because without it the numbers mean nothing. A Debug build of this engine is between three and two
// hundred times slower per zone than a Release one - EnTT's lookups and GLM's operators are entirely unoptimised - so a Debug
// profile ranks the frame in an order a shipped game never sees. Reporting a measurement without saying what was measured is the
// same defect as reporting a mean and calling it typical.
const char* BuildConfigName() {
#ifdef NDEBUG
    return "release";
#else
    return "DEBUG - see ARCHITECTURE section 4d";
#endif
}

std::string FormatProfilerBlock(const std::vector<ZoneSample>& frames, const char* buildConfig) {
    std::ostringstream out = makeStream();
    out << "[Profiler] CPU cost per frame over " << frames.size() << " frame(s), median and worst (" << buildConfig << "):\n";

    std::vector<double> column;
    column.reserve(frames.size());
    for (std::size_t zone = 0; zone < Profiler::kZoneCount; ++zone) {
        column.clear();
        double worst = 0.0;
        std::size_t worstFrame = 0;
        for (std::size_t f = 0; f < frames.size(); ++f) {
            column.push_back(frames[f][zone]);
            // WHICH frame, not only how bad. A twenty-millisecond worst case on frame one is a scene loading; the same number
            // on frame four hundred is a stall in play, and the two want completely different work.
            if (frames[f][zone] > worst) {
                worst = frames[f][zone];
                worstFrame = f + 1;
            }
        }
        if (column.empty()) continue;

        // nth_element, not a full sort: the median is the only order statistic wanted and this runs once per zone at exit.
        const std::size_t middle = column.size() / 2;
        std::nth_element(column.begin(), column.begin() + static_cast<std::ptrdiff_t>(middle), column.end());
        const double median = column[middle];

        if (median < 0.005 && worst < 0.05) continue;
        out << "  " << Profiler::Name(static_cast<ProfileZone>(zone)) << ": " << median << " ms (worst " << worst
            << " on frame " << worstFrame << ")\n";
    }
    return out.str();
}

std::string FormatCountsBlock(const std::vector<RenderSystem::Stats>& frames) {
    if (frames.empty()) return {};

    using Stats = RenderSystem::Stats;
    static const std::vector<Row<Stats, uint32_t>> kCounters = {
        {"Drawables drawn", &Stats::drawn},
        {"Drawables culled", &Stats::culled},
        {"Blended drawables", &Stats::transparentDrawn},
        {"Draw calls", &Stats::drawCalls},
        {"Pipeline binds", &Stats::pipelineBinds},
        {"Mesh binds", &Stats::meshBinds},
        {"Material binds", &Stats::materialBinds},
        {"Particles", &Stats::particlesDrawn},
        {"Shadow casters", &Stats::shadowDrawn},
        {"Shadow culled", &Stats::shadowCulled},
        {"Skinned matrices", &Stats::skinnedMatrices},
        {"Shadow passes saved", &Stats::shadowPassesSkipped},
        // After the rows a parser already reads, so those keep their places. The refusal counter the renderer has kept since planning
        // was split out and nothing printed: a frame that silently declined to draw part of the scene looked, in every counter
        // the engine had, like one that drew all of it.
        {"Dropped draws", &Stats::dropped},
        // HK13, after it, so the earlier rows keep their places.
        {"UI image uploads", &Stats::uiUploadsRecorded},
        {"UI upload bytes", &Stats::uiUploadBytes},
        {"UI uploads waiting", &Stats::uiUploadsPending},
        // HK6: the depth prepass's draws, zero in a frame that asked for no scene depth.
        {"Depth prepass draws", &Stats::depthPrepassDraws},
        // And the skinned models left out of the joint palette (HK1), which draw in the bind pose. After the others for the same
        // reason, and printed only when a frame had one.
        {"Skinned dropped", &Stats::skinnedDropped},
        // Levels of detail (HK3), last, and only in a scene with levels: what was drawn at each level, and every drawable's triangles.
        {"LOD 0 drawn", &Stats::lodDrawn0},
        {"LOD 1 drawn", &Stats::lodDrawn1},
        {"LOD 2 drawn", &Stats::lodDrawn2},
        {"LOD 3+ drawn", &Stats::lodDrawnFar},
        {"Triangles drawn", &Stats::lodTriangles},
        // And the draws whose own surface shader could not be built (HK9), last again.
        {"Surface shader fallbacks", &Stats::surfaceFallbacks},
        // And the particle pass's draws when it took more than one (HK14), last again.
        {"Particle runs", &Stats::particleRuns},
        // HK15: the HUD's element visits (UIDrawCounts, core/UISystem.hpp), zero and so left out with no HUD. Last, for the same reason.
        {"UI element visits", &Stats::uiElementVisits},
        // HP4: decal quads drawn, left out with none. Last, for the same reason.
        {"Decals", &Stats::decalsDrawn},
        // HP2: second views (core/CameraViews.hpp) and what the camera masks left out, zero and so left out with one camera that draws every layer. Last again.
        {"Overlay views", &Stats::overlayViews},
        {"Overlay drawn", &Stats::overlayDrawn},
        {"Layer hidden", &Stats::layerHidden},
        // HP3: render textures (core/RenderTextures.hpp), left out with none. What was drawn inside them is in "Drawn". Last again.
        {"Render textures", &Stats::renderTextureViews},
        {"Render textures skipped", &Stats::renderTextureSkipped},
        {"Render texture pixels", &Stats::renderTexturePixels},
    };

    std::ostringstream out = makeStream();
    out << "[Counts] Per frame over " << frames.size() << " frame(s), median and worst:\n";
    appendCounterRows(out, frames, kCounters);
    return out.str();
}

std::string FormatSimBlock(const std::vector<SimCounts>& frames) {
    if (frames.empty()) return {};

    // The table the fields are declared in (core/SimCounts.hpp), so a field added there is printed here.
    std::vector<Row<SimCounts, uint32_t>> rows;
    rows.reserve(kSimCountsFields.size());
    for (const SimCountsField& field : kSimCountsFields) rows.push_back({field.label, field.member});

    std::ostringstream out = makeStream();
    out << "[Sim] Per frame over " << frames.size() << " frame(s), median and worst:\n";
    appendCounterRows(out, frames, rows);
    return out.str();
}

std::string FormatGpuBlock(const std::vector<GpuTimings>& frames, const std::string& unavailable) {
    std::vector<const GpuTimings*> read;
    for (const GpuTimings& timings : frames) {
        if (timings.valid) read.push_back(&timings);
    }

    std::ostringstream out = makeStream();
    if (read.empty()) {
        out << "[Gpu] No GPU timestamp was read";
        if (!unavailable.empty()) out << ": " << unavailable;
        out << "\n";
        return out.str();
    }

    out << "[Gpu] GPU time per frame over " << read.size() << " frame(s) with a timestamp read, median and worst:\n";
    std::vector<float> column;
    column.reserve(read.size());
    for (std::size_t zone = 0; zone < kGpuZoneCount; ++zone) {
        column.clear();
        float worst = 0.0f;
        uint64_t worstFrame = read.front()->frame;
        for (const GpuTimings* timings : read) {
            column.push_back(timings->ms[zone]);
            if (timings->ms[zone] > worst) {
                worst = timings->ms[zone];
                worstFrame = timings->frame;
            }
        }
        const std::size_t middle = column.size() / 2;
        std::nth_element(column.begin(), column.begin() + static_cast<std::ptrdiff_t>(middle), column.end());
        out << "  " << GpuZoneName(static_cast<GpuZone>(zone)) << ": " << column[middle] << " ms (worst " << worst
            << " on frame " << worstFrame << ")\n";
    }
    return out.str();
}

} // namespace Supersonic::RunReport
