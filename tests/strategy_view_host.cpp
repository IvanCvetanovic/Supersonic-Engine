// A STRATEGY VIEW ON THE REAL WINDOW: a terrain with a walled gap and two teams of units, the engine's RTS camera, pointer selection, group orders, formations, routes, crowd
// avoidance and, on request, the fog of war. The app is a PACKAGED game (the HUD draws in the window and the layer's tick runs) whose world the layer builds in OnAttach, so it
// reads no scene. Not a suite and it asserts no time: what the calls compute is held by test_strategycamera, test_selection, test_formations, test_navagent, test_crowd, test_nav
// and test_vision; this is for a person's eyes and hands (docs/planning/2026-12-05-local-testing-queue.md).
//
//   left mouse   tap: select; double tap: every unit of that kind on screen; Shift: add or remove; drag at once: drag the ground; hold, then drag: a marquee
//   right mouse  click: order the selection to that ground; drag: turn the view (the camera's own)
//   camera       WASD, arrows, the screen edges, the wheel, a middle-button drag (StrategyCameraSystem::Drive, fly controls off)
//   Z X C V B    formation shape of the selection: line, column, wedge, box, circle     N break, M reform     F formations off or on     G crowd avoidance off or on
//   K / L / J    scenarios: the two teams cross / everybody to one point / team 0 through the gap
//   R            the routes (gold: the cells found; cyan: what smoothing kept)     T the marquee as world lines or as HUD elements     U view the other team
//   Y            the fog of war drawn or not (with SUPERSONIC_STRATEGY_HOST_FOG=1)     Ctrl+1..9 assign a control group, 1..9 recall it
//
// Environment: SUPERSONIC_STRATEGY_HOST_AUTO=1 (the orders are made by the tick's count, not by the pointer, so --record and --replay reproduce them), _FOG=1 (the team's vision,
// an overlay, hidden enemies and an enemy that shoots from inside the fog), _STRESS=1 (with FOG: a 256 x 256 vision grid and 300 more watchers, and the line at the end gives the
// time of an update and of a composition with its upload), _DRAG=1 (a marquee held on screen for a picture). One `[StrategyHost]` line when the run ends.
//
//   build/tests/strategy_view_host --window 1280x720            (SUPERSONIC_STRATEGY_HOST_FOG=1 for the fog)

#include "core/Components.hpp"
#include "core/CrowdAvoidance.hpp"
#include "core/EffectsWorld.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/Formations.hpp"
#include "core/GameRuntime.hpp"
#include "core/LaunchOptions.hpp"
#include "core/HeightmapTerrainSystem.hpp"
#include "core/Input.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/NavSystem.hpp"
#include "core/PointerGestures.hpp"
#include "core/ScreenOverlay.hpp"
#include "core/SelectionDraw.hpp"
#include "core/SelectionPick.hpp"
#include "core/SelectionSet.hpp"
#include "core/SpatialIndex.hpp"
#include "core/StrategyCameraSystem.hpp"
#include "core/SupersonicApp.hpp"
#include "core/TerrainPick.hpp"
#include "core/TransformSystem.hpp"
#include "core/UICanvas.hpp"
#include "core/ViewportInfo.hpp"
#include "core/VisionPresentation.hpp"
#include "core/WeaponEffects.hpp"
#include "core/WorldShapes.hpp"
#include "renderer/MeshRegistry.hpp"
#include "renderer/TextureRegistry.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

constexpr uint32_t kCells = 64;
const glm::vec3 kOrigin{-32.5f, 1.0f, -32.5f};   // the grid's outer corner; its height is where the routes are drawn (the hills reach 0.7)
constexpr int kTeamSize[2]{12, 6};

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

bool flag(const char* name) { return envText(name) == "1"; }

double median(std::vector<double> values) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

struct SelectAllButton {};

class StrategyHostLayer final : public EngineLayer {
public:
    const char* Name() const override { return "StrategyHost"; }

