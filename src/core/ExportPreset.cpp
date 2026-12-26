#include "core/ExportPreset.hpp"

#include "core/AtomicFile.hpp"
#include "core/GameRuntime.hpp"
#include "core/Json.hpp"
#include "core/JsonWriter.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <system_error>

namespace fs = std::filesystem;

namespace Supersonic {

namespace {

// One character of UTF-8 per element; a byte that does not begin a character is kept as itself, above every code point, so that two different
// broken names never compare equal. '?' is one character of this, and '*' cannot stop half way into one.
std::u32string decodeUtf8(std::string_view text) {
    std::u32string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        std::size_t length = 1;
        std::uint32_t code = lead;
        if (lead >= 0xC2 && lead <= 0xDF) { length = 2; code = lead & 0x1Fu; }
        else if (lead >= 0xE0 && lead <= 0xEF) { length = 3; code = lead & 0x0Fu; }
        else if (lead >= 0xF0 && lead <= 0xF4) { length = 4; code = lead & 0x07u; }
        bool whole = i + length <= text.size();
        for (std::size_t k = 1; whole && k < length; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0) != 0x80) whole = false;
            else code = (code << 6) | (next & 0x3Fu);
        }
        if (!whole || (lead >= 0x80 && length == 1)) {
            out.push_back(static_cast<char32_t>(0x110000u + lead));
            i += 1;
            continue;
        }
        out.push_back(static_cast<char32_t>(code));
        i += length;
    }
    return out;
}

// The pieces of a pattern: a character, '?', '*', "**" and "**/".
struct PatternToken {
    enum class Kind { Literal, One, Star, Across, Directories } kind{Kind::Literal};
    char32_t literal{0};
};

std::vector<PatternToken> tokensOf(const std::u32string& pattern) {
    std::vector<PatternToken> tokens;
    for (std::size_t i = 0; i < pattern.size();) {
        const char32_t c = pattern[i];
        if (c == U'*') {
            std::size_t end = i;
            while (end < pattern.size() && pattern[end] == U'*') ++end;
            if (end - i == 1) {
                tokens.push_back({PatternToken::Kind::Star, 0});
            } else if (end < pattern.size() && pattern[end] == U'/') {
                tokens.push_back({PatternToken::Kind::Directories, 0});
                ++end;
            } else {
                tokens.push_back({PatternToken::Kind::Across, 0});
            }
            i = end;
            continue;
        }
        tokens.push_back({c == U'?' ? PatternToken::Kind::One : PatternToken::Kind::Literal, c});
        ++i;
    }
    return tokens;
}

// ---- Reading a preset ---------------------------------------------------------------------------------------------------

// The keys a preset may hold. "Notices" is S33's, "Pack" HU12's.
const char* const kPresetKeys[] = {"Name",       "Output",    "Platform",      "StartupScene",  "Title",       "Width",
                                   "Height",     "Fullscreen", "InputMap",     "Fonts",         "Trees",       "Exclude",
                                   "Executable", "Libraries",  "CopyLibraries", "WriteManifest", "RequireTrees", "Notices", "Pack"};

