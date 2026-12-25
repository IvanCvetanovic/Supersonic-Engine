#include "core/AudioLedger.hpp"

#include "core/AudioClipInfo.hpp"
#include "core/AudioEngine.hpp"
#include "core/AudioMixer.hpp"
#include "core/Log.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace Supersonic {

namespace {

// How many times a loop may wrap inside one tick before the ledger gives up and puts the cursor at the loop's start. A loop of a
// frame or two played at a high pitch on a long tick is the only way to need any; the bound is what keeps a tick's cost a
// number and not a function of the data.
constexpr int kMaxWrapsPerTick = 65536;

// The longest tick the ledger will be handed, in seconds (about thirty-one years). An infinity is a very long time for a delay or a fade
// and stays one, but a TICK of one is a difference of two infinities the moment an entry waits an infinite delay (inf - inf is a NaN, and
// the NaN a CPU makes is that CPU's own): the clock the entries are advanced by is finite.
constexpr double kMaxTickSeconds = 1.0e9;

double clampSeconds(float seconds) {
    // NaN and anything not above zero is "no time". An infinity is a very long time and stays one.
    return std::isnan(seconds) || !(seconds > 0.0f) ? 0.0 : static_cast<double>(seconds);
}

// A zero of either sign is the zero with no sign, so that the same command (a volume of 0.0 and one of -0.0) is the same state and the same hash.
float positiveZero(float value) {
    return value == 0.0f ? 0.0f : value;
}

} // namespace

AudioLedger::AudioLedger() {
    for (uint8_t g = 0; g < AudioGroups::kSlots; ++g) {
        m_groupTarget[g] = 1.0f;
        m_groupFade[g] = 0.0f;
    }
}

AudioLedger& AudioLedger::For(entt::registry& registry) {
    AudioLedger* ledger = registry.ctx().find<AudioLedger>();
    if (!ledger) ledger = &registry.ctx().emplace<AudioLedger>();
    // Whether an engine hears this registry is read each time: one attached after the ledger was made is still given the commands
    // that follow, and one detached stops being queued for.
    auto* engine = registry.ctx().find<AudioEngine*>();
    if (engine && *engine) ledger->m_queue = true;
    return *ledger;
}

void AudioLedger::Reset(entt::registry& registry) {
    AudioLedger* ledger = registry.ctx().find<AudioLedger>();
    if (!ledger) return;

    // The engine's half: what the entries were sounding as is stopped, and what was asked and not yet done is dropped (a Play that was never
    // started has nothing to stop). An engine attached to the registry is told AT ONCE, as a component's voice is when its component goes
    // (AudioSystem's onAudioSourceDestroyed): the app runs AudioSystem::Update only in a frame that simulates, and the editor's Stop, a scene
    // load and a rewind happen where it does not, so what was left for "the next Update" was left sounding (and a frozen voice holds a slot of
    // the voice cap). An engine that was only handed to Update is given them as orphans, for the next one.
    AudioEngine* engine = nullptr;
    if (auto* slot = registry.ctx().find<AudioEngine*>()) engine = *slot;
    for (const auto& [handle, voice] : ledger->m_engineVoices) {
        (void)handle;
        if (engine) static_cast<AudioVoiceControl*>(engine)->Stop(voice.voice);
        else ledger->m_orphans.push_back(voice.voice);
    }
    ledger->m_engineVoices.clear();
    ledger->m_commands.clear();

    // A group gain the ledger set is the ledger's to give back, to what the game had.
    for (uint8_t g = 0; g < AudioGroups::kSlots; ++g) {
        if (ledger->m_groupHold[g].held) {
            if (engine) {
                ledger->GiveBackGroup(*engine, g);
            } else {
                // One command for a group, however many resets come before the Update that makes it: the queue was cleared above.
                Command restore;
                restore.kind = Command::Kind::SetGroupVolume;
                restore.group = g;
                restore.flag = true;
                ledger->queue(std::move(restore));
            }
        }
        ledger->m_groupTarget[g] = 1.0f;
        ledger->m_groupFade[g] = 0.0f;
    }

    ledger->m_entries.clear();
    ledger->m_next = 1;
    ledger->m_warnedFull = false;
    ledger->m_warnedQueueFull = false;
}

void AudioLedger::Load(std::vector<Entry> entries, AudioHandle next, const float* targets, const float* fades) {
    m_entries = std::move(entries);
    m_next = next;
    for (uint8_t g = 0; g < AudioGroups::kSlots; ++g) {
        m_groupTarget[g] = targets[g];
        m_groupFade[g] = fades[g];
        if (targets[g] == 1.0f) continue;
        Command command;
        command.kind = Command::Kind::SetGroupVolume;
        command.group = g;
        command.value = targets[g];
        queue(std::move(command));
    }
}

