#!/usr/bin/env python3
"""Planted defects for S33 (the command-line export and the notices). Each is one textual replacement that must match exactly
once; the check named must then fail. The source is restored after every row (and on an interrupt), and a patch of each is
written beside.

    python3 docs/planning/2026-12-24-s33-mutants/tools/run_mutants.py --build <Release build tree> [--only M01,M05]

Run it from the repository root, with a configured build tree. A row's check is a suite, or "package": tools/verify-package.sh
with the built editor. It rebuilds what it changed from the restored sources at the end."""
import argparse
import difflib
import pathlib
import subprocess
import sys

PACKAGER = "src/editor/GamePackager.cpp"
COMMAND = "src/editor/ExportCommand.cpp"
RUNNER = "src/editor/ExportRunner.cpp"
MAIN = "src/main.cpp"

MUTANTS = [
    ("M01", "a root with no licences/index.tsv is taken anyway", PACKAGER,
     "if (!candidate.empty() && fs::is_regular_file(candidate / index, ec)) {", "if (!candidate.empty()) {", "test_packaging"),
    ("M02", "a text the index names and licences/ lacks is not noticed", PACKAGER,
     'if (!fs::is_regular_file(from / "licences" / ExportPathFromUtf8(name), ec)) missing("licences/" + name);',
     "if (name.empty()) missing(name);", "test_packaging"),
    ("M03", "\"Notices\": false is ignored by the packager", PACKAGER,
     "if (options.notices) {", "if (true) {", "test_packaging"),
    ("M04", "the preset's Notices never reaches the options", RUNNER,
     "out.notices = preset.notices;\n", "\n", "test_exportpreset"),
    ("M05", "--package packages with no scene", COMMAND,
     "if (options.writeManifest && options.startupScene.empty()) {", "if (false) {", "test_exportpreset"),
    ("M06", "--package's folder does not replace the preset's Output", COMMAND,
     "options.outputFolder = out;\n", "\n", "test_exportpreset"),
    ("M07", "a partial package exits as a refusal", COMMAND,
     "report.status == PackageReport::Status::Partial ? 1 : 2;", "report.status == PackageReport::Status::Partial ? 2 : 2;",
     "test_exportpreset"),
    ("M08", "a flag given twice is allowed", COMMAND,
     "if (option->given) {", "if (false) {", "test_exportpreset"),
    ("M09", "another program's flag on the line is ignored", COMMAND,
     'if (option == nullptr) {\n            error = "\'" + argument + "\' cannot be given with --package";\n            return false;',
     "if (option == nullptr) {\n            continue;", "test_exportpreset"),
    ("M10", "--import-assets runs before the line is refused (the order this card fixed)", MAIN,
     "    if (!options.ok) {", "    if (!options.ok && !options.importAssets) {", "package"),
    ("M11", "the command line is not strict: a refusal writes anyway", RUNNER,
     "out.strict = true;", "out.strict = false;", "package"),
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
    built = set()
    for name, what, source, old, new, check in MUTANTS:
        if wanted and name not in wanted:
            continue
        path = pathlib.Path(source)
        original = path.read_text()
        if original.count(old) != 1:
            sys.exit(f"{name}: the text to replace matches {original.count(old)} times in {source}")
        mutated = original.replace(old, new)
        diff = difflib.unified_diff(original.splitlines(True), mutated.splitlines(True), "a/" + source, "b/" + source)
        (here / "patches" / f"{name}.patch").write_text("".join(diff))
        target = "SupersonicEngine" if check == "package" else check
        built.add(target)
        try:
            path.write_text(mutated)
            build = run(["cmake", "--build", args.build, "-j", "2", "--target", target])
            if build.returncode != 0:
                print(f"{name}: does not build (not counted): {what}")
                survivors.append(name)
                continue
            try:
                if check == "package":
                    result = run(["bash", "tools/verify-package.sh", "--exe",
                                  str(pathlib.Path(args.build) / "SupersonicEngine")], timeout=900)
                    lines = [l for l in result.stdout.splitlines() if l.startswith("FAILED")]
                    last = lines[0][:160] if lines else result.stderr[-200:]
                else:
                    result = run([str(pathlib.Path(args.build) / "tests" / check)], timeout=600)
                    last = result.stdout.strip().splitlines()[-1] if result.stdout.strip() else result.stderr[-200:]
                caught = result.returncode != 0
            except subprocess.TimeoutExpired:
                caught, last = True, "timed out"
            print(f"{name}: {'caught' if caught else 'SURVIVED'} by {check} ({last}): {what}", flush=True)
            if not caught:
                survivors.append(name)
        finally:
            path.write_text(original)
    if built:
        run(["cmake", "--build", args.build, "-j", "2", "--target", *sorted(built)])
    print("survivors: " + (", ".join(survivors) if survivors else "none"))
    return 1 if survivors else 0


if __name__ == "__main__":
    sys.exit(main())
