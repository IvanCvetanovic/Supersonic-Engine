# Pure-logic regression tests.
#
# Each suite is one .cpp linked against SupersonicCore. It used to be one .cpp
# plus a hand-maintained list of the engine sources it happened to need, which
# cost 53 duplicate translation units across 23 targets and made the renderer
# untestable - there was no library to link, only an executable.
#
# Linking a static library does not drag the whole engine into every suite: the
# linker pulls only the objects that resolve a symbol the test actually
# references. test_transform still produces a binary that touches no Vulkan
# entry point, which is what keeps these runnable on a machine with no GPU.

set(SUPERSONIC_SRC ${CMAKE_CURRENT_SOURCE_DIR}/..)

# The rule itself - the harness, SupersonicCore and the GLM configuration its
# interface carries, /W4, add_test - is supersonic_add_test in
# cmake/SupersonicTesting.cmake, where a game building the engine as a
# subproject reaches it too. The engine's own suites keep this name for it.
function(add_engine_test name)
    supersonic_add_test(${name} ${ARGN})
    # A cap on ONE test, so a hang costs that test and not the job: the longest suite takes
    # seconds, even under the sanitizers. Here, not in supersonic_add_test: a game's suites
    # may legitimately run for minutes, and they are not this file's to limit.
    set_tests_properties(${name} PROPERTIES TIMEOUT 300)
endfunction()

