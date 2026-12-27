#!/usr/bin/env bash
#
# THE COMMAND LINE THAT PACKAGES A GAME, run for real (S33).
#
#   tools/verify-package.sh --exe <SupersonicEngine> [--work <folder>]
#
# Every case works in a scratch folder under build-check/ (or --work), on a copy of this checkout's assets, licences and LICENSE, never
# in the checkout itself. It needs the Vulkan loader for the binary to start, and no device or window but for the launch leg, which
# runs the packaged game from an empty folder (under xvfb-run when there is no display). The legs: the refusals (exit 2, nothing
# written), one package of MainScene (one JSON line, its file count the manifest's, licenses/ there), the same package again (byte
# for byte), the launch, and controls that must fail (no game.manifest, no assets/shaders, one byte changed). Then the same game with its
# assets in one pack (HU12, the preset key "Pack"): no loose assets/, the same headless state hash and the same picture as the loose
# package, with controls that must differ or fail (a frame later, and a pack with a changed byte in its header).
#
# Exit status: 0 held; 1 a failure or a CONTROL BROKEN; 2 a usage error; 77 the launch leg was NOT CHECKED (no display and no
# xvfb-run) and everything else held. SUPERSONIC_REQUIRE_DISPLAY=1 makes that a failure.

set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
EXE=""
WORK=""

while [ "$#" -gt 0 ]; do
    case "$1" in
        --exe) EXE="${2:?--exe needs a path}"; shift 2 ;;
        --work) WORK="${2:?--work needs a path}"; shift 2 ;;
        -h|--help) sed -n '2,/^set -uo pipefail/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done
[ -n "$EXE" ] || { echo "usage: tools/verify-package.sh --exe <SupersonicEngine> [--work <folder>]" >&2; exit 2; }
[ -x "$EXE" ] || { echo "no program at $EXE" >&2; exit 2; }
EXE="$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")"

if [ -z "$WORK" ]; then
    mkdir -p "$ROOT/build-check"
    WORK="$(mktemp -d "$ROOT/build-check/package.XXXXXX")"
    trap 'rm -rf "$WORK"' EXIT
else
    mkdir -p "$WORK"
fi
WORK="$(cd "$WORK" && pwd)"

failed=0
pass() { echo "held: $*"; }
fail() { echo "FAILED: $*"; failed=1; }

# ---------------------------------------------------------------------------------------------------------------------------
# --import-assets runs only on a command line that parses: a line with a word the program does not know writes nothing.

project="$WORK/import"
rm -rf "$project"
mkdir -p "$project/assets/textures"
cp "$ROOT/tests/fixtures/ui/pixel8.png" "$project/assets/textures/one.png"
( cd "$project" && timeout 120 "$EXE" --import-assets --bogus ) >"$WORK/import.out" 2>"$WORK/import.err"
status=$?
if [ "$status" -ne 1 ]; then
    fail "--import-assets --bogus exits $status, not 1"
elif [ -e "$project/assets/textures/one.png.meta" ]; then
    fail "--import-assets --bogus wrote a .meta"
elif ! grep -q -- "--bogus" "$WORK/import.err"; then
    fail "--import-assets --bogus does not name --bogus on stderr"
else
    pass "--import-assets --bogus is refused with 1, naming --bogus, and mints nothing"
fi
# The control: the same project, the line that parses, mints the .meta the case above looks for.
( cd "$project" && timeout 120 "$EXE" --import-assets ) >"$WORK/import2.out" 2>"$WORK/import2.err"
status=$?
if [ "$status" -ne 0 ] || [ ! -e "$project/assets/textures/one.png.meta" ]; then
    fail "CONTROL BROKEN: --import-assets alone exits $status and mints $(ls "$project/assets/textures" | tr '\n' ' ')"
else
    pass "control: --import-assets alone mints the .meta"
fi

# ---------------------------------------------------------------------------------------------------------------------------
# A scratch project: what this checkout packages, copied, so that a refusal that wrote anyway writes into the scratch folder.

