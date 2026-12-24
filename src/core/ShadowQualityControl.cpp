#include "core/ShadowQualityControl.hpp"

#include <cmath>

namespace Supersonic {

void ShadowQualityControl::RequestDistanceCap(float units) { m_distanceCap = (std::isfinite(units) && units > 0.0f) ? units : 0.0f; }

bool ShadowQualityControl::TakeRequest(uint32_t* sun, uint32_t* lamps) {
    if (!m_pending) return false;
    m_pending = false;
    if (sun != nullptr) *sun = m_sun;
    if (lamps != nullptr) *lamps = m_lamps;
    return true;
}

} // namespace Supersonic
