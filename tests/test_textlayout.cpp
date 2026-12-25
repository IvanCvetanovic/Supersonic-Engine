// Tests for what the UI does with a label's characters (HU5): the layout of core/UIText.hpp (wrap, kinsoku, line limit, ellipsis, shrink, alignment), and what the canvas
// draws, measures and hit tests with it, right to left included.
//
// No device and no window: an ImGui context with no backend that makes its own textures, as test_uitext's is. The fonts are the two fixture faces of
// tests/fixtures/ui/fonts. WORKING_DIRECTORY is the repository root (tests/CMakeLists.txt), where those files are.

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/UICanvas.hpp"
#include "core/UIFonts.hpp"
#include "core/UISystem.hpp"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cfloat>
#include <functional>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

const std::string kTable = "tests/fixtures/ui/fonts.json";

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

// One frame: the registry's UI drawn by the system, and `probe` (if any) drawn into the same window by hand.
void frame(entt::registry& registry, const std::function<void(ImDrawList*)>& probe = {}, const UICanvas::UIPointer* pointer = nullptr) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(1920.0f, 1080.0f));
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);
    if (probe) probe(ImGui::GetWindowDrawList());
    UICanvas::UIPointer away;
    away.position = glm::vec2(-4000.0f);
    UISystem::Render(registry, kScreen, pointer != nullptr ? *pointer : away, UICanvas::UIKeyboard{}, glm::mat4(1.0f));
    ImGui::End();
    ImGui::Render();
}

glm::vec4 toVec4(ImU32 color) {
    return glm::vec4(static_cast<float>((color >> IM_COL32_R_SHIFT) & 0xFF) / 255.0f, static_cast<float>((color >> IM_COL32_G_SHIFT) & 0xFF) / 255.0f,
                     static_cast<float>((color >> IM_COL32_B_SHIFT) & 0xFF) / 255.0f, static_cast<float>((color >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f);
}

// Every vertex of one colour, in the order they were drawn. A label's glyphs are its own colour, so these are one element's picture.
std::vector<ImDrawVert> verticesOf(ImU32 colour) {
    std::vector<ImDrawVert> out;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        for (const ImDrawVert& vertex : data->CmdLists[list]->VtxBuffer) {
            if (vertex.col == colour) out.push_back(vertex);
        }
    }
    return out;
}

bool samePicture(const std::vector<ImDrawVert>& a, const std::vector<ImDrawVert>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (!::test::nearly(a[i].pos.x, b[i].pos.x, 1e-3f) || !::test::nearly(a[i].pos.y, b[i].pos.y, 1e-3f)) return false;
        if (a[i].uv.x != b[i].uv.x || a[i].uv.y != b[i].uv.y) return false;
    }
    return true;
}

ImU32 systemColour(int index) { return IM_COL32(10, 200, 10 + index, 255); }
ImU32 referenceColour(int index) { return IM_COL32(200, 10, 10 + index, 255); }

void defineTheFixtureFaces() {
    UIFonts::Reset();
    const UIFonts::TableResult table = UIFonts::LoadTable(kTable);
    CHECK_MSG(table.ok && table.faces == 3, "the fixture table loads three faces: " + table.message);
}

ImFont* faceNamed(const std::string& name) {
    ImFont* face = name.empty() ? ImGui::GetFont() : UIFonts::Resolve(name);
    return face != nullptr ? face : ImGui::GetFont();
}

entt::entity addLabel(entt::registry& registry, int colour, const std::string& text, const glm::vec2& offset, const std::string& face = {}, float wrap = 0.0f) {
    const entt::entity entity = registry.create();
    auto& label = registry.emplace<UITextComponent>(entity);
    label.text = text;
    label.anchor = UIAnchor::TopLeft;
    label.offset = offset;
    label.fontSize = 32.0f;
    label.font = face;
    label.wrapWidth = wrap;
    label.shadow = false;
    label.color = toVec4(systemColour(colour));
    return entity;
}

} // namespace

// --- the path a label took before HU5 ----------------------------------------------------------------------------------------------------------------------

