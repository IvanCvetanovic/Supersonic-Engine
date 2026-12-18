#pragma once

// What a running tween is, as data. The behaviour is in core/TweenSystem.hpp.
//
// RUNTIME ONLY, and on purpose: a tween is something a script or a layer STARTED, not something a scene authored,
// so it is not in the codec, not in a prefab, not in the editor's undo and not in the Play snapshot. A Stop or a scene
// load discards every one, which is what a script that started it would expect: the script runs again and starts it
// again. What it IS is state a tick writes and the next tick reads, so it is in the state hash (core/StateHash.cpp)
// - but only for an entity that has a TweenComponent, so a scene that never tweens hashes exactly as it did.

#include <cstdint>
#include <string>
#include <vector>

namespace Supersonic {

// What a tween writes, on the entity that owns the component. The numbers are the script ABI's (14.12).
enum class TweenTarget : uint8_t {
    Position = 0,     // TransformComponent::position, 3 values
    Rotation = 1,     // TransformComponent::rotation, Euler radians, 3 values
    Scale = 2,        // TransformComponent::scale, 3 values
    MaterialTint = 3, // MaterialComponent::albedoColor, 4 values (r, g, b, a)
    OrthoHeight = 4,  // CameraComponent::orthoHeight, 1 value
    StateValue = 5,   // the ScriptComponent::state entry named by `name`, 1 value
};
constexpr uint32_t kTweenTargetCount = 6;

enum class TweenLoop : uint8_t {
    Once = 0,     // runs to `to`, finishes
    Loop = 1,     // runs from..to, jumps back, never finishes
    PingPong = 2, // from..to..from, never finishes
};
constexpr uint32_t kTweenLoopCount = 3;

struct Tween {
    uint32_t id{0}; // unique among the tweens the entity holds, from 1; the count restarts when the component is removed (its last tween gone), so an id is not unique for the entity's life
    TweenTarget target{TweenTarget::Position};
    uint32_t easing{0}; // Easing::Kind
    TweenLoop loop{TweenLoop::Once};
    float from[4]{0.0f, 0.0f, 0.0f, 0.0f};
    float to[4]{0.0f, 0.0f, 0.0f, 0.0f};
    float duration{1.0f}; // seconds of simulation time
    // Simulation seconds into the run, accumulated one tick at a time. For Loop it is kept in [0, duration) and
    // for PingPong in [0, 2 * duration): the position in the cycle, not the age.
    float elapsed{0.0f};
    // True from the tick the run completed (Once only) until the next tick's update that RUNS this entity removes it.
    // A script or layer running after the tween step of THAT tick sees it; no later tick does, unless the entity is
    // switched off (the step skips an inactive entity, finished tweens included), when it stays visible until the
    // first tick after the entity is switched on.
    bool finished{false};
    std::string name; // StateValue's entry
};

// At most this many tweens run on one entity (a Start past it is refused). A tween per channel (position, scale,
// tint, a few state values) is the use; a runaway script is not.
constexpr size_t kMaxTweensPerEntity = 16;

struct TweenComponent {
    std::vector<Tween> tweens;
    uint32_t nextId{1};
};

} // namespace Supersonic
