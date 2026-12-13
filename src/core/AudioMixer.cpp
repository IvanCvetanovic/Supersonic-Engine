#include "core/AudioMixer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Supersonic {

namespace {

size_t frameCount(const AudioClip& clip) {
    const uint32_t bytesPerFrame = clip.channels * (clip.bitsPerSample / 8u);
    if (bytesPerFrame == 0) return 0;
    return clip.pcm.size() / bytesPerFrame;
}

// Constant-power pan, matching the XAudio2 output matrix. Centre gives both sides 1/sqrt(2), so panning does not
// change perceived loudness.
float leftSideOf(float pan) { return std::sqrt(0.5f * (1.0f - pan)); }
float rightSideOf(float pan) { return std::sqrt(0.5f * (1.0f + pan)); }

} // namespace

AudioMixer::AudioMixer(uint32_t outputSampleRate, uint16_t outputChannels)
    : m_outputSampleRate(outputSampleRate ? outputSampleRate : 48000u),
      m_outputChannels(outputChannels ? outputChannels : uint16_t{2}) {
    for (Ramp& group : m_groups) group.setNow(1.0f);
}

float AudioMixer::sampleAt(const AudioClip& clip, size_t frame, uint16_t channel) {
    const uint16_t bytesPerSample = clip.bitsPerSample / 8u;
    if (bytesPerSample == 0 || clip.channels == 0) return 0.0f;

    // A mono clip asked for its right channel returns its only channel, which
    // is what lets the mix loop treat every clip as if it had as many channels
    // as the output.
    const uint16_t sourceChannel = channel < clip.channels ? channel : uint16_t{0};

    const size_t offset = (frame * clip.channels + sourceChannel) * bytesPerSample;
    if (offset + bytesPerSample > clip.pcm.size()) return 0.0f;

    const uint8_t* p = clip.pcm.data() + offset;

    switch (clip.bitsPerSample) {
    case 8: {
        // 8-bit WAV is unsigned with 128 as silence, unlike every other depth.
        return (static_cast<float>(*p) - 128.0f) / 128.0f;
    }
    case 16: {
        int16_t v = 0;
        std::memcpy(&v, p, sizeof(v));
        return static_cast<float>(v) / 32768.0f;
    }
    case 24: {
        // Sign-extend the top byte into a 32-bit value.
        const int32_t v = (static_cast<int32_t>(static_cast<int8_t>(p[2])) << 16) |
                          (static_cast<int32_t>(p[1]) << 8) |
                           static_cast<int32_t>(p[0]);
        return static_cast<float>(v) / 8388608.0f;
    }
    case 32: {
        // LoadWav only accepts 32-bit as IEEE float, so this is not an int.
        float v = 0.0f;
        std::memcpy(&v, p, sizeof(v));
        return v;
    }
    default:
        return 0.0f;
    }
}

float AudioMixer::sampleInterpolated(const AudioClip& clip, double cursor, uint16_t channel) {
    const size_t frames = frameCount(clip);
    if (frames == 0) return 0.0f;

    const double floored = std::floor(cursor);
    const auto index = static_cast<size_t>(floored < 0.0 ? 0.0 : floored);
    if (index >= frames) return 0.0f;

    const float a = sampleAt(clip, index, channel);
    // The last frame has nothing to interpolate toward. Holding it is right for
    // a one-shot about to end; for a loop the wrap is handled by the caller
    // resetting the cursor, so the discontinuity here is one frame at most.
    const float b = (index + 1 < frames) ? sampleAt(clip, index + 1, channel) : a;

    const auto t = static_cast<float>(cursor - floored);
    return a + (b - a) * t;
}

// A parameter that is NaN, replaced by a number. See the header: ONLY a NaN.
float numberOr(float value, float fallback) {
    return std::isnan(value) ? fallback : value;
}

double AudioMixer::stepFor(const AudioClip& clip, float pitch) const {
    const double rateRatio = static_cast<double>(clip.sampleRate) /
                             static_cast<double>(m_outputSampleRate);
    return rateRatio * static_cast<double>(std::clamp(numberOr(pitch, 1.0f), kMinPitch, kMaxPitch));
}

AudioMixer::Voice* AudioMixer::find(VoiceId id) {
    // Sorted by id, because ids only increase and Add appends. A voice the cap has taken from is fading out and is not
    // there for any caller: every public call reaches a voice through this.
    const auto it = std::lower_bound(m_voices.begin(), m_voices.end(), id,
                                     [](const Voice& voice, VoiceId wanted) { return voice.id < wanted; });
    return (it != m_voices.end() && it->id == id && !it->dying) ? &*it : nullptr;
}

