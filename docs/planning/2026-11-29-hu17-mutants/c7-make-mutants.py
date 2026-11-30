#!/usr/bin/env python3
"""Writes the C7 mutant patches (HU17, C7: the permanent gates) from the sources of the tree it is run in.

    python3 docs/planning/2026-11-29-hu17-mutants/c7-make-mutants.py <output folder>

Run it at the root of a CLEAN checkout (a scratch worktree of the commit after C6's fix pass or of any later commit that has not edited the lines below): each mutant is
one edit to one file, asserted to apply exactly once, written as a `git diff` patch, and undone before the next. What each patch is for, and what caught it, is the table in
this folder's README ("C7: the permanent gates"). The patches are of the thing a GATE guards (the link of the headless program, the plugin folder, the frame the headless host
runs, a CMake default a game relies on), never of the gate itself: a gate that cannot fail is shown by its own controls (selftest, selftest-modes, --selftest, the link check's
controls), not by these.
"""
import subprocess
import sys
from pathlib import Path

ROOT = Path.cwd()
OUT = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "c7-patches"
OUT.mkdir(parents=True, exist_ok=True)


def run(*args):
    return subprocess.run(args, cwd=ROOT, capture_output=True, text=True, check=True).stdout


def mutant(name, path, old, new, *more):
    """One edit to one file (`old` -> `new`, each asserted to occur exactly once); `more` is further (old, new) pairs of the SAME file, for an edit that needs an include too."""
    file = ROOT / path
    text = file.read_text()
    for before, after in ((old, new),) + tuple(more):
        assert text.count(before) == 1, f"{name}: the text to replace occurs {text.count(before)} times in {path}: {before[:60]!r}"
        text = text.replace(before, after)
    file.write_text(text)
    try:
        (OUT / f"c7-{name}.patch").write_text(run("git", "diff", "--", path))
    finally:
        run("git", "checkout", "--", path)
    print(f"wrote c7-{name}.patch")


# ---- the link check: one mutant for each of its four sub-checks, each meant to be caught by THAT sub-check and no other --------------------------------------------------

# (1) the headless program NEEDS libvulkan: a library named with --no-as-needed in front of it, as a CMake edit that links the loader would make it
mutant("L1-headless-needs-libvulkan", "CMakeLists.txt",
       "        target_link_options(SupersonicHeadless PRIVATE -Wl,--as-needed)\n    endif()\n",
       "        target_link_options(SupersonicHeadless PRIVATE -Wl,--as-needed)\n    endif()\n"
       "    target_link_libraries(SupersonicHeadless PRIVATE -Wl,--no-as-needed vulkan -Wl,--as-needed)\n")

# (2) an undefined (weak) vk symbol: the program asks for the address of a Vulkan function, which the loader would have to resolve
mutant("L2-headless-references-a-vk-symbol", "src/headless_main.cpp",
       "int main(int argc, char** argv) {\n",
       "extern \"C\" __attribute__((weak)) void vkCreateInstance();\n"
       "int main(int argc, char** argv) {\n"
       "    volatile std::uintptr_t c7Probe = reinterpret_cast<std::uintptr_t>(&vkCreateInstance);\n"
       "    (void)c7Probe;\n",
       ("#include <cstdlib>\n", "#include <cstdint>\n#include <cstdlib>\n"))

# (3) a DEFINED window symbol: glfw* (GLFW is static, so a pulled-in object defines it and `nm -u` never lists it), and one of the engine's own window classes
mutant("L3a-headless-defines-a-glfw-symbol", "src/headless_main.cpp",
       "int main(int argc, char** argv) {\n",
       "extern \"C\" int glfwInit() { return 1; }\n"
       "int main(int argc, char** argv) {\n")
mutant("L3b-headless-defines-supersonic-window", "src/headless_main.cpp",
       "int main(int argc, char** argv) {\n",
       "namespace Supersonic { struct Window { static int Probe(); }; int Window::Probe() { return 1; } }\n"
       "int main(int argc, char** argv) {\n"
       "    (void)Supersonic::Window::Probe();\n")

