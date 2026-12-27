// THE NET PEER HOST (S26, round 3, step 6): one peer of a lockstep game as a PROCESS. It is RunHeadless (what SupersonicHeadless is a main of) with the layers a game's own main would push, a real UDP
// socket on 127.0.0.1, a wall clock, the handshake over the reliable channel and a LockstepSession, so that tools/verify-net-udp.sh can start two of them and compare what they computed. Not a suite.
// A peer may be run with --record, and the same program replays that file (--replay, with SUPERSONIC_NET_ROLE still set): no socket, no handshake, no session.
// It needs no display, no GPU and no audio device (it links no Vulkan loader on a toolchain that honours --as-needed), and it opens one UDP socket, on 127.0.0.1 and never another address.
//
//   net_peer_host --scene assets/scenes/MainScene.scene --frames <N>          (the engine's headless arguments; --headless is added)
//   SUPERSONIC_NET_ROLE=host|join       required. A host (slot 0) waits for the other players; a joiner dials the host
//   SUPERSONIC_NET_PLAYERS=2            a host's player count (2 to 3: three entities of MainScene have a player), and a --replay run's: the count the recording was made with
//   SUPERSONIC_NET_PEER=127.0.0.1:PORT  a joiner's: where the host is
//   SUPERSONIC_NET_PORT=0               the port to bind, 0 to 65535 (0: the system's choice)
//   SUPERSONIC_NET_BIND=127.0.0.1       the address to bind, a.b.c.d. THE DEFAULT IS THE LOOPBACK AND NOTHING IN THE REPOSITORY EVER SETS IT: it is for the owner's own two machines (a PC and an arm64
//                                       laptop on one LAN, to see whether the two compute the same hash at every tick; the handoff's L11). Binding another address may raise the operating system's
//                                       firewall prompt (recalled, not checked), and the joiner then names the host's LAN address in SUPERSONIC_NET_PEER
//   SUPERSONIC_NET_PORT_FILE=<path>     a host writes "127.0.0.1:PORT" here once it is bound (written whole, then renamed), so a script knows where to send the joiner
//   SUPERSONIC_NET_LINK=<preset>        wraps the socket in a LinkSimulator of that preset on the wall clock (loss, jitter, reordering over a REAL socket)
//   SUPERSONIC_NET_CORRUPT=<slot>:<tick> this process composes player <slot>'s byte at <tick> flipped (the negative control)
//   SUPERSONIC_NET_PROTOCOL=<n>         another protocol id than the default (a control: the other side must not answer)
//   SUPERSONIC_NET_WORLD=<n>            a world hash offered instead of the loaded world's (a control: the host must refuse it)
//   SUPERSONIC_NET_TIMEOUT_MS=15000     every wait is bounded by this: the handshake, a tick's input, the linger at the end
//   SUPERSONIC_NET_DELAY=<ticks>        this peer's local input delay instead of the one it measures from the handshake's round trip (the script's plain pair sets 2 on both: the oracle's own)
//
// A NUMBER IS DECIMAL DIGITS AND NOTHING ELSE: a variable that holds anything else (a sign, a space, text, a port over 65535) is a usage error, exit 2, with a sentence naming the variable. A variable
// that is set but empty counts as unset.
//
// WHAT IT PRINTS (stdout, line buffered): `[NetPeer] ...` lines about the run, ONE LINE PER TICK `[NetTick] <tick> <hash>` (the hash of the world inside that tick, 16 hex digits: what two peers must
// agree on), and RunHeadless's own `[Headless] ...` result line. EXIT STATUS: RunHeadless's (0 ran, 1 did not pass, 2 never ran or died: a handshake that failed is 2, with the sentence on stderr), and
// **77 when no UDP socket can be opened here (`[NetPeer] NOT CHECKED: ...`)**: that is a skip, never a pass.
//
// WHAT WAITS, AND WHY IT IS ALLOWED. After each frame the layer pumps the session and, if the next tick's input has not arrived, sleeps and pumps again, for at most the bound above. The wall clock
// decides WHEN the next frame runs and nothing about what a tick computes: a tick runs only when every player's input for it is held, so the hash of tick T is the same whether the wait was 0 or 3 ms.

#include "NetPeer.hpp"