    void OnAttach(entt::registry& registry) override {
        m_auto = flag("SUPERSONIC_STRATEGY_HOST_AUTO");
        m_fog = flag("SUPERSONIC_STRATEGY_HOST_FOG");
        m_stress = m_fog && flag("SUPERSONIC_STRATEGY_HOST_STRESS");
        m_dragShown = flag("SUPERSONIC_STRATEGY_HOST_DRAG");
        m_bounds = NavBounds{kOrigin, 1.0f, NavBounds::Plane::XZ};
        m_world.bounds = m_bounds;
        m_world.grid = &m_grid;
        m_world.crowd = &m_crowd;

        m_camera = spawn(registry, "Camera", {0.0f, 24.0f, 21.0f});
        CameraComponent lens;
        lens.position = {0.0f, 24.0f, 21.0f};
        lens.yaw = -90.0f;
        lens.pitch = -48.0f;
        lens.flyControlsEnabled = false;
        lens.isPrimary = true;
        lens.updateCameraVectors();
        registry.emplace<CameraComponent>(m_camera, lens);
        m_settings.useBounds = true;
        m_settings.boundsMin = {-30.0f, -30.0f};
        m_settings.boundsMax = {30.0f, 30.0f};

        LightComponent sun;
        sun.direction = {0.5f, 1.0f, 0.35f};
        sun.intensity = 1.1f;
        registry.emplace<LightComponent>(spawn(registry, "Sun", {0.0f, 20.0f, 0.0f}), sun);

        const entt::entity ground = spawn(registry, "Ground", glm::vec3(0.0f));
        HeightfieldColliderComponent field;
        field.width = 65;
        field.depth = 65;
        field.heightScale = 0.35f;
        registry.emplace<HeightfieldColliderComponent>(ground, field);
        visual(registry, ground, HeightmapTerrainSystem::kPrimitive, {0.33f, 0.45f, 0.27f, 1.0f});

        // A wall across the middle with a gap of four cells in it, and three blocks to walk round.
        wall(registry, {-13.0f, 1.0f, 0.0f}, {22.0f, 3.0f, 1.0f});
        wall(registry, {13.0f, 1.0f, 0.0f}, {22.0f, 3.0f, 1.0f});
        wall(registry, {-7.0f, 1.0f, 8.0f}, {3.0f, 3.0f, 3.0f});
        wall(registry, {8.0f, 1.0f, -7.0f}, {4.0f, 3.0f, 2.0f});
        wall(registry, {2.0f, 1.0f, 5.0f}, {2.0f, 3.0f, 2.0f});

        TransformSystem::UpdateWorldTransforms(registry);
        m_grid.Resize(kCells, kCells);
        NavSystem::StampColliders(registry, m_bounds, m_grid);
        m_index.Configure({NavBounds{kOrigin, 2.0f, NavBounds::Plane::XZ}, 32, 32});

        for (int team = 0; team < 2; ++team) {
            for (int i = 0; i < kTeamSize[team]; ++i) {
                const glm::vec3 at(-6.6f + 2.4f * static_cast<float>(i % 6), 0.0f, (team == 0 ? 11.0f : -13.0f) + 2.0f * static_cast<float>(i / 6));
                m_units.push_back(unit(registry, team, i, at));
            }
        }
        for (entt::entity& line : m_marquee) {
            line = registry.create();
            registry.emplace<UIShapeComponent>(line).visible = false;
        }
        help(registry);
        if (m_fog) configureFog(registry);
    }

