#include "core/Accessibility.hpp"
#include "core/Localisation.hpp"
#include "core/Locale.hpp"
#include "core/SupersonicApp.hpp"
#include "core/AssetIO.hpp"
#include "core/CameraPresentation.hpp"
#include "core/RunReport.hpp"
#include "core/SimCounts.hpp"
#include "core/AssetPrefetch.hpp"
#include "core/AssetRefs.hpp"
#include "core/AssetReload.hpp"
#include "core/DataAssetRegistry.hpp"
#include "core/EntityIds.hpp"
#include "core/EventQueue.hpp"
#include "core/FrameTiming.hpp"
#include "core/ScriptPluginPath.hpp"
#include "core/StartupWorld.hpp"
#include "core/UICanvas.hpp"
#include "core/UIFonts.hpp"
#include "core/UIImageFiles.hpp"

#include "core/WorldShapes.hpp"
#include "core/ScriptDebugBlock.hpp"
#include "renderer/ScreenCapture.hpp"
#include "renderer/MeshRegistry.hpp"
#include "core/AssetDatabase.hpp"
#include "core/Log.hpp"
#include "core/Profiler.hpp"
#include "core/ConvexHullCache.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/MeshColliderCache.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/Components.hpp"
#include "core/CameraSystem.hpp"
#include "core/CameraViews.hpp"
#include "core/ViewSway.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/AudioReadout.hpp"
#include "core/AnimationGraph.hpp"
#include "core/RagdollSystem.hpp"
#include "core/AudioSystem.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ParticleSystem.hpp"
#include "core/EffectsWorld.hpp"
#include "core/SocketSystem.hpp"
#include "core/SoundCue.hpp"
#include "core/SpriteAnimationSystem.hpp"
#include "core/JobSystem.hpp"
#include "core/AnimationFeedback.hpp"
#include "core/AnimationSystem.hpp"
#include "core/MaterialSystem.hpp"
#include "core/CursorShape.hpp"
#include "core/Input.hpp"
#include "core/InputMap.hpp"
#include "core/UIInput.hpp"
#include "core/UISystem.hpp"
#include "core/ViewportInfo.hpp"
#include "platform/Gamepads.hpp"
#include "platform/InputPolling.hpp"
#include "platform/PointerCursor.hpp"
#include "core/RenderSystem.hpp"
#include "core/TimeTravelDebugger.hpp"
#include "core/EcsUtils.hpp"
#include "core/TransformSystem.hpp"
#include "core/SimulationClock.hpp"
#include "core/SurfaceClock.hpp"
#include "renderer/PostPlan.hpp"
#include "core/TimeControl.hpp"
#include "core/TouchControls.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/StateHash.hpp"
#include "core/Application.hpp"
#include "core/InputRecording.hpp"
#include "core/RenderSettings.hpp"
#include "core/GameRuntime.hpp"
#include "core/SceneSerializer.hpp"
#include "core/PrefabSerializer.hpp"
#include "platform/ExecutablePath.hpp"
#include "platform/SafeArea.hpp"
#if defined(__ANDROID__)
#include "platform/android/AndroidApp.hpp"
#endif
#include "editor/Theme.hpp"
#include "editor/EditorFonts.hpp"

#include "imgui.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <cmath>
#include <array>
#include <chrono>
#include <thread>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace Supersonic {

// kMaxFrameDelta is in core/FrameTiming.hpp, beside ComputeFrameDelta, which is its only reader.

// kFixedPhysicsStep and kDefaultGameTick are in core/SimulationClock.hpp: the recording session needs the second.

// The script plugin's path is core/ScriptPluginPath.hpp (HU17, C5: it was a function of this file's anonymous namespace, and the headless host needs it too).

namespace {

// How many decoded assets (a model, a picture, a clip) the frame uploads from the prefetch cache (SceneManager::PrewarmStep). Each upload still waits for the device, so a
// small number: a level's worth arrives over a few dozen frames, none of which holds a hitch's worth of them.
constexpr size_t kPrewarmUploadsPerFrame = 2;

// Rumble (S12): the one place the policy (Input) and the motors (Gamepads) are both in view. Once a frame, directly after the
// devices are read, and once more at shutdown. The clock is the steady one, in seconds from its own origin: the rumble
// countdown is frame-level and in no hash, so wall time is the right thing to count it on.
void PumpRumble() {
    static const Input::RumbleSink sink{&Gamepads::SetMotors, &Gamepads::Vibrate};
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    Input::PumpRumble(now, sink);
}

} // namespace

namespace {

// What the custom cursor's driver asks of this build (core/CursorDriver.hpp): the platform for the hardware cursor, the renderer's UI images for a drawn one.
class AppCursorDevice final : public CursorDevice {
public:
    AppCursorDevice(Window& window, UIImageStore& images) : m_window(window), m_images(images) {}

    bool HasHardwareCursors() const override { return PointerCursor::HasHardwareCursors(); }
    float ContentScale() const override { return PointerCursor::ContentScale(m_window); }
    float FramebufferScale() const override { return PointerCursor::FramebufferScale(m_window); }
    uint64_t CreateHardware(const CursorImage& image) override { return PointerCursor::Create(image); }
    void DestroyHardware(uint64_t cursor) override { PointerCursor::Destroy(cursor); }
    void ShowHardware(uint64_t cursor) override { PointerCursor::Show(m_window, cursor); }
    uint64_t CreateTexture(const CursorImage& image) override { return m_images.Create(image.rgba.data(), image.width, image.height); }
    void DestroyTexture(uint64_t texture) override { m_images.Destroy(texture); }

private:
    Window& m_window;
    UIImageStore& m_images;
};

} // namespace

