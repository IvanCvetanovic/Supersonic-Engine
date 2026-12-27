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

std::u32string DecodeUtf8(std::string_view utf8, std::vector<uint32_t>* offsets) {
    std::u32string out;
    out.reserve(utf8.size());
    if (offsets != nullptr) offsets->clear();
    size_t at = 0;
    while (at < utf8.size()) {
        if (offsets != nullptr) offsets->push_back(static_cast<uint32_t>(at));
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

std::u32string ShapeArabic(std::u32string_view logical, const GlyphTest& hasGlyph, std::vector<ShapedFrom>* from) {
    const auto has = [&hasGlyph](char32_t code) { return !hasGlyph || hasGlyph(code); };
    const size_t n = logical.size();
    std::u32string out;
    out.reserve(n);
    if (from != nullptr) from->clear();
    // One code point of the result, standing for `index` (and, for a ligature, `alef`).
    const auto put = [&](char32_t code, size_t index, int32_t alef = -1) {
        out.push_back(code);
        if (from != nullptr) from->push_back({static_cast<uint32_t>(index), alef});
    };

    // The letter before, marks looked past: what decides whether this one is joined from that side.
    JoiningType before = JoiningType::U;
    size_t i = 0;
    while (i < n) {
        const char32_t code = logical[i];
        const JoiningType type = JoiningTypeOf(code);
        if (type == JoiningType::T) {
            put(code, i);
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
                    put(form, i, static_cast<int32_t>(next));
                    for (size_t k = i + 1; k < next; ++k) put(logical[k], k);   // the marks between the two follow the ligature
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
        put(shaped, i);
        before = type;
        ++i;
    }
    return out;
}

bool DirectsOthers(char32_t c) {
    return c == 0x061C || (c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) || (c >= 0x2060 && c <= 0x2069) || c == 0xFEFF;
}

// --- the order characters are drawn in -----------------------------------------------------------------------------------------------------------------------

namespace {

bool isExplicit(BidiClass c) { return c >= BidiClass::LRE && c <= BidiClass::PDI; }
bool isWhite(BidiClass c) { return c == BidiClass::WS || c == BidiClass::BN || isExplicit(c); }

// What N0 to N2 take a resolved type for: left to right, right to left (a number counts as right to left there), or neither.
BidiClass strongOf(BidiClass c) {
    if (c == BidiClass::L) return BidiClass::L;
    if (c == BidiClass::R || c == BidiClass::EN || c == BidiClass::AN) return BidiClass::R;
    return BidiClass::ON;
}

// The two angle brackets that are one character canonically (BD16).
char32_t canonicalBracket(char32_t c) {
    if (c == 0x2329) return 0x3008;
    if (c == 0x232A) return 0x3009;
    return c;
}

// N0: the two brackets of a pair take one direction, from what is between them and before them. `orig` is the class before W1, which a mark after a bracket still has.
void resolveBrackets(std::u32string_view text, const std::vector<size_t>& at, const std::vector<BidiClass>& orig, std::vector<BidiClass>& types, BidiClass embedding) {
    const size_t n = at.size();
    constexpr size_t kDeepest = 63;   // BD16's stack
    std::vector<std::pair<char32_t, size_t>> open;
    std::vector<std::pair<size_t, size_t>> pairs;
    for (size_t k = 0; k < n; ++k) {
        if (types[k] != BidiClass::ON) continue;
        const char32_t c = text[at[k]];
        if (const char32_t closing = ClosingBracketOf(c)) {
            if (open.size() == kDeepest) break;
            open.emplace_back(canonicalBracket(closing), k);
        } else if (OpeningBracketOf(c) != 0) {
            for (size_t depth = open.size(); depth-- > 0;) {
                if (open[depth].first != canonicalBracket(c)) continue;
                pairs.emplace_back(open[depth].second, k);
                open.resize(depth);
                break;
            }
        }
    }
    std::sort(pairs.begin(), pairs.end());
    const BidiClass opposite = embedding == BidiClass::L ? BidiClass::R : BidiClass::L;
    for (const auto& [first, last] : pairs) {
        bool same = false, other = false;
        for (size_t k = first + 1; k < last && !same; ++k) {
            const BidiClass strong = strongOf(types[k]);
            same = strong == embedding;
            other = other || strong == opposite;
        }
        BidiClass direction = embedding;
        if (!same) {
            if (!other) continue;   // nothing strong inside: the brackets stay neutral
            BidiClass before = embedding;
            for (size_t k = first; k-- > 0;) {
                if (const BidiClass strong = strongOf(types[k]); strong != BidiClass::ON) {
                    before = strong;
                    break;
                }
            }
            direction = before == opposite ? opposite : embedding;
        }
        for (const size_t bracket : {first, last}) {
            types[bracket] = direction;
            for (size_t k = bracket + 1; k < n && orig[k] == BidiClass::NSM; ++k) types[k] = direction;
        }
    }
}

// W1 to W7 and N0 to N2 over one level run (the whole paragraph, the BNs left out), then I1 and I2.
void resolveRun(std::u32string_view text, const std::vector<size_t>& at, const std::vector<BidiClass>& orig, uint8_t base, bool hyphenJoinsNumbers,
                std::vector<uint8_t>& level) {
    const size_t n = at.size();
    std::vector<BidiClass> t = orig;
    const BidiClass embedding = base ? BidiClass::R : BidiClass::L;   // and sos and eos, which are the same with one level run

    // W1: a mark takes the class of what it sits on.
    for (size_t k = 0; k < n; ++k) {
        if (t[k] == BidiClass::NSM) t[k] = k == 0 ? embedding : t[k - 1];
    }
    // W2 and W7 look back for the last strong letter; W3 turns Arabic letters into R.
    BidiClass lastStrong = embedding;
    for (size_t k = 0; k < n; ++k) {
        if (t[k] == BidiClass::R || t[k] == BidiClass::L || t[k] == BidiClass::AL) lastStrong = t[k];
        else if (t[k] == BidiClass::EN && lastStrong == BidiClass::AL) t[k] = BidiClass::AN;
    }
    for (size_t k = 0; k < n; ++k) {
        if (t[k] == BidiClass::AL) t[k] = BidiClass::R;
    }
    // W4: one separator between two numbers of one kind.
    for (size_t k = 1; k + 1 < n; ++k) {
        const BidiClass before = t[k - 1];
        if (before != t[k + 1] || (before != BidiClass::EN && before != BidiClass::AN)) continue;
        const char32_t c = text[at[k]];
        if ((t[k] == BidiClass::ES && before == BidiClass::EN) || t[k] == BidiClass::CS || (hyphenJoinsNumbers && (c == 0x002D || c == 0x2010))) t[k] = before;
    }
    // W5: terminators next to a European number join it.
    for (size_t k = 0; k < n;) {
        if (t[k] != BidiClass::ET) {
            ++k;
            continue;
        }
        size_t end = k;
        while (end < n && t[end] == BidiClass::ET) ++end;
        if ((k > 0 && t[k - 1] == BidiClass::EN) || (end < n && t[end] == BidiClass::EN)) std::fill(t.begin() + static_cast<ptrdiff_t>(k), t.begin() + static_cast<ptrdiff_t>(end), BidiClass::EN);
        k = end;
    }
    // W6 and W7.
    for (BidiClass& type : t) {
        if (type == BidiClass::ES || type == BidiClass::ET || type == BidiClass::CS) type = BidiClass::ON;
    }
    lastStrong = embedding;
    for (BidiClass& type : t) {
        if (type == BidiClass::R || type == BidiClass::L) lastStrong = type;
        else if (type == BidiClass::EN && lastStrong == BidiClass::L) type = BidiClass::L;
    }

    resolveBrackets(text, at, orig, t, embedding);

    // N1 and N2: a run of neutrals takes the direction around it when both sides agree, and the paragraph's when they do not.
    const auto neutral = [](BidiClass c) {
        return c == BidiClass::B || c == BidiClass::S || c == BidiClass::WS || c == BidiClass::ON;
    };
    for (size_t k = 0; k < n;) {
        if (!neutral(t[k])) {
            ++k;
            continue;
        }
        size_t end = k;
        while (end < n && neutral(t[end])) ++end;
        const BidiClass before = k == 0 ? embedding : strongOf(t[k - 1]);
        const BidiClass after = end == n ? embedding : strongOf(t[end]);
        std::fill(t.begin() + static_cast<ptrdiff_t>(k), t.begin() + static_cast<ptrdiff_t>(end), before == after ? before : embedding);
        k = end;
    }

    // I1 and I2.
    for (size_t k = 0; k < n; ++k) {
        uint8_t value = base;
        if ((base & 1u) == 0) {
            if (t[k] == BidiClass::R) value = static_cast<uint8_t>(base + 1);
            else if (t[k] == BidiClass::AN || t[k] == BidiClass::EN) value = static_cast<uint8_t>(base + 2);
        } else if (t[k] == BidiClass::L || t[k] == BidiClass::EN || t[k] == BidiClass::AN) {
            value = static_cast<uint8_t>(base + 1);
        }
        level[at[k]] = value;
    }
}

// L1's part that does not depend on where the lines break: a separator, and the white space before it, is at the paragraph's level.
void resetSeparators(std::u32string_view text, std::vector<uint8_t>& level, uint8_t base) {
    bool resetting = false;
    for (size_t i = text.size(); i-- > 0;) {
        const BidiClass cls = BidiClassOf(text[i]);
        if (cls == BidiClass::S || cls == BidiClass::B) resetting = true;
        else if (!isWhite(cls)) resetting = false;
        if (resetting) level[i] = base;
    }
}

} // namespace

Levels ResolveLevels(std::u32string_view paragraph, Direction direction, Direction fallback, bool hyphenJoinsNumbers) {
    const size_t n = paragraph.size();
    Levels out;
    out.level.assign(n, 0);

    std::vector<size_t> at;       // the characters the rules run over: all but the BNs, and the explicit codes, which are treated as BNs
    std::vector<BidiClass> orig;
    at.reserve(n);
    orig.reserve(n);
    bool strong = false;
    if (direction == Direction::RightToLeft) out.base = 1;
    for (size_t i = 0; i < n; ++i) {
        const BidiClass cls = BidiClassOf(paragraph[i]);
        if (direction == Direction::Auto && !strong && (cls == BidiClass::L || cls == BidiClass::R || cls == BidiClass::AL)) {
            strong = true;
            out.base = cls == BidiClass::L ? 0 : 1;
        }
        if (cls == BidiClass::BN || isExplicit(cls)) continue;
        at.push_back(i);
        orig.push_back(cls);
    }
    if (direction == Direction::Auto && !strong) out.base = fallback == Direction::RightToLeft ? 1 : 0;

    resolveRun(paragraph, at, orig, out.base, hyphenJoinsNumbers, out.level);

    // A BN takes the level of what is before it.
    size_t kept = 0;
    uint8_t before = out.base;
    for (size_t i = 0; i < n; ++i) {
        if (kept < at.size() && at[kept] == i) {
            before = out.level[i];
            ++kept;
        } else {
            out.level[i] = before;
        }
    }
    resetSeparators(paragraph, out.level, out.base);
    return out;
}

std::u32string ReorderLine(std::u32string_view line, const uint8_t* levels, uint8_t base, std::vector<uint32_t>* orderOut) {
    const size_t n = line.size();
    std::vector<uint8_t> level(levels, levels + n);

    // L1: the white space at the end of the line takes the paragraph's level too (separators and what is before them already have).
    for (size_t i = n; i-- > 0 && isWhite(BidiClassOf(line[i]));) level[i] = base;

    // L2: from the highest level down to the lowest odd one, every run at that level or higher is turned round.
    std::vector<size_t> order(n);
    uint8_t highest = 0, lowestOdd = 255;
    for (size_t i = 0; i < n; ++i) {
        order[i] = i;
        highest = std::max(highest, level[i]);
        if (level[i] & 1u) lowestOdd = std::min(lowestOdd, level[i]);
    }
    for (uint8_t at = highest; lowestOdd != 255 && at >= lowestOdd; --at) {
        for (size_t i = 0; i < n;) {
            if (level[order[i]] < at) {
                ++i;
                continue;
            }
            size_t end = i;
            while (end < n && level[order[end]] >= at) ++end;
            std::reverse(order.begin() + static_cast<ptrdiff_t>(i), order.begin() + static_cast<ptrdiff_t>(end));
            i = end;
        }
    }
    order.erase(std::remove_if(order.begin(), order.end(), [&line](size_t i) { return DirectsOthers(line[i]); }), order.end());

    // L3: in a right-to-left run the reversal put the marks before their letter; put each letter back in front of its marks (marks with no letter go back in order).
    const auto isMarkAt = [&](size_t k) { return (level[order[k]] & 1u) != 0 && BidiClassOf(line[order[k]]) == BidiClass::NSM; };
    for (size_t k = 0; k < order.size();) {
        if (!isMarkAt(k)) {
            ++k;
            continue;
        }
        size_t end = k;
        while (end < order.size() && isMarkAt(end)) ++end;
        if (end < order.size() && (level[order[end]] & 1u) != 0) ++end;   // the letter they sit on
        std::reverse(order.begin() + static_cast<ptrdiff_t>(k), order.begin() + static_cast<ptrdiff_t>(end));
        k = end;
    }

    // L4: a mirrored character faces the other way at an odd level.
    std::u32string out;
    out.reserve(order.size());
    for (const size_t i : order) out.push_back((level[i] & 1u) ? MirrorOf(line[i]) : line[i]);
    if (orderOut != nullptr) {
        orderOut->clear();
        for (const size_t i : order) orderOut->push_back(static_cast<uint32_t>(i));
    }
    return out;
}

bool HasRightToLeft(std::u32string_view text) {
    for (const char32_t c : text) {
        const BidiClass cls = BidiClassOf(c);
        if (cls == BidiClass::R || cls == BidiClass::AL || cls == BidiClass::AN) return true;
    }
    return false;
}

std::u32string Visual(std::u32string_view logical, const VisualOptions& options) {
    std::u32string out;
    size_t from = 0;
    while (true) {
        const size_t end = logical.find(U'\n', from);
        const std::u32string paragraph = ShapeArabic(logical.substr(from, end == std::u32string_view::npos ? std::u32string_view::npos : end - from), options.hasGlyph);
        const Levels levels = ResolveLevels(paragraph, options.direction, options.fallback, options.hyphenJoinsNumbers);
        out += ReorderLine(paragraph, levels.level.data(), levels.base);
        if (end == std::u32string_view::npos) break;
        out.push_back(U'\n');
        from = end + 1;
    }
    return out;
}

} // namespace Supersonic::TextShaping
