#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/AssetWatcher.hpp"
#include "core/AudioClip.hpp"
#include "core/AudioStream.hpp"
#include "core/AudioTypes.hpp"
#include "core/ResourceLedger.hpp"

namespace Supersonic {

class AudioMixer;

// One sentence for the log at the end of a run, naming what the voice cap did: empty when it did nothing (no one-shot
// was taken from or refused and no loop was silenced), so a game that never meant to meet the cap says so only if it did.
std::string DescribeVoiceCapActivity(const AudioStats& stats);
// The same for what the mixer's last stage cut (card HK17): empty when nothing was over full scale and nothing was not a number.
std::string DescribeClipping(const AudioStats& stats);
// The same for the samples the engine holds whole (card HK19): empty unless they are above one megabyte, so that a game of short effects says nothing.
std::string DescribeResidentClips(const AudioStats& stats);

// How an AudioEngine is built. Every field defaults to what the engine has always
// done, so `AudioEngine engine;` is exactly what it was.
struct AudioEngineOptions {
    // A mixer with NO DEVICE and no thread, pumped by hand (AudioEngine::PumpHeadless). Every voice
    // call works as it does on a machine with a sound card - Play returns a real voice, IsVoicePlaying
    // turns false when a one-shot's last frame has been rendered - and nothing is heard. It is what
    // makes a voice-level check runnable on a machine that has no audio device, and what a hidden
    // capture on a desk somebody is using wants (`--no-audio`). On every platform, Windows included.
    bool headless{false};

    // The headless mixer's output rate. A test that asserts exact frame counts sets it to its clip's
    // rate, so the step is exactly 1.0; a device engine's rate is the device's and this is ignored.
    uint32_t sampleRate{48000};

    // Whether AudioSystem::Update pumps a headless engine by the frame's delta (carrying the fraction
    // of a frame, in a double, so sixty updates of 1/60 s render exactly 48000 frames). A test that
    // wants exact control passes false and calls PumpHeadless itself. Ignored by a device engine.
    bool autoPump{true};

    // The ring of every stream voice of a HEADLESS engine (core/AudioStream.hpp): how much is decoded at a time, how much is held and how much is
    // ready before the voice is heard. A test makes it tiny; a device engine's is always the default.
    AudioStreamConfig stream{};

    // A headless engine decodes its streams where it is pumped, so that a capture is the same every run. True gives it the worker thread a
    // device engine has, which a test of the thread asks for. Ignored by a device engine.
    bool streamWorker{false};
};

// Minimal audio output device.
//
// AudioSystem used to compute a spatial volume and then discard it with
// (void)attenuatedVolume, and CMakeLists linked no audio library at all, so no
// sound was possible under any configuration. This provides a real backend
// (XAudio2 on Windows, ALSA, AAudio, CoreAudio) behind an interface that degrades
// to a documented no-op where there is none, so the rest of the engine does not
// need platform branches. It owns the AudioMixer that sums the voices, and with
// AudioEngineOptions::headless it is that mixer and nothing else.
// The three calls AudioLedger makes on an engine, as an interface. They are virtual for the LINK and not for polymorphism: the ledger is
// reached from the state hash, so it is linked into every program, SupersonicHeadless and the headless suites included, and a call that
// named an AudioEngine member would pull AudioEngine.cpp's object into them with the device backend inside it (ALSA's snd_pcm_* on Linux).
// Those programs must not need libasound (tools/verify-headless-link.sh holds it), and a call made through this class names no symbol of
// that file. An engine that is attached to a registry is the only thing that ever sits behind one.
class AudioVoiceControl {
public:
    virtual ~AudioVoiceControl() = default;
    virtual void Stop(uint32_t voice) = 0;
    virtual float GetGroupGain(uint8_t group) const = 0;
    virtual void SetGroupGain(uint8_t group, float gain, float seconds) = 0;
    // The slot a group is called, or AudioGroups::Invalid (S20: a store that keeps a player's volumes by NAME needs it through this link-safe face). Not
    // pure: an AudioVoiceControl that predates it (every fake in the suites) compiles unchanged and knows no group, so a volume applied to it is
    // skipped and never misapplied to slot 0.
    virtual uint8_t GroupByName(const std::string& /*name*/) const { return AudioGroups::Invalid; }
};

class AudioEngine : public AudioVoiceControl, public ResourceSource {
public:
    // Opaque handle to a playing voice.
    using VoiceId = uint32_t;
    static constexpr VoiceId kInvalidVoice = 0xFFFFFFFFu;

