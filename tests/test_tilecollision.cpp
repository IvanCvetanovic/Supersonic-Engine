// Tile collision, one-way platforms and moving platforms (card S35).
//
// A tilemap that cannot be stood on is a picture. What makes this one worth a suite is that nearly every way of getting it wrong looks plausible on
// screen: a crate that rests a hair too high, a ball that stops dead at every seam of a flat floor, a box that tips off the cell it straddles, a body
// that is dropped through a platform it should have landed on. So the evidence is numbers with an expected answer, and, wherever there is one, a CONTROL
// of equivalent plain colliders (a row of tiles against one static box) that the tiles must agree with.
//
// Physics cases run the real solver (PhysicsSystem::Update) over a registry; the unit cases call TileGrid with numbers written down by hand. Vulkan-free.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/CharacterController.hpp"
#include "core/EntityIds.hpp"
#include "core/CollisionHull.hpp"
#include "core/Components.hpp"
#include "core/Log.hpp"
#include "core/MovingPlatformSystem.hpp"
#include "core/OneWay.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/RayGeometry.hpp"
#include "core/SceneSerializer.hpp"
#include "core/StateHash.hpp"
#include "core/TileGrid.hpp"
#include "core/TransformSystem.hpp"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace Supersonic;

// The harness's CHECK_NEAR has the one tolerance; these say theirs.
#define CHECK_CLOSE(a, b, eps) \
    do { \
        const double _closeA = static_cast<double>(a); \
        const double _closeB = static_cast<double>(b); \
        ::test::report(std::fabs(_closeA - _closeB) <= static_cast<double>(eps), #a " ~= " #b, __FILE__, __LINE__, \
                       "got " + std::to_string(_closeA) + ", expected " + std::to_string(_closeB) + " +- " + std::to_string(static_cast<double>(eps))); \
    } while (false)

