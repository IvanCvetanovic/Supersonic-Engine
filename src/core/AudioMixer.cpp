#include "core/AudioMixer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>

namespace Supersonic {

namespace {

constexpr double kTwoPi = 6.283185307179586476925286766559;

// A filter state below this (about -400 dB) is nothing: a tail that only decays would otherwise sit in the subnormal numbers (HK18).
constexpr float kInaudibleState = 1e-20f;

size_t frameCount(const AudioClip& clip) {
    const uint32_t bytesPerFrame = clip.channels * (clip.bitsPerSample / 8u);
    if (bytesPerFrame == 0) return 0;
    return clip.pcm.size() / bytesPerFrame;
}

// The clock the mix time is read from, in nanoseconds (S34). Monotonic: only differences of it are ever used.
uint64_t steadyNanos() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

// Constant-power pan, matching the XAudio2 output matrix. Centre gives both sides 1/sqrt(2), so panning does not
// change perceived loudness.
float leftSideOf(float pan) { return std::sqrt(0.5f * (1.0f - pan)); }
float rightSideOf(float pan) { return std::sqrt(0.5f * (1.0f + pan)); }

// A time in seconds as a count of OUTPUT frames: round(seconds * rate). A NaN, a negative and a zero are no frames. A
// year of audio is the most it will hold, which keeps the arithmetic below it far from overflow.
uint64_t outputFramesOf(double seconds, uint32_t rate) {
    if (!(seconds > 0.0)) return 0;
    const double frames = std::round(seconds * static_cast<double>(rate));
    return frames > 1.5e12 ? static_cast<uint64_t>(1.5e12) : static_cast<uint64_t>(frames);
}

// The same for a group's ramp (a uint32 of frames, about six hours at 48 kHz at most).
uint32_t rampFramesOf(double seconds, uint32_t rate) {
    return static_cast<uint32_t>(std::min<uint64_t>(outputFramesOf(seconds, rate), uint64_t{1} << 30));
}

} // namespace

float AudioMixer::Fade::valueAt(uint64_t p) const {
    if (p >= length) return to;
    const double t = static_cast<double>(p) / static_cast<double>(length);
    if (shape == FadeShape::EqualPower) {
        // The square root keeps the POWER of a crossfade's two halves constant: up is from + (to - from) * sqrt(t), and down
        // is its mirror, so that the pair sums to one in power.
        if (to >= from) return static_cast<float>(static_cast<double>(from) + (static_cast<double>(to) - from) * std::sqrt(t));
        return static_cast<float>(static_cast<double>(to) + (static_cast<double>(from) - to) * std::sqrt(1.0 - t));
    }
    return static_cast<float>(static_cast<double>(from) + (static_cast<double>(to) - from) * t);
}

AudioMixer::AudioMixer(uint32_t outputSampleRate, uint16_t outputChannels)
    : m_outputSampleRate(outputSampleRate ? outputSampleRate : 48000u),
      m_outputChannels(outputChannels ? outputChannels : uint16_t{2}),
      m_clock(&steadyNanos) {
    for (Ramp& group : m_groups) group.setNow(1.0f);
    for (Ramp& pause : m_groupPause) pause.setNow(1.0f);
    for (Ramp& duck : m_groupDuck) duck.setNow(1.0f);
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

    return sampleOfFrame(clip.pcm.data() + (frame * clip.channels) * bytesPerSample, clip.bitsPerSample, clip.channels, channel);
}

float AudioMixer::sampleOfFrame(const uint8_t* frame, uint16_t bitsPerSample, uint16_t channels, uint16_t channel) {
    const uint8_t* p = frame + static_cast<size_t>(channel < channels ? channel : 0) * (bitsPerSample / 8u);

    switch (bitsPerSample) {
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

float AudioMixer::lowPassCoefficient(float hz) const {
    const auto rate = static_cast<double>(m_outputSampleRate);
    const auto cutoff = static_cast<double>(hz);
    // "Off" is 0 and below (and a NaN, which every comparison refuses), and anything at or past the top of the band.
    if (!(cutoff > 0.0) || cutoff >= AudioLowPass::kMaxFraction * rate) return 1.0f;
    return static_cast<float>(1.0 - std::exp(-kTwoPi * std::max(cutoff, static_cast<double>(AudioLowPass::kMinHz)) / rate));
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
    // The loop the clip's own file carried (a WAV's smpl chunk, an Ogg's LOOPSTART), if it fits the clip.
    const bool looped = clip.hasLoopPoints();
    return addVoice(clip, frameCount(clip), looped ? clip.loopStartFrame : 0, looped ? clip.loopEndFrame : 0, nullptr, params, status);
}

AudioMixer::VoiceId AudioMixer::AddStream(std::shared_ptr<AudioStreamSource> stream, const AudioPlayParams& params, AudioPlayStatus* status) {
    if (status) *status = AudioPlayStatus::Started;
    if (!stream || stream->Length() == 0 || stream->Header().sampleRate == 0 || stream->Header().channels == 0) {
        if (status) *status = AudioPlayStatus::Refused;
        return kInvalidVoice;
    }
    const AudioStreamSource& track = *stream;
    const bool looped = track.LoopEnd() > track.LoopStart() && track.LoopEnd() <= track.Length();
    return addVoice(track.Header(), static_cast<size_t>(track.Length()), looped ? track.LoopStart() : 0, looped ? track.LoopEnd() : 0,
                    std::move(stream), params, status);
}

void AudioMixer::SetInlineStreamFill(bool on) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_inlineStreamFill = on;
}

size_t AudioMixer::lengthOf(const Voice& voice) {
    return voice.stream ? static_cast<size_t>(voice.stream->Length()) : frameCount(*voice.clip);
}

uint64_t AudioMixer::streamPosition(const Voice& voice) {
    const int64_t position = static_cast<int64_t>(std::floor(voice.cursor)) + voice.streamOffset;
    return position > 0 ? static_cast<uint64_t>(position) : 0u;
}

void AudioMixer::restartStream(Voice& voice) {
    const auto from = static_cast<int64_t>(std::max(std::floor(voice.cursor), 0.0));
    voice.streamOffset = -from;
    voice.stream->Restart(static_cast<uint64_t>(from), voice.loop, static_cast<uint64_t>(voice.loopStart), static_cast<uint64_t>(voice.loopEnd));
}

AudioMixer::VoiceId AudioMixer::addVoice(const AudioClip& clip, size_t frames, uint64_t loopStart, uint64_t loopEnd,
                                         std::shared_ptr<AudioStreamSource> stream, const AudioPlayParams& params, AudioPlayStatus* status) {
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
    voice.pause.setNow(1.0f);
    // A first cutoff, like a first volume, is not a ramp.
    voice.lowPass.setNow(lowPassCoefficient(params.lowPassHz));
    // The transport's first state: a start the caller scheduled, a place in the clip to start from, the whole clip as the loop
    // and a fade-in that begins when the voice is first heard (after the delay).
    const auto sourceFrames = static_cast<double>(frames);
    voice.delayLeft = outputFramesOf(static_cast<double>(numberOr(params.startDelaySeconds, 0.0f)), m_outputSampleRate);
    const double offsetSeconds = static_cast<double>(numberOr(params.startOffsetSeconds, 0.0f));
    voice.cursor = offsetSeconds > 0.0 ? std::min(offsetSeconds * static_cast<double>(clip.sampleRate), sourceFrames) : 0.0;
    voice.loopStart = 0.0;
    voice.loopEnd = sourceFrames;
    // The file's own loop is what this voice wraps inside when it loops, and a one-shot plays past it. SetLoopPointsSeconds replaces it.
    if (loopEnd > loopStart) {
        voice.loopStart = static_cast<double>(loopStart);
        voice.loopEnd = static_cast<double>(loopEnd);
    }
    const uint64_t fadeIn = outputFramesOf(static_cast<double>(numberOr(params.fadeInSeconds, 0.0f)), m_outputSampleRate);
    if (fadeIn > 0 && voice.volume.to > 0.0f) {
        voice.fade.active = true;
        voice.fade.from = 0.0f;
        voice.fade.to = voice.volume.to;
        voice.fade.length = fadeIn;
    }
    // A stream is told where it starts and prepares its first chunks now, before the voice exists for the audio thread.
    if (stream) {
        voice.stream = std::move(stream);
        restartStream(voice);
        voice.stream->Fill(voice.stream->PrimeChunks());
    }

    std::lock_guard<std::mutex> lock(m_mutex);

    // A one-shot that starts at the end of its clip has nothing to play: it is over before it begins, and takes no slot of the cap.
    if (!voice.loop && voice.cursor >= sourceFrames) {
        voice.id = m_nextId++;
        m_voices.push_back(voice);
        finishVoice(m_voices.back());
        return voice.id;
    }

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
    m_voices.push_back(std::move(voice));
    m_peakVoices = std::max<uint32_t>(m_peakVoices.load(), static_cast<uint32_t>(liveCount()));
    return voice.id;
}

float AudioMixer::targetGain(const Voice& voice) const {
    const float master = m_groups[AudioGroups::Master].to;
    const float group = voice.group == AudioGroups::Master ? 1.0f : m_groups[voice.group].to;
    // A fade is heading to its own target, whatever the volume ramp last said.
    return (voice.fade.active ? voice.fade.to : voice.volume.to) * group * master;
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
        // It fades out from where it was heard, whether a ramp or a fade was moving it. A pause no longer HOLDS it (mixVoice lets a dying
        // voice run), and its pause gain is left as it is: a voice that was paused fades out in silence, as it had been heard.
        if (it->fade.active) {
            it->volume.setNow(currentVolume(*it));
            it->fade.active = false;
            it->fade.stopAtEnd = false;
        }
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
    return statsLocked();
}

uint32_t AudioMixer::PeakVoices() const {
    return m_peakVoices.load(std::memory_order_relaxed);
}

AudioStats AudioMixer::statsLocked() const {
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
    stats.peakVoices = m_peakVoices.load();
    stats.stolen = m_stolenCount;
    stats.refused = m_refusedCount;
    stats.virtualised = m_virtualisedCount;
    stats.eventsDropped = m_eventsDropped;
    stats.streamUnderruns = m_streamUnderruns;
    stats.clippedSamples = m_clippedSamples;
    stats.nanSamples = m_nanSamples;
    stats.peakBeforeClamp = m_peakBeforeClamp;
    stats.limitedFrames = m_limitedFrames;
    stats.maxReductionDb = m_limiterMinGain < 1.0f ? -20.0f * std::log10(m_limiterMinGain) : 0.0f;
    return stats;
}

std::vector<AudioMixer::VoiceId> AudioMixer::TakeStolen() {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<VoiceId> taken;
    taken.swap(m_stolenIds);
    return taken;
}

size_t AudioMixer::DropFinishedVoicesReading(const AudioClip& clip) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto finishedUnder = [&clip](const Voice& voice) { return voice.finished && voice.clip == &clip; };
    const auto removed = std::remove_if(m_voices.begin(), m_voices.end(), finishedUnder);
    const size_t count = static_cast<size_t>(m_voices.end() - removed);
    m_voices.erase(removed, m_voices.end());
    return count;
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
    // A fade that is heading to this very volume is what the caller asked for: it is left alone. Another volume ends it, and the
    // ramp that follows starts from the volume the fade had reached.
    const bool fadeStays = v->fade.active && targetVolume == v->fade.to;
    if (v->fade.active && !fadeStays) {
        v->volume.setNow(currentVolume(*v));
        v->fade.active = false;
        v->fade.stopAtEnd = false;
    }
    if (!v->mixed) {
        // Nothing has been heard of this voice yet, so there is no value to move from.
        if (!fadeStays) v->volume.setNow(targetVolume);
        v->left.setNow(leftSideOf(targetPan));
        v->right.setNow(rightSideOf(targetPan));
    } else {
        if (!fadeStays) v->volume.retarget(targetVolume);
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

void AudioMixer::SetVoiceLowPass(VoiceId voice, float hz) {
    if (std::isnan(hz)) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    Voice* v = find(voice);
    if (!v || !v->clip) return;
    const float a = lowPassCoefficient(hz);
    // Nothing has been heard of a voice that was never mixed, so there is no value to move from.
    if (v->mixed) v->lowPass.retarget(a); else v->lowPass.setNow(a);
}

void AudioMixer::SetVoiceMode(VoiceId voice, bool loop, uint8_t group, uint8_t priority) {
    std::lock_guard<std::mutex> lock(m_mutex);
    Voice* v = find(voice);
    // A voice that has finished is not brought back by a flag, and one the cap took the place of is not there.
    if (!v || v->finished) return;
    const bool loopChanged = v->loop != loop;
    v->loop = loop;
    v->priority = priority;
    if (v->stream && loopChanged) restartStream(*v);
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

bool AudioMixer::IsWaiting(VoiceId voice) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const Voice* v = find(voice);
    return v && !v->finished && v->delayLeft > 0;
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

// ---- TRANSPORT (S11) ----
void AudioMixer::pushEvent(const Voice& voice, AudioEventKind kind) {
    // A voice the cap took from is fading out behind its owner's back, and says nothing.
    if (voice.dying) return;
    if (m_events.size() >= AudioVoiceLimits::kEventQueue) {
        m_events.pop_front();
        ++m_eventsDropped;
    }
    AudioEvent event;
    event.voice = voice.id;
    event.kind = kind;
    m_events.push_back(event);
}

void AudioMixer::finishVoice(Voice& voice) {
    if (voice.finished) return;
    voice.finished = true;
    pushEvent(voice, AudioEventKind::Finished);
}

float AudioMixer::currentVolume(const Voice& voice) const {
    return voice.fade.active ? voice.fade.valueAt(voice.fade.pos) : voice.volume.now();
}

size_t AudioMixer::TakeEvents(std::vector<AudioEvent>& out) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const size_t count = m_events.size();
    out.insert(out.end(), m_events.begin(), m_events.end());
    m_events.clear();
    return count;
}

void AudioMixer::Pause(VoiceId voice) {
    std::lock_guard<std::mutex> lock(m_mutex);
    Voice* v = find(voice);
    // Already paused, or on its way: a call that repeats itself every frame must not restart the ramp, which would never land.
    if (!v || v->finished || v->pause.to == 0.0f) return;
    // A voice nobody has heard has nothing to ramp down from: it is paused at once.
    if (v->mixed) v->pause.retarget(0.0f); else v->pause.setNow(0.0f);
}

void AudioMixer::Resume(VoiceId voice) {
    std::lock_guard<std::mutex> lock(m_mutex);
    Voice* v = find(voice);
    if (!v || v->finished || v->pause.to == 1.0f) return;
    if (v->mixed) v->pause.retarget(1.0f); else v->pause.setNow(1.0f);
}

bool AudioMixer::IsPaused(VoiceId voice) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const Voice* v = find(voice);
    return v && !v->finished && v->pause.to == 0.0f;
}

bool AudioMixer::SeekSeconds(VoiceId voice, double seconds) {
    std::lock_guard<std::mutex> lock(m_mutex);
    Voice* v = find(voice);
    if (!v || v->finished || std::isnan(seconds)) return false;
    const auto end = static_cast<double>(lengthOf(*v));
    double target = seconds * static_cast<double>(v->clip->sampleRate);
    if (!(target > 0.0)) target = 0.0;
    if (target >= end) {
        if (!v->loop) {
            // A one-shot sought to its end is over.
            v->cursor = end;
            finishVoice(*v);
            rebalance();
            return true;
        }
        // A loop sought past the end of its clip is at the end of its loop, and wraps at its next frame.
        target = v->loopEnd;
    }
    v->cursor = target;
    if (v->stream) restartStream(*v);
    return true;
}

void AudioMixer::SetLoop(VoiceId voice, bool loop) {
    std::lock_guard<std::mutex> lock(m_mutex);
    Voice* v = find(voice);
    // A voice that has finished is not brought back by a flag.
    if (!v || v->finished) return;
    const bool changed = v->loop != loop;
    v->loop = loop;
    if (v->stream && changed) restartStream(*v);
    // The ranking depends on what a voice is: a loop is demoted where a one-shot is taken from.
    rebalance();
}

void AudioMixer::SetLoopPointsSeconds(VoiceId voice, double startSeconds, double endSeconds) {
    if (std::isnan(startSeconds) || std::isnan(endSeconds)) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    Voice* v = find(voice);
    if (!v || !v->clip) return;
    const auto sourceEnd = static_cast<double>(lengthOf(*v));
    const double rate = static_cast<double>(v->clip->sampleRate);
    double start = std::max(startSeconds * rate, 0.0);
    // No end (zero or less) and an end past the clip's are the clip's end.
    double end = endSeconds * rate;
    if (!(end > 0.0) || end >= sourceEnd) end = sourceEnd;
    // A stream loops on whole frames: it is decoded frame by frame, in play order.
    if (v->stream) {
        start = std::floor(start + 0.5);
        end = std::floor(end + 0.5);
    }
    // A loop that has no length (its start at or past its end) is the whole clip.
    if (end <= start) {
        start = 0.0;
        end = sourceEnd;
    }
    const bool changed = v->loopStart != start || v->loopEnd != end;
    v->loopStart = start;
    v->loopEnd = end;
    if (v->stream && v->loop && changed) restartStream(*v);
}

void AudioMixer::FadeTo(VoiceId voice, float volume, float seconds, FadeShape shape) {
    std::lock_guard<std::mutex> lock(m_mutex);
    Voice* v = find(voice);
    if (!v || v->finished) return;
    const float target = std::clamp(numberOr(volume, 0.0f), 0.0f, 1.0f);
    const uint64_t frames = outputFramesOf(static_cast<double>(seconds), m_outputSampleRate);
    // A fade that is already heading there, by the same shape, is left running: a call a script repeats every frame would
    // otherwise restart it every frame and it would never arrive.
    if (frames > 0 && v->fade.active && !v->fade.stopAtEnd && v->fade.to == target && v->fade.shape == shape) return;
    if (frames == 0) {
        // A fade with no time is a step, and says it is done.
        v->fade.active = false;
        v->fade.stopAtEnd = false;
        v->volume.setNow(target);
        pushEvent(*v, AudioEventKind::FadeDone);
        rebalance();
        return;
    }
    Fade fade;
    fade.active = true;
    fade.shape = shape;
    fade.from = currentVolume(*v);
    fade.to = target;
    fade.length = frames;
    v->fade = fade;   // the last call wins: a fade that was stopping the voice is not stopping it any more
    rebalance();
}

void AudioMixer::StopWithFade(VoiceId voice, float seconds) {
    std::lock_guard<std::mutex> lock(m_mutex);
    Voice* v = find(voice);
    if (!v || v->finished) return;
    const uint64_t frames = outputFramesOf(static_cast<double>(seconds), m_outputSampleRate);
    if (frames > 0 && v->fade.active && v->fade.stopAtEnd) return;   // already stopping: the first time stands
    if (frames == 0) {
        v->fade.active = false;
        v->fade.stopAtEnd = false;
        pushEvent(*v, AudioEventKind::FadeDone);
        finishVoice(*v);
        rebalance();
        return;
    }
    Fade fade;
    fade.active = true;
    fade.stopAtEnd = true;
    fade.from = currentVolume(*v);
    fade.to = 0.0f;
    fade.length = frames;
    v->fade = fade;
    rebalance();
}

double AudioMixer::PositionSecondsOf(VoiceId voice) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const Voice* v = find(voice);
    if (!v || !v->clip || v->clip->sampleRate == 0) return -1.0;
    // A finished voice, and a loop between its last frame and its wrap, are at the end of the clip and no further.
    const double cursor = std::min(v->cursor, static_cast<double>(lengthOf(*v)));
    return cursor / static_cast<double>(v->clip->sampleRate);
}

double AudioMixer::DurationSecondsOf(VoiceId voice) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const Voice* v = find(voice);
    if (!v || !v->clip || v->clip->sampleRate == 0) return -1.0;
    return static_cast<double>(lengthOf(*v)) / static_cast<double>(v->clip->sampleRate);
}

