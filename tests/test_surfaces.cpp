// SURFACE TYPES (HP14, core/SurfaceId.hpp): the id on a collider's PhysicsMaterialComponent, its codec, and that every query carries it. Contacts, projectile hits, the checkpoint, the table
// and the editor are the later parts of this file.

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/ContactTracker.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/ExportPreset.hpp"
#include "core/MeshColliderCache.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/RuntimeState.hpp"
#include "core/ScriptEngine.hpp"
#include "core/SoundCue.hpp"
#include "core/SceneSerializer.hpp"
#include "core/StateHash.hpp"
#include "core/SurfaceTable.hpp"
#include "core/TransformSystem.hpp"
#include "editor/ContentBrowserPanel.hpp"
#include "editor/InspectorPanel.hpp"
#include "editor/SurfaceInspector.hpp"

#include "core/Json.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <tuple>
#include <utility>
#include <cstring>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

using namespace Supersonic;

namespace {

constexpr float kDt = 1.0f / 60.0f;

entt::entity makeNamed(entt::registry& registry, const char* name, const glm::vec3& position) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, TagComponent{name});
    registry.emplace<TransformComponent>(entity).position = position;
    EntityIds::Assign(registry, entity);
    return entity;
}

entt::entity byName(entt::registry& registry, const std::string& name) {
    for (auto [entity, tag] : registry.view<const TagComponent>().each()) {
        if (tag.tag == name) return entity;
    }
    return entt::null;
}

void setSurface(entt::registry& registry, entt::entity entity, SurfaceId surface) {
    auto* material = registry.try_get<PhysicsMaterialComponent>(entity);
    if (material == nullptr) material = &registry.emplace<PhysicsMaterialComponent>(entity);
    material->surface = surface;
}

// Four colliders in a row along X, at 0, 4, 8 and 12: a metal box (3), a wood box (5), a box with no material, a kinematic sphere (7) that has a rigid body AND a material.
// A tile map (4) at 20, whose cells 0..2 lie under y = 0, and a procedural heightfield (6) far off.
struct Row {
    entt::registry registry;
    entt::entity metal{entt::null}, wood{entt::null}, bare{entt::null}, body{entt::null}, map{entt::null}, ground{entt::null};

    Row() {
        EntityIds::Attach(registry);
        const auto box = [this](const char* name, float x) {
            const entt::entity entity = makeNamed(registry, name, glm::vec3(x, 0.0f, 0.0f));
            registry.emplace<BoxColliderComponent>(entity).size = glm::vec3(1.0f);
            return entity;
        };
        metal = box("Metal", 0.0f);
        wood = box("Wood", 4.0f);
        bare = box("Bare", 8.0f);
        body = makeNamed(registry, "Body", glm::vec3(12.0f, 0.0f, 0.0f));
        registry.emplace<SphereColliderComponent>(body).radius = 0.5f;
        registry.emplace<RigidBodyComponent>(body).isKinematic = true;
        setSurface(registry, metal, 3);
        setSurface(registry, wood, 5);
        setSurface(registry, body, 7);

        map = makeNamed(registry, "Map", glm::vec3(20.0f, 0.0f, 0.0f));
        TilemapComponent tiles;
        tiles.Resize(3, 1);
        for (uint32_t column = 0; column < 3; ++column) tiles.Set(column, 0, TilemapComponent::MakeCell(0));
        registry.emplace<TilemapComponent>(map, tiles);
        registry.emplace<TilemapColliderComponent>(map);
        setSurface(registry, map, 4);

        ground = makeNamed(registry, "Ground", glm::vec3(200.0f, 0.0f, 0.0f));
        registry.emplace<HeightfieldColliderComponent>(ground);
        setSurface(registry, ground, 6);
    }
};

// What the four colliders of the row and the two others read, in the order metal, wood, bare, body, map, ground.
using Reading = std::vector<int>;

const float kColumnX[6] = {0.0f, 4.0f, 8.0f, 12.0f, 21.5f, 200.0f};