// Reads one preset object into `preset`; false with `error` (without the "preset N: " the caller puts in front).
bool readPreset(const Json::Value& object, ExportPreset& preset, std::string& error) {
    for (const std::string& key : object.OrderedKeys()) {
        if (std::none_of(std::begin(kPresetKeys), std::end(kPresetKeys), [&](const char* known) { return key == known; })) {
            error = "unknown key \"" + key + "\"";
            return false;
        }
    }

    // A value of the wrong type is an error here: AsString, AsNumber and AsBool answer their fallback for one, silently.
    const auto text = [&](const char* key, std::string& out, bool required) {
        if (!object.Has(key)) {
            if (required) error = std::string("there is no ") + key;
            return !required;
        }
        if (!object[key].IsString()) {
            error = std::string(key) + " must be a string";
            return false;
        }
        out = object[key].AsString();
        return true;
    };
    const auto flag = [&](const char* key, bool& out) {
        if (!object.Has(key)) return true;
        if (!object[key].IsBool()) {
            error = std::string(key) + " must be true or false";
            return false;
        }
        out = object[key].AsBool();
        return true;
    };
    const auto size = [&](const char* key, int& out) {
        if (!object.Has(key)) return true;
        const Json::Value& value = object[key];
        const double number = value.AsNumber(0.0);
        if (!value.IsNumber() || std::floor(number) != number || number < 64.0 || number > 16384.0) {
            error = std::string(key) + " must be an integer from 64 to 16384";
            return false;
        }
        out = static_cast<int>(number);
        return true;
    };
    // A relative path under the project, which a preset may name a file or a folder by.
    const auto relative = [&](const char* key, const std::string& value) {
        std::string why;
        if (IsExportRelativePath(value, &why)) return true;
        error = std::string(key) + " is not a path under the project: " + why;
        return false;
    };
    const auto strings = [&](const char* key, std::vector<std::string>& out) {
        const Json::Value& value = object[key];
        bool allStrings = value.IsArray();
        for (const Json::Value& item : value.AsArray()) allStrings = allStrings && item.IsString();
        if (!allStrings) {
            error = std::string(key) + " must be a list of strings";
            return false;
        }
        for (const Json::Value& item : value.AsArray()) out.push_back(item.AsString());
        return true;
    };

    if (!text("Name", preset.name, true)) return false;
    if (preset.name.empty() || preset.name.size() > kMaxPresetName) {
        error = "Name must be 1 to " + std::to_string(kMaxPresetName) + " bytes";
        return false;
    }
    for (const char c : preset.name) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x20 || byte == 0x7F) {
            error = "Name holds a control character";
            return false;
        }
    }

    if (!text("Output", preset.output, true) || !relative("Output", preset.output)) return false;

    if (object.Has("Platform")) {
        if (!text("Platform", preset.platform, false)) return false;
        if (preset.platform == "android" || preset.platform == "ios") {
            error = "Platform \"" + preset.platform + "\" is not implemented: a game's own build makes those packages";
            return false;
        }
        if (preset.platform != "windows" && preset.platform != "linux" && preset.platform != "macos") {
            error = "Platform must be \"windows\", \"linux\" or \"macos\"";
            return false;
        }
    }

    // The files a preset names go into the package at the same place, so they are under assets/.
    const std::pair<const char*, std::string*> named[] = {
        {"StartupScene", &preset.startupScene}, {"InputMap", &preset.inputMap}, {"Fonts", &preset.fonts}};
    for (const auto& [key, out] : named) {
        if (!object.Has(key)) continue;
        if (!text(key, *out, false) || !relative(key, *out)) return false;
        if (out->rfind("assets/", 0) != 0) {
            error = std::string(key) + " must be a file under assets/";
            return false;
        }
    }

    if (object.Has("Pack")) {
        if (!text("Pack", preset.pack, false)) return false;
        std::string why;
        if (!GameRuntime::IsPackName(preset.pack, &why)) {
            error = "Pack is not the name of a file beside the program: " + why;
            return false;
        }
    }

    if (!text("Title", preset.title, false)) return false;
    if (!size("Width", preset.width) || !size("Height", preset.height)) return false;
    if (object.Has("Width") != object.Has("Height")) {
        error = "Width and Height are given together or not at all";
        return false;
    }
    if (!flag("Fullscreen", preset.fullscreen) || !flag("CopyLibraries", preset.copyLibraries) ||
        !flag("WriteManifest", preset.writeManifest) || !flag("RequireTrees", preset.requireTrees) || !flag("Notices", preset.notices)) {
        return false;
    }

    if (object.Has("Trees")) {
        if (!strings("Trees", preset.trees)) return false;
        if (preset.trees.empty()) {
            error = "Trees names no folder (leave the key out for the default ten)";
            return false;
        }
        for (std::size_t i = 0; i < preset.trees.size(); ++i) {
            const std::string& tree = preset.trees[i];
            if (!IsExportRelativePath(tree) || tree.find('/') != std::string::npos) {
                error = "Trees holds \"" + tree + "\", which is not the name of one folder under assets/";
                return false;
            }
            const auto earlier = preset.trees.begin() + static_cast<std::ptrdiff_t>(i);
            if (std::find(preset.trees.begin(), earlier, tree) != earlier) {
                error = "Trees names \"" + tree + "\" twice";
                return false;
            }
        }
    }

    if (object.Has("Exclude")) {
        if (!strings("Exclude", preset.exclude)) return false;
        for (const std::string& pattern : preset.exclude) {
            if (pattern.empty() || pattern.front() == '/' || pattern.find('\\') != std::string::npos) {
                error = "Exclude holds \"" + pattern + "\": a pattern is on the path inside the package, with '/' between the parts";
                return false;
            }
        }
    }

    const std::pair<const char*, std::string*> places[] = {{"Executable", &preset.executable}, {"Libraries", &preset.libraries}};
    for (const auto& [key, out] : places) {
        if (!object.Has(key)) continue;
        if (!text(key, *out, false) || !relative(key, *out)) return false;
    }
    return true;
}

// A version as the file has it, where an integer holds it: casting anything larger is undefined.
std::string versionText(double number) {
    if (number < 1e15) return std::to_string(static_cast<long long>(number));
    char text[32];
    std::snprintf(text, sizeof(text), "%g", number);
    return text;
}

} // namespace

