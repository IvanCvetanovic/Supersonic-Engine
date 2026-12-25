#!/usr/bin/env bash
#
# THE SIMULATION CORPUS (HU17, C0): runs the lines of tests/trace/corpus.txt through the trace host, keeps what each run
# produced, and compares one build's with another's.
#
# WHY IT EXISTS. HU17 moves the engine's tick loop out of SupersonicApp::Run into a driver, and its first half must change
# NOTHING. The pinned values do not show that: most of them never run the app's loop at all (kCanonical, the GCC pin and
# physics_bench call PhysicsSystem directly), and the replay checkpoints that do run it are blind to two things a driver can
# get silently wrong (the parent world-matrix cache physics reads, and the pose a final checkpoint hashes), because no pinned
# scene has a parented collider or an interpolated entity. So the proof is the OLD binary: before any src/ change this tool
# records, from the unmodified app, a trace of every tick and frame of a corpus of worlds (tests/sim_trace_host.cpp,
# tests/trace/), and every later commit must reproduce it, line for line. A trace that differs after a commit that meant to
# change nothing is a bug in the commit - or in the corpus, which then has to be proved by reading the old code. It is
# NEVER a value to re-record to get green.
#
#   tools/verify-sim-corpus.sh record   --host <sim_trace_host> [--out DIR [--replace]] [--only K1,K9] [--corpus FILE]
#       Runs every line twice down this one build, requires the two sets byte-identical (or the comparison means nothing,
#       and the tool stops), checks every pinned line's checkpoints against its pin, and keeps the first set in DIR
#       (default build-check/corpus-base) with a MANIFEST of md5 sums, the three FROZEN source files' md5 and the host's.
#       A DIR that already holds a kept set is replaced only with --replace, and only once the new set is made: a run that
#       fails leaves the old one where it was. A DIR that holds anything that is not a set is refused.
#   tools/verify-sim-corpus.sh compare  --base DIR --host <sim_trace_host> [--out DIR] [--only ...] [--once] [--files a,b]
#       Runs the set twice (repeatability first; --once runs it once) and compares with DIR: the trace, the recording file,
#       the exit status and the normalised stdout and stderr of every line. Names the first differing line of the first
#       differing file, and says how many lines and files it compared (a comparison of none fails). A pin that moved fails
#       here too. DIR must hold a MANIFEST. --files trace,recording.replay,exit is the form for ANOTHER machine: the
#       stdout and stderr name the device, the worker count and the audio device, which are the machine's.
#   tools/verify-sim-corpus.sh selftest --host <sim_trace_host> [--no-engine]
#       The tool's own controls: it prints CONTROL BROKEN and exits non-zero when a control cannot fail. --no-engine runs
#       only the controls that start no engine.
#   tools/verify-sim-corpus.sh normalise [--out DIR]    stdin to stdout as record and compare store it, for a look
#   tools/verify-sim-corpus.sh list
#
#   tools/verify-sim-corpus.sh modes    --host <sim_trace_host> --headless-host <sim_trace_headless> [--only ...] [--out DIR] [--base DIR] [--view-must-match] [--headless-only]
#       (HU17, C7) One corpus, two programs, ONE tree: every line run by the windowed trace host and by the headless one (the same observer on a SimulationHost), and
#       every trace column required equal except `vp` and `asp` (the viewport rectangle and the camera's aspect: a window publishes them from its own size, the host
#       from --window), which are compared and REPORTED SEPARATELY (equal is expected at equal --window; with --view-must-match a difference fails). K17, K19a-c and K20 are
#       windowed-only anchors: headless refuses them by design (exit 2, with its sentence, no tick run), and that refusal is what is asserted. Then each recording is replayed
#       ACROSS the modes in both directions (windowed record, headless replay; headless record, windowed replay) at the same --frames, with a corrupted last checkpoint that
#       must fail at its tick in each direction, and the `checkpoint` lines of the two recordings must be equal (the per-tick `view` lines may differ). A column that differs
#       other than vp and asp is a FINDING with its first differing line, never a value to adjust. --base DIR also compares the windowed set with the OLD binary's traces
#       (HU17's own commits use it; it is not a permanent gate: the first card that changes the tick on purpose makes the base stale) and the headless set with them on
#       trace, recording and exit. The headless half needs no display; the windowed half is NOT CHECKED without one (exit 77, after the headless half has run), and
#       --headless-only says so up front.
#   tools/verify-sim-corpus.sh selftest-modes --host <sim_trace_host> --headless-host <sim_trace_headless>
#       The controls of `modes`, which need no display: a trace that differs in a hash, a drawn pose, a pointer, a line or a column count must be a difference with its column named, one
#       that differs in vp or asp alone must be a REPORTED one (and a failure with --view-must-match), a changed checkpoint is a difference of the recordings and a changed view line is not, a
#       real run at another frame step is different, and the anchor check fails a line that ran, one refused without its sentence and one that ticked.
#
# WHAT A RUN IS. The host started as a PACKAGED GAME (copied beside a game.manifest, with the script plugin beside it),
# `--hidden --window 320x180`, from the repository root, under xvfb when there is no display. Stored per line: `trace`,
# `recording.replay` (when the line writes one), `exit`, `stdout` and `stderr` with the [Profiler] and [Gpu] blocks (wall
# time) removed, the run's own folder written as @DIR@ and the checkout's as @ROOT@ (the two substitutions: the engine says
# where its assets resolve from, so a base made in one checkout would differ in every line from a run in another), the
# pipeline cache's own state lines left out (`[PipelineCache] Reusing/Starting empty/Saved/Discarding`: cache/pipeline_cache.bin
# is git-ignored and a first run on a tree has none, which changed three lines of every line's stdout), and a CR at the end of a
# line dropped (a Windows host writes CRLF). `compare` does not read one number of the stored stdout and stderr: the
# gamepad scan's milliseconds (a clock reading, `canon_clock` below), on both sides; every other byte of them it does.
#
# EXIT STATUS. 0: every line ran, repeated, matched its pin and (for compare) its base. 1: a failure. 77: NOT CHECKED, never
# a pass: there is nowhere to open a window (SUPERSONIC_REQUIRE_DISPLAY is read by tools/check.sh, not by this tool: 77 is
# already the not-a-pass status), or a script the scene names did not resolve (`No script named '` in the output, or an `H` line
# of the trace with unresolved above 0: the run would have been of a world without the behaviour the line is for).

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
SELF="$ROOT/tools/verify-sim-corpus.sh"

# Every spelling of the checkout's path the engine can print: this shell's, and on Git Bash/MSYS (pwd -W) the Windows form with
# slashes and with backslashes. Newline separated, read by normalise through the environment.
ROOT_SPELLINGS="$ROOT"
if WROOT="$(pwd -W 2>/dev/null)" && [ -n "$WROOT" ] && [ "$WROOT" != "$ROOT" ]; then
    WSLASH="${WROOT//\\//}"     # every backslash a slash
    WBACK="${WSLASH//\//\\}"   # and every slash a backslash
    ROOT_SPELLINGS="$ROOT_SPELLINGS"$'\n'"$WSLASH"$'\n'"$WBACK"
fi
export ROOT_SPELLINGS

CORPUS="tests/trace/corpus.txt"
FROZEN_FILES=(tests/sim_trace_host.cpp tests/trace/TraceLayer.hpp tests/trace/Extras.hpp)
RUN_FILES=(trace recording.replay exit stdout stderr)
HOST=""
HEADLESS_HOST=""
VIEW_MUST_MATCH=0
HEADLESS_ONLY=0
RUN_MODE=""
BASE=""
OUT=""
ONLY=""
ONCE=0
FILES=""
NO_ENGINE=0
REPLACE=0
TMP_DIRS=()
PACKAGED_LINE="[GameRuntime] Running as a packaged game"

usage() { sed -n '2,/^set -euo pipefail/p' "$SELF" | sed '$d' | sed 's/^# \{0,1\}//'; }

die() { echo "$*" >&2; exit 1; }

md5_of() {
    if command -v md5sum >/dev/null 2>&1; then md5sum "$1" | cut -d' ' -f1
    elif command -v md5 >/dev/null 2>&1; then md5 -q "$1"
    else shasum "$1" | cut -d' ' -f1; fi
}

# The md5 of a file as it is in the repository, with the line endings of a checkout taken out: `* text=auto` gives a Windows
# checkout CRLF in the .cpp, .hpp and .txt files, and the md5 the base's MANIFEST names is of the LF bytes. (.gitattributes holds
# the frozen files and the corpus at eol=lf as well; this is for a checkout made before that, until it is renormalised.)
md5_lf() {
    if command -v md5sum >/dev/null 2>&1; then tr -d '\r' < "$1" | md5sum | cut -d' ' -f1
    elif command -v md5 >/dev/null 2>&1; then tr -d '\r' < "$1" | md5 -q
    else tr -d '\r' < "$1" | shasum | cut -d' ' -f1; fi
}

# A scratch folder that goes when the tool does, whichever way it ends. (A kept set and the .a/.b folders of a failed record
# are the evidence and stay; the packaged copy of the host and the selftest's work folder are not.)
# Sets NEW_TMP (not printed: a command substitution is a subshell, which cannot add to TMP_DIRS).
NEW_TMP=""
new_tmp() {
    NEW_TMP="$(mktemp -d "${TMPDIR:-/tmp}/sim-corpus-$1.XXXXXX")"
    TMP_DIRS+=("$NEW_TMP")
}
cleanup() { local dir; for dir in ${TMP_DIRS[@]+"${TMP_DIRS[@]}"}; do rm -rf "$dir"; done; }
trap cleanup EXIT

now_ms() {
    local t
    t="$(date +%s%N 2>/dev/null || true)"
    case "$t" in *N|"") echo $(( $(date +%s) * 1000 )) ;; *) echo $(( t / 1000000 )) ;; esac
}

# ---- the corpus file -------------------------------------------------------------------------------------------

corpus_lines() { grep -vE '^[[:space:]]*(#|$)' "$1"; }
line_id() { printf '%s\n' "$1" | awk '{print $1}'; }

# kv <line> <key> -> the value, or empty. read -ra, never an unquoted expansion: a value may be `interp:*`.
kv() {
    local words word
    read -ra words <<< "$1"
    for word in "${words[@]:1}"; do
        case "$word" in "$2="*) printf '%s' "${word#"$2="}"; return 0 ;; esac
    done
    return 0
}

# The ids of the corpus, in file order.
corpus_ids() { local line; while IFS= read -r line; do line_id "$line"; done < <(corpus_lines "$1"); }

# The lines to run, in file order: --only plus what they replay, transitively. An id that is not a line of the corpus, an empty
# name and a corpus with no line at all are refused: a selection of nothing would run nothing, compare nothing and say identical.
selected_ids() {
    local corpus="$1" id want="$ONLY" changed=1 all line dep name hint
    all="$(corpus_ids "$corpus")"
    [ -n "$all" ] || die "$corpus has no line to run"
    if [ -z "$want" ]; then printf '%s\n' "$all"; return 0; fi
    case "$want" in ,*|*,|*,,*) die "--only $want has an empty name" ;; esac   # read -ra drops a trailing empty field
    local names
    IFS=',' read -ra names <<< "$want"
    for name in "${names[@]}"; do
        if ! printf '%s\n' "$all" | grep -qxF "$name"; then
            hint="$(printf '%s\n' "$all" | grep -F "$name" | tr '\n' ' ' || true)"
            die "--only names $name, which is not a line of $corpus${hint:+ (did you mean: ${hint% }?)}; \`list\` shows the lines"
        fi
    done
    want=",$want,"
    while [ "$changed" -eq 1 ]; do
        changed=0
        while IFS= read -r line; do
            id="$(line_id "$line")"
            case "$want" in *",$id,"*)
                dep="$(kv "$line" replay)"
                case "$dep" in K*) case "$want" in *",$dep,"*) ;; *) want="$want$dep,"; changed=1 ;; esac ;; esac
            ;; esac
        done < <(corpus_lines "$corpus")
    done
    while IFS= read -r id; do
        case "$want" in *",$id,"*) printf '%s\n' "$id" ;; esac
    done <<< "$all"
}

line_of() { corpus_lines "$1" | awk -v id="$2" '$1 == id { print; exit }'; }

# ---- the display and the packaged host -------------------------------------------------------------------------------

