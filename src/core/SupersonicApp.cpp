#include "core/SupersonicApp.hpp"
#include "core/RunReport.hpp"
#include "core/SimCounts.hpp"
#include "core/EntityIds.hpp"
#include "core/EventQueue.hpp"

#include "core/WorldShapes.hpp"
#include "renderer/ScreenCapture.hpp"
#include "renderer/MeshRegistry.hpp"
#include "core/AssetDatabase.hpp"
#include "core/Log.hpp"
#include "core/Profiler.hpp"
#include "core/ConvexHullCache.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/Components.hpp"
#include "core/CameraSystem.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/AudioSystem.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ParticleSystem.hpp"
#include "core/SpriteAnimationSystem.hpp"
#include "core/JobSystem.hpp"
#include "core/AnimationSystem.hpp"
#include "core/MaterialSystem.hpp"
#include "core/CursorShape.hpp"
#include "core/Input.hpp"
#include "core/UIInput.hpp"
#include "core/ViewportInfo.hpp"
#include "platform/InputPolling.hpp"
#include "core/RenderSystem.hpp"
#include "core/TimeTravelDebugger.hpp"
#include "core/EcsUtils.hpp"
#include "core/TransformSystem.hpp"
#include "core/SimulationClock.hpp"
#include "core/TimeControl.hpp"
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
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#include <algorithm>
#include <cmath>
#include <array>
#include <filesystem>
#include <iostream>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace Supersonic {

namespace {
// A frame longer than this is treated as a hitch rather than elapsed time.
// Dragging the title bar on Win32 blocks glfwPollEvents inside the modal
// move/size loop, which used to hand physics a two-second delta.
constexpr float kMaxFrameDelta = 0.10f;

// What the SOLVER wants, which is not what a game wants. Physics is stable at
// a rate chosen for the solver; a game thinks at a rate chosen for the game.
// These were one constant because there was one loop, and that made a 20 Hz
// simulation impossible to ask for.
constexpr float kFixedPhysicsStep = 1.0f / 60.0f;

// The default game tick, and deliberately the same as the physics step so a
// scene that says nothing behaves exactly as it did before any of this.
constexpr float kDefaultGameTick = 1.0f / 60.0f;

// The script plugin lives next to the executable, so this works both from a
// build tree and from a packaged folder.
std::string scriptPluginPath() {
#if defined(_WIN32)
    constexpr const char* name = "GameScripts.dll";
#elif defined(__APPLE__)
    constexpr const char* name = "GameScripts.dylib";
#else
    constexpr const char* name = "GameScripts.so";
#endif
    std::error_code ec;

    // Next to the running executable first. Checking build/Debug before
    // build/Release meant a Release build loaded a stale Debug plugin - which
    // the ABI version check caught, but only as a refusal to load any scripts
    // at all, with a message that blamed the plugin rather than the lookup.
    const std::filesystem::path exePath = ExecutablePath();
    if (!exePath.empty()) {
        const std::filesystem::path beside = exePath.parent_path() / name;
        if (std::filesystem::exists(beside, ec)) return beside.string();
    }

    // Then the usual build trees, relative to the working directory.
    for (const char* config : {"build/Release/", "build/Debug/"}) {
        const std::string candidate = std::string(config) + name;
        if (std::filesystem::exists(candidate, ec)) return candidate;
    }
    return name;
}
} // namespace

