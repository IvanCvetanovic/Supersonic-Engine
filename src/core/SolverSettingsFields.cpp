#include "core/SolverSettingsFields.hpp"

#include <cmath>
#include <cstdio>

namespace Supersonic {

float SolverFieldValue(const SolverField& field, const SolverSettings& settings) {
    return field.integer != nullptr ? static_cast<float>(settings.*field.integer) : settings.*field.real;
}

bool SolverFieldIsDefault(const SolverField& field, const SolverSettings& settings) {
    const SolverSettings defaults;
    return field.integer != nullptr ? settings.*field.integer == defaults.*field.integer : settings.*field.real == defaults.*field.real;
}

void ResetSolverField(const SolverField& field, SolverSettings& settings) {
    const SolverSettings defaults;
    if (field.integer != nullptr) {
        settings.*field.integer = defaults.*field.integer;
    } else {
        settings.*field.real = defaults.*field.real;
    }
}

size_t SolverFieldsChanged(const SolverSettings& settings, bool advancedOnly) {
    size_t changed = 0;
    for (const SolverField& field : kSolverFields) {
        if ((!advancedOnly || field.advanced) && !SolverFieldIsDefault(field, settings)) ++changed;
    }
    return changed;
}

SolverRate EffectiveSolverRate(const SolverSettings& settings, float gameTick) {
    const SolverSettings::Substep plan = settings.Substeps(gameTick);
    const float tick = plan.step * static_cast<float>(plan.count);
    return {1.0f / tick, plan.count, 1.0f / plan.step};
}

std::string FormatSolverRate(const SolverSettings& settings, float gameTick) {
    const SolverRate rate = EffectiveSolverRate(settings, gameTick);
    const float asked = settings.Sanitised().stepHz;
    char line[200];
    std::snprintf(line, sizeof(line), "Game tick %.1f Hz. Solver: %d step%s a tick, %.1f Hz", rate.tickHz, rate.steps, rate.steps == 1 ? "" : "s", rate.stepHz);
    std::string text = line;
    if (std::abs(rate.stepHz - asked) > 0.05f) {
        std::snprintf(line, sizeof(line), " (asked for %.1f Hz: the tick is shared out in whole steps)", asked);
        text += line;
    }
    return text + ".";
}

std::string SolverGroupTitle(const SolverSettings& settings) {
    const size_t changed = SolverFieldsChanged(settings);
    return changed == 0 ? std::string("Solver") : "Solver (" + std::to_string(changed) + " changed)";
}

} // namespace Supersonic
