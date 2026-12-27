#include "core/Localisation.hpp"
#include "core/PlayerSettings.hpp"

#include "core/AudioEngine.hpp"
#include "core/FramePacer.hpp"
#include "core/GameRuntime.hpp"
#include "core/Input.hpp"
#include "core/JsonWriter.hpp"
#include "core/ShadowQualityControl.hpp"
#include "core/ShadowSettings.hpp"
#include "core/UICanvas.hpp"
#include "core/WindowControl.hpp"
#include "platform/UserFile.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <system_error>
#include <tuple>

namespace Supersonic {

namespace {

// ---- What a field may hold. One set of rules, used by the reader, by the writer (which writes only what reads back) and by Apply. ----

bool isWhole(double value, double low, double high) {
    return std::isfinite(value) && value == std::floor(value) && value >= low && value <= high;
}

bool validSize(const PlayerSettings::Size& size) { return WindowControl::IsUsableWindowSize(size.width, size.height); }
bool validRefresh(std::uint32_t hz) { return hz <= PlayerSettings::kMaxRefreshRate; }
bool validShadowSize(std::uint32_t side) { return side >= ShadowSettings::kMinMapSize && side <= ShadowSettings::kMaxMapSize; }
bool validShadowDistance(float units) { return std::isfinite(units) && units > 0.0f; }
std::string shadowSizeWords() { return "a whole number of texels from " + std::to_string(ShadowSettings::kMinMapSize) + " to " + std::to_string(ShadowSettings::kMaxMapSize); }
bool validFrameLimit(std::uint32_t hz) { return FramePacer::IsValidLimit(hz); }
bool validUiScale(float scale) { return std::isfinite(scale) && scale >= PlayerSettings::kMinUiScale && scale <= PlayerSettings::kMaxUiScale; }
bool validGain(float gain) { return std::isfinite(gain) && gain >= 0.0f && gain <= 1.0f; }
bool inRange(float value, float low, float high) { return std::isfinite(value) && value >= low && value <= high; }
std::string rangeWords(float low, float high) { return "a number from " + Json::FloatText(low) + " to " + Json::FloatText(high); }

const char* visionWord(ColourVision vision) {
    switch (vision) {
        case ColourVision::None: return "none";
        case ColourVision::Protanopia: return "protanopia";
        case ColourVision::Deuteranopia: return "deuteranopia";
        case ColourVision::Tritanopia: return "tritanopia";
    }
    return "none";
}

bool parseVisionWord(const std::string& text, ColourVision& out) {
    for (const ColourVision vision : {ColourVision::None, ColourVision::Protanopia, ColourVision::Deuteranopia, ColourVision::Tritanopia}) {
        if (text == visionWord(vision)) {
            out = vision;
            return true;
        }
    }
    return false;
}

bool validRenderScale(const RenderScaleRequest& request) {
    switch (request.mode) {
        case RenderScaleMode::Automatic: return true;
        case RenderScaleMode::Fixed:
        case RenderScaleMode::Capped: return std::isfinite(request.fraction) && request.fraction > 0.0f && request.fraction <= 1.0f;
    }
    return false;
}

bool plainByte(char c) { return static_cast<unsigned char>(c) >= 0x20 && static_cast<unsigned char>(c) != 0x7F; }

// A name is a key in the player's file and a group name for the engine: printable, and UTF-8 where it is not ASCII (a byte that begins no character is not text, and the
// writer would write it as U+FFFD and so write a different key than the one stored).
bool validName(const std::string& name) {
    return !name.empty() && name.size() <= PlayerSettings::kMaxNameBytes && std::all_of(name.begin(), name.end(), plainByte) && Json::IsValidUtf8(name);
}

bool validLanguage(const std::string& text) {
    if (text.empty() || text.size() > PlayerSettings::kMaxLanguageBytes) return false;
    return std::all_of(text.begin(), text.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
    });
}

const char* modeWord(RenderScaleMode mode) {
    switch (mode) {
        case RenderScaleMode::Automatic: return "automatic";
        case RenderScaleMode::Fixed: return "fixed";
        case RenderScaleMode::Capped: return "capped";
    }
    return "automatic";
}

bool parseModeWord(const std::string& text, RenderScaleMode& out) {
    for (const RenderScaleMode mode : {RenderScaleMode::Automatic, RenderScaleMode::Fixed, RenderScaleMode::Capped}) {
        if (text == modeWord(mode)) {
            out = mode;
            return true;
        }
    }
    return false;
}

// "name" as a line of a log may carry it: cut to the longest it may be, and a control byte or a byte that is not part of a UTF-8 character written as \xNN, so a hostile key
// can make neither a long line nor a line with an escape sequence in it.
std::string shortName(const std::string& name) {
    const bool cut = name.size() > PlayerSettings::kMaxNameBytes;
    const std::string head = cut ? name.substr(0, PlayerSettings::kMaxNameBytes) : name;
    static const char* const hex = "0123456789ABCDEF";
    std::string out;
    size_t i = 0;
    while (i < head.size()) {
        const size_t length = Json::detail::Utf8LengthAt(head, i);
        const unsigned char c = static_cast<unsigned char>(head[i]);
        if (length == 0 || c < 0x20 || c == 0x7F) {
            out += "\\x";
            out += hex[c >> 4];
            out += hex[c & 0xF];
            ++i;
        } else {
            out.append(head, i, length);
            i += length;
        }
    }
    return cut ? out + "..." : out;
}

// Puts `value` under `key` in a list of members in file order: in place when the key is there, at the end when it is not and the list has room. False when it is a new key and the list
// holds kMaxKeptKeys already. (The search is from the start, so what is bounded here is what bounds the cost of reading a file with a hundred thousand keys.)
bool keep(std::vector<std::pair<std::string, Json::Value>>& list, const std::string& key, const Json::Value& value) {
    for (auto& entry : list) {
        if (entry.first == key) {
            entry.second = value;
            return true;
        }
    }
    if (list.size() >= PlayerSettings::kMaxKeptKeys) return false;
    list.emplace_back(key, value);
    return true;
}

std::string hz(std::uint32_t rate) { return std::to_string(rate) + " Hz"; }

std::string keptLimitWords() { return "more than " + std::to_string(PlayerSettings::kMaxKeptKeys) + " keys this build does not know; the rest were left out"; }

std::string limitWords() { return "0 (no limit) or a whole number from " + std::to_string(kMinFrameLimit) + " to " + std::to_string(kMaxFrameLimit); }

} // namespace

