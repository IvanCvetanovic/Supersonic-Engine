#pragma once

// Where a label's characters go (HU5): wrapping (at blanks, and between Japanese and Chinese characters but for the ones kinsoku keeps off a line's start or end), a line
// limit, ellipsis and shrink to fit, alignment within the block, and the joining and reorder of core/TextShaping.hpp. Pure: it asks a caller for the width of one code
// point and returns lines in the order they are drawn, left to right. No ImGui, no EnTT, so a test can hand it a fixed advance.
//
// A label that needs none of this is not laid out at all: NeedsLayout says which, and the UI then measures and draws it with the calls it always used.

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Supersonic::UIText {

// What happens to text that does not fit (too wide for `maxWidth` or `wrapWidth`, or more lines than `maxLines`).
enum class Overflow : uint8_t {
    Visible,       // drawn as it is; lines past `maxLines` are left out
    Clip,          // cut off at the width, and lines past `maxLines` left out
    Ellipsis,      // cut and marked with U+2026 ("..." where the face has none)
    ShrinkToFit,   // made smaller, down to `minScale`, and then as Ellipsis
};

// The alignment of the lines within the block. Start and End follow the direction: Start is the right in a right-to-left canvas or paragraph.
enum class Align : uint8_t { Start, Left, Center, Right, End };

enum class Direction : uint8_t {
    Auto,          // each paragraph from its first strong character, the canvas's direction when it has none
    LeftToRight,
    RightToLeft,
    AsIs,          // the text is drawn as it is stored: neither joined nor reordered (for a game that does that itself)
};

struct Style {
    float size{32.0f};         // the font's pixel size
    float wrapWidth{0.0f};     // 0: no wrapping
    float maxWidth{0.0f};      // 0: none; the most a line may be (with `wrapWidth`, the smaller wraps)
    int maxLines{0};           // 0: no limit
    Overflow overflow{Overflow::Visible};
    float minScale{0.5f};      // ShrinkToFit goes no smaller than size * minScale
    Align align{Align::Start};
    Direction direction{Direction::Auto};
    bool canvasRightToLeft{false};
    bool hyphenJoinsNumbers{false};
};

// How a face measures.
struct Metrics {
    std::function<float(char32_t code, float size)> advance;
    std::function<bool(char32_t code)> hasGlyph;   // empty: it has every glyph
};

struct Line {
    std::string text;      // UTF-8, in the order it is drawn
    float width{0.0f};
    float x{0.0f};         // from the block's left edge
};

struct Result {
    std::vector<Line> lines;   // at least one, maybe empty
    float width{0.0f};         // the widest line, no more than the limit where there is one
    float size{0.0f};          // the pixel size used (smaller than the style's when shrunk); each line is this tall
    float clipWidth{0.0f};     // above 0: a line passes the limit and the drawing must be clipped to this width
    bool truncated{false};     // characters or lines were left out

    float height() const { return static_cast<float>(lines.size()) * size; }
};

Result Layout(std::string_view utf8, const Style& style, const Metrics& metrics);

// Whether this label would be drawn other than by ImGui's own measure and draw: it has right-to-left letters (and is not AsIs) or is forced right to left, it wraps and holds
// Japanese or Chinese (a wide symbol or an emoji in a Latin label does not count), a line limit or an overflow that bites, an alignment that is not the left one, or lines in a right-to-left canvas (or one line with no strong letter there that reads another way from the right).
bool NeedsLayout(std::string_view utf8, const Style& style);

// The characters kinsoku keeps from starting or from ending a line.
bool MayNotStartALine(char32_t code);
bool MayNotEndALine(char32_t code);

} // namespace Supersonic::UIText
