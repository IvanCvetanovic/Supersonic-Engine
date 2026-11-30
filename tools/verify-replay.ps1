# Proves the determinism claim, locally, in under a minute.
#
# This check lives here rather than in CI because CI is dispatch-only: the
# repository is private, so automatic runs are charged, and the owner has chosen
# not to spend that. A claim that is only checked when somebody remembers to
# check it is not enforced - so this is the smallest thing that can be run
# before a push and actually says something.
#
# THREE STEPS, AND THE THIRD IS THE ONE THAT MATTERS.
#
#   1. Record a session.
#   2. Replay it. It must reproduce.
#   3. Corrupt one checkpoint and replay again. It must FAIL, at the tick that
#      was corrupted.
#
# Without step 3 this is a test that passes without checking anything. A replay
# harness that never diverges and a replay harness that cannot detect divergence
# produce identical output on step 2, and this project has shipped that shape of
# mistake before - see docs/planning/2026-08-28-determinism-audit.md, where the
# state hash agreed with everything because it was reading the wrong field.
#
# WHAT THIS DOES NOT PROVE. The demo scene reads no input inside a tick, so a
# green run here shows the simulation reproduces and NOT that recorded input
# drives it. That claim is carried by test_replay's last four cases, which run
# under ctest. Do not read this script as covering them.
#
#   pwsh tools/verify-replay.ps1
#   pwsh tools/verify-replay.ps1 -Config Release -Scene assets/scenes/MainScene.scene
#
# -Headless (HU17, C7; WRITTEN, NOT RUN: the cloud box that wrote it has no pwsh, and S7 recorded the same for the mid-run control). The same three steps and both
# corrupted-checkpoint controls through a program with NO window, device or audio: it runs `<exe> --headless ...`, where <exe> is SupersonicHeadless (found beside the
# engine under build/<Config>/ or build/, or named with -ExePath; SupersonicEngine routes the flag the same way but still needs the Vulkan loader to start). A headless run
# REFUSES a scene that names a script nobody registered (exit 2, "No script named '" in the line), which this maps to NOT CHECKED as the windowed run's warning is.
# Kept in step with tools/verify-replay.sh --headless, which is the form that has run:
#   pwsh tools/verify-replay.ps1 -Headless -Config Release -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"
#   pwsh tools/verify-replay.ps1 -Headless -Config Release -Scene assets/scenes/TimeStutter.scene -ExpectCheckpoints "0:6b1ecbde79b924fa,60:2b227727a80e7ed2,105:ca98dbe68e95102f"
# Expect, for each: "checkpoints are the pinned ones", "Replay reproduced N of N recorded tick(s)" (N = 180, 105, 180 and 180 for MainScene, TimeStutter, RandomWalk and
# SignalDemo), the last-checkpoint control "diverged at tick" 180, 105, 180 and 180, and the mid-run control at tick 60 (where the recording has a checkpoint there).

[CmdletBinding()]
param(
    [string]$Config = "Debug",
    [string]$Scene  = "assets/scenes/MainScene.scene",
    [int]   $Frames = 180,
    # "tick:hash,tick:hash,..." pinned from an earlier, trusted build: the recorded checkpoints must be exactly these.
    # A replay that reproduces its own recording says the run is self-consistent and nothing more; see verify-replay.sh.
    [string]$ExpectCheckpoints = "",
    # HU17, C7 (written, not run): run the program with `--headless`: no window, device or audio. See the header.
    [switch]$Headless,
    # A program to run instead of the one found under build/ (for -Headless, a SupersonicHeadless.exe or a SupersonicEngine.exe elsewhere).
    # (Not named -Exe: PowerShell variable names are case-insensitive, and the script's own $exe, the program it runs, would be this parameter.)
    [string]$ExePath = ""
)

$ErrorActionPreference = "Stop"

# From the project root: asset paths resolve against the working directory, so
# running this from tools/ would fail to find shaders and look like a bug in the
# engine rather than in the invocation.
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

