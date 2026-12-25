#include "core/StateBreakdown.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace Supersonic::StateHash {

namespace {

// FNV-1a, as StateHash mixes (core/StateHash.cpp). A second copy on purpose: Recompose is an oracle for the fold, and it is held to
// Compute by the suite, so a difference between the two copies is a red test and not a silent one.
uint64_t mix(uint64_t hash, const void* data, size_t bytes) {
    const auto* input = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < bytes; ++i) {
        hash ^= input[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

uint64_t mixFields(uint64_t hash, const std::vector<Field>& fields) {
    for (const Field& field : fields) {
        if (field.mixed) hash = mix(hash, field.bytes.data(), field.bytes.size());
    }
    return hash;
}

// Where a contributor's chain starts (core/StateHash.cpp): the seed every chain starts from, then its name.
constexpr uint64_t kContributorSeed = 1469598103934665603ull;

} // namespace

std::string EntityKeyText(bool hasId, uint64_t key) { return (hasId ? "id:" : "slot:") + std::to_string(key); }

uint64_t Recompose(const EntityState& entity) { return mixFields(entity.seed, entity.fields); }

uint64_t Recompose(const StateBreakdown& breakdown) {
    uint64_t total = 0;
    for (const EntityState& entity : breakdown.entities) total += Recompose(entity);
    const uint64_t entities = breakdown.entities.size();
    uint64_t hash = mix(total, &entities, sizeof(entities));

    for (const WorldTerm& term : breakdown.world) hash = mixFields(hash, term.fields);

    if (!breakdown.contributors.empty()) {
        uint64_t gameTotal = 0;
        for (const ContributorState& contributor : breakdown.contributors) {
            gameTotal += mixFields(mix(kContributorSeed, contributor.name.data(), contributor.name.size()), contributor.writes);
        }
        const uint64_t count = breakdown.contributors.size();
        hash = mix(hash, &gameTotal, sizeof(gameTotal));
        hash = mix(hash, &count, sizeof(count));
    }
    return hash;
}

} // namespace Supersonic::StateHash
