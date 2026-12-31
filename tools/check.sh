#!/usr/bin/env bash
#
# Local checks, for Linux and macOS: the same ones CI runs, runnable without
# paying for a runner.
#
# CI is dispatch-only on purpose (the repository is private, so every automatic
# run is charged), and in the ten days after automatic runs were switched off the
# documented suite count drifted from 36 to 61 while the job built to catch it
# waited for a person to press a button. A check that has to be dispatched
# reports on request. So the ones that must not wait are here, and the `docs` and
# `shaders` steps are the SAME code CI runs - CI calls this file for them - so
# the two cannot drift apart.
#
#   tools/check.sh                run the default set: docs shaders build
#   tools/check.sh docs           documented counts match the build, and the shader pin matches ci.yml and the lock
#   tools/check.sh shaders        the job table matches the disk, every blob matches the lock, and (with the PINNED glslc found)
#                                 every shader recompiles to its committed SPIR-V; --any-compiler lets a glslc that is not
#                                 the pin do it as a look
#   tools/check.sh build          Release build, then every suite
#   tools/check.sh options        configure with tests and plugin OFF, build the core, and run SupersonicHeadless there (MainScene's pin, both controls); then a game's
#                                 view of the engine (tests/subproject: add_subdirectory with no SUPERSONIC_* option must make no editor, plugin, suite or headless
#                                 program, one suite is built and run by supersonic_add_test, and asking for the headless program gets it; its own control must fail; the
#                                 trees' cached SUPERSONIC_BUILD_* entries are cleared on every configure, with a control that shows why)
#   tools/check.sh asan           ASan + UBSan + LSan build, every suite
#   tools/check.sh tsan           ThreadSanitizer build, the suites that use threads
#   tools/check.sh tidy           clang-tidy over the engine's own sources
#   tools/check.sh replay         record a run, replay it, corrupt a checkpoint (MainScene, TimeStutter, RandomWalk and SignalDemo,
#                                 and the parented and interpolated worlds of HU17's corpus, K9 to K12, each pinned to its known
#                                 checkpoints; a corrupted LAST checkpoint and a corrupted tick-60 one must each fail at that
#                                 tick); a replay a pause stopped must fail; what a layer is
#                                 delivered under a world hold (no event, no repeated contact edge); and the run seed
#                                 through the real app (recorded, pinned by the replay, and the two controls that must fail)
#   tools/check.sh headless       the engine's window-less run (HU17): the eight pinned worlds (the four of HU17, S18's AnimationDemo, S16's CameraFollowDemo and S19's two level changes) and the corpus's seven (K9 to K12) through SupersonicHeadless and
#                                 sim_trace_headless with both corrupted-checkpoint controls, two processes beside one plugin writing nothing there, the exit-code
#                                 table read off real processes (the mains included), and the link check (no Vulkan loader, ALSA or window in the headless
#                                 programs, four sub-checks, each with a control that must fail on SupersonicEngine). Needs NO display, except one control of the two-process
#                                 leg (the windowed engine's own copy of the plugin is seen), which is NOT CHECKED without one and a FAILURE under SUPERSONIC_REQUIRE_DISPLAY=1
#   tools/check.sh corpus         tests/trace/corpus.txt (HU17, K1 to K22) run by the windowed trace host and by the headless one on ONE tree: every trace column
#                                 equal except vp and asp (compared and reported apart), the windowed-only anchors refused by the headless host as designed, and
#                                 every recording replayed across the two modes in both directions with a corrupted checkpoint that must fail at its tick. The
#                                 windowed half needs a display (NOT CHECKED without one, a FAILURE under SUPERSONIC_REQUIRE_DISPLAY=1); the headless half does not
#   tools/check.sh frames         render a scene twice: the same picture, and a later frame differs; the two startup paths no corpus line runs (a scene named only by
#                                 game.manifest, a scene that does not load: tools/verify-startup-paths.sh, held to what the unmodified app printed, with controls); a
#                                 start that cannot succeed exits 1 with its error, and so does
#                                 `--headless` handed straight to a SupersonicApp (refused with its sentence, no hang: verify-failed-start.sh --forward-host);
#                                 `--no-audio` read by the app (S10: its log line says the engine has no device, and the same run without it does not: tools/verify-no-audio.sh)
#                                 and the UI font table through the real app (S13: tools/verify-ui-fonts.sh: loaded, built into a real atlas, drawn, a game that lost its fonts stopped),
#                                 and the decode cache's windowed path (X4: tools/verify-prefetch-host.sh: a level prepared in the window and a level not prepared, the cache's
#                                 line, and the same last frame, with controls)
#                                 and the custom cursor through the real app (HS21, Linux: tools/verify-cursor-host.sh: what the X server shows and what the picture holds, hardware
#                                 and drawn, confined and hidden, with controls)
#                                 and the app's background loading of environments (S21 A2: tools/verify-background-environment.sh: a watched run keeps what it
#                                 baked and the next reads it from the cache, a reproducible one keeps nothing, with controls)
#                                 and the animation budget's picture (HS14: tools/verify-anim-budget.sh: shared, threaded and held poses draw what no budget draws, quantised ones do not)
#                                 and a picture from the editor is of the scene (tools/verify-capture-scene.sh: the half-way self-check rewrites no material in a run that takes one)
#   tools/check.sh package        the engine's own project packaged by `SupersonicEngine --package` in a scratch copy (S33, tools/verify-package.sh): refusals that write
#                                 nothing, one JSON line whose file count is the manifest's, licenses/ there, two packages byte for byte equal, the packaged game run
#                                 from an empty folder (NOT CHECKED without a display, a FAILURE under SUPERSONIC_REQUIRE_DISPLAY=1), with controls that must fail
#   tools/check.sh device         the suites that need a Vulkan device (ctest -L device), and again with the capture labels asked for
#   tools/check.sh validation     the same suites and a rendered scene with the validation layers ON and
#                                 PROVEN loaded (and synchronization validation proven on), both captures at once, the physics debug view
#                                 (--debug-draw all on MainScene, a control that its picture differs from the run without
#                                 the flag, and the 30 Hz zero-tick scene), the present mode (a mid-run switch, S9: exactly one
#                                 more swapchain rebuild than the run without it, every capture it owes still written, plain and
#                                 with synchronization validation), the frame limiter's span and the pointer (--cursor-mode hidden
#                                 and confined on a windowed packaged game: requested, in force, never written behind the engine's back), and controls that must fail
#   tools/check.sh fixtures       the fixture scenes (tests/fixtures/) rendered twice each, in the validation tree
#                                 with the layers PROVEN loaded, against this device's recorded md5s
#                                 (tools/fixtures.py): no baseline for the device is NOT CHECKED, never a pass
#   tools/check.sh speed          the four speed scenes (tests/SpeedScenes.hpp) run as a packaged game and their [Counts] and
#                                 [Sim] blocks held EXACTLY to tools/speed/counts.json; milliseconds are warned about, never
#                                 failed (tools/speed.py). One extra build tree of its own, with the benchmarks on
#   tools/check.sh bench          tools/bench/physics_bench's four checksums (stacks, queries, chains, triggers: a bitwise hash of what the solver left) equal to the
#                                 recorded ones, tools/bench/audio_bench's one (the mixer's default mix, HK17) too (tools/verify-bench-checksums.sh, with controls
#                                 that must fail), and skin_bench's (HK1: a repeat equal, a moved keyframe different, the palettes' recorded value;
#                                 tools/verify-skin-bench.sh); needs no display. Timings are never read. One build tree (the speed step's, with the benchmarks on)
#   tools/check.sh net            the network layer through REAL PROCESSES over real UDP on 127.0.0.1 (S26, round 3: tools/verify-net-udp.sh over tests/net_peer_host.cpp): two processes
#                                 of RunHeadless with a socket, a wall clock, the handshake and a lockstep session run MainScene and print the hash of every tick, which must be the same AND the
#                                 pinned oracle's (the plain pair); again with a lossy LinkSimulator over each socket, shown to have been in the path and to have damaged datagrams; three players;
#                                 and the negative control (one input flipped in one process, the first difference required at that tick), with the judge's own controls first and a handshake
#                                 that cannot succeed ending in an error. Needs no display and no GPU; NOT CHECKED (77) where no UDP socket can be opened or carry a datagram (any pair, not only the
#                                 first), and a FAILURE under SUPERSONIC_REQUIRE_NET=1. Uses the Release tree of `build`
#   tools/check.sh terrain        S25's two large terrain scenes (tests/fixtures/heightmap/terrain_1025.scene and terrain_2049.scene, which no suite reads): their maps made by
#                                 tools/make_heightmap.py into heightmap_out/, each scene run by SupersonicHeadless for 240 frames, the maps' content hashes and the runs' state
#                                 hashes equal to the recorded ones (tools/verify-terrain-scenes.sh, with a control that runs a scene over another map and must fail). Needs
#                                 python3 (NOT CHECKED without one) and no display. About two minutes with the tree built, most of it the 2049 map
#   tools/check.sh mingw          x86_64-w64-mingw32-g++ -fsyntax-only over every .cpp with a _WIN32 branch and every header with one (tools/verify-mingw-syntax.sh, with
#                                 controls that must fail): NOT MSVC, no link, nothing run, so it finds what a compiler finds and no more. Configures the Release tree and builds
#                                 nothing. NOT CHECKED without MinGW (SUPERSONIC_REQUIRE_MINGW=1 makes that a failure). Not in the default set
#   tools/check.sh all            everything above
#
# frames and device need a Vulkan device and somewhere to open a window, which a Linux
# box with no screen still has: Mesa's lavapipe (mesa-vulkan-drivers) and xvfb-run.
# With neither, each says NOT CHECKED (it is not a pass, and it used to say "skipping") and
# returns 0, and neither is in the default set (a software device is slow). SUPERSONIC_REQUIRE_DISPLAY=1
# makes that a failure of the step, as SUPERSONIC_REQUIRE_DEVICE does for a missing device: HU17's gates
# run with it set, so a gate that could not run cannot read as one that passed. The same holds for
# replay, frames, device, fixtures and speed. tools/git-hooks/pre-push runs docs and
# shaders before every push once tools/install-hooks.sh has been run.
#
# validation is the one step whose whole job is a claim ("the layers were on and found
# nothing"), so it never skips: with nowhere to open a window it says `validation: NOT
# CHECKED` and fails, and with the layer not installed the suites fail saying `Validation
# was NOT checked`. The other steps build a Release tree whose
# validation is AUTO, which is Debug only, so "validation clean" said by frames or device
# is vacuous: nothing was looking. See check_validation below for what it runs and why.
#
# fixtures is tools/fixtures.py check over the validation tree: the eighteen scenes of tests/fixtures/ that exercise what
# AllPasses and MainScene do not (an environment, a probe, a spot, a lone non-casting sun, a cut-out, a skinned caster, two
# Light2D scenes, the DisplayEncoded sprite shape the live games render) plus those two, each rendered TWICE (the pictures
# must be byte for byte equal, with equal [Counts]) and then compared with the md5 recorded for this GPU. The engine runs as a
# packaged game (the tool copies it beside a game.manifest), so a picture is the scene at the window's size and does not depend
# on the editor's layout or imgui.ini. A baseline is keyed by
# the selected GPU's name and the Vulkan version and driver number it reports, so a different Mesa or another machine finds none
# and the step says `fixtures: NOT CHECKED` and exits 0 (a skip, printed, never a pass: record one with `python3
# tools/fixtures.py record --require-validation`). It runs in the validation tree and requires the engine's clean-exit-with-
# validation line from every launch, because `validation clean` from a tree whose layers are off means nothing was looking. Its
# own controls (tools/fixtures.py selftest: a difference of one byte is found, a flipped feature changes each picture, a missing
# or altered baseline and a log without the line fail, a diff of two different engines differs and of one engine does not,
# a skewed imgui.ini does not move a picture) run first. Not in the default set: it launches the engine about eighty
# times. Measured on the cloud box (lavapipe under Xvfb, JOBS=2, layers on, the trees already built): 4 minutes 28 seconds for the
# selftest and the check together on a shared box (load average 5.7), MainScene's 120 frames at 1280x720 the slowest picture
# (about 31 seconds a run, rendered four times in the step; the eighteen fixtures at 640x360 are 1 to 5 seconds a run).
#
# speed is tools/speed.py over a tree of its own (Release, -DSUPERSONIC_BUILD_BENCHMARKS=ON, the suites and the script plugin
# OFF): the Release tree builds no benchmark, and speed_bench is what writes the scenes the engine is run against. Its controls
# run first (tools/speed.py selftest: the parser holds the text a run prints, an absent row reads as zero only after its sentinel,
# every row of a counts file moved by one fails the check, a time that doubled only warns, and the real engine on the smallest
# scene passes against its own recording and fails against one with two numbers moved). Layers are not claimed there: the tree is
# AUTO, which is Debug only; the validated runs with GPU timers and capture labels on are in the validation step. Not in the
# default set: it launches the engine five times for about a minute each on lavapipe, plus the selftest's three. Set
# SUPERSONIC_MACHINE (radeon-780m, rtx-3060-laptop, cloud-lavapipe) to have the milliseconds compared with that machine's baseline.
#
# replay is tools/verify-replay.sh over the Release build: the record / replay /
# corrupt-a-checkpoint round trip that used to exist only as PowerShell. It needs
# a Vulkan device and somewhere to open a window, which a Linux box with no screen
# still has: Mesa's lavapipe (mesa-vulkan-drivers) and xvfb-run. With no display
# and no xvfb-run the step says NOT CHECKED and returns 0 (a skip is printed, because
# a check that silently did not run reads like one that passed), and with
# SUPERSONIC_REQUIRE_DISPLAY=1 it FAILS instead, as the header above says. Not in the default set: it is
# the slowest step by far on a software device. Run it before pushing anything
# that touches the tick loop, the state hash or the recording format (AGENTS.md). It also runs X4's additive world through tests/additive_replay_host.cpp (PIN_ADDITIVE), with its control.
#
# headless (HU17, C7) is the claim that the window-less run reproduces the pins and is what it says it is, and it needs no display, no Vulkan device and no
# window: that is the point of it, and the one claim of the card's that survives a box where `replay` says NOT CHECKED. It builds SupersonicHeadless, the
# headless trace host (tests/sim_trace_headless.cpp), headless_probe_host, test_simdriver, SupersonicEngine and the sample plugin in the Release tree, then runs
# (1) tools/verify-replay.sh --headless over MainScene, TimeStutter, RandomWalk, SignalDemo, AnimationDemo, CameraFollowDemo and S19's LevelSwitchReplace and LevelSwitchSwitch with the pins of `replay`, plain and as a packaged game, over X4's additive world through additive_replay_host, and over K9 to
# K12 through sim_trace_headless with theirs, each with the last-checkpoint and the mid-run controls the script carries; (2) tools/verify-headless-two-process.sh
# (two runs started together beside one plugin: both exit 0 with one hash and no *.loaded* file appears at any poll, with its controls); (3)
# tools/verify-headless-exit-table.sh (the status and the stderr line of every row of the exit-code table, SupersonicEngine --headless's included, read off real
# processes, with a selftest that wrong wrappers fail it); (4) tools/verify-headless-link.sh (Linux only, NOT CHECKED elsewhere: the link check). Not in the
# default set; it is in `all`. No ImGui symbol, core or backend, may be in a headless program (the time-travel panel lives in src/editor/TimeTravelPanel.cpp for that reason).
#
# corpus (HU17, C7) is the comparison of the engine's two ways of running a world. tests/trace/corpus.txt is run by tests/sim_trace_host.cpp (the real SupersonicApp
# as a packaged game, under xvfb) and by tests/sim_trace_headless.cpp (the same observer on a SimulationHost), both from the Release tree of `replay` and `headless`,
# by tools/verify-sim-corpus.sh `modes`: every line's trace must be equal column for column except `vp` and `asp` (compared and reported apart), every
# recording's checkpoint lines equal, the exit statuses and the replay's own verdict lines equal, K17, K19a to c and K20 refused by the headless host as designed
# (exit 2, with the sentence, no tick run), and each recording replayed by the OTHER mode at the same --frames, both directions, with its last checkpoint corrupted
# and required to fail at that tick. `selftest-modes` (no display) runs first: each of the 18 columns of a T and an F row is shown to fail the comparison by name when it
# alone differs. Linux holds vp and asp equal too (the window is the size asked for: measured equal on every F row of every line), and a difference there is a failure
# (SUPERSONIC_CORPUS_VIEW=report reports it without failing; elsewhere a real display's scaling can make the framebuffer larger than the window and that is the default). Set
# SUPERSONIC_CORPUS_BASE=<a set kept by `tools/verify-sim-corpus.sh record`> to compare with the OLD binary's traces too, which HU17's own commits do and which is not a
# permanent gate (the first card that changes the tick on purpose makes it stale; that card deletes the base, not this gate). It compares the windowed set on EVERY file,
# stdout and stderr included, so it is for the machine the base was made on; another machine uses `tools/verify-sim-corpus.sh compare --files trace,recording.replay,exit`.
# A line whose two traces are both EMPTY is a failure of `modes`, not "identical": nothing was compared. The headless half runs without a display,
# the windowed half is NOT CHECKED without one: no DISPLAY and no xvfb-run says so (exit 0), and SUPERSONIC_REQUIRE_DISPLAY=1 makes it a failure like every other step.
#
# Build trees go under $CHECK_BUILD_ROOT (default build-check/, already ignored).
# JOBS bounds parallelism; the default is the core count, which CI deliberately
# does not use because forty translation units each pulling in vulkan.hpp is what
# the OOM killer took a runner for. Set JOBS=2 on a small machine.

