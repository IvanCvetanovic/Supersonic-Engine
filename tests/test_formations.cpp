// Formations (card HS7): the shapes, the groups and who takes which slot, the leader that the group follows, breaking and reforming, and the state a
// checkpoint and the oracle see. CPU only, no device.
//
// Positions on an XZ ground are (x, z).

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/Application.hpp"
#include "core/Commands.hpp"
#include "core/CrowdAvoidance.hpp"
#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/FlowFieldCache.hpp"
#include "core/Formations.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/NavClearance.hpp"
#include "core/NavGrid.hpp"
#include "core/OrderSystem.hpp"
#include "core/PathFollowerSystem.hpp"
#include "core/RuntimeState.hpp"
#include "core/SaveGame.hpp"
#include "core/SceneMembership.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/StateHash.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <filesystem>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <set>
#include <string>
#include <vector>

using namespace Supersonic;
namespace sg = Supersonic::SaveGame;

namespace {

const float kNan = std::numeric_limits<float>::quiet_NaN();
const float kInf = std::numeric_limits<float>::infinity();
constexpr float kTick = 1.0f / 60.0f;
constexpr float kQuarterTurn = 1.57079632679f;

// A unit with an agent, at (x, z), turned by `yaw`; its id is the next one.
entt::entity makeUnit(entt::registry& registry, float x, float z, float yaw = 0.0f, bool assign = true) {
    EntityIds::Attach(registry);
    const entt::entity e = registry.create();
    TransformComponent& transform = registry.emplace<TransformComponent>(e);
    transform.position = glm::vec3(x, 0.0f, z);
    transform.rotation = glm::vec3(0.0f, yaw, 0.0f);
    registry.emplace<NavAgentComponent>(e);
    if (assign) EntityIds::Assign(registry, e);
    return e;
}

EntityIds::Id idOf(const entt::registry& registry, entt::entity e) { return EntityIds::Of(registry, e); }

// A deterministic jitter in [-1, 1). One draw a statement: the order of two in one call's arguments is the compiler's to choose, GCC 13 and
// Clang 18 choose differently, and the other order is another world. Where GCC took the last argument's draw first, the statements keep that
// order, which the pins here were read with.
float jitter(uint32_t& seed) {
    seed = seed * 1103515245u + 12345u;
    return static_cast<float>((seed >> 16) % 2001u) / 1000.0f - 1.0f;
}

// A world with a grid of `width` x `height` one-metre cells from (0, 0) on the ground, its flow fields when `flows`.
struct Ground {
    NavGrid grid;
    NavClearance classes;
    FlowFieldCache flows;
    NavAgentWorld world;
    Ground(uint32_t width, uint32_t height, bool withFlows) {
        CHECK(grid.Resize(width, height));
        world.grid = &grid;
        world.classes = &classes;
        if (withFlows) world.flows = &flows;
    }
    Ground(const Ground&) = delete;
    Ground& operator=(const Ground&) = delete;
    void wall(uint32_t x, uint32_t y) { grid.SetCost(x, y, NavGrid::kBlocked); }
};

// One tick as a game runs it: the formations, then the units, then the fields.
void step(entt::registry& registry, FormationStore& store, const NavAgentWorld& world, float dt = kTick) {
    store.Update(registry, world, dt);
    NavAgentSystem::Update(registry, world, dt);
    if (world.flows != nullptr) world.flows->Step(100000);
}

glm::vec2 planeOf(const entt::registry& registry, entt::entity e) {
    const glm::vec3 p = registry.get<TransformComponent>(e).position;
    return {p.x, p.z};
}

// The slot each unit holds, by entity; -1 when it is in no group.
int slotOf(const FormationStore& store, const entt::registry& registry, uint32_t group, entt::entity e) {
    const Formation* formation = store.Find(group);
    if (formation == nullptr) return -1;
    for (const FormationMember& member : formation->members) {
        if (member.unit == idOf(registry, e)) return static_cast<int>(member.slot);
    }
    return -1;
}

// Where a member's slot is now, from the formation's own leader and heading.
glm::vec2 slotPosition(const FormationStore& store, const entt::registry& registry, uint32_t group, entt::entity e) {
    const Formation& formation = *store.Find(group);
    const std::vector<FormationSlot> slots = FormationSlots(formation.shape, static_cast<uint32_t>(formation.members.size()));
    return FormationSlotPosition(NavBounds::Plane::XZ, formation.leader, formation.heading, slots[static_cast<size_t>(slotOf(store, registry, group, e))].offset);
}

std::string text(const glm::vec2& v) { return "(" + std::to_string(v.x) + ", " + std::to_string(v.y) + ")"; }

std::string text(const std::vector<FormationSlot>& slots) {
    std::string out;
    for (const FormationSlot& slot : slots) out += text(slot.offset) + "/" + std::to_string(slot.rank) + " ";
    return out;
}

struct Expected {
    float x;
    float y;
    uint32_t rank;
};

// Whether a table is the expected one, to a micrometre. The oracle of every pinned table below; testTheTableComparisonCanFail shows it can say no.
bool sameTable(const std::vector<FormationSlot>& slots, const std::vector<Expected>& expected) {
    if (slots.size() != expected.size()) return false;
    for (size_t i = 0; i < slots.size(); ++i) {
        if (std::fabs(slots[i].offset.x - expected[i].x) > 1e-5f || std::fabs(slots[i].offset.y - expected[i].y) > 1e-5f) return false;
        if (slots[i].rank != expected[i].rank) return false;
    }
    return true;
}

FormationTemplate shaped(FormationShape shape, float spacing, uint32_t columns = 0) {
    FormationTemplate out;
    out.shape = shape;
    out.spacing = spacing;
    out.columns = columns;
    return out;
}

void table(const char* what, const FormationTemplate& shape, uint32_t count, const std::vector<Expected>& expected) {
    const std::vector<FormationSlot> slots = FormationSlots(shape, count);
    CHECK_MSG(sameTable(slots, expected), std::string(what) + ": " + text(slots));
}

// ---- the slot tables ----------------------------------------------------------------------------------------------------------------------

void testTheSlotTables() {
    table("a line of four", shaped(FormationShape::Line, 2.0f), 4, {{-3, 0, 0}, {-1, 0, 0}, {1, 0, 0}, {3, 0, 0}});
    table("a line of three files", shaped(FormationShape::Line, 2.0f, 3), 5, {{-2, 0.8f, 0}, {0, 0.8f, 0}, {2, 0.8f, 0}, {-1, -1.2f, 1}, {1, -1.2f, 1}});
    table("a column of four", shaped(FormationShape::Column, 1.5f), 4, {{0, 2.25f, 0}, {0, 0.75f, 1}, {0, -0.75f, 2}, {0, -2.25f, 3}});
    table("a double column", shaped(FormationShape::Column, 2.0f, 2), 4, {{-1, 1, 0}, {1, 1, 0}, {-1, -1, 1}, {1, -1, 1}});
    table("a box of nine", shaped(FormationShape::Box, 1.0f), 9,
          {{-1, 1, 0}, {0, 1, 0}, {1, 1, 0}, {-1, 0, 1}, {0, 0, 1}, {1, 0, 1}, {-1, -1, 2}, {0, -1, 2}, {1, -1, 2}});
    table("a box of five", shaped(FormationShape::Box, 2.0f), 5, {{-2, 0.8f, 0}, {0, 0.8f, 0}, {2, 0.8f, 0}, {-1, -1.2f, 1}, {1, -1.2f, 1}});
    table("a box of ten is four across", shaped(FormationShape::Box, 1.0f), 10,
          {{-1.5f, 0.8f, 0}, {-0.5f, 0.8f, 0}, {0.5f, 0.8f, 0}, {1.5f, 0.8f, 0}, {-1.5f, -0.2f, 1}, {-0.5f, -0.2f, 1}, {0.5f, -0.2f, 1}, {1.5f, -0.2f, 1},
           {-0.5f, -1.2f, 2}, {0.5f, -1.2f, 2}});
    const float w6 = 8.0f / 3.0f;
    table("a wedge of six", shaped(FormationShape::Wedge, 2.0f), 6,
          {{0, w6, 0}, {-1, w6 - 2, 1}, {1, w6 - 2, 1}, {-2, w6 - 4, 2}, {0, w6 - 4, 2}, {2, w6 - 4, 2}});
    table("a wedge of five", shaped(FormationShape::Wedge, 2.0f), 5, {{0, 2.4f, 0}, {-1, 0.4f, 1}, {1, 0.4f, 1}, {-1, -1.6f, 2}, {1, -1.6f, 2}});
    const float r4 = std::sqrt(2.0f);
    table("a circle of four", shaped(FormationShape::Circle, 2.0f), 4, {{0, r4, 0}, {r4, 0, 0}, {0, -r4, 0}, {-r4, 0, 0}});
    const float h = 0.8660254f;
    table("a circle of six", shaped(FormationShape::Circle, 1.0f), 6, {{0, 1, 0}, {h, 0.5f, 0}, {h, -0.5f, 0}, {0, -1, 0}, {-h, -0.5f, 0}, {-h, 0.5f, 0}});
    table("a circle of one", shaped(FormationShape::Circle, 3.0f), 1, {{0, 0, 0}});
    table("a circle of two", shaped(FormationShape::Circle, 2.0f), 2, {{0, 1, 0}, {0, -1, 0}});
    for (const FormationShape shape : {FormationShape::Line, FormationShape::Column, FormationShape::Wedge, FormationShape::Box, FormationShape::Circle}) {
        table("one unit stands on the leader", shaped(shape, 1.5f), 1, {{0, 0, 0}});
    }

    FormationTemplate custom;
    custom.shape = FormationShape::Custom;
    custom.spacing = kNan;   // not read
    custom.offsets = {{0.0f, 3.0f}, {1.0f, -1.0f}, {-1.0f, -1.0f}, {0.0f, 0.0f}};
    table("a custom shape as written", custom, 3, {{0, 3, 0}, {1, -1, 1}, {-1, -1, 1}});
    table("a custom shape, all of it", custom, 4, {{0, 3, 0}, {1, -1, 2}, {-1, -1, 2}, {0, 0, 1}});
}

void testEveryShapeKeepsItsSpacing() {
    for (const FormationShape shape : {FormationShape::Line, FormationShape::Column, FormationShape::Wedge, FormationShape::Box, FormationShape::Circle}) {
        for (uint32_t count : {2u, 3u, 7u, 12u, 30u, 101u}) {
            const std::vector<FormationSlot> slots = FormationSlots(shaped(shape, 1.25f), count);
            CHECK(slots.size() == count);
            float closest = 1e9f;
            glm::vec2 mean(0.0f);
            for (size_t i = 0; i < slots.size(); ++i) {
                mean += slots[i].offset;
                for (size_t j = i + 1; j < slots.size(); ++j) closest = std::min(closest, glm::length(slots[i].offset - slots[j].offset));
            }
            mean /= static_cast<float>(count);
            const std::string name = "shape " + std::to_string(static_cast<int>(shape)) + " of " + std::to_string(count);
            CHECK_MSG(std::fabs(closest - 1.25f) < 1e-4f, name + ": the closest two are " + std::to_string(closest) + " apart");
            CHECK_MSG(glm::length(mean) < 1e-3f, name + ": the middle is at " + text(mean));
        }
    }
}

// An additive scene unloaded and another loaded between two ticks places the file's own numbers: the unit that has one is not the member that had it.
void testAnIdHandedToAnotherUnitIsNotTheMember() {
    const std::string room = R"({"Version":1,"NextEntityId":3,"Entities":[{"Id":1,"Transform":{},"NavAgent":{}},{"Id":2,"Transform":{},"NavAgent":{}}]})";
    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, room, 1, "room.scene").ok);
    std::vector<entt::entity> list;
    for (const entt::entity e : registry.view<NavAgentComponent>()) list.push_back(e);
    FormationStore store;
    CHECK(store.Form(registry, list, shaped(FormationShape::Line, 2.0f)) != 0);

    SceneMembership::Unload(registry, 1);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, room, 2, "room.scene").ok);
    CHECK_MSG(EntityIds::Find(registry, 1) != entt::null && registry.all_of<NavAgentComponent>(EntityIds::Find(registry, 1)), "CONTROL: the numbers are handed out again");
    NavAgentWorld world;
    store.Update(registry, world, 1.0f / 60.0f);
    CHECK_MSG(store.Find(1) == nullptr, "the group of a room that went is gone");
}

