#pragma once

// THE REFERENCE GLUE OF A LOCKSTEP PEER (S26, round 3, step 6). Test support, not engine code: what a payload MEANS, and how a world answers to it, is a game's decision, so the engine ships the session
// (core/net/LockstepSession.hpp) and this file is what a game copies to wire it to a SimulationHost. test_netproof drives it in one process on virtual time and on real sockets, and net_peer_host
// (tests/net_peer_host.cpp) drives it in two processes.
//
// THE GAME. Each player is one entity of MainScene, and each tick moves it along x by that player's axis. A player's payload for a tick is ONE signed byte, an axis in 1/64 (-64 to 64), and the compose
// function turns the players' payloads into the axes `P0`, `P1`, ... that the tick is handed (an empty payload, the neutral input before a player's first real one, is an axis of 0). The world's
// hash after every tick is what the peers compare: StateHash of the registry, taken INSIDE the tick, never after a frame (H3, core/net/LockstepSession.hpp).
//
// THE LOCAL PLAYER is a bot here (a pure function of the slot and the tick), so that a run is reproducible and an oracle can say what every tick must have been handed. A game samples the local player's
// LEVELS (Input::IsDown, GetAxis) in the same place, and never the latched edges of a tick that may be refused.

#include "core/Application.hpp"
#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/Input.hpp"
#include "core/SimulationClock.hpp"
#include "core/StateHash.hpp"
#include "core/TickInputProvider.hpp"
#include "core/net/LockstepSession.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace NetPeer {

// The entities of MainScene the players move: players 0, 1 and 2. (A player past the third has an axis and no body.)
inline const char* PlayerTag(unsigned slot) {
    static const char* const tags[] = {"Textured Cube", "Monument (glTF)", "Metal Sphere"};
    return slot < 3 ? tags[slot] : nullptr;
}

// What the bot of `slot` presses at `tick`: a signed byte in [-64, 64], a pure function of its two arguments.
inline uint8_t BotByte(uint8_t slot, uint64_t tick) {
#ifdef NETPEER_STUB
    (void)slot;
    (void)tick;
    return 0;
#else
    uint64_t x = tick * 0x9E3779B97F4A7C15ull + (uint64_t(slot) + 1) * 0xBF58476D1CE4E5B9ull;
    x ^= x >> 29;
    x *= 0x94D049BB133111EBull;
    x ^= x >> 32;
    return static_cast<uint8_t>(static_cast<int8_t>(static_cast<int>(x % 129) - 64));
#endif
}

// The compose function of the session: the players' payloads for `tick` into what the tick is handed. Pure, as it must be: every peer runs it on the same bytes.
inline Supersonic::Input::TickInput Compose(uint64_t, const std::vector<std::vector<uint8_t>>& payloads) {
    Supersonic::Input::TickInput input;
#ifndef NETPEER_STUB
    for (size_t slot = 0; slot < payloads.size(); ++slot) {
        const float value = payloads[slot].empty() ? 0.0f : static_cast<float>(static_cast<int8_t>(payloads[slot][0])) / 64.0f;
        input.axes.emplace_back("P" + std::to_string(slot), value);
    }
#else
    (void)payloads;
#endif
    return input;
}

// The same function with ONE payload damaged: what a peer that was handed a flipped byte for `slot` at `tick` composes. A negative control, and the two-process run's.
inline Supersonic::Net::LockstepSession::ComposeFn DamagedCompose(uint8_t slot, uint64_t tick) {
    return [slot, tick](uint64_t t, const std::vector<std::vector<uint8_t>>& payloads) {
        std::vector<std::vector<uint8_t>> damaged = payloads;
        if (t == tick && slot < damaged.size() && !damaged[slot].empty()) damaged[slot][0] ^= 0x40;
        return Compose(t, damaged);
    };
}

// The world's hash after each tick the host ran, by the RUN's tick.
using Trail = std::vector<std::pair<uint64_t, uint64_t>>;

inline entt::entity FindByTag(entt::registry& registry, const std::string& tag) {
    for (const auto entity : registry.view<Supersonic::TagComponent>())
        if (registry.get<Supersonic::TagComponent>(entity).tag == tag) return entity;
    return entt::null;
}

