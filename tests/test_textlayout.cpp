// Tests for what the UI does with a label's characters (HU5): the layout of core/UIText.hpp (wrap, kinsoku, line limit, ellipsis, shrink, alignment), and what the canvas
// draws, measures and hit tests with it, right to left included.
//
// No device and no window: an ImGui context with no backend that makes its own textures, as test_uitext's is. The fonts are the two fixture faces of
// tests/fixtures/ui/fonts. WORKING_DIRECTORY is the repository root (tests/CMakeLists.txt), where those files are.

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/Locale.hpp"
#include "core/Localisation.hpp"
#include "core/PlayMode.hpp"
#include "core/SceneSerializer.hpp"
#include "core/TextShaping.hpp"
#include "core/UIFieldText.hpp"
#include "core/UICanvas.hpp"
#include "core/UIFonts.hpp"
#include "core/UISystem.hpp"
#include "core/UIText.hpp"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <functional>
#include <random>
#include <set>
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

// The mark of the cut reads in the paragraph's direction, whatever was cut: it does not take the direction of the characters it replaces.
static void testTheMarkOfACutReadsWithTheParagraph() {
    const std::string dots = "\xE2\x80\xA6";
    const auto cut = [](const std::u32string& text, float width, char32_t without = 0) {
        return linesOf(UIText::Layout(utf8(text), style(0.0f, width, Overflow::Ellipsis), fixedMetrics(without)));
    };
    const auto is = [](const std::vector<std::string>& got, const std::string& want, const char* what) {
        CHECK_MSG((got == std::vector<std::string>{want}), std::string(what) + ": " + shown(got) + " and not [" + want + "]");
    };
    // A left-to-right paragraph: the three dots stay together at its end, whatever the letters they replaced.
    is(cut(U"ab \u05D0\u05D1\u05D2 cd ef", 70.0f, 0x2026), utf8(U"ab \u05D0..."), "cut inside Hebrew");
    is(cut(U"ab \u05D0\u05D1\u05D2 cd ef", 80.0f, 0x2026), utf8(U"ab \u05D1\u05D0..."), "one letter later");
    // A right-to-left paragraph whose cut tail is digits: the mark is at the left end, the end of the line.
    is(cut(U"\u05D0\u05D1\u05D2 123456789", 80.0f), dots + utf8(U"123 \u05D2\u05D1\u05D0"), "digits cut");
    is(cut(U"\u05D0\u05D1\u05D2 abcdefgh", 80.0f), dots + utf8(U"abc \u05D2\u05D1\u05D0"), "Latin cut");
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

// A font size from a bad scene must not hang the frame: the sizes tried are halved to, not stepped down one by one (above 2^24 a float cannot even step by one).
static void testShrinkToFitEndsForAnySize() {
    size_t asked = 0;
    UIText::Metrics metrics = fixedMetrics();
    const auto plain = metrics.advance;
    metrics.advance = [&](char32_t c, float size) {
        ++asked;
        return plain(c, size);
    };
    UIText::Style how = style(0.0f, 10.0f, Overflow::ShrinkToFit);
    how.size = 10000.0f;
    UIText::Result fit = UIText::Layout("abc", how, metrics);
    CHECK_MSG(fit.size == 5000.0f && fit.truncated && asked < 500, std::to_string(fit.size) + " after " + std::to_string(asked) + " widths");
    how.minScale = 0.0f;
    fit = UIText::Layout("abc", how, metrics);
    CHECK_MSG(fit.size == 6.0f && !fit.truncated, "the largest whole size that fits, from far above: " + std::to_string(fit.size));
    how.minScale = 0.5f;
    for (const float size : {1e8f, 3.0e38f}) {
        how.size = size;
        fit = UIText::Layout("abc", how, fixedMetrics());
        CHECK_MSG(fit.size >= size * 0.5f && fit.size <= size, std::to_string(fit.size));
    }
}

// Blanks at the end are not drawn, so a label whose visible text fits is neither marked, nor clipped, nor shrunk.
static void testBlanksAtTheEndDoNotOverflow() {
    for (const Overflow overflow : {Overflow::Ellipsis, Overflow::ShrinkToFit, Overflow::Clip}) {
        UIText::Result fit = UIText::Layout("Hello      ", style(0.0f, 60.0f, overflow), fixedMetrics());
        CHECK_MSG(fit.size == 20.0f && !fit.truncated && fit.width == 50.0f && fit.clipWidth == 0.0f && (linesOf(fit) == std::vector<std::string>{"Hello"}),
                  std::to_string(static_cast<int>(overflow)) + ": " + std::to_string(fit.size) + " " + std::to_string(fit.width) + " " + shown(linesOf(fit)));
        fit = UIText::Layout("Hello world      ", style(120.0f, 0.0f, overflow), fixedMetrics());
        CHECK_MSG(fit.size == 20.0f && !fit.truncated && (linesOf(fit) == std::vector<std::string>{"Hello world"}),
                  std::to_string(static_cast<int>(overflow)) + " wrapped: " + shown(linesOf(fit)));
    }
    // Control: blanks before the end are part of the text.
    CHECK(UIText::Layout("Hello     x", style(0.0f, 60.0f, Overflow::Ellipsis), fixedMetrics()).truncated);
    // Visible overflow leaves the text as it was written.
    checkLines("Hello      ", style(0.0f, 60.0f, Overflow::Visible, 2), {"Hello      "}, "visible keeps them");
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
    CHECK(needs(utf8(U"a \uFF01"), style(100.0f)));                                          // a full-width mark is CJK text's
    // A symbol East Asia counts as wide is not CJK text: a wrapped Latin label with one keeps the calls, and the line breaks, it always had.
    CHECK(!needs(utf8(U"Level complete,press any key \u2B50"), style(200.0f)) && !needs(utf8(U"Score:1234567.Best:7654321 \u26A1"), style(200.0f)) &&
          !needs(utf8(U"Done \u2705 \u231A"), style(200.0f)));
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
    // Nothing strong takes the canvas's direction on one line as on several: "-5" and "12 - 34" read as they would when wrapped.
    how = style();
    how.canvasRightToLeft = true;
    for (const char* text : {"12 - 34", "-5", "+1", "! 3"}) CHECK_MSG(needs(text, how), text);
    CHECK(!needs("abc 12!", how) && !needs("12345", how));
    how.direction = Direction::LeftToRight;
    CHECK(!needs("-5", how));
    how.direction = Direction::AsIs;
    CHECK(!needs("-5", how));
    CHECK(!needs("-5", style()));
    UIText::Style single = style();
    single.canvasRightToLeft = true;
    checkLines("12 - 34", single, {"34 - 12"}, "one line reads as a wrapped one does");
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

// A button, a toggle and a placeholder can ask to be drawn as stored too: a game that shaped or reversed its captions itself has them reordered a second time otherwise.
// Read from the scene's text, as a game writes it.
static void testACaptionAndAPlaceholderCanBeDrawnAsStored() {
    Fixture f;
    const std::string logical = utf8(U"\u0628\u0628");
    const auto scene = [&](const std::string& component, const std::string& keys) {
        return std::string(R"({"Version": 3, "Entities": [{")") + component + R"(": {)" + keys +
               R"(, "Anchor": 0, "Offset": [100, 100], "Size": [320, 64], "FontSize": 32, "Font": "arabic", "Direction": "AsIs"}}]})";
    };
    const auto load = [&](const std::string& component, const std::string& keys) {
        f.registry.clear();
        const auto report = SceneSerializer::DeserializeFromString(f.registry, scene(component, keys));
        CHECK_MSG(report.ok, scene(component, keys));
    };
    const std::string colour = [](int index) {
        const ImVec4 c = ImGui::ColorConvertU32ToFloat4(systemColour(index));
        return "[" + std::to_string(c.x) + ", " + std::to_string(c.y) + ", " + std::to_string(c.z) + ", " + std::to_string(c.w) + "]";
    }(0);

    load("UIButton", R"("Label": ")" + logical + R"(", "TextColor": )" + colour);
    const float wide = widthOf("arabic", logical);
    CHECK_MSG(drawsAs(f.registry, 0, "arabic", glm::vec2(260.0f - wide * 0.5f, 116.0f), {{logical, 0.0f}}), "a button's caption, centred, as stored");
    load("UIToggle", R"("Label": ")" + logical + R"(", "TextColor": )" + colour);
    CHECK_MSG(drawsAs(f.registry, 0, "arabic", glm::vec2(174.0f, 116.0f), {{logical, 0.0f}}), "a toggle's caption as stored");
    load("UITextField", R"("Placeholder": ")" + logical + R"(", "PlaceholderColor": )" + colour);
    CHECK_MSG(drawsAs(f.registry, 0, "arabic", glm::vec2(110.0f, 116.0f), {{logical, 0.0f}}), "a placeholder as stored");
}

static void testTheNewKeysAreSavedOnlyWhenSet() {
    entt::registry registry;
    EntityIds::Attach(registry);
    registry.emplace<UITextComponent>(registry.create());
    registry.emplace<UIButtonComponent>(registry.create());
    registry.emplace<UIToggleComponent>(registry.create());
    registry.emplace<UITextFieldComponent>(registry.create());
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
    button.direction = UIText::Direction::AsIs;
    authored.emplace<UIToggleComponent>(authored.create()).direction = UIText::Direction::RightToLeft;
    authored.emplace<UITextFieldComponent>(authored.create()).direction = UIText::Direction::LeftToRight;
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
        CHECK(b.overflow == UIText::Overflow::Clip && b.direction == UIText::Direction::AsIs);
    }
    for (auto [e, t] : back.view<UIToggleComponent>().each()) CHECK(t.direction == UIText::Direction::RightToLeft);
    for (auto [e, f] : back.view<UITextFieldComponent>().each()) CHECK(f.direction == UIText::Direction::LeftToRight);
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

// --- right to left: the settings and the mirrored canvas ---------------------------------------------------------------------------------------------------

static void testWhichWayTheHudReads() {
    using Way = UICanvas::UIDirectionSettings::Direction;
    for (const char* tag : {"ar", "ar-EG", "he", "he-IL", "fa", "fa-IR", "ur", "yi", "ps", "az-Arab", "pa-Arab-PK"}) CHECK_MSG(Locale::IsRightToLeft(tag), tag);
    for (const char* tag : {"en", "de", "ja", "ar-Latn", "az", "az-Latn", "", "-", "arn"}) CHECK_MSG(!Locale::IsRightToLeft(tag), tag);

    CHECK(UICanvas::DirectionNamed("ltr") == Way::LeftToRight && UICanvas::DirectionNamed("rtl") == Way::RightToLeft &&
          UICanvas::DirectionNamed("language") == Way::FollowLanguage);
    CHECK(!UICanvas::DirectionNamed("") && !UICanvas::DirectionNamed("RTL") && !UICanvas::DirectionNamed("auto"));

    entt::registry registry;
    CHECK(!UICanvas::FlowOf(registry).rightToLeft && !UICanvas::FlowOf(registry).hyphenJoinsNumbers);
    registry.ctx().emplace<UICanvas::UIDirectionSettings>(UICanvas::UIDirectionSettings{Way::RightToLeft, true});
    CHECK(UICanvas::FlowOf(registry).rightToLeft && UICanvas::FlowOf(registry).hyphenJoinsNumbers);

    registry.ctx().insert_or_assign(UICanvas::UIDirectionSettings{Way::FollowLanguage, false});
    CHECK_MSG(!UICanvas::FlowOf(registry).rightToLeft, "following a language with no tables is left to right");
    Localisation strings;
    std::string problem;
    CHECK(strings.Table().Add(R"({"language":"en","strings":{}})", problem) && strings.Table().Add(R"({"language":"ar","strings":{}})", problem));
    registry.ctx().emplace<Localisation>(std::move(strings));
    CHECK(!UICanvas::FlowOf(registry).rightToLeft);
    CHECK(registry.ctx().get<Localisation>().SetLanguage("ar"));
    CHECK_MSG(UICanvas::FlowOf(registry).rightToLeft, "an Arabic language mirrors");
    registry.ctx().insert_or_assign(UICanvas::UIDirectionSettings{Way::LeftToRight, false});
    CHECK_MSG(!UICanvas::FlowOf(registry).rightToLeft, "the setting, not the language, decides unless it follows it");

    const UIRect mirrored = UICanvas::Mirrored(UIRect{glm::vec2(110.0f, 20.0f), glm::vec2(130.0f, 40.0f)}, UIRect{glm::vec2(100.0f, 0.0f), glm::vec2(300.0f, 100.0f)});
    CHECK(mirrored.min == glm::vec2(270.0f, 20.0f) && mirrored.max == glm::vec2(290.0f, 40.0f));
}

namespace {

void rightToLeft(entt::registry& registry, bool on) {
    registry.ctx().insert_or_assign(UICanvas::UIDirectionSettings{on ? UICanvas::UIDirectionSettings::Direction::RightToLeft
                                                                     : UICanvas::UIDirectionSettings::Direction::LeftToRight, false});
}

// A press and a release at one point; whether `button` took it as a click.
bool clicks(entt::registry& registry, entt::entity button, const glm::vec2& at) {
    UICanvas::UIPointer pointer;
    pointer.position = at;
    pointer.active = true;
    frame(registry, {}, &pointer);
    pointer.down = true;
    frame(registry, {}, &pointer);
    pointer.down = false;
    frame(registry, {}, &pointer);
    return registry.get<UIButtonComponent>(button).clicked;
}

Bounds drawnBounds(entt::registry& registry, ImU32 colour) {
    frame(registry);
    frame(registry);
    return boundsOf(colour);
}

std::string shownBounds(const Bounds& b) { return std::to_string(b.minX) + " .. " + std::to_string(b.maxX); }

bool across(const Bounds& b, float from, float to) { return !b.empty && ::test::nearly(b.minX, from, 2.0f) && ::test::nearly(b.maxX, to, 2.0f); }

entt::entity addButton(entt::registry& registry, int colour, const glm::vec2& offset, const glm::vec2& size) {
    const entt::entity entity = registry.create();
    auto& button = registry.emplace<UIButtonComponent>(entity);
    button.anchor = UIAnchor::TopLeft;
    button.offset = offset;
    button.size = size;
    button.label.clear();
    button.cornerRadius = 0.0f;
    button.color = button.hoverColor = button.pressColor = toVec4(systemColour(colour));
    return entity;
}

} // namespace

static void testAMirroredCanvas() {
    Fixture f;
    addLabel(f.registry, 0, "Name", glm::vec2(100.0f, 100.0f));
    const entt::entity button = addButton(f.registry, 1, glm::vec2(100.0f, 200.0f), glm::vec2(200.0f, 80.0f));

    const entt::entity panelEntity = f.registry.create();
    auto& panel = f.registry.emplace<UIPanelComponent>(panelEntity);
    panel.anchor = UIAnchor::TopLeft;
    panel.offset = glm::vec2(100.0f, 600.0f);
    panel.size = glm::vec2(400.0f, 40.0f);
    panel.cornerRadius = 0.0f;
    panel.drawTrack = false;
    panel.fill = 0.25f;
    panel.color = toVec4(systemColour(2));

    const entt::entity stack = f.registry.create();
    auto& row = f.registry.emplace<UIStackComponent>(stack);
    row.anchor = UIAnchor::TopLeft;
    row.offset = glm::vec2(100.0f, 400.0f);
    row.horizontal = true;
    row.spacing = 10.0f;
    entt::entity inRow[2];
    for (int i = 0; i < 2; ++i) {
        inRow[i] = addButton(f.registry, 3 + i, glm::vec2(0.0f), glm::vec2(100.0f, 50.0f));
        f.registry.emplace<HierarchyComponent>(inRow[i]).parent = stack;
        f.registry.emplace<UIOrderComponent>(inRow[i]).order = i;
    }

    const entt::entity toggleEntity = f.registry.create();
    auto& toggle = f.registry.emplace<UIToggleComponent>(toggleEntity);
    toggle.anchor = UIAnchor::TopLeft;
    toggle.offset = glm::vec2(100.0f, 700.0f);
    toggle.size = glm::vec2(300.0f, 48.0f);
    toggle.label = "Sound";
    toggle.fontSize = 28.0f;
    toggle.boxColor = toVec4(systemColour(5));
    toggle.textColor = toVec4(systemColour(6));

    const entt::entity sliderEntity = f.registry.create();
    auto& slider = f.registry.emplace<UISliderComponent>(sliderEntity);
    slider.anchor = UIAnchor::TopLeft;
    slider.offset = glm::vec2(100.0f, 800.0f);
    slider.size = glm::vec2(300.0f, 40.0f);
    slider.minValue = 0.0f;
    slider.maxValue = 1.0f;
    slider.step = 0.25f;
    slider.value = 0.0f;
    slider.handleColor = slider.handleHoverColor = toVec4(systemColour(7));

    const entt::entity lineEntity = f.registry.create();
    auto& line = f.registry.emplace<UIShapeComponent>(lineEntity);
    line.kind = UIShapeComponent::Kind::Line;
    line.worldSpace = false;
    line.anchor = UIAnchor::TopLeft;
    line.offset = glm::vec2(300.0f, 50.0f);
    line.endpoint = glm::vec3(100.0f, 0.0f, 0.0f);
    line.thickness = 4.0f;
    line.color = toVec4(systemColour(8));

    const entt::entity world = addLabel(f.registry, 9, "world", glm::vec2(100.0f, 0.0f));
    f.registry.get<UITextComponent>(world).worldSpace = true;
    f.registry.emplace<TransformComponent>(world);

    // CONTROL first: left to right, everything where it was authored.
    rightToLeft(f.registry, false);
    CHECK_MSG(across(drawnBounds(f.registry, systemColour(1)), 100.0f, 300.0f), "left to right: the button: " + shownBounds(boundsOf(systemColour(1))));
    CHECK(across(boundsOf(systemColour(2)), 100.0f, 200.0f) && across(boundsOf(systemColour(3)), 100.0f, 200.0f) && across(boundsOf(systemColour(4)), 210.0f, 310.0f));
    CHECK(boundsOf(systemColour(6)).minX > boundsOf(systemColour(5)).maxX);
    CHECK(across(boundsOf(systemColour(7)), 100.0f, 140.0f));
    CHECK_MSG(across(boundsOf(systemColour(8)), 300.0f, 400.0f), "the line: " + shownBounds(boundsOf(systemColour(8))));
    const Bounds worldBefore = boundsOf(systemColour(9));
    CHECK(clicks(f.registry, button, glm::vec2(200.0f, 240.0f)) && !clicks(f.registry, button, glm::vec2(1720.0f, 240.0f)));

    rightToLeft(f.registry, true);
    const Bounds name = drawnBounds(f.registry, systemColour(0));
    CHECK_MSG(::test::nearly(name.maxX, 1820.0f, 3.0f), "a top-left label at the top right: " + shownBounds(name));
    CHECK_MSG(across(boundsOf(systemColour(1)), 1620.0f, 1820.0f), "the button: " + shownBounds(boundsOf(systemColour(1))));
    CHECK_MSG(across(boundsOf(systemColour(2)), 1720.0f, 1820.0f), "a panel fills from its right: " + shownBounds(boundsOf(systemColour(2))));
    CHECK_MSG(across(boundsOf(systemColour(3)), 1720.0f, 1820.0f) && across(boundsOf(systemColour(4)), 1610.0f, 1710.0f), "a row reads from the right");
    CHECK_MSG(across(boundsOf(systemColour(5)), 1772.0f, 1820.0f), "a toggle's box is on the right: " + shownBounds(boundsOf(systemColour(5))));
    CHECK_MSG(boundsOf(systemColour(6)).maxX < boundsOf(systemColour(5)).minX && boundsOf(systemColour(6)).maxX > 1750.0f,
              "its caption to the left of the box: " + shownBounds(boundsOf(systemColour(6))));
    CHECK_MSG(across(boundsOf(systemColour(7)), 1780.0f, 1820.0f), "a slider's minimum is on the right: " + shownBounds(boundsOf(systemColour(7))));
    CHECK_MSG(across(boundsOf(systemColour(8)), 1520.0f, 1620.0f), "a screen line runs the other way: " + shownBounds(boundsOf(systemColour(8))));
    const Bounds worldAfter = boundsOf(systemColour(9));
    CHECK_MSG(!worldAfter.empty && worldAfter.minX == worldBefore.minX, "a world label stays on its point");

    CHECK_MSG(clicks(f.registry, button, glm::vec2(1720.0f, 240.0f)), "a click where the picture is");
    CHECK_MSG(!clicks(f.registry, button, glm::vec2(200.0f, 240.0f)), "and not where it was authored");
    CHECK(clicks(f.registry, inRow[0], glm::vec2(1770.0f, 425.0f)) && clicks(f.registry, inRow[1], glm::vec2(1660.0f, 425.0f)));

    // A drag: pressed on the track at its left end the value goes to the maximum, at its right end to the minimum.
    const auto pressAt = [&](float x) {
        UICanvas::UIPointer pointer;
        pointer.position = glm::vec2(x, 820.0f);
        pointer.active = true;
        frame(f.registry, {}, &pointer);
        pointer.down = true;
        frame(f.registry, {}, &pointer);
        pointer.down = false;
        frame(f.registry, {}, &pointer);
        return f.registry.get<UISliderComponent>(sliderEntity).value;
    };
    CHECK_MSG(pressAt(1522.0f) == 1.0f, "left end is the maximum");
    CHECK_MSG(pressAt(1818.0f) == 0.0f, "right end the minimum");
}

static void testNavigationReadsFromTheRight() {
    Fixture f;
    const entt::entity first = addButton(f.registry, 1, glm::vec2(100.0f, 100.0f), glm::vec2(200.0f, 80.0f));
    const entt::entity second = addButton(f.registry, 2, glm::vec2(400.0f, 100.0f), glm::vec2(200.0f, 80.0f));
    const entt::entity sliderEntity = f.registry.create();
    auto& slider = f.registry.emplace<UISliderComponent>(sliderEntity);
    slider.anchor = UIAnchor::TopLeft;
    slider.offset = glm::vec2(100.0f, 300.0f);
    slider.size = glm::vec2(500.0f, 40.0f);
    slider.maxValue = 1.0f;
    slider.step = 0.25f;
    slider.value = 0.5f;
    UICanvas::UINavigationSettings settings;
    settings.enabled = true;
    f.registry.ctx().emplace<UICanvas::UINavigationSettings>(settings);
    rightToLeft(f.registry, true);

    const auto press = [&](bool UICanvas::UINavInput::*key) {
        UICanvas::UINavInput input;
        input.*key = true;
        f.registry.ctx().insert_or_assign(input);
        frame(f.registry);
        const auto* state = f.registry.ctx().find<UICanvas::UINavigationState>();
        return state != nullptr ? state->focused : entt::entity{entt::null};
    };
    CHECK_MSG(press(&UICanvas::UINavInput::down) == first, "the first in reading order, which is the rightmost on screen");
    CHECK_MSG(press(&UICanvas::UINavInput::left) == second, "left goes to the one on the left");
    CHECK_MSG(press(&UICanvas::UINavInput::right) == first, "and right back");
    CHECK(press(&UICanvas::UINavInput::down) == sliderEntity);
    press(&UICanvas::UINavInput::right);
    CHECK_MSG(f.registry.get<UISliderComponent>(sliderEntity).value == 0.25f, "right steps down on a mirrored slider");
    press(&UICanvas::UINavInput::left);
    press(&UICanvas::UINavInput::left);
    CHECK_MSG(f.registry.get<UISliderComponent>(sliderEntity).value == 0.75f, "and left up");
}

static void testStopPutsTheDirectionBack() {
    entt::registry registry;
    EntityIds::Attach(registry);
    PlayMode play;
    CHECK(play.Play(registry).ok);
    rightToLeft(registry, true);
    CHECK(play.Stop(registry).ok);
    CHECK_MSG(registry.ctx().find<UICanvas::UIDirectionSettings>() == nullptr, "absent stays absent");
    rightToLeft(registry, true);
    CHECK(play.Play(registry).ok);
    rightToLeft(registry, false);
    CHECK(play.Stop(registry).ok);
    const auto* kept = registry.ctx().find<UICanvas::UIDirectionSettings>();
    CHECK_MSG(kept != nullptr && kept->direction == UICanvas::UIDirectionSettings::Direction::RightToLeft, "what Play found comes back");
}

// --- a field that is edited on the screen (UITextFieldComponent::bidiEditing) -------------------------------------------------------------------------------

#define EXPECT_TEXT(a, b) \
    do { \
        const std::string _got = (a), _want = (b); \
        CHECK_MSG(_got == _want, "got " + _got + ", want " + _want); \
    } while (false)

namespace {

UIFieldText::Line fieldLine(std::u32string_view text, Direction direction = Direction::Auto, bool canvas = false) {
    UIText::Style s = style();
    s.direction = direction;
    s.canvasRightToLeft = canvas;
    return UIFieldText::Layout(utf8(std::u32string(text)), s, fixedMetrics());
}

std::string cellsOf(const UIFieldText::Line& line) {
    std::string out;
    for (const UIFieldText::Cell& cell : line.cells) {
        out += "[" + std::to_string(cell.begin) + "," + std::to_string(cell.end) + " " + std::to_string(static_cast<int>(cell.x)) + "+" + std::to_string(static_cast<int>(cell.width)) +
               (cell.rightToLeft ? " r]" : "]");
    }
    return out;
}

std::string at(const UIFieldText::Caret& caret) { return std::to_string(caret.byte) + (caret.after ? "a" : "b"); }

// Every place the caret stops, going from one end to the other with the arrow.
std::vector<int> walk(const UIFieldText::Line& line, UIFieldText::Caret from, int step) {
    std::vector<int> stops{static_cast<int>(UIFieldText::CaretX(line, from))};
    for (int guard = 0; guard < 100; ++guard) {
        const UIFieldText::Caret next = UIFieldText::Move(line, from, step);
        if (next.byte == from.byte && next.after == from.after) return stops;
        from = next;
        stops.push_back(static_cast<int>(UIFieldText::CaretX(line, from)));
    }
    return {};
}

std::string numbers(const std::vector<int>& list) {
    std::string out;
    for (const int n : list) out += std::to_string(n) + " ";
    return out;
}

} // namespace

static void testAFieldsLineIsLaidOutByTheLetter() {
    EXPECT_TEXT(cellsOf(fieldLine(U"abc")), "[0,1 0+10][1,2 10+10][2,3 20+10]");
    CHECK(fieldLine(U"abc").width == 30.0f && !fieldLine(U"abc").rightToLeft && fieldLine(U"abc").visual == "abc");

    // Hebrew: the letter typed first is drawn last, and the paragraph reads from the right.
    const UIFieldText::Line hebrew = fieldLine(U"\u05D0\u05D1\u05D2");
    EXPECT_TEXT(cellsOf(hebrew), "[4,6 0+10 r][2,4 10+10 r][0,2 20+10 r]");
    CHECK(hebrew.rightToLeft && hebrew.visual == utf8(U"\u05D2\u05D1\u05D0"));

    // A right-to-left word inside a left-to-right line, and lam with alef: one glyph, two halves (the alef on the left).
    EXPECT_TEXT(cellsOf(fieldLine(U"ab \u05D0\u05D1 cd")),
             "[0,1 0+10][1,2 10+10][2,3 20+10][5,7 30+10 r][3,5 40+10 r][7,8 50+10][8,9 60+10][9,10 70+10]");
    const UIFieldText::Line ligature = fieldLine(U"\u0644\u0627");
    EXPECT_TEXT(cellsOf(ligature), "[2,4 0+5 r][0,2 5+5 r]");
    CHECK(ligature.visual == utf8(U"\uFEFB"));

    // A mark goes with its letter, after it in the line; a line break is a space; AsIs keeps the order typed.
    EXPECT_TEXT(cellsOf(fieldLine(U"\u05D0\u05B7\u05D1")), "[4,6 0+10 r][0,4 10+15 r]");
    CHECK(fieldLine(U"a\nb").visual == "a b");
    EXPECT_TEXT(cellsOf(fieldLine(U"\u05D0\u05D1", Direction::AsIs)), "[0,2 0+10][2,4 10+10]");

    // No strong letter: the canvas decides.
    CHECK(fieldLine(U"12").rightToLeft == false && fieldLine(U"12", Direction::Auto, true).rightToLeft == true);
}

static void testTheArrowsMoveOnTheScreen() {
    const UIFieldText::Line latin = fieldLine(U"abc");
    CHECK(UIFieldText::CaretX(latin, {0, false}) == 0.0f && UIFieldText::CaretX(latin, {3, true}) == 30.0f && UIFieldText::CaretX(latin, {1, true}) == 10.0f &&
          UIFieldText::CaretX(latin, {1, false}) == 10.0f);
    EXPECT_TEXT(at(UIFieldText::Move(latin, {0, false}, 1)), "1a");
    EXPECT_TEXT(at(UIFieldText::Move(latin, {3, true}, -1)), "2b");
    EXPECT_TEXT(at(UIFieldText::Move(latin, {0, false}, -1)), "0b");

    // In Hebrew the start is at the right, and the left arrow goes on to the letters typed later.
    const UIFieldText::Line hebrew = fieldLine(U"\u05D0\u05D1\u05D2");
    CHECK(UIFieldText::CaretX(hebrew, {0, false}) == 30.0f && UIFieldText::CaretX(hebrew, {6, true}) == 0.0f);
    EXPECT_TEXT(at(UIFieldText::Move(hebrew, {0, false}, -1)), "2a");
    EXPECT_TEXT(at(UIFieldText::Move(hebrew, {6, true}, 1)), "4b");

    // Where the runs meet, one boundary has two places, and every gap on the screen is visited once in each direction.
    const UIFieldText::Line mixed = fieldLine(U"ab \u05D0\u05D1 cd");
    CHECK(UIFieldText::CaretX(mixed, {3, true}) == 30.0f && UIFieldText::CaretX(mixed, {3, false}) == 50.0f);
    EXPECT_TEXT(numbers(walk(mixed, {0, false}, 1)), "0 10 20 30 40 50 60 70 80 ");
    EXPECT_TEXT(numbers(walk(mixed, {10, true}, -1)), "80 70 60 50 40 30 20 10 0 ");
    const UIFieldText::Line rtlLine = fieldLine(U"\u05D0 ab \u05D1");
    EXPECT_TEXT(numbers(walk(rtlLine, {0, false}, -1)).substr(0, 3), "60 ");
    CHECK_EQ(walk(rtlLine, {0, false}, -1).size(), static_cast<size_t>(7));

    // A click lands on the nearest gap, attached to the letter it is over.
    EXPECT_TEXT(at(UIFieldText::At(latin, 14.0f)), "1b");
    EXPECT_TEXT(at(UIFieldText::At(latin, 16.0f)), "2a");
    EXPECT_TEXT(at(UIFieldText::At(latin, -100.0f)), "0b");
    EXPECT_TEXT(at(UIFieldText::At(latin, 100.0f)), "3a");
    EXPECT_TEXT(at(UIFieldText::At(hebrew, 0.0f)), "6a");
    EXPECT_TEXT(at(UIFieldText::At(hebrew, 29.0f)), "0b");
    EXPECT_TEXT(at(UIFieldText::At(fieldLine(U""), 5.0f)), "0b");

    // A selection across two runs is two stretches.
    const auto spans = UIFieldText::Spans(mixed, 1, 5);
    CHECK(spans.size() == 2 && spans[0].first == 10.0f && spans[0].second == 30.0f && spans[1].first == 40.0f && spans[1].second == 50.0f);
    CHECK(UIFieldText::Spans(mixed, 4, 4).empty());

    // A line that fits stands at its side; a longer one moves only as far as the caret needs, and never past an end.
    CHECK(UIFieldText::Scroll(0.0f, 50.0f, 40.0f, 100.0f) == 0.0f && UIFieldText::Scroll(0.0f, 150.0f, 200.0f, 100.0f) == 50.0f);
    CHECK(UIFieldText::Scroll(50.0f, 30.0f, 200.0f, 100.0f) == 30.0f && UIFieldText::Scroll(50.0f, 100.0f, 200.0f, 100.0f) == 50.0f &&
          UIFieldText::Scroll(150.0f, 100.0f, 200.0f, 100.0f) == 100.0f);
    UIFieldText::Line wide;
    wide.width = 40.0f;
    CHECK(UIFieldText::Origin(wide, true, 100.0f, 0.0f) == 60.0f && UIFieldText::Origin(wide, false, 100.0f, 0.0f) == 0.0f);
    wide.width = 200.0f;
    CHECK(UIFieldText::Origin(wide, true, 100.0f, 50.0f) == -50.0f);
}

// A lam and an alef are one ligature drawn as two halves, and a mark on the alef is drawn after the ligature, past the lam's half. The alef is still ONE letter in ONE cell:
// a letter in two places that are not side by side had the arrows go back and forth between them and never pass the word.
static void testAMarkOnTheAlefOfALamAlefLeavesTheLetterInOnePlace() {
    const UIFieldText::Line word = fieldLine(U"\u0623\u0647\u0644\u0627\u064B");   // hamza-alef, heh, lam, alef, fathatan
    EXPECT_TEXT(cellsOf(word), "[6,10 0+5 r][4,6 5+10 r][2,4 15+10 r][0,2 25+10 r]");
    EXPECT_TEXT(numbers(walk(word, UIFieldText::At(word, -100.0f), 1)), "0 5 15 25 35 ");
    EXPECT_TEXT(numbers(walk(word, UIFieldText::At(word, 100.0f), -1)), "35 25 15 5 0 ");
    for (const float gap : {0.0f, 5.0f, 15.0f, 25.0f, 35.0f}) {
        CHECK_MSG(UIFieldText::CaretX(word, UIFieldText::At(word, gap)) == gap, "a click at " + std::to_string(gap) + " puts the caret there");
    }
    // In a left-to-right line the arrow goes into the word and out the other side.
    const UIFieldText::Line line = fieldLine(U"ab \u0623\u0647\u0644\u0627\u064B cd");
    EXPECT_TEXT(numbers(walk(line, {0, false}, 1)), "0 10 20 30 35 45 55 65 75 85 95 ");
    EXPECT_TEXT(numbers(walk(line, {static_cast<int>(line.cells.back().end), true}, -1)), "95 85 75 65 55 45 35 30 20 10 0 ");
    // A mark with no letter before it is a letter of its own, with a cell of its own.
    EXPECT_TEXT(cellsOf(fieldLine(U"\u064E\u05D0")), "[2,4 0+10 r][0,2 10+5 r]");
}

// Any mix of the letters that ligate, their marks and other characters: each letter has one cell, and the arrows go from one end to the other through every gap.
static void testTheArrowsPassAnyMixOfLamAlefAndMarks() {
    const std::u32string alphabet = U"\u0644\u0627\u0623\u0647\u064B\u064E\u200Da 1";
    std::mt19937 random(20261227u);
    int split = 0, stuck = 0, misplaced = 0;
    std::string first;
    for (int trial = 0; trial < 2000; ++trial) {
        const uint32_t length = random();
        std::u32string text;
        for (uint32_t i = 0; i < 1u + length % 8u; ++i) {
            const uint32_t pick = random();
            text += alphabet[pick % alphabet.size()];
        }
        for (const Direction direction : {Direction::Auto, Direction::LeftToRight, Direction::RightToLeft}) {
            const UIFieldText::Line line = fieldLine(text, direction);
            std::set<int> begins;
            for (const UIFieldText::Cell& cell : line.cells) begins.insert(cell.begin);
            const bool whole = begins.size() == line.cells.size();
            const std::vector<int> right = walk(line, UIFieldText::At(line, -1000.0f), 1);
            const std::vector<int> left = walk(line, UIFieldText::At(line, 1000.0f), -1);
            const bool passes = right.size() == line.cells.size() + 1 && left.size() == line.cells.size() + 1 && std::is_sorted(right.begin(), right.end()) &&
                                std::is_sorted(left.rbegin(), left.rend()) && right.back() == static_cast<int>(line.width) && left.back() == 0;
            bool clicks = true;
            for (const UIFieldText::Cell& cell : line.cells) clicks = clicks && UIFieldText::CaretX(line, UIFieldText::At(line, cell.x)) == cell.x;
            split += whole ? 0 : 1;
            stuck += passes || line.cells.empty() ? 0 : 1;
            misplaced += clicks ? 0 : 1;
            if (first.empty() && !(whole && (passes || line.cells.empty()) && clicks)) first = utf8(text) + " " + cellsOf(line);
        }
    }
    CHECK_MSG(split == 0 && stuck == 0 && misplaced == 0,
              std::to_string(split) + " split, " + std::to_string(stuck) + " stuck, " + std::to_string(misplaced) + " misplaced; the first: " + first);
}

namespace {

// Every boundary a caret may stand at, on either side of it.
std::vector<UIFieldText::Caret> everyCaret(const std::string& value) {
    std::vector<uint32_t> offsets;
    TextShaping::DecodeUtf8(value, &offsets);
    offsets.push_back(static_cast<uint32_t>(value.size()));
    std::vector<UIFieldText::Caret> out;
    for (const uint32_t byte : offsets) {
        out.push_back({static_cast<int>(byte), false});
        out.push_back({static_cast<int>(byte), true});
    }
    return out;
}

// What the arrows do, from every place the caret can stand: at most one move for each cell, never back, and they end at that end of the line.
bool arrowsPass(const UIFieldText::Line& line, const std::string& value) {
    for (const UIFieldText::Caret& start : everyCaret(value)) {
        for (const int step : {-1, 1}) {
            const std::vector<int> stops = walk(line, start, step);
            if (stops.empty() || stops.size() > line.cells.size() + 1) return false;   // empty: it cycled
            if (line.cells.empty()) continue;
            if (step > 0 && !(std::is_sorted(stops.begin(), stops.end()) && stops.back() == static_cast<int>(line.width))) return false;
            if (step < 0 && !(std::is_sorted(stops.rbegin(), stops.rend()) && stops.back() == 0)) return false;
        }
    }
    return true;
}

// The arrow KEYS, as a field is given them: one press at a time, from either end of the text.
bool keysPass(const std::string& value, const UIText::Style& s) {
    const auto layout = [&s](const std::string& text) { return UIFieldText::Layout(text, s, fixedMetrics()); };
    const UIFieldText::Line line = layout(value);
    for (const int step : {-1, 1}) {
        std::string held = value;
        UIFieldText::Edit state;
        UICanvas::UIKeyboard home;
        home.active = true;
        home.caretHome = step > 0 ? true : false;
        home.caretEnd = step < 0 ? true : false;
        state = UIFieldText::Apply(state, held, 0, home, layout);
        std::set<std::pair<int, bool>> seen{{state.caret, state.after}};
        UICanvas::UIKeyboard arrow;
        arrow.active = true;
        (step < 0 ? arrow.caretLeft : arrow.caretRight) = true;
        bool stopped = false;
        for (size_t press = 0; press < line.cells.size() + 2 && !stopped; ++press) {
            const UIFieldText::Edit next = UIFieldText::Apply(state, held, 0, arrow, layout);
            stopped = next.caret == state.caret && next.after == state.after;
            if (!stopped && !seen.insert({next.caret, next.after}).second) return false;   // it has been here: a cycle
            state = next;
        }
        if (!stopped) return false;
    }
    return true;
}

// Each letter of the value in one cell: the cells part the value's bytes between them.
bool oneCellEach(const UIFieldText::Line& line, const std::string& value) {
    std::vector<std::pair<int, int>> ranges;
    for (const UIFieldText::Cell& cell : line.cells) ranges.emplace_back(cell.begin, cell.end);
    std::sort(ranges.begin(), ranges.end());
    int at = 0;
    for (const auto& [begin, end] : ranges) {
        if (begin != at || end <= begin) return false;
        at = end;
    }
    return line.cells.empty() || at == static_cast<int>(value.size());
}

// Each cell as wide as its own letter: nothing of a letter is drawn somewhere else and its room given to another. (Not for a lam-alef, whose halves are one glyph.)
bool cellsAsWideAsTheirLetters(const UIFieldText::Line& line, const std::string& value) {
    const UIText::Metrics metrics = fixedMetrics();
    for (const UIFieldText::Cell& cell : line.cells) {
        float room = 0.0f;
        for (const char32_t c : TextShaping::DecodeUtf8(value.substr(static_cast<size_t>(cell.begin), static_cast<size_t>(cell.end - cell.begin)))) {
            if (!TextShaping::DirectsOthers(c)) room += metrics.advance(c, 20.0f);
        }
        if (cell.width != room) return false;
    }
    return true;
}

} // namespace

// A mark typed after a mark of direction (LRM, RLM) takes that one's direction in the algorithm, and the reorder could then draw it on another letter, or put its
// letter in two cells that are not side by side: the arrows went back and forth between them and never passed. It stays on its letter.
static void testAMarkTypedAfterAMarkOfDirectionStaysOnItsLetter() {
    // 'a', RLM, fatha, alef (Hebrew): the fatha belongs to the 'a' and was drawn on the alef.
    const UIFieldText::Line latin = fieldLine(U"a\u200F\u064E\u05D0", Direction::LeftToRight);
    EXPECT_TEXT(cellsOf(latin), "[0,6 0+15][6,8 15+10 r]");
    CHECK(latin.visual == utf8(U"a\u064E\u05D0"));

    // The same after an LRM in a right-to-left line: the patah stays on its alef and does not go to the bet.
    const UIFieldText::Line hebrew = fieldLine(U"\u05D0\u200E\u05B7\u05D1", Direction::RightToLeft);
    CHECK(hebrew.visual == utf8(U"\u05D1\u05D0\u05B7"));
    EXPECT_TEXT(cellsOf(hebrew), "[7,9 0+10 r][0,7 10+15 r]");

    // The mark of direction still does its own work between two letters: the alef and the bet are two runs, left to right.
    CHECK(fieldLine(U"\u05D0\u05B7\u200E\u05D1", Direction::LeftToRight).visual == utf8(U"\u05D0\u05B7\u05D1"));

    // b, a, RLM, fatha in a right-to-left line: the 'a' was in two cells with the 'b' between them.
    const UIFieldText::Line split = fieldLine(U"ba\u200F\u064E", Direction::RightToLeft);
    EXPECT_TEXT(cellsOf(split), "[0,1 0+10][1,7 10+15]");

    // The string that was found: RLM, '1', an Arabic digit, RLM, ZWJ, LRM, fathatan.
    const std::u32string found = U"\u200F1\u0661\u200F\u200D\u200E\u064B";
    for (const Direction direction : {Direction::Auto, Direction::LeftToRight, Direction::RightToLeft}) {
        for (const bool canvas : {false, true}) {
            const std::string value = utf8(found);
            const UIFieldText::Line line = fieldLine(found, direction, canvas);
            UIText::Style s = style();
            s.direction = direction;
            s.canvasRightToLeft = canvas;
            CHECK_MSG(line.cells.size() == 2 && oneCellEach(line, value) && cellsAsWideAsTheirLetters(line, value) && arrowsPass(line, value) && keysPass(value, s),
                      cellsOf(line));
        }
    }
}

// Seeded random strings of the characters that direct and are directed: every letter in one cell, and neither arrow can go round, from anywhere.
static void testNeitherArrowGoesRoundInAnyString() {
    // Without the lam-alef ligature, each cell is also exactly as wide as its own letter; with it, the ligature's two halves are one glyph.
    const std::u32string plain = U"\u200E\u200F\u200D\u200C\u061C\u064B\u064E\u05B7\u05D0\u0628\u06441 a\u0661(),\u001F\u00AD";
    const std::u32string ligating = U"\u200E\u200F\u200D\u064B\u064E\u0644\u0627\u0623\u05D0" U"1 a\u0661";
    std::mt19937 random(20261228u);
    int strings = 0, split = 0, wide = 0, round = 0;
    std::string first;
    for (int trial = 0; trial < 6000; ++trial) {
        const bool ligatures = trial % 2 == 1;
        const std::u32string& alphabet = ligatures ? ligating : plain;
        const uint32_t length = random();
        std::u32string text;
        for (uint32_t i = 0; i < 1u + length % 9u; ++i) {
            const uint32_t pick = random();
            text += alphabet[pick % alphabet.size()];
        }
        const std::string value = utf8(text);
        ++strings;
        for (const Direction direction : {Direction::Auto, Direction::LeftToRight, Direction::RightToLeft}) {
            const bool canvas = trial % 4 >= 2;
            const UIFieldText::Line line = fieldLine(text, direction, canvas);
            UIText::Style s = style();
            s.direction = direction;
            s.canvasRightToLeft = canvas;
            const bool whole = oneCellEach(line, value);
            const bool fits = ligatures || cellsAsWideAsTheirLetters(line, value);
            const bool passes = arrowsPass(line, value) && keysPass(value, s);
            split += whole ? 0 : 1;
            wide += fits ? 0 : 1;
            round += passes ? 0 : 1;
            if (first.empty() && !(whole && fits && passes)) {
                for (const char32_t c : text) {
                    char code[10];
                    std::snprintf(code, sizeof(code), "%04X ", static_cast<unsigned>(c));
                    first += code;
                }
                first += cellsOf(line);
            }
        }
    }
    CHECK_EQ(strings, 6000);
    CHECK_MSG(split == 0 && wide == 0 && round == 0,
              std::to_string(split) + " split, " + std::to_string(wide) + " not their letter's width, " + std::to_string(round) + " the arrows go round; the first: " + first);
}

// Even over a line that could not be (one letter in two places), a move only ever goes the way of its arrow, so no presses can go round.
static void testAMoveNeverGoesBack() {
    UIFieldText::Line line;
    line.cells = {{0, 2, 0.0f, 10.0f, false}, {2, 4, 10.0f, 10.0f, false}, {0, 2, 20.0f, 10.0f, false}};
    line.width = 30.0f;
    for (const int step : {-1, 1}) {
        for (const int byte : {0, 1, 2, 3, 4}) {
            for (const bool after : {false, true}) {
                const std::vector<int> stops = walk(line, {byte, after}, step);
                CHECK_MSG(!stops.empty() && stops.size() <= line.cells.size() + 1 &&
                              (step > 0 ? std::is_sorted(stops.begin(), stops.end()) : std::is_sorted(stops.rbegin(), stops.rend())),
                          "from " + std::to_string(byte) + (after ? "a" : "b") + " by " + std::to_string(step) + ": " + numbers(stops));
            }
        }
    }
}

static void testEditingAFieldOnTheScreen() {
    const auto layout = [](const std::string& value) { return UIFieldText::Layout(value, style(), fixedMetrics()); };
    std::string value;
    UIFieldText::Edit state;
    const auto press = [&](const std::function<void(UICanvas::UIKeyboard&)>& set, int maxLength = 0) {
        UICanvas::UIKeyboard keyboard;
        set(keyboard);
        state = UIFieldText::Apply(state, value, maxLength, keyboard, layout);
    };
    const auto type = [&](std::u32string_view text, int maxLength = 0) {
        std::vector<unsigned int> codes(text.begin(), text.end());
        press([&](UICanvas::UIKeyboard& k) { k.characters = codes.data(); k.characterCount = static_cast<int>(codes.size()); }, maxLength);
    };
    const auto where = [&] { return std::to_string(state.caret) + (state.after ? "a" : "b") + " " + std::to_string(state.anchor); };

    type(U"ab");
    EXPECT_TEXT(value + " " + where(), "ab 2a -1");
    press([](UICanvas::UIKeyboard& k) { k.caretLeft = true; k.extendSelection = true; });
    EXPECT_TEXT(where(), "1b 2");
    press([](UICanvas::UIKeyboard& k) { k.caretLeft = true; k.extendSelection = true; });
    EXPECT_TEXT(where(), "0b 2");
    type(U"x");
    EXPECT_TEXT(value + " " + where(), "x 1a -1");

    press([](UICanvas::UIKeyboard& k) { k.selectAll = true; });
    EXPECT_TEXT(where(), "1a 0");
    press([](UICanvas::UIKeyboard& k) { k.backspace = true; });
    EXPECT_TEXT(value + " " + where(), " 0b -1");

    type(U"hello");
    state.caret = 3;
    state.anchor = 1;
    press([](UICanvas::UIKeyboard& k) { k.deleteForward = true; });
    EXPECT_TEXT(value + " " + where(), "hlo 1a -1");

    // An arrow without Shift collapses a selection to its end on that side.
    value = "abc";
    state = {};
    state.anchor = 0;
    state.caret = 3;
    state.after = true;
    press([](UICanvas::UIKeyboard& k) { k.caretLeft = true; });
    EXPECT_TEXT(where(), "0b -1");
    state.anchor = 3;
    press([](UICanvas::UIKeyboard& k) { k.caretRight = true; });
    EXPECT_TEXT(where(), "3a -1");
    press([](UICanvas::UIKeyboard& k) { k.caretHome = true; k.extendSelection = true; });
    EXPECT_TEXT(where(), "0b 3");
    press([](UICanvas::UIKeyboard& k) { k.caretEnd = true; });
    EXPECT_TEXT(where(), "3a -1");

    // Hebrew: the caret is at the left end after typing, so the left arrow has nowhere to go and the right one steps back over the last letter.
    value.clear();
    state = {};
    type(U"\u05D0\u05D1");
    EXPECT_TEXT(where(), "4a -1");
    press([](UICanvas::UIKeyboard& k) { k.caretLeft = true; });
    EXPECT_TEXT(where(), "4a -1");
    press([](UICanvas::UIKeyboard& k) { k.caretRight = true; });
    EXPECT_TEXT(where(), "2b -1");

    // The longest a value may be, and a keyboard that is not this field's.
    value = "abcd";
    state = {};
    press([](UICanvas::UIKeyboard& k) { k.selectAll = true; });
    type(U"xy", 4);
    EXPECT_TEXT(value, "xy");
    state.caret = 1;
    UICanvas::UIKeyboard elsewhere;
    elsewhere.active = false;
    elsewhere.backspace = true;
    elsewhere.selectAll = true;
    state = UIFieldText::Apply(state, value, 0, elsewhere, layout);
    CHECK(value == "xy" && state.caret == 1 && state.anchor == -1);
}

namespace {

// A field at (100, 300), 320 by 64, its text in one colour and its selection in another.
UITextFieldComponent& addField(entt::registry& registry, entt::entity& entity, const std::string& text, const std::string& face, bool bidi) {
    entity = registry.create();
    auto& field = registry.emplace<UITextFieldComponent>(entity);
    field.text = text;
    field.font = face;
    field.anchor = UIAnchor::TopLeft;
    field.offset = glm::vec2(100.0f, 300.0f);
    field.size = glm::vec2(320.0f, 64.0f);
    field.fontSize = 32.0f;
    field.textColor = toVec4(systemColour(6));
    field.focusBorderColor = toVec4(systemColour(7));
    field.bidiEditing = bidi;
    return field;
}

void pointerAt(entt::registry& registry, const glm::vec2& at, bool down, bool wasDown) {
    UICanvas::UIPointer pointer;
    pointer.position = at;
    pointer.active = true;
    pointer.down = down;
    pointer.wasDown = wasDown;
    frame(registry, {}, &pointer);
}

void pressOn(entt::registry& registry, const glm::vec2& at) {
    pointerAt(registry, at, false, false);
    pointerAt(registry, at, true, false);
    pointerAt(registry, at, false, true);
}

} // namespace

static void testARightToLeftFieldStartsAtTheRight() {
    Fixture f;
    const std::string logical = utf8(U"\u0628\u0628");
    const std::string visual = utf8(U"\uFE90\uFE91");
    entt::entity entity = entt::null;
    addField(f.registry, entity, logical, "arabic", true);
    CHECK_MSG(drawsAs(f.registry, 6, "arabic", glm::vec2(410.0f - widthOf("arabic", visual), 316.0f), {{visual, 0.0f}}), "joined, and at the right of its box");

    // A field of Latin text stays at the left, until the HUD is mirrored.
    auto& field = f.registry.get<UITextFieldComponent>(entity);
    field.font = "body";
    field.text = "ab";
    CHECK_MSG(drawsAs(f.registry, 6, "body", glm::vec2(110.0f, 316.0f), {{"ab", 0.0f}}), "left to right: at the left");
    rightToLeft(f.registry, true);
    CHECK_MSG(drawsAs(f.registry, 6, "body", glm::vec2(1820.0f - 10.0f - widthOf("body", "ab"), 316.0f), {{"ab", 0.0f}}), "mirrored: at the right");
    // Without bidiEditing a mirrored field keeps its text at the left, as it was.
    field.bidiEditing = false;
    CHECK_MSG(drawsAs(f.registry, 6, "body", glm::vec2(1510.0f, 316.0f), {{"ab", 0.0f}}), "a field that does not ask is as it was");
}

static void testTheMouseChoosesAndSelectsOnTheScreen() {
    Fixture f;
    entt::entity entity = entt::null;
    addField(f.registry, entity, "abc", "body", true);
    auto& field = f.registry.get<UITextFieldComponent>(entity);
    const float left = 110.0f, y = 332.0f;
    const float one = widthOf("body", "a"), two = widthOf("body", "ab"), all = widthOf("body", "abc");

    pressOn(f.registry, glm::vec2(left + one + 1.0f, y));
    CHECK_MSG(field.focused && field.caret == 1, "a click puts the caret between the letters: " + std::to_string(field.caret));
    pressOn(f.registry, glm::vec2(left + all + 20.0f, y));
    CHECK_EQ(field.caret, 3);

    // A drag selects, and the selection is drawn behind the text.
    pointerAt(f.registry, glm::vec2(left + two, y), false, false);
    pointerAt(f.registry, glm::vec2(left + two, y), true, false);
    pointerAt(f.registry, glm::vec2(left + 1.0f, y), true, true);
    pointerAt(f.registry, glm::vec2(left + 1.0f, y), false, true);
    CHECK_MSG(field.caret == 0 && field.selectionAnchor == 2, std::to_string(field.caret) + " " + std::to_string(field.selectionAnchor));
    const ImU32 picked = IM_COL32(10, 200, 17, 102);
    CHECK_MSG(across(drawnBounds(f.registry, picked), left, left + two), "the selection: " + shownBounds(boundsOf(picked)));

    // A click elsewhere in the box lets it go, and so does leaving the field.
    pressOn(f.registry, glm::vec2(left + all + 20.0f, y));
    CHECK(field.selectionAnchor == -1 && drawnBounds(f.registry, picked).empty);
    pointerAt(f.registry, glm::vec2(left + two, y), false, false);
    pointerAt(f.registry, glm::vec2(left + two, y), true, false);
    pointerAt(f.registry, glm::vec2(left + 1.0f, y), true, true);
    pointerAt(f.registry, glm::vec2(left + 1.0f, y), false, true);
    pressOn(f.registry, glm::vec2(1500.0f, 900.0f));
    CHECK(!field.focused && field.selectionAnchor == -1);
}

static void testALongLineFollowsTheCaret() {
    Fixture f;
    entt::entity entity = entt::null;
    addField(f.registry, entity, std::string(60, 'm'), "body", true);
    auto& field = f.registry.get<UITextFieldComponent>(entity);
    field.maxLength = 0;
    const float width = widthOf("body", field.text), inner = 300.0f;
    CHECK(width > inner);
    drawnBounds(f.registry, systemColour(6));
    CHECK_MSG(field.textScroll == 0.0f, "not focused: a left-to-right line shows its start");
    pressOn(f.registry, glm::vec2(110.0f, 332.0f));
    field.caret = 60;
    field.caretAfter = true;
    const Bounds shown = drawnBounds(f.registry, systemColour(6));
    CHECK_MSG(::test::nearly(field.textScroll, width - inner, 1.0f), "the caret at the end is in view: " + std::to_string(field.textScroll));
    CHECK_MSG(shown.maxX <= 415.5f && shown.minX >= 104.5f, "and the text is cut at the box: " + shownBounds(shown));
    pressOn(f.registry, glm::vec2(1500.0f, 900.0f));
    drawnBounds(f.registry, systemColour(6));
    CHECK(field.textScroll == 0.0f);
}

static void testBidiEditingIsSavedOnlyWhenSet() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity entity = registry.create();
    registry.emplace<UITextFieldComponent>(entity);
    CHECK(SceneSerializer::SerializeToString(registry).find("BidiEditing") == std::string::npos);
    registry.get<UITextFieldComponent>(entity).bidiEditing = true;
    const std::string saved = SceneSerializer::SerializeToString(registry);
    CHECK(saved.find("\"BidiEditing\": true") != std::string::npos);
    entt::registry loaded;
    EntityIds::Attach(loaded);
    CHECK(SceneSerializer::DeserializeFromString(loaded, saved).ok);
    for (auto [e, field] : loaded.view<UITextFieldComponent>().each()) CHECK(field.bidiEditing);
}

static void runTests() {
    testALabelThatNeedsNoneOfItDrawsWhatItAlwaysDrew();
    testLinesBreakAtBlanksAndHyphens();
    testJapaneseBreaksAndKinsoku();
    testTheLineLimitAndTheEllipsis();
    testTheMarkOfACutReadsWithTheParagraph();
    testShrinkToFit();
    testShrinkToFitEndsForAnySize();
    testBlanksAtTheEndDoNotOverflow();
    testAlignmentAndDirection();
    testWhichLabelsNeedTheLayout();
    testAnArabicLabelIsJoinedAndReadFromTheRight();
    testAsIsTextIsDrawnAsStored();
    testJapaneseWrapsWithKinsoku();
    testLineLimitsAndCutsOnTheCanvas();
    testACaptionFittedIntoItsButton();
    testCaptionsAndPlaceholdersAreShapedButTypedTextIsNot();
    testACaptionAndAPlaceholderCanBeDrawnAsStored();
    testTheNewKeysAreSavedOnlyWhenSet();
    testWhichWayTheHudReads();
    testAMirroredCanvas();
    testNavigationReadsFromTheRight();
    testStopPutsTheDirectionBack();
    testAFieldsLineIsLaidOutByTheLetter();
    testTheArrowsMoveOnTheScreen();
    testAMarkOnTheAlefOfALamAlefLeavesTheLetterInOnePlace();
    testTheArrowsPassAnyMixOfLamAlefAndMarks();
    testAMarkTypedAfterAMarkOfDirectionStaysOnItsLetter();
    testNeitherArrowGoesRoundInAnyString();
    testAMoveNeverGoesBack();
    testEditingAFieldOnTheScreen();
    testARightToLeftFieldStartsAtTheRight();
    testTheMouseChoosesAndSelectsOnTheScreen();
    testALongLineFollowsTheCaret();
    testBidiEditingIsSavedOnlyWhenSet();
}

TEST_MAIN("test_textlayout", 300)
