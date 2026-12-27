#include "core/Activation.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/AudioLedger.hpp"
#include "core/GlobalState.hpp"
#include "core/CameraFollow.hpp"
#include "core/CameraRig3D.hpp"
#include "core/PlayerAim.hpp"
#include "core/StateHash.hpp"
#include "core/Components.hpp"
#include "core/Decals.hpp"
#include "core/EntityIds.hpp"
#include "core/EventQueue.hpp"
#include "core/AnimationGraphSystem.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/MeshColliderCache.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/RagdollSystem.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/OrderSystem.hpp"
#include "core/RandomService.hpp"
#include "core/SceneMembership.hpp"
#include "core/RootMotion.hpp"
#include "core/SimAnimator.hpp"
#include "core/SimulationClock.hpp"
#include "core/SplineComponents.hpp"
#include "core/StateBreakdown.hpp"
#include "core/TimeControl.hpp"
#include "core/TweenComponent.hpp"
#include "core/VisionSystem.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <string>
#include <utility>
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
uint64_t seedFor(const IdComponent* identity, entt::entity entity) {
    if (const uint64_t stable = identity != nullptr ? identity->value : 0u; stable != 0) {
        const uint64_t hash = mix(kSeed, &kIdSeedDomain, sizeof(kIdSeedDomain));
        return mix(hash, &stable, sizeof(stable));
    }
    const auto index = static_cast<uint32_t>(entt::to_entity(entity));
    return mix(kSeed, &index, sizeof(index));
}

uint64_t seedFor(const entt::registry& registry, entt::entity entity) {
    return seedFor(registry.try_get<const IdComponent>(entity), entity);
}

// One component's storage, looked up once. of() answers as registry.try_get does.
template <class T>
struct Column {
    decltype(std::declval<const entt::registry&>().template storage<T>()) storage;
    explicit Column(const entt::registry& registry) : storage(registry.template storage<T>()) {}
    const T* of(entt::entity entity) const { return storage != nullptr && storage->contains(entity) ? &storage->get(entity) : nullptr; }
};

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
constexpr uint64_t kSimAnimatorDomain = 0x53494d414e494d21ull;   // "SIMANIM!": an animator that runs on the tick (HP5)
constexpr uint64_t kPathFollowerDomain = 0x5041544846574c52ull; // "PATHFWLR": a path follower and how far along it is (HU8)
constexpr uint64_t kCameraRig3DDomain = 0x43414d5249473344ull;  // "CAMRIG3D": a 3D camera rig's state (HU18)
constexpr uint64_t kRiggedCameraDomain = 0x5249474745444341ull; // "RIGGEDCA": a camera a rig has driven (HU18)
constexpr uint64_t kNavAgentDomain = 0x4e41564147454e54ull;      // "NAVAGENT": a movement agent's running state (HS5)
constexpr uint64_t kAnimationGraphDomain = 0x414e494d47524146ull; // "ANIMGRAF": the animation graph of an animator on the tick (HP13)
constexpr uint64_t kRootMotionDomain = 0x524f4f544d4f544eull;     // "ROOTMOTN": a body moved by its clip's root motion (HP6)
constexpr uint64_t kDecalDomain = 0x444543414c212121ull;          // "DECAL!!!": what Decals::Place keeps to choose the next one it takes (HP4)
constexpr uint64_t kOwnerDomain = 0x4f574e4552212121ull;         // "OWNER!!!": whose unit it is (HS10)
constexpr uint64_t kOrderQueueDomain = 0x4f52444552515545ull;    // "ORDERQUE": a unit's queue of orders (HS10)
constexpr uint64_t kVisionDomain = 0x564953494f4e2121ull;       // "VISION!!": who sees what (HS12, core/VisionSystem.hpp)
constexpr uint64_t kRagdollDomain = 0x524147444f4c4c21ull;        // "RAGDOLL!": a ragdoll's running state (HP8)
constexpr uint64_t kRagdollBoneDomain = 0x524147424f4e4521ull;    // "RAGBONE!": whose a ragdoll body is (HP8)
constexpr uint64_t kRagdollFileDomain = 0x5241474445462121ull;    // "RAGDEF!!": the definition file a ragdoll is made from (HP8)

// "id:12" or "slot:5": how an entity is named in the breakdown, by the same choice the seed makes.
std::string entityText(const entt::registry& registry, entt::entity entity) {
    const uint64_t stable = stableIdOf(registry, entity);
    return EntityKeyText(stable != 0, stable != 0 ? stable : static_cast<uint64_t>(entt::to_entity(entity)));
}

// WHO IS WATCHING THE FOLD (card HS17). The one fold below is told to a watcher, byte by byte and AFTER the byte has gone into the
// chain, so a watcher can see everything and change nothing, and nothing can be hashed that it does not see. Compute watches with
// this one, which does nothing; names for fields are built only for a watcher that says kFields, from a lambda that is otherwise
// never called.
struct NoWatch {
    static constexpr bool kFields = false;
    void beginEntity(const entt::registry&, entt::entity, uint64_t) {}
    void endEntity(uint64_t) {}
    void term(const char*) {}                      // the world's term the next bytes belong to
    void bytes(const void*, size_t) {}             // mixed bytes, for a watcher that does not take fields
};

// Breakdown's: every field under its entity or its term.
struct BreakdownWatch {
    static constexpr bool kFields = true;
    StateBreakdown out;
    EntityState entity;
    bool inEntity{false};
    const char* termName{""};

    void beginEntity(const entt::registry& registry, entt::entity handle, uint64_t seed) {
        entity = EntityState{};
        const uint64_t stable = stableIdOf(registry, handle);
        entity.hasId = stable != 0;
        entity.key = stable != 0 ? stable : static_cast<uint64_t>(entt::to_entity(handle));
        if (const auto* tag = registry.try_get<const TagComponent>(handle)) entity.name = tag->tag;
        entity.seed = seed;
        inEntity = true;
    }
    void endEntity(uint64_t hash) {
        entity.hash = hash;
        out.entities.push_back(std::move(entity));
        inEntity = false;
    }
    void term(const char* name) { termName = name; }
    void bytes(const void*, size_t) {}

    void field(std::string path, FieldType type, const void* data, size_t size, bool mixed) {
        Field one{std::move(path), type, size != 0 ? std::string(static_cast<const char*>(data), size) : std::string(), mixed};
        if (inEntity) {
            entity.fields.push_back(std::move(one));
            return;
        }
        // A term is made by its first field, so a term whose guard passed and that folded nothing is not listed.
        if (out.world.empty() || out.world.back().name != termName) out.world.push_back(WorldTerm{termName, {}});
        out.world.back().fields.push_back(std::move(one));
    }
};

// HashTick's: each entity's hash and a hash of each term's bytes, no names.
struct TickWatch {
    static constexpr bool kFields = false;
    std::vector<EntityHash> entities;
    std::vector<NamedHash> terms;
    EntityHash entity;
    bool inEntity{false};
    const char* termName{""};

    void beginEntity(const entt::registry& registry, entt::entity handle, uint64_t) {
        const uint64_t stable = stableIdOf(registry, handle);
        entity = EntityHash{stable != 0, stable != 0 ? stable : static_cast<uint64_t>(entt::to_entity(handle)), 0};
        inEntity = true;
    }
    void endEntity(uint64_t hash) {
        entity.hash = hash;
        entities.push_back(entity);
        inEntity = false;
    }
    void term(const char* name) { termName = name; }
    void bytes(const void* data, size_t size) {
        if (inEntity) return;
        if (terms.empty() || terms.back().name != termName) terms.push_back(NamedHash{termName, kSeed});
        terms.back().hash = mix(terms.back().hash, data, size);
    }
};

inline std::string textOf(const char* name) { return name; }
template <class Make, class = decltype(std::declval<Make&>()())>
std::string textOf(Make&& make) {
    return make();
}

// One chain of the fold. `name` is a string or a lambda that makes one.
template <class Watch>
struct Chain {
    uint64_t hash;
    Watch& watch;

