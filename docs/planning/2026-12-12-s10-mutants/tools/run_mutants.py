# The named defects of S10, one at a time: each is an exact text replaced once in one source file of a scratch worktree, the suites that can see it are built and
# run in stages (tools/common.py: the first stage that fails KILLS the mutant), the file is put back, and the mutant's patch is kept. A mutant that no stage fails
# ("SURVIVED") is a finding: a case is written, or the mutant stays with its reason in README.md.
#
#   git worktree add --detach /tmp/w1-mut-s10 <commit>; cmake -S /tmp/w1-mut-s10 -B /tmp/w1-mut-s10/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON -DSUPERSONIC_BUILD_EDITOR=OFF
#   WT=/tmp/w1-mut-s10 OUT=<dir> python3 run_mutants.py run [IDs...]      # `dry` only checks that every replacement applies exactly once
#
import sys, os, json, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import ROOT, sh, judge

OUT = os.environ.get('OUT', '/tmp/s10-mutants-out')

M = []
def mut(id, name, file, old, new, what):
    M.append((id, name, file, old, new, what))

MX = 'src/core/AudioMixer.cpp'
MH = 'src/core/AudioMixer.hpp'
AS = 'src/core/AudioSystem.cpp'
AE = 'src/core/AudioEngine.cpp'
CC = 'src/core/ComponentCodec.cpp'
LO = 'src/core/LaunchOptions.cpp'
AP = 'src/core/SupersonicApp.cpp'

# ---- the mixer: parameters, groups and the first block ----
mut('M01', 'first-block-ramps', MX, "    if (!v->mixed) {\n        // Nothing has been heard of this voice yet", "    if (false && !v->mixed) {\n        // Nothing has been heard of this voice yet", 'a voice that has not been mixed yet ramps from its first value instead of taking its first parameters at once')
mut('M02', 'add-pan-unclamped', MX, "const float pan = std::clamp(numberOr(params.pan, 0.0f), -1.0f, 1.0f);", "const float pan = numberOr(params.pan, 0.0f);", 'a pan of 2 at Add takes the square root of a negative number')
mut('M03', 'unknown-group-is-master', MX, "voice.group = params.group < AudioGroups::kSlots ? params.group : AudioGroups::Sfx;", "voice.group = params.group < AudioGroups::kSlots ? params.group : AudioGroups::Master;", 'a group that is not one of the sixteen is Master, not the default')
mut('M04', 'group-gain-first-set-ramps', MX, "    if (m_framesRendered == 0) m_groups[group].setNow(target);\n    else m_groups[group].retarget(target);", "    m_groups[group].retarget(target);", 'the first SetGroupGain of a mixer that has rendered nothing ramps')
mut('M05', 'master-applied-twice', MX, "    if (group == AudioGroups::Master) return master;\n", "", 'a voice in the Master group is scaled by Master twice')
mut('M06', 'group-gain-nan-accepted', MX, "if (group >= AudioGroups::kSlots || std::isnan(gain)) return;", "if (group >= AudioGroups::kSlots) return;", 'a NaN group gain is stored')
mut('M07', 'group-ramps-not-advanced', MX, "    for (Ramp& group : m_groups) group.advance(frames);\n", "", 'a group gain never reaches its target')
mut('M08', 'frames-rendered-not-counted', MX, "    m_framesRendered += frames;\n", "", 'every SetGroupGain is a first one')
mut('M09', 'groups-start-silent', MX, "for (Ramp& group : m_groups) group.setNow(1.0f);", "for (Ramp& group : m_groups) group.setNow(0.0f);", 'every group starts at zero')
mut('M10', 'voice-gain-ignores-cap', MX, "                               voice.cap.now();", "                               1.0f;", 'a voice the cap holds silent is heard')
mut('M11', 'ramping-groups-ignored', MX, "                                              : chainAt(voice.group, static_cast<uint32_t>(std::min<size_t>(frame, kRampFrames)))) *", "                                              : 1.0f) *", 'a group that is ramping is not applied until it has settled')
mut('M12', 'virtual-cursor-stops', MX, "        voice.cursor += voice.step;\n        if (!voice.loop && voice.cursor >= sourceEnd) {", "        if (!silent) voice.cursor += voice.step;\n        if (!voice.loop && voice.cursor >= sourceEnd) {", 'a virtual voice does not move: it comes back where it left')
mut('M13', 'finish-flag-continues', MX, "            voice.finished = true;\n            break;", "            voice.finished = true;", 'a one-shot goes on past its end in the same block (and wraps)')
mut('M14', 'loop-wrap-to-zero', MX, "            voice.cursor = std::fmod(voice.cursor, sourceEnd);", "            voice.cursor = 0.0;", 'a loop loses the fractional remainder at the wrap')
mut('M15', 'finish-one-frame-late', MX, "        if (!voice.loop && voice.cursor >= sourceEnd) {\n            // The block that renders", "        if (!voice.loop && voice.cursor > sourceEnd) {\n            // The block that renders", 'a clip of N frames at step 1 is finished after N+1')
mut('M16', 'is-playing-after-finish', MX, "    return v && !v->finished;", "    return v != nullptr;", 'a finished voice is still playing')

