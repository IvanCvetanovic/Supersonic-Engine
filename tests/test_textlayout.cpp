// Tests for what the UI does with a label's characters (HU5): the layout of core/UIText.hpp (wrap, kinsoku, line limit, ellipsis, shrink, alignment), and what the canvas
// draws, measures and hit tests with it, right to left included.
//
// No device and no window: an ImGui context with no backend that makes its own textures, as test_uitext's is. The fonts are the two fixture faces of
// tests/fixtures/ui/fonts. WORKING_DIRECTORY is the repository root (tests/CMakeLists.txt), where those files are.

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/SceneSerializer.hpp"
#include "core/TextShaping.hpp"
#include "core/UICanvas.hpp"
#include "core/UIFonts.hpp"
#include "core/UISystem.hpp"
#include "core/UIText.hpp"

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

    // One with its shadow: drawn first, a fraction of the size down and right, in black with 160/255 of the label's alpha (a shadow alpha no other element uses here).
    const entt::entity shadowed = addLabel(registry, 8, "With a shadow", glm::vec2(900.0f, 600.0f));
    registry.get<UITextComponent>(shadowed).shadow = true;
    registry.get<UITextComponent>(shadowed).color.a = 0.5f;

    const auto reference = [&](ImDrawList* draw) {
        {
            ImFont* face = ImGui::GetFont();
            const ImVec2 measured = face->CalcTextSizeA(32.0f, FLT_MAX, 0.0f, "With a shadow");
            const UIRect rect = UICanvas::PlaceMeasured(UIAnchor::TopLeft, glm::vec2(900.0f, 600.0f), glm::vec2(measured.x, measured.y), kScreen);
            const float drop = std::max(1.0f, 32.0f * 0.06f);
            draw->AddText(face, 32.0f, ImVec2(rect.min.x + drop, rect.min.y + drop), IM_COL32(0, 0, 0, 81), "With a shadow", nullptr, 0.0f);
            draw->AddText(face, 32.0f, ImVec2(rect.min.x, rect.min.y), IM_COL32(200, 10, 18, 128), "With a shadow", nullptr, 0.0f);
        }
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

    const std::vector<ImDrawVert> shadowOurs = verticesOf(IM_COL32(0, 0, 0, 80));
    CHECK_MSG(!shadowOurs.empty() && samePicture(shadowOurs, verticesOf(IM_COL32(0, 0, 0, 81))), "the shadow is drawn where it was");
    CHECK_MSG(samePicture(verticesOf(IM_COL32(10, 200, 18, 128)), verticesOf(IM_COL32(200, 10, 18, 128))) && !verticesOf(IM_COL32(10, 200, 18, 128)).empty(),
              "and the text over it");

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

// --- the layout, over a face that is easy to add up --------------------------------------------------------------------------------------------------------

namespace {

using UIText::Align;
using UIText::Direction;
using UIText::Overflow;

// A face where a Japanese or Chinese character is one pixel size wide, a combining mark a quarter and everything else half; `without` is a code point it has no glyph for.
UIText::Metrics fixedMetrics(char32_t without = 0) {
    UIText::Metrics metrics;
    metrics.advance = [](char32_t c, float size) {
        if (TextShaping::BidiClassOf(c) == TextShaping::BidiClass::NSM) return size * 0.25f;
        return TextShaping::BreaksAnywhere(c) ? size : size * 0.5f;
    };
    metrics.hasGlyph = [without](char32_t c) { return c != without; };
    return metrics;
}

UIText::Style style(float wrap = 0.0f, float maxWidth = 0.0f, Overflow overflow = Overflow::Visible, int maxLines = 0) {
    UIText::Style s;
    s.size = 20.0f;
    s.wrapWidth = wrap;
    s.maxWidth = maxWidth;
    s.overflow = overflow;
    s.maxLines = maxLines;
    return s;
}

std::vector<std::string> linesOf(const UIText::Result& result) {
    std::vector<std::string> out;
    for (const UIText::Line& line : result.lines) out.push_back(line.text);
    return out;
}

std::string shown(const std::vector<std::string>& lines) {
    std::string out;
    for (const std::string& line : lines) out += "[" + line + "]";
    return out;
}

void checkLines(const std::string& text, const UIText::Style& how, const std::vector<std::string>& want, const char* what) {
    const std::vector<std::string> got = linesOf(UIText::Layout(text, how, fixedMetrics()));
    CHECK_MSG(got == want, std::string(what) + ": " + shown(got) + " and not " + shown(want));
}

std::string utf8(const std::u32string& text) { return TextShaping::EncodeUtf8(text); }

} // namespace

static void testLinesBreakAtBlanksAndHyphens() {
    checkLines("aaa bbb ccc", style(70.0f), {"aaa bbb", "ccc"}, "greedy at the blanks");
    checkLines("aaa bbb ccc", style(200.0f), {"aaa bbb ccc"}, "CONTROL: a wider limit is one line");
    checkLines("aaa    bbb", style(40.0f), {"aaa", "bbb"}, "the blanks at the break are left out");
    checkLines("  aaa\n  b", style(200.0f), {"  aaa", "  b"}, "blanks written after a newline stay");
    checkLines("well-known fact", style(60.0f), {"well-", "known", "fact"}, "after a hyphen");
    checkLines("ab -555", style(40.0f), {"ab", "-555"}, "not after a minus sign");
    checkLines("ab word !", style(70.0f), {"ab", "word !"}, "a '!' does not start a line, even after a blank");
    checkLines("aaaa\xE2\x80\x8B" "bbbb", style(40.0f), {"aaaa", "bbbb"}, "at a zero width space, which is not drawn");
    checkLines("aaa\xC2\xA0" "bbb", style(40.0f), {"aaa\xC2\xA0", "bbb"}, "a no-break space is not a break (the word is broken for length)");
    checkLines("abcdefghij", style(40.0f), {"abcd", "efgh", "ij"}, "a word longer than the line is broken");
    checkLines(utf8(U"abc\u0301de"), style(32.0f), {"ab", utf8(U"c\u0301d"), "e"}, "a mark stays with its letter");
    checkLines("", style(40.0f), {""}, "no text is one empty line");
    checkLines("a\n", style(40.0f), {"a"}, "a newline at the end adds no line");
    checkLines("a\n\nb", style(40.0f), {"a", "", "b"}, "an empty line between is kept");

    const UIText::Result measured = UIText::Layout("aaa bbb ccc", style(70.0f), fixedMetrics());
    CHECK(measured.width == 70.0f && measured.height() == 40.0f && measured.size == 20.0f && !measured.truncated && measured.clipWidth == 0.0f);
    CHECK(measured.lines.size() == 2 && measured.lines[0].width == 70.0f && measured.lines[1].width == 30.0f);
}

static void testJapaneseBreaksAndKinsoku() {
    checkLines(utf8(U"\u3042\u3042\u3042\u3042\u3042\u3044"), style(80.0f), {utf8(U"\u3042\u3042\u3042\u3042"), utf8(U"\u3042\u3044")}, "between any two kana");
    checkLines(utf8(U"\u3042\u3042\u3042\u3042\u3002\u3044"), style(80.0f), {utf8(U"\u3042\u3042\u3042"), utf8(U"\u3042\u3002\u3044")},
               "a full stop does not start a line");
    checkLines(utf8(U"\u3042\u3042\u3042\u300C\u3044\u3044\u300D"), style(80.0f), {utf8(U"\u3042\u3042\u3042"), utf8(U"\u300C\u3044\u3044\u300D")},
               "an opening bracket does not end one");
    checkLines(utf8(U"\u3042\u3042\u3042\u3083\u30FC"), style(80.0f), {utf8(U"\u3042\u3042"), utf8(U"\u3042\u3083\u30FC")}, "nor a small kana or a long mark start one");
    checkLines("abc" + utf8(U"\u65E5\u672C"), style(40.0f), {"abc", utf8(U"\u65E5\u672C")}, "between Latin and kanji");
    checkLines(utf8(U"\u3042\u3042\u3042\u3042\u3002"), style(200.0f), {utf8(U"\u3042\u3042\u3042\u3042\u3002")}, "CONTROL: a wider limit is one line");
    CHECK(UIText::MayNotStartALine(U'\u3001') && UIText::MayNotStartALine(U')') && !UIText::MayNotStartALine(U'\u300C') && !UIText::MayNotStartALine(U'a'));
    CHECK(UIText::MayNotEndALine(U'\u300C') && UIText::MayNotEndALine(U'(') && !UIText::MayNotEndALine(U'\u3001') && !UIText::MayNotEndALine(U'a'));
}

static void testTheLineLimitAndTheEllipsis() {
    const std::string dots = "\xE2\x80\xA6";
    UIText::Result cut = UIText::Layout("aaa bbb ccc", style(30.0f, 0.0f, Overflow::Visible, 2), fixedMetrics());
    CHECK_MSG((linesOf(cut) == std::vector<std::string>{"aaa", "bbb"}) && cut.truncated, "visible: the lines past the limit are left out: " + shown(linesOf(cut)));

    cut = UIText::Layout("aaa bbb ccc", style(30.0f, 0.0f, Overflow::Ellipsis, 2), fixedMetrics());
    CHECK_MSG((linesOf(cut) == std::vector<std::string>{"aaa", "bb" + dots}) && cut.truncated && cut.width <= 30.0f,
              "ellipsis: the last line makes room for the mark: " + shown(linesOf(cut)));
    cut = UIText::Layout("aaa bbb ccc", style(30.0f, 0.0f, Overflow::Ellipsis, 2), fixedMetrics(0x2026));
    CHECK_MSG((linesOf(cut) == std::vector<std::string>{"aaa", "..."}) && cut.width <= 30.0f, "three dots where the face has no U+2026: " + shown(linesOf(cut)));

    cut = UIText::Layout("Hello world", style(0.0f, 60.0f, Overflow::Ellipsis), fixedMetrics());
    CHECK_MSG((linesOf(cut) == std::vector<std::string>{"Hello" + dots}) && cut.width == 60.0f && cut.truncated && cut.clipWidth == 0.0f,
              "one line cut at the width, no blank before the mark: " + shown(linesOf(cut)));
    cut = UIText::Layout(utf8(U"abc\u0301de"), style(0.0f, 40.0f, Overflow::Ellipsis), fixedMetrics());
    CHECK_MSG((linesOf(cut) == std::vector<std::string>{"ab" + dots}), "a letter is cut with its mark, never the mark alone: " + shown(linesOf(cut)));
    cut = UIText::Layout("Hello", style(0.0f, 60.0f, Overflow::Ellipsis), fixedMetrics());
    CHECK_MSG((linesOf(cut) == std::vector<std::string>{"Hello"}) && !cut.truncated, "CONTROL: text that fits is not marked");

    cut = UIText::Layout("Hello world", style(0.0f, 60.0f, Overflow::Clip), fixedMetrics());
    CHECK_MSG((linesOf(cut) == std::vector<std::string>{"Hello world"}) && cut.clipWidth == 60.0f && cut.width == 60.0f, "clip: the text whole, to be clipped at the width");
    cut = UIText::Layout("Hello world", style(0.0f, 60.0f), fixedMetrics());
    CHECK_MSG(cut.width == 110.0f && cut.clipWidth == 0.0f && !cut.truncated, "visible: a line wider than the limit is left as it is");
}

static void testShrinkToFit() {
    const std::string dots = "\xE2\x80\xA6";
    UIText::Result fit = UIText::Layout("Hello world", style(0.0f, 88.0f, Overflow::ShrinkToFit), fixedMetrics());
    CHECK_MSG(fit.size == 16.0f && !fit.truncated && fit.width == 88.0f && (linesOf(fit) == std::vector<std::string>{"Hello world"}),
              "made small enough: " + std::to_string(fit.size));
    fit = UIText::Layout("Hello world", style(0.0f, 200.0f, Overflow::ShrinkToFit), fixedMetrics());
    CHECK_MSG(fit.size == 20.0f && !fit.truncated, "CONTROL: text that fits keeps its size");
    fit = UIText::Layout("Hello world", style(0.0f, 20.0f, Overflow::ShrinkToFit), fixedMetrics());
    CHECK_MSG(fit.size == 10.0f && fit.truncated && (linesOf(fit) == std::vector<std::string>{"Hel" + dots}),
              "no smaller than half, then the ellipsis: " + std::to_string(fit.size) + " " + shown(linesOf(fit)));
    UIText::Style quarter = style(0.0f, 20.0f, Overflow::ShrinkToFit);
    quarter.minScale = 0.25f;
    CHECK(UIText::Layout("Hello world", quarter, fixedMetrics()).size == 5.0f);
    fit = UIText::Layout("abcdefgh", style(60.0f, 0.0f, Overflow::ShrinkToFit), fixedMetrics());
    CHECK_MSG(fit.size == 15.0f && fit.lines.size() == 1, "smaller rather than breaking a word: " + std::to_string(fit.size));
    fit = UIText::Layout("aaaa bbbb cccc", style(60.0f, 0.0f, Overflow::ShrinkToFit, 2), fixedMetrics());
    CHECK_MSG(fit.size == 13.0f && (linesOf(fit) == std::vector<std::string>{"aaaa bbbb", "cccc"}) && !fit.truncated,
              "smaller to stay within the lines: " + std::to_string(fit.size) + " " + shown(linesOf(fit)));
}

static void testAlignmentAndDirection() {
    const auto xs = [](Align align, bool rtlCanvas = false) {
        UIText::Style how = style();
        how.align = align;
        how.canvasRightToLeft = rtlCanvas;
        std::vector<float> out;
        for (const UIText::Line& line : UIText::Layout("a\nbbbb", how, fixedMetrics()).lines) out.push_back(line.x);
        return out;
    };
    CHECK((xs(Align::Start) == std::vector<float>{0.0f, 0.0f}));
    CHECK((xs(Align::Left) == std::vector<float>{0.0f, 0.0f}));
    CHECK((xs(Align::Center) == std::vector<float>{15.0f, 0.0f}));
    CHECK((xs(Align::Right) == std::vector<float>{30.0f, 0.0f}));
    CHECK((xs(Align::End) == std::vector<float>{30.0f, 0.0f}));
    CHECK_MSG((xs(Align::Start, true) == std::vector<float>{30.0f, 0.0f}), "in a right-to-left canvas the start is the right");
    CHECK_MSG((xs(Align::End, true) == std::vector<float>{0.0f, 0.0f}), "and the end the left");
    CHECK_MSG((xs(Align::Left, true) == std::vector<float>{0.0f, 0.0f}), "left is left");

    // Hebrew: two lines of a right-to-left paragraph sit on the right; lines stay in the order written.
    const UIText::Result hebrew = UIText::Layout(utf8(U"\u05D0\u05D1\n\u05D0"), style(), fixedMetrics());
    CHECK_MSG((linesOf(hebrew) == std::vector<std::string>{utf8(U"\u05D1\u05D0"), utf8(U"\u05D0")}) && hebrew.lines[0].x == 0.0f && hebrew.lines[1].x == 10.0f,
              "reordered and on the right: " + shown(linesOf(hebrew)));
    checkLines(utf8(U"\u05D0\u05D0 \u05D1\u05D1"), style(30.0f), {utf8(U"\u05D0\u05D0"), utf8(U"\u05D1\u05D1")}, "a right-to-left wrap keeps the order of the lines");
    checkLines(utf8(U"\u05D0\u05D1 abc"), style(200.0f), {"abc " + utf8(U"\u05D1\u05D0")}, "Latin inside it");
    checkLines(utf8(U"\u05D0\u05D1\u05D2\u05D3\u05D4"), style(0.0f, 30.0f, Overflow::Ellipsis), {"\xE2\x80\xA6" + utf8(U"\u05D1\u05D0")},
               "the mark is at the end of the text, on the left");
    checkLines(utf8(U"\u0628\u0628"), style(), {utf8(U"\uFE90\uFE91")}, "Arabic is joined");

    UIText::Style asIs = style();
    asIs.direction = Direction::AsIs;
    checkLines(utf8(U"\u0628\u0628"), asIs, {utf8(U"\u0628\u0628")}, "AsIs leaves the text as it is");
    UIText::Style forced = style();
    forced.direction = Direction::RightToLeft;
    checkLines("abc!", forced, {"!abc"}, "forced right to left");
    UIText::Style fallback = style();
    fallback.canvasRightToLeft = true;
    checkLines("123 !", fallback, {"! 123"}, "text with nothing strong takes the canvas's direction");
    fallback.hyphenJoinsNumbers = true;
    checkLines(utf8(U"\u0628 1-2"), fallback, {utf8(U"1-2 \uFE8F")}, "the hyphen option reaches the reorder");
}

static void testWhichLabelsNeedTheLayout() {
    const auto needs = [](const std::string& text, const UIText::Style& how) { return UIText::NeedsLayout(text, how); };
    CHECK(!needs("Start game", style()));
    CHECK(!needs("A long sentence that wraps", style(100.0f)));
    CHECK(!needs("two\nlines", style()));
    CHECK(!needs(utf8(U"\u65E5\u672C"), style()));                                        // Japanese with nothing to wrap
    CHECK(!needs("Caf\xC3\xA9", style(0.0f, 100.0f)));                                     // a width but nothing to do when it passes
    CHECK(needs(utf8(U"\u65E5\u672C"), style(100.0f)));                                    // Japanese to wrap
    CHECK(needs(utf8(U"\u05D0"), style()) && needs(utf8(U"\u0628"), style()) && needs("a\xE2\x80\x8F", style()));
    CHECK(needs("x", style(0.0f, 0.0f, Overflow::Visible, 1)));                             // a line limit
    CHECK(needs("x", style(0.0f, 100.0f, Overflow::Ellipsis)) && needs("x", style(100.0f, 0.0f, Overflow::Clip)));
    CHECK(!needs("x", style(0.0f, 0.0f, Overflow::Ellipsis)));                               // nothing to pass
    UIText::Style how = style();
    how.align = Align::Center;
    CHECK(needs("x", how));
    how.align = Align::Left;
    CHECK(!needs("x", how));
    how = style();
    how.direction = Direction::RightToLeft;
    CHECK(needs("x", how));
    how.direction = Direction::AsIs;
    CHECK(!needs(utf8(U"\u05D0"), how));
    CHECK(needs(utf8(U"\u65E5"), [&] { UIText::Style s = how; s.wrapWidth = 50.0f; return s; }()));
    how = style();
    how.canvasRightToLeft = true;
    CHECK(!needs("x", how));                                                              // one line: the alignment changes nothing
    CHECK(needs("x\ny", how));
    how.wrapWidth = 100.0f;
    CHECK(needs("x y", how));
}

// --- what the canvas draws, measures and saves ------------------------------------------------------------------------------------------------------------

namespace {

// A label drawn by the canvas against lines drawn by hand: each `want` line at its x offset, `size` apart, from the label's top left corner.
struct HandLine {
    std::string text;
    float x;
};

bool drawsAs(entt::registry& registry, int colour, const std::string& face, const glm::vec2& topLeft, const std::vector<HandLine>& want, float size = 32.0f) {
    const auto probe = [&](ImDrawList* draw) {
        for (size_t i = 0; i < want.size(); ++i) {
            draw->AddText(faceNamed(face), size, ImVec2(topLeft.x + want[i].x, topLeft.y + size * static_cast<float>(i)), referenceColour(colour), want[i].text.c_str());
        }
    };
    frame(registry, probe);
    frame(registry, probe);
    const std::vector<ImDrawVert> ours = verticesOf(systemColour(colour));
    return !ours.empty() && samePicture(ours, verticesOf(referenceColour(colour)));
}

float widthOf(const std::string& face, const std::string& text, float size = 32.0f) { return faceNamed(face)->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x; }

struct Bounds {
    float minX{1e9f}, maxX{-1e9f}, minY{1e9f}, maxY{-1e9f};
    bool empty{true};
};

// Where a colour's pixels can land: each vertex held within the clip rectangle of the command that draws it.
Bounds boundsOf(ImU32 colour) {
    Bounds out;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        const ImDrawList* drawn = data->CmdLists[list];
        for (const ImDrawCmd& command : drawn->CmdBuffer) {
            for (unsigned i = 0; i < command.ElemCount; ++i) {
                const ImDrawVert& v = drawn->VtxBuffer[static_cast<int>(command.VtxOffset + drawn->IdxBuffer[static_cast<int>(command.IdxOffset + i)])];
                if (v.col != colour) continue;
                const float x = std::clamp(v.pos.x, command.ClipRect.x, command.ClipRect.z), y = std::clamp(v.pos.y, command.ClipRect.y, command.ClipRect.w);
                out.minX = std::min(out.minX, x);
                out.maxX = std::max(out.maxX, x);
                out.minY = std::min(out.minY, y);
                out.maxY = std::max(out.maxY, y);
                out.empty = false;
            }
        }
    }
    return out;
}

struct Fixture {
    HeadlessImGui imgui;
    entt::registry registry;
    Fixture() {
        defineTheFixtureFaces();
        UIFonts::FlushPending();
    }
    ~Fixture() { UIFonts::Reset(); }
};

} // namespace

