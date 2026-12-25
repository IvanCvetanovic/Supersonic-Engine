// The lockstep session layer (card HS16): turns of commands over S26's input exchange, the agreed drop of a player, and what a turn-based match adds to it. CPU only, no
// device and no socket: the network is a loopback, the time is a number the test moves, and a lost datagram is one this file decides to lose.

#include "TestHarness.hpp"

#include "core/Commands.hpp"
#include "core/GlobalState.hpp"
#include "core/RandomService.hpp"
#include "core/StateHash.hpp"
#include "core/TickInputProvider.hpp"
#include "core/TimeControl.hpp"
#include "core/TurnSession.hpp"
#include "core/net/LockstepSession.hpp"
#include "core/net/LoopbackTransport.hpp"
#include "core/net/NetClock.hpp"
#include "core/net/SyncPacket.hpp"
#include "core/net/TickCommand.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace Supersonic;
using namespace Supersonic::Net;

namespace {

// ---- a network the test can cut ------------------------------------------------------------------------------------------------

// What a peer sends through; a destination in `blocked` receives nothing, as for a datagram lost on the way.
class Cut final : public Transport {
public:
    explicit Cut(Transport& inner) : m_inner(inner) {}
    Address LocalAddress() const override { return m_inner.LocalAddress(); }
    bool Send(const Address& to, const uint8_t* data, size_t size) override {
        if (blocked.count(to) != 0) {
            ++lost;
            return true;
        }
        return m_inner.Send(to, data, size);
    }
    bool Receive(Datagram& out) override { return m_inner.Receive(out); }
    const TransportCounters& Counters() const override { return m_inner.Counters(); }

    std::set<Address> blocked;
    uint64_t lost{0};

private:
    Transport& m_inner;
};

// ---- players that exchange bytes and nothing else ------------------------------------------------------------------------------

struct Player {
    std::unique_ptr<Cut> cut;
    std::unique_ptr<QueuedInputProvider> queue;
    std::unique_ptr<LockstepSession> session;
    std::map<uint64_t, std::vector<std::vector<uint8_t>>> composed;   // every tick composed: what each slot said
    uint64_t tick{0};                                                   // the next tick this player's run is at
    bool dead{false};                                                   // not run at all: a process that has stopped
};

// A game of `count` players. A player says {its slot, the tick} for every tick; `tick` runs as long as the session has composed it.
struct Game {
    VirtualTime time;
    LoopbackNetwork network{time};
    std::vector<std::unique_ptr<Player>> players;
    entt::registry registry;   // what the queue's feed is handed; nothing reads it

    explicit Game(int count, uint32_t delay = 8, uint64_t startTick = 0) {
        std::vector<LoopbackTransport*> ends;
        std::vector<Address> addresses;
        for (int i = 0; i < count; ++i) {
            ends.push_back(&network.Open());
            addresses.push_back(ends.back()->LocalAddress());
        }
        for (int i = 0; i < count; ++i) {
            auto p = std::make_unique<Player>();
            p->cut = std::make_unique<Cut>(*ends[static_cast<size_t>(i)]);
            p->queue = std::make_unique<QueuedInputProvider>();
            LockstepConfig config;
            config.localSlot = static_cast<uint8_t>(i);
            config.playerCount = static_cast<uint8_t>(count);
            config.inputDelayTicks = delay;
            config.startTick = startTick;
            config.peers = addresses;
            Player* raw = p.get();
            p->session = std::make_unique<LockstepSession>(*p->cut, time, *p->queue, config, [raw](uint64_t tick, const std::vector<std::vector<uint8_t>>& payloads) {
                raw->composed[tick] = payloads;
                return Input::TickInput{};
            });
            p->tick = startTick;
            players.push_back(std::move(p));
        }
    }

    Player& at(int slot) { return *players[static_cast<size_t>(slot)]; }
    LockstepSession& of(int slot) { return *at(slot).session; }
    Address address(int slot) { return at(slot).cut->LocalAddress(); }

    static std::vector<uint8_t> word(int slot, uint64_t tick) {
        return {static_cast<uint8_t>(slot), static_cast<uint8_t>(tick & 0xFF), static_cast<uint8_t>((tick >> 8) & 0xFF)};
    }

    void push(int slot) {
        LockstepSession& s = of(slot);
        while (s.NeedsLocal(at(slot).tick) && s.PushLocal(word(slot, s.NextLocalTick()))) {}
    }

