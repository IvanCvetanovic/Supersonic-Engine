#pragma once

#include <cstdint>
#include <iterator>
#include <string>
#include <unordered_map>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/Log.hpp"
#include "core/MeshData.hpp"

namespace Supersonic {

class Heightfield;

// A game's choice, kept in the registry's context: how many vertices ONE heightmap mesh may have. The default is 1025 x 1025, which is 84 MB of
// vertices and 25 MB of indices on the GPU; a terrain bigger than that is refused with a sentence that names its size, because a mesh that size
// uploaded in one transfer is a hitch of its own and a map that really is bigger wants chunks (not built: its own item). A game that has measured its
// target machine raises the number here, on purpose, and the engine says nothing more about it.
struct HeightmapMeshSettings {
    uint32_t maxVertices{1050625};
};

// What is left in the registry for a heightmap mesh between frames: the id of the mesh an entity has, and the key of what it was baked from. It is runtime
// state, in no scene, in no hash and in no snapshot, and it is pruned of an entity that is gone (HeightmapTerrainSystem::Sync).
struct HeightmapMeshState {
    struct Entry {
        uint64_t key{0};                     // what the mesh was last baked from; 0 means never baked
        uint32_t meshID{0xffffffffu};        // MeshRegistry::kInvalidMesh until there is one
        bool said{false};                    // a refusal for this key has been logged
    };
    std::unordered_map<entt::entity, Entry> entries;
};

// Turns the heights a HeightfieldColliderComponent describes into the mesh that draws them, and keeps that mesh current: the terrain you can SEE for a
// terrain whose surface is a picture (S25), where the "Terrain" primitive is only ever the sine hills.
//
// The split is the tilemap's (core/TilemapSystem.hpp), for the same reason. `Bake` is the geometry, pure, and it bakes FROM THE COLLIDER'S OWN GRID, the
// `Heightfield` the solver collides with, so the mesh and the collider are one array and a vertex is the collider's vertex to the last bit: there is no second
// description of the surface to drift (the cure SampleHeight was extracted for, and the reason `test_heightfield` compares them with `!=`). `Sync` is the
// bookkeeping, a template over whatever owns the buffers so a suite can hand it a fake that records what it was asked to do.
//
// The mesh is a primitive, not a component: a `MeshComponent` whose `primitiveType` is "Heightmap", on an entity that also has the collider, whose `Source`,
// `Width`, `Depth` and `HeightScale` it reads. An empty `Source` is the procedural field, so the primitive draws what the collider is whichever way the
// collider is made.
class HeightmapTerrainSystem {
public:
    // The MeshComponent::primitiveType this system owns.
    static constexpr const char* kPrimitive = "Heightmap";

    // The default of HeightmapMeshSettings::maxVertices (1025 x 1025).
    static constexpr uint32_t kMaxVertices = 1050625;

    // What one bake did, for the log and the inspector.
    struct BakeReport {
        uint32_t vertices{0};
        uint32_t triangles{0};
        // True when the grid was refused for its size (and `why` says it), as against a grid that is not there.
        bool tooLarge{false};
        std::string why;
    };

    // True for a MeshComponent whose geometry this system decides: the one place the question is asked, by the sync and by the render system's resolve.
    static bool Owns(const MeshComponent* mesh);

    // One vertex per grid vertex, at Heightfield::VertexAt (so the grid's own centring and the collider's own heights), white, with the normal the central
    // difference of its neighbours gives (one-sided on an edge), texture coordinates that run 0 to 1 over the whole map, and the triangles of
    // TerrainGenerator::GenerateTerrainMesh in its winding ((TL, BL, TR) and (TR, BL, BR)), then tangents and bounds as every mesh has them. False when the grid is
    // not valid or has more than `maxVertices` vertices; `out` is cleared either way, and a false here must never reach an upload (MeshRegistry::Upload answers
    // an empty mesh with the fallback cube, which is not what a refused terrain looks like).
    static bool Bake(const Heightfield& field, MeshData& out, uint32_t maxVertices = kMaxVertices, BakeReport* report = nullptr);

    // What the mesh depends on, cheaply and without baking: the file's content (or the procedural field's size), the scale, the size a raw file is read at and
    // the cap. Never zero, because zero is what "never baked" means. A collider's thickness is not in it: the mesh does not draw the solid below the surface.
    static uint64_t ChangeKey(const entt::registry& registry, const HeightfieldColliderComponent& collider, uint32_t maxVertices);

