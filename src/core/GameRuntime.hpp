#pragma once

#include <cstdint>
#include <functional>
#include <filesystem>
#include <string>

#include "core/AssetIO.hpp"
#include "core/DynamicResolution.hpp"
#include "core/LaunchOptions.hpp"
#include "core/PresentChoice.hpp"
#include "core/ScreenOverlay.hpp"
#include "core/ShadowSettings.hpp"
#include "core/SkinPalette.hpp"

namespace Supersonic {

// Tells the engine whether it was launched as the editor or as a shipped game.
//
// "Package Standalone Game" produced a folder whose executable started the
// editor: menu bar, dockspace, inspector, content browser, and the hardcoded
// demo scene rather than the packaged one. The binary is the same either way -
// that is the design, and it is what makes packaging a copy rather than a
// build - so it needs something in the folder to tell it apart.
//
// That something is game.manifest, written by the packager next to the
// executable. Beside the executable rather than in the working directory,
// because a game is usually launched by double-clicking it from somewhere else
// entirely, and because the editor's own build folder must never contain one.
struct GameManifest {
    bool isGame{false};

    // Scene to load at startup, relative to the game folder.
    std::string startupScene{"assets/scenes/MainScene.scene"};

    // Shown in the window title bar.
    std::string title{"Supersonic Game"};

    // The input map this game starts with (S12), a path relative to the game's folder such as
    // "assets/input/default.inputmap", or empty for none. Read from and written to game.manifest's text
    // key "InputMap", and written only when set, so a manifest from before this existed serialises byte for
    // byte as it did. A game that declares its manifest in code sets it there, since a declared manifest
    // skips the file lookup. The map is applied right after the default bindings and before any layer
    // attaches, so the game's own Bind* calls still add on top; a map that cannot be read is logged and
    // the defaults stay (core/InputMap.hpp: ApplyStartupInputMap). Empty, a packaged game gets no map.
    std::string inputMap;

    // The window it opens at, in pixels.
    //
    // A game had no way to say this at all: the size was one hardcoded literal
    // in SupersonicApp, so every game this engine ships opens at 1280x720
    // whatever it was designed for. Wolf Brigade's original is authored at
    // 1920x1080 and its own project file says so.
    //
    // It is the RENDER resolution too, and not incidentally: in game mode the
    // offscreen target is resized to the window every frame, so this is the
    // number the whole scene pass costs at.
    //
    // Zero means "not stated", which is what every manifest written before this
    // says by having no such key - and what the engine's own default then
    // answers. Nothing migrates.
    uint32_t width{0};
    uint32_t height{0};

    // Whether it opens covering the monitor rather than in a window.
    //
    // At the monitor's current mode, so the render resolution is then the
    // monitor's, and width and height are the size it returns to when the
    // player asks for a window - see WindowControl, which is how a game changes
    // it once running. False is what every manifest written before this says
    // by having no such key.
    bool fullscreen{false};

    // The table of UI font faces this game ships (core/UIFonts.hpp), as a path relative to the game folder: {"Fonts": {"body": ["A.ttf", "B.ttf"]}}. Empty,
    // the default and what every manifest written before this says by having no such key, means "by convention": assets/fonts/fonts.json if that file is
    // there, and no table (the ImGui default font for every label) if it is not. Read from and written to game.manifest's "Fonts" key, which is written only
    // when this is set, so every existing manifest serialises byte for byte as before. `--fonts <path>` is the same for one run and wins over it.
    std::string fontTable;

    // The folder of string tables (HU4, core/StringTable.hpp: one <language>.json each), relative to the game's folder. Empty, the default, means "by convention":
    // assets/lang if its en.json is one of the engine's tables, and no table (every element draws its literal) if not. Read from and written to "Strings", which is
    // written only when set. A game whose named folder cannot be loaded stops at startup.
    std::string strings;
    // Which way the HUD reads (HU5, core/UICanvas.hpp UIDirectionSettings): "ltr", "rtl" or "language". Empty, the default, is left to right. Written only when set.
    std::string uiDirection;

    // How many joint matrices the renderer's palette holds for a frame (core/SkinPalette.hpp): 64 bytes each and two buffers, so the default
    // of 8,192 costs 1 MiB of device memory. Read from and written to "SkinPaletteMatrices", which is written only when it is not the default.
    // The device clamps it (never under 1,024, never over what a storage buffer may hold) and the renderer's log line says so.
    uint32_t skinPaletteMatrices{SkinPalette::kDefaultMatrices};

