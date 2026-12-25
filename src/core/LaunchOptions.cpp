#include <cerrno>
#include <cstdlib>
#include "core/GameRuntime.hpp"
#include "core/FramePacer.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"

#include "core/InputRecording.hpp"
#include "core/ShadowSettings.hpp"
#include "core/UICanvas.hpp"
#include "core/Log.hpp"

#include "platform/ExecutablePath.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

namespace Supersonic {

bool LaunchOptions::CapturesFrame(long long renderedFrames) const {
    return screenshotEvery > 0 && !screenshotPath.empty() && renderedFrames > 0 &&
           renderedFrames % screenshotEvery == 0;
}

std::string LaunchOptions::ScreenshotPathForFrame(long long renderedFrames) const {
    return StampFrame(screenshotPath, renderedFrames);
}

bool LaunchOptions::CapturesUiFrame(long long renderedFrames) const {
    return screenshotEvery > 0 && !screenshotUiPath.empty() && renderedFrames > 0 &&
           renderedFrames % screenshotEvery == 0;
}

std::string LaunchOptions::UiScreenshotPathForFrame(long long renderedFrames) const {
    return StampFrame(screenshotUiPath, renderedFrames);
}

bool LaunchOptions::ReadsBackSwapchain(long long frame) const {
    if (screenshotUiPath.empty() || frame <= 0) return false;
    return CapturesUiFrame(frame) || (maxFrames > 0 && frame == maxFrames);
}

bool LaunchOptions::CanSwitchPresentAt(long long frame) const {
    return presentSwitchGiven && maxFrames > 0 && frame >= maxFrames / 3 && frame < maxFrames && frame != maxFrames / 2 &&
           !CapturesFrame(frame) && !CapturesUiFrame(frame);
}

long long LaunchOptions::PresentSwitchFrame() const {
    if (!presentSwitchGiven || maxFrames <= 0) return 0;
    // Bounded: a capture cadence of 2 or more leaves one frame in any two free of it, and the half-way frame removes one more, so
    // the first free frame is within a few of a third of the run if there is one at all. A cadence of 1 leaves none, and would
    // otherwise be a scan of the whole run - for a run of a billion frames, a parse that takes as many steps.
    const long long last = std::min(maxFrames - 1, maxFrames / 3 + 8);
    for (long long frame = maxFrames / 3; frame <= last; ++frame) {
        if (CanSwitchPresentAt(frame)) return frame;
    }
    return 0;
}

long long LaunchOptions::CapturesOwed() const {
    if (maxFrames <= 0) return 0;
    // Stamped frames are the multiples of N from N to maxFrames, which is
    // CapturesFrame's rule; test_launchoptions counts it both ways.
    const long long stamped = screenshotEvery > 0 ? maxFrames / screenshotEvery : 0;
    long long owed = 0;
    if (!screenshotPath.empty()) owed += stamped + 1;
    if (!screenshotUiPath.empty()) owed += stamped + 1;
    return owed;
}

std::string LaunchOptions::MissingCaptures(long long written) const {
    const long long owed = CapturesOwed();
    if (written >= owed) return {};
    return std::to_string(owed - written) + " of the " + std::to_string(owed) +
           " capture(s) this run was asked for were not written; the log says why";
}

std::string LaunchOptions::ReplayFailure(bool diverged, bool stalled) {
    // A replay that did not reproduce fails the run for the same reason a validation error does: the process
    // finished, and what it was asked to check did not hold.
    if (diverged) return "The replay did not reproduce";
    // A replay that stopped advancing is not a replay that reproduced: the game was paused from per-frame code
    // (a layer's OnUpdate; a tick cannot pause) and a hidden run has no device to resume it.
    if (stalled) {
        return "The replay stopped advancing - the game was paused, or its time scale set to 0, by per-frame code "
               "and nothing resumed it - so most of it was never run";
    }
    return {};
}

int LaunchOptions::UsageErrorExit(int argc, const char* const* argv) {
    // A failed parse hands back the options built so far, and stops at the first option it refuses: `--bogus --headless` never reads the second
    // word, so the options cannot say whether the flag was there. The arguments are read again, for the one spelling.
    for (int i = 1; i < argc; ++i) {
        if (argv != nullptr && argv[i] != nullptr && std::strcmp(argv[i], "--headless") == 0) return 2;
    }
    return 1;
}

std::string LaunchOptions::AppRefusal(const LaunchOptions& options) {
    if (options.headless) {
        return "--headless needs a SimulationHost: this program constructs a SupersonicApp; SupersonicEngine and SupersonicHeadless "
               "route it, a game's main calls RunHeadless";
    }
    return {};
}

std::string LaunchOptions::StampFrame(const std::string& pathText, long long frame) {
    // std::filesystem for the split rather than the last '.', which would take
    // "captures.v2/run" apart at the directory. replace_filename keeps the
    // separator the caller typed, so the log names the file as it was asked for.
    std::filesystem::path path(pathText);
    const std::string stamped = path.stem().string() + "_f" + std::to_string(frame) +
                                path.extension().string();
    path.replace_filename(stamped);
    return path.string();
}

const char* LaunchOptions::Usage() {
    return "Usage: SupersonicEngine [options]\n"
           "  --frames <n>    render exactly n frames, then exit (0 = until closed)\n"
           "  --scene <path>  load this scene instead of the manifest's startup scene\n"
           "  --screenshot <path>  write a PNG of the last frame and exit\n"
           "  --screenshot-ui <path>  the same, of the window as shown: read back\n"
           "                    after the UI is drawn, so HUD text and panels are in it\n"
           "  --screenshot-every <n>  with either, also write every nth frame\n"
           "                    as <path-stem>_f<frame><ext>; pair it with\n"
           "                    --fixed-step, or the frames are wall-clock apart\n"
           "  --fixed-step [s]  simulate at a constant delta (default 1/60) so a\n"
           "                    run reproduces exactly; without it the simulation\n"
                    "                    follows the real clock\n"
           "  --record <path>   write every tick's input, and a state hash every\n"
           "                    second, so the run can be replayed elsewhere\n"
           "  --record-limit <ticks>  stop recording at that many ticks and let the run go\n"
           "                    on; needs --record\n"
           "  --replay <path>   run a recorded session's input back and check it\n"
           "                    against the hashes it stored; exits non-zero on\n"
           "                    the first tick that disagrees\n"
           "  --state-dump <path>  write what the state hash is made of, entity by entity and field by\n"
           "                    field, with the hashes of the recent ticks: at a replay's first\n"
           "                    divergence, or (with --state-dump-tick) at one tick of any run. Two\n"
           "                    machines' files compare line by line\n"
           "  --state-dump-tick <n>  write it when the run stands at tick n\n"
           "  --window <WxH>  open at this size instead of the manifest's, e.g.\n"
           "                  --window 1920x1080. This is the render resolution\n"
           "                  for a game: the offscreen target follows the window\n"
           "  --shadow-maps <sun>[,<lamps>]  the shadow maps' sizes in texels a side, 16 to 4096,\n"
           "                  instead of the manifest's: the sun's, then the point and spot lamps'\n"
           "                  (one number is every map's)\n"
           "  --shadow-casters <points>[,<spots>]  how many point lamps and spot lamps may cast a\n"
           "                  shadow, 0 to 2 and 0 to 4, instead of the manifest's (one number is both)\n"
           "  --fullscreen    open covering the monitor, at its current mode\n"
           "  --windowed      open in a window, even if the manifest says fullscreen\n"
           "  --hidden        never show the window or take focus, and read no live\n"
           "                  mouse or pad; captures run as usual. Pair it with --frames\n"
           "  --no-audio      make no sound: the audio engine runs with no device, so a capture\n"
           "                  on a desk in use is silent and every voice call still works\n"
           "  --vulkan-1-0    ask Vulkan for 1.0 only, as a system that speaks nothing\n"
           "                  newer would (for testing that path)\n"
           "  --compact-scene draw with the compact scene set of a GPU that allows few\n"
           "                  storage buffers (for testing it: no lit surface, no sky)\n"
           "  --gpu-timers    time every pass on the GPU with timestamp queries and print a\n"
           "                  [Gpu] block (a --frames run), and show it in the perf readout\n"
           "  --audio-stats   print what the audio engine did (output device, voices, levels,\n"
           "                  mix time, underruns) as an [Audio] block at the end of a --frames run\n"
           "  --report-resources  print what is resident (textures, meshes, HUD pictures, clips)\n"
           "                  and in what memory, as a [Resources] block at each change of the\n"
           "                  loaded world and at the end of a --frames run\n"
           "  --debug-labels  name every pass, image and buffer for RenderDoc, Nsight and AGI\n"
           "                  (asks the instance for VK_EXT_debug_utils if the loader offers it)\n"
           "  --debug-draw <list>  draw the physics world and the AI agents: a comma list of colliders,\n"
           "                  joints, contacts, hitboxes and ai, or all (a --frames run also prints a [DebugDraw] block)\n"
           "  --present <p>[,<q>]  start with a present mode: auto (the default: Mailbox where the\n"
           "                  surface offers it, else FIFO), vsync, adaptive or uncapped; with a\n"
           "                  second word, switch to it once mid-run (needs --frames of 6 or more\n"
           "                  and a frame that owes no capture: not --screenshot-every 1)\n"
           "  --max-fps <n>   limit the frame rate to n, 15 to 1000 (0 = none); it is the one\n"
           "                  limit that holds under --fixed-step\n"
           "  --cursor-mode <m>  start by asking for the pointer to be normal, hidden, locked or\n"
           "                  confined (visible, fenced in the window); a request, not a pin: it holds\n"
           "                  while the window is focused and a game or script has not asked for another\n"
           "  --fonts <path>  load this table of UI font faces ({\"Fonts\": {name: [files]}}, files\n"
           "                  relative to the table) for this run, over the game manifest's Fonts key and\n"
           "                  assets/fonts/fonts.json (a headless run has nothing to draw and ignores it)\n"
           "  --language <tag|pseudo>  show the game's string tables in this language (de, pt-BR), or\n"
           "                  pseudo-localised English, over the system's and the saved choice; a headless\n"
           "                  run draws nothing and ignores it\n"
           "  --ui-direction <ltr|rtl|language>  which way the HUD reads, over game.manifest's UIDirection;\n"
           "                  rtl mirrors it, language follows the string tables' language\n"
           "  --check-strings <folder>  check the string tables of that folder against the scenes and\n"
           "                  prefabs under assets/, print what is wrong, then exit 0, 1 or 2 (unreadable)\n"
           "  --log-level <spec>  take only log lines at this level or above: trace, info, warn or\n"
           "                  error, or Category=level, comma separated (default everything);\n"
           "                  SUPERSONIC_LOG_LEVEL is the same without the flag\n"
           "  --fail-on-ensure  exit non-zero when a SUPERSONIC_ENSURE failed during the run\n"
           "  --user-data <dir>  keep the player's files (settings, controls, saves) under this folder\n"
           "                  instead of the platform's (%APPDATA%, Application Support, XDG_DATA_HOME),\n"
           "                  with the game's own folder name still added; SUPERSONIC_USER_DATA is the\n"
           "                  same without the flag. A relative folder is made absolute where it is typed\n"
           "  --headless      run with no window, no device and no audio, in virtual time: --frames <n>\n"
           "                  frames of --scene, or the ticks of a --replay, then one [Headless] line\n"
           "                  (scene, step, frames, ticks, hash, result). Exits 0 (it ran, and a replay\n"
           "                  reproduced), 1 (a replay diverged, stalled or ended short) or 2 (it could\n"
           "                  not run; also a refused command line that names --headless). Implies\n"
           "                  --fixed-step 1/60; needs --frames or --replay; --record needs --frames;\n"
           "                  --window WxH is the virtual view. Refused beside --hidden, --fullscreen,\n"
           "                  --windowed, --screenshot, --screenshot-ui, --screenshot-every, --vulkan-1-0,\n"
           "                  --compact-scene, --shadow-maps, --shadow-casters, --gpu-timers, --audio-stats, --report-resources,\n"
           "                  --debug-labels,\n"
           "                  --debug-draw, --present, --max-fps and --cursor-mode; --import-assets is not refused: the import runs\n"
           "                  and the program exits. SupersonicHeadless links no Vulkan loader;\n"
           "                  SupersonicEngine --headless needs one to start\n"
           "  --import-assets give every asset under assets/ a stable identity,\n"
           "                  writing a .meta beside each, then exit\n"
           "  --help          print this message\n";
}

LaunchOptions LaunchOptions::Parse(int argc, const char* const* argv) {
    LaunchOptions options;

    auto fail = [&options](std::string message) {
        options.ok = false;
        options.error = std::move(message);
        return options;
    };

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i] ? argv[i] : "";

