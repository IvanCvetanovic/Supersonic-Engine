#include "core/EnvironmentCache.hpp"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

#include "core/Log.hpp"
#include "platform/UserFile.hpp"

namespace Supersonic::EnvironmentCache {

namespace {

constexpr char kMagic[8] = {'S', 'S', 'I', 'B', 'L', '\0', '\0', '\0'};
constexpr size_t kHeaderBytes = sizeof(kMagic) + sizeof(uint32_t) + sizeof(uint64_t) + 2 * sizeof(uint32_t);   // magic, version, key, width, height
constexpr size_t kTrailerBytes = sizeof(uint64_t);
static_assert(sizeof(glm::vec3) == 12, "a texel is written as three floats with nothing between them");

uint64_t fnv1a(const void* data, size_t bytes, uint64_t hash = 14695981039346656037ull) {
    const auto* at = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < bytes; ++i) {
        hash ^= at[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

template <typename T>
void put(std::string& out, T value) {
    out.append(reinterpret_cast<const char*>(&value), sizeof(value));
}

template <typename T>
T get(std::string_view in, size_t at) {
    T value{};
    std::memcpy(&value, in.data() + at, sizeof(value));
    return value;
}

// The face sizes of the cubes a file holds, in the order it holds them: the irradiance map, then each specular level.
std::vector<uint32_t> faceSizes(const EnvironmentBake::Sizes& sizes) {
    std::vector<uint32_t> faces{sizes.irradiance};
    for (uint32_t level = 0; level < sizes.levels; ++level) faces.push_back(std::max(sizes.prefiltered >> level, 1u));
    return faces;
}

size_t texelsOf(uint32_t face) { return static_cast<size_t>(face) * face * Cubemap::kFaceCount; }

size_t fileBytes(const EnvironmentBake::Sizes& sizes) {
    size_t texels = 0;
    for (const uint32_t face : faceSizes(sizes)) texels += texelsOf(face);
    return kHeaderBytes + texels * sizeof(glm::vec3) + kTrailerBytes;
}

void append(std::string& out, const Cubemap& map) {
    out.append(reinterpret_cast<const char*>(map.pixels().data()), map.pixels().size() * sizeof(glm::vec3));
}

// Reads `face` texels a side from `at` into `map`, and moves `at` past them.
void take(std::string_view in, size_t& at, uint32_t face, Cubemap& map) {
    map.Create(face);
    for (uint32_t layer = 0; layer < Cubemap::kFaceCount; ++layer) {
        for (uint32_t y = 0; y < face; ++y) {
            std::memcpy(&map.At(layer, 0, y), in.data() + at, face * sizeof(glm::vec3));
            at += face * sizeof(glm::vec3);
        }
    }
}

// A process killed while it wrote leaves its temp behind, and UserFile::WriteAtomic removes only the stale temps of the file it is writing, which for a cache is a key
// that may never be written again, each up to a whole cube set. Every write therefore sweeps the stale temps of EVERY cache file in the folder, by UserFile's own
// rules (a day old by the clock, in either direction).
void sweepStaleTemps(const std::filesystem::path& folder) {
    std::set<std::filesystem::path> targets;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const std::filesystem::path name = it->path().filename();
        if (name.stem().extension() == ".ibl" && name.extension().u8string().starts_with(u8".tmp-")) targets.insert(folder / name.stem());
    }
    for (const std::filesystem::path& target : targets) UserFile::SweepStaleTemps(target, UserFile::WriteOptions{}.staleAfterSeconds);
}

// Removes the oldest files past kMaxFiles, by write time, never `keep` (the one just written, whatever the clock says of it).
void dropOldest(const std::filesystem::path& folder, const std::filesystem::path& keep) {
    std::error_code ec;
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> others;
    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() != ".ibl" || it->path().filename() == keep.filename()) continue;
        std::error_code each;
        const auto when = it->last_write_time(each);
        if (!each) others.emplace_back(when, it->path());
    }
    if (others.size() < kMaxFiles) return;
    std::sort(others.begin(), others.end());
    for (size_t i = 0; i + kMaxFiles - 1 < others.size(); ++i) {
        std::error_code each;
        std::filesystem::remove(others[i].second, each);
    }
}

} // namespace

