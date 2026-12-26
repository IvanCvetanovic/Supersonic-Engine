#include "core/AssetDatabase.hpp"
#include "core/AssetIO.hpp"
#include "core/AtomicFile.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>

#include "core/Json.hpp"
#include "core/Log.hpp"

namespace fs = std::filesystem;

namespace Supersonic {

namespace {

constexpr uint64_t kFnvOffset = 1469598103934665603ull;
constexpr uint64_t kFnvPrime = 1099511628211ull;

uint64_t fnv1a(const void* data, size_t bytes, uint64_t seed = kFnvOffset) {
    const auto* cursor = static_cast<const unsigned char*>(data);
    uint64_t hash = seed;
    for (size_t i = 0; i < bytes; ++i) {
        hash ^= cursor[i];
        hash *= kFnvPrime;
    }
    return hash;
}

uint64_t fnv1a(const std::string& text, uint64_t seed = kFnvOffset) {
    return fnv1a(text.data(), text.size(), seed);
}

std::string toHex(uint64_t value) {
    char buffer[17];
    std::snprintf(buffer, sizeof(buffer), "%016llx", static_cast<unsigned long long>(value));
    return std::string(buffer, 16);
}

// The load context bound to this thread, if any (AssetDatabase::ScopedLoadContext).
thread_local AssetDatabase::ScopedLoadContext* t_loadContext = nullptr;

} // namespace

AssetDatabase::ScopedLoadContext::ScopedLoadContext(bool quiet) : m_quiet(quiet), m_previous(t_loadContext) {
    t_loadContext = this;
}

AssetDatabase::ScopedLoadContext::~ScopedLoadContext() {
    t_loadContext = m_previous;
}

std::string AssetDatabase::NormalisePath(const std::string& path) {
    std::string out = path;
    std::replace(out.begin(), out.end(), '\\', '/');

    // A leading "./" is the same place and a different string, and a reference
    // that disagrees with the scan by two characters resolves to nothing.
    while (out.rfind("./", 0) == 0) out.erase(0, 2);
    return out;
}

bool AssetDatabase::IsAssetPath(const std::string& path) {
    const std::string normalised = NormalisePath(path);

    // Shaders are compiled by the build and named in code, not by a scene. A
    // glTF's `.bin` is named by the `.gltf` beside it, and giving it an
    // identity nothing references would be a sidecar per buddy file for no
    // benefit. Scenes and prefabs are named by the MANIFEST, which the
    // standalone runtime reads before any database exists, so they have to stay
    // self-contained paths - see the note in GameRuntime.
    static const char* kExtensions[] = {
        ".png", ".jpg", ".jpeg", ".tga", ".bmp",     // textures
        ".obj", ".gltf", ".glb",                     // models
        ".wav",                                      // audio
        ".material",                                 // material assets
        ".dataasset",                                // data assets (HU16), named by GUID from components and from each other
        ".surfaces",                                 // a weapon's surface table (WeaponFeedbackComponent::surfaceTable, an AssetRefs row)
        ".animgraph",                                // an animation graph (AnimationGraphComponent::graphPath, HP13)
    };

    const size_t dot = normalised.find_last_of('.');
    if (dot == std::string::npos) return false;

    std::string extension = normalised.substr(dot);
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    for (const char* candidate : kExtensions) {
        if (extension == candidate) return true;
    }
    return false;
}

namespace {

uint64_t hashStream(std::ifstream& file) {
    if (!file.is_open()) return 0;

    uint64_t hash = kFnvOffset;
    char buffer[64 * 1024];
    while (file.read(buffer, sizeof(buffer)) || file.gcount() > 0) {
        hash = fnv1a(buffer, static_cast<size_t>(file.gcount()), hash);
    }

    // Zero is what a file that could not be read returns, so a real file that
    // happened to hash to it would be indistinguishable from a failure. One
    // file in eighteen quintillion, and the fix is a single compare.
    return hash == 0 ? 1 : hash;
}

} // namespace

uint64_t AssetDatabase::HashFile(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    return hashStream(file);
}

uint64_t AssetDatabase::HashFileAt(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return hashStream(file);
}

std::string AssetDatabase::MintGuid(const std::string& path, uint64_t contentHash) {
    return toHex(fnv1a(NormalisePath(path))) + toHex(contentHash);
}

std::vector<std::string> AssetDatabase::CollectAssets(const std::string& root) {
    std::vector<std::string> found;
    std::error_code ec;
    if (!fs::exists(root, ec) || !fs::is_directory(root, ec)) return found;

    // skip_permission_denied: one subdirectory the process may not read ended the
    // WHOLE scan - the loop breaks on the first error - so every asset after it in
    // the walk got no identity and a scene's references to it fell back to paths.
    // It is skipped now, as the walk itself would otherwise report and stop.
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         it != end; it.increment(ec)) {
        if (ec) break;
        if (!it->is_regular_file(ec)) continue;
        const std::string path = NormalisePath(it->path().generic_string());
        if (!IsAssetPath(path)) continue;
        found.push_back(path);
    }

