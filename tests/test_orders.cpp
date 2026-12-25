// The command and order layer (card HS10): the canonical command record, its bytes and order, the queues of orders on units, validation, the command log with hash
// checkpoints, lockstep and replay. CPU only, no device.
//
// Positions on an XZ ground are (x, z); a command's point is in whole 1/64 units.

#include "TestHarness.hpp"

#include "core/Commands.hpp"
#include "core/SimulationClock.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

using namespace Supersonic;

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

} // namespace

void runTests() {
    testAPointIsQuantisedToWholeSixtyFourths();
    testCommandsAreOrderedByPlayerThenSequence();
    testTheBytesRoundTrip();
    testBytesEncodeDoesNotWriteAreRefused();
    testAPayloadIsOnlyItsSendersCommands();
    testTheBufferHandsOutATicksCommandsOnce();
    testTheCurrentTickIsTheOneRunning();
}

TEST_MAIN("test_orders", 1)
