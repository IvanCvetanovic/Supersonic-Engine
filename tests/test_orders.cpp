// The command and order layer (card HS10): the canonical command record, its bytes and order, the queues of orders on units, validation, the command log with hash
// checkpoints, lockstep and replay. CPU only, no device.
//
// Positions on an XZ ground are (x, z); a command's point is in whole 1/64 units.

#include "TestHarness.hpp"

#include "editor/InspectorPanel.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include "core/Application.hpp"
#include "core/CommandRecording.hpp"
#include "core/Commands.hpp"
#include "core/Components.hpp"
#include "core/CrowdAvoidance.hpp"
#include "core/EntityIds.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityLookup.hpp"
#include "core/FlowFieldCache.hpp"
#include "core/NavClearance.hpp"
#include "core/NavGrid.hpp"
#include "core/HeadlessRun.hpp"
#include "core/Input.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/OrderSystem.hpp"
#include "core/SaveGame.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/StateHash.hpp"
#include "core/TickInputProvider.hpp"
#include "core/net/LinkSimulator.hpp"
#include "core/net/LockstepSession.hpp"
#include "core/net/LoopbackTransport.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <array>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;
namespace fs = std::filesystem;
namespace sg = Supersonic::SaveGame;

namespace {

const float kNan = std::numeric_limits<float>::quiet_NaN();
const float kInf = std::numeric_limits<float>::infinity();
constexpr float kTick = 1.0f / 60.0f;

Command command(CommandType type, PlayerId player, uint32_t sequence, std::vector<EntityIds::Id> units, glm::ivec3 point = {0, 0, 0}, uint8_t flags = 0) {
    Command c;
    c.type = static_cast<uint8_t>(type);
    c.player = player;
    c.sequence = sequence;
    c.units = std::move(units);
    c.point = point;
    c.flags = flags;
    return c;
}

// A unit with an id, at a point, as a scene would have it.
entt::entity makeUnit(entt::registry& registry, const std::string& name, const glm::vec3& at, PlayerId owner = 0) {
    EntityIds::Attach(registry);
    const entt::entity e = registry.create();
    registry.emplace<TagComponent>(e, TagComponent{name});
    registry.emplace<TransformComponent>(e).position = at;
    registry.emplace<NavAgentComponent>(e);
    if (owner != 0) registry.emplace<OwnerComponent>(e, OwnerComponent{owner, owner});
    EntityIds::Assign(registry, e);
    return e;
}

std::string hex16(uint64_t value) {
    char buffer[17];
    std::snprintf(buffer, sizeof(buffer), "%016llx", static_cast<unsigned long long>(value));
    return buffer;
}

fs::path scratch(const std::string& name) {
    const fs::path folder = fs::temp_directory_path() / ("ss_hs10_" + name);
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    return folder;
}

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

LaunchOptions headlessOptions(const fs::path& scene, float step = 1.0f / 60.0f) {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = scene.string();
    options.maxFrames = 100000;
    options.fixedDelta = step;
    return options;
}

// Every field of a queue set to something a fresh one does not have.
OrderQueueComponent aFullQueue() {
    OrderQueueComponent q;
    q.orders[0] = {OrderKind::Patrol, {640, 0, -1280}};
    q.orders[1] = {OrderKind::Move, {1, -2, 3}};
    q.orders[2] = {OrderKind::AttackMove, {kCommandPointLimit, -kCommandPointLimit, 7}};
    q.orders[3] = {OrderKind::Stop, {0, 0, 0}};
    q.orders[4] = {OrderKind::Hold, {5, 5, 5}};
    q.count = 5;
    q.patrolFrom = {-64, 0, 128};
    q.patrolStarted = true;
    q.returning = true;
    q.issued = true;
    q.issuedTarget = {1.5f, 0.25f, -2.0f};
    return q;
}

std::string readWhole(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

// ---- the record ----------------------------------------------------------------------------------------------------------------

void testAPointIsQuantisedToWholeSixtyFourths() {
    glm::ivec3 q{7, 7, 7};
    CHECK(Commands::Quantise({1.0f, -2.5f, 0.0f}, q));
    CHECK_MSG(q == glm::ivec3(64, -160, 0), "got " + std::to_string(q.x) + " " + std::to_string(q.y) + " " + std::to_string(q.z));
    // Halves go up, on both sides of zero.
    CHECK(Commands::Quantise({0.5f / 64.0f, -0.5f / 64.0f, 1.5f / 64.0f}, q));
    CHECK(q == glm::ivec3(1, 0, 2));
    // The control: a quarter step off rounds to the other integer.
    CHECK(Commands::Quantise({0.25f / 64.0f, 0.75f / 64.0f, -0.75f / 64.0f}, q));
    CHECK(q == glm::ivec3(0, 1, -1));
    // What a quantised point says, back as a float, is itself quantised to the same integers.
    for (const glm::ivec3 p : {glm::ivec3(0), glm::ivec3(1, -1, 64), glm::ivec3(123456, -654321, 7), glm::ivec3(1 << 23, -(1 << 23), 5)}) {
        glm::ivec3 back{};
        CHECK(Commands::Quantise(Commands::Position(p), back));
        CHECK(back == p);
    }
    CHECK(Commands::Position({64, -32, 1}) == glm::vec3(1.0f, -0.5f, 0.015625f));
    // Refused, and `out` untouched: not finite, or past the limit.
    q = {1, 2, 3};
    CHECK(!Commands::Quantise({kNan, 0.0f, 0.0f}, q));
    CHECK(!Commands::Quantise({0.0f, kInf, 0.0f}, q));
    CHECK(!Commands::Quantise({0.0f, 0.0f, -kInf}, q));
    CHECK(!Commands::Quantise({3.0e7f, 0.0f, 0.0f}, q));
    CHECK(!Commands::Quantise({0.0f, -3.0e7f, 0.0f}, q));
    CHECK(q == glm::ivec3(1, 2, 3));
    CHECK(Commands::Quantise({16777216.0f, -16777216.0f, 0.0f}, q));
    CHECK(q == glm::ivec3(kCommandPointLimit, -kCommandPointLimit, 0));
}

void testCommandsAreOrderedByPlayerThenSequence() {
    const std::vector<Command> want = {
        command(CommandType::Move, 0, 1, {1, 2}, {10, 0, 10}),
        command(CommandType::Move, 0, 2, {3}, {1, 0, 1}),
        command(CommandType::Stop, 1, 0, {4}),
        command(CommandType::Patrol, 1, 0, {4}, {5, 0, 5}),     // the same player and sequence, so what it says decides
        command(CommandType::Patrol, 1, 0, {4}, {6, 0, 5}),     // and two that differ only in the point both stay
        command(CommandType::Hold, 2, 0, {9, 11, 12}),
    };
    std::vector<Command> shuffled = {want[4], want[1], want[5], want[3], want[0], want[2]};
    // The units in any order, and a repeat and a 0 among them: the same command.
    shuffled[2].units = {12, 9, 11, 9, 0};
    CHECK(Commands::SortAndDeduplicate(shuffled) == 0);
    CHECK(shuffled == want);
    // An exact repeat (a datagram that arrived twice) is dropped.
    std::vector<Command> twice = {want[1], want[0], want[1], want[0], want[1]};
    CHECK(Commands::SortAndDeduplicate(twice) == 3);
    CHECK((twice == std::vector<Command>{want[0], want[1]}));
    // Every submission order gives one list.
    std::vector<Command> permuted = want;
    std::sort(permuted.begin(), permuted.end(), [](const Command& a, const Command& b) { return Commands::Before(b, a); });
    CHECK(!(permuted == want));    // (the control: an order that is not sorted is not equal to it)
    CHECK(Commands::SortAndDeduplicate(permuted) == 0);
    CHECK(permuted == want);
    // Before is irreflexive and antisymmetric over the list.
    for (size_t i = 0; i < want.size(); ++i) {
        CHECK(!Commands::Before(want[i], want[i]));
        for (size_t j = i + 1; j < want.size(); ++j) {
            CHECK(Commands::Before(want[i], want[j]));
            CHECK(!Commands::Before(want[j], want[i]));
        }
    }
}

std::vector<Command> aMixedList() {
    std::vector<Command> list;
    list.push_back(command(CommandType::Move, 0, 1, {1, 2, 3, 1000000}, {640, -64, 12800}));
    list.push_back(command(CommandType::AttackMove, 3, 0xffffffffu, {EntityIds::kMax - 1, EntityIds::kMax}, {kCommandPointLimit, -kCommandPointLimit, 0}, kCommandQueue));
    list.push_back(command(CommandType::Stop, 255, 7, {}));
    Command follow = command(CommandType::Move, 1, 2, {5});
    follow.target = 77;
    follow.type = 200;    // a game's own type
    follow.flags = 0xfe;
    list.push_back(follow);
    return list;
}

void testTheBytesRoundTrip() {
    const std::vector<Command> list = aMixedList();
    std::vector<uint8_t> bytes;
    CHECK(Commands::Encode(list, bytes));
    CHECK(!bytes.empty());
    std::vector<Command> back;
    CHECK(Commands::Decode(bytes.data(), bytes.size(), back));
    CHECK(back == list);
    // Deterministic, and canonical: units in any order encode as the same bytes.
    std::vector<Command> shuffled = list;
    shuffled[0].units = {1000000, 3, 1, 2, 2, 0};
    std::vector<uint8_t> again;
    CHECK(Commands::Encode(shuffled, again));
    CHECK(again == bytes);
    // The control: a changed point changes the bytes.
    std::vector<Command> moved = list;
    moved[0].point.x += 1;
    CHECK(Commands::Encode(moved, again));
    CHECK(again != bytes);
    // Nothing, and one command with nothing in it.
    CHECK(Commands::Encode({}, again));
    CHECK(Commands::Decode(again.data(), again.size(), back));
    CHECK(back.empty());
}

void testBytesEncodeDoesNotWriteAreRefused() {
    std::vector<uint8_t> bytes;
    CHECK(Commands::Encode(aMixedList(), bytes));
    std::vector<Command> back;
    // Every truncation, and a byte of anything after the end.
    int refused = 0;
    for (size_t size = 0; size < bytes.size(); ++size) {
        back.assign(3, Command{});
        const bool ok = Commands::Decode(bytes.data(), size, back);
        refused += (!ok && back.empty()) ? 1 : 0;
    }
    CHECK_EQ(refused, static_cast<int>(bytes.size()));
    std::vector<uint8_t> longer = bytes;
    longer.push_back(0);
    CHECK(!Commands::Decode(longer.data(), longer.size(), back));
    // A padding bit set: find one by flipping the top bit of the last byte when the message ends inside it.
    std::vector<uint8_t> one;
    CHECK(Commands::Encode(std::vector<Command>{command(CommandType::Stop, 0, 0, {})}, one));
    std::vector<uint8_t> padded = one;
    if (!padded.empty()) padded.back() = static_cast<uint8_t>(padded.back() | 0x80u);
    if (padded != one) CHECK(!Commands::Decode(padded.data(), padded.size(), back));
    // Every single bit of a small message flipped: refused, or a different message that encodes as exactly those bytes (one encoding for one value).
    std::vector<uint8_t> small;
    CHECK(Commands::Encode(std::vector<Command>{command(CommandType::Move, 1, 300, {5, 6, 9}, {128, 0, -128})}, small));
    int strange = 0;
    for (size_t bit = 0; bit < small.size() * 8; ++bit) {
        std::vector<uint8_t> changed = small;
        changed[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
        if (!Commands::Decode(changed.data(), changed.size(), back)) continue;
        std::vector<uint8_t> re;
        if (!Commands::Encode(back, re) || re != changed) ++strange;
    }
    CHECK_EQ(strange, 0);
    // Too much is refused: more commands than a payload may name, more units than a command may hold, an id past the largest, a point past the limit, a byte limit.
    std::vector<uint8_t> out;
    CHECK(!Commands::Encode(std::vector<Command>(Commands::kMaxPerPayload + 1, command(CommandType::Stop, 0, 0, {1})), out));
    CHECK(out.empty());
    std::vector<EntityIds::Id> many;
    for (size_t i = 0; i <= Commands::kMaxUnits; ++i) many.push_back(i + 1);
    CHECK(!Commands::Encode(std::vector<Command>{command(CommandType::Stop, 0, 0, many)}, out));
    many.pop_back();
    CHECK(Commands::Encode(std::vector<Command>{command(CommandType::Stop, 0, 0, many)}, out));
    CHECK(Commands::Decode(out.data(), out.size(), back));
    CHECK(back.size() == 1 && back[0].units.size() == Commands::kMaxUnits);
    CHECK(!Commands::Encode(std::vector<Command>{command(CommandType::Stop, 0, 0, {EntityIds::kMax + 1})}, out));
    CHECK(!Commands::Encode(std::vector<Command>{command(CommandType::Move, 0, 0, {1}, {kCommandPointLimit + 1, 0, 0})}, out));
    CHECK(!Commands::Encode(std::vector<Command>{command(CommandType::Move, 0, 0, {1})}, out, 3));
}

void testAPayloadIsOnlyItsSendersCommands() {
    std::vector<uint8_t> bytes;
    CHECK(Commands::Encode(std::vector<Command>{command(CommandType::Move, 2, 1, {1}), command(CommandType::Move, 2, 2, {2})}, bytes));
    std::vector<Command> back;
    CHECK(Commands::DecodeFrom(2, bytes.data(), bytes.size(), back));
    CHECK(back.size() == 2);
    CHECK(!Commands::DecodeFrom(1, bytes.data(), bytes.size(), back));
    CHECK(back.empty());
    // One command of another player refuses the payload.
    CHECK(Commands::Encode(std::vector<Command>{command(CommandType::Move, 2, 1, {1}), command(CommandType::Move, 3, 2, {2})}, bytes));
    CHECK(!Commands::DecodeFrom(2, bytes.data(), bytes.size(), back));
    CHECK(Commands::Decode(bytes.data(), bytes.size(), back));
}

void testTheBufferHandsOutATicksCommandsOnce() {
    CommandBuffer buffer;
    CHECK(buffer.Submit(5, command(CommandType::Move, 1, 2, {3, 1, 2})));
    CHECK(buffer.Submit(5, command(CommandType::Move, 0, 9, {4})));
    CHECK(buffer.Submit(5, command(CommandType::Move, 0, 9, {4})));    // a repeat
    CHECK(buffer.Submit(6, command(CommandType::Stop, 0, 10, {4})));
    CHECK(buffer.Pending() == 4);
    CHECK(buffer.Take(4).empty());
    const std::vector<Command> five = buffer.Take(5);
    CHECK(five.size() == 2);
    CHECK(five.size() == 2 && five[0].player == 0 && five[1].player == 1 && (five[1].units == std::vector<EntityIds::Id>{1, 2, 3}));
    CHECK(buffer.Pending() == 1);
    CHECK(buffer.Take(5).empty());
    // A command for a tick already taken is refused and counted; the control: the next tick is not.
    CHECK(buffer.Refused() == 0);
    CHECK(!buffer.Submit(5, command(CommandType::Stop, 0, 11, {4})));
    CHECK(!buffer.Submit(2, command(CommandType::Stop, 0, 12, {4})));
    CHECK(buffer.Refused() == 2);
    CHECK(buffer.Submit(6, command(CommandType::Stop, 0, 13, {5})));
    // A tick skipped loses its commands, counted.
    CHECK(buffer.Submit(8, command(CommandType::Stop, 0, 14, {5})));
    CHECK(buffer.Take(9).empty());
    CHECK(buffer.Refused() == 5);    // the two at 6 and the one at 8
    CHECK(buffer.Pending() == 0);
    // Clear drops what waits and keeps what has been taken.
    CHECK(buffer.Submit(20, command(CommandType::Stop, 0, 15, {5})));
    buffer.Clear();
    CHECK(buffer.Pending() == 0);
    CHECK(buffer.Take(20).empty());
    CHECK(!buffer.Submit(3, command(CommandType::Stop, 0, 16, {5})));
    // Bounded: a flood is refused and counted, never grown.
    CommandBuffer small;
    bool all = true;
    for (size_t i = 0; i < CommandBuffer::kMaxPending; ++i) all = small.Submit(1, command(CommandType::Stop, 0, static_cast<uint32_t>(i), {1})) && all;
    CHECK(all);
    CHECK(!small.Submit(1, command(CommandType::Stop, 0, 1u << 30, {1})));
    CHECK(small.Refused() == 1);
    CHECK(small.Take(1).size() == CommandBuffer::kMaxPending);
}

void testTheCurrentTickIsTheOneRunning() {
    entt::registry registry;
    CHECK(Commands::CurrentTick(registry) == 0);
    SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
    CHECK(Commands::CurrentTick(registry) == 0);
    clock.runTick = 1;    // the clock step has counted the first tick: it is tick 0
    CHECK(Commands::CurrentTick(registry) == 0);
    clock.runTick = 2;
    CHECK(Commands::CurrentTick(registry) == 1);
    clock.runTick = 1000;
    CHECK(Commands::CurrentTick(registry) == 999);
}

// ---- the system ----------------------------------------------------------------------------------------------------------------

// A grid, and what a layer does every tick with it: the orders first, then the agents, then the fields' work.
struct Arena {
    NavGrid grid;
    NavClearance classes;
    FlowFieldCache flows;
    OrderWorld world;
    OrderReport total;
    Arena(uint32_t width, uint32_t height, bool withGrid = true, bool withFlows = false) {
        CHECK(grid.Resize(width, height));
        if (withGrid) {
            world.nav.grid = &grid;
            world.nav.classes = &classes;
        }
        if (withFlows) world.nav.flows = &flows;
    }
    void wall(uint32_t x, uint32_t y) { grid.SetCost(x, y, NavGrid::kBlocked); }
    OrderReport tick(entt::registry& registry, const std::vector<Command>& commands = {}, const OrderHandlers* handlers = nullptr) {
        const OrderReport r = OrderSystem::Update(registry, commands, world, handlers);
        NavAgentSystem::Update(registry, world.nav, kTick);
        flows.Step(100000);
        total.applied += r.applied;
        total.illegal += r.illegal;
        total.unknownType += r.unknownType;
        total.deadUnits += r.deadUnits;
        total.unownedUnits += r.unownedUnits;
        total.notOrderable += r.notOrderable;
        total.queueFull += r.queueFull;
        total.behindEndless += r.behindEndless;
        total.completed += r.completed;
        total.gaveUp += r.gaveUp;
        total.noRoute += r.noRoute;
        return r;
    }
    void run(entt::registry& registry, int ticks) {
        for (int i = 0; i < ticks; ++i) tick(registry);
    }
};

glm::vec3 positionOf(const entt::registry& registry, entt::entity e) { return registry.get<TransformComponent>(e).position; }

float planarDistance(const glm::vec3& a, const glm::vec3& b) { return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.z - b.z) * (a.z - b.z)); }

glm::ivec3 at(float x, float z) {
    glm::ivec3 q{};
    CHECK(Commands::Quantise({x, 0.0f, z}, q));
    return q;
}

const OrderQueueComponent* queueOf(const entt::registry& registry, entt::entity e) { return registry.try_get<OrderQueueComponent>(e); }

// The unit's queue, or an empty one for a unit with none, so that a check of a missing queue fails and does not crash.
const OrderQueueComponent& orderOf(const entt::registry& registry, entt::entity e) {
    static const OrderQueueComponent none{};
    const OrderQueueComponent* q = queueOf(registry, e);
    return q ? *q : none;
}

uint32_t countOf(const entt::registry& registry, entt::entity e) {
    const OrderQueueComponent* q = queueOf(registry, e);
    return q ? q->count : 0;
}

EntityIds::Id idOf(const entt::registry& registry, entt::entity e) { return EntityIds::Of(registry, e); }

Command moveTo(PlayerId player, uint32_t sequence, std::vector<EntityIds::Id> units, float x, float z, uint8_t flags = 0, CommandType type = CommandType::Move) {
    return command(type, player, sequence, std::move(units), at(x, z), flags);
}

void testAnInvalidCommandIsDroppedAndCounted() {
    Arena arena(32, 32, false);
    entt::registry registry;
    const entt::entity mine = makeUnit(registry, "Mine", {1.5f, 0, 1.5f});
    const entt::entity theirs = makeUnit(registry, "Theirs", {2.5f, 0, 1.5f}, 1);
    const entt::entity rock = registry.create();    // an entity with no agent, but an id
    registry.emplace<TransformComponent>(rock);
    EntityIds::Assign(registry, rock);
    const entt::entity off = makeUnit(registry, "Off", {3.5f, 0, 1.5f});
    registry.emplace<InactiveComponent>(off);
    const entt::entity gone = makeUnit(registry, "Gone", {4.5f, 0, 1.5f});
    const EntityIds::Id goneId = idOf(registry, gone);
    registry.destroy(gone);
    const std::vector<EntityIds::Id> all = {idOf(registry, mine), idOf(registry, theirs), idOf(registry, rock), idOf(registry, off), goneId, 9999};
    OrderReport r = arena.tick(registry, {moveTo(0, 1, all, 10.5f, 1.5f)});
    CHECK_EQ(r.applied, 1u);
    CHECK_EQ(r.unownedUnits, 1u);
    CHECK_EQ(r.notOrderable, 2u);
    CHECK_EQ(r.deadUnits, 2u);
    CHECK_EQ(countOf(registry, mine), 1u);
    CHECK(!queueOf(registry, theirs) && !queueOf(registry, rock) && !queueOf(registry, off));
    // The control: the same command from the other player reaches their unit and not mine.
    arena.tick(registry, {moveTo(1, 2, all, 10.5f, 8.5f)});
    CHECK_EQ(countOf(registry, theirs), 1u);
    CHECK(countOf(registry, mine) == 1u && orderOf(registry, mine).orders[0].point == at(10.5f, 1.5f));
    // A command of no units, with a target, with a flag nobody knows: illegal, and nothing changes.
    const uint64_t before = StateHash::Compute(registry);
    const std::vector<EntityIds::Id> one = {idOf(registry, mine)};
    Command targeted = moveTo(0, 3, one, 2.5f, 2.5f);
    targeted.target = idOf(registry, theirs);
    Command flagged = moveTo(0, 4, one, 2.5f, 2.5f, 0x80);
    arena.total = {};
    Command far = moveTo(0, 6, one, 2.5f, 2.5f);
    far.point.x = kCommandPointLimit + 1;
    r = OrderSystem::Update(registry, {targeted, flagged, moveTo(0, 5, {}, 2.5f, 2.5f), far}, arena.world);
    CHECK_EQ(r.illegal, 4u);
    CHECK_EQ(r.applied, 0u);
    // Types nothing knows: 0, a built-in number nothing uses, the last one under the game's, a game's own without a handler.
    std::vector<Command> unknown;
    for (const uint8_t type : {uint8_t{0}, uint8_t{6}, uint8_t{63}, kGameCommandFirst}) {
        Command c = moveTo(0, 10u + type, one, 2.5f, 2.5f);
        c.type = type;
        unknown.push_back(c);
    }
    r = OrderSystem::Update(registry, unknown, arena.world);
    CHECK_EQ(r.unknownType, 4u);
    CHECK_EQ(r.applied, 0u);
    CHECK(StateHash::Compute(registry) == before);
    // The control: the same command mended applies.
    r = OrderSystem::Update(registry, {moveTo(0, 90, one, 2.5f, 2.5f)}, arena.world);
    CHECK_EQ(r.applied, 1u);
    CHECK(orderOf(registry, mine).orders[0].point == at(2.5f, 2.5f));
}

void testAQueueWalksItsPointsInOrder() {
    for (const bool queued : {true, false}) {
        Arena arena(32, 32, false);
        entt::registry registry;
        const entt::entity unit = makeUnit(registry, "Unit", {1.5f, 0, 1.5f});
        const std::vector<EntityIds::Id> one = {idOf(registry, unit)};
        const uint8_t flags = queued ? kCommandQueue : 0;
        const std::vector<glm::vec3> points = {{6.5f, 0, 1.5f}, {6.5f, 0, 6.5f}, {1.5f, 0, 6.5f}};
        std::vector<Command> commands;
        for (size_t i = 0; i < points.size(); ++i) commands.push_back(moveTo(0, static_cast<uint32_t>(i), one, points[i].x, points[i].z, static_cast<uint8_t>(i == 0 ? 0 : flags)));
        arena.tick(registry, commands);
        CHECK_EQ(countOf(registry, unit), queued ? 3u : 1u);
        std::vector<glm::vec3> reached;
        uint32_t last = countOf(registry, unit);
        for (int t = 0; t < 900 && countOf(registry, unit) > 0; ++t) {
            arena.tick(registry);
            if (countOf(registry, unit) < last) reached.push_back(positionOf(registry, unit));
            last = countOf(registry, unit);
        }
        CHECK_EQ(countOf(registry, unit), 0u);
        CHECK_EQ(arena.total.completed, queued ? 3u : 1u);
        CHECK_EQ(reached.size(), queued ? 3u : 1u);
        for (size_t i = 0; i < reached.size(); ++i) {
            const glm::vec3 point = queued ? points[i] : points.back();
            CHECK_MSG(planarDistance(reached[i], point) < 0.6f, "order " + std::to_string(i) + " ended " + std::to_string(planarDistance(reached[i], point)) + " m away");
        }
    }
}

void testAReplacedOrderIsTheNewOne() {
    Arena arena(32, 32, false);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {1.5f, 0, 1.5f});
    const std::vector<EntityIds::Id> one = {idOf(registry, unit)};
    arena.tick(registry, {moveTo(0, 1, one, 20.5f, 1.5f)});
    arena.run(registry, 10);
    arena.tick(registry, {moveTo(0, 2, one, 1.5f, 5.5f)});
    CHECK_EQ(countOf(registry, unit), 1u);
    CHECK(planarDistance(registry.get<NavAgentComponent>(unit).state.target, {1.5f, 0, 5.5f}) < 0.02f);
    arena.run(registry, 400);
    CHECK_EQ(countOf(registry, unit), 0u);
    CHECK(planarDistance(positionOf(registry, unit), {1.5f, 0, 5.5f}) < 0.5f);
    CHECK_EQ(arena.total.completed, 1u);
}