    // Sorted, so an ambiguous adoption - two identical files, or two orphans
    // with the same contents - lands on the same one every time rather than on
    // whatever the filesystem happened to enumerate first.
    std::sort(found.begin(), found.end());
    return found;
}

namespace {

// The identity and the settings a `.meta`'s text says.
bool metaFromText(const std::string& text, AssetDatabase::Entry& out) {
    Json::Value root;
    std::string error;
    if (!Json::Parse(text, root, error) || !root.IsObject()) return false;

    out.guid = root["Guid"].AsString("");
    if (out.guid.size() != 32) return false;

    // Stored as a string: JSON numbers are doubles, and a 64-bit hash does not
    // survive one. It came back as a rounded value and every adoption missed.
    const std::string hash = root["Hash"].AsString("");
    out.contentHash = hash.empty() ? 0 : std::strtoull(hash.c_str(), nullptr, 16);

    // Absent means Linear, so every .meta already on disk keeps meaning what it
    // meant and nothing has to migrate.
    out.filter = AssetDatabase::FilterFromName(root["Filter"].AsString(""));

    // The same for the rest of the import settings. A value of the wrong type -
    // "Mipmaps": "no" - is the default too, for the reason an unknown filter
    // is: the identity in this file matters more than any one setting.
    out.wrap = AssetDatabase::WrapFromName(root["Wrap"].AsString(""));
    out.mipmaps = root["Mipmaps"].AsBool(true);
    out.mipmapsStated = root["Mipmaps"].IsBool();
    out.fixAlphaBorder = root["FixAlphaBorder"].AsBool(false);
    return true;
}

// The file on disk, for what WRITES sidecars (Import and SetTextureSettings): what they change is the file, not what a mounted source shows.
bool readMetaFromDisk(const std::string& metaPath, AssetDatabase::Entry& out) {
    std::ifstream file(metaPath, std::ios::binary);
    if (!file.is_open()) return false;
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return metaFromText(text, out);
}

} // namespace

bool AssetDatabase::ReadMeta(const std::string& metaPath, Entry& out) {
    const std::unique_ptr<std::istream> file = AssetIO::Open(metaPath, std::ios::binary);
    if (!file) return false;
    const std::string text((std::istreambuf_iterator<char>(*file)), std::istreambuf_iterator<char>());
    return metaFromText(text, out);
}

const char* AssetDatabase::NameOfFilter(TextureFilter filter) {
    return filter == TextureFilter::Nearest ? "nearest" : "linear";
}

AssetDatabase::TextureFilter AssetDatabase::FilterFromName(const std::string& name) {
    // ONLY "nearest" turns it on. An unrecognised value - a typo, or a setting
    // written by a later build - reads as the default rather than as an error:
    // a texture that refuses to load because its import settings are from the
    // future is worse than one that loads looking slightly wrong.
    return name == "nearest" ? TextureFilter::Nearest : TextureFilter::Linear;
}

AssetDatabase::TextureFilter AssetDatabase::FilterForAsset(const std::string& assetPath) {
    Entry entry;
    if (!ReadMeta(MetaPathFor(assetPath), entry)) return TextureFilter::Linear;
    return entry.filter;
}

const char* AssetDatabase::NameOfWrap(TextureWrap wrap) {
    return wrap == TextureWrap::Clamp ? "clamp" : "repeat";
}

AssetDatabase::TextureWrap AssetDatabase::WrapFromName(const std::string& name) {
    // Only "clamp" changes anything, as only "nearest" does for the filter.
    return name == "clamp" ? TextureWrap::Clamp : TextureWrap::Repeat;
}

