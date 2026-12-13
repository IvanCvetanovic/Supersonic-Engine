# The review pass of S10 (13 December 2026): named defects in the code the review added, one at a time, in the same shape and with the same tools as
# ../../2026-12-12-s10-mutants/tools/run_mutants.py (common.py is imported from there: which suites are built and run, in stages; the first stage that
# fails KILLS the mutant). Each defect is an exact text replaced once in one source file of a scratch worktree, the file is put back, and the patch is kept.
# A mutant no stage fails ("SURVIVED") is a finding: a case is written, or the mutant stays with its reason in README.md.
#
#   git worktree add --detach /tmp/w1-mut-s10r <commit>; cmake -S /tmp/w1-mut-s10r -B /tmp/w1-mut-s10r/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON -DSUPERSONIC_BUILD_EDITOR=OFF
#   WT=/tmp/w1-mut-s10r OUT=<dir> python3 run_mutants.py run [IDs...]      # `dry` only checks that every replacement applies exactly once
#
import sys, os, json, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..', '2026-12-12-s10-mutants', 'tools'))
from common import ROOT, sh, judge

OUT = os.environ.get('OUT', '/tmp/s10r-mutants-out')

M = []
def mut(id, name, file, old, new, what):
    M.append((id, name, file, old, new, what))

MX = 'src/core/AudioMixer.cpp'
AS = 'src/core/AudioSystem.cpp'
AE = 'src/core/AudioEngine.cpp'

# ---- finding 1: a clip is not freed under a voice the cap took the place of (IsReadingClip, DropFadingVoicesReading, the engine's three calls) ----
mut('R01', 'reading-skips-fading', MX, "if (voice.clip == &clip && !voice.finished) return true;", "if (voice.clip == &clip && !voice.finished && !voice.dying) return true;", 'a clip a fading voice reads is said to be free: AddClip replaces it under the voice')
mut('R02', 'reading-skips-held', MX, "if (voice.clip == &clip && !voice.finished) return true;", "if (voice.clip == &clip && !voice.finished && !voice.capHeld) return true;", 'a clip a loop the cap holds silent reads is said to be free')
mut('R03', 'reading-counts-finished', MX, "if (voice.clip == &clip && !voice.finished) return true;", "if (voice.clip == &clip) return true;", 'a one-shot that has ended still holds its clip against AddClip')
mut('R04', 'reading-any-clip', MX, "        if (voice.clip == &clip && !voice.finished) return true;", "        (void)clip;\n        if (!voice.finished) return true;", 'every clip is in use while any voice plays')
mut('R05', 'drop-removes-live', MX, "return voice.dying && voice.clip == &clip; };", "return voice.clip == &clip; };", 'unloading a clip also removes the voices a caller holds on it')
mut('R06', 'drop-ignores-clip', MX, "return voice.dying && voice.clip == &clip; };", "return voice.dying; };", 'unloading one clip ends every fading voice, of any clip')
mut('R07', 'drop-no-erase', MX, "    m_voices.erase(removed, m_voices.end());\n    return count;", "    return count;", 'the fading voices are counted and never taken out of the mixer')
mut('R08', 'drop-count-wrong', MX, "    return count;\n}\n\nvoid AudioMixer::Remove", "    return count + 1;\n}\n\nvoid AudioMixer::Remove", 'the number of voices dropped is one too many')
mut('R09', 'stop-voices-keeps-fading', AE, "    if (m_mixer && clip != m_clips.end()) m_mixer->DropFadingVoicesReading(clip->second);\n    return stopped;", "    (void)clip;\n    return stopped;", 'StopVoicesUsing leaves a fading voice reading the clip about to be unloaded')
mut('R10', 'unload-keeps-fading', AE, "    if (m_mixer) m_mixer->DropFadingVoicesReading(clip->second);\n    m_clips.erase(clip);", "    m_clips.erase(clip);", 'UnloadClip frees a clip a fading voice reads')
mut('R11', 'addclip-replaces-anyway', AE, "if (m_mixer && m_mixer->IsReadingClip(existing->second)) return nullptr;", "if (false) return nullptr;", 'AddClip replaces a clip a voice is reading')