void AudioMixer::SetGroupPaused(uint8_t group, bool paused, float fadeSeconds) {
    if (group >= AudioGroups::kSlots) return;
    // A NaN is the default fade: a pause must not click, and a caller that computed a NaN did not ask for a click.
    const double seconds = std::isnan(fadeSeconds) ? 0.02 : static_cast<double>(fadeSeconds);
    std::lock_guard<std::mutex> lock(m_mutex);
    const float target = paused ? 0.0f : 1.0f;
    if (m_groupPause[group].to == target) return;   // see Pause: a repeated call is not a restart
    // Before the first frame has been rendered there is nothing to be continuous with.
    if (m_framesRendered == 0) m_groupPause[group].setNow(target);
    else m_groupPause[group].retarget(target, rampFramesOf(seconds, m_outputSampleRate));
}

bool AudioMixer::IsGroupPaused(uint8_t group) const {
    if (group >= AudioGroups::kSlots) return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_groupPause[group].to == 0.0f;
}

void AudioMixer::SetGroupGain(uint8_t group, float gain, float seconds) {
    if (group >= AudioGroups::kSlots || std::isnan(gain)) return;
    const float target = std::clamp(gain, 0.0f, 1.0f);
    // No time (zero, negative or NaN) is the usual ramp: a gain does not step.
    const uint32_t frames = std::max<uint32_t>(rampFramesOf(static_cast<double>(seconds), m_outputSampleRate), 1u);
    const uint32_t length = std::isnan(seconds) || seconds <= 0.0f ? kRampFrames : frames;

    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_framesRendered == 0) m_groups[group].setNow(target);
    else m_groups[group].retarget(target, length);
    rebalance();
}