void testWhatIsNotAShape() {
    for (const float spacing : {0.0f, -1.0f, kNan, kInf}) CHECK(FormationSlots(shaped(FormationShape::Line, spacing), 3).empty());
    CHECK(FormationSlots(shaped(FormationShape::Line, 1.0f), 0).empty());
    FormationTemplate custom;
    custom.shape = FormationShape::Custom;
    custom.offsets = {{0.0f, 0.0f}, {1.0f, 0.0f}};
    CHECK(FormationSlots(custom, 3).empty());
    custom.offsets = {{0.0f, 0.0f}, {kNan, 0.0f}, {1.0f, 0.0f}};
    CHECK(FormationSlots(custom, 3).empty());
    CHECK(FormationSlots(custom, 1).size() == 1);   // only the slots it uses are read
}

void testTheTableComparisonCanFail() {
    const std::vector<Expected> line = {{-3, 0, 0}, {-1, 0, 0}, {1, 0, 0}, {3, 0, 0}};
    CHECK(sameTable(FormationSlots(shaped(FormationShape::Line, 2.0f), 4), line));
    std::vector<Expected> moved = line;
    moved[2].x = 1.001f;
    CHECK(!sameTable(FormationSlots(shaped(FormationShape::Line, 2.0f), 4), moved));
    std::vector<Expected> ranked = line;
    ranked[3].rank = 1;
    CHECK(!sameTable(FormationSlots(shaped(FormationShape::Line, 2.0f), 4), ranked));
    CHECK(!sameTable(FormationSlots(shaped(FormationShape::Line, 2.0f), 3), line));
}

// ---- in the world ----------------------------------------------------------------------------------------------------------------------------

void testRightIsAViewersRight() {
    // Facing +Z on the XZ ground, a unit's right is -X; facing +X on XY, its right is -Y. A slot ahead is along the heading.
    const glm::vec2 xz = FormationSlotPosition(NavBounds::Plane::XZ, {10.0f, 20.0f}, {0.0f, 1.0f}, {2.0f, 3.0f});
    CHECK_MSG(glm::length(xz - glm::vec2(8.0f, 23.0f)) < 1e-5f, text(xz));
    const glm::vec2 xy = FormationSlotPosition(NavBounds::Plane::XY, {10.0f, 20.0f}, {1.0f, 0.0f}, {2.0f, 3.0f});
    CHECK_MSG(glm::length(xy - glm::vec2(13.0f, 18.0f)) < 1e-5f, text(xy));
    const glm::vec2 turned = FormationSlotPosition(NavBounds::Plane::XZ, {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 0.0f});
    CHECK_MSG(glm::length(turned - glm::vec2(0.0f, 1.0f)) < 1e-5f, text(turned));
}

// ---- groups and who is in them -----------------------------------------------------------------------------------------------------------

void testFormingAGroup() {
    entt::registry registry;
    std::vector<entt::entity> units;
    for (int i = 0; i < 4; ++i) units.push_back(makeUnit(registry, static_cast<float>(i), 0.0f, 0.0f, false));
    const entt::entity bare = registry.create();
    registry.emplace<TransformComponent>(bare);
    std::vector<entt::entity> list = {units[2], bare, units[0], units[3], units[1], units[0]};   // out of order, a stranger and a repeat

    FormationStore store;
    const uint32_t group = store.Form(registry, list, shaped(FormationShape::Line, 2.0f));
    CHECK(group == 1);
    const Formation* formation = store.Find(group);
    CHECK(formation != nullptr);
    if (formation == nullptr) return;
    CHECK_MSG(formation->members.size() == 4, std::to_string(formation->members.size()));
    for (size_t i = 0; i < formation->members.size(); ++i) {
        CHECK(formation->members[i].unit != EntityIds::kNone);
        CHECK(i == 0 || formation->members[i - 1].unit < formation->members[i].unit);
    }
    for (const entt::entity unit : units) CHECK(store.GroupOf(idOf(registry, unit)) == group);
    CHECK(store.GroupOf(idOf(registry, bare)) == 0);
    CHECK(store.Size() == 1);

    // A unit is in one group: two of them go to a new one, and an empty group is forgotten.
    const std::vector<entt::entity> two = {units[0], units[1]};
    const uint32_t second = store.Form(registry, two, shaped(FormationShape::Column, 2.0f));
    CHECK(second == 2);
    CHECK(store.Find(group)->members.size() == 2);
    CHECK(store.GroupOf(idOf(registry, units[0])) == second);
    CHECK(store.Form(registry, std::vector<entt::entity>{units[2], units[3]}, shaped(FormationShape::Line, 2.0f)) == 3);
    CHECK(store.Find(group) == nullptr);
    CHECK_MSG((store.Groups() == std::vector<uint32_t>{2, 3}), std::to_string(store.Groups().size()));

    // Ids are never given again.
    CHECK(store.Disband(3));
    CHECK(!store.Disband(3));
    CHECK(store.Form(registry, std::vector<entt::entity>{units[2]}, shaped(FormationShape::Line, 2.0f)) == 4);
    store.Clear();
    CHECK(store.Size() == 0 && store.GroupOf(idOf(registry, units[0])) == 0);
    CHECK(store.Form(registry, two, shaped(FormationShape::Line, 2.0f)) == 5);
}

void testWhatCannotBeFormed() {
    entt::registry registry;
    const entt::entity one = makeUnit(registry, 0.0f, 0.0f);
    const entt::entity two = makeUnit(registry, 1.0f, 0.0f);
    FormationStore store;
    const uint32_t group = store.Form(registry, std::vector<entt::entity>{one, two}, shaped(FormationShape::Line, 2.0f));
    CHECK(group != 0);
    const entt::entity stranger = registry.create();
    CHECK(store.Form(registry, std::vector<entt::entity>{}, shaped(FormationShape::Line, 2.0f)) == 0);
    CHECK(store.Form(registry, std::vector<entt::entity>{stranger}, shaped(FormationShape::Line, 2.0f)) == 0);
    CHECK(store.Form(registry, std::vector<entt::entity>{one}, shaped(FormationShape::Line, -1.0f)) == 0);
    CHECK(store.GroupOf(idOf(registry, one)) == group);   // a refusal moved nobody
    entt::registry crowded;
    std::vector<entt::entity> many;
    for (size_t i = 0; i <= FormationStore::kMaxMembers; ++i) many.push_back(makeUnit(crowded, static_cast<float>(i), 0.0f));
    FormationStore big;
    CHECK(big.Form(crowded, many, shaped(FormationShape::Box, 1.0f)) == 0);
    many.pop_back();
    CHECK(big.Form(crowded, many, shaped(FormationShape::Box, 1.0f)) == 1);
}

void testWhereTheLeaderStands() {
    entt::registry registry;
    const entt::entity first = makeUnit(registry, 2.0f, 6.0f, kQuarterTurn);
    const entt::entity second = makeUnit(registry, 4.0f, 2.0f, 0.0f);
    FormationStore store;
    const uint32_t group = store.Form(registry, std::vector<entt::entity>{second, first}, shaped(FormationShape::Line, 2.0f));
    NavAgentWorld world;
    store.Update(registry, world, kTick);
    const Formation* formation = store.Find(group);
    CHECK_MSG(glm::length(formation->leader - glm::vec2(3.0f, 4.0f)) < 1e-5f, text(formation->leader));
    CHECK_MSG(glm::length(formation->heading - glm::vec2(1.0f, 0.0f)) < 1e-5f, text(formation->heading));   // the lower id's way
    CHECK(formation->status == FormationStatus::Holding);
}

void testAGroupLosesWhoIsGone() {
    entt::registry registry;
    std::vector<entt::entity> units;
    for (int i = 0; i < 4; ++i) units.push_back(makeUnit(registry, static_cast<float>(2 * i), 0.0f));
    FormationStore store;
    const uint32_t group = store.Form(registry, units, shaped(FormationShape::Line, 2.0f));
    NavAgentWorld world;
    store.Update(registry, world, kTick);
    const EntityIds::Id dead = idOf(registry, units[0]);
    registry.destroy(units[0]);
    Activation::SetActive(registry, units[1], false);
    registry.remove<NavAgentComponent>(units[2]);
    store.Update(registry, world, kTick);
    CHECK_MSG(store.Find(group)->members.size() == 1, std::to_string(store.Find(group)->members.size()));
    CHECK(store.GroupOf(dead) == 0 && store.GroupOf(idOf(registry, units[1])) == 0 && store.GroupOf(idOf(registry, units[3])) == group);
    CHECK(store.Find(group)->members[0].slot == 0);
    CHECK(store.Release(idOf(registry, units[3])));
    CHECK(!store.Release(idOf(registry, units[3])));
    CHECK(store.Find(group) == nullptr);
}

// ---- who takes which slot ------------------------------------------------------------------------------------------------------------------

void testASmallGroupTakesTheNearest() {
    entt::registry registry;
    // Facing +Z, a line's first slot is on the leader's +X side (a viewer's left of +Z is +X).
    const entt::entity a = makeUnit(registry, -2.0f, 0.0f);
    const entt::entity b = makeUnit(registry, 2.0f, 0.0f);
    const entt::entity c = makeUnit(registry, 0.0f, 0.0f);
    FormationStore store;
    const uint32_t group = store.Form(registry, std::vector<entt::entity>{a, b, c}, shaped(FormationShape::Line, 2.0f));
    NavAgentWorld world;
    store.Update(registry, world, kTick);
    CHECK_MSG(slotOf(store, registry, group, a) == 2 && slotOf(store, registry, group, b) == 0 && slotOf(store, registry, group, c) == 1,
              std::to_string(slotOf(store, registry, group, a)) + " " + std::to_string(slotOf(store, registry, group, b)) + " " +
                  std::to_string(slotOf(store, registry, group, c)));
}

void testATieGoesToTheLowerId() {
    entt::registry registry;
    // The later entity gets the earlier id, so that handle order and id order differ.
    const entt::entity late = makeUnit(registry, 0.0f, 1.0f, 0.0f, false);
    const entt::entity early = makeUnit(registry, 0.0f, -1.0f, 0.0f, false);
    EntityIds::Assign(registry, early);
    EntityIds::Assign(registry, late);
    FormationStore store;
    const uint32_t group = store.Form(registry, std::vector<entt::entity>{late, early}, shaped(FormationShape::Line, 2.0f));
    NavAgentWorld world;
    store.Update(registry, world, kTick);
    CHECK_MSG(slotOf(store, registry, group, early) == 0 && slotOf(store, registry, group, late) == 1,
              std::to_string(slotOf(store, registry, group, early)) + " " + std::to_string(slotOf(store, registry, group, late)));
}

// Where a member stands relative to its leader, (right, forward), by the formation's own heading.
glm::vec2 local(const Formation& formation, const entt::registry& registry, entt::entity e) {
    const glm::vec3 at = registry.get<TransformComponent>(e).position;
    const glm::vec2 from = glm::vec2(at.x, at.z) - formation.leader;
    const glm::vec2 right(-formation.heading.y, formation.heading.x);
    return {glm::dot(from, right), glm::dot(from, formation.heading)};
}

// The oracle of the large groups: no pair of units whose slots are in another order than they stand in, rank before file. Returns the pairs that cross.
int crossings(const FormationStore& store, const entt::registry& registry, uint32_t group, const std::vector<entt::entity>& units) {
    const Formation& formation = *store.Find(group);
    const std::vector<FormationSlot> slots = FormationSlots(formation.shape, static_cast<uint32_t>(formation.members.size()));
    int bad = 0;
    for (const entt::entity a : units) {
        for (const entt::entity b : units) {
            const FormationSlot& sa = slots[static_cast<size_t>(slotOf(store, registry, group, a))];
            const FormationSlot& sb = slots[static_cast<size_t>(slotOf(store, registry, group, b))];
            const glm::vec2 pa = local(formation, registry, a);
            const glm::vec2 pb = local(formation, registry, b);
            if (sa.rank < sb.rank && pa.y < pb.y - 1e-4f) ++bad;                                       // behind, in an earlier rank
            if (sa.rank == sb.rank && sa.offset.x < sb.offset.x && pa.x > pb.x + 1e-4f) ++bad;           // left to right in the wrong order
        }
    }
    return bad;
}