Reading rays(Row& row, bool approximate) {
    Reading out;
    QueryFilter filter;
    filter.approximateShapes = approximate;
    for (int i = 0; i < 6; ++i) {
        // The approximate queries have no tile maps (S35), so that column is left out of them.
        if (approximate && i == 4) continue;
        const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(row.registry, glm::vec3(kColumnX[i], 30.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f, filter);
        out.push_back(hit.hit ? static_cast<int>(hit.surface) : -1);
    }
    return out;
}

Reading casts(Row& row) {
    Reading out;
    for (int i = 0; i < 6; ++i) {
        const ShapeCastHit hit = PhysicsSystem::ShapeCast(row.registry, PhysicsShape::MakeSphere(glm::vec3(kColumnX[i], 30.0f, 0.0f), 0.2f), glm::vec3(0.0f, -100.0f, 0.0f), QueryFilter{});
        out.push_back(hit.hit ? static_cast<int>(hit.surface) : -1);
    }
    return out;
}

Reading overlaps(Row& row) {
    Reading out(6, -1);
    const entt::entity order[6] = {row.metal, row.wood, row.bare, row.body, row.map, row.ground};
    for (int i = 0; i < 6; ++i) {
        std::vector<PhysicsSystem::OverlapHit> found;
        const float y = i == 4 ? -0.5f : 0.0f;
        PhysicsSystem::OverlapShapeHits(row.registry, PhysicsShape::MakeSphere(glm::vec3(kColumnX[i], y, 0.0f), 0.2f), found, QueryFilter{});
        for (const PhysicsSystem::OverlapHit& hit : found) {
            if (hit.entity == order[i]) out[static_cast<std::size_t>(i)] = hit.surface;
        }
    }
    return out;
}

std::string text(const Reading& reading) {
    std::string out;
    for (const int value : reading) out += std::to_string(value) + " ";
    return out;
}

#define CHECK_READING(actual, ...) \
    do { \
        const Reading _actual = (actual); \
        const Reading _wanted = __VA_ARGS__; \
        CHECK_MSG(_actual == _wanted, std::string(#actual) + " read " + text(_actual) + "not " + text(_wanted)); \
    } while (false)

// ---- the lookup and the queries -----------------------------------------------------------------------------------------------------

static void testEveryQueryCarriesTheSurface() {
    Row row;
    CHECK(PhysicsSystem::SurfaceOf(row.registry, row.metal) == 3 && PhysicsSystem::SurfaceOf(row.registry, row.wood) == 5);
    CHECK_MSG(PhysicsSystem::SurfaceOf(row.registry, row.body) == 7, "a rigid body's material says what it is made of too");
    CHECK(PhysicsSystem::SurfaceOf(row.registry, row.bare) == kDefaultSurface);
    CHECK(PhysicsSystem::SurfaceOf(row.registry, row.map) == 4 && PhysicsSystem::SurfaceOf(row.registry, row.ground) == 6);
    CHECK_MSG(PhysicsSystem::SurfaceOf(row.registry, entt::null) == kDefaultSurface, "no entity is made of nothing");

    CHECK_READING(rays(row, false), {3, 5, 0, 7, 4, 6});
    CHECK_READING(rays(row, true), {3, 5, 0, 7, 6});
    CHECK_READING(casts(row), {3, 5, 0, 7, 4, 6});
    CHECK_READING(overlaps(row), {3, 5, 0, 7, 4, 6});

    // Every hit of one ray and of one cast, in order.
    std::vector<PhysicsSystem::RayHit> all;
    PhysicsSystem::RaycastAll(row.registry, glm::vec3(-3.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 16.0f, QueryFilter{}, all);
    Reading along;
    for (const PhysicsSystem::RayHit& hit : all) along.push_back(hit.surface);
    CHECK_READING(along, {3, 5, 0, 7});

    std::vector<ShapeCastHit> swept;
    PhysicsSystem::ShapeCastAll(row.registry, PhysicsShape::MakeSphere(glm::vec3(-3.0f, 0.0f, 0.0f), 0.1f), glm::vec3(16.0f, 0.0f, 0.0f), QueryFilter{}, ShapeCastOptions{}, swept);
    Reading sweptSurfaces;
    for (const ShapeCastHit& hit : swept) sweptSurfaces.push_back(hit.surface);
    CHECK_READING(sweptSurfaces, {3, 5, 0, 7});

    // THE CONTROL: change one material and only its readings change; take it away and they are 0.
    setSurface(row.registry, row.wood, 9);
    CHECK_READING(rays(row, false), {3, 9, 0, 7, 4, 6});
    CHECK_READING(casts(row), {3, 9, 0, 7, 4, 6});
    CHECK_READING(overlaps(row), {3, 9, 0, 7, 4, 6});
    row.registry.remove<PhysicsMaterialComponent>(row.metal);
    CHECK_READING(rays(row, false), {0, 9, 0, 7, 4, 6});
    CHECK_READING(rays(row, true), {0, 9, 0, 7, 6});
    CHECK_READING(casts(row), {0, 9, 0, 7, 4, 6});
}

// The hooks of a cast are asked about a hit that already says what it is made of, the cell hook of a tile map included.
struct Seen {
    std::vector<int> targets;
    std::vector<int> cells;
    int refuse{-1};   // the surface refused
};

bool seeTarget(void* user, const ShapeCastHit& hit) {
    Seen& seen = *static_cast<Seen*>(user);
    seen.targets.push_back(hit.surface);
    return static_cast<int>(hit.surface) != seen.refuse;
}

bool seeCell(void* user, const ShapeCastHit& hit) {
    Seen& seen = *static_cast<Seen*>(user);
    seen.cells.push_back(hit.surface);
    return true;
}

static void testTheHooksSeeTheSurface() {
    Row row;
    const PhysicsShape sphere = PhysicsShape::MakeSphere(glm::vec3(-3.0f, 0.0f, 0.0f), 0.1f);
    Seen seen;
    seen.refuse = 3;
    ShapeCastOptions options;
    options.accept = &seeTarget;
    options.acceptUser = &seen;
    const ShapeCastHit hit = PhysicsSystem::ShapeCast(row.registry, sphere, glm::vec3(16.0f, 0.0f, 0.0f), QueryFilter{}, options);
    CHECK_MSG(hit.hit && hit.entity == row.wood && hit.surface == 5, "the metal box was refused by what it is made of");
    CHECK_MSG(seen.targets.size() >= 2 && seen.targets[0] == 3 && seen.targets[1] == 5, "the hook was asked nearest first: " + text(seen.targets));

    ShapeCastOptions cells;
    cells.acceptPart = &seeCell;
    cells.acceptUser = &seen;
    const ShapeCastHit onMap = PhysicsSystem::ShapeCast(row.registry, PhysicsShape::MakeSphere(glm::vec3(21.5f, 10.0f, 0.0f), 0.2f), glm::vec3(0.0f, -20.0f, 0.0f), QueryFilter{}, cells);
    CHECK_MSG(onMap.hit && onMap.surface == 4 && onMap.part == 1u, "the map's middle cell");
    CHECK_MSG(!seen.cells.empty() && seen.cells.front() == 4, "the cell hook saw the map's surface: " + text(seen.cells));
}

// ---- the codec ----------------------------------------------------------------------------------------------------------------------

static void testTheSurfaceIsWrittenOnlyWhenItIsNotTheDefault() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity floor = makeNamed(registry, "Floor", glm::vec3(0.0f));
    registry.emplace<BoxColliderComponent>(floor);
    registry.emplace<PhysicsMaterialComponent>(floor);
    const std::string plain = SceneSerializer::SerializeSnapshot(registry);
    CHECK_MSG(plain.find("\"PhysicsMaterial\": { \"Friction\": 0.400000006, \"Restitution\": 0.300000012 }") != std::string::npos, "a default surface writes the bytes it wrote before HP14");
    CHECK(plain.find("Surface") == std::string::npos);

    registry.get<PhysicsMaterialComponent>(floor).surface = 12;
    const std::string with = SceneSerializer::SerializeSnapshot(registry);
    CHECK_MSG(with.find("\"Restitution\": 0.300000012, \"Surface\": 12 }") != std::string::npos, "and a surface is written after them");

    entt::registry loaded;
    EntityIds::Attach(loaded);
    CHECK(SceneSerializer::DeserializeFromString(loaded, with).ok);
    const entt::entity again = byName(loaded, "Floor");
    CHECK(again != entt::null);
    if (again != entt::null) CHECK(PhysicsSystem::SurfaceOf(loaded, again) == 12);
    CHECK(SceneSerializer::SerializeSnapshot(loaded) == with);

    // What a file may say in its place: never a crash and never a surprise. A number is cut toward zero and held to 0..65535; anything else is 0.
    const auto reads = [&with](const std::string& value) {
        std::string text = with;
        const std::size_t at = text.find("\"Surface\": 12");
        text.replace(at, std::string("\"Surface\": 12").size(), "\"Surface\": " + value);
        entt::registry hostile;
        EntityIds::Attach(hostile);
        CHECK(SceneSerializer::DeserializeFromString(hostile, text).ok);
        return static_cast<int>(PhysicsSystem::SurfaceOf(hostile, byName(hostile, "Floor")));
    };
    CHECK(reads("7") == 7 && reads("65535") == 65535);
    CHECK(reads("2.9") == 2);
    CHECK_MSG(reads("-1") == 0, "a negative is the default: " + std::to_string(reads("-1")));
    CHECK_MSG(reads("70000") == 65535 && reads("1e30") == 65535, "past the end is the end");
    CHECK(reads("\"metal\"") == 0 && reads("true") == 0 && reads("null") == 0);
}

// ---- the simulation -----------------------------------------------------------------------------------------------------------------

// A crate dropped on a floor and pushed along it, for 120 ticks. What the state hash says after every tick.
std::vector<uint64_t> slide(bool surfaces, float friction) {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity floor = makeNamed(registry, "Floor", glm::vec3(0.0f, -0.5f, 0.0f));
    registry.emplace<BoxColliderComponent>(floor).size = glm::vec3(20.0f, 1.0f, 4.0f);
    registry.emplace<PhysicsMaterialComponent>(floor).friction = friction;
    const entt::entity crate = makeNamed(registry, "Crate", glm::vec3(-3.0f, 1.0f, 0.0f));
    registry.emplace<BoxColliderComponent>(crate).size = glm::vec3(1.0f);
    auto& body = registry.emplace<RigidBodyComponent>(crate);
    body.velocity = glm::vec3(4.0f, 0.0f, 0.0f);
    if (surfaces) {
        setSurface(registry, floor, 2);
        setSurface(registry, crate, 8);
    }
    std::vector<uint64_t> out;
    for (int tick = 0; tick < 120; ++tick) {
        PhysicsSystem::Update(registry, kDt);
        out.push_back(StateHash::Compute(registry));
    }
    return out;
}

static void testASurfaceChangesNoStep() {
    const std::vector<uint64_t> bare = slide(false, 0.4f);
    CHECK_MSG(slide(true, 0.4f) == bare, "surfaces on both, a rigid body's included, leave every tick's hash what it was");
    CHECK_MSG(slide(false, 0.9f) != bare, "the control: the hash does see the floor's friction");
}

// ---- contacts, events, projectiles and the checkpoint -------------------------------------------------------------------------------

// A floor (2) and a crate (7) over it, a box that touches nothing, and the tracker the tick feeds. `drop` is how high the crate starts above the floor.
struct Drop {
    entt::registry registry;
    entt::entity floor{entt::null}, crate{entt::null};
    ContactTracker tracker;
    std::vector<PhysicsSystem::Contact> contacts, approaching;

    explicit Drop(SurfaceId onFloor, SurfaceId onCrate, float drop = 0.05f, float speed = 0.0f) {
        EntityIds::Attach(registry);
        floor = makeNamed(registry, "Floor", glm::vec3(0.0f, -0.5f, 0.0f));
        registry.emplace<BoxColliderComponent>(floor).size = glm::vec3(8.0f, 1.0f, 8.0f);
        crate = makeNamed(registry, "Crate", glm::vec3(0.0f, 0.5f + drop, 0.0f));
        registry.emplace<BoxColliderComponent>(crate).size = glm::vec3(1.0f);
        registry.emplace<RigidBodyComponent>(crate).velocity = glm::vec3(0.0f, -speed, 0.0f);
        if (onFloor != 0) setSurface(registry, floor, onFloor);
        if (onCrate != 0) setSurface(registry, crate, onCrate);
    }

    void tick() {
        PhysicsSystem::Update(registry, kDt, &contacts, &approaching);
        tracker.Update(contacts, approaching);
    }

    const ContactTracker::Event* event(entt::entity self) const {
        const std::vector<ContactTracker::Event>* events = tracker.For(self);
        return events != nullptr && !events->empty() ? &events->front() : nullptr;
    }
};

// Both halves of every contact in a list name the surface of their own entity.
bool sidesMatch(const std::vector<PhysicsSystem::Contact>& contacts, const entt::registry& registry) {
    for (const PhysicsSystem::Contact& contact : contacts) {
        if (contact.surfaceA != PhysicsSystem::SurfaceOf(registry, contact.a) || contact.surfaceB != PhysicsSystem::SurfaceOf(registry, contact.b)) return false;
    }
    return true;
}

static void testContactsCarryBothSurfaces() {
    // An aggregate and not a std::pair: a pair built from int literals narrows inside <utility>, which MSVC reports.
    struct Surfaces {
        SurfaceId floor;
        SurfaceId crate;
    };
    for (const auto& [floorSurface, crateSurface] : {Surfaces{2, 7}, Surfaces{7, 2}, Surfaces{0, 7}}) {
        Drop w(floorSurface, crateSurface);
        std::size_t seenContacts = 0;
        for (int i = 0; i < 30; ++i) {
            w.tick();
            seenContacts += w.contacts.size();
            CHECK(sidesMatch(w.contacts, w.registry) && sidesMatch(w.approaching, w.registry));
        }
        CHECK_MSG(seenContacts > 0, "the crate landed");
        const ContactTracker::Event* mine = w.event(w.crate);
        const ContactTracker::Event* theirs = w.event(w.floor);
        CHECK(mine != nullptr && theirs != nullptr);
        if (mine == nullptr || theirs == nullptr) continue;
        CHECK_MSG(mine->surface == floorSurface && theirs->surface == crateSurface,
                  "an event carries the OTHER's surface: " + std::to_string(mine->surface) + " " + std::to_string(theirs->surface));
        CHECK(mine->phase == ContactTracker::Phase::Stay);

        // A held tick says Stay and keeps it.
        w.tracker.HoldTick();
        mine = w.event(w.crate);
        CHECK(mine != nullptr && mine->surface == floorSurface && mine->phase == ContactTracker::Phase::Stay);

        // Apart: the Exit has no surface, as it has no point.
        w.registry.get<TransformComponent>(w.crate).position.y = 6.0f;
        w.registry.get<RigidBodyComponent>(w.crate).velocity = glm::vec3(0.0f);
        w.tick();
        mine = w.event(w.crate);
        CHECK(mine != nullptr && mine->phase == ContactTracker::Phase::Exit && mine->surface == kDefaultSurface);
    }
}

// A crate shot down at the floor is on the speculative list a tick before it touches, and the list names what it is coming at.
static void testTheApproachingListCarriesThemToo() {
    Drop w(2, 7, 0.5f, 40.0f);
    bool sawApproach = false;
    for (int i = 0; i < 4 && !sawApproach; ++i) {
        w.tick();
        sawApproach = !w.approaching.empty();
        if (sawApproach) {
            CHECK(sidesMatch(w.approaching, w.registry));
            const PhysicsSystem::Contact& near = w.approaching.front();
            CHECK_MSG((near.surfaceA == 2 && near.surfaceB == 7) || (near.surfaceA == 7 && near.surfaceB == 2), "both are named");
        }
    }
    CHECK_MSG(sawApproach, "nothing was on the approaching list");
}

static void testAProjectileHitCarriesTheSurface() {
    for (const SurfaceId wall : {SurfaceId{11}, SurfaceId{13}, SurfaceId{0}}) {
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity plate = makeNamed(registry, "Plate", glm::vec3(2.0f, 0.0f, 0.0f));
        registry.emplace<BoxColliderComponent>(plate).size = glm::vec3(0.1f, 2.0f, 2.0f);
        if (wall != 0) setSurface(registry, plate, wall);
        const entt::entity shot = makeNamed(registry, "Shot", glm::vec3(0.0f));
        auto& projectile = registry.emplace<ProjectileComponent>(shot);
        projectile.velocity = glm::vec3(400.0f, 0.0f, 0.0f);
        projectile.gravityScale = 0.0f;
        ProjectileSystem::Update(registry, kDt);
        const std::vector<ProjectileHit>& hits = ProjectileSystem::Hits(registry);
        CHECK(hits.size() == 1);
        if (!hits.empty()) CHECK_MSG(hits.front().surface == wall, std::to_string(hits.front().surface) + " for " + std::to_string(wall));
    }
}

// What a checkpoint writes for a tracker that has these events, and what a read of it says.
struct Saved {
    std::vector<std::size_t> lengths;   // of each event's list in the block
    std::vector<int> surfaces;          // of each event read back
    bool read{false};
};

Saved saveAndRead(SurfaceId onFloor, SurfaceId onCrate) {
    Drop w(onFloor, onCrate);
    for (int i = 0; i < 30; ++i) w.tick();
    RuntimeState::DriverHooks hooks;
    hooks.capture = [&w]() {
        RuntimeState::DriverState state;
        state.contacts = w.tracker.Save();
        return state;
    };
    hooks.restoring = []() { return false; };
    w.registry.ctx().emplace<RuntimeState::DriverHooks>(std::move(hooks));
    Saved out;
    std::string why;
    const std::string text = RuntimeState::Capture(w.registry, why);
    CHECK_MSG(!text.empty() && why.empty(), why);
    Json::Value block;
    Json::Value snapshot;
    std::string error;
    if (text.empty() || !Json::Parse(text, block, error) || !Json::Parse(SceneSerializer::SerializeSnapshot(w.registry), snapshot, error)) return out;
    for (const Json::Value& record : block["Driver"]["Contacts"].AsArray()) {
        for (const Json::Value& event : record.AsArray()[1].AsArray()) out.lengths.push_back(event.AsArray().size());
    }
    const auto parsed = RuntimeState::Parse(block, snapshot, why);
    CHECK_MSG(parsed != nullptr, why);
    if (parsed == nullptr) return out;
    for (const ContactTracker::SavedState::Entry& entry : RuntimeState::Driver(*parsed).contacts.events) {
        for (const ContactTracker::Event& event : entry.events) out.surfaces.push_back(event.surface);
    }
    out.read = true;
    return out;
}

static void testTheCheckpointBringsEventSurfacesBack() {
    // A world with no surface writes the eleven items an event always had.
    const Saved plain = saveAndRead(0, 0);
    CHECK(plain.read && plain.lengths.size() == 2 && plain.surfaces.size() == 2);
    for (const std::size_t length : plain.lengths) CHECK_MSG(length == 11, std::to_string(length));
    for (const int surface : plain.surfaces) CHECK(surface == 0);

    // With surfaces, each event's twelfth item is the other's, and it comes back.
    const Saved named = saveAndRead(2, 7);
    CHECK(named.read && named.lengths.size() == 2 && named.surfaces.size() == 2);
    for (const std::size_t length : named.lengths) CHECK_MSG(length == 12, std::to_string(length));
    std::vector<int> surfaces = named.surfaces;
    std::sort(surfaces.begin(), surfaces.end());
    CHECK_MSG(surfaces == (std::vector<int>{2, 7}), "both came back");

    // One side only: one list of each length.
    const Saved half = saveAndRead(2, 0);
    std::vector<std::size_t> lengths = half.lengths;
    std::sort(lengths.begin(), lengths.end());
    CHECK_MSG(lengths == (std::vector<std::size_t>{11, 12}), "the floor's event says nothing, the crate's says the floor's");
}

// ---- the table ----------------------------------------------------------------------------------------------------------------------

const char* const kTableText = R"json({
  "Version": 1,
  "Surfaces": [
    { "Id": 3, "Name": "wood", "FootstepCue": "assets/cues/step_wood.cue", "Penetration": 0.5 },
    { "Id": 1, "Name": "metal", "ImpactEffect": "assets/prefabs/sparks.prefab", "Decal": "assets/materials/scratch.material",
      "FootstepCue": "assets/cues/step_metal.cue", "ImpactCue": "assets/cues/hit_metal.cue", "Penetration": 0.25, "Colour": "grey" }
  ]
})json";

static void testTheParserReadsATable() {
    SurfaceTable table;
    std::string error;
    CHECK_MSG(SurfaceTable::Parse(kTableText, table, error), error);
    CHECK(table.Entries().size() == 2);
    if (table.Entries().size() != 2) return;
    CHECK_MSG(table.Entries()[0].id == 1 && table.Entries()[1].id == 3, "sorted by id");
    const SurfaceEntry* metal = table.Find(1);
    CHECK(metal != nullptr);
    if (metal != nullptr) {
        CHECK(metal->name == "metal" && metal->impactEffect == "assets/prefabs/sparks.prefab" && metal->decal == "assets/materials/scratch.material");
        CHECK(metal->footstepCue == "assets/cues/step_metal.cue" && metal->impactCue == "assets/cues/hit_metal.cue" && metal->penetration == 0.25f);
    }
    const SurfaceEntry* wood = table.Named("wood");
    CHECK(wood != nullptr && wood->id == 3 && wood->penetration == 0.5f && wood->impactEffect.empty() && wood->decal.empty() && wood->impactCue.empty());
    CHECK(table.Find(2) == nullptr && table.Named("stone") == nullptr);

    // An empty table, and the forms that are optional.
    SurfaceTable bare;
    CHECK(SurfaceTable::Parse(R"({ "Surfaces": [] })", bare, error) && bare.Entries().empty());
    CHECK(SurfaceTable::Parse(R"({ "Surfaces": [ { "Id": 0, "Name": "ground", "Penetration": -2 } ] })", bare, error));
    CHECK(bare.Find(0) != nullptr && bare.Find(0)->penetration == 0.0f);
}

static void testTheParserRefusesAWholeFile() {
    SurfaceTable before;
    std::string error;
    CHECK(SurfaceTable::Parse(kTableText, before, error));
    const char* const bad[] = {
        "not json",
        "[]",
        R"({ "Version": 2, "Surfaces": [] })",
        R"({ "Version": "1", "Surfaces": [] })",
        R"({ "Version": 1 })",
        R"({ "Surfaces": {} })",
        R"({ "Surfaces": [ 3 ] })",
        R"({ "Surfaces": [ { "Name": "a" } ] })",
        R"({ "Surfaces": [ { "Id": -1, "Name": "a" } ] })",
        R"({ "Surfaces": [ { "Id": 65536, "Name": "a" } ] })",
        R"({ "Surfaces": [ { "Id": 1.5, "Name": "a" } ] })",
        R"({ "Surfaces": [ { "Id": "1", "Name": "a" } ] })",
        R"({ "Surfaces": [ { "Id": 1 } ] })",
        R"({ "Surfaces": [ { "Id": 1, "Name": "" } ] })",
        R"({ "Surfaces": [ { "Id": 1, "Name": 4 } ] })",
        R"({ "Surfaces": [ { "Id": 1, "Name": "a" }, { "Id": 1, "Name": "b" } ] })",
        R"({ "Surfaces": [ { "Id": 1, "Name": "a" }, { "Id": 2, "Name": "a" } ] })",
        R"({ "Surfaces": [ { "Id": 1, "Name": "a", "Decal": 7 } ] })",
        R"({ "Surfaces": [ { "Id": 1, "Name": "a", "Penetration": "much" } ] })",
    };
    for (const char* text : bad) {
        SurfaceTable out = before;
        std::string why;
        const bool read = SurfaceTable::Parse(text, out, why);
        CHECK_MSG(!read && !why.empty(), std::string("accepted: ") + text);
        CHECK_MSG(out.Entries() == before.Entries(), std::string("the table was changed by: ") + text);
    }
}

static void testTheWriterRoundTrips() {
    SurfaceTable table;
    std::string error;
    CHECK(SurfaceTable::Parse(kTableText, table, error));
    SurfaceEntry odd;
    odd.id = 65535;
    odd.name = "tile \"A\"\n\xc3\xa9";
    odd.penetration = 1.0f / 3.0f;
    CHECK(table.Set(odd));
    const std::string written = table.ToJson();
    SurfaceTable again;
    CHECK_MSG(SurfaceTable::Parse(written, again, error), error + "\n" + written);
    CHECK(again.Entries() == table.Entries());
    CHECK(again.ToJson() == written);
    SurfaceTable none;
    CHECK(SurfaceTable::Parse(SurfaceTable{}.ToJson(), none, error) && none.Entries().empty());
}

// HP4: a surface's decal may say its own size and life. Optional, strict, and written only when set, so a table without them is the bytes it was.
static void testTheTableReadsTheDecalNumbers() {
    SurfaceTable table;
    std::string error;
    CHECK_MSG(SurfaceTable::Parse(R"({ "Surfaces": [ { "Id": 1, "Name": "metal", "Decal": "d.material", "DecalSize": 0.3, "DecalTicks": 600 },
                                                     { "Id": 2, "Name": "dirt", "DecalSize": -1, "Decal": "e.material" }, { "Id": 3, "Name": "wood" } ] })", table, error), error);
    CHECK(table.Entries().size() == 3);
    if (table.Entries().size() != 3) return;
    CHECK(table.Get(1).decalSize == 0.3f && table.Get(1).decalTicks == 600u);
    CHECK_MSG(table.Get(2).decalSize == 0.0f && table.Get(2).decalTicks == 0u, "a negative size is 0, as a penetration is");
    CHECK(table.Get(3).decalSize == 0.0f && table.Get(3).decalTicks == 0u);
    const std::string written = table.ToJson();
    CHECK_MSG(written.find("\"DecalSize\"") != std::string::npos && written.find("\"DecalTicks\": 600") != std::string::npos, written);
    CHECK_MSG(written.find("\"DecalSize\"") == written.rfind("\"DecalSize\""), "one entry has a size, so one is written: " + written);
    SurfaceTable again;
    CHECK(SurfaceTable::Parse(written, again, error) && again.Entries() == table.Entries() && again.ToJson() == written);

    for (const char* bad : {R"({ "Surfaces": [ { "Id": 1, "Name": "a", "DecalSize": "big" } ] })", R"({ "Surfaces": [ { "Id": 1, "Name": "a", "DecalTicks": 1.5 } ] })",
                            R"({ "Surfaces": [ { "Id": 1, "Name": "a", "DecalTicks": -1 } ] })", R"({ "Surfaces": [ { "Id": 1, "Name": "a", "DecalTicks": "x" } ] })",
                            R"({ "Surfaces": [ { "Id": 1, "Name": "a", "DecalTicks": 4294967296 } ] })"}) {
        SurfaceTable out = table;
        std::string why;
        CHECK_MSG(!SurfaceTable::Parse(bad, out, why) && !why.empty() && out.Entries() == table.Entries(), std::string("accepted: ") + bad);
    }
}