const AudioMixer::Voice* AudioMixer::find(VoiceId id) const {
    const auto it = std::lower_bound(m_voices.begin(), m_voices.end(), id,
                                     [](const Voice& voice, VoiceId wanted) { return voice.id < wanted; });
    return (it != m_voices.end() && it->id == id && !it->dying) ? &*it : nullptr;
}

AudioMixer::VoiceId AudioMixer::Add(const AudioClip& clip, bool loop, float volume, float pitch) {
    AudioPlayParams params;
    params.loop = loop;
    params.volume = volume;
    params.pitch = pitch;
    return Add(clip, params);
}

AudioMixer::VoiceId AudioMixer::Add(const AudioClip& clip, const AudioPlayParams& params) {
    return Add(clip, params, nullptr);
}

AudioMixer::VoiceId AudioMixer::Add(const AudioClip& clip, const AudioPlayParams& params, AudioPlayStatus* status) {
    if (status) *status = AudioPlayStatus::Started;
    if (!clip.valid() || frameCount(clip) == 0) {
        if (status) *status = AudioPlayStatus::Refused;
        return kInvalidVoice;
    }

    Voice voice;
    voice.clip = &clip;
    voice.cursor = 0.0;
    voice.step = stepFor(clip, params.pitch);
    // A first value is a value, not a ramp: there is nothing yet to be continuous with.
    voice.volume.setNow(std::clamp(numberOr(params.volume, 0.0f), 0.0f, 1.0f));
    const float pan = std::clamp(numberOr(params.pan, 0.0f), -1.0f, 1.0f);
    voice.left.setNow(leftSideOf(pan));
    voice.right.setNow(rightSideOf(pan));
    // A group that is not one of the sixteen is the default's.
    voice.group = params.group < AudioGroups::kSlots ? params.group : AudioGroups::Sfx;
    voice.priority = params.priority;
    voice.loop = params.loop;
    voice.cap.setNow(1.0f);

    std::lock_guard<std::mutex> lock(m_mutex);

    // The ceiling: every voice that has not finished, the silent and the held ones too.
    if (liveCount() >= AudioVoiceLimits::kCeiling) {
        ++m_refusedCount;
        if (status) *status = AudioPlayStatus::Refused;
        return kInvalidVoice;
    }

    // The audible cap, for a voice that would be heard: one that is silent needs no slot.
    const float gain = targetGain(voice);
    if (gain > 0.0f && audibleCount() >= m_maxAudible) {
        Voice* victim = lowestRankedAudible();
        const bool takesThePlace = victim != nullptr &&
            (victim->priority < voice.priority || (victim->priority == voice.priority && targetGain(*victim) <= gain));
        if (takesThePlace) {
            if (victim->loop) {
                demote(*victim);
                ++m_virtualisedCount;
            } else {
                takeFrom(victim->id);   // the vector may move: `victim` is not read again
                ++m_stolenCount;
            }
        } else if (voice.loop) {
            voice.capHeld = true;
            voice.cap.setNow(0.0f);
            ++m_virtualisedCount;
            if (status) *status = AudioPlayStatus::Virtualised;
        } else {
            ++m_refusedCount;
            if (status) *status = AudioPlayStatus::Refused;
            return kInvalidVoice;
        }
    }

    voice.id = m_nextId++;
    m_voices.push_back(voice);
    m_peakVoices = std::max<uint32_t>(m_peakVoices, static_cast<uint32_t>(liveCount()));
    return voice.id;
}

float AudioMixer::targetGain(const Voice& voice) const {
    const float master = m_groups[AudioGroups::Master].to;
    const float group = voice.group == AudioGroups::Master ? 1.0f : m_groups[voice.group].to;
    return voice.volume.to * group * master;
}

bool AudioMixer::countsAsAudible(const Voice& voice) const {
    return !voice.finished && !voice.dying && !voice.capHeld && targetGain(voice) > 0.0f;
}

size_t AudioMixer::audibleCount() const {
    size_t count = 0;
    for (const Voice& voice : m_voices) count += countsAsAudible(voice) ? 1 : 0;
    return count;
}

size_t AudioMixer::liveCount() const {
    size_t count = 0;
    for (const Voice& voice : m_voices) count += (!voice.finished && !voice.dying) ? 1 : 0;
    return count;
}