void testALargeGroupDoesNotCross() {
    for (const FormationShape shape : {FormationShape::Line, FormationShape::Box, FormationShape::Wedge, FormationShape::Column}) {
        entt::registry registry;
        uint32_t seed = 7u + static_cast<uint32_t>(shape);
        std::vector<entt::entity> units;
        for (int i = 0; i < 40; ++i) {
            const float z = 30.0f * jitter(seed);  // z first: see jitter
            const float x = 30.0f * jitter(seed);
            units.push_back(makeUnit(registry, x, z));
        }
        FormationStore store;
        const uint32_t group = store.Form(registry, units, shaped(shape, 1.5f, shape == FormationShape::Column ? 2u : 0u));
        NavAgentWorld world;
        store.Update(registry, world, kTick);
        std::vector<int> seen(40, 0);
        for (const entt::entity unit : units) {
            const int slot = slotOf(store, registry, group, unit);
            CHECK(slot >= 0 && slot < 40);
            if (slot >= 0) ++seen[static_cast<size_t>(slot)];
        }
        CHECK(std::all_of(seen.begin(), seen.end(), [](int n) { return n == 1; }));
        const int bad = crossings(store, registry, group, units);
        CHECK_MSG(bad == 0, "shape " + std::to_string(static_cast<int>(shape)) + ": " + std::to_string(bad) + " pairs cross");
    }
}

// The control of the oracle above: the nearest-first rule of a small group does cross on the same 40 units, so crossings() can count.
void testTheCrossingOracleCanFail() {
    entt::registry registry;
    uint32_t seed = 7u + static_cast<uint32_t>(FormationShape::Line);
    std::vector<entt::entity> units;
    for (int i = 0; i < 40; ++i) {
        const float z = 30.0f * jitter(seed);  // z first: see jitter
        const float x = 30.0f * jitter(seed);
        units.push_back(makeUnit(registry, x, z));
    }
    FormationSettings nearest;
    nearest.smallGroup = 1000;
    FormationStore store(nearest);
    const uint32_t group = store.Form(registry, units, shaped(FormationShape::Line, 1.5f));
    NavAgentWorld world;
    store.Update(registry, world, kTick);
    CHECK(crossings(store, registry, group, units) > 0);
}

void testALargeCircleGoesRoundInOrder() {
    entt::registry registry;
    std::vector<entt::entity> units;
    uint32_t seed = 99u;
    // 30 units scattered about a ring of radius 8, the leader in their middle.
    for (int i = 0; i < 30; ++i) {
        // The first one stands just before the front, on the wrap of the angle.
        const float angle = 6.2831853f * (static_cast<float>(i) + (i == 0 ? -0.25f : 0.3f * jitter(seed))) / 30.0f;
        // Clockwise from +Z as a viewer above sees it, which is toward -X.
        units.push_back(makeUnit(registry, -8.0f * std::sin(angle), 8.0f * std::cos(angle)));
    }
    FormationStore store;
    const uint32_t group = store.Form(registry, units, shaped(FormationShape::Circle, 1.5f));
    NavAgentWorld world;
    store.Update(registry, world, kTick);
    const Formation& formation = *store.Find(group);
    // Clockwise from the front (a viewer's right is -X of +Z), the slots must go round with the units: each unit's slot angle is near its own.
    int wrong = 0;
    for (const entt::entity unit : units) {
        const glm::vec2 at = local(formation, registry, unit);
        const float own = std::atan2(at.x, at.y);
        const float slot = 6.2831853f * static_cast<float>(slotOf(store, registry, group, unit)) / 30.0f;
        float apart = own - slot;
        while (apart > 3.14159265f) apart -= 6.2831853f;
        while (apart < -3.14159265f) apart += 6.2831853f;
        if (std::fabs(apart) > 0.15f) ++wrong;   // a sector is 0.21
    }
    CHECK_MSG(wrong == 0, std::to_string(wrong) + " of 30 units are sent round the ring");
}

void testSlotsAreKeptUntilTheGroupChanges() {
    entt::registry registry;
    std::vector<entt::entity> units;
    for (int i = 0; i < 4; ++i) units.push_back(makeUnit(registry, static_cast<float>(3 - 2 * i), 0.0f));
    FormationStore store;
    const uint32_t group = store.Form(registry, units, shaped(FormationShape::Line, 2.0f));
    NavAgentWorld world;
    store.Update(registry, world, kTick);
    std::vector<int> first;
    for (const entt::entity unit : units) first.push_back(slotOf(store, registry, group, unit));
    CHECK_MSG((first == std::vector<int>{0, 1, 2, 3}), "the units start where their slots are");
    // Two swap places: they keep their slots, and nobody else moves slot.
    std::swap(registry.get<TransformComponent>(units[0]).position, registry.get<TransformComponent>(units[3]).position);
    for (int i = 0; i < 5; ++i) store.Update(registry, world, kTick);
    for (size_t i = 0; i < units.size(); ++i) CHECK(slotOf(store, registry, group, units[i]) == first[i]);
    // A new shape gives them out again, by where they stand now.
    CHECK(store.SetShape(group, shaped(FormationShape::Line, 2.5f)));
    store.Update(registry, world, kTick);
    CHECK(slotOf(store, registry, group, units[0]) == 3 && slotOf(store, registry, group, units[3]) == 0);
    CHECK(!store.SetShape(group, shaped(FormationShape::Line, 0.0f)));
    CHECK(!store.SetShape(group + 1, shaped(FormationShape::Line, 1.0f)));
}

// ---- the leader and the following ------------------------------------------------------------------------------------------------------------

void testTheLeaderGoesAtTheSlowestsPace() {
    entt::registry registry;
    const entt::entity quick = makeUnit(registry, -1.0f, 0.0f);
    const entt::entity slow = makeUnit(registry, 1.0f, 0.0f);
    const entt::entity still = makeUnit(registry, 0.0f, 1.0f);
    registry.get<NavAgentComponent>(slow).maxSpeed = 2.0f;
    registry.get<NavAgentComponent>(still).maxSpeed = 0.0f;   // cannot move: not counted
    FormationStore store;
    const uint32_t group = store.Form(registry, std::vector<entt::entity>{quick, slow, still}, shaped(FormationShape::Line, 2.0f));
    NavAgentWorld world;
    store.Update(registry, world, kTick);
    const glm::vec2 start = store.Find(group)->leader;
    CHECK(store.Move(group, {start.x, 0.0f, 100.0f}));
    for (int i = 0; i < 60; ++i) step(registry, store, world);
    const glm::vec2 led = store.Find(group)->leader - start;
    CHECK_MSG(std::fabs(led.y - 0.85f * 2.0f) < 0.01f && std::fabs(led.x) < 1e-4f, text(led));
    CHECK(store.Find(group)->status == FormationStatus::Moving);
}

// A group given a goal goes there in its shape and every member ends in its slot.
void testMembersArriveInTheirSlots() {
    entt::registry registry;
    uint32_t seed = 3u;
    std::vector<entt::entity> units;
    for (int i = 0; i < 9; ++i) {
        const float z = 3.0f * jitter(seed);  // z first: see jitter
        const float x = 3.0f * jitter(seed);
        units.push_back(makeUnit(registry, x, z));
    }
    FormationStore store;
    const uint32_t group = store.Form(registry, units, shaped(FormationShape::Box, 2.0f));
    NavAgentWorld world;
    CHECK(store.Move(group, {0.0f, 0.0f, 40.0f}));
    float behind = 0.0f;   // the furthest any member is from its slot once the group is under way
    int arrivedAt = -1;
    for (int i = 0; i < 900; ++i) {
        step(registry, store, world);
        const Formation& formation = *store.Find(group);
        if (i >= 240 && !formation.leaderThere) {
            for (const entt::entity unit : units) behind = std::max(behind, glm::length(planeOf(registry, unit) - slotPosition(store, registry, group, unit)));
        }
        if (formation.status == FormationStatus::Arrived) {
            arrivedAt = i;
            // "Arrived" is said of the group, so of every member.
            for (const entt::entity unit : units) CHECK(registry.get<NavAgentComponent>(unit).state.status == NavAgentComponent::Status::Arrived);
            break;
        }
    }
    CHECK_MSG(arrivedAt > 0, "the group never arrived");
    CHECK_MSG(behind < 0.15f, "members run " + std::to_string(behind) + " m behind their slots");
    CHECK(glm::length(store.Find(group)->leader - glm::vec2(0.0f, 40.0f)) < 1e-3f);
    for (int i = 0; i < 60; ++i) step(registry, store, world);
    for (const entt::entity unit : units) {
        const float off = glm::length(planeOf(registry, unit) - slotPosition(store, registry, group, unit));
        CHECK_MSG(off <= 0.26f, "a member ends " + std::to_string(off) + " m from its slot");
        CHECK(registry.get<NavAgentComponent>(unit).state.status == NavAgentComponent::Status::Arrived);
    }
}

// A group nobody has sent anywhere forms up round where it is.
void testAGroupFormsUpWhereItIs() {
    entt::registry registry;
    uint32_t seed = 11u;
    std::vector<entt::entity> units;
    for (int i = 0; i < 6; ++i) {
        const float z = 5.0f * jitter(seed);  // z first: see jitter
        const float x = 5.0f * jitter(seed);
        units.push_back(makeUnit(registry, x, z));
    }
    FormationStore store;
    const uint32_t group = store.Form(registry, units, shaped(FormationShape::Circle, 2.0f));
    NavAgentWorld world;
    for (int i = 0; i < 600; ++i) step(registry, store, world);
    for (const entt::entity unit : units) {
        CHECK(glm::length(planeOf(registry, unit) - slotPosition(store, registry, group, unit)) <= 0.26f);
    }
    CHECK(store.Find(group)->status == FormationStatus::Holding);
}

// The heading turns at its rate along a path, and a new goal turns it at once.
void testTheHeadingTurns() {
    Ground ground(30, 30, false);
    for (uint32_t x = 0; x < 30; ++x) {
        for (uint32_t y = 0; y < 30; ++y) {
            const bool corridor = (y >= 2 && y <= 5 && x >= 2 && x <= 22) || (x >= 19 && x <= 22 && y >= 2 && y <= 26);
            if (!corridor) ground.wall(x, y);
        }
    }
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, 3.5f, 3.5f);
    FormationStore store;
    const uint32_t group = store.Form(registry, std::vector<entt::entity>{unit}, shaped(FormationShape::Line, 1.0f));
    store.Update(registry, ground.world, kTick);
    CHECK(store.Move(group, {20.5f, 0.0f, 25.5f}));
    store.Update(registry, ground.world, kTick);
    glm::vec2 last = store.Find(group)->heading;
    CHECK_MSG(last.x > 0.9f, "the heading is not turned to the way at once: " + text(last));
    float most = 0.0f;
    for (int i = 0; i < 900; ++i) {
        step(registry, store, ground.world);
        const glm::vec2 heading = store.Find(group)->heading;
        const float angle = std::acos(std::min(1.0f, glm::dot(heading, last)));
        most = std::max(most, angle);
        last = heading;
    }
    CHECK_MSG(most <= 2.5f * kTick + 1e-3f, "the heading turned " + std::to_string(most) + " rad in a tick");
    CHECK_MSG(last.y > 0.99f, text(last));
    CHECK(store.Find(group)->status == FormationStatus::Arrived);
    CHECK(glm::length(planeOf(registry, unit) - glm::vec2(20.5f, 25.5f)) <= 0.3f);
}

// The oracle of the walls: no unit's middle is ever in a blocked cell.
int inWalls(const entt::registry& registry, const Ground& ground, const std::vector<entt::entity>& units) {
    int bad = 0;
    for (const entt::entity unit : units) {
        const glm::vec2 at = planeOf(registry, unit);
        const uint32_t x = static_cast<uint32_t>(std::floor(at.x));
        const uint32_t y = static_cast<uint32_t>(std::floor(at.y));
        if (ground.grid.Blocked(x, y)) ++bad;
    }
    return bad;
}