# ---- finding 2: a source and a listener are where they are now (currentWorldMatrix and its two callers) ----
mut('R12', 'now-ignores-parents', AS, "    if (!registry.all_of<HierarchyComponent>(entity)) return local->getModelMatrix();\n", "    return local->getModelMatrix();\n", 'a source under a moved parent is heard at its local offset')
mut('R13', 'now-composes-backwards', AS, "world = world * registry.get<TransformComponent>(*it).getModelMatrix();", "world = registry.get<TransformComponent>(*it).getModelMatrix() * world;", 'a child is moved by its parent the wrong way round')
mut('R14', 'now-no-cycle-guard', AS, "        if (std::find(chain.begin(), chain.end(), parent) != chain.end()) break;\n", "", 'a hierarchy that is a cycle climbs to the cap and composes the same transforms over and over')
mut('R15', 'now-no-chain-cap', AS, "for (entt::entity current = entity; chain.size() < kMaxChain;) {", "for (entt::entity current = entity; chain.size() < kMaxChain * 1024;) {", 'a very deep hierarchy costs an unbounded climb')
mut('R16', 'now-no-transform-is-identity', AS, "    if (!local) return TransformSystem::GetWorldMatrix(registry, entity);", "    if (!local) return glm::mat4(1.0f);", 'an entity with only a resolved matrix is heard from the origin')
mut('R17', 'now-stops-at-first-parent', AS, "        if (!registry.all_of<HierarchyComponent>(parent)) break;\n        current = parent;\n", "        break;\n", 'a grandparent is not part of where a source is')
mut('R18', 'listener-reads-cache', AS, "        const glm::mat4 world = currentWorldMatrix(registry, entity);\n        pose.position = glm::vec3(world[3]);", "        const glm::mat4 world = TransformSystem::GetWorldMatrix(registry, entity);\n        pose.position = glm::vec3(world[3]);", 'the listener is heard from where the last transform pass left it')
mut('R19', 'update-reads-cache', AS, "glm::vec3(currentWorldMatrix(registry, entity)[3])", "glm::vec3(TransformSystem::GetWorldMatrix(registry, entity)[3])", 'a source is heard from where the last transform pass left it')

# ---- finding 3: ComputeSpatial at its edges ----
mut('R20', 'reference-rule-dropped', AS, "    if (maximum > 0.0f && reference >= maximum) reference = 0.9f * maximum;\n", "", 'a reference distance past the maximum steps from full volume to silence')
mut('R21', 'reference-rule-strict', AS, "if (maximum > 0.0f && reference >= maximum) reference = 0.9f * maximum;", "if (maximum > 0.0f && reference > maximum) reference = 0.9f * maximum;", 'a reference exactly at the maximum still steps')
mut('R22', 'reference-rule-no-range-guard', AS, "if (maximum > 0.0f && reference >= maximum) reference = 0.9f * maximum;", "if (reference >= maximum) reference = 0.9f * maximum;", 'a maximum of zero (no range) moves the reference to zero')
mut('R23', 'reference-rule-half', AS, "if (maximum > 0.0f && reference >= maximum) reference = 0.9f * maximum;", "if (maximum > 0.0f && reference >= maximum) reference = 0.5f * maximum;", 'the reference is read as half of the maximum, not 0.9')
mut('R24', 'nan-curve-not-silent', AS, "attenuation = std::isfinite(attenuation) ? std::clamp(attenuation, 0.0f, 1.0f) : 0.0f;", "attenuation = std::clamp(attenuation, 0.0f, 1.0f);", 'an infinite factor with an infinite maximum is a NaN gain')
mut('R25', 'nan-curve-is-full', AS, "attenuation = std::isfinite(attenuation) ? std::clamp(attenuation, 0.0f, 1.0f) : 0.0f;", "attenuation = std::isfinite(attenuation) ? std::clamp(attenuation, 0.0f, 1.0f) : 1.0f;", 'a curve that is not a number is full volume')
mut('R26', 'finite-curve-unclamped', AS, "attenuation = std::isfinite(attenuation) ? std::clamp(attenuation, 0.0f, 1.0f) : 0.0f;", "attenuation = std::isfinite(attenuation) ? attenuation : 0.0f;", 'a curve that goes negative is a negative gain')

