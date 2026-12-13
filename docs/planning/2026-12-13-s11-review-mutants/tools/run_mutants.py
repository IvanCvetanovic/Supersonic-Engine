# The named defects of the S11 REVIEW PASS (13 December 2026), one at a time (the tool of 2026-12-12 with a new list): each is an exact text replaced once in one source file of a scratch worktree, the suites that can see it are built and run in
# stages (tools/common.py: the first stage that fails KILLS the mutant), the file is put back, and the mutant's patch is kept. A mutant that no stage fails ("SURVIVED") is a
# finding: a case is written, or the mutant stays with its reason in README.md. Adapted from docs/planning/2026-12-12-s10-mutants/tools/run_mutants.py.
#
#   git worktree add --detach /tmp/w1-mut-s11 <commit>; cmake -S /tmp/w1-mut-s11 -B /tmp/w1-mut-s11/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON -DSUPERSONIC_BUILD_EDITOR=OFF
#   WT=/tmp/w1-mut-s11 OUT=<dir> python3 run_mutants.py run [IDs...]      # `dry` only checks that every replacement applies exactly once
#
import sys, os, json, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import ROOT, sh, judge

OUT = os.environ.get('OUT', '/tmp/s11r-mutants-out')

M = []
def mut(id, name, file, old, new, what):
    M.append((id, name, file, old, new, what))



AL = 'src/core/AudioLedger.cpp'
AH = 'src/core/AudioLedger.hpp'
AI = 'src/core/AudioClipInfo.cpp'
AE = 'src/core/AudioEngine.cpp'
AS = 'src/core/AudioSystem.cpp'
AC = 'src/core/AudioClip.cpp'
SV = 'third_party/stb/stb_vorbis.c'
TA = 'tests/test_audio.cpp'
TM = 'tests/test_mixer.cpp'