    // Opens the platform's output device, or, with options.headless, builds the mixer with none.
    explicit AudioEngine(const AudioEngineOptions& options = {});
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    // True when a real output device was opened. When false every call below is
    // a safe no-op and the reason is available from GetStatus().
    // A headless engine is available: it has a mixer and no device (GetStatus() says so).
    bool IsAvailable() const { return m_available; }
    const std::string& GetStatus() const { return m_status; }

    bool IsHeadless() const { return m_headless; }
    // True for a headless engine that AudioSystem::Update should pump by the frame's delta.
    bool AutoPumps() const { return m_headless && m_autoPump; }
    uint32_t SampleRate() const;

    // Renders `frames` frames of interleaved stereo float by hand, as a device would pull them: voices
    // advance, one-shots finish, ramps run. `interleavedOut` (frames * 2 floats) receives the output;
    // null renders and discards it. Returns the frames rendered: `frames`, or 0 for an engine that is
    // not headless (a device's thread owns its mixer). Single-threaded and clock-free, so the output
    // is bit-reproducible, and it does not depend on how a run is split into calls - EXCEPT that the voice cap gives a slot a
    // voice freed to a held loop at the end of the block that freed it (AudioMixer::rebalance), so with the cap acting and a loop
    // held, the frame the loop starts coming back is the block's, and a run split differently starts it at a different frame; and
    // a duck rule (SetDuck) is decided once a block, so the frame a duck begins or ends on is the block's too.
    size_t PumpHeadless(size_t frames, float* interleavedOut = nullptr);

    // What AudioSystem::Update's auto-pump does: renders floor(carry + seconds * rate) frames and keeps
    // the fraction (a double) for the next call. 0 for an engine that is not headless, for a delta
    // that is not a positive number, and for one beyond ten seconds, which is clamped.
    size_t PumpHeadlessFor(double seconds);

    // Frames a headless engine has rendered since it was built, by PumpHeadless and the auto-pump alike
    // (what a test reads to hold the carry); 0 for an engine that is not headless.
    uint64_t HeadlessFramesPumped() const { return m_framesPumped; }
    // TEST SEAMS for the stream worker (AudioStreamWorker's), of an engine that has one (AudioEngineOptions::streamWorker).
    void PauseStreamWorkerForTest() { if (usesStreamWorker()) streamWorker().Pause(); }
    void ResumeStreamWorkerForTest() { if (m_streamWorker) m_streamWorker->Resume(); }
    void DrainStreamWorkerForTest() { if (m_streamWorker) m_streamWorker->Drain(); }

    // Loads and caches a clip. Returns nullptr if it could not be decoded.
    const AudioClip* LoadClip(const std::string& path);

