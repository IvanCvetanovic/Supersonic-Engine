// ONE PEER OF A MATCH OF TURNS AS A PROCESS (HS16): a SimulationHost with no window, a real UDP socket, a wall clock, the handshake and a TurnSession, with a tiny game (three units a
// player that a person or a bot sends about) so that two of these, on one machine or two, can play turns against each other. Not a suite: tools/verify-turn-udp.sh starts pairs of it and
// compares what they computed, and a person runs the same program for BK.HS16.03 (docs/planning/2026-12-05-local-testing-queue.md). It needs no display, GPU or audio device.
//
//   turn_peer_host                               (no arguments; all of it from the environment)
//   SUPERSONIC_TURN_ROLE=host|join       required. The host (slot 0) waits for the others; a joiner dials it
//   SUPERSONIC_TURN_PEER=a.b.c.d:PORT    a joiner's: where the host is
//   SUPERSONIC_TURN_PLAYERS=2            how many players, 2 to 4. EVERY peer sets the same: it is in the settings hash, and the host refuses a joiner whose number differs
//   SUPERSONIC_TURN_BIND=127.0.0.1       the address to bind. The default is the loopback: two machines on a LAN set it to their own LAN address (the firewall may ask)
//   SUPERSONIC_TURN_PORT=0               the port to bind (0: the system's choice)
//   SUPERSONIC_TURN_PORT_FILE=<path>     a host writes "a.b.c.d:PORT" here once bound, so that a script knows where to send a joiner
//   SUPERSONIC_TURN_TICKS=3600           how long the match runs, in ticks of 1/60 s
//   SUPERSONIC_TURN_PACE=1               1: a frame every 1/60 s of the wall clock (a person's); 0: as fast as the turns arrive (a script's)
//   SUPERSONIC_TURN_LINK=<preset>        a LinkSimulator of that preset over the socket (loss, jitter, reordering)
//   SUPERSONIC_TURN_DROP_MS=0            the host gives up on a player that has been silent this long and plays on (0: it waits)
//   SUPERSONIC_TURN_DROP_AI=0            1: the dropped player's units are then moved by the game (DropPolicy::Ai), else they stop
//   SUPERSONIC_TURN_TIMEOUT_MS=60000     the handshake, and a wait for a turn, give up after this long
//   SUPERSONIC_TURN_BOT=1                each player sends its own units somewhere every 90 ticks
//   SUPERSONIC_TURN_CORRUPT=<tick>       THE CONTROL: this process alone moves a unit at that tick, so that the two worlds part and the session must say so
//
// A person types a line and presses Enter: p pause, r resume, f faster, s slower, m <x> <z> send your units there, k <slot> drop a player (the host), q quit.
//
// WHAT IT PRINTS: `[TurnTick] <tick> <hash>` for every tick (the state at the start of the tick, before its commands: what the peers must agree on), `[TurnCmd] tick=.. player=.. type=..`
// for every command carried out, `[TurnPeer] ...` lines about the run, and at the end `[TurnPeer] done ...`. Exit status: 0 the match ran its ticks; 1 the players' states differed, this
// player was removed, or a turn did not come in time; 2 it never began; 77 no UDP socket can be had here (NOT CHECKED, never a pass).
//
//   on one machine:    SUPERSONIC_TURN_ROLE=host SUPERSONIC_TURN_PORT=47000 turn_peer_host      and, in a second terminal,      SUPERSONIC_TURN_ROLE=join SUPERSONIC_TURN_PEER=127.0.0.1:47000 turn_peer_host

#include "core/Application.hpp"
#include "core/Commands.hpp"
#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/GameRuntime.hpp"
#include "core/LaunchOptions.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/OrderSystem.hpp"
#include "core/SimulationHost.hpp"
#include "core/StateHash.hpp"
#include "core/TimeControl.hpp"
#include "core/TurnSession.hpp"
#include "core/net/Handshake.hpp"
#include "core/net/LinkSimulator.hpp"
#include "core/net/TransportDemux.hpp"
#include "core/net/UdpTransport.hpp"
#include "core/net/WallTime.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace Supersonic;
using namespace Supersonic::Net;