SupersonicApp::SupersonicApp(const LaunchOptions& options, const GameManifest* manifest)
    : m_options(options) {
    // FIRST, before the log line and before JobSystem::Initialize() further down: a program that constructs a SupersonicApp has built a window, and
    // --headless is the run with none (HU17, C6: SimulationHost and RunHeadless). A throw after the workers are up is the hang
    // tools/verify-failed-start.sh was written for; a game whose main catches std::exception exits 1 with the sentence, where it said "unrecognised
    // option" before the flag existed.
    if (const std::string refusal = LaunchOptions::AppRefusal(options); !refusal.empty()) throw std::runtime_error(refusal);

    // The player's folder for this run, before anything resolves it (the controls file is read in OnAttach, the settings by the game's own layer). Idempotent: the mains
    // have usually done it already, and a game that builds the options itself is covered here.
    options.ApplyUserDataRoot();
    // The log's levels before the first line of this run, for a game whose main did not.
    options.ApplyLogLevels();

    SUPERSONIC_LOG_INFO("SupersonicApp") << "Initializing Engine Subsystems..." << std::endl;

    // What the command line accepted but probably did not mean. Said here, the
    // one place every game and the editor pass through, and first, so it is
    // not buried under a device's worth of initialisation lines.
    for (const std::string& warning : m_options.warnings) {
        SUPERSONIC_LOG_WARN("LaunchOptions") << warning;
    }

    // Read before the window exists, because it decides the title on it.
    //
    // A DECLARED manifest wins outright and skips the lookup. A game linking
    // the engine knows it is a game; requiring it to also ship a file beside
    // its own executable to be believed made "run it from the build tree" a
    // different program from "run the packaged copy".
    m_manifest = manifest ? *manifest : GameRuntime::Load();

    // HU12: a game whose assets are in a pack mounts it before anything reads one of them, and stops here, saying why, when it cannot.
    bool packHoldsAssets = false;
    if (!m_manifest.pack.empty()) {
        std::string why;
        if (!GameRuntime::MountPack(m_manifest.pack, ExecutableDirectory(), m_pack, packHoldsAssets, why)) throw std::runtime_error(why);
    }

    // A game settles where its assets resolve from before anything opens a
    // file by relative path. This has to happen BEFORE the renderer is built:
    // the first thing to break otherwise is shader loading, which throws during
    // pipeline creation with a message about a .spv - a long way from the
    // launcher's working directory that actually caused it. And before the
    // scene folder below is created and the plugin fallback is looked up, or a
    // game run from its own repository would leave an assets/scenes in it.
    //
    // The editor is deliberately left alone. It is launched from the project
    // root on purpose, and a build tree is not laid out like a packaged folder.
    if (m_manifest.isGame) {
        const AssetRootChoice anchored = AnchorAssetRoot(packHoldsAssets);
        switch (anchored.source) {
        case AssetRootSource::PackagedFolder:
            SUPERSONIC_LOG_INFO("SupersonicApp")
                << "Packaged game: assets resolve from " << AssetRoot().string();
            break;
        case AssetRootSource::WorkingDirectory:
            // Not a warning, because the ordinary case reaches it: a game run
            // out of its build tree from the engine's root, where resolving
            // from the working directory is exactly right.
            SUPERSONIC_LOG_INFO("SupersonicApp")
                << "No assets beside the executable; they resolve from "
                << AssetRoot().string() << " as the editor's do.";
            break;
        case AssetRootSource::ConfiguredRoot:
            SUPERSONIC_LOG_INFO("SupersonicApp")
                << "No assets beside the executable or in the working directory; they "
                   "resolve from the engine the build named (SUPERSONIC_ASSET_ROOT), "
                << AssetRoot().string() << ".";
            break;
        case AssetRootSource::MountedSources:
            SUPERSONIC_LOG_INFO("SupersonicApp")
                << "The mounted sources hold the assets; relative paths resolve from " << AssetRoot().string() << ".";
            break;
        case AssetRootSource::Unresolved:
            SUPERSONIC_LOG_WARN("SupersonicApp")
                << "No assets/shaders beside the executable, in the working directory or "
                   "at the build's SUPERSONIC_ASSET_ROOT; they resolve from "
                << AssetRoot().string() << " and the first shader will not open.";
            break;
        }
    }

    // Asset writes target these; create them before anything tries to save.
    std::error_code ec;
    std::filesystem::create_directories("assets/scenes", ec);
    if (ec) {
        SUPERSONIC_LOG_ERROR("SupersonicApp") << "Could not create assets/scenes: " << ec.message() << std::endl;
    }

    // THE TABLE OF UI FONT FACES (S13), from the first of --fonts, the manifest's "Fonts" key and assets/fonts/fonts.json (GameRuntime::ResolveFontTable). Read
    // here because it needs the asset root settled above and nothing else; only QUEUED here (UIFonts::LoadTable opens no font), and built into the atlas at the
    // top of the first frame (VulkanRenderer::NewImGuiFrame). The editor and a packaged game take the same route, so a HUD authored in the editor draws with
    // the faces it ships with. A table that cannot be read, or a face whose file is not there, is a LOG LINE in the editor (the label falls back to the default
    // font) and a STARTUP ERROR in a game, naming the file: a shipped game that lost its fonts must not look like one that never had them.
    {
        const std::string table = GameRuntime::ResolveFontTable(
            m_manifest, m_options.fontTable, AssetRoot().generic_string(),
            [](const std::string& path) { return AssetIO::IsFile(path); });
        if (!table.empty()) {
            const UIFonts::TableResult loaded = UIFonts::LoadTable(table);
            std::string problem;
            if (!loaded.ok) {
                problem = loaded.message;
            } else {
                SUPERSONIC_LOG_INFO("SupersonicApp") << "UI fonts: " << loaded.faces << " face(s) from " << table << ".";
                for (const std::string& missing : UIFonts::MissingFiles()) {
                    problem += (problem.empty() ? "" : "; ") + std::string("the font file '") + missing + "' is not there";
                }
            }
            if (!problem.empty()) {
                if (m_manifest.isGame) throw std::runtime_error("UI fonts (" + table + "): " + problem);
                SUPERSONIC_LOG_ERROR("SupersonicApp") << "UI fonts (" << table << "): " << problem << " - those labels use the default font." << std::endl;
            }
        }
    }

    // THE STRING TABLES (HU4), from the manifest's "Strings" folder, else assets/lang when its en.json is one of the engine's tables (GameRuntime::ResolveStringsFolder).
    // The language is --language, else on a run that reads live input the system's, else English: a --hidden capture and a replay do not depend on the machine. A game
    // whose tables cannot be read stops, as it does for its fonts; the editor logs it and draws the literals.
    {
        const std::string folder = GameRuntime::ResolveStringsFolder(
            m_manifest, AssetRoot().generic_string(),
            [](const std::string& path) { return AssetIO::Exists(path); },
            [](const std::string& path) { return StringTable::IsTableFile(path); });
        if (!folder.empty()) {
            Localisation strings;
            std::string problem;
            if (!strings.Table().LoadFolder(folder, problem)) {
                if (m_manifest.isGame) throw std::runtime_error("string tables (" + folder + "): " + problem);
                SUPERSONIC_LOG_ERROR("SupersonicApp") << "String tables (" << folder << "): " << problem << " - the literals are drawn." << std::endl;
            } else {
                if (m_options.language == "pseudo") {
                    strings.SetPseudo(true);
                    strings.Pin();
                } else if (!m_options.language.empty()) {
                    if (!strings.SetLanguage(m_options.language)) {
                        SUPERSONIC_LOG_WARN("SupersonicApp") << "There is no string table for --language " << m_options.language << "; English is shown." << std::endl;
                    }
                    strings.Pin();
                } else if (!m_options.hidden && m_options.replayPath.empty()) {
                    strings.SetLanguage(Locale::Pick(strings.Table().Languages(), std::nullopt, Locale::SystemLanguages()));
                }
                SUPERSONIC_LOG_INFO("SupersonicApp") << "Strings: " << strings.Table().Languages().size() << " language(s) from " << folder << ", showing "
                                                     << (strings.Pseudo() ? std::string("pseudo") : strings.Language()) << "." << std::endl;
                m_registry.ctx().emplace<Localisation>(std::move(strings));
            }
        }
    }

    // WHICH WAY THE HUD READS (HU5): --ui-direction, else the manifest's "UIDirection". With neither, nothing is published and the HUD reads left to right; a game
    // may still publish UICanvas::UIDirectionSettings itself.
    if (const auto way = UICanvas::DirectionNamed(GameRuntime::ResolveUIDirection(m_manifest, m_options.uiDirection))) {
        m_registry.ctx().emplace<UICanvas::UIDirectionSettings>(UICanvas::UIDirectionSettings{*way, false});
    }

    // Workers come up before anything that might dispatch to them: mesh
    // generation during initECS already parallelises its per-vertex passes.
    JobSystem::Initialize();

    // Before any system can ask for input, and before the first frame.
    Input::LoadDefaultBindings();

    // The map the manifest names, or the editor's own default map, over those defaults (core/InputMap.hpp). Before any
    // layer attaches, so a game's own Bind* calls still add on top; a map that cannot be read leaves the defaults.
    ApplyStartupInputMap(m_manifest.inputMap, m_manifest.isGame, m_manifest.title);

    // `--no-audio` builds the engine headless: the same voices, a mixer with no device, pumped by the frame's delta.
    AudioEngineOptions audioOptions;
    audioOptions.headless = options.noAudio;
    m_audioEngine = std::make_unique<AudioEngine>(audioOptions);
    m_animationLibrary = std::make_unique<AnimationLibrary>();
    // For a layer that asks where a joint is (SocketSystem::JointWorld): it holds no library of its own.
    m_registry.ctx().insert_or_assign<const AnimationLibrary*>(m_animationLibrary.get());
    // And for the animators that run on the tick (HP5), which load their rig from the tick.
    m_registry.ctx().insert_or_assign<AnimationLibrary*>(m_animationLibrary.get());
    m_materialLibrary = std::make_unique<MaterialLibrary>();

    // So saving a material from the inspector does not read itself back as an
    // edit somebody else made. Both outlive each other here: the watcher is a
    // member by value and the library is reset explicitly in Shutdown.
    m_materialLibrary->SetWatcher(&m_assetWatcher);
    // Stops voices when their entity goes away; sources loop by default.
    AudioSystem::Attach(m_registry, *m_audioEngine);

    // Scripts: built-ins first, then whatever the plugin adds on top.
    ScriptEngine::RegisterBuiltInScripts();
    m_hotReload = std::make_unique<HotReloadEngine>();
    // A game loads the plugin only when its manifest asks (S30); one that does not ask watches nothing, so Poll has nothing to stat each frame.
    const std::filesystem::path plugin = ScriptPluginPath();
    if (GameRuntime::WantsScriptPlugin(m_manifest)) m_hotReload->WatchPlugin(plugin);
    else GameRuntime::WarnOfAPluginNotLoaded(plugin);
    m_pluginLoadsAtStartup = m_hotReload->GetReloadCount();

    // THREE SOURCES, ONE ANSWER, and the order is the point: the flag is for
    // one run, the manifest is what the game ships as, and the default is what
    // an engine with neither opens at.
    //
    // The flag beating the manifest is what makes a measurement at another
    // resolution repeatable. The number this decides is also the RENDER
    // resolution for a game - in game mode the offscreen target follows the
    // window every frame - so it is the resolution the whole scene pass costs
    // at, which is exactly what somebody re-running that measurement is asking
    // about.
    uint32_t windowWidth = 0;
    uint32_t windowHeight = 0;
    GameRuntime::ResolveWindowSize(m_manifest, m_options.windowWidth,
                                   m_options.windowHeight, windowWidth, windowHeight);

    const std::string windowTitle = m_manifest.isGame ? m_manifest.title : "Supersonic Engine";
#if SUPERSONIC_WINDOW_GLFW
    m_window = std::make_unique<Window>(static_cast<int>(windowWidth),
                                        static_cast<int>(windowHeight), windowTitle,
                                        /*visible*/ !m_options.hidden);
    // A window never shown gets no key, button, wheel or character, but the
    // pointer position and the pad are read from the OS whoever is using them
    // (Input::IgnoreLiveDevices), and a capture must not follow somebody else's
    // mouse.
    if (m_options.hidden) Input::IgnoreLiveDevices(true);
#else
    // A phone's window is its screen and belongs to the platform; there is
    // nothing to hide, so --hidden means nothing there.
    m_window = std::make_unique<Window>(static_cast<int>(windowWidth),
                                        static_cast<int>(windowHeight), windowTitle);
#endif

    // Before the renderer, because the renderer initialises ImGui's GLFW
    // backend and that backend chains to whatever it finds already installed.
    // Installed after it instead, these would replace ImGui's own and every
    // text box in the editor would stop accepting characters. There is no
    // compile-time guard for the ordering; InstallCallbacks logs if it lands
    // second.
    InputPolling::InstallCallbacks(*m_window);

    // Fullscreen from the first frame, when the flag or the manifest asks.
    //
    // Before the device and the swapchain rather than as the first frame's
    // request, so the first swapchain is already the monitor's size instead of
    // being built at the windowed one and thrown away a frame later. Through the
    // same call a game makes at run time, so there is one way in. The window is
    // still created at the resolved size first: that is the size it comes back
    // to when the player asks for a window.
    //
    // The resized flag the switch raised is cleared, because nothing has been
    // sized yet for it to be news to - left up, it would make the first
    // DrawFrame rebuild the swapchain it had just been handed and skip drawing.
    //
    // Neither for a hidden window, which ResolveStartWindow decides: --hidden
    // counts as --windowed (Parse refuses it beside --fullscreen), because
    // fullscreen switches the monitor the window is not shown on. And no fit
    // either: a hidden run is a capture, and its size must come from the
    // command line, not from whichever monitor the machine it ran on has.
    m_windowControl = std::make_unique<NativeWindowControl>(*m_window);

    // THE PRESENT MODE AND THE FRAME LIMIT THE RUN STARTS WITH (S9): the command line's, else the manifest's, else today's (Auto, no
    // limit). The swapchain is BUILT with the preference, so a game that starts Vsync pays no rebuild at the first frame. A game's
    // limit is ignored under --fixed-step, where a capture or a replay must not slow to real time, and only the command line's
    // --max-fps holds there; any call a game makes later wins over both starts, because a settings row has to work.
    const PresentPreference startPresent = m_options.presentGiven ? m_options.present : m_manifest.presentPreference;
    const GameRuntime::StartLimit startLimit = GameRuntime::ResolveStartLimit(m_manifest, m_options);   // the rules: held by test_gameruntime
    if (startLimit.note == GameRuntime::StartLimit::Note::ManifestOutOfRange) {
        SUPERSONIC_LOG_WARN("SupersonicApp") << "GameManifest::frameRateLimit " << m_manifest.frameRateLimit << " is outside "
                                             << kMinFrameLimit << ".." << kMaxFrameLimit << "; there is no frame limit." << std::endl;
    } else if (startLimit.note == GameRuntime::StartLimit::Note::IgnoredUnderFixedStep) {
        m_notedFixedStepLimit = true;
        SUPERSONIC_LOG_INFO("SupersonicApp") << "--fixed-step: the game's frame limit of " << m_manifest.frameRateLimit
                                             << " Hz is ignored, so the run does not slow to real time (--max-fps still holds here)." << std::endl;
    }
    m_limiter.SetLimit(startLimit.hz);
    m_windowControl->InitPresent(startPresent, startLimit.hz);

    // --cursor-mode: the request the run starts with, through the call a game makes, made HERE, before any layer attaches (the
    // layers are pushed after the app is built), so that it is an INITIAL request: whatever a layer asks for in OnAttach or later,
    // and whatever a script asks for, replaces it. It holds only while the window is focused and the host does not hold the
    // pointer (a hidden or unfocused window never has it).
    if (m_options.cursorModeGiven) {
        Input::SetCursorMode(m_options.cursorMode);
        SUPERSONIC_LOG_INFO("SupersonicApp")
            << "--cursor-mode: the run starts by asking for a "
            << (m_options.cursorMode == CursorMode::Normal ? "normal" : m_options.cursorMode == CursorMode::Hidden ? "hidden"
                                                                    : m_options.cursorMode == CursorMode::Locked ? "locked" : "confined")
            << " pointer. It takes hold only while the window is focused and the host (the editor between plays) does not hold the "
               "pointer, and a later request by the game or a script replaces it." << std::endl;
    }

    const GameRuntime::StartWindow start = GameRuntime::ResolveStartWindow(m_manifest, m_options);
    if (start.fullscreen) {
        m_windowControl->SetFullscreen(true);
        m_windowControl->ApplyPending();
        m_window->ResetResizedFlag();
    } else if (start.fitFraction > 0.0f &&
               m_windowControl->FitWindowToMonitor(start.fitFraction)) {
        // Opt-in (GameManifest::fitWindowToMonitor), by the same call a game
        // makes at run time, for the same reason fullscreen is entered here.
        m_windowControl->ApplyPending();
        m_window->ResetResizedFlag();
    }

    // The window is on screen from here, and nothing has read its messages yet:
    // Vulkan, the pipelines and the game's attach all come before the first
    // frame's poll. Read them between the stages (GameManifest::
    // pumpEventsDuringStartup), so a slow stage cannot make Windows call the
    // window "Not responding". What a pump raises before the swapchain exists
    // is settled just before it is made (settleWindowForSwapchain).
    pumpStartupEvents();

    auto requiredExtensions = m_window->GetRequiredExtensions();
    // Capture labels need VK_EXT_debug_utils on the instance, which is requested only when a game or a flag asks for it (or the
    // validation layers want it): see GameManifest::debugLabels for why it is not the default.
    m_vulkanContext = std::make_unique<VulkanContext>(requiredExtensions, m_options.vulkanOneZero,
                                                      m_manifest.debugLabels || m_options.debugLabels);
    pumpStartupEvents();

    VulkanDeviceOptions deviceOptions;
    deviceOptions.minimumMinor = GameRuntime::ResolveVulkanMinor(m_manifest);
    deviceOptions.compactSceneAllowed = m_manifest.compactSceneForOldGpus;
    deviceOptions.compactSceneAsked = m_options.compactScene;
    deviceOptions.instanceHasDebugUtils = m_vulkanContext->HasDebugUtils();
    m_vulkanDevice = std::make_unique<VulkanDevice>(m_vulkanContext->GetInstance(), m_vulkanContext->GetApiVersion(), *m_window,
                                                    deviceOptions);
    pumpStartupEvents();
    settleWindowForSwapchain();
    // Readable only for --screenshot-ui, the one thing that copies out of it.
    m_swapchain = std::make_unique<VulkanSwapchain>(*m_vulkanDevice, *m_window,
                                                    !m_options.screenshotUiPath.empty(), startPresent);
    if (!m_options.screenshotUiPath.empty() && !m_swapchain->IsReadable()) {
        SUPERSONIC_LOG_ERROR("SupersonicApp")
            << "--screenshot-ui: this surface cannot be read back, so no UI capture will be "
               "written. The run goes on; --screenshot, if given, is unaffected.";
    }
    pumpStartupEvents();
    // The editor's appearance, handed to the renderer rather than reached for
    // by it. This is the only line in the engine that decides what the UI looks
    // like, and it is in the application - which is where the editor is.
    m_renderer = std::make_unique<VulkanRenderer>(
        *m_vulkanDevice, *m_swapchain, *m_window,
        [](float dpiScale) {
            EditorFonts::Load(dpiScale);
            Theme::ApplyEngineDarkTheme(dpiScale);
        },
        GameRuntime::ResolveShadowMapSizes(m_manifest, m_options.shadowMapSun, m_options.shadowMapLamps),
        GameRuntime::ResolveShadowCasterBudget(m_manifest, m_options.shadowCasters ? &*m_options.shadowCasters : nullptr),
        "cache/pipeline_cache.bin", m_manifest.skinPaletteMatrices);
    // The pipelines are compiled below, one by one, by the driver: the longest
    // single wait of a cold start on a slow GPU. Cleared once they are built:
    // the hook captures this, and startup is over.
    if (m_manifest.pumpEventsDuringStartup) m_renderer->SetStartupPump([this] { pumpStartupEvents(); });
    pumpStartupEvents();

#if !SUPERSONIC_WINDOW_GLFW
    // The platform can take the window away at any time (WindowBackend.hpp),
    // and tells the window just before it does. The swapchain and surface go
    // with it; Run() builds them again on the next window.
    m_window->SetSurfaceLostCallback([this] {
        if (m_renderer) m_renderer->ReleaseSurface();
    });
#endif

    // GEOMETRY A GAME BUILT, reachable by the game that built it.
    //
    // MeshComponent::meshKey names geometry the game uploaded, and
    // MeshRegistry::Upload is public and documented for exactly that - "terrain
    // from a heightfield, fog, a debug overlay, a string of text as glyph
    // quads". But an EngineLayer is handed nothing except the registry, on
    // purpose: it "is not a subsystem of the engine, it is a peer". So no game
    // could reach the registry to put anything BEHIND a key, and since meshKey
    // resolves through Find with no cube fallback, naming one drew nothing at
    // all. A documented capability that no game could use.
    //
    // Published the way AudioSystem publishes its engine, and erased in the
    // destructor beside that one, before the renderer that owns it goes.
    // Live from here: m_meshRegistry is built in VulkanRenderer's constructor,
    // not in SetOffscreenRenderPass.
    m_registry.ctx().insert_or_assign<MeshRegistry*>(&m_renderer->GetMeshRegistry());

    // The decode cache (core/AssetPrefetch.hpp, card X4): off in a run that is captured or reproduced, on in one a person plays. Nothing asks it to decode until a game
    // calls SceneManager::Prepare (or AssetPrefetch directly), so switching it on changes no run that does not. The installers are what PrewarmStep calls: each asks the registry
    // that will hold the asset for it by its own Acquire or LoadClip, which takes the decoded entry. The texture one is TextureRegistry::Prewarm, which uploads a ready decode and, if the DEVICE refuses its size, leaves the picture to the consumer's own
    // Acquire (a prewarm does not know the consumer's fallback, which differs by slot, and a failure is cached against the key with it). Removed in the destructor, before the renderer that owns them goes.
    if (m_options.wantsPrefetch()) {
        AssetPrefetch& prefetch = AssetPrefetch::Get();
        prefetch.SetEnabled(true);
        prefetch.SetInstaller(PrefetchKind::Mesh, [this](const PrefetchEntryInfo& entry) { m_renderer->GetMeshRegistry().Acquire("", entry.path); });
        prefetch.SetInstaller(PrefetchKind::Texture, [this](const PrefetchEntryInfo& entry) { m_renderer->GetTextureRegistry().Prewarm(entry.path, entry.srgb); });
        prefetch.SetInstaller(PrefetchKind::Clip, [this](const PrefetchEntryInfo& entry) { m_audioEngine->LoadClip(entry.path); });
        // What a decode was read from, told to the watcher as soon as it is taken: an upload is frames before the swap, nothing names its path until then, and the watcher's first look would
        // adopt an edit made meanwhile. The sidecars are watched in the editor only, as the sweep does.
        if (m_manifest.assetWatching) WatchTakenDecodes(prefetch, m_assetWatcher, !m_manifest.isGame, m_manifest.assetWatchOverlays);
    }

    // A run a person watches loads an HDRI or a reflection probe in a job and swaps it in when it is done, lit as without it meanwhile; every other run draws
    // it from its first frame (LaunchOptions::loadsEnvironmentsInBackground). What a job bakes is kept in the player's data folder, so the next start reads it.
    if (m_options.loadsEnvironmentsInBackground()) {
        std::string why;
        const std::filesystem::path cache = UserDataFile(m_manifest.isGame ? m_manifest.title : "Supersonic Engine", "cache/ibl", &why);
        if (cache.empty()) SUPERSONIC_LOG_WARN("SupersonicApp") << "Baked environments are not kept: " << why << std::endl;
        m_renderer->SetEnvironmentLoading(VulkanRenderer::EnvironmentLoading::Background, cache);
        AssetPrefetch::Get().SetEnvironmentCacheFolder(cache);   // a bake SceneManager::Prepare asks for reads it too
    }

    // The editor's offscreen target registers a texture with the ImGui Vulkan
    // backend, so it must be created after the renderer has initialised it.
    //
    // The size it starts at comes first: the scene target's size chosen by how fast the GPU draws it (DynamicResolution.hpp)
    // starts the run at the scale the game's budget allows, and the target is CREATED at that size, so the first frame is
    // not a full-window one and no resize waits for the second. Never for a capture or a fixed-step run: their pictures must
    // reproduce, and a scale that follows the machine's speed would not (nor for a recording, a replay or a UI screenshot).
    // A FIXED scale (the floor equals the ceiling: a game's developer flag) is no controller at all, only a size, and
    // applies to a capture as well.
    float startScale = 1.0f;
    const bool fixedScale = m_manifest.dynamicResolution.minScale >= m_manifest.dynamicResolution.maxScale;
    if (m_manifest.dynamicResolution.enabled && (fixedScale || !m_options.reproducible())) {
        DynamicResolutionConfig resolution = m_manifest.dynamicResolution;
        const double windowPixels = static_cast<double>(m_swapchain->GetExtent().width) * m_swapchain->GetExtent().height;
        if (resolution.startMaxPixels > 0 && windowPixels > resolution.startMaxPixels) {
            resolution.startScale = std::min(
                resolution.startScale, static_cast<float>(std::sqrt(resolution.startMaxPixels / windowPixels)));
        }
        // E47: a floor in pixels (opt-in), worked out for the window as it is now and again when its height changes.
        m_declaredResolution = resolution;
        m_floorWindowHeight = m_swapchain->GetExtent().height;
        resolution = DynamicResolution::ForWindow(m_declaredResolution, m_floorWindowHeight);
        m_dynamicResolution = std::make_unique<DynamicResolution>(resolution);
        // E47: a loop the display paces cannot show room, so the relaxed rise (opt-in) is for the unpaced ones.
        const std::string& presentMode = m_swapchain->PresentModeName();
        m_dynamicResolution->SetLoopPaced(presentMode == "Fifo" || presentMode == "FifoRelaxed");
        m_resolutionConfig = resolution;
        startScale = m_dynamicResolution->Scale();
        m_controllerStartScale = startScale;
        // E50 (opt-in): the tiers are named only where they are in force, so a game that asked for none logs what it always did.
        const std::string tierNote =
            m_dynamicResolution->Tiered()
                ? ", " + std::to_string(std::lround(resolution.lowTierFps)) + " fps tier below " +
                      std::to_string(resolution.qualityTargetHeight) + " lines (" +
                      std::to_string(std::lround(m_dynamicResolution->QualityScale() * 100.0f)) + "% of the window)"
                : std::string();
        SUPERSONIC_LOG_INFO("SupersonicApp") << "Dynamic resolution: starts at " << startScale
                                             << " of the window (target " << m_manifest.dynamicResolution.targetFps
                                             << " fps, floor " << m_resolutionConfig.minScale << ", " << presentMode
                                             << (m_dynamicResolution->LoopPaced() ? ", paced by the display" : "")
                                             << (resolution.relaxedRise && !m_dynamicResolution->LoopPaced() ? ", relaxed rise" : "")
                                             << tierNote << ").";
    }
    m_renderScaleControl.Publish(m_dynamicResolution != nullptr, startScale);
    // Said before any layer is attached, so that a game's saved pick can be asked for as it starts. Here and not where the limiter
    // is started above: the present mode is the swapchain's.
    m_frameRateControl.Step(m_options, m_limiter, m_swapchain->PresentModeName());
    followFrameCap(false);
    if (m_manifest.perfOverlay || m_manifest.perfLogSeconds > 0.0f) {
        PerfOverlay::Settings perf;
        perf.overlay = m_manifest.perfOverlay;
        perf.logSeconds = m_manifest.perfLogSeconds;
        m_perf = std::make_unique<PerfOverlay>(perf);
        const vk::PhysicalDeviceProperties gpu = m_vulkanDevice->GetPhysicalDevice().getProperties();
        m_perfEnv.gpu = std::string(gpu.deviceName.data()) + ", Vulkan " + std::to_string(VK_API_VERSION_MAJOR(gpu.apiVersion)) +
                        "." + std::to_string(VK_API_VERSION_MINOR(gpu.apiVersion)) + "." +
                        std::to_string(VK_API_VERSION_PATCH(gpu.apiVersion));
#if defined(__ANDROID__)
        m_perfEnv.device = Android::DeviceSummary();
#endif
    }
    m_editorLayer = std::make_unique<EditorLayer>();
    m_editorLayer->Init(*m_vulkanDevice,
                        EditorLayer::ScaledExtent(static_cast<float>(m_swapchain->GetExtent().width), startScale),
                        EditorLayer::ScaledExtent(static_cast<float>(m_swapchain->GetExtent().height), startScale),
                        static_cast<vk::SampleCountFlagBits>(GameRuntime::ResolveSceneSamples(m_manifest)));
    m_editorLayer->SetRenderScale(startScale);
    pumpStartupEvents();

    // The scene pipeline targets the editor's offscreen render pass.
    // Before the first resize, so the bloom chain is rebuilt from the cache
    // rather than from SPIR-V. Dragging the viewport edge previously destroyed
    // and recompiled three pipelines per resize, reading four .spv files off
    // disk each time, while the renderer's own cache sat unused.
    m_editorLayer->GetOffscreen().SetPipelineCache(m_renderer->GetPipelineCache());

    m_renderer->SetSpritesOnlyScenePipelines(m_manifest.spritesOnlyScenePipelines);
    // Labels wherever the instance has the extension (the validation layers want it as well, so a validated run labels every
    // pass; that the regions nest is counted by test_gpupass, not by the layers); the timers only when asked, and only on a
    // device that can stamp.
    m_renderer->SetDebugLabels(m_vulkanContext->HasDebugUtils());
    m_gpuTimersAsked = m_manifest.gpuTimers || m_options.gpuTimers;
    if (m_gpuTimersAsked) m_renderer->SetGpuTimers(true);
    m_renderer->SetOffscreenRenderPass(m_editorLayer->GetOffscreen().GetRenderPass(),
                                       m_editorLayer->GetOffscreen().GetSampleCount());
    // The screen overlay on the window, for a game that asked (GameManifest::screenOverlayPlacement): its pipeline is
    // compiled here, while the start still reads the window's events, and the game view places the callback that draws it.
    // A game that did not ask gets neither, and every frame records what it always did.
    if (m_manifest.screenOverlayPlacement != ScreenOverlay::Placement::Picture) {
        m_renderer->SetScreenOverlayPlacement(m_manifest.screenOverlayPlacement);
        m_editorLayer->SetWindowOverlayHook(m_manifest.screenOverlayPlacement, &VulkanRenderer::WindowOverlayCallback,
                                            &VulkanRenderer::WindowOverlayReady, m_renderer.get());
        SUPERSONIC_LOG_INFO("SupersonicApp")
            << "Screen overlay: on the window at its own resolution"
            << (m_manifest.screenOverlayPlacement == ScreenOverlay::Placement::WindowWhenScaled
                    ? " while the picture is scaled, in the picture otherwise."
                    : ", whatever the picture's size.");
    }
    m_renderer->SetStartupPump({});
    SUPERSONIC_LOG_INFO("SupersonicApp") << "Renderer ready.";
    pumpStartupEvents();

    m_editorLayer->SetGameMode(m_manifest.isGame);
    m_editorLayer->SetSceneManager(&m_sceneManager);
    m_editorLayer->SetAssetWatcher(&m_assetWatcher);

    // The same answer, given to the renderer. Without it the scene pass drew
    // the editor's ground grid into a shipped game.
    m_renderer->SetEditorOverlaysVisible(!m_manifest.isGame);

    // Prefabs. Meshes and textures are watched from the components that name them (the sweep); a prefab is named by nobody - it is dragged in from the
    // content browser - so there is no component to sweep, and the folder is watched instead (S31): every prefab in it now, and every one made or
    // copied in while the editor runs, which the scan at startup this replaces could not see. The folder is one look every interval and is listed only
    // when its time or size moves (core/AssetWatcher.hpp). A prefab found this way fires nothing: nothing has cached it.
    {
        const size_t watched = m_assetWatcher.WatchDirectory("assets/prefabs", ".prefab");
        if (watched > 0) {
            SUPERSONIC_LOG_INFO("AssetWatcher") << "Watching " << watched << " prefab(s) for changes.";
        }
    }

    // Art hot reload. The plugin has been watched since hot reload shipped;
    // textures and meshes could not be, because nothing could un-cache them.
    // One function for both ways a file changes: the watcher saw it change on disk, or the editor's Texture Import panel rewrote the .meta
    // beside a texture (S15; the .meta is not watched in a game, and the texture's own bytes did not change). Either way the caches forget the
    // path and the next draw reads the file, and its .meta, again.
    //
    // WHICH owners hear about a path, and in what order, is core/AssetReload.cpp's (S31), tested with fakes; what each owner does with it is
    // here, over the real ones. A local class of the constructor: it sees the same private members the constructor does.
    class ReloadTargets final : public AssetReload::Targets {
    public:
        explicit ReloadTargets(SupersonicApp& app) : m_app(app) {}

        // An input map open in the editor's panel: the panel decides (a clean copy reloads, an edited one is kept and says so).
        void NotifyEditor(const std::string& path) override {
            if (m_app.m_editorLayer) m_app.m_editorLayer->NotifyAssetChanged(path);
        }
        bool InvalidateTexture(const std::string& path) override {
            return m_app.m_renderer && m_app.m_renderer->GetTextureRegistry().Invalidate(path);
        }
        bool InvalidateMesh(const std::string& key) override {
            return m_app.m_renderer && m_app.m_renderer->GetMeshRegistry().Invalidate(key);
        }
        // A HUD image by path (S13): forget the picture and the failure alike, so the next draw reads the file and its .meta again.
        bool InvalidateUIImage(const std::string& path) override {
            return m_app.m_renderer && m_app.m_renderer->GetUIImageStore().Invalidate(path);
        }
        // The scene's HDRI and the probes' (S31): a slot built from the file is built again by the next frame that draws. The convolution is seconds
        // of work and is timed in the log by the renderer.
        bool InvalidateEnvironment(const std::string& path) override {
            return m_app.m_renderer && m_app.m_renderer->InvalidateEnvironment(path);
        }
        // Materials re-read in place, keeping their id. MaterialSystem::Sync
        // copies the asset onto every component that names it EVERY frame, so
        // re-reading the asset is the whole reload - there is nothing else to
        // notify, and an entity picks the change up on the next frame whether
        // or not it was visible when the file changed.
        bool ReloadMaterial(const std::string& path) override {
            return m_app.m_materialLibrary && m_app.m_materialLibrary->Reload(path);
        }
        // Rigs and clips live in the same .gltf/.glb as the mesh, which is
        // already watched - so this path was already arriving here every time
        // an animator re-exported, and being used to invalidate the GPU mesh
        // and nothing else. The skeleton and the clips parsed the first time
        // the file was seen were kept for the life of the session.
        bool ReloadAnimation(const std::string& path) override {
            return m_app.m_animationLibrary && m_app.m_animationLibrary->Reload(path);
        }
        // Audio is the one that cannot simply drop a cache entry: a voice reads
        // the clip's samples from an audio thread, so the clip has to stop
        // being played before it stops existing.
        bool ReloadAudio(const std::string& path) override {
            return m_app.m_audioEngine && AudioSystem::ReloadClip(m_app.m_registry, *m_app.m_audioEngine, path) > 0;
        }
        // And the COLLISION shape built from that model. Re-uploading the mesh
        // moves what you see and leaves what you hit where it was, which is the
        // worst way for this to be half-done: the object looks edited and
        // behaves as though it is not, and nothing says which of the two is
        // lying.
        bool InvalidateHull(const std::string& path) override {
            return ConvexHullCache::For(m_app.m_registry).Invalidate(path) > 0;
        }
        // And the terrain read from a heightmap picture or raw file (S25): the decoded picture and the grids made from it go, and the next step that asks
        // reads the file again. Between steps, like the hull's, so no gather holds a grid it is about to lose.
        bool InvalidateHeightmap(const std::string& path) override {
            return HeightfieldCache::For(m_app.m_registry).Invalidate(path) > 0;
        }
        // And the triangles a mesh collider was built from (HP11), for the same reason.
        bool InvalidateMeshCollider(const std::string& path) override {
            return MeshColliderCache::For(m_app.m_registry).Invalidate(path) > 0;
        }
        // An animation graph the run has read (HP13) is read again; one that no longer parses keeps the graph it had, and the log names the line.
        bool ReloadAnimationGraph(const std::string& path) override {
            if (AnimationGraphLibrary::Find(m_app.m_registry) == nullptr) return false;
            return AnimationGraphLibrary::For(m_app.m_registry).ReloadIfAsked(path);
        }
        // A ragdoll definition the run has read (HP8) is read again.
        bool ReloadRagdoll(const std::string& path) override {
            if (m_app.m_registry.ctx().find<RagdollLibrary>() == nullptr) return false;
            return RagdollLibrary::For(m_app.m_registry).ReloadIfAsked(path);
        }
        // A data asset a game has read (HU16) is read again in place; one that no longer parses keeps what it had.
        bool ReloadData(const std::string& path) override {
            DataAssetRegistry* data = DataAssetRegistry::Find(m_app.m_registry);
            return data != nullptr && data->Reload(path);
        }
        // A weapon's own surface table (HP9, HP14) the effects world has read is read again by the next hit.
        bool ReloadSurfaceTable(const std::string& path) override {
            EffectsWorld* effects = EffectsWorld::Find(m_app.m_registry);
            return effects != nullptr && effects->ReloadTable(path);
        }
        // Prefabs are parsed once and kept, so a prefab edited on disk would
        // otherwise keep spawning the version the editor first read. Cheap
        // enough to do unconditionally: the cache is small and a path that is
        // not a prefab simply is not in it.
        void ClearPrefabCache() override { PrefabSerializer::ClearCache(); }

    private:
        SupersonicApp& m_app;
    };
    auto reloadAsset = [this](const std::string& path) {
        ReloadTargets targets(*this);
        if (AssetReload::Dispatch(path, targets).reloaded) {
            // RenderSystem re-resolves every renderable each frame, so dropping
            // the cache entry is the whole reload - the next SyncResources
            // re-reads the file and hands back a fresh id.
            SUPERSONIC_LOG_INFO("AssetWatcher") << path << " changed on disk; reloading.";
        }
    };
    // What the watcher calls: the same reload, and in the editor what the open scene's own file changing means. A game watches no scene file.
    m_assetWatcher.SetCallback([this, reloadAsset](const std::string& path) {
        reloadAsset(path);
        if (m_manifest.isGame) return;
        const std::string& open = m_sceneManager.CurrentPath();
        OpenSceneChange change = DecideOpenSceneChange(path, open, m_sceneManager.IsDirty(), !m_playMode.IsEditing());
        // The dirty flag lags the edits (the undo check runs every eighth frame and not while a drag is in flight), so a clean answer is asked of the editor before the file is
        // read over the scene. Only here, where the answer decides something: the question serialises the scene.
        if (change == OpenSceneChange::Reload && m_editorLayer && m_editorLayer->HasUnsavedEdits(m_registry)) change = OpenSceneChange::KeptBecauseEdited;
        if (change == OpenSceneChange::Ignore) return;
        // The words, and whether the editor's status line may carry them, are AnnounceOpenSceneChange's: a playing scene's answer is the log's alone, because
        // the line moves the viewport and this is a wall-clock event (see its comment).
        const OpenSceneAnnouncement said = AnnounceOpenSceneChange(change, open);
        if (said.warn) SUPERSONIC_LOG_WARN("AssetWatcher") << said.log;
        else SUPERSONIC_LOG_INFO("AssetWatcher") << said.log;
        // The load is queued and runs where every load runs (SimulationDriver::ApplyPendingSceneLoad), with the selection and the undo stack
        // reset as for any other load: they describe the scene that was open.
        if (change == OpenSceneChange::Reload) m_sceneManager.RequestLoad(open);
        if (m_editorLayer && !said.statusLine.empty()) m_editorLayer->SetStatus(said.statusLine, said.statusIsError);
    });
    // The editor's own saves of the open scene are not somebody else's edits (SceneManager tells whoever asks, once the write succeeded).
    if (!m_manifest.isGame) m_sceneManager.SetSavedHook([this](const std::string& path) { m_assetWatcher.Acknowledge(path); });
    // The Texture Import panel rewrites a picture's .meta, which the editor watches: its own write is acknowledged after the reload it asks for.
    if (m_editorLayer) m_editorLayer->SetAssetReloadHook(AssetReload::AfterTheEnginesOwnMetaWrite(m_assetWatcher, reloadAsset));

    // The contact tracker and the scene manager, published through the registry
    // context for the layers and the script ABI (SimulationDriver::PublishContext,
    // where the two statements and the reason for each now live: HU17, C5). Here,
    // at the place the first of them stood, so that neither is published at a
    // moment it was not.
    m_driver.PublishContext();

    // And the window, for the same reason again: a layer cannot reach the
    // Window, deliberately, so the options screen of a game had nothing to call
    // for "Fullscreen" or a resolution. As the base class, so a game sees the
    // requests and the queries and not the applying, which is the frame's job.
    m_registry.ctx().insert_or_assign<WindowControl*>(
        static_cast<WindowControl*>(m_windowControl.get()));

    // And how many frames a second to draw at most, by the other name (FrameRateControl.hpp).
    m_registry.ctx().insert_or_assign<FrameRateControl*>(&m_frameRateControl);

    // And the size of the scene target, for a game's options screen (RenderScaleControl.hpp).
    m_registry.ctx().insert_or_assign<RenderScaleControl*>(&m_renderScaleControl);
    // And what is resident: a game asks for a trim or a report here (ResourceControl.hpp).
    m_registry.ctx().insert_or_assign<ResourceControl*>(&m_resourceControl);
    // And its shadows' quality (ShadowQualityControl.hpp), which lives here so that a player's choice outlasts a scene load.
    m_shadowQualityControl.Publish(m_renderer->GetShadowMapSizes());
    m_shadowQualityControl.PublishBudget(m_renderer->GetShadowCasterBudget());
    m_registry.ctx().insert_or_assign<ShadowQualityControl*>(&m_shadowQualityControl);
    // And the request for the scene's depth as a texture (SceneDepthControl.hpp): per frame, taken by the renderer.
    m_registry.ctx().insert_or_assign<SceneDepthControl*>(&m_sceneDepthControl);

    // Stable entity ids (core/EntityIds.hpp), for every registry the app runs: the editor's
    // and a packaged game's alike. Putting the registry in use is what makes a scene load, a
    // prefab, a queued spawn and every editor creation path give an entity an id, and what
    // makes the state hash seed those entities by id rather than by the slot they landed in.
    // With nothing handed out yet this changes no hash and no file; the first scene the app
    // loads is numbered, so the hash of any scene the app loads moves once (UPGRADING.md).
    // Entities a game creates with a bare registry.create() get no id: the engine does not
    // mint behind a game's back, and EntityIds::Assign is the explicit call.
    EntityIds::Attach(m_registry);

    // The two registries a game has to reach, and only those two.
    //
    // NOT the renderer. A game does not need to drive a frame - the engine does
    // that - but it does need to put geometry and pixels into one, and until
    // this line there was no way to. MeshRegistry::Replace and
    // TextureRegistry::ReplaceRGBA are public and documented for exactly this
    // use, and a layer could not see either of them: m_renderer is a private
    // unique_ptr on a class a game never holds.
    //
    // Anything that generates its world rather than loading it needs this.
    // Terrain built from a heightfield is a mesh nobody exported; fog of war is
    // a texture that changes every few frames; a minimap is both. Each was
    // blocked outright, not made awkward.
    //
    // Published after the renderer is constructed, which it is - the renderer is
    // built well above this, and these are references into it rather than copies
    // of it, so the lifetime is the renderer's and it outlives the registry.
    // The world-space shape layer, for the same reason: a game's effects are
    // emitted from a layer, and the renderer consumes and clears them once a
    // frame. Published as a pointer into a member the app owns, because an
    // immediate buffer must survive a scene load that clears the registry.
    m_registry.ctx().insert_or_assign<WorldShapes*>(&m_worldShapes);
    // The physics debug view (core/DebugDraw.hpp): what to draw, from the launch flags, and what the last emission drew. In the
    // context and not in a scene, a RenderSettings or a PhysicsSettings: a scene must not be able to ship with debug lines on,
    // and the state hash must not see a view option. The context survives a scene load.
    {
        DebugDrawSettings debugView;
        debugView.colliders = m_options.debugDrawColliders;
        debugView.joints = m_options.debugDrawJoints;
        debugView.contacts = m_options.debugDrawContacts;
        debugView.hitboxes = m_options.debugDrawHitboxes;
        debugView.ai = m_options.debugDrawAi;
        m_registry.ctx().insert_or_assign<DebugDrawSettings>(std::move(debugView));
        m_registry.ctx().insert_or_assign<DebugDrawStats>(DebugDrawStats{});
        // What a script draws (ABI 14.19, core/ScriptDebugBlock.hpp): published here and nowhere else, so a run with no window draws none.
        m_registry.ctx().insert_or_assign<DebugTickLayer>(DebugTickLayer{});
    }
    // And the screen overlay: a HUD drawn over the finished image in display
    // values, consumed and cleared by the renderer the same way.
    m_registry.ctx().insert_or_assign<ScreenOverlay*>(&m_screenOverlay);

    m_registry.ctx().insert_or_assign<UIImageStore*>(&m_renderer->GetUIImageStore());
    m_cursorDevice = std::make_unique<AppCursorDevice>(*m_window, m_renderer->GetUIImageStore());
    // And the same store as a function, for UISystem: an image named by PATH (UIImageComponent::path) is asked of this, so UISystem never names the
    // renderer's class (a headless program links UISystem and must not link a Vulkan object), and a suite can publish a fake. The store is the
    // renderer's and outlives every scene load, like the pointer above.
    m_registry.ctx().insert_or_assign<UIImageResolver>(m_renderer->GetUIImageStore().Resolver());
    m_registry.ctx().insert_or_assign<MeshRegistry*>(&m_renderer->GetMeshRegistry());
    m_registry.ctx().insert_or_assign<TextureRegistry*>(&m_renderer->GetTextureRegistry());

    // Last frame's render counters, published the same way and for the same
    // reason: they were visible to the editor's statistics panel and to nothing
    // else, so a GAME could not tell whether the frame it just drew had culled
    // or dropped anything. A game that has to explain why something did not
    // appear on screen needs exactly that, and the editor is not available to
    // it. A pointer into a member the renderer owns, which outlives any scene
    // load that clears the registry.
    m_registry.ctx().insert_or_assign<const RenderSystem::Stats*>(&m_renderer->GetRenderStats());
    // And the GPU's own times, beside it: valid only on a frame whose timestamp read came back (GameManifest::gpuTimers), so a
    // game checks `valid` before it uses a number, and a game that never asked sees one that is never valid. A pointer into a
    // member the renderer owns, like the Stats.
    m_registry.ctx().insert_or_assign<const GpuTimings*>(&m_renderer->GetGpuTimings());

    // What the simulation's systems did, in quantities (core/SimCounts.hpp). Put in only where somebody reads it: a --frames
    // run prints it as the [Sim] block, and the editor's statistics panel shows its physics rows. A shipped game that asked for
    // neither pays one context lookup per system per call and nothing else. A game or a test that emplaced its own keeps it.
    if ((m_options.maxFrames > 0 || !m_manifest.isGame) && !m_registry.ctx().contains<SimCounts>()) {
        m_registry.ctx().emplace<SimCounts>();
    }

    // Asset identities, before the first scene is read.
    //
    // A SCAN, not an import: this reads the sidecars that are already there and
    // writes nothing. A project that has never been imported scans to nothing,
    // every reference resolves by its path exactly as it always did, and the
    // only difference is a count. `--import-assets` is what mints.
    {
        const auto scanned = AssetDatabase::Instance().Scan("assets");
        if (scanned.ok) {
            SUPERSONIC_LOG_INFO("AssetDatabase")
                << "Assets: " << scanned.identified << " with an identity, "
                << scanned.unidentified << " without"
                << (scanned.orphaned > 0
                        ? ", " + std::to_string(scanned.orphaned) +
                              " orphaned sidecar(s) - run --import-assets to recover them"
                        : std::string())
                << "." << std::endl;
        }
    }
    pumpStartupEvents();

    // The demo scene is the EDITOR's starting point, and a game has its own.
    // Building it for one meant a game opened with a camera, a sun and eleven
    // props it never asked for, sitting in front of whatever it built itself.
    if (!m_manifest.isGame) initECS();

    // --scene wins over the manifest, and applies in the editor too: a smoke
    // test is only worth running against the scene you want to smoke test.
    const std::string startupScene =
        m_options.scenePath.empty() ? m_manifest.startupScene : m_options.scenePath;

    // The scene load, its log lines, the manager adopting it and Play, which numbers whatever has no id and takes the snapshot Stop restores
    // (core/StartupWorld.hpp: HU17, C5, moved word for word out of this constructor). What it returns is ignored, as it always was: a scene that
    // did not load is logged ("Falling back to the built-in scene") and the start goes on. EntityIds::Attach above is BEFORE it on purpose.
    LoadStartupWorld(m_registry, m_sceneManager, m_playMode, startupScene, m_manifest.isGame || !m_options.scenePath.empty());
    UISystem::PrefetchImages(m_registry);   // S13: the first scene's pictures are read now and not on the first frame that draws them

    // False only for a replay file that did not load, which the session has logged and which leaves the run a plain one.
    m_recordingSession.SetStateDump(m_options.stateDumpPath, m_options.stateDumpTick);
    m_recordingSession.SetRecordLimit(m_options.recordLimit);
    m_recordingSession.SetUp(m_registry, {m_options.replayPath, m_options.recordPath}, startupScene);
}

