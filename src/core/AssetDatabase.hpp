#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace Supersonic {

// Stable identities for the files a scene refers to.
//
// The gap this closes was the first item on the README's list: every reference
// is a raw relative path, so renaming a file in Explorer silently breaks every
// scene, prefab and material pointing at it. Silently is the whole problem -
// the texture is simply gone, the fallback checkerboard appears, and nothing
// says which of the forty references was the one that used to work.
//
// The shape of the fix is deliberately narrow. Components still hold PATHS and
// every registry still takes a path, so nothing downstream of this file changes.
// What changes is that a saved reference carries an identity ALONGSIDE its path,
// and on load the identity decides where to look. Plumbing an id through the
// texture, mesh, audio and material registries would be a much larger change
// and would buy nothing that this does not.
//
// The identity lives in a `.meta` file next to the asset - `floor_tiles.png`
// gets `floor_tiles.png.meta` - which is the one place it can live and still be
// copied by a packager that copies directory trees, moved by a person who moves
// the asset, and diffed by git.
//
// Vulkan-free and registry-free: this is file paths, hashes and a map.
class AssetDatabase {
public:
    // 32 hex characters. A string rather than a pair of integers because it is
    // written to JSON, compared, and read by people.
    // How a texture should be sampled, decided when it is IMPORTED rather than
    // where it is used.
    //
    // It lives beside the asset because it is a property of the image, not of a
    // material: two materials naming one file must not disagree about it. They
    // could not even try - TextureRegistry caches by path, so the first
    // material to ask would win and the second would silently get the other
    // one's answer.
    //
    // Every texture in this engine was linearly filtered with no way to say
    // otherwise, which makes pixel art blurred and unfixable. That is the one
    // thing the sprite work found that a quad, a UV transform and an unlit
    // material genuinely cannot express.
    enum class TextureFilter { Linear, Nearest };

    // How a texture is read past its edge: tiled, or its border texels held.
    // A property of the image for the reason the filter is: one image per
    // path. A material can still ask to clamp one that repeats
    // (MaterialComponent::clampToEdge); an image that clamps stays clamped.
    enum class TextureWrap { Repeat, Clamp };

    // What a texture's .meta asks of its upload, beside the identity. Every
    // default is what the engine did before the key existed, so a .meta that
    // names none of them - every one written so far - changes nothing.
    //
    // The three besides the filter mirror Godot's texture import, so an asset
    // imported there can be drawn the same way here:
    // - mipmaps: Godot's mipmaps/generate. False uploads one level, so a
    //   minified sprite samples its full-size texels as Godot's does, and a
    //   sheet's cells never bleed into each other through a mip.
    // - wrap: Godot's canvas draws clamped unless a draw tiles.
    // - fixAlphaBorder: Godot's process/fix_alpha_border
    //   (ImagePixels::FixAlphaBorder), which gives the RGB of nearly
    //   transparent texels their nearest opaque neighbour's colour, so linear
    //   filtering at a sprite's edge blends toward the sprite, not toward the
    //   black a paint program leaves under alpha 0.
    struct TextureSettings {
        TextureFilter filter{TextureFilter::Linear};
        TextureWrap wrap{TextureWrap::Repeat};
        bool mipmaps{true};
        bool fixAlphaBorder{false};

        // HK13: the .meta SAYS "Mipmaps": true. A HUD image (UIImageStore) is one level unless it does: absent, which is a mip chain for a texture on a mesh, is
        // one level for the HUD, as it has always been. Meaningless while mipmaps is false.
        bool hudMipmaps{false};

        bool operator==(const TextureSettings&) const = default;
    };

    struct Entry {
        std::string guid;
        std::string path;          // relative, forward slashes
        uint64_t contentHash{0};

        // Absent from the file means Linear, which is what every .meta already
        // written says by saying nothing. Nothing has to migrate.
        TextureFilter filter{TextureFilter::Linear};

