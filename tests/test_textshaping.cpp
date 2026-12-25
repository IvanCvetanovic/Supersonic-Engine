// Tests for what happens to a label's characters (HU5, core/TextShaping.hpp): UTF-8, Arabic joining and the bidirectional order.
//
// The expectations written by hand are read from the Unicode rules. The second oracle is libfribidi, loaded at run time where a machine has it (libfribidi.so.0) and
// NEVER linked: it is compared over every code point for the character tables and over seeded random strings for the shaping and the order. Without it those cases are
// NOT CHECKED and the suite ends Skipped. What the two disagree about on purpose is named where it is left out.

#include "TestHarness.hpp"

#include "core/TextShaping.hpp"

#include <algorithm>
#include <cstdio>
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

bool isMark(char32_t c) { return JoiningTypeOf(c) == JoiningType::T; }

#if !defined(_WIN32)
// The parts of FriBidi's interface the oracle uses, declared here: the library is loaded, never linked, and its headers are not needed.
struct FriBidi {
    using BidiTypes = void (*)(const uint32_t*, int, uint32_t*);
    using Mirror = int (*)(uint32_t, uint32_t*);
    using Bracket = uint32_t (*)(uint32_t);
    using JoiningTypes = void (*)(const uint32_t*, int, uint8_t*);
    using JoinArabic = void (*)(const uint32_t*, int, const signed char*, uint8_t*);
    using Shape = void (*)(uint32_t, const signed char*, int, uint8_t*, uint32_t*);

    void* handle{nullptr};
    BidiTypes bidiTypes{nullptr};
    Mirror mirrorChar{nullptr};
    Bracket bracket{nullptr};
    JoiningTypes joiningTypes{nullptr};
    JoinArabic joinArabic{nullptr};
    Shape shape{nullptr};

    bool load() {
        handle = dlopen("libfribidi.so.0", RTLD_NOW);
        if (handle == nullptr) return false;
        bidiTypes = reinterpret_cast<BidiTypes>(dlsym(handle, "fribidi_get_bidi_types"));
        mirrorChar = reinterpret_cast<Mirror>(dlsym(handle, "fribidi_get_mirror_char"));
        bracket = reinterpret_cast<Bracket>(dlsym(handle, "fribidi_get_bracket"));
        joiningTypes = reinterpret_cast<JoiningTypes>(dlsym(handle, "fribidi_get_joining_types"));
        joinArabic = reinterpret_cast<JoinArabic>(dlsym(handle, "fribidi_join_arabic"));
        shape = reinterpret_cast<Shape>(dlsym(handle, "fribidi_shape"));
        return bidiTypes && mirrorChar && bracket && joiningTypes && joinArabic && shape;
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
};

const FriBidi* fribidi() {
    static FriBidi library;
    static const bool loaded = library.load();
    return loaded ? &library : nullptr;
}
#endif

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

const std::vector<char32_t> kShapingAlphabet = {0x0621, 0x0622, 0x0623, 0x0625, 0x0627, 0x0628, 0x0629, 0x062A, 0x062F, 0x0631, 0x0633, 0x0640, 0x0644, 0x0645,
                                                0x0646, 0x0647, 0x0648, 0x0649, 0x064A, 0x067E, 0x0688, 0x06A9, 0x06AF, 0x06BA, 0x06C1, 0x06CC, 0x06D2, 0x06D5,
                                                0x064B, 0x064E, 0x0651, 0x0670, 0x200C, 0x200D, 0x0020, 'a', '1', 0x0660};

std::u32string randomString(std::mt19937& rng, const std::vector<char32_t>& alphabet, size_t longest) {
    std::u32string out;
    const size_t length = 1 + rng() % longest;
    for (size_t i = 0; i < length; ++i) out.push_back(alphabet[rng() % alphabet.size()]);
    return out;
}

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
    int classes = 0, mirrors = 0, brackets = 0, asLeftToRight = 0, compared = 0;
    std::string first;
    for (char32_t c = 0; c < 0x110000; ++c) {
        if (!comparable(c)) continue;
        ++compared;
        const auto found = byType.find(library->typeOf(c));
        const BidiClass theirs = found == byType.end() ? BidiClass::ON : found->second;
        if (theirs != BidiClass::L) ++asLeftToRight;   // the control: what a table of nothing but L would differ by
        if (BidiClassOf(c) != theirs) {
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

static void runTests() {
    testUtf8ReadsAndWritesAndMarksWhatIsNotUtf8();
    testTheJoiningTypes();
    testLettersTakeTheirFormsByTheirNeighbours();
    testLamAndAlefAreOneLetter();
    testAFaceWithoutAFormKeepsTheLetter();
    testTheTablesAgreeWithFriBidi();
    testShapingAgreesWithFriBidiOnRandomText();
}

TEST_MAIN("test_textshaping", 30)