namespace {

constexpr uint64_t kTickMicros = 16667;
constexpr int kUnitsPerPlayer = 3;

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

// The variable's number, `fallback` when unset. Anything that is not decimal digits ends the program: a typed mistake must not be read as something else.
uint64_t envNumber(const char* name, uint64_t fallback) {
    const std::string text = envText(name);
    if (text.empty()) return fallback;
    if (text.size() > 18 || text.find_first_not_of("0123456789") != std::string::npos) {
        std::fprintf(stderr, "[TurnPeer] %s is a decimal number: '%s'\n", name, text.c_str());
        std::exit(2);
    }
    return std::stoull(text);
}

// The lines a person types, read on their own thread so that a frame never waits for the keyboard.
struct Lines {
    std::mutex mutex;
    std::deque<std::string> queue;
    bool take(std::string& out) {
        const std::lock_guard<std::mutex> lock(mutex);
        if (queue.empty()) return false;
        out = queue.front();
        queue.pop_front();
        return true;
    }
};

std::shared_ptr<Lines> readLines() {
    auto lines = std::make_shared<Lines>();
    std::thread([lines] {
        std::string line;
        while (std::getline(std::cin, line)) {
            const std::lock_guard<std::mutex> lock(lines->mutex);
            lines->queue.push_back(line);
        }
    }).detach();
    return lines;
}

// The game: what every peer's tick does. Everything here is a function of the world and of the due commands.
class MatchLayer final : public EngineLayer {
public:
    MatchLayer(unsigned players) : m_players(players) {}
    const char* Name() const override { return "TurnMatch"; }

    TurnSession* turns{nullptr};
    uint64_t corruptAt{0};
    std::vector<std::vector<EntityIds::Id>> ids;

    void OnAttach(entt::registry& registry) override {
        ids.assign(m_players, {});
        for (unsigned p = 0; p < m_players; ++p) {
            for (int i = 0; i < kUnitsPerPlayer; ++i) {
                const entt::entity e = registry.create();
                registry.emplace<TagComponent>(e, TagComponent{"Unit " + std::to_string(p) + "." + std::to_string(i)});
                registry.emplace<TransformComponent>(e).position = {2.0f * static_cast<float>(i), 0.0f, 6.0f * static_cast<float>(p)};
                registry.emplace<NavAgentComponent>(e);
                registry.emplace<OwnerComponent>(e, OwnerComponent{static_cast<PlayerId>(p), static_cast<TeamId>(p)});
                ids[p].push_back(EntityIds::Assign(registry, e));
            }
        }
    }

    void OnFixedUpdate(entt::registry& registry, float dt) override {
        const uint64_t tick = Commands::CurrentTick(registry);
        std::printf("[TurnTick] %llu %016llx\n", static_cast<unsigned long long>(tick), static_cast<unsigned long long>(StateHash::Compute(registry)));
        std::vector<Command> due = turns->Due(registry, tick);
        for (const Command& command : due) {
            std::printf("[TurnCmd] tick=%llu player=%u type=%u sequence=%u\n", static_cast<unsigned long long>(tick), unsigned(command.player), unsigned(command.type), command.sequence);
        }
        ApplySessionCommands(registry, due);
        for (unsigned p = 0; p < m_players; ++p) {
            if (!IsPlayerAi(registry, static_cast<PlayerId>(p)) || tick % 90 != 0) continue;
            due.push_back(MoveOf(static_cast<PlayerId>(p), static_cast<uint32_t>(tick), tick / 90));
        }
        OrderSystem::Update(registry, due, m_world);
        const TimeControl* dial = TimeControl::Find(registry);
        if (dial == nullptr || !dial->worldHeld) NavAgentSystem::Update(registry, m_world.nav, dt);
        if (corruptAt != 0 && tick == corruptAt) {
            const entt::entity unit = EntityIds::Find(registry, ids[0][0]);
            registry.get<TransformComponent>(unit).position.x += 0.5f;
            std::printf("[TurnPeer] CONTROL: this process alone moved a unit at tick %llu\n", static_cast<unsigned long long>(tick));
        }
    }

