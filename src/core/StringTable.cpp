#include "core/StringTable.hpp"
#include "core/AssetIO.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <system_error>

#include "core/Json.hpp"
#include "core/JsonWriter.hpp"
#include "core/Locale.hpp"
#include "core/Log.hpp"

namespace Supersonic {

namespace {

bool isTag(const std::string& tag) {
    if (tag.empty() || tag.size() > 32) return false;
    return std::all_of(tag.begin(), tag.end(),
                       [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'; });
}

// A translator's editor writes one.
std::string_view withoutByteOrderMark(std::string_view text) {
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    return text;
}

// The file as a JSON object.
bool readObject(std::string_view text, Json::Value& out, std::string& error) {
    const std::string copy(withoutByteOrderMark(text));
    if (!Json::IsValidUtf8(copy)) {
        error = "it is not UTF-8";
        return false;
    }
    if (!Json::ParseStrict(copy, out, error)) return false;
    if (!out.IsObject()) {
        error = "it is not an object";
        return false;
    }
    return true;
}

bool readEntry(const std::string& key, const Json::Value& value, StringTable::Entry& out, std::string& error) {
    if (value.IsString()) {
        out.text = value.AsString("");
        return true;
    }
    const std::string where = "\"" + key + "\" ";
    if (!value.IsObject()) {
        error = where + "is neither a string nor an object of plural forms";
        return false;
    }
    for (const std::string& form : value.OrderedKeys()) {
        const auto category = PluralCategoryFromName(form);
        if (!category) {
            error = where + "has a form \"" + form + "\"; the forms are zero, one, two, few, many and other";
            return false;
        }
        if (!value[form].IsString()) {
            error = where + "has a form \"" + form + "\" that is not a string";
            return false;
        }
        out.forms[*category] = value[form].AsString("");
    }
    if (out.forms.empty()) {
        error = where + "has no plural form";
        return false;
    }
    return true;
}

// The argument the plural form is picked by.
const TextArg* countOf(const std::vector<TextArg>& args) {
    for (const TextArg& arg : args) {
        if (arg.name == "count") return &arg;
    }
    return args.empty() ? nullptr : &args.front();
}

const std::string& formFor(const StringTable::Entry& entry, const std::string& language, const std::vector<TextArg>& args) {
    const TextArg* count = countOf(args);
    const PluralCategory category = count != nullptr ? PluralOf(language, count->value) : PluralCategory::Other;
    for (const PluralCategory wanted : {category, PluralCategory::Other, PluralCategory::Many}) {
        const auto found = entry.forms.find(wanted);
        if (found != entry.forms.end()) return found->second;
    }
    return entry.forms.begin()->second;
}

} // namespace

bool StringTable::Add(std::string_view json, std::string& error) {
    error.clear();
    Json::Value root;
    if (!readObject(json, root, error)) return false;
    if (!root["language"].IsString() || !isTag(root["language"].AsString(""))) {
        error = "\"language\" must be a tag such as \"de\" or \"pt-BR\"";
        return false;
    }
    const std::string tag = root["language"].AsString("");
    if (m_languages.count(Locale::Folded(tag)) != 0) {
        error = "there is already a table of " + tag;
        return false;
    }
    const Json::Value& strings = root["strings"];
    if (!strings.IsObject()) {
        error = "\"strings\" must be an object of keys and texts";
        return false;
    }
    Language language{tag, {}};
    for (const std::string& key : strings.OrderedKeys()) {
        if (key.empty()) {
            error = "a string has an empty key";
            return false;
        }
        Entry entry;
        if (!readEntry(key, strings[key], entry, error)) return false;
        language.entries.emplace(key, std::move(entry));
    }
    m_languages.emplace(Locale::Folded(tag), std::move(language));
    return true;
}

bool StringTable::LoadFolder(const std::filesystem::path& folder, std::string& error) {
    error.clear();
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    for (std::filesystem::directory_iterator at(folder, ec), end; !ec && at != end; at.increment(ec)) {
        if (at->path().extension() == ".json" && at->is_regular_file(ec)) files.push_back(at->path());
    }
    // A folder a mounted source holds (HU12): its files with the disk's, a mounted one winning, and a disk folder that is not there is no error then. A mount's names are
    // UTF-8, and only when something is mounted is a path turned into one: a narrow string of a wide path is the ANSI code page on Windows and throws for a name it lacks.
    const bool mounts = AssetIO::HasMounts();
    const auto utf8 = [](const std::filesystem::path& path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    };
    if (mounts && AssetIO::MountedFolder(utf8(folder))) {
        ec.clear();
        for (const std::string& name : AssetIO::MountedFiles(utf8(folder), false)) {
            const std::filesystem::path path = folder / std::filesystem::path(std::u8string(name.begin(), name.end())).filename();
            if (path.extension() != ".json") continue;
            if (std::find(files.begin(), files.end(), path) == files.end()) files.push_back(path);
        }
    }
    if (ec) {
        error = "the folder " + folder.string() + " cannot be read: " + ec.message();
        return false;
    }
    std::sort(files.begin(), files.end());
    for (const std::filesystem::path& path : files) {
        std::string problem;
        std::string text;
        if (mounts && AssetIO::Mounted(utf8(path))) {
            std::vector<std::uint8_t> bytes;
            if (AssetIO::Read(utf8(path), bytes, problem)) text.assign(bytes.begin(), bytes.end());
        } else {
            std::ifstream file(path, std::ios::binary);
            if (!file.is_open()) problem = "it cannot be opened";
            else text.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        }
        if (problem.empty()) (void)Add(text, problem);
        if (!problem.empty() && error.empty()) error = path.filename().string() + ": " + problem;
    }
    return error.empty();
}

std::vector<std::string> StringTable::Languages() const {
    std::vector<std::string> out;
    for (const auto& [key, language] : m_languages) out.push_back(language.tag);
    std::sort(out.begin(), out.end());
    return out;
}

const StringTable::Entries* StringTable::Of(std::string_view language) const {
    const auto found = m_languages.find(Locale::Folded(language));
    return found != m_languages.end() ? &found->second.entries : nullptr;
}

const StringTable::Entry* StringTable::Find(std::string_view language, std::string_view key, std::string* foundIn) const {
    const std::string whole = Locale::Folded(language);
    const std::string subtag = Locale::LanguageOf(language);
    for (const std::string* at : {&whole, &subtag}) {
        const auto found = m_languages.find(*at);
        if (found == m_languages.end()) continue;
        const auto entry = found->second.entries.find(key);
        if (entry == found->second.entries.end()) continue;
        if (foundIn != nullptr) *foundIn = found->second.tag;
        return &entry->second;
    }
    const auto english = m_languages.find(std::string_view("en"));
    if (english == m_languages.end()) return nullptr;
    const auto entry = english->second.entries.find(key);
    if (entry == english->second.entries.end()) return nullptr;
    if (foundIn != nullptr) *foundIn = english->second.tag;
    return &entry->second;
}

std::optional<std::string> StringTable::Template(std::string_view language, std::string_view key, const std::vector<TextArg>& args) const {
    std::string foundIn;
    const Entry* entry = Find(language, key, &foundIn);
    const std::string wanted = Locale::Folded(language);
    if (entry == nullptr || Locale::LanguageOf(foundIn) != Locale::LanguageOf(wanted)) {
        if (m_missing.emplace(wanted, std::string(key)).second) {
            SUPERSONIC_LOG_WARN("Localisation") << "No \"" << key << "\" in the " << wanted << " strings; "
                                               << (entry != nullptr ? "showing the English one." : "showing the key.") << std::endl;
        }
    }
    if (entry == nullptr) return std::nullopt;
    return entry->forms.empty() ? entry->text : formFor(*entry, foundIn, args);
}

std::string StringTable::Text(std::string_view language, std::string_view key, const std::vector<TextArg>& args) const {
    const std::optional<std::string> text = Template(language, key, args);
    return text ? Format(*text, args) : std::string(key);
}

std::string StringTable::Format(std::string_view text, const std::vector<TextArg>& args) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t at = 0; at < text.size(); ++at) {
        const char c = text[at];
        if ((c == '{' || c == '}') && at + 1 < text.size() && text[at + 1] == c) {
            out += c;
            ++at;
            continue;
        }
        const std::size_t close = c == '{' ? text.find('}', at + 1) : std::string_view::npos;
        if (close == std::string_view::npos) {
            out += c;
            continue;
        }
        const std::string_view name = text.substr(at + 1, close - at - 1);
        const TextArg* found = nullptr;
        for (const TextArg& arg : args) {
            if (arg.name == name) {
                found = &arg;
                break;
            }
        }
        if (found == nullptr && !name.empty() && name.size() <= 9 && std::all_of(name.begin(), name.end(), [](char d) { return d >= '0' && d <= '9'; })) {
            const std::size_t place = std::stoul(std::string(name));
            if (place >= 1 && place <= args.size()) found = &args[place - 1];
        }
        if (found != nullptr) {
            out += found->value;
            at = close;
        } else {
            out += c;
        }
    }
    return out;
}

bool StringTable::IsTableFile(const std::string& path) {
    const std::unique_ptr<std::istream> file = AssetIO::Open(path, std::ios::binary);
    if (!file) return false;
    const std::string text((std::istreambuf_iterator<char>(*file)), std::istreambuf_iterator<char>());
    if (LooksLikeTable(text)) return true;
    Json::Value root;
    std::string error;
    if (!Json::Parse(std::string(withoutByteOrderMark(text)), root, error)) {
        SUPERSONIC_LOG_WARN("Localisation") << path << " cannot be read as JSON (" << error << "), so it is not taken for a string table." << std::endl;
    }
    return false;
}

bool StringTable::LooksLikeTable(std::string_view json) {
    Json::Value root;
    std::string error;
    json = withoutByteOrderMark(json);
    if (Json::Parse(std::string(json), root, error)) return root.IsObject() && root["language"].IsString() && root["strings"].IsObject();
    // A file that cannot be parsed and names both is one of the engine's tables with a mistake in it (a translator's trailing comma, a file cut short): LoadFolder
    // says what is wrong with it, where answering no would turn the game's strings off without a word.
    return json.find("\"language\"") != std::string_view::npos && json.find("\"strings\"") != std::string_view::npos;
}

} // namespace Supersonic
