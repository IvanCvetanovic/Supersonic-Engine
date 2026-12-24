#pragma once

#include "core/AudioTypes.hpp"
#include "core/StateHash.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <map>
#include <vector>

namespace Supersonic {

class AudioEngine;

// A sound the SIMULATION asked for, by a number the ledger handed out. 0 is none.
using AudioHandle = uint32_t;

// THE AUDIO LEDGER (S11): the deterministic shadow of what the simulation asked of audio.
//
// THE RULE. Nothing from the audio device may reach a simulation result. A device pulls its blocks when it likes, so "is this
// voice still playing?" read from it is a fact about the machine, and a tick that branches on it is a replay that stops
// reproducing on the machine with another sound card, another buffer size, or none. So code that runs IN a tick (a script
// through the ABI's audio block, a game layer's FixedUpdate) never asks the engine: it asks THIS, which answers from the tick
// clock and from a clip's length, and nothing else.
//
//   - A handle comes from a plain counter that starts at 1 and goes back to 1 at every reset (below).
//   - IsPlaying and WasFinished are pure functions of what the simulation commanded (Play, PlayAt, Stop, SetVolume, SetPitch, Pause,
//     Seek) and of the ticks that have gone by: Tick advances every entry in DOUBLE arithmetic with no libm
//     (elapsed += clipRate * pitch * dt for each unpaused entry past its start delay; a loop wraps by bounded repeated subtraction,
//     never fmod), so the same commands on the same ticks give the same answers on every machine, with a device, a headless
//     engine, a device with odd block sizes, or NO ENGINE AT ALL.
//   - The clip's length comes from AudioClipInfo (core/AudioClipInfo.hpp), not from an engine, and a file is measured with the
//     SAME decoder on every platform: an MP3 with dr_mp3 (AudioClip::LoadForLength), not with what plays it, which on Windows is
//     Media Foundation and another length. (Were it measured by what plays, a recording made on Linux that played an MP3 through
//     the ledger would diverge on Windows at the first checkpoint after the play.) A file that cannot be decoded is ZERO frames:
//     the entry is finished in the tick it starts, and the handle was still minted, so a missing file is the same answer on every
//     run of one machine. (What is NOT in the ledger's control is whether the file is readable when it is first asked: a game that
//     must replay on machines that may differ in that Remembers its lengths, which is the same on all of them.)
//   - WasFinished is a one-tick EDGE, like a button's wasPressed: true for exactly the tick after the one that finished the
//     entry, and then the entry is retired.
//
// THE TWO CLOCKS. The ledger is the truth for the simulation and the mixer is the truth for the ear. They can disagree by up to
// a device buffer plus a decoder's latency (and by a world hold: a held tick does not advance the ledger, and the voice goes on
// sounding), by design. Nothing may be lip-synced to the ledger; nothing in a tick may be read from the mixer.
//
// THE ENGINE'S HALF. A command from a tick is also queued for the engine (if an AudioEngine is attached to the registry,
// AudioSystem::Attach), and AudioSystem::Update, once per frame, drains the queue into AudioEngine calls, mapping a handle to the
// engine voice it made. That half is presentation: it is not hashed, it is not read by a tick, and a refused or device-less play
// still counts as logically playing here. A Reset stops the engine's voices and gives back the group gains the ledger set AT ONCE when an engine is attached to
// the registry (the editor's Stop is followed by no AudioSystem::Update), and by the next Update for an engine that was only handed to it.
//
// WHERE IT LIVES AND WHEN IT STARTS. In the registry's context, created by For() on the FIRST command and never at start-up, so a
// registry whose game never plays through it carries nothing and hashes as it always did.
//
// THE HASH. Not a registered contributor (one would move every hash of every game, StateHash.cpp): StateHash::Compute folds the
// ledger in a guarded block of its own, only while Active() (a command has been issued since the last reset). It folds the
// counter, every entry's whole LOGICAL state (every field below that a tick writes, summed per entry so the order entries were made
// in is not state) and the group volumes. Nothing from the engine's half goes in. IF A FIELD IS ADDED TO AN ENTRY, FoldInto
// must fold it: a reader of the ledger that is not folded is a replay that diverges after the fact. A static_assert beside FoldInto
// (the size of Entry, on the 64-bit targets) breaks the BUILD when a field is added, and testTheHashSeesEveryTickWrittenFieldAndNothingOfTheEngine
// and testTheLedgersFoldSeesEveryFieldOfAnEntryAndTheCounterBesideThem, which set each field they know and expect a different hash, say which one was not folded.
//
// RESETS (the handle counter back to 1, entries dropped, the engine's voices stopped by the next Update): PlayMode::Play, a scene
// load (SceneSerializer, which Stop and the startup scene also go through), RecordingSession::SetUp (a recording or replay's
// start) and TimeTravelDebugger::RestoreFrame (a rewind). Without the last, a rewind would resume with entries made in ticks that
// were undone.
class AudioLedger {
public:
    AudioLedger();