    // Whether this game loads the script plugin (GameScripts) beside it (S30). The editor and every run that is not a game load one when it is there; a GAME
    // loads it only when its manifest says so, so a plugin left in a packaged folder, or a build tree a game runs from, is not run by accident. Read from and
    // written to "ScriptPlugin", which is written only when true. The editor's packager sets it when it ships the plugin; a game that declares its manifest in
    // code sets it there.
    bool scriptPlugin{false};

    // Opt-in, for a game whose window should match whatever monitor it opens
    // on: a fraction in (0, 1] opens a windowed start fitted to the monitor
    // (WindowControl::FitWindowToMonitor, that fraction of its work area, the
    // monitor's shape, centred) instead of at width x height at the place the
    // system picks - fitted before the first swapchain, so the window does not
    // appear at one size and jump to another. `--window` wins over it, as it
    // wins over width and height, and a fullscreen start ignores it. Zero, the
    // default, is the window as it always opened. Set by a game's main; not
    // read from or written to game.manifest's text.
    float fitWindowToMonitor{0.0f};

    // Opt-in, for a game whose start takes seconds on a slow machine: the
    // window is shown the moment it is created, and nothing reads its messages
    // until the first frame - so a start of five seconds or more makes Windows
    // call the window "Not responding" and offer to close it, and the player
    // sees a blank window that looks like a crash. True pumps the window's
    // events between the startup stages (the device, the swapchain, each
    // pipeline compiled, the layer's attach), so the longest a window goes
    // unread is the longest single stage. A desktop window only: a phone's is
    // the platform's. False, the default, is the start as it always was. Set by
    // a game's main; not read from or written to game.manifest's text.
    bool pumpEventsDuringStartup{false};

    // HU12: the pack file beside the program that holds its assets ("Pack" in game.manifest), mounted before anything reads. Empty: loose files.
    std::string pack;

    // The lowest Vulkan 1.x minor version a GPU must report to be used: 2, the
    // default, is Vulkan 1.2 as the engine has always required; 1 accepts a GPU
    // that reports Vulkan 1.1, and 0 any Vulkan GPU. The engine's own renderer
    // and shaders use nothing above Vulkan 1.0 core (SPIR-V 1.0), and the stock
    // drivers of most phones on Android 11 and 12 report 1.1, older ones 1.0:
    // with the default they have no GPU the engine will take, and the start ends
    // before its first frame. A GPU below 1.1 must also allow the scene layout's
    // storage buffers (renderer/SceneLimits.hpp). Anything above 2 is clamped
    // (ResolveVulkanMinor). Set by a game's main; not read from or written to
    // game.manifest's text.
    uint32_t minimumVulkanMinor{2};

    // Every draw this game puts through the scene pipelines is UNLIT - a 2D sprite, or a plain unlit quad such as a particle,
    // a halo or a shadow blob (a draw flagged kUnlit) - so those pipelines are built from the scene fragment shader with
    // "every draw is unlit" folded in (specialisation constant 0): the driver compiles away the physically based surface, the
    // clustered lights, the cascades and the probes, none of which an unlit draw reaches. The result of every such draw is the
    // same bytes; the shader the GPU schedules is much smaller (on an Adreno 640 a lit 2D menu drew in 75 ms instead of 117,
    // and a level in 25 ms instead of 33). False, the default, is the pipelines as they were: a game that draws a lit mesh, a
    // tilemap, a skinned model or an engine particle emitter through them must not set it, for it would come out unlit. Set by
    // a game's main; not read from or written to game.manifest's text.
    bool spritesOnlyScenePipelines{false};

    // The game's every scene draw is unlit and it draws no sky, so a GPU that
    // allows too few storage buffers for the full scene set may be given the
    // compact one: no clustered lights, no sky, the sprite path drawn exactly as
    // before (renderer/SceneLimits.hpp). False, the default: such a GPU below
    // Vulkan 1.1 is refused with the reason. Set by a game's main; not read from
    // or written to game.manifest's text.
    bool compactSceneForOldGpus{false};

    // The scene target's size chosen by how fast the GPU draws it (DynamicResolution.hpp). Off, the
    // default, is the engine as it was. Never in effect for a capture or a fixed-step run, whose
    // pictures must reproduce. Set by a game's main; not read from or written to game.manifest's text.
    DynamicResolutionConfig dynamicResolution;