AssetDatabase::TextureSettings AssetDatabase::TextureSettingsForAsset(const std::string& assetPath) {
    Entry entry;
    if (!ReadMeta(MetaPathFor(assetPath), entry)) return {};
    TextureSettings settings;
    settings.filter = entry.filter;
    settings.wrap = entry.wrap;
    settings.mipmaps = entry.mipmaps;
    settings.hudMipmaps = entry.mipmapsStated && entry.mipmaps;
    settings.fixAlphaBorder = entry.fixAlphaBorder;
    return settings;
}

bool AssetDatabase::ReadTextureSettings(const std::string& assetPath, TextureSettings& out) {
    Entry entry;
    if (!ReadMeta(MetaPathFor(assetPath), entry)) return false;
    out.filter = entry.filter;
    out.wrap = entry.wrap;
    out.mipmaps = entry.mipmaps;
    out.hudMipmaps = entry.mipmapsStated && entry.mipmaps;
    out.fixAlphaBorder = entry.fixAlphaBorder;
    return true;
}

bool AssetDatabase::IsTexturePath(const std::string& path) {
    const std::string normalised = NormalisePath(path);
    const size_t dot = normalised.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string extension = normalised.substr(dot);
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return extension == ".png" || extension == ".jpg" || extension == ".jpeg" ||
           extension == ".tga" || extension == ".bmp";
}

bool AssetDatabase::SetTextureSettings(const std::string& assetPath, const TextureSettings& settings) {
    if (!IsTexturePath(assetPath)) return false;

    // The file itself, not only its .meta: a .meta with nothing beside it is an orphan, and an orphan is for adoption (Import's), which
    // finds the renamed file by its contents and keeps the identity.
    std::error_code ec;
    if (!std::filesystem::is_regular_file(assetPath, ec)) return false;

    // A readable .meta WITH a Guid or nothing. This does not mint one: a texture that was never imported has no identity to keep, and a
    // setter that made one would give a file about to be adopted as somebody's rename a second identity.
    const std::string metaPath = MetaPathFor(assetPath);
    Entry entry;
    if (!readMetaFromDisk(metaPath, entry)) return false;

    // Already what was asked: nothing is written, so the file's time and its bytes stay, and a click on Apply with nothing changed is
    // not a change to commit.
    const bool statedChain = settings.mipmaps && settings.hudMipmaps;   // what a writer keeps of the two together
    if (entry.filter == settings.filter && entry.wrap == settings.wrap && entry.mipmaps == settings.mipmaps &&
        (entry.mipmapsStated && entry.mipmaps) == statedChain && entry.fixAlphaBorder == settings.fixAlphaBorder) {
        return true;
    }

    // The identity as it was read (the Guid and the Hash), and only the settings replaced. WriteMeta goes through AtomicFile, so a crash
    // or a full disk leaves the old file and not a half-written identity.
    entry.filter = settings.filter;
    entry.wrap = settings.wrap;
    entry.mipmaps = settings.mipmaps;
    entry.mipmapsStated = statedChain || !settings.mipmaps;
    entry.fixAlphaBorder = settings.fixAlphaBorder;
    return WriteMeta(metaPath, entry);
}

AssetDatabase::TextureSettings AssetDatabase::PixelArtPreset() {
    TextureSettings preset;
    preset.filter = TextureFilter::Nearest;
    preset.wrap = TextureWrap::Clamp;
    preset.mipmaps = false;
    preset.fixAlphaBorder = false;
    return preset;
}

