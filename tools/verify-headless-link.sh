#!/usr/bin/env bash
#
# THE LINK CHECK of the headless run (HU17, C7): the claim that `SupersonicHeadless` starts on a box with no Vulkan loader, no ALSA and no window
# system, held by four sub-checks, each with a CONTROL that must fail on `SupersonicEngine`, which has all of them.
#
#   tools/verify-headless-link.sh <build tree>            the four sub-checks on the four headless programs, then the four controls
#   tools/verify-headless-link.sh <build tree> --controls-only
#
# WHY FOUR. GLFW and ImGui are linked STATICALLY (the engine is `SupersonicCore`, a static library, and GLFW is added as a project of its own), so an
# object the linker pulls in DEFINES their symbols and `nm -u` never lists them: a check on undefined symbols alone sees none of the window. And the
# shared libraries (`libvulkan`, `libasound`) are named by DT_NEEDED and by the undefined `vk*` and `snd_*` symbols, which the check on DEFINED
# symbols cannot see. The fourth is of the HEADERS, because a public header that includes a renderer header makes every program that names it need the
# renderer's types, whatever the linker then drops.
#
#   (1) `readelf -d` NEEDED of each program names none of libvulkan, libasound, libX11.
#   (2) `nm -u` lists no `vk[A-Z]*` and no `snd_*` symbol (those come from shared libraries; a weak undefined one counts).
#   (3) `nm -C --defined-only` lists no `glfw*` symbol, no `ImGui_ImplGlfw*` or `ImGui_ImplVulkan*` (the BACKENDS: `ImGui_ImplStbTrueType_*` is the font
#       rasteriser inside imgui_draw and is not one), no `Supersonic::Window`, `Supersonic::VulkanRenderer` or `Supersonic::EditorLayer`.
#   (4) `c++ -std=c++20 -M` over the public headers (core/SimulationDriver.hpp, RecordingSession.hpp, SimulationHost.hpp, FrameTiming.hpp, HeadlessRun.hpp),
#       with the include path the build used (read from compile_commands.json, NOT the precompiled header, which holds vulkan.hpp), lists nothing under
#       the engine's OWN src/renderer/, src/platform/ or src/editor/ and no path containing imgui, vulkan or glfw (any case). The engine's own folders, not any
#       path with `platform/` in it: EnTT's entt/platform/android-ndk-r17.hpp and GLM's simd/platform.h are in the closure and must not trip it. `-M`, not
#       `-MM`: -MM drops a header found in a system directory, which is where <vulkan/vulkan.hpp> is on most machines.
#
# WHAT IT DOES NOT SAY. `ImGui::` symbols are NOT forbidden, and 900-odd of them are defined in every headless program (the ImGui core: imgui.cpp, imgui_draw.cpp,
# imgui_widgets.cpp, imgui_tables.cpp): `PlayMode.cpp` calls `TimeTravelDebugger::Clear()`, and that object also defines `RenderImGuiPanel`, so the linker takes the
# whole object. The core needs no library, no window and no GPU, and is linked statically; the count is printed as information. The card's sub-check (3) as it was
# first written ("no ImGui::*") fails for that reason by design, and moving `RenderImGuiPanel` out of TimeTravelDebugger's object (about thirty lines of editor code)
# would let it be as written: an optional follow-up for the owner, NOT done.
#
# A STRIPPED program has no symbols for (2) and (3) to read: `nm -u` and `nm --defined-only` print "no symbols" and every name looked for is absent, so both would PASS for want
# of anything to look at. Each of them therefore requires what it reads to be there (some undefined symbol for (2), `main` among the defined ones for (3)) and FAILS, saying
# the program has no symbols, when it is not; (1) reads the dynamic section, which a strip leaves, and is not affected. A control shows it on a stripped copy of SupersonicEngine.
#
# THE CONTROLS. A gate that cannot fail is the failure this repository has shipped before. Each sub-check is a function of TEXT (what readelf, nm or the compiler
# printed), and each control runs the real tool on SupersonicEngine (or, for (4), on core/SupersonicApp.hpp, the header that names the window, the renderer and the
# editor) and requires the sub-check to FAIL, for the reason it is meant to: the offending names it prints are the sub-check's own. A pattern that SupersonicEngine
# cannot show (libX11 is not among its NEEDED: GLFW is static and this tree's does not name it) is shown by a planted line. Without them a rename of
# `Supersonic::Window` would leave sub-check (3) looking for nothing, and a pass would mean nothing.
#
# Linux only: ELF, GNU readelf and nm. Elsewhere it prints NOT CHECKED and exits 77 (a skip is printed, never a pass).
#
# Exit status: 0 every sub-check passed and every control held; 1 a sub-check failed (the names are printed) or a control is BROKEN; 77 NOT CHECKED.