void SupersonicApp::PushLayer(std::unique_ptr<EngineLayer> layer) {
    if (!layer) return;
    const char* rawName = layer->Name();
    const std::string name = rawName != nullptr ? rawName : "";
    pumpStartupEvents();
    // A close asked for while the start was being made, which the pumps are
    // what let be heard: the game's world is not built for a window that is
    // going, and Run, finding it closed, ends at once.
    if (m_manifest.pumpEventsDuringStartup && !m_running && m_window && m_window->ShouldClose()) {
        SUPERSONIC_LOG_INFO("SupersonicApp") << "The window was closed during startup; layer '" << name
                                             << "' is not attached.";
        return;
    }
    SUPERSONIC_LOG_INFO("SupersonicApp") << "Attached layer '" << name << "'.";
    m_layers.Push(std::move(layer), m_registry);
    // After OnAttach, which the line above is logged before: with the times the
    // log can carry (Log::SetElapsedTimestamps), the gap between the two is what
    // the game spent building its world.
    SUPERSONIC_LOG_INFO("SupersonicApp") << "Layer '" << name << "' is ready.";
    pumpStartupEvents();
}

void SupersonicApp::pumpStartupEvents() {
#if SUPERSONIC_WINDOW_GLFW
    // Only a desktop window, only when the game asked, and only until Run
    // begins: a phone's PollEvents blocks while the app is in the background
    // (Window.hpp), which a stage of the start is not the place to wait in, and
    // a layer pushed once the frame loop runs must not read events mid-frame.
    if (m_manifest.pumpEventsDuringStartup && !m_running && m_window) m_window->PollEvents();
#endif
}

// The pumps can deliver what the start never used to read before its
// swapchain existed: a minimise, or the loss of focus that iconifies a
// fullscreen window (GLFW_AUTO_ICONIFY). A swapchain cannot be made on a window
// of no size, so wait it out as RecreateSwapchain does at run time; unless a
// close was asked for, when the window is restored so that a swapchain can be
// made and Run ends at once. And what the pumps raised on the resized flag is
// not news to a swapchain not yet made (the reason for the resets above).
void SupersonicApp::settleWindowForSwapchain() {
#if SUPERSONIC_WINDOW_GLFW
    if (!m_manifest.pumpEventsDuringStartup || !m_window) return;
    GLFWwindow* native = m_window->GetNativeWindow();
    int width = 0;
    int height = 0;
    glfwGetFramebufferSize(native, &width, &height);
    while ((width == 0 || height == 0) && !m_window->ShouldClose()) {
        glfwWaitEvents();
        glfwGetFramebufferSize(native, &width, &height);
    }
    if (width == 0 || height == 0) glfwRestoreWindow(native);
    m_window->ResetResizedFlag();
#endif
}

