#pragma once

// A text field's one line, laid out so that it can be edited (HU5): what is drawn, left to right, where each letter of the typed value is in it, and what the arrow
// keys, the mouse and a selection do with that. Pure: no ImGui, no EnTT. A field asks for it with UITextFieldComponent::bidiEditing; a field that does not is drawn and
// edited in the order it was typed, as ever.

#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/UICanvas.hpp"
#include "core/UIText.hpp"

namespace Supersonic::UIFieldText {

// The room between a field's box and its text on each side, in authored units (scaled with the UI).
inline constexpr float kPadding = 10.0f;

// One letter as it is drawn: a character with the marks on it (a harakah) and the directing characters after it (ZWJ, RLM), and the bytes of the value it stands for.
// A lam and an alef drawn as one ligature are two cells, each half of it. A letter's marks are drawn right after it whatever direction they would take on their own
// (one typed after an LRM takes the LRM's), so that a letter is never in two places.
struct Cell {
    int begin{0};
    int end{0};                 // [begin, end) in the value's bytes
    float x{0.0f};              // the left edge, from the line's left
    float width{0.0f};
    bool rightToLeft{false};    // read from the right: its start is its right edge
};

struct Line {
    std::vector<Cell> cells;    // left to right, touching
    std::string visual;         // UTF-8 in the order it is drawn
    float width{0.0f};
    bool rightToLeft{false};    // the paragraph's direction
};

// Where the caret is. `byte` is a boundary of the value, in the order it is typed; where two runs of different direction meet one boundary has two places on the screen,
// and `after` says which: beside the letter that ends there (true) or the letter that starts there (false).
struct Caret {
    int byte{0};
    bool after{false};
};

// Uses style.size, direction (AsIs: the order typed), canvasRightToLeft and hyphenJoinsNumbers. A line break or a tab in the value is drawn as a space.
Line Layout(std::string_view utf8, const UIText::Style& style, const UIText::Metrics& metrics);

// The caret's x, from the line's left.
float CaretX(const Line& line, const Caret& caret);
// One letter to the left (step < 0) or to the right (step > 0) ON THE SCREEN; where there is none, the caret as it was. Never the other way.
Caret Move(const Line& line, const Caret& caret, int step);
// The place nearest x (from the line's left): what a click there gives.
Caret At(const Line& line, float x);
// The stretches, left to right, that the bytes [begin, end) cover: a selection across runs of different direction is more than one.
std::vector<std::pair<float, float>> Spans(const Line& line, int begin, int end);

// How far a line wider than the box's inside is moved left: as little as keeps the caret in view from `previous`, and never past either end. 0 for a line that fits.
float Scroll(float previous, float caretX, float lineWidth, float inner);
// The line's left edge, from the left of the box's inside: a line that fits stands at the left, or the right when `alignRight`; a wider one is moved by `scroll`.
float Origin(const Line& line, bool alignRight, float inner, float scroll);

// One frame's editing: typing, the edit keys, the arrows (on the screen), Home and End (the first and the last letter typed), Shift with any of them to select, and
// select all. A selection is replaced by what is typed and removed by Backspace and Delete.
struct Edit {
    int caret{0};
    bool after{false};
    int anchor{-1};            // the other end of the selection, in bytes; -1: none
    bool submitted{false};
    bool cancelled{false};
};
Edit Apply(const Edit& previous, std::string& value, int maxLength, const UICanvas::UIKeyboard& keyboard, const std::function<Line(const std::string&)>& layout);

} // namespace Supersonic::UIFieldText