void testAGroupGoesThroughAGap() {
    for (const bool flows : {true, false}) {
        Ground ground(40, 40, flows);
        for (uint32_t x = 0; x < 40; ++x) {
            if (x < 18 || x > 20) ground.wall(x, 20);
        }
        entt::registry registry;
        std::vector<entt::entity> units;
        for (int i = 0; i < 9; ++i) units.push_back(makeUnit(registry, 8.0f + static_cast<float>(i % 3), 6.0f + static_cast<float>(i / 3)));
        FormationStore store;
        const uint32_t group = store.Form(registry, units, shaped(FormationShape::Box, 1.5f));
        store.Update(registry, ground.world, kTick);
        CHECK(store.Move(group, {10.5f, 0.0f, 32.5f}));
        int walls = 0;
        int led = 0;   // ticks with the leader in a wall
        bool arrived = false;
        for (int i = 0; i < 3000 && !arrived; ++i) {
            step(registry, store, ground.world);
            walls += inWalls(registry, ground, units);
            const glm::vec2 leader = store.Find(group)->leader;
            if (ground.grid.Blocked(static_cast<uint32_t>(std::floor(leader.x)), static_cast<uint32_t>(std::floor(leader.y)))) ++led;
            arrived = store.Find(group)->status == FormationStatus::Arrived;
        }
        const std::string name = flows ? "flow field" : "path";
        CHECK_MSG(arrived, name + ": never arrived");
        CHECK_MSG(walls == 0, name + ": " + std::to_string(walls) + " unit-ticks in a wall");
        CHECK_MSG(led == 0, name + ": the leader was in a wall for " + std::to_string(led) + " ticks");
        for (const entt::entity unit : units) {
            const float off = glm::length(planeOf(registry, unit) - slotPosition(store, registry, group, unit));
            CHECK_MSG(off <= 0.3f, name + ": " + std::to_string(off) + " m from its slot");
            CHECK_MSG(planeOf(registry, unit).y > 25.0f, name + ": a unit stayed behind the wall");
        }
    }
}

// A slot that would be in a wall is moved to the nearest open cell, by the fixed spiral of the size classes.
void testABlockedSlotMovesToTheNearestOpenCell() {
    Ground ground(20, 20, false);
    entt::registry registry;
    std::vector<entt::entity> units;
    for (int i = 0; i < 3; ++i) units.push_back(makeUnit(registry, 8.5f + static_cast<float>(i), 9.5f));
    FormationStore store;
    CHECK(store.Form(registry, units, shaped(FormationShape::Line, 3.0f)) != 0);
    store.Update(registry, ground.world, kTick);
    // The leader is at (9.5, 9.5), facing +Z; the line's ends are at x 12.5 and 6.5.
    ground.wall(12, 9);
    ground.wall(12, 8);
    store.Update(registry, ground.world, kTick);
    NavCell expected{};
    CHECK(NavNearestFree(ground.grid.CostMap(), NavCell{12, 9}, expected));
    const glm::vec3 center = ground.world.bounds.CellCenter(expected.x, expected.y);
    int moved = 0;
    for (const entt::entity unit : units) {
        const glm::vec3 target = registry.get<NavAgentComponent>(unit).state.target;
        const uint32_t x = static_cast<uint32_t>(std::floor(target.x));
        const uint32_t y = static_cast<uint32_t>(std::floor(target.z));
        CHECK(!ground.grid.Blocked(x, y));
        if (target.x == center.x && target.z == center.z) ++moved;
    }
    CHECK_MSG(moved == 1, std::to_string(moved) + " targets at (" + std::to_string(center.x) + ", " + std::to_string(center.z) + ")");
}

// A slot inside a thin wall goes to the open cell on the leader's side of it, not through to the other, though the other is met first by the spiral.
void testASlotInAThinWallStaysOnItsSide() {
    for (const bool closed : {false, true}) {
        for (const float x : {18.5f, 22.5f}) {
            Ground ground(60, 40, false);
            for (uint32_t y = 0; y < (closed ? 40u : 36u); ++y) ground.wall(20, y);
            entt::registry registry;
            std::vector<entt::entity> units;
            for (int i = 0; i < 3; ++i) units.push_back(makeUnit(registry, x, 9.5f + static_cast<float>(i)));
            FormationStore store;
            const uint32_t group = store.Form(registry, units, shaped(FormationShape::Line, 2.0f));
            CHECK(store.Move(group, {x, 0.0f, 14.5f}));
            int across = 0;
            for (int i = 0; i < 60 * 30; ++i) {
                step(registry, store, ground.world);
                for (const entt::entity unit : units) across += (planeOf(registry, unit).x < 20.5f) != (x < 20.0f) ? 1 : 0;
            }
            const std::string name = std::string(closed ? "closed" : "open far end") + (x < 20.0f ? ", west" : ", east");
            CHECK_MSG(across == 0, name + ": " + std::to_string(across) + " unit-ticks on the other side of the wall");
            CHECK_MSG(store.Find(group)->status == FormationStatus::Arrived, name);
            for (const entt::entity unit : units) {
                CHECK_MSG(registry.get<NavAgentComponent>(unit).state.status == NavAgentComponent::Status::Arrived, name + ": " + text(planeOf(registry, unit)));
            }
        }
    }
}

// A member walking round something on a path keeps it until the point it is aimed at has gone some way from the path's end: not every tick, however far
// ahead of its slot the aim is (a heavy unit's lead is long, v*v/2a). A search each tick would also start the stuck window again each tick.
void testAHeavyMembersPathIsNotSearchedEveryTick() {
    for (const float acceleration : {16.0f, 4.0f}) {
        Ground ground(60, 60, false);
        for (uint32_t y = 2; y < 60; y += 4) {
            for (uint32_t x = 2; x < 60; x += 4) ground.wall(x, y);
        }
        entt::registry registry;
        std::vector<entt::entity> units;
        for (int i = 0; i < 12; ++i) {
            units.push_back(makeUnit(registry, 8.5f + 2.0f * static_cast<float>(i % 4), 8.5f + 2.0f * static_cast<float>(i / 4)));
            NavAgentComponent& agent = registry.get<NavAgentComponent>(units.back());
            agent.maxSpeed = 8.0f;
            agent.maxAcceleration = acceleration;
        }
        FormationStore store;
        const uint32_t group = store.Form(registry, units, shaped(FormationShape::Box, 3.0f));
        CHECK(store.Move(group, {50.5f, 0.0f, 48.5f}));
        uint32_t onPath = 0;
        uint32_t searched = 0;
        for (int i = 0; i < 60 * 15; ++i) {
            store.Update(registry, ground.world, kTick);
            for (const entt::entity unit : units) {
                const NavAgentComponent::State& state = registry.get<NavAgentComponent>(unit).state;
                if (state.goal != NavAgentComponent::Goal::Path) continue;
                ++onPath;
                if (state.windowTicks == 0u) ++searched;   // a path just handed over
            }
            NavAgentSystem::Update(registry, ground.world, kTick);
        }
        const std::string name = "acceleration " + std::to_string(acceleration);
        CHECK_MSG(onPath > 300u, name + ": " + std::to_string(onPath) + " member-ticks on a path, too few to tell");
        CHECK_MSG(searched * 10u < onPath, name + ": " + std::to_string(searched) + " of " + std::to_string(onPath) + " member-ticks started a new path");
    }
}

// A member NavAgentSystem never walks (a child of another, a dynamic body, one a path follower moves, one with no speed) is not waited for, nor does it
// set the leader's pace or place: the group arrives without it.
void testAMemberThatCannotWalkIsNotWaitedFor() {
    for (int kind = 0; kind < 4; ++kind) {
        Ground ground(60, 60, false);
        entt::registry registry;
        std::vector<entt::entity> units;
        for (int i = 0; i < 4; ++i) units.push_back(makeUnit(registry, 5.5f + 2.0f * static_cast<float>(i), 5.5f));
        const entt::entity held = units[3];
        NavAgentComponent& agent = registry.get<NavAgentComponent>(held);
        if (kind == 0) {
            const entt::entity parent = registry.create();
            registry.emplace<TransformComponent>(parent);
            registry.emplace<HierarchyComponent>(held).parent = parent;
            agent.maxSpeed = 0.5f;
        } else if (kind == 1) {
            registry.emplace<RigidBodyComponent>(held).isKinematic = false;
            agent.maxSpeed = 0.5f;
        } else if (kind == 2) {
            CHECK(PathFollowerSystem::FollowRoute(registry, held, {{60.0f, 0.0f, 5.5f}}, 0.0f));
            agent.maxSpeed = 0.5f;
        } else {
            agent.maxSpeed = 0.0f;
        }
        CHECK(!NavAgentSystem::CanWalk(registry, held));
        CHECK(NavAgentSystem::CanWalk(registry, units[0]));
        FormationStore store;
        const uint32_t group = store.Form(registry, units, shaped(FormationShape::Line, 1.0f));
        CHECK(store.Move(group, {30.5f, 0.0f, 30.5f}));
        int ticks = 0;
        for (; ticks < 60 * 60 && store.Find(group)->status != FormationStatus::Arrived; ++ticks) step(registry, store, ground.world);
        const std::string name = "case " + std::to_string(kind);
        CHECK_MSG(store.Find(group)->status == FormationStatus::Arrived, name);
        CHECK_EQ(store.Find(group)->members.size(), 4u);
        // At the walkers' pace (3.4 m/s for the leader), not the held one's.
        CHECK_MSG(ticks < 60 * 20, name + ": " + std::to_string(ticks) + " ticks");
        for (int i = 0; i < 3; ++i) CHECK_MSG(glm::length(planeOf(registry, units[static_cast<size_t>(i)]) - glm::vec2(30.5f, 30.5f)) < 3.0f, name);
    }
}

// A group standing round a walled yard has its middle inside it. The leader is not put where no member can go: the group marches.
void testTheLeaderIsNotPutInAWalledYard() {
    for (const bool flows : {false, true}) {
        Ground ground(60, 60, flows);
        for (uint32_t i = 18; i <= 24; ++i) {
            ground.wall(i, 18);
            ground.wall(i, 24);
            ground.wall(18, i);
            ground.wall(24, i);
        }
        entt::registry registry;
        const std::vector<entt::entity> units = {makeUnit(registry, 16.5f, 21.5f), makeUnit(registry, 26.5f, 21.5f), makeUnit(registry, 21.5f, 16.5f),
                                                 makeUnit(registry, 21.5f, 26.5f)};
        FormationStore store;
        const uint32_t group = store.Form(registry, units, shaped(FormationShape::Line, 1.0f));
        CHECK(store.Move(group, {45.5f, 0.0f, 21.5f}));
        for (int i = 0; i < 60 * 40; ++i) step(registry, store, ground.world);
        const std::string name = flows ? "flow field" : "path";
        CHECK_MSG(store.Find(group)->status == FormationStatus::Arrived, name);
        for (const entt::entity unit : units) CHECK_MSG(glm::length(planeOf(registry, unit) - glm::vec2(45.5f, 21.5f)) < 4.0f, name);
    }
}

// Arrived says every member has arrived or given up: a new shape, or a member lost, that sends the others to new places makes the group Moving again
// until they are there, and one that sends nobody anywhere leaves it Arrived.
void testAGroupThatReshapesIsMovingAgain() {
    Ground ground(60, 40, false);
    entt::registry registry;
    std::vector<entt::entity> units;
    for (int i = 0; i < 6; ++i) units.push_back(makeUnit(registry, 5.5f + static_cast<float>(i), 5.5f));
    FormationStore store;
    const uint32_t group = store.Form(registry, units, shaped(FormationShape::Line, 2.0f));
    CHECK(store.Move(group, {30.5f, 0.0f, 20.5f}));
    const auto march = [&](const std::string& name) {
        int ticks = 0;
        for (; ticks < 60 * 60 && store.Find(group)->status != FormationStatus::Arrived; ++ticks) step(registry, store, ground.world);
        CHECK_MSG(store.Find(group)->status == FormationStatus::Arrived, name);
        for (const entt::entity unit : units) {
            if (registry.valid(unit)) {
                CHECK_MSG(registry.get<NavAgentComponent>(unit).state.status == NavAgentComponent::Status::Arrived, name);
            }
        }
        return ticks;
    };
    march("first");

    CHECK(store.SetShape(group, shaped(FormationShape::Column, 2.0f)));
    CHECK(store.Find(group)->status == FormationStatus::Moving);
    step(registry, store, ground.world);
    CHECK(store.Find(group)->status == FormationStatus::Moving);
    CHECK(march("column") > 30);

    // The member at the front goes: the rest close up, and are not "arrived" until they have.
    const entt::entity gone = units.front();
    registry.destroy(gone);
    step(registry, store, ground.world);
    CHECK(store.Find(group)->status == FormationStatus::Moving);
    march("closed up");

    // The same shape again sends nobody anywhere.
    CHECK(store.SetShape(group, shaped(FormationShape::Column, 2.0f)));
    step(registry, store, ground.world);
    CHECK(store.Find(group)->status == FormationStatus::Arrived);
}

