#include "core/NineSliceSystem.hpp"

#include <algorithm>
#include <cmath>

#include "core/UICanvas.hpp"
#include "renderer/MeshRegistry.hpp"

namespace Supersonic {

// The component carries its own copy of the sentinel because it does not
// include the renderer, as TilemapComponent does.
static_assert(NineSliceComponent::kNoMesh == MeshRegistry::kInvalidMesh,
              "NineSliceComponent::kNoMesh must be MeshRegistry::kInvalidMesh");

namespace {

// One quad over [min, max] (mesh space, y up) with the texture window [uvMin, uvMax] (v zero along the TOP edge, so uvMin.y is the top):
// GenerateQuad's corner order, bottom-left, bottom-right, top-right, top-left, +Z, white, and its winding.
void addQuad(MeshData& out, const glm::vec2& min, const glm::vec2& max, const glm::vec2& uvMin, const glm::vec2& uvMax) {
    const auto base = static_cast<uint32_t>(out.vertices.size());
    const glm::vec3 normal(0.0f, 0.0f, 1.0f);
    const glm::vec3 white(1.0f);
    out.vertices.push_back({{min.x, min.y, 0.0f}, normal, white, {uvMin.x, uvMax.y}});
    out.vertices.push_back({{max.x, min.y, 0.0f}, normal, white, {uvMax.x, uvMax.y}});
    out.vertices.push_back({{max.x, max.y, 0.0f}, normal, white, {uvMax.x, uvMin.y}});
    out.vertices.push_back({{min.x, max.y, 0.0f}, normal, white, {uvMin.x, uvMin.y}});

    out.indices.push_back(base + 0);
    out.indices.push_back(base + 1);
    out.indices.push_back(base + 2);
    out.indices.push_back(base + 2);
    out.indices.push_back(base + 3);
    out.indices.push_back(base + 0);
}

// In the registry's context once the listener is connected, so that connecting it is one lookup a frame and a registry is never connected twice.
struct RemovalWatch {};

// EnTT calls this BEFORE the component goes, for a remove, a destroy of the entity and a clear of the registry alike. In the last two the renderable may already be
// gone or is about to be: try_get answers either way, and what is written to one that is about to go is never read.
void onSliceDestroyed(entt::registry& registry, entt::entity entity) {
    if (auto* renderable = registry.try_get<RenderableComponent>(entity)) {
        renderable->meshID = MeshRegistry::kInvalidMesh;
        // Zero is what "never resolved" means, so the next SyncResources resolves the entity again: a MeshComponent's mesh, a game's own geometry, or (for a renderable
        // that holds the invalid id and has none of those) the built-in cube.
        renderable->resourceSignature = 0;
    }
}

} // namespace

// Whether every number a vertex or the bounds hold is finite. The codec accepts any finite number, and a pivot times a size, or a cut line's distance from
// an origin that far away, can leave a float's range: an infinity in a vertex poisons the bounds the cull and the shadow cache read.
bool NineSliceSystem::MeshIsFinite(const MeshData& mesh) {
    for (const Vertex& v : mesh.vertices) {
        for (int axis = 0; axis < 3; ++axis) {
            if (!std::isfinite(v.pos[axis])) return false;
        }
        if (!std::isfinite(v.texCoord.x) || !std::isfinite(v.texCoord.y)) return false;
        for (int axis = 0; axis < 4; ++axis) {
            if (!std::isfinite(v.tangent[axis])) return false;
        }
    }
    for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(mesh.boundsMin[axis]) || !std::isfinite(mesh.boundsMax[axis])) return false;
    }
    return true;
}

void NineSliceSystem::WatchRemovals(entt::registry& registry) {
    if (registry.ctx().contains<RemovalWatch>()) return;
    registry.ctx().emplace<RemovalWatch>();
    registry.on_destroy<NineSliceComponent>().connect<&onSliceDestroyed>();
}

