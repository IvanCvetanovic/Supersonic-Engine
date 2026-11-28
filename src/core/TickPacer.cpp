#include "core/TickPacer.hpp"

#include <algorithm>

namespace Supersonic {

void TickPacer::BeginFrame(float delta, float gameTick) {
    m_gameTick = gameTick;
    m_ticks = 0;
    m_dropped = 0.0;
    m_accumulator += delta;
}

bool TickPacer::NextTick() const {
    return m_accumulator >= m_gameTick && m_ticks < kMaxTicksPerFrame;
}

void TickPacer::EndTick() {
    m_accumulator -= m_gameTick;
    ++m_ticks;
}

void TickPacer::EndFrame() {
    // What the loop could not run, DROPPED AND COUNTED rather than dropped in silence.
    //
    // There is no third option: catching up under sustained load never catches up, and this is the
    // guard against that. What was wrong before was not the drop but that nothing recorded it - a
    // machine that could not keep up ran every mission timer short and said nothing to anyone.
    if (m_ticks == kMaxTicksPerFrame && m_accumulator > 0.0f) {
        m_dropped = static_cast<double>(m_accumulator);
        m_accumulator = 0.0f;
    }

    // HOW FAR INTO THE NEXT TICK THIS FRAME IS. Written after the drop, because it is exactly the
    // remainder the loop could not consume.
    m_alpha = m_gameTick > 0.0f ? std::clamp(m_accumulator / m_gameTick, 0.0f, 1.0f) : 0.0f;
}

void TickPacer::Reset() {
    m_accumulator = 0.0f;
}

} // namespace Supersonic