float AudioMixer::chainAt(uint8_t group, uint32_t p) const {
    // A group's gain times its duck. With no rule the duck is exactly 1.0f, and x * 1.0f is x for every float.
    const auto gainOf = [this, p](uint8_t slot) {
        return m_groups[slot].at(m_groups[slot].pos + p) * m_groupDuck[slot].at(m_groupDuck[slot].pos + p);
    };
    const float master = gainOf(AudioGroups::Master);
    // Master is a group like the others, and a voice in it is scaled by it once.
    if (group == AudioGroups::Master) return master;
    return gainOf(group) * master;
}

float AudioMixer::pauseChainAt(uint8_t group, uint32_t p) const {
    const Ramp& master = m_groupPause[AudioGroups::Master];
    const float masterGain = master.at(master.pos + p);
    if (group == AudioGroups::Master) return masterGain;
    const Ramp& own = m_groupPause[group];
    return own.at(own.pos + p) * masterGain;
}

bool AudioMixer::groupFrozenAt(uint8_t group, uint32_t p) const {
    const Ramp& master = m_groupPause[AudioGroups::Master];
    if (master.to == 0.0f && master.pos + p >= master.length) return true;
    if (group == AudioGroups::Master) return false;
    const Ramp& own = m_groupPause[group];
    return own.to == 0.0f && own.pos + p >= own.length;
}

