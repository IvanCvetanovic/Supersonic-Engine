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


# ---- Round 2 (S20 steps 4 to 6: save slots, rotation, migration, restore, replay) -----------------------------------------------------------------------------------------------
# Ids are `r2-NN` and the patches `patches/r2-NN.patch`. They run against R2_SUITES (below), which is the suites that carry round 2's claims, and `--round r2` selects them. The last
# eleven (r2-40 to r2-50) are the statement sweep: one statement or clause deleted at a time from the pure functions a slot's bytes or a replay's line depend on.
SG = "src/core/SaveGame.cpp"
SM = "src/core/SceneManager.cpp"
SMH = "src/core/SceneManager.hpp"
SS = "src/core/SceneSerializer.cpp"
RS = "src/core/RecordingSession.cpp"
R2_SUITES = ["test_savegame", "test_userdata", "test_scenemanager", "test_serialize", "test_replay", "test_simdriver"]

MUTANTS += [
    ("r2-01", [(SG, "for (int g = generations - 2; g >= 1; --g) {", "for (int g = 1; g <= generations - 2; ++g) {")],
     "rotation shifts the NEWEST generation first, so each shift writes over the one it should have moved next"),
    ("r2-02", [(SG, "if (!looksWhole(existing)) return false;", "if (!looksWhole(existing) && false) return false;")],
     "a damaged primary is rotated like a whole one and pushes the good generations out of the window"),
    ("r2-03", [(SG, "for (int g = generations; g < kMaxGenerations; ++g) {", "for (int g = generations + 1; g < kMaxGenerations; ++g) {")],
     "a slot that now keeps fewer generations leaves the first of the extra ones on disk"),
    ("r2-04", [(SG, "if (result.status == ReadStatus::Ok || result.status == ReadStatus::Missing || result.status == ReadStatus::TooNew) return result;",
                "if (result.status == ReadStatus::Ok || result.status == ReadStatus::TooNew) return result;")],
     "a MISSING primary is answered from an older generation: a slot the player deleted comes back"),
    ("r2-05", [(SG, "if (result.status == ReadStatus::Ok || result.status == ReadStatus::Missing || result.status == ReadStatus::TooNew) return result;",
                "if (result.status == ReadStatus::Ok || result.status == ReadStatus::Missing) return result;")],
     "a slot from a newer build is treated as damaged: moved aside and replaced by an older generation"),
    ("r2-06", [(SG, "|| c == '_' || c == '-'; }", "|| c == '_' || c == '-' || c == '/'; }")],
     "a slot name keeps a '/': it names a file in another folder"),
    ("r2-07", [(SG, 'if (!IsSafeUserRelativePath("saves/" + name + ".sav", &guard)) {', 'if (false && !IsSafeUserRelativePath("saves/" + name + ".sav", &guard)) {')],
     "a name Windows reserves (CON, NUL, COM1) is used as it is"),
    ("r2-08", [(SG, "if (envelopeText.size() > options.maxBytes) {", "if (envelopeText.size() >= options.maxBytes) {")],
     "a slot of exactly the cap is refused (off by one at the limit)"),
    ("r2-09", [(SS, "if (result.ok && restoreGlobals) applyGlobals(registry, root);", "if (false && result.ok && restoreGlobals) applyGlobals(registry, root);")],
     "the globals are not restored: the store keeps whatever the registry had"),
    ("r2-10", [(SG, 'snapshot.Set("Globals", envelope.hasGlobals ? envelope.globals : Json::Value{});', 'snapshot.Set("Globals", Json::Value{});')],
     "the envelope's Globals are never handed to the loader: a restore empties the store of a slot that had globals"),
    ("r2-11", [(SM, "            // The world is a slot's and not what the open scene's file holds: unsaved against it.\n            m_dirty = true;\n", "")],
     "a restored world is not marked unsaved against the open scene"),
    ("r2-12", [(SM, "        m_lastLoadFailed = !outResult.ok;\n        m_lastLoadMessage = outResult.message;\n        if (outResult.ok) {\n            const std::string left = m_currentPath;\n            if (!restore->scene.empty())",
                "        m_lastLoadFailed = false;\n        m_lastLoadMessage = outResult.message;\n        if (outResult.ok) {\n            const std::string left = m_currentPath;\n            if (!restore->scene.empty())")],
     "a restore that fails is not LastLoadFailed"),
    ("r2-13", [(SMH, "return m_pendingLoad || m_pendingNew || m_pendingRestore != nullptr;", "return m_pendingLoad || m_pendingNew;")],
     "HasPending leaves out a queued restore, so the tick's load-break never fires and the restore waits for another request"),
    ("r2-14", [(RS, "info->isNew ? std::string{} : (info->isRestore ? info->slot : info->to)", "info->isNew ? std::string{} : info->to")],
     "the recording names the scene a slot recorded, not the slot's label"),
    ("r2-15", [(SM, "info.isRestore = slot != nullptr;", "info.isRestore = false;")],
     "a restore's SceneLoadInfo says it was an ordinary load"),
    ("r2-16", [(SS, "const SerializationResult result = applyScene(registry, root, source);", "const SerializationResult result = applyScene(registry, root, source, LoadMode::Switch);")],
     "a restore is a Switch: the persistent entities are kept AND loaded again"),
    ("r2-17", [(SG, "if (hop == nullptr || !hop->apply) return refuse(", "if (hop == nullptr || !hop->apply) {\n            continue;\n        }\n        if (false) return refuse(")],
     "a gap in the migration table is stepped over and the file is read as if it had been migrated"),
    ("r2-18", [(SG, 'root.Set("Version", Json::Value(static_cast<double>(version + 1)));', ";")],
     "a hop does not set the version it migrated to"),
    ("r2-19", [(SG, "        for (std::size_t j = i + 1; j < text.size(); ++j) {\n            if (text[j] == '\\\\') {\n                ++j;\n            } else if (text[j] == '\"') {\n                return j + 1;\n            }\n        }",
                "        for (std::size_t j = i + 1; j < text.size(); ++j) {\n            if (text[j] == '\"') {\n                return j + 1;\n            }\n        }")],
     "List's scanner does not honour a backslash in a string: a name ending in an escaped quote ends the string early"),
    ("r2-20", [(SG, "            if (inString) {\n                if (escaped) {\n                    escaped = false;\n                } else if (c == '\\\\') {\n                    escaped = true;\n                } else if (c == '\"') {\n                    inString = false;\n                }\n                continue;\n            }\n            if (c == '\"') {\n                inString = true;\n            } else if (c == '{' || c == '[') {\n                ++depth;",
                "            if (inString && false) {\n                if (escaped) {\n                    escaped = false;\n                } else if (c == '\\\\') {\n                    escaped = true;\n                } else if (c == '\"') {\n                    inString = false;\n                }\n                continue;\n            }\n            if (c == '\"') {\n                inString = true;\n            } else if (c == '{' || c == '[') {\n                ++depth;")],
     "List's scanner counts brackets inside a string: a slot named with a '}' is skipped at the wrong place"),
    ("r2-21", [(SG, "if (lastNonSpace(tail) != '}') {", "if (false) {")],
     "List does not look at the last bytes: a slot cut short in its snapshot lists as readable"),
    ("r2-22", [(SG, "if (CleanSlotName(entry.slot) != entry.slot) {", "if (false) {")],
     "List offers a file name that Read, Delete and Restore would clean into another slot"),
    ("r2-23", [(SG, "for (int g = kMaxGenerations - 1; g >= 0; --g) {\n            const fs::path path = GenerationPath(primary, g);\n            if (!present(path)) continue;\n            result.existed = true;",
                "for (int g = 0; g < kMaxGenerations; ++g) {\n            const fs::path path = GenerationPath(primary, g);\n            if (!present(path)) continue;\n            result.existed = true;")],
     "Delete removes the slot first and the older generations after it: an interrupted delete leaves orphans"),
    ("r2-24", [(SG, "            if (fileIsAtFault) {\n                UserFile::WriteOptions put;", "            if (false) {\n                UserFile::WriteOptions put;")],
     "a recovered generation is read but never put back as the slot, so the next list still shows the damage"),
    ("r2-25", [(SG, "movedTo = UserFile::MoveAside(primary, &moveError);", "movedTo.clear();\n            (void)moveError;")],
     "a damaged primary is overwritten by the recovery instead of kept as evidence at .bad-N"),
    ("r2-26", [(SG, "        SlotInfo info = options.slot;\n        if (info.scene.empty()) {",
                "        SlotInfo info = options.slot;\n        if (info.savedAt == 0.0) info.savedAt = static_cast<double>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());\n        if (info.scene.empty()) {")],
     "the engine stamps SavedAt from the wall clock when the game gave none"),
    ("r2-27", [(SG, 'if (globals.IsObject() && (!globals["Floats"].AsObject().empty() || !globals["Strings"].AsObject().empty())) writer.Key("Globals").Tree(globals);',
                'if (globals.IsObject()) writer.Key("Globals").Tree(globals);')],
     "an empty store is written as a Globals block, so a slot of a game that never used them differs from one with none"),
    ("r2-28", [(SG, "return static_cast<double>(clock->runTick) * static_cast<double>(clock->fixedDelta);", "return static_cast<double>(clock->runTick);")],
     "RunSeconds is the tick count, not the time"),
    ("r2-29", [("src/platform/UserFile.cpp", "    if (options.beforeCommit) options.beforeCommit();\n", "")],
     "WriteAtomic never calls beforeCommit: the kill test's last step before the rename is never reached"),
    ("r2-30", [("src/platform/UserFile.cpp", "ok = ::fseeko(file, static_cast<off_t>(offset), SEEK_SET) == 0;", "ok = ::fseeko(file, static_cast<off_t>(0), SEEK_SET) == 0;")],
     "ReadRange reads from the start whatever the offset: List's tail check reads the head again"),
    ("r2-31", [(SG, 'return utf8(leaf) + "/" + clean + ".sav";', 'return utf8(folder) + "/" + clean + ".sav";')],
     "the label a recording writes is the machine's path to the slot"),
    ("r2-32", [(SS, "const SerializationResult result = applyScene(registry, root, source);\n    if (result.ok) applyPhysicsSettings(registry, root);", "const SerializationResult result = applyScene(registry, root, source);\n    if (false) applyPhysicsSettings(registry, root);")],
     "a restore does not put the physics settings (gravity, ground plane) back"),
    ("r2-33", [(SG, "read.recover = options.recover;", "read.recover = false;")],
     "Restore never recovers a damaged primary from an older generation"),
    ("r2-34", [(SM, "            if (!restore->scene.empty()) m_currentPath = restore->scene;\n", "")],
     "the slot's scene does not become the open scene"),
    ("r2-35", [(SM, "void SceneManager::RequestRestore(Json::Value snapshot, const std::string& label, const std::string& scene) {\n    m_pendingLoad = false;", "void SceneManager::RequestRestore(Json::Value snapshot, const std::string& label, const std::string& scene) {\n    ;")],
     "a restore queued after a load request leaves the load pending, so both would run"),
    ("r2-36", [(SM, "void SceneManager::RequestLoad(const std::string& path, LoadMode mode) {\n    m_pendingRestore.reset();", "void SceneManager::RequestLoad(const std::string& path, LoadMode mode) {\n    ;")],
     "a load requested after a restore leaves the restore queued, and the restore wins"),
    ("r2-37", [(SG, "if (scan.version > static_cast<double>(kVersion)) {", "if (false) {")],
     "List does not say that a slot from a newer build is too new"),
    ("r2-38", [(SG, "if (version > static_cast<double>(schema.version)) {\n            result.status = ReadStatus::TooNew;", "if (false) {\n            result.status = ReadStatus::TooNew;")],
     "a slot from a newer build is handed to the migration, which refuses it as damaged and not as too new"),
    ("r2-39", [(SG, "        if (snapshot.Has(\"Globals\")) {\n            // A hand-edited slot with a block of its own inside the snapshot: it is not the envelope's word about the globals, and is left out.",
                "        if (false) {\n            // A hand-edited slot with a block of its own inside the snapshot: it is not the envelope's word about the globals, and is left out.")],
     "a Globals block inside the Snapshot of a hand-edited slot is read as the slot's globals"),
]

