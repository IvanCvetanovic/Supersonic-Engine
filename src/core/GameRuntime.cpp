#include "core/GameRuntime.hpp"
#include "core/FramePacer.hpp"
#include "core/Log.hpp"

#include "core/Json.hpp"
#include "core/UICanvas.hpp"
#include "platform/ExecutablePath.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

namespace Supersonic {

namespace GameRuntime {

GameManifest Parse(const std::string& text) {
    GameManifest manifest;

    Json::Value root;
    std::string error;
    if (!Json::Parse(text, root, error) || !root.IsObject()) {
        // A manifest that exists but cannot be read is a packaging bug, and
        // starting the editor instead would hide it behind a working-looking
        // window. Say so and carry on as the editor, which is the only thing
        // that can be done without a scene to load.
        SUPERSONIC_LOG_ERROR("GameRuntime") << "game.manifest is not readable JSON: " << error << std::endl;
        return manifest;
    }

    // The key is what marks a game, not the file's mere existence: a stray
    // game.manifest in a build tree should not turn the editor into a game.
    if (!root["Game"].AsBool(false)) return manifest;

    manifest.isGame = true;
    manifest.startupScene = root["StartupScene"].AsString(manifest.startupScene);
    manifest.title = root["Title"].AsString(manifest.title);
    manifest.inputMap = root["InputMap"].AsString(manifest.inputMap);

    // Absent, zero, or nonsense all mean "not stated" and leave the engine's
    // own default to answer. A refused size is LOGGED, because unlike an absent
    // one it is somebody's mistake and silence would leave them looking at a
    // window they did not ask for with nothing to explain it.
    const auto extent = [](const Json::Value& value, const char* name) -> uint32_t {
        const double asked = value.AsNumber(0.0);
        if (asked <= 0.0) return 0;

        const uint32_t rounded = static_cast<uint32_t>(asked);
        if (rounded < GameManifest::kMinimumExtent ||
            rounded > GameManifest::kMaximumExtent) {
            SUPERSONIC_LOG_ERROR("GameRuntime")
                << "game.manifest asks for a " << name << " of " << rounded
                << ", which is outside " << GameManifest::kMinimumExtent << ".."
                << GameManifest::kMaximumExtent << "; using the default instead."
                << std::endl;
            return 0;
        }
        return rounded;
    };

    manifest.width = extent(root["Width"], "width");
    manifest.height = extent(root["Height"], "height");

    // BOTH OR NEITHER. Half a size is not a size: a manifest naming only a
    // width would otherwise get that width against the default height, which is
    // an aspect ratio nobody chose.
    if (manifest.width == 0 || manifest.height == 0) {
        manifest.width = 0;
        manifest.height = 0;
    }

    manifest.fullscreen = root["Fullscreen"].AsBool(false);
    manifest.fontTable = root["Fonts"].AsString("");
    manifest.strings = root["Strings"].AsString("");
    if (const std::string way = root["UIDirection"].AsString(""); !way.empty()) {
        if (UICanvas::DirectionNamed(way)) manifest.uiDirection = way;
        else SUPERSONIC_LOG_ERROR("GameRuntime") << "game.manifest asks for a UIDirection of '" << way << "', which is not ltr, rtl or language; it is not set." << std::endl;
    }
    manifest.scriptPlugin = root["ScriptPlugin"].AsBool(false);
    // Absent, zero or nonsense is the default; the device clamps a number too large or too small when the renderer is built.
    const double palette = root["SkinPaletteMatrices"].AsNumber(0.0);
    if (palette >= 1.0) manifest.skinPaletteMatrices = palette >= 4294967295.0 ? 0xFFFFFFFFu : static_cast<uint32_t>(palette);

    return manifest;
}

bool WantsScriptPlugin(const GameManifest& manifest) { return !manifest.isGame || manifest.scriptPlugin; }

void WarnOfAPluginNotLoaded(const std::filesystem::path& plugin) {
    std::error_code ec;
    if (!std::filesystem::exists(plugin, ec)) return;
    const std::u8string utf8 = plugin.u8string();
    SUPERSONIC_LOG_WARN("GameRuntime") << std::string(utf8.begin(), utf8.end())
                                       << " is there and this game does not load it: a game loads the script plugin only when game.manifest has \"ScriptPlugin\": true."
                                       << std::endl;
}

std::string Serialize(const GameManifest& manifest) {
    std::ostringstream out;
    out << "{\n";
    out << "  \"Game\": " << (manifest.isGame ? "true" : "false") << ",\n";
    out << "  \"Title\": \"" << Json::Escape(manifest.title) << "\",\n";
    out << "  \"StartupScene\": \"" << Json::Escape(manifest.startupScene) << "\"";

    // Written only when the game asked for one, so a packaged game that never
    // stated a size produces the manifest it always did.
    if (manifest.width != 0 && manifest.height != 0) {
        out << ",\n  \"Width\": " << manifest.width
            << ",\n  \"Height\": " << manifest.height;
    }

    // The same: written only when asked for, so a windowed game's manifest is
    // byte for byte the one it always was.
    if (manifest.fullscreen) {
        out << ",\n  \"Fullscreen\": true";
    }

    // The same: written only when the game named a map, so a manifest from before S12 is byte for byte the same.
    if (!manifest.inputMap.empty()) {
        out << ",\n  \"InputMap\": \"" << Json::Escape(manifest.inputMap) << "\"";
    }
    // The same: only a game that ships a font table somewhere other than the convention says so.
    if (!manifest.fontTable.empty()) {
        out << ",\n  \"Fonts\": \"" << Json::Escape(manifest.fontTable) << "\"";
    }
    // The same: only a game whose string tables are somewhere other than the convention says so.
    if (!manifest.strings.empty()) {
        out << ",\n  \"Strings\": \"" << Json::Escape(manifest.strings) << "\"";
    }
    // The same: only a game that says which way its HUD reads (HU5).
    if (!manifest.uiDirection.empty()) {
        out << ",\n  \"UIDirection\": \"" << Json::Escape(manifest.uiDirection) << "\"";
    }
    // The same: only a game that loads the script plugin says so.
    if (manifest.scriptPlugin) {
        out << ",\n  \"ScriptPlugin\": true";
    }
    // The same: only a game that asked for another palette says so.
    if (manifest.skinPaletteMatrices != SkinPalette::kDefaultMatrices) {
        out << ",\n  \"SkinPaletteMatrices\": " << manifest.skinPaletteMatrices;
    }

    out << "\n}\n";
    return out.str();
}

void ResolveWindowSize(const GameManifest& manifest, uint32_t optionWidth,
                       uint32_t optionHeight, uint32_t& outWidth, uint32_t& outHeight) {
    outWidth = GameManifest::kDefaultWidth;
    outHeight = GameManifest::kDefaultHeight;

    if (manifest.width != 0 && manifest.height != 0) {
        outWidth = manifest.width;
        outHeight = manifest.height;
    }

    // LAST, so it wins. See the header.
    if (optionWidth != 0 && optionHeight != 0) {
        outWidth = optionWidth;
        outHeight = optionHeight;
    }
}

std::string ResolveFontTable(const GameManifest& manifest, const std::string& optionPath, const std::string& gameFolder,
                             const std::function<bool(const std::string&)>& exists) {
    if (!optionPath.empty()) return optionPath;
    if (!manifest.fontTable.empty()) {
        if (!gameFolder.empty()) {
            const std::string beside = (std::filesystem::path(gameFolder) / manifest.fontTable).generic_string();
            if (exists && exists(beside)) return beside;
        }
        return manifest.fontTable;
    }
    const std::string convention = "assets/fonts/fonts.json";
    if (exists && exists(convention)) return convention;
    return std::string();
}

std::string ResolveUIDirection(const GameManifest& manifest, const std::string& option) { return option.empty() ? manifest.uiDirection : option; }

std::string ResolveStringsFolder(const GameManifest& manifest, const std::string& gameFolder, const std::function<bool(const std::string&)>& exists,
                                 const std::function<bool(const std::string&)>& isEngineTable) {
    if (!manifest.strings.empty()) {
        if (!gameFolder.empty()) {
            const std::string beside = (std::filesystem::path(gameFolder) / manifest.strings).generic_string();
            if (exists && exists(beside)) return beside;
        }
        return manifest.strings;
    }
    // A game may keep tables of its own in a format of its own under the same name, so the convention is taken only when the English one is ours.
    const std::string english = std::string(kConventionalStringsFolder) + "/en.json";
    if (exists && exists(english) && isEngineTable && isEngineTable(english)) return kConventionalStringsFolder;
    return std::string();
}

uint32_t ResolveVulkanMinor(const GameManifest& manifest) {
    return manifest.minimumVulkanMinor > 2u ? 2u : manifest.minimumVulkanMinor;
}

uint32_t InstanceVulkanMinor(uint32_t loaderMajor, uint32_t loaderMinor) {
    return loaderMajor == 1u && loaderMinor == 0u ? 0u : 2u;
}

uint32_t ResolveShadowMapResolution(const GameManifest& manifest) {
    const uint32_t asked = manifest.shadowMapResolution;
    if (asked == 0u) return 0u;
    return asked < 16u ? 16u : asked > 4096u ? 4096u : asked;
}

ShadowMapSizes ResolveShadowMapSizes(const GameManifest& manifest, uint32_t flagSun, uint32_t flagLamps) {
    return flagSun != 0 ? ShadowSettings::Resolve(flagSun, flagLamps) : ResolveShadowMapSizes(manifest);
}

ShadowCasterBudget ResolveShadowCasterBudget(const GameManifest& manifest, const ShadowCasterBudget* flag) {
    return ShadowSettings::ClampBudget(flag != nullptr ? *flag : manifest.shadowCasterBudget);
}

ShadowMapSizes ResolveShadowMapSizes(const GameManifest& manifest) {
    return ShadowSettings::Resolve(manifest.shadowMapResolution, manifest.lampShadowMapResolution);
}

uint32_t ResolveSceneSamples(const GameManifest& manifest) {
    const uint32_t asked = manifest.sceneSamples;
    if (asked == 0u || asked >= 4u) return 4u;
    return asked == 3u ? 2u : asked;
}

uint32_t AllocatorVulkanMinor(uint32_t deviceMinor, uint32_t instanceMinor) {
    const uint32_t both = deviceMinor < instanceMinor ? deviceMinor : instanceMinor;
    return both > 2u ? 2u : both;
}

bool ResolveFullscreen(const GameManifest& manifest, bool optionFullscreen, bool optionWindowed) {
    if (optionWindowed) return false;
    if (optionFullscreen) return true;
    return manifest.fullscreen;
}

StartWindow ResolveStartWindow(const GameManifest& manifest, const LaunchOptions& options) {
    StartWindow start;
    start.fullscreen =
        ResolveFullscreen(manifest, options.fullscreen, options.windowed || options.hidden);
    if (!start.fullscreen && !options.hidden && options.windowWidth == 0 &&
        manifest.fitWindowToMonitor > 0.0f) {
        start.fitFraction = manifest.fitWindowToMonitor;
    }
    return start;
}

StartLimit ResolveStartLimit(const GameManifest& manifest, const LaunchOptions& options) {
    StartLimit start;
    if (options.maxFpsGiven) {
        start.hz = options.maxFps;
    } else if (manifest.frameRateLimit != 0) {
        if (!FramePacer::IsValidLimit(manifest.frameRateLimit)) {
            start.note = StartLimit::Note::ManifestOutOfRange;
        } else if (!GameLimitIsHonoured(options)) {
            start.note = StartLimit::Note::IgnoredUnderFixedStep;
        } else {
            start.hz = manifest.frameRateLimit;
        }
    }
    return start;
}

bool GameLimitIsHonoured(const LaunchOptions& options) {
    return options.fixedDelta <= 0.0f;
}

GameManifest Load() {
    const std::filesystem::path directory = ExecutableDirectory();
    if (directory.empty()) return {};

    const std::filesystem::path path = directory / kManifestFilename;

    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return {};

    std::ifstream file(path);
    if (!file.is_open()) return {};

    std::stringstream ss;
    ss << file.rdbuf();

    GameManifest manifest = Parse(ss.str());
    if (manifest.isGame) {
        SUPERSONIC_LOG_INFO("GameRuntime") << "Running as a packaged game: " << manifest.title
                  << " (" << manifest.startupScene << ")." << std::endl;
    }
    return manifest;
}

} // namespace GameRuntime

} // namespace Supersonic
