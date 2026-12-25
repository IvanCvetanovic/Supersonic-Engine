#include "core/UIText.hpp"

#include "core/TextShaping.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace Supersonic::UIText {

namespace {

using TextShaping::BidiClass;

// Kinsoku (the Japanese and Chinese rules for what may stand at a line's start or end), with their Latin cousins.
constexpr std::u32string_view kNotAtTheStart =
    U"!),.:;?]}\u00BB\u00B0\u2010\u2013\u2019\u201D\u2025\u2026\u2030\u2032\u2033\u2103"
    U"\u3001\u3002\u3005\u3009\u300B\u300D\u300F\u3011\u3015\u3017\u3019\u301F"
    U"\u3041\u3043\u3045\u3047\u3049\u3063\u3083\u3085\u3087\u308E\u3095\u3096\u309B\u309C\u309D\u309E"
    U"\u30A0\u30A1\u30A3\u30A5\u30A7\u30A9\u30C3\u30E3\u30E5\u30E7\u30EE\u30F5\u30F6\u30FB\u30FC\u30FD\u30FE"
    U"\uFF01\uFF05\uFF09\uFF0C\uFF0E\uFF1A\uFF1B\uFF1F\uFF3D\uFF5D"
    U"\uFF61\uFF63\uFF64\uFF65\uFF67\uFF68\uFF69\uFF6A\uFF6B\uFF6C\uFF6D\uFF6E\uFF6F\uFF70\uFF9E\uFF9F";
constexpr std::u32string_view kNotAtTheEnd = U"([{$\u00A3\u00A5\u00AB\u2018\u201C\u3008\u300A\u300C\u300E\u3010\u3014\u3016\u3018\u301D\uFF04\uFF08\uFF3B\uFF5B\uFF62\uFFE1\uFFE5";

bool isSpace(char32_t c) {
    const BidiClass cls = TextShaping::BidiClassOf(c);
    return cls == BidiClass::WS || cls == BidiClass::S;
}
bool isMark(char32_t c) { return TextShaping::BidiClassOf(c) == BidiClass::NSM; }
bool isLetter(char32_t c) {
    const BidiClass cls = TextShaping::BidiClassOf(c);
    return cls == BidiClass::L || cls == BidiClass::R || cls == BidiClass::AL;
}

// Whether a line may end before s[i] and the next begin with it (i > 0).
bool mayBreakBefore(const std::u32string& s, size_t i) {
    const char32_t next = s[i], previous = s[i - 1];
    if (isSpace(next) || isMark(next) || MayNotStartALine(next)) return false;
    size_t before = i - 1;
    while (before > 0 && isSpace(s[before])) --before;
    if (MayNotEndALine(s[before])) return false;
    if (isSpace(previous) || previous == 0x200B) return true;
    if ((previous == U'-' || previous == 0x2010) && isLetter(next) && i >= 2 && !isSpace(s[i - 2])) return true;
    return TextShaping::BreaksAnywhere(previous) || TextShaping::BreaksAnywhere(next);
}

struct Paragraph {
    std::u32string text;             // joined, in the order written
    std::vector<uint8_t> levels;     // empty for AsIs
    uint8_t base{0};
};

// One line: a piece of a paragraph, the blanks at its end left out.
struct Piece {
    size_t paragraph{0};
    size_t begin{0};
    size_t end{0};
};

class Measure {
public:
    Measure(const Metrics& metrics, float size, bool asIs) : m_metrics(metrics), m_size(size), m_asIs(asIs) {}
    float of(char32_t c) const { return !m_asIs && TextShaping::DirectsOthers(c) ? 0.0f : m_metrics.advance(c, m_size); }
    float of(const std::u32string& text) const {
        float width = 0.0f;
        for (const char32_t c : text) width += of(c);
        return width;
    }

private:
    const Metrics& m_metrics;
    float m_size;
    bool m_asIs;
};

// The paragraph's lines at most `limit` wide (0: one line). `brokeAWord` when a word was longer than the limit and had to be cut.
void wrapParagraph(const Paragraph& paragraph, size_t index, float limit, const Measure& measure, std::vector<Piece>& out, bool& brokeAWord) {
    const std::u32string& s = paragraph.text;
    const size_t n = s.size();
    if (limit <= 0.0f || n == 0) {
        out.push_back({index, 0, n});
        return;
    }
    size_t start = 0;
    while (start < n) {
        float width = 0.0f;
        size_t lastBreak = start, i = start;
        for (; i < n; ++i) {
            if (i > start && mayBreakBefore(s, i)) lastBreak = i;
            const float advance = measure.of(s[i]);
            if (i > start && !isSpace(s[i]) && width + advance > limit) break;
            width += advance;
        }
        if (i == n) {
            out.push_back({index, start, n});
            return;
        }
        size_t end = lastBreak;
        if (end == start) {
            end = i;
            while (end > start + 1 && isMark(s[end])) --end;   // a mark stays with its letter
            brokeAWord = true;
        }
        size_t last = end;
        while (last > start && isSpace(s[last - 1])) --last;
        if (last > start) out.push_back({index, start, last});
        start = end;
        while (start < n && isSpace(s[start])) ++start;
    }
}

} // namespace