game="$WORK/project"
rm -rf "$game"
mkdir -p "$game"
cp -R "$ROOT/assets" "$ROOT/licences" "$game/"
cp "$ROOT/LICENSE" "$ROOT/THIRD_PARTY_LICENSES.md" "$game/"
mkdir -p "$game/foreign"
echo "somebody's work" > "$game/foreign/notes.txt"
scene=assets/scenes/MainScene.scene

# Every name under a folder, and every file's hash.
state() { ( cd "$1" && find . -print | LC_ALL=C sort && find . -type f -print0 | LC_ALL=C sort -z | xargs -0 -r sha256sum ); }

# Runs the command in the scratch project: the status in $status, stdout in $WORK/cmd.out, stderr in $WORK/cmd.err.
command_line() {
    ( cd "$game" && timeout 300 "$EXE" "$@" ) >"$WORK/cmd.out" 2>"$WORK/cmd.err"
    status=$?
}

# A refusal: exit 2, one line that says ok false.
is_refusal() { [ "$status" -eq 2 ] && [ "$(wc -l < "$WORK/cmd.out")" -eq 1 ] && grep -q '^{"ok":false,' "$WORK/cmd.out"; }

before="$(state "$game")"
refused_line() {
    local what="$1"; shift
    command_line "$@"
    if ! is_refusal; then
        fail "$what: exit $status, stdout: $(head -c 300 "$WORK/cmd.out")"
    elif [ "$(state "$game")" != "$before" ]; then
        fail "$what: refused, and something was written"
    else
        pass "$what is refused with 2 and writes nothing"
    fi
}
refused_line "--package with another flag" --package d --frames 5
refused_line "--package with no folder" --package
refused_line "--package with no scene" --package d
refused_line "a folder inside assets/" --package assets/x --package-scene "$scene"
refused_line "a folder somebody else filled" --package foreign --package-scene "$scene"

# ---------------------------------------------------------------------------------------------------------------------------
# The package. Two folders with the same leaf name, since the default title is the folder's name.

first="$WORK/one/pkg"
second="$WORK/two/pkg"
command_line --package "$first" --package-scene "$scene"
if is_refusal; then fail "CONTROL BROKEN: a good line reads as a refusal"; fi
files="$(sed -n 's/^{"ok":true,.*,"files":\([0-9]*\),.*/\1/p' "$WORK/cmd.out")"
entries="$(grep -c '"Path":' "$first/package.manifest.json" 2>/dev/null)"
if [ "$status" -ne 0 ] || [ "$(wc -l < "$WORK/cmd.out")" -ne 1 ] || [ -z "$files" ]; then
    fail "packaging MainScene: exit $status, stdout: $(head -c 600 "$WORK/cmd.out"), stderr: $(head -c 600 "$WORK/cmd.err")"
elif [ "$files" != "$entries" ]; then
    fail "the line says $files files and package.manifest.json lists $entries"
elif [ ! -f "$first/licenses/index.tsv" ] || [ ! -f "$first/licenses/LICENSE" ]; then
    fail "the package holds no licenses/"
else
    pass "MainScene is packaged: one line, ok, $files files as the manifest lists, licenses/ among them"
fi

# Compared BEFORE either is launched: a run writes cache/ and its log into the folder.
same_packages() { cmp -s "$1/package.manifest.json" "$2/package.manifest.json" && [ "$(state "$1")" = "$(state "$2")" ]; }
command_line --package "$second" --package-scene "$scene"
if [ "$status" -ne 0 ]; then
    fail "packaging the same again: exit $status"
elif ! same_packages "$first" "$second"; then
    fail "two packages of one project differ: $(diff <(state "$first") <(state "$second") | head -5)"
else
    pass "a second package of the same project is byte for byte the first"
    cp -R "$second" "$WORK/flipped"
    printf 'X' | dd of="$WORK/flipped/$scene" bs=1 seek=0 conv=notrunc 2>/dev/null
    if same_packages "$first" "$WORK/flipped"; then
        fail "CONTROL BROKEN: a package with one byte changed compares equal"
    else
        pass "control: one changed byte is a difference"
    fi
