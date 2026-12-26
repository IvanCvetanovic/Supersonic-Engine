#pragma once

#include <functional>
#include <string>

namespace Supersonic {

class AssetWatcher;

// What the engine does when the asset watcher says a file changed on disk, split from the owners it does it to (S31).
//
// The callback was a lambda in the middle of SupersonicApp's constructor, over eight owners (the three GPU registries, the material and animation
// libraries, the audio engine, the hull cache and the prefab cache), and nothing tested WHICH of them a given file reaches: a texture, a mesh, a sound, a
// .material and an HDRI were all sent to every owner and each owner ignored what was not its own. Five times in this engine's history an owner was added to
// the list late or not at all, and the failure is silent (the file changes and nothing on screen does).
//
// So the list is a seam: `Targets` is one virtual per owner, each answering whether it held anything under the path (every default says "nothing here", so
// a fake overrides only what it checks), and `Dispatch` is the order they are asked in and the one rule that is not "ask all of them" (a `.meta`).
// SupersonicApp implements `Targets` over the real owners; tests implement it with fakes that record the calls.
namespace AssetReload {

class Targets {
public:
    virtual ~Targets() = default;

    // An editor panel that has the file open (the input map's): it decides whether to reload or to keep its own edits.
    virtual void NotifyEditor(const std::string& path) { (void)path; }
    // The TextureRegistry, keyed by the file's path.
    virtual bool InvalidateTexture(const std::string& path) { (void)path; return false; }
    // The MeshRegistry, keyed as it keys a file: "file:" + path.
    virtual bool InvalidateMesh(const std::string& key) { (void)key; return false; }
    // The UIImageStore, keyed by the file's path.
    virtual bool InvalidateUIImage(const std::string& path) { (void)path; return false; }
    // The renderer's environment probes: a slot holding this HDRI is read again by the next frame.
    virtual bool InvalidateEnvironment(const std::string& path) { (void)path; return false; }
    // The material library: a cached .material is read again in place, keeping its id.
    virtual bool ReloadMaterial(const std::string& path) { (void)path; return false; }
    // The animation library: the rigs and clips of a model file.
    virtual bool ReloadAnimation(const std::string& path) { (void)path; return false; }
    // The audio engine: a voice reading the clip is stopped and the clip is read again.
    virtual bool ReloadAudio(const std::string& path) { (void)path; return false; }
    // The convex hull cache: the shape built from a model file.
    virtual bool InvalidateHull(const std::string& path) { (void)path; return false; }
    // The heightfield cache (S25): the picture decoded from a heightmap file and every grid built from it, read again by the next step that asks.
    virtual bool InvalidateHeightmap(const std::string& path) { (void)path; return false; }
    // The mesh collider cache (HP11): the triangles built from a model file, built again by the next step that asks.
    virtual bool InvalidateMeshCollider(const std::string& path) { (void)path; return false; }
    // The animation graph library (HP13): a graph is parsed again, and one that no longer parses keeps what it had.
    virtual bool ReloadAnimationGraph(const std::string& path) { (void)path; return false; }
    // The ragdoll library (HP8): a definition is read again, and one that no longer loads keeps what it had.
    virtual bool ReloadRagdoll(const std::string& path) { (void)path; return false; }
    // A data asset a game has read (HU16, core/DataAssetRegistry.hpp) is read again in place.
    virtual bool ReloadData(const std::string& path) { (void)path; return false; }
    // A weapon's own surface table (WeaponFeedbackComponent::surfaceTable), which the effects world keeps: it is read again by the next hit.
    virtual bool ReloadSurfaceTable(const std::string& path) { (void)path; return false; }
    // The prefab serializer's parse cache, whole.
    virtual void ClearPrefabCache() {}
};

struct Outcome {
    bool reloaded{false};   // some owner held something under the path (what the log line "changed on disk; reloading." is for)
};

// The `.meta` beside an asset: the asset's own bytes did not change, so the only owners that can be stale are the two that read the sidecar when they load a
// picture. True for "x.png.meta", false for "x.png" and for ".meta" alone.
bool IsMetaPath(const std::string& path);

// Tells every owner a path may concern, in this order: editor, texture, mesh, UI image, environment, material, animation, audio, hull, heightmap, mesh collider, animation graph, ragdoll, data, weapon surface tables, then the prefab cache.
// A `.meta` path tells only the texture and the UI image, of the asset it sits beside, and nobody else (not the editor, and not the prefab cache). Every owner
// is asked whatever the others answered: an `||` here would be a reload that stopped at the first owner to say yes.
Outcome Dispatch(const std::string& path, Targets& targets);

// What the editor's Texture Import panel is given to call after it rewrote a picture's `.meta`: `reload` (the engine's reload of the picture), and then the
// watcher is told that sidecar's new state is the engine's own, so the next look at it does not read the write back as somebody else's edit and reload
// the picture a second time. The sidecar is watched in the editor (S31), which is what makes this the engine's to say.
using ReloadFunction = std::function<void(const std::string&)>;
ReloadFunction AfterTheEnginesOwnMetaWrite(AssetWatcher& watcher, ReloadFunction reload);

} // namespace AssetReload

// What the editor does when the file of the scene it has open changes on disk.
enum class OpenSceneChange {
    Ignore,              // not the open scene's file
    Reload,              // the open scene is clean and the editor is editing: read it again
    KeptBecauseEdited,   // the open scene has unsaved edits: keep them and say the file changed
    KeptBecausePlaying,  // the editor is playing the scene: leave it alone and say so
};

// Pure. Paths compare after AssetDatabase::NormalisePath, so "./a\\b.scene" and "a/b.scene" are one file. A playing editor is never reloaded under its
// player, whether or not the scene was edited; an empty current path (an untitled scene) is nobody's file.
OpenSceneChange DecideOpenSceneChange(const std::string& changedPath, const std::string& currentPath, bool dirty, bool playing);

// What is said about an open-scene answer: the log line, and the editor's status line. Pure. The status line is EMPTY for a scene that is playing: the line takes a
// row of the viewport's layout, and the viewport's rectangle is recorded every tick and read by scenes that follow the view, so a line written at a wall-clock moment
// (a file saved in another program) would make two live runs of one scene differ. The answer for a playing scene is the log's alone.
struct OpenSceneAnnouncement {
    std::string log;              // always said; empty only for Ignore
    bool warn{false};             // the log line is a warning (the scene was NOT reloaded)
    std::string statusLine;       // the editor's status line; empty when the answer must not touch it
    bool statusIsError{false};
};
OpenSceneAnnouncement AnnounceOpenSceneChange(OpenSceneChange change, const std::string& openPath);

} // namespace Supersonic