// A new order replaces the old one even when no way to it is found: the unit stops, it does not go on with what the player took back.
void testAReplacedOrderWithNoWayStopsTheUnit() {
    for (const uint8_t flags : {uint8_t{0}, kCommandQueue}) {
        Arena arena(40, 40, true, false);
        for (uint32_t x = 10; x < 15; ++x) {
            arena.wall(x, 30);
            arena.wall(x, 34);
        }
        for (uint32_t y = 30; y < 35; ++y) {
            arena.wall(10, y);
            arena.wall(14, y);
        }
        entt::registry registry;
        const entt::entity unit = makeUnit(registry, "Unit", {1.5f, 0, 5.5f});
        const std::vector<EntityIds::Id> one = {idOf(registry, unit)};
        arena.tick(registry, {moveTo(0, 1, one, 35.5f, 5.5f)});
        arena.run(registry, 60);
        arena.tick(registry, {moveTo(0, 2, one, 12.5f, 32.5f, flags)});   // into the sealed pocket
        const glm::vec3 there = positionOf(registry, unit);
        arena.run(registry, 1200);
        if (flags == 0) {
            CHECK_EQ(arena.total.noRoute, 1u);
            CHECK_EQ(countOf(registry, unit), 0u);
            CHECK_MSG(planarDistance(positionOf(registry, unit), there) < 0.5f, "it went on to " + std::to_string(positionOf(registry, unit).x));
            CHECK(registry.get<NavAgentComponent>(unit).state.goal == NavAgentComponent::Goal::None);
        } else {
            // A queued order only takes the next turn: the one before it is carried out first.
            CHECK_EQ(arena.total.noRoute, 1u);
            CHECK(planarDistance(positionOf(registry, unit), {35.5f, 0, 5.5f}) < 0.5f);
        }
    }
}

