// The end-to-end proof of the network layer (S26, round 3, step 6): real SimulationHosts of MainScene, each its own world in one process, fed by the lockstep session over a bad link, whose hash after EVERY
// tick must be the other peers' and the hash of one lone host handed what the oracle says each tick must have been handed.
//
// WHAT IS REAL. Every peer is a SimulationHost (the headless run's own host: the registry, the driver, the twenty steps of the tick) with a QueuedInputProvider installed through
// RecordingSession::SetInputProvider and a LockstepSession over its own endpoint of a loopback network, behind its own LinkSimulator, behind its own TransportDemux. The peers find one another
// the way a game would: the host (slot 0) and its joiners run the HANDSHAKE over the reliable channel on that same bad link, which hands each of them its slot, the table, the agreed start tick
// and the instant to begin on its own clock, and the hash of the world each loaded is checked before anything runs. Then N ticks, the peers taking turns by FRAME (option B of the card, settled in
// round 1: Input is process-global and a fed tick reads only what it was handed), each at its own frame rate and on a clock of its own.
//
// WHAT IS HELD, and against what.
//  1. Every peer's hash at every tick equals every other peer's.
//  2. And equals the trail of ONE lone host handed, from a queue filled in advance, exactly the inputs the players sent (the ORACLE: it shares no code with the session, the link or the handshake).
//     That is "the network delivered what was sent, and nothing else, and the world is the world": a tick that ran with a missing, a substituted or a late input is another hash.
//  3. THE NEGATIVE CONTROL: one input of one player damaged on the way into one peer. That peer's trail is the pristine one up to the tick before and differs AT that tick, the first mismatch is that tick
//     and no later, and each peer's trail is the oracle's for the inputs it was handed. A proof that cannot fail proves nothing.
//  4. The same peers over REAL UDP in one process (two sockets on 127.0.0.1, a wall clock, bounded waits), which is the one place the handshake, the demux, the session and two hosts meet a real socket.
//
// WHAT IS NOT HELD. A parented collider (H1) and a hash taken after a frame instead of inside a tick (H3) are not lockstep-safe (core/net/LockstepSession.hpp); MainScene has no parented collider and
// this suite compares only hashes taken inside ticks. Nothing here is about rollback, prediction, replication or NAT, and nothing here has run on arm64 or on MSVC: the pinned trail below is x64
// under GCC and Clang, and the handoff asks the owner's other machines for the same digest or the first tick that differs.

#include "TestHarness.hpp"
#include "NetPeer.hpp"

#include "core/Application.hpp"
#include "core/GameRuntime.hpp"
#include "core/NavGrid.hpp"
#include "core/NavSystem.hpp"
#include "core/Input.hpp"
#include "core/InputRecording.hpp"
#include "core/LaunchOptions.hpp"
#include "core/RecordingSession.hpp"
#include "core/SimulationHost.hpp"
#include "core/net/Handshake.hpp"
#include "core/net/LinkSimulator.hpp"
#include "core/net/LockstepSession.hpp"
#include "core/net/LoopbackTransport.hpp"
#include "core/net/TransportDemux.hpp"
#include "core/net/UdpTransport.hpp"
#include "core/net/WallTime.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace Supersonic;
using namespace Supersonic::Net;

namespace {

constexpr const char* kMainScene = "assets/scenes/MainScene.scene";
constexpr uint64_t kTickMicros = 16667;   // 1/60 s

// The devices at rest, with nothing bound and nothing latched: the process's input is shared by every host, and a case that leaves a quit or a latch set starts the next one in another world.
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

LaunchOptions hostOptions() {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = kMainScene;
    options.maxFrames = 1000000;
    options.fixedDelta = 1.0f / 60.0f;
    return options;
}

class OffsetTime final : public NetTimeSource {
public:
    OffsetTime(const NetTimeSource& base, uint64_t offset) : m_base(base), m_offset(offset) {}
    uint64_t NowMicros() const override { return m_base.NowMicros() + m_offset; }

private:
    const NetTimeSource& m_base;
    uint64_t m_offset;
};

constexpr uint64_t kSixHours = 21600000000ull;

// FNV-1a over the hashes of a trail, for one number a line can print and a golden can pin.
uint64_t digest(const NetPeer::Trail& trail, size_t from, size_t count) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (size_t i = from; i < from + count && i < trail.size(); ++i) {
        for (unsigned b = 0; b < 8; ++b) {
            h ^= (trail[i].second >> (8 * b)) & 0xFF;
            h *= 0x100000001B3ull;
        }
    }
    return h;
}

std::string hex16(uint64_t v) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%016llx", static_cast<unsigned long long>(v));
    return buffer;
}

