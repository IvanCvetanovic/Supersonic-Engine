#pragma once

#include "core/Input.hpp"

#include <entt/entity/fwd.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>

namespace Supersonic {

struct InputRecording;

// WHO HANDS A TICK ITS INPUT (S26, step 1).
//
// `RecordingSession::Step` is the `input-phase` step of the tick (ARCHITECTURE.md 8f). It used to do two different jobs in three branches: the HASH half of a
// recording or a replay (the checkpoint taken or compared, the run seed, a scene load that is due) and the INPUT half (what the tick is handed: nothing for a live run,
// a captured copy for a recording, a recorded copy for a replay). The input half is this interface. The session keeps the hash half and then asks its provider, so
// a fourth source of input (the network's: S26's later steps) is a class and not a fourth branch, and the statement of `input-phase` does not move.
//
// A provider is called once per tick, AFTER the two latches of `input-latch` (`Input::BeginTickInput`, `UIInput::BeginTickClicks`) and before anything reads them, and
// is told the RUN's tick (`SimulationClock::runTick`), which a scene load does not start over.
//
// FALSE means the tick cannot run: the loop breaks before anything of the tick has run, and `TickPacer::NextTick` only checks, so no tick time was paid. A replay that has
// run out of recorded ticks is the one reason that ends a RUN; the session decides that before it asks, and a provider that answers false for another reason (a tick whose
// input has not arrived) leaves the run going and the tick to be asked again.
//
// WHAT A REFUSED TICK HAS ALREADY SPENT (measured: test_simdriver, "a refused tick has spent the frame's latches"). The latches above ran before the provider was asked, so a refusal
// has moved the live devices' pending edges (`Input::BeginTickInput`: presses, releases, the wheel and the mouse delta) and the widgets' pending clicks, Enter, toggle and slider
// changes (`UIInput::BeginTickClicks`) into per-tick state that no tick will read, and put the world's pose back (`InterpolationSystem::BeginTick`, presentation only). The next
// attempt latches again from what is pending BY THEN, so an edge that happened before a refusal is spent and not kept for the tick that runs later. That costs a provider that
// feeds every tick nothing, because a fed tick reads only what it was handed (FeedTick). It matters to whatever samples the LOCAL player's devices for a tick it sends (the network's
// ring, S26 round 2): that must read the devices before the driver's latch or from a copy of its own, never from the latched edges of a tick that may be refused.
class TickInputProvider {
public:
    virtual ~TickInputProvider() = default;

    virtual bool BeginTick(entt::registry& registry, uint64_t runTick) = 0;

    // What kind of provider this is: "live", "recording", "replaying" or "queued". For a log line and for a test; nothing branches on it.
    virtual const char* Kind() const = 0;

    // WHETHER A RECORDING MAY WRITE DOWN WHAT THIS PROVIDER HANDS (RecordingSession::SetRecordableInputProvider). True means that the TickInput LastHanded answers after a BeginTick that
    // was true is all the tick was given, so that a file of those, fed back with no provider, is the same run. A provider whose tick holds less than that says false: the live one (it hands
    // nothing), a turn session's (its orders travel beside the input, core/TurnSession.hpp, which has its own command log) and any provider that does not say.
    virtual bool Recordable() const { return false; }
    // What the last BeginTick that returned true handed; null before there was one, and for a provider that is not Recordable.
    virtual const Input::TickInput* LastHanded() const { return nullptr; }
};

// THE ONE PLACE A TICK IS HANDED A TickInput that no device made: the recorded tick of a replay and the composed tick of a network are fed by this function and by
// no other copy of it, so they are handed the same way bit for bit. In the order the replay has always fed them: the actions and axes (`Input::BeginReplayedTick`),
// the UI clicks, the toggles' and sliders' values and edges, and the rectangle the picture was in.
void FeedTick(entt::registry& registry, const Input::TickInput& input);

// The devices stand: a plain run reads the live ones, which `Input::BeginTickInput` latched. Hands nothing.
class LiveInputProvider final : public TickInputProvider {
public:
    bool BeginTick(entt::registry& registry, uint64_t runTick) override;
    const char* Kind() const override;
};

// Writes down what the tick was handed: `Input::CaptureTickInput`, then the clicks, the values and the viewport, appended to the recording (borrowed: the session owns it).
class RecordingInputProvider final : public TickInputProvider {
public:
    explicit RecordingInputProvider(InputRecording& recording) : m_recording(recording) {}
    bool BeginTick(entt::registry& registry, uint64_t runTick) override;
    const char* Kind() const override;

private:
    InputRecording& m_recording;
};

// Feeds the recorded tick with the run's index (borrowed from the session). False for a tick the file does not hold, which `RecordingSession::Step` has already refused
// by `ReplayExhausted`; asking it here is the guard for a caller that did not.
class ReplayingInputProvider final : public TickInputProvider {
public:
    explicit ReplayingInputProvider(const InputRecording& recording) : m_recording(recording) {}
    bool BeginTick(entt::registry& registry, uint64_t runTick) override;
    const char* Kind() const override;

private:
    const InputRecording& m_recording;
};

// A buffer of ticks' input, keyed by the run's tick, that something else fills: the network's input ring is that something (S26 step 4). A tick that is queued is fed (by
// FeedTick) and forgotten; a tick that is not is false, and the world does not advance.
//
// First wins: a tick already queued, or below the one the run is at, is refused and counted, because a duplicate datagram or a late one must not change what a tick that
// has run was handed. Bounded by a WINDOW: a tick is taken from the one the run is at up to kMaxQueued ahead of it, so a queue holds at most kMaxQueued ticks, a peer that floods
// the buffer costs a counter and not memory, and no flood can take the place of the tick the run waits for. The window follows the run (BeginTick moves its start to the tick it is
// asked for, hit or miss), so a provider put in mid-run is not stuck behind it.
//
// WHAT THIS CLASS DOES NOT DO, and its producer must (the network's input ring, S26 round 2): decide WHO a tick is from. A datagram's slot is the sender's own claim and its seal a
// checksum (core/net/TickCommand.hpp), so whatever pushes here must have bound the slot to the source address and have refused a packet that names another player's, or the first
// forged tick for a slot that arrives wins it. And a refused tick (BeginTick false) is a tick that has already latched the frame's edges: see TickInputProvider::BeginTick.
class QueuedInputProvider final : public TickInputProvider {
public:
    static constexpr size_t kMaxQueued = 1024;