// ---- ApplyReport -----------------------------------------------------------------------------------------------------------------

const ApplyReport::Item* ApplyReport::Find(const std::string& what) const {
    for (const Item& item : items) {
        if (item.what == what) return &item;
    }
    return nullptr;
}

bool ApplyReport::Requested(const std::string& what) const {
    const Item* item = Find(what);
    return item != nullptr && item->requested;
}

bool ApplyReport::Skipped(const std::string& what) const {
    const Item* item = Find(what);
    return item != nullptr && !item->requested;
}

std::size_t ApplyReport::RequestedCount() const {
    return static_cast<std::size_t>(std::count_if(items.begin(), items.end(), [](const Item& item) { return item.requested; }));
}

std::size_t ApplyReport::SkippedCount() const {
    return items.size() - RequestedCount();
}

// ---- Extras ----------------------------------------------------------------------------------------------------------------------

bool PlayerSettings::IsReservedName(const std::string& name) {
    return name == "Version" || name == "Video" || name == "Audio" || name == "Language" || name == "Controls" || name == "Accessibility";
}

bool PlayerSettings::SetExtra(const std::string& name, Json::Value value, std::string* why) {
    if (IsReservedName(name)) {
        if (why != nullptr) *why = "\"" + name + "\" is one of the engine's own keys";
        return false;
    }
    if (!validName(name)) {
        if (why != nullptr) *why = "a key must be 1 to " + std::to_string(kMaxNameBytes) + " printable bytes of ASCII or UTF-8";
        return false;
    }
    if (!keep(m_extras, name, value)) {
        if (why != nullptr) *why = "there are already " + std::to_string(kMaxKeptKeys) + " keys of the game's own; remove one first";
        return false;
    }
    return true;
}

const Json::Value* PlayerSettings::Extra(const std::string& name) const {
    for (const auto& entry : m_extras) {
        if (entry.first == name) return &entry.second;
    }
    return nullptr;
}

bool PlayerSettings::RemoveExtra(const std::string& name) {
    const auto it = std::find_if(m_extras.begin(), m_extras.end(), [&](const auto& entry) { return entry.first == name; });
    if (it == m_extras.end()) return false;
    m_extras.erase(it);
    return true;
}

// ---- Reading ---------------------------------------------------------------------------------------------------------------------

namespace {

struct Warnings {
    std::vector<std::string>& list;
    void add(const std::string& path, const std::string& why) { list.push_back(path + ": " + why); }
};

// `keep` for a list the reader fills: a key that does not fit sets `overflowed`, and the caller says so once.
void keepOrNote(std::vector<std::pair<std::string, Json::Value>>& list, const std::string& key, const Json::Value& value, bool& overflowed) {
    if (!keep(list, key, value)) overflowed = true;
}

// A JSON number that is a whole number in [low, high].
bool wholeIn(const Json::Value& value, double low, double high, std::uint32_t& out) {
    if (!value.IsNumber() || !isWhole(value.AsNumber(), low, high)) return false;
    out = static_cast<std::uint32_t>(value.AsNumber());
    return true;
}

// Two keys that make one size. Neither present: nothing to say. One, or an unusable pair: a warning, and no change.
bool readPair(const Json::Value& section, const char* widthKey, const char* heightKey, const std::string& path, Warnings& warnings, PlayerSettings::Size& out) {
    if (!section.Has(widthKey) && !section.Has(heightKey)) return false;
    if (!section.Has(widthKey) || !section.Has(heightKey)) {
        warnings.add(path, std::string("needs both ") + widthKey + " and " + heightKey);
        return false;
    }
    PlayerSettings::Size size;
    if (!wholeIn(section[widthKey], 0.0, 4294967295.0, size.width) || !wholeIn(section[heightKey], 0.0, 4294967295.0, size.height) || !validSize(size)) {
        warnings.add(path, std::string(widthKey) + " and " + heightKey + " must be whole numbers from " + std::to_string(GameManifest::kMinimumExtent) + " to " +
                               std::to_string(GameManifest::kMaximumExtent));
        return false;
    }
    out = size;
    return true;
}

} // namespace