#include "core/Application.hpp"
#include "core/HeadlessRun.hpp"
#include "core/LaunchOptions.hpp"
#include "core/RecordingSession.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/net/Handshake.hpp"
#include "core/net/LinkSimulator.hpp"
#include "core/net/LockstepSession.hpp"
#include "core/net/TransportDemux.hpp"
#include "core/net/UdpTransport.hpp"
#include "core/net/WallTime.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace Supersonic;
using namespace Supersonic::Net;

namespace {

std::string envText(const char* name) {
#ifdef _WIN32
    std::string out;
    char* text = nullptr;
    size_t length = 0;
    if (_dupenv_s(&text, &length, name) == 0 && text != nullptr) out = text;
    std::free(text);
    return out;
#else
    const char* text = std::getenv(name);
    return text != nullptr ? text : "";
#endif
}

// What the variables said that is not a number: collected by envNumber and reported by main before anything is opened.
std::vector<std::string> g_envProblems;

// Decimal digits and nothing else, which fits 64 bits. (strtoull would take a sign, a space, and a negative number as a huge one.)
bool parseDecimal(const std::string& text, uint64_t& out) {
    if (text.empty() || text.size() > 20) return false;
    uint64_t value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') return false;
        const uint64_t digit = static_cast<uint64_t>(c - '0');
        if (value > (~uint64_t(0) - digit) / 10) return false;
        value = value * 10 + digit;
    }
    out = value;
    return true;
}

// The variable's number, `fallback` when it is unset or empty, and a problem noted (and `fallback` returned) when it holds anything else or more than `max`.
uint64_t envNumber(const char* name, uint64_t fallback, uint64_t max = ~uint64_t(0)) {
    const std::string text = envText(name);
    if (text.empty()) return fallback;
    uint64_t value = 0;
    if (!parseDecimal(text, value) || value > max) {
        g_envProblems.push_back(std::string(name) + " is a decimal number" + (max != ~uint64_t(0) ? " from 0 to " + std::to_string(max) : std::string()) + ": '" + text + "'");
        return fallback;
    }
    return value;
}

constexpr uint64_t kTickMicros = 16667;

// Everything a peer owns that must outlive the host's attach: the host itself is destroyed inside RunHeadless, and a layer holds the session by reference.
struct PeerState {
    std::string role;
    unsigned players{2};
    uint64_t timeoutMicros{15000000};
    uint32_t protocolId{kDefaultProtocolId};
    bool worldOffered{false};   // SUPERSONIC_NET_WORLD: a world hash offered instead of the loaded world's
    uint64_t world{0};
    uint32_t forcedDelay{0};    // SUPERSONIC_NET_DELAY: 0 is the one the handshake's round trip suggests
    std::unique_ptr<WallClockTime> clock{std::make_unique<WallClockTime>()};
    std::unique_ptr<UdpTransport> udp;
    std::unique_ptr<LinkSimulator> link;
    Transport* wire{nullptr};
    std::unique_ptr<TransportDemux> demux;
    std::unique_ptr<HandshakeHost> hsHost;
    std::unique_ptr<HandshakeClient> hsClient;
    std::unique_ptr<LockstepSession> session;
    std::shared_ptr<NetPeer::Trail> trail{std::make_shared<NetPeer::Trail>()};
    bool timedOut{false};
    uint64_t waitedTicks{0};

    HandshakeState handshake() const { return hsHost ? hsHost->State() : hsClient->State(); }
    const std::string& failure() const { return hsHost ? hsHost->Failure() : hsClient->Failure(); }
    const HandshakeResult& result() const { return hsHost ? hsHost->Result() : hsClient->Result(); }
    void step() {
        if (link) link->Pump();
        if (hsHost) hsHost->Step();
        else hsClient->Step();
    }
};

void writePortFile(const std::string& path, const Address& address) {
    const std::string temp = path + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << FormatAddress(address) << "\n";
    }
    std::error_code ec;
    std::filesystem::rename(temp, path, ec);
    if (ec) throw std::runtime_error("could not write the port file " + path + ": " + ec.message());
}