    void OnFixedUpdate(entt::registry& registry, float dt) override {
        ++m_tick;
        if (m_auto) autoOrders(registry);
        for (auto& order : m_orders) order(registry);
        m_orders.clear();
        m_formations.Update(registry, m_world, dt);
        NavAgentSystem::Update(registry, m_world, dt);
        if (!m_fog) return;
        const auto before = std::chrono::steady_clock::now();
        VisionSystem::Update(registry);
        m_visionMs.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - before).count());
        // Every second and a half an enemy shoots from where it stands, fogged or not: its muzzle flash belongs to it.
        if (m_tick % 90 == 0) {
            const entt::entity shooter = m_units[static_cast<size_t>(kTeamSize[0]) + (m_tick / 90) % static_cast<size_t>(kTeamSize[1])];
            const glm::vec3 at = registry.get<TransformComponent>(shooter).position + glm::vec3(0.0f, 1.2f, 0.6f);
            const entt::entity flash = WeaponEffects::Muzzle(registry, "assets/prefabs/weapons/muzzle_flash.prefab", at, {0.0f, 0.0f, 1.0f});
            if (flash != entt::null) EffectsWorld::For(registry).SetOwner(registry, flash, shooter);
        }
    }

    void OnUpdate(entt::registry& registry, float dt) override {
        const auto* viewport = registry.ctx().find<ViewportInfo>();
        auto** shapesSlot = registry.ctx().find<WorldShapes*>();
        if (viewport == nullptr || shapesSlot == nullptr) return;
        WorldShapes& shapes = **shapesSlot;

        StrategyCameraSystem::Drive(registry, m_camera, m_cameraState, m_settings, dt);
        const CameraComponent camera = registry.get<CameraComponent>(m_camera);
        m_index.Rebuild(registry, m_units, [&](entt::entity e) {
            return registry.get<VisionComponent>(e).team == m_viewTeam ? std::optional<SpatialShape>(SpatialShape{0.6f, 1u}) : std::nullopt;
        });
        m_selection.Prune(registry);
        keys(registry);
        pointer(registry, camera, *viewport, dt);

        std::vector<entt::entity> selected;
        m_selection.Entities(registry, selected);
        SelectionRingStyle ring;
        ring.color = {0.3f, 1.0f, 0.4f, 1.0f};
        SelectionDraw::Rings(shapes, registry, selected, ring, [](entt::entity) { return 0.7f; });
        orderLines(registry, shapes, selected);
        if (m_routes && m_routeGoal) drawRoute(registry, shapes);
        healthBars(registry, camera, *viewport);
        marquee(registry, shapes, camera, *viewport);
        if (m_fog) drawFog(registry);
    }

    void OnDetach(entt::registry& registry) override {
        std::vector<entt::entity> selected;
        m_selection.Entities(registry, selected);
        std::string formation = "none";
        for (uint32_t id : m_formations.Groups()) {
            const Formation* f = m_formations.Find(id);
            static const char* kStatus[]{"holding", "moving", "arrived", "stuck", "broken"};
            static const char* kShape[]{"line", "column", "wedge", "box", "circle", "custom"};
            formation = std::string(kShape[static_cast<int>(f->shape.shape)]) + "/" + kStatus[static_cast<int>(f->status)] + "/" + std::to_string(f->members.size());
        }
        std::printf("[StrategyHost] ticks=%llu units=%zu selected=%zu formation=%s route=%zu/%zu fog=%s hidden=%zu visionMs=%.3f composeUploadMs=%.3f\n",
                    static_cast<unsigned long long>(m_tick), m_units.size(), selected.size(), formation.c_str(), m_routeCells, m_routeSmoothed,
                    m_fog ? "on" : "off", m_hider.HiddenCount(), median(m_visionMs), median(m_fogMs));
        std::fflush(stdout);
    }

