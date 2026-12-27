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
static_assert(HeightfieldColliderComponent::kDefaultWidth == TerrainGenerator::kPrimitiveWidth,
              "the default collider width must be the width the mesh primitive generates");
static_assert(HeightfieldColliderComponent::kDefaultDepth == TerrainGenerator::kPrimitiveDepth,
              "the default collider depth must be the depth the mesh primitive generates");
static_assert(HeightfieldColliderComponent::kDefaultHeightScale == TerrainGenerator::kPrimitiveHeightScale,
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
    found->second.lastSeen = m_viewGeneration;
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

bool HeightfieldCache::buildInto(const HeightfieldColliderComponent& collider, bool sourced, uint32_t rawWidth, uint32_t rawDepth, Heightfield& field) {
    if (!sourced) {
        if (!TerrainGenerator::GenerateHeightfield(collider.width, collider.depth, collider.heightScale, collider.thickness, field)) {
            field = Heightfield{};
            return false;
        }
        ++m_fieldBuilds;
        return true;
    }

    const Image& source = imageOf(collider.sourcePath, rawWidth, rawDepth);
    if (!source.image.valid()) {
        field = Heightfield{};
        return false;
    }
    std::vector<float> heights;
    std::string error;
    if (!Heightmap::ToHeights(source.image, collider.heightScale, heights, error) ||
        !field.Build(source.image.width, source.image.depth, collider.thickness, std::move(heights))) {
        // Not a cached picture's fault and not a file's: a thickness or a scale Build refuses (CheckNumbers has already turned away the two that are not numbers, so this is
        // a surface Build itself will not take). The key holds the failure, which is said once like the file's.
        SUPERSONIC_LOG_ERROR("HeightfieldCache") << "No heightfield from " << collider.sourcePath << ": " << (error.empty() ? "the grid was refused" : error);
        field = Heightfield{};
        return false;
    }
    ++m_fieldBuilds;
    return true;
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
            if (picture != m_images.end()) {
                picture->second.lastUsed = m_generation;
                picture->second.lastSeen = m_viewGeneration;
            }
        }
        existing->second.lastUsed = m_generation;
        // An entry that failed to build is left INVALID rather than removed, so
        // a collider with a bad width costs one rejected build instead of one
        // per fixed step forever.
        return existing->second.grid.valid() ? &existing->second.grid : nullptr;
    }

    Field& entry = m_fields[Key{collider.sourcePath, view.width, view.depth, view.heightScale, view.thickness}];
    entry.lastUsed = m_generation;
    return buildInto(collider, shape.sourced, shape.width, shape.depth, entry.grid) ? &entry.grid : nullptr;
}

const Heightfield* HeightfieldCache::Read(const HeightfieldColliderComponent& collider) {
    const SourceShape shape = shapeOf(collider);
    if (!CheckNumbers(collider)) return nullptr;

    const KeyView view{collider.sourcePath, shape.sourced ? shape.width : collider.width, shape.sourced ? shape.depth : collider.depth, collider.heightScale,
                       collider.thickness};
    const auto existing = m_fields.find(view);
    // Nothing is stamped: a reader does not keep a grid alive, and it is the solver's asking that does.
    if (existing != m_fields.end()) return existing->second.grid.valid() ? &existing->second.grid : nullptr;

    return buildInto(collider, shape.sourced, shape.width, shape.depth, m_scratch) ? &m_scratch : nullptr;
}