// THE LINGER, at the end of the run: a peer that has finished its frames is still the only copy of its own recent inputs, and the other peer may not have all of them. Until every other player has
// acknowledged the whole local stream (or the bound) the session goes on pumping, so that a datagram lost at the end is repeated and nobody is left waiting for a peer that has gone. It runs in
// OnDetach, while the host is whole: the session composes into the QueuedInputProvider, which the host's recording session owns and frees with the host, so a pump after RunHeadless has returned
// would write into freed memory (core/net/LockstepSession.hpp: `sink` must outlive the session's last Pump, which this program got wrong the first time and a two-process run found: a crash at exit).
class LingerLayer final : public EngineLayer {
public:
    explicit LingerLayer(PeerState& state) : m_state(state) {}
    const char* Name() const override { return "NetPeerLinger"; }
    void OnDetach(entt::registry& registry) override {
        PeerState& s = m_state;
        const uint64_t tick = registry.ctx().get<SimulationClock>().runTick;
        const uint64_t began = s.clock->NowMicros();
        const uint64_t bound = std::min<uint64_t>(s.timeoutMicros, 5000000);
        while (s.clock->NowMicros() - began < bound) {
            s.step();
            s.session->Pump(tick);
            bool acked = true;
            for (uint8_t slot = 0; slot < s.session->Config().playerCount; ++slot)
                if (slot != s.session->Config().localSlot && s.session->PeerAck(slot) < s.session->NextLocalTick()) acked = false;
            if (acked) break;
            SleepMicros(500);
        }
        const StallReport& report = s.session->Report();
        const LockstepCounters& c = s.session->Counters();
        // What the LinkSimulator did, when there is one: the script holds that a run "over wifi" was carried by the link and that the link damaged some of it (a run whose link was never in the path agrees as well).
        uint64_t linkOffered = 0, linkReleased = 0, linkDamaged = 0;
        if (s.link) {
            const LinkCounters& l = s.link->Link();
            linkOffered = l.offered;
            linkReleased = l.released;
            linkDamaged = l.droppedMtu + l.droppedBurst + l.droppedLoss + l.droppedBandwidth + l.duplicated + l.reordered;
        }
        std::printf("[NetPeer] done slot=%u ticks=%llu waitedFrames=%llu stalledFrames=%llu stalls=%llu refusedSource=%llu conflicts=%llu composed=%llu localRefused=%llu linkOffered=%llu linkReleased=%llu linkDamaged=%llu\n",
                    unsigned(s.session->Config().localSlot), static_cast<unsigned long long>(s.trail->size()), static_cast<unsigned long long>(s.waitedTicks), static_cast<unsigned long long>(report.framesTotal),
                    static_cast<unsigned long long>(report.episodes), static_cast<unsigned long long>(c.refusedSource), static_cast<unsigned long long>(c.ticksConflict),
                    static_cast<unsigned long long>(c.composed), static_cast<unsigned long long>(c.localRefused), static_cast<unsigned long long>(linkOffered), static_cast<unsigned long long>(linkReleased),
                    static_cast<unsigned long long>(linkDamaged));
    }

private:
    PeerState& m_state;
};

// The layer that answers the input: every run of this program has it, a replay too.
void pushMover(PeerState& s, SimulationHost& host, unsigned players) {
    host.PushLayer(std::make_unique<NetPeer::MoverLayer>(players, s.trail, [](uint64_t tick, uint64_t hash) {
        std::printf("[NetTick] %llu %016llx\n", static_cast<unsigned long long>(tick), static_cast<unsigned long long>(hash));
    }));
}

