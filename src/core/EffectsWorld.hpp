#pragma once

// THE EFFECTS WORLD (HP9): where a weapon's flash, tracer and impact live.
//
// Cosmetic effects are in a registry of their own, held by the simulation registry's context, with a list of the live ones. NOTHING THAT HASHES, SAVES, CHECKPOINTS, STEPS PHYSICS OR RUNS
// SCRIPTS READS IT, so one more spark cannot move a number the simulation computes (a filtered component in the simulation registry would not do that: an effect takes entity slots, and the
// state hash seeds an entity with no stable id by its slot). Nothing is made for a registry that never asks: a game that uses none of this has no effects world. It is emptied when the scene
// is replaced (SceneGeneration: a load, an undo, a Stop) and holds at most kMaxEffects effects, dropping the OLDEST when another is asked for.
//
// An effect is a prefab instantiated by Effects::Play into the effects registry (or thrown from a gun as a casing, Casing: the same, then moved), so the format, the tree prefabs and the parameters are S27's. What it draws is its particle emitters, its
// beams (core/Beam.hpp) and its lights; a mesh, a collider, a sound source or a script other than TimedDestroyScript in it does nothing. It ages in seconds of the delta Advance is handed
// (the app hands it the world's, so a hit-stop, a hold and a pause freeze it as they freeze particles) and ends when its age reaches its root's `Lifetime` parameter (a second without one).

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/SurfaceTable.hpp"
#include "core/Beam.hpp"
#include "core/Effects.hpp"
#include "core/FogExtras.hpp"

namespace Supersonic {

class AnimationLibrary;

// A light in an effect that fades from its authored intensity to nothing over `duration` seconds (a muzzle's or a hit's pulse). Read by the effects world only: a light in the simulation
// registry is not pulsed. It is the engine's one flash, and it is drawn at the player's flash limit times what is said here (core/Accessibility.hpp).
struct LightPulseComponent {
    float duration{0.08f};

    // ---- runtime: the authored intensity, taken the first time the effects world fades it ----
    float base{-1.0f};
};

// How an ejected shell casing flies (HP9). Cosmetic, in the effects world: gravity, a tumble, and a floor it bounces off and comes to rest on, lying flat.
struct CasingMotion {
    glm::vec3 velocity{0.0f};                                  // metres a second
    glm::vec3 spin{0.0f};                                      // radians a second, added to its Euler rotation
    float floor{-std::numeric_limits<float>::infinity()};      // the world Y it lands on; -infinity: it falls until its lifetime ends
    float radius{0.006f};                                      // how far above the floor its middle rests
    float gravity{9.81f};                                      // metres a second a second, along -Y
    float bounce{0.35f};                                       // of the speed into the floor it keeps at a bounce
    float friction{0.6f};                                      // of the sideways speed and of the spin it keeps at a bounce
};

class EffectsWorld {
public:
    static constexpr std::size_t kMaxEffects = 256;
    // Casings among them: an automatic weapon's brass does not push the hits and flashes out. Past this many, or in a full world, the oldest CASING goes; a full world with no casing
    // takes none. So brass never holds more than this many places and never costs another effect its place.
    static constexpr std::size_t kMaxCasings = 64;

    // The effects world of `simulation`, made on first use and emptied when the scene has been replaced since it was made.
    static EffectsWorld& For(entt::registry& simulation);
    // The one that is there, or null. Makes nothing. Both see a replaced scene at once: the first empties the world as For does, the second answers null for a world made for a scene that has
    // been replaced, so what asks and draws never shows the old scene's effects.
    static EffectsWorld* Find(entt::registry& simulation);
    static const EffectsWorld* Find(const entt::registry& simulation);
    // One frame of `deltaTime` seconds of the effects world of `simulation`, if there is one: see advance.
    static void Advance(entt::registry& simulation, float deltaTime, const AnimationLibrary* library = nullptr);

    EffectsWorld();

    entt::registry& Registry() { return *m_registry; }
    const entt::registry& Registry() const { return *m_registry; }

    // The prefab at `prefab` as an effect at `position`, turned by `rotation` (Euler radians as a TransformComponent's; null keeps the prefab's own), with S27's `parameters`. Every
    // emitter whose Seed is 0 gets one from the presentation stream, so two of them do not look alike. Its root, or entt::null (logged) when the prefab cannot be had.
    entt::entity Play(const std::string& prefab, const glm::vec3& position, const glm::vec3* rotation = nullptr, const Effects::Parameters* parameters = nullptr);