static void testAnArabicLabelIsJoinedAndReadFromTheRight() {
    Fixture f;
    const std::string logical = utf8(U"\u0628\u0628 12");
    const std::string visual = utf8(U"12 \uFE90\uFE91");
    addLabel(f.registry, 0, logical, glm::vec2(100.0f, 100.0f), "arabic");
    CHECK_MSG(drawsAs(f.registry, 0, "arabic", glm::vec2(100.0f), {{visual, 0.0f}}), "joined, right to left, the number in its own order");
    CHECK_MSG(!drawsAs(f.registry, 0, "arabic", glm::vec2(100.0f), {{logical, 0.0f}}), "CONTROL: as ImGui draws the stored string it is another picture");
}

static void testAsIsTextIsDrawnAsStored() {
    Fixture f;
    const std::string logical = utf8(U"\u0628\u0628 12");
    f.registry.get<UITextComponent>(addLabel(f.registry, 0, logical, glm::vec2(100.0f, 100.0f), "arabic")).direction = UIText::Direction::AsIs;
    CHECK_MSG(drawsAs(f.registry, 0, "arabic", glm::vec2(100.0f), {{logical, 0.0f}}), "AsIs: the calls it always made");
}

static void testJapaneseWrapsWithKinsoku() {
    Fixture f;
    const std::string kana = utf8(U"\u3042\u3042\u3042\u3042\u3002");
    const float wrap = widthOf("japanese", utf8(U"\u3042\u3042\u3042\u3042")) + 0.5f;
    addLabel(f.registry, 0, kana, glm::vec2(100.0f, 100.0f), "japanese", wrap);
    CHECK_MSG(drawsAs(f.registry, 0, "japanese", glm::vec2(100.0f), {{utf8(U"\u3042\u3042\u3042"), 0.0f}, {utf8(U"\u3042\u3002"), 0.0f}}),
              "the full stop does not start the second line");

    const std::optional<glm::vec2> measured = UISystem::MeasureText(f.registry, kana, "japanese", 32.0f, wrap);
    CHECK_MSG(measured.has_value() && measured->y == 64.0f && ::test::nearly(measured->x, widthOf("japanese", utf8(U"\u3042\u3042\u3042")), 1e-3f),
              "MeasureText measures what is drawn");
}

