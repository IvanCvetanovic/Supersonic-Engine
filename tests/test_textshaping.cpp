// Tests for what happens to a label's characters (HU5, core/TextShaping.hpp): UTF-8, Arabic joining and the bidirectional order.
//
// The expectations written by hand are read from the Unicode rules. The second oracle is libfribidi, loaded at run time where a machine has it (libfribidi.so.0) and
// NEVER linked: it is compared over every code point for the character tables and over seeded random strings for the shaping and the order. Without it those cases are
// NOT CHECKED and the suite ends Skipped. What the two disagree about on purpose is named where it is left out.

#include "TestHarness.hpp"

#include "core/TextShaping.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <map>
#include <random>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <dlfcn.h>
#endif

using namespace Supersonic;
using namespace Supersonic::TextShaping;

namespace {

#include "TextAssigned.inc"

// Unicode 14, which libfribidi 1.0.13 is made from, did not yet assign these; 15.0 and 15.1 did.
const std::vector<std::pair<char32_t, char32_t>> kAddedSinceUnicode14 = {
    {0x0ECE, 0x0ECE}, {0x10EFD, 0x10EFF}, {0x11241, 0x11241}, {0x11F00, 0x11F5F}, {0x13439, 0x13455}, {0x1E030, 0x1E08F}, {0x1E4D0, 0x1E4FF},
    {0x2FFC, 0x2FFF}, {0x31EF, 0x31EF}, {0x1F6DC, 0x1F6DC}, {0x1F774, 0x1F77F}, {0x1F7D9, 0x1F7D9}, {0x1FA75, 0x1FA77}, {0x1FA87, 0x1FA88},
    {0x1FAAD, 0x1FAAF}, {0x1FABB, 0x1FABF}, {0x1FACE, 0x1FACF}, {0x1FADA, 0x1FADB}, {0x1FAE8, 0x1FAE8}, {0x1FAF7, 0x1FAF8}, {0x2B739, 0x2B739},
    {0x2EBF0, 0x2EE5F}, {0x31350, 0x323AF},
};

// The helpers for the comparisons with FriBidi, which are made where the library is loaded, not on Windows: there they would be unused (MSVC C4505).
#if !defined(_WIN32)
// The code points both Unicode 15.1 and an older library assign.
bool comparable(char32_t c) {
    bool assigned = false;
    for (const auto& range : kAssigned) {
        if (c >= range[0] && c <= range[1]) {
            assigned = true;
            break;
        }
    }
    if (!assigned) return false;
    for (const auto& [from, to] : kAddedSinceUnicode14) {
        if (c >= from && c <= to) return false;
    }
    return true;
}

// Unicode 16.0 gave another bidi class to six code points that 15.1 already had, and the engine's tables are 15.1. Against a library made from 16 or newer these six are
// held to the two values written here, not to each other: the engine must still say 15.1's and the library 16's. Nothing else of what is compared changed (no mirror
// partner and no paired bracket; U+1171E's joining type changed too, outside the blocks compared below).
struct ChangedClass { char32_t code; BidiClass ours; BidiClass theirs; };
constexpr ChangedClass kClassChangedInUnicode16[] = {
    {0x1171E, BidiClass::NSM, BidiClass::L},   // Ahom medial ra: a mark in 15.1, a spacing one since
    {0x1D6C1, BidiClass::L, BidiClass::ON},    // the five mathematical nablas: bold,
    {0x1D6FB, BidiClass::L, BidiClass::ON},    // italic,
    {0x1D735, BidiClass::L, BidiClass::ON},    // bold italic,
    {0x1D76F, BidiClass::L, BidiClass::ON},    // sans-serif bold
    {0x1D7A9, BidiClass::L, BidiClass::ON},    // and sans-serif bold italic
};
#endif

std::string hex(const std::u32string& text) {
    std::string out;
    for (const char32_t c : text) {
        char buffer[16];
        std::snprintf(buffer, sizeof buffer, "%04X ", static_cast<unsigned>(c));
        out += buffer;
    }
    return out;
}

void checkShaped(const std::u32string& in, const std::u32string& want, const char* what, const GlyphTest& glyphs = {}) {
    const std::u32string got = ShapeArabic(in, glyphs);
    CHECK_MSG(got == want, std::string(what) + ": " + hex(in) + "gives " + hex(got) + "and not " + hex(want));
}

#if !defined(_WIN32)
bool isMark(char32_t c) { return JoiningTypeOf(c) == JoiningType::T; }

// The parts of FriBidi's interface the oracle uses, declared here: the library is loaded, never linked, and its headers are not needed.
struct FriBidi {
    using BidiTypes = void (*)(const uint32_t*, int, uint32_t*);
    using Mirror = int (*)(uint32_t, uint32_t*);
    using Bracket = uint32_t (*)(uint32_t);
    using JoiningTypes = void (*)(const uint32_t*, int, uint8_t*);
    using JoinArabic = void (*)(const uint32_t*, int, const signed char*, uint8_t*);
    using Shape = void (*)(uint32_t, const signed char*, int, uint8_t*, uint32_t*);
    using BracketTypes = void (*)(const uint32_t*, int, const uint32_t*, uint32_t*);
    using Embedding = signed char (*)(const uint32_t*, const uint32_t*, int, uint32_t*, signed char*);
    using Reorder = signed char (*)(uint32_t, const uint32_t*, int, int, uint32_t, signed char*, uint32_t*, int*);