AudioMixer::Voice* AudioMixer::lowestRankedAudible() {
    Voice* lowest = nullptr;
    float lowestGain = 0.0f;
    for (Voice& voice : m_voices) {
        if (!countsAsAudible(voice)) continue;
        const float gain = targetGain(voice);
        // The list is in id order, so on a tie the first (the oldest) is kept.
        if (!lowest || voice.priority < lowest->priority || (voice.priority == lowest->priority && gain < lowestGain)) {
            lowest = &voice;
            lowestGain = gain;
        }
    }
    return lowest;
}

void AudioMixer::demote(Voice& voice) {
    voice.capHeld = true;
    // A voice nobody has heard has nothing to fade from.
    if (voice.mixed) voice.cap.retarget(0.0f); else voice.cap.setNow(0.0f);
}

void AudioMixer::promote(Voice& voice) {
    voice.capHeld = false;
    if (voice.mixed) voice.cap.retarget(1.0f); else voice.cap.setNow(1.0f);
}

void AudioMixer::takeFrom(VoiceId id) {
    const auto it = std::lower_bound(m_voices.begin(), m_voices.end(), id,
                                     [](const Voice& voice, VoiceId wanted) { return voice.id < wanted; });
    if (it == m_voices.end() || it->id != id) return;
    m_stolenIds.push_back(id);
    if (it->mixed) {
        // It was heard, so it is not cut: it fades out under whatever took its place, and is gone after kRampFrames.
        it->dying = true;
        it->volume.retarget(0.0f);
    } else {
        m_voices.erase(it);
    }
}

void AudioMixer::sweepDying() {
    m_voices.erase(std::remove_if(m_voices.begin(), m_voices.end(),
                                  [](const Voice& voice) { return voice.dying && (voice.finished || voice.volume.settled()); }),
                   m_voices.end());
}

void AudioMixer::rebalance() {
    while (audibleCount() < m_maxAudible) {
        // The best-ranked held voice that would be heard: highest priority, then loudest, then oldest.
        Voice* best = nullptr;
        float bestGain = 0.0f;
        for (Voice& voice : m_voices) {
            if (voice.finished || voice.dying || !voice.capHeld) continue;
            const float gain = targetGain(voice);
            if (gain <= 0.0f) continue;   // it would take a slot it could not use
            if (!best || voice.priority > best->priority || (voice.priority == best->priority && gain > bestGain)) {
                best = &voice;
                bestGain = gain;
            }
        }
        if (!best) return;
        promote(*best);
    }
}

void AudioMixer::SetMaxVoices(uint32_t maxAudible) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_maxAudible = std::clamp<uint32_t>(maxAudible, 1u, AudioVoiceLimits::kMaxAudible);
    // A larger cap has room the held voices can have; a smaller one takes nothing back (it acts when a voice is added).
    rebalance();
}

uint32_t AudioMixer::MaxVoices() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_maxAudible;
}

AudioStats AudioMixer::Stats() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    AudioStats stats;
    for (const Voice& voice : m_voices) {
        if (voice.dying) {
            ++stats.fading;
            continue;
        }
        if (voice.finished) continue;
        ++stats.voices;
        if (voice.capHeld || targetGain(voice) <= 0.0f) ++stats.virtualVoices;
    }
    stats.peakVoices = m_peakVoices;
    stats.stolen = m_stolenCount;
    stats.refused = m_refusedCount;
    stats.virtualised = m_virtualisedCount;
    return stats;
}

std::vector<AudioMixer::VoiceId> AudioMixer::TakeStolen() {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<VoiceId> taken;
    taken.swap(m_stolenIds);
    return taken;
}

bool AudioMixer::IsReadingClip(const AudioClip& clip) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    // Not find(): a voice the cap took the place of is hidden from every call that takes an id, and it is exactly the
    // one this is asked about. A finished voice is not rendered, so its clip is not read.
    for (const Voice& voice : m_voices) {
        if (voice.clip == &clip && !voice.finished) return true;
    }
    return false;
}

size_t AudioMixer::DropFadingVoicesReading(const AudioClip& clip) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto fadingUnder = [&clip](const Voice& voice) { return voice.dying && voice.clip == &clip; };
    const auto removed = std::remove_if(m_voices.begin(), m_voices.end(), fadingUnder);
    const size_t count = static_cast<size_t>(m_voices.end() - removed);
    // A voice that is fading holds no slot of the cap (it gave it up when it was taken from), so nothing is rebalanced.
    m_voices.erase(removed, m_voices.end());
    return count;
}

