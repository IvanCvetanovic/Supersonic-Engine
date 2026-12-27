#include "core/UIFieldText.hpp"

#include <algorithm>
#include <cmath>

#include "core/TextShaping.hpp"

namespace Supersonic::UIFieldText {

namespace {

// A letter of the value as the caret sees it: a character with the marks and the directing characters after it, as bytes.
struct Letter {
    int begin{0};
    int end{0};
};

// Where the caret's place is among the gaps between the cells: 0 at the left end, cells.size() at the right.
int gapOf(const Line& line, const Caret& caret) {
    const int n = static_cast<int>(line.cells.size());
    const auto trailing = [&](int k) { return line.cells[static_cast<size_t>(k)].rightToLeft ? k : k + 1; };
    const auto leading = [&](int k) { return line.cells[static_cast<size_t>(k)].rightToLeft ? k + 1 : k; };
    if (caret.after) {
        for (int k = 0; k < n; ++k) {
            if (line.cells[static_cast<size_t>(k)].end == caret.byte) return trailing(k);
        }
    }
    for (int k = 0; k < n; ++k) {
        const Cell& cell = line.cells[static_cast<size_t>(k)];
        if (cell.begin <= caret.byte && caret.byte < cell.end) return leading(k);
    }
    // The end of the value, or past it: beside the letter that ends last.
    int last = -1;
    for (int k = 0; k < n; ++k) {
        if (last < 0 || line.cells[static_cast<size_t>(k)].end > line.cells[static_cast<size_t>(last)].end) last = k;
    }
    return last < 0 ? 0 : trailing(last);
}

float gapX(const Line& line, int gap) {
    if (line.cells.empty()) return 0.0f;
    if (gap < static_cast<int>(line.cells.size())) return line.cells[static_cast<size_t>(gap)].x;
    return line.cells.back().x + line.cells.back().width;
}

Caret leftEdge(const Cell& cell) { return cell.rightToLeft ? Caret{cell.end, true} : Caret{cell.begin, false}; }
Caret rightEdge(const Cell& cell) { return cell.rightToLeft ? Caret{cell.begin, false} : Caret{cell.end, true}; }

// Draws each letter's marks right after its first visible character, where rule L3 puts them. A mark typed after a mark of direction (LRM, RLM) takes that one's
// direction in the algorithm, and the reorder could then draw it on another letter and leave its own letter in two places that are not side by side. `visual` and
// `order` are ReorderLine's; `from` and `letterOf` say which letter each shaped code point is of (a lam-alef ligature is of two).
void marksAfterTheirLetter(const std::u32string& shaped, const std::vector<TextShaping::ShapedFrom>& from, const std::vector<size_t>& letterOf, size_t letterCount,
                           std::u32string& visual, std::vector<uint32_t>& order) {
    constexpr size_t kNone = static_cast<size_t>(-1);
    std::vector<size_t> first(letterCount, kNone);           // each letter's first visible code point, in `shaped`
    std::vector<std::vector<size_t>> marks(shaped.size());   // the marks drawn after it, in the order typed
    std::vector<bool> moved(shaped.size(), false);
    for (size_t i = 0; i < shaped.size(); ++i) {
        if (TextShaping::DirectsOthers(shaped[i])) continue;
        const size_t letter = letterOf[from[i].index];
        if (first[letter] == kNone) {
            first[letter] = i;
            if (from[i].alef >= 0) first[letterOf[static_cast<size_t>(from[i].alef)]] = i;
        } else if (TextShaping::BidiClassOf(shaped[i]) == TextShaping::BidiClass::NSM) {
            marks[first[letter]].push_back(i);
            moved[i] = true;
        }
    }

    std::vector<char32_t> drawn(shaped.size(), 0);   // as ReorderLine drew it (mirrored or not)
    for (size_t v = 0; v < order.size(); ++v) drawn[order[v]] = visual[v];
    std::u32string out;
    std::vector<uint32_t> outOrder;
    const auto put = [&](size_t i) {
        out.push_back(drawn[i]);
        outOrder.push_back(static_cast<uint32_t>(i));
    };
    for (const uint32_t i : order) {
        if (moved[i]) continue;
        put(i);
        for (const size_t mark : marks[i]) put(mark);
    }
    visual = std::move(out);
    order = std::move(outOrder);
}

int snapped(const std::string& value, int at) {
    at = std::clamp(at, 0, static_cast<int>(value.size()));
    while (at > 0 && at < static_cast<int>(value.size()) && (static_cast<unsigned char>(value[static_cast<size_t>(at)]) & 0xC0u) == 0x80u) --at;
    return at;
}

} // namespace

Line Layout(std::string_view utf8, const UIText::Style& style, const UIText::Metrics& metrics) {
    std::vector<uint32_t> offsets;
    std::u32string text = TextShaping::DecodeUtf8(utf8, &offsets);
    for (char32_t& c : text) {
        if (c == U'\n' || c == U'\r' || c == U'\t') c = U' ';
    }
    const size_t n = text.size();

    // The letters, and which of them each code point belongs to. A directing character before the first visible one joins it.
    std::vector<size_t> letterOf(n);
    std::vector<size_t> firsts;
    bool shows = false;   // whether the last letter has a visible character yet
    for (size_t i = 0; i < n; ++i) {
        const bool directs = TextShaping::DirectsOthers(text[i]);
        const bool mark = TextShaping::BidiClassOf(text[i]) == TextShaping::BidiClass::NSM;
        const bool joins = !firsts.empty() && (directs || mark || !shows);
        if (!joins) {
            firsts.push_back(i);
            shows = false;
        }
        shows = shows || !directs;
        letterOf[i] = firsts.size() - 1;
    }
    std::vector<Letter> letters(firsts.size());
    for (size_t k = 0; k < firsts.size(); ++k) {
        letters[k].begin = k == 0 ? 0 : static_cast<int>(offsets[firsts[k]]);
        letters[k].end = k + 1 < firsts.size() ? static_cast<int>(offsets[firsts[k + 1]]) : static_cast<int>(utf8.size());
    }

    Line line;
    std::u32string visual = text;
    std::vector<TextShaping::ShapedFrom> from(n);
    std::vector<uint32_t> order(n);
    std::vector<uint8_t> levels(n, 0);
    uint8_t base = style.canvasRightToLeft ? 1 : 0;
    if (style.direction == UIText::Direction::AsIs) {
        for (size_t i = 0; i < n; ++i) {
            from[i].index = static_cast<uint32_t>(i);
            order[i] = static_cast<uint32_t>(i);
        }
    } else {
        const TextShaping::Direction direction = style.direction == UIText::Direction::LeftToRight   ? TextShaping::Direction::LeftToRight
                                                 : style.direction == UIText::Direction::RightToLeft ? TextShaping::Direction::RightToLeft
                                                                                                     : TextShaping::Direction::Auto;
        const std::u32string shaped = TextShaping::ShapeArabic(text, metrics.hasGlyph, &from);
        TextShaping::Levels resolved = TextShaping::ResolveLevels(shaped, direction,
                                                                  style.canvasRightToLeft ? TextShaping::Direction::RightToLeft : TextShaping::Direction::LeftToRight,
                                                                  style.hyphenJoinsNumbers);
        base = resolved.base;
        levels = std::move(resolved.level);
        visual = TextShaping::ReorderLine(shaped, levels.data(), base, &order);
        marksAfterTheirLetter(shaped, from, letterOf, firsts.size(), visual, order);
        // L1, as the reorder applied it to its own copy: blanks at the end of the line are the paragraph's.
        for (size_t i = shaped.size(); i-- > 0;) {
            const TextShaping::BidiClass cls = TextShaping::BidiClassOf(shaped[i]);
            if (cls != TextShaping::BidiClass::WS && cls != TextShaping::BidiClass::BN) break;
            levels[i] = base;
        }
    }

    float x = 0.0f;
    size_t lastLetter = 0;
    std::vector<bool> hasCell(letters.size(), false);
    for (size_t v = 0; v < order.size(); ++v) {
        const size_t s = order[v];
        const float advance = metrics.advance(visual[v], style.size);
        const bool rightToLeft = (levels[s] & 1u) != 0;
        const bool mark = TextShaping::BidiClassOf(visual[v]) == TextShaping::BidiClass::NSM;
        const auto put = [&](size_t letter, float width) {
            // A letter has one cell. A mark on the alef of a lam-alef ligature is drawn after the ligature, past the lam's half, so its room goes to the cell it follows.
            if (!line.cells.empty() && (lastLetter == letter || (mark && hasCell[letter]))) {
                line.cells.back().width += width;
            } else {
                line.cells.push_back({letters[letter].begin, letters[letter].end, x, width, rightToLeft});
                lastLetter = letter;
                hasCell[letter] = true;
            }
            x += width;
        };
        const TextShaping::ShapedFrom& source = from[s];
        if (source.alef < 0) {
            put(letterOf[source.index], advance);
            continue;
        }
        // A lam-alef ligature: half each, the lam on the side it is read from.
        const size_t lam = letterOf[source.index], alef = letterOf[static_cast<size_t>(source.alef)];
        const float half = advance * 0.5f;
        put(rightToLeft ? alef : lam, half);
        put(rightToLeft ? lam : alef, advance - half);
    }
    line.width = x;
    line.rightToLeft = base != 0;
    line.visual = TextShaping::EncodeUtf8(visual);
    return line;
}

float CaretX(const Line& line, const Caret& caret) { return gapX(line, gapOf(line, caret)); }

// A move only ever goes to a gap that is further the arrow's way than the one the caret is at, or nowhere. The gaps are 0 to cells.size(), so no run of presses of one
// arrow can go round, whatever the cells are.
Caret Move(const Line& line, const Caret& caret, int step) {
    const int gap = gapOf(line, caret);
    if (step < 0) {
        for (int k = gap - 1; k >= 0; --k) {
            const Caret to = leftEdge(line.cells[static_cast<size_t>(k)]);
            if (gapOf(line, to) < gap) return to;
        }
    } else if (step > 0) {
        for (int k = gap; k < static_cast<int>(line.cells.size()); ++k) {
            const Caret to = rightEdge(line.cells[static_cast<size_t>(k)]);
            if (gapOf(line, to) > gap) return to;
        }
    }
    return caret;
}

Caret At(const Line& line, float x) {
    const int n = static_cast<int>(line.cells.size());
    if (n == 0) return {};
    int nearest = 0;
    for (int gap = 1; gap <= n; ++gap) {
        if (std::fabs(gapX(line, gap) - x) < std::fabs(gapX(line, nearest) - x)) nearest = gap;
    }
    // Attached to the letter the point is over: the one to the left of the gap, or the one to the right of it.
    if (nearest == n || (nearest > 0 && x < gapX(line, nearest))) return rightEdge(line.cells[static_cast<size_t>(nearest - 1)]);
    return leftEdge(line.cells[static_cast<size_t>(nearest)]);
}

std::vector<std::pair<float, float>> Spans(const Line& line, int begin, int end) {
    std::vector<std::pair<float, float>> out;
    for (const Cell& cell : line.cells) {
        if (cell.begin < begin || cell.end > end) continue;
        if (!out.empty() && std::fabs(out.back().second - cell.x) < 0.01f) {
            out.back().second = cell.x + cell.width;
        } else {
            out.emplace_back(cell.x, cell.x + cell.width);
        }
    }
    return out;
}

float Scroll(float previous, float caretX, float lineWidth, float inner) {
    if (!(inner > 0.0f) || lineWidth <= inner) return 0.0f;
    const float inView = std::max(std::min(previous, caretX), caretX - inner);
    return std::clamp(inView, 0.0f, lineWidth - inner);
}

float Origin(const Line& line, bool alignRight, float inner, float scroll) {
    if (line.width <= inner) return alignRight ? inner - line.width : 0.0f;
    return -scroll;
}

Edit Apply(const Edit& previous, std::string& value, int maxLength, const UICanvas::UIKeyboard& keyboard, const std::function<Line(const std::string&)>& layout) {
    Edit state = previous;
    state.submitted = false;
    state.cancelled = false;
    state.caret = snapped(value, previous.caret);
    state.anchor = previous.anchor < 0 ? -1 : snapped(value, previous.anchor);
    if (!keyboard.active) return state;

    const auto selected = [&state] { return state.anchor >= 0 && state.anchor != state.caret; };
    if (keyboard.selectAll) {
        state.anchor = 0;
        state.caret = static_cast<int>(value.size());
        state.after = true;
    }

    // Typing and the two erasing keys are the logical ones (UICanvas::EditText), after the selection they replace has gone.
    const bool typed = keyboard.characters != nullptr && keyboard.characterCount > 0;
    if (typed || keyboard.backspace || keyboard.deleteForward) {
        UICanvas::UIKeyboard edit = keyboard;
        edit.caretLeft = edit.caretRight = edit.caretHome = edit.caretEnd = false;
        if (selected()) {
            const int from = std::min(state.anchor, state.caret), to = std::max(state.anchor, state.caret);
            value.erase(static_cast<size_t>(from), static_cast<size_t>(to - from));
            state.caret = from;
            state.after = from > 0;
            if (!typed) edit.backspace = edit.deleteForward = false;
        }
        state.anchor = -1;
        const std::string before = value;
        UICanvas::UITextEditState logical;
        logical.caret = state.caret;
        state.caret = UICanvas::EditText(logical, value, maxLength, edit).caret;
        if (value != before) state.after = state.caret > 0;   // beside what was typed, or what is left before it
    }

    const bool sideways = keyboard.caretLeft || keyboard.caretRight;
    if (sideways || keyboard.caretHome || keyboard.caretEnd) {
        const bool extend = keyboard.extendSelection;
        if (extend && state.anchor < 0) state.anchor = state.caret;
        if (sideways) {
            const Line line = layout(value);
            const auto step = [&](int direction) {
                Caret to = Move(line, Caret{state.caret, state.after}, direction);
                if (!extend && selected()) {
                    // An arrow alone goes to the selection's end on that side of the screen.
                    const int from = std::min(state.anchor, state.caret), end = std::max(state.anchor, state.caret);
                    const Cell* edge = nullptr;
                    for (const Cell& cell : line.cells) {
                        if (cell.begin >= from && cell.end <= end && (edge == nullptr || direction > 0)) edge = &cell;
                    }
                    if (edge != nullptr) to = direction < 0 ? leftEdge(*edge) : rightEdge(*edge);
                    state.anchor = -1;
                }
                state.caret = to.byte;
                state.after = to.after;
            };
            if (keyboard.caretLeft) step(-1);
            if (keyboard.caretRight) step(1);
        }
        if (keyboard.caretHome) {
            state.caret = 0;
            state.after = false;
        }
        if (keyboard.caretEnd) {
            state.caret = static_cast<int>(value.size());
            state.after = true;
        }
        if (!extend) state.anchor = -1;
    }

    state.submitted = keyboard.submit;
    state.cancelled = keyboard.cancel;
    return state;
}

} // namespace Supersonic::UIFieldText