# ---- the voice cap: the count, the rank, the victim ----
mut('M20', 'ceiling-off-by-one', MX, "    if (liveCount() >= AudioVoiceLimits::kCeiling) {", "    if (liveCount() > AudioVoiceLimits::kCeiling) {", 'the 257th live voice is made')
mut('M21', 'ceiling-counts-only-audible', MX, "    if (liveCount() >= AudioVoiceLimits::kCeiling) {", "    if (audibleCount() >= AudioVoiceLimits::kCeiling) {", 'silent voices do not count to the ceiling: a game that adds zero-volume loops grows the list without end')
mut('M22', 'cap-counts-silent', MX, "    return !voice.finished && !voice.dying && !voice.capHeld && targetGain(voice) > 0.0f;", "    return !voice.finished && !voice.dying && !voice.capHeld;", 'a voice at zero volume takes one of the 64 slots')
mut('M23', 'cap-counts-finished', MX, "    return !voice.finished && !voice.dying && !voice.capHeld && targetGain(voice) > 0.0f;", "    return !voice.dying && !voice.capHeld && targetGain(voice) > 0.0f;", 'a voice that has ended still holds its slot until it is swept')
mut('M24', 'cap-counts-held', MX, "    return !voice.finished && !voice.dying && !voice.capHeld && targetGain(voice) > 0.0f;", "    return !voice.finished && !voice.dying && targetGain(voice) > 0.0f;", 'a loop the cap silenced still holds a slot, so nothing is ever silenced for good')
mut('M25', 'cap-counts-dying', MX, "    return !voice.finished && !voice.dying && !voice.capHeld && targetGain(voice) > 0.0f;", "    return !voice.finished && !voice.capHeld && targetGain(voice) > 0.0f;", 'a voice fading out under its replacement still holds the slot it gave up')
mut('M26', 'silent-newcomer-takes-a-slot', MX, "    if (gain > 0.0f && audibleCount() >= m_maxAudible) {", "    if (audibleCount() >= m_maxAudible) {", 'a voice at zero volume takes the place of an audible one')
mut('M27', 'no-priority-stealing', MX, "(victim->priority < voice.priority || (victim->priority == voice.priority && targetGain(*victim) <= gain))", "(victim->priority == voice.priority && targetGain(*victim) <= gain)", 'a higher priority does not take the place of a lower one')
mut('M28', 'equal-gain-does-not-steal', MX, "targetGain(*victim) <= gain))", "targetGain(*victim) < gain))", 'a newcomer as loud as the quietest of its priority is the one refused')
mut('M29', 'quieter-victim-test-dropped', MX, "(victim->priority < voice.priority || (victim->priority == voice.priority && targetGain(*victim) <= gain))", "(victim->priority < voice.priority || victim->priority == voice.priority)", 'a quieter newcomer takes the place of a louder voice of its priority')
mut('M30', 'victim-is-newest-of-equals', MX, "(voice.priority == lowest->priority && gain < lowestGain)", "(voice.priority == lowest->priority && gain <= lowestGain)", 'on a tie the newest voice is taken from, not the oldest')
mut('M31', 'victim-is-highest-priority', MX, "if (!lowest || voice.priority < lowest->priority ||", "if (!lowest || voice.priority > lowest->priority ||", 'the voice taken from is the most important one')
mut('M32', 'victim-is-loudest', MX, "(voice.priority == lowest->priority && gain < lowestGain)", "(voice.priority == lowest->priority && gain > lowestGain)", 'among equals the loudest is taken from')
mut('M33', 'victim-cut-not-faded', MX, "    if (it->mixed) {\n        // It was heard, so it is not cut", "    if (false && it->mixed) {\n        // It was heard, so it is not cut", 'a voice taken from stops dead (a click)')
mut('M34', 'unmixed-victim-kept', MX, "    } else {\n        m_voices.erase(it);\n    }\n}", "    } else {\n    }\n}", 'a victim that was never heard is not removed: it is audible past the cap')
mut('M35', 'stolen-not-reported', MX, "    m_stolenIds.push_back(id);\n", "", 'the engine is never told which voice the cap took, and keeps its path')
mut('M36', 'loop-victim-stolen', MX, "            if (victim->loop) {\n                demote(*victim);", "            if (false && victim->loop) {\n                demote(*victim);", 'a loop the cap takes from is lost for good, not silenced until a slot is free')
mut('M37', 'demote-is-a-step', MX, "    if (voice.mixed) voice.cap.retarget(0.0f); else voice.cap.setNow(0.0f);", "    voice.cap.setNow(0.0f);", 'a loop the cap silences stops dead (a click)')
mut('M38', 'promote-is-a-step', MX, "    if (voice.mixed) voice.cap.retarget(1.0f); else voice.cap.setNow(1.0f);", "    voice.cap.setNow(1.0f);", 'a loop the cap brings back starts dead loud (a click)')
mut('M39', 'loser-loop-audible', MX, "            voice.capHeld = true;\n            voice.cap.setNow(0.0f);", "            voice.capHeld = true;", 'a loop that lost the cap is heard while counted as silent')
mut('M40', 'loser-loop-not-held', MX, "            voice.capHeld = true;\n            voice.cap.setNow(0.0f);", "            voice.cap.setNow(0.0f);", 'a loop that lost the cap is silent and not held: it never comes back')
mut('M41', 'loser-loop-status-lost', MX, "            if (status) *status = AudioPlayStatus::Virtualised;\n", "", 'the caller is told Started for a loop that is silent')
mut('M42', 'loser-oneshot-not-counted', MX, "        } else {\n            ++m_refusedCount;\n            if (status) *status = AudioPlayStatus::Refused;", "        } else {\n            if (status) *status = AudioPlayStatus::Refused;", 'a refused one-shot is not counted')
mut('M43', 'loser-oneshot-status-lost', MX, "        } else {\n            ++m_refusedCount;\n            if (status) *status = AudioPlayStatus::Refused;", "        } else {\n            ++m_refusedCount;", 'a refused one-shot reads Started')
mut('M44', 'ceiling-refusal-not-counted', MX, "        ++m_refusedCount;\n        if (status) *status = AudioPlayStatus::Refused;\n        return kInvalidVoice;\n    }\n\n    // The audible cap", "        if (status) *status = AudioPlayStatus::Refused;\n        return kInvalidVoice;\n    }\n\n    // The audible cap", 'a voice refused at the ceiling is not counted')
mut('M45', 'ceiling-refusal-status-lost', MX, "        ++m_refusedCount;\n        if (status) *status = AudioPlayStatus::Refused;\n        return kInvalidVoice;\n    }\n\n    // The audible cap", "        ++m_refusedCount;\n        return kInvalidVoice;\n    }\n\n    // The audible cap", 'a voice refused at the ceiling reads Started')
mut('M46', 'steal-not-counted', MX, "                ++m_stolenCount;\n", "", 'a stolen one-shot is not counted')
mut('M47', 'demote-not-counted', MX, "                demote(*victim);\n                ++m_virtualisedCount;", "                demote(*victim);", 'a silenced loop is not counted')
mut('M48', 'loser-loop-not-counted', MX, "            voice.cap.setNow(0.0f);\n            ++m_virtualisedCount;", "            voice.cap.setNow(0.0f);", 'a loop that lost the cap is not counted')
mut('M49', 'peak-not-tracked', MX, "    m_peakVoices = std::max<uint32_t>(m_peakVoices, static_cast<uint32_t>(liveCount()));\n", "", 'the high-water mark is never raised')
mut('M50', 'stats-virtual-ignores-silent', MX, "if (voice.capHeld || targetGain(voice) <= 0.0f) ++stats.virtualVoices;", "if (voice.capHeld) ++stats.virtualVoices;", 'a voice at zero volume is not a virtual voice')
mut('M51', 'stats-virtual-ignores-held', MX, "if (voice.capHeld || targetGain(voice) <= 0.0f) ++stats.virtualVoices;", "if (targetGain(voice) <= 0.0f) ++stats.virtualVoices;", 'a loop the cap holds is not a virtual voice')
mut('M52', 'stats-counts-dying', MX, "        if (voice.dying) {\n            ++stats.fading;\n            continue;\n        }\n        if (voice.finished) continue;\n        ++stats.voices;", "        if (voice.dying) ++stats.fading;\n        if (voice.finished) continue;\n        ++stats.voices;", 'a voice fading out is counted as live')
mut('M72', 'stats-fading-never-counted', MX, "            ++stats.fading;\n            continue;", "            continue;", 'the voices the cap took are never counted as fading, so a stolen voice left in the mixer cannot be seen')
mut('M53', 'voice-count-counts-dying', MX, "    for (const Voice& voice : m_voices) count += voice.dying ? 0 : 1;", "    for (const Voice& voice : m_voices) { (void)voice; count += 1; }", 'VoiceCount counts a voice the cap took')
mut('M54', 'find-returns-dying', MX, "    return (it != m_voices.end() && it->id == id && !it->dying) ? &*it : nullptr;\n}\n\nconst AudioMixer::Voice*", "    return (it != m_voices.end() && it->id == id) ? &*it : nullptr;\n}\n\nconst AudioMixer::Voice*", 'a caller can still reach a voice the cap took (non-const find)')
mut('M55', 'sweep-keeps-dying', MX, "[](const Voice& voice) { return voice.dying && (voice.finished || voice.volume.settled()); }", "[](const Voice& voice) { return voice.dying && voice.finished; }", 'a voice that has faded out is never removed')
mut('M56', 'sweep-too-early', MX, "[](const Voice& voice) { return voice.dying && (voice.finished || voice.volume.settled()); }", "[](const Voice& voice) { return voice.dying; }", 'a voice taken from is removed in the first block, before its fade')
mut('M57', 'max-voices-can-be-zero', MX, "m_maxAudible = std::clamp<uint32_t>(maxAudible, 1u, AudioVoiceLimits::kMaxAudible);", "m_maxAudible = std::clamp<uint32_t>(maxAudible, 0u, AudioVoiceLimits::kMaxAudible);", 'a cap of 0 is accepted and nothing can be heard')
mut('M58', 'max-voices-unbounded', MX, "m_maxAudible = std::clamp<uint32_t>(maxAudible, 1u, AudioVoiceLimits::kMaxAudible);", "m_maxAudible = std::max<uint32_t>(maxAudible, 1u);", 'a cap of a million is accepted')

