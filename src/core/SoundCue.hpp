#pragma once

// A sound cue (S27): a named group of clips that sounds a little different each time. A `.cue` file is JSON:
//
//   { "Version": 1, "Mode": "NoRepeat",
//     "Clips": [ { "Path": "assets/audio/step_a.wav", "Weight": 2 }, "assets/audio/step_b.wav" ],
//     "Volume": [0.8, 1.0], "Pitch": [0.95, 1.05], "Cooldown": 0.08 }
//
// Mode is Random (a weighted draw, independent each time), Shuffle (every clip once, in an order that changes each round,
// the first of a round never the last of the one before) or NoRepeat (a weighted draw that never takes the clip just
// played). A bare string is a clip of weight 1. Volume and Pitch are a number or [min, max]: the sound's multiplier on the
// source's own volume and pitch, drawn from the range; Cooldown is the seconds after a sound during which the cue plays
// nothing again (a footstep cue under fifty feet).
//
// SoundCue::Resolve is a PURE function of the cue, the cue's memory and a request: what plays, how loud, at what pitch. The
// variation is PresentationRandom's (core/PresentationRandom.hpp): a stateless draw keyed by the cue, the counter, the
// caller and the ordinal, never a simulation stream. Three modes need memory of what the cue did last (the clip just played,
// how many plays) and Cooldown needs a time: that is SoundCueHistory, PRESENTATION state like a voice, outside the state
// hash and outside a recording, which is why a cue is for what is heard and never for what is decided.

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include <entt/entt.hpp>

namespace Supersonic {

enum class SoundCueMode : uint8_t { Random, Shuffle, NoRepeat };

struct SoundCueClip {
    std::string path;
    float weight{1.0f};
};

// What a cue remembers between sounds. `last` is the index of the clip just played (-1 before the first) and `plays` how many
// the cue has made: NoRepeat reads the first, Shuffle the second; `lastAt` is when (the histories' own clock) for Cooldown.
struct SoundCueHistory {
    uint64_t plays{0};
    int32_t last{-1};
    double lastAt{0.0};
};

// One sound asked of a cue.
struct SoundCueRequest {
    uint64_t counter{0};   // the tick (a sprite event's route) or the audio system's frame count (a skeletal event's and an AudioSource's) the sound was asked for
    uint64_t key{0};       // the caller: RandomService::EntitySalt of the entity that made it
    uint64_t ordinal{0};   // the caller's n-th sound of this cue (so two in one tick differ)
    double now{0.0};       // seconds, on any clock that only grows: what Cooldown compares
};

enum class SoundCueOutcome : uint8_t {
    Play,       // `clip`, `volume` and `pitch` say what to play
    Empty,      // the cue has no clip that can play (none, or every weight 0): nothing, and nothing in the history
    Cooldown,   // the cue sounded less than Cooldown seconds ago: nothing, and nothing in the history
};

struct SoundCueResult {
    SoundCueOutcome outcome{SoundCueOutcome::Empty};
    int clip{-1};          // an index into SoundCue::clips
    float volume{1.0f};    // a multiplier on the source's volume
    float pitch{1.0f};     // a multiplier on the source's pitch
    bool Plays() const { return outcome == SoundCueOutcome::Play; }
};

struct SoundCue {
    static constexpr int kVersion = 1;
    static constexpr size_t kMaxClips = 256;
    // What the mixer can do (AudioMixer: volume [0, 1], pitch [0.5, 2]): a range outside it is clamped when the cue is read, so
    // what is authored is what is heard.
    static constexpr float kMaxVolume = 1.0f;
    static constexpr float kMinPitch = 0.5f;
    static constexpr float kMaxPitch = 2.0f;
    static constexpr float kMaxCooldown = 3600.0f;
    // A clip's weight is read in 1/1024 units (RandomService-free integer arithmetic), at most 1024.0 of them.
    static constexpr uint32_t kWeightUnit = 1024;
    static constexpr uint32_t kMaxWeightUnits = 1u << 20;

