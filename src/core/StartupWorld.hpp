#pragma once

#include "core/SceneSerializer.hpp"

#include <entt/entity/fwd.hpp>

#include <string>

namespace Supersonic {

class PlayMode;
class SceneManager;

// What LoadStartupWorld did, for a caller that wants to know. The app does not: it ignores all of it, as it always did, and carries on.
struct StartupWorldResult {
    // False when the call did nothing at all, because the run is neither a game nor was given a --scene (the editor's own start, which sits in Edit
    // mode over the demo scene it built). Then `loaded` and `started` are what a SerializationResult is by default and mean nothing.
    bool attempted{false};

    // What the load said. A game with no startup scene (its world comes from a layer, which is a legitimate shape and not a misconfiguration) loads
    // nothing and reports a success whose message says so; a scene that could not be read reports a failure, and the app, which logged
    // "Falling back to the built-in scene.", went on to Play whatever the registry held.
    SerializationResult loaded{};

    // What PlayMode::Play said: its failure is a world that could not be snapshotted, and the app logged it and carried on.
    SerializationResult started{};
};

// THE START OF A WORLD, as the app's constructor made it and as a host with no window makes it (HU17, C5: moved word for word out of the
// constructor, so that the second caller is the first caller's text and not a retyped copy of about forty statements that would drift).
//
// For a game, or when a --scene was given (`hasSceneOrIsGame`): load `startupScene` into the registry if one is named, log what the load said, announce
// a fall back for a failure and tell the scene manager which scene is open for a success (so that Save does not write the open scene over the default
// scene's file), and then go straight into Play, which numbers whatever has no id (EntityIds::AssignAll) and takes the snapshot Stop restores. A game
// has no edit mode to be in, and without Play nothing would move, no script would run and no sound would play.
//
// WHAT THE CALLER MUST HAVE DONE FIRST, and the order is a determinism property and not a convenience: `EntityIds::Attach(registry)`, because it decides
// how the load numbers entities and how the state hash seeds them (for a scene file that carries no ids, such as MainScene, checkpoint 0 of its pinned
// replay moves if the two are swapped; a file that carries ids, such as TimeStutter, RandomWalk and SignalDemo, puts the registry in use by itself), and, where the
// layers read them, the two context pointers the driver publishes (SimulationDriver::PublishContext). The recording session is set up AFTER this call:
// it pins the tick length and the run's seed from a replay file before any layer attaches, and reads the world this call left.
//
// The answers are returned and the app ignores them. A host that cannot sit in a world that failed to load turns a failure into a refusal.
StartupWorldResult LoadStartupWorld(entt::registry& registry, SceneManager& sceneManager, PlayMode& playMode,
                                    const std::string& startupScene, bool hasSceneOrIsGame);

} // namespace Supersonic