# (4) a public header whose closure reaches the renderer: it compiles and links exactly as before (nothing uses it), which is why only a look at the closure sees it
mutant("L4-header-includes-the-renderer", "src/core/SimulationHost.hpp",
       "#pragma once\n",
       "#pragma once\n#include \"renderer/VulkanContext.hpp\"\n")

# ---- two processes beside one plugin ---------------------------------------------------------------------------------------------------------------------------------------

# the plugin is WATCHED (copied to <stem>.loaded<serial><ext> beside it) and not loaded in place: C6's O7, here against the leg that holds it
# (c6-O7-the-plugin-is-watched-not-loaded-in-place.patch is the same edit and applies to this tree too)

# the result line's hash depends on the process: two runs of one world no longer agree
mutant("T2-the-hash-depends-on-the-process", "src/core/HeadlessRun.cpp",
       "    std::snprintf(hash, sizeof(hash), \"%016llx\", static_cast<unsigned long long>(summary.hash));",
       "    std::snprintf(hash, sizeof(hash), \"%016llx\", static_cast<unsigned long long>(summary.hash) ^ static_cast<unsigned long long>(::getpid()));",
       ("#include <cstdio>\n", "#include <cstdio>\n#include <unistd.h>\n"))

# ---- the frame the headless host runs (SimulationDriver::RunFrame): what a windowed run and the pins cannot both see --------------------------------------------------------------

mutant("R1-runframe-does-not-interpolate", "src/core/SimulationDriver.cpp",
       "    Simulate({deltaTime, 0.0, false, true});\n\n    Interpolate();\n\n    UpdateLayers(deltaTime);",
       "    Simulate({deltaTime, 0.0, false, true});\n\n    UpdateLayers(deltaTime);")
mutant("R2-runframe-has-no-second-transform-pass", "src/core/SimulationDriver.cpp",
       "    CloseFrameInput(true);\n\n    ResolveWorldTransforms();\n}",
       "    CloseFrameInput(true);\n}")
mutant("R3-runframe-never-publishes-the-virtual-view", "src/core/SimulationDriver.cpp",
       "    if (m_viewWidth >= 1 && m_viewHeight >= 1) {\n        PublishVirtualViewport(m_p.registry, static_cast<float>(m_viewWidth), static_cast<float>(m_viewHeight));\n    }\n",
       "")
mutant("R4-runframe-updates-the-layers-before-interpolating", "src/core/SimulationDriver.cpp",
       "    Interpolate();\n\n    UpdateLayers(deltaTime);",
       "    UpdateLayers(deltaTime);\n\n    Interpolate();")

# ---- what a game is promised by the engine as a subproject (the subproject leg of `tools/check.sh options`) -------------------------------------------------------------------

mutant("S1-headless-is-on-for-a-game", "CMakeLists.txt",
       'option(SUPERSONIC_BUILD_HEADLESS "Build the window-less run, SupersonicHeadless" ${SUPERSONIC_IS_TOP_LEVEL})',
       'option(SUPERSONIC_BUILD_HEADLESS "Build the window-less run, SupersonicHeadless" ON)')
mutant("S2-the-editor-is-on-for-a-game", "CMakeLists.txt",
       'option(SUPERSONIC_BUILD_EDITOR "Build the editor executable, SupersonicEngine" ${SUPERSONIC_IS_TOP_LEVEL})',
       'option(SUPERSONIC_BUILD_EDITOR "Build the editor executable, SupersonicEngine" ON)')
mutant("S3-the-engine-suites-are-on-for-a-game", "CMakeLists.txt",
       'option(SUPERSONIC_BUILD_TESTS "Build engine unit tests" ${SUPERSONIC_IS_TOP_LEVEL})',
       'option(SUPERSONIC_BUILD_TESTS "Build engine unit tests" ON)')
mutant("S4-headless-needs-the-suites", "CMakeLists.txt",
       "if (SUPERSONIC_BUILD_HEADLESS)\n    add_executable(SupersonicHeadless",
       "if (SUPERSONIC_BUILD_HEADLESS AND SUPERSONIC_BUILD_TESTS)\n    add_executable(SupersonicHeadless")