# ---- where the cap gives a slot back ----
mut('M60', 'rebalance-newest-first', MX, "(voice.priority == best->priority && gain > bestGain)", "(voice.priority == best->priority && gain >= bestGain)", 'a freed slot goes to the newest of equals, not the oldest')
mut('M61', 'rebalance-quietest-first', MX, "(voice.priority == best->priority && gain > bestGain)", "(voice.priority == best->priority && gain < bestGain)", 'a freed slot goes to the quietest of its priority')
mut('M62', 'rebalance-least-important-first', MX, "if (!best || voice.priority > best->priority ||", "if (!best || voice.priority < best->priority ||", 'a freed slot goes to the least important held loop')
mut('M63', 'rebalance-takes-silent', MX, "            if (gain <= 0.0f) continue;   // it would take a slot it could not use\n", "", 'a held loop at zero volume is given a slot it cannot use, and a loud one waits')
mut('M64', 'remove-no-rebalance', MX, "    // The slot it held is free for a voice the cap was holding.\n    rebalance();", "    // The slot it held is free for a voice the cap was holding.", 'a voice stopped by its owner leaves its slot empty')
mut('M65', 'set-parameters-no-rebalance', MX, "    // has freed one.\n    rebalance();", "    // has freed one.", 'a loop turned up from zero does not take its slot back')
mut('M66', 'group-gain-no-rebalance', MX, "    // A group taken to zero frees the slots of its voices, and one brought back may have held voices to return to.\n    rebalance();", "    // A group taken to zero frees the slots of its voices, and one brought back may have held voices to return to.", 'silencing a group does not free its slots')
mut('M67', 'set-max-no-rebalance', MX, "    // A larger cap has room the held voices can have; a smaller one takes nothing back (it acts when a voice is added).\n    rebalance();", "    // A larger cap has room the held voices can have; a smaller one takes nothing back (it acts when a voice is added).", 'a larger cap does not bring back the held loops')
mut('M68', 'mix-no-rebalance', MX, "    sweepDying();\n    rebalance();", "    sweepDying();", 'a one-shot that ends does not give its slot to a held loop')