static void testGetNeverFailsAndEditing() {
    SurfaceTable table;
    CHECK(table.Get(0).name == "default" && table.Get(9).name == "default" && table.Get(9).id == 0 && table.Get(9).penetration == 0.0f);

    const SurfaceEntry* first = table.Add("stone");
    CHECK(first != nullptr && first->id == 1);
    const SurfaceEntry* second = table.Add("sand");
    CHECK(second != nullptr && second->id == 2);
    CHECK_MSG(table.Add("stone") == nullptr && table.Add("") == nullptr && table.Entries().size() == 2, "no name twice and none empty");
    CHECK(table.Remove(1) && !table.Remove(1) && table.Entries().size() == 1);
    const SurfaceEntry* third = table.Add("glass");
    CHECK_MSG(third != nullptr && third->id == 1, "the lowest free id");

    const auto named = [&table](SurfaceId id) { return table.Find(id) != nullptr ? table.Find(id)->name : std::string(); };
    SurfaceEntry changed;
    if (table.Find(2) != nullptr) changed = *table.Find(2);
    changed.name = "glass";
    CHECK_MSG(!table.Set(changed) && named(2) == "sand", "a rename onto a name in use is refused");
    changed.name = "gravel";
    CHECK(table.Set(changed) && named(2) == "gravel");
    CHECK_MSG(table.Find(1) != nullptr && table.Set(*table.Find(1)), "setting an entry to itself is not a duplicate");

    // Entry 0 replaces the built-in default.
    SurfaceEntry zero;
    zero.name = "ground";
    CHECK(table.Set(zero));
    CHECK(table.Get(0).name == "ground" && table.Get(9).name == "ground" && table.Get(2).name == "gravel");
}