    // False (and counted in Refused) for a tick that is already queued, that is below the tick the run is at (the floor), or that is kMaxQueued or more ahead of it: a window and not a
    // count, so the tick the run waits for is always taken, whatever else is queued.
    bool Push(uint64_t tick, Input::TickInput input);

    bool BeginTick(entt::registry& registry, uint64_t runTick) override;
    const char* Kind() const override;
    bool Recordable() const override { return true; }
    const Input::TickInput* LastHanded() const override { return m_handed == 0 ? nullptr : &m_last; }

    size_t Queued() const { return m_queued.size(); }
    // Ticks fed so far; pushes refused; ticks asked for that were not there.
    uint64_t Handed() const { return m_handed; }
    uint64_t Refused() const { return m_refused; }
    uint64_t Missed() const { return m_missed; }

private:
    // The window's start: nothing below `floor` can be handed, so it is dropped, and nothing below it is taken.
    void AdvanceFloor(uint64_t floor);

    std::map<uint64_t, Input::TickInput> m_queued;
    Input::TickInput m_last;   // the last tick fed
    uint64_t m_floor{0};   // the lowest tick that can still be queued: the run's tick as last asked for, and one past the last handed
    uint64_t m_handed{0};
    uint64_t m_refused{0};
    uint64_t m_missed{0};
};

// A RECORDING OF A RUN WHOSE INPUT COMES FROM A PROVIDER (a lockstep queue): the provider hands the tick, and what it handed is what is written (not what the devices made of it, so a name
// nothing binds on this machine, a network's "P0", is in the file, and a replay needs no provider and no network). A tick the provider refuses is not written, and the checkpoint the session
// has just taken for it is taken back, since the tick is asked again. The file format carries an axis's level until a tick writes it again, and a captured tick names every bound axis; a fed
// tick need not, and reads 0 for a name it does not hold, so an axis the file has named and this tick does not is written as 0.
class RecordedInputProvider final : public TickInputProvider {
public:
    // `inner` must be Recordable; `recording` is borrowed, and the axes it already names are the ones kept at 0 where a fed tick is silent.
    RecordedInputProvider(InputRecording& recording, std::unique_ptr<TickInputProvider> inner);

    bool BeginTick(entt::registry& registry, uint64_t runTick) override;
    const char* Kind() const override { return m_kind.c_str(); }
    // The provider inside, given back when the recording stops taking ticks and the run goes on with it. This object is not to be asked for a tick again.
    std::unique_ptr<TickInputProvider> Release() { return std::move(m_inner); }

private:
    InputRecording& m_recording;
    std::unique_ptr<TickInputProvider> m_inner;
    std::string m_kind;
    std::set<std::string> m_axes;
};

} // namespace Supersonic
