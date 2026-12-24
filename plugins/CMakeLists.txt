# Hot-reloadable script plugins.
#
# Built as a separate shared library so it can be relinked while the engine is
# running. HotReloadEngine shadow-copies the output before loading it, which is
# what keeps the file unlocked for the next build on Windows.

add_library(GameScripts SHARED sample_scripts/SampleScripts.cpp)

# Only the C ABI header is needed - deliberately not the engine's include tree,
# so a plugin cannot accidentally depend on engine internals whose layout is not
# part of the contract.
target_include_directories(GameScripts PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

set_target_properties(GameScripts PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    PREFIX ""
)

# Land next to the executable, where the engine looks for it first.
#
# The editor executable has no output directory of its own, so it lands in
# ${CMAKE_BINARY_DIR} with a single-config generator (Ninja, Makefiles) and in
# ${CMAKE_BINARY_DIR}/<Config> with a multi-config one (Visual Studio, Xcode). The
# plugin was always put in the second place, which for Visual Studio is beside the
# executable and for everything else is one directory too deep - found only by the
# engine's fallback, a search of build/Release and build/Debug under the working
# directory, so hot reload worked only when the build directory was named exactly
# "build" and the engine was launched from the project root.
if (CMAKE_CONFIGURATION_TYPES)
    set_target_properties(GameScripts PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY             "${CMAKE_BINARY_DIR}/$<CONFIG>"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG       "${CMAKE_BINARY_DIR}/Debug"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE     "${CMAKE_BINARY_DIR}/Release"
        LIBRARY_OUTPUT_DIRECTORY             "${CMAKE_BINARY_DIR}/$<CONFIG>"
    )
else()
    set_target_properties(GameScripts PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY             "${CMAKE_BINARY_DIR}"
        LIBRARY_OUTPUT_DIRECTORY             "${CMAKE_BINARY_DIR}"
    )
endif()

if (MSVC)
    target_compile_options(GameScripts PRIVATE /W4)
else()
    target_compile_options(GameScripts PRIVATE -Wall -Wextra)
endif()

# A narrowing of the entity token is an ERROR in this target and nowhere else's business.
#
# SupersonicEntity is 64 bits (ABI 14) where the entity it replaced was an unsigned int, and a plugin
# that keeps one in an unsigned int, or keys a map by one, loses the upper half - the scene generation
# with it - with no diagnostic from /W4 or from -Wall -Wextra: GCC's -Wextra has no 64-to-32 narrowing
# warning at all. SUPERSONIC_WERROR does not reach this target (it covers SupersonicCore, the editor
# and the engine's suites), so without these the next such line in the sample would build. The sample as
# it stood at 13 keys its click counts by an unsigned int: carried over unchanged, it compiles with no
# diagnostic against the 14 header under -Wall -Wextra, and -Wconversion names the line (measured with
# GCC 13.3). Nothing else did.
#
# Narrowing only, not every warning: these are the diagnostics that say "this value no longer fits",
# and a plugin author reading them learns the thing the 14 bump changed. A trial under GCC 13.3
# counted what they find in the sample as it is now: none.
if (MSVC)
    # C4244 (conversion, possible loss of data) and C4267 (size_t to a smaller type).
    target_compile_options(GameScripts PRIVATE /we4244 /we4267)
else()
    target_compile_options(GameScripts PRIVATE -Wconversion -Werror=conversion)
endif()

# NO CONTRACTION, for the same reason SupersonicCore has none (CMakeLists.txt, "THE ARITHMETIC IS SPELLED
# OUT"): a script's arithmetic is simulation arithmetic - it runs on the fixed tick, writes the transform the
# state hash reads, and a recording of a plugin's run is checked against hashes made on another machine - and
# an FMA fusing a*b+c rounds once where the source says twice. Whether one is emitted depends on the target,
# and SupersonicCore's PUBLIC -ffp-contract=off does not reach a plugin, which links nothing of the engine
# (deliberately: see the include path above). So MouseTurnScript's `rotation -= delta * 0.01f` was two roundings
# on x86-64 (baseline x86-64 has no FMA) and one on arm64, where clang and GCC contract by default: measured on
# the sample's own arithmetic, clang for aarch64 emits fmsub/fmadd and nothing else without this, fmul and
# fsub/fadd with it, and GCC with -mfma emits 18 fused operations in the sample and none with it. MSVC's
# /fp:precise already does not contract on x64; it is written down so nobody wonders, as it is for the core.
if (MSVC)
    target_compile_options(GameScripts PRIVATE /fp:precise)
else()
    target_compile_options(GameScripts PRIVATE -ffp-contract=off)
endif()

# THE MSVC PDB OF A PLUGIN THE DEBUGGER HOLDS (S30; NOT BUILT: no MSVC on the machine this was written on). A debugger that has loaded the plugin keeps its
# GameScripts.pdb open, and the next link then fails to write it. The one candidate tried: before linking, move an existing one aside. Whether a debugger lets the
# rename happen is not known; if it does not, this is removed rather than added to. The rename is made by the script, which does not fail the build if it cannot.
if (MSVC)
    add_custom_command(TARGET GameScripts PRE_LINK
        COMMAND ${CMAKE_COMMAND} "-DPDB=$<TARGET_PDB_FILE:GameScripts>" -P "${CMAKE_CURRENT_SOURCE_DIR}/move_pdb_aside.cmake"
        VERBATIM)
endif()