// A crowd ordered to a point and then to another goes round the first as it arrives round a single destination: the units that have gone on are not left
// there for Update to count, so the queue moves a unit on once it is inside the room the units still going there take.
void testACrowdDoesNotJamOnAWaypoint() {
    for (const int count : {30, 60}) {
        Arena arena(80, 80, true, true);
        CrowdStore crowd;
        arena.world.nav.crowd = &crowd;
        entt::registry registry;
        std::vector<entt::entity> units;
        std::vector<EntityIds::Id> ids;
        for (int i = 0; i < count; ++i) {
            units.push_back(makeUnit(registry, "Unit" + std::to_string(i), {8.5f + 1.2f * static_cast<float>(i % 6), 0.0f, 8.5f + 1.2f * static_cast<float>(i / 6)}));
            ids.push_back(idOf(registry, units.back()));
        }
        arena.tick(registry, {moveTo(0, 1, ids, 30.5f, 30.5f), moveTo(0, 2, ids, 50.5f, 30.5f, kCommandQueue)});
        for (int i = 0; i < 60 * 30; ++i) arena.tick(registry);
        float farthest = 0.0f;
        uint32_t queued = 0;
        for (const entt::entity unit : units) {
            farthest = std::max(farthest, planarDistance(positionOf(registry, unit), {50.5f, 0, 30.5f}));
            queued += countOf(registry, unit);
        }
        const std::string name = std::to_string(count) + " units";
        CHECK_MSG(queued == 0u, name + ": " + std::to_string(queued) + " orders not ended");
        CHECK_MSG(arena.total.gaveUp <= static_cast<uint32_t>(count) / 10u, name + ": " + std::to_string(arena.total.gaveUp) + " legs given up");
        CHECK_MSG(farthest < (count == 30 ? 6.0f : 8.0f), name + ": the farthest ends " + std::to_string(farthest) + " m from the last point");
    }
    // A unit on its own goes all the way to the waypoint before it turns for the next.
    Arena arena(80, 80, true, false);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {8.5f, 0, 8.5f});
    const std::vector<EntityIds::Id> one = {idOf(registry, unit)};
    arena.tick(registry, {moveTo(0, 1, one, 30.5f, 30.5f), moveTo(0, 2, one, 50.5f, 30.5f, kCommandQueue)});
    float nearest = 1000.0f;
    while (countOf(registry, unit) == 2u && arena.total.gaveUp == 0u) {
        arena.tick(registry);
        nearest = std::min(nearest, planarDistance(positionOf(registry, unit), {30.5f, 0, 30.5f}));
    }
    CHECK_MSG(nearest < 0.3f, std::to_string(nearest));
}

void testStopAndHold() {
    Arena arena(32, 32, false);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {1.5f, 0, 1.5f});
    const std::vector<EntityIds::Id> one = {idOf(registry, unit)};
    // Stop replaces everything, and ends at once.
    arena.tick(registry, {moveTo(0, 1, one, 20.5f, 1.5f), moveTo(0, 2, one, 20.5f, 9.5f, kCommandQueue)});
    arena.run(registry, 30);
    arena.tick(registry, {command(CommandType::Stop, 0, 3, one)});
    CHECK_EQ(countOf(registry, unit), 0u);
    CHECK(registry.get<NavAgentComponent>(unit).state.goal == NavAgentComponent::Goal::None);
    arena.run(registry, 60);
    const glm::vec3 rested = positionOf(registry, unit);
    arena.run(registry, 30);
    CHECK(positionOf(registry, unit) == rested);
    CHECK(rested.x < 10.0f);
    // A queued Stop ends a move: the move is finished, then the unit stops.
    arena.total = {};
    arena.tick(registry, {moveTo(0, 4, one, 6.5f, 1.5f), command(CommandType::Stop, 0, 5, one, {0, 0, 0}, kCommandQueue)});
    CHECK_EQ(countOf(registry, unit), 2u);
    arena.run(registry, 600);
    CHECK_EQ(countOf(registry, unit), 0u);
    CHECK_EQ(arena.total.completed, 2u);
    CHECK(planarDistance(positionOf(registry, unit), {6.5f, 0, 1.5f}) < 0.6f);
    // Hold never ends, and nothing queues behind it.
    arena.tick(registry, {command(CommandType::Hold, 0, 6, one)});
    arena.run(registry, 200);
    CHECK_EQ(countOf(registry, unit), 1u);
    CHECK(registry.get<NavAgentComponent>(unit).state.goal == NavAgentComponent::Goal::None);
    arena.total = {};
    arena.tick(registry, {moveTo(0, 7, one, 20.5f, 1.5f, kCommandQueue)});
    CHECK_EQ(arena.total.behindEndless, 1u);
    CHECK_EQ(countOf(registry, unit), 1u);
    CHECK_EQ(arena.total.applied, 0u);
    // Nor behind a patrol.
    arena.total = {};
    arena.tick(registry, {moveTo(0, 8, one, 9.5f, 1.5f, 0, CommandType::Patrol), moveTo(0, 9, one, 20.5f, 1.5f, kCommandQueue)});
    CHECK_EQ(arena.total.behindEndless, 1u);
    CHECK_EQ(countOf(registry, unit), 1u);
    // The control: without the queue flag it replaces.
    arena.total = {};
    arena.tick(registry, {command(CommandType::Hold, 0, 10, one), moveTo(0, 11, one, 2.5f, 1.5f)});
    CHECK_EQ(arena.total.behindEndless, 0u);
    CHECK(orderOf(registry, unit).orders[0].kind == OrderKind::Move);
    // A queue has eight places.
    arena.total = {};
    std::vector<Command> many = {moveTo(0, 12, one, 20.5f, 1.5f)};
    for (uint32_t i = 0; i < OrderQueueComponent::kCapacity; ++i) many.push_back(moveTo(0, 13 + i, one, 20.5f, 1.5f + static_cast<float>(i), kCommandQueue));
    arena.tick(registry, many);
    CHECK_EQ(countOf(registry, unit), OrderQueueComponent::kCapacity);
    CHECK_EQ(arena.total.queueFull, 1u);
}