ensure_display() {
    [ "$(uname -s)" = "Linux" ] || return 0
    [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ] || return 0
    if [ -n "${SUPERSONIC_CORPUS_UNDER_XVFB:-}" ]; then return 0; fi
    if command -v xvfb-run >/dev/null 2>&1; then
        echo "No DISPLAY: running under xvfb-run."
        SUPERSONIC_CORPUS_UNDER_XVFB=1 exec xvfb-run -a -s "-screen 0 1280x1024x24 -noreset" "$SELF" "${ORIGINAL_ARGS[@]}"
    fi
    echo "NOT CHECKED - there is nowhere to open a window (no DISPLAY and no xvfb-run). Install xvfb (and" >&2
    echo "mesa-vulkan-drivers for a software Vulkan device). This is not a pass." >&2
    exit 77
}

# A folder holding a COPY of the host, the shared libraries beside it (the script plugin), and a game.manifest, so the copy
# starts as a packaged game. A host built into <tree>/tests/ finds GameScripts in <tree>/, where it is written. `no-plugin`
# leaves the plugin out, which is what the selftest's NOT CHECKED control runs.
prepare_host() {
    local host="$1" dir="$2" mode="${3:-}" host_dir lib found=0
    rm -rf "$dir"; mkdir -p "$dir"
    host_dir="$(cd "$(dirname "$host")" && pwd)"
    cp "$host" "$dir/"
    if [ "$mode" != "no-plugin" ]; then
        for lib in "$host_dir"/*.so "$host_dir"/*.dll "$host_dir"/*.dylib; do
            [ -f "$lib" ] || continue
            cp "$lib" "$dir/"
            case "$(basename "$lib")" in GameScripts.*) found=1 ;; esac
        done
        if [ "$found" -eq 0 ]; then
            for lib in "$host_dir"/../GameScripts.so "$host_dir"/../GameScripts.dll "$host_dir"/../GameScripts.dylib; do
                [ -f "$lib" ] || continue
                cp "$lib" "$dir/"; found=1
            done
        fi
        [ "$found" -eq 1 ] || echo "note: no GameScripts beside $host: the scenes that need scripts will say NOT CHECKED." >&2
    fi
    printf '{"Game": true, "Title": "Supersonic corpus", "ScriptPlugin": true}\n' > "$dir/game.manifest"
    PACKAGED_HOST="$dir/$(basename "$host")"
}

# ---- one run -----------------------------------------------------------------------------------------------------------

# stdin to stdout as the tool stores it: without the wall-time rows (the [Profiler] and [Gpu] blocks: a header and its indented
# rows; and any line that ends "in N ms", which is what the pipeline and gamepad lines say), without the pipeline cache's own
# state lines (cache/pipeline_cache.bin is git-ignored and cwd-relative, so what it says - Reusing, Starting empty, Saved,
# Discarding - is the tree's history, not the engine's behaviour; its ERROR lines stay), with the run's own folder written
# @DIR@ and the checkout's @ROOT@ (the engine names the folder its assets resolve from), and a CR at the end of a line dropped.
# The two substitutions of the tool; run_line fails a run whose stored text still holds either of them or a state line.
normalise() {
    awk -v dir="$1" '
        BEGIN { n = split(ENVIRON["ROOT_SPELLINGS"], roots, "\n") }
        { sub(/\r$/, "") }
        /^\[Profiler\]/ || /^\[Gpu\]/ { skipping = 1; next }
        skipping && /^  / { next }
        / in [0-9.]+ ms[.]?$/ { skipping = 0; next }
        /^\[PipelineCache\] (Reusing |Starting empty|Saved |Discarding )/ { skipping = 0; next }
        { skipping = 0
          while (dir != "" && (i = index($0, dir)) > 0) $0 = substr($0, 1, i - 1) "@DIR@" substr($0, i + length(dir))
          for (k = 1; k <= n; k++) {
              if (roots[k] == "") continue
              while ((i = index($0, roots[k])) > 0) $0 = substr($0, 1, i - 1) "@ROOT@" substr($0, i + length(roots[k]))
          }
          print }'
}

recorded_pins() { grep -E '^checkpoint [0-9]+ ' "$1" | awk '{ printf "%s%s:%s", (NR > 1 ? "," : ""), $2, $3 }'; }

NOT_CHECKED=0
FAILED=0
note_fail() { echo "FAIL $*" >&2; FAILED=1; }
note_unchecked() { echo "NOT CHECKED $*" >&2; NOT_CHECKED=1; }

# run_line <corpus> <id> <set dir>
run_line() {
    local corpus="$1" id="$2" out="$3" line kdir scene step frames record replay corrupt extras args pin expect
    line="$(line_of "$corpus" "$id")"
    [ -n "$line" ] || die "no line $id in $corpus"
    kdir="$out/$id"; rm -rf "$kdir"; mkdir -p "$kdir"
    scene="$(kv "$line" scene)"; step="$(kv "$line" step)"; frames="$(kv "$line" frames)"
    record="$(kv "$line" record)"; replay="$(kv "$line" replay)"; corrupt="$(kv "$line" corrupt)"
    extras="$(kv "$line" extras)"; args="$(kv "$line" args)"; pin="$(kv "$line" pin)"; expect="$(kv "$line" exit)"

    local cmd=("$PACKAGED_HOST" --hidden --window 320x180 --frames "$frames")
    if [ "$step" = "default" ]; then cmd+=(--fixed-step); else cmd+=(--fixed-step "$step"); fi
    cmd+=(--scene "$scene")
    case "$record" in
        1) cmd+=(--record "$kdir/recording.replay") ;;
        # A path under a REGULAR FILE: the recording's Save creates missing parent folders (a folder that is merely not
        # there is written into), and cannot make one inside a file.
        @unwritable) : > "$kdir/blocker"; cmd+=(--record "$kdir/blocker/recording.replay") ;;
    esac
    case "$replay" in
        "") ;;
        @missing) cmd+=(--replay "$kdir/no-such-file.replay") ;;
        @garbage) printf 'this is not a recording\n' > "$kdir/input.replay"; cmd+=(--replay "$kdir/input.replay") ;;
        @empty)   printf 'SUPERSONICREPLAY 2\nscene %s\nstep 3c888889\nticks 0\nend 0\n' "$scene" > "$kdir/input.replay"
                  cmd+=(--replay "$kdir/input.replay") ;;
        K*)
            [ -f "$out/$replay/recording.replay" ] || die "$id replays $replay, which wrote no recording in $out"
            cp "$out/$replay/recording.replay" "$kdir/input.replay"
            if [ -n "$corrupt" ]; then
                local tick
                for tick in ${corrupt//,/ }; do
                    awk -v t="$tick" '$1 == "checkpoint" && $2 == t { print "checkpoint " t " deadbeefdeadbeef"; next } { print }' \
                        "$kdir/input.replay" > "$kdir/input.tmp" && mv "$kdir/input.tmp" "$kdir/input.replay"
                done
            fi
            cmd+=(--replay "$kdir/input.replay") ;;
    esac
    if [ -n "$args" ]; then
        local extra
        IFS=',' read -ra extra <<< "$args"
        cmd+=("${extra[@]}")
    fi

    local started code=0 stopper=()
    command -v timeout >/dev/null 2>&1 && stopper=(timeout 600)
    started="$(now_ms)"
    set +e
    SUPERSONIC_TRACE="$kdir/trace" SUPERSONIC_TRACE_EXTRAS="$extras" \
        ${stopper[@]+"${stopper[@]}"} "${cmd[@]}" > "$kdir/stdout.raw" 2> "$kdir/stderr.raw"
    code=$?
    set -e
    echo "$code" > "$kdir/exit"
    normalise "$kdir" < "$kdir/stdout.raw" > "$kdir/stdout"
    normalise "$kdir" < "$kdir/stderr.raw" > "$kdir/stderr"
    rm -f "$kdir/stdout.raw" "$kdir/stderr.raw"
    # What was stored must hold nothing of this checkout or this tree's cache, or the comparison would be of the place the run
    # was made and not of the engine; the normaliser is the one that should have taken it out, so say it is the normaliser.
    local spelling
    while IFS= read -r spelling; do
        [ -n "$spelling" ] || continue
        if grep -qF "$spelling" "$kdir/stdout" "$kdir/stderr"; then
            note_fail "$id: the stored text still names the checkout ($spelling): the normaliser missed a spelling of it"
        fi
    done <<< "$ROOT_SPELLINGS"
    if grep -qE '^\[PipelineCache\] (Reusing |Starting empty|Saved |Discarding )' "$kdir/stdout" "$kdir/stderr"; then
        note_fail "$id: the stored text still holds a pipeline-cache state line: the normaliser missed it"
    fi
    [ -f "$kdir/trace" ] || : > "$kdir/trace"
    local elapsed=$(( $(now_ms) - started ))
    printf '%s' "$elapsed" > "$kdir/ms"

    local verdict="ok"
    # (The one anchor refused by the headless host's own parser, K17, never gets as far as reading the manifest: its sentence and its exit status are what is asserted below. K19a to c
    # and K20 are refused AFTER the manifest is read and print the line, so they are held to it like every other line: a headless run that was not started as a packaged game is not one.)
    if ! grep -qF "$PACKAGED_LINE" "$kdir/stdout" && ! grep -qF "$PACKAGED_LINE" "$kdir/stderr" \
       && ! { [ "$RUN_MODE" = "headless" ] && refused_before_manifest "$id"; }; then
        # Only the stdout of an engine that read its manifest says so; the host must have started as a game.
        note_fail "$id: the log has no \"$PACKAGED_LINE\": the game.manifest beside the host was not read, so this is the editor-mode run"
        verdict="REFUSED"
    fi
    if grep -q "No script named '" "$kdir/stdout" "$kdir/stderr" 2>/dev/null; then
        note_unchecked "$id: a script the scene names is not registered (\"No script named '\"), so the behaviour the line is for was not run"
        verdict="NOT CHECKED"
    fi
    local unresolved
    unresolved="$(awk '$1 == "H" { for (i = 2; i <= NF; i++) if ($i ~ /^unresolved=/) { sub("unresolved=", "", $i); print $i } }' "$kdir/trace" | head -1)"
    if [ -n "$unresolved" ] && [ "$unresolved" -gt 0 ]; then
        note_unchecked "$id: the trace's H line says $unresolved script name(s) unresolved ($(grep '^H ' "$kdir/trace" | head -1)): the plugin is not beside the host"
        verdict="NOT CHECKED"
    fi
    if [ -z "$unresolved" ] && [ -s "$kdir/trace" ]; then
        note_fail "$id: the trace has no H line"; verdict="FAIL"
    fi
    if [ ! -s "$kdir/trace" ]; then
        # A run that never reached the observer. Legitimate for a line whose point is that the host does not get going.
        case "$verdict" in ok) verdict="no-trace" ;; esac
    fi
    # A windowed-only anchor run by the HEADLESS host (RUN_MODE=headless, `modes`): refused by design, so the designed exit status above does not apply and the
    # refusal is what is asserted. In every other run RUN_MODE is empty and this is the case it always was.
    if [ "$RUN_MODE" = "headless" ] && [ -n "$(headless_refusal "$id")" ]; then
        local anchor_problem
        if anchor_problem="$(anchor_verdict "$id" "$code" "$kdir/stdout" "$kdir/stderr" "$kdir/trace")"; then verdict="refused"; else note_fail "$anchor_problem"; verdict="FAIL"; fi
    else
    case "$expect" in
        zero)    [ "$code" -eq 0 ] || { note_fail "$id: exit $code, designed to be 0"; verdict="FAIL"; } ;;
        nonzero) [ "$code" -ne 0 ] || { note_fail "$id: exit 0, designed to be non-zero (a control that cannot fail)"; verdict="FAIL"; } ;;
    esac
    fi
    if [ -n "$pin" ]; then
        local actual=""
        [ -f "$kdir/recording.replay" ] && actual="$(recorded_pins "$kdir/recording.replay")"
        if [ "$actual" != "$pin" ]; then
            note_fail "$id: the checkpoints are not the pinned ones
        pinned: $pin
        actual: ${actual:-<no recording>}"
            verdict="FAIL"
        fi
    elif [ "$record" = "1" ] && [ -f "$kdir/recording.replay" ]; then
        echo "     note: $id records and has no pin; its checkpoints are $(recorded_pins "$kdir/recording.replay")"
    fi
    local lines
    lines="$(grep -c . "$kdir/trace" || true)"
    printf '  %-5s %-11s exit %-3s %5s trace line(s), %6s ms\n' "$id" "$verdict" "$code" "$lines" "$elapsed"
}

# run_set <corpus> <set dir>
run_set() {
    local corpus="$1" out="$2" id ids
    ids="$(selected_ids "$corpus")"   # not inside <( ): a refusal there would be lost and the loop would run nothing
    mkdir -p "$out"
    while IFS= read -r id; do
        run_line "$corpus" "$id" "$out"
    done <<< "$ids"
}

# ---- comparing two sets ------------------------------------------------------------------------------------------------

# The one number of the engine's own log that is a clock reading: "[Input] Gamepad scan done in N ms; no gamepad."
# (src/platform/InputPolling.cpp) is how long the first poll of the pad took, 0 on one run and 1 on the next. It is in the stored
# stdout of every line, and the normaliser above cannot drop it (it drops the lines that END in "ms"; this one ends in its
# verdict), so two correct runs of one unchanged build could read DIFFERENT (K20 once, K3 the next time). It is not taken out of
# what is STORED: a kept base is never re-made for the tool's convenience. compare reads it as `@MS@` on both sides, in stdout
# and stderr only (never the trace, the recording or the exit status), and everything else of the line - the words after the
# number, a gamepad that IS connected - is still compared.
canon_clock() { sed -E 's/(Gamepad scan done in )[0-9]+( ms; )/\1@MS@\2/' "$1"; }

# first_difference <base file> <new file>: the first line that differs, both versions.
first_difference() {
    awk -v a="$1" -v b="$2" '
        BEGIN {
            n = 0
            while ((getline x < a) > 0) { n++; A[n] = x }
            m = 0
            while ((getline y < b) > 0) { m++; B[m] = y }
            top = (n > m ? n : m)
            for (i = 1; i <= top; i++) {
                left = (i <= n ? A[i] : "<end of file>"); right = (i <= m ? B[i] : "<end of file>")
                if (left != right) { printf "line %d\n      base: %s\n       new: %s\n", i, left, right; exit }
            }
        }'
}

# compare_sets <base> <new> -> prints, returns 1 when anything differs, or when nothing was compared at all (a comparison of no
# line is not a comparison, and an empty folder, a wrong --only or a failed run would otherwise print "identical"). Sets
# COMPARED_LINES and COMPARED_FILES; the caller says them.
COMPARED_LINES=0
COMPARED_FILES=0
compare_sets() {
    local base="$1" new="$2" differs=0 id file kdir listed
    COMPARED_LINES=0; COMPARED_FILES=0
    listed="${FILES:-trace,recording.replay,exit,stdout,stderr}"
    for kdir in "$new"/K*; do
        [ -d "$kdir" ] || continue
        id="$(basename "$kdir")"
        if [ ! -d "$base/$id" ]; then echo "  $id: not in the base set" ; differs=1; continue; fi
        COMPARED_LINES=$((COMPARED_LINES + 1))
        for file in ${listed//,/ }; do
            if [ ! -e "$base/$id/$file" ] && [ ! -e "$new/$id/$file" ]; then continue; fi
            if [ ! -e "$base/$id/$file" ] || [ ! -e "$new/$id/$file" ]; then
                echo "  $id/$file: present in only one of the two sets ($( [ -e "$base/$id/$file" ] && echo base || echo new ) has it)"
                differs=1; continue
            fi
            COMPARED_FILES=$((COMPARED_FILES + 1))
            case "$file" in
                stdout|stderr)
                    if ! cmp -s <(canon_clock "$base/$id/$file") <(canon_clock "$new/$id/$file"); then
                        echo "  $id/$file differs, first at $(first_difference <(canon_clock "$base/$id/$file") <(canon_clock "$new/$id/$file"))"
                        differs=1
                    fi ;;
                *)
                    if ! cmp -s "$base/$id/$file" "$new/$id/$file"; then
                        echo "  $id/$file differs, first at $(first_difference "$base/$id/$file" "$new/$id/$file")"
                        differs=1
                    fi ;;
            esac
        done
    done
    if [ "$COMPARED_FILES" -eq 0 ]; then
        echo "  nothing was compared: no line of $new was found in $base with a file to compare. That is not identical, it is nothing."
        differs=1
    fi
    return "$differs"
}

frozen_report() {
    local f
    for f in "${FROZEN_FILES[@]}"; do printf 'frozen %s %s\n' "$(md5_lf "$f")" "$f"; done
    printf 'host %s %s\n' "$(md5_of "$HOST")" "$(basename "$HOST")"
    printf 'corpus %s %s\n' "$(md5_lf "$CORPUS")" "$CORPUS"
}

write_manifest() {
    local dir="$1" f
    { frozen_report; (cd "$dir" && find . -type f ! -name MANIFEST ! -name ms | sort | while read -r f; do printf 'file %s %s\n' "$(md5_of "$f")" "${f#./}"; done); } > "$dir/MANIFEST"
}

# ---- the folders the commands write ------------------------------------------------------------------------------------------

# abspath <path>: the path with its parent resolved (the path itself need not exist).
abspath() {
    local dir
    dir="$(cd "$(dirname "$1")" 2>/dev/null && pwd -P)" || { printf '%s' "$1"; return 0; }
    printf '%s/%s' "${dir%/}" "$(basename "$1")"
}

# A folder this tool made: nothing in it but the K<n> folders of a set and a MANIFEST (an empty one counts). Everything the commands
# delete is first shown to be one, because --out is typed by a person and `rm -rf` of a wrong one is not undone.
is_set_dir() {
    local entry name
    for entry in "$1"/* "$1"/.[!.]*; do
        [ -e "$entry" ] || continue
        name="$(basename "$entry")"
        case "$name" in
            MANIFEST) [ -f "$entry" ] || return 1 ;;
            K[0-9]*) [ -d "$entry" ] || return 1 ;;
            *) return 1 ;;
        esac
    done
    return 0
}

# may_replace <folder> <what> <allow a kept set: 0|1>: dies unless the folder is absent, or a set this tool made and (when it
# holds a MANIFEST, which is a set `record` kept, the evidence the next build is held to) the caller said so.
may_replace() {
    local dir="$1" what="$2" allow="$3"
    [ -e "$dir" ] || return 0
    [ -d "$dir" ] || die "refusing: $what $dir exists and is not a folder."
    is_set_dir "$dir" || die "refusing: $what $dir holds something that is not a set of this tool (only K<n> folders and a MANIFEST are), and the run would delete it. Name a folder that does not exist."
    if [ -f "$dir/MANIFEST" ] && [ "$allow" -ne 1 ]; then
        die "refusing: $what $dir holds a kept set (it has a MANIFEST), which a run would delete. Another --out, or (record only) --replace."
    fi
}

# not_inside <base> <out>: the base may not be the folder a run writes to, hold it, or sit inside it.
not_nested() {
    local base out
    base="$(abspath "$1")"; out="$(abspath "$2")"
    case "$base/" in "$out"/*) die "refusing: --base $1 is, or lies inside, --out $2, which the run would delete." ;; esac
    case "$out/" in "$base"/*) die "refusing: --out $2 lies inside --base $1, and would be written into the set it is compared with." ;; esac
}

# ---- the commands --------------------------------------------------------------------------------------------------------

cmd_record() {
    [ -n "$HOST" ] || die "record needs --host <sim_trace_host>"
    local out="${OUT:-build-check/corpus-base}" a b
    a="$out.a"; b="$out.b"
    # Everything that can be refused is refused first, before an engine starts and before anything is deleted.
    may_replace "$out" "--out" "$REPLACE"
    may_replace "$a" "the scratch folder" 1
    may_replace "$b" "the scratch folder" 1
    selected_ids "$CORPUS" > /dev/null
    ensure_display
    new_tmp pkg; prepare_host "$HOST" "$NEW_TMP/pkg"
    rm -rf "$a" "$b"
    echo "Run 1 of 2 (the repeatability of the build the base is made from):"; run_set "$CORPUS" "$a"
    echo "Run 2 of 2:"; run_set "$CORPUS" "$b"
    if [ "$FAILED" -ne 0 ]; then die "record: a line failed (above); nothing was kept."; fi
    if [ "$NOT_CHECKED" -ne 0 ]; then echo "record: NOT CHECKED, not a pass; nothing was kept." >&2; exit 77; fi
    echo "Repeatability, the two sets of this one build:"
    if ! compare_sets "$a" "$b"; then
        die "record: the two runs of ONE build differ, so a comparison with another build would mean nothing. Nothing was kept ($a, $b are the evidence)."
    fi
    echo "  every file of every line is byte-identical between the two runs ($COMPARED_LINES line(s), $COMPARED_FILES file(s))."
    # Only now is anything of the old set given up.
    rm -rf "$b" "$out"; mv "$a" "$out"
    write_manifest "$out"
    echo "Kept: $out ($(wc -l < "$out/MANIFEST") manifest line(s))"
    frozen_report
}

cmd_compare() {
    [ -n "$HOST" ] || die "compare needs --host <sim_trace_host>"
    [ -n "$BASE" ] && [ -d "$BASE" ] || die "compare needs --base <a set kept by record>"
    local out="${OUT:-build-check/corpus-new}" a b status=0 f recorded now base_lines
    a="$out.a"; b="$out.b"
    # A base with no MANIFEST was not made by `record`, and without one the frozen-file and corpus checks below cannot run:
    # a base is refused, never half-checked.
    [ -f "$BASE/MANIFEST" ] || die "compare: $BASE has no MANIFEST, so it is not a set kept by \`record\` and the frozen files and the corpus cannot be checked against it."
    not_nested "$BASE" "$out"
    may_replace "$out" "--out" 0
    may_replace "$a" "the scratch folder" 1
    may_replace "$b" "the scratch folder" 1
    selected_ids "$CORPUS" > /dev/null
    ensure_display
    new_tmp pkg; prepare_host "$HOST" "$NEW_TMP/pkg"
    # The frozen sources must be the ones the base was made with, or the base is stale by construction.
    for f in "${FROZEN_FILES[@]}"; do
        recorded="$(awk -v p="$f" '$1 == "frozen" && $3 == p { print $2 }' "$BASE/MANIFEST")"
        now="$(md5_lf "$f")"
        if [ "$recorded" != "$now" ]; then
            echo "FROZEN FILE CHANGED: $f is $now, the base was made with ${recorded:-<nothing>}. A change to a frozen file regenerates the base traces from the OLD tree built with the NEW file." >&2
            status=1
        fi
    done
    recorded="$(awk '$1 == "corpus" { print $2 }' "$BASE/MANIFEST")"
    [ "$recorded" = "$(md5_lf "$CORPUS")" ] || { echo "the corpus file is not the one the base was made with" >&2; status=1; }
    rm -rf "$a" "$b"
    echo "Run of this build:"; run_set "$CORPUS" "$a"
    if [ "$ONCE" -eq 0 ]; then
        echo "Second run of this build (repeatability first):"; run_set "$CORPUS" "$b"
        echo "Repeatability:"
        if compare_sets "$a" "$b"; then echo "  the two runs of this build are byte-identical ($COMPARED_LINES line(s), $COMPARED_FILES file(s))."; else
            echo "compare: this build does not reproduce ITSELF, so a comparison with the base means nothing." >&2; status=1
        fi
    fi
    echo "Against the base $BASE:"
    base_lines="$(find "$BASE" -mindepth 1 -maxdepth 1 -type d -name 'K*' | wc -l | tr -d ' ')"
    if compare_sets "$BASE" "$a"; then
        echo "  every file of every line is identical to the base ($COMPARED_LINES of its $base_lines line(s), $COMPARED_FILES file(s) compared${FILES:+, only: $FILES})."
    else
        echo "compare: DIFFERENT. A trace that differs after a commit that meant to change nothing is a bug in the commit, never a value to re-record." >&2
        status=1
    fi
    rm -rf "$out"; mv "$a" "$out"; rm -rf "$b"
    [ "$FAILED" -eq 0 ] || status=1
    [ "$status" -eq 0 ] || exit 1
    [ "$NOT_CHECKED" -eq 0 ] || exit 77
    echo "compare: identical."
}

# The tool's own controls. A gate that cannot fail is the failure this repository has shipped before, so each control is a
# thing the tool must REFUSE, and a control that does not refuse stops the run as CONTROL BROKEN.
cmd_selftest() {
    [ -n "$HOST" ] || die "selftest needs --host <sim_trace_host>"
    ensure_display
    local work set1 set2 broken=0 pkg out ok CONTROL6_NOT_RUN=0
    new_tmp selftest; work="$NEW_TMP"
    local k1 k4 k1corpus
    k1="$(line_of "$CORPUS" K1)"; k4="$(line_of "$CORPUS" K4)"
    [ -n "$k1" ] && [ -n "$k4" ] || die "the corpus has no K1 or K4"
    printf '%s\n' "$k1" > "$work/k1.txt"
    printf '%s\n%s\n' "$k1" "$k4" > "$work/k14.txt"
    local line

    broken_control() { echo "CONTROL BROKEN: $1" >&2; broken=1; }
    passed() { echo "  control held: $1"; }


    if [ "$NO_ENGINE" -eq 0 ]; then
        prepare_host "$HOST" "$work/pkg"
        echo "Control 1: two runs of K1 down the same build are byte-identical."
        run_set "$work/k1.txt" "$work/s1"; run_set "$work/k1.txt" "$work/s2"
        if compare_sets "$work/s1" "$work/s2" >/dev/null; then passed "K1 twice, identical"; else broken_control "K1 does not reproduce itself, so the tool cannot compare anything"; fi
        if [ "$FAILED" -ne 0 ] || [ "$NOT_CHECKED" -ne 0 ]; then broken_control "K1 itself failed or was NOT CHECKED"; fi

        echo "Control 2: a flipped hex digit, a deleted line and an empty trace each fail the comparison and name the line."
        cp -R "$work/s1" "$work/m1"
        # one hex digit flipped, on the first T line's hash
        awk 'BEGIN { done = 0 } !done && $1 == "T" { $4 = substr($4, 1, 15) (substr($4, 16, 1) == "0" ? "1" : "0"); done = 1 } { print }' "$work/s1/K1/trace" > "$work/m1/K1/trace"
        ok="$(compare_sets "$work/s1" "$work/m1" 2>&1 || true)"
        if compare_sets "$work/s1" "$work/m1" >/dev/null 2>&1; then broken_control "a flipped hex digit was not seen"; elif printf '%s' "$ok" | grep -q "K1/trace differs, first at line 2"; then passed "a flipped digit fails and names line 2"; else broken_control "a flipped digit failed but did not name the line: $ok"; fi
        sed '5d' "$work/s1/K1/trace" > "$work/m1/K1/trace"
        ok="$(compare_sets "$work/s1" "$work/m1" 2>&1 || true)"
        if compare_sets "$work/s1" "$work/m1" >/dev/null 2>&1; then broken_control "a deleted line was not seen"; elif printf '%s' "$ok" | grep -q "first at line 5"; then passed "a deleted line fails and names line 5"; else broken_control "a deleted line failed but did not name the line: $ok"; fi
        : > "$work/m1/K1/trace"
        ok="$(compare_sets "$work/s1" "$work/m1" 2>&1 || true)"
        if compare_sets "$work/s1" "$work/m1" >/dev/null 2>&1; then broken_control "an empty trace was not seen"; elif printf '%s' "$ok" | grep -q "first at line 1"; then passed "an empty trace fails"; else broken_control "an empty trace failed but did not name the line: $ok"; fi

        echo "Control 3: a changed stored exit status fails."
        cp "$work/s1/K1/trace" "$work/m1/K1/trace"
        echo 1 > "$work/m1/K1/exit"
        if compare_sets "$work/s1" "$work/m1" >/dev/null 2>&1; then broken_control "a changed exit status was not seen"; else passed "exit 0 against exit 1 fails"; fi

        echo "Control 4: a different frame step changes K1's F rows, and the interp:* extra changes them too."
        sed 's/step=default/step=0.04/; s/ record=1//; s/ pin=[^ ]*//' "$work/k1.txt" > "$work/k1-step.txt"
        FAILED=0; run_set "$work/k1-step.txt" "$work/s3"
        if cmp -s <(grep '^F ' "$work/s1/K1/trace") <(grep '^F ' "$work/s3/K1/trace"); then broken_control "--fixed-step 0.04 left K1's F rows as they were"; else passed "0.04 against 1/60 differs on the F rows"; fi
        sed 's/ pin=[^ ]*//; s/$/ extras=interp:*/' "$work/k1.txt" > "$work/k1-interp.txt"
        FAILED=0; run_set "$work/k1-interp.txt" "$work/s4"
        if cmp -s <(grep '^F ' "$work/s1/K1/trace") <(grep '^F ' "$work/s4/K1/trace"); then broken_control "the interp:* extra left K1's F rows as they were"; else passed "interp:* changes the F rows"; fi

        echo "Control 5: a K whose recorded checkpoints differ from its pin fails."
        sed 's/ pin=[^ ]*//; s/$/ pin=0:0000000000000000/' "$work/k1.txt" > "$work/k1-pin.txt"
        FAILED=0; run_set "$work/k1-pin.txt" "$work/s5" 2>/dev/null
        if [ "$FAILED" -eq 1 ]; then passed "a wrong pin fails"; else broken_control "a pin that K1 does not match did not fail the run"; fi
        FAILED=0

        echo "Control 6: a host with GameScripts hidden from beside it reports NOT CHECKED on TimeStutter, and never a pass."
        # The engine looks beside the executable first and then in build/Release/ and build/Debug/ of the WORKING DIRECTORY
        # (core/ScriptPluginPath.cpp, ScriptPluginPath), which here is the repository root: with a Visual Studio tree there the copy
        # without a plugin finds one anyway and the control's premise is gone. Said, not failed: control 6b holds the same
        # claim with no dependence on where a plugin may be.
        local fallback=""
        for line in "$ROOT"/build/Release/GameScripts.* "$ROOT"/build/Debug/GameScripts.*; do [ -e "$line" ] && fallback="$line"; done
        if [ -n "$fallback" ]; then
            echo "  control 6 NOT RUN: $fallback exists, and the engine falls back to it from this working directory, so a host with no plugin beside it still has one. Control 6b below holds the claim without it."
            CONTROL6_NOT_RUN=1
        else
            printf '%s\n' "$k4" | sed 's/ pin=[^ ]*//' > "$work/k4.txt"
            prepare_host "$HOST" "$work/pkg-noplugin" no-plugin 2>/dev/null
            local saved="$PACKAGED_HOST"
            PACKAGED_HOST="$work/pkg-noplugin/$(basename "$HOST")"
            NOT_CHECKED=0; FAILED=0
            run_set "$work/k4.txt" "$work/s6" >/dev/null 2>&1
            if [ "$NOT_CHECKED" -eq 1 ]; then passed "TimeStutter without its plugin is NOT CHECKED"; else broken_control "a plugin-less host passed TimeStutter"; fi
            NOT_CHECKED=0; FAILED=0
            PACKAGED_HOST="$saved"
        fi

        echo "Control 6b: a scene that names a script no plugin has is NOT CHECKED, wherever the plugin is."
        sed 's/"TimeStutterScript"/"NoSuchScriptOfTheCorpus"/' assets/scenes/TimeStutter.scene > "$work/missing-script.scene"
        if cmp -s assets/scenes/TimeStutter.scene "$work/missing-script.scene"; then broken_control "the scene copy for 6b changed nothing (TimeStutter.scene no longer names TimeStutterScript?)"; fi
        printf '%s\n' "$k4" | sed "s# pin=[^ ]*##; s#scene=[^ ]*#scene=$work/missing-script.scene#" > "$work/k4-missing.txt"
        NOT_CHECKED=0; FAILED=0
        run_set "$work/k4-missing.txt" "$work/s6b" >/dev/null 2>&1
        if [ "$NOT_CHECKED" -eq 1 ]; then passed "an unresolved script is NOT CHECKED"; else broken_control "a scene naming a script nobody registered passed"; fi
        NOT_CHECKED=0; FAILED=0
    fi

    # ---- controls 7 to 10 start no engine (selftest --no-engine runs only these) -----------------------------------------

    echo "Control 7: the stored text names no checkout and keeps no pipeline-cache state, and CRLF is LF."
    printf '%s\r\n%s\n%s\n%s\n%s\n%s\n%s\n' \
        "[SupersonicApp] No assets beside the executable; they resolve from $ROOT as the editor's do." \
        "[PipelineCache] Reusing 32 bytes from cache/pipeline_cache.bin." \
        "[PipelineCache] Starting empty; pipelines will compile from SPIR-V this run." \
        "[PipelineCache] Saved 32 bytes to cache/pipeline_cache.bin." \
        "[PipelineCache] Discarding cache/pipeline_cache.bin: it was made by another driver." \
        "[PipelineCache] Could not open cache/pipeline_cache.bin.tmp for writing." \
        "[Record] wrote $work/dir7/recording.replay" > "$work/in7.txt"
    printf '%s\n%s\n%s\n' \
        "[SupersonicApp] No assets beside the executable; they resolve from @ROOT@ as the editor's do." \
        "[PipelineCache] Could not open cache/pipeline_cache.bin.tmp for writing." \
        "[Record] wrote @DIR@/recording.replay" > "$work/want7.txt"
    normalise "$work/dir7" < "$work/in7.txt" > "$work/got7.txt" || true
    if cmp -s "$work/got7.txt" "$work/want7.txt"; then passed "the checkout is @ROOT@, the cache's state lines are gone, an ERROR of the cache stays, CRLF is LF"
    else broken_control "the normaliser left the checkout, the cache state or a CR in the text: $(diff "$work/want7.txt" "$work/got7.txt" | head -6 | tr '\n' '|')"; fi

    echo "Control 8: a comparison that compared nothing, or a request for a line the corpus does not have, is refused."
    mkdir -p "$work/empty-a" "$work/empty-b"
    if compare_sets "$work/empty-a" "$work/empty-b" >/dev/null 2>&1; then broken_control "two sets with no line in them compared as IDENTICAL"; else passed "two empty sets are not identical, they are nothing"; fi
    if ( ONLY=K99; selected_ids "$CORPUS" ) >/dev/null 2>&1; then broken_control "--only K99 (not a line of the corpus) selected nothing and said nothing"; else passed "--only K99 is refused"; fi
    if ( ONLY=K11; selected_ids "$CORPUS" ) >/dev/null 2>&1; then broken_control "--only K11 (the corpus has K11a to K11d) selected nothing and said nothing"; else passed "--only K11 is refused"; fi
    if ( ONLY="K1,"; selected_ids "$CORPUS" ) >/dev/null 2>&1; then broken_control "--only 'K1,' (an empty name) was accepted"; else passed "an empty name in --only is refused"; fi
    printf '# no lines\n\n' > "$work/no-lines.txt"
    if ( selected_ids "$work/no-lines.txt" ) >/dev/null 2>&1; then broken_control "a corpus with no line was accepted"; else passed "a corpus with no line is refused"; fi

    echo "Control 9: a --out that holds a kept set, a --base that is no kept set, and a --out that holds something else, are refused before anything is run or deleted."
    mkdir -p "$work/fakeset/K1" "$work/nomanifest/K1" "$work/stray"
    printf 'precious\n' > "$work/fakeset/MANIFEST"; : > "$work/stray/precious.txt"
    local tool=(env SUPERSONIC_CORPUS_UNDER_XVFB=1 bash "$SELF")
    ok="$("${tool[@]}" compare --base "$work/fakeset" --host "$HOST" --only K1 --once --out "$work/fakeset" 2>&1 || true)"
    if grep -qx precious "$work/fakeset/MANIFEST" 2>/dev/null && printf '%s' "$ok" | grep -q 'refusing'; then passed "compare with --out equal to --base is refused and the base is still there"
    else broken_control "compare with --out equal to --base did not refuse (the base's MANIFEST is $(grep -qx precious "$work/fakeset/MANIFEST" 2>/dev/null && echo kept || echo GONE OR REPLACED))"; mkdir -p "$work/fakeset/K1"; printf 'precious\n' > "$work/fakeset/MANIFEST"; fi
    ok="$("${tool[@]}" record --host "$HOST" --only K1 --out "$work/fakeset" 2>&1 || true)"
    if grep -qx precious "$work/fakeset/MANIFEST" 2>/dev/null && printf '%s' "$ok" | grep -q 'refusing'; then passed "record onto a kept set needs --replace, and the set is still there"
    else broken_control "record onto a kept set did not refuse (the kept set's MANIFEST is $(grep -qx precious "$work/fakeset/MANIFEST" 2>/dev/null && echo kept || echo GONE OR REPLACED))"; mkdir -p "$work/fakeset/K1"; printf 'precious\n' > "$work/fakeset/MANIFEST"; fi
    ok="$("${tool[@]}" compare --base "$work/fakeset" --host "$HOST" --only K1 --once --out "$work/stray" 2>&1 || true)"
    if [ -f "$work/stray/precious.txt" ] && printf '%s' "$ok" | grep -q 'refusing'; then passed "an --out that holds something that is not a set is refused and left alone"
    else broken_control "an --out holding a stray file was accepted (precious.txt $([ -f "$work/stray/precious.txt" ] && echo kept || echo DELETED))"; mkdir -p "$work/stray"; : > "$work/stray/precious.txt"; fi
    ok="$("${tool[@]}" compare --base "$work/nomanifest" --host "$HOST" --only K1 --once --out "$work/never" 2>&1 || true)"
    if printf '%s' "$ok" | grep -q 'MANIFEST' && [ ! -e "$work/never" ]; then passed "a base with no MANIFEST is refused, so the frozen-file and corpus checks cannot be skipped"
    else broken_control "a base with no MANIFEST was compared: $(printf '%s' "$ok" | tail -2 | tr '\n' '|')"; fi

    echo "Control 10: the frozen files' md5 does not depend on the checkout's line endings."
    if declare -F md5_lf >/dev/null 2>&1; then
        printf 'one\ntwo\n' > "$work/lf.txt"; printf 'one\r\ntwo\r\n' > "$work/crlf.txt"; printf 'one\ntwo!\n' > "$work/other.txt"
        if [ "$(md5_lf "$work/lf.txt")" = "$(md5_lf "$work/crlf.txt")" ] && [ "$(md5_lf "$work/lf.txt")" != "$(md5_lf "$work/other.txt")" ]; then passed "LF and CRLF copies agree, a changed file does not"
        else broken_control "md5_lf: LF against CRLF, or a changed file, read wrong"; fi
    else broken_control "there is no md5_lf: a CRLF checkout of a frozen file reads as a changed one"; fi

    if [ "$NO_ENGINE" -eq 0 ]; then
        echo "Control 11: record, then compare against what it kept, end to end: kept, identical, no scratch folder left, and one changed byte is DIFFERENT."
        local rec11="$work/rec11" t11="$work/tmp11" log11
        mkdir -p "$t11"
        if ! log11="$(TMPDIR="$t11" "${tool[@]}" record --host "$HOST" --only K1 --out "$rec11" 2>&1)"; then
            broken_control "record --only K1 failed: $(printf '%s' "$log11" | tail -3 | tr '\n' '|')"
        elif [ ! -f "$rec11/MANIFEST" ] || [ ! -f "$rec11/K1/trace" ]; then
            broken_control "record --only K1 kept no set"
        else
            if [ -n "$(ls -A "$t11")" ]; then broken_control "record left scratch folders behind: $(ls "$t11" | tr '\n' ' ')"; else passed "record --only K1 kept a set and left nothing in TMPDIR"; fi
            if log11="$(TMPDIR="$t11" "${tool[@]}" compare --base "$rec11" --host "$HOST" --only K1 --once --out "$work/new11" 2>&1)" \
                && printf '%s' "$log11" | grep -q 'compare: identical'; then passed "compare against the kept set is identical, and says how many lines and files it compared ($(printf '%s' "$log11" | grep -o '[0-9]* of its [0-9]* line(s), [0-9]* file(s)' | head -1))"
            else broken_control "compare against the set record just kept was not identical: $(printf '%s' "$log11" | tail -3 | tr '\n' '|')"; fi
            if [ -n "$(ls -A "$t11")" ]; then broken_control "compare left scratch folders behind: $(ls "$t11" | tr '\n' ' ')"; fi
            sed '5d' "$rec11/K1/trace" > "$rec11/K1/trace.cut" && mv "$rec11/K1/trace.cut" "$rec11/K1/trace"
            if log11="$(TMPDIR="$t11" "${tool[@]}" compare --base "$rec11" --host "$HOST" --only K1 --once --out "$work/new11b" 2>&1)"; then
                broken_control "compare against a base whose trace lost a line said identical"
            elif printf '%s' "$log11" | grep -q 'K1/trace differs'; then passed "a base with a line missing from its trace is DIFFERENT, exit 1"
            else broken_control "compare against an altered base failed but did not name the file: $(printf '%s' "$log11" | tail -3 | tr '\n' '|')"; fi
        fi
    fi

    echo "Control 12: compare does not read the one wall-clock number of the engine's own log (the gamepad scan's milliseconds), and reads everything else."
    # "[Input] Gamepad scan done in N ms; no gamepad." says how long the first poll of the pad took, 0 on one run and 1 on the
    # next. It was in 29 of 29 stored stdouts and made two correct runs read DIFFERENT (K20, then K3, in two runs of one
    # unchanged host); the normaliser drops lines that END in "ms", and this one ends in its verdict.
    local c12
    for c12 in a b c d e f g h; do mkdir -p "$work/c12$c12/K1"; printf '0\n' > "$work/c12$c12/K1/exit"; done
    clock_log() { printf '%s\n%s\n%s\n' "[Input] Looking for gamepads (the first poll)." "[Input] Gamepad scan done in $1 ms; $2" "[Engine] Clean exit."; }
    clock_log 0 "no gamepad." > "$work/c12a/K1/stdout";                     clock_log 0 "no gamepad." > "$work/c12a/K1/stderr"
    clock_log 17 "no gamepad." > "$work/c12b/K1/stdout";                    clock_log 123 "no gamepad." > "$work/c12b/K1/stderr"
    clock_log 0 "a gamepad is connected." > "$work/c12c/K1/stdout";         clock_log 0 "no gamepad." > "$work/c12c/K1/stderr"
    clock_log 0 "no gamepad." | sed 's/Clean exit/Clean exit!/' > "$work/c12d/K1/stdout"; clock_log 0 "no gamepad." > "$work/c12d/K1/stderr"
    printf 'F 1 Gamepad scan done in 0 ms; no gamepad.\n' > "$work/c12e/K1/trace"; clock_log 0 "no gamepad." > "$work/c12e/K1/stdout"
    printf 'F 1 Gamepad scan done in 17 ms; no gamepad.\n' > "$work/c12f/K1/trace"; clock_log 0 "no gamepad." > "$work/c12f/K1/stdout"
    clock_log 0 "no gamepad." > "$work/c12g/K1/stdout"; printf 'x' >> "$work/c12g/K1/stdout"      # the same, one byte more at the end
    clock_log 0 "no gamepad." > "$work/c12h/K1/stdout"
    if compare_sets "$work/c12a" "$work/c12b" >/dev/null 2>&1; then passed "stdout and stderr that differ only in the scan's milliseconds are identical"
    else broken_control "two stdouts that differ only in the gamepad scan's milliseconds (0 against 17, 0 against 123 in stderr) read DIFFERENT: a correct run can fail the comparison"; fi
    if compare_sets "$work/c12a" "$work/c12c" >/dev/null 2>&1; then broken_control "the words after the number (a gamepad is connected) were not compared"; else passed "the words after the number are still compared"; fi
    if compare_sets "$work/c12a" "$work/c12d" >/dev/null 2>&1; then broken_control "another line of the stdout changed and compare said identical"; else passed "another line of the stdout is still compared"; fi
    if compare_sets "$work/c12e" "$work/c12f" >/dev/null 2>&1; then broken_control "the number in a TRACE was not compared"; else passed "the number in a trace is compared as it is: only stdout and stderr are canonicalised"; fi
    if compare_sets "$work/c12g" "$work/c12h" >/dev/null 2>&1; then broken_control "one byte of difference at the end of a stdout was not seen"; else passed "a byte more at the end is still a difference"; fi

    if [ "$broken" -ne 0 ]; then echo "selftest: CONTROL BROKEN" >&2; exit 1; fi
    if [ "$CONTROL6_NOT_RUN" -eq 1 ]; then echo "selftest: every control that could run held (control 6 NOT RUN here: a plugin sits in build/Release or build/Debug; 6b held)."; exit 0; fi
    echo "selftest: every control held."
}