SupersonicApp::SupersonicApp(const LaunchOptions& options, const GameManifest* manifest)
    : m_options(options) {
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
        const AssetRootChoice anchored = AnchorAssetRoot();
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

    // Workers come up before anything that might dispatch to them: mesh
    // generation during initECS already parallelises its per-vertex passes.
    JobSystem::Initialize();

    // Before any system can ask for input, and before the first frame.
    Input::LoadDefaultBindings();

    m_audioEngine = std::make_unique<AudioEngine>();
    m_animationLibrary = std::make_unique<AnimationLibrary>();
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
    m_hotReload->WatchPlugin(scriptPluginPath());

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
    uint32_t startLimit = 0;
    if (m_options.maxFpsGiven) {
        startLimit = m_options.maxFps;
    } else if (m_manifest.frameRateLimit != 0) {
        if (!FramePacer::IsValidLimit(m_manifest.frameRateLimit)) {
            SUPERSONIC_LOG_WARN("SupersonicApp") << "GameManifest::frameRateLimit " << m_manifest.frameRateLimit << " is outside "
                                                 << kMinFrameLimit << ".." << kMaxFrameLimit << "; there is no frame limit." << std::endl;
        } else if (m_options.fixedDelta > 0.0f) {
            m_notedFixedStepLimit = true;
            SUPERSONIC_LOG_INFO("SupersonicApp") << "--fixed-step: the game's frame limit of " << m_manifest.frameRateLimit
                                                 << " Hz is ignored, so the run does not slow to real time (--max-fps still holds here)." << std::endl;
        } else {
            startLimit = m_manifest.frameRateLimit;
        }
    }
    m_limiter.SetLimit(startLimit);
    m_windowControl->InitPresent(startPresent, startLimit);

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
        GameRuntime::ResolveShadowMapResolution(m_manifest));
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
    const bool reproducibleRun = m_options.fixedDelta > 0.0f || m_options.maxFrames != 0 ||
                                 !m_options.screenshotPath.empty() || !m_options.screenshotUiPath.empty() ||
                                 m_options.screenshotEvery != 0 || !m_options.recordPath.empty() ||
                                 !m_options.replayPath.empty();
    if (m_manifest.dynamicResolution.enabled && (fixedScale || !reproducibleRun)) {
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

    // The same answer, given to the renderer. Without it the scene pass drew
    // the editor's ground grid into a shipped game.
    m_renderer->SetEditorOverlaysVisible(!m_manifest.isGame);

    // Prefabs, watched once at startup.
    //
    // Meshes and textures are watched from the components that name them, once
    // per frame; a prefab is named by nobody - it is dragged in from the
    // content browser - so there is no component to sweep. Scanned here
    // instead. A prefab created DURING the session is not picked up, which is
    // a smaller gap than the one it closes and is not worth a directory scan
    // every frame to fix.
    {
        std::error_code prefabScanError;
        const auto prefabRoot = std::filesystem::path("assets") / "prefabs";
        if (std::filesystem::is_directory(prefabRoot, prefabScanError)) {
            size_t watched = 0;
            // Stepped with the error_code overload. The range-for increments
            // through the throwing one, and this runs at start-up: a prefab
            // folder with one entry the process may not stat took the engine
            // down before its first frame.
            for (auto it = std::filesystem::directory_iterator(prefabRoot, prefabScanError);
                 it != std::filesystem::directory_iterator() && !prefabScanError;
                 it.increment(prefabScanError)) {
                const auto& entry = *it;
                if (entry.is_regular_file(prefabScanError) && entry.path().extension() == ".prefab") {
                    m_assetWatcher.Watch(entry.path().generic_string());
                    ++watched;
                }
            }
            if (watched > 0) {
                SUPERSONIC_LOG_INFO("AssetWatcher")
                    << "Watching " << watched << " prefab(s) for changes.";
            }
        }
    }

    // Art hot reload. The plugin has been watched since hot reload shipped;
    // textures and meshes could not be, because nothing could un-cache them.
    m_assetWatcher.SetCallback([this](const std::string& path) {
        bool reloaded = false;
        if (m_renderer) {
            reloaded |= m_renderer->GetTextureRegistry().Invalidate(path);
            reloaded |= m_renderer->GetMeshRegistry().Invalidate("file:" + path);
        }

        // Materials re-read in place, keeping their id. MaterialSystem::Sync
        // copies the asset onto every component that names it EVERY frame, so
        // re-reading the asset is the whole reload - there is nothing else to
        // notify, and an entity picks the change up on the next frame whether
        // or not it was visible when the file changed.
        if (m_materialLibrary) reloaded |= m_materialLibrary->Reload(path);

        // Rigs and clips live in the same .gltf/.glb as the mesh, which is
        // already watched - so this path was already arriving here every time
        // an animator re-exported, and being used to invalidate the GPU mesh
        // and nothing else. The skeleton and the clips parsed the first time
        // the file was seen were kept for the life of the session.
        if (m_animationLibrary) reloaded |= m_animationLibrary->Reload(path);

        // Audio is the one that cannot simply drop a cache entry: a voice reads
        // the clip's samples from an audio thread, so the clip has to stop
        // being played before it stops existing.
        if (m_audioEngine) {
            reloaded |= AudioSystem::ReloadClip(m_registry, *m_audioEngine, path) > 0;
        }

        // And the COLLISION shape built from that model. Re-uploading the mesh
        // moves what you see and leaves what you hit where it was, which is the
        // worst way for this to be half-done: the object looks edited and
        // behaves as though it is not, and nothing says which of the two is
        // lying.
        reloaded |= ConvexHullCache::For(m_registry).Invalidate(path) > 0;

        // Prefabs are parsed once and kept, so a prefab edited on disk would
        // otherwise keep spawning the version the editor first read. Cheap
        // enough to do unconditionally: the cache is small and a path that is
        // not a prefab simply is not in it.
        PrefabSerializer::ClearCache();
        if (reloaded) {
            // RenderSystem re-resolves every renderable each frame, so dropping
            // the cache entry is the whole reload - the next SyncResources
            // re-reads the file and hands back a fresh id.
            SUPERSONIC_LOG_INFO("AssetWatcher") << path << " changed on disk; reloading.";
        }
    });

    // Published through the registry context, the way AudioSystem publishes its
    // engine, so ScriptEngine can reach it without a wider signature and a game
    // linking the library can reach it at all.
    m_registry.ctx().insert_or_assign<ContactTracker*>(&m_contactTracker);

    // The same way, and for the same reason. A game switching level has to be
    // able to say so from wherever its code lives - an EngineLayer, or a script
    // through the plugin ABI - and neither of those has ever been able to see
    // the editor. Published as a pointer rather than a value because clearing
    // the registry is exactly what a scene load does, and the object doing it
    // should not live inside the thing being cleared.
    m_registry.ctx().insert_or_assign<SceneManager*>(&m_sceneManager);

    // And the window, for the same reason again: a layer cannot reach the
    // Window, deliberately, so the options screen of a game had nothing to call
    // for "Fullscreen" or a resolution. As the base class, so a game sees the
    // requests and the queries and not the applying, which is the frame's job.
    m_registry.ctx().insert_or_assign<WindowControl*>(
        static_cast<WindowControl*>(m_windowControl.get()));

    // And the size of the scene target, for a game's options screen (RenderScaleControl.hpp).
    m_registry.ctx().insert_or_assign<RenderScaleControl*>(&m_renderScaleControl);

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
        m_registry.ctx().insert_or_assign<DebugDrawSettings>(std::move(debugView));
        m_registry.ctx().insert_or_assign<DebugDrawStats>(DebugDrawStats{});
    }
    // And the screen overlay: a HUD drawn over the finished image in display
    // values, consumed and cleared by the renderer the same way.
    m_registry.ctx().insert_or_assign<ScreenOverlay*>(&m_screenOverlay);

    m_registry.ctx().insert_or_assign<UIImageStore*>(&m_renderer->GetUIImageStore());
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

    if (m_manifest.isGame || !m_options.scenePath.empty()) {
        // A game whose world comes from a LAYER has no scene file, and that is
        // a legitimate shape rather than a misconfiguration - Wolf Brigade
        // builds its board out of a simulation, not out of entities somebody
        // placed. Asking the serializer to open "" logged a parse failure and
        // an alarming line about falling back, on the startup path of a game
        // that was working correctly.
        const bool hasScene = !startupScene.empty();
        SerializationResult loaded{true, "No startup scene; the game builds its own world."};
        if (hasScene) loaded = SceneSerializer::Deserialize(m_registry, startupScene);
        SUPERSONIC_LOG_INFO("SupersonicApp") << loaded.message << std::endl;
        if (!loaded.ok) {
            SUPERSONIC_LOG_ERROR("SupersonicApp") << "Falling back to the built-in scene." << std::endl;
        } else if (hasScene) {
            // So the manager names the scene that is actually open. Otherwise
            // Save would write it over the default scene's file.
            m_sceneManager.AdoptLoaded(startupScene);
        }

        // Straight into Play: a game has no edit mode to be in, and without
        // this nothing would move, no script would run and no sound would play.
        const auto started = m_playMode.Play(m_registry);
        if (!started.ok) {
            SUPERSONIC_LOG_ERROR("SupersonicApp") << started.message << std::endl;
        }
    }

    setUpRecording(startupScene);
}

// Open the recording, or the file being replayed, once the scene is loaded.
//
// AFTER the load and after Play, deliberately: the clock a replay pins and the
// tick-zero hash it checks are both properties of the world the run starts
// from, and neither exists until the scene is in the registry.
void SupersonicApp::setUpRecording(const std::string& startupScene) {
    if (!m_options.replayPath.empty()) {
        auto loaded = std::make_unique<InputRecording>(
            InputRecording::Load(m_options.replayPath));
        if (!loaded->ok) {
            SUPERSONIC_LOG_ERROR("Replay") << loaded->error << std::endl;
            return;
        }

        // The scene is a warning rather than a refusal. A replay pointed at the
        // wrong scene is caught properly by the tick-zero hash below, which
        // knows what the world actually is; the path only knows what it was
        // called, and a project that has renamed a level would fail here for no
        // reason.
        if (!loaded->scenePath.empty() && loaded->scenePath != startupScene) {
            SUPERSONIC_LOG_WARN("Replay")
                << "recorded against " << loaded->scenePath << " but running "
                << startupScene << "." << std::endl;
        }

        // THE STEP IS TAKEN FROM THE FILE, not from the scene. The scene
        // authors a rate and the recording knows the exact float the run
        // actually used; if a level has been retuned since, replaying it at the
        // new rate would produce a different number of ticks per second and
        // diverge for a reason that has nothing to do with the bug.
        auto& clock = m_registry.ctx().contains<SimulationClock>()
                          ? m_registry.ctx().get<SimulationClock>()
                          : m_registry.ctx().emplace<SimulationClock>();
        clock.fixedDelta = loaded->fixedDelta;

        // THE RUN SEED comes from the file, when the recorded run claimed one, and is PINNED here: before any
        // layer attaches (a layer is pushed after this constructor returns), so the game's own ClaimRunSeed in
        // OnAttach yields to it and gets the recorded seed back. A game that took its seed from entropy would
        // otherwise draw a different run in every replay and diverge at the first checkpoint after a draw. A
        // recording with no seed pins nothing and the root seed is the default, 0, which the recorded run had
        // too (it claimed none), and a game that claims one anyway meets a recording that did not need it.
        loaded->PinRunSeed(m_registry);
        if (loaded->hasSeed) SUPERSONIC_LOG_INFO("Replay") << "The run seed is pinned to the recorded one." << std::endl;

        SUPERSONIC_LOG_INFO("Replay")
            << "Replaying " << loaded->ticks.size() << " tick(s) from "
            << m_options.replayPath << " at " << (1.0f / loaded->fixedDelta) << " Hz."
            << std::endl;

        m_replay = std::move(loaded);
        return;
    }

    if (!m_options.recordPath.empty()) {
        m_recording = std::make_unique<InputRecording>();
        m_recording->scenePath = startupScene;

        const auto* clock = m_registry.ctx().find<SimulationClock>();
        m_recording->fixedDelta = clock && clock->fixedDelta > 0.0f ? clock->fixedDelta
                                                                    : kDefaultGameTick;

        SUPERSONIC_LOG_INFO("Record")
            << "Recording " << startupScene << " to " << m_options.recordPath << "."
            << std::endl;
    }
}