    SoundCueMode mode{SoundCueMode::Random};
    std::vector<SoundCueClip> clips;
    float volumeMin{1.0f};
    float volumeMax{1.0f};
    float pitchMin{1.0f};
    float pitchMax{1.0f};
    float cooldown{0.0f};
    // The cue's key in the presentation stream: RandomService::NameKey of the path it was read from.
    uint64_t id{0};

    // Reads `text` as a cue. `path` is the name the cue is known by (it becomes `id`). False, with `error` set, for text that
    // is not JSON or not an object, a Version other than 1, an unknown Mode, no clip, more than kMaxClips, a clip with no Path,
    // or a Volume, Pitch or Cooldown that is not a number (or a pair of them). Numbers out of range are clamped, a reversed
    // pair is turned round, and a weight of zero or less is a clip that never plays (a weight that is not a number is refused).
    static bool Parse(const std::string& text, const std::string& path, SoundCue& out, std::string& error);

    // A weight in integer units: 0 for anything that is not a positive number, floor(weight * 1024 + 0.5) otherwise, at most
    // kMaxWeightUnits. A clip of 0 units is never chosen.
    static uint32_t WeightUnits(float weight);

    // What sounds for `request`, and the history advanced by it. PURE but for that history (plays, last and lastAt, and only on a
    // Play); a NaN `request.now` reads as 0. The order is: a cue with nothing that can play is Empty; one that sounded less than
    // `cooldown` seconds ago is Cooldown; otherwise the mode picks a clip (draw 0), the volume (draw 1) and the pitch (draw 2).
    //   Random    the weighted draw.
    //   NoRepeat  the weighted draw over every clip but `history.last`, when two or more can play.
    //   Shuffle   the cue's `plays`-th sound is slot (plays % k) of round (plays / k) of the k clips that can play, each round an
    //             order made by sorting the clips on a hash of (cue, round, clip): the whole of it a function of `plays`, so it
    //             needs no bag stored. A round never begins with the clip the one before it ended on (for k >= 3 the first two
    //             swap; for k = 2 the two simply alternate). Weights only tell 0 from not 0 here: a shuffle plays each once.
    SoundCueResult Resolve(SoundCueHistory& history, const SoundCueRequest& request) const;
};

// The cues read so far, by path. Lives in the registry's context (SoundCueLibrary::For), and is presentation: dropping it only
// means a cue is read again. A cue that is missing or does not parse is remembered as such (and logged once), so a source that
// names it is not retried every frame; Forget makes the next Acquire read the file again (an edited cue, the asset watcher's).
class SoundCueLibrary {
public:
    static SoundCueLibrary& For(entt::registry& registry);
    static SoundCueLibrary* Find(entt::registry& registry);

    // The cue at `path`, read on first use; nullptr when it cannot be had. The pointer is good until the next Forget or Clear.
    const SoundCue* Acquire(const std::string& path);
    // Reads `text` as the cue at `path` without touching the disk (a cue made in memory, a test).
    const SoundCue* Insert(const std::string& path, const std::string& text);

    void Forget(const std::string& path);
    void Clear();
    size_t Count() const { return m_slots.size(); }

private:
    struct Slot {
        SoundCue cue;
        bool ok{false};
    };
    std::unordered_map<std::string, Slot> m_slots;
};

// The memory of every cue, and the clock Cooldown reads. One per registry, made when the first cue source starts a sound.
struct SoundCueHistories {
    double now{0.0};   // presentation seconds: the sum of the frames' deltas the audio system has seen
    uint64_t frames{0};   // presentation frames: how many updates the audio system has made since the histories began (the variation's counter)
    std::unordered_map<uint64_t, SoundCueHistory> byCue;
    static SoundCueHistories& For(entt::registry& registry);
    static SoundCueHistories* Find(entt::registry& registry);
};

} // namespace Supersonic