namespace fs = std::filesystem;

// The default table lies where a packaged game is given its files: in one of the trees the export copies unless a preset says otherwise.
static void testTheDefaultTableIsPackaged() {
    const auto copied = [](const std::string& path) {
        for (const char* tree : kDefaultExportTrees) {
            if (path.rfind(std::string("assets/") + tree + "/", 0) == 0) return true;
        }
        return false;
    };
    CHECK_MSG(copied(SurfaceLibrary::kDefaultPath), SurfaceLibrary::kDefaultPath);
    CHECK_MSG(!copied("assets/surfaces/default.surfaces"), "the control: a folder of its own is not one of them");
}

struct InFolder {
    fs::path before = fs::current_path();
    fs::path folder;
    InFolder() : folder(fs::temp_directory_path() / "ss_hp14_surfaces") {
        std::error_code ec;
        fs::remove_all(folder, ec);
        fs::create_directories(folder);
        fs::current_path(folder);
    }
    ~InFolder() {
        fs::current_path(before);
        std::error_code ec;
        fs::remove_all(folder, ec);
    }
};

void writeFile(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path().empty() ? fs::path(".") : path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

static void testTheLibraryReadsReloadsAndSaves() {
    InFolder here;
    entt::registry registry;
    SurfaceLibrary& library = SurfaceLibrary::For(registry);
    CHECK(&SurfaceLibrary::For(registry) == &library);
    CHECK(library.Path() == SurfaceLibrary::kDefaultPath);
    CHECK_MSG(library.Table().Entries().empty() && library.Error().empty(), "no default file is no error: " + library.Error());
    CHECK(SurfaceLibrary::Lookup(registry, 4).name == "default");

    // The default file is read on the next Reload, and again when it changes.
    writeFile(SurfaceLibrary::kDefaultPath, kTableText);
    CHECK_MSG(library.Table().Entries().empty(), "not read twice by itself");
    library.Reload();
    CHECK(library.Table().Entries().size() == 2 && library.Error().empty());
    CHECK(SurfaceLibrary::Lookup(registry, 3).name == "wood");

    // A path the game set: a missing file and a bad one are both said, the table stays empty; a good one is read.
    library.SetPath("game/other.surfaces");
    CHECK(library.Table().Entries().empty() && !library.Error().empty());
    writeFile("game/other.surfaces", "{ \"Surfaces\": [ { \"Id\": 1 } ] }");
    library.Reload();
    CHECK(library.Table().Entries().empty() && library.Error().find("Name") != std::string::npos);
    writeFile("game/other.surfaces", R"({ "Surfaces": [ { "Id": 8, "Name": "mud" } ] })");
    CHECK_MSG(library.Table().Entries().empty(), "remembered");
    library.Reload();
    CHECK(library.Table().Find(8) != nullptr && library.Error().empty());

    // Save writes the table in memory, making the folder, and it reads back.
    library.SetPath("new/folder/written.surfaces");
    library.Table();   // nothing there yet
    CHECK(library.Table().Add("brick") != nullptr);
    std::string error;
    CHECK_MSG(library.Save(error), error);
    library.Reload();
    CHECK(library.Table().Named("brick") != nullptr && library.Error().empty());

    // A path that cannot be a file.
    library.SetPath("new");
    CHECK_MSG(!library.Save(error) && !error.empty(), "a folder is not written over");
}

std::string readFile(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

// SAVE NEVER WRITES OVER A FILE THE TABLE WAS NOT READ FROM: a typo in an authored table leaves the table empty, and saving that empty table (or what was added to it) over the file
// would cost the whole file. The same for any other file named in the File box, and for one that is put there after it was found missing.
static void testSaveLeavesAFileItDidNotReadAlone() {
    InFolder here;
    const std::string typo = R"({ "Version": 1, "Surfaces": [ { "Id": 1, "Name": "metal" }, ] })";   // one comma too many
    writeFile(SurfaceLibrary::kDefaultPath, typo);
    entt::registry registry;
    SurfaceLibrary& library = SurfaceLibrary::For(registry);
    CHECK_MSG(library.Table().Entries().empty() && !library.Error().empty(), "the control: the file is refused");
    CHECK(library.Table().Add("brick") != nullptr);
    std::string error;
    CHECK_MSG(!library.Save(error) && !error.empty(), "a refused file is not saved over");
    CHECK_MSG(readFile(SurfaceLibrary::kDefaultPath) == typo, readFile(SurfaceLibrary::kDefaultPath));

    // Another file of the project, typed or dropped into the File box.
    const std::string scene = R"({ "Entities": [] })";
    writeFile("important.scene", scene);
    library.SetPath("important.scene");
    CHECK_MSG(!library.Save(error), "a scene is not a table");
    CHECK_MSG(readFile("important.scene") == scene, readFile("important.scene"));

    // A file fixed on disk after it was refused: the table in memory did not come from it until Reload.
    library.SetPath("game/fixed.surfaces");
    writeFile("game/fixed.surfaces", typo);
    library.Reload();
    CHECK(library.Table().Entries().empty());
    writeFile("game/fixed.surfaces", kTableText);
    CHECK_MSG(!library.Save(error), "not until it is read");
    CHECK(readFile("game/fixed.surfaces") == kTableText);
    library.Reload();
    CHECK_MSG(library.Table().Entries().size() == 2 && library.Save(error), error);
    CHECK_MSG(library.Table().Find(3) != nullptr, "and what was saved is what was read");

    // A file put where one was found missing, before the first Save.
    library.SetPath("late/table.surfaces");
    CHECK(library.Table().Add("brick") != nullptr);
    writeFile("late/table.surfaces", kTableText);
    CHECK_MSG(!library.Save(error), "it appeared since");
    CHECK(readFile("late/table.surfaces") == kTableText);

    // THE CONTROL: a file that is not there is made, and saving again writes over what this table made.
    library.SetPath("fresh/table.surfaces");
    CHECK(library.Table().Add("brick") != nullptr);
    CHECK_MSG(library.Save(error), error);
    CHECK(library.Table().Add("glass") != nullptr);
    CHECK_MSG(library.Save(error), error);
    CHECK(readFile("fresh/table.surfaces").find("glass") != std::string::npos);
}

// ---- the editor ---------------------------------------------------------------------------------------------------------------------

// ImGui frames with a pointer fed by hand (no window, no device; the sweep test_projectiles makes), drawing what `draw` draws.
struct Frames {
    explicit Frames(std::function<void()> drawing) : draw(std::move(drawing)) {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 1400.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
    }
    ~Frames() { ImGui::DestroyContext(); }
    void frame() {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(500.0f, 1300.0f));
        draw();
        if (payloadType != nullptr && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceExtern)) {
            ImGui::SetDragDropPayload(payloadType, payload.c_str(), payload.size() + 1);
            ImGui::EndDragDropSource();
        }
        hovered = ImGui::GetCurrentContext()->HoveredId;
        ImGui::Render();
    }
    // Points at the item with this id, sweeping the box; false when no row of it is the item.
    bool pointAt(ImGuiID id, const ImVec2& from, const ImVec2& to) {
        for (float y = from.y; y < to.y; y += 4.0f) {
            for (float x = from.x + 6.0f; x < to.x; x += 24.0f) {
                ImGui::GetIO().AddMousePosEvent(x, y);
                frame();
                if (hovered == id) return true;
            }
        }
        return false;
    }
    bool pointAtIn(const char* windowName, ImGuiID id) {
        const ImGuiWindow* window = ImGui::FindWindowByName(windowName);
        return window != nullptr && pointAt(id, window->Pos, ImVec2(window->Pos.x + window->Size.x, window->Pos.y + window->Size.y));
    }
    void click() {
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frame();
        frame();
    }
    // Drags `path` as a payload of `type` (what the content browser carries for the file) from away off to the point the pointer is on now, and lets go.
    void dropHere(const char* type, const std::string& path) {
        const ImVec2 at = ImGui::GetIO().MousePos;
        ImGui::GetIO().AddMousePosEvent(1100.0f, 1100.0f);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        payloadType = type;
        payload = path;
        frame();
        frame();
        ImGui::GetIO().AddMousePosEvent(at.x, at.y);
        frame();
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frame();
        frame();
        payloadType = nullptr;
        frame();
    }
    std::function<void()> draw;
    ImGuiID hovered{0};
    const char* payloadType{nullptr};
    std::string payload;
};