# ---- the ramp (a header) ----
mut('M70', 'retarget-from-target', MH, "            from = now();\n            to = value;", "            from = to;\n            to = value;", 'a retarget in mid-ramp starts from the old target, not from where the ramp has reached (a step)')
mut('M71', 'advance-overruns', MH, "            pos += static_cast<uint32_t>(frames < left ? frames : left);", "            (void)left;\n            pos += static_cast<uint32_t>(frames);", 'a ramp advanced by a long block overflows its position')

# ---- AudioSystem::FindListener ----
mut('S01', 'listener-not-primary', AS, "        if (!listener.isPrimary) continue;\n", "", 'a listener that is not the primary one is heard from')
mut('S02', 'listener-ignores-activation', AS, "        if (anyInactive && !Activation::IsActive(registry, entity)) continue;\n", "        (void)anyInactive;\n", 'a listener switched off in the hierarchy still hears')
mut('S03', 'listener-without-transform', AS, "        if (!registry.all_of<TransformComponent>(entity) && !registry.all_of<WorldTransformComponent>(entity)) continue;\n", "", 'a listener with nowhere to be is the listener, at the origin')
mut('S04', 'listener-forward-sign', AS, "pose.forward = -unitAxis(glm::vec3(world[2]), -pose.forward);", "pose.forward = unitAxis(glm::vec3(world[2]), pose.forward);", 'the listener faces +Z, not -Z')
mut('S05', 'listener-right-raw', AS, "pose.right = unitAxis(glm::vec3(world[0]), pose.right);", "pose.right = glm::vec3(world[0]);", 'a scaled listener pans by its scale')
mut('S06', 'listener-space-not-copied', AS, "        pose.space = listener.space;\n", "", 'a planar listener hears in 3D')
mut('S07', 'listener-position-origin', AS, "        pose.position = glm::vec3(world[3]);\n", "", 'a listener hears from the origin')
mut('S08', 'camera-fallback-ignored', AS, "if (const entt::entity camEntity = FindPrimaryCamera(registry); camEntity != entt::null) {", "if (const entt::entity camEntity = FindPrimaryCamera(registry); false && camEntity != entt::null) {", 'with no listener the camera is not used')
mut('S09', 'camera-right-is-front', AS, "        pose.right = camera.right;", "        pose.right = camera.front;", 'the camera fallback pans by the camera\'s front')
mut('S10', 'listener-position-local', AS, "        const glm::mat4 world = TransformSystem::GetWorldMatrix(registry, entity);", "        const glm::mat4 world = registry.get<TransformComponent>(entity).getModelMatrix();", 'a listener under a moved parent hears from where its local transform is')