fi

if [ "$failed" -ne 0 ]; then exit 1; fi

# ---------------------------------------------------------------------------------------------------------------------------
# The launch, from an empty folder: what a player does.

runner=()
if [ "$(uname -s)" = "Linux" ] && [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; then
    if ! command -v xvfb-run >/dev/null 2>&1; then
        echo "NOT CHECKED - no DISPLAY and no xvfb-run: the packaged game was not launched. This is not a pass."
        if [ "${SUPERSONIC_REQUIRE_DISPLAY:-}" = "1" ]; then exit 1; fi
        exit 77
    fi
    runner=(xvfb-run -a -s "-screen 0 1280x1024x24 -noreset")
fi

# Runs a package's program from an empty folder: the status in $status.
launch() {
    rm -rf "$WORK/empty" "$1/supersonic.log"
    mkdir -p "$WORK/empty"
    ( cd "$WORK/empty" && ${runner[@]+"${runner[@]}"} timeout 300 "$1/$(basename "$EXE")" --hidden --frames 5 --no-audio ) \
        >"$WORK/launch.out" 2>&1
    status=$?
}
ran_as_a_game() { grep -q "Running as a packaged game" "$1/supersonic.log" 2>/dev/null; }

launch "$first"
if [ "$status" -ne 0 ] || ! ran_as_a_game "$first"; then
    fail "the packaged game: exit $status, $(ran_as_a_game "$first" && echo "ran as a game" || echo "no packaged-game line"): $(tail -5 "$WORK/launch.out")"
else
    pass "the packaged game runs from an empty folder and says it is a packaged game"
fi

cp -R "$second" "$WORK/no-manifest"
rm -f "$WORK/no-manifest/game.manifest"
launch "$WORK/no-manifest"
if [ ! -s "$WORK/no-manifest/supersonic.log" ]; then
    fail "CONTROL BROKEN: the copy without game.manifest wrote no log to read (exit $status)"
elif ran_as_a_game "$WORK/no-manifest"; then
    fail "CONTROL BROKEN: a copy without game.manifest reads as a packaged game"
else
    pass "control: without game.manifest the log does not say a packaged game"
fi

cp -R "$second" "$WORK/no-shaders"
rm -rf "$WORK/no-shaders/assets/shaders"
launch "$WORK/no-shaders"
if [ "$status" -eq 0 ]; then
    fail "CONTROL BROKEN: a copy without assets/shaders exits 0"
elif ! grep -qE 'open shader|read shader file' "$WORK/launch.out" "$WORK/no-shaders/supersonic.log" 2>/dev/null; then
    # Any non-zero status would also come from a program that never started, which says nothing about the shaders.
    fail "CONTROL BROKEN: a copy without assets/shaders exits $status without naming a shader: $(tail -3 "$WORK/launch.out")"
else
    pass "control: without assets/shaders the game exits $status, naming a shader"
fi

if [ "$failed" -ne 0 ]; then exit 1; fi

# ---------------------------------------------------------------------------------------------------------------------------
# HU12: the same game, its assets in one pack. The preset is the default one plus "Pack", so that the two packages differ in nothing else.

cat > "$game/export_presets.json" <<'PRESETS'
{"Version": 1, "Presets": [{"Name": "Packed", "Output": "dist/packed", "StartupScene": "assets/scenes/MainScene.scene",
  "InputMap": "assets/input/default.inputmap", "Pack": "game.sspk"}]}
PRESETS
packed="$WORK/packed/pkg"
command_line --package "$packed" --preset Packed
program="$(basename "$EXE")"
if [ "$status" -ne 0 ] || is_refusal; then
    fail "packaging MainScene into a pack: exit $status, stdout: $(head -c 600 "$WORK/cmd.out"), stderr: $(head -c 600 "$WORK/cmd.err")"
    exit 1
fi
if [ ! -s "$packed/game.sspk" ] || [ -e "$packed/assets" ] || [ -e "$packed/cache" ] || ! grep -q '"Pack": "game.sspk"' "$packed/game.manifest"; then
    fail "the packed package: $(ls "$packed" | tr '\n' ' ')"
    exit 1
fi
pass "a packed package holds game.sspk, no loose assets/, and a manifest naming the pack"

# Runs a package's program from an empty folder with the given flags: the status in $status, the output in $WORK/run.out.
run_package() {
    local folder="$1"; shift
    rm -rf "$WORK/empty" "$folder/supersonic.log"
    mkdir -p "$WORK/empty"
    ( cd "$WORK/empty" && ${runner[@]+"${runner[@]}"} timeout 600 "$folder/$program" "$@" ) >"$WORK/run.out" 2>&1
    status=$?
}

# The state hash of a headless run of a package, or nothing when the run did not end as it should.
hash_of() {
    run_package "$1" --headless --frames "$2"
    [ "$status" -eq 0 ] || return 0
    # A Windows build writes CR LF to a redirected stream, and this pattern ends at the end of a line.
    tr -d '\r' < "$WORK/run.out" | sed -n 's/^\[Headless\] .* hash=\([0-9a-f]*\) result=ok$/\1/p'
}
loose_hash="$(hash_of "$first" 60)"
packed_hash="$(hash_of "$packed" 60)"
later_hash="$(hash_of "$first" 61)"
if [ -z "$loose_hash" ] || [ -z "$later_hash" ]; then
    fail "the loose package did not run headless: $(tail -5 "$WORK/run.out")"
elif [ "$packed_hash" != "$loose_hash" ]; then
    fail "the packed game's state hash is '$packed_hash', the loose one's '$loose_hash': $(tail -5 "$WORK/run.out")"
elif [ "$later_hash" = "$loose_hash" ]; then
    fail "CONTROL BROKEN: 61 frames have the state hash of 60"
else
    pass "the packed game reaches the loose game's state hash after 60 frames ($packed_hash), and 61 frames do not (control)"
fi

# The pictures. A packaged game's screenshot is the scene at the window's size.
picture_of() {
    local folder="$1" frames="$2" to="$3"
    rm -f "$to"
    run_package "$folder" --hidden --fixed-step --no-audio --frames "$frames" --window 640x360 --screenshot "$to"
}
picture_of "$first" 30 "$WORK/loose.png"; loose_status=$status
picture_of "$packed" 30 "$WORK/packed.png"; packed_status=$status
picture_of "$first" 31 "$WORK/later.png"
if [ "$loose_status" -ne 0 ] || [ "$(wc -c < "$WORK/loose.png" 2>/dev/null || echo 0)" -lt 20000 ]; then
    fail "the loose package drew no picture (exit $loose_status): $(tail -5 "$WORK/run.out")"
elif [ "$packed_status" -ne 0 ] || ! cmp -s "$WORK/loose.png" "$WORK/packed.png"; then
    fail "the packed game's picture is not the loose one's (exit $packed_status)"
elif cmp -s "$WORK/loose.png" "$WORK/later.png"; then
    fail "CONTROL BROKEN: a frame later draws the same picture"
else
    pass "the packed game draws the loose game's picture, byte for byte, and a frame later is a different one (control)"
fi

# A pack with a changed byte in its header must stop the game, saying why. The first byte is the header's magic. (A changed byte in a file's data is a failed read of that
# file only, found when it is read: test_assetio holds every flipped byte to its CRC.)
cp -R "$packed" "$WORK/bad-pack"
printf 'X' | dd of="$WORK/bad-pack/game.sspk" bs=1 seek=0 conv=notrunc 2>/dev/null
run_package "$WORK/bad-pack" --headless --frames 5
if [ "$status" -eq 0 ]; then
    fail "CONTROL BROKEN: a pack with its first byte changed still runs"
elif ! grep -q "pack cannot be opened" "$WORK/run.out"; then
    fail "the damaged pack stops the game without saying it is the pack: $(tail -5 "$WORK/run.out")"
else
    pass "control: with a byte of the pack's header changed the game stops (exit $status), saying the pack cannot be opened"
fi

if [ "$failed" -ne 0 ]; then exit 1; fi
exit 0