    // Registers a clip built IN MEMORY, under a name rather than a path.
    //
    // The whole audio path is keyed by string and LoadClip consults that cache
    // before it touches the filesystem, so a clip registered here plays through
    // Play() exactly as a file does - the name simply never reaches a loader.
    // Give it a shape a real path cannot collide with; the engine does not
    // reserve a prefix and will happily let a game shadow a file.
    //
    // THIS EXISTS BECAUSE A GAME MAY GENERATE ITS SOUND. Wolf Brigade ships no
    // audio files at all: every effect is a `tone` block in a data file that the
    // game synthesises at load. The port reproduces those buffers sample for
    // sample and, until this door, had no way to make a single one audible -
    // every entrance to the mixer took a path.
    //
    // REFUSES TO REPLACE A CLIP THAT HAS A LIVE VOICE, returning nullptr and
    // changing nothing. A voice reads the sample buffer directly, so assigning
    // over it frees memory an audio thread is mid-read of - the same
    // use-after-free UnloadClip's comment describes, and re-registering a
    // re-synthesised tone is exactly when somebody would hit it. Call
    // StopVoicesUsing(name) first, as you would before unloading.
    //
    // "Live" is every voice the mixer still renders: one that plays, a loop the voice cap holds silent, and a one-shot
    // the cap took the place of, which fades out for 128 frames under its replacement with no id anyone can name
    // (a voice that has finished reads nothing). StopVoicesUsing ends that last one, so the call above is enough.
    //
    // An invalid clip is refused rather than cached, which is the opposite of
    // what LoadClip does for a missing file. A file that will not decode is
    // worth remembering so it is not re-opened every frame; a caller handing
    // over an empty buffer has a bug this frame and should be told now.
    const AudioClip* AddClip(const std::string& name, AudioClip clip);

    // Whether a name resolves without touching the filesystem.
    bool HasClip(const std::string& name) const;

    // Starts a voice for a clip. Returns kInvalidVoice on failure.
    VoiceId Play(const std::string& path, bool loop, float volume, float pitch);

    // The same with everything a voice can be started with (pan from its first frame, its group, its priority), and
    // WHY it answered what it did: kInvalidVoice with ClipUnavailable is a fact about the file, with NoDevice a fact
    // about the machine, with Refused a fact about the next few seconds (the voice cap is full). A caller that gives up
    // on a sound reads `status`, never the id. The four-argument form above is this with the other fields at their
    // defaults, except that a LOOPING one takes priority 192.
    VoiceId Play(const std::string& path, const AudioPlayParams& params, AudioPlayStatus* status = nullptr);

    // THE VOICE CAP. At most `maxAudible` voices are heard at once (default 64, clamped to 1..256), and no more than 256
    // exist, silent ones included. A newcomer that finds the audible cap full takes the place of the lowest-ranked
    // voice - lowest priority, then quietest (volume times group times Master), then oldest - if that voice ranks
    // below it, and is otherwise the one left out. A one-shot that loses is gone (a stolen voice is removed; a refused
    // newcomer gets kInvalidVoice and AudioPlayStatus::Refused). A LOOP never dies of it: it becomes a silent voice that
    // keeps its place in the clip, and comes back, best first, when a slot frees. The cap is enforced when a voice is
    // added, so a voice that was silent and is made audible later (a volume, a group) is not taken from, and the audible
    // count can be over the cap for a while; a lower cap takes nothing back from voices that are already playing either. On a
    // tie the oldest voice is the one taken from, and among held loops the best-ranked, then the oldest, comes back first.
    void SetMaxVoices(uint32_t maxAudible);
    AudioStats GetStats() const;
    // GetStats().peakVoices, and it never waits for the audio thread. 0 for an engine with no device.
    uint32_t PeakVoices() const;

    // WHAT THE ENGINE CAN SAY ABOUT ITSELF (S34): the meters, the mix time, the groups, the voices with their clips' names and what the
    // device reports of its stream. A copy; the game thread's, like every other call here. It never waits for the audio thread: while a
    // block is being mixed it answers with the last copy it had, marked `stale`. An engine with no device says only that it has none and
    // why. Nothing in it is read back into the sound, the state hash or a replay.
    AudioDiagnostics Diagnostics() const;
    // TEST SEAM: the mixer, for a test that has to hold a block open to see a stale answer. Null for an engine with no device.
    AudioMixer* MixerForTest();