ImGuiID windowId(const char* windowName) {
    const ImGuiWindow* window = ImGui::FindWindowByName(windowName);
    return window != nullptr ? window->ID : 0;
}

static void testTheInspectorOffersTheTableSurfaces() {
    InFolder here;
    writeFile(SurfaceLibrary::kDefaultPath, kTableText);
    for (const bool has : {true, false}) {
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity floor = makeNamed(registry, "Floor", glm::vec3(0.0f));
        registry.emplace<BoxColliderComponent>(floor);
        if (has) registry.emplace<PhysicsMaterialComponent>(floor);
        InspectorPanel panel;
        Frames frames([&]() { panel.OnImGuiRender(registry, floor); });
        for (int i = 0; i < 3; ++i) frames.frame();
        const int key = static_cast<int>(entt::to_integral(floor));
        const ImGuiID combo = ImHashStr("Surface##surface", 0, ImHashData(&key, sizeof(key), windowId("Inspector")));
        const bool found = frames.pointAtIn("Inspector", combo);
        CHECK_MSG(found == has, has ? "the combo draws with the component" : "no combo without it");
        if (!has || !found) continue;

        frames.click();
        const ImGuiContext& g = *ImGui::GetCurrentContext();
        CHECK(g.OpenPopupStack.Size > 0);
        if (g.OpenPopupStack.Size == 0) continue;
        ImGuiWindow* popup = g.OpenPopupStack.back().Window;
        CHECK(popup != nullptr);
        if (popup == nullptr) continue;
        const ImGuiID wood = popup->GetID("wood (3)");
        const bool there = frames.pointAt(wood, popup->Pos, ImVec2(popup->Pos.x + popup->Size.x, popup->Pos.y + popup->Size.y));
        CHECK_MSG(there, "the table's entries are in the list");
        if (!there) continue;
        frames.click();
        CHECK_MSG(registry.get<PhysicsMaterialComponent>(floor).surface == 3, "choosing one sets the number");
    }
}

static void testTheTableCanBeAddedToSavedAndTrimmedFromTheEditor() {
    InFolder here;
    entt::registry registry;
    Frames frames([&]() {
        ImGui::Begin("Surfaces");
        SurfaceInspector::DrawTable(registry);
        ImGui::End();
    });
    for (int i = 0; i < 3; ++i) frames.frame();
    const ImGuiID tree = ImHashStr("Surface table##surfaces", 0, windowId("Surfaces"));
    CHECK_MSG(frames.pointAtIn("Surfaces", tree), "the tree");
    frames.click();
    CHECK(frames.pointAtIn("Surfaces", ImHashStr("Add##surfaces", 0, tree)));
    frames.click();
    SurfaceTable& table = SurfaceLibrary::For(registry).Table();
    CHECK_MSG(table.Entries().size() == 1 && table.Entries()[0].id == 1, "Add makes one entry");
    CHECK_MSG(!std::filesystem::exists(SurfaceLibrary::kDefaultPath), "and writes nothing until Save");

    CHECK(frames.pointAtIn("Surfaces", ImHashStr("Save##surfaces", 0, tree)));
    frames.click();
    std::ifstream saved(SurfaceLibrary::kDefaultPath, std::ios::binary);
    CHECK_MSG(static_cast<bool>(saved), "Save writes the file");
    const std::string text((std::istreambuf_iterator<char>(saved)), std::istreambuf_iterator<char>());
    SurfaceTable read;
    std::string error;
    CHECK_MSG(SurfaceTable::Parse(text, read, error) && read.Entries() == table.Entries(), error + text);

    const int entryKey = 1;
    const ImGuiID entry = ImHashStr("entry", 0, ImHashData(&entryKey, sizeof(entryKey), tree));
    CHECK_MSG(frames.pointAtIn("Surfaces", entry), "the entry");
    frames.click();
    CHECK(frames.pointAtIn("Surfaces", ImHashStr("Remove##surface", 0, entry)));
    frames.click();
    CHECK_MSG(table.Entries().empty(), "Remove takes it out");
}

// The same from the inspector: with a refused file the Add and Save buttons do nothing, and Reload of a mended file turns them on.
static void testTheEditorDoesNotSaveOverARefusedTable() {
    InFolder here;
    const std::string typo = R"({ "Version": 1, "Surfaces": [ { "Id": 1, "Name": "metal" }, ] })";
    writeFile(SurfaceLibrary::kDefaultPath, typo);
    entt::registry registry;
    Frames frames([&]() {
        ImGui::Begin("Surfaces");
        SurfaceInspector::DrawTable(registry);
        ImGui::End();
    });
    for (int i = 0; i < 3; ++i) frames.frame();
    const ImGuiID tree = ImHashStr("Surface table##surfaces", 0, windowId("Surfaces"));
    CHECK(frames.pointAtIn("Surfaces", tree));
    frames.click();
    SurfaceLibrary& library = SurfaceLibrary::For(registry);
    for (const char* button : {"Add##surfaces", "Save##surfaces"}) {
        CHECK_MSG(frames.pointAtIn("Surfaces", ImHashStr(button, 0, tree)), button);
        frames.click();
    }
    CHECK_MSG(library.Table().Entries().empty(), "Add is off");
    CHECK_MSG(readFile(SurfaceLibrary::kDefaultPath) == typo, readFile(SurfaceLibrary::kDefaultPath));

    writeFile(SurfaceLibrary::kDefaultPath, kTableText);
    CHECK(frames.pointAtIn("Surfaces", ImHashStr("Reload##surfaces", 0, tree)));
    frames.click();
    CHECK_MSG(library.Table().Entries().size() == 2 && library.Error().empty(), library.Error());
    CHECK(frames.pointAtIn("Surfaces", ImHashStr("Add##surfaces", 0, tree)));
    frames.click();
    CHECK_MSG(library.Table().Entries().size() == 3, "Add is on again");
    CHECK(frames.pointAtIn("Surfaces", ImHashStr("Save##surfaces", 0, tree)));
    frames.click();
    CHECK_MSG(readFile(SurfaceLibrary::kDefaultPath).find("surface 1") != std::string::npos, "and Save writes");
}

static void testTheContentBrowserCarriesTheTableFiles() {
    const auto carries = [](const char* file, const char* type) {
        const char* got = DragPayloadFor(file);
        return got != nullptr && std::string(got) == type;
    };
    CHECK(carries("assets/cues/step.cue", "SUPERSONIC_CUE") && carries("A.CUE", "SUPERSONIC_CUE"));
    CHECK(carries("assets/materials/default.surfaces", "SUPERSONIC_SURFACES"));
    CHECK(carries("sparks.prefab", "SUPERSONIC_PREFAB") && carries("scratch.material", "SUPERSONIC_MATERIAL"));
    CHECK_MSG(DragPayloadFor("notes.txt") == nullptr, "the control: a file nothing accepts");
}

static void testADroppedFileFillsItsBox() {
    InFolder here;
    writeFile(SurfaceLibrary::kDefaultPath, kTableText);
    writeFile("game/other.surfaces", R"({ "Surfaces": [ { "Id": 8, "Name": "mud" } ] })");
    entt::registry registry;
    Frames frames([&]() {
        ImGui::Begin("Surfaces");
        SurfaceInspector::DrawTable(registry);
        ImGui::End();
    });
    for (int i = 0; i < 3; ++i) frames.frame();
    const ImGuiID tree = ImHashStr("Surface table##surfaces", 0, windowId("Surfaces"));
    CHECK(frames.pointAtIn("Surfaces", tree));
    frames.click();
    const int entryKey = 1;
    const ImGuiID entry = ImHashStr("entry", 0, ImHashData(&entryKey, sizeof(entryKey), tree));
    CHECK(frames.pointAtIn("Surfaces", entry));
    frames.click();
    SurfaceLibrary& library = SurfaceLibrary::For(registry);
    const auto metal = [&]() -> const SurfaceEntry& { return library.Table().Get(1); };

    struct Box { const char* label; const char* file; std::string SurfaceEntry::*field; };
    const Box boxes[] = {{"Impact Effect##surface", "drop/sparks.prefab", &SurfaceEntry::impactEffect},
                         {"Decal##surface", "drop/mark.material", &SurfaceEntry::decal},
                         {"Footstep Cue##surface", "drop/step.cue", &SurfaceEntry::footstepCue},
                         {"Impact Cue##surface", "drop/hit.cue", &SurfaceEntry::impactCue}};
    for (const Box& box : boxes) {
        CHECK_MSG(frames.pointAtIn("Surfaces", ImHashStr(box.label, 0, entry)), box.label);
        const std::string before = metal().*box.field;
        frames.dropHere("SUPERSONIC_TEXTURE", "drop/picture.png");
        CHECK_MSG(metal().*box.field == before, std::string("the control: a picture is not a ") + box.label);
        frames.dropHere(DragPayloadFor(box.file), box.file);
        CHECK_MSG(metal().*box.field == box.file, std::string(box.label) + " reads " + metal().*box.field);
    }

    // And the table's own file, dropped on its box: the library reads that one.
    CHECK(frames.pointAtIn("Surfaces", ImHashStr("File##surfaces", 0, tree)));
    frames.dropHere(DragPayloadFor("game/other.surfaces"), "game/other.surfaces");
    CHECK_MSG(library.Path() == "game/other.surfaces", library.Path());
    CHECK(library.Table().Find(8) != nullptr);
}

