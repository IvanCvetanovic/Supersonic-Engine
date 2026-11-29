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
#   tools/verify-sim-corpus.sh record   --host <sim_trace_host> [--out DIR] [--only K1,K9] [--corpus FILE]
#       Runs every line twice down this one build, requires the two sets byte-identical (or the comparison means nothing,
#       and the tool stops), checks every pinned line's checkpoints against its pin, and keeps the first set in DIR
#       (default build-check/corpus-base) with a MANIFEST of md5 sums, the three FROZEN source files' md5 and the host's.
#   tools/verify-sim-corpus.sh compare  --base DIR --host <sim_trace_host> [--out DIR] [--only ...] [--once]
#       Runs the set twice (repeatability first; --once runs it once) and compares with DIR: the trace, the recording file,
#       the exit status and the normalised stdout and stderr of every line. Names the first differing line of the first
#       differing file. A pin that moved fails here too.
#   tools/verify-sim-corpus.sh selftest --host <sim_trace_host>
#       The tool's own controls: it prints CONTROL BROKEN and exits non-zero when a control cannot fail.
#   tools/verify-sim-corpus.sh list
#
# WHAT A RUN IS. The host started as a PACKAGED GAME (copied beside a game.manifest, with the script plugin beside it),
# `--hidden --window 320x180`, from the repository root, under xvfb when there is no display. Stored per line: `trace`,
# `recording.replay` (when the line writes one), `exit`, `stdout` and `stderr` with the [Profiler] and [Gpu] blocks (wall
# time) removed and the run's own folder written as @DIR@ - the one substitution.
#
# EXIT STATUS. 0: every line ran, repeated, matched its pin and (for compare) its base. 1: a failure. 77: NOT CHECKED, never
# a pass: there is nowhere to open a window, or a script the scene names did not resolve (`No script named '` in the output,
# or an `H` line of the trace with unresolved above 0: the run would have been of a world without the behaviour the line is for).

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
SELF="$ROOT/tools/verify-sim-corpus.sh"

CORPUS="tests/trace/corpus.txt"
FROZEN_FILES=(tests/sim_trace_host.cpp tests/trace/TraceLayer.hpp tests/trace/Extras.hpp)
RUN_FILES=(trace recording.replay exit stdout stderr)
HOST=""
BASE=""
OUT=""
ONLY=""
ONCE=0
FILES=""
PACKAGED_LINE="[GameRuntime] Running as a packaged game"

usage() { sed -n '2,/^set -euo pipefail/p' "$SELF" | sed '$d' | sed 's/^# \{0,1\}//'; }

die() { echo "$*" >&2; exit 1; }

md5_of() {
    if command -v md5sum >/dev/null 2>&1; then md5sum "$1" | cut -d' ' -f1
    elif command -v md5 >/dev/null 2>&1; then md5 -q "$1"
    else shasum "$1" | cut -d' ' -f1; fi
}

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

# The lines to run, in file order: --only plus what they replay, transitively.
selected_ids() {
    local corpus="$1" ids=() line id want="$ONLY" changed=1
    if [ -z "$want" ]; then
        while IFS= read -r line; do ids+=("$(line_id "$line")"); done < <(corpus_lines "$corpus")
        printf '%s\n' "${ids[@]}"
        return 0
    fi
    want=",$want,"
    while [ "$changed" -eq 1 ]; do
        changed=0
        while IFS= read -r line; do
            id="$(line_id "$line")"
            case "$want" in *",$id,"*)
                local dep; dep="$(kv "$line" replay)"
                case "$dep" in K*) case "$want" in *",$dep,"*) ;; *) want="$want$dep,"; changed=1 ;; esac ;; esac
            ;; esac
        done < <(corpus_lines "$corpus")
    done
    while IFS= read -r line; do
        id="$(line_id "$line")"
        case "$want" in *",$id,"*) printf '%s\n' "$id" ;; esac
    done < <(corpus_lines "$corpus")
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

