#include "core/Effects.hpp"

#include <cmath>

namespace Supersonic::Effects {

uint32_t LifetimeTicks(float seconds, float tickSeconds) {
    // `!(x > 0)` also reads a NaN as "not positive", so no comparison below meets one.
    if (!(tickSeconds > 0.0f) || !std::isfinite(tickSeconds)) return 1;
    if (!(seconds > 0.0f) || !std::isfinite(seconds)) return 1;
    // In double: the quotient of two floats is exact enough that "the nearest tick" does not depend on the platform's float
    // evaluation, and a seconds or a step the size of a denormal cannot overflow it into a value that cannot be cast.
    const double ticks = static_cast<double>(seconds) / static_cast<double>(tickSeconds) + 0.5;
    if (!(ticks < static_cast<double>(kMaxLifetimeTicks))) return kMaxLifetimeTicks;
    const uint32_t whole = static_cast<uint32_t>(std::floor(ticks));
    return whole < 1u ? 1u : whole;
}

} // namespace Supersonic::Effects
