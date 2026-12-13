#pragma once

#include <cstdint>

#include "core/InputSource.hpp"

namespace Supersonic {

// What to send one pad's motors: the heavy one (low frequency) and the light one (high), each 0 to 1.
struct RumbleCommand {
    float low{0.0f};
    float high{0.0f};

    bool operator==(const RumbleCommand& other) const { return low == other.low && high == other.high; }
    bool operator!=(const RumbleCommand& other) const { return !(*this == other); }
    bool IsStop() const { return low == 0.0f && high == 0.0f; }
};

// The policy half of rumble (S12): which pad is asked to shake, how hard, and until when - with no clock of its own
// and no device in sight, so every rule of it is a test with an injected clock.
//
// Rumble is an OUTPUT. A tick may ask a pad to shake (`Input::Rumble`) and never learns whether it did: Request and Stop
// return nothing, so no simulation can branch on what hardware is attached, and a replayed tick that made the same request
// on a machine with no motor is the same tick. The countdown therefore runs at FRAME level, on the time the frame pump
// hands Advance, and never reaches a hash.
//
// The rules, each a test:
//   - a Request replaces the slot's earlier one; NaN, a negative or zero length, and a request of no strength at all are
//     dropped (the last two are a Stop of that slot, which is what no strength means); strengths are held to 0..1 and a
//     length to kMaxSeconds;
//   - the countdown of a request starts at the FIRST Advance after it was made, so what a request lasts does not depend on
//     the moment it was made, and ends when its seconds have gone by on the clock Advance is given;
//   - Advance reports the slots whose command CHANGED since the last one it reported, and what to send them: it remembers
//     what it last sent per slot, so a Stop is reported only for a slot that was commanded something (a run that never
//     rumbled, or a hidden one, sends no stop and can never cancel the vibration another program is giving a pad);
//   - while the window is not focused every commanded slot is told to stop, the request's remaining time stops running, and
//     it resumes when the window has focus again;
//   - a slot that is not in `allowedMask` (no pad there, or one that cannot rumble) loses its request: it is not carried to
//     whatever pad is plugged in next, and nothing is sent to a device that is not there;
//   - a command the device refused (Refused) is reported again, a few times (kMaxAttempts) and no more.
class PadRumble {
public:
    // The longest a single request lasts. A request for more is held to it: a game that wants longer asks again.
    static constexpr float kMaxSeconds = 10.0f;

    void Request(int slot, float low, float high, float seconds);

    // One slot, or every slot for -1.
    void Stop(int slot = -1);

    // The phone's own motor, not a pad's: one pending request, the newest, taken once by TakeVibrate.
    void RequestVibrate(float seconds, float strength);
    bool TakeVibrate(float& seconds, float& strength);

    // Moves the clock to `now` (seconds, steady, any origin) and reports which slots need a command: bit i of the result is
    // set when out[i] is to be sent to slot i. `out` is written only for those slots.
    uint32_t Advance(double now, bool focused, uint32_t allowedMask, RumbleCommand (&out)[Pad::kMaxPads]);

    // The device did not take what Advance last reported for `slot` (a motor call that returned false: the pad went between the scan
    // and the command). What was "sent" is put back to what the device last had, so the next Advance reports the same command
    // again, which is how a lost start is made again and a lost stop is not left shaking a pad. A command is asked at most
    // kMaxAttempts times in a row (the first and the retries) and then let go, so a pad that refuses everything costs a few calls
    // and not one a frame; a different command, or a pad that went and came back, is asked afresh.
    static constexpr int kMaxAttempts = 5;
    void Refused(int slot);

    // Whether the slot has a request that has not run out (a pending one counts), for a test and a tool.
    bool Active(int slot) const;

    // What was last reported as sent to the slot.
    RumbleCommand LastSent(int slot) const;

private:
    struct Slot {
        bool active{false};
        bool started{false};     // the first Advance after the request has seen it
        RumbleCommand command;
        double remaining{0.0};   // seconds still to run, counted from the start (a double: a tenth of a second summed ten times is a second)
        RumbleCommand sent;
        RumbleCommand before;    // what `sent` was before the last report, for Refused to put back
        RumbleCommand refusedCommand;   // the command Refused last saw refused, and how many times in a row
        int refusals{0};
    };
    Slot m_slots[Pad::kMaxPads];

    bool m_haveClock{false};
    double m_lastNow{0.0};

    bool m_vibratePending{false};
    float m_vibrateSeconds{0.0f};
    float m_vibrateStrength{0.0f};
};

} // namespace Supersonic
