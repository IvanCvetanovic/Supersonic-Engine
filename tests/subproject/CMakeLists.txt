# THE SUBPROJECT LEG of `tools/check.sh options` (HU17, C7): a game's view of the engine, and nothing else.
#
# A game builds the engine with add_subdirectory(engine) and gets SupersonicCore, Supersonic::TestHarness and supersonic_add_test: no editor, no plugin, no engine
# suites and no headless program, because the options that build them default ON only when the engine is the TOP-LEVEL project (README.md, "Building a game against the
# engine"; UPGRADING.md, entry "HU17, C6": "a game that builds the engine as a subproject gets neither the option nor the target unless it asks"). Nothing else builds the
# engine that way, so a target that quietly became unconditional, or a SUPERSONIC_BUILD_* default that stopped looking at SUPERSONIC_IS_TOP_LEVEL, would reach every game
# at its next engine bump and pass every suite of the engine's own tree. This is that game, in a few lines:
#
#   cmake -S tests/subproject -B build-subproject                                        configure FAILS if the engine made an editor, a plugin, a headless program or a suite
#   cmake -S tests/subproject -B build-subproject-asked -DSUPERSONIC_BUILD_HEADLESS=ON \
#         -DSUPERSONIC_SUBPROJECT_EXPECT_HEADLESS=ON                                     configure passes: a game that ASKS gets the target
#   cmake -S tests/subproject -B build-subproject-wrong -DSUPERSONIC_BUILD_HEADLESS=ON   configure FAILS (the control: asked for it, and the probe expects none)
#
# tools/check.sh options runs all three, builds the first (the engine and one suite through supersonic_add_test: that a subproject's suite compiles, links and runs is what
# the second line of the README table promises), and requires the third to FAIL with the probe's words, because a probe that cannot fail proves nothing.
#
# It starts every configure of these trees with `-USUPERSONIC_BUILD_*` and `-USUPERSONIC_SUBPROJECT_EXPECT_HEADLESS`: a CMake cache keeps an option's value from the first
# configure of a tree, so a tree left by an earlier run would hold the editor, the plugin, the suites and the headless program as OFF whatever the engine's defaults had
# become, and the probe would pass. cache-control/ is the control that shows the hazard and the arguments' effect, on a project of four options.
cmake_minimum_required(VERSION 3.20)
project(SupersonicSubprojectProbe LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The engine is the checkout this folder is in: tests/subproject/../.. . A game names its own copy (a submodule at engine/); the path is the only difference.
get_filename_component(_probeEngineDir "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
option(SUPERSONIC_SUBPROJECT_EXPECT_HEADLESS "The probe expects SupersonicHeadless to exist (the game asked for it)" OFF)

add_subdirectory("${_probeEngineDir}" engine)

# What a game is promised ...
foreach (_wanted IN ITEMS SupersonicCore Supersonic::TestHarness)
    if (NOT TARGET ${_wanted})
        message(FATAL_ERROR "SUBPROJECT PROBE: the engine as a subproject did not give a game the target ${_wanted}")
    endif()
endforeach()
if (NOT COMMAND supersonic_add_test)
    message(FATAL_ERROR "SUBPROJECT PROBE: the engine as a subproject did not give a game supersonic_add_test")
endif()

# ... and what a game is NOT given unless it asks (the editor, the pack tool, the sample plugin, the engine's suites, the headless program).
foreach (_unasked IN ITEMS SupersonicEngine SupersonicPack GameScripts test_simdriver test_replay test_launchoptions sim_trace_headless headless_probe_host)
    if (TARGET ${_unasked})
        message(FATAL_ERROR "SUBPROJECT PROBE: the engine as a subproject made the target ${_unasked}, which a game gets only when it asks for it")
    endif()
endforeach()
foreach (_option IN ITEMS SUPERSONIC_BUILD_EDITOR SUPERSONIC_BUILD_PACK_TOOL SUPERSONIC_BUILD_SCRIPT_PLUGIN SUPERSONIC_BUILD_TESTS)
    if (${_option})
        message(FATAL_ERROR "SUBPROJECT PROBE: ${_option} is ON in a subproject build: its default is ON only when the engine is the top-level project")
    endif()
endforeach()
if (SUPERSONIC_SUBPROJECT_EXPECT_HEADLESS)
    # The game asked (-DSUPERSONIC_BUILD_HEADLESS=ON): it gets the target, and the option says so.
    if (NOT SUPERSONIC_BUILD_HEADLESS OR NOT TARGET SupersonicHeadless)
        message(FATAL_ERROR "SUBPROJECT PROBE: -DSUPERSONIC_BUILD_HEADLESS=ON gave a game no SupersonicHeadless")
    endif()
else()
    if (SUPERSONIC_BUILD_HEADLESS)
        message(FATAL_ERROR "SUBPROJECT PROBE: SUPERSONIC_BUILD_HEADLESS is ON in a subproject build that did not ask for it: its default is ON only when the engine is the top-level project")
    endif()
    if (TARGET SupersonicHeadless)
        message(FATAL_ERROR "SUBPROJECT PROBE: the engine as a subproject made SupersonicHeadless, which a game gets only when it asks for it")
    endif()
endif()

# A game's own surface shader (HK9), built by the function a game uses, for the probe suite: a compile that fails, or an include that does not resolve, fails the
# suite's build. With no GLSL compiler nothing is built, and the configure says so: that is NOT CHECKED, not a pass.
if (NOT COMMAND supersonic_add_surface_shader)
    message(FATAL_ERROR "SUBPROJECT PROBE: the engine as a subproject did not give a game supersonic_add_surface_shader")
endif()

# One suite, by the function a game uses (a game's own is `add_subdirectory(tests)`): it compiles against the engine's PUBLIC interface alone, links SupersonicCore, and runs.
enable_testing()
add_subdirectory(suite)
if (GLSL_COMPILER)
    supersonic_add_surface_shader(subproject_probe "${CMAKE_CURRENT_LIST_DIR}/suite/probe_surface.frag" "${CMAKE_BINARY_DIR}/surface")
    message(STATUS "SUBPROJECT PROBE: a surface shader is built to ${CMAKE_BINARY_DIR}/surface/probe_surface.spv")
else()
    message(STATUS "SUBPROJECT PROBE: NOT CHECKED - no GLSL compiler, so no surface shader is built")
endif()
