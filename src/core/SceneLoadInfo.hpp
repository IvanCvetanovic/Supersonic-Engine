#pragma once

#include <cstdint>
#include <string>

namespace Supersonic {

// How a deferred load treats what is already in the registry (card S19).
//
//   Replace  the scene is cleared and the file's entities are loaded: every load there ever was, and the default of every
//            call that does not ask for another.
//   Switch   the entities that carry PersistOnLoadComponent (and everything that hangs from one) stay; every other entity is
//            destroyed and the file's entities are loaded beside them. Only a scene manager's load can ask for it: Stop, Undo,
//            Redo, New and Play restore a whole world and always clear everything.
enum class LoadMode { Replace, Switch };

// Which additive scene an entity belongs to (card X4, core/SceneMembership.hpp). 0 is the PRIMARY scene: the one a Replace or a Switch loads, which owns the world's
// settings, and which carries no SceneMember at all. An additive scene is loaded under an id the caller chooses, 1 and up.
using SceneId = uint32_t;
inline constexpr SceneId kPrimaryScene = 0;

// What the last SUCCESSFUL scene load was, published in the registry's context beside SceneGeneration by SceneManager::ApplyPending
// (card S19, step 1). One notification of a replaced scene exists and stays the one: EngineLayer::OnSceneChanged, driven by
// SceneGeneration through LayerStack::SyncScene. This is what a layer reads inside it to learn WHICH replacement it was told about.
//
// `generation` is the SceneGeneration the load produced. SceneGeneration is also bumped by an undo, a redo and Stop, which publish no
// info, so a layer compares: `info->generation == SceneGeneration.value` means the replacement it was told about was this load, and
// anything else means the world was restored and the info is the one of an older load.
//
// Published on SUCCESS only. A load that fails leaves the open scene and the previous info as they were (the failure is
// SceneManager::LastLoadFailed()), so a struct that exists always describes a load that happened: there is no `ok` field.
//
// In no hash and in no file: it records what the process did, as SceneGeneration does.
struct SceneLoadInfo {
    std::string from;                  // the scene path that was open when the load was applied
    std::string to;                    // the scene path that is open now (SceneManager::kDefaultScene for a New scene)
    LoadMode mode{LoadMode::Replace};
    bool isNew{false};                 // a RequestNew, which loads an empty scene
    uint64_t generation{0};            // SceneGeneration::value after this load
    std::string message;               // the load's own message ("Loaded 18 entities from ...", "New scene.")
    // A save slot restored through SceneManager::RequestRestore (card S20, round 2): the world came from a slot's snapshot and not from a scene file. `mode` is Replace (a slot
    // holds every entity it had, the persistent ones included, so a Switch would restore each of those twice) and `to` is the scene the slot said was open ("" when it said none:
    // then it is the scene that was). `slot` is the label the restore was given, `saves/autosave.sav` by SaveGame::Restore: a path relative to the user-data folder and never a
    // machine's, which is what a recording writes where a scene's path goes. False and empty for every other load.
    bool isRestore{false};
    std::string slot;
};

} // namespace Supersonic