    template <class Name>
    void put(Name&& name, FieldType type, const void* data, size_t size) {
        hash = mix(hash, data, size);
        if constexpr (Watch::kFields) watch.field(textOf(name), type, data, size, true);
        else watch.bytes(data, size);
    }
    // The 8 bytes that open a component's or a term's part.
    template <class Name>
    void marker(Name&& name, const uint64_t& domain) { put(name, FieldType::Marker, &domain, sizeof(domain)); }
    template <class Name>
    void f32(Name&& name, const float& value) { put(name, FieldType::F32, &value, sizeof(value)); }
    template <class Name>
    void u8(Name&& name, const unsigned char value) { put(name, FieldType::U8, &value, sizeof(value)); }
    template <class Name>
    void u32(Name&& name, const uint32_t value) { put(name, FieldType::U32, &value, sizeof(value)); }
    template <class Name>
    void i32(Name&& name, const int32_t value) { put(name, FieldType::I32, &value, sizeof(value)); }
    template <class Name>
    void u64(Name&& name, const uint64_t value) { put(name, FieldType::U64, &value, sizeof(value)); }
    // Three floats, x, y and z, as mixVec3 folded them. `name` is the field's, without the axis.
    void vec3(const char* name, const glm::vec3& v) {
        f32([&] { return std::string(name) + ".x"; }, v.x);
        f32([&] { return std::string(name) + ".y"; }, v.y);
        f32([&] { return std::string(name) + ".z"; }, v.z);
    }
    void vec2(const char* name, const glm::vec2& v) {
        f32([&] { return std::string(name) + ".x"; }, v.x);
        f32([&] { return std::string(name) + ".y"; }, v.y);
    }
};