    // One frame of every player that is not dead: pump, run up to two ticks, pump.
    void frame() {
        time.Advance(17000);
        for (size_t i = 0; i < players.size(); ++i) {
            Player& p = *players[i];
            if (p.dead) continue;
            const int slot = static_cast<int>(i);
            p.session->Pump(p.tick);
            for (int k = 0; k < 2; ++k) {
                push(slot);
                if (p.tick >= p.session->ComposedThrough()) break;
                p.queue->BeginTick(registry, p.tick);
                ++p.tick;
            }
            p.session->Pump(p.tick);
            push(slot);
        }
    }

    void run(int frames) {
        for (int i = 0; i < frames; ++i) frame();
    }

    // The first tick at which two of the named players composed different bytes, or ~0 for none. `from` is the first tick looked at.
    uint64_t firstDisagreement(const std::vector<int>& slots, uint64_t from, uint64_t to) {
        for (uint64_t t = from; t < to; ++t) {
            for (size_t i = 1; i < slots.size(); ++i) {
                const auto a = at(slots[0]).composed.find(t);
                const auto b = at(slots[i]).composed.find(t);
                if (a == at(slots[0]).composed.end() || b == at(slots[i]).composed.end() || a->second != b->second) return t;
            }
        }
        return ~uint64_t{0};
    }

