#!/usr/bin/env python3
"""THE MOVE, SHOWN (HU17 C5; committed so that the owner can run it from git).

A diff of the OLD text of the three things C5 moved out of the SupersonicApp constructor and its anonymous namespace (`git show <base>:src/core/SupersonicApp.cpp`:
`scriptPluginPath()`, the two statements that publish `ContactTracker*` and `SceneManager*`, and the startup block that loads the scene, adopts it and goes into Play)
and the NEW text (`src/core/ScriptPluginPath.cpp`, `SimulationDriver::PublishContext` in `src/core/SimulationDriver.cpp`, `LoadStartupWorld` in `src/core/StartupWorld.cpp`),
after normalising ONLY the renames a move forces (`scriptPluginPath` to `ScriptPluginPath`; the app's members `m_registry`, `m_sceneManager`, `m_playMode` to the
arguments of the same names, or `m_p.registry` and so on in the driver; the gate's condition to the argument that carries it). Comments are removed and each
statement is put on a line of its own, so the diff is of code.

usage, from the repository root:
    python3 -I docs/planning/2026-11-29-hu17-mutants/c5-lift-diff.py cc5c34b            # the move, shown: exit 0 only if it is a move
    python3 -I docs/planning/2026-11-29-hu17-mutants/c5-lift-diff.py cc5c34b --control  # the tool's own control: exit 0 only if planted edits are REFUSED
expected at the stage's tip: "=== total after the renames: 0 line(s) removed, 5 line(s) added" (the gate's condition is `hasSceneOrIsGame` by a rename, and the function adds
`StartupWorldResult result;`, `result.attempted = true;`, `result.loaded = loaded;`, `result.started = started;`, `return result;`); PublishContext and ScriptPluginPath differ by nothing.
`<base commit>` must be cc5c34b (the commit before the move: the text of the constructor it moved from).

THE EXIT STATUS (C5's fix pass: it was 0 whatever was printed, so a changed move read as a pass to anything that ran the tool and looked at the status): 0 only when every
function has the statement counts below, nothing was removed, and the added lines are EXACTLY the five of the result and no others; 1 otherwise, with the reason printed after
`REFUSED:`; 2 for a usage error. `--control` plants three edits one at a time in memory (a changed argument, a deleted statement, a statement slipped in beside the five) and
exits 0 only if the check refuses each; a control that is accepted is reported `CONTROL BROKEN` and exits 1, because a gate that cannot fail is the failure this repository has
shipped before. The expected numbers are in this file and not in prose: moving them is a decision that shows in a diff.
"""
import re
import subprocess
import sys
import difflib

# What the move is expected to be: per function, the statements of the old text, of the new text, and the lines that are added (the result's plumbing, and nothing else).
EXPECTED = {
    "ScriptPluginPath": (16, 16, []),
    "PublishContext": (2, 2, []),
    "LoadStartupWorld": (19, 24, ["StartupWorldResult result;", "result.attempted = true;", "result.loaded = loaded;", "result.started = started;", "return result;"]),
}

SIGNATURES = ("std::string ScriptPluginPath()", "void SimulationDriver::PublishContext()", "StartupWorldResult LoadStartupWorld(")


def strip_comments(text):
    return "\n".join(line if line.find("//") < 0 else line[:line.find("//")] for line in text.split("\n"))


def statements(text):
    text = re.sub(r"\s+", " ", strip_comments(text)).strip()
    parts = re.split(r"(?<=[;{}])\s*", text)
    return [p.strip() for p in parts if p.strip()]


def between(text, begin, end):
    b = text.index(begin)
    e = text.index(end, b)
    return text[b:e]


RENAMES = {
    "ScriptPluginPath": [(r"\bscriptPluginPath\b", "ScriptPluginPath")],
    "PublishContext": [(r"\bm_registry\b", "m_p.registry"), (r"\bm_contactTracker\b", "m_p.contactTracker"), (r"\bm_sceneManager\b", "m_p.sceneManager")],
    "LoadStartupWorld": [(r"m_manifest\.isGame \|\| !m_options\.scenePath\.empty\(\)", "hasSceneOrIsGame"), (r"\bm_registry\b", "registry"),
                         (r"\bm_sceneManager\b", "sceneManager"), (r"\bm_playMode\b", "playMode")],
}


def old_texts(base):
    old_app = subprocess.run(["git", "show", f"{base}:src/core/SupersonicApp.cpp"], capture_output=True, text=True, check=True).stdout
    old = {}
    old["ScriptPluginPath"] = between(old_app, "std::string scriptPluginPath() {", "} // namespace\n\nSupersonicApp::SupersonicApp(")
    old["PublishContext"] = between(old_app, "    m_registry.ctx().insert_or_assign<ContactTracker*>(&m_contactTracker);",
                                    "    // And the window, for the same reason again")
    old["LoadStartupWorld"] = between(old_app, "    if (m_manifest.isGame || !m_options.scenePath.empty()) {\n        // A game whose world comes from a LAYER",
                                      "    // False only for a replay file that did not load")
    return old


