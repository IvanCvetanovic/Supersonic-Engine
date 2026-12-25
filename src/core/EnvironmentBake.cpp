#include "core/EnvironmentBake.hpp"

#include <glm/glm.hpp>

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

} // namespace

Baked Bake(const std::string& path, float intensity, const Sizes& sizes, bool parallel, const std::atomic<bool>* cancel) {
    Baked result;
    result.path = path;
    if (stopped(cancel)) return failed(result, cancel, "cancelled");

    std::vector<glm::vec3> pixels;
    std::string error;
    if (!EnvironmentMap::LoadRadiance(path, pixels, result.width, result.height, error, cancel)) {
        return failed(result, cancel, std::move(error));
    }
    return convolve(result, pixels, intensity, sizes, parallel, cancel);
}

} // namespace Supersonic::EnvironmentBake
