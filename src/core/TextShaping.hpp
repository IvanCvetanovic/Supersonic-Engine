#pragma once

// What happens to a label's characters between the string and the glyphs (HU5): UTF-8, Arabic joining, and (below) the bidirectional order. Pure functions over
// std::u32string: no ImGui, no EnTT, no state. The character tables (TextTables.inc) are written by tools/gen_text_tables.py from Python's unicodedata 15.1.0.
//
// It is not HarfBuzz and not the whole of the Unicode algorithms: no Indic or Thai shaping, no mark positioning, and the explicit embeddings and isolates of the
// bidirectional algorithm are ignored. It is what two shipped games needed for Arabic beside Latin and Japanese.

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Supersonic::TextShaping {

inline constexpr char32_t kReplacement = 0xFFFD;

// UTF-8 to code points. A byte that is not part of a well-formed sequence (a stray continuation, an overlong form, a surrogate, a value past U+10FFFF, a sequence cut
// short) is one U+FFFD, and reading goes on at the next byte. `offsets`, when asked for, gets the byte each code point starts at.
std::u32string DecodeUtf8(std::string_view utf8, std::vector<uint32_t>* offsets = nullptr);
void AppendUtf8(std::string& out, char32_t code);
std::string EncodeUtf8(std::u32string_view text);

// How a letter joins to its neighbours in Arabic script.
enum class JoiningType : uint8_t {
    U,   // joins to nothing
    D,   // joins on both sides
    R,   // joins only to the letter before it (on its right, as written)
    C,   // causes its neighbours to join (tatweel, ZWJ)
    T,   // transparent: marks, looked past
};
JoiningType JoiningTypeOf(char32_t code);

// The classes of the Unicode Bidirectional Algorithm (UAX #9).
enum class BidiClass : uint8_t { L, R, AL, EN, ES, ET, AN, CS, NSM, BN, B, S, WS, ON, LRE, LRO, RLE, RLO, PDF, LRI, RLI, FSI, PDI };
BidiClass BidiClassOf(char32_t code);

// The character that faces the other way ('(' for ')'), or `code` itself when there is none.
char32_t MirrorOf(char32_t code);
// The other half of a paired bracket: the closing one of an opening one, the opening one of a closing one; 0 for anything else.
char32_t ClosingBracketOf(char32_t opening);
char32_t OpeningBracketOf(char32_t closing);
// Whether a line may break on either side of it (kana, ideographs, full-width forms), before kinsoku has its say.
bool BreaksAnywhere(char32_t code);
// Whether it only directs how others are drawn (the marks of direction, ZWJ, ZWNJ, ZWSP, BOM): ReorderLine leaves these out, and they take no room.
bool DirectsOthers(char32_t code);

// Asks a font whether it has a glyph for a code point. An empty one has every glyph.
using GlyphTest = std::function<bool(char32_t)>;

// Arabic letters in their joining forms (the presentation forms), and lam followed by an alef as one ligature, in LOGICAL order. A form `hasGlyph` refuses leaves the
// letter as it was written (and a lam and an alef apart). Harakat are transparent, a lam and an alef with marks between them ligate and the marks follow the ligature.
// Presentation forms already in the text are left as they are and join to nothing.
//
// Where a shaped code point came from: the index in `logical` of the character it stands for, and for a lam-alef ligature the index of the alef (-1 otherwise).
struct ShapedFrom {
    uint32_t index{0};
    int32_t alef{-1};
};
std::u32string ShapeArabic(std::u32string_view logical, const GlyphTest& hasGlyph = {}, std::vector<ShapedFrom>* from = nullptr);

// --- the order characters are drawn in (UAX #9, simplified) ----------------------------------------------------------------------------------------------------
//
// SIMPLIFIED means: the explicit embeddings, overrides and isolates (U+202A to U+202E, U+2066 to U+2069) are ignored, so a paragraph is one level run at its own level.
// Everything else of the algorithm is here: P2, P3, W1 to W7, N0 to N2 (with paired brackets), I1, I2, L1 to L4.

enum class Direction : uint8_t {
    Auto,          // from the first strong character (P2, P3), and the fallback when there is none
    LeftToRight,
    RightToLeft,
};

struct Levels {
    std::vector<uint8_t> level;   // one for each code point of the paragraph
    uint8_t base{0};              // the paragraph's: 0 left to right, 1 right to left
};

// The embedding levels of ONE paragraph (no line breaks in it), its separators already at its own level (L1). `hyphenJoinsNumbers`: a hyphen between two numbers of the same kind stays with them, so "1-2" reads
// "1-2" after Arabic letters too (where the algorithm would show "2-1"); Magic Portals' rule, off unless a game asks.
Levels ResolveLevels(std::u32string_view paragraph, Direction direction, Direction fallback = Direction::LeftToRight, bool hyphenJoinsNumbers = false);

// One line of that paragraph as it is drawn, left to right: `levels` are the paragraph's for these code points. Trailing white space takes the paragraph's level (L1),
// the runs are reversed (L2), a mark stays after its letter (L3), brackets face the other way in right-to-left text (L4), and the characters that only direct the
// others (the marks of direction, ZWJ, ZWNJ, ZWSP, BOM) are dropped. `order`, when asked for, gets the index in `line` of each code point of the result.
std::u32string ReorderLine(std::u32string_view line, const uint8_t* levels, uint8_t base, std::vector<uint32_t>* order = nullptr);

// Whether anything here needs the joining or the reorder: a right-to-left letter or an Arabic number (or a mark of right-to-left direction).
bool HasRightToLeft(std::u32string_view text);

struct VisualOptions {
    Direction direction{Direction::Auto};
    Direction fallback{Direction::LeftToRight};
    bool hyphenJoinsNumbers{false};
    GlyphTest hasGlyph;
};

// The whole of it for a text that is not wrapped: joined, levelled and reordered, paragraph by paragraph ('\n' parts them).
std::u32string Visual(std::u32string_view logical, const VisualOptions& options = {});

} // namespace Supersonic::TextShaping
