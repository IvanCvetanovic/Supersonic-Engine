// Formations (card HS7): the shapes, the groups and who takes which slot, the leader that the group follows, breaking and reforming, and the state a
// checkpoint and the oracle see. CPU only, no device.
//
// Positions on an XZ ground are (x, z).

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/Commands.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/FlowFieldCache.hpp"
#include "core/Formations.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/NavClearance.hpp"
#include "core/NavGrid.hpp"
#include "core/OrderSystem.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

using namespace Supersonic;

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

// A deterministic jitter in [-1, 1).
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
        for (int i = 0; i < 40; ++i) units.push_back(makeUnit(registry, 30.0f * jitter(seed), 30.0f * jitter(seed)));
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
    for (int i = 0; i < 40; ++i) units.push_back(makeUnit(registry, 30.0f * jitter(seed), 30.0f * jitter(seed)));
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
    for (int i = 0; i < 9; ++i) units.push_back(makeUnit(registry, 3.0f * jitter(seed), 3.0f * jitter(seed)));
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
    for (int i = 0; i < 6; ++i) units.push_back(makeUnit(registry, 5.0f * jitter(seed), 5.0f * jitter(seed)));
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

} // namespace

static void runTests() {
    testTheSlotTables();
    testEveryShapeKeepsItsSpacing();
    testWhatIsNotAShape();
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
    testAGoalNothingReachesIsStuck();
    testRetargetKeepsTheStuckWindow();
    testWalkableIsTheUnitsWalk();
    testABrokenFormationLeavesItsMembersAlone();
    testAUnitOrderedElsewhereLeaves();
    testStopHoldsWhereTheLeaderIs();
    testAGamesCommandMakesAFormation();
}

TEST_MAIN("test_formations", 1)