        // A flag that takes a value must actually have been given one. Reading
        // argv[i + 1] without this check walks off the end of the array when
        // the flag is last, which is the single most common way a hand-rolled
        // argument parser turns a typo into a crash.
        auto value = [&](std::string& out) {
            if (i + 1 >= argc) return false;
            out = argv[i + 1] ? argv[i + 1] : "";
            ++i;
            return true;
        };

        if (arg == "--help" || arg == "-h") {
            options.helpRequested = true;
            return options;
        } else if (arg == "--frames") {
            std::string raw;
            if (!value(raw)) return fail("--frames needs a count");

            // std::stoi throws on garbage and silently accepts a trailing
            // suffix; both are worse than saying what was wrong.
            char* end = nullptr;
            const long parsed = std::strtol(raw.c_str(), &end, 10);
            if (end == raw.c_str() || (end && *end != '\0')) {
                return fail("--frames wants a whole number, got '" + raw + "'");
            }
            if (parsed < 0) return fail("--frames cannot be negative");
            if (parsed > 1000000) return fail("--frames is implausibly large: " + raw);
            options.maxFrames = static_cast<int>(parsed);
        } else if (arg == "--window") {
            std::string raw;
            if (!value(raw)) return fail("--window needs a size, e.g. 1920x1080");

            // Split on the FIRST separator and require the rest to parse whole,
            // so "1920x1080x" and "1920 x 1080" are refused rather than
            // silently read as 1920x1080. A size that was almost right is the
            // one worth complaining about.
            const std::size_t split = raw.find_first_of("xX");
            if (split == std::string::npos || split == 0 || split + 1 >= raw.size()) {
                return fail("--window wants <width>x<height>, got '" + raw + "'");
            }

            const auto extent = [](const std::string& text, uint32_t& out) {
                if (text.empty()) return false;
                for (const char c : text) {
                    if (c < '0' || c > '9') return false;
                }
                errno = 0;
                const unsigned long parsed = std::strtoul(text.c_str(), nullptr, 10);
                if (errno != 0 || parsed > GameManifest::kMaximumExtent) return false;
                out = static_cast<uint32_t>(parsed);
                return true;
            };

            uint32_t width = 0;
            uint32_t height = 0;
            if (!extent(raw.substr(0, split), width) ||
                !extent(raw.substr(split + 1), height)) {
                return fail("--window wants <width>x<height>, got '" + raw + "'");
            }
            if (width < GameManifest::kMinimumExtent ||
                height < GameManifest::kMinimumExtent) {
                return fail("--window is too small to be usable: '" + raw + "'");
            }

            options.windowWidth = width;
            options.windowHeight = height;
        } else if (arg == "--shadow-maps") {
            std::string raw;
            if (!value(raw)) return fail("--shadow-maps needs a size, e.g. 2048 or 2048,1024");

            // Whole numbers, one or two, and nothing else: a size that was almost right is the one worth complaining about.
            const auto side = [](const std::string& text, uint32_t& out) {
                if (text.empty() || text.size() > 5) return false;
                for (const char c : text) {
                    if (c < '0' || c > '9') return false;
                }
                out = static_cast<uint32_t>(std::strtoul(text.c_str(), nullptr, 10));
                return true;
            };
            const std::size_t comma = raw.find(',');
            uint32_t sun = 0;
            uint32_t lamps = 0;
            if (!side(raw.substr(0, comma), sun) || (comma != std::string::npos && !side(raw.substr(comma + 1), lamps))) {
                return fail("--shadow-maps wants <sun>[,<lamps>] in texels, got '" + raw + "'");
            }
            const auto usable = [](uint32_t texels) { return texels >= ShadowSettings::kMinMapSize && texels <= ShadowSettings::kMaxMapSize; };
            if (!usable(sun) || (comma != std::string::npos && !usable(lamps))) {
                return fail("--shadow-maps takes sizes from " + std::to_string(ShadowSettings::kMinMapSize) + " to " + std::to_string(ShadowSettings::kMaxMapSize) + " texels, got '" + raw + "'");
            }
            options.shadowMapSun = sun;
            options.shadowMapLamps = lamps;
        } else if (arg == "--shadow-casters") {
            std::string raw;
            if (!value(raw)) return fail("--shadow-casters needs a number of lamps, e.g. 1 or 2,0");

            // One digit from 0 to the capacity, or two around one comma, and nothing else.
            const auto lamps = [](const std::string& text, uint32_t capacity, uint32_t& out) {
                if (text.size() != 1 || text[0] < '0' || text[0] > static_cast<char>('0' + capacity)) return false;
                out = static_cast<uint32_t>(text[0] - '0');
                return true;
            };
            const std::size_t comma = raw.find(',');
            const std::string points = raw.substr(0, comma);
            ShadowCasterBudget budget;
            if (!lamps(points, ShadowSettings::kPointCasters, budget.point) ||
                !lamps(comma == std::string::npos ? points : raw.substr(comma + 1), ShadowSettings::kSpotCasters, budget.spot)) {
                return fail("--shadow-casters wants <points>[,<spots>], 0 to " + std::to_string(ShadowSettings::kPointCasters) + " point lamps and 0 to " +
                            std::to_string(ShadowSettings::kSpotCasters) + " spot lamps, got '" + raw + "'");
            }
            options.shadowCasters = budget;
        } else if (arg == "--fullscreen") {
            options.fullscreen = true;
        } else if (arg == "--windowed") {
            options.windowed = true;
        } else if (arg == "--hidden") {
            options.hidden = true;
        } else if (arg == "--no-audio") {
            options.noAudio = true;
        } else if (arg == "--headless") {
            options.headless = true;
        } else if (arg == "--vulkan-1-0") {
            options.vulkanOneZero = true;
        } else if (arg == "--compact-scene") {
            options.compactScene = true;
        } else if (arg == "--gpu-timers") {
            options.gpuTimers = true;
        } else if (arg == "--audio-stats") {
            options.audioStats = true;
        } else if (arg == "--report-resources") {
            options.reportResources = true;
        } else if (arg == "--debug-labels") {
            options.debugLabels = true;
        } else if (arg == "--debug-draw") {
            std::string raw;
            if (!value(raw)) return fail("--debug-draw needs a list: colliders, joints, contacts, hitboxes and ai, comma separated, or all");

            // Each word is one of the six, exactly as the usage spells it. An empty word (a doubled or trailing comma, or no
            // value at all) is a typo, and a view that quietly drew less than was asked is the failure this is here to refuse.
            std::size_t start = 0;
            while (true) {
                const std::size_t comma = raw.find(',', start);
                const std::string word = raw.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
                if (word == "colliders") {
                    options.debugDrawColliders = true;
                } else if (word == "joints") {
                    options.debugDrawJoints = true;
                } else if (word == "contacts") {
                    options.debugDrawContacts = true;
                } else if (word == "hitboxes") {
                    options.debugDrawHitboxes = true;
                } else if (word == "ai") {
                    options.debugDrawAi = true;
                } else if (word == "all") {
                    options.debugDrawColliders = options.debugDrawJoints = options.debugDrawContacts = options.debugDrawHitboxes = options.debugDrawAi = true;
                } else {
                    return fail("--debug-draw wants colliders, joints, contacts, hitboxes and ai, comma separated, or all; got '" +
                                (word.empty() ? raw : word) + "'");
                }
                if (comma == std::string::npos) break;
                start = comma + 1;
            }
        } else if (arg == "--present") {
            std::string raw;
            if (!value(raw)) return fail("--present needs a mode: auto, vsync, adaptive or uncapped (or two, a,b, to switch once)");

            // One word, or two with a comma. The words are exactly the usage's: a mode that almost parsed ("Vsync", "mailbox")
            // is refused by name, since a run that quietly used Auto would be a measurement of the wrong thing.
            const std::size_t comma = raw.find(',');
            const std::string first = raw.substr(0, comma);
            const std::string second = comma == std::string::npos ? std::string() : raw.substr(comma + 1);
            PresentPreference parsedFirst = PresentPreference::Auto;
            if (!ParsePresentPreference(first, parsedFirst)) {
                return fail("--present wants auto, vsync, adaptive or uncapped (or a,b to switch once), got '" + raw + "'");
            }
            options.presentGiven = true;
            options.present = parsedFirst;
            options.presentSwitchGiven = false;
            if (comma != std::string::npos) {
                PresentPreference parsedSecond = PresentPreference::Auto;
                if (!ParsePresentPreference(second, parsedSecond)) {
                    return fail("--present wants auto, vsync, adaptive or uncapped (or a,b to switch once), got '" + raw + "'");
                }
                options.presentSwitchGiven = true;
                options.presentSwitchTo = parsedSecond;
            }
        } else if (arg == "--max-fps") {
            std::string raw;
            if (!value(raw)) return fail("--max-fps needs a rate: 0 for none, or 15 to 1000");

            // Whole digits only, so "60fps" and "1.5" are refused rather than read as 60 and 1; and the range is the pacer's,
            // named, so the refusal says what would have been accepted.
            const std::string range = "0 for none, or " + std::to_string(kMinFrameLimit) + " to " + std::to_string(kMaxFrameLimit);
            bool digits = !raw.empty() && raw.size() <= 9;
            for (const char c : raw) digits = digits && c >= '0' && c <= '9';
            if (!digits) return fail("--max-fps wants a whole number, " + range + "; got '" + raw + "'");
            const unsigned long parsed = std::strtoul(raw.c_str(), nullptr, 10);
            if (!FramePacer::IsValidLimit(static_cast<uint32_t>(parsed))) {
                return fail("--max-fps wants " + range + "; got '" + raw + "'");
            }
            options.maxFpsGiven = true;
            options.maxFps = static_cast<uint32_t>(parsed);
        } else if (arg == "--cursor-mode") {
            std::string raw;
            if (!value(raw)) return fail("--cursor-mode needs a mode: normal, hidden, locked or confined");

            // The usage's own words, in lower case: "Confined" and "free" are refused by name rather than read as something.
            if (raw == "normal") {
                options.cursorMode = CursorMode::Normal;
            } else if (raw == "hidden") {
                options.cursorMode = CursorMode::Hidden;
            } else if (raw == "locked") {
                options.cursorMode = CursorMode::Locked;
            } else if (raw == "confined") {
                options.cursorMode = CursorMode::Confined;
            } else {
                return fail("--cursor-mode wants normal, hidden, locked or confined, got '" + raw + "'");
            }
            options.cursorModeGiven = true;
        } else if (arg == "--import-assets") {
            options.importAssets = true;
        } else if (arg == "--screenshot") {
            if (!value(options.screenshotPath)) return fail("--screenshot needs a path");
            if (options.screenshotPath.empty()) return fail("--screenshot needs a path");
        } else if (arg == "--fonts") {
            if (!value(options.fontTable)) return fail("--fonts needs a path");
            if (options.fontTable.empty()) return fail("--fonts needs a path");
        } else if (arg == "--language") {
            const auto tagged = [](const std::string& tag) {
                return !tag.empty() && std::all_of(tag.begin(), tag.end(), [](char c) {
                           return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
                       });
            };
            if (!value(options.language) || !tagged(options.language)) return fail("--language needs a tag such as de or pt-BR, or pseudo");
        } else if (arg == "--ui-direction") {
            if (!value(options.uiDirection) || !UICanvas::DirectionNamed(options.uiDirection)) return fail("--ui-direction needs ltr, rtl or language");
        } else if (arg == "--check-strings") {
            if (!value(options.checkStrings) || options.checkStrings.empty()) return fail("--check-strings needs a folder");
        } else if (arg == "--log-level") {
            if (!value(options.logLevel) || options.logLevel.empty()) return fail("--log-level needs a spec, e.g. warn or info,Vulkan=trace");
            Log::LevelSpec spec;
            std::string problem;
            if (!Log::ParseLevelSpec(options.logLevel, spec, problem)) return fail("--log-level: " + problem);
        } else if (arg == "--fail-on-ensure") {
            options.failOnEnsure = true;
        } else if (arg == "--user-data") {
            std::string raw;
            if (!value(raw) || raw.empty()) return fail("--user-data needs a folder");
            // Absolute NOW, against the working directory the command was typed in: a packaged game moves its working directory to its own folder at startup, and a
            // relative root read after that would be a folder nobody named.
            std::error_code absoluteError;
            const std::filesystem::path absolute = std::filesystem::absolute(std::filesystem::path(raw), absoluteError);
            if (absoluteError) return fail("--user-data could not make '" + raw + "' absolute: " + absoluteError.message());
            options.userDataRoot = absolute.string();
        } else if (arg == "--screenshot-ui") {
            if (!value(options.screenshotUiPath)) return fail("--screenshot-ui needs a path");
            if (options.screenshotUiPath.empty()) return fail("--screenshot-ui needs a path");
        } else if (arg == "--screenshot-every") {
            std::string raw;
            if (!value(raw)) return fail("--screenshot-every needs a frame count");

            // Whole, as --frames is, so "30f" is not quietly read as 30.
            char* end = nullptr;
            const long parsed = std::strtol(raw.c_str(), &end, 10);
            if (end == raw.c_str() || (end && *end != '\0')) {
                return fail("--screenshot-every wants a whole number, got '" + raw + "'");
            }
            // Refused rather than read as "never": zero is what a script
            // computing N from a run length produces by accident, and a flag
            // that then wrote nothing would look like a broken capture.
            if (parsed < 1) {
                return fail("--screenshot-every wants a count of at least 1, got '" + raw + "'");
            }
            if (parsed > 1000000) return fail("--screenshot-every is implausibly large: " + raw);
            options.screenshotEvery = static_cast<int>(parsed);
        } else if (arg == "--fixed-step") {
            // The seconds are optional, so the common case is just the flag.
            // Peeked rather than consumed: the next argument may be another
            // option, and swallowing it would turn "--fixed-step --frames 60"
            // into a parse error about a step of "--frames".
            options.fixedDelta = 1.0f / 60.0f;
            if (i + 1 < argc) {
                const std::string next = argv[i + 1];
                if (!next.empty() && next[0] != '-') {
                    ++i;
                    char* end = nullptr;
                    const double parsed = std::strtod(next.c_str(), &end);
                    if (end == next.c_str() || (end && *end != '\0')) {
                        return fail("--fixed-step wants seconds, got '" + next + "'");
                    }
                    if (!(parsed > 0.0) || parsed > 1.0) {
                        return fail("--fixed-step wants a step in (0, 1] seconds, got '" +
                                    next + "'");
                    }
                    options.fixedDelta = static_cast<float>(parsed);
                }
            }
        } else if (arg == "--scene") {
            if (!value(options.scenePath)) return fail("--scene needs a path");
            if (options.scenePath.empty()) return fail("--scene needs a path");
        } else if (arg == "--record") {
            if (!value(options.recordPath)) return fail("--record needs a path");
            if (options.recordPath.empty()) return fail("--record needs a path");
        } else if (arg == "--record-limit") {
            std::string next;
            if (!value(next)) return fail("--record-limit needs a number of ticks");
            uint64_t ticks = 0;
            const auto [end, error] = std::from_chars(next.data(), next.data() + next.size(), ticks);
            if (next.empty() || error != std::errc{} || end != next.data() + next.size() || ticks == 0 || ticks > InputRecording::kMaxTicks) {
                return fail("--record-limit wants a number of ticks from 1 to " + std::to_string(InputRecording::kMaxTicks) + ", got '" + next + "'");
            }
            options.recordLimit = ticks;
        } else if (arg == "--replay") {
            if (!value(options.replayPath)) return fail("--replay needs a path");
            if (options.replayPath.empty()) return fail("--replay needs a path");
        } else if (arg == "--state-dump") {
            if (!value(options.stateDumpPath)) return fail("--state-dump needs a path");
            if (options.stateDumpPath.empty()) return fail("--state-dump needs a path");
        } else if (arg == "--state-dump-tick") {
            std::string next;
            if (!value(next)) return fail("--state-dump-tick needs a tick number");
            uint64_t tick = 0;
            const auto [end, error] = std::from_chars(next.data(), next.data() + next.size(), tick);
            if (next.empty() || error != std::errc{} || end != next.data() + next.size()) {
                return fail("--state-dump-tick wants a tick number, got '" + next + "'");
            }
            options.stateDumpTick = tick;
        } else {
            return fail("unrecognised option '" + arg + "'");
        }
    }

    // Checked after the loop rather than when the second flag arrives, so the
    // message does not depend on which order they were typed in.
    //
    // Refused rather than resolved. A run being fed its input while writing
    // that input down produces a file that agrees with itself by construction
    // - a verification that passes without verifying, which is worse than
    // either flag failing outright.
    if (!options.recordPath.empty() && !options.replayPath.empty()) {
        return fail("--record and --replay cannot both be given: a run cannot "
                    "record the input it is being fed");
    }

    if (options.recordLimit != 0 && options.recordPath.empty()) {
        return fail("--record-limit needs --record <path>: there is no recording to limit");
    }

    // Refused where the file asked for would never be written (card HS17).
    if (options.stateDumpTick && options.stateDumpPath.empty()) {
        return fail("--state-dump-tick needs --state-dump <path>: there is no file to write that tick into");
    }
    if (!options.stateDumpPath.empty() && !options.stateDumpTick && options.replayPath.empty()) {
        return fail("--state-dump needs --replay (it is written at the first divergence) or --state-dump-tick <n> (at that tick)");
    }

    // Refused for the reason above: whichever one won, the other was typed by
    // somebody who expected it to do something.
    if (options.fullscreen && options.windowed) {
        return fail("--fullscreen and --windowed cannot both be given");
    }

    // Refused rather than one winning, for the same reason. A hidden window
    // that went fullscreen would still switch the monitor it is not shown on.
    if (options.hidden && options.fullscreen) {
        return fail("--hidden and --fullscreen cannot both be given: a hidden "
                    "window never covers a monitor");
    }

    // --headless (HU17, C6) has no window, no device and no audio, so every flag that asks for one of them, or for a picture, or for the present path
    // is refused by name, and the message names BOTH flags whichever was typed first: a refusal that named one of them would send the reader to the
    // wrong half of the command line. Here, after the loop, as every other pair is, and BEFORE the checks that talk about --present and
    // --screenshot-every on their own, so that `--headless --present a,b` is told about --headless and not about a frame count.
    if (options.headless) {
        struct Refused {
            bool given;
            const char* flag;
            const char* why;
        };
        const Refused refused[] = {
            {options.hidden, "--hidden", "there is no window to hide"},
            {options.fullscreen, "--fullscreen", "there is no window to cover a monitor with"},
            {options.windowed, "--windowed", "there is no window to open"},
            {!options.screenshotPath.empty(), "--screenshot", "nothing is drawn, so there is no picture to read back"},
            {!options.screenshotUiPath.empty(), "--screenshot-ui", "nothing is drawn, so there is no picture to read back"},
            {options.screenshotEvery > 0, "--screenshot-every", "nothing is drawn, so there is no picture to read back"},
            {options.vulkanOneZero, "--vulkan-1-0", "there is no Vulkan instance to ask for 1.0"},
            {options.compactScene, "--compact-scene", "there is no scene set to build"},
            {options.shadowMapSun != 0, "--shadow-maps", "there are no shadow maps to size"},
            {options.shadowCasters.has_value(), "--shadow-casters", "no lamp casts a shadow where nothing is drawn"},
            {options.gpuTimers, "--gpu-timers", "there is no GPU to time"},
            {options.audioStats, "--audio-stats", "there is no audio to report on"},
            {options.reportResources, "--report-resources", "a headless run holds nothing resident to report on"},
            {options.debugLabels, "--debug-labels", "there is no pass to name for a capture tool"},
            {options.debugDrawColliders || options.debugDrawJoints || options.debugDrawContacts || options.debugDrawHitboxes || options.debugDrawAi, "--debug-draw", "nothing is drawn"},
            {options.presentGiven, "--present", "there is no swapchain to present on"},
            {options.maxFpsGiven, "--max-fps", "there is no frame to pace: a headless run steps in virtual time"},
            {options.cursorModeGiven, "--cursor-mode", "there is no window whose cursor could be asked for"},
        };
        for (const Refused& flag : refused) {
            if (flag.given) {
                return fail(std::string("--headless and ") + flag.flag + " cannot both be given: " + flag.why);
            }
        }

        // Nobody is there to close a window, so the run must end by itself: by a frame count, or by the recording it plays. A recording ends where the
        // run does, so recording needs the count. --record is said first, since it names the flag that makes the count necessary.
        if (!options.recordPath.empty() && options.maxFrames <= 0) {
            return fail("--headless --record needs --frames <n>: a recording ends where the run does, and with no window there is nothing to close");
        }
        if (options.maxFrames <= 0 && options.replayPath.empty()) {
            return fail("--headless needs --frames <n> or --replay <file>: with no window there is nothing to close");
        }

        // Implied, not required: a headless run has no clock to follow, so it steps by a constant delta, 1/60 unless a step was given in either order.
        if (options.fixedDelta <= 0.0f) options.fixedDelta = 1.0f / 60.0f;
    }

    // A switch needs a run that ends by itself, and long enough to switch in: the frame a rebuild happens in is not drawn, and
    // the switch is made at the first frame at or after a third of the run with no capture owed and not on the half-way frame,
    // so a run of fewer than 6 frames has no such frame to spare. Refused rather than made to run without its switch: a script
    // that asked for one and got none would report a clean exit having tested nothing.
    if (options.presentSwitchGiven && options.maxFrames < 6) {
        return fail("--present with two modes (a switch mid-run) needs --frames of at least 6 to switch in, got " +
                    (options.maxFrames == 0 ? std::string("no --frames") : "--frames " + std::to_string(options.maxFrames)));
    }

    // And a switch needs a frame to be made in: with a capture owed on EVERY frame (--screenshot-every 1) no frame from a third of
    // the run on is free of one, the switch is never made, and the run would exit 0 having tested nothing - the case the floor
    // above refuses for a short run. Judged after the loop, since --screenshot and --screenshot-every may come after --present.
    if (options.presentSwitchGiven && options.PresentSwitchFrame() == 0) {
        return fail("--present with two modes (a switch mid-run) needs a frame to switch in that owes no capture, and "
                    "--screenshot-every " + std::to_string(options.screenshotEvery) + " owes one on every frame from a third of "
                    "the run on: use --screenshot-every 2 or more, or one mode");
    }

    // After the loop for the same reason: --screenshot may come after it.
    // Refused, not ignored, because the stamped names are derived from that
    // path and there is nothing sensible to invent in its place.
    if (options.screenshotEvery > 0 && options.screenshotPath.empty() &&
        options.screenshotUiPath.empty()) {
        return fail("--screenshot-every needs --screenshot <path> or --screenshot-ui "
                    "<path>: the frames it writes are named after that path");
    }

    // Two captures of every chosen frame into one file would leave whichever
    // was written second, and say nothing about the other.
    if (!options.screenshotPath.empty() && options.screenshotPath == options.screenshotUiPath) {
        return fail("--screenshot and --screenshot-ui name the same file, '" +
                    options.screenshotPath + "': each writes its own");
    }

    // A warning rather than a refusal: frames N apart on the real clock are
    // still pictures, just not ones that reproduce, and an interactive look at
    // a run is a fair use. What it must not do is pass silently for a
    // measurement, since frame N is then not N/60 s of game time.
    if (options.screenshotEvery > 0 && options.fixedDelta <= 0.0f) {
        options.warnings.push_back(
            "--screenshot-every without --fixed-step: the simulation follows the real "
            "clock, so the frames are not a fixed game time apart and will not "
            "reproduce from one run to the next");
    }

    // A warning too: a run that ends only when the game quits is a fair thing
    // for a script to launch, but a hidden one that nobody meant to leave
    // running is a process nobody can see to close.
    if (options.hidden && options.maxFrames == 0) {
        options.warnings.push_back(
            "--hidden without --frames: there is no window to close, so the run ends "
            "only when the game quits or the process is stopped");
    }

    return options;
}

} // namespace Supersonic

