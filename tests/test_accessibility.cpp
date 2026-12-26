// Accessibility (HU10, core/Accessibility.hpp): text scale, reduce-motion, the flash limit, hold-to-toggle, captions and their persistence. No device: the HUD is drawn by
// an ImGui context with no backend (test_touch's and test_localisation's way), sound by a headless audio engine.

#include "TestHarness.hpp"

#include "core/Accessibility.hpp"
#include "core/Application.hpp"
#include "core/CameraFeel.hpp"
#include "core/CameraPresentation.hpp"
#include "core/CameraRig3D.hpp"
#include "core/Components.hpp"
#include "core/EffectsWorld.hpp"
#include "core/EngineLayer.hpp"
#include "core/HeadlessRun.hpp"
#include "core/Input.hpp"
#include "core/InputMap.hpp"
#include "core/InputRecording.hpp"
#include "core/LaunchOptions.hpp"
#include "core/PlayMode.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/StrategyCamera.hpp"
#include "core/StrategyCameraSystem.hpp"
#include "core/TouchControls.hpp"
#include "core/UICanvas.hpp"
#include "core/UIInput.hpp"
#include "core/UISystem.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

// ============================================ A frame of the HUD ========================================================================

// A context with no graphics backend: RendererHasTextures is the whole of what a backend has to provide for the draw data to be made on the CPU.
struct HeadlessImGui {
    HeadlessImGui() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1920.0f, 1080.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
    }
    ~HeadlessImGui() { ImGui::DestroyContext(); }
    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;
};

const UIRect kScreen{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)};

struct Drawn {
    std::vector<std::pair<glm::vec2, ImU32>> vertices;
    std::optional<UIRect> boundsOf(ImU32 colour) const {
        std::optional<UIRect> out;
        for (const auto& [p, c] : vertices) {
            if (c != colour) continue;
            if (!out) out = UIRect{p, p};
            out->min = glm::min(out->min, p);
            out->max = glm::max(out->max, p);
        }
        return out;
    }
    float widthOf(ImU32 colour) const {
        const auto box = boundsOf(colour);
        return box ? box->size().x : 0.0f;
    }
    float heightOf(ImU32 colour) const {
        const auto box = boundsOf(colour);
        return box ? box->size().y : 0.0f;
    }
};

Drawn draw(entt::registry& registry) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(1920.0f, 1080.0f));
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground);
    UICanvas::UIPointer pointer;
    pointer.position = glm::vec2(-4000.0f);
    UISystem::Render(registry, kScreen, pointer, UICanvas::UIKeyboard{}, glm::mat4(1.0f));
    ImGui::End();
    ImGui::Render();
    Drawn out;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        for (const ImDrawVert& v : data->CmdLists[list]->VtxBuffer) out.vertices.emplace_back(glm::vec2(v.pos.x, v.pos.y), v.col);
    }
    return out;
}

constexpr ImU32 kLabel = IM_COL32(11, 222, 33, 255);
constexpr ImU32 kCaption = IM_COL32(33, 11, 222, 255);
constexpr ImU32 kBox = IM_COL32(99, 98, 97, 255);
constexpr ImU32 kToggle = IM_COL32(222, 33, 11, 255);
constexpr ImU32 kPlaceholder = IM_COL32(1, 188, 190, 255);
constexpr ImU32 kTouch = IM_COL32(250, 1, 250, 255);