# Multi-config generators put the binary under build/<Config>/. Single-config
# ones (Ninja, Makefiles) put it straight in build/ - with the .exe still on it
# under Windows, which the bare name alone never matched, so a Ninja build on
# Windows was reported as no build at all.
$program = if ($Headless) { "SupersonicHeadless" } else { "SupersonicEngine" }
$exe = @("build/$Config/$program.exe", "build/$program.exe", "build/$program") |
    ForEach-Object { Join-Path $root $_ } |
    Where-Object { Test-Path $_ -PathType Leaf } |
    Select-Object -First 1
if ($ExePath -ne "") {
    if (-not (Test-Path $ExePath -PathType Leaf)) { Write-Error "-ExePath $ExePath is not a file." }
    $exe = (Resolve-Path $ExePath).Path
}
if (-not $exe) {
    Write-Error "No $program binary. Build first: cmake --build build --config $Config$(if ($Headless) { ' --target SupersonicHeadless GameScripts' })"
}

$work     = Join-Path ([System.IO.Path]::GetTempPath()) "supersonic-verify-replay"
$recorded = Join-Path $work "session.replay"
$corrupt  = Join-Path $work "corrupted.replay"
New-Item -ItemType Directory -Force -Path $work | Out-Null

function Invoke-Engine([string[]]$EngineArgs) {
    # Output captured rather than streamed: the verdict line is what this script
    # decides on, and the profiler report around it is noise here.
    #
    # THE EXIT CODE IS THE VERDICT, NOT WHETHER ANYTHING REACHED STDERR. With
    # $ErrorActionPreference at Stop - which the rest of this script needs, so
    # that a Write-Error below actually stops it - PowerShell turns ANY line a
    # native program writes to stderr into a terminating NativeCommandError.
    # A Vulkan loader that warns about somebody else's overlay layer therefore
    # killed this script before it ran a single check, with a message about
    # naming policy that says nothing about determinism. It is not a rare
    # configuration: any overlay that injects a Vulkan layer does it.
    #
    # So the preference is lowered around the call and put straight back. The
    # engine's own failures still reach us - through $LASTEXITCODE, which is
    # what every caller here already tests.
    $previous = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    # -Headless: `<exe> --headless ...`, with no `--hidden` (there is no window to hide; this script never passed it).
    if ($Headless) { $EngineArgs = @("--headless") + $EngineArgs }
    try {
        $out = & $exe @EngineArgs 2>&1 | Out-String
        $code = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $previous
    }
    return [pscustomobject]@{ Code = $code; Output = $out }
}

Write-Host "1/3  Recording $Frames frames of $Scene ..." -ForegroundColor Cyan
$rec = Invoke-Engine @("--frames", $Frames, "--fixed-step", "--scene", $Scene, "--record", $recorded)
# A HEADLESS run refuses a scene that names a script nobody registered (exit 2, "No script named '" in its line): that is the NOT CHECKED below, and must not read as
# "Recording failed" when the cause is a plugin that is not beside the program. Kept in step with verify-replay.sh --headless.
if ($Headless -and $rec.Code -eq 2 -and ($rec.Output -match "No script named '")) {
    @($rec.Output -split "`n" | Where-Object { $_ -match "No script named '" } | Sort-Object -Unique) | Select-Object -First 5 | ForEach-Object { Write-Host $_.Trim() }
    Write-Error "NOT CHECKED: $Scene names a script that is not registered, so that behaviour was not run. Build the plugin beside the program (cmake --build build --config $Config --target GameScripts) and use -ExePath on a binary that has GameScripts next to it."
}
if ($rec.Code -ne 0 -or -not (Test-Path $recorded)) {
    Write-Host $rec.Output
    Write-Error "Recording failed (exit $($rec.Code))."
}
# A scene that names a script nobody registered did not run it. The usual cause is the plugin: the
# sample scripts live in GameScripts, which the engine loads from beside its own binary. Nothing else
# notices - an entity that nothing drives is as deterministic as any, so the replay below reproduces
# and the corrupted checkpoint is caught, over a world without the behaviour the scene exists to show
# (SignalDemo's emitter and listeners; no event, no group). Every verdict after this one would read
# green about a different run, so this is NOT CHECKED, and fails. Kept in step with verify-replay.sh.
$missing = @($rec.Output -split "`n" | Where-Object { $_ -match "No script named '" } | Sort-Object -Unique)
if ($missing.Count -gt 0) {
    $missing | Select-Object -First 5 | ForEach-Object { Write-Host $_.Trim() }
    Write-Error "NOT CHECKED: $Scene names a script that is not registered, so that behaviour was not run. Build the plugin beside the engine (cmake --build build --config $Config --target GameScripts)."
}
$ticks = (Select-String -Path $recorded -Pattern '^ticks (\d+)$').Matches.Groups[1].Value
$points = @(Select-String -Path $recorded -Pattern '^checkpoint ').Count
Write-Host "     $ticks tick(s), $points checkpoint(s), $([math]::Round((Get-Item $recorded).Length / 1KB, 1)) KB"