    void* handle{nullptr};
    BidiTypes bidiTypes{nullptr};
    Mirror mirrorChar{nullptr};
    Bracket bracket{nullptr};
    JoiningTypes joiningTypes{nullptr};
    JoinArabic joinArabic{nullptr};
    Shape shape{nullptr};
    BracketTypes bracketTypes{nullptr};
    Embedding embedding{nullptr};
    Reorder reorder{nullptr};
    int unicode{0};   // the major version of the Unicode data the library was made from, 0 if it does not say

    bool load() {
        handle = dlopen("libfribidi.so.0", RTLD_NOW);
        if (handle == nullptr) return false;
        bidiTypes = reinterpret_cast<BidiTypes>(dlsym(handle, "fribidi_get_bidi_types"));
        mirrorChar = reinterpret_cast<Mirror>(dlsym(handle, "fribidi_get_mirror_char"));
        bracket = reinterpret_cast<Bracket>(dlsym(handle, "fribidi_get_bracket"));
        joiningTypes = reinterpret_cast<JoiningTypes>(dlsym(handle, "fribidi_get_joining_types"));
        joinArabic = reinterpret_cast<JoinArabic>(dlsym(handle, "fribidi_join_arabic"));
        shape = reinterpret_cast<Shape>(dlsym(handle, "fribidi_shape"));
        bracketTypes = reinterpret_cast<BracketTypes>(dlsym(handle, "fribidi_get_bracket_types"));
        embedding = reinterpret_cast<Embedding>(dlsym(handle, "fribidi_get_par_embedding_levels_ex"));
        reorder = reinterpret_cast<Reorder>(dlsym(handle, "fribidi_reorder_line"));
        const auto* version = reinterpret_cast<const char* const*>(dlsym(handle, "fribidi_unicode_version"));   // a variable, "16.0.0", not a function
        if (version != nullptr && *version != nullptr) unicode = std::atoi(*version);
        return bidiTypes && mirrorChar && bracket && joiningTypes && joinArabic && shape && bracketTypes && embedding && reorder;
    }

    uint32_t typeOf(char32_t c) const {
        const uint32_t code = c;
        uint32_t type = 0;
        bidiTypes(&code, 1, &type);
        return type;
    }
    uint8_t joiningOf(char32_t c) const {
        const uint32_t code = c;
        uint8_t type = 0;
        joiningTypes(&code, 1, &type);
        return type;
    }

    // FriBidi's shaping of a right-to-left run: presentation forms and lam-alef ligatures, the U+FEFF it puts where a ligature swallowed a letter taken out.
    std::u32string shaped(const std::u32string& text) const {
        const int n = static_cast<int>(text.size());
        std::vector<uint32_t> codes(text.begin(), text.end());
        std::vector<uint32_t> types(text.size());
        std::vector<uint8_t> properties(text.size());
        const std::vector<signed char> levels(text.size(), 1);
        bidiTypes(codes.data(), n, types.data());
        joiningTypes(codes.data(), n, properties.data());
        joinArabic(types.data(), n, levels.data(), properties.data());
        shape(0x100u | 0x200u, levels.data(), n, properties.data(), codes.data());   // FRIBIDI_FLAG_SHAPE_ARAB_PRES | _ARAB_LIGA
        std::u32string out;
        for (const uint32_t c : codes) {
            if (c != 0xFEFF) out.push_back(c);
        }
        return out;
    }

