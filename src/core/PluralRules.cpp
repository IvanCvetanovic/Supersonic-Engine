#include "core/PluralRules.hpp"

#include <array>

#include "core/Locale.hpp"

namespace Supersonic {

namespace {

constexpr std::array<const char*, 6> kNames{"zero", "one", "two", "few", "many", "other"};

bool isDigit(char c) { return c >= '0' && c <= '9'; }

// CLDR's operands of a written decimal, as far as these rules use them: i's last digits (the whole digit string can be longer than a number type) and v.
struct Operands {
    bool zeroInteger{true};     // i == 0
    bool oneInteger{false};     // i == 1
    bool twoInteger{false};     // i == 2
    unsigned mod10{0};
    unsigned mod100{0};
    unsigned long mod1000000{0};
    bool visibleFraction{false};   // v != 0
    bool zeroFraction{true};       // every fraction digit is 0: n is a whole number
};

bool operandsOf(std::string_view number, Operands& out) {
    if (!number.empty() && (number.front() == '-' || number.front() == '+')) number.remove_prefix(1);
    std::size_t at = 0;
    unsigned long nonZero = 0;   // significant integer digits seen
    unsigned first = 0;
    while (at < number.size() && isDigit(number[at])) {
        const unsigned digit = static_cast<unsigned>(number[at] - '0');
        if (nonZero > 0 || digit != 0) {
            ++nonZero;
            if (nonZero == 1) first = digit;
        }
        out.mod10 = digit;
        out.mod100 = (out.mod100 * 10u + digit) % 100u;
        out.mod1000000 = (out.mod1000000 * 10ul + digit) % 1000000ul;
        ++at;
    }
    if (at == 0) return false;
    out.zeroInteger = nonZero == 0;
    out.oneInteger = nonZero == 1 && first == 1;
    out.twoInteger = nonZero == 1 && first == 2;
    if (at == number.size()) return true;
    if (number[at] != '.') return false;
    ++at;
    if (at == number.size()) return false;
    out.visibleFraction = true;
    for (; at < number.size(); ++at) {
        if (!isDigit(number[at])) return false;
        if (number[at] != '0') out.zeroFraction = false;
    }
    return true;
}

// es, fr, it and pt give an exact number of millions "many".
bool exactMillions(const Operands& n) { return !n.visibleFraction && !n.zeroInteger && n.mod1000000 == 0; }

} // namespace

const char* PluralCategoryName(PluralCategory category) {
    return kNames[static_cast<std::size_t>(category)];
}

std::optional<PluralCategory> PluralCategoryFromName(std::string_view name) {
    for (std::size_t i = 0; i < kNames.size(); ++i) {
        if (name == kNames[i]) return static_cast<PluralCategory>(i);
    }
    return std::nullopt;
}

PluralCategory PluralOf(std::string_view language, std::string_view number) {
    Operands n;
    if (!operandsOf(number, n)) return PluralCategory::Other;
    const std::string code = Locale::LanguageOf(language);
    // n = 1, 2: the value, so "1.0" is one. i = 1 and v = 0: as written.
    const bool isZero = n.zeroInteger && n.zeroFraction;
    const bool isOne = n.oneInteger && n.zeroFraction;
    const bool isTwo = n.twoInteger && n.zeroFraction;
    const bool wholeOne = n.oneInteger && !n.visibleFraction;

    if (code == "ja") return PluralCategory::Other;
    if (code == "tr") return isOne ? PluralCategory::One : PluralCategory::Other;
    if (code == "es") {
        if (isOne) return PluralCategory::One;
        return exactMillions(n) ? PluralCategory::Many : PluralCategory::Other;
    }
    if (code == "it") {
        if (wholeOne) return PluralCategory::One;
        return exactMillions(n) ? PluralCategory::Many : PluralCategory::Other;
    }
    if (code == "fr" || code == "pt") {
        if (n.zeroInteger || n.oneInteger) return PluralCategory::One;
        return exactMillions(n) ? PluralCategory::Many : PluralCategory::Other;
    }
    if (code == "ru" || code == "uk") {
        if (n.visibleFraction) return PluralCategory::Other;
        if (n.mod10 == 1 && n.mod100 != 11) return PluralCategory::One;
        if (n.mod10 >= 2 && n.mod10 <= 4 && !(n.mod100 >= 12 && n.mod100 <= 14)) return PluralCategory::Few;
        return PluralCategory::Many;
    }
    if (code == "ar") {
        if (isZero) return PluralCategory::Zero;
        if (isOne) return PluralCategory::One;
        if (isTwo) return PluralCategory::Two;
        // n % 100 in 3..10 or 11..99 is a range of whole numbers: a number with a fraction that is not zero is in neither.
        if (!n.zeroFraction) return PluralCategory::Other;
        if (n.mod100 >= 3 && n.mod100 <= 10) return PluralCategory::Few;
        return n.mod100 >= 11 ? PluralCategory::Many : PluralCategory::Other;
    }
    // en, de, and every language with no rule of its own here.
    return wholeOne ? PluralCategory::One : PluralCategory::Other;
}

std::vector<PluralCategory> PluralCategoriesOf(std::string_view language) {
    const std::string code = Locale::LanguageOf(language);
    if (code == "ja") return {PluralCategory::Other};
    if (code == "ru" || code == "uk") return {PluralCategory::One, PluralCategory::Few, PluralCategory::Many, PluralCategory::Other};
    if (code == "ar") {
        return {PluralCategory::Zero, PluralCategory::One, PluralCategory::Two, PluralCategory::Few, PluralCategory::Many, PluralCategory::Other};
    }
    return {PluralCategory::One, PluralCategory::Other};
}

} // namespace Supersonic