bool IsExportRelativePath(std::string_view path, std::string* why) {
    const auto refuse = [&](const char* rule) {
        if (why != nullptr) *why = rule;
        return false;
    };
    if (path.empty()) return refuse("it is empty");
    for (const char c : path) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x20 || byte == 0x7F) return refuse("it holds a control character");
        if (c == '\\') return refuse("it holds a backslash (the parts are separated by '/')");
        if (c == ':') return refuse("it holds a ':' (no drive letter, no stream)");
    }
    // Bytes that are not UTF-8 are a mistake in the file, and on Windows the conversion to a path would throw.
    if (!Json::IsValidUtf8(std::string(path))) return refuse("it is not UTF-8");
    if (path.front() == '/') return refuse("it starts at the root");
    std::size_t start = 0;
    while (true) {
        const std::size_t slash = path.find('/', start);
        const std::string_view part = path.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
        if (part.empty()) return refuse("it has an empty part (a '//' or a '/' at the end)");
        if (part == "." || part == "..") return refuse("it has a '.' or '..' part");
        if (slash == std::string_view::npos) break;
        start = slash + 1;
    }
    return true;
}

std::filesystem::path ExportPathFromUtf8(std::string_view utf8) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string ExportPathToUtf8(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

bool MatchExportPattern(std::string_view pattern, std::string_view path) {
    const std::u32string text = decodeUtf8(path);
    const std::size_t n = text.size();

    // reached[j]: the tokens so far can take exactly the first j characters. One pass per token, so a pattern of many stars costs
    // tokens times characters and never backtracks.
    std::vector<char> reached(n + 1, 0);
    reached[0] = 1;
    for (const PatternToken& token : tokensOf(decodeUtf8(pattern))) {
        std::vector<char> next(n + 1, 0);
        bool carry = false;   // a place already reached from which a star can still be taking characters
        for (std::size_t j = 0; j <= n; ++j) {
            switch (token.kind) {
                case PatternToken::Kind::Literal:
                    next[j] = j > 0 && reached[j - 1] && text[j - 1] == token.literal;
                    break;
                case PatternToken::Kind::One:
                    next[j] = j > 0 && reached[j - 1] && text[j - 1] != U'/';
                    break;
                case PatternToken::Kind::Star:
                    carry = carry || reached[j];
                    next[j] = carry;
                    if (j < n && text[j] == U'/') carry = false;
                    break;
                case PatternToken::Kind::Across:
                    carry = carry || reached[j];
                    next[j] = carry;
                    break;
                case PatternToken::Kind::Directories:
                    // Nothing, or anything that ends in '/' from a place already reached.
                    next[j] = reached[j] || (j > 0 && carry && text[j - 1] == U'/');
                    carry = carry || reached[j];
                    break;
            }
        }
        reached.swap(next);
    }
    return reached[n] != 0;
}

bool ParseExportPresets(const std::string& text, std::vector<ExportPreset>& out, std::string& error) {
    out.clear();
    const auto refuse = [&](const std::string& why) {
        out.clear();
        error = why;
        return false;
    };

    // A key said twice would otherwise take the last of the two, and the first would mean nothing with nothing to say so.
    Json::Parser parser(text, /*refuseRepeatedKeys=*/true);
    Json::Value root;
    if (!parser.Parse(root)) return refuse("not a JSON document: " + parser.Error());
    if (!root.IsObject()) return refuse("the document must be an object with \"Version\" and \"Presets\"");

    // The version first: a file from a newer engine may hold keys this one has never heard of, and must be told apart by it.
    if (!root.Has("Version")) return refuse("there is no Version");
    const Json::Value& version = root["Version"];
    const double number = version.AsNumber(0.0);
    if (!version.IsNumber() || std::floor(number) != number || number < 1.0) {
        return refuse("Version must be the integer " + std::to_string(kExportPresetsVersion));
    }
    if (number > static_cast<double>(kExportPresetsVersion)) {
        return refuse("Version " + versionText(number) + " was written by a newer engine; this one reads " +
                      std::to_string(kExportPresetsVersion));
    }
    for (const std::string& key : root.OrderedKeys()) {
        if (key != "Version" && key != "Presets") return refuse("unknown key \"" + key + "\"");
    }
    if (!root.Has("Presets")) return refuse("there is no Presets");
    if (!root["Presets"].IsArray()) return refuse("Presets must be a list");

    for (const Json::Value& entry : root["Presets"].AsArray()) {
        const std::string where = "preset " + std::to_string(out.size()) + ": ";
        if (!entry.IsObject()) return refuse(where + "it is not an object");
        ExportPreset preset;
        std::string why;
        if (!readPreset(entry, preset, why)) return refuse(where + why);
        for (std::size_t i = 0; i < out.size(); ++i) {
            if (out[i].name == preset.name) {
                return refuse(where + "Name \"" + preset.name + "\" is already preset " + std::to_string(i) + "'s");
            }
        }
        out.push_back(std::move(preset));
    }
    error.clear();
    return true;
}

std::string SerializeExportPresets(const std::vector<ExportPreset>& presets) {
    const ExportPreset none;
    Json::Writer writer;
    writer.BeginObject();
    writer.Key("Version").Int(kExportPresetsVersion);
    writer.Key("Presets").BeginArray();
    for (const ExportPreset& p : presets) {
        writer.BeginObject();
        writer.Key("Name").String(p.name);
        writer.Key("Output").String(p.output);
        if (p.platform != none.platform) writer.Key("Platform").String(p.platform);
        if (p.startupScene != none.startupScene) writer.Key("StartupScene").String(p.startupScene);
        if (p.title != none.title) writer.Key("Title").String(p.title);
        if (p.width != 0 || p.height != 0) {
            writer.Key("Width").Int(p.width);
            writer.Key("Height").Int(p.height);
        }
        if (p.fullscreen != none.fullscreen) writer.Key("Fullscreen").Bool(p.fullscreen);
        if (p.inputMap != none.inputMap) writer.Key("InputMap").String(p.inputMap);
        if (p.fonts != none.fonts) writer.Key("Fonts").String(p.fonts);
        const std::pair<const char*, const std::vector<std::string>*> lists[] = {{"Trees", &p.trees}, {"Exclude", &p.exclude}};
        for (const auto& [key, list] : lists) {
            if (list->empty()) continue;
            writer.Key(key).BeginArray(Json::Writer::Layout::Inline);
            for (const std::string& item : *list) writer.String(item);
            writer.EndArray();
        }
        if (p.executable != none.executable) writer.Key("Executable").String(p.executable);
        if (p.libraries != none.libraries) writer.Key("Libraries").String(p.libraries);
        if (p.copyLibraries != none.copyLibraries) writer.Key("CopyLibraries").Bool(p.copyLibraries);
        if (p.writeManifest != none.writeManifest) writer.Key("WriteManifest").Bool(p.writeManifest);
        if (p.requireTrees != none.requireTrees) writer.Key("RequireTrees").Bool(p.requireTrees);
        if (p.notices != none.notices) writer.Key("Notices").Bool(p.notices);
        if (p.pack != none.pack) writer.Key("Pack").String(p.pack);
        writer.EndObject();
    }
    writer.EndArray();
    writer.EndObject();
    return writer.Take();
}

ExportPresetsLoad LoadExportPresets(const std::filesystem::path& file, std::vector<ExportPreset>& out, std::string& error) {
    out.clear();
    error.clear();
    const std::string name = ExportPathToUtf8(file);
    std::error_code ec;
    const fs::file_status status = fs::status(file, ec);
    if (status.type() == fs::file_type::not_found) return ExportPresetsLoad::Missing;
    if (!fs::is_regular_file(status)) {
        error = name + " is not a file that can be read";
        return ExportPresetsLoad::Broken;
    }
    std::ifstream stream(file, std::ios::binary);
    if (!stream.is_open()) {
        error = name + " could not be opened";
        return ExportPresetsLoad::Broken;
    }
    const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    std::string why;
    if (!ParseExportPresets(text, out, why)) {
        error = name + ": " + why;
        return ExportPresetsLoad::Broken;
    }
    return ExportPresetsLoad::Loaded;
}

bool SaveExportPresets(const std::filesystem::path& file, const std::vector<ExportPreset>& presets, std::string& error) {
    error.clear();
    // Binary, so the file is the same bytes whatever machine saved it.
    AtomicFile out(file.string(), /*binary=*/true);
    if (out.IsOpen()) {
        out.Stream() << SerializeExportPresets(presets);
        if (out.Commit()) return true;
    }
    error = "could not write " + ExportPathToUtf8(file);
    return false;
}

ExportPreset DefaultExportPreset(const std::string& title, const std::string& startupScene,
                                 const std::filesystem::path& projectRoot) {
    ExportPreset preset;
    preset.name = "Release";
    preset.output = "dist/Release";
    preset.title = title;
    preset.startupScene = startupScene;
    preset.trees.assign(std::begin(kDefaultExportTrees), std::end(kDefaultExportTrees));
    std::error_code ec;
    const fs::path map = fs::path("assets") / "input" / "default.inputmap";
    if (fs::is_regular_file(projectRoot / map, ec)) preset.inputMap = map.generic_string();
    return preset;
}

} // namespace Supersonic