set -euo pipefail

# Where this file is, taken BEFORE the cd below: usage() reads its own header, and by
# then a relative $0 (`../tools/check.sh --help` from a subdirectory) points nowhere.
SELF="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/$(basename "${BASH_SOURCE[0]}")"

cd "$(dirname "${BASH_SOURCE[0]}")/.."

# Temporary directories to remove when the script exits, however it exits. A
# `trap ... RETURN` in a function does not fire when `set -e` aborts the script, so a
# failing glslc left its directory behind.
TEMP_DIRS=()

BUILD_ROOT="${CHECK_BUILD_ROOT:-build-check}"
JOBS="${JOBS:-$( (nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 2) )}"

# Ninja when there is one, as CI's contributors use. Otherwise CMake's default.
GENERATOR_ARGS=()
if command -v ninja >/dev/null 2>&1; then
    GENERATOR_ARGS=(-G Ninja)
fi
# Expanded as ${GENERATOR_ARGS[@]+"${GENERATOR_ARGS[@]}"} below, never bare: with no
# ninja the array is empty, and an empty array under `set -u` is an unbound variable
# in bash before 4.4 - which includes the 3.2 macOS ships as /bin/bash.

# GitHub turns "::error file=...::message" into an annotation on the file. Anywhere
# else it is just noise, so print something a person can read instead.
fail_msg() {
    local file="$1" message="$2"
    if [ -n "${GITHUB_ACTIONS:-}" ]; then
        echo "::error file=${file}::${message}"
    else
        echo "ERROR (${file}): ${message}" >&2
    fi
}

step() { printf '\n==== %s ====\n' "$1"; }

# The pinned checkpoints of the scenes every replay gate runs, written ONCE: `replay` (the windowed engine) and `headless` (SupersonicHeadless) check the
# same values, and a pin that is re-pinned in one place and not the other would be a gate that disagrees with itself. A value that moved on purpose is
# re-pinned HERE, in the commit that carries its UPGRADING entry with the old and the new; never to get green.
PIN_MAINSCENE=0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0
PIN_TIMESTUTTER=0:6b1ecbde79b924fa,60:2b227727a80e7ed2,105:ca98dbe68e95102f
PIN_RANDOMWALK=0:f465c7a6937e3500,60:90f318ef7d4b0dbe,120:9aeeb8985b0e3984,180:aaa6b04ec8e48823
PIN_SIGNALDEMO=0:6cc46ebd12855acd,60:5ea63bf26c504a49,120:bfefa06d65932525,180:92bb440d1eb04573
# S18 (script ABI 14.12): AnimationDemo, a conductor that starts tweens and reads a flipbook's events by query. Recorded at the commit that added the scene and the script, by the
# headless host and the windowed engine, plain and packaged, which agree: ADDING a pin is not re-pinning one.
PIN_ANIMATIONDEMO=0:3740b5914b8c3b26,60:7d5a48786bb87b20,120:6b512592ded1e53d,180:ae041befe60bf23f
# S16's scene, ADDED beside the four above (adding a pin is not re-pinning one): a runner paced to and fro under a damped follow camera with a dead zone, a facing look-ahead,
# bounds and a zoom, whose sample script shakes, re-zooms and cuts through the camera block (14.14). Recorded by SupersonicHeadless at S16 (GCC 13.3, Linux x64), plain and packaged.
PIN_CAMERAFOLLOWDEMO=0:b086263be8971b01,60:a7b1991c1bbadc19,120:6f790cded9ba06e6,180:5ec126fd8a1d1939
# S19's two level changes, ADDED beside the six above (adding a pin is not re-pinning one): LevelSwitchReplace and LevelSwitchSwitch are one level (a floor, a player that bobs, a
# conductor) whose sample script (LevelSwitchScript, script ABI 14.16) counts its visit, writes the level's name and adds to the score in the GLOBALS, and at its tick 45 asks for
# LevelSwitchNext as a Replace (the whole world goes) or as a Switch (the player, tagged PersistOnLoad, stays), so the recording holds a `load` line at tick 46 and the second level's
# script READS what the first wrote across the load. Recorded by SupersonicHeadless at S19 step 5 (GCC 13.3, Linux x64), and reproduced by it plain and packaged and by the windowed
# engine, plain and packaged.
PIN_LEVELSWITCH_REPLACE=0:778181e9889a5038,60:2ba59b0c53c171dd,120:8c21c6666af3c9ab,180:1404df547295f773
PIN_LEVELSWITCH_SWITCH=0:3ad44278a1ca074e,60:b0f8d495dddec4eb,120:adcf7618ebd2a6e1,180:6c61ab72550d04e9
# X4's additive scenes, ADDED beside the eight above (adding a pin is not re-pinning one): tests/smoke/additive_base.scene (a floor, three crates) run by tests/additive_replay_host.cpp, whose layer loads
# tests/smoke/additive_room.scene beside it at tick 10, again as a second scene at tick 50, unloads the first at tick 90 and loads it once more at tick 100, so every checkpoint after the first holds
# the members of two additive scenes. Recorded and reproduced through the host, windowed (plain) and headless (plain and packaged), on GCC 13.3, Linux x64.
PIN_ADDITIVE=0:083d70bf3c8e7d6e,60:77119c59a2559296,120:c9a01297673f4c7f,180:1ffafe5933c604d4

# The pinned world that holds additive scenes (X4): the host above, and THE CONTROL that the pin holds what the loads and unloads did, which is the same program with its layer switched off
# (SUPERSONIC_ADDITIVE_OFF=1) and must be refused for not being the pinned checkpoints, not for anything else. Extra arguments (--headless, --packaged) go to verify-replay.sh.
verify_additive_pin() {   # <program> [verify-replay.sh flags...]
    local host="$1"; shift
    local common=("$@" --exe "$host" --scene tests/smoke/additive_base.scene --window 320x180 --expect-checkpoints "$PIN_ADDITIVE")
    bash tools/verify-replay.sh "${common[@]}"
    local log code=0
    log="$(mktemp)"
    bash tools/verify-replay.sh "${common[@]}" --env SUPERSONIC_ADDITIVE_OFF=1 >"$log" 2>&1 || code=$?
    if [ "$code" -eq 0 ] || ! grep -qF "The recorded checkpoints are not the pinned ones." "$log"; then
        cat "$log"
        echo "additive pin: CONTROL BROKEN (exit $code): the run with no additive load or unload did not fail for its checkpoints, so the pin does not hold them." >&2
        rm -f "$log"
        return 1
    fi
    echo "     control: with the additive layer off the checkpoints are not the pinned ones, as they must not be."
    rm -f "$log"
}

# The seven pinned worlds of HU17's corpus (K9 to K12 of tests/trace/corpus.txt) through ONE program: the windowed trace host or the headless one. The parented
# collider under a moving parent, the interpolated worlds and the final hash of the drawn pose: what no pinned scene above reaches (see check_replay). Every
# call is a verify-replay.sh run as a packaged game with both corrupted-checkpoint controls, at 320x180 (the hash does not read the window, and a MainScene run at the
# default 1280x720 costs about fifteen seconds of lavapipe each). Extra arguments (--headless) go to verify-replay.sh.
verify_corpus_pins() {   # <program> [verify-replay.sh flags...]
    local host="$1"; shift
    local common=(--packaged "$@" --exe "$host" --frames 120 --window 320x180)
    bash tools/verify-replay.sh "${common[@]}" --scene tests/smoke/driver_parented.scene \
        --expect-checkpoints 0:d0fd46f96f7a3a71,60:767c2846df990bac,120:accb177e80e41b8c
    bash tools/verify-replay.sh "${common[@]}" --scene tests/smoke/driver_parented.scene --step 0.04 \
        --expect-checkpoints 0:d0fd46f96f7a3a71,60:dfc65f02ab21ca51,120:5848a79523936935,180:325d724db7d41158,240:02f71bf4caa743c6,287:cb469cd142cff4f1
    bash tools/verify-replay.sh "${common[@]}" --scene assets/scenes/MainScene.scene --step 0.04 --env 'SUPERSONIC_TRACE_EXTRAS=interp:*' \
        --expect-checkpoints 0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0,240:a325a94796efdb26,287:5ad917664ecb9e2a
    bash tools/verify-replay.sh "${common[@]}" --scene assets/scenes/MainScene.scene --env 'SUPERSONIC_TRACE_EXTRAS=interp:*' \
        --expect-checkpoints 0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:dc4a67859e950593
    bash tools/verify-replay.sh "${common[@]}" --scene assets/scenes/RandomWalk.scene --step 0.04 --env 'SUPERSONIC_TRACE_EXTRAS=interp:*' \
        --expect-checkpoints 0:f465c7a6937e3500,60:90f318ef7d4b0dbe,120:9aeeb8985b0e3984,180:aaa6b04ec8e48823,240:5eefd0a74b3f0b9e,287:f15c249421da6486
    bash tools/verify-replay.sh "${common[@]}" --scene assets/scenes/RandomWalk.scene --env 'SUPERSONIC_TRACE_EXTRAS=interp:*' \
        --expect-checkpoints 0:f465c7a6937e3500,60:90f318ef7d4b0dbe,120:5cc1cf55bf80b724
    bash tools/verify-replay.sh "${common[@]}" --scene tests/smoke/driver_parented.scene --step 0.04 --env 'SUPERSONIC_TRACE_EXTRAS=interp:parent' \
        --expect-checkpoints 0:d0fd46f96f7a3a71,60:3c6b860216f3ef26,120:b9cedab23f084d6e,180:7df787c3bb95fd89,240:0eafd067e0518dcf,287:6bebd6f7cb43fb22
}

# tools/shaders.sh, run by the bash that is running this script: on the owner's PC the `bash` on PATH can be the WSL
# launcher, which is not the Git Bash this was started from ($BASH is).
shaders_sh() { "${BASH:-bash}" tools/shaders.sh "$@"; }

# ---------------------------------------------------------------------------
# docs
# ---------------------------------------------------------------------------

# One place that knows what a number word is worth, used for both halves of a
# compound, so "sixty-one" needs no entry of its own.
number_word() {
    case "$1" in
        one) echo 1 ;; two) echo 2 ;; three) echo 3 ;; four) echo 4 ;;
        five) echo 5 ;; six) echo 6 ;; seven) echo 7 ;; eight) echo 8 ;;
        nine) echo 9 ;; ten) echo 10 ;; eleven) echo 11 ;;
        twelve) echo 12 ;; thirteen) echo 13 ;; fourteen) echo 14 ;;
        fifteen) echo 15 ;; sixteen) echo 16 ;; seventeen) echo 17 ;;
        eighteen) echo 18 ;; nineteen) echo 19 ;; twenty) echo 20 ;;
        thirty) echo 30 ;; forty) echo 40 ;; fifty) echo 50 ;;
        sixty) echo 60 ;; seventy) echo 70 ;; eighty) echo 80 ;;
        ninety) echo 90 ;;
        *) echo "" ;;
    esac
}

