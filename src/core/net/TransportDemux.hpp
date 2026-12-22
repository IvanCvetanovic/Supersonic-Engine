#pragma once

#include "core/net/Transport.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>

namespace Supersonic::Net {

// ONE SOCKET, TWO READERS (S26, round 3, step 5). The input exchange (kinds 1 and 2: LockstepSession) and the reliable channel (kind 3: the handshake and control) share ONE transport, and
// whichever read it first would take the other's datagrams. The demux reads the inner transport and hands out two Transport VIEWS, `Game()` and `Control()`, each with a bounded queue of the
// datagrams of its kinds; a datagram of any other kind is dropped and counted. The kind is the high nibble of the first byte (the same four bits the three packet kinds put there), and nothing
// else is looked at: the seal and the rest are the reader's.
//
// A view's Receive reads the inner transport only until its OWN queue has something (or the inner has nothing, or kMaxPerCall datagrams have been read), so a reader of one view never starves
// the other and never takes what it did not ask for: a datagram for the other view is queued for it, up to kMaxQueued, past which it is dropped and counted. A view's Send goes to the inner
// transport as it is. Single-threaded, like everything here: both views are read from the main thread, once a frame.
class TransportDemux {
public:
    static constexpr size_t kMaxQueued = 256;
    static constexpr size_t kMaxPerCall = 512;

    struct Stats {
        uint64_t routedGame{0};
        uint64_t routedControl{0};
        uint64_t droppedOtherKind{0};   // a first byte whose kind is none of 1, 2 and 3
        uint64_t droppedFull{0};        // a view's queue had no room
    };

    // `inner` is borrowed and must outlive the demux and its views.
    explicit TransportDemux(Transport& inner);
    TransportDemux(const TransportDemux&) = delete;
    TransportDemux& operator=(const TransportDemux&) = delete;

    Transport& Game() { return m_game; }
    Transport& Control() { return m_control; }
    const Stats& Routing() const { return m_stats; }

private:
    class View final : public Transport {
    public:
        View(TransportDemux& owner, bool game) : m_owner(owner), m_game(game) {}
        Address LocalAddress() const override;
        bool Send(const Address& to, const uint8_t* data, size_t size) override;
        bool Receive(Datagram& out) override;
        const TransportCounters& Counters() const override { return m_counters; }

    private:
        friend class TransportDemux;
        TransportDemux& m_owner;
        bool m_game;
        std::deque<Datagram> m_queue;
        TransportCounters m_counters;
    };

    // Reads the inner transport until `wanted` has a datagram queued, the inner has none, or kMaxPerCall have been read.
    void pull(View& wanted);

    Transport& m_inner;
    View m_game;
    View m_control;
    Stats m_stats;
};

} // namespace Supersonic::Net
