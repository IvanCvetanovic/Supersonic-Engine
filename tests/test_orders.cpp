// The command and order layer (card HS10): the canonical command record, its bytes and order, the queues of orders on units, validation, the command log with hash
// checkpoints, lockstep and replay. CPU only, no device.
//
// Positions on an XZ ground are (x, z); a command's point is in whole 1/64 units.

#include "TestHarness.hpp"

#include "core/Application.hpp"
#include "core/Commands.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/EntityLookup.hpp"
#include "core/HeadlessRun.hpp"
#include "core/Input.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/OrderSystem.hpp"
#include "core/SaveGame.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/StateHash.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;
namespace fs = std::filesystem;
namespace sg = Supersonic::SaveGame;

namespace {

const float kNan = std::numeric_limits<float>::quiet_NaN();
const float kInf = std::numeric_limits<float>::infinity();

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
}

TEST_MAIN("test_orders", 1)
