#pragma once

// The glue from an animation event to a sound or an effect (S27): an event whose NAME starts with `cue:` or `fx:` is
// turned into a cue played or an effect made, and no other event is touched. A game that authors no such name pays one
// prefix compare per event and nothing else; a game that authors none at all pays nothing (the lists are empty, or absent).
//
//   cue:<path>   a sound cue (core/SoundCue.hpp; the path of a `.cue` file): the cue chooses a clip, a volume and a pitch and the
//                sound is played from where the event fired.
//   fx:<path>    an effect (core/Effects.hpp; the path of a prefab): made at the position of the entity the event fired on.
//
// TWO CLOCKS, AND WHAT EACH MAY DO (core/AnimationEvents.hpp has the lists).
//   A SPRITE event is a function of hashed state, read on the tick that produced it (the `sprites` step: DispatchSprite is its
//   last statement). So it may start either:
//     fx:   queues a spawn through ScriptEngine's PendingCommands, as a script's playEffect does, and the effect is made in the
//           `commands` step of the SAME tick. The entity is simulation state; the id it takes (a reservation) and its
//           lifetime script are in the hash, and are the same in every run and every replay of the same recording.
//     cue:  pushes a request onto PresentationCueQueue, which AudioSystem drains on the frame. The request carries the TICK as its
//           counter, the entity's stable key and the position. It never enters AudioLedger (the ledger is the simulation's own
//           shadow of the sounds a tick SCRIPT started, and is folded into the hash while it is active): a sound started from a
//           sprite frame is a reaction to hashed state, heard, and nothing the tick can branch on.
//   A SKELETAL event is frame-clock state (AnimationSystem::Advance runs once a frame on the world's delta, outside the hash and
//   the recording; the number of frames a machine draws depends on the machine):
//     cue:  goes through the same queue, with the audio system's FRAME count as its counter (the request is marked, and the
//           drain fills it in).
//     fx:   is REFUSED, with one log line for the run: an entity made from frame state would make the state hash a function of
//           the frame rate. A game that wants a puff on a footstep makes it from simulation state, in a tick (a script, or a layer's
//           OnFixedUpdate: OnUpdate is the frame's half and would make it on a tick that depends on the frame rate), or authors the footstep
//           as a sprite event.
//
// The queue is presentation: bounded (kMaxPresentationCues; what a full queue refuses is counted), in no hash and no recording,
// and filled the same with or without an audio device, so the simulation does not branch on there being one. A headless run
// fills it to its bound and refuses the rest, which costs nothing.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

namespace Supersonic {

inline constexpr std::string_view kCueEventPrefix = "cue:";
inline constexpr std::string_view kEffectEventPrefix = "fx:";

// The most requests the queue holds between two drains. A scene that fills it has a cue firing on thousands of sprites a tick.
inline constexpr size_t kMaxPresentationCues = 256;

struct PresentationCueRequest {
    std::string cue;               // the path of the `.cue` file (the event's name with its prefix removed)
    glm::vec3 position{0.0f};      // where it is heard from, in world space, as of the event
    uint64_t counter{0};           // the tick a sprite event fired on; unused when `frameCounter` is set
    uint64_t key{0};               // RandomService::EntitySalt of the entity the event fired on
    bool frameCounter{false};      // a skeletal event: the counter is the audio system's frame count at the drain
};

// What the audio system started for one request: for a test, the statistics and a reader who wants to know what was heard. `volume` and `pan` are
// what the voice was given (the cue's draw, and the distance from the listener); `counter` is the one the variation was drawn for.
struct PresentationCuePlayed {
    std::string clip;
    uint32_t voice{0};
    float volume{0.0f};
    float pitch{1.0f};
    float pan{0.0f};
    uint64_t counter{0};
};

// In the registry's context, made by the first request or refusal; presentation only.
struct PresentationCueQueue {
    std::vector<PresentationCueRequest> requests;
    std::vector<PresentationCuePlayed> played;   // what the last drain started, in order; replaced by each drain

    uint32_t dropped{0};            // cumulative: requests a full queue refused
    uint32_t refusedEffects{0};     // cumulative: skeletal `fx:` events refused
    bool warnedSkeletalEffect{false};

    static PresentationCueQueue& For(entt::registry& registry);
    static PresentationCueQueue* Find(entt::registry& registry);
};

namespace AnimationFeedback {

enum class Kind : uint8_t { None, Cue, Effect };

struct Named {
    Kind kind{Kind::None};
    std::string_view path;   // the name after its prefix; empty for None
};

// What an event name asks for. PURE. The prefix is exact (lowercase, at the start, no space) and must be followed by at least one
// character: "cue:", "fx:", "Cue:x", " cue:x" and every name with no prefix are None.
Named Classify(std::string_view eventName);

// The tick's pass over the SPRITE list (AnimationEvents::sprite), after the flipbooks and the tweens have stepped, in the `sprites`
// step. `tick` is the clock's tick number. For each flipbook-frame event with a prefix: `fx:` queues an effect spawn at the entity's
// position (ScriptEngine::QueueEffect: the cap of 256 spawns a tick is shared with scripts', and a refusal is logged once), `cue:`
// pushes a request. Does nothing, and makes nothing, when the list is empty or absent or no name has a prefix.
void DispatchSprite(entt::registry& registry, uint64_t tick);

// The frame's pass over the SKELETAL list (AnimationEvents::skeletal), after AnimationSystem::Advance: `cue:` requests are pushed
// (heard on the next audio update), `fx:` is refused. Does nothing when the list is empty or absent or no name has a prefix.
void DispatchSkeletal(entt::registry& registry);

} // namespace AnimationFeedback

} // namespace Supersonic