    // VOLUME GROUPS (S10). Sixteen linear gains kept by the mixer; a voice is heard at its own volume times its
    // group's gain times Master's. Slots 0 to 5 are AudioGroups::Master, Music, Sfx, Ui, Voice and Ambient;
    // DefineGroup names the other ten. Every gain starts at 1.0, so a game that never calls these hears what it
    // always heard. A change ramps over AudioMixer::kRampFrames output frames (the first one an engine makes before
    // anything has been rendered applies at once).
    //
    // The slot called `name` (exact, case sensitive), defining it in the first free one if it is new; AudioGroups::Invalid
    // for an empty name or when all sixteen are taken.
    uint8_t DefineGroup(const std::string& name);
    // The slot called `name`, or AudioGroups::Invalid.
    uint8_t GroupByName(const std::string& name) const override;
    // Linear, clamped to [0, 1]. A NaN and a slot that does not exist change nothing.
    void SetGroupGain(uint8_t group, float gain);
    // The gain a group was set to (not the point a ramp has reached): 1.0 until set, 0 for a slot that does not exist.
    float GetGroupGain(uint8_t group) const override;

    // DUCKING (card HK17): the mixer turns one group down while another is sounding, by itself (see AudioDuckRule and AudioMixer::SetDuck,
    // which says when the decision is made). Up to AudioDuckLimits::kRules rules, one a slot. These are engine settings, not the scene's:
    // a scene load does not clear them. SetDuck is false for a slot or group that does not exist, a NaN depth, and an engine with no device;
    // GetDuck is what is set, or nothing.
    bool SetDuck(uint32_t slot, const AudioDuckRule& rule);
    void ClearDuck(uint32_t slot);
    std::optional<AudioDuckRule> GetDuck(uint32_t slot) const;

    // THE MASTER LIMITER (card HK17; see AudioLimiterSettings). Engine configuration: a scene load keeps it. SetLimiter is false for a NaN
    // and for an engine with no device; GetLimiter is what is set, or the default (off).
    bool SetLimiter(const AudioLimiterSettings& settings);
    AudioLimiterSettings GetLimiter() const;

    void Stop(VoiceId voice) override;

    // Frees every voice that has finished playing by itself. Returns how many.
    //
    // Play() mints a voice per call and, until this existed, only Stop() ever
    // freed one - and the only caller that stops anything is AudioSystem, for
    // voices owned by an AudioSourceComponent. So a game that plays
    // fire-and-forget one-shots, which is what an event-driven sound design IS,
    // accumulated a live backend voice and a map entry per sound for the whole
    // session. On Win32, before the mixer hosted every voice, that was an
    // IXAudio2SourceVoice each, all of them in the XAudio2 graph, all of them
    // finished; now it is a mixer voice and a map entry each.
    //
    // It went unnoticed because nothing in the tree played a sound that way:
    // the engine's own path is components, and the one game in the tree had not
    // wired its audio up yet. The alternative - every game bounding it with a
    // voice pool of its own - is a contract no engine should hand out.
    //
    // A LOOPING voice is never finished, so this leaves one alone. Ids are
    // handed out by a counter that only increases, so a reaped id is never
    // reused and a caller still holding one sees exactly what it would see for
    // a voice that had ended: not playing, and no path.
    std::size_t ReapFinishedVoices();
    void SetVoiceParameters(VoiceId voice, float volume, float pitch, float pan);
    // The cutoff of a voice's low-pass, in output hertz (AudioMixer::SetVoiceLowPass; 0 opens it). Costs nothing when nothing changed. A NaN,
    // and a voice the engine does not hold, are nothing.
    void SetVoiceLowPass(VoiceId voice, float hz);
    // The loop flag, group and priority of a voice that is playing (see AudioMixer::SetVoiceMode: loop and priority at once, a
    // group by a 128-frame crossfade). What AudioSystem::Update calls every frame for a component source, so that editing
    // Looping, Group or Priority in the Inspector reaches the voice that is already playing and not only the next one. Costs
    // nothing when nothing changed. A voice the engine does not know (stopped, reaped, or taken by the voice cap) is nothing.
    void SetVoiceMode(VoiceId voice, bool loop, uint8_t group, uint8_t priority);
    bool IsVoicePlaying(VoiceId voice) const;

