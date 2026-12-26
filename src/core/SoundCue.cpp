#include "core/SoundCue.hpp"
#include "core/AssetIO.hpp"

#include "core/Json.hpp"
#include "core/Log.hpp"
#include "core/PresentationRandom.hpp"
#include "core/RandomService.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace Supersonic {

namespace {

// What Shuffle's orders are keyed by, so that no other use of a cue's id and a counter can meet it ("SHUFFLE").
constexpr uint64_t kShuffleDomain = 0x53485546464C45ull;

// `value` as a number in [lo, hi], or false when it is not one. A JSON number is finite, but a literal like 1e999 reads as infinity
// and is clamped like any other too-large value.
bool readNumber(const Json::Value& value, float lo, float hi, float& out) {
    if (!value.IsNumber()) return false;
    const double number = value.AsNumber();
    if (std::isnan(number)) return false;
    out = static_cast<float>(std::clamp(number, static_cast<double>(lo), static_cast<double>(hi)));
    return true;
}

// A number, or a [min, max] pair of them (a reversed pair is turned round). False when it is neither.
bool readRange(const Json::Value& value, float lo, float hi, float& outMin, float& outMax) {
    if (value.IsNumber()) {
        if (!readNumber(value, lo, hi, outMin)) return false;
        outMax = outMin;
        return true;
    }
    if (!value.IsArray() || value.AsArray().size() != 2) return false;
    float a = 0.0f, b = 0.0f;
    if (!readNumber(value.AsArray()[0], lo, hi, a) || !readNumber(value.AsArray()[1], lo, hi, b)) return false;
    outMin = std::min(a, b);
    outMax = std::max(a, b);
    return true;
}

} // namespace

uint32_t SoundCue::WeightUnits(float weight) {
    // `!(x > 0)` reads a NaN as zero too.
    if (!(weight > 0.0f)) return 0;
    const double units = static_cast<double>(weight) * static_cast<double>(kWeightUnit) + 0.5;
    if (!(units < static_cast<double>(kMaxWeightUnits))) return kMaxWeightUnits;
    return static_cast<uint32_t>(std::floor(units));
}

bool SoundCue::Parse(const std::string& text, const std::string& path, SoundCue& out, std::string& error) {
    Json::Value root;
    std::string why;
    if (!Json::Parse(text, root, why)) {
        error = "not JSON: " + why;
        return false;
    }
    if (!root.IsObject()) {
        error = "a cue is a JSON object";
        return false;
    }

    SoundCue cue;
    cue.id = RandomService::NameKey(path);

    if (root.Has("Version")) {
        const Json::Value& version = root["Version"];
        if (!version.IsNumber() || version.AsNumber() != static_cast<double>(kVersion)) {
            error = "unsupported Version (this engine reads " + std::to_string(kVersion) + ")";
            return false;
        }
    }

    if (root.Has("Mode")) {
        const Json::Value& mode = root["Mode"];
        const std::string word = mode.IsString() ? mode.AsString() : std::string();
        if (word == "Random") cue.mode = SoundCueMode::Random;
        else if (word == "Shuffle") cue.mode = SoundCueMode::Shuffle;
        else if (word == "NoRepeat") cue.mode = SoundCueMode::NoRepeat;
        else {
            error = "unknown Mode (Random, Shuffle or NoRepeat)";
            return false;
        }
    }

    if (!root.Has("Clips") || !root["Clips"].IsArray() || root["Clips"].AsArray().empty()) {
        error = "Clips must be a non-empty array: a cue with no clip plays nothing";
        return false;
    }
    const Json::Array& clips = root["Clips"].AsArray();
    if (clips.size() > kMaxClips) {
        error = "more than " + std::to_string(kMaxClips) + " clips";
        return false;
    }
    for (const Json::Value& entry : clips) {
        SoundCueClip clip;
        if (entry.IsString()) {
            clip.path = entry.AsString();
        } else if (entry.IsObject()) {
            clip.path = entry["Path"].IsString() ? entry["Path"].AsString() : std::string();
            if (entry.Has("Weight")) {
                if (!entry["Weight"].IsNumber()) {
                    error = "a clip's Weight is a number";
                    return false;
                }
                clip.weight = static_cast<float>(std::clamp(entry["Weight"].AsNumber(), -1.0e9, 1.0e9));
            }
        }
        if (clip.path.empty()) {
            error = "every clip needs a Path";
            return false;
        }
        cue.clips.push_back(std::move(clip));
    }

    if (root.Has("Volume") && !readRange(root["Volume"], 0.0f, kMaxVolume, cue.volumeMin, cue.volumeMax)) {
        error = "Volume is a number or [min, max]";
        return false;
    }
    if (root.Has("Pitch") && !readRange(root["Pitch"], kMinPitch, kMaxPitch, cue.pitchMin, cue.pitchMax)) {
        error = "Pitch is a number or [min, max]";
        return false;
    }
    if (root.Has("Cooldown") && !readNumber(root["Cooldown"], 0.0f, kMaxCooldown, cue.cooldown)) {
        error = "Cooldown is a number of seconds";
        return false;
    }

    out = std::move(cue);
    return true;
}