check_docs() {
    step "docs: documented counts match the build"
    local fail=0

    # Anchored to a call with an argument: a bare count would also match the line
    # that DEFINES add_engine_test, which is how a check like this reports one more
    # suite than exists and is quietly disbelieved. Digits are allowed in the name
    # because test_light2d would otherwise be missed.
    #
    # ONE REGISTRAR since the games left for their own repositories. Missing a
    # second registrar was worse than not checking - it once counted 48 while ctest
    # ran 61 - so a new wrapper has to be counted here the day it is added.
    local actual
    # CRs are taken out first: a checkout with core.autocrlf=true (the owner's Windows machines) holds this file as CRLF, where the
    # end anchor matched no line, the count was 0 and the step stopped with no message.
    actual=$(tr -d '\r' < tests/CMakeLists.txt | grep -cE '^add_engine_test\([a-z0-9_]+\)$' || true)
    echo "tests/CMakeLists.txt registers ${actual} suites."
    test "${actual}" -gt 0

    local tens units teens f claimed phrase word n
    tens='(twenty|thirty|forty|fifty|sixty|seventy|eighty|ninety)'
    units='(one|two|three|four|five|six|seven|eight|nine)'
    teens='(eleven|twelve|thirteen|fourteen|fifteen|sixteen|seventeen|eighteen|nineteen|ten)'

    for f in README.md AGENTS.md CONTRIBUTING.md ARCHITECTURE.md; do
        test -f "$f" || continue
        # Any "<number> suites" phrasing, digits or the words this project uses.
        # The tens and the unit are ONE group with an optional suffix rather than
        # every compound spelled out: the enumerated version stopped at forty-nine
        # and would have silently stopped gating the day the count passed fifty.
        claimed=$(grep -oiE "(${tens}(-${units})?|${teens}|${units}|[0-9]+)( green)? suites\b" "$f" || true)
        while IFS= read -r phrase; do
            test -n "$phrase" || continue
            word=$(echo "$phrase" | sed -E 's/( green)? suites$//' | tr 'A-Z' 'a-z')

            case "$word" in
                [0-9]*) n="$word" ;;
                *-*)    n=$(( $(number_word "${word%%-*}") + $(number_word "${word#*-}") )) ;;
                *)      n=$(number_word "$word") ;;
            esac

            # A word this check cannot price is a check that is not checking. Say
            # so rather than comparing an empty string and passing.
            if [ -z "$n" ]; then
                fail_msg "$f" "claims \"$phrase\", and this check cannot read that number"
                fail=1
                continue
            fi
            if [ "$n" != "${actual}" ]; then
                fail_msg "$f" "claims \"$phrase\"; the build registers ${actual}"
                fail=1
            fi
        done <<< "$claimed"
    done

    # The README badge is URL-encoded, so the prose check above cannot see it - and
    # the badge is the first number anyone reads. sed/cut, not a second grep -oE
    # '[0-9]+': the URL-encoded space in "tests-24%20suites" is itself a number.
    local badge
    badge=$(grep -oE 'tests-[0-9]+%20suites' README.md | cut -d- -f2 | cut -d'%' -f1 || true)
    if [ -n "$badge" ] && [ "$badge" != "${actual}" ]; then
        fail_msg README.md "the tests badge claims ${badge} suites; the build registers ${actual}"
        fail=1
    fi

    # The Testing table is the list AGENTS.md sends a reader to. Seven suites went
    # unlisted in it while the count above stayed right, so check the rows too.
    local registered suite
    registered=$(tr -d '\r' < tests/CMakeLists.txt | grep -oE '^add_engine_test\([a-z0-9_]+\)$' \
                 | sed -E 's/add_engine_test\((.*)\)/\1/')
    for suite in $registered; do
        if ! grep -q "^| \`${suite}\` |" README.md; then
            fail_msg README.md "${suite} is registered in tests/CMakeLists.txt but has no row in the Testing table"
            fail=1
        fi
    done

    # A suite file nothing builds is a suite that never runs, and reads like one
    # that passes.
    for f in tests/test_*.cpp; do
        suite=$(basename "$f" .cpp)
        # A here-string, not `echo | grep -q`: grep -q leaves at its first match, the
        # echo behind it can then take a SIGPIPE, and under pipefail that reports
        # "not registered" for a suite that is. It did, at random, for whichever suites
        # sat early in the list - two of five runs on unchanged files.
        if ! grep -qx "$suite" <<< "$registered"; then
            fail_msg "$f" "is not registered with add_engine_test, so nothing builds or runs it"
            fail=1
        fi
    done

    # A path a doc names in backticks is a promise that it exists. `platform/SafeArea.hpp`
    # sat in ARCHITECTURE.md after the file moved to src/platform/, and nothing noticed:
    # the counts above are gated and the references were not. Only a path under a
    # top-level directory of this repository is checked, written in full and without a
    # glob (`tests/test_*.cpp` names no file and is not matched), so a bare file name or
    # an example is never flagged.
    #
    # The allowlist is the paths the docs name ON PURPOSE that live in a game's own
    # repository. A heuristic cannot tell those from rot (the note saying where a file
    # went can be on the next line), so each is listed, with where it is.
    local external ref
    external=$(cat <<'EXTERNAL'
.github/workflows/apple.yml
tools/build_android.sh
docs/planning/2026-09-10-magic-portals-spike.md
assets/fonts
assets/fonts/fonts.json
EXTERNAL
)
    # apple.yml and build_android.sh: the Penumbra repository. The spike note: the
    # Magic-Portals-Remake repository, as ARCHITECTURE.md says beside it. assets/fonts
    # and assets/fonts/fonts.json (S13): where a GAME's project keeps the UI font table
    # the runtime finds by convention; the engine's own tree has none (its editor fonts
    # are compiled in, and the test fixtures are under tests/fixtures/ui).
    for f in README.md ARCHITECTURE.md AGENTS.md CONTRIBUTING.md; do
        test -f "$f" || continue
        while IFS= read -r ref; do
            test -n "$ref" || continue
            if [ ! -e "$ref" ] && ! grep -qxF "$ref" <<< "$external"; then
                fail_msg "$f" "names \`${ref}\`, which does not exist (moved? add it to the allowlist in check_docs only if it lives in another repository on purpose)"
                fail=1
            fi
        done < <(grep -oE '`(src|tests|tools|assets|docs|plugins|cmake|third_party|platform|\.github)/[A-Za-z0-9_./+-]*[A-Za-z0-9_]`' "$f" | tr -d '`' | sort -u)
    done

    # The shader compiler's pin (assets/shaders/compiler.pin) is the SDK version CI installs, in every place it installs
    # it (six today), and a populated lock (assets/shaders/shaders.lock) has one row per job. Nothing held the first
    # to the second: editing one of ci.yml's versions passed this step. The check is tools/ShaderTool.cmake's
    # `consistency` and it needs cmake, which anyone who builds the engine has; where it is not on PATH it says so rather
    # than let a step that did not run read like one that passed.
    local pin_checked=0
    if command -v "${CMAKE:-cmake}" >/dev/null 2>&1; then
        pin_checked=1
        if ! shaders_sh consistency; then
            fail_msg assets/shaders/compiler.pin "the shader pin, .github/workflows/ci.yml's SDK version and assets/shaders/shaders.lock disagree (the lines above say how)"
            fail=1
        fi
    else
        echo "cmake not found: the shader pin against ci.yml and the lock's rows was NOT checked."
    fi

    # The golden tables the random-number suites pin are GENERATED, by a transcription in another language
    # (tools/random_ref.py), and a table pasted by hand is a table that can drift from it. Nothing in a block may
    # have been edited by hand: the generator checks each one against what it prints now, and fails on a
    # difference, so a changed row is a decision made in the generator and not a number typed into a test. The
    # generator also asserts the public SplitMix64 and FNV-1a vectors before it prints anything.
    # `python3` is what Linux and macOS call it; Git Bash on Windows has `python`, which is checked to be a 3 before
    # it is trusted (the Microsoft Store stub answers `python` too, and exits non-zero without running anything).
    local py="" golden_checked=0 draws_checked=0
    for candidate in python3 python; do
        if command -v "$candidate" >/dev/null 2>&1 && "$candidate" -c 'import sys; sys.exit(0 if sys.version_info[0] >= 3 else 1)' >/dev/null 2>&1; then
            py="$candidate"
            break
        fi
    done
    if [ -n "$py" ]; then
        if ! "$py" -I tools/random_ref.py --check tests/test_random.cpp tests/test_particles.cpp; then
            fail_msg tests/test_random.cpp "a golden block differs from tools/random_ref.py, or a file lost one (regenerate with: python3 tools/random_ref.py --write tests/test_random.cpp tests/test_particles.cpp)"
            fail=1
        fi
        # The easing curves' table is the same arrangement (S18): tools/easing_ref.py transcribes src/core/Easing.cpp and the three DetMath functions
        # it calls in Python, and the table in tests/test_tween.cpp is what it prints, never what the C++ printed.
        if ! "$py" -I tools/easing_ref.py --check tests/test_tween.cpp; then
            fail_msg tests/test_tween.cpp "a golden block differs from tools/easing_ref.py, or the file lost one (regenerate with: python3 tools/easing_ref.py --write tests/test_tween.cpp)"
            fail=1
        fi
        # And the sound cue's (S27): tools/cue_ref.py transcribes the presentation stream and SoundCue::Resolve, the table in tests/test_feedback.cpp is what it prints.
        if ! "$py" -I tools/cue_ref.py --check tests/test_feedback.cpp; then
            fail_msg tests/test_feedback.cpp "a golden block differs from tools/cue_ref.py, or the file lost one (regenerate with: python3 tools/cue_ref.py --write tests/test_feedback.cpp)"
            fail=1
        fi
        # And the procedural terrain's heights (S25 step 1): tools/terrain_ref.py transcribes TerrainGenerator::SampleHeight and the three DetMath
        # operations it calls, and the table in tests/test_heightfield.cpp is what it prints, with the rows where glibc's sine or cosine differs.
        if ! "$py" -I tools/terrain_ref.py --check tests/test_heightfield.cpp tests/test_heightmap.cpp; then
            fail_msg tests/test_heightfield.cpp "a golden block differs from tools/terrain_ref.py, or a file lost one (regenerate with: python3 tools/terrain_ref.py --write tests/test_heightfield.cpp tests/test_heightmap.cpp)"
            fail=1
        fi
        # The heightmap tool's own controls (S25): the committed fixtures are what it writes now, the formats of one map agree and its refusals fire.
        if ! "$py" -I tools/make_heightmap.py selftest > /dev/null; then
            fail_msg tools/make_heightmap.py "its selftest failed (run: python3 tools/make_heightmap.py selftest), or the committed fixtures differ from what it writes (python3 tools/make_heightmap.py fixtures --write)"
            fail=1
        fi
        # And the first-person aim's (HP10): tools/aim_ref.py transcribes core/PlayerAim.cpp, the tables in tests/test_playeraim.cpp are what it prints.
        if ! "$py" -I tools/aim_ref.py --check tests/test_playeraim.cpp; then
            fail_msg tests/test_playeraim.cpp "a golden block differs from tools/aim_ref.py, or the file lost one (regenerate with: python3 tools/aim_ref.py --write tests/test_playeraim.cpp)"
            fail=1
        fi
        # And the splines' and path followers' (HU8): tools/spline_ref.py transcribes core/Spline.cpp and the follower's step, the tables in tests/test_spline.cpp are what it prints.
        if ! "$py" -I tools/spline_ref.py --check tests/test_spline.cpp; then
            fail_msg tests/test_spline.cpp "a golden block differs from tools/spline_ref.py, or the file lost one (regenerate with: python3 tools/spline_ref.py --write tests/test_spline.cpp)"
            fail=1
        fi
        golden_checked=1
        # Two random draws in one expression whose order C++ leaves to the compiler (tools/draw_order.py): GCC 13 and Clang 18 take them in different
        # orders, so a suite that passes under one builds another world under the other. Its own controls run first.
        if ! "$py" -I tools/draw_order.py selftest; then
            fail_msg tools/draw_order.py "a control of the draw-order check is broken (the lines above say which)"
            fail=1
        fi
        if ! "$py" -I tools/draw_order.py; then
            fail_msg tools/draw_order.py "two random draws share an expression whose order the compiler chooses (the lines above say where)"
            fail=1
        fi
        draws_checked=1
        # The character tables of the UI's text shaping (HU5): tools/gen_text_tables.py writes them from unicodedata 15.1.0, so only that version can check them and
        # any other says NOT CHECKED (77), which is neither a failure nor an agreement.
        local tables_code=0
        "$py" -I tools/gen_text_tables.py --check src/core/TextTables.inc tests/TextAssigned.inc || tables_code=$?
        if [ "$tables_code" -eq 77 ]; then
            golden_checked=0
        elif [ "$tables_code" -ne 0 ]; then
            fail_msg src/core/TextTables.inc "the character tables differ from tools/gen_text_tables.py (regenerate with: python3 tools/gen_text_tables.py --write src/core/TextTables.inc tests/TextAssigned.inc)"
            fail=1
        fi
    else
        echo "NOT CHECKED - no python3 (or python 3) on PATH: the golden tables were not compared with tools/random_ref.py, tools/easing_ref.py, tools/cue_ref.py, tools/terrain_ref.py, tools/aim_ref.py, tools/spline_ref.py or tools/make_heightmap.py, and tools/draw_order.py was not run."
    fi

    # The tick's twenty step names (ARCHITECTURE.md 8f) are the hook points other cards cite instead of a line of SupersonicApp.cpp, so the table that gives each its place
    # is held to the driver's source: one row a name, in the tick's order, each quoted statement on exactly one non-comment line of SimulationDriver::Simulate, in the rows'
    # order. Its own controls run with it (a table check that cannot fail is the failure this repository has shipped before). Plain bash, grep, sed and awk.
    if ! bash tools/verify-tick-steps.sh; then
        fail_msg ARCHITECTURE.md "the tick's step table (8f) and src/core/SimulationDriver.cpp disagree (the lines above say where)"
        fail=1
    fi
    if ! bash tools/verify-tick-steps.sh --selftest; then
        fail_msg tools/verify-tick-steps.sh "a control of the step-name check is broken (the lines above say which)"
        fail=1
    fi

    # The third-party notices (S33): licences/ is what a package ships, so each file there is held to the lines of the source licences/index.tsv names, and the
    # list in THIRD_PARTY_LICENSES.md to both. Its own controls run with it. Plain bash, awk, sed and grep.
    if ! bash tools/verify-notices.sh; then
        fail_msg licences/index.tsv "licences/ and THIRD_PARTY_LICENSES.md disagree with their sources (the lines above say where)"
        fail=1
    fi
    if ! bash tools/verify-notices.sh --selftest; then
        fail_msg tools/verify-notices.sh "a control of the notices check is broken (the lines above say which)"
        fail=1
    fi

    # <windows.h> makes min and max macros unless NOMINMAX comes first, and no compiler on Linux says so (MinGW's headers leave them alone). Its own controls run
    # with it. Plain bash, find and awk.
    if ! bash tools/verify-windows-includes.sh; then
        fail_msg tools/verify-windows-includes.sh "a file includes <windows.h> with no NOMINMAX before it (the lines above say which)"
        fail=1
    fi
    if ! bash tools/verify-windows-includes.sh --selftest; then
        fail_msg tools/verify-windows-includes.sh "a control of the Windows include check is broken (the lines above say which)"
        fail=1
    fi

    if [ "$fail" -eq 0 ]; then
        # Say only what ran: the last line must not claim a check agreed when the check for it did not run.
        local -a agreed=("documented counts" "the badge" "the table" "the registrations" "the named paths" "the tick's step names" "the third-party notices" "the Windows includes")
        local missing=""
        if [ "$pin_checked" -eq 1 ]; then agreed+=("the shader pin"); else missing="the shader pin was NOT checked: no cmake"; fi
        if [ "$golden_checked" -eq 1 ]; then agreed+=("the golden tables"); else missing="${missing:+$missing; }the golden tables were NOT CHECKED, see above"; fi
        if [ "$draws_checked" -eq 1 ]; then agreed+=("the draw order"); else missing="${missing:+$missing; }the draw order was NOT CHECKED, see above"; fi
        local list="" i
        for i in "${!agreed[@]}"; do
            if [ "$i" -eq 0 ]; then list="${agreed[$i]}"
            elif [ "$i" -eq $((${#agreed[@]} - 1)) ]; then list="${list} and ${agreed[$i]}"
            else list="${list}, ${agreed[$i]}"; fi
        done
        list="$(tr '[:lower:]' '[:upper:]' <<< "${list:0:1}")${list:1}"
        if [ -z "$missing" ]; then
            echo "${list} agree."
        else
            echo "${list} agree (${missing})."
        fi
    fi
    return "$fail"
}

# ---------------------------------------------------------------------------
# shaders
# ---------------------------------------------------------------------------

ANY_COMPILER=0

# The pinned glslc, or whatever glslc there is: PATH first, then $VULKAN_SDK/bin (or /Bin on Windows). Prints its path, or
# nothing. A Windows path from the environment goes through cygpath when there is one (Git Bash), and what is printed is a
# path the native cmake can use.
find_glslc() {
    local found="" dir name sdk
    if command -v glslc >/dev/null 2>&1; then
        found="$(command -v glslc)"
    elif [ -n "${VULKAN_SDK:-}" ]; then
        sdk="$VULKAN_SDK"
        if command -v cygpath >/dev/null 2>&1; then
            sdk="$(cygpath -u "$VULKAN_SDK")"
        fi
        for dir in "$sdk/bin" "$sdk/Bin"; do
            for name in glslc glslc.exe; do
                if [ -x "$dir/$name" ] && [ ! -d "$dir/$name" ]; then
                    found="$dir/$name"
                    break 2
                fi
            done
        done
    fi
    if [ -n "$found" ] && command -v cygpath >/dev/null 2>&1; then
        found="$(cygpath -m "$found")"
    fi
    printf '%s' "$found"
}

check_shaders() {
    step "shaders: the job table, the lock, and every blob against the pinned compiler"

    # The jobs come from cmake/ShaderJobs.cmake, the table the build itself compiles from (tools/shaders.sh jobs), so this
    # cannot fall behind the build the way compile_shaders.bat did. It used to read them out of CMakeLists.txt with a regex
    # that rejected a name with a digit in it and any .comp source, and CI kept a second copy of the regex.
    local table declared_sources declared_blobs on_disk_sources on_disk_blobs f
    # Every part of this step is the tool's (a cmake -P script), so without cmake nothing in it can run, and saying so is the
    # right diagnosis: a failing `jobs` below must not be read as "the table moved" when cmake was simply not there (the
    # docs step says the same for the pin).
    if ! command -v "${CMAKE:-cmake}" >/dev/null 2>&1; then
        echo "cmake not found: the shader table, the lock and the recompile were NOT checked (tools/shaders.sh runs tools/ShaderTool.cmake)."
        return 0
    fi
    if ! table="$(shaders_sh jobs 2>/dev/null)"; then
        echo "tools/shaders.sh jobs failed (has cmake/ShaderJobs.cmake moved?); its own message:"
        shaders_sh jobs >/dev/null || true
        return 1
    fi
    test -n "$table" \
        || { echo "no shader jobs found in cmake/ShaderJobs.cmake"; return 1; }

    declared_sources=$(cut -f1 <<< "$table" | sort -u)
    declared_blobs=$(cut -f2 <<< "$table" | sort)
    on_disk_sources=$(cd assets/shaders && for f in *.vert *.frag *.comp; do if [ -e "$f" ]; then echo "$f"; fi; done | sort)
    on_disk_blobs=$(cd assets/shaders && for f in *.spv; do if [ -e "$f" ]; then echo "$f"; fi; done | sort)
    if [ "$declared_sources" != "$on_disk_sources" ]; then
        echo "assets/shaders and cmake/ShaderJobs.cmake disagree about which shaders exist:"
        echo "  < only in the table   > only on disk"
        diff <(echo "$declared_sources") <(echo "$on_disk_sources") || true
        return 1
    fi
    if [ "$declared_blobs" != "$on_disk_blobs" ]; then
        echo "assets/shaders and cmake/ShaderJobs.cmake disagree about which blobs exist:"
        echo "  < only in the table   > only on disk"
        diff <(echo "$declared_blobs") <(echo "$on_disk_blobs") || true
        return 1
    fi
    echo "Every shader source is compiled by a job, and every job's blob is on disk and no other."

    # Compiler-free, so it runs everywhere: every blob against the lock (STALE, BLOB-DRIFT). Before the first sitting on the
    # owner's PC the lock is a placeholder and this says "no lock yet": a pass here is then only the table above.
    if ! shaders_sh status; then
        fail_msg assets/shaders/shaders.lock "a shader or a blob is not what the lock says (the lines above name it); tools/shaders.sh build on the owner's PC fixes a stale one, and a drifted blob is never excused"
        return 1
    fi

    # The recompile. glslc's output is not guaranteed bit-stable across shaderc releases and the committed blobs are
    # compared byte for byte, so only the PINNED compiler (assets/shaders/compiler.pin) proves anything: the tool refuses any
    # other with the words "not the pin", unless --any-compiler asked for a look.
    local glslc
    glslc="$(find_glslc)"
    if [ -z "$glslc" ]; then
        echo "glslc not found (install the Vulkan SDK; the pin is in assets/shaders/compiler.pin): the recompile was NOT run."
        # A lock with no rows compared nothing: say which of the two this was.
        if grep -qE "^[A-Za-z0-9_.-]+\.spv"$'\t' assets/shaders/shaders.lock 2>/dev/null; then
            echo "What ran: the table against the disk, and the lock against the blobs (above)."
        else
            echo "What ran: the table against the disk. The lock has no rows yet (status said 'no lock yet'), so no blob was compared with anything."
        fi
        return 0
    fi
    local extra=()
    if [ "$ANY_COMPILER" -eq 1 ]; then
        extra+=(--any-compiler)
    fi
    if ! shaders_sh verify --compiler "$glslc" ${extra[@]+"${extra[@]}"}; then
        fail_msg assets/shaders "the committed SPIR-V is not what the pinned compiler makes of the sources (the lines above say which; if the compiler is not the pin, install SDK $(sed -n 's/^sdk //p' assets/shaders/compiler.pin))"
        return 1
    fi
}

# ---------------------------------------------------------------------------
# builds
# ---------------------------------------------------------------------------

# configure_and_build <dir> <target-or-empty> <cmake args...>
configure_and_build() {
    local dir="$1" target="$2"
    shift 2
    cmake -S . -B "$dir" ${GENERATOR_ARGS[@]+"${GENERATOR_ARGS[@]}"} "$@"
    if [ -n "$target" ]; then
        cmake --build "$dir" --parallel "$JOBS" --target "$target"
    else
        cmake --build "$dir" --parallel "$JOBS"
    fi
}

check_build() {
    step "build: Release, then every suite"
    # SUPERSONIC_WERROR: "zero warnings" is a claim in the README, and this is where it is
    # held to. The sanitizer builds below do not set it - they are for different findings.
    configure_and_build "$BUILD_ROOT/release" "" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DSUPERSONIC_WERROR=ON
    ctest --test-dir "$BUILD_ROOT/release" --output-on-failure -j "$JOBS"
}

check_options() {
    step "options: tests and plugin OFF, and a game's view of the engine (the subproject leg)"
    # The configuration the documentation advertises and nothing else builds: a
    # game builds the engine this way, so a target that quietly depended on the
    # suites or the plugin being built fails here first.
    configure_and_build "$BUILD_ROOT/options-off" "" \
        -DCMAKE_BUILD_TYPE=Release \
        -DSUPERSONIC_BUILD_TESTS=OFF -DSUPERSONIC_BUILD_SCRIPT_PLUGIN=OFF

    # SupersonicHeadless (HU17, C6) is part of that build and must not depend on what is OFF: it is there, and it reproduces MainScene's pin with no suite and no plugin
    # beside it (MainScene runs only the engine's built-in scripts), through the script's three steps and both corrupted-checkpoint controls.
    # (Asked for BY NAME, not looked for on disk: a binary left by an earlier build would pass a test for the file after the target had gone, as a mutant that made the target
    # need the suites showed; a target that does not exist is an error of the build tool.)
    if ! cmake --build "$BUILD_ROOT/options-off" --parallel "$JOBS" --target SupersonicHeadless > /dev/null 2>&1 || [ ! -x "$BUILD_ROOT/options-off/SupersonicHeadless" ]; then
        fail_msg tools/check.sh "options built no SupersonicHeadless with SUPERSONIC_BUILD_TESTS=OFF and SUPERSONIC_BUILD_SCRIPT_PLUGIN=OFF: the headless program depends on one of them"
        return 1
    fi
    bash tools/verify-replay.sh --headless --exe "$BUILD_ROOT/options-off/SupersonicHeadless" --expect-checkpoints "$PIN_MAINSCENE"

    # THE SUBPROJECT LEG (tests/subproject/CMakeLists.txt): a game's CMakeLists in a few lines, add_subdirectory of the engine with no SUPERSONIC_* option. It fails the
    # configure if the engine made an editor, a plugin, an engine suite or SupersonicHeadless for a game that did not ask, which is what README.md and UPGRADING.md say;
    # the first tree is built (the engine as a library and one suite by supersonic_add_test) and run, the second ASKS for the headless program and must get it, and the
    # third asks and tells the probe it expects none: the probe must FAIL, with its own words, or it proves nothing.
    #
    # A CMake cache REMEMBERS an option's value from the first configure of a tree, so these trees (which persist between runs) must not keep the entries the engine's own defaults
    # fill in: `option(SUPERSONIC_BUILD_EDITOR ... ${SUPERSONIC_IS_TOP_LEVEL})` read OFF the first time is OFF in that tree for ever, and a default that later became ON would pass
    # the probe on every machine that had run it once (found by review: S1 to S3 of the C7 mutants were caught only by the mutant runner, which made the trees new). Every configure
    # of a probe tree therefore starts with `-U` of those entries, BEFORE any -D that sets one (CMake applies its arguments in order, and a -U after a -D drops the -D).
    # tests/subproject/cache-control is the control: a project that declares the same four options, shown to keep the first value without these arguments and to follow the default with them.
    local sp="$BUILD_ROOT/subproject" log cc="$BUILD_ROOT/subproject-cache-control"
    local fresh=('-USUPERSONIC_BUILD_*' '-USUPERSONIC_SUBPROJECT_EXPECT_HEADLESS')
    rm -rf "$cc"
    cmake -S tests/subproject/cache-control -B "$cc" ${GENERATOR_ARGS[@]+"${GENERATOR_ARGS[@]}"} -DCACHE_CONTROL_DEFAULT=OFF > /dev/null
    cmake -S tests/subproject/cache-control -B "$cc" ${GENERATOR_ARGS[@]+"${GENERATOR_ARGS[@]}"} -DCACHE_CONTROL_DEFAULT=ON > /dev/null
    # CRs are taken out first: CMake on Windows writes its cache with CR LF, and both counts match at the end of a line.
    if [ "$(tr -d '\r' < "$cc/CMakeCache.txt" | grep -c '^SUPERSONIC_BUILD_[A-Z_]*:BOOL=ON$')" -ne 0 ]; then
        fail_msg tests/subproject/cache-control/CMakeLists.txt "CONTROL BROKEN: a flipped default changed a cached option without being cleared: the hazard this leg guards against is not the one it was written for"
        return 1
    fi
    cmake -S tests/subproject/cache-control -B "$cc" ${GENERATOR_ARGS[@]+"${GENERATOR_ARGS[@]}"} "${fresh[@]}" -DCACHE_CONTROL_DEFAULT=ON > /dev/null
    if [ "$(tr -d '\r' < "$cc/CMakeCache.txt" | grep -c '^SUPERSONIC_BUILD_[A-Z_]*:BOOL=ON$')" -ne 4 ]; then
        fail_msg tools/check.sh "CONTROL BROKEN: the subproject leg's clearing arguments (${fresh[*]}) left a cached option at its first value: its trees would hide a changed default"
        return 1
    fi
    echo "subproject: the cache control held (a tree keeps an option's first value when a default flips, and the leg's own arguments ${fresh[*]} make it follow the default)."
    rm -rf "$cc"
    cmake -S tests/subproject -B "$sp" ${GENERATOR_ARGS[@]+"${GENERATOR_ARGS[@]}"} "${fresh[@]}" -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON
    cmake --build "$sp" --parallel "$JOBS" --target subproject_probe
    # The surface shader the probe builds for that suite (HK9), where there is a compiler to build it with.
    if grep -q '^GLSL_COMPILER:[A-Z]*=.*/' "$sp/CMakeCache.txt" && [ ! -s "$sp/surface/probe_surface.spv" ]; then
        fail_msg tests/subproject/CMakeLists.txt "the subproject built no surface/probe_surface.spv with a GLSL compiler in its cache"
        return 1
    fi
    # --no-tests=error: a probe suite that was no longer registered would be "No tests were found!!!" and exit 0
    ctest --test-dir "$sp" --no-tests=error --output-on-failure
    cmake -S tests/subproject -B "$sp-asked" ${GENERATOR_ARGS[@]+"${GENERATOR_ARGS[@]}"} "${fresh[@]}" -DCMAKE_BUILD_TYPE=Release \
        -DSUPERSONIC_BUILD_HEADLESS=ON -DSUPERSONIC_SUBPROJECT_EXPECT_HEADLESS=ON > /dev/null
    echo "subproject: a game that asks (-DSUPERSONIC_BUILD_HEADLESS=ON) gets SupersonicHeadless; one that does not, does not."
    rm -rf "$sp-wrong"
    if log="$(cmake -S tests/subproject -B "$sp-wrong" ${GENERATOR_ARGS[@]+"${GENERATOR_ARGS[@]}"} -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_BUILD_HEADLESS=ON 2>&1)"; then
        fail_msg tests/subproject/CMakeLists.txt "CONTROL BROKEN: a game that asked for SupersonicHeadless and was probed as one that did not still configured: the probe cannot fail"
        return 1
    fi
    if ! grep -q 'SUBPROJECT PROBE' <<< "$log"; then
        fail_msg tests/subproject/CMakeLists.txt "CONTROL BROKEN: the control configure failed, but not with the probe's own words:"
        printf '%s\n' "$log" | tail -n 8 >&2
        return 1
    fi
    echo "subproject: the control held (asked for, and probed as not asked for: the configure fails with \"$(grep -m1 -o 'SUBPROJECT PROBE: [^"]*' <<< "$log" | cut -c1-120)\")."
    rm -rf "$sp-wrong"
}

check_asan() {
    step "asan: ASan + UBSan + LSan, every suite"
    # RelWithDebInfo: the sanitizers need frame pointers and symbols to produce a
    # readable report, and -O0 across this tree is what exhausts a small machine.
    configure_and_build "$BUILD_ROOT/asan" "" \
        -DCMAKE_BUILD_TYPE=RelWithDebInfo \
        -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined,float-cast-overflow -fno-omit-frame-pointer -D_GLIBCXX_ASSERTIONS" \
        -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined,float-cast-overflow"
    # float-cast-overflow is named because GCC leaves it out of "undefined" (Clang does not): a NaN or 1e30 turned into an
    # integer is reported only with it, and test_heightfield's and test_audio's cases for that hold nothing without it.
    # -D_GLIBCXX_ASSERTIONS turns an out-of-range vector subscript into an abort, as MSVC's
    # debug STL does. A test that indexed past a vector was silent on GCC and a modal dialog
    # on MSVC; this is how Linux sees it too.
    # Leaks and undefined behaviour both fail the run. The suites only: the engine
    # itself needs a device, and a driver's own allocations are somebody else's.
    #
    # Under xvfb-run when there is no display and one is available, so test_device RUNS
    # (against Mesa's lavapipe) instead of skipping: it is the one suite that exercises
    # the renderer's device code, which is where a use-after-free would be. Without a
    # screen or xvfb-run it skips, and says so.
    local runner=()
    if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ] \
       && command -v xvfb-run >/dev/null 2>&1; then
        runner=(xvfb-run -a -s "-screen 0 1280x1024x24 -noreset")
    fi
    # The Vulkan loader unloads its drivers at vkDestroyInstance, and a block a driver thread made and only a global of the
    # driver points at is then reachable from nothing: LeakSanitizer reported 112 bytes in 2 allocations in test_device and
    # test_gpupass that way (Mesa 25.2.8, loader 1.3.275), which are not leaks. VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING
    # leaves the drivers mapped, so the blocks stay reachable. This is not a suppression: a vkDestroy* that engine code forgot,
    # allocated inside the driver, is still reported, with the driver's frames named. A loader without the variable ignores it.
    VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING=1 \
    ASAN_OPTIONS="abort_on_error=1:detect_leaks=1" \
    UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1" \
        ${runner[@]+"${runner[@]}"} ctest --test-dir "$BUILD_ROOT/asan" -C RelWithDebInfo --output-on-failure -j "$JOBS"
}

check_tsan() {
    step "tsan: the suites that use threads"
    configure_and_build "$BUILD_ROOT/tsan" "" \
        -DCMAKE_BUILD_TYPE=RelWithDebInfo \
        -DCMAKE_CXX_FLAGS="-fsanitize=thread -fno-omit-frame-pointer" \
        -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=thread"
    # Only the suites that start a thread. TSan over the rest is slower and finds
    # nothing a single thread can do.
    TSAN_OPTIONS="halt_on_error=1" \
        ctest --test-dir "$BUILD_ROOT/tsan" -C RelWithDebInfo --output-on-failure \
              -R '^test_(jobs|mixer|audio|scripts|layerstack|assetwatcher|log|assetdatabase|assetprefetch|sceneload|gltf|meshgen|simdriver|userdata|assert|platform|environmentmap|crowd)$'
}

check_tidy() {
    step "tidy: clang-tidy over the engine's own sources"
    command -v clang-tidy >/dev/null 2>&1 || { echo "clang-tidy not found"; return 1; }

    # Configure only: the compile database is all clang-tidy needs, and a build
    # first would just be the Release build again.
    cmake -S . -B "$BUILD_ROOT/tidy" ${GENERATOR_ARGS[@]+"${GENERATOR_ARGS[@]}"} \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
    local db="$BUILD_ROOT/tidy/compile_commands.json"
    test -f "$db" || { echo "no compile_commands.json - the configure failed"; return 1; }

    # Correctness and performance families only. easily-swappable-parameters and
    # narrowing-conversions are left out: the first flags every (float, float)
    # signature in a maths library and the second every float-to-int in a renderer,
    # and a check nobody can act on gets disabled wholesale the first time it is
    # noisy. Vendored code is not this project's to lint.
    local checks='-*,bugprone-*,performance-*,clang-analyzer-*,-bugprone-easily-swappable-parameters,-bugprone-narrowing-conversions'
    local files
    files=$(grep -oE '"file": "[^"]+"' "$db" | cut -d'"' -f4 \
            | grep -E "/(src|tests|plugins)/" | grep -vE '/third_party/|Implementation\.cpp$' | sort -u)
    echo "$files" | xargs -P "$JOBS" -n 4 clang-tidy -p "$BUILD_ROOT/tidy" --quiet --checks="$checks" \
        --warnings-as-errors='*'
}

# ---------------------------------------------------------------------------
# replay
# ---------------------------------------------------------------------------

# The Release tree the replay, frames and device steps share, built once.
build_release_tree() {
    configure_and_build "$BUILD_ROOT/release" "" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DSUPERSONIC_WERROR=ON
}

# Whether there is somewhere to open a window, said by the exit status alone.
display_available() {
    if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ] \
       && ! command -v xvfb-run >/dev/null 2>&1; then
        return 1
    fi
    return 0
}