AudioStreamSource::At AudioMixer::awaitFrame(AudioStreamSource& stream, uint64_t keep, uint64_t position, const uint8_t*& frame) {
    AudioStreamSource::At at = stream.Frame(position, frame);
    while (at == AudioStreamSource::At::NotYet && m_inlineStreamFill) {
        stream.Release(keep);
        if (stream.Fill(1) == 0) break;
        at = stream.Frame(position, frame);
    }
    return at;
}

bool AudioMixer::streamFrames(Voice& voice, const uint8_t*& here, const uint8_t*& next) {
    AudioStreamSource& stream = *voice.stream;
    const uint64_t position = streamPosition(voice);
    const AudioStreamSource::At at = awaitFrame(stream, position, position, here);
    if (at == AudioStreamSource::At::PastEnd) {   // the track stopped decoding before its length: it is over
        finishVoice(voice);
        return false;
    }
    if (at == AudioStreamSource::At::Have) {
        const AudioStreamSource::At after = awaitFrame(stream, position, position + 1, next);
        if (after == AudioStreamSource::At::Have) return true;
        // Nothing after it: the last frame is held, as a clip's is. At a whole frame the next one carries no weight either way.
        if (after == AudioStreamSource::At::PastEnd || voice.cursor == std::floor(voice.cursor)) {
            next = here;
            return true;
        }
    }
    if (!stream.Priming()) ++m_streamUnderruns;
    return false;
}