    // A readout of the frame rate and of where the frame's time went, over the game's picture, with a button that shares a
    // report and buttons that fix the scene target's scale for a measurement (PerfOverlay.hpp); and a log line of the same
    // numbers every perfLogSeconds (0: none). Off, the default, nothing is measured beyond what always was. For a game whose
    // players run it on hardware its developer does not own. Set by a game's main; not read from or written to
    // game.manifest's text.
    bool perfOverlay{false};
    float perfLogSeconds{0.0f};

    // Whether the engine watches the files a scene names for changes on disk (to reload a texture or a mesh a developer
    // saved): a stat of every watched path every frame, and a hash of every material's paths. True, the default, is the
    // engine as it was. A shipped game whose assets cannot change under it - and a phone game, whose virtual texture keys are
    // not files at all, so every stat fails - sets it false and saves that work on every frame. Set by a game's main; not
    // read from or written to game.manifest's text.
    bool assetWatching{true};

    // Whether the sweep also watches the screen overlay's own files (S31; the `Bulk` tier of core/AssetRefs.hpp). A 2D game's overlay names
    // hundreds of them - Magic Portals ships 730 lightmaps - and every watched path is a look every interval for as long as it is watched, so
    // the engine leaves them out and a game that edits its overlay art while it runs asks for them. False, the default, is the engine as it
    // was. Only read while `assetWatching` is on. Set by a game's main; not read from or written to game.manifest's text.
    bool assetWatchOverlays{false};

    // The most samples per pixel the scene target may use: 0, the default, is the engine as it was (the device's best, at most
    // 4); 1, 2 and 4 cap it there (ResolveSceneSamples). Multisampling smooths the edges of geometry, which a sprite game of
    // axis-aligned quads and alpha-tested edges has almost none of, while a 4x target of RGBA16F colour and depth is 55 MB at
    // 1600x720 on a tile-based mobile GPU, whose tiles shrink as the sample count rises. Fixed when the target is made, so a
    // change applies at the next start. Set by a game's main; not read from or written to game.manifest's text.
    uint32_t sceneSamples{0};

    // The resolution of the shadow maps the renderer allocates whatever a game draws: 0, the default, is the engine as it was
    // (the cascades 2048x2048 x4 layers, the point lights' cubes 1024 and the spot lights' 1024, all D32: 120 MiB); any other
    // number sets all three to it, clamped (ResolveShadowMapResolution), unless lampShadowMapResolution (at the end) names the lamps'. A game that casts no shadow - every draw unlit, as the
    // sprite pipelines of spritesOnlyScenePipelines are - never samples them, and on a phone, whose GPU memory is the system's,
    // 120 MiB is a tenth of what a low-memory manager looks at. Set by a game's main; not read from or written to game.manifest's
    // text.
    uint32_t shadowMapResolution{0};

    // Where the screen overlay (ScreenOverlay.hpp) is drawn: into the picture, Picture, the default and the engine as it was;
    // or on the window at its own resolution, WindowWhenScaled or Window (ScreenOverlay::Placement says when each does). A game
    // whose picture is scaled down (dynamicResolution) draws its HUD into that smaller picture otherwise, and the stretch back
    // up blurs every letter of it. Set by a game's main; not read from or written to game.manifest's text.
    ScreenOverlay::Placement screenOverlayPlacement{ScreenOverlay::Placement::Picture};

    // GPU pass timers: a timestamp written between the passes of every frame, read two frames late (renderer/GpuTimer.hpp), shown
    // as a gpu figure in the perf readout and, appended before the suffix, in the perf log line, and published as a
    // `const GpuTimings*` in the registry's context. Off, the default, no query pool exists and the perf line is byte for byte
    // what it was. Not fed to DynamicResolution. The same as `--gpu-timers`. Set by a game's main; not read from or written to
    // game.manifest's text.
    bool gpuTimers{false};

    // Capture labels: every pass of a frame is named with a VK_EXT_debug_utils label for RenderDoc, Nsight and AGI, images and
    // buffers are named (VulkanDevice::Name), and the
    // instance asks for the extension if the loader offers it. Off, the default, because the extension reaches the instance of a
    // shipped phone build, where an older loader or a driver may mishandle the label calls and no planned run covers a phone: a
    // game's capture or perf-diagnostic build sets it. (The validation layers want the extension too, and labels are then on
    // whatever this says.) The same as `--debug-labels`. Set by a game's main; not read from or written to game.manifest's text.
    bool debugLabels{false};

