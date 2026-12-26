#include "core/Captions.hpp"
#include "core/AssetIO.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include "core/Json.hpp"

namespace Supersonic {
namespace {

// A number of a caption's entry: absent is 0; anything but a finite number of 0 or more is refused.
bool seconds(const Json::Value& entry, const char* key, double& out) {
    out = 0.0;
    if (!entry.Has(key)) return true;
    const Json::Value& value = entry[key];
    if (!value.IsNumber()) return false;
    out = value.AsNumber();
    return std::isfinite(out) && out >= 0.0;
}

} // namespace

bool CaptionTracks::Parse(const std::string& text, std::string& error) {
    Json::Value root;
    if (!Json::ParseStrict(text, root, error)) return false;
    if (!root.IsObject() || !root["Captions"].IsObject()) {
        error = "a captions file is an object with a \"Captions\" object";
        return false;
    }
    if (root.Has("Font") && !root["Font"].IsString()) {
        error = "\"Font\" is the name of a face of the font table";
        return false;
    }
    std::map<std::string, std::vector<CaptionEntry>> read;
    for (const auto& [clip, list] : root["Captions"].AsObject()) {
        if (clip.empty() || !list.IsArray()) {
            error = "\"" + clip + "\" is not a clip's path or name with an array of lines";
            return false;
        }
        std::vector<CaptionEntry>& entries = read[clip];
        for (std::size_t i = 0; i < list.AsArray().size(); ++i) {
            const Json::Value& line = list.AsArray()[i];
            const std::string where = "line " + std::to_string(i) + " of \"" + clip + "\"";
            CaptionEntry entry;
            if (!line.IsObject() || !line["Key"].IsString() || line["Key"].AsString().empty()) {
                error = where + " needs a \"Key\"";
                return false;
            }
            entry.key = line["Key"].AsString();
            if (!seconds(line, "At", entry.at) || !seconds(line, "For", entry.length)) {
                error = where + " has an \"At\" or \"For\" that is not a number of seconds";
                return false;
            }
            entries.push_back(std::move(entry));
        }
    }
    m_byClip = std::move(read);
    m_font = root.Has("Font") ? root["Font"].AsString() : std::string();
    return true;
}

bool CaptionTracks::Load(const std::string& path, std::string& error) {
    const std::unique_ptr<std::istream> in = AssetIO::Open(path, std::ios::binary);
    if (!in) {
        error = "cannot read " + path;
        return false;
    }
    std::ostringstream text;
    text << in->rdbuf();
    if (!Parse(text.str(), error)) {
        error = path + ": " + error;
        return false;
    }
    return true;
}

const std::vector<CaptionEntry>* CaptionTracks::Find(const std::string& clipPath) const {
    auto found = m_byClip.find(clipPath);
    if (found == m_byClip.end()) found = m_byClip.find(std::filesystem::path(clipPath).filename().generic_string());
    return found == m_byClip.end() ? nullptr : &found->second;
}

namespace Captions {

std::vector<std::string> Lines(const CaptionTracks& tracks, std::vector<CaptionVoice> voices, std::size_t most) {
    std::stable_sort(voices.begin(), voices.end(), [](const CaptionVoice& a, const CaptionVoice& b) { return a.voice < b.voice; });
    std::vector<std::string> keys;
    std::set<std::string> shown;
    for (const CaptionVoice& voice : voices) {
        const std::vector<CaptionEntry>* track = tracks.Find(voice.path);
        if (track == nullptr) continue;
        for (const CaptionEntry& entry : *track) {
            if (voice.position < entry.at || (entry.length > 0.0 && voice.position >= entry.at + entry.length)) continue;
            if (shown.insert(entry.key).second) keys.push_back(entry.key);
        }
    }
    if (keys.size() > most) keys.erase(keys.begin(), keys.end() - static_cast<std::ptrdiff_t>(most));
    return keys;
}

} // namespace Captions

} // namespace Supersonic