# ---- AudioSystem::ComputeSpatial ----
mut('C01', 'inverse-factor-ignored', AS, "attenuation = reference / (reference + factor * (distance - reference));", "attenuation = reference / (reference + (distance - reference));", 'the rolloff factor does nothing for the inverse model')
mut('C02', 'linear-span-wrong', AS, "attenuation = 1.0f - factor * (distance - reference) / (maximum - reference);", "attenuation = 1.0f - factor * (distance - reference) / maximum;", 'the linear model reaches zero at the wrong distance')
mut('C03', 'log-denominator-wrong', AS, "/ std::log(maximum / reference);", "/ std::log(maximum);", 'the logarithmic model reaches zero at the wrong distance')
mut('C04', 'log-numerator-unscaled', AS, "std::log(1.0f + factor * (distance - reference) / reference)", "std::log(1.0f + factor * (distance - reference))", 'the logarithmic model is not in units of the reference distance')
mut('C05', 'none-attenuates', AS, "            case AudioRolloff::None:\n                break;", "            case AudioRolloff::None:\n                attenuation = 0.5f;\n                break;", 'the none model attenuates')
mut('C06', 'tail-band-missing', AS, "            if (distance > fadeStart) attenuation *= (maximum - distance) / (maximum - fadeStart);\n", "            (void)fadeStart;\n", 'the inverse model steps from 0.0375 to 0 at maxDistance (a click)')
mut('C07', 'tail-band-from-half', AS, "std::max(reference, 0.9f * maximum)", "std::max(reference, 0.5f * maximum)", 'the tail band is the last half, not the last tenth')
mut('C08', 'tail-band-floor-dropped', AS, "std::max(reference, 0.9f * maximum)", "0.9f * maximum", 'a reference distance past 0.9 of the maximum starts the band inside the reference distance')
mut('C09', 'attenuation-unclamped', AS, "            attenuation = std::clamp(attenuation, 0.0f, 1.0f);\n", "", 'a factor above one makes a negative attenuation')
mut('C10', 'beyond-max-not-silent', AS, "        if (distance >= maximum) {\n            attenuation = 0.0f;\n        } else {", "        if (false) {\n            attenuation = 0.0f;\n        } else {", 'beyond maxDistance is whatever each model says')
mut('C11', 'inside-reference-attenuated', AS, "    if (distance > reference) {\n        if (distance >= maximum) {", "    if (distance > 0.0f) {\n        if (distance >= maximum) {", 'inside the reference distance a large factor attenuates')
mut('C12', 'blend-pan-not-scaled', AS, "result.pan = std::clamp(pan * blend, -1.0f, 1.0f);", "result.pan = std::clamp(pan, -1.0f, 1.0f);", 'a half-positional source pans fully')
mut('C13', 'blend-gain-formula', AS, "std::clamp(1.0f - blend + blend * attenuation, 0.0f, 1.0f)", "std::clamp(blend * attenuation, 0.0f, 1.0f)", 'a blend of zero is silent, not the source as authored')
mut('C14', 'blend-nan-is-flat', AS, "numberOr(spatialBlend, 1.0f)", "numberOr(spatialBlend, 0.0f)", 'a NaN blend is not positional')
mut('C15', 'blend-unclamped', AS, "std::clamp(numberOr(spatialBlend, 1.0f), 0.0f, 1.0f)", "numberOr(spatialBlend, 1.0f)", 'a blend of 3 amplifies')
mut('C16', 'xy-keeps-depth', AS, "        toSource.z = 0.0f;\n", "", 'a planar XY listener counts depth as distance')
mut('C17', 'xz-keeps-height', AS, "        toSource.y = 0.0f;\n", "", 'a planar XZ listener counts height as distance')
mut('C18', 'xy-right-unprojected', AS, "        right = unitAxis(glm::vec3(right.x, right.y, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f));\n", "", 'a turned planar XY listener pans by the part of its axis across the plane')
mut('C19', 'xz-right-unprojected', AS, "        right = unitAxis(glm::vec3(right.x, 0.0f, right.z), glm::vec3(1.0f, 0.0f, 0.0f));\n", "", 'a turned planar XZ listener pans by the part of its axis across the plane')
mut('C20', 'plane-axis-fallback-zero', AS, "right = unitAxis(glm::vec3(right.x, right.y, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f));", "right = unitAxis(glm::vec3(right.x, right.y, 0.0f), glm::vec3(0.0f, 0.0f, 0.0f));", 'a planar listener whose axis points across the plane has no pan')
mut('C21', 'non-finite-source-heard', AS, "    if (!std::isfinite(distance)) return silent;\n", "    (void)silent;\n", 'a source at infinity is heard as a NaN')
mut('C22', 'pan-sign', AS, "if (distance > 0.0001f) pan = glm::dot(toSource / distance, right);", "if (distance > 0.0001f) pan = -glm::dot(toSource / distance, right);", 'a source on the right is heard on the left')
mut('C23', 'reference-floor-dropped', AS, "std::max(numberOr(referenceDistance, 0.0f), 1e-4f)", "numberOr(referenceDistance, 0.0f)", 'a reference distance of zero divides by zero')
mut('C24', 'factor-floor-dropped', AS, "std::max(numberOr(rolloffFactor, 1.0f), 0.0f)", "numberOr(rolloffFactor, 1.0f)", 'a negative factor gets louder with distance')
mut('C25', 'factor-nan-is-zero', AS, "numberOr(rolloffFactor, 1.0f)", "numberOr(rolloffFactor, 0.0f)", 'a NaN factor does not attenuate')
mut('C26', 'max-nan-is-far', AS, "numberOr(maxDistance, 0.0f)", "numberOr(maxDistance, 1e9f)", 'a NaN max distance is not silent')