    // How frames reach the screen when the game starts (core/PresentChoice.hpp): Auto, the default, is what the engine has always
    // done (Mailbox where the surface offers it, else FIFO). The swapchain is BUILT with it, so a game that starts Vsync pays no
    // startup rebuild. A game changes it while it runs through WindowControl::SetPresentPreference. `--present` on the command
    // line is the start value and beats this one; a later runtime call by the game beats both. Set by a game's main; not read
    // from or written to game.manifest's text.
    PresentPreference presentPreference{PresentPreference::Auto};

    // A ceiling on the frames per second the game starts with, 15 to 1000 (core/FramePacer.hpp), or 0 for none, which is what
    // the engine has always done. A value outside the range is no limit and a warning. IGNORED under --fixed-step (a capture or
    // a replay must not slow to real time); only a command line's --max-fps limits there. A game changes it while it runs
    // through WindowControl::SetFrameRateLimit; `--max-fps` beats this at the start. Set by a game's main; not read from or
    // written to game.manifest's text.
    uint32_t frameRateLimit{0};

    // What shadowMapResolution (above) says for every map, said for the lamps' maps alone: each face of a point lamp's cube and
    // each spot lamp's map. 0, the default, follows it (and with that 0 too, the engine's 1024); any other number is their size,
    // clamped, while the sun keeps what shadowMapResolution says. A game with one crisp sun and soft lamps states 2048 and 512
    // and saves 30 MiB over the default (ShadowSettings::MemoryBytes). Set by a game's main; not read from or written to
    // game.manifest's text.
    uint32_t lampShadowMapResolution{0};

    // How many point lamps and spot lamps may cast a shadow at once (ShadowCasterBudget; the engine's two and two by default, at most two point and four spot). A weak chip that states {0, 0}
    // draws the sun's shadows alone and saves the lamps' depth passes and, at any size, most of their 56 MiB. Set by a game's main; `--shadow-casters` overrides it for one run,
    // and a running game changes it through ShadowQualityControl. Not read from or written to game.manifest's text.
    ShadowCasterBudget shadowCasterBudget{};

    // What the engine opens at when nothing asks for anything, which is the
    // literal that used to be the only answer.
    static constexpr uint32_t kDefaultWidth = 1280;
    static constexpr uint32_t kDefaultHeight = 720;