    // FriBidi's levels (before L1) and its visual line (mirrored, marks after their letters), for a paragraph direction of 0x40 (from the text), 0x110 (left to right)
    // or 0x111 (right to left). The paragraph's level comes back in `base`.
    struct Ordered {
        std::vector<uint8_t> levels;
        std::u32string visual;
        uint8_t base{0};
    };
    Ordered ordered(const std::u32string& text, uint32_t direction) const {
        const int n = static_cast<int>(text.size());
        std::vector<uint32_t> codes(text.begin(), text.end());
        std::vector<uint32_t> types(text.size()), brackets(text.size());
        std::vector<signed char> levels(text.size(), 0);
        std::vector<uint8_t> properties(text.size(), 0);
        bidiTypes(codes.data(), n, types.data());
        bracketTypes(codes.data(), n, types.data(), brackets.data());
        uint32_t resolved = direction;
        embedding(types.data(), brackets.data(), n, &resolved, levels.data());
        Ordered out;
        out.base = resolved == 0x111 ? 1 : 0;
        out.levels.assign(levels.begin(), levels.end());
        shape(0x1u, levels.data(), n, properties.data(), codes.data());   // FRIBIDI_FLAG_SHAPE_MIRRORING
        reorder(0x2u, types.data(), n, 0, resolved, levels.data(), codes.data(), nullptr);   // FRIBIDI_FLAG_REORDER_NSM
        out.visual.assign(codes.begin(), codes.end());
        return out;
    }
};

const FriBidi* fribidi() {
    static FriBidi library;
    static const bool loaded = library.load();
    return loaded ? &library : nullptr;
}
#endif

#if !defined(_WIN32)
// A lam, then marks, then an alef: the one place the engine shapes differently on purpose (it ligates, as Unicode requires; FriBidi does not).
bool hasMarkedLamAlef(const std::u32string& text) {
    for (size_t i = 0; i + 2 < text.size(); ++i) {
        if (text[i] != 0x0644 || !isMark(text[i + 1])) continue;
        size_t j = i + 1;
        while (j < text.size() && isMark(text[j])) ++j;
        if (j < text.size() && (text[j] == 0x0622 || text[j] == 0x0623 || text[j] == 0x0625 || text[j] == 0x0627)) return true;
    }
    return false;
}
#endif

const std::vector<char32_t> kShapingAlphabet = {0x0621, 0x0622, 0x0623, 0x0625, 0x0627, 0x0628, 0x0629, 0x062A, 0x062F, 0x0631, 0x0633, 0x0640, 0x0644, 0x0645,
                                                0x0646, 0x0647, 0x0648, 0x0649, 0x064A, 0x067E, 0x0688, 0x06A9, 0x06AF, 0x06BA, 0x06C1, 0x06CC, 0x06D2, 0x06D5,
                                                0x064B, 0x064E, 0x0651, 0x0670, 0x200C, 0x200D, 0x0020, 'a', '1', 0x0660};

#if !defined(_WIN32)
std::u32string randomString(std::mt19937& rng, const std::vector<char32_t>& alphabet, size_t longest) {
    std::u32string out;
    const size_t length = 1 + rng() % longest;
    for (size_t i = 0; i < length; ++i) out.push_back(alphabet[rng() % alphabet.size()]);
    return out;
}
#endif

} // namespace

// --- UTF-8 -------------------------------------------------------------------------------------------------------------------------------------------------

static void testUtf8ReadsAndWritesAndMarksWhatIsNotUtf8() {
    const std::u32string good = DecodeUtf8("a\xC3\xA9\xE6\x97\xA5\xF0\x9F\x98\x80");
    CHECK_MSG((good == std::u32string{'a', 0x00E9, 0x65E5, 0x1F600}), "one, two, three and four byte forms: " + hex(good));
    CHECK_MSG(EncodeUtf8(good) == "a\xC3\xA9\xE6\x97\xA5\xF0\x9F\x98\x80", "and back");
    CHECK_MSG(DecodeUtf8("").empty(), "nothing is nothing");
    struct Bad { const char* bytes; std::u32string want; const char* what; };
    const std::vector<Bad> bad = {
        {"\x80", {0xFFFD}, "a stray continuation"},
        {"\xC0\xAF", {0xFFFD, 0xFFFD}, "an overlong slash"},
        {"\xE0\x80\xAF", {0xFFFD, 0xFFFD, 0xFFFD}, "an overlong slash of three bytes"},
        {"\xED\xA0\x80", {0xFFFD, 0xFFFD, 0xFFFD}, "a surrogate"},
        {"\xF4\x90\x80\x80", {0xFFFD, 0xFFFD, 0xFFFD, 0xFFFD}, "past U+10FFFF"},
        {"a\xE6\x97" "b", {'a', 0xFFFD, 0xFFFD, 'b'}, "a sequence cut short"},
        {"\xE6\x97", {0xFFFD, 0xFFFD}, "cut short at the end"},
        {"\xFF" "z", {0xFFFD, 'z'}, "a byte no sequence starts with"},
    };
    for (const Bad& entry : bad) {
        const std::u32string got = DecodeUtf8(entry.bytes);
        CHECK_MSG(got == entry.want, std::string(entry.what) + " gives " + hex(got));
    }
    // Every code point but the surrogates goes out and comes back.
    int wrong = 0;
    for (char32_t c = 0; c < 0x110000; ++c) {
        if (c >= 0xD800 && c <= 0xDFFF) continue;
        std::string bytes;
        AppendUtf8(bytes, c);
        const std::u32string back = DecodeUtf8(bytes);
        if (back.size() != 1 || back[0] != c) ++wrong;
    }
    CHECK_MSG(wrong == 0, "every code point goes out and comes back: " + std::to_string(wrong) + " did not");
}

// --- Arabic joining ------------------------------------------------------------------------------------------------------------------------------------------