    // Every voice that is being heard or held (not finished, not still waiting out its start delay), oldest first: what captions are read from (HU10, core/Captions.hpp).
    // `position` is VoicePositionSeconds and `path` what PathOf says.
    struct PlayingVoice {
        VoiceId voice{kInvalidVoice};
        std::string path;
        double position{0.0};
    };
    std::vector<PlayingVoice> PlayingVoices() const;

    // THE TRANSPORT OF A VOICE (S11): what a game does to a sound after it has started. Each is AudioMixer's call of the same
    // name (see "TRANSPORT" there for what every one means to the sample), and each is nothing for a voice the engine does not
    // hold (stopped, reaped, finished, taken by the cap) and for an engine with no device.
    void PauseVoice(VoiceId voice);
    void ResumeVoice(VoiceId voice);
    bool IsVoicePaused(VoiceId voice) const;
    // Jumps to `seconds` of the CLIP. False for a NaN, a voice that has finished and a voice the engine does not hold.
    bool SeekVoice(VoiceId voice, double seconds);
    // The loop flag of a live voice (and what the engine believes the voice was last told, so that a component source's own
    // SetVoiceMode, which AudioSystem makes every frame, is compared with it and wins on the next frame: a source's component is its
    // authority, a voice a game started itself has none).
    void SetVoiceLoop(VoiceId voice, bool loop);
    void SetVoiceLoopPoints(VoiceId voice, double startSeconds, double endSeconds);
    void FadeVoice(VoiceId voice, float volume, float seconds, FadeShape shape = FadeShape::Linear);
    void StopVoiceWithFade(VoiceId voice, float seconds);
    // Seconds of the clip, -1 for a voice the engine does not hold.
    double VoicePositionSeconds(VoiceId voice) const;
    double VoiceDurationSeconds(VoiceId voice) const;
    // Moves the voices' events (Finished, Looped, FadeDone), oldest first, onto the end of `out`; returns how many. The queue
    // is bounded (AudioVoiceLimits::kEventQueue; a game that never polls keeps the newest and a count, which is by design: nothing in the engine
    // needs the events, and the cost of a full queue is a number) and counts what it dropped in GetStats().eventsDropped. A device's thread decides
    // when a block is rendered, so WHEN an event is here is a fact about the machine: the simulation never reads this (the AudioLedger
    // answers it deterministically).
    size_t PollEvents(std::vector<AudioEvent>& out);

    // GROUP PAUSE. A paused group's voices fade to silence over `fadeSeconds` (a NaN is 20 ms, zero or less is a step) and then FREEZE;
    // Master's pause pauses everything. Resuming ramps back in from where each stopped.
    void SetGroupPaused(uint8_t group, bool paused, float fadeSeconds = 0.02f);
    // Whether the group is paused NOW, whether by SetGroupPaused or by following the simulation (below).
    bool IsGroupPaused(uint8_t group) const;
    // A group's gain over a time: SetGroupGain's ramp, `seconds` long instead of 128 frames (zero, negative and NaN are the usual 128).
    void SetGroupGain(uint8_t group, float gain, float seconds) override;

    // THE SIMULATION'S PAUSE. The app calls this every frame with whether the simulation is stopped (the editor's Pause or Edit; a packaged
    // game is always playing). Every group that FOLLOWS the simulation is paused while it is, on top of whatever SetGroupPaused asked
    // (a group is paused when either wants it). Music, Ui and Master do not follow by default (a pause menu has music and clicks);
    // Sfx, Voice, Ambient and every group a game defines do. A repeated call with the same value does nothing.
    void SetSimulationPaused(bool paused);
    bool IsSimulationPaused() const { return m_simulationPaused; }
    void SetGroupPausesWithSimulation(uint8_t group, bool follows);
    bool GroupPausesWithSimulation(uint8_t group) const;