    // A window nobody could use is refused rather than clamped silently: zero
    // is "not stated" and belongs to the caller, but a manifest asking for
    // eight pixels or for sixty thousand has a typo in it, and a game that
    // opens 1x1 looks like the engine failing rather than like the mistake it
    // is.
    //
    // The ceiling is deliberately generous - larger than any display sold - so
    // that it catches nonsense rather than ambition.
    static constexpr uint32_t kMinimumExtent = 64;
    static constexpr uint32_t kMaximumExtent = 16384;
};

namespace GameRuntime {

// Reads game.manifest from the executable's directory. Returns a manifest with
// isGame false when there is none, which is the editor case and by far the
// common one.
GameManifest Load();

// Parses manifest text directly. Separate from the file read so the format is
// testable without a packaged folder on disk.
GameManifest Parse(const std::string& text);

// The text the packager writes. Round-trips through Parse.
std::string Serialize(const GameManifest& manifest);

// Whether `name` can name a pack beside the program: a plain file name, 1 to 128 bytes, with no '/', '\\', ':' or control character, not beginning with '.', and not
// one of the names a package writes loose (game.manifest, package.manifest.json, licenses, assets, cache; in any case). `why` says which rule a refusal broke.
bool IsPackName(const std::string& name, std::string* why = nullptr);

// Opens the pack `name` in `folder` and mounts it into `mount`. False with `error`, a sentence, when the name or the file is not right. `holdsShaders` says whether the pack
// has an assets/shaders folder, which is what makes the program's folder the game's own (platform/ExecutablePath.hpp).
bool MountPack(const std::string& name, const std::filesystem::path& folder, AssetIO::ScopedMount& mount, bool& holdsShaders, std::string& error);

// Name of the marker file, so the packager and the loader cannot disagree.
inline constexpr const char* kManifestFilename = "game.manifest";

// Which of the three possible answers decides the window size.
//
// THE ORDER IS THE POINT: the flag is for one run, the manifest is what the
// game ships as, and the default is what an engine with neither opens at. A
// developer overriding a game's declared size for one measurement is the case
// that stops a resolution experiment being a source edit somebody has to
// remember to revert.
//
// Static and pure, and split out for the reason SortOpaqueDraws is: the only
// caller is SupersonicApp, which no test can construct - it needs a device, a
// window and a swapchain - so a rule left inline there is a rule nothing can
// check. This is the whole of the decision, and it needs none of those things.
//
// Zero from either source means "not stated". Both extents must be stated
// together; half a size is not a size.
void ResolveWindowSize(const GameManifest& manifest, uint32_t optionWidth,
                       uint32_t optionHeight, uint32_t& outWidth, uint32_t& outHeight);

// Whether the window opens fullscreen: `--windowed`, then `--fullscreen`, then
// the manifest.
//
// The same order as the size and for the same reason - the flag is for one
// run, and the one run that most needs it is a headless capture of a game that
// ships fullscreen, which would otherwise cover the desk it is being run on.
// The two flags together are refused by the parser, so their order here only
// decides a case that cannot arrive.
//
// It does not know about `--hidden`, which is not one of its arguments. The
// answer SupersonicApp reaches is ResolveStartWindow's, below: a caller that
// needs to agree with the window the engine really opened asks that instead.
bool ResolveFullscreen(const GameManifest& manifest, bool optionFullscreen, bool optionWindowed);

// Which table of UI fonts (core/UIFonts.hpp) a run loads, the first of: `--fonts <path>` (for one run: how a capture or a test points at a table of its
// own), the manifest's `Fonts` key (relative to the game folder, the one a packaged game says), and assets/fonts/fonts.json when that file exists (the
// convention, so a project that follows it needs to say nothing). Empty when none applies. `exists` answers whether a file is there, so the rule is held
// without a file system: SupersonicApp passes the real one. A path from the command line is used as given; the manifest's is looked for in `gameFolder`
// first (beside the executable, where a packaged game's table is) and as written otherwise. A command-line or manifest path that does not exist is still
// returned (the load reports it by name; a fallback to the convention would hide a typo).
std::string ResolveFontTable(const GameManifest& manifest, const std::string& optionPath, const std::string& gameFolder,
                             const std::function<bool(const std::string&)>& exists);

inline constexpr const char* kConventionalStringsFolder = "assets/lang";

// --ui-direction, else the manifest's "UIDirection" (HU5); empty when neither says.
std::string ResolveUIDirection(const GameManifest& manifest, const std::string& option);

// Which folder of string tables a run loads (HU4): the manifest's `Strings` (beside the game in `gameFolder` first), else assets/lang when assets/lang/en.json
// is there and `isEngineTable` answers yes for it, else none. `exists` answers for a file or a folder. A named folder that is nowhere comes back as written, so
// that the load which fails names it.
std::string ResolveStringsFolder(const GameManifest& manifest, const std::string& gameFolder, const std::function<bool(const std::string&)>& exists,
                                 const std::function<bool(const std::string&)>& isEngineTable);

// How the window starts, decided before the device and the first swapchain.
struct StartWindow {
    // Covering the monitor from the first frame.
    bool fullscreen{false};