void AudioLedger::HoldGroup(AudioEngine& engine, uint8_t group, float applied) {
    if (group >= AudioGroups::kSlots) return;
    AudioVoiceControl& control = engine;   // through the interface: no symbol of AudioEngine.cpp (see AudioVoiceControl)
    GroupHold& hold = m_groupHold[group];
    if (!hold.held) {
        hold.held = true;
        hold.before = control.GetGroupGain(group);
    }
    hold.applied = applied;
}

void AudioLedger::GiveBackGroup(AudioEngine& engine, uint8_t group) {
    if (group >= AudioGroups::kSlots) return;
    AudioVoiceControl& control = engine;   // through the interface: no symbol of AudioEngine.cpp (see AudioVoiceControl)
    GroupHold& hold = m_groupHold[group];
    if (!hold.held) return;
    hold.held = false;
    // Only what the ledger itself set is the ledger's to give back: a game that moved the group since is not undone.
    if (control.GetGroupGain(group) == hold.applied) control.SetGroupGain(group, hold.before, 0.0f);
}

void AudioLedger::Tick(entt::registry& registry, float tickSeconds) {
    if (AudioLedger* ledger = registry.ctx().find<AudioLedger>()) ledger->Advance(tickSeconds);
}

void AudioLedger::Warm(const std::string& path) {
    AudioClipInfo::Info info;
    AudioClipInfo::Get(path, info);
}

void AudioLedger::SetEngineAttached(bool attached) {
    m_queue = attached;
    if (!attached) {
        // The voices went with the engine, and there is nobody to give the queue to.
        m_commands.clear();
        m_engineVoices.clear();
        m_orphans.clear();
        for (GroupHold& hold : m_groupHold) hold = GroupHold{};   // and so did the gains it had set
    }
}

std::vector<AudioLedger::Command> AudioLedger::TakeCommands() {
    std::vector<Command> out;
    out.swap(m_commands);
    return out;
}

std::vector<uint32_t> AudioLedger::TakeOrphans() {
    std::vector<uint32_t> out;
    out.swap(m_orphans);
    return out;
}

void AudioLedger::queue(Command&& command) {
    if (!m_queue) return;
    if (m_commands.size() >= kMaxQueuedCommands) {
        ++m_droppedCommands;
        if (!m_warnedQueueFull) {
            m_warnedQueueFull = true;
            SUPERSONIC_LOG_WARN("AudioLedger") << "The queue of commands for the engine holds " << kMaxQueuedCommands
                                               << " and is full (no AudioSystem::Update has drained it): further commands are dropped from the engine's half, so what is heard falls behind what the ledger says is playing. The ledger itself still has them."
                                               << std::endl;
        }
        return;
    }
    m_commands.push_back(std::move(command));
}

AudioLedger::Entry* AudioLedger::find(AudioHandle handle) {
    if (handle == 0) return nullptr;
    // Handles only increase and Play appends, so the entries are sorted by handle.
    const auto it = std::lower_bound(m_entries.begin(), m_entries.end(), handle,
                                     [](const Entry& e, AudioHandle h) { return e.handle < h; });
    return it != m_entries.end() && it->handle == handle ? &*it : nullptr;
}

const AudioLedger::Entry* AudioLedger::find(AudioHandle handle) const {
    return const_cast<AudioLedger*>(this)->find(handle);
}

