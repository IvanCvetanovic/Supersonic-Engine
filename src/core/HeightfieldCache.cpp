#include "core/HeightfieldCache.hpp"

#include <cmath>

#include "core/Components.hpp"
#include "core/Log.hpp"
#include "core/TerrainGenerator.hpp"

namespace Supersonic {

// The component's defaults and the mesh primitive's numbers are the same
// numbers, and this is where that is enforced rather than hoped for. A collider
// built for a 64 x 64 grid against a mesh generated at 32 x 32 is a surface
// half the size of the one you can see, and nothing at runtime would say so.
static_assert(HeightfieldColliderComponent{}.width == TerrainGenerator::kPrimitiveWidth,
              "the default collider width must be the width the mesh primitive generates");
static_assert(HeightfieldColliderComponent{}.depth == TerrainGenerator::kPrimitiveDepth,
              "the default collider depth must be the depth the mesh primitive generates");
static_assert(HeightfieldColliderComponent{}.heightScale == TerrainGenerator::kPrimitiveHeightScale,
              "the default collider height scale must be the mesh primitive's");

namespace {

// A source is read as a file of one of the three kinds, and the collider's own size is the file's only for a raw one (it has no header to say).
struct SourceShape {
    bool sourced{false};
    uint32_t width{0};     // the key's width: the collider's for a raw file, 0 for a picture that says its own
    uint32_t depth{0};
};

SourceShape shapeOf(const HeightfieldColliderComponent& collider) {
    SourceShape shape;
    shape.sourced = !collider.sourcePath.empty();
    if (shape.sourced && Heightmap::FormatOfPath(collider.sourcePath) == Heightmap::Format::Raw16) {
        shape.width = collider.width;
        shape.depth = collider.depth;
    }
    return shape;
}

} // namespace

HeightfieldCache::Image& HeightfieldCache::imageOf(std::string_view path, uint32_t rawWidth, uint32_t rawDepth) {
    const ImageKeyView view{path, rawWidth, rawDepth};
    auto found = m_images.find(view);
    if (found == m_images.end()) {
        // One decode per file, and a failure is an entry too: it is said once, here, and held, so a collider on a missing file costs one open() and one line
        // of the log and not one of each per fixed step.
        found = m_images.emplace(ImageKey{std::string(path), rawWidth, rawDepth}, Image{}).first;
        ++m_imageDecodes;
        std::string error;
        if (!Heightmap::Load(found->first.path, rawWidth, rawDepth, found->second.image, error)) {
            found->second.image = HeightmapImage{};
            SUPERSONIC_LOG_ERROR("HeightfieldCache") << "No heightfield from " << error;
        }
    }
    found->second.lastUsed = m_generation;
    return found->second;
}

bool HeightfieldCache::CheckNumbers(const HeightfieldColliderComponent& collider) {
    const bool scaleOk = std::isfinite(collider.heightScale);
    const bool thicknessOk = std::isfinite(collider.thickness);
    if (scaleOk && thicknessOk) {
        // A collider that is fine again may be broken again later, and say so again then.
        if (!m_saidNotFinite.empty()) m_saidNotFinite.erase(collider.sourcePath);
        return true;
    }
    if (collider.sourcePath.empty()) return false;
    uint8_t& said = m_saidNotFinite[collider.sourcePath];
    if (!scaleOk && (said & 1u) == 0) {
        said |= 1u;
        SUPERSONIC_LOG_ERROR("HeightfieldCache") << "No heightfield from " << collider.sourcePath << ": the Height Scale is not a finite number";
    }
    if (!thicknessOk && (said & 2u) == 0) {
        said |= 2u;
        SUPERSONIC_LOG_ERROR("HeightfieldCache") << "No heightfield from " << collider.sourcePath << ": the Thickness is not a finite number";
    }
    return false;
}

const Heightfield* HeightfieldCache::Get(const HeightfieldColliderComponent& collider) {
    const SourceShape shape = shapeOf(collider);

    // A NaN in the key would compare false against everything including itself,
    // so the map would grow by one entry per step and never find a hit. Caught
    // here rather than trusted to the inspector, which is not the only thing
    // that can write these.
    if (!CheckNumbers(collider)) return nullptr;

    // The grid's own size is the collider's, unless a picture says its own: a PNG's key carries none, so 64 x 64 and 128 x 128 on one PNG are one grid.
    const KeyView view{collider.sourcePath, shape.sourced ? shape.width : collider.width, shape.sourced ? shape.depth : collider.depth, collider.heightScale,
                       collider.thickness};
    const auto existing = m_fields.find(view);
    if (existing != m_fields.end()) {
        // A grid that is asked for is a picture that is in use, whether or not the picture itself was looked up this time: Trim keeps the pictures the last step
        // asked for, and a hit on a grid is the usual way a picture is asked for.
        if (shape.sourced) {
            const auto picture = m_images.find(ImageKeyView{collider.sourcePath, shape.width, shape.depth});
            if (picture != m_images.end()) picture->second.lastUsed = m_generation;
        }
        // An entry that failed to build is left INVALID rather than removed, so
        // a collider with a bad width costs one rejected build instead of one
        // per fixed step forever.
        return existing->second.valid() ? &existing->second : nullptr;
    }

    Heightfield& field = m_fields[Key{collider.sourcePath, view.width, view.depth, view.heightScale, view.thickness}];
    if (!shape.sourced) {
        if (!TerrainGenerator::GenerateHeightfield(collider.width, collider.depth, collider.heightScale, collider.thickness, field)) return nullptr;
        return &field;
    }

    const Image& source = imageOf(collider.sourcePath, shape.width, shape.depth);
    if (!source.image.valid()) return nullptr;
    std::vector<float> heights;
    std::string error;
    if (!Heightmap::ToHeights(source.image, collider.heightScale, heights, error) ||
        !field.Build(source.image.width, source.image.depth, collider.thickness, std::move(heights))) {
        // Not a cached picture's fault and not a file's: a thickness or a scale Build refuses. The key holds the failure, which is said once like the file's.
        SUPERSONIC_LOG_ERROR("HeightfieldCache") << "No heightfield from " << collider.sourcePath << ": " << (error.empty() ? "the grid was refused" : error);
        field = Heightfield{};
        return nullptr;
    }
    return &field;
}

size_t HeightfieldCache::Invalidate(const std::string& path) {
    size_t dropped = 0;
    for (auto it = m_fields.begin(); it != m_fields.end();) {
        if (it->first.source == path) {
            it = m_fields.erase(it);
            ++dropped;
        } else {
            ++it;
        }
    }
    for (auto it = m_images.begin(); it != m_images.end();) {
        if (it->first.path == path) {
            it = m_images.erase(it);
            ++dropped;
        } else {
            ++it;
        }
    }
    return dropped;
}

uint64_t HeightfieldCache::FieldBytes() const {
    uint64_t bytes = 0;
    for (const auto& entry : m_fields) bytes += static_cast<uint64_t>(entry.second.heights().size()) * sizeof(float);
    return bytes;
}

void HeightfieldCache::Trim() {
    ++m_generation;

    // Everything, rather than one entry at a time. These are cheap to rebuild
    // and there is no sensible recency order among four terrains, so the
    // simplest rule that cannot grow without bound is the right one. (The bytes
    // are the other bound: thirty-one grids of a 2049 x 2049 map are half a
    // gigabyte.)
    if (m_fields.size() >= kMaxFields || FieldBytes() > kMaxFieldBytes) m_fields.clear();

    // The pictures are what costs: a decode is a file read and a PNG inflate, and a grid is a multiply. Past the cap only the ones the last step asked for stay,
    // so a scene that really uses more than kMaxImages files does not re-read them all every step, and one that stopped using a file lets it go.
    if (m_images.size() > kMaxImages) {
        for (auto it = m_images.begin(); it != m_images.end();) {
            if (it->second.lastUsed + 1 < m_generation) it = m_images.erase(it);
            else ++it;
        }
    }
}

HeightfieldCache::SourceDigest HeightfieldCache::DigestOf(const entt::registry& registry, const HeightfieldColliderComponent& collider) {
    SourceDigest digest;
    const SourceShape shape = shapeOf(collider);
    if (!shape.sourced) return digest;
    digest.sourced = true;
    // See the declaration: the one const_cast, for a cache that is not state.
    HeightfieldCache& cache = HeightfieldCache::For(const_cast<entt::registry&>(registry));
    const Image& source = cache.imageOf(collider.sourcePath, shape.width, shape.depth);
    if (source.image.valid()) {
        digest.ok = true;
        digest.contentHash = source.image.contentHash;
    }
    return digest;
}

HeightfieldCache& HeightfieldCache::For(entt::registry& registry) {
    if (auto* existing = registry.ctx().find<HeightfieldCache>()) return *existing;
    return registry.ctx().emplace<HeightfieldCache>();
}

} // namespace Supersonic
