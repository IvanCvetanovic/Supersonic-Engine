#pragma once

#include <cstdint>
#include <string>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/MeshData.hpp"

namespace Supersonic {

// A world-space nine-slice sprite (S15): a panel, a bar, a speech balloon or a
// ground strip whose CORNERS keep their size while its edges and middle stretch
// to fit a box of any size.
//
// The picture is the entity's MaterialComponent albedo, as a sprite's and a
// tilemap's is; the entity needs a RenderableComponent and no MeshComponent (it
// ignores one). The geometry is ONE mesh of up to nine quads, baked from this
// component and the texture's pixel size, written through the mesh registry
// under a key of its own (NineSliceSystem::MeshKey) and replaced when anything
// it depends on changes.
//
// SIZE IS THE BOX, SCALE IS NOT. The entity's scale multiplies the whole mesh,
// corners included, so a nine-slice resized by scaling stretches its corners
// and is a plain sprite. The editor's scale tool therefore writes `size` for an
// entity that has this component and leaves its scale alone
// (NineSliceSystem::SizeAfterScale); a game resizes the box through `size`.
//
// Authored data and render state only: it is not in the state hash, as a
// sprite's draw order is not.
struct NineSliceComponent {
    // The box, in world units, before the entity's scale.
    glm::vec2 size{1.0f, 1.0f};

    // How much of each edge of the TEXTURE is border, in texture pixels. All
    // zero is a plain quad. Four numbers because a frame is rarely square.
    struct Border {
        float left{0.0f};
        float top{0.0f};
        float right{0.0f};
        float bottom{0.0f};

        bool any() const { return left > 0.0f || top > 0.0f || right > 0.0f || bottom > 0.0f; }
        bool operator==(const Border&) const = default;
    };
    Border border;
    // The edges and the middle are repeated at the size they have in the picture instead of stretched (UICanvas::TileNine); with no border the whole picture is.
    bool tiled{false};

    // Texture pixels per world unit: a corner of `border` pixels is
    // border / pixelsPerUnit units wide. 16 is what the Tiled import uses.
    float pixelsPerUnit{16.0f};

    // Where the entity's origin is in the box: (0,0) the bottom-left corner,
    // (0.5,0.5) the middle, (1,1) the top-right. The box is rotated and scaled
    // about it.
    glm::vec2 pivot{0.5f, 0.5f};

    // ---- Renderer scratch, unpersisted (the tilemap's, for the same reasons) --
    uint64_t bakedHash{0};
    static constexpr uint32_t kNoMesh = 0xFFFFFFFFu;  // MeshRegistry::kInvalidMesh; the system asserts it
    uint32_t meshID{kNoMesh};

    // The entity the two numbers above were made for. A component copied whole onto another entity (a game's registry.emplace<NineSliceComponent>(b,
    // registry.get<NineSliceComponent>(a))) carries the original's hash and mesh id, would match its own hash, and would draw the ORIGINAL's mesh and follow
    // every resize of it. NineSliceSystem::Sync trusts the scratch only on the entity it was made for, and starts the copy from nothing.
    entt::entity bakedFor{entt::null};
};

// Turns a NineSliceComponent into the mesh that draws it and keeps that mesh
// current. The shape is TilemapSystem's: a pure Bake, a content hash, a key per
// entity, and a Sync that is a template over the things that own the buffers,
// so a suite hands it fakes (a MeshRegistry and a TextureRegistry need a
// device, and no suite can build one).
class NineSliceSystem {
public:
    // What one bake did, for the log and the inspector.
    struct BakeReport {
        // Quads written: 9 for a box with room for all of its corners, fewer
        // when an edge has no border (a strip is 3 or 6), 1 for a plain quad,
        // and as many as there are tiles when `tiled`.
        uint32_t patches{0};

        // A border was asked for and the box could not hold it: the box is
        // smaller than its own corners, or a border is wider than the texture.
        // The mesh is ONE quad over the whole box, uvs 0 to 1, which is a legible
        // symptom (the picture smeared); shrinking the corners to fit would
        // silently redesign the art. UICanvas::SliceNine refuses the same cases.
        bool stretched{false};
        // `tiled`, and the box would need more than UICanvas::kMaxTiledPatches: drawn stretched.
        bool tileCapped{false};
    };