    // The MeshRegistry key for an entity's terrain: by entity index, so an edit replaces the mesh behind one id (the tilemap's choice and its cost).
    static std::string MeshKey(entt::entity entity);

    // The solver reads the LARGEST axis of a terrain's scale (PhysicsSystem's gather) and the mesh draws all three, so a scale that is not the same on every axis
    // is a terrain you see and a terrain you collide with that disagree. Empty for a uniform scale (to a part in a thousand); otherwise the sentence the inspector
    // shows and the log says once. Pure.
    static std::string NonUniformScaleWarning(const glm::vec3& scale);

    // ---- What the editor needs, pure so that a suite holds it and the ImGui layer stays thin ----------------------------------------------------------------

    // What a drop of a file on a heightfield collider did. `accepted` is false (and the collider is untouched) for a file that is not a heightmap by its extension;
    // `inferred` is true when the collider's Width and Depth were set from the file's length (a raw file that holds a square); `note` is the sentence the inspector shows.
    struct SourceAdoption {
        bool accepted{false};
        bool inferred{false};
        std::string note;
    };
    // `fileBytes` is the file's length as the editor read it, 0 when it could not (then a raw file's size is not inferred). A PNG says its own size, so its
    // Width and Depth are left alone; a raw file's are set from its length at AUTHOR time when it holds a square, and left alone when it does not (the decoder
    // refuses a raw file whose length is not 2 x Width x Depth, with both numbers, and says what square it would be).
    static SourceAdoption AdoptSource(HeightfieldColliderComponent& collider, const std::string& path, uint64_t fileBytes);

    // What the inspector shows of a collider's source, read through the registry's cache (the grid the solver and the mesh use, so it costs a lookup).
    struct SourceSummary {
        enum class State { Procedural, Decoded, Failed };
        State state{State::Procedural};
        uint32_t width{0};         // the grid's size: the file's when Decoded, the collider's when Procedural
        uint32_t depth{0};
        uint64_t contentHash{0};   // Decoded only: what the state hash folds for this collider
        std::string text() const;  // "1025 x 1025 samples, content hash 0123456789abcdef", the procedural field's size, or the refusal's pointer to the log
    };
    static SourceSummary Summarize(entt::registry& registry, const HeightfieldColliderComponent& collider);

