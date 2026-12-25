#pragma once

#include <string>
#include <vector>

namespace Supersonic {
namespace StringCheck {

// THE MISSING-KEY CHECK (HU4): what a game's string tables lack, against the keys its scenes and prefabs name. `SupersonicEngine --check-strings <folder>` runs it
// over assets/scenes and assets/prefabs. It draws nothing and needs no window.

enum class Kind {
    UnknownKey,     // a scene or prefab names a key no table has
    Missing,        // a table lacks a key another has (the English one is asked for what only another has); a regional table is not asked for what its language's has
    Unused,         // a key no scene or prefab names: a note and not a failure, since a script may name it
    Placeholders,   // a translation loses or adds a {placeholder} against English
    PluralForm      // a plural string, or one string where English has forms (standing for "other"), lacks a form its language uses (the exact-million "many" of
                    // es, fr, it and pt is not asked for)
};

struct Finding {
    Kind kind{Kind::UnknownKey};
    std::string key;
    std::string language;   // empty for UnknownKey and Unused
    std::string detail;     // UnknownKey: the file name. Placeholders: "lacks {a}, adds {b}". PluralForm: the form names, spaced
};

const char* KindName(Kind kind);   // "unknown", "missing", "unused", "placeholders", "plural"

struct Report {
    bool ran{false};               // false: something could not be read, and `error` says what
    std::string error;
    std::vector<Finding> findings; // sorted by kind, then language, then key
    bool Failed() const;           // any finding but Unused
};

// One line a finding, and a last line that says how many were found; an unread report says why.
std::string Describe(const Report& report);

// The tables of `stringsFolder` against every .scene and .prefab under each of `contentFolders` (a folder that is not there is passed over).
Report Check(const std::string& stringsFolder, const std::vector<std::string>& contentFolders);

} // namespace StringCheck
} // namespace Supersonic