static void testTheJoiningTypes() {
    CHECK_MSG(JoiningTypeOf(0x0628) == JoiningType::D && JoiningTypeOf(0x067E) == JoiningType::D, "beh and peh join on both sides");
    CHECK_MSG(JoiningTypeOf(0x0627) == JoiningType::R && JoiningTypeOf(0x062F) == JoiningType::R && JoiningTypeOf(0x0648) == JoiningType::R, "alef, dal and waw join only to the letter before");
    CHECK_MSG(JoiningTypeOf(0x0621) == JoiningType::U && JoiningTypeOf('a') == JoiningType::U && JoiningTypeOf(0x0600) == JoiningType::U, "hamza, Latin and the number sign join to nothing");
    CHECK_MSG(JoiningTypeOf(0x0640) == JoiningType::C && JoiningTypeOf(0x200D) == JoiningType::C && JoiningTypeOf(0x200C) == JoiningType::U, "tatweel and ZWJ cause joining, ZWNJ does not");
    CHECK_MSG(JoiningTypeOf(0x064E) == JoiningType::T && JoiningTypeOf(0x0670) == JoiningType::T && JoiningTypeOf(0x200E) == JoiningType::T, "marks are looked past");
    CHECK_MSG(JoiningTypeOf(0xFE91) == JoiningType::U, "a form already shaped is left alone");
}

static void testLettersTakeTheirFormsByTheirNeighbours() {
    checkShaped(U"\u0628", U"\uFE8F", "alone is isolated");
    checkShaped(U"\u0628\u0628\u0628", U"\uFE91\uFE92\uFE90", "initial, medial, final");
    checkShaped(U"\u0628\u0627", U"\uFE91\uFE8E", "an alef takes the join before it");
    checkShaped(U"\u0627\u0628", U"\uFE8D\uFE8F", "and gives none after it");
    checkShaped(U"\u0628 \u0628", U"\uFE8F \uFE8F", "a space parts them");
    checkShaped(U"\u0640\u0628\u0640", U"\u0640\uFE92\u0640", "tatweel joins");
    checkShaped(U"\u200D\u0628\u200D", U"\u200D\uFE92\u200D", "ZWJ joins");
    checkShaped(U"\u0628\u200C\u0628", U"\uFE8F\u200C\uFE8F", "ZWNJ parts");
    checkShaped(U"\u0628\u064E\u0628", U"\uFE91\u064E\uFE90", "a haraka is transparent");
    checkShaped(U"\u0643\u0621\u0628", U"\uFED9\u0621\uFE8F", "a hamza parts");
    checkShaped(U"\u0628\u06BA\u0628", U"\uFE91\u06BA\uFE90", "a letter with no medial form is left, and still joins the next");
    checkShaped(U"\u067E\u0627", U"\uFB58\uFE8E", "Persian peh has its form too");
    checkShaped(U"abc 1", U"abc 1", "Latin is left");
    checkShaped(U"\uFE91\uFE90", U"\uFE91\uFE90", "forms already there are left");
    checkShaped(U"", U"", "and nothing is nothing");
}

static void testLamAndAlefAreOneLetter() {
    checkShaped(U"\u0644\u0627", U"\uFEFB", "lam alef alone");
    checkShaped(U"\u0628\u0644\u0627", U"\uFE91\uFEFC", "lam alef after a letter that joins");
    checkShaped(U"\u0644\u0622", U"\uFEF5", "with madda");
    checkShaped(U"\u0644\u0623", U"\uFEF7", "with hamza above");
    checkShaped(U"\u0644\u0625", U"\uFEF9", "with hamza below");
    checkShaped(U"\u0644\u0627\u0628", U"\uFEFB\uFE8F", "nothing joins after it");
    checkShaped(U"\u0644\u064E\u0627", U"\uFEFB\u064E", "a haraka between the two does not stop it, and follows");
    checkShaped(U"\u0644\u064E\u0651\u0627\u0628", U"\uFEFB\u064E\u0651\uFE8F", "nor do two");
    checkShaped(U"\u0644\u200C\u0627", U"\uFEDD\u200C\uFE8D", "ZWNJ does stop it");
}

static void testAFaceWithoutAFormKeepsTheLetter() {
    const GlyphTest none = [](char32_t) { return false; };
    checkShaped(U"\u0628\u0628\u0644\u0627", U"\u0628\u0628\u0644\u0627", "with no forms at all the letters stay as written", none);
    const GlyphTest noLigature = [](char32_t c) { return c != 0xFEFB; };
    checkShaped(U"\u0644\u0627", U"\uFEDF\uFE8E", "with no ligature the two are shaped apart", noLigature);
    const GlyphTest noMedial = [](char32_t c) { return c != 0xFE92; };
    checkShaped(U"\u0628\u0628\u0628", U"\uFE91\u0628\uFE90", "a missing form leaves only that letter", noMedial);
    // CONTROL: with every glyph the same text is shaped, so the refusals above are what kept the letters.
    CHECK_MSG(ShapeArabic(U"\u0628\u0628\u0644\u0627", [](char32_t) { return true; }) != U"\u0628\u0628\u0644\u0627", "and with every glyph it is shaped");
}