// The tick of the first difference between two trails over [from, from + count) of their entries, by index; ~0 when none. A missing entry on either side is a difference.
constexpr uint64_t kNoDifference = ~uint64_t(0);
uint64_t firstDifference(const NetPeer::Trail& a, const NetPeer::Trail& b, size_t from, size_t count) {
    for (size_t i = from; i < from + count; ++i) {
        if (i >= a.size() || i >= b.size()) return i < a.size() ? a[i].first : (i < b.size() ? b[i].first : uint64_t(i));
        if (a[i].first != b[i].first || a[i].second != b[i].second) return a[i].first != b[i].first ? std::min(a[i].first, b[i].first) : a[i].first;
    }
    return kNoDifference;
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// THE ORACLE: one lone host handed what the players sent
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

struct OracleSetup {
    unsigned players{2};
    uint64_t start{0};                  // the agreed start tick: the ticks before it are fed nothing
    uint64_t ticks{300};
    std::vector<uint32_t> delays;       // per slot: the ticks of neutral input that player begins with
    int damageSlot{-1};                 // >= 0: this player's byte is flipped at damageTick in what the lone host is fed
    uint64_t damageTick{0};
    // The case's own world and layers, as ClusterSetup's (the lone host is machine 0).
    std::function<void(unsigned, SimulationHost&)> prepare;
    std::function<void(unsigned, SimulationHost&)> layers;
};

// The payload of `slot` for `tick`: empty (neutral) in the lead-in, else the bot's byte. The session's neutral ticks are empty payloads, and the oracle says the same without reading the session.
std::vector<uint8_t> sentPayload(const OracleSetup& o, uint8_t slot, uint64_t tick) {
    if (tick < o.start + o.delays[slot]) return {};
    uint8_t byte = NetPeer::BotByte(slot, tick);
    if (o.damageSlot == slot && tick == o.damageTick) byte ^= 0x40;
    return {byte};
}

NetPeer::Trail oracleTrail(const OracleSetup& o) {
    restProcess();
    const GameManifest manifest;
    SimulationHost host(hostOptions(), &manifest);
    auto queue = std::make_unique<QueuedInputProvider>();
    QueuedInputProvider* const raw = queue.get();
    CHECK_MSG(host.Session().SetInputProvider(std::move(queue)), "a plain host takes a queue");
    if (o.prepare) o.prepare(0, host);
    for (uint64_t tick = 0; tick < o.start + o.ticks; ++tick) {
        std::vector<std::vector<uint8_t>> payloads;
        if (tick >= o.start) {
            for (unsigned slot = 0; slot < o.players; ++slot) payloads.push_back(sentPayload(o, static_cast<uint8_t>(slot), tick));
        }
        CHECK_MSG(raw->Push(tick, NetPeer::Compose(tick, payloads)), "a tick is queued");
    }
    auto trail = std::make_shared<NetPeer::Trail>();
    if (o.layers) o.layers(0, host);
    host.PushLayer(std::make_unique<NetPeer::MoverLayer>(o.players, trail));
    for (uint64_t frame = 0; frame < o.start + o.ticks; ++frame) host.RunFrame(host.Step());
    CHECK_EQ(host.Tick(), o.start + o.ticks);
    return *trail;
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// THE PEERS: real hosts over a loopback network on a virtual clock
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

struct Machine {
    std::unique_ptr<SimulationHost> host;   // first: destroyed last
    QueuedInputProvider* queue{nullptr};
    LoopbackTransport* end{nullptr};
    std::unique_ptr<LinkSimulator> link;
    std::unique_ptr<OffsetTime> clock;
    std::unique_ptr<TransportDemux> demux;
    std::unique_ptr<HandshakeHost> hsHost;
    std::unique_ptr<HandshakeClient> hsClient;
    std::unique_ptr<LockstepSession> session;
    std::shared_ptr<NetPeer::Trail> trail{std::make_shared<NetPeer::Trail>()};
    uint64_t offset{0};
    uint64_t period{kTickMicros};
    uint64_t nextFrame{0};
    uint64_t lastFrame{0};
    bool begun{false};
    uint64_t framesRun{0};

    HandshakeState handshake() const { return hsHost ? hsHost->State() : hsClient->State(); }
    const HandshakeResult& result() const { return hsHost ? hsHost->Result() : hsClient->Result(); }
    const std::string& failure() const { return hsHost ? hsHost->Failure() : hsClient->Failure(); }
    void stepHandshake() {
        if (hsHost) hsHost->Step();
        else hsClient->Step();
    }
};

struct ClusterSetup {
    std::string preset{"perfect"};
    unsigned players{2};
    uint64_t ticks{300};
    std::vector<uint64_t> warmups;        // per machine: the plain ticks it ran before the handshake (default: all the same, `warmup`)
    uint64_t warmup{0};
    std::vector<uint64_t> periods;        // per machine: microseconds between frames
    std::vector<uint64_t> clockOffsets;   // per machine: its clock ahead of the network's
    int damageSlot{-1};                   // machine 1 is handed this player's byte flipped at damageTick
    uint64_t damageTick{0};
    uint32_t forceDelay{0};               // 0: each machine's own SuggestInputDelay of the round trip it measured; else every machine's local input delay in ticks
    uint64_t ackMicros{0};                // 0: the session's own defaults; else the interval of an advanced ack and of a sync, which a case makes long so that the local stream fills
    uint64_t syncMicros{0};
    uint64_t seed{0x7E570000ull};
    // A world of the case's own on top of MainScene (a terrain, a grid): `prepare` runs on each machine's host as soon as it is made, before the warm-up and the handshake, so that the hash it offers
    // covers it; `layers` runs before the mover (which hashes) is pushed, so that what a layer writes in a tick is in that tick's hash.
    std::function<void(unsigned machine, SimulationHost&)> prepare;
    std::function<void(unsigned machine, SimulationHost&)> layers;
    // Not empty: machine 0 records its run (--record) to this file and writes it when the run is over.
    std::string recordFile;
};

struct ClusterResult {
    bool handshakeDone{false};
    bool finished{false};
    std::string failure;
    uint64_t start{0};
    std::vector<uint8_t> slotOf;                // per machine
    std::vector<uint32_t> delayOfSlot;
    std::vector<NetPeer::Trail> trails;         // per machine
    std::vector<StallReport> stalls;
    std::vector<LockstepCounters> counters;
    std::vector<uint64_t> framesRun;
    std::vector<LinkCounters> links;            // per machine, what its LinkSimulator did (empty where the machine has none)
    uint64_t endedAtMicros{0};
};

// The machines go out in the reverse of the order they were made: the host that loaded the plugin (if one is beside the binary) goes last.
struct Machines {
    std::vector<std::unique_ptr<Machine>> list;
    ~Machines() {
        while (!list.empty()) list.pop_back();
    }
};

ClusterResult runCluster(const ClusterSetup& setup) {
    restProcess();
    ClusterResult r;
    VirtualTime time;
    LoopbackNetwork net(time);
    LinkProfile profile;
    CHECK_MSG(LinkProfile::Named(setup.preset, profile), "the preset exists: " + setup.preset);
    const GameManifest manifest;
    Machines machines;
    for (unsigned i = 0; i < setup.players; ++i) {
        auto m = std::make_unique<Machine>();
        LaunchOptions options = hostOptions();
        if (i == 0) options.recordPath = setup.recordFile;
        m->host = std::make_unique<SimulationHost>(options, &manifest);
        auto queue = std::make_unique<QueuedInputProvider>();
        m->queue = queue.get();
        CHECK_MSG(m->host->Session().SetRecordableInputProvider(std::move(queue)), "a host takes a queue, plain or recording");
        if (setup.prepare) setup.prepare(i, *m->host);
        m->end = &net.Open();
        m->link = std::make_unique<LinkSimulator>(*m->end, time, profile, setup.seed + i);
        m->offset = i < setup.clockOffsets.size() ? setup.clockOffsets[i] : 0;
        m->clock = std::make_unique<OffsetTime>(time, m->offset);
        m->demux = std::make_unique<TransportDemux>(*m->link);
        m->period = i < setup.periods.size() ? setup.periods[i] : kTickMicros;
        machines.list.push_back(std::move(m));
    }
    // The ticks every host ran before the match: fed nothing, so the worlds agree, and the hash of the world at that moment is what each offers the handshake.
    std::vector<uint64_t> worldHash;
    for (unsigned i = 0; i < setup.players; ++i) {
        Machine& m = *machines.list[i];
        const uint64_t warm = i < setup.warmups.size() ? setup.warmups[i] : setup.warmup;
        for (uint64_t t = 0; t < warm; ++t) CHECK(m.queue->Push(t, Input::TickInput{}));
        for (uint64_t t = 0; t < warm; ++t) m.host->RunFrame(m.host->Step());
        CHECK_EQ(m.host->Tick(), warm);
        worldHash.push_back(m.host->Hash());
    }

    // THE HANDSHAKE, over the bad link: the host is machine 0 and the others dial it, one by one, twenty milliseconds apart.
    HandshakeConfig common;
    common.playerCount = static_cast<uint8_t>(setup.players);
    {
        Machine& h = *machines.list[0];
        HandshakeConfig c = common;
        c.worldHash = worldHash[0];
        c.startTick = h.host->Tick();
        h.hsHost = std::make_unique<HandshakeHost>(h.demux->Control(), *h.clock, c);
    }
    unsigned added = 1;
    auto addJoiner = [&] {
        Machine& m = *machines.list[added];
        HandshakeConfig c = common;
        c.worldHash = worldHash[added];
        c.timeoutMicros = 60000000;
        m.hsClient = std::make_unique<HandshakeClient>(m.demux->Control(), *m.clock, machines.list[0]->end->LocalAddress(), c);
        ++added;
    };
    auto allDone = [&] {
        for (const auto& m : machines.list)
            if (m->hsHost == nullptr && m->hsClient == nullptr) return false;
        for (const auto& m : machines.list)
            if (m->handshake() != HandshakeState::Done) return false;
        return true;
    };
    uint64_t steps = 0;
    while (time.NowMicros() < 120000000) {
        time.Advance(1000);
        ++steps;
        for (auto& m : machines.list) m->link->Pump();
        if (added < setup.players && steps % 20 == 0) addJoiner();
        for (auto& m : machines.list)
            if (m->hsHost || m->hsClient) m->stepHandshake();
        bool failed = false;
        for (auto& m : machines.list) {
            if ((m->hsHost || m->hsClient) && m->handshake() == HandshakeState::Failed) {
                failed = true;
                r.failure = m->failure();
            }
        }
        if (failed || allDone()) break;
    }
    if (!r.failure.empty() || !allDone()) {
        if (r.failure.empty()) r.failure = "the handshake did not finish within 120 s of virtual time";
        return r;
    }
    r.handshakeDone = true;
    r.start = machines.list[0]->result().startTick;

    // THE SESSIONS, from what the handshake handed each machine, with the input delay each measured for itself.
    r.slotOf.resize(setup.players);
    r.delayOfSlot.assign(setup.players, 0);
    for (unsigned i = 0; i < setup.players; ++i) {
        Machine& m = *machines.list[i];
        const HandshakeResult& hr = m.result();
        r.slotOf[i] = hr.slot;
        LockstepConfig config;
        config.localSlot = hr.slot;
        config.playerCount = hr.playerCount;
        config.startTick = hr.startTick;
        config.inputDelayTicks = setup.forceDelay != 0 ? setup.forceDelay : SuggestInputDelay(hr.rttMicros, hr.jitterMicros, kTickMicros);
        config.peers = hr.peers;
        if (setup.ackMicros != 0) config.ackMicros = setup.ackMicros;
        if (setup.syncMicros != 0) config.syncMicros = setup.syncMicros;
        r.delayOfSlot[hr.slot] = config.inputDelayTicks;
        LockstepSession::ComposeFn compose = NetPeer::Compose;
        if (setup.damageSlot >= 0 && i == 1) compose = NetPeer::DamagedCompose(static_cast<uint8_t>(setup.damageSlot), setup.damageTick);
        m.session = std::make_unique<LockstepSession>(m.demux->Game(), *m.clock, *m.queue, config, compose);
        CHECK_MSG(m.session->Valid(), m.session->Problem());
        if (setup.layers) setup.layers(i, *m.host);
        m.host->PushLayer(std::make_unique<NetPeer::MoverLayer>(setup.players, m.trail));
        m.host->PushLayer(std::make_unique<NetPeer::FeedLayer>(*m.session));
        // Each machine begins at the instant the handshake gave it, on its own clock.
        const int64_t startNet = static_cast<int64_t>(hr.startAtMicros) - static_cast<int64_t>(m.offset);
        m.nextFrame = startNet > 0 ? static_cast<uint64_t>(startNet) : 0;
        m.lastFrame = m.nextFrame > m.period ? m.nextFrame - m.period : 0;
    }

    // THE RUN: a millisecond at a time, the peers taking turns by frame.
    const uint64_t limit = time.NowMicros() + setup.ticks * 60000 + 30000000;
    while (time.NowMicros() < limit) {
        time.Advance(1000);
        const uint64_t now = time.NowMicros();
        for (auto& m : machines.list) m->link->Pump();
        for (auto& m : machines.list) m->stepHandshake();   // the control channel goes on (a late repeat of Start is acked)
        for (auto& m : machines.list) {
            if (now < m->nextFrame) continue;
            m->session->Pump(m->host->Tick());   // the top of the frame
            const double seconds = static_cast<double>(now - m->lastFrame) / 1e6;
            m->lastFrame = now;
            m->host->RunFrame(static_cast<float>(seconds));
            ++m->framesRun;
            m->nextFrame += m->period;
            CHECK_MSG(!Input::ReplayingTick(), "no replayed tick is left standing between two hosts' frames");
        }
        bool done = true;
        for (auto& m : machines.list) done = done && m->trail->size() >= setup.ticks;
        if (done) {
            r.finished = true;
            break;
        }
    }
    r.endedAtMicros = time.NowMicros();
    for (auto& m : machines.list) {
        r.trails.push_back(*m->trail);
        r.stalls.push_back(m->session->Report());
        r.counters.push_back(m->session->Counters());
        r.framesRun.push_back(m->framesRun);
        r.links.push_back(m->link->Link());
    }
    if (!setup.recordFile.empty()) {
        std::ostringstream said;
        CHECK(machines.list[0]->host->Finish(said));
    }
    return r;
}

OracleSetup oracleOf(const ClusterSetup& setup, const ClusterResult& r) {
    OracleSetup o;
    o.players = setup.players;
    o.start = r.start;
    o.ticks = setup.ticks;
    o.delays = r.delayOfSlot;
    o.prepare = setup.prepare;
    o.layers = setup.layers;
    return o;
}

// The ticks a trail holds from the agreed start on: the trail begins at the start tick, because the layers are pushed after the warm-up.
void checkRun(const std::string& what, const ClusterSetup& setup, const ClusterResult& r, const NetPeer::Trail& oracle) {
    CHECK_MSG(r.handshakeDone, what + ": the handshake finished: " + r.failure);
    CHECK_MSG(r.finished, what + ": every peer ran " + std::to_string(setup.ticks) + " ticks within the limit (ended at " + std::to_string(r.endedAtMicros) + " us)");
    if (!r.finished) return;
    for (size_t m = 0; m < r.trails.size(); ++m) {
        CHECK_MSG(r.trails[m].size() >= setup.ticks, what + ": peer " + std::to_string(m) + " has a hash for every tick");
        CHECK_MSG(!r.trails[m].empty() && r.trails[m].front().first == r.start, what + ": peer " + std::to_string(m) + "'s trail begins at the agreed start tick " + std::to_string(r.start));
        const uint64_t againstFirst = firstDifference(r.trails[0], r.trails[m], 0, setup.ticks);
        CHECK_MSG(againstFirst == kNoDifference, what + ": peer " + std::to_string(m) + "'s hash is peer 0's at every tick (the first difference is at tick " + std::to_string(againstFirst) + ")");
        // The oracle holds the warm-up ticks too: its entries from the start tick on are the peers'.
        bool same = oracle.size() >= r.start + setup.ticks;
        uint64_t firstBad = kNoDifference;
        for (size_t i = 0; same && i < setup.ticks; ++i) {
            const auto& a = r.trails[m][i];
            const auto& b = oracle[static_cast<size_t>(r.start) + i];
            if (a.first != b.first || a.second != b.second) {
                same = false;
                firstBad = a.first;
            }
        }
        CHECK_MSG(same, what + ": peer " + std::to_string(m) + "'s hash at every tick is the lone host's, fed what the players sent (the first difference is at tick " + std::to_string(firstBad) + ")");
    }
}

// THE REVIEW OF ROUND 3 found that nothing said the link was there: a cluster whose demuxes were handed the raw endpoints instead of the simulators ran the same proof green over every preset, because a
// perfect network gives the same hashes. A run "over this preset" must have been carried by the link (every machine's datagrams were offered to its simulator and released by it), and over a preset that
// loses, duplicates, reorders, queues or cuts datagrams it must have done some of that. Latency and jitter are not counted by the simulator, so a preset that only delays is held to the first half.
void checkTheLinkCarriedTheRunAndDamagedWhatThePresetDamages(const std::string& what, const std::string& preset, const ClusterResult& r, size_t machines) {
    LinkProfile profile;
    if (!LinkProfile::Named(preset, profile)) return;
    CHECK_MSG(r.links.size() == machines, what + ": every machine has a link whose counters were read: " + std::to_string(r.links.size()));
    uint64_t damaged = 0, offered = 0, released = 0;
    for (size_t m = 0; m < r.links.size(); ++m) {
        const LinkCounters& l = r.links[m];
        offered += l.offered;
        released += l.released;
        CHECK_MSG(l.offered > 0 && l.released > 0, what + ": machine " + std::to_string(m) + "'s datagrams went through its LinkSimulator (offered " + std::to_string(l.offered) + ", released " + std::to_string(l.released) + ")");
        damaged += l.droppedMtu + l.droppedBurst + l.droppedLoss + l.droppedBandwidth + l.duplicated + l.reordered;
    }
    std::printf("[netproof-link] %s offered=%llu released=%llu damaged=%llu\n", what.c_str(), static_cast<unsigned long long>(offered), static_cast<unsigned long long>(released),
                static_cast<unsigned long long>(damaged));
    const bool damages = profile.lossPpm != 0 || profile.burstEnterPpm != 0 || profile.duplicatePpm != 0 || profile.reorderPpm != 0 || profile.bytesPerSecond != 0 || profile.mtuBytes != 0;
    if (damages) CHECK_MSG(damaged > 0, what + ": the preset damages datagrams and the link damaged " + std::to_string(damaged) + " of them");
    else CHECK_MSG(damaged == 0, what + ": the preset damages nothing and the link damaged " + std::to_string(damaged));
}

void testRealHostsOverEveryPresetRunTheSameWorldTickForTick() {
    for (const std::string& preset : LinkProfile::PresetNames()) {
        ClusterSetup setup;
        setup.preset = preset;
        setup.ticks = (preset == "congested" || preset == "hostile") ? 150 : 300;
        setup.clockOffsets = {0, kSixHours};
        const ClusterResult r = runCluster(setup);
        const NetPeer::Trail oracle = r.handshakeDone ? oracleTrail(oracleOf(setup, r)) : NetPeer::Trail{};
        checkRun(preset + " (2 players)", setup, r, oracle);
        if (r.finished) checkTheLinkCarriedTheRunAndDamagedWhatThePresetDamages(preset + " (2 players)", preset, r, 2);
        if (r.finished) {
            std::printf("[netproof] preset=%s players=2 ticks=%llu start=%llu frames=%llu/%llu stalledFrames=%llu/%llu digest=%s\n", preset.c_str(), static_cast<unsigned long long>(setup.ticks),
                        static_cast<unsigned long long>(r.start), static_cast<unsigned long long>(r.framesRun[0]), static_cast<unsigned long long>(r.framesRun[1]),
                        static_cast<unsigned long long>(r.stalls[0].framesTotal), static_cast<unsigned long long>(r.stalls[1].framesTotal), hex16(digest(r.trails[0], 0, setup.ticks)).c_str());
        }
    }
}

// A run of `setup` and the oracle of what its players sent (with `damage` flipped in the oracle's feed when asked), both ready for checkRun.
struct Proof {
    ClusterSetup setup;
    ClusterResult run;
    NetPeer::Trail oracle;
};

Proof prove(const ClusterSetup& setup, int oracleDamageSlot = -1, uint64_t oracleDamageTick = 0) {
    Proof p;
    p.setup = setup;
    p.run = runCluster(setup);
    if (p.run.handshakeDone) {
        OracleSetup o = oracleOf(setup, p.run);
        o.damageSlot = oracleDamageSlot;
        o.damageTick = oracleDamageTick;
        p.oracle = oracleTrail(o);
    }
    return p;
}

void testThreePlayersOnABadLinkRunTheSameWorldAndSoDoMachinesAtOtherRatesWithClocksApart() {
    // Three peers on `wifi`, one at 30 frames a second, one at 60 and one at 100, their clocks six hours apart: the same hash at every tick on all three, and the lone host's.
    {
        ClusterSetup setup;
        setup.preset = "wifi";
        setup.players = 3;
        setup.ticks = 240;
        setup.periods = {33333, 16667, 10000};
        setup.clockOffsets = {0, kSixHours, 2 * kSixHours};
        const Proof p = prove(setup);
        checkRun("wifi, 3 players at 30, 60 and 100 frames a second", setup, p.run, p.oracle);
        if (p.run.finished) checkTheLinkCarriedTheRunAndDamagedWhatThePresetDamages("wifi, 3 players", "wifi", p.run, 3);
        if (p.run.finished) {
            CHECK_MSG(p.run.handshakeDone && p.run.trails.size() == 3, "three peers");
            std::vector<uint8_t> slots = p.run.slotOf;
            std::sort(slots.begin(), slots.end());
            CHECK_MSG(slots == std::vector<uint8_t>({0, 1, 2}), "slots 0, 1 and 2 were handed out once each");
            std::printf("[netproof] preset=wifi players=3 ticks=240 start=%llu frames=%llu/%llu/%llu digest=%s\n", static_cast<unsigned long long>(p.run.start),
                        static_cast<unsigned long long>(p.run.framesRun[0]), static_cast<unsigned long long>(p.run.framesRun[1]), static_cast<unsigned long long>(p.run.framesRun[2]),
                        hex16(digest(p.run.trails[0], 0, setup.ticks)).c_str());
        }
    }
    // A machine at 10 frames a second beside one at 60: it runs several ticks in a frame and the world is the same at every one of them.
    {
        ClusterSetup setup;
        setup.preset = "lan";
        setup.ticks = 200;
        setup.periods = {16667, 100000};
        setup.clockOffsets = {0, kSixHours};
        const Proof p = prove(setup);
        checkRun("lan, 2 players, one at 10 frames a second", setup, p.run, p.oracle);
        if (p.run.finished) CHECK_MSG(p.run.framesRun[1] < p.run.framesRun[0], "the slow machine ran fewer frames for the same ticks: " + std::to_string(p.run.framesRun[1]) + " against " + std::to_string(p.run.framesRun[0]));
    }
}

void testARunThatBeginsAfterPlainTicksAgreesOnItsStartAndAWorldAtAnotherTickIsRefused() {
    // Fifty plain ticks first (every host fed nothing, the world's hash after them is what each offers): the agreed start tick is 50, the trails begin there, and the oracle's first fifty are neutral.
    {
        ClusterSetup setup;
        setup.preset = "broadband";
        setup.ticks = 200;
        setup.warmup = 50;
        setup.clockOffsets = {0, kSixHours};
        const Proof p = prove(setup);
        checkRun("broadband, a run that begins at tick 50", setup, p.run, p.oracle);
        CHECK_MSG(p.run.start == 50, "the agreed start tick is the host's run tick when it chose: " + std::to_string(p.run.start));
        if (p.run.finished) {
            CHECK_MSG(p.run.trails[0].front().first == 50 && p.run.trails[1].front().first == 50, "and both trails begin at it");
            for (const auto& session : p.run.counters) CHECK(session.composed >= setup.ticks);
        }
    }
    // A joiner whose world is one tick behind has another hash: the handshake refuses it, by name, before anything runs.
    {
        ClusterSetup setup;
        setup.preset = "lan";
        setup.ticks = 50;
        setup.warmups = {50, 49};
        const ClusterResult r = runCluster(setup);
        CHECK_MSG(!r.handshakeDone && !r.finished, "a peer at another tick is not let in");
        CHECK_MSG(r.failure.find("world") != std::string::npos, "and the sentence says it is the world: '" + r.failure + "'");
        CHECK_MSG(r.trails.empty(), "no tick ran");
    }
}

void testTheNegativeControlADamagedInputIsCaughtAtItsTickAndNoOtherByEveryPeersHash() {
    // One byte of one player flipped on its way into peer 1. A damaged tick is another world from that tick on, so the first mismatch between the peers is that tick.
    for (const char* preset : {"lan", "wifi"}) {
        for (int slot : {0, 1}) {
            ClusterSetup setup;
            setup.preset = preset;
            setup.ticks = 160;
            setup.damageSlot = slot;
            setup.damageTick = 60;   // the start is tick 0 and no lead-in is longer than 32 ticks, so the byte is there
            const std::string what = std::string(preset) + ", player " + std::to_string(slot) + "'s byte flipped at tick 60 on its way into peer 1";
            const Proof p = prove(setup, slot, 60);
            CHECK_MSG(p.run.handshakeDone && p.run.finished, what + ": the run finished: " + p.run.failure);
            if (!p.run.finished) continue;
            // The pristine oracle is what peer 0 ran, the damaged one is what peer 1 ran.
            OracleSetup pristine = oracleOf(setup, p.run);
            const NetPeer::Trail clean = oracleTrail(pristine);
            // Peer 0 is NOT damaged, and peer 1 is not the clean world: this is where the equality of checkRun is told to fail.
            bool peer0IsClean = true;
            for (size_t i = 0; i < setup.ticks; ++i) peer0IsClean = peer0IsClean && p.run.trails[0][i] == clean[static_cast<size_t>(p.run.start) + i];
            CHECK_MSG(peer0IsClean, what + ": peer 0 ran the pristine inputs (its hash at every tick is the lone host's)");
            bool peer1IsDamaged = true;
            for (size_t i = 0; i < setup.ticks; ++i) peer1IsDamaged = peer1IsDamaged && p.run.trails[1][i] == p.oracle[static_cast<size_t>(p.run.start) + i];
            CHECK_MSG(peer1IsDamaged, what + ": peer 1 ran the damaged inputs (its hash at every tick is the lone host's fed the same flipped byte)");
            const uint64_t first = firstDifference(p.run.trails[0], p.run.trails[1], 0, setup.ticks);
            CHECK_MSG(first == 60, what + ": the first mismatch between the peers is tick 60: " + std::to_string(first));
            CHECK_MSG(firstDifference(p.run.trails[0], p.run.trails[1], 0, 60) == kNoDifference, what + ": the ticks before it are equal");
            CHECK_MSG(p.run.trails[0][60].second != p.run.trails[1][60].second, what + ": and the hash at 60 differs");
            // The damaged peer's trail against the PRISTINE lone host (the start is tick 0 here, so the indices are ticks): it parts company at 60 and not before.
            CHECK_MSG(firstDifference(p.run.trails[1], clean, 0, setup.ticks) == 60, what + ": peer 1's world is the pristine one until tick 60 and not after");
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// A WORLD WITH A TERRAIN READ FROM A FILE AND A PUBLISHED NAV GRID
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// MainScene has neither, and both are state a network game can hold: the surface of a heightmap file (S25) is in the hash by the file's content, and a grid the game owns is in it through the contributor
// NavSystem::RegisterContributor puts in (S24). Every host gets, before its first tick, a heightfield collider read from a committed heightmap, three dynamic boxes dropped on it well clear of MainScene's
// ground (so that only the terrain holds them up), and a grid published as "Nav". A layer writes the grid from the players' axes every few ticks, so what the grid holds is what the network carried.

constexpr const char* kTerrainPng = "tests/fixtures/heightmap/ramp16.png";
constexpr const char* kTerrainRaw = "tests/fixtures/heightmap/ramp16.r16";   // the same samples as the PNG, without its header
constexpr const char* kOtherTerrain = "tests/fixtures/heightmap/steps8.png";
constexpr uint64_t kNever = ~uint64_t(0);

// The boxes, named so that the layer can find them and MoverLayer's players cannot be mistaken for them.
constexpr const char* kTerrainBoxTag = "Terrain Box";

// What a host's layer saw of its own world, read after the run.
struct TerrainReport {
    size_t writes{0};            // the cells the players' axes wrote
    float lowestBox{1000.0f};    // the lowest of the boxes at the last tick run
};

void addTerrainAndGrid(SimulationHost& host, const std::string& file) {
    entt::registry& registry = host.Registry();
    const entt::entity terrain = registry.create();
    TransformComponent& place = registry.emplace<TransformComponent>(terrain);
    place.position = glm::vec3(40.0f, 0.0f, 0.0f);
    place.scale = glm::vec3(2.0f);
    HeightfieldColliderComponent collider;
    collider.sourcePath = file;
    collider.width = 8;    // a raw file has no header and says its size here; a PNG says its own
    collider.depth = 6;
    collider.heightScale = 1.0f;   // gentle (6 degrees along x), so that a box slides little and stays on the field
    registry.emplace<HeightfieldColliderComponent>(terrain, collider);
    const glm::vec3 drops[] = {{38.0f, 2.0f, -2.0f}, {41.0f, 2.5f, 1.0f}, {43.0f, 3.0f, -1.0f}};
    for (const glm::vec3& drop : drops) {
        const entt::entity box = registry.create();
        registry.emplace<TagComponent>(box).tag = kTerrainBoxTag;
        registry.emplace<TransformComponent>(box).position = drop;
        registry.emplace<RigidBodyComponent>(box);
        registry.emplace<BoxColliderComponent>(box);
    }
    // The grid is the game's: here the registry's context owns it, so it lives as long as the registry it is published in.
    auto grid = std::make_shared<NavGrid>();
    CHECK(grid->Resize(24, 16));
    NavSystem::Publish(registry, "Nav", grid.get());
    registry.ctx().emplace<std::shared_ptr<NavGrid>>(std::move(grid));
}

class TerrainNavLayer final : public EngineLayer {
public:
    // `extraWriteTick`: this host alone writes one more cell at that tick; `swapTerrainTick`: this host alone names another file for its terrain at that tick. kNever for neither.
    TerrainNavLayer(unsigned players, uint64_t extraWriteTick, uint64_t swapTerrainTick, std::shared_ptr<TerrainReport> report)
        : m_players(players), m_extraWriteTick(extraWriteTick), m_swapTerrainTick(swapTerrainTick), m_report(std::move(report)) {}
    const char* Name() const override { return "NetProofTerrainNav"; }

    void OnFixedUpdate(entt::registry& registry, float) override {
        const uint64_t tick = registry.ctx().get<SimulationClock>().runTick - 1;
        NavGrid& grid = *registry.ctx().get<std::shared_ptr<NavGrid>>();
        for (unsigned slot = 0; slot < m_players; ++slot) {
            if (tick % 8 != slot * 3) continue;
            const float axis = Input::GetAxis("P" + std::to_string(slot));   // -1 to 1, so x is 0 to 22: the last column is never a player's
            const uint32_t x = static_cast<uint32_t>((axis + 1.0f) * 11.0f);
            const uint32_t y = static_cast<uint32_t>((tick / 8 + 5 * slot) % grid.Height());
            const NavGrid::Cost cost = (tick / 8) % 3 == 0 ? NavGrid::kBlocked : static_cast<NavGrid::Cost>(2 + slot);
            if (grid.SetCost(x, y, cost)) ++m_report->writes;
        }
        if (tick == m_extraWriteTick) CHECK(grid.SetCost(23, 15, NavGrid::kBlocked));
        if (tick == m_swapTerrainTick)
            for (const auto entity : registry.view<HeightfieldColliderComponent>()) registry.get<HeightfieldColliderComponent>(entity).sourcePath = kOtherTerrain;
        float lowest = 1000.0f;
        for (const auto entity : registry.view<TagComponent, TransformComponent>())
            if (registry.get<TagComponent>(entity).tag == kTerrainBoxTag) lowest = std::min(lowest, registry.get<TransformComponent>(entity).position.y);
        m_report->lowestBox = lowest;
    }

private:
    unsigned m_players;
    uint64_t m_extraWriteTick;
    uint64_t m_swapTerrainTick;
    std::shared_ptr<TerrainReport> m_report;
};

// The state hash's contributors are the process's: a case that registers the grid's takes it back, so that every other case of the suite hashes as it did (the pinned digest included).
struct NavContributorScope {
    explicit NavContributorScope(bool registered = true) {
        StateHash::ClearContributors();
        if (registered) CHECK(NavSystem::RegisterContributor("Nav"));
    }
    ~NavContributorScope() { StateHash::ClearContributors(); }
};

// Every host of the setup gets the terrain and the grid; `reports` collects one per layer pushed, the machines' in order and then the lone host's.
ClusterSetup terrainSetup(const std::string& preset, uint64_t ticks, std::vector<std::shared_ptr<TerrainReport>>& reports, const char* secondFile = kTerrainPng,
                          uint64_t extraWriteTick = kNever, uint64_t swapTerrainTick = kNever) {
    ClusterSetup setup;
    setup.preset = preset;
    setup.ticks = ticks;
    setup.clockOffsets = {0, kSixHours};
    setup.prepare = [secondFile](unsigned machine, SimulationHost& host) { addTerrainAndGrid(host, machine == 0 ? kTerrainPng : secondFile); };
    setup.layers = [&reports, extraWriteTick, swapTerrainTick](unsigned machine, SimulationHost& host) {
        reports.push_back(std::make_shared<TerrainReport>());
        host.PushLayer(std::make_unique<TerrainNavLayer>(2, machine == 1 ? extraWriteTick : kNever, machine == 1 ? swapTerrainTick : kNever, reports.back()));
    };
    return setup;
}

void testAWorldWithATerrainReadFromAFileAndAPublishedNavGridStaysInLockstep() {
    // Over a lossy link, one peer reading the heightmap as a PNG and the other the same samples as a raw file (the hash folds the content, never the path): every hash of every tick equal, and the
    // lone host's. The players' axes are in the grid, and the boxes are held up by the terrain and nothing else.
    {
        const NavContributorScope contributor;
        std::vector<std::shared_ptr<TerrainReport>> reports;
        const ClusterSetup setup = terrainSetup("wifi", 240, reports, kTerrainRaw);
        const Proof p = prove(setup);
        checkRun("a terrain read from a file and a published nav grid, wifi", setup, p.run, p.oracle);
        CHECK_MSG(reports.size() == 3, "two peers and the lone host");
        for (const auto& report : reports) {
            CHECK_MSG(report->writes > 30, "the players' axes wrote the grid: " + std::to_string(report->writes));
            CHECK_MSG(report->lowestBox > -1.0f, "the terrain held the boxes up: the lowest is at y " + std::to_string(report->lowestBox));
        }
        if (p.run.finished) std::printf("[netproof] terrain preset=wifi ticks=240 digest=%s\n", hex16(digest(p.run.trails[0], 0, 240)).c_str());
    }
    // And the boxes are up BECAUSE of the terrain: a lone host with the boxes and no terrain lets them fall.
    {
        const NavContributorScope contributor;
        restProcess();
        const GameManifest manifest;
        SimulationHost host(hostOptions(), &manifest);
        addTerrainAndGrid(host, kTerrainPng);
        std::vector<entt::entity> terrains;
        for (const auto entity : host.Registry().view<HeightfieldColliderComponent>()) terrains.push_back(entity);
        for (const auto entity : terrains) host.Registry().destroy(entity);
        auto report = std::make_shared<TerrainReport>();
        host.PushLayer(std::make_unique<TerrainNavLayer>(2, kNever, kNever, report));
        for (int i = 0; i < 240; ++i) host.RunFrame(host.Step());
        CHECK_MSG(report->lowestBox < -10.0f, "without the terrain the boxes fall: the lowest is at y " + std::to_string(report->lowestBox));
    }
    // A peer that loads another heightmap is another world and is refused before anything runs.
    {
        const NavContributorScope contributor;
        std::vector<std::shared_ptr<TerrainReport>> reports;
        const ClusterResult r = runCluster(terrainSetup("lan", 30, reports, kOtherTerrain));
        CHECK_MSG(!r.handshakeDone && r.failure.find("world") != std::string::npos, "a peer on another heightmap is not let in: '" + r.failure + "'");
    }
    // THE NEGATIVE CONTROLS. One peer writes one more cell at tick 60: the first mismatch is that tick. The registry holds nothing of the grid, so without the contributor the very same run agrees at
    // every tick: the grid in the hash is what finds it. And one peer's terrain file changes at tick 60 (a hot reload of a map that differs): the first mismatch is that tick.
    {
        const NavContributorScope contributor;
        std::vector<std::shared_ptr<TerrainReport>> reports;
        const ClusterResult r = runCluster(terrainSetup("lan", 90, reports, kTerrainPng, 60));
        CHECK_MSG(r.finished, "the run with one extra write finished: " + r.failure);
        if (r.finished) {
            const uint64_t first = firstDifference(r.trails[0], r.trails[1], 0, 90);
            CHECK_MSG(first == 60, "one more cell written by one peer at tick 60 is the first mismatch: " + std::to_string(first));
        }
    }
    {
        const NavContributorScope blind(false);
        std::vector<std::shared_ptr<TerrainReport>> reports;
        const ClusterResult r = runCluster(terrainSetup("lan", 90, reports, kTerrainPng, 60));
        CHECK_MSG(r.finished, "the run with no contributor finished: " + r.failure);
        if (r.finished) {
            const uint64_t first = firstDifference(r.trails[0], r.trails[1], 0, 90);
            CHECK_MSG(first == kNoDifference, "without the grid's contributor the same extra write is invisible to the hash: " + std::to_string(first));
        }
    }
    {
        const NavContributorScope contributor;
        std::vector<std::shared_ptr<TerrainReport>> reports;
        const ClusterResult r = runCluster(terrainSetup("lan", 90, reports, kTerrainPng, kNever, 60));
        CHECK_MSG(r.finished, "the run with a changed terrain file finished: " + r.failure);
        if (r.finished) {
            const uint64_t first = firstDifference(r.trails[0], r.trails[1], 0, 90);
            CHECK_MSG(first == 60, "a terrain file that changes on one peer at tick 60 is the first mismatch: " + std::to_string(first));
        }
    }
}

void testARunWhoseAcksAreSlowRefusesALocalPushAndTakesItAgainAndNeverDeadlocks() {
    // FOUND BY THE TWO-PROCESS RUN (tools/verify-net-udp.sh, one run in four): a peer that PUSHES its local input only from inside a tick deadlocks when the local stream fills. PushLocal answers false
    // for a stream that is a ring (255 ticks) ahead of the slowest ack, which is flow control and not an error; the acks that make room arrive in the Pump, and with no tick running (the tick waits for
    // THIS player's input) nothing ever pushes again. The glue pushes after every Pump as well. Here the acks come every ten seconds (ackMicros and syncMicros), so the stream is full by tick 255 and the
    // run can go on only by pushing again after an ack: 700 ticks, two players, a perfect link.
    ClusterSetup setup;
    setup.preset = "perfect";
    setup.ticks = 700;
    setup.forceDelay = 2;
    setup.ackMicros = 10000000;
    setup.syncMicros = 10000000;
    const Proof p = prove(setup);
    checkRun("a perfect link with acks ten seconds apart", setup, p.run, p.oracle);
    if (p.run.finished) {
        uint64_t refused = 0;
        for (const auto& c : p.run.counters) refused += c.localRefused;
        CHECK_MSG(refused > 0, "the local stream did fill and a push was refused (so the case can fail): " + std::to_string(refused));
    }
}

void testWhatTheLoneHostRunsIsPinnedAndAPerfectLinkRunsIt() {
    // The oracle's trail for two players, a lead-in of two ticks each, from tick 0 for 300 ticks: a number the owner's other machines compare (L9 of the handoff). x64, GCC and Clang.
    OracleSetup o;
    o.players = 2;
    o.start = 0;
    o.ticks = 300;
    o.delays = {2, 2};
    const NetPeer::Trail oracle = oracleTrail(o);
    CHECK_EQ(oracle.size(), size_t(300));
    const uint64_t d = digest(oracle, 0, 300);
    std::printf("[netproof] oracle players=2 delay=2 ticks=300 digest=%s\n", hex16(d).c_str());
    CHECK_MSG(hex16(d) == "9081c46be205e070", "the oracle's pinned digest: got " + hex16(d));
    // And a perfect link with that delay runs exactly it.
    ClusterSetup setup;
    setup.preset = "perfect";
    setup.ticks = 300;
    setup.forceDelay = 2;
    const ClusterResult r = runCluster(setup);
    CHECK_MSG(r.finished, "the run finished: " + r.failure);
    if (r.finished) {
        CHECK_MSG(hex16(digest(r.trails[0], 0, 300)) == hex16(d) && hex16(digest(r.trails[1], 0, 300)) == hex16(d), "both peers' digest is the oracle's");
        CHECK(r.delayOfSlot[0] == 2 && r.delayOfSlot[1] == 2);
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The same peers over real UDP, in one process
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// Two hosts, each behind a UDP socket on 127.0.0.1 and a wall clock of its own (made apart, so their origins differ), the handshake and the run both over the sockets, every wait bounded. With a
// preset other than `perfect` each socket sits behind a LinkSimulator on the wall clock (step 3's "works over real UDP"). Skipped by its own line where no socket can be had.
struct UdpMachine {
    std::unique_ptr<SimulationHost> host;
    QueuedInputProvider* queue{nullptr};
    std::unique_ptr<WallClockTime> clock;
    std::unique_ptr<UdpTransport> udp;
    std::unique_ptr<LinkSimulator> link;
    std::unique_ptr<TransportDemux> demux;
    std::unique_ptr<HandshakeHost> hsHost;
    std::unique_ptr<HandshakeClient> hsClient;
    std::unique_ptr<LockstepSession> session;
    std::shared_ptr<NetPeer::Trail> trail{std::make_shared<NetPeer::Trail>()};
    Transport* wire{nullptr};
};

ClusterResult runUdpCluster(const std::string& preset, uint64_t ticks, bool* ranAtAll) {
    restProcess();
    ClusterResult r;
    *ranAtAll = false;
    if (const auto skip = ::test::environmentValue("SUPERSONIC_NETSOCK_SKIP_SOCKETS"); skip && skip->rfind('1', 0) == 0) {
        ::test::notChecked("the peers over real UDP: SUPERSONIC_NETSOCK_SKIP_SOCKETS=1");
        return r;
    }
    const GameManifest manifest;
    std::vector<std::unique_ptr<UdpMachine>> machines;
    struct Reverse {
        std::vector<std::unique_ptr<UdpMachine>>& v;
        ~Reverse() {
            while (!v.empty()) v.pop_back();
        }
    } reverse{machines};
    LinkProfile profile;
    CHECK_MSG(LinkProfile::Named(preset, profile), "the preset exists: " + preset);
    for (unsigned i = 0; i < 2; ++i) {
        auto m = std::make_unique<UdpMachine>();
        m->host = std::make_unique<SimulationHost>(hostOptions(), &manifest);
        auto queue = std::make_unique<QueuedInputProvider>();
        m->queue = queue.get();
        CHECK(m->host->Session().SetInputProvider(std::move(queue)));
        m->clock = std::make_unique<WallClockTime>();
        std::string error;
        m->udp = UdpTransport::Open(kLoopbackHost, 0, &error);
        if (!m->udp) {
            ::test::notChecked("the peers over real UDP: no UDP socket on 127.0.0.1 here (" + error + ")");
            return r;
        }
        m->wire = m->udp.get();
        if (preset != "perfect") {
            m->link = std::make_unique<LinkSimulator>(*m->udp, *m->clock, profile, 0xA11CE000ull + i);
            m->wire = m->link.get();
        }
        m->demux = std::make_unique<TransportDemux>(*m->wire);
        machines.push_back(std::move(m));
        SleepMicros(3000);   // the next machine's clock begins 3 ms after this one's
    }
    *ranAtAll = true;
    WallClockTime limitClock;
    auto elapsed = [&] { return limitClock.NowMicros(); };
    auto pumpLinks = [&] {
        for (auto& m : machines)
            if (m->link) m->link->Pump();
    };

    // The handshake, over the sockets: a bound of 20 s of wall time, and a poll every 300 microseconds.
    HandshakeConfig common;
    common.playerCount = 2;
    common.timeoutMicros = 15000000;
    {
        HandshakeConfig c = common;
        c.worldHash = machines[0]->host->Hash();
        c.startTick = machines[0]->host->Tick();
        machines[0]->hsHost = std::make_unique<HandshakeHost>(machines[0]->demux->Control(), *machines[0]->clock, c);
        HandshakeConfig j = common;
        j.worldHash = machines[1]->host->Hash();
        machines[1]->hsClient = std::make_unique<HandshakeClient>(machines[1]->demux->Control(), *machines[1]->clock, machines[0]->udp->LocalAddress(), j);
    }
    auto handshake = [&](UdpMachine& m) { return m.hsHost ? m.hsHost->State() : m.hsClient->State(); };
    while (elapsed() < 20000000 && !(handshake(*machines[0]) == HandshakeState::Done && handshake(*machines[1]) == HandshakeState::Done)) {
        pumpLinks();
        machines[0]->hsHost->Step();
        machines[1]->hsClient->Step();
        if (handshake(*machines[0]) == HandshakeState::Failed || handshake(*machines[1]) == HandshakeState::Failed) break;
        SleepMicros(300);
    }
    if (handshake(*machines[0]) != HandshakeState::Done || handshake(*machines[1]) != HandshakeState::Done) {
        r.failure = "the handshake over UDP did not finish: " + machines[0]->hsHost->Failure() + " / " + machines[1]->hsClient->Failure();
        return r;
    }
    r.handshakeDone = true;
    r.start = machines[0]->hsHost->Result().startTick;
    r.slotOf = {machines[0]->hsHost->Result().slot, machines[1]->hsClient->Result().slot};
    r.delayOfSlot.assign(2, 0);
    for (unsigned i = 0; i < 2; ++i) {
        UdpMachine& m = *machines[i];
        const HandshakeResult& hr = i == 0 ? m.hsHost->Result() : m.hsClient->Result();
        LockstepConfig config;
        config.localSlot = hr.slot;
        config.playerCount = hr.playerCount;
        config.startTick = hr.startTick;
        config.inputDelayTicks = SuggestInputDelay(hr.rttMicros, hr.jitterMicros, kTickMicros);
        config.peers = hr.peers;
        r.delayOfSlot[hr.slot] = config.inputDelayTicks;
        m.session = std::make_unique<LockstepSession>(m.demux->Game(), *m.clock, *m.queue, config, NetPeer::Compose);
        CHECK_MSG(m.session->Valid(), m.session->Problem());
        m.host->PushLayer(std::make_unique<NetPeer::MoverLayer>(2, m.trail));
        m.host->PushLayer(std::make_unique<NetPeer::FeedLayer>(*m.session));
    }
    // The run: each machine pumps, and runs a frame when the tick it is at is complete (or after a short wait, so a lost datagram's repeat has time to come); a machine that is ahead waits for the other.
    // A frame is one tick of virtual time. The wall clock decides only when a frame is run.
    const uint64_t runStart = elapsed();
    while (elapsed() - runStart < 30000000) {
        pumpLinks();
        bool ran = false;
        for (auto& m : machines) {
            m->hsHost ? m->hsHost->Step() : m->hsClient->Step();
            m->session->Pump(m->host->Tick());
            if (m->trail->size() < ticks && m->session->Complete(m->host->Tick())) {
                m->host->RunFrame(m->host->Step());
                ran = true;
            }
        }
        if (machines[0]->trail->size() >= ticks && machines[1]->trail->size() >= ticks) {
            r.finished = true;
            break;
        }
        if (!ran) SleepMicros(200);
    }
    for (auto& m : machines) {
        r.trails.push_back(*m->trail);
        r.stalls.push_back(m->session->Report());
        r.counters.push_back(m->session->Counters());
        if (m->link) r.links.push_back(m->link->Link());
    }
    r.endedAtMicros = elapsed();
    return r;
}

void testTheSamePeersOverRealUdpInOneProcessRunTheSameWorldAsTheLoneHost() {
    for (const char* preset : {"perfect", "wifi"}) {
        bool ran = false;
        const uint64_t ticks = 150;
        const ClusterResult r = runUdpCluster(preset, ticks, &ran);
        if (!ran) return;
        ClusterSetup setup;
        setup.preset = preset;
        setup.ticks = ticks;
        NetPeer::Trail oracle;
        if (r.handshakeDone) oracle = oracleTrail(oracleOf(setup, r));
        checkRun(std::string("real UDP on 127.0.0.1, ") + preset, setup, r, oracle);
        if (r.finished && std::string(preset) != "perfect") checkTheLinkCarriedTheRunAndDamagedWhatThePresetDamages(std::string("real UDP on 127.0.0.1, ") + preset, preset, r, 2);
        if (r.finished) std::printf("[netproof] udp preset=%s players=2 ticks=%llu start=%llu digest=%s\n", preset, static_cast<unsigned long long>(ticks), static_cast<unsigned long long>(r.start),
                                    hex16(digest(r.trails[0], 0, ticks)).c_str());
    }
}

// A NETWORKED RUN RECORDED ON ONE PEER REPLAYS ON A MACHINE WITH NO NETWORK: the file holds what the queue fed that peer, warm-up ticks first, and a lone host replaying it runs the same world
// tick for tick, over a link bad enough that the peer waited for ticks (a tick it waited for is in the file once, and so is its checkpoint).
void testANetworkedRunRecordedOnOnePeerReplaysWithNoNetwork() {
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "supersonic_netproof";
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path file = dir / "peer0.replay";
    std::filesystem::remove(file, ec);
    ClusterSetup setup;
    setup.preset = "mobile";
    setup.ticks = 200;
    setup.warmup = 5;
    setup.recordFile = file.string();
    const ClusterResult r = runCluster(setup);
    CHECK_MSG(r.finished, "the run finished: " + r.failure);
    if (!r.finished) return;
    CHECK_MSG(r.stalls[0].framesTotal > 0, "the recording peer waited for a tick at least once");

    const InputRecording read = InputRecording::Load(file.string());
    CHECK_MSG(read.ok, "the recording reads: " + read.error);
    const size_t recorded = r.start + r.trails[0].size();
    CHECK_EQ(read.ticks.size(), recorded);
    bool oneEach = true;
    for (size_t i = 1; i < read.checkpoints.size(); ++i) oneEach = oneEach && read.checkpoints[i - 1].tick < read.checkpoints[i].tick;
    CHECK_MSG(oneEach && read.checkpoints.size() >= recorded / 60, "one checkpoint a tick, in order");

    restProcess();
    const GameManifest manifest;
    LaunchOptions options = hostOptions();
    options.replayPath = file.string();
    SimulationHost host(options, &manifest);
    CHECK_MSG(!host.Session().SetRecordableInputProvider(std::make_unique<QueuedInputProvider>()), "a replay takes no other input");
    auto trail = std::make_shared<NetPeer::Trail>();
    host.PushLayer(std::make_unique<NetPeer::MoverLayer>(setup.players, trail));
    while (!host.ReplayExhausted()) host.RunFrame(host.Step());
    // The recording peer's mover was pushed after the warm-up, so its trail begins at the match's first tick; the replay's begins at tick 0.
    NetPeer::Trail replayed(trail->begin() + static_cast<std::ptrdiff_t>(std::min(trail->size(), static_cast<size_t>(r.start))), trail->end());
    CHECK_EQ(replayed.size(), r.trails[0].size());
    CHECK_EQ(firstDifference(replayed, r.trails[0], 0, r.trails[0].size()), kNoDifference);
    std::ostringstream verdict;
    CHECK(host.Finish(verdict));
    CHECK_MSG(!host.Session().Diverged(), "the checkpoints hold: " + verdict.str());
}

void runTests() {
    const ::test::OwnTempFolder ownTemp("netproof");
    testRealHostsOverEveryPresetRunTheSameWorldTickForTick();
    testThreePlayersOnABadLinkRunTheSameWorldAndSoDoMachinesAtOtherRatesWithClocksApart();
    testARunThatBeginsAfterPlainTicksAgreesOnItsStartAndAWorldAtAnotherTickIsRefused();
    testTheNegativeControlADamagedInputIsCaughtAtItsTickAndNoOtherByEveryPeersHash();
    testAWorldWithATerrainReadFromAFileAndAPublishedNavGridStaysInLockstep();
    testARunWhoseAcksAreSlowRefusesALocalPushAndTakesItAgainAndNeverDeadlocks();
    testWhatTheLoneHostRunsIsPinnedAndAPerfectLinkRunsIt();
    testTheSamePeersOverRealUdpInOneProcessRunTheSameWorldAsTheLoneHost();
    testANetworkedRunRecordedOnOnePeerReplaysWithNoNetwork();
}

} // namespace

// S26, round 3, step 6, and its review pass (which added the checks that the link carried and damaged each run, and a first difference against the pristine oracle): 15,468 checks, GCC 13.3 Release, with
// the sample plugin beside the binary and without it (the suite does not read it), and 15,131 where the real-UDP leg says NOT CHECKED (SUPERSONIC_NETSOCK_SKIP_SOCKETS=1 measures it): the smaller is the
// floor. (Clang 18.1.3 measured the earlier 15,431 and 15,098 the same.) Measured with the validation layers absent, as the suite has no device.
// The terrain and nav grid case (a terrain read from a heightmap file and a published grid, over a lossy link, with its negative controls) added 1,339: 16,807, and 16,470 where the real-UDP leg
// says NOT CHECKED (GCC 13.3 Release): the smaller is the floor.
// The recording of one peer's networked run and its replay with no network added 429: 17,236, and 16,899 where the real-UDP leg says NOT CHECKED (GCC 13.3 Release): the smaller is the floor.
TEST_MAIN("test_netproof", 16899)