bool MayNotStartALine(char32_t code) { return kNotAtTheStart.find(code) != std::u32string_view::npos || (code >= 0x31F0 && code <= 0x31FF); }
bool MayNotEndALine(char32_t code) { return kNotAtTheEnd.find(code) != std::u32string_view::npos; }

Result Layout(std::string_view utf8, const Style& style, const Metrics& metrics) {
    const bool asIs = style.direction == Direction::AsIs;
    const TextShaping::Direction canvas = style.canvasRightToLeft ? TextShaping::Direction::RightToLeft : TextShaping::Direction::LeftToRight;
    const TextShaping::Direction direction = style.direction == Direction::LeftToRight   ? TextShaping::Direction::LeftToRight
                                             : style.direction == Direction::RightToLeft ? TextShaping::Direction::RightToLeft
                                                                                         : TextShaping::Direction::Auto;

    // The paragraphs, joined and levelled once: neither depends on the size.
    std::u32string all = TextShaping::DecodeUtf8(utf8);
    all.erase(std::remove(all.begin(), all.end(), U'\r'), all.end());
    std::vector<Paragraph> paragraphs;
    for (size_t from = 0;;) {
        const size_t end = all.find(U'\n', from);
        Paragraph paragraph;
        paragraph.text = all.substr(from, end == std::u32string::npos ? std::u32string::npos : end - from);
        paragraph.base = style.canvasRightToLeft ? 1 : 0;
        if (!asIs) {
            paragraph.text = TextShaping::ShapeArabic(paragraph.text, metrics.hasGlyph);
            TextShaping::Levels levels = TextShaping::ResolveLevels(paragraph.text, direction, canvas, style.hyphenJoinsNumbers);
            paragraph.levels = std::move(levels.level);
            paragraph.base = levels.base;
        }
        paragraphs.push_back(std::move(paragraph));
        if (end == std::u32string::npos) break;
        from = end + 1;
    }
    if (paragraphs.size() > 1 && paragraphs.back().text.empty()) paragraphs.pop_back();   // a newline at the end adds no line

    const float wrapAt = style.wrapWidth > 0.0f && style.maxWidth > 0.0f ? std::min(style.wrapWidth, style.maxWidth) : style.wrapWidth;
    const float limit = style.maxWidth > 0.0f ? style.maxWidth : style.wrapWidth;
    const bool marks = style.overflow == Overflow::Ellipsis || style.overflow == Overflow::ShrinkToFit;
    const size_t mostLines = style.maxLines > 0 ? static_cast<size_t>(style.maxLines) : 0;
    const float smallest = std::max(1.0f, std::ceil(style.size * style.minScale - 1e-3f));

    // The size: the style's, or for ShrinkToFit the largest whole step down at which nothing is cut or broken.
    float size = style.size;
    std::vector<Piece> pieces;
    // Wraps at `at`, leaving the lines in `pieces`: whether nothing is cut or broken at that size.
    const auto fitsAt = [&](float at) {
        const Measure measure(metrics, at, asIs);
        pieces.clear();
        bool brokeAWord = false;
        for (size_t p = 0; p < paragraphs.size(); ++p) wrapParagraph(paragraphs[p], p, wrapAt, measure, pieces, brokeAWord);
        bool fits = !brokeAWord && (mostLines == 0 || pieces.size() <= mostLines);
        for (const Piece& piece : pieces) {
            if (!fits || limit <= 0.0f) break;
            const std::u32string& text = paragraphs[piece.paragraph].text;
            size_t end = piece.end;
            while (end > piece.begin && isSpace(text[end - 1])) --end;   // blanks at the end are not drawn
            fits = measure.of(text.substr(piece.begin, end - piece.begin)) <= limit;
        }
        return fits;
    };
    if (!fitsAt(size) && style.overflow == Overflow::ShrinkToFit && size > smallest) {
        // Found by halving (a smaller size fits no worse), so that the work and its end do not depend on how large the style's size is: a float above 2^24 cannot
        // step down by one. The steps are counted for a range too wide for a double to hold every whole number of.
        double low = std::floor(static_cast<double>(smallest)) + 1.0, high = std::ceil(static_cast<double>(size)) - 1.0;
        float found = smallest;
        for (int step = 0; step < 200 && low <= high; ++step) {
            const double middle = std::floor(low + (high - low) * 0.5);
            const float at = std::max(smallest, static_cast<float>(middle));
            if (at < style.size && fitsAt(at)) {
                found = at;
                low = middle + 1.0;
            } else {
                high = middle - 1.0;
            }
        }
        size = found;
        fitsAt(size);   // the lines of the size chosen
    }

    Result out;
    out.size = size;
    const Measure measure(metrics, size, asIs);
    const bool cutForLines = mostLines > 0 && pieces.size() > mostLines;
    if (cutForLines) pieces.resize(mostLines);
    out.truncated = cutForLines;
    const std::u32string ellipsis = !metrics.hasGlyph || metrics.hasGlyph(0x2026) ? std::u32string(1, U'\u2026') : std::u32string(U"...");

    std::vector<uint8_t> bases;
    float widest = 0.0f;
    for (size_t k = 0; k < pieces.size(); ++k) {
        const Piece& piece = pieces[k];
        const Paragraph& paragraph = paragraphs[piece.paragraph];
        std::u32string logical = paragraph.text.substr(piece.begin, piece.end - piece.begin);
        std::vector<uint8_t> levels;
        if (!asIs) levels.assign(paragraph.levels.begin() + static_cast<ptrdiff_t>(piece.begin), paragraph.levels.begin() + static_cast<ptrdiff_t>(piece.end));

        // Blanks at the end are not drawn: they must not make a line that fits overflow. Visible leaves the text as it was written.
        if (style.overflow != Overflow::Visible && limit > 0.0f && measure.of(logical) > limit) {
            while (!logical.empty() && isSpace(logical.back())) logical.pop_back();
            if (!asIs) levels.resize(logical.size());
        }
        const bool tooWide = limit > 0.0f && measure.of(logical) > limit;
        if (marks && (tooWide || (cutForLines && k + 1 == pieces.size()))) {
            out.truncated = true;
            // Whole letters come off the end (a mark goes with its letter) until the text and the mark of the cut fit.
            while (!logical.empty() && isSpace(logical.back())) logical.pop_back();
            while (limit > 0.0f && !logical.empty() && measure.of(logical) + measure.of(ellipsis) > limit) {
                size_t keep = logical.size() - 1;
                while (keep > 0 && isMark(logical[keep])) --keep;
                logical.resize(keep);
                while (!logical.empty() && isSpace(logical.back())) logical.pop_back();
            }
            // The mark reads in the paragraph's direction: it must not take the levels of the characters it replaces.
            if (!asIs) levels.resize(logical.size());
            logical += ellipsis;
            if (!asIs) levels.resize(logical.size(), paragraph.base);
        }

        const std::u32string visual = asIs ? logical : TextShaping::ReorderLine(logical, levels.data(), paragraph.base);
        Line line;
        line.text = TextShaping::EncodeUtf8(visual);
        line.width = measure.of(visual);
        widest = std::max(widest, line.width);
        out.lines.push_back(std::move(line));
        bases.push_back(paragraph.base);
    }
    if (out.lines.empty()) {
        out.lines.emplace_back();
        bases.push_back(style.canvasRightToLeft ? 1 : 0);
    }

    out.width = widest;
    if (limit > 0.0f && widest > limit && style.overflow != Overflow::Visible) {
        out.width = limit;
        out.clipWidth = limit;
    }
    for (size_t k = 0; k < out.lines.size(); ++k) {
        Line& line = out.lines[k];
        const bool rightToLeft = bases[k] != 0 || style.canvasRightToLeft;
        Align align = style.align;
        if (align == Align::Start) align = rightToLeft ? Align::Right : Align::Left;
        if (align == Align::End) align = rightToLeft ? Align::Left : Align::Right;
        const float room = out.width - line.width;
        if (room < 0.0f) line.x = bases[k] != 0 ? room : 0.0f;   // a line too wide keeps its start in view
        else line.x = align == Align::Right ? room : align == Align::Center ? room * 0.5f : 0.0f;
    }
    return out;
}