    // The geometry. `textureWidth` and `textureHeight` are the texture's pixel
    // size (TextureRegistry::PixelSize), 0 when unknown, which draws the plain
    // quad: the borders cannot be turned into uvs without it.
    //
    // The box is [0, size] in UICanvas::SliceNine's space (y down from the top
    // edge), the corner is border / pixelsPerUnit, and the result is moved by
    // the pivot and flipped into the mesh's y-up space, so patch (column, row) of
    // the picture lands where it looks. One quad per patch in ModelLoader's
    // GenerateQuad order and winding, +Z normal, white colour, v zero along the
    // top edge of the image.
    //
    // False, with `out` empty, for a size that is not finite and positive on
    // both axes, and for numbers that are each finite and overflow a float
    // between them (a pivot of 3e38, a box of 1e30 about a pivot of 1e30), so
    // that no vertex, tangent or bound holds an infinity: there is nothing to
    // draw, and an empty mesh must never reach an upload
    // (MeshRegistry::Upload answers one with the fallback cube).
    static bool Bake(const NineSliceComponent& slice, uint32_t textureWidth, uint32_t textureHeight,
                     MeshData& out, BakeReport* report = nullptr);

    // True when every number a mesh hands the GPU is finite: each vertex's position, uv and tangent, and the bounds. It is what Bake asks of its own result
    // (above), public so that each of its four checks can be held on its own: for an input a caller can build, a position that is not finite also makes a tangent
    // that is not (computeTangents turns an infinite edge into NaN), so a check that was deleted would be seen by no bake.
    static bool MeshIsFinite(const MeshData& mesh);

    // Everything Bake reads and nothing else, over the component's authored
    // fields and the texture size. Never zero: zero means "never baked".
    static uint64_t ContentHash(const NineSliceComponent& slice, uint32_t textureWidth,
                                uint32_t textureHeight);

    // The mesh-registry key of an entity's mesh: by entity INDEX, as the
    // tilemap's is, so an edit replaces the mesh behind one id. A prefix of its
    // own, so it can never be a tilemap's key.
    static std::string MeshKey(entt::entity entity);

    // The new box after the scale tool turned an entity's scale from
    // `scaleBefore` to `scaleAfter`: each axis of `size` times the ratio of the
    // absolute values, so the box grows as the scale tool says and the scale
    // itself stays where it was. An axis whose old or new scale is zero, or not
    // finite, keeps its size (there is no ratio to take, and a scale dragged
    // through zero must not collapse the box for good), and a flipped scale
    // grows the box as its length does: the ratio is of the absolute values, so
    // the result is never negative.
    static glm::vec2 SizeAfterScale(const glm::vec2& size, const glm::vec3& scaleBefore,
                                    const glm::vec3& scaleAfter);

    // One drag of the editor's scale tool over a nine-slice. ImGuizmo does not report a scale step; it reports the scale CUMULATIVE since the drag
    // began (the matrix it hands back has the lengths the entity had when the mouse went down times the factor the mouse has made so far), so a
    // box grown frame by frame from its CURRENT size, by that factor each frame, compounds: a drag to twice the size would end at several times it.
    // The drag remembers the size the box had when it began and every frame is that size times the frame's ratio.
    //
    // Pure and per panel: `Frame` starts a drag on its first call (or when the entity is not the one the drag began on) and answers the box for
    // that frame; `End` is called on every frame the tool is not in use.
    struct ScaleDrag {
        bool active{false};
        entt::entity entity{entt::null};
        glm::vec2 startSize{1.0f, 1.0f};

        glm::vec2 Frame(entt::entity who, const glm::vec2& currentSize, const glm::vec3& scaleBefore, const glm::vec3& scaleAfter);
        void End() {
            active = false;
            entity = entt::null;
        }
    };

    // Connects, once per registry, the listener that hands a renderable back to the resource loop when its nine-slice component goes (removed in the Inspector, or by
    // code). Without it the renderable keeps the mesh of the box that was there: the resource signature does not see a nine-slice, so nothing would re-resolve the entity
    // until some other upload moved the mesh generation. The listener drops the entity's mesh id and its resolved signature, so the next resolve gives it what it would
    // draw had it never had the component (its MeshComponent's mesh, or the built-in cube). `Sync` calls it, so a registry that has a slice has the listener.
    static void WatchRemovals(entt::registry& registry);