void AudioMixer::Remove(VoiceId voice) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const Voice* found = find(voice);
    if (!found) return;
    m_voices.erase(m_voices.begin() + (found - m_voices.data()));
    // The slot it held is free for a voice the cap was holding.
    rebalance();
}

void AudioMixer::SetParameters(VoiceId voice, float volume, float pitch, float pan) {
    std::lock_guard<std::mutex> lock(m_mutex);
    Voice* v = find(voice);
    if (!v || !v->clip) return;

    const float targetVolume = std::clamp(numberOr(volume, 0.0f), 0.0f, 1.0f);
    const float targetPan = std::clamp(numberOr(pan, 0.0f), -1.0f, 1.0f);
    if (!v->mixed) {
        // Nothing has been heard of this voice yet, so there is no value to move from.
        v->volume.setNow(targetVolume);
        v->left.setNow(leftSideOf(targetPan));
        v->right.setNow(rightSideOf(targetPan));
    } else {
        v->volume.retarget(targetVolume);
        v->left.retarget(leftSideOf(targetPan));
        v->right.retarget(rightSideOf(targetPan));
    }
    // Only the rate changes; the cursor stays where it is, so a pitch change
    // mid-playback bends the sound rather than restarting it.
    v->step = stepFor(*v->clip, pitch);
    // A held voice whose gain just came back from zero may now have a slot to come back to, and one that went silent
    // has freed one.
    rebalance();
}

void AudioMixer::SetVoiceMode(VoiceId voice, bool loop, uint8_t group, uint8_t priority) {
    std::lock_guard<std::mutex> lock(m_mutex);
    Voice* v = find(voice);
    // A voice that has finished is not brought back by a flag, and one the cap took the place of is not there.
    if (!v || v->finished) return;
    v->loop = loop;
    v->priority = priority;
    if (group < AudioGroups::kSlots && group != v->group) {
        // A voice that has been heard crossfades; one that has not has nothing to be continuous with. A change inside a fade
        // starts from the group the first change was going to.
        if (v->mixed) {
            v->fromGroup = v->group;
            v->swap = Ramp{0.0f, 1.0f, 0u};
        }
        v->group = group;
    }
    // The ranking changed, and so may what the voice's group makes of its gain: a slot may have been freed or taken.
    rebalance();
}

bool AudioMixer::IsPlaying(VoiceId voice) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const Voice* v = find(voice);
    return v && !v->finished;
}

double AudioMixer::PositionOf(VoiceId voice) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const Voice* v = find(voice);
    return v ? v->cursor : -1.0;
}

size_t AudioMixer::VoiceCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    size_t count = 0;
    for (const Voice& voice : m_voices) count += voice.dying ? 0 : 1;
    return count;
}

void AudioMixer::SetGroupGain(uint8_t group, float gain) {
    if (group >= AudioGroups::kSlots || std::isnan(gain)) return;
    const float target = std::clamp(gain, 0.0f, 1.0f);

    std::lock_guard<std::mutex> lock(m_mutex);
    // Before the first frame has been rendered there is nothing to be continuous with, as for a voice.
    if (m_framesRendered == 0) m_groups[group].setNow(target);
    else m_groups[group].retarget(target);
    // A group taken to zero frees the slots of its voices, and one brought back may have held voices to return to.
    rebalance();
}

float AudioMixer::GroupGain(uint8_t group) const {
    if (group >= AudioGroups::kSlots) return 0.0f;
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_groups[group].to;
}

float AudioMixer::chainAt(uint8_t group, uint32_t p) const {
    const float master = m_groups[AudioGroups::Master].at(m_groups[AudioGroups::Master].pos + p);
    // Master is a group like the others, and a voice in it is scaled by it once.
    if (group == AudioGroups::Master) return master;
    return m_groups[group].at(m_groups[group].pos + p) * master;
}

