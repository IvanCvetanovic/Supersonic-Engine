# Local verification handoff: Console, logging, assertions (S29), 24 December 2026

**Read this first if you are the agent asked to verify S29 on the owner's PC and laptops.** It says what the cloud built, what it could not check, and what to run, with the result each step
should give written down *before* the run. The rules of the other handoffs apply unchanged: a failing check is a finding and never a number to re-pin; run each executable once (Smart App
Control); record each machine's OS, CPU, compiler and CMake versions; report on a branch, not `main`.

The work is [card S29](2026-11-27-plan/cards/S29.md) (its *As built* section lists what differs from the design), branch `cloud/b2`. [UPGRADING.md](../../UPGRADING.md) has the two S29 entries.

| Commit | What |
|---|---|
| `0f699d8` | the log writes whole lines, carries time and thread, filters by level (`--log-level`, `SUPERSONIC_LOG_LEVEL`) |
| `672b327` | the file sink can keep previous logs and cap the file |
| `d26ab86` | `core/Assert.hpp` (ENSURE, ASSERT, VERIFY), `SUPERSONIC_ENABLE_ASSERTS`, `--fail-on-ensure`, the new suite `test_assert` |
| `64ae105` | the editor Console: levels, category, collapse, time, copy |
| `4a00534` | the Android sink (**never compiled**) |

## What the cloud checked

GCC 13.3, x64, Release, `SUPERSONIC_WERROR=ON`, under Xvfb with lavapipe: the full `ctest`, `tools/check.sh docs`, `replay`, `headless`, `frames` and `options` (the lane's final report
gives the results), the corpus compare on `trace`, `recording.replay` and `exit`, Clang 18.1.3 with `-DSUPERSONIC_ENABLE_ASSERTS=ON`, and a MinGW syntax check of the Windows branches. No
sanitizer (the integrator runs ASan and TSan; `test_assert` is in the TSan list).

## What the cloud could not check

MSVC in any configuration, a real Windows console, a debugger breaking at a failed ASSERT, the Console as a person sees it, and Android (no toolchain).

## Steps

1. **MSVC (each laptop).** Build the tip with `-DSUPERSONIC_WERROR=ON` and run `ctest -C Release --output-on-failure`, then build and run `test_log` and `test_assert` in Debug too.
   *Expect* 0 failures; `test_log` 175 checks, `test_assert` 72 (the `_WIN32` floor was derived, not measured: another count of **passing** checks is a finding to report). Whole lines on the
   console: run the editor once from a terminal; every line starts with `[` and none is cut into another.
2. **The debug break (one laptop, Visual Studio).** In a scratch clone only, add `SUPERSONIC_ASSERT(1 == 2);` (and `#include "core/Assert.hpp"`) as the first statement of `runTests()` in
   `tests/test_log.cpp`, build Debug, and start `test_log` with F5. *Expect* the debugger to break at that call. Then run the same executable from a terminal without a debugger. *Expect* an
   `[Assert] tests/test_log.cpp:<line>: 1 == 2` line, a non-zero exit and **no dialog**. Discard the edit.
3. **The editor Console by eye (the PC).** Start the editor, open the Console. *Expect*: Info, Warnings and Errors shown as before; Trace adds nothing unless something logs at Trace;
   Time prefixes seconds; Collapse joins equal neighbouring lines with a count; the category list narrows to one category; Copy puts exactly the shown rows on the clipboard; scrolled up,
   new lines do not drag the view down; at the bottom, they do.
4. **The flags (any machine).** `SupersonicEngine --log-level warn --frames 30` shows no Info line; `--log-level info,HotReload=trace` is accepted; `--log-level loud` is refused naming the flag.
5. **Android (device or emulator workflow).** Build a game against the tip and read logcat. *Expect* engine lines under the tag `Supersonic` at V, I, W or E to match their level, and **no line
   twice** (the stdout pump stays for the game's own output). The sink has never been compiled: a compile error is a finding.

## Outcome