void AudioMixer::mixVoice(Voice& voice, float* out, size_t frames) {
    const AudioClip& clip = *voice.clip;
    AudioStreamSource* const stream = voice.stream.get();
    const size_t sourceFrames = lengthOf(voice);
    const auto sourceEnd = static_cast<double>(sourceFrames);
    const size_t channels = m_outputChannels;

    // Whether this voice can be heard in this block. Nothing is ramping and the product of its gains is exactly
    // zero: it is not sampled, but the cursor still moves as far as it would have, frame by frame.
    const Ramp& master = m_groups[AudioGroups::Master];
    const Ramp& own = m_groups[voice.group];
    const Ramp& pauseMaster = m_groupPause[AudioGroups::Master];
    const Ramp& pauseOwn = m_groupPause[voice.group];
    // Playing, and settled so: no pause is moving and none is holding. (One that holds freezes the voice at its first frame, except
    // for a voice the cap took from, which fades out silently under it: that one takes the slow path and finds its pause gain zero.)
    const auto playing = [](const Ramp& ramp) { return ramp.settled() && ramp.to == 1.0f; };
    const bool pausesOpen = playing(voice.pause) && playing(pauseMaster) && (voice.group == AudioGroups::Master || playing(pauseOwn));
    const bool ducksSettled = m_groupDuck[AudioGroups::Master].settled() && (voice.group == AudioGroups::Master || m_groupDuck[voice.group].settled());
    const bool groupsSettled = master.settled() && (voice.group == AudioGroups::Master || own.settled()) && voice.swap.settled() && pausesOpen && ducksSettled;
    const bool voiceSettled = voice.volume.settled() && voice.left.settled() && voice.right.settled() && voice.cap.settled();
    const bool silent = groupsSettled && voiceSettled && !voice.fade.active &&
                        (voice.cap.to == 0.0f || voice.volume.to == 0.0f || chainAt(voice.group, kRampFrames) == 0.0f);
    // With the groups settled the gain is one number for the whole block.
    const float groupGain = groupsSettled ? chainAt(voice.group, kRampFrames) : 1.0f;
    // Whether a frame of this voice was processed at all: a voice that was frozen or still waiting for its start has not been heard.
    bool progressed = false;
    // Whether this voice is muffled in this block at all (HK18): one that never was runs nothing of the filter.
    const bool muffled = !(voice.lowPass.settled() && voice.lowPass.to == 1.0f);

    for (size_t frame = 0; frame < frames; ++frame) {
        // The frame's place in the block, for the groups' ramps, which are indexed by the block's start and not by the voice.
        const auto p = static_cast<uint32_t>(std::min<size_t>(frame, 0x7fffffffu));

        // A paused voice whose ramp has reached zero, or one in a paused group, does not move at all: not its cursor, not its
        // delay, not its fade, and a loop does not wrap. (A voice the cap took from is fading out and is not held by a pause.)
        if (!voice.dying && ((voice.pause.to == 0.0f && voice.pause.settled()) || groupFrozenAt(voice.group, p))) break;

        if (voice.delayLeft > 0) {
            --voice.delayLeft;
            continue;
        }
        // Where this voice ends: its loop's end, or the clip's. With the loop at its default they are the same number.
        if (voice.cursor >= (voice.loop ? voice.loopEnd : sourceEnd)) {
            // Only a loop gets here, or a loop that was turned off after it rendered its last frame: a
            // one-shot is marked finished below, in the frame that carries it past the end.
            if (!voice.loop) {
                finishVoice(voice);
                break;
            }
            // Wrap by the length rather than resetting to the start, so a loop does not lose the fractional remainder and
            // drift out of time over a long session.
            const double before = voice.cursor;
            voice.cursor = voice.loopStart + std::fmod(voice.cursor - voice.loopStart, voice.loopEnd - voice.loopStart);
            // The stream's play order runs on through a wrap: the place in it does not move.
            if (stream) voice.streamOffset += static_cast<int64_t>(std::floor(before)) - static_cast<int64_t>(std::floor(voice.cursor));
            pushEvent(voice, AudioEventKind::Looped);
        }

        const uint8_t* here = nullptr;
        const uint8_t* next = nullptr;
        if (stream && !silent && !streamFrames(voice, here, next)) break;   // nothing to hear: nothing of the voice moves
        progressed = true;

        if (!silent) {
            const float volume = voice.fade.active ? voice.fade.valueAt(voice.fade.pos) : voice.volume.now();
            const float left = voice.left.now();
            const float right = voice.right.now();
            // Times the cap's own ramp, which is exactly 1.0f for a voice the cap has never touched.
            float chain = groupGain;
            float pauseGain = 1.0f;
            if (!groupsSettled) {
                chain = chainAt(voice.group, p);
                // Crossfading out of another group: from its gain to this one's, by the voice's own ramp.
                if (!voice.swap.settled()) {
                    const float from = chainAt(voice.fromGroup, p);
                    chain = from + (chain - from) * voice.swap.now();
                }
                if (!pausesOpen) pauseGain = voice.pause.now() * pauseChainAt(voice.group, p);
            }
            const float gain = (chain * voice.cap.now()) * pauseGain;
            // The filter runs while the voice is heard. At a gain of exactly zero it is left alone and primed again afterwards, so that
            // how a block is cut (which decides whether the voice is skipped as silent) never decides what the state holds.
            const bool filtering = muffled && volume * gain != 0.0f && !(voice.lowPass.settled() && voice.lowPass.to == 1.0f);
            const float a = filtering ? voice.lowPass.now() : 1.0f;

            for (uint16_t channel = 0; channel < channels; ++channel) {
                float sample = 0.0f;
                if (stream) {
                    const float atHere = sampleOfFrame(here, clip.bitsPerSample, clip.channels, channel);
                    const float atNext = sampleOfFrame(next, clip.bitsPerSample, clip.channels, channel);
                    sample = atHere + (atNext - atHere) * static_cast<float>(voice.cursor - std::floor(voice.cursor));
                } else {
                    sample = sampleInterpolated(clip, voice.cursor, channel);
                }
                if (filtering && channel < kFilterChannels) {
                    float& state = voice.lowState[channel];
                    if (!voice.lowPrimed) state = sample;
                    state += a * (sample - state);
                    // A state that is not a number (a float clip can hold a NaN or an infinity) would stay one for good and be added into
                    // every other voice's sum, so it is forgotten like a tail too quiet to hear.
                    if (!std::isfinite(state) || std::fabs(state) < kInaudibleState) state = 0.0f;
                    sample = state;
                }
                const float sided = (channels >= 2)
                                  ? sample * (channel == 0 ? left : right)
                                  : sample;
                out[frame * channels + channel] += (sided * volume) * gain;
            }
            voice.lowPrimed = filtering;
            voice.volume.advance(1);
            voice.left.advance(1);
            voice.right.advance(1);
            voice.cap.advance(1);
            voice.swap.advance(1);
            voice.pause.advance(1);
        } else {
            voice.lowPrimed = false;
        }
        // The cutoff's ramp moves with the frames whether the voice is heard or not, as the cursor does: one set while it was silent
        // has landed by the time it is heard.
        if (muffled) voice.lowPass.advance(1);

        voice.cursor += voice.step;

        if (voice.fade.active) {
            // The frame just rendered was the fade's frame `pos`; the fade is over when it has rendered `length` of them.
            if (++voice.fade.pos >= voice.fade.length) {
                voice.volume.setNow(voice.fade.to);
                const bool stops = voice.fade.stopAtEnd;
                voice.fade.active = false;
                voice.fade.stopAtEnd = false;
                pushEvent(voice, AudioEventKind::FadeDone);
                if (stops) {
                    finishVoice(voice);
                    break;
                }
            }
        }

        if (!voice.loop && voice.cursor >= sourceEnd) {
            // The block that renders the last frame is the one that ends the voice.
            finishVoice(voice);
            break;
        }
    }
    if (progressed) voice.mixed = true;
    // What lies behind the cursor is done with: its places are the producer's again.
    if (stream) stream->Release(streamPosition(voice));
}