void testPatrolGoesAndComesBack() {
    Arena arena(32, 32, false);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {2.5f, 0, 2.5f});
    const std::vector<EntityIds::Id> one = {idOf(registry, unit)};
    arena.tick(registry, {moveTo(0, 1, one, 8.5f, 2.5f, 0, CommandType::Patrol)});
    const OrderQueueComponent q = orderOf(registry, unit);
    CHECK(q.patrolStarted && q.patrolFrom == at(2.5f, 2.5f));
    int turns = 0;
    bool back = false;
    float farthest = 0.0f;
    float nearestAfter = 100.0f;
    for (int t = 0; t < 1200; ++t) {
        arena.tick(registry);
        const bool now = orderOf(registry, unit).returning;
        if (now != back) ++turns;
        back = now;
        farthest = std::max(farthest, positionOf(registry, unit).x);
        if (turns > 0 && !now) nearestAfter = std::min(nearestAfter, positionOf(registry, unit).x);
    }
    CHECK_MSG(turns >= 4, "turned " + std::to_string(turns) + " times");
    CHECK(farthest > 8.0f && farthest < 8.9f);
    CHECK_MSG(nearestAfter < 3.0f, "came back to " + std::to_string(nearestAfter));
    CHECK_EQ(countOf(registry, unit), 1u);
    CHECK_EQ(arena.total.noRoute, 0u);
    // A new order ends the patrol and forgets where it started.
    arena.tick(registry, {moveTo(0, 2, one, 4.5f, 2.5f)});
    CHECK(countOf(registry, unit) == 1u && !orderOf(registry, unit).patrolStarted && !orderOf(registry, unit).returning);
}

// A patrol that nothing leads to ends, with flow fields as without them; one whose leg is only held up (a straight walk into a wall with a way
// round it) turns round as before.
void testAPatrolToNowhereEnds() {
    for (const bool flows : {false, true}) {
        for (const bool later : {false, true}) {
            Arena arena(40, 40, true, flows);
            const auto ring = [&arena] {
                for (uint32_t i = 27; i <= 33; ++i) {
                    arena.wall(i, 27);
                    arena.wall(i, 33);
                    arena.wall(27, i);
                    arena.wall(33, i);
                }
            };
            if (!later) ring();
            entt::registry registry;
            const entt::entity unit = makeUnit(registry, "Unit", {5.5f, 0, 5.5f});
            arena.tick(registry, {moveTo(0, 1, {idOf(registry, unit)}, 30.5f, 30.5f, 0, CommandType::Patrol)});
            if (later) {
                arena.run(registry, 60 * 30);   // round trips
                ring();
            }
            arena.run(registry, 60 * 40);
            const std::string name = std::string(flows ? "flow field" : "path") + (later ? ", walled in later" : ", walled in");
            CHECK_MSG(countOf(registry, unit) == 0u, name);
            CHECK_MSG(arena.total.gaveUp < 10u, name + ": " + std::to_string(arena.total.gaveUp) + " legs given up");
            CHECK_MSG(arena.total.noRoute == 1u, name + ": " + std::to_string(arena.total.noRoute));
        }
    }
    // Held up, not shut out: the straight walk gives up against the wall, the way round exists, so the patrol goes on.
    Arena arena(32, 32, true, false);
    arena.world.route = OrderWorld::Route::Direct;
    for (uint32_t y = 0; y < 20; ++y) arena.wall(10, y);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {4.5f, 0, 4.5f});
    arena.tick(registry, {moveTo(0, 1, {idOf(registry, unit)}, 16.5f, 4.5f, 0, CommandType::Patrol)});
    arena.run(registry, 60 * 30);
    CHECK_EQ(countOf(registry, unit), 1u);
    CHECK_EQ(arena.total.noRoute, 0u);
    CHECK_MSG(arena.total.gaveUp >= 2u, std::to_string(arena.total.gaveUp));
}

void testAttackMoveIsWalkedAsAMove() {
    Arena arena(32, 32, false);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {1.5f, 0, 1.5f});
    arena.tick(registry, {moveTo(0, 1, {idOf(registry, unit)}, 6.5f, 1.5f, 0, CommandType::AttackMove)});
    CHECK(countOf(registry, unit) == 1u && orderOf(registry, unit).orders[0].kind == OrderKind::AttackMove);
    arena.run(registry, 300);
    CHECK_EQ(countOf(registry, unit), 0u);
    CHECK(planarDistance(positionOf(registry, unit), {6.5f, 0, 1.5f}) < 0.5f);
}

void testOrdersAreRoutedTheWayTheWorldSays() {
    struct Case {
        OrderWorld::Route route;
        bool grid;
        bool flows;
        NavAgentComponent::Goal goal;
    };
    for (const Case& c : {Case{OrderWorld::Route::Auto, true, false, NavAgentComponent::Goal::Path}, Case{OrderWorld::Route::Auto, true, true, NavAgentComponent::Goal::Flow},
                          Case{OrderWorld::Route::Auto, false, false, NavAgentComponent::Goal::Direct}, Case{OrderWorld::Route::Direct, true, true, NavAgentComponent::Goal::Direct},
                          Case{OrderWorld::Route::Path, true, true, NavAgentComponent::Goal::Path}, Case{OrderWorld::Route::Flow, true, true, NavAgentComponent::Goal::Flow}}) {
        Arena arena(16, 16, c.grid, c.flows);
        arena.world.route = c.route;
        for (uint32_t x = 3; x < 13; ++x) arena.wall(x, 8);
        entt::registry registry;
        const entt::entity unit = makeUnit(registry, "Unit", {8.5f, 0, 2.5f});
        arena.tick(registry, {moveTo(0, 1, {idOf(registry, unit)}, 8.5f, 13.5f)});
        CHECK_MSG(registry.get<NavAgentComponent>(unit).state.goal == c.goal, "case " + std::to_string(static_cast<int>(c.route)) + std::to_string(c.grid) + std::to_string(c.flows));
        if (c.goal == NavAgentComponent::Goal::Direct) continue;
        arena.run(registry, 900);
        CHECK_EQ(countOf(registry, unit), 0u);
        CHECK(planarDistance(positionOf(registry, unit), {8.5f, 0, 13.5f}) < 0.5f);
        CHECK_EQ(arena.total.gaveUp, 0u);
    }
    // A point inside a wall goes to the nearest open cell; a point nothing reaches is dropped. The control is the open point beside it.
    Arena arena(16, 16);
    for (uint32_t y = 6; y < 11; ++y) {
        for (uint32_t x = 6; x < 11; ++x) arena.wall(x, y);
    }
    for (uint32_t i = 0; i < 16; ++i) arena.wall(i, 13);    // nothing beyond row 13
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {2.5f, 0, 2.5f});
    const std::vector<EntityIds::Id> one = {idOf(registry, unit)};
    arena.tick(registry, {moveTo(0, 1, one, 8.5f, 8.5f)});
    CHECK_EQ(arena.total.noRoute, 0u);
    CHECK_EQ(countOf(registry, unit), 1u);
    const glm::vec3 target = registry.get<NavAgentComponent>(unit).state.target;
    CHECK_MSG(arena.grid.CostMap().Blocked(static_cast<uint32_t>(target.x), static_cast<uint32_t>(target.z)) == false, "the target is open ground");
    arena.run(registry, 900);
    CHECK_EQ(countOf(registry, unit), 0u);
    CHECK_EQ(arena.total.gaveUp, 0u);
    arena.total = {};
    arena.tick(registry, {moveTo(0, 2, one, 2.5f, 14.5f)});
    CHECK_EQ(arena.total.noRoute, 1u);
    CHECK_EQ(countOf(registry, unit), 0u);
    // A unit standing in a wall (a building placed on it) still gets a route out.
    arena.total = {};
    registry.get<TransformComponent>(unit).position = {8.5f, 0, 8.5f};
    registry.get<NavAgentComponent>(unit).state = {};
    arena.tick(registry, {moveTo(0, 3, one, 2.5f, 2.5f)});
    CHECK_EQ(arena.total.noRoute, 0u);
    arena.run(registry, 900);
    CHECK_EQ(countOf(registry, unit), 0u);
    CHECK(planarDistance(positionOf(registry, unit), {2.5f, 0, 2.5f}) < 0.5f);
}

void testTheQueueDoesNotFightTheGame() {
    Arena arena(32, 32, false);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {1.5f, 0, 1.5f});
    const std::vector<EntityIds::Id> one = {idOf(registry, unit)};
    arena.tick(registry, {moveTo(0, 1, one, 20.5f, 1.5f)});
    arena.run(registry, 10);
    CHECK(NavAgentSystem::MoveTo(registry, unit, {1.5f, 0, 8.5f}));
    arena.run(registry, 400);
    CHECK(planarDistance(positionOf(registry, unit), {1.5f, 0, 8.5f}) < 0.5f);
    CHECK_EQ(countOf(registry, unit), 1u);    // the order was not ended by another's arrival
    CHECK_EQ(arena.total.completed, 0u);
    CHECK(OrderSystem::Resume(registry, unit));
    arena.run(registry, 900);
    CHECK_EQ(countOf(registry, unit), 0u);
    CHECK(planarDistance(positionOf(registry, unit), {20.5f, 0, 1.5f}) < 0.5f);
    CHECK_EQ(arena.total.completed, 1u);
    // A stop by the game is the same: the queue waits.
    arena.tick(registry, {moveTo(0, 2, one, 2.5f, 1.5f)});
    CHECK(NavAgentSystem::Stop(registry, unit));
    arena.run(registry, 100);
    CHECK_EQ(countOf(registry, unit), 1u);
    // Clear drops the queue and stops.
    arena.tick(registry, {moveTo(0, 3, one, 20.5f, 1.5f)});
    CHECK(OrderSystem::Clear(registry, unit));
    CHECK_EQ(countOf(registry, unit), 0u);
    CHECK(registry.get<NavAgentComponent>(unit).state.goal == NavAgentComponent::Goal::None);
    const entt::entity rock = registry.create();
    CHECK(!OrderSystem::Clear(registry, rock) && !OrderSystem::Resume(registry, rock));
}

void testAnOrderTheAgentGivesUpOnIsDropped() {
    Arena arena(16, 16, true, false);
    arena.world.route = OrderWorld::Route::Direct;    // straight at a wall
    for (uint32_t y = 0; y < 16; ++y) arena.wall(8, y);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {2.5f, 0, 2.5f});
    registry.get<NavAgentComponent>(unit).stuckSeconds = 0.5f;
    const std::vector<EntityIds::Id> one = {idOf(registry, unit)};
    arena.tick(registry, {moveTo(0, 1, one, 13.5f, 2.5f), moveTo(0, 2, one, 2.5f, 9.5f, kCommandQueue)});
    arena.run(registry, 900);
    CHECK_EQ(arena.total.gaveUp, 1u);
    CHECK_EQ(arena.total.completed, 2u);
    CHECK_EQ(countOf(registry, unit), 0u);
    CHECK(planarDistance(positionOf(registry, unit), {2.5f, 0, 9.5f}) < 0.5f);
}

void testAGamesOwnCommandTypes() {
    OrderHandlers handlers;
    std::vector<std::pair<EntityIds::Id, uint32_t>> seen;
    EntityIds::Id refuse = 0;
    CHECK(!handlers.Register(static_cast<uint8_t>(CommandType::Move), [](entt::registry&, entt::entity, const Command&) { return true; }));
    CHECK(!handlers.Register(63, [](entt::registry&, entt::entity, const Command&) { return true; }));
    CHECK(!handlers.Register(kGameCommandFirst, {}));
    CHECK(handlers.Register(kGameCommandFirst, [&](entt::registry& registry, entt::entity unit, const Command& command) {
        const EntityIds::Id id = EntityIds::Of(registry, unit);
        seen.push_back({id, command.sequence});
        return id != refuse;
    }));
    CHECK(handlers.Find(kGameCommandFirst) != nullptr && handlers.Find(kGameCommandFirst + 1) == nullptr);
    Arena arena(8, 8, false);
    entt::registry registry;
    const entt::entity a = makeUnit(registry, "A", {1, 0, 1});
    const entt::entity b = makeUnit(registry, "B", {2, 0, 1});
    const entt::entity building = registry.create();    // a unit a game's command reaches need not be able to walk
    registry.emplace<TransformComponent>(building);
    EntityIds::Assign(registry, building);
    const entt::entity off = makeUnit(registry, "Off", {3, 0, 1});
    registry.emplace<InactiveComponent>(off);
    const entt::entity theirs = makeUnit(registry, "Theirs", {4, 0, 1}, 2);
    refuse = idOf(registry, b);
    Command c = command(static_cast<CommandType>(kGameCommandFirst), 0, 7, {idOf(registry, theirs), idOf(registry, off), idOf(registry, building), idOf(registry, b), idOf(registry, a)});
    c.target = idOf(registry, theirs);    // a game's type may name a target
    const OrderReport r = arena.tick(registry, {c}, &handlers);
    CHECK((seen == std::vector<std::pair<EntityIds::Id, uint32_t>>{{idOf(registry, a), 7}, {idOf(registry, b), 7}, {idOf(registry, building), 7}}));
    CHECK_EQ(r.applied, 1u);
    CHECK_EQ(r.illegal, 1u);
    CHECK_EQ(r.unownedUnits, 1u);
    CHECK_EQ(r.notOrderable, 1u);
}

