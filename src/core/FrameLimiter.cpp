#include "core/FrameLimiter.hpp"

#include <algorithm>
#include <cstdio>
#include <thread>

#include "core/Log.hpp"
#include "platform/PreciseSleep.hpp"

namespace Supersonic {

FrameLimiter::FrameLimiter() {
    m_hooks.sleep = [](double seconds) { PreciseSleep::SleepSeconds(seconds); };
    m_hooks.calibrate = [] { return PreciseSleep::MeasureSleepOvershoots(8); };
    m_hooks.yield = [] { std::this_thread::yield(); };
}

FrameLimiter::FrameLimiter(Hooks hooks) : m_hooks(std::move(hooks)) {}

void FrameLimiter::SetLimit(uint32_t hz) {
    const uint32_t before = m_pacer.Limit();
    m_pacer.SetLimit(hz);
    if (m_pacer.Limit() != before) {
        // A new limit is a new run of frames: the summary counts from here, and the schedule has restarted (FramePacer::SetLimit).
        // What the last iteration SLEPT is kept: a game asks for the change at the top of the next iteration, before the loop feeds
        // DynamicResolution the delta that iteration measured, and that delta still contains the sleep. Forgetting it would hand the
        // controller the whole cap as if it were work on the one frame a settings row changes it.
        const double lastSleep = m_pacer.LastSleepSeconds();
        m_pacer.Reset(0.0);
        m_pacer.NoteSlept(lastSleep);
        m_spinNoted = false;
        if (m_pacer.Limit() != 0) {
            SUPERSONIC_LOG_INFO("FrameLimit") << "Frame limit " << m_pacer.Limit() << " Hz." << std::endl;
        } else {
            SUPERSONIC_LOG_INFO("FrameLimit") << "Frame limit off." << std::endl;
        }
    }
}

void FrameLimiter::calibrate() {
    m_calibrated = true;
    std::vector<double> overshoots = m_hooks.calibrate ? m_hooks.calibrate() : std::vector<double>();
    m_guard = FramePacer::GuardSeconds(overshoots);
    for (double& overshoot : overshoots) overshoot = std::max(0.0, overshoot);
    std::sort(overshoots.begin(), overshoots.end());
    if (!overshoots.empty()) {
        const std::size_t middle = overshoots.size() / 2;
        m_medianOvershoot = overshoots.size() % 2 == 1 ? overshoots[middle] : 0.5 * (overshoots[middle - 1] + overshoots[middle]);
        m_worstOvershoot = overshoots.back();
    }
    SUPERSONIC_LOG_INFO("FrameLimit") << "Frame limit calibration: " << overshoots.size() << " sleeps of 1 ms overshot by a median of "
                                      << m_medianOvershoot * 1000.0 << " ms (worst " << m_worstOvershoot * 1000.0 << " ms), so the guard is "
                                      << m_guard * 1000.0 << " ms: the wait stops sleeping that long before its deadline and spins the rest."
                                      << std::endl;
}

double FrameLimiter::EndOfFrame() {
    if (m_pacer.Limit() == 0 || !m_hooks.clock) {
        // No limit is no clock read, no calibration and no sleep: the default path costs nothing.
        m_pacer.NoteSlept(0.0);
        return 0.0;
    }
    // The calibration is the limiter's time and not the frame's work: eight 1 ms sleeps, 10 ms on a machine that sleeps well and
    // 125 ms on the stock Windows tick, once. The next iteration's delta contains it, so it is counted with the sleep and comes off
    // what DynamicResolution is fed (WorkSeconds), or one frame in its window would read as a hitch.
    double calibrationSeconds = 0.0;
    if (!m_calibrated) {
        const double calibrationStart = m_hooks.clock();
        calibrate();
        calibrationSeconds = std::max(0.0, m_hooks.clock() - calibrationStart);
    }

    const double now = m_hooks.clock();
    const double wait = m_pacer.SecondsToWait(now);
    double end = now;
    if (wait > 0.0) {
        const double interval = m_pacer.Interval();
        m_spinning = FramePacer::SpinOnly(m_guard, interval);
        if (m_spinning && !m_spinNoted) {
            m_spinNoted = true;
            SUPERSONIC_LOG_WARN("FrameLimit") << "Frame limit: sleep overshoots by " << m_medianOvershoot * 1000.0
                                              << " ms here, so a " << m_pacer.Limit() << " Hz limit (" << interval * 1000.0
                                              << " ms) is held by spinning, which costs a core." << std::endl;
        }
        const double deadline = now + wait;
        const double sleepFor = FramePacer::SleepSeconds(wait, m_guard, m_spinning);
        if (sleepFor > 0.0 && m_hooks.sleep) m_hooks.sleep(sleepFor);

        // The spin, to the deadline on the SAME clock the pacer was given, so the wait overshoots by a read and cannot
        // undershoot. Bounded: a clock that stopped would otherwise hold the process here for ever.
        double t = m_hooks.clock();
        const double giveUp = deadline + 0.5;
        while (t < deadline && t < giveUp) {
            if (m_hooks.yield) m_hooks.yield();
            t = m_hooks.clock();
        }
        end = t;
    }
    m_pacer.NoteSlept(end - now + calibrationSeconds, end);
    return end - now;
}

std::string FrameLimiter::Summary() const {
    if (m_pacer.Limit() == 0 || m_pacer.Calls() < 2) return {};
    char text[256];
    std::snprintf(text, sizeof(text),
                  "Frame limit %u Hz: %llu frames in %.3f s from the first frame to the last, mean %.3f ms, calibration %.2f ms, spinning %s",
                  m_pacer.Limit(), static_cast<unsigned long long>(m_pacer.Calls()), m_pacer.SpanSeconds(),
                  m_pacer.MeanFrameSeconds() * 1000.0, m_guard * 1000.0, m_spinning ? "yes" : "no");
    return text;
}

} // namespace Supersonic