# ---- findings 21 and 22: no NaN and no negative zero in the ledger's state ----
mut('R01', 'positive-zero-identity', AL, "    return value == 0.0f ? 0.0f : value;", "    return value;",  'a volume of -0.0 is a negative zero in the hash')
mut('R02', 'seek-zero-frames-unguarded', AL, "    if (entry->frames == 0) {\n        entry->elapsed = 0.0;\n    } else {", "    if (false) {\n        entry->elapsed = 0.0;\n    } else {",  'an infinite seek on a clip with no length is inf times 0')
mut('R03', 'seek-negative-zero', AL, "entry->elapsed = wanted > 0.0 ? std::min(wanted, frames) : 0.0;", "entry->elapsed = std::clamp(wanted, 0.0, frames);",  'a seek to -0.0 leaves a negative zero in the cursor')
mut('R04', 'add-offset-unguarded', AL, "    if (info.frames > 0) {\n        const double offset", "    if (true) {\n        const double offset",  'an infinite start offset on a clip with no length is inf times 0')
mut('R05', 'tick-uncapped', AL, "const double dt = std::min(clampSeconds(tickSeconds), kMaxTickSeconds);", "const double dt = clampSeconds(tickSeconds);",  'an infinite tick over an infinite delay is inf minus inf')
mut('R06', 'play-volume-negative-zero', AL, "const float volume = positiveZero(std::clamp(numberOr(params.volume, 0.0f), 0.0f, 1.0f));", "const float volume = std::clamp(numberOr(params.volume, 0.0f), 0.0f, 1.0f);",  'a Play at -0.0 keeps the sign')
mut('R07', 'set-volume-negative-zero', AL, "const float target = positiveZero(std::clamp(numberOr(volume, 0.0f), 0.0f, 1.0f));", "const float target = std::clamp(numberOr(volume, 0.0f), 0.0f, 1.0f);",  'a SetVolume of -0.0 keeps the sign')
mut('R08', 'group-volume-negative-zero', AL, "const float target = positiveZero(std::clamp(volume, 0.0f, 1.0f));", "const float target = std::clamp(volume, 0.0f, 1.0f);",  'a group volume of -0.0 keeps the sign')
# ---- findings 4 and 6: a reset stops the voices at once, and gives a group back to what the game had ----
mut('R10', 'reset-voices-left-orphans', AL, "        if (engine) engine->Stop(voice.voice);\n        else ledger->m_orphans.push_back(voice.voice);", "        ledger->m_orphans.push_back(voice.voice);",  'a reset leaves the voices for an Update that the editor\'s Stop never runs')
mut('R11', 'reset-engine-not-found', AL, "if (auto* slot = registry.ctx().find<AudioEngine*>()) engine = *slot;", "if (auto* slot = registry.ctx().find<AudioEngine*>()) (void)slot;",  'a reset does not find the attached engine')
mut('R12', 'reset-group-not-given-back-at-once', AL, "            if (engine) {\n                ledger->GiveBackGroup(*engine, g);", "            if (false) {\n                ledger->GiveBackGroup(*engine, g);",  'a reset with an engine attached leaves the group to a later Update')
mut('R13', 'reset-queued-restore-not-flagged', AL, "                restore.flag = true;", "                restore.flag = false;",  'the queued restore sets the group to the command\'s zero instead of giving it back')
mut('R14', 'hold-captures-every-time', AL, "    if (!hold.held) {\n        hold.held = true;\n        hold.before = engine.GetGroupGain(group);\n    }", "    {\n        hold.held = true;\n        hold.before = engine.GetGroupGain(group);\n    }",  'the gain the game had is overwritten by the ledger\'s own the second time it sets the group')
mut('R15', 'hold-applied-not-kept', AL, "    hold.applied = applied;\n}", "    (void)applied;\n}",  'the value the ledger applied is forgotten, so a later give-back cannot tell a slider from the ledger')
mut('R16', 'giveback-unconditional', AL, "    if (engine.GetGroupGain(group) == hold.applied) engine.SetGroupGain(group, hold.before, 0.0f);", "    engine.SetGroupGain(group, hold.before, 0.0f);",  'a slider the player moved since is undone')
mut('R17', 'giveback-to-one', AL, "engine.SetGroupGain(group, hold.before, 0.0f);", "engine.SetGroupGain(group, 1.0f, 0.0f);",  'a group is given back as 1 and not as what the game had')
mut('R18', 'giveback-hold-kept', AL, "    hold.held = false;\n    // Only what the ledger itself set", "    // Only what the ledger itself set",  'a group stays held after it was given back, so a second reset undoes the game\'s own later setting')
mut('R19', 'detach-keeps-holds', AL, "        for (GroupHold& hold : m_groupHold) hold = GroupHold{};   // and so did the gains it had set", "",  'a detached engine\'s holds are given back to the next engine')
mut('R20', 'giveback-out-of-range', AL, "void AudioLedger::GiveBackGroup(AudioEngine& engine, uint8_t group) {\n    if (group >= AudioGroups::kSlots) return;", "void AudioLedger::GiveBackGroup(AudioEngine& engine, uint8_t group) {",  'a group past the table is indexed')
mut('R21', 'hold-out-of-range', AL, "void AudioLedger::HoldGroup(AudioEngine& engine, uint8_t group, float applied) {\n    if (group >= AudioGroups::kSlots) return;", "void AudioLedger::HoldGroup(AudioEngine& engine, uint8_t group, float applied) {",  'a group past the table is indexed')
mut('R22', 'drive-hold-skipped', AS, "                ledger->HoldGroup(audio, command.group, command.value);\n", "",  'the gain the game had is never noted')
mut('R23', 'drive-flag-ignored', AS, "            if (command.flag) {", "            if (false) {",  'a reset\'s restore command sets the group instead of giving it back')
# ---- findings 3 and 7: what is bounded, cached or dropped is said once ----
mut('R30', 'queue-full-silent', AL, "        if (!m_warnedQueueFull) {", "        if (false) {",  'a full queue says nothing')
mut('R31', 'queue-full-says-every-time', AL, "            m_warnedQueueFull = true;", "",  'a full queue says it for every command')
mut('R32', 'queue-warning-kept-across-reset', AL, "    ledger->m_warnedQueueFull = false;", "",  'a second session\'s full queue is silent')
mut('R33', 'failure-silent', AI, "    if (!entry.known) {\n        // Cached as zero frames", "    if (false) {\n        // Cached as zero frames",  'a file that cannot be read for its length says nothing')
mut('R34', 'growth-silent', AI, "if (g_warnedGrowth || cache().size() <= kWarnAtNames) return;", "if (true) return;",  'a cache that grows without bound says nothing')
mut('R35', 'growth-says-every-time', AI, "    g_warnedGrowth = true;\n    SUPERSONIC_LOG_WARN", "    SUPERSONIC_LOG_WARN",  'a cache that grows says it for every name past the limit')
mut('R36', 'growth-flag-kept-by-clear', AI, "    cache().clear();\n    g_warnedGrowth = false;", "    cache().clear();",  'a cleared cache is silent about its next growth')
mut('R37', 'growth-limit-off-by-one', AI, "if (g_warnedGrowth || cache().size() <= kWarnAtNames) return;", "if (g_warnedGrowth || cache().size() < kWarnAtNames) return;",  'the warning comes one name early')
mut('R38', 'growth-after-remember-skipped', AI, "    entry.told = true;\n    cache()[name] = entry;\n    noteGrowth();", "    entry.told = true;\n    cache()[name] = entry;",  'told names are not counted toward the warning')
# ---- findings 2 (told against decoded) ----
mut('R40', 'told-flag-lost', AI, "    entry.told = true;", "",  'what a game told is no more than a decode')
mut('R41', 'decoded-overwrites-told', AI, "    if (found != cache().end() && found->second.told) return;   // a name the game told is the game's word", "    (void)found;",  'a decode replaces a length the game told')
mut('R42', 'forget-decoded-forgets-told', AI, "if (found != cache().end() && !found->second.told) cache().erase(found);", "if (found != cache().end()) cache().erase(found);",  'an unload forgets a length the game told (the defect)')
mut('R43', 'forget-decoded-does-nothing', AI, "if (found != cache().end() && !found->second.told) cache().erase(found);", "(void)found;",  'an unload leaves a stale decoded length')
mut('R44', 'decoded-marked-told', AI, "    cache()[path] = entryFrom(info);\n    noteGrowth();\n}", "    Entry decoded = entryFrom(info);\n    decoded.told = true;\n    cache()[path] = decoded;\n    noteGrowth();\n}",  'what an engine decoded is kept like a told one, so an unload leaves it')
mut('R45', 'addclip-told-as-decoded', AE, "    auto [it, inserted] = m_clips.emplace(name, std::move(clip));\n    rememberLength(name, it->second, false);", "    auto [it, inserted] = m_clips.emplace(name, std::move(clip));\n    rememberLength(name, it->second, true);",  'a clip a game made is forgotten by an unload')
mut('R46', 'addclip-replace-told-as-decoded', AE, "        rememberLength(name, existing->second, false);", "        rememberLength(name, existing->second, true);",  'a clip a game replaced is forgotten by an unload')
mut('R47', 'loadclip-told', AE, "if (AudioClip::LoadMatchesLoadForLength(path)) rememberLength(path, it->second, true);", "if (AudioClip::LoadMatchesLoadForLength(path)) rememberLength(path, it->second, false);",  'a file\'s decoded length is kept after an unload')
mut('R48', 'unload-forgets-everything', AE, "    AudioClipInfo::ForgetDecoded(path);\n    return true;", "    AudioClipInfo::Forget(path);\n    return true;",  'an unload forgets what a game told (the defect)')
mut('R49', 'unload-forgets-nothing', AE, "    AudioClipInfo::ForgetDecoded(path);\n    return true;", "    return true;",  'an unload leaves the length of a file that is gone')
mut('R50', 'reload-forgets-everything', AS, "    AudioClipInfo::ForgetDecoded(path);\n\n    size_t interrupted = 0;", "    AudioClipInfo::Forget(path);\n\n    size_t interrupted = 0;",  'a reload forgets what a game told (the defect)')
mut('R51', 'reload-forgets-nothing', AS, "    AudioClipInfo::ForgetDecoded(path);\n\n    size_t interrupted = 0;", "\n    size_t interrupted = 0;",  'a reload leaves the length of the file that changed')
# ---- findings 1, 5, 20: an MP3 is measured with dr_mp3 on every platform (EQUIVALENT on Linux, where Load is the portable decode: the Windows half is the local handoff's) ----
mut('R60', 'length-service-uses-load', AI, "if (AudioClip::LoadForLength(path, clip, error) && clip.valid()) {", "if (AudioClip::Load(path, clip, error) && clip.valid()) {",  'the length service decodes an MP3 with what plays it (equivalent off Windows)')
mut('R61', 'for-length-always-load', AC, "    if (extensionOf(path) == \".mp3\") return LoadMp3Portable(path, out, error);\n    return Load(path, out, error);", "    return Load(path, out, error);",  'LoadForLength is Load (equivalent off Windows)')
mut('R62', 'for-length-always-portable-mp3', AC, "    if (extensionOf(path) == \".mp3\") return LoadMp3Portable(path, out, error);\n    return Load(path, out, error);", "    return LoadMp3Portable(path, out, error);",  'every file is read as an MP3')
mut('R63', 'matches-never', AC, "#else\n    (void)path;\n    return true;\n#endif\n}", "#else\n    (void)path;\n    return false;\n#endif\n}",  'a decode is never what the ledger would measure, off Windows')
mut('R64', 'portable-read-skipped', AC, "    if (!readWholeFile(path, bytes, error)) return false;\n\n    detail::Mp3Pcm decoded;", "    readWholeFile(path, bytes, error);\n\n    detail::Mp3Pcm decoded;",  'a file that cannot be read is decoded as nothing')
mut('R65', 'loadmp3-not-portable', AC, "    return LoadMp3Portable(path, out, error);\n#else\n    using Microsoft::WRL::ComPtr;", "    (void)path; (void)out; (void)error;\n    return false;\n#else\n    using Microsoft::WRL::ComPtr;",  'LoadMp3 off Windows refuses everything')
# ---- the fold's guard (findings 9, 10, 17) ----
mut('R70', 'fold-entry-count-deleted', AL, "    out.U64(static_cast<uint64_t>(m_entries.size()));\n", "",  'the number of entries is not folded (the closing sweep\'s row 246, called equivalent while no ledger hash was pinned)')
mut('R71', 'fold-counter-deleted', AL, "    out.U64(static_cast<uint64_t>(m_next));\n    out.U64(static_cast<uint64_t>(m_entries.size()));", "    out.U64(static_cast<uint64_t>(m_entries.size()));",  'the handle counter is not folded')
mut('R72', 'fold-order-dependent', AL, "        total += one.Value();", "        total = total * 31u + one.Value();",  'the order the entries were made in is state')
mut('R73', 'fold-seed-changed', AL, "StateHash::Mixer one(0xcbf29ce484222325ull);", "StateHash::Mixer one(0xcbf29ce484222326ull);",  'an entry\'s fold starts from another number')
mut('R74', 'fold-fields-swapped', AL, "        one.U64(e.frames);\n        one.U64(e.sampleRate);", "        one.U64(e.sampleRate);\n        one.U64(e.frames);",  'two fields of an entry are folded in the other order')
mut('R75', 'fold-group-fade-deleted', AL, "        out.F32(m_groupFade[g]);", "",  'a group\'s fade is not folded')
mut('R76', 'fold-group-target-deleted', AL, "        out.F32(m_groupTarget[g]);", "",  'a group\'s target is not folded')
mut('R77', 'fold-total-deleted', AL, "    out.U64(total);", "",  'no entry is folded')
mut('R78', 'fold-extra-field', AH, "        bool finished{false};        // finished in the last Tick", "        double extraNotFolded{0.0};\n        bool finished{false};        // finished in the last Tick",  'a field is added to Entry and not folded: the build must stop (the static_assert)')
mut('R79', 'static-assert-number-changed', AL, "static_assert(sizeof(AudioLedger::Entry) == 144,", "static_assert(sizeof(AudioLedger::Entry) == 152,",  'the guard\'s number is wrong: the build must stop')
# ---- finding 23: the damaged comment header (vendored stb_vorbis) ----
mut('R80', 'vorbis-count-cap-removed', SV, "      if (wanted > (1 << 20))                       return error(f, VORBIS_invalid_setup);   // no file has a million comments, and 8 bytes each is the most we allocate\n", "",  'a count between 2^20 and 2^28 allocates up to two gigabytes (the outcome is the same refusal: a bound on memory)')
mut('R81', 'vorbis-null-init-removed', SV, "      for (i=0; i < wanted; ++i) f->comment_list[i] = NULL;\n", "",  'the entries behind a comment that cannot be allocated are wild')
mut('R82', 'vorbis-count-not-kept', SV, "      f->comment_list_length = wanted;\n", "",  'the list is allocated and its count never set: the comments are not read')
mut('R83', 'vorbis-count-not-zeroed', SV, "      f->comment_list_length = 0;\n", "",  'a count that could not be allocated stays above a null list (the defect)')
mut('R84', 'vorbis-vendor-guard-removed', SV, "   if (len < 0 || len > 0x7ffffff0)                 return error(f, VORBIS_invalid_setup);\n", "",  'a vendor string of a negative length (a refusal by the allocator anyway, off a caller\'s buffer)')
mut('R85', 'vorbis-comment-guard-removed', SV, "      if (len < 0 || len > 0x7ffffff0)              return error(f, VORBIS_invalid_setup);   // SUPERSONIC PATCH (S11 review, finding 23), as for the vendor string\n", "",  'a comment of a negative length (a refusal by the allocator anyway)')
mut('R86', 'vorbis-guard-too-tight', SV, "      if (wanted > (1 << 20))", "      if (wanted > 2)",  'a file with three comments is refused')
# ---- finding 19: the --mp3-dir self-test reads what the tool says ----
mut('R90', 'tool-folder-message-to-stdout', TA, "std::fprintf(out, \"FAIL: %s is not a folder that can be read\\n\", directory.c_str());", "std::printf(\"FAIL: %s is not a folder that can be read\\n\", directory.c_str());",  'the refusal of a missing folder is printed into the run again')
mut('R91', 'tool-file-failure-to-stdout', TA, "std::fprintf(out, \"FAIL %-44s %s\", name.c_str(), r.loadError.c_str());", "std::printf(\"FAIL %-44s %s\", name.c_str(), r.loadError.c_str());",  'the line for a file that does not decode is printed into the run again')
mut('R92', 'tool-summary-to-stdout', TA, "std::fprintf(out, \"\\n%zu files: %zu decoded, %zu failed;", "std::printf(\"\\n%zu files: %zu decoded, %zu failed;",  'the summary line is printed into the run again')
mut('R93', 'tool-empty-folder-silent', TA, "std::fprintf(out, \"FAIL: no .mp3 files in %s\\n\", directory.c_str());", "(void)out;",  'an empty folder fails and says nothing')
# ---- finding 8: the mixer's threading case calls everything (a mutant of the case itself; the lock deletions are run under TSan, README) ----
mut('R95', 'hammer-never-seeks', TM, "{\"SeekSeconds\", 1, [&]", "{\"SeekSeconds\", 0, [&]",  'the case no longer makes a call it lists')
mut('R96', 'hammer-never-fades', TM, "{\"FadeTo\", 1, [&]", "{\"FadeTo\", 0, [&]",  'the case no longer makes a call it lists')
mut('R97', 'hammer-never-pauses-groups', TM, "{\"SetGroupPaused\", 1, [&]", "{\"SetGroupPaused\", 0, [&]",  'the case no longer makes a call it lists')

