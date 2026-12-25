#pragma once

#include <string>

namespace Supersonic {

// One value put into a translated string (HU4): the string's `{name}`, or by its place in the list `{1}`, `{2}` and on. The number that picks a plural form is the
// argument named "count", else the first.
struct TextArg {
    std::string name;
    std::string value;
    bool operator==(const TextArg&) const = default;
};

} // namespace Supersonic
