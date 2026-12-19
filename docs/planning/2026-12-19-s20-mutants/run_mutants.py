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
    ("M24", [(PS, "        keepOrNote(next.m_extras, key, root[key], overflowed);", "        (void)overflowed;")],
     "a game's own (unknown) keys are dropped on read, so a save loses them"),
    ("M25", [(PS, "if (fullscreenRefresh && !refreshOk) leave(", "if (false && fullscreenRefresh && !refreshOk) leave(")],
     "Serialize writes a refresh rate that Parse refuses, so what was written reads back with a warning"),
    ("M26", [("src/core/AtomicFile.cpp", "    UserFile::SyncFile(m_temp);", "    (void)m_temp;")],
     "AtomicFile no longer syncs its temporary before the rename"),
]


ES = "src/platform/ExecutablePath.cpp"
JR = "src/core/Json.hpp"
JW = "src/core/JsonWriter.hpp"
UTF8_CLAUSE = "    if ((length == 3 && code < 0x800) || (length == 4 && code < 0x10000) || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) return 0;"

# The review pass's mutants (R: the review's fixes, D: the determinism cases it added).
MUTANTS += [
    ("R01", [(UF, "    if (code == EACCES || code == EBUSY || code == EAGAIN || code == EINTR) return true;", "    if (code == EBUSY || code == EAGAIN || code == EINTR) return true;")],
     "a file another process holds for a moment (EACCES, a virus scanner) is not retried: ReadWhole answers Unreadable at the first try"),
    ("R02", [(UF, "            if (transientErrno(code)) {\n                // Held for the moment", "            if (true) {\n                // Held for the moment")],
     "every open error is retried, a permanent one included, and costs the waits"),
    ("R03", [(UF, "fs::last_write_time(chosen, fs::file_time_type::clock::now(), ec);", "(void)ec;")],
     "a file moved aside keeps its old modification time, so the oldest-first replacement of the sixteen copies counts its age, not its move"),
    ("R04", [(UF, "fs::resize_file(out.movedTo, options.maxBytes, sizeError);", "sizeError.clear();")],
     "a huge file moved aside is kept whole, not as its head"),
    ("R05", [(UF, "modified > now ? modified - now > limit : now - modified > limit", "now - modified > limit")],
     "a temp stamped in the FUTURE (a clock that was set back) is never swept"),
    ("R06", [("src/core/AtomicFile.cpp", "    if (m_sweep) sweepOnce(m_target);", "    if (m_sweep && false) sweepOnce(m_target);")],
     "AtomicFile never sweeps a file's stale temporaries"),
    ("R07", [(JR, "                        if (low >= 0xDC00 && low <= 0xDFFF) {", "                        if (false) {")],
     "a surrogate pair is not combined: it is U+FFFD and the low half is read again"),
    ("R08", [(JR, r'            else return fail("invalid \\u escape");', "            else digit = 0;")],
     "a non-hex digit in a \\u escape reads as 0 (strtoul's habit), so \\u12G4 is U+0120"),
    ("R09", [(JW, UTF8_CLAUSE, UTF8_CLAUSE.replace(" || (code >= 0xD800 && code <= 0xDFFF)", ""))],
     "a UTF-8 surrogate half (CESU-8) is taken as a valid character"),
    ("R10", [(JW, UTF8_CLAUSE, UTF8_CLAUSE.replace("(length == 3 && code < 0x800) || ", ""))],
     "an overlong three-byte form is taken as valid"),
    ("R11", [(JW, UTF8_CLAUSE, UTF8_CLAUSE.replace("(length == 4 && code < 0x10000) || ", ""))],
     "an overlong four-byte form is taken as valid"),
    ("R12", [(JW, UTF8_CLAUSE, UTF8_CLAUSE.replace(" || code > 0x10FFFF", ""))],
     "a code point past U+10FFFF (F4 90 ..) is taken as valid"),
    ("R13", [(JW, "        if ((next & 0xC0u) != 0x80u) return 0;", "        ;")],
     "a lead byte followed by a byte that is not a continuation is taken as a character"),
    ("R14", [(JW, "    if (static_cast<float>(detail::ReaderValue(text)) == value) return text;\n    for", "    return text;\n    for")],
     "FloatText does not check the reader's strtod-then-cast route: 0x15ae43fd is written as a number that reads back as the float below it"),
    ("R15", [(JW, "        if (at != std::string::npos) result.replace(at, std::char_traits<char>::length(point), \".\");", "        (void)at;")],
     "printf's locale decimal point is not put back to '.' (only a comma locale shows it)"),
    ("R16", [(PS, "    if (!anyMember) {", "    if (!anyMember && false) {")],
     "a document with no usable member ({}, or all its members damaged) is accepted and replaces a good backup"),
    ("R17", [(PS, "        if (!write(false, made, error, left)) return false;", "        (void)left;")],
     "Serialize does not retry without the layout's whitespace: a document that fits compact is refused"),
    ("R18", [(PS, "    if (made.size() > kMaxBytes) {\n        // The reader refuses", "    if (false) {\n        // The reader refuses")],
     "Serialize writes a document the reader refuses whole"),
    ("R19", [(PS, "next.volumes.size() >= kMaxVolumes && next.volumes.find(name) == next.volumes.end()", "false")],
     "a merged volume set has no limit (a file can merge 16 groups at a time for ever)"),
    ("R20", [(PS, "        else if (gains.size() >= kMaxVolumes) leave(", "        else if (false) leave(")],
     "Serialize writes more volumes than Parse takes, so a save is cut by the reader and alphabetically"),
    ("R21", [(PS, "    if (list.size() >= PlayerSettings::kMaxKeptKeys) return false;", "    if (false) return false;")],
     "the game's own keys have no limit (a file of 40,000 keys reads in minutes)"),
    ("R22", [(PS, " && Json::IsValidUtf8(name)", "")],
     "a name that is not UTF-8 is a usable name (it is written into a file that then does not read as text)"),
    ("R23", [(PS, "if (length == 0 || c < 0x20 || c == 0x7F) {", "if (length == 0) {")],
     "a warning quotes a name's control bytes raw"),
    ("R24", [(ES, "    if (isDeviceName(folder)) return {};", "    if (false && isDeviceName(folder)) return {};")],
     "a game called Con gets a folder that Windows cannot make"),
    ("R25", [(ES, "    while (!part.empty() && part.back() == ' ') part.pop_back();", "    ;")],
     "\"con .txt\" and \"nul  \" are not seen as devices"),
    ("R26", [(ES, "part[3] >= '0' && part[3] <= '9'", "part[3] >= '1' && part[3] <= '9'")],
     "COM0 and LPT0 are not seen as devices"),
    ("R27", [(ES, "bool endsLikeAFileLayerArtifact(std::string part) {\n    for (char& c : part) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);\n", "bool endsLikeAFileLayerArtifact(std::string part) {\n")],
     "\"Settings.JSON.BAK\" is not seen as a name the file layer makes (on a case-folding file system it is)"),
    ("R28", [("src/core/AtomicFile.cpp", "        if (!done.insert(target).second) return;", "        done.insert(target);")],
     "AtomicFile sweeps after every write, not once per file per run"),
    ("R29", [(UF, "        if (!ours) continue;", "        (void)ours;")],
     "the sweep takes any file that looks like a temp, another file's included"),
    # The determinism cases the review added: they must be able to fail.
    ("D01", [("src/core/Input.cpp", "bool Input::TickWasPressed(const std::string& action) {\n    if (g_replayingTick) {", "bool Input::TickWasPressed(const std::string& action) {\n    if (false) {")],
     "a replayed tick reads the live bindings: a recording is no longer the same under two players' controls"),
    ("D02", [("src/core/ViewportInfo.hpp", "inline void BeginReplayedTickViewport(entt::registry& registry, const Input::TickInput& tick) {\n    if (!tick.hasViewport) {", "inline void BeginReplayedTickViewport(entt::registry& registry, const Input::TickInput& tick) {\n    if (registry.ctx().contains<ViewportInfo>()) return;\n    if (!tick.hasViewport) {")],
     "a replayed tick keeps the live window's view instead of the recorded one: a recording no longer replays under another window"),
    ("D03", [(PS, "targets.uiScale->userScale = *uiScale;", "(void)uiScale;")],
     "the player's UI scale is never handed to UIScaleSettings"),
]