namespace Supersonic {

namespace {

// SUPERSONIC_LOG_LEVEL, or "" when it is unset. std::getenv is what MSVC calls unsafe (C4996, an error under /WX), so the Windows branch asks the CRT for a
// copy, as tests/DeviceFixture.hpp does.
std::string logLevelVariable() {
#if defined(_WIN32)
    std::string out;
    char* text = nullptr;
    size_t length = 0;
    if (_dupenv_s(&text, &length, "SUPERSONIC_LOG_LEVEL") == 0 && text != nullptr) out = text;
    std::free(text);
    return out;
#else
    const char* value = std::getenv("SUPERSONIC_LOG_LEVEL");
    return value != nullptr ? std::string(value) : std::string();
#endif
}

} // namespace

void LaunchOptions::ApplyLogLevels() const {
    if (!ok) return;
    Log::LevelSpec fromVariable;
    bool variableGiven = false;
    if (const std::string value = logLevelVariable(); !value.empty()) {
        std::string parseError;
        variableGiven = Log::ParseLevelSpec(value, fromVariable, parseError);
        // Once: the mains, the app's constructor and RunHeadless each call this.
        if (!variableGiven) SUPERSONIC_LOG_ONCE(WARN, "Log") << "SUPERSONIC_LOG_LEVEL is ignored: " << parseError;
    }
    // The flag over the variable. A logLevel a game's main set by hand that does not parse is left as the variable answers.
    Log::LevelSpec spec;
    std::string parseError;
    if (!logLevel.empty() && Log::ParseLevelSpec(logLevel, spec, parseError)) Log::SetLevels(std::move(spec));
    else if (variableGiven) Log::SetLevels(std::move(fromVariable));
}

void LaunchOptions::ApplyUserDataRoot() const {
    if (ok && !userDataRoot.empty()) SetUserDataRoot(std::filesystem::path(userDataRoot));
}

} // namespace Supersonic