// Two slots that a wall pushes into one cell: their members share the place and crowd round it, so the one further off than its arrive radius is not
// sent in again, and the group says it has arrived.
void testMembersSharingAPlaceSettle() {
    Ground ground(20, 20, false);
    for (uint32_t x = 11; x < 20; ++x) {
        for (uint32_t y = 0; y < 20; ++y) ground.wall(x, y);
    }
    entt::registry registry;
    std::vector<entt::entity> units;
    for (int i = 0; i < 5; ++i) units.push_back(makeUnit(registry, 8.5f + 0.5f * static_cast<float>(i), 9.5f));
    FormationStore store;
    const uint32_t group = store.Form(registry, units, shaped(FormationShape::Line, 1.5f));
    for (int i = 0; i < 300; ++i) step(registry, store, ground.world);

    entt::entity second = entt::null;
    for (const entt::entity a : units) {
        for (const entt::entity b : units) {
            if (a != b && registry.get<NavAgentComponent>(a).state.target == registry.get<NavAgentComponent>(b).state.target) second = b;
        }
    }
    CHECK_MSG(second != entt::null, "no two members share a place, so the case is not the one meant");
    if (second == entt::null) return;
    // Left where a crowd would leave it: within the disc of the two, past its own arrive radius.
    const glm::vec3 place = registry.get<NavAgentComponent>(second).state.target;
    registry.get<TransformComponent>(second).position = place + glm::vec3(0.0f, 0.0f, -0.6f);
    CHECK(registry.get<NavAgentComponent>(second).state.status == NavAgentComponent::Status::Arrived);
    CHECK(store.Move(group, {store.Find(group)->leader.x, 0.0f, store.Find(group)->leader.y}));
    for (int i = 0; i < 30; ++i) step(registry, store, ground.world);
    CHECK(store.Find(group)->status == FormationStatus::Arrived);
    CHECK(glm::length(planeOf(registry, second) - glm::vec2(place.x, place.z)) > 0.5f);
}

// A goal that no way leads to: the group is stuck and stays where it is.
void testAGoalNothingReachesIsStuck() {
    for (const bool flows : {true, false}) {
        Ground ground(20, 20, flows);
        for (uint32_t x = 12; x < 17; ++x) {
            ground.wall(x, 12);
            ground.wall(x, 16);
        }
        for (uint32_t y = 12; y < 17; ++y) {
            ground.wall(12, y);
            ground.wall(16, y);
        }
        entt::registry registry;
        const entt::entity unit = makeUnit(registry, 3.5f, 3.5f);
        FormationStore store;
        const uint32_t group = store.Form(registry, std::vector<entt::entity>{unit}, shaped(FormationShape::Line, 1.0f));
        CHECK(store.Move(group, {14.5f, 0.0f, 14.5f}));
        for (int i = 0; i < 30; ++i) step(registry, store, ground.world);
        CHECK(store.Find(group)->status == FormationStatus::Stuck);
        CHECK(glm::length(planeOf(registry, unit) - glm::vec2(3.5f, 3.5f)) < 0.3f);
        CHECK(!store.Move(group, {kNan, 0.0f, 0.0f}));
        CHECK(store.Move(group, {6.5f, 0.0f, 3.5f}));
        for (int i = 0; i < 300; ++i) step(registry, store, ground.world);
        CHECK(store.Find(group)->status == FormationStatus::Arrived);
    }
}

// Ticks in which the leader stands in a wall of the grid.
int leaderInWall(const FormationStore& store, const Ground& ground, uint32_t group) {
    const glm::vec2 leader = store.Find(group)->leader;
    return ground.grid.Blocked(static_cast<uint32_t>(std::floor(leader.x)), static_cast<uint32_t>(std::floor(leader.y))) ? 1 : 0;
}

// A building lands across the path a group without flow fields set off along: the leader finds another way, or says there is none, instead of walking
// into the wall and out of it again for ever.
void testAWallBuiltOnTheLeadersPathIsFoundOut() {
    for (const bool anotherWay : {true, false}) {
        Ground ground(60, 40, false);
        for (uint32_t y = 0; y < 40; ++y) {
            if (y < 4 || y > 6) ground.wall(20, y);
        }
        entt::registry registry;
        std::vector<entt::entity> units;
        for (int i = 0; i < 4; ++i) units.push_back(makeUnit(registry, 4.5f + static_cast<float>(i), 20.5f));
        FormationStore store;
        const uint32_t group = store.Form(registry, units, shaped(FormationShape::Line, 1.0f));
        CHECK(store.Move(group, {45.5f, 0.0f, 20.5f}));
        for (int i = 0; i < 120; ++i) step(registry, store, ground.world);
        for (uint32_t y = 4; y <= 6; ++y) ground.wall(20, y);
        if (anotherWay) {
            for (uint32_t y = 33; y <= 36; ++y) CHECK(ground.grid.SetCost(20, y, NavGrid::kNormal));
        }
        const FormationStatus wanted = anotherWay ? FormationStatus::Arrived : FormationStatus::Stuck;
        int led = 0;
        for (int i = 0; i < 60 * 60 && store.Find(group)->status != wanted; ++i) {
            step(registry, store, ground.world);
            led += leaderInWall(store, ground, group);
        }
        const std::string name = anotherWay ? "another way" : "no way";
        CHECK_MSG(store.Find(group)->status == wanted, name + ": leader at " + text(store.Find(group)->leader));
        CHECK_MSG(led == 0, name + ": the leader was in a wall for " + std::to_string(led) + " ticks");
        if (anotherWay) CHECK_MSG(glm::length(store.Find(group)->leader - glm::vec2(45.5f, 20.5f)) < 0.01f, text(store.Find(group)->leader));
    }
}

// The path of a group of big units is searched among the cells they fit, so it takes the wide gap further off, not the narrow one near.
void testABigGroupsPathFitsItsUnits() {
    for (const bool flows : {true, false}) {
        Ground ground(40, 30, flows);
        for (uint32_t y = 0; y < 30; ++y) {
            if (y != 5 && (y < 20 || y > 24)) ground.wall(20, y);
        }
        entt::registry registry;
        std::vector<entt::entity> units;
        for (int i = 0; i < 3; ++i) {
            units.push_back(makeUnit(registry, 4.5f + static_cast<float>(i), 5.5f));
            registry.get<NavAgentComponent>(units.back()).sizeClass = 1;
        }
        FormationStore store;
        const uint32_t group = store.Form(registry, units, shaped(FormationShape::Box, 1.5f));
        CHECK(store.Move(group, {35.5f, 0.0f, 5.5f}));
        for (int i = 0; i < 60 * 60 && store.Find(group)->status != FormationStatus::Arrived; ++i) step(registry, store, ground.world);
        CHECK_MSG(store.Find(group)->status == FormationStatus::Arrived,
                  std::string(flows ? "flow field" : "path") + ": leader at " + text(store.Find(group)->leader));
    }
}

// Walls that land and are lifted at random while groups without flow fields walk: once they stop changing, no group is left Moving.
void testMovingWallsNeverLeaveAGroupMoving() {
    for (const uint32_t sizeClass : {0u, 1u}) {
        int moving = 0;
        std::string which;
        for (uint32_t seed = 1; seed <= 40; ++seed) {
            uint32_t state = seed * 7919u;
            const auto next = [&state](uint32_t n) {
                state = state * 1103515245u + 12345u;
                return (state >> 16) % n;
            };
            Ground ground(24, 24, false);
            for (int i = 0; i < 40; ++i) {
                const uint32_t x = next(24), y = next(24);
                if (x > 4 || y > 4) ground.wall(x, y);
            }
            entt::registry registry;
            std::vector<entt::entity> units;
            for (int i = 0; i < 4; ++i) {
                units.push_back(makeUnit(registry, 1.5f + static_cast<float>(i % 2), 1.5f + static_cast<float>(i / 2)));
                registry.get<NavAgentComponent>(units.back()).sizeClass = sizeClass;
            }
            FormationStore store;
            const uint32_t group = store.Form(registry, units, shaped(FormationShape::Box, 1.0f));
            store.Move(group, {20.5f, 0.0f, 20.5f});
            for (int i = 0; i < 600; ++i) {
                if (i % 30 == 0) {
                    const uint32_t x = 2 + next(20), y = 2 + next(20), length = 2 + next(8);
                    const bool horizontal = next(2) == 1;
                    const bool lift = next(4) == 0;
                    for (uint32_t k = 0; k < length; ++k) {
                        const uint32_t cx = horizontal ? x + k : x, cy = horizontal ? y : y + k;
                        if (cx < 22 && cy < 22) ground.grid.SetCost(cx, cy, lift ? NavGrid::kNormal : NavGrid::kBlocked);
                    }
                }
                step(registry, store, ground.world);
            }
            for (int i = 0; i < 60 * 30 && store.Find(group)->status == FormationStatus::Moving; ++i) step(registry, store, ground.world);
            if (store.Find(group)->status == FormationStatus::Moving) {
                ++moving;
                which += " " + std::to_string(seed);
            }
        }
        CHECK_MSG(moving == 0, "size " + std::to_string(sizeClass) + ": " + std::to_string(moving) + " of 40 still Moving, seeds" + which);
    }
}

// Retargeting a unit that goes straight keeps its stuck window, so a unit pushing on a wall gives up; a new order every tick never does.
void testRetargetKeepsTheStuckWindow() {
    for (const bool retarget : {true, false}) {
        Ground ground(20, 20, false);
        for (uint32_t y = 0; y < 20; ++y) ground.wall(10, y);
        entt::registry registry;
        const entt::entity unit = makeUnit(registry, 9.5f, 10.5f);
        bool gaveUp = false;
        CHECK(NavAgentSystem::MoveTo(registry, unit, {14.5f, 0.0f, 10.5f}));
        for (int i = 0; i < 600 && !gaveUp; ++i) {
            const glm::vec3 point{14.5f + 0.001f * static_cast<float>(i % 2), 0.0f, 10.5f};
            CHECK(retarget ? NavAgentSystem::Retarget(registry, unit, point) : NavAgentSystem::MoveTo(registry, unit, point));
            NavAgentSystem::Update(registry, ground.world, kTick);
            gaveUp = registry.get<NavAgentComponent>(unit).state.status == NavAgentComponent::Status::Stuck;
        }
        CHECK_MSG(gaveUp == retarget, retarget ? "a retargeted unit did not give up" : "a unit ordered again every tick gave up");
    }
    entt::registry registry;
    CHECK(!NavAgentSystem::Retarget(registry, registry.create(), {1.0f, 0.0f, 0.0f}));
}

void testWalkableIsTheUnitsWalk() {
    Ground ground(10, 10, false);
    ground.wall(5, 5);
    const NavBounds bounds;
    CHECK(NavAgentSystem::Walkable(bounds, ground.grid.CostMap(), {1.5f, 5.5f}, {4.5f, 5.5f}));
    CHECK(!NavAgentSystem::Walkable(bounds, ground.grid.CostMap(), {1.5f, 5.5f}, {8.5f, 5.5f}));
    CHECK(NavAgentSystem::Walkable(bounds, ground.grid.CostMap(), {1.5f, 1.5f}, {8.5f, 1.5f}));
}

// ---- breaking, leaving and commands ----------------------------------------------------------------------------------------------------------