// One tick's worth of recording or replaying, at the top of the tick.
//
// Returns false when a replay has run out of recorded ticks, which is what
// stops the loop rather than letting it carry on feeding the run nothing and
// calling the result a reproduction.
bool SupersonicApp::stepRecording(uint64_t tick) {
    // The checkpoint is taken BEFORE the tick runs, so checkpoint N is the
    // world after N ticks - which makes checkpoint zero the state the run
    // started from, and that is the one worth having. A mismatch there says
    // "this is not the scene that was recorded" instead of letting the run
    // diverge for four thousand ticks and reporting the symptom.
    const bool atCheckpoint = (tick % InputRecording::kDefaultCheckpointInterval) == 0;

    if (m_replay) {
        if (tick >= m_replay->ticks.size()) return false;

        if (atCheckpoint) {
            if (const ReplayCheckpoint* expected = m_replay->CheckpointAt(tick)) {
                const uint64_t actual = StateHash::Compute(m_registry);
                if (actual != expected->hash && !m_replayDiverged) {
                    // Only the FIRST. After a divergence every later checkpoint
                    // disagrees as well, and the tick worth reporting is the one
                    // where the two runs stopped being the same.
                    m_replayDiverged = true;
                    m_replayDivergedAtTick = tick;
                    m_replayExpectedHash = expected->hash;
                    m_replayActualHash = actual;
                    SUPERSONIC_LOG_ERROR("Replay")
                        << "diverged at tick " << tick << ": expected " << expected->hash
                        << ", got " << actual << "." << std::endl;
                }
            }
        }

        const Input::TickInput& recorded = m_replay->ticks[static_cast<size_t>(tick)];
        Input::BeginReplayedTick(recorded);
        UIInput::BeginReplayedTickClicks(m_registry, recorded.clicked);

        // The rectangle the recorded frame was drawn into, which every screen
        // position in that tick is relative to. Without it a session replayed
        // in a window of another size, or with the editor's panels dragged
        // anywhere else, aims every click somewhere it was not aimed.
        BeginReplayedTickViewport(m_registry, recorded);
        return true;
    }

    if (m_recording) {
        // THE RUN SEED, taken once, on the first tick RECORDED: after every layer's OnAttach (where a game claims
        // one, RandomService::ClaimRunSeed) and before anything has drawn. It is the seed the game claimed, which
        // a replay pins and hands back to the game's own claim. Written only if one was claimed; a recording that
        // never needed one is the file it always was. Keyed on the recording having no tick yet and NOT on
        // `tick == 0`: a scene load starts the clock over (SceneSerializer), so a second level is a second
        // tick 0 in the same recording, and a seed taken again there would not be the run's. A claim made after the
        // first tick is not recorded, and a game that reseeds mid-run does it from simulation state, which a
        // replay reproduces.
        if (m_recording->ticks.empty()) m_recording->CaptureRunSeed(m_registry);

        if (atCheckpoint) {
            m_recording->checkpoints.push_back(
                ReplayCheckpoint{tick, StateHash::Compute(m_registry)});
        }

        // Captured AFTER BeginTickInput and BeginTickClicks, which is what
        // decides the edges this tick owns, and before anything reads them.
        Input::TickInput captured = Input::CaptureTickInput();
        captured.clicked = UIInput::ClicksThisTick(m_registry);
        CaptureViewportInto(m_registry, captured);
        m_recording->ticks.push_back(std::move(captured));
    }

    return true;
}