# The statement sweep over the pure functions of round 2: one statement or clause at a time.
MUTANTS += [
    ("r2-40", [(SG, "    for (const char c : requested) name += nameCharacter(static_cast<unsigned char>(c)) ? c : '_';", "    for (const char c : requested) name += (nameCharacter(static_cast<unsigned char>(c)) || true) ? c : '_';")],
     "CleanSlotName: nothing is replaced"),
    ("r2-41", [(SG, "    if (name.front() == '.') name.front() = '_';\n", "")],
     "CleanSlotName: a leading dot stays"),
    ("r2-42", [(SG, "        while (!text.empty() && text.front() == ' ') text.erase(text.begin());\n", "")],
     "CleanSlotName: leading spaces are not trimmed"),
    ("r2-43", [(SG, "        while (!text.empty() && (text.back() == ' ' || text.back() == '.')) text.pop_back();", "        while (!text.empty() && text.back() == ' ') text.pop_back();")],
     "CleanSlotName: a trailing dot stays"),
    ("r2-44", [(SG, "        name.resize(kMaxSlotNameBytes);\n        trim(name);\n", "")],
     "CleanSlotName: a long name is not cut"),
    ("r2-45", [(SG, "        name = prefixed;\n", "")],
     "CleanSlotName: the prefix that makes a reserved name ordinary is computed and not used"),
    ("r2-46", [(SG, '    path += generation == 1 ? ".bak" : ".bak" + std::to_string(generation);', '    path += ".bak";')],
     "GenerationPath: every generation is .bak"),
    ("r2-47", [(SG, "    if (generation <= 0) return primary;\n", "")],
     "GenerationPath: generation 0 is .bak"),
    ("r2-48", [(SG, "    for (int version = from; version < schema.version; ++version) {", "    for (int version = from + 1; version < schema.version; ++version) {")],
     "Migrate: the first hop is skipped"),
    ("r2-49", [(SG, '    if (from > schema.version) return refuse("version " + std::to_string(from) + " is newer than the " + std::to_string(schema.version) + " this build reads");\n', "")],
     "Migrate: a version above the schema's is not refused by the table itself"),
    ("r2-50", [(SG, "        if (!hop->apply(root, &hopWhy)) return refuse(", "        if (false && !hop->apply(root, &hopWhy)) return refuse(")],
     "Migrate: a hop that refuses is taken as having worked"),
    ("r2-51", [(SG, "        if (cut) addWarning(composed.warning, \"the slot's name was cut to \" + std::to_string(kMaxDisplayNameBytes) + \" bytes\");\n", "")],
     "Compose: a cut name is not reported"),
    ("r2-52", [(SG, "    const std::string clean = Json::detail::CleanUtf8(text);\n    if (clean.size() <= limit) return clean;", "    const std::string clean = text;\n    if (clean.size() <= limit) return clean;")],
     "capText: text the game supplies is not made valid UTF-8"),
    ("r2-53", [(SG, "    while (end > 0 && (static_cast<unsigned char>(clean[end]) & 0xC0u) == 0x80u) --end;\n", "")],
     "capText: a cut may fall inside a multi-byte character"),
]