// A broken formation steers no one: the game's orders stand, the leader waits, nobody leaves. Reform takes them back where they are now.
void testABrokenFormationLeavesItsMembersAlone() {
    entt::registry registry;
    std::vector<entt::entity> units;
    for (int i = 0; i < 4; ++i) units.push_back(makeUnit(registry, static_cast<float>(2 * i), 0.0f));
    FormationStore store;
    const uint32_t group = store.Form(registry, units, shaped(FormationShape::Line, 2.0f));
    NavAgentWorld world;
    CHECK(store.Move(group, {3.0f, 0.0f, 60.0f}));
    for (int i = 0; i < 120; ++i) step(registry, store, world);
    CHECK(store.Break(group));
    const glm::vec2 led = store.Find(group)->leader;
    // A contact: the game sends each unit somewhere of its own.
    std::vector<glm::vec3> sent;
    for (size_t i = 0; i < units.size(); ++i) {
        sent.push_back({20.0f + 4.0f * static_cast<float>(i), 0.0f, 5.0f});
        CHECK(NavAgentSystem::MoveTo(registry, units[i], sent[i]));
    }
    for (int i = 0; i < 600; ++i) step(registry, store, world);
    CHECK_MSG(store.Find(group) != nullptr, "a broken group lost its members");
    if (store.Find(group) == nullptr) return;
    CHECK(store.Find(group)->status == FormationStatus::Broken);
    CHECK(store.Find(group)->members.size() == 4);
    CHECK(store.Find(group)->leader == led);
    for (size_t i = 0; i < units.size(); ++i) {
        CHECK(registry.get<NavAgentComponent>(units[i]).state.target == sent[i]);
        CHECK(glm::length(planeOf(registry, units[i]) - glm::vec2(sent[i].x, sent[i].z)) <= 0.26f);
    }
    CHECK(store.Reform(group));
    CHECK(store.Find(group)->status == FormationStatus::Moving);
    step(registry, store, world);
    CHECK_MSG(store.Find(group) != nullptr && store.Find(group)->members.size() == 4, "Reform lost the members");
    if (store.Find(group) == nullptr) return;
    glm::vec2 middle(0.0f);
    for (const entt::entity unit : units) middle += planeOf(registry, unit);
    middle *= 0.25f;
    CHECK_MSG(glm::length(store.Find(group)->leader - middle) < 0.2f, text(store.Find(group)->leader) + " against " + text(middle));
    for (int i = 0; i < 1200; ++i) step(registry, store, world);
    CHECK(store.Find(group)->status == FormationStatus::Arrived);
    CHECK(glm::length(store.Find(group)->leader - glm::vec2(3.0f, 60.0f)) < 1e-3f);

    // A new Move takes a broken group back too.
    CHECK(store.Break(group));
    CHECK(store.Move(group, {3.0f, 0.0f, 70.0f}));
    CHECK(store.Find(group)->status == FormationStatus::Moving);
    for (int i = 0; i < 600; ++i) step(registry, store, world);
    CHECK(store.Find(group)->status == FormationStatus::Arrived);
    CHECK(!store.Break(group + 1) && !store.Reform(group + 1) && !store.Stop(group + 1) && !store.Move(group + 1, {0.0f, 0.0f, 0.0f}));
}

// The formation does not fight the game: a unit another caller orders or stops leaves the group, and the rest close up.
void testAUnitOrderedElsewhereLeaves() {
    for (const bool stop : {false, true}) {
        entt::registry registry;
        std::vector<entt::entity> units;
        for (int i = 0; i < 3; ++i) units.push_back(makeUnit(registry, static_cast<float>(2 * i), 0.0f));
        FormationStore store;
        const uint32_t group = store.Form(registry, units, shaped(FormationShape::Line, 2.0f));
        NavAgentWorld world;
        CHECK(store.Move(group, {2.0f, 0.0f, 40.0f}));
        for (int i = 0; i < 60; ++i) step(registry, store, world);
        if (stop) CHECK(NavAgentSystem::Stop(registry, units[1]));
        else CHECK(NavAgentSystem::MoveTo(registry, units[1], {-20.0f, 0.0f, 0.0f}));
        step(registry, store, world);
        CHECK(store.GroupOf(idOf(registry, units[1])) == 0);
        CHECK(store.Find(group)->members.size() == 2);
        for (int i = 0; i < 1500; ++i) step(registry, store, world);
        const glm::vec2 gone = planeOf(registry, units[1]);
        if (stop) CHECK(gone.y < 10.0f);
        else CHECK(glm::length(gone - glm::vec2(-20.0f, 0.0f)) <= 0.26f);
        CHECK(registry.get<NavAgentComponent>(units[1]).state.goal == (stop ? NavAgentComponent::Goal::None : NavAgentComponent::Goal::Direct));
        CHECK(store.Find(group)->status == FormationStatus::Arrived);
        CHECK(glm::length(planeOf(registry, units[0]) - slotPosition(store, registry, group, units[0])) <= 0.26f);
    }
}

// Stopping a group leaves it where its leader is.
void testStopHoldsWhereTheLeaderIs() {
    entt::registry registry;
    std::vector<entt::entity> units;
    for (int i = 0; i < 3; ++i) units.push_back(makeUnit(registry, static_cast<float>(2 * i), 0.0f));
    FormationStore store;
    const uint32_t group = store.Form(registry, units, shaped(FormationShape::Line, 2.0f));
    NavAgentWorld world;
    CHECK(store.Move(group, {2.0f, 0.0f, 40.0f}));
    for (int i = 0; i < 120; ++i) step(registry, store, world);
    CHECK(store.Stop(group));
    const glm::vec2 led = store.Find(group)->leader;
    for (int i = 0; i < 600; ++i) step(registry, store, world);
    CHECK(store.Find(group)->status == FormationStatus::Holding);
    CHECK(store.Find(group)->leader == led);
    for (const entt::entity unit : units) {
        const NavAgentComponent::State& state = registry.get<NavAgentComponent>(unit).state;
        CHECK_MSG(glm::length(planeOf(registry, unit) - slotPosition(store, registry, group, unit)) <= 0.26f,
                  text(planeOf(registry, unit)) + " slot " + text(slotPosition(store, registry, group, unit)) + " target " + text(glm::vec2(state.target.x, state.target.z)) +
                      " status " + std::to_string(static_cast<int>(state.status)) + " goal " + std::to_string(static_cast<int>(state.goal)));
    }
}

// A game's own command makes a formation of the units it names, through the order system's handlers (HS10).
void testAGamesCommandMakesAFormation() {
    constexpr uint8_t kFormUp = kGameCommandFirst;
    entt::registry registry;
    std::vector<entt::entity> units;
    for (int i = 0; i < 6; ++i) units.push_back(makeUnit(registry, 2.0f * static_cast<float>(i), 0.0f));
    std::vector<EntityIds::Id> ids;
    for (const entt::entity unit : units) ids.push_back(idOf(registry, unit));
    OrderWorld orders;
    FormationStore store;

    // What the units were doing before is a queued move the formation command replaces.
    Command before;
    before.type = static_cast<uint8_t>(CommandType::Move);
    before.units = ids;
    before.point = {-40 * kCommandUnitsPerMetre, 0, -40 * kCommandUnitsPerMetre};
    CHECK(OrderSystem::Update(registry, {before}, orders).applied == 1);

    std::vector<entt::entity> named;
    OrderHandlers handlers;
    CHECK(handlers.Register(kFormUp, [&named](entt::registry&, entt::entity unit, const Command&) {
        named.push_back(unit);
        return true;
    }));
    Command form;
    form.type = kFormUp;
    form.sequence = 1;
    form.units = ids;
    form.point = {5 * kCommandUnitsPerMetre, 0, 30 * kCommandUnitsPerMetre};
    const OrderReport report = OrderSystem::Update(registry, {form}, orders, &handlers);
    CHECK(report.applied == 1 && named.size() == 6);
    for (const entt::entity unit : named) CHECK(OrderSystem::Clear(registry, unit));
    const uint32_t group = store.Form(registry, named, shaped(FormationShape::Box, 2.0f));
    CHECK(store.Move(group, Commands::Position(form.point)));
    NavAgentWorld world;
    for (int i = 0; i < 1200; ++i) {
        CHECK(OrderSystem::Update(registry, {}, orders).applied == 0);
        step(registry, store, world);
    }
    CHECK(store.Find(group)->members.size() == 6);
    CHECK(store.Find(group)->status == FormationStatus::Arrived);
    CHECK(glm::length(store.Find(group)->leader - glm::vec2(5.0f, 30.0f)) < 1e-3f);

    // An ordinary order to one of them takes it out of the formation, which keeps the rest.
    Command alone;
    alone.type = static_cast<uint8_t>(CommandType::Move);
    alone.sequence = 2;
    alone.units = {ids[0]};
    alone.point = {-10 * kCommandUnitsPerMetre, 0, 0};
    OrderSystem::Update(registry, {alone}, orders);
    step(registry, store, world);
    CHECK(store.GroupOf(ids[0]) == 0 && store.Find(group)->members.size() == 5);
}

// ---- the groups as bytes, the hash and the checkpoint --------------------------------------------------------------------------------------

// Every part of the state: several shapes (a custom one), a group on the way along a path, a broken one, one that holds.
struct Scene3 {
    Ground ground{40, 40, false};
    entt::registry registry;
    FormationStore store;
    std::vector<entt::entity> units;
    uint32_t moving{0};
    uint32_t broken{0};
    uint32_t holding{0};
    Scene3() {
        for (uint32_t x = 0; x < 40; ++x) {
            if (x < 18 || x > 20) ground.wall(x, 20);
        }
        for (int i = 0; i < 12; ++i) units.push_back(makeUnit(registry, 3.0f + static_cast<float>(2 * (i % 4)), 3.0f + static_cast<float>(2 * (i / 4))));
        FormationTemplate triangle = shaped(FormationShape::Custom, 0.0f);
        triangle.offsets = {{0.0f, 1.0f}, {-1.0f, -1.0f}, {1.0f, -1.0f}, {0.0f, -2.0f}};
        moving = store.Form(registry, std::span<const entt::entity>(units.data(), 4), triangle);
        broken = store.Form(registry, std::span<const entt::entity>(units.data() + 4, 4), shaped(FormationShape::Wedge, 1.5f));
        holding = store.Form(registry, std::span<const entt::entity>(units.data() + 8, 4), shaped(FormationShape::Box, 1.5f, 2));
        CHECK(moving != 0 && broken != 0 && holding != 0);
        CHECK(store.Move(moving, {10.5f, 0.0f, 32.5f}));
        CHECK(store.Move(broken, {30.5f, 0.0f, 10.5f}));
        for (int i = 0; i < 60; ++i) step(registry, store, ground.world);
        CHECK(store.Break(broken));
    }
};

// Every field of two groups, one by one.
bool sameGroup(const Formation& a, const Formation& b) {
    bool same = a.id == b.id && a.shape.shape == b.shape.shape && a.shape.spacing == b.shape.spacing && a.shape.columns == b.shape.columns && a.shape.offsets == b.shape.offsets &&
                a.leader == b.leader && a.heading == b.heading && a.assignedHeading == b.assignedHeading && a.status == b.status && a.goal == b.goal && a.hasGoal == b.hasGoal &&
                a.placed == b.placed && a.reassign == b.reassign && a.snapHeading == b.snapHeading && a.leaderThere == b.leaderThere && a.route == b.route && a.cursor == b.cursor &&
                a.members.size() == b.members.size();
    for (size_t i = 0; same && i < a.members.size(); ++i) {
        const FormationMember& m = a.members[i];
        const FormationMember& n = b.members[i];
        same = m.unit == n.unit && m.slot == n.slot && m.issued == n.issued && m.issuedGoal == n.issuedGoal && m.issuedTarget == n.issuedTarget;
    }
    return same;
}