# ---- finding 10 and the closing sweep's row for the domain: the ledger's term of the WHOLE hash, pinned ----
SH = 'src/core/StateHash.cpp'
mut('R98', 'whole-hash-ledger-domain-dropped', SH, "Mixer folded(mix(kSeed, &kAudioLedgerDomain, sizeof(kAudioLedgerDomain)));", "Mixer folded(kSeed);",  'the ledger\'s term of StateHash::Compute is not domain-separated (the old H02, called unobservable while nothing pinned the whole hash)')
mut('R99', 'whole-hash-ledger-always-folded', SH, "ledger != nullptr && ledger->Active()) {\n        Mixer folded(mix(kSeed, &kAudioLedgerDomain", "ledger != nullptr) {\n        Mixer folded(mix(kSeed, &kAudioLedgerDomain",  'a ledger nobody has used is in the hash: every pinned hash of a game that never plays through it moves')

def apply(m):
    id, name, file, old, new, what = m
    path = os.path.join(ROOT, file)
    src = open(path).read()
    if src.count(old) != 1:
        return None, 'old text found %d times' % src.count(old)
    open(path, 'w').write(src.replace(old, new, 1))
    return path, ''

def restore(file):
    sh('git checkout -q -- %s' % file)

def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else 'run'
    only = set(sys.argv[2:]) if len(sys.argv) > 2 else None
    os.makedirs(OUT, exist_ok=True)
    os.makedirs(OUT + '/patches', exist_ok=True)
    for m in M:
        id, name, file, old, new, what = m
        if only and id not in only: continue
        path, why = apply(m)
        if path is None:
            print('%s %s: NOT APPLIED (%s)' % (id, name, why), flush=True)
            with open(OUT + '/results.jsonl', 'a') as f:
                f.write(json.dumps({'id': id, 'name': name, 'status': 'not applied', 'why': why}) + '\n')
            continue
        if mode == 'dry':
            restore(file)
            print('%s %s: applies' % (id, name), flush=True)
            continue
        t0 = time.time()
        sh('git diff -- %s > %s/patches/%s-%s.patch' % (file, OUT, id, name))
        status, failing = judge(file, 60)
        restore(file)
        r = {'id': id, 'name': name, 'status': status, 'failing': failing, 'what': what, 'seconds': int(time.time() - t0)}
        print('%s %s: %s %s (%ds)' % (id, name, status, ','.join(failing), time.time() - t0), flush=True)
        with open(OUT + '/results.jsonl', 'a') as f:
            f.write(json.dumps(r) + '\n')
main()