# ---- modes (HU17, C7): the windowed trace host and the headless one on ONE tree ---------------------------------------------------------------------

# The corpus lines a HEADLESS run refuses BY DESIGN, with the sentence of the refusal: the windowed-only anchors. A headless run has nothing to draw the physics debug
# view into (K17), reads an unreadable, garbage or empty recording as a refusal and not as an ordinary run that goes on (K19a to c), and probes that a record path
# can be written BEFORE it runs, where the app finds out at the end and logs it (K20). Exit 2 for each, no tick run, and these are the sentences.
headless_refusal() {   # <id> -> the sentence, or nothing when the line is not an anchor
    case "$1" in
        K17)       printf '%s' "--headless and --debug-draw cannot both be given" ;;
        K19a|K19b) printf '%s' "the replay file did not load" ;;
        K19c)      printf '%s' "the replay holds no recorded tick" ;;
        K20)       printf '%s' "the recording cannot be written" ;;
    esac
}

# The anchors the headless host's PARSER refuses, before any manifest is read (so the log has no "Running as a packaged game" line): K17 only. The others are refused by the host once it runs.
refused_before_manifest() { [ "$1" = "K17" ]; }

# anchor_verdict <id> <exit status> <stdout> <stderr> <trace>: prints what is wrong and returns 1, or returns 0. The three things a refusal is.
anchor_verdict() {
    local id="$1" code="$2" out="$3" err="$4" trace="$5" want
    want="$(headless_refusal "$id")"
    if [ "$code" -ne 2 ]; then echo "$id: a windowed-only anchor was not refused by the headless host: exit $code, designed to be 2 ($want)"; return 1; fi
    if ! grep -qF -- "$want" "$out" "$err" 2>/dev/null; then echo "$id: refused with exit 2, but not with the sentence '$want' (the refusal changed)"; return 1; fi
    if [ -s "$trace" ] && grep -qE '^[TF] ' "$trace"; then echo "$id: refused, and yet its trace holds tick or frame rows: a world that was refused ran"; return 1; fi
    return 0
}