SupersonicApp::JobSystemLifetime::~JobSystemLifetime() {
    JobSystem::Shutdown();
}

SupersonicApp::~SupersonicApp() {
    // First, and before the registry is destroyed: a layer holding entity
    // handles can still use them in OnDetach, and one detached afterwards
    // could not.
    m_layers.Clear(&m_registry);

    // A pad this process set shaking is told to stop, once; one it never commanded is left to whoever is (S12).
    Input::StopRumble(-1);
    PumpRumble();

    SUPERSONIC_LOG_INFO("SupersonicApp") << "Shutting down Engine Subsystems in reverse order..." << std::endl;

    // Not allowed to throw: this runs after a throw from PushLayer, OnAttach or Run has unwound to here (a
    // throw from the constructor skips it), and a device that was lost (the likeliest reason for a failure
    // that late) makes waitIdle throw - out of a destructor during unwinding that is std::terminate, a
    // crash before the game's message about the failure is shown.
    if (m_vulkanDevice && m_vulkanDevice->GetDevice()) {
        try {
            m_vulkanDevice->GetDevice().waitIdle();
        } catch (const std::exception& error) {
            SUPERSONIC_LOG_ERROR("SupersonicApp") << "Waiting for the GPU to idle failed at shutdown: " << error.what();
        }
    }

    // Clearing fires the destruction hook, which stops any voice still playing.
    m_registry.clear();
    AudioSystem::Detach(m_registry);

    // BEFORE m_renderer.reset() below, which owns it. A registry outliving the
    // renderer while still holding a MeshRegistry* is a dangling pointer in a
    // context anything can ask for - worse than the gap this closes.
    m_registry.ctx().erase<MeshRegistry*>();

    // The decode cache's installers hold this app: gone before the renderer and the audio engine they call, and the cache emptied and off, so a second app in this process (a
    // test, an editor restart) starts from none. A worker still decoding finishes into an entry nobody holds.
    {
        AssetPrefetch& prefetch = AssetPrefetch::Get();
        prefetch.SetInstaller(PrefetchKind::Mesh, nullptr);
        prefetch.SetInstaller(PrefetchKind::Texture, nullptr);
        prefetch.SetInstaller(PrefetchKind::Clip, nullptr);
        prefetch.SetTakenHook(nullptr);   // holds the app's watcher
        prefetch.SetEnabled(false);
        prefetch.Clear();
    }

    // The same, for the window control and the window it holds a reference
    // to, both of which go below.
    m_registry.ctx().erase<WindowControl*>();
    m_registry.ctx().erase<FrameRateControl*>();
    m_registry.ctx().erase<RenderScaleControl*>();
    m_registry.ctx().erase<ResourceControl*>();
    m_registry.ctx().erase<ShadowQualityControl*>();
    m_registry.ctx().erase<SceneDepthControl*>();

    // The custom cursors first, while the window and the renderer's images are still there.
    if (m_cursorDevice) {
        m_cursorDriver.Release(*m_cursorDevice);
        m_cursorDevice.reset();
    }

    // Order matters: the editor frees an ImGui descriptor set, which must
    // happen before ImGui_ImplVulkan_Shutdown runs in ~VulkanRenderer.
    if (m_editorLayer) {
        m_editorLayer->Shutdown();
        m_editorLayer.reset();
    }

    m_renderer.reset();
    m_swapchain.reset();
    m_vulkanDevice.reset();
    m_vulkanContext.reset();
    m_windowControl.reset();
    m_window.reset();
    m_audioEngine.reset();
    m_registry.ctx().erase<const AnimationLibrary*>();
    m_registry.ctx().erase<AnimationLibrary*>();
    m_animationLibrary.reset();
    m_materialLibrary.reset();

    // Last: a worker holding a reference to anything above would otherwise
    // outlive it. Shutdown drains outstanding work before joining.
    JobSystem::Shutdown();
}

void SupersonicApp::initECS() {
    SUPERSONIC_LOG_INFO("SupersonicApp") << "Initializing EnTT 3D Entities, Components & Lighting..." << std::endl;

    // Tagged, so it does not show up in the hierarchy as an anonymous
    // "Entity 0" that can be deleted without realising it is the camera.
    auto cameraEntity = m_registry.create();
    m_registry.emplace<TagComponent>(cameraEntity, "Main Camera");
    m_registry.emplace<TransformComponent>(cameraEntity, glm::vec3(0.6f, 2.6f, 9.5f));
    auto& camera = m_registry.emplace<CameraComponent>(cameraEntity);
    camera.fov = 50.0f;
    camera.aspect = 1280.0f / 720.0f;
    camera.position = glm::vec3(0.6f, 2.6f, 9.5f);
    camera.yaw = -92.0f;
    camera.pitch = -12.0f;
    // Stated rather than left to the component default, so the scene says which
    // camera play mode renders through instead of it falling out of pool order.
    camera.isPrimary = true;
    camera.updateCameraVectors();

    auto lightEntity = m_registry.create();
    m_registry.emplace<TagComponent>(lightEntity, "Sun (Directional)");
    m_registry.emplace<TransformComponent>(lightEntity);
    auto& light = m_registry.emplace<LightComponent>(lightEntity);
    light.type = static_cast<int>(LightType::Directional);
    light.direction = glm::normalize(glm::vec3(0.55f, 1.0f, 0.42f));
    light.color = glm::vec3(1.0f, 0.96f, 0.88f);
    light.intensity = 1.6f;
    // Hemispheric: a cool sky above, a warmer bounce off the ground below.
    // A single flat term lit the underside of everything exactly as brightly
    // and as blue as its top.
    light.ambient = glm::vec3(0.055f, 0.065f, 0.09f);
    light.ambientGround = glm::vec3(0.06f, 0.05f, 0.04f);
    light.castsShadow = true;

    // Two point lights, to exercise the multi-light path the single hardcoded
    // direction in the old shader could not express.
    auto pointA = m_registry.create();
    m_registry.emplace<TagComponent>(pointA, "Point Light (Warm)");
    m_registry.emplace<TransformComponent>(pointA, glm::vec3(-3.2f, 1.6f, 2.0f));
    auto& lightA = m_registry.emplace<LightComponent>(pointA);
    lightA.type = static_cast<int>(LightType::Point);
    lightA.color = glm::vec3(1.0f, 0.55f, 0.25f);
    lightA.intensity = 2.2f;
    lightA.range = 14.0f;

    auto pointB = m_registry.create();
    m_registry.emplace<TagComponent>(pointB, "Point Light (Cool)");
    m_registry.emplace<TransformComponent>(pointB, glm::vec3(3.4f, 1.4f, 2.2f));
    auto& lightB = m_registry.emplace<LightComponent>(pointB);
    lightB.type = static_cast<int>(LightType::Point);
    lightB.color = glm::vec3(0.30f, 0.55f, 1.0f);
    lightB.intensity = 2.2f;
    lightB.range = 14.0f;

    // A spot light over the platform, aimed down and slightly forward. The
    // engine had no way to aim a light at all before this: a torch, a street
    // lamp or a stage light was a point light that lit the whole room.
    auto spot = m_registry.create();
    m_registry.emplace<TagComponent>(spot, "Spot Light");
    m_registry.emplace<TransformComponent>(spot, glm::vec3(0.4f, 5.4f, 2.6f));
    auto& spotLight = m_registry.emplace<LightComponent>(spot);
    spotLight.type = static_cast<int>(LightType::Spot);
    spotLight.direction = glm::normalize(glm::vec3(0.0f, -1.0f, -0.35f));
    spotLight.color = glm::vec3(1.0f, 0.93f, 0.78f);
    spotLight.intensity = 14.0f;
    spotLight.range = 22.0f;
    spotLight.innerAngle = glm::radians(16.0f);
    spotLight.outerAngle = glm::radians(26.0f);
    spotLight.castsShadow = true;

    // Ground plane. Without a receiver there is nothing for the shadow map to
    // fall on - the grid is a shader overlay, not geometry. It is also the
    // scene's floor, now that there is no unconditional one: everything that
    // falls in this scene falls onto a collider that exists.
    auto ground = m_registry.create();
    m_registry.emplace<TagComponent>(ground, "Ground");
    auto& groundTransform = m_registry.emplace<TransformComponent>(ground, glm::vec3(0.0f, 0.0f, 0.0f));
    groundTransform.scale = glm::vec3(40.0f, 1.0f, 40.0f);
    m_registry.emplace<MeshComponent>(ground, "Plane", "", 0u, 0u);
    auto& groundMat = m_registry.emplace<MaterialComponent>(ground);
    // Through a shared asset rather than inline values, so the sample scene
    // exercises the path and the material is editable from the browser.
    groundMat.materialPath = "assets/materials/TiledFloor.material";
    groundMat.albedoTexturePath = "assets/textures/floor_tiles.png";
    groundMat.normalTexturePath = "assets/textures/tiles_normal.png";
    groundMat.roughness = 0.72f;
    groundMat.metallic = 0.0f;
    auto& groundRenderable = m_registry.emplace<RenderableComponent>(ground);
    // A demo-scene choice, not a rule: this plane is only ever a receiver, so
    // excluding it from the depth pass costs nothing. Geometry that should cast
    // onto other geometry must leave castsShadow on - front-face culling in the
    // shadow pass is what handles self-shadowing acne in general.
    groundRenderable.castsShadow = false;

    // A slab UNDER the visible surface: the mesh is a flat plane with no
    // thickness, and a collider with a zero half extent is a degenerate box the
    // narrowphase cannot separate anything from. Half a unit down and half a
    // unit thick puts its top face exactly on the plane, where the eye expects
    // the floor to be, and leaves something solid behind it.
    auto& groundCollider = m_registry.emplace<BoxColliderComponent>(ground);
    groundCollider.center = glm::vec3(0.0f, -0.5f, 0.0f);

    auto mainCube = m_registry.create();
    m_registry.emplace<TagComponent>(mainCube, "Textured Cube");
    m_registry.emplace<TransformComponent>(mainCube, glm::vec3(0.0f, 0.9f, 0.0f));
    m_registry.emplace<MeshComponent>(mainCube, "Cube", "", 24u, 36u);
    auto& cubeMat = m_registry.emplace<MaterialComponent>(mainCube);
    cubeMat.albedoTexturePath = "assets/textures/uv_grid.png";
    cubeMat.normalTexturePath = "assets/textures/tiles_normal.png";
    cubeMat.roughness = 0.45f;
    m_registry.emplace<RenderableComponent>(mainCube);
    m_registry.emplace<ScriptComponent>(mainCube, "RotatorScript");

    // Parented to the rotating cube: it inherits the rotation, which is the
    // whole point of a transform hierarchy. Flat transforms could not express
    // this at all.
    auto satellite = m_registry.create();
    m_registry.emplace<TagComponent>(satellite, "Satellite (child)");
    auto& satelliteTransform = m_registry.emplace<TransformComponent>(satellite, glm::vec3(1.6f, 0.6f, 0.0f));
    satelliteTransform.scale = glm::vec3(0.35f);
    m_registry.emplace<MeshComponent>(satellite, "Sphere", "", 0u, 0u);
    auto& satelliteMat = m_registry.emplace<MaterialComponent>(satellite);
    satelliteMat.albedoColor = glm::vec4(1.0f, 0.45f, 0.25f, 1.0f);
    satelliteMat.roughness = 0.35f;
    m_registry.emplace<RenderableComponent>(satellite);
    m_registry.emplace<HierarchyComponent>(satellite, mainCube);

    auto sphere = m_registry.create();
    m_registry.emplace<TagComponent>(sphere, "Metal Sphere");
    m_registry.emplace<TransformComponent>(sphere, glm::vec3(-2.2f, 0.75f, 0.0f));
    m_registry.emplace<MeshComponent>(sphere, "Sphere", "", 0u, 0u);
    auto& sphereMat = m_registry.emplace<MaterialComponent>(sphere);
    sphereMat.roughness = 0.18f;
    sphereMat.metallic = 0.90f;
    m_registry.emplace<RenderableComponent>(sphere);

    // glTF import: a node hierarchy with TRS transforms and PBR materials,
    // loaded through tinygltf, which was vendored but unreferenced until now.
    auto monument = m_registry.create();
    m_registry.emplace<TagComponent>(monument, "Monument (glTF)");
    m_registry.emplace<TransformComponent>(monument, glm::vec3(3.6f, 0.0f, 0.5f));
    m_registry.emplace<MeshComponent>(monument, "", "assets/models/monument.gltf", 0u, 0u);
    auto& monumentMat = m_registry.emplace<MaterialComponent>(monument);
    monumentMat.albedoTexturePath = "assets/textures/uv_grid.png";
    monumentMat.roughness = 0.55f;
    m_registry.emplace<RenderableComponent>(monument);

    auto physCube = m_registry.create();
    m_registry.emplace<TagComponent>(physCube, "Physics Cube");
    auto& transformPhys = m_registry.emplace<TransformComponent>(physCube, glm::vec3(2.0f, 4.0f, 0.0f));
    transformPhys.scale = glm::vec3(0.7f);
    m_registry.emplace<MeshComponent>(physCube, "Cube", "", 24u, 36u);
    auto& physMat = m_registry.emplace<MaterialComponent>(physCube);
    physMat.albedoTexturePath = "assets/textures/uv_grid.png";
    // Dropped spinning and slightly off centre, so the demo scene shows a
    // crate tumbling and settling rather than descending perfectly level -
    // which is all a scene without rotational dynamics could ever do.
    auto& physBody = m_registry.emplace<RigidBodyComponent>(physCube);
    physBody.angularVelocity = glm::vec3(0.0f, 1.2f, 2.4f);
    physBody.restitution = 0.45f;
    m_registry.emplace<BoxColliderComponent>(physCube);
    m_registry.emplace<RenderableComponent>(physCube);

    // A static platform the falling cube lands on, so the sample scene actually
    // exercises entity-versus-entity collision rather than only the ground
    // plane. No RigidBodyComponent, which is what makes it immovable.
    auto platform = m_registry.create();
    m_registry.emplace<TagComponent>(platform, "Platform (Static)");
    auto& platformTransform = m_registry.emplace<TransformComponent>(platform, glm::vec3(2.0f, 0.6f, 0.0f));
    platformTransform.scale = glm::vec3(2.0f, 0.3f, 2.0f);
    m_registry.emplace<MeshComponent>(platform, "Cube", "", 24u, 36u);
    auto& platformMat = m_registry.emplace<MaterialComponent>(platform);
    platformMat.albedoColor = glm::vec4(0.55f, 0.57f, 0.62f, 1.0f);
    platformMat.roughness = 0.7f;
    m_registry.emplace<BoxColliderComponent>(platform);
    m_registry.emplace<RenderableComponent>(platform);

    // A second body, offset so it lands on the first and the pair has to be
    // separated rather than merely stopped by the floor.
    auto stackedCube = m_registry.create();
    m_registry.emplace<TagComponent>(stackedCube, "Falling Sphere");
    auto& stackedTransform = m_registry.emplace<TransformComponent>(stackedCube, glm::vec3(2.35f, 6.5f, 0.0f));
    stackedTransform.scale = glm::vec3(0.6f);
    m_registry.emplace<MeshComponent>(stackedCube, "Sphere", "", 1024u, 5766u);
    auto& stackedMat = m_registry.emplace<MaterialComponent>(stackedCube);
    stackedMat.albedoColor = glm::vec4(0.85f, 0.35f, 0.20f, 1.0f);
    stackedMat.metallic = 0.2f;
    auto& stackedBody = m_registry.emplace<RigidBodyComponent>(stackedCube);
    stackedBody.mass = 2.0f; // heavier, so the mass term in the response is visible
    m_registry.emplace<SphereColliderComponent>(stackedCube);
    m_registry.emplace<RenderableComponent>(stackedCube);

    // Skinned character, so the sample scene exercises the animation path and
    // its shadow rather than leaving it to a test fixture nobody looks at.
    auto animated = m_registry.create();
    m_registry.emplace<TagComponent>(animated, "Bender (Skinned)");
    auto& animatedTransform = m_registry.emplace<TransformComponent>(animated, glm::vec3(-2.6f, 0.0f, 1.2f));
    animatedTransform.scale = glm::vec3(0.9f);
    m_registry.emplace<MeshComponent>(animated, "", "assets/models/bender.gltf", 12u, 48u);
    auto& animatedMat = m_registry.emplace<MaterialComponent>(animated);
    animatedMat.albedoColor = glm::vec4(0.85f, 0.55f, 0.25f, 1.0f);
    animatedMat.roughness = 0.45f;
    auto& animator = m_registry.emplace<AnimatorComponent>(animated);
    animator.clipName = "Bend";
    m_registry.emplace<RenderableComponent>(animated);

    auto particleEntity = m_registry.create();
    m_registry.emplace<TagComponent>(particleEntity, "Particle Emitter");
    m_registry.emplace<TransformComponent>(particleEntity, glm::vec3(-1.5f, 0.5f, 0.0f));
    m_registry.emplace<ParticleEmitterComponent>(particleEntity);

    // A positioned audio source so the spatialisation is audible and testable.
    auto audioEntity = m_registry.create();
    m_registry.emplace<TagComponent>(audioEntity, "3D Audio Source");
    m_registry.emplace<TransformComponent>(audioEntity, glm::vec3(3.0f, 1.0f, 0.0f));
    auto& audioSource = m_registry.emplace<AudioSourceComponent>(audioEntity);
    audioSource.soundFile = "assets/audio/ambient.wav";
    audioSource.volume = 0.35f;

    // A small HUD, so the in-game UI is visible in the viewport rather than
    // being a feature you have to know to go looking for. Screen-space, so
    // none of these carry a TransformComponent.
    auto hudTitle = m_registry.create();
    m_registry.emplace<TagComponent>(hudTitle, "HUD Title");
    auto& title = m_registry.emplace<UITextComponent>(hudTitle);
    title.text = "SUPERSONIC";
    title.anchor = UIAnchor::TopLeft;
    title.offset = glm::vec2(32.0f, 24.0f);
    title.fontSize = 40.0f;
    title.color = glm::vec4(1.0f, 1.0f, 1.0f, 0.92f);

    auto hudScore = m_registry.create();
    m_registry.emplace<TagComponent>(hudScore, "HUD Score");
    auto& score = m_registry.emplace<UITextComponent>(hudScore);
    score.text = "SCORE 0";
    score.anchor = UIAnchor::TopRight;
    score.offset = glm::vec2(32.0f, 28.0f);
    score.fontSize = 30.0f;

    auto hudHealth = m_registry.create();
    m_registry.emplace<TagComponent>(hudHealth, "HUD Health Bar");
    auto& health = m_registry.emplace<UIPanelComponent>(hudHealth);
    health.anchor = UIAnchor::BottomLeft;
    health.offset = glm::vec2(32.0f, 32.0f);
    health.size = glm::vec2(360.0f, 26.0f);
    health.color = glm::vec4(0.90f, 0.26f, 0.28f, 0.95f);
    health.trackColor = glm::vec4(0.0f, 0.0f, 0.0f, 0.55f);
    health.drawTrack = true;
    health.cornerRadius = 13.0f;
    health.fill = 0.72f;

    // A button, so the in-game UI is demonstrably interactive rather than
    // merely drawn. The script counts its own clicks into its own label.
    auto hudButton = m_registry.create();
    m_registry.emplace<TagComponent>(hudButton, "HUD Button");
    auto& demoButton = m_registry.emplace<UIButtonComponent>(hudButton);
    demoButton.label = "CLICK ME";
    demoButton.anchor = UIAnchor::BottomRight;
    demoButton.offset = glm::vec2(32.0f, 32.0f);
    demoButton.size = glm::vec2(240.0f, 56.0f);
    demoButton.fontSize = 24.0f;
    auto& buttonScript = m_registry.emplace<ScriptComponent>(hudButton);
    buttonScript.scriptName = "ClickCounterScript";

    // The demo scene is built with bare create() calls, in one run on a fresh registry, so
    // numbering it here gives ids in creation order and none of them depends on history. The
    // editor's own creation paths number as they create; this is the one place that did not.
    EntityIds::AssignAll(m_registry);

    SUPERSONIC_LOG_INFO("SupersonicApp") << "Scene created." << std::endl;
}

