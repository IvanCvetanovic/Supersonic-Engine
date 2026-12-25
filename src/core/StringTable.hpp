#pragma once

#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/PluralRules.hpp"
#include "core/TextArg.hpp"

namespace Supersonic {

// The strings of a game, by language and key (HU4). One JSON file per language:
//
//   { "language": "de",
//     "strings": { "menu.play": "Spielen",
//                  "hud.coins": { "one": "{count} Münze", "other": "{count} Münzen" } } }
//
// A key is looked up in the language's tag, then its language subtag, then "en", and when none of them has it the key itself is shown. A string may be plural: an
// object of the categories of core/PluralRules.hpp, the one picked by the argument "count" (else the first) under the rule of the language the string was found in.
// `{name}` and `{1}` are placeholders, `{{` and `}}` are braces, and a placeholder no argument answers is left as written. Keys are opaque: nothing reads them.
class StringTable {
public:
    struct Entry {
        std::string text;                              // when `forms` is empty
        std::map<PluralCategory, std::string> forms;   // a plural string
    };
    using Entries = std::map<std::string, Entry, std::less<>>;

    // Adds one language's file. false, with `error` saying what is wrong, adds nothing. A language already added is refused.
    bool Add(std::string_view json, std::string& error);

    // Every *.json file directly in `folder`, in name order. false, with the first problem named, when the folder cannot be read or a file is wrong; the files
    // that were right are added.
    bool LoadFolder(const std::filesystem::path& folder, std::string& error);

    // The tags as their files state them, sorted.
    std::vector<std::string> Languages() const;
    bool Empty() const { return m_languages.empty(); }

    // The strings of exactly that language (tags compared as Locale::Folded), nullptr when there is no table of it.
    const Entries* Of(std::string_view language) const;

    // The entry for `key` along the chain. `foundIn` (when not null) receives the tag of the table that has it.
    const Entry* Find(std::string_view language, std::string_view key, std::string* foundIn = nullptr) const;

    // The string for `key` before its placeholders are filled: the plural form already picked. nullopt when no table of the chain has the key. A key the current
    // language (its tag or subtag) does not have is logged once per language and key, and counted.
    std::optional<std::string> Template(std::string_view language, std::string_view key, const std::vector<TextArg>& args) const;

    // Template with its placeholders filled, else the key itself.
    std::string Text(std::string_view language, std::string_view key, const std::vector<TextArg>& args) const;

    // How many (language, key) pairs have been asked for and not found in that language.
    std::size_t MissingCount() const { return m_missing.size(); }

    static std::string Format(std::string_view text, const std::vector<TextArg>& args);

    // Whether the text is an object with a "language" string and a "strings" object, what tells the engine's tables from a game's own JSON, or cannot be parsed
    // and names both, which is one of ours with a mistake in it that Add then says.
    // Whether the file at `path` is read and LooksLikeTable says yes; false for one that is not there, and a warning for one that cannot be parsed and is not ours.
    static bool IsTableFile(const std::string& path);
    static bool LooksLikeTable(std::string_view json);

private:
    struct Language {
        std::string tag;   // as the file states it
        Entries entries;
    };
    std::map<std::string, Language, std::less<>> m_languages;   // by the tag Folded
    mutable std::set<std::pair<std::string, std::string>> m_missing;
};

} // namespace Supersonic
