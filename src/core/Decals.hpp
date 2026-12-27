#pragma once

// DECALS (HP4): bullet holes and scorch marks that lie on a surface, last a while, fade and go.
//
// TWO KINDS. What code spawns in numbers (a bullet hole) is a RECORD of a pool held by the simulation registry's context, never an entity or a component. What a level or a game PLACES (a
// poster, a target marker, a blob shadow) is an entity with a DecalComponent, drawn the same way, saved with the scene, and made at run time by Decals::Place, which recycles the oldest of
// what it made past a capacity. A record of the pool is what the rest of this paragraph is about.
//
// A record of the pool is never an entity or a component. Nothing that hashes, saves, checkpoints, steps physics or runs scripts reads the
// pool, so one more bullet hole cannot move a number the simulation computes, and no entity slot is taken (the state hash seeds an entity with no stable id by its slot). The pool is emptied
// when the scene is replaced (SceneGeneration: a load, an undo, a Stop); its settings stay.
//
// AGE IS IN TICKS of the world: SimulationClock's tick less its held ticks, so a pause, a hit-stop, a hold and a slow dial freeze or slow a decal's life as they do the simulation's. Nothing
// is advanced: a decal's age is a subtraction when it is asked. It is gone at its lifetime, fading over its last ticks, and a spawn past the pool's capacity drops the OLDEST first.
//
// A decal on an entity RIDES it: the placement is kept in the entity's space and composed with the entity's drawn (resolved) world matrix each time it is gathered. A destroyed entity takes
// its decals with it, a switched-off one hides them, and none is made on a skinned or animated one: a flat square cannot follow a skin. A model whose rig has clips counts as animated even where
// no animator was added to it (a headless run), so that both kinds of run answer the same.
//
// Gather gives what there is to draw with no device; RenderSystem draws each as a blended quad with a depth bias (core/RenderSystem.hpp, AppendDecalDraws).

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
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

// A DECAL AS AN ENTITY. The entity's transform is the pose: the square lies in its XY plane, +Z out of the surface, `size` metres on a side times the entity's scale, and it rides a parent
// (HierarchyComponent). It is drawn biased and blended, as a pool record is, and shows the `.material`'s albedo times `color`. Its life counts in world ticks from `born`; -1 is "from the
// first time it can be drawn" (switched on, not hidden by the fog, its surface there and its material read), so that a level loaded beside a running one, or a prefab spawned late, lives its
// whole life. It is never destroyed for being over: it is not drawn, and Decals::Place takes it first when it needs one. Saved with the scene ("Decal", only what differs from a fresh one).
//
// A LOAD THAT STARTS THE WORLD'S CLOCK AGAIN keeps what a decal has lived: what a Switch keeps (PersistOnLoad) has its age carried over in a `born` below -1 (Decals::CarryAge), and a `born`
// ahead of the loaded clock, which is a scene written mid-level and read back, is born now (Decals::ClampBorn). A checkpoint restore does neither: it puts the clock back.
struct DecalComponent {
    std::string materialPath;              // a .material; "" is a plain square of `color`
    glm::vec4 color{1.0f};
    glm::vec2 size{0.5f, 0.5f};            // metres
    glm::vec3 axisU{1.0f, 0.0f, 0.0f};     // the square's edges in the entity's space. Decals::Place writes them, so that a parent scaled unevenly is followed exactly
    glm::vec3 axisV{0.0f, 1.0f, 0.0f};
    float offset{0.002f};                  // how far off the surface it lies, along +Z, beside the depth bias it is drawn with
    std::uint32_t lifetimeTicks{0};        // 0: it stays
    std::uint32_t fadeTicks{0};            // the last ticks of its life, over which it fades
    std::int64_t born{-1};                 // the world tick it was born on; -1: none yet; below -1: it was -born - 1 ticks old when a load started the world's clock again
    std::uint64_t placed{0};               // 0: authored; above 0: made by Decals::Place, which recycles the lowest
    MaterialComponent::BlendMode blend{MaterialComponent::BlendMode::Alpha};
    bool unlit{false};
    bool mirrored{false};                  // Decals::Place wrote the axes on a surface whose world basis was mirrored (a negative scale), so their cross product already points out of it
};