    // What a voice is actually reading, or empty for one that is not playing.
    //
    // Not the same question as "what does its source name", and the difference
    // is the whole reason this map exists: a component's soundFile can be
    // changed while its voice goes on reading the file it was started from.
    const std::string& PathOf(VoiceId voice) const;

    // Stops every voice reading this clip and returns their ids, so whoever is
    // holding those handles can forget them.
    //
    // This is the ONLY safe way to make a clip droppable. A voice reads the
    // clip's sample buffer directly: the mixer keeps a const AudioClip* whose
    // contract is written down as "the clip must outlive the voice", and reads
    // it from the audio thread. An erase while something is playing is a read
    // of freed memory on that thread, which is a crash with no stack anyone can
    // read. (Before S10 the Windows path handed XAudio2 clip->pcm.data() with
    // the same hazard.)
    //
    // It also ends, at once, the voices of this clip that the voice cap took the place of and that are still fading out
    // (up to 128 frames). Nobody holds their ids - Play forgot them when they were taken - so they are not in the list
    // it returns, and without this they were read after the clip was freed.
    std::vector<VoiceId> StopVoicesUsing(const std::string& path);

    // Drops a cached clip so the next Play re-reads it from disk.
    //
    // ONLY safe once StopVoicesUsing has returned for the same path (a voice the cap took the place of is the engine's to
    // end, and it is ended here too, whichever of the two calls comes first). Erase is
    // deliberate rather than assigning a freshly-loaded clip over the old one:
    // assignment frees the sample buffer just the same, so it would be the same
    // use-after-free with the danger hidden one level further down.
    //
    // It also clears a cached FAILURE, which is the point of doing this at all
    // for a file somebody has just fixed.
    bool UnloadClip(const std::string& path);

    // ---- WHAT IS RESIDENT (HU13, core/ResourceLedger.hpp) ----
    // The whole clips held, one entry each, a clip's name its key. Only one read from a file that no voice is playing is evictable: what a game made
    // (AddClip) has no file to read again. Evicting drops the samples and keeps the length the simulation was told (AudioClipInfo), and the next play
    // reads it WHOLE again, so a voice starts and ends exactly as it would have. Never a stream's: a stream holds no whole clip.
    void ReportResources(std::vector<ResourceEntry>& out) const override;
    bool EvictResource(const ResourceEntry& entry) override;
    void TouchResource(const ResourceEntry& entry) override;

private:
    struct Impl;

    // Per-backend. Play and Stop above wrap these so the voice-to-path map is
    // maintained in ONE place - a backend that has to remember to do it itself
    // is a backend that will forget, and the symptom is a use-after-free on an
    // audio thread rather than anything that points at the omission.
    VoiceId playImpl(const std::string& path, const AudioPlayParams& params, AudioPlayStatus& status);
    void stopImpl(VoiceId voice);

    // What each live voice is reading. Keyed by voice rather than by path
    // because one clip can have many voices, and because the component that
    // started a voice may since have been pointed at a different file - its
    // soundFile is not evidence of what the voice is actually reading.
    //
    // Also what the voice was last told about its loop flag, group and priority, so that SetVoiceMode, which AudioSystem calls
    // for every live source every frame, reaches the mixer (and its mutex) only when one of the three changed.
    struct VoiceRecord {
        std::string path;
        bool loop{false};
        uint8_t group{AudioGroups::Sfx};
        uint8_t priority{128};
        float lowPassHz{0.0f};   // the cutoff it was last told (HK18), for SetVoiceLowPass as SetVoiceMode has it for the rest
    };
    std::unordered_map<VoiceId, VoiceRecord> m_voicePaths;
    std::string m_noPath;