bool PlayerSettings::Parse(const std::string& text, LoadReport& report) {
    report.ok = false;
    report.warnings.clear();
    report.error.clear();
    report.fileVersion = 0;

    if (text.size() > kMaxBytes) {
        report.error = "the document is " + std::to_string(text.size()) + " bytes, over the limit of " + std::to_string(kMaxBytes);
        return false;
    }
    Json::Value root;
    std::string parseError;
    if (!Json::Parse(text, root, parseError)) {
        report.error = "the document is not JSON (" + parseError + ")";
        return false;
    }
    if (!root.IsObject()) {
        report.error = "the document is not an object";
        return false;
    }

    // Everything is read into a copy and swapped in at the end, so what is refused part way never half applies.
    PlayerSettings next = *this;
    Warnings warnings{report.warnings};

    // Version.
    int fileVersion = 0;
    if (root.Has("Version")) {
        const Json::Value& version = root["Version"];
        if (version.IsNumber() && isWhole(version.AsNumber(), 1.0, 1.0e6)) {
            fileVersion = static_cast<int>(version.AsNumber());
        } else {
            warnings.add("Version", "must be a whole number from 1; read as 1");
        }
    }
    report.fileVersion = fileVersion;
    if (fileVersion > kVersion) {
        warnings.add("Version", "the file was written by a newer version (" + std::to_string(fileVersion) + ") of the game; what this build knows is read and the rest is kept as it was");
    }
    next.m_version = std::max({next.m_version, fileVersion, kVersion});

    // Video.
    if (root.Has("Video")) {
        const Json::Value& video = root["Video"];
        if (!video.IsObject()) {
            warnings.add("Video", "must be an object");
        } else {
            if (video.Has("Fullscreen")) {
                if (video["Fullscreen"].IsBool()) next.fullscreen = video["Fullscreen"].AsBool();
                else warnings.add("Video.Fullscreen", "must be true or false");
            }
            Size size;
            if (readPair(video, "WindowWidth", "WindowHeight", "Video.WindowSize", warnings, size)) next.windowSize = size;
            if (readPair(video, "FullscreenWidth", "FullscreenHeight", "Video.FullscreenSize", warnings, size)) next.fullscreenSize = size;
            if (video.Has("FullscreenRefresh")) {
                std::uint32_t rate = 0;
                if (wholeIn(video["FullscreenRefresh"], 0.0, static_cast<double>(kMaxRefreshRate), rate)) next.fullscreenRefresh = rate;
                else warnings.add("Video.FullscreenRefresh", "must be a whole number of Hz from 0 (the desktop's) to " + std::to_string(kMaxRefreshRate));
            }
            if (video.Has("Present")) {
                PresentPreference preference = PresentPreference::Auto;
                if (video["Present"].IsString() && ParsePresentPreference(video["Present"].AsString(), preference)) next.present = preference;
                else warnings.add("Video.Present", "must be \"auto\", \"vsync\", \"adaptive\" or \"uncapped\"");
            }
            if (video.Has("FrameLimit")) {
                std::uint32_t limit = 0;
                if (wholeIn(video["FrameLimit"], 0.0, 1.0e9, limit) && validFrameLimit(limit)) next.frameLimit = limit;
                else warnings.add("Video.FrameLimit", "must be " + limitWords());
            }
            if (video.Has("RenderScale")) {
                const Json::Value& scale = video["RenderScale"];
                RenderScaleRequest request;
                bool good = false;
                if (!scale.IsObject()) {
                    warnings.add("Video.RenderScale", "must be an object with a Mode");
                } else if (!scale["Mode"].IsString() || !parseModeWord(scale["Mode"].AsString(), request.mode)) {
                    warnings.add("Video.RenderScale", "needs a Mode of \"automatic\", \"fixed\" or \"capped\"");
                } else if (request.mode == RenderScaleMode::Automatic) {
                    request.fraction = 1.0f;
                    good = true;
                } else {
                    // The fraction is checked as a double first: a float cast of 1e999 would be an infinity either way, but a double above the float's range
                    // that rounds to 1.0f must not pass for a fraction of one.
                    const double fraction = scale["Fraction"].IsNumber() ? scale["Fraction"].AsNumber() : -1.0;
                    request.fraction = static_cast<float>(fraction);
                    if (std::isfinite(fraction) && fraction > 0.0 && fraction <= 1.0 && validRenderScale(request)) good = true;
                    else warnings.add("Video.RenderScale", "a fixed or capped scale needs a Fraction above 0 and at most 1");
                }
                if (good) {
                    next.renderScale = request;
                    bool overflowed = false;
                    for (const std::string& key : scale.OrderedKeys()) {
                        if (key != "Mode" && key != "Fraction") keepOrNote(next.m_keptRenderScale, key, scale[key], overflowed);
                    }
                    if (overflowed) warnings.add("Video.RenderScale", keptLimitWords());
                }
            }
            if (video.Has("UiScale")) {
                const Json::Value& scale = video["UiScale"];
                if (scale.IsNumber() && std::isfinite(scale.AsNumber()) && scale.AsNumber() >= static_cast<double>(kMinUiScale) && scale.AsNumber() <= static_cast<double>(kMaxUiScale)) {
                    next.uiScale = scale.AsFloat();
                } else {
                    warnings.add("Video.UiScale", "must be a number from 0.25 to 4");
                }
            }
            for (const auto& [name, field] : {std::pair<const char*, std::optional<std::uint32_t>*>{"ShadowMapSize", &next.shadowMapSize}, {"LampShadowMapSize", &next.lampShadowMapSize}}) {
                if (!video.Has(name)) continue;
                std::uint32_t side = 0;
                if (wholeIn(video[name], static_cast<double>(ShadowSettings::kMinMapSize), static_cast<double>(ShadowSettings::kMaxMapSize), side)) *field = side;
                else warnings.add(std::string("Video.") + name, "must be " + shadowSizeWords());
            }
            if (video.Has("ShadowDistance")) {
                const Json::Value& reach = video["ShadowDistance"];
                const float units = reach.IsNumber() ? reach.AsFloat() : -1.0f;
                if (reach.IsNumber() && std::isfinite(units) && units > 0.0f) next.shadowDistance = units;
                else warnings.add("Video.ShadowDistance", "must be a number of units above 0");
            }
            static const char* const known[] = {"Fullscreen", "WindowWidth", "WindowHeight", "FullscreenWidth", "FullscreenHeight", "FullscreenRefresh",
                                                "Present", "FrameLimit", "RenderScale", "UiScale", "ShadowMapSize", "LampShadowMapSize", "ShadowDistance"};
            bool overflowed = false;
            for (const std::string& key : video.OrderedKeys()) {
                if (std::find(std::begin(known), std::end(known), key) == std::end(known)) keepOrNote(next.m_keptVideo, key, video[key], overflowed);
            }
            if (overflowed) warnings.add("Video", keptLimitWords());
        }
    }

    // Audio.
    if (root.Has("Audio")) {
        const Json::Value& audio = root["Audio"];
        if (!audio.IsObject()) {
            warnings.add("Audio", "must be an object");
        } else {
            if (audio.Has("Volumes")) {
                const Json::Value& volumesValue = audio["Volumes"];
                if (!volumesValue.IsObject()) {
                    warnings.add("Audio.Volumes", "must be an object of group name to gain");
                } else {
                    bool overflowed = false;
                    for (const std::string& name : volumesValue.OrderedKeys()) {
                        const std::string path = "Audio.Volumes." + shortName(name);
                        const Json::Value& gain = volumesValue[name];
                        if (!validName(name)) {
                            warnings.add(path, "a group name must be 1 to " + std::to_string(kMaxNameBytes) + " printable bytes of ASCII or UTF-8");
                        } else if (!gain.IsNumber() || !std::isfinite(gain.AsNumber()) || gain.AsNumber() < 0.0 || gain.AsNumber() > 1.0) {
                            warnings.add(path, "must be a number from 0 to 1");
                        } else if (next.volumes.size() >= kMaxVolumes && next.volumes.find(name) == next.volumes.end()) {
                            // The limit is of the merged set: a name already held is updated at any count, and a new one past it is left out (it used to be 16 from the document on top of what was there).
                            overflowed = true;
                        } else {
                            next.volumes[name] = gain.AsFloat();
                        }
                    }
                    if (overflowed) warnings.add("Audio.Volumes", "more than " + std::to_string(kMaxVolumes) + " groups; the new ones past the limit were left out");
                }
            }
            bool overflowed = false;
            for (const std::string& key : audio.OrderedKeys()) {
                if (key != "Volumes") keepOrNote(next.m_keptAudio, key, audio[key], overflowed);
            }
            if (overflowed) warnings.add("Audio", keptLimitWords());
        }
    }

    // Language.
    if (root.Has("Language")) {
        const Json::Value& languageValue = root["Language"];
        if (languageValue.IsString() && validLanguage(languageValue.AsString())) next.language = languageValue.AsString();
        else warnings.add("Language", "must be 1 to " + std::to_string(kMaxLanguageBytes) + " letters, digits, '-' or '_'");
    }

    // Controls: the text of controls.inputmap, read by its own reader.
    if (root.Has("Controls")) {
        const Json::Value& controlsValue = root["Controls"];
        if (!controlsValue.IsObject()) {
            warnings.add("Controls", "must be an object (controls.inputmap's format)");
        } else {
            Json::Writer writer(false);
            writer.Tree(controlsValue);
            InputMap map;
            std::string mapError;
            if (!writer.Ok()) warnings.add("Controls", writer.Error());
            else if (!InputMap::Parse(writer.Take(), map, mapError)) warnings.add("Controls", mapError);
            else next.controls = std::move(map);
        }
    }

    // Accessibility (HU10): each field on its own, as Video's.
    if (root.Has("Accessibility")) {
        const Json::Value& section = root["Accessibility"];
        if (!section.IsObject()) {
            warnings.add("Accessibility", "must be an object");
        } else {
            const auto flag = [&](const char* key, std::optional<bool>& out) {
                if (!section.Has(key)) return;
                if (section[key].IsBool()) out = section[key].AsBool();
                else warnings.add(std::string("Accessibility.") + key, "must be true or false");
            };
            const auto number = [&](const char* key, float low, float high, std::optional<float>& out) {
                if (!section.Has(key)) return;
                const Json::Value& value = section[key];
                if (value.IsNumber() && std::isfinite(value.AsNumber()) && value.AsNumber() >= static_cast<double>(low) && value.AsNumber() <= static_cast<double>(high)) out = value.AsFloat();
                else warnings.add(std::string("Accessibility.") + key, "must be " + rangeWords(low, high));
            };
            number("TextScale", Accessibility::kMinTextScale, Accessibility::kMaxTextScale, next.textScale);
            flag("ReduceMotion", next.reduceMotion);
            number("FlashLimit", 0.0f, 1.0f, next.flashLimit);
            flag("HighContrast", next.highContrast);
            if (section.Has("ColourVision")) {
                ColourVision vision = ColourVision::None;
                if (section["ColourVision"].IsString() && parseVisionWord(section["ColourVision"].AsString(), vision)) next.colourVision = vision;
                else warnings.add("Accessibility.ColourVision", "must be \"none\", \"protanopia\", \"deuteranopia\" or \"tritanopia\"");
            }
            flag("Captions", next.captions);
            number("CaptionSize", Accessibility::kMinCaptionSize, Accessibility::kMaxCaptionSize, next.captionSize);
            number("CaptionBacking", 0.0f, 1.0f, next.captionBacking);
            if (section.Has("HoldToToggle")) {
                if (!section["HoldToToggle"].IsArray()) {
                    warnings.add("Accessibility.HoldToToggle", "must be an array of action names");
                } else {
                    std::vector<std::string> names;
                    const Json::Array& list = section["HoldToToggle"].AsArray();
                    for (std::size_t i = 0; i < list.size(); ++i) {
                        const std::string at = "Accessibility.HoldToToggle[" + std::to_string(i) + "]";
                        if (!list[i].IsString() || !validName(list[i].AsString())) warnings.add(at, "is not an action's name");
                        else if (std::find(names.begin(), names.end(), list[i].AsString()) != names.end()) continue;
                        else if (names.size() >= kMaxToggles) warnings.add(at, "more than " + std::to_string(kMaxToggles) + " actions; left out");
                        else names.push_back(list[i].AsString());
                    }
                    next.holdToToggle = std::move(names);
                }
            }
            static const char* const known[] = {"TextScale", "ReduceMotion", "FlashLimit", "HighContrast", "ColourVision",
                                                "Captions", "CaptionSize", "CaptionBacking", "HoldToToggle"};
            bool overflowed = false;
            for (const std::string& key : section.OrderedKeys()) {
                if (std::find(std::begin(known), std::end(known), key) == std::end(known)) keepOrNote(next.m_keptAccessibility, key, section[key], overflowed);
            }
            if (overflowed) warnings.add("Accessibility", keptLimitWords());
        }
    }

    // Everything else is a game's own.
    bool anyMember = false;
    bool overflowed = false;
    for (const std::string& key : root.OrderedKeys()) {
        if (IsReservedName(key)) {
            anyMember = true;
            continue;
        }
        if (!validName(key)) {
            warnings.add(shortName(key), "a key must be 1 to " + std::to_string(kMaxNameBytes) + " printable bytes of ASCII or UTF-8; left out");
            continue;
        }
        anyMember = true;
        keepOrNote(next.m_extras, key, root[key], overflowed);
    }
    if (overflowed) warnings.add("(top level)", keptLimitWords());
    if (!anyMember) {
        // {} is JSON and says nothing, and a file that says nothing is not the player's settings: this engine writes a Version into every one, so a file with no member was not written by it,
        // and one read as settings would stand as "the last file that read" and replace a good .bak at the next save.
        report.error = "the document has no member (an empty object is not a settings file: this engine writes at least a Version)";
        report.warnings.clear();
        return false;
    }

    *this = std::move(next);
    report.ok = true;
    return true;
}