AudioHandle AudioLedger::add(const std::string& path, const AudioPlayParams& params, bool positional, const glm::vec3& position) {
    if (m_entries.size() >= kMaxEntries) {
        if (!m_warnedFull) {
            m_warnedFull = true;
            SUPERSONIC_LOG_WARN("AudioLedger") << "More than " << kMaxEntries
                                               << " sounds are live in the ledger; Play now returns 0 until some end. A looping sound that is never stopped stays for ever."
                                               << std::endl;
        }
        return 0;
    }
    if (m_next == 0xFFFFFFFFu) return 0;   // a counter that has run out mints nothing (and a reset starts it again)

    AudioClipInfo::Info info;
    AudioClipInfo::Get(path, info);   // zeros when the file cannot be read
    if (info.sampleRate == 0) info.frames = 0;   // a clip with no rate has no duration: it reads as one that could not be read

    Entry entry;
    entry.handle = m_next++;
    entry.frames = info.frames;
    entry.sampleRate = info.sampleRate;
    entry.loop = positional ? false : params.loop;
    // The loop the clip carries, where it has one (AudioClipInfo only holds one that fits): the voice wraps inside the same frames.
    entry.loopStart = 0.0;
    entry.loopEnd = static_cast<double>(info.frames);
    if (info.loopEnd > info.loopStart) {
        entry.loopStart = static_cast<double>(info.loopStart);
        entry.loopEnd = static_cast<double>(info.loopEnd);
    }
    entry.pitch = std::clamp(numberOr(params.pitch, 1.0f), AudioMixer::kMinPitch, AudioMixer::kMaxPitch);
    entry.group = params.group < AudioGroups::kSlots ? params.group : AudioGroups::Sfx;
    entry.positional = positional;
    entry.position = position;

    const float volume = positiveZero(std::clamp(numberOr(params.volume, 0.0f), 0.0f, 1.0f));
    entry.volume = volume;
    entry.delayLeft = clampSeconds(params.startDelaySeconds);

    // Where in the clip it starts: the offset in the clip's own seconds, clamped into [0, the clip's length]. A clip with no length starts where
    // it ends, at 0, and the product is not formed for it: an infinite offset times a rate of 0 is a NaN.
    if (info.frames > 0) {
        const double offset = clampSeconds(params.startOffsetSeconds) * static_cast<double>(info.sampleRate);
        entry.elapsed = std::min(offset, static_cast<double>(info.frames));
    }

    // A fade in is a straight line from silence to the volume, counted from the first moment the sound is heard (after its delay).
    const double fadeIn = clampSeconds(params.fadeInSeconds);
    if (fadeIn > 0.0 && volume > 0.0f) {
        entry.fadeActive = true;
        entry.fadeFrom = 0.0f;
        entry.fadeTo = volume;
        entry.fadeLength = fadeIn;
        entry.fadePos = 0.0;
        entry.volume = 0.0f;
    }

    m_entries.push_back(entry);
    return entry.handle;
}

AudioHandle AudioLedger::Play(const std::string& path, const AudioPlayParams& params) {
    const AudioHandle handle = add(path, params, false, glm::vec3(0.0f));
    if (handle == 0) return 0;
    Command command;
    command.kind = Command::Kind::Play;
    command.handle = handle;
    command.path = path;
    command.params = params;
    queue(std::move(command));
    return handle;
}

AudioHandle AudioLedger::PlayAt(const std::string& path, const glm::vec3& position, const AudioPlayParams& params) {
    const AudioHandle handle = add(path, params, true, position);
    if (handle == 0) return 0;
    Command command;
    command.kind = Command::Kind::Play;
    command.handle = handle;
    command.path = path;
    command.params = params;
    command.params.loop = false;
    command.positional = true;
    command.position = position;
    queue(std::move(command));
    return handle;
}

void AudioLedger::Stop(AudioHandle handle, float fadeSeconds) {
    Entry* entry = find(handle);
    if (!entry || entry->finished || entry->stopNow) return;
    const double fade = clampSeconds(fadeSeconds);
    if (fade > 0.0) {
        if (entry->stopping) return;   // already on its way out: a second stop with a time changes nothing
        entry->stopping = true;
        entry->stopLength = fade;
        entry->stopPos = 0.0;
    } else {
        entry->stopNow = true;   // no time is now, and it overrides a fade that was running
    }
    Command command;
    command.kind = Command::Kind::Stop;
    command.handle = handle;
    command.seconds = static_cast<float>(fade);
    queue(std::move(command));
}

void AudioLedger::SetVolume(AudioHandle handle, float volume, float fadeSeconds) {
    Entry* entry = find(handle);
    // A sound that is stopping is on its way to silence and its volume is no longer anybody's to change.
    if (!entry || entry->finished || entry->stopping || entry->stopNow) return;
    const float target = positiveZero(std::clamp(numberOr(volume, 0.0f), 0.0f, 1.0f));
    const double fade = clampSeconds(fadeSeconds);
    if (fade > 0.0) {
        // The same target while a fade to it is running is a call made again, which must not restart the fade.
        if (entry->fadeActive && entry->fadeTo == target) return;
        if (!entry->fadeActive && entry->volume == target) return;
        entry->fadeActive = true;
        entry->fadeFrom = entry->volume;
        entry->fadeTo = target;
        entry->fadeLength = fade;
        entry->fadePos = 0.0;
    } else {
        entry->fadeActive = false;
        entry->volume = target;
    }
    Command command;
    command.kind = Command::Kind::SetVolume;
    command.handle = handle;
    command.value = target;
    command.seconds = static_cast<float>(fade);
    queue(std::move(command));
}

