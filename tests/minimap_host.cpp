// A host that runs the real SupersonicApp with a minimap on the HUD (card HS13): a procedural terrain baked once, a team's fog, a few hundred units as dots from a spatial index
// and the camera's outline on the floor, composed a few times a second and uploaded to the UI image store; a click on it (in a shown window) moves the camera there. The suite holds every picture
// and mapping; what it cannot say is how the picture looks on a real screen, whether a click lands where the eye says and what a composition and an upload cost a real machine.
//
//   minimap_host --scene assets/scenes/MainScene.scene --frames 600 [--window 1920x1080] [--gpu-timers] [--screenshot-ui shot.png]
//   SUPERSONIC_MINIMAP_HOST_SIZE=256    the picture's side in pixels (and on screen)
//   SUPERSONIC_MINIMAP_HOST_PERIOD=6    frames between compositions (6 is 10 Hz at 60 frames a second)
//   SUPERSONIC_MINIMAP_HOST_UNITS=300   how many units wander, half on each team
//
// Every entity it makes, the HUD's included, is made in OnAttach and never on first use: every entity is in the state hash, so a layer a game copies from here must make them
// at the same point on every peer and every replay.
// Run it as a packaged game (a copy beside a game.manifest saying "Game": true) to see the minimap in the game's own window: the editor draws the HUD in its viewport panel.
// It prints one `[MinimapHost]` line at the end: the median and worst time of a composition (the vision update, the index, the dots, the fog, the outline and the picture) and of
// an upload. It asserts nothing and is not in ctest.

#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/MinimapScene.hpp"
#include "core/SpatialIndex.hpp"
#include "core/SupersonicApp.hpp"
#include "core/ViewportInfo.hpp"
#include "core/VisionSystem.hpp"
#include "renderer/UIImageStore.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <optional>
#include <vector>

namespace {

// getenv is what MSVC calls unsafe (C4996, an error under /WX), so the Windows branch asks the other way.
long envNumber(const char* name, long fallback) {
#ifdef _WIN32
    char* text = nullptr;
    size_t length = 0;
    if (_dupenv_s(&text, &length, name) != 0) return fallback;
    const long number = text != nullptr && *text != '\0' ? std::atol(text) : fallback;
    std::free(text);
    return number;
#else
    const char* text = std::getenv(name);
    return text != nullptr && *text != '\0' ? std::atol(text) : fallback;
#endif
}

double median(std::vector<double>& values) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

class MinimapLayerHost final : public Supersonic::EngineLayer {
public:
    MinimapLayerHost(uint32_t side, long period, long units) : m_side(side), m_period(period), m_units(units) {}
    const char* Name() const override { return "Minimap"; }

    void OnAttach(entt::registry& registry) override {
        build(registry);
        // The HUD's entity, with no picture until the store makes one (a UIImageComponent with neither draws nothing).
        Supersonic::UIImageComponent image;
        image.anchor = Supersonic::UIAnchor::BottomRight;
        image.offset = {24.0f, 24.0f};
        image.size = {static_cast<float>(m_side), static_cast<float>(m_side)};
        m_entity = registry.create();
        registry.emplace<Supersonic::UIImageComponent>(m_entity, image);
    }