# ---- finding 4: Group, Priority and Looping reach a playing voice (AudioMixer::SetVoiceMode, AudioEngine::SetVoiceMode, AudioSystem::Update) ----
mut('R30', 'mode-loop-ignored', MX, "    v->loop = loop;\n    v->priority = priority;\n    if (group < AudioGroups::kSlots", "    (void)loop;\n    v->priority = priority;\n    if (group < AudioGroups::kSlots", 'the loop flag of a playing voice does not change')
mut('R31', 'mode-priority-ignored', MX, "    v->priority = priority;\n    if (group < AudioGroups::kSlots && group != v->group) {", "    (void)priority;\n    if (group < AudioGroups::kSlots && group != v->group) {", 'the priority of a playing voice does not change')
mut('R32', 'mode-group-ignored', MX, "        v->group = group;\n    }\n    // The ranking changed", "    }\n    // The ranking changed", 'the group of a playing voice does not change')
mut('R33', 'mode-revives-finished', MX, "if (!v || v->finished) return;", "if (!v) return;", 'a finished voice is edited (it is not rendered, so nothing is heard)')
mut('R34', 'mode-group-immediate', MX, "        if (v->mixed) {\n            v->fromGroup = v->group;", "        if (false) {\n            v->fromGroup = v->group;", 'a heard voice changes group with a step, not a crossfade')
mut('R35', 'mode-from-group-unset', MX, "            v->fromGroup = v->group;\n", "", 'the crossfade starts from the default group, not from the one the voice was in')
mut('R36', 'mode-swap-starts-done', MX, "            v->swap = Ramp{0.0f, 1.0f, 0u};", "            v->swap = Ramp{0.0f, 1.0f, kRampFrames};", 'the crossfade is over before it starts')
mut('R37', 'mode-slot-unchecked', MX, "if (group < AudioGroups::kSlots && group != v->group) {", "if (group != v->group) {", 'a group that is not one of the sixteen indexes past the table')
mut('R38', 'mode-same-group-fades', MX, "if (group < AudioGroups::kSlots && group != v->group) {", "if (group < AudioGroups::kSlots) {", 'naming the group the voice is in starts a crossfade from it to itself')
mut('R39', 'mode-no-rebalance', MX, "    // The ranking changed, and so may what the voice's group makes of its gain: a slot may have been freed or taken.\n    rebalance();", "    // The ranking changed, and so may what the voice's group makes of its gain: a slot may have been freed or taken.", 'a voice moved into a muted group keeps its slot against a held loop')
mut('R40', 'mix-swap-not-advanced', MX, "            voice.cap.advance(1);\n            voice.swap.advance(1);", "            voice.cap.advance(1);", 'a crossfade never finishes')
mut('R41', 'mix-swap-not-unsettled', MX, " && voice.swap.settled();\n    const bool voiceSettled", ";\n    const bool voiceSettled", 'the block takes the new group\'s gain whole, whatever the crossfade says')
mut('R42', 'mix-swap-reversed', MX, "chain = from + (chain - from) * voice.swap.now();", "chain = chain + (from - chain) * voice.swap.now();", 'the crossfade runs from the new group to the old')
mut('R43', 'mix-swap-from-new', MX, "const float from = chainAt(voice.fromGroup, p);", "const float from = chainAt(voice.group, p);", 'the crossfade starts from the new group: no fade')
mut('R44', 'mix-loop-off-wraps', MX, "            if (!voice.loop) {\n                voice.finished = true;\n                break;\n            }\n", "", 'a loop turned off after its last frame goes round once more')
mut('R45', 'mix-loop-off-renders', MX, "                voice.finished = true;\n                break;\n            }\n            // Wrap by the length", "                voice.finished = true;\n            }\n            // Wrap by the length", 'a loop turned off after its last frame renders one more frame from the top')
# Statements the deletion sweep (sweep.py, BASE=34f7a94) could not delete because the file then does not compile (an unused name under WERROR), each as the defect it stands for:
mut('R46', 'mix-swap-blend-dropped', MX, "                    chain = from + (chain - from) * voice.swap.now();", "                    (void)from;", 'the crossfade between two groups is computed and not applied: the voice jumps to the new group at once')
mut('R47', 'reading-never', MX, "        if (voice.clip == &clip && !voice.finished) return true;", "        (void)clip;\n        (void)voice;", 'no clip is ever in use: AddClip replaces one under a playing voice')
mut('R73', 'stop-voices-stops-nothing', AE, "if (record.path == path) stopped.push_back(voice);", "if (record.path == path && false) stopped.push_back(voice);", 'StopVoicesUsing finds no voice of the file')

# The climb's stop conditions, whole and one at a time (the sweep's deletion of the line survived the first tests):
mut('R74', 'now-climb-no-stop-conditions', AS, "        if (parent == entt::null || !registry.valid(parent) || !registry.all_of<TransformComponent>(parent)) break;\n", "", 'the climb goes past a null parent, a destroyed one and one with no transform')
mut('R75', 'now-climb-null-parent', AS, "if (parent == entt::null || !registry.valid(parent) || !registry.all_of<TransformComponent>(parent)) break;", "if (!registry.valid(parent) || !registry.all_of<TransformComponent>(parent)) break;", 'a root that carries a hierarchy component with a null parent is composed with the null entity')
mut('R76', 'now-climb-invalid-parent', AS, "if (parent == entt::null || !registry.valid(parent) || !registry.all_of<TransformComponent>(parent)) break;", "if (parent == entt::null || !registry.all_of<TransformComponent>(parent)) break;", 'a destroyed parent is composed')
mut('R77', 'now-climb-no-transform-parent', AS, "if (parent == entt::null || !registry.valid(parent) || !registry.all_of<TransformComponent>(parent)) break;", "if (parent == entt::null || !registry.valid(parent)) break;", 'a parent that only groups is composed as if it had a transform')

