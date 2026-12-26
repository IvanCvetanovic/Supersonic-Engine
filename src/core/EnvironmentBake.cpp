#include "core/EnvironmentBake.hpp"
#include "core/AssetIO.hpp"

#include <fstream>

#include <glm/glm.hpp>

#include "core/EnvironmentCache.hpp"

namespace Supersonic::EnvironmentBake {

namespace {

bool stopped(const std::atomic<bool>* cancel) { return cancel != nullptr && cancel->load(std::memory_order_relaxed); }

// The result of a bake that will not finish: cancelled when the flag is what stopped it, else `error`.
Baked& failed(Baked& result, const std::atomic<bool>* cancel, std::string error) {
    result.ok = false;
    result.cancelled = stopped(cancel);
    result.error = result.cancelled ? "cancelled" : std::move(error);
    result.irradiance = Cubemap{};
    result.prefiltered.clear();
    return result;
}

// What follows the read: the intensity, the projection and both convolutions. `pixels` is taken and scaled in place.
Baked& convolve(Baked& result, std::vector<glm::vec3>& pixels, float intensity, const Sizes& sizes, bool parallel, const std::atomic<bool>* cancel) {
    if (intensity != 1.0f) {
        for (glm::vec3& pixel : pixels) pixel *= intensity;
    }
    if (stopped(cancel)) return failed(result, cancel, "cancelled");

    Cubemap source;
    if (!EnvironmentMap::FromEquirectangular(pixels, result.width, result.height, sizes.source, source)) {
        return failed(result, cancel, result.path + " could not be projected onto a cube.");
    }

    EnvironmentMap::Rows rows;
    rows.parallel = parallel;
    rows.cancel = cancel;
    if (!EnvironmentMap::Irradiance(source, sizes.irradiance, result.irradiance, rows) ||
        !EnvironmentMap::Prefilter(source, sizes.prefiltered, sizes.levels, result.prefiltered, rows)) {
        return failed(result, cancel, result.path + " could not be convolved.");
    }
    result.ok = true;
    return result;
}

// The whole of a file into memory, for the cache: false for anything that is not a regular file that reads to its end, which the streaming reader then
// refuses with its own words.
bool readFile(const std::string& path, std::string& out) {
    if (AssetIO::Mounted(path)) {   // HU12
        std::vector<std::uint8_t> bytes;
        std::string error;
        if (!AssetIO::Read(path, bytes, error)) return false;
        out.assign(bytes.begin(), bytes.end());
        return true;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return false;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) return false;
    std::ifstream file(path, std::ios::binary);
    out.resize(static_cast<size_t>(size));
    return file && file.read(out.data(), static_cast<std::streamsize>(out.size()));
}

} // namespace

Baked Bake(const std::string& path, float intensity, const Sizes& sizes, bool parallel, const std::atomic<bool>* cancel,
           const std::filesystem::path& cacheFolder) {
    Baked result;
    result.path = path;
    if (stopped(cancel)) return failed(result, cancel, "cancelled");

    std::vector<glm::vec3> pixels;
    std::string error;
    std::string bytes;
    if (!cacheFolder.empty() && readFile(path, bytes)) {
        result.cacheKey = EnvironmentCache::Key(bytes, intensity, sizes);
        if (EnvironmentCache::Load(cacheFolder, result.cacheKey, sizes, result)) {
            result.fromCache = true;
            return result;
        }
        // Decoded from the bytes that were hashed, so the key names what was baked even if the file is edited meanwhile.
        if (!EnvironmentMap::LoadRadianceBytes(bytes, path, pixels, result.width, result.height, error, cancel)) {
            return failed(result, cancel, std::move(error));
        }
    } else if (!EnvironmentMap::LoadRadiance(path, pixels, result.width, result.height, error, cancel)) {
        return failed(result, cancel, std::move(error));
    }
    return convolve(result, pixels, intensity, sizes, parallel, cancel);
}

} // namespace Supersonic::EnvironmentBake