set -uo pipefail

TREE=""
CONTROLS_ONLY=0
for arg in "$@"; do
    case "$arg" in
        --controls-only) CONTROLS_ONLY=1 ;;
        -h|--help) sed -n '2,/^set -uo pipefail/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
        -*) echo "unknown argument: $arg" >&2; exit 2 ;;
        *) TREE="$arg" ;;
    esac
done
[ -n "$TREE" ] && [ -d "$TREE" ] || { echo "usage: tools/verify-headless-link.sh <build tree> [--controls-only]" >&2; exit 2; }
TREE="$(cd "$TREE" && pwd)"
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# The sources a tree was built from, for sub-check (4): the tree's own CMAKE_HOME_DIRECTORY, so that a tree made from ANOTHER checkout (a scratch worktree with a mutant
# applied) is held to ITS headers and not this checkout's. For a tree of this checkout it is this checkout.
SRC_ROOT="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$TREE/CMakeCache.txt" 2>/dev/null | head -n 1)"
[ -n "$SRC_ROOT" ] && [ -d "$SRC_ROOT/src/core" ] || SRC_ROOT="$ROOT"
cd "$ROOT"

if [ "$(uname -s)" != "Linux" ] || ! command -v readelf >/dev/null 2>&1 || ! command -v nm >/dev/null 2>&1; then
    echo "NOT CHECKED - the link check reads ELF files with GNU readelf and nm, which this machine does not have ($(uname -s))."
    echo "The headless programs' freedom from the Vulkan loader, ALSA and the window was not looked at. This is not a pass."
    exit 77
fi
CXX="${CXX:-c++}"
command -v "$CXX" >/dev/null 2>&1 || { echo "no C++ compiler ($CXX) for sub-check (4)" >&2; exit 2; }

PROGRAMS=(SupersonicHeadless tests/test_simdriver tests/sim_trace_headless tests/headless_probe_host)
CONTROL_PROGRAM="SupersonicEngine"
HEADERS=(core/SimulationDriver.hpp core/RecordingSession.hpp core/SimulationHost.hpp core/FrameTiming.hpp core/HeadlessRun.hpp)
CONTROL_HEADER="core/SupersonicApp.hpp"

for p in "${PROGRAMS[@]}" "$CONTROL_PROGRAM"; do
    [ -f "$TREE/$p" ] || { echo "no $TREE/$p: build it first (tools/check.sh headless does)" >&2; exit 2; }
done

FAILED=0
note_fail() { echo "FAIL $*" >&2; FAILED=1; }

# ---- the four sub-checks, as functions of text: each prints the offending names (nothing when clean) and returns 1 when there are any -------

NEEDED_BAD='^lib(vulkan|asound|X11)[.-]'
UNDEF_BAD='^ +[A-Za-z] (vk[A-Z]|snd_)'
DEFINED_PATTERNS=('glfw' 'ImGui_Impl(Glfw|Vulkan)' 'Supersonic::Window([^A-Za-z0-9_]|$)' 'Supersonic::VulkanRenderer([^A-Za-z0-9_]|$)' 'Supersonic::EditorLayer([^A-Za-z0-9_]|$)')
# The engine's own folders, and the three names of the closure that no engine header may reach.
HEADER_BAD_OWN='^src/(renderer|platform|editor)/'
HEADER_BAD_NAME='imgui|vulkan|glfw'