    // The names of slots 6 and up; slots 0 to 5 are AudioGroups' own.
    std::vector<std::string> m_userGroups;

    // THE GROUP PAUSE, as the engine decided it: what SetGroupPaused asked, whether a group follows the simulation, and whether the
    // simulation is stopped. The mixer is told the OR of them.
    bool m_groupPaused[AudioGroups::kSlots] = {};
    bool m_groupFollowsSimulation[AudioGroups::kSlots] = {false, false, true, false, true, true, true, true, true, true, true, true, true, true, true, true};
    bool m_simulationPaused{false};
    void applyGroupPause(uint8_t group, float fadeSeconds);

    // What Diagnostics last answered, handed out again (marked stale) while a block is being mixed, and the mixer's copy it is made from,
    // kept so that the room for its rows is made once (S34).
    mutable AudioMixerSnapshot m_snapshot;
    // The clips held, added to the mixer's own numbers (AudioStats::clipCount, clipBytes).
    void addClipTotals(AudioStats& stats) const;
    mutable AudioDiagnostics m_lastDiagnostics;

    // What the backend knows of its stream (S34): defined by each backend beside its Impl.
    void streamHealth(AudioStreamHealth& health) const;

    // Builds the device-less mixer of a headless engine. Called first by every backend's constructor.
    void initHeadless(const AudioEngineOptions& options);

    // ---- STREAM VOICES (HK19) ----
    // The stream for `path`, or null when it is played whole instead (said in the log when a stream was wanted and cannot be made).
    std::shared_ptr<AudioStreamSource> openStream(const std::string& path);
    bool canStream() const { return m_mixer != nullptr; }
    // Tops up every stream's ring, as a worker would, on the pumping thread.
    void fillStreams();
    void dropEndedStreams();
    // The streams that have a voice (the mixer holds each too, and lets go on its own thread; the last reference is always this one), and the
    // length each file was measured at, so that only its first play walks it.
    std::vector<std::shared_ptr<AudioStreamSource>> m_streams;
    std::unordered_map<std::string, std::pair<AssetStat, AudioLength>> m_streamLengths;
    AudioStreamConfig m_streamConfig;
    bool m_streamWorkerAsked{false};
    bool usesStreamWorker() const { return !m_headless || m_streamWorkerAsked; }
    AudioStreamWorker& streamWorker();

    bool m_available{false};
    std::string m_status{"not initialised"};
    std::unordered_map<std::string, AudioClip> m_clips;
    // HU13: what a game made (AddClip), which is never evicted; what was evicted, so that the next play reads it whole again and never streams it; and when each
    // clip was last loaded, played or named (ResourceLedger::NextUseStamp).
    std::unordered_set<std::string> m_madeClips;
    std::unordered_set<std::string> m_evictedClips;
    std::unordered_map<std::string, uint64_t> m_clipUses;

    // THE ONE PLACE VOICES LIVE, on every platform. Made once the device has said what rate it runs at (or
    // what channel count, on Windows), or at once for a headless engine; null for an engine with no device.
    // Declared before m_impl so the device, whose thread or callback reads the mixer, is gone before the
    // mixer is.
    std::unique_ptr<AudioMixer> m_mixer;

    // At the end of a run, one line in the log if the voice cap did anything (declared after the mixer so it is
    // destroyed first, while the mixer can still be asked).
    struct CapReporter {
        const AudioEngine* engine;
        ~CapReporter();
    } m_capReporter{this};

    bool m_headless{false};
    bool m_autoPump{true};
    double m_pumpCarry{0.0};
    uint64_t m_framesPumped{0};
    std::vector<float> m_pumpScratch;
    // Made with the first stream of an engine that uses one. Declared after the mixer, so it is joined before the mixer is gone.
    std::unique_ptr<AudioStreamWorker> m_streamWorker;

    std::unique_ptr<Impl> m_impl;
};

} // namespace Supersonic