// ---- DUCKING (HK17) ----

bool AudioMixer::SetDuck(uint32_t slot, const AudioDuckRule& rule) {
    if (slot >= AudioDuckLimits::kRules || rule.sidechain >= AudioGroups::kSlots || rule.target >= AudioGroups::kSlots ||
        std::isnan(rule.gain)) {
        return false;
    }
    // A negative or NaN time is none: the comparison is false for both.
    const auto time = [](float seconds) { return seconds > 0.0f ? seconds : 0.0f; };
    AudioDuckRule stored = rule;
    stored.gain = std::clamp(rule.gain, 0.0f, 1.0f);
    stored.attackSeconds = time(rule.attackSeconds);
    stored.holdSeconds = time(rule.holdSeconds);
    stored.releaseSeconds = time(rule.releaseSeconds);
    // No time is the usual 128-frame ramp, as for SetGroupGain: a gain does not step.
    const auto rampFrames = [this](float seconds) {
        return seconds > 0.0f ? std::max<uint32_t>(rampFramesOf(static_cast<double>(seconds), m_outputSampleRate), 1u) : kRampFrames;
    };

    std::lock_guard<std::mutex> lock(m_mutex);
    DuckSlot& duck = m_ducks[slot];
    // A rule that now listens to another group starts from silence: the old one's voices are not what holds it down.
    if (!duck.set || duck.rule.sidechain != stored.sidechain) {
        duck.engaged = false;
        duck.silent = false;
    }
    duck.set = true;
    duck.rule = stored;
    duck.attackFrames = rampFrames(stored.attackSeconds);
    duck.releaseFrames = rampFrames(stored.releaseSeconds);
    duck.holdFrames = outputFramesOf(static_cast<double>(stored.holdSeconds), m_outputSampleRate);
    return true;
}

void AudioMixer::ClearDuck(uint32_t slot) {
    if (slot >= AudioDuckLimits::kRules) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_ducks[slot] = DuckSlot{};
}