// --- the order -------------------------------------------------------------------------------------------------------------------------------------------------

namespace {

std::u32string visualOf(const std::u32string& text, Direction direction = Direction::Auto, bool hyphen = false) {
    VisualOptions options;
    options.direction = direction;
    options.hyphenJoinsNumbers = hyphen;
    return Visual(text, options);
}

void checkVisual(const std::u32string& in, const std::u32string& want, const char* what, Direction direction = Direction::Auto, bool hyphen = false) {
    const std::u32string got = visualOf(in, direction, hyphen);
    CHECK_MSG(got == want, std::string(what) + ": " + hex(in) + "gives " + hex(got) + "and not " + hex(want));
}

} // namespace

static void testRightToLeftRunsReadFromTheRight() {
    checkVisual(U"abc def", U"abc def", "Latin stays");
    checkVisual(U"\u05D0\u05D1\u05D2", U"\u05D2\u05D1\u05D0", "Hebrew turns round");
    checkVisual(U"\u05D0 abc \u05D1", U"\u05D1 abc \u05D0", "Latin inside it stays the right way");
    checkVisual(U"abc \u05D0\u05D1 def", U"abc \u05D1\u05D0 def", "and Hebrew inside Latin turns alone");
    checkVisual(U"\u0628 123", U"123 \uFE8F", "numbers after Arabic keep their own order");
    checkVisual(U"\u05D0(\u05D1)", U"(\u05D1)\u05D0", "brackets face the way they are read");
    checkVisual(U"abc (\u05D0)", U"abc (\u05D0)", "a bracket pair of a left-to-right paragraph keeps facing right");
    checkVisual(U"\u05D0\u0300\u05D1", U"\u05D1\u05D0\u0300", "a mark stays after its letter");
    checkVisual(U"abc!", U"!abc", "a paragraph forced right to left puts the mark at the left", Direction::RightToLeft);
    checkVisual(U"abc \u05D0 ", U"abc \u05D0 ", "a trailing space stays at the paragraph's end");
    checkVisual(U"\u0644\u0627 abc", U"abc \uFEFB", "joined, then reordered");
    checkVisual(U"abc\n\u05D0\u05D1\ndef", U"abc\n\u05D1\u05D0\ndef", "each paragraph on its own");
    checkVisual(U"\u05D0\u0300\u0300", U"\u05D0\u0300\u0300", "two marks stay after their letter in their order");
    checkVisual(U"\u0300\u064E", U"\u0300\u064E", "marks with no letter keep their order too", Direction::RightToLeft);
    CHECK_MSG((ResolveLevels(U"\u05D0]\u064E(1)", Direction::LeftToRight).level == std::vector<uint8_t>{1, 1, 1, 1, 2, 1}),
              "a stray closing bracket, with a mark on it, does not part a pair: both brackets after it take the direction of what is before and inside");
    CHECK_MSG((ResolveLevels(U"\u05D0(1!\u064E)", Direction::LeftToRight).level == std::vector<uint8_t>{1, 1, 2, 1, 1, 1}),
              "a mark before a closing bracket leaves it a bracket");
    checkVisual(U"\u202Bab\u202C\u200E", U"ab", "the characters that direct are not drawn, and embeddings are ignored");
    checkVisual(U"\u0628\u200C\u0628", U"\uFE8F\uFE8F", "nor is a ZWNJ, once it has parted them");

    CHECK_MSG(ResolveLevels(U"123", Direction::Auto, Direction::RightToLeft).base == 1, "with nothing strong the fallback decides");
    CHECK_MSG(ResolveLevels(U"a123", Direction::Auto, Direction::RightToLeft).base == 0, "and with a letter it does not");
    CHECK_MSG(ResolveLevels(U"\u05D0 a", Direction::Auto).base == 1 && ResolveLevels(U"a \u05D0", Direction::Auto).base == 0, "the first strong letter decides");

    CHECK_MSG(!HasRightToLeft(U"abc 123 \u65E5") && !HasRightToLeft(U""), "Latin and Japanese have nothing to reorder");
    CHECK_MSG(HasRightToLeft(U"a\u05D0") && HasRightToLeft(U"\u0628") && HasRightToLeft(U"\u0661") && HasRightToLeft(U"\uFE91") && HasRightToLeft(U"a\u200F"),
              "Hebrew, Arabic, an Arabic-Indic digit, a presentation form and a right-to-left mark do");
}