// The handshake and the session, run from the host's attach: bounded in wall time, and every failure is a sentence and an exception (RunHeadless turns it into exit 2).
void attachPeer(PeerState& s, SimulationHost& host) {
    auto queue = std::make_unique<QueuedInputProvider>();
    QueuedInputProvider* const sink = queue.get();
    // The recordable form, so that a game that copies this can run with --record; a plain run is the same either way.
    if (!host.Session().SetRecordableInputProvider(std::move(queue))) {
        // A --replay run answers false: the file holds what every player pressed, so there is nobody to meet and no session. Only the layer that answers the input is pushed.
        if (!host.Session().Replaying()) throw std::runtime_error("the host would not take a queue for its input");
        pushMover(s, host, s.players);
        return;
    }

    const uint64_t timeout = s.timeoutMicros;
    HandshakeConfig config;
    config.playerCount = static_cast<uint8_t>(s.players);
    config.timeoutMicros = timeout;
    config.worldHash = s.worldOffered ? s.world : host.Hash();
    config.protocolId = s.protocolId;
    if (s.role == "host") {
        config.startTick = host.Tick();
        s.hsHost = std::make_unique<HandshakeHost>(s.demux->Control(), *s.clock, config);
    } else {
        Address peer;
        if (!ParseAddress(envText("SUPERSONIC_NET_PEER"), peer)) throw std::runtime_error("SUPERSONIC_NET_PEER is not a.b.c.d:port: '" + envText("SUPERSONIC_NET_PEER") + "'");
        s.hsClient = std::make_unique<HandshakeClient>(s.demux->Control(), *s.clock, peer, config);
    }
    const uint64_t began = s.clock->NowMicros();
    while (s.handshake() == HandshakeState::Running && s.clock->NowMicros() - began < timeout + 1000000) {
        s.step();
        SleepMicros(200);
    }
    if (s.handshake() != HandshakeState::Done) {
        const std::string why = s.handshake() == HandshakeState::Failed ? s.failure() : "the handshake did not finish";
        std::fprintf(stderr, "[NetPeer] handshake failed: %s\n", why.c_str());
        throw std::runtime_error("handshake failed: " + why);
    }
    const HandshakeResult& hr = s.result();
    const uint32_t inputDelay = s.forcedDelay != 0 ? s.forcedDelay : SuggestInputDelay(hr.rttMicros, hr.jitterMicros, kTickMicros);
    std::printf("[NetPeer] role=%s slot=%u players=%u start=%llu rtt=%lluus jitter=%lluus inputDelay=%u local=%s\n", s.role.c_str(), unsigned(hr.slot), unsigned(hr.playerCount),
                static_cast<unsigned long long>(hr.startTick), static_cast<unsigned long long>(hr.rttMicros), static_cast<unsigned long long>(hr.jitterMicros), inputDelay, FormatAddress(s.udp->LocalAddress()).c_str());

    LockstepConfig lc;
    lc.localSlot = hr.slot;
    lc.playerCount = hr.playerCount;
    lc.startTick = hr.startTick;
    lc.inputDelayTicks = inputDelay;
    lc.peers = hr.peers;
    lc.protocolId = config.protocolId;
    LockstepSession::ComposeFn compose = NetPeer::Compose;
    const std::string corrupt = envText("SUPERSONIC_NET_CORRUPT");
    if (!corrupt.empty()) {
        const size_t colon = corrupt.find(':');
        if (colon == std::string::npos) throw std::runtime_error("SUPERSONIC_NET_CORRUPT is <slot>:<tick>");
        compose = NetPeer::DamagedCompose(static_cast<uint8_t>(std::strtoul(corrupt.substr(0, colon).c_str(), nullptr, 10)), std::strtoull(corrupt.substr(colon + 1).c_str(), nullptr, 10));
        std::printf("[NetPeer] this peer composes player %s's byte at tick %s flipped (the negative control)\n", corrupt.substr(0, colon).c_str(), corrupt.substr(colon + 1).c_str());
    }
    s.session = std::make_unique<LockstepSession>(s.demux->Game(), *s.clock, *sink, lc, compose);
    if (!s.session->Valid()) throw std::runtime_error("the lockstep session is inert: " + s.session->Problem());

    PeerState* const state = &s;
    pushMover(s, host, hr.playerCount);
    host.PushLayer(std::make_unique<NetPeer::FeedLayer>(*s.session, [state](LockstepSession& session, uint64_t runTick) {
        // The wait: until the tick the run is at has every player's input, for at most the bound. The tick itself is the driver's.
        WallClockTime& clock = *state->clock;
        const uint64_t waitStarted = clock.NowMicros();
        bool waited = false;
        while (!session.Complete(runTick) && clock.NowMicros() - waitStarted < state->timeoutMicros) {
            waited = true;
            state->step();
            SleepMicros(200);
            session.Pump(runTick);
            NetPeer::TopUpLocal(session, runTick);   // the acks the pump took in may have made room for a push that was refused
            session.Flush();
        }
        if (waited) ++state->waitedTicks;
        if (!session.Complete(runTick)) {
            std::fprintf(stderr, "[NetPeer] timed out after %llu ms waiting for every player's input for tick %llu (missing slots mask %u)\n",
                         static_cast<unsigned long long>(state->timeoutMicros / 1000), static_cast<unsigned long long>(runTick), session.Report().missingSlots);
            const LockstepCounters& c = session.Counters();
            std::fprintf(stderr, "[NetPeer] state: floor=%llu localNext=%llu peerAck[0]=%llu peerAck[1]=%llu nextNeeded[0]=%llu nextNeeded[1]=%llu inputPackets=%llu syncPackets=%llu inputSent=%llu syncSent=%llu stored=%llu duplicate=%llu stale=%llu ahead=%llu localRefused=%llu refusedSource=%llu refusedMalformed=%llu composeRefused=%llu\n",
                         static_cast<unsigned long long>(session.ComposedThrough()), static_cast<unsigned long long>(session.NextLocalTick()), static_cast<unsigned long long>(session.PeerAck(0)),
                         static_cast<unsigned long long>(session.PeerAck(1)), static_cast<unsigned long long>(session.NextNeeded(0)), static_cast<unsigned long long>(session.NextNeeded(1)),
                         static_cast<unsigned long long>(c.inputPackets), static_cast<unsigned long long>(c.syncPackets), static_cast<unsigned long long>(c.inputPacketsSent),
                         static_cast<unsigned long long>(c.syncPacketsSent), static_cast<unsigned long long>(c.ticksStored), static_cast<unsigned long long>(c.ticksDuplicate),
                         static_cast<unsigned long long>(c.ticksStale), static_cast<unsigned long long>(c.ticksAhead), static_cast<unsigned long long>(c.localRefused),
                         static_cast<unsigned long long>(c.refusedSource), static_cast<unsigned long long>(c.refusedMalformed), static_cast<unsigned long long>(c.composeRefused));
            state->timedOut = true;
            Application::RequestQuit();
        }
    }));
    host.PushLayer(std::make_unique<LingerLayer>(s));
    // Begin when the handshake says to, on this machine's own clock: bounded, because a start that is far away is the handshake's mistake and not a reason to hang.
    const uint64_t startAt = hr.startAtMicros;
    const uint64_t now = s.clock->NowMicros();
    if (startAt > now) {
        const uint64_t until = std::min<uint64_t>(startAt - now, 5000000);
        const uint64_t waitBegan = s.clock->NowMicros();
        while (s.clock->NowMicros() - waitBegan < until) {
            s.step();
            SleepMicros(200);
        }
    }
    // The first frame needs its tick: pump (the lead-in is sent) and wait for the other players' lead-in.
    s.session->Pump(host.Tick());
    const uint64_t primeBegan = s.clock->NowMicros();
    while (!s.session->Complete(host.Tick()) && s.clock->NowMicros() - primeBegan < timeout) {
        s.step();
        SleepMicros(200);
        s.session->Pump(host.Tick());
    }
}

} // namespace