# The columns of a trace row, by name, for the report: `T <frame> <tick> <hash16> <fixedDelta> <wm> <trk> <ev> <dial>`,
# `F <frame> <tick> <hash16> <alpha> <dropped> <heldTicks> <drawn> <emit> <ptr> <cur> <vp> <asp>`, `S <frame> <tick> <generation>`, `final <tick> <hash16>`, `H ...`.
# trace_report <windowed trace> <headless trace>: prints
#   ROWS <windowed> <headless>
#   OTHER <number of rows that differ in a column other than vp and asp, or in their shape; a different row count adds one>
#   OTHERFIRST <line> <columns>, then the two rows
#   VP <F rows whose vp differs> [first <line>: windowed <v> headless <v>]
#   ASP <F rows whose asp differs> [first ...]
trace_report() {
    awk -v A="$1" -v B="$2" '
    function name(type, k,   cn) {
        if (type == "T") { split("row frame tick hash16 fixedDelta wm trk ev dial", cn, " ") }
        else if (type == "F") { split("row frame tick hash16 alpha dropped heldTicks drawn emit ptr cur vp asp", cn, " ") }
        else if (type == "S") { split("row frame tick generation", cn, " ") }
        else if (type == "final") { split("row tick hash16", cn, " ") }
        else { return "field" k }
        return (k in cn) ? cn[k] : "field" k
    }
    BEGIN {
        n = 0; while ((getline x < A) > 0) { n++; L[n] = x }
        m = 0; while ((getline y < B) > 0) { m++; R[m] = y }
        print "ROWS " n " " m
        top = (n < m ? n : m); other = (n != m ? 1 : 0); vp = 0; asp = 0
        for (i = 1; i <= top; i++) {
            if (L[i] == R[i]) continue
            nl = split(L[i], a, " "); nr = split(R[i], b, " ")
            diff = ""
            if (a[1] != b[1] || nl != nr) diff = "shape"
            else for (k = 2; k <= nl; k++) if (a[k] != b[k]) {
                if (a[1] == "F" && k == 12) { vp++; if (!vpf) { vpf = i; vpw = a[k]; vph = b[k] } continue }
                if (a[1] == "F" && k == 13) { asp++; if (!aspf) { aspf = i; aspw = a[k]; asph = b[k] } continue }
                diff = diff (diff == "" ? "" : ",") name(a[1], k)
            }
            if (diff != "") { other++; if (!of) { of = i; od = diff; ow = L[i]; oh = R[i] } }
        }
        if (n != m && !of) { of = top + 1; od = "row count"; ow = (top + 1 <= n ? L[top + 1] : "<end of file>"); oh = (top + 1 <= m ? R[top + 1] : "<end of file>") }
        print "OTHER " other
        if (of) { print "OTHERFIRST " of " " od; print "  windowed: " ow; print "  headless: " oh }
        print "VP " vp (vpf ? " first line " vpf ": windowed " vpw " headless " vph : "")
        print "ASP " asp (aspf ? " first line " aspf ": windowed " aspw " headless " asph : "")
    }'
}