# (1) stdin: the DT_NEEDED names, one per line
check_needed() { local bad; bad="$(grep -E "$NEEDED_BAD" || true)"; [ -z "$bad" ] || { printf '%s\n' "$bad"; return 1; }; }
# (2) stdin: `nm -u`
check_undefined() { local bad; bad="$(grep -E "$UNDEF_BAD" || true)"; [ -z "$bad" ] || { printf '%s\n' "$bad" | sed 's/^ *//' | sort -u; return 1; }; }
# (3) stdin: `nm -C --defined-only`; the name is what follows the address and the type letter
check_defined() {
    local text bad="" pattern found
    text="$(sed -E 's/^[0-9a-fA-F]* +[A-Za-z] //')"
    for pattern in "${DEFINED_PATTERNS[@]}"; do
        found="$(printf '%s\n' "$text" | grep -E "$pattern" || true)"
        [ -z "$found" ] || bad="${bad}${found}"$'\n'
    done
    [ -z "$bad" ] || { printf '%s' "$bad" | sort -u; return 1; }
}
# (4) stdin: the closure of a header, one path per line, the repository's own path written from its root
check_headers() {
    local text own named
    text="$(cat)"
    own="$(printf '%s\n' "$text" | grep -E "$HEADER_BAD_OWN" || true)"
    named="$(printf '%s\n' "$text" | grep -iE "$HEADER_BAD_NAME" || true)"
    # The engine's own folders first (the ones a person has to fix), then what else names imgui, vulkan or glfw.
    [ -z "$own$named" ] && return 0
    { printf '%s\n' "$own"; printf '%s\n' "$named"; } | grep . | awk '!seen[$0]++'
    return 1
}

