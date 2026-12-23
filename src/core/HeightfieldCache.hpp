#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

#include <entt/entt.hpp>

#include "core/Heightfield.hpp"
#include "core/HeightmapImage.hpp"

namespace Supersonic {

struct HeightfieldColliderComponent;

// Built heightfields, kept per registry and keyed by the numbers that describe
// one.
//
// The standard terrain is 4096 sines and the fixed step runs several times a
// frame, so rebuilding the grid per step would be by a wide margin the most
// expensive thing in the solver - for a surface that never changes. Keyed by
// the DESCRIPTOR rather than by entity, so a scene laid out from fifty
// identical terrain tiles holds one grid rather than fifty.
//
// A collider that names a SOURCE (S25: a heightmap file) is keyed by the file
// as well, and the decoded picture is kept once per file in a second map, shared
// by every scale and thickness the file is used at: decoding a 2049 x 2049 PNG
// is the expensive thing and multiplying it by a scale is not, so dragging the
// Height Scale slider re-makes a grid and never re-reads the file.
//
// It lives in the registry's context next to PhysicsSettings, and for the same
// reason: the systems here are stateless free functions over a registry, and a
// file-static cache would outlive the scene that filled it and hand the next
// one somebody else's hills.
class HeightfieldCache {
public:
    // Null when the descriptor cannot make a grid - a width below two, a
    // thickness that is not a number, a source that is not a readable heightmap.
    // The failure is CACHED against the same key, so a broken collider costs one
    // rejected build rather than one per step forever, and a file that cannot be
    // read is said ONCE in the log (category "HeightfieldCache"), with the file's
    // name and why.
    //
    // The returned pointer stays valid until the next Trim or Invalidate:
    // std::map leaves its values where it put them, so every later Get in the
    // same step - and there is one per terrain entity - leaves earlier answers
    // exactly where they were.
    const Heightfield* Get(const HeightfieldColliderComponent& collider);

    // Drops the picture decoded from one file and every grid built from it, so the
    // next Get reads the file again. Returns how many entries went (pictures and
    // grids). A path that decoded to nothing is still worth dropping: a failure is
    // cached, so a file that could not be read stays a cached failure until
    // somebody fixes it - and fixing it, or creating it, is exactly the event the
    // asset watcher reports (AssetReload::Targets::InvalidateHeightmap).
    //
    // Safe from the asset-watcher callback for the reason Trim is safe at the top
    // of a step: both invalidate every pointer Get has handed out, and both run
    // between steps rather than part way through a gather. A path is compared as
    // written (the collider's own string), the way the hull cache's is.
    size_t Invalidate(const std::string& path);

    // The same grid Get would hand out, for a READER that keeps nothing: the mesh sync (which asks on every frame the editor draws) and any other code that wants to look at a
    // collider's heights and has no step to Trim after it. A grid the cache holds is returned as it is; one it does not is made on the spot into one scratch grid and kept
    // NOWHERE, so the cache is not a byte bigger for having been asked. Use the pointer before asking again: the scratch grid is overwritten by the next Read that has to make
    // one, and a held grid is the solver's to drop at its next Trim. The refusals are Get's (the file's one sentence, CheckNumbers').
    //
    // Why a second way in rather than Get: nothing Trims in edit mode (the solver's step is not running), so everything a frame
    // of the editor Gets stays, and each distinct Height Scale a slider passes through is a distinct grid. A 513 x 513 map measured 301 MB after 300 frames of a drag, and a
    // 1025 x 1025 one is 4 MB a frame. A reader that does not keep what it makes cannot do that.
    const Heightfield* Read(const HeightfieldColliderComponent& collider);

    // The debug view's way in (core/DebugDraw.cpp), which looks at every terrain once a frame and must not be a step of the solver's: a grid the cache holds is returned as it
    // is, its recency untouched, and one it does not is made into a set of the view's own, so that showing a terrain nothing else is using (edit mode, where no step runs) does
    // not rebuild it every frame. The set has a recency of its own, advanced by TrimViews and by nothing else, under the same caps as the solver's grids, so a Height Scale that
    // is dragged does not grow it.
    //
    // Use the pointer before asking again. A grid the solver holds is the solver's: valid until its next Trim or an Invalidate, as Get's is, and View does not make it last
    // longer. A grid of the view's own is valid until the next TrimViews or Invalidate, or until a View of the same collider finds the solver holding it.
    const Heightfield* View(const HeightfieldColliderComponent& collider);

    // One pass of the debug view begins (EmitColliders, or the Collider tool's EmitColliderOf): past the caps (kMaxFields, kMaxFieldBytes) the grids of the view's set that
    // neither of the two passes before looked at go, and past kMaxImages pictures those nobody at all asked for since the pass before last (the solver, the state hash, a
    // reader or the view). Two passes, because a frame of the editor can have both. The solver's grids and its recency are not touched.
    void TrimViews();