static void testLineLimitsAndCutsOnTheCanvas() {
    Fixture f;
    const entt::entity stack = f.registry.create();
    auto& column = f.registry.emplace<UIStackComponent>(stack);
    column.anchor = UIAnchor::TopLeft;
    column.offset = glm::vec2(100.0f, 100.0f);
    column.spacing = 10.0f;
    const auto child = [&](int colour, const std::string& text, int order) {
        const entt::entity e = addLabel(f.registry, colour, text, glm::vec2(0.0f));
        f.registry.emplace<HierarchyComponent>(e).parent = stack;
        f.registry.emplace<UIOrderComponent>(e).order = order;
        return e;
    };
    const entt::entity first = child(0, "one\ntwo\nthree", 0);
    child(1, "below", 1);
    frame(f.registry);
    frame(f.registry);
    const float unlimited = boundsOf(systemColour(1)).minY;
    f.registry.get<UITextComponent>(first).maxLines = 1;
    frame(f.registry);
    const float limited = boundsOf(systemColour(1)).minY;
    CHECK_MSG(::test::nearly(unlimited - limited, 64.0f, 1.0f), "one line allowed, the stack gives it one line's height: " + std::to_string(unlimited - limited));
    CHECK(boundsOf(systemColour(0)).maxY < limited);

    // Ellipsis and clip against a width; visible is the control that runs past it.
    const std::string lengthy = "a sentence far too long for its little width";
    const entt::entity cut = addLabel(f.registry, 2, lengthy, glm::vec2(100.0f, 400.0f));
    f.registry.get<UITextComponent>(cut).maxWidth = 200.0f;
    frame(f.registry);
    frame(f.registry);
    CHECK_MSG(boundsOf(systemColour(2)).maxX > 350.0f, "CONTROL: a width with nothing to do about it cuts nothing");
    for (const UIText::Overflow overflow : {UIText::Overflow::Ellipsis, UIText::Overflow::Clip, UIText::Overflow::ShrinkToFit}) {
        f.registry.get<UITextComponent>(cut).overflow = overflow;
        frame(f.registry);
        frame(f.registry);
        const Bounds b = boundsOf(systemColour(2));
        CHECK_MSG(!b.empty && b.maxX <= 300.0f + 1.0f && b.minX >= 99.0f,
                  "overflow " + std::to_string(static_cast<int>(overflow)) + " stays within 200 wide: " + std::to_string(b.maxX));
    }
}