bool PlayerSettings::Load(const std::filesystem::path& path, LoadReport& report) {
    report = LoadReport{};

    UserFile::ReadOptions options;
    options.maxBytes = kMaxBytes;

    PlayerSettings merged;
    LoadReport accepted;
    const auto accepts = [&](const std::string& text, std::string* why) {
        PlayerSettings candidate = *this;
        LoadReport attempt;
        if (!candidate.Parse(text, attempt)) {
            if (why != nullptr) *why = attempt.error;
            return false;
        }
        merged = std::move(candidate);
        accepted = std::move(attempt);
        return true;
    };

    const UserFile::RecoverResult recovered = UserFile::ReadRecovering(path, accepts, options);
    report.note = recovered.note;
    if (!recovered.movedTo.empty()) report.movedTo = recovered.movedTo.filename().string();
    if (recovered.source == UserFile::RecoverSource::None) return false;

    *this = std::move(merged);
    report.ok = true;
    report.source = recovered.source == UserFile::RecoverSource::Primary ? LoadReport::Source::Primary : LoadReport::Source::Backup;
    report.warnings = std::move(accepted.warnings);
    report.fileVersion = accepted.fileVersion;
    return true;
}

// ---- Writing ---------------------------------------------------------------------------------------------------------------------

bool PlayerSettings::Serialize(std::string& text, std::string* error, std::vector<std::string>* skipped) const {
    std::string made;
    std::vector<std::string> left;
    if (!write(true, made, error, left)) return false;
    if (made.size() > kMaxBytes) {
        // The reader refuses a document over kMaxBytes whole, so a file that big would be moved aside by every Load and the player's choices with it. Without the layout's whitespace it may fit.
        const std::size_t pretty = made.size();
        left.clear();
        if (!write(false, made, error, left)) return false;
        if (made.size() > kMaxBytes) {
            if (error != nullptr) {
                *error = "the settings are " + std::to_string(made.size()) + " bytes even without a layout (" + std::to_string(pretty) + " with one), over the " + std::to_string(kMaxBytes) +
                         " bytes the reader takes; the game's own keys are most of it";
            }
            return false;
        }
    }
    text = std::move(made);
    if (skipped != nullptr) *skipped = std::move(left);
    return true;
}

