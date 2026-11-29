#!/usr/bin/env python3
"""THE LIFT, SHOWN (HU17 C4; committed in the fix pass so that the owner can run it from git: the stage's commit message cited a copy outside the repository).

A diff of the OLD text of the six phases the lift moved out of SupersonicApp::Run (`git show <base>:src/core/SupersonicApp.cpp`: the input discard, SyncScene
and the paused flag's clear; InterpolationSystem::Apply; the layers' OnUpdate; one transform pass; the whole of applyPendingSceneLoad; the click discard and the
tracker's republish) and the NEW text (the six functions of src/core/SimulationDriver.cpp) after normalising ONLY the renames a lift forces (m_registry,
m_layers, m_pacer, m_contactTracker and m_sceneManager to m_p.*, the `m_driver.` prefix, FramePaused() to m_framePaused). Comments are removed and each
statement is put on a line of its own, so the diff is of code.

usage, from the repository root:   python3 -I docs/planning/2026-11-29-hu17-mutants/c4-lift-diff.py db2a424 src/core/SimulationDriver.cpp
expected at the stage's tip and after the fix pass:   "=== total after the renames: 4 line(s) removed, 4 line(s) added"
(PreSimulate's condition, the hook's two lines, CloseFrameInput's condition: the discard expression and the play state are Run's arguments now, and the
editor layer's OnSceneLoaded is reached through the host's hook; Interpolate, UpdateLayers and ResolveWorldTransforms differ by nothing).
`<base commit>` must be db2a424 (the commit before the lift: the text of Run it lifted from).

THE EXIT STATUS (added by C5's fix pass, as `c5-lift-diff.py` has it: this tool exited 0 whatever it printed): 0 only when every function has the counts of lines
removed and added in EXPECTED below, 1 otherwise with the reason after `REFUSED:`. It holds the COUNTS of the four expected lines per function, not their text (the text is in
the card and in `lift-diff-from-git.txt`); `c5-lift-diff.py` holds the text too and has the planted-edit `--control`.
"""
import re
import subprocess
import sys
import difflib

base = sys.argv[1]
new_driver = open(sys.argv[2]).read()
old_app = subprocess.run(["git", "show", f"{base}:src/core/SupersonicApp.cpp"], capture_output=True, text=True, check=True).stdout


def strip_comments(text):
    out = []
    for line in text.split("\n"):
        i = line.find("//")
        out.append(line if i < 0 else line[:i])
    return "\n".join(out)


def statements(text):
    text = re.sub(r"\s+", " ", strip_comments(text)).strip()
    # one statement per line: split after ';', '{' and '}' (keeping the token), but not inside string literals' content (none contain these)
    parts = re.split(r"(?<=[;{}])\s*", text)
    return [p.strip() for p in parts if p.strip()]


def between(text, begin, end):
    b = text.index(begin)
    e = text.index(end, b)
    return text[b:e]


# --- the OLD text, as it stood at the base: Run's statements and applyPendingSceneLoad
old = {}
run = old_app[old_app.index("void SupersonicApp::Run() {"):]
old["PreSimulate"] = (between(run, "        if (!(m_playMode.ShouldSimulate() || stepping) || TimeTravelDebugger::IsRewinding() ||", "        if (m_playMode.ShouldSimulate() || stepping) {\n        if (!TimeTravelDebugger::IsRewinding()) {"))
old["Interpolate"] = "InterpolationSystem::Apply(m_registry, m_pacer.Alpha());"
old["UpdateLayers"] = "{ SUPERSONIC_PROFILE(GameLayers); m_layers.Update(m_registry, deltaTime); }"
old["ResolveWorldTransforms"] = "{ SUPERSONIC_PROFILE(Transform); TransformSystem::UpdateWorldTransforms(m_registry); }"
old["ApplyPendingSceneLoad"] = between(old_app, "void SupersonicApp::applyPendingSceneLoad() {", "void SupersonicApp::PushLayer(")
old["CloseFrameInput"] = (between(run, "        if (!m_playMode.ShouldSimulate() || m_driver.FramePaused() || timeControl.DiscardsQueuedInput()) {",
                                  "        { SUPERSONIC_PROFILE(ImGuiRender); ImGui::Render(); }"))

# --- the NEW text: the functions of SimulationDriver.cpp
new = {}
for name, sig in [("PreSimulate", "void SimulationDriver::PreSimulate(bool discard) {"), ("Interpolate", "void SimulationDriver::Interpolate() {"),
                  ("UpdateLayers", "void SimulationDriver::UpdateLayers(float deltaTime) {"),
                  ("ResolveWorldTransforms", "void SimulationDriver::ResolveWorldTransforms() {"),
                  ("ApplyPendingSceneLoad", "void SimulationDriver::ApplyPendingSceneLoad() {"),
                  ("CloseFrameInput", "void SimulationDriver::CloseFrameInput(bool shouldSimulateNow) {")]:
    b = new_driver.index(sig)
    e = new_driver.index("\n}\n", b) + 3
    body = new_driver[b + len(sig):e]
    new[name] = body

# The renames a lift forces, and nothing else.
renames = [
    (r"\bm_registry\b", "m_p.registry"), (r"\bm_layers\b", "m_p.layers"), (r"\bm_pacer\b", "m_p.pacer"),
    (r"\bm_contactTracker\b", "m_p.contactTracker"), (r"\bm_sceneManager\b", "m_p.sceneManager"),
    (r"\bm_driver\.", ""),
    (r"\bFramePaused\(\)", "m_framePaused"),
]


def normalise(lines):
    out = []
    for line in lines:
        for pattern, replacement in renames:
            line = re.sub(pattern, replacement, line)
        out.append(line)
    return out


# (removed, added) per function, as at the stage's tip: PreSimulate's condition, the hook's two lines and CloseFrameInput's condition are the whole difference.
EXPECTED = {"PreSimulate": (1, 1), "Interpolate": (0, 0), "UpdateLayers": (0, 0), "ResolveWorldTransforms": (0, 0), "ApplyPendingSceneLoad": (2, 2), "CloseFrameInput": (1, 1)}
refusals = []
total_added = 0
total_removed = 0
for name in ["PreSimulate", "Interpolate", "UpdateLayers", "ResolveWorldTransforms", "ApplyPendingSceneLoad", "CloseFrameInput"]:
    a = normalise(statements(old[name]))
    b = statements(new[name])
    # the function's own signature (old) and closing brace (new) are not statements of the lifted text
    if a and a[0].startswith("void SupersonicApp::"):
        a = a[1:]
    if b and b[-1] == "}":
        b = b[:-1]
    if name == "ApplyPendingSceneLoad" and a and a[-1] == "}":
        a = a[:-1]
    diff = [l for l in difflib.unified_diff(a, b, "old (renames applied)", "new", lineterm="", n=0) if not l.startswith(("---", "+++", "@@"))]
    added = sum(1 for l in diff if l.startswith("+"))
    removed = sum(1 for l in diff if l.startswith("-"))
    total_added += added
    total_removed += removed
    print(f"=== {name}: {len(a)} old statement(s), {len(b)} new, {removed} removed, {added} added")
    for l in diff:
        print("   ", l)
    if (removed, added) != EXPECTED[name]:
        refusals.append(f"{name}: {removed} removed and {added} added, expected {EXPECTED[name][0]} and {EXPECTED[name][1]}")
print(f"=== total after the renames: {total_removed} line(s) removed, {total_added} line(s) added")
for r in refusals:
    print("REFUSED:", r)
sys.exit(1 if refusals else 0)
