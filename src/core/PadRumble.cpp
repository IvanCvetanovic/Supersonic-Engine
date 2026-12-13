#include "core/PadRumble.hpp"

#include <algorithm>
#include <cmath>

namespace Supersonic {

namespace {

bool finite(float value) { return std::isfinite(value); }

}  // namespace

void PadRumble::Request(int slot, float low, float high, float seconds) {
    if (slot < 0 || slot >= Pad::kMaxPads) return;
    if (!finite(low) || !finite(high) || !finite(seconds)) return;
    if (seconds <= 0.0f) return;

    low = std::clamp(low, 0.0f, 1.0f);
    high = std::clamp(high, 0.0f, 1.0f);
    if (low == 0.0f && high == 0.0f) {
        // No strength is no request: it takes the earlier one away, which is what a game that says "rumble 0" means.
        Stop(slot);
        return;
    }

    Slot& entry = m_slots[slot];
    entry.active = true;
    entry.started = false;
    entry.command = RumbleCommand{low, high};
    entry.remaining = static_cast<double>(std::min(seconds, kMaxSeconds));
}

void PadRumble::Stop(int slot) {
    if (slot < -1 || slot >= Pad::kMaxPads) return;
    for (int i = 0; i < Pad::kMaxPads; ++i) {
        if (slot >= 0 && i != slot) continue;
        m_slots[i].active = false;
        m_slots[i].started = false;
    }
}

void PadRumble::RequestVibrate(float seconds, float strength) {
    if (!finite(seconds) || !finite(strength) || seconds <= 0.0f) return;
    strength = std::clamp(strength, 0.0f, 1.0f);
    if (strength == 0.0f) {
        m_vibratePending = false;
        return;
    }
    m_vibratePending = true;
    m_vibrateSeconds = std::min(seconds, kMaxSeconds);
    m_vibrateStrength = strength;
}

bool PadRumble::TakeVibrate(float& seconds, float& strength) {
    if (!m_vibratePending) return false;
    seconds = m_vibrateSeconds;
    strength = m_vibrateStrength;
    m_vibratePending = false;
    return true;
}

uint32_t PadRumble::Advance(double now, bool focused, uint32_t allowedMask, RumbleCommand (&out)[Pad::kMaxPads]) {
    // The time that has gone by since the last Advance; never negative, so a clock that stepped back (or the first call)
    // costs the countdowns nothing.
    const double elapsed = m_haveClock ? std::max(0.0, now - m_lastNow) : 0.0;
    m_haveClock = true;
    m_lastNow = now;

    uint32_t changed = 0;
    for (int slot = 0; slot < Pad::kMaxPads; ++slot) {
        Slot& entry = m_slots[slot];

        if ((allowedMask & (1u << slot)) == 0) {
            // Nothing there to shake. The request goes with the pad, and so does what was sent to it: there is no device
            // to tell to stop, and a different pad in that slot starts from nothing.
            entry.active = false;
            entry.started = false;
            entry.sent = RumbleCommand{};
            entry.refusals = 0;   // (`before` needs no reset: it is written whenever a command is reported, and only a reported command can be refused)
            continue;
        }

        RumbleCommand wanted;
        if (entry.active) {
            if (!entry.started) {
                // The countdown begins now, whenever the request was made.
                entry.started = true;
            } else if (focused) {
                entry.remaining -= elapsed;
            }
            if (entry.remaining <= 0.0) {
                entry.active = false;
                entry.started = false;
            } else if (focused) {
                wanted = entry.command;
            }
        }

        if (wanted != entry.sent) {
            // Only a command asked again straight after it was refused is a retry; any other is a first attempt.
            if (entry.refusals > 0 && wanted != entry.refusedCommand) entry.refusals = 0;
            entry.before = entry.sent;
            entry.sent = wanted;
            out[slot] = wanted;
            changed |= 1u << slot;
        }
    }
    return changed;
}

void PadRumble::Refused(int slot) {
    if (slot < 0 || slot >= Pad::kMaxPads) return;
    Slot& entry = m_slots[slot];
    entry.refusedCommand = entry.sent;
    ++entry.refusals;
    // Put back what the device had, so the same command is reported again; once it has been refused kMaxAttempts times it is let go
    // (`sent` stays what was asked, as if the device had it) and only a different command is asked.
    if (entry.refusals < kMaxAttempts) entry.sent = entry.before;
}

bool PadRumble::Active(int slot) const {
    return slot >= 0 && slot < Pad::kMaxPads && m_slots[slot].active;
}

RumbleCommand PadRumble::LastSent(int slot) const {
    return slot >= 0 && slot < Pad::kMaxPads ? m_slots[slot].sent : RumbleCommand{};
}

} // namespace Supersonic