    // Called at the TOP of a step, before any pointer has been handed out, and
    // that is the whole of why it is a separate method rather than a check inside
    // Get. Clearing invalidates every pointer the map has ever returned; doing it
    // part way through a gather would leave the terrains collected so far pointing
    // at freed grids, which is a crash that needs more than thirty-two distinct
    // terrains in one scene to reproduce and would therefore never be seen until
    // it was.
    //
    // Grids: once the map holds kMaxFields of them or more, or more than kMaxFieldBytes
    // of heights (a 2049 x 2049 grid is 16.8 MB, and a slider writes a new scale every
    // frame it moves), the ones the step before did NOT ask for go and the ones it did
    // stay. (The first rule was "drop the lot", which a scene that really asks for more
    // than the budget on every step paid for by building every grid it asked for again
    // on every step: eight distinct 2049 x 2049 terrains are 128.1 MiB, a single map past
    // 5,792 x 5,792 is over it alone, and a grid that size takes about 160 ms.) So the
    // budget is a ceiling for what nobody asks for and not a limit on what a scene needs:
    // a scene whose working set is over it is over it, and is told nothing but its frame
    // time. "The step before" is the span between this Trim and the one before it, whoever
    // called it (the solver's step, a query batch): a grid any of them asked for in it
    // stays. (The debug view is no such step: it has View and TrimViews.) Pictures: kept until there are more than kMaxImages, and then
    // only the ones the previous step asked for are kept (the hull cache's rule): a decode
    // is the expensive thing, and a scene that really uses more than that keeps them.
    void Trim();

    // False when the collider's Height Scale or Thickness is not a finite number, which no grid can be built from. It is the one refusal with no key to cache against (a NaN
    // compares false with itself, so it could never be found again), so the cache remembers instead the files it has SAID it for: a sourced collider gets one sentence naming the
    // file and the number, once, and again only if the number was fixed and broke again. A procedural terrain is refused without a word, as it always was. `Get` asks it first;
    // the inspector's summary asks it too, so what it shows and what the solver does agree.
    bool CheckNumbers(const HeightfieldColliderComponent& collider);

    // The registry's cache, created on first use.
    static HeightfieldCache& For(entt::registry& registry);

    // What the STATE HASH reads of a collider's source (core/StateHash.cpp): whether
    // it names one, whether the file decoded, and the content hash of what it
    // decoded to. A pure function of the file (and of a raw file's size), never of
    // what happens to be resident: it decodes through the cache when the picture is
    // not there, so a world hashed cold and the same world hashed warm fold the same
    // bits, and a recording made after a scene reload agrees with its replay in a
    // fresh process at tick 0.
    //
    // It takes the registry by const reference because the hash does, and creates
    // the cache in the registry's context when there is none yet (a const_cast, here
    // and nowhere else): the context is a cache and holds nothing the hash reads
    // as state, and the alternative, a decode on every call that a cold cache
    // forced, would read a 2049 x 2049 file twice at the start of every run.
    struct SourceDigest {
        bool sourced{false};         // the collider names a file at all
        bool ok{false};              // and it decoded
        uint64_t contentHash{0};     // HeightmapImage::contentHash of what it decoded to, 0 when it did not
        uint32_t width{0};           // the picture's size when it decoded, 0 when it did not (a raw file's is the collider's, a PNG says its own)
        uint32_t depth{0};
    };
    static SourceDigest DigestOf(const entt::registry& registry, const HeightfieldColliderComponent& collider);

    // How many distinct grids are kept before Trim lets go of the ones nobody asked for last step.
    //
    // Not a memory budget - it is the inspector. Dragging the Height Scale
    // slider writes a new float every frame it moves, and each distinct value
    // is a distinct descriptor, so a few seconds of dragging is hundreds of
    // permanent 16 KB grids and the 4096 sines each of them costs. The cap is
    // far above any real scene: a level built from distinct terrain tiles has a
    // handful, not thirty-two. (Only in Play: the editor's own readers use Read,
    // which keeps nothing, because nothing Trims in edit mode.)
    static constexpr size_t kMaxFields = 32;
    // Heights held by the grids, in bytes, before Trim lets go of the ones nobody asked for last step (S25). The count above does not bound a handful of large grids.
    static constexpr uint64_t kMaxFieldBytes = uint64_t{128} * 1024 * 1024;
    // Pictures kept before only the previous step's are (Trim), or those asked for in the last two view passes (TrimViews).
    static constexpr size_t kMaxImages = 8;