        // "Wrap", "Mipmaps" and "FixAlphaBorder", with the same rule: absent,
        // or of a type or spelling this build does not know, is the default.
        TextureWrap wrap{TextureWrap::Repeat};
        bool mipmaps{true};
        bool mipmapsStated{false};   // the file says "Mipmaps": true or false, which a writer keeps (HK13: a stated true is a HUD image's mip chain)
        bool fixAlphaBorder{false};
    };

    // The filter a texture asks for, read from the .meta beside it.
    //
    // Static and file-backed rather than a lookup into the scanned database:
    // a texture is acquired once and cached, so one small read is cheap, and it
    // works in a packaged game whose database was never scanned. Linear for a
    // file with no .meta, which is every texture in the tree today.
    static TextureFilter FilterForAsset(const std::string& assetPath);

    // Everything the .meta beside a texture asks of its upload, read the same
    // way: the defaults for a file with no .meta, or one without a Guid.
    static TextureSettings TextureSettingsForAsset(const std::string& assetPath);

    // ---- Writing the settings (S15) ----------------------------------------

    // Whether a path names an image the engine imports as a texture (.png .jpg
    // .jpeg .tga .bmp, any case). The setter below refuses anything else.
    static bool IsTexturePath(const std::string& path);

    // The settings the `.meta` beside a texture holds, and WHETHER there is one: false, with `out` untouched, for a file with no `.meta` or one
    // without a readable Guid (TextureSettingsForAsset answers both with the defaults, which is what an upload then uses, and cannot tell the
    // panel that the Apply it offers would be refused).
    static bool ReadTextureSettings(const std::string& assetPath, TextureSettings& out);

    // Rewrites the import settings in the `.meta` beside a texture, keeping the
    // Guid and the Hash it already holds. The editor's Texture Import panel is
    // the caller; before it the only way to say "nearest" was a text editor.
    //
    // FALSE, and nothing written, when the path is not a texture, the file is
    // not there, or there is no readable `.meta` with a Guid beside it. It does
    // NOT mint one: minting is Import's, because Import adopts a renamed file's
    // orphaned sidecar by content, and a setter that minted first would give a
    // renamed texture a second identity. TRUE and nothing rewritten when the
    // settings are already these, so a click on Apply with no change moves no
    // file time. Otherwise the file is replaced atomically (WriteMeta), so a
    // crash leaves the old one and not a half-written identity.
    //
    // The texture is read again only when something drops its cache entry:
    // TextureRegistry::Invalidate (what the asset watcher calls) does, and a
    // caller that changed the settings calls it for the path.
    static bool SetTextureSettings(const std::string& assetPath, const TextureSettings& settings);

    // The "Pixel art" preset of the panel: nearest filtering, clamped edges, one
    // mip level, no alpha-border fix (it exists to hide linear filtering's bleed
    // and nearest has none). Godot's "2D Pixel" import, as far as this engine
    // has the same settings.
    static TextureSettings PixelArtPreset();

    // The two spellings that appear in a .meta, and their round trip. Exposed
    // so the writer and the reader cannot disagree about them.
    static const char* NameOfFilter(TextureFilter filter);
    static TextureFilter FilterFromName(const std::string& name);
    static const char* NameOfWrap(TextureWrap wrap);
    static TextureWrap WrapFromName(const std::string& name);

    // ---- Reading what is on disk -------------------------------------------

    struct ScanResult {
        size_t identified{0};      // assets with a readable .meta
        size_t unidentified{0};    // assets with none
        size_t orphaned{0};        // a .meta whose asset is gone
        bool ok{false};
    };

    // Reads every `.meta` under `root` and builds the maps.
    //
    // Creates NOTHING. That is not a detail: a scan runs from load paths and
    // from tests, and a scan that minted identities as a side effect would have
    // the test suite writing sidecars into the project's own assets folder the
    // first time anybody ran it.
    ScanResult Scan(const std::string& root);