void SupersonicApp::RefreshPerfEnvironment() {
    PerfOverlay::Environment& env = m_perfEnv;
    const vk::Extent2D window = m_swapchain->GetExtent();
    const VulkanOffscreen& offscreen = m_editorLayer->GetOffscreen();
    env.windowWidth = window.width;
    env.windowHeight = window.height;
    env.sceneWidth = offscreen.GetWidth();
    env.sceneHeight = offscreen.GetHeight();
    env.samples = static_cast<int>(offscreen.GetSampleCount());
    env.scale = m_dynamicResolution ? m_dynamicResolution->Scale()
                                    : (window.width > 0 ? static_cast<float>(env.sceneWidth) / static_cast<float>(window.width) : 1.0f);
    // Strings are assigned only when they changed: this runs every frame, and on a phone an allocation a frame is a cost
    // the readout should not add to what it measures.
    if (env.presentMode != m_swapchain->PresentModeName()) env.presentMode = m_swapchain->PresentModeName();
    // A game that runs its own scenes (and noted one: E50) is named by its key where the engine has no scene file.
    const std::string& scene = m_sceneManager.CurrentPath().empty() ? m_sceneKey : m_sceneManager.CurrentPath();
    if (env.scene != scene) env.scene = scene;
    env.tierFps = m_dynamicResolution ? m_dynamicResolution->TierFps() : 0.0f;
    env.hasController = m_dynamicResolution != nullptr;
    env.atFloorMissed = m_dynamicResolution && m_dynamicResolution->AtTheFloor() && m_dynamicResolution->WindowMissedTheTarget();
    // True only where a game placed the overlay on the window (never under the default, Picture).
    env.overlayAtWindow = m_renderer->LastOverlayAtWindow();
    const SafeAreaInsets safe = SafeArea::Get();
    env.safeLeft = safe.left;
    env.safeTop = safe.top;
    // The sound's lines, at most once a second and only once a voice has played: making them allocates, and this runs every frame.
    // A game that never played one sees no `Sound:` in its report and no audio on its log line (S34).
    if (const auto now = std::chrono::steady_clock::now(); now >= m_audioReadoutDue) {
        m_audioReadoutDue = now + std::chrono::seconds(1);
        const AudioDiagnostics audio = m_audioEngine->Diagnostics();
        if (AudioWorthReporting(audio)) {
            env.audio = FormatAudioReadout(audio);
            env.audioLine = FormatAudioLine(audio);
        }
    }
#if defined(__ANDROID__)
    const Android::InputDiagnostics input = Android::GetInputDiagnostics();
    env.hasInput = true;
    env.touches = input.touches;
    env.secondsSinceTouch = input.secondsSinceTouchEvent;
    env.focused = input.focused;
    env.resumed = input.resumed;
#endif
}