bool NineSliceSystem::Bake(const NineSliceComponent& slice, uint32_t textureWidth, uint32_t textureHeight,
                           MeshData& out, BakeReport* report) {
    out.clear();
    BakeReport scratch;
    BakeReport& result = report != nullptr ? *report : scratch;
    result = BakeReport{};

    // Nothing to draw, and an empty mesh must never reach an upload: MeshRegistry::Upload answers one with the fallback cube.
    const glm::vec2 size = slice.size;
    if (!std::isfinite(size.x) || !std::isfinite(size.y) || !(size.x > 0.0f) || !(size.y > 0.0f)) return false;

    // A pivot that is not a number is the middle on that axis: it moves the box and nothing else, so the box is still the box.
    const float pivotX = std::isfinite(slice.pivot.x) ? slice.pivot.x : 0.5f;
    const float pivotY = std::isfinite(slice.pivot.y) ? slice.pivot.y : 0.5f;

    // SliceNine works in a space that runs down from the box's top edge, as a screen does. The mesh runs up, and has its origin at the pivot:
    // x - pivot * size across, and (1 - pivot) * size - y up. Each cut line is mapped ONCE (a patch copies its edges from the same four
    // numbers), so two patches that share an edge share its coordinates bit for bit and the GPU's rasteriser leaves no crack between them.
    const float originX = pivotX * size.x;
    const float originY = (1.0f - pivotY) * size.y;
    const auto toMeshX = [originX](float x) { return x - originX; };
    const auto toMeshY = [originY](float y) { return originY - y; };

    // A box whose numbers overflow (a pivot of 3e38, a size of 1e30 about a pivot of 1e30) is nothing to draw, as a size that is not a number is: the mesh
    // and the report are left empty, so no upload sees it.
    const auto finishedOrNothing = [&]() {
        if (MeshIsFinite(out)) return true;
        out.clear();
        result = BakeReport{};
        return false;
    };

    const bool sizeKnown = textureWidth > 0 && textureHeight > 0;
    const bool borderAsked = sizeKnown && slice.border.any();

    if (borderAsked || (sizeKnown && slice.tiled)) {
        // A border or a unit that is not a usable number cannot be turned into units: the same symptom as a box too small for its corners, and
        // for the same reason (shrinking, or guessing, would redesign the art). SliceNine reads a NaN as "fits", so it is refused here.
        const bool usable = std::isfinite(slice.pixelsPerUnit) && slice.pixelsPerUnit > 0.0f &&
                            std::isfinite(slice.border.left) && std::isfinite(slice.border.top) &&
                            std::isfinite(slice.border.right) && std::isfinite(slice.border.bottom);
        UICanvas::UIPatch nine[9];
        std::vector<UICanvas::UIPatch> tiles;
        const UICanvas::UIPatch* patches = nine;
        int count = 0;
        if (usable) {
            const UIRect box{glm::vec2(0.0f), size};
            const glm::vec2 picture(static_cast<float>(textureWidth), static_cast<float>(textureHeight));
            if (slice.tiled) {
                count = UICanvas::TileNine(box, picture, slice.border.left, slice.border.top, slice.border.right, slice.border.bottom, 1.0f / slice.pixelsPerUnit,
                                           tiles, glm::vec2(0.0f), glm::vec2(1.0f), &result.tileCapped);
                patches = tiles.data();
            } else {
                count = UICanvas::SliceNine(box, picture, slice.border.left, slice.border.top, slice.border.right, slice.border.bottom, 1.0f / slice.pixelsPerUnit,
                                            nine);
            }
        }

        if (count > 0) {
            out.vertices.reserve(static_cast<size_t>(count) * 4);
            out.indices.reserve(static_cast<size_t>(count) * 6);
            for (int i = 0; i < count; ++i) {
                const UICanvas::UIPatch& patch = patches[i];
                // The patch's top edge (the smaller y of the screen-space rect) is the mesh's top, the larger y its bottom.
                addQuad(out, glm::vec2(toMeshX(patch.rect.min.x), toMeshY(patch.rect.max.y)),
                        glm::vec2(toMeshX(patch.rect.max.x), toMeshY(patch.rect.min.y)), patch.uvMin, patch.uvMax);
            }
            result.patches = static_cast<uint32_t>(count);
            out.computeBounds();
            out.computeTangents();
            return finishedOrNothing();
        }
        result.stretched = borderAsked;
    }

    // One quad over the whole box showing the whole picture: no border was asked for, the texture's size is not known yet, or the border
    // could not be honoured (and `stretched` says which).
    addQuad(out, glm::vec2(toMeshX(0.0f), toMeshY(size.y)), glm::vec2(toMeshX(size.x), toMeshY(0.0f)),
            glm::vec2(0.0f, 0.0f), glm::vec2(1.0f, 1.0f));
    result.patches = 1;
    out.computeBounds();
    out.computeTangents();
    return finishedOrNothing();
}