static void testTheHyphenBetweenNumbers() {
    // Arabic letters make the numbers after them Arabic numbers, and the algorithm then reads "1-2" the other way round.
    checkVisual(U"\u0628 1-2", U"2-1 \uFE8F", "the algorithm's own order");
    checkVisual(U"\u0628 1-2", U"1-2 \uFE8F", "the option keeps a level number", Direction::Auto, true);
    checkVisual(U"\u0628 1\u20102", U"1\u20102 \uFE8F", "with a true hyphen too", Direction::Auto, true);
    checkVisual(U"\u05D0 1-2", U"1-2 \u05D0", "after Hebrew the numbers are European and it was already kept");
    checkVisual(U"\u0628 1 - 2", U"2 - 1 \uFE8F", "the option keeps only a hyphen between the two numbers, not one with spaces", Direction::Auto, true);
}

// --- against FriBidi -------------------------------------------------------------------------------------------------------------------------------------------

static void testTheTablesAgreeWithFriBidi() {
#if !defined(_WIN32)
    const FriBidi* library = fribidi();
    if (library == nullptr) {
        ::test::notChecked("libfribidi is not here: the character tables were not compared with it");
        return;
    }
    // FriBidi's bidi types are bit masks; which is which is read off characters whose class is certain.
    const std::vector<std::pair<char32_t, BidiClass>> samples = {
        {'A', BidiClass::L}, {0x05D0, BidiClass::R}, {0x0627, BidiClass::AL}, {'0', BidiClass::EN}, {'+', BidiClass::ES}, {'$', BidiClass::ET},
        {0x0660, BidiClass::AN}, {',', BidiClass::CS}, {0x0300, BidiClass::NSM}, {0x00AD, BidiClass::BN}, {0x000A, BidiClass::B}, {0x0009, BidiClass::S},
        {' ', BidiClass::WS}, {'!', BidiClass::ON}, {0x202A, BidiClass::LRE}, {0x202D, BidiClass::LRO}, {0x202B, BidiClass::RLE}, {0x202E, BidiClass::RLO},
        {0x202C, BidiClass::PDF}, {0x2066, BidiClass::LRI}, {0x2067, BidiClass::RLI}, {0x2068, BidiClass::FSI}, {0x2069, BidiClass::PDI},
    };
    std::map<uint32_t, BidiClass> byType;
    for (const auto& [code, cls] : samples) byType[library->typeOf(code)] = cls;
    CHECK_MSG(byType.size() == samples.size(), "each class has a type of its own in the library");

    // Only assigned code points (the older library and 15.1 give an unassigned one different defaults), and none that 15.0 or 15.1 added.
    int classes = 0, mirrors = 0, brackets = 0, asLeftToRight = 0, compared = 0, heldToUnicode15 = 0;
    std::string first;
    for (char32_t c = 0; c < 0x110000; ++c) {
        if (!comparable(c)) continue;
        ++compared;
        const auto found = byType.find(library->typeOf(c));
        const BidiClass theirs = found == byType.end() ? BidiClass::ON : found->second;
        if (theirs != BidiClass::L) ++asLeftToRight;   // the control: what a table of nothing but L would differ by
        BidiClass want = theirs;
        if (library->unicode >= 16) {
            for (const ChangedClass& changed : kClassChangedInUnicode16) {
                if (changed.code == c && changed.theirs == theirs) {
                    want = changed.ours;
                    ++heldToUnicode15;
                }
            }
        }
        if (BidiClassOf(c) != want) {
            ++classes;
            if (first.empty()) first = "class of " + hex(std::u32string{c});
        }
        uint32_t partner = c;
        library->mirrorChar(c, &partner);
        if (MirrorOf(c) != partner) {
            ++mirrors;
            if (first.empty()) first = "mirror of " + hex(std::u32string{c});
        }
        const uint32_t bracket = library->bracket(c);
        const bool opening = (bracket & 0x80000000u) != 0;
        const bool closing = bracket != 0 && !opening;
        // The library's id of a pair is the canonical or compatibility form of its opening one: ours must be the one it gives our partner.
        if ((ClosingBracketOf(c) != 0) != opening || (OpeningBracketOf(c) != 0) != closing ||
            (closing && (library->bracket(OpeningBracketOf(c)) & ~0x80000000u) != bracket)) {
            ++brackets;
            if (first.empty()) first = "bracket " + hex(std::u32string{c});
        }
    }
    CHECK_MSG(classes == 0, "the bidi classes differ at " + std::to_string(classes) + " code points, first " + first);
    CHECK_MSG(mirrors == 0, "the mirrors differ at " + std::to_string(mirrors) + " code points, first " + first);
    CHECK_MSG(brackets == 0, "the brackets differ at " + std::to_string(brackets) + " code points, first " + first);
    CHECK_MSG(compared > 100000, "most of Unicode is compared: " + std::to_string(compared));
    CHECK_MSG(asLeftToRight > 3000, "CONTROL: the comparison sees a table of nothing but L as different (" + std::to_string(asLeftToRight) + " code points)");
    std::printf("  FriBidi is made from Unicode %d: %d bidi classes are held to the 15.1 values written in this file\n", library->unicode, heldToUnicode15);
    CHECK_MSG(heldToUnicode15 == (library->unicode >= 16 ? static_cast<int>(std::size(kClassChangedInUnicode16)) : 0),
              "every class listed as changed in Unicode 16 is one the library really has changed: " + std::to_string(heldToUnicode15));

    // The joining types of the Arabic blocks, and of the characters that control joining.
    std::map<uint8_t, JoiningType> byJoining = {{library->joiningOf(0x0628), JoiningType::D}, {library->joiningOf(0x0627), JoiningType::R},
                                                {library->joiningOf(0x0621), JoiningType::U}, {library->joiningOf(0x0640), JoiningType::C},
                                                {library->joiningOf(0x064E), JoiningType::T}};
    CHECK_MSG(byJoining.size() == 5, "five joining types with their own codes");
    std::vector<char32_t> arabic = {0x200C, 0x200D};
    for (const auto& [from, to] : {std::pair<char32_t, char32_t>{0x0600, 0x06FF}, {0x0750, 0x077F}, {0x0870, 0x08FF}}) {
        for (char32_t c = from; c <= to; ++c) arabic.push_back(c);
    }
    int joins = 0, asNothing = 0;
    for (const char32_t c : arabic) {
        const uint8_t type = library->joiningOf(c);
        const auto found = byJoining.find(type);
        const JoiningType theirs = found == byJoining.end() ? JoiningType::U : found->second;
        if (comparable(c) && theirs != JoiningType::U) ++asNothing;
        if (comparable(c) && JoiningTypeOf(c) != theirs) {
            ++joins;
            if (first.empty()) first = "joining of " + hex(std::u32string{c});
        }
    }
    CHECK_MSG(joins == 0, "the joining types differ at " + std::to_string(joins) + " code points, first " + first);
    CHECK_MSG(asNothing > 200, "CONTROL: a table that joins nothing would differ at " + std::to_string(asNothing) + " code points");
#else
    ::test::notChecked("no dlopen on this platform: the character tables were not compared with libfribidi");
#endif
}

