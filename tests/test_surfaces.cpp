// SURFACE TYPES (HP14, core/SurfaceId.hpp): the id on a collider's PhysicsMaterialComponent, its codec, and that every query carries it. Contacts, projectile hits, the checkpoint, the table
// and the editor are the later parts of this file.

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "core/StateHash.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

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

void runTests() {
    testEveryQueryCarriesTheSurface();
    testTheHooksSeeTheSurface();
    testTheSurfaceIsWrittenOnlyWhenItIsNotTheDefault();
    testASurfaceChangesNoStep();
}

} // namespace

TEST_MAIN("test_surfaces", 40)
