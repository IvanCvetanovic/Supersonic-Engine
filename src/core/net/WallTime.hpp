#pragma once

#include "core/net/Transport.hpp"

#include <cstdint>

namespace Supersonic::Net {

// THE WALL CLOCK OF THE NETWORK CODE (S26, round 3, step 5): the one NetTimeSource that reads a real clock, in the one file of src/core/net that is allowed to (WallTime.cpp; a scan in
// test_netwire holds that no other file of the folder names a clock, a sleep or a thread).
//
// It is for the parts that have to wait for a time: a datagram's resend, a handshake's timeout, a stall's length, the instant the peers begin. It is NEVER an input of a tick: the wall
// clock may decide WHEN a tick runs and nothing about what it computes, so a value read here reaches the simulation only as which tick is complete (core/net/LockstepSession.hpp).
//
// Microseconds since this object was made (plus one, so a stamp is never 0), from std::chrono::steady_clock: monotonic, never set back, and with an origin of its own, so two processes
// have two clocks that differ by however long apart they were started, which is what NetClock estimates.
class WallClockTime final : public NetTimeSource {
public:
    WallClockTime();
    uint64_t NowMicros() const override;

private:
    int64_t m_originNanos{0};
};

// Sleeps the calling thread for about `micros` microseconds (never returns early; the system may return late). For a host that waits for a datagram in a LOOP WITH A BOUND, never for a wait
// that has none. A tick never calls it.
void SleepMicros(uint64_t micros);

} // namespace Supersonic::Net