    // ---- Writing identities ------------------------------------------------

    // Where one identity moved to. Recorded DURING adoption because it cannot
    // be recovered afterwards: Import clears the path index before adopting, so
    // by the time the new path is known the old one is gone, and no diff of the
    // result can reconstruct it. Without the pair, a live scene cannot be told
    // which of its references to rewrite.
    struct Move {
        std::string guid;
        std::string from;
        std::string to;
    };

    struct ImportResult {
        size_t minted{0};          // new identities written
        size_t adopted{0};         // identities recovered from an orphaned .meta
        size_t refreshed{0};       // content hash brought up to date
        bool ok{false};

        // One per adoption, in the order they were adopted.
        std::vector<Move> moved;
    };

    // Mints identities for anything that has none and WRITES the sidecars.
    //
    // Only an explicit editor action or a first-run step calls this. The order
    // inside matters and is the whole feature: orphaned metas are matched
    // against un-identified files by CONTENT before anything is minted. Mint
    // first and every renamed file gets a brand new identity, adoption finds
    // nothing left to adopt, and the headline case - somebody renamed a texture
    // in Explorer and left the sidecar behind - silently does nothing.
    ImportResult Import(const std::string& root);

    // ---- Resolution --------------------------------------------------------

    // Where a saved reference actually points now.
    //
    // The identity wins when it resolves. When it does not, the written path is
    // used - which is what makes every scene written before this existed keep
    // working - and that case is COUNTED and logged, because a fallback that
    // looks like success is worse than no feature at all: it is the old broken
    // behaviour wearing the new one's clothes.
    std::string Resolve(const std::string& guid, const std::string& path);

    // What a reference should be saved with. Empty when the path has no
    // identity, which is not an error - it is an asset nobody has imported.
    std::string GuidForPath(const std::string& path) const;

    // Null when nothing carries that identity. The pointer is into the database's own map: it is good until the next Scan, Import or Clear, and a thread that can meet one of those
    // (anything that is not the main thread) uses the copying form below.
    const std::string* PathForGuid(const std::string& guid) const;

    // The same answer by value, under the lock: false (and `out` untouched) when nothing carries that identity.
    bool PathForGuid(const std::string& guid, std::string& out) const;

    // How the last run of resolutions went. Exposed so a test can assert which
    // ROUTE was taken rather than only that the answer came out right: a test
    // that renames a file and checks the path is correct also passes when the
    // fallback happened to be correct, which proves nothing at all.
    struct Stats {
        size_t byGuid{0};
        size_t byPath{0};
        size_t unresolved{0};
    };

    // THE COUNTS OF ONE LOAD, bound to ONE THREAD (card X4, step 2). A load that runs on a worker (a prefetch's decode; SceneManager::Prepare's staging parse runs on the calling thread today, under a quiet context, and
    // could run on one) resolves references through this same database while the main thread may be in the middle of its own load, and one set of counts shared by both would be reset by whichever started last and read by whichever
    // asked first. While a context is alive on a thread, every Resolve, ResetStats, stats() and ReportUnresolved that THREAD makes goes to the context and to nothing else: the shared
    // counts (below) are not read, written or reset, so a worker's load never changes a number the main thread is about to look at. A QUIET context also says nothing from
    // ReportUnresolved (its parse is a trial, and the warning belongs to the load that is real). Contexts nest on a thread: the inner one is bound until it is destroyed.
    //
    // A thread with no context (every thread today that loads a scene: the main thread's own loads) counts into the shared counts, as it always has, under the database's lock.
    class ScopedLoadContext {
    public:
        explicit ScopedLoadContext(bool quiet = false);
        ~ScopedLoadContext();
        ScopedLoadContext(const ScopedLoadContext&) = delete;
        ScopedLoadContext& operator=(const ScopedLoadContext&) = delete;