void AudioMixer::mixVoice(Voice& voice, float* out, size_t frames) {
    const AudioClip& clip = *voice.clip;
    const size_t sourceFrames = frameCount(clip);
    const auto sourceEnd = static_cast<double>(sourceFrames);
    const size_t channels = m_outputChannels;

    // Whether this voice can be heard in this block. Nothing is ramping and the product of its gains is exactly
    // zero: it is not sampled, but the cursor still moves as far as it would have, frame by frame.
    const Ramp& master = m_groups[AudioGroups::Master];
    const Ramp& own = m_groups[voice.group];
    const bool groupsSettled = master.settled() && (voice.group == AudioGroups::Master || own.settled()) && voice.swap.settled();
    const bool voiceSettled = voice.volume.settled() && voice.left.settled() && voice.right.settled() && voice.cap.settled();
    const bool silent = groupsSettled && voiceSettled &&
                        (voice.cap.to == 0.0f || voice.volume.to == 0.0f || chainAt(voice.group, kRampFrames) == 0.0f);
    // With the groups settled the gain is one number for the whole block.
    const float groupGain = groupsSettled ? chainAt(voice.group, kRampFrames) : 1.0f;

    for (size_t frame = 0; frame < frames; ++frame) {
        if (voice.cursor >= sourceEnd) {
            // Only a loop gets here, or a loop that was turned off after it rendered its last frame (SetVoiceMode): a
            // one-shot is marked finished below, in the frame that carries it past the end.
            if (!voice.loop) {
                voice.finished = true;
                break;
            }
            // Wrap by the length rather than resetting to zero, so a loop does not lose the fractional remainder and
            // drift out of time over a long session.
            voice.cursor = std::fmod(voice.cursor, sourceEnd);
        }

        if (!silent) {
            const float volume = voice.volume.now();
            const float left = voice.left.now();
            const float right = voice.right.now();
            // Times the cap's own ramp, which is exactly 1.0f for a voice the cap has never touched.
            float chain = groupGain;
            if (!groupsSettled) {
                const auto p = static_cast<uint32_t>(std::min<size_t>(frame, kRampFrames));
                chain = chainAt(voice.group, p);
                // Crossfading out of another group: from its gain to this one's, by the voice's own ramp.
                if (!voice.swap.settled()) {
                    const float from = chainAt(voice.fromGroup, p);
                    chain = from + (chain - from) * voice.swap.now();
                }
            }
            const float gain = chain * voice.cap.now();

            for (uint16_t channel = 0; channel < channels; ++channel) {
                const float sample = sampleInterpolated(clip, voice.cursor, channel);
                const float sided = (channels >= 2)
                                  ? sample * (channel == 0 ? left : right)
                                  : sample;
                out[frame * channels + channel] += (sided * volume) * gain;
            }
            voice.volume.advance(1);
            voice.left.advance(1);
            voice.right.advance(1);
            voice.cap.advance(1);
            voice.swap.advance(1);
        }

        voice.cursor += voice.step;
        if (!voice.loop && voice.cursor >= sourceEnd) {
            // The block that renders the last frame is the one that ends the voice.
            voice.finished = true;
            break;
        }
    }
    voice.mixed = true;
}

void AudioMixer::Mix(float* out, size_t frames) {
    if (!out || frames == 0) return;

    const size_t samples = frames * m_outputChannels;
    std::fill(out, out + samples, 0.0f);

    std::lock_guard<std::mutex> lock(m_mutex);

    // In id order, so the float sum does not depend on the order voices came and went in.
    for (Voice& voice : m_voices) {
        if (voice.finished) continue;
        mixVoice(voice, out, frames);
    }

    // A block is where the cap's bookkeeping lands: a voice taken from has faded out, a one-shot has ended and left a slot.
    sweepDying();
    rebalance();

    // The groups' ramps move by the frames this call rendered, once, whatever the voices did.
    for (Ramp& group : m_groups) group.advance(frames);
    m_framesRendered += frames;

    if (m_voices.empty()) return;

    // Clamp after summing, not per voice: two half-volume sounds must be able
    // to add up to full scale.
    //
    // A NaN is made silence first. std::clamp compares, and both of its comparisons
    // are false for NaN, so it hands NaN straight back - and a float WAV can hold
    // one. MixInt16 then took lround() of it, a domain error, and one bad sample
    // poisons everything summed with it.
    for (size_t i = 0; i < samples; ++i) {
        const float sample = out[i];
        out[i] = (sample != sample) ? 0.0f : std::clamp(sample, -1.0f, 1.0f);
    }
}

void AudioMixer::MixInt16(int16_t* out, size_t frames) {
    if (!out || frames == 0) return;

    const size_t samples = frames * m_outputChannels;
    if (m_scratch.size() < samples) m_scratch.resize(samples);
    Mix(m_scratch.data(), frames);

    for (size_t i = 0; i < samples; ++i) {
        // 32767 rather than 32768: +1.0 must not wrap to the most negative
        // sample, which is the loudest possible click.
        const float scaled = std::clamp(m_scratch[i], -1.0f, 1.0f) * 32767.0f;
        out[i] = static_cast<int16_t>(std::lround(scaled));
    }
}

} // namespace Supersonic