// The entity's group names folded as the names SORTED AND UNIQUE, whatever order the component holds
// them in. GroupsComponent keeps that invariant in every mutator and the codec's reader restores it,
// but a game can write `names` directly, and insertion order is not state: so a component that does
// not hold the invariant is folded as its normalised copy and not as it stands. Each name goes in
// with its length, so ("ab", "c") and ("a", "bc") are two different states.
template <class Watch>
void foldGroups(Chain<Watch>& chain, const GroupsComponent& groups) {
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
    if (names->empty()) return;

    chain.marker("Groups", kGroupsDomain);
    chain.u64("Groups.count", names->size());
    for (size_t i = 0; i < names->size(); ++i) {
        const std::string& name = (*names)[i];
        chain.u64([&] { return "Groups[" + std::to_string(i) + "].length"; }, name.size());
        chain.put([&] { return "Groups[" + std::to_string(i) + "].name"; }, FieldType::Text, name.data(), name.size());
    }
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

void Mixer::write(FieldType type, const void* data, size_t bytes) {
    m_hash = mix(m_hash, data, bytes);
    if (m_log != nullptr) {
        std::string name = m_name != nullptr ? std::string(m_name) : "#" + std::to_string(m_writes);
        if (m_name != nullptr && m_indexed) name += "[" + std::to_string(m_index) + "]";
        m_log->push_back(Field{m_prefix + name, type, bytes != 0 ? std::string(static_cast<const char*>(data), bytes) : std::string(), !m_part});
        ++m_writes;
    }
    m_name = nullptr;
}

Mixer Mixer::Part(uint64_t seed, const char* kind, std::string_view id) const {
    Mixer one(seed);
    if (m_log != nullptr) {
        one.m_log = m_log;
        one.m_prefix = m_prefix + kind + "[" + std::string(id) + "].";
        one.m_part = true;
    }
    return one;
}

Mixer Mixer::Part(uint64_t seed, const char* kind, uint64_t id) const {
    return m_log != nullptr ? Part(seed, kind, std::string_view(std::to_string(id))) : Mixer(seed);
}

void Mixer::RecordInto(std::vector<Field>* log, std::string prefix) {
    m_log = log;
    m_prefix = std::move(prefix);
}

void Mixer::Bytes(const void* data, size_t bytes) { write(FieldType::Bytes, data, bytes); }
void Mixer::Text(std::string_view text) { write(FieldType::Text, text.data(), text.size()); }
void Mixer::F32(float value) { write(FieldType::F32, &value, sizeof(value)); }
void Mixer::F64(double value) { write(FieldType::F64, &value, sizeof(value)); }
void Mixer::I64(int64_t value) { write(FieldType::I64, &value, sizeof(value)); }
void Mixer::U64(uint64_t value) { write(FieldType::U64, &value, sizeof(value)); }

void Mixer::Bool(bool value) {
    // One byte, not sizeof(bool), which is not required to be one and is not the
    // same on every compiler. A padded bool would fold the padding too, and
    // padding is not state.
    const unsigned char byte = value ? 1u : 0u;
    write(FieldType::U8, &byte, 1);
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

namespace {

// A term of the world folded through a Mixer of its own (the random service, the audio ledger, the globals, the loaded scenes): its
// value is what goes into the chain, and what the Mixer was given is listed behind it, not mixed, for a watcher that takes fields.
template <class Watch, class Fill>
void foldMixed(Chain<Watch>& chain, const char* term, const uint64_t& domain, const Fill& fill) {
    Mixer folded(mix(kSeed, &domain, sizeof(domain)));
    std::vector<Field> writes;
    if constexpr (Watch::kFields) folded.RecordInto(&writes, std::string(term) + ".");
    fill(folded);
    const uint64_t value = folded.Value();
    chain.watch.term(term);
    chain.u64(term, value);
    if constexpr (Watch::kFields) {
        for (const Field& write : writes) chain.watch.field(write.path, write.type, write.bytes.data(), write.bytes.size(), false);
    }
}

// The whole of what the hash is. Compute, Breakdown and HashTick are this with three watchers.
template <class Watch>
uint64_t fold(const entt::registry& registry, Watch& watch, std::vector<ContributorState>* contributed) {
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
    // HP5: and the same, for a world with no animator at all.
    const auto* animatorStorage = registry.storage<AnimatorComponent>();
    const bool anyAnimator = animatorStorage != nullptr && !animatorStorage->empty();
    // HP13: and for a world with no animation graph.
    const auto* graphStorage = registry.storage<AnimationGraphComponent>();
    const bool anyGraph = graphStorage != nullptr && !graphStorage->empty();
    // HP6: and for a world that moves nothing by a clip's root.
    const auto* rootMotionStorage = registry.storage<RootMotionComponent>();
    const bool anyRootMotion = rootMotionStorage != nullptr && !rootMotionStorage->empty();
    // HP4: and for a world with no decal entity.
    const auto* decalStorage = registry.storage<DecalComponent>();
    const bool anyDecal = decalStorage != nullptr && !decalStorage->empty();

    // Each component's storage, looked up ONCE: try_get on the registry looks it up by type on every call, which this walk would do a dozen
    // times for every entity.
    const Column<TransformComponent> transforms{registry};
    const Column<RigidBodyComponent> bodies{registry};
    const Column<CharacterControllerComponent> controllers{registry};
    const Column<ProjectileComponent> projectiles{registry};
    const Column<PlayerAimComponent> aims{registry};
    const Column<RecoilComponent> recoils{registry};
    const Column<MovingPlatformComponent> platforms{registry};
    const Column<CameraFollowComponent> rigs{registry};
    const Column<ScriptComponent> scripts{registry};
    const Column<SpriteAnimationComponent> sprites{registry};
    const Column<TweenComponent> tweenSets{registry};
    const Column<TilemapComponent> tilemaps{registry};
    const Column<GroupsComponent> groupSets{registry};
    const Column<HeightfieldColliderComponent> terrains{registry};
    const Column<MeshColliderComponent> meshColliders{registry};
    const Column<AnimatorComponent> animators{registry};
    const Column<SimAnimatorComponent> simAnimators{registry};
    const Column<NavAgentComponent> agents{registry};
    const Column<AnimationGraphComponent> graphs{registry};
    const Column<RootMotionComponent> rootMotions{registry};
    const Column<DecalComponent> decals{registry};
    const Column<OwnerComponent> owners{registry};
    const Column<OrderQueueComponent> orderQueues{registry};
    const Column<RagdollComponent> ragdollSpecs{registry};
    const Column<RagdollStateComponent> ragdolls{registry};
    const Column<RagdollBoneComponent> ragdollBones{registry};
    const Column<MeshComponent> meshes{registry};
    const Column<PathFollowerComponent> followers{registry};
    const Column<CameraRig3DComponent> cameraRigs{registry};
    const Column<RiggedCameraComponent> riggedCameras{registry};
    const Column<IdComponent> identities{registry};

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
        Chain<Watch> chain{seedFor(identities.of(entity), entity), watch};
        watch.beginEntity(registry, entity, chain.hash);

        if (const auto* transform = transforms.of(entity)) {
            chain.vec3("Transform.position", transform->position);
            chain.vec3("Transform.rotation", transform->rotation);
            chain.vec3("Transform.scale", transform->scale);
        }

        if (const auto* body = bodies.of(entity)) {
            chain.vec3("RigidBody.velocity", body->velocity);
            chain.vec3("RigidBody.angularVelocity", body->angularVelocity);
            chain.f32("RigidBody.mass", body->mass);

            // Sleep is part of the state, not an optimisation detail. A body
            // asleep on one machine and awake on another will diverge on the
            // next thing that touches it.
            chain.u8("RigidBody.isSleeping", body->isSleeping ? 1u : 0u);
            chain.f32("RigidBody.sleepTimer", body->sleepTimer);

            // THE THREE OPT-IN FIELDS (S2), folded ONLY when one is not its default, so a body that never set one hashes to the number it always did (kCanonical, every recording).
            // They are state by the rule at the top of StateHash.hpp: game code writes them at run time (a fall multiplier switched on at the apex) and a later tick reads them.
            if (body->gravityScale != 1.0f || body->maxLinearSpeed != 0.0f || body->maxFallSpeed != 0.0f) {
                chain.marker("RigidBody.limits", kBodyLimitsDomain);
                chain.f32("RigidBody.gravityScale", body->gravityScale);
                chain.f32("RigidBody.maxLinearSpeed", body->maxLinearSpeed);
                chain.f32("RigidBody.maxFallSpeed", body->maxFallSpeed);
            }
        }

        // A CHARACTER CONTROLLER'S STATE (S2), only for an entity that has the component. Everything of State is hashed, not only what the next Move reads, because game code reads
        // grounded and floorVelocity on a later tick (the rule at the top of StateHash.hpp). The authored half (slope limit, skin, step height) is not state. The floor is named by the
        // entity's stable id when it has one and its index otherwise, as an entity's own seed is (an index alone is a slot, and slots are reused); all ones when there is none.
        if (const auto* controller = controllers.of(entity)) {
            const auto& state = controller->state;
            chain.marker("CharacterController", kCharacterDomain);
            chain.u8("CharacterController.grounded", state.grounded ? 1u : 0u);
            chain.u8("CharacterController.onWall", state.onWall ? 1u : 0u);
            chain.u8("CharacterController.onCeiling", state.onCeiling ? 1u : 0u);
            chain.vec3("CharacterController.floorNormal", state.floorNormal);
            chain.vec3("CharacterController.wallNormal", state.wallNormal);
            chain.vec3("CharacterController.floorVelocity", state.floorVelocity);
            chain.vec3("CharacterController.floorLocalPoint", state.floorLocalPoint);
            chain.vec3("CharacterController.floorPosition", state.floorPosition);
            chain.vec3("CharacterController.floorRotation", state.floorRotation);
            chain.vec3("CharacterController.floorScale", state.floorScale);
            chain.vec3("CharacterController.lastPosition", state.lastPosition);
            uint64_t floor = ~0ull;
            if (state.floorEntity != entt::null && registry.valid(state.floorEntity)) {
                const uint64_t stable = stableIdOf(registry, state.floorEntity);
                floor = stable != 0 ? (kIdSeedDomain ^ stable) : static_cast<uint64_t>(entt::to_entity(state.floorEntity));
            }
            chain.u64("CharacterController.floor", floor);
            chain.u32("CharacterController.ticksSinceGrounded", state.ticksSinceGrounded);
        }

        // A PROJECTILE'S RUNNING STATE (HP1), only for an entity that has the component: the velocity the next tick moves it by, the ticks it has moved, the pierces and bounces it
        // has used and what it has passed through. Its tuning (radius, drag, counts, mask, owner) is authored and no tick writes it; its place is hashed above as any transform's.
        // A scene with none contributes nothing, so no pinned value moves.
        if (const auto* projectile = projectiles.of(entity)) {
            chain.marker("Projectile", kProjectileDomain);
            chain.vec3("Projectile.velocity", projectile->velocity);
            chain.u32("Projectile.ticksAlive", projectile->ticksAlive);
            chain.u32("Projectile.pierced", projectile->pierced);
            chain.u32("Projectile.bounced", projectile->bounced);
            chain.u8("Projectile.stopped", projectile->stopped ? 1 : 0);
            chain.u64("Projectile.passedCount", projectile->passed.size());
            for (size_t i = 0; i < projectile->passed.size(); ++i) {
                const ProjectileComponent::Passed& past = projectile->passed[i];
                uint64_t target = ~0ull;
                if (past.entity != entt::null && registry.valid(past.entity)) {
                    const uint64_t stable = stableIdOf(registry, past.entity);
                    target = stable != 0 ? (kIdSeedDomain ^ stable) : static_cast<uint64_t>(entt::to_entity(past.entity));
                }
                chain.u64([&] { return "Projectile.passed[" + std::to_string(i) + "].entity"; }, target);
                chain.u32([&] { return "Projectile.passed[" + std::to_string(i) + "].part"; }, past.part);
            }
        }

        // A FIRST-PERSON AIM AND ITS RECOIL (HP10, core/PlayerAim.hpp), only for an entity that has the component: the tick writes yaw and pitch and the recoil offset with its
        // velocity and shot counts, and the next tick and the next shot read them, so they are state by the rule at the top of StateHash.hpp. The sensitivity, the rates and the
        // recovery are authored; the camera they are mirrored into, and the camera feel (core/CameraFeel.hpp), are not in any hash. A scene with none contributes nothing.
        if (const auto* aim = aims.of(entity)) {
            chain.marker("PlayerAim", kPlayerAimDomain);
            chain.f32("PlayerAim.yaw", aim->yaw);
            chain.f32("PlayerAim.pitch", aim->pitch);
        }
        if (const auto* recoil = recoils.of(entity)) {
            chain.marker("Recoil", kRecoilDomain);
            chain.f32("Recoil.pitch", recoil->pitch);
            chain.f32("Recoil.yaw", recoil->yaw);
            chain.f32("Recoil.pitchVelocity", recoil->pitchVelocity);
            chain.f32("Recoil.yawVelocity", recoil->yawVelocity);
            chain.u32("Recoil.shots", recoil->shots);
            chain.u32("Recoil.quietTicks", recoil->quietTicks);
        }

        // WHERE A MOVING PLATFORM IS ON ITS PATH (S35), only for an entity that has the component: a tick writes the segment, the distance along it and the wait that is
        // left, and the next tick reads them, so they are state by the rule at the top of StateHash.hpp. The path, the speed and the pause are authored and are not
        // (the table of a tile collider and a character controller's slope limit are not either); the platform's transform and velocity are hashed above, as any
        // body's. A scene with none contributes nothing, so no pinned value moves.
        if (const auto* platform = platforms.of(entity)) {
            chain.marker("MovingPlatform", kPlatformDomain);
            chain.u32("MovingPlatform.segment", platform->segment);
            chain.f32("MovingPlatform.along", platform->along);
            chain.i32("MovingPlatform.pauseLeft", platform->pauseLeft);
        }

        // A 2D CAMERA RIG's state (S16, core/CameraFollow.hpp): where the follow had put the camera, how fast it was going, the look-ahead, where the target
        // was on the last tick, the zoom and its velocity, the shake's trauma, and the two authored fields a script writes while the game runs (the target and
        // the zoom it heads for). A tick writes all of it and the next reads it, so it is state by the rule at the top of StateHash.hpp. What a scene authors and
        // no tick writes (the model, the smoothing, the dead zone, the bounds, the shake and pixel settings) is not, and nothing the renderer makes of it
        // (the shake's offset, the snap, the fit, parallax) ever is. A scene with no rig contributes nothing, so no pinned value moves.
        if (const auto* rig = rigs.of(entity)) {
            chain.marker("CameraFollow", kCameraRigDomain);
            chain.u8("CameraFollow.flags", static_cast<uint8_t>((rig->initialised ? 1u : 0u) | (rig->zoomInitialised ? 2u : 0u) | (rig->hasLastTarget ? 4u : 0u)));
            chain.vec2("CameraFollow.position", rig->position);
            chain.vec2("CameraFollow.velocity", rig->velocity);
            chain.vec2("CameraFollow.lookAheadValue", rig->lookAheadValue);
            chain.vec2("CameraFollow.lastTarget", rig->lastTarget);
            chain.f32("CameraFollow.zoom", rig->zoom);
            chain.f32("CameraFollow.zoomVelocity", rig->zoomVelocity);
            chain.f32("CameraFollow.trauma", rig->trauma);
            chain.u64("CameraFollow.target", rig->target.id);
            chain.f32("CameraFollow.zoomTarget", rig->zoomTarget);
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
        if (const auto* script = scripts.of(entity)) {
            for (size_t i = 0; i < script->state.size(); ++i) {
                const auto& [name, value] = script->state[i];
                // The name is in the path too, so a difference reads as the script's own word for it.
                const auto at = [&, &key = name] { return "Script.state[" + std::to_string(i) + ":" + key + "]"; };
                chain.put([&] { return at() + ".name"; }, FieldType::Text, name.data(), name.size());
                chain.f32([&] { return at() + ".value"; }, value);
            }

            // The script's own clock, and whether it has started. Derived from
            // the simulation clock rather than accumulated, so it reproduces -
            // but it is read by the next tick, so it still has to be in here or
            // a script enabled one tick apart in two runs hashes the same.
            chain.f32("Script.elapsed", script->elapsed);
            chain.f32("Script.clockOrigin", script->clockOrigin);
            chain.u8("Script.clockStarted", script->clockStarted ? 1u : 0u);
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
        if (const auto* sprite = sprites.of(entity)) {
            chain.u32("SpriteAnimation.frame", sprite->frame);
            chain.f32("SpriteAnimation.elapsed", sprite->elapsed);
            chain.u8("SpriteAnimation.playing", sprite->playing ? 1u : 0u);
        }

        // THE TWEENS OF AN ENTITY THAT HAS ANY (S18). A tween is a tick's output read by the next tick (its elapsed
        // time, whether it finished), so it is state; and it is folded ONLY while the entity has a TweenComponent
        // (which the system removes with the last tween), so a world that never tweens contributes not one byte more
        // than it did. All of it is runtime state - nothing here is authored - so all of it is folded, the name of a
        // state value included: two runs that tween different entries have not agreed.
        if (const auto* tweens = tweenSets.of(entity)) {
            chain.marker("Tween", kTweenDomain);
            chain.u32("Tween.nextId", tweens->nextId);
            chain.u32("Tween.count", static_cast<uint32_t>(tweens->tweens.size()));
            for (size_t i = 0; i < tweens->tweens.size(); ++i) {
                const Tween& tween = tweens->tweens[i];
                const auto at = [&](const char* field) { return "Tween[" + std::to_string(i) + "]." + field; };
                chain.u32([&] { return at("id"); }, tween.id);
                // Four bytes, the last of them nothing.
                chain.u8([&] { return at("target"); }, static_cast<unsigned char>(tween.target));
                chain.u8([&] { return at("loop"); }, static_cast<unsigned char>(tween.loop));
                chain.u8([&] { return at("finished"); }, static_cast<unsigned char>(tween.finished ? 1u : 0u));
                chain.u8([&] { return at("reserved"); }, 0u);
                chain.u32([&] { return at("easing"); }, tween.easing);
                for (int k = 0; k < 4; ++k) chain.f32([&] { return at("from") + "[" + std::to_string(k) + "]"; }, tween.from[k]);
                for (int k = 0; k < 4; ++k) chain.f32([&] { return at("to") + "[" + std::to_string(k) + "]"; }, tween.to[k]);
                chain.f32([&] { return at("duration"); }, tween.duration);
                chain.f32([&] { return at("elapsed"); }, tween.elapsed);
                chain.u32([&] { return at("nameBytes"); }, static_cast<uint32_t>(tween.name.size()));
                chain.put([&] { return at("name"); }, FieldType::Text, tween.name.data(), tween.name.size());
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
        if (const auto* tilemap = tilemaps.of(entity)) {
            chain.u32("Tilemap.width", tilemap->width);
            chain.u32("Tilemap.height", tilemap->height);
            // The count is 64-bit, because a map whose size was written directly
            // may be over the cap; what is present is at most the vector's length.
            const uint64_t cellCount = tilemap->cellCount();
            const uint64_t present = tilemap->cells.size() < cellCount ? tilemap->cells.size() : cellCount;
            // The cells past the vector's end read as empty, and are folded as empties while the map is within the cap.
            const uint64_t folded = tilemap->withinCap() ? cellCount : present;
            // In runs of 32 cells, so that a changed tile is named within 32. A run is the same bytes however it is cut.
            constexpr uint64_t kRun = 32;
            int32_t padded[kRun];
            for (uint64_t first = 0; first < folded; first += kRun) {
                const uint64_t length = folded - first < kRun ? folded - first : kRun;
                const int32_t* cells = padded;
                if (first + length <= present) {
                    cells = tilemap->cells.data() + first;
                } else {
                    for (uint64_t i = 0; i < length; ++i) padded[i] = first + i < present ? tilemap->cells[first + i] : TilemapComponent::kEmpty;
                }
                chain.put([&] { return "Tilemap.cells[" + std::to_string(first) + ".." + std::to_string(first + length - 1) + "]"; }, FieldType::I32Array, cells,
                          static_cast<size_t>(length) * sizeof(int32_t));
            }
        }

        // WHICH GROUPS THE ENTITY IS IN, after every other term of its own. Authored, like a
        // tilemap's cells, and state all the same: a script reads a group on the next tick (the
        // lookup block), and the next tick's behaviour is exactly what this number is for. Folded
        // only when there is a group, so an entity without one - every entity of every scene that
        // existed before groups - contributes what it always did. TagComponent is NOT here and stays
        // out: the name is authored display data, and hashing it would report a rename as a
        // divergence; a game that renames at run time and looks up by name registers a contributor.
        if (const auto* groups = groupSets.of(entity)) {
            foldGroups(chain, *groups);
        }

        // WHETHER THE ENTITY IS SWITCHED OFF (InactiveComponent), after every other term of its own, by the rule at the top
        // of the header: a script or a layer writes the flag on a tick and the next tick reads it, so a run that switched an
        // entity off and a run that did not have not agreed. Folded ONLY when the tag is there - the pattern of the physics
        // switches below - so an entity that is switched on, which is every entity of every recording made before the flag
        // existed, contributes what it always did and no pinned value moves until a game switches something off. What is
        // hashed is the entity's OWN flag. "Inactive in the hierarchy" is a pure function of the flag and the parent links
        // and is not state of its own (HierarchyComponent::parent is not hashed either, which is S6's and X2's to decide).
        if (anyInactive && registry.all_of<InactiveComponent>(entity)) {
            chain.marker("Inactive", kInactiveDomain);
            chain.u8("Inactive.value", 1u);
        }

        // WHETHER A SCENE SWITCH KEEPS THE ENTITY (PersistOnLoadComponent, core/PersistOnLoad.hpp, card S19), after the flag above and folded the same way: only
        // when the tag is there, so no world that never used it hashes differently. Authored, and state all the same: a script's loadSceneMode and a layer's
        // RequestLoad read it through what survives, so two runs that disagree on which entity is kept have not agreed, and the world each leaves is different.
        if (anyPersist && registry.all_of<PersistOnLoadComponent>(entity)) {
            chain.marker("Persist", kPersistDomain);
            chain.u8("Persist.value", 1u);
        }

        // THE ADDITIVE SCENE THE ENTITY BELONGS TO (SceneMember, core/SceneMembership.hpp, card X4): folded only when the entity carries one, after the terms above. Runtime
        // only and in no file, and state all the same: which entities an unload takes is a function of it, so two runs that disagree on it have not agreed.
        if (anyMember && registry.all_of<SceneMember>(entity)) {
            chain.marker("SceneMember", kSceneMemberDomain);
            chain.u32("SceneMember.scene", registry.get<SceneMember>(entity).id);
        }

        // THE HEIGHTMAP FILE A TERRAIN IS READ FROM (HeightfieldColliderComponent::sourcePath, core/HeightfieldCache.hpp, card S25), folded ONLY for an entity whose collider names one, so
        // the procedural terrain and every world without a terrain hash as they always did. What is folded is the CONTENT of the file the solver collides (the decoded picture's
        // hash, its size and white included) and whether it could be read: not the path, which is authored, and not whether a decode happens to be resident, which is a cache's. A
        // run that recorded against one file and a replay that finds another, or none, diverges at the first checkpoint, which is before the first step reads a surface. The authored
        // numbers (scale, thickness, layers) stay unhashed, as every collider's do. The digest decodes on demand through the registry's cache, so the same file hashes alike cold and warm.
        if (anyTerrain) {
            if (const auto* terrain = terrains.of(entity); terrain != nullptr && !terrain->sourcePath.empty()) {
                const HeightfieldCache::SourceDigest digest = HeightfieldCache::DigestOf(registry, *terrain);
                chain.marker("Heightmap", kHeightmapDomain);
                chain.u8("Heightmap.read", digest.ok ? 1u : 0u);
                chain.u64("Heightmap.contentHash", digest.contentHash);
            }
        }

        // THE TRIANGLES A MESH COLLIDER COLLIDES (MeshColliderComponent, core/MeshColliderCache.hpp, HP11): whether there is a mesh and the hash of its welded content, so a run that
        // recorded against one model and a replay that finds another, or none, diverges at the first checkpoint. Folded only for an entity that has the component, which no world had
        // before it existed. The authored flags and layers stay unhashed, as every collider's do; the digest loads through the registry's cache, so cold and warm hash alike.
        if (anyMeshCollider) {
            if (const auto* meshCollider = meshColliders.of(entity)) {
                const MeshColliderCache::Digest digest = MeshColliderCache::DigestOf(registry, entity, *meshCollider);
                chain.marker("MeshCollider", kMeshColliderDomain);
                chain.u8("MeshCollider.built", digest.ok ? 1u : 0u);
                chain.u64("MeshCollider.contentHash", digest.contentHash);
            }
        }

        // AN ANIMATOR THAT RUNS ON THE TICK (AnimatorComponent::simulated, core/SimAnimator.hpp, card HP5), folded only for one that is: an animator on the frame clock is presentation
        // and contributes nothing, as before. What the tick writes and a later tick reads: the clip asked for, the one playing and the one fading out, the clocks, the fade, the
        // switches, and the tick count with its anchor. Not the authored blend and start-phase numbers (their effect is in the clocks once a switch happens) and not the picture's
        // step. The rig is folded by its CONTENT, decoded on demand as a heightmap's is, so a run that replays against a changed file diverges and a cold cache hashes as a warm one.
        if (anyAnimator) {
            if (const auto* animator = animators.of(entity); animator != nullptr && animator->simulated) {
                chain.marker("SimAnimator", kSimAnimatorDomain);
                const auto clip = [&](const char* field, const std::string& name) {
                    chain.u64([&] { return std::string(field) + "Bytes"; }, name.size());
                    chain.put(field, FieldType::Text, name.data(), name.size());
                };
                clip("Animator.clipName", animator->clipName);
                clip("Animator.activeClip", animator->activeClip);
                clip("Animator.blendFromClip", animator->blendFromClip);
                chain.f32("Animator.time", animator->time);
                chain.f32("Animator.speed", animator->speed);
                chain.f32("Animator.blendFromTime", animator->blendFromTime);
                chain.f32("Animator.blendRemaining", animator->blendRemaining);
                chain.f32("Animator.blendTotal", animator->blendTotal);
                chain.u8("Animator.loop", animator->loop ? 1u : 0u);
                chain.u8("Animator.playing", animator->playing ? 1u : 0u);
                chain.u8("Animator.finished", animator->finished ? 1u : 0u);
                if (const auto* clock = simAnimators.of(entity)) {
                    chain.u64("SimAnimator.ticks", clock->ticks);
                    chain.f32("SimAnimator.anchorTime", clock->anchorTime);
                    chain.f32("SimAnimator.anchorFromTime", clock->anchorFromTime);
                    chain.f32("SimAnimator.anchorRemaining", clock->anchorRemaining);
                    chain.f32("SimAnimator.anchorSpeed", clock->anchorSpeed);
                    chain.f32("SimAnimator.anchorDelta", clock->anchorDelta);
                    chain.f32("SimAnimator.lastTime", clock->lastTime);
                    chain.f32("SimAnimator.lastFromTime", clock->lastFromTime);
                    chain.f32("SimAnimator.lastRemaining", clock->lastRemaining);
                    chain.u8("SimAnimator.anchorLoop", clock->anchorLoop ? 1u : 0u);
                }
                uint64_t digest = 0;
                const auto* mesh = meshes.of(entity);
                AnimationLibrary* const* library = registry.ctx().find<AnimationLibrary*>();
                if (mesh != nullptr && library != nullptr && *library != nullptr) digest = (*library)->DigestOf((*library)->Acquire(mesh->filePath));
                chain.u64("SimAnimator.rigDigest", digest);
            }
        }

        // A PATH FOLLOWER (HU8, core/SplineComponents.hpp), only for an entity that has the component, so a world without one hashes as it always did. What a tick writes (how far
        // along the path it is, the way back of a ping-pong, whether it is done) and what a script may write between ticks (the speed, the mode, the facing, the spline it names,
        // its route) are folded; the curve itself is authored and is not, as a moving platform's waypoints are not.
        if (const auto* follower = followers.of(entity)) {
            chain.marker("PathFollower", kPathFollowerDomain);
            chain.u64("PathFollower.spline", follower->spline.id);
            chain.f32("PathFollower.speed", follower->speed);
            chain.u8("PathFollower.mode", static_cast<unsigned char>(follower->mode));
            chain.u8("PathFollower.facing", static_cast<unsigned char>(follower->facing));
            chain.f32("PathFollower.distance", follower->distance);
            chain.u8("PathFollower.flags", static_cast<uint8_t>((follower->backwards ? 1u : 0u) | (follower->finished ? 2u : 0u)));
            chain.u64("PathFollower.routeCount", follower->route.size());
            for (const glm::vec3& point : follower->route) chain.vec3("PathFollower.route", point);
        }

        // A 3D CAMERA RIG (HU18, core/CameraRig3D.hpp): only for an entity that has the component, so a world without one hashes as it always did. What a tick leaves behind and
        // the next reads, what selects the winner, and what it looks at; the authored geometry is not folded, as a platform's waypoints are not: it shows in the pose.
        if (const auto* rig = cameraRigs.of(entity)) {
            const CameraRigState& s = rig->state;
            chain.marker("CameraRig3D", kCameraRig3DDomain);
            chain.u8("CameraRig3D.mode", static_cast<uint8_t>(rig->mode));
            chain.u64("CameraRig3D.priority", static_cast<uint64_t>(static_cast<int64_t>(rig->priority)));
            chain.u64("CameraRig3D.camera", rig->camera.id);
            chain.u64("CameraRig3D.target", rig->target.id);
            chain.u64("CameraRig3D.rail", rig->rail.id);
            chain.u8("CameraRig3D.flags", static_cast<uint8_t>((s.live ? 1u : 0u) | (s.initialised ? 2u : 0u) | (s.anglesSet ? 4u : 0u)));
            chain.u64("CameraRig3D.blendTick", s.blendTick);
            chain.u64("CameraRig3D.blendTicks", s.blendTicks);
            for (const CameraRigPose* pose : {&s.blendFrom, &s.pose}) {
                chain.vec3("CameraRig3D.pose.position", pose->position);
                chain.f32("CameraRig3D.pose.yaw", pose->yaw);
                chain.f32("CameraRig3D.pose.pitch", pose->pitch);
                chain.f32("CameraRig3D.pose.fov", pose->fov);
                chain.f32("CameraRig3D.pose.orthoHeight", pose->orthoHeight);
            }
            chain.vec3("CameraRig3D.pivot", s.pivot);
            chain.vec3("CameraRig3D.pivotVelocity", s.pivotVelocity);
            chain.f32("CameraRig3D.yaw", s.yaw);
            chain.f32("CameraRig3D.pitch", s.pitch);
            chain.f32("CameraRig3D.distance", s.distance);
            chain.f32("CameraRig3D.boom", s.boom);
            chain.f32("CameraRig3D.railDistance", s.railDistance);
            chain.f32("CameraRig3D.trauma", s.trauma);
            if (s.blendTick < s.blendTicks) chain.f32("CameraRig3D.blendTurn", s.blendTurn);
        }
        if (const auto* rigged = riggedCameras.of(entity)) {
            chain.marker("RiggedCamera", kRiggedCameraDomain);
            chain.f32("RiggedCamera.fov", rigged->fov);
            chain.f32("RiggedCamera.orthoHeight", rigged->orthoHeight);
            chain.u64("RiggedCamera.aimAngles", rigged->aimAngles ? 1u : 0u);
            if (rigged->cutNext) chain.u64("RiggedCamera.cutNext", 1u);
        }

        // A MOVEMENT AGENT'S RUNNING STATE (HS5, core/NavAgentSystem.hpp), only for an entity that has the component: its orders, velocity, heading, path cursor and stuck window, which
        // a tick writes and a later tick reads. What is authored (radius, speeds, flags) is not: its effect shows in the transforms. A scene with none contributes nothing, so no
        // pinned value moves.
        if (const auto* agent = agents.of(entity)) {
            const NavAgentComponent::State& s = agent->state;
            chain.marker("NavAgent", kNavAgentDomain);
            chain.vec2("NavAgent.velocity", s.velocity);
            chain.vec2("NavAgent.heading", s.heading);
            chain.u8("NavAgent.goal", static_cast<unsigned char>(s.goal));
            chain.u8("NavAgent.status", static_cast<unsigned char>(s.status));
            chain.vec3("NavAgent.target", s.target);
            chain.u64("NavAgent.pathCount", s.path.size());
            for (size_t i = 0; i < s.path.size(); ++i) {
                const auto waypoint = [&](const char* axis) { return "NavAgent.path[" + std::to_string(i) + "]." + axis; };
                chain.f32([&] { return waypoint("x"); }, s.path[i].x);
                chain.f32([&] { return waypoint("y"); }, s.path[i].y);
                chain.f32([&] { return waypoint("z"); }, s.path[i].z);
            }
            chain.u32("NavAgent.cursor", s.cursor);
            chain.u32("NavAgent.windowTicks", s.windowTicks);
            chain.vec2("NavAgent.windowStart", s.windowStart);
            chain.f32("NavAgent.windowRemaining", s.windowRemaining);
            chain.u32("NavAgent.repaths", s.repaths);
        }

        // ITS ANIMATION GRAPH (AnimationGraphComponent, core/AnimationGraphSystem.hpp, HP13), folded only for an animator on the tick that has
        // one: the graph by its content, the parameters that were set, and where each layer is. The states between two ticks are the
        // picture's and are not folded; on the frame clock a graph is presentation.
        if (anyGraph) {
            const auto* driven = graphs.of(entity);
            const auto* animator = driven != nullptr && anyAnimator ? animators.of(entity) : nullptr;
            if (animator != nullptr && animator->simulated) {
                chain.marker("AnimationGraph", kAnimationGraphDomain);
                const auto text = [&](const char* field, const std::string& value) {
                    chain.u64([&] { return std::string(field) + "Bytes"; }, value.size());
                    chain.put(field, FieldType::Text, value.data(), value.size());
                };
                const auto number = [&](const char* field, double value) { chain.u64(field, std::bit_cast<uint64_t>(value)); };
                chain.u64("AnimationGraph.digest", AnimationGraphLibrary::ContentDigest(registry, driven->graphPath));
                chain.u64("AnimationGraph.parameters", driven->parameters.size());
                for (const auto& [name, value] : driven->parameters) {
                    text("AnimationGraph.parameter", name);
                    number("AnimationGraph.value", value);
                }
                chain.u64("AnimationGraph.layers", driven->layers.size());
                for (const AnimationGraphLayerState& layer : driven->layers) {
                    text("AnimationGraph.state", layer.state);
                    text("AnimationGraph.from", layer.from);
                    number("AnimationGraph.phase", layer.phase);
                    number("AnimationGraph.fromPhase", layer.fromPhase);
                    number("AnimationGraph.elapsed", layer.elapsed);
                    number("AnimationGraph.duration", layer.duration);
                    // Folded only when a fade entered its state part way through, so that the others hash as before.
                    if (layer.entered != 0.0) number("AnimationGraph.entered", layer.entered);
                }
            }
        }

        // A BODY MOVED BY ITS CLIP'S ROOT (RootMotionComponent, core/RootMotion.hpp, HP6): what the next tick reads, the settings and the fall.
        // The motion a tick made is not: it is derived from the animator and the rig, which are folded above.
        if (anyRootMotion) {
            if (const auto* motion = rootMotions.of(entity)) {
                chain.marker("RootMotion", kRootMotionDomain);
                chain.u64([] { return std::string("RootMotion.jointBytes"); }, motion->joint.size());
                chain.put("RootMotion.joint", FieldType::Text, motion->joint.data(), motion->joint.size());
                chain.u64("RootMotion.body", motion->body.id);
                chain.u8("RootMotion.turn", motion->turn ? 1u : 0u);
                chain.u8("RootMotion.vertical", motion->vertical ? 1u : 0u);
                chain.u8("RootMotion.apply", motion->apply ? 1u : 0u);
                chain.u8("RootMotion.useGravity", motion->useGravity ? 1u : 0u);
                chain.f32("RootMotion.verticalSpeed", motion->verticalSpeed);
                // The velocity it has yet to take back, folded only when there is one, so that a body it never carried hashes as before.
                if (motion->givenVelocity != glm::vec3(0.0f)) chain.vec3("RootMotion.givenVelocity", motion->givenVelocity);
                // Only when set, so a component from before it hashes as it did.
                if (motion->fromGraph) chain.u8("RootMotion.fromGraph", 1u);
            }
        }

        // A DECAL MADE AT RUN TIME (HP4, Decals::Place): what decides which one is taken next. An authored decal's look is presentation and is not folded.
        if (anyDecal) {
            if (const auto* decal = decals.of(entity); decal != nullptr && decal->placed > 0) {
                chain.marker("Decal", kDecalDomain);
                chain.u64("Decal.placed", decal->placed);
                chain.u64("Decal.born", static_cast<uint64_t>(decal->born));
                chain.u32("Decal.lifetimeTicks", decal->lifetimeTicks);
            }
        }

        // WHOSE UNIT IT IS AND WHAT IT WAS TOLD TO DO (HS10, core/OrderSystem.hpp), only for an entity that has the component. The orders past the count are not orders, and the
        // handed target is state: the queue compares it with the agent's to know whether the order is still being carried out.
        if (const auto* owner = owners.of(entity)) {
            chain.marker("Owner", kOwnerDomain);
            chain.u8("Owner.player", owner->player);
            chain.u8("Owner.team", owner->team);
        }
        if (const auto* queue = orderQueues.of(entity)) {
            chain.marker("OrderQueue", kOrderQueueDomain);
            const uint32_t count = std::min(queue->count, OrderQueueComponent::kCapacity);
            chain.u32("OrderQueue.count", count);
            for (uint32_t i = 0; i < count; ++i) {
                const Order& order = queue->orders[i];
                const auto field = [&](const char* name) { return "OrderQueue.orders[" + std::to_string(i) + "]." + name; };
                chain.u8([&] { return field("kind"); }, static_cast<unsigned char>(order.kind));
                chain.i32([&] { return field("x"); }, order.point.x);
                chain.i32([&] { return field("y"); }, order.point.y);
                chain.i32([&] { return field("z"); }, order.point.z);
            }
            chain.u8("OrderQueue.patrolStarted", queue->patrolStarted ? 1 : 0);
            chain.u8("OrderQueue.returning", queue->returning ? 1 : 0);
            chain.i32("OrderQueue.patrolFrom.x", queue->patrolFrom.x);
            chain.i32("OrderQueue.patrolFrom.y", queue->patrolFrom.y);
            chain.i32("OrderQueue.patrolFrom.z", queue->patrolFrom.z);
            chain.u8("OrderQueue.issued", queue->issued ? 1 : 0);
            chain.vec3("OrderQueue.issuedTarget", queue->issuedTarget);
        }

        // A RAGDOLL (HP8, core/RagdollSystem.hpp), only for the entities that have one of its components: the character's running state, whose each body is, and the
        // content of a definition file a character names (other content is another run, as a graph file's is). The bodies are ordinary bodies, folded above.
        const auto identityOf = [&registry](entt::entity other) -> uint64_t {
            if (other == entt::null || !registry.valid(other)) return ~0ull;
            const uint64_t stable = stableIdOf(registry, other);
            return stable != 0 ? (kIdSeedDomain ^ stable) : static_cast<uint64_t>(entt::to_entity(other));
        };
        const auto matrix = [&chain](const auto& name, const glm::mat4& value) {
            for (int column = 0; column < 4; ++column) {
                for (int row = 0; row < 4; ++row) {
                    chain.f32([&] { return name() + "[" + std::to_string(column * 4 + row) + "]"; }, value[column][row]);
                }
            }
        };
        if (const auto* spec = ragdollSpecs.of(entity); spec != nullptr && !spec->definitionPath.empty()) {
            chain.marker("Ragdoll", kRagdollFileDomain);
            chain.u64("Ragdoll.definition", RagdollLibrary::ContentDigest(registry, spec->definitionPath));
        }
        if (const auto* bone = ragdollBones.of(entity)) {
            chain.marker("RagdollBone", kRagdollBoneDomain);
            chain.u64("RagdollBone.owner", identityOf(bone->owner));
            chain.u32("RagdollBone.joint", bone->joint);
        }
        if (const auto* state = ragdolls.of(entity)) {
            chain.marker("RagdollState", kRagdollDomain);
            chain.u64("RagdollState.serial", state->serial);
            chain.u8("RagdollState.flags", static_cast<uint8_t>((state->frozen ? 1u : 0u) | (state->resting ? 2u : 0u) | (state->wasPlaying ? 4u : 0u)));
            chain.f32("RagdollState.asleepFor", state->asleepFor);
            chain.f32("RagdollState.stillFor", state->stillFor);
            chain.u64("RagdollState.stillAt.count", state->stillAt.size());
            for (size_t i = 0; i < state->stillAt.size(); ++i) {
                for (int axis = 0; axis < 3; ++axis) {
                    chain.f32([&] { return "RagdollState.stillAt[" + std::to_string(i) + "]." + std::to_string(axis); }, state->stillAt[i][axis]);
                }
            }
            chain.u64("RagdollState.links.count", state->links.size());
            for (size_t i = 0; i < state->links.size(); ++i) {
                const RagdollLink& link = state->links[i];
                chain.u32([&] { return "RagdollState.links[" + std::to_string(i) + "].joint"; }, link.joint);
                chain.u64([&] { return "RagdollState.links[" + std::to_string(i) + "].body"; }, identityOf(link.body));
                matrix([&] { return "RagdollState.links[" + std::to_string(i) + "].bind"; }, link.bind);
            }
            chain.u64("RagdollState.rest.count", state->rest.size());
            for (size_t i = 0; i < state->rest.size(); ++i) {
                matrix([&] { return "RagdollState.rest[" + std::to_string(i) + "]"; }, state->rest[i]);
            }
            chain.u64("RagdollState.frozenPose.count", state->frozenPose.size());
            for (size_t i = 0; i < state->frozenPose.size(); ++i) {
                matrix([&] { return "RagdollState.frozenPose[" + std::to_string(i) + "]"; }, state->frozenPose[i]);
            }
            // Only a partial or a blending one has these, so that a whole ragdoll hashes as it did.
            if (!state->anchors.empty()) {
                chain.u64("RagdollState.anchors.count", state->anchors.size());
                for (std::size_t i = 0; i < state->anchors.size(); ++i) {
                    const RagdollLink& link = state->anchors[i];
                    chain.u32([&] { return "RagdollState.anchors[" + std::to_string(i) + "].joint"; }, link.joint);
                    chain.u64([&] { return "RagdollState.anchors[" + std::to_string(i) + "].body"; }, identityOf(link.body));
                    matrix([&] { return "RagdollState.anchors[" + std::to_string(i) + "].bind"; }, link.bind);
                }
            }
            if (state->blendSeconds > 0.0f) {
                chain.f32("RagdollState.blendSeconds", state->blendSeconds);
                chain.f32("RagdollState.blendFor", state->blendFor);
                // Only a blend that replaced a partial ragdoll has these.
                if (!state->blendFrom.empty()) {
                    chain.u64("RagdollState.blendFrom.count", state->blendFrom.size());
                    for (std::size_t i = 0; i < state->blendFrom.size(); ++i) {
                        chain.u32([&] { return "RagdollState.blendFrom[" + std::to_string(i) + "].joint"; }, state->blendFrom[i].joint);
                        matrix([&] { return "RagdollState.blendFrom[" + std::to_string(i) + "].local"; }, state->blendFrom[i].local);
                    }
                }
            }
        }

        // Addition, so the order entities are visited in cannot change the
        // answer. EnTT iterates in an order that depends on how components
        // were added and removed rather than on the state, and folding the
        // per-entity hashes in sequence would report that as a divergence.
        total += chain.hash;
        ++entities;
        watch.endEntity(chain.hash);
    }

    // The count, so an entity whose contribution happens to be zero, or a pair
    // that cancels, cannot hide. Folded in at the end where the order-
    // independence above is already established.
    Chain<Watch> chain{mix(total, &entities, sizeof(entities)), watch};

    // WHAT THE NEXT SPAWN WILL BE CALLED. The allocator's counter is read by every spawn, so
    // two worlds with the same entities and a different counter name their next entity
    // differently and have not agreed - the rule at the top of the header. Folded in only
    // once it is above 1: a registry that is not in use, or is in use and has handed out
    // nothing, hashes byte for byte as it did before ids existed.
    if (const uint64_t next = EntityIds::NextToAllocate(registry); next > 1) {
        watch.term("ids");
        chain.u64("ids.next", next);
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
        watch.term("physics");
        chain.vec3("physics.gravity", physics->gravity);
        chain.u8("physics.hasGroundPlane", physics->hasGroundPlane ? 1u : 0u);
        chain.f32("physics.groundPlaneY", physics->groundPlaneY);

        // The opt-in switches change what a tick computes, so a run with one
        // on is a different simulation from the same scene with it off. Folded in
        // ONLY when on: with all off the hash is byte for byte what it was, which
        // is what every recording and kCanonical were made against.
        if (physics->stableContactOrder || physics->sortedContactExits || physics->canonicalOrder || physics->canonicalScriptOrder ||
            physics->groundPlaneUsesShapes) {
            chain.u8("physics.switches", static_cast<unsigned char>((physics->stableContactOrder ? 1u : 0u) | (physics->sortedContactExits ? 2u : 0u) |
                                                                   (physics->canonicalOrder ? 4u : 0u) | (physics->canonicalScriptOrder ? 8u : 0u) |
                                                                   (physics->groundPlaneUsesShapes ? 16u : 0u)));
        }

        // The solver's tuning numbers (PhysicsSettings::solver) change what every tick computes, so a run under one value and a replay under another
        // are two simulations and must disagree at the first checkpoint, not agree by luck. The SANITISED block is folded, so the hash is a function
        // of what the solver used (a NaN slop hashes as the default it becomes), and ONLY when it is not the defaults: nothing is mixed at the
        // defaults, which is what every recording, kCanonical and every game's baseline were made against. One marker byte, so that the block can be
        // told from the switch byte before it, then each field's bytes in declaration order (a count as its four bytes, a float by its bits).
        const SolverSettings solver = physics->solver.Sanitised();
        if (!solver.IsDefault()) {
            constexpr unsigned char kSolverMarker = 0x53;   // 'S'
            chain.u8("physics.solver", kSolverMarker);
            chain.i32("physics.solver.velocityIterations", solver.velocityIterations);
            chain.i32("physics.solver.jointIterations", solver.jointIterations);
            chain.f32("physics.solver.slop", solver.slop);
            chain.f32("physics.solver.correction", solver.correction);
            chain.f32("physics.solver.restVelocity", solver.restVelocity);
            chain.f32("physics.solver.bounceBurial", solver.bounceBurial);
            chain.f32("physics.solver.sleepLinearVelocity", solver.sleepLinearVelocity);
            chain.f32("physics.solver.sleepAngularVelocity", solver.sleepAngularVelocity);
            chain.f32("physics.solver.sleepTime", solver.sleepTime);
            chain.f32("physics.solver.sleepWakeDistance", solver.sleepWakeDistance);
            chain.f32("physics.solver.defaultFriction", solver.defaultFriction);
            chain.f32("physics.solver.defaultRestitution", solver.defaultRestitution);
            chain.f32("physics.solver.stepHz", solver.stepHz);
        }
    }

    // The ragdoll switch that keeps a limb out of the floor (RagdollSettings::keepLimbsOutOfLevel, HP8) is the other setting that changes what a tick computes, and a
    // game's rather than the scene's. ONLY when on, so a game without it hashes as it did. Listed with the physics settings.
    if (const auto* ragdoll = registry.ctx().find<const RagdollSettings>(); ragdoll != nullptr && ragdoll->keepLimbsOutOfLevel) {
        watch.term("physics");
        chain.u8("physics.ragdollKeepsLimbsOut", 1u);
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
            watch.term("exceptions");
            chain.marker("exceptions", kExceptionsDomain);
            chain.u64("exceptions.pairTotal", pairTotal);
            if constexpr (Watch::kFields) {
                // Which pairs, for a reader: the two entities of each, the lower name first, each pair once.
                std::vector<std::string> names;
                for (const uint64_t key : exceptions->pairs) {
                    const auto low = static_cast<entt::entity>(static_cast<uint32_t>(key & 0xFFFFFFFFull));
                    const auto high = static_cast<entt::entity>(static_cast<uint32_t>(key >> 32));
                    if (low == high || !registry.valid(low) || !registry.valid(high)) continue;
                    std::string first = entityText(registry, low);
                    std::string second = entityText(registry, high);
                    if (second < first) std::swap(first, second);
                    names.push_back(first + " " + second);
                }
                std::sort(names.begin(), names.end());
                names.erase(std::unique(names.begin(), names.end()), names.end());
                for (size_t i = 0; i < names.size(); ++i) {
                    watch.field("exceptions.pair[" + std::to_string(i) + "]", FieldType::Text, names[i].data(), names[i].size(), false);
                }
            }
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
            watch.term("hold");
            chain.marker("hold", kWorldHoldDomain);
            chain.u8("hold.worldHeld", worldHeld);
            chain.u32("hold.holdTicksRemaining", holdRemaining);
            chain.u64("hold.heldTicks", heldTicks);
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
        watch.term("events");
        chain.marker("events", kEventsDomain);
        chain.u64("events.total", eventTotal);
        chain.u64("events.count", pending.size());
        if constexpr (Watch::kFields) {
            // Each event, for a reader, in an order of their own (the order they were emitted in is not state).
            std::vector<const EventQueue::Event*> sorted;
            for (const EventQueue::Event& event : pending) sorted.push_back(&event);
            std::sort(sorted.begin(), sorted.end(), [](const EventQueue::Event* a, const EventQueue::Event* b) {
                if (a->name != b->name) return a->name < b->name;
                if (a->kind != b->kind) return a->kind < b->kind;
                if (a->source != b->source) return a->source < b->source;
                if (a->target != b->target) return a->target < b->target;
                return std::memcmp(a->value, b->value, sizeof(a->value)) < 0;
            });
            for (size_t i = 0; i < sorted.size(); ++i) {
                const EventQueue::Event& event = *sorted[i];
                const std::string at = "events[" + std::to_string(i) + "].";
                const auto list = [&](const char* name, FieldType type, const void* data, size_t size) { watch.field(at + name, type, data, size, false); };
                list("name", FieldType::U32, &event.name, sizeof(event.name));
                list("kind", FieldType::U32, &event.kind, sizeof(event.kind));
                list("source", FieldType::U64, &event.source, sizeof(event.source));
                list("target", FieldType::U64, &event.target, sizeof(event.target));
                for (int k = 0; k < 4; ++k) watch.field(at + "value[" + std::to_string(k) + "]", FieldType::F32, &event.value[k], sizeof(float), false);
            }
        }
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
    // counter, PhysicsSettings, the world hold, the pending events, THIS, the audio ledger (S11, below), the globals (S19, below it), the loaded scenes, the vision store (HS12), then the game's contributors. The
    // claimed and pinned flags stay out on purpose (they say how the seed arrived, not what a tick will draw), and
    // so do the engine's particles, which are per-frame and cosmetic and draw from a stateless keyed hash that
    // never creates a service (core/ParticleSystem.hpp).
    if (const auto* random = registry.ctx().find<const RandomService>(); random != nullptr && random->StreamCount() != 0) {
        foldMixed(chain, "random", kRandomDomain, [&](Mixer& out) { random->FoldInto(out); });
    }

    // THE AUDIO LEDGER (S11): what the simulation asked of audio and the clock it is answered from, only once a command has been
    // issued since the last reset. Guarded like the services above and NOT a registered contributor, which moves every hash even
    // when it folds nothing (the contributor total and count below): a registry that never played through the ledger hashes exactly
    // as it did before the ledger existed. The fold order stays: the random service, THIS, then the game's contributors. Nothing of
    // the engine's half is in it (core/AudioLedger.hpp).
    if (const auto* ledger = registry.ctx().find<AudioLedger>(); ledger != nullptr && ledger->Active()) {
        foldMixed(chain, "audio", kAudioLedgerDomain, [&](Mixer& out) { ledger->FoldInto(out); });
    }

    // THE GLOBALS (S19): the named numbers and strings a level change keeps (core/GlobalState.hpp), only while there are any, guarded like the terms above and for the same reason: a
    // registry that never set one hashes exactly as it did before they existed. After the audio ledger and before the game's contributors, which is the fold order every card shares.
    if (const auto* globals = registry.ctx().find<GlobalState>(); globals != nullptr && !globals->Empty()) {
        foldMixed(chain, "globals", kGlobalsDomain, [&](Mixer& out) { globals->FoldInto(out); });
    }

    // THE ADDITIVE SCENES THAT ARE LOADED (X4): the ids and how many entities each made, in load order, only while any is loaded, guarded like the terms above. The files' paths are
    // not folded: a scene renamed on disk is the same world. After the globals and before the game's contributors, the order every card shares.
    if (const auto* loaded = SceneMembership::Find(registry); loaded != nullptr && !loaded->scenes.empty()) {
        foldMixed(chain, "scenes", kLoadedScenesDomain, [&](Mixer& out) {
            for (size_t i = 0; i < loaded->scenes.size(); ++i) {
                out.Named("id", i).U64(loaded->scenes[i].id);
                out.Named("entities", i).U64(loaded->scenes[i].entities);
            }
        });
    }

    // WHO SEES WHAT (HS12): the vision store, only while a game has configured one, guarded like the terms above, after the loaded scenes and before the game's contributors.
    if (const auto* vision = VisionSystem::Find(registry); vision != nullptr) {
        foldMixed(chain, "vision", kVisionDomain, [&](Mixer& out) { vision->FoldInto(out); });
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
            std::vector<Field> writes;
            if constexpr (Watch::kFields) {
                if (contributed != nullptr) mixer.RecordInto(&writes, std::string());
            }
            contributor.fn(registry, mixer);
            gameTotal += mixer.Value();
            ++count;
            if (contributed != nullptr) contributed->push_back(ContributorState{contributor.name, mixer.Value(), std::move(writes)});
        }

        chain.hash = mix(chain.hash, &gameTotal, sizeof(gameTotal));
        chain.hash = mix(chain.hash, &count, sizeof(count));
    }

    // Guarded on there being any, deliberately. A run with nothing registered
    // has to hash exactly what it hashed before this existed, or every recording
    // ever made stops comparing against the engine that made it - and the whole
    // point of the number is that it survives leaving the process.
    return chain.hash;
}

} // namespace

uint64_t Compute(const entt::registry& registry) {
    NoWatch watch;
    return fold(registry, watch, nullptr);
}

StateBreakdown Breakdown(const entt::registry& registry) {
    BreakdownWatch watch;
    std::vector<ContributorState> contributed;
    watch.out.total = fold(registry, watch, &contributed);
    // Canonical orders, so that two registries holding one world give one breakdown: the hash adds entities and contributors in any
    // order, and so must a reader.
    std::stable_sort(watch.out.entities.begin(), watch.out.entities.end(), [](const EntityState& a, const EntityState& b) {
        if (a.hasId != b.hasId) return a.hasId;
        if (a.key != b.key) return a.key < b.key;
        return a.hash < b.hash;
    });
    std::sort(contributed.begin(), contributed.end(), [](const ContributorState& a, const ContributorState& b) { return a.name < b.name; });
    watch.out.contributors = std::move(contributed);
    return std::move(watch.out);
}

TickHashes HashTick(const entt::registry& registry, uint64_t tick, uint32_t chunkSize, bool perEntity) {
    TickWatch watch;
    std::vector<ContributorState> contributed;
    TickHashes out;
    out.tick = tick;
    out.total = fold(registry, watch, &contributed);
    out.chunkSize = chunkSize != 0 ? chunkSize : 1;
    out.terms = std::move(watch.terms);
    std::sort(contributed.begin(), contributed.end(), [](const ContributorState& a, const ContributorState& b) { return a.name < b.name; });
    for (const ContributorState& contributor : contributed) out.contributors.push_back(NamedHash{contributor.name, contributor.value});

    // Breakdown's order, ids first, and then each run of one kind and one chunk is a chunk.
    std::sort(watch.entities.begin(), watch.entities.end(), [](const EntityHash& a, const EntityHash& b) {
        if (a.hasId != b.hasId) return a.hasId;
        if (a.key != b.key) return a.key < b.key;
        return a.hash < b.hash;
    });
    for (const EntityHash& entity : watch.entities) {
        const uint64_t first = entity.key - entity.key % out.chunkSize;
        if (out.chunks.empty() || out.chunks.back().hasId != entity.hasId || out.chunks.back().first != first) out.chunks.push_back(ChunkHash{entity.hasId, first, 0, 0});
        out.chunks.back().hash += entity.hash;
        ++out.chunks.back().count;
    }
    if (perEntity) out.entities = std::move(watch.entities);
    return out;
}

} // namespace Supersonic::StateHash
