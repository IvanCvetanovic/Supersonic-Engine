// Accessibility (HU10, core/Accessibility.hpp): text scale, reduce-motion, the flash limit, hold-to-toggle, captions and their persistence. No device: the HUD is drawn by
// an ImGui context with no backend (test_touch's and test_localisation's way), sound by a headless audio engine.

#include "TestHarness.hpp"

#include "core/Accessibility.hpp"
#include "core/Application.hpp"
#include "core/AudioEngine.hpp"
#include "core/AudioSystem.hpp"
#include "core/CameraFeel.hpp"
#include "core/CameraPresentation.hpp"
#include "core/CameraRig3D.hpp"
#include "core/Captions.hpp"
#include "core/Components.hpp"
#include "core/EffectsWorld.hpp"
#include "core/EngineLayer.hpp"
#include "core/HeadlessRun.hpp"
#include "core/Input.hpp"
#include "core/InputMap.hpp"
#include "core/InputRecording.hpp"
#include "core/LaunchOptions.hpp"
#include "core/Localisation.hpp"
#include "core/PlayMode.hpp"
#include "core/PlayerSettings.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/StrategyCamera.hpp"
#include "core/StrategyCameraSystem.hpp"
#include "core/TouchControls.hpp"
#include "core/UICanvas.hpp"
#include "core/UIFonts.hpp"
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

    // Chosen in the middle of a frame while the key is held, and the frame's levels then worked out again (a widget's word): nothing is turned over.
    restInput();
    bindSprint();
    tickOf(true);
    Input::Update(held(true));
    Input::SetToggleActions({"Sprint"});
    Input::SetVirtualInput(VirtualInput{});
    Input::BeginTickInput();
    CHECK(Input::IsDown("Sprint") && !Input::TickWasReleased("Sprint") && !Input::TickWasPressed("Sprint"));
    CHECK((tickOf(false) == Level{true, false, false}));   // and it is a switch from here: letting go leaves it on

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
    registry.ctx().insert_or_assign(ShownCaptions{{"caption.hello"}});
    CHECK(play.Stop(registry).ok);
    CHECK(!Input::IsDown("Sprint"));
    CHECK(registry.ctx().find<ShownCaptions>() == nullptr);   // and takes the run's captions down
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

// A source that speaks on a discarded frame (a layer's OnUpdate on a paused one) turns no switch.
void testAWordOnADiscardedFrameTurnsNoSwitch() {
    restInput();
    bindSprint();
    Input::SetToggleActions({"Sprint"});
    Input::Update(held(true));   // the key goes down on a paused frame, and up on the next
    Input::DiscardPendingTickInput();
    Input::SetVirtualInput(VirtualInput{});
    Input::Update(held(false));
    Input::DiscardPendingTickInput();
    Input::SetVirtualInput(VirtualInput{});
    CHECK((tickOf(false) == Level{false, false, false}));

    VirtualInput touch;
    touch.actions = {"Sprint"};
    Input::Update(held(false));   // and a source that takes hold while paused is not a press of the switch either
    Input::DiscardPendingTickInput();
    Input::SetVirtualInput(touch);
    CHECK((tickOf(false) == Level{false, false, false}));
    Input::SetVirtualInput(VirtualInput{});
    restInput();
}

// A source that speaks after the tick has taken a press does not press the switch again, and one that speaks after a reset does not turn it back on.
void testAWordSaidAfterATickTurnsNoSwitchTwice() {
    restInput();
    bindSprint();
    Input::SetToggleActions({"Sprint"});
    Input::Update(held(true));
    Input::BeginTickInput();
    CHECK(Input::IsDown("Sprint") && Input::TickWasPressed("Sprint"));
    Input::EndReplayedTick();
    Input::SetVirtualInput(VirtualInput{});
    CHECK(Input::IsDown("Sprint"));
    CHECK((tickOf(true) == Level{true, false, false}));
    CHECK((tickOf(false) == Level{true, false, false}));
    Input::Update(held(true));   // pressed again: off ...
    Input::ResetToggles();       // ... and reset, as Play and Stop do
    Input::SetVirtualInput(VirtualInput{});
    CHECK(!Input::IsDown("Sprint"));
    CHECK((tickOf(true) == Level{false, false, false}));
    restInput();
}