bool PlayerSettings::write(bool pretty, std::string& text, std::string* error, std::vector<std::string>& left) const {
    const auto leave = [&](const std::string& path, const std::string& why) { left.push_back(path + ": " + why + "; not written"); };

    Json::Writer writer(pretty);
    writer.BeginObject();
    writer.Key("Version").Int(std::max(m_version, kVersion));

    // Video: only what is stated and would read back.
    const bool windowOk = windowSize && validSize(*windowSize);
    const bool modeOk = fullscreenSize && validSize(*fullscreenSize);
    const bool refreshOk = fullscreenRefresh && validRefresh(*fullscreenRefresh);
    const bool limitOk = frameLimit && validFrameLimit(*frameLimit);
    const bool scaleOk = renderScale && validRenderScale(*renderScale);
    const bool uiOk = uiScale && validUiScale(*uiScale);
    const bool sunOk = shadowMapSize && validShadowSize(*shadowMapSize);
    const bool lampOk = lampShadowMapSize && validShadowSize(*lampShadowMapSize);
    const bool reachOk = shadowDistance && validShadowDistance(*shadowDistance);
    if (shadowMapSize && !sunOk) leave("Video.ShadowMapSize", "not " + shadowSizeWords());
    if (lampShadowMapSize && !lampOk) leave("Video.LampShadowMapSize", "not " + shadowSizeWords());
    if (shadowDistance && !reachOk) leave("Video.ShadowDistance", "not a number of units above 0");
    if (windowSize && !windowOk) leave("Video.WindowSize", "not a usable window size");
    if (fullscreenSize && !modeOk) leave("Video.FullscreenSize", "not a usable mode");
    if (fullscreenRefresh && !refreshOk) leave("Video.FullscreenRefresh", "not 0 or 1 to " + std::to_string(kMaxRefreshRate) + " Hz");
    if (frameLimit && !limitOk) leave("Video.FrameLimit", "not " + limitWords());
    if (renderScale && !scaleOk) leave("Video.RenderScale", "not a mode with a fraction above 0 and at most 1");
    if (uiScale && !uiOk) leave("Video.UiScale", "not a number from 0.25 to 4");
    if (fullscreen || windowOk || modeOk || refreshOk || present || limitOk || scaleOk || uiOk || sunOk || lampOk || reachOk || !m_keptVideo.empty()) {
        writer.Key("Video").BeginObject();
        if (fullscreen) writer.Key("Fullscreen").Bool(*fullscreen);
        if (windowOk) writer.Key("WindowWidth").Int(windowSize->width).Key("WindowHeight").Int(windowSize->height);
        if (modeOk) writer.Key("FullscreenWidth").Int(fullscreenSize->width).Key("FullscreenHeight").Int(fullscreenSize->height);
        if (refreshOk) writer.Key("FullscreenRefresh").Int(*fullscreenRefresh);
        if (present) writer.Key("Present").String(PresentPreferenceName(*present));
        if (limitOk) writer.Key("FrameLimit").Int(*frameLimit);
        if (scaleOk) {
            writer.Key("RenderScale").BeginObject().Key("Mode").String(modeWord(renderScale->mode));
            if (renderScale->mode != RenderScaleMode::Automatic) writer.Key("Fraction").Float(renderScale->fraction);
            for (const auto& entry : m_keptRenderScale) writer.Key(entry.first).Tree(entry.second);
            writer.EndObject();
        }
        if (uiOk) writer.Key("UiScale").Float(*uiScale);
        if (sunOk) writer.Key("ShadowMapSize").Int(*shadowMapSize);
        if (lampOk) writer.Key("LampShadowMapSize").Int(*lampShadowMapSize);
        if (reachOk) writer.Key("ShadowDistance").Float(*shadowDistance);
        for (const auto& entry : m_keptVideo) writer.Key(entry.first).Tree(entry.second);
        writer.EndObject();
    }

    // Audio.
    std::vector<std::pair<std::string, float>> gains;
    for (const auto& entry : volumes) {
        if (!validName(entry.first)) leave("Audio.Volumes." + shortName(entry.first), "not a usable group name");
        else if (!validGain(entry.second)) leave("Audio.Volumes." + shortName(entry.first), "not a number from 0 to 1");
        else if (gains.size() >= kMaxVolumes) leave("Audio.Volumes." + shortName(entry.first), "more than " + std::to_string(kMaxVolumes) + " groups");
        else gains.emplace_back(entry.first, entry.second);
    }
    if (!gains.empty() || !m_keptAudio.empty()) {
        writer.Key("Audio").BeginObject();
        if (!gains.empty()) {
            writer.Key("Volumes").BeginObject();
            for (const auto& gain : gains) writer.Key(gain.first).Float(gain.second);
            writer.EndObject();
        }
        for (const auto& entry : m_keptAudio) writer.Key(entry.first).Tree(entry.second);
        writer.EndObject();
    }

    if (language) {
        if (validLanguage(*language)) writer.Key("Language").String(*language);
        else leave("Language", "not 1 to " + std::to_string(kMaxLanguageBytes) + " letters, digits, '-' or '_'");
    }

    if (controls) {
        Json::Value tree;
        std::string treeError;
        if (!Json::Parse(InputMap::Serialize(*controls), tree, treeError)) {
            if (error != nullptr) *error = "the controls did not write as JSON: " + treeError;
            return false;
        }
        writer.Key("Controls").Tree(tree);
    }

    // Accessibility (HU10).
    const auto usable = [&](const char* key, const std::optional<float>& value, float low, float high) {
        if (!value) return false;
        if (inRange(*value, low, high)) return true;
        leave(std::string("Accessibility.") + key, "not " + rangeWords(low, high));
        return false;
    };
    const bool textOk = usable("TextScale", textScale, Accessibility::kMinTextScale, Accessibility::kMaxTextScale);
    const bool flashOk = usable("FlashLimit", flashLimit, 0.0f, 1.0f);
    const bool sizeOk = usable("CaptionSize", captionSize, Accessibility::kMinCaptionSize, Accessibility::kMaxCaptionSize);
    const bool backingOk = usable("CaptionBacking", captionBacking, 0.0f, 1.0f);
    if (textOk || reduceMotion || flashOk || highContrast || colourVision || captions || sizeOk || backingOk || holdToToggle || !m_keptAccessibility.empty()) {
        writer.Key("Accessibility").BeginObject();
        if (textOk) writer.Key("TextScale").Float(*textScale);
        if (reduceMotion) writer.Key("ReduceMotion").Bool(*reduceMotion);
        if (flashOk) writer.Key("FlashLimit").Float(*flashLimit);
        if (highContrast) writer.Key("HighContrast").Bool(*highContrast);
        if (colourVision) writer.Key("ColourVision").String(visionWord(*colourVision));
        if (captions) writer.Key("Captions").Bool(*captions);
        if (sizeOk) writer.Key("CaptionSize").Float(*captionSize);
        if (backingOk) writer.Key("CaptionBacking").Float(*captionBacking);
        if (holdToToggle) {
            writer.Key("HoldToToggle").BeginArray();
            std::vector<std::string> said;
            for (const std::string& name : *holdToToggle) {
                if (!validName(name)) leave("Accessibility.HoldToToggle", "\"" + shortName(name) + "\" is not an action's name");
                else if (std::find(said.begin(), said.end(), name) != said.end()) continue;
                else if (said.size() >= kMaxToggles) leave("Accessibility.HoldToToggle", "more than " + std::to_string(kMaxToggles) + " actions");
                else {
                    said.push_back(name);
                    writer.String(name);
                }
            }
            writer.EndArray();
        }
        for (const auto& entry : m_keptAccessibility) writer.Key(entry.first).Tree(entry.second);
        writer.EndObject();
    }

    for (const auto& entry : m_extras) {
        if (IsReservedName(entry.first) || !validName(entry.first)) {
            leave(shortName(entry.first), "not a usable key");
            continue;
        }
        writer.Key(entry.first).Tree(entry.second);
    }

    writer.EndObject();
    if (!writer.Complete()) {
        if (error != nullptr) *error = "the settings could not be written so that they read back: " + writer.Error();
        return false;
    }
    text = writer.Take();
    if (text.empty() || text.back() != '\n') text.push_back('\n');
    return true;
}