# The statement sweep: one statement or clause deleted at a time from the pure functions the review added or changed (Utf8LengthAt, CleanUtf8, readHex4 and the \u branch,
# FloatText, PrintfNumberText, isDeviceName). None of them reaches StateHash, a snapshot or a recording, so "a hash or a replay depends on its bits" is empty here; the sweep is
# kept anyway because a function that decides what a player's file says is read by every document the engine loads. W05 is equivalent by construction (see the README).
MUTANTS += [
    ("W01", [(JW, "    if (lead < 0x80) return 1;\n", "")],
     "Utf8LengthAt: an ASCII byte is no longer a one-byte character"),
    ("W02", [(JW, "    if (lead >= 0xC2 && lead <= 0xDF) {", "    if (lead >= 0xC0 && lead <= 0xDF) {")],
     "Utf8LengthAt: C0 and C1 lead a two-byte character (an overlong NUL)"),
    ("W03", [(JW, "        code = (code << 6) | (next & 0x3Fu);", "        code = (code << 6);")],
     "Utf8LengthAt: the continuation bytes add nothing to the code point, so the range checks judge the lead alone"),
    ("W04", [(JW, "    out.append(text, 0, i);\n", "")],
     "CleanUtf8: the valid prefix before the first bad byte is dropped"),
    ("W05", [(JW, "    if (i == text.size()) return text;\n", "")],
     "CleanUtf8: valid text is rebuilt instead of returned (the same bytes, one allocation more: equivalent)"),
    ("W06", [(JR, r'        if (m_pos + 4 > m_text.size()) return fail("truncated \\u escape");' + "\n", "")],
     "readHex4: an escape cut short by the end of the document is not named as such"),
    ("W07", [(JR, "                    } else if (code >= 0xDC00 && code <= 0xDFFF) {\n                        code = 0xFFFD;\n                    }", "                    }")],
     "the \\u branch: a lone low half is written as three bytes of CESU-8"),
    ("W08", [(JR, "                            m_pos = resume;\n                            code = 0xFFFD;", "                            (void)resume;\n                            code = 0xFFFD;")],
     "the \\u branch: a high half with no low half after it swallows the escape that follows it"),
    ("W09", [(JW, "    for (int digits = 1; digits <= 9; ++digits) {\n        text = detail::PrintfDigits", "    for (int digits = 1; digits <= 3; ++digits) {\n        text = detail::PrintfDigits")],
     "FloatText: the fall-back stops at three digits, short of the eight the two floats need"),
    ("W10", [(JW, "        if (back == value) break;", "        if (back == value && false) break;")],
     "PrintfNumberText: the rising precision never stops, so every number has the full digits"),
    ("W11", [(ES, "    if (dot != std::string::npos) part.resize(dot);", "    if (dot != std::string::npos && false) part.resize(dot);")],
     "isDeviceName: \"con.txt\" is no longer the device it is on Windows"),
]