    // Player `victim` stops reaching `deaf` (the others still hear it) for `asymmetric` frames, then says nothing to anybody and runs no more.
    void kill(int victim, int deaf, int asymmetric) {
        at(victim).cut->blocked.insert(address(deaf));
        run(asymmetric);
        for (size_t i = 0; i < players.size(); ++i) at(victim).cut->blocked.insert(address(static_cast<int>(i)));
        at(victim).dead = true;
    }
};

constexpr uint64_t kNone = ~uint64_t{0};

std::string text(uint64_t value) {
    return value == kNone ? std::string("none") : std::to_string(value);
}

// ---- the agreed drop ----------------------------------------------------------------------------------------------------------

// Player `deaf` stops hearing player 3 first, so it holds less of it than the others do, which is what makes somebody have to be sent what it lacks. It is run with the host itself as that player,
// because a host that chose the cut from its own holding would choose it below what the others have already composed.
void aSilentPlayerIsDroppedForEveryoneAtOneTick(int deaf) {
    const int other = deaf == 1 ? 2 : 1;
    Game game(4);
    game.run(60);
    const uint64_t before = game.at(0).tick;
    CHECK_MSG(before > 100, "the four were running: " + std::to_string(before));

    game.kill(3, deaf, 3);
    game.run(120);
    CHECK(game.of(0).Report().stalled);
    CHECK_MSG((game.of(0).Report().missingSlots & (1u << 3)) != 0, "the silent player is the one missing");
    const uint64_t stalledAt = game.of(0).ComposedThrough();
    const uint64_t deafHas = game.of(deaf).NextNeeded(3);
    const uint64_t othersHave = game.of(other).NextNeeded(3);
    const uint64_t mostHeld = std::max({game.of(0).NextNeeded(3), game.of(1).NextNeeded(3), game.of(2).NextNeeded(3)});
    CHECK_MSG(deafHas < othersHave, "player " + std::to_string(deaf) + " holds less of the silent player than player " + std::to_string(other) + " does, so it must be given some: " + std::to_string(deafHas) + " against " + std::to_string(othersHave));
    CHECK_MSG(!game.of(0).Dropping(3), "nothing is dropped without a request");

    CHECK(game.of(0).RequestDrop(3, 1));
    CHECK_MSG(!game.of(0).RequestDrop(3, 1), "a drop that is running is not asked for again");
    game.run(200);
    CHECK_MSG(game.at(0).tick > stalledAt + 300, "the survivors went on, past a whole ring: " + std::to_string(game.at(0).tick) + " from " + std::to_string(stalledAt));
    CHECK(game.at(1).tick > stalledAt + 300);
    CHECK(game.at(2).tick > stalledAt + 300);

    for (const int s : {0, 1, 2}) {
        CHECK(game.of(s).Dropping(3));
        CHECK(game.of(s).DroppedFrom(3).has_value());
        CHECK_EQ(game.of(s).DroppedPolicy(3), 1);
    }
    const uint64_t cut = game.of(0).DroppedFrom(3).value_or(kNone);
    CHECK_MSG(game.of(1).DroppedFrom(3) == game.of(0).DroppedFrom(3) && game.of(2).DroppedFrom(3) == game.of(0).DroppedFrom(3), "one cut for everyone");
    CHECK_MSG(cut == mostHeld, "the cut is just past the last tick any survivor held of the silent player: " + text(cut) + " against " + text(mostHeld));

    const uint64_t end = std::min({game.at(0).tick, game.at(1).tick, game.at(2).tick});
    CHECK_MSG(game.firstDisagreement({0, 1, 2}, 0, end) == kNone, "every tick composed the same: first difference at " + text(game.firstDisagreement({0, 1, 2}, 0, end)));
    CHECK_MSG(game.of(deaf).Counters().relayedTicks > 0, "the one that heard less was given what it lacked by another player");
    bool afterEmpty = true;
    bool beforeSaid = true;
    for (const auto& [tick, payloads] : game.at(deaf).composed) {
        if (tick >= cut && !payloads[3].empty()) afterEmpty = false;
        if (tick >= 8 && tick < cut && payloads[3] != Game::word(3, tick)) beforeSaid = false;
    }
    CHECK_MSG(afterEmpty, "from the cut on the dropped player says nothing");
    CHECK_MSG(beforeSaid, "and before it what it really said, on the player who had to be told");
}

void testOnlyTheHostDropsAndNeverItself() {
    Game game(3);
    game.run(20);
    CHECK_MSG(!game.of(1).RequestDrop(2, 0), "a joiner does not drop");
    CHECK_MSG(!game.of(0).RequestDrop(0, 0), "the host does not drop itself");
    CHECK_MSG(!game.of(0).RequestDrop(7, 0), "a slot nobody has");
    game.run(60);
    for (int s = 0; s < 3; ++s) {
        CHECK(!game.of(s).Dropping(2));
        CHECK(!game.of(s).DroppedFrom(2).has_value());
        CHECK(!game.of(s).Removed());
    }
}

void testADroppedPlayerWhoIsStillThereIsTold() {
    Game game(3);
    game.run(60);
    CHECK(game.of(0).RequestDrop(2, 0));
    game.run(80);
    CHECK_MSG(game.of(2).Removed(), "it is still listening, and hears that it is out");
    CHECK(!game.of(0).Removed());
    CHECK(!game.of(1).Removed());
    CHECK(game.of(0).DroppedFrom(2).has_value() && game.of(0).DroppedFrom(2) == game.of(1).DroppedFrom(2));
    CHECK(game.at(0).tick > 100 && game.at(1).tick > 100);
    CHECK_MSG(game.firstDisagreement({0, 1}, 0, std::min(game.at(0).tick, game.at(1).tick)) == kNone, "the two who stayed agree to the end");
}

void testAPlayerWhoNeverSaidAnythingIsDroppedFromTheStart() {
    Game game(3, 2);
    for (int i = 0; i < 3; ++i) game.at(2).cut->blocked.insert(game.address(i));
    game.at(2).dead = true;
    game.run(30);
    CHECK_EQ(game.at(0).tick, 0ull);
    CHECK(game.of(0).RequestDrop(2, 0));
    game.run(60);
    CHECK_EQ(game.of(0).DroppedFrom(2).value_or(kNone), 0ull);
    CHECK(game.at(0).tick > 100 && game.at(1).tick > 100);
    CHECK_MSG(game.firstDisagreement({0, 1}, 0, std::min(game.at(0).tick, game.at(1).tick)) == kNone, "and they agree");
}

void testASecondSilentPlayerIsDroppedWhileTheFirstDropIsRunning() {
    Game game(4);
    game.run(60);
    game.kill(3, 1, 3);
    game.run(20);
    CHECK(game.of(0).RequestDrop(3, 0));
    // Player 2 goes before it can answer for player 3: the host must not wait for it for ever.
    for (int i = 0; i < 4; ++i) game.at(2).cut->blocked.insert(game.address(i));
    game.at(2).dead = true;
    game.run(100);
    CHECK_MSG(game.of(0).RequestDrop(2, 0), "player 2 is dropped too");
    game.run(200);
    CHECK_MSG(game.at(0).tick > 200 && game.at(1).tick > 200, "the two left go on: " + std::to_string(game.at(0).tick));
    CHECK(game.of(0).DroppedFrom(3).has_value() && game.of(0).DroppedFrom(3) == game.of(1).DroppedFrom(3));
    CHECK(game.of(0).DroppedFrom(2).has_value() && game.of(0).DroppedFrom(2) == game.of(1).DroppedFrom(2));
    CHECK_MSG(game.firstDisagreement({0, 1}, 0, std::min(game.at(0).tick, game.at(1).tick)) == kNone, "and they agree");
}

// ---- the sync packet's section ------------------------------------------------------------------------------------------------

SyncPacket syncWithDrops() {
    SyncPacket p;
    p.slot = 1;
    p.nextNeeded = 77;
    p.sentAt = 5000;
    p.drops.push_back(SyncDrop{2, 130, false, 0, 1});
    p.drops.push_back(SyncDrop{3, 400, true, 396, 0});
    return p;
}

void testASyncPacketCarriesWhatIsBeingDroppedAndHasOneEncoding() {
    const SyncPacket p = syncWithDrops();
    std::vector<uint8_t> bytes;
    CHECK(EncodeSyncPacket(p, kDefaultProtocolId, bytes));
    SyncPacket back;
    CHECK_EQ(int(DecodeSyncPacket(bytes.data(), bytes.size(), kDefaultProtocolId, back)), int(DecodeStatus::Ok));
    CHECK(back == p);
    std::vector<uint8_t> again;
    CHECK(EncodeSyncPacket(back, kDefaultProtocolId, again));
    CHECK(again == bytes);
    for (size_t length = 0; length < bytes.size(); ++length) {
        SyncPacket out;
        CHECK(DecodeSyncPacket(bytes.data(), length, kDefaultProtocolId, out) != DecodeStatus::Ok);
    }

    // What is not a section cannot be said: the slots ascend, each once, below 16; a cut that is not known says nothing.
    SyncPacket bad = p;
    bad.drops[1].slot = 2;
    CHECK(!EncodeSyncPacket(bad, kDefaultProtocolId, again));
    bad = p;
    std::swap(bad.drops[0], bad.drops[1]);
    CHECK(!EncodeSyncPacket(bad, kDefaultProtocolId, again));
    bad = p;
    bad.drops[1].slot = 16;
    CHECK(!EncodeSyncPacket(bad, kDefaultProtocolId, again));
    bad = p;
    bad.drops[0].cut = 9;
    CHECK(!EncodeSyncPacket(bad, kDefaultProtocolId, again));

    // And a packet with no drop is the bytes it was before the section existed.
    SyncPacket plain = p;
    plain.drops.clear();
    std::vector<uint8_t> body;
    CHECK(EncodeSyncBody(plain, body));
    CHECK_EQ(int(body[1] >> 4), 0);
}

} // namespace