def new_texts():
    new_plugin = open("src/core/ScriptPluginPath.cpp").read()
    new_driver = open("src/core/SimulationDriver.cpp").read()
    new_startup = open("src/core/StartupWorld.cpp").read()
    new = {}
    for name, text, sig in [("ScriptPluginPath", new_plugin, "std::string ScriptPluginPath() {"),
                            ("PublishContext", new_driver, "void SimulationDriver::PublishContext() {"),
                            ("LoadStartupWorld", new_startup, "StartupWorldResult LoadStartupWorld(")]:
        b = text.index(sig)
        e = text.index("\n}\n", b) + 3
        new[name] = text[b:e]
    return new


def compare(old, new):
    """Prints the report and returns the list of reasons the move is not a move (empty: it is)."""
    refusals = []
    total_added = 0
    total_removed = 0
    for name in ["ScriptPluginPath", "PublishContext", "LoadStartupWorld"]:
        a = statements(old[name])
        for pattern, replacement in RENAMES[name]:
            a = [re.sub(pattern, replacement, line) for line in a]
        b = statements(new[name])
        # the function's own signature line (new) is not a statement of the moved text; the old block has none, and a trailing closing brace is the function's
        while b and (b[0].startswith(SIGNATURES) or b[0].startswith(("const std::string& startupScene", "const std::string& startupScene, bool"))):
            b = b[1:]
        if b and b[-1] == "}":
            b = b[:-1]
        if name == "ScriptPluginPath" and a and a[0].startswith("std::string ScriptPluginPath()"):
            a = a[1:]
        if name == "ScriptPluginPath" and a and a[-1] == "}":
            a = a[:-1]
        diff = [l for l in difflib.unified_diff(a, b, "old (renames applied)", "new", lineterm="", n=0) if not l.startswith(("---", "+++", "@@"))]
        added_lines = [l[1:] for l in diff if l.startswith("+")]
        removed = sum(1 for l in diff if l.startswith("-"))
        total_added += len(added_lines)
        total_removed += removed
        print(f"=== {name}: {len(a)} old statement(s), {len(b)} new, {removed} removed, {len(added_lines)} added")
        for l in diff:
            print("   ", l)
        want_old, want_new, want_added = EXPECTED[name]
        if (len(a), len(b)) != (want_old, want_new):
            refusals.append(f"{name} has {len(a)} old and {len(b)} new statement(s), expected {want_old} and {want_new}")
        if removed != 0:
            refusals.append(f"{name} has {removed} line(s) of the old text removed")
        if added_lines != want_added:
            refusals.append(f"{name} adds {added_lines}, expected exactly {want_added}")
    print(f"=== total after the renames: {total_removed} line(s) removed, {total_added} line(s) added")
    return refusals


def main(argv):
    if len(argv) not in (2, 3) or (len(argv) == 3 and argv[2] != "--control"):
        print("usage: c5-lift-diff.py <base commit, cc5c34b> [--control]", file=sys.stderr)
        return 2
    old = old_texts(argv[1])
    new = new_texts()
    if len(argv) == 2:
        refusals = compare(old, new)
        for r in refusals:
            print("REFUSED:", r)
        return 1 if refusals else 0

    # THE CONTROL: the check must be able to refuse. Each planted edit is made to the NEW text in memory, one at a time, and must be refused for the reason it plants.
    planted = [
        ("a changed argument", "LoadStartupWorld", "sceneManager.AdoptLoaded(startupScene);", 'sceneManager.AdoptLoaded("x");'),
        ("a deleted statement", "ScriptPluginPath", "return name;", ""),
        ("a statement slipped in beside the result's", "LoadStartupWorld", "return result;", "result.attempted = true; return result;"),
    ]
    broken = False
    for what, name, old_text, new_text in planted:
        if new[name].count(old_text) != 1:
            print(f"CONTROL BROKEN: the text to plant ({old_text!r}) is not once in {name}")
            broken = True
            continue
        edited = dict(new)
        edited[name] = new[name].replace(old_text, new_text)
        print(f"--- planted: {what} in {name}")
        refusals = compare(old, edited)
        for r in refusals:
            print("REFUSED:", r)
        if not refusals:
            print(f"CONTROL BROKEN: {what} was accepted as a move")
            broken = True
    if broken:
        return 1
    print("=== control: all planted edits were refused")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