void testTheBytesGoBothWays() {
    Scene3 scene;
    const std::string bytes = scene.store.Encode();
    CHECK(bytes.size() > 200);
    CHECK_MSG(scene.store.Find(scene.moving)->route.size() > 1, "the moving group has no path to carry");
    FormationStore other;
    CHECK(other.Decode(bytes));
    CHECK(other.Encode() == bytes);
    CHECK(other.Size() == 3);
    for (const uint32_t group : {scene.moving, scene.broken, scene.holding}) {
        CHECK_MSG(other.Find(group) != nullptr && sameGroup(*scene.store.Find(group), *other.Find(group)), "group " + std::to_string(group) + " is not the one that was written");
    }
    CHECK(other.GroupOf(idOf(scene.registry, scene.units[0])) == scene.moving);
    CHECK(other.Find(scene.broken) != nullptr && other.Find(scene.broken)->status == FormationStatus::Broken);
    // The next group after a restore has the number it would have had.
    const entt::entity extra = makeUnit(scene.registry, 1.0f, 1.0f);
    const uint32_t next = scene.store.Form(scene.registry, std::vector<entt::entity>{extra}, shaped(FormationShape::Line, 1.0f));
    FormationStore third;
    CHECK(third.Decode(bytes));
    CHECK(third.Form(scene.registry, std::vector<entt::entity>{extra}, shaped(FormationShape::Line, 1.0f)) == next);

    // An empty store round-trips too, and replaces what was there.
    FormationStore empty;
    CHECK(third.Decode(empty.Encode()));
    CHECK(third.Size() == 0);
}

void testBytesThatAreNotGroupsAreRefused() {
    Scene3 scene;
    const std::string bytes = scene.store.Encode();
    FormationStore victim;
    CHECK(victim.Form(scene.registry, std::vector<entt::entity>{scene.units[0]}, shaped(FormationShape::Line, 1.0f)) != 0);
    const std::string before = victim.Encode();

    int accepted = 0;
    for (size_t length = 0; length < bytes.size(); ++length) {
        if (victim.Decode(std::string_view(bytes.data(), length))) ++accepted;
    }
    CHECK_MSG(accepted == 0, std::to_string(accepted) + " truncations accepted");
    CHECK(!victim.Decode(bytes + std::string(1, '\0')));
    CHECK(victim.Encode() == before);

    // Each byte changed: refused and the store untouched, or accepted and exactly what was given, and the next tick runs.
    int refused = 0;
    int kept = 0;
    for (size_t at = 0; at < bytes.size(); ++at) {
        std::string changed = bytes;
        changed[at] = static_cast<char>(changed[at] ^ 0x81);
        FormationStore probe;
        CHECK(probe.Decode(before));
        if (probe.Decode(changed)) {
            ++kept;
            CHECK_MSG(probe.Encode() == changed, "byte " + std::to_string(at) + " is not carried as it was given");
        } else {
            ++refused;
            CHECK_MSG(probe.Encode() == before, "byte " + std::to_string(at) + " was refused and the store changed");
        }
    }
    CHECK_MSG(refused > 40 && kept > 40, std::to_string(refused) + " refused, " + std::to_string(kept) + " accepted");

    // Two members holding one slot: the first group's first two, whose slots are at bytes 70 and 96 (header 9, group 49, member 26).
    const Formation& first = *scene.store.Find(scene.moving);
    CHECK(!first.reassign);
    std::string twice = bytes;
    CHECK(static_cast<uint8_t>(twice[70]) == first.members[0].slot && static_cast<uint8_t>(twice[96]) == first.members[1].slot);
    twice.replace(96, 4, bytes.substr(70, 4));
    CHECK(!victim.Decode(twice));
    CHECK(victim.Encode() == before);

    // A number that is not finite, in the leader's place.
    const glm::vec2 leader = scene.store.Find(scene.moving)->leader;
    std::string needle(4, '\0');
    const uint32_t bits = std::bit_cast<uint32_t>(leader.x);
    for (int i = 0; i < 4; ++i) needle[static_cast<size_t>(i)] = static_cast<char>((bits >> (8 * i)) & 0xffu);
    const size_t at = bytes.find(needle);
    CHECK(at != std::string::npos);
    if (at == std::string::npos) return;
    std::string broken = bytes;
    broken.replace(at, 4, std::string("\x00\x00\xc0\x7f", 4));
    CHECK(!victim.Decode(broken));
    CHECK(victim.Encode() == before);
}

void testTheStateHashHoldsTheFormations() {
    StateHash::ClearContributors();
    RuntimeState::ClearContributors();
    CHECK(FormationStore::RegisterContributor("game.formations"));
    CHECK(!FormationStore::RegisterContributor("game.formations"));
    Scene3 one;
    Scene3 two;
    const std::uint64_t unpublished = StateHash::Compute(one.registry);
    FormationStore::Publish(one.registry, "game.formations", &one.store);
    FormationStore::Publish(two.registry, "game.formations", &two.store);
    CHECK(StateHash::Compute(one.registry) != unpublished);
    CHECK(StateHash::Compute(one.registry) == StateHash::Compute(two.registry));
    const std::uint64_t before = StateHash::Compute(two.registry);
    CHECK(two.store.SetShape(two.holding, shaped(FormationShape::Line, 1.5f)));
    CHECK(StateHash::Compute(two.registry) != before);
    FormationStore::Publish(one.registry, "game.formations", nullptr);
    CHECK(StateHash::Compute(one.registry) == unpublished);
    StateHash::ClearContributors();
    RuntimeState::ClearContributors();
    StateHash::RegisterExtendedCoverage();
}

// A game with formations over a wall with a gap: two groups that move, break, take orders of their own and reform, at the same ticks in any run.
struct FormationGame final : EngineLayer {
    FormationStore* store{nullptr};
    NavGrid grid;
    NavAgentWorld world;
    uint32_t first{0};

    FormationGame() {
        CHECK(grid.Resize(40, 40));
        for (uint32_t x = 0; x < 40; ++x) {
            if (x < 18 || x > 20) grid.SetCost(x, 20, NavGrid::kBlocked);
        }
        world.grid = &grid;
    }
    const char* Name() const override { return "Formations"; }
    void OnAttach(entt::registry& registry) override { FormationStore::Publish(registry, "game.formations", store); }
    void OnDetach(entt::registry& registry) override { FormationStore::Publish(registry, "game.formations", nullptr); }
    void OnSceneChanged(entt::registry&) override { store->Clear(); }
    void OnFixedUpdate(entt::registry& registry, float dt) override {
        const auto* clock = registry.ctx().find<const SimulationClock>();
        const uint64_t tick = clock != nullptr ? clock->tick : 0u;
        std::vector<entt::entity> units;
        for (const entt::entity e : registry.view<const TagComponent>()) {
            if (registry.get<const TagComponent>(e).tag == "Unit") units.push_back(e);
        }
        std::sort(units.begin(), units.end(), [&registry](entt::entity a, entt::entity b) { return EntityIds::Before(registry, a, b); });
        if (tick == 1 && units.size() >= 12) {
            const std::span<const entt::entity> all(units);
            const uint32_t a = store->Form(registry, all.first(6), shaped(FormationShape::Box, 1.5f));
            const uint32_t b = store->Form(registry, all.subspan(6, 6), shaped(FormationShape::Wedge, 1.5f));
            store->Move(a, {10.5f, 0.0f, 32.5f});
            store->Move(b, {30.5f, 0.0f, 8.5f});
        }
        if (tick == 90) {
            store->Break(2);
            for (size_t i = 6; i < units.size(); ++i) NavAgentSystem::MoveTo(registry, units[i], {25.0f, 0.0f, 3.0f + static_cast<float>(i)});
        }
        if (tick == 200) store->Reform(2);
        if (tick == 240) store->SetShape(1, shaped(FormationShape::Circle, 1.5f));
        store->Update(registry, world, dt);
        NavAgentSystem::Update(registry, world, dt);
    }
};

void restProcess() {
    Input::IgnoreLiveDevices(false);
    Input::ClearBindings();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
    Input::BeginTickInput();
    Input::DiscardPendingTickInput();
    Application::ClearQuitRequest();
}

LaunchOptions headlessOptions(const std::filesystem::path& scene) {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = scene.string();
    options.maxFrames = 100000;
    options.fixedDelta = 1.0f / 60.0f;
    return options;
}

std::filesystem::path scratch(const std::string& name) {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / ("ss_hs7_formations_" + name);
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    std::filesystem::create_directories(folder, ec);
    return folder;
}

struct Trail {
    std::vector<std::uint64_t> hashes;   // at the save (or after the restoring frame), then after each frame
    std::string block;
};

// `saveAt` frames, a slot, then `frames` more; or, with `restore`, a fresh run that restores the slot at the end of its first frame.
Trail runGame(const std::filesystem::path& scene, const std::filesystem::path& folder, int saveAt, int frames, sg::SnapshotMode mode, bool restore) {
    restProcess();
    Trail trail;
    {
        FormationStore store;
        SimulationHost host(headlessOptions(scene));
        auto layer = std::make_unique<FormationGame>();
        layer->store = &store;
        host.PushLayer(std::move(layer));
        if (restore) {
            sg::RestoreOptions options;
            options.mode = mode;
            options.recover = false;
            const sg::RestoreResult restored = sg::Restore(host.Registry(), folder, "checkpoint", options);
            CHECK_MSG(restored.queued, restored.error);
            host.RunFrames(1);
        } else {
            host.RunFrames(saveAt);
            CHECK_MSG(store.Size() == 2, "the game made no groups");
            sg::WriteOptions options;
            options.mode = mode;
            options.slot.name = "checkpoint";
            options.slot.savedAt = 1798000000.0;
            const sg::WriteResult written = sg::Write(folder, "checkpoint", host.Registry(), options);
            CHECK_MSG(written.ok, written.error);
        }
        trail.hashes.push_back(host.Hash());
        for (int i = 0; i < frames; ++i) {
            host.RunFrames(1);
            trail.hashes.push_back(host.Hash());
        }
        std::string why;
        trail.block = RuntimeState::Capture(host.Registry(), why);
        CHECK_MSG(why.empty(), why);
    }
    restProcess();
    return trail;
}

int differing(const Trail& a, const Trail& b, size_t from) {
    int count = a.hashes.size() == b.hashes.size() ? 0 : 1000000;
    for (size_t i = from; i < std::min(a.hashes.size(), b.hashes.size()); ++i) count += a.hashes[i] != b.hashes[i] ? 1 : 0;
    return count;
}

// A checkpoint taken in the middle of a move and of a break resumes tick for tick; a gameplay save, which does not carry formations, does not.
void testACheckpointResumesTheFormations() {
    StateHash::ClearContributors();
    StateHash::RegisterExtendedCoverage();
    RuntimeState::ClearContributors();
    CHECK(FormationStore::RegisterContributor("game.formations"));

    const std::filesystem::path root = scratch("resume");
    const std::filesystem::path world = root / "world.scene";
    const std::filesystem::path start = root / "start.scene";
    {
        entt::registry registry;
        EntityIds::Attach(registry);
        for (int i = 0; i < 12; ++i) {
            const entt::entity e = makeUnit(registry, 3.0f + static_cast<float>(2 * (i % 6)), 4.0f + static_cast<float>(2 * (i / 6)));
            registry.emplace<TagComponent>(e, TagComponent{"Unit"});
        }
        CHECK(SceneSerializer::Serialize(registry, world.string()).ok);
        entt::registry empty;
        EntityIds::Attach(empty);
        CHECK(SceneSerializer::Serialize(empty, start.string()).ok);
    }

    for (const int saveAt : {45, 130, 230}) {
        const std::string label = "saved at " + std::to_string(saveAt);
        const Trail original = runGame(world, root / "slot", saveAt, 150, sg::SnapshotMode::Runtime, false);
        const Trail restored = runGame(start, root / "slot", saveAt, 150, sg::SnapshotMode::Runtime, true);
        CHECK_MSG(differing(original, restored, 1) == 0, label + ": " + std::to_string(differing(original, restored, 1)) + " hashes differ");
        CHECK_MSG(original.block == restored.block, label + ": the block at the end differs");

        const Trail before = runGame(world, root / "gameplay", saveAt, 150, sg::SnapshotMode::Gameplay, false);
        const Trail after = runGame(start, root / "gameplay", saveAt, 150, sg::SnapshotMode::Gameplay, true);
        CHECK_MSG(differing(before, after, 1) > 0, label + ": the Gameplay control brought the formations back");
    }
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    StateHash::ClearContributors();
    RuntimeState::ClearContributors();
    StateHash::RegisterExtendedCoverage();
}

// ---- a long run ------------------------------------------------------------------------------------------------------------------------------