    void OnUpdate(entt::registry& registry, float) override {
        using namespace Supersonic;
        const auto* found = registry.ctx().find<UIImageStore*>();
        if (found == nullptr || *found == nullptr) return;
        UIImageStore& store = **found;
        wander(registry);
        click(registry);
        if (m_frame++ % m_period != 0) return;

        const auto start = Clock::now();
        VisionSystem::Update(registry);
        m_index.Rebuild(registry, m_movers, [](entt::entity) { return std::optional<SpatialShape>{SpatialShape{}}; });
        std::vector<MinimapDot> dots;
        MinimapScene::UnitDots(m_index, registry, [](const entt::registry& r, entt::entity e) {
            const uint32_t team = r.get<VisionComponent>(e).team;
            return std::optional<MinimapScene::MinimapMark>{MinimapScene::MinimapMark{team == 0 ? MinimapColour{80, 160, 255, 255} : MinimapColour{240, 70, 60, 255}, 2}};
        }, 0u, dots);
        MinimapImage fog;
        MinimapArea fogArea;
        MinimapScene::FogLayer(registry, 0, FogColours{}, true, fog, fogArea);
        std::vector<glm::vec3> outline;
        const CameraComponent camera = primaryCamera(registry);
        const auto* view = registry.ctx().find<ViewportInfo>();
        // The floor the scene draws is flat at 0 (the terrain here is only the map's), and the far corners of a level camera see sky: cut where the map can show them.
        if (view != nullptr) MinimapScene::CameraOnGround(camera, view->Size(), m_area, 0.0f, 50.0f, outline);
        MinimapImage picture;
        MinimapBuilder::Compose(m_mapping, {}, {{&m_terrain, m_area}, {&fog, fogArea}}, dots, {{outline, {255, 255, 255, 255}}}, picture);
        const auto composed = Clock::now();
        if (m_handle == 0) {
            m_handle = store.Create(picture.rgba.data(), picture.width, picture.height);
            if (m_handle == 0) return;
            if (auto* image = registry.try_get<UIImageComponent>(m_entity)) image->texture = m_handle;
        } else {
            store.Update(m_handle, picture.rgba.data(), picture.width, picture.height);
        }
        m_compose.push_back(std::chrono::duration<double, std::milli>(composed - start).count());
        m_upload.push_back(std::chrono::duration<double, std::milli>(Clock::now() - composed).count());
    }

    void OnDetach(entt::registry&) override {
        if (m_compose.empty()) {
            std::cout << "[MinimapHost] nothing was composed: run with --scene (a layer's OnUpdate runs in Play) and --frames N" << std::endl;
            return;
        }
        const size_t count = m_compose.size();
        const double compose = median(m_compose);
        const double upload = median(m_upload);
        std::cout << "[MinimapHost] picture " << m_side << "x" << m_side << ", " << m_units << " units, " << count << " compositions: composition median " << compose << " ms, worst "
                  << m_compose.back() << " ms; upload median " << upload << " ms, worst " << m_upload.back() << " ms" << std::endl;
    }

private:
    using Clock = std::chrono::steady_clock;

    // A procedural terrain 128 across about the origin, the vision grid over it and the units.
    void build(entt::registry& registry) {
        using namespace Supersonic;
        EntityIds::Attach(registry);
        const entt::entity ground = registry.create();
        registry.emplace<TransformComponent>(ground);
        auto& terrain = registry.emplace<HeightfieldColliderComponent>(ground);
        terrain.width = 129;
        terrain.depth = 129;
        terrain.heightScale = 8.0f;
        m_area.origin = {-64.0f, 0.0f, -64.0f};
        m_area.extent = {128.0f, 128.0f};
        VisionConfig vision;
        vision.bounds.origin = m_area.origin;
        vision.width = 128;
        vision.height = 128;
        vision.teams = 2;
        vision.period = 1;
        VisionSystem::Configure(registry, vision);
        VisionSystem::StampTerrain(registry);
        MinimapScene::BakeTerrain(registry, m_area, m_side, m_side, MinimapTerrainStyle::Default(), m_terrain);
        m_mapping = MinimapMapping(m_area, m_side, m_side);
        SpatialGrid::Config grid;
        grid.bounds.origin = m_area.origin;
        grid.bounds.cellSize = 2.0f;
        grid.width = 64;
        grid.height = 64;
        m_index.Configure(grid);
        for (long i = 0; i < m_units; ++i) {
            const entt::entity unit = registry.create();
            registry.emplace<TransformComponent>(unit);
            registry.emplace<VisionComponent>(unit, VisionComponent{static_cast<uint32_t>(i % 2), 9.0f, 1.7f});
            EntityIds::Assign(registry, unit);
            m_movers.push_back(unit);
        }
    }