SoundCueResult SoundCue::Resolve(SoundCueHistory& history, const SoundCueRequest& request) const {
    SoundCueResult result;

    // The weights as integers, once: everything below is integer arithmetic until the two ranges.
    const int count = static_cast<int>(clips.size());
    std::vector<uint32_t> units(static_cast<size_t>(count));
    int eligible = 0;
    for (int i = 0; i < count; ++i) {
        units[static_cast<size_t>(i)] = WeightUnits(clips[static_cast<size_t>(i)].weight);
        if (units[static_cast<size_t>(i)] > 0) ++eligible;
    }
    if (eligible == 0) return result;   // Empty

    const double now = std::isfinite(request.now) ? request.now : 0.0;
    if (history.plays > 0 && cooldown > 0.0f && now - history.lastAt < static_cast<double>(cooldown)) {
        result.outcome = SoundCueOutcome::Cooldown;
        return result;
    }

    const uint64_t key = PresentationRandom::Key(id, request.counter, request.key, request.ordinal);
    int pick = -1;

    if (mode == SoundCueMode::Shuffle) {
        std::vector<int> bag;
        bag.reserve(static_cast<size_t>(eligible));
        for (int i = 0; i < count; ++i) {
            if (units[static_cast<size_t>(i)] > 0) bag.push_back(i);
        }
        const uint64_t k = static_cast<uint64_t>(bag.size());
        const uint64_t base = RandomService::Hash(id, kShuffleDomain);
        if (k == 1) {
            pick = bag[0];
        } else if (k == 2) {
            // Two clips alternate (a round of two that may not end where it began IS an alternation), from a start the cue's id chooses.
            pick = bag[static_cast<size_t>(((base >> 32) + history.plays) & 1u)];
        } else {
            const auto orderOf = [&](uint64_t round) {
                const uint64_t roundKey = RandomService::Hash(base, round);
                std::vector<std::pair<uint64_t, int>> order;
                order.reserve(bag.size());
                for (const int index : bag) order.emplace_back(RandomService::Hash(roundKey, static_cast<uint64_t>(index)), index);
                std::sort(order.begin(), order.end());
                return order;
            };
            const uint64_t round = history.plays / k;
            const uint64_t slot = history.plays % k;
            auto order = orderOf(round);
            // A round does not begin with the clip the last one ended on. The last place of a round of three or more is never one of the
            // two this swaps, so what the previous round ended on is the same whether or not it was itself swapped, and nothing is stored.
            if (round > 0) {
                const auto before = orderOf(round - 1);
                if (order[0].second == before[static_cast<size_t>(k - 1)].second) std::swap(order[0], order[1]);
            }
            pick = order[static_cast<size_t>(slot)].second;
        }
    } else {
        // Random and NoRepeat: the weighted draw, NoRepeat over everything but the clip just played (when another can).
        if (mode == SoundCueMode::NoRepeat && eligible >= 2 && history.last >= 0 && history.last < count) {
            units[static_cast<size_t>(history.last)] = 0;
        }
        uint64_t total = 0;
        for (const uint32_t u : units) total += u;
        const uint32_t target = PresentationRandom::Below(PresentationRandom::Draw(key, PresentationRandom::kDrawClip), static_cast<uint32_t>(total));
        uint64_t cumulative = 0;
        for (int i = 0; i < count; ++i) {
            cumulative += units[static_cast<size_t>(i)];
            if (target < cumulative) {
                pick = i;
                break;
            }
        }
    }

    result.outcome = SoundCueOutcome::Play;
    result.clip = pick;
    result.volume = PresentationRandom::Lerp(volumeMin, volumeMax, PresentationRandom::Draw(key, PresentationRandom::kDrawVolume));
    result.pitch = PresentationRandom::Lerp(pitchMin, pitchMax, PresentationRandom::Draw(key, PresentationRandom::kDrawPitch));
    ++history.plays;
    history.last = pick;
    history.lastAt = now;
    return result;
}

// ---- the library ---------------------------------------------------------------------------------------------------

SoundCueLibrary& SoundCueLibrary::For(entt::registry& registry) {
    if (auto* found = registry.ctx().find<SoundCueLibrary>()) return *found;
    return registry.ctx().emplace<SoundCueLibrary>();
}

SoundCueLibrary* SoundCueLibrary::Find(entt::registry& registry) {
    return registry.ctx().find<SoundCueLibrary>();
}

const SoundCue* SoundCueLibrary::Insert(const std::string& path, const std::string& text) {
    Slot slot;
    std::string error;
    slot.ok = SoundCue::Parse(text, path, slot.cue, error);
    if (!slot.ok) SUPERSONIC_LOG_WARN("SoundCue") << "Cue '" << path << "' is not usable: " << error << std::endl;
    Slot& stored = m_slots[path] = std::move(slot);
    return stored.ok ? &stored.cue : nullptr;
}

const SoundCue* SoundCueLibrary::Acquire(const std::string& path) {
    const auto found = m_slots.find(path);
    if (found != m_slots.end()) return found->second.ok ? &found->second.cue : nullptr;

    const std::unique_ptr<std::istream> file = AssetIO::Open(path, std::ios::binary);
    if (!file) {
        // Remembered as missing: a source that names it is not retried every frame. Forget (a reload) tries again.
        SUPERSONIC_LOG_WARN("SoundCue") << "No cue file at '" << path << "'." << std::endl;
        m_slots[path] = Slot{};
        return nullptr;
    }
    std::ostringstream text;
    text << file->rdbuf();
    return Insert(path, text.str());
}

void SoundCueLibrary::Forget(const std::string& path) { m_slots.erase(path); }

void SoundCueLibrary::Clear() { m_slots.clear(); }

// ---- the histories -------------------------------------------------------------------------------------------------

SoundCueHistories& SoundCueHistories::For(entt::registry& registry) {
    if (auto* found = registry.ctx().find<SoundCueHistories>()) return *found;
    return registry.ctx().emplace<SoundCueHistories>();
}

SoundCueHistories* SoundCueHistories::Find(entt::registry& registry) {
    return registry.ctx().find<SoundCueHistories>();
}

} // namespace Supersonic