static void testACaptionFittedIntoItsButton() {
    Fixture f;
    const entt::entity e = f.registry.create();
    auto& button = f.registry.emplace<UIButtonComponent>(e);
    button.anchor = UIAnchor::TopLeft;
    button.offset = glm::vec2(500.0f, 100.0f);
    button.size = glm::vec2(200.0f, 80.0f);
    button.fontSize = 32.0f;
    button.label = "A caption much wider than its button";
    button.textColor = toVec4(systemColour(3));
    frame(f.registry);
    frame(f.registry);
    CHECK_MSG(boundsOf(systemColour(3)).maxX > 700.0f, "CONTROL: a caption with no overflow runs out of its button");
    button.overflow = UIText::Overflow::Ellipsis;
    frame(f.registry);
    frame(f.registry);
    const Bounds cut = boundsOf(systemColour(3));
    CHECK_MSG(cut.minX >= 509.0f && cut.maxX <= 691.0f, "cut to the button's width less a margin: " + std::to_string(cut.minX) + " " + std::to_string(cut.maxX));
    button.label = "Short";
    frame(f.registry);
    frame(f.registry);
    const float centre = (boundsOf(systemColour(3)).minX + boundsOf(systemColour(3)).maxX) * 0.5f;
    CHECK_MSG(::test::nearly(centre, 600.0f, 3.0f), "and a short one stays centred: " + std::to_string(centre));
}