# ---- AudioSystem::Update ----
mut('U01', 'volume-ignores-spatial', AS, "std::clamp(source.volume * spatial.gain, 0.0f, 1.0f)", "std::clamp(source.volume, 0.0f, 1.0f)", 'distance does not attenuate')
mut('U02', 'pan-ignored', AS, "        const float pan = spatial.pan;", "        const float pan = 0.0f;", 'a source is always centred')
mut('U03', 'source-local-position', AS, "glm::vec3(TransformSystem::GetWorldMatrix(registry, entity)[3])", "registry.get<TransformComponent>(entity).position", 'a source under a moved parent is heard where its local position is')
mut('U04', 'blend-not-passed', AS, "source.spatialBlend, source.rolloff,", "1.0f, source.rolloff,", 'the source\'s spatial blend is not read')
mut('U05', 'rolloff-not-passed', AS, "source.rolloff, source.rolloffFactor,", "AudioRolloff::Inverse, source.rolloffFactor,", 'the source\'s rolloff model is not read')
mut('U06', 'factor-not-passed', AS, "source.rolloff, source.rolloffFactor,", "source.rolloff, 1.0f,", 'the source\'s rolloff factor is not read')
mut('U07', 'group-not-passed', AS, "            params.group = group == AudioGroups::Invalid ? AudioGroups::Sfx : group;", "            (void)group;\n            params.group = AudioGroups::Sfx;", 'the source\'s group is not used')
mut('U08', 'unknown-group-is-master', AS, "group == AudioGroups::Invalid ? AudioGroups::Sfx : group", "group == AudioGroups::Invalid ? AudioGroups::Master : group", 'a source with a group nobody defined is on the Master bus')
mut('U09', 'priority-not-passed', AS, "            params.priority = source.priority;\n", "", 'the source\'s priority is not used')
mut('U10', 'play-volume-not-spatial', AS, "            params.volume = volume;", "            params.volume = source.volume;", 'a source starts at its own volume and ramps to its spatial one')
mut('U11', 'play-pan-not-given', AS, "            params.pan = pan;\n", "", 'a source starts centred and ramps to its pan')
mut('U12', 'oneshot-restarts', AS, "        if (!source.loop && !source.finishedFile.empty()) continue;   // played through, and the file is still the one it played\n", "", 'a non-looping source plays for ever')
mut('U13', 'finished-file-is-current', AS, "source.finishedFile = read.empty() ? source.soundFile : read;", "source.finishedFile = source.soundFile; (void)read;", 'a file changed on the frame the voice ended is taken for the one that played')
mut('U14', 'finished-file-kept', AS, "if (source.loop || source.finishedFile != source.soundFile) source.finishedFile.clear();", "if (source.loop) source.finishedFile.clear();", 'a source whose file changed after it played through does not play the new one')
mut('U15', 'refused-oneshot-retries', AS, "                    else source.finishedFile = source.soundFile;", "                    else {}", 'a one-shot the cap refused tries again every frame')
mut('U16', 'refused-loop-no-wait', AS, "if (source.loop) source.retryAfter = kRefusedRetrySeconds;", "if (source.loop) source.retryAfter = 0.0f * kRefusedRetrySeconds;", 'a refused loop asks again every frame')
mut('U17', 'retry-never-counts-down', AS, "        if (source.retryAfter > 0.0f) source.retryAfter = std::max(0.0f, source.retryAfter - std::max(0.0f, numberOrZero(deltaTime)));\n", "        (void)&numberOrZero;\n", 'a refused loop never asks again')
mut('U18', 'retry-delta-unguarded', AS, "        if (source.retryAfter > 0.0f) source.retryAfter = std::max(0.0f, source.retryAfter - std::max(0.0f, numberOrZero(deltaTime)));\n", "        if (source.retryAfter > 0.0f) source.retryAfter = std::max(0.0f, source.retryAfter - deltaTime);\n        (void)&numberOrZero;\n", 'a negative delta lengthens the wait')
mut('U19', 'refused-is-failed-forever', AS, "                case AudioPlayStatus::Refused:\n", "                case AudioPlayStatus::Virtualised:\n", 'a source the cap refused is marked failedToLoad and never asks again')
mut('U20', 'failed-not-remembered', AS, "                    source.failedToLoad = true;\n                    break;", "                    source.failedToLoad = false;\n                    break;", 'a missing file is opened again every frame')
mut('U21', 'auto-pump-removed', AS, "    if (audio.AutoPumps()) audio.PumpHeadlessFor(static_cast<double>(deltaTime));\n", "", 'a headless engine renders nothing between frames')
mut('U22', 'set-parameters-own-volume', AS, "audio.SetVoiceParameters(source.voice, volume, source.pitch, pan);", "audio.SetVoiceParameters(source.voice, source.volume, source.pitch, pan);", 'a playing source is not moved by distance')
mut('U23', 'oneshot-end-not-seen', AS, "!source.loop && source.voice != AudioEngine::kInvalidVoice && !audio.IsVoicePlaying(source.voice)", "!source.loop && source.voice != AudioEngine::kInvalidVoice && audio.IsVoicePlaying(source.voice)", 'a one-shot is over while it plays and not when it ends')