std::optional<AudioDuckRule> AudioMixer::GetDuck(uint32_t slot) const {
    if (slot >= AudioDuckLimits::kRules) return std::nullopt;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_ducks[slot].set) return std::nullopt;
    return m_ducks[slot].rule;
}

bool AudioMixer::sidechainSounds(uint8_t group, size_t frames) const {
    // A group turned to 0, or Master at 0, is not heard, and a paused one is not sounding.
    const float gain = m_groups[AudioGroups::Master].to * (group == AudioGroups::Master ? 1.0f : m_groups[group].to);
    if (!(gain > 0.0f) || m_groupPause[AudioGroups::Master].to == 0.0f || m_groupPause[group].to == 0.0f) return false;
    for (const Voice& voice : m_voices) {
        if (voice.group != group || voice.finished || voice.dying || voice.capHeld) continue;
        // A delayed voice is there when its first frame falls inside this block.
        if (voice.pause.to == 0.0f || voice.delayLeft >= frames) continue;
        const float level = voice.fade.active ? std::max(voice.volume.to, voice.fade.to) : voice.volume.to;
        if (level > AudioDuckLimits::kPresentVolume) return true;
    }
    return false;
}

void AudioMixer::applyDucking(size_t frames) {
    for (DuckSlot& duck : m_ducks) {
        if (!duck.set) continue;
        if (sidechainSounds(duck.rule.sidechain, frames)) {
            duck.engaged = true;
            duck.silent = false;
        } else if (duck.engaged) {
            if (!duck.silent) {
                duck.silent = true;
                duck.silentSince = m_framesRendered;
            }
            if (m_framesRendered - duck.silentSince >= duck.holdFrames) duck.engaged = false;
        }
    }
    for (size_t group = 0; group < AudioGroups::kSlots; ++group) {
        // Two rules on one group take the deeper factor.
        float wanted = 1.0f;
        const DuckSlot* deepest = nullptr;
        for (const DuckSlot& duck : m_ducks) {
            if (duck.set && duck.engaged && duck.rule.target == group && duck.rule.gain < wanted) {
                wanted = duck.rule.gain;
                deepest = &duck;
            }
        }
        // Down over the attack of the rule that asks for it; up over the release of the rule that had taken it there.
        Ramp& ramp = m_groupDuck[group];
        if (wanted != ramp.to) ramp.retarget(wanted, wanted < ramp.to ? deepest->attackFrames : m_duckRelease[group]);
        if (deepest) m_duckRelease[group] = deepest->releaseFrames;
    }
}

// ---- THE MASTER LIMITER (HK17) ----

bool AudioMixer::SetLimiter(const AudioLimiterSettings& settings) {
    if (std::isnan(settings.ceiling) || std::isnan(settings.releaseSeconds)) return false;
    AudioLimiterSettings stored = settings;
    stored.ceiling = std::clamp(settings.ceiling, AudioLimiterSettings::kMinCeiling, 1.0f);
    stored.releaseSeconds = settings.releaseSeconds > 0.0f ? settings.releaseSeconds : 0.0f;
    // A gain climbing by 1/frames has to move a float near 1.0: past about 4 million frames (87 s at 48 kHz) a step would not.
    const uint64_t frames = std::min<uint64_t>(outputFramesOf(static_cast<double>(stored.releaseSeconds), m_outputSampleRate), uint64_t{1} << 22);

    std::lock_guard<std::mutex> lock(m_mutex);
    m_limiter = stored;
    m_limiterStep = frames > 0 ? 1.0f / static_cast<float>(frames) : 1.0f;
    return true;
}

AudioLimiterSettings AudioMixer::Limiter() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_limiter;
}

void AudioMixer::limitLocked(float* out, size_t frames) {
    const size_t channels = m_outputChannels;
    const float ceiling = m_limiter.ceiling;
    float gain = m_limiterGain;
    for (size_t frame = 0; frame < frames; ++frame) {
        float* sample = out + frame * channels;
        float peak = 0.0f;
        for (size_t channel = 0; channel < channels; ++channel) {
            float& value = sample[channel];
            if (value != value) {
                value = 0.0f;
                ++m_nanSamples;
            } else if (m_limiter.enabled && std::isinf(value)) {
                // A sum that overflowed: cut to the ceiling as the clamp would have, so it cannot turn the whole mix to nothing.
                ++m_clippedSamples;
                m_peakBeforeClamp = std::numeric_limits<float>::infinity();
                value = std::copysign(ceiling, value);
            }
            peak = std::max(peak, std::abs(value));
        }
        const float needed = m_limiter.enabled && peak > ceiling ? ceiling / peak : 1.0f;
        // Down at once to what this frame needs, otherwise up a step: min of the two is exactly 1.0 once it gets there.
        gain = std::min(needed, gain + m_limiterStep);
        if (gain < 1.0f) {
            for (size_t channel = 0; channel < channels; ++channel) sample[channel] *= gain;
            ++m_limitedFrames;
            m_limiterMinGain = std::min(m_limiterMinGain, gain);
        }
        // value * (ceiling / value) can be an ulp past the ceiling, and a lower ceiling than 1.0 has no clamp behind it.
        if (m_limiter.enabled) {
            for (size_t channel = 0; channel < channels; ++channel) sample[channel] = std::clamp(sample[channel], -ceiling, ceiling);
        }
    }
    m_limiterGain = gain;
}