static void testCaptionsAndPlaceholdersAreShapedButTypedTextIsNot() {
    Fixture f;
    const std::string logical = utf8(U"\u0628\u0628");
    const std::string visual = utf8(U"\uFE90\uFE91");

    const entt::entity toggleEntity = f.registry.create();
    auto& toggle = f.registry.emplace<UIToggleComponent>(toggleEntity);
    toggle.label = logical;
    toggle.font = "arabic";
    toggle.anchor = UIAnchor::TopLeft;
    toggle.offset = glm::vec2(100.0f, 100.0f);
    toggle.size = glm::vec2(320.0f, 48.0f);
    toggle.fontSize = 32.0f;
    toggle.textColor = toVec4(systemColour(4));
    CHECK_MSG(drawsAs(f.registry, 4, "arabic", glm::vec2(158.0f, 108.0f), {{visual, 0.0f}}), "a toggle's caption");

    const entt::entity fieldEntity = f.registry.create();
    auto& field = f.registry.emplace<UITextFieldComponent>(fieldEntity);
    field.placeholder = logical;
    field.font = "arabic";
    field.anchor = UIAnchor::TopLeft;
    field.offset = glm::vec2(100.0f, 300.0f);
    field.size = glm::vec2(320.0f, 64.0f);
    field.fontSize = 32.0f;
    field.placeholderColor = toVec4(systemColour(5));
    field.textColor = toVec4(systemColour(6));
    CHECK_MSG(drawsAs(f.registry, 5, "arabic", glm::vec2(110.0f, 316.0f), {{visual, 0.0f}}), "a placeholder");
    field.text = logical;
    CHECK_MSG(drawsAs(f.registry, 6, "arabic", glm::vec2(110.0f, 316.0f), {{logical, 0.0f}}), "what was typed stays as stored, for the caret");
}