// HP4: the decal's size and life are dragged in the entry's section.
static void testTheInspectorDragsTheDecalNumbers() {
    InFolder here;
    writeFile(SurfaceLibrary::kDefaultPath, kTableText);
    entt::registry registry;
    Frames frames([&]() {
        ImGui::Begin("Surfaces");
        SurfaceInspector::DrawTable(registry);
        ImGui::End();
    });
    for (int i = 0; i < 3; ++i) frames.frame();
    const ImGuiID tree = ImHashStr("Surface table##surfaces", 0, windowId("Surfaces"));
    CHECK(frames.pointAtIn("Surfaces", tree));
    frames.click();
    const int entryKey = 1;
    const ImGuiID entry = ImHashStr("entry", 0, ImHashData(&entryKey, sizeof(entryKey), tree));
    CHECK(frames.pointAtIn("Surfaces", entry));
    frames.click();
    SurfaceLibrary& library = SurfaceLibrary::For(registry);
    const auto drag = [&](const char* label) {
        const bool there = frames.pointAtIn("Surfaces", ImHashStr(label, 0, entry));
        CHECK_MSG(there, label);
        if (!there) return;
        const ImVec2 at = ImGui::GetIO().MousePos;
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        frames.frame();
        ImGui::GetIO().AddMousePosEvent(at.x + 60.0f, at.y);
        frames.frame();
        frames.frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frames.frame();
        frames.frame();
    };
    CHECK(library.Table().Get(1).decalSize == 0.0f && library.Table().Get(1).decalTicks == 0u);
    drag("Decal Size##surface");
    CHECK_MSG(library.Table().Get(1).decalSize > 0.0f, "dragged up: " + std::to_string(library.Table().Get(1).decalSize));
    drag("Decal Ticks##surface");
    CHECK_MSG(library.Table().Get(1).decalTicks > 0u, "dragged up: " + std::to_string(library.Table().Get(1).decalTicks));
    CHECK_MSG(library.Table().Get(1).penetration == 0.25f && library.Table().Get(1).name == "metal", "and nothing else moved");
}

// ---- what it composes with ----------------------------------------------------------------------------------------------------------

// S1's layers: a ray asked to see only the lower floor's layer reports that floor's surface, and without the mask it is the upper one's.
static void testTheSurfaceFollowsTheLayerFilter() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity upper = makeNamed(registry, "Upper", glm::vec3(0.0f, 0.0f, 0.0f));
    const entt::entity lower = makeNamed(registry, "Lower", glm::vec3(0.0f, -3.0f, 0.0f));
    registry.emplace<BoxColliderComponent>(upper).layer = 2u;
    registry.emplace<BoxColliderComponent>(lower).layer = 4u;
    setSurface(registry, upper, 21);
    setSurface(registry, lower, 22);
    TransformSystem::UpdateWorldTransforms(registry);

    const auto below = [&registry](const QueryFilter& filter) {
        const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 20.0f, filter);
        return hit.hit ? static_cast<int>(hit.surface) : -1;
    };
    QueryFilter filter;
    CHECK_MSG(below(filter) == 21, "the control: unfiltered, the upper floor");
    filter.layerMask = 4u;
    CHECK(below(filter) == 22);
}

// The table's cue paths are the ones S27's cue library takes (and S11 plays): relative to the working directory, as scene paths are.
static void testTheTableNamesCuesTheLibraryReads() {
    InFolder here;
    writeFile("assets/audio/step_metal.cue", R"({ "Version": 1, "Clips": [ "assets/audio/step.wav" ] })");
    writeFile(SurfaceLibrary::kDefaultPath, R"({ "Surfaces": [ { "Id": 3, "Name": "metal", "FootstepCue": "assets/audio/step_metal.cue", "ImpactCue": "assets/audio/none.cue" } ] })");
    entt::registry registry;
    const SurfaceEntry& metal = SurfaceLibrary::Lookup(registry, 3);
    CHECK(metal.name == "metal");
    CHECK(SoundCueLibrary::For(registry).Acquire(metal.footstepCue) != nullptr);
    CHECK_MSG(SoundCueLibrary::For(registry).Acquire(metal.impactCue) == nullptr, "the control: a cue that is not there");
}

// ---- a mesh collider's triangles (HP14) -------------------------------------------------------------------------------------------------

namespace {

// Four squares of floor in a row along X, each two triangles, facing up: -4..-2 under no material, -2..0 "metal", 0..2 "wood", 2..4 "grass". A face with no area stands
// before the metal one (the collider drops it, and the materials must not shift with it).
const char* const kFloorObj =
    "v -4 0 -1\nv -4 0 1\nv -2 0 1\nv -2 0 -1\n"
    "v -2 0 -1\nv -2 0 1\nv 0 0 1\nv 0 0 -1\n"
    "v 0 0 -1\nv 0 0 1\nv 2 0 1\nv 2 0 -1\n"
    "v 2 0 -1\nv 2 0 1\nv 4 0 1\nv 4 0 -1\n"
    "f 1 2 3 4\n"
    "usemtl junk\nf 1 1 2\n"
    "usemtl metal\nf 5 6 7 8\n"
    "usemtl wood\nf 9 10 11 12\n"
    "usemtl grass\nf 13 14 15 16\n";

// Two primitives of one mesh, a square each: -2..0 of material "metal" and 0..2 of material "wood".
const char* const kFloorGltf = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":2,"material":0},{"attributes":{"POSITION":1},"indices":2,"material":1}]}],
"materials":[{"name":"metal"},{"name":"wood"}],
"accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[-2,0,-1],"max":[0,0,1]},
{"bufferView":0,"byteOffset":48,"componentType":5126,"count":4,"type":"VEC3","min":[0,0,-1],"max":[2,0,1]},
{"bufferView":1,"componentType":5123,"count":6,"type":"SCALAR"}],
"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":96},{"buffer":0,"byteOffset":96,"byteLength":12}],
"buffers":[{"byteLength":108,"uri":"data:application/octet-stream;base64,AAAAwAAAAAAAAIC/AAAAwAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIC/AAAAAAAAAAAAAIC/AAAAAAAAAAAAAIA/AAAAQAAAAAAAAIA/AAAAQAAAAAAAAIC/AAABAAIAAAACAAMA"}]})";

std::string fixture(const char* name, const char* text) {
    const fs::path folder = fs::temp_directory_path() / "supersonic_surface_mesh";
    std::error_code ec;
    fs::create_directories(folder, ec);
    const fs::path path = folder / name;
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
    return path.string();
}

// A world of one mesh floor whose entity says surface 2 and whose collider maps the materials.
entt::entity meshFloor(entt::registry& registry, const std::string& path, std::vector<MeshSurface> surfaces) {
    EntityIds::Attach(registry);
    const entt::entity floor = makeNamed(registry, "Floor", glm::vec3(0.0f));
    auto& collider = registry.emplace<MeshColliderComponent>(floor);
    collider.sourcePath = path;
    collider.surfaces = std::move(surfaces);
    setSurface(registry, floor, 2);
    return floor;
}

const std::vector<MeshSurface> kFloorMapping = {{"metal", 3}, {"wood", 5}, {"unused", 9}};

bool notTriangle(void*, const ShapeCastHit& hit) { return hit.surface != 5; }

// What a query reads at x = -3, -1, 1 and 3.
using Four = std::vector<int>;

enum class Ask { Ray, Approximate, RayAll, Cast, CastAll, Overlap };

Four askFloor(entt::registry& registry, Ask ask) {
    Four out;
    for (const float x : {-3.0f, -1.0f, 1.0f, 3.0f}) {
        const glm::vec3 above(x, 1.0f, 0.0f), down(0.0f, -1.0f, 0.0f);
        int surface = -1;
        QueryFilter filter;
        filter.approximateShapes = ask == Ask::Approximate;
        if (ask == Ask::Ray || ask == Ask::Approximate) {
            const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, above, down, 10.0f, filter);
            if (hit.hit) surface = hit.surface;
        } else if (ask == Ask::RayAll) {
            std::vector<PhysicsSystem::RayHit> hits;
            PhysicsSystem::RaycastAll(registry, above, down, 10.0f, filter, hits);
            if (hits.size() == 1) surface = hits.front().surface;
        } else if (ask == Ask::Cast) {
            const ShapeCastHit hit = PhysicsSystem::ShapeCast(registry, PhysicsShape::MakeSphere(above, 0.2f), down * 10.0f, filter);
            if (hit.hit) surface = hit.surface;
        } else if (ask == Ask::CastAll) {
            std::vector<ShapeCastHit> hits;
            PhysicsSystem::ShapeCastAll(registry, PhysicsShape::MakeSphere(above, 0.2f), down * 10.0f, filter, ShapeCastOptions{}, hits);
            if (hits.size() == 1) surface = hits.front().surface;
        } else {
            std::vector<PhysicsSystem::OverlapHit> hits;
            PhysicsSystem::OverlapShapeHits(registry, PhysicsShape::MakeSphere(glm::vec3(x, 0.1f, 0.0f), 0.2f), hits, filter);
            if (hits.size() == 1) surface = hits.front().surface;
        }
        out.push_back(surface);
    }
    return out;
}

std::string read(const Four& four) {
    std::string out;
    for (const int value : four) out += std::to_string(value) + " ";
    return out;
}

} // namespace

