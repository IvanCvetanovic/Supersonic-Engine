// A DATA ASSET READ IN A TICK (HU16): a headless program whose layer reads a `.dataasset` in OnFixedUpdate and moves an entity by what it says, so that a run recorded on one machine
// and replayed on another shows whether the two computed with the same file (BK.HU16.02, docs/planning/2026-12-05-local-testing-queue.md). Not a suite: test_dataasset holds the
// reading and the recording's `data` lines; this is for running the two halves on two machines.
//
//   data_tick_host --scene assets/scenes/MainScene.scene --frames 600 --record data.replay
//   data_tick_host --scene assets/scenes/MainScene.scene --replay data.replay
//   SUPERSONIC_DATA_HOST_FILE=<path>   the data asset (default tests/fixtures/data/mover.dataasset, run from the repository root)
//
// The type `mover` has two floats, `speed` (metres a second) and `turn` (radians a second). One `[DataHost]` line at the end gives where the entity got to; the replay's own
// lines say whether it was reproduced, and name the file when its contents differ from the recording's.

#include "core/Components.hpp"
#include "core/DataAssetRegistry.hpp"
#include "core/DataSchema.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/HeadlessRun.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SimulationHost.hpp"

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>

using namespace Supersonic;

namespace {

// getenv is what MSVC calls unsafe (C4996, an error under /WX), so the Windows branch asks the other way.
std::string envText(const char* name) {
#ifdef _WIN32
    std::string out;
    char* text = nullptr;
    size_t length = 0;
    if (_dupenv_s(&text, &length, name) == 0 && text != nullptr) out = text;
    std::free(text);
    return out;
#else
    const char* text = std::getenv(name);
    return text != nullptr ? text : "";
#endif
}

class DataTickLayer final : public EngineLayer {
public:
    explicit DataTickLayer(std::string path) : m_path(std::move(path)) {}
    const char* Name() const override { return "DataTick"; }

    void OnAttach(entt::registry& registry) override {
        // Filled one field at a time: GCC 15 warns (maybe-uninitialized, inside std::variant) on a braced list of fields.
        DataSchema mover{"mover", {}};
        mover.fields.push_back({"speed", 0.0f});
        mover.fields.push_back({"turn", 0.0f});
        DataTypes::Register(std::move(mover));
        m_entity = registry.create();
        registry.emplace<TagComponent>(m_entity, "Mover");
        registry.emplace<TransformComponent>(m_entity);
        EntityIds::Assign(registry, m_entity);
    }

    void OnFixedUpdate(entt::registry& registry, float deltaTime) override {
        const DataAsset* mover = DataAssetRegistry::For(registry).Get(m_path);
        if (mover == nullptr || !registry.valid(m_entity)) return;
        auto& transform = registry.get<TransformComponent>(m_entity);
        transform.position.x += mover->Get<float>("speed") * deltaTime;
        transform.rotation.y += mover->Get<float>("turn") * deltaTime;
        ++m_ticks;
    }

    void OnDetach(entt::registry& registry) override {
        const float x = registry.valid(m_entity) ? registry.get<TransformComponent>(m_entity).position.x : 0.0f;
        std::printf("[DataHost] ticks=%llu x=%.9g file=%s\n", static_cast<unsigned long long>(m_ticks), static_cast<double>(x), m_path.c_str());
        std::fflush(stdout);
    }

private:
    std::string m_path;
    entt::entity m_entity{entt::null};
    unsigned long long m_ticks{0};
};

} // namespace

int main(int argc, char** argv) {
    auto options = LaunchOptions::Parse(argc, argv);
    if (!options.ok) {
        std::cerr << "[DataHost] " << options.error << std::endl;
        return 2;
    }
    options.headless = true;
    const std::string path = envText("SUPERSONIC_DATA_HOST_FILE");
    const std::string file = !path.empty() ? path : "tests/fixtures/data/mover.dataasset";
    return RunHeadless(options, nullptr, [&file](SimulationHost& host) { host.PushLayer(std::make_unique<DataTickLayer>(file)); });
}