namespace {

// A loaded registry saves what it loads again (the ids it was given included).
bool stable(entt::registry& loaded) {
    const std::string first = SceneSerializer::SerializeToString(loaded);
    entt::registry again;
    EntityIds::Attach(again);
    return SceneSerializer::DeserializeFromString(again, first).ok && SceneSerializer::SerializeToString(again) == first;
}

} // namespace

static void testTheNewKeysAreSavedOnlyWhenSet() {
    entt::registry registry;
    EntityIds::Attach(registry);
    registry.emplace<UITextComponent>(registry.create());
    registry.emplace<UIButtonComponent>(registry.create());
    const std::string plain = SceneSerializer::SerializeToString(registry);
    for (const char* key : {"Overflow", "MaxLines", "MaxWidth", "MinFontScale", "ParagraphAlign", "Direction"}) {
        CHECK_MSG(plain.find(std::string("\"") + key + "\"") == std::string::npos, std::string("a default component writes no ") + key);
    }

    entt::registry authored;
    EntityIds::Attach(authored);
    auto& text = authored.emplace<UITextComponent>(authored.create());
    text.text = "set";
    text.overflow = UIText::Overflow::ShrinkToFit;
    text.maxLines = 3;
    text.maxWidth = 250.0f;
    text.minFontScale = 0.75f;
    text.paragraphAlign = UIText::Align::End;
    text.direction = UIText::Direction::RightToLeft;
    auto& button = authored.emplace<UIButtonComponent>(authored.create());
    button.label = "set";
    button.overflow = UIText::Overflow::Clip;
    const std::string scene = SceneSerializer::SerializeToString(authored);
    entt::registry back;
    EntityIds::Attach(back);
    CHECK_MSG(SceneSerializer::DeserializeFromString(back, scene).ok, scene);
    int labels = 0, buttons = 0;
    for (auto [e, t] : back.view<UITextComponent>().each()) {
        ++labels;
        CHECK(t.overflow == UIText::Overflow::ShrinkToFit && t.maxLines == 3 && t.maxWidth == 250.0f && t.minFontScale == 0.75f &&
              t.paragraphAlign == UIText::Align::End && t.direction == UIText::Direction::RightToLeft);
    }
    for (auto [e, b] : back.view<UIButtonComponent>().each()) {
        ++buttons;
        CHECK(b.overflow == UIText::Overflow::Clip);
    }
    CHECK(labels == 1 && buttons == 1);
    CHECK_MSG(stable(back), scene);
    for (const UIText::Overflow overflow : {UIText::Overflow::Clip, UIText::Overflow::Ellipsis}) {
        text.overflow = overflow;
        text.paragraphAlign = overflow == UIText::Overflow::Clip ? UIText::Align::Left : UIText::Align::Center;
        text.direction = overflow == UIText::Overflow::Clip ? UIText::Direction::LeftToRight : UIText::Direction::AsIs;
        const std::string other = SceneSerializer::SerializeToString(authored);
        entt::registry again;
        EntityIds::Attach(again);
        CHECK(SceneSerializer::DeserializeFromString(again, other).ok);
        CHECK_MSG(stable(again), other);
    }
    text.paragraphAlign = UIText::Align::Right;
    entt::registry right;
    EntityIds::Attach(right);
    SceneSerializer::DeserializeFromString(right, SceneSerializer::SerializeToString(authored));
    for (auto [e, t] : right.view<UITextComponent>().each()) CHECK(t.paragraphAlign == UIText::Align::Right);
}

static void runTests() {
    testALabelThatNeedsNoneOfItDrawsWhatItAlwaysDrew();
    testLinesBreakAtBlanksAndHyphens();
    testJapaneseBreaksAndKinsoku();
    testTheLineLimitAndTheEllipsis();
    testShrinkToFit();
    testAlignmentAndDirection();
    testWhichLabelsNeedTheLayout();
    testAnArabicLabelIsJoinedAndReadFromTheRight();
    testAsIsTextIsDrawnAsStored();
    testJapaneseWrapsWithKinsoku();
    testLineLimitsAndCutsOnTheCanvas();
    testACaptionFittedIntoItsButton();
    testCaptionsAndPlaceholdersAreShapedButTypedTextIsNot();
    testTheNewKeysAreSavedOnlyWhenSet();
}

TEST_MAIN("test_textlayout", 10)