void testTheOrderOfSubmissionAndCreationDoesNotMatter() {
    const auto play = [](bool reversed, bool moved) {
        Arena arena(24, 24, true, true);
        for (uint32_t x = 4; x < 20; ++x) arena.wall(x, 12);
        entt::registry registry;
        EntityIds::Attach(registry);
        std::vector<int> order = {0, 1, 2, 3, 4, 5, 6, 7};
        if (reversed) std::reverse(order.begin(), order.end());
        for (const int i : order) {
            const entt::entity unit = registry.create();
            registry.emplace<TransformComponent>(unit).position = {2.5f + static_cast<float>(i), 0.0f, 2.5f + static_cast<float>(i % 3)};
            registry.emplace<NavAgentComponent>(unit);
            CHECK(EntityIds::AssignExact(registry, unit, static_cast<EntityIds::Id>(i + 1)));
        }
        std::vector<Command> commands = {moveTo(0, 1, {1, 2, 3}, 20.5f, 20.5f), moveTo(0, 2, {4, 5}, 2.5f, 20.5f, 0, CommandType::Patrol),
                                         moveTo(0, 3, {6, 7, 8}, moved ? 12.5f : 11.5f, 22.5f), moveTo(0, 4, {1}, 2.5f, 6.5f, kCommandQueue)};
        if (reversed) std::reverse(commands.begin(), commands.end());
        arena.tick(registry, commands);
        arena.run(registry, 400);
        return StateHash::Compute(registry);
    };
    const uint64_t forward = play(false, false);
    CHECK_EQ(play(true, false), forward);
    CHECK(play(false, true) != forward);    // (the control: one point moved is another run)
}

// ---- the command log -----------------------------------------------------------------------------------------------------------

CommandRecording aRecording() {
    CommandRecording r;
    r.fixedStep = 1.0f / 60.0f;
    r.ticks = 130;
    r.commands = {{5, {command(CommandType::Move, 0, 1, {1, 2, 5}, {640, 0, -64}), command(CommandType::Stop, 1, 1, {9})}},
                  {120, {command(CommandType::Patrol, 0, 2, {EntityIds::kMax}, {kCommandPointLimit, -kCommandPointLimit, 0}, kCommandQueue)}}};
    r.commands[1].commands[0].target = 3;
    r.commands[1].commands[0].type = 200;
    r.checkpoints = {{0, 0x0123456789abcdefull}, {60, 0}, {130, 0xffffffffffffffffull}};
    return r;
}

void testTheLogIsTextThatReadsBack() {
    const CommandRecording r = aRecording();
    const std::string text = r.Write();
    CHECK_MSG(text.rfind("SUPERSONICCOMMANDS 1\n", 0) == 0, text);
    CHECK(text.find("command 5 2 0 0 1 0 640 0 -64 3 1 2 5\n") != std::string::npos);
    CHECK(text.find("checkpoint 0 0123456789abcdef\n") != std::string::npos);
    CHECK(text.size() >= 8 && text.compare(text.size() - 8, 8, "end 130\n") == 0);
    CommandRecording back;
    std::string error = "unset";
    CHECK_MSG(CommandRecording::Parse(text, back, error), error);
    CHECK(back == r);
    CHECK(back.Write() == text);
    // Through a file, and a Windows line end.
    const fs::path root = scratch("log");
    CHECK_MSG(r.Save((root / "match.commands").string(), error), error);
    back = {};
    CHECK_MSG(CommandRecording::Load((root / "match.commands").string(), back, error), error);
    CHECK(back == r);
    CHECK(!CommandRecording::Load((root / "nothing").string(), back, error));
    CHECK(!error.empty());
    std::string crlf;
    for (const char c : text) crlf += c == '\n' ? std::string("\r\n") : std::string(1, c);
    CHECK_MSG(CommandRecording::Parse(crlf, back, error), error);
    CHECK(back == r);
    fs::remove_all(root);
}

void testALogThatIsNotWrittenByUsIsRefused() {
    const std::string head = "SUPERSONICCOMMANDS 1\nstep 3c888889\n";
    CommandRecording out;
    std::string error;
    CHECK_MSG(CommandRecording::Parse(head + "end 0\n", out, error), error);
    const auto refused = [&](const std::string& text, int line) {
        out.ticks = 7;
        const bool ok = CommandRecording::Parse(text, out, error);
        CHECK_MSG(!ok, "accepted:\n" + text);
        CHECK_MSG(out == CommandRecording{}, "left half a log behind");
        CHECK_MSG(error.find("line " + std::to_string(line)) != std::string::npos, "\"" + error + "\" for\n" + text);
    };
    refused("", 1);
    refused("SUPERSONICCOMMANDS 2\nstep 3c888889\nend 0\n", 1);
    refused("SUPERSONICREPLAY 3\nend 0\n", 1);
    refused("SUPERSONICCOMMANDS 1\nend 0\n", 2);
    refused("SUPERSONICCOMMANDS 1\nstep xyz\nend 0\n", 2);
    refused(head, 3);                                             // truncated: no end
    refused(head + "command 1 2 0 0 1 0 0 0 0 1 7\n", 4);        // truncated after a command
    refused(head + "end 0\ncheckpoint 1 0000000000000000\n", 4);    // after the end
    refused(head + "end\n", 3);
    refused(head + "bogus\nend 0\n", 3);
    refused(head + "command 1 2 0 0 1 0 0 0 0 2 7\nend 5\n", 3);        // fewer ids than it says
    refused(head + "command 1 2 0 0 1 0 0 0 0 1 7 8\nend 5\n", 3);      // more
    refused(head + "command 1 2 0 0 1 0 0 0 0 2 8 7\nend 5\n", 3);      // ids out of order
    refused(head + "command 1 2 0 0 1 0 0 0 0 1 0\nend 5\n", 3);        // no unit 0
    refused(head + "command 1 256 0 0 1 0 0 0 0 1 7\nend 5\n", 3);      // a type past a byte
    refused(head + "command 1 2 -1 0 1 0 0 0 0 1 7\nend 5\n", 3);
    refused(head + "command 1 2 0 0 1 0 1073741825 0 0 1 7\nend 5\n", 3);    // past the point limit
    refused(head + "command 1 2 0 0 4294967296 0 0 0 0 1 7\nend 5\n", 3);    // a sequence past 32 bits
    refused(head + "command 2 2 0 0 1 0 0 0 0 1 7\ncommand 1 2 0 0 2 0 0 0 0 1 7\nend 5\n", 4);    // ticks go back
    refused(head + "command 5 2 0 0 1 0 0 0 0 1 7\nend 5\n", 4);                                    // a command at or past the end
    refused(head + "checkpoint 3 0000000000000000\ncheckpoint 3 0000000000000000\nend 5\n", 4);     // twice
    refused(head + "checkpoint 6 0000000000000000\nend 5\n", 4);                                    // past the end
    refused(head + "checkpoint 1 000000000000000\nend 5\n", 3);                                     // fifteen digits
    refused(head + "checkpoint 1 000000000000000g\nend 5\n", 3);
}

// Orders for a world with a few units: the same every time it is asked for a tick.
std::vector<Command> scripted(uint64_t tick, float shift = 0.0f) {
    if (tick == 2) return {moveTo(0, 1, {1, 2, 3}, 12.5f + shift, 3.5f), moveTo(1, 1, {4}, 3.5f, 12.5f)};
    if (tick == 40) return {moveTo(0, 2, {2}, 3.5f, 3.5f, kCommandQueue), command(CommandType::Stop, 1, 2, {4})};
    if (tick == 90) return {moveTo(0, 3, {1}, 9.5f, 9.5f, 0, CommandType::Patrol)};
    return {};
}

// A run of `ticks` ticks of a fresh world, fed by `session`, whose commands are `scripted` when recording (the session replaces them when replaying).
uint64_t playSession(CommandSession& session, int ticks, float shift = 0.0f) {
    Arena arena(16, 16, false);
    entt::registry registry;
    for (int i = 0; i < 4; ++i) makeUnit(registry, "Unit " + std::to_string(i), {1.5f + static_cast<float>(i), 0.0f, 1.5f}, i == 3 ? 1 : 0);
    for (int tick = 0; tick < ticks; ++tick) {
        std::vector<Command> commands = scripted(static_cast<uint64_t>(tick), shift);
        if (!session.Step(registry, static_cast<uint64_t>(tick), commands)) break;
        arena.tick(registry, commands);
    }
    session.Finish(registry);
    return StateHash::Compute(registry);
}

void testARecordedMatchReplays() {
    CommandSession record;
    record.StartRecording(kTick, 50);
    CHECK(record.Recording() && !record.Replaying());
    const uint64_t played = playSession(record, 200);
    const CommandRecording log = record.Log();
    CHECK_EQ(log.ticks, uint64_t{200});
    CHECK_EQ(log.commands.size(), 3u);
    CHECK(log.commands.size() == 3 && log.commands[0].tick == 2 && log.commands[2].tick == 90);
    std::vector<uint64_t> at;
    for (const CommandCheckpoint& c : log.checkpoints) at.push_back(c.tick);
    CHECK((at == std::vector<uint64_t>{0, 50, 100, 150, 200}));
    CHECK(log.checkpoints.size() == 5 && log.checkpoints.back().hash == played);
    CHECK_EQ(std::bit_cast<uint32_t>(log.fixedStep), std::bit_cast<uint32_t>(kTick));

    // Through text and back onto a fresh world: the same commands, the same hashes.
    CommandRecording parsed;
    std::string error;
    CHECK_MSG(CommandRecording::Parse(log.Write(), parsed, error), error);
    CommandSession replay;
    replay.StartReplay(parsed);
    CHECK(replay.Replaying() && !replay.Reproduced());
    // (the replayed run is given commands that are not the logged ones: the log wins)
    CHECK_EQ(playSession(replay, 200, 3.0f), played);
    CHECK_MSG(!replay.Diverged(), replay.Why());
    CHECK(replay.Reproduced());

    if (parsed.checkpoints.size() != 5 || parsed.commands.size() != 3) return;
    // The controls. A checkpoint that is wrong is caught at its tick.
    CommandRecording bad = parsed;
    bad.checkpoints[2].hash ^= 1u;
    CommandSession corrupted;
    corrupted.StartReplay(bad);
    playSession(corrupted, 200);
    CHECK(corrupted.Diverged() && !corrupted.Reproduced());
    CHECK_EQ(corrupted.DivergedAt(), uint64_t{100});
    // And the final one.
    bad = parsed;
    bad.checkpoints.back().hash ^= 1u;
    CommandSession last;
    last.StartReplay(bad);
    playSession(last, 200);
    CHECK(last.Diverged());
    CHECK_EQ(last.DivergedAt(), uint64_t{200});
    // An altered command parts the runs at the first checkpoint after it.
    bad = parsed;
    bad.commands[0].commands[0].point.x += 640;
    CommandSession altered;
    altered.StartReplay(bad);
    playSession(altered, 200);
    CHECK(altered.Diverged());
    CHECK_EQ(altered.DivergedAt(), uint64_t{50});
    // A run that stops short has not reproduced anything, and one that goes on is stopped at the end.
    CommandSession brief;
    brief.StartReplay(parsed);
    playSession(brief, 120);
    CHECK(!brief.Diverged() && !brief.Reproduced());
    CommandSession longer;
    longer.StartReplay(parsed);
    CHECK_EQ(playSession(longer, 300), played);
    CHECK(longer.Reproduced());
}

