# The planted faults of S20R (checkpoint saves). Run from the checkout's root with a built tree:  python3 docs/planning/2026-12-24-s20r-mutants/mutate.py build-w [id ...]
# Each fault is one textual change to one file; test_checkpoint is built and run, the change is written to patches/<id>.patch and reverted.
import pathlib, subprocess, sys

ROOT = pathlib.Path(__file__).resolve().parents[3]
HERE = pathlib.Path(__file__).resolve().parent

MUTANTS = [
    ("m1", "src/core/RuntimeState.cpp", "a body's sleep timer does not come back",
     [("            body->sleepTimer = b.timer;\n", "")]),
    ("m2", "src/core/SimulationDriver.cpp", "the pacer's remainder does not come back",
     [("        m_p.pacer.RestoreAccumulator(driver.accumulator);\n", "")]),
    ("m3", "src/core/EventQueue.cpp", "a restore announces SCENE_LOADED as any load does",
     [("state.deliveredGeneration = sceneLoadedOwed ? 0 : now;", "state.deliveredGeneration = sceneLoadedOwed ? 0 : 0;\n    (void)now;")]),
    ("m4", "src/core/SimulationDriver.cpp", "the contact tracker's memory does not come back",
     [("        m_p.contactTracker.Restore(driver.contacts);\n", "")]),
    ("m5", "src/core/ContactTracker.cpp", "exits after a restore are walked in the rebuilt set's order",
     [("} else if (!m_resumeOrder.empty()) {", "} else if (false) {")]),
    ("m6", "src/core/RuntimeState.cpp", "the pools are not put back in order",
     [("    restoreOrder(registry, block, false);\n", "")]),
    ("m7", "src/core/SceneSerializer.cpp", "entities come back under new handles",
     [("    if (runtime != nullptr) RuntimeState::ResetEntities(registry, *runtime);\n", "")]),
    ("m8", "src/core/SaveGame.cpp", "a Gameplay write carries the block too",
     [("            if (options.mode == SnapshotMode::Runtime) {", "            if (true) {")]),
    # The review fix pass: the substitution count, and three restored values that no case held.
    ("m9", "src/core/ComponentCodec.cpp", "a value jsonSafe replaces is not counted",
     [("    NoteSubstitution(field);\n", "")]),
    ("m10", "src/core/FiniteNumbers.cpp", "a value the number facet replaces is not counted",
     [("    NoteSubstitution();\n", "")]),
    ("m11", "src/core/CameraRigCodec.cpp", "a default the camera rig writer puts in is not counted",
     [('if (!(kept == value)) NoteSubstitution("a camera rig or parallax value");', "(void)value;")]),
    ("m12", "src/core/SaveGame.cpp", "a Gameplay write is refused over a substitution too",
     [("options.mode == SnapshotMode::Runtime && substitutions.Count() > 0", "substitutions.Count() > 0")]),
    ("m13", "src/core/RuntimeState.cpp", "a world hold held by name does not come back",
     [("        dial.worldHeld = block.worldHeld;\n", "")]),
    ("m14", "src/core/RuntimeState.cpp", "an owed SCENE_LOADED is not delivered after a restore",
     [("EventQueue::Restore(registry, block.events, block.sceneLoadedOwed);", "EventQueue::Restore(registry, block.events, false);")]),
    ("m15", "src/core/RuntimeState.cpp", "a camera rig's zoom velocity does not come back",
     [("            rig->zoomVelocity = r.zoomVelocity;\n", "")]),
]


def run(command, cwd, limit):
    try:
        done = subprocess.run(command, cwd=cwd, capture_output=True, text=True, timeout=limit)
        return done.returncode, (done.stdout + done.stderr)
    except subprocess.TimeoutExpired:
        return 124, "timed out"


def main():
    tree = ROOT / sys.argv[1]
    wanted = set(sys.argv[2:])
    for ident, name, what, changes in MUTANTS:
        if wanted and ident not in wanted:
            continue
        path = ROOT / name
        original = path.read_text()
        text = original
        for old, new in changes:
            assert text.count(old) == 1, (ident, old[:50], text.count(old))
            text = text.replace(old, new)
        try:
            path.write_text(text)
            (HERE / "patches" / f"{ident}.patch").write_text(
                subprocess.run(["git", "diff", "--", name], cwd=ROOT, capture_output=True, text=True).stdout)
            code, out = run(["ninja", "-C", str(tree), "-j", "2", "test_checkpoint"], ROOT, 900)
            if code != 0:
                print(f"{ident}: DID NOT BUILD: {what}")
                print("\n".join([l for l in out.splitlines() if "error" in l][:3]))
                continue
            code, out = run([str(tree / "tests" / "test_checkpoint")], ROOT, 300)
            told = [l for l in out.splitlines() if "checks, " in l or "timed out" in l]
            print(f"{ident}: {'KILLED' if code != 0 else 'ALIVE'} (exit {code}): {what}")
            for line in told[:2]:
                print("     ", line.strip()[:170])
        finally:
            path.write_text(original)


main()
