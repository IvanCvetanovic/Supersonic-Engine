// The lockstep session layer (card HS16): turns of commands over S26's input exchange, the agreed drop of a player, and what a turn-based match adds to it. CPU only, no
// device and no socket: the network is a loopback, the time is a number the test moves, and a lost datagram is one this file decides to lose.

#include "TestHarness.hpp"

#include "core/Application.hpp"
#include "core/CommandRecording.hpp"
#include "core/Commands.hpp"
#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/HeadlessRun.hpp"
#include "core/Input.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/OrderSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationHost.hpp"
#include "core/StateBreakdown.hpp"
#include "core/GlobalState.hpp"
#include "core/RandomService.hpp"
#include "core/StateHash.hpp"
#include "core/TickInputProvider.hpp"
#include "core/TimeControl.hpp"
#include "core/TurnSession.hpp"
#include "core/net/Handshake.hpp"
#include "core/net/LinkSimulator.hpp"
#include "core/net/LockstepSession.hpp"
#include "core/net/LoopbackTransport.hpp"
#include "core/net/NetClock.hpp"
#include "core/net/SyncPacket.hpp"
#include "core/net/TickCommand.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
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

// The cut is the highest holding, but the only player holding that far may die before it has given the ticks to anybody. It is dropped too, and the
// first cut is lowered to what those left hold: none of them can have composed past that.
void testTheCutComesDownWhenItsOnlyHolderGoes() {
    Game game(4);
    game.run(60);
    // Player 3 reaches only player 1 for a while, then nobody.
    game.at(3).cut->blocked.insert(game.address(0));
    game.at(3).cut->blocked.insert(game.address(2));
    game.run(6);
    for (int i = 0; i < 4; ++i) game.at(3).cut->blocked.insert(game.address(i));
    game.at(3).dead = true;
    game.run(20);
    const uint64_t far = game.of(1).NextNeeded(3);
    const uint64_t near = std::max(game.of(0).NextNeeded(3), game.of(2).NextNeeded(3));
    CHECK_MSG(far > near, "player 1 holds further than the others: " + text(far) + " against " + text(near));
    CHECK(game.of(0).RequestDrop(3, 1));
    game.run(1);   // player 1 says what it holds, and is gone before it can send any of it
    for (int i = 0; i < 4; ++i) game.at(1).cut->blocked.insert(game.address(i));
    game.at(1).dead = true;
    game.run(100);
    CHECK_EQ(game.of(0).DroppedFrom(3).value_or(kNone), far);
    const uint64_t stalledAt = game.at(0).tick;
    CHECK(game.of(0).Report().stalled);
    CHECK(game.of(0).RequestDrop(1, 1));
    game.run(200);
    CHECK_MSG(game.at(0).tick > stalledAt + 100 && game.at(2).tick > stalledAt + 100, "the two left go on: " + text(game.at(0).tick));
    CHECK_EQ(game.of(0).DroppedFrom(3).value_or(kNone), near);
    CHECK(game.of(2).DroppedFrom(3) == game.of(0).DroppedFrom(3));
    CHECK(game.of(2).DroppedFrom(1) == game.of(0).DroppedFrom(1) && game.of(0).DroppedFrom(1).has_value());
    const uint64_t end = std::min(game.at(0).tick, game.at(2).tick);
    CHECK_MSG(game.firstDisagreement({0, 2}, 0, end) == kNone, "every tick composed the same: first difference at " + text(game.firstDisagreement({0, 2}, 0, end)));
    bool afterEmpty = true;
    bool beforeSaid = true;
    for (const auto& [tick, payloads] : game.at(2).composed) {
        if (tick >= near && !payloads[3].empty()) afterEmpty = false;
        if (tick >= 8 && tick < near && payloads[3] != Game::word(3, tick)) beforeSaid = false;
    }
    CHECK(afterEmpty);
    CHECK(beforeSaid);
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

// ---- a match of turns on real hosts --------------------------------------------------------------------------------------------

constexpr float kTick = 1.0f / 60.0f;
namespace fs = std::filesystem;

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

fs::path scratch(const std::string& name) {
    const fs::path folder = fs::temp_directory_path() / ("ss_hs16_" + name);
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    return folder;
}

using Ids = std::vector<std::vector<EntityIds::Id>>;   // by player

// Three units a player, in a row of its own.
fs::path writeMatchScene(const fs::path& root, int players, Ids& ids) {
    entt::registry registry;
    EntityIds::Attach(registry);
    ids.assign(static_cast<size_t>(players), {});
    for (int p = 0; p < players; ++p) {
        for (int i = 0; i < 3; ++i) {
            const entt::entity e = registry.create();
            registry.emplace<TagComponent>(e, TagComponent{"Unit " + std::to_string(p) + "." + std::to_string(i)});
            registry.emplace<TransformComponent>(e).position = {2.0f * static_cast<float>(i), 0.0f, 6.0f * static_cast<float>(p)};
            registry.emplace<NavAgentComponent>(e);
            if (p != 0) registry.emplace<OwnerComponent>(e, OwnerComponent{static_cast<PlayerId>(p), static_cast<PlayerId>(p)});
            ids[static_cast<size_t>(p)].push_back(EntityIds::Assign(registry, e));
        }
    }
    const fs::path scene = root / "turns.scene";
    CHECK(SceneSerializer::Serialize(registry, scene.string()).ok);
    return scene;
}

std::unique_ptr<SimulationHost> makeHost(const fs::path& scene) {
    static const GameManifest manifest;
    LaunchOptions options;
    options.headless = true;
    options.scenePath = scene.string();
    options.maxFrames = 1000000;
    options.fixedDelta = kTick;
    return std::make_unique<SimulationHost>(options, &manifest);
}

// What one run of the game saw, tick by tick.
struct Seen {
    std::map<uint64_t, uint64_t> hashes;                             // at the first tick of each turn, before its commands
    std::vector<std::pair<uint64_t, Command>> executed;               // every command, with the tick it was carried out at
    std::map<uint64_t, bool> held;                                    // at the first tick of each turn: the world's hold
    std::map<uint64_t, float> scale;                                  // at the first tick of each turn: the dial
    std::map<uint64_t, uint64_t> draws;                               // at the first tick of each turn: the next number of the game's stream
};

// The game: what the layer does every tick. `turns` is the live session; a replay gets its commands from the log instead. Units of a player that was dropped with the AI policy are told where
// to go by the game itself, from the tick and the state, which every peer does alike.
struct MatchLayer final : public EngineLayer {
    TurnSession* turns{nullptr};
    CommandSession* log{nullptr};
    uint64_t ticksPerTurn{6};
    const Ids* ids{nullptr};
    std::shared_ptr<Seen> seen = std::make_shared<Seen>();
    std::function<void(entt::registry&, uint64_t)> poke;   // a test changing the world by hand
    OrderWorld world;

    const char* Name() const override { return "turn-match"; }

    void OnFixedUpdate(entt::registry& registry, float dt) override {
        const uint64_t tick = Commands::CurrentTick(registry);
        std::vector<Command> due = turns ? turns->Due(registry, tick) : std::vector<Command>{};
        if (log) log->Step(registry, tick, due);
        const bool first = tick % ticksPerTurn == 0;
        if (first) {
            seen->hashes[tick] = StateHash::Compute(registry);
            seen->held[tick] = TimeControl::Find(registry) != nullptr && TimeControl::Find(registry)->worldHeld;
            seen->scale[tick] = TimeControl::Get(registry).scale;
        }
        for (const Command& command : due) seen->executed.emplace_back(tick, command);
        ApplySessionCommands(registry, due);
        if (first) seen->draws[tick] = RandomService::Get(registry).Stream("match").NextU64();
        for (size_t p = 0; p < ids->size(); ++p) {
            if (!IsPlayerAi(registry, static_cast<PlayerId>(p)) || tick % 90 != 0) continue;
            Command c;
            c.type = static_cast<uint8_t>(CommandType::Move);
            c.player = static_cast<PlayerId>(p);
            c.sequence = static_cast<uint32_t>(tick);
            c.units = (*ids)[p];
            c.point = {static_cast<int32_t>((tick / 90) % 5) * 64 * 3, 0, static_cast<int32_t>(p) * 64 * 6};
            due.push_back(c);
        }
        OrderSystem::Update(registry, due, world);
        const TimeControl* dial = TimeControl::Find(registry);
        if (dial == nullptr || !dial->worldHeld) NavAgentSystem::Update(registry, world.nav, dt);
        if (poke) poke(registry, tick);
    }
};

struct TurnPeer {
    std::unique_ptr<LinkSimulator> link;
    std::unique_ptr<Cut> cut;
    std::unique_ptr<TurnSession> turns;           // outlives the host, whose input it feeds
    std::unique_ptr<SimulationHost> host;
    std::unique_ptr<CommandSession> log;
    MatchLayer* layer{nullptr};
    std::shared_ptr<Seen> seen;
    std::map<uint32_t, uint64_t> submitted;       // this player's sequence numbers, and the turn each was submitted in
    uint64_t waitingFrames{0};
    uint64_t longestWait{0};
    uint64_t waitingNow{0};
    bool dead{false};
};

struct MatchSetup {
    int players{2};
    const char* profile{"wifi"};
    TurnConfig config;                                           // link.* is filled in per peer
    std::function<void(int slot, TurnConfig&)> each;           // changes one peer's configuration
};

struct Match {
    VirtualTime time;
    LoopbackNetwork network{time};
    std::vector<std::unique_ptr<TurnPeer>> peers;
    std::vector<std::unique_ptr<LoopbackTransport>> none;
    Ids ids;
    fs::path root;
    fs::path dumps;                                              // where this match's peers write dumps, if they do
    fs::path scene;
    MatchSetup setup;
    uint64_t frames{0};
    std::function<void(Match&, int slot)> bot;                   // called for each live peer at each frame, before it runs

    Match(const std::string& name, MatchSetup s) : setup(std::move(s)) {
        restProcess();
        root = scratch(name);
        dumps = fs::temp_directory_path() / ("ss_hs16_dump_" + name);
        scene = writeMatchScene(root, setup.players, ids);
        LinkProfile profile;
        CHECK(LinkProfile::Named(setup.profile, profile));
        std::vector<LoopbackTransport*> ends;
        std::vector<Address> addresses;
        for (int i = 0; i < setup.players; ++i) {
            ends.push_back(&network.Open());
            addresses.push_back(ends.back()->LocalAddress());
        }
        for (int i = 0; i < setup.players; ++i) {
            auto peer = std::make_unique<TurnPeer>();
            peer->link = std::make_unique<LinkSimulator>(*ends[static_cast<size_t>(i)], time, profile, 0x7000u + static_cast<uint64_t>(i));
            peer->cut = std::make_unique<Cut>(*peer->link);
            TurnConfig config = setup.config;
            config.link.localSlot = static_cast<uint8_t>(i);
            config.link.playerCount = static_cast<uint8_t>(setup.players);
            config.link.peers = addresses;
            if (setup.each) setup.each(i, config);
            peer->turns = std::make_unique<TurnSession>(*peer->cut, time, config);
            CHECK_MSG(peer->turns->Valid(), peer->turns->Problem());
            peer->host = makeHost(scene);
            CHECK(peer->host->Session().SetInputProvider(peer->turns->Provider()));
            peer->log = std::make_unique<CommandSession>();
            peer->log->StartRecording(kTick);
            auto layer = std::make_unique<MatchLayer>();
            layer->turns = peer->turns.get();
            layer->log = peer->log.get();
            layer->ticksPerTurn = config.ticksPerTurn;
            layer->ids = &ids;
            layer->world.nav = {};
            peer->layer = layer.get();
            peer->seen = layer->seen;
            peer->host->PushLayer(std::move(layer));
            peers.push_back(std::move(peer));
        }
    }

    ~Match() {
        for (auto& p : peers) p->host.reset();
        peers.clear();
        fs::remove_all(root);
        fs::remove_all(dumps);
        restProcess();
    }

    TurnPeer& at(int slot) { return *peers[static_cast<size_t>(slot)]; }

    bool submit(int slot, Command command) {
        TurnPeer& p = at(slot);
        const bool ok = p.turns->Submit(std::move(command));
        if (ok) p.submitted[p.turns->LastSequence()] = p.turns->TurnOf(p.host->Tick());
        return ok;
    }

    void frame() {
        ++frames;
        time.Advance(17000);
        for (auto& p : peers) p->link->Pump();
        for (size_t i = 0; i < peers.size(); ++i) {
            TurnPeer& p = *peers[i];
            if (p.dead) continue;
            p.turns->Pump(p.host->Tick());
            if (bot) bot(*this, static_cast<int>(i));
            p.host->RunFrame(p.host->Step());
            p.turns->Pump(p.host->Tick());
            if (p.turns->Waiting().waiting) {
                ++p.waitingFrames;
                p.longestWait = std::max(p.longestWait, ++p.waitingNow);
            } else {
                p.waitingNow = 0;
            }
        }
    }

    // Frames until every live peer has run `ticks` ticks; false when `limit` frames were not enough.
    bool runTo(uint64_t ticks, uint64_t limit = 100000) {
        for (uint64_t n = 0; n < limit; ++n) {
            bool all = true;
            for (auto& p : peers) all = all && (p->dead || p->host->Tick() >= ticks);
            if (all) return true;
            frame();
        }
        return false;
    }

    // The first turn start below `ticks` at which two of the named peers differ (or one has not reached it); ~0 for none.
    uint64_t firstDifference(const std::vector<int>& slots, uint64_t ticks) {
        for (const auto& [tick, hash] : at(slots[0]).seen->hashes) {
            if (tick >= ticks) break;
            for (size_t i = 1; i < slots.size(); ++i) {
                const auto found = at(slots[i]).seen->hashes.find(tick);
                if (found == at(slots[i]).seen->hashes.end() || found->second != hash) return tick;
            }
        }
        return ~uint64_t{0};
    }

    // Every command carried out before `ticks`, as one string.
    std::string executed(int slot, uint64_t ticks) {
        std::string out;
        for (const auto& [tick, c] : at(slot).seen->executed) {
            if (tick >= ticks) continue;
            out += std::to_string(tick) + ":" + std::to_string(c.player) + "/" + std::to_string(c.type) + "/" + std::to_string(c.sequence) + "/" + std::to_string(c.point.x) + "/" +
                   std::to_string(c.point.z) + " ";
        }
        return out;
    }
};

// A player's own script: every few turns, move its units somewhere that depends on the turn and the player.
void movingBot(Match& match, int slot) {
    TurnPeer& p = match.at(slot);
    const uint64_t turn = p.turns->TurnOf(p.host->Tick());
    if (turn % 4 != static_cast<uint64_t>(slot) % 4 || (!p.submitted.empty() && std::prev(p.submitted.end())->second == turn)) return;
    Command c;
    c.type = static_cast<uint8_t>(CommandType::Move);
    c.units = match.ids[static_cast<size_t>(slot)];
    c.point = {static_cast<int32_t>((turn * 7 + static_cast<uint64_t>(slot) * 3) % 11) * 64, 0, static_cast<int32_t>((turn * 5) % 7) * 64};
    CHECK(match.submit(slot, c));
}

MatchSetup setupOf(int players, const char* profile) {
    MatchSetup s;
    s.players = players;
    s.profile = profile;
    return s;
}

// ---- the turn packet ----------------------------------------------------------------------------------------------------------

Command padded(uint32_t sequence, size_t units) {
    Command c;
    c.type = static_cast<uint8_t>(CommandType::Move);
    c.player = 1;
    c.sequence = sequence;
    for (size_t i = 0; i < units; ++i) c.units.push_back(1 + i);
    return c;
}

void testATurnPacketIsCutIntoTheTicksOfItsTurn() {
    TurnPacket empty;
    std::vector<std::vector<uint8_t>> chunks;
    CHECK(EncodeTurnPacket(empty, 6, chunks));
    CHECK_EQ(chunks.size(), 6u);
    for (const auto& c : chunks) CHECK(c.empty());
    TurnPacket back;
    CHECK(DecodeTurnPacket(1, chunks, back));
    CHECK(back.hashes.empty() && back.commands.empty());

    TurnPacket p;
    p.hashes = {{10, 0x1122334455667788ull}, {20, ~uint64_t{0}}};
    p.commands = {padded(1, 200), padded(2, 200), padded(3, 100)};
    CHECK(EncodeTurnPacket(p, 6, chunks));
    CHECK_EQ(chunks.size(), 6u);
    CHECK_MSG(!chunks[0].empty() && !chunks[1].empty() && chunks[0].size() == 255, "it takes more than one tick: " + std::to_string(chunks[0].size()));
    for (const auto& c : chunks) CHECK(c.size() <= 255);
    CHECK(DecodeTurnPacket(1, chunks, back));
    CHECK(back.hashes == p.hashes);
    CHECK(back.commands == p.commands);

    CHECK_MSG(!DecodeTurnPacket(2, chunks, back), "the commands are not the sender's");
    CHECK(back.commands.empty() && back.hashes.empty());
    std::vector<std::vector<uint8_t>> broken = chunks;
    broken[1].pop_back();
    CHECK_MSG(!DecodeTurnPacket(1, broken, back), "a short chunk in the middle is not how it is cut");
    broken = chunks;
    broken.back().push_back(0);
    CHECK(!DecodeTurnPacket(1, broken, back));
    broken = {{1}, {}, {}, {}, {}, {}};
    CHECK(!DecodeTurnPacket(1, broken, back));
    broken = {{}, {2}, {}, {}, {}, {}};
    CHECK_MSG(!DecodeTurnPacket(1, broken, back), "bytes after an empty tick are not a packet");

    TurnPacket big;
    big.commands = {padded(1, 1000), padded(2, 1000)};
    CHECK_MSG(!EncodeTurnPacket(big, 6, chunks), "it does not fit a turn");
    CHECK_EQ(TurnCommandBytes(6), 6u * 255u - 64u);
    CHECK_EQ(TurnCommandBytes(1), 255u - 64u);
}

// ---- the match ----------------------------------------------------------------------------------------------------------------

void everyPeerCarriesOutTheSameTurnsAtTheSameTicks(int players, const char* profile) {
    Match match("same" + std::to_string(players), setupOf(players, profile));
    match.bot = movingBot;
    CHECK_MSG(match.runTo(600), "the match ran");
    std::vector<int> everyone;
    for (int i = 0; i < players; ++i) everyone.push_back(i);
    CHECK_MSG(match.firstDifference(everyone, 600) == ~uint64_t{0}, "the same state at every turn: first difference at " + std::to_string(match.firstDifference(everyone, 600)));
    CHECK(match.at(0).seen->hashes.size() >= 100);
    for (int i = 1; i < players; ++i) CHECK(match.executed(i, 600) == match.executed(0, 600));

    size_t commands = 0;
    std::set<uint64_t> turnsWith;
    for (const auto& [tick, c] : match.at(0).seen->executed) {
        if (tick >= 600) continue;
        ++commands;
        CHECK_MSG(tick % 6 == 0, "a command is carried out at the first tick of a turn");
        const auto& submitted = match.at(c.player).submitted;
        const auto found = submitted.find(c.sequence);
        CHECK(found != submitted.end());
        if (found != submitted.end()) {
            // Said in turn R, after the turns up to R + 2 had been said, so it goes with turn R + 3.
            const uint64_t turn = tick / 6;
            CHECK_MSG(turn == found->second + 3, "said in turn " + std::to_string(found->second) + ", carried out in turn " + std::to_string(turn));
        }
    }
    CHECK_MSG(commands >= static_cast<size_t>(players) * 8, "players issued orders: " + std::to_string(commands));
    CHECK_MSG(match.at(0).link->Link().droppedLoss + match.at(0).link->Link().droppedBurst > 0 || std::string(profile) == "lan", "the link lost something");
}

void testAWithheldPacketStallsTheOthersAtATurnAndNamesWhoHoldsIt() {
    Match match("hold", setupOf(3, "lan"));
    match.bot = movingBot;
    CHECK(match.runTo(60));
    CHECK_MSG(match.at(0).longestWait <= 2, "with nothing withheld nobody waits: " + std::to_string(match.at(0).longestWait));
    for (int i = 0; i < 3; ++i) match.at(2).cut->blocked.insert(match.at(i).cut->LocalAddress());
    for (int i = 0; i < 90; ++i) match.frame();
    CHECK_MSG(match.at(0).turns->Waiting().waiting && match.at(1).turns->Waiting().waiting, "the others are held");
    CHECK_EQ(match.at(0).turns->Waiting().missingSlots, 1u << 2);
    CHECK_MSG(match.at(0).host->Tick() % 6 == 0, "at a turn's first tick: " + std::to_string(match.at(0).host->Tick()));
    CHECK(match.at(0).turns->StatusLine().find("player 2") != std::string::npos);
    const uint64_t stuck = match.at(0).host->Tick();
    for (int i = 0; i < 30; ++i) match.frame();
    CHECK_MSG(match.at(0).host->Tick() == stuck, "the simulation stands while frames are drawn");
    CHECK(match.at(0).longestWait > 60);

    match.at(2).cut->blocked.clear();
    CHECK(match.runTo(600));
    CHECK(!match.at(0).turns->Waiting().waiting && match.at(0).turns->StatusLine().empty());
    CHECK(match.firstDifference({0, 1, 2}, 600) == ~uint64_t{0});
}

// Player 1 of two is not a TurnSession but the bare exchange, saying what it is told to, turn by turn.
struct RawPeer {
    Match& match;
    QueuedInputProvider sink;
    entt::registry registry;
    std::map<uint64_t, std::vector<uint8_t>> chunks;   // by tick
    std::unique_ptr<LockstepSession> raw;
    uint64_t tick{0};

    explicit RawPeer(Match& m) : match(m) {
        match.at(1).dead = true;
        LockstepConfig config;
        config.localSlot = 1;
        config.playerCount = 2;
        config.inputDelayTicks = 0;
        config.peers = {match.at(0).cut->LocalAddress(), match.at(1).cut->LocalAddress()};
        raw = std::make_unique<LockstepSession>(*match.at(1).cut, match.time, sink, config, [](uint64_t, const std::vector<std::vector<uint8_t>>&) { return Input::TickInput{}; });
        CHECK_MSG(raw->Valid(), raw->Problem());
    }
    void say(uint64_t turn, const TurnPacket& packet) {
        std::vector<std::vector<uint8_t>> cut;
        CHECK(EncodeTurnPacket(packet, 6, cut));
        for (size_t i = 0; i < cut.size(); ++i) chunks[turn * 6 + i] = cut[i];
    }
    void run(int frames) {
        for (int i = 0; i < frames; ++i) {
            while (raw->NextLocalTick() < match.at(0).host->Tick() + 30) {
                const auto found = chunks.find(raw->NextLocalTick());
                if (!raw->PushLocal(found == chunks.end() ? std::vector<uint8_t>{} : found->second)) break;
            }
            raw->Pump(tick);
            match.frame();
            raw->Pump(tick);
            while (tick < raw->ComposedThrough()) sink.BeginTick(registry, tick++);
        }
    }
};

void testWhatAPeerCannotSayIsNothingToEveryPeer() {
    Match match("rogue", setupOf(2, "lan"));
    RawPeer rogue(match);
    Command seed = MakeSeedCommand(12345);
    seed.player = 1;
    Command delay = MakeSessionCommand(SessionCommand::Delay, 1, 5);
    delay.point.x = 4;
    Command drop = MakeDropCommand(1, DropPolicy::Remove);
    drop.player = 1;
    TurnPacket packet;
    packet.commands = {seed, delay, drop, MakeSessionCommand(SessionCommand::Pause, 1, 9)};
    rogue.say(3, packet);
    for (size_t i = 0; i < 6; ++i) rogue.chunks[4 * 6 + i] = std::vector<uint8_t>(i == 0 ? 40 : 0, 0x5A);   // turn 4: junk
    rogue.run(200);
    CHECK_MSG(match.at(0).host->Tick() >= 120, "it ran on: " + std::to_string(match.at(0).host->Tick()));
    const TurnCounters& counters = match.at(0).turns->Counters();
    CHECK_EQ(counters.commandsForbidden, 3u);
    CHECK_EQ(counters.packetsMalformed, 1u);
    CHECK_EQ(match.at(0).turns->DelayTurns(), 2u);
    CHECK_MSG(match.at(0).seen->held.at(3 * 6 + 6), "what a player may say was carried out, so the rest was not dropped whole");
    CHECK(RandomService::Get(match.at(0).host->Registry()).RootSeed() != 12345ull);
    CHECK(!IsPlayerDropped(match.at(0).host->Registry(), 1));
    CHECK_MSG(counters.checksCompared == 0, "a peer that says no hash leaves every check open");
}

void testAPeerWhoseHashIsNotOursStopsTheMatch() {
    Match match("liar", setupOf(2, "lan"));
    RawPeer liar(match);
    TurnPacket packet;
    packet.hashes = {{10, 0x1234}};
    liar.say(14, packet);
    liar.run(200);
    const TurnDesync& desync = match.at(0).turns->Desync();
    CHECK(desync.found);
    CHECK_EQ(desync.turn, 10u);
    CHECK_EQ(desync.foundAtTurn, 14u);
    CHECK_EQ(match.at(0).host->Tick(), 84u);
    CHECK_MSG(desync.hashes.size() == 2 && desync.hashes[1] == 0x1234 && desync.hashes[0] == match.at(0).seen->hashes.at(60), "ours is the state at tick 60");
    CHECK_MSG(desync.dumpPath.empty(), "with no path there is no dump");
}

void testACommandTooBigForATurnIsRefusedAndAFullTurnSpills() {
    MatchSetup setup = setupOf(2, "perfect");
    setup.config.ticksPerTurn = 1;
    Match match("spill", setup);
    CHECK_MSG(!match.submit(0, padded(0, 300)), "300 units do not fit a turn of one tick");
    CHECK_EQ(match.at(0).turns->Counters().commandsRefused, 1u);
    CHECK_MSG(!match.submit(0, MakeDropCommand(1, DropPolicy::Remove)), "a player does not send a drop");
    CHECK_MSG(!match.submit(0, MakeSeedCommand(3)), "nor a seed");
    CHECK_MSG(!match.submit(1, MakeSessionCommand(SessionCommand::Delay, 1, 1)), "nor a joiner a delay");
    for (uint32_t i = 0; i < 6; ++i) CHECK(match.submit(0, padded(0, 100)));
    CHECK(match.runTo(60));
    std::vector<uint64_t> ticks;
    for (const auto& [tick, c] : match.at(1).seen->executed)
        if (c.player == 0 && c.units.size() == 100) ticks.push_back(tick);
    CHECK_EQ(ticks.size(), 6u);
    for (size_t i = 1; i < ticks.size(); ++i) CHECK_MSG(ticks[i] == ticks[i - 1] + 1, "one a turn, in order");
    CHECK(match.executed(0, 60) == match.executed(1, 60));

    // A turn of six ticks holds more, and what does not fit one is cut across its ticks and then spills into the next turns.
    Match six("spill6", setupOf(2, "wifi"));
    for (uint32_t i = 0; i < 30; ++i) CHECK(six.submit(1, padded(0, 100)));
    CHECK(six.runTo(120));
    size_t arrived = 0;
    std::set<uint64_t> turns;
    for (const auto& [tick, c] : six.at(0).seen->executed) {
        if (c.player != 1) continue;
        ++arrived;
        turns.insert(tick / 6);
        CHECK_EQ(c.units.size(), 100u);
    }
    CHECK_EQ(arrived, 30u);
    CHECK_MSG(turns.size() >= 2 && turns.size() <= 4, "over a few turns: " + std::to_string(turns.size()));
    CHECK(six.executed(0, 120) == six.executed(1, 120));
}

void testASessionWithSettingsThatCannotWorkSaysSo() {
    VirtualTime time;
    LoopbackNetwork network(time);
    LoopbackTransport& a = network.Open();
    LoopbackTransport& b = network.Open();
    const auto build = [&](const std::function<void(TurnConfig&)>& change) {
        TurnConfig config;
        config.link.peers = {a.LocalAddress(), b.LocalAddress()};
        change(config);
        return std::make_unique<TurnSession>(a, time, config);
    };
    CHECK(build([](TurnConfig&) {})->Valid());
    CHECK(!build([](TurnConfig& c) { c.ticksPerTurn = 0; })->Valid());
    CHECK(!build([](TurnConfig& c) { c.ticksPerTurn = 33; })->Valid());
    CHECK(!build([](TurnConfig& c) { c.delayTurns = 0; })->Valid());
    CHECK_MSG(!build([](TurnConfig& c) { c.ticksPerTurn = 6; c.delayTurns = 20; })->Valid(), "6 * 22 ticks would not fit the exchange's ring");
    CHECK(build([](TurnConfig& c) { c.ticksPerTurn = 6; c.delayTurns = 19; })->Valid());
    CHECK(!build([](TurnConfig& c) { c.link.playerCount = 1; })->Valid());
}

// ---- what the players agree on ------------------------------------------------------------------------------------------------

// The first turn start at or after `from` where `values` satisfies `want`, on peer 0; ~0 for none.
template <typename T>
uint64_t firstWhere(const std::map<uint64_t, T>& values, const std::function<bool(const T&)>& want) {
    for (const auto& [tick, value] : values)
        if (want(value)) return tick;
    return ~uint64_t{0};
}

void testPauseSpeedAndDelayTakeEffectAtTheSameTickOnEveryPeer() {
    Match match("agreed", setupOf(3, "wifi"));
    match.bot = movingBot;
    CHECK(match.runTo(60));
    CHECK(match.at(1).turns->Pause());
    CHECK(match.runTo(180));
    CHECK(match.at(2).turns->Resume());
    CHECK(match.runTo(240));
    CHECK(match.at(1).turns->SetSpeed(2.0f));
    CHECK(match.runTo(320));
    CHECK(match.at(0).turns->SetDelay(4));
    CHECK(match.runTo(720));
    CHECK(match.firstDifference({0, 1, 2}, 720) == ~uint64_t{0});

    const Seen& seen = *match.at(0).seen;
    const uint64_t held = firstWhere<bool>(seen.held, [](const bool& v) { return v; });
    CHECK_MSG(held != ~uint64_t{0} && held >= 60, "the match was paused: from tick " + std::to_string(held));
    uint64_t resumed = ~uint64_t{0};
    for (const auto& [tick, v] : seen.held)
        if (tick > held && !v) {
            resumed = tick;
            break;
        }
    CHECK_MSG(resumed != ~uint64_t{0} && resumed >= 180, "and let go: at tick " + std::to_string(resumed));
    for (int i = 1; i < 3; ++i) CHECK(match.at(i).seen->held == seen.held);

    const uint64_t fast = firstWhere<float>(seen.scale, [](const float& v) { return v == 2.0f; });
    CHECK_MSG(fast != ~uint64_t{0} && fast >= 240, "the speed changed: at tick " + std::to_string(fast));
    for (int i = 1; i < 3; ++i) CHECK(match.at(i).seen->scale == seen.scale);

    for (int i = 0; i < 3; ++i) CHECK_EQ(match.at(i).turns->DelayTurns(), 4u);
    // The orders said after the delay changed are carried out four turns after their own.
    size_t after = 0;
    for (const auto& [tick, c] : seen.executed) {
        if (tick < 420 || c.type != static_cast<uint8_t>(CommandType::Move)) continue;
        const uint64_t said = match.at(c.player).submitted.at(c.sequence);
        if (said < 420 / 6) continue;
        ++after;
        CHECK_EQ(tick / 6, said + 5);
    }
    CHECK(after > 0);
}

void testTheHostsSeedReachesEveryPlayer() {
    const auto draws = [](uint64_t seed, const char* name) {
        MatchSetup setup = setupOf(2, "wifi");
        setup.each = [seed](int slot, TurnConfig& c) {
            if (slot == 0) c.seed = seed;
            else c.seed = seed + 99;   // a joiner's is not the match's
        };
        Match match(name, setup);
        CHECK(match.runTo(60));
        CHECK(match.at(0).seen->draws == match.at(1).seen->draws);
        CHECK_EQ(RandomService::Get(match.at(1).host->Registry()).RootSeed(), seed);
        return match.at(0).seen->draws;
    };
    const auto one = draws(0xABCDEF0123456789ull, "seed1");
    const auto other = draws(42, "seed2");
    CHECK_MSG(one != other, "a different seed is a different match");
}

// The lone replay of peer 0's log: its turn-start hashes, and whether the log was reproduced.
struct Replayed {
    Seen seen;
    bool reproduced{false};
    uint64_t divergedAt{0};
    std::string why;
    std::unique_ptr<SimulationHost> host;
};

Replayed replayOf(Match& match, const CommandRecording& recording) {
    Replayed out;
    CommandSession replay;
    replay.StartReplay(recording);
    restProcess();
    out.host = makeHost(match.scene);
    auto layer = std::make_unique<MatchLayer>();
    layer->log = &replay;
    layer->ticksPerTurn = 6;
    layer->ids = &match.ids;
    std::shared_ptr<Seen> seen = layer->seen;
    out.host->PushLayer(std::move(layer));
    // A sixteenth of a tick's time a frame, so that no speed can make two ticks in one.
    while (out.host->Tick() < recording.ticks) out.host->RunFrame(out.host->Step() / 16.0f);
    replay.Finish(out.host->Registry());
    out.seen = *seen;
    out.reproduced = replay.Reproduced();
    out.divergedAt = replay.DivergedAt();
    out.why = replay.Why();
    return out;
}

void testTheMatchIsItsCommandLog() {
    MatchSetup setup = setupOf(3, "congested");
    setup.each = [](int slot, TurnConfig& c) {
        if (slot == 0) c.seed = 7;
    };
    Match match("log", setup);
    match.bot = movingBot;
    CHECK(match.runTo(60));
    CHECK(match.at(2).turns->Pause());
    CHECK(match.runTo(150));
    CHECK(match.at(1).turns->Resume());
    CHECK(match.at(1).turns->SetSpeed(4.0f));
    CHECK(match.runTo(600));
    match.at(0).log->Finish(match.at(0).host->Registry());
    const CommandRecording recording = match.at(0).log->Log();
    CHECK(recording.commands.size() > 10);

    const Replayed replay = replayOf(match, recording);
    CHECK_MSG(replay.reproduced, "the log plays the match: diverged at " + std::to_string(replay.divergedAt) + " " + replay.why);
    CHECK_MSG(replay.seen.held == match.at(0).seen->held, "with its pause");
    std::map<uint64_t, uint64_t> live;
    for (const auto& [tick, hash] : match.at(0).seen->hashes)
        if (tick < recording.ticks) live[tick] = hash;
    CHECK(replay.seen.hashes == live);

    // The control: one order lost from the log.
    CommandRecording broken = recording;
    for (auto& entry : broken.commands) {
        auto& commands = entry.commands;
        const auto found = std::find_if(commands.begin(), commands.end(), [](const Command& c) { return c.type == static_cast<uint8_t>(CommandType::Move); });
        if (found != commands.end()) {
            commands.erase(found);
            break;
        }
    }
    const Replayed parted = replayOf(match, broken);
    CHECK_MSG(!parted.reproduced, "a log with an order lost is told apart");
}

// ---- the exchange of hashes ---------------------------------------------------------------------------------------------------

std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

MatchSetup checking(int players, const char* name, uint32_t every) {
    MatchSetup setup = setupOf(players, "wifi");
    const fs::path dumps = fs::temp_directory_path() / (std::string("ss_hs16_dump_") + name);
    fs::remove_all(dumps);
    fs::create_directories(dumps);
    setup.config.checkTurns = every;
    setup.each = [dumps](int slot, TurnConfig& c) { c.desyncDumpPath = (dumps / ("player" + std::to_string(slot) + ".txt")).string(); };
    return setup;
}

void testPeersThatAgreeAreNotStopped() {
    Match match("agree", checking(3, "agree", 5));
    match.bot = movingBot;
    CHECK(match.runTo(600));
    for (int i = 0; i < 3; ++i) {
        CHECK_MSG(!match.at(i).turns->Desync().found, "nobody differs");
        CHECK(match.at(i).turns->Counters().checksCompared >= 15);
        CHECK_MSG(!fs::exists(match.at(i).turns->DumpPath()), "so nobody writes a dump");
    }
}

void testAStateThatDiffersStopsEveryPeerAtOneTurnAndSaysWhat() {
    Match match("differ", checking(3, "differ", 5));
    match.bot = movingBot;
    // Peer 1's world alone is changed by hand at tick 200.
    const Ids& ids = match.ids;
    match.at(1).layer->poke = [&ids](entt::registry& registry, uint64_t tick) {
        if (tick != 200) return;
        const entt::entity e = EntityIds::Find(registry, ids[0][0]);
        CHECK(e != entt::null);
        registry.get<TransformComponent>(e).position.y += 0.25f;
    };
    for (int i = 0; i < 2000; ++i) match.frame();
    for (int i = 0; i < 3; ++i) {
        const TurnDesync& desync = match.at(i).turns->Desync();
        CHECK_MSG(desync.found, "peer " + std::to_string(i) + " is told");
        CHECK_EQ(desync.turn, 35u);              // the first check after tick 200
        CHECK_EQ(desync.tick, 210u);
        CHECK_EQ(desync.foundAtTurn, 38u);       // said two turns later, and compared when it arrived
        CHECK_MSG(match.at(i).host->Tick() == 228, "stopped at tick " + std::to_string(match.at(i).host->Tick()));
        CHECK_EQ(desync.hashes.size(), 3u);
        if (desync.hashes.size() == 3) {
            CHECK(desync.hashes[0] == desync.hashes[2]);
            CHECK(desync.hashes[1] != desync.hashes[0]);
        }
        CHECK_MSG(match.at(i).turns->StatusLine().find("differ") != std::string::npos, match.at(i).turns->StatusLine());
    }
    // The dumps say what differs: the one unit that was moved, and the field.
    std::vector<std::string> dumps;
    for (int i = 0; i < 3; ++i) dumps.push_back(slurp(match.at(i).turns->Desync().dumpPath));
    std::string error;
    const std::optional<StateHash::StateBreakdown> a = StateHash::ParseDump(dumps[0], &error);
    const std::optional<StateHash::StateBreakdown> b = StateHash::ParseDump(dumps[1], &error);
    const std::optional<StateHash::StateBreakdown> c = StateHash::ParseDump(dumps[2], &error);
    CHECK_MSG(a && b && c, error);
    if (a && b && c) {
        CHECK(a->total == match.at(0).turns->Desync().hashes[0] && b->total == match.at(0).turns->Desync().hashes[1]);
        CHECK(!StateHash::FirstDivergence(*a, *c));
        const std::string words = StateHash::DescribeDivergence(*a, *b);
        CHECK_MSG(words.find("Transform.position.y") != std::string::npos && words.find("Unit 0.0") != std::string::npos, words);
    }
    // And it stays stopped.
    const uint64_t at = match.at(0).host->Tick();
    for (int i = 0; i < 200; ++i) match.frame();
    CHECK_EQ(match.at(0).host->Tick(), at);
}

void testWithoutTheExchangeNothingStopsADifference() {
    Match match("unchecked", checking(3, "unchecked", 0));
    match.bot = movingBot;
    const Ids& ids = match.ids;
    match.at(1).layer->poke = [&ids](entt::registry& registry, uint64_t tick) {
        if (tick == 200) registry.get<TransformComponent>(EntityIds::Find(registry, ids[0][0])).position.y += 0.25f;
    };
    CHECK(match.runTo(400));
    CHECK(!match.at(0).turns->Desync().found);
    CHECK_MSG(match.firstDifference({0, 1}, 400) == 204, "the peers differ from the turn after the change: " + std::to_string(match.firstDifference({0, 1}, 400)));
}

// ---- a player who goes silent --------------------------------------------------------------------------------------------------

glm::vec3 positionOf(Match& match, int slot, EntityIds::Id id) {
    entt::registry& registry = match.at(slot).host->Registry();
    const entt::entity e = EntityIds::Find(registry, id);
    return e == entt::null ? glm::vec3(0.0f) : registry.get<TransformComponent>(e).position;
}

struct Dropped {
    uint64_t hash{0};
    glm::vec3 unit{0.0f};
    Seen seen;
};

Dropped aSilentPlayerIsDroppedByItsTime(DropPolicy policy, const char* name) {
    MatchSetup setup = setupOf(3, "wifi");
    setup.config.dropAfterMicros = 500000;
    setup.config.dropPolicy = policy;
    Match match(name, setup);
    match.bot = movingBot;
    CHECK(match.runTo(180));
    match.at(2).dead = true;
    for (int i = 0; i < 3; ++i) match.at(2).cut->blocked.insert(match.at(i).cut->LocalAddress());
    CHECK_MSG(match.runTo(720, 2000), "the others go on");
    CHECK_MSG(match.firstDifference({0, 1}, 720) == ~uint64_t{0}, "alike after the drop: " + std::to_string(match.firstDifference({0, 1}, 720)));
    CHECK(match.executed(0, 720) == match.executed(1, 720));

    Dropped out;
    for (int i = 0; i < 2; ++i) {
        CHECK_MSG(IsPlayerDropped(match.at(i).host->Registry(), 2), "it is in the state");
        CHECK(IsPlayerAi(match.at(i).host->Registry(), 2) == (policy == DropPolicy::Ai));
    }
    size_t drops = 0;
    for (const auto& [tick, c] : match.at(0).seen->executed) {
        if (tick >= 720 || c.type != static_cast<uint8_t>(SessionCommand::Drop)) continue;
        ++drops;
        CHECK_EQ(c.point.x, 2);
        CHECK(c.point.y == static_cast<int32_t>(policy));
        CHECK_MSG(tick % 6 == 0 && tick > 150, "at a turn's first tick, after it went quiet: " + std::to_string(tick));
    }
    CHECK_EQ(drops, 1u);
    CHECK_MSG(match.at(0).turns->Link().DroppedFrom(2).has_value() && !match.at(0).turns->Waiting().waiting, "nothing is awaited from it");
    CHECK_MSG(match.at(0).longestWait >= 20 && match.at(0).longestWait < 80, "they waited for about the time allowed: " + std::to_string(match.at(0).longestWait) + " frames");

    // The match, drop included, is its command log.
    match.at(0).log->Finish(match.at(0).host->Registry());
    const Replayed replay = replayOf(match, match.at(0).log->Log());
    CHECK_MSG(replay.reproduced, "diverged at " + std::to_string(replay.divergedAt) + " " + replay.why);
    CHECK(IsPlayerDropped(replay.host->Registry(), 2));

    out.hash = match.at(0).seen->hashes.at(714);
    out.unit = positionOf(match, 0, match.ids[2][0]);
    return out;
}

void testTheHostCanDropAPlayerAndTheDroppedOneIsTold() {
    Match match("told", setupOf(3, "wifi"));
    match.bot = movingBot;
    CHECK(match.runTo(120));
    CHECK_MSG(!match.at(1).turns->RequestDrop(2, DropPolicy::Remove), "only the host drops");
    CHECK(match.at(0).turns->RequestDrop(2, DropPolicy::Remove));
    CHECK(match.runTo(120, 10));
    for (int i = 0; i < 400 && !match.at(2).turns->Removed(); ++i) match.frame();
    CHECK(match.at(2).turns->Removed());
    CHECK_MSG(match.at(2).turns->StatusLine().find("removed") != std::string::npos, match.at(2).turns->StatusLine());
    // From the moment it is told, it runs no tick.
    const uint64_t stopped = match.at(2).host->Tick();
    for (int i = 0; i < 400; ++i) match.frame();
    CHECK_EQ(match.at(2).host->Tick(), stopped);
    CHECK(match.at(0).host->Tick() > stopped + 200);
    CHECK_MSG(match.firstDifference({0, 1}, 480) == ~uint64_t{0}, "alike after the drop");
    const std::optional<uint64_t> cut = match.at(0).turns->Link().DroppedFrom(2);
    CHECK(cut.has_value());
    CHECK_MSG(match.firstDifference({0, 2}, std::min(stopped, cut.value_or(0))) == ~uint64_t{0}, "the removed one was alike up to the cut");
}

void testNoPlayerIsDroppedUnlessSilentForTheTimeAllowed() {
    // No time allowed set: the others stand and wait.
    {
        Match match("noauto", setupOf(3, "lan"));
        match.bot = movingBot;
        CHECK(match.runTo(120));
        match.at(2).dead = true;
        for (int i = 0; i < 300; ++i) match.frame();
        CHECK(match.at(0).host->Tick() < 200 && match.at(0).turns->Waiting().waiting);
        CHECK(!match.at(0).turns->Link().DroppedFrom(2));
    }
    // A player who is quiet for less than the time allowed, and a slow one whose packets still come, stay.
    {
        MatchSetup setup = setupOf(3, "lan");
        setup.config.dropAfterMicros = 500000;
        Match match("brief", setup);
        match.bot = movingBot;
        CHECK(match.runTo(120));
        for (int i = 0; i < 3; ++i) match.at(2).cut->blocked.insert(match.at(i).cut->LocalAddress());
        for (int i = 0; i < 20; ++i) match.frame();   // 340 ms
        match.at(2).cut->blocked.clear();
        CHECK(match.runTo(300));
        for (int i = 0; i < 1000; ++i) {
            if (i % 8 == 0) match.frame();             // nobody runs for 136 ms at a time
            else {
                match.time.Advance(17000);
                for (auto& p : match.peers) p->link->Pump();
            }
        }
        CHECK(!match.at(0).turns->Link().DroppedFrom(2) && !match.at(0).turns->Link().DroppedFrom(1));
        CHECK(!IsPlayerDropped(match.at(0).host->Registry(), 2));
        CHECK(match.firstDifference({0, 1, 2}, 300) == ~uint64_t{0});
    }
}

// A second player who goes quiet while the run already stands on the first: it may have said everything the run waits for, so it is not missing, and
// yet the first one's drop cannot be agreed without it. It is dropped too, by itself.
void testASecondPlayerWhoGoesQuietIsDroppedByItself() {
    for (const int later : {8, 15, 30}) {
        MatchSetup setup = setupOf(3, "lan");
        setup.config.dropAfterMicros = 500000;
        Match match("twoquiet" + std::to_string(later), setup);
        match.bot = movingBot;
        CHECK(match.runTo(120));
        match.at(2).dead = true;
        for (int i = 0; i < later; ++i) match.frame();
        match.at(1).dead = true;
        for (int i = 0; i < 600; ++i) match.frame();
        const std::string name = std::to_string(later) + " frames apart";
        CHECK_MSG(match.at(0).turns->Link().DroppedFrom(1).has_value() && match.at(0).turns->Link().DroppedFrom(2).has_value(), name);
        CHECK_MSG(match.at(0).host->Tick() > 400, name + ": the host is at tick " + std::to_string(match.at(0).host->Tick()) + ", " + match.at(0).turns->StatusLine());
    }
}

// ---- what is agreed before the start ------------------------------------------------------------------------------------------

SessionTerms someTerms() {
    TurnConfig config;
    return TermsOf(config, "assets/scenes/a.scene", 111, 222);
}

void testTheTermsOfASessionAreOneNumberOfEveryOne() {
    const SessionTerms terms = someTerms();
    CHECK(terms.engine == EngineVersion());
    CHECK_MSG(EngineVersion().find('.') != std::string::npos, EngineVersion());
    CHECK_EQ(terms.ticksPerTurn, 6u);
    CHECK_EQ(terms.delayTurns, 2u);
    CHECK_EQ(terms.checkTurns, 10u);
    CHECK_EQ(terms.Hash(), someTerms().Hash());
    TurnConfig changed;
    changed.ticksPerTurn = 3;
    changed.delayTurns = 4;
    changed.checkTurns = 7;
    changed.dropPolicy = DropPolicy::Ai;
    const SessionTerms from = TermsOf(changed, "s", 1, 2);
    CHECK(from.ticksPerTurn == 3 && from.delayTurns == 4 && from.checkTurns == 7 && from.dropPolicy == DropPolicy::Ai);
    CHECK(from.scene == "s" && from.sceneHash == 1 && from.settings == 2);
    std::set<uint64_t> numbers{terms.Hash()};
    const std::vector<std::function<void(SessionTerms&)>> changes = {
        [](SessionTerms& t) { t.scene += "x"; },
        [](SessionTerms& t) { t.sceneHash += 1; },
        [](SessionTerms& t) { t.engine = "14.18"; },
        [](SessionTerms& t) { t.settings += 1; },
        [](SessionTerms& t) { t.ticksPerTurn += 1; },
        [](SessionTerms& t) { t.delayTurns += 1; },
        [](SessionTerms& t) { t.checkTurns = 0; },
        [](SessionTerms& t) { t.dropPolicy = DropPolicy::Ai; },
    };
    for (const auto& change : changes) {
        SessionTerms other = terms;
        change(other);
        CHECK_MSG(numbers.insert(other.Hash()).second, "a different term is a different number");
    }
}

void testASceneFileIsHashedByWhatItHolds() {
    const fs::path root = scratch("hashfile");
    const fs::path a = root / "a.scene";
    const fs::path b = root / "b.scene";
    {
        std::ofstream(a, std::ios::binary) << "one";
        std::ofstream(b, std::ios::binary) << "one";
    }
    const std::optional<uint64_t> first = HashFile(a.string());
    CHECK(first.has_value());
    CHECK(HashFile(b.string()) == first);
    std::ofstream(b, std::ios::binary) << "onE";
    CHECK(HashFile(b.string()) != first);
    CHECK(!HashFile((root / "none.scene").string()).has_value());
    std::ofstream(root / "empty", std::ios::binary);
    CHECK(HashFile((root / "empty").string()).has_value());
    fs::remove_all(root);
}

// The terms' number is what the handshake compares: the same is let in, another is turned away.
void testAJoinerWithOtherTermsIsTurnedAway() {
    VirtualTime time;
    LoopbackNetwork network(time);
    LoopbackTransport& hostEnd = network.Open();
    LoopbackTransport& goodEnd = network.Open();
    LoopbackTransport& badEnd = network.Open();
    SessionTerms terms = someTerms();
    SessionTerms other = terms;
    other.settings += 1;

    HandshakeConfig hosting;
    hosting.playerCount = 2;
    hosting.worldHash = terms.Hash();
    HandshakeConfig joining = hosting;
    HandshakeConfig wrong = hosting;
    wrong.worldHash = other.Hash();
    HandshakeHost host(hostEnd, time, hosting);
    HandshakeClient bad(badEnd, time, hostEnd.LocalAddress(), wrong);
    HandshakeClient good(goodEnd, time, hostEnd.LocalAddress(), joining);
    for (int i = 0; i < 4000 && (good.State() == HandshakeState::Running || host.State() == HandshakeState::Running || bad.State() == HandshakeState::Running); ++i) {
        time.Advance(1000);
        host.Step();
        bad.Step();
        good.Step();
    }
    CHECK(host.State() == HandshakeState::Done);
    CHECK(good.State() == HandshakeState::Done);
    CHECK_MSG(bad.State() == HandshakeState::Failed && bad.Failure().find("world") != std::string::npos, bad.Failure());
    CHECK(host.Rejected() >= 1);

    // What the handshake said is what a session is built from.
    TurnConfig config;
    config.link.localSlot = good.Result().slot;
    config.link.playerCount = good.Result().playerCount;
    config.link.startTick = good.Result().startTick;
    config.link.peers = good.Result().peers;
    TurnSession session(goodEnd, time, config);
    CHECK_MSG(session.Valid(), session.Problem());
}

// ---- the long run -------------------------------------------------------------------------------------------------------------

void fourPeersOverTheWorstLinkStayOneForTenThousandTicks() {
    MatchSetup setup = setupOf(4, "hostile");
    setup.config.checkTurns = 10;
    setup.each = [](int slot, TurnConfig& c) {
        if (slot == 0) c.seed = 99;
    };
    Match match("long", setup);
    match.bot = movingBot;
    CHECK(match.runTo(10000, 400000));
    CHECK_MSG(match.firstDifference({0, 1, 2, 3}, 10000) == ~uint64_t{0}, "first difference at " + std::to_string(match.firstDifference({0, 1, 2, 3}, 10000)));
    CHECK(match.at(0).seen->hashes.size() >= 10000 / 6);
    for (int i = 0; i < 4; ++i) {
        CHECK(match.executed(i, 10000) == match.executed(0, 10000));
        CHECK(!match.at(i).turns->Desync().found);
        CHECK_MSG(match.at(i).turns->Counters().checksCompared >= 160, std::to_string(match.at(i).turns->Counters().checksCompared));
    }
    CHECK(match.at(0).seen->executed.size() > 1000);
    CHECK(match.at(0).link->Link().droppedLoss + match.at(0).link->Link().droppedBurst > 100);
    std::printf("[long] 4 peers, hostile: %llu frames for 10000 ticks, longest wait %llu frames\n", static_cast<unsigned long long>(match.frames),
                static_cast<unsigned long long>(match.at(0).longestWait));
}

void runTests() {
    aSilentPlayerIsDroppedForEveryoneAtOneTick(1);
    aSilentPlayerIsDroppedForEveryoneAtOneTick(0);
    testOnlyTheHostDropsAndNeverItself();
    testADroppedPlayerWhoIsStillThereIsTold();
    testAPlayerWhoNeverSaidAnythingIsDroppedFromTheStart();
    testASecondSilentPlayerIsDroppedWhileTheFirstDropIsRunning();
    testTheCutComesDownWhenItsOnlyHolderGoes();
    testASyncPacketCarriesWhatIsBeingDroppedAndHasOneEncoding();
    testTheSessionCommandsAreTheirOwnTypesAndLeaveTheRestAlone();
    testPauseIsAWorldHoldAndSpeedIsTheDial();
    testTheSeedComesFromTheHostWhole();
    testADroppedPlayerIsInTheHashedStateWithItsPolicy();
    testATurnPacketIsCutIntoTheTicksOfItsTurn();
    everyPeerCarriesOutTheSameTurnsAtTheSameTicks(2, "wifi");
    everyPeerCarriesOutTheSameTurnsAtTheSameTicks(3, "congested");
    everyPeerCarriesOutTheSameTurnsAtTheSameTicks(4, "hostile");
    testAWithheldPacketStallsTheOthersAtATurnAndNamesWhoHoldsIt();
    testWhatAPeerCannotSayIsNothingToEveryPeer();
    testACommandTooBigForATurnIsRefusedAndAFullTurnSpills();
    testASessionWithSettingsThatCannotWorkSaysSo();
    testPauseSpeedAndDelayTakeEffectAtTheSameTickOnEveryPeer();
    testTheHostsSeedReachesEveryPlayer();
    testTheMatchIsItsCommandLog();
    testPeersThatAgreeAreNotStopped();
    testAStateThatDiffersStopsEveryPeerAtOneTurnAndSaysWhat();
    testWithoutTheExchangeNothingStopsADifference();
    testAPeerWhoseHashIsNotOursStopsTheMatch();
    const Dropped removed = aSilentPlayerIsDroppedByItsTime(DropPolicy::Remove, "drop_remove");
    const Dropped ai = aSilentPlayerIsDroppedByItsTime(DropPolicy::Ai, "drop_ai");
    CHECK_MSG(removed.hash != ai.hash, "the policy is part of the state");
    CHECK_MSG(ai.unit != removed.unit, "and the game played the units of a player left to it");
    testTheHostCanDropAPlayerAndTheDroppedOneIsTold();
    testNoPlayerIsDroppedUnlessSilentForTheTimeAllowed();
    testASecondPlayerWhoGoesQuietIsDroppedByItself();
    testTheTermsOfASessionAreOneNumberOfEveryOne();
    testASceneFileIsHashedByWhatItHolds();
    testAJoinerWithOtherTermsIsTurnedAway();
    fourPeersOverTheWorstLinkStayOneForTenThousandTicks();
}

TEST_MAIN("test_turnsession", 4000)
