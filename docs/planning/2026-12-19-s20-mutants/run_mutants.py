#!/usr/bin/env python3
"""S20 mutation pass: apply one source mutation at a time to a scratch worktree, build the gate suites, run them, record which caught it.

    python3 run_mutants.py --worktree /tmp/w4-mut-s20 --build build [--only M01,M05] [--out results.tsv] [--patches patches]

The worktree is a `git worktree add --detach` of the commit under test and has its own build folder (configured Release, SUPERSONIC_WERROR=ON). Each mutant is
an exact textual replacement (each `old` must occur exactly once, or the run stops: a mutation that no longer applies must not read as a survivor). After a
mutant the tree is restored with `git checkout -- .`. A mutant that does not build is recorded as BUILD-FAIL (the compiler caught it, which counts as killed
but says nothing about the suites). Needs no display and no device.
"""
import argparse
import os
import subprocess
import sys

SUITES = ["test_userdata", "test_savegame", "test_json", "test_serialize", "test_launchoptions", "test_assetdatabase", "test_prefabtree"]

UF = "src/platform/UserFile.cpp"
PS = "src/core/PlayerSettings.cpp"

# (id, [(file, old, new), ...], what it breaks)
MUTANTS = [
    ("M01", [(UF, 'openFile(candidate, "wbx", L"wbx")', 'openFile(candidate, "wb", L"wb")')],
     "the temp is no longer made by exclusive create: a name that exists is overwritten, so two writers share a temp"),
    ("M02", [(UF, "        if (sync) {\n            ok = syncStream(file, syncError);", "        if (sync && false) {\n            ok = syncStream(file, syncError);")],
     "the temp is flushed but never fsynced"),
    ("M03", [(UF, "    if (options.sync) {\n        std::string syncError;\n        if (!SyncFolder(", "    if (false) {\n        std::string syncError;\n        if (!SyncFolder(")],
     "the folder is never synced after the rename"),
    ("M04", [(UF, "if (::stat(target.c_str(), &existing) == 0) ::chmod(temp.c_str(), existing.st_mode & 07777);", "(void)existing;")],
     "the replaced file's permission bits are no longer copied to the new one"),
    ("M05", [(UF, "const bool worth = options.backupIf ? options.backupIf(old.text) : !old.text.empty();", "const bool worth = !old.text.empty();")],
     "the caller's backupIf is ignored: any non-empty file replaces a good .bak"),
    ("M06", [(UF, "    if (options.staleAfterSeconds > 0) {", "    if (false) {")],
     "a file's own stale temps are never swept"),
    ("M07", [(UF, "if (!ec && sizeAfter == sizeBefore && timeAfter == timeBefore && text.size() == sizeBefore) {",
             "if (true || (!ec && sizeAfter == sizeBefore && timeAfter == timeBefore && text.size() == sizeBefore)) {")],
     "ReadWhole never notices that the file changed under the read"),
    ("M08", [(UF, "fs::file_time_type oldest = fs::file_time_type::max();", "fs::file_time_type oldest = fs::file_time_type::min();"),
             (UF, "            if (modified < oldest) {", "            if (modified > oldest) {")],
     "when all sixteen .bad-N are taken the NEWEST is replaced instead of the oldest"),
    ("M09", [(UF, "if (primary.status == ReadStatus::Missing) return out;", "if (false) return out;")],
     "a missing primary falls through to the .bak: a first run reads a stale backup"),
    ("M10", [(UF, "const bool moveIt = primary.ok() || primary.status == ReadStatus::NotAFile || primary.status == ReadStatus::TooLarge;", "const bool moveIt = true;")],
     "an unreadable (permission) primary is moved aside as if it were damaged"),
    ("M11", [("src/platform/ExecutablePath.cpp", "if (part.front() == '.') return refuse(\"a part of the name begins with a dot", "if (false) return refuse(\"a part of the name begins with a dot")],
     "a file name under the user folder may begin with a dot, '..' included"),
    ("M12", [("src/platform/ExecutablePath.cpp", "if (isDeviceName(part)) return refuse(", "if (false && isDeviceName(part)) return refuse(")],
     "a Windows device name (con, nul, com1) is accepted as a file name"),
    ("M13", [("src/platform/ExecutablePath.cpp", "if (overridden && !base.is_absolute()) return {};", "(void)overridden;")],
     "a relative user-data override is used (relative to wherever the process started)"),
    ("M14", [("src/core/JsonWriter.hpp", "if (static_cast<int>(m_frames.size()) >= Parser::kMaxDepth) {", "if (static_cast<int>(m_frames.size()) > Parser::kMaxDepth) {")],
     "the writer allows one level more than the parser reads: a document it writes does not read"),
    ("M15", [("src/core/JsonWriter.hpp", 'if (!std::isfinite(value)) return "null";', 'if (!std::isfinite(value)) return "0";')],
     "a non-finite number is written as 0, not null"),
    ("M16", [("src/core/JsonWriter.hpp", "if (!frame.names.insert(name).second) return fail(", "if (false && !frame.names.insert(name).second) return fail(")],
     "a key written twice in one object is accepted"),
    ("M17", [("src/core/LaunchOptions.cpp", "options.userDataRoot = absolute.string();", "options.userDataRoot = raw;")],
     "--user-data is not made absolute where it is typed"),
    ("M18", [(PS, " || !validSize(size)) {", ") {")],
     "a window or mode size pair is not held to IsUsableWindowSize"),
    ("M19", [(PS, "next.m_version = std::max({next.m_version, fileVersion, kVersion});", "next.m_version = std::max(next.m_version, kVersion);")],
     "a newer file's Version is lost, so a save writes it back as this build's"),
    ("M20", [(PS, "                window->SetFullscreen(true);\n                requested(what, size + \" is not offered by this monitor; covering it at its current mode\");",
             "                requested(what, size + \" is not offered by this monitor; covering it at its current mode\");")],
     "a fullscreen mode the monitor lacks asks for nothing (the SetFullscreen(true) fall-back is gone) but the report says it did"),
    ("M21", [(PS, "manifest.fitWindowToMonitor = 0.0f;", ";")],
     "ApplyToManifest leaves fitWindowToMonitor on, which overrides the player's window size"),
    ("M22", [(PS, "        return probe.Parse(existing, report);", "        probe.Parse(existing, report);\n        return true;")],
     "Save backs up a primary that does not read as settings, so damage replaces the last good file"),
    ("M23", [("src/core/InputMap.cpp", "    if (!Input::ApplyMapKeepingBinds(g_authored.Overlay(changes))) {", "    Input::ApplyMapKeepingBinds(g_authored.Overlay(changes));\n    if (false) {")],
     "ImportPlayerControls reports success while a replay refused the controls"),
    ("M24", [(PS, "        if (IsReservedName(key)) continue;\n        if (!validName(key)) {", "        if (true) continue;\n        if (!validName(key)) {")],
     "a game's own (unknown) keys are dropped on read, so a save loses them"),
    ("M25", [(PS, "if (fullscreenRefresh && !refreshOk) leave(", "if (false && fullscreenRefresh && !refreshOk) leave(")],
     "Serialize writes a refresh rate that Parse refuses, so what was written reads back with a warning"),
    ("M26", [("src/core/AtomicFile.cpp", "    UserFile::SyncFile(m_temp);", "    (void)m_temp;")],
     "AtomicFile no longer syncs its temporary before the rename"),
]