# rows_problem <rows of the windowed trace> <rows of the headless trace>: prints what is wrong and returns 1, or returns 0. A comparison of two EMPTY traces finds no
# difference in any column and would read `identical`: a TraceLayer that did not attach in both hosts, or a SUPERSONIC_TRACE path neither honoured, is exactly that, so a
# line `modes` compares must have rows on both sides (the anchors, which are refused before they tick, never come here).
rows_problem() {
    if [ "$1" -eq 0 ] && [ "$2" -eq 0 ]; then echo "both traces are EMPTY (0 rows each): nothing was compared, so no column can be said to agree"; return 1; fi
    if [ "$1" -eq 0 ]; then echo "the windowed trace is EMPTY and the headless one has $2 row(s)"; return 1; fi
    if [ "$2" -eq 0 ]; then echo "the headless trace is EMPTY and the windowed one has $1 row(s)"; return 1; fi
    return 0
}

# recording_report <windowed recording> <headless recording>: `checkpoint` lines and every line but the per-tick `t <n> view` ones must be equal (NONVIEW), and the
# view lines are compared apart (VIEW): a window publishes its rectangle and the host its virtual one, which the state hash does not read.
recording_report() {
    local a="$1" b="$2" nonview=0 view=0
    cmp -s <(grep -vE '^t [0-9]+ view ' "$a") <(grep -vE '^t [0-9]+ view ' "$b") || nonview=1
    cmp -s <(grep -E '^t [0-9]+ view ' "$a") <(grep -E '^t [0-9]+ view ' "$b") || view=1
    echo "NONVIEW $nonview"
    echo "VIEW $view"
    if [ "$nonview" -eq 1 ]; then echo "NONVIEWFIRST $(first_difference <(grep -vE '^t [0-9]+ view ' "$a") <(grep -vE '^t [0-9]+ view ' "$b") | tr '\n' ' ')"; fi
}