    // Brings every nine-slice's mesh up to date. `Meshes` has Find(key) -> id or
    // kNoMesh, Upload(key, data) -> id and Replace(id, data); `Textures` has
    // PixelSize(id, width, height) -> bool.
    //
    // Called AFTER the resource loop of RenderSystem::SyncResources, because it
    // reads the renderable's albedo id and that loop is what resolves it: run
    // before, a nine-slice's first frame would bake against the white texture's
    // 1x1. It writes the renderable's meshID and bounds itself, for the same
    // reason (the loop's own refresh of the bounds has already passed).
    //
    // The decisions are the tilemap's: unchanged hash costs the hash and hands
    // the mesh over; changed is baked and uploaded (first sight) or replaced; one
    // that bakes to nothing is handed kNoMesh with the bounds of a fresh
    // renderable, and keeps its old mesh in its slot (the registry never recycles
    // an id).
    template <class Meshes, class Textures>
    static void Sync(entt::registry& registry, Meshes& meshes, const Textures& textures) {
        WatchRemovals(registry);

        // A switched-off slice is not drawn (the draw gather skips it), so it is not baked or uploaded either; the first frame it is drawn pays for it.
        const bool anyInactive = Activation::Any(registry);

        auto view = registry.view<NineSliceComponent, RenderableComponent>();
        for (auto entity : view) {
            if (anyInactive && !Activation::IsActive(registry, entity)) continue;
            auto& slice = view.get<NineSliceComponent>(entity);
            auto& renderable = view.get<RenderableComponent>(entity);

            // The scratch is another entity's when the component was copied onto this one: its hash would match and its mesh id be this entity's for ever, so the
            // two would share one mesh and follow each other's resizes. Start from nothing, and the bake below uploads a mesh under THIS entity's key.
            if (slice.bakedFor != entity) {
                slice.bakedHash = 0;
                slice.meshID = NineSliceComponent::kNoMesh;
                slice.bakedFor = entity;
            }

            // The picture's size, 0 by 0 when the registry does not know it (a path that has not loaded, an id that names nothing): Bake draws a
            // plain quad for that, and the next frame that knows the size rebakes, because the size is in the hash.
            uint32_t textureWidth = 0;
            uint32_t textureHeight = 0;
            if (!textures.PixelSize(renderable.albedoTextureID, textureWidth, textureHeight)) {
                textureWidth = 0;
                textureHeight = 0;
            }

            const uint64_t hash = ContentHash(slice, textureWidth, textureHeight);
            if (hash == slice.bakedHash) {
                // Written every frame, as the tilemap's is: the renderable can be removed and added again in the inspector, at which point it
                // holds the cube again and the slice still hashes as baked.
                renderable.meshID = slice.meshID;
                continue;
            }

            const std::string key = MeshKey(entity);
            const uint32_t existing = meshes.Find(key);

            MeshData data;
            if (!Bake(slice, textureWidth, textureHeight, data)) {
                slice.meshID = NineSliceComponent::kNoMesh;

                // Nothing refreshes the bounds while the id is invalid, so an emptied slice would keep the box of its last bake and stay
                // pickable across what it no longer draws. Back to what a fresh renderable holds.
                const RenderableComponent fresh;
                renderable.localBoundsMin = fresh.localBoundsMin;
                renderable.localBoundsMax = fresh.localBoundsMax;
            } else {
                if (existing == NineSliceComponent::kNoMesh) {
                    slice.meshID = meshes.Upload(key, data);
                } else {
                    // Replace bumps the registry's generation, so every entity re-resolves next frame and the shadow cache rebuilds: right, the
                    // silhouette changed, and paid only on the frames a slice changes. The slot is kept (the registry never recycles an id).
                    meshes.Replace(existing, data);
                    slice.meshID = existing;
                }

                // Written here and not left to the resource loop's refresh: that loop runs BEFORE this and has already passed, so for the frame
                // of a change the box would be the last one's.
                renderable.localBoundsMin = data.boundsMin;
                renderable.localBoundsMax = data.boundsMax;
            }

            renderable.meshID = slice.meshID;
            slice.bakedHash = hash;
        }
    }
};

} // namespace Supersonic