# The same, for a step that is NOT CHECKED without one: prints why not when there is not, and returns 1 so the caller can
# return 0. It used to say "skipping", which reads as a pass in a log (AGENTS.md calls a skip never a pass), and HU17's
# tick-loop extraction is proven by exactly the steps that need a display. SUPERSONIC_REQUIRE_DISPLAY=1 (the same idea as
# SUPERSONIC_REQUIRE_DEVICE) makes the missing display a FAILURE of the step: every commit gate of HU17 runs with it set, so a
# gate that could not run cannot read as one that passed.
have_a_display() {
    display_available && return 0
    no_display_is_not_checked "the ${1:-this} step"
    return 1
}

# The wording and the switch, in one place for have_a_display and for replay (whose test is its own, ahead of a build).
no_display_is_not_checked() {
    echo "NOT CHECKED - no DISPLAY and no xvfb-run: ${1:-this step} did not run. Install xvfb (and mesa-vulkan-drivers for a"
    echo "software Vulkan device) to run it headless. This is not a pass."
    if [ "${SUPERSONIC_REQUIRE_DISPLAY:-}" = "1" ]; then
        echo "SUPERSONIC_REQUIRE_DISPLAY=1: a step that could not run is a failure, not a skip." >&2
        exit 1
    fi
}

