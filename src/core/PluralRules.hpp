#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Supersonic {

// The CLDR cardinal plural categories (HU4), written by hand for the eleven languages the two games ship: en de es it pt fr tr ru uk ja ar. Pure functions.
// "Cardinal" only: there is no ordinal ("1st") rule.
enum class PluralCategory { Zero, One, Two, Few, Many, Other };

const char* PluralCategoryName(PluralCategory category);                 // "zero", "one", "two", "few", "many", "other"
std::optional<PluralCategory> PluralCategoryFromName(std::string_view name);

// The category of `number`, written as a decimal ("3", "-1.50"), in `language` (a tag; its language subtag counts). Text that is not a number is Other. A language
// that has no rule here uses the English one: a table of it that has only "other" falls back to it, and one with "one" and "other" reads as expected.
PluralCategory PluralOf(std::string_view language, std::string_view number);

// The categories a table of `language` should give a plural string: those its whole numbers below a million take, and Other. So es, fr, it and pt do not ask for the
// "many" that CLDR gives exact millions.
std::vector<PluralCategory> PluralCategoriesOf(std::string_view language);

} // namespace Supersonic
