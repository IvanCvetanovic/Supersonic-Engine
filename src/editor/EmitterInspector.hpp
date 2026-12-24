#pragma once

#include "core/Components.hpp"

#include <entt/entt.hpp>

#include <string>

namespace Supersonic {

class AnimationLibrary;

// The Particle Emitter section of the inspector (X6, step 5), and the Edit-mode preview that makes its Play button show something.
//
// Drawing is in its own file so that InspectorPanel.cpp, which every card edits, takes a three-line call. Everything it writes is an
// authored field of the component (the scene snapshot the undo history compares sees it) or a call of the emitter's play control
// (runtime state that no snapshot, hash or recording holds).
namespace EmitterInspector {

// Every authored field of `emitter`, a burst list, and a preview row (Play, Pause, Stop, Clear, Burst and the live count). Must be called
// inside an ImGui window. Returns true when an AUTHORED field changed this frame; the play controls are not an edit and do not count.
// The ranges are floors against what the system cannot take (a negative rate, a zero cap), not ceilings: Emit Rate and Lifetime are no
// longer held to 1..100 and 0.1..10.
bool Draw(ParticleEmitterComponent& emitter);

// The line under the preview row: the play state, how many particles are alive and how long the run has been going ("Playing  -  12 live  -
// 0.50 s into the run"). A function of the emitter's runtime fields and nothing else, so a suite can read it without reading pixels.
std::string StatusLine(const ParticleEmitterComponent& emitter);

// The bounds Draw gives its widgets, so a test can hold the inspector to what the system can take without reading a widget.
inline constexpr float kEmitRateFloor = 0.0f;
inline constexpr float kLifetimeFloor = 0.0f;

// Advances the SELECTED emitter's preview in Edit mode, by the UI's frame delta, through `ParticleSystem::Preview` (an update that
// never starts an idle emitter). One of these lives in the editor layer.
//
// What it does, once per UI frame:
//  - not editing (Play has begun, or is paused): the previewed emitter is ended. `PlayMode::Play` has already reset every emitter; this
//    covers the frames in between and a resume;
//  - the selection moved, the entity was destroyed or lost its emitter, or the registry was replaced: the emitter that WAS previewed is
//    ended (back to a fresh component: Idle, no particles, nothing counted), if it is still there;
//  - the selected emitter has anything to preview (a run in progress, a pending burst, or particles still alive) and is stepped.
// An emitter nobody started is never stepped: Idle with nothing pending and nothing live costs one branch.
class EmitterPreview {
public:
    // With the library, an emitter on a socket previews at the joint, as it spawns in Play (HK2).
    void Drive(entt::registry& registry, entt::entity selected, bool editing, float deltaTime, const AnimationLibrary* library = nullptr);

    // Ends the preview of whatever it was previewing. Safe on a stale handle.
    void End(entt::registry& registry);

    entt::entity Previewed() const { return m_previewed; }

private:
    entt::entity m_previewed{entt::null};
};

} // namespace EmitterInspector

} // namespace Supersonic