check_frames() {
    step "frames: render a scene twice, then a later frame"
    build_release_tree
    have_a_display "frames" || return 0
    bash tools/verify-frames.sh --exe "$BUILD_ROOT/release/SupersonicEngine"
    # And a picture from the editor is of the scene as it is: the --frames self-check rewrites materials half way through, and must leave them alone in a run that takes a
    # picture (one cube was drawn cream and two objects translucent in every such capture). It still rewrites them in a run that takes none, which is what validates them.
    local captured=0
    bash tools/verify-capture-scene.sh --exe "$BUILD_ROOT/release/SupersonicEngine" || captured=$?
    case "$captured" in
        0)  ;;
        77) echo "frames: a picture from the editor is NOT CHECKED (above). This is not a pass."
            if [ "${SUPERSONIC_REQUIRE_DISPLAY:-}" = "1" ]; then echo "SUPERSONIC_REQUIRE_DISPLAY=1: a step that could not run is a failure, not a skip." >&2; return 1; fi ;;
        *)  return "$captured" ;;
    esac
    # Card S5: a switched-off subtree draws exactly what the scene without it draws, and (the control) the subtree switched on does not.
    bash tools/verify-activation.sh --exe "$BUILD_ROOT/release/SupersonicEngine"
    # And a start that cannot succeed must exit with its error, not hang: it needs the same display.
    # With the forwarding leg (HU17, C6): --headless handed straight to a SupersonicApp through replay_stall_host is refused with its sentence, exit 1, no hang.
    bash tools/verify-failed-start.sh --exe "$BUILD_ROOT/release/SupersonicEngine" --forward-host "$BUILD_ROOT/release/tests/replay_stall_host"
    # And the two startup paths no corpus line or script runs (HU17, C5's X109 and X111): a game whose scene is named only by game.manifest, and a scene that does not
    # load (logged, "Falling back to the built-in scene.", Play entered, exit 0), each held to the lines and the status the unmodified app printed, with controls that must fail.
    local code=0
    bash tools/verify-startup-paths.sh --exe "$BUILD_ROOT/release/SupersonicEngine" --headless-exe "$BUILD_ROOT/release/SupersonicHeadless" || code=$?
    case "$code" in
        0)  ;;
        77) echo "frames: the startup paths are NOT CHECKED (above). This is not a pass."
            if [ "${SUPERSONIC_REQUIRE_DISPLAY:-}" = "1" ]; then echo "SUPERSONIC_REQUIRE_DISPLAY=1: a step that could not run is a failure, not a skip." >&2; return 1; fi ;;
        *)  return "$code" ;;
    esac
    # And the flag that keeps a capture silent (S10): `--no-audio` builds the audio engine with no device (its log line says so, exit 0) and without it the line is absent,
    # with three stand-ins as controls that must each fail their check (tools/verify-no-audio.sh: no suite can construct the app, so only a process shows the flag is read).
    code=0
    bash tools/verify-no-audio.sh --exe "$BUILD_ROOT/release/SupersonicEngine" || code=$?
    case "$code" in
        0)  ;;
        77) echo "frames: --no-audio is NOT CHECKED (above). This is not a pass."
            if [ "${SUPERSONIC_REQUIRE_DISPLAY:-}" = "1" ]; then echo "SUPERSONIC_REQUIRE_DISPLAY=1: a step that could not run is a failure, not a skip." >&2; return 1; fi ;;
        *)  return "$code" ;;
    esac
    # And the UI font table through the real app (S13): loaded at startup, built into the atlas of a real backend, drawn (a picture that differs from the one with no table, and
    # repeatable), a game that lost its fonts stopped at startup naming them, the editor logging it and going on.
    code=0
    bash tools/verify-ui-fonts.sh --exe "$BUILD_ROOT/release/SupersonicEngine" || code=$?
    case "$code" in
        0)  ;;
        77) echo "frames: the UI fonts are NOT CHECKED (above). This is not a pass."
            if [ "${SUPERSONIC_REQUIRE_DISPLAY:-}" = "1" ]; then echo "SUPERSONIC_REQUIRE_DISPLAY=1: a step that could not run is a failure, not a skip." >&2; return 1; fi ;;
        *)  return "$code" ;;
    esac
    # And the decode cache's windowed path (X4, review pass): `SupersonicApp` switches the cache on for a window and every other gate runs it off (--hidden) or without registries
    # (headless), so level_change_host is run twice as a packaged game (prepared and not), the cache's own line is read, and the two last frames must be the same file.
    code=0
    bash tools/verify-prefetch-host.sh --exe "$BUILD_ROOT/release/tests/level_change_host" || code=$?
    case "$code" in
        0)  ;;
        77) echo "frames: the decode cache's windowed path is NOT CHECKED (above). This is not a pass."
            if [ "${SUPERSONIC_REQUIRE_DISPLAY:-}" = "1" ]; then echo "SUPERSONIC_REQUIRE_DISPLAY=1: a step that could not run is a failure, not a skip." >&2; return 1; fi ;;
        *)  return "$code" ;;
    esac
    # And the custom cursor through the real app (HS21): the image the platform is given, read back from the X server, and the one the engine draws, read from the picture; no
    # suite can construct the app. X11 only (it reads what the server shows); elsewhere it is the owner's eyes (the local testing queue, BK.HS21).
    if [ "$(uname -s)" = "Linux" ]; then
        code=0
        bash tools/verify-cursor-host.sh --exe "$BUILD_ROOT/release/tests/cursor_host" || code=$?
        case "$code" in
            0)  ;;
            77) echo "frames: the custom cursor is NOT CHECKED (above). This is not a pass."
                if [ "${SUPERSONIC_REQUIRE_DISPLAY:-}" = "1" ]; then echo "SUPERSONIC_REQUIRE_DISPLAY=1: a step that could not run is a failure, not a skip." >&2; return 1; fi ;;
            *)  return "$code" ;;
        esac
    else
        echo "frames: the custom cursor is NOT CHECKED (Linux only). This is not a pass."
    fi
    # And the app's one line that loads an HDRI or a reflection probe in a job for a watched run (S21 A2): no suite can construct the app, and every other gate runs it
    # with --hidden or --frames, which draw the environment from the first frame.
    code=0
    bash tools/verify-background-environment.sh --exe "$BUILD_ROOT/release/SupersonicEngine" || code=$?
    case "$code" in
        0)  ;;
        77) echo "frames: the background loading of environments is NOT CHECKED (above). This is not a pass."
            if [ "${SUPERSONIC_REQUIRE_DISPLAY:-}" = "1" ]; then echo "SUPERSONIC_REQUIRE_DISPLAY=1: a step that could not run is a failure, not a skip." >&2; return 1; fi ;;
        *)  return "$code" ;;
    esac
    # And the crowd's animation budget (HS14) through the real app: shared poses, posing on the job system and holding units out of view draw the unbudgeted picture,
    # and quantised phases do not (the control). Only the app has the renderer that publishes what it saw, so no suite can hold the hold.
    code=0
    bash tools/verify-anim-budget.sh --exe "$BUILD_ROOT/release/tests/anim_budget_host" || code=$?
    case "$code" in
        0)  ;;
        77) echo "frames: the animation budget's picture is NOT CHECKED (above). This is not a pass."
            if [ "${SUPERSONIC_REQUIRE_DISPLAY:-}" = "1" ]; then echo "SUPERSONIC_REQUIRE_DISPLAY=1: a step that could not run is a failure, not a skip." >&2; return 1; fi ;;
        *)  return "$code" ;;
    esac
}

check_package() {
    step "package: the command line packages the engine's own project, and the packaged game runs from an empty folder"
    build_release_tree
    local code=0
    bash tools/verify-package.sh --exe "$BUILD_ROOT/release/SupersonicEngine" || code=$?
    case "$code" in
        0)  ;;
        77) echo "package: the launch is NOT CHECKED (above). This is not a pass." ;;
        *)  return "$code" ;;
    esac
}

check_device() {
    step "device: the suites that need a Vulkan device"
    build_release_tree
    have_a_display "device" || return 0
    # Under xvfb-run when there is no display; a suite with no usable device prints
    # SKIPPED and ctest lists it as Skipped, so a machine that cannot run it is told so.
    local runner=()
    if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
        runner=(xvfb-run -a -s "-screen 0 1280x1024x24 -noreset")
    fi
    # Asked for by name, so a missing device is a failure here, not a Skipped: see
    # SUPERSONIC_REQUIRE_DEVICE in tests/test_device.cpp.
    SUPERSONIC_REQUIRE_DEVICE=1 \
        ${runner[@]+"${runner[@]}"} ctest --test-dir "$BUILD_ROOT/release" -L device --no-tests=error --output-on-failure
    # And again with the instance asking for VK_EXT_debug_utils as `--debug-labels` does. This tree is Release, where the layers
    # are off (AUTO is Debug only), which makes it the one place the capture labels run WITHOUT validation having asked for the
    # extension: the configuration a RenderDoc capture is made in. The fixture fails the run if the setting did not take effect
    # (tests/DeviceFixture.hpp), so this cannot pass by testing the default.
    echo "-- ctest -L device with SUPERSONIC_TEST_DEBUG_LABELS=1"
    SUPERSONIC_TEST_DEBUG_LABELS=1 SUPERSONIC_REQUIRE_DEVICE=1 \
        ${runner[@]+"${runner[@]}"} ctest --test-dir "$BUILD_ROOT/release" -L device --no-tests=error --output-on-failure
}

# The executables ctest -L device runs, one target each (a suite is named for its target).
# Without its CR: ctest on Windows ends lines with CR LF, and a CR would be part of the target's name.
device_targets() {
    ctest --test-dir "$1" -N -L device | tr -d '\r' | sed -n 's/^ *Test *#[0-9]*: *//p'
}

# run_must_fail <what it proves> <expected text in its output> <command...>
# A control: it passes only when the command FAILS and says why in the words expected.
# A command that passes means the gate under test cannot fail, which is reported as the
# control being broken. One that fails without the words failed for another reason, which
# proves nothing about the gate.
run_must_fail() {
    local what="$1" expect="$2"
    shift 2
    local out code=0
    out=$("$@" 2>&1) || code=$?
    if [ "$code" -eq 0 ]; then
        echo "$out" | tail -20
        fail_msg tools/check.sh "CONTROL BROKEN: ${what} PASSED, so the gate it controls cannot fail"
        return 1
    fi
    if ! grep -qF -- "$expect" <<< "$out"; then
        echo "$out" | tail -20
        fail_msg tools/check.sh "CONTROL INCONCLUSIVE: ${what} failed (exit ${code}) but not for the expected reason (\"${expect}\")"
        return 1
    fi
    echo "     control held: ${what} failed (exit ${code}), saying \"${expect}\""
}

# The tree with the validation layers compiled in, beside the Release tree: Release, so it costs what that costs, and
# -DSUPERSONIC_ENABLE_VALIDATION=ON because AUTO is Debug only. Shared by the validation and fixtures steps, which build
# different targets in it.
configure_validation_tree() {
    cmake -S . -B "$BUILD_ROOT/validation" ${GENERATOR_ARGS[@]+"${GENERATOR_ARGS[@]}"} \
        -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON -DSUPERSONIC_ENABLE_VALIDATION=ON
}