void SupersonicApp::Run() {
    SUPERSONIC_LOG_INFO("SupersonicApp") << "Starting Main 3D Game Loop..." << std::endl;
    // From here the frame loop reads the window's events itself.
    m_running = true;
    // For the log of a start that stalls: with the times SetElapsedTimestamps
    // adds, the line below says when the first frame was handed to the GPU.
    bool loggedFirstFrame = false;

#if SUPERSONIC_WINDOW_GLFW
    double lastTime = glfwGetTime();
#else
    double lastTime = m_window->GetTime();
#endif

    // The wall clock the pacer's extra-tick budget reads (TickPacer::kExtraTickBudgetSeconds): only at a time
    // scale above 1, only between ticks. Not set for a --fixed-step run, where the number of ticks must stay a
    // function of tick counts and nothing a machine's speed can change.
    if (m_options.fixedDelta <= 0.0f) {
        // `this` is captured only where the lambda uses it: Clang's -Wunused-lambda-capture (an error under
        // SUPERSONIC_WERROR) refuses an unused one, and GLFW's clock is a free function.
#if SUPERSONIC_WINDOW_GLFW
        m_pacer.SetWallClock([]() { return glfwGetTime(); });
#else
        m_pacer.SetWallClock([this]() { return m_window->GetTime(); });
#endif
    }

    // The clock the frame limiter's deadlines are on, and the one its final spin compares with, so a wait may overshoot a deadline
    // and never undershoot it. The limiter is idle (and reads none of it) unless a limit is set.
#if SUPERSONIC_WINDOW_GLFW
    m_limiter.SetClock([]() { return glfwGetTime(); });
#else
    m_limiter.SetClock([this]() { return m_window->GetTime(); });
#endif
#if SUPERSONIC_WINDOW_GLFW
    // A limit makes the frames long enough for a whole click to fall between two polls: while one is in force, a key or mouse
    // button that went down since the last poll is reported for that one frame (core/Input.hpp's PressLatch).
    InputPolling::SetKeepShortPresses(m_limiter.Limit() > 0);
#endif
    reportPresentChange();

    // --frames renders a fixed count and exits. The check is at the top of the
    // loop rather than the bottom so --frames 0 keeps meaning "run until the
    // window closes" without a special case, and --frames 1 renders exactly
    // one frame rather than two.
    long long frame = 0;

    // Every frame's sample, not a running sum.
    //
    // A mean is the wrong statistic for "where does the frame go". It is the
    // one number a single contended frame can move arbitrarily far, and on a
    // machine doing anything else at the time it does: the editor's UI zone was
    // measured at 1.4 ms and at 16.5 ms across identical runs of the same
    // binary, while the render zones beside it did not move. Deciding what to
    // optimise from that is deciding from whatever else the machine was doing.
    //
    // The median is what the frame usually costs and the maximum is the worst
    // one seen, which is the pair that answers both questions anyone asks of a
    // profile. Kept only under --frames, where the count is bounded by
    // construction.
    std::vector<std::array<double, Profiler::kZoneCount>> zoneSamples;
    if (m_options.maxFrames > 0) {
        zoneSamples.reserve(static_cast<size_t>(m_options.maxFrames));
    }

    // AND WHAT THE FRAME COST IN QUANTITIES, not only in milliseconds.
    //
    // A millisecond threshold is flaky across machines and gets deleted within
    // a month. "This scene submits one draw call per drawable" is a property,
    // and when instancing lands the number drops and this is what records it.
    //
    // Sampled here rather than assembled at the end because the renderer zeroes
    // its counters at the top of every DrawFrame - the totals do not exist
    // anywhere by the time the loop is over.
    //
    // The counts reach the editor's statistics panel too, and that is exactly
    // the problem this solves: a measurement no script can read is not one CI
    // can act on, which is the same argument the profiler report above makes
    // for itself.
    std::vector<RenderSystem::Stats> statsSamples;
    if (m_options.maxFrames > 0) {
        statsSamples.reserve(static_cast<size_t>(m_options.maxFrames));
    }

    // And what the simulation did, by the same rule (the [Sim] block): one SimCounts per frame, taken where the frame's
    // sample is and followed at once by Reset(), so each field is one frame's and the editor, which never exits, does not
    // sum for ever.
    std::vector<SimCounts> simSamples;
    if (m_options.maxFrames > 0) {
        simSamples.reserve(static_cast<size_t>(m_options.maxFrames));
    }

    // And what the GPU timers read, when they were asked for: one entry per frame, valid or not (the [Gpu] block takes the valid
    // ones, and says so when there are none).
    std::vector<GpuTimings> gpuSamples;
    if (m_options.maxFrames > 0 && m_gpuTimersAsked) {
        gpuSamples.reserve(static_cast<size_t>(m_options.maxFrames));
    }

    // And what the physics debug view drew each frame, when any of it is on (the [DebugDraw] block).
    std::vector<DebugDrawStats> debugDrawSamples;

    // Or until a game asks. Both leave by the same path, so there is exactly
    // one shutdown rather than one for the window and another for the game.
    while (!m_window->ShouldClose() && !Application::QuitRequested()) {
        // THE WORLD MATRICES A SOCKET REWROTE LAST FRAME GO BACK (S18, core/SocketSystem.hpp), before anything in this frame reads one:
        // the tick reads the matrices the last transform pass left (a parented collider reads its parent's), and a pose is the frame
        // clock's and not the simulation's, so the tick must see what a world with no sockets would have had. Nothing to do (a
        // context lookup) when nothing was attached.
        SocketSystem::Restore(m_registry);

        // Fold the frame that just finished into the totals. This has to happen
        // before the exit test, not after the increment, or the final frame is
        // counted in the divisor and never added to the sum.
        if (frame > 0 && m_options.maxFrames > 0) {
            std::array<double, Profiler::kZoneCount> sample{};
            for (std::size_t i = 0; i < Profiler::kZoneCount; ++i) {
                sample[i] = Profiler::Milliseconds(static_cast<ProfileZone>(i));
            }
            zoneSamples.push_back(sample);
            {
                RenderSystem::Stats stats = m_renderer->GetRenderStats();
                // The HUD's own count, which the renderer does not know (HK15): what the last frame's UISystem::Render left.
                if (const auto* ui = m_registry.ctx().find<UIDrawCounts>()) stats.uiElementVisits = ui->elementVisits;
                statsSamples.push_back(stats);
            }
            if (const auto* sim = m_registry.ctx().find<SimCounts>()) simSamples.push_back(*sim);
            if (m_gpuTimersAsked) gpuSamples.push_back(m_renderer->GetGpuTimings());
            if (const auto* drawn = m_registry.ctx().find<DebugDrawStats>()) debugDrawSamples.push_back(*drawn);
        }
        // Whether or not anyone is sampling: the frame that just finished is over, and the next one counts from zero.
        if (auto* sim = m_registry.ctx().find<SimCounts>()) sim->Reset();

        // --screenshot-every, at the top of the loop where `frame` is the count
        // already drawn and the presented image is that frame's. BEFORE the exit
        // test, which breaks: after it, the last multiple of N would never be
        // written, and 420 frames at N = 30 would leave 13 files rather than 14.
        //
        // The readback stalls the queue each time. The simulation does not see
        // it - under --fixed-step the delta is a constant - but the profiler's
        // worst frames and wall time in such a run are not the game's.
        if (m_options.CapturesFrame(frame)) {
            writeScreenshot(m_options.ScreenshotPathForFrame(frame));
        }
        // The same frame as the window showed it, copied as it was drawn
        // (ReadsBackSwapchain, below DrawFrame's call).
        if (m_options.CapturesUiFrame(frame)) {
            writeUiScreenshot(m_options.UiScreenshotPathForFrame(frame));
        }

        if (m_options.maxFrames > 0 && frame >= m_options.maxFrames) {
            SUPERSONIC_LOG_INFO("SupersonicApp") << "Rendered " << frame
                      << " frame(s) as requested; exiting." << std::endl;

            // Captured here, after the last DrawFrame and before teardown, so
            // the PNG is the frame that was actually presented rather than
            // whatever survives shutdown.
            if (!m_options.screenshotPath.empty()) {
                writeScreenshot(m_options.screenshotPath);
            }
            if (!m_options.screenshotUiPath.empty()) {
                writeUiScreenshot(m_options.screenshotUiPath);
            }

            // Report where the frames went. Without this the profiler is
            // visible only through the editor's statistics panel, which a
            // headless run has nobody to look at - and a measurement no script
            // can read is not one CI can act on.
            //
            // Plain stdout, not the log: this is what --frames was asked to
            // produce, so it is program output rather than a diagnostic about
            // producing it. Splitting a report across two streams - a heading
            // through the log and its rows through cout - would also let the
            // two interleave with anything else logging in between.
            // The wording, the rows and the rule that leaves out a row that was zero all run are RunReport's (core/RunReport.hpp),
            // where they are pure and test_speed holds them; this only chooses what to print.
            std::cout << RunReport::FormatProfilerBlock(zoneSamples, RunReport::BuildConfigName());

            // The quantities. Median and worst, exactly as above and for the same reason: one contended frame moves a mean
            // arbitrarily far, and a scene load is not what the frame usually costs.
            std::cout << RunReport::FormatCountsBlock(statsSamples);

            // What the simulation did, directly after [Counts] and unindented at its header, so a script that ends the
            // [Counts] block at the next line that is not indented (tools/verify-frames.sh) is not affected by it.
            std::cout << RunReport::FormatSimBlock(simSamples);

            // Only when the timers were asked for, so a run that did not ask prints what it always did. Values are the GPU's
            // own clock (on lavapipe, a software rasteriser's: the plumbing, never a number worth keeping).
            if (m_gpuTimersAsked) {
                std::cout << RunReport::FormatGpuBlock(gpuSamples, m_renderer->GpuTimersUnavailableReason());
            }
            // Last, and only when a switch of the debug view is on: a run that did not ask prints what it always did.
            if (const auto* debugView = m_registry.ctx().find<DebugDrawSettings>()) {
                std::cout << DebugDraw::FormatDebugDrawBlock(debugDrawSamples, *debugView);
            }
            // What the sound did, only when asked (--audio-stats). A device's thread may be mixing at this very moment, and the
            // answer is then the last one the engine had: asked again for a moment.
            if (m_options.audioStats) {
                AudioDiagnostics audio = m_audioEngine->Diagnostics();
                for (int attempt = 0; audio.stale && attempt < 100; ++attempt) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    audio = m_audioEngine->Diagnostics();
                }
                std::cout << FormatAudioBlock(audio);
            }
            // What is resident, only when asked (--report-resources), with what a trim let go given back to the allocator first.
            if (m_options.reportResources) {
                m_vulkanDevice->GetDevice().waitIdle();
                m_vulkanDevice->FlushDeferredDestroys();
                serviceResources(false, true);
            }
            std::cout << std::flush;
            // One line, only when a limit timed frames: what the limiter achieved, for a script that holds it to (frames - 1) / limit.
            if (const std::string limited = m_limiter.Summary(); !limited.empty()) {
                SUPERSONIC_LOG_INFO("SupersonicApp") << limited << std::endl;
            }
            if (m_options.presentSwitchGiven && !m_presentSwitched) {
                SUPERSONIC_LOG_WARN("SupersonicApp") << "--present: the switch to " << PresentPreferenceName(m_options.presentSwitchTo)
                                                     << " was never made: no frame from a third of the run on reached the point that makes it "
                                                        "(the parser refuses a run with no such frame, so this is a loop that skipped them)." << std::endl;
            }
            break;
        }
        // The frame that just ended, for the perf log and readout: the zones are zeroed by BeginFrame just below and the
        // layers run after it, so this is the one place where they are all complete and still there.
        FramePerfSample perfSample;
        const bool perfMeasures = m_perf && m_perf->Active() && frame > 0;
        if (perfMeasures) {
            const auto ms = [](ProfileZone zone) { return static_cast<float>(Profiler::Milliseconds(zone)); };
            auto& parts = perfSample.partMs;
            parts[static_cast<std::size_t>(PerfPart::Wait)] = ms(ProfileZone::FrameWait);
            parts[static_cast<std::size_t>(PerfPart::Prepare)] = ms(ProfileZone::FramePrepare);
            parts[static_cast<std::size_t>(PerfPart::Shadow)] = ms(ProfileZone::ShadowRecord);
            parts[static_cast<std::size_t>(PerfPart::Scene)] = ms(ProfileZone::SceneRecord);
            parts[static_cast<std::size_t>(PerfPart::Sync)] = ms(ProfileZone::ResourceSync);
            parts[static_cast<std::size_t>(PerfPart::Game)] = ms(ProfileZone::GameLayers);
            parts[static_cast<std::size_t>(PerfPart::Transform)] = ms(ProfileZone::Transform);
            parts[static_cast<std::size_t>(PerfPart::Ui)] = ms(ProfileZone::EditorUI) + ms(ProfileZone::ImGuiRender);
            parts[static_cast<std::size_t>(PerfPart::Drain)] = ms(ProfileZone::QueueDrain);
            perfSample.drains = Profiler::QueueDrains();
            perfSample.ticks = m_perfTicks;
            // The GPU time the last DrawFrame read (a frame two behind), when the timers are on and a read came back.
            const GpuTimings& gpu = m_renderer->GetGpuTimings();
            if (gpu.valid) {
                perfSample.gpuValid = true;
                perfSample.gpuMs = gpu.ms[static_cast<std::size_t>(GpuZone::Total)];
                perfSample.gpuShadowMs = gpu.ms[static_cast<std::size_t>(GpuZone::Shadow)];
                perfSample.gpuSceneMs = gpu.ms[static_cast<std::size_t>(GpuZone::Scene)];
                perfSample.gpuPostMs = gpu.ms[static_cast<std::size_t>(GpuZone::Post)];
            }
        }
        m_perfTicks = 0;
        // E50: the time the iteration that just ended waited for the GPU (the fences and the acquire), for the controller's
        // tiers; the same iteration rawDelta measures below. Unknown (-1) before the first.
        const float frameWaitSeconds =
            frame > 0 ? static_cast<float>(Profiler::Milliseconds(ProfileZone::FrameWait) / 1000.0) : -1.0f;
        ++frame;
        Profiler::BeginFrame();

        // Self-check for deferred destruction, only under --frames.
        //
        // Invalidating a live texture and a live mesh mid-run is the exact
        // situation the deferred queue exists for: the image being dropped is
        // still named by command buffers submitted on the previous two frames.
        // Doing it here, under validation, is the only way to find out whether
        // the queue actually holds them long enough - there is no way to test
        // this without a device, so it rides on the headless smoke run.
        if (m_options.maxFrames > 0 && frame == m_options.maxFrames / 2) {
            const bool tex = m_renderer->GetTextureRegistry().Invalidate(
                "assets/textures/uv_grid.png");
            const bool mesh = m_renderer->GetMeshRegistry().Invalidate("primitive:Sphere");
            SUPERSONIC_LOG_INFO("SelfCheck")
                << "Mid-run invalidate: texture=" << (tex ? "dropped" : "absent")
                << ", mesh=" << (mesh ? "dropped" : "absent")
                << "; both will be re-acquired next frame.";

            // The two material checks below run in the ENGINE's own --frames
            // run, never in a game's and never in one that takes a picture. They
            // rewrite whatever materials the registry holds. In a game binary
            // those are the game's: a headless Magic Portals render showed its
            // exit and one crystal half transparent and another crystal glowing
            // white, and HUSK and Wolf Brigade were altered the same way. In the
            // editor a picture is taken to see the scene: the rewrite drew one
            // cube cream and two objects translucent with the grid through them,
            // and was read for a driver fault. The engine's run that takes no
            // picture - CI's `SupersonicEngine --frames 120`, and --scene runs
            // of it - still exercises both pipelines
            // (LaunchOptions::restylesMaterialsForSelfCheck, held on this app by
            // tools/verify-capture-scene.sh).
            if (!m_manifest.isGame && m_options.restylesMaterialsForSelfCheck()) {
                // Drive something through the transparent pipeline as well. It
                // has its own blend state, its own depth-write setting and its
                // own sort, and none of that is reachable from a test without a
                // device - so the headless run is where it gets exercised.
                size_t madeTransparent = 0;
                for (auto [entity, material] : m_registry.view<MaterialComponent>().each()) {
                    if (madeTransparent >= 2) break;
                    material.transparent = true;
                    material.albedoColor.a = 0.5f;
                    ++madeTransparent;
                }
                SUPERSONIC_LOG_INFO("SelfCheck")
                    << "Marked " << madeTransparent << " material(s) transparent; "
                    << "the blended pass draws from the next frame on.";

                // And drive one material through the emissive path above 1.0,
                // so the bright pass has something to find. Like the blend
                // state, this is only reachable with a device.
                size_t madeEmissive = 0;
                for (auto [entity, material] : m_registry.view<MaterialComponent>().each()) {
                    if (material.transparent) continue;
                    material.emissiveColor = glm::vec3(1.0f, 0.55f, 0.15f);
                    material.emissiveStrength = 4.0f;
                    ++madeEmissive;
                    break;
                }
                SUPERSONIC_LOG_INFO("SelfCheck")
                    << "Set " << madeEmissive << " material(s) emissive above 1.0.";
            }
        }

        // What a game asked of the window last frame - fullscreen, a size -
        // applied here and never where it was asked for, which was inside a
        // tick with the frame half-built around it.
        //
        // BEFORE the poll, so the size change it makes arrives in this frame's
        // events on platforms that queue them. From there it takes the path a
        // hand-dragged edge takes: the resized flag DrawFrame checks before it
        // acquires, and ImGui's display size, which the game view hands the
        // offscreen target to rebuild at the top of the next frame.
        //
        // A hidden window takes none of it: going fullscreen switches a monitor
        // somebody is using, and a restore or a maximise SHOWS the window
        // (GLFW's Win32 restore is ShowWindow(SW_RESTORE)). A size is refused
        // too, so the capture stays at the size the command line gave it. The
        // requests are taken rather than left, so a game polling Pending() sees
        // them go, as Android's do.
        if (m_options.hidden) {
            if (m_windowControl->Pending().Any()) {
                m_windowControl->TakeRequests();
                if (!m_droppedHiddenWindowRequest) {
                    m_droppedHiddenWindowRequest = true;
                    SUPERSONIC_LOG_INFO("SupersonicApp")
                        << "--hidden: the game asked for a window change, which a hidden "
                           "window does not make; this and any later ones are dropped.";
                }
            }
        } else {
            m_windowControl->ApplyPending();
        }
        // The present mode and the frame limit, which neither of the above takes: not held back by a minimised window or dropped by a
        // hidden one (WindowControl's second latch).
        applyPresentRequests(frame);
        applyFrameRateRequest();
        followFrameCap(true);

        m_window->PollEvents();

#if !SUPERSONIC_WINDOW_GLFW
        // A borrowed window (WindowBackend.hpp). PollEvents has just waited out
        // any time in the background; that time is not the simulation's, so the
        // frame timer starts again from here rather than handing the next tick
        // a clamped hitch and counting the rest as dropped. And the window it
        // came back with needs a surface before anything can be drawn - the old
        // one went with the old window (the callback set in the constructor).
        if (m_window->TakeResumedFromSuspend()) {
            lastTime = m_window->GetTime();
            m_resumeForController = true;   // E50: for the controller's tiers, at the observe below
        }
        if (m_window->ShouldClose()) continue;
        if (!m_renderer->HasSurface()) {
            m_renderer->RestoreSurface();
            if (!m_renderer->HasSurface()) continue;
        }
#endif

        // Who owns the pointer this frame, decided before anything reads it.
        //
        // The editor's veto, and it is not politeness. Under a locked pointer
        // GLFW reports unbounded virtual coordinates, and ImGui's GLFW backend
        // feeds those straight into io.MousePos without checking the mode - so
        // every panel's hover test goes wrong at once. A captured mouse is
        // therefore only allowed while a game is actually running and the
        // viewport has focus; the rest of the time the request is held, not
        // lost, and comes back the moment play resumes.
        //
        // A packaged game has no viewport to focus, and IsViewportFocused
        // reports true for it, so this reduces to "while playing".
        //
        // Escape gives it back too, and only in the EDITOR. Getting out of a
        // captured game there otherwise means clicking Stop, which needs the
        // pointer you do not have - escapable by alt-tabbing, which is a poor
        // answer to "put the editor back". Latched until the viewport is
        // clicked again, because a game re-asks for the lock every frame and a
        // one-frame release would be swallowed instantly.
        //
        // Not in a shipped game: there Escape belongs to whatever the game
        // wants it for, and losing the window is still the guaranteed way out.
        if (!m_manifest.isGame) {
            // Not while a name is being typed: Escape abandons a focused field,
            // and the field consumes it a frame before this sees it. Without
            // the guard, backing out of a text box would also drop the editor
            // out of mouse-look. The raw key query is deliberately not gated by
            // the text veto, precisely so this check still works.
            if (!Input::TextCaptureActive() && Input::WasKeyPressed(Key::Escape)) {
                m_escapeReleasedCursor = true;
            }
            if (m_editorLayer->IsViewportHovered() &&
                Input::IsMouseButtonDown(MouseButton::Left)) {
                m_escapeReleasedCursor = false;
            }
        }

        Input::SuppressCursorCapture(m_escapeReleasedCursor || m_playMode.IsEditing() ||
                                     !m_editorLayer->IsViewportFocused());

        // Who has the keyboard, decided the same way and in the same place.
        //
        // An assignment every frame rather than a flag something raises and
        // something else clears: a clear that is ever missed - a panel
        // collapsed, a render path that skips the HUD - would suppress every
        // key forever with nothing on screen to explain it. Here there is no
        // clear to miss.
        //
        // Read from the components rather than pushed by UIInput, so that file
        // stays free of global state as well as free of a window, and the focus
        // rules can be tested without resetting anything.
        Input::SetTextCaptureActive(UIInput::AnyTextFieldFocused(m_registry));
        // The same assignment every frame for the focus navigation (S14, stage 4): the game's keys and pad buttons are the navigation's while its ring shows. Read from the
        // state the PREVIOUS frame's UI pass left, so the press that first shows the ring is also the game's (Input::SetNavigationCaptureActive).
        Input::SetNavigationCaptureActive(UIInput::NavigationCapturesGameInput(m_registry));
        Input::SetNavigationStickCapture(UIInput::NavigationCapturesStick(m_registry));
        // The game's cursor image (HS21), decided before the mode is applied because a drawn one needs the system's pointer hidden. Over the game view only (the
        // editor's Game panel; the whole window of a packaged game), while the window has focus and the host does not hold the pointer. The window is asked only for a game
        // that wants a cursor: the answers are round trips on some desktops.
        {
            const bool wanted = m_windowControl->Cursors().CurrentImage() != nullptr;
            const bool vetoed = wanted && (Input::CursorCaptureSuppressed() || !PointerCursor::Focused(*m_window));
            const bool overGame = wanted && m_editorLayer->IsViewportHovered() && PointerCursor::Hovered(*m_window);
            const CursorPlan& plan = m_cursorDriver.Update(m_windowControl->Cursors(), vetoed, overGame,
                                                           vetoed ? CursorMode::Normal : Input::RequestedCursorMode(), *m_cursorDevice);
            m_windowControl->ReportCursorPath(plan.path);
        }
        InputPolling::ApplyCursorMode(*m_window, m_cursorDriver.Plan().hidePointer);

#if SUPERSONIC_WINDOW_GLFW
        const double currentTime = glfwGetTime();
#else
        const double currentTime = m_window->GetTime();
#endif
        // The frame's delta, from the two readings of the clock and the authored step: the unclamped elapsed time, what the
        // simulation is fed (the step under --fixed-step, else the elapsed time clamped to a hitch) and the time that clamp
        // threw away. core/FrameTiming.hpp holds the arithmetic and the reasons for it. ONE call: rawDelta is read twice more
        // below (the perf sample, the resolution controller), and once lastTime is replaced it could not be worked out again.
        const FrameDelta frameDelta = ComputeFrameDelta(currentTime, lastTime, m_options.fixedDelta);
        lastTime = currentTime;
        const float rawDelta = frameDelta.rawDelta;
        const float deltaTime = frameDelta.deltaTime;
        const double clampedAway = frameDelta.clampedAway;

        // The wall time of the iteration that ended, unclamped: the readout must say what the player saw.
        if (perfMeasures) {
            perfSample.frameSeconds = rawDelta;
            RefreshPerfEnvironment();
            m_perf->Observe(perfSample, m_perfEnv);
        }

        // Swap in a rebuilt script plugin. Cheap: one stat unless it changed.
        m_hotReload->Poll();

        // The plugin poll above is one stat. This one is a clock read and a scan of the table until a path's turn comes: each path is looked at once
        // an interval (a quarter of a second), not once a frame, and a file that changed is reported one settle delay after it was seen (S31).
        if (m_manifest.assetWatching) {
            SUPERSONIC_PROFILE(AssetWatch);
            m_assetWatcher.Poll();
        }
        if (m_options.maxFrames > 0 && frame == 2) {
            SUPERSONIC_LOG_INFO("SelfCheck") << "Watching "
                << m_assetWatcher.WatchedCount() << " asset path(s) for changes.";
        }

        // HK5: what a game asked of its shadows, before anything of this frame is recorded: new map sizes replace the maps (a wait for the GPU), a cap shortens the sun's reach.
        m_renderer->ApplyShadowQuality(m_shadowQualityControl);

        // Rebuild the offscreen target before anything else touches it.
        //
        // This has to happen before ImGui::NewFrame, not after ImGui::Render:
        // recreating the target frees its ImGui descriptor set, and once
        // ImGui::Image has recorded that texture ID into the frame's draw data,
        // freeing it leaves the draw call pointing at a released descriptor.
        // Nothing is recording and no draw data is live at this point.
        // The scene target's scale, from the speed of the frames so far (the whole of the controller is
        // DynamicResolution.hpp); a change is applied by the resize just below.
        // A size the player tapped on the perf overlay: fixed for a measurement, or Auto (the game's own configuration).
        if (m_dynamicResolution) {
            // E47: the window's height changed (a rotation, a split screen, a bar): the pixel floor is worked out again, and
            // the controller is reconfigured only if the floor is not what it was - a Reconfigure forgets what the controller
            // learned (its holds, its judgement), which a window that moved a few pixels must not cost a game that asked for
            // no pixel floor. A picture held at a fixed size is not moved by it.
            const std::uint32_t windowHeight = m_swapchain->GetExtent().height;
            if (windowHeight != m_floorWindowHeight && windowHeight != 0) {
                m_floorWindowHeight = windowHeight;
                const DynamicResolutionConfig forWindow = DynamicResolution::ForWindow(m_declaredResolution, windowHeight);
                // E50: where the tiers are asked for, the quality floor is a share of the window's height as well, so any new
                // height reconfigures (which also forgets what the scenes learned: another height is another picture).
                const bool qualityMoved = DynamicResolution::Mended(forWindow).lowTierFps > 0.0f &&
                                          forWindow.windowHeight != m_resolutionConfig.windowHeight;
                if (forWindow.minScale != m_resolutionConfig.minScale || forWindow.emergencyScale != m_resolutionConfig.emergencyScale ||
                    qualityMoved) {
                    m_resolutionConfig = forWindow;
                    if (!m_scalePinned) {
                        // E50: a ceiling the game asked for is worked out again for the new window (its floor may have
                        // moved under it), so a rotation does not drop it.
                        m_dynamicResolution->Reconfigure(
                            m_cappedFraction > 0.0f
                                ? DynamicResolution::ForRequest(m_declaredResolution, windowHeight, m_controllerStartScale,
                                                                RenderScaleMode::Capped, m_cappedFraction,
                                                                m_dynamicResolution->LoopPaced())
                                : m_resolutionConfig);
                        m_editorLayer->SetRenderScale(m_dynamicResolution->Scale());
                    }
                } else if (!m_scalePinned) {
                    // E50: a scene's remembered size was a share of the old window (nothing to forget for a game that notes
                    // no scenes).
                    m_dynamicResolution->ForgetScenes();
                }
            }
            // E47: the player's request (a game's options row), before this frame's time is judged. One that asks for what the
            // picture already is changes nothing (a Reconfigure forgets what was learned).
            RenderScaleRequest request;
            if (m_renderScaleControl.TakeRequest(&request)) {
                if (!DynamicResolution::RequestIsApplied(request.mode, request.fraction, m_scalePinned, m_pinnedFraction,
                                                         m_cappedFraction)) {
                    // The configuration each pick asks for is DynamicResolution::ForRequest's. A pin is worked out for the
                    // window m_resolutionConfig was (it is ForWindow of the declaration for that height, so this is the pin
                    // E47 made, field for field).
                    float ceiling = 0.0f;
                    if (request.mode == RenderScaleMode::Fixed) {
                        m_dynamicResolution->Reconfigure(DynamicResolution::ForRequest(m_declaredResolution,
                                                                                       m_resolutionConfig.windowHeight,
                                                                                       m_controllerStartScale,
                                                                                       RenderScaleMode::Fixed, request.fraction));
                        m_scalePinned = true;
                        m_pinnedFraction = request.fraction;
                        m_cappedFraction = 0.0f;
                    } else {
                        // Back to the controller's own choice (or, E50, the controller under a ceiling), from where a launch
                        // starts and not from the size that was held: a small held picture on a loop the display paces would
                        // never be lifted (a rise needs 110 fps there). A ceiling starts at the ceiling. (windowHeight is the
                        // swapchain's height, read above in this frame.)
                        m_resolutionConfig = DynamicResolution::ForWindow(m_declaredResolution, windowHeight);
                        const bool paced = m_dynamicResolution->LoopPaced();
                        const DynamicResolutionConfig config =
                            DynamicResolution::ForRequest(m_declaredResolution, windowHeight, m_controllerStartScale,
                                                          request.mode, request.fraction, paced);
                        m_dynamicResolution = std::make_unique<DynamicResolution>(config);
                        m_dynamicResolution->SetLoopPaced(paced);
                        m_dynamicResolution->SetFrameCap(static_cast<float>(m_limiter.Limit()));
                        // E50: the new controller takes up the scene the game is in (adopted where it is, with no settle).
                        if (!m_sceneKey.empty()) m_dynamicResolution->EnterScene(m_sceneKey, m_sceneLines);
                        m_scalePinned = false;
                        m_pinnedFraction = 0.0f;
                        const bool capped = request.mode == RenderScaleMode::Capped;
                        m_cappedFraction = capped ? request.fraction : 0.0f;
                        if (capped) ceiling = config.maxScale;
                    }
                    m_editorLayer->SetRenderScale(m_dynamicResolution->Scale());
                    if (request.mode == RenderScaleMode::Capped) {
                        SUPERSONIC_LOG_INFO("SupersonicApp") << "Dynamic resolution: capped at " << ceiling << " (asked by the game).";
                    } else {
                        SUPERSONIC_LOG_INFO("SupersonicApp") << "Dynamic resolution: "
                                                             << (request.mode == RenderScaleMode::Fixed ? "held at " : "automatic from ")
                                                             << m_dynamicResolution->Scale() << " (asked by the game).";
                    }
                }
            }
            // E50: the scene the game noted (opt-in: a game that notes none never gets here). Taken after the request, so a
            // controller built by it hears of the scene; the frame the note came from (the load) is the first the scene's
            // settle counts.
            std::string sceneKey;
            std::uint32_t sceneLines = 0;
            if (m_renderScaleControl.TakeScene(&sceneKey, &sceneLines) && !sceneKey.empty() &&
                (sceneKey != m_sceneKey || sceneLines != m_sceneLines)) {
                // The same scene with other lines (a zoom) is no visit: only its quality floor moved.
                const bool sameScene = sceneKey == m_sceneKey;
                m_sceneKey = std::move(sceneKey);
                m_sceneLines = sceneLines;
                if (m_dynamicResolution->EnterScene(m_sceneKey, m_sceneLines)) {
                    m_editorLayer->SetRenderScale(m_dynamicResolution->Scale());
                }
                const std::string where = (m_dynamicResolution->Tiered()
                                               ? std::to_string(std::lround(m_dynamicResolution->TierFps())) + " fps tier at "
                                               : std::string("at "));
                if (sameScene) {
                    SUPERSONIC_LOG_INFO("SupersonicApp") << "Dynamic resolution: scene " << m_sceneKey << " now " << m_sceneLines
                                                         << " lines: " << where << m_dynamicResolution->Scale() << ", quality floor "
                                                         << m_dynamicResolution->QualityScale() << ".";
                } else {
                    SUPERSONIC_LOG_INFO("SupersonicApp") << "Dynamic resolution: scene " << m_sceneKey << ", " << m_sceneLines
                                                         << " lines: " << where << m_dynamicResolution->Scale()
                                                         << (m_dynamicResolution->LastSceneRemembered() ? " (remembered)."
                                                                                                        : " (first visit).");
                }
            }
        }
        if (m_perf && m_dynamicResolution) {
            const int preset = m_perf->TakePresetRequest();
            if (preset >= 0) {
                const float fixed = PerfOverlay::PresetScale(preset);
                m_scalePinned = fixed > 0.0f;
                m_pinnedFraction = 0.0f;
                // E50: a measurement's size, or Auto (the game's own configuration), lifts a ceiling.
                m_cappedFraction = 0.0f;
                if (fixed > 0.0f) {
                    m_dynamicResolution->Reconfigure(DynamicResolution::Pinned(m_resolutionConfig, fixed));
                    m_editorLayer->SetRenderScale(m_dynamicResolution->Scale());
                } else {
                    // Auto starts again as a launch does. A Reconfigure would keep the size the measurement held, which a loop
                    // paced by the display or by a frame limit may never lift.
                    restartDynamicResolution();
                }
                m_perf->SetActivePreset(preset);
                SUPERSONIC_LOG_INFO("SupersonicApp") << "Perf: size " << PerfOverlay::PresetName(preset) << ", scale "
                                                     << m_dynamicResolution->Scale() << ".";
            }
        }
        // E50, where the tiers are in force or the game noted a scene (a ceiling, which has no tiers, included; NoteResume's own
        // guard): a resume settles the controller as a scene's entry does, and the frames of a window without focus (a
        // phone's quarter-second of frames after it starts leaving, the editor behind another window) are not fed to it at
        // all. For a controller with neither, E47's, both lines below change nothing. The focus is the window's as this
        // iteration's events left it (ApplyCursorMode, above), at the end of the frame rawDelta measured.
        const bool sceneController =
            m_dynamicResolution && (m_dynamicResolution->Tiered() || m_dynamicResolution->HasScene());
        if (sceneController && m_resumeForController) m_dynamicResolution->NoteResume();
        m_resumeForController = false;
        const bool observeFrame = m_dynamicResolution && !(sceneController && !Input::WindowFocused());
        // The whole iteration, a frame limit's sleep included: the GPU draws during that sleep, so the time without it would
        // show room that may not be there. The controller knows the cap (followFrameCap) and judges against it.
        const bool resized = observeFrame && m_dynamicResolution->ObserveFrame(rawDelta, frameWaitSeconds);
        // A change of tier names its own scale, so a resize it made is logged once, by its own line below.
        const DynamicResolution::TierChange tierChange =
            observeFrame ? m_dynamicResolution->TakeTierChange() : DynamicResolution::TierChange::None;
        if (resized) {
            m_editorLayer->SetRenderScale(m_dynamicResolution->Scale());
            if (tierChange == DynamicResolution::TierChange::None) {
                SUPERSONIC_LOG_INFO("SupersonicApp") << "Dynamic resolution: scale " << m_dynamicResolution->Scale()
                                                     << " (median frame " << m_dynamicResolution->LastMedianMilliseconds()
                                                     << " ms)"
                                                     << (m_dynamicResolution->LastChangeWasARevert()
                                                             ? ": the last step down did not speed the frame up, taken back."
                                                             : (m_dynamicResolution->LastChangeWasARise() ? ": a rise." : "."));
            }
        }
        if (tierChange != DynamicResolution::TierChange::None) {
            switch (tierChange) {
            case DynamicResolution::TierChange::Down:
                SUPERSONIC_LOG_INFO("SupersonicApp") << "Dynamic resolution: " << m_dynamicResolution->TierFps() << " fps tier at "
                                                     << m_dynamicResolution->Scale() << ": " << m_resolutionConfig.targetFps
                                                     << " fps did not hold at " << m_dynamicResolution->QualityScale() << ".";
                break;
            case DynamicResolution::TierChange::Probe:
                SUPERSONIC_LOG_INFO("SupersonicApp") << "Dynamic resolution: " << m_dynamicResolution->TierFps() << " fps tier at "
                                                     << m_dynamicResolution->Scale() << " on trial.";
                break;
            case DynamicResolution::TierChange::ProbeFailed:
                if (m_dynamicResolution->ProbeFailures() >= DynamicResolution::kMaxProbeFailures) {
                    SUPERSONIC_LOG_INFO("SupersonicApp") << "Dynamic resolution: back to " << m_dynamicResolution->TierFps() << " fps at "
                                                         << m_dynamicResolution->Scale() << "; no more tries in this scene.";
                } else {
                    SUPERSONIC_LOG_INFO("SupersonicApp") << "Dynamic resolution: back to " << m_dynamicResolution->TierFps() << " fps at "
                                                         << m_dynamicResolution->Scale() << "; next try in "
                                                         << m_dynamicResolution->TierHoldSeconds() << " s.";
                }
                break;
            case DynamicResolution::TierChange::None:
                break;
            }
        }
        if (m_dynamicResolution) m_renderScaleControl.Publish(true, m_dynamicResolution->Scale());

        m_editorLayer->ApplyPendingResize();

        // Whose pointer shape this is, before ImGui's backend can write it: NewFrame ends in a write of the cursor mode that, for
        // any mode but a locked pointer, is Normal. While the engine owns the mode (anything but Normal) ImGui is told to leave it.
        ApplyCursorShapeOwnership(ImGui::GetIO(), m_cursorDriver.Plan().OwnsShape());

        // NewFrame computes WantCaptureMouse/Keyboard for THIS frame, which is
        // what lets the camera know whether the UI owns the input. Running the
        // camera before this could only ever consult the previous frame's flags.
        m_renderer->NewImGuiFrame();

        // Devices are read once, here, and every consumer queries the snapshot.
        // Polling per-consumer would give two systems different answers within
        // the same frame, and edge detection would fire more than once.
        InputPolling::Poll(*m_window);

        // THE ON-SCREEN CONTROLS (HU14): this frame's fingers, against the view BuildUI of the frame before published and inside the window's safe area, write their named
        // actions and axes before anything reads input (the ticks, the camera, the HUD). Not while editing (a scene's stick is a thing being placed, not held) or while
        // the window does not have the focus.
        {
            const SafeAreaInsets safe = SafeArea::Get();
            TouchControls::UpdateFromInput(m_registry, {safe.left, safe.top, safe.right, safe.bottom}, !m_playMode.IsEditing() && Input::WindowFocused(),
                                           [this](const glm::vec2& point, int32_t layer, int32_t z) {
                                               return UISystem::BlockingAbove(m_registry, ImGui::GetFont(), point, layer, z);
                                           });
        }

        // What a tick asked of the motors last frame, sent now that this frame's pads are known (S12).
        PumpRumble();
        // WHO OWNS THE POINTER, decided here and not in BuildUI (S14, UIInput.hpp): the ticks below read the ViewportInfo the frame before published, and BuildUI
        // runs after them, so a decision made there reaches a tick one frame late - which a touch pointer, jumping to the finger at the press, makes wrong at once.
        // This lowers ViewportInfo::pointerOverGame while the UI owns the pointer (a press on, or a drag that began on, a button, field or blocking panel) and is
        // overwritten by the next BuildUI publication and re-decided by the next frame's pass. The pointer is the ENGINE's snapshot (it is what a recording keeps),
        // never ImGui's. A scene with nothing interactive lays nothing out.
        UISystem::ResolvePointerOwner(m_registry, ImGui::GetFont(), Input::MousePosition(),
                                      Input::IsMouseButtonDown(MouseButton::Left),
                                      Input::EffectiveCursorMode() != CursorMode::Locked);

        const ImGuiIO& io = ImGui::GetIO();

        // Edit mode flies the editor's own camera; play mode drives the
        // scene's. Before this the two were the same object, so positioning the
        // view in the editor silently authored the game camera.
        if (m_playMode.IsEditing()) {
            m_editorLayer->GetEditorCamera().Update(*m_window, deltaTime,
                                                    m_editorLayer->IsViewportHovered());
        } else {
            // Both gates, because they cover different things and this camera
            // reads Input's RAW key snapshot, which no veto touches - only
            // actions and axes are silenced while a name is being typed.
            // io.WantTextInput knows about ImGui's own widgets;
            // TextCaptureActive knows about the HUD's, and a packaged game has
            // only the second kind - so without it, typing a name into a field
            // flies the camera forward, unconditionally, in exactly the shipped
            // game this was built for.
            //
            // Whether the camera may be flown AT ALL is the camera's own answer
            // now, and it is checked inside Update rather than here: these two
            // say who owns the device this frame, which is a different question
            // from whether this scene wants a fly camera.
            CameraSystem::Update(m_registry, deltaTime,
                                 m_editorLayer->IsViewportFocused() && !io.WantTextInput &&
                                     !Input::TextCaptureActive(),
                                 m_editorLayer->IsViewportHovered());
        }

        // Gameplay only runs in play mode. The editor used to simulate
        // permanently, so a scene could never be authored and then tried.
        const bool stepping = m_playMode.ConsumeSingleStep();

        // The game's pacing dial (core/TimeControl.hpp), in the registry's context. The editor's own Pause above
        // is the editor's; this one is the game's, and a game's own pause menu works through it.
        TimeControl& timeControl = TimeControl::Get(m_registry);

        // THE FRAME TURNS TO THE SIMULATION (core/SimulationDriver.hpp, PreSimulate): nothing is going to consume this frame's input edges, so they
        // are dropped (the editor's pause, a scrub, the game's own pause menu: the expression is evaluated HERE, where the discard stood, with the
        // editor's play state read now); every layer whose scene was replaced is told, before the first tick that could read a stale handle; and
        // the paused flag is cleared, so a frame whose simulate block does not run reads not paused.
        m_driver.PreSimulate(!(m_playMode.ShouldSimulate() || stepping) || TimeTravelDebugger::IsRewinding() ||
                             timeControl.DiscardsQueuedInput());

        // THE EDITOR'S PAUSE REACHES THE SOUND (S11): while the simulation is stopped (Edit, Pause) the groups that follow it
        // (Sfx, Voice, Ambient and a game's own: AudioEngine::SetGroupPausesWithSimulation) are paused, and Music, Ui and Master are not.
        // A packaged game is always playing, so this never pauses anything there. A frame that steps is paused too: a stepped frame
        // advances the world, not the sound. Repeating the same value costs nothing.
        m_audioEngine->SetSimulationPaused(!m_playMode.ShouldSimulate());

        if (m_playMode.ShouldSimulate() || stepping) {
        if (!TimeTravelDebugger::IsRewinding()) {
            // THE TICK, as one function (core/SimulationDriver.hpp): the clock and the values taken once a frame, the
            // pacer's BeginFrame, the ticks with their twenty steps and both of their breaks, EndFrame, the dropped
            // seconds, alpha and the stall guard. The two gates around it are the editor's and stay here. What the
            // frame hands it is the delta the simulation is fed, the time the clamp threw away, whether the editor
            // stepped, and whether nobody is watching (--frames: the stall guard's "nobody to resume a pause").
            m_driver.Simulate({deltaTime, clampedAway, stepping, m_options.maxFrames > 0});
            // The ticks the frame ran, for the perf readout: the pacer counts them in EndTick and zeroes them only in
            // BeginFrame, so this is the value the block used to store between EndFrame and alpha.
            m_perfTicks = m_pacer.Ticks();

            // And the frame is drawn between the last two ticks (Interpolate, by the pacer's own alpha, the float the block stored in the clock).
            m_driver.Interpolate();

            { SUPERSONIC_PROFILE(Audio);     AudioSystem::Update(m_registry, *m_audioEngine, deltaTime); }
            // The engine's own per-frame animation advances by the time the WORLD was fed (the frame's delta, to
            // the bit, at the dial's defaults), so skeletal animation and engine particles slow down with the
            // world, freeze when it is paused, hit-stopped or held, and are not run ahead of it. Audio does not
            // follow: it ignores its delta, and pitching or pausing sound is a separate piece of work.
            { SUPERSONIC_PROFILE(Animation); AnimationSystem::Advance(m_registry, *m_animationLibrary, timeControl.worldDelta); }
            // The surface shaders' time (HK9): the world's and the frame's, as animation is fed.
            SurfaceClock::Get(m_registry).Advance(timeControl.worldDelta, deltaTime);
            // A clip's `cue:<path>` events become requests for the audio system's NEXT update (a clip's `fx:` events are refused: S27).
            AnimationFeedback::DispatchSkeletal(m_registry);
            // With the library, an emitter on a socket spawns at the joint as last frame drew it (HK2).
            { SUPERSONIC_PROFILE(Particles); ParticleSystem::Update(m_registry, timeControl.worldDelta, m_animationLibrary.get()); }
            // The weapon effects (HP9) age, move and follow by the world's delta, as the particles do, and freeze with them. Nothing for a game that plays none.
            { SUPERSONIC_PROFILE(Particles); EffectsWorld::Advance(m_registry, timeControl.worldDelta, m_animationLibrary.get()); }

            // The per-frame half (the layers' OnUpdate, handed the frame's delta), after the engine's own systems and before the
            // world transforms are resolved below - so a layer that moves something has it rendered this frame rather than next.
            m_driver.UpdateLayers(deltaTime);

            // THE EDITOR ONLY, and it was not gated at all.
            //
            // This is a scrubbing tool: it exists so somebody watching the
            // editor can drag a slider back through the last twenty seconds,
            // and there is no slider in a packaged game. But it was gated on
            // play mode rather than on being the editor, and a packaged game is
            // ALWAYS in play mode - so every shipped build paid for it, every
            // frame, with nothing able to read the result.
            //
            // What it costs is not small. EntityStateSnapshot is 68 bytes once
            // padded and MAX_HISTORY_FRAMES is 1200, so a scene of eight
            // thousand entities holds 653 MB of history a player cannot reach,
            // on top of an O(N) walk with a try_get each and 1200 live vectors
            // being trimmed from the front.
            //
            // Not on a frame the dial stopped and that ran no tick: the world did not change, and a few
            // seconds of identical frames would push everything worth scrubbing back through out of its
            // 1200 entries.
            if (!m_manifest.isGame && !(m_pacer.Ticks() == 0 && timeControl.Stopped())) {
                TimeTravelDebugger::RecordFrame(m_registry, static_cast<float>(currentTime));
            }
        }
        }

        // Resolve the parent/child graph before the editor runs, so the gizmo
        // and viewport picking operate on current world matrices rather than
        // last frame's.
        m_driver.ResolveWorldTransforms();

        // Editor UI runs after the systems and before rendering, so gizmo drags
        // and inspector edits appear in the same frame instead of one late.
        m_editorLayer->SetPlayMode(&m_playMode);
        m_editorLayer->SetMaterialLibrary(m_materialLibrary.get());
        m_editorLayer->SetAnimationLibrary(m_animationLibrary.get());
        m_editorLayer->SetRenderStats(m_renderer->GetRenderStats());
        // The FRAME's, not the tick's: a count that showed only the last tick
        // would flicker on any frame that ran more than one.
        m_editorLayer->SetContacts(m_driver.FrameContacts());
        m_editorLayer->SetGpuTimings(m_gpuTimersAsked ? &m_renderer->GetGpuTimings() : nullptr);
        m_editorLayer->SetAudioEngine(m_audioEngine.get());
        if (const auto* sim = m_registry.ctx().find<SimCounts>()) {
            if (sim->physicsSteps > 0) m_lastSteppedSimCounts = *sim;
            m_editorLayer->SetSimCounts(&m_lastSteppedSimCounts);
        }
        m_editorLayer->SetScriptHostInfo(m_hotReload->IsLoaded(),
                                         m_hotReload->GetStatus(),
                                         m_hotReload->GetReloadCount());
        { SUPERSONIC_PROFILE(EditorUI);    m_editorLayer->BuildUI(m_registry, *m_window); }
        if (m_perf && m_perf->Drawing()) m_perf->Draw(m_perfEnv);

        // After BuildUI, not inside it. A queued scene load clears and refills
        // the registry, and BuildUI runs while every panel is iterating views
        // over it - performing the load there invalidates what the caller is
        // walking. This is the same reason the viewport resize is deferred to
        // the top of the frame.
        //
        // Driven here rather than by the editor because the request no longer
        // has to come from one: a layer or a script can queue a load, and in a
        // packaged game neither the menu nor the level that asked for it knows
        // the editor exists. (ApplyPendingSceneLoad is the driver's; the editor's reaction to a
        // load is the hook this app gave it, which reads m_editorLayer when it is called.)
        m_driver.ApplyPendingSceneLoad();

        // A few decoded assets are uploaded a frame (card X4, step 4): the registries' own Acquire, for entries a worker has finished, so the swap that follows finds them in
        // memory and on the device. Outside the tick, after the load, on the thread that owns the registries; in no hash and no recording. Nothing is Ready unless a game asked for a
        // prefetch, so a frame that never did costs a lock and an empty listing.
        if (AssetPrefetch::Get().Enabled()) m_sceneManager.PrewarmStep(kPrewarmUploadsPerFrame);

        // A load replaces every entity, so last frame's pairs describe a scene
        // that no longer exists: carrying them would report an Exit for handles
        // that have been recycled into different entities. Clearing in edit mode
        // generally is the same argument - nothing simulates there, so entering
        // Play must start from no contacts rather than from whatever was
        // touching when Stop was pressed.
        if (m_playMode.IsEditing()) {
            m_contactTracker.Clear();
            // The frame's contacts were never cleared in edit mode, so after Stop the editor's "Contacts: N" kept the last Play
            // frame's number, and the debug view would have drawn ghosts of a world that is gone.
            m_driver.ClearContactViews();
        }

        // The end of the frame's input (CloseFrameInput): clicks nothing is going to consume are dropped, and the tracker is published again
        // because a scene load clears the registry. The play state is read HERE, after the call that builds the UI, because the
        // editor can press Stop there; it is the live one, which the click discard reads as well as the state the frame began with.
        m_driver.CloseFrameInput(m_playMode.ShouldSimulate());
        // A cursor the engine draws itself (HS21), over everything the UI put down, at the pointer polled above.
        if (const auto quad = m_cursorDriver.Quad(Input::MousePosition())) {
            ImGui::GetForegroundDrawList()->AddImage(static_cast<ImTextureID>(quad->texture), ImVec2(quad->min.x, quad->min.y), ImVec2(quad->max.x, quad->max.y));
        }
        { SUPERSONIC_PROFILE(ImGuiRender); ImGui::Render(); }

        // Again, because the editor may have moved, reparented or created
        // entities. Rendering reads world matrices, so they must reflect what
        // the user just did rather than lagging a frame behind it.
        m_driver.ResolveWorldTransforms();

        // Shared materials resolve onto their components before the renderer
        // reads them, so an edit to one asset shows on every entity using it in
        // the same frame.
        MaterialSystem::Sync(m_registry, *m_materialLibrary);

        // AFTER Sync, and per frame in BOTH modes.
        //
        // After, because Sync copies a shared asset's numbers over every entity
        // using it, and a sprite's cell is per entity by design - the comment on
        // MaterialComponent::uvScale says so in as many words, since twenty
        // flames share one material and each is on its own frame. Running this
        // first would leave the order deciding whether a flipbook survives being
        // linked to an asset.
        //
        // In both modes, because the clock is gated on play and showing a cell
        // is not. Without this an authored sprite drew its whole sheet in the
        // editor until Play was pressed, which is the thing the orthographic
        // viewport exists to prevent.
        SpriteAnimationSystem::Apply(m_registry);

        // The scene's look, handed to the pass that applies it. Pushed every
        // frame rather than on change: the offscreen target and its bloom pass
        // are rebuilt whenever the viewport resizes, so a value written once
        // would be lost the first time the panel edge is dragged.
        if (auto* bloom = m_editorLayer->GetOffscreen().GetBloom()) {
            // The grain moves with the frame clock that surface shaders read (core/SurfaceClock.hpp).
            const auto* clock = m_registry.ctx().find<SurfaceClock>();
            bloom->SetSettings(PostSettingsFor(m_registry.ctx().find<RenderSettings>(), clock != nullptr ? clock->real : 0.0,
                                               Accessibility::Of(m_registry).colourVision));
        }

        // Mesh and texture uploads submit their own transfers, so they happen
        // here rather than mid-recording.
        // Register whatever the scene currently names, so a path that arrives
        // by drag-and-drop or by loading a scene starts being watched without
        // anyone remembering to say so. Watch() returns immediately for a path
        // it already knows, so this is a hash lookup per asset per sweep.
        //
        // Not every frame (S31): on the first, every eighth after it, when a scene was loaded and when a drag-drop ended. The sweep is a hash lookup per
        // path, and a scene that has not changed names the same paths as it did a frame ago. A path that arrives between two sweeps is watched up to
        // eight frames late, which is sooner than a person can save a file they have only just named.
        const bool dragDropActive = ImGui::GetDragDropPayload() != nullptr;
        if (m_dragDropWasActive && !dragDropActive) m_assetSweepPacer.Request();
        m_dragDropWasActive = dragDropActive;
        // A scene load (the file, Play's Stop, an undo: every one bumps SceneGeneration) names new paths all at once.
        if (m_sweepSignal.Moved(m_registry)) m_assetSweepPacer.Request();
        if (m_manifest.assetWatching && m_assetSweepPacer.Due()) {
            SUPERSONIC_PROFILE(AssetWatch);
            // One table of every path a scene can hold (core/AssetRefs.hpp), which the rename repointer reads too. The list that was here, written out
            // component by component, had no gloss map, no reflection probe and no scene HDRI, and said in a comment why it had no overlay: a 2D game
            // names hundreds (Magic Portals ships 730 lightmaps), `Watch` never forgets a path and each watched path is a look every interval, which
            // is why the overlay is a tier of its own and stays out until a game asks for it. The table has the cue's clips as well, the way the
            // sweep did, and the material's `materialPath` beside the three paths MaterialSystem::Sync copies out of it (editing a .material changes
            // nothing without it, and editing one to name ANOTHER texture would leave the old one watched and the new one not).
            //
            // The overlay is a game's to ask for (`assetWatchOverlays`), and the pictures' `.meta` sidecars are watched in the editor only: a
            // packaged game's players do not re-import a texture while it runs, and each sidecar is one more look every interval.
            AssetRefs::WatchAll(m_registry, m_assetWatcher,
                                AssetRefs::WatchPolicy{.bulk = m_manifest.assetWatchOverlays, .meta = !m_manifest.isGame});
            // And every data asset the world has read (HU16), which no component names: a game asks for them by path.
            if (const DataAssetRegistry* data = DataAssetRegistry::Find(m_registry)) {
                for (const std::string& path : data->Paths()) m_assetWatcher.Watch(path);
            }

            // And, in the editor, the file of the open scene (S31): an edit made to it in another program. Moved with the scene: the one it was
            // watching is forgotten when another is opened or the scene is saved under another name.
            if (!m_manifest.isGame) {
                const std::string& open = m_sceneManager.CurrentPath();
                if (open != m_watchedScenePath) {
                    if (!m_watchedScenePath.empty()) m_assetWatcher.Forget(m_watchedScenePath);
                    m_watchedScenePath = open;
                }
                if (!open.empty()) m_assetWatcher.Watch(open);
            }
        }

        {
            SUPERSONIC_PROFILE(ResourceSync);
            RenderSystem::SyncResources(m_registry,
                                        m_renderer->GetMeshRegistry(),
                                        m_renderer->GetTextureRegistry(),
                                        m_animationLibrary.get(), m_renderer->GetSurfaceShaders());
        }

        // Poses are evaluated every frame regardless of play mode, so the
        // inspector can scrub an animation and see the result in the same frame.
        // Only the CLOCK is gated on play mode, above.
        //
        // After SyncResources, not before: SyncResources rewrites the render
        // bounds from the static mesh, and the pose bounds have to be the last
        // word or an animated character is culled against its bind pose.
        {
            SUPERSONIC_PROFILE(PoseEvaluation);
            AnimationSystem::SyncSkeletons(m_registry, *m_animationLibrary);
            AnimationSystem::EvaluatePoses(m_registry, *m_animationLibrary);
            // SOCKETS (S18, core/SocketSystem.hpp): a prop that rides a joint is placed from the pose just evaluated, and what it and
            // its children were is kept so the next frame can put it back (Restore, at the top of the loop). Presentation only.
            SocketSystem::Apply(m_registry, *m_animationLibrary);
        }

        // A game's trim or report (HU13) and --report-resources: here, where every component has been resolved for this frame and nothing of it is recorded
        // yet. A frame that asked for nothing compares two counters.
        serviceResources(m_resourceSignal.Moved(m_registry), false);

        // Whichever camera the viewport is showing - the same choice the
        // editor makes for picking and the gizmo, so all three agree on WHICH
        // camera it is. (The picture is drawn from a copy of it, made below;
        // the editor's picking and its handles go through the same copy without
        // the shake unless the rig asks for it: CameraPresentation::PickingCamera.)
        const CameraComponent* renderCamera = &m_editorLayer->GetEditorCamera().Get();
        entt::entity renderCameraEntity = entt::null;
        if (!m_playMode.IsEditing()) {
            if (const auto camEntity = FindPrimaryCamera(m_registry); camEntity != entt::null) {
                renderCamera = &m_registry.get<CameraComponent>(camEntity);
                renderCameraEntity = camEntity;
            }
        }

        // THE 2D CAMERA RIG's picture (S16, core/CameraPresentation.hpp): the copy of the camera the renderer draws (fit, shake, snap), and
        // the parallax shift on the world matrices of the layers that have one. Presentation only: the camera the simulation reads is not
        // written, and the matrices are put back after DrawFrame below. A camera with no rig is drawn as it is (the copy is the camera), and
        // the editor's own camera is never a game camera, so none of this runs in edit mode.
        CameraComponent presentedCamera;
        std::vector<CameraPresentation::SavedTranslation> parallaxSaved;
        if (renderCameraEntity != entt::null) {
            const VulkanOffscreen& target = m_editorLayer->GetOffscreen();
            presentedCamera = CameraPresentation::Make(m_registry, renderCameraEntity, *renderCamera, target.GetWidth(), target.GetHeight());
            const float parallaxStep = CameraPresentation::PixelStep(m_registry, renderCameraEntity, presentedCamera, target.GetHeight());
            CameraPresentation::ApplyParallax(m_registry, glm::vec2(renderCamera->position.x, renderCamera->position.y), parallaxStep, parallaxSaved);
            renderCamera = &presentedCamera;
        }

        // HP2: the other cameras that draw over it (core/CameraViews.hpp), from this view's pose through their own lenses. The editor's camera has none.
        std::vector<CameraComponent> overlays;
        if (renderCameraEntity != entt::null) {
            std::size_t dropped = 0;
            overlays = CameraViews::ComposeOverlays(m_registry, renderCameraEntity, *renderCamera, &dropped);
            // HP10: a view-model's view trails the main one (core/ViewSway.hpp), over the frame's world time, so a pause holds it.
            ViewSway::PresentOverlays(m_registry, renderCameraEntity, *renderCamera, TimeControl::Get(m_registry).worldDelta, overlays);
            if (dropped > 0 && !m_overlayCapReported) {
                m_overlayCapReported = true;
                SUPERSONIC_LOG_WARN("SupersonicApp") << dropped << " camera(s) over the main one are not drawn: at most "
                                                     << CameraViews::kMaxOverlayViews << " are, the highest priorities (logged once)." << std::endl;
            }
        }

        // --screenshot-ui reads the swapchain image, which is only readable
        // until it is presented, so the copy is asked of this frame before it
        // is drawn; the top of the next iteration writes it.
        if (m_options.ReadsBackSwapchain(frame) && m_renderer->CanCaptureSwapchain()) {
            m_renderer->CaptureSwapchainThisFrame();
        }

        // The physics debug view, into the world-space shapes the renderer consumes next: after the second transform pass, so
        // it draws where the frame shows each body, and only when a switch is on. It reads the registry and never writes a
        // component; what it drew is kept for the editor's statistics panel (the renderer clears the shapes) and the
        // [DebugDraw] block.
        if (auto* debugView = m_registry.ctx().find<DebugDrawSettings>()) {
            if (debugView->Any()) {
                m_registry.ctx().insert_or_assign<DebugDrawStats>(
                    DebugDraw::Emit(m_registry, m_worldShapes, *debugView, &m_driver.DebugContacts().Held()));
            } else if (auto* drawn = m_registry.ctx().find<DebugDrawStats>(); drawn != nullptr && drawn->TotalLines() + drawn->droppedVertices > 0) {
                *drawn = DebugDrawStats{};
            }
        }
        // And what the scripts of the last tick drew (ABI 14.19), with or without a switch of the view on.
        if (const auto* ticked = m_registry.ctx().find<DebugTickLayer>()) {
            if (auto* drawn = m_registry.ctx().find<DebugDrawStats>()) ScriptDebugBlock::AppendTo(*ticked, m_worldShapes, *drawn);
        }

        // Timed from inside, in four parts. One zone around this call said
        // 6.08 ms and could not say how much of it was work.
        m_renderer->DrawFrame(m_registry,
                              m_editorLayer->GetOffscreen(),
                              ImGui::GetDrawData(),
                              *renderCamera,
                              overlays);
        CameraPresentation::RestoreParallax(m_registry, parallaxSaved);
        if (!loggedFirstFrame) {
            loggedFirstFrame = true;
            SUPERSONIC_LOG_INFO("SupersonicApp") << "First DrawFrame returned.";
        }
        // A rebuild of the swapchain happens inside DrawFrame; whoever asks what is in force next is told.
        reportPresentChange();
        // The frame limit, at the END of the iteration and nowhere else: after the frame is handed to the GPU, outside every tick,
        // so the sleep holds up nothing the simulation computes - it only moves when the next iteration starts, and the
        // accumulator pays the ticks that owes by the real elapsed time.
        m_limiter.EndOfFrame();
    }

    m_recordingSession.Finish(m_registry, m_options.recordPath, std::cout);
    // The verdict lines keep their words (scripts and the corpus compare them): this is one more, when a run that diverged had loaded the plugin again.
    if (m_recordingSession.Diverged()) {
        const std::string note = PluginReloadNote(m_hotReload->GetReloadCount() - m_pluginLoadsAtStartup);
        if (!note.empty()) std::cout << note << std::endl;
    }

    // Whatever else wrote the window's cursor mode during the run (InputPolling::ApplyCursorMode puts it back and counts it). Silent
    // on a run where nothing did, which is every run once the engine owns the pointer's shape.
    if (const int overrides = InputPolling::CursorModeOverrides(); overrides > 0) {
        SUPERSONIC_LOG_WARN("SupersonicApp") << "The cursor mode was changed behind the engine's back " << overrides
                                             << " time(s) this run." << std::endl;
    }

    SUPERSONIC_LOG_INFO("SupersonicApp") << "Window close requested. Waiting for GPU idle..." << std::endl;
    if (m_vulkanDevice && m_vulkanDevice->GetDevice()) {
        // Named in the log, and thrown on as before: a lost device at the close is a failure, which the
        // game's own handler reports.
        try {
            m_vulkanDevice->GetDevice().waitIdle();
        } catch (const std::exception& error) {
            SUPERSONIC_LOG_ERROR("SupersonicApp") << "Waiting for the GPU to idle failed: " << error.what();
            throw;
        }
    }
}