void AudioLedger::SetPitch(AudioHandle handle, float pitch) {
    Entry* entry = find(handle);
    if (!entry || entry->finished) return;
    const float clamped = std::clamp(numberOr(pitch, 1.0f), AudioMixer::kMinPitch, AudioMixer::kMaxPitch);
    entry->pitch = clamped;
    Command command;
    command.kind = Command::Kind::SetPitch;
    command.handle = handle;
    command.value = clamped;
    queue(std::move(command));
}

void AudioLedger::Pause(AudioHandle handle, bool paused) {
    Entry* entry = find(handle);
    if (!entry || entry->finished || entry->paused == paused) return;
    entry->paused = paused;
    Command command;
    command.kind = Command::Kind::Pause;
    command.handle = handle;
    command.flag = paused;
    queue(std::move(command));
}

void AudioLedger::Seek(AudioHandle handle, float seconds) {
    Entry* entry = find(handle);
    if (!entry || entry->finished || std::isnan(seconds)) return;
    // In the clip's own seconds, clamped into the clip; the end of a one-shot is its end (Advance finishes it), and a loop's
    // wraps at its next tick. A loop sought to the end of its clip is at the end of its LOOP, as the mixer's voice is (the two
    // are the same frame for a loop that is the whole clip, and differ only where the clip has a tail past its loop).
    //
    // A clip with no length (one that could not be read: its rate is 0 too) is at its start, and the product is not formed for it: an
    // infinite seek times a rate of 0 is a NaN, which is a CPU's own bits in the hash. A position of zero of either sign is +0.
    const double frames = static_cast<double>(entry->frames);
    if (entry->frames == 0) {
        entry->elapsed = 0.0;
    } else {
        const double wanted = static_cast<double>(seconds) * static_cast<double>(entry->sampleRate);
        entry->elapsed = wanted > 0.0 ? std::min(wanted, frames) : 0.0;
    }
    if (entry->loop && entry->elapsed >= frames) entry->elapsed = entry->loopEnd;
    Command command;
    command.kind = Command::Kind::Seek;
    command.handle = handle;
    command.value = seconds;
    queue(std::move(command));
}

void AudioLedger::SetGroupVolume(uint8_t group, float volume, float fadeSeconds) {
    if (group >= AudioGroups::kSlots || std::isnan(volume)) return;
    const float target = positiveZero(std::clamp(volume, 0.0f, 1.0f));
    const float fade = static_cast<float>(clampSeconds(fadeSeconds));
    m_groupTarget[group] = target;
    m_groupFade[group] = fade;
    Command command;
    command.kind = Command::Kind::SetGroupVolume;
    command.group = group;
    command.value = target;
    command.seconds = fade;
    queue(std::move(command));
}

bool AudioLedger::IsPlaying(AudioHandle handle) const {
    const Entry* entry = find(handle);
    return entry && !entry->finished;
}

bool AudioLedger::WasFinished(AudioHandle handle) const {
    const Entry* entry = find(handle);
    return entry && entry->finished;
}

double AudioLedger::ElapsedFrames(AudioHandle handle) const {
    const Entry* entry = find(handle);
    return entry ? entry->elapsed : -1.0;
}

float AudioLedger::VolumeOf(AudioHandle handle) const {
    const Entry* entry = find(handle);
    return entry ? entry->volume : -1.0f;
}

void AudioLedger::Advance(float tickSeconds) {
    // The entries that finished in the last tick were visible for the whole of this one, and are gone now.
    m_entries.erase(std::remove_if(m_entries.begin(), m_entries.end(), [](const Entry& e) { return e.finished; }), m_entries.end());

    const double dt = std::min(clampSeconds(tickSeconds), kMaxTickSeconds);
    for (Entry& e : m_entries) {
        if (e.stopNow || e.frames == 0) {
            e.finished = true;
            continue;
        }

        // A paused sound lets no time pass: not its start delay, its fades, its stop or its cursor.
        double usable = e.paused ? 0.0 : dt;

        // The start delay comes first, and what is left of the tick after it is what the sound is heard for.
        if (e.delayLeft > 0.0) {
            const double spent = std::min(e.delayLeft, usable);
            e.delayLeft -= spent;
            usable -= spent;
        }

        if (e.fadeActive) {
            e.fadePos += usable;
            if (e.fadePos >= e.fadeLength) {
                e.volume = e.fadeTo;
                e.fadeActive = false;
            } else {
                const double from = static_cast<double>(e.fadeFrom);
                e.volume = static_cast<float>(from + (static_cast<double>(e.fadeTo) - from) * (e.fadePos / e.fadeLength));
            }
        }

        if (e.stopping) {
            e.stopPos += usable;
            if (e.stopPos >= e.stopLength) {
                e.finished = true;   // a stop's last tick is the tick it finishes in
                continue;
            }
        }

        // The cursor, in the clip's own frames.
        e.elapsed += static_cast<double>(e.sampleRate) * static_cast<double>(e.pitch) * usable;
        if (e.loop) {
            const double span = e.loopEnd - e.loopStart;
            int wraps = 0;
            while (e.elapsed >= e.loopEnd && wraps < kMaxWrapsPerTick) {
                e.elapsed -= span;
                ++wraps;
            }
            if (e.elapsed >= e.loopEnd) e.elapsed = e.loopStart;
        } else if (e.elapsed >= static_cast<double>(e.frames)) {
            e.finished = true;
        }
    }
}