check_validation() {
    step "validation: the layers on and proven loaded, then a control that must fail"
    # Never a skip, unlike frames and device: this step exists to make a claim, and a run
    # that could not make it must not read like one that did.
    # Not have_a_display: that one says NOT CHECKED and returns, unless SUPERSONIC_REQUIRE_DISPLAY=1, and this step never skips.
    if ! display_available; then
        fail_msg tools/check.sh "validation: NOT CHECKED - there is nowhere to open a window (no DISPLAY and no xvfb-run)"
        return 1
    fi
    local runner=()
    if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
        runner=(xvfb-run -a -s "-screen 0 1280x1024x24 -noreset")
    fi

    # 1. The tree with the validation layers compiled in, beside the Release tree: Release,
    # so it costs what that costs, and -DSUPERSONIC_ENABLE_VALIDATION=ON because AUTO is
    # Debug only. Only the engine and the suites the step runs (ctest -L device) are built,
    # not every suite: the step has no use for the other sixty, and this is a second tree.
    # Configured first so the suites to build can be read from ctest. Set
    # VK_LAYER_VALIDATE_SYNC=1 in the environment for synchronization validation in EVERY run
    # below (one of each kind runs with it regardless, and a control below shows the switch works).
    local tree="$BUILD_ROOT/validation"
    configure_validation_tree
    local targets
    targets=$(device_targets "$tree")
    test -n "$targets" || { fail_msg tools/check.sh "no suite is labelled device in $tree"; return 1; }
    # shellcheck disable=SC2086  # a list of target names
    cmake --build "$tree" --parallel "$JOBS" --target SupersonicEngine $targets

    # 2. The device suites, three ways (the plain device, an instance made for Vulkan 1.0,
    # the compact scene set), each asked to FAIL unless the layers loaded and each
    # asserting that its setting took effect (tests/DeviceFixture.hpp).
    local setting
    for setting in "" SUPERSONIC_TEST_VULKAN_1_0 SUPERSONIC_TEST_COMPACT_SCENE; do
        echo "-- ctest -L device${setting:+ with $setting=1}, validation required"
        env ${setting:+"$setting=1"} SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_VALIDATION=1 \
            ${runner[@]+"${runner[@]}"} ctest --test-dir "$tree" -L device --no-tests=error --output-on-failure
    done

    # And once with SYNCHRONIZATION validation on, which catches the hazards between passes (a pass reading what the
    # last one wrote without a dependency that says so) that the plain layers do not: the first rendered check that ran
    # under it found one, in the screen overlay's pass. VK_LAYER_VALIDATE_SYNC is the layer's own switch.
    echo "-- ctest -L device with VK_LAYER_VALIDATE_SYNC=1, validation required"
    env VK_LAYER_VALIDATE_SYNC=1 SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_VALIDATION=1 \
        ${runner[@]+"${runner[@]}"} ctest --test-dir "$tree" -L device --no-tests=error --output-on-failure

    # The control for the synchronization legs just run and the verify-frames one below. They set a switch, and a layer
    # that ignored it (a version that renamed it) would let both pass exactly as their plain twins do: "0 errors" from a
    # run that was not looking for hazards. So test_device has a mode that makes ONE hazard on purpose and does nothing
    # else (SUPERSONIC_TEST_SYNC_HAZARD, tests/test_device.cpp): with the switch on the layer must report it, and the
    # control wants the layer's own SYNC-HAZARD message in the output, not only an exit code; with the switch off it
    # must FAIL saying nothing was reported, which shows what it reported came from the switch.
    echo "-- control: a deliberate hazard is reported with VK_LAYER_VALIDATE_SYNC=1, and not without it"
    local hazard code=0
    hazard=$(env VK_LAYER_VALIDATE_SYNC=1 SUPERSONIC_TEST_SYNC_HAZARD=1 SUPERSONIC_REQUIRE_DEVICE=1 \
                 SUPERSONIC_REQUIRE_VALIDATION=1 ${runner[@]+"${runner[@]}"} \
                 ctest --test-dir "$tree" -R '^test_device$' -V 2>&1) || code=$?
    if [ "$code" -ne 0 ] || ! grep -qF "SYNC-HAZARD" <<< "$hazard"; then
        echo "$hazard" | tail -30
        fail_msg tools/check.sh "CONTROL BROKEN: with VK_LAYER_VALIDATE_SYNC=1 the layers did not report a deliberate synchronization hazard (exit ${code}), so the legs that set it prove nothing"
        return 1
    fi
    echo "     control held: the layers reported $(grep -oE 'SYNC-HAZARD-[A-Z-]+' <<< "$hazard" | sort -u | tr '\n' ' ')for a deliberate hazard"
    run_must_fail "the same deliberate hazard without VK_LAYER_VALIDATE_SYNC" \
        "synchronization validation did not report" \
        env -u VK_LAYER_VALIDATE_SYNC -u VK_LAYER_ENABLES SUPERSONIC_TEST_SYNC_HAZARD=1 SUPERSONIC_REQUIRE_DEVICE=1 \
            SUPERSONIC_REQUIRE_VALIDATION=1 ${runner[@]+"${runner[@]}"} \
            ctest --test-dir "$tree" -R '^test_device$' --output-on-failure

    # 3. A rendered scene, twice and then a later frame, and the engine must say it exited
    # clean WITH validation active: --require-validation reads that line out of every run.
    echo "-- tools/verify-frames.sh --require-validation"
    bash tools/verify-frames.sh --require-validation --exe "$tree/SupersonicEngine"
    echo "-- tools/verify-frames.sh --require-validation --engine-arg --compact-scene"
    bash tools/verify-frames.sh --require-validation --engine-arg --compact-scene --exe "$tree/SupersonicEngine"
    echo "-- tools/verify-frames.sh --require-validation, with VK_LAYER_VALIDATE_SYNC=1"
    VK_LAYER_VALIDATE_SYNC=1 bash tools/verify-frames.sh --require-validation --exe "$tree/SupersonicEngine"
    # AllPasses with the physics debug view on (S22a): two runs write the same picture and the same counts, a later frame is a
    # different picture, and every run says the layers were on. Its colliders are drawn, so this is the repeatability of a frame that
    # has the overlay list in it; the engine runs further down prove that the flag changes the picture.
    echo "-- tools/verify-frames.sh --require-validation --engine-arg --debug-draw --engine-arg all"
    bash tools/verify-frames.sh --require-validation --engine-arg --debug-draw --engine-arg all --exe "$tree/SupersonicEngine"

    # The GPU pass timers and the capture labels (S28), on, under the layers: no label end may come without its begin (the
    # layers call that an ERROR; they do NOT call a region left open one, so that every region nests is counted by test_gpupass,
    # not here), a timestamp pool is reset before it is written and is read only after its frame's fence, and the run must
    # say the layers were on. It is also asked for a [Gpu] block of all six zones: the timers are on,
    # so a block that says it read nothing is the plumbing broken, not a quiet scene. Twice, the second with synchronization
    # validation (the stamps sit between passes and depend on nothing a pass writes, which is what that checks).
    local gpu_setting gpu_out zone
    for gpu_setting in "" VK_LAYER_VALIDATE_SYNC=1; do
        echo "-- the engine with --gpu-timers --debug-labels under the layers${gpu_setting:+, with $gpu_setting}"
        gpu_out=$(env ${gpu_setting:+"$gpu_setting"} ${runner[@]+"${runner[@]}"} "$tree/SupersonicEngine" \
            --hidden --frames 30 --fixed-step --window 640x360 --scene assets/scenes/MainScene.scene \
            --gpu-timers --debug-labels 2>&1) || { echo "$gpu_out" | tail -30; fail_msg tools/check.sh "validation: the engine with GPU timers and labels exited non-zero"; return 1; }
        if ! grep -qF "[Engine] Clean exit with validation active." <<< "$gpu_out"; then
            echo "$gpu_out" | tail -20
            fail_msg tools/check.sh "validation: the run with GPU timers and labels did not print the clean-exit line (layers off, or an error)"
            return 1
        fi
        for zone in Shadow Scene Post Overlay UI Total; do
            if ! grep -qE "^  ${zone}: [0-9.e+-]+ ms \(worst [0-9.e+-]+ on frame [0-9]+\)" <<< "$gpu_out"; then
                echo "$gpu_out" | grep -A8 '^\[Gpu\]' || echo "(no [Gpu] block)"
                fail_msg tools/check.sh "validation: the [Gpu] block has no row for ${zone}"
                return 1
            fi
        done
    done

    # Both captures at once, frame after frame (--screenshot, --screenshot-ui, --screenshot-every), with synchronization
    # validation. The window capture copies into one buffer every time, and the layer reported that as write-after-write until
    # the copy had a barrier of its own (lavapipe's four images: eight reports at this interval). Nothing else runs the three
    # flags together under the layers.
    local cap_dir cap_out
    cap_dir=$(mktemp -d "${TMPDIR:-/tmp}/supersonic-capture.XXXXXX")
    echo "-- the engine with --screenshot, --screenshot-ui and --screenshot-every under the layers, with VK_LAYER_VALIDATE_SYNC=1"
    cap_out=$(env VK_LAYER_VALIDATE_SYNC=1 ${runner[@]+"${runner[@]}"} "$tree/SupersonicEngine" \
        --hidden --frames 12 --fixed-step --window 320x180 --scene assets/scenes/MainScene.scene \
        --screenshot "$cap_dir/scene.png" --screenshot-ui "$cap_dir/window.png" --screenshot-every 1 2>&1) \
        || { echo "$cap_out" | grep -m3 SYNC-HAZARD || echo "$cap_out" | tail -30; fail_msg tools/check.sh "validation: the engine with both captures exited non-zero"; rm -rf "$cap_dir"; return 1; }
    if ! grep -qF "[Engine] Clean exit with validation active." <<< "$cap_out" || grep -qF "SYNC-HAZARD" <<< "$cap_out"; then
        echo "$cap_out" | tail -20
        fail_msg tools/check.sh "validation: the run with both captures reported a hazard or did not print the clean-exit line"
        rm -rf "$cap_dir"; return 1
    fi
    rm -rf "$cap_dir"

    # The physics debug view (S22a), on, under the layers: its second shape pipeline (the depth test off, from the same options
    # function) and the two-list vertex upload are GPU work, so the layers watch them, plain and with synchronization validation.
    # MainScene has bodies, so there is something to draw. Each run must say the layers were on, print a [DebugDraw] block whose
    # collider rows are not zero (a view that drew nothing is not a view), and the two runs must write the same picture. The CONTROL
    # is the same scene without the flag, whose picture must DIFFER: a flag that changed nothing would pass everything else.
    local dd_dir dd_setting dd_out dd_suffix dd_collider
    dd_dir=$(mktemp -d "${TMPDIR:-/tmp}/supersonic-debugdraw.XXXXXX")
    for dd_setting in "" VK_LAYER_VALIDATE_SYNC=1; do
        dd_suffix="${dd_setting:+sync}"; dd_suffix="${dd_suffix:-plain}"
        echo "-- the engine with --debug-draw all under the layers${dd_setting:+, with $dd_setting}"
        dd_out=$(env ${dd_setting:+"$dd_setting"} ${runner[@]+"${runner[@]}"} "$tree/SupersonicEngine" \
            --hidden --frames 60 --fixed-step --window 640x360 --scene assets/scenes/MainScene.scene \
            --debug-draw all --screenshot "$dd_dir/on_${dd_suffix}.png" 2>&1) || { echo "$dd_out" | tail -30; fail_msg tools/check.sh "validation: the engine with --debug-draw all exited non-zero"; rm -rf "$dd_dir"; return 1; }
        if ! grep -qF "[Engine] Clean exit with validation active." <<< "$dd_out"; then
            echo "$dd_out" | tail -20
            fail_msg tools/check.sh "validation: the run with --debug-draw all did not print the clean-exit line (layers off, or an error)"
            rm -rf "$dd_dir"; return 1
        fi
        dd_collider=$(sed -n 's/^  Collider lines: \([0-9][0-9]*\) (worst .*/\1/p' <<< "$dd_out")
        if [ -z "$dd_collider" ] || [ "$dd_collider" -le 0 ]; then
            echo "$dd_out" | grep -A6 '^\[DebugDraw\]' || echo "(no [DebugDraw] block)"
            fail_msg tools/check.sh "validation: --debug-draw all drew no collider lines on MainScene"
            rm -rf "$dd_dir"; return 1
        fi
    done
    if ! cmp -s "$dd_dir/on_plain.png" "$dd_dir/on_sync.png"; then
        fail_msg tools/check.sh "validation: --debug-draw all wrote two different pictures (plain and with synchronization validation)"
        rm -rf "$dd_dir"; return 1
    fi
    ${runner[@]+"${runner[@]}"} "$tree/SupersonicEngine" --hidden --frames 60 --fixed-step --window 640x360 \
        --scene assets/scenes/MainScene.scene --screenshot "$dd_dir/off.png" > /dev/null 2>&1 \
        || { fail_msg tools/check.sh "validation: the control run without --debug-draw exited non-zero"; rm -rf "$dd_dir"; return 1; }
    if cmp -s "$dd_dir/on_plain.png" "$dd_dir/off.png"; then
        fail_msg tools/check.sh "validation: CONTROL BROKEN: the picture with --debug-draw all is the picture without it, so the flag drew nothing and the runs above prove nothing"
        rm -rf "$dd_dir"; return 1
    fi
    echo "     the same picture twice, a different one from the run without the flag"

    # A frame that runs no tick has an empty contact list, so a contact view drawn from it would blink. The 30 Hz scene
    # (tests/smoke/debugdraw_30hz.scene: a tick every other frame at 60 frames a second, a trigger overlap on every tick) must
    # show contact lines on nearly every frame: all of them but the first, when no tick has run yet. test_debugdraw checks that
    # the scene has a contact on every tick; this checks that the app draws them on the frames between.
    local smoke_out smoke_with smoke_of
    echo "-- the 30 Hz scene with --debug-draw contacts: contact lines on the frames that run no tick"
    smoke_out=$(${runner[@]+"${runner[@]}"} "$tree/SupersonicEngine" --hidden --frames 120 --fixed-step --window 640x360 \
        --scene tests/smoke/debugdraw_30hz.scene --debug-draw contacts 2>&1) \
        || { echo "$smoke_out" | tail -30; fail_msg tools/check.sh "validation: the 30 Hz debug-draw run exited non-zero"; rm -rf "$dd_dir"; return 1; }
    rm -rf "$dd_dir"
    if ! grep -qF "[Engine] Clean exit with validation active." <<< "$smoke_out"; then
        fail_msg tools/check.sh "validation: the 30 Hz run did not print the clean-exit line"
        return 1
    fi
    # A Windows build writes CR LF, and these two read to the end of the line.
    smoke_out=${smoke_out//$'\r'/}
    smoke_with=$(sed -n 's/^  Frames with contact lines: \([0-9][0-9]*\) of \([0-9][0-9]*\)$/\1/p' <<< "$smoke_out")
    smoke_of=$(sed -n 's/^  Frames with contact lines: \([0-9][0-9]*\) of \([0-9][0-9]*\)$/\2/p' <<< "$smoke_out")
    if [ -z "$smoke_with" ] || [ "$smoke_of" != "120" ] || [ "$smoke_with" -lt $((smoke_of - 2)) ]; then
        echo "$smoke_out" | grep -A6 '^\[DebugDraw\]' || echo "(no [DebugDraw] block)"
        fail_msg tools/check.sh "validation: the 30 Hz scene drew contact lines on ${smoke_with:-?} of ${smoke_of:-?} frames, wanted at least 118 of 120: the contact view blinks on a frame with no tick"
        return 1
    fi
    echo "     contact lines on ${smoke_with} of ${smoke_of} frames"

    # The present mode (S9), under the layers, plain and with synchronization validation. A swapchain rebuilt for a new present mode
    # is device work the layers must watch: the old one is destroyed with the device idle and the new one built with its images
    # and semaphores. THE CONTROL is the same run with no switch: its count of `Swapchain recreated` lines is what the run does by
    # itself (a resize, an out-of-date acquire), so the switch is held to exactly ONE more than that, not to a number written down.
    # With --screenshot-every 5 the run still has to write every file it owes (the switch frame is chosen to avoid the captures),
    # so a rebuild that dropped a capture, or a switch that never happened, fails here and not in a person's eyes.
    local pm_dir pm_setting pm_suffix pm_pair pm_out pm_control pm_base pm_n pm_files
    pm_dir=$(mktemp -d "${TMPDIR:-/tmp}/supersonic-present.XXXXXX")
    echo "-- the engine with --present a,b under the layers: one more swapchain rebuild than the run without the switch"
    pm_control=$(${runner[@]+"${runner[@]}"} "$tree/SupersonicEngine" --hidden --frames 60 --fixed-step --window 640x360 \
        --present auto --screenshot "$pm_dir/control.png" --screenshot-every 5 2>&1) \
        || { echo "$pm_control" | tail -30; fail_msg tools/check.sh "validation: the --present control run exited non-zero"; rm -rf "$pm_dir"; return 1; }
    pm_base=$(grep -c "Swapchain recreated" <<< "$pm_control" || true)
    for pm_setting in "" VK_LAYER_VALIDATE_SYNC=1; do
        pm_suffix="${pm_setting:+sync}"; pm_suffix="${pm_suffix:-plain}"
        for pm_pair in auto,vsync vsync,uncapped uncapped,adaptive adaptive,auto; do
            pm_out=$(env ${pm_setting:+"$pm_setting"} ${runner[@]+"${runner[@]}"} "$tree/SupersonicEngine" \
                --hidden --frames 60 --fixed-step --window 640x360 --present "$pm_pair" \
                --screenshot "$pm_dir/${pm_suffix}_${pm_pair/,/_}.png" --screenshot-every 5 2>&1) \
                || { echo "$pm_out" | tail -30; fail_msg tools/check.sh "validation: --present $pm_pair ${pm_setting:+with $pm_setting }exited non-zero"; rm -rf "$pm_dir"; return 1; }
            if ! grep -qF "[Engine] Clean exit with validation active." <<< "$pm_out"; then
                echo "$pm_out" | tail -20
                fail_msg tools/check.sh "validation: --present $pm_pair did not print the clean-exit line (layers off, or a validation error)"
                rm -rf "$pm_dir"; return 1
            fi
            pm_n=$(grep -c "Swapchain recreated" <<< "$pm_out" || true)
            if [ "$pm_n" -ne $((pm_base + 1)) ]; then
                echo "$pm_out" | grep -E "Swapchain recreated|--present|Present modes" || true
                fail_msg tools/check.sh "validation: --present $pm_pair made $((pm_n - pm_base)) extra swapchain rebuild(s), wanted exactly 1 (a switch that did not happen, or one that rebuilt twice)"
                rm -rf "$pm_dir"; return 1
            fi
            pm_files=$(ls "$pm_dir/${pm_suffix}_${pm_pair/,/_}"*.png 2>/dev/null | wc -l | tr -d ' ')
            if [ "$pm_files" -ne 13 ]; then
                fail_msg tools/check.sh "validation: --present $pm_pair ${pm_setting:+with $pm_setting }wrote ${pm_files} of the 13 captures it owed (the switch frame must avoid them)"
                rm -rf "$pm_dir"; return 1
            fi
        done
    done
    echo "     every pair made exactly one extra rebuild, plain and with synchronization validation, and wrote every capture it owed"

    # The frame limiter's own line (S9), under the layers: 31 frames at 15 Hz are 30 intervals, so the span between the first frame and
    # the last is at least 2.000 s (a sleep may overshoot and may not undershoot: the final spin compares with the pacer's own clock).
    # Only the lower bound is asserted: on a shared box the upper one would flake, and the achieved span is printed.
    local lim_out lim_span
    echo "-- the engine with --max-fps 15 under the layers: a span of at least 30 intervals"
    lim_out=$(${runner[@]+"${runner[@]}"} "$tree/SupersonicEngine" --hidden --frames 31 --window 320x180 --max-fps 15 2>&1) \
        || { echo "$lim_out" | tail -30; fail_msg tools/check.sh "validation: the --max-fps run exited non-zero"; rm -rf "$pm_dir"; return 1; }
    rm -rf "$pm_dir"
    if ! grep -qF "[Engine] Clean exit with validation active." <<< "$lim_out"; then
        fail_msg tools/check.sh "validation: the --max-fps run did not print the clean-exit line"
        return 1
    fi
    lim_span=$(sed -n 's/.*Frame limit 15 Hz: 31 frames in \([0-9.][0-9.]*\) s from the first frame to the last.*/\1/p' <<< "$lim_out")
    if [ -z "$lim_span" ] || ! awk -v span="$lim_span" 'BEGIN { exit !(span >= 1.999) }'; then
        echo "$lim_out" | grep -E "Frame limit" || echo "(no Frame limit line)"
        fail_msg tools/check.sh "validation: the Frame limit line said ${lim_span:-nothing}, wanted a span of at least 2.000 s for 30 intervals at 15 Hz"
        return 1
    fi
    echo "     31 frames at 15 Hz spanned ${lim_span} s (at least 2.000 s)"

    # The pointer's two app-level facts (S9), which no suite can reach because they live in SupersonicApp, which no suite constructs:
    # `--cursor-mode` makes the request the run starts with (its constructor), and the app tells ImGui to leave the pointer's shape
    # alone while the engine owns it (ApplyCursorShapeOwnership, once an iteration). Without the second, ImGui's backend writes
    # GLFW_CURSOR_NORMAL over a Hidden or Confined pointer within the frame it was applied, and InputPolling finds the mode
    # changed behind its back on EVERY iteration (598 of 600 measured). So the probe runs a PACKAGED game (a copy of the engine
    # beside a game.manifest, from the repository root: the same way tools/fixtures.py starts one), WINDOWED (a hidden window never
    # has the pointer), once per mode, and holds the log to: the initial-request line; the mode taking hold; and none of the
    # "behind the engine's back" lines. Under Xvfb with no window manager a windowed packaged game is focused, so the mode MUST take
    # hold there; on a desktop that does not focus the window in 60 frames nothing is applied, and the step says that the
    # ownership leg did not run rather than passing it.
    local cm_dir cm_mode cm_out cm_applied=0
    cm_dir=$(mktemp -d "${TMPDIR:-/tmp}/supersonic-cursor.XXXXXX")
    cp "$tree/SupersonicEngine" "$cm_dir/SupersonicEngine"
    printf '{"Game": true, "Title": "cursor probe"}\n' > "$cm_dir/game.manifest"
    echo "-- a packaged game started with --cursor-mode hidden and confined: the request is made, takes hold and is not undone"
    # The probe's own control: the phrase it holds the run to must still exist in the engine, or a reworded log line would make
    # the absence check below pass for ever.
    if ! grep -qF "was changed behind the engine's back" src/core/SupersonicApp.cpp; then
        fail_msg tools/check.sh "validation: src/core/SupersonicApp.cpp no longer says 'was changed behind the engine's back', which the cursor probe looks for"
        rm -rf "$cm_dir"; return 1
    fi
    for cm_mode in hidden confined; do
        cm_out=$(${runner[@]+"${runner[@]}"} "$cm_dir/SupersonicEngine" --frames 60 --windowed --window 320x180 \
            --scene assets/scenes/MainScene.scene --cursor-mode "$cm_mode" 2>&1) \
            || { echo "$cm_out" | tail -30; fail_msg tools/check.sh "validation: the --cursor-mode $cm_mode run exited non-zero"; rm -rf "$cm_dir"; return 1; }
        if ! grep -qF "Running as a packaged game" <<< "$cm_out"; then
            fail_msg tools/check.sh "validation: the --cursor-mode $cm_mode run did not start as a packaged game (the game.manifest beside the copy was not read), so the editor's host would hold the pointer"
            rm -rf "$cm_dir"; return 1
        fi
        if ! grep -qF "[Engine] Clean exit with validation active." <<< "$cm_out"; then
            echo "$cm_out" | tail -20
            fail_msg tools/check.sh "validation: the --cursor-mode $cm_mode run did not print the clean-exit line (layers off, or a validation error)"
            rm -rf "$cm_dir"; return 1
        fi
        if ! grep -qF -- "--cursor-mode: the run starts by asking for a $cm_mode pointer" <<< "$cm_out"; then
            echo "$cm_out" | grep -i "cursor" || echo "(no cursor line)"
            fail_msg tools/check.sh "validation: --cursor-mode $cm_mode did not log its initial request: the flag is parsed and nothing makes the request"
            rm -rf "$cm_dir"; return 1
        fi
        if grep -qF "behind the engine's back" <<< "$cm_out"; then
            echo "$cm_out" | grep -F "behind the engine's back"
            fail_msg tools/check.sh "validation: --cursor-mode $cm_mode: something wrote the cursor mode behind the engine's back (the engine no longer owns the pointer's shape: ImGui's backend undoes it every frame)"
            rm -rf "$cm_dir"; return 1
        fi
        if grep -qF "Cursor $cm_mode (asked for $cm_mode)" <<< "$cm_out"; then
            cm_applied=$((cm_applied + 1))
        elif [ ${#runner[@]} -gt 0 ]; then
            echo "$cm_out" | grep -i "cursor" || echo "(no cursor line)"
            fail_msg tools/check.sh "validation: --cursor-mode $cm_mode never took hold under Xvfb, where a windowed packaged game is focused: the request was made and not applied"
            rm -rf "$cm_dir"; return 1
        fi
    done
    # The control for the flag: without it the run asks for nothing and says nothing about a pointer.
    cm_out=$(${runner[@]+"${runner[@]}"} "$cm_dir/SupersonicEngine" --frames 20 --windowed --window 320x180 \
        --scene assets/scenes/MainScene.scene 2>&1) \
        || { echo "$cm_out" | tail -30; fail_msg tools/check.sh "validation: the control run (no --cursor-mode) exited non-zero"; rm -rf "$cm_dir"; return 1; }
    if grep -qF -- "--cursor-mode: the run starts by asking" <<< "$cm_out" || grep -qE "Cursor (hidden|confined|locked)" <<< "$cm_out"; then
        fail_msg tools/check.sh "validation: a run with no --cursor-mode logged a cursor request, so the probe above cannot tell the flag's effect from the default's"
        rm -rf "$cm_dir"; return 1
    fi
    rm -rf "$cm_dir"
    if [ "$cm_applied" -eq 2 ]; then
        echo "     hidden and confined: requested, in force, and never undone behind the engine's back (60 frames each)"
    else
        echo "     NOTE: requested, and never undone, but the window took no focus on this display in 60 frames, so the mode never took hold and the ownership leg did NOT run here (it does under Xvfb)"
    fi

    # 4. The controls. Everything above passes on a tree whose layers are off if the
    # requirement is not read, so the same things are run against such a tree and must
    # FAIL, and say why. The Release tree is the one `build` makes (validation AUTO, which
    # is off in Release); only what the controls run is built in it here.
    local release="$BUILD_ROOT/release"
    cmake -S . -B "$release" ${GENERATOR_ARGS[@]+"${GENERATOR_ARGS[@]}"} \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DSUPERSONIC_WERROR=ON
    cmake --build "$release" --parallel "$JOBS" --target SupersonicEngine test_device
    echo "-- controls: the same gates against a tree whose layers are off"
    run_must_fail "test_device with SUPERSONIC_REQUIRE_VALIDATION=1 in a tree without the layers" \
        "validation layers did not load" \
        env SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_VALIDATION=1 ${runner[@]+"${runner[@]}"} \
            ctest --test-dir "$release" -R '^test_device$' --output-on-failure
    run_must_fail "verify-frames.sh --require-validation against an engine without the layers" \
        "Its validation layers were not loaded" \
        bash tools/verify-frames.sh --require-validation --exe "$release/SupersonicEngine"
    echo "validation: the layers loaded in every run above, synchronization validation reported a deliberate hazard, and the controls failed as they must."
}

check_fixtures() {
    step "fixtures: the fixture scenes twice each, in the validation tree, against this device's baseline"
    # Skipped, printed, without a display or without python: like frames, and unlike validation, because what this step
    # compares against exists only where somebody recorded it. Everything it can say it says; what it cannot is NOT CHECKED.
    have_a_display "fixtures" || return 0
    local python="${PYTHON:-python3}"
    if ! command -v "$python" >/dev/null 2>&1; then
        echo "fixtures: NOT CHECKED - no $python on PATH (tools/fixtures.py is Python 3, standard library only)."
        return 0
    fi
    configure_validation_tree
    local tree="$BUILD_ROOT/validation"
    cmake --build "$tree" --parallel "$JOBS" --target SupersonicEngine

    # The tool's own controls first: a gate that cannot fail is the failure this repository has shipped before. It shows the
    # diff finds one byte, that each fixture's feature flipped changes its picture, that a missing, altered or never-validated
    # run fails, and that this engine really printed the clean-exit line.
    "$python" -B tools/fixtures.py selftest --require-validation --exe "$tree/SupersonicEngine"

    local code=0
    "$python" -B tools/fixtures.py check --require-validation --exe "$tree/SupersonicEngine" || code=$?
    case "$code" in
        0)  ;;
        77) echo "fixtures: NOT CHECKED against a baseline (above). Repeatability and the validation layers WERE checked."
            return 0 ;;
        *)  return "$code" ;;
    esac
}

