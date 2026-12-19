#include "core/PresentationRandom.hpp"

#include "core/RandomService.hpp"

namespace Supersonic::PresentationRandom {

uint64_t Key(uint64_t cueId, uint64_t counter, uint64_t callerKey, uint64_t ordinal) {
    uint64_t key = RandomService::Hash(cueId, counter);
    key = RandomService::Hash(key, callerKey);
    return RandomService::Hash(key, ordinal);
}

uint64_t Draw(uint64_t key, uint32_t drawIndex) {
    return RandomService::Hash(key, drawIndex);
}

uint32_t Below(uint64_t bits, uint32_t total) {
    const uint64_t high = bits >> 32;
    return static_cast<uint32_t>((high * static_cast<uint64_t>(total)) >> 32);
}

float Lerp(float lo, float hi, uint64_t bits) {
    if (!(hi > lo)) return lo;
    const double unit = static_cast<double>(RandomService::UnitFloat(bits));
    return static_cast<float>(static_cast<double>(lo) + (static_cast<double>(hi) - static_cast<double>(lo)) * unit);
}

} // namespace Supersonic::PresentationRandom