// A pause menu reads a switched action on the frame: the key's press is still seen, and the switch does not move.
void testADiscardedFrameShowsASwitchedKeyToFrameReaders() {
    restInput();
    bindSprint();
    Input::SetToggleActions({"Sprint"});
    Input::Update(held(true));
    Input::DiscardPendingTickInput();
    CHECK(Input::WasPressed("Sprint") && !Input::IsDown("Sprint") && !Input::WasReleased("Sprint"));
    Input::Update(held(true));
    Input::DiscardPendingTickInput();
    CHECK(!Input::WasPressed("Sprint") && !Input::WasReleased("Sprint"));   // held: one press
    Input::Update(held(false));
    Input::DiscardPendingTickInput();
    CHECK(Input::WasReleased("Sprint") && !Input::WasPressed("Sprint"));
    CHECK((tickOf(false) == Level{false, false, false}));   // the switch never moved

    // The same with the switch on.
    CHECK((tickOf(true) == Level{true, true, false}));
    CHECK((tickOf(false) == Level{true, false, false}));
    Input::Update(held(true));
    Input::DiscardPendingTickInput();
    CHECK(Input::WasPressed("Sprint") && Input::IsDown("Sprint"));
    CHECK((tickOf(false) == Level{true, false, false}));

    // CONTROL: on a frame that is not discarded a switched action's WasPressed is the switch's, not the key's.
    Input::Update(held(true));
    CHECK(Input::WasReleased("Sprint") && !Input::WasPressed("Sprint") && !Input::IsDown("Sprint"));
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


// ============================================ Captions ==================================================================================

constexpr const char* kTracks = R"({"Captions": {
    "speech.wav": [ {"At": 1, "For": 2, "Key": "caption.hello"}, {"At": 3, "Key": "caption.bye"} ],
    "assets/audio/door.wav": [ {"Key": "caption.door"} ],
    "door.wav": [ {"Key": "caption.otherdoor"} ] }})";

std::vector<std::string> keysAt(const CaptionTracks& tracks, double position, const std::string& path = "speech.wav") {
    return Captions::Lines(tracks, {CaptionVoice{1, path, position}});
}

void testCaptionTracksAreReadOrRefusedWhole() {
    CaptionTracks tracks;
    std::string error;
    CHECK_MSG(tracks.Parse(kTracks, error), error);
    CHECK_EQ(tracks.Size(), std::size_t{3});
    const char* bad[] = {
        "nonsense", "[1]", "{}", R"({"Captions": []})", R"({"Captions": {"a.wav": {}}})", R"({"Captions": {"a.wav": [1]}})",
        R"({"Captions": {"a.wav": [{}]}})", R"({"Captions": {"a.wav": [{"Key": ""}]}})", R"({"Captions": {"a.wav": [{"Key": 3}]}})",
        R"({"Captions": {"a.wav": [{"Key": "k", "At": -1}]}})", R"({"Captions": {"a.wav": [{"Key": "k", "For": "2"}]}})",
        R"({"Captions": {"a.wav": [{"Key": "k", "For": -0.5}]}})", R"({"Captions": {"": [{"Key": "k"}]}})", R"({"Font": 3, "Captions": {}})",
    };
    for (const char* text : bad) {
        error.clear();
        CHECK_MSG(!tracks.Parse(text, error) && !error.empty(), std::string(text) + " was taken");
        CHECK_EQ(tracks.Size(), std::size_t{3});   // nothing changed
    }
    tracks.Clear();
    CHECK_EQ(tracks.Size(), std::size_t{0});
}

void testTheClipSaysWhichTrack() {
    CaptionTracks tracks;
    std::string error;
    CHECK(tracks.Parse(kTracks, error));
    CHECK((keysAt(tracks, 0.0, "assets/audio/door.wav") == std::vector<std::string>{"caption.door"}));   // the exact path wins over the file name
    CHECK((keysAt(tracks, 0.0, "elsewhere/door.wav") == std::vector<std::string>{"caption.otherdoor"}));
    CHECK((keysAt(tracks, 1.5, "assets/audio/speech.wav") == std::vector<std::string>{"caption.hello"}));   // by file name
    CHECK(keysAt(tracks, 1.5, "assets/audio/speech.ogg").empty());   // CONTROL
}

