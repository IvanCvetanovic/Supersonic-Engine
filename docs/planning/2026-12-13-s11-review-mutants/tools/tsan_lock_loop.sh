#!/bin/bash
# The lock-deletion loop of the S11 review pass (finding 8): deletes the lock_guard of each locked call of AudioMixer in turn, builds the mixer's suite under
# ThreadSanitizer and runs it; a deletion is SEEN when the run reports "ThreadSanitizer: data race" (exit 66 with halt_on_error=1). A deletion that is not seen is run
# again, up to three times: a race is two threads meeting. The file is put back by a trap, and the loop ends with a run of the unmodified mixer.
#
#   cmake -S . -B build-check/tsan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_FLAGS=-fsanitize=thread -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=thread    # once (what tools/check.sh tsan makes)
#   EV=/tmp/tsan-loop bash docs/planning/2026-12-13-s11-review-mutants/tools/tsan_lock_loop.sh        # from the repository root, with no uncommitted change to src/core/AudioMixer.cpp
#
# LINES="554 635" limits the loop to those lines (a check that the script itself runs). Writes $EV/tsan-lock-loop.tsv: line, call, exit status, races reported, where, attempt. Needs ninja and a tree at build-check/tsan.
cd "$(git rev-parse --show-toplevel)" || exit 1
EV=${EV:-/tmp/tsan-loop}; mkdir -p "$EV"
F=src/core/AudioMixer.cpp
KEEP="$EV/AudioMixer.keep.cpp"
git diff --quiet -- $F || { echo "src/core/AudioMixer.cpp has uncommitted changes: commit or stash them first"; exit 2; }
cp $F "$KEEP"
trap 'cp "$KEEP" "'"$PWD"'/'$F'"' EXIT
OUT=$EV/tsan-lock-loop.tsv
: > "$OUT"
for L in ${LINES:-$(grep -n "std::lock_guard<std::mutex> lock(m_mutex);" $F | cut -d: -f1)}; do
  fn=$(awk -v l=$L 'NR<=l && /^[A-Za-z].*AudioMixer::[A-Za-z0-9_]+\(/ {s=$0} NR==l {print s}' "$KEEP" | sed -E 's/.*AudioMixer::([A-Za-z0-9_]+)\(.*/\1/')
  cp "$KEEP" $F
  sed -i "${L}s/.*//" $F
  if ! ninja -C build-check/tsan -j2 test_mixer > "$EV/build.log" 2>&1; then
    printf "%s\t%s\tdoes not compile\n" "$L" "$fn" >> "$OUT"; continue
  fi
  for attempt in 1 2 3; do
    TSAN_OPTIONS=halt_on_error=1 timeout 400 build-check/tsan/tests/test_mixer > "$EV/run.log" 2>&1
    rc=$?
    if grep -q "ThreadSanitizer: data race" "$EV/run.log"; then break; fi
  done
  race=$(grep -c "ThreadSanitizer: data race" "$EV/run.log")
  at=$(grep -m1 -E "AudioMixer\.cpp:[0-9]+" "$EV/run.log" | sed -E 's/.*(AudioMixer\.cpp:[0-9]+).*/\1/')
  printf "%s\t%s\texit=%s\trace=%s\t%s\tattempt=%s\n" "$L" "$fn" "$rc" "$race" "$at" "$attempt" >> "$OUT"
done
cp "$KEEP" $F
ninja -C build-check/tsan -j2 test_mixer > "$EV/build-final.log" 2>&1
TSAN_OPTIONS=halt_on_error=1 timeout 400 build-check/tsan/tests/test_mixer > "$EV/final.log" 2>&1
echo "final run of the unmodified mixer: exit=$?" >> "$OUT"
