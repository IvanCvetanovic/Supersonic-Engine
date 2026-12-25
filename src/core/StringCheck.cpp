#include "core/StringCheck.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string_view>
#include <tuple>

#include "core/Json.hpp"
#include "core/Locale.hpp"
#include "core/PluralRules.hpp"
#include "core/StringTable.hpp"

namespace Supersonic {
namespace StringCheck {

namespace {

namespace fs = std::filesystem;

// The {names} a string asks for; {{ and }} are braces, not placeholders.
void placeholdersOf(std::string_view text, std::set<std::string>& out) {
    for (std::size_t at = 0; at < text.size(); ++at) {
        const char c = text[at];
        if ((c == '{' || c == '}') && at + 1 < text.size() && text[at + 1] == c) {
            ++at;
            continue;
        }
        if (c != '{') continue;
        const std::size_t end = text.find('}', at + 1);
        if (end == std::string_view::npos) break;
        out.insert("{" + std::string(text.substr(at + 1, end - at - 1)) + "}");
        at = end;
    }
}

std::set<std::string> placeholdersOf(const StringTable::Entry& entry) {
    std::set<std::string> out;
    if (entry.forms.empty()) placeholdersOf(entry.text, out);
    for (const auto& [category, text] : entry.forms) placeholdersOf(text, out);
    return out;
}

std::string spaced(const std::set<std::string>& values) {
    std::string out;
    for (const std::string& value : values) out += (out.empty() ? "" : " ") + value;
    return out;
}

// The exact-million "many" of these four is not asked for: CLDR has it, a table without it shows "other", and no game counts in millions.
bool optionalForm(const std::string& language, PluralCategory category) {
    const std::string subtag = Locale::LanguageOf(language);
    return category == PluralCategory::Many && (subtag == "es" || subtag == "fr" || subtag == "it" || subtag == "pt");
}

bool readFile(const fs::path& path, std::string& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) return false;
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return !file.bad();
}

// Every "TextKey" string anywhere in a scene or prefab, with the file it was first seen in.
void collectKeys(const Json::Value& value, const std::string& file, std::map<std::string, std::string>& out) {
    if (value.IsArray()) {
        for (const Json::Value& item : value.AsArray()) collectKeys(item, file, out);
    } else if (value.IsObject()) {
        for (const std::string& name : value.OrderedKeys()) {
            const Json::Value& member = value[name];
            if (name == "TextKey" && member.IsString() && !member.AsString("").empty()) out.emplace(member.AsString(""), file);
            else collectKeys(member, file, out);
        }
    }
}

bool scanContent(const std::vector<std::string>& folders, std::map<std::string, std::string>& used, std::string& error) {
    for (const std::string& folder : folders) {
        std::error_code ec;
        if (!fs::is_directory(folder, ec)) continue;
        std::vector<fs::path> files;
        for (auto it = fs::recursive_directory_iterator(folder, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            const std::string extension = it->path().extension().string();
            std::error_code probe;
            if ((extension == ".scene" || extension == ".prefab") && it->is_regular_file(probe)) files.push_back(it->path());
        }
        if (ec) {
            error = "could not read " + folder + ": " + ec.message();
            return false;
        }
        std::sort(files.begin(), files.end());
        for (const fs::path& file : files) {
            std::string text;
            Json::Value root;
            std::string why;
            if (!readFile(file, text) || !Json::Parse(text, root, why)) {
                error = "could not read " + file.generic_string() + (why.empty() ? "" : ": " + why);
                return false;
            }
            collectKeys(root, file.filename().generic_string(), used);
        }
    }
    return true;
}

} // namespace

const char* KindName(Kind kind) {
    switch (kind) {
        case Kind::UnknownKey: return "unknown";
        case Kind::Missing: return "missing";
        case Kind::Unused: return "unused";
        case Kind::Placeholders: return "placeholders";
        case Kind::PluralForm: return "plural";
    }
    return "unknown";
}

bool Report::Failed() const {
    return std::any_of(findings.begin(), findings.end(), [](const Finding& finding) { return finding.kind != Kind::Unused; });
}

std::string Describe(const Report& report) {
    if (!report.ran) return "strings: not checked: " + report.error + "\n";
    std::string out;
    std::size_t problems = 0;
    for (const Finding& finding : report.findings) {
        if (finding.kind != Kind::Unused) ++problems;
        out += std::string(KindName(finding.kind)) + ": " + finding.key;
        if (!finding.language.empty()) out += " [" + finding.language + "]";
        if (!finding.detail.empty()) out += " " + finding.detail;
        out += '\n';
    }
    out += "strings: " + std::to_string(problems) + " problem(s), " + std::to_string(report.findings.size() - problems) + " note(s)\n";
    return out;
}

Report Check(const std::string& stringsFolder, const std::vector<std::string>& contentFolders) {
    Report report;
    StringTable table;
    if (!table.LoadFolder(stringsFolder, report.error)) return report;
    std::map<std::string, std::string> used;
    if (!scanContent(contentFolders, used, report.error)) return report;
    report.ran = true;

    const auto add = [&](Kind kind, const std::string& key, const std::string& language, const std::string& detail) {
        report.findings.push_back({kind, key, language, detail});
    };
    const std::vector<std::string> languages = table.Languages();
    std::set<std::string> keys;
    for (const std::string& language : languages) {
        for (const auto& [key, entry] : *table.Of(language)) keys.insert(key);
    }
    const StringTable::Entries* english = table.Of("en");

    for (const std::string& language : languages) {
        const StringTable::Entries& entries = *table.Of(language);
        for (const std::string& key : keys) {
            const auto found = entries.find(key);
            if (found == entries.end()) {
                // The game takes what a regional table lacks from the language's own table (StringTable::Find), so only what that lacks too is missing.
                const StringTable::Entries* whole = table.Of(Locale::LanguageOf(language));
                if (whole == nullptr || whole == &entries || whole->count(key) == 0) add(Kind::Missing, key, language, "");
                continue;
            }
            const StringTable::Entry* original = nullptr;   // the English string this one translates
            if (english != nullptr && &entries != english) {
                const auto at = english->find(key);
                if (at != english->end()) original = &at->second;
            }
            if (original != nullptr) {
                const std::set<std::string> wanted = placeholdersOf(*original);
                const std::set<std::string> given = placeholdersOf(found->second);
                std::set<std::string> lost, added;
                std::set_difference(wanted.begin(), wanted.end(), given.begin(), given.end(), std::inserter(lost, lost.end()));
                std::set_difference(given.begin(), given.end(), wanted.begin(), wanted.end(), std::inserter(added, added.end()));
                if (!lost.empty() || !added.empty()) {
                    add(Kind::Placeholders, key, language,
                        (lost.empty() ? std::string() : "lacks " + spaced(lost)) + (!lost.empty() && !added.empty() ? ", " : "") +
                            (added.empty() ? std::string() : "adds " + spaced(added)));
                }
            }
            // A key that is counted in English and given one string here shows that string for every number: it stands for "other" and no other form.
            const bool plain = found->second.forms.empty();
            if (!plain || (original != nullptr && !original->forms.empty())) {
                std::string lacking;
                for (const PluralCategory category : PluralCategoriesOf(language)) {
                    const bool given = plain ? category == PluralCategory::Other : found->second.forms.count(category) != 0;
                    if (!given && !optionalForm(language, category)) lacking += (lacking.empty() ? "" : " ") + std::string(PluralCategoryName(category));
                }
                if (!lacking.empty()) add(Kind::PluralForm, key, language, lacking);
            }
        }
    }

    for (const auto& [key, file] : used) {
        if (keys.count(key) == 0) add(Kind::UnknownKey, key, "", file);
    }
    for (const std::string& key : keys) {
        if (used.count(key) == 0) add(Kind::Unused, key, "", "");
    }
    std::sort(report.findings.begin(), report.findings.end(), [](const Finding& a, const Finding& b) {
        return std::tie(a.kind, a.language, a.key) < std::tie(b.kind, b.language, b.key);
    });
    return report;
}

} // namespace StringCheck
} // namespace Supersonic