bool AudioMixer::TrySnapshot(AudioMixerSnapshot& out) const {
    // The room is made before the lock is tried: an allocation while it is held is time the audio thread may be waiting for. The ceiling
    // counts exactly the voices listed below (not finished, not dying), so it is the most rows there can be.
    out.voices.reserve(AudioVoiceLimits::kCeiling);

    std::unique_lock<std::mutex> lock(m_mutex, std::try_to_lock);
    if (!lock.owns_lock()) return false;

    out.stats = statsLocked();
    out.master = m_meter;
    out.cost = m_cost;
    for (size_t slot = 0; slot < AudioGroups::kSlots; ++slot) {
        out.groupGain[slot] = m_groups[slot].to;
        out.groupPaused[slot] = m_groupPause[slot].to == 0.0f;
        out.groupDuck[slot] = m_groupDuck[slot].now();
    }

    out.voices.clear();
    for (const Voice& voice : m_voices) {
        // What Stats counts as a voice: one that has finished is not reaped yet and one that is dying is out of every call's reach.
        if (voice.finished || voice.dying || !voice.clip) continue;
        AudioVoiceRow row;
        row.id = voice.id;
        row.group = voice.group;
        row.priority = voice.priority;
        row.loop = voice.loop;
        row.paused = voice.pause.to == 0.0f || m_groupPause[voice.group].to == 0.0f || m_groupPause[AudioGroups::Master].to == 0.0f;
        row.isVirtual = voice.capHeld || targetGain(voice) <= 0.0f;
        row.volume = currentVolume(voice);
        row.left = voice.left.now();
        row.right = voice.right.now();
        const AudioClip& clip = *voice.clip;
        if (clip.sampleRate != 0) {
            row.pitch = static_cast<float>(voice.step * static_cast<double>(m_outputSampleRate) / static_cast<double>(clip.sampleRate));
            const double length = static_cast<double>(lengthOf(voice));
            row.positionSeconds = std::min(voice.cursor, length) / static_cast<double>(clip.sampleRate);
            row.durationSeconds = length / static_cast<double>(clip.sampleRate);
        }
        out.voices.push_back(row);
    }
    return true;
}

void AudioMixer::SetClockForTest(ClockFn clock) {
    m_clock.store(clock ? clock : &steadyNanos, std::memory_order_relaxed);
}

void AudioMixer::SetBlockProbeForTest(std::function<void()> probe) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_blockProbe = std::move(probe);
}

void AudioMixer::meterLocked(const float* out, size_t frames) {
    float peak[2]{};
    double squares[2]{};
    const uint16_t metered = std::min<uint16_t>(m_outputChannels, 2);
    for (size_t frame = 0; frame < frames; ++frame) {
        for (uint16_t channel = 0; channel < metered; ++channel) {
            const float sample = out[frame * m_outputChannels + channel];
            peak[channel] = std::max(peak[channel], std::abs(sample));
            squares[channel] += static_cast<double>(sample) * static_cast<double>(sample);
        }
    }
    for (int side = 0; side < 2; ++side) {
        m_meter.peak[side] = peak[side];
        m_meter.rms[side] = static_cast<float>(std::sqrt(squares[side] / static_cast<double>(frames)));
        m_meter.highest[side] = std::max(m_meter.highest[side], peak[side]);
    }
}

void AudioMixer::costLocked(uint64_t began, ClockFn clock, size_t frames) {
    const uint64_t ended = clock();
    const uint64_t nanos = ended > began ? ended - began : 0;
    ++m_cost.blocks;
    m_cost.frames += frames;
    m_cost.lastNanos = nanos;
    m_cost.maxNanos = std::max(m_cost.maxNanos, nanos);
    m_cost.totalNanos += nanos;
}

void AudioMixer::Mix(float* out, size_t frames) {
    if (!out || frames == 0) return;

    const size_t samples = frames * m_outputChannels;
    std::fill(out, out + samples, 0.0f);

    // Read before the lock is waited for: a block the game thread made wait is a block that cost that long (S34).
    const ClockFn clock = m_clock.load(std::memory_order_relaxed);
    const uint64_t began = clock();

    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_blockProbe) m_blockProbe();

    // Once a block, before a voice is mixed: what each duck rule's sidechain is doing now (HK17).
    applyDucking(frames);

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
    for (Ramp& pause : m_groupPause) pause.advance(frames);
    for (Ramp& duck : m_groupDuck) duck.advance(frames);
    m_framesRendered += frames;

    if (m_voices.empty() && m_limiterGain == 1.0f) {
        // The buffer is silence, and the meter says this block and not the last one. (A limiter still releasing runs on through the
        // silence, so that the next voice does not meet a gain left over.)
        meterLocked(out, frames);
        costLocked(began, clock, frames);
        return;
    }

    // The limiter, when it is on or has not yet finished releasing (HK17); the clamp below stays behind it.
    if (m_limiter.enabled || m_limiterGain < 1.0f) limitLocked(out, frames);

    // Clamp after summing, not per voice: two half-volume sounds must be able
    // to add up to full scale.
    //
    // A NaN is made silence first. std::clamp compares, and both of its comparisons
    // are false for NaN, so it hands NaN straight back - and a float WAV can hold
    // one. MixInt16 then took lround() of it, a domain error, and one bad sample
    // poisons everything summed with it.
    //
    // What this changes is counted (HK17): a game has no other way to learn that a loud moment was cut.
    float peak = m_peakBeforeClamp;
    uint64_t clipped = 0;
    uint64_t notNumbers = 0;
    for (size_t i = 0; i < samples; ++i) {
        const float sample = out[i];
        if (sample != sample) {
            out[i] = 0.0f;
            ++notNumbers;
            continue;
        }
        const float magnitude = std::abs(sample);
        if (magnitude > peak) peak = magnitude;
        if (magnitude > 1.0f) ++clipped;
        out[i] = std::clamp(sample, -1.0f, 1.0f);
    }
    m_peakBeforeClamp = peak;
    m_clippedSamples += clipped;
    m_nanSamples += notNumbers;
    // Of the output as it stands, after the clamp (S34). Reading only: no sample is changed.
    meterLocked(out, frames);
    costLocked(began, clock, frames);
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