static void testAMeshColliderSaysTheSurfaceOfTheTriangleHit() {
    const std::string obj = fixture("floor.obj", kFloorObj);
    entt::registry registry;
    const entt::entity floor = meshFloor(registry, obj, kFloorMapping);
    const Four mapped = {2, 3, 5, 2};
    for (const Ask ask : {Ask::Ray, Ask::Approximate, Ask::RayAll, Ask::Cast, Ask::CastAll, Ask::Overlap}) {
        const Four got = askFloor(registry, ask);
        CHECK_MSG(got == mapped, std::to_string(static_cast<int>(ask)) + ": " + read(got));
    }

    // A cast that starts inside the surface says the triangle it starts in.
    const ShapeCastHit resting = PhysicsSystem::ShapeCast(registry, PhysicsShape::MakeSphere(glm::vec3(1.0f, 0.1f, 0.0f), 0.2f), glm::vec3(0.0f, -1.0f, 0.0f), QueryFilter{});
    CHECK(resting.hit && resting.startsOverlapping && resting.surface == 5);

    // The hook for one part of a mesh is told the surface of the triangle it is asked about, so it can pass one by: the wood is not there to it.
    ShapeCastOptions options;
    options.acceptPart = &notTriangle;
    const ShapeCastHit passed = PhysicsSystem::ShapeCast(registry, PhysicsShape::MakeSphere(glm::vec3(1.0f, 1.0f, 0.0f), 0.2f), glm::vec3(0.0f, -10.0f, 0.0f), QueryFilter{}, options);
    CHECK_MSG(!passed.hit, std::to_string(passed.surface));
    const ShapeCastHit kept = PhysicsSystem::ShapeCast(registry, PhysicsShape::MakeSphere(glm::vec3(-1.0f, 1.0f, 0.0f), 0.2f), glm::vec3(0.0f, -10.0f, 0.0f), QueryFilter{}, options);
    CHECK(kept.hit && kept.surface == 3);

    // CONTROL: the mapping is what was read. Change one entry and only that square changes; none, and every square is the entity's.
    registry.get<MeshColliderComponent>(floor).surfaces[1].surface = 8;
    CHECK(askFloor(registry, Ask::Ray) == Four({2, 3, 8, 2}));
    registry.get<MeshColliderComponent>(floor).surfaces.clear();
    CHECK(askFloor(registry, Ask::Ray) == Four({2, 2, 2, 2}));
    CHECK(askFloor(registry, Ask::Cast) == Four({2, 2, 2, 2}));
    // A name mapped to 0 is the default surface, not the entity's.
    registry.get<MeshColliderComponent>(floor).surfaces = {{"wood", 0}};
    CHECK(askFloor(registry, Ask::Ray) == Four({2, 2, 0, 2}));

    // The same from a glTF's materials, a primitive each.
    entt::registry gltf;
    meshFloor(gltf, fixture("floor.gltf", kFloorGltf), kFloorMapping);
    for (const Ask ask : {Ask::Ray, Ask::Cast, Ask::Overlap}) {
        const Four got = askFloor(gltf, ask);
        CHECK_MSG(got == Four({-1, 3, 5, -1}), std::to_string(static_cast<int>(ask)) + ": " + read(got));
    }

    // The mapping changes no state hash, as a material's surface does not.
    entt::registry plain;
    meshFloor(plain, obj, {});
    registry.get<MeshColliderComponent>(floor).surfaces = kFloorMapping;
    CHECK(StateHash::Compute(registry) == StateHash::Compute(plain));
}

// A primitive names no material, and neither does a file without one: materials() is empty, so the inspector offers nothing to add.
static void testAMeshColliderWithoutMaterialsNamesNone() {
    entt::registry registry;
    for (const char* primitive : {"Cube", "Box", "Sphere", "Plane"}) {
        const TriangleMesh* mesh = MeshColliderCache::For(registry).Get(primitive, "");
        CHECK_MSG(mesh != nullptr && mesh->materials().empty(), primitive);
    }
    const TriangleMesh* bare = MeshColliderCache::For(registry).Get("", fixture("bare.obj", "v 0 0 0\nv 1 0 0\nv 0 0 1\nf 1 2 3\n"));
    CHECK(bare != nullptr && bare->materials().empty());
    // The control: a file that names materials has them.
    const TriangleMesh* named = MeshColliderCache::For(registry).Get("", fixture("floor.obj", kFloorObj));
    CHECK(named != nullptr && !named->materials().empty());
}

static void testTheMeshSurfacesAreWrittenOnlyWhenThereAreSome() {
    entt::registry registry;
    const entt::entity floor = meshFloor(registry, "assets/models/none.obj", {});
    const std::string plain = SceneSerializer::SerializeToString(registry);
    CHECK(plain.find("MeshCollider") != std::string::npos);
    CHECK(plain.find("Surfaces") == std::string::npos);

    registry.get<MeshColliderComponent>(floor).surfaces = {{"metal", 3}, {"a \"quoted\" name", 65535}, {"", 4}};
    entt::registry back;
    CHECK(SceneSerializer::DeserializeFromString(back, SceneSerializer::SerializeToString(registry)).ok);
    const entt::entity again = byName(back, "Floor");
    CHECK(again != entt::null && back.all_of<MeshColliderComponent>(again));
    if (again != entt::null && back.all_of<MeshColliderComponent>(again)) {
        const auto& surfaces = back.get<MeshColliderComponent>(again).surfaces;
        CHECK_EQ(surfaces.size(), size_t{3});
        if (surfaces.size() == 3) {
            CHECK(surfaces[0].name == "metal" && surfaces[0].surface == 3);
            CHECK(surfaces[1].name == "a \"quoted\" name" && surfaces[1].surface == 65535);
            CHECK(surfaces[2].name.empty() && surfaces[2].surface == 4);
        }
    }

    // What is not a [name, number] pair is passed over; a number out of range is held to the type's.
    std::string hostile = SceneSerializer::SerializeToString(registry);
    const std::size_t at = hostile.find("\"Surfaces\": [");
    const std::size_t end = hostile.find("]]", at);
    CHECK(at != std::string::npos && end != std::string::npos);
    if (at == std::string::npos || end == std::string::npos) return;
    hostile.replace(at, end + 2 - at, "\"Surfaces\": [7, [\"x\"], [3, \"x\"], [\"neg\", -4], [\"big\", 1e9]]");
    entt::registry odd;
    CHECK(SceneSerializer::DeserializeFromString(odd, hostile).ok);
    const entt::entity read = byName(odd, "Floor");
    CHECK(read != entt::null && odd.all_of<MeshColliderComponent>(read));
    if (read != entt::null && odd.all_of<MeshColliderComponent>(read)) {
        const auto& surfaces = odd.get<MeshColliderComponent>(read).surfaces;
        CHECK_EQ(surfaces.size(), size_t{2});
        if (surfaces.size() == 2) CHECK(surfaces[0].name == "neg" && surfaces[0].surface == 0 && surfaces[1].name == "big" && surfaces[1].surface == 65535);
    }
}

// ---- a script reads it (14.19) -------------------------------------------------------------------------------------------------------

static void testAScriptReadsWhatThingsAreMadeOf() {
    InFolder here;
    writeFile("game/table.surfaces", R"json({ "Surfaces": [ { "Id": 3, "Name": "metal" }, { "Id": 5, "Name": "wood" } ] })json");
    Row row;
    SurfaceLibrary::For(row.registry).SetPath("game/table.surfaces");
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(row.registry);
    const SupersonicScriptPhysics& physics = blocks.physics;
    const auto token = [&row](entt::entity entity) { return ScriptEngine::TokenOf(row.registry, entity); };

    CHECK_EQ(physics.surfaceOf(physics.opaque, token(row.metal)), 3u);
    CHECK_EQ(physics.surfaceOf(physics.opaque, token(row.wood)), 5u);
    CHECK_EQ(physics.surfaceOf(physics.opaque, token(row.bare)), 0u);
    CHECK_EQ(physics.surfaceOf(physics.opaque, token(row.map)), 4u);
    CHECK_EQ(physics.surfaceOf(physics.opaque, 0), 0u);
    const entt::entity gone = makeNamed(row.registry, "Gone", glm::vec3(50.0f, 0.0f, 0.0f));
    setSurface(row.registry, gone, 9);
    const SupersonicEntity dead = token(gone);
    CHECK_EQ(physics.surfaceOf(physics.opaque, dead), 9u);
    row.registry.destroy(gone);
    CHECK_EQ(physics.surfaceOf(physics.opaque, dead), 0u);

    CHECK_EQ(physics.surfaceId(physics.opaque, "metal"), 3u);
    CHECK_EQ(physics.surfaceId(physics.opaque, "wood"), 5u);
    CHECK_EQ(physics.surfaceId(physics.opaque, "Metal"), 0u);
    CHECK_EQ(physics.surfaceId(physics.opaque, "paper"), 0u);
    CHECK_EQ(physics.surfaceId(physics.opaque, ""), 0u);
    CHECK_EQ(physics.surfaceId(physics.opaque, nullptr), 0u);
    entt::registry empty;
    const ScriptEngine::Blocks none = ScriptEngine::MakeBlocks(empty);
    CHECK_EQ(none.physics.surfaceId(none.physics.opaque, "metal"), 0u);

    // The surface goes with the hit, and the hit is raycastAll's nearest.
    const int expected[6] = {3, 5, 0, 7, 4, 6};
    const float down[3] = {0.0f, -1.0f, 0.0f};
    const float fall[3] = {0.0f, -100.0f, 0.0f};
    for (int i = 0; i < 6; ++i) {
        const float origin[3] = {kColumnX[i], 30.0f, 0.0f};
        SupersonicScriptRayHit hit{};
        SupersonicScriptRayHit plain{};
        unsigned int surface = 99;
        CHECK_EQ(physics.raycastSurface(physics.opaque, origin, down, 100.0f, 0, SUPERSONIC_LAYERS_ALL, 0u, &hit, &surface), 1);
        CHECK_EQ(static_cast<int>(surface), expected[i]);
        CHECK(physics.raycastAll(physics.opaque, origin, down, 100.0f, 0, SUPERSONIC_LAYERS_ALL, 0u, &plain, 1) >= 1);
        CHECK_MSG(std::memcmp(&hit, &plain, sizeof(hit)) == 0, "the hit is raycastAll's first, byte for byte, column " + std::to_string(i));
        CHECK_EQ(physics.raycastSurface(physics.opaque, origin, down, 100.0f, 0, SUPERSONIC_LAYERS_ALL, 0u, nullptr, nullptr), 1);

        SupersonicScriptShape ball{};
        ball.kind = SUPERSONIC_SHAPE_SPHERE;
        ball.centre[0] = kColumnX[i];
        ball.centre[1] = 30.0f;
        ball.radius = 0.2f;
        SupersonicScriptShapeHit swept{};
        unsigned int under = 99;
        CHECK_EQ(physics.shapeCastSurface(physics.opaque, &ball, fall, 0, SUPERSONIC_LAYERS_ALL, 0u, &swept, &under), 1);
        CHECK_EQ(static_cast<int>(under), expected[i]);
        SupersonicScriptShapeHit cast{};
        CHECK_EQ(physics.shapeCast(physics.opaque, &ball, fall, 0, SUPERSONIC_LAYERS_ALL, 0u, &cast), 1);
        CHECK_MSG(std::memcmp(&swept, &cast, sizeof(cast)) == 0, "the cast is shapeCast's, byte for byte, column " + std::to_string(i));
        CHECK_EQ(physics.shapeCastSurface(physics.opaque, &ball, fall, 0, SUPERSONIC_LAYERS_ALL, 0u, &swept, nullptr), 1);
    }

    // The flags go with the hit too: a ray that starts inside a solid, and one into a trigger volume.
    const entt::entity zone = makeNamed(row.registry, "Zone", glm::vec3(30.0f, 0.0f, 0.0f));
    row.registry.emplace<BoxColliderComponent>(zone).size = glm::vec3(1.0f);
    row.registry.get<BoxColliderComponent>(zone).isTrigger = true;
    for (const auto& [x, y, flags, wanted] : {std::tuple{0.0f, 0.0f, 0u, SUPERSONIC_HIT_STARTS_INSIDE},
                                              std::tuple{30.0f, 30.0f, SUPERSONIC_QUERY_TRIGGERS, SUPERSONIC_HIT_TRIGGER}}) {
        const float origin[3] = {x, y, 0.0f};
        SupersonicScriptRayHit hit{};
        CHECK_EQ(physics.raycastSurface(physics.opaque, origin, down, 100.0f, 0, SUPERSONIC_LAYERS_ALL, flags, &hit, nullptr), 1);
        CHECK_EQ(hit.flags, wanted);
    }

    // A miss writes nothing.
    const float away[3] = {100.0f, 30.0f, 0.0f};
    SupersonicScriptRayHit untouched{};
    untouched.distance = 123.0f;
    unsigned int surface = 99;
    CHECK_EQ(physics.raycastSurface(physics.opaque, away, down, 100.0f, 0, SUPERSONIC_LAYERS_ALL, 0u, &untouched, &surface), 0);
    CHECK(untouched.distance == 123.0f && surface == 99u);
    SupersonicScriptShape ball{};
    ball.kind = SUPERSONIC_SHAPE_SPHERE;
    ball.centre[0] = 100.0f;
    ball.centre[1] = 30.0f;
    ball.radius = 0.2f;
    SupersonicScriptShapeHit swept{};
    swept.distance = 123.0f;
    CHECK_EQ(physics.shapeCastSurface(physics.opaque, &ball, fall, 0, SUPERSONIC_LAYERS_ALL, 0u, &swept, &surface), 0);
    CHECK(swept.distance == 123.0f && surface == 99u);
}