void SupersonicApp::applyPresentRequests(long long frame) {
    // `--present a,b`: the one switch, through the call a game makes, at a frame that no capture is owed for - the frame a rebuild
    // happens in is not drawn, so a capture owed for it would write the picture before (or, for --screenshot-ui, fail the run) -
    // that is not the half-way frame the deferred-destruction self-check uses (its waitIdle would hide what the check is for), and
    // not the last (LaunchOptions::CanSwitchPresentAt, which the parser holds a frame to: a run whose every frame owes a capture is
    // refused there, so a run that asked for a switch cannot have no frame to make it in). The first such frame at or after a third
    // of the run.
    if (!m_presentSwitched && m_options.CanSwitchPresentAt(frame)) {
        m_presentSwitched = true;
        SUPERSONIC_LOG_INFO("SupersonicApp") << "--present: switching to " << PresentPreferenceName(m_options.presentSwitchTo)
                                             << " at frame " << frame << " of " << m_options.maxFrames << "." << std::endl;
        m_windowControl->SetPresentPreference(m_options.presentSwitchTo);
    }

    const WindowControl::PresentRequests requests = m_windowControl->TakePresentRequests();
    if (!requests.Any()) return;
    if (requests.setPreference) m_renderer->RequestPresentPreference(requests.preference);
    if (requests.setLimit) {
        if (!GameRuntime::GameLimitIsHonoured(m_options)) {
            // A capture or a replay must not slow to real time, and nothing a game asks may make it: only --max-fps, which was
            // asked of this run by whoever started it, limits under --fixed-step. Said once, since a menu may ask every frame.
            if (!m_notedFixedStepLimit) {
                m_notedFixedStepLimit = true;
                SUPERSONIC_LOG_INFO("SupersonicApp") << "--fixed-step: a frame limit of " << requests.limitHz
                                                     << " Hz was asked for and is ignored, so the run does not slow to real time (--max-fps "
                                                        "still holds here)." << std::endl;
            }
        } else {
            // Any request a game makes while the run is live wins over BOTH starts (the command line's and the manifest's): a
            // settings row has to work, and the start values are starts, not pins. Only --fixed-step, above, refuses a game's limit.
            m_limiter.SetLimit(requests.limitHz);
            m_frameRateControl.SupersededBy(requests.limitAsk);   // the one asked last wins, whichever door it came through
#if SUPERSONIC_WINDOW_GLFW
            InputPolling::SetKeepShortPresses(m_limiter.Limit() > 0);
#endif
        }
    }
}

