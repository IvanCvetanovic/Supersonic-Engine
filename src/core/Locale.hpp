#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Supersonic {

// The language of the player's system, and which of a game's languages to show (HU4). Presentation only: nothing here is asked inside a tick.
namespace Locale {

// The language subtag: what stands before the first of `_ - . @`, lowercased. "pt_BR.UTF-8" is "pt", "de-AT" is "de".
std::string LanguageOf(std::string_view tag);

// Whether `tag` is written right to left (HU5): by its script subtag when it has one (Arab, Hebr, Syrc, Thaa, Nkoo, Adlm, Rohg), else by its language.
bool IsRightToLeft(std::string_view tag);

// `tag` as two spellings of one tag compare: lowercased, with '_' written '-' ("pt_BR" and "pt-br" are one).
std::string Folded(std::string_view tag);

// A tag made of a POSIX locale name: the language lowercased, the territory uppercased, joined by '-'. "pt_BR.UTF-8" is "pt-BR", "sr_RS@latin" is "sr-RS".
// "" for "C", "POSIX", an empty name and a name with no two or three letter language in it.
std::string TagOf(std::string_view posixName);

// The POSIX order: the locale that holds (LC_ALL, else LC_MESSAGES, else LANG), with LANGUAGE's colon list before it unless that locale is C or POSIX, as
// glibc reads it. Tags, most wanted first, without repeats.
std::vector<std::string> FromPosixEnvironment(std::string_view lcAll, std::string_view lcMessages, std::string_view lang, std::string_view language);

// What Windows's GetUserPreferredUILanguages answers: names separated by NUL, ended by an empty one. A name with anything but letters, digits and '-' is left out.
std::vector<std::string> FromWindowsList(std::u16string_view list);

// The system's preferred languages, most wanted first. Empty where there is nothing to ask (Android and iOS: their queries are not built).
std::vector<std::string> SystemLanguages();

// Which of `supported` to show: `saved` when the list has it, else the first of `system` that it has, else "en". A tag matches whole (Folded) before it
// matches by its language subtag; the answer is spelt as `supported` spells it.
std::string Pick(const std::vector<std::string>& supported, const std::optional<std::string>& saved, const std::vector<std::string>& system);

} // namespace Locale

} // namespace Supersonic
