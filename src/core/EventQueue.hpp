#pragma once

#include <entt/entt.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace Supersonic {

// Signals between the parts of a game: one place for "the door was opened" to go from the code that
// opened it to the code that cares, with a delivery order that depends on nothing the emitters did.
//
// THE THREE RULES, each of which has a way of going wrong that no replay shows until it does.
//
// 1. ONE TICK LATER. An event emitted during tick T is delivered during tick T+1 - to native layers and
//    to scripts alike - and to nothing in tick T. (T+1 is the next tick that is not HELD: a world hold
//    skips every script, so a held tick delivers nothing and the event waits for the first tick after the
//    hold. See BeginTick.) Handing it to the scripts that run AFTER the emitter
//    in the same tick would make what they see depend on which script ran first, and the order scripts
//    run in is the order their components were added in, which a world restored from a file does not
//    share with the live one it was saved from. The price is a tick of delay.
//
// 2. A TOTAL DELIVERY ORDER. The events of a tick are delivered sorted ascending by
//    (source, target, kind, name, the bit patterns of value[0..3]), and never in the order they were
//    emitted. Sorting by source alone - the first design - leaves two events from one source in
//    emission order, and emission takes the source as an argument, so two scripts (or a layer and a
//    script) can emit with the same one; their order is then the order they ran in. A key over the
//    whole record has no ties that can be seen: two events that compare equal are byte for byte the
//    same. The price is that emission order is not preserved: an author who needs a sequence puts a
//    counter in value[0].
//
// 3. ONLY INSIDE A TICK. Emit is legal between BeginTick and EndTick: native OnFixedUpdate, scripts and
//    the commands a tick applies. From anything else it is REFUSED - it returns false, counts, and logs
//    once per tick boundary (BeginTick re-arms the line, so in the app that is at most once per frame,
//    and a frame that ran no tick adds no second one). The reason is the defect behind script ABI versions 11 to 13: OnUpdate and the UI
//    pass run once per FRAME, so an event emitted from one would sit in `pending`, which the state hash
//    reads at the top of the next tick, and WHICH tick delivered it would depend on the frame rate.
//    A source that lives in the frame (audio finished, a UI value changed, an animation event) latches
//    per tick and emits from the tick, as UIInput latches clicks (UIInput::BeginTickClicks).
//
// WHERE IT LIVES. In the registry's context, created on first use, so a registry that never emits
// carries nothing. SimulationDriver::Simulate (the tick, HU17 C3; it was SupersonicApp::Run's) makes two calls: BeginTick once per tick
// immediately after the tick's input is settled (RecordingSession::Step) and before physics, and EndTick after the script pass's queued
// commands are applied. A suite can construct the driver (tests/test_simdriver.cpp holds the tick's order, and `testATickRunsItsStepsInTheAppsOrder`
// the queue's two edges); the functions are tested directly, and tools/verify-replay.sh on assets/scenes/SignalDemo.scene runs the real ones.
//
// WHAT THE QUEUE HOLDS. Raw stable ids (core/EntityIds.hpp), never the script ABI's tokens. A token
// carries the scene generation, which differs between an editor session with an undo history and a
// fresh process, so one type holding both would be one slip from a token reaching the hash and a replay
// that stops reproducing. Ids become tokens only at the ABI boundary (ScriptEngine, `at`). The record is
// 40 bytes and has no padding.
//
// THE HASH. What is PENDING - emitted in the last tick, not yet delivered - is state: it is hashed at
// the top of the next tick, which is where the checkpoint is taken (StateHash.cpp folds it, one mixed
// value per event added into a sum and a count, so emission order is not state). What is delivered is
// not pending and is not hashed. The synthesized SCENE_LOADED is derived from the scene generation and is
// neither. A scene replacement (a load, an undo or redo restore, Stop) clears the queue.
//
// WHAT EMITS. A script (the ABI's emit), a native layer (this header), and ONE thing the engine does by
// itself: a script's queued destroy of an entity that has an id emits ENTITY_DESTROYED, named by the id of
// the entity that is gone. A native registry.destroy() and registry.clear() emit nothing (clear would
// flood the queue with every entity of the old scene), and neither does a destroy applied outside a tick.
namespace EventQueue {

// What an event is. The numbers are the script ABI's (ScriptPluginApi.h, SUPERSONIC_EVENT_*) and are
// never renumbered; later cards append theirs.
enum Kind : uint32_t {
    kUser = 0,
    kEntityDestroyed = 1,
    kSceneLoaded = 2,
    kUiValueChanged = 3,   // (S14; script ABI 14.11): a toggle or a slider changed value on the tick before
};

// At most this many events are accepted in one tick; the rest are dropped, counted and logged once for
// the tick. A bound on a runaway emitter, not a budget: it is meant never to be reached. NOTE the one
// determinism hazard of reaching it: WHICH events are kept is the oldest 4096 in emission order, and
// emission order across scripts depends on the order they ran in. Dropped() reports it. The engine's own
// share does not have the hazard: a script's queued destroys emit ENTITY_DESTROYED in id order, after
// every author's emit of the tick, so what survives of them is the lowest ids whatever order the
// scripts queued the destroys in.
inline constexpr std::size_t kMaxPerTick = 4096;

struct Event {
    uint32_t kind{kUser};
    uint32_t name{0};      // NameId of the event's name; 0 for the engine's own kinds
    uint64_t source{0};    // stable entity id, 0 for none
    uint64_t target{0};    // stable entity id, 0 for none
    float value[4]{0.0f, 0.0f, 0.0f, 0.0f};
};
static_assert(sizeof(Event) == 40, "the queue's record is 40 bytes with no padding");

// Queues an event, to be delivered next tick. True when it was accepted. False, counted in Dropped(),
// when the call was made outside a tick (and logged once per tick boundary) or when the tick's queue is
// full (logged once per tick). Creates the queue in the registry's context on first use.
bool Emit(entt::registry& registry, const Event& event);

// What this tick was delivered: the events emitted in the previous tick, sorted by the total key, with a
// SCENE_LOADED in front when the scene was replaced since the last tick that looked. Empty outside a
// tick (EndTick clears it), so a per-frame layer reads nothing, and during a held tick (BeginTick).
const std::vector<Event>& Current(const entt::registry& registry);

// What has been emitted and not yet delivered, in emission order. The state hash reads this; a test
// reads it to see what a refused or a cleared Emit left.
const std::vector<Event>& Pending(const entt::registry& registry);

// Starts a tick: moves pending to current, sorted by the total key; prepends one SCENE_LOADED when the
// scene generation (SceneGeneration, core/EntityIds.hpp) is not the one last delivered; marks the tick
// as running so Emit is legal. Called once per tick, after the tick's input is settled and before
// anything simulates. A BeginTick that follows a BeginTick with no EndTick between starts over.
//
// `held` is TimeControl::TickPlan::held: a tick under a WORLD HOLD. It delivers NOTHING (Current is empty
// for the layers that tick under the hold) and leaves what is pending where it is, so the first tick after
// the hold delivers it, to layers and scripts alike, as rule 1 says. The reason is that a held tick skips
// every script: a tick that delivered and then cleared would have shown the events to the layers alone and
// thrown them away before any script could read them, and a script that emitted "boss_dead" and asked
// for a hold in the same tick - the natural pairing - would never be heard. Emit stays legal, so a layer
// may signal during a hold; what it emits joins what waits, and is delivered with it. Pending is hashed as
// ever, so a replay holds the carried events to the same account. The bound (kMaxPerTick) is then per
// delivery rather than per tick across a hold: what waits and what is emitted meanwhile share it.
void BeginTick(entt::registry& registry, bool held = false);

// Ends it: clears current and marks the tick as over, so Emit is refused until the next BeginTick.
void EndTick(entt::registry& registry);

// Whether a tick is running, as BeginTick and EndTick bracket it.
bool InTick(const entt::registry& registry);

// Whether the next tick that delivers would put a SCENE_LOADED in front for the registry's current scene (a checkpoint carries it, core/RuntimeState.hpp).
bool SceneLoadedOwed(const entt::registry& registry);

// A checkpoint's queue, put back between ticks: `pending` in its emission order, and the registry's current scene marked as announced unless `sceneLoadedOwed`.
void Restore(entt::registry& registry, std::vector<Event> pending, bool sceneLoadedOwed);

// Forgets pending and current, and nothing else (the count of what was dropped and the scene
// generation last delivered stay: the next BeginTick still announces the scene). Called by the scene
// loader after it clears the registry, so an event emitted about a world that is gone is not
// delivered into the one that replaced it.
void Clear(entt::registry& registry);

// The id of an event name: the 32-bit FNV-1a of its UTF-8 bytes. The script ABI's nameId.
uint32_t NameId(std::string_view name);

// How many events were refused or dropped, over the registry's life: an emit outside a tick, and an emit
// past the bound. A game that prints this at exit finds a frame-origin source that forgot to latch.
uint64_t Dropped(const entt::registry& registry);

} // namespace EventQueue

} // namespace Supersonic