void testALineShowsFromItsStartToItsEnd() {
    CaptionTracks tracks;
    std::string error;
    CHECK(tracks.Parse(kTracks, error));
    CHECK(keysAt(tracks, 0.999).empty());
    CHECK((keysAt(tracks, 1.0) == std::vector<std::string>{"caption.hello"}));
    CHECK((keysAt(tracks, 2.999) == std::vector<std::string>{"caption.hello"}));
    CHECK((keysAt(tracks, 3.0) == std::vector<std::string>{"caption.bye"}));
    CHECK((keysAt(tracks, 500.0) == std::vector<std::string>{"caption.bye"}));   // no length: to the end of the voice
    CHECK((keysAt(tracks, 1.0) == std::vector<std::string>{"caption.hello"}));   // a loop comes round to it again
}

void testVoicesShareTheScreen() {
    CaptionTracks tracks;
    std::string error;
    CHECK(tracks.Parse(kTracks, error));
    const CaptionVoice late{9, "speech.wav", 1.5};
    const CaptionVoice early{2, "assets/audio/door.wav", 0.0};
    CHECK((Captions::Lines(tracks, {late, early}) == std::vector<std::string>{"caption.door", "caption.hello"}));   // by voice, oldest first
    CHECK((Captions::Lines(tracks, {late, CaptionVoice{3, "speech.wav", 2.0}}) == std::vector<std::string>{"caption.hello"}));   // one of each key
    std::string many = R"({"Captions": {)";
    std::vector<CaptionVoice> voices;
    for (int i = 0; i < 6; ++i) {
        const std::string name = "v" + std::to_string(i) + ".wav";
        many += (i != 0 ? "," : "") + std::string("\"") + name + "\": [{\"Key\": \"k" + std::to_string(i) + "\"}]";
        voices.push_back(CaptionVoice{static_cast<uint32_t>(i + 1), name, 0.0});
    }
    many += "}}";
    CHECK_MSG(tracks.Parse(many, error), error);
    CHECK((Captions::Lines(tracks, voices) == std::vector<std::string>{"k2", "k3", "k4", "k5"}));   // the newest four
    CHECK((Captions::Lines(tracks, voices, 2) == std::vector<std::string>{"k4", "k5"}));
    CHECK(Captions::Lines(tracks, voices, 0).empty());
}

// A mono 16-bit WAV of `frames` samples at 48000 Hz.
bool writeClip(const std::filesystem::path& path, std::size_t frames) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    const auto put32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    const auto put16 = [&](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    const uint32_t bytes = static_cast<uint32_t>(frames * 2);
    out.write("RIFF", 4);
    put32(36 + bytes);
    out.write("WAVEfmt ", 8);
    put32(16);
    put16(1);
    put16(1);
    put32(48000);
    put32(96000);
    put16(2);
    put16(16);
    out.write("data", 4);
    put32(bytes);
    for (std::size_t i = 0; i < frames; ++i) put16(static_cast<uint16_t>(i % 97));
    return static_cast<bool>(out);
}

AudioEngineOptions silent() {
    AudioEngineOptions options;
    options.headless = true;
    options.sampleRate = 48000;
    options.autoPump = false;
    return options;
}

std::string clipFolder() {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "supersonic_test_accessibility";
    std::filesystem::create_directories(folder);
    return folder.generic_string();
}

void testTheEngineListsTheVoicesThatSound() {
    const std::string speech = clipFolder() + "/speech.wav";
    const std::string door = clipFolder() + "/door.wav";
    CHECK(writeClip(speech, 48000 * 4) && writeClip(door, 4800));
    AudioEngine audio(silent());
    CHECK(audio.PlayingVoices().empty());
    const AudioEngine::VoiceId first = audio.Play(speech, false, 1.0f, 1.0f);
    AudioPlayParams later;
    later.startDelaySeconds = 0.05f;
    const AudioEngine::VoiceId second = audio.Play(door, later);
    CHECK(first != AudioEngine::kInvalidVoice && second != AudioEngine::kInvalidVoice);
    std::vector<AudioEngine::PlayingVoice> voices = audio.PlayingVoices();
    CHECK_EQ(voices.size(), std::size_t{1});   // a voice still waiting to start is not heard, so not listed
    CHECK(voices.size() == 1 && voices[0].voice == first && voices[0].path == speech && voices[0].position == 0.0);
    audio.PumpHeadless(4800);   // a tenth of a second
    voices = audio.PlayingVoices();
    CHECK_EQ(voices.size(), std::size_t{2});
    CHECK(voices.size() == 2 && voices[0].voice == first && voices[1].voice == second);
    CHECK(voices.size() == 2 && std::fabs(voices[0].position - 0.1) < 1e-3 && voices[1].path == door);
    audio.Stop(first);
    voices = audio.PlayingVoices();
    CHECK(voices.size() == 1 && voices[0].voice == second);
    audio.PumpHeadless(48000);   // the short clip ends
    CHECK(audio.PlayingVoices().empty());
}