bool PlayerSettings::Save(const std::filesystem::path& path, std::string& error, std::string* warning) const {
    std::string text;
    std::vector<std::string> skipped;
    if (!Serialize(text, &error, &skipped)) return false;

    // A file over the limit is not damaged: Load left it where it is (UserFile::ReadRecovering), and this write is the first thing that would replace it. So it is kept first, whole, as <name>.bad-N,
    // and when it cannot be kept it is not replaced.
    std::string keptAs;
    std::error_code sizeError;
    if (std::filesystem::is_regular_file(path, sizeError) && std::filesystem::file_size(path, sizeError) > kMaxBytes && !sizeError) {
        std::string asideError;
        const std::filesystem::path kept = UserFile::CopyAside(path, &asideError);
        if (kept.empty()) {
            error = "the settings were not written over a file of more than " + std::to_string(kMaxBytes) + " bytes that could not be kept: " + asideError;
            return false;
        }
        keptAs = "the file of more than " + std::to_string(kMaxBytes) + " bytes that was replaced is kept as " + kept.filename().string();
    }

    UserFile::WriteOptions options;
    options.keepBackup = true;
    // A primary that does not read as settings is not a backup: a save made on top of damage must not replace the last good file with it.
    options.backupIf = [](const std::string& existing) {
        PlayerSettings probe;
        LoadReport report;
        return probe.Parse(existing, report);
    };
    const UserFile::WriteResult result = UserFile::WriteAtomic(path, text, options);
    if (!result.ok) {
        error = result.error;
        return false;
    }
    if (warning != nullptr) {
        warning->clear();
        for (const std::string& line : skipped) *warning += (warning->empty() ? "" : "; ") + line;
        if (!keptAs.empty()) *warning += (warning->empty() ? "" : "; ") + keptAs;
        if (!result.warning.empty()) *warning += std::string(warning->empty() ? "" : "; ") + result.warning;
    }
    return true;
}

// ---- Applying --------------------------------------------------------------------------------------------------------------------