        // What this context has counted so far.
        Stats stats() const { return m_stats; }
        bool quiet() const { return m_quiet; }

    private:
        friend class AssetDatabase;
        Stats m_stats;
        std::string m_firstUnresolved;
        bool m_quiet{false};
        ScopedLoadContext* m_previous{nullptr};
    };

    // By VALUE: a reference to counts another thread may be changing is a reference to nothing in particular. The calling thread's context when it has one, otherwise the shared counts.
    Stats stats() const;
    void ResetStats();

    // Says once what Resolve deliberately did not say twenty times.
    //
    // Called at the END of a scene load, with ResetStats at the start, so the
    // count is per load and is still there to be read afterwards. Reporting and
    // clearing in one step would make the counter unreadable by the caller -
    // and by a test, which is the only thing that can prove the count is right.
    void ReportUnresolved();

    size_t size() const;
    void Clear();

    // The process-wide database.
    //
    // A singleton, unlike anything else here, and the difference is real: a
    // heightfield cache belongs to a scene and would hand the next scene
    // somebody else's hills, but this maps FILES ON DISK, which outlive every
    // scene and belong to none of them. ComponentCodec::Read is a free function
    // with a fixed signature and no way to be handed one.
    static AssetDatabase& Instance();

    // ---- Pieces, exposed because they are worth testing on their own -------

    // FNV-1a over the file's bytes. Zero when the file cannot be read, which is
    // never a valid hash for a file that exists, so it doubles as the failure.
    static uint64_t HashFile(const std::string& path);
    // The same hash of a file named by a path, which a Windows name outside the ANSI code page survives. Another name, not an overload: a string literal would be ambiguous.
    static uint64_t HashFileAt(const std::filesystem::path& path);

    // Deterministic: the same path and contents always mint the same identity.
    //
    // Both halves matter. Content alone would give two copies of one texture the
    // same identity, and they are two assets. Path alone would give a file the
    // identity of whatever used to be at that name.
    static std::string MintGuid(const std::string& path, uint64_t contentHash);

    // Whether this is a file a scene or a material can name. Shaders are build
    // inputs and models' `.bin` buddies are named by the `.gltf` beside them,
    // so neither needs an identity of its own.
    static bool IsAssetPath(const std::string& path);

    // `dir\\file.png` becomes `dir/file.png`. One spelling, so a reference
    // written on Windows resolves on a machine that is not.
    static std::string NormalisePath(const std::string& path);

    static std::string MetaPathFor(const std::string& assetPath) {
        return assetPath + ".meta";
    }

private:
    // Everything under `root` that IsAssetPath accepts, sorted, so an ambiguous
    // adoption resolves the same way twice.
    static std::vector<std::string> CollectAssets(const std::string& root);

    static bool ReadMeta(const std::string& metaPath, Entry& out);
    static bool WriteMeta(const std::string& metaPath, const Entry& entry);

    // The maps and the counts are guarded by `m_mutex` (card X4, step 2): Resolve, GuidForPath and PathForGuid are called from a worker's load as from the main thread's, and Scan,
    // Import and Clear replace the maps. The `...Locked` functions are the bodies that run with it held. Scan reads the files first and publishes under the lock, and
    // Resolve, GuidForPath and PathForGuid hold it for a lookup only. IMPORT IS THE EXCEPTION: an explicit editor action or a startup step, it holds the lock for its whole walk, file reads
    // and log lines included, and a worker's Resolve waits for it. Narrowing that would be a rewrite of Import for an editor-only action (review pass, finding 10).
    void rememberLocked(const Entry& entry);
    void clearLocked();

    mutable std::mutex m_mutex;
    std::map<std::string, Entry> m_byGuid;
    std::map<std::string, std::string> m_guidByPath;
    Stats m_stats;

    // The first identity that resolved to nothing since the last report, so the
    // one line printed can name something concrete.
    std::string m_firstUnresolved;
};

} // namespace Supersonic