void testTheAudioSystemWritesWhatShouldShow() {
    const std::string speech = clipFolder() + "/speech.wav";
    CHECK(writeClip(speech, 48000 * 8));
    AudioEngine audio(silent());
    entt::registry registry;
    CaptionTracks& tracks = registry.ctx().emplace<CaptionTracks>();
    std::string error;
    CHECK(tracks.Parse(kTracks, error));
    const entt::entity source = registry.create();
    registry.emplace<TransformComponent>(source);
    auto& component = registry.emplace<AudioSourceComponent>(source);
    component.soundFile = speech;
    component.isPlaying = true;
    component.loop = false;
    AudioSystem::Update(registry, audio, 1.0f / 60.0f);
    CHECK(component.voice != AudioEngine::kInvalidVoice);
    CHECK(registry.ctx().find<ShownCaptions>() == nullptr);   // CONTROL: captions are off, so nothing is written

    AccessibilitySettings settings;
    settings.captions = true;
    registry.ctx().insert_or_assign(settings);
    audio.PumpHeadless(48000 * 3 / 2);
    AudioSystem::Update(registry, audio, 1.0f / 60.0f);
    const ShownCaptions* shown = registry.ctx().find<ShownCaptions>();
    CHECK(shown != nullptr && (shown->keys == std::vector<std::string>{"caption.hello"}));
    audio.PumpHeadless(48000 * 2);
    AudioSystem::Update(registry, audio, 1.0f / 60.0f);
    CHECK(shown != nullptr && (registry.ctx().get<ShownCaptions>().keys == std::vector<std::string>{"caption.bye"}));
    settings.captions = false;
    registry.ctx().insert_or_assign(settings);
    AudioSystem::Update(registry, audio, 1.0f / 60.0f);
    CHECK(registry.ctx().find<ShownCaptions>() != nullptr && registry.ctx().find<ShownCaptions>()->keys.empty());   // turned off: cleared, not left on the screen
}

constexpr ImU32 kWhite = IM_COL32_WHITE;

void showCaptions(entt::registry& registry, std::vector<std::string> keys, float textScale = 1.0f) {
    AccessibilitySettings settings;
    settings.captions = true;
    settings.textScale = textScale;
    registry.ctx().insert_or_assign(settings);
    registry.ctx().insert_or_assign(ShownCaptions{std::move(keys)});
}

void testTheHudDrawsTheCaptionsAtTheBottomInTheMiddle() {
    HeadlessImGui gui;
    entt::registry registry;
    Localisation& localisation = registry.ctx().emplace<Localisation>();
    std::string error;
    CHECK(localisation.Table().Add(R"({"language": "en", "strings": {"caption.hello": "Hello there, traveller"}})", error));
    showCaptions(registry, {"caption.hello"});
    Drawn drawn = draw(registry);
    CHECK(drawn.widthOf(kWhite) > 0.0f);
    const auto box = drawn.boundsOf(kWhite);
    CHECK(box.has_value() && std::fabs((box->min.x + box->max.x) * 0.5f - kScreen.size().x * 0.5f) < 30.0f);
    CHECK(box.has_value() && box->min.y > kScreen.size().y * 0.75f && box->max.y < kScreen.size().y);
    const float line = drawn.heightOf(kWhite);
    ImGui::NewFrame();
    const std::optional<glm::vec2> measured = UISystem::MeasureText(registry, "Hello there, traveller", "", 28.0f);
    ImGui::Render();
    CHECK(measured.has_value() && std::fabs(drawn.widthOf(kWhite) - measured->x) < 6.0f);   // the string of the key, not the key

    showCaptions(registry, {"caption.hello"}, 2.0f);
    CHECK(draw(registry).heightOf(kWhite) > line * 1.7f);   // the player's text scale

    showCaptions(registry, {"caption.hello", "caption.hello"});
    registry.ctx().insert_or_assign(ShownCaptions{{"caption.hello", "a.second.line"}});
    CHECK(draw(registry).heightOf(kWhite) > line * 2.0f);   // two lines, one above the other; an unknown key shows as itself

    AccessibilitySettings off;
    registry.ctx().insert_or_assign(off);
    CHECK(draw(registry).widthOf(kWhite) == 0.0f);   // CONTROL: off draws nothing
}