static void testShapingAgreesWithFriBidiOnRandomText() {
#if !defined(_WIN32)
    const FriBidi* library = fribidi();
    if (library == nullptr) {
        ::test::notChecked("libfribidi is not here: the shaping was not compared with it");
        return;
    }
    std::mt19937 rng(0x48553521u);
    int compared = 0, different = 0, ligaturesRefusedDiffer = 0;
    std::string first;
    const GlyphTest noLigatures = [](char32_t c) { return !(c >= 0xFEF5 && c <= 0xFEFC); };
    for (int i = 0; i < 20000; ++i) {
        const std::u32string text = randomString(rng, kShapingAlphabet, 10);
        if (hasMarkedLamAlef(text)) continue;
        ++compared;
        const std::u32string theirs = library->shaped(text);
        const std::u32string ours = ShapeArabic(text);
        if (ours != theirs) {
            ++different;
            if (first.empty()) first = hex(text) + "gives " + hex(ours) + "and FriBidi " + hex(theirs);
        }
        if (ShapeArabic(text, noLigatures) != theirs) ++ligaturesRefusedDiffer;
    }
    CHECK_MSG(compared > 15000, "most of the random strings are comparable: " + std::to_string(compared));
    CHECK_MSG(different == 0, std::to_string(different) + " of " + std::to_string(compared) + " strings are shaped differently, first " + first);
    CHECK_MSG(ligaturesRefusedDiffer > 100, "CONTROL: a shaping that does not ligate is seen as different (" + std::to_string(ligaturesRefusedDiffer) + " strings)");
#else
    ::test::notChecked("no dlopen on this platform: the shaping was not compared with libfribidi");
#endif
}

// What the engine does not draw and FriBidi keeps in its visual string.
std::u32string withoutDirecting(const std::u32string& text) {
    std::u32string out;
    for (const char32_t c : text) {
        const bool directing = c == 0x061C || (c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) || (c >= 0x2060 && c <= 0x2069) || c == 0xFEFF;
        if (!directing) out.push_back(c);
    }
    return out;
}

// A mark written after a character that is not drawn: FriBidi moves the mark as if that character were its letter, the engine as if it were not there.
bool hasMarkOnADirectingCharacter(const std::u32string& text) {
    for (size_t i = 1; i < text.size(); ++i) {
        if (BidiClassOf(text[i]) == BidiClass::NSM && withoutDirecting(std::u32string{text[i - 1]}).empty()) return true;
    }
    return false;
}

// A mark on a neutral character with a bracket right after it. FriBidi 1.0.13 then loses the bracket (the pair's two brackets come out at different levels, which N0
// never does), so such strings are not compared; the engine's own expectation is written out by hand above.
bool hasBracketAfterAMarkOnANeutral(const std::u32string& text) {
    bool markOnNeutral = false;
    BidiClass base = BidiClass::L;
    for (const char32_t c : text) {
        const BidiClass cls = BidiClassOf(c);
        if (cls == BidiClass::NSM) {
            markOnNeutral = markOnNeutral || base == BidiClass::ON;
            continue;
        }
        if (markOnNeutral && (ClosingBracketOf(c) != 0 || OpeningBracketOf(c) != 0)) return true;
        markOnNeutral = false;
        base = cls;
    }
    return false;
}