add_engine_test(test_transform)
# The triangle-mesh static collider (HP11): the welded mesh, its tree, the narrowphase and the queries. CPU only, no device.
add_engine_test(test_meshcollider)
# WORKING_DIRECTORY: its last case loads tests/smoke/meshcollider.scene, whose mesh resolves against the repository root.
set_tests_properties(test_meshcollider PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
add_engine_test(test_launchoptions)
add_engine_test(test_json)
# SKIP_RETURN_CODE 77: the reader's and the writer's decimal point are shown under a locale whose decimal point is a comma only where the machine has one, and a machine
# with none says NOT CHECKED (tests/TestHarness.hpp notChecked) instead of passing a check of `true`. localedef -i de_DE -f UTF-8 <dir>/de_DE.UTF-8 and LOCPATH=<dir> make one.
set_tests_properties(test_json PROPERTIES SKIP_RETURN_CODE 77)
add_engine_test(test_scenemanager)
# Additive scene loading and unloading, and the Prepare contract (X4). CPU only, no device.
add_engine_test(test_sceneload)
# The decode cache that reads a level's pictures, models and clips on workers ahead of the request (X4, step 3). CPU only, no device.
# WORKING_DIRECTORY: its default-decoder case reads assets/models/embedded_textures.glb, which resolves against the repository root.
add_engine_test(test_assetprefetch)
set_tests_properties(test_assetprefetch PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
add_engine_test(test_assetwatcher)
# WORKING_DIRECTORY (S31): the lint reads src/core/Components.hpp and src/core/EnvironmentSettings.hpp, which resolve against the repository root.
set_tests_properties(test_assetwatcher PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# The network's wire basics (S26, step 2): the bit stream, the loopback transport on a virtual clock and the per-tick command's encoding. CPU only, no device, no socket, no clock.
# WORKING_DIRECTORY: its source-text case reads the files of src/core/net, which resolve against the repository root.
add_engine_test(test_netwire)
set_tests_properties(test_netwire PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# The network's links and its input exchange (S26, round 2): the bad-link simulator with its pinned presets, network time, the input ring and stalls. CPU only, no device, no socket, no clock.
# WORKING_DIRECTORY: its source-text case reads the files of src/core/net, which resolve against the repository root.
add_engine_test(test_netlink)
set_tests_properties(test_netlink PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# The network's real edges (S26, round 3, step 5): the wall clock, the UDP socket on 127.0.0.1 (port 0, never another address), the demultiplexer, the reliable ordered channel and the handshake.
# SKIP_RETURN_CODE 77: a machine that cannot open a UDP socket (no network namespace, no permission) ends the suite Skipped by the line of each socket case, never as a pass. Every wait in it is bounded.
add_engine_test(test_netsock)
set_tests_properties(test_netsock PROPERTIES SKIP_RETURN_CODE 77)
# The network's end-to-end proof (S26, round 3, step 6): real SimulationHosts of MainScene fed by the lockstep session over bad links, whose hash at every tick must be each other's and a lone host's, a
# negative control, and the same peers over real UDP on 127.0.0.1 (Skipped by its own line where no socket can be had). Needs the repository root (the scene) and links no Vulkan loader.
add_engine_test(test_netproof)
set_tests_properties(test_netproof PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}" SKIP_RETURN_CODE 77 TIMEOUT 600)
add_engine_test(test_contacts)
add_engine_test(test_sat)
add_engine_test(test_raycast)
# The query layer (S3): the pure ray geometry by hand, every query against an independent brute-force oracle over seeded random
# scenes, the solver differential (what OverlapShape says touches against what PhysicsSystem::Update makes a contact of), and the
# properties of a read (nothing moves, warm equals cold, the same bits every run).
add_engine_test(test_queries)
# Shape casts (X1): ShapeCast and ShapeCastAll by hand numbers, the settled-body rest depth, and a seeded corpus of every cast shape against every
# collider kind held against two references that share nothing with the sweep (the solver's own narrowphase sub-stepped at 2048 samples, and
# a double-precision GJK oracle), terrain in the solver's model against an independent oracle, and the properties of a read.
add_engine_test(test_shapecast)
add_engine_test(test_meshgen)
# The BMFont reader: a .fnt into glyph quads, so a game can draw text IN THE
# WORLD. ImGui's atlas is the engine's only other text and it draws in screen
# space, so nothing could put a glyph at a level's own coordinates before this.
add_engine_test(test_bitmapfont)
add_engine_test(test_heightfield)
# Heightmap terrain (S25): the decoder (8 and 16 bit gray PNG, raw little-endian 16 bit), its conversion and caps, the heights cache, the collider's source, the mesh bake
# and the hash. CPU only, no device. WORKING_DIRECTORY: it reads the committed fixtures of tests/fixtures/heightmap, which resolve against the repository root.
add_engine_test(test_heightmap)
set_tests_properties(test_heightmap PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
add_engine_test(test_joints)
add_engine_test(test_convexhull)
add_engine_test(test_decomposition)
add_engine_test(test_draworder)
add_engine_test(test_nav)
# The uniform grid over units, projectiles and pickups (card HS1): its queries against a brute force, insertion-order permutations, counts and a pinned hash.
add_engine_test(test_spatialgrid)
# The flow-field service (card HS3): the cost map, fields built a fixed number of cells at a time against a relaxation oracle, the glided direction, the cache's rules and pins.
add_engine_test(test_flowfield)
# Size classes, placement queries, dynamic obstacles and terrain on a navigation grid (HS4).
add_engine_test(test_navmap)
add_engine_test(test_renderplan)
add_engine_test(test_sprite)
# Tween and easing (S18): the 31 curves held to a Python transcription bit for bit (tools/easing_ref.py), the tween step, its targets and refusals, and its place in the state hash.
# WORKING_DIRECTORY: it reads src/core/Easing.cpp to prove the curves call nothing from the C runtime but sqrt and fmod.
add_engine_test(test_tween)
set_tests_properties(test_tween PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# Feedback and juice (S27): the effect lifetime, the presentation random stream, the sound cue, the effect API and the glue from animation events.
add_engine_test(test_feedback)
add_engine_test(test_tilemap)
# Tile collision, one-way platforms and moving platforms (S35): the shape table and the seam rule, a body on, across and against a grid of cells held to the
# same colliders made of boxes, hulls and slopes, the queries and the shape cast over the cells, one-way contacts, and a platform that carries what stands on it.
add_engine_test(test_tilecollision)
# WORKING_DIRECTORY: it loads tests/smoke/tile_world.scene (the scene of tools/verify-replay.sh's tile run), which resolves against the repository root.
set_tests_properties(test_tilecollision PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
add_engine_test(test_uilayer)
# The UI's text (S13): the named font faces (core/UIFonts.hpp) built into an ImGui context with no backend from the fixture fonts of tests/fixtures/ui, and what
# measures and draws a label, a button caption and a field in the face they name.
add_engine_test(test_uitext)

# The simulation's own sin, cos, asin, atan2 and pow, pinned bit for bit so the
# determinism claim holds across C runtimes (DetMath.hpp).
add_engine_test(test_detmath)
add_engine_test(test_environmentmap)
add_engine_test(test_assetdatabase)
add_engine_test(test_serialize)
add_engine_test(test_frustum)
add_engine_test(test_input)
# The four pad slots (S12): the rule that keeps player 2 player 2 when player 1 puts the pad down, and the hidden run's empty list.
add_engine_test(test_pads)
# WORKING_DIRECTORY: it reads the three backends' sources (src/platform/Gamepads.cpp, android/AndroidApp.cpp, ios/IOSApp.mm) for the field that makes a pad rumble-able.
set_tests_properties(test_pads PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# The input map asset (S12): the .inputmap file's reader, writer and limits, Input::ApplyMap and CurrentMap, the player's overrides,
# and the shipped default map held equal to the default bindings. WORKING_DIRECTORY: it reads assets/input/default.inputmap.
add_engine_test(test_inputmap)
# SKIP_RETURN_CODE 77: the writer's forced decimal point is shown only under a locale whose decimal point is a comma, and a machine with none
# installed says NOT CHECKED (tests/TestHarness.hpp notChecked) instead of passing without it. Generate one without installing anything:
# localedef -i de_DE -f UTF-8 <dir>/de_DE.UTF-8, then LOCPATH=<dir> (the review pass of S12 ran it that way).
set_tests_properties(test_inputmap PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}" SKIP_RETURN_CODE 77)
add_engine_test(test_spotlight)
add_engine_test(test_lightselection)
add_engine_test(test_clustergrid)
# 2D point lights: the gather that packs Light2DComponents for scene binding 12,
# and shader.frag's light loop through its CPU twin, Light2D::Contribution. Pure
# arithmetic, so it needs no working directory; test_materials holds the
# shader's declarations to the same constants.
add_engine_test(test_light2d)
add_engine_test(test_shadowcache)
add_engine_test(test_resourcesync)
add_engine_test(test_layerstack)
add_engine_test(test_determinism)
add_engine_test(test_replay)
# Time control (core/TimeControl.hpp, core/TickPacer.hpp): the accumulator behind the app's tick loop, held bit for bit
# against the old loop, and the dial that paces it - scale, pause, hit-stop, the world hold - with the three rules that
# keep a pacing request from ever changing what a tick does.
add_engine_test(test_timecontrol)
# Stable entity ids: the opt-in allocator, the scene file's Id and NextEntityId, the loader's
# minting rule, and a spawn that reserves its id (core/EntityIds.hpp).
add_engine_test(test_entityids)
# Names and groups, and the order lookups answer in (core/EntityLookup.hpp, GroupsComponent): groups
# sorted and unique through the codec, undo and a prefab; a live world and its restored copy answering
# alike; a script's group change queued to the tick boundary. Writes scratch files (a scene and a prefab)
# into its working directory, which is the build tree's tests directory: it reads no asset, so it is not
# in the list below that runs from the repository root.
add_engine_test(test_lookup)
# The event queue (core/EventQueue.hpp): one tick later, a total delivery order, Emit only inside a
# tick, bounded, cleared by a scene replacement, in the state hash, and through the script ABI. Reads
# assets/scenes/SignalDemo.scene, so it runs from the repository root (below).
add_engine_test(test_events)
add_engine_test(test_camera)
# The 2D camera rig (S16, core/CameraFollow.hpp, core/CameraPresentation.hpp): follow on the tick, dead zone, look-ahead,
# bounds and zoom, shake, pixel fit and snap, parallax, the codec, the state hash and the script block.
add_engine_test(test_camera2d)
# WORKING_DIRECTORY: its driver cases load assets/scenes/MainScene.scene, which resolves against the repository root.
set_tests_properties(test_camera2d PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# Its authoring (core/CameraRigCodec.hpp, core/CameraRigOverlay.hpp, editor/CameraRigGizmo.hpp, editor/CameraRigInspector.hpp): the
# scene's words, hostile values, the overlay's rectangles and the two inspector sections through a headless ImGui frame.
add_engine_test(test_camerarig)
add_engine_test(test_codecextension)
# A game component described once - codec and inspector from one list of fields (core/ComponentFields.hpp).
add_engine_test(test_componentfields)
add_engine_test(test_pointshadow)
add_engine_test(test_cascades)
add_engine_test(test_jobs)
add_engine_test(test_uiinput)
add_engine_test(test_uinav)
add_engine_test(test_uicanvas)
add_engine_test(test_worldshapes)
# The physics debug view (core/DebugDraw.hpp): the pipelines that draw the shape lists, the outlines held to what the solver collides
# with, the joints, the last tick's contacts and the [DebugDraw] block. WORKING_DIRECTORY: it reads src/renderer/VulkanRenderer.cpp
# and loads assets/models/monument.gltf for a hull collider, which resolve against the repository root.
add_engine_test(test_debugdraw)
set_tests_properties(test_debugdraw PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# The editor's Collider tool without its UI (core/ColliderGeometry.hpp, editor/ColliderEdit.hpp, editor/ColliderGizmo.hpp; card S22b): the world
# description of a collider, the handles on it and what a drag turns into, the projection and its clipping at the camera, the outline held
# to what the solver collides with (a probe 0.01 outside and inside it, in a real physics step), Fit to bounds, one undo step, and the ImGui
# layer driven through a headless context. WORKING_DIRECTORY: it loads assets/models/monument.gltf for a hull collider, which resolves
# against the repository root.
add_engine_test(test_collideredit)
set_tests_properties(test_collideredit PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# The simulation driver's suite (HU17): created in C0 with what needs no driver - LegacyFrame, a verbatim transcription of the old
# frame that must reproduce the checkpoints the real app recorded, its own negative control, the corpus fixtures' claims, and
# source-text cases on what SupersonicApp::Run hands its phases and the order it calls them in; and, from C2 and C3, the frame delta's
# function and the tick itself (SimulationDriver::Simulate) held to that transcription world by world; and, from C4, the frame's other
# phases (PreSimulate, Interpolate, UpdateLayers, ResolveWorldTransforms, ApplyPendingSceneLoad, CloseFrameInput) one case each, and the
# headless composite RunFrame held to the same transcription, with a source-text case that Run and RunFrame call the phases in one order.
# WORKING_DIRECTORY: it reads src/core/SupersonicApp.hpp (the scene-loaded hook),
# src/core/SupersonicApp.cpp, src/core/SimulationDriver.cpp, src/core/StartupWorld.cpp, src/core/ScriptPluginPath.cpp, src/core/ScriptPluginPath.hpp,
# src/core/FrameTiming.hpp, src/core/SimulationClock.hpp,
# assets/scenes/MainScene.scene and tests/smoke/driver_*.scene and debugdraw_30hz.scene, which resolve against the repository root.
add_engine_test(test_simdriver)
# SKIP_RETURN_CODE 77: the suite's plugin cases need GameScripts beside the test binary and say NOT CHECKED without one (tests/TestHarness.hpp notChecked); a suite that passed
# everything it ran and ended with such a case returns 77, which ctest lists as Skipped and never as a pass (the build copies the plugin beside it: see sim_trace_host_plugin below).
set_tests_properties(test_simdriver PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}" SKIP_RETURN_CODE 77)
add_engine_test(test_screenoverlay)
# Pixels in memory: a swapchain readback packed into the PNG's byte order.
add_engine_test(test_imagepixels)
add_engine_test(test_gameruntime)
# Export presets (X5): the file format, the path and pattern rules, and what a preset asks of the packager. CPU only, no device; every case works on text or in a scratch folder of its own.
add_engine_test(test_exportpreset)
add_engine_test(test_packaging)
# SKIP_RETURN_CODE 77: Windows without Developer Mode refuses symlinks, so the cases that need one say NOT CHECKED (tests/TestHarness.hpp notChecked) and the
# suite ends Skipped, not Failed.
set_tests_properties(test_exportpreset test_packaging PROPERTIES SKIP_RETURN_CODE 77)
add_engine_test(test_userdata)
# SKIP_RETURN_CODE 77: the user-file layer's fault injection needs a way to take the write permission away (becoming `nobody` as root, a chmod otherwise), a resource limit
# and a fork; a leg this machine cannot make says NOT CHECKED (tests/TestHarness.hpp notChecked), and a suite that passed everything it ran and ended with one is Skipped.
set_tests_properties(test_userdata PROPERTIES SKIP_RETURN_CODE 77)
# The player's options as a file (S20, steps 2 and 3): the tolerant read, the write, the file's recovery, Apply against stand-ins, the controls over a real
# authored map, and the claim that a settings file changes nothing a run computes (a run of MainScene under two user-data folders hashes the same and one's
# recording replays under the other, with the control that a layer reading a setting into a transform does not). It runs MainScene, so from the repository root.
add_engine_test(test_savegame)
# SKIP_RETURN_CODE 77: the file's decimal point is shown under a locale whose decimal point is a comma only where the machine has one, and the camera demo of the window-shape case
# needs GameScripts beside the test binary; a machine with neither says NOT CHECKED (tests/TestHarness.hpp notChecked) and the suite ends Skipped, never a pass.
set_tests_properties(test_savegame PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}" SKIP_RETURN_CODE 77)
add_engine_test(test_checkpoint)
set_tests_properties(test_checkpoint PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
add_engine_test(test_mixer)
# The Android sound's policy, pure and header-only: when a stream is closed, opened anew and retried
# (core/AudioStreamKeeper.hpp), and when the app has earned its sound back (platform/AudioWake.hpp).
add_engine_test(test_audiostreamkeeper)
add_engine_test(test_audiowake)
add_engine_test(test_undo)
add_engine_test(test_materials)
add_engine_test(test_physics)
# The kinematic character controller (S2): move-and-slide on the shape casts, slopes, snap, step, platform carry, push; the hand scenes, the platform cases, the controller's refusals and
# whom it walks through, an independent double-precision reference on seeded random scenes, and the hash of its state.
add_engine_test(test_character)
# WORKING_DIRECTORY: it loads assets/scenes/PlatformerDemo.scene, which resolves against the repository root.
set_tests_properties(test_character PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
add_engine_test(test_audio)
# The audio engine's voice core, listener and spatial model (S10), on a HEADLESS engine: a mixer with no device, pumped by hand.
add_engine_test(test_audiospatial)
# The audio transport (S11): pause, seek, loop points, sample-accurate fades and scheduled starts, voice events, on a mixer with no device. Grows with the engine API, the ledger and the script block.
add_engine_test(test_audiotransport)
# WORKING_DIRECTORY: the host case runs a headless SimulationHost over assets/scenes/MainScene.scene, and the format cases read
# files beside the sources, which resolve against the repository root.
set_tests_properties(test_audiotransport PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# SKIP_RETURN_CODE 77: the legs of the three audio suites that need a machine with NO audio device (or a file the disk will not hold) say NOT CHECKED on one that has one, and
# the suite ends Skipped, never Failed and never as a pass.
set_tests_properties(test_audio test_audiospatial test_audiotransport PROPERTIES SKIP_RETURN_CODE 77)
add_engine_test(test_scripts)
set_tests_properties(test_scripts PROPERTIES SKIP_RETURN_CODE 77)
# WORKING_DIRECTORY (S27): the sample EffectDemoScript plays assets/prefabs/SparkBurst.prefab, a path the script names and the test cannot change, so it resolves against the repository root.
set_tests_properties(test_scripts PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# THE HARNESS THAT REALLY LOADS THE SAMPLE PLUGIN (S2): test_scripts loads GameScripts, in place, and runs its PlatformerCharacter script over a floor and a character. No other suite loaded
# the sample plugin (test_hotreload loads stubs). Without GameScripts in the tree (SUPERSONIC_BUILD_SCRIPT_PLUGIN=OFF, a game's subproject) the definition is absent and the case ends the suite
# Skipped, never as a pass.
if (TARGET GameScripts)
    target_compile_definitions(test_scripts PRIVATE SUPERSONIC_TEST_SAMPLE_PLUGIN="$<TARGET_FILE:GameScripts>")
    add_dependencies(test_scripts GameScripts)
endif()
# The script plugin ABI as a contract: every slot of every block wired, the layout pins and the
# version gate unconditional, the 64-bit entity token, and what a script can read and write of another
# entity's position. Reads src/core/ScriptPluginApi.h, so it runs from the repository root.
add_engine_test(test_scriptabi)
add_engine_test(test_hierarchy)
# Entity subtrees (card S5): the one codec that turns an entity's links into array indices, the subtree primitives
# (collect, destroy in a state-derived order, decompose), tree prefabs with their per-kind version, the world placement of
# a parented root, and what the editor's duplicate copies. Writes small prefab files into the working directory.
add_engine_test(test_prefabtree)
# Switching an entity or a subtree off (card S5): the flag and its inheritance, its persistence (scene, snapshot, prefab, hash),
# the interpolation rule that makes pooling safe, and what physics, scripts, flipbooks, particles, lights, the camera, audio,
# navigation, the UI and the slot gathers do with an inactive entity: the same as if it were deleted.
add_engine_test(test_activation)
# SKIP_RETURN_CODE 77: kept for a leg that cannot run (tests/TestHarness.hpp notChecked). Its audio leg runs on a HEADLESS engine since S10 (a mixer with no
# device), so it no longer says NOT CHECKED where there is no sound card; the decision that leg observes (AudioSystem::ShouldSound) is held without any engine.
set_tests_properties(test_activation PROPERTIES SKIP_RETURN_CODE 77)
add_engine_test(test_gltf)
add_engine_test(test_blending)
add_engine_test(test_skeletal)
# HP5: skeletal animation on the tick, the deterministic sampler and its hash, checkpoint and replay. WORKING_DIRECTORY: its cases
# load assets/models/bender.gltf (the list below).
add_engine_test(test_simanimation)
add_engine_test(test_particles)
# Emitters (X6): the spawn origin in world space, shapes and directions, the per-emitter seed, bursts, play control, the Edit-mode preview.
add_engine_test(test_emitters)
# WORKING_DIRECTORY: its sample case loads assets/prefabs/TexturedSpark.prefab and its picture, which resolve against the repository root.
set_tests_properties(test_emitters PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# The editor's half of the emitter (X6, step 5): the preview the editor layer drives, and the inspector section pressed through a headless ImGui context.
add_engine_test(test_emitterui)
# The engine's random numbers: SplitMix64 streams, the golden vectors tools/random_ref.py generates, the
# service's seeds and its place in the state hash (the determinism suites carry the rest of the proof). Reads
# assets/scenes/RandomWalk.scene, so it runs from the repository root (below).
add_engine_test(test_random)
add_engine_test(test_hotreload)
# SKIP_RETURN_CODE 77: a read-only plugin folder cannot be tried against the watching path by a privileged process (root writes into it), and says NOT CHECKED (tests/TestHarness.hpp
# notChecked); a run that passed everything else ends 77, which ctest lists as Skipped and never as a pass.
set_tests_properties(test_hotreload PROPERTIES SKIP_RETURN_CODE 77)
# The library test_hotreload loads as "a plugin that cannot work": built here so it
# exists on every platform and generator, and handed to the suite by its path. A
# system library stood in before; on Windows that was a renamed copy of
# kernel32.dll, and loading the copy crashed the suite (hotreload_stub.cpp says why).
add_library(test_hotreload_stub SHARED hotreload_stub.cpp)
set_target_properties(test_hotreload_stub PROPERTIES PREFIX "" OUTPUT_NAME "hotreload_stub")
target_compile_definitions(test_hotreload PRIVATE
    SUPERSONIC_TEST_STUB_LIBRARY="$<TARGET_FILE:test_hotreload_stub>")
add_dependencies(test_hotreload test_hotreload_stub)
# Real script plugins for test_hotreload, one library per case, all built from one source that
# includes nothing but the ABI header (hotreload_plugin.cpp says what each kind is). GOOD fits this
# engine; OLD is a plugin of the last major (it exports version 13 and no minor); NO_MINOR forgot
# the minor export; NEWER was built against a minor this engine does not have; SWAP_A and SWAP_B are
# the two halves of a successful swap (which build ran is visible in what its script writes). A path each, as a
# compile definition of the suite, the way the stub's is.
foreach(_kind GOOD:0 OLD:1 NO_MINOR:2 NEWER:3 SWAP_A:4 SWAP_B:5)
    string(REPLACE ":" ";" _parts "${_kind}")
    list(GET _parts 0 _name)
    list(GET _parts 1 _id)
    string(TOLOWER "${_name}" _lower)
    set(_target test_hotreload_plugin_${_lower})
    add_library(${_target} SHARED hotreload_plugin.cpp)
    set_target_properties(${_target} PROPERTIES PREFIX "" OUTPUT_NAME "hotreload_plugin_${_lower}"
                                                CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
    target_include_directories(${_target} PRIVATE ${SUPERSONIC_SRC}/src)
    target_compile_definitions(${_target} PRIVATE SUPERSONIC_TEST_PLUGIN_KIND=${_id})
    if (MSVC)
        target_compile_options(${_target} PRIVATE /W4)
    else()
        target_compile_options(${_target} PRIVATE -Wall -Wextra)
    endif()
    target_compile_definitions(test_hotreload PRIVATE
        SUPERSONIC_TEST_PLUGIN_${_name}="$<TARGET_FILE:${_target}>")
    add_dependencies(test_hotreload ${_target})
endforeach()
add_engine_test(test_log)
# ENSURE, ASSERT and VERIFY (S29). The two extra units compile core/Assert.hpp with asserts on and off, so both modes are covered in every tree.
add_engine_test(test_assert)
target_sources(test_assert PRIVATE assert_mode_on.cpp assert_mode_off.cpp)
# Fast projectiles (HP1, core/ProjectileSystem.hpp): the component's codec and hash, the swept mover, pierce and ricochet, the hit list and the pushes.
add_engine_test(test_projectiles)
# WORKING_DIRECTORY: its last case loads tests/smoke/projectiles.scene, which resolves against the repository root.
set_tests_properties(test_projectiles PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# Hit zones that follow a skeleton (HP7, core/HitboxSystem.hpp): the zones in the world, the ray query and its tie order, the history, projectiles,
# generation from a skeleton, the editor, and a headless run. WORKING_DIRECTORY: its cases load assets and tests/smoke scenes.
add_engine_test(test_hitboxes)
set_tests_properties(test_hitboxes PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# Surface types (HP14): the id on a collider, what carries it, the table and its editor. CPU only, no device.
add_engine_test(test_surfaces)
# The state hash broken down to entity and field (HS17), its dump, the ring of recent ticks and the replay's divergence hook.
add_engine_test(test_statebreakdown)
# WORKING_DIRECTORY: the world it builds reads tests/fixtures/heightmap/ramp16.png, which resolves against the repository root.
set_tests_properties(test_statebreakdown PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
add_engine_test(test_platform)
# The programs it runs are CMake's own command mode (S30: platform/Process and core/ScriptBuild), so the suite is told where this CMake is.
target_compile_definitions(test_platform PRIVATE SUPERSONIC_TEST_CMAKE="${CMAKE_COMMAND}")
# What the simulation did, counted (core/SimCounts.hpp), the pure report text of a --frames run (core/RunReport.hpp) and the
# speed scenes with their exact counts (tests/SpeedScenes.hpp, tools/speed/counts.json). Counts are asserted, milliseconds never.
add_engine_test(test_speed)
# WORKING_DIRECTORY: the counts file (tools/speed/counts.json) and the character scene's rig (assets/models/bender.gltf) resolve
# against the repository root.
set_tests_properties(test_speed PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")

# NOT a suite: a host that runs the real SupersonicApp with a layer that pauses the game from OnUpdate and never
# resumes it, so tools/verify-replay-stall.sh can show that a --frames replay a per-frame pause has stopped FAILS
# instead of ending as "Replay reproduced X of N" with exit status 0. SupersonicApp needs a window and a device, so
# no suite can run it; this is the smallest thing that does. Built with the suites, run by that script.
add_executable(replay_stall_host replay_stall_host.cpp)
target_link_libraries(replay_stall_host PRIVATE SupersonicCore)
if (MSVC)
    target_compile_options(replay_stall_host PRIVATE /W4)
else()
    target_compile_options(replay_stall_host PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(replay_stall_host PRIVATE /WX)
    else()
        target_compile_options(replay_stall_host PRIVATE -Werror)
    endif()
endif()

# NOT a suite: the real SupersonicApp with a small AI world published, the AI Debugger panel open and (with --debug-draw ai) the overlay (card HS9),
# for a scripted screenshot or a person's eyes; test_aidebug holds what a suite can. Needs a window and a device like the hosts above.
add_executable(ai_debug_host ai_debug_host.cpp)
target_link_libraries(ai_debug_host PRIVATE SupersonicCore)
if (MSVC)
    target_compile_options(ai_debug_host PRIVATE /W4)
else()
    target_compile_options(ai_debug_host PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(ai_debug_host PRIVATE /WX)
    else()
        target_compile_options(ai_debug_host PRIVATE -Werror)
    endif()
endif()

# NOT a suite: programs a person on a laptop runs to see what the queue's rows describe (docs/planning/2026-12-05-local-testing-queue.md), one layer each.
# What they call is held by the suites; these are for eyes and hands. All but turn_peer_host and data_tick_host (headless: a match of turns over UDP, a data asset read in a tick) open a window.
foreach (host strategy_view_host player_view_host turn_peer_host menu_host data_tick_host ragdoll_host)
    add_executable(${host} ${host}.cpp)
    target_link_libraries(${host} PRIVATE SupersonicCore)
    if (MSVC)
        target_compile_options(${host} PRIVATE /W4)
    else()
        target_compile_options(${host} PRIVATE -Wall -Wextra)
    endif()
    if (SUPERSONIC_WERROR)
        if (MSVC)
            target_compile_options(${host} PRIVATE /WX)
        else()
            target_compile_options(${host} PRIVATE -Werror)
        endif()
    endif()
endforeach()

# NOT a suite: a host that runs the real SupersonicApp in edit mode with the editor's COLLIDER TOOL on and one of four colliders it adds
# selected (card S22b), so that a scripted run (--hidden --frames N --screenshot-ui) shows the tool through ImGui's own Vulkan backend. The
# tool's arithmetic and its ImGui layer are held by test_collideredit; whether it draws on the real window is not something a suite can see.
# Run by hand and by the handoff (docs/planning/*-s22b-local-handoff.md); needs a window and a device like the hosts above.
add_executable(collider_tool_host collider_tool_host.cpp)
target_link_libraries(collider_tool_host PRIVATE SupersonicCore)
if (MSVC)
    target_compile_options(collider_tool_host PRIVATE /W4)
else()
    target_compile_options(collider_tool_host PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(collider_tool_host PRIVATE /WX)
    else()
        target_compile_options(collider_tool_host PRIVATE -Werror)
    endif()
endif()

# NOT a suite: a host that runs the real SupersonicApp as a packaged game on tests/fixtures/hk2/joint_rig.scene with a layer that turns
# one joint of the rig (card HK2), so that a scripted run shows the mesh, the socket props, the light and the sparks moving together. The
# matrices are held by test_skeletal; run by hand (docs/planning/2026-11-27-plan/cards/HK2.md).
add_executable(joint_override_host joint_override_host.cpp)
target_link_libraries(joint_override_host PRIVATE SupersonicCore)
if (MSVC)
    target_compile_options(joint_override_host PRIVATE /W4)
else()
    target_compile_options(joint_override_host PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(joint_override_host PRIVATE /WX)
    else()
        target_compile_options(joint_override_host PRIVATE -Werror)
    endif()
endif()

# NOT a suite: a host that runs the real SupersonicApp in edit mode with a scene to place things in, the editor's placement toolbar in a chosen state, the 2D view
# (or an axis view) and one entity selected (card S23), so that a scripted run (--hidden --frames N --screenshot-ui) shows the gizmo and the XY grid through ImGui's own
# Vulkan backend and prints how many grid lines the last frame emitted. The arithmetic is held by test_camera; whether the grid and the gizmo draw on the real window is
# not something a suite can see. A hidden window has no pointer, so every drag, orbit, pan, wheel and drop is the owner's (docs/planning/2026-12-19-s23-local-handoff.md).
add_executable(placement_host placement_host.cpp)
target_link_libraries(placement_host PRIVATE SupersonicCore)
if (MSVC)
    target_compile_options(placement_host PRIVATE /W4)
else()
    target_compile_options(placement_host PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(placement_host PRIVATE /WX)
    else()
        target_compile_options(placement_host PRIVATE -Werror)
    endif()
endif()

# NOT a suite: a listening pass for the voice transport of S11 (pause, resume, seek, two fades, loop points, a stop with a fade) on a real output device, with a
# line printed for every action. A suite holds the numbers and cannot hear a click; `--headless` runs the same sequence on the engine's own mixer with no waiting, so
# the cloud could run it (and heard nothing). Run by the person at the keyboard (docs/planning/2026-12-12-s11-local-handoff.md, step 6).
add_executable(audio_listen_host audio_listen_host.cpp)
target_link_libraries(audio_listen_host PRIVATE SupersonicCore)
if (MSVC)
    target_compile_options(audio_listen_host PRIVATE /W4)
else()
    target_compile_options(audio_listen_host PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(audio_listen_host PRIVATE /WX)
    else()
        target_compile_options(audio_listen_host PRIVATE -Werror)
    endif()
endif()

# NOT a suite: a host that runs the real SupersonicApp in edit mode with the editor's INPUT MAP PANEL open on a map (card S12, stage D), so that a
# scripted run (--hidden --frames N --screenshot-ui) shows the panel through ImGui's own Vulkan backend. The panel's rules are held by
# test_inputmap (its model and a headless ImGui frame); whether it draws on the real window is not something a suite can see. Run by hand and by the
# handoff (docs/planning/2026-12-09-s12-local-handoff.md); needs a window and a device like the hosts above.
add_executable(inputmap_panel_host inputmap_panel_host.cpp)
target_link_libraries(inputmap_panel_host PRIVATE SupersonicCore)
if (MSVC)
    target_compile_options(inputmap_panel_host PRIVATE /W4)
else()
    target_compile_options(inputmap_panel_host PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(inputmap_panel_host PRIVATE /WX)
    else()
        target_compile_options(inputmap_panel_host PRIVATE -Werror)
    endif()
endif()

# NOT a suite: a host that runs the real SupersonicApp through ONE LEVEL CHANGE, with the next level read ahead (SceneManager::Prepare) or not, and prints the frame times around
# the change (card X4, step 6). The suites hold that a prepared level loads at the tick that asked for it and that the registries take a finished decode; whether the change
# HITCHES on a real window is something a software device and a suite cannot say. Run by hand and by the hand-off (docs/planning/2026-12-19-x4-local-handoff.md); needs a window and
# a device like the hosts above, and is built with the suites and run by none.
add_executable(level_change_host level_change_host.cpp)
target_link_libraries(level_change_host PRIVATE SupersonicCore)
if (MSVC)
    target_compile_options(level_change_host PRIVATE /W4)
else()
    target_compile_options(level_change_host PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(level_change_host PRIVATE /WX)
    else()
        target_compile_options(level_change_host PRIVATE -Werror)
    endif()
endif()

# NOT a suite: the host of HK13's measurement (card HK13, Local): the real app with HUD images rewritten every frame, for the frame-time and [Gpu] numbers a software
# device cannot give and the eyes a suite does not have. It builds against the tree before HK13 too, for the "before".
add_executable(hud_update_host hud_update_host.cpp)
target_link_libraries(hud_update_host PRIVATE SupersonicCore)
if (MSVC)
    target_compile_options(hud_update_host PRIVATE /W4)
else()
    target_compile_options(hud_update_host PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(hud_update_host PRIVATE /WX)
    else()
        target_compile_options(hud_update_host PRIVATE -Werror)
    endif()
endif()

# NOT a suite: the host of S20's checks that only a real machine can make (docs/planning/2026-12-19-s20-local-handoff.md). In its `write` and `check`
# modes it needs no window: it writes and reads a settings file through PlayerSettings and the user-file layer (and, with a pause, through WriteAtomic's
# half-written seam, so that a script can kill it there: Windows' TerminateProcess is the leg the cloud box cannot run). In its `apply` mode it runs the
# real SupersonicApp with a layer that applies the file to the real window, so that a saved fullscreen mode is tried against a real mode list.
add_executable(settings_host settings_host.cpp)
target_link_libraries(settings_host PRIVATE SupersonicCore)
if (MSVC)
    target_compile_options(settings_host PRIVATE /W4)
else()
    target_compile_options(settings_host PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(settings_host PRIVATE /WX)
    else()
        target_compile_options(settings_host PRIVATE -Werror)
    endif()
endif()

# NOT a suite: THE TRACE HOST of the simulation corpus (HU17, C0, FROZEN once it landed). The real SupersonicApp with
# the observer tests/trace/TraceLayer.hpp and the corpus's extras (tests/trace/Extras.hpp) pushed, writing one text line per
# tick and per frame to the file named by SUPERSONIC_TRACE, so that tools/verify-sim-corpus.sh can compare two builds of
# the engine line by line. One source file compiles against the tree before the tick loop moved out of SupersonicApp::Run
# and against every tree after it; the traces of the unmodified app are kept outside git and every later commit must
# reproduce them. Like replay_stall_host it needs a window and a device to run, so no suite can; the tool runs it.
add_executable(sim_trace_host sim_trace_host.cpp)
target_link_libraries(sim_trace_host PRIVATE SupersonicCore)
if (MSVC)
    target_compile_options(sim_trace_host PRIVATE /W4)
else()
    target_compile_options(sim_trace_host PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(sim_trace_host PRIVATE /WX)
    else()
        target_compile_options(sim_trace_host PRIVATE -Werror)
    endif()
endif()
# THE PLUGIN BESIDE THE HOST. The host is built into <tree>/tests/ and GameScripts into <tree>/, while the engine finds the
# plugin only beside its own executable (and then under build/Release and build/Debug of the WORKING directory):
# left alone, TimeStutter, RandomWalk and SignalDemo would run with no scripts in the old binary and in the new, and every
# corpus line without a pin would read green about a different run. So the build copies the plugin next to the host, every
# time the host is built, and the trace's own `H` line says whether the scripts resolved. (A guess at the mechanism that
# the first build confirmed: an output directory shared with the plugin would also have worked.)
if (TARGET GameScripts)
    add_custom_target(sim_trace_host_plugin
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:sim_trace_host>
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:GameScripts> $<TARGET_FILE_DIR:sim_trace_host>
        DEPENDS GameScripts
        COMMENT "Copying the script plugin beside sim_trace_host")
    add_dependencies(sim_trace_host sim_trace_host_plugin)
    # test_simdriver's plugin cases need the same copy beside ITS binary (the same folder): a tree that builds only the suite (`--target test_simdriver`, a mutant's tree) had none,
    # and the cases said NOT CHECKED over a green suite.
    add_dependencies(test_simdriver sim_trace_host_plugin)
endif()

# NOT a suite: THE HEADLESS TRACE HOST (HU17, C6), the second half of the corpus's pair. The same observer (tests/trace/TraceLayer.hpp) and the same extras
# (tests/trace/Extras.hpp), included UNEDITED from the frozen files, pushed on a SimulationHost through RunHeadless, writing the same text to the file named by
# SUPERSONIC_TRACE: a corpus line run through sim_trace_host (the real SupersonicApp) and through this one differs only in what a window changes. It needs no window and
# no device, links no Vulkan loader, and is run by `tools/check.sh corpus` (the windowed-versus-headless comparison, `tools/verify-sim-corpus.sh modes`) and by `tools/check.sh headless` (K9 to K12's pins).
add_executable(sim_trace_headless sim_trace_headless.cpp)
target_link_libraries(sim_trace_headless PRIVATE SupersonicCore)
if (MSVC)
    target_compile_options(sim_trace_headless PRIVATE /W4)
else()
    target_compile_options(sim_trace_headless PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(sim_trace_headless PRIVATE /WX)
    else()
        target_compile_options(sim_trace_headless PRIVATE -Werror)
    endif()
endif()
if (TARGET GameScripts)
    # The plugin the trace host's build already copies into this folder (the engine finds it from beside the program), so the host builds after the copy.
    add_dependencies(sim_trace_headless sim_trace_host_plugin)
endif()

# NOT a suite: THE HEADLESS PROBE HOST (HU17, C6): RunHeadless with one layer that quits, pauses, or throws (SUPERSONIC_PROBE), so that the rows of a headless run's
# exit-code table that only a game's code can reach (`short`, `stalled`, an exception from a layer) are read off real processes. Links no Vulkan loader.
add_executable(headless_probe_host headless_probe_host.cpp)
target_link_libraries(headless_probe_host PRIVATE SupersonicCore)
if (MSVC)
    target_compile_options(headless_probe_host PRIVATE /W4)
else()
    target_compile_options(headless_probe_host PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(headless_probe_host PRIVATE /WX)
    else()
        target_compile_options(headless_probe_host PRIVATE -Werror)
    endif()
endif()

# NOT a suite: THE ADDITIVE REPLAY HOST (X4): the engine with one layer that loads and unloads additive scenes at fixed ticks, so that a recording of a world holding them can be made, replayed and pinned
# (tools/check.sh replay through its window, headless through RunHeadless).
add_executable(additive_replay_host additive_replay_host.cpp)
target_link_libraries(additive_replay_host PRIVATE SupersonicCore)
if (MSVC)
    target_compile_options(additive_replay_host PRIVATE /W4)
else()
    target_compile_options(additive_replay_host PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(additive_replay_host PRIVATE /WX)
    else()
        target_compile_options(additive_replay_host PRIVATE -Werror)
    endif()
endif()

# NOT a suite: THE NET PEER HOST (S26, round 3, step 6): RunHeadless with the layers a lockstep game's main would push, a real UDP socket on 127.0.0.1, a wall clock, the handshake and a
# LockstepSession (tests/NetPeer.hpp is the glue), so that tools/verify-net-udp.sh can run two PROCESSES of it and compare every tick's hash. Needs no display and no device; says NOT CHECKED (exit 77)
# where no UDP socket can be opened. Links no Vulkan loader.
add_executable(net_peer_host net_peer_host.cpp)
target_link_libraries(net_peer_host PRIVATE SupersonicCore)
if (MSVC)
    target_compile_options(net_peer_host PRIVATE /W4)
else()
    target_compile_options(net_peer_host PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(net_peer_host PRIVATE /WX)
    else()
        target_compile_options(net_peer_host PRIVATE -Werror)
    endif()
endif()
# The script plugin the host loads in place when it is beside the binary (as sim_trace_headless does), so that two processes run beside one plugin as a game's would.
if (TARGET GameScripts)
    add_dependencies(net_peer_host sim_trace_host_plugin)
endif()

# THE LINK FLAG OF THE HEADLESS PROGRAMS (HU17, C7). SupersonicHeadless carries `-Wl,--as-needed` (CMakeLists.txt) so that its DT_NEEDED entries name no Vulkan loader and no ALSA
# whatever the linker's default is. The three programs here, which tools/verify-headless-link.sh holds to the same claim, did not, and relied on the default of the distribution's
# GCC (Ubuntu's passes --as-needed): the same tree linked by Clang 18 made all three NEED libvulkan.so.1 and libasound.so.2 (they undefine no vk or snd_ symbol, so the loader
# was only asked for), and the link check failed on them. test_simdriver is the suite that links the driver and the host.
if (UNIX AND NOT APPLE)
    foreach (_headlessProgram IN ITEMS test_simdriver sim_trace_headless headless_probe_host test_netproof net_peer_host)
        target_link_options(${_headlessProgram} PRIVATE -Wl,--as-needed)
    endforeach()
endif()

# Suites that read real assets need the project root, because asset paths
# resolve against the working directory.
set_tests_properties(
    test_gltf       # assets/models/monument.gltf
    test_blending   # assets/models/bender.gltf
    test_skeletal   # assets/models/bender.gltf
    test_simanimation # assets/models/bender.gltf
    test_activation # assets/models/bender.gltf, the rig the switched-off model case drives
    test_audio      # the shipped ambient clip
    test_convexhull # assets/models/monument.gltf, for the hull cache
    test_physics    # assets/scenes/MainScene.scene, to prove it has a floor
    test_scriptabi  # src/core/ScriptPluginApi.h, to prove its pins are not conditional
    test_events     # assets/scenes/SignalDemo.scene, the scene tools/verify-replay.sh records
    test_timecontrol # assets/scenes/TimeStutter.scene, the scene tools/verify-replay.sh records to show a stuttering run replays
    test_random     # assets/scenes/RandomWalk.scene, the scene tools/check.sh replay records to show a script's draws replay
    test_packaging  # copies assets/, and now checks the .meta files come too
    test_uitext     # tests/fixtures/ui/fonts.json and the fixture fonts beside it
    test_serialize  # tests/fixtures/ui/ui_widgets.scene, the settings menu the handoff of S14 has people look at (it must keep loading)
    test_uinav      # the same menu, walked with the six actions
    test_uiinput    # the same menu again (S14 review): a slider that sets the UI scale, held under a still pointer
    test_materials  # reads assets/shaders/shader.frag, to check the UV slot
                    # packing agrees with the shader that unpacks it, and
                    # that its 2D sprite switches, light mask shift and
                    # overlay binding are the ones VulkanPipeline.hpp states,
                    # and its 2D light buffer the one core/Light2D.hpp packs
    test_screenoverlay # reads assets/shaders/screen_overlay.vert, to check its
                       # vertex table is the one ScreenOverlay::CornerOf states,
                       # and bloom_composite.frag, to check its branches are
                       # numbered as RenderSettings::SceneEncoding is,
                       # bloom_composite, bloom_bright and bloom_blur.frag, to
                       # check the CPU twin (renderer/CompositeMath.hpp) copies
                       # their constants, and
                       # third_party/imgui/backends/imgui_impl_vulkan.cpp, to
                       # check the window overlay's pipeline blends as ImGui's
    PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")

# The engine against a real Vulkan device (tests/DeviceFixture.hpp): uploads, the texture and mesh registries, the
# pipeline cache, the deferred-destroy queue. A GPU, or Mesa's lavapipe in software under Xvfb, is enough; without one
# the suite prints "SKIPPED: ..." and exits with 77, which ctest lists as Skipped - never green by default (set
# SUPERSONIC_REQUIRE_DEVICE=1 where a device is expected, and a missing one is a failure instead). Run it where
# there is one: `xvfb-run -a ctest -R test_device` on a Linux machine with mesa-vulkan-drivers, plain ctest on a desktop.
# The label lets `ctest -L device` pick it out, and `ctest -LE device` leave it.
add_engine_test(test_device)
# WORKING_DIRECTORY: the overlay pipeline test reads assets/shaders/screen_overlay_*.spv, which resolve against it.
set_tests_properties(test_device PROPERTIES
    WORKING_DIRECTORY "${SUPERSONIC_SRC}"
    SKIP_RETURN_CODE 77
    SKIP_REGULAR_EXPRESSION "SKIPPED: test_device needs a Vulkan device"
    LABELS device)

# What the engine's own passes put in an image, read back and held against a CPU oracle (tests/GpuHarness.hpp, tests/FrameHarness.hpp):
# a depth pass of the test's own against an analytic depth, an HDR value above 1.0 in the scene target at one and four samples,
# the screen overlay's display-space blend, the 2D light shader against its CPU twin and against ShadowKeep, ScreenCapture::ReadRgba
# against WritePng. Never against a recorded value: pictures differ between GPUs. Same device rules as test_device above, and the
# repository root as its working directory: the shaders it builds pipelines from resolve against it.
add_engine_test(test_gpupass)
set_tests_properties(test_gpupass PROPERTIES
    WORKING_DIRECTORY "${SUPERSONIC_SRC}"
    SKIP_RETURN_CODE 77
    SKIP_REGULAR_EXPRESSION "SKIPPED: test_gpupass needs a Vulkan device"
    LABELS device)

# The fixture catalogue (tests/fixtures/fixtures.json), on the CPU: each scene loads, holds what its "covers" tags claim
# (a spot light that casts, a lone sun that does not, a flat environment file that exists, a probe with an object inside and
# one outside, a cut-out whose texture has texels on both sides of the cutoff, a skinned Animator, a 2D light that reaches a
# lit sprite, a DisplayEncoded scene) and loses the claim when the feature is taken out of it; AllPasses and MainScene
# satisfy none of the tags (the gap the fixtures close); at least one baseline is committed and the committed baselines name
# exactly the catalogue's entries.
# The pictures themselves are tools/fixtures.py's and need a device. WORKING_DIRECTORY: the scenes, the .hdr, the glTF and
# the texture resolve against the repository root.
add_engine_test(test_fixturescenes)
set_tests_properties(test_fixturescenes PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")

# cache/gltf is one folder, at the repository root, that the glTF importer writes an embedded image into (a temp sibling, renamed over the name) and that the packager copies whole. Under `ctest -j`
# a file that was gone between the packager's listing and its copy failed test_packaging ("failed copying cache/gltf: No such file or directory"), so the suites that write, remove or copy there
# do not run beside each other.
set_tests_properties(test_gltf test_assetprefetch test_device test_packaging PROPERTIES RESOURCE_LOCK gltf_cache)

# The folder the test binaries are in is shared too: test_packaging writes probe libraries there (a `GameScripts` of another platform's extension among them, to see it shipped), and test_simdriver lists the
# names beginning with `GameScripts` there before and after a headless host loads the plugin. Under `ctest -j` a probe made between the two listings failed test_simdriver ("the folder holds exactly what it
# did"), so the two do not run beside each other. APPEND, so that test_packaging keeps its lock above.
set_property(TEST test_packaging test_simdriver APPEND PROPERTY RESOURCE_LOCK test_binary_folder)

# A host test of the Android report's wording, which is Java. Not an add_engine_test: it has no .cpp, links nothing and
# compiles nothing in this build. ReportText.java has no android import, so tests/java/run_java_test.cmake compiles it
# and tests/java/ReportTextTest.java with a JDK's javac and runs them with java.
#
# Registered whether or not a JDK is found: a test that is not registered cannot be seen to be skipped, and the failure
# this guards against - the wording of the report's title going wrong - would then be unchecked without a word. It
# checks ReportText only; the glue that feeds it (PostMortem, SupersonicActivity) is compiled against android.jar.
# Without a JDK the runner prints "SKIPPED: ..." and ctest lists the test as Skipped. JAVA_HOME is looked in first, then
# PATH, the order the Android packager (a game's tools/) uses.
if (DEFINED ENV{JAVA_HOME})
    file(TO_CMAKE_PATH "$ENV{JAVA_HOME}" _supersonicJavaHome)
    set(_supersonicJavaHints "${_supersonicJavaHome}/bin")
endif()
find_program(SUPERSONIC_JAVAC javac HINTS ${_supersonicJavaHints})
find_program(SUPERSONIC_JAVA java HINTS ${_supersonicJavaHints})
add_test(NAME test_reporttext
    COMMAND ${CMAKE_COMMAND}
        "-DJAVAC=${SUPERSONIC_JAVAC}" "-DJAVA=${SUPERSONIC_JAVA}"
        "-DENGINE_DIR=${SUPERSONIC_SRC}" "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/test_reporttext"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/java/run_java_test.cmake")
set_tests_properties(test_reporttext PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: test_reporttext needs a JDK"
                                                TIMEOUT 300)

# The shader build path (F3): tools/ShaderTool.cmake, its job table (cmake/ShaderJobs.cmake), the compiler pin and the lock
# beside the blobs. Not an add_engine_test: it is a cmake -P script like test_reporttext, so it is a ctest entry beside it
# and not one of the suites the docs count. It needs no GPU and no real glslc: what its verify, build, lock and scratch legs
# need from a compiler is a stand-in built here (shaderlock/fake_glslc.cpp) that prints a pinned compiler's --version and
# writes a pure function of the source, the defines and the includes. A tree it works on is a COPY under its scratch
# directory; the committed blobs and lock are read and never written. See tests/shaderlock/run_shaderlock_test.cmake.
add_executable(shaderlock_fake_glslc shaderlock/fake_glslc.cpp)
set_target_properties(shaderlock_fake_glslc PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
if (MSVC)
    target_compile_options(shaderlock_fake_glslc PRIVATE /W4)
else()
    target_compile_options(shaderlock_fake_glslc PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(shaderlock_fake_glslc PRIVATE /WX)
    else()
        target_compile_options(shaderlock_fake_glslc PRIVATE -Werror)
    endif()
endif()
add_test(NAME test_shaderlock
    COMMAND ${CMAKE_COMMAND}
        "-DENGINE_DIR=${SUPERSONIC_SRC}" "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/test_shaderlock"
        "-DFAKE_GLSLC=$<TARGET_FILE:shaderlock_fake_glslc>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/shaderlock/run_shaderlock_test.cmake")
# A run that left a group out (no git, no symlinks, no stand-in given) ends with "SKIPPED: test_shaderlock ...", which ctest
# lists as Skipped; a run with a failure never prints it.
set_tests_properties(test_shaderlock PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: test_shaderlock" TIMEOUT 300)
# First-person aim, recoil and camera feel (HP10, core/PlayerAim.hpp, core/CameraFeel.hpp): golden tables, the closed form of the recoil spring, the hash and the replay. CPU only, no device.
add_engine_test(test_playeraim)
# WORKING_DIRECTORY: its replay and checkpoint cases load assets/scenes/MainScene.scene.
set_tests_properties(test_playeraim PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# Splines, curves and path following (HU8): arc lengths against known ones, golden tables from tools/spline_ref.py, the follower, the hash, replay, and the editor arithmetic. CPU only.
add_engine_test(test_spline)
# WORKING_DIRECTORY: its replay cases load tests/smoke/splines.scene.
set_tests_properties(test_spline PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# 3D camera rigs (HU18): the maths, the scene, the tick, the blends, the push-in and the picture. CPU only.
add_engine_test(test_camerarig3d)
# WORKING_DIRECTORY: its replay cases load tests/smoke/camerarig3d.scene.
set_tests_properties(test_camerarig3d PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# Agent movement and steering (HS5, core/Steering.hpp, core/NavAgentSystem.hpp). CPU only, no device. WORKING_DIRECTORY: its replay case loads the built-in input bindings from the repository.
add_engine_test(test_navagent)
set_tests_properties(test_navagent PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# Local avoidance and the crowd store (HS6, core/CrowdAvoidance.hpp). CPU only, no device. WORKING_DIRECTORY: its replay case loads the built-in input bindings from the repository.
add_engine_test(test_crowd)
# TIMEOUT 900 and not the others' 300: in a Debug build with checked iterators (GCC's _GLIBCXX_DEBUG took 422 s; MSVC's Debug checks them too) its
# runs of thousands of units pass 300 s without anything hanging.
set_tests_properties(test_crowd PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}" TIMEOUT 900)

# Localisation (HU4): the system language query, plural rules, string tables, the keys on UI components and what draws them, the script calls, the loading of a
# game's tables and the checker. No device and no window.
add_engine_test(test_localisation)
# WORKING_DIRECTORY: it reads the repository's scenes and writes under the temporary directory.
set_tests_properties(test_localisation PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")

# What the canvas does with a label's characters (HU5): the layout of core/UIText.hpp and what is drawn, measured and hit with it. No device and no window.
add_engine_test(test_textlayout)
# WORKING_DIRECTORY: its fixture faces (tests/fixtures/ui) resolve against the repository root.
set_tests_properties(test_textlayout PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")

# The characters between a label's string and its glyphs (HU5): UTF-8, Arabic joining, the bidirectional order. It loads libfribidi with dlopen, where a machine has
# it, as an oracle and never links it; without it those cases are NOT CHECKED and the suite is Skipped (SKIP_RETURN_CODE 77).
add_engine_test(test_textshaping)
target_link_libraries(test_textshaping PRIVATE ${CMAKE_DL_LIBS})
set_tests_properties(test_textshaping PROPERTIES SKIP_RETURN_CODE 77)

# HP13: animation graphs. The asset and its errors, blend weights, masked and additive layers, the state machine, frame and tick graphs.
add_engine_test(test_animgraph)
# Its tick cases load assets/models/bender.gltf.
set_tests_properties(test_animgraph PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")

# HP6: root motion (the tick) and inverse kinematics (the picture).
add_engine_test(test_rootmotion)
# Its headless case loads assets/models/bender.gltf.
set_tests_properties(test_rootmotion PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
add_engine_test(test_ik)
set_tests_properties(test_ik PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# The weapon effects kit (HP9, core/Beam.hpp, core/EffectsWorld.hpp, core/WeaponEffects.hpp): the beam's geometry and what is gathered for it, the effects world's lifetimes, its isolation from the state hash, and the hit glue. CPU only, no device.
add_engine_test(test_weaponfx)
# WORKING_DIRECTORY: its sample cases load assets/scenes/WeaponEffects.scene and the prefabs it plays.
set_tests_properties(test_weaponfx PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# Decals (HP4, core/Decals.hpp): where one is put, how long it lasts, what the bounded pool drops, what it rides and that none of it moves the simulation. CPU only, no device.
add_engine_test(test_decals)

# Commands, order queues and the command log (HS10). WORKING_DIRECTORY: its pinned run reads nothing from disk, but its replay case writes a scene under the temp folder.
add_engine_test(test_orders)
set_tests_properties(test_orders PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# The lockstep session layer (HS16): turns of commands over S26's exchange and the agreed drop of a player. The match case writes a scene under the temp folder.
add_engine_test(test_turnsession)
set_tests_properties(test_turnsession PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# Formations (HS7, core/Formations.hpp). CPU only, no device. WORKING_DIRECTORY: its checkpoint and replay cases load the built-in input bindings from the repository.
add_engine_test(test_formations)
set_tests_properties(test_formations PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")
# The strategy camera and the terrain pick (HS19, core/StrategyCamera.hpp, core/TerrainPick.hpp): the pick against hits worked by hand, a brute force over every triangle and the
# queries; the camera's maths and its per-frame driver. CPU only, no device.
add_engine_test(test_strategycamera)
# Selection (HS11, core/SelectionSet.hpp, core/SelectionPick.hpp, core/PointerGestures.hpp, core/SelectionDraw.hpp): the set and control groups, the picks over HS1's index, the
# gesture machine over scripted contacts and the marquee, ring and order-line pictures. CPU only, no device.
add_engine_test(test_selection)
# The selection highlight (HS20, core/Highlight.hpp, HighlightComponent in RenderSystem::BuildRecord, SelectionDraw::HealthBar): the draw record, the highlighted set, that no save, hash
# or headless run holds it, and the health bar's quads. CPU only, no device. It writes its scene into the working directory, so it runs in the source tree.
add_engine_test(test_highlight)
# Visibility and fog of war (HS12, core/VisionGrid.hpp, core/VisionSystem.hpp, core/VisionPresentation.hpp): line of sight against two oracles, the store, the hash, the checkpoint and the
# presentation. CPU only, no device.
add_engine_test(test_vision)
# The minimap (HS13, core/Minimap.hpp, core/MinimapScene.hpp): the mapping and the picker, the composed picture, the terrain colouring and what is read from the registry. CPU only, no device.
add_engine_test(test_minimap)
# Custom mouse cursors (HS21, core/MouseCursors.hpp, core/CursorDriver.hpp): the named table and the scaling, the command cursors' art, the plan and the driver against a
# fake platform, and WindowControl's members. CPU only, no window and no device.
add_engine_test(test_mousecursors)

# NOT a suite: the host of HS13's minimap (card HS13, Local): the real app with a minimap on the HUD, for the eyes and the composition and upload times a software device cannot
# give. A click on the minimap in a shown window moves the camera.
add_executable(minimap_host minimap_host.cpp)
target_link_libraries(minimap_host PRIVATE SupersonicCore)
if (MSVC)
    target_compile_options(minimap_host PRIVATE /W4)
else()
    target_compile_options(minimap_host PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(minimap_host PRIVATE /WX)
    else()
        target_compile_options(minimap_host PRIVATE -Werror)
    endif()
endif()

# NOT a suite: the host of HS20's selection highlight (card HS20, Local): the real app with the highlight, rings and health bars on four units, for the eyes.
add_executable(highlight_host highlight_host.cpp)
target_link_libraries(highlight_host PRIVATE SupersonicCore)
if (MSVC)
    target_compile_options(highlight_host PRIVATE /W4)
else()
    target_compile_options(highlight_host PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(highlight_host PRIVATE /WX)
    else()
        target_compile_options(highlight_host PRIVATE -Werror)
    endif()
endif()

# NOT a suite: the host of HS21's custom cursor (card HS21): the real app with a command cursor in the window. tools/verify-cursor-host.sh reads what it prints and what the X
# server shows; on a real screen the pointer is there for the eyes. cursor_x11.cpp opens Xlib and XFixes at run time, so nothing is linked for them.
add_executable(cursor_host cursor_host.cpp cursor_x11.cpp)
target_link_libraries(cursor_host PRIVATE SupersonicCore ${CMAKE_DL_LIBS})
if (MSVC)
    target_compile_options(cursor_host PRIVATE /W4)
else()
    target_compile_options(cursor_host PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(cursor_host PRIVATE /WX)
    else()
        target_compile_options(cursor_host PRIVATE -Werror)
    endif()
endif()

# Unit AI: brains, behaviour trees, state machines, the think schedule (HS8, core/AiBrain.hpp and core/AiWorld.hpp). CPU only, no device.
# WORKING_DIRECTORY: it loads tests/fixtures/ai/guard.aibrain, and its replay and checkpoint cases the built-in input bindings from the repository.
add_engine_test(test_ai)
# TIMEOUT 900, as test_crowd's: its long run is four runs of 32 units for 50,000 ticks and prints nothing while it goes. In a Release build the suite takes
# 3.4 s; built -O0 with GCC's _GLIBCXX_DEBUG it took 442 s (every check passed), and MSVC's Debug build on the CI runner passed 300 s.
set_tests_properties(test_ai PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}" TIMEOUT 900)
# AI debugging (HS9): the think history, its text, the overlay, the panel and the proof that none of it moves the simulation. CPU only.
add_engine_test(test_aidebug)

# The crowd's animation budget (HS14, core/AnimationBudget.hpp): clip slots, shared and quantised poses, level of detail and parallel posing, each held against the unbudgeted pose. CPU only, no device.
add_engine_test(test_animbudget)
# WORKING_DIRECTORY: its rig-reload case loads assets/models/bender.gltf.
set_tests_properties(test_animbudget PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")

# NOT a suite: a host that runs the real SupersonicApp as a packaged game on tests/smoke/anim_budget.scene with the crowd's animation budget (card HS14) set from the
# environment, so that tools/verify-anim-budget.sh can hold that sharing, parallel posing and holding the units out of view draw the unbudgeted picture.
add_executable(anim_budget_host anim_budget_host.cpp)
target_link_libraries(anim_budget_host PRIVATE SupersonicCore)
if (MSVC)
    target_compile_options(anim_budget_host PRIVATE /W4)
else()
    target_compile_options(anim_budget_host PRIVATE -Wall -Wextra)
endif()
if (SUPERSONIC_WERROR)
    if (MSVC)
        target_compile_options(anim_budget_host PRIVATE /WX)
    else()
        target_compile_options(anim_budget_host PRIVATE -Werror)
    endif()
endif()

# HP12: compound colliders. Mass properties, the codec, precedence, the solver's bodies of several parts and the part index of contacts and queries.
add_engine_test(test_compound)

# HP8: ragdolls and the cone-twist joint they are made of. The joint's arithmetic and solver, the definition made from a skeleton, the spawner
# and its cap, the pose write-back and what carries it.
add_engine_test(test_ragdoll)

# HP2: a second camera view: which camera is the main one and which are drawn over it, the composed view, layers, the codec and undo, the camera list. What the views draw is test_gpupass's.
add_engine_test(test_cameraviews)

# HP3: render-to-texture: names, which cameras get a picture, when one is drawn, the codec and the asset table. What the pictures are is test_gpupass.
add_engine_test(test_rendertexture)

# Data assets (HU16, core/DataSchema.hpp, core/DataAsset.hpp, core/DataAssetRegistry.hpp): the typed record and its file, what a run computed with, the registry and its hot reload, the
# replay lines and the end-to-end run through RunHeadless, and the editor's document. No device.
add_engine_test(test_dataasset)

# The ledger of resident resources, the census of who names them and the trim (HU13, core/ResourceLedger.hpp, core/ResourceCensus.hpp, core/ResourceControl.hpp). No device: the registries that
# hold GPU memory are test_device's.
add_engine_test(test_resourceledger)

# Touch (HU14, core/PointerGestures.hpp, core/TouchControls.hpp): swipes, pinches and turns, the tick-scoped recogniser and its replay, the virtual input source and claimed
# contacts, and the on-screen stick and button. No device.
add_engine_test(test_touch)

# Accessibility (HU10, core/Accessibility.hpp): text scale, reduce-motion, the flash limit, hold-to-toggle, captions and their persistence. No device.
add_engine_test(test_accessibility)
# WORKING_DIRECTORY: its caption face case loads tests/fixtures/ui/fonts.json, which resolves against the repository root.
set_tests_properties(test_accessibility PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")

# The engine's one way to read an asset (HU12, core/AssetIO.hpp): the mounts and their order, listings by bytes, a folder source, the filesystem behind them, reads from
# threads. No device. SKIP_RETURN_CODE 77: the pack tool's linked-folder leg needs a symlink (Windows without Developer Mode cannot make one) and says NOT CHECKED there.
add_engine_test(test_assetio)
set_tests_properties(test_assetio PROPERTIES SKIP_RETURN_CODE 77)

# HU12: every loader reads the same content out of a pack as out of loose files. It runs in the repository root, whose assets and fixtures it copies.
add_engine_test(test_packedassets)
set_tests_properties(test_packedassets PROPERTIES WORKING_DIRECTORY "${SUPERSONIC_SRC}")

# SKIP_RETURN_CODE 77: with no switch the order of contact Exit events is the C++ library's (std::unordered_set), so the digest recorded with libstdc++ that holds that order says NOT CHECKED
# on any other library; the same digest with the Exit events sorted is checked everywhere (tests/TestHarness.hpp notChecked).
add_engine_test(test_orderindependence)
set_tests_properties(test_orderindependence PROPERTIES SKIP_RETURN_CODE 77)

# HS2: the grid over collider bounds and the query index on it, against the walk over every collider.
add_engine_test(test_queryindex)
