#!/usr/bin/env bash
#
# THE TWO TERRAIN SCENES (S25), held.
#
#   tools/verify-terrain-scenes.sh --exe <SupersonicHeadless>
#   tools/verify-terrain-scenes.sh --selftest --exe <SupersonicHeadless>
#
# tests/fixtures/heightmap/terrain_1025.scene and terrain_2049.scene name a heightmap that is not committed (tools/make_heightmap.py makes it,
# the same bytes on every machine), and no suite reads either scene, so nothing stopped them rotting. This makes the two maps into
# heightmap_out/ (git-ignored), runs each scene through SupersonicHeadless for 240 frames and holds two recorded numbers for each: the content
# hash the generator reports for the map it wrote, and the state hash of the run's last frame (docs/planning/2026-12-21-s25-local-handoff.md, V3).
# The values are recorded ones: a difference is a finding about the generator, the engine's reading of the file or the physics, and never a value to
# move to make this pass.
#
# Exit 0: both scenes are as recorded. 1: one is not (the line says which). 2: usage. 77: NOT CHECKED, no Python 3 to make the maps.
# --selftest is the control, and runs instead of the check: the same scene over a map made with another seed, in a scratch folder, must FAIL,
# and over the recorded map there must pass (so the first failed for the map and not for the scratch folder).

set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

exe=""
selftest=0
while [ "$#" -gt 0 ]; do
    case "$1" in
        --exe) exe="${2:?--exe needs a path}"; shift 2 ;;
        --selftest) selftest=1; shift ;;
        -h|--help) echo "usage: tools/verify-terrain-scenes.sh [--selftest] --exe <SupersonicHeadless>"; exit 0 ;;
        *) echo "verify-terrain-scenes: unknown argument: $1" >&2; exit 2 ;;
    esac
done
[ -n "$exe" ] || { echo "verify-terrain-scenes: --exe <SupersonicHeadless> is required" >&2; exit 2; }
[ -x "$exe" ] || { echo "verify-terrain-scenes: $exe is not an executable (build the SupersonicHeadless target)" >&2; exit 2; }
exe="$(cd "$(dirname "$exe")" && pwd)/$(basename "$exe")"

python=""
for candidate in ${PYTHON:-python3 python}; do
    if command -v "$candidate" >/dev/null 2>&1 && "$candidate" -c 'import sys; sys.exit(0 if sys.version_info[0] == 3 else 1)' >/dev/null 2>&1; then
        python="$candidate"
        break
    fi
done
if [ -z "$python" ]; then
    echo "terrain: NOT CHECKED - no python3 (or a python that is 3) on PATH: tools/make_heightmap.py makes the maps. This is not a pass."
    exit 77
fi

# size, the content hash the generator prints for the map (seed 1), the hash of the headless run's last frame at 240 frames.
SIZES=(1025 2049)
CONTENT=(79db8e487acb0757 5f1bfddd89f85b91)
WORLD=(249cc6f88693a3e2 6cc115ad9ed469b6)

# make_map <folder> <size> <seed>: heightmap_out/hills<size>.png under <folder>; prints the generator's report.
make_map() {
    "$python" -I "$root/tools/make_heightmap.py" generate --size "$2" --seed "$3" --formats png16 --out "$1/heightmap_out/hills$2"
}

# run_scene <folder to run in> <size> <expected world hash>: one line, 0 or 1. The scene names its map relative to the folder it is run in.
run_scene() {
    local folder="$1" size="$2" want="$3" out code=0 line got
    out="$(cd "$folder" && "$exe" --scene "$root/tests/fixtures/heightmap/terrain_$size.scene" --frames 240 2>&1)" || code=$?
    # A Windows build writes CR LF to a redirected stream, and the test below ends at the end of a line.
    line="$(printf '%s\n' "$out" | tr -d '\r' | grep '^\[Headless\] scene=' | head -n 1 || true)"
    got="$(printf '%s\n' "$line" | sed -n 's/.* hash=\([0-9a-f]\{16\}\) .*/\1/p')"
    if [ "$code" -ne 0 ] || [ -z "$line" ]; then
        echo "  terrain_$size: the run failed (exit $code):"
        printf '%s\n' "$out" | tail -n 8 | sed 's/^/      /'
        return 1
    fi
    case "$line" in *" result=ok") ;; *) echo "  terrain_$size: the run did not end ok: $line"; return 1 ;; esac
    if [ "$got" != "$want" ]; then
        echo "  terrain_$size: hash $got, recorded $want: DIFFERENT"
        return 1
    fi
    echo "  terrain_$size: hash $got equal (240 frames)"
}

# Whether the generator's report for the recorded seed names the recorded content hash.
map_is_recorded() {   # <report> <size> <expected content hash>
    local got
    got="$(printf '%s\n' "$1" | sed -n 's/^content hash (16-bit) \([0-9a-f]\{16\}\),.*/\1/p')"
    if [ "$got" != "$3" ]; then
        echo "  hills$2: the generator made a map with content hash ${got:-(none)}, recorded $3: DIFFERENT (the generator or this Python)"
        return 1
    fi
    echo "  hills$2: content hash $got equal"
}

if [ "$selftest" -eq 1 ]; then
    scratch="$(mktemp -d "${TMPDIR:-/tmp}/verify-terrain-scenes.XXXXXX")"
    trap 'rm -rf "$scratch"' EXIT
    mkdir -p "$scratch/heightmap_out"
    make_map "$scratch" 1025 2 > "$scratch/other.txt"
    if map_is_recorded "$(cat "$scratch/other.txt")" 1025 "${CONTENT[0]}" > "$scratch/other.out" 2>&1; then
        echo "verify-terrain-scenes: CONTROL BROKEN: a map made with another seed has the recorded content hash" >&2
        exit 1
    fi
    echo "control held: a map made with another seed does not have the recorded content hash"
    code=0
    run_scene "$scratch" 1025 "${WORLD[0]}" > "$scratch/run.out" || code=$?
    if [ "$code" -eq 0 ] || ! grep -q DIFFERENT "$scratch/run.out"; then
        echo "verify-terrain-scenes: CONTROL BROKEN: terrain_1025 over another map passed, or failed for another reason:" >&2
        cat "$scratch/run.out" >&2
        exit 1
    fi
    echo "control held: terrain_1025 over that map fails:$(cat "$scratch/run.out")"
    make_map "$scratch" 1025 1 > /dev/null
    if ! run_scene "$scratch" 1025 "${WORLD[0]}" > "$scratch/right.out"; then
        echo "verify-terrain-scenes: CONTROL BROKEN: terrain_1025 over the recorded map in a scratch folder does not pass, so the failure above was not the map's:" >&2
        cat "$scratch/right.out" >&2
        exit 1
    fi
    echo "control held: the recorded map in the same folder passes:$(cat "$scratch/right.out")"
    exit 0
fi

echo "terrain: the recorded content hashes and headless hashes of the two heightmap scenes"
failed=0
for i in "${!SIZES[@]}"; do
    size="${SIZES[$i]}"
    report="$(make_map "$root" "$size" 1)"
    map_is_recorded "$report" "$size" "${CONTENT[$i]}" || failed=1
    run_scene "$root" "$size" "${WORLD[$i]}" || failed=1
done
if [ "$failed" -ne 0 ]; then
    echo "terrain: a recorded value moved. It is not to be re-recorded to pass: find out why (the generator, the file's reading, the physics)." >&2
    exit 1
fi
echo "terrain: terrain_1025 and terrain_2049 are as recorded"