private:
    using Order = std::function<void(entt::registry&)>;

    // ---- building ------------------------------------------------------------------------------------------------------------------------------------------------
    static entt::entity spawn(entt::registry& registry, const char* name, const glm::vec3& position) {
        const entt::entity e = registry.create();
        registry.emplace<TagComponent>(e, TagComponent{name});
        registry.emplace<TransformComponent>(e).position = position;
        return e;
    }

    static void visual(entt::registry& registry, entt::entity e, const char* primitive, const glm::vec4& colour) {
        registry.emplace<MeshComponent>(e).primitiveType = primitive;
        registry.emplace<RenderableComponent>(e);
        registry.emplace<MaterialComponent>(e).albedoColor = colour;
    }

    static void wall(entt::registry& registry, const glm::vec3& centre, const glm::vec3& size) {
        const entt::entity e = spawn(registry, "Wall", centre);
        registry.get<TransformComponent>(e).scale = size;
        visual(registry, e, "Cube", {0.55f, 0.52f, 0.48f, 1.0f});
        registry.emplace<BoxColliderComponent>(e);
        registry.emplace<VisionBlockerComponent>(e, VisionBlockerComponent{{size.x * 0.5f, size.z * 0.5f}, size.y});
    }

    entt::entity unit(entt::registry& registry, int team, int index, const glm::vec3& at) {
        const entt::entity e = spawn(registry, team == 0 ? "Blue" : "Red", at);
        NavAgentComponent agent;
        agent.radius = 0.45f;
        registry.emplace<NavAgentComponent>(e, agent);
        registry.emplace<VisionComponent>(e, VisionComponent{static_cast<uint32_t>(team), 12.0f, 1.7f});
        EntityIds::Assign(registry, e);
        const entt::entity body = spawn(registry, "Body", {0.0f, 0.7f, 0.0f});
        registry.get<TransformComponent>(body).scale = {0.6f, 1.4f, 0.6f};
        registry.emplace<HierarchyComponent>(body, HierarchyComponent{e});
        visual(registry, body, "Cube", team == 0 ? glm::vec4(0.2f, 0.45f, 0.95f, 1.0f) : glm::vec4(0.9f, 0.25f, 0.2f, 1.0f));
        const entt::entity plate = spawn(registry, "Plate", {0.0f, 1.9f, 0.0f});
        registry.emplace<HierarchyComponent>(plate, HierarchyComponent{e});
        UITextComponent name;
        name.text = std::string(team == 0 ? "B" : "R") + std::to_string(index + 1);
        name.worldSpace = true;
        name.offset = {0.0f, -10.0f};
        name.fontSize = 18.0f;
        registry.emplace<UITextComponent>(plate, name);
        return e;
    }

    // A panel over a corner of the view: a press or a wheel on it must not reach the game.
    static void help(entt::registry& registry) {
        UIPanelComponent panel;
        panel.anchor = UIAnchor::TopLeft;
        panel.offset = {12.0f, 12.0f};
        panel.size = {900.0f, 96.0f};
        panel.color = {0.05f, 0.06f, 0.08f, 0.75f};
        panel.blocksGame = true;
        registry.emplace<UIPanelComponent>(registry.create(), panel);
        UITextComponent text;
        text.offset = {24.0f, 20.0f};
        text.fontSize = 18.0f;
        text.text = "LMB select (drag: pan, hold+drag: marquee)   RMB order / drag: turn   WASD edges wheel: camera\n"
                    "Z line  X column  C wedge  V box  B circle   N break  M reform   F formations  G crowd\n"
                    "K cross  L one point  J gap   R routes  T marquee style  U team  Y fog  H HUD off/on   Ctrl+1..9 / 1..9 groups";
        registry.emplace<UITextComponent>(registry.create(), text);
        // A button for HK15.03: with the HUD hidden (H), a click where it was is a click on the game.
        UIButtonComponent all;
        all.label = "Select blue";
        all.anchor = UIAnchor::BottomLeft;
        all.offset = {24.0f, 24.0f};
        all.size = {220.0f, 56.0f};
        all.fontSize = 22.0f;
        const entt::entity button = registry.create();
        registry.emplace<UIButtonComponent>(button, all);
        registry.emplace<SelectAllButton>(button);
    }

    // ---- orders, applied by the tick ------------------------------------------------------------------------------------------------------------------------------
    std::vector<entt::entity> teamUnits(entt::registry& registry, uint32_t team) const {
        std::vector<entt::entity> out;
        for (entt::entity e : m_units)
            if (registry.get<VisionComponent>(e).team == team) out.push_back(e);
        return out;
    }

    // The group these units are, or a new one of the current shape.
    uint32_t groupFor(entt::registry& registry, const std::vector<entt::entity>& units) {
        const uint32_t id = m_formations.GroupOf(EntityIds::Of(registry, units.front()));
        if (const Formation* f = m_formations.Find(id); f != nullptr && f->members.size() == units.size() &&
                std::all_of(units.begin(), units.end(), [&](entt::entity e) { return m_formations.GroupOf(EntityIds::Of(registry, e)) == id; })) {
            return id;
        }
        return m_formations.Form(registry, units, m_shape);
    }

    void orderMove(entt::registry& registry, const std::vector<entt::entity>& units, const glm::vec3& goal) {
        if (units.empty()) return;
        m_routeFrom = units.front();
        m_routeGoal = goal;
        if (m_formationsOn && units.size() > 1) {
            m_formations.Move(groupFor(registry, units), goal);
            return;
        }
        for (entt::entity e : units) {
            m_formations.Release(EntityIds::Of(registry, e));
            NavAgentSystem::MoveTo(registry, e, goal);
        }
    }

    void orderShape(const std::vector<entt::entity>& units, FormationShape shape) {
        m_orders.push_back([this, units, shape](entt::registry& registry) {
            m_shape.shape = shape;
            if (units.size() > 1) m_formations.SetShape(groupFor(registry, units), m_shape);
        });
    }

    void scenario(entt::registry& registry, char which) {
        const auto blue = teamUnits(registry, 0);
        const auto red = teamUnits(registry, 1);
        if (which == 'K') {
            orderMove(registry, red, {0.0f, 0.0f, 14.0f});
            orderMove(registry, blue, {0.0f, 0.0f, -14.0f});
        } else if (which == 'L') {
            for (entt::entity e : m_units) m_formations.Release(EntityIds::Of(registry, e));
            for (entt::entity e : m_units) NavAgentSystem::MoveTo(registry, e, {10.0f, 0.0f, 10.0f});
            m_routeGoal.reset();
        } else if (which == 'J') {
            orderMove(registry, blue, {0.0f, 0.0f, -18.0f});
        }
    }

    // With AUTO the orders come from the tick's count, so that a recording replays them and a run with no hands shows them.
    void autoOrders(entt::registry& registry) {
        const auto blue = teamUnits(registry, 0);
        if (m_tick == 2) {
            m_selection.ReplaceEntities(registry, blue);
            m_shape.shape = shapeFromEnvironment();
        }
        if (m_tick == 30) orderMove(registry, blue, {6.0f, 0.0f, -12.0f});
        if (m_tick == 900) scenario(registry, 'K');
    }

    static FormationShape shapeFromEnvironment() {
        const std::string name = envText("SUPERSONIC_STRATEGY_HOST_SHAPE");
        if (name == "line") return FormationShape::Line;
        if (name == "column") return FormationShape::Column;
        if (name == "box") return FormationShape::Box;
        if (name == "circle") return FormationShape::Circle;
        return FormationShape::Wedge;
    }

    // ---- input, once a frame -------------------------------------------------------------------------------------------------------------------------------------
    void keys(entt::registry& registry) {
        std::vector<entt::entity> selected;
        m_selection.Entities(registry, selected);
        const std::pair<int, FormationShape> shapes[]{{Key::Z, FormationShape::Line}, {Key::X, FormationShape::Column}, {Key::C, FormationShape::Wedge},
                                                      {Key::V, FormationShape::Box}, {Key::B, FormationShape::Circle}};
        for (const auto& [key, shape] : shapes)
            if (Input::WasKeyPressed(key)) orderShape(selected, shape);
        if (Input::WasKeyPressed(Key::N) && !selected.empty()) {
            m_orders.push_back([this, first = selected.front()](entt::registry& r) { m_formations.Break(m_formations.GroupOf(EntityIds::Of(r, first))); });
        }
        if (Input::WasKeyPressed(Key::M) && !selected.empty()) {
            m_orders.push_back([this, first = selected.front()](entt::registry& r) { m_formations.Reform(m_formations.GroupOf(EntityIds::Of(r, first))); });
        }
        if (Input::WasKeyPressed(Key::F)) m_orders.push_back([this](entt::registry&) { m_formationsOn = !m_formationsOn; });
        if (Input::WasKeyPressed(Key::G)) {
            m_orders.push_back([this](entt::registry&) { m_world.crowd = m_world.crowd != nullptr ? nullptr : &m_crowd; });
        }
        for (const auto& [key, which] : {std::pair{Key::K, 'K'}, std::pair{Key::L, 'L'}, std::pair{Key::J, 'J'}}) {
            if (Input::WasKeyPressed(key)) m_orders.push_back([this, which = which](entt::registry& r) { scenario(r, which); });
        }
        if (Input::WasKeyPressed(Key::H)) {
            auto* settings = registry.ctx().find<UICanvas::UIHudSettings>();
            if (settings == nullptr) settings = &registry.ctx().emplace<UICanvas::UIHudSettings>();
            settings->visible = !settings->visible;
        }
        for (const auto [entity, button] : registry.view<SelectAllButton, UIButtonComponent>().each()) {
            if (button.clicked) m_orders.push_back([this](entt::registry& r) { m_selection.ReplaceEntities(r, teamUnits(r, 0)); });
        }
        if (Input::WasKeyPressed(Key::R)) m_routes = !m_routes;
        if (Input::WasKeyPressed(Key::T)) m_hudMarquee = !m_hudMarquee;
        if (Input::WasKeyPressed(Key::Y)) m_fogDrawn = !m_fogDrawn;
        if (Input::WasKeyPressed(Key::U)) {
            m_viewTeam = 1u - m_viewTeam;
            m_selection.Clear();
        }
        const bool control = Input::IsKeyDown(Key::LeftControl) || Input::IsKeyDown(Key::RightControl);
        for (int slot = 1; slot <= 9; ++slot) {
            if (!Input::WasKeyPressed(Key::Num0 + slot)) continue;
            if (control) m_groups.Assign(slot, m_selection);
            else m_groups.Recall(slot, registry, m_selection);
        }
    }

    void pointer(entt::registry& registry, const CameraComponent& camera, const ViewportInfo& viewport, float dt) {
        const UIRect view = viewport.rect;
        const bool shift = Input::IsKeyDown(Key::LeftShift) || Input::IsKeyDown(Key::RightShift);
        SelectionFilter filter;
        filter.centreOffset = {0.0f, 0.7f, 0.0f};

        std::vector<GestureEvent> events;
        UpdateFromInput(m_gestures, registry, dt, events);
        std::vector<entt::entity> picked;
        for (const GestureEvent& event : events) {
            if (event.type == GestureEvent::Type::Tap) {
                const auto hit = SelectionPick::ClickPickAt(m_index, registry, camera, view, event.position, filter);
                if (!hit) {
                    if (!shift) m_selection.Clear();
                } else if (event.taps >= 2) {
                    SelectionPick::SameTypeOnScreen(m_index, registry, camera, view, hit->entity,
                                                    [&](entt::entity e) { return static_cast<uint64_t>(registry.get<VisionComponent>(e).team); }, picked, filter);
                    m_selection.ReplaceEntities(registry, picked);
                } else if (shift) {
                    m_selection.ToggleEntity(registry, hit->entity);
                } else {
                    m_selection.ReplaceEntities(registry, std::vector<entt::entity>{hit->entity});
                }
            } else if (event.type == GestureEvent::Type::DragBegin || event.type == GestureEvent::Type::DragMove) {
                m_boxing = event.held;
                m_boxFrom = event.start;
                m_boxTo = event.position;
                if (!event.held) pan(camera, view, event.position - event.delta, event.position);
            } else if (event.type == GestureEvent::Type::DragEnd) {
                if (m_boxing && !event.cancelled) {
                    SelectionPick::BoxPick(m_index, registry, camera, view, m_boxFrom, event.position, picked, filter);
                    if (shift) m_selection.AddEntities(registry, picked);
                    else m_selection.ReplaceEntities(registry, picked);
                }
                m_boxing = false;
            }
        }

        // The right button: a click orders, a drag is the camera's turn.
        if (Input::WasPressed("AltFire")) m_rightAt = Input::MousePosition();
        if (Input::WasReleased("AltFire") && glm::length(Input::MousePosition() - m_rightAt) < 8.0f && viewport.pointerOverGame) {
            const Ray ray = Raycast::ScreenPointToRay(viewport.ToLocal(Input::MousePosition()), viewport.Size(), camera);
            if (const auto ground = TerrainPick::GroundPoint(registry, ray, 0.0f, 500.0f)) {
                std::vector<entt::entity> selected;
                m_selection.Entities(registry, selected);
                m_orders.push_back([this, selected, goal = ground->point](entt::registry& r) { orderMove(r, selected, goal); });
            }
        }
    }

    // A quick drag moves the ground with the pointer, as the camera's own middle-button drag does.
    void pan(const CameraComponent& camera, const UIRect& view, const glm::vec2& before, const glm::vec2& now) {
        const auto offset = StrategyCamera::DragOffset(camera, view.size(), before - view.min, now - view.min, m_cameraState.focus.y);
        if (!offset) return;
        const glm::vec3 flat(offset->x, 0.0f, offset->z);
        m_cameraState.focus += flat;
        m_cameraState.focusGoal += flat;
    }

    // ---- drawing ------------------------------------------------------------------------------------------------------------------------------------------------
    void orderLines(const entt::registry& registry, WorldShapes& shapes, const std::vector<entt::entity>& selected) const {
        OrderLineStyle style;
        style.color = {0.4f, 1.0f, 0.5f, 0.7f};
        std::vector<glm::vec3> path;
        for (entt::entity e : selected) {
            const auto& agent = registry.get<NavAgentComponent>(e);
            if (agent.state.status != NavAgentComponent::Status::Moving) continue;
            path.assign(1, registry.get<TransformComponent>(e).position);
            for (size_t i = agent.state.cursor; i < agent.state.path.size(); ++i) path.push_back(agent.state.path[i]);
            if (path.size() == 1) path.push_back(agent.state.target);
            SelectionDraw::OrderLine(shapes, path, style);
        }
    }

    // The two routes of one FindRoute: the cells it found (gold) and what smoothing kept of them (cyan), from the first ordered unit to the ordered point.
    void drawRoute(const entt::registry& registry, WorldShapes& shapes) {
        if (!registry.valid(m_routeFrom)) return;
        const NavRoute route = NavSystem::FindRoute(m_grid, m_bounds, registry.get<TransformComponent>(m_routeFrom).position, *m_routeGoal, &m_buffers);
        if (!route.found) return;
        m_routeCells = route.cells.size();
        m_routeSmoothed = route.smoothed.size();
        NavSystem::DrawPath(m_bounds, route.cells, shapes);
        NavSystem::DrawPath(m_bounds, route.smoothed, shapes, glm::vec4(0.2f, 0.9f, 1.0f, 1.0f));
    }

    // A bar over every unit, the fill a fixed share of its own; a hidden unit's bar is not drawn (the engine asks the fog).
    void healthBars(entt::registry& registry, const CameraComponent& camera, const ViewportInfo& viewport) {
        auto** overlay = registry.ctx().find<ScreenOverlay*>();
        if (overlay == nullptr) return;
        int index = 0;
        for (entt::entity e : m_units) {
            const float share = 0.35f + 0.1f * static_cast<float>(index++ % 7);
            SelectionDraw::HealthBar(**overlay, registry, camera, viewport.rect, e, registry.get<TransformComponent>(e).position + glm::vec3(0.0f, 1.9f, 0.0f), share);
        }
    }

    void marquee(entt::registry& registry, WorldShapes& shapes, const CameraComponent& camera, const ViewportInfo& viewport) {
        for (entt::entity e : m_marquee) registry.get<UIShapeComponent>(e).visible = false;
        glm::vec2 from = m_boxFrom;
        glm::vec2 to = m_boxTo;
        if (m_dragShown) {
            from = viewport.rect.min + viewport.Size() * glm::vec2(0.34f, 0.52f);
            to = viewport.rect.min + viewport.Size() * glm::vec2(0.66f, 0.86f);
        } else if (!m_boxing) {
            return;
        }
        const glm::vec4 colour(0.9f, 0.95f, 1.0f, 1.0f);
        if (!m_hudMarquee) {
            SelectionDraw::Marquee(shapes, camera, viewport.rect, from, to, colour);
            return;
        }
        MarqueeStyle style;
        style.color = colour;
        const auto lines = SelectionDraw::MarqueeShapes(registry, viewport.rect, from, to, style);
        for (size_t i = 0; i < m_marquee.size(); ++i) registry.get<UIShapeComponent>(m_marquee[i]) = lines[i];
    }

    // ---- the fog of war ----------------------------------------------------------------------------------------------------------------------------------------
    void configureFog(entt::registry& registry) {
        const uint32_t cells = m_stress ? 256u : kCells;
        VisionConfig config;
        config.bounds = NavBounds{kOrigin, 64.0f / static_cast<float>(cells), NavBounds::Plane::XZ};
        config.width = cells;
        config.height = cells;
        config.period = 6;   // every watcher looks ten times a second
        VisionSystem::Configure(registry, config);
        VisionSystem::StampTerrain(registry);
        if (m_stress) {
            std::mt19937 generator(7);
            std::uniform_real_distribution<float> place(-28.0f, 28.0f);
            for (int i = 0; i < 300; ++i) {
                const float x = place(generator);
                const float z = place(generator);
                const entt::entity e = spawn(registry, "Watcher", {x, 0.0f, z});
                registry.emplace<VisionComponent>(e, VisionComponent{static_cast<uint32_t>(i % 2), 12.0f, 1.7f});
                EntityIds::Assign(registry, e);
            }
        }
        m_hider.extras = FogExtras{true, true, true, true};
        m_overlay = spawn(registry, "Fog", glm::vec3(0.0f));
        registry.emplace<MeshComponent>(m_overlay).meshKey = "strategy.fog";
        registry.emplace<RenderableComponent>(m_overlay);
        MaterialComponent material;   // the picture is named once it has been uploaded: a name nothing is under yet would be cached as a missing file
        material.transparent = true;
        material.unlit = true;
        registry.emplace<MaterialComponent>(m_overlay, material);
    }

    // The team's picture of the field into a texture, and the overlay mesh that shows it, when the store has looked again.
    void drawFog(entt::registry& registry) {
        m_hider.Apply(registry, m_viewTeam);
        auto** meshes = registry.ctx().find<MeshRegistry*>();
        auto** textures = registry.ctx().find<TextureRegistry*>();
        const VisionState* state = VisionSystem::Find(registry);
        if (meshes == nullptr || textures == nullptr || state == nullptr) return;
        registry.get<RenderableComponent>(m_overlay).isVisible = m_fogDrawn;
        if (state->Updates() == m_composed && m_composedTeam == m_viewTeam) return;
        if (state->Updates() < m_composed + 6 && m_composedTeam == m_viewTeam) return;
        const auto before = std::chrono::steady_clock::now();
        if (!ComposeFog(*state, m_viewTeam, FogColours{}, true, m_image)) return;
        if (!m_texture) {
            m_texture = (*textures)->UploadRGBA("srgb:strategy.fog", m_image.rgba.data(), m_image.width, m_image.height, true, vk::Filter::eLinear,
                                                vk::SamplerAddressMode::eClampToEdge, false);
            registry.get<MaterialComponent>(m_overlay).albedoTexturePath = "strategy.fog";
        } else {
            (*textures)->ReplaceRGBA(*m_texture, m_image.rgba.data(), m_image.width, m_image.height, true);
        }
        m_fogMs.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - before).count());
        if ((*meshes)->Find("strategy.fog") == MeshRegistry::kInvalidMesh) {
            MeshData mesh;
            BuildFogOverlayMesh(*state, 0.12f, mesh);
            (*meshes)->Upload("strategy.fog", mesh);
        }
        m_composed = state->Updates();
        m_composedTeam = m_viewTeam;
    }

    bool m_auto{false};
    bool m_fog{false};
    bool m_stress{false};
    uint64_t m_tick{0};

    NavBounds m_bounds{};
    NavGrid m_grid;
    NavGrid::PathBuffers m_buffers;
    NavAgentWorld m_world{};
    FormationStore m_formations;
    FormationTemplate m_shape{FormationShape::Wedge, 1.6f};
    bool m_formationsOn{true};
    CrowdStore m_crowd;

    entt::entity m_camera{entt::null};
    StrategyCameraSettings m_settings{};
    StrategyCameraState m_cameraState{};

    std::vector<entt::entity> m_units;
    SpatialIndex m_index;
    SelectionSet m_selection;
    ControlGroups m_groups;
    PointerGestures m_gestures;
    std::vector<Order> m_orders;
    uint32_t m_viewTeam{0};

    bool m_dragShown{false};
    bool m_boxing{false};
    bool m_hudMarquee{false};
    glm::vec2 m_boxFrom{0.0f};
    glm::vec2 m_boxTo{0.0f};
    glm::vec2 m_rightAt{0.0f};
    std::array<entt::entity, 4> m_marquee{entt::null, entt::null, entt::null, entt::null};

    bool m_routes{true};
    entt::entity m_routeFrom{entt::null};
    std::optional<glm::vec3> m_routeGoal;
    size_t m_routeCells{0};
    size_t m_routeSmoothed{0};

    bool m_fogDrawn{true};
    FogHider m_hider;
    entt::entity m_overlay{entt::null};
    FogImage m_image;
    std::optional<uint32_t> m_texture;
    uint64_t m_composed{0};
    uint32_t m_composedTeam{0};
    std::vector<double> m_visionMs;
    std::vector<double> m_fogMs;
};

}  // namespace

int main(int argc, char** argv) {
    const LaunchOptions options = LaunchOptions::Parse(argc, argv);
    if (!options.error.empty() || options.headless) {
        std::fprintf(stderr, "[Host] %s\n", options.headless ? "this host draws a window; --headless does not apply to it" : options.error.c_str());
        return 2;
    }
    GameManifest manifest;
    manifest.isGame = true;
    manifest.startupScene.clear();
    manifest.title = "Strategy view";
    try {
        SupersonicApp app(options, &manifest);
        app.PushLayer(std::make_unique<StrategyHostLayer>());
        app.Run();
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[Host] fatal: %s\n", error.what());
        return 1;
    }
}