# ---- AudioEngine: the headless mode ----
mut('E01', 'headless-rate-default', AE, "options.sampleRate ? options.sampleRate : 48000u", "options.sampleRate ? options.sampleRate : 44100u", 'a headless engine with no rate asked for is 44.1 kHz')
mut('E02', 'headless-mono', AE, "std::make_unique<AudioMixer>(options.sampleRate ? options.sampleRate : 48000u, uint16_t{2})", "std::make_unique<AudioMixer>(options.sampleRate ? options.sampleRate : 48000u, uint16_t{1})", 'a headless engine mixes mono into a stereo buffer')
mut('E03', 'headless-unavailable', AE, "    m_available = true;\n    m_status = \"headless (no device)\";", "    m_status = \"headless (no device)\";", 'a headless engine refuses every sound')
mut('E04', 'headless-autopump-not-kept', AE, "    m_autoPump = options.autoPump;\n", "", 'AudioEngineOptions::autoPump does nothing')
mut('E05', 'pump-carry-kept', AE, "    m_pumpCarry -= whole;\n", "", 'the fraction of a frame is carried twice')
mut('E06', 'pump-no-epsilon', AE, "std::floor(m_pumpCarry + 1e-4)", "std::floor(m_pumpCarry)", 'a step of 0.01 s renders 479 frames and drifts')
mut('E07', 'pump-no-stall-clamp', AE, "    if (seconds > 10.0) seconds = 10.0;\n", "", 'a stall of an hour renders an hour of sound')
mut('E08', 'pump-zero-and-nan-pass', AE, "if (!(seconds > 0.0)) return 0;", "if (seconds <= 0.0) return 0;", 'a NaN delta reaches the carry')
mut('E09', 'pump-not-counted', AE, "    m_framesPumped += frames;\n", "", 'FramesPumped stays zero')
mut('E10', 'pump-ignores-buffer', AE, "    if (interleavedOut) {\n        m_mixer->Mix(interleavedOut, frames);", "    if (false && interleavedOut) {\n        m_mixer->Mix(interleavedOut, frames);", 'a caller that wants the samples gets none')
mut('E11', 'stolen-path-kept', AE, "        for (const VoiceId taken : m_mixer->TakeStolen()) m_voicePaths.erase(taken);\n", "        (void)m_mixer->TakeStolen();\n", 'the engine goes on knowing the path of a voice the cap took')
mut('E12', 'failed-voice-registered', AE, "    if (id != kInvalidVoice) m_voicePaths.emplace(id, path);", "    m_voicePaths.emplace(id, path);", 'a refused play registers the invalid voice')
mut('E13', 'no-device-status-lost', AE, "    status = AudioPlayStatus::NoDevice;\n    if (!m_available) return kInvalidVoice;", "    if (!m_available) return kInvalidVoice;", 'an engine with no device says Started')
mut('E14', 'clip-status-lost', AE, "    status = AudioPlayStatus::ClipUnavailable;\n    const AudioClip* clip", "    const AudioClip* clip", 'a missing file says Started')
mut('E15', 'loop-priority-flat', AE, "params.priority = loop ? 192 : 128;", "params.priority = 128;", 'a loop started through the old overload is no more important than a footstep')
mut('E16', 'groups-one-too-many', AE, "if (kBuiltinGroupCount + m_userGroups.size() >= AudioGroups::kSlots) return AudioGroups::Invalid;", "if (kBuiltinGroupCount + m_userGroups.size() > AudioGroups::kSlots) return AudioGroups::Invalid;", 'a seventeenth group is defined, past the table')
mut('E17', 'group-redefined', AE, "    if (existing != AudioGroups::Invalid) return existing;\n", "    (void)existing;\n", 'defining a group twice makes two')
mut('E18', 'group-empty-name', AE, "    if (name.empty()) return AudioGroups::Invalid;\n", "", 'a group with no name is defined')
mut('E19', 'report-ignores-refusals', AE, "stats.stolen == 0 && stats.refused == 0 && stats.virtualised == 0", "stats.stolen == 0 && stats.virtualised == 0", 'a run that only refused voices says nothing')
mut('E20', 'report-swaps-numbers', AE, "std::to_string(stats.refused) +\n           \" refused, \"", "std::to_string(stats.stolen) +\n           \" refused, \"", 'the line prints the stolen count as the refused count')

# ---- --no-audio ----
mut('L01', 'no-audio-not-parsed', LO, "            options.noAudio = true;", "            options.noAudio = false;", '--no-audio is accepted and does nothing')
mut('L02', 'no-audio-not-in-usage', LO, "           \"  --no-audio      make no sound: the audio engine runs with no device, so a capture\\n\"\n           \"                  on a desk in use is silent and every voice call still works\\n\"\n", "", '--no-audio is not in the usage text')
mut('L03', 'no-audio-not-used', AP, "    audioOptions.headless = options.noAudio;\n", "", 'the app builds a device engine whatever --no-audio says')