bool AssetDatabase::WriteMeta(const std::string& metaPath, const Entry& entry) {
    // Through a temporary: a truncated .meta fails its guid check, the asset is
    // minted a NEW identity on the next import, and every scene that named the old
    // one is orphaned. Binary, as it always was.
    // No sweep of stale temporaries: an import writes one of these per asset, often thousands into one folder, and a listing of the folder per file would cost more than the writes.
    AtomicFile atomic(metaPath, /*binary*/ true, /*sweepStaleTemps*/ false);
    if (!atomic.IsOpen()) return false;
    std::ostream& file = atomic.Stream();

    file << "{\n"
         << "  \"Guid\": \"" << entry.guid << "\",\n"
         << "  \"Hash\": \"" << toHex(entry.contentHash) << "\"";

    // WRITTEN ONLY WHEN IT IS NOT THE DEFAULT, so importing a project does not
    // rewrite every .meta in it to say the thing their absence already said.
    // The identity files are committed, and a diff that touches all of them is
    // one nobody reads.
    if (entry.filter != TextureFilter::Linear) {
        file << ",\n  \"Filter\": \"" << NameOfFilter(entry.filter) << "\"";
    }
    if (entry.wrap != TextureWrap::Repeat) {
        file << ",\n  \"Wrap\": \"" << NameOfWrap(entry.wrap) << "\"";
    }
    if (!entry.mipmaps) {
        file << ",\n  \"Mipmaps\": false";
    } else if (entry.mipmapsStated) {
        file << ",\n  \"Mipmaps\": true";   // said on purpose: a HUD image reads it (HK13)
    }
    if (entry.fixAlphaBorder) {
        file << ",\n  \"FixAlphaBorder\": true";
    }

    file << "\n}\n";
    return atomic.Commit();
}

void AssetDatabase::rememberLocked(const Entry& entry) {
    m_byGuid[entry.guid] = entry;
    m_guidByPath[entry.path] = entry.guid;
}

void AssetDatabase::clearLocked() {
    m_byGuid.clear();
    m_guidByPath.clear();
    m_stats = Stats{};
    m_firstUnresolved.clear();
}

void AssetDatabase::Clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    clearLocked();
}

size_t AssetDatabase::size() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_byGuid.size();
}

AssetDatabase::Stats AssetDatabase::stats() const {
    if (t_loadContext != nullptr) return t_loadContext->m_stats;
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_stats;
}

