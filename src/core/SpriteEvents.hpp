#pragma once

// Sprite events and `finished` (S18): which authored cells a flipbook entered this tick, without touching how it advances.
//
// SpriteAnimationSystem::Advance is not edited and does not know this exists (Magic Portals depends on its every bit, and
// test_sprite's "every rate advances as it always did" stays unedited). A separate pass runs BEFORE it, inside the same
// tick step, from the sprite's state as the previous tick left it: `Step` is Advance's loop again on a COPY, recording each
// cell it enters instead of keeping only the last. The state it reads is exactly what the hash holds (frame, carried time,
// playing), so the events are a pure function of hashed state and the tick, which is what lets a replay produce them from a
// checkpoint with nothing recorded. test_sprite proves the copy ends where Advance ends, bit for bit, over a dense sweep of
// rates, steps, run lengths and loop modes; the cells entered are held against an arithmetic oracle that shares no code.
//
// WHEN AN EVENT FIRES. When a flipbook step ENTERS the cell the event names: so an event on cell 0 of a looping run fires
// each time it comes round to the start and not when the run begins, and one on the last cell fires on the step that
// arrives. A frame count of 1 is a still: it enters nothing. An animation that is not playing, has no rate or no cells
// advances nothing and enters nothing, exactly as Advance does.
//
// `Finished` is the tick a non-looping run stopped on its last cell (it was playing and now is not), as an entry, and also
// a stateless read (IsFinished) that stays true for as long as the run stands there.

#include "core/AnimationEvents.hpp"
#include "core/Components.hpp"

#include <entt/entt.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace Supersonic {

// Authored, per entity, beside a SpriteAnimationComponent: which cells of the run name an event. `frame` is counted from
// the run's first frame, as SpriteAnimationComponent::frame is. Several events may share a cell; they fire in list order.
// Serialised (scene key "SpriteEvents", written only when non-empty), copied by prefabs, undo and duplicate with the entity.
struct SpriteEventKey {
    uint32_t frame{0};
    std::string name;
};

struct SpriteEventsComponent {
    std::vector<SpriteEventKey> events;
};

// The most keys a scene may give one entity (the reader drops the rest).
constexpr size_t kMaxSpriteEventKeys = 256;

namespace SpriteEvents {

// One tick of a flipbook, from `before`, as Advance takes it with the same early-outs and the same step budget.
struct Step {
    SpriteAnimationComponent after;  // what Advance leaves (only meaningful when !truncated)
    std::vector<uint32_t> entered;   // each cell entered, in order (at most the step budget)
    bool finished{false};            // playing before, a non-looping run stopped on its last cell now
    bool truncated{false};           // the step budget ran out: Advance finishes the rest in closed form, events for it are not produced
};
void Advance(const SpriteAnimationComponent& before, float fixedDelta, Step& out);

// A non-looping run that is stopped on its last cell, of more than one: the state a script reads after the fact.
bool IsFinished(const SpriteAnimationComponent& sprite);

// The tick's pass: clears the sprite list and, for every active entity that has both components, appends the events of
// this tick's step (the cells it enters that a key names, then SpriteFinished if the run stopped). Call it BEFORE
// SpriteAnimationSystem::Update, with the same step. Creates the registry's AnimationEvents only when an entity has a track,
// and does nothing at all when none does.
void Collect(entt::registry& registry, float fixedDelta);

// Empties the sprite list (a tick that did not run the sprites: the world is held and nothing happened).
void Clear(entt::registry& registry);

} // namespace SpriteEvents

} // namespace Supersonic
