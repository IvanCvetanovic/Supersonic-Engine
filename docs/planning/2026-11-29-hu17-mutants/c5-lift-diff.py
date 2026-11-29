#!/usr/bin/env python3
"""THE MOVE, SHOWN (HU17 C5; committed so that the owner can run it from git).

A diff of the OLD text of the three things C5 moved out of the SupersonicApp constructor and its anonymous namespace (`git show <base>:src/core/SupersonicApp.cpp`:
`scriptPluginPath()`, the two statements that publish `ContactTracker*` and `SceneManager*`, and the startup block that loads the scene, adopts it and goes into Play)
and the NEW text (`src/core/ScriptPluginPath.cpp`, `SimulationDriver::PublishContext` in `src/core/SimulationDriver.cpp`, `LoadStartupWorld` in `src/core/StartupWorld.cpp`),
after normalising ONLY the renames a move forces (`scriptPluginPath` to `ScriptPluginPath`; the app's members `m_registry`, `m_sceneManager`, `m_playMode` to the
arguments of the same names, or `m_p.registry` and so on in the driver; the gate's condition to the argument that carries it). Comments are removed and each
statement is put on a line of its own, so the diff is of code.

usage, from the repository root:
    python3 -I docs/planning/2026-11-29-hu17-mutants/c5-lift-diff.py cc5c34b
expected at the stage's tip: "=== total after the renames: 0 line(s) removed, 5 line(s) added" (the gate's condition is `hasSceneOrIsGame` by a rename, and the function adds
`StartupWorldResult result;`, `result.attempted = true;`, `result.loaded = loaded;`, `result.started = started;`, `return result;`); PublishContext and ScriptPluginPath differ by nothing.
`<base commit>` must be cc5c34b (the commit before the move: the text of the constructor it moved from).
"""
import re
import subprocess
import sys
import difflib

base = sys.argv[1]
old_app = subprocess.run(["git", "show", f"{base}:src/core/SupersonicApp.cpp"], capture_output=True, text=True, check=True).stdout
new_plugin = open("src/core/ScriptPluginPath.cpp").read()
new_driver = open("src/core/SimulationDriver.cpp").read()
new_startup = open("src/core/StartupWorld.cpp").read()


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


old = {}
old["ScriptPluginPath"] = between(old_app, "std::string scriptPluginPath() {", "} // namespace\n\nSupersonicApp::SupersonicApp(")
old["PublishContext"] = between(old_app, "    m_registry.ctx().insert_or_assign<ContactTracker*>(&m_contactTracker);",
                                "    // And the window, for the same reason again") 
old["LoadStartupWorld"] = between(old_app, "    if (m_manifest.isGame || !m_options.scenePath.empty()) {\n        // A game whose world comes from a LAYER",
                                  "    // False only for a replay file that did not load")

new = {}
for name, text, sig in [("ScriptPluginPath", new_plugin, "std::string ScriptPluginPath() {"),
                        ("PublishContext", new_driver, "void SimulationDriver::PublishContext() {"),
                        ("LoadStartupWorld", new_startup, "StartupWorldResult LoadStartupWorld(")]:
    b = text.index(sig)
    e = text.index("\n}\n", b) + 3
    new[name] = text[b:e]

renames = {
    "ScriptPluginPath": [(r"\bscriptPluginPath\b", "ScriptPluginPath")],
    "PublishContext": [(r"\bm_registry\b", "m_p.registry"), (r"\bm_contactTracker\b", "m_p.contactTracker"), (r"\bm_sceneManager\b", "m_p.sceneManager")],
    "LoadStartupWorld": [(r"m_manifest\.isGame \|\| !m_options\.scenePath\.empty\(\)", "hasSceneOrIsGame"), (r"\bm_registry\b", "registry"),
                         (r"\bm_sceneManager\b", "sceneManager"), (r"\bm_playMode\b", "playMode")],
}

total_added = 0
total_removed = 0
for name in ["ScriptPluginPath", "PublishContext", "LoadStartupWorld"]:
    a = statements(old[name])
    for pattern, replacement in renames[name]:
        a = [re.sub(pattern, replacement, line) for line in a]
    b = statements(new[name])
    # the function's own signature line (new) is not a statement of the moved text; the old block has none, and a trailing closing brace is the function's
    while b and (b[0].startswith(("std::string ScriptPluginPath()", "void SimulationDriver::PublishContext()", "StartupWorldResult LoadStartupWorld("))
                 or b[0].startswith(("const std::string& startupScene", "const std::string& startupScene, bool"))):
        b = b[1:]
    if b and b[-1] == "}":
        b = b[:-1]
    if name == "ScriptPluginPath" and a and a[0].startswith("std::string ScriptPluginPath()"):
        a = a[1:]
    if name == "ScriptPluginPath" and a and a[-1] == "}":
        a = a[:-1]
    diff = [l for l in difflib.unified_diff(a, b, "old (renames applied)", "new", lineterm="", n=0) if not l.startswith(("---", "+++", "@@"))]
    added = sum(1 for l in diff if l.startswith("+"))
    removed = sum(1 for l in diff if l.startswith("-"))
    total_added += added
    total_removed += removed
    print(f"=== {name}: {len(a)} old statement(s), {len(b)} new, {removed} removed, {added} added")
    for l in diff:
        print("   ", l)
print(f"=== total after the renames: {total_removed} line(s) removed, {total_added} line(s) added")