struct Soaked {
    std::vector<std::string> states;   // every 200 ticks: the store's bytes and every unit's place, to the bit
    int inWall{0};
    int broken{0};     // an invariant that did not hold
    int formed{0};
    int arrived{0};
};

// 48 units on a 48 x 48 map with walls, told a random thing every 40 ticks for 10,000 ticks: forming, moving, breaking, reforming, reshaping, taking a unit
// out, disbanding, and orders of the game's own. `backwards` creates the entities in the opposite order, so the registry walks them differently.
// `slowedAt` makes every unit a hundredth slower from that tick: the control of the comparison.
Soaked soak(bool backwards, int slowedAt = -1) {
    constexpr int kUnits = 48;
    Ground ground(48, 48, true);
    for (uint32_t x = 0; x < 48; ++x) {
        if (x < 10 || (x > 13 && x < 34) || x > 37) ground.wall(x, 24);
    }
    for (uint32_t y = 6; y < 16; ++y) ground.wall(30, y);
    entt::registry registry;
    std::vector<entt::entity> units(static_cast<size_t>(kUnits), entt::entity{entt::null});
    for (int i = 0; i < kUnits; ++i) {
        const int at = backwards ? kUnits - 1 - i : i;
        units[static_cast<size_t>(at)] = makeUnit(registry, 2.5f + static_cast<float>(at % 12), 2.5f + static_cast<float>(at / 12), 0.0f, false);
        registry.get<NavAgentComponent>(units[static_cast<size_t>(at)]).maxSpeed = 3.0f + static_cast<float>(at % 3);
    }
    for (const entt::entity unit : units) EntityIds::Assign(registry, unit);

    FormationStore store;
    Soaked soaked;
    uint32_t seed = 2024u;
    const auto pick = [&seed](int n) {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<int>((seed >> 16) % static_cast<uint32_t>(n));
    };
    const auto openCell = [&]() {
        for (;;) {
            const uint32_t x = static_cast<uint32_t>(pick(44)) + 2u;
            const uint32_t y = static_cast<uint32_t>(pick(44)) + 2u;
            if (!ground.grid.Blocked(x, y)) return glm::vec3(static_cast<float>(x) + 0.5f, 0.0f, static_cast<float>(y) + 0.5f);
        }
    };
    for (int tick = 0; tick < 10000; ++tick) {
        if (tick % 40 == 0) {
            const std::vector<uint32_t> groups = store.Groups();
            const uint32_t group = groups.empty() ? 0 : groups[static_cast<size_t>(pick(static_cast<int>(groups.size())))];
            const int what = groups.size() < 3 ? 0 : pick(9);
            if (what == 0) {
                std::vector<entt::entity> taken;
                const int from = pick(kUnits);
                const int count = 4 + pick(12);
                for (int i = 0; i < count; ++i) taken.push_back(units[static_cast<size_t>((from + i) % kUnits)]);
                const FormationShape shape = static_cast<FormationShape>(pick(5));
                const uint32_t made = store.Form(registry, taken, shaped(shape, 1.0f + 0.25f * static_cast<float>(pick(4))));
                if (made != 0) {
                    ++soaked.formed;
                    store.Move(made, openCell());
                }
            } else if (what <= 2) {
                store.Move(group, openCell());
            } else if (what == 3) {
                store.Break(group);
            } else if (what == 4) {
                store.Reform(group);
            } else if (what == 5) {
                store.SetShape(group, shaped(static_cast<FormationShape>(pick(5)), 1.5f));
            } else if (what == 6) {
                store.Release(idOf(registry, units[static_cast<size_t>(pick(kUnits))]));
            } else if (what == 7) {
                const glm::vec3 to = openCell();  // drawn before the unit: see jitter
                NavAgentSystem::MoveTo(registry, units[static_cast<size_t>(pick(kUnits))], to);
            } else if (pick(2) == 0) {
                store.Disband(group);
            } else {
                store.Stop(group);
            }
        }
        if (tick == slowedAt) {
            for (const entt::entity unit : units) registry.get<NavAgentComponent>(unit).maxSpeed *= 0.99f;
        }
        step(registry, store, ground.world);
        soaked.inWall += inWalls(registry, ground, units);
        for (const uint32_t id : store.Groups()) {
            if (store.Find(id)->status == FormationStatus::Arrived) ++soaked.arrived;
        }
        if (tick % 200 == 199) {
            std::set<EntityIds::Id> seen;
            for (const uint32_t id : store.Groups()) {
                const Formation& group = *store.Find(id);
                std::set<uint32_t> slots;
                for (const FormationMember& member : group.members) {
                    if (!seen.insert(member.unit).second || store.GroupOf(member.unit) != id) ++soaked.broken;
                    slots.insert(member.slot);
                }
                if (!group.reassign && (slots.size() != group.members.size() || *slots.rbegin() + 1u != group.members.size())) ++soaked.broken;
                if (!std::isfinite(group.leader.x) || !std::isfinite(group.leader.y)) ++soaked.broken;
            }
            std::string state = store.Encode();
            for (const entt::entity unit : units) {
                const glm::vec3 at = registry.get<TransformComponent>(unit).position;
                if (!std::isfinite(at.x) || !std::isfinite(at.z)) ++soaked.broken;
                state += std::to_string(std::bit_cast<uint32_t>(at.x)) + "," + std::to_string(std::bit_cast<uint32_t>(at.z)) + ";";
            }
            soaked.states.push_back(std::move(state));
        }
    }
    return soaked;
}

// The long run's snapshots folded (FNV-1a), read on GCC 13.3, Linux x64: the value the same run must give on another compiler or CPU. It moves only when
// formations, the movement or the flow fields move.
constexpr uint64_t kFormationPin = 5735455111742410541ull;

uint64_t folded(const std::vector<std::string>& states) {
    uint64_t hash = 14695981039346656037ull;
    for (const std::string& state : states) {
        for (const char c : state) hash = (hash ^ static_cast<uint8_t>(c)) * 1099511628211ull;
    }
    return hash;
}

void testALongRunIsTheSameRun() {
    const Soaked once = soak(false);
    const Soaked again = soak(false);
    const Soaked backwards = soak(true);
    CHECK(once.states.size() == 50);
    CHECK_MSG(once.formed >= 10 && once.arrived > 100, std::to_string(once.formed) + " groups formed, " + std::to_string(once.arrived) + " group-ticks arrived");
    CHECK_MSG(once.broken == 0, std::to_string(once.broken) + " invariants broken");
    CHECK_MSG(once.inWall == 0, std::to_string(once.inWall) + " unit-ticks in a wall");
    int moved = 0;
    for (size_t i = 0; i < once.states.size(); ++i) {
        CHECK_MSG(i < again.states.size() && once.states[i] == again.states[i], "the second run differs at tick " + std::to_string(200 * i + 199));
        CHECK_MSG(i < backwards.states.size() && once.states[i] == backwards.states[i], "the run with the entities made backwards differs at tick " + std::to_string(200 * i + 199));
        if (i > 0 && once.states[i] != once.states[i - 1]) ++moved;
    }
    CHECK_MSG(moved > 40, std::to_string(moved) + " of 49 snapshots differ from the one before: the run stood still");
    CHECK_MSG(folded(once.states) == kFormationPin, "the long run is " + std::to_string(folded(once.states)) + ", not the pinned " + std::to_string(kFormationPin));
    const Soaked slowed = soak(false, 5000);
    CHECK_MSG(slowed.states.size() == 50 && slowed.states[24] == once.states[24] && slowed.states[25] != once.states[25], "units a hundredth slower are not seen by the comparison");
}

// Two formations that change places walk through each other; with a crowd (HS6) they go round each other and still end in their slots.
void testTwoFormationsWithACrowd() {
    for (const bool crowded : {true, false}) {
        Ground ground(40, 40, false);
        CrowdStore crowd;
        if (crowded) ground.world.crowd = &crowd;
        entt::registry registry;
        std::vector<entt::entity> south;
        std::vector<entt::entity> north;
        for (int i = 0; i < 6; ++i) south.push_back(makeUnit(registry, 18.0f + 1.5f * static_cast<float>(i % 3), 8.0f - 1.5f * static_cast<float>(i / 3)));
        for (int i = 0; i < 6; ++i) north.push_back(makeUnit(registry, 18.0f + 1.5f * static_cast<float>(i % 3), 28.0f + 1.5f * static_cast<float>(i / 3), 2.0f * kQuarterTurn));
        std::vector<entt::entity> units = south;
        units.insert(units.end(), north.begin(), north.end());
        FormationStore store;
        const uint32_t a = store.Form(registry, south, shaped(FormationShape::Box, 1.5f, 3));
        const uint32_t b = store.Form(registry, north, shaped(FormationShape::Box, 1.5f, 3));
        store.Update(registry, ground.world, kTick);
        CHECK(store.Move(a, {19.5f, 0.0f, 30.5f}));
        CHECK(store.Move(b, {19.5f, 0.0f, 8.5f}));
        float closest = 1.0e9f;
        bool arrived = false;
        for (int i = 0; i < 2400 && !arrived; ++i) {
            step(registry, store, ground.world);
            for (const entt::entity x : south) {
                for (const entt::entity y : north) closest = std::min(closest, glm::length(planeOf(registry, x) - planeOf(registry, y)));
            }
            arrived = store.Find(a)->status == FormationStatus::Arrived && store.Find(b)->status == FormationStatus::Arrived;
        }
        if (!crowded) {
            // The control of the measure: without the crowd they do run through each other.
            CHECK_MSG(closest < 0.4f, "the two groups never met: " + std::to_string(closest));
            continue;
        }
        CHECK_MSG(arrived, "formations with a crowd never arrived");
        CHECK_MSG(closest > 0.75f, "a unit of each came within " + std::to_string(closest) + " m, their radius is 0.4");
        for (const entt::entity unit : units) {
            const uint32_t group = store.GroupOf(idOf(registry, unit));
            CHECK(glm::length(planeOf(registry, unit) - slotPosition(store, registry, group, unit)) <= 0.3f);
        }
    }
}

} // namespace

static void runTests() {
    testTheSlotTables();
    testEveryShapeKeepsItsSpacing();
    testWhatIsNotAShape();
    testAnIdHandedToAnotherUnitIsNotTheMember();
    testTheTableComparisonCanFail();
    testRightIsAViewersRight();
    testFormingAGroup();
    testWhatCannotBeFormed();
    testWhereTheLeaderStands();
    testAGroupLosesWhoIsGone();
    testASmallGroupTakesTheNearest();
    testATieGoesToTheLowerId();
    testALargeGroupDoesNotCross();
    testTheCrossingOracleCanFail();
    testALargeCircleGoesRoundInOrder();
    testSlotsAreKeptUntilTheGroupChanges();
    testTheLeaderGoesAtTheSlowestsPace();
    testMembersArriveInTheirSlots();
    testAGroupFormsUpWhereItIs();
    testTheHeadingTurns();
    testAGroupGoesThroughAGap();
    testABlockedSlotMovesToTheNearestOpenCell();
    testASlotInAThinWallStaysOnItsSide();
    testAHeavyMembersPathIsNotSearchedEveryTick();
    testAMemberThatCannotWalkIsNotWaitedFor();
    testTheLeaderIsNotPutInAWalledYard();
    testAGroupThatReshapesIsMovingAgain();
    testMembersSharingAPlaceSettle();
    testAGoalNothingReachesIsStuck();
    testAWallBuiltOnTheLeadersPathIsFoundOut();
    testABigGroupsPathFitsItsUnits();
    testMovingWallsNeverLeaveAGroupMoving();
    testRetargetKeepsTheStuckWindow();
    testWalkableIsTheUnitsWalk();
    testABrokenFormationLeavesItsMembersAlone();
    testAUnitOrderedElsewhereLeaves();
    testStopHoldsWhereTheLeaderIs();
    testAGamesCommandMakesAFormation();
    testTheBytesGoBothWays();
    testBytesThatAreNotGroupsAreRefused();
    testTheStateHashHoldsTheFormations();
    testACheckpointResumesTheFormations();
    testALongRunIsTheSameRun();
    testTwoFormationsWithACrowd();
}

TEST_MAIN("test_formations", 4100)