// ---- the session's own commands ------------------------------------------------------------------------------------------------

Command ordinary(PlayerId player, uint32_t sequence) {
    Command c;
    c.type = static_cast<uint8_t>(CommandType::Move);
    c.player = player;
    c.sequence = sequence;
    c.units = {1};
    return c;
}

entt::registry inTick() {
    entt::registry registry;
    TimeControl::Get(registry).inTick = true;   // what TickPacer::BeginTick does: the world hold is refused outside a tick
    return registry;
}

size_t apply(entt::registry& registry, std::vector<Command> commands, std::vector<Command>* left = nullptr) {
    const size_t ignored = ApplySessionCommands(registry, commands);
    if (left) *left = commands;
    return ignored;
}

void testTheSessionCommandsAreTheirOwnTypesAndLeaveTheRestAlone() {
    CHECK(!IsSessionCommand(31));
    CHECK(IsSessionCommand(32));
    CHECK(IsSessionCommand(47));
    CHECK(!IsSessionCommand(48));
    CHECK(!IsSessionCommand(static_cast<uint8_t>(CommandType::Move)));
    CHECK(!IsSessionCommand(kGameCommandFirst));

    entt::registry registry = inTick();
    const uint64_t before = StateHash::Compute(registry);
    std::vector<Command> left;
    std::vector<Command> list{ordinary(1, 1), MakeSessionCommand(SessionCommand::Resume, 1, 2), ordinary(0, 3), MakeSeedCommand(9)};
    CHECK_EQ(apply(registry, list, &left), 0u);
    CHECK(left.size() == 2 && left[0] == list[0] && left[1] == list[2]);
    CHECK_MSG(StateHash::Compute(registry) == before, "a resume and a seed leave nothing to hash before a number is drawn");
}