// The captions file names the face the lines are drawn in (HU10 with S13's faces): without one a Japanese or Arabic game's captions are the default font's, which has no kana.
void testCaptionsAreDrawnInTheFaceTheFileNames() {
    HeadlessImGui gui;
    UIFonts::Reset();
    CHECK(UIFonts::LoadTable("tests/fixtures/ui/fonts.json").ok);
    UIFonts::FlushPending();
    const std::string kana = "\xE3\x81\x82\xE3\x81\x82\xE3\x81\x82";   // three kana: the fixture's Japanese face has them, the default font does not

    entt::registry registry;
    CaptionTracks& tracks = registry.ctx().emplace<CaptionTracks>();
    std::string error;
    CHECK(tracks.Parse(R"({"Font": "japanese", "Captions": {}})", error));
    showCaptions(registry, {kana});
    const float drawn = draw(registry).widthOf(kWhite);
    ImGui::NewFrame();
    const std::optional<glm::vec2> inFace = UISystem::MeasureText(registry, kana, "japanese", 28.0f);
    const std::optional<glm::vec2> inDefault = UISystem::MeasureText(registry, kana, "", 28.0f);
    ImGui::Render();
    CHECK(inFace && inDefault && std::fabs(inFace->x - inDefault->x) > 12.0f);   // the two can be told apart
    CHECK_MSG(inFace && std::fabs(drawn - inFace->x) < 6.0f, std::to_string(drawn) + " drawn, " + std::to_string(inFace ? inFace->x : 0.0f) + " in the face");

    // CONTROL: a file that names none is drawn in the default font (the name does not outlive its file), and so is one that names a face nobody defined.
    CHECK(tracks.Parse(R"({"Captions": {}})", error));
    CHECK(inDefault && std::fabs(draw(registry).widthOf(kWhite) - inDefault->x) < 6.0f);
    CHECK(tracks.Parse(R"({"Font": "no-such-face", "Captions": {}})", error));
    CHECK(inDefault && std::fabs(draw(registry).widthOf(kWhite) - inDefault->x) < 6.0f);
    UIFonts::Reset();
}

// The safe area reaches the captions whether or not the scene has an on-screen control, and an earlier scene's is not kept.
void testCaptionsKeepAboveTheSafeAreaWithoutWidgets() {
    HeadlessImGui gui;
    entt::registry registry;
    showCaptions(registry, {"Hello"});
    const auto plain = draw(registry).boundsOf(kWhite);
    TouchControls::TouchFrame frame;
    frame.view = kScreen;
    frame.safeInsets = glm::vec4(0.0f, 0.0f, 0.0f, 100.0f);
    TouchControls::Update(registry, frame);   // no stick, no button
    const auto raised = draw(registry).boundsOf(kWhite);
    CHECK(plain && raised && std::fabs(plain->max.y - raised->max.y - 100.0f) < 1.0f);

    const entt::entity button = registry.create();
    registry.emplace<UITouchButtonComponent>(button);
    TouchControls::Update(registry, frame);
    registry.destroy(button);   // the next scene has no control, and the phone's insets are gone
    frame.safeInsets = glm::vec4(0.0f);
    TouchControls::Update(registry, frame);
    const auto again = draw(registry).boundsOf(kWhite);
    CHECK(plain && again && std::fabs(plain->max.y - again->max.y) < 1.0f);
}