# a program is named relative to the tree, or by an absolute path (the control's stripped copy)
path_of()      { case "$1" in /*) printf '%s' "$1" ;; *) printf '%s' "$TREE/$1" ;; esac; }
needed_of()    { readelf -d "$(path_of "$1")" 2>/dev/null | sed -n 's/.*Shared library: \[\(.*\)\]/\1/p'; }
undefined_of() { nm -u "$(path_of "$1")" 2>/dev/null; }
defined_of()   { nm -C --defined-only "$(path_of "$1")" 2>/dev/null; }

# Whether stdin has a line matching the extended regular expression. NOT `grep -q`: that leaves at the first match, and the `printf` writing a long text
# into it (the 1.2 MB of `nm -C --defined-only` of a headless program) is then killed by SIGPIPE, which `pipefail` reads as a failure of the pipeline: a
# match reported as no match, a different victim on each run (measured at about one run in two). This reads all of its input.
has() { grep -E "$1" >/dev/null; }

# The include path the engine's own translation units were built with, from the compile database (the precompiled header is left out: it holds
# vulkan.hpp, which would put the loader's header into every closure). One path per line.
compile_flags() {
    local db="$TREE/compile_commands.json" line
    [ -f "$db" ] || { echo "no $db: configure with -DCMAKE_EXPORT_COMPILE_COMMANDS=ON (tools/check.sh does)" >&2; return 1; }
    line="$(awk '/"command":/ && /src\/core\/SimulationHost\.cpp/ { print; exit }' "$db")"
    [ -n "$line" ] || { echo "$db has no command for src/core/SimulationHost.cpp" >&2; return 1; }
    printf '%s\n' "$line" | grep -oE ' -(I[^ ]+|isystem [^ ]+|D[^ ]+)' | sed 's/^ //'
}
# The closure's paths are written from the repository root: the checkout's path is stripped in both of its spellings (a symlinked checkout has two), and a
# closure with no path under src/core/ at all was not normalised and says so rather than let the own-folder check match nothing.
closure_of() {   # <header relative to src/>: its closure, from the repository root
    local flags=() flag physical text
    physical="$(cd "$SRC_ROOT" && pwd -P)"
    while IFS= read -r flag; do flags+=($flag); done < <(compile_flags) || return 1
    [ "${#flags[@]}" -gt 0 ] || { echo "no include path read from the compile database" >&2; return 1; }
    text="$("$CXX" -std=c++20 "${flags[@]}" -M -x c++-header "$SRC_ROOT/src/$1" 2>/dev/null \
        | sed -e 's/\\$//' | tr -s ' ' '\n' | grep -v ':$' | grep . | sed -e "s#^$SRC_ROOT/##" -e "s#^$physical/##")" || return 1
    printf '%s\n' "$text" | has '^src/core/' || { echo "the closure of $1 names no path under src/core/ from $SRC_ROOT: its paths were not normalised" >&2; return 1; }
    printf '%s\n' "$text"
}

# (2) and (3) return 2, with the reason, for a program they cannot read symbols of: nothing to look at is not a pass.
sub1() { needed_of "$1" | check_needed; }
sub2() {
    local text; text="$(undefined_of "$1")"
    [ -n "$text" ] || { echo "nm -u lists no symbol of $1 at all: it is stripped (or nm cannot read it), so there is nothing for sub-check (2) to look at"; return 2; }
    printf '%s\n' "$text" | check_undefined
}
sub3() {
    local text; text="$(defined_of "$1")"
    printf '%s\n' "$text" | has '^[0-9a-fA-F]* +[Tt] main$' || { echo "nm lists no defined \`main\` for $1: it is stripped (or nm cannot read it), so there is nothing for sub-check (3) to look at"; return 2; }
    printf '%s\n' "$text" | check_defined
}
sub4() { local text; text="$(closure_of "$1")" || return 2; [ -n "$text" ] || { echo "the compiler listed nothing for $1" >&2; return 2; }; printf '%s\n' "$text" | check_headers; }

# ---- the sub-checks on the headless programs ---------------------------------------------------------------------------------------------

if [ "$CONTROLS_ONLY" -eq 0 ]; then
    echo "The four sub-checks on the headless programs:"
    for p in "${PROGRAMS[@]}"; do
        printf '  %-28s NEEDED: %s\n' "$p" "$(needed_of "$p" | tr '\n' ' ')"
        if out="$(sub1 "$p")"; then :; else note_fail "(1) $p NEEDS a library the headless run must not: $(printf '%s' "$out" | tr '\n' ' ')"; fi
        out="$(sub2 "$p")"; code=$?
        if [ "$code" -eq 2 ]; then note_fail "(2) $p: $out"
        elif [ "$code" -ne 0 ]; then note_fail "(2) $p has undefined symbols of the Vulkan loader or ALSA: $(printf '%s' "$out" | head -5 | tr '\n' ' ')"; fi
        out="$(sub3 "$p")"; code=$?
        if [ "$code" -eq 2 ]; then note_fail "(3) $p: $out"
        elif [ "$code" -ne 0 ]; then note_fail "(3) $p DEFINES the window's or the renderer's symbols: $(printf '%s' "$out" | head -5 | tr '\n' '|')"; fi
    done
    for h in "${HEADERS[@]}"; do
        out="$(sub4 "$h")"; code=$?
        if [ "$code" -eq 2 ]; then note_fail "(4) $h: the closure could not be read ($out)"
        elif [ "$code" -ne 0 ]; then note_fail "(4) the closure of $h reaches the window, the renderer, the editor or a third-party GPU header: $(printf '%s' "$out" | head -5 | tr '\n' ' ')"
        else printf '  %-28s closure: %s header(s), none of src/renderer, src/platform, src/editor, imgui, vulkan or glfw\n' "$h" "$(closure_of "$h" | wc -l | tr -d ' ')"; fi
    done
    # Information, never a failure: the ImGui core (see the header).
    for p in SupersonicHeadless; do
        echo "  information: $p defines $(defined_of "$p" | grep -c ' ImGui::') ImGui:: symbols (the ImGui CORE, statically linked, no window or GPU: TimeTravelDebugger's object is pulled in by PlayMode::Clear and also defines RenderImGuiPanel; SupersonicEngine defines $(defined_of "$CONTROL_PROGRAM" | grep -c ' ImGui::'))."
    done
    [ "$FAILED" -eq 0 ] && echo "The four sub-checks passed on ${#PROGRAMS[@]} programs and ${#HEADERS[@]} headers."
fi

# ---- the controls: each sub-check must FAIL on SupersonicEngine, for ITS OWN reason ---------------------------------------------------------

echo "The controls (each sub-check run on $CONTROL_PROGRAM, or on $CONTROL_HEADER for (4), must fail, naming what it is for):"
BROKEN=0
broken() { echo "CONTROL BROKEN: $*" >&2; BROKEN=1; }

# (1)
if out="$(sub1 "$CONTROL_PROGRAM")"; then broken "(1) passed $CONTROL_PROGRAM, which NEEDS $(needed_of "$CONTROL_PROGRAM" | tr '\n' ' ')"
else
    for lib in libvulkan libasound; do
        printf '%s\n' "$out" | has "^$lib" || broken "(1) failed $CONTROL_PROGRAM without naming $lib (it named: $(printf '%s' "$out" | tr '\n' ' '))"
    done
    echo "  (1) held: $CONTROL_PROGRAM NEEDS $(printf '%s' "$out" | tr '\n' ' ')"
fi
# libX11 is not among SupersonicEngine's NEEDED here: shown by a planted line, so that the pattern is not a dead one
if printf '%s\n' "libstdc++.so.6" "libX11.so.6" | check_needed >/dev/null; then broken "(1) did not fail a NEEDED list that names libX11.so.6"
else echo "  (1) held: a planted NEEDED libX11.so.6 fails it (SupersonicEngine's own NEEDED does not name libX11 in this tree)"; fi
if printf '%s\n' "libstdc++.so.6" "libm.so.6" "libgcc_s.so.1" "libc.so.6" | check_needed >/dev/null; then :; else broken "(1) failed the C and C++ runtimes alone"; fi

# (2)
out="$(sub2 "$CONTROL_PROGRAM")"; code=$?
if [ "$code" -eq 0 ]; then broken "(2) passed $CONTROL_PROGRAM, which has undefined vk and snd_ symbols"
elif [ "$code" -eq 2 ]; then broken "(2) could not read the symbols of $CONTROL_PROGRAM: $out"
else
    printf '%s\n' "$out" | has '(^| )vk[A-Z]' || broken "(2) failed $CONTROL_PROGRAM without naming a vk symbol"
    printf '%s\n' "$out" | has '(^| )snd_' || broken "(2) failed $CONTROL_PROGRAM without naming a snd_ symbol"
    echo "  (2) held: $CONTROL_PROGRAM has $(undefined_of "$CONTROL_PROGRAM" | grep -cE "$UNDEF_BAD") undefined vk/snd_ symbols ($(printf '%s' "$out" | head -2 | tr '\n' ' ')...)"
fi
if printf '%s\n' "                 w vkGetInstanceProcAddr" | check_undefined >/dev/null; then broken "(2) did not fail a WEAK undefined vk symbol"
else echo "  (2) held: a planted weak undefined vk symbol fails it"; fi
if printf '%s\n' "                 U memcpy@GLIBC_2.14" "                 U _ZNSt6vectorIiSaIiEEixEm" "                 U pthread_create" | check_undefined >/dev/null; then :; else broken "(2) failed ordinary undefined symbols"; fi

# (3), per pattern: every forbidden name must be shown present in SupersonicEngine, or that pattern is a dead one
defined_text="$(defined_of "$CONTROL_PROGRAM" | sed -E 's/^[0-9a-fA-F]* +[A-Za-z] //')"
shown=""
for pattern in "${DEFINED_PATTERNS[@]}"; do
    count="$(printf '%s\n' "$defined_text" | grep -cE "$pattern" || true)"
    if [ "${count:-0}" -gt 0 ]; then shown="$shown [$pattern: $count]"; else broken "(3) the pattern '$pattern' matches NO symbol of $CONTROL_PROGRAM: it could not fail"; fi
done
out="$(sub3 "$CONTROL_PROGRAM")"; code=$?
if [ "$code" -eq 0 ]; then broken "(3) passed $CONTROL_PROGRAM"
elif [ "$code" -eq 2 ]; then broken "(3) could not read the symbols of $CONTROL_PROGRAM: $out"
else echo "  (3) held: $CONTROL_PROGRAM defines${shown}"; fi
if printf '%s\n' "0000000000145290 t ImGui_ImplStbTrueType_FontSrcInit(ImFontAtlas*, ImFontConfig*)" "0000000000001000 T ImGui::NewFrame()" "0000000000002000 T Supersonic::WindowControl::Get()" | check_defined >/dev/null; then
    echo "  (3) held: the font rasteriser's ImGui_ImplStbTrueType_*, the ImGui core and a Supersonic::WindowControl are not forbidden (they are not the window)"
else broken "(3) failed the ImGui core, the stb font rasteriser or Supersonic::WindowControl, which are not the window"; fi

# (2) and (3) on a STRIPPED program: nothing to read is a failure, not a pass
stripped_dir="$(mktemp -d "${TMPDIR:-/tmp}/headless-link-strip.XXXXXX")"
if ! command -v strip >/dev/null 2>&1; then
    echo "  (2) and (3): NOT RUN, no strip(1) here to make a stripped copy of $CONTROL_PROGRAM (it is part of binutils, with nm and readelf)"
else
    cp "$TREE/$CONTROL_PROGRAM" "$stripped_dir/stripped" && strip "$stripped_dir/stripped"
    out2="$(sub2 "$stripped_dir/stripped")"; code2=$?
    out3="$(sub3 "$stripped_dir/stripped")"; code3=$?
    if [ "$code2" -ne 2 ]; then broken "(2) read a STRIPPED copy of $CONTROL_PROGRAM as a program with nothing wrong (exit $code2): it passes for want of symbols"
    elif [ "$code3" -ne 2 ]; then broken "(3) read a STRIPPED copy of $CONTROL_PROGRAM as a program with nothing wrong (exit $code3): it passes for want of symbols"
    else echo "  (2) and (3) held: a stripped copy of $CONTROL_PROGRAM is refused by both for having no symbols to read ($(printf '%s' "$out2" | cut -c1-60)...)"; fi
    # (1) is not blind to it: the dynamic section survives a strip
    if sub1 "$stripped_dir/stripped" >/dev/null; then broken "(1) passed a stripped copy of $CONTROL_PROGRAM, which still NEEDS libvulkan"; fi
fi
rm -rf "$stripped_dir"

# (4)
out="$(sub4 "$CONTROL_HEADER")"; code=$?
if [ "$code" -eq 0 ]; then broken "(4) passed $CONTROL_HEADER, which includes the window, the renderer and the editor"
elif [ "$code" -eq 2 ]; then broken "(4) the closure of $CONTROL_HEADER could not be read: $out"
else
    printf '%s\n' "$out" | has '^src/renderer/' || broken "(4) failed $CONTROL_HEADER without naming a src/renderer/ header"
    printf '%s\n' "$out" | has '^src/platform/' || broken "(4) failed $CONTROL_HEADER without naming a src/platform/ header"
    printf '%s\n' "$out" | has '^src/editor/' || broken "(4) failed $CONTROL_HEADER without naming a src/editor/ header"
    echo "  (4) held: the closure of $CONTROL_HEADER reaches $(printf '%s\n' "$out" | grep -cE '^src/(renderer|platform|editor)/') headers of src/renderer, src/platform and src/editor (and $(printf '%s\n' "$out" | grep -ciE "$HEADER_BAD_NAME") named imgui, vulkan or glfw)"
fi
# the closure of a public header contains EnTT's entt/platform/ and GLM's simd/platform.h, which must NOT trip the check
if printf '%s\n' "third_party/entt-3.13.2/src/entt/platform/android-ndk-r17.hpp" "third_party/glm/glm/simd/platform.h" "src/core/Components.hpp" | check_headers >/dev/null; then
    echo "  (4) held: entt/platform/android-ndk-r17.hpp and glm's simd/platform.h do not trip it (the engine's own src/platform/ does)"
else broken "(4) failed a third-party platform/ header, which is not the engine's own"; fi
# a planted renderer include in a public header: the real compiler on a scratch header
planted="$(mktemp -d "${TMPDIR:-/tmp}/headless-link-plant.XXXXXX")"
trap 'rm -rf "$planted"' EXIT
printf '#pragma once\n#include "core/SimulationHost.hpp"\n#include "renderer/VulkanContext.hpp"\n' > "$planted/Planted.hpp"
flags=(); while IFS= read -r flag; do flags+=($flag); done < <(compile_flags)
if "$CXX" -std=c++20 "${flags[@]}" -M -x c++-header "$planted/Planted.hpp" 2>/dev/null | sed -e 's/\\$//' | tr -s ' ' '\n' | grep -v ':$' | grep . | sed -e "s#^$SRC_ROOT/##" | check_headers >/dev/null; then
    broken "(4) did not fail a public header that includes renderer/VulkanContext.hpp"
else echo "  (4) held: a header that includes renderer/VulkanContext.hpp on top of core/SimulationHost.hpp fails it"; fi

if [ "$BROKEN" -ne 0 ]; then echo "link check: CONTROL BROKEN (above): a sub-check that cannot fail proves nothing." >&2; exit 1; fi
if [ "$FAILED" -ne 0 ]; then echo "link check: FAILED (above)." >&2; exit 1; fi
if [ "$CONTROLS_ONLY" -eq 1 ]; then echo "link check: every control held."; else echo "link check: passed, and every control held."; fi
