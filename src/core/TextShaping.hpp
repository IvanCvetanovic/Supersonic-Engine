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

namespace Supersonic::TextShaping {

inline constexpr char32_t kReplacement = 0xFFFD;

// UTF-8 to code points. A byte that is not part of a well-formed sequence (a stray continuation, an overlong form, a surrogate, a value past U+10FFFF, a sequence cut
// short) is one U+FFFD, and reading goes on at the next byte.
std::u32string DecodeUtf8(std::string_view utf8);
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

// Asks a font whether it has a glyph for a code point. An empty one has every glyph.
using GlyphTest = std::function<bool(char32_t)>;

// Arabic letters in their joining forms (the presentation forms), and lam followed by an alef as one ligature, in LOGICAL order. A form `hasGlyph` refuses leaves the
// letter as it was written (and a lam and an alef apart). Harakat are transparent, a lam and an alef with marks between them ligate and the marks follow the ligature.
// Presentation forms already in the text are left as they are and join to nothing.
std::u32string ShapeArabic(std::u32string_view logical, const GlyphTest& hasGlyph = {});

} // namespace Supersonic::TextShaping