    // Live entries (a finished entry is one until the next Tick retires it). Past it, Play returns 0 and mints nothing.
    static constexpr size_t kMaxEntries = 256;
    // The engine's queue is bounded too: past it new commands are dropped from the engine's half only (the ledger still has them).
    static constexpr size_t kMaxQueuedCommands = 8192;

    // The ledger of this registry, made on the first call.
    static AudioLedger& For(entt::registry& registry);

    // Back to a ledger nobody has used (counter 1, no entries, no group volumes), keeping the engine's voices to stop. Does nothing
    // for a registry that has no ledger, and creates none.
    static void Reset(entt::registry& registry);

    // Advances this registry's ledger by one tick of `tickSeconds`, if it has one. Creates nothing.
    static void Tick(entt::registry& registry, float tickSeconds);

    // Learns a clip's length now (decoding it if it must) so that the first Play of it inside a tick does not pay for the decode.
    // Cannot change an answer, only when the cost is paid.
    static void Warm(const std::string& path);

    // ---- Commands (from a tick) ----
    // Starts a sound; 0 when the ledger is full. `params` is what the engine voice is started with, and the ledger keeps loop, volume,
    // pitch, group, startDelaySeconds, startOffsetSeconds and fadeInSeconds as its own state (pan and priority are presentation).
    AudioHandle Play(const std::string& path, const AudioPlayParams& params);
    // A one-shot at a place in the world, heard from there by the listener each frame until it is over. It makes no entity, so the
    // hash's entity walk does not see it. `loop` is ignored: a positional sound is played once.
    AudioHandle PlayAt(const std::string& path, const glm::vec3& position, const AudioPlayParams& params);
    // A fade of 0 or less (or a NaN) ends the sound at the next Tick; more fades it out and ends it when the fade has run. A second
    // Stop of a sound that is already stopping changes nothing.
    void Stop(AudioHandle handle, float fadeSeconds);
    void SetVolume(AudioHandle handle, float volume, float fadeSeconds);
    // Clamped to the mixer's [0.5, 2], a NaN is 1.
    void SetPitch(AudioHandle handle, float pitch);
    void Pause(AudioHandle handle, bool paused);
    void Seek(AudioHandle handle, float seconds);
    // A group's gain, over a time (0 or less is the engine's usual short ramp). The ledger owns the gain of the groups it sets until a Reset,
    // which gives each back to the gain the game had before the ledger first set it (1 where the game never set one), unless the game has set
    // it again since (HoldGroup).
    void SetGroupVolume(uint8_t group, float volume, float fadeSeconds);

    // ---- Reads (from a tick) ----
    bool IsPlaying(AudioHandle handle) const;
    bool WasFinished(AudioHandle handle) const;

    // ---- The clock ----
    // One tick: retire the entries that finished in the last one, then advance the rest. An entry finishes in the tick its elapsed
    // frames reach the clip's length (a looping one never does), or its stop-fade has run out, or it was stopped with no fade.
    void Advance(float tickSeconds);

    // ---- The hash ----
    // True once a command has been issued since the last reset.
    bool Active() const;
    void FoldInto(StateHash::Mixer& out) const;

    // ---- What the tests read (and any code in a tick may: all of it is folded into the hash) ----
    size_t EntryCount() const { return m_entries.size(); }
    AudioHandle NextHandle() const { return m_next; }
    // A group's target gain and the fade it is being reached with, as the hash folds them; 1 and 0 for a group never set.
    float GroupTarget(uint8_t group) const { return group < AudioGroups::kSlots ? m_groupTarget[group] : 1.0f; }
    float GroupFade(uint8_t group) const { return group < AudioGroups::kSlots ? m_groupFade[group] : 0.0f; }

    // Source frames played so far (the cursor) of a live entry, or -1 for a handle that is none.
    double ElapsedFrames(AudioHandle handle) const;
    // The volume it is at now (a fade moves it a tick at a time), or -1 for a handle that is none.
    float VolumeOf(AudioHandle handle) const;
    // One live sound's whole state, field by field, which is what FoldInto hashes: a test that must change one field and see the hash move reaches
    // it here (Entries() is the same mutable door EngineVoices() is). Nothing in the engine reads it this way.
    struct Entry {
        AudioHandle handle{0};
        uint64_t frames{0};          // the clip's length; 0 is a clip that could not be read
        uint32_t sampleRate{0};
        bool loop{false};
        double loopStart{0.0};       // source frames: the loop is [loopStart, loopEnd)
        double loopEnd{0.0};
        float pitch{1.0f};
        bool paused{false};
        double elapsed{0.0};         // source frames played (the cursor)
        double delayLeft{0.0};       // seconds of start delay still to wait
        float volume{1.0f};          // the volume now (a fade moves it)
        bool fadeActive{false};
        float fadeFrom{0.0f};
        float fadeTo{0.0f};
        double fadeLength{0.0};      // seconds
        double fadePos{0.0};
        bool stopping{false};        // a stop with a fade is running
        double stopLength{0.0};
        double stopPos{0.0};
        bool stopNow{false};         // a stop with no fade: finished at the next Tick, whatever else it was doing
        uint8_t group{AudioGroups::Sfx};
        bool positional{false};
        glm::vec3 position{0.0f};
        bool finished{false};        // finished in the last Tick: WasFinished, until the next Tick retires it
    };
    std::vector<Entry>& Entries() { return m_entries; }
    // A checkpoint's ledger (core/RuntimeState.hpp): the entries, the next handle and the groups' targets and fades (kSlots of each). No engine voice is started for an entry
    // (a restored sound is silent until the game plays it again); a group that is not at 1 is told to the engine.
    void Load(std::vector<Entry> entries, AudioHandle next, const float* targets, const float* fades);