# Per-mutant options: the environment the suites run under, and suites beyond SUITES. R15 is the only one a default tree cannot kill: it needs a comma locale (R15-nolocale is the same
# change run without it, to show the verdict a machine with none gets).
EXTRA = {
    "R15": {"env": {"LOCPATH": "/tmp/ss_loc"}},
    "D01": {"suites": ["test_replay"]},
    "D02": {"suites": ["test_replay"]},
}


MUTANTS.append(("R15-nolocale", [e for i, e, w in MUTANTS if i == "R15"][0], "the same change as R15, run with no comma locale on the machine: the verdict a default tree gets"))


def run(cmd, cwd, timeout=1800, env=None):
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=timeout, env=env)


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
    ap.add_argument("--check", action="store_true", help="only count the occurrences of every `old` string in the worktree (each must be 1); build and run nothing")
    args = ap.parse_args()
    only = [x for x in args.only.split(",") if x]
    if args.check:
        bad = 0
        for ident, edits, what in MUTANTS:
            for rel, old, new in edits:
                n = open(os.path.join(args.worktree, rel), encoding="utf-8").read().count(old)
                if n != 1:
                    bad += 1
                    print("%s: %d occurrence(s) in %s of %r" % (ident, n, rel, old[:70]))
        print("%d mutants, %d that do not apply" % (len(MUTANTS), bad))
        sys.exit(1 if bad else 0)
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
        options = EXTRA.get(ident, {})
        suites = SUITES + options.get("suites", [])
        env = dict(os.environ, **options["env"]) if "env" in options else None
        build = run(["ninja", "-C", args.build, "-j" + args.jobs] + suites, args.worktree)
        caught = []
        if build.returncode != 0:
            verdict = "BUILD-FAIL"
            note = (build.stdout + build.stderr).strip().splitlines()[-1][:160] if (build.stdout + build.stderr).strip() else ""
        else:
            for suite in suites:
                try:
                    r = run([os.path.join(args.build, "tests", suite)], args.worktree, timeout=600, env=env)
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