uint64_t Key(std::string_view source, float intensity, const EnvironmentBake::Sizes& sizes) {
    uint64_t hash = fnv1a(source.data(), source.size());
    const auto mix = [&hash](auto value) { hash = fnv1a(&value, sizeof(value), hash); };
    mix(static_cast<uint64_t>(source.size()));
    mix(std::bit_cast<uint32_t>(intensity));
    mix(sizes.source);
    mix(sizes.irradiance);
    mix(sizes.prefiltered);
    mix(sizes.levels);
    mix(EnvironmentMap::kPrefilterSamples);
    mix(std::bit_cast<uint32_t>(EnvironmentMap::kIrradianceStep));
    mix(kFormatVersion);
    return hash;
}

std::string FileName(uint64_t key) {
    char name[24];
    std::snprintf(name, sizeof(name), "%016llx.ibl", static_cast<unsigned long long>(key));
    return name;
}

std::string Encode(uint64_t key, const EnvironmentBake::Baked& baked) {
    std::string out(kMagic, sizeof(kMagic));
    put(out, kFormatVersion);
    put(out, key);
    put(out, baked.width);
    put(out, baked.height);
    append(out, baked.irradiance);
    for (const Cubemap& level : baked.prefiltered) append(out, level);
    put(out, fnv1a(out.data(), out.size()));
    return out;
}

bool Decode(std::string_view bytes, uint64_t key, const EnvironmentBake::Sizes& sizes, EnvironmentBake::Baked& out) {
    if (sizes.irradiance == 0 || sizes.prefiltered == 0 || sizes.levels == 0 || bytes.size() != fileBytes(sizes)) return false;
    if (std::memcmp(bytes.data(), kMagic, sizeof(kMagic)) != 0) return false;
    size_t at = sizeof(kMagic);
    if (get<uint32_t>(bytes, at) != kFormatVersion) return false;
    at += sizeof(uint32_t);
    if (get<uint64_t>(bytes, at) != key) return false;
    at += sizeof(uint64_t);
    if (get<uint64_t>(bytes, bytes.size() - kTrailerBytes) != fnv1a(bytes.data(), bytes.size() - kTrailerBytes)) return false;

    const uint32_t width = get<uint32_t>(bytes, at);
    const uint32_t height = get<uint32_t>(bytes, at + sizeof(uint32_t));
    at = kHeaderBytes;

    const std::vector<uint32_t> faces = faceSizes(sizes);
    Cubemap irradiance;
    std::vector<Cubemap> prefiltered(faces.size() - 1);
    take(bytes, at, faces[0], irradiance);
    for (size_t level = 1; level < faces.size(); ++level) take(bytes, at, faces[level], prefiltered[level - 1]);

    out.width = width;
    out.height = height;
    out.irradiance = std::move(irradiance);
    out.prefiltered = std::move(prefiltered);
    out.ok = true;
    return true;
}

bool Load(const std::filesystem::path& folder, uint64_t key, const EnvironmentBake::Sizes& sizes, EnvironmentBake::Baked& out) {
    const std::filesystem::path file = folder / FileName(key);
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec || size != fileBytes(sizes)) return false;
    std::ifstream in(file, std::ios::binary);
    std::string bytes(static_cast<size_t>(size), '\0');
    if (!in || !in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) return false;
    return Decode(bytes, key, sizes, out);
}

bool Store(const std::filesystem::path& folder, const EnvironmentBake::Baked& baked) {
    if (folder.empty() || !baked.ok || baked.cacheKey == 0) return false;
    const std::filesystem::path file = folder / FileName(baked.cacheKey);
    UserFile::WriteOptions options;
    options.sync = false;   // a cache: a file torn by a power cut is a miss by its trailer, and is written again
    const UserFile::WriteResult written = UserFile::WriteAtomic(file, Encode(baked.cacheKey, baked), options);
    if (!written.ok) {
        SUPERSONIC_LOG_WARN("EnvironmentCache") << "The baked environment of " << baked.path << " was not cached: " << written.error << std::endl;
        return false;
    }
    sweepStaleTemps(folder);
    dropOldest(folder, file);
    return true;
}

} // namespace Supersonic::EnvironmentCache