void testASessionKeepsItsRules() {
    entt::registry registry;
    std::vector<Command> commands = {moveTo(0, 1, {1}, 1.5f, 1.5f)};
    CommandSession off;
    CHECK(off.Step(registry, 0, commands));
    CHECK_EQ(commands.size(), 1u);
    off.Finish(registry);
    CHECK(!off.Recording() && !off.Replaying() && !off.Reproduced() && off.Log().commands.empty());
    // Ticks ascend; the first is checkpointed whatever it is.
    CommandSession record;
    record.StartRecording(kTick, 0);    // 0 is every tick
    CHECK(record.Step(registry, 3, commands));
    CHECK(!record.Step(registry, 3, commands));
    CHECK(!record.Step(registry, 2, commands));
    std::vector<Command> none;
    CHECK(record.Step(registry, 4, none));
    record.Finish(registry);
    CHECK_EQ(record.Log().ticks, uint64_t{5});
    CHECK_EQ(record.Log().commands.size(), 1u);
    CHECK_EQ(record.Log().checkpoints.size(), 3u);
    // What the log cannot hold is taken out of the run as well as the log.
    CommandSession strict;
    strict.StartRecording(kTick);
    Command far = moveTo(0, 1, {1}, 1.5f, 1.5f);
    far.point.x = kCommandPointLimit + 1;
    std::vector<Command> mixed = {far, moveTo(0, 2, {1}, 2.5f, 1.5f)};
    CHECK(strict.Step(registry, 0, mixed));
    CHECK(mixed.size() == 1 && mixed[0].sequence == 2);
    strict.Finish(registry);
    CommandRecording reread;
    std::string error;
    CHECK_MSG(CommandRecording::Parse(strict.Log().Write(), reread, error), error);
    // The run is handed the very list its replay will be handed: in the canonical order, repeats once.
    CommandSession ordered;
    ordered.StartRecording(kTick);
    Command resume = moveTo(1, 1, {1}, 2.5f, 1.5f);
    Command pause = moveTo(0, 1, {1}, 1.5f, 1.5f);
    std::vector<Command> live = {resume, pause, resume};
    CHECK(ordered.Step(registry, 0, live));
    ordered.Finish(registry);
    CommandSession played;
    played.StartReplay(ordered.Log());
    std::vector<Command> again;
    CHECK(played.Step(registry, 0, again));
    CHECK(live == again);
    CHECK_EQ(live.size(), 2u);
    CHECK(live.size() == 2 && live[0].player == 0 && live[1].player == 1);
    // A replay that skips a logged tick, or runs at another step, has parted from the log.
    CommandSession skipped;
    skipped.StartReplay(record.Log());
    CHECK(skipped.Step(registry, 4, commands));
    CHECK(commands.empty());
    CHECK(skipped.Diverged());
    CHECK_EQ(skipped.DivergedAt(), uint64_t{3});
    CommandSession replay;
    replay.StartReplay(record.Log());
    registry.ctx().emplace<SimulationClock>().fixedDelta = 1.0f / 30.0f;
    CHECK(replay.Step(registry, 3, commands));
    CHECK(replay.Diverged());
    CHECK(replay.Why().find("step") != std::string::npos);
    // Past the recording's end: nothing, and said so.
    CommandSession past;
    past.StartReplay(record.Log());
    registry.ctx().erase<SimulationClock>();
    commands = {moveTo(0, 2, {1}, 1.5f, 1.5f)};
    CHECK(!past.Step(registry, 5, commands));
    CHECK(commands.empty());
}

// ---- a match, under the real driver --------------------------------------------------------------------------------------------

// What a player's bot wants at a tick: a pure function, so that every run of the match issues the same orders.
using Ids = std::array<std::vector<EntityIds::Id>, 2>;

std::vector<Command> botCommands(PlayerId player, uint64_t tick, const std::vector<EntityIds::Id>& units, float shift = 0.0f) {
    const float far = player == 0 ? 20.5f : 3.5f;
    const uint32_t sequence = static_cast<uint32_t>(tick);
    const float side = static_cast<float>(player);
    if (tick == 5) return {moveTo(player, sequence, units, 12.5f + shift, far)};
    if (tick == 30) return {moveTo(player, sequence, {units[0], units[1]}, 3.5f + side, 12.5f, kCommandQueue)};
    if (tick == 60) return {moveTo(player, sequence, {units[2]}, 18.5f, 6.5f + side, 0, CommandType::Patrol)};
    if (tick == 90) return {command(CommandType::Stop, player, sequence, {units[3]})};
    if (tick == 120) return {moveTo(player, sequence, units, 6.5f, far)};
    return {};
}

std::vector<Command> bothBots(uint64_t tick, const Ids& ids, float shift = 0.0f) {
    std::vector<Command> all = botCommands(0, tick, ids[0], shift);
    for (Command& c : botCommands(1, tick, ids[1])) all.push_back(std::move(c));
    return all;
}

// Four units a player, facing one another across a wall with gaps.
fs::path writeMatchScene(const fs::path& root, Ids& ids) {
    entt::registry registry;
    for (int i = 0; i < 8; ++i) {
        const PlayerId owner = i < 4 ? 0 : 1;
        const entt::entity e = makeUnit(registry, "Unit " + std::to_string(i), {2.5f + static_cast<float>(i % 4), 0.0f, owner == 0 ? 2.5f : 20.5f}, owner);
        ids[owner].push_back(EntityIds::Of(registry, e));
    }
    const fs::path scene = root / "match.scene";
    CHECK(SceneSerializer::Serialize(registry, scene.string()).ok);
    return scene;
}

struct Match {
    std::vector<std::pair<uint64_t, uint64_t>> trail;   // the hash after each tick
    OrderReport total;
};

// A game's half: the ground and the flow fields are its own, the commands of a tick come from `source`, a command session records or replaces them, and the agents move.
class MatchLayer final : public EngineLayer {
public:
    using Source = std::function<std::vector<Command>(uint64_t tick)>;
    MatchLayer(Source source, std::shared_ptr<Match> out, CommandSession* session = nullptr)
        : m_source(std::move(source)), m_out(std::move(out)), m_session(session), m_arena(24, 24, true, true) {
        for (uint32_t x = 0; x < 24; ++x)
            if (x != 4 && x != 17) m_arena.wall(x, 9);
    }
    const char* Name() const override { return "match"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const uint64_t tick = Commands::CurrentTick(registry);
        std::vector<Command> commands = m_source ? m_source(tick) : std::vector<Command>{};
        if (m_session != nullptr) m_session->Step(registry, tick, commands);
        m_arena.tick(registry, commands);
        m_out->total = m_arena.total;
        m_out->trail.emplace_back(tick, StateHash::Compute(registry));
    }
    void OnDetach(entt::registry& registry) override {
        if (m_session != nullptr) m_session->Finish(registry);
    }

private:
    Source m_source;
    std::shared_ptr<Match> m_out;
    CommandSession* m_session;
    Arena m_arena;
};

std::unique_ptr<SimulationHost> makeHost(const fs::path& scene) {
    static const GameManifest manifest;
    return std::make_unique<SimulationHost>(headlessOptions(scene, kTick), &manifest);
}

// The lone match every other one is held against: one host, both players' commands, each at the tick it was made for.
Match loneMatch(const fs::path& scene, const Ids& ids, size_t ticks, float shift = 0.0f) {
    restProcess();
    auto out = std::make_shared<Match>();
    {
        auto host = makeHost(scene);
        host->PushLayer(std::make_unique<MatchLayer>([&ids, shift](uint64_t tick) { return bothBots(tick, ids, shift); }, out));
        while (out->trail.size() < ticks) host->RunFrame(host->Step());
    }
    restProcess();
    return *out;
}

// ---- lockstep

struct Side {
    CommandBuffer buffer;   // what the session composed, waiting for its tick. (First: the host's layer reads it.)
    std::shared_ptr<Match> out{std::make_shared<Match>()};
    uint32_t badPayloads{0};
    std::unique_ptr<SimulationHost> host;
    QueuedInputProvider* queue{nullptr};
    Net::LoopbackTransport* end{nullptr};
    std::unique_ptr<Net::LinkSimulator> link;
    std::unique_ptr<Net::LockstepSession> session;   // last: it goes first
};

struct LockstepMatch {
    std::array<Match, 2> sides;
    uint32_t badPayloads{0};
    uint64_t dropped{0};     // datagrams the link lost
    bool finished{false};
};

// The stream of the local player's commands up to where the session wants it, pushed after every pump (core/net/LockstepSession.hpp: a game that pushes only from inside a tick deadlocks).
void topUp(Side& side, uint8_t slot, const std::vector<EntityIds::Id>& units) {
    while (side.session->NeedsLocal(side.host->Tick())) {
        const std::vector<Command> mine = botCommands(slot, side.session->NextLocalTick(), units);
        std::vector<uint8_t> payload;
        if (!mine.empty()) CHECK(Commands::Encode(mine, payload, Net::kMaxPayloadBytes));
        if (!side.session->PushLocal(payload)) break;
    }
}

LockstepMatch lockstepMatch(const fs::path& scene, const Ids& ids, size_t ticks, uint64_t damagedTick = ~uint64_t{0}) {
    restProcess();
    LockstepMatch result;
    Net::VirtualTime time;
    Net::LoopbackNetwork network(time);
    Net::LinkProfile profile;
    CHECK(Net::LinkProfile::Named("wifi", profile));
    std::array<Side, 2> sides;
    for (unsigned i = 0; i < 2; ++i) {
        Side& side = sides[i];
        side.host = makeHost(scene);
        auto queue = std::make_unique<QueuedInputProvider>();
        side.queue = queue.get();
        CHECK(side.host->Session().SetInputProvider(std::move(queue)));
        side.end = &network.Open();
        side.link = std::make_unique<Net::LinkSimulator>(*side.end, time, profile, 0xB0B0u + i);
    }
    for (unsigned i = 0; i < 2; ++i) {
        Side& side = sides[i];
        Net::LockstepConfig config;
        config.localSlot = static_cast<uint8_t>(i);
        config.inputDelayTicks = 3;
        config.peers = {sides[0].end->LocalAddress(), sides[1].end->LocalAddress()};
        const bool damaged = i == 1;
        // THE COMPOSE FUNCTION of a command game: each player's payload is their commands for the tick, refused whole if it names another player. No device is involved.
        side.session = std::make_unique<Net::LockstepSession>(*side.link, time, *side.queue, config,
            [&side, damaged, damagedTick](uint64_t tick, const std::vector<std::vector<uint8_t>>& payloads) {
                for (size_t slot = 0; slot < payloads.size(); ++slot) {
                    if (payloads[slot].empty()) continue;
                    std::vector<Command> commands;
                    if (!Commands::DecodeFrom(static_cast<PlayerId>(slot), payloads[slot].data(), payloads[slot].size(), commands)) {
                        ++side.badPayloads;
                        continue;
                    }
                    if (damaged && slot == 0 && tick == damagedTick && !commands.empty()) commands[0].point.x += 640;
                    for (Command& c : commands) side.buffer.Submit(tick, std::move(c));
                }
                return Input::TickInput{};
            });
        CHECK_MSG(side.session->Valid(), side.session->Problem());
        side.host->PushLayer(std::make_unique<MatchLayer>([&side](uint64_t tick) { return side.buffer.Take(tick); }, side.out));
    }
    const auto pump = [&](unsigned i) {
        sides[i].session->Pump(sides[i].host->Tick());
        topUp(sides[i], static_cast<uint8_t>(i), ids[i]);
        sides[i].session->Flush();
    };
    for (uint64_t ms = 0; ms < 120000 && !result.finished; ++ms) {
        time.Advance(1000);
        for (Side& side : sides) side.link->Pump();
        if (ms % 17 != 0) continue;
        for (unsigned i = 0; i < 2; ++i) {
            pump(i);
            sides[i].host->RunFrame(sides[i].host->Step());
            pump(i);
        }
        result.finished = sides[0].out->trail.size() >= ticks && sides[1].out->trail.size() >= ticks;
    }
    for (unsigned i = 0; i < 2; ++i) {
        result.sides[i] = *sides[i].out;
        result.badPayloads += sides[i].badPayloads;
        const Net::LinkCounters& link = sides[i].link->Link();
        result.dropped += link.droppedLoss + link.droppedBurst + link.droppedMtu + link.droppedBandwidth;
    }
    for (Side& side : sides) side.session.reset();
    restProcess();
    return result;
}