# ---- the codec ----
mut('K01', 'rolloff-word-misspelt', CC, "case AudioRolloff::Linear: return \"linear\";", "case AudioRolloff::Linear: return \"lineal\";", 'a linear source is written with a word it cannot read back')
mut('K02', 'rolloff-linear-unread', CC, "    if (word == \"linear\") return AudioRolloff::Linear;\n", "", 'a linear source reads back as inverse')
mut('K03', 'rolloff-log-read-as-linear', CC, "if (word == \"logarithmic\") return AudioRolloff::Logarithmic;", "if (word == \"logarithmic\") return AudioRolloff::Linear;", 'a logarithmic source reads back as linear')
mut('K04', 'rolloff-none-unread', CC, "    if (word == \"none\") return AudioRolloff::None;\n", "", 'a none source reads back as inverse')
mut('K05', 'rolloff-unknown-is-none', CC, "    if (word == \"none\") return AudioRolloff::None;\n    return AudioRolloff::Inverse;", "    if (word == \"none\") return AudioRolloff::None;\n    return AudioRolloff::None;", 'a rolloff word this build does not know is the none model')
mut('K06', 'rolloff-none-written-as-inverse', CC, "case AudioRolloff::None: return \"none\";", "case AudioRolloff::None: return \"inverse\";", 'a none source is written as inverse')
mut('K07', 'space-xy-written-as-xz', CC, "case ListenerSpace::PlaneXY: return \"xy\";", "case ListenerSpace::PlaneXY: return \"xz\";", 'an XY listener is written as XZ')
mut('K08', 'space-xz-unread', CC, "    if (word == \"xz\") return ListenerSpace::PlaneXZ;\n", "", 'an XZ listener reads back as 3D')
mut('K09', 'space-always-written', CC, "if (listener->space != ListenerSpace::Spatial3D) out <<", "if (true) out <<", 'a 3D listener gets a key and every old scene changes text')
mut('K10', 'space-never-written', CC, "if (listener->space != ListenerSpace::Spatial3D) out <<", "if (false) out <<", 'a planar listener is saved as 3D')
mut('K11', 'space-not-read', CC, "        listener.space = readListenerSpace(node[\"AudioListener\"][\"Space\"]);\n", "        (void)&readListenerSpace;\n", 'a planar listener loads as 3D')
mut('K12', 'blend-always-written', CC, "if (audio->spatialBlend != 1.0f) out", "if (true) out", 'a source with the default blend gets a key and every old scene changes text')
mut('K13', 'blend-never-written', CC, "if (audio->spatialBlend != 1.0f) out", "if (false) out", 'a flat source is saved as positional')
mut('K14', 'rolloff-always-written', CC, "if (audio->rolloff != AudioRolloff::Inverse) out", "if (true) out", 'a default rolloff is written')
mut('K15', 'rolloff-never-written', CC, "if (audio->rolloff != AudioRolloff::Inverse) out", "if (false) out", 'a linear source is saved as inverse')
mut('K16', 'factor-never-written', CC, "if (audio->rolloffFactor != 1.0f) out", "if (false) out", 'a factor of 2 is saved as 1')
mut('K17', 'factor-always-written', CC, "if (audio->rolloffFactor != 1.0f) out", "if (true) out", 'a default factor is written')
mut('K18', 'group-never-written', CC, "if (audio->group != \"Sfx\") out", "if (false) out", 'a Music source is saved as Sfx')
mut('K19', 'group-always-written', CC, "if (audio->group != \"Sfx\") out", "if (true) out", 'a default group is written')
mut('K20', 'priority-never-written', CC, "if (audio->priority != 128) out", "if (false) out", 'a priority of 200 is saved as 128')
mut('K21', 'priority-always-written', CC, "if (audio->priority != 128) out", "if (true) out", 'a default priority is written')
mut('K22', 'group-not-escaped', CC, "Json::Escape(audio->group)", "audio->group", 'a group name with a quote in it writes a broken file')
mut('K23', 'blend-default-zero', CC, "a[\"SpatialBlend\"].AsFloat(1.0f)", "a[\"SpatialBlend\"].AsFloat(0.0f)", 'a scene saved before the key existed loads flat')
mut('K24', 'factor-default-zero', CC, "a[\"RolloffFactor\"].AsFloat(1.0f)", "a[\"RolloffFactor\"].AsFloat(0.0f)", 'a scene saved before the key existed does not attenuate')
mut('K25', 'group-default-empty', CC, "a[\"Group\"].AsString(\"Sfx\")", "a[\"Group\"].AsString(\"\")", 'a scene saved before the key existed has a source in no group')
mut('K26', 'priority-default-zero', CC, "a[\"Priority\"].AsNumber(128.0)", "a[\"Priority\"].AsNumber(0.0)", 'a scene saved before the key existed has the least important sources')
mut('K27', 'priority-unclamped', CC, "std::clamp(asI32(a[\"Priority\"].AsNumber(128.0)), 0, 255)", "asI32(a[\"Priority\"].AsNumber(128.0))", 'a hand-edited priority of 300 wraps to 44')
mut('K28', 'priority-clamp-254', CC, "asI32(a[\"Priority\"].AsNumber(128.0)), 0, 255)", "asI32(a[\"Priority\"].AsNumber(128.0)), 0, 254)", 'a priority of 255 reads as 254')
mut('K29', 'rolloff-not-read', CC, "        audio.rolloff = readRolloff(a[\"Rolloff\"]);\n", "        (void)&readRolloff;\n", 'every source loads with the inverse model')
mut('K30', 'blend-not-read', CC, "        audio.spatialBlend = a[\"SpatialBlend\"].AsFloat(1.0f);\n", "", 'every source loads positional')
mut('K31', 'group-not-read', CC, "        audio.group = a[\"Group\"].AsString(\"Sfx\");\n", "", 'every source loads in Sfx')
mut('K32', 'factor-not-read', CC, "        audio.rolloffFactor = a[\"RolloffFactor\"].AsFloat(1.0f);\n", "", 'every source loads with a factor of 1')
mut('K33', 'priority-not-read', CC, "        audio.priority = static_cast<uint8_t>(std::clamp(asI32(a[\"Priority\"].AsNumber(128.0)), 0, 255));\n", "", 'every source loads with 128')
mut('K34', 'priority-written-as-char', CC, "static_cast<int>(audio->priority)", "audio->priority", 'a priority is written as a character')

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