    // Above zero: a windowed start fitted to its monitor at this fraction of
    // the work area (WindowControl::FitWindowToMonitor). Zero: the window
    // stays at the size ResolveWindowSize gave it.
    float fitFraction{0.0f};
};

// The whole of that decision, as SupersonicApp makes it: ResolveFullscreen,
// then the manifest's fitted window when the start is windowed and `--window`
// named no size.
//
// `--hidden` counts as `--windowed` here, and it fits nothing either. A hidden
// window that went fullscreen would switch a monitor somebody is using, and a
// hidden run is a capture whose size must come from its command line rather
// than from whatever monitor the machine it ran on has.
//
// Pure and split out for ResolveWindowSize's reason: this was written inline
// in SupersonicApp, which no suite can construct, and the `--hidden` terms in
// it had then been checked by nothing at all. A game that repeats the engine's
// decision for its own bookkeeping (a menu that must start from the mode the
// window really has) asks this, and gets the same answer under every flag.
StartWindow ResolveStartWindow(const GameManifest& manifest, const LaunchOptions& options);

// How the frame limit starts (S9), decided before the first frame, with the one thing the app is to say about it. The rules, which a
// capture sweep and every replay depend on and which SupersonicApp, that no suite can construct, used to hold inline:
//   - a command line's --max-fps is the start, 0 included (an explicit 0 turns a game's own limit off for the run), and it holds
//     under --fixed-step too, since whoever started the run asked for it;
//   - else the manifest's value, if it is in range;
//   - a manifest value outside kMinFrameLimit..kMaxFrameLimit is NO limit and a warning (a typo must never slow a game down);
//   - and under --fixed-step a limit the GAME asks for is ignored with one line, so a capture or a replay does not slow to
//     real time: only the command line limits there.
struct StartLimit {
    enum class Note {
        None,
        ManifestOutOfRange,     // the manifest named a value outside the range: no limit, and a warning
        IgnoredUnderFixedStep,  // the manifest named a limit and the run is --fixed-step: no limit, and one line
    };
    uint32_t hz{0};
    Note note{Note::None};
};
StartLimit ResolveStartLimit(const GameManifest& manifest, const LaunchOptions& options);

// Whether a run with this manifest loads the script plugin: always when it is not a game, and for a game when it asks (GameManifest::scriptPlugin).
bool WantsScriptPlugin(const GameManifest& manifest);
// One Warning naming the key, when a plugin is at `plugin` and a game that does not ask for it leaves it there.
void WarnOfAPluginNotLoaded(const std::filesystem::path& plugin);

// Whether a limit the game asks for WHILE the run is live (WindowControl::SetFrameRateLimit) takes hold: always, over both starts
// (a settings row has to work, and --max-fps is a start and not a pin), except under --fixed-step, where it is ignored for the
// reason above.
bool GameLimitIsHonoured(const LaunchOptions& options);

// The Vulkan 1.x minor version SupersonicApp hands the device selection:
// GameManifest::minimumVulkanMinor, at most 2 (nothing in the engine asks for 1.3).
uint32_t ResolveVulkanMinor(const GameManifest& manifest);

// The Vulkan 1.x minor version the instance asks for, from the version the
// system's loader reports (1.0 where it cannot be asked): 0 on a 1.0 loader,
// which refuses anything above 1.0 (Android 8's does), and 2 on every later
// one, which accepts any.
uint32_t InstanceVulkanMinor(uint32_t loaderMajor, uint32_t loaderMinor);

// The sample count SupersonicApp caps the scene target at: GameManifest::sceneSamples 0 is 4 (as the engine always took),
// 1 and 2 are themselves, 3 is 2, and anything above 4 is 4.
uint32_t ResolveSceneSamples(const GameManifest& manifest);

// The resolution SupersonicApp hands the renderer for its shadow maps: GameManifest::shadowMapResolution 0 stays 0 (the default
// sizes), anything else is clamped into 16 to 4096.
uint32_t ResolveShadowMapResolution(const GameManifest& manifest);

// The three sizes SupersonicApp hands the renderer: ShadowSettings::Resolve of the two manifest numbers.
ShadowMapSizes ResolveShadowMapSizes(const GameManifest& manifest);
// The same with --shadow-maps: when the flag named a sun size, it and the flag's lamp size (0: the sun's) stand for the manifest's two numbers.
ShadowMapSizes ResolveShadowMapSizes(const GameManifest& manifest, uint32_t flagSun, uint32_t flagLamps);

// The lamp budget SupersonicApp hands the renderer: the manifest's, or --shadow-casters' when the flag was given (`flag` not null), brought to the renderer's capacity.
ShadowCasterBudget ResolveShadowCasterBudget(const GameManifest& manifest, const ShadowCasterBudget* flag);

// The Vulkan 1.x minor version the memory allocator (VMA) is told it may use on a
// device that reports `deviceMinor` under an instance that asked for
// `instanceMinor`: the lower of the two, capped at 2, the version the allocator
// was written and tested for. A 1.2 or newer device gets 2, as it always did;
// behind a 1.0 instance nothing above 1.0 may be called, so it gets 0.
uint32_t AllocatorVulkanMinor(uint32_t deviceMinor, uint32_t instanceMinor);

} // namespace GameRuntime

} // namespace Supersonic