void testCaptionsShowWithTheHudHiddenAndTheBackingIsSet() {
    HeadlessImGui gui;
    entt::registry registry;
    showCaptions(registry, {"Hello"});
    UICanvas::UIHudSettings hud;
    hud.visible = false;
    registry.ctx().insert_or_assign(hud);
    CHECK(draw(registry).widthOf(kWhite) > 0.0f);
    const ImU32 backing = IM_COL32(0, 0, 0, static_cast<int>(0.6f * 255.0f + 0.5f));
    const Drawn drawn = draw(registry);
    CHECK(drawn.widthOf(backing) > drawn.widthOf(kWhite));   // a box behind the words
    AccessibilitySettings none = Accessibility::Of(registry);
    none.captionBacking = 0.0f;
    registry.ctx().insert_or_assign(none);
    CHECK(draw(registry).widthOf(backing) == 0.0f);   // and none when the player asks for none
}


// ============================================ Persistence ================================================================================

PlayerSettings statedAccessibility() {
    PlayerSettings settings;
    settings.textScale = 1.25f;
    settings.reduceMotion = true;
    settings.flashLimit = 0.5f;
    settings.highContrast = true;
    settings.colourVision = ColourVision::Deuteranopia;
    settings.captions = true;
    settings.captionSize = 32.0f;
    settings.captionBacking = 0.8f;
    settings.holdToToggle = std::vector<std::string>{"Aim", "Sprint"};
    return settings;
}

std::string written(const PlayerSettings& settings) {
    std::string text, error;
    std::vector<std::string> skipped;
    CHECK_MSG(settings.Serialize(text, &error, &skipped), error);
    CHECK(skipped.empty());
    return text;
}

PlayerSettings read(const std::string& text, LoadReport& report) {
    PlayerSettings settings;
    settings.Parse(text, report);
    return settings;
}

void testTheSettingsFileKeepsThePlayersChoices() {
    LoadReport report;
    const PlayerSettings back = read(written(statedAccessibility()), report);
    CHECK(report.ok && report.warnings.empty());
    CHECK(back.textScale == 1.25f && back.reduceMotion == true && back.flashLimit == 0.5f && back.highContrast == true);
    CHECK(back.colourVision == ColourVision::Deuteranopia && back.captions == true && back.captionSize == 32.0f && back.captionBacking == 0.8f);
    CHECK(back.holdToToggle && *back.holdToToggle == (std::vector<std::string>{"Aim", "Sprint"}));
    CHECK(written(back) == written(statedAccessibility()));
    for (const char* word : {"none", "protanopia", "deuteranopia", "tritanopia"}) {
        LoadReport one;
        const PlayerSettings chosen = read(std::string(R"({"Accessibility": {"ColourVision": ")") + word + "\"}}", one);
        CHECK(chosen.colourVision.has_value() && one.warnings.empty());
        CHECK_MSG(written(chosen).find(std::string("\"ColourVision\": \"") + word + "\"") != std::string::npos, word);
    }

    PlayerSettings none;
    CHECK(written(none).find("Accessibility") == std::string::npos);   // nothing chosen, nothing said
    PlayerSettings cleared;
    cleared.holdToToggle = std::vector<std::string>{};
    LoadReport empty;
    const PlayerSettings again = read(written(cleared), empty);
    CHECK(again.holdToToggle && again.holdToToggle->empty());   // "no switches" is a choice
}