static void testTheOrderAgreesWithFriBidiOnRandomText() {
#if !defined(_WIN32)
    const FriBidi* library = fribidi();
    if (library == nullptr) {
        ::test::notChecked("libfribidi is not here: the order was not compared with it");
        return;
    }
    // No explicit embeddings or isolates: the engine ignores them on purpose.
    const std::vector<char32_t> alphabet = {'a', 'b', 'Z', 0x05D0, 0x05D1, 0x0627, 0x0628, '1', '2', 0x0660, 0x06F1, '+', '-', 0x2010, '$', ',', '.', ':', '/', '!', ' ', ' ', ' ',
                                            '(', ')', '[', ']', '<', '>', 0x00AB, 0x00BB, 0x3008, 0x3009, 0x2329, 0x232A, 0x0300, 0x064E, 0x200E, 0x200F, 0x061C, 0x0009};
    std::mt19937 rng(0x0B1D1u);
    int compared = 0, levelsDiffer = 0, baseDiffer = 0, visualDiffer = 0, backwardsDiffer = 0;
    std::string first, firstLevel;
    for (int i = 0; i < 30000; ++i) {
        const std::u32string text = randomString(rng, alphabet, 12);
        if (hasMarkOnADirectingCharacter(text) || hasBracketAfterAMarkOnANeutral(text)) continue;
        const uint32_t direction = i % 3 == 0 ? 0x110u : (i % 3 == 1 ? 0x111u : 0x40u);
        const Direction ours = direction == 0x110u ? Direction::LeftToRight : (direction == 0x111u ? Direction::RightToLeft : Direction::Auto);
        if (ours == Direction::Auto) {
            // FriBidi's fallback for a text with nothing strong is its own; only strong texts are compared from the text.
            bool strong = false;
            for (const char32_t c : text) {
                const BidiClass cls = BidiClassOf(c);
                strong = strong || cls == BidiClass::L || cls == BidiClass::R || cls == BidiClass::AL;
            }
            if (!strong) continue;
        }
        ++compared;
        const FriBidi::Ordered theirs = library->ordered(text, direction);
        const Levels levels = ResolveLevels(text, ours);
        if (levels.base != theirs.base) ++baseDiffer;
        for (size_t k = 0; k < text.size(); ++k) {
            if (BidiClassOf(text[k]) == BidiClass::BN) continue;
            if (levels.level[k] != theirs.levels[k]) {
                ++levelsDiffer;
                if (firstLevel.empty()) firstLevel = hex(text) + "at " + std::to_string(k) + " level " + std::to_string(levels.level[k]) + " not " + std::to_string(theirs.levels[k]) +
                                                    " in a paragraph of level " + std::to_string(levels.base);
                break;
            }
        }
        const std::u32string visual = ReorderLine(text, levels.level.data(), levels.base);
        if (visual != withoutDirecting(theirs.visual)) {
            ++visualDiffer;
            if (first.empty()) first = hex(text) + "drawn " + hex(visual) + "and FriBidi " + hex(withoutDirecting(theirs.visual));
        }
        const std::u32string backwards(visual.rbegin(), visual.rend());
        if (backwards != withoutDirecting(theirs.visual)) ++backwardsDiffer;
    }
    CHECK_MSG(compared > 20000, "most of the random strings are comparable: " + std::to_string(compared));
    CHECK_MSG(baseDiffer == 0, std::to_string(baseDiffer) + " paragraphs have another level");
    CHECK_MSG(levelsDiffer == 0, std::to_string(levelsDiffer) + " strings have other levels, first " + firstLevel);
    CHECK_MSG(visualDiffer == 0, std::to_string(visualDiffer) + " strings are drawn in another order, first " + first);
    CHECK_MSG(backwardsDiffer > 5000, "CONTROL: a line drawn backwards is seen as different (" + std::to_string(backwardsDiffer) + " strings)");
#else
    ::test::notChecked("no dlopen on this platform: the order was not compared with libfribidi");
#endif
}

static void runTests() {
    testUtf8ReadsAndWritesAndMarksWhatIsNotUtf8();
    testRightToLeftRunsReadFromTheRight();
    testTheHyphenBetweenNumbers();
    testTheJoiningTypes();
    testLettersTakeTheirFormsByTheirNeighbours();
    testLamAndAlefAreOneLetter();
    testAFaceWithoutAFormKeepsTheLetter();
    testTheTablesAgreeWithFriBidi();
    testShapingAgreesWithFriBidiOnRandomText();
    testTheOrderAgreesWithFriBidiOnRandomText();
}

TEST_MAIN("test_textshaping", 70)
