#pragma once

// THE FRAME PACER: when the next frame may start, under a frame-rate cap.
//
// A game asks for the cap through FrameRateControl (FrameRateControl.hpp); this is the arithmetic and nothing else. No clock,
// no sleep and no state outside itself: the caller says what time it is and does the waiting (platform/PreciseWait.hpp), so a
// suite feeds it times and reads the answers.
//
// A FIXED SCHEDULE, not "wait a period from now". Each frame's start is the one before it plus 1/cap, so the time a wait
// overshoots by, or a frame runs over by, is taken out of the next wait instead of being added to every frame after it - the
// rate over a second is the cap. A frame more than a whole period late (a hitch, a load, a suspended phone) starts the
// schedule again from where it is: the periods it missed are gone, and repaying them would be a burst of frames with no wait
// between them.

namespace Supersonic {

class FramePacer {
public:
    // The lowest cap there is. The loop takes at most 0.1 s of time from one frame and runs at most five ticks in it
    // (SupersonicApp.cpp), so at a 60 Hz tick a frame longer than 83 ms throws simulation time away: a cap near 12 would sit
    // on that edge, and one under it would run the game slow. 15 keeps four ticks to a frame.
    static constexpr int kLowestCapFps = 15;

    // The cap a request for `fps` becomes: 0 (none) for 0 or less, and never under kLowestCapFps otherwise.
    static int MendedCap(int fps);

    // The cap in frames a second, 0 for none. A different cap starts the schedule again; the same one keeps it.
    void SetCap(int fps);
    int Cap() const { return m_cap; }

    // Called once a frame, at the point the loop would wait, with the time now in seconds on any steady clock: how long to
    // wait before going on, from 0 to one period. Moves the schedule on, so each call is one frame. 0 with no cap, and for
    // the first frame under a new one.
    double SecondsToWait(double now);

private:
    int m_cap{0};
    bool m_started{false};
    double m_deadline{0.0};   // when the frame last asked about was due to start
};

} // namespace Supersonic
