#!/usr/bin/env python3
"""Makes the C6 mutant patches from a clean worktree of the C6 commit: usage c6-make-mutants.py <worktree> <patch dir>.
Each mutant is (name, [(file, old, new), ...]); `old` must occur exactly once; the worktree's src is reset between mutants; the patch is `git diff -- src`."""
import subprocess
import sys
from pathlib import Path

wt = Path(sys.argv[1])
out = Path(sys.argv[2])

HOST = "src/core/SimulationHost.cpp"
HOSTH = "src/core/SimulationHost.hpp"
RUN = "src/core/HeadlessRun.cpp"
HOT = "src/core/HotReloadEngine.cpp"
LO = "src/core/LaunchOptions.cpp"
REC = "src/core/RecordingSession.cpp"
APP = "src/core/SupersonicApp.cpp"
MAIN = "src/main.cpp"
SW = "src/core/StartupWorld.cpp"

IGN = "    Input::IgnoreLiveDevices(true);\n"
FOC = "    Input::SetWindowFocused(false);\n"
ATTACH = "    EntityIds::Attach(m_registry);\n"
LOAD = "    const StartupWorldResult world =\n        LoadStartupWorld(m_registry, m_sceneManager, m_playMode, m_startupScene, m_manifest.isGame || !m_options.scenePath.empty());\n"
PUBLISH = "    m_driver.PublishContext();\n"
BINDINGS = "    Input::LoadDefaultBindings();\n"
SETUP_IF = "    if (!m_session.SetUp(m_registry, {m_options.replayPath, m_options.recordPath}, m_startupScene)) {\n        throw HeadlessRefusal(\"the replay file did not load: \" + m_options.replayPath + \" (the log above says why)\");\n    }\n"
BUILTIN = "    ScriptEngine::RegisterBuiltInScripts();\n"
INPLACE = "    m_hotReload.LoadInPlace(ScriptPluginPath());\n"
SCAN_BEGIN = "    // Asset identities, before the first scene is read: a SCAN, which writes nothing.\n    {\n"