const Heightfield* HeightfieldCache::View(const HeightfieldColliderComponent& collider) {
    const SourceShape shape = shapeOf(collider);
    if (!CheckNumbers(collider)) return nullptr;

    const KeyView view{collider.sourcePath, shape.sourced ? shape.width : collider.width, shape.sourced ? shape.depth : collider.depth, collider.heightScale,
                       collider.thickness};
    // A terrain on screen keeps its picture through TrimViews, as one the solver asks for does. Only lastSeen: the solver's recency (lastUsed) is not the view's to touch.
    if (shape.sourced) {
        const auto picture = m_images.find(ImageKeyView{collider.sourcePath, shape.width, shape.depth});
        if (picture != m_images.end()) picture->second.lastSeen = m_viewGeneration;
    }
    auto viewed = m_viewed.find(view);
    const auto held = m_fields.find(view);
    if (held != m_fields.end()) {
        // Nothing is stamped (the view keeps nothing of the solver's alive), and a copy of the view's from before the solver had the grid is let go.
        if (viewed != m_viewed.end()) m_viewed.erase(viewed);
        return held->second.grid.valid() ? &held->second.grid : nullptr;
    }
    if (viewed == m_viewed.end()) {
        viewed = m_viewed.emplace(Key{collider.sourcePath, view.width, view.depth, view.heightScale, view.thickness}, Field{}).first;
        // A grid that cannot be built is kept invalid, as the solver's is: one refusal, not one a frame.
        buildInto(collider, shape.sourced, shape.width, shape.depth, viewed->second.grid);
    }
    viewed->second.lastUsed = m_viewGeneration;
    return viewed->second.grid.valid() ? &viewed->second.grid : nullptr;
}

void HeightfieldCache::TrimViews() {
    ++m_viewGeneration;
    // What was asked for in either of the two passes before this one stays. Two, because a frame of the editor can have two (the debug view, and the Collider tool's outline
    // of the selected entity): with one, the tool's pass lets go of everything the debug view looked at the frame before, and it is built, or read, again on every frame.
    const auto lapsed = [this](uint64_t pass) { return pass + 2 < m_viewGeneration; };
    // The pictures, past the cap: in edit mode the view runs every frame and no Trim does, so nothing else would let go of a file that is no longer looked at.
    if (m_images.size() > kMaxImages) {
        for (auto it = m_images.begin(); it != m_images.end();) {
            if (lapsed(it->second.lastSeen)) it = m_images.erase(it);
            else ++it;
        }
    }
    uint64_t bytes = 0;
    for (const auto& entry : m_viewed) bytes += static_cast<uint64_t>(entry.second.grid.heights().size()) * sizeof(float);
    if (m_viewed.size() < kMaxFields && bytes <= kMaxFieldBytes) return;
    for (auto it = m_viewed.begin(); it != m_viewed.end();) {
        if (lapsed(it->second.lastUsed)) it = m_viewed.erase(it);
        else ++it;
    }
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
    for (auto it = m_viewed.begin(); it != m_viewed.end();) {
        if (it->first.source == path) {
            it = m_viewed.erase(it);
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
    for (const auto& entry : m_fields) bytes += static_cast<uint64_t>(entry.second.grid.heights().size()) * sizeof(float);
    return bytes;
}

void HeightfieldCache::Trim() {
    ++m_generation;

    // Over either bound, the grids nobody asked for in the step before go, and the ones it asked for stay however far over the bound that leaves the cache: a scene that
    // needs more than the budget every step would otherwise build every grid again every step (see the declaration). A slider writes a new scale every frame it moves, so
    // what a step asked for is one new grid and the budget does what it is for, which is to let the old values go. (The bytes are the other bound: thirty-one grids of a
    // 2049 x 2049 map are half a gigabyte.)
    if (m_fields.size() >= kMaxFields || FieldBytes() > kMaxFieldBytes) {
        for (auto it = m_fields.begin(); it != m_fields.end();) {
            if (it->second.lastUsed + 1 < m_generation) it = m_fields.erase(it);
            else ++it;
        }
    }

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
        digest.width = source.image.width;
        digest.depth = source.image.depth;
    }
    return digest;
}

HeightfieldCache& HeightfieldCache::For(entt::registry& registry) {
    if (auto* existing = registry.ctx().find<HeightfieldCache>()) return *existing;
    return registry.ctx().emplace<HeightfieldCache>();
}

} // namespace Supersonic