    // Brings every heightmap entity's mesh up to date, before the renderer resolves what each entity draws. `Meshes` needs what the tilemap's needs:
    // Find(key) -> id or MeshRegistry::kInvalidMesh, Upload(key, data) -> id, Replace(id, data). An entity whose key matches its last bake is handed its mesh
    // and costs a lookup; one that has changed is baked and uploaded (first sight) or replaced; one that bakes to nothing (no collider, a file that is not
    // there, a grid over the cap) is handed the invalid id, which the draw loop skips, and its mesh, if it had one, stays where it is (the registry never
    // recycles an id). Switched-off entities are skipped. A refusal is logged once per change of what was asked, and a non-uniform scale once per entity.
    template <class Meshes>
    static void Sync(entt::registry& registry, Meshes& meshes);
};

// ---- Sync, in the header because it is a template ----------------------------------------------------------------------------------------------------------

template <class Meshes>
void HeightmapTerrainSystem::Sync(entt::registry& registry, Meshes& meshes) {
    constexpr uint32_t kNoMesh = 0xffffffffu;   // MeshRegistry::kInvalidMesh, which this header does not include

    HeightmapMeshState* state = registry.ctx().template find<HeightmapMeshState>();

    // A world with no heightmap entity costs one view walk, and allocates nothing.
    bool any = false;
    for (auto entity : registry.view<MeshComponent, RenderableComponent>()) {
        if (Owns(&registry.get<MeshComponent>(entity))) { any = true; break; }
    }
    if (!any && (state == nullptr || state->entries.empty())) return;
    if (state == nullptr) state = &registry.ctx().template emplace<HeightmapMeshState>();

    const HeightmapMeshSettings* settings = registry.ctx().template find<HeightmapMeshSettings>();
    const uint32_t maxVertices = settings != nullptr ? settings->maxVertices : kMaxVertices;
    const bool anyInactive = Activation::Any(registry);

    // Entities that stopped being heightmap terrains (destroyed, the primitive changed, the MeshComponent removed) forget what they were baked from; the mesh
    // stays in its slot. One that still lives and still holds the terrain's mesh is handed back to the resolve loop (the nine-slice's removal does the same): the
    // invalid id and a signature of zero, so that the loop right after this decides what it draws now, the mesh its component names or the built-in cube.
    for (auto it = state->entries.begin(); it != state->entries.end();) {
        const entt::entity entity = it->first;
        const bool valid = registry.valid(entity);
        const bool owned = valid && Owns(registry.try_get<MeshComponent>(entity)) && registry.all_of<RenderableComponent>(entity);
        if (owned) {
            ++it;
            continue;
        }
        if (valid) {
            if (auto* renderable = registry.try_get<RenderableComponent>(entity); renderable != nullptr && renderable->meshID == it->second.meshID) {
                renderable->meshID = kNoMesh;
                renderable->resourceSignature = 0;
            }
        }
        it = state->entries.erase(it);
    }
    // The last terrain to leave was handed back above like any other; with none left there is nothing more to do.
    if (!any) return;

    for (auto entity : registry.view<MeshComponent, RenderableComponent>()) {
        auto& mesh = registry.get<MeshComponent>(entity);
        if (!Owns(&mesh)) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        auto& renderable = registry.get<RenderableComponent>(entity);

        const bool firstSight = state->entries.find(entity) == state->entries.end();
        HeightmapMeshState::Entry& entry = state->entries.try_emplace(entity, HeightmapMeshState::Entry{0, kNoMesh, false}).first->second;

        const auto* collider = registry.try_get<HeightfieldColliderComponent>(entity);
        if (collider == nullptr) {
            // A "Heightmap" primitive with nothing to read: draws nothing, and says so once.
            if (!entry.said) {
                SUPERSONIC_LOG_ERROR("HeightmapTerrain") << "Entity " << static_cast<uint32_t>(entt::to_entity(entity))
                    << " has the Heightmap mesh and no HeightfieldCollider to read its heights from; it draws nothing." << std::endl;
                entry.said = true;
            }
            renderable.meshID = kNoMesh;
            continue;
        }

        if (firstSight) {
            if (const auto* transform = registry.try_get<TransformComponent>(entity)) {
                const std::string warning = NonUniformScaleWarning(transform->scale);
                if (!warning.empty()) {
                    SUPERSONIC_LOG_WARN("HeightmapTerrain") << "Entity " << static_cast<uint32_t>(entt::to_entity(entity)) << ": " << warning << std::endl;
                }
            }
        }

        const uint64_t key = ChangeKey(registry, *collider, maxVertices);
        if (key == entry.key) {
            // Written every frame, not only when it changes: the renderable is what the draw loop reads, and it can be removed and added again with the
            // key unchanged.
            renderable.meshID = entry.meshID;
            continue;
        }

        const std::string meshKey = MeshKey(entity);
        const uint32_t existing = meshes.Find(meshKey);

        MeshData data;
        BakeReport report;
        // Read, not Get: this runs on every frame the editor draws, where nothing Trims the cache, and a Height Scale that is being dragged is a new grid every frame.
        const Heightfield* field = HeightfieldCache::For(registry).Read(*collider);
        const bool baked = field != nullptr && Bake(*field, data, maxVertices, &report);
        if (!baked) {
            if (field != nullptr && !report.why.empty()) {
                SUPERSONIC_LOG_ERROR("HeightmapTerrain") << "Entity " << static_cast<uint32_t>(entt::to_entity(entity)) << ": " << report.why << std::endl;
            }
            // (A grid that is not there is the cache's to say, once, with the file's name.) Back to what a fresh renderable holds, as the tilemap does:
            // nothing refreshes the bounds while the id is invalid.
            entry.meshID = kNoMesh;
            const RenderableComponent blank;
            renderable.localBoundsMin = blank.localBoundsMin;
            renderable.localBoundsMax = blank.localBoundsMax;
        } else if (existing == kNoMesh) {
            entry.meshID = meshes.Upload(meshKey, data);
        } else {
            meshes.Replace(existing, data);
            entry.meshID = existing;
        }

        renderable.meshID = entry.meshID;
        entry.key = key;
        entry.said = false;
    }
}

} // namespace Supersonic