void testPauseIsAWorldHoldAndSpeedIsTheDial() {
    entt::registry registry = inTick();
    CHECK_EQ(apply(registry, {MakeSessionCommand(SessionCommand::Pause, 2, 1)}), 0u);
    CHECK_MSG(TimeControl::Get(registry).worldHeld, "any player may pause, and it is the world's own hold");
    CHECK_EQ(apply(registry, {MakeSessionCommand(SessionCommand::Resume, 1, 1)}), 0u);
    CHECK(!TimeControl::Get(registry).worldHeld);

    CHECK_EQ(apply(registry, {MakeSpeedCommand(1, 1, 2.0f)}), 0u);
    CHECK_EQ(TimeControl::Get(registry).scale, 2.0f);
    CHECK_EQ(apply(registry, {MakeSpeedCommand(1, 2, 0.0f)}), 0u);
    CHECK_MSG(TimeControl::Get(registry).scale == 0.0625f, "a tick cannot stop the clock, so speed 0 is the lowest speed there is");
    CHECK_EQ(apply(registry, {MakeSpeedCommand(1, 3, 99.0f)}), 0u);
    CHECK_EQ(TimeControl::Get(registry).scale, 16.0f);
}

void testTheSeedComesFromTheHostWhole() {
    for (const uint64_t seed : {uint64_t{0}, uint64_t{1}, uint64_t{0x123456789ABCDEF0ull}, ~uint64_t{0}}) {
        const Command c = MakeSeedCommand(seed);
        CHECK_EQ(c.player, 0);
        CHECK_EQ(SeedOf(c), seed);
        std::vector<uint8_t> bytes;
        CHECK(Commands::Encode(std::vector<Command>{c}, bytes));
        std::vector<Command> back;
        CHECK(Commands::Decode(bytes.data(), bytes.size(), back));
        CHECK_EQ(SeedOf(back[0]), seed);

        entt::registry registry = inTick();
        CHECK_EQ(apply(registry, {c}), 0u);
        CHECK_EQ(RandomService::Get(registry).RootSeed(), seed);
    }
    entt::registry registry = inTick();
    RandomService::Get(registry).Reseed(5);
    Command other = MakeSeedCommand(7);
    other.player = 1;
    CHECK_EQ(apply(registry, {other}), 1u);
    CHECK_EQ(RandomService::Get(registry).RootSeed(), 5ull);
}

void testADroppedPlayerIsInTheHashedStateWithItsPolicy() {
    entt::registry registry = inTick();
    const uint64_t before = StateHash::Compute(registry);
    CHECK(!IsPlayerDropped(registry, 2));
    CHECK_EQ(apply(registry, {MakeDropCommand(2, DropPolicy::Ai)}), 0u);
    CHECK(IsPlayerDropped(registry, 2));
    CHECK(IsPlayerAi(registry, 2));
    CHECK_MSG(StateHash::Compute(registry) != before, "it is in the state the peers compare");
    const uint64_t withAi = StateHash::Compute(registry);
    CHECK_EQ(apply(registry, {MakeDropCommand(3, DropPolicy::Remove)}), 0u);
    CHECK(IsPlayerDropped(registry, 3) && !IsPlayerAi(registry, 3));
    CHECK(IsPlayerDropped(registry, 2) && IsPlayerAi(registry, 2));
    CHECK(StateHash::Compute(registry) != withAi);

    entt::registry removed = inTick();
    CHECK_EQ(apply(removed, {MakeDropCommand(2, DropPolicy::Remove)}), 0u);
    CHECK_MSG(StateHash::Compute(removed) != withAi, "the two policies are different states");

    entt::registry wrong = inTick();
    Command byAJoiner = MakeDropCommand(2, DropPolicy::Remove);
    byAJoiner.player = 1;
    CHECK_EQ(apply(wrong, {byAJoiner}), 1u);
    CHECK_EQ(apply(wrong, {MakeDropCommand(0, DropPolicy::Remove)}), 1u);
    CHECK_EQ(apply(wrong, {MakeDropCommand(16, DropPolicy::Remove)}), 1u);
    CHECK(!IsPlayerDropped(wrong, 2) && !IsPlayerDropped(wrong, 0));
}

void runTests() {
    aSilentPlayerIsDroppedForEveryoneAtOneTick(1);
    aSilentPlayerIsDroppedForEveryoneAtOneTick(0);
    testOnlyTheHostDropsAndNeverItself();
    testADroppedPlayerWhoIsStillThereIsTold();
    testAPlayerWhoNeverSaidAnythingIsDroppedFromTheStart();
    testASecondSilentPlayerIsDroppedWhileTheFirstDropIsRunning();
    testASyncPacketCarriesWhatIsBeingDroppedAndHasOneEncoding();
    testTheSessionCommandsAreTheirOwnTypesAndLeaveTheRestAlone();
    testPauseIsAWorldHoldAndSpeedIsTheDial();
    testTheSeedComesFromTheHostWhole();
    testADroppedPlayerIsInTheHashedStateWithItsPolicy();
}

TEST_MAIN("test_turnsession", 1)