// The tick of the first difference in the first `ticks` entries; ~0 when there is none.
uint64_t firstDifference(const Match& a, const Match& b, size_t ticks) {
    for (size_t i = 0; i < ticks; ++i) {
        if (i >= a.trail.size() || i >= b.trail.size() || a.trail[i] != b.trail[i]) return i;
    }
    return ~uint64_t{0};
}

void testTheMatchInLockstep() {
    const fs::path root = scratch("lockstep");
    Ids ids;
    const fs::path scene = writeMatchScene(root, ids);
    constexpr size_t kTicks = 240;
    const Match lone = loneMatch(scene, ids, kTicks);
    CHECK_EQ(lone.total.applied, 10u);    // five commands a player, all heard
    CHECK_EQ(lone.total.deadUnits + lone.total.unownedUnits + lone.total.notOrderable + lone.total.illegal + lone.total.noRoute, 0u);

    const LockstepMatch match = lockstepMatch(scene, ids, kTicks);
    CHECK_MSG(match.finished, "both peers ran " + std::to_string(kTicks) + " ticks");
    CHECK_EQ(match.badPayloads, 0u);
    CHECK_MSG(match.dropped > 0, "the link lost something, or it proves nothing");
    CHECK_EQ(firstDifference(match.sides[0], match.sides[1], kTicks), ~uint64_t{0});
    CHECK_EQ(firstDifference(match.sides[0], lone, kTicks), ~uint64_t{0});
    CHECK_EQ(match.sides[0].total.applied, 10u);
    CHECK_EQ(match.sides[1].total.applied, 10u);

    // The control: one peer composes one command differently and the hashes part at that tick.
    const LockstepMatch parted = lockstepMatch(scene, ids, kTicks, 30);
    CHECK(parted.finished);
    CHECK_EQ(firstDifference(parted.sides[0], parted.sides[1], kTicks), uint64_t{30});
    fs::remove_all(root);
}

// ---- a recording, through the driver

void testAMatchRecordsAndReplays() {
    const fs::path root = scratch("record");
    Ids ids;
    const fs::path scene = writeMatchScene(root, ids);
    const auto run = [&](const LaunchOptions& options, MatchLayer::Source source, const std::shared_ptr<Match>& out, CommandSession* session, std::string& said) {
        restProcess();
        std::ostringstream outText;
        std::ostringstream errText;
        const int code = RunHeadless(options, nullptr,
                                     [&](SimulationHost& host) { host.PushLayer(std::make_unique<MatchLayer>(source, out, session)); },
                                     {&outText, &errText});
        said = outText.str() + errText.str();
        restProcess();
        return code;
    };
    const auto bots = [&ids](float shift) { return [&ids, shift](uint64_t tick) { return bothBots(tick, ids, shift); }; };

    LaunchOptions record = headlessOptions(scene, kTick);
    record.maxFrames = 300;
    record.recordPath = (root / "run.replay").string();
    CommandSession recorder;
    recorder.StartRecording(kTick);
    auto played = std::make_shared<Match>();
    std::string said;
    CHECK_MSG(run(record, bots(0.0f), played, &recorder, said) == 0, said);
    CHECK_EQ(played->trail.size(), 300u);
    CHECK_EQ(recorder.Log().ticks, uint64_t{300});
    CHECK_EQ(recorder.Log().commands.size(), 5u);
    CHECK_EQ(recorder.Log().checkpoints.size(), 6u);    // 0, 60, 120, 180, 240 and the end

    // THE RAW REPLAY of the run reproduces it: the driver, the order system and the agents are deterministic together.
    LaunchOptions replay = headlessOptions(scene, kTick);
    replay.maxFrames = 0;
    replay.replayPath = record.recordPath;
    auto again = std::make_shared<Match>();
    CHECK_MSG(run(replay, bots(0.0f), again, nullptr, said) == 0, said);
    CHECK_MSG(said.find("Replay reproduced 300 of 300") != std::string::npos, said);
    CHECK_EQ(firstDifference(*played, *again, 300), ~uint64_t{0});
    // (the control: another point is another run)
    CHECK_MSG(run(replay, bots(1.0f), std::make_shared<Match>(), nullptr, said) == 1, said);
    CHECK_MSG(said.find("Replay diverged at tick 60") != std::string::npos, said);

    // THE COMMAND LOG: the same match from the log alone, with no bot at all.
    std::string error;
    CHECK_MSG(recorder.Log().Save((root / "match.commands").string(), error), error);
    CommandRecording log;
    CHECK_MSG(CommandRecording::Load((root / "match.commands").string(), log, error), error);
    CHECK(log == recorder.Log());
    LaunchOptions plain = headlessOptions(scene, kTick);
    plain.maxFrames = 300;
    CommandSession player;
    player.StartReplay(log);
    auto fromLog = std::make_shared<Match>();
    CHECK_MSG(run(plain, {}, fromLog, &player, said) == 0, said);
    CHECK_MSG(player.Reproduced(), player.Why());
    CHECK_EQ(firstDifference(*played, *fromLog, 300), ~uint64_t{0});
    // (the control: one point of the log altered parts it at the next checkpoint)
    CommandRecording altered = log;
    if (!altered.commands.empty()) altered.commands[0].commands[0].point.x += 640;
    CommandSession wrong;
    wrong.StartReplay(altered);
    CHECK(run(plain, {}, std::make_shared<Match>(), &wrong, said) == 0);
    CHECK(wrong.Diverged() && !wrong.Reproduced());
    CHECK_EQ(wrong.DivergedAt(), uint64_t{60});

    // THE PIN: the same orders, the same ground, the same hash on every machine (GCC 13.3, x86-64, recorded with HS10).
    const std::string final = recorder.Log().checkpoints.empty() ? std::string() : hex16(recorder.Log().checkpoints.back().hash);
    CHECK_MSG(final == "899a501ae74debc0", "the final hash is " + final);
    fs::remove_all(root);
}

// ---- the components ------------------------------------------------------------------------------------------------------------

void testTheKindsHaveNames() {
    for (uint8_t k = 0; k < kOrderKindCount; ++k) {
        const OrderKind kind = static_cast<OrderKind>(k);
        OrderKind back = OrderKind::Stop;
        CHECK_MSG(OrderKindFromName(OrderKindName(kind), back) && back == kind, "kind " + std::to_string(k));
    }
    CHECK(std::string(OrderKindName(OrderKind::AttackMove)) == "attackMove");
    OrderKind out = OrderKind::Hold;
    CHECK(!OrderKindFromName("follow", out));
    CHECK(!OrderKindFromName("", out));
    CHECK(out == OrderKind::Hold);
}

void testTheSceneKeepsTheOrdersAndNotWhatWasHanded() {
    const fs::path root = scratch("codec");
    const fs::path file = root / "world.scene";
    {
        entt::registry registry;
        const entt::entity unit = makeUnit(registry, "Unit", {1.0f, 0.0f, 2.0f}, 3);
        registry.get<OwnerComponent>(unit).team = 9;
        registry.emplace<OrderQueueComponent>(unit, aFullQueue());
        makeUnit(registry, "Idle", {0.0f, 0.0f, 0.0f});
        CHECK(SceneSerializer::Serialize(registry, file.string()).ok);
    }
    const std::string text = readWhole(file);
    CHECK_MSG(text.find("\"Owner\"") != std::string::npos && text.find("\"OrderQueue\"") != std::string::npos, text);
    CHECK(text.find("\"attackMove\"") != std::string::npos);
    entt::registry back;
    CHECK(SceneSerializer::Deserialize(back, file.string()).ok);
    const entt::entity unit = EntityLookup::FindByName(back, "Unit");
    CHECK((unit != entt::null && back.all_of<OwnerComponent, OrderQueueComponent>(unit)));
    if (unit != entt::null && back.all_of<OwnerComponent, OrderQueueComponent>(unit)) {
        CHECK((back.get<OwnerComponent>(unit) == OwnerComponent{3, 9}));
        OrderQueueComponent want = aFullQueue();
        want.issued = false;    // what was handed to the agent is not scene data: a loaded scene hands it again
        want.issuedTarget = glm::vec3(0.0f);
        CHECK(back.get<OrderQueueComponent>(unit) == want);
    }
    const entt::entity idle = EntityLookup::FindByName(back, "Idle");
    CHECK((idle != entt::null && !back.any_of<OwnerComponent, OrderQueueComponent>(idle)));
    // A patrol that has not begun and a queue that is empty write what they are.
    {
        entt::registry registry;
        const entt::entity e = makeUnit(registry, "Unit", {0, 0, 0});
        registry.emplace<OrderQueueComponent>(e);
        CHECK(SceneSerializer::Serialize(registry, file.string()).ok);
        entt::registry again;
        CHECK(SceneSerializer::Deserialize(again, file.string()).ok);
        const entt::entity found = EntityLookup::FindByName(again, "Unit");
        CHECK(found != entt::null && again.all_of<OrderQueueComponent>(found));
        if (found != entt::null && again.all_of<OrderQueueComponent>(found)) CHECK(again.get<OrderQueueComponent>(found) == OrderQueueComponent{});
    }
    // No component, no key.
    {
        entt::registry registry;
        makeUnit(registry, "Unit", {0, 0, 0});
        CHECK(SceneSerializer::Serialize(registry, file.string()).ok);
        const std::string plain = readWhole(file);
        CHECK(plain.find("\"Owner\"") == std::string::npos && plain.find("\"OrderQueue\"") == std::string::npos);
    }
    fs::remove_all(root);
}