check_speed() {
    step "speed: the four speed scenes, counted exactly; milliseconds warned about, never failed"
    have_a_display "speed" || return 0
    local python="${PYTHON:-python3}"
    if ! command -v "$python" >/dev/null 2>&1; then
        echo "speed: NOT CHECKED - no $python on PATH (tools/speed.py is Python 3, standard library only)."
        return 0
    fi
    # A tree of its own. build_release_tree configures Release + WERROR and nothing else, and the benchmarks (speed_bench writes
    # the .scene files the engine is run against) are off in every other tree. The engine needs neither the suites nor the
    # script plugin to run these scenes, so they are off here as they are for a game that builds the engine as a subproject.
    local tree="$BUILD_ROOT/speed"
    configure_and_build "$tree" SupersonicEngine \
        -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON -DSUPERSONIC_BUILD_BENCHMARKS=ON \
        -DSUPERSONIC_BUILD_TESTS=OFF -DSUPERSONIC_BUILD_SCRIPT_PLUGIN=OFF
    cmake --build "$tree" --parallel "$JOBS" --target speed_bench

    # The tool's controls first: a gate that cannot fail is the failure this repository has shipped before.
    "$python" -B tools/speed.py selftest --exe "$tree/SupersonicEngine" --bench "$tree/tools/bench/speed_bench"
    "$python" -B tools/speed.py check --exe "$tree/SupersonicEngine" --bench "$tree/tools/bench/speed_bench"
}

check_bench() {
    step "bench: physics_bench's four checksums, audio_bench's one and skin_bench's, held to the recorded ones"
    # The speed step's tree and arguments, so after `speed` (or before it) this is no second configure: the benchmarks are off in every other tree. The solver is the
    # only thing the checksums read, so neither the suites, the plugin nor a display is needed.
    local tree="$BUILD_ROOT/speed"
    configure_and_build "$tree" physics_bench \
        -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON -DSUPERSONIC_BUILD_BENCHMARKS=ON \
        -DSUPERSONIC_BUILD_TESTS=OFF -DSUPERSONIC_BUILD_SCRIPT_PLUGIN=OFF
    cmake --build "$tree" --parallel "$JOBS" --target skin_bench
    # The tool's controls first (a changed digit, a missing scene, no output and a crash must each fail), then the real program.
    bash tools/verify-bench-checksums.sh --selftest --exe "$tree/tools/bench/physics_bench"
    # And the mixer's default mix (card HK17): no feature of the mixer may move a sample of it.
    cmake --build "$tree" --parallel "$JOBS" --target audio_bench
    bash tools/verify-bench-checksums.sh --selftest --suite audio --exe "$tree/tools/bench/audio_bench"
    bash tools/verify-skin-bench.sh --selftest --exe "$tree/tools/bench/skin_bench"
}

check_replay() {
    step "replay: record a run, replay it, corrupt one checkpoint"

    # The same tree and arguments as `build`, so after it this is no rebuild at
    # all, and on its own it is the one build the verifier needs.
    configure_and_build "$BUILD_ROOT/release" "SupersonicEngine" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DSUPERSONIC_WERROR=ON
    # And the host the stalled-replay check runs (tests/replay_stall_host.cpp), built with the suites, and the sample
    # plugin the TimeStutter scene's conductor is registered by (the engine loads it from beside its own binary;
    # verify-replay.sh refuses a run that names a script nobody registered, as NOT CHECKED).
    # And the trace host (tests/sim_trace_host.cpp) the corpus's pins below are recorded through, with the plugin copied beside it.
    cmake --build "$BUILD_ROOT/release" --parallel "$JOBS" --target replay_stall_host GameScripts sim_trace_host additive_replay_host

    # A window needs a display. The verifier wraps the engine in xvfb-run when
    # there is no DISPLAY on Linux; with neither there is nothing to run it on,
    # and that is said rather than reported as a failure of the engine.
    # With neither, this is NOT CHECKED (and a failure under SUPERSONIC_REQUIRE_DISPLAY=1), never a quiet "skipping".
    if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ] \
       && ! command -v xvfb-run >/dev/null 2>&1; then
        no_display_is_not_checked "the replay round trip"
        return 0
    fi

    # Each run is PINNED to the checkpoints an earlier, trusted build recorded (--expect-checkpoints): a replay that
    # reproduces its own recording says only that the run is self-consistent, and a build that broke the wiring of
    # the tick (physics running while the world is held, the clock not counting a held tick) records and replays
    # itself cleanly. A value that moved on purpose is re-pinned here in the commit that carries its UPGRADING
    # entry, with the old and the new; never to get green.
    #   MainScene, 180 frames: the default tick loop; nothing S7 added may move it.
    #   TimeStutter, 180 frames (105 ticks): hit-stops, slow motion and a 30-tick world hold, the real loop's only
    #   end-to-end check of what the app skips while held.
    bash tools/verify-replay.sh --exe "$BUILD_ROOT/release/SupersonicEngine" \
        --expect-checkpoints "$PIN_MAINSCENE"
    bash tools/verify-replay.sh --exe "$BUILD_ROOT/release/SupersonicEngine" --scene assets/scenes/TimeStutter.scene \
        --expect-checkpoints "$PIN_TIMESTUTTER"
    #   RandomWalk, 180 frames: six scripted walkers that draw random numbers through the plugin ABI every tick (S8). The
    #   random streams are in the hash from the first draw, so checkpoint 0 (before any draw) is the only one that does not
    #   depend on the generator, the conversions or the per-entity keying.
    bash tools/verify-replay.sh --exe "$BUILD_ROOT/release/SupersonicEngine" --scene assets/scenes/RandomWalk.scene \
        --expect-checkpoints "$PIN_RANDOMWALK"
    #   SignalDemo, 180 frames: an emitter pings every 30 ticks and destroys an entity by name on tick 119, two listeners keep a
    #   tally, and an event is pending at each checkpoint, so the hash holds the pending events and the group names. Pinned in
    #   the S6 handoff and in the measured-legs table but not here until HU17 (C0): ADDING a pin is not re-pinning one, and the
    #   four values are what the unmodified app recorded, in editor mode and again as a packaged game.
    bash tools/verify-replay.sh --exe "$BUILD_ROOT/release/SupersonicEngine" --scene assets/scenes/SignalDemo.scene --window 320x180 \
        --expect-checkpoints "$PIN_SIGNALDEMO"
    #   AnimationDemo, 180 frames (S18): a conductor starts a position, a scale, a tint, a rotation and a state tween and restarts the spin each time it completes, counts a
    #   flipbook's authored events by query and restarts the flipbook each time it finishes. Tweens are in the hash while they exist, so a replay that did not reproduce the
    #   tween step, the event list or the script's state diverges here; the first checkpoint (before any tick) is the only one that does not depend on them.
    bash tools/verify-replay.sh --exe "$BUILD_ROOT/release/SupersonicEngine" --scene assets/scenes/AnimationDemo.scene --window 320x180 \
        --expect-checkpoints "$PIN_ANIMATIONDEMO"
    #   CameraFollowDemo, 180 frames (S16): a runner under a damped follow camera, the camera's trauma, target, zoom target and rig state in the hash from the first tick, and the
    #   sample script's shake, zoom and cut (script ABI 14.14) on the tick they are made. The four pins above hold that a scene with no rig hashes as it always did.
    #   AS A PACKAGED GAME: the rig's bounds read the view's shape (ViewportInfo, recorded in the file), and the editor-mode app's view is its viewport panel, not --window, so
    #   its checkpoints from tick 60 are another run's (measured at S16: the editor-mode run reproduces ITSELF and records f3dc68d6b90db802 at 180); the pin is the packaged game's,
    #   which is also the headless host's.
    bash tools/verify-replay.sh --packaged --exe "$BUILD_ROOT/release/SupersonicEngine" --scene assets/scenes/CameraFollowDemo.scene --window 320x180 \
        --expect-checkpoints "$PIN_CAMERAFOLLOWDEMO"
    #   LevelSwitchReplace and LevelSwitchSwitch, 180 frames (S19): a scene load made BY A SCRIPT inside a recorded run, the one thing the pins above never do. The load is a
    #   `load 46 replace|switch <path>` line of the file (the recording is indexed by the run's tick, which a scene load does not reset), the globals the script wrote are in the hash
    #   from tick 1 and survive the load, and a Switch keeps the tagged player (so the two worlds differ at every checkpoint). As a packaged game and in the editor-mode app alike.
    bash tools/verify-replay.sh --exe "$BUILD_ROOT/release/SupersonicEngine" --scene assets/scenes/LevelSwitchReplace.scene --window 320x180 \
        --expect-checkpoints "$PIN_LEVELSWITCH_REPLACE"
    bash tools/verify-replay.sh --exe "$BUILD_ROOT/release/SupersonicEngine" --scene assets/scenes/LevelSwitchSwitch.scene --window 320x180 \
        --expect-checkpoints "$PIN_LEVELSWITCH_SWITCH"
    #   ADDITIVE SCENES, 180 frames (X4): a world that holds two additive scenes and unloads one, recorded and replayed (the `load <tick> additive` and `unload` lines) through tests/additive_replay_host.cpp.
    verify_additive_pin "$BUILD_ROOT/release/tests/additive_replay_host"
    #   THE PARENT CACHE AND THE DRAWN POSE (HU17 H1 and H3), which no pinned scene above reaches: a parented collider under a
    #   moving parent reads the world matrix the PREVIOUS FRAME left, and a final checkpoint of an interpolated world hashes the
    #   DRAWN pose. Recorded through the trace host (tests/sim_trace_host.cpp, which adds the runtime-only interpolation
    #   component by SUPERSONIC_TRACE_EXTRAS) from the app as it was before its tick loop moved, as a packaged game; K9 to K12
    #   of tests/trace/corpus.txt. The two parented runs differ at tick 60 only because of the frame cadence (1/60 against 0.04):
    #   that is finding H1, pinned and not repaired. GCC 13.3, Linux x64, lavapipe: agreement of MSVC, Clang and a second CPU
    #   is a prediction, and a difference there is a cross-compiler finding, never a value to move.
    #   At 320x180: the hash does not read the window (K1, K4, K6 and K7 of the corpus record the pinned checkpoints there), and a
    #   MainScene run at the default 1280x720 costs about fifteen seconds of lavapipe each, four times a pin.
    verify_corpus_pins "$BUILD_ROOT/release/tests/sim_trace_host"
    # A replay that a per-frame pause stopped must fail, not end as "reproduced X of N" (S7).
    bash tools/verify-replay-stall.sh --exe "$BUILD_ROOT/release/SupersonicEngine" \
        --host "$BUILD_ROOT/release/tests/replay_stall_host"
    # And what the real app hands a layer under a world hold: no event, no repeated contact edge (the two app lines no
    # suite can construct; each fails the probe when mutated).
    bash tools/verify-hold-probe.sh --host "$BUILD_ROOT/release/tests/replay_stall_host"
    # And the run seed through the real app: a recording keeps the seed a game claimed, a replay pins it before the layer
    # attaches, and a replay without it or with another fails at tick 0 (S8: the capture and the pin are two lines no suite
    # can construct, and each fails the probe when removed).
    bash tools/verify-seed-probe.sh --host "$BUILD_ROOT/release/tests/replay_stall_host"
}