    // ---- The engine's half (AudioSystem::Update; not hashed, not read by a tick) ----
    struct Command {
        enum class Kind : uint8_t { Play, Stop, SetVolume, SetPitch, Pause, Seek, SetGroupVolume };
        Kind kind{Kind::Play};
        AudioHandle handle{0};
        std::string path;           // Play
        AudioPlayParams params;     // Play: what the engine voice is started with
        bool positional{false};     // Play
        glm::vec3 position{0.0f};   // Play, positional
        float value{0.0f};          // SetVolume/SetGroupVolume: the volume; SetPitch: the pitch; Seek: seconds; Stop: unused
        float seconds{0.0f};        // Stop, SetVolume, SetGroupVolume: the fade
        uint8_t group{0};           // SetGroupVolume
        bool flag{false};           // Pause; SetGroupVolume: a Reset's, to give the group back (HoldGroup / GiveBackGroup) and not to set it
    };
    // The voice a handle made, and what the engine's half last told it.
    struct EngineVoice {
        uint32_t voice{0xFFFFFFFFu};
        float volume{1.0f};
        float pitch{1.0f};
        float pan{0.0f};
        bool positional{false};
        glm::vec3 position{0.0f};
        bool stopping{false};   // a stop with a fade is running: its parameters are no longer touched
    };
    // Whether commands are being queued for an engine. For() turns it on when an engine is attached to the registry
    // (AudioSystem::Attach), and AudioSystem::Update turns it on too (an Update was handed an engine, whether or not anybody attached
    // it); AudioSystem::Detach turns it off and forgets the engine's half, because the voices went with the engine.
    bool QueuesForEngine() const { return m_queue; }
    void SetEngineAttached(bool attached);
    std::vector<Command> TakeCommands();
    std::map<AudioHandle, EngineVoice>& EngineVoices() { return m_engineVoices; }
    // Voices made for entries that a Reset dropped, for an engine that a Reset could not reach (one handed to AudioSystem::Update and never
    // attached to the registry): AudioSystem stops them on its next Update. With an engine attached a Reset stops them itself, at once.
    std::vector<uint32_t> TakeOrphans();
    // A group the ledger has set, as the engine's half knows it (not hashed, not read by a tick): the gain the GAME had when the ledger first set
    // the group, and the gain the ledger set there. A Reset gives the group back to the first, and only while the engine's gain is still the second:
    // a setting the game made since (a volume slider the player moved) is the game's and is not undone. AudioSystem::Update records one as it
    // makes the engine call (HoldGroup) and a Reset, or the Update after one, undoes it (GiveBackGroup).
    void HoldGroup(AudioEngine& engine, uint8_t group, float applied);
    void GiveBackGroup(AudioEngine& engine, uint8_t group);
    size_t QueuedCommandCount() const { return m_commands.size(); }
    uint64_t DroppedCommands() const { return m_droppedCommands; }

private:
    AudioHandle add(const std::string& path, const AudioPlayParams& params, bool positional, const glm::vec3& position);
    Entry* find(AudioHandle handle);
    const Entry* find(AudioHandle handle) const;
    void queue(Command&& command);

    std::vector<Entry> m_entries;   // in handle order, always (handles only increase and Play appends)
    AudioHandle m_next{1};
    float m_groupTarget[AudioGroups::kSlots];
    float m_groupFade[AudioGroups::kSlots];
    bool m_warnedFull{false};
    bool m_warnedQueueFull{false};

    // The engine's half.
    bool m_queue{false};
    std::vector<Command> m_commands;
    std::map<AudioHandle, EngineVoice> m_engineVoices;
    std::vector<uint32_t> m_orphans;
    struct GroupHold {
        bool held{false};
        float before{1.0f};      // the engine's gain for the group before the ledger first set it
        float applied{1.0f};     // the gain the engine was last told for it
    };
    GroupHold m_groupHold[AudioGroups::kSlots];
    uint64_t m_droppedCommands{0};
};

} // namespace Supersonic
