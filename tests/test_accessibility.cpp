// Accessibility (HU10, core/Accessibility.hpp): text scale, reduce-motion, the flash limit, hold-to-toggle, captions and their persistence. No device: the HUD is drawn by
// an ImGui context with no backend (test_touch's and test_localisation's way), sound by a headless audio engine.

#include "TestHarness.hpp"

#include "core/Accessibility.hpp"
#include "core/Components.hpp"
#include "core/TouchControls.hpp"
#include "core/UICanvas.hpp"
#include "core/UIInput.hpp"
#include "core/UISystem.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <optional>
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

void runTests() {
    testTheSettingsDefaultToTodayAndAreHeld();
    testTextScaleGrowsWhatTheHudDraws();
    testAStackMakesRoomForScaledText();
    testMeasureTextSaysWhatIsDrawn();
}

} // namespace

TEST_MAIN("test_accessibility", 20)