# The recorded checkpoints against the pinned ones, before anything is replayed: all of them, in order, so one that
# went missing or appeared fails as well as one that moved. Kept in step with verify-replay.sh (--expect-checkpoints).
if ($ExpectCheckpoints -ne "") {
    $actual = (@(Select-String -Path $recorded -Pattern '^checkpoint (\d+) (\S+)') |
        ForEach-Object { "$($_.Matches.Groups[1].Value):$($_.Matches.Groups[2].Value)" }) -join ","
    if ($actual -ne $ExpectCheckpoints) {
        Write-Host "  pinned: $ExpectCheckpoints"
        Write-Host "  actual: $actual"
        Write-Error "The recorded checkpoints are not the pinned ones. A run that stops reproducing a trusted build is a bug, never a value to re-pin; if the change is meant to move the simulation, UPGRADING.md gives the old and the new value and the pin moves with it."
    }
    Write-Host "     checkpoints are the pinned ones: $ExpectCheckpoints"
}

Write-Host "2/3  Replaying it ..." -ForegroundColor Cyan
$rep = Invoke-Engine @("--frames", $Frames, "--fixed-step", "--scene", $Scene, "--replay", $recorded)
if ($rep.Code -ne 0) {
    Write-Host $rep.Output
    Write-Error "The replay did not reproduce, and it should have."
}
$verdict = ($rep.Output -split "`n" | Select-String -Pattern 'Replay reproduced').Line
Write-Host "     $($verdict.Trim())" -ForegroundColor Green

# --- the negative control -------------------------------------------------
#
# One checkpoint, one byte. The LAST checkpoint rather than the first, so the
# run has to get all the way there before disagreeing - corrupting tick zero
# would also pass a harness that only ever checks its first checkpoint.
Write-Host "3/3  Corrupting one checkpoint, which must be caught ..." -ForegroundColor Cyan
$lines = Get-Content $recorded
$targets = @(0..($lines.Count - 1) | Where-Object { $lines[$_] -match '^checkpoint (\d+) ' })
if ($targets.Count -lt 2) {
    Write-Error "The recording has fewer than two checkpoints; there is nothing to corrupt meaningfully."
}
$at = $targets[-1]
$tick = [regex]::Match($lines[$at], '^checkpoint (\d+) ').Groups[1].Value
$lines[$at] = "checkpoint $tick deadbeefdeadbeef"
Set-Content -Path $corrupt -Value $lines

$bad = Invoke-Engine @("--frames", $Frames, "--fixed-step", "--scene", $Scene, "--replay", $corrupt)
if ($bad.Code -eq 0) {
    Write-Host $bad.Output
    Write-Error "A corrupted checkpoint replayed CLEANLY. The oracle is not checking anything."
}
$reported = ($bad.Output -split "`n" | Select-String -Pattern 'diverged at tick').Line | Select-Object -First 1
if (-not $reported) {
    Write-Host $bad.Output
    Write-Error "It failed, but never said where. A divergence with no tick number is not a bug report."
}
if ($reported -notmatch "tick $tick(\D|$)") {
    Write-Host $bad.Output
    Write-Error "Reported the wrong tick. Corrupted $tick, got: $($reported.Trim())"
}
Write-Host "     $($reported.Trim())" -ForegroundColor Green