uint64_t NineSliceSystem::ContentHash(const NineSliceComponent& slice, uint32_t textureWidth, uint32_t textureHeight) {
    // FNV-1a over the numbers Bake reads and nothing else, as the tilemap's is: the scratch fields are left out on purpose (hashing bakedHash
    // into the hash it is compared against would never match). Every float by its bits, in a fixed order: a transposed pair of borders or
    // sizes is a different hash, which a sum would not say.
    uint64_t hash = 14695981039346656037ull;
    const auto mix = [&hash](const void* data, size_t bytes) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < bytes; ++i) {
            hash ^= p[i];
            hash *= 1099511628211ull;
        }
    };

    mix(&slice.size.x, sizeof(float));
    mix(&slice.size.y, sizeof(float));
    mix(&slice.border.left, sizeof(float));
    mix(&slice.border.top, sizeof(float));
    mix(&slice.border.right, sizeof(float));
    mix(&slice.border.bottom, sizeof(float));
    mix(&slice.pixelsPerUnit, sizeof(float));
    mix(&slice.pivot.x, sizeof(float));
    mix(&slice.pivot.y, sizeof(float));
    mix(&textureWidth, sizeof(uint32_t));
    mix(&textureHeight, sizeof(uint32_t));
    if (slice.tiled) mix(&slice.tiled, sizeof(slice.tiled));

    // Zero means "never baked", which is what a fresh component's bakedHash holds.
    return hash == 0 ? 1 : hash;
}

std::string NineSliceSystem::MeshKey(entt::entity entity) {
    return "nineslice:" + std::to_string(static_cast<uint32_t>(entt::to_entity(entity)));
}

glm::vec2 NineSliceSystem::SizeAfterScale(const glm::vec2& size, const glm::vec3& scaleBefore, const glm::vec3& scaleAfter) {
    // The ratio of the two scales' lengths on one axis, or the size untouched when there is no ratio to take: a scale that is zero (before:
    // nothing to divide by; after: the box would collapse for good, and a scale dragged through zero is not a request for that) or not finite.
    const auto axis = [](float length, float before, float after) {
        if (!std::isfinite(before) || !std::isfinite(after) || before == 0.0f || after == 0.0f) return length;
        return length * (std::fabs(after) / std::fabs(before));
    };
    return glm::vec2(axis(size.x, scaleBefore.x, scaleAfter.x), axis(size.y, scaleBefore.y, scaleAfter.y));
}

glm::vec2 NineSliceSystem::ScaleDrag::Frame(entt::entity who, const glm::vec2& currentSize, const glm::vec3& scaleBefore, const glm::vec3& scaleAfter) {
    // A drag begins at the first frame, and again when the tool is on another entity than the drag began on (a selection that changed under it).
    if (!active || entity != who) {
        active = true;
        entity = who;
        startSize = currentSize;
    }
    return SizeAfterScale(startSize, scaleBefore, scaleAfter);
}

} // namespace Supersonic