mutants = [
    # ---- the card's H-a to H-f
    ("c6-H-a-no-window-unfocus", [(HOST, FOC, "")]),
    ("c6-H-b-live-devices-not-ignored", [(HOST, IGN, "")]),
    ("c6-H-c-view-published-before-tick-1", [(HOST, "    m_driver.SetVirtualView(static_cast<int>(viewWidth), static_cast<int>(viewHeight));\n",
                                              "    m_driver.SetVirtualView(static_cast<int>(viewWidth), static_cast<int>(viewHeight));\n    PublishVirtualViewport(m_registry, static_cast<float>(viewWidth), static_cast<float>(viewHeight));\n"),
                                             (HOST, '#include "core/StateHash.hpp"\n', '#include "core/StateHash.hpp"\n#include "core/ViewportInfo.hpp"\n')]),
    ("c6-H-d-attach-after-the-load", [(HOST, ATTACH, ""), (HOST, LOAD, LOAD + ATTACH)]),
    ("c6-H-e-play-skipped", [(SW, "        const auto started = playMode.Play(registry);\n", "        (void)playMode;\n        const SerializationResult started{true, \"skipped\"};\n")]),
    ("c6-H-f-stops-after-the-frame-in-which-the-recording-ran-out", [(RUN, "            if (!framesGiven && host.ReplayExhausted()) break;\n            ++frame;\n            host.RunFrame(step);\n",
                                                   "            const bool ranOutBefore = !framesGiven && host.ReplayExhausted();\n            ++frame;\n            host.RunFrame(step);\n            if (ranOutBefore) break;\n")]),
    ("c6-H-f2-exhaustion-tested-after-the-frame-with-the-same-rule", [(RUN, "            if (!framesGiven && host.ReplayExhausted()) break;\n            ++frame;\n            host.RunFrame(step);\n",
                                                   "            ++frame;\n            host.RunFrame(step);\n            if (!framesGiven && host.ReplayExhausted()) break;\n")]),
    # ---- each exit code
    ("c6-E1-diverged-exits-zero", [(RUN, "    return result == HeadlessResult::Ok ? 0 : 1;", "    return (result == HeadlessResult::Ok || result == HeadlessResult::Diverged) ? 0 : 1;")]),
    ("c6-E2-stalled-exits-zero", [(RUN, "    return result == HeadlessResult::Ok ? 0 : 1;", "    return (result == HeadlessResult::Ok || result == HeadlessResult::Stalled) ? 0 : 1;")]),
    ("c6-E3-short-exits-zero", [(RUN, "    return result == HeadlessResult::Ok ? 0 : 1;", "    return (result == HeadlessResult::Ok || result == HeadlessResult::Short) ? 0 : 1;")]),
    ("c6-E4-refusal-exits-one", [(RUN, "        err << \"[Headless] \" << refusal.what() << std::endl;\n        return 2;", "        err << \"[Headless] \" << refusal.what() << std::endl;\n        return 1;")]),
    ("c6-E5-fatal-exits-one", [(RUN, "        err << \"[Headless] fatal: \" << error.what() << std::endl;\n        return 2;", "        err << \"[Headless] fatal: \" << error.what() << std::endl;\n        return 1;")]),
    ("c6-E6-unknown-exception-exits-one", [(RUN, "        err << \"[Headless] fatal: unknown exception\" << std::endl;\n        return 2;", "        err << \"[Headless] fatal: unknown exception\" << std::endl;\n        return 1;")]),
    ("c6-E7-usage-error-exit-always-one", [(LO, "        if (argv != nullptr && argv[i] != nullptr && std::strcmp(argv[i], \"--headless\") == 0) return 2;", "        if (argv != nullptr && argv[i] != nullptr && std::strcmp(argv[i], \"--headless\") == 0) return 1;")]),
    ("c6-E8-usage-error-exit-always-two", [(LO, "    }\n    return 1;\n}\n\nstd::string LaunchOptions::AppRefusal", "    }\n    return 2;\n}\n\nstd::string LaunchOptions::AppRefusal")]),
    ("c6-E9-usage-error-exit-matches-a-prefix", [(LO, "std::strcmp(argv[i], \"--headless\") == 0) return 2;", "std::strncmp(argv[i], \"--headless\", 10) == 0) return 2;")]),
    ("c6-E10-main-returns-one-for-a-refused-line", [(MAIN, "        return Supersonic::LaunchOptions::UsageErrorExit(argc, argv);", "        return EXIT_FAILURE;")]),
    ("c6-E11-main-has-no-headless-branch", [(MAIN, "    if (options.headless) return Supersonic::RunHeadless(options);\n", "")]),
    ("c6-E12-main-routes-after-the-log-sink", [(MAIN, "    if (options.headless) return Supersonic::RunHeadless(options);\n", ""),
                                               (MAIN, "    // Whether a --replay run disagreed with the hashes it was checked against.\n", "    if (options.headless) return Supersonic::RunHeadless(options);\n    // Whether a --replay run disagreed with the hashes it was checked against.\n")]),
    # ---- the app's refusal
    ("c6-A1-app-refusal-removed", [(APP, "    if (const std::string refusal = LaunchOptions::AppRefusal(options); !refusal.empty()) throw std::runtime_error(refusal);\n", "")]),
    ("c6-A2-app-refusal-after-the-job-system", [(APP, "    if (const std::string refusal = LaunchOptions::AppRefusal(options); !refusal.empty()) throw std::runtime_error(refusal);\n", ""),
                                                (APP, "    JobSystem::Initialize();\n", "    JobSystem::Initialize();\n    if (const std::string refusal = LaunchOptions::AppRefusal(options); !refusal.empty()) throw std::runtime_error(refusal);\n")]),
    ("c6-A3-app-refusal-says-it-for-every-run", [(LO, "    if (options.headless) {\n        return \"--headless needs a SimulationHost", "    if (options.headless || true) {\n        return \"--headless needs a SimulationHost")]),
    ("c6-A4-app-refusal-after-the-log-line", [(APP, "    if (const std::string refusal = LaunchOptions::AppRefusal(options); !refusal.empty()) throw std::runtime_error(refusal);\n\n    SUPERSONIC_LOG_INFO(\"SupersonicApp\") << \"Initializing Engine Subsystems...\" << std::endl;\n",
                                              "    SUPERSONIC_LOG_INFO(\"SupersonicApp\") << \"Initializing Engine Subsystems...\" << std::endl;\n    if (const std::string refusal = LaunchOptions::AppRefusal(options); !refusal.empty()) throw std::runtime_error(refusal);\n")]),
    # ---- each refusal after parsing
    ("c6-R1-nothing-attempted-is-not-refused", [(HOST, "    if (!world.attempted) {", "    if (false && !world.attempted) {")]),
    ("c6-R2-a-scene-that-did-not-load-is-not-refused", [(HOST, "    if (!world.loaded.ok) {", "    if (false && !world.loaded.ok) {")]),
    ("c6-R3-a-play-that-failed-is-not-refused", [(HOST, "    if (!world.started.ok) {", "    if (false && !world.started.ok) {")]),
    ("c6-R4-an-unregistered-script-is-not-refused", [(HOST, "        if (!unresolved.empty()) {", "        if (false && !unresolved.empty()) {")]),
    ("c6-R5-an-unreadable-replay-is-not-refused", [(HOST, SETUP_IF, "    m_session.SetUp(m_registry, {m_options.replayPath, m_options.recordPath}, m_startupScene);\n")]),
    ("c6-R6-a-replay-with-no-tick-is-not-refused", [(HOST, "    if (m_session.Replaying() && m_session.ReplayTickCount() == 0) {", "    if (false && m_session.Replaying() && m_session.ReplayTickCount() == 0) {")]),
    ("c6-R7-an-unwritable-record-path-is-not-refused-before-the-run", [(HOST, "        if (!opened) throw HeadlessRefusal(\"the recording cannot be written: \" + m_options.recordPath);\n", "")]),
    ("c6-R8-the-record-probe-leaves-its-file", [(HOST, "            if (opened && !existed) std::filesystem::remove(target, ec);\n", "            (void)existed;\n")]),
    ("c6-R9-a-programmatic-run-with-no-end-is-not-refused", [(RUN, "        if (options.maxFrames <= 0 && options.replayPath.empty()) {", "        if (false && options.maxFrames <= 0 && options.replayPath.empty()) {")]),
    ("c6-R10-record-without-frames-is-not-refused-by-the-verb", [(RUN, "        if (!options.recordPath.empty() && options.maxFrames <= 0) {", "        if (false && !options.recordPath.empty() && options.maxFrames <= 0) {")]),
    # ---- the parser's block
    ("c6-P1-max-fps-is-not-refused", [(LO, "            {options.maxFpsGiven, \"--max-fps\", \"there is no frame to pace: a headless run steps in virtual time\"},\n", "")]),
    ("c6-P2-present-is-not-refused", [(LO, "            {options.presentGiven, \"--present\", \"there is no swapchain to present on\"},\n", "")]),
    ("c6-P3-debug-draw-joints-alone-is-not-refused", [(LO, "options.debugDrawColliders || options.debugDrawJoints || options.debugDrawContacts, \"--debug-draw\"", "options.debugDrawColliders || options.debugDrawContacts, \"--debug-draw\"")]),
    ("c6-P4-the-message-names-one-flag", [(LO, "return fail(std::string(\"--headless and \") + flag.flag + \" cannot both be given: \" + flag.why);", "return fail(std::string(flag.flag) + \" cannot be given with a headless run: \" + flag.why);")]),
    ("c6-P5-no-fixed-step-is-implied", [(LO, "        if (options.fixedDelta <= 0.0f) options.fixedDelta = 1.0f / 60.0f;\n", "")]),
    ("c6-P6-a-given-step-is-overwritten", [(LO, "        if (options.fixedDelta <= 0.0f) options.fixedDelta = 1.0f / 60.0f;\n", "        options.fixedDelta = 1.0f / 60.0f;\n")]),
    ("c6-P7-record-needs-no-frames", [(LO, "        if (!options.recordPath.empty() && options.maxFrames <= 0) {\n            return fail(\"--headless --record needs --frames <n>: a recording ends where the run does, and with no window there is nothing to close\");\n        }\n", "")]),
    ("c6-P8-frames-zero-is-accepted", [(LO, "        if (options.maxFrames <= 0 && options.replayPath.empty()) {\n            return fail(\"--headless needs --frames <n> or --replay <file>: with no window there is nothing to close\");\n        }\n", "")]),
    ("c6-P9-the-block-comes-after-the-present-checks", [("MOVE-HEADLESS-BLOCK", None, None)]),
    # ---- the order of the host's constructor
    ("c6-O1-session-set-up-before-the-load", [(HOST, SETUP_IF, ""), (HOST, LOAD, "    m_session.SetUp(m_registry, {m_options.replayPath, m_options.recordPath}, m_startupScene);\n" + LOAD)]),
    ("c6-O2-publish-context-after-the-load", [(HOST, PUBLISH, ""), (HOST, "    if (!world.attempted) {", PUBLISH + "    if (!world.attempted) {")]),
    ("c6-O3-plugin-before-the-built-in-scripts", [(HOST, BUILTIN + INPLACE, INPLACE + BUILTIN)]),
    ("c6-O4-bindings-after-the-load", [(HOST, BINDINGS, ""), (HOST, "    if (!world.attempted) {", BINDINGS + "    if (!world.attempted) {")]),
    ("c6-O5-devices-answered-after-the-load", [(HOST, IGN + FOC, ""), (HOST, "    if (!world.attempted) {", IGN + FOC + "    if (!world.attempted) {")]),
    ("c6-O6-asset-scan-after-the-load", [("MOVE-SCAN-BLOCK", None, None)]),
    ("c6-O7-the-plugin-is-watched-not-loaded-in-place", [(HOST, "    m_hotReload.LoadInPlace(ScriptPluginPath());\n", "    m_hotReload.WatchPlugin(ScriptPluginPath());\n")]),
    ("c6-O8-registry-cleared-before-the-layers-detach", [(HOST, "SimulationHost::~SimulationHost() {\n    try {\n        Detach();\n", "SimulationHost::~SimulationHost() {\n    m_registry.clear();\n    try {\n        Detach();\n")]),
    ("c6-O9-the-tracker-pointer-is-left-in-the-context", [(HOST, "    m_registry.ctx().erase<ContactTracker*>();\n", "")]),
    # ---- the loop and the host's own functions
    ("c6-L1-the-rule-is-greater-than", [(REC, "return m_replay != nullptr && tick >= m_replay->ticks.size();", "return m_replay != nullptr && tick > m_replay->ticks.size();")]),
    ("c6-L2-one-frame-too-many-with-frames", [(RUN, "            if (framesGiven && frame >= options.maxFrames) break;\n", "            if (framesGiven && frame > options.maxFrames) break;\n")]),
    ("c6-L3-the-step-ignores-the-options", [(HOST, "        m_step = m_options.fixedDelta;\n", "")]),
    ("c6-L4-run-frames-ignores-the-quit-latch", [(HOST, "    while (ran < n && !Application::QuitRequested()) {", "    while (ran < n) {")]),
    ("c6-L5-run-until-asks-after-the-frame", [(HOST, "    while (ran < maxFrames && !Application::QuitRequested() && !(done && done(*this))) {\n        m_driver.RunFrame(m_step);\n        ++ran;\n    }",
                                               "    while (ran < maxFrames && !Application::QuitRequested()) {\n        m_driver.RunFrame(m_step);\n        ++ran;\n        if (done && done(*this)) break;\n    }")]),
    ("c6-L6-run-until-ignores-the-quit-latch", [(HOST, "    while (ran < maxFrames && !Application::QuitRequested() && !(done && done(*this))) {", "    while (ran < maxFrames && !(done && done(*this))) {")]),
    ("c6-L7-the-virtual-view-ignores-window", [(HOST, "GameRuntime::ResolveWindowSize(m_manifest, m_options.windowWidth, m_options.windowHeight, viewWidth, viewHeight);", "GameRuntime::ResolveWindowSize(m_manifest, 0, 0, viewWidth, viewHeight);")]),
    ("c6-L8-publish-context-not-called", [(HOST, PUBLISH, "")]),
    ("c6-L9-the-guard-is-not-given-back", [(HOST, "    g_liveHosts.store(0);\n", "")]),
    ("c6-L10-no-guard", [(HOST, "    if (!g_liveHosts.compare_exchange_strong(expected, 1)) {", "    if (false && !g_liveHosts.compare_exchange_strong(expected, 1)) {")]),
    ("c6-L11-the-guard-is-a-later-member", [(HOSTH, "    struct LiveHost {\n        LiveHost();\n        ~LiveHost();\n        LiveHost(const LiveHost&) = delete;\n        LiveHost& operator=(const LiveHost&) = delete;\n    } m_live;\n\n", ""),
                                            (HOSTH, "    SimulationDriver m_driver{", "    struct LiveHost {\n        LiveHost();\n        ~LiveHost();\n        LiveHost(const LiveHost&) = delete;\n        LiveHost& operator=(const LiveHost&) = delete;\n    } m_live;\n    SimulationDriver m_driver{")]),
    # ---- the result line and the verdict
    ("c6-V1-the-hash-printed-is-the-tick", [(RUN, "        summary.hash = host.Hash();\n", "        summary.hash = facts.ticksReached;\n")]),
    ("c6-V2-the-hash-is-upper-case", [(RUN, "\"%016llx\"", "\"%016llX\"")]),
    ("c6-V3-the-hash-is-not-padded", [(RUN, "\"%016llx\"", "\"%llx\"")]),
    ("c6-V4-frames-printed-are-the-frames-asked-for", [(RUN, "        summary.frames = frame;\n", "        summary.frames = options.maxFrames > 0 ? options.maxFrames : frame;\n")]),
    ("c6-V5-the-recorded-count-is-always-the-replays", [(RUN, "        summary.recorded = session.Replaying() ? session.ReplayTickCount() : session.RecordingTickCount();\n", "        summary.recorded = session.ReplayTickCount();\n")]),
    ("c6-V6-the-step-is-printed-with-six-digits", [(RUN, "    line.precision(9);\n", "    line.precision(6);\n")]),
    ("c6-V8-stalled-before-diverged", [(RUN, "    if (facts.diverged) return HeadlessResult::Diverged;\n    // The stall guard sets the quit latch as well as the flag, so a stalled run is also a \"quit before the end\" and must not be read as a short one.\n    if (facts.stalled) return HeadlessResult::Stalled;\n",
                                        "    if (facts.stalled) return HeadlessResult::Stalled;\n    if (facts.diverged) return HeadlessResult::Diverged;\n")]),
    ("c6-V9-a-stalled-run-reads-as-short", [(RUN, "    if (facts.stalled) return HeadlessResult::Stalled;\n", "")]),
    ("c6-V10-a-prefix-is-short", [(RUN, "    if (facts.quit) {\n        // With --frames", "    if (true) {\n        // With --frames")]),
    ("c6-V11-short-needs-the-frames-to-be-fewer-or-equal", [(RUN, "            if (facts.framesRun < facts.framesAsked) return HeadlessResult::Short;", "            if (facts.framesRun <= facts.framesAsked) return HeadlessResult::Short;")]),
    ("c6-V12-the-cut-short-note-is-always-empty", [(RUN, "    if (!facts.replaying || !facts.framesGiven || facts.quit || facts.ticksReached >= facts.recordedTicks) return {};\n", "    return {};\n")]),
    ("c6-V13-the-cut-short-note-names-the-wrong-range", [(RUN, "<< (facts.recordedTicks - 1)", "<< facts.recordedTicks")]),
    # ---- LoadInPlace
    ("c6-LI1-load-in-place-writes-a-copy", [(HOT, "    // From the plugin's own path: no copy, so nothing here is written and there is nothing to delete if it does not load.\n", "    { std::error_code copyError; fs::copy_file(m_pluginPath, m_pluginPath + \".loaded0\", fs::copy_options::overwrite_existing, copyError); }\n")]),
    ("c6-LI2-poll-reloads-after-load-in-place", [(HOT, "    if (m_pluginPath.empty() || m_inPlace) return;\n", "    if (m_pluginPath.empty()) return;\n")]),
    ("c6-LI3-load-in-place-skips-the-gate", [(HOT, "    if (!checkOpened(handle, registerFn)) {\n        // Nothing polls", "    registerFn = reinterpret_cast<SupersonicScriptPluginRegisterFn>(findSymbol(handle, SUPERSONIC_SCRIPT_PLUGIN_REGISTER_SYMBOL));\n    if (registerFn == nullptr) {\n        // Nothing polls")]),
    ("c6-LI4-load-in-place-deletes-the-plugin-at-unload", [(HOT, "    // m_shadowPath stays empty: unload() deletes the copy a module was opened from, and this module has none.\n", "    m_shadowPath = m_pluginPath;\n")]),
    ("c6-LI5-load-in-place-registers-nothing", [(HOT, "    // m_shadowPath stays empty: unload() deletes the copy a module was opened from, and this module has none.\n    announceLoaded(registerFn);\n", "    // m_shadowPath stays empty: unload() deletes the copy a module was opened from, and this module has none.\n")]),
    ("c6-LI6-the-first-load-in-place-unloads-first", [(HOT, "    if (m_library) unload();\n    m_library = handle;", "    unload();\n    m_library = handle;")]),
    ("c6-LI7-a-missing-plugin-counts-as-an-attempt", [(HOT, "        m_status = \"plugin not present (\" + m_pluginPath + \"); built-in scripts only\";\n        SUPERSONIC_LOG_INFO(\"HotReload\") << m_status << \".\" << std::endl;\n        return false;\n    }\n\n    ++m_loadAttempts;\n    m_failureIsPermanent = false;\n\n    // From the plugin's own path", "        m_status = \"plugin not present (\" + m_pluginPath + \"); built-in scripts only\";\n        SUPERSONIC_LOG_INFO(\"HotReload\") << m_status << \".\" << std::endl;\n        ++m_loadAttempts;\n        return false;\n    }\n\n    ++m_loadAttempts;\n    m_failureIsPermanent = false;\n\n    // From the plugin's own path")]),
    ("c6-LI8-a-refused-plugin-is-not-closed", [(HOT, "        m_status = verdict.message;\n        closeLibrary(handle);\n        m_failureIsPermanent = true;\n", "        m_status = verdict.message;\n        m_failureIsPermanent = true;\n")]),
    ("c6-LI9-the-copying-path-forgets-its-copy", [(HOT, "    if (!checkOpened(handle, registerFn)) {\n        discard();\n        return false;\n    }\n", "    if (!checkOpened(handle, registerFn)) {\n        return false;\n    }\n")]),
    # ---- THE FIX PASS (c6fix-): OnDetach, the step, a disabled script, the mains, the harness. Each is one edit of the tree the pass left.
    ("c6fix-D1-run-headless-does-not-detach", [(RUN, "        host.Detach();\n\n", "\n")]),
    ("c6fix-D2-detach-before-the-hash-is-read", [(RUN, "        host.Detach();\n\n", "\n"), (RUN, "        HeadlessSummary summary;\n", "        host.Detach();\n        HeadlessSummary summary;\n")]),
    ("c6fix-D3-the-destructor-does-not-catch", [(HOST, "    try {\n        Detach();\n    } catch (const std::exception& error) {", "    Detach();\n    if (false) try {\n    } catch (const std::exception& error) {")]),
    ("c6fix-D4-the-flag-is-set-after-the-call", [(HOST, "    m_detached = true;\n    m_layers.Clear(&m_registry);\n", "    m_layers.Clear(&m_registry);\n    m_detached = true;\n")]),
    ("c6fix-D5-detach-asks-again-on-a-second-call", [(HOST, "    if (m_detached) return;\n", "")]),
    ("c6fix-S1-a-step-of-one-second-is-refused", [(HOST, "m_options.fixedDelta <= 1.0f)", "m_options.fixedDelta < 1.0f)")]),
    ("c6fix-S1b-a-step-has-no-upper-bound", [(HOST, " && m_options.fixedDelta <= 1.0f)", ")")]),
    ("c6fix-S2-a-negative-or-nan-step-is-the-default", [(HOST, "    if (m_options.fixedDelta != 0.0f) {\n        if (!(", "    if (m_options.fixedDelta > 0.0f) {\n        if (!(")]),
    ("c6fix-S3-no-step-given-is-refused", [(HOST, "    if (m_options.fixedDelta != 0.0f) {\n        if (!(", "    if (true) {\n        if (!(")]),
    ("c6fix-G1-a-disabled-script-is-refused", [(HOST, "            if (!script.isEnabled) continue;\n", "")]),
    ("c6fix-G2-an-enabled-script-is-skipped-and-a-disabled-one-refused", [(HOST, "            if (!script.isEnabled) continue;\n", "            if (script.isEnabled) continue;\n")]),
    ("c6fix-G3-a-lone-name-is-said-twice", [(HOST, "            if (unresolved.size() > 1) {", "            if (unresolved.size() > 0) {")]),
    ("c6fix-M1-import-assets-after-the-parse-refusal", [("MOVE-IMPORT-BLOCK", None, None)]),
    ("c6fix-M2-help-exits-one", [("src/headless_main.cpp", "        return EXIT_SUCCESS;\n", "        return EXIT_FAILURE;\n")]),
    ("c6fix-M3-a-refused-line-falls-through-to-the-run", [("src/headless_main.cpp", "        return Supersonic::LaunchOptions::UsageErrorExit(count, args.data());\n", "")]),
    ("c6fix-M4-import-assets-exits-one", [("src/headless_main.cpp", "scene\\n\";\n        return 2;\n", "scene\\n\";\n        return 1;\n")]),
    ("c6fix-H1-the-out-reference-above-the-platform-branch", [(RUN, "    // Declared here and not above: the branch above never writes the result line, and an unused reference is a warning (an error under SUPERSONIC_WERROR) there.\n    std::ostream& out = streams.out != nullptr ? *streams.out : std::cout;\n", ""),
                                                              (RUN, "    std::ostream& err = streams.err != nullptr ? *streams.err : std::cerr;\n#if !SUPERSONIC_WINDOW_GLFW", "    std::ostream& out = streams.out != nullptr ? *streams.out : std::cout;\n    std::ostream& err = streams.err != nullptr ? *streams.err : std::cerr;\n#if !SUPERSONIC_WINDOW_GLFW")]),
    ("c6fix-K1-a-suite-with-a-leg-not-run-ends-zero", [("tests/TestHarness.hpp", "        return 77;\n", "        return 0;\n")]),
    ("c6fix-K2-not-checked-counts-no-check", [("tests/TestHarness.hpp", "    report(true, \"(NOT CHECKED)\", __FILE__, __LINE__, what);\n", "")]),
    ("c6fix-K3-a-failure-is-hidden-by-the-skip", [("tests/TestHarness.hpp", "    if (g_failures != 0) return 1;\n    if (g_notChecked > 0) {", "    if (g_notChecked > 0) {")]),
    ("c6fix-K4-hotreload-has-no-skip-return-code", [("tests/CMakeLists.txt", "set_tests_properties(test_hotreload PROPERTIES SKIP_RETURN_CODE 77)\n", "")]),
    ("c6fix-K5-simdriver-does-not-depend-on-the-plugin-copy", [("tests/CMakeLists.txt", "    add_dependencies(test_simdriver sim_trace_host_plugin)\n", "")]),
    ("c6fix-K6-the-floor-of-test-hotreload-is-eight-again", [("tests/test_hotreload.cpp", 'TEST_MAIN("test_hotreload", 116)', 'TEST_MAIN("test_hotreload", 8)')]),
    # ---- the record count accessor
    ("c6-C1-recording-tick-count-is-zero", [("src/core/RecordingSession.hpp", "size_t RecordingTickCount() const { return m_recording ? m_recording->ticks.size() : 0; }", "size_t RecordingTickCount() const { return 0; }")]),
]

