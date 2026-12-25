#include "core/Activation.hpp"
#include "core/AudioLedger.hpp"
#include "core/GlobalState.hpp"
#include "core/CameraFollow.hpp"
#include "core/PlayerAim.hpp"
#include "core/StateHash.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/EventQueue.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/MeshColliderCache.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/RandomService.hpp"
#include "core/SceneMembership.hpp"
#include "core/SimulationClock.hpp"
#include "core/TimeControl.hpp"
#include "core/TweenComponent.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

namespace Supersonic::StateHash {

namespace {

uint64_t mix(uint64_t hash, const void* data, size_t bytes) {
    const auto* input = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < bytes; ++i) {
        hash ^= input[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

// Floats by their BYTES, not by value.
//
// Comparing them as numbers would need a tolerance, and a tolerance is a
// decision about how far two runs may drift before it counts - which is
// exactly the question a determinism test exists to answer, so it cannot be
// the test's own parameter. Bit equality is the only threshold that is not an
// opinion.
//
// The cost is that -0.0 and +0.0 hash differently, and any NaN differs from
// any other. Both are correct here: a simulation that produces a negative zero
// where it used to produce a positive one has changed, whether or not the
// difference is visible yet, and a simulation producing NaNs has bigger
// problems than this hash.
uint64_t mixFloat(uint64_t hash, float value) {
    return mix(hash, &value, sizeof(value));
}

uint64_t mixVec3(uint64_t hash, const glm::vec3& v) {
    hash = mixFloat(hash, v.x);
    hash = mixFloat(hash, v.y);
    return mixFloat(hash, v.z);
}

// The seed every entity's contribution starts from, and the constant an id-bearing entity
// mixes in ahead of its id. The id is a number in 1 to 2^53 - 1 and an index is a 32-bit
// one, so without the constant an entity with id 7 and an entity at index 7 would start
// from the same value; with it, the two kinds of seed are different streams.
constexpr uint64_t kSeed = 1469598103934665603ull;
constexpr uint64_t kIdSeedDomain = 0x4944454e54495459ull;   // "IDENTITY"

// The entity's stable id, or 0 when it has none.
uint64_t stableIdOf(const entt::registry& registry, entt::entity entity) {
    const auto* identity = registry.try_get<const IdComponent>(entity);
    return identity != nullptr ? identity->value : 0u;
}

// What a main-hash contribution starts from. An entity with an id is seeded by it, and by
// nothing about where it sits, so the same world hashes the same in a registry whose slots
// were reused and one whose slots were not. An entity with none keeps the 4-byte index seed
// byte for byte, which is what every recording and kCanonical were made against.
uint64_t seedFor(const entt::registry& registry, entt::entity entity) {
    if (const uint64_t stable = stableIdOf(registry, entity); stable != 0) {
        const uint64_t hash = mix(kSeed, &kIdSeedDomain, sizeof(kIdSeedDomain));
        return mix(hash, &stable, sizeof(stable));
    }
    const auto index = static_cast<uint32_t>(entt::to_entity(entity));
    return mix(kSeed, &index, sizeof(index));
}

// Ahead of an entity's group names and of the pending-event fold, so neither can be confused with
// another term that happens to be the same bytes ("GROUPS" and "EVENTS" in ASCII).
constexpr uint64_t kGroupsDomain = 0x47524f555053ull;
constexpr uint64_t kEventsDomain = 0x4556454e5453ull;
constexpr uint64_t kWorldHoldDomain = 0x484f4c44574c44ull;   // "HOLDWLD"
constexpr uint64_t kInactiveDomain = 0x494e414354495645ull;   // "INACTIVE"
constexpr uint64_t kPersistDomain = 0x5045525349535421ull;    // "PERSIST!": an entity a scene switch keeps (PersistOnLoadComponent, S19)
constexpr uint64_t kRandomDomain = 0x52414e444f4dull;         // "RANDOM"
constexpr uint64_t kExceptionsDomain = 0x49474e4f5245ull;     // "IGNORE"
constexpr uint64_t kBodyLimitsDomain = 0x4c494d4954534247ull;   // "LIMITSBG": a body's gravity scale and speed limits, when any is set (S2)
constexpr uint64_t kCharacterDomain = 0x4348415241435452ull;   // "CHARACTR": a character controller's state (S2)
constexpr uint64_t kPlatformDomain = 0x504c4154464f524dull;    // "PLATFORM": a moving platform's place on its path (S35)
constexpr uint64_t kAudioLedgerDomain = 0x415544494f4c4447ull; // "AUDIOLDG": the simulation's ledger of the sounds it asked for (S11)
constexpr uint64_t kGlobalsDomain = 0x474c4f42414c5354ull;     // "GLOBALST": the named numbers and strings that outlive a level (S19, core/GlobalState.hpp)
constexpr uint64_t kTweenDomain = 0x545745454e494e47ull;       // "TWEENING": the running tweens of an entity that has any (S18)
constexpr uint64_t kCameraRigDomain = 0x43414d52494721ull;     // "CAMRIG!": a 2D camera rig's state (S16)
constexpr uint64_t kSceneMemberDomain = 0x53434d454d424552ull; // "SCMEMBER": the additive scene an entity belongs to (X4, core/SceneMembership.hpp)
constexpr uint64_t kLoadedScenesDomain = 0x4c4f414445445343ull; // "LOADEDSC": the additive scenes that are loaded (X4)
constexpr uint64_t kHeightmapDomain = 0x4845494748544d50ull;    // "HEIGHTMP": the heightmap file a terrain collider is read from (S25)
constexpr uint64_t kProjectileDomain = 0x50524f4a45435449ull;   // "PROJECTI": a projectile's running state (HP1)
constexpr uint64_t kPlayerAimDomain = 0x504c415941494d21ull;    // "PLAYAIM!": a first-person aim (HP10)
constexpr uint64_t kRecoilDomain = 0x5245434f494c2121ull;       // "RECOIL!!": its recoil offset (HP10)
constexpr uint64_t kMeshColliderDomain = 0x4d455348434f4c4cull; // "MESHCOLL": the triangles a mesh collider is built from (HP11)

// The entity's group names folded as the names SORTED AND UNIQUE, whatever order the component holds
// them in. GroupsComponent keeps that invariant in every mutator and the codec's reader restores it,
// but a game can write `names` directly, and insertion order is not state: so a component that does
// not hold the invariant is folded as its normalised copy and not as it stands. Each name goes in
// with its length, so ("ab", "c") and ("a", "bc") are two different states.
uint64_t mixGroups(uint64_t hash, const GroupsComponent& groups) {
    const std::vector<std::string>* names = &groups.names;
    GroupsComponent canonical;
    const bool tidy = std::is_sorted(names->begin(), names->end()) &&
                      std::adjacent_find(names->begin(), names->end()) == names->end() &&
                      std::none_of(names->begin(), names->end(), [](const std::string& n) { return n.empty(); });
    if (!tidy) {
        canonical.names = groups.names;
        canonical.normalise();
        names = &canonical.names;
    }
    if (names->empty()) return hash;

    hash = mix(hash, &kGroupsDomain, sizeof(kGroupsDomain));
    const uint64_t count = names->size();
    hash = mix(hash, &count, sizeof(count));
    for (const std::string& name : *names) {
        const uint64_t length = name.size();
        hash = mix(hash, &length, sizeof(length));
        hash = mix(hash, name.data(), name.size());
    }
    return hash;
}

// One pending event as a single value, folded field by field (the record has no padding, and a
// field-by-field fold does not depend on that). Floats by their bits, as everywhere in this file.
uint64_t mixEvent(const EventQueue::Event& event) {
    uint64_t hash = mix(kSeed, &kEventsDomain, sizeof(kEventsDomain));
    hash = mix(hash, &event.kind, sizeof(event.kind));
    hash = mix(hash, &event.name, sizeof(event.name));
    hash = mix(hash, &event.source, sizeof(event.source));
    hash = mix(hash, &event.target, sizeof(event.target));
    for (const float component : event.value) hash = mixFloat(hash, component);
    return hash;
}

struct Contributor {
    std::string name;
    StateContributor fn;
};

// A function-local static rather than a namespace-scope one, for the reason
// ComponentCodec's registry gives: this lives in a static library linked into
// several binaries, and a function-local static has one definition however many
// translation units reach it.
std::vector<Contributor>& contributors() {
    static std::vector<Contributor> registered;
    return registered;
}

} // namespace

// --- Mixer ------------------------------------------------------------------

void Mixer::Bytes(const void* data, size_t bytes) { m_hash = mix(m_hash, data, bytes); }
void Mixer::Text(std::string_view text) { m_hash = mix(m_hash, text.data(), text.size()); }
void Mixer::F32(float value) { m_hash = mixFloat(m_hash, value); }
void Mixer::F64(double value) { m_hash = mix(m_hash, &value, sizeof(value)); }
void Mixer::I64(int64_t value) { m_hash = mix(m_hash, &value, sizeof(value)); }
void Mixer::U64(uint64_t value) { m_hash = mix(m_hash, &value, sizeof(value)); }

void Mixer::Bool(bool value) {
    // One byte, not sizeof(bool), which is not required to be one and is not the
    // same on every compiler. A padded bool would fold the padding too, and
    // padding is not state.
    const unsigned char byte = value ? 1u : 0u;
    m_hash = mix(m_hash, &byte, 1);
}

// --- registration -----------------------------------------------------------

bool RegisterContributor(std::string name, StateContributor contributor) {
    if (name.empty() || !contributor) return false;

    auto& registered = contributors();
    for (const Contributor& existing : registered) {
        if (existing.name == name) return false;
    }

    registered.push_back(Contributor{std::move(name), std::move(contributor)});
    return true;
}

void ClearContributors() { contributors().clear(); }

std::vector<std::string> ContributorNames() {
    std::vector<std::string> names;
    for (const Contributor& contributor : contributors()) names.push_back(contributor.name);
    return names;
}

bool RegisterExtendedCoverage() {
    return RegisterContributor("SupersonicExtended", [](const entt::registry& registry, Mixer& out) {
        // Per entity, added: EnTT's iteration order is not state, and a joint
        // entity walked first in one run and last in another has not diverged.
        uint64_t total = 0;
        uint64_t count = 0;
        const auto fold = [&](entt::entity entity, const JointComponent* joint,
                              const RigidBodyComponent* body) {
            // The extended contributor's seed is an 8-byte value on a Mixer, where the main
            // hash's is 4 bytes through mix(), so the two cannot share a helper: sharing one
            // would have moved the extended hash of every entity that has no id.
            Mixer one(kSeed);
            if (const uint64_t stable = stableIdOf(registry, entity); stable != 0) {
                one.U64(kIdSeedDomain);
                one.U64(stable);
            } else {
                one.U64(static_cast<uint64_t>(entt::to_entity(entity)));
            }
            if (joint != nullptr) one.Bool(joint->broken);
            if (body != nullptr) {
                one.F32(body->sleepPosition.x);
                one.F32(body->sleepPosition.y);
                one.F32(body->sleepPosition.z);
            }
            total += one.Value();
            ++count;
        };
        for (auto entity : registry.view<const entt::entity>()) {
            const auto* joint = registry.try_get<const JointComponent>(entity);
            const auto* body = registry.try_get<const RigidBodyComponent>(entity);
            if (joint == nullptr && body == nullptr) continue;
            fold(entity, joint, body);
        }
        out.U64(total);
        out.U64(count);
    });
}

std::size_t ContributorCount() { return contributors().size(); }

uint64_t Compute(const entt::registry& registry) {
    uint64_t total = 0;
    uint64_t entities = 0;

    // EVERY LIVE ENTITY, not only the ones with somewhere to be.
    //
    // This used to open on view<const TransformComponent>(), which put both the
    // contribution and the COUNT inside a filter - so an entity without a
    // transform was invisible twice over, and the count could not do the job
    // its comment below claims.
    //
    // Entities without transforms are not an edge case here. ScriptEngine runs
    // "every scripted entity, with or without a place in the world", precisely
    // so a script can drive a HUD element - and a HUD element has no transform
    // by design, because it lives in screen space. The demo scene builds one.
    // So a script could run for an hour on such an entity, keep counters,
    // spawn prefabs and destroy other entities, and the oracle would report
    // that nothing had happened. A whole menu hashed the same as an empty
    // registry.
    //
    // An entity EXISTING is state, which is the other half: spawning one that
    // carries nothing yet must move the number, or a replay diverging by one
    // spawn goes unreported until the spawned thing is given a position.
    // Read ONCE for the whole walk, so a world that switches nothing off pays one branch here and not a lookup per
    // entity (core/Activation.hpp).
    const bool anyInactive = Activation::Any(registry);
    const bool anyPersist = PersistOnLoad::Any(registry);
    // X4: read once, like the two above. A world that never loaded an additive scene (and whose game never put a SceneMember on anything by hand) has no such storage and hashes as it did.
    const auto* memberStorage = registry.storage<SceneMember>();
    const bool anyMember = memberStorage != nullptr && !memberStorage->empty();
    // S25: read once as well. A world with no heightfield collider, which is every world that has no terrain, never looks for a source.
    const auto* terrainStorage = registry.storage<HeightfieldColliderComponent>();
    const bool anyTerrain = terrainStorage != nullptr && !terrainStorage->empty();
    // HP11: the same.
    const auto* meshColliderStorage = registry.storage<MeshColliderComponent>();
    const bool anyMeshCollider = meshColliderStorage != nullptr && !meshColliderStorage->empty();

    for (auto entity : registry.view<entt::entity>()) {
        // Seeded with the entity, so a value found on a different entity is a
        // different state - two crates swapping positions is not the same
        // world, even though the multiset of positions is unchanged.
        //
        // WHAT THE ENTITY IS, NOT WHERE IT SITS. An entity that has a stable id
        // (core/EntityIds.hpp) is seeded by that id. One that has none is seeded by
        // its INDEX, as it always was, and what follows is why the index and never
        // the whole handle.
        //
        // An EnTT handle packs an index and a VERSION into one integer, and the
        // version counts how many times that slot has been recycled - destroying an
        // entity bumps it so a stale handle can be spotted. registry.clear()
        // destroys everything, so a scene loaded a second time into the same
        // registry gets its indices back carrying different versions. Seeding on
        // the whole handle therefore made the hash a function of how many scenes
        // the process had loaded, which is not state. The version is bookkeeping
        // about handles.
        //
        // The index is better, and it is still not the identity. It is a slot, and
        // slots are reused: build A, B and C, destroy B, create D, and D sits in B's
        // slot - the live indices are A0 C2 D1, while the same world written out and
        // read into a fresh registry comes back as A0 C1 D2. Two registries holding
        // the same world then hash differently, so a save-game, a rollback or a
        // replay made in one process and read in another could never agree with the
        // live one. Loaded back into the SAME registry the slots return (clear()
        // keeps the packed order and create() hands slots out front to back), which is
        // why Play and Stop were never affected and the defect was found by reading.
        //
        // So an entity with an id is seeded by the id and nothing about its slot. A
        // registry that has no ids hashes as it always did. A registry that mixes the
        // two (a game creating entities by hand in an in-use registry) hashes the
        // id-less ones by index, and for those the defect remains: the engine does not
        // mint behind a game's back, and EntityIds::Assign is the way to close it.
        uint64_t hash = seedFor(registry, entity);

        if (const auto* transform = registry.try_get<const TransformComponent>(entity)) {
            hash = mixVec3(hash, transform->position);
            hash = mixVec3(hash, transform->rotation);
            hash = mixVec3(hash, transform->scale);
        }

        if (const auto* body = registry.try_get<const RigidBodyComponent>(entity)) {
            hash = mixVec3(hash, body->velocity);
            hash = mixVec3(hash, body->angularVelocity);
            hash = mixFloat(hash, body->mass);

            // Sleep is part of the state, not an optimisation detail. A body
            // asleep on one machine and awake on another will diverge on the
            // next thing that touches it.
            const unsigned char sleeping = body->isSleeping ? 1u : 0u;
            hash = mix(hash, &sleeping, 1);
            hash = mixFloat(hash, body->sleepTimer);

            // THE THREE OPT-IN FIELDS (S2), folded ONLY when one is not its default, so a body that never set one hashes to the number it always did (kCanonical, every recording).
            // They are state by the rule at the top of StateHash.hpp: game code writes them at run time (a fall multiplier switched on at the apex) and a later tick reads them.
            if (body->gravityScale != 1.0f || body->maxLinearSpeed != 0.0f || body->maxFallSpeed != 0.0f) {
                hash = mix(hash, &kBodyLimitsDomain, sizeof(kBodyLimitsDomain));
                hash = mixFloat(hash, body->gravityScale);
                hash = mixFloat(hash, body->maxLinearSpeed);
                hash = mixFloat(hash, body->maxFallSpeed);
            }
        }

        // A CHARACTER CONTROLLER'S STATE (S2), only for an entity that has the component. Everything of State is hashed, not only what the next Move reads, because game code reads
        // grounded and floorVelocity on a later tick (the rule at the top of StateHash.hpp). The authored half (slope limit, skin, step height) is not state. The floor is named by the
        // entity's stable id when it has one and its index otherwise, as an entity's own seed is (an index alone is a slot, and slots are reused); all ones when there is none.
        if (const auto* controller = registry.try_get<const CharacterControllerComponent>(entity)) {
            const auto& state = controller->state;
            hash = mix(hash, &kCharacterDomain, sizeof(kCharacterDomain));
            const unsigned char flags[3] = {static_cast<unsigned char>(state.grounded ? 1 : 0), static_cast<unsigned char>(state.onWall ? 1 : 0), static_cast<unsigned char>(state.onCeiling ? 1 : 0)};
            hash = mix(hash, flags, sizeof(flags));
            hash = mixVec3(hash, state.floorNormal);
            hash = mixVec3(hash, state.wallNormal);
            hash = mixVec3(hash, state.floorVelocity);
            hash = mixVec3(hash, state.floorLocalPoint);
            hash = mixVec3(hash, state.floorPosition);
            hash = mixVec3(hash, state.floorRotation);
            hash = mixVec3(hash, state.floorScale);
            hash = mixVec3(hash, state.lastPosition);
            uint64_t floor = ~0ull;
            if (state.floorEntity != entt::null && registry.valid(state.floorEntity)) {
                const uint64_t stable = stableIdOf(registry, state.floorEntity);
                floor = stable != 0 ? (kIdSeedDomain ^ stable) : static_cast<uint64_t>(entt::to_entity(state.floorEntity));
            }
            hash = mix(hash, &floor, sizeof(floor));
            const uint32_t since = state.ticksSinceGrounded;
            hash = mix(hash, &since, sizeof(since));
        }

        // A PROJECTILE'S RUNNING STATE (HP1), only for an entity that has the component: the velocity the next tick moves it by, the ticks it has moved, the pierces and bounces it
        // has used and what it has passed through. Its tuning (radius, drag, counts, mask, owner) is authored and no tick writes it; its place is hashed above as any transform's.
        // A scene with none contributes nothing, so no pinned value moves.
        if (const auto* projectile = registry.try_get<const ProjectileComponent>(entity)) {
            hash = mix(hash, &kProjectileDomain, sizeof(kProjectileDomain));
            hash = mixVec3(hash, projectile->velocity);
            hash = mix(hash, &projectile->ticksAlive, sizeof(projectile->ticksAlive));
            hash = mix(hash, &projectile->pierced, sizeof(projectile->pierced));
            hash = mix(hash, &projectile->bounced, sizeof(projectile->bounced));
            const unsigned char stopped = projectile->stopped ? 1 : 0;
            hash = mix(hash, &stopped, sizeof(stopped));
            const uint64_t passedCount = projectile->passed.size();
            hash = mix(hash, &passedCount, sizeof(passedCount));
            for (const ProjectileComponent::Passed& past : projectile->passed) {
                uint64_t target = ~0ull;
                if (past.entity != entt::null && registry.valid(past.entity)) {
                    const uint64_t stable = stableIdOf(registry, past.entity);
                    target = stable != 0 ? (kIdSeedDomain ^ stable) : static_cast<uint64_t>(entt::to_entity(past.entity));
                }
                hash = mix(hash, &target, sizeof(target));
                hash = mix(hash, &past.part, sizeof(past.part));
            }
        }

        // A FIRST-PERSON AIM AND ITS RECOIL (HP10, core/PlayerAim.hpp), only for an entity that has the component: the tick writes yaw and pitch and the recoil offset with its
        // velocity and shot counts, and the next tick and the next shot read them, so they are state by the rule at the top of StateHash.hpp. The sensitivity, the rates and the
        // recovery are authored; the camera they are mirrored into, and the camera feel (core/CameraFeel.hpp), are not in any hash. A scene with none contributes nothing.
        if (const auto* aim = registry.try_get<const PlayerAimComponent>(entity)) {
            hash = mix(hash, &kPlayerAimDomain, sizeof(kPlayerAimDomain));
            hash = mixFloat(hash, aim->yaw);
            hash = mixFloat(hash, aim->pitch);
        }
        if (const auto* recoil = registry.try_get<const RecoilComponent>(entity)) {
            hash = mix(hash, &kRecoilDomain, sizeof(kRecoilDomain));
            hash = mixFloat(hash, recoil->pitch);
            hash = mixFloat(hash, recoil->yaw);
            hash = mixFloat(hash, recoil->pitchVelocity);
            hash = mixFloat(hash, recoil->yawVelocity);
            hash = mix(hash, &recoil->shots, sizeof(recoil->shots));
            hash = mix(hash, &recoil->quietTicks, sizeof(recoil->quietTicks));
        }

        // WHERE A MOVING PLATFORM IS ON ITS PATH (S35), only for an entity that has the component: a tick writes the segment, the distance along it and the wait that is
        // left, and the next tick reads them, so they are state by the rule at the top of StateHash.hpp. The path, the speed and the pause are authored and are not
        // (the table of a tile collider and a character controller's slope limit are not either); the platform's transform and velocity are hashed above, as any
        // body's. A scene with none contributes nothing, so no pinned value moves.
        if (const auto* platform = registry.try_get<const MovingPlatformComponent>(entity)) {
            hash = mix(hash, &kPlatformDomain, sizeof(kPlatformDomain));
            hash = mix(hash, &platform->segment, sizeof(platform->segment));
            hash = mixFloat(hash, platform->along);
            const int32_t waiting = platform->pauseLeft;
            hash = mix(hash, &waiting, sizeof(waiting));
        }

        // A 2D CAMERA RIG's state (S16, core/CameraFollow.hpp): where the follow had put the camera, how fast it was going, the look-ahead, where the target
        // was on the last tick, the zoom and its velocity, the shake's trauma, and the two authored fields a script writes while the game runs (the target and
        // the zoom it heads for). A tick writes all of it and the next reads it, so it is state by the rule at the top of StateHash.hpp. What a scene authors and
        // no tick writes (the model, the smoothing, the dead zone, the bounds, the shake and pixel settings) is not, and nothing the renderer makes of it
        // (the shake's offset, the snap, the fit, parallax) ever is. A scene with no rig contributes nothing, so no pinned value moves.
        if (const auto* rig = registry.try_get<const CameraFollowComponent>(entity)) {
            hash = mix(hash, &kCameraRigDomain, sizeof(kCameraRigDomain));
            const uint8_t flags = static_cast<uint8_t>((rig->initialised ? 1u : 0u) | (rig->zoomInitialised ? 2u : 0u) | (rig->hasLastTarget ? 4u : 0u));
            hash = mix(hash, &flags, sizeof(flags));
            hash = mixFloat(hash, rig->position.x);
            hash = mixFloat(hash, rig->position.y);
            hash = mixFloat(hash, rig->velocity.x);
            hash = mixFloat(hash, rig->velocity.y);
            hash = mixFloat(hash, rig->lookAheadValue.x);
            hash = mixFloat(hash, rig->lookAheadValue.y);
            hash = mixFloat(hash, rig->lastTarget.x);
            hash = mixFloat(hash, rig->lastTarget.y);
            hash = mixFloat(hash, rig->zoom);
            hash = mixFloat(hash, rig->zoomVelocity);
            hash = mixFloat(hash, rig->trauma);
            const uint64_t target = rig->target.id;
            hash = mix(hash, &target, sizeof(target));
            hash = mixFloat(hash, rig->zoomTarget);
        }

        // WHERE A SCRIPT IS, which is the rule at the top of the header applied
        // to the one place a game actually writes its logic: a tick writes
        // this and a later tick reads it, so it is state by the same test that
        // admitted velocity.
        //
        // Leaving it out was the dangerous kind of gap, because it makes a
        // replay report SUCCESS while blind. A script keeping a counter, a
        // cooldown or a state-machine phase in here could diverge on tick one
        // and go unnoticed until the tick that turned the counter into a
        // position - by which point the reported divergence names a tick
        // thousands after the one that caused it.
        //
        // Folded in sequence rather than added, unlike entities. The order of
        // `state` is the order the script wrote its names in, and two runs
        // that wrote the same names in a different order have not agreed -
        // that IS a divergence, and the one case where order is the state.
        if (const auto* script = registry.try_get<const ScriptComponent>(entity)) {
            for (const auto& [name, value] : script->state) {
                hash = mix(hash, name.data(), name.size());
                hash = mixFloat(hash, value);
            }

            // The script's own clock, and whether it has started. Derived from
            // the simulation clock rather than accumulated, so it reproduces -
            // but it is read by the next tick, so it still has to be in here or
            // a script enabled one tick apart in two runs hashes the same.
            hash = mixFloat(hash, script->elapsed);
            hash = mixFloat(hash, script->clockOrigin);
            const unsigned char started = script->clockStarted ? 1u : 0u;
            hash = mix(hash, &started, 1);
        }

        // WHICH FRAME A FLIPBOOK IS ON, by the same rule that admitted a
        // script's counter: a tick writes it and the next tick reads it, so it
        // is state rather than a derived look.
        //
        // Only the three fields a tick actually writes. `columns`, `rows` and
        // the rate are authored - they come from the scene and no tick can
        // change them - and hashing authored data would report an edit as a
        // divergence. `playing` is in here because a non-looping animation
        // clears it on the tick it finishes, which makes it a tick's output and
        // not a setting.
        if (const auto* sprite = registry.try_get<const SpriteAnimationComponent>(entity)) {
            hash = mix(hash, &sprite->frame, sizeof(sprite->frame));
            hash = mixFloat(hash, sprite->elapsed);
            const unsigned char playing = sprite->playing ? 1u : 0u;
            hash = mix(hash, &playing, 1);
        }

        // THE TWEENS OF AN ENTITY THAT HAS ANY (S18). A tween is a tick's output read by the next tick (its elapsed
        // time, whether it finished), so it is state; and it is folded ONLY while the entity has a TweenComponent
        // (which the system removes with the last tween), so a world that never tweens contributes not one byte more
        // than it did. All of it is runtime state - nothing here is authored - so all of it is folded, the name of a
        // state value included: two runs that tween different entries have not agreed.
        if (const auto* tweens = registry.try_get<const TweenComponent>(entity)) {
            hash = mix(hash, &kTweenDomain, sizeof(kTweenDomain));
            hash = mix(hash, &tweens->nextId, sizeof(tweens->nextId));
            const auto count = static_cast<uint32_t>(tweens->tweens.size());
            hash = mix(hash, &count, sizeof(count));
            for (const Tween& tween : tweens->tweens) {
                hash = mix(hash, &tween.id, sizeof(tween.id));
                const unsigned char kinds[4] = {static_cast<unsigned char>(tween.target), static_cast<unsigned char>(tween.loop),
                                                static_cast<unsigned char>(tween.finished ? 1u : 0u), 0u};
                hash = mix(hash, kinds, sizeof(kinds));
                hash = mix(hash, &tween.easing, sizeof(tween.easing));
                for (const float value : tween.from) hash = mixFloat(hash, value);
                for (const float value : tween.to) hash = mixFloat(hash, value);
                hash = mixFloat(hash, tween.duration);
                hash = mixFloat(hash, tween.elapsed);
                const auto nameBytes = static_cast<uint32_t>(tween.name.size());
                hash = mix(hash, &nameBytes, sizeof(nameBytes));
                hash = mix(hash, tween.name.data(), tween.name.size());
            }
        }

        // WHERE THE TILES ARE. The engine's own tick never writes a cell, but
        // a game's does - a wall knocked down, a door opened, a crop grown is
        // a cell written on one tick and read by the pathing on the next - so
        // the cells and the size of the map they are laid into are state by
        // the rule at the top of the header.
        //
        // The atlas grid is NOT here, for the reason the sprite's grid is not:
        // it decides which picture a cell shows, and retuning a tileset is an
        // edit rather than a divergence. The renderer's own change detection
        // does include it, because the renderer's question is a different one.
        //
        // Exactly the cells the map describes, as At answers them. A cell the
        // vector holds past the map's end is read by nothing, so two maps that
        // differ only there have not diverged - and a map never written and
        // the same map filled with empties read alike through At, so they
        // must hash alike too: it is the logical content that is state, not
        // the length of the vector holding it. Bounded by the cap, past which
        // nothing allocates or draws and the size already tells the maps apart.
        if (const auto* tilemap = registry.try_get<const TilemapComponent>(entity)) {
            hash = mix(hash, &tilemap->width, sizeof(tilemap->width));
            hash = mix(hash, &tilemap->height, sizeof(tilemap->height));
            // The count is 64-bit, because a map whose size was written directly
            // may be over the cap; what is present is at most the vector's length.
            const uint64_t cellCount = tilemap->cellCount();
            const size_t present = static_cast<size_t>(
                tilemap->cells.size() < cellCount ? tilemap->cells.size() : cellCount);
            if (present > 0) hash = mix(hash, tilemap->cells.data(), present * sizeof(int32_t));
            if (tilemap->withinCap()) {
                const int32_t empty = TilemapComponent::kEmpty;
                for (uint64_t i = present; i < cellCount; ++i) hash = mix(hash, &empty, sizeof(empty));
            }
        }

        // WHICH GROUPS THE ENTITY IS IN, after every other term of its own. Authored, like a
        // tilemap's cells, and state all the same: a script reads a group on the next tick (the
        // lookup block), and the next tick's behaviour is exactly what this number is for. Folded
        // only when there is a group, so an entity without one - every entity of every scene that
        // existed before groups - contributes what it always did. TagComponent is NOT here and stays
        // out: the name is authored display data, and hashing it would report a rename as a
        // divergence; a game that renames at run time and looks up by name registers a contributor.
        if (const auto* groups = registry.try_get<const GroupsComponent>(entity)) {
            hash = mixGroups(hash, *groups);
        }

        // WHETHER THE ENTITY IS SWITCHED OFF (InactiveComponent), after every other term of its own, by the rule at the top
        // of the header: a script or a layer writes the flag on a tick and the next tick reads it, so a run that switched an
        // entity off and a run that did not have not agreed. Folded ONLY when the tag is there - the pattern of the physics
        // switches below - so an entity that is switched on, which is every entity of every recording made before the flag
        // existed, contributes what it always did and no pinned value moves until a game switches something off. What is
        // hashed is the entity's OWN flag. "Inactive in the hierarchy" is a pure function of the flag and the parent links
        // and is not state of its own (HierarchyComponent::parent is not hashed either, which is S6's and X2's to decide).
        if (anyInactive && registry.all_of<InactiveComponent>(entity)) {
            hash = mix(hash, &kInactiveDomain, sizeof(kInactiveDomain));
            const unsigned char off = 1u;
            hash = mix(hash, &off, 1);
        }

        // WHETHER A SCENE SWITCH KEEPS THE ENTITY (PersistOnLoadComponent, core/PersistOnLoad.hpp, card S19), after the flag above and folded the same way: only
        // when the tag is there, so no world that never used it hashes differently. Authored, and state all the same: a script's loadSceneMode and a layer's
        // RequestLoad read it through what survives, so two runs that disagree on which entity is kept have not agreed, and the world each leaves is different.
        if (anyPersist && registry.all_of<PersistOnLoadComponent>(entity)) {
            hash = mix(hash, &kPersistDomain, sizeof(kPersistDomain));
            const unsigned char kept = 1u;
            hash = mix(hash, &kept, 1);
        }

        // THE ADDITIVE SCENE THE ENTITY BELONGS TO (SceneMember, core/SceneMembership.hpp, card X4): folded only when the entity carries one, after the terms above. Runtime
        // only and in no file, and state all the same: which entities an unload takes is a function of it, so two runs that disagree on it have not agreed.
        if (anyMember && registry.all_of<SceneMember>(entity)) {
            hash = mix(hash, &kSceneMemberDomain, sizeof(kSceneMemberDomain));
            const uint32_t scene = registry.get<SceneMember>(entity).id;
            hash = mix(hash, &scene, sizeof(scene));
        }

        // THE HEIGHTMAP FILE A TERRAIN IS READ FROM (HeightfieldColliderComponent::sourcePath, core/HeightfieldCache.hpp, card S25), folded ONLY for an entity whose collider names one, so
        // the procedural terrain and every world without a terrain hash as they always did. What is folded is the CONTENT of the file the solver collides (the decoded picture's
        // hash, its size and white included) and whether it could be read: not the path, which is authored, and not whether a decode happens to be resident, which is a cache's. A
        // run that recorded against one file and a replay that finds another, or none, diverges at the first checkpoint, which is before the first step reads a surface. The authored
        // numbers (scale, thickness, layers) stay unhashed, as every collider's do. The digest decodes on demand through the registry's cache, so the same file hashes alike cold and warm.
        if (anyTerrain) {
            if (const auto* terrain = registry.try_get<const HeightfieldColliderComponent>(entity); terrain != nullptr && !terrain->sourcePath.empty()) {
                const HeightfieldCache::SourceDigest digest = HeightfieldCache::DigestOf(registry, *terrain);
                hash = mix(hash, &kHeightmapDomain, sizeof(kHeightmapDomain));
                const unsigned char status = digest.ok ? 1u : 0u;
                hash = mix(hash, &status, 1);
                hash = mix(hash, &digest.contentHash, sizeof(digest.contentHash));
            }
        }

        // THE TRIANGLES A MESH COLLIDER COLLIDES (MeshColliderComponent, core/MeshColliderCache.hpp, HP11): whether there is a mesh and the hash of its welded content, so a run that
        // recorded against one model and a replay that finds another, or none, diverges at the first checkpoint. Folded only for an entity that has the component, which no world had
        // before it existed. The authored flags and layers stay unhashed, as every collider's do; the digest loads through the registry's cache, so cold and warm hash alike.
        if (anyMeshCollider) {
            if (const auto* meshCollider = registry.try_get<const MeshColliderComponent>(entity)) {
                const MeshColliderCache::Digest digest = MeshColliderCache::DigestOf(registry, entity, *meshCollider);
                hash = mix(hash, &kMeshColliderDomain, sizeof(kMeshColliderDomain));
                const unsigned char status = digest.ok ? 1u : 0u;
                hash = mix(hash, &status, 1);
                hash = mix(hash, &digest.contentHash, sizeof(digest.contentHash));
            }
        }

        // Addition, so the order entities are visited in cannot change the
        // answer. EnTT iterates in an order that depends on how components
        // were added and removed rather than on the state, and folding the
        // per-entity hashes in sequence would report that as a divergence.
        total += hash;
        ++entities;
    }

    // The count, so an entity whose contribution happens to be zero, or a pair
    // that cancels, cannot hide. Folded in at the end where the order-
    // independence above is already established.
    uint64_t hash = mix(total, &entities, sizeof(entities));

    // WHAT THE NEXT SPAWN WILL BE CALLED. The allocator's counter is read by every spawn, so
    // two worlds with the same entities and a different counter name their next entity
    // differently and have not agreed - the rule at the top of the header. Folded in only
    // once it is above 1: a registry that is not in use, or is in use and has handed out
    // nothing, hashes byte for byte as it did before ids existed.
    if (const uint64_t next = EntityIds::NextToAllocate(registry); next > 1) {
        hash = mix(hash, &next, sizeof(next));
    }

    // THE WORLD'S OWN SETTINGS, which are not on any entity.
    //
    // Everything above walks entities, and the registry's context is read by
    // every tick and was hashed by nothing. Most of what lives there is a
    // pointer to a subsystem or a cache and is rightly out - but gravity is
    // not. Every integration step reads it, so two runs under different gravity
    // are two different simulations, and the oracle called them identical right
    // up until something had fallen far enough to notice.
    //
    // That is reachable without anything exotic: gravity is authored per scene
    // and survives registry.clear() in the context, so a scene loaded over
    // another one that failed to overwrite it would diverge with nothing to
    // point at. Narrow on purpose - this is the ctx entry that meets the rule
    // at the top of the header, not an argument for hashing the context
    // wholesale.
    if (const auto* physics = registry.ctx().find<const PhysicsSettings>()) {
        hash = mixVec3(hash, physics->gravity);
        const unsigned char ground = physics->hasGroundPlane ? 1u : 0u;
        hash = mix(hash, &ground, 1);
        hash = mixFloat(hash, physics->groundPlaneY);

        // The two opt-in switches change what a tick computes, so a run with one
        // on is a different simulation from the same scene with it off. Folded in
        // ONLY when on: with both off the hash is byte for byte what it was, which
        // is what every recording and kCanonical were made against.
        if (physics->stableContactOrder || physics->sortedContactExits) {
            const unsigned char switches = static_cast<unsigned char>(
                (physics->stableContactOrder ? 1u : 0u) | (physics->sortedContactExits ? 2u : 0u));
            hash = mix(hash, &switches, 1);
        }

        // The solver's tuning numbers (PhysicsSettings::solver) change what every tick computes, so a run under one value and a replay under another
        // are two simulations and must disagree at the first checkpoint, not agree by luck. The SANITISED block is folded, so the hash is a function
        // of what the solver used (a NaN slop hashes as the default it becomes), and ONLY when it is not the defaults: nothing is mixed at the
        // defaults, which is what every recording, kCanonical and every game's baseline were made against. One marker byte, so that the block can be
        // told from the switch byte before it, then each field's bytes in declaration order (a count as its four bytes, a float by its bits).
        const SolverSettings solver = physics->solver.Sanitised();
        if (!solver.IsDefault()) {
            constexpr unsigned char kSolverMarker = 0x53;   // 'S'
            hash = mix(hash, &kSolverMarker, 1);
            const int32_t velocityIterations = solver.velocityIterations;
            const int32_t jointIterations = solver.jointIterations;
            hash = mix(hash, &velocityIterations, sizeof(velocityIterations));
            hash = mix(hash, &jointIterations, sizeof(jointIterations));
            hash = mixFloat(hash, solver.slop);
            hash = mixFloat(hash, solver.correction);
            hash = mixFloat(hash, solver.restVelocity);
            hash = mixFloat(hash, solver.bounceBurial);
            hash = mixFloat(hash, solver.sleepLinearVelocity);
            hash = mixFloat(hash, solver.sleepAngularVelocity);
            hash = mixFloat(hash, solver.sleepTime);
            hash = mixFloat(hash, solver.sleepWakeDistance);
            hash = mixFloat(hash, solver.defaultFriction);
            hash = mixFloat(hash, solver.defaultRestitution);
            hash = mixFloat(hash, solver.stepHz);
        }
    }

    // THE PER-PAIR COLLISION EXCEPTIONS (PhysicsSystem::IgnoreCollision, core/PhysicsSettings.hpp): which pairs of entities the solver was told to let pass through each
    // other. State: a tick writes one and a later tick's solve reads it, so two runs that differ in one are two simulations and must disagree at the next checkpoint.
    // Folded ONLY while at least one pair has both its handles valid in THIS registry (the hash takes a const registry and cannot prune, and the context outlives
    // registry.clear(): a stale pair, or one a recycled handle would otherwise inherit, is never counted), and as a SUM of per-pair hashes, each over the pair's two
    // entity seeds put in a canonical order (a stable id where the entity has one, its index otherwise, as the entity walk seeds it). So the order the vector is stored
    // in (it is sorted by FULL handle, and the version is in the high bits: it depends on how many scenes the process loaded), which way round a pair was given and
    // the order pairs were added in are none of them state, and with none the hash is byte for byte what it was. After PhysicsSettings and before the world hold:
    // the shared fold order.
    if (const auto* exceptions = registry.ctx().find<const CollisionExceptions>(); exceptions != nullptr && !exceptions->pairs.empty()) {
        // Per-pair hashes, collected and made unique before they are added: a vector a game wrote to by hand may name one pair twice, and a pair is state once.
        std::vector<uint64_t> ones;
        ones.reserve(exceptions->pairs.size());
        for (const uint64_t key : exceptions->pairs) {
            const auto low = static_cast<entt::entity>(static_cast<uint32_t>(key & 0xFFFFFFFFull));
            const auto high = static_cast<entt::entity>(static_cast<uint32_t>(key >> 32));
            // An entity paired with itself is no exception (IgnoreCollision refuses it; a vector written by hand can hold one) and is not state.
            if (low == high || !registry.valid(low) || !registry.valid(high)) continue;
            uint64_t first = seedFor(registry, low);
            uint64_t second = seedFor(registry, high);
            if (first > second) std::swap(first, second);
            uint64_t one = mix(kSeed, &kExceptionsDomain, sizeof(kExceptionsDomain));
            one = mix(one, &first, sizeof(first));
            one = mix(one, &second, sizeof(second));
            ones.push_back(one);
        }
        std::sort(ones.begin(), ones.end());
        ones.erase(std::unique(ones.begin(), ones.end()), ones.end());
        if (!ones.empty()) {
            uint64_t pairTotal = 0;
            for (const uint64_t one : ones) pairTotal += one;
            hash = mix(hash, &kExceptionsDomain, sizeof(kExceptionsDomain));
            hash = mix(hash, &pairTotal, sizeof(pairTotal));
        }
    }

    // THE WORLD HOLD (core/TimeControl.hpp), which is the one piece of the pacing dial that is state: it
    // decides what a tick does (the engine's physics, flipbooks, scripts and contact events skip), a tick
    // writes it and a later tick reads it. Scale, pause, hit-stop and the deltas the pacer publishes are NOT:
    // two valid runs of one recording differ in them (a hit-stop lasts a different number of frames at 60 and
    // at 144 Hz) and hashing them would call that a divergence. What is folded is the indefinite hold, the
    // counted hold's remaining ticks, and how many ticks the world has been held in all (SimulationClock::
    // heldTicks, which is what a script's elapsed time is derived from). ONLY when any of the three is
    // non-zero, so a run that never holds hashes byte for byte as it did before the dial existed. After the
    // PhysicsSettings above and before the events and the game's contributors below: the shared fold order.
    {
        const TimeControl* dial = TimeControl::Find(registry);
        const SimulationClock* clock = registry.ctx().find<const SimulationClock>();
        const unsigned char worldHeld = (dial != nullptr && dial->worldHeld) ? 1u : 0u;
        const uint32_t holdRemaining = dial != nullptr ? dial->holdTicksRemaining : 0u;
        const uint64_t heldTicks = clock != nullptr ? clock->heldTicks : 0u;
        if (worldHeld != 0 || holdRemaining != 0 || heldTicks != 0) {
            hash = mix(hash, &kWorldHoldDomain, sizeof(kWorldHoldDomain));
            hash = mix(hash, &worldHeld, 1);
            hash = mix(hash, &holdRemaining, sizeof(holdRemaining));
            hash = mix(hash, &heldTicks, sizeof(heldTicks));
        }
    }

    // THE EVENTS WAITING TO BE DELIVERED. The checkpoint hash is taken at the top of a tick, before
    // the tick moves what was emitted in the last one into the list scripts and layers read, so
    // what is pending is what the next tick will react to: a tick wrote it and a later tick reads
    // it, which is the rule at the top of the header. Folded COMMUTATIVELY, one mixed value per
    // event added into a sum and the count beside it, the way entities are above, so the order
    // events were emitted in is not state (and the delivery order does not depend on it either:
    // EventQueue sorts by a total key). Only when something is pending, so a game that never
    // emits hashes as it did. SCENE_LOADED is derived from the scene generation, is never pending
    // and adds nothing; the ids in an event are raw stable ids and never tokens, which carry the
    // scene generation and would make the hash a function of how many scenes the process loaded.
    if (const auto& pending = EventQueue::Pending(registry); !pending.empty()) {
        uint64_t eventTotal = 0;
        for (const EventQueue::Event& event : pending) eventTotal += mixEvent(event);
        const uint64_t eventCount = pending.size();
        hash = mix(hash, &kEventsDomain, sizeof(kEventsDomain));
        hash = mix(hash, &eventTotal, sizeof(eventTotal));
        hash = mix(hash, &eventCount, sizeof(eventCount));
    }

    // THE RANDOM STREAMS (core/RandomService.hpp): the root seed, how many streams there are and one mixed
    // (key, state) per stream ADDED, so the order they were created in is not state (the argument the entity
    // walk makes about the registry's view order). A tick writes a stream's state and a later tick reads it,
    // which is the rule at the top of the header, and it is why a script that draws in a different order than in
    // the recording changes the hash at the next checkpoint and does not silently diverge.
    //
    // ONLY once a stream exists, the guard every term after the entity walk follows and the rule at the foot of
    // this function states: a registry with no service, or a service nobody has drawn from (an app that merely
    // pinned a seed), hashes byte for byte as it did before the service existed, so no kCanonical, recording or
    // golden moves. The terms are independent and guarded separately, so landing one without another changes
    // nothing for the other. The fold order, shared by every card that adds one: the entity walk, the id
    // counter, PhysicsSettings, the world hold, the pending events, THIS, the audio ledger (S11, below), the globals (S19, below it), then the game's contributors. The
    // claimed and pinned flags stay out on purpose (they say how the seed arrived, not what a tick will draw), and
    // so do the engine's particles, which are per-frame and cosmetic and draw from a stateless keyed hash that
    // never creates a service (core/ParticleSystem.hpp).
    if (const auto* random = registry.ctx().find<const RandomService>(); random != nullptr && random->StreamCount() != 0) {
        Mixer folded(mix(kSeed, &kRandomDomain, sizeof(kRandomDomain)));
        random->FoldInto(folded);
        const uint64_t value = folded.Value();
        hash = mix(hash, &value, sizeof(value));
    }

    // THE AUDIO LEDGER (S11): what the simulation asked of audio and the clock it is answered from, only once a command has been
    // issued since the last reset. Guarded like the services above and NOT a registered contributor, which moves every hash even
    // when it folds nothing (the contributor total and count below): a registry that never played through the ledger hashes exactly
    // as it did before the ledger existed. The fold order stays: the random service, THIS, then the game's contributors. Nothing of
    // the engine's half is in it (core/AudioLedger.hpp).
    if (const auto* ledger = registry.ctx().find<AudioLedger>(); ledger != nullptr && ledger->Active()) {
        Mixer folded(mix(kSeed, &kAudioLedgerDomain, sizeof(kAudioLedgerDomain)));
        ledger->FoldInto(folded);
        const uint64_t value = folded.Value();
        hash = mix(hash, &value, sizeof(value));
    }

    // THE GLOBALS (S19): the named numbers and strings a level change keeps (core/GlobalState.hpp), only while there are any, guarded like the terms above and for the same reason: a
    // registry that never set one hashes exactly as it did before they existed. After the audio ledger and before the game's contributors, which is the fold order every card shares.
    if (const auto* globals = registry.ctx().find<GlobalState>(); globals != nullptr && !globals->Empty()) {
        Mixer folded(mix(kSeed, &kGlobalsDomain, sizeof(kGlobalsDomain)));
        globals->FoldInto(folded);
        const uint64_t value = folded.Value();
        hash = mix(hash, &value, sizeof(value));
    }

    // THE ADDITIVE SCENES THAT ARE LOADED (X4): the ids and how many entities each made, in load order, only while any is loaded, guarded like the terms above. The files' paths are
    // not folded: a scene renamed on disk is the same world. After the globals and before the game's contributors, the order every card shares.
    if (const auto* loaded = SceneMembership::Find(registry); loaded != nullptr && !loaded->scenes.empty()) {
        Mixer folded(mix(kSeed, &kLoadedScenesDomain, sizeof(kLoadedScenesDomain)));
        for (const AdditiveScene& scene : loaded->scenes) {
            folded.U64(scene.id);
            folded.U64(scene.entities);
        }
        const uint64_t value = folded.Value();
        hash = mix(hash, &value, sizeof(value));
    }

    // WHAT THE GAME SAYS ITS STATE IS, for the games whose state is not in the
    // registry at all. See the header for why that is the ordinary case rather
    // than an exotic one.
    //
    // Each contributor is seeded by its own NAME and the results are ADDED, so
    // the order they were registered in cannot change the answer - the same
    // argument the entity walk makes about EnTT's iteration order, one level up.
    // A registration moved between two translation units is not a divergence.
    if (!contributors().empty()) {
        uint64_t gameTotal = 0;
        uint64_t count = 0;

        for (const Contributor& contributor : contributors()) {
            Mixer mixer(mix(1469598103934665603ull, contributor.name.data(),
                            contributor.name.size()));
            contributor.fn(registry, mixer);
            gameTotal += mixer.Value();
            ++count;
        }

        hash = mix(hash, &gameTotal, sizeof(gameTotal));
        hash = mix(hash, &count, sizeof(count));
    }

    // Guarded on there being any, deliberately. A run with nothing registered
    // has to hash exactly what it hashed before this existed, or every recording
    // ever made stops comparing against the engine that made it - and the whole
    // point of the number is that it survives leaving the process.
    return hash;
}

} // namespace Supersonic::StateHash
