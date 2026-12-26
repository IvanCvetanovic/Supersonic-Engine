#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include <entt/entt.hpp>

namespace Supersonic {

class AssetWatcher;

// Every asset path a scene holds, in ONE table (S31).
//
// There used to be three hand-written lists of them, and each had drifted from the others: the sweep that told the asset watcher what to watch (no gloss
// map, no probe HDRI), the repointer that follows a rename (no probe HDRI), and the scene codec (which this does not touch). A field added to a component
// was added to whichever of them its author remembered, and the miss was silent: a watcher that never fires and a rename that leaves a checkerboard say
// nothing. So the list is written once, here, as an X-macro that generates BOTH the rows (what the lint and a caller read) and the code that visits the
// field, which means a row cannot name a field the visitor does not reach and a visit cannot reach a field that has no row. And the lint
// (FindDrift) reads the component headers themselves, so a new path member that nobody listed fails a suite instead of failing a user.
//
// None of it runs in the tick: it reads the registry's components and writes (the mutable visit) only what a rename moved.

// What a path IS, which is what decides who has to be told when its file changes and what a prefetch has to call.
enum class AssetKind {
    Mesh,          // a model file, read by the MeshRegistry under the key "file:" + path
    Hull,          // a model file a hull collider is built from (ConvexHullCache), not a mesh anybody draws
    Heightmap,     // a heightmap file (.png, .r16, .raw) a heightfield collider reads its surface from (HeightfieldCache, S25), not a picture anybody draws
    Texture,       // a picture read by the TextureRegistry
    UIImage,       // a picture read by the UIImageStore (the HUD's, one RGBA8 UNORM level)
    Material,      // a .material asset (MaterialLibrary)
    Audio,         // a sound clip
    SoundCue,      // a .cue file (SoundCueLibrary), whose clips are the derived row
    Environment,   // a Radiance .hdr read by the renderer's environment probes
    SurfaceShader, // a compiled fragment shader (.spv) a material names (MaterialComponent::surfaceShaderPath, HK9), read by the renderer
    CollisionMesh, // a model file a triangle-mesh collider is built from (MeshColliderCache, HP11), not a mesh anybody draws
    AnimationGraph, // a .animgraph file (AnimationGraphLibrary, HP13)
    Ragdoll,        // a ragdoll definition (RagdollLibrary, HP8)
    SurfaceTable,   // a .surfaces file a weapon's hits read (WeaponFeedbackComponent::surfaceTable, HP9, HP14)
};

// Standard: watched by default. Bulk: a path a game names in the hundreds (an overlay, one sprite's own baked light), watched only when the game says so
// (GameManifest::assetWatchOverlays), because a watched path is a look every interval for ever.
enum class AssetTier { Standard, Bulk };

// How RenderSystem acquires a texture, which is the other half of the registry's key ("srgb:" or "data:" before the path): Color is decoded as colour when
// the render settings decode colour, Data never is. None for everything that is not read by the TextureRegistry.
enum class TextureSpace { None, Color, Data };

const char* AssetKindName(AssetKind kind);

struct AssetRefRow {
    const char* component;        // "MaterialComponent"; "EnvironmentSettings" for the registry's context
    const char* field;            // the expression as written on the component: "albedoTexturePath", "skin.normal"
    const char* declaredStruct;   // the struct a header declares the member in ("UIStateSkin" for skin.*); "" for a derived row
    const char* declaredField;    // the member's name there
    AssetKind kind;
    AssetTier tier;
    TextureSpace space;
    bool derived;                 // read out of another asset (a cue's clips): watched and fetched, never rewritten
    bool context;                 // in the registry's context, not on an entity
};

// One path of one entity, for the length of the call it is handed to. Only non-empty paths are visited.
struct AssetRef {
    const AssetRefRow& row;
    entt::entity entity;          // entt::null for a context row
    const std::string& path;
};

// The same, writable: what a rename rewrites. Never a derived row.
struct AssetRefEdit {
    const AssetRefRow& row;
    entt::entity entity;
    std::string& path;
};

struct AssetRefOptions {
    bool bulk{false};      // include the Bulk tier
    bool derived{false};   // include the paths read out of other assets (a cue's clips)
};

// A path with where it came from, kept: what Collect returns.
struct CollectedAssetRef {
    std::string path;
    const AssetRefRow* row{nullptr};
    entt::entity entity{entt::null};
};

namespace AssetRefs {

// Every row, in the order the visits run: the components' fields, then the context's, then the derived rows.
std::span<const AssetRefRow> Table();

// Calls `fn` for every non-empty path of the scene the options ask for. Not for a path that is not one: a `std::string` that names no file is the table's
// business (the lint), not this function's.
void ForEach(entt::registry& registry, const std::function<void(const AssetRef&)>& fn, const AssetRefOptions& options = {});

// The rewriting visit: every non-empty path of every row but the derived ones, the Bulk tier included, because a renamed overlay has to follow too.
void ForEachMutable(entt::registry& registry, const std::function<void(AssetRefEdit&)>& fn);

// ForEach into a list. This is what a prefetch calls (X4): `Collect(stagingRegistry, {.bulk = true, .derived = true})` names every path the scene's components and
// settings hold, once per field, with its kind and its colour space, so the cache key a load will use is known without loading anything. It needs no renderer and no
// watcher. It does NOT name what a file holds that is itself an asset: the textures and the `.bin` buffers a glTF refers to (the paths are in the loaded model, `MeshMaterial::albedoTexturePath` and its
// two siblings, filled by `GltfLoader`; each section re-resolves them through the texture registry when its generation moves), and the paths a game's manifest names (`startupScene`, `inputMap`, `fontTable`).
// A prefetch that wants those reads them from the loaded model and the manifest, and the table has no row for them (a derived row would need the glTF library in the
// registry's context, as the cue library is).
std::vector<CollectedAssetRef> Collect(entt::registry& registry, const AssetRefOptions& options = {});

struct WatchPolicy {
    bool bulk{false};   // watch the Bulk tier (GameManifest::assetWatchOverlays)
    bool meta{false};   // also watch the `.meta` sidecar of every picture (the editor: a game ships none it reads)
};

// Tells `watcher` about every path of the scene (the cue's clips included): what the frame's sweep did by hand. Returns how many paths it named, not how
// many were new (Watch of a known path is a hash lookup).
size_t WatchAll(entt::registry& registry, AssetWatcher& watcher, const WatchPolicy& policy);

// What the frame's watch sweep keys on besides its own clock (S31, X4): whether the world's set of named files changed all at once since the frame last looked, so that the new ones are watched this
// frame and not up to eight frames later (AssetSweepPacer).
struct SweepSignal {
    uint64_t generation{0};   // SceneGeneration as last seen: a primary load, Play's Stop, an undo, a restore
    uint64_t operations{0};   // LoadedScenes::operations as last seen: an additive load or unload, which bumps no generation by design (SceneMembership.hpp)
    // True once for each change of either.
    bool Moved(const entt::registry& registry);
};

// ---- The lint ---------------------------------------------------------------------------------------------------------------------------------------

// A header's name (for the message) and its text.
struct HeaderText {
    std::string name;
    std::string text;
};

// A member that looks like an asset path and is not one, with the reason it is not.
struct AssetRefExemption {
    const char* declaredStruct;
    const char* declaredField;
    const char* reason;
};

std::span<const AssetRefExemption> Exemptions();

// Reads the headers for every data member of a string-like type (a `std::string`, `std::string_view`, `std::filesystem::path`, `const char*` or `char[N]`, an alias of
// one made by `using` or `typedef` in the headers given, or a standard container or `std::optional` of one; several declarators of one statement are each a member; not a
// static, not in a function) whose name ends in path, file, texture, image, hdri, cue, clip, sound, mesh, material, prefab, scene, atlas or sheet in any letter case
// (or the plural of one), or that sits in `UIStateSkin` (whose members are named for the state they draw), and answers one line for each that is neither a row nor an
// exemption. Also answers a line for each row and each exemption that names a member no header declares, so a rename cannot leave the table pointing at nothing.
// Empty when they agree.
//
// It is a TEXT SCAN and not a parser (the review pass of S31 widened it from the shapes a first reader saw: several names in one declaration, the optional and the
// array, `string_view` and `const char*`, aliases, attributes and `alignas` on a member or a struct, a `//` or a `"` inside a literal, a multi-line `#define`, an
// anonymous union or struct). What it does NOT see: a member declared by a macro, a member whose type is a template parameter or an alias made in a header it was not
// given, a struct whose name sits behind an export macro, and any path held by something that is not a string at all (an id that names a file). The headers it is
// given are the caller's choice: test_assetwatcher gives it every header that defines a `...Component` (and fails when one is missing from its list), and so a
// component declared in a header nobody listed is a hole; a path a component holds that is not a member (read out of another asset, as the cue's clips are, or out of
// a glTF's own images) is the table's derived rows or no row, and the lint cannot say.
std::vector<std::string> FindDrift(const std::vector<HeaderText>& headers);
std::vector<std::string> FindDrift(const std::vector<HeaderText>& headers, std::span<const AssetRefRow> rows,
                                   std::span<const AssetRefExemption> exemptions);

} // namespace AssetRefs

} // namespace Supersonic