# The engine's own replay verdict lines, which the session prints the same way in both modes: `Replay reproduced N of M recorded tick(s) across K checkpoint(s).` and
# `... diverged at tick T: expected X, got Y.` (a headless run's own [Headless] result line is the host's, and is not compared).
verdict_lines() { cat "$@" 2>/dev/null | grep -E 'Replay reproduced|diverged at tick' | sed -E 's/^\[[A-Za-z]+\] //' | sort -u; }

windowed_state() {   # yes | xvfb | no
    if [ "$(uname -s)" != "Linux" ]; then echo yes; return 0; fi
    if [ -n "${DISPLAY:-}" ] || [ -n "${WAYLAND_DISPLAY:-}" ] || [ -n "${SUPERSONIC_CORPUS_UNDER_XVFB:-}" ]; then echo yes; return 0; fi
    if command -v xvfb-run >/dev/null 2>&1; then echo xvfb; else echo no; fi
}

# cross_run <packaged host> <corpus line> <replay file> <dir>: the line's world, replayed from a file the OTHER mode recorded. Sets CROSS_CODE; the output is in <dir>.
CROSS_CODE=0
cross_run() {
    local host="$1" line="$2" file="$3" dir="$4" scene step frames extras cmd stopper=()
    scene="$(kv "$line" scene)"; step="$(kv "$line" step)"; frames="$(kv "$line" frames)"; extras="$(kv "$line" extras)"
    cmd=("$host" --hidden --window 320x180 --frames "$frames")
    if [ "$step" = "default" ]; then cmd+=(--fixed-step); else cmd+=(--fixed-step "$step"); fi
    cmd+=(--scene "$scene" --replay "$file")
    mkdir -p "$dir"
    command -v timeout >/dev/null 2>&1 && stopper=(timeout 600)
    set +e
    SUPERSONIC_TRACE="" SUPERSONIC_TRACE_EXTRAS="$extras" ${stopper[@]+"${stopper[@]}"} "${cmd[@]}" > "$dir/stdout" 2> "$dir/stderr"
    CROSS_CODE=$?
    set -e
}

# corrupt_last <recording> <out>: the last checkpoint rewritten; prints its tick.
corrupt_last() {
    local tick
    tick="$(grep -E '^checkpoint [0-9]+ ' "$1" | tail -n 1 | awk '{print $2}')"
    awk -v t="$tick" '$1 == "checkpoint" && $2 == t { print "checkpoint " t " deadbeefdeadbeef"; next } { print }' "$1" > "$2"
    printf '%s' "$tick"
}

cmd_modes() {
    [ -n "$HOST" ] && [ -f "$HOST" ] || die "modes needs --host <sim_trace_host>"
    [ -n "$HEADLESS_HOST" ] && [ -f "$HEADLESS_HOST" ] || die "modes needs --headless-host <sim_trace_headless>"
    local out="${OUT:-build-check/corpus-modes}" wset hset h2set state differ=0 id ids line n
    wset="$out.windowed"; hset="$out.headless"; h2set="$out.headless-again"
    may_replace "$wset" "the windowed set" 1; may_replace "$hset" "the headless set" 1; may_replace "$h2set" "the scratch folder" 1
    [ -z "$BASE" ] || { [ -f "$BASE/MANIFEST" ] || die "modes: $BASE has no MANIFEST, so it is not a set kept by \`record\`"; not_nested "$BASE" "$wset"; not_nested "$BASE" "$hset"; }
    ids="$(selected_ids "$CORPUS")"

    state="$(windowed_state)"
    if [ "$HEADLESS_ONLY" -eq 1 ]; then state="skipped"; fi
    if [ "$state" = "xvfb" ]; then
        echo "No DISPLAY: running under xvfb-run."
        SUPERSONIC_CORPUS_UNDER_XVFB=1 exec xvfb-run -a -s "-screen 0 1280x1024x24 -noreset" "$SELF" "${ORIGINAL_ARGS[@]}"
    fi
    rm -rf "$wset" "$hset" "$h2set"

    # ---- the HEADLESS half: no display, no device ----------------------------------------------------------------------------------------------
    new_tmp hpkg; prepare_host "$HEADLESS_HOST" "$NEW_TMP/pkg"; local hpkg="$PACKAGED_HOST"
    echo "The headless half (sim_trace_headless; the anchors K17, K19a to c and K20 are refused by design, exit 2):"
    RUN_MODE=headless; PACKAGED_HOST="$hpkg"; run_set "$CORPUS" "$hset"
    echo "Again, for repeatability:"
    run_set "$CORPUS" "$h2set"
    RUN_MODE=""
    if [ "$FAILED" -ne 0 ]; then die "modes: a headless line failed (above)."; fi
    if [ "$NOT_CHECKED" -ne 0 ]; then echo "modes: NOT CHECKED (a headless line could not be judged, above), not a pass." >&2; exit 77; fi
    if compare_sets "$hset" "$h2set"; then echo "  the two headless runs are byte-identical ($COMPARED_LINES line(s), $COMPARED_FILES file(s))."; else
        echo "modes: the headless host does not reproduce ITSELF, so a comparison with anything means nothing." >&2; differ=1; fi
    rm -rf "$h2set"
    # against the old binary's traces (HU17's own commits only): the same world, the same columns, on every line a headless run can take
    if [ -n "$BASE" ]; then
        echo "The headless set against the base $BASE (trace, recording, exit of every line but the anchors):"
        local only_runnable="$out.headless-runnable"
        rm -rf "$only_runnable"; mkdir -p "$only_runnable"
        while IFS= read -r id; do [ -z "$(headless_refusal "$id")" ] && cp -R "$hset/$id" "$only_runnable/$id"; done <<< "$ids"
        local saved_files="$FILES"; FILES="trace,recording.replay,exit"
        if compare_sets "$BASE" "$only_runnable"; then echo "  every file of every line is identical to the base ($COMPARED_LINES line(s), $COMPARED_FILES file(s), only: $FILES)."
        else echo "modes: the headless set differs from the old binary's traces (above)." >&2; differ=1; fi
        FILES="$saved_files"; rm -rf "$only_runnable"
    fi

    # ---- the WINDOWED half ---------------------------------------------------------------------------------------------------------------------
    if [ "$state" != "yes" ]; then
        echo "modes: the headless half passed. The windowed half and the comparison are NOT CHECKED: $( [ "$state" = skipped ] && echo '--headless-only was given' || echo 'there is nowhere to open a window (no DISPLAY and no xvfb-run)'). This is not a pass." >&2
        [ "$differ" -eq 0 ] || exit 1
        exit 77
    fi
    new_tmp wpkg; prepare_host "$HOST" "$NEW_TMP/pkg"; local wpkg="$PACKAGED_HOST"
    echo "The windowed half (sim_trace_host as a packaged game, one run):"
    RUN_MODE=""; PACKAGED_HOST="$wpkg"; run_set "$CORPUS" "$wset"
    if [ "$FAILED" -ne 0 ]; then die "modes: a windowed line failed (above)."; fi
    if [ "$NOT_CHECKED" -ne 0 ]; then echo "modes: NOT CHECKED (a windowed line could not be judged, above), not a pass." >&2; exit 77; fi
    if [ -n "$BASE" ]; then
        echo "The windowed set against the base $BASE:"
        if compare_sets "$BASE" "$wset"; then echo "  every file of every line is identical to the base ($COMPARED_LINES line(s), $COMPARED_FILES file(s))."
        else echo "modes: the windowed set differs from the old binary's traces (above)." >&2; differ=1; fi
    fi

    echo "Windowed against headless, line by line (every trace column but vp and asp; the recording's checkpoints; the exit status; the replay's own verdict lines):"
    local vp_rows=0 vp_lines=0 asp_rows=0 asp_lines=0 compared=0 anchors=0 f_rows=0 rpt wcode hcode first
    while IFS= read -r id; do
        if [ -n "$(headless_refusal "$id")" ]; then
            anchors=$((anchors + 1))
            printf '  %-5s anchor      refused by the headless host as designed (exit 2, "%s"); windowed exit %s\n' "$id" "$(headless_refusal "$id")" "$(cat "$wset/$id/exit")"
            continue
        fi
        compared=$((compared + 1))
        rpt="$(trace_report "$wset/$id/trace" "$hset/$id/trace")"
        wcode="$(cat "$wset/$id/exit")"; hcode="$(cat "$hset/$id/exit")"
        local status="identical" problems=""
        local other vp asp
        other="$(printf '%s\n' "$rpt" | awk '$1 == "OTHER" { print $2 }')"
        vp="$(printf '%s\n' "$rpt" | awk '$1 == "VP" { print $2 }')"; asp="$(printf '%s\n' "$rpt" | awk '$1 == "ASP" { print $2 }')"
        local wrows hrows rp
        wrows="$(printf '%s\n' "$rpt" | awk '$1 == "ROWS" { print $2 }')"; hrows="$(printf '%s\n' "$rpt" | awk '$1 == "ROWS" { print $3 }')"
        if ! rp="$(rows_problem "$wrows" "$hrows")"; then status="DIFFERENT"; problems="$problems
      $rp"; fi
        f_rows=$(( f_rows + $(grep -c '^F ' "$hset/$id/trace" || true) ))
        if [ "$other" -ne 0 ]; then status="DIFFERENT"; problems="$problems
      a trace column other than vp and asp differs in $other row(s), the first: $(printf '%s\n' "$rpt" | sed -n '/^OTHERFIRST/,/^  headless/p' | sed 's/^OTHERFIRST /line /')"; fi
        if [ "$vp" -ne 0 ]; then vp_lines=$((vp_lines + 1)); vp_rows=$((vp_rows + vp)); [ "$status" = identical ] && status="vp/asp"; fi
        if [ "$asp" -ne 0 ]; then asp_lines=$((asp_lines + 1)); asp_rows=$((asp_rows + asp)); [ "$status" = identical ] && status="vp/asp"; fi
        if [ "$wcode" != "$hcode" ]; then status="DIFFERENT"; problems="$problems
      the exit status differs: windowed $wcode, headless $hcode"; fi
        if [ -f "$wset/$id/recording.replay" ] || [ -f "$hset/$id/recording.replay" ]; then
            if [ ! -f "$wset/$id/recording.replay" ] || [ ! -f "$hset/$id/recording.replay" ]; then status="DIFFERENT"; problems="$problems
      only one of the two modes wrote a recording"
            else
                local rr; rr="$(recording_report "$wset/$id/recording.replay" "$hset/$id/recording.replay")"
                if [ "$(printf '%s\n' "$rr" | awk '$1 == "NONVIEW" { print $2 }')" -ne 0 ]; then status="DIFFERENT"; problems="$problems
      the recordings differ in a line other than the per-tick view lines: $(printf '%s\n' "$rr" | sed -n 's/^NONVIEWFIRST //p')"; fi
                if ! cmp -s <(grep ^checkpoint "$wset/$id/recording.replay") <(grep ^checkpoint "$hset/$id/recording.replay"); then status="DIFFERENT"; problems="$problems
      the recordings' checkpoint lines differ"; fi
            fi
        fi
        if [ -n "$(kv "$(line_of "$CORPUS" "$id")" replay)" ]; then
            if [ "$(verdict_lines "$wset/$id/stdout" "$wset/$id/stderr")" != "$(verdict_lines "$hset/$id/stdout" "$hset/$id/stderr")" ]; then status="DIFFERENT"; problems="$problems
      the replay's own verdict lines differ: windowed [$(verdict_lines "$wset/$id/stdout" "$wset/$id/stderr" | tr '\n' '|')] headless [$(verdict_lines "$hset/$id/stdout" "$hset/$id/stderr" | tr '\n' '|')]"; fi
        fi
        n="$(printf '%s\n' "$rpt" | awk '$1 == "ROWS" { print $2 }')"
        printf '  %-5s %-11s %5s trace row(s), exit %s and %s%s\n' "$id" "$status" "$n" "$wcode" "$hcode" "$problems"
        [ "$status" = DIFFERENT ] && differ=1
    done <<< "$ids"
    echo "  $compared line(s) compared, $anchors anchor(s) asserted as refused."
    if [ "$compared" -gt 0 ] && [ "$f_rows" -eq 0 ]; then echo "modes: no line compared has an F row, so vp and asp were compared in none." >&2; differ=1; fi
    echo "vp and asp (the viewport rectangle and the camera's aspect, compared apart): $(
        if [ "$f_rows" -eq 0 ]; then echo "NOT COMPARED (no F row in any line)"
        elif [ "$vp_rows" -eq 0 ] && [ "$asp_rows" -eq 0 ]; then echo "EQUAL in every one of the $f_rows F row(s) of every line, at equal --window"
        else echo "DIFFERENT: vp in $vp_rows F row(s) of $vp_lines line(s), asp in $asp_rows of $asp_lines (a window publishes its own rectangle where the host publishes --window's; recorded, never hidden)"; fi)"
    if [ "$vp_rows" -ne 0 ] || [ "$asp_rows" -ne 0 ]; then
        # (collected and cut with sed, which reads to the end: a `| head` closes the pipe under the loop and `pipefail` makes the whole tool exit 141, SIGPIPE, instead of what it found)
        local k shown=""
        for k in $(printf '%s\n' "$ids"); do
            [ -z "$(headless_refusal "$k")" ] || continue
            shown="$shown$(printf '%s\n' "$(trace_report "$wset/$k/trace" "$hset/$k/trace")" | awk -v k="$k" '$1 == "VP" && $2 > 0 { print "  " k ": vp " substr($0, 4) } $1 == "ASP" && $2 > 0 { print "  " k ": asp " substr($0, 5) }')"$'\n'
        done
        printf '%s' "$shown" | sed -n '1,8p'
        [ "$(printf '%s' "$shown" | grep -c .)" -le 8 ] || echo "  (and $(( $(printf '%s' "$shown" | grep -c .) - 8 )) more)"
        view_gate "$vp_rows" "$asp_rows" "$VIEW_MUST_MATCH" || { echo "modes: --view-must-match, and vp or asp differ." >&2; differ=1; }
    fi

    # ---- ACROSS the modes: record in one, replay in the other, both directions -------------------------------------------------------------------
    echo "Across the modes (a recording made by one replayed by the other at the same --frames, and the same file with its last checkpoint corrupted, which must fail at that tick):"
    local crossed=0 cdir
    new_tmp cross; cdir="$NEW_TMP"
    while IFS= read -r id; do
        line="$(line_of "$CORPUS" "$id")"
        [ "$(kv "$line" record)" = "1" ] || continue
        crossed=$((crossed + 1))
        local wrec="$wset/$id/recording.replay" hrec="$hset/$id/recording.replay" ticks verdict="held" notes="" tick bad
        if [ ! -f "$wrec" ] || [ ! -f "$hrec" ]; then echo "  $id: a recording was not written ($wrec, $hrec)" >&2; differ=1; continue; fi
        ticks="$(awk '$1 == "ticks" { print $2; exit }' "$hrec")"
        # headless replay of the windowed recording, and the windowed replay of the headless one
        cross_run "$hpkg" "$line" "$wrec" "$cdir/$id-h-of-w"
        if [ "$CROSS_CODE" -ne 0 ] || ! grep -q "Replay reproduced $ticks of $ticks recorded" "$cdir/$id-h-of-w/stdout" "$cdir/$id-h-of-w/stderr" 2>/dev/null; then verdict="FAIL"; notes="$notes
      the headless replay of the windowed recording did not reproduce $ticks of $ticks (exit $CROSS_CODE)"; fi
        cross_run "$wpkg" "$line" "$hrec" "$cdir/$id-w-of-h"
        if [ "$CROSS_CODE" -ne 0 ] || ! grep -q "Replay reproduced $ticks of $ticks recorded" "$cdir/$id-w-of-h/stdout" "$cdir/$id-w-of-h/stderr" 2>/dev/null; then verdict="FAIL"; notes="$notes
      the windowed replay of the headless recording did not reproduce $ticks of $ticks (exit $CROSS_CODE)"; fi
        # the controls: the last checkpoint corrupted must be caught, at that tick, in each direction
        tick="$(corrupt_last "$wrec" "$cdir/$id-w-bad.replay")"
        cross_run "$hpkg" "$line" "$cdir/$id-w-bad.replay" "$cdir/$id-h-of-w-bad"
        if [ "$CROSS_CODE" -eq 0 ] || ! grep -qE "diverged at tick $tick([^0-9]|\$)" "$cdir/$id-h-of-w-bad/stdout" "$cdir/$id-h-of-w-bad/stderr" 2>/dev/null; then verdict="FAIL"; notes="$notes
      CONTROL: the windowed recording with its last checkpoint (tick $tick) corrupted was not caught by the headless replay at that tick (exit $CROSS_CODE)"; fi
        tick="$(corrupt_last "$hrec" "$cdir/$id-h-bad.replay")"
        cross_run "$wpkg" "$line" "$cdir/$id-h-bad.replay" "$cdir/$id-w-of-h-bad"
        if [ "$CROSS_CODE" -eq 0 ] || ! grep -qE "diverged at tick $tick([^0-9]|\$)" "$cdir/$id-w-of-h-bad/stdout" "$cdir/$id-w-of-h-bad/stderr" 2>/dev/null; then verdict="FAIL"; notes="$notes
      CONTROL: the headless recording with its last checkpoint (tick $tick) corrupted was not caught by the windowed replay at that tick (exit $CROSS_CODE)"; fi
        bad=""; cmp -s "$wrec" "$hrec" && bad="the two recordings are byte-identical" || bad="the two recordings differ in per-tick view lines only"
        printf '  %-5s %-5s reproduced both ways (%s of %s ticks), both corrupted controls caught; %s%s\n' "$id" "$verdict" "$ticks" "$ticks" "$bad" "$notes"
        [ "$verdict" = held ] || differ=1
    done <<< "$ids"
    echo "  $crossed recording(s) replayed across the modes in both directions."
    if [ "$crossed" -eq 0 ]; then echo "modes: no line of the selection records, so nothing was replayed across the modes." >&2; differ=1; fi

    if [ "$differ" -ne 0 ]; then
        echo "modes: DIFFERENT (above). A column that differs between the windowed run and the headless one, other than vp and asp, is a FINDING: report the first differing line; never adjust a host, a trace or a value." >&2
        exit 1
    fi
    echo "modes: identical (every trace column but vp and asp, every recording's checkpoints, every exit status), the anchors refused, and every recording reproduced across the modes."
}