void AssetDatabase::ResetStats() {
    if (t_loadContext != nullptr) {
        t_loadContext->m_stats = Stats{};
        t_loadContext->m_firstUnresolved.clear();
        return;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_stats = Stats{};
    m_firstUnresolved.clear();
}

AssetDatabase::ScanResult AssetDatabase::Scan(const std::string& root) {
    // Everything is read from disk BEFORE the lock is taken, and the maps are replaced under it in one step: a worker that resolves a reference during a scan sees the database as it
    // was or as it is, never half of it, and never waits for a file system walk.
    ScanResult result;
    std::vector<Entry> found;
    std::error_code ec;
    const bool mounted = AssetIO::MountedFolder(root);   // a folder a mounted source holds (HU12)
    if (mounted || (fs::exists(root, ec) && fs::is_directory(root, ec))) {
        result.ok = true;

        std::vector<std::string> assets = CollectAssets(root);
        std::vector<std::string> metas;
        if (mounted) {
            for (const std::string& file : AssetIO::MountedFiles(root, true)) {
                const std::string path = NormalisePath(file);
                if (IsAssetPath(path)) assets.push_back(path);
                if (path.size() >= 5 && path.compare(path.size() - 5, 5, ".meta") == 0) metas.push_back(path);
            }
            std::sort(assets.begin(), assets.end());
            assets.erase(std::unique(assets.begin(), assets.end()), assets.end());
        }
        for (const std::string& path : assets) {
            Entry entry;
            if (!ReadMeta(MetaPathFor(path), entry)) {
                ++result.unidentified;
                continue;
            }
            entry.path = path;
            found.push_back(std::move(entry));
            ++result.identified;
        }

        // Sidecars whose asset is gone. Counted rather than deleted: this is the
        // trace a rename leaves behind, and Import is what turns it back into a
        // working reference.
        for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
             it != end; it.increment(ec)) {
            if (ec) break;
            if (!it->is_regular_file(ec)) continue;
            const std::string path = NormalisePath(it->path().generic_string());
            if (path.size() < 5 || path.compare(path.size() - 5, 5, ".meta") != 0) continue;
            metas.push_back(path);
        }
        std::sort(metas.begin(), metas.end());
        metas.erase(std::unique(metas.begin(), metas.end()), metas.end());
        for (const std::string& path : metas) {
            if (!AssetIO::Exists(path.substr(0, path.size() - 5))) ++result.orphaned;
        }
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    clearLocked();   // a scan of a root that is not there empties the database, as it always did
    for (const Entry& entry : found) rememberLocked(entry);
    return result;
}

AssetDatabase::ImportResult AssetDatabase::Import(const std::string& root) {
    ImportResult result;
    std::error_code ec;
    if (!fs::exists(root, ec) || !fs::is_directory(root, ec)) return result;
    result.ok = true;

    const std::vector<std::string> assets = CollectAssets(root);

    // Held for the whole walk: Import reads the maps it is filling in (an adoption looks at what was just remembered), and it is an explicit editor action or a startup step, not
    // something a frame waits for. A worker that resolves a reference meanwhile waits for it to finish and then sees the database complete, never the cleared one in between.
    std::lock_guard<std::mutex> lock(m_mutex);

    // ---- What already has an identity --------------------------------------
    clearLocked();
    std::vector<std::string> unidentified;
    for (const std::string& path : assets) {
        Entry entry;
        if (!readMetaFromDisk(MetaPathFor(path), entry)) {
            unidentified.push_back(path);
            continue;
        }
        entry.path = path;

        // The stored hash is what adoption matches on, so it has to keep up
        // with the file. An identity is NOT re-minted when contents change -
        // it is the same asset, edited.
        const uint64_t current = HashFile(path);
        if (current != 0 && current != entry.contentHash) {
            entry.contentHash = current;
            if (WriteMeta(MetaPathFor(path), entry)) ++result.refreshed;
        }
        rememberLocked(entry);
    }

    // ---- Orphans, BEFORE anything is minted --------------------------------
    //
    // A sidecar whose asset is gone is what a rename leaves behind. Matching it
    // to an un-identified file by CONTENT is what carries the identity across,
    // and it has to happen first: mint one new identity and the file it would
    // have been adopted by is no longer un-identified.
    struct Orphan {
        std::string metaPath;

        // Where the asset USED to be, taken from the sidecar's own name rather
        // than from inside it: a .meta stores a guid and a hash, never a path,
        // because the path is the one thing about an asset that is allowed to
        // change. It is the name of the file that is not there any more, which
        // is exactly the reference a scene still open is holding.
        std::string assetPath;

        Entry entry;
    };
    std::vector<Orphan> orphans;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         it != end; it.increment(ec)) {
        if (ec) break;
        if (!it->is_regular_file(ec)) continue;
        const std::string path = NormalisePath(it->path().generic_string());
        if (path.size() < 5 || path.compare(path.size() - 5, 5, ".meta") != 0) continue;
        if (fs::exists(path.substr(0, path.size() - 5), ec)) continue;

        Orphan orphan;
        orphan.metaPath = path;
        orphan.assetPath = NormalisePath(path.substr(0, path.size() - 5));
        if (!readMetaFromDisk(path, orphan.entry)) continue;
        if (orphan.entry.contentHash == 0) continue;
        orphans.push_back(std::move(orphan));
    }
    std::sort(orphans.begin(), orphans.end(),
              [](const Orphan& a, const Orphan& b) { return a.metaPath < b.metaPath; });

    std::vector<bool> claimed(orphans.size(), false);

    for (const std::string& path : unidentified) {
        const uint64_t hash = HashFile(path);
        if (hash == 0) continue;

        // The limitation, stated rather than solved: the stored hash is from
        // the last import, so a file that was renamed AND edited before the
        // next one matches nothing and gets a fresh identity. Recovering that
        // would need a similarity measure rather than an equality, which is a
        // different feature with a different failure mode.
        size_t match = orphans.size();
        for (size_t i = 0; i < orphans.size(); ++i) {
            if (claimed[i] || orphans[i].entry.contentHash != hash) continue;
            match = i;
            break;
        }
        if (match == orphans.size()) continue;

        claimed[match] = true;
        Entry entry = orphans[match].entry;

        // This is the only moment both halves of the move exist at once.
        const std::string from = orphans[match].assetPath;

        entry.path = path;
        entry.contentHash = hash;
        if (!WriteMeta(MetaPathFor(path), entry)) continue;

        // The old sidecar goes, or the next import would try to adopt from it
        // again and hand a second file the same identity.
        fs::remove(orphans[match].metaPath, ec);

        rememberLocked(entry);
        ++result.adopted;
        // Recorded even when `from` is empty - a sidecar written by an older
        // version may not carry a path - because the count and the list must
        // agree, and a move with nothing to rewrite is skipped by the caller
        // rather than dropped silently here.
        result.moved.push_back(Move{entry.guid, from, path});
        SUPERSONIC_LOG_INFO("AssetDatabase")
            << "Adopted " << entry.guid.substr(0, 8) << " from " << orphans[match].metaPath
            << " for " << path << " (same contents)." << std::endl;
    }

    // ---- Whatever is left is genuinely new ---------------------------------
    for (const std::string& path : unidentified) {
        if (m_guidByPath.find(path) != m_guidByPath.end()) continue;   // adopted above

        Entry entry;
        entry.path = path;
        entry.contentHash = HashFile(path);
        entry.guid = MintGuid(path, entry.contentHash);

        // Two files that mint the same identity would be one asset with two
        // paths, and the second would silently take over the first's
        // references. It needs identical contents AND an identical path, which
        // cannot happen - but the check costs nothing and the failure would be
        // invisible.
        if (m_byGuid.find(entry.guid) != m_byGuid.end()) {
            SUPERSONIC_LOG_ERROR("AssetDatabase")
                << "Refusing to mint a duplicate identity for " << path << "." << std::endl;
            continue;
        }

        if (!WriteMeta(MetaPathFor(path), entry)) continue;
        rememberLocked(entry);
        ++result.minted;
    }

    return result;
}