void SupersonicApp::applyFrameRateRequest() {
    // Every frame, asked or not: the present mode changes with a new swapchain, and the limit through the other door.
    if (!m_frameRateControl.Step(m_options, m_limiter, m_swapchain->PresentModeName())) return;
#if SUPERSONIC_WINDOW_GLFW
    InputPolling::SetKeepShortPresses(m_limiter.Limit() > 0);
#endif
    SUPERSONIC_LOG_INFO("SupersonicApp") << "Frame rate: "
                                         << (m_limiter.Limit() > 0 ? "capped at " + std::to_string(m_limiter.Limit()) + " Hz" : std::string("no cap"))
                                         << " (asked through FrameRateControl)." << std::endl;
}

void SupersonicApp::followFrameCap(bool startAgain) {
    if (!m_dynamicResolution) return;
    const float cap = static_cast<float>(m_limiter.Limit());
    if (cap == m_dynamicResolution->FrameCap()) return;
    // A cap changed while playing starts the automatic picture again: the size it came to under the old one answered another
    // question, and under the new one it may never be lifted. A size held stays.
    if (startAgain && !m_scalePinned) {
        restartDynamicResolution();
    } else {
        m_dynamicResolution->SetFrameCap(cap);
    }
}

void SupersonicApp::restartDynamicResolution() {
    // As a launch makes it: for the window as it is, under the ceiling the game asked for (if any) and the cap in force, and
    // in the scene the game is in.
    const std::uint32_t windowHeight = m_swapchain->GetExtent().height;
    m_resolutionConfig = DynamicResolution::ForWindow(m_declaredResolution, windowHeight);
    const bool paced = m_dynamicResolution->LoopPaced();
    const DynamicResolutionConfig config =
        m_cappedFraction > 0.0f ? DynamicResolution::ForRequest(m_declaredResolution, windowHeight, m_controllerStartScale,
                                                                RenderScaleMode::Capped, m_cappedFraction, paced)
                                : m_resolutionConfig;
    m_dynamicResolution = std::make_unique<DynamicResolution>(config);
    m_dynamicResolution->SetLoopPaced(paced);
    m_dynamicResolution->SetFrameCap(static_cast<float>(m_limiter.Limit()));
    if (!m_sceneKey.empty()) m_dynamicResolution->EnterScene(m_sceneKey, m_sceneLines);
    m_editorLayer->SetRenderScale(m_dynamicResolution->Scale());
}

void SupersonicApp::reportPresentChange() {
    if (!m_swapchain || !m_windowControl || m_swapchain->BuildCount() == m_reportedPresentBuilds) return;
    m_reportedPresentBuilds = m_swapchain->BuildCount();
    const std::string& mode = m_swapchain->PresentModeName();
    m_windowControl->ReportPresent(mode, m_swapchain->PresentModesOffered());
    // Whether the DISPLAY paces the loop, which is all this is about: a limit's own sleep is not a display pace (the controller
    // is told of a limit as a cap, followFrameCap).
    if (m_dynamicResolution) m_dynamicResolution->SetLoopPaced(mode == "Fifo" || mode == "FifoRelaxed");
}

void SupersonicApp::serviceResources(bool worldChanged, bool endOfRun) {
    if (m_options.reportResources && (worldChanged || endOfRun)) m_resourceControl.RequestReport();
    ResourceSource* const sources[] = {&m_renderer->GetTextureRegistry(), &m_renderer->GetMeshRegistry(), &m_renderer->GetUIImageStore(),
                                       m_audioEngine.get()};
    const uint64_t trims = m_resourceControl.Trims();
    if (!m_resourceControl.Service(m_registry, sources, [this] { return m_vulkanDevice->MemoryHeaps(); }, worldChanged)) return;
    // Printed at a change of the world, after a trim and at the end; a report something else asked for (the editor's panel, a game) is theirs to read.
    const bool trimmed = m_resourceControl.Trims() != trims;
    if (!m_options.reportResources || !(worldChanged || endOfRun || trimmed)) return;
    const char* when = endOfRun ? "at the end of the run" : worldChanged ? "at a change of the loaded world" : "after a trim";
    std::cout << FormatResourceReport(*m_resourceControl.LastReport(), trimmed ? m_resourceControl.LastTrim() : nullptr, when) << std::flush;
}

void SupersonicApp::writeScreenshot(const std::string& path) {
    std::string error;
    const auto& offscreen = m_editorLayer->GetOffscreen();
    const bool ok = ScreenCapture::WritePng(
        *m_vulkanDevice, m_renderer->GetCommandPool(),
        offscreen.GetPresentedImage(),
        offscreen.GetWidth(), offscreen.GetHeight(),
        path, error);
    if (ok) {
        ++m_capturesWritten;
        SUPERSONIC_LOG_INFO("SupersonicApp")
            << "Wrote " << path << " ("
            << offscreen.GetWidth() << "x" << offscreen.GetHeight() << ").";
        // The picture is what --screenshot has always read; on the window path the overlay is not in it. Said once, so a
        // capture without its HUD is not mistaken for a HUD that failed to draw.
        if (m_renderer->LastOverlayAtWindow() && !m_screenshotOverlayNoted) {
            m_screenshotOverlayNoted = true;
            SUPERSONIC_LOG_INFO("SupersonicApp")
                << "--screenshot holds the scene picture only: the screen overlay (the HUD, its text and buttons) was "
                   "drawn on the window at the window's resolution, which --screenshot-ui captures.";
        }
    } else {
        SUPERSONIC_LOG_ERROR("SupersonicApp") << "Screenshot " << path << " failed: " << error;
    }
}

void SupersonicApp::writeUiScreenshot(const std::string& path) {
    if (!m_renderer->CanCaptureSwapchain()) {
        SUPERSONIC_LOG_ERROR("SupersonicApp")
            << "UI screenshot " << path << " not written: the swapchain cannot be read back here.";
        return;
    }
    std::vector<uint8_t> pixels;
    uint32_t width = 0;
    uint32_t height = 0;
    std::string error;
    const bool ok = m_renderer->ReadSwapchainCapture(pixels, width, height, error) &&
                    ScreenCapture::WriteRgbaPng(pixels.data(), width, height, path, error);
    if (ok) {
        ++m_capturesWritten;
        SUPERSONIC_LOG_INFO("SupersonicApp")
            << "Wrote " << path << " (" << width << "x" << height << ", the window with its UI).";
    } else {
        SUPERSONIC_LOG_ERROR("SupersonicApp") << "UI screenshot " << path << " failed: " << error;
    }
}

EditorLayer* SupersonicApp::Editor() { return m_editorLayer.get(); }

bool SupersonicApp::ReplayDiverged() const { return m_recordingSession.Diverged(); }

bool SupersonicApp::ReplayStalled() const { return m_recordingSession.Stalled(); }

long long SupersonicApp::CapturesWritten() const { return m_capturesWritten; }

} // namespace Supersonic