    // Each unit on a circle of its own about its team's half.
    void wander(entt::registry& registry) {
        using namespace Supersonic;
        const float time = static_cast<float>(m_frame) / 60.0f;
        for (size_t i = 0; i < m_movers.size(); ++i) {
            auto* transform = registry.try_get<TransformComponent>(m_movers[i]);
            if (transform == nullptr) continue;
            const float spread = static_cast<float>(i % 37) * 1.3f + 3.0f;
            const float phase = static_cast<float>(i) * 0.71f + time * (0.2f + static_cast<float>(i % 5) * 0.05f);
            const float side = i % 2 == 0 ? -20.0f : 20.0f;
            transform->position = {side + std::cos(phase) * spread, 0.0f, std::sin(phase * 1.3f) * spread};
        }
    }

    // A press on the minimap moves the primary camera so that it looks at that point from as far as it was.
    void click(entt::registry& registry) {
        using namespace Supersonic;
        const bool down = Input::IsMouseButtonDown(0);
        const bool pressed = down && !m_down;
        m_down = down;
        const auto* view = registry.ctx().find<ViewportInfo>();
        if (!pressed || view == nullptr || !view->pointerOverGame || m_entity == entt::null) return;
        const std::optional<UIRect> shown = MinimapScene::ImageRect(registry, m_entity, view->rect);
        if (!shown) return;
        const auto point = MinimapScene::PickPoint(registry, m_mapping, *shown, {0.0f, 0.0f}, {1.0f, 1.0f}, Input::MousePosition());
        if (!point) return;
        std::cout << "[MinimapHost] clicked " << point->x << ", " << point->y << ", " << point->z << std::endl;
        for (auto [entity, camera] : registry.view<CameraComponent>().each()) {
            if (!camera.isPrimary) continue;
            const float height = std::max(camera.position.y - point->y, 1.0f);
            const float along = camera.front.y < -0.05f ? height / -camera.front.y : 30.0f;
            camera.position = *point - camera.front * along;
            break;
        }
    }

    static Supersonic::CameraComponent primaryCamera(entt::registry& registry) {
        for (auto [entity, camera] : registry.view<Supersonic::CameraComponent>().each()) {
            if (camera.isPrimary) return camera;
        }
        return {};
    }

    uint32_t m_side;
    long m_period;
    long m_units;
    bool m_down{false};
    long m_frame{0};
    uint64_t m_handle{0};
    entt::entity m_entity{entt::null};
    std::vector<entt::entity> m_movers;
    std::vector<double> m_compose;
    std::vector<double> m_upload;
    Supersonic::SpatialIndex m_index;
    Supersonic::MinimapArea m_area;
    Supersonic::MinimapMapping m_mapping;
    Supersonic::MinimapImage m_terrain;
};

} // namespace

int main(int argc, char** argv) {
    using namespace Supersonic;
    const auto options = LaunchOptions::Parse(argc, argv);
    if (!options.ok) {
        std::cerr << "[Host] " << options.error << std::endl;
        return EXIT_FAILURE;
    }
    try {
        SupersonicApp app(options);
        app.PushLayer(std::make_unique<MinimapLayerHost>(static_cast<uint32_t>(std::clamp(envNumber("SUPERSONIC_MINIMAP_HOST_SIZE", 256), 16L, 2048L)),
                                                         std::clamp(envNumber("SUPERSONIC_MINIMAP_HOST_PERIOD", 6), 1L, 600L),
                                                         std::clamp(envNumber("SUPERSONIC_MINIMAP_HOST_UNITS", 300), 0L, 10000L)));
        app.Run();
    } catch (const std::exception& e) {
        std::cerr << "[Host] " << e.what() << std::endl;
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