ApplyReport PlayerSettings::Apply(const Targets& targets) const {
    ApplyReport report;
    const auto requested = [&](const std::string& what, const std::string& detail) { report.items.push_back({what, true, detail}); };
    const auto skippedItem = [&](const std::string& what, const std::string& why) { report.items.push_back({what, false, why}); };
    const std::string noWindow = "there is no WindowControl to ask";
    WindowControl* const window = targets.window;

    // The windowed size first, so that a fullscreen request after it is the last of its own kind and the size is where the window returns to.
    if (windowSize) {
        if (window == nullptr) skippedItem("Video.WindowSize", noWindow);
        else if (!validSize(*windowSize)) skippedItem("Video.WindowSize", "not a usable window size");
        else if (!window->SetWindowedSize(windowSize->width, windowSize->height)) skippedItem("Video.WindowSize", "the window refused it");
        else requested("Video.WindowSize", std::to_string(windowSize->width) + "x" + std::to_string(windowSize->height));
    }

    if (fullscreen) {
        const bool wantsMode = *fullscreen && fullscreenSize.has_value();
        const char* const what = wantsMode ? "Video.FullscreenMode" : "Video.Fullscreen";
        if (window == nullptr) {
            skippedItem(what, noWindow);
        } else if (!*fullscreen) {
            window->SetFullscreen(false);
            requested(what, "windowed");
        } else if (!wantsMode) {
            window->SetFullscreen(true);
            requested(what, "fullscreen at the monitor's current mode");
        } else {
            const Size mode = *fullscreenSize;
            const std::string size = std::to_string(mode.width) + "x" + std::to_string(mode.height);
            const std::uint32_t rate = fullscreenRefresh.value_or(WindowControl::kDesktopRefreshRate);
            const std::vector<DisplayMode> modes = window->DisplayModes();
            const DisplayMode desktop = window->DesktopMode();
            // Asked of the same function SetFullscreenMode refuses by, so that a mode this monitor lacks is a fall-back here and not a warning in the log.
            const auto offered = [&](std::uint32_t asked) { return WindowControl::ChooseFullscreenMode(modes, desktop, mode.width, mode.height, asked).width != 0; };
            if (!validSize(mode)) {
                window->SetFullscreen(true);
                requested(what, size + " is not a usable mode; covering the monitor at its current mode");
            } else if (offered(rate) && window->SetFullscreenMode(mode.width, mode.height, rate)) {
                requested(what, size + (rate == WindowControl::kDesktopRefreshRate ? "" : " at " + hz(rate)));
            } else if (rate != WindowControl::kDesktopRefreshRate && offered(WindowControl::kHighestRefreshRate) &&
                       window->SetFullscreenMode(mode.width, mode.height, WindowControl::kHighestRefreshRate)) {
                requested(what, size + " at the highest rate it is offered at (" + hz(rate) + " is not)");
            } else {
                window->SetFullscreen(true);
                requested(what, size + " is not offered by this monitor; covering it at its current mode");
            }
        }
    }

    if (present) {
        if (window == nullptr) {
            skippedItem("Video.Present", noWindow);
        } else {
            window->SetPresentPreference(*present);
            requested("Video.Present", PresentPreferenceName(*present));
        }
    }
    if (frameLimit) {
        if (window == nullptr) skippedItem("Video.FrameLimit", noWindow);
        else if (!validFrameLimit(*frameLimit)) skippedItem("Video.FrameLimit", "not " + limitWords());
        else if (!window->SetFrameRateLimit(*frameLimit)) skippedItem("Video.FrameLimit", "the window refused it");
        else requested("Video.FrameLimit", *frameLimit == 0 ? "no limit" : hz(*frameLimit));
    }

    if (renderScale) {
        RenderScaleControl* const control = targets.renderScale;
        if (control == nullptr) {
            skippedItem("Video.RenderScale", "there is no RenderScaleControl to ask");
        } else if (!validRenderScale(*renderScale)) {
            skippedItem("Video.RenderScale", "not a mode with a fraction above 0 and at most 1");
        } else {
            switch (renderScale->mode) {
                case RenderScaleMode::Automatic: control->RequestAutomatic(); break;
                case RenderScaleMode::Fixed: control->RequestFixed(renderScale->fraction); break;
                case RenderScaleMode::Capped: control->RequestCapped(renderScale->fraction); break;
            }
            std::string detail = modeWord(renderScale->mode);
            if (renderScale->mode != RenderScaleMode::Automatic) detail += " " + Json::FloatText(renderScale->fraction);
            // The engine publishes whether a controller exists only after a frame's controller step, so before the first frame it cannot be known: the request
            // is made, and it takes hold where the game runs DynamicResolution.
            if (!control->Available()) detail += " (takes hold where the game runs DynamicResolution; not known before the first frame)";
            requested("Video.RenderScale", detail);
        }
    }

    if (uiScale) {
        if (targets.uiScale == nullptr) {
            skippedItem("Video.UiScale", "there is no UIScaleSettings to set");
        } else if (!validUiScale(*uiScale)) {
            skippedItem("Video.UiScale", "not a number from 0.25 to 4");
        } else {
            targets.uiScale->userScale = *uiScale;
            requested("Video.UiScale", Json::FloatText(*uiScale));
        }
    }

    // The shadows: the sizes are one request to the renderer (0 keeps the launch's for the one nobody chose), the distance a cap on the scene's own.
    if (shadowMapSize || lampShadowMapSize || shadowDistance) {
        static const char* const noShadows = "there is no ShadowQualityControl to ask";
        ShadowQualityControl* const control = targets.shadowQuality;
        uint32_t sun = 0;
        uint32_t lamps = 0;
        for (const auto& [name, chosen, out] : {std::tuple<const char*, const std::optional<std::uint32_t>&, uint32_t&>{"Video.ShadowMapSize", shadowMapSize, sun},
                                                {"Video.LampShadowMapSize", lampShadowMapSize, lamps}}) {
            if (!chosen) continue;
            if (control == nullptr) skippedItem(name, noShadows);
            else if (!validShadowSize(*chosen)) skippedItem(name, "not " + shadowSizeWords());
            else {
                out = *chosen;
                requested(name, std::to_string(*chosen) + " texels a side");
            }
        }
        if (sun != 0 || lamps != 0) control->RequestMapSizes(sun, lamps);
        if (shadowDistance) {
            if (control == nullptr) skippedItem("Video.ShadowDistance", noShadows);
            else if (!validShadowDistance(*shadowDistance)) skippedItem("Video.ShadowDistance", "not a number of units above 0");
            else {
                control->RequestDistanceCap(*shadowDistance);
                requested("Video.ShadowDistance", "no further than " + Json::FloatText(*shadowDistance) + " units");
            }
        }
    }

    for (const auto& entry : volumes) {
        const std::string what = "Audio.Volumes." + shortName(entry.first);
        if (targets.audio == nullptr) {
            skippedItem(what, "there is no AudioEngine to ask");
            continue;
        }
        const std::uint8_t group = targets.audio->GroupByName(entry.first);
        if (group == AudioGroups::Invalid) {
            skippedItem(what, "no volume group is called \"" + shortName(entry.first) + "\" (a game's own group is made with DefineGroup before the settings are applied)");
        } else if (!validGain(entry.second)) {
            skippedItem(what, "not a number from 0 to 1");
        } else {
            targets.audio->SetGroupGain(group, entry.second, targets.volumeRampSeconds);
            requested(what, Json::FloatText(entry.second));
        }
    }

    // The saved language (HU4), for a game that has string tables; one with none keeps the report it had before there were any.
    if (language && targets.localisation != nullptr) {
        Localisation& strings = *targets.localisation;
        if (strings.Pinned()) skippedItem("Language", "--language chose the language of this run");
        else if (strings.SetLanguage(*language)) requested("Language", strings.Language());
        else skippedItem("Language", "there is no string table for " + *language);
    }

    if (controls && targets.applyControls) {
        std::string why;
        if (ImportPlayerControls(*controls, why)) requested("Controls", "the player's changes over the authored map");
        else skippedItem("Controls", why);
    }

    // Accessibility (HU10): what is stated, and nothing else.
    const auto choose = [&](const char* key, bool stated, bool valid, const std::string& detail, auto&& assign) {
        if (!stated) return;
        const std::string what = std::string("Accessibility.") + key;
        if (targets.accessibility == nullptr) skippedItem(what, "there is no AccessibilitySettings to set");
        else if (!valid) skippedItem(what, "out of range");
        else {
            assign(*targets.accessibility);
            requested(what, detail);
        }
    };
    const auto onOff = [](const std::optional<bool>& value) { return std::string(value.value_or(false) ? "on" : "off"); };
    choose("TextScale", textScale.has_value(), inRange(textScale.value_or(1.0f), Accessibility::kMinTextScale, Accessibility::kMaxTextScale),
           Json::FloatText(textScale.value_or(1.0f)), [&](AccessibilitySettings& s) { s.textScale = *textScale; });
    choose("ReduceMotion", reduceMotion.has_value(), true, onOff(reduceMotion), [&](AccessibilitySettings& s) { s.reduceMotion = *reduceMotion; });
    choose("FlashLimit", flashLimit.has_value(), inRange(flashLimit.value_or(1.0f), 0.0f, 1.0f), Json::FloatText(flashLimit.value_or(1.0f)),
           [&](AccessibilitySettings& s) { s.flashLimit = *flashLimit; });
    choose("HighContrast", highContrast.has_value(), true, onOff(highContrast), [&](AccessibilitySettings& s) { s.highContrast = *highContrast; });
    choose("ColourVision", colourVision.has_value(), true, visionWord(colourVision.value_or(ColourVision::None)),
           [&](AccessibilitySettings& s) { s.colourVision = *colourVision; });
    choose("Captions", captions.has_value(), true, onOff(captions), [&](AccessibilitySettings& s) { s.captions = *captions; });
    choose("CaptionSize", captionSize.has_value(), inRange(captionSize.value_or(28.0f), Accessibility::kMinCaptionSize, Accessibility::kMaxCaptionSize),
           Json::FloatText(captionSize.value_or(28.0f)), [&](AccessibilitySettings& s) { s.captionSize = *captionSize; });
    choose("CaptionBacking", captionBacking.has_value(), inRange(captionBacking.value_or(0.0f), 0.0f, 1.0f), Json::FloatText(captionBacking.value_or(0.0f)),
           [&](AccessibilitySettings& s) { s.captionBacking = *captionBacking; });
    if (holdToToggle && targets.applyControls) {
        Input::SetToggleActions(*holdToToggle);
        requested("Accessibility.HoldToToggle", std::to_string(Input::ToggleActions().size()) + " action(s) are switches");
    }
    return report;
}