    // What the suites read: how many files were decoded, ever (a hit costs none), and what is held now.
    size_t ImageDecodes() const { return m_imageDecodes; }
    size_t FieldCount() const { return m_fields.size(); }
    size_t ImageCount() const { return m_images.size(); }
    // The grids the debug view holds of its own (the solver's are FieldCount).
    size_t ViewedCount() const { return m_viewed.size(); }
    // How many grids were made, ever, by Get, View or Read (a hit costs none, and a refusal is not one): what a rebuild every step would be counted in.
    size_t FieldBuilds() const { return m_fieldBuilds; }
    // The bytes of heights the grids hold.
    uint64_t FieldBytes() const;

private:
    // A grid's key: what a lookup is made with. `source` is empty for the procedural terrain. `width` and `depth` are the collider's for the procedural terrain and
    // for a raw file (whose size they are) and 0 for a PNG, which says its own: two colliders on one PNG with other numbers in those fields are one grid.
    struct Key {
        std::string source;
        uint32_t width{0};
        uint32_t depth{0};
        float heightScale{0.0f};
        float thickness{0.0f};
    };

    // The same, borrowed: the step looks a grid up once per terrain and once per query, and a path longer than the small-string limit is an allocation each time.
    struct KeyView {
        std::string_view source;
        uint32_t width;
        uint32_t depth;
        float heightScale;
        float thickness;
    };

    struct KeyLess {
        using is_transparent = void;
        static KeyView view(const Key& key) { return KeyView{key.source, key.width, key.depth, key.heightScale, key.thickness}; }
        static KeyView view(const KeyView& key) { return key; }
        template <typename L, typename R>
        bool operator()(const L& lhs, const R& rhs) const {
            const KeyView l = view(lhs);
            const KeyView r = view(rhs);
            if (l.source != r.source) return l.source < r.source;
            if (l.width != r.width) return l.width < r.width;
            if (l.depth != r.depth) return l.depth < r.depth;
            if (l.heightScale != r.heightScale) return l.heightScale < r.heightScale;
            return l.thickness < r.thickness;
        }
    };

    // A decoded file's key: the path and, for a raw file only, the size the collider gave it.
    struct ImageKey {
        std::string path;
        uint32_t width{0};
        uint32_t depth{0};
    };
    struct ImageKeyView {
        std::string_view path;
        uint32_t width;
        uint32_t depth;
    };
    struct ImageKeyLess {
        using is_transparent = void;
        static ImageKeyView view(const ImageKey& key) { return ImageKeyView{key.path, key.width, key.depth}; }
        static ImageKeyView view(const ImageKeyView& key) { return key; }
        template <typename L, typename R>
        bool operator()(const L& lhs, const R& rhs) const {
            const ImageKeyView l = view(lhs);
            const ImageKeyView r = view(rhs);
            if (l.path != r.path) return l.path < r.path;
            if (l.width != r.width) return l.width < r.width;
            return l.depth < r.depth;
        }
    };

    struct Image {
        HeightmapImage image;     // invalid when the decode failed, which is the cached failure
        // The Trim generation this picture was last asked for in, and the view pass (TrimViews): in edit mode no Trim runs, so the first never moves on there and the
        // pictures a Source field passed through are let go by the second.
        uint64_t lastUsed{0};
        uint64_t lastSeen{0};
    };

    // The picture of a source, decoded on first ask and kept (a failure too, logged once). Never null.
    Image& imageOf(std::string_view path, uint32_t rawWidth, uint32_t rawDepth);

    // A grid and the Trim generation it was last asked for in (what the pictures have).
    struct Field {
        Heightfield grid;
        uint64_t lastUsed{0};
    };

    // Makes the grid a collider describes into `field`: the procedural generator, or the file's picture (decoded once, through imageOf) times the scale. False, with `field`
    // empty, when it cannot; the file's refusal is said by imageOf and a grid Build refuses is said here.
    bool buildInto(const HeightfieldColliderComponent& collider, bool sourced, uint32_t rawWidth, uint32_t rawDepth, Heightfield& field);

    // By value rather than behind a pointer. A map node holding a Field
    // does not move, so a caller's pointer survives every later insertion, and
    // a key whose build failed simply holds an INVALID grid - which is the
    // cached failure, with nothing extra to represent it.
    std::map<Key, Field, KeyLess> m_fields;
    // What Read made when the cache did not hold the grid: one, overwritten by the next, and in no map.
    Heightfield m_scratch;
    // What View made when the solver did not hold the grid, `lastUsed` in the view's generations and not the solver's.
    std::map<Key, Field, KeyLess> m_viewed;
    uint64_t m_viewGeneration{0};
    std::map<ImageKey, Image, ImageKeyLess> m_images;

    // Advanced by every Trim; what Image::lastUsed is measured in.
    uint64_t m_generation{0};
    size_t m_imageDecodes{0};
    size_t m_fieldBuilds{0};

    // The files CheckNumbers has said a refusal for, and which (1: the Height Scale, 2: the Thickness).
    std::map<std::string, uint8_t> m_saidNotFinite;
};

} // namespace Supersonic
