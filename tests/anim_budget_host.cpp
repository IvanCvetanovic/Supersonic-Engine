// A host that runs the real SupersonicApp as a packaged game on tests/smoke/anim_budget.scene with the crowd's animation budget (card HS14) set from the environment,
// so that a scripted run can show the picture: sharing, posing on the job system and holding the units out of view draw what the unbudgeted run draws, and quantised,
// spread phases draw something else. A suite holds the matrices (tests/test_animbudget.cpp); only the real app has the renderer that publishes what it saw.
//
//   anim_budget_host [every engine argument: --hidden --frames N --fixed-step --window WxH --screenshot shot.png ...]
//   SUPERSONIC_ANIMBUDGET_HOST_SHARE=1       identical poses are one palette slot
//   SUPERSONIC_ANIMBUDGET_HOST_BUCKETS=<n>   quantise the phase into n buckets
//   SUPERSONIC_ANIMBUDGET_HOST_SPREAD=1      spread units over the buckets by id
//   SUPERSONIC_ANIMBUDGET_HOST_OFFSCREEN=<n> pose a unit out of view every nth frame (0: hold)
//   SUPERSONIC_ANIMBUDGET_HOST_PARALLEL=1    pose on the job system
//   SUPERSONIC_ANIMBUDGET_HOST_TIER=<distance>,<n>  pose a unit farther from the camera than distance every nth frame
//
// Run it from the repository's root. It prints, at the end, what the pose passes did:
//   [AnimBudgetHost] passes=<n> evaluated=<n> shared=<n> held=<n> parallel=<n>
// (totals over the passes it saw). It is built with the suites and is not one.

#include "core/AnimationBudget.hpp"
#include "core/GameRuntime.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SupersonicApp.hpp"

#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <string>

namespace {

std::string envText(const char* name, const char* fallback) {
#ifdef _WIN32
    std::string out;
    char* text = nullptr;
    size_t length = 0;
    if (_dupenv_s(&text, &length, name) == 0 && text != nullptr) out = text;
    std::free(text);
    return out.empty() ? std::string(fallback) : out;
#else
    const char* value = std::getenv(name);
    return value != nullptr && *value != '\0' ? std::string(value) : std::string(fallback);
#endif
}

uint32_t envNumber(const char* name, uint32_t fallback) {
    const std::string text = envText(name, "");
    return text.empty() ? fallback : static_cast<uint32_t>(std::strtoul(text.c_str(), nullptr, 10));
}

using namespace Supersonic;

class AnimBudgetLayer : public EngineLayer {
public:
    const char* Name() const override { return "AnimBudgetHost"; }

    // Before the first pose pass, so the whole run is under the budget.
    void OnAttach(entt::registry& registry) override {
        AnimationBudget& budget = AnimationBudget::Get(registry);
        budget.sharePoses = envNumber("SUPERSONIC_ANIMBUDGET_HOST_SHARE", 0) != 0;
        budget.phaseBuckets = envNumber("SUPERSONIC_ANIMBUDGET_HOST_BUCKETS", 0);
        budget.spreadPhases = envNumber("SUPERSONIC_ANIMBUDGET_HOST_SPREAD", 0) != 0;
        budget.offscreenInterval = envNumber("SUPERSONIC_ANIMBUDGET_HOST_OFFSCREEN", 1);
        budget.parallel = envNumber("SUPERSONIC_ANIMBUDGET_HOST_PARALLEL", 0) != 0;
        const std::string tier = envText("SUPERSONIC_ANIMBUDGET_HOST_TIER", "");
        const size_t comma = tier.find(',');
        if (comma != std::string::npos) {
            budget.tiers = {{std::strtof(tier.c_str(), nullptr), static_cast<uint32_t>(std::strtoul(tier.c_str() + comma + 1, nullptr, 10))}};
        }
    }

    // The stats of the pass of the frame before (the pose pass runs after the layers).
    void OnUpdate(entt::registry& registry, float) override { add(registry); }

    void OnDetach(entt::registry& registry) override {
        add(registry);
        std::cout << "[AnimBudgetHost] passes=" << m_passes << " evaluated=" << m_evaluated << " shared=" << m_shared << " held=" << m_held
                  << " parallel=" << m_parallel << std::endl;
    }

private:
    void add(entt::registry& registry) {
        const AnimationBudget* budget = registry.ctx().find<AnimationBudget>();
        if (budget == nullptr) return;
        const AnimationBudgetStats& stats = budget->stats;
        if (stats.evaluated == 0 && stats.shared == 0 && stats.held == 0) return;
        ++m_passes;
        m_evaluated += stats.evaluated;
        m_shared += stats.shared;
        m_held += stats.held;
        m_parallel += stats.parallel;
    }

    unsigned long long m_passes{0}, m_evaluated{0}, m_shared{0}, m_held{0}, m_parallel{0};
};

} // namespace

int main(int argc, char** argv) {
    const auto options = LaunchOptions::Parse(argc, argv);
    if (!options.ok) {
        std::cerr << "[Host] " << options.error << std::endl;
        return EXIT_FAILURE;
    }
    try {
        GameManifest manifest;
        manifest.isGame = true;
        manifest.title = "AnimBudgetHost";
        manifest.startupScene = "tests/smoke/anim_budget.scene";
        manifest.assetWatching = false;
        SupersonicApp app(options, &manifest);
        app.PushLayer(std::make_unique<AnimBudgetLayer>());
        app.Run();
    } catch (const std::exception& e) {
        std::cerr << "[Host] " << e.what() << std::endl;
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