# The decision `modes` takes on the viewport rectangle and the camera's aspect: a difference is REPORTED (and the run goes on) unless --view-must-match, then it fails.
view_gate() {   # <vp rows that differ> <asp rows that differ> <must match: 0|1> -> 0 passes, 1 fails
    if [ "$1" -eq 0 ] && [ "$2" -eq 0 ]; then return 0; fi
    [ "$3" -eq 1 ] && return 1
    return 0
}

# The controls of `modes`. A comparison that cannot tell two traces apart is the failure this repository has shipped before, so each thing `modes` relies on is shown to FAIL
# on a trace made to differ in exactly that way: every column of a T and an F row by name, the row count, a run that really is another run, vp and asp as REPORTED differences,
# the recordings' checkpoints against their view lines, and the three things a refusal is. They need the headless host only: no display, no device.
cmd_selftest_modes() {
    [ -n "$HEADLESS_HOST" ] && [ -f "$HEADLESS_HOST" ] || die "selftest-modes needs --headless-host <sim_trace_headless>"
    local work broken=0 k1 col k name rpt
    new_tmp selftest-modes; work="$NEW_TMP"
    k1="$(line_of "$CORPUS" K1)"; [ -n "$k1" ] || die "the corpus has no K1"
    printf '%s\n' "$k1" > "$work/k1.txt"
    broken_control() { echo "CONTROL BROKEN: $1" >&2; broken=1; }
    passed() { echo "  control held: $1"; }
    prepare_host "$HEADLESS_HOST" "$work/pkg"
    RUN_MODE=headless; PACKAGED_HOST="$work/pkg/$(basename "$HEADLESS_HOST")"
    run_set "$work/k1.txt" "$work/s1" >/dev/null; run_set "$work/k1.txt" "$work/s2" >/dev/null
    RUN_MODE=""
    if [ "$FAILED" -ne 0 ] || [ "$NOT_CHECKED" -ne 0 ]; then broken_control "K1 itself failed or was NOT CHECKED through the headless host"; fi
    local tr="$work/s1/K1/trace" tr2="$work/s2/K1/trace"
    [ -s "$tr" ] || { broken_control "the headless K1 wrote no trace"; echo "selftest-modes: CONTROL BROKEN" >&2; exit 1; }
    field_of() { printf '%s\n' "$1" | awk -v key="$2" '$1 == key { $1 = ""; sub(/^ /, ""); print; exit }'; }

    echo "Control 1: two traces of one run are identical in every column, vp and asp included."
    rpt="$(trace_report "$tr" "$tr2")"
    if [ "$(field_of "$rpt" OTHER)" = "0" ] && [ "$(field_of "$rpt" VP | awk '{print $1}')" = "0" ] && [ "$(field_of "$rpt" ASP | awk '{print $1}')" = "0" ]; then passed "K1 twice: OTHER 0, VP 0, ASP 0 over $(field_of "$rpt" ROWS | awk '{print $1}') rows"
    else broken_control "two traces of one run read as different: $rpt"; fi

    echo "Control 2: a difference in ANY ONE column of a T row or an F row, other than vp and asp, is a difference, and names that column."
    local type names first=0
    for type in T F; do
        if [ "$type" = T ]; then names=(frame tick hash16 fixedDelta wm trk ev dial); else names=(frame tick hash16 alpha dropped heldTicks drawn emit ptr cur); fi
        k=2
        for col in "${names[@]}"; do
            awk -v type="$type" -v k="$k" 'BEGIN { seen = 0 } $1 == type && ++seen == 3 { $k = $k "x" } { print }' "$tr" > "$work/m.trace"
            rpt="$(trace_report "$tr" "$work/m.trace")"
            if [ "$(field_of "$rpt" OTHER)" = "0" ]; then broken_control "a changed $type column '$col' (field $k) was NOT seen"
            elif ! printf '%s\n' "$rpt" | grep -q "^OTHERFIRST [0-9]* $col\$"; then broken_control "a changed $type column '$col' was seen but not named: $(field_of "$rpt" OTHERFIRST)"
            else first=$((first + 1)); fi
            k=$((k + 1))
        done
    done
    [ "$broken" -eq 0 ] && passed "each of the $first columns (8 of T, 10 of F) fails the comparison by name when it alone differs"

    echo "Control 3: vp alone and asp alone are REPORTED differences, not failures of any other column; --view-must-match turns them into a failure."
    awk 'BEGIN { seen = 0 } $1 == "F" && ++seen == 5 { $12 = $12 "x" } { print }' "$tr" > "$work/vp.trace"
    awk 'BEGIN { seen = 0 } $1 == "F" && ++seen == 7 { $13 = $13 "x" } { print }' "$tr" > "$work/asp.trace"
    rpt="$(trace_report "$tr" "$work/vp.trace")"
    if [ "$(field_of "$rpt" OTHER)" = "0" ] && [ "$(field_of "$rpt" VP | awk '{print $1}')" = "1" ] && [ "$(field_of "$rpt" ASP | awk '{print $1}')" = "0" ]; then passed "a vp that differs in one F row is VP 1, OTHER 0 ($(field_of "$rpt" VP | cut -c1-70)...)"
    else broken_control "a vp-only difference was not reported as exactly that: $rpt"; fi
    rpt="$(trace_report "$tr" "$work/asp.trace")"
    if [ "$(field_of "$rpt" OTHER)" = "0" ] && [ "$(field_of "$rpt" ASP | awk '{print $1}')" = "1" ] && [ "$(field_of "$rpt" VP | awk '{print $1}')" = "0" ]; then passed "an asp that differs in one F row is ASP 1, OTHER 0"
    else broken_control "an asp-only difference was not reported as exactly that: $rpt"; fi
    if view_gate 1 0 0 && view_gate 0 3 0 && view_gate 0 0 1 && ! view_gate 1 0 1 && ! view_gate 0 3 1; then passed "a vp or asp difference passes (reported) and fails with --view-must-match; none passes either way"
    else broken_control "view_gate does not report without --view-must-match and fail with it"; fi

    echo "Control 4: a deleted row, a row of another shape and an empty trace are differences."
    sed '9d' "$tr" > "$work/short.trace"
    rpt="$(trace_report "$tr" "$work/short.trace")"
    if [ "$(field_of "$rpt" OTHER)" != "0" ]; then passed "a trace with a row deleted differs ($(field_of "$rpt" OTHERFIRST))"; else broken_control "a trace with a deleted row read as equal"; fi
    : > "$work/empty.trace"
    rpt="$(trace_report "$tr" "$work/empty.trace")"
    if [ "$(field_of "$rpt" OTHER)" != "0" ]; then passed "an empty trace differs from a full one"; else broken_control "an empty trace read as equal to a full one"; fi
    : > "$work/empty2.trace"
    rpt="$(trace_report "$work/empty.trace" "$work/empty2.trace")"
    if [ "$(field_of "$rpt" ROWS)" = "0 0" ] && [ "$(field_of "$rpt" OTHER)" = "0" ]; then
        # the report alone reads two empty traces as equal, which is why `modes` asks rows_problem as well: it must refuse them, and a full trace against an empty one either way
        if rows_problem 0 0 >/dev/null || rows_problem 0 5 >/dev/null || rows_problem 5 0 >/dev/null || ! rows_problem 5 5 >/dev/null; then broken_control "rows_problem accepted an empty trace or refused two traces with rows"
        else passed "two EMPTY traces report no difference (ROWS 0 0, OTHER 0) and are refused all the same: a trace without rows compares nothing"; fi
    else broken_control "two empty traces did not read as ROWS 0 0 and OTHER 0, so the control for rows_problem does not stand on what it describes: $rpt"; fi
    awk 'BEGIN { seen = 0 } $1 == "T" && ++seen == 2 { print $0 " extra"; next } { print }' "$tr" > "$work/shape.trace"
    rpt="$(trace_report "$tr" "$work/shape.trace")"
    if printf '%s\n' "$rpt" | grep -q '^OTHERFIRST [0-9]* shape$'; then passed "a row with another number of columns differs, as a shape"; else broken_control "a row of another shape was not reported as one: $rpt"; fi

    echo "Control 5: a run that really is another run (K1 at a frame step of 0.04) is a difference in the columns that depend on the step."
    sed 's/step=default/step=0.04/; s/ record=1//; s/ pin=[^ ]*//' "$work/k1.txt" > "$work/k1-step.txt"
    RUN_MODE=headless; PACKAGED_HOST="$work/pkg/$(basename "$HEADLESS_HOST")"; FAILED=0; run_set "$work/k1-step.txt" "$work/s3" >/dev/null; RUN_MODE=""
    rpt="$(trace_report "$tr" "$work/s3/K1/trace")"
    if [ "$(field_of "$rpt" OTHER)" != "0" ]; then passed "K1 at 0.04 against K1 at 1/60: $(field_of "$rpt" OTHER) rows differ, the first in $(field_of "$rpt" OTHERFIRST | awk '{print $2}')"; else broken_control "K1 at another frame step read as the same trace"; fi

    echo "Control 6: the recordings: a changed checkpoint is a difference, a changed per-tick view line is not."
    local rec="$work/s1/K1/recording.replay"
    [ -f "$rec" ] || broken_control "the headless K1 wrote no recording"
    # The view lines are the HOST's to write, and a host that never publishes its view writes none (which would leave nothing to change here and let the control break
    # for the wrong reason): the control writes its own, into a copy of the recording with the host's removed.
    with_views() {   # <recording> <first view's rectangle> <out>
        grep -vE '^t [0-9]+ view ' "$1" | awk -v v="$2" '{ lines[NR] = $0 } END { for (i = 1; i < NR; i++) print lines[i]; print "t 1 view " v; print "t 61 view " v; print lines[NR] }' > "$3"
    }
    with_views "$rec" "00000000,00000000,43a00000,43340000,1" "$work/view-a.replay"
    with_views "$rec" "41200000,42ce0000,449d8000,4417c000,0" "$work/view-b.replay"
    awk '$1 == "checkpoint" && $2 == 60 { print "checkpoint 60 deadbeefdeadbeef"; next } { print }' "$work/view-a.replay" > "$work/cp.replay"
    if [ "$(recording_report "$work/view-a.replay" "$work/cp.replay" | awk '$1 == "NONVIEW" { print $2 }')" = "1" ]; then passed "a rewritten checkpoint is a NONVIEW difference"; else broken_control "a rewritten checkpoint was not a difference of the recordings"; fi
    rpt="$(recording_report "$work/view-a.replay" "$work/view-b.replay")"
    if [ "$(printf '%s\n' "$rpt" | awk '$1 == "NONVIEW" { print $2 }')" = "0" ] && [ "$(printf '%s\n' "$rpt" | awk '$1 == "VIEW" { print $2 }')" = "1" ]; then passed "a changed view line is a VIEW difference and not a NONVIEW one"; else broken_control "a changed view line was not reported as exactly that: $rpt"; fi
    rpt="$(recording_report "$work/view-a.replay" "$work/view-a.replay")"
    if [ "$(printf '%s\n' "$rpt" | awk '$1 == "NONVIEW" { print $2 }')" = "0" ] && [ "$(printf '%s\n' "$rpt" | awk '$1 == "VIEW" { print $2 }')" = "0" ]; then passed "a recording against itself differs in nothing"; else broken_control "a recording against itself read as different: $rpt"; fi

    echo "Control 7: the anchors: a line that RAN, a refusal with another sentence and a refusal that ticked each fail; a refusal with its sentence and no tick passes."
    printf 'the replay holds no recorded tick: x\n' > "$work/a.err"; : > "$work/a.out"; : > "$work/a.trace"
    printf 'T 1 1 0123456789abcdef 3c888889 1 2 3 4\n' > "$work/a-ticked.trace"
    if anchor_verdict K19c 2 "$work/a.out" "$work/a.err" "$work/a.trace" >/dev/null; then passed "exit 2, its sentence and no tick row: a refusal"; else broken_control "a proper refusal was failed"; fi
    if anchor_verdict K19c 0 "$work/a.out" "$work/a.err" "$work/a.trace" >/dev/null; then broken_control "an anchor that EXITED 0 (it ran) passed"; else passed "an anchor that exited 0 fails"; fi
    if anchor_verdict K19a 2 "$work/a.out" "$work/a.err" "$work/a.trace" >/dev/null; then broken_control "a refusal with another line's sentence passed"; else passed "a refusal without its own sentence fails"; fi
    if anchor_verdict K19c 2 "$work/a.out" "$work/a.err" "$work/a-ticked.trace" >/dev/null; then broken_control "a refusal whose trace holds a tick row passed"; else passed "a refusal that ticked fails"; fi
    if anchor_verdict K19c 1 "$work/a.out" "$work/a.err" "$work/a.trace" >/dev/null; then broken_control "exit 1 was taken for a refusal (the status of a refusal is 2)"; else passed "exit 1 is not a refusal"; fi
    if [ -n "$(headless_refusal K1)" ] || [ -n "$(headless_refusal K11a)" ] || [ -z "$(headless_refusal K17)" ] || [ -z "$(headless_refusal K20)" ]; then broken_control "the anchor table lists a line it should not or misses one"; else passed "K1 and K11a are not anchors; K17 and K20 are"; fi

    echo "Control 7b: a headless anchor other than K17 is held to the packaged-game line; K17, refused by the parser, is not."
    printf '%s\n%s\n' "$(line_of "$CORPUS" K17)" "$(line_of "$CORPUS" K19c)" > "$work/anchors.txt"
    mkdir -p "$work/standin"
    printf '#!/bin/sh\necho "the replay holds no recorded tick: stand-in" >&2\nexit 2\n' > "$work/standin/k19c-host"
    printf '#!/bin/sh\necho "--headless and --debug-draw cannot both be given" >&2\nexit 2\n' > "$work/standin/k17-host"
    printf '#!/bin/sh\necho "%s"\necho "the replay holds no recorded tick: stand-in" >&2\nexit 2\n' "$PACKAGED_LINE" > "$work/standin/k19c-packaged-host"
    chmod +x "$work/standin/"*
    RUN_MODE=headless
    FAILED=0; PACKAGED_HOST="$work/standin/k17-host"; run_line "$work/anchors.txt" K17 "$work/anchor-runs" >/dev/null 2>&1; k17_failed=$FAILED
    FAILED=0; PACKAGED_HOST="$work/standin/k19c-host"; run_line "$work/anchors.txt" K19c "$work/anchor-runs" >/dev/null 2>&1; k19c_failed=$FAILED
    FAILED=0; PACKAGED_HOST="$work/standin/k19c-packaged-host"; run_line "$work/anchors.txt" K19c "$work/anchor-runs" >/dev/null 2>&1; k19c_packaged_failed=$FAILED
    RUN_MODE=""; FAILED=0
    if [ "$k17_failed" -eq 0 ]; then passed "K17 refused by the parser, with no packaged-game line, is accepted"; else broken_control "K17's refusal was failed for lacking a line its parser never reaches"; fi
    if [ "$k19c_failed" -eq 1 ]; then passed "K19c refused with no packaged-game line fails: the host was not started as a game"; else broken_control "K19c with no packaged-game line was accepted: the exemption covers more than K17"; fi
    if [ "$k19c_packaged_failed" -eq 0 ]; then passed "K19c refused with its sentence and the packaged-game line passes"; else broken_control "a proper K19c refusal was failed"; fi

    echo "Control 8: the replay's own verdict lines are read, and a different verdict differs."
    printf '[Replay] Replay reproduced 180 of 180 recorded tick(s) across 4 checkpoint(s).\n' > "$work/v1.txt"
    printf 'Replay reproduced 180 of 180 recorded tick(s) across 4 checkpoint(s).\n' > "$work/v2.txt"
    printf '[Replay] diverged at tick 60: expected 1, got 2.\n' > "$work/v3.txt"
    if [ "$(verdict_lines "$work/v1.txt")" = "$(verdict_lines "$work/v2.txt")" ] && [ "$(verdict_lines "$work/v1.txt")" != "$(verdict_lines "$work/v3.txt")" ] && [ -n "$(verdict_lines "$work/v3.txt")" ]; then passed "a bracketed and a bare verdict line agree, a divergence differs"; else broken_control "verdict_lines does not tell a reproduction from a divergence"; fi

    if [ "$broken" -ne 0 ]; then echo "selftest-modes: CONTROL BROKEN" >&2; exit 1; fi
    echo "selftest-modes: every control held."
}

