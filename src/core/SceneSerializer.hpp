#pragma once

#include <string>

#include <entt/entt.hpp>

#include "core/SceneLoadInfo.hpp"

namespace Supersonic {

namespace RuntimeState {
struct Block;
}

namespace Json {
class Value;
}

// Both operations report what happened so the editor can surface it. The old
// bool return was discarded at every call site, so a failed save was invisible
// to anyone not watching the console.
struct SerializationResult {
    bool ok{false};
    std::string message;
};

class SceneSerializer {
public:
    static SerializationResult Serialize(entt::registry& registry, const std::string& filepath);
    static SerializationResult Deserialize(entt::registry& registry, const std::string& filepath, LoadMode mode = LoadMode::Replace);

    // In-memory variants, used by Play/Stop to snapshot and restore the scene
    // without touching the disk. Same format, so a snapshot is just a scene
    // file that never gets written.
    static std::string SerializeToString(entt::registry& registry);

    // The same scene, with every float written at the digits that read back as the
    // SAME float (nine), where SerializeToString writes the stream's default six.
    //
    // For the editor's Play snapshot and its undo history, which are text the
    // editor writes and reads back inside one run. At six digits a position of
    // 1234.5678 came back from Play then Stop as 1234.57, for every entity, and
    // every undo rounded every transform it restored: "Stop restores the scene as
    // it was" was not true, and a smaller edit than the sixth digit was not seen
    // as a change. A scene FILE keeps its six: that is what is on disk, what a
    // game's byte-exact baselines hold, and what a person reads, so
    // SerializeToString and Serialize are untouched and this is a separate call.
    static std::string SerializeSnapshot(entt::registry& registry);

    // `restoreGlobals` is whether the snapshot's "Globals" block (core/GlobalState.hpp) is the truth about the store: with it, a text
    // that has the block puts those entries back and a text that has none EMPTIES the store, which is how Stop forgets what a play
    // session set and an undo step forgets what came after it. Without it the store is left as it is: the New scene, which loads text
    // that is no snapshot of anything and must not take a game's score with it.
    static SerializationResult DeserializeFromString(entt::registry& registry, const std::string& text, bool restoreGlobals = true);

    // The same, from a document already parsed (card S20, round 2: a save slot's snapshot arrives as a tree, and writing it out as text to read it back would be a second parse of the
    // largest thing in the file). DeserializeFromString is a parse and a call to this, so the two cannot differ: what is read, in what order, and what a refusal leaves untouched are
    // one function's. `source` names the document in the message ("Loaded 18 entities from <source>."; "snapshot" is what the text form has always said). The version of `root` is NOT
    // checked or migrated here, as DeserializeFromString never did: a caller that holds a file runs AssetVersion::Migrate first (SaveGame does).
    // `runtime` is a save slot's checkpoint block (core/RuntimeState.hpp): the entities are made under the handles they had, and none is given an id it did not have.
    static SerializationResult DeserializeSnapshot(entt::registry& registry, const Json::Value& root, bool restoreGlobals = true, const std::string& source = "snapshot",
                                                   const RuntimeState::Block* runtime = nullptr);

    // ADDITIVE LOAD (card X4, core/SceneMembership.hpp): the file's entities are created BESIDE the ones that exist, each with SceneMember{sceneId}, and nothing else of the world is
    // touched: no clear, no world settings (Physics, Environment, Rendering), no clock, no event queue, no SceneGeneration bump, no SceneLoadInfo. Everything is checked before the
    // registry is: a file that is missing, does not parse, is structurally invalid or is too new, a sceneId of 0 and a sceneId that is already loaded are each refused with a sentence and
    // leave the registry as it was, byte for byte. Ids: a file that carries ids keeps each unless a live entity holds it or an entity still names it, in which case the entity is
    // renumbered and the file's own references follow; Parent and JointConnectedBody resolve inside the file alone.
    static SerializationResult DeserializeAdditive(entt::registry& registry, const std::string& filepath, SceneId sceneId);

    // The same, from text (what a test loads, and what DeserializeAdditive reads the file into). `source` is the name the messages use.
    static SerializationResult DeserializeAdditiveFromString(entt::registry& registry, const std::string& text, SceneId sceneId, const std::string& source);
};

} // namespace Supersonic