def run(cmd, cwd, timeout=1800):
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, timeout=timeout)


def apply(worktree, edits):
    for rel, old, new in edits:
        path = os.path.join(worktree, rel)
        text = open(path, encoding="utf-8").read()
        if text.count(old) != 1:
            sys.exit("the mutation no longer applies to %s: %d occurrence(s) of %r" % (rel, text.count(old), old[:70]))
        open(path, "w", encoding="utf-8").write(text.replace(old, new))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--worktree", required=True)
    ap.add_argument("--build", default="build")
    ap.add_argument("--only", default="")
    ap.add_argument("--out", default="results.tsv")
    ap.add_argument("--patches", default="patches")
    ap.add_argument("--jobs", default="2")
    args = ap.parse_args()
    only = [x for x in args.only.split(",") if x]
    os.makedirs(args.patches, exist_ok=True)
    out = open(args.out, "a", encoding="utf-8")
    for ident, edits, what in MUTANTS:
        if only and ident not in only:
            continue
        run(["git", "checkout", "--", "."], args.worktree)
        run(["git", "clean", "-fdq"], args.worktree)    # a mutant can make a stray file (M13 makes a folder named after the relative override) that would fail every later run
        apply(args.worktree, edits)
        patch = run(["git", "diff"], args.worktree).stdout
        open(os.path.join(args.patches, ident + ".patch"), "w", encoding="utf-8").write(patch)
        build = run(["ninja", "-C", args.build, "-j" + args.jobs] + SUITES, args.worktree)
        caught = []
        if build.returncode != 0:
            verdict = "BUILD-FAIL"
            note = (build.stdout + build.stderr).strip().splitlines()[-1][:160] if (build.stdout + build.stderr).strip() else ""
        else:
            for suite in SUITES:
                try:
                    r = run([os.path.join(args.build, "tests", suite)], args.worktree, timeout=600)
                    code = r.returncode
                except subprocess.TimeoutExpired:
                    code = 124
                if code not in (0, 77):
                    caught.append("%s(%d)" % (suite, code))
            verdict = "KILLED" if caught else "SURVIVED"
            note = ""
        line = "\t".join([ident, verdict, ",".join(caught), what, note])
        print(line, flush=True)
        out.write(line + "\n")
        out.flush()
        run(["git", "checkout", "--", "."], args.worktree)
        run(["git", "clean", "-fdq"], args.worktree)


if __name__ == "__main__":
    main()