def git(*args):
    return subprocess.run(["git", *args], cwd=wt, capture_output=True, text=True)

made = 0
for name, edits in mutants:
    git("checkout", "-q", "--", "src", "tests")
    ok = True
    for file_name, old, new in edits:
        if file_name == "MOVE-HEADLESS-BLOCK":
            path = wt / LO
            text = path.read_text()
            a = text.index("    // --headless (HU17, C6) has no window, no device and no audio")
            b = text.index("    // A switch needs a run that ends by itself, and long enough to switch in:")
            block = text[a:b]
            text = text[:a] + text[b:]
            anchor = "    // After the loop for the same reason: --screenshot may come after it."
            assert text.count(anchor) == 1
            text = text.replace(anchor, block + anchor, 1)
            path.write_text(text)
            continue
        if file_name == "MOVE-IMPORT-BLOCK":
            path = wt / "src/headless_main.cpp"
            text = path.read_text()
            a = text.index("    if (options.importAssets) {")
            b = text.index("    if (!options.ok) {")
            block = text[a:b]
            text = text[:a] + text[b:]
            anchor = "    return Supersonic::RunHeadless(options);"
            assert text.count(anchor) == 1
            text = text.replace(anchor, block + anchor, 1)
            path.write_text(text)
            continue
        if file_name == "MOVE-SCAN-BLOCK":
            path = wt / HOST
            text = path.read_text()
            a = text.index("    // Asset identities, before the first scene is read: a SCAN, which writes nothing.\n    {\n")
            b = text.index("    // The scene the run starts in (--scene wins over the manifest)")
            block = text[a:b]
            text = text[:a] + text[b:]
            anchor = "    if (!world.attempted) {"
            assert text.count(anchor) == 1
            text = text.replace(anchor, block + anchor, 1)
            path.write_text(text)
            continue
        path = wt / file_name
        text = path.read_text()
        if text.count(old) != 1:
            print(f"{name}: `{old[:70]!r}` occurs {text.count(old)} times in {file_name}")
            ok = False
            break
        path.write_text(text.replace(old, new, 1))
    if ok:
        diff = git("diff", "--", "src", "tests").stdout
        (out / f"{name}.patch").write_text(diff)
        made += 1
    git("checkout", "-q", "--", "src", "tests")
print(f"{made} of {len(mutants)} patches written")