# --- the second negative control: a checkpoint in the MIDDLE of the run (HU17, C0; kept in step with verify-replay.sh) ---
#
# WRITTEN, NOT RUN: the cloud box has no pwsh. The control above corrupts the LAST checkpoint, which only RecordingSession::Finish
# compares (RecordingSession::Step returns false for a tick at or past the recording's end before it compares anything). The comparison
# INSIDE the tick loop, which every other checkpoint goes through, was run by no script. This rewrites tick 60 and requires
# the replay to fail AT 60. The guard that keeps only the FIRST divergence needs the later mid-run checkpoints rewritten as
# well (a rewritten recorded hash does not change the world, so they would otherwise still agree): every checkpoint between
# tick 60 and the last is rewritten, and no divergence but tick 60 may be named.
$midTick = 60
$midNotRun = $false
$midAt = @(0..($lines.Count - 1) | Where-Object { $lines[$_] -match "^checkpoint $midTick " })
if ($midAt.Count -gt 0 -and "$midTick" -ne "$tick") {
    $midLines = Get-Content $recorded
    $midTicks = @()
    for ($i = 0; $i -lt $midLines.Count; $i++) {
        if ($midLines[$i] -match '^checkpoint (\d+) ') {
            $t = [int64]$Matches[1]
            if ($t -ge $midTick -and "$t" -ne "$tick") { $midLines[$i] = "checkpoint $t deadbeefdeadbeef"; $midTicks += $t }
        }
    }
    Write-Host "     ... and $($midTicks.Count) in the middle of the run (tick $($midTicks -join ' ')), which only the loop's own compare sees" -ForegroundColor Cyan
    $corruptMid = Join-Path $work "corrupted-mid.replay"
    Set-Content -Path $corruptMid -Value $midLines
    $mid = Invoke-Engine @("--frames", $Frames, "--fixed-step", "--scene", $Scene, "--replay", $corruptMid)
    if ($mid.Code -eq 0) {
        Write-Host $mid.Output
        Write-Error "A corrupted MID-RUN checkpoint replayed CLEANLY. The comparison inside the tick loop is not checking anything."
    }
    $midReported = @($mid.Output -split "`n" | Select-String -Pattern 'diverged at tick' | ForEach-Object { $_.Line })
    if ($midReported.Count -lt 1 -or $midReported[0] -notmatch "tick $midTick(\D|$)") {
        Write-Host $mid.Output
        Write-Error "Corrupted tick $midTick, got: $($midReported -join ' | ')"
    }
    if (@($midReported | Where-Object { $_ -notmatch "tick $midTick(\D|$)" }).Count -gt 0) {
        Write-Host $mid.Output
        Write-Error "A divergence at a later tick was reported as well as the first: only the first is meant to be kept."
    }
    Write-Host "     $($midReported[0].Trim())" -ForegroundColor Green
    if ($midTicks.Count -lt 2) {
        Write-Host "     (NOT CHECKED here: the first-divergence-kept guard. This recording has one checkpoint between tick $midTick and its last, so there is no second one to rewrite; the corpus's K18b holds it.)" -ForegroundColor Yellow
    }
} else {
    Write-Host "     (NOT CHECKED: the mid-run control did not run: this recording has no checkpoint at tick $midTick before its last one)" -ForegroundColor Yellow
    $midNotRun = $true
}

Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
Write-Host ""
if ($midNotRun) {
    Write-Host "Replay reproduces, and a one-byte change in the LAST checkpoint is caught at the right tick (the middle of the run was NOT CHECKED)." -ForegroundColor Yellow
} else {
    Write-Host "Replay reproduces, and a one-byte change is caught at the right tick." -ForegroundColor Green
}