int main(int argc, char** argv) {
    // Every line out as it is printed. Unbuffered and not _IOLBF: the Windows CRT refuses a line-buffer size of 0 (it ends the program) and buffers a larger one as _IOFBF does.
    setvbuf(stdout, nullptr, _IONBF, 0);
    PeerState s;
    s.role = envText("SUPERSONIC_NET_ROLE");
    if (s.role != "host" && s.role != "join") {
        std::fprintf(stderr, "[NetPeer] SUPERSONIC_NET_ROLE must be host or join\n");
        return 2;
    }
    s.players = static_cast<unsigned>(envNumber("SUPERSONIC_NET_PLAYERS", 2, 255));
    s.timeoutMicros = envNumber("SUPERSONIC_NET_TIMEOUT_MS", 15000, 3600000) * 1000;
    s.protocolId = static_cast<uint32_t>(envNumber("SUPERSONIC_NET_PROTOCOL", kDefaultProtocolId, 0xFFFFFFFFull));
    s.worldOffered = !envText("SUPERSONIC_NET_WORLD").empty();
    s.world = envNumber("SUPERSONIC_NET_WORLD", 0);
    s.forcedDelay = static_cast<uint32_t>(envNumber("SUPERSONIC_NET_DELAY", 0, kMaxInputDelayTicks));
    const uint64_t portNumber = envNumber("SUPERSONIC_NET_PORT", 0, 65535);
    if (!g_envProblems.empty()) {
        for (const std::string& problem : g_envProblems) std::fprintf(stderr, "[NetPeer] %s\n", problem.c_str());
        return 2;
    }

    std::vector<const char*> args{argc > 0 ? argv[0] : "net_peer_host", "--headless"};
    for (int i = 1; i < argc; ++i) args.push_back(argv[i]);
    const int count = static_cast<int>(args.size());
    const auto options = LaunchOptions::Parse(count, args.data());
    options.ApplyUserDataRoot();
    if (!options.ok) {
        std::cerr << "[NetPeer] " << options.error << "\n";
        return 2;
    }

    // A --replay run meets nobody (attachPeer), so it opens no socket, and needs none to be had.
    if (!options.replayPath.empty()) return RunHeadless(options, nullptr, [&s](SimulationHost& host) { attachPeer(s, host); });

    std::string error;
    Address bind{kLoopbackHost, static_cast<uint16_t>(portNumber)};
    if (const std::string text = envText("SUPERSONIC_NET_BIND"); !text.empty()) {
        Address parsed;
        if (!ParseAddress(text + ":0", parsed)) {
            std::fprintf(stderr, "[NetPeer] SUPERSONIC_NET_BIND is not a.b.c.d: '%s'\n", text.c_str());
            return 2;
        }
        bind.host = parsed.host;
    }
    s.udp = UdpTransport::Open(bind.host, bind.port, &error);
    if (!s.udp) {
        std::printf("[NetPeer] NOT CHECKED: no UDP socket on %s here (%s). This is not a pass.\n", FormatAddress(bind).c_str(), error.c_str());
        return 77;
    }
    // Opening a socket proves nothing about a path: bind() succeeds on a machine whose loopback interface is down (a fresh network namespace) and then every send fails with "Network is unreachable", which
    // would end this program in a handshake that cannot succeed and an exit status of 2, a failure, where the honest answer is that the run could not be made. A datagram to the socket's own address
    // (only where that is the loopback: another bind address is the owner's own and is not probed) must come back within a second, or this is a NOT CHECKED, exit 77, like a socket that cannot be opened.
    if (bind.host == kLoopbackHost) {
        const uint8_t probe = 0x5A;
        s.udp->Send(s.udp->LocalAddress(), &probe, 1);
        Datagram echoed;
        const uint64_t probeBegan = s.clock->NowMicros();
        bool back = false;
        while (!back && s.clock->NowMicros() - probeBegan < 1000000) {
            back = s.udp->Receive(echoed);
            if (!back) SleepMicros(300);
        }
        if (!back) {
            std::printf("[NetPeer] NOT CHECKED: a datagram sent to the socket's own address on %s did not come back within a second (the loopback interface is down, or a firewall drops it: '%s'). This is not a pass.\n",
                        FormatAddress(s.udp->LocalAddress()).c_str(), s.udp->LastError().c_str());
            return 77;
        }
    }
    s.wire = s.udp.get();
    const std::string preset = envText("SUPERSONIC_NET_LINK");
    if (!preset.empty() && preset != "perfect") {
        LinkProfile profile;
        if (!LinkProfile::Named(preset, profile)) {
            std::fprintf(stderr, "[NetPeer] SUPERSONIC_NET_LINK names no preset: '%s'\n", preset.c_str());
            return 2;
        }
        s.link = std::make_unique<LinkSimulator>(*s.udp, *s.clock, profile, s.role == "host" ? 0xA11CE001ull : 0xA11CE002ull);
        s.wire = s.link.get();
        std::printf("[NetPeer] the socket is behind a LinkSimulator, preset %s\n", preset.c_str());
    }
    s.demux = std::make_unique<TransportDemux>(*s.wire);
    std::printf("[NetPeer] listening on %s\n", FormatAddress(s.udp->LocalAddress()).c_str());
    const std::string portFile = envText("SUPERSONIC_NET_PORT_FILE");
    if (!portFile.empty()) {
        try {
            writePortFile(portFile, s.udp->LocalAddress());
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[NetPeer] %s\n", e.what());
            return 2;
        }
    }

    const int code = RunHeadless(options, nullptr, [&s](SimulationHost& host) { attachPeer(s, host); });

    if (s.timedOut && code == 0) return 1;
    return code;
}