# ---- the command line --------------------------------------------------------------------------------------------------

ORIGINAL_ARGS=("$@")
COMMAND="${1:-}"
[ "$#" -gt 0 ] && shift
while [ "$#" -gt 0 ]; do
    case "$1" in
        --host)   HOST="${2:?--host needs a path}"; shift 2 ;;
        --headless-host) HEADLESS_HOST="${2:?--headless-host needs a path}"; shift 2 ;;
        --view-must-match) VIEW_MUST_MATCH=1; shift ;;
        --headless-only) HEADLESS_ONLY=1; shift ;;
        --base)   BASE="${2:?--base needs a directory}"; shift 2 ;;
        --out)    OUT="${2:?--out needs a directory}"; shift 2 ;;
        --only)   ONLY="${2:?--only needs K1,K2,...}"; shift 2 ;;
        --corpus) CORPUS="${2:?--corpus needs a file}"; shift 2 ;;
        --files)  FILES="${2:?--files needs trace,exit,...}"; shift 2 ;;
        --once)   ONCE=1; shift ;;
        --no-engine) NO_ENGINE=1; shift ;;
        --replace) REPLACE=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown argument: $1" >&2; usage >&2; exit 2 ;;
    esac
done

PACKAGED_HOST=""
case "$COMMAND" in
    record)   cmd_record ;;
    compare)  cmd_compare ;;
    selftest) cmd_selftest ;;
    modes)    cmd_modes ;;
    selftest-modes) cmd_selftest_modes ;;
    normalise) normalise "$OUT" ;;
    list)     corpus_lines "$CORPUS" | awk '{ printf "%-5s %s\n", $1, substr($0, length($1) + 2) }' ;;
    -h|--help|help|"") usage ;;
    *) echo "unknown command: $COMMAND (record, compare, selftest, modes, selftest-modes, list)" >&2; usage >&2; exit 2 ;;
esac