std::string AssetDatabase::Resolve(const std::string& guid, const std::string& path) {
    // The counts go to this thread's load context when it has one, and to the shared counts, under the lock, when it does not. The lookup is under the lock either way.
    ScopedLoadContext* context = t_loadContext;
    std::lock_guard<std::mutex> lock(m_mutex);
    Stats& counts = context != nullptr ? context->m_stats : m_stats;
    std::string& firstUnresolved = context != nullptr ? context->m_firstUnresolved : m_firstUnresolved;

    if (!guid.empty()) {
        if (const auto it = m_byGuid.find(guid); it != m_byGuid.end()) {
            ++counts.byGuid;
            return it->second.path;
        }

        // A reference that carries an identity nothing answers to.
        //
        // Counted always, logged ONCE. MainScene alone has eighteen texture
        // references, so a project whose sidecars went missing would print
        // twenty-odd identical lines per load and every one again on each
        // Reload Scene - and a signal that arrives twenty times is one nobody
        // reads. The first is named in full and the rest are in the count, which
        // ReportUnresolved prints when the load is over.
        ++counts.unresolved;
        if (firstUnresolved.empty()) firstUnresolved = guid;
        return path;
    }

    ++counts.byPath;
    return path;
}

std::string AssetDatabase::GuidForPath(const std::string& path) const {
    const std::string normalised = NormalisePath(path);
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_guidByPath.find(normalised);
    return it == m_guidByPath.end() ? std::string() : it->second;
}

const std::string* AssetDatabase::PathForGuid(const std::string& guid) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_byGuid.find(guid);
    return it == m_byGuid.end() ? nullptr : &it->second.path;
}

bool AssetDatabase::PathForGuid(const std::string& guid, std::string& out) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_byGuid.find(guid);
    if (it == m_byGuid.end()) return false;
    out = it->second.path;
    return true;
}

void AssetDatabase::ReportUnresolved() {
    size_t unresolved = 0;
    std::string first;
    if (ScopedLoadContext* context = t_loadContext; context != nullptr) {
        if (context->m_quiet) return;   // a trial load says nothing: the real one will
        unresolved = context->m_stats.unresolved;
        first = context->m_firstUnresolved;
    } else {
        std::lock_guard<std::mutex> lock(m_mutex);
        unresolved = m_stats.unresolved;
        first = m_firstUnresolved;
    }
    if (unresolved == 0) return;

    SUPERSONIC_LOG_WARN("AssetDatabase")
        << unresolved << " reference(s) carry an identity no asset answers to - "
        << "the first was " << first << ". Each fell back to the path it was "
        << "saved with, which may work today and will not survive the next rename. A .meta "
        << "was probably lost; --import-assets can recover it if the file is still there."
        << std::endl;
}

AssetDatabase& AssetDatabase::Instance() {
    static AssetDatabase database;
    return database;
}

} // namespace Supersonic