# The statement sweep, continued over the rest of the pure functions of the file: the structural scan, the header reader, the version reader and the look at a file before it is rotated.
MUTANTS += [
    ("r2-54", [(SG, "                stack.push_back(c);\n                ++scan.values;\n", "                stack.push_back(c);\n")],
     "scanStructure: a container is not counted as a value"),
    ("r2-55", [(SG, "            case ':':\n                ++scan.values;\n                break;\n", "            case ':':\n                break;\n")],
     "scanStructure: a member is not counted as a value"),
    ("r2-56", [(SG, "                if (!stack.empty() && stack.back() == '[') ++scan.values;\n", "")],
     "scanStructure: an element of an array is not counted as a value"),
    ("r2-57", [(SG, "                if (stack.size() >= kMaxDepth) {", "                if (stack.size() >= kMaxDepth && false) {")],
     "scanStructure: nesting past the parser's depth is not refused"),
    ("r2-58", [(SG, "                if (stack.empty() || stack.back() != (c == '}' ? '{' : '[')) {", "                if (stack.empty()) {")],
     "scanStructure: a bracket that closes the wrong kind is taken as matching"),
    ("r2-59", [(SG, "    if (inString) {\n        scan.error = \"a string is never closed\";\n        return scan;\n    }\n", "")],
     "scanStructure: a string that is never closed is not noticed"),
    ("r2-60", [(SG, "    if (!stack.empty()) {\n        scan.error = std::to_string(stack.size()) + \" bracket(s) are never closed", "    if (false) {\n        scan.error = std::to_string(stack.size()) + \" bracket(s) are never closed")],
     "scanStructure: brackets never closed are not noticed"),
    ("r2-61", [(SG, '    text("Scene", kMaxSceneBytes, info.scene);\n', "")],
     "readSlotInfo: the Scene is not read"),
    ("r2-62", [(SG, '    text("EngineVersion", kMaxEngineVersionBytes, info.engineVersion);\n', "")],
     "readSlotInfo: the EngineVersion is not read"),
    ("r2-63", [(SG, '    number("PlayTime", info.playTime);\n', "")],
     "readSlotInfo: the PlayTime is not read"),
    ("r2-64", [(SG, '    number("SavedAt", info.savedAt);\n', "")],
     "readSlotInfo: the SavedAt is not read"),
    ("r2-65", [(SG, "        if (!value.IsNumber() || !std::isfinite(value.AsNumber()) || value.AsNumber() < 0.0) {", "        if (!value.IsNumber() || !std::isfinite(value.AsNumber())) {")],
     "readSlotInfo: a negative time is read as it stands"),
    ("r2-66", [(SG, "    if (!std::isfinite(version) || version < 1.0 || version != std::floor(version)) {", "    if (!std::isfinite(version) || version < 1.0) {")],
     "readVersion: a Version that is not a whole number is accepted"),
    ("r2-67", [(SG, "    if (!std::isfinite(version) || version < 1.0 || version != std::floor(version)) {", "    if (!std::isfinite(version) || version < 0.0 || version != std::floor(version)) {")],
     "readVersion: Version 0 is accepted"),
    ("r2-68", [(SG, "    if (leaf.empty()) leaf = folder.parent_path().filename();\n", "")],
     "LabelFor: a folder written with a trailing separator has no leaf, and the label starts with a slash"),
    ("r2-69", [(SG, "    if (text.empty() || lastNonSpace(text) != '}') return false;", "    if (text.empty()) return false;")],
     "looksWhole: a file that does not end where a slot ends is worth keeping"),
    ("r2-70", [(SG, '    if (head.find("\\"Version\\"") == std::string::npos || head.find("\\"Slot\\"") == std::string::npos) return false;', '    if (head.find("\\"Version\\"") == std::string::npos) return false;')],
     "looksWhole: a file with no Slot at its head is worth keeping"),
    ("r2-71", [(SG, "        if (c != ' ' && c != '\\n' && c != '\\r' && c != '\\t') return c;", "        if (c != ' ' && c != '\\n' && c != '\\t') return c;")],
     "lastNonSpace: a carriage return is a character"),
]