void testAHostileSceneIsHeld() {
    const fs::path root = scratch("hostile");
    const fs::path file = root / "world.scene";
    {
        entt::registry registry;
        const entt::entity e = makeUnit(registry, "Unit", {0, 0, 0});
        registry.emplace<OrderQueueComponent>(e);
        registry.emplace<OwnerComponent>(e);
        CHECK(SceneSerializer::Serialize(registry, file.string()).ok);
    }
    std::string text = readWhole(file);
    const auto replaced = [&text](const std::string& from, const std::string& to) {
        const size_t at = text.find(from);
        CHECK_MSG(at != std::string::npos, "the file has no " + from);
        if (at != std::string::npos) text.replace(at, from.size(), to);
    };
    replaced("\"Player\": 0", "\"Player\": 700");
    replaced("\"Team\": 0", "\"Team\": -4");
    std::string orders = "[\"warp\", 1, 2, 3], [\"move\", 5e18, -5e18, 4], 17, [\"move\", 1], ";
    for (int i = 0; i < 12; ++i) orders += "[\"move\", " + std::to_string(i) + ", 0, 0], ";
    orders += "[\"hold\", 9, 9, 9]";
    replaced("\"Orders\": []", "\"Orders\": [" + orders + "]");
    std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
    entt::registry back;
    CHECK(SceneSerializer::Deserialize(back, file.string()).ok);
    const entt::entity unit = EntityLookup::FindByName(back, "Unit");
    CHECK((unit != entt::null && back.all_of<OwnerComponent, OrderQueueComponent>(unit)));
    if (unit != entt::null && back.all_of<OwnerComponent, OrderQueueComponent>(unit)) {
        CHECK((back.get<OwnerComponent>(unit) == OwnerComponent{255, 0}));
        const OrderQueueComponent& q = back.get<OrderQueueComponent>(unit);
        CHECK(q.count == OrderQueueComponent::kCapacity);
        CHECK(q.orders[0].kind == OrderKind::Move);
        CHECK((q.orders[0].point == glm::ivec3(kCommandPointLimit, -kCommandPointLimit, 4)));
        for (uint32_t i = 1; i < OrderQueueComponent::kCapacity; ++i) CHECK((q.orders[i] == Order{OrderKind::Move, {static_cast<int32_t>(i - 1), 0, 0}}));
    }
    fs::remove_all(root);
}

void testEveryFieldMovesTheHash() {
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {0.0f, 0.0f, 0.0f});
    const uint64_t without = StateHash::Compute(registry);
    registry.emplace<OwnerComponent>(unit, OwnerComponent{1, 2});
    const uint64_t owned = StateHash::Compute(registry);
    CHECK(owned != without);
    registry.emplace<OrderQueueComponent>(unit, aFullQueue());
    const uint64_t base = StateHash::Compute(registry);
    CHECK(base != owned);
    const OrderQueueComponent kept = registry.get<OrderQueueComponent>(unit);
    const auto changes = [&](const char* what, auto&& edit) {
        auto& q = registry.get<OrderQueueComponent>(unit);
        edit(q);
        CHECK_MSG(StateHash::Compute(registry) != base, std::string("the hash does not see ") + what);
        q = kept;
        CHECK_MSG(StateHash::Compute(registry) == base, std::string("the hash does not come back after ") + what);
    };
    changes("a kind", [](auto& q) { q.orders[1].kind = OrderKind::AttackMove; });
    changes("a point x", [](auto& q) { q.orders[1].point.x += 1; });
    changes("a point y", [](auto& q) { q.orders[1].point.y += 1; });
    changes("a point z", [](auto& q) { q.orders[1].point.z += 1; });
    changes("the count", [](auto& q) { q.count = 4; });
    changes("the patrol's start x", [](auto& q) { q.patrolFrom.x += 1; });
    changes("the patrol's start z", [](auto& q) { q.patrolFrom.z += 1; });
    changes("patrol started", [](auto& q) { q.patrolStarted = false; });
    changes("returning", [](auto& q) { q.returning = false; });
    changes("issued", [](auto& q) { q.issued = false; });
    changes("the handed target", [](auto& q) { q.issuedTarget.y += 1.0f; });
    // An order past the count is not an order: the hash does not see it.
    registry.get<OrderQueueComponent>(unit).orders[6].point.x = 99;
    CHECK(StateHash::Compute(registry) == base);
    registry.get<OrderQueueComponent>(unit) = kept;
    registry.get<OwnerComponent>(unit).player = 4;
    CHECK(StateHash::Compute(registry) != base);
    registry.get<OwnerComponent>(unit).player = 1;
    registry.get<OwnerComponent>(unit).team = 4;
    CHECK(StateHash::Compute(registry) != base);
    registry.remove<OwnerComponent, OrderQueueComponent>(unit);
    CHECK(StateHash::Compute(registry) == without);
}

void testACheckpointBringsTheHandedTargetBack() {
    const fs::path root = scratch("checkpoint");
    const fs::path world = root / "world.scene";
    const fs::path start = root / "start.scene";
    {
        entt::registry registry;
        makeUnit(registry, "Unit", {1.0f, 0.0f, 2.0f});
        CHECK(SceneSerializer::Serialize(registry, world.string()).ok);
        entt::registry other;
        makeUnit(other, "Nobody", {0.0f, 0.0f, 0.0f});
        other.remove<NavAgentComponent>(EntityLookup::FindByName(other, "Nobody"));
        CHECK(SceneSerializer::Serialize(other, start.string()).ok);
    }
    sg::WriteOptions write;
    write.mode = sg::SnapshotMode::Runtime;
    write.slot.name = "checkpoint";
    write.slot.savedAt = 1798000000.0;
    sg::WriteOptions gameplayWrite = write;
    gameplayWrite.mode = sg::SnapshotMode::Gameplay;
    for (const bool runtime : {true, false}) {
        const fs::path folder = root / (runtime ? "runtime" : "gameplay");
        restProcess();
        {
            SimulationHost host(headlessOptions(world));
            host.RunFrames(2);
            auto& registry = host.Registry();
            const entt::entity unit = EntityLookup::FindByName(registry, "Unit");
            CHECK(unit != entt::null);
            if (unit != entt::null) {
                registry.emplace_or_replace<OrderQueueComponent>(unit, aFullQueue());
                registry.emplace_or_replace<OwnerComponent>(unit, OwnerComponent{3, 9});
            }
            const sg::WriteResult written = sg::Write(folder, "checkpoint", registry, runtime ? write : gameplayWrite);
            CHECK_MSG(written.ok, written.error);
        }
        restProcess();
        {
            SimulationHost host(headlessOptions(start));
            sg::RestoreOptions restore;
            restore.mode = runtime ? sg::SnapshotMode::Runtime : sg::SnapshotMode::Gameplay;
            restore.recover = false;
            const sg::RestoreResult restored = sg::Restore(host.Registry(), folder, "checkpoint", restore);
            CHECK_MSG(restored.queued, restored.error);
            host.RunFrames(1);
            const entt::entity unit = EntityLookup::FindByName(host.Registry(), "Unit");
            CHECK((unit != entt::null && host.Registry().all_of<OrderQueueComponent, OwnerComponent>(unit)));
            if (unit != entt::null && host.Registry().all_of<OrderQueueComponent, OwnerComponent>(unit)) {
                OrderQueueComponent want = aFullQueue();
                if (!runtime) {
                    want.issued = false;
                    want.issuedTarget = glm::vec3(0.0f);
                }
                CHECK_MSG(host.Registry().get<OrderQueueComponent>(unit) == want, runtime ? "runtime" : "gameplay");
                CHECK((host.Registry().get<OwnerComponent>(unit) == OwnerComponent{3, 9}));
            }
        }
        restProcess();
    }
    std::error_code ec;
    fs::remove_all(root, ec);
}

// ---- the inspector -----------------------------------------------------------------------------------------------------------------

// The inspector's sections, drawn by the real panel with a pointer fed to ImGui by hand (no window, no device; tests/test_navagent.cpp).
struct InspectorFrames {
    InspectorFrames(entt::registry& world, entt::entity picked) : registry(world), entity(picked) {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 4000.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
    }
    ~InspectorFrames() { ImGui::DestroyContext(); }
    void frame() {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(700.0f, 3900.0f));
        panel.OnImGuiRender(registry, entity);
        hovered = ImGui::GetCurrentContext()->HoveredId;
        ImGui::Render();
    }
    // Points at the widget with this label, sweeping down the panel; false when no row is it.
    bool pointAt(const char* label) {
        const ImGuiWindow* window = ImGui::FindWindowByName("Inspector");
        const int entityKey = static_cast<int>(entt::to_integral(entity));
        const ImGuiID id = ImHashStr(label, 0, ImHashData(&entityKey, sizeof(entityKey), window ? window->ID : 0));
        for (float y = 5.0f; y < 3800.0f; y += 3.0f) {
            ImGui::GetIO().AddMousePosEvent(30.0f, y);
            frame();
            if (hovered == id) return true;
        }
        return false;
    }
    void click() {
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frame();
    }
    entt::registry& registry;
    entt::entity entity;
    InspectorPanel panel;
    ImGuiID hovered{0};
};

void testTheInspectorShowsTheOwnerAndTheQueue() {
    for (const bool has : {true, false}) {
        entt::registry registry;
        const entt::entity unit = makeUnit(registry, "Unit", {1.5f, 0, 1.5f}, has ? 2 : 0);
        Arena arena(16, 16);
        if (has) {
            arena.tick(registry, {moveTo(2, 1, {EntityIds::Of(registry, unit)}, 8.5f, 8.5f),
                                  moveTo(2, 2, {EntityIds::Of(registry, unit)}, 2.5f, 8.5f, kCommandQueue)});
        }
        InspectorFrames inspector(registry, unit);
        for (int i = 0; i < 3; ++i) inspector.frame();
        const bool owner = inspector.pointAt("Player##owner");
        CHECK_MSG(owner == has, has ? "the owner section draws" : "no owner section without the component");
        CHECK_MSG(inspector.pointAt("Team##owner") == has, "and the team");
        const bool clear = inspector.pointAt("Clear##orderqueue");
        CHECK_MSG(clear == has, has ? "the queue section draws" : "no queue section without a queue");
        if (!clear || !has) continue;
        CHECK_EQ(registry.get<OrderQueueComponent>(unit).count, 2u);
        inspector.click();
        CHECK_EQ(registry.get<OrderQueueComponent>(unit).count, 0u);
        CHECK(registry.get<NavAgentComponent>(unit).state.goal == NavAgentComponent::Goal::None);
    }
}

} // namespace

void runTests() {
    testAPointIsQuantisedToWholeSixtyFourths();
    testCommandsAreOrderedByPlayerThenSequence();
    testTheBytesRoundTrip();
    testBytesEncodeDoesNotWriteAreRefused();
    testAPayloadIsOnlyItsSendersCommands();
    testTheBufferHandsOutATicksCommandsOnce();
    testTheCurrentTickIsTheOneRunning();
    testTheKindsHaveNames();
    testTheSceneKeepsTheOrdersAndNotWhatWasHanded();
    testAHostileSceneIsHeld();
    testEveryFieldMovesTheHash();
    testACheckpointBringsTheHandedTargetBack();
    testAnInvalidCommandIsDroppedAndCounted();
    testAQueueWalksItsPointsInOrder();
    testAReplacedOrderIsTheNewOne();
    testAReplacedOrderWithNoWayStopsTheUnit();
    testACrowdDoesNotJamOnAWaypoint();
    testStopAndHold();
    testPatrolGoesAndComesBack();
    testAPatrolToNowhereEnds();
    testAttackMoveIsWalkedAsAMove();
    testOrdersAreRoutedTheWayTheWorldSays();
    testTheQueueDoesNotFightTheGame();
    testAnOrderTheAgentGivesUpOnIsDropped();
    testAGamesOwnCommandTypes();
    testTheOrderOfSubmissionAndCreationDoesNotMatter();
    testTheLogIsTextThatReadsBack();
    testALogThatIsNotWrittenByUsIsRefused();
    testARecordedMatchReplays();
    testASessionKeepsItsRules();
    testTheMatchInLockstep();
    testAMatchRecordsAndReplays();
    testTheInspectorShowsTheOwnerAndTheQueue();
}

TEST_MAIN("test_orders", 780)