ApplyReport PlayerSettings::Apply(entt::registry& registry) const {
    Targets targets;
    if (auto* const* window = registry.ctx().find<WindowControl*>()) targets.window = *window;
    if (auto* const* scale = registry.ctx().find<RenderScaleControl*>()) targets.renderScale = *scale;
    if (auto* const* engine = registry.ctx().find<AudioEngine*>()) targets.audio = *engine;   // through the interface: no symbol of AudioEngine.cpp (AudioLedger.cpp)
    if (auto* const* shadows = registry.ctx().find<ShadowQualityControl*>()) targets.shadowQuality = *shadows;
    targets.localisation = registry.ctx().find<Localisation>();
    if (textScale || reduceMotion || flashLimit || highContrast || colourVision || captions || captionSize || captionBacking) {
        auto* settings = registry.ctx().find<AccessibilitySettings>();
        if (settings == nullptr) settings = &registry.ctx().emplace<AccessibilitySettings>();
        targets.accessibility = settings;
    }
    if (uiScale) {
        auto* settings = registry.ctx().find<UICanvas::UIScaleSettings>();
        if (settings == nullptr) settings = &registry.ctx().emplace<UICanvas::UIScaleSettings>();
        targets.uiScale = settings;
    }
    return Apply(targets);
}

ApplyReport PlayerSettings::ApplyToManifest(GameManifest& manifest) const {
    ApplyReport report;
    const auto requested = [&](const std::string& what, const std::string& detail) { report.items.push_back({what, true, detail}); };
    const auto skippedItem = [&](const std::string& what, const std::string& why) { report.items.push_back({what, false, why}); };

    if (windowSize) {
        if (!validSize(*windowSize)) {
            skippedItem("Video.WindowSize", "not a usable window size");
        } else {
            manifest.width = windowSize->width;
            manifest.height = windowSize->height;
            // A fitted window overrides a stated size (GameManifest::fitWindowToMonitor), and the player's size is the more specific.
            manifest.fitWindowToMonitor = 0.0f;
            requested("Video.WindowSize", std::to_string(windowSize->width) + "x" + std::to_string(windowSize->height));
        }
    }
    if (fullscreen) {
        manifest.fullscreen = *fullscreen;
        requested("Video.Fullscreen", *fullscreen ? "fullscreen" : "windowed");
    }
    if (present) {
        manifest.presentPreference = *present;
        requested("Video.Present", PresentPreferenceName(*present));
    }
    if (frameLimit) {
        if (!validFrameLimit(*frameLimit)) {
            skippedItem("Video.FrameLimit", "not " + limitWords());
        } else {
            manifest.frameRateLimit = *frameLimit;
            requested("Video.FrameLimit", *frameLimit == 0 ? "no limit" : hz(*frameLimit));
        }
    }
    // The maps exist from the renderer's start, so a chosen size is the manifest's. The lamps follow the sun in a manifest that names only one, so a choice that leaves
    // them alone writes down what they were before the sun moves.
    if (shadowMapSize || lampShadowMapSize) {
        const ShadowMapSizes before = GameRuntime::ResolveShadowMapSizes(manifest);
        if (shadowMapSize) {
            if (!validShadowSize(*shadowMapSize)) {
                skippedItem("Video.ShadowMapSize", "not " + shadowSizeWords());
            } else {
                manifest.shadowMapResolution = *shadowMapSize;
                if (manifest.lampShadowMapResolution == 0) manifest.lampShadowMapResolution = before.point;
                requested("Video.ShadowMapSize", std::to_string(*shadowMapSize) + " texels a side");
            }
        }
        if (lampShadowMapSize) {
            if (!validShadowSize(*lampShadowMapSize)) {
                skippedItem("Video.LampShadowMapSize", "not " + shadowSizeWords());
            } else {
                manifest.lampShadowMapResolution = *lampShadowMapSize;
                requested("Video.LampShadowMapSize", std::to_string(*lampShadowMapSize) + " texels a side");
            }
        }
    }
    return report;
}

} // namespace Supersonic
