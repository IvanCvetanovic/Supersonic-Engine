#include "core/Locale.hpp"

#include <algorithm>
#include <cstdlib>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace Supersonic::Locale {

namespace {

bool isAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool isDigit(char c) { return c >= '0' && c <= '9'; }
char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
char upper(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; }

std::string lowered(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), lower);
    return out;
}

bool all(std::string_view text, bool (*is)(char)) { return std::all_of(text.begin(), text.end(), is); }

void addOnce(std::vector<std::string>& list, std::string tag) {
    if (tag.empty() || std::find(list.begin(), list.end(), tag) != list.end()) return;
    list.push_back(std::move(tag));
}

// The first of `supported` that `wanted` names: the whole tag first, then the language subtag.
const std::string* match(const std::vector<std::string>& supported, const std::string& wanted) {
    const std::string whole = Folded(wanted);
    for (const std::string& have : supported) {
        if (Folded(have) == whole) return &have;
    }
    const std::string language = LanguageOf(wanted);
    if (language.empty()) return nullptr;
    for (const std::string& have : supported) {
        if (LanguageOf(have) == language) return &have;
    }
    return nullptr;
}

} // namespace

bool IsRightToLeft(std::string_view tag) {
    // A script subtag (four letters, after the language) decides by itself: az-Arab is read from the right and ar-Latn is not.
    for (std::size_t at = tag.find_first_of("_-"); at != std::string_view::npos; at = tag.find_first_of("_-", at + 1)) {
        const std::string_view rest = tag.substr(at + 1);
        const std::string_view subtag = rest.substr(0, rest.find_first_of("_-.@"));
        if (subtag.size() == 4 && all(subtag, isAlpha)) {
            const std::string script = lowered(subtag);
            for (const std::string_view rightToLeft : {"arab", "hebr", "syrc", "thaa", "nkoo", "adlm", "rohg"}) {
                if (script == rightToLeft) return true;
            }
            return false;
        }
    }
    const std::string language = LanguageOf(tag);
    for (const std::string_view rightToLeft : {"ar", "arc", "ckb", "dv", "fa", "he", "iw", "ji", "ps", "sd", "ug", "ur", "yi"}) {
        if (language == rightToLeft) return true;
    }
    return false;
}

std::string Folded(std::string_view tag) {
    std::string out = lowered(tag);
    std::replace(out.begin(), out.end(), '_', '-');
    return out;
}

std::string LanguageOf(std::string_view tag) {
    return lowered(tag.substr(0, tag.find_first_of("_-.@")));
}

std::string TagOf(std::string_view posixName) {
    const std::string_view name = posixName.substr(0, posixName.find_first_of(".@"));
    const std::size_t separator = name.find_first_of("_-");
    const std::string_view language = name.substr(0, separator);
    if (language.size() < 2 || language.size() > 3 || !all(language, isAlpha)) return {};
    std::string tag = lowered(language);
    if (separator == std::string_view::npos) return tag;
    const std::string_view territory = name.substr(separator + 1);
    if ((territory.size() == 2 && all(territory, isAlpha)) || (territory.size() == 3 && all(territory, isDigit))) {
        tag += '-';
        for (const char c : territory) tag += upper(c);
    }
    return tag;
}

std::vector<std::string> FromPosixEnvironment(std::string_view lcAll, std::string_view lcMessages, std::string_view lang, std::string_view language) {
    const std::string_view held = !lcAll.empty() ? lcAll : !lcMessages.empty() ? lcMessages : lang;
    const std::string holds = TagOf(held);
    std::vector<std::string> out;
    if (holds.empty()) return out;
    while (!language.empty()) {
        const std::size_t colon = language.find(':');
        addOnce(out, TagOf(language.substr(0, colon)));
        language = colon == std::string_view::npos ? std::string_view() : language.substr(colon + 1);
    }
    addOnce(out, holds);
    return out;
}

std::vector<std::string> FromWindowsList(std::u16string_view list) {
    std::vector<std::string> out;
    while (!list.empty()) {
        const std::size_t end = list.find(u'\0');
        const std::u16string_view name = list.substr(0, end);
        if (name.empty()) break;
        std::string tag;
        for (const char16_t c : name) {
            const char narrow = c < 128 ? static_cast<char>(c) : '\0';
            if (!isAlpha(narrow) && !isDigit(narrow) && narrow != '-') {
                tag.clear();
                break;
            }
            tag += narrow;
        }
        addOnce(out, std::move(tag));
        list = end == std::u16string_view::npos ? std::u16string_view() : list.substr(end + 1);
    }
    return out;
}

std::vector<std::string> SystemLanguages() {
#if defined(_WIN32)
    ULONG count = 0;
    ULONG length = 0;
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr, &length) || length == 0) return {};
    std::wstring buffer(length, L'\0');
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, buffer.data(), &length)) return {};
    return FromWindowsList(std::u16string(buffer.begin(), buffer.end()));
#else
    const auto env = [](const char* name) -> std::string_view {
        const char* value = std::getenv(name);
        return value != nullptr ? std::string_view(value) : std::string_view();
    };
    return FromPosixEnvironment(env("LC_ALL"), env("LC_MESSAGES"), env("LANG"), env("LANGUAGE"));
#endif
}

std::string Pick(const std::vector<std::string>& supported, const std::optional<std::string>& saved, const std::vector<std::string>& system) {
    if (saved) {
        if (const std::string* have = match(supported, *saved)) return *have;
    }
    for (const std::string& wanted : system) {
        if (const std::string* have = match(supported, wanted)) return *have;
    }
    return "en";
}

} // namespace Supersonic::Locale