namespace {

// What makes a wrapped label need the wrapper: kana, kanji and the CJK punctuation and forms. The East Asian Wide symbols and emoji a Latin label may hold (below the
// CJK blocks, and the pictographs) break anywhere once a label is laid out, and alone do not move one.
bool isCjk(char32_t code) { return code >= 0x2E80 && !(code >= 0x1F000 && code <= 0x1FAFF) && TextShaping::BreaksAnywhere(code); }

} // namespace

bool NeedsLayout(std::string_view utf8, const Style& style) {
    if (style.maxLines > 0 || style.direction == Direction::RightToLeft) return true;
    if (style.overflow != Overflow::Visible && (style.maxWidth > 0.0f || style.wrapWidth > 0.0f)) return true;
    if (style.align != Align::Start && style.align != Align::Left) return true;
    if (style.canvasRightToLeft && (style.wrapWidth > 0.0f || utf8.find('\n') != std::string_view::npos)) return true;
    // In a right-to-left canvas a paragraph with no strong character reads from the right, on one line as on several ("-5" is drawn "5-").
    if (style.canvasRightToLeft && style.direction == Direction::Auto) {
        const std::u32string neutral = TextShaping::DecodeUtf8(utf8);
        const TextShaping::VisualOptions options{TextShaping::Direction::Auto, TextShaping::Direction::RightToLeft, style.hyphenJoinsNumbers, {}};
        if (std::none_of(neutral.begin(), neutral.end(), isLetter) && TextShaping::Visual(neutral, options) != neutral) return true;
    }
    // Past ASCII only: an ASCII label has no right-to-left letter and nothing that breaks anywhere.
    if (std::all_of(utf8.begin(), utf8.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; })) return false;
    const std::u32string text = TextShaping::DecodeUtf8(utf8);
    if (style.direction != Direction::AsIs && TextShaping::HasRightToLeft(text)) return true;
    return style.wrapWidth > 0.0f && std::any_of(text.begin(), text.end(), isCjk);
}

} // namespace Supersonic::UIText
