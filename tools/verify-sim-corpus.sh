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
        SUPERSONIC_CORPUS_UNDER_XVFB=1 exec xvfb-run -a "$SELF" "${ORIGINAL_ARGS[@]}"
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
    printf '{"Game": true, "Title": "Supersonic corpus"}\n' > "$dir/game.manifest"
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
    if ! grep -qF "$PACKAGED_LINE" "$kdir/stdout" && ! grep -qF "$PACKAGED_LINE" "$kdir/stderr"; then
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
    case "$expect" in
        zero)    [ "$code" -eq 0 ] || { note_fail "$id: exit $code, designed to be 0"; verdict="FAIL"; } ;;
        nonzero) [ "$code" -ne 0 ] || { note_fail "$id: exit 0, designed to be non-zero (a control that cannot fail)"; verdict="FAIL"; } ;;
    esac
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

# ---- the command line --------------------------------------------------------------------------------------------------

ORIGINAL_ARGS=("$@")
COMMAND="${1:-}"
[ "$#" -gt 0 ] && shift
while [ "$#" -gt 0 ]; do
    case "$1" in
        --host)   HOST="${2:?--host needs a path}"; shift 2 ;;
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
    normalise) normalise "$OUT" ;;
    list)     corpus_lines "$CORPUS" | awk '{ printf "%-5s %s\n", $1, substr($0, length($1) + 2) }' ;;
    -h|--help|help|"") usage ;;
    *) echo "unknown command: $COMMAND (record, compare, selftest, list)" >&2; usage >&2; exit 2 ;;
esac
