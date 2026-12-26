#include "core/ClipEvents.hpp"
#include "core/AssetIO.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

#include "core/Json.hpp"
#include "core/Log.hpp"

namespace Supersonic {
namespace ClipEvents {

std::string SidecarPath(const std::string& modelPath) {
    return modelPath + ".events.json";
}

ApplyResult Apply(const std::string& text, std::vector<AnimationClip>& clips) {
    ApplyResult result;
    for (AnimationClip& clip : clips) clip.events.clear();

    Json::Value root;
    std::string error;
    if (!Json::Parse(text, root, error)) {
        result.warnings.push_back("it is not JSON (" + error + ")");
        return result;
    }
    if (!root.IsObject() || !root["events"].IsArray()) {
        result.warnings.push_back("it has no \"events\" list");
        return result;
    }
    result.parsed = true;

    const auto drop = [&](size_t index, const std::string& why) {
        ++result.dropped;
        result.warnings.push_back("event " + std::to_string(index) + " " + why);
    };

    size_t index = 0;
    for (const Json::Value& entry : root["events"].AsArray()) {
        const size_t at = index++;
        if (!entry.IsObject()) {
            drop(at, "is not an object");
            continue;
        }
        const std::string clipName = entry["clip"].AsString();
        AnimationClip* clip = nullptr;
        for (AnimationClip& candidate : clips) {
            if (candidate.name == clipName) {
                clip = &candidate;
                break;
            }
        }
        if (clip == nullptr) {
            drop(at, "names the clip '" + clipName + "', which the model does not have");
            continue;
        }
        const double time = entry["time"].AsNumber(-1.0);
        if (!entry["time"].IsNumber() || !std::isfinite(time) || time < 0.0 || time > static_cast<double>(clip->duration)) {
            drop(at, "of clip '" + clipName + "' has a time that is not a number from 0 to the clip's length");
            continue;
        }
        if (!entry["name"].IsString() || entry["name"].AsString().empty()) {
            drop(at, "of clip '" + clipName + "' has no name");
            continue;
        }
        if (clip->events.size() >= kMaxEventsPerClip) {
            drop(at, "is past the " + std::to_string(kMaxEventsPerClip) + " events a clip keeps ('" + clipName + "')");
            continue;
        }
        clip->events.push_back({static_cast<float>(time), entry["name"].AsString()});
    }

    for (AnimationClip& clip : clips) {
        std::stable_sort(clip.events.begin(), clip.events.end(),
                         [](const AnimationEventKey& a, const AnimationEventKey& b) { return a.time < b.time; });
        result.attached += clip.events.size();
    }
    return result;
}

void Load(const std::string& modelPath, std::vector<AnimationClip>& clips) {
    for (AnimationClip& clip : clips) clip.events.clear();

    const std::string path = SidecarPath(modelPath);
    const std::unique_ptr<std::istream> in = AssetIO::Open(path, std::ios::binary);
    if (!in) return;
    std::ostringstream text;
    text << in->rdbuf();

    const ApplyResult result = Apply(text.str(), clips);
    for (const std::string& warning : result.warnings) {
        SUPERSONIC_LOG_WARN("ClipEvents") << path << ": " << warning << " (dropped)." << std::endl;
    }
    SUPERSONIC_LOG_INFO("ClipEvents") << path << ": " << result.attached << " event(s) attached, " << result.dropped
                                      << " dropped." << std::endl;
}

CrossResult Crossed(const std::vector<AnimationEventKey>& events, float duration, bool loop, float from, float delta,
                    std::vector<uint32_t>& keys) {
    if (!(duration > 0.0f) || !std::isfinite(duration) || !std::isfinite(from) || !std::isfinite(delta) || delta == 0.0f) {
        return CrossResult{};
    }
    // The sum AnimationSystem::Advance makes, in float, so a clip is held to the clock it actually shows.
    const float advanced = from + delta;
    if (!std::isfinite(advanced)) return CrossResult{};
    return CrossedBetween(events, duration, loop, static_cast<double>(from), static_cast<double>(advanced), keys);
}

CrossResult CrossedBetween(const std::vector<AnimationEventKey>& events, float duration, bool loop, double from, double to,
                           std::vector<uint32_t>& keys) {
    CrossResult result;
    if (!(duration > 0.0f) || !std::isfinite(duration) || !std::isfinite(from) || !std::isfinite(to) || from == to) {
        return result;
    }

    // Sorted by time, so the keys at or after / before a time are one binary search each. `lower` is the first key whose time
    // is >= t, `upper` the first whose time is > t.
    const auto lower = [&](double t) {
        return static_cast<uint32_t>(std::lower_bound(events.begin(), events.end(), t,
                                                      [](const AnimationEventKey& key, double v) { return static_cast<double>(key.time) < v; }) -
                                     events.begin());
    };
    const auto upper = [&](double t) {
        return static_cast<uint32_t>(std::upper_bound(events.begin(), events.end(), t,
                                                      [](double v, const AnimationEventKey& key) { return v < static_cast<double>(key.time); }) -
                                     events.begin());
    };

    const double d = static_cast<double>(duration);
    if (!loop) {
        const double start = std::clamp(from, 0.0, d);
        const double end = std::clamp(to, 0.0, d);
        if (end > start) {
            const uint32_t last = upper(end);
            for (uint32_t i = upper(start); i < last; ++i) keys.push_back(i);
            result.reachedEnd = end >= d;
        } else if (end < start) {
            const uint32_t first = lower(end);
            for (uint32_t i = lower(start); i-- > first;) keys.push_back(i);
            result.reachedEnd = end <= 0.0;
        }
        return result;
    }

    // A loop. Every key is a point on every lap: lap n's key at time t is at p = n * duration + t, and the clock passes p when
    // it moves across it. Counted in doubles: n * duration and the differences below are exact for any clock a game reaches.
    if (to > from) {
        double lapLow = std::floor(from / d);
        const double lapHigh = std::floor(to / d);
        if (lapHigh - lapLow > kMaxLapsPerAdvance) {
            lapLow = lapHigh - kMaxLapsPerAdvance;
            result.truncated = true;
        }
        // At most kMaxLapsPerAdvance + 1 laps, counted rather than compared, so a clock of a size where n + 1 == n still ends.
        for (int lap = 0; lap <= kMaxLapsPerAdvance && lapLow + lap <= lapHigh; ++lap) {
            const double base = (lapLow + lap) * d;
            const uint32_t last = upper(to - base);
            for (uint32_t i = upper(from - base); i < last; ++i) keys.push_back(i);
        }
    } else {
        // Lap n's keys lie in [n * d, (n + 1) * d] and the move covers [to, from): the lowest lap that can reach it is the one
        // whose key at the duration lands ON `to` (hence ceil - 1), and the highest is the one below `from`'s own boundary.
        const double lapLow = std::ceil(to / d) - 1.0;
        double lapHigh = std::ceil(from / d) - 1.0;
        if (lapHigh - lapLow > kMaxLapsPerAdvance) {
            lapHigh = lapLow + kMaxLapsPerAdvance;
            result.truncated = true;
        }
        for (int lap = 0; lap <= kMaxLapsPerAdvance && lapHigh - lap >= lapLow; ++lap) {
            const double base = (lapHigh - lap) * d;
            const uint32_t first = lower(to - base);
            for (uint32_t i = lower(from - base); i-- > first;) keys.push_back(i);
        }
    }
    return result;
}

} // namespace ClipEvents
} // namespace Supersonic