// A mesh floor of two surfaces: what a ray and a cast of a script meet is the triangle's surface. A contact says the collider's (the solver's contacts carry no triangle), and a compound part's own, which may
// differ from what the floor's entity is.
static void testAScriptReadsTheSurfaceOfTheTriangleAndTheContact() {
    entt::registry registry;
    const entt::entity floor = meshFloor(registry, fixture("floor.obj", kFloorObj), kFloorMapping);
    const entt::entity crate = makeNamed(registry, "Crate", glm::vec3(1.0f, 0.45f, 0.0f));
    registry.emplace<BoxColliderComponent>(crate).size = glm::vec3(0.8f);
    registry.emplace<RigidBodyComponent>(crate);
    ContactTracker tracker;
    registry.ctx().insert_or_assign<ContactTracker*>(&tracker);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptPhysics& physics = blocks.physics;
    const SupersonicEntity floorToken = ScriptEngine::TokenOf(registry, floor);
    const SupersonicEntity crateToken = ScriptEngine::TokenOf(registry, crate);

    CHECK_EQ(physics.surfaceOf(physics.opaque, floorToken), 2u);
    const float down[3] = {0.0f, -1.0f, 0.0f};
    for (const auto& [x, wanted] : {std::pair<float, unsigned int>{-1.0f, 3u}, {-3.0f, 2u}}) {
        const float origin[3] = {x, 1.0f, 0.0f};
        unsigned int surface = 99;
        CHECK_EQ(physics.raycastSurface(physics.opaque, origin, down, 10.0f, crateToken, SUPERSONIC_LAYERS_ALL, 0u, nullptr, &surface), 1);
        CHECK_EQ(surface, wanted);
        SupersonicScriptShape ball{};
        ball.kind = SUPERSONIC_SHAPE_SPHERE;
        ball.centre[0] = x;
        ball.centre[1] = 1.0f;
        ball.radius = 0.2f;
        const float motion[3] = {0.0f, -10.0f, 0.0f};
        SupersonicScriptShapeHit swept{};
        CHECK_EQ(physics.shapeCastSurface(physics.opaque, &ball, motion, crateToken, SUPERSONIC_LAYERS_ALL, 0u, &swept, &surface), 1);
        CHECK_EQ(surface, wanted);
    }

    std::vector<PhysicsSystem::Contact> contacts, approaching;
    for (int i = 0; i < 30; ++i) {
        PhysicsSystem::Update(registry, kDt, &contacts, &approaching);
        tracker.Update(contacts, approaching);
    }
    CHECK_MSG(blocks.world.contactCount(blocks.world.opaque, crateToken) == 1, "the premise: the crate stands on the floor");
    CHECK_EQ(physics.contactSurface(physics.opaque, crateToken, 0), 2u);   // the collider's, though it stands on the wood
    CHECK_EQ(physics.contactSurface(physics.opaque, floorToken, 0), 0u);   // the crate has none

    entt::registry stacked;
    EntityIds::Attach(stacked);
    const entt::entity slab = makeNamed(stacked, "Slab", glm::vec3(0.0f));
    ColliderPart part;
    part.center = glm::vec3(0.0f, -0.5f, 0.0f);
    part.size = glm::vec3(8.0f, 1.0f, 8.0f);
    part.surface = 5;
    stacked.emplace<CompoundColliderComponent>(slab).parts = {part};
    setSurface(stacked, slab, 2);
    const entt::entity box = makeNamed(stacked, "Box", glm::vec3(0.0f, 0.55f, 0.0f));
    stacked.emplace<BoxColliderComponent>(box).size = glm::vec3(1.0f);
    stacked.emplace<RigidBodyComponent>(box);
    ContactTracker feet;
    stacked.ctx().insert_or_assign<ContactTracker*>(&feet);
    const ScriptEngine::Blocks over = ScriptEngine::MakeBlocks(stacked);
    const SupersonicEntity boxToken = ScriptEngine::TokenOf(stacked, box);
    for (int i = 0; i < 30; ++i) {
        PhysicsSystem::Update(stacked, kDt, &contacts, &approaching);
        feet.Update(contacts, approaching);
    }
    CHECK_MSG(over.world.contactCount(over.world.opaque, boxToken) == 1, "the premise: the box stands on the slab");
    CHECK_EQ(over.physics.surfaceOf(over.physics.opaque, ScriptEngine::TokenOf(stacked, slab)), 2u);
    CHECK_EQ(over.physics.contactSurface(over.physics.opaque, boxToken, 0), 5u);

    // A box across the seam of two floors: two contacts, each with its own surface, in the order contactAt reads them.
    entt::registry seam;
    EntityIds::Attach(seam);
    for (const auto& [name, x, surface] : {std::tuple{"Left", -2.0f, 3}, std::tuple{"Right", 2.0f, 5}}) {
        const entt::entity half = makeNamed(seam, name, glm::vec3(x, -0.5f, 0.0f));
        seam.emplace<BoxColliderComponent>(half).size = glm::vec3(4.0f, 1.0f, 4.0f);
        setSurface(seam, half, static_cast<SurfaceId>(surface));
    }
    const entt::entity across = makeNamed(seam, "Across", glm::vec3(0.0f, 0.55f, 0.0f));
    seam.emplace<BoxColliderComponent>(across).size = glm::vec3(1.0f);
    seam.emplace<RigidBodyComponent>(across);
    ContactTracker under;
    seam.ctx().insert_or_assign<ContactTracker*>(&under);
    const ScriptEngine::Blocks both = ScriptEngine::MakeBlocks(seam);
    const SupersonicEntity acrossToken = ScriptEngine::TokenOf(seam, across);
    for (int i = 0; i < 30; ++i) {
        PhysicsSystem::Update(seam, kDt, &contacts, &approaching);
        under.Update(contacts, approaching);
    }
    CHECK_MSG(both.world.contactCount(both.world.opaque, acrossToken) == 2, "the premise: the box stands on both halves");
    unsigned int seen[2] = {0u, 0u};
    for (int i = 0; i < 2; ++i) {
        SupersonicEntity other = 0;
        CHECK_EQ(both.world.contactAt(both.world.opaque, acrossToken, i, &other, nullptr, nullptr, nullptr), 1);
        seen[i] = both.physics.contactSurface(both.physics.opaque, acrossToken, i);
        CHECK_EQ(seen[i], both.physics.surfaceOf(both.physics.opaque, other));
    }
    CHECK(seen[0] != seen[1]);
    CHECK_EQ(both.physics.contactSurface(both.physics.opaque, acrossToken, 2), 0u);
}

void runTests() {
    const ::test::OwnTempFolder ownTemp("surfaces");
    testAScriptReadsWhatThingsAreMadeOf();
    testAScriptReadsTheSurfaceOfTheTriangleAndTheContact();
    testAMeshColliderSaysTheSurfaceOfTheTriangleHit();
    testTheMeshSurfacesAreWrittenOnlyWhenThereAreSome();
    testAMeshColliderWithoutMaterialsNamesNone();
    testEveryQueryCarriesTheSurface();
    testTheHooksSeeTheSurface();
    testTheSurfaceIsWrittenOnlyWhenItIsNotTheDefault();
    testASurfaceChangesNoStep();
    testContactsCarryBothSurfaces();
    testTheApproachingListCarriesThemToo();
    testAProjectileHitCarriesTheSurface();
    testTheCheckpointBringsEventSurfacesBack();
    testTheParserReadsATable();
    testTheParserRefusesAWholeFile();
    testTheWriterRoundTrips();
    testTheTableReadsTheDecalNumbers();
    testGetNeverFailsAndEditing();
    testTheDefaultTableIsPackaged();
    testTheLibraryReadsReloadsAndSaves();
    testSaveLeavesAFileItDidNotReadAlone();
    testTheEditorDoesNotSaveOverARefusedTable();
    testTheInspectorOffersTheTableSurfaces();
    testTheTableCanBeAddedToSavedAndTrimmedFromTheEditor();
    testTheContentBrowserCarriesTheTableFiles();
    testTheInspectorDragsTheDecalNumbers();
    testADroppedFileFillsItsBox();
    testTheSurfaceFollowsTheLayerFilter();
    testTheTableNamesCuesTheLibraryReads();
}

} // namespace

TEST_MAIN("test_surfaces", 40)