struct DecalSettings {
    std::size_t capacity{256};             // decals held at once; 0 holds none
    float size{0.15f};                     // metres
    std::uint32_t lifetimeTicks{1800};     // 30 s at 60 ticks a second
    std::uint32_t fadeTicks{120};          // the fade of a spawn that does not say: no longer than that decal's life
    float offset{0.002f};                  // how far off the surface a decal lies, beside the depth bias it is drawn with
    std::int32_t sortLayer{-1};            // below zero: under every other blended surface (S15)
    float maxDistance{0.0f};               // decals farther than this from the camera are not drawn (both kinds); 0 draws them at any distance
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

    // The decals there are to draw (cleared first): the authored DecalComponents, then those Decals::Place made, oldest first, then the pool's records, oldest first; none that is over, on a
    // switched-off surface, or faded to nothing. Call Prune first: it is what reads a component's material and notes when a component born at no tick of its own could first be drawn.
    void Gather(const entt::registry& simulation, std::vector<DecalDraw>& out) const;

    // The world tick a component born at no tick of its own could first be drawn on, or nothing while it has not been.
    std::optional<std::uint64_t> FirstSeen(entt::entity entity) const {
        const auto found = m_firstSeen.find(entity);
        return found != m_firstSeen.end() ? std::optional<std::uint64_t>(found->second) : std::nullopt;
    }

    std::size_t Live() const { return m_decals.size(); }   // the pool's records, not the components
    // Whether there is anything a decal could be drawn of: a record or a DecalComponent.
    static bool Any(const entt::registry& simulation);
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
    std::optional<std::size_t> findLook(const std::string& material) const;
    void gatherComponents(const entt::registry& simulation, std::vector<DecalDraw>& out) const;
    std::optional<std::size_t> lookOf(const std::string& material);
    bool stale(const entt::registry& simulation) const;

    std::vector<Record> m_decals;          // oldest first
    std::unordered_map<entt::entity, std::uint64_t> m_firstSeen;   // a component born at no tick of its own, and the world tick it was first drawn on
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

// An entity with a DecalComponent, on the surface `spawn` says, parented to `spawn.on` when there is one, born now. Call it from the tick: it is an entity, and the state hash counts it (a
// pool record is not). No more than `capacity` of what it has made are live: past that it takes the one that is over, or whose surface is gone, else the oldest, and reuses the entity; what
// a level authored is neither counted nor touched. A size of 0 and a lifetime or fade not given are DecalSettings' defaults. It does not read the material: a missing one draws nothing, and
// what the simulation holds does not depend on a file. entt::null, and nothing changed, for a point, normal or size that cannot be used, a capacity of 0, or a surface that is destroyed,
// skinned, animated or has hit zones.
entt::entity Place(entt::registry& simulation, const DecalSpawn& spawn, std::size_t capacity = DecalSettings{}.capacity);

// A kept entity's DecalComponent on a load that starts the world's clock again (a Switch, before the clock is replaced): its age is carried over as a `born` below -1, or 0 for
// one of no age yet. One that has no tick of its own stays so until it has been seen (an authored one seen by the pool is carried; a placed one is hashed and is left as it is).
void CarryAge(entt::registry& registry, entt::entity entity);

// A DecalComponent born after the world's tick, which is one read from a scene written on a clock further on, is born now: it would otherwise be held at age 0 until the clock passed that
// tick. Call once the loaded world's clock is in place, never for a checkpoint restore.
void ClampBorn(entt::registry& registry, entt::entity entity);

// Whether a decal at `model` is farther from `eye` than `maxDistance`: never for a distance that is not above 0. Pure.
bool BeyondDistance(const glm::mat4& model, const glm::vec3& eye, float maxDistance);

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