# ---- The review pass of round 2 (S20 steps 4 to 6, 19 December 2026): rv-NN -----------------------------------------------------------------------------------------------------
# One mutant of each thing the fixes added or changed, and a statement-at-a-time sweep of the pure functions among them (PlausibleScenePath, looksWhole, scanHead's byte-order mark). They run
# against RV_SUITES: `test_savegame` alone for SaveGame.cpp, which only it uses, and the suites that load a scene for the engine's own files (EXTRA below adds them per mutant). The ids
# are `rv-NN`, the patches `patches/rv-NN.patch`, and `--round rv` selects them. A mutant a machine without a comma locale cannot kill is run under LOCPATH (RV_ENV), as round 2's were.
IS = "src/core/InterpolationSystem.cpp"
JS = "src/core/Json.hpp"
SD = "src/core/SimulationDriver.cpp"
EL = "src/core/EntityListCodec.cpp"
CR = "src/core/CameraRigCodec.cpp"
AV = "src/core/AssetVersion.hpp"
RV_SUITES = ["test_savegame"]
RV_ENV = {"LOCPATH": os.environ.get("S20_LOCPATH", "/tmp/w4d-loc")}
LOAD_SUITES = ["test_serialize", "test_scenemanager"]
MUTANTS += [
    # finding 1: a slot written between ticks holds the simulation's pose
    ("rv-01", [(SG, "            InterpolationSystem::WorldPoseScope world(registry);\n", "")], "Write serialises the frame's drawn pose, not the simulation's"),
    ("rv-02", [(IS, "    if (EventQueue::InTick(registry)) return;\n    m_state = std::make_unique<State>();", "    m_state = std::make_unique<State>();")],
     "inside a tick the pose scope still swaps the live transforms for the previous tick's"),
    ("rv-03", [(IS, "if (auto* transform = m_registry.try_get<TransformComponent>(saved.entity)) *transform = saved.transform;", ";")],
     "the pose scope leaves the world's pose in the transforms: the frame's picture is not given back"),
    ("rv-04", [(IS, "if (auto* camera = m_registry.try_get<CameraComponent>(saved.entity)) *camera = saved.camera;", ";")],
     "the pose scope does not give an interpolated camera's drawn view back"),
    ("rv-05", [(IS, "if (auto* interp = m_registry.try_get<InterpolatedTransformComponent>(saved.entity)) *interp = saved.interp;", ";")],
     "the pose scope does not give back the interpolation state (what was drawn)"),
    # findings 8, 9, 10: a world that is not a world
    ("rv-06", [(SG, "                if (!entities[i].IsObject()) return damaged(", "                if (false && !entities[i].IsObject()) return damaged(")],
     "an Entities array of numbers reads Ok and restores an empty world over the player's"),
    ("rv-07", [(SG, "if (entities.size() > EntityListCodec::kMaxSceneEntities) {", "if (entities.size() >= EntityListCodec::kMaxSceneEntities) {")],
     "the entity limit refuses one entity too early (boundary)"),
    ("rv-08", [(SG, "if (entities.size() > EntityListCodec::kMaxSceneEntities) {", "if (false && entities.size() > EntityListCodec::kMaxSceneEntities) {")],
     "Read does not refuse a slot of more entities than the registry numbers"),
    ("rv-09", [(EL, "if (objectCount > kMaxSceneEntities) {", "if (false && objectCount > kMaxSceneEntities) {")],
     "the scene codec asks the registry for more entities than it has (the heap corruption of the blocker)"),
    ("rv-10", [(EL, "if (objectCount > kMaxSceneEntities) {", "if (objectCount >= kMaxSceneEntities) {")],
     "the codec's entity limit refuses one entity too early (boundary)"),
    ("rv-11", [(SS, "if (plan.kept.size() + incoming > EntityListCodec::kMaxSceneEntities) {", "if (false && plan.kept.size() + incoming > EntityListCodec::kMaxSceneEntities) {")],
     "a Switch load keeps the persistent entities and adds a world that together is more than the registry numbers"),
    # findings 4 and 11: the snapshot is moved, not copied
    ("rv-12", [(JS, "        m_object.erase(it);\n        return taken;", "        return taken;")], "Json::Value::Take leaves the member in the object"),
    ("rv-13", [(SG, "    envelope.snapshot = Json::Value{};\n    return queueSnapshot", "    return queueSnapshot")], "a moved-from snapshot is still an empty OBJECT, so the envelope's `snapshot` reads as present"),
    ("rv-14", [(SG, "if (!Queue(**published, std::move(result.read.envelope), result.label, &why)) {", "if (!Queue(**published, result.read.envelope, result.label, &why)) {")],
     "Restore copies the snapshot into the request, as it did (the peak memory the finding measured)"),
    ("rv-15", [(SG, "Json::Value snapshot = root.Take(\"Snapshot\");", "Json::Value snapshot = root[\"Snapshot\"];")],
     "ParseEnvelope copies the snapshot out of the parsed tree: EQUIVALENT for every suite (only the peak memory differs, which the probe of the review measured, not a suite)"),
    # finding 3: a save that does not land loses no generation
    ("rv-16", [(SG, "            putTheShiftsBack();\n            // A slot with no older generation made one of the primary", "            // A slot with no older generation made one of the primary")],
     "a save whose commit fails leaves the generations shifted"),
    ("rv-17", [(SG, "if (firstWasFree && written.backedUp) {", "if (false && firstWasFree && written.backedUp) {")],
     "a failed save of a slot with no older generation leaves the copy of the primary it made"),
    ("rv-18", [(SG, "if (!written.backedUp) putTheShiftsBack();", "(void)0;")], "a save that landed with no backup leaves a gap at the first name, and the prune drops the oldest"),
    ("rv-19", [(SG, "                if (!present(GenerationPath(result.path, g))) {\n                    firstGap = g;", "                if (false) {\n                    firstGap = g;")],
     "the rotation moves over a gap a killed save left"),
    ("rv-20", [(SG, "for (int g = generations; g < kGenerationNames; ++g) {\n            const fs::path old", "for (int g = generations + 1; g < kGenerationNames; ++g) {\n            const fs::path old")],
     "the prune leaves the spare generation on disk"),
    ("rv-21", [(SG, "for (int g = firstGap - 1; g >= 1; --g) {", "for (int g = firstGap - 2; g >= 1; --g) {")], "the oldest generation is not moved up: it is written over by the one before it"),
    ("rv-22", [(SG, "                    putTheShiftsBack();\n                    rotationWarning", "                    rotationWarning")], "a rotation rename that fails halfway leaves the moves already made"),
    ("rv-23", [(SG, "                shifted.push_back(g);\n", "")], "a move is not remembered, so nothing is put back"),
    ("rv-24", [(SG, "renameReplace(GenerationPath(result.path, *it + 1), GenerationPath(result.path, *it), ignored);", "(void)ignored;")], "the undo does not rename anything back"),
    ("rv-25", [(SG, "for (auto it = shifted.rbegin(); it != shifted.rend(); ++it) {", "for (auto it = shifted.begin(); it != shifted.end(); ++it) {")], "the shifts are undone oldest first and write over each other"),
    # findings 13, 14, 15: recovery
    ("rv-26", [(SG, "const bool fileIsAtFault = primaryResult.status == ReadStatus::Damaged;", "const bool fileIsAtFault = primaryResult.status == ReadStatus::Damaged || primaryResult.status == ReadStatus::TooLarge;")],
     "a file over a limit is treated as damaged: moved aside and replaced, a smaller maxBytes loses a whole slot"),
    ("rv-27", [(SG, "UserFile::CopyAside(primary, &asideError)", "UserFile::MoveAside(primary, &asideError)")], "recovery moves the damaged file aside before the older one is in place: a kill between leaves a slot with no file"),
    ("rv-28", [(SG, "            step(\"promoted\");\n", "")], "the step after the replacement is not announced (the kill test would not stop there)"),
    ("rv-29", [(SG, "            step(\"evidence\");\n", "")], "the step after the evidence is kept is not announced"),
    ("rv-30", [(SG, "        if (replaceIt) {", "        if (false && replaceIt) {")], "a recovery reads the older generation and never puts it back as the primary"),
    ("rv-31", [(SG, "                replaceIt = false;\n", "")], "a damaged file that could not be kept as evidence is replaced all the same"),
    # findings 11, 12, TooNew, symlink: what Write refuses
    ("rv-32", [(SG, "if (scan.ok && scan.values > kMaxValues) {\n            result.error = \"the slot \"", "if (false && scan.ok && scan.values > kMaxValues) {\n            result.error = \"the slot \"")],
     "Write writes a slot Read calls TooLarge for its value count"),
    ("rv-33", [(SG, "if (scan.ok && scan.values > kMaxValues) {\n            result.error = \"the slot \"", "if (scan.ok && scan.values >= kMaxValues) {\n            result.error = \"the slot \"")],
     "Write refuses a slot of exactly the limit (boundary)"),
    ("rv-34", [(SG, "return scan.ok && scan.values <= kMaxValues;", "return scan.ok;")], "a primary Read would refuse for its value count is rotated in as a generation"),
    ("rv-35", [(SG, "if (envelopeText.size() > kMaxSlotBytes) {\n            addWarning", "if (false) {\n            addWarning")], "a Write past the default byte cap, allowed by maxBytes, does not warn that Read needs it raised"),
    ("rv-36", [(SG, "if (fs::is_symlink(fs::symlink_status(result.path, linkError))) {", "if (fs::is_symlink(fs::symlink_status(result.path, linkError)) && false) {")], "a slot that is a symlink is written through"),
    ("rv-37", [(SG, "if (existing.versionKnown && existing.version > static_cast<double>(kVersion)) {", "if (false && existing.versionKnown && existing.version > static_cast<double>(kVersion)) {")],
     "Write rotates a newer build's slot out of its window"),
    ("rv-38", [(SG, "if (existing.versionKnown && existing.version > static_cast<double>(kVersion)) {", "if (existing.versionKnown && existing.version >= static_cast<double>(kVersion)) {")],
     "Write refuses a slot of this build's own version"),
    ("rv-39", [(SG, "if (head.ok() && head.fileSize > 0) {", "if (false && head.ok() && head.fileSize > 0) {")], "the head of the existing primary is never read before a Write"),
    # finding 16, 19: List
    ("rv-40", [(SG, 'head.compare(0, 3, "\\xEF\\xBB\\xBF") == 0 ? 3 : 0;', 'head.compare(0, 3, "\\xEF\\xBB\\xBF") == 0 ? 0 : 0;')], "List does not skip a byte-order mark that Read skips"),
    ("rv-41", [(SG, "                if (name < kept.top()) {", "                if (name > kept.top()) {")], "past the cap List keeps the LARGEST names"),
    ("rv-42", [(SG, "if (kept.size() < kMaxListEntries) {", "if (kept.size() <= kMaxListEntries) {")], "List keeps one name more than the cap"),
    ("rv-43", [(SG, "                tooMany = true;\n                if (name < kept.top()) {", "                if (name < kept.top()) {")], "a folder past the cap is not reported as truncated"),
    ("rv-44", [(SG, "        std::sort(names.begin(), names.end());\n        if (tooMany)", "        if (tooMany)")], "List answers in the heap's order, not in name order"),
    ("rv-45", [(SG, "            if (++visited > maxVisited) {", "            if (++visited > maxVisited && false) {")],
     "List never stops looking in a folder of millions of entries (was NOT REACHABLE by a suite until `List` took the allowance as a second argument, which a case lowers to five)"),
    # finding 18 (JSON numbering 19): the scene path a slot may make the open one, one statement at a time
    ("rv-46", [(SG, "    if (scene.empty() || scene.size() > kMaxSceneBytes) return false;", "    if (scene.empty()) return false;")], "a scene path of any length is plausible"),
    ("rv-47", [(SG, "    if (scene.empty() || scene.size() > kMaxSceneBytes) return false;", "    if (scene.size() > kMaxSceneBytes) return false;")], "an empty scene path is plausible"),
    ("rv-48", [(SG, "        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) return false;", "        if (false && (static_cast<unsigned char>(c) < 0x20 || c == 0x7f)) return false;")], "a control character may be in the path"),
    ("rv-49", [(SG, "        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) return false;", "        if (static_cast<unsigned char>(c) < 0x20) return false;")], "a DEL may be in the path"),
    ("rv-50", [(SG, "    if (scene[0] == '/' || scene[0] == '\\\\') return false;", "    if (false) return false;")], "an absolute path is plausible"),
    ("rv-51", [(SG, "    if (scene[0] == '/' || scene[0] == '\\\\') return false;", "    if (scene[0] == '/') return false;")], "a path with a leading backslash is plausible"),
    ("rv-52", [(SG, "    if (scene.size() >= 2 && scene[1] == ':' && std::isalpha(static_cast<unsigned char>(scene[0])) != 0) return false;", "    if (false) return false;")], "a drive-letter path is plausible"),
    ("rv-53", [(SG, '        if (scene.compare(start, end - start, "..") == 0) return false;', "        if (false) return false;")], "a path with a .. part is plausible"),
    ("rv-54", [(SG, 'scene.find_first_of("/\\\\", start)', "scene.find('/', start)")], "a .. between backslashes is not seen"),
    ("rv-55", [(SG, "PlausibleScenePath(envelope.slot.scene) ? envelope.slot.scene : std::string()", "envelope.slot.scene")], "Restore makes whatever the slot names the open scene"),
    ("rv-56", [(SG, "if (!result.read.envelope.slot.scene.empty() && !PlausibleScenePath(result.read.envelope.slot.scene)) {", "if (false) {")], "Restore does not say the scene was not adopted"),
    # finding 13: what a restore resets (the measurement of testWhatElseARestoreResetsIsMeasured)
    ("rv-57", [(SD, "        m_p.contactTracker.Clear();\n", "")], "the contact tracker keeps what was touching across a scene load or a restore"),
    ("rv-58", [(SS, "if (auto* dial = registry.ctx().find<TimeControl>()) dial->ResetRequests();", ";")], "a scene load or restore keeps the time dial's scale, pause and holds"),
    ("rv-59", [(SS, "    EventQueue::Clear(registry);", "    ;")], "a load keeps the events emitted and not yet delivered"),
    ("rv-60", [(SS, "        AudioLedger::Reset(registry);\n", "")], "a load keeps the audio ledger"),
    ("rv-61", [(SS, "            animationEvents->sprite.clear();\n", "")], "a load keeps the frame's sprite animation events"),
    ("rv-62", [(SS, "registry.ctx().insert_or_assign<CollisionExceptions>(CollisionExceptions{});", ";")], "a load keeps the collision exceptions"),
    # findings 7: the cases the card promised
    ("rv-63", [(AV, 'if (fromVersion < 2 && !root.Has("Physics")) {', 'if (fromVersion < 3 && !root.Has("Physics")) {')], "a Version 2 snapshot is given the ground plane a Version 1 one is"),
    ("rv-64", [(CR, 'rig.target.id = asId(n["Target"].AsNumber(0.0));', ";")], "a camera's stored entity reference is not read back from a snapshot"),
    # the replacements of the four round-2 mutants whose anchors the rotation's rewrite (finding 3) removed (see SUPERSEDED)
    ("rv-65", [(SG, "for (int g = firstGap - 1; g >= 1; --g) {", "for (int g = 1; g < firstGap; ++g) {")], "the rotation shifts the NEWEST generation first, so each shift writes over the one it should have moved next (r2-01's, on the new loop)"),
    ("rv-66", [(SG, "for (int g = kGenerationNames - 1; g >= 0; --g) {\n            const fs::path path = GenerationPath(primary, g);", "for (int g = 0; g < kGenerationNames; ++g) {\n            const fs::path path = GenerationPath(primary, g);")],
     "Delete removes the slot first and the older generations after it: an interrupted delete leaves orphans (r2-23's, on the new loop)"),
    ("rv-67", [(SG, "for (int g = kGenerationNames - 1; g >= 0; --g) {\n            const fs::path path = GenerationPath(primary, g);", "for (int g = kMaxGenerations - 1; g >= 0; --g) {\n            const fs::path path = GenerationPath(primary, g);")],
     "Delete leaves the spare generation a killed save may have left, so a deleted slot's name still lists a `.bak<N>` orphan"),
    # a statement-at-a-time sweep of looksWhole (the gate on what a rotation keeps), the last of the pure functions the review pass changed
    ("rv-68", [(SG, "    if (text.empty() || lastNonSpace(text) != '}') return false;", "    if (text.empty()) return false;")], "a file that does not end where a slot ends looks whole and is rotated in"),
    ("rv-69", [(SG, '    if (head.find("\\"Version\\"") == std::string::npos || head.find("\\"Slot\\"") == std::string::npos) return false;', '    if (head.find("\\"Version\\"") == std::string::npos) return false;')], "a file with no Slot at its head looks whole"),
    ("rv-70", [(SG, '    if (head.find("\\"Version\\"") == std::string::npos || head.find("\\"Slot\\"") == std::string::npos) return false;', '    if (head.find("\\"Slot\\"") == std::string::npos) return false;')], "a file with no Version at its head looks whole"),
    ("rv-71", [(SG, "    return scan.ok && scan.values <= kMaxValues;", "    return scan.values <= kMaxValues;")], "a file whose structure is not whole looks whole"),
    ("rv-72", [(SG, "    const std::string head = text.substr(0, static_cast<std::size_t>(std::min<std::uint64_t>(text.size(), kHeadBytes)));\n    if (head.find", "    const std::string head = text;\n    if (head.find")], "Version and Slot are looked for in the whole file and not in its head"),
]
# Round 2's mutants whose anchors the review pass's rewrite of the rotation and of the recovery removed from SaveGame.cpp: they were killed against the code they were made for
# (results-r2.tsv, unchanged), `--check` reports them as superseded and not as stale, and the new code's version of each is the mutant named here.
SUPERSEDED = {
    "r2-01": "rv-65 (the rotation's loop is `firstGap - 1` down to 1 now)",
    "r2-03": "rv-20 (the prune runs to the spare name now)",
    "r2-23": "rv-66 (Delete runs over the spare name too)",
    "r2-24": "rv-30 (the recovery's put-back is `replaceIt` now)",
}
EXTRA.update({
    "rv-09": {"suites": LOAD_SUITES},
    "rv-10": {"suites": LOAD_SUITES},
    "rv-11": {"suites": LOAD_SUITES},
    "rv-57": {"suites": ["test_simdriver"]},
    "rv-58": {"suites": LOAD_SUITES + ["test_simdriver"]},
    "rv-59": {"suites": LOAD_SUITES + ["test_simdriver"]},
    "rv-60": {"suites": LOAD_SUITES},
    "rv-61": {"suites": LOAD_SUITES},
    "rv-62": {"suites": LOAD_SUITES},
    "rv-63": {"suites": LOAD_SUITES},
    "rv-64": {"suites": LOAD_SUITES},
})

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
    ap.add_argument("--round", default="", choices=["", "r2", "rv", "earlier"], help="r2: the round-2 mutants (r2-NN), rv: the review pass of round 2 (rv-NN), earlier: M, R, D and W; with --only, both add up")
    ap.add_argument("--out", default="results.tsv")
    ap.add_argument("--patches", default="patches")
    ap.add_argument("--jobs", default="2")
    ap.add_argument("--check", action="store_true", help="only count the occurrences of every `old` string in the worktree (each must be 1); build and run nothing")
    args = ap.parse_args()
    only = [x for x in args.only.split(",") if x]
    if args.round:
        if args.round in ("r2", "rv"):
            only += [ident for ident, edits, what in MUTANTS if ident.startswith(args.round + "-")]
        else:
            only += [ident for ident, edits, what in MUTANTS if not ident.startswith(("r2-", "rv-"))]
    if args.check:
        bad = 0
        for ident, edits, what in MUTANTS:
            if ident in SUPERSEDED:
                print("%s: superseded by %s" % (ident, SUPERSEDED[ident]))
                continue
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
        if ident in SUPERSEDED:
            print("%s: superseded by %s, not run" % (ident, SUPERSEDED[ident]))
            continue
        run(["git", "checkout", "--", "."], args.worktree)
        run(["git", "clean", "-fdq"], args.worktree)    # a mutant can make a stray file (M13 makes a folder named after the relative override) that would fail every later run
        apply(args.worktree, edits)
        patch = run(["git", "diff"], args.worktree).stdout
        open(os.path.join(args.patches, ident + ".patch"), "w", encoding="utf-8").write(patch)
        options = EXTRA.get(ident, {})
        base = RV_SUITES if ident.startswith("rv-") else (R2_SUITES if ident.startswith("r2-") else SUITES)
        suites = base + [x for x in options.get("suites", []) if x not in base]
        env = dict(os.environ, **options["env"]) if "env" in options else (dict(os.environ, **RV_ENV) if ident.startswith("rv-") else None)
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