    // A tracer from `from` to `to` at `speed` metres a second, looking like `style` (its width, colour, picture, blend and lighting; its `trail` is the length, 0 the whole way). It ends
    // when its tail reaches `to` (Beams::TracerSegment). The first frame it is drawn is never past its arrival: a target nearer than a frame's travel gets one frame with its last stretch
    // ending there. entt::null for a path that is not one: a speed not above 0, an end equal to the start, or one of those numbers or the trail not finite.
    entt::entity Tracer(const glm::vec3& from, const glm::vec3& to, float speed, const BeamComponent& style);

    // The prefab at `prefab` as a casing: an effect as Play makes it, at `position` turned by `rotation`, that then flies as `motion` says (its root is moved; a beam along its local x or z
    // lies flat at rest). It lasts the prefab's `Lifetime`. At most kMaxCasings at once, the oldest casing dropped. entt::null when the prefab cannot be had, and then nothing is dropped;
    // entt::null too, counted in Dropped(), when the world is full of other effects and holds no casing whose place it could take.
    entt::entity Casing(const std::string& prefab, const glm::vec3& position, const glm::vec3& rotation, const CasingMotion& motion);

    // Keeps the root of `effect` where `target` (an entity of the SIMULATION registry `simulation`) is, and turned as it is, or as its joint `joint` is (S18's JointWorld, one frame
    // behind): at the next Advance and every one after. A target that dies leaves it where it was. What the fog of war says of `target` is asked of `simulation` now (HiddenByFog), so a
    // unit that dies before that Advance still leaves its effect unseen. False when `effect` is not one of this world's.
    bool Follow(const entt::registry& simulation, entt::entity effect, entt::entity target, std::string joint = {});

    // Whose `effect` is, for the fog of war (HiddenByFog): a unit of the SIMULATION registry `simulation`, as a muzzle flash is its shooter's. It moves nothing. What the fog says of
    // `owner` is asked now, as Follow asks of its target. False when `effect` is not one of this world's.
    bool SetOwner(const entt::registry& simulation, entt::entity effect, entt::entity owner);

    // Every entity, ascending, of the live effects that follow or belong to a unit of `simulation` that the fog of war hides `part` of (core/FogExtras.hpp): what draws the effects
    // world leaves them out. Empty when the game asked for no such part. A unit that is gone counts as it was last seen, at Follow, SetOwner or an Advance: an effect left where a unit
    // died unseen stays unseen.
    std::vector<entt::entity> HiddenByFog(const entt::registry& simulation, bool FogExtras::*part) const;

    void Clear();

    // The point and spot lights of the effects that are switched on and not dark, newest effect first, at most `room` of them. The renderer adds them after the simulation's, into the
    // light slots those left, and they cast no shadow. `skip` (ascending, as HiddenByFog makes it) is left out and takes no room.
    std::vector<entt::entity> Lights(std::size_t room, const std::vector<entt::entity>* skip = nullptr) const;

    // A surface table other than the game's own (a weapon's `surfaceTable`), read on first use and kept until the effects are cleared.
    SurfaceLibrary& Table(const std::string& path);
    // That table is read again by the next hit: its file changed. False when no table was read from `path`.
    bool ReloadTable(const std::string& path);

    std::size_t Live() const { return m_effects.size(); }
    std::uint64_t Dropped() const { return m_dropped; }

private:
    struct Effect {
        entt::entity root{entt::null};
        float age{0.0f};
        float lifetime{1.0f};
        entt::entity target{entt::null};
        std::string joint;
        bool tracer{false};
        glm::vec3 from{0.0f};
        glm::vec3 to{0.0f};
        float speed{0.0f};
        float length{0.0f};
        bool shown{false};           // a tracer drawn once
        bool casing{false};
        bool resting{false};         // a casing that has come to rest
        CasingMotion motion{};
        entt::entity owner{entt::null};
        bool targetUnseen{false};    // whether the fog hid the target, and the owner, when last asked (when given, then each Advance that finds them): kept for when they are gone
        bool ownerUnseen{false};
    };

    void refresh(const entt::registry& simulation);
    void advance(entt::registry& simulation, float deltaTime, const AnimationLibrary* library);
    entt::entity play(const std::string& prefab, const glm::vec3& position, const glm::vec3* rotation, const Effects::Parameters* parameters, const CasingMotion* casing);
    void add(Effect effect);
    void destroy(const Effect& effect);
    void place(entt::entity root, const glm::mat4& world);
    void fly(Effect& effect, float dt);

    std::unique_ptr<entt::registry> m_registry;
    std::vector<Effect> m_effects;
    std::uint64_t m_plays{0};
    std::uint64_t m_dropped{0};
    float m_flashLimit{1.0f};   // the player's (HU10), read from the simulation's context each time the world is asked for
    std::uint64_t m_generation{0};
    std::unordered_map<std::string, SurfaceLibrary> m_tables;
};

} // namespace Supersonic
