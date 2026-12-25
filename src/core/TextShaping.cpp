#include "core/TextShaping.hpp"

#include <algorithm>
#include <iterator>

namespace Supersonic::TextShaping {

namespace {

struct CodeRange { char32_t first; char32_t last; };
struct ClassRange { char32_t first; char32_t last; uint8_t cls; };
struct CodePair { char32_t first; char32_t second; };
struct ArabicForms { char32_t base; char32_t forms[4]; };   // isolated, final, initial, medial
struct LamAlef { char32_t alef; char32_t isolated; char32_t final; };
struct JoiningRange { char32_t first; char32_t last; JoiningType type; };

#include "core/TextTables.inc"

constexpr int kIsolated = 0, kFinal = 1, kInitial = 2, kMedial = 3;
constexpr char32_t kLam = 0x0644;

// The row of a sorted range table that holds `code`, or nullptr.
template <typename Row, size_t N>
const Row* inRanges(const Row (&table)[N], char32_t code) {
    const Row* after = std::upper_bound(std::begin(table), std::end(table), code, [](char32_t c, const Row& row) { return c < row.first; });
    if (after == std::begin(table)) return nullptr;
    const Row* row = after - 1;
    return code <= row->last ? row : nullptr;
}

const ArabicForms* formsOf(char32_t code) {
    const ArabicForms* row = std::lower_bound(std::begin(kArabicForms), std::end(kArabicForms), code, [](const ArabicForms& r, char32_t c) { return r.base < c; });
    return row != std::end(kArabicForms) && row->base == code ? row : nullptr;
}

const LamAlef* lamAlefOf(char32_t alef) {
    for (const LamAlef& row : kLamAlef) {
        if (row.alef == alef) return &row;
    }
    return nullptr;
}

} // namespace

std::u32string DecodeUtf8(std::string_view utf8) {
    std::u32string out;
    out.reserve(utf8.size());
    size_t at = 0;
    while (at < utf8.size()) {
        const uint8_t lead = static_cast<uint8_t>(utf8[at]);
        if (lead < 0x80) {
            out.push_back(lead);
            ++at;
            continue;
        }
        // The length, the lead's bits, and the range of the second byte that rules out the overlong forms, the surrogates and what is past U+10FFFF.
        size_t length = 0;
        char32_t code = 0;
        uint8_t low = 0x80, high = 0xBF;
        if (lead >= 0xC2 && lead <= 0xDF) {
            length = 2;
            code = lead & 0x1F;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            length = 3;
            code = lead & 0x0F;
            if (lead == 0xE0) low = 0xA0;
            if (lead == 0xED) high = 0x9F;
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            length = 4;
            code = lead & 0x07;
            if (lead == 0xF0) low = 0x90;
            if (lead == 0xF4) high = 0x8F;
        }
        bool good = length != 0 && utf8.size() - at >= length;
        for (size_t i = 1; good && i < length; ++i) {
            const uint8_t next = static_cast<uint8_t>(utf8[at + i]);
            good = next >= (i == 1 ? low : 0x80) && next <= (i == 1 ? high : 0xBF);
            code = (code << 6) | (next & 0x3F);
        }
        if (!good) {
            out.push_back(kReplacement);
            ++at;
            continue;
        }
        out.push_back(code);
        at += length;
    }
    return out;
}

void AppendUtf8(std::string& out, char32_t code) {
    if (code < 0x80) {
        out.push_back(static_cast<char>(code));
        return;
    }
    if (code < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (code >> 6)));
    } else if (code < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (code >> 12)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (code >> 18)));
        out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
    }
    out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
}

std::string EncodeUtf8(std::u32string_view text) {
    std::string out;
    out.reserve(text.size() * 2);
    for (const char32_t code : text) AppendUtf8(out, code);
    return out;
}

JoiningType JoiningTypeOf(char32_t code) {
    const JoiningRange* row = inRanges(kJoiningRanges, code);
    return row != nullptr ? row->type : JoiningType::U;
}

BidiClass BidiClassOf(char32_t code) {
    const ClassRange* row = inRanges(kBidiRanges, code);
    return row != nullptr ? static_cast<BidiClass>(row->cls) : BidiClass::L;
}

char32_t MirrorOf(char32_t code) {
    const CodePair* row = std::lower_bound(std::begin(kMirrors), std::end(kMirrors), code, [](const CodePair& r, char32_t c) { return r.first < c; });
    return row != std::end(kMirrors) && row->first == code ? row->second : code;
}

char32_t ClosingBracketOf(char32_t opening) {
    for (const CodePair& pair : kBrackets) {
        if (pair.first == opening) return pair.second;
    }
    return 0;
}

char32_t OpeningBracketOf(char32_t closing) {
    for (const CodePair& pair : kBrackets) {
        if (pair.second == closing) return pair.first;
    }
    return 0;
}

bool BreaksAnywhere(char32_t code) { return inRanges(kBreakAnywhere, code) != nullptr; }

std::u32string ShapeArabic(std::u32string_view logical, const GlyphTest& hasGlyph) {
    const auto has = [&hasGlyph](char32_t code) { return !hasGlyph || hasGlyph(code); };
    const size_t n = logical.size();
    std::u32string out;
    out.reserve(n);

    // The letter before, marks looked past: what decides whether this one is joined from that side.
    JoiningType before = JoiningType::U;
    size_t i = 0;
    while (i < n) {
        const char32_t code = logical[i];
        const JoiningType type = JoiningTypeOf(code);
        if (type == JoiningType::T) {
            out.push_back(code);
            ++i;
            continue;
        }
        const bool joinsBefore = (type == JoiningType::D || type == JoiningType::R) && (before == JoiningType::D || before == JoiningType::C);
        size_t next = i + 1;
        while (next < n && JoiningTypeOf(logical[next]) == JoiningType::T) ++next;

        if (code == kLam && next < n) {
            if (const LamAlef* ligature = lamAlefOf(logical[next])) {
                const char32_t form = joinsBefore ? ligature->final : ligature->isolated;
                if (has(form)) {
                    out.push_back(form);
                    out.append(logical.substr(i + 1, next - i - 1));   // the marks between the two follow the ligature
                    before = JoiningType::R;                           // the alef's side: nothing joins after it
                    i = next + 1;
                    continue;
                }
            }
        }

        char32_t shaped = code;
        if (type == JoiningType::D || type == JoiningType::R) {
            bool joinsAfter = false;
            if (type == JoiningType::D && next < n) {
                const JoiningType after = JoiningTypeOf(logical[next]);
                joinsAfter = after == JoiningType::D || after == JoiningType::R || after == JoiningType::C;
            }
            if (const ArabicForms* row = formsOf(code)) {
                const char32_t form = row->forms[joinsBefore ? (joinsAfter ? kMedial : kFinal) : (joinsAfter ? kInitial : kIsolated)];
                if (form != 0 && has(form)) shaped = form;
            }
        }
        out.push_back(shaped);
        before = type;
        ++i;
    }
    return out;
}

} // namespace Supersonic::TextShaping