# stdin to stdout without the wall-time rows (the [Profiler] and [Gpu] blocks: a header and its indented rows; and any line
# that ends "in N ms", which is what the pipeline and gamepad lines say) and with the run's own folder written @DIR@. The one
# substitution of the tool.
normalise() {
    awk -v dir="$1" '
        /^\[Profiler\]/ || /^\[Gpu\]/ { skipping = 1; next }
        skipping && /^  / { next }
        / in [0-9.]+ ms[.]?$/ { skipping = 0; next }
        { skipping = 0
          while ((i = index($0, dir)) > 0) $0 = substr($0, 1, i - 1) "@DIR@" substr($0, i + length(dir))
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
    local corpus="$1" out="$2" id
    mkdir -p "$out"
    while IFS= read -r id; do
        run_line "$corpus" "$id" "$out"
    done < <(selected_ids "$corpus")
}

# ---- comparing two sets ------------------------------------------------------------------------------------------------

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

# compare_sets <base> <new> -> prints, returns 1 when anything differs
compare_sets() {
    local base="$1" new="$2" differs=0 id file kdir listed
    listed="${FILES:-trace,recording.replay,exit,stdout,stderr}"
    for kdir in "$new"/K*; do
        [ -d "$kdir" ] || continue
        id="$(basename "$kdir")"
        if [ ! -d "$base/$id" ]; then echo "  $id: not in the base set" ; differs=1; continue; fi
        for file in ${listed//,/ }; do
            if [ ! -e "$base/$id/$file" ] && [ ! -e "$new/$id/$file" ]; then continue; fi
            if [ ! -e "$base/$id/$file" ] || [ ! -e "$new/$id/$file" ]; then
                echo "  $id/$file: present in only one of the two sets ($( [ -e "$base/$id/$file" ] && echo base || echo new ) has it)"
                differs=1; continue
            fi
            if ! cmp -s "$base/$id/$file" "$new/$id/$file"; then
                echo "  $id/$file differs, first at $(first_difference "$base/$id/$file" "$new/$id/$file")"
                differs=1
            fi
        done
    done
    return "$differs"
}

frozen_report() {
    local f
    for f in "${FROZEN_FILES[@]}"; do printf 'frozen %s %s\n' "$(md5_of "$f")" "$f"; done
    printf 'host %s %s\n' "$(md5_of "$HOST")" "$(basename "$HOST")"
    printf 'corpus %s %s\n' "$(md5_of "$CORPUS")" "$CORPUS"
}

write_manifest() {
    local dir="$1" f
    { frozen_report; (cd "$dir" && find . -type f ! -name MANIFEST ! -name ms | sort | while read -r f; do printf 'file %s %s\n' "$(md5_of "$f")" "${f#./}"; done); } > "$dir/MANIFEST"
}

# ---- the commands --------------------------------------------------------------------------------------------------------

cmd_record() {
    [ -n "$HOST" ] || die "record needs --host <sim_trace_host>"
    local out="${OUT:-build-check/corpus-base}" a b
    ensure_display
    prepare_host "$HOST" "$(mktemp -d "${TMPDIR:-/tmp}/sim-corpus-pkg.XXXXXX")/pkg"
    a="$out.a"; b="$out.b"
    rm -rf "$a" "$b" "$out"
    echo "Run 1 of 2 (the repeatability of the build the base is made from):"; run_set "$CORPUS" "$a"
    echo "Run 2 of 2:"; run_set "$CORPUS" "$b"
    if [ "$FAILED" -ne 0 ]; then die "record: a line failed (above); nothing was kept."; fi
    if [ "$NOT_CHECKED" -ne 0 ]; then echo "record: NOT CHECKED, not a pass; nothing was kept." >&2; exit 77; fi
    echo "Repeatability, the two sets of this one build:"
    if ! compare_sets "$a" "$b"; then
        die "record: the two runs of ONE build differ, so a comparison with another build would mean nothing. Nothing was kept ($a, $b are the evidence)."
    fi
    echo "  every file of every line is byte-identical between the two runs."
    rm -rf "$b"; mv "$a" "$out"
    write_manifest "$out"
    echo "Kept: $out ($(wc -l < "$out/MANIFEST") manifest line(s))"
    frozen_report
}

cmd_compare() {
    [ -n "$HOST" ] || die "compare needs --host <sim_trace_host>"
    [ -n "$BASE" ] && [ -d "$BASE" ] || die "compare needs --base <a set kept by record>"
    local out="${OUT:-build-check/corpus-new}" a b status=0 f recorded now
    ensure_display
    prepare_host "$HOST" "$(mktemp -d "${TMPDIR:-/tmp}/sim-corpus-pkg.XXXXXX")/pkg"
    # The frozen sources must be the ones the base was made with, or the base is stale by construction.
    if [ -f "$BASE/MANIFEST" ]; then
        for f in "${FROZEN_FILES[@]}"; do
            recorded="$(awk -v p="$f" '$1 == "frozen" && $3 == p { print $2 }' "$BASE/MANIFEST")"
            now="$(md5_of "$f")"
            if [ "$recorded" != "$now" ]; then
                echo "FROZEN FILE CHANGED: $f is $now, the base was made with ${recorded:-<nothing>}. A change to a frozen file regenerates the base traces from the OLD tree built with the NEW file." >&2
                status=1
            fi
        done
        recorded="$(awk '$1 == "corpus" { print $2 }' "$BASE/MANIFEST")"
        [ "$recorded" = "$(md5_of "$CORPUS")" ] || { echo "the corpus file is not the one the base was made with" >&2; status=1; }
    fi
    a="$out.a"; b="$out.b"
    rm -rf "$a" "$b"
    echo "Run of this build:"; run_set "$CORPUS" "$a"
    if [ "$ONCE" -eq 0 ]; then
        echo "Second run of this build (repeatability first):"; run_set "$CORPUS" "$b"
        echo "Repeatability:"
        if compare_sets "$a" "$b"; then echo "  the two runs of this build are byte-identical."; else
            echo "compare: this build does not reproduce ITSELF, so a comparison with the base means nothing." >&2; status=1
        fi
    fi
    echo "Against the base $BASE:"
    if compare_sets "$BASE" "$a"; then echo "  every file of every line is identical to the base."; else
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
    local work set1 set2 broken=0 pkg out ok
    work="$(mktemp -d "${TMPDIR:-/tmp}/sim-corpus-selftest.XXXXXX")"
    # shellcheck disable=SC2064
    trap "rm -rf '$work'" EXIT
    local k1 k4 k1corpus
    k1="$(line_of "$CORPUS" K1)"; k4="$(line_of "$CORPUS" K4)"
    [ -n "$k1" ] && [ -n "$k4" ] || die "the corpus has no K1 or K4"
    printf '%s\n' "$k1" > "$work/k1.txt"
    printf '%s\n%s\n' "$k1" "$k4" > "$work/k14.txt"
    local line

    broken_control() { echo "CONTROL BROKEN: $1" >&2; broken=1; }
    passed() { echo "  control held: $1"; }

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
    printf '%s\n' "$k4" | sed 's/ pin=[^ ]*//' > "$work/k4.txt"
    prepare_host "$HOST" "$work/pkg-noplugin" no-plugin 2>/dev/null
    local saved="$PACKAGED_HOST"
    PACKAGED_HOST="$work/pkg-noplugin/$(basename "$HOST")"
    NOT_CHECKED=0; FAILED=0
    run_set "$work/k4.txt" "$work/s6" >/dev/null 2>&1
    if [ "$NOT_CHECKED" -eq 1 ]; then passed "TimeStutter without its plugin is NOT CHECKED"; else broken_control "a plugin-less host passed TimeStutter"; fi
    NOT_CHECKED=0; FAILED=0
    PACKAGED_HOST="$saved"

    if [ "$broken" -ne 0 ]; then echo "selftest: CONTROL BROKEN" >&2; exit 1; fi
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
        -h|--help) usage; exit 0 ;;
        *) echo "unknown argument: $1" >&2; usage >&2; exit 2 ;;
    esac
done

PACKAGED_HOST=""
case "$COMMAND" in
    record)   cmd_record ;;
    compare)  cmd_compare ;;
    selftest) cmd_selftest ;;
    list)     corpus_lines "$CORPUS" | awk '{ printf "%-5s %s\n", $1, substr($0, length($1) + 2) }' ;;
    -h|--help|help|"") usage ;;
    *) echo "unknown command: $COMMAND (record, compare, selftest, list)" >&2; usage >&2; exit 2 ;;
esac