void testABadFieldCostsOnlyItself() {
    const char* bad[][2] = {
        {"TextScale", "4"}, {"TextScale", "\"big\""}, {"ReduceMotion", "1"}, {"FlashLimit", "-0.1"}, {"HighContrast", "\"yes\""},
        {"ColourVision", "\"rose\""}, {"Captions", "0"}, {"CaptionSize", "11"}, {"CaptionBacking", "1.5"}, {"HoldToToggle", "\"Sprint\""},
    };
    for (const auto& [key, value] : bad) {
        std::string text = written(statedAccessibility());
        const std::size_t at = text.find("\"" + std::string(key) + "\": ");
        CHECK(at != std::string::npos);
        if (at == std::string::npos) continue;
        const std::size_t from = at + std::string(key).size() + 4;
        std::size_t to = from;
        if (text[from] == '[') to = text.find(']', from) + 1;
        else while (text[to] != ',' && text[to] != '\n') ++to;
        text.replace(from, to - from, value);
        LoadReport report;
        const PlayerSettings got = read(text, report);
        CHECK_MSG(report.ok && report.warnings.size() == 1 && report.warnings[0].find(std::string("Accessibility.") + key) != std::string::npos,
                  std::string(key) + " = " + value + ": " + (report.warnings.empty() ? std::string("no warning") : report.warnings[0]));
        const bool present[] = {got.textScale.has_value(),     got.reduceMotion.has_value(), got.flashLimit.has_value(),
                                got.highContrast.has_value(),  got.colourVision.has_value(), got.captions.has_value(),
                                got.captionSize.has_value(),   got.captionBacking.has_value(), got.holdToToggle.has_value()};
        int stated = 0;
        for (const bool one : present) stated += one ? 1 : 0;
        CHECK_EQ(stated, 8);
    }
    LoadReport report;
    const PlayerSettings got = read(R"({"Accessibility": {"HoldToToggle": ["Sprint", 7, "", "Sprint", "Aim"]}})", report);
    CHECK(got.holdToToggle && *got.holdToToggle == (std::vector<std::string>{"Sprint", "Aim"}));
    CHECK_EQ(report.warnings.size(), std::size_t{2});   // the number and the empty name; a name said twice is said once
    LoadReport whole;
    CHECK(!read(R"({"Accessibility": 3})", whole).textScale && whole.warnings.size() == 1);
}

void testWhatThisBuildDoesNotKnowIsKept() {
    LoadReport report;
    PlayerSettings settings = read(R"({"Accessibility": {"ScreenShake": 0.25, "TextScale": 2}})", report);
    CHECK(report.ok && report.warnings.empty() && settings.textScale == 2.0f);
    const std::string text = written(settings);
    CHECK(text.find("\"ScreenShake\": 0.25") != std::string::npos);
    CHECK(PlayerSettings::IsReservedName("Accessibility"));
    std::string why;
    CHECK(!settings.SetExtra("Accessibility", Json::Value(1.0), &why) && !why.empty());
    CHECK(settings.SetExtra("MyAccessibility", Json::Value(1.0)));   // CONTROL
}

void testApplyingThePlayersChoices() {
    restInput();
    AccessibilitySettings live;
    live.captionSize = 40.0f;   // a game's own default, not stated by the player
    PlayerSettings partial;
    partial.textScale = 2.0f;
    partial.captions = true;
    PlayerSettings::Targets targets;
    targets.accessibility = &live;
    const ApplyReport report = partial.Apply(targets);
    CHECK(report.Requested("Accessibility.TextScale") && report.Requested("Accessibility.Captions"));
    CHECK_EQ(report.items.size(), std::size_t{2});
    CHECK(live.textScale == 2.0f && live.captions && live.captionSize == 40.0f);   // what was not stated is left

    entt::registry registry;
    PlayerSettings nothing;
    nothing.Apply(registry);
    CHECK(registry.ctx().find<AccessibilitySettings>() == nullptr);   // nothing chosen: no settings made
    PlayerSettings switches;
    switches.holdToToggle = std::vector<std::string>{"Sprint"};
    CHECK(switches.Apply(registry).Requested("Accessibility.HoldToToggle"));
    CHECK((Input::ToggleActions() == std::vector<std::string>{"Sprint"}));
    CHECK(registry.ctx().find<AccessibilitySettings>() == nullptr);   // the switches are Input's
    statedAccessibility().Apply(registry);
    statedAccessibility().Apply(registry);
    const AccessibilitySettings applied = Accessibility::Of(registry);
    CHECK(applied.textScale == 1.25f && applied.reduceMotion && applied.flashLimit == 0.5f && applied.highContrast && applied.captions);
    CHECK(applied.colourVision == ColourVision::Deuteranopia && applied.captionSize == 32.0f && applied.captionBacking == 0.8f);
    CHECK((Input::ToggleActions() == std::vector<std::string>{"Aim", "Sprint"}));

    PlayerSettings::Targets noControls;
    noControls.applyControls = false;
    switches.Apply(noControls);
    CHECK_EQ(Input::ToggleActions().size(), std::size_t{2});   // the controls are not asked for: the switches are left
    PlayerSettings cleared;
    cleared.holdToToggle = std::vector<std::string>{};
    cleared.Apply(registry);
    CHECK(Input::ToggleActions().empty());
    Input::SetToggleActions({});
    restInput();
}

