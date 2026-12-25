#pragma once

// DECALS (HP4): bullet holes and scorch marks that lie on a surface, last a while, fade and go.
//
// A decal is a RECORD of a pool held by the simulation registry's context, never an entity or a component. Nothing that hashes, saves, checkpoints, steps physics or runs scripts reads the
// pool, so one more bullet hole cannot move a number the simulation computes, and no entity slot is taken (the state hash seeds an entity with no stable id by its slot). The pool is emptied
// when the scene is replaced (SceneGeneration: a load, an undo, a Stop); its settings stay.
//
// AGE IS IN TICKS of the world: SimulationClock's tick less its held ticks, so a pause, a hit-stop, a hold and a slow dial freeze or slow a decal's life as they do the simulation's. Nothing
// is advanced: a decal's age is a subtraction when it is asked. It is gone at its lifetime, fading over its last ticks, and a spawn past the pool's capacity drops the OLDEST first.
//
// A decal on an entity RIDES it: the placement is kept in the entity's space and composed with the entity's drawn (resolved) world matrix each time it is gathered. A destroyed entity takes
// its decals with it, a switched-off one hides them, and none is made on a skinned or animated one: a flat square cannot follow a skin.
//
// Gather gives what there is to draw with no device; RenderSystem draws each as a blended quad with a depth bias (core/RenderSystem.hpp, AppendDecalDraws).

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/MaterialLibrary.hpp"
#include "core/PhysicsSystem.hpp"

namespace Supersonic {

struct SurfaceEntry;

// What a decal is asked to be. A size of 0 and a lifetime or fade not given are the pool's settings.
struct DecalSpawn {
    std::string material;                  // a .material (its maps, colour, roughness and metallic); "" is a plain square of `color`
    glm::vec3 point{0.0f};                 // on the surface, in the world
    glm::vec3 normal{0.0f, 1.0f, 0.0f};    // out of it
    float size{0.0f};                      // metres, square
    float roll{0.0f};                      // radians about the normal
    std::optional<std::uint32_t> lifetimeTicks;   // 0: until the pool drops it
    std::optional<std::uint32_t> fadeTicks;       // the last ticks, over which it fades
    glm::vec4 color{1.0f};                 // times the material's
    MaterialComponent::BlendMode blend{MaterialComponent::BlendMode::Alpha};
    bool unlit{false};
    entt::entity on{entt::null};           // the entity of the registry it lies on and rides; entt::null stays where it is
};

struct DecalSettings {
    std::size_t capacity{256};             // decals held at once; 0 holds none
    float size{0.15f};                     // metres
    std::uint32_t lifetimeTicks{1800};     // 30 s at 60 ticks a second
    std::uint32_t fadeTicks{120};          // the fade of a spawn that does not say: no longer than that decal's life
    float offset{0.002f};                  // how far off the surface a decal lies, beside the depth bias it is drawn with
    std::int32_t sortLayer{-1};            // below zero: under every other blended surface (S15)
};

// One material the live decals show. The values are read when it is first asked for; the texture ids are the renderer's (RenderSystem::SyncResources).
struct DecalLook {
    std::string material;                  // the .material's path, "" for a plain square
    MaterialAsset asset;

    // ---- runtime, resolved by RenderSystem::SyncResources: not data ----
    std::uint32_t albedoTextureID{0};
    std::uint32_t normalTextureID{0};
    std::uint32_t ormTextureID{0};
    std::uint32_t overlayTextureID{0};
    std::uint32_t glossTextureID{0};
    std::uint64_t textureGeneration{0};
    bool decodedColour{true};
    bool resolved{false};
};

// One decal as it is this frame.
struct DecalDraw {
    glm::mat4 model{1.0f};                 // the unit Quad mesh's matrix
    glm::vec4 color{1.0f};                 // the material's times the spawn's, its alpha faded
    std::size_t look{0};                   // into Looks()
    MaterialComponent::BlendMode blend{MaterialComponent::BlendMode::Alpha};
    bool unlit{false};
    entt::entity on{entt::null};
};

class DecalPool {
public:
    // The pool of `simulation`, made on first use and emptied when the scene has been replaced since its decals were made.
    static DecalPool& For(entt::registry& simulation);
    // The one that is there (emptied as For does), or null. Makes nothing.
    static DecalPool* Find(entt::registry& simulation);
    static const DecalPool* Find(const entt::registry& simulation);