void SupersonicApp::applyPendingSceneLoad() {
    if (!m_sceneManager.HasPending()) return;

    SerializationResult result{};
    if (!m_sceneManager.ApplyPending(m_registry, result)) return;

    if (result.ok) {
        SUPERSONIC_LOG_INFO("SupersonicApp") << result.message;

        // What was touching in the level just left is not touching in this
        // one. Play clears the tracker (below) and a load did not, so the first
        // tick of a new level began by reporting Exit for every pair of the old
        // one - to handles the clear had retired, which is why no script ever
        // saw them. Said here so the next reader of the tracker does not have
        // to work out that the stale events were invisible by luck.
        m_contactTracker.Clear();
        // And the contacts the debug view holds: they name entities of the level just left.
        m_debugContacts.Clear();
    } else {
        // A failed load leaves the previous scene open - Deserialize parses
        // before it touches the registry - so this is a report, not a crash.
        SUPERSONIC_LOG_ERROR("SupersonicApp") << result.message;
    }

    // The editor's reaction to a load it may not have asked for: its selection
    // and its undo stack both describe a scene that is no longer open.
    if (m_editorLayer) {
        m_editorLayer->OnSceneLoaded(m_registry, result);
    }

    // The new scene starts from a whole tick, not from part of one.
    //
    // Whatever the accumulator was holding was time owed to the level being
    // left, and the tick loop breaks out the moment a load is queued precisely
    // so that time is not spent there. Carrying it across would spend it in the
    // new scene instead - a level that begins a fraction of a tick in, by an
    // amount that depends on when during the frame the previous level asked to
    // leave.
    //
    // Deliberately NOT counted as dropped time. droppedSeconds means "this
    // machine could not keep up", which a game can read and act on; a scene
    // change is not that, and folding it in would make every level transition
    // look like a performance problem.
    m_pacer.Reset();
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

    // The same, for the window control and the window it holds a reference
    // to, both of which go below.
    m_registry.ctx().erase<WindowControl*>();
    m_registry.ctx().erase<RenderScaleControl*>();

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
    reportPresentChange();

    // --cursor-mode: the request the run starts with, through the call a game makes. It holds only while the window is focused and
    // the host does not hold the pointer (a hidden or unfocused window never has it, and says nothing more), and any later request
    // by a game, a layer or a script wins over it: it is a start, not a pin.
    if (m_options.cursorModeGiven) {
        Input::SetCursorMode(m_options.cursorMode);
        SUPERSONIC_LOG_INFO("SupersonicApp")
            << "--cursor-mode: the run starts by asking for a "
            << (m_options.cursorMode == CursorMode::Normal ? "normal" : m_options.cursorMode == CursorMode::Hidden ? "hidden"
                                                                    : m_options.cursorMode == CursorMode::Locked ? "locked" : "confined")
            << " pointer. It takes hold only while the window is focused and the host (the editor between plays) does not hold the "
               "pointer, and a later request by the game or a script replaces it." << std::endl;
    }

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
        // Fold the frame that just finished into the totals. This has to happen
        // before the exit test, not after the increment, or the final frame is
        // counted in the divisor and never added to the sum.
        if (frame > 0 && m_options.maxFrames > 0) {
            std::array<double, Profiler::kZoneCount> sample{};
            for (std::size_t i = 0; i < Profiler::kZoneCount; ++i) {
                sample[i] = Profiler::Milliseconds(static_cast<ProfileZone>(i));
            }
            zoneSamples.push_back(sample);
            statsSamples.push_back(m_renderer->GetRenderStats());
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
            std::cout << std::flush;
            // One line, only when a limit timed frames: what the limiter achieved, for a script that holds it to (frames - 1) / limit.
            if (const std::string limited = m_limiter.Summary(); !limited.empty()) {
                SUPERSONIC_LOG_INFO("SupersonicApp") << limited << std::endl;
            }
            if (m_options.presentSwitchGiven && !m_presentSwitched) {
                SUPERSONIC_LOG_WARN("SupersonicApp") << "--present: the switch to " << PresentPreferenceName(m_options.presentSwitchTo)
                                                     << " was never made: every frame from a third of the run on owed a capture, and a frame "
                                                        "a rebuild happens in is not drawn." << std::endl;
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
            // run, never in a game's. They rewrite whatever materials the
            // registry holds, and in a game binary those are the game's: a
            // headless Magic Portals render showed its exit and one crystal
            // half transparent and another crystal glowing white, and HUSK and
            // Wolf Brigade were altered the same way. A game's smoke run is
            // there to show the game as it draws itself, and a screenshot of
            // one is only worth taking if it does. The engine's run - CI's
            // `SupersonicEngine --frames 120`, and --scene runs of it - still
            // exercises both pipelines.
            if (!m_manifest.isGame) {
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
        InputPolling::ApplyCursorMode(*m_window);

#if SUPERSONIC_WINDOW_GLFW
        const double currentTime = glfwGetTime();
#else
        const double currentTime = m_window->GetTime();
#endif
        const float rawDelta = static_cast<float>(currentTime - lastTime);
        lastTime = currentTime;

        // A constant delta when asked for, so a run reproduces. See
        // LaunchOptions::fixedDelta: the simulation is already deterministic
        // given a tick count, and this is what pins the tick count.
        //
        // Only the SIMULATION is pinned. The profiler still measures real
        // elapsed time per zone, so a fixed-step run still says truthfully how
        // long the work took - it just always does the same amount of it.
        const float deltaTime = m_options.fixedDelta > 0.0f
                                    ? m_options.fixedDelta
                                    : std::clamp(rawDelta, 0.0f, kMaxFrameDelta);

        // TIME THIS CLAMP THREW AWAY, which is the older of the two leaks and
        // the easier to miss. A frame longer than kMaxFrameDelta is treated as
        // a hitch and its excess never reaches the accumulator at all - so
        // fixing only the tick loop's own drop would close the visible half and
        // leave this one, and a run that lost a second here would still report
        // that it lost nothing.
        const double clampedAway =
            (m_options.fixedDelta <= 0.0f && rawDelta > kMaxFrameDelta)
                ? static_cast<double>(rawDelta - kMaxFrameDelta)
                : 0.0;

        // The wall time of the iteration that ended, unclamped: the readout must say what the player saw.
        if (perfMeasures) {
            perfSample.frameSeconds = rawDelta;
            RefreshPerfEnvironment();
            m_perf->Observe(perfSample, m_perfEnv);
        }

        // Swap in a rebuilt script plugin. Cheap: one stat unless it changed.
        m_hotReload->Poll();

        // Same cadence and same reasoning as the plugin poll above: a stat per
        // watched path, and only a changed write time costs anything.
        if (m_manifest.assetWatching) m_assetWatcher.Poll();
        if (m_options.maxFrames > 0 && frame == 2) {
            SUPERSONIC_LOG_INFO("SelfCheck") << "Watching "
                << m_assetWatcher.WatchedCount() << " asset path(s) for changes.";
        }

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
                // E50: a measurement's size, or Auto (the game's own configuration, m_resolutionConfig), lifts a ceiling.
                m_cappedFraction = 0.0f;
                DynamicResolutionConfig config = fixed > 0.0f ? DynamicResolution::Pinned(m_resolutionConfig, fixed) : m_resolutionConfig;
                m_dynamicResolution->Reconfigure(config);
                m_editorLayer->SetRenderScale(m_dynamicResolution->Scale());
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
        // What the iteration cost, not what it took: a frame limit's sleep is in rawDelta and is no sign of a slow GPU
        // (FrameLimiter::WorkSeconds is rawDelta itself while no limit is set).
        const bool resized = observeFrame && m_dynamicResolution->ObserveFrame(
                                                 static_cast<float>(m_limiter.WorkSeconds(rawDelta)), frameWaitSeconds);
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
        ApplyCursorShapeOwnership(ImGui::GetIO());

        // NewFrame computes WantCaptureMouse/Keyboard for THIS frame, which is
        // what lets the camera know whether the UI owns the input. Running the
        // camera before this could only ever consult the previous frame's flags.
        m_renderer->NewImGuiFrame();

        // Devices are read once, here, and every consumer queries the snapshot.
        // Polling per-consumer would give two systems different answers within
        // the same frame, and edge detection would fire more than once.
        InputPolling::Poll(*m_window);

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

        // Nothing is going to consume this frame's input edges, so drop them.
        //
        // The latch that hands a press to exactly one tick is only correct
        // while a tick is coming to collect it. In the editor, while paused, and
        // while the time-travel debugger is scrubbing, none is - and the
        // presses queued up instead of expiring, so the first tick after Play
        // was handed every key touched since the last one. A character jumping
        // and firing on frame one from input given a minute earlier, in the
        // editor, before the game started.
        //
        // Deliberately outside the rewind check as well as the play check,
        // because a scrub runs no ticks either.
        //
        // And while the GAME is paused (TimeControl): nothing is going to consume them either, and a key
        // pressed in a pause menu must not reach the world on the first tick after it closes. A hit-stop and a
        // scale of 0 are NOT in this list: a press made during a freeze is buffered for the first tick after
        // it (TimeControl::DiscardsQueuedInput).
        if (!(m_playMode.ShouldSimulate() || stepping) || TimeTravelDebugger::IsRewinding() ||
            timeControl.DiscardsQueuedInput()) {
            Input::DiscardPendingTickInput();
        }

        // Tell every layer whose scene was replaced since it last looked (EngineLayer::OnSceneChanged).
        // ONE call covers a game's loadScene, a New scene, an editor undo and redo and Stop after Play,
        // because every successful load bumps the registry's SceneGeneration and LayerStack compares it
        // with what each layer was last told: no call site that replaces a scene has to remember to
        // announce it. Here, between the frame's last replacement (the editor's panels and the frame-scope
        // scene load both run after the tick loop) and the first tick that could read a stale handle.
        m_layers.SyncScene(m_registry);

        // Whether the game's dial was paused when this frame's ticks were paced: read again after the layers,
        // which may have resumed it, by the discard of clicks below.
        bool framePaused = false;

        if (m_playMode.ShouldSimulate() || stepping) {
        if (!TimeTravelDebugger::IsRewinding()) {
            // THE GAME TICK IS THE OUTER LOOP and physics substeps inside it.
            //
            // The two used to be one loop at one rate, so "how often does the
            // world think" and "how often does the solver integrate" were the
            // same question. They are not: HUSK simulates at 20 Hz, and under
            // the old arrangement it would have paid for 60 and had no way to
            // ask for anything else.
            //
            // The substep count keeps the solver at its own rate whatever the
            // game chooses - a 20 Hz tick runs three 1/60 physics steps, a
            // 60 Hz tick runs one - so changing the game rate does not change
            // how physics behaves, which would be a very quiet way to make
            // every collision in a project feel different.
            auto& clock = m_registry.ctx().contains<SimulationClock>()
                              ? m_registry.ctx().get<SimulationClock>()
                              : m_registry.ctx().emplace<SimulationClock>();
            const float gameTick = clock.fixedDelta > 0.0f ? clock.fixedDelta : kDefaultGameTick;

            const int physicsSubsteps = std::max(
                1, static_cast<int>(std::lround(gameTick / kFixedPhysicsStep)));
            const float physicsStep = gameTick / static_cast<float>(physicsSubsteps);

            // The frame's real time becomes ticks owed, through the dial: scaled, with a hit-stop taken out
            // of it, and nothing while paused (core/TickPacer.hpp). At its defaults that is `deltaTime`, to the
            // bit. The time the clamp above threw away is reported in the simulation's seconds, which at the
            // defaults is the number it was.
            //
            // `stepping` is the editor's Step: exactly one tick, whatever the display rate, and not out of the
            // time the frame owed. It used to feed the frame's delta, so at 144 Hz most presses ran none.
            m_pacer.BeginFrame(timeControl, deltaTime, gameTick, clampedAway, stepping);
            clock.droppedSeconds += m_pacer.ClampDropped();
            framePaused = m_pacer.FramePaused();

            // What the whole frame touched, for the editor's contact count.
            // Separate from the per-tick list below, because the two want
            // opposite things and used to be one vector serving both badly.
            m_frameContacts.clear();

            while (m_pacer.NextTick()) {
                // THIS TICK'S CONTACTS, cleared per tick rather than per frame.
                //
                // The clear used to sit outside this loop while the tracker
                // below ran inside it, so the second tick of a frame was handed
                // the first tick's contacts as well as its own - and Enter,
                // Stay and Exit became a function of how many ticks the frame
                // happened to run. A pair that touched on one tick and came
                // apart on the next never reported Exit at all if both ticks
                // fell in one frame, and did report it if they did not.
                //
                // That is the same class of bug as scripts running on the frame
                // delta, in the same place, and it was carried over deliberately
                // when scripts moved inside the tick - the note that used to be
                // here said "frame-cumulative rather than per tick, which is
                // what it already was". It was harmless while the tracker was
                // read once a frame by the editor. It stopped being harmless
                // when a script started reading it inside a tick.
                m_contacts.clear();

                // Inside the loop, before anything moves. See the note on
                // BeginTick for why once per frame would look like it worked.
                InterpolationSystem::BeginTick(m_registry);

                // Hand this tick the input edges nothing has consumed yet. A
                // frame that runs no tick would otherwise lose the press, and a
                // frame that runs three would report it to all three.
                Input::BeginTickInput();

                // And the same for clicks, which are computed once per frame by
                // the UI pass and read inside the tick by any script that has a
                // button. Separate call because a click belongs to an entity
                // and Input knows nothing about the registry.
                UIInput::BeginTickClicks(m_registry);

                // Write this tick's input down, or feed it back in. AFTER the
                // two latches above, which decide what this tick owns, and
                // before anything reads them.
                //
                // A replay that has run out of recorded ticks stops the loop
                // here rather than carrying on: a run fed nothing would keep
                // simulating, keep hashing, and eventually be described as a
                // reproduction of something it stopped following.
                if (!stepRecording(clock.tick)) break;

                // THE DIAL'S TICK BEGINS here, and not earlier: after stepRecording has accepted the tick, so a
                // replay that has run out of recorded ticks leaves nothing behind it. It marks the tick as
                // running (TimeControl::inTick: a hold is accepted only now, a pause is refused now) and
                // returns what the tick runs, which a world hold changes: the plan is the dial as the tick
                // began, so a hold a layer asks for during tick k takes effect on tick k+1.
                const TimeControl::TickPlan tickPlan = m_pacer.BeginTick();

                // THE EVENT QUEUE'S TICK BEGINS here (core/EventQueue.hpp), and not earlier: AFTER
                // stepRecording, whose checkpoint hash must see what the LAST tick emitted still
                // pending (that is state: this tick is about to read it), and BEFORE anything that can
                // emit. It moves that pending list to the one this tick's layers and scripts read,
                // sorted by a total key, and makes Emit legal. Paired with EndTick below. The `break`
                // above (a replay out of ticks) never reaches either, and nothing between the two can
                // leave the tick early.
                //
                // A HELD tick delivers nothing and keeps what is pending: the scripts are skipped under a hold,
                // so delivering here would show the events to the layers alone and EndTick would clear them
                // before any script could read them (a script that emitted and asked for a hold in the same
                // tick was never heard). The first tick after the hold delivers them all.
                EventQueue::BeginTick(m_registry, tickPlan.held);

                if (tickPlan.runPhysics) {
                    for (int sub = 0; sub < physicsSubsteps; ++sub) {
                        SUPERSONIC_PROFILE(Physics);
                        PhysicsSystem::Update(m_registry, physicsStep, &m_stepContacts);
                        if (sub + 1 < physicsSubsteps) {
                            m_contacts.insert(m_contacts.end(),
                                              m_stepContacts.begin(), m_stepContacts.end());
                        }
                    }
                } else {
                    // HELD: the solver does not run, and it is the solver that clears this list, so the
                    // last step's contacts would be appended to this tick's below as if they had just
                    // happened. A held tick touched nothing.
                    m_stepContacts.clear();
                }

                // The simulation's own clock, advanced once per TICK and never
                // from the frame delta. Everything that needs to know what time
                // it is in the world reads this; anything reading a wall clock
                // instead cannot be replayed.
                ++clock.tick;
                // A held tick is counted by the clock, so a replay's tick numbers and a recording's index stay
                // what they are, and counted again as held: the world's own time, which a script's elapsed is
                // read from, does not advance for it (SimulationClock::WorldSeconds).
                if (tickPlan.held) ++clock.heldTicks;

                // Sprite flipbooks, on the tick and not on the frame.
                //
                // Per frame this would animate at whatever rate the display
                // was keeping up at, which is the defect SimulationClock was
                // built to end, and it would sit outside the replay entirely.
                // Before the layers, so a game that reads a sprite's frame in
                // its own FixedUpdate reads this tick's rather than the last
                // one's - the same ordering argument that puts the layers after
                // physics.
                if (tickPlan.runSprites) {
                    SUPERSONIC_PROFILE(Sprites);
                    SpriteAnimationSystem::Update(m_registry, gameTick);
                }

                // A game's simulation, on the game's tick. AFTER physics, so a
                // tick reads the positions this step just produced rather than
                // the previous one's.
                {
                    SUPERSONIC_PROFILE(GameLayers);
                    m_layers.FixedUpdate(m_registry, gameTick);
                }

                m_contacts.insert(m_contacts.end(), m_stepContacts.begin(), m_stepContacts.end());

                // The tick is complete, so fold the whole of it into the
                // frame's running total - which is what the editor shows, and
                // which would blink whenever a frame ran more than one tick if
                // it reported only the last. Appended wholesale here rather
                // than mirrored at each of the inserts above, so there is one
                // place that decides what a tick's contacts are.
                m_frameContacts.insert(m_frameContacts.end(),
                                       m_contacts.begin(), m_contacts.end());

                // The debug view's own copy of THIS tick's contacts, which is the last tick's for every frame until the next
                // one (a frame with no tick has an empty frame list). EVERY tick, whatever the view's switch says: gated on it,
                // a list fed while it was on was drawn stale after the switch went off and on again, and a switch turned on
                // while paused drew an old list for the whole pause instead of the frozen last tick. The cost is one copy of
                // a vector per tick (test_debugdraw reads this statement's place in the source).
                m_debugContacts.OnTick(m_contacts);

                // SCRIPTS RUN ON THE TICK, which is the whole point of the
                // exercise. They used to run once per frame on the frame delta,
                // so a script's motion was a function of how fast the display
                // was keeping up - the exact bug SimulationClock was built to
                // end, surviving in the one place a game actually writes its
                // logic.
                //
                // Before the tracker, so "what did I touch" is answered about
                // the contacts this frame has produced so far rather than the
                // previous frame's. Frame-cumulative rather than per tick,
                // which is what it already was.
                // The scene's choice, read each tick so a scene loaded with it on
                // (or switched off) takes effect at once. Off is the order the
                // set iterates in, which is what every recording was made against.
                //
                // Neither runs while the world is held. The tracker turns a tick's contacts into Enter, Stay
                // and Exit, and fed an empty list for a held tick it would report Exit for every pair that is
                // touching - which is not what happened: nothing moved. A script does not run, because what
                // it would do is part of the world, and it is the engine's own part of the world that holds.
                //
                // The layers DO run under a hold, and read the tracker through the registry, so a held tick
                // tells it so (HoldTick): the pairs are still touching, nothing starts or stops, and the
                // last real tick's Enter and Exit are not delivered again to every held tick that follows.
                if (tickPlan.updateContacts) {
                    const auto* physics = m_registry.ctx().find<PhysicsSettings>();
                    m_contactTracker.SetSortedExits(physics != nullptr && physics->sortedContactExits);
                    m_contactTracker.Update(m_contacts);
                } else {
                    m_contactTracker.HoldTick();
                }

                if (tickPlan.runScripts) { SUPERSONIC_PROFILE(Scripts); ScriptEngine::Update(m_registry, gameTick); }

                // Immediately after, and inside the same tick. Spawning or
                // destroying during the script pass invalidates the iteration
                // the pass is in the middle of, and a spawn queued by one tick
                // must exist before the next one runs rather than appearing at
                // the end of the frame.
                ScriptEngine::ApplyPendingCommands(m_registry);

                // The tick's events end HERE, after the last thing that can emit: the commands just
                // applied emit ENTITY_DESTROYED for a script's queued destroy. What was delivered this
                // tick is cleared and Emit is refused until the next BeginTick, so a layer's OnUpdate
                // (once per frame, after this loop) can neither read an event nor emit one.
                EventQueue::EndTick(m_registry);

                // What this tick produced is what the next frames interpolate
                // towards. After the scripts, so it captures the tick's whole
                // result rather than physics' half of it.
                InterpolationSystem::EndTick(m_registry);

                // The recorded input stops standing in for the devices here,
                // and not one line later: everything after this point in the
                // frame runs per frame, and the editor camera reading a
                // replayed mouse delta would take the view away from whoever is
                // watching the replay.
                Input::EndReplayedTick();

                m_pacer.EndTick();

                // A TICK ASKED FOR A DIFFERENT SCENE, so stop ticking this one.
                //
                // The load itself still happens at frame scope, below BuildUI,
                // because clearing and refilling the registry while a panel is
                // iterating views over it is the crash that placement is there
                // to avoid. What was wrong was carrying on: the load was
                // requested by a tick and the frame kept running the remaining
                // ticks against the scene being left, so how much extra
                // simulation a level transition ran depended on how far behind
                // the machine happened to be.
                //
                // On a fast machine, none. On one running late, up to four more
                // ticks of a level the game has already decided to leave -
                // which is enough for the player to be killed by something in a
                // scene they were no longer in.
                if (m_sceneManager.HasPending()) break;
            }

            // What the loop could not run is written off and COUNTED, and alpha is the remainder
            // it could not consume: both are TickPacer's (core/TickPacer.hpp), which is where the
            // reasons for them are written down.
            m_pacer.EndFrame();
            clock.droppedSeconds += m_pacer.Dropped();
            m_perfTicks = m_pacer.Ticks();
            clock.alpha = m_pacer.Alpha();

            // A REPLAY THAT NOTHING WILL RESUME. A pause (or a scale of 0) asked for by per-frame code stops every
            // tick, and a hidden replay has no live device to start them again: the loop would sit here until the
            // frame budget ran out and the verdict would read "reproduced X of N" with exit status 0. So a
            // replay that has been stopped for kReplayStallFrames frames in a row, with recorded ticks left and
            // nobody watching (--frames), is reported, ended and failed. A hit-stop and a counted hold expire
            // by themselves and never count; a replay without --frames is a person's to resume.
            if (m_replay && !m_replayStalled &&
                TickPacer::ReplayIsStalled(m_pacer.StalledFrames(), m_options.maxFrames > 0, clock.tick,
                                           m_replay->ticks.size())) {
                m_replayStalled = true;
                m_replayStalledAtTick = clock.tick;
                SUPERSONIC_LOG_ERROR("Replay")
                    << "stalled at tick " << clock.tick << " of " << m_replay->ticks.size()
                    << ": the game has been paused (or its time scale is 0) for " << m_pacer.StalledFrames()
                    << " frames by code that runs per frame, and nothing resumed it, so the rest of the recording "
                       "was never run. Ending the run." << std::endl;
                Application::RequestQuit();
            }

            // And the frame is drawn between the last two ticks. After the loop
            // and after alpha, so it uses the remainder this frame arrived at.
            InterpolationSystem::Apply(m_registry, clock.alpha);

            { SUPERSONIC_PROFILE(Audio);     AudioSystem::Update(m_registry, *m_audioEngine, deltaTime); }
            // The engine's own per-frame animation advances by the time the WORLD was fed (the frame's delta, to
            // the bit, at the dial's defaults), so skeletal animation and engine particles slow down with the
            // world, freeze when it is paused, hit-stopped or held, and are not run ahead of it. Audio does not
            // follow: it ignores its delta, and pitching or pausing sound is a separate piece of work.
            { SUPERSONIC_PROFILE(Animation); AnimationSystem::Advance(m_registry, *m_animationLibrary, timeControl.worldDelta); }
            { SUPERSONIC_PROFILE(Particles); ParticleSystem::Update(m_registry, timeControl.worldDelta); }

            // The per-frame half, after the engine's own systems and before the
            // world transforms are resolved below - so a layer that moves
            // something has it rendered this frame rather than next.
            { SUPERSONIC_PROFILE(GameLayers); m_layers.Update(m_registry, deltaTime); }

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
        { SUPERSONIC_PROFILE(Transform); TransformSystem::UpdateWorldTransforms(m_registry); }

        // Editor UI runs after the systems and before rendering, so gizmo drags
        // and inspector edits appear in the same frame instead of one late.
        m_editorLayer->SetPlayMode(&m_playMode);
        m_editorLayer->SetMaterialLibrary(m_materialLibrary.get());
        m_editorLayer->SetAnimationLibrary(m_animationLibrary.get());
        m_editorLayer->SetRenderStats(m_renderer->GetRenderStats());
        // The FRAME's, not the tick's: a count that showed only the last tick
        // would flicker on any frame that ran more than one.
        m_editorLayer->SetContacts(m_frameContacts);
        m_editorLayer->SetGpuTimings(m_gpuTimersAsked ? &m_renderer->GetGpuTimings() : nullptr);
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
        // the editor exists.
        applyPendingSceneLoad();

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
            m_frameContacts.clear();
            m_debugContacts.Clear();
        }

        // Clicks nothing is going to consume, dropped DOWN HERE rather than
        // beside the keyboard's equivalent at the top of the frame.
        //
        // The two look like the same thing and are not, because the two kinds
        // of input are computed at opposite ends of the frame. Devices are
        // polled before the tick loop, so a discard placed there sees this
        // frame's key edges. Clicks are computed by the UI pass inside BuildUI,
        // which runs AFTER the tick loop - so the same discard placed there saw
        // only the PREVIOUS frame's, and the last click made before Play was
        // pressed survived into the first tick of the run. Which is the bug the
        // latch was added to fix, arriving by a different route.
        //
        // Same every-frame assignment as the tracker above, and for the reason
        // written there: a clear that is ever missed leaves a click queued with
        // nothing on screen to explain why the game did something on its first
        // tick.
        //
        // Also while the game is paused: a click made in a pause menu must not reach the world on the first
        // tick after it closes, and the menu's own OnUpdate may have resumed the game earlier in this very
        // frame, which is why the state the frame BEGAN with counts as well as the one it ended with.
        if (!m_playMode.ShouldSimulate() || framePaused || timeControl.DiscardsQueuedInput()) {
            UIInput::DiscardPendingClicks(m_registry);
        }

        // Re-published because a scene load clears the registry, and a stale
        // context entry is worse than a missing one.
        m_registry.ctx().insert_or_assign<ContactTracker*>(&m_contactTracker);
        { SUPERSONIC_PROFILE(ImGuiRender); ImGui::Render(); }

        // Again, because the editor may have moved, reparented or created
        // entities. Rendering reads world matrices, so they must reflect what
        // the user just did rather than lagging a frame behind it.
        { SUPERSONIC_PROFILE(Transform); TransformSystem::UpdateWorldTransforms(m_registry); }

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
            const auto* rendering = m_registry.ctx().find<RenderSettings>();
            BloomPass::Settings applied;
            if (rendering) {
                applied.threshold = rendering->bloomThreshold;
                applied.softKnee = rendering->bloomSoftKnee;
                applied.intensity = rendering->bloomIntensity;
                applied.exposure = rendering->exposure;
                // The encoding decides whether the bloom runs at all
                // (BloomPass::RunsBloomChain), so a DisplayEncoded scene gets
                // no bloom whatever its intensity says.
                applied.encoding = rendering->encoding;
                applied.quantize = rendering->quantize;
            }
            bloom->SetSettings(applied);
        }

        // Mesh and texture uploads submit their own transfers, so they happen
        // here rather than mid-recording.
        // Register whatever the scene currently names, so a path that arrives
        // by drag-and-drop or by loading a scene starts being watched without
        // anyone remembering to say so. Watch() returns immediately for a path
        // it already knows, so this is a hash lookup per asset per frame.
        if (m_manifest.assetWatching) {
            for (auto [entity, mesh] : m_registry.view<MeshComponent>().each()) {
                if (!mesh.filePath.empty()) m_assetWatcher.Watch(mesh.filePath);
            }
            for (auto [entity, material] : m_registry.view<MaterialComponent>().each()) {
                if (!material.albedoTexturePath.empty()) m_assetWatcher.Watch(material.albedoTexturePath);
                if (!material.normalTexturePath.empty()) m_assetWatcher.Watch(material.normalTexturePath);
                // Every texture a material names, or editing that one and saving it
                // does nothing at all: the watcher never fires, so Invalidate never
                // runs, so the registry's generation never moves, so the resource
                // signature never changes and SyncResources never re-acquires it.
                // The whole chain is silent from the first missing line.
                if (!material.ormTexturePath.empty()) m_assetWatcher.Watch(material.ormTexturePath);

                // NOT the overlay, and the exception is deliberate. An overlay is
                // one sprite's own baked light, so a 2D game names hundreds of them
                // in a session - Magic Portals ships 730 lightmaps, at most 21 in a
                // level - and Watch never forgets a path. Every watched path is a
                // stat on every frame, and one pass of stats over those 730 files
                // (a script's, not this watcher's) took 4.6 to 6.6 ms: a third of a
                // 60 Hz frame. So an edited overlay file is read again only when
                // something invalidates its path, as a game unloading a level does,
                // until the watcher has the platform backend its own header says
                // is due in the hundreds.

                // And the shared asset itself. The three paths above are the
                // RESOLVED ones Sync copied out of it, so without this line editing
                // a .material in a text editor changes nothing until a restart -
                // and worse, editing it to name a DIFFERENT texture leaves the old
                // texture watched and the new one not.
                if (!material.materialPath.empty()) m_assetWatcher.Watch(material.materialPath);
            }

            // And the sounds. Iterating on a footstep meant restarting the editor
            // for exactly the same reason a material did.
            for (auto [entity, source] : m_registry.view<AudioSourceComponent>().each()) {
                if (!source.soundFile.empty()) m_assetWatcher.Watch(source.soundFile);
            }

            // A hull collider that names its own source. When it names none it is
            // built from the entity's own mesh, which the loop above already
            // watches - so only this case was outside everything.
            for (auto [entity, hull] : m_registry.view<ConvexHullColliderComponent>().each()) {
                if (!hull.sourcePath.empty()) m_assetWatcher.Watch(hull.sourcePath);
            }
        }

        {
            SUPERSONIC_PROFILE(ResourceSync);
            RenderSystem::SyncResources(m_registry,
                                        m_renderer->GetMeshRegistry(),
                                        m_renderer->GetTextureRegistry());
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
        }

        // Whichever camera the viewport is showing - the same choice the
        // editor makes for picking and the gizmo, so all three agree.
        const CameraComponent* renderCamera = &m_editorLayer->GetEditorCamera().Get();
        if (!m_playMode.IsEditing()) {
            if (const auto camEntity = FindPrimaryCamera(m_registry); camEntity != entt::null) {
                renderCamera = &m_registry.get<CameraComponent>(camEntity);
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
                    DebugDraw::Emit(m_registry, m_worldShapes, *debugView, &m_debugContacts.Held()));
            } else if (auto* drawn = m_registry.ctx().find<DebugDrawStats>(); drawn != nullptr && drawn->TotalLines() + drawn->droppedVertices > 0) {
                *drawn = DebugDrawStats{};
            }
        }

        // Timed from inside, in four parts. One zone around this call said
        // 6.08 ms and could not say how much of it was work.
        m_renderer->DrawFrame(m_registry,
                              m_editorLayer->GetOffscreen(),
                              ImGui::GetDrawData(),
                              *renderCamera);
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

    finishRecording();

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
    // not the last. The first such frame at or after a third of the run; a run whose every frame owes a capture never switches,
    // and says so at the end of the run.
    if (m_options.presentSwitchGiven && !m_presentSwitched && m_options.maxFrames > 0 && frame >= m_options.maxFrames / 3 &&
        frame < m_options.maxFrames && frame != m_options.maxFrames / 2 && !m_options.CapturesFrame(frame) &&
        !m_options.CapturesUiFrame(frame)) {
        m_presentSwitched = true;
        SUPERSONIC_LOG_INFO("SupersonicApp") << "--present: switching to " << PresentPreferenceName(m_options.presentSwitchTo)
                                             << " at frame " << frame << " of " << m_options.maxFrames << "." << std::endl;
        m_windowControl->SetPresentPreference(m_options.presentSwitchTo);
    }

    const WindowControl::PresentRequests requests = m_windowControl->TakePresentRequests();
    if (!requests.Any()) return;
    if (requests.setPreference) m_renderer->RequestPresentPreference(requests.preference);
    if (requests.setLimit) {
        if (m_options.fixedDelta > 0.0f) {
            // A capture or a replay must not slow to real time, and nothing a game asks may make it: only --max-fps, which was
            // asked of this run by whoever started it, limits under --fixed-step. Said once, since a menu may ask every frame.
            if (!m_notedFixedStepLimit) {
                m_notedFixedStepLimit = true;
                SUPERSONIC_LOG_INFO("SupersonicApp") << "--fixed-step: a frame limit of " << requests.limitHz
                                                     << " Hz was asked for and is ignored, so the run does not slow to real time (--max-fps "
                                                        "still holds here)." << std::endl;
            }
        } else if (!m_options.maxFpsGiven || m_options.maxFps == requests.limitHz) {
            // Not under a command line's --max-fps unless it is the same number: whoever started the run asked for that rate, and
            // a game's settings row must not undo a measurement. A game's later request wins over a game's start, as everywhere.
            m_limiter.SetLimit(requests.limitHz);
        } else {
            SUPERSONIC_LOG_INFO("SupersonicApp") << "--max-fps " << m_options.maxFps << " holds: the game's request for a limit of "
                                                 << requests.limitHz << " Hz is ignored for this run." << std::endl;
        }
    }
}

void SupersonicApp::reportPresentChange() {
    if (!m_swapchain || !m_windowControl || m_swapchain->BuildCount() == m_reportedPresentBuilds) return;
    m_reportedPresentBuilds = m_swapchain->BuildCount();
    const std::string& mode = m_swapchain->PresentModeName();
    m_windowControl->ReportPresent(mode, m_swapchain->PresentModesOffered());
    // Whether the DISPLAY paces the loop, which is all this is about: a limit's own sleep is not a display pace (it is subtracted
    // from what the controller sees, FrameLimiter::WorkSeconds).
    if (m_dynamicResolution) m_dynamicResolution->SetLoopPaced(mode == "Fifo" || mode == "FifoRelaxed");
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

// Write the recording out, or say whether the replay reproduced.
//
// At the end of Run rather than at the end of each tick, because a recording is
// only useful whole - a file flushed per tick would cost a write at 60 Hz and
// still be truncated if the process died, which is the case the end marker
// already refuses to read.
void SupersonicApp::finishRecording() {
    if (m_recording) {
        // A final checkpoint at whatever tick the run stopped on, so the end of
        // the session is checked even when it does not land on the interval.
        // Without it the last few seconds of every recording are unverified,
        // which is where a bug being recorded usually is.
        const auto* clock = m_registry.ctx().find<SimulationClock>();
        const uint64_t finalTick = clock ? clock->tick : 0;
        if (m_recording->CheckpointAt(finalTick) == nullptr) {
            m_recording->checkpoints.push_back(
                ReplayCheckpoint{finalTick, StateHash::Compute(m_registry)});
        }

        std::string error;
        if (InputRecording::Save(*m_recording, m_options.recordPath, error)) {
            SUPERSONIC_LOG_INFO("Record")
                << "Wrote " << m_recording->ticks.size() << " tick(s) and "
                << m_recording->checkpoints.size() << " checkpoint(s) to "
                << m_options.recordPath << "." << std::endl;
        } else {
            SUPERSONIC_LOG_ERROR("Record") << error << std::endl;
        }
        return;
    }

    if (m_replay) {
        // THE FINAL CHECKPOINT, which the tick loop can never reach.
        //
        // stepRecording stops the loop the moment `tick` reaches the recorded
        // count, so a checkpoint written AT that count - which finishRecording
        // always writes, because the end of a session is where a bug being
        // recorded usually is - was compared against nothing. The run ended, the
        // most valuable checkpoint in the file went unread, and the verdict said
        // it reproduced.
        //
        // Found by corrupting it and watching a replay pass: the whole reason
        // tools/verify-replay corrupts the LAST checkpoint rather than the
        // first. The roadmap's own Done-when is "reproduces its final StateHash
        // byte for byte", and that was the one comparison not being made.
        if (!m_replayDiverged) {
            const auto* clock = m_registry.ctx().find<SimulationClock>();
            const uint64_t finalTick = clock ? clock->tick : 0;
            if (const ReplayCheckpoint* expected = m_replay->CheckpointAt(finalTick)) {
                const uint64_t actual = StateHash::Compute(m_registry);
                if (actual != expected->hash) {
                    m_replayDiverged = true;
                    m_replayDivergedAtTick = finalTick;
                    m_replayExpectedHash = expected->hash;
                    m_replayActualHash = actual;
                    SUPERSONIC_LOG_ERROR("Replay")
                        << "diverged at tick " << finalTick << ": expected " << expected->hash
                        << ", got " << actual << "." << std::endl;
                }
            }
        }

        if (m_replayDiverged) {
            // Plain stdout as well as the log, because this is the ANSWER the
            // run was asked for rather than a diagnostic about producing it -
            // the same argument the profiler summary makes a few hundred lines
            // above.
            std::cout << "Replay diverged at tick " << m_replayDivergedAtTick
                      << ": expected " << m_replayExpectedHash
                      << ", got " << m_replayActualHash << std::endl;
        } else if (!m_replayStalled) {
            const auto* clock = m_registry.ctx().find<SimulationClock>();
            const uint64_t reached = clock ? clock->tick : 0;
            std::cout << "Replay reproduced " << reached << " of "
                      << m_replay->ticks.size() << " recorded tick(s) across "
                      << m_replay->checkpoints.size() << " checkpoint(s)." << std::endl;
        }
        // A stalled run is not a reproduction of what it never ran, and it says so in its own words, beside a
        // divergence when there is one.
        if (m_replayStalled) {
            std::cout << "Replay stalled at tick " << m_replayStalledAtTick << " of " << m_replay->ticks.size()
                      << " recorded: the game was paused (or its time scale was 0) by code that runs per frame, and "
                         "nothing resumed it" << std::endl;
        }
    }
}

bool SupersonicApp::ReplayDiverged() const { return m_replayDiverged; }

bool SupersonicApp::ReplayStalled() const { return m_replayStalled; }

long long SupersonicApp::CapturesWritten() const { return m_capturesWritten; }

} // namespace Supersonic