bool AudioLedger::Active() const {
    if (m_next > 1) return true;
    for (uint8_t g = 0; g < AudioGroups::kSlots; ++g) {
        if (m_groupTarget[g] != 1.0f || m_groupFade[g] != 0.0f) return true;
    }
    return false;
}

// A field added to Entry must be folded below, or a replay that differs in it is not seen by the hash. The tests that set each field
// by hand (testTheHashSeesEveryTickWrittenFieldAndNothingOfTheEngine, testTheLedgersFoldSeesEveryFieldOfAnEntryAndTheCounterBesideThem)
// only know the fields somebody wrote into them, so this is the line that makes the NEW field fail the build: the layout is the same
// on every 64-bit target this engine builds for (no long, no pointer, doubles and 64-bit integers aligned to eight), and 144 is the size
// of the 26 fields as they are. Add the field to FoldInto and to both tests, then change the number. (A 32-bit target has other
// padding and is not asserted; the field list is held by the tests there.)
#if defined(__x86_64__) || defined(_M_X64) || defined(__aarch64__) || defined(_M_ARM64)
static_assert(sizeof(AudioLedger::Entry) == 144,
              "AudioLedger::Entry changed: fold the new field in AudioLedger::FoldInto, add it to the two every-field tests in "
              "tests/test_audiotransport.cpp, and only then change this number");
#endif

void AudioLedger::FoldInto(StateHash::Mixer& out) const {
    out.Named("nextHandle").U64(static_cast<uint64_t>(m_next));
    out.Named("sounds").U64(static_cast<uint64_t>(m_entries.size()));

    // Each entry's whole logical state, on its own and added across entries, so no order the entries are visited in is state.
    uint64_t total = 0;
    for (const Entry& e : m_entries) {
        StateHash::Mixer one = out.Part(0xcbf29ce484222325ull, "sound", static_cast<uint64_t>(e.handle));
        one.Named("handle").U64(e.handle);
        one.Named("frames").U64(e.frames);
        one.Named("sampleRate").U64(e.sampleRate);
        one.Named("loop").Bool(e.loop);
        one.Named("loopStart").F64(e.loopStart);
        one.Named("loopEnd").F64(e.loopEnd);
        one.Named("pitch").F32(e.pitch);
        one.Named("paused").Bool(e.paused);
        one.Named("elapsed").F64(e.elapsed);
        one.Named("delayLeft").F64(e.delayLeft);
        one.Named("volume").F32(e.volume);
        one.Named("fadeActive").Bool(e.fadeActive);
        one.Named("fadeFrom").F32(e.fadeFrom);
        one.Named("fadeTo").F32(e.fadeTo);
        one.Named("fadeLength").F64(e.fadeLength);
        one.Named("fadePos").F64(e.fadePos);
        one.Named("stopping").Bool(e.stopping);
        one.Named("stopLength").F64(e.stopLength);
        one.Named("stopPos").F64(e.stopPos);
        one.Named("stopNow").Bool(e.stopNow);
        one.Named("group").U64(e.group);
        one.Named("positional").Bool(e.positional);
        one.Named("position.x").F32(e.position.x);
        one.Named("position.y").F32(e.position.y);
        one.Named("position.z").F32(e.position.z);
        one.Named("finished").Bool(e.finished);
        total += one.Value();
    }
    out.Named("soundSum").U64(total);

    // The groups' gains, which a tick set and which nothing in the ledger reads back: they are state all the same (a replay that
    // set another gain is a different run), and a table, so in slot order.
    for (uint8_t g = 0; g < AudioGroups::kSlots; ++g) {
        out.Named("groupTarget", g).F32(m_groupTarget[g]);
        out.Named("groupFade", g).F32(m_groupFade[g]);
    }
}

} // namespace Supersonic