// The calls the canvas made for a label, a caption, a toggle's caption and a field's placeholder before HU5, written out here (UISystem.cpp at 1bdaf1e), each in a colour of its
// own beside the canvas's. A label that needs none of HU5 (no right-to-left or Arabic letter, no CJK to wrap, no overflow, no line limit, start alignment, a left-to-right
// canvas) must be drawn by exactly these calls: the same vertices, in the same order, with the same texture coordinates.
static void testALabelThatNeedsNoneOfItDrawsWhatItAlwaysDrew() {
    HeadlessImGui imgui;
    defineTheFixtureFaces();
    UIFonts::FlushPending();
    entt::registry registry;

    struct Plain { const char* text; const char* face; float wrap; };
    const std::vector<Plain> plain = {
        {"Level 12: 3 of 4 gems", "", 0.0f},
        {"A wrapped label of several words that does not fit on one line, so ImGui breaks it at the blanks.", "", 260.0f},
        {"two lines\nwith a newline", "", 0.0f},
        {"\xC3\x89t\xC3\xA9 \xC3\xA0 c\xC3\xB4t\xC3\xA9, voil\xC3\xA0", "body", 0.0f},                    // accented Latin: bytes over 0x7F, and nothing for HU5 to do
        {"\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\xE3\x80\x82\xE3\x81\x82\xE3\x81\x84\xE3\x81\x86", "japanese", 0.0f},   // Japanese with no wrap width
    };
    for (size_t i = 0; i < plain.size(); ++i) {
        addLabel(registry, static_cast<int>(i), plain[i].text, glm::vec2(40.0f, 20.0f + 130.0f * static_cast<float>(i)), plain[i].face, plain[i].wrap);
    }

    const entt::entity buttonEntity = registry.create();
    auto& button = registry.emplace<UIButtonComponent>(buttonEntity);
    button.label = "Start game";
    button.anchor = UIAnchor::TopRight;
    button.offset = glm::vec2(40.0f, 30.0f);
    button.size = glm::vec2(320.0f, 80.0f);
    button.fontSize = 30.0f;
    button.textColor = toVec4(systemColour(10));

    const entt::entity toggleEntity = registry.create();
    auto& toggle = registry.emplace<UIToggleComponent>(toggleEntity);
    toggle.label = "Sound effects";
    toggle.anchor = UIAnchor::TopRight;
    toggle.offset = glm::vec2(40.0f, 140.0f);
    toggle.size = glm::vec2(320.0f, 48.0f);
    toggle.fontSize = 28.0f;
    toggle.textColor = toVec4(systemColour(11));

    const entt::entity fieldEntity = registry.create();
    auto& field = registry.emplace<UITextFieldComponent>(fieldEntity);
    field.placeholder = "Your name";
    field.anchor = UIAnchor::TopRight;
    field.offset = glm::vec2(40.0f, 220.0f);
    field.size = glm::vec2(320.0f, 64.0f);
    field.fontSize = 28.0f;
    field.placeholderColor = toVec4(systemColour(12));

    const auto reference = [&](ImDrawList* draw) {
        for (size_t i = 0; i < plain.size(); ++i) {
            ImFont* face = faceNamed(plain[i].face);
            const ImVec2 measured = face->CalcTextSizeA(32.0f, FLT_MAX, plain[i].wrap, plain[i].text);
            const UIRect rect = UICanvas::PlaceMeasured(UIAnchor::TopLeft, glm::vec2(40.0f, 20.0f + 130.0f * static_cast<float>(i)), glm::vec2(measured.x, measured.y), kScreen);
            draw->AddText(face, 32.0f, ImVec2(rect.min.x, rect.min.y), referenceColour(static_cast<int>(i)), plain[i].text, nullptr, plain[i].wrap);
        }
        ImFont* face = ImGui::GetFont();
        {
            const UIRect rect = UICanvas::Place(UIAnchor::TopRight, glm::vec2(40.0f, 30.0f), glm::vec2(320.0f, 80.0f), kScreen);
            const ImVec2 measured = face->CalcTextSizeA(30.0f, FLT_MAX, 0.0f, "Start game");
            const glm::vec2 centre = (rect.min + rect.max) * 0.5f;
            draw->AddText(face, 30.0f, ImVec2(centre.x - measured.x * 0.5f, centre.y - measured.y * 0.5f), referenceColour(10), "Start game");
        }
        {
            const UIRect rect = UICanvas::Place(UIAnchor::TopRight, glm::vec2(40.0f, 140.0f), glm::vec2(320.0f, 48.0f), kScreen);
            const ImVec2 measured = face->CalcTextSizeA(28.0f, FLT_MAX, 0.0f, "Sound effects");
            draw->AddText(face, 28.0f, ImVec2(rect.min.x + 48.0f + 10.0f, (rect.min.y + rect.max.y) * 0.5f - measured.y * 0.5f), referenceColour(11), "Sound effects");
        }
        {
            const UIRect rect = UICanvas::Place(UIAnchor::TopRight, glm::vec2(40.0f, 220.0f), glm::vec2(320.0f, 64.0f), kScreen);
            const ImVec2 measured = face->CalcTextSizeA(28.0f, FLT_MAX, 0.0f, "Your name");
            draw->AddText(face, 28.0f, ImVec2(rect.min.x + 10.0f, (rect.min.y + rect.max.y) * 0.5f - measured.y * 0.5f), referenceColour(12), "Your name");
        }
    };

    // Twice: the first frame bakes the glyphs, so the second draws from an atlas that no longer moves.
    frame(registry, reference);
    frame(registry, reference);
    for (const int index : {0, 1, 2, 3, 4, 10, 11, 12}) {
        const std::vector<ImDrawVert> ours = verticesOf(systemColour(index));
        const std::vector<ImDrawVert> theirs = verticesOf(referenceColour(index));
        CHECK_MSG(!ours.empty() && samePicture(ours, theirs), "element " + std::to_string(index) + " is drawn by the calls it was always drawn by (" +
                  std::to_string(ours.size()) + " vertices against " + std::to_string(theirs.size()) + ")");
    }

    // CONTROL: the comparison can tell a different picture from the same one - one pixel to the side, or another string, is not the same.
    frame(registry, [&](ImDrawList* draw) {
        ImFont* face = ImGui::GetFont();
        const UIRect rect = UICanvas::PlaceMeasured(UIAnchor::TopLeft, glm::vec2(41.0f, 20.0f), glm::vec2(face->CalcTextSizeA(32.0f, FLT_MAX, 0.0f, plain[0].text).x, 32.0f), kScreen);
        draw->AddText(face, 32.0f, ImVec2(rect.min.x, rect.min.y), referenceColour(0), plain[0].text);
        draw->AddText(face, 32.0f, ImVec2(40.0f, 20.0f), referenceColour(1), "Level 13: 3 of 4 gems");
    });
    CHECK_MSG(!samePicture(verticesOf(systemColour(0)), verticesOf(referenceColour(0))), "a label one pixel to the side is another picture");
    CHECK_MSG(!samePicture(verticesOf(systemColour(0)), verticesOf(referenceColour(1))), "and so is another digit");
    UIFonts::Reset();
}

static void runTests() {
    testALabelThatNeedsNoneOfItDrawsWhatItAlwaysDrew();
}

TEST_MAIN("test_textlayout", 10)