// THE WORLD'S ANSWER TO INPUT, and the trail: each tick it moves the entity of each player by that player's axis and writes down the hash of the world. `onTick` is told each (tick, hash) as it is
// written (the two-process host prints them). Pushed AFTER the layer that feeds the session or before it: nothing here reads the session.
class MoverLayer final : public Supersonic::EngineLayer {
public:
    MoverLayer(unsigned players, std::shared_ptr<Trail> trail, std::function<void(uint64_t, uint64_t)> onTick = {}) : m_players(players), m_trail(std::move(trail)), m_onTick(std::move(onTick)) {}
    const char* Name() const override { return "NetPeerMover"; }

    void OnFixedUpdate(entt::registry& registry, float) override {
#ifndef NETPEER_STUB
        // The clock steps (`clock`) before the layers do, so the tick being run is the run tick less one.
        const uint64_t tick = registry.ctx().get<Supersonic::SimulationClock>().runTick - 1;
        for (unsigned slot = 0; slot < m_players; ++slot) {
            const char* tag = PlayerTag(slot);
            if (tag == nullptr) continue;
            const entt::entity entity = FindByTag(registry, tag);
            if (entity != entt::null) registry.get<Supersonic::TransformComponent>(entity).position.x += Supersonic::Input::GetAxis("P" + std::to_string(slot)) * 0.05f;
        }
        const uint64_t hash = Supersonic::StateHash::Compute(registry);
        m_trail->emplace_back(tick, hash);
        if (m_onTick) m_onTick(tick, hash);
#else
        (void)registry;
#endif
    }

private:
    unsigned m_players;
    std::shared_ptr<Trail> m_trail;
    std::function<void(uint64_t, uint64_t)> m_onTick;
};

// Schedules the local player's next inputs while the session wants one (NeedsLocal): the stream is to reach `runTick + inputDelayTicks`. PushLocal answers false when the stream is a ring ahead of the
// slowest ack, which is FLOW CONTROL and not an error: the acks that make room come in the next Pump, so this is called after EVERY Pump as well as after every tick. A game that pushes only from
// inside a tick deadlocks when the stream fills (the tick waits for this player's input and no tick runs to push it): found by the two-process run, held by test_netproof.
inline void TopUpLocal(Supersonic::Net::LockstepSession& session, uint64_t runTick) {
#ifndef NETPEER_STUB
    while (session.NeedsLocal(runTick)) {
        if (!session.PushLocal({BotByte(session.Config().localSlot, session.NextLocalTick())})) break;
    }
#else
    (void)session;
    (void)runTick;
#endif
}

// WHAT A FRAME DOES FOR THE SESSION. Per tick, AFTER the tick (so the clock has moved on), it schedules the local player's next input while the session wants one (NeedsLocal); once a frame, at the frame's
// end (a layer's OnUpdate is after the frame's ticks), it pumps the session (receive, compose, send), schedules again (the acks it took in may have made room), flushes, and then calls `wait`, which a host that has a wall clock uses to wait, for a bounded time, until
// the next tick is complete. The driver pumps once more before the frame (Session().Pump(host.Tick())): the pump at the end of a frame and the one at the top of the next are the same moment but for a
// peer's datagrams arriving between them, which is the one that matters on a real link.
class FeedLayer final : public Supersonic::EngineLayer {
public:
    using Wait = std::function<void(Supersonic::Net::LockstepSession&, uint64_t runTick)>;
    FeedLayer(Supersonic::Net::LockstepSession& session, Wait wait = {}) : m_session(session), m_wait(std::move(wait)) {}
    const char* Name() const override { return "NetPeerFeed"; }

    void OnFixedUpdate(entt::registry& registry, float) override {
#ifndef NETPEER_STUB
        TopUpLocal(m_session, registry.ctx().get<Supersonic::SimulationClock>().runTick);
#else
        (void)registry;
#endif
    }

    void OnUpdate(entt::registry& registry, float) override {
#ifndef NETPEER_STUB
        const uint64_t runTick = registry.ctx().get<Supersonic::SimulationClock>().runTick;
        m_session.Pump(runTick);
        TopUpLocal(m_session, runTick);   // what the Pump's acks made room for
        m_session.Flush();                // and what that pushed goes out in this frame
        if (m_wait) m_wait(m_session, runTick);
#else
        (void)registry;
#endif
    }

private:
    Supersonic::Net::LockstepSession& m_session;
    Wait m_wait;
};

} // namespace NetPeer