glm::vec4 toVec4(ImU32 color) {
    return glm::vec4(static_cast<float>((color >> IM_COL32_R_SHIFT) & 0xFF) / 255.0f, static_cast<float>((color >> IM_COL32_G_SHIFT) & 0xFF) / 255.0f,
                     static_cast<float>((color >> IM_COL32_B_SHIFT) & 0xFF) / 255.0f, static_cast<float>((color >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f);
}

// A label, a button, a toggle, an empty field and a touch button, each text in its own colour.
struct Hud {
    entt::registry registry;
    entt::entity label{entt::null}, button{entt::null}, toggle{entt::null}, field{entt::null}, touch{entt::null};

    Hud() {
        label = registry.create();
        auto& text = registry.emplace<UITextComponent>(label);
        text.text = "Health remaining";
        text.color = toVec4(kLabel);
        text.shadow = false;
        text.anchor = UIAnchor::TopLeft;
        button = registry.create();
        auto& play = registry.emplace<UIButtonComponent>(button);
        play.label = "Start";
        play.textColor = toVec4(kCaption);
        play.color = play.hoverColor = toVec4(kBox);
        play.anchor = UIAnchor::Center;
        toggle = registry.create();
        auto& option = registry.emplace<UIToggleComponent>(toggle);
        option.label = "Music";
        option.textColor = toVec4(kToggle);
        option.anchor = UIAnchor::TopLeft;
        option.offset = {40.0f, 200.0f};
        field = registry.create();
        auto& name = registry.emplace<UITextFieldComponent>(field);
        name.placeholder = "Your name";
        name.placeholderColor = toVec4(kPlaceholder);
        name.anchor = UIAnchor::BottomLeft;
        name.offset = {40.0f, 40.0f};
        touch = registry.create();
        auto& jump = registry.emplace<UITouchButtonComponent>(touch);
        jump.label = "Jump";
        jump.textColor = toVec4(kTouch);
        jump.anchor = UIAnchor::BottomRight;
    }
};

void scaleText(entt::registry& registry, float textScale) {
    AccessibilitySettings settings;
    settings.textScale = textScale;
    registry.ctx().insert_or_assign(settings);
}

// ============================================ Text scale ================================================================================

void testTheSettingsDefaultToTodayAndAreHeld() {
    entt::registry registry;
    const AccessibilitySettings none = Accessibility::Of(registry);
    CHECK(none.textScale == 1.0f && none.flashLimit == 1.0f && !none.reduceMotion && !none.captions && !none.highContrast);
    CHECK(none.colourVision == ColourVision::None);
    CHECK_EQ(Accessibility::TextScale(registry), 1.0f);
    CHECK(registry.ctx().find<AccessibilitySettings>() == nullptr);   // asking makes nothing

    AccessibilitySettings wild;
    wild.textScale = 100.0f;
    wild.flashLimit = -3.0f;
    wild.captionSize = 2.0f;
    wild.captionBacking = 7.0f;
    registry.ctx().insert_or_assign(wild);
    const AccessibilitySettings held = Accessibility::Of(registry);
    CHECK(held.textScale == Accessibility::kMaxTextScale && held.flashLimit == 0.0f);
    CHECK(held.captionSize == Accessibility::kMinCaptionSize && held.captionBacking == 1.0f);
    wild.textScale = std::nanf("");
    wild.flashLimit = std::nanf("");
    registry.ctx().insert_or_assign(wild);
    CHECK(Accessibility::TextScale(registry) == 1.0f && Accessibility::FlashLimit(registry) == 1.0f);
    scaleText(registry, 0.1f);
    CHECK_EQ(Accessibility::TextScale(registry), Accessibility::kMinTextScale);
}

void testTextScaleGrowsWhatTheHudDraws() {
    HeadlessImGui imgui;
    Hud plain;
    const Drawn was = draw(plain.registry);
    Hud one;
    scaleText(one.registry, 1.0f);
    const Drawn at1 = draw(one.registry);
    // CONTROL: a setting of 1 is no setting: the same vertices, in the same order.
    CHECK_EQ(was.vertices.size(), at1.vertices.size());
    bool alike = was.vertices.size() == at1.vertices.size();
    for (std::size_t i = 0; alike && i < was.vertices.size(); ++i) alike = was.vertices[i].first == at1.vertices[i].first && was.vertices[i].second == at1.vertices[i].second;
    CHECK(alike);

    Hud two;
    scaleText(two.registry, 2.0f);
    const Drawn at2 = draw(two.registry);
    for (const ImU32 colour : {kLabel, kCaption, kToggle, kPlaceholder, kTouch}) {
        const float before = was.heightOf(colour);
        const float after = at2.heightOf(colour);
        CHECK_MSG(before > 0.0f && after > before * 1.6f && after < before * 2.4f, std::to_string(colour) + ": " + std::to_string(before) + " then " + std::to_string(after));
    }
    // The boxes keep their authored size: text scale is not UI scale.
    CHECK_NEAR(at2.widthOf(kBox), was.widthOf(kBox));
    CHECK_NEAR(at2.heightOf(kBox), was.heightOf(kBox));
}

void testAStackMakesRoomForScaledText() {
    HeadlessImGui imgui;
    entt::registry registry;
    const entt::entity column = registry.create();
    registry.emplace<UIStackComponent>(column).anchor = UIAnchor::TopLeft;
    const entt::entity above = registry.create();
    registry.emplace<UITextComponent>(above).text = "A title";
    registry.emplace<UIOrderComponent>(above).order = 0;
    registry.emplace<HierarchyComponent>(above).parent = column;
    const entt::entity below = registry.create();
    registry.emplace<UIButtonComponent>(below);
    registry.emplace<UIOrderComponent>(below).order = 1;
    registry.emplace<HierarchyComponent>(below).parent = column;
    const auto rectOf = [&](entt::entity of) {
        ImGui::NewFrame();
        const UICanvas::StackedLayout stacked = UISystem::LayoutStacks(registry, kScreen, ImGui::GetFont(), 1.0f);
        ImGui::EndFrame();
        const auto found = stacked.rects.find(of);
        CHECK(found != stacked.rects.end());
        return found != stacked.rects.end() ? found->second : UIRect{};
    };
    const UIRect titleBefore = rectOf(above);
    const UIRect buttonBefore = rectOf(below);
    scaleText(registry, 2.0f);
    const UIRect titleAfter = rectOf(above);
    const UIRect buttonAfter = rectOf(below);
    CHECK(titleAfter.size().y > titleBefore.size().y * 1.6f);
    CHECK_NEAR(buttonAfter.min.y - buttonBefore.min.y, titleAfter.size().y - titleBefore.size().y);
    CHECK_NEAR(buttonAfter.size().y, buttonBefore.size().y);
}

void testMeasureTextSaysWhatIsDrawn() {
    HeadlessImGui imgui;
    entt::registry registry;
    ImGui::NewFrame();
    const auto was = UISystem::MeasureText(registry, "Ammo: 30", "", 24.0f, 0.0f);
    scaleText(registry, 2.0f);
    const auto doubled = UISystem::MeasureText(registry, "Ammo: 30", "", 24.0f, 0.0f);
    ImGui::EndFrame();
    CHECK(was && doubled && doubled->x > was->x * 1.6f && doubled->y > was->y * 1.6f);
}


// ============================================ Reduce motion =============================================================================

bool sameView(const CameraComponent& a, const CameraComponent& b) {
    return a.position == b.position && a.front == b.front && a.up == b.up && a.right == b.right && a.fov == b.fov;
}

void reduceMotion(entt::registry& registry, bool on) {
    AccessibilitySettings settings;
    settings.reduceMotion = on;
    registry.ctx().insert_or_assign(settings);
}

SimulationClock& clockAt(entt::registry& registry, uint64_t tick) {
    SimulationClock& clock = registry.ctx().contains<SimulationClock>() ? registry.ctx().get<SimulationClock>() : registry.ctx().emplace<SimulationClock>();
    clock.tick = tick;
    clock.alpha = 0.5f;
    return clock;
}

void testReduceMotionTakesTheShakeOutOfThePictureAndNotOutOfTheState() {
    entt::registry registry;
    clockAt(registry, 40);
    const entt::entity camera = registry.create();
    CameraComponent source;
    registry.emplace<CameraComponent>(camera, source);
    auto& follow = registry.emplace<CameraFollowComponent>(camera);
    follow.trauma = 1.0f;
    follow.shakeAffectsPicking = true;
    const CameraComponent shaken = CameraPresentation::Make(registry, camera, source, 1280, 720);
    CHECK(!sameView(shaken, source));   // CONTROL: the trauma does move the picture
    CHECK(!sameView(CameraPresentation::PickingCamera(registry, camera, source, 1280, 720), source));
    reduceMotion(registry, true);
    CHECK(sameView(CameraPresentation::Make(registry, camera, source, 1280, 720), source));
    CHECK(sameView(CameraPresentation::PickingCamera(registry, camera, source, 1280, 720), source));   // a click lands on what is drawn
    CHECK_EQ(registry.get<CameraFollowComponent>(camera).trauma, 1.0f);   // the state is the simulation's and is not touched
    reduceMotion(registry, false);
    CHECK(sameView(CameraPresentation::Make(registry, camera, source, 1280, 720), shaken));
}

void testReduceMotionStillsTheFirstPersonFeelAndThe3DRig() {
    entt::registry registry;
    clockAt(registry, 40);
    const entt::entity camera = registry.create();
    CameraComponent source;
    registry.emplace<CameraComponent>(camera, source);
    auto& feel = registry.emplace<CameraFeelComponent>(camera);
    feel.trauma = 1.0f;
    feel.fovKick = 5.0f;
    feel.bobAmount = 1.0f;
    feel.bobPhase = 0.7f;
    const CameraComponent felt = CameraPresentation::Make(registry, camera, source, 1280, 720);
    CHECK(felt.fov != source.fov && felt.position != source.position && felt.front != source.front);   // CONTROL: kick, bob and shake all show
    reduceMotion(registry, true);
    CHECK(sameView(CameraPresentation::Make(registry, camera, source, 1280, 720), source));
    reduceMotion(registry, false);

    // The 3D rig's trauma, on a rig that drives this camera.
    registry.remove<CameraFeelComponent>(camera);
    auto& rig = registry.emplace<CameraRig3DComponent>(camera);
    rig.state.live = true;
    rig.state.trauma = 1.0f;
    CHECK(!sameView(CameraPresentation::Make(registry, camera, source, 1280, 720), source));
    reduceMotion(registry, true);
    CHECK(sameView(CameraPresentation::Make(registry, camera, source, 1280, 720), source));
}

void testReduceMotionStillsTheStrategyCameraShake() {
    entt::registry registry;
    const entt::entity camera = registry.create();
    registry.emplace<CameraComponent>(camera);
    StrategyCameraState state;
    StrategyCameraSettings settings;
    StrategyCamera::Place(state, settings, {0.0f, 0.0f, 0.0f}, -90.0f, -55.0f, 20.0f);
    state.trauma = 1.0f;
    state.time = 3.0;
    CHECK(StrategyCameraSystem::Drive(registry, camera, state, settings, 1.0f / 60.0f));
    const CameraComponent shaken = registry.get<CameraComponent>(camera);
    CHECK(shaken.position != StrategyCamera::Apply(shaken, state, settings, false).position);   // CONTROL
    reduceMotion(registry, true);
    state.trauma = 1.0f;
    CHECK(StrategyCameraSystem::Drive(registry, camera, state, settings, 1.0f / 60.0f));
    const CameraComponent still = registry.get<CameraComponent>(camera);
    CHECK(still.position == StrategyCamera::Apply(still, state, settings, false).position);
    CHECK(state.trauma > 0.0f);   // the trauma still decays on its own clock
}

// ============================================ The flash limit ============================================================================

std::string writeLightPrefab(const std::string& stem, float intensity, float pulse) {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "supersonic_test_accessibility";
    std::filesystem::create_directories(folder);
    const std::filesystem::path path = folder / (stem + ".prefab");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "{\"Version\": 2, \"Tag\": \"" << stem << "\", \"Transform\": {\"Position\": [0,0,0]},\n"
        << " \"Script\": {\"Name\": \"TimedDestroyScript\", \"Enabled\": true, \"Parameters\": {\"Lifetime\": 5}},\n"
        << " \"Light\": {\"Type\": 1, \"Color\": [1, 1, 1], \"Intensity\": " << intensity << ", \"Range\": 6},\n";
    if (pulse > 0.0f) out << " \"LightPulse\": {\"Duration\": " << pulse << "},\n";
    out << " \"HasRenderable\": false}\n";
    return path.generic_string();
}

void setFlashLimit(entt::registry& registry, float limit) {
    AccessibilitySettings settings;
    settings.flashLimit = limit;
    registry.ctx().insert_or_assign(settings);
}

float intensityOf(EffectsWorld& effects, entt::entity entity) { return effects.Registry().get<LightComponent>(entity).intensity; }

void testTheFlashLimitDimsAPulseFromItsFirstFrame() {
    entt::registry sim;
    setFlashLimit(sim, 0.25f);
    const std::string pulsed = writeLightPrefab("pulsed", 8.0f, 0.2f);
    const std::string steady = writeLightPrefab("steady", 8.0f, 0.0f);
    const entt::entity flash = EffectsWorld::For(sim).Play(pulsed, {});
    const entt::entity lamp = EffectsWorld::For(sim).Play(steady, {});
    CHECK(flash != entt::null && lamp != entt::null);
    if (flash == entt::null || lamp == entt::null) return;
    EffectsWorld& effects = EffectsWorld::For(sim);
    CHECK_NEAR(intensityOf(effects, flash), 2.0f);   // already at the limit, before any Advance
    CHECK_NEAR(intensityOf(effects, lamp), 8.0f);    // CONTROL: a light with no pulse is not a flash
    EffectsWorld::Advance(sim, 0.05f);
    CHECK_NEAR(intensityOf(effects, flash), 6.0f * 0.25f);
    setFlashLimit(sim, 1.0f);
    EffectsWorld::Advance(sim, 0.05f);
    CHECK_NEAR(intensityOf(effects, flash), 4.0f);   // the fade is from the authored intensity, not from the dimmed one
    setFlashLimit(sim, 0.0f);
    EffectsWorld::Advance(sim, 0.05f);
    CHECK_NEAR(intensityOf(effects, flash), 0.0f);

    entt::registry plain;   // no settings: as it always was
    const entt::entity full = EffectsWorld::For(plain).Play(pulsed, {});
    CHECK(full != entt::null);
    if (full != entt::null) CHECK_NEAR(intensityOf(EffectsWorld::For(plain), full), 8.0f);
}


// ============================================ Hold-to-toggle =============================================================================

constexpr int kSprintKey = Key::LeftShift;

RawInputState held(bool down) {
    RawInputState state{};
    state.keys[kSprintKey] = down;
    return state;
}

// Bindings and toggles back to nothing, and two empty frames so that the edges settle.
void restInput() {
    Input::IgnoreLiveDevices(false);
    Input::SetToggleActions({});
    Input::ClearBindings();
    Input::DiscardPendingTickInput();
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
}

// Bound, and seen once with nothing held: an edge needs a change that was observed.
void bindSprint() {
    Input::BindActionKey("Sprint", kSprintKey);
    Input::Update(RawInputState{});
}

struct Level {
    bool down{false}, pressed{false}, released{false};
    bool operator==(const Level&) const = default;
};

// One frame and one tick, and what a script is told about "Sprint" in it.
Level tickOf(bool keyDown) {
    Input::Update(held(keyDown));
    Input::BeginTickInput();
    return {Input::IsDown("Sprint"), Input::TickWasPressed("Sprint"), Input::TickWasReleased("Sprint")};
}

void testAHeldActionBecomesASwitch() {
    restInput();
    bindSprint();
    // CONTROL: without the toggle, the level is the key's.
    CHECK((tickOf(true) == Level{true, true, false}));
    CHECK((tickOf(false) == Level{false, false, true}));

    restInput();
    bindSprint();
    Input::SetToggleActions({"Sprint"});
    CHECK((tickOf(true) == Level{true, true, false}));    // the press turns it on
    CHECK((tickOf(true) == Level{true, false, false}));   // held: nothing more happens
    CHECK((tickOf(false) == Level{true, false, false}));  // let go: still on, no release
    CHECK((tickOf(false) == Level{true, false, false}));
    CHECK((tickOf(true) == Level{false, false, true}));   // pressed again: off, and that is the release
    CHECK((tickOf(false) == Level{false, false, false}));
    restInput();
}

void testAWidgetFlipsItAndAPauseDoesNot() {
    restInput();
    bindSprint();
    Input::SetToggleActions({"Sprint"});
    VirtualInput touch;
    touch.actions = {"Sprint"};
    Input::Update(RawInputState{});
    Input::SetVirtualInput(touch);   // the widget's finger lands: after the frame's Update, as the app does it
    Input::BeginTickInput();
    CHECK(Input::IsDown("Sprint") && Input::TickWasPressed("Sprint"));
    Input::Update(RawInputState{});
    Input::SetVirtualInput(VirtualInput{});   // lifts
    Input::BeginTickInput();
    CHECK(Input::IsDown("Sprint") && !Input::TickWasReleased("Sprint"));
    Input::Update(RawInputState{});
    Input::SetVirtualInput(touch);
    Input::SetVirtualInput(touch);   // said twice in one frame is one press
    Input::BeginTickInput();
    CHECK(!Input::IsDown("Sprint") && Input::TickWasReleased("Sprint"));

    // A frame whose input is discarded (a pause menu, the editor) flips nothing, and neither does the key still being held after it.
    restInput();
    bindSprint();
    Input::SetToggleActions({"Sprint"});
    Input::Update(held(true));
    Input::DiscardPendingTickInput();
    CHECK(!Input::IsDown("Sprint"));
    CHECK((tickOf(true) == Level{false, false, false}));
    CHECK((tickOf(false) == Level{false, false, false}));
    CHECK((tickOf(true) == Level{true, true, false}));   // CONTROL: the next press does
    restInput();
}

void testTogglesStartOffAndAreNotForMenus() {
    // A key already down when the game starts, or when the toggle is chosen, turns nothing on.
    restInput();
    Input::BindActionKey("Sprint", kSprintKey);
    Input::SetToggleActions({"Sprint"});
    CHECK((tickOf(true) == Level{false, false, false}));
    CHECK((tickOf(false) == Level{false, false, false}));
    CHECK((tickOf(true) == Level{true, true, false}));

    Input::ResetToggles();
    CHECK(!Input::IsDown("Sprint"));
    CHECK((tickOf(true) == Level{false, false, false}));   // still held: a reset is not a press
    CHECK((tickOf(false) == Level{false, false, false}));
    CHECK((tickOf(true) == Level{true, true, false}));

    Input::SetToggleActions({NavAction::Accept, "Sprint", "", "Two\nLines", "Aim", "Sprint"});
    const std::vector<std::string> names = Input::ToggleActions();
    CHECK((names == std::vector<std::string>{"Aim", "Sprint"}));
    Input::ClearBindings();   // controls back to nothing: the player's choice of switches stays
    CHECK_EQ(Input::ToggleActions().size(), std::size_t{2});

    // Turned off: the level is the key's again, and the change of level is an ordinary edge.
    restInput();
    bindSprint();
    Input::SetToggleActions({"Sprint"});
    tickOf(true);
    CHECK((tickOf(false) == Level{true, false, false}));
    Input::SetToggleActions({});
    CHECK((tickOf(false) == Level{false, false, true}));
    restInput();
}

void testPlayAndStopStartWithEverySwitchOff() {
    restInput();
    bindSprint();
    Input::SetToggleActions({"Sprint"});
    tickOf(true);
    tickOf(false);
    CHECK(Input::IsDown("Sprint"));
    entt::registry registry;
    PlayMode play;
    CHECK(play.Play(registry).ok);
    CHECK(!Input::IsDown("Sprint"));   // a play session starts with nothing switched on
    tickOf(true);
    tickOf(false);
    play.Pause();
    CHECK(play.Play(registry).ok);   // a resume, which starts nothing over
    CHECK(Input::IsDown("Sprint"));   // CONTROL
    CHECK(play.Stop(registry).ok);
    CHECK(!Input::IsDown("Sprint"));
    restInput();
}

void testAnActionTakenOutOfTheMapLosesWhereItsSwitchStood() {
    restInput();
    bindSprint();
    Input::SetToggleActions({"Sprint"});
    tickOf(true);   // on, with the key down
    const InputMap with = Input::CurrentMap();
    InputMap without = with;
    without.actions.clear();
    CHECK(Input::ApplyMap(without));
    CHECK(Input::ApplyMap(with));
    Input::Update(RawInputState{});
    VirtualInput touch;
    touch.actions = {"Sprint"};
    Input::SetVirtualInput(touch);   // the first press after it came back is a press
    Input::BeginTickInput();
    CHECK(Input::IsDown("Sprint") && Input::TickWasPressed("Sprint"));
    restInput();
}

std::string lineStarting(const std::string& text, const std::string& start) {
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        if (line.rfind(start, 0) == 0) return line;
    }
    return {};
}

void testARecordingHoldsTheToggledLevels() {
    restInput();
    bindSprint();
    Input::SetToggleActions({"Sprint"});
    const bool keys[] = {false, true, true, false, false, true, false, false, true};
    InputRecording recording;
    std::vector<Level> seen;
    for (const bool key : keys) {
        seen.push_back(tickOf(key));
        recording.ticks.push_back(Input::CaptureTickInput());
    }
    recording.toggleActions = Input::ToggleActions();
    const std::string text = InputRecording::Write(recording);
    CHECK(lineStarting(text, "SUPERSONICREPLAY") == "SUPERSONICREPLAY 3");
    CHECK(lineStarting(text, "toggle ") == "toggle Sprint");
    const InputRecording back = InputRecording::Parse(text, "t");
    CHECK_MSG(back.ok, back.error);
    CHECK(back.toggleActions == recording.toggleActions && back.ticks.size() == recording.ticks.size());

    // Replayed with no switch chosen: the same levels and the same edges, because the recording holds what the tick was handed.
    restInput();
    for (std::size_t i = 0; i < back.ticks.size() && i < seen.size(); ++i) {
        Input::BeginReplayedTick(back.ticks[i]);
        const Level got{Input::IsDown("Sprint"), Input::TickWasPressed("Sprint"), Input::TickWasReleased("Sprint")};
        CHECK_MSG(got == seen[i], "tick " + std::to_string(i));
        Input::EndReplayedTick();
    }
    CHECK(seen[3].down && !seen[3].released && !seen[6].down);   // the run did use the switch: on with the key up, and off again after the second press

    // A run with no switch says nothing about it: the file is what it was, byte for byte.
    InputRecording plain = recording;
    plain.toggleActions.clear();
    const std::string without = InputRecording::Write(plain);
    CHECK(without.find("toggle ") == std::string::npos);
    CHECK(lineStarting(without, "SUPERSONICREPLAY") == "SUPERSONICREPLAY 2");
    const std::string line = "toggle Sprint\n";
    CHECK(text.find(line) != std::string::npos);
    if (text.find(line) != std::string::npos) {   // every change below is to this line
        std::string removed = text;
        removed.erase(removed.find(line), line.size());
        removed.replace(removed.find("SUPERSONICREPLAY 3"), 18, "SUPERSONICREPLAY 2");
        CHECK(removed == without);

        // What is refused: a toggle line in a version 2 file, a name said twice, a line with no name.
        std::string old = text;
        old.replace(old.find("SUPERSONICREPLAY 3"), 18, "SUPERSONICREPLAY 2");
        const InputRecording older = InputRecording::Parse(old, "t");
        CHECK(!older.ok && older.error.find("toggle") != std::string::npos);
        std::string twice = text;
        twice.insert(twice.find(line), line);
        CHECK(!InputRecording::Parse(twice, "t").ok);
        std::string nameless = text;
        nameless.replace(nameless.find(line), line.size(), "toggle \n");
        CHECK(!InputRecording::Parse(nameless, "t").ok);
    }
    restInput();
}

class ChoosesToggle final : public EngineLayer {
public:
    const char* Name() const override { return "toggles"; }
    void OnAttach(entt::registry&) override { Input::SetToggleActions({"Sprint"}); }
};

void testARunThatRecordsNamesItsSwitches() {
    restInput();
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "supersonic_test_accessibility";
    std::filesystem::create_directories(folder);
    const std::string scene = (folder / "one.scene").generic_string();
    {
        entt::registry registry;
        const entt::entity mover = registry.create();
        registry.emplace<TagComponent>(mover, "Mover");
        registry.emplace<TransformComponent>(mover);
        CHECK(SceneSerializer::Serialize(registry, scene).ok);
    }
    const auto run = [&](const std::string& record, bool toggles) {
        restInput();
        Application::ClearQuitRequest();
        LaunchOptions options;
        options.headless = true;
        options.scenePath = scene;
        options.maxFrames = 5;
        options.fixedDelta = 1.0f / 60.0f;
        options.recordPath = record;
        std::ostringstream out, err;
        return RunHeadless(options, nullptr, [&](SimulationHost& host) { if (toggles) host.PushLayer(std::make_unique<ChoosesToggle>()); }, {&out, &err});
    };
    const std::string with = (folder / "with.replay").generic_string();
    const std::string plain = (folder / "plain.replay").generic_string();
    CHECK_EQ(run(with, true), 0);
    CHECK_EQ(run(plain, false), 0);
    const InputRecording a = InputRecording::Load(with);
    const InputRecording b = InputRecording::Load(plain);
    CHECK(a.ok && b.ok);
    CHECK((a.toggleActions == std::vector<std::string>{"Sprint"}));
    CHECK(b.toggleActions.empty());
    restInput();
    Application::ClearQuitRequest();
}

void runTests() {
    testTheSettingsDefaultToTodayAndAreHeld();
    testTextScaleGrowsWhatTheHudDraws();
    testAStackMakesRoomForScaledText();
    testMeasureTextSaysWhatIsDrawn();
    testReduceMotionTakesTheShakeOutOfThePictureAndNotOutOfTheState();
    testReduceMotionStillsTheFirstPersonFeelAndThe3DRig();
    testReduceMotionStillsTheStrategyCameraShake();
    testTheFlashLimitDimsAPulseFromItsFirstFrame();
    testAHeldActionBecomesASwitch();
    testAWidgetFlipsItAndAPauseDoesNot();
    testTogglesStartOffAndAreNotForMenus();
    testARecordingHoldsTheToggledLevels();
    testARunThatRecordsNamesItsSwitches();
    testPlayAndStopStartWithEverySwitchOff();
    testAnActionTakenOutOfTheMapLosesWhereItsSwitchStood();
}

} // namespace

TEST_MAIN("test_accessibility", 20)