# headless (HU17, C7): the window-less run, held by real processes, with no display. See the header for what each leg is.
check_headless() {
    step "headless: the window-less run reproduces the pins, writes nothing beside the plugin, exits as its table says, and links no window"

    # The same tree and arguments as `build` and `replay`, so after them this is no rebuild at all. SupersonicEngine is built for the exit table's engine rows
    # and the link check's controls (it NEEDS the Vulkan loader to start, and opens no window under --headless); the plugin is built beside SupersonicHeadless
    # (the engine, the headless host and the plugin are all written to the root of the tree, so the plugin is where they find it).
    configure_and_build "$BUILD_ROOT/release" "SupersonicHeadless" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DSUPERSONIC_WERROR=ON
    cmake --build "$BUILD_ROOT/release" --parallel "$JOBS" --target SupersonicEngine GameScripts sim_trace_headless headless_probe_host test_simdriver additive_replay_host

    local tree="$BUILD_ROOT/release" hl="$BUILD_ROOT/release/SupersonicHeadless"

    # (1) THE PINS through SupersonicHeadless: verify-replay.sh --headless runs `$EXE --headless` with no runner and no --hidden, records, replays, requires the
    # recorded checkpoints to be the pinned ones, and corrupts the LAST checkpoint and the tick-60 one (both must fail, at that tick). Plain and as a packaged
    # game (the engine's own pins were recorded by the editor-mode app, where initECS builds the demo scene first; a packaged game and a headless host start
    # from a fresh registry, and the pins are the same, which is the H6 finding held at every commit).
    local mode
    for mode in "" "--packaged"; do
        bash tools/verify-replay.sh --headless $mode --exe "$hl" --expect-checkpoints "$PIN_MAINSCENE"
        bash tools/verify-replay.sh --headless $mode --exe "$hl" --scene assets/scenes/TimeStutter.scene --expect-checkpoints "$PIN_TIMESTUTTER"
        bash tools/verify-replay.sh --headless $mode --exe "$hl" --scene assets/scenes/RandomWalk.scene --expect-checkpoints "$PIN_RANDOMWALK"
        bash tools/verify-replay.sh --headless $mode --exe "$hl" --scene assets/scenes/SignalDemo.scene --expect-checkpoints "$PIN_SIGNALDEMO"
        bash tools/verify-replay.sh --headless $mode --exe "$hl" --scene assets/scenes/AnimationDemo.scene --expect-checkpoints "$PIN_ANIMATIONDEMO"
        bash tools/verify-replay.sh --headless $mode --exe "$hl" --scene assets/scenes/CameraFollowDemo.scene --expect-checkpoints "$PIN_CAMERAFOLLOWDEMO"
        bash tools/verify-replay.sh --headless $mode --exe "$hl" --scene assets/scenes/LevelSwitchReplace.scene --expect-checkpoints "$PIN_LEVELSWITCH_REPLACE"
        bash tools/verify-replay.sh --headless $mode --exe "$hl" --scene assets/scenes/LevelSwitchSwitch.scene --expect-checkpoints "$PIN_LEVELSWITCH_SWITCH"
        verify_additive_pin "$tree/tests/additive_replay_host" --headless $mode
    done
    # The corpus's seven pinned worlds (K9 to K12): the parented collider and the interpolated worlds, through the headless trace host.
    verify_corpus_pins "$tree/tests/sim_trace_headless" --headless

    # (2) Two processes started together beside one plugin: both exit 0 with one hash, nothing written beside the plugin at any poll, and the controls that show the
    # poll and the comparison can fail (the windowed engine's own copy is seen by the same poller where there is somewhere to open a window).
    bash tools/verify-headless-two-process.sh --exe "$hl" --windowed-exe "$tree/SupersonicEngine"

    # (3) The exit-code table of the programs and of `SupersonicEngine --headless`, read off real processes; and the table's own control.
    bash tools/verify-headless-exit-table.sh "$tree" --selftest
    bash tools/verify-headless-exit-table.sh "$tree" --engine

    # (4) The link check: no Vulkan loader, ALSA or window in the headless programs, four sub-checks with a control each. Linux only; NOT CHECKED elsewhere (77).
    local code=0
    bash tools/verify-headless-link.sh "$tree" || code=$?
    case "$code" in
        0)  ;;
        77) echo "headless: the link check is NOT CHECKED here (above). Everything else ran." ;;
        *)  return "$code" ;;
    esac
}

# corpus (HU17, C7): the windowed run against the headless one, line for line, and across the two. See the header.
check_corpus() {
    step "corpus: the windowed trace host against the headless one on one tree, and each recording replayed across the two modes"
    configure_and_build "$BUILD_ROOT/release" "SupersonicEngine" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DSUPERSONIC_WERROR=ON
    cmake --build "$BUILD_ROOT/release" --parallel "$JOBS" --target sim_trace_host sim_trace_headless GameScripts

    local tree="$BUILD_ROOT/release" args=()
    # The controls of the comparison first: they need no display, and a comparison that cannot tell two traces apart would read every line below as identical.
    bash tools/verify-sim-corpus.sh selftest-modes --host "$tree/tests/sim_trace_host" --headless-host "$tree/tests/sim_trace_headless"
    args=(modes --host "$tree/tests/sim_trace_host" --headless-host "$tree/tests/sim_trace_headless")
    # vp and asp: held equal on Linux, where the window is the size it was asked for; reported only elsewhere (a desktop's display scaling).
    local view="${SUPERSONIC_CORPUS_VIEW:-}"
    if [ -z "$view" ]; then if [ "$(uname -s)" = "Linux" ]; then view=equal; else view=report; fi; fi
    case "$view" in
        equal)  args+=(--view-must-match) ;;
        report) ;;
        *)      echo "SUPERSONIC_CORPUS_VIEW is '$view': equal or report" >&2; return 2 ;;
    esac
    if [ -n "${SUPERSONIC_CORPUS_BASE:-}" ]; then args+=(--base "$SUPERSONIC_CORPUS_BASE"); fi

    local code=0
    bash tools/verify-sim-corpus.sh "${args[@]}" || code=$?
    case "$code" in
        0)  ;;
        77) echo "corpus: NOT CHECKED, wholly or in part (above): the windowed half and the comparison did not run. This is not a pass."
            if [ "${SUPERSONIC_REQUIRE_DISPLAY:-}" = "1" ]; then
                echo "SUPERSONIC_REQUIRE_DISPLAY=1: a step that could not run is a failure, not a skip." >&2
                return 1
            fi ;;
        *)  return "$code" ;;
    esac
}

# net (S26, round 3): two processes over real UDP on 127.0.0.1 agree on every tick. See tools/verify-net-udp.sh for what is held and what controls it runs first.
check_net() {
    step "net: two processes of net_peer_host over real UDP agree on the hash of every tick (plain, which is also the lone host's trail, lossy behind a link that damaged datagrams, three players, and the control that must differ at its tick)"
    # The Release tree of `build` and `replay`: net_peer_host is built with the suites, and the sample plugin is copied beside it (the host loads it in place, as a game's would).
    configure_and_build "$BUILD_ROOT/release" "net_peer_host" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DSUPERSONIC_WERROR=ON
    cmake --build "$BUILD_ROOT/release" --parallel "$JOBS" --target net_peer_host GameScripts
    local code=0
    bash tools/verify-net-udp.sh --exe "$BUILD_ROOT/release/tests/net_peer_host" || code=$?
    case "$code" in
        0)  ;;
        77) echo "net: NOT CHECKED (above): no UDP socket could be opened on 127.0.0.1 here. This is not a pass."
            if [ "${SUPERSONIC_REQUIRE_NET:-}" = "1" ]; then
                echo "SUPERSONIC_REQUIRE_NET=1: a step that could not run is a failure, not a skip." >&2
                return 1
            fi ;;
        *)  return "$code" ;;
    esac
}

# ---------------------------------------------------------------------------
# terrain
# ---------------------------------------------------------------------------

check_terrain() {
    step "terrain: terrain_1025.scene and terrain_2049.scene over their generated maps run headless to the recorded hashes"
    configure_and_build "$BUILD_ROOT/release" "SupersonicHeadless" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DSUPERSONIC_WERROR=ON
    local exe="$BUILD_ROOT/release/SupersonicHeadless" code=0
    # The control first (a scene over another map must fail, and over the recorded one pass), then the recorded values.
    bash tools/verify-terrain-scenes.sh --selftest --exe "$exe" || code=$?
    if [ "$code" -eq 0 ]; then
        bash tools/verify-terrain-scenes.sh --exe "$exe" || code=$?
    fi
    case "$code" in
        0)  ;;
        77) echo "terrain: NOT CHECKED (above). This is not a pass." ;;
        *)  return "$code" ;;
    esac
}

# ---------------------------------------------------------------------------
# mingw
# ---------------------------------------------------------------------------

check_mingw() {
    step "mingw: a syntax-only check of the units with a Windows branch (NOT MSVC: nothing is linked and nothing runs)"
    local cxx="${SUPERSONIC_MINGW_CXX:-x86_64-w64-mingw32-g++}"
    if ! command -v "$cxx" >/dev/null 2>&1; then
        echo "mingw: NOT CHECKED - no $cxx (apt-get install g++-mingw-w64-x86-64). This is not a pass."
        if [ "${SUPERSONIC_REQUIRE_MINGW:-}" = "1" ]; then
            echo "SUPERSONIC_REQUIRE_MINGW=1: a step that could not run is a failure, not a skip." >&2
            return 1
        fi
        return 0
    fi
    # Configure only: the compile database gives each file its include path and definitions, and nothing is built.
    cmake -S . -B "$BUILD_ROOT/release" ${GENERATOR_ARGS[@]+"${GENERATOR_ARGS[@]}"} \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DSUPERSONIC_WERROR=ON
    local db="$BUILD_ROOT/release/compile_commands.json" code=0
    test -f "$db" || { echo "no compile_commands.json - the configure failed"; return 1; }
    JOBS="$JOBS" bash tools/verify-mingw-syntax.sh --db "$db" --selftest || code=$?
    if [ "$code" -eq 0 ]; then
        JOBS="$JOBS" bash tools/verify-mingw-syntax.sh --db "$db" || code=$?
    fi
    case "$code" in
        0)  ;;
        77) echo "mingw: NOT CHECKED (above). This is not a pass."
            if [ "${SUPERSONIC_REQUIRE_MINGW:-}" = "1" ]; then
                echo "SUPERSONIC_REQUIRE_MINGW=1: a step that could not run is a failure, not a skip." >&2
                return 1
            fi ;;
        *)  return "$code" ;;
    esac
}

# ---------------------------------------------------------------------------

usage() {
    # The header comment, from the title to the end of the usage list.
    awk 'NR>1 && /^set -euo pipefail/ {exit} NR>1 {sub(/^# ?/, ""); print}' "$SELF"
}

run() {
    local name="$1"
    case "$name" in
        docs)    check_docs ;;
        shaders) check_shaders ;;
        build)   check_build ;;
        options) check_options ;;
        asan)    check_asan ;;
        tsan)    check_tsan ;;
        tidy)    check_tidy ;;
        replay)  check_replay ;;
        headless) check_headless ;;
        corpus)  check_corpus ;;
        frames)  check_frames ;;
        package) check_package ;;
        device)  check_device ;;
        validation) check_validation ;;
        fixtures)   check_fixtures ;;
        speed)      check_speed ;;
        bench)      check_bench ;;
        net)        check_net ;;
        terrain)    check_terrain ;;
        mingw)      check_mingw ;;
        all)     local s; for s in docs shaders build options asan tsan tidy replay headless corpus frames package device validation fixtures speed bench net terrain mingw; do run "$s"; done ;;
        -h|--help|help) usage ;;
        *)       echo "unknown step: $name (try: docs shaders build options asan tsan tidy replay headless corpus frames package device validation fixtures speed bench net terrain mingw all)" >&2; return 2 ;;
    esac
}

# A flag of the shaders step, not a step of its own, and it may come before or after the step it is meant for.
steps=()
for requested in "$@"; do
    if [ "$requested" = "--any-compiler" ]; then
        ANY_COMPILER=1
    else
        steps+=("$requested")
    fi
done
set -- ${steps[@]+"${steps[@]}"}

if [ "$#" -eq 0 ]; then
    set -- docs shaders build
fi

# set -e does the stopping: every step is called plainly, never inside an `||` or
# an `if`, because either would switch -e off for the whole body of the step and
# let a failed cmake be followed by a build of whatever it left behind. The trap
# only says which step it was. Later steps are slower than earlier ones, and a
# failed docs check says nothing a long build would improve on.
current=""
trap 'rc=$?; for d in ${TEMP_DIRS[@]+"${TEMP_DIRS[@]}"}; do rm -rf "$d"; done; if [ "$rc" -ne 0 ]; then echo >&2; echo "check.sh: ${current:-startup} failed (exit $rc)." >&2; fi' EXIT

for requested in "$@"; do
    current="$requested"
    run "$requested"
done