namespace {

constexpr float kStep = 1.0f / 60.0f;

// The tile world's hash after 600 ticks (testATileWorldHashesTheSameTwiceAndToThePinnedNumber): recorded below.
constexpr uint64_t kTileWorldHash = 0x52b866576c32a77aull;
const float kRoot2 = std::sqrt(2.0f);

// ---- The worlds ----------------------------------------------------------------------------------------------------------------------------------

// A map from rows of characters, the TOP row first (as the cells are stored). The atlas has three tiles and the collider's table says what each is:
//   '.' empty    '#' Solid (index 0)    '=' OneWayTop (index 1)    '/' a slope that rises to the right (index 2)
//   '\' a slope that rises to the left (index 2, FlipH)    'r' a ceiling that descends to the right (index 2, FlipV)    'l' descends to the left (FlipH and FlipV)
struct MapOptions {
    glm::vec3 position{0.0f};
    glm::vec3 rotation{0.0f};
    float scale{1.0f};
    bool useTable{true};      // false: an empty table, so that every painted cell is Solid
    float thickness{2.0f};
    float friction{0.4f};
    float restitution{0.0f};
};

int32_t cellFor(char c) {
    switch (c) {
    case '#': return TilemapComponent::MakeCell(0);
    case '=': return TilemapComponent::MakeCell(1);
    case '/': return TilemapComponent::MakeCell(2);
    case '\\': return TilemapComponent::MakeCell(2, true, false);
    case 'r': return TilemapComponent::MakeCell(2, false, true);
    case 'l': return TilemapComponent::MakeCell(2, true, true);
    default: return TilemapComponent::kEmpty;
    }
}

TilemapComponent mapFrom(const std::vector<std::string>& rows) {
    TilemapComponent map;
    map.atlasColumns = 3;
    map.atlasRows = 1;
    uint32_t width = 0;
    for (const std::string& row : rows) width = std::max<uint32_t>(width, static_cast<uint32_t>(row.size()));
    map.Resize(width, static_cast<uint32_t>(rows.size()));
    for (uint32_t row = 0; row < rows.size(); ++row) {
        for (uint32_t column = 0; column < rows[row].size(); ++column) map.Set(column, row, cellFor(rows[row][column]));
    }
    return map;
}

TilemapColliderComponent colliderFor(bool useTable, float thickness = 2.0f) {
    TilemapColliderComponent collider;
    collider.thickness = thickness;
    if (useTable) {
        collider.shapes = {static_cast<uint8_t>(TileShape::Solid), static_cast<uint8_t>(TileShape::OneWayTop), static_cast<uint8_t>(TileShape::Slope45)};
    }
    return collider;
}

entt::entity makeMap(entt::registry& registry, const std::vector<std::string>& rows, const MapOptions& options = {}) {
    const auto entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = options.position;
    transform.rotation = options.rotation;
    transform.scale = glm::vec3(options.scale);
    registry.emplace<TilemapComponent>(entity, mapFrom(rows));
    registry.emplace<TilemapColliderComponent>(entity, colliderFor(options.useTable, options.thickness));
    auto& material = registry.emplace<PhysicsMaterialComponent>(entity);
    material.friction = options.friction;
    material.restitution = options.restitution;
    return entity;
}

// The same floor as ONE static box: the control that a row of tiles must agree with. `x0`..`x1` along x, its top at y = top, `depth` along z.
entt::entity makeStaticFloor(entt::registry& registry, float x0, float x1, float top, float friction = 0.4f, float restitution = 0.0f, float depth = 2.0f) {
    const auto entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = glm::vec3((x0 + x1) * 0.5f, top - 0.5f, 0.0f);
    transform.scale = glm::vec3(x1 - x0, 1.0f, depth);
    registry.emplace<BoxColliderComponent>(entity);
    auto& material = registry.emplace<PhysicsMaterialComponent>(entity);
    material.friction = friction;
    material.restitution = restitution;
    return entity;
}

entt::entity makeCrate(entt::registry& registry, const glm::vec3& position, const glm::vec3& size = glm::vec3(1.0f), float friction = 0.4f) {
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    auto& body = registry.emplace<RigidBodyComponent>(entity);
    body.restitution = 0.0f;
    body.friction = friction;
    registry.emplace<BoxColliderComponent>(entity).size = size;
    return entity;
}

entt::entity makeBall(entt::registry& registry, const glm::vec3& position, float radius = 0.5f, float friction = 0.4f, float restitution = 0.0f) {
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    auto& body = registry.emplace<RigidBodyComponent>(entity);
    body.restitution = restitution;
    body.friction = friction;
    registry.emplace<SphereColliderComponent>(entity).radius = radius;
    return entity;
}

entt::entity makeCapsule(entt::registry& registry, const glm::vec3& position, float radius, float height, float friction = 0.4f) {
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    auto& body = registry.emplace<RigidBodyComponent>(entity);
    body.restitution = 0.0f;
    body.friction = friction;
    auto& collider = registry.emplace<CapsuleColliderComponent>(entity);
    collider.radius = radius;
    collider.height = height;
    return entity;
}

void step(entt::registry& registry, int ticks, std::vector<PhysicsSystem::Contact>* contacts = nullptr) {
    for (int i = 0; i < ticks; ++i) PhysicsSystem::Update(registry, kStep, contacts);
}

const glm::vec3& at(entt::registry& registry, entt::entity entity) { return registry.get<TransformComponent>(entity).position; }
RigidBodyComponent& body(entt::registry& registry, entt::entity entity) { return registry.get<RigidBodyComponent>(entity); }

// How far a body's own up axis has tipped from the world's, in radians (a small angle: the sine of it).
float tiltOf(entt::registry& registry, entt::entity entity) {
    const glm::mat3 rotation = registry.get<TransformComponent>(entity).getRotationMatrix();
    return std::sqrt(rotation[1].x * rotation[1].x + rotation[1].z * rotation[1].z);
}

// The normal of a contact seen from the tile map: points from the map toward the other body, whichever side of the pair the map is.
glm::vec3 normalFromMap(const PhysicsSystem::Contact& contact, entt::entity map) { return contact.a == map ? contact.normal : -contact.normal; }

// ---- THE SHAPE TABLE -------------------------------------------------------------------------------------------------------------------------------

static void testTheShapeTableDecidesWhatIsSolid() {
    TilemapComponent map;
    map.atlasColumns = 4;
    map.atlasRows = 1;
    map.Resize(6, 1);
    map.Set(0, 0, TilemapComponent::MakeCell(0));
    map.Set(1, 0, TilemapComponent::MakeCell(1));
    map.Set(2, 0, TilemapComponent::MakeCell(2, true, true));
    map.Set(3, 0, TilemapComponent::MakeCell(3));
    // cell 4 is left empty; cell 5 holds an index past any table below
    map.Set(5, 0, TilemapComponent::MakeCell(9));

    // No table: every painted cell is Solid, the flips mean nothing, an empty cell is never solid, and nothing outside the map is.
    TilemapColliderComponent none;
    CHECK(TileGrid::ShapeAt(map, none, 0, 0).shape == TileShape::Solid);
    CHECK(TileGrid::ShapeAt(map, none, 2, 0).shape == TileShape::Solid);
    CHECK(TileGrid::ShapeAt(map, none, 4, 0).shape == TileShape::Empty);
    CHECK(TileGrid::ShapeAt(map, none, 6, 0).shape == TileShape::Empty);
    CHECK(TileGrid::ShapeAt(map, none, 0, 1).shape == TileShape::Empty);

    // A table says what each index is, and the flip bits ride along (they orient a slope and mean nothing to the others).
    TilemapColliderComponent table;
    table.shapes = {static_cast<uint8_t>(TileShape::Empty), static_cast<uint8_t>(TileShape::OneWayTop), static_cast<uint8_t>(TileShape::Slope45)};
    CHECK(TileGrid::ShapeAt(map, table, 0, 0).shape == TileShape::Empty);       // index 0 says Empty: a body passes through it
    CHECK(TileGrid::ShapeAt(map, table, 1, 0).shape == TileShape::OneWayTop);
    const TileGrid::ShapeInfo slope = TileGrid::ShapeAt(map, table, 2, 0);
    CHECK(slope.shape == TileShape::Slope45);
    CHECK(slope.flipH && slope.flipV);
    CHECK(TileGrid::ShapeAt(map, table, 4, 0).shape == TileShape::Empty);      // an empty cell is never solid, whatever the table says

    // A table SHORTER than the atlas: the indices it does not name are Solid, not holes (index 3 and index 9 here).
    CHECK(TileGrid::ShapeAt(map, table, 3, 0).shape == TileShape::Solid);
    CHECK(TileGrid::ShapeAt(map, table, 5, 0).shape == TileShape::Solid);

    // A byte that is not one of the four shapes is Solid: a body that falls through the floor for a number nobody wrote is worse than a wall.
    TilemapColliderComponent odd;
    odd.shapes = {7};
    CHECK(TileGrid::ShapeAt(map, odd, 0, 0).shape == TileShape::Solid);

    // And in the world: an Empty index lets a ball through, a Solid one holds it, and an empty table holds it too.
    {
        entt::registry registry;
        entt::registry other;
        const auto holes = makeMap(registry, {"####"});
        registry.get<TilemapColliderComponent>(holes).shapes = {static_cast<uint8_t>(TileShape::Empty)};
        const auto ball = makeBall(registry, glm::vec3(1.5f, 3.0f, 0.0f), 0.4f);
        step(registry, 120);
        CHECK_MSG(at(registry, ball).y < -5.0f, "a cell whose index the table says is Empty passes a ball through");

        makeMap(other, {"####"});
        const auto held = makeBall(other, glm::vec3(1.5f, 3.0f, 0.0f), 0.4f);
        step(other, 120);
        CHECK_CLOSE(at(other, held).y, 0.4f - 0.0057f, 0.02f);
    }
    {
        // A map with a collider but no table, over a short table: painted cells hold
        entt::registry registry;
        const auto floor = makeMap(registry, {"####"}, {.useTable = false});
        const auto ball = makeBall(registry, glm::vec3(1.5f, 3.0f, 0.0f), 0.4f);
        step(registry, 120);
        CHECK_CLOSE(at(registry, ball).y, 0.4f, 0.02f);
        (void)floor;
    }
}

// ---- WHAT A BODY RESTS ON --------------------------------------------------------------------------------------------------------------------------

static float restOn(int cells, bool tiles, float startX, std::vector<PhysicsSystem::Contact>* last = nullptr, entt::entity* mapOut = nullptr) {
    entt::registry registry;
    entt::entity map = entt::null;
    if (tiles) map = makeMap(registry, {std::string(static_cast<size_t>(cells), '#')});
    else map = makeStaticFloor(registry, 0.0f, static_cast<float>(cells), 0.0f);
    const auto crate = makeCrate(registry, glm::vec3(startX, 2.0f, 0.0f));
    std::vector<PhysicsSystem::Contact> contacts;
    step(registry, 300);
    step(registry, 1, &contacts);
    if (last != nullptr) {
        *last = contacts;
        if (mapOut != nullptr) *mapOut = map;
    }
    return at(registry, crate).y;
}

static void testAFullCellHoldsABoxAtTheHeightAColliderRowWould() {
    for (const int cells : {1, 10}) {
        const float startX = cells == 1 ? 0.5f : 4.3f;
        std::vector<PhysicsSystem::Contact> contacts;
        entt::entity map = entt::null;
        const float tiles = restOn(cells, true, startX, &contacts, &map);
        const float boxes = restOn(cells, false, startX);
        CHECK_MSG(std::fabs(tiles - 0.49432f) < 1.0e-3f, "a crate rests on " + std::to_string(cells) + " tile(s) at the height a flat crate rests at (half a crate less the solver's resting depth, 5.68 mm): " + std::to_string(tiles));
        CHECK_MSG(std::fabs(tiles - boxes) < 3.0e-3f, "and within 3 mm of where it rests on one static box, whose own residual tilt moves it by up to 3 mm: tiles " + std::to_string(tiles) + ", box " + std::to_string(boxes));

        // The contact the map reports, as the crate sees it, is straight up. (a and b are in the solver's order, so the normal is turned to point from the map.)
        bool found = false;
        for (const PhysicsSystem::Contact& contact : contacts) {
            if (contact.a != map && contact.b != map) continue;
            found = true;
            const glm::vec3 normal = normalFromMap(contact, map);
            CHECK_CLOSE(normal.x, 0.0f, 1.0e-4f);
            CHECK_CLOSE(normal.y, 1.0f, 1.0e-4f);
            CHECK_CLOSE(normal.z, 0.0f, 1.0e-4f);
        }
        CHECK_MSG(found, "the map is in the contact list of the crate resting on it");
    }
}

// A crate 1.5 cells wide, resting across two cells and across three, its centre of mass over a cell other than the first.
static void settleStraddling(float left, bool tiles, float& tilt, float& spin, bool& asleep, float& y, int* asleepAt = nullptr, float initialTilt = 0.0f) {
    entt::registry registry;
    if (tiles) makeMap(registry, {"##########"});
    else makeStaticFloor(registry, 0.0f, 10.0f, 0.0f);
    const auto crate = makeCrate(registry, glm::vec3(left + 0.75f, 0.52f, 0.0f), glm::vec3(1.5f, 1.0f, 1.0f));
    registry.get<TransformComponent>(crate).rotation = glm::vec3(0.0f, 0.0f, initialTilt);
    if (asleepAt != nullptr) *asleepAt = -1;
    for (int tick = 0; tick < 600; ++tick) {
        step(registry, 1);
        if (asleepAt != nullptr && *asleepAt < 0 && body(registry, crate).isSleeping) *asleepAt = tick;
    }
    tilt = tiltOf(registry, crate);
    spin = glm::length(body(registry, crate).angularVelocity);
    asleep = body(registry, crate).isSleeping;
    y = at(registry, crate).y;
}

static void testABoxStraddlingTwoOrThreeCellsRestsFlat() {
    // [left, left + 1.5]: the first two put under half of it over the first cell and the crate across two cells (0.7 + 0.8), then three (0.3 + 1.0 + 0.2),
    // and one across the seam of the second and third. The static box is the control: it rests flat, and so must the tiles.
    for (const float left : {0.3f, 0.7f, 1.55f, 4.2f}) {
        float tilt = 1.0f, spin = 1.0f, y = 0.0f, controlTilt = 1.0f, controlSpin = 1.0f, controlY = 0.0f;
        bool asleep = false, controlAsleep = false;
        int asleepAt = -1;
        settleStraddling(left, true, tilt, spin, asleep, y, &asleepAt);
        settleStraddling(left, false, controlTilt, controlSpin, controlAsleep, controlY);
        const std::string where = " (crate from x = " + std::to_string(left) + ")";
        CHECK_MSG(controlTilt < 0.01f && controlSpin < 0.01f && controlAsleep, "the control, one static box, rests flat and asleep: tilt " + std::to_string(controlTilt) + ", spin " + std::to_string(controlSpin) + ", asleep " + std::to_string(controlAsleep) + where);
        // The card's bound was 1e-3 rad. The tiles are measured at 5.9e-5 to 6.2e-5 (the first version of this case said 1.6e-4 to 1.2e-3 and held 2e-3, which was thirty times what the
        // engine does and twice the card's; the review pass tightened it to 2e-4); the CONTROL, one static box, settles within 0.004 to 0.005 of level (the solver's own residual after
        // a drop), so the control is held to 0.01 above. A box held by one end of its footprint tips by degrees. And it is asleep inside a second (the README says so; measured 35 ticks).
        CHECK_MSG(tilt < 2.0e-4f, "the crate straddling tiles rests level: tilt " + std::to_string(tilt) + " rad (the control's: " + std::to_string(controlTilt) + ")" + where);
        CHECK_MSG(spin < 0.01f, "with no spin: " + std::to_string(spin) + where);
        CHECK_MSG(asleep && asleepAt >= 0 && asleepAt < 60, "and falls asleep inside a second: at tick " + std::to_string(asleepAt) + ", tilt " + std::to_string(tilt) + " spin " + std::to_string(spin) + " y " + std::to_string(y) + where);
        CHECK_MSG(std::fabs(y - 0.49432f) < 1.0e-3f, "at the height a flat crate rests at (half a crate less the solver's resting depth, 5.68 mm): " + std::to_string(y) + where);
        CHECK_MSG(std::fabs(y - controlY) < 5.0e-3f, "and within 5 mm of the control, whose own residual tilt (up to 5 mrad over 1.5 m) moves its centre by up to 4 mm: control " + std::to_string(controlY) + where);
    }
}

// A box that lands TILTED over seams (more than kFlatRun, 0.02 rad) is handed the four DEEPEST points of its cells and not the spread, which can all be at its low end; that is the solver
// leveling it, and it is level and asleep within about a second, on tiles as on one box (the review's oracle measured the spread lost for 10,504 of 19,370 hand-made manifolds at 0.05
// rad: the dynamics are what matters, and are held here: 0.03, 0.05 and 0.1 rad over four places that straddle two and three cells).
static void testACrateThatLandsTiltedOverSeamsSettlesLevelAndAsleepAsOnOneBox() {
    for (const float initialTilt : {0.03f, 0.05f, 0.1f}) {
        for (const float left : {0.3f, 0.7f, 1.55f, 4.2f}) {
            float tilt = 1.0f, spin = 1.0f, y = 0.0f, controlTilt = 1.0f, controlSpin = 1.0f, controlY = 0.0f;
            bool asleep = false, controlAsleep = false;
            int asleepAt = -1, controlAsleepAt = -1;
            settleStraddling(left, true, tilt, spin, asleep, y, &asleepAt, initialTilt);
            settleStraddling(left, false, controlTilt, controlSpin, controlAsleep, controlY, &controlAsleepAt, initialTilt);
            const std::string where = " (dropped at " + std::to_string(initialTilt) + " rad from x = " + std::to_string(left) + ")";
            CHECK_MSG(controlAsleep && controlTilt < 0.01f, "the control, one static box, settles level and asleep" + where);
            CHECK_MSG(asleep && asleepAt >= 0 && asleepAt < 90 && tilt < 0.01f && std::fabs(y - 0.49432f) < 0.01f, "and so does the crate over tiles: asleep at tick " + std::to_string(asleepAt) + ", tilt " + std::to_string(tilt) + ", y " + std::to_string(y) + where);
        }
    }
}

// ---- THE SEAM RULE ---------------------------------------------------------------------------------------------------------------------------------

static void testAnInternalFaceReportsNoContactAndAnExposedOneDoes() {
    // A 2 x 2 block (columns 1 and 2, rows 1 and 2) in a 4 x 4 map. A sphere of radius 0.1.
    const TilemapComponent map = mapFrom({"....", ".##.", ".##.", "...."});
    const TilemapColliderComponent collider = colliderFor(false);
    const auto probe = [&](const glm::vec3& centre, bool seam) {
        TileGrid::Options options;
        options.seamRule = seam;
        TileGrid::Manifold manifold;
        TileGrid::CollideCapsule(map, collider, centre, centre, 0.1f, options, manifold);
        manifold.Finish();
        return manifold;
    };

    // On the face the two top cells share (x = 2, between y = -1 and -2), and on the one the two columns share (y = -2): the sphere is inside the block, and the
    // cheapest way out of each CELL is through the shared face, which is not a surface. So it is not the way out: the way out is the nearest EXPOSED face (the
    // block's top, half a cell above the first probe; its left face, half a cell from the second), which is what one box has, and never along the shared face
    // (these two probes had NO contact before the review pass, and a body that was in the block fell through it).
    const TileGrid::Manifold buriedOnTheColumnSeam = probe(glm::vec3(2.0f, -1.5f, 0.0f), true);
    CHECK_EQ(buriedOnTheColumnSeam.count, 1);
    CHECK_CLOSE(buriedOnTheColumnSeam.points[0].normal.y, 1.0f, 1.0e-4f);
    CHECK_CLOSE(buriedOnTheColumnSeam.points[0].penetration, 0.6f, 1.0e-4f);
    const TileGrid::Manifold buriedOnTheRowSeam = probe(glm::vec3(1.5f, -2.0f, 0.0f), true);
    CHECK_EQ(buriedOnTheRowSeam.count, 1);
    CHECK_CLOSE(buriedOnTheRowSeam.points[0].normal.x, -1.0f, 1.0e-4f);
    CHECK_CLOSE(buriedOnTheRowSeam.points[0].penetration, 0.6f, 1.0e-4f);
    // The control: with the rule off the same probe is pushed along the shared face's normal.
    const TileGrid::Manifold ghost = probe(glm::vec3(2.0f, -1.5f, 0.0f), false);
    CHECK_MSG(ghost.count >= 1 && std::fabs(ghost.points[0].normal.x) > 0.99f, "without the seam rule the shared face is a wall");

    // An exposed face reports: just outside the left face (x = 1) of the block and just above its top face (y = -1).
    const TileGrid::Manifold left = probe(glm::vec3(0.95f, -1.5f, 0.0f), true);
    CHECK_EQ(left.count, 1);
    CHECK_CLOSE(left.points[0].normal.x, -1.0f, 1.0e-4f);
    CHECK_CLOSE(left.points[0].penetration, 0.05f, 1.0e-4f);
    const TileGrid::Manifold top = probe(glm::vec3(1.5f, -0.95f, 0.0f), true);
    CHECK_EQ(top.count, 1);
    CHECK_CLOSE(top.points[0].normal.y, 1.0f, 1.0e-4f);

    // An L (cells (1,1), (1,2), (2,2)) exposes its inner corner: a sphere in the corner touches the right face of the upright and the top face of the foot.
    const TilemapComponent ell = mapFrom({"...", ".#.", ".##"});
    TileGrid::Options options;
    TileGrid::Manifold corner;
    const glm::vec3 centre(2.05f, -1.95f, 0.0f);
    TileGrid::CollideCapsule(ell, collider, centre, centre, 0.1f, options, corner);
    corner.Finish();
    CHECK_EQ(corner.count, 2);
    bool sawX = false, sawY = false;
    for (int i = 0; i < corner.count; ++i) {
        if (corner.points[i].normal.x > 0.99f) sawX = true;
        if (corner.points[i].normal.y > 0.99f) sawY = true;
    }
    CHECK_MSG(sawX && sawY, "an L's inner corner reports both of its exposed faces");

    // The same corner with the neighbours' faces covered reports neither: the foot's top face under a second cell (a 2 x 2 block's inside corner) is no surface.
    CHECK(TileGrid::IsSeamNormal(map, collider, 1, 1, TileGrid::ShapeAt(map, collider, 1, 1), glm::vec3(1.0f, 0.0f, 0.0f)));      // right face, neighbour solid
    CHECK(!TileGrid::IsSeamNormal(map, collider, 1, 1, TileGrid::ShapeAt(map, collider, 1, 1), glm::vec3(-1.0f, 0.0f, 0.0f)));   // left face, neighbour empty
    CHECK(TileGrid::IsSeamNormal(map, collider, 1, 1, TileGrid::ShapeAt(map, collider, 1, 1), glm::vec3(0.0f, -1.0f, 0.0f)));    // bottom face, neighbour solid
    CHECK(!TileGrid::IsSeamNormal(map, collider, 1, 1, TileGrid::ShapeAt(map, collider, 1, 1), glm::vec3(0.0f, 1.0f, 0.0f)));    // top face, neighbour empty
    CHECK(!TileGrid::IsSeamNormal(map, collider, 1, 1, TileGrid::ShapeAt(map, collider, 1, 1), glm::vec3(0.0f, 0.0f, 1.0f)));    // the plane's faces are never seams
    // A normal a few degrees off the face is still the face (a probe turned a little), and one at 30 degrees is not.
    CHECK(TileGrid::IsSeamNormal(map, collider, 1, 1, TileGrid::ShapeAt(map, collider, 1, 1), glm::normalize(glm::vec3(1.0f, 0.05f, 0.0f))));
    CHECK(!TileGrid::IsSeamNormal(map, collider, 1, 1, TileGrid::ShapeAt(map, collider, 1, 1), glm::normalize(glm::vec3(1.0f, 0.6f, 0.0f))));
    // The edge of "a few degrees": kSeamCos is 0.99, 8.1 degrees. A normal at 7 degrees is the face, one at 9 is not, and one at 15 (a ball against a slightly tilted wall) is not: the
    // review pass found a seam cosine of 0.9 (26 degrees) read no worse by any case, the first of these separated 3 degrees from 31.
    CHECK(TileGrid::IsSeamNormal(map, collider, 1, 1, TileGrid::ShapeAt(map, collider, 1, 1), glm::normalize(glm::vec3(1.0f, std::tan(7.0f * glm::pi<float>() / 180.0f), 0.0f))));
    CHECK(!TileGrid::IsSeamNormal(map, collider, 1, 1, TileGrid::ShapeAt(map, collider, 1, 1), glm::normalize(glm::vec3(1.0f, std::tan(9.0f * glm::pi<float>() / 180.0f), 0.0f))));
    CHECK(!TileGrid::IsSeamNormal(map, collider, 1, 1, TileGrid::ShapeAt(map, collider, 1, 1), glm::normalize(glm::vec3(1.0f, std::tan(15.0f * glm::pi<float>() / 180.0f), 0.0f))));
}

static void testASeamIsNotAWallToABoxThatJustCrossesIt() {
    // The ghost collision in one probe: a box resting on cell 0 whose right edge is 1 mm into cell 1, sunk 3 mm in the floor. Against cell 1 the smallest axis is x
    // (1 mm: the sliver is thinner than the sink of a body that has just landed), so the narrowphase answers with the cell's near vertical face.
    const TilemapComponent map = mapFrom({"##"});
    const TilemapColliderComponent collider = colliderFor(false);
    CollisionSAT::Obb box;
    box.halfExtent = glm::vec3(0.5f, 0.5f, 0.5f);
    box.centre = glm::vec3(0.501f, 0.497f, 0.0f);

    TileGrid::Options off;
    off.seamRule = false;
    TileGrid::Manifold ghost;
    TileGrid::CollideObb(map, collider, box, off, ghost);
    CHECK_MSG(ghost.candidates() == 8, "without the rule both cells answer, four points each: " + std::to_string(ghost.candidates()));

    TileGrid::Manifold held;
    TileGrid::CollideObb(map, collider, box, TileGrid::Options{}, held);
    // With it cell 1's answer, which is its near face, is dropped; cell 0 holds the box, so the second opinion a cell with no seam would give (the review pass) is not
    // asked for: only a call that found nothing touching stages it.
    CHECK_MSG(held.candidates() == 4, "with it cell 1's answer, which is its near face, is dropped: " + std::to_string(held.candidates()));
    held.Finish();
    CHECK_EQ(held.count, 4);
    for (int i = 0; i < held.count; ++i) CHECK_MSG(std::fabs(held.points[i].normal.x) < 1.0e-4f && held.points[i].normal.y > 0.99f, "and the contacts that remain are the floor's");

    // The same probe over a cell that is NOT covered keeps the wall: cell 0 empty, the near face of cell 1 is a face of the map.
    const TilemapComponent open = mapFrom({".#"});
    TileGrid::Manifold wall;
    CollisionSAT::Obb shifted = box;
    shifted.centre = glm::vec3(0.501f, -0.5f, 0.0f);   // beside the cell, 1 mm into its left face
    TileGrid::CollideObb(open, collider, shifted, TileGrid::Options{}, wall);
    wall.Finish();
    CHECK_EQ(wall.count, 4);
    CHECK_CLOSE(wall.points[0].normal.x, -1.0f, 1.0e-4f);
}

static void slideAcross(bool capsule) {
    entt::registry registry;
    MapOptions options;
    options.friction = 0.0f;
    const auto map = makeMap(registry, {std::string(20, '#')}, options);
    entt::entity mover = entt::null;
    if (capsule) mover = makeCapsule(registry, glm::vec3(0.6f, 1.0f, 0.0f), 0.4f, 2.0f, 0.0f);
    else mover = makeCrate(registry, glm::vec3(0.6f, 0.5f, 0.0f), glm::vec3(1.0f), 0.0f);
    body(registry, mover).freezeRotation = true;
    step(registry, 30);
    body(registry, mover).velocity = glm::vec3(8.0f, 0.0f, 0.0f);

    float widest = 0.0f;
    float lowestSpeed = 100.0f;
    float worstVertical = 0.0f;
    for (int i = 0; i < 138; ++i) {
        std::vector<PhysicsSystem::Contact> contacts;
        step(registry, 1, &contacts);
        for (const PhysicsSystem::Contact& contact : contacts) {
            if (contact.a == map || contact.b == map) widest = std::max(widest, std::fabs(contact.normal.x));
        }
        lowestSpeed = std::min(lowestSpeed, body(registry, mover).velocity.x);
        worstVertical = std::max(worstVertical, std::fabs(body(registry, mover).velocity.y));
    }
    const std::string which = capsule ? " (capsule)" : " (box)";
    CHECK_MSG(widest <= 0.5f, "no contact with a normal along the floor, across 20 cells: " + std::to_string(widest) + which);
    CHECK_MSG(lowestSpeed > 7.92f, "the horizontal speed stays within 1 percent of 8: lowest " + std::to_string(lowestSpeed) + which);
    CHECK_MSG(worstVertical < 0.02f, "and nothing moves vertically: " + std::to_string(worstVertical) + which);
    CHECK_MSG(at(registry, mover).x > 17.0f, "it got across: x = " + std::to_string(at(registry, mover).x) + which);
}

static void testABodySlidingOverAFlatTopNeverCatchesASeam() {
    slideAcross(false);
    slideAcross(true);
}

// ---- A BODY SUNK PAST THE SURFACE AT A SEAM (the review pass) -----------------------------------------------------------------------------------

// The step integrates BEFORE it collides, so a body that is fast for its size ends a step with its centre BELOW the surface: a ball of radius 0.1 at 9 m/s moves 0.15
// in a step. Against a cell near a seam the cheapest way out of that cell is then the face it shares with its neighbour, which the seam rule rightly refuses, and
// with every cell refusing there was no contact at all: the body fell through a solid floor. One static box keeps a way out (its top), and so must a row of cells.
static void testABodySunkPastTheSurfaceAtASeamIsPushedOutThroughWhatIsExposed() {
    const TilemapComponent floor = mapFrom({"........", "........", "########", "########"});   // its top is y = -2
    const TilemapColliderComponent collider = colliderFor(false);
    const auto up = [](const TileGrid::Manifold& manifold) {
        for (int i = 0; i < manifold.count; ++i) {
            if (!(manifold.points[i].normal.y >= 0.99f)) return false;
        }
        return manifold.count > 0;
    };
    const auto deepest = [](const TileGrid::Manifold& manifold) {
        float most = -1.0f;
        for (int i = 0; i < manifold.count; ++i) most = std::max(most, manifold.points[i].penetration);
        return most;
    };

    // A ball of radius 0.1 with its centre 0.0466 under the top, on the seam between two cells, near it, and in the middle of one (the control).
    for (const float x : {2.0f, 2.004f, 2.03f, 2.5f, 3.5f}) {
        TileGrid::Manifold ball;
        const glm::vec3 centre(x, -2.0466f, 0.0f);
        TileGrid::CollideCapsule(floor, collider, centre, centre, 0.1f, TileGrid::Options{}, ball);
        ball.Finish();
        const std::string where = " (a ball at x = " + std::to_string(x) + ")";
        CHECK_MSG(ball.count >= 1, "a body under the surface has a contact: " + std::to_string(ball.count) + where);
        CHECK_MSG(up(ball), "and it pushes the way out of the floor, not along a seam" + where);
        CHECK_CLOSE(deepest(ball), 0.1466f, 1.0e-3f);
    }
    // The same for a capsule standing in the floor and for a box (a 0.3 cube, 0.05 under the top) and a hull body of that cube.
    for (const float x : {2.0f, 2.02f, 2.05f}) {
        TileGrid::Manifold capsule;
        TileGrid::CollideCapsule(floor, collider, glm::vec3(x, -2.0f, 0.0f), glm::vec3(x, -0.4f, 0.0f), 0.1f, TileGrid::Options{}, capsule);
        capsule.Finish();
        CHECK_MSG(up(capsule), "a capsule with its foot below the top is pushed out through it (x = " + std::to_string(x) + ")");

        CollisionSAT::Obb cube;
        cube.centre = glm::vec3(x, -2.05f, 0.0f);
        cube.halfExtent = glm::vec3(0.15f);
        TileGrid::Manifold box;
        TileGrid::CollideObb(floor, collider, cube, TileGrid::Options{}, box);
        box.Finish();
        CHECK_MSG(up(box), "a box sunk 0.05 is pushed out through the top, not along a seam (x = " + std::to_string(x) + ")");
        CHECK_CLOSE(deepest(box), 0.2f, 2.0e-3f);
        CHECK_MSG(box.count == 4, "by the four points of its footprint, as one static box gives, and not by the one the held-back answers' list would keep: " + std::to_string(box.count) + " (x = " + std::to_string(x) + ")");

        TileGrid::Manifold hull;
        TileGrid::CollideHull(floor, collider, CollisionHull::InstanceFromObb(cube), TileGrid::Options{}, hull);
        hull.Finish();
        CHECK_MSG(up(hull), "and so is a hull body of the same shape (x = " + std::to_string(x) + ")");
    }

    // A GAP of another cell is no touch: a ball sunk at the seam with a block a little way off (within the margin, so that the block gives a speculative contact of its own: its
    // underside, straight down at the ball, 0.95 away) is still pushed out of the floor, and is not left with the block's gap as its only contact.
    {
        const TilemapComponent block = mapFrom({"..#.....", "........", "########", "########"});   // a block hanging two cells above the ball, within the margin
        TileGrid::Options margin;
        margin.margin = 1.0f;
        TileGrid::Manifold ball;
        const glm::vec3 centre(2.0f, -2.0466f, 0.0f);
        TileGrid::CollideCapsule(block, collider, centre, centre, 0.1f, margin, ball);
        ball.Finish();
        CHECK_MSG(ball.count >= 1 && !ball.speculative && up(ball) && std::fabs(deepest(ball) - 0.1466f) < 1.0e-3f, "with a block's gap in the list the way out is still the floor's top: count " + std::to_string(ball.count) + ", speculative " + (ball.speculative ? "yes" : "no"));
    }

    // A solid cell beside the vertical leg of a slope (the slope is flipped, so that its leg is on its left, against the solid's right face): a ball sunk in the solid near that leg has
    // the leg's face, which the slope covers, as its cheapest way out of the solid cell, and the slope's own leg as its way out of the slope; with both refused it had no contact
    // (found by the sweep: the extension asked again only through a SOLID neighbour). It is pushed out of the solid's top, which is exposed.
    {
        const TilemapComponent junction = mapFrom({"#\\", "##"});
        for (const float x : {0.95f, 0.9f, 0.7f}) {
            TileGrid::Manifold ball;
            const glm::vec3 centre(x, -0.2f, 0.0f);
            TileGrid::CollideCapsule(junction, colliderFor(true), centre, centre, 0.1f, TileGrid::Options{}, ball);
            ball.Finish();
            CHECK_MSG(up(ball) && std::fabs(deepest(ball) - 0.3f) < 1.0e-3f, "a ball sunk in a solid cell beside a slope's leg is pushed out through the solid's top: count " + std::to_string(ball.count) + " (x = " + std::to_string(x) + ")");
        }
    }

    // A wall of cells (columns 4 to 7) and a ball 0.1 inside its face on a ROW seam (y = -2, between rows 1 and 2): the way out is the wall's face, not the seam.
    {
        const TilemapComponent wall = mapFrom({"....####", "....####", "....####", "....####"});
        TileGrid::Manifold ball;
        const glm::vec3 centre(4.1f, -2.0f, 0.0f);
        TileGrid::CollideCapsule(wall, collider, centre, centre, 0.1f, TileGrid::Options{}, ball);
        ball.Finish();
        CHECK_MSG(ball.count >= 1, "a ball sunk into a wall on a row seam has a contact: " + std::to_string(ball.count));
        for (int i = 0; i < ball.count; ++i) CHECK_MSG(ball.points[i].normal.x <= -0.99f, "pushing out of the wall's face");
        CHECK_CLOSE(deepest(ball), 0.2f, 1.0e-3f);
    }

    // And in the world: small balls dropped from 0.5 to 6 m (3 to 11 m/s at the floor, so that every phase of a 15 cm step is met) over a seam never get through it, and
    // rest on it where a ball rests. With the DEFAULT restitution of 0.3 (a body and a material that ask for no bounce brake the landing at the first gap, and a
    // body that does bounce is let sink up to the solver's bounceBurial, 0.15 m, which is more than a small ball's radius). Measured before the fix: 21 of 110 fell
    // through at x = 2.0, 19 at 2.01, none at 2.05.
    for (const float x : {2.0f, 2.01f, 2.03f}) {
        int through = 0;
        float worst = 0.0f;
        for (int i = 0; i < 110; ++i) {
            entt::registry registry;
            MapOptions bouncy;
            bouncy.restitution = 0.3f;
            makeMap(registry, {"........", "........", "########", "########"}, bouncy);
            const auto ball = makeBall(registry, glm::vec3(x, -2.0f + 0.5f + 5.5f * static_cast<float>(i) / 109.0f, 0.0f), 0.1f, 0.4f, 0.3f);
            step(registry, 360);
            const float y = at(registry, ball).y;
            if (y < -2.0f) ++through;
            worst = std::max(worst, std::fabs(y - (-2.0f + 0.1f)));
        }
        CHECK_MSG(through == 0, std::to_string(through) + " of 110 balls fell through the floor at x = " + std::to_string(x));
        CHECK_MSG(worst < 0.02f, "the others rest on it, within 2 cm of a ball's height: " + std::to_string(worst) + " (x = " + std::to_string(x) + ")");
    }

    // A ball shot at 9 m/s into a wall along a ROW SEAM stays on this side of it, whatever phase of its 15 cm step meets the wall (gravity off for the ball, so that it
    // keeps the row; the starts are spread over one step).
    {
        int through = 0;
        for (int i = 0; i < 30; ++i) {
            entt::registry registry;
            makeMap(registry, {"....####", "....####", "....####", "....####"});
            const auto ball = makeBall(registry, glm::vec3(3.0f + 0.15f * static_cast<float>(i) / 30.0f, -2.0f, 0.0f), 0.1f, 0.0f, 0.5f);
            body(registry, ball).gravityScale = 0.0f;
            body(registry, ball).velocity = glm::vec3(9.0f, 0.0f, 0.0f);
            float farthest = 0.0f;
            for (int tick = 0; tick < 90; ++tick) {
                step(registry, 1);
                farthest = std::max(farthest, at(registry, ball).x);
            }
            if (farthest >= 4.0f) ++through;
        }
        CHECK_MSG(through == 0, std::to_string(through) + " of 30 balls shot at a wall along a row seam got into it");
    }

    // The queries ask the same narrowphase: a probe sunk at a seam overlaps the floor (it reported nothing before).
    {
        entt::registry registry;
        makeMap(registry, {"........", "........", "########", "########"});
        std::vector<PhysicsSystem::OverlapHit> hits;
        PhysicsSystem::OverlapShapeHits(registry, PhysicsShape::MakeSphere(glm::vec3(2.0f, -2.0466f, 0.0f), 0.1f), hits, QueryFilter{});
        CHECK_MSG(hits.size() == 1, "OverlapShapeHits finds the floor under a ball sunk on a seam: " + std::to_string(hits.size()));
        const glm::mat3 axes(1.0f);
        std::vector<PhysicsSystem::OverlapHit> inside;
        PhysicsSystem::OverlapShapeHits(registry, PhysicsShape::MakeBox(glm::vec3(2.0f, -2.5f, 0.0f), axes, glm::vec3(0.2f)), inside, QueryFilter{});
        CHECK_MSG(inside.size() == 1, "and a box wholly inside the floor ON a seam: " + std::to_string(inside.size()));
    }
}

// ---- THE CORNER OF THE NEXT CELL IS NOT A SECOND SUPPORT (the review pass) --------------------------------------------------------------------------

// A ball over a flat floor, a few centimetres past a seam, touches the cell it is over at one point, straight below it. The cell BEHIND the seam answers with the
// corner of its top face, which is the closest point of THAT cell to the ball: the seam rule used to keep it, leaning no way, and so the ball had two supports, one of
// them off-centre and shallower, and the pair turned it. One static box has no corner there. A contact that is on a covered face and points out of it is the
// neighbour's to answer, so the narrowphase does not keep it.
static void testABallPastASeamHasOneSupportAsItWouldOnOneBox() {
    const TilemapComponent floor = mapFrom({std::string(40, '#'), std::string(40, '#')});
    const TilemapColliderComponent collider = colliderFor(false);
    for (const float past : {0.01f, 0.05f, 0.11f}) {
        for (const float side : {1.0f, -1.0f}) {
            // The seam at x = 20; the ball (radius 0.5) sunk 0.02 into the floor, `past` to one side of it.
            const glm::vec3 centre(20.0f + side * past, -0.0f + 0.5f - 0.02f, 0.0f);
            TileGrid::Manifold ball;
            TileGrid::CollideCapsule(floor, collider, centre, centre, 0.5f, TileGrid::Options{}, ball);
            ball.Finish();
            const std::string where = " (a ball " + std::to_string(past) + " " + (side > 0.0f ? "right" : "left") + " of the seam)";
            CHECK_MSG(ball.count == 1, "one support, as a box has: " + std::to_string(ball.count) + where);
            if (ball.count >= 1) {
                CHECK_CLOSE(ball.points[0].position.x, centre.x, 1.0e-4f);
                CHECK_CLOSE(ball.points[0].penetration, 0.02f, 1.0e-4f);
                CHECK_CLOSE(ball.points[0].normal.y, 1.0f, 1.0e-4f);
            }
        }
    }

    // And in the world: a ball dropped at 10 m/s a few centimetres past a seam lands with no sideways kick and no spin, where one static box gives it none.
    for (const float x : {20.01f, 20.05f, 19.95f}) {
        float kick[2] = {0.0f, 0.0f};
        float spin[2] = {0.0f, 0.0f};
        for (int which = 0; which < 2; ++which) {
            entt::registry registry;
            if (which == 0) makeMap(registry, {std::string(40, '#'), std::string(40, '#')});
            else makeStaticFloor(registry, 0.0f, 40.0f, 0.0f);
            const auto ball = makeBall(registry, glm::vec3(x, 5.1f + 0.5f, 0.0f), 0.5f);
            for (int tick = 0; tick < 150; ++tick) {
                step(registry, 1);
                kick[which] = std::max(kick[which], std::fabs(body(registry, ball).velocity.x));
                spin[which] = std::max(spin[which], glm::length(body(registry, ball).angularVelocity));
            }
        }
        CHECK_MSG(kick[1] < 1.0e-3f && spin[1] < 1.0e-3f, "the control, one static box, lands the ball with no kick and no spin: " + std::to_string(kick[1]) + ", " + std::to_string(spin[1]));
        CHECK_MSG(kick[0] < 1.0e-3f, "tiles land it with no sideways kick either (x = " + std::to_string(x) + "): " + std::to_string(kick[0]) + " m/s (measured before: 0.12 to 0.15)");
        CHECK_MSG(spin[0] < 1.0e-3f, "and no spin: " + std::to_string(spin[0]) + " rad/s (measured before: 0.25 to 0.30)");
    }
}

// ---- HULLS, SLOPES, WALLS ----------------------------------------------------------------------------------------------------------------------

std::string prismObj(const std::vector<glm::vec2>& outline, float depth) {
    std::string obj;
    char line[160];
    for (const float z : {-depth * 0.5f, depth * 0.5f}) {
        for (const glm::vec2& p : outline) {
            std::snprintf(line, sizeof line, "v %.6f %.6f %.6f\n", p.x, p.y, z);
            obj += line;
        }
    }
    const size_t n = outline.size();
    const auto face = [&](size_t a, size_t b, size_t c) {
        std::snprintf(line, sizeof line, "f %zu %zu %zu\n", a, b, c);
        obj += line;
    };
    for (size_t i = 1; i + 1 < n; ++i) face(1, 1 + i, 2 + i);
    for (size_t i = 1; i + 1 < n; ++i) face(n + 1, n + 2 + i, n + 1 + i);
    for (size_t i = 0; i < n; ++i) {
        const size_t j = (i + 1) % n;
        face(1 + i, n + 1 + j, 1 + j);
        face(1 + i, n + 1 + i, n + 1 + j);
    }
    return obj;
}

// A ramp of `count` slope cells on the diagonal, the top row first, filled in below nothing (the triangles are the whole of it): the surface is y = x - count.
static std::vector<std::string> ramp(int count, char slope) {
    std::vector<std::string> rows;
    for (int row = 0; row < count; ++row) {
        std::string line(static_cast<size_t>(count), '.');
        const int column = slope == '/' ? count - 1 - row : row;
        line[static_cast<size_t>(column)] = slope;
        rows.push_back(line);
    }
    rows.push_back(std::string(static_cast<size_t>(count), '#'));
    return rows;
}

// A file that is removed when the case ends, named by what is unique to this process.
struct ScratchObj {
    std::filesystem::path path;
    ScratchObj(const std::string& name, const std::string& text) {
        const auto unique = reinterpret_cast<std::uintptr_t>(&text);
        path = std::filesystem::temp_directory_path() / ("supersonic_test_tilecollision_" + name + "_" + std::to_string(unique) + ".obj");
        std::ofstream(path) << text;
    }
    ~ScratchObj() { std::error_code ignored; std::filesystem::remove(path, ignored); }
};

entt::entity makeHull(entt::registry& registry, const glm::vec3& position, const char* primitive, const glm::vec3& scale, float mass, const std::string& sourcePath = {},
                      const glm::vec3& rotation = glm::vec3(0.0f)) {
    const auto entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = position;
    transform.scale = scale;
    transform.rotation = rotation;
    if (primitive[0] != '\0') registry.emplace<MeshComponent>(entity, std::string(primitive), std::string(), 0u, 0u);
    registry.emplace<ConvexHullColliderComponent>(entity).sourcePath = sourcePath;
    if (mass > 0.0f) {
        auto& rigid = registry.emplace<RigidBodyComponent>(entity);
        rigid.mass = mass;
        rigid.restitution = 0.0f;
        rigid.friction = 2.0f;
    }
    return entity;
}

// A hull dropped on `floorTiles` (or on `floorBoxes`, the control), resting y after 600 ticks, and how far it moved over the last 300 of them.
static void restHull(bool tiles, bool stableContactOrder, const char* primitive, const glm::vec3& scale, const std::string& obj, float& y, float& drift) {
    entt::registry registry;
    PhysicsSettings settings;
    settings.stableContactOrder = stableContactOrder;
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
    if (tiles) makeMap(registry, {"########"});
    else makeStaticFloor(registry, 0.0f, 8.0f, 0.0f);
    const auto hull = makeHull(registry, glm::vec3(3.5f, 2.0f, 0.0f), primitive, scale, 1.0f, obj);
    step(registry, 300);
    const glm::vec3 mid = at(registry, hull);
    step(registry, 300);
    y = at(registry, hull).y;
    drift = glm::length(at(registry, hull) - mid);
}

static void testAHullBodyRestsOnTilesAndOnASlope45() {
    // A flat hull (a cube scaled 2 x 0.5 x 1): half a hull high is 0.25. A body collided as the default capsule the hull branch makes of a non-box partner would
    // be a ball of radius 0.5 and rest at 0.5, which is what the pair order must not allow: the tile branch is entered BEFORE the hull branch.
    for (const bool stable : {false, true}) {
        float onTiles = 0.0f, onBoxes = 0.0f, driftTiles = 1.0f, driftBoxes = 1.0f;
        restHull(true, stable, "Cube", glm::vec3(2.0f, 0.5f, 1.0f), {}, onTiles, driftTiles);
        restHull(false, stable, "Cube", glm::vec3(2.0f, 0.5f, 1.0f), {}, onBoxes, driftBoxes);
        const std::string which = stable ? " (stableContactOrder on)" : " (stableContactOrder off)";
        CHECK_MSG(std::fabs(onTiles - onBoxes) < 1.0e-3f, "a hull rests on tiles where it rests on a static box: " + std::to_string(onTiles) + " against " + std::to_string(onBoxes) + which);
        CHECK_MSG(onTiles > 0.2f && onTiles < 0.27f, "as a hull and not as a default-radius capsule (0.5): " + std::to_string(onTiles) + which);
        CHECK_MSG(driftTiles < 1.0e-3f, "stable across the last 300 ticks: moved " + std::to_string(driftTiles) + which);
    }

    // A wedge (a right triangle prism, legs 1.2 and 1.2, 1 deep) on its flat side: the same hull branch, a hull that is not a box.
    {
        const ScratchObj wedge("wedge", prismObj({glm::vec2(-0.6f, -0.4f), glm::vec2(0.6f, -0.4f), glm::vec2(-0.6f, 0.8f)}, 1.0f));
        float onTiles = 0.0f, onBoxes = 0.0f, driftTiles = 1.0f, driftBoxes = 1.0f;
        restHull(true, false, "", glm::vec3(1.0f), wedge.path.string(), onTiles, driftTiles);
        restHull(false, false, "", glm::vec3(1.0f), wedge.path.string(), onBoxes, driftBoxes);
        CHECK_MSG(std::fabs(onTiles - onBoxes) < 2.0e-3f, "a wedge rests on tiles at the height it rests on a static box (the box's own residual tilt, 1.9 mrad, moves its centre by a millimetre): " + std::to_string(onTiles) + " against " + std::to_string(onBoxes));
        CHECK_MSG(std::fabs(onTiles - 0.39432f) < 1.0e-3f, "its flat side on the cells, at the height its bottom (0.4 below its origin) rests at: " + std::to_string(onTiles));
        CHECK_MSG(driftTiles < 1.0e-3f, "and it stays there");
    }

    // On a Slope45: a flat hull (a cube scaled 2 x 0.5 x 1: a unit cube on a 45 degree slope is exactly at the point of toppling, whatever holds it) turned 45 degrees
    // about z so that its bottom face lies on the hypotenuse of a ramp of six slope cells (the line y = x - 6). Friction 2 holds it (tan 45 is 1). Measured as the centre's
    // distance from the line, which is the hull's half height less the solver's resting depth. (A control of one static box turned the same way is not made: a box face
    // exactly parallel to a hull face gives CollideHullHull no points and the pair is dropped for the tick, the hole the query layer's comments name, and the control fell
    // through it.)
    {
        const glm::vec3 normal(-1.0f / kRoot2, 1.0f / kRoot2, 0.0f);
        const glm::vec3 middle(3.0f, -3.0f, 0.0f);   // the line's midpoint over the ramp
        entt::registry registry;
        MapOptions options;
        options.friction = 2.0f;
        makeMap(registry, ramp(6, '/'), options);
        const auto hull = makeHull(registry, middle + normal * 0.3f, "Cube", glm::vec3(2.0f, 0.5f, 1.0f), 1.0f, {}, glm::vec3(0.0f, 0.0f, glm::quarter_pi<float>()));
        step(registry, 600);
        const float distance = glm::dot(at(registry, hull) - middle, normal);
        CHECK_MSG(std::fabs(distance - 0.2443f) < 2.0e-3f, "a hull rests on slope tiles with its bottom face on the hypotenuse, its half height (0.25) less the resting depth above it: " + std::to_string(distance));
        CHECK_MSG(glm::length(at(registry, hull) - (middle + normal * 0.25f)) < 0.3f, "held by friction near where it landed");
        CHECK_MSG(std::fabs(tiltOf(registry, hull) - kRoot2 / 2) < 0.02f, "still turned 45 degrees: " + std::to_string(tiltOf(registry, hull)));
    }
}

static void testWallsAndPocketsHoldABody() {
    // A crate pushed into a wall of cells (three high, at x = 6 to 7) stops against it.
    {
        entt::registry registry;
        MapOptions options;
        options.position = glm::vec3(0.0f, 3.0f, 0.0f);
        options.friction = 0.0f;   // so that friction does not stop it before the wall does
        makeMap(registry, {".......#", ".......#", ".......#", "########"}, options);
        const auto crate = makeCrate(registry, glm::vec3(2.5f, 0.52f, 0.0f), glm::vec3(1.0f), 0.0f);
        body(registry, crate).freezeRotation = true;
        step(registry, 20);
        body(registry, crate).velocity = glm::vec3(6.0f, 0.0f, 0.0f);
        step(registry, 240);
        CHECK_MSG(at(registry, crate).x < 7.0f - 0.5f + 0.02f && at(registry, crate).x > 7.0f - 0.5f - 0.1f, "a crate pushed into a wall stops at it: x = " + std::to_string(at(registry, crate).x));
        CHECK_MSG(std::fabs(body(registry, crate).velocity.x) < 0.1f, "and is at rest against it");
    }
    // A ball in a U-shaped pocket, thrown at both walls at 30 m/s (half a metre a step), stays in it for 600 ticks.
    {
        entt::registry registry;
        MapOptions options;
        options.position = glm::vec3(0.0f, 3.0f, 0.0f);
        makeMap(registry, {"#.....#", "#.....#", "#.....#", "#######"}, options);
        const auto ball = makeBall(registry, glm::vec3(3.5f, 0.45f, 0.0f), 0.4f, 0.1f, 0.5f);
        step(registry, 20);
        body(registry, ball).velocity = glm::vec3(30.0f, 0.0f, 0.0f);
        float low = 100.0f, high = -100.0f, floorMin = 100.0f;
        for (int i = 0; i < 600; ++i) {
            step(registry, 1);
            low = std::min(low, at(registry, ball).x);
            high = std::max(high, at(registry, ball).x);
            floorMin = std::min(floorMin, at(registry, ball).y);
        }
        // The walls are the cells at columns 0 and 6: the pocket is from x = 1 to x = 6 and the ball's centre stays 0.4 inside it.
        CHECK_MSG(low > 1.4f - 0.1f && high < 5.6f + 0.1f, "a ball thrown at the walls of a pocket at 30 m/s never gets through them: x from " + std::to_string(low) + " to " + std::to_string(high));
        CHECK_MSG(floorMin > 0.4f - 0.05f, "nor through the floor (its top is y = 0): lowest y " + std::to_string(floorMin));
    }
}

static void testASlope45HoldsAndRollsAndFlipsMirrorIt() {
    // A ball on a ramp rising to the right rolls down it, to the left; the flipped ramp rolls it to the right.
    for (const char slope : {'/', '\\'}) {
        entt::registry registry;
        const int count = 6;
        makeMap(registry, ramp(count, slope));
        // The surface of '/' is y = x - 6 + 6 = x (the map's top is y = 0 and the ramp climbs from (0, -6) to (6, 0) under row 0): the cells are in rows 0..5.
        const float x = slope == '/' ? 4.0f : 2.0f;
        const float surface = slope == '/' ? (x - static_cast<float>(count)) : (-x);
        const auto ball = makeBall(registry, glm::vec3(x, surface + 0.3f * kRoot2 + 0.01f, 0.0f), 0.3f, 0.4f);
        step(registry, 30);
        const float rolling = body(registry, ball).velocity.x;
        const std::string which = slope == '/' ? " ('/')" : " ('\\')";
        CHECK_MSG(slope == '/' ? rolling < -1.0f : rolling > 1.0f, "a ball rolls down a slope, away from the high side: vx = " + std::to_string(rolling) + which);
        // It stays on the surface: its distance from the line is its radius, to a few millimetres, for as long as the ramp lasts.
        const glm::vec3 p = at(registry, ball);
        const float from = slope == '/' ? (p.y - (p.x - static_cast<float>(count))) / kRoot2 : (p.y - (-p.x)) / kRoot2;
        CHECK_MSG(std::fabs(from - 0.3f) < 0.02f, "on the surface and not in it: " + std::to_string(from) + which);
        CHECK_MSG(std::fabs(body(registry, ball).velocity.y) > 0.1f, "its velocity follows the slope (it falls as it rolls)" + which);
    }

    // FlipV is a CEILING: it holds a body from below. A ball thrown up into the slanted ceiling (a cell at (0, 0): from (0, 0) to (1, -1) it descends to the right)
    // never gets through it.
    {
        entt::registry registry;
        MapOptions options;
        options.position = glm::vec3(0.0f, 5.0f, 0.0f);
        makeMap(registry, {"rr", "#."}, options);
        // The cells (0,0) and (1,0) are ceilings (upper-right triangles): the hypotenuse of (0,0) runs from (0, 5) to (1, 4), of (1, 0) from (1, 5) to (2, 4).
        const auto ball = makeBall(registry, glm::vec3(0.5f, 2.0f, 0.0f), 0.3f, 0.2f);
        body(registry, ball).useGravity = false;
        body(registry, ball).velocity = glm::vec3(0.0f, 4.0f, 0.0f);
        float highest = -100.0f;
        for (int i = 0; i < 120; ++i) {
            step(registry, 1);
            highest = std::max(highest, at(registry, ball).y);
        }
        // The ceiling at x = 0.5 is y = 4.5 (the hypotenuse's height there); the ball's centre stays below it by at least the radius over the slant.
        CHECK_MSG(highest < 4.5f - 0.3f + 0.05f, "a ceiling slope holds a ball from below: highest y = " + std::to_string(highest));
    }

    // A box resting on a slope with its bottom edge on the hypotenuse: a box turned 45 degrees about z, friction 2, on the ramp.
    {
        entt::registry registry;
        MapOptions options;
        options.friction = 2.0f;
        makeMap(registry, ramp(6, '/'), options);
        const glm::vec3 normal(-1.0f / kRoot2, 1.0f / kRoot2, 0.0f);
        // 2 x 0.5 x 1: a unit cube on a 45 degree slope is exactly at the point of toppling.
        const auto crate = makeCrate(registry, glm::vec3(3.0f, -3.0f, 0.0f) + normal * 0.3f, glm::vec3(2.0f, 0.5f, 1.0f), 2.0f);
        registry.get<TransformComponent>(crate).rotation = glm::vec3(0.0f, 0.0f, glm::quarter_pi<float>());
        step(registry, 600);
        const float distance = glm::dot(at(registry, crate) - glm::vec3(3.0f, -3.0f, 0.0f), normal);
        CHECK_MSG(std::fabs(distance - 0.2443f) < 2.0e-3f, "a box rests on the slope with its bottom face on the hypotenuse, its half height less the resting depth above it: " + std::to_string(distance));
        CHECK_MSG(std::fabs(tiltOf(registry, crate) - kRoot2 / 2) < 0.02f, "still turned 45 degrees: " + std::to_string(tiltOf(registry, crate)));
    }
}

// ---- FRAMES, QUERIES, TRIGGERS, LAYERS ------------------------------------------------------------------------------------------------------------

static void testAMovedRotatedScaledMapStillHoldsThings() {
    // A strip of 4 cells, scaled to 0.5, turned 90 degrees about z and put at (10, 5, 0). Local x runs up the world's y; local +y (the top of the strip) faces
    // the world's -x, and the cells' own depth (local -y, scaled to 0.5) runs from x = 10 to x = 10.5.
    entt::registry registry;
    MapOptions options;
    options.position = glm::vec3(10.0f, 5.0f, 0.0f);
    options.rotation = glm::vec3(0.0f, 0.0f, glm::half_pi<float>());
    options.scale = 0.5f;
    makeMap(registry, {"####"}, options);

    // From the -x side, moving +x with no gravity: held at x = 10 - radius.
    const auto fromLeft = makeBall(registry, glm::vec3(9.0f, 5.75f, 0.0f), 0.2f);
    body(registry, fromLeft).useGravity = false;
    body(registry, fromLeft).velocity = glm::vec3(3.0f, 0.0f, 0.0f);
    // From the +x side, moving -x: held at x = 10.5 + radius.
    const auto fromRight = makeBall(registry, glm::vec3(11.5f, 6.25f, 0.0f), 0.2f);
    body(registry, fromRight).useGravity = false;
    body(registry, fromRight).velocity = glm::vec3(-3.0f, 0.0f, 0.0f);
    // Past the end of the strip (it spans y = 5 to 7): a ball at y = 7.5 is not held.
    const auto beyond = makeBall(registry, glm::vec3(9.0f, 7.6f, 0.0f), 0.2f);
    body(registry, beyond).useGravity = false;
    body(registry, beyond).velocity = glm::vec3(3.0f, 0.0f, 0.0f);

    step(registry, 120);
    CHECK_MSG(at(registry, fromLeft).x < 10.0f - 0.2f + 0.03f && at(registry, fromLeft).x > 10.0f - 0.2f - 0.05f, "held at the strip's face by a turned and scaled map: x = " + std::to_string(at(registry, fromLeft).x));
    CHECK_MSG(at(registry, fromRight).x > 10.5f + 0.2f - 0.03f && at(registry, fromRight).x < 10.5f + 0.2f + 0.05f, "and from the other side, at the depth of the scaled cells: x = " + std::to_string(at(registry, fromRight).x));
    CHECK_MSG(at(registry, beyond).x > 12.0f, "a ball past the strip's end flies on: x = " + std::to_string(at(registry, beyond).x));
}

// The leg of a slope covers the face of the solid cell beside it: a ball that rolls UP a slope onto the flat at its top is not stopped by the solid's left face, which is the slope's own
// vertical leg and not a wall (the mutant in which a slope covers nothing gave the ball a wall at the top of the slope: its speed was gone). Row 1 holds the slope at
// column 1 (low on the left, high on the right) and the solid cells after it; row 2 is the floor under the whole strip.
static void testABallRollsUpASlopeOntoTheFlatWithNoWallAtTheTop() {
    entt::registry registry;
    makeMap(registry, {"..............", "./############", "##############"});
    // The surface: the floor of row 2 at y = -2 for x < 1, the slope from (1, -2) up to (2, -1), then the solid cells' tops of row 1 at y = -1.
    const float radius = 0.3f;
    const auto ball = makeBall(registry, glm::vec3(0.4f, -2.0f + radius + 0.01f, 0.0f), radius, 0.0f);
    body(registry, ball).velocity = glm::vec3(9.0f, 0.0f, 0.0f);
    float fastestOnTheFlat = 0.0f;
    for (int i = 0; i < 120; ++i) {
        step(registry, 1);
        if (at(registry, ball).x > 3.0f) fastestOnTheFlat = std::max(fastestOnTheFlat, body(registry, ball).velocity.x);
    }
    CHECK_MSG(at(registry, ball).x > 7.0f, "the ball rolls up the slope and along the flat beyond it: x = " + std::to_string(at(registry, ball).x));
    CHECK_MSG(fastestOnTheFlat > 3.0f, "at a speed a wall at the top would have taken: " + std::to_string(fastestOnTheFlat) + " m/s");
    CHECK_MSG(std::fabs(at(registry, ball).y - (-1.0f + radius)) < 0.03f, "on the flat's top: y = " + std::to_string(at(registry, ball).y));
}

// The same covering, by hand, with no solver in the way (a ball that rolls over the join is a small effect; the contact normals are an exact one): a ball whose centre is above the
// join of a slope and the solid cell beside it, 0.14 up and 0.2 short of the solid's top-left corner, touches the slope's face and the solid's CORNER, whose normal leans toward the
// slope by the corner's direction. The corner is ON the face the slope's leg covers, so its normal loses the part that points out of that face and is the floor's, straight up: no
// contact leans further than the slope's own 45 degrees. (A slope that covered nothing left the corner's normal (-0.82, 0.57): a push backwards at the top of every ramp.)
static void testTheCornerOfTheSolidAtTheTopOfASlopeLeansNoFurtherThanTheSlope() {
    const TilemapComponent map = mapFrom({"/#"});
    const TilemapColliderComponent collider = colliderFor(true);
    TileGrid::Manifold manifold;
    TileGrid::CollideCapsule(map, collider, glm::vec3(0.8f, 0.14f, 0.0f), glm::vec3(0.8f, 0.14f, 0.0f), 0.3f, TileGrid::Options{}, manifold);
    manifold.Finish();
    CHECK_MSG(manifold.count >= 1, "the ball touches the join");
    float leanest = 1.0f;
    for (int i = 0; i < manifold.count; ++i) leanest = std::min(leanest, manifold.points[i].normal.x);
    CHECK_MSG(leanest > -0.71f, "no contact leans past the slope's own 45 degrees: the leanest normal.x is " + std::to_string(leanest));
    // The control: the same ball with the seam rule off DOES have the leaning corner normal, so that the number above is the rule's and not the geometry's.
    TileGrid::Options raw;
    raw.seamRule = false;
    TileGrid::Manifold unruled;
    TileGrid::CollideCapsule(map, collider, glm::vec3(0.8f, 0.14f, 0.0f), glm::vec3(0.8f, 0.14f, 0.0f), 0.3f, raw, unruled);
    unruled.Finish();
    float rawLeanest = 1.0f;
    for (int i = 0; i < unruled.count; ++i) rawLeanest = std::min(rawLeanest, unruled.points[i].normal.x);
    CHECK_MSG(rawLeanest < -0.75f, "without the rule the corner's normal leans: " + std::to_string(rawLeanest));
}

// The overlaps and casts of the queries over a map that is scaled and turned, the old-shapes switch, a trigger map's flag on the hit, and every kind of map the gather has to skip:
// found by the statement-deletion sweep of the queries (a box probe's size and axes, the deepest of its points, a box cast's size, the normal of a hit on a turned map, ...).
static void testTheOverlapsAndCastsOfAScaledAndTurnedMapAndTheMapsThatAreSkipped() {
    // A strip of four cells scaled by 2 (cells of 2 m, the top at y = 0): a box probe 0.1 into it, then the same probe turned a quarter of a quarter turn, then tilted by 10 degrees.
    {
        entt::registry registry;
        MapOptions options;
        options.scale = 2.0f;
        makeMap(registry, {"####"}, options);
        const auto depthOf = [&](const glm::mat3& orientation, const glm::vec3& half, float y, glm::vec3* normal = nullptr) {
            std::vector<PhysicsSystem::OverlapHit> hits;
            PhysicsSystem::OverlapShapeHits(registry, PhysicsShape::MakeBox(glm::vec3(3.0f, y, 0.0f), orientation, half), hits, QueryFilter{});
            if (hits.size() != 1u) return -1.0f;
            if (normal != nullptr) *normal = hits[0].normal;
            return hits[0].depth;
        };
        glm::vec3 normal(0.0f);
        CHECK_CLOSE(depthOf(glm::mat3(1.0f), glm::vec3(0.4f), 0.3f, &normal), 0.1f, 0.01f);
        CHECK_CLOSE(normal.y, 1.0f, 1.0e-3f);
        CHECK_CLOSE(depthOf(glm::mat3(1.0f), glm::vec3(0.4f, 0.2f, 0.4f), 0.15f), 0.05f, 0.01f);
        // Turned 45 degrees about z, a half-extent of 0.3 has its lowest corner 0.424 below the centre: at y = 0.3 it is 0.124 into the floor.
        const glm::mat3 turned = glm::mat3(glm::rotate(glm::mat4(1.0f), glm::quarter_pi<float>(), glm::vec3(0.0f, 0.0f, 1.0f)));
        CHECK_CLOSE(depthOf(turned, glm::vec3(0.3f), 0.3f), 0.124f, 0.012f);
        // Tilted by 10 degrees: two bottom corners at different depths (0.1635 and 0.0246); the one reported is the DEEPEST.
        const glm::mat3 tilted = glm::mat3(glm::rotate(glm::mat4(1.0f), 0.1745329f, glm::vec3(0.0f, 0.0f, 1.0f)));
        CHECK_CLOSE(depthOf(tilted, glm::vec3(0.4f), 0.3f), 0.1635f, 0.015f);
        const glm::mat3 tiltedBack = glm::mat3(glm::rotate(glm::mat4(1.0f), -0.1745329f, glm::vec3(0.0f, 0.0f, 1.0f)));
        CHECK_CLOSE(depthOf(tiltedBack, glm::vec3(0.4f), 0.3f), 0.1635f, 0.015f);   // the other way: the deepest corner is the other one of the two
        // A box cast down onto it: from 3 m up with a half-extent of 0.5, the bottom is 2.5 above the floor.
        const auto cast = PhysicsSystem::ShapeCast(registry, PhysicsShape::MakeBox(glm::vec3(3.0f, 3.0f, 0.0f), glm::mat3(1.0f), glm::vec3(0.5f)), glm::vec3(0.0f, -5.0f, 0.0f), QueryFilter{});
        CHECK_MSG(cast.hit, "a box cast onto a scaled map hits it");
        CHECK_CLOSE(cast.distance, 2.5f, 0.02f);
        CHECK_CLOSE(cast.normal.y, 1.0f, 1.0e-3f);
    }
    // A map turned a quarter turn about z (its up is the world's -x) and scaled by 2: a ball cast along +x at it meets its face from the -x side with the normal of that face; and a box
    // cast the same way, which is the other body of the cast's code.
    {
        entt::registry registry;
        MapOptions options;
        options.rotation = glm::vec3(0.0f, 0.0f, glm::half_pi<float>());
        options.position = glm::vec3(10.0f, 0.0f, 0.0f);
        options.scale = 2.0f;
        makeMap(registry, {"####"}, options);
        for (const bool box : {false, true}) {
            // The box is not a cube (0.5 along x, 0.2 along y): which of its faces meets the turned map's face is a question of its axes in the map's frame.
            const PhysicsShape shape = box ? PhysicsShape::MakeBox(glm::vec3(5.0f, 3.0f, 0.0f), glm::mat3(1.0f), glm::vec3(0.5f, 0.2f, 0.5f)) : PhysicsShape::MakeSphere(glm::vec3(5.0f, 3.0f, 0.0f), 0.5f);
            const auto cast = PhysicsSystem::ShapeCast(registry, shape, glm::vec3(10.0f, 0.0f, 0.0f), QueryFilter{});
            CHECK_MSG(cast.hit && std::fabs(cast.normal.x + 1.0f) < 1.0e-3f && std::fabs(cast.normal.y) < 1.0e-3f, std::string("a ") + (box ? "box" : "ball") + " cast at a turned map is stopped by the face that faces it, and its normal is that face's: " + std::to_string(cast.normal.x) + ", " + std::to_string(cast.normal.y));
            CHECK_MSG(cast.hit && std::fabs(cast.distance - 4.5f) < 0.02f, "at the distance the scaled, turned face is: " + std::to_string(cast.distance));
        }
    }
    // The old shapes (the migration switch of S3) have no old answer for a map: it is still the cells.
    {
        entt::registry registry;
        makeMap(registry, {"####"});
        QueryFilter old;
        old.approximateShapes = true;
        const auto hit = PhysicsSystem::Raycast(registry, glm::vec3(1.5f, 5.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f, old);
        CHECK_MSG(hit.hit && std::fabs(hit.distance - 5.0f) < 1.0e-3f, "a ray with the old shapes still finds a map's cells");
    }
    // A trigger map says so on what it reports.
    {
        entt::registry registry;
        const auto map = makeMap(registry, {"####"});
        registry.get<TilemapColliderComponent>(map).isTrigger = true;
        QueryFilter withTriggers;
        withTriggers.includeTriggers = true;
        const auto cast = PhysicsSystem::ShapeCast(registry, PhysicsShape::MakeSphere(glm::vec3(1.5f, 2.0f, 0.0f), 0.4f), glm::vec3(0.0f, -3.0f, 0.0f), withTriggers);
        CHECK_MSG(cast.hit && cast.isTrigger, "a cast that meets a trigger map says it is one");
        std::vector<PhysicsSystem::OverlapHit> hits;
        PhysicsSystem::OverlapShapeHits(registry, PhysicsShape::MakeSphere(glm::vec3(1.5f, 0.3f, 0.0f), 0.4f), hits, withTriggers);
        CHECK_MSG(hits.size() == 1 && hits[0].isTrigger, "and so does an overlap");
    }
    // The maps the gather skips: switched off, with no transform, with no cells, with a collider that cannot collide, at a position that is not a number. None is hit and none is a crash.
    {
        entt::registry registry;
        const auto off = makeMap(registry, {"####"});
        Activation::SetActive(registry, off, false);
        const auto bare = registry.create();                                  // a collider and no map, no transform
        registry.emplace<TilemapColliderComponent>(bare);
        const auto noTransform = registry.create();                           // a map and a collider, no transform
        registry.emplace<TilemapComponent>(noTransform).Resize(4, 1);
        registry.get<TilemapComponent>(noTransform).Fill(TilemapComponent::MakeCell(0));
        registry.emplace<TilemapColliderComponent>(noTransform);
        const auto flat = makeMap(registry, {"####"});                         // thickness 0: not a collider
        registry.get<TilemapColliderComponent>(flat).thickness = 0.0f;
        const auto lost = makeMap(registry, {"####"});                         // at NaN
        registry.get<TransformComponent>(lost).position = glm::vec3(std::nanf(""), 0.0f, 0.0f);
        TransformSystem::UpdateWorldTransforms(registry);
        const auto hit = PhysicsSystem::Raycast(registry, glm::vec3(1.5f, 5.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f);
        CHECK_MSG(!hit.hit, "a map that is off, bare, without a place, without thickness or at NaN is not hit");
        std::vector<entt::entity> found;
        PhysicsSystem::OverlapSphere(registry, glm::vec3(1.5f, 0.0f, 0.0f), 1.0f, found);
        CHECK_MSG(found.empty(), "and not overlapped");
        Activation::SetActive(registry, off, true);
        const auto back = PhysicsSystem::Raycast(registry, glm::vec3(1.5f, 5.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f);
        CHECK_MSG(back.hit && back.entity == off, "switched on, the first of them is the one hit");
    }
}

// What the solver is asked of a map that the first cases did not ask (the statement-deletion sweep of the tile branch of PhysicsSystem.cpp): a map that is switched off, bare, without
// a place or without thickness is not in the world; S1's per-pair exception holds against a map; a kinematic map carries what stands on it; a gap is a speculative contact and not an
// event, a brake that lets the body arrive and not one that stops it mid-air; the point of a contact is where it is; a one-way component with no side is solid.
static void testWhatTheSolverIsAskedOfAMapThatTheFirstCasesDidNot() {
    // Not in the world: the ball falls through each.
    for (const int which : {0, 1, 2, 3}) {
        entt::registry registry;
        const auto map = makeMap(registry, {"####"});
        if (which == 0) Activation::SetActive(registry, map, false);
        if (which == 1) registry.remove<TilemapComponent>(map);
        if (which == 2) registry.get<TilemapColliderComponent>(map).thickness = 0.0f;
        if (which == 3) registry.remove<TransformComponent>(map);
        const auto ball = makeBall(registry, glm::vec3(1.5f, 2.0f, 0.0f), 0.4f);
        step(registry, 120);
        CHECK_MSG(at(registry, ball).y < -3.0f, "a map that is " + std::string(which == 0 ? "switched off" : which == 1 ? "bare of cells" : which == 2 ? "of no thickness" : "without a place") + " lets the ball through: y = " + std::to_string(at(registry, ball).y));
    }
    // S1's exception between one body and one map: that body falls through it and another does not.
    {
        entt::registry registry;
        const auto map = makeMap(registry, {"########"});
        const auto exempt = makeBall(registry, glm::vec3(1.5f, 2.0f, 0.0f), 0.4f);
        const auto other = makeBall(registry, glm::vec3(5.5f, 2.0f, 0.0f), 0.4f);
        CHECK(PhysicsSystem::IgnoreCollision(registry, exempt, map));
        step(registry, 120);
        CHECK_MSG(at(registry, exempt).y < -3.0f && std::fabs(at(registry, other).y - 0.4f) < 0.02f, "the ball the map was told to ignore falls through it, the other rests on it: " + std::to_string(at(registry, exempt).y) + ", " + std::to_string(at(registry, other).y));
    }
    // A kinematic map, moved along a path, carries a crate that rests on it (the map is the platform).
    {
        entt::registry registry;
        const auto map = makeMap(registry, {"###"});
        registry.emplace<RigidBodyComponent>(map).isKinematic = true;
        auto& path = registry.emplace<MovingPlatformComponent>(map);
        path.waypoints = {glm::vec3(0.0f), glm::vec3(20.0f, 0.0f, 0.0f)};
        path.speed = 2.0f;
        const auto crate = makeCrate(registry, glm::vec3(1.5f, 0.52f, 0.0f), glm::vec3(1.0f), 2.0f);
        for (int i = 0; i < 180; ++i) {
            MovingPlatformSystem::Update(registry, kStep);
            PhysicsSystem::Update(registry, kStep);
        }
        const float mapX = registry.get<TransformComponent>(map).position.x;
        CHECK_MSG(mapX > 5.0f && at(registry, crate).x > 1.5f + mapX * 0.8f && std::fabs(at(registry, crate).y - 0.5f) < 0.05f, "a crate on a map that moves is carried by it: the map is at x = " + std::to_string(mapX) + ", the crate at " + std::to_string(at(registry, crate).x));
    }
    // A gap is a speculative contact: a ball 0.3 m over the floor going down at 10 m/s is not a contact event (it has not touched) and is on the list of pairs coming together, and the
    // brake lets it ARRIVE (it keeps most of its speed for this step and does not stop in the air).
    {
        entt::registry registry;
        const auto map = makeMap(registry, {"####"});
        const auto ball = makeBall(registry, glm::vec3(1.5f, 0.7f, 0.0f), 0.4f);
        body(registry, ball).velocity = glm::vec3(0.0f, -10.0f, 0.0f);
        body(registry, ball).useGravity = false;
        std::vector<PhysicsSystem::Contact> contacts, approaching;
        PhysicsSystem::Update(registry, kStep, &contacts, &approaching);
        bool listedAsApproaching = false;
        for (const auto& pair : approaching) listedAsApproaching = listedAsApproaching || ((pair.a == map && pair.b == ball) || (pair.a == ball && pair.b == map));
        CHECK_MSG(contacts.empty() && listedAsApproaching, "a gap is no contact event and is a pair coming together: " + std::to_string(contacts.size()) + " contacts, listed " + (listedAsApproaching ? "yes" : "no"));
        // And the step ends where it ends over a static box floor (the solver lands a body that is about to touch; its velocity is the solver's, not the map's).
        entt::registry plain;
        makeStaticFloor(plain, 0.0f, 4.0f, 0.0f);
        const auto other = makeBall(plain, glm::vec3(1.5f, 0.7f, 0.0f), 0.4f);
        body(plain, other).velocity = glm::vec3(0.0f, -10.0f, 0.0f);
        body(plain, other).useGravity = false;
        std::vector<PhysicsSystem::Contact> plainContacts, plainApproaching;
        PhysicsSystem::Update(plain, kStep, &plainContacts, &plainApproaching);
        CHECK_MSG(plainContacts.empty() && plainApproaching.size() == approaching.size() && std::fabs(at(plain, other).y - at(registry, ball).y) < 1.0e-5f &&
                      std::fabs(body(plain, other).velocity.y - body(registry, ball).velocity.y) < 1.0e-4f,
                  "the same step over a floor of one box: the same place and speed (" + std::to_string(at(registry, ball).y) + ", " + std::to_string(body(registry, ball).velocity.y) + ")");
    }
    // Where a contact is: a crate on the floor at x = 1.5 of a map ten cells wide (whose own centre is at x = 5, so that the midpoint of the two centres is a place nobody touches), the
    // point of its contact with the map is under the crate and on the surface.
    {
        entt::registry registry;
        const auto map = makeMap(registry, {"##########"});
        const auto crate = makeCrate(registry, glm::vec3(1.5f, 1.0f, 0.0f));
        std::vector<PhysicsSystem::Contact> contacts;
        for (int i = 0; i < 120; ++i) { contacts.clear(); PhysicsSystem::Update(registry, kStep, &contacts); }
        bool found = false;
        for (const auto& contact : contacts) {
            if (!((contact.a == map && contact.b == crate) || (contact.a == crate && contact.b == map))) continue;
            found = true;
            CHECK_MSG(std::fabs(contact.point.x - 1.5f) < 0.6f && std::fabs(contact.point.y) < 0.1f, "the contact is at the crate's feet on the surface: (" + std::to_string(contact.point.x) + ", " + std::to_string(contact.point.y) + ")");
        }
        CHECK_MSG(found, "a resting crate reports its contact with the map");
    }
    // A one-way component with no side is no rule: the platform stays solid, and does not send the contact's arithmetic to NaN.
    {
        entt::registry registry;
        const auto floor = makeStaticFloor(registry, 0.0f, 8.0f, 0.0f);
        registry.emplace<OneWayPlatformComponent>(floor).normal = glm::vec3(0.0f);
        const auto crate = makeCrate(registry, glm::vec3(4.0f, 1.0f, 0.0f));
        step(registry, 120);
        CHECK_MSG(std::fabs(at(registry, crate).y - 0.5f) < 0.03f, "a platform whose side has no length is solid: y = " + std::to_string(at(registry, crate).y));
    }
}

// The order a hull's contacts are made in is a setting (stableContactOrder); a hull body on tiles gets it as it does on boxes. Measured, not assumed: the same hull on the same tiles with
// the setting off and on, to see whether the order changes what is kept.
// PhysicsSettings::stableContactOrder reaches CollideHullHull, where it decides the order of EQUALLY DEEP clipped points. Where that can be seen depends on the C++ library, because
// std::sort says nothing about equal elements. libstdc++'s moves them above sixteen; MSVC's keeps their order up to thirty-two of them. When EVERY depth is the same, MSVC's leaves
// them where they were at any count, and libc++ 18's up to 128 of them. A wedge's manifold never shows it, and a cylinder of 24 sides standing flat, the first shape of this case,
// showed it on libstdc++ only. So the shape is a cone of 44 sides standing on its base, tipped a thousandth of a radian about x: its base clipped against a cell's top is 44 points (more than MSVC's
// thirty-two) whose depths fall across z in exact pairs (a vertex and its mirror in x share a z), so there are ties and there are unequal depths, and which four points the solver is
// handed, and in what order, differs with the setting on all three libraries, from the first tick.
// What is compared is the POSE tick by tick (its bits), not StateHash, which folds the setting itself in and differs whether or not the setting reached anything (the review pass: the
// first version of this case compared hashes and could not fail: deleting the line of the solver that passes the setting to the tile branch left it green).
constexpr int kConeSides = 44;

static std::string coneObj() {
    // Round the y axis, one unit tall, built here: 44 points on a circle of 0.45 at the bottom and the apex at the top (the hull is made from the points). Every coordinate is taken from
    // the first quarter turn and its sign, so that mirrored points are the same numbers to the bit.
    const auto sine = [](int i) {
        const int half = i % (kConeSides / 2);
        const int quarter = half <= kConeSides / 4 ? half : kConeSides / 2 - half;
        const double value = 0.45 * std::sin(glm::two_pi<double>() * quarter / kConeSides);
        return i < kConeSides / 2 ? value : -value;
    };
    std::string obj;
    char line[160];
    for (int i = 0; i < kConeSides; ++i) {
        std::snprintf(line, sizeof line, "v %.6f -0.5 %.6f\n", sine((i + kConeSides / 4) % kConeSides), sine(i));
        obj += line;
    }
    obj += "v 0 0.5 0\n";
    for (int i = 1; i + 1 < kConeSides; ++i) {
        std::snprintf(line, sizeof line, "f 1 %d %d\n", 1 + i, 2 + i);
        obj += line;
    }
    for (int i = 0; i < kConeSides; ++i) {
        std::snprintf(line, sizeof line, "f %d %d %d\n", 1 + i, kConeSides + 1, 1 + (i + 1) % kConeSides);
        obj += line;
    }
    return obj;
}

static bool poseTrailsDiffer(bool tiles, int* firstTick) {
    const ScratchObj cone("cone", coneObj());
    std::vector<uint64_t> trails[2];
    for (int on = 0; on < 2; ++on) {
        entt::registry registry;
        PhysicsSettings settings;
        settings.stableContactOrder = on != 0;
        registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
        if (tiles) makeMap(registry, {"########"});
        else makeStaticFloor(registry, 0.0f, 8.0f, 0.0f);
        // Standing on its base a centimetre into the floor, tipped about x only: the turn leaves x out of a point's height, so the pairs that share a z stay tied to the bit, and it is
        // small enough that every point of the base is within the manifold.
        const auto hull = makeHull(registry, glm::vec3(3.5f, 0.49f, 0.0f), "", glm::vec3(1.0f), 2.0f, cone.path.string(), glm::vec3(-0.001f, 0.0f, 0.0f));
        for (int tick = 0; tick < 120; ++tick) {
            step(registry, 1);
            const auto& transform = registry.get<TransformComponent>(hull);
            uint64_t digest = 1469598103934665603ull;
            for (const float value : {transform.position.x, transform.position.y, transform.position.z, transform.rotation.x, transform.rotation.y, transform.rotation.z}) {
                uint32_t bits = 0;
                std::memcpy(&bits, &value, sizeof bits);
                digest = (digest ^ bits) * 1099511628211ull;
            }
            trails[on].push_back(digest);
        }
    }
    if (firstTick != nullptr) {
        *firstTick = -1;
        for (size_t i = 0; i < trails[0].size() && *firstTick < 0; ++i) {
            if (trails[0][i] != trails[1][i]) *firstTick = static_cast<int>(i);
        }
    }
    return trails[0] != trails[1];
}

static void testTheStableContactOrderReachesAHullOnATileMap() {
    // The control: over one static box the setting changes the cone's trajectory, which is what shows the case is sensitive to it at all.
    int boxTick = -1, tileTick = -1;
    const bool overBox = poseTrailsDiffer(false, &boxTick);
    CHECK_MSG(overBox, "the control: a 44-sided cone standing on a static box takes another path when the contact order is stable");
    // Over tiles it must too: the setting REACHED the hull's contacts in the tile branch.
    const bool overTiles = poseTrailsDiffer(true, &tileTick);
    std::printf("stableContactOrder on a cone of 44 sides: the pose trails first differ at tick %d over one box and at tick %d over tiles\n", boxTick, tileTick);
    CHECK_MSG(overTiles, "and over tiles the same setting changes it too: the tile branch hands CollideHullHull the setting (tick " + std::to_string(tileTick) + ")");
}

// What the first tile tests did not hold (the mutants of docs/planning/2026-12-06-s35-mutants): a map's queries carry the map's SCALE and ROTATION (a ray's normal, a point's cell), a map is
// one collider to the filters of a query (its layer, its trigger flag, its ignore), and a scaled map is where it is to the broadphase far from its origin (a box of half the map's size
// would pair only the near end).
static void testTheQueriesCarryTheMapsFrameAndHonourTheFilters() {
    // A strip of four cells scaled to 2 (8 m long, cells 2 m) at the origin: the far end is at x = 7.
    {
        entt::registry registry;
        MapOptions options;
        options.scale = 2.0f;
        const auto map = makeMap(registry, {"####"}, options);
        const auto ball = makeBall(registry, glm::vec3(7.0f, 1.0f, 0.0f), 0.3f);
        step(registry, 180);
        CHECK_MSG(at(registry, ball).y > 0.27f && at(registry, ball).y < 0.33f, "a ball at the FAR end of a map scaled by 2 rests on it: y = " + std::to_string(at(registry, ball).y));
        std::vector<entt::entity> found;
        PhysicsSystem::OverlapPoint(registry, glm::vec3(7.0f, -1.0f, 0.0f), found, QueryFilter{});
        CHECK_MSG(found.size() == 1 && found[0] == map, "a point in the far cell of a map scaled by 2 is inside it");
        found.clear();
        PhysicsSystem::OverlapPoint(registry, glm::vec3(9.0f, -1.0f, 0.0f), found, QueryFilter{});
        CHECK_MSG(found.empty(), "and one past its end is not");
        const auto ray = PhysicsSystem::Raycast(registry, glm::vec3(7.0f, 5.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f, QueryFilter{.ignore = ball});
        CHECK(ray.hit && ray.entity == map);
        CHECK_CLOSE(ray.distance, 5.0f, 1.0e-4f);
    }
    // A map turned a quarter turn about z: the normal of a ray's hit is the turned one (local up is the world's -x).
    {
        entt::registry registry;
        MapOptions options;
        options.rotation = glm::vec3(0.0f, 0.0f, glm::half_pi<float>());
        options.position = glm::vec3(10.0f, 5.0f, 0.0f);
        makeMap(registry, {"####"}, options);
        const auto hit = PhysicsSystem::Raycast(registry, glm::vec3(8.0f, 5.5f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 100.0f);
        CHECK(hit.hit);
        CHECK_CLOSE(hit.distance, 2.0f, 1.0e-3f);
        CHECK_CLOSE(hit.normal.x, -1.0f, 1.0e-4f);
        CHECK_CLOSE(hit.normal.y, 0.0f, 1.0e-4f);
    }
    // The filters: the layer mask of the query, a trigger map, the ignore.
    {
        entt::registry registry;
        const auto map = makeMap(registry, {"####"});
        registry.get<TilemapColliderComponent>(map).layer = 4u;
        const glm::vec3 from(1.5f, 5.0f, 0.0f), down(0.0f, -1.0f, 0.0f);
        QueryFilter filter;
        filter.layerMask = 2u;
        CHECK_MSG(!PhysicsSystem::Raycast(registry, from, down, 100.0f, filter).hit, "a ray that asks for another layer does not see the map");
        filter.layerMask = 4u;
        CHECK_MSG(PhysicsSystem::Raycast(registry, from, down, 100.0f, filter).hit, "and one that asks for its layer does");
        filter.ignore = map;
        CHECK_MSG(!PhysicsSystem::Raycast(registry, from, down, 100.0f, filter).hit, "unless it ignores the map itself");
        std::vector<entt::entity> found;
        PhysicsSystem::OverlapPoint(registry, glm::vec3(1.5f, -0.5f, 0.0f), found, filter);
        CHECK_MSG(found.empty(), "a point query honours the ignore too");
        registry.get<TilemapColliderComponent>(map).isTrigger = true;
        QueryFilter plain;
        CHECK_MSG(!PhysicsSystem::Raycast(registry, from, down, 100.0f, plain).hit, "a trigger map is not seen by a filter that leaves triggers out");
        plain.includeTriggers = true;
        CHECK_MSG(PhysicsSystem::Raycast(registry, from, down, 100.0f, plain).hit, "and is by one that asks for them");
    }
}

// A ray through the exact corner of four cells reaches the corner's two neighbours in a fixed order: the one across the VERTICAL boundary first (TileGrid::Raycast's tie rule, which
// ARCHITECTURE.md 7q states), so a solid cell to the right of the corner is hit there and one below it, which the ray only touches at the same point, is passed. That is asymmetric and
// it is a rule, not a promise of fairness: what is held is that the answer is the same every time and is the one written down (a mutant that took the other boundary first reads as a
// miss and a hit swapped).
static void testARayThroughACellCornerTakesTheTieTheWayItIsDocumented() {
    const float d = 1.0f / kRoot2;   // (d, -d): the same float for both, so the two boundaries are crossed at exactly the same distance
    {
        entt::registry registry;
        makeMap(registry, {".#", ".."});   // solid right of the corner at (1, -1)
        const auto hit = PhysicsSystem::Raycast(registry, glm::vec3(0.5f, -0.5f, 0.0f), glm::vec3(d, -d, 0.0f), 100.0f);
        CHECK_MSG(hit.hit, "the cell across the vertical boundary is visited at the corner and the ray touches it there");
        CHECK_CLOSE(hit.distance, 0.70711f, 1.0e-4f);
        CHECK_CLOSE(hit.normal.x, -1.0f, 1.0e-4f);
    }
    {
        entt::registry registry;
        makeMap(registry, {"..", "#."});   // solid below the corner
        const auto hit = PhysicsSystem::Raycast(registry, glm::vec3(0.5f, -0.5f, 0.0f), glm::vec3(d, -d, 0.0f), 100.0f);
        CHECK_MSG(!hit.hit, "the cell across the horizontal boundary is not (the ray leaves the corner into the diagonal cell)");
    }
}

static void testQueriesSeeTheGrid() {
    entt::registry registry;
    const auto floor = makeMap(registry, {"##.##"});
    const auto slope = makeMap(registry, {"/"}, {.position = glm::vec3(20.0f, 0.0f, 0.0f)});

    // A ray down onto a cell's top: the exact distance, the normal straight up, the map's entity.
    const auto hit = PhysicsSystem::Raycast(registry, glm::vec3(1.5f, 5.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f);
    CHECK(hit.hit && hit.entity == floor);
    CHECK_CLOSE(hit.distance, 5.0f, 1.0e-4f);
    CHECK_CLOSE(hit.normal.y, 1.0f, 1.0e-5f);
    // Over the empty cell: nothing below it.
    CHECK(!PhysicsSystem::Raycast(registry, glm::vec3(2.5f, 5.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f).hit);
    // Along the floor, level with the cells: the wall of the first cell at its far edge, from the side; the gap is crossed and the next cell's face is hit.
    const auto side = PhysicsSystem::Raycast(registry, glm::vec3(-3.0f, -0.5f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 100.0f);
    CHECK(side.hit);
    CHECK_CLOSE(side.distance, 3.0f, 1.0e-4f);
    CHECK_CLOSE(side.normal.x, -1.0f, 1.0e-5f);
    // The same ray from the middle of the gap going right meets the next cell's near face.
    const auto fromGap = PhysicsSystem::Raycast(registry, glm::vec3(2.5f, -0.5f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 100.0f);
    CHECK(fromGap.hit);
    CHECK_CLOSE(fromGap.distance, 0.5f, 1.0e-4f);

    // A slope is hit at its hypotenuse: at x = 0.5 over the cell (20, 0) the surface is at y = -0.5, with the normal up and to the left.
    const auto onSlope = PhysicsSystem::Raycast(registry, glm::vec3(20.5f, 5.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f);
    CHECK(onSlope.hit && onSlope.entity == slope);
    CHECK_CLOSE(onSlope.distance, 5.5f, 1.0e-4f);
    CHECK_CLOSE(onSlope.normal.x, -1.0f / kRoot2, 1.0e-4f);
    CHECK_CLOSE(onSlope.normal.y, 1.0f / kRoot2, 1.0e-4f);
    // The high side of the cell is its vertical leg: from the right the ray hits the wall.
    const auto leg = PhysicsSystem::Raycast(registry, glm::vec3(25.0f, -0.5f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f), 100.0f);
    CHECK(leg.hit);
    CHECK_CLOSE(leg.distance, 4.0f, 1.0e-4f);
    CHECK_CLOSE(leg.normal.x, 1.0f, 1.0e-5f);
    // And below the hypotenuse, in the empty half of the cell, a ray from the left passes: it enters the cell under the line and meets the slope face from below.
    const auto fromLeft = PhysicsSystem::Raycast(registry, glm::vec3(18.0f, -0.9f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 100.0f);
    CHECK(fromLeft.hit);
    CHECK_CLOSE(fromLeft.distance, 2.0f + 0.1f, 1.0e-4f);

    // OverlapSphere reports the map only when a solid cell is within range.
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapSphere(registry, glm::vec3(0.5f, 0.4f, 0.0f), 0.5f, found);
    CHECK_MSG(found.size() == 1 && found[0] == floor, "a sphere that dips 0.1 into a cell reports the map");
    found.clear();
    PhysicsSystem::OverlapSphere(registry, glm::vec3(0.5f, 0.6f, 0.0f), 0.5f, found);
    CHECK_MSG(found.empty(), "a sphere 0.1 above it does not");
    found.clear();
    PhysicsSystem::OverlapSphere(registry, glm::vec3(2.5f, 0.2f, 0.0f), 0.45f, found);
    CHECK_MSG(found.empty(), "nor one over the empty cell, clear of its neighbours");
    found.clear();
    PhysicsSystem::OverlapSphere(registry, glm::vec3(2.5f, 0.2f, 0.0f), 0.6f, found);
    CHECK_MSG(found.size() == 1, "which a bigger sphere reaches the neighbours with");

    // IsGrounded: on a cell's top, and not beside a gap.
    CHECK(PhysicsSystem::IsGrounded(registry, glm::vec3(1.5f, 0.05f, 0.0f), 0.15f));
    CHECK(!PhysicsSystem::IsGrounded(registry, glm::vec3(2.5f, 0.05f, 0.0f), 0.15f));
    // The overlap of a shape (S3) and a point.
    std::vector<PhysicsSystem::OverlapHit> hits;
    PhysicsSystem::OverlapShapeHits(registry, PhysicsShape::MakeSphere(glm::vec3(0.5f, 0.4f, 0.0f), 0.5f), hits, QueryFilter{});
    CHECK(hits.size() == 1);
    if (!hits.empty()) {
        CHECK_CLOSE(hits[0].normal.y, 1.0f, 1.0e-4f);
        CHECK_CLOSE(hits[0].depth, 0.1f, 1.0e-3f);
        CHECK_MSG(hits[0].part == 0u, "the part is the cell: row * width + column");
    }
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(1.5f, -0.5f, 0.0f), found, QueryFilter{});
    CHECK(found.size() == 1);
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(2.5f, -0.5f, 0.0f), found, QueryFilter{});
    CHECK(found.empty());
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(20.75f, -0.25f, 0.0f), found, QueryFilter{});   // inside the slope's solid half
    CHECK(found.size() == 1);
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(20.25f, -0.25f, 0.0f), found, QueryFilter{});   // above the hypotenuse: the empty half
    CHECK(found.empty());
}

static void testAShapeCastSeesTheGridAndNotItsSeams() {
    entt::registry registry;
    const auto floor = makeMap(registry, {"########"});
    // A ball 0.3 across resting on the floor, cast along it: it never meets a seam. Cast down from above: it lands on the top at the exact fraction.
    const PhysicsShape ball = PhysicsShape::MakeSphere(glm::vec3(1.5f, 0.3f, 0.0f), 0.3f);
    const ShapeCastHit along = PhysicsSystem::ShapeCast(registry, ball, glm::vec3(5.0f, 0.0f, 0.0f), QueryFilter{});
    CHECK_MSG(!along.hit, "a ball resting on a floor of tiles and cast along it meets no seam");
    const PhysicsShape box = PhysicsShape::MakeBox(glm::vec3(1.5f, 0.5f, 0.0f), glm::mat3(1.0f), glm::vec3(0.5f));
    const ShapeCastHit alongBox = PhysicsSystem::ShapeCast(registry, box, glm::vec3(5.0f, 0.0f, 0.0f), QueryFilter{});
    CHECK_MSG(!alongBox.hit, "nor does a box");
    const ShapeCastHit boxDown = PhysicsSystem::ShapeCast(registry, PhysicsShape::MakeBox(glm::vec3(1.0f, 3.0f, 0.0f), glm::mat3(1.0f), glm::vec3(0.5f)), glm::vec3(0.0f, -4.0f, 0.0f), QueryFilter{});
    CHECK(boxDown.hit && boxDown.entity == floor);
    CHECK_CLOSE(boxDown.distance, 2.5f, 1.0e-3f);
    CHECK_CLOSE(boxDown.normal.y, 1.0f, 1.0e-4f);
    CHECK_MSG(boxDown.part == 0u || boxDown.part == 1u, "the cell it landed on is named: " + std::to_string(boxDown.part));
    const ShapeCastHit down = PhysicsSystem::ShapeCast(registry, PhysicsShape::MakeSphere(glm::vec3(3.5f, 3.0f, 0.0f), 0.3f), glm::vec3(0.0f, -5.0f, 0.0f), QueryFilter{});
    CHECK(down.hit && down.entity == floor);
    CHECK_CLOSE(down.distance, 2.7f, 1.0e-3f);
    CHECK_MSG(down.part == 3u, "the cell under it, row 0 column 3: " + std::to_string(down.part));

    // A wall at the end of the run: the cast meets its near face, not a seam on the way.
    entt::registry walled;
    makeMap(walled, {".......#", "########"});
    const ShapeCastHit wall = PhysicsSystem::ShapeCast(walled, PhysicsShape::MakeBox(glm::vec3(1.5f, 0.5f, 0.0f), glm::mat3(1.0f), glm::vec3(0.5f)), glm::vec3(10.0f, 0.0f, 0.0f), QueryFilter{});
    CHECK(wall.hit);
    CHECK_CLOSE(wall.distance, 7.0f - 2.0f, 1.0e-3f);
    CHECK_CLOSE(wall.normal.x, -1.0f, 1.0e-4f);
}

// The hook for ONE CELL of a map (ShapeCastOptions::acceptPart): a cast reports the nearest cell of a map, and a cell the hook refuses is left out and the map is cast again.
namespace {
struct PartHook {
    const TilemapComponent* map{nullptr};
    int asked{0};
    int acceptAsked{0};
    bool refuseOneWay{true};
};
bool refuseOneWayCells(void* user, const ShapeCastHit& candidate) {
    auto* hook = static_cast<PartHook*>(user);
    ++hook->asked;
    if (!hook->refuseOneWay || candidate.part == kNoPart) return true;
    const uint32_t column = candidate.part % hook->map->width;
    const uint32_t row = candidate.part / hook->map->width;
    return !TilemapComponent::IsEmpty(hook->map->At(column, row)) && TilemapComponent::AtlasIndex(hook->map->At(column, row)) != 1u;   // index 1 is the table's OneWayTop
}
bool countAccepted(void* user, const ShapeCastHit&) {
    ++static_cast<PartHook*>(user)->acceptAsked;
    return true;
}
} // namespace

static void testARefusedCellOfAMapIsLeftOutAndTheCellsBehindItAreStillHit() {
    // One column: a one-way row on top of a solid row, on top of a one-way row, on a solid floor. Cast down from above the column.
    entt::registry registry;
    const auto map = makeMap(registry, {"=", "#", "=", "#"}, MapOptions{.position = glm::vec3(0.0f, 4.0f, 0.0f)});   // the tops are at y = 4, 3, 2, 1 (and the slabs' tops with them)
    const PhysicsShape ball = PhysicsShape::MakeSphere(glm::vec3(0.5f, 8.0f, 0.0f), 0.2f);
    const glm::vec3 motion(0.0f, -10.0f, 0.0f);
    PartHook hook;
    hook.map = &registry.get<TilemapComponent>(map);
    ShapeCastOptions options;
    options.acceptPart = &refuseOneWayCells;
    options.acceptUser = &hook;

    // No hook for a part: the nearest cell is the top slab, y = 4 (the ball's bottom at 7.8 meets it after 3.8).
    const ShapeCastHit plain = PhysicsSystem::ShapeCast(registry, ball, motion, QueryFilter{});
    CHECK_MSG(plain.hit && plain.part == 0u && std::fabs(plain.distance - 3.8f) < 2.0e-3f, "without the hook the nearest cell is the top one-way slab: part " + std::to_string(plain.part) + " at " + std::to_string(plain.distance));

    // The hook refuses a one-way cell: the first solid cell below it is the map's hit (row 1, whose top is y = 3), and the hook was asked about the slab and then the solid cell.
    const ShapeCastHit past = PhysicsSystem::ShapeCast(registry, ball, motion, QueryFilter{}, options);
    CHECK_MSG(past.hit && past.entity == map && past.part == 1u, "with the hook the one-way slab is passed and the solid cell below it is hit: part " + std::to_string(past.part));
    CHECK_MSG(std::fabs(past.distance - 4.8f) < 2.0e-3f, "at its own distance: " + std::to_string(past.distance));
    CHECK_MSG(hook.asked == 2, "the hook was asked about the slab and about the cell it went on to: " + std::to_string(hook.asked));

    // `accept` is asked about the map's winner only, after the hook has chosen it.
    hook.asked = 0;
    ShapeCastOptions both = options;
    both.accept = &countAccepted;
    const ShapeCastHit again = PhysicsSystem::ShapeCast(registry, ball, motion, QueryFilter{}, both);
    CHECK_MSG(again.part == 1u && hook.acceptAsked == 1 && hook.asked == 2, "accept sees the winner once: asked " + std::to_string(hook.acceptAsked) + ", the part hook " + std::to_string(hook.asked));

    // A hook that refuses nothing leaves the cast as it was; and a column of nothing but refused cells has no hit.
    hook.refuseOneWay = false;
    const ShapeCastHit unrefused = PhysicsSystem::ShapeCast(registry, ball, motion, QueryFilter{}, options);
    CHECK_MSG(unrefused.part == plain.part && unrefused.distance == plain.distance, "a hook that refuses nothing is no hook");
    entt::registry onlySlabs;
    const auto slabs = makeMap(onlySlabs, {"=", "."}, MapOptions{.position = glm::vec3(0.0f, 2.0f, 0.0f)});
    PartHook slabHook;
    slabHook.map = &onlySlabs.get<TilemapComponent>(slabs);
    ShapeCastOptions slabOptions;
    slabOptions.acceptPart = &refuseOneWayCells;
    slabOptions.acceptUser = &slabHook;
    CHECK_MSG(!PhysicsSystem::ShapeCast(onlySlabs, ball, motion, QueryFilter{}, slabOptions).hit, "a map whose only cell is refused has no hit");

    // The refusals are bounded: seventeen one-way cells in a row along the cast, each refused in turn, and the map is given up (it reports nothing), as the options say.
    entt::registry many;
    std::vector<std::string> rows(ShapeCastOptions::kMaxRefusedParts + 1, "=");
    rows.push_back("#");
    const auto tall = makeMap(many, rows, MapOptions{.position = glm::vec3(0.0f, static_cast<float>(rows.size()), 0.0f)});
    PartHook manyHook;
    manyHook.map = &many.get<TilemapComponent>(tall);
    ShapeCastOptions manyOptions;
    manyOptions.acceptPart = &refuseOneWayCells;
    manyOptions.acceptUser = &manyHook;
    const PhysicsShape high = PhysicsShape::MakeSphere(glm::vec3(0.5f, static_cast<float>(rows.size()) + 4.0f, 0.0f), 0.2f);
    const ShapeCastHit given = PhysicsSystem::ShapeCast(many, high, glm::vec3(0.0f, -40.0f, 0.0f), QueryFilter{}, manyOptions);
    CHECK_MSG(!given.hit && manyHook.asked == ShapeCastOptions::kMaxRefusedParts + 1, "after sixteen refused cells the map is given up, with no hit: " + std::to_string(manyHook.asked) + " asked, hit " + (given.hit ? "yes" : "no"));
    // One fewer refused cell is within the bound, and the solid row under them all is the hit.
    entt::registry fewer;
    std::vector<std::string> fewRows(ShapeCastOptions::kMaxRefusedParts, "=");
    fewRows.push_back("#");
    const auto some = makeMap(fewer, fewRows, MapOptions{.position = glm::vec3(0.0f, static_cast<float>(fewRows.size()), 0.0f)});
    PartHook fewHook;
    fewHook.map = &fewer.get<TilemapComponent>(some);
    ShapeCastOptions fewOptions;
    fewOptions.acceptPart = &refuseOneWayCells;
    fewOptions.acceptUser = &fewHook;
    const ShapeCastHit found = PhysicsSystem::ShapeCast(fewer, PhysicsShape::MakeSphere(glm::vec3(0.5f, static_cast<float>(fewRows.size()) + 4.0f, 0.0f), 0.2f), glm::vec3(0.0f, -40.0f, 0.0f), QueryFilter{}, fewOptions);
    CHECK_MSG(found.hit && found.part == ShapeCastOptions::kMaxRefusedParts, "sixteen refused cells are within the bound, and the solid row below them is hit: part " + std::to_string(found.part));
}

static void testATriggerLayerReportsAndLayersFilter() {
    // A trigger map reports a contact and does not resolve it: the ball falls through and the map is in its contact list.
    {
        entt::registry registry;
        const auto map = makeMap(registry, {"####"});
        registry.get<TilemapColliderComponent>(map).isTrigger = true;
        const auto ball = makeBall(registry, glm::vec3(1.5f, 2.0f, 0.0f), 0.4f);
        bool reported = false;
        for (int i = 0; i < 120; ++i) {
            std::vector<PhysicsSystem::Contact> contacts;
            step(registry, 1, &contacts);
            for (const auto& contact : contacts) reported = reported || ((contact.a == map || contact.b == map) && contact.isTrigger);
        }
        CHECK_MSG(reported, "a trigger map reports the ball that falls through it");
        CHECK_MSG(at(registry, ball).y < -5.0f, "and does not hold it");
    }
    // Layers filter both ways.
    for (const int which : {0, 1, 2}) {
        entt::registry registry;
        const auto map = makeMap(registry, {"####"});
        const auto ball = makeBall(registry, glm::vec3(1.5f, 2.0f, 0.0f), 0.4f);
        auto& collider = registry.get<SphereColliderComponent>(ball);
        if (which == 1) {
            registry.get<TilemapColliderComponent>(map).layer = 4u;
            collider.collidesWith = ~4u;     // the ball does not collide with the map's layer
        } else if (which == 2) {
            registry.get<TilemapColliderComponent>(map).collidesWith = ~CollisionLayer::kDefault;   // the map does not collide with the ball's layer
        }
        step(registry, 120);
        if (which == 0) CHECK_CLOSE(at(registry, ball).y, 0.4f, 0.02f);
        else CHECK_MSG(at(registry, ball).y < -5.0f, "a mask on one side of the pair lets the ball through (" + std::to_string(which) + ")");
    }
    // A kinematic body against the map: a TRIGGER map is reported (S1's rule: a trigger and a body that something moves are a pair), a solid one is not (the
    // pair is dropped: two immovable things).
    for (const bool trigger : {true, false}) {
        entt::registry registry;
        const auto map = makeMap(registry, {"####"});
        registry.get<TilemapColliderComponent>(map).isTrigger = trigger;
        const auto mover = registry.create();
        registry.emplace<TransformComponent>(mover).position = glm::vec3(1.5f, 0.2f, 0.0f);
        registry.emplace<RigidBodyComponent>(mover).isKinematic = true;
        registry.emplace<BoxColliderComponent>(mover);
        std::vector<PhysicsSystem::Contact> contacts;
        step(registry, 3, &contacts);
        bool seen = false;
        for (const auto& contact : contacts) seen = seen || contact.a == map || contact.b == map;
        CHECK_MSG(seen == trigger, std::string("a kinematic body overlapping a ") + (trigger ? "trigger" : "solid") + " map is " + (trigger ? "reported" : "not reported"));
    }
}

// ---- ONE-WAY ---------------------------------------------------------------------------------------------------------------------------------------

static void testTheOneWayPredicate() {
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    // The solver's half: a landing is accepted, a rise is not, a side or an underside is not, and a body that began the step inside is not.
    CHECK(OneWay::AcceptsContact(up, up, glm::vec3(0.0f, -3.0f, 0.0f), 0.001f, kStep, 0.03f));
    CHECK(OneWay::AcceptsContact(up, up, glm::vec3(0.0f, -0.16f, 0.0f), 0.0057f, kStep, 0.03f));       // at rest on it (gravity's step)
    CHECK(OneWay::AcceptsContact(up, up, glm::vec3(2.0f, 0.0f, 0.0f), -0.01f, kStep, 0.03f));          // walking above it, a speculative gap
    CHECK(!OneWay::AcceptsContact(up, up, glm::vec3(0.0f, 5.0f, 0.0f), 0.001f, kStep, 0.03f));         // rising through it
    CHECK(!OneWay::AcceptsContact(up, -up, glm::vec3(0.0f, 5.0f, 0.0f), 0.1f, kStep, 0.03f));          // its underside
    CHECK(!OneWay::AcceptsContact(up, glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(-3.0f, 0.0f, 0.0f), 0.1f, kStep, 0.03f));   // a side
    CHECK(!OneWay::AcceptsContact(up, up, glm::vec3(0.0f, -1.0f, 0.0f), 0.4f, kStep, 0.03f));          // began the step 0.38 inside it, falling
    CHECK(OneWay::AcceptsContact(up, up, glm::vec3(0.0f, -1.0f, 0.0f), 0.04f, kStep, 0.03f));          // 0.04 now, 0.023 at the start of the step: still standing on it
    // A platform that is not facing up: its own normal.
    const glm::vec3 right(1.0f, 0.0f, 0.0f);
    CHECK(OneWay::AcceptsContact(right, right, glm::vec3(-2.0f, 0.0f, 0.0f), 0.001f, kStep, 0.03f));
    CHECK(!OneWay::AcceptsContact(right, up, glm::vec3(-2.0f, 0.0f, 0.0f), 0.001f, kStep, 0.03f));

    // The controller's half: the card's three conditions and the facing test it left out.
    CHECK(OneWay::AcceptsCast(up, up, glm::vec3(0.0f, -1.0f, 0.0f), false, false));      // coming down onto it
    CHECK(!OneWay::AcceptsCast(up, up, glm::vec3(0.0f, 1.0f, 0.0f), false, false));      // motion . normal >= 0
    CHECK(!OneWay::AcceptsCast(up, up, glm::vec3(1.0f, 0.0f, 0.0f), false, false));      // along it
    CHECK(!OneWay::AcceptsCast(up, up, glm::vec3(0.0f, -1.0f, 0.0f), true, false));      // the cast started overlapping
    CHECK(!OneWay::AcceptsCast(up, up, glm::vec3(0.0f, -1.0f, 0.0f), false, true));      // dropThrough
    CHECK_MSG(!OneWay::AcceptsCast(up, -up, glm::vec3(0.0f, 1.0f, 0.0f), false, false), "a character jumping up from below is not stopped by the underside");
}

// A one-way surface in each of its two forms: a OneWayTop row of tiles, and a static box with a OneWayPlatformComponent. Both have their top at y = 0.
static entt::entity makeOneWay(entt::registry& registry, bool tiles) {
    if (tiles) return makeMap(registry, {"========"});
    const entt::entity entity = makeStaticFloor(registry, 0.0f, 8.0f, 0.0f);
    registry.emplace<OneWayPlatformComponent>(entity);
    return entity;
}

static void testAnOneWayTileBlocksFromAboveAndNotFromBelow() {
    for (const bool tiles : {true, false}) {
        const std::string which = tiles ? " (a OneWayTop tile)" : " (a OneWayPlatformComponent)";
        // A crate falling onto it lands: its bottom at the top of the surface.
        {
            entt::registry registry;
            makeOneWay(registry, tiles);
            const auto crate = makeCrate(registry, glm::vec3(3.5f, 4.0f, 0.0f));
            step(registry, 240);
            CHECK_MSG(at(registry, crate).y > 0.45f && at(registry, crate).y < 0.52f, "a crate falling onto a one-way platform lands on it: y = " + std::to_string(at(registry, crate).y) + which);
        }
        // Rising through it from below at 12 m/s: it passes, comes back down and lands.
        {
            entt::registry registry;
            makeOneWay(registry, tiles);
            const auto crate = makeCrate(registry, glm::vec3(3.5f, -4.0f, 0.0f));
            body(registry, crate).velocity = glm::vec3(0.0f, 12.0f, 0.0f);
            float highest = -100.0f;
            for (int i = 0; i < 90; ++i) {
                step(registry, 1);
                highest = std::max(highest, at(registry, crate).y);
            }
            CHECK_MSG(highest > 2.0f, "a crate thrown up from below passes through a one-way platform: highest y = " + std::to_string(highest) + which);
            step(registry, 300);
            CHECK_MSG(at(registry, crate).y > 0.45f && at(registry, crate).y < 0.52f, "and then lands on it: y = " + std::to_string(at(registry, crate).y) + which);
        }
        // Inside it, moving down: not ejected upward, it falls out of the far side.
        {
            entt::registry registry;
            makeOneWay(registry, tiles);
            const auto crate = makeCrate(registry, glm::vec3(3.5f, 0.3f, 0.0f));   // its bottom 0.2 below the surface
            body(registry, crate).velocity = glm::vec3(0.0f, -1.0f, 0.0f);
            float highest = -100.0f;
            for (int i = 0; i < 90; ++i) {
                step(registry, 1);
                highest = std::max(highest, at(registry, crate).y);
            }
            CHECK_MSG(highest < 0.3f + 0.01f, "a body inside a one-way platform and moving down is not thrown up: highest y = " + std::to_string(highest) + which);
            CHECK_MSG(at(registry, crate).y < -3.0f, "it falls out of the underside: y = " + std::to_string(at(registry, crate).y) + which);
        }
        // A body that walks onto it from the side is not stopped by its edge.
        {
            entt::registry registry;
            makeOneWay(registry, tiles);
            const auto crate = makeCrate(registry, glm::vec3(-2.0f, 0.5f, 0.0f), glm::vec3(1.0f), 0.0f);
            body(registry, crate).freezeRotation = true;
            step(registry, 20);
            body(registry, crate).velocity = glm::vec3(3.0f, 0.0f, 0.0f);
            step(registry, 120);
            CHECK_MSG(at(registry, crate).x > 3.0f, "a body moving along the ground onto a one-way platform's edge is not stopped by it: x = " + std::to_string(at(registry, crate).x) + which);
        }
    }

    // A stack of three crates on a one-way platform rests on it (the embed limit is not the solver's slop: a loaded stack sinks deeper), whichever form it takes.
    for (const bool tiles : {true, false}) {
        entt::registry registry;
        makeOneWay(registry, tiles);
        for (int i = 0; i < 3; ++i) makeCrate(registry, glm::vec3(3.5f, 0.52f + 1.02f * static_cast<float>(i), 0.0f));
        step(registry, 300);
        float lowest = 100.0f;
        for (auto entity : registry.view<RigidBodyComponent>()) lowest = std::min(lowest, at(registry, entity).y);
        CHECK_MSG(lowest > 0.45f, std::string("a stack of three crates stays on a one-way platform") + (tiles ? " (tiles)" : " (a component)") + ": lowest y = " + std::to_string(lowest));
    }

    // A one-way TRIGGER reports what rises through it from below as well as what falls onto it: which side a mover came from is no part of a rule that resolves nothing.
    {
        entt::registry registry;
        const entt::entity zone = makeStaticFloor(registry, 0.0f, 8.0f, 0.0f);
        registry.emplace<OneWayPlatformComponent>(zone);
        // (the floor box is solid: make it a trigger)
        registry.get<BoxColliderComponent>(zone).isTrigger = true;
        const auto rising = makeCrate(registry, glm::vec3(3.5f, -3.0f, 0.0f));
        body(registry, rising).velocity = glm::vec3(0.0f, 9.0f, 0.0f);
        body(registry, rising).useGravity = false;
        bool reported = false;
        for (int i = 0; i < 60; ++i) {
            std::vector<PhysicsSystem::Contact> contacts;
            step(registry, 1, &contacts);
            for (const auto& contact : contacts) reported = reported || ((contact.a == zone || contact.b == zone) && contact.isTrigger);
        }
        CHECK_MSG(reported, "a crate rising through a one-way trigger from below is reported by it");
    }

    // A one-way platform tipped over (its normal is a local direction carried by the entity's rotation): turned 90 degrees about z its surface faces -x, and a
    // ball coming from the -x side stands on it while one from the +x side passes.
    {
        entt::registry registry;
        const entt::entity wall = makeStaticFloor(registry, -4.0f, 4.0f, 0.0f);
        registry.get<TransformComponent>(wall).rotation = glm::vec3(0.0f, 0.0f, glm::half_pi<float>());
        registry.get<TransformComponent>(wall).position = glm::vec3(10.0f, 0.0f, 0.0f);
        registry.emplace<OneWayPlatformComponent>(wall).normal = glm::vec3(0.0f, 1.0f, 0.0f);    // local up is the world's -x
        const auto fromTheFace = makeBall(registry, glm::vec3(8.0f, 0.0f, 0.0f), 0.3f);
        body(registry, fromTheFace).useGravity = false;
        body(registry, fromTheFace).velocity = glm::vec3(3.0f, 0.0f, 0.0f);
        const auto fromBehind = makeBall(registry, glm::vec3(12.0f, 2.0f, 0.0f), 0.3f);
        body(registry, fromBehind).useGravity = false;
        body(registry, fromBehind).velocity = glm::vec3(-3.0f, 0.0f, 0.0f);
        step(registry, 120);
        CHECK_MSG(at(registry, fromTheFace).x < 10.0f, "a one-way platform turned on its side holds a ball that comes at its face: x = " + std::to_string(at(registry, fromTheFace).x));
        CHECK_MSG(at(registry, fromBehind).x < 8.0f, "and lets one through from behind: x = " + std::to_string(at(registry, fromBehind).x));
    }
}

// A one-way surface that MOVES is judged by the mover's velocity RELATIVE to it. A crate resting on a one-way platform that rises is rising too, in the world's frame,
// and is not rising THROUGH it: the box with an OneWayPlatformComponent subtracts the platform's velocity (velocityAt(mover) - velocityAt(platform)); the tile map used
// the mover's own, read the crate as rising through the slab, dropped the contact and let it fall through (the review pass: a lift of OneWayTop cells at 2 m/s, the crate at
// y = -67 after 240 ticks, where the same lift as a box rides it).
static void testACrateRidesAMovingOneWayMapAsItRidesAMovingOneWayComponent() {
    for (const float speed : {2.0f, 6.0f}) {
        for (const bool tiles : {true, false}) {
            entt::registry registry;
            entt::entity lift = entt::null;
            if (tiles) {
                MapOptions options;
                options.friction = 0.8f;
                lift = makeMap(registry, {"===="}, options);
                registry.emplace<RigidBodyComponent>(lift).isKinematic = true;
                auto& path = registry.emplace<MovingPlatformComponent>(lift);
                path.waypoints = {glm::vec3(0.0f), glm::vec3(0.0f, 40.0f, 0.0f)};
                path.speed = speed;
            } else {
                lift = makeStaticFloor(registry, 0.0f, 4.0f, 0.0f, 0.8f);
                registry.emplace<OneWayPlatformComponent>(lift);
                registry.emplace<RigidBodyComponent>(lift).isKinematic = true;
                auto& path = registry.emplace<MovingPlatformComponent>(lift);
                const glm::vec3 start = registry.get<TransformComponent>(lift).position;
                path.waypoints = {start, start + glm::vec3(0.0f, 40.0f, 0.0f)};
                path.speed = speed;
            }
            const auto crate = makeCrate(registry, glm::vec3(1.5f, 0.52f, 0.0f), glm::vec3(1.0f), 0.8f);
            float lowest = 100.0f, highest = -100.0f;
            for (int i = 0; i < 240; ++i) {
                MovingPlatformSystem::Update(registry, kStep);
                PhysicsSystem::Update(registry, kStep);
                if (i >= 30) {
                    const float above = at(registry, crate).y - registry.get<TransformComponent>(lift).position.y - (tiles ? 0.0f : 0.5f);
                    lowest = std::min(lowest, above);
                    highest = std::max(highest, above);
                }
            }
            const std::string which = std::string(tiles ? " (a OneWayTop map" : " (a box with a OneWayPlatformComponent") + " rising at " + std::to_string(speed) + " m/s)";
            CHECK_MSG(registry.get<TransformComponent>(lift).position.y > 6.0f, "the lift went up" + which);
            CHECK_MSG(lowest > 0.45f && highest < 0.6f, "the crate rides it, half a crate above its surface throughout: from " + std::to_string(lowest) + " to " + std::to_string(highest) + which);
        }
    }
}

// The speed above which a mover is RISING through a one-way surface is 0.01 metres a second (OneWay::kRiseSpeed). The tile branch works in the map's own units, in which a
// speed is the metres a second over the map's scale, and compared them to the bare 0.01: the threshold was 0.01 times the scale in metres a second (0.02 for a map
// at scale 2, 0.005 at 0.5). A crate that rises at 0.015 m/s and is just under the surface of a map at scale 2 is rising through it, and one at 0.008 m/s under a map at
// scale 0.5 is not.
// A one-way map that DESCENDS at a map scale other than 1: the map's velocity is in the map's units too. A crate lands on a lift of one-way cells at scale 2 that goes down at 2 m/s
// and rides it (its velocity relative to the lift is 0 once it has caught up); with the lift's velocity left in metres where the crate's is in cells, the crate that has caught up
// is "rising through" the lift by a metre a second and falls through it.
static void testACrateRidesADescendingOneWayMapAtAnyScale() {
    for (const float scale : {0.5f, 1.0f, 2.0f}) {
        entt::registry registry;
        MapOptions options;
        options.scale = scale;
        options.friction = 0.8f;
        options.position = glm::vec3(0.0f, 40.0f, 0.0f);
        const auto lift = makeMap(registry, {"==========="}, options);
        registry.emplace<RigidBodyComponent>(lift).isKinematic = true;
        auto& path = registry.emplace<MovingPlatformComponent>(lift);
        path.waypoints = {glm::vec3(0.0f, 40.0f, 0.0f), glm::vec3(0.0f, 0.0f, 0.0f)};
        path.speed = 2.0f;
        const auto crate = makeCrate(registry, glm::vec3(1.5f * scale, 40.52f, 0.0f), glm::vec3(1.0f), 0.8f);
        for (int i = 0; i < 300; ++i) {
            MovingPlatformSystem::Update(registry, kStep);
            PhysicsSystem::Update(registry, kStep);
        }
        const float above = at(registry, crate).y - registry.get<TransformComponent>(lift).position.y;
        CHECK_MSG(registry.get<TransformComponent>(lift).position.y < 40.0f - 8.0f && above > 0.4f && above < 0.7f, "the crate rides a one-way map going down at 2 m/s at scale " + std::to_string(scale) + ": half a crate above it, " + std::to_string(above) + " (the lift at " + std::to_string(registry.get<TransformComponent>(lift).position.y) + ")");
    }
}

// And in the solver: the spin of a kinematic one-way map is taken about the centre of the map's bounds, the point the solver takes every contact's arm from (not about the map's
// origin, which is the left end of its top). A crate dead in the middle of a map four cells wide, the map turning at half a radian a second: the half of the crate's footprint over the
// part of the surface that moves UP is held, and the half over the part that moves DOWN (the crate is rising relative to it, at 0.25 m/s) is let through, so the contact is at the
// middle of the half that holds: x = 2.25 for a spin one way and 1.75 for the other, and 2.0 for none. About the origin the whole footprint would be on one side of the turn. (A
// first version of this case used a spin of 4 mrad a second, which is under the solver's sleep threshold: a kinematic body that turns that slowly goes to sleep and its spin is
// zeroed, so the case could not fail.)
static void testAOneWayMapTurnsAboutTheCentreOfItsBounds() {
    for (const float spin : {0.0f, 0.5f, -0.5f}) {
        entt::registry registry;
        const auto map = makeMap(registry, {"===="});
        auto& rigid = registry.emplace<RigidBodyComponent>(map);
        rigid.isKinematic = true;
        rigid.angularVelocity = glm::vec3(0.0f, 0.0f, spin);
        makeCrate(registry, glm::vec3(2.0f, 0.5f, 0.0f));
        std::vector<PhysicsSystem::Contact> contacts;
        step(registry, 1, &contacts);
        bool found = false;
        for (const auto& contact : contacts) {
            if (contact.a != map && contact.b != map) continue;
            found = true;
            CHECK_MSG(std::fabs(contact.point.x - (2.0f + 0.5f * spin)) < 0.02f, "the crate in the middle of a one-way map turning at " + std::to_string(spin) + " rad/s is held by the half that moves up: the contact is at x = " + std::to_string(contact.point.x));
        }
        CHECK_MSG(found, "and is held (spin " + std::to_string(spin) + ")");
    }
}

// The SPIN of a one-way map is in the rule too: a contact on the side of a map that turns is moving, at the speed of the turn times the arm from the map's centre. A ball at rest on a
// slab that is moving DOWN at the contact (the map turning, its centre to the left of the contact) is rising through it relative to it and the contact is not kept; the same
// ball with the map not turning, or turning the other way (the surface moving UP at the contact), is.
static void testTheSpinOfAOneWayMapIsInTheRule() {
    const TilemapComponent map = mapFrom({"="});
    const TilemapColliderComponent collider = colliderFor(true);
    // The ball (radius 0.2) at x = 0.5 over the slab (top y = 0), its bottom 0.02 into it.
    const glm::vec3 centre(0.5f, 0.18f, 0.0f);
    int kept[3] = {0, 0, 0};
    int which = 0;
    for (const float spin : {0.0f, -0.1f, 0.1f}) {
        TileGrid::Options options;
        options.oneWay.active = true;
        options.oneWay.dt = kStep;
        options.oneWay.embedLimit = 0.03f;
        options.oneWay.moverCentre = centre;
        options.oneWay.surfaceCentre = glm::vec3(0.0f, -0.5f, 0.0f);   // the map's centre is half a cell to the LEFT of the contact (and below)
        options.oneWay.surfaceSpin = glm::vec3(0.0f, 0.0f, spin);
        TileGrid::Manifold manifold;
        TileGrid::CollideCapsule(map, collider, centre, centre, 0.2f, options, manifold);
        manifold.Finish();
        kept[which++] = manifold.count;
    }
    CHECK_MSG(kept[0] >= 1, "the control: a ball standing on a one-way slab that does not turn is held by it");
    CHECK_MSG(kept[1] == 0, "a slab whose surface moves DOWN at the contact lets the ball through (it is rising relative to it): " + std::to_string(kept[1]));
    CHECK_MSG(kept[2] >= 1, "and one whose surface moves UP at the contact holds it: " + std::to_string(kept[2]));
}

// How deep a mover may begin the step inside a one-way slab and still be standing on it is 3 cm (OneWay::kEmbedLimit), in metres, whatever the scale of the map: the solver gives
// the tile branch that limit in the map's own units. A crate whose bottom is 4 cm into the slab began the step too deep (it was already through) on a map of any scale, and one that is
// 2 cm in is standing on it. (The review pass: the limit left in metres on a map at scale 2 or 1/2 was twice and half what it said.)
static void testTheEmbedLimitOfAOneWaySlabIsInMetresWhateverTheScaleOfTheMap() {
    struct Case { float scale; float embedded; bool contact; };
    for (const Case c : {Case{1.0f, 0.02f, true}, Case{1.0f, 0.04f, false}, Case{2.0f, 0.04f, false}, Case{2.0f, 0.02f, true}, Case{0.5f, 0.02f, true}, Case{0.5f, 0.04f, false}}) {
        entt::registry registry;
        MapOptions options;
        options.scale = c.scale;
        const auto map = makeMap(registry, {"===="}, options);
        // A cube at rest, its bottom `embedded` metres below the slab's top (the top of the map's row 0, y = 0), above the middle of the slab.
        const auto crate = makeCrate(registry, glm::vec3(1.5f * c.scale, 0.5f - c.embedded, 0.0f));
        body(registry, crate).useGravity = false;
        std::vector<PhysicsSystem::Contact> contacts;
        step(registry, 1, &contacts);
        bool touching = false;
        for (const auto& contact : contacts) touching = touching || contact.a == map || contact.b == map;
        CHECK_MSG(touching == c.contact, std::string("a crate ") + std::to_string(c.embedded) + " m into a one-way map at scale " + std::to_string(c.scale) + (c.contact ? " is standing on it" : " has gone through it") + ": contact " + (touching ? "yes" : "no"));
    }
}

// ContainsPoint's slab is the top QUARTER of its cell: a point three quarters up is in it, half way up is not.
static void testAPointIsInAOneWaySlabOnlyInTheTopQuarterOfItsCell() {
    const TilemapComponent map = mapFrom({"="});
    const TilemapColliderComponent collider = colliderFor(true);
    CHECK_MSG(TileGrid::ContainsPoint(map, collider, glm::vec3(0.5f, -0.1f, 0.0f)), "a point a tenth under the top of the cell is in the slab");
    CHECK_MSG(TileGrid::ContainsPoint(map, collider, glm::vec3(0.5f, -0.24f, 0.0f)), "and one a hair above the slab's underside");
    CHECK_MSG(!TileGrid::ContainsPoint(map, collider, glm::vec3(0.5f, -0.3f, 0.0f)), "a point 0.3 under the top is below the slab");
    CHECK_MSG(!TileGrid::ContainsPoint(map, collider, glm::vec3(0.5f, -0.6f, 0.0f)), "and so is the middle of the cell, which is where a slab of the half would end");
}

static void testTheRiseSpeedIsInMetresASecondWhateverTheScaleOfTheMap() {
    struct Case { float scale; float rise; bool contact; };
    for (const Case c : {Case{1.0f, 0.015f, false}, Case{1.0f, 0.005f, true}, Case{2.0f, 0.015f, false}, Case{2.0f, 0.005f, true}, Case{0.5f, 0.008f, true}, Case{0.5f, 0.015f, false}}) {
        entt::registry registry;
        MapOptions options;
        options.scale = c.scale;
        const auto map = makeMap(registry, {"===="}, options);
        // A cube that has risen until its bottom is 0.02 m below the surface of the slab (the top of the map's row 0, y = 0).
        const auto crate = makeCrate(registry, glm::vec3(1.5f * c.scale, 0.48f, 0.0f));
        body(registry, crate).useGravity = false;
        body(registry, crate).velocity = glm::vec3(0.0f, c.rise, 0.0f);
        std::vector<PhysicsSystem::Contact> contacts;
        step(registry, 1, &contacts);
        bool touching = false;
        for (const auto& contact : contacts) touching = touching || contact.a == map || contact.b == map;
        CHECK_MSG(touching == c.contact, std::string("a crate rising at ") + std::to_string(c.rise) + " m/s into a one-way map at scale " + std::to_string(c.scale) + (c.contact ? " is standing on it" : " is passing up through it") +
                                             ": contact " + (touching ? "yes" : "no"));
    }
    // The predicate's own: the speed a caller says is its own.
    CHECK(OneWay::AcceptsContact(glm::vec3(0, 1, 0), glm::vec3(0, 1, 0), glm::vec3(0, 0.0075f, 0), 0.0f, kStep, 0.03f));
    CHECK(!OneWay::AcceptsContact(glm::vec3(0, 1, 0), glm::vec3(0, 1, 0), glm::vec3(0, 0.0075f, 0), 0.0f, kStep, 0.03f, 0.005f));
}

// ---- BOUNDS, HASH ----------------------------------------------------------------------------------------------------------------------------------

static void testTheCellsTestedAreTheCellsUnderTheBody() {
    // A 256 x 256 map, a 1 x 2 m body: the cells the walk asks about are the cells its box reaches, and one more on each side at most.
    TilemapComponent map;
    map.atlasColumns = 1;
    map.atlasRows = 1;
    map.Resize(256, 256);
    map.Fill(TilemapComponent::MakeCell(0));
    const TilemapColliderComponent collider = colliderFor(false);

    uint32_t c0 = 0, r0 = 0, c1 = 0, r1 = 0;
    CHECK(TileGrid::CellRange(map, glm::vec2(10.2f, -30.7f), glm::vec2(11.2f, -28.7f), c0, r0, c1, r1));
    CHECK_EQ(c0, 10u); CHECK_EQ(c1, 11u); CHECK_EQ(r0, 28u); CHECK_EQ(r1, 30u);
    // On cell edges the box belongs to the cells it touches.
    CHECK(TileGrid::CellRange(map, glm::vec2(10.0f, -30.0f), glm::vec2(11.0f, -28.0f), c0, r0, c1, r1));
    CHECK_MSG((c1 - c0 + 1) * (r1 - r0 + 1) <= 4u * 4u, "a box on cell edges reaches at most a cell more on each side");
    // Exactly: a box ending on an edge touches the cell beyond it (the edge belongs to both cells), on every side.
    CHECK_MSG(c0 == 10u && c1 == 11u && r0 == 28u && r1 == 30u, "(10, -30) to (11, -28) touches columns 10 to 11 and rows 28 to 30, edges included");
    CHECK(TileGrid::CellRange(map, glm::vec2(0.0f, -1.0f), glm::vec2(3.0f, 0.0f), c0, r0, c1, r1));
    CHECK_MSG(c0 == 0u && c1 == 3u && r0 == 0u && r1 == 1u, "a box from the map's corner to (3, 0) touches columns 0 to 3 and rows 0 to 1");

    size_t visited = 0;
    size_t bodies = 0;
    for (int i = 0; i < 200; ++i) {
        const float x = 3.0f + 1.13f * static_cast<float>(i % 200);
        const float y = -3.0f - 0.97f * static_cast<float>((i * 7) % 200);
        size_t here = 0;
        TileGrid::ForEachCandidate(map, collider, glm::vec3(x, y, -0.5f), glm::vec3(x + 1.0f, y + 2.0f, 0.5f), [&](uint32_t, uint32_t, const TileGrid::ShapeInfo&) { ++here; });
        CHECK_MSG(here <= 3u * 4u, "a 1 x 2 body's candidate cells are bounded by its box in cells plus one: " + std::to_string(here));
        visited += here;
        ++bodies;
    }
    CHECK_MSG(visited <= bodies * 12u, "200 bodies do not walk the map: " + std::to_string(visited) + " cells for " + std::to_string(bodies) + " bodies of 65,536");

    // Off the map, a NaN edge and a box that cannot reach the slab reach nothing.
    CHECK(!TileGrid::CellRange(map, glm::vec2(300.0f, 0.0f), glm::vec2(301.0f, 1.0f), c0, r0, c1, r1));
    CHECK(!TileGrid::CellRange(map, glm::vec2(std::nanf(""), 0.0f), glm::vec2(1.0f, 1.0f), c0, r0, c1, r1));
    size_t none = 0;
    TileGrid::ForEachCandidate(map, collider, glm::vec3(0.0f, -1.0f, 2.0f), glm::vec3(1.0f, 0.0f, 3.0f), [&](uint32_t, uint32_t, const TileGrid::ShapeInfo&) { ++none; });
    CHECK_EQ(none, 0u);
}

static void testTheColliderTableIsNotHashedAndTheCellsAre() {
    entt::registry registry;
    const auto map = makeMap(registry, {"##.#", "####"});
    const uint64_t before = StateHash::Compute(registry);
    CHECK(StateHash::Compute(registry) == before);

    // The table, the thickness, the layer, the mask and the trigger flag are authored, and are not state.
    registry.get<TilemapColliderComponent>(map).shapes = {static_cast<uint8_t>(TileShape::Slope45), 0, 0};
    registry.get<TilemapColliderComponent>(map).thickness = 5.0f;
    registry.get<TilemapColliderComponent>(map).layer = 8u;
    registry.get<TilemapColliderComponent>(map).collidesWith = 3u;
    registry.get<TilemapColliderComponent>(map).isTrigger = true;
    CHECK_MSG(StateHash::Compute(registry) == before, "editing the collider's table and fields leaves the state hash alone");

    // A cell is state: a game that knocks a wall down writes one.
    registry.get<TilemapComponent>(map).Set(1, 0, TilemapComponent::kEmpty);
    CHECK_MSG(StateHash::Compute(registry) != before, "writing a cell moves it");

    // And a scene with no tile collider hashes as it did without the component being invented: a map alone has no term for one.
    entt::registry withCollider;
    entt::registry without;
    for (entt::registry* r : {&withCollider, &without}) {
        const auto entity = r->create();
        r->emplace<TransformComponent>(entity);
        r->emplace<TilemapComponent>(entity, mapFrom({"##"}));
    }
    withCollider.emplace<TilemapColliderComponent>(*withCollider.view<TilemapComponent>().begin());
    CHECK_MSG(StateHash::Compute(withCollider) == StateHash::Compute(without), "the component adds nothing to the hash");
}

// ---- THE MANIFOLD, BY HAND -------------------------------------------------------------------------------------------------------------------------------

static TileGrid::Contact contactAt(float x, float y, float z, float depth, glm::vec3 normal = glm::vec3(0.0f, 1.0f, 0.0f)) {
    TileGrid::Contact contact;
    contact.position = glm::vec3(x, y, z);
    contact.normal = normal;
    contact.penetration = depth;
    return contact;
}

static bool hasPoint(const TileGrid::Manifold& manifold, float x, float z) {
    for (int i = 0; i < manifold.count; ++i) {
        if (std::fabs(manifold.points[i].position.x - x) < 1.0e-6f && std::fabs(manifold.points[i].position.z - z) < 1.0e-6f) return true;
    }
    return false;
}

static void testTheManifoldKeepsTheCornersOfAFlatRunAndTheDeepestOfAMixedOne() {
    // A 5 x 5 run of equally deep points on one plane: the four that are kept are its corners, whatever noise the depths carry (the deepest "wins" only by a tie that a tenth of a
    // millimetre of a cell does not break), and in an order that goes round them.
    for (const float noise : {0.0f, 1.0e-6f, 5.0e-5f}) {
        TileGrid::Manifold manifold;
        float wobble = 0.0f;
        for (int x = 0; x < 5; ++x) {
            for (int z = 0; z < 5; ++z) {
                manifold.Add(contactAt(static_cast<float>(x), 0.0f, static_cast<float>(z), 0.01f + noise * std::fmod(wobble, 7.0f) / 7.0f));
                wobble += 3.0f;
            }
        }
        CHECK_EQ(manifold.candidates(), 25);
        manifold.Finish();
        CHECK_EQ(manifold.count, 4);
        CHECK_MSG(!manifold.speculative && hasPoint(manifold, 0.0f, 0.0f) && hasPoint(manifold, 4.0f, 0.0f) && hasPoint(manifold, 0.0f, 4.0f) && hasPoint(manifold, 4.0f, 4.0f),
                  "the four kept are the corners of the run (noise " + std::to_string(noise) + ")");
        // Round the perimeter: consecutive points share an edge of the square.
        bool goesRound = manifold.count == 4;
        for (int i = 0; i < manifold.count && goesRound; ++i) {
            const glm::vec3 a = manifold.points[i].position, b = manifold.points[(i + 1) % manifold.count].position;
            goesRound = std::fabs(a.x - b.x) < 1.0e-6f || std::fabs(a.z - b.z) < 1.0e-6f;
        }
        CHECK_MSG(goesRound, "and in the order of the perimeter");
    }

    // A run whose normals differ by a hair (a resting body's tilt) is still flat; one whose normals differ by a tenth is not, and keeps the DEEPEST four.
    for (const float lean : {0.01f, 0.1f}) {
        TileGrid::Manifold manifold;
        for (int i = 0; i < 6; ++i) {
            const glm::vec3 normal = glm::normalize(glm::vec3(i % 2 == 0 ? 0.0f : lean, 1.0f, 0.0f));
            manifold.Add(contactAt(static_cast<float>(i), 0.0f, 0.0f, 0.01f * static_cast<float>(i + 1), normal));
        }
        manifold.Finish();
        CHECK_EQ(manifold.count, 4);
        if (lean < 0.05f) {
            CHECK_MSG(hasPoint(manifold, 0.0f, 0.0f) && hasPoint(manifold, 5.0f, 0.0f), "a hair of difference in the normals is a flat run: its ends are kept, not its deepest");
        } else {
            CHECK_MSG(hasPoint(manifold, 5.0f, 0.0f) && hasPoint(manifold, 4.0f, 0.0f) && hasPoint(manifold, 3.0f, 0.0f) && hasPoint(manifold, 2.0f, 0.0f) && !hasPoint(manifold, 0.0f, 0.0f),
                      "a tenth of difference is a mixed run: the deepest four are kept");
        }
    }

    // What the candidates mean: touching ones drop the gaps; nothing touching keeps ONE, the nearest, as a speculative contact, placed at the shape's own reference point if there is one.
    {
        TileGrid::Manifold manifold;
        manifold.Add(contactAt(0.0f, 0.0f, 0.0f, -0.1f));
        manifold.Add(contactAt(1.0f, 0.0f, 0.0f, 0.02f));
        manifold.Add(contactAt(2.0f, 0.0f, 0.0f, -0.5f));
        manifold.Finish();
        CHECK_MSG(manifold.count == 1 && !manifold.speculative && manifold.points[0].penetration == 0.02f, "a touching point drops the gaps");
        TileGrid::Manifold apart;
        apart.Add(contactAt(0.0f, 0.0f, 0.0f, -0.1f));
        apart.Add(contactAt(2.0f, 0.0f, 0.0f, -0.02f));
        apart.Add(contactAt(4.0f, 0.0f, 0.0f, -0.5f));
        apart.Finish();
        CHECK_MSG(apart.count == 1 && apart.speculative && apart.points[0].penetration == -0.02f, "nothing touching keeps the nearest gap, once");
        CHECK_CLOSE(apart.points[0].position.x, 2.0f, 1.0e-6f);
        TileGrid::Manifold referenced;
        referenced.reference = glm::vec3(7.0f, 8.0f, 9.0f);
        referenced.hasReference = true;
        referenced.Add(contactAt(0.0f, 0.0f, 0.0f, -0.1f));
        referenced.Add(contactAt(2.0f, 0.0f, 0.0f, -0.02f));
        referenced.Finish();
        CHECK_MSG(referenced.count == 1 && referenced.points[0].position == glm::vec3(7.0f, 8.0f, 9.0f), "and at the shape's reference point when it has one");
        TileGrid::Manifold none;
        none.Finish();
        CHECK_MSG(none.count == 0 && !none.speculative, "no candidates, no contact");
    }

    // The merge: one point reported twice (same place, same way) is one contact and the deeper stays; the same place with another normal is two (the faces of a corner).
    {
        TileGrid::Manifold manifold;
        manifold.Add(contactAt(1.0f, 0.0f, 0.0f, 0.01f));
        manifold.Add(contactAt(1.0f, 0.0f, 0.0f, 0.03f));
        manifold.Add(contactAt(1.0f, 0.0f, 0.0f, 0.02f));
        CHECK_EQ(manifold.candidates(), 1);
        manifold.Add(contactAt(1.0f, 0.0f, 0.0f, 0.02f, glm::vec3(1.0f, 0.0f, 0.0f)));
        CHECK_EQ(manifold.candidates(), 2);
        manifold.Add(contactAt(1.00005f, 0.0f, 0.0f, 0.5f));
        CHECK_MSG(manifold.candidates() == 2, "a point a hundredth of a millimetre away is the same point");
        manifold.Add(contactAt(1.01f, 0.0f, 0.0f, 0.01f));
        CHECK_MSG(manifold.candidates() == 3, "and one a centimetre away is another");
        manifold.Finish();
        CHECK_MSG(manifold.count == 3, "three contacts of two normals are all kept (three is under four)");
    }

    // The list holds 32, and a full list is REDUCED to what Finish would keep of it (four) and goes on: a point that arrives after the list filled is as good as one that
    // arrived first (the list's first version kept the first thirty-two, and exchanged the shallowest for a strictly deeper arrival).
    {
        TileGrid::Manifold manifold;
        for (int i = 0; i < 32; ++i) manifold.Add(contactAt(static_cast<float>(i), 0.0f, 0.0f, 0.01f));
        CHECK_EQ(manifold.candidates(), 32);
        manifold.Add(contactAt(32.0f, 0.0f, 0.0f, 0.01f));
        CHECK_MSG(manifold.candidates() == 5, "the thirty-third reduces the list to the four that hold the run, and takes its place: " + std::to_string(manifold.candidates()));
        for (int i = 33; i < 40; ++i) manifold.Add(contactAt(static_cast<float>(i), 0.0f, 0.0f, 0.01f));
        manifold.Add(contactAt(101.0f, 0.0f, 0.0f, 0.02f));
        manifold.Add(contactAt(-100.0f, 0.0f, 0.0f, 0.01f));
        manifold.Finish();
        CHECK_MSG(manifold.count == 4 && hasPoint(manifold, 101.0f, 0.0f), "the deepest point is kept, however late it came");
        CHECK_MSG(hasPoint(manifold, -100.0f, 0.0f), "and the one farthest from it, however late");
    }
}

// ---- A MANIFOLD THAT OUTGROWS ITS LIST (the review pass) --------------------------------------------------------------------------------------------------

// A body over a map of small cells meets hundreds of cells, each with its own points, and the list that collects them holds 32. A list that is FULL used to keep the first
// thirty-two (and exchange the shallowest for a strictly deeper arrival), so a crate over cells of 1/32 of a metre was held by the left half of its footprint, tipped about
// it and fell through the map (a 1 m crate at map scales 1/32 and 1/64, 2 m at 1/16: y = -300 after 600 ticks; with a list of 256 they hold). A full list is now reduced to
// the points that hold the run, and goes on.
static void testAManifoldThatOutgrowsItsListStillKeepsTheCornersOfTheRun() {
    // A 40 x 40 run of equally deep points on one plane, 1600 of them, added in three orders: the four kept are its corners.
    for (const int order : {0, 1, 2}) {
        TileGrid::Manifold manifold;
        for (int i = 0; i < 40 * 40; ++i) {
            const int a = order == 0 ? i / 40 : order == 1 ? i % 40 : (i * 7) % 40;
            const int b = order == 0 ? i % 40 : order == 1 ? i / 40 : (i / 40 + i * 3) % 40;
            manifold.Add(contactAt(static_cast<float>(a), 0.0f, static_cast<float>(b), 0.01f));
        }
        CHECK_MSG(manifold.candidates() <= TileGrid::Manifold::kCandidates, "the list never holds more than its size: " + std::to_string(manifold.candidates()));
        manifold.Finish();
        CHECK_EQ(manifold.count, 4);
        CHECK_MSG(hasPoint(manifold, 0.0f, 0.0f) && hasPoint(manifold, 39.0f, 0.0f) && hasPoint(manifold, 0.0f, 39.0f) && hasPoint(manifold, 39.0f, 39.0f),
                  "the four kept are the corners of the run, whatever order the cells were walked in (order " + std::to_string(order) + ")");
    }
    // A run of gaps that outgrows the list is still ONE speculative contact, the nearest.
    {
        TileGrid::Manifold manifold;
        for (int i = 0; i < 100; ++i) manifold.Add(contactAt(static_cast<float>(i), 0.0f, 0.0f, -0.5f + 0.001f * static_cast<float>(i == 77 ? 90 : i % 50)));
        manifold.hasReference = true;
        manifold.reference = glm::vec3(5.0f, 5.0f, 5.0f);
        manifold.Finish();
        CHECK_MSG(manifold.speculative && manifold.count == 1 && std::fabs(manifold.points[0].penetration - (-0.5f + 0.09f)) < 1.0e-6f, "a hundred gaps are one: the nearest, " + std::to_string(manifold.points[0].penetration));
    }
    // A list that fills with gaps and ONE touching point drops the gaps when it is reduced (it keeps nothing but the touch, and takes the newcomer: two), and on a tie of gaps keeps
    // the EARLIER one (the speculative contact with no reference point is at the mean of the candidates that agree, so which one stayed shows).
    {
        TileGrid::Manifold manifold;
        for (int i = 0; i < 31; ++i) manifold.Add(contactAt(static_cast<float>(i), 0.0f, 0.0f, -0.2f));
        manifold.Add(contactAt(100.0f, 0.0f, 0.0f, 0.01f));
        CHECK_EQ(manifold.candidates(), 32);
        manifold.Add(contactAt(200.0f, 0.0f, 0.0f, -0.2f));
        CHECK_MSG(manifold.candidates() == 2, "the thirty-third candidate reduces thirty-one gaps and a touch to the touch, and takes its place: " + std::to_string(manifold.candidates()));
        TileGrid::Manifold ties;
        for (int i = 0; i < 40; ++i) ties.Add(contactAt(static_cast<float>(i), 0.0f, 0.0f, -0.2f));
        ties.Finish();
        // x = 0 stays at the reduction (the earlier of equal gaps), then 32 to 39 arrive: the mean of those nine.
        CHECK_MSG(ties.speculative && ties.count == 1 && std::fabs(ties.points[0].position.x - (0.0f + 284.0f) / 9.0f) < 1.0e-4f, "of equal gaps the earlier is the one kept: x = " + std::to_string(ties.points[0].position.x));
    }
    // The four a reduction keeps stay in the order they were ADDED in, so that "the earlier candidate" of a tie is still the earlier. Thirty-two collinear points of one depth at
    // x = 0 to 31 reduce to x = 0, 31, 1 and 2 (the lowest, the farthest, and the first of the points no wider than the line, which here is all of them), and in the order added that is
    // 0, 1, 2, 31; the thirty-third, x = 32, then makes the farthest from the lowest, and of the others the FIRST in the list is taken for the widest and the next for the fourth: 1 and 2.
    // (Left in the order they were chosen in, 0, 31, 1, 2, it would be 31 and 1.)
    {
        TileGrid::Manifold manifold;
        for (int i = 0; i <= 32; ++i) manifold.Add(contactAt(static_cast<float>(i), 0.0f, 0.0f, 0.01f));
        manifold.Finish();
        CHECK_MSG(manifold.count == 4 && hasPoint(manifold, 0.0f, 0.0f) && hasPoint(manifold, 32.0f, 0.0f) && hasPoint(manifold, 1.0f, 0.0f) && hasPoint(manifold, 2.0f, 0.0f),
                  "the points kept at a reduction stay in the order they were added in: the earlier of a tie is the earlier");
    }
    // A touching point that arrives after a full list of gaps is the contact, and the gaps are not.
    {
        TileGrid::Manifold manifold;
        for (int i = 0; i < 100; ++i) manifold.Add(contactAt(static_cast<float>(i), 0.0f, 0.0f, -0.2f));
        manifold.Add(contactAt(500.0f, 0.0f, 0.0f, 0.01f));
        manifold.Finish();
        CHECK_MSG(!manifold.speculative && manifold.count == 1 && manifold.points[0].position.x == 500.0f, "a touch after many gaps is the whole contact");
    }
    // A run of mixed normals that outgrows the list keeps the DEEPEST four, wherever they come in it.
    {
        TileGrid::Manifold manifold;
        for (int i = 0; i < 200; ++i) {
            const bool slope = i % 2 == 0;
            manifold.Add(contactAt(static_cast<float>(i), 0.0f, 0.0f, 0.01f + (i == 150 || i == 151 || i == 30 || i == 31 ? 0.5f : 0.0001f * static_cast<float>(i % 7)),
                                   slope ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::normalize(glm::vec3(0.7f, 0.7f, 0.0f))));
        }
        manifold.Finish();
        CHECK_MSG(manifold.count == 4 && hasPoint(manifold, 150.0f, 0.0f) && hasPoint(manifold, 151.0f, 0.0f) && hasPoint(manifold, 30.0f, 0.0f) && hasPoint(manifold, 31.0f, 0.0f),
                  "mixed normals over the list's size: the deepest four, early and late");
    }
}

// A crate on a map of cells a fraction of its size holds, at every scale down to a sixty-fourth of a metre (a 1 m crate over 4096 cells) and for a crate of 2 m on a sixteenth.
static void testACrateIsHeldByAMapOfTinyCells() {
    struct Case { float scale; float size; };
    for (const Case c : {Case{1.0f / 16.0f, 1.0f}, Case{1.0f / 16.0f, 2.0f}, Case{1.0f / 32.0f, 1.0f}, Case{1.0f / 32.0f, 2.0f}, Case{1.0f / 64.0f, 1.0f}}) {
        for (const float drop : {1.5f, 4.0f}) {
            entt::registry registry;
            MapOptions options;
            options.scale = c.scale;
            options.restitution = 0.3f;   // the default: a surface that bounces lets a landing body sink up to the solver's bounceBurial (0.15 m) before it is pushed out
            const uint32_t columns = static_cast<uint32_t>(std::lround(12.0f / c.scale));
            const uint32_t rows = static_cast<uint32_t>(std::lround(1.0f / c.scale));
            makeMap(registry, std::vector<std::string>(rows, std::string(columns, '#')), options);
            const auto crate = makeCrate(registry, glm::vec3(6.0f, drop, 0.0f), glm::vec3(c.size));
            step(registry, 600);
            CHECK_MSG(std::fabs(at(registry, crate).y - (c.size * 0.5f - 0.006f)) < 0.02f, "a " + std::to_string(c.size) + " m crate dropped from " + std::to_string(drop) + " m onto cells of " + std::to_string(c.scale) + " m rests on them: y = " + std::to_string(at(registry, crate).y));
        }
    }
}

// ---- MOVING PLATFORMS ------------------------------------------------------------------------------------------------------------------------------

static entt::entity makePlatform(entt::registry& registry, std::vector<glm::vec3> waypoints, float speed, bool pingPong, int pause = 0, const glm::vec3& size = glm::vec3(2.0f, 0.5f, 2.0f)) {
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = waypoints.empty() ? glm::vec3(0.0f) : waypoints.front();
    registry.emplace<RigidBodyComponent>(entity).isKinematic = true;
    registry.emplace<BoxColliderComponent>(entity).size = size;
    auto& platform = registry.emplace<MovingPlatformComponent>(entity);
    platform.waypoints = std::move(waypoints);
    platform.speed = speed;
    platform.pingPong = pingPong;
    platform.pauseTicks = pause;
    return entity;
}

// One game tick as the driver runs it: the platforms, then N solver steps of tick / N.
static void tick(entt::registry& registry, float gameTick) {
    MovingPlatformSystem::Update(registry, gameTick);
    const auto* stored = registry.ctx().find<PhysicsSettings>();
    const SolverSettings::Substep plan = (stored != nullptr ? stored->solver : SolverSettings{}).Substeps(gameTick);
    for (int i = 0; i < plan.count; ++i) PhysicsSystem::Update(registry, plan.step);
}

static void testThePathOfAMovingPlatform() {
    const std::vector<glm::vec3> path = {glm::vec3(0.0f), glm::vec3(4.0f, 0.0f, 0.0f), glm::vec3(4.0f, 3.0f, 0.0f)};
    CHECK_EQ(MovingPlatformSystem::SegmentCount(3, true), 4u);
    CHECK_EQ(MovingPlatformSystem::SegmentCount(3, false), 3u);
    CHECK_EQ(MovingPlatformSystem::SegmentCount(1, true), 0u);
    CHECK_EQ(MovingPlatformSystem::SegmentCount(0, false), 0u);
    CHECK_EQ(MovingPlatformSystem::SegmentCount(2, true), 2u);
    glm::vec3 from(0.0f), to(0.0f);
    MovingPlatformSystem::SegmentEnds(path, true, 2, from, to);     // the way back: point 2 to point 1
    CHECK(from == path[2] && to == path[1]);
    MovingPlatformSystem::SegmentEnds(path, true, 3, from, to);
    CHECK(from == path[1] && to == path[0]);
    MovingPlatformSystem::SegmentEnds(path, false, 2, from, to);    // a loop closes: the last point back to the first
    CHECK(from == path[2] && to == path[0]);
    const glm::vec3 where = MovingPlatformSystem::PositionAt(path, true, 1, 1.5f);
    CHECK_CLOSE(where.x, 4.0f, 1.0e-6f);
    CHECK_CLOSE(where.y, 1.5f, 1.0e-6f);
    // A state written by hand that is past the end of its segment is AT the end, and one before its start at the start (the distance is clamped, not extrapolated).
    const glm::vec3 past = MovingPlatformSystem::PositionAt(path, true, 0, 9.0f);
    CHECK_CLOSE(past.x, 4.0f, 0.0f);
    CHECK_CLOSE(past.y, 0.0f, 0.0f);
    const glm::vec3 before = MovingPlatformSystem::PositionAt(path, true, 1, -2.0f);
    CHECK_CLOSE(before.x, 4.0f, 0.0f);
    CHECK_CLOSE(before.y, 0.0f, 0.0f);

    // Advance, by hand: 1 m a tick on a 4 + 3 path.
    MovingPlatformComponent platform;
    platform.waypoints = path;
    platform.speed = 2.0f;
    platform.pingPong = true;
    for (int i = 0; i < 3; ++i) MovingPlatformSystem::Advance(platform, 0.5f);       // 3 m
    CHECK_EQ(platform.segment, 0u);
    CHECK_CLOSE(platform.along, 3.0f, 1.0e-5f);
    MovingPlatformSystem::Advance(platform, 0.5f);                                    // 4 m: arrives at the first corner
    MovingPlatformSystem::Advance(platform, 0.5f);                                    // 5 m: one along the second segment
    CHECK_EQ(platform.segment, 1u);
    CHECK_CLOSE(platform.along, 1.0f, 1.0e-5f);
    for (int i = 0; i < 2; ++i) MovingPlatformSystem::Advance(platform, 0.5f);       // 7 m: the far end
    MovingPlatformSystem::Advance(platform, 0.5f);                                    // 8 m: one back
    CHECK_EQ(platform.segment, 2u);
    CHECK_CLOSE(platform.along, 1.0f, 1.0e-5f);
    // A step that spans a corner turns it with what is left: 3 m a tick from the far end, 2 m into the way back and then along it.
    MovingPlatformComponent big;
    big.waypoints = path;
    big.speed = 3.0f;
    for (int i = 0; i < 3; ++i) MovingPlatformSystem::Advance(big, 1.0f);            // 9 m = 7 out and 2 back
    CHECK_EQ(big.segment, 2u);
    CHECK_CLOSE(big.along, 2.0f, 1.0e-5f);

    // A pause arms at a waypoint: it stops exactly there, waits pauseTicks ticks and goes on.
    MovingPlatformComponent paused;
    paused.waypoints = {glm::vec3(0.0f), glm::vec3(2.0f, 0.0f, 0.0f)};
    paused.speed = 1.0f;
    paused.pauseTicks = 2;
    for (int i = 0; i < 3; ++i) MovingPlatformSystem::Advance(paused, 1.0f);         // 3 m of path: arrives at 2 m on the second tick, with a pause armed
    CHECK_EQ(paused.segment, 1u);                                                      // the turn is made
    CHECK_CLOSE(paused.along, 0.0f, 1.0e-5f);
    CHECK_EQ(paused.pauseLeft, 1);
    MovingPlatformSystem::Advance(paused, 1.0f);
    CHECK_EQ(paused.pauseLeft, 0);
    MovingPlatformSystem::Advance(paused, 1.0f);
    CHECK_CLOSE(paused.along, 1.0f, 1.0e-5f);

    // A zero-length segment is passed over and the segment index WRAPS past the last one: a loop out and back to its first point, (0, 0, 0) (1, 0, 0) (0, 0, 0), has a last segment from
    // the third point to the first that is no length at all. A platform that finishes the way back with distance to spare goes on into the first segment: its state is segment 0, and not
    // the segment count (which the position function would wrap to the same place and the hash would not).
    MovingPlatformComponent loop;
    loop.waypoints = {glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f)};
    loop.pingPong = false;
    loop.speed = 1.5f;
    loop.segment = 1;
    MovingPlatformSystem::Advance(loop, 1.0f);   // 1 m back to the start, the empty segment, then half a metre along the first
    CHECK_EQ(loop.segment, 0u);
    CHECK_CLOSE(loop.along, 0.5f, 1.0e-5f);

    // Degenerate paths do not move and do not hang: one point, no points, a speed that is not positive, coincident points.
    MovingPlatformComponent still;
    still.waypoints = {glm::vec3(1.0f)};
    MovingPlatformSystem::Advance(still, 1.0f);
    CHECK_EQ(still.segment, 0u);
    CHECK_CLOSE(still.along, 0.0f, 0.0f);
    MovingPlatformComponent zero;
    zero.waypoints = path;
    zero.speed = 0.0f;
    MovingPlatformSystem::Advance(zero, 1.0f);
    CHECK_CLOSE(zero.along, 0.0f, 0.0f);
    MovingPlatformComponent coincident;
    coincident.waypoints = {glm::vec3(1.0f), glm::vec3(1.0f), glm::vec3(1.0f)};
    coincident.speed = 5.0f;
    MovingPlatformSystem::Advance(coincident, 1.0f);   // returns (a hang is the harness's 300 s timeout)
    CHECK_MSG(coincident.along == 0.0f && coincident.segment < MovingPlatformSystem::SegmentCount(3, true) && MovingPlatformSystem::PositionAt(coincident.waypoints, true, coincident.segment, coincident.along) == glm::vec3(1.0f),
              "a path of coincident points leaves the platform where it is, on a segment of the path: segment " + std::to_string(coincident.segment) + ", along " + std::to_string(coincident.along));
}

static void testAMovingPlatformPingPongsDeterministically() {
    // 20 m of a ping-pong over (0,0,0), (4,0,0), (4,3,0): 14 m is one whole circuit, so it is 6 m into the next one: at (4, 2, 0).
    {
        entt::registry registry;
        const auto platform = makePlatform(registry, {glm::vec3(0.0f), glm::vec3(4.0f, 0.0f, 0.0f), glm::vec3(4.0f, 3.0f, 0.0f)}, 2.0f, true);
        for (int i = 0; i < 600; ++i) tick(registry, kStep);
        CHECK_CLOSE(at(registry, platform).x, 4.0f, 2.0e-3f);
        CHECK_CLOSE(at(registry, platform).y, 2.0f, 2.0e-3f);
        CHECK_MSG(body(registry, platform).velocity.y > 1.9f, "going up the second segment at its speed: " + std::to_string(body(registry, platform).velocity.y));
    }
    // A loop (pingPong off) goes round: 20 m of a 4 + 3 + 5 circuit (12 m) is 8 m into the next: 4 along, then 3 up, then 1 back along the diagonal.
    {
        entt::registry registry;
        const auto platform = makePlatform(registry, {glm::vec3(0.0f), glm::vec3(4.0f, 0.0f, 0.0f), glm::vec3(4.0f, 3.0f, 0.0f)}, 2.0f, false);
        for (int i = 0; i < 600; ++i) tick(registry, kStep);
        CHECK_CLOSE(at(registry, platform).x, 4.0f - 0.8f, 2.0e-3f);
        CHECK_CLOSE(at(registry, platform).y, 3.0f - 0.6f, 2.0e-3f);
    }
    // The same run twice is the same bits, and the state hash moves with the platform's state.
    uint64_t first = 0, second = 0, later = 0;
    for (int run = 0; run < 2; ++run) {
        entt::registry registry;
        makePlatform(registry, {glm::vec3(0.0f), glm::vec3(4.0f, 0.0f, 0.0f)}, 2.0f, true, 5);
        for (int i = 0; i < 100; ++i) tick(registry, kStep);
        (run == 0 ? first : second) = StateHash::Compute(registry);
        if (run == 0) {
            tick(registry, kStep);
            later = StateHash::Compute(registry);
        }
    }
    CHECK_MSG(first == second, "two runs hash identically");
    CHECK_MSG(first != later, "and the hash moves with the platform");
    {
        // Only the runtime fields differ: two registries whose platforms have the same transform and velocity but another `along` hash differently.
        entt::registry a, b;
        const auto pa = makePlatform(a, {glm::vec3(0.0f), glm::vec3(4.0f, 0.0f, 0.0f)}, 2.0f, true);
        const auto pb = makePlatform(b, {glm::vec3(0.0f), glm::vec3(4.0f, 0.0f, 0.0f)}, 2.0f, true);
        CHECK(StateHash::Compute(a) == StateHash::Compute(b));
        b.get<MovingPlatformComponent>(pb).along = 0.5f;
        CHECK_MSG(StateHash::Compute(a) != StateHash::Compute(b), "the platform's `along` is hashed");
        b.get<MovingPlatformComponent>(pb).along = 0.0f;
        b.get<MovingPlatformComponent>(pb).segment = 1;
        CHECK_MSG(StateHash::Compute(a) != StateHash::Compute(b), "and its segment");
        b.get<MovingPlatformComponent>(pb).segment = 0;
        b.get<MovingPlatformComponent>(pb).pauseLeft = 3;
        CHECK_MSG(StateHash::Compute(a) != StateHash::Compute(b), "and its pause");
        (void)pa;
    }

    // A crate rides it: within a millimetre of its steady offset at the default tick (one 1/60 step) AND at a 20 Hz tick (three steps), where a velocity
    // of displacement over the STEP would carry it three times too far.
    for (const float gameTick : {1.0f / 60.0f, 1.0f / 20.0f}) {
        entt::registry registry;
        const auto platform = makePlatform(registry, {glm::vec3(0.0f), glm::vec3(60.0f, 0.0f, 0.0f)}, 2.0f, true);
        const auto crate = makeCrate(registry, glm::vec3(0.0f, 0.25f + 0.5f + 0.02f, 0.0f), glm::vec3(1.0f), 2.0f);
        const int perSecond = static_cast<int>(std::lround(1.0f / gameTick));
        for (int i = 0; i < 3 * perSecond; ++i) tick(registry, gameTick);
        const float offset = at(registry, crate).x - at(registry, platform).x;
        for (int i = 0; i < 5 * perSecond; ++i) tick(registry, gameTick);
        const float afterwards = at(registry, crate).x - at(registry, platform).x;
        const std::string which = gameTick > 0.03f ? " (20 Hz tick)" : " (60 Hz tick)";
        CHECK_MSG(std::fabs(afterwards - offset) < 1.0e-3f, "a crate rides a platform at a steady offset: " + std::to_string(offset) + " then " + std::to_string(afterwards) + which);
        CHECK_MSG(std::fabs(body(registry, crate).velocity.x - 2.0f) < 0.02f, "at the platform's speed: " + std::to_string(body(registry, crate).velocity.x) + which);
        CHECK_MSG(at(registry, platform).x > 15.0f && at(registry, platform).x < 17.0f, "the platform's own position after 8 s is 16 m of path" + which);
        CHECK_MSG(std::fabs(offset) < 0.6f, "and the crate is still on it" + which);
    }
}

// S2's step 0 meets S35: a body at rest on a map is TOUCHING it to a shape cast and not overlapping it, at the default settings and at a slop that rests it deeper, and a cast along
// the floor it rests on goes the length of the floor.
static void testASettledBodyOnTilesIsTouchingToACast() {
    for (const float slop : {0.005f, 0.02f}) {
        entt::registry registry;
        PhysicsSettings settings;
        settings.solver.slop = slop;
        registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
        const auto floor = makeMap(registry, {"##########"});
        const auto crate = makeCrate(registry, glm::vec3(4.5f, 0.52f, 0.0f));
        step(registry, 240);
        PhysicsShape shape;
        CHECK(PhysicsShape::OfEntity(registry, crate, shape));
        const std::string which = " (slop " + std::to_string(slop) + ")";
        const ShapeCastHit into = PhysicsSystem::ShapeCast(registry, shape, glm::vec3(0.0f, -0.5f, 0.0f), QueryFilter::ForMover(registry, crate));
        CHECK_MSG(into.hit && into.entity == floor && !into.startsOverlapping && into.fraction == 0.0f, "cast into the floor it rests on, it touches it at fraction 0 and does not overlap it" + which);
        const ShapeCastHit along = PhysicsSystem::ShapeCast(registry, shape, glm::vec3(4.0f, 0.0f, 0.0f), QueryFilter::ForMover(registry, crate));
        CHECK_MSG(!along.hit, "cast along it, it meets nothing: the seams of the cells are not walls" + which);
        const ShapeCastHit away = PhysicsSystem::ShapeCast(registry, shape, glm::vec3(0.0f, 0.5f, 0.0f), QueryFilter::ForMover(registry, crate));
        CHECK_MSG(!away.hit, "and cast away from it, nothing" + which);
    }
}

// What a MovingPlatform does when it is switched off, when it is not a kinematic body, and when nothing was told to it; and the hash of the world it is in.
static void testAMovingPlatformThatIsOffOrNotKinematicStaysWhereItIs() {
    entt::registry registry;
    const auto off = makePlatform(registry, {glm::vec3(0.0f), glm::vec3(10.0f, 0.0f, 0.0f)}, 2.0f, true);
    registry.emplace<InactiveComponent>(off);
    const auto notKinematic = makePlatform(registry, {glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(10.0f, 5.0f, 0.0f)}, 2.0f, true);
    registry.get<RigidBodyComponent>(notKinematic).isKinematic = false;
    registry.get<RigidBodyComponent>(notKinematic).useGravity = false;
    const auto alone = registry.create();
    registry.emplace<TransformComponent>(alone).position = glm::vec3(0.0f, 9.0f, 0.0f);
    registry.emplace<MovingPlatformComponent>(alone);   // no body, no waypoints
    for (int i = 0; i < 60; ++i) MovingPlatformSystem::Update(registry, kStep);
    CHECK_MSG(at(registry, off) == glm::vec3(0.0f) && registry.get<MovingPlatformComponent>(off).along == 0.0f, "a switched-off platform is not in the world: it does not move and does not count");
    CHECK_MSG(at(registry, notKinematic) == glm::vec3(0.0f, 5.0f, 0.0f), "a platform that is not kinematic is left where it is (MoveKinematic refuses it)");
    CHECK_MSG(registry.get<MovingPlatformComponent>(notKinematic).along == 0.0f && registry.get<MovingPlatformComponent>(notKinematic).segment == 0u, "and its path does not advance either: it is not on it");
    CHECK_MSG(at(registry, alone) == glm::vec3(0.0f, 9.0f, 0.0f), "and one with nothing to follow stays");
    // And switched on again it goes.
    registry.remove<InactiveComponent>(off);
    for (int i = 0; i < 30; ++i) MovingPlatformSystem::Update(registry, kStep);
    CHECK_MSG(at(registry, off).x > 0.9f && at(registry, off).x < 1.1f, "switched on again it goes at its speed: x = " + std::to_string(at(registry, off).x));
}

// The card's determinism claim for a world with tiles in it: a map with a floor, a slope, a one-way ledge and a hull on it, crates, a ball and a platform that carries a
// crate, stepped for 600 ticks of 1/60 (the platform first, as the driver runs a tick), hashes the same twice at every checkpoint, and to the number PINNED above (recorded on
// GCC 13.3 and held on Clang 18.1.3, both Release with -ffp-contract=off: a same-machine value, printed for the laptops to compare, never re-pinned to get green).
// A platform that STOPS being driven stands still: MoveKinematic's velocity is the one the contact solve carries a rider by, and a platform the system skips (a path shrunk to
// one point, a waypoint that is not a number) kept the velocity of its last move and went on carrying its rider at it from a platform that did not move. (The review pass: a
// crate on a platform at 2 m/s whose path was cut to one waypoint was at x = 5.6 two seconds later, on a platform that stood at x = 2.)
static void testAPlatformThatIsNoLongerDrivenCarriesNothing() {
    for (const int how : {0, 1, 2, 3}) {
        entt::registry registry;
        const auto platform = makePlatform(registry, {glm::vec3(0.0f, -0.25f, 0.0f), glm::vec3(40.0f, -0.25f, 0.0f)}, 2.0f, false, 0, glm::vec3(20.0f, 0.5f, 4.0f));
        const auto crate = makeCrate(registry, glm::vec3(1.0f, 0.52f, 0.0f), glm::vec3(1.0f), 2.0f);
        for (int i = 0; i < 60; ++i) tick(registry, kStep);
        const float riding = registry.get<RigidBodyComponent>(platform).velocity.x;
        CHECK_MSG(std::fabs(riding - 2.0f) < 1.0e-3f, "driven, the platform moves at its speed: " + std::to_string(riding));
        auto& path = registry.get<MovingPlatformComponent>(platform);
        const char* name = "";
        if (how == 0) { path.waypoints.resize(1); name = "a path of one waypoint"; }
        if (how == 1) { path.waypoints.clear(); name = "a path of none"; }
        if (how == 2) { path.waypoints[1] = glm::vec3(std::nanf(""), 0.0f, 0.0f); name = "a waypoint that is not a number"; }
        if (how == 3) { MovingPlatformSystem::Halt(registry, platform); registry.remove<MovingPlatformComponent>(platform); name = "the component taken away after Halt"; }
        const float stoppedAt = at(registry, platform).x;
        const float crateAt = at(registry, crate).x;
        for (int i = 0; i < 120; ++i) tick(registry, kStep);
        CHECK_MSG(std::fabs(at(registry, platform).x - stoppedAt) < 1.0e-4f, std::string("the platform stands still: ") + name);
        CHECK_MSG(std::fabs(registry.get<RigidBodyComponent>(platform).velocity.x) < 1.0e-6f, std::string("with no velocity: ") + std::to_string(registry.get<RigidBodyComponent>(platform).velocity.x) + " (" + name + ")");
        CHECK_MSG(std::fabs(at(registry, crate).x - crateAt) < 0.3f, std::string("and so does what stands on it, which was carried a moment ago: moved ") + std::to_string(at(registry, crate).x - crateAt) + " (" + name + ")");
    }
}

// Halt by hand: a kinematic body's velocity AND spin are zeroed, a body that is not kinematic is not touched (it is not a platform's to stop), and an entity with no body is nothing.
static void testHaltZeroesAKinematicBodyAndLeavesADynamicOneAlone() {
    entt::registry registry;
    const auto kinematic = registry.create();
    registry.emplace<TransformComponent>(kinematic);
    auto& lift = registry.emplace<RigidBodyComponent>(kinematic);
    lift.isKinematic = true;
    lift.velocity = glm::vec3(1.0f, 2.0f, 3.0f);
    lift.angularVelocity = glm::vec3(4.0f, 5.0f, 6.0f);
    MovingPlatformSystem::Halt(registry, kinematic);
    CHECK_MSG(registry.get<RigidBodyComponent>(kinematic).velocity == glm::vec3(0.0f) && registry.get<RigidBodyComponent>(kinematic).angularVelocity == glm::vec3(0.0f), "a kinematic body's velocity and spin are zero");
    const auto crate = makeCrate(registry, glm::vec3(0.0f, 5.0f, 0.0f));
    body(registry, crate).velocity = glm::vec3(1.0f, 2.0f, 3.0f);
    body(registry, crate).angularVelocity = glm::vec3(4.0f, 5.0f, 6.0f);
    MovingPlatformSystem::Halt(registry, crate);
    CHECK_MSG(body(registry, crate).velocity == glm::vec3(1.0f, 2.0f, 3.0f) && body(registry, crate).angularVelocity == glm::vec3(4.0f, 5.0f, 6.0f), "a dynamic body is not stopped by it");
    const auto bare = registry.create();
    MovingPlatformSystem::Halt(registry, bare);   // nothing to stop, and no crash
    CHECK_MSG(!registry.all_of<RigidBodyComponent>(bare), "and an entity with no body is given none");
}

// What Add Component > Moving Platform does (MovingPlatformSystem::Attach): a body that is not there is made, kinematic; a kinematic one is left; a DYNAMIC one is not turned
// kinematic behind its author's back (a crate with a path is a crate that stops being pushed and falling: the review pass found the menu did that, with no word).
static void testAddingAMovingPlatformDoesNotTakeADynamicBodyAway() {
    entt::registry registry;
    const auto bare = registry.create();
    registry.emplace<TransformComponent>(bare).position = glm::vec3(3.0f, 1.0f, 0.0f);
    CHECK_MSG(MovingPlatformSystem::Attach(registry, bare), "a bare entity becomes a platform");
    CHECK_MSG(registry.all_of<RigidBodyComponent>(bare) && registry.get<RigidBodyComponent>(bare).isKinematic, "with a kinematic body made for it");
    const auto& path = registry.get<MovingPlatformComponent>(bare);
    CHECK_MSG(path.waypoints.size() == 2 && path.waypoints[0] == glm::vec3(3.0f, 1.0f, 0.0f) && path.waypoints[1] == glm::vec3(7.0f, 1.0f, 0.0f), "and a path from where it stands, four metres along x");

    const auto crate = makeCrate(registry, glm::vec3(0.0f, 5.0f, 0.0f));
    CHECK_MSG(!MovingPlatformSystem::Attach(registry, crate), "a dynamic crate is given the component and the caller is told its body is not kinematic");
    CHECK_MSG(registry.all_of<MovingPlatformComponent>(crate) && !registry.get<RigidBodyComponent>(crate).isKinematic, "and it is still dynamic: the author's body is not changed");

    const auto lift = registry.create();
    registry.emplace<TransformComponent>(lift);
    registry.emplace<RigidBodyComponent>(lift).isKinematic = true;
    CHECK_MSG(MovingPlatformSystem::Attach(registry, lift) && registry.get<RigidBodyComponent>(lift).isKinematic, "a kinematic body is a platform as it is");
    // Twice is no second component and no new path.
    registry.get<MovingPlatformComponent>(lift).speed = 7.0f;
    MovingPlatformSystem::Attach(registry, lift);
    CHECK_MSG(registry.get<MovingPlatformComponent>(lift).speed == 7.0f, "attached to what already has the component, it changes nothing");
}

static uint64_t tileWorldHash(std::vector<uint64_t>* trail) {
    entt::registry registry;
    const auto build = [&](int which) {
        switch (which) {
        case 0: makeMap(registry, {"..........", "..=====...", ".......//.", "##########"}); break;
        case 1: makeCrate(registry, glm::vec3(2.5f, 5.0f, 0.0f), glm::vec3(1.0f, 0.5f, 1.0f)); break;
        case 2: makeBall(registry, glm::vec3(8.2f, 6.0f, 0.0f), 0.4f); break;
        case 3: makeCrate(registry, glm::vec3(3.2f, 6.5f, 0.0f), glm::vec3(1.5f, 1.0f, 1.0f)); break;
        case 4: makeHull(registry, glm::vec3(5.5f, 7.0f, 0.0f), "Cube", glm::vec3(2.0f, 0.5f, 1.0f), 1.0f); break;
        case 5: {
            const auto platform = makePlatform(registry, {glm::vec3(0.0f, 8.0f, 0.0f), glm::vec3(9.0f, 8.0f, 0.0f)}, 1.5f, true, 10);
            makeCrate(registry, glm::vec3(0.0f, 8.0f + 0.25f + 0.5f + 0.02f, 0.0f));
            (void)platform;
            break;
        }
        default: break;
        }
    };
    for (int which = 0; which <= 5; ++which) build(which);
    // The map's top row is y = 0 at the entity's origin; put it at y = 4 so that its floor row's top is at y = 1 (row 3) and the platforms above are at heights the crates fall to.
    for (auto entity : registry.view<TilemapComponent>()) registry.get<TransformComponent>(entity).position = glm::vec3(0.0f, 4.0f, 0.0f);
    uint64_t last = 0;
    for (int i = 1; i <= 600; ++i) {
        tick(registry, kStep);
        if (trail != nullptr && (i == 1 || i == 60 || i == 300 || i == 600)) trail->push_back(StateHash::Compute(registry));
        last = StateHash::Compute(registry);
    }
    return last;
}

// ---- What the statement-deletion sweep found unobserved (docs/planning/2026-12-06-s35-mutants/README.md, "The sweep"): the pure module at its edges ----------------------------------------

static int distinctPoints(const TileGrid::Manifold& manifold) {
    int distinct = 0;
    for (int i = 0; i < manifold.count; ++i) {
        bool seen = false;
        for (int j = 0; j < i; ++j) seen = seen || manifold.points[i].position == manifold.points[j].position;
        if (!seen) ++distinct;
    }
    return distinct;
}

static void testTheSpreadRepeatsNoPointAndDoesNotDependOnTheOrderTheCellsWereWalkedIn() {
    // A run along one line (a capsule lying on a floor): there is no width to be wide in, and the four kept are four DIFFERENT points, the two ends among them, whichever end was met first.
    for (const bool ascending : {true, false}) {
        TileGrid::Manifold manifold;
        for (int i = 0; i < 6; ++i) manifold.Add(contactAt(static_cast<float>(ascending ? i : 5 - i), 0.0f, 0.0f, 0.01f));
        manifold.Finish();
        CHECK_EQ(manifold.count, 4);
        CHECK_MSG(distinctPoints(manifold) == 4, std::string("four different points of a line, walked ") + (ascending ? "up" : "down"));
        CHECK_MSG(hasPoint(manifold, 0.0f, 0.0f) && hasPoint(manifold, 5.0f, 0.0f), "with both ends");
    }
    // The fourth point is the one that makes the biggest hull with the first three, and a hull of four points may be a TRIANGLE with the first point inside it: p0 (the deepest) at the origin, p1
    // and p2 six along each axis, and three candidates. qA is inside their triangle (its hull is that triangle, 36). qF makes a convex quadrilateral of 45 (twice the area). qC, beyond the
    // origin, has p0 inside ITS triangle with p1 and p2: that triangle is 48, which only the triangle route of the area finds (the one diagonal that separates the others gives 42).
    {
        TileGrid::Manifold manifold;
        manifold.Add(contactAt(0.0f, 0.0f, 0.0f, 0.02f));
        manifold.Add(contactAt(6.0f, 0.0f, 0.0f, 0.01f));
        manifold.Add(contactAt(0.0f, 0.0f, 6.0f, 0.01f));
        manifold.Add(contactAt(1.0f, 0.0f, 1.0f, 0.01f));      // qA
        manifold.Add(contactAt(3.75f, 0.0f, 3.75f, 0.01f));    // qF
        manifold.Add(contactAt(-1.0f, 0.0f, -1.0f, 0.01f));    // qC
        manifold.Finish();
        CHECK_EQ(manifold.count, 4);
        CHECK_MSG(hasPoint(manifold, -1.0f, -1.0f) && !hasPoint(manifold, 1.0f, 1.0f) && !hasPoint(manifold, 3.75f, 3.75f), "the fourth point is the one that makes the biggest hull, which here has the first point inside it");
    }
    // The same set of equally deep points in any order gives the same four, when the points do not tie in a distance (a tie goes to the earlier candidate, which is the walk's order and
    // is the contract): a scatter whose x is one of four columns (so that the FIRST point, "the lowest position: x, then y, then z", is decided by y among several) and whose y is
    // random, a hundred of them, three orders each (as added, reversed, and rotated by a third), compared as sets, on a plane whose normal is z.
    uint32_t seed = 12345u;
    const auto next = [&seed]() { seed = seed * 1664525u + 1013904223u; return (seed >> 16) & 0x7FFFu; };
    int compared = 0, differing = 0;
    for (int round = 0; round < 100; ++round) {
        std::vector<glm::vec3> points;
        const int count = 6 + static_cast<int>(next() % 7u);
        while (static_cast<int>(points.size()) < count) {
            const float cx = static_cast<float>(next() % 4u);   // drawn in this order: the arguments of a constructor are evaluated in an order the compilers choose
            const float cy = static_cast<float>(next() % 4000u) / 1000.0f;
            const glm::vec3 candidate(cx, cy, 0.0f);
            if (std::find(points.begin(), points.end(), candidate) == points.end()) points.push_back(candidate);
        }
        std::vector<std::vector<glm::vec3>> orders(3, points);
        std::reverse(orders[1].begin(), orders[1].end());
        std::rotate(orders[2].begin(), orders[2].begin() + count / 3, orders[2].end());
        std::vector<std::vector<glm::vec3>> chosen;
        for (const auto& order : orders) {
            TileGrid::Manifold manifold;
            for (const glm::vec3& point : order) manifold.Add(contactAt(point.x, point.y, point.z, 0.01f, glm::vec3(0.0f, 0.0f, 1.0f)));
            manifold.Finish();
            std::vector<glm::vec3> kept;
            for (int i = 0; i < manifold.count; ++i) kept.push_back(manifold.points[i].position);
            std::sort(kept.begin(), kept.end(), [](const glm::vec3& a, const glm::vec3& b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
            chosen.push_back(kept);
        }
        ++compared;
        if (!(chosen[0] == chosen[1] && chosen[1] == chosen[2])) ++differing;
    }
    // Not none: when the fourth point is one of several INSIDE the triangle of the first three they all make the same area and the earlier candidate wins, which is the contract (3 of 100
    // here). The first point chosen by the lowest position and not the first met is what keeps it that few: with y out of that comparison 64 of the 100 differ.
    CHECK_MSG(differing * 20 <= compared, std::to_string(differing) + " of " + std::to_string(compared) + " scatters kept other points when the cells were walked in another order (interior ties are 3 of 100)");
}

static void testTheManifoldKeepsTheDeeperOfOnePointAndReducesAFullListToWhatHoldsTheRun() {
    // Two cells that report one point: the deeper depth is kept, whichever came first.
    for (const bool deepFirst : {true, false}) {
        TileGrid::Manifold manifold;
        manifold.Add(contactAt(1.0f, 0.0f, 0.0f, deepFirst ? 0.05f : 0.01f));
        manifold.Add(contactAt(1.0f, 0.0f, 0.0f, deepFirst ? 0.01f : 0.05f));
        manifold.Finish();
        CHECK_MSG(manifold.count == 1 && std::fabs(manifold.points[0].penetration - 0.05f) < 1.0e-6f, "the deeper of one point is the one kept: " + std::to_string(manifold.points[0].penetration));
    }
    // A full list keeps what holds the run, wherever that is: the first entry is the deepest of thirty-two, and a deeper one arrives; the reduction keeps the deep first entry
    // (it is the lowest of the run) and the newcomer is added to it.
    {
        TileGrid::Manifold manifold;
        manifold.Add(contactAt(0.0f, 0.0f, 0.0f, 0.03f));
        for (int i = 1; i < 32; ++i) manifold.Add(contactAt(static_cast<float>(i), 0.0f, 0.0f, 0.01f));
        manifold.Add(contactAt(100.0f, 0.0f, 0.0f, 0.04f));
        manifold.Finish();
        CHECK_MSG(hasPoint(manifold, 0.0f, 0.0f) || hasPoint(manifold, 100.0f, 0.0f), "the deep first point is among the kept (it is a hull vertex of the run: the lowest)");
        CHECK_MSG(hasPoint(manifold, 0.0f, 0.0f) && hasPoint(manifold, 100.0f, 0.0f), "and so is the one that arrived: the list was reduced, and the first was not what was lost");
    }
    // A manifold that is finished, added to and finished again is the second set, not a mixture: a speculative one that gains a touching candidate stops being speculative.
    {
        TileGrid::Manifold manifold;
        manifold.Add(contactAt(0.0f, 0.0f, 0.0f, -0.1f));
        manifold.Finish();
        CHECK_MSG(manifold.speculative && manifold.count == 1, "one gap is one speculative contact");
        manifold.Add(contactAt(2.0f, 0.0f, 0.0f, 0.01f));
        manifold.Finish();
        CHECK_MSG(!manifold.speculative && manifold.count == 1 && manifold.points[0].position.x == 2.0f, "and a touching one after it is the contact, no longer speculative");
    }
    // A speculative contact with no reference point is at the MEAN of the candidates that are as near as the nearest and face the same way: the shallower one, and the one that faces
    // elsewhere, are not in it.
    {
        TileGrid::Manifold manifold;
        manifold.Add(contactAt(0.0f, 0.0f, 0.0f, -0.1f));
        manifold.Add(contactAt(2.0f, 0.0f, 0.0f, -0.1f));
        manifold.Add(contactAt(10.0f, 0.0f, 0.0f, -0.5f));                                   // farther: not as near as the nearest
        manifold.Add(contactAt(20.0f, 0.0f, 0.0f, -0.1f, glm::vec3(1.0f, 0.0f, 0.0f)));     // as near, facing elsewhere
        manifold.Finish();
        CHECK_MSG(manifold.speculative && manifold.count == 1 && std::fabs(manifold.points[0].position.x - 1.0f) < 1.0e-5f,
                  "the one speculative contact is at the mean of the two that agree: x = " + std::to_string(manifold.points[0].position.x));
    }
}

static void testTheModuleRefusesAMapItCannotCollideAndTheInputsThatAreNotNumbers() {
    TilemapComponent solid = mapFrom({"##"});
    const TilemapColliderComponent collider = colliderFor(false);
    const float nan = std::nanf("");
    // A thickness that is not a positive number, or a map with no cells, is not a collider: no box, no range, no point, no contact, no reference point, no ray.
    for (const int which : {0, 1, 2}) {
        TilemapComponent map = solid;
        TilemapColliderComponent bad = collider;
        if (which == 0) bad.thickness = 0.0f;
        if (which == 1) bad.thickness = nan;
        if (which == 2) { map.width = 0; map.height = 0; }
        CHECK_MSG(!TileGrid::Valid(map, bad), "not valid");
        CHECK_MSG(TileGrid::LocalMin(map, bad) == glm::vec3(0.0f) && TileGrid::LocalMax(map, bad) == glm::vec3(0.0f), "no box");
        uint32_t c0 = 7, r0 = 7, c1 = 7, r1 = 7;
        if (which == 2) CHECK_MSG(!TileGrid::CellRange(map, glm::vec2(0.0f, -1.0f), glm::vec2(1.0f, 0.0f), c0, r0, c1, r1), "no cells under anything in a map with none");
        CHECK_MSG(!TileGrid::ContainsPoint(map, bad, glm::vec3(0.5f, -0.5f, 0.0f)), "no point inside");
        TileGrid::Manifold manifold;
        CollisionSAT::Obb box;
        box.centre = glm::vec3(0.5f, -0.5f, 0.0f);
        box.halfExtent = glm::vec3(0.4f);
        TileGrid::CollideObb(map, bad, box, TileGrid::Options{}, manifold);
        TileGrid::CollideCapsule(map, bad, glm::vec3(0.5f, -0.5f, 0.0f), glm::vec3(0.5f, -0.5f, 0.0f), 0.3f, TileGrid::Options{}, manifold);
        manifold.Finish();
        CHECK_MSG(manifold.count == 0 && !manifold.hasReference, "no contact and no reference point set on a manifold that was never asked");
        float distance = 0.0f;
        glm::vec3 normal(0.0f);
        CHECK_MSG(!TileGrid::Raycast(map, bad, glm::vec3(0.5f, 3.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 10.0f, distance, normal), "no ray hit");
    }
    // A shape that is not a number is not collided, and does not leave a reference point of NaN on the manifold.
    {
        TileGrid::Manifold manifold;
        TileGrid::CollideCapsule(solid, collider, glm::vec3(nan, 0.0f, 0.0f), glm::vec3(0.0f), 0.3f, TileGrid::Options{}, manifold);
        TileGrid::CollideCapsule(solid, collider, glm::vec3(0.5f, 0.0f, 0.0f), glm::vec3(0.5f, 0.0f, 0.0f), nan, TileGrid::Options{}, manifold);
        TileGrid::CollideCapsule(solid, collider, glm::vec3(0.5f, 0.0f, 0.0f), glm::vec3(0.5f, 0.0f, 0.0f), -1.0f, TileGrid::Options{}, manifold);
        CHECK_MSG(!manifold.hasReference && manifold.candidates() == 0, "a capsule with a NaN end, a NaN radius or a negative one asks nothing");
        TileGrid::CollideHull(solid, collider, CollisionHull::Instance{}, TileGrid::Options{}, manifold);
        CHECK_MSG(!manifold.hasReference && manifold.candidates() == 0, "a hull that is not there asks nothing");
        float distance = 0.0f;
        glm::vec3 normal(0.0f);
        CHECK(!TileGrid::Raycast(solid, collider, glm::vec3(nan, 3.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 10.0f, distance, normal));
        CHECK(!TileGrid::Raycast(solid, collider, glm::vec3(0.5f, 3.0f, 0.0f), glm::vec3(0.0f, nan, 0.0f), 10.0f, distance, normal));
        CHECK(!TileGrid::Raycast(solid, collider, glm::vec3(0.5f, 3.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), -1.0f, distance, normal));
        CHECK_MSG(!TileGrid::ContainsPoint(solid, collider, glm::vec3(nan, -0.5f, 0.0f)), "a point that is not a number is nowhere");
    }
    // The margin is a distance and not a number that can be taken as one: a NaN or a negative margin is no margin, so that the cells under the shape are still the cells it touches
    // (a negative one used to be able to empty the range of a shape that is inside a cell).
    {
        for (const float margin : {nan, -5.0f}) {
            TileGrid::Options options;
            options.margin = margin;
            TileGrid::Manifold manifold;
            TileGrid::CollideCapsule(solid, collider, glm::vec3(0.5f, -0.4f, 0.0f), glm::vec3(0.5f, -0.4f, 0.0f), 0.3f, options, manifold);
            manifold.Finish();
            CHECK_MSG(manifold.count >= 1, "a ball resting in a cell is held by it whatever the margin says: " + std::to_string(margin));
        }
    }
    // A point is inside the slab, not past its thickness, and on the edge it belongs to the cell to its right and below (the range of a point is one cell: documented).
    CHECK_MSG(TileGrid::ContainsPoint(solid, collider, glm::vec3(0.5f, -0.5f, 0.99f)), "inside the slab in z");
    CHECK_MSG(!TileGrid::ContainsPoint(solid, collider, glm::vec3(0.5f, -0.5f, 1.01f)), "and not past half the thickness");
    {
        const TilemapComponent holes = mapFrom({"#."});
        uint32_t cell = 99;
        CHECK_MSG(TileGrid::ContainsPoint(holes, collider, glm::vec3(0.5f, -0.5f, 0.0f), &cell) && cell == 0u, "a point names its cell");
        CHECK_MSG(!TileGrid::ContainsPoint(holes, collider, glm::vec3(1.0f, -0.5f, 0.0f)), "on the edge between a solid cell and an empty one on its right the point is the right-hand cell's: outside");
        CHECK_MSG(TileGrid::ContainsPoint(holes, collider, glm::vec3(0.0f, -0.5f, 0.0f)), "and at the map's own left edge it is in the first cell");
        CHECK_MSG(!TileGrid::ContainsPoint(holes, collider, glm::vec3(-0.01f, -0.5f, 0.0f)) && !TileGrid::ContainsPoint(holes, collider, glm::vec3(2.01f, -0.5f, 0.0f)), "outside the map");
    }
    // A table entry of Empty is a hole whatever the cell's flip bits say, and carries none of them.
    {
        TilemapComponent map;
        map.atlasColumns = 2;
        map.atlasRows = 1;
        map.Resize(1, 1);
        map.Set(0, 0, TilemapComponent::MakeCell(1, true, true));
        TilemapColliderComponent table;
        table.shapes = {static_cast<uint8_t>(TileShape::Solid), static_cast<uint8_t>(TileShape::Empty)};
        const TileGrid::ShapeInfo info = TileGrid::ShapeAt(map, table, 0, 0);
        CHECK_MSG(info.shape == TileShape::Empty && !info.flipH && !info.flipV, "an Empty entry is an empty cell with no flips");
    }
}

// The speculative margin reaches a cell on EVERY side of the shape: a ball a third of a metre short of a wall on its right, and on its left, is given the wall's contact (a gap), and with no
// margin it is given none.
static void testTheMarginReachesTheCellsOnBothSides() {
    const TilemapColliderComponent collider = colliderFor(false);
    for (const bool wallOnTheRight : {true, false}) {
        const TilemapComponent map = mapFrom({wallOnTheRight ? ".#" : "#."});
        const glm::vec3 centre = wallOnTheRight ? glm::vec3(0.4f, -0.5f, 0.0f) : glm::vec3(1.6f, -0.5f, 0.0f);
        for (const float margin : {0.5f, 0.0f}) {
            TileGrid::Options options;
            options.margin = margin;
            TileGrid::Manifold manifold;
            TileGrid::CollideCapsule(map, collider, centre, centre, 0.3f, options, manifold);
            manifold.Finish();
            if (margin > 0.0f) CHECK_MSG(manifold.count == 1 && manifold.speculative && manifold.points[0].penetration < 0.0f, std::string("the wall on the ") + (wallOnTheRight ? "right" : "left") + " is a speculative contact");
            else CHECK_MSG(manifold.count == 0, std::string("and with no margin the wall on the ") + (wallOnTheRight ? "right" : "left") + " is not asked");
        }
    }
    // The other axis, and a box: the cell above and the cell below, a third of a metre away, with the margin of a half.
    for (const bool wallAbove : {true, false}) {
        const TilemapComponent map = mapFrom(wallAbove ? std::vector<std::string>{"#", ".", "."} : std::vector<std::string>{".", ".", "#"});
        const glm::vec3 centre = wallAbove ? glm::vec3(0.5f, -1.7f, 0.0f) : glm::vec3(0.5f, -1.3f, 0.0f);   // a wall's face at y = -1 (above) or at y = -2 (below), a gap of 0.4 from the box
        CollisionSAT::Obb box;
        box.centre = centre;
        box.halfExtent = glm::vec3(0.3f);
        TileGrid::Options options;
        options.margin = 0.5f;
        TileGrid::Manifold manifold;
        TileGrid::CollideObb(map, collider, box, options, manifold);
        manifold.Finish();
        CHECK_MSG(manifold.count >= 1, std::string("a box a gap from the wall ") + (wallAbove ? "above" : "below") + " it has the wall's contact");
    }
    // A run of equally deep points whose DEEPEST is not the lowest in position keeps the deepest: the centre of a 5 x 5 run that is deeper by a hundredth is among the four kept (the lowest
    // position wins only among points that are as deep as the deepest, to a ten-thousandth).
    {
        TileGrid::Manifold manifold;
        for (int x = 0; x < 5; ++x) {
            for (int z = 0; z < 5; ++z) manifold.Add(contactAt(static_cast<float>(x), 0.0f, static_cast<float>(z), (x == 2 && z == 2) ? 0.02f : 0.01f));
        }
        manifold.Finish();
        CHECK_MSG(manifold.count == 4 && hasPoint(manifold, 2.0f, 2.0f), "the deepest point of a run is where the choice begins, wherever it is");
    }
}

// The faces a cell can have covered are the faces it HAS: a one-way slab has no underside to the cell below, a slope has two legs and no more (the bits are left, right, top, bottom).
static void testACellCanOnlyHaveCoveredTheFacesItHas() {
    const TilemapColliderComponent collider = colliderFor(true);
    const auto mask = [&](const TilemapComponent& map, uint32_t column, uint32_t row) { return TileGrid::CoveredFaces(map, collider, column, row, TileGrid::ShapeAt(map, collider, column, row)); };
    // A one-way slab on a solid: the solid does not cover its underside (the slab is the top quarter of its cell, the underside faces the air of its own cell).
    CHECK_MSG(mask(mapFrom({"=", "#"}), 0, 0) == 0u, "a one-way tile over a solid has nothing covered");
    // Between two solids it has its two sides covered, and the solid above it covers its top.
    CHECK_MSG(mask(mapFrom({"#=#"}), 1, 0) == 3u, "a one-way tile between solids has its left and right faces covered (bits 0 and 1)");
    CHECK_MSG(mask(mapFrom({"#", "=", "#"}), 0, 1) == 4u, "and with a solid above it, its top (bit 2) and nothing below it");
    // A solid has all four.
    CHECK_MSG(mask(mapFrom({".#.", "###", ".#."}), 1, 1) == 15u, "a solid among solids has all four");
    // An unflipped slope (high on the right) has its right and its bottom legs: the solid to its right and the one below cover them; the one to its left covers nothing of it.
    CHECK_MSG(mask(mapFrom({"..", "#/", ".#"}), 1, 1) == 8u, "a slope's bottom leg is covered by the solid below it, and the solid on its left (which would be its low end) covers nothing: " + std::to_string(mask(mapFrom({"..", "#/", ".#"}), 1, 1)));
    CHECK_MSG(mask(mapFrom({"/#", "##"}), 0, 0) == 10u, "and with a solid on its right as well, both legs (bits 1 and 3)");
    // Mirrored left to right, the vertical leg is on the left; hung from the ceiling, the horizontal one is on top.
    CHECK_MSG(mask(mapFrom({"#\\", ".#"}), 1, 0) == 9u, "a flipped slope has its LEFT leg and its bottom leg (bits 0 and 3)");
    CHECK_MSG(mask(mapFrom({".", "r"}), 0, 1) == 0u, "a ceiling slope with nothing above it and nothing beside it has none covered");
    CHECK_MSG(mask(mapFrom({"##", "#r"}), 1, 1) == 4u, "a ceiling slope has its TOP leg (bit 2) covered by the solid above it; its other leg is on the right, where the map ends");
}

// The seam rule at its three edges, by hand (ApplySeamRule): a normal that points INTO a covered face is left alone, a contact that is not ON the face is left alone, and what is
// projected is left a unit normal. The cell is (1, 0) of a row of two solids: its left face is covered by the cell beside it.
static void testTheSeamRuleLeavesWhatIsNotOnTheFaceAndWhatPointsInward() {
    const TilemapComponent map = mapFrom({"##"});
    const TilemapColliderComponent collider = colliderFor(false);
    const TileGrid::ShapeInfo info = TileGrid::ShapeAt(map, collider, 1, 0);
    // On the face (x = 1) with a normal that leans out of it (-0.6, 0.8): the part out of the face goes, what is left is (0, 1), unit.
    {
        glm::vec3 normal(-0.6f, 0.8f, 0.0f);
        CHECK(TileGrid::ApplySeamRule(map, collider, 1, 0, info, glm::vec3(1.0f, -0.4f, 0.0f), normal));
        CHECK_MSG(std::fabs(normal.x) < 1.0e-6f && std::fabs(normal.y - 1.0f) < 1.0e-6f && std::fabs(glm::length(normal) - 1.0f) < 1.0e-6f, "projected and unit: " + std::to_string(normal.x) + ", " + std::to_string(normal.y));
    }
    // A normal that leans the OTHER way (into the cell: (+0.6, 0.8)) points out of no covered face: unchanged.
    {
        glm::vec3 normal(0.6f, 0.8f, 0.0f);
        CHECK(TileGrid::ApplySeamRule(map, collider, 1, 0, info, glm::vec3(1.0f, -0.4f, 0.0f), normal));
        CHECK_MSG(normal == glm::vec3(0.6f, 0.8f, 0.0f), "a normal that points into the cell is the shape's own: unchanged");
    }
    // The same leaning normal at a position a tenth of a cell from the face is not ON it: unchanged.
    {
        glm::vec3 normal(-0.6f, 0.8f, 0.0f);
        CHECK(TileGrid::ApplySeamRule(map, collider, 1, 0, info, glm::vec3(1.1f, -0.4f, 0.0f), normal));
        CHECK_MSG(normal == glm::vec3(-0.6f, 0.8f, 0.0f), "a contact off the face keeps the normal it has");
        glm::vec3 above(-0.6f, 0.8f, 0.0f);
        CHECK(TileGrid::ApplySeamRule(map, collider, 1, 0, info, glm::vec3(1.0f, 0.5f, 0.0f), above));
        CHECK_MSG(above == glm::vec3(-0.6f, 0.8f, 0.0f), "nor is one level with the face but a half cell above the cell");
    }
    // A normal straight out of the covered face is no contact at all, on the face or in front of it (a speculative contact is placed between the shapes, a tenth from the face).
    {
        glm::vec3 onFace(-1.0f, 0.0f, 0.0f);
        CHECK(!TileGrid::ApplySeamRule(map, collider, 1, 0, info, glm::vec3(1.0f, -0.4f, 0.0f), onFace));
        glm::vec3 apart(-1.0f, 0.0f, 0.0f);
        CHECK_MSG(!TileGrid::ApplySeamRule(map, collider, 1, 0, info, glm::vec3(0.9f, -0.4f, 0.0f), apart), "a face's own normal is not a contact where the shape is a tenth of a cell short of it either");
    }
}

// The walk of a ray over the cells agrees with an exhaustive search: every non-empty cell is asked the same exact question the walk asks, and the nearest answer taken. Seeded maps of
// the four shapes with flips, rays from inside, outside, along an axis and through corners; the DISTANCE must agree to 1e-4, and where the nearest is not tied the cell, the normal and
// whether the ray began inside must agree too. This is the test of the walk (its boundaries, its ties, its limit), as the cell tests are of the shapes.
static void testTheRayWalkAgreesWithAnExhaustiveSearchOverSeededMaps() {
    uint32_t seed = 987654321u;
    const auto next = [&seed]() { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; };
    const auto unit = [&next]() { return static_cast<float>(next() & 0xFFFFu) / 65535.0f; };
    int rays = 0, hits = 0, disagreements = 0, compared = 0, grazes = 0;
    std::string firstProblem;
    for (int round = 0; round < 80; ++round) {
        TilemapComponent map;
        map.atlasColumns = 4;
        map.atlasRows = 1;
        const uint32_t width = 1 + next() % 12u, height = 1 + next() % 9u;
        map.Resize(width, height);
        for (uint32_t row = 0; row < height; ++row) {
            for (uint32_t column = 0; column < width; ++column) {
                const uint32_t pick = next() % 6u;
                if (pick < 2) continue;   // a third of them are empty
                const bool flipH = (next() & 1u) != 0u;
                const bool flipV = (next() & 1u) != 0u;
                map.Set(column, row, TilemapComponent::MakeCell(pick - 2, flipH, flipV));
            }
        }
        TilemapColliderComponent collider;
        collider.thickness = round % 3 == 0 ? 1.0f : 2.0f;
        collider.shapes = {static_cast<uint8_t>(TileShape::Solid), static_cast<uint8_t>(TileShape::OneWayTop), static_cast<uint8_t>(TileShape::Slope45), static_cast<uint8_t>(TileShape::Solid)};
        for (int i = 0; i < 40; ++i) {
            // Every draw is its own statement: the arguments of a call are evaluated in an order the compiler chooses, and this test's rays are the same on GCC and on Clang.
            const float ox = unit() * (static_cast<float>(width) + 6.0f) - 3.0f;
            const float oy = -(unit() * (static_cast<float>(height) + 6.0f) - 3.0f);
            const float oz = unit() * 3.0f - 1.5f;
            glm::vec3 origin(ox, oy, oz);
            glm::vec3 direction;
            switch (next() % 7u) {
            case 0: { const float sign = next() % 2u ? 1.0f : -1.0f; direction = glm::vec3(sign, 0.0f, 0.0f); origin.y = -std::floor(unit() * height) - 0.5f; break; }
            case 1: { const float sign = next() % 2u ? 1.0f : -1.0f; direction = glm::vec3(0.0f, sign, 0.0f); origin.x = std::floor(unit() * width) + 0.5f; break; }
            case 2: {   // through corners
                const float sx = next() % 2u ? 1.0f : -1.0f;
                const float sy = next() % 2u ? 1.0f : -1.0f;
                direction = glm::normalize(glm::vec3(sx, sy, 0.0f));
                origin = glm::vec3(std::floor(origin.x) + 0.5f, std::floor(origin.y) - 0.5f, 0.0f);
                break;
            }
            case 3: {   // along z, from outside the slab
                const float sign = next() % 2u ? 1.0f : -1.0f;
                const float ax = unit() * static_cast<float>(width);
                const float ay = -unit() * static_cast<float>(height);
                direction = glm::vec3(0.0f, 0.0f, sign);
                origin = glm::vec3(ax, ay, sign > 0.0f ? -3.0f : 3.0f);
                break;
            }
            default: {
                const float dx = unit() * 2.0f - 1.0f;
                const float dy = unit() * 2.0f - 1.0f;
                const float dz = (unit() * 2.0f - 1.0f) * 0.4f;
                direction = glm::normalize(glm::vec3(dx, dy, dz));
                break;
            }
            }
            // A quarter of the axis-parallel rays begin outside the map's box on an axis they never leave (they miss), and a quarter of the rest on the far side of the map going away from it.
            if (direction.z == 0.0f && direction.y == 0.0f && (next() & 3u) == 0u) origin.y = (next() & 1u) ? 1.5f : -static_cast<float>(height) - 1.5f;
            if (direction.z == 0.0f && direction.x == 0.0f && (next() & 3u) == 0u) origin.x = (next() & 1u) ? -1.5f : static_cast<float>(width) + 1.5f;
            const float maxDistance = 1.0f + unit() * 30.0f;
            float distance = 0.0f;
            glm::vec3 normal(0.0f);
            bool startsInside = false;
            uint32_t cell = TileGrid::kNoCell;
            const bool walked = TileGrid::Raycast(map, collider, origin, direction, maxDistance, distance, normal, &startsInside, &cell);
            // The exhaustive search.
            bool found = false;
            float best = 0.0f;
            int ties = 0;
            glm::vec3 bestNormal(0.0f);
            bool bestInside = false;
            uint32_t bestCell = TileGrid::kNoCell;
            for (uint32_t row = 0; row < height; ++row) {
                for (uint32_t column = 0; column < width; ++column) {
                    const TileGrid::ShapeInfo info = TileGrid::ShapeAt(map, collider, column, row);
                    if (info.shape == TileShape::Empty) continue;
                    TileGrid::CellShape shape;
                    if (!TileGrid::CellShapeOf(collider, column, row, info, shape)) continue;
                    const RayGeometry::Hit hit = shape.box ? RayGeometry::RayObb(origin, direction, maxDistance, shape.obb.centre, shape.obb.axes, shape.obb.halfExtent)
                                                           : RayGeometry::RayConvexPiece(origin, direction, maxDistance, shape.hull);
                    if (!hit.hit) continue;
                    if (!found || hit.t < best - 1.0e-5f) { found = true; best = hit.t; ties = 1; bestNormal = hit.normal; bestInside = hit.startsInside; bestCell = row * map.width + column; }
                    else if (hit.t <= best + 1.0e-5f) ++ties;
                }
            }
            ++rays;
            if (found) ++hits;
            bool agrees = walked == found;
            if (agrees && found) {
                agrees = std::fabs(distance - best) < 1.0e-4f;
                if (agrees && ties == 1) agrees = cell == bestCell && startsInside == bestInside && glm::length(normal - bestNormal) < 1.0e-3f;
                ++compared;
            }
            if (!agrees && found && (!walked || distance > best)) {
                // The one disagreement that is allowed: the search found a cell the ray touches only at a corner of the lattice (a ray through the corner of four cells visits the two
                // the walk goes through, and the tie rule of ARCHITECTURE.md 7q says which of the other two is not visited: a graze, no part of the ray is inside it).
                const glm::vec3 where = origin + direction * best;
                const bool onCorner = std::fabs(where.x - std::round(where.x)) < 2.0e-3f && std::fabs(where.y - std::round(where.y)) < 2.0e-3f;
                if (onCorner) { agrees = true; ++grazes; }
            }
            if (!agrees) {
                ++disagreements;
                if (firstProblem.empty()) {
                    char text[320];
                    std::snprintf(text, sizeof(text), "round %d ray %d: origin (%.3f %.3f %.3f) direction (%.3f %.3f %.3f) max %.2f on a %ux%u map: walked %d at %.5f cell %u, searched %d at %.5f cell %u",
                                  round, i, origin.x, origin.y, origin.z, direction.x, direction.y, direction.z, maxDistance, width, height, walked ? 1 : 0, distance, cell, found ? 1 : 0, best, bestCell);
                    firstProblem = text;
                }
            }
        }
    }
    CHECK_MSG(disagreements == 0, std::to_string(disagreements) + " of " + std::to_string(rays) + " rays disagree with the search; the first: " + firstProblem);
    CHECK_MSG(hits > rays / 5 && compared > rays / 5, "and the rays are not all misses: " + std::to_string(hits) + " hits of " + std::to_string(rays));
    CHECK_MSG(grazes < rays / 50, "and the corner grazes the walk passes are few: " + std::to_string(grazes) + " of " + std::to_string(rays));
    std::printf("ray walk against exhaustive search: %d rays, %d hits, %d compared cell by cell, %d corner grazes the walk does not visit\n", rays, hits, compared, grazes);
}

// What the platform system is asked to do with a state it must not trust, and what it says when it cannot do its job: found by the statement-deletion sweep.
static size_t platformWarnings() {
    size_t count = 0;
    for (const Log::Entry& entry : Log::Snapshot()) count += entry.level == Log::Level::Warning && entry.category == "MovingPlatform" ? 1u : 0u;
    return count;
}

static void testAPlatformSaysOnceWhyItDoesNotMoveAndTrustsNoState() {
    // A platform that is not kinematic is skipped, and says so ONCE per entity and scene; a new scene says it again; the memory of what has been said is bounded.
    {
        Log::Clear();
        entt::registry registry;
        const auto platform = makePlatform(registry, {glm::vec3(0.0f), glm::vec3(4.0f, 0.0f, 0.0f)}, 1.0f, true);
        registry.get<RigidBodyComponent>(platform).isKinematic = false;
        registry.ctx().emplace<SceneGeneration>();
        for (int i = 0; i < 5; ++i) MovingPlatformSystem::Update(registry, 0.1f);
        CHECK_MSG(platformWarnings() == 1u, "five ticks of a platform that cannot move say so once: " + std::to_string(platformWarnings()));
        CHECK_MSG(registry.get<TransformComponent>(platform).position == glm::vec3(0.0f), "and it has not moved");
        registry.ctx().get<SceneGeneration>().value += 1;
        MovingPlatformSystem::Update(registry, 0.1f);
        CHECK_MSG(platformWarnings() == 2u, "a new scene says it again: " + std::to_string(platformWarnings()));
        Log::Clear();
        entt::registry crowd;
        for (int i = 0; i < 70; ++i) (void)makePlatform(crowd, {glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f)}, 1.0f, true);
        for (auto e : crowd.view<RigidBodyComponent>()) crowd.get<RigidBodyComponent>(e).isKinematic = false;
        MovingPlatformSystem::Update(crowd, 0.1f);
        MovingPlatformSystem::Update(crowd, 0.1f);
        CHECK_MSG(platformWarnings() > 70u, "seventy that cannot move each say so, and the memory is forgotten when it is full (64), so they say it again on the next tick (140 here): " + std::to_string(platformWarnings()));
        Log::Clear();
    }
    // The pure functions with a path that has no segment, and a segment past the end.
    {
        const std::vector<glm::vec3> one = {glm::vec3(5.0f)};
        glm::vec3 from(7.0f), to(7.0f);
        MovingPlatformSystem::SegmentEnds(one, false, 3, from, to);
        CHECK_MSG(from == glm::vec3(0.0f) && to == glm::vec3(0.0f), "a path of one point has no segment: both ends zero");
        CHECK_EQ(MovingPlatformSystem::SegmentCount(1, false), 0u);
        const std::vector<glm::vec3> path = {glm::vec3(0.0f), glm::vec3(4.0f, 0.0f, 0.0f), glm::vec3(4.0f, 3.0f, 0.0f)};
        glm::vec3 wrapped(0.0f), direct(0.0f), other(0.0f);
        MovingPlatformSystem::SegmentEnds(path, true, 4 + 1, wrapped, other);
        MovingPlatformSystem::SegmentEnds(path, true, 1, direct, other);
        CHECK_MSG(wrapped == direct, "a segment past the end is the one it wraps to");
        // A state past the end of the segments is stored wrapped, and a speed or a tick that is not a positive number moves nothing, even two negatives, or a product that overflows.
        MovingPlatformComponent state;
        state.waypoints = path;
        state.segment = 5;
        MovingPlatformSystem::Advance(state, 0.0f);
        CHECK_MSG(state.segment == 1u, "a segment of 5 in a path of 4 is stored as 1: " + std::to_string(state.segment));
        MovingPlatformComponent odd;
        odd.waypoints = path;
        odd.speed = -2.0f;
        MovingPlatformSystem::Advance(odd, -1.0f);
        CHECK_MSG(odd.segment == 0u && odd.along == 0.0f, "a negative speed and a negative tick do not make a positive move");
        // A loop of three points has three segments, which a thousand and twenty-four whole segments would leave at the second (1024 = 1 mod 3): a move that overflowed is no move.
        MovingPlatformComponent overflow;
        overflow.waypoints = {glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(1.0f, 1.0f, 0.0f)};
        overflow.pingPong = false;
        overflow.speed = 1.0e30f;
        MovingPlatformSystem::Advance(overflow, 1.0e30f);
        CHECK_MSG(overflow.segment == 0u && overflow.along == 0.0f, "nor does a product that is not a number of metres: " + std::to_string(overflow.segment));
        odd.speed = std::nanf("");
        MovingPlatformSystem::Advance(odd, 1.0f);
        CHECK_MSG(odd.segment == 0u && odd.along == 0.0f, "nor a speed that is NaN");
        // A zero-length segment is left at distance 0, not at the distance the state said: B and C coincide, so segment 1 is no length at all.
        MovingPlatformComponent flat;
        flat.waypoints = {glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(3.0f, 0.0f, 0.0f)};
        flat.pingPong = false;
        flat.speed = 1.0f;
        flat.segment = 1;
        flat.along = 0.7f;   // the state of a hand-written file: 0.7 along a segment that has no length
        MovingPlatformSystem::Advance(flat, 0.5f);
        CHECK_MSG(flat.segment == 2u && std::fabs(flat.along - 0.5f) < 1.0e-6f, "a zero-length segment is passed at distance 0: the next one has 0.5 of the step, not the 0.7 the state held: " + std::to_string(flat.along));
    }
    // Update trusts no path: one waypoint is not a path (the platform stays where it is, and does not go to the origin), a waypoint that is NaN does not put NaN in the transform, a parent
    // that has no world matrix is no parent, and a parent that has one carries the waypoints into the world.
    {
        entt::registry registry;
        const auto single = makePlatform(registry, {glm::vec3(5.0f, 1.0f, 2.0f)}, 1.0f, true);
        const auto broken = makePlatform(registry, {glm::vec3(std::nanf(""), 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f)}, 1.0f, true);
        registry.get<TransformComponent>(broken).position = glm::vec3(2.0f, 2.0f, 2.0f);
        const auto parentless = registry.create();
        registry.emplace<TransformComponent>(parentless);
        const auto orphan = makePlatform(registry, {glm::vec3(0.0f), glm::vec3(4.0f, 0.0f, 0.0f)}, 1.0f, false);
        registry.emplace<HierarchyComponent>(orphan).parent = parentless;
        const auto carrier = registry.create();
        registry.emplace<TransformComponent>(carrier);
        registry.emplace<WorldTransformComponent>(carrier).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(10.0f, 0.0f, 0.0f));
        const auto child = makePlatform(registry, {glm::vec3(0.0f), glm::vec3(4.0f, 0.0f, 0.0f)}, 1.0f, false);
        registry.emplace<HierarchyComponent>(child).parent = carrier;
        for (int i = 0; i < 10; ++i) MovingPlatformSystem::Update(registry, 0.1f);
        CHECK_MSG(registry.get<TransformComponent>(single).position == glm::vec3(5.0f, 1.0f, 2.0f), "a platform with one waypoint stays where it is");
        const glm::vec3 b = registry.get<TransformComponent>(broken).position;
        CHECK_MSG(std::isfinite(b.x) && std::isfinite(b.y) && std::isfinite(b.z), "a waypoint that is NaN never reaches the transform");
        CHECK_MSG(std::fabs(registry.get<TransformComponent>(orphan).position.x - 1.0f) < 1.0e-4f, "a parent with no world matrix is no parent: the platform has moved 1 m along its own path: " + std::to_string(registry.get<TransformComponent>(orphan).position.x));
        // The child's waypoints are in its PARENT's frame, which sits 10 m to the +x: the child ends where the path says in that frame (1 m along) and its own position is the local one.
        const float childX = registry.get<TransformComponent>(child).position.x;
        CHECK_MSG(std::fabs(childX - 1.0f) < 1.0e-3f, "a platform under a parent that carries a world matrix has moved 1 m along its path in the parent's frame: local x = " + std::to_string(childX));
    }
}

// The scene the replay scripts run (tests/smoke/tile_world.scene: a floor, two walls, a mound, a ramp, a one-way slab of four cells, a lift on a path, a stack, a ball and two crates that
// meet the slab from below and above): it loads through the codec with all three components, runs through the tick as the driver runs it, and every body ends where the geometry says.
// The numbers are the cloud's and are loose on purpose (a body settles within a few centimetres); what is held is the ORDER of the world, which a tile branch that was wrong anywhere shows.
static void testTheSmokeSceneOfTheTileWorldRunsAsItsGeometrySays() {
    entt::registry registry;
    const auto loaded = SceneSerializer::Deserialize(registry, "tests/smoke/tile_world.scene");
    CHECK_MSG(loaded.ok, "the scene loads: " + loaded.message);
    if (!loaded.ok) return;
    const auto named = [&](const char* name) {
        for (auto e : registry.view<TagComponent>()) {
            if (registry.get<TagComponent>(e).tag == name) return e;
        }
        return entt::entity{entt::null};
    };
    const auto tiles = named("Tiles");
    const bool mapHasItsCollider = tiles != entt::null && registry.all_of<TilemapComponent, TilemapColliderComponent>(tiles);
    CHECK_MSG(mapHasItsCollider, "the map has its collider");
    CHECK_MSG(registry.all_of<MovingPlatformComponent>(named("Lift")) && registry.get<MovingPlatformComponent>(named("Lift")).waypoints.size() == 2, "the lift has its path");
    for (int i = 0; i < 600; ++i) tick(registry, 1.0f / 60.0f);
    const auto pos = [&](const char* name) { return registry.get<TransformComponent>(named(name)).position; };
    // The floor's top is y = 1, the mound's y = 2 and the slab's y = 3; a unit crate rests half a metre above its surface.
    CHECK_MSG(std::fabs(pos("Riser").y - 3.5f) < 0.06f && std::fabs(pos("Riser").x - 7.5f) < 0.6f, "the crate thrown up through the slab from below lands on it: " + std::to_string(pos("Riser").y));
    CHECK_MSG(std::fabs(pos("Faller").y - 3.5f) < 0.06f, "the crate dropped onto it from above rests on it: " + std::to_string(pos("Faller").y));
    CHECK_MSG(std::fabs(pos("Stack Low").y - 2.5f) < 0.06f && std::fabs(pos("Stack High").y - 3.5f) < 0.08f, "the stack rests on the mound: " + std::to_string(pos("Stack Low").y) + ", " + std::to_string(pos("Stack High").y));
    CHECK_MSG(pos("Ball").x < 11.0f && std::fabs(pos("Ball").y - 1.4f) < 0.05f, "the ball (radius 0.4) rolled down the ramp onto the floor: " + std::to_string(pos("Ball").x) + ", " + std::to_string(pos("Ball").y));
    CHECK_MSG(std::fabs(pos("Rider").y - 2.5f) < 0.1f, "the crate on the lift is on the lift: " + std::to_string(pos("Rider").y));
    const float lift = pos("Lift").x, rider = pos("Rider").x;
    CHECK_MSG(lift > 2.5f && lift < 5.0f && std::fabs(rider - lift) < 1.0f, "and has gone along with it: lift " + std::to_string(lift) + ", crate " + std::to_string(rider));
    for (const char* name : {"Riser", "Faller", "Stack Low", "Stack High", "Ball", "Rider"}) CHECK_MSG(pos(name).x > 1.0f && pos(name).x < 15.0f && pos(name).y > 0.0f, std::string(name) + " is inside the walls and above the floor");
}

static void testATileWorldHashesTheSameTwiceAndToThePinnedNumber() {
    std::vector<uint64_t> trail;
    const uint64_t forward = tileWorldHash(&trail);
    std::vector<uint64_t> again;
    const uint64_t second = tileWorldHash(&again);
    CHECK_MSG(forward == second && trail == again, "two runs of one world hash the same at every checkpoint");
    CHECK_MSG(forward != 0 && trail.size() == 4 && trail[0] != trail[3] && trail[1] != trail[2], "and the hash is not blind: it moves between the checkpoints");
    std::printf("tile world hash after 600 ticks: %016llx (checkpoints %016llx %016llx %016llx %016llx)\n", static_cast<unsigned long long>(forward), static_cast<unsigned long long>(trail[0]),
                static_cast<unsigned long long>(trail[1]), static_cast<unsigned long long>(trail[2]), static_cast<unsigned long long>(trail[3]));
    CHECK_MSG(forward == kTileWorldHash, "the pinned hash of the tile world after 600 ticks");
}

// One collider per entity, in the solver's precedence: a box, a capsule, a sphere, a hull and a heightfield all come before a tile map, so a map on an entity that has any of them is
// not collided as a map (and is not what a query finds). Without it the entity would be two colliders and collide with itself.
static void testAMapIsAMoverToTheQueriesToo() {
    // QueryFilter::ForMover reads the collider the solver gathers for an entity, a map's included: its layer, and the layers it collides with.
    entt::registry registry;
    const auto map = makeMap(registry, {"##"});
    registry.get<TilemapColliderComponent>(map).layer = 4u;
    registry.get<TilemapColliderComponent>(map).collidesWith = 0x6u;
    const QueryFilter filter = QueryFilter::ForMover(registry, map);
    CHECK_MSG(filter.layerMask == 0x6u && filter.moverLayer == 4u && filter.ignore == map, "the mover filter of a map is its own layer and mask and ignores itself");
}

static void testAnEntityWithAnotherColliderIsThatColliderAndNotAMap() {
    entt::registry registry;
    const auto both = makeMap(registry, {"########"});
    registry.emplace<BoxColliderComponent>(both).size = glm::vec3(1.0f, 1.0f, 1.0f);   // a unit box at the entity's origin (x = 0, y = 0): one cell's worth, not eight
    const auto ball = makeBall(registry, glm::vec3(5.5f, 3.0f, 0.0f), 0.4f);
    step(registry, 120);
    CHECK_MSG(at(registry, ball).y < -5.0f, "the cells of a map whose entity has a box are not solid: a ball over the sixth cell falls past it: y = " + std::to_string(at(registry, ball).y));
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapSphere(registry, glm::vec3(5.5f, 0.2f, 0.0f), 0.5f, found);
    CHECK_MSG(found.empty(), "and a query does not find it there");
    CHECK_MSG(!PhysicsSystem::Raycast(registry, glm::vec3(5.5f, 5.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 50.0f, ball).hit, "nor a ray (the falling ball itself is ignored)");
    const auto onTheBox = makeBall(registry, glm::vec3(0.0f, 3.0f, 0.0f), 0.4f);
    step(registry, 120);
    CHECK_MSG(at(registry, onTheBox).y > 0.5f && at(registry, onTheBox).y < 1.0f, "while the box itself is what it was: y = " + std::to_string(at(registry, onTheBox).y));
    (void)both;
}

} // namespace

static void runTests() {
    testTheShapeTableDecidesWhatIsSolid();
    testAFullCellHoldsABoxAtTheHeightAColliderRowWould();
    testABoxStraddlingTwoOrThreeCellsRestsFlat();
    testACrateThatLandsTiltedOverSeamsSettlesLevelAndAsleepAsOnOneBox();
    testAnInternalFaceReportsNoContactAndAnExposedOneDoes();
    testASeamIsNotAWallToABoxThatJustCrossesIt();
    testABodySlidingOverAFlatTopNeverCatchesASeam();
    testABodySunkPastTheSurfaceAtASeamIsPushedOutThroughWhatIsExposed();
    testABallPastASeamHasOneSupportAsItWouldOnOneBox();
    testAHullBodyRestsOnTilesAndOnASlope45();
    testWallsAndPocketsHoldABody();
    testASlope45HoldsAndRollsAndFlipsMirrorIt();
    testAMovedRotatedScaledMapStillHoldsThings();
    testQueriesSeeTheGrid();
    testARayThroughACellCornerTakesTheTieTheWayItIsDocumented();
    testTheQueriesCarryTheMapsFrameAndHonourTheFilters();
    testWhatTheSolverIsAskedOfAMapThatTheFirstCasesDidNot();
    testTheStableContactOrderReachesAHullOnATileMap();
    testTheOverlapsAndCastsOfAScaledAndTurnedMapAndTheMapsThatAreSkipped();
    testABallRollsUpASlopeOntoTheFlatWithNoWallAtTheTop();
    testTheCornerOfTheSolidAtTheTopOfASlopeLeansNoFurtherThanTheSlope();
    testAShapeCastSeesTheGridAndNotItsSeams();
    testARefusedCellOfAMapIsLeftOutAndTheCellsBehindItAreStillHit();
    testATriggerLayerReportsAndLayersFilter();
    testTheOneWayPredicate();
    testAnOneWayTileBlocksFromAboveAndNotFromBelow();
    testACrateRidesAMovingOneWayMapAsItRidesAMovingOneWayComponent();
    testTheRiseSpeedIsInMetresASecondWhateverTheScaleOfTheMap();
    testACrateRidesADescendingOneWayMapAtAnyScale();
    testTheSpinOfAOneWayMapIsInTheRule();
    testAOneWayMapTurnsAboutTheCentreOfItsBounds();
    testTheEmbedLimitOfAOneWaySlabIsInMetresWhateverTheScaleOfTheMap();
    testAPointIsInAOneWaySlabOnlyInTheTopQuarterOfItsCell();
    testTheCellsTestedAreTheCellsUnderTheBody();
    testTheColliderTableIsNotHashedAndTheCellsAre();
    testThePathOfAMovingPlatform();
    testAMovingPlatformPingPongsDeterministically();
    testASettledBodyOnTilesIsTouchingToACast();
    testAMovingPlatformThatIsOffOrNotKinematicStaysWhereItIs();
    testAPlatformThatIsNoLongerDrivenCarriesNothing();
    testAddingAMovingPlatformDoesNotTakeADynamicBodyAway();
    testHaltZeroesAKinematicBodyAndLeavesADynamicOneAlone();
    testTheSpreadRepeatsNoPointAndDoesNotDependOnTheOrderTheCellsWereWalkedIn();
    testTheManifoldKeepsTheDeeperOfOnePointAndReducesAFullListToWhatHoldsTheRun();
    testTheModuleRefusesAMapItCannotCollideAndTheInputsThatAreNotNumbers();
    testACellCanOnlyHaveCoveredTheFacesItHas();
    testTheSeamRuleLeavesWhatIsNotOnTheFaceAndWhatPointsInward();
    testTheRayWalkAgreesWithAnExhaustiveSearchOverSeededMaps();
    testTheMarginReachesTheCellsOnBothSides();
    testAPlatformSaysOnceWhyItDoesNotMoveAndTrustsNoState();
    testTheSmokeSceneOfTheTileWorldRunsAsItsGeometrySays();
    testATileWorldHashesTheSameTwiceAndToThePinnedNumber();
    testAnEntityWithAnotherColliderIsThatColliderAndNotAMap();
    testTheManifoldKeepsTheCornersOfAFlatRunAndTheDeepestOfAMixedOne();
    testAManifoldThatOutgrowsItsListStillKeepsTheCornersOfTheRun();
    testACrateIsHeldByAMapOfTinyCells();
    testAMapIsAMoverToTheQueriesToo();
}

TEST_MAIN("test_tilecollision", 893)