mut('R50', 'engine-mode-noop', AE, "void AudioEngine::SetVoiceMode(VoiceId voice, bool loop, uint8_t group, uint8_t priority) {\n    if (!m_available) return;", "void AudioEngine::SetVoiceMode(VoiceId voice, bool loop, uint8_t group, uint8_t priority) {\n    (void)voice; (void)loop; (void)group; (void)priority;\n    if (m_available) return;", 'the engine passes nothing on')
mut('R51', 'engine-mode-always-forwards', AE, "    if (record.loop == loop && record.group == newGroup && record.priority == priority) return;\n", "", 'the mixer is asked every frame, whether or not anything changed')
mut('R52', 'engine-record-loop-stale', AE, "    record.loop = loop;\n    record.group = newGroup;\n    record.priority = priority;", "    record.group = newGroup;\n    record.priority = priority;", 'the engine forgets what it last told the voice about the loop flag')
mut('R53', 'engine-record-priority-stale', AE, "    record.loop = loop;\n    record.group = newGroup;\n    record.priority = priority;", "    record.loop = loop;\n    record.group = newGroup;", 'the engine forgets what it last told the voice about its priority')
mut('R54', 'engine-record-group-stale', AE, "    record.loop = loop;\n    record.group = newGroup;\n    record.priority = priority;", "    record.loop = loop;\n    record.priority = priority;", 'the engine forgets what it last told the voice about its group')
mut('R55', 'engine-slot-unchecked', AE, "const uint8_t newGroup = group < AudioGroups::kSlots ? group : record.group;", "const uint8_t newGroup = group;", 'the engine records a group that does not exist')
mut('R56', 'play-record-loop-wrong', AE, "VoiceRecord{path, params.loop,", "VoiceRecord{path, false,", 'a voice started as a loop is recorded as a one-shot')
mut('R57', 'play-record-priority-wrong', AE, "params.priority});", "uint8_t{128}});", 'a voice started at another priority is recorded at 128')
mut('R58', 'play-record-group-wrong', AE, "VoiceRecord{path, params.loop, params.group < AudioGroups::kSlots ? params.group : AudioGroups::Sfx,", "VoiceRecord{path, params.loop, AudioGroups::Sfx,", 'a voice started in another group is recorded in Sfx')
mut('R60', 'update-mode-not-sent', AS, "        audio.SetVoiceMode(source.voice, source.loop, group == AudioGroups::Invalid ? AudioGroups::Sfx : group, source.priority);\n", "        (void)group;\n", 'an edited Group, Looping or Priority never reaches the voice')
mut('R61', 'update-loop-not-sent', AS, "audio.SetVoiceMode(source.voice, source.loop, group ==", "audio.SetVoiceMode(source.voice, false, group ==", 'Looping is not passed')
mut('R62', 'update-priority-not-sent', AS, "AudioGroups::Sfx : group, source.priority);\n        audio.SetVoiceParameters", "AudioGroups::Sfx : group, 128);\n        audio.SetVoiceParameters", 'Priority is not passed')
mut('R63', 'update-group-not-sent', AS, "        audio.SetVoiceMode(source.voice, source.loop, group == AudioGroups::Invalid ? AudioGroups::Sfx : group, source.priority);\n", "        (void)group;\n        audio.SetVoiceMode(source.voice, source.loop, AudioGroups::Sfx, source.priority);\n", 'Group is not passed')
mut('R64', 'update-unknown-group-is-master', AS, "group == AudioGroups::Invalid ? AudioGroups::Sfx : group, source.priority);\n        audio.SetVoiceParameters", "group == AudioGroups::Invalid ? AudioGroups::Master : group, source.priority);\n        audio.SetVoiceParameters", 'a group nobody defined is the Master bus once the voice is playing')

# ---- the bound on the headless pump (the review's E08 follow-up) ----
mut('R70', 'pump-first-guard-dropped', AE, "    if (!(seconds > 0.0)) return 0;\n    if (seconds > 10.0) seconds = 10.0;", "    if (seconds <= 0.0) return 0;\n    if (seconds > 10.0) seconds = 10.0;", 'a NaN delta reaches the carry (E08 of the first pass, which only a timeout caught)')
mut('R71', 'pump-bound-nan-passes', AE, "std::min(ceiling, std::floor(m_pumpCarry + 1e-4))", "std::min(std::floor(m_pumpCarry + 1e-4), ceiling)", 'the second guard hands a NaN carry back (unreachable behind the first)')
mut('R72', 'pump-bound-too-low', AE, "const double ceiling = 10.0 * static_cast<double>(m_mixer->SampleRate()) + 1.0;", "const double ceiling = 1.0 * static_cast<double>(m_mixer->SampleRate()) + 1.0;", 'a stall of ten seconds renders only one')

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