    DecalSettings settings;

    // A new decal. False, and nothing changed but a material read, for a point, normal or size that cannot be used, a material that cannot be read, a capacity of 0, or a surface entity
    // that is destroyed or skinned or animated.
    bool Spawn(entt::registry& simulation, const DecalSpawn& spawn);

    // Drops what is over: past its lifetime, born after the present tick (a clock turned back), its surface gone, and the oldest past the capacity. Spawn does it too.
    void Prune(const entt::registry& simulation);

    // Every decal and every material read; the settings stay.
    void Clear();

    // The decals there are to draw, oldest first (cleared first): none that is over, on a switched-off surface, or faded to nothing.
    void Gather(const entt::registry& simulation, std::vector<DecalDraw>& out) const;

    std::size_t Live() const { return m_decals.size(); }
    std::uint64_t Spawned() const { return m_spawned; }

    // The unit Quad's mesh, resolved by RenderSystem::SyncResources; not data.
    std::uint32_t quadMeshID{0xFFFFFFFFu};
    std::uint64_t Evicted() const { return m_evicted; }   // pushed out by the capacity
    std::vector<DecalLook>& Looks() { return m_looks; }
    const std::vector<DecalLook>& Looks() const { return m_looks; }

private:
    struct Record {
        entt::entity on{entt::null};
        EntityIds::Id onId{EntityIds::kNone};
        glm::mat4 local{1.0f};             // the quad's matrix in the surface entity's space, or the world's without one
        glm::vec4 color{1.0f};
        std::uint64_t born{0};             // world tick
        std::uint32_t lifetime{0};
        std::uint32_t fade{0};
        std::size_t look{0};
        MaterialComponent::BlendMode blend{MaterialComponent::BlendMode::Alpha};
        bool unlit{false};
    };

    void refresh(const entt::registry& simulation);
    std::optional<std::size_t> lookOf(const std::string& material);
    bool stale(const entt::registry& simulation) const;

    std::vector<Record> m_decals;          // oldest first
    std::vector<DecalLook> m_looks;
    MaterialLibrary m_materials;
    std::uint64_t m_spawned{0};
    std::uint64_t m_evicted{0};
    std::uint64_t m_generation{0};
};

// A hit, for the helpers that read the surface table: where, the normal out of it, what it lies on, and what draws the roll (a tick and who).
struct DecalSite {
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    entt::entity on{entt::null};
    std::uint64_t counter{0};
    std::uint64_t key{0};
};

namespace Decals {

// The surface entry's `decal` at `site`: at its DecalSize and DecalTicks where they are set and the pool's otherwise, turned by a roll drawn from the presentation stream (no simulation
// stream is read). False, with nothing made and no pool, for an entry with no decal.
bool SpawnForSurface(entt::registry& simulation, const SurfaceEntry& entry, const DecalSite& site);

// For a hitscan game: the decal of the game's surface table's entry for what `hit` struck, on the entity it struck. Nothing for a miss, a trigger or a ray that began inside.
bool SpawnForHit(entt::registry& simulation, const PhysicsSystem::RayHit& hit, std::uint64_t counter, std::uint64_t key);

// The unit Quad mesh's matrix for a decal: its +Z `normal` out of the surface, its centre `offset` along it from `point`, `size` square, turned `roll` radians about the normal. With no
// roll its +X is level (across the world's +Y) and its +Y up the surface; on a floor or a ceiling +X is the world's. Nothing for a normal or size that is not above 0, or a number that is
// not finite. Pure.
std::optional<glm::mat4> Placement(const glm::vec3& point, const glm::vec3& normal, float size, float roll, float offset);

// The world's tick: SimulationClock's tick less the ticks it was held for; 0 with no clock.
std::uint64_t WorldTick(const entt::registry& registry);

// The alpha of a decal `age` ticks old, 1 falling linearly to 0 over the last `fade` ticks of its `lifetime`; nothing once it is over (age at or past a lifetime above 0). Pure.
std::optional<float> Fade(std::uint64_t age, std::uint32_t lifetime, std::uint32_t fade);

} // namespace Decals

} // namespace Supersonic