void testStopPutsTheAccessibilityBack() {
    restInput();
    entt::registry registry;
    PlayMode play;
    CHECK(play.Play(registry).ok);
    statedAccessibility().Apply(registry);   // a game's script or layer during Play
    CHECK(play.Stop(registry).ok);
    CHECK(registry.ctx().find<AccessibilitySettings>() == nullptr);
    AccessibilitySettings editors;
    editors.textScale = 1.5f;
    registry.ctx().insert_or_assign(editors);
    CHECK(play.Play(registry).ok);
    statedAccessibility().Apply(registry);
    CHECK(Accessibility::TextScale(registry) == 1.25f);   // CONTROL
    CHECK(play.Stop(registry).ok);
    CHECK(Accessibility::TextScale(registry) == 1.5f && !Accessibility::Of(registry).captions);
    Input::SetToggleActions({});
    restInput();
}

// ============================================ The colour filter's matrices ===============================================================

void checkVec(const glm::vec3& got, const glm::vec3& want) {
    CHECK_NEAR(got.x, want.x);
    CHECK_NEAR(got.y, want.y);
    CHECK_NEAR(got.z, want.z);
}

void testTheColourMatrices() {
    const glm::vec3 white(1.0f), red(1.0f, 0.0f, 0.0f), green(0.0f, 1.0f, 0.0f);
    CHECK(Accessibility::ColourFilterMatrix(ColourVision::None, false) == glm::mat3(1.0f));
    CHECK(Accessibility::ColourFilterMatrix(ColourVision::None, true) == glm::mat3(1.0f));
    for (const ColourVision mode : {ColourVision::Protanopia, ColourVision::Deuteranopia, ColourVision::Tritanopia}) {
        for (const bool daltonise : {false, true}) checkVec(Accessibility::ColourFilterMatrix(mode, daltonise) * white, white);   // white stays white
        CHECK(Accessibility::ColourFilterMatrix(mode, false) != Accessibility::ColourFilterMatrix(mode, true));
    }
    // Machado et al. 2009, severity 1: the first column is what pure red becomes.
    checkVec(Accessibility::ColourFilterMatrix(ColourVision::Protanopia, false) * red, {0.152286f, 0.114503f, -0.003882f});
    checkVec(Accessibility::ColourFilterMatrix(ColourVision::Deuteranopia, false) * red, {0.367322f, 0.280085f, -0.011820f});
    checkVec(Accessibility::ColourFilterMatrix(ColourVision::Tritanopia, false) * green, {-0.076749f, 0.930809f, 0.691367f});
    // Daltonised: the lost part of red moves into green and blue.
    checkVec(Accessibility::ColourFilterMatrix(ColourVision::Protanopia, true) * red, {1.0f, 0.478897f, 0.597282f});
    checkVec(Accessibility::ColourFilterMatrix(ColourVision::Tritanopia, true) * green,
             {0.0f + 1.0f * 0.076749f + 0.7f * -0.691367f, 1.0f + 0.7f * -0.691367f + (1.0f - 0.930809f), 0.0f});
}

void runTests() {
    const ::test::OwnTempFolder ownTemp("accessibility");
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
    testCaptionTracksAreReadOrRefusedWhole();
    testTheClipSaysWhichTrack();
    testALineShowsFromItsStartToItsEnd();
    testVoicesShareTheScreen();
    testTheEngineListsTheVoicesThatSound();
    testTheAudioSystemWritesWhatShouldShow();
    testTheHudDrawsTheCaptionsAtTheBottomInTheMiddle();
    testCaptionsShowWithTheHudHiddenAndTheBackingIsSet();
    testCaptionsKeepAboveTheSafeAreaWithoutWidgets();
    testCaptionsAreDrawnInTheFaceTheFileNames();
    testTheSettingsFileKeepsThePlayersChoices();
    testABadFieldCostsOnlyItself();
    testWhatThisBuildDoesNotKnowIsKept();
    testApplyingThePlayersChoices();
    testStopPutsTheAccessibilityBack();
    testTheColourMatrices();
    testAWordOnADiscardedFrameTurnsNoSwitch();
    testADiscardedFrameShowsASwitchedKeyToFrameReaders();
    testAWordSaidAfterATickTurnsNoSwitchTwice();
}

} // namespace

TEST_MAIN("test_accessibility", 320)
