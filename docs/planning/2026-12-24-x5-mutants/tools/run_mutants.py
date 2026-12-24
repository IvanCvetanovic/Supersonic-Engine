#!/usr/bin/env python3
"""Planted defects for X5 (export presets). Each is one textual replacement that must match exactly once; the suite named
must then fail. The source is restored after every row (and on an interrupt), and a patch of each is written beside.

    python3 docs/planning/2026-12-24-x5-mutants/tools/run_mutants.py --build <Release build tree> [--only M01,M05]

Run it from the repository root, with a configured build tree. It rebuilds the two suites as it goes and leaves them
rebuilt from the restored sources."""
import argparse
import difflib
import pathlib
import subprocess
import sys

PACKAGER = "src/editor/GamePackager.cpp"
PRESET = "src/core/ExportPreset.cpp"
RUNNER = "src/editor/ExportRunner.cpp"

MUTANTS = [
    ("M01", "refusal 1: a missing executable is not looked for", PACKAGER,
     "if (exe.empty() || !fs::exists(exe, ec)) {", "if (exe.empty()) {", "test_packaging"),
    ("M02", "refusal 2: an output folder that cannot be made is not noticed", PACKAGER,
     "    fs::create_directories(out, ec);\n    if (ec) {\n        const std::string reason", "    fs::create_directories(out, ec);\n    if (false) {\n        const std::string reason", "test_packaging"),
    ("M03", "refusal 3: inside assets/ is allowed, only assets/ itself refused", PACKAGER,
     "if (isWithin(out, root / source, false))", "if (isWithin(out, root / source, true))", "test_packaging"),
    ("M04", "refusal 4: somebody else's folder is taken for ours", PACKAGER,
     "if (found == Previous::NotOurs) {", "if (false) {", "test_packaging"),
    ("M05", "refusal 5: what the manifest names need not be in the package", PACKAGER,
     "if (name.empty() || planned.count(nameOf(name)) != 0) continue;", "if (true) continue;", "test_packaging"),
    ("M06", "refusal 6: RequireTrees is ignored", PACKAGER,
     "if (options.requireTrees && !missingTrees.empty()) {", "if (false) {", "test_packaging"),
    ("M07", "refusal 7: a package without shaders is allowed", PACKAGER,
     'return path.rfind("assets/shaders/", 0) == 0; }))', 'return !path.empty(); }))', "test_packaging"),
    ("M08", "excludes are not applied", PACKAGER,
     "return MatchExportPattern(pattern, item.to); });", "return false && MatchExportPattern(pattern, item.to); });", "test_packaging"),
    ("M09", "the clean-up follows a link to its parent", PACKAGER,
     "if (fs::symlink_status(at, ec).type() != fs::file_type::directory) return true;",
     "if (fs::status(at, ec).type() != fs::file_type::directory) return true;", "test_packaging"),
    ("M10", "the manifest says complete before anything is written", PACKAGER,
     "packageManifestText(pending, false)", "packageManifestText(pending, true)", "test_packaging"),
    ("M11", "a preset's unknown key is let through", PRESET,
     'error = "unknown key \\"" + key + "\\"";\n            return false;\n', '', "test_exportpreset"),
    ("M12", "a '..' part is a relative path", PRESET,
     'if (part == "." || part == "..")', 'if (part == ".")', "test_exportpreset"),
    ("M13", "a preset's fonts are loaded into the editor when it is read", RUNNER,
     "const UIFonts::Table read = UIFonts::ReadTable((projectRoot / table).string());",
     "UIFonts::LoadTable((projectRoot / table).string());\n            const UIFonts::Table read = UIFonts::ReadTable((projectRoot / table).string());",
     "test_exportpreset"),
]


def run(command, **kwargs):
    return subprocess.run(command, capture_output=True, text=True, **kwargs)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", required=True)
    parser.add_argument("--only")
    args = parser.parse_args()
    here = pathlib.Path(__file__).resolve().parent.parent
    wanted = args.only.split(",") if args.only else None
    survivors = []
    for name, what, source, old, new, suite in MUTANTS:
        if wanted and name not in wanted:
            continue
        path = pathlib.Path(source)
        original = path.read_text()
        if original.count(old) != 1:
            sys.exit(f"{name}: the text to replace matches {original.count(old)} times in {source}")
        mutated = original.replace(old, new)
        diff = difflib.unified_diff(original.splitlines(True), mutated.splitlines(True), "a/" + source, "b/" + source)
        (here / "patches" / f"{name}.patch").write_text("".join(diff))
        try:
            path.write_text(mutated)
            build = run(["cmake", "--build", args.build, "-j", "2", "--target", suite])
            if build.returncode != 0:
                print(f"{name}: does not build (not counted): {what}")
                survivors.append(name)
                continue
            try:
                result = run([str(pathlib.Path(args.build) / "tests" / suite)], timeout=600)
                caught = result.returncode != 0
                last = result.stdout.strip().splitlines()[-1] if result.stdout.strip() else result.stderr[-200:]
            except subprocess.TimeoutExpired:
                caught, last = True, "timed out"
            print(f"{name}: {'caught' if caught else 'SURVIVED'} by {suite} ({last}): {what}")
            if not caught:
                survivors.append(name)
        finally:
            path.write_text(original)
    run(["cmake", "--build", args.build, "-j", "2", "--target", "test_packaging", "test_exportpreset"])
    print("survivors: " + (", ".join(survivors) if survivors else "none"))
    return 1 if survivors else 0


if __name__ == "__main__":
    sys.exit(main())