    // A player's move order number `n`: where the units go is a function of the slot and the number.
    Command MoveOf(PlayerId player, uint32_t sequence, uint64_t n) const {
        Command command;
        command.type = static_cast<uint8_t>(CommandType::Move);
        command.player = player;
        command.sequence = sequence;
        command.units = ids[player];
        const int x = static_cast<int>((n * 7 + player * 3u) % 9) - 4;
        const int z = static_cast<int>((n * 5 + player) % 7) - 3;
        command.point = {x * 2 * kCommandUnitsPerMetre, 0, z * 2 * kCommandUnitsPerMetre};
        return command;
    }

private:
    unsigned m_players;
    OrderWorld m_world;
};

// The match, from the environment to its exit status.
int runPeer() {
    // Every line out as it is printed. Unbuffered and not _IOLBF: the Windows CRT refuses a line-buffer size of 0 (it ends the program) and buffers a larger one as _IOFBF does.
    setvbuf(stdout, nullptr, _IONBF, 0);
    const std::string role = envText("SUPERSONIC_TURN_ROLE");
    if (role != "host" && role != "join") {
        std::fprintf(stderr, "[TurnPeer] SUPERSONIC_TURN_ROLE must be host or join (the top of tests/turn_peer_host.cpp says the rest)\n");
        return 2;
    }
    const uint64_t ticks = envNumber("SUPERSONIC_TURN_TICKS", 3600);
    const bool pace = envNumber("SUPERSONIC_TURN_PACE", 1) != 0;
    const uint64_t timeout = envNumber("SUPERSONIC_TURN_TIMEOUT_MS", 60000) * 1000;
    const bool bot = envNumber("SUPERSONIC_TURN_BOT", 1) != 0;
    const uint64_t corruptAt = envNumber("SUPERSONIC_TURN_CORRUPT", 0);
    const uint64_t dropMicros = envNumber("SUPERSONIC_TURN_DROP_MS", 0) * 1000;
    const bool dropAi = envNumber("SUPERSONIC_TURN_DROP_AI", 0) != 0;
    const unsigned players = static_cast<unsigned>(envNumber("SUPERSONIC_TURN_PLAYERS", 2));
    const uint64_t port = envNumber("SUPERSONIC_TURN_PORT", 0);
    if (players < 2 || players > 4 || port > 65535) {
        std::fprintf(stderr, "[TurnPeer] players are 2 to 4 and a port 0 to 65535\n");
        return 2;
    }

    WallClockTime clock;
    Address bind{kLoopbackHost, static_cast<uint16_t>(port)};
    if (const std::string text = envText("SUPERSONIC_TURN_BIND"); !text.empty()) {
        Address parsed;
        if (!ParseAddress(text + ":0", parsed)) {
            std::fprintf(stderr, "[TurnPeer] SUPERSONIC_TURN_BIND is not a.b.c.d: '%s'\n", text.c_str());
            return 2;
        }
        bind.host = parsed.host;
    }
    std::string error;
    std::unique_ptr<UdpTransport> udp = UdpTransport::Open(bind.host, bind.port, &error);
    if (!udp) {
        std::printf("[TurnPeer] NOT CHECKED: no UDP socket on %s here (%s). This is not a pass.\n", FormatAddress(bind).c_str(), error.c_str());
        return 77;
    }
    // A socket that opens can still carry nothing (a loopback interface that is down): a datagram to itself must come back before the run is believed.
    if (bind.host == kLoopbackHost) {
        const uint8_t probe = 0x5A;
        udp->Send(udp->LocalAddress(), &probe, 1);
        Datagram echoed;
        const uint64_t began = clock.NowMicros();
        bool back = false;
        while (!back && clock.NowMicros() - began < 1000000) {
            back = udp->Receive(echoed);
            if (!back) SleepMicros(300);
        }
        if (!back) {
            std::printf("[TurnPeer] NOT CHECKED: a datagram sent to the socket's own address did not come back ('%s'). This is not a pass.\n", udp->LastError().c_str());
            return 77;
        }
    }
    std::unique_ptr<LinkSimulator> link;
    Transport* wire = udp.get();
    if (const std::string preset = envText("SUPERSONIC_TURN_LINK"); !preset.empty() && preset != "perfect") {
        LinkProfile profile;
        if (!LinkProfile::Named(preset, profile)) {
            std::fprintf(stderr, "[TurnPeer] SUPERSONIC_TURN_LINK names no preset: '%s'\n", preset.c_str());
            return 2;
        }
        link = std::make_unique<LinkSimulator>(*udp, clock, profile, role == "host" ? 0x7001u : 0x7002u);
        wire = link.get();
        std::printf("[TurnPeer] the socket is behind a LinkSimulator, preset %s\n", preset.c_str());
    }
    TransportDemux demux(*wire);
    std::printf("[TurnPeer] listening on %s\n", FormatAddress(udp->LocalAddress()).c_str());
    if (const std::string path = envText("SUPERSONIC_TURN_PORT_FILE"); !path.empty()) {
        std::error_code ec;
        std::ofstream(path + ".tmp", std::ios::binary | std::ios::trunc) << FormatAddress(udp->LocalAddress()) << "\n";
        std::filesystem::rename(path + ".tmp", path, ec);
        if (ec) {
            std::fprintf(stderr, "[TurnPeer] could not write the port file %s: %s\n", path.c_str(), ec.message().c_str());
            return 2;
        }
    }

    try {
        // The world: an empty one, filled by the match's layer, run with no window.
        GameManifest manifest;
        manifest.isGame = true;
        manifest.startupScene.clear();
        LaunchOptions options;
        options.headless = true;
        options.maxFrames = 1 << 30;
        options.fixedDelta = 1.0f / 60.0f;
        std::unique_ptr<TurnSession> turns;   // declared before the host: the host's input is its provider
        SimulationHost host(options, &manifest);
        auto layer = std::make_unique<MatchLayer>(players);
        MatchLayer* match = layer.get();
        match->corruptAt = corruptAt;
        host.PushLayer(std::move(layer));

        // The handshake agrees on the slot, the players' addresses and the start. A peer whose world or terms differ is refused.
        SessionTerms terms;
        terms.scene = "(built by the match layer)";
        terms.engine = EngineVersion();
        terms.settings = host.Hash() ^ players;
        terms.dropPolicy = dropAi ? DropPolicy::Ai : DropPolicy::Remove;
        HandshakeConfig handshake;
        handshake.playerCount = static_cast<uint8_t>(players);
        handshake.worldHash = terms.Hash();
        handshake.timeoutMicros = timeout;
        handshake.startTick = host.Tick();
        std::unique_ptr<HandshakeHost> hsHost;
        std::unique_ptr<HandshakeClient> hsClient;
        if (role == "host") {
            hsHost = std::make_unique<HandshakeHost>(demux.Control(), clock, handshake);
        } else {
            Address peer;
            if (!ParseAddress(envText("SUPERSONIC_TURN_PEER"), peer)) {
                std::fprintf(stderr, "[TurnPeer] SUPERSONIC_TURN_PEER is not a.b.c.d:port: '%s'\n", envText("SUPERSONIC_TURN_PEER").c_str());
                return 2;
            }
            hsClient = std::make_unique<HandshakeClient>(demux.Control(), clock, peer, handshake);
        }
        // A step of the wire: the link's delayed datagrams, and the handshake, which goes on repeating its last messages after it is done.
        const auto step = [&] {
            if (link) link->Pump();
            if (hsHost) hsHost->Step();
            else hsClient->Step();
        };
        const auto state = [&] { return hsHost ? hsHost->State() : hsClient->State(); };
        const uint64_t began = clock.NowMicros();
        while (state() == HandshakeState::Running && clock.NowMicros() - began < timeout + 1000000) {
            step();
            SleepMicros(200);
        }
        if (state() != HandshakeState::Done) {
            std::fprintf(stderr, "[TurnPeer] handshake failed: %s\n", (hsHost ? hsHost->Failure() : hsClient->Failure()).c_str());
            return 2;
        }
        const HandshakeResult& agreed = hsHost ? hsHost->Result() : hsClient->Result();

        TurnConfig config;
        config.link.localSlot = agreed.slot;
        config.link.playerCount = agreed.playerCount;
        config.link.startTick = agreed.startTick;
        config.link.peers = agreed.peers;
        config.link.protocolId = handshake.protocolId;
        config.dropAfterMicros = dropMicros;
        config.dropPolicy = terms.dropPolicy;
        turns = std::make_unique<TurnSession>(demux.Game(), clock, config);
        if (!turns->Valid()) {
            std::fprintf(stderr, "[TurnPeer] the session is inert: %s\n", turns->Problem().c_str());
            return 2;
        }
        match->turns = turns.get();
        if (!host.Session().SetInputProvider(turns->Provider())) {
            std::fprintf(stderr, "[TurnPeer] the host would not take the session's input\n");
            return 2;
        }
        std::printf("[TurnPeer] match on: slot %u of %u, %llu ticks a turn, rtt %llu us. Type p r f s, m <x> <z>, k <slot> or q and press Enter.\n", unsigned(agreed.slot),
                    unsigned(agreed.playerCount), static_cast<unsigned long long>(config.ticksPerTurn), static_cast<unsigned long long>(agreed.rttMicros));

        const std::shared_ptr<Lines> typed = readLines();
        std::string lastStatus;
        uint64_t botSent = 0;
        uint64_t waitBegan = 0;
        uint64_t waitedFrames = 0;
        uint64_t nextReport = 0;
        uint64_t nextFrameAt = clock.NowMicros();
        bool failed = false;
        bool quit = false;
        while (!quit && host.Tick() < ticks) {
            step();
            turns->Pump(host.Tick());

            std::string line;
            while (typed->take(line)) {
                std::istringstream words(line);
                std::string verb;
                words >> verb;
                const float scale = TimeControl::Get(host.Registry()).scale;
                if (verb == "p") turns->Pause();
                else if (verb == "r") turns->Resume();
                else if (verb == "f") turns->SetSpeed(scale * 2.0f);
                else if (verb == "s") turns->SetSpeed(scale * 0.5f);
                else if (verb == "q") quit = true;
                else if (verb == "k") {
                    int slot = -1;
                    words >> slot;
                    if (slot >= 0 && slot < 16) turns->RequestDrop(static_cast<uint8_t>(slot), config.dropPolicy);
                } else if (verb == "m") {
                    float x = 0.0f, z = 0.0f;
                    words >> x >> z;
                    Command command = match->MoveOf(static_cast<PlayerId>(agreed.slot), 0, 0);
                    if (words && Commands::Quantise(glm::vec3(x, 0.0f, z), command.point)) turns->Submit(std::move(command));
                } else if (!verb.empty()) {
                    std::printf("[TurnPeer] p pause, r resume, f faster, s slower, m <x> <z>, k <slot>, q\n");
                }
            }
            if (bot && host.Tick() / 90 + 1 > botSent) {
                botSent = host.Tick() / 90 + 1;
                turns->Submit(match->MoveOf(static_cast<PlayerId>(agreed.slot), 0, botSent));
            }

            host.RunFrame(host.Step());
            turns->Pump(host.Tick());

            const std::string status = turns->StatusLine();
            if (status != lastStatus) {
                std::printf("[TurnPeer] %s\n", status.empty() ? "running" : status.c_str());
                lastStatus = status;
            }
            if (host.Tick() >= nextReport) {
                nextReport = host.Tick() + 180;
                const TimeControl& dial = TimeControl::Get(host.Registry());
                const entt::entity mine = EntityIds::Find(host.Registry(), match->ids[agreed.slot][0]);
                const glm::vec3 at = host.Registry().get<TransformComponent>(mine).position;
                std::printf("[TurnPeer] tick=%llu turn=%llu %s speed=%.2f my first unit at %.2f,%.2f\n", static_cast<unsigned long long>(host.Tick()),
                            static_cast<unsigned long long>(turns->TurnOf(host.Tick())), dial.worldHeld ? "PAUSED" : "running", dial.scale, at.x, at.z);
            }
            if (turns->Desync().found || turns->Removed()) {
                failed = true;
                break;
            }
            if (turns->Waiting().waiting) {
                ++waitedFrames;
                if (waitBegan == 0) waitBegan = clock.NowMicros();
                if (clock.NowMicros() - waitBegan > timeout) {
                    std::fprintf(stderr, "[TurnPeer] a turn did not come within %llu ms: %s\n", static_cast<unsigned long long>(timeout / 1000), status.c_str());
                    failed = true;
                    break;
                }
            } else {
                waitBegan = 0;
            }
            if (pace) {
                nextFrameAt += kTickMicros;
                const uint64_t now = clock.NowMicros();
                if (nextFrameAt > now) SleepMicros(nextFrameAt - now);
                else if (now - nextFrameAt > 250000) nextFrameAt = now;   // do not run a burst after a long stall
            } else if (turns->Waiting().waiting) {
                SleepMicros(200);
            }
        }

        // The linger: this peer holds the only copy of its last turns until the others have them.
        const uint64_t lingerBegan = clock.NowMicros();
        while (clock.NowMicros() - lingerBegan < 3000000) {
            step();
            turns->Pump(host.Tick());
            bool acked = true;
            for (uint8_t slot = 0; slot < agreed.playerCount; ++slot) {
                if (slot != agreed.slot && !turns->Link().DroppedFrom(slot) && turns->Link().PeerAck(slot) < turns->Link().NextLocalTick()) acked = false;
            }
            if (acked) break;
            SleepMicros(500);
        }

        std::string dropped;
        for (unsigned p = 0; p < players; ++p) {
            if (IsPlayerDropped(host.Registry(), static_cast<PlayerId>(p))) dropped += (dropped.empty() ? "" : ",") + std::to_string(p);
        }
        if (turns->Desync().found) std::printf("[TurnPeer] %s\n", turns->StatusLine().c_str());
        std::printf("[TurnPeer] done slot=%u ticks=%llu turns=%llu waitedFrames=%llu desync=%s dropped=%s linkOffered=%llu\n", unsigned(agreed.slot), static_cast<unsigned long long>(host.Tick()),
                    static_cast<unsigned long long>(turns->Counters().turnsAssembled), static_cast<unsigned long long>(waitedFrames),
                    turns->Desync().found ? std::to_string(turns->Desync().tick).c_str() : "no", dropped.empty() ? "none" : dropped.c_str(),
                    static_cast<unsigned long long>(link ? link->Link().offered : 0));
        host.Detach();
        return failed ? 1 : 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[TurnPeer] fatal: %s\n", e.what());
        return 2;
    }
}

}  // namespace

// The reader thread sits in std::getline holding stdin's lock, and an ordinary exit takes that lock while it closes the streams: a peer whose input was still open, as
// in a terminal, printed its `done` line and never ended. All the run made is destroyed when runPeer returns, so what is left is to flush the output and end at once.
int main() {
    const int status = runPeer();
    std::cout.flush();
    std::fflush(stdout);
    std::fflush(stderr);
    std::_Exit(status);
}
