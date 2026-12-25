// Tests for localisation (HU4): the system language query (core/Locale.hpp), plural rules (core/PluralRules.hpp), string tables (core/StringTable.hpp,
// core/Localisation.hpp), the keys UI components carry and what draws them, the script calls, the loading of a game's tables and the checker.
//
// No device and no window. WORKING_DIRECTORY is the repository root (tests/CMakeLists.txt).

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/GameRuntime.hpp"
#include "core/HeadlessRun.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SimulationHost.hpp"
#include "core/EntityIds.hpp"
#include "core/Locale.hpp"
#include "core/Log.hpp"
#include "core/PluralRules.hpp"
#include "core/SceneSerializer.hpp"
#include "core/UICanvas.hpp"
#include "core/UISystem.hpp"

#include "imgui.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

using namespace Supersonic;

namespace {

std::string joined(const std::vector<std::string>& list) {
    std::string out;
    for (const std::string& item : list) out += (out.empty() ? "" : ",") + item;
    return out;
}

void same(const std::string& got, const std::string& want, const char* what, const char* file, int line) {
    ::test::report(got == want, what, file, line, "got '" + got + "', expected '" + want + "'");
}
#define SAME(a, b) same((a), (b), #a " == " #b, __FILE__, __LINE__)

} // namespace

// ============================================ Locale ===================================================================================

static void testTheLanguageSubtagIsWhatStandsBeforeTheFirstSeparator() {
    SAME(Locale::LanguageOf("pt_BR.UTF-8"), "pt");
    SAME(Locale::LanguageOf("de-AT"), "de");
    SAME(Locale::LanguageOf("sr@latin"), "sr");
    SAME(Locale::LanguageOf("ja.eucJP"), "ja");
    SAME(Locale::LanguageOf("EN"), "en");
    SAME(Locale::LanguageOf(""), "");
}

static void testAPosixNameMakesATag() {
    SAME(Locale::TagOf("pt_BR.UTF-8"), "pt-BR");
    SAME(Locale::TagOf("de_DE@euro"), "de-DE");
    SAME(Locale::TagOf("JA_jp"), "ja-JP");
    SAME(Locale::TagOf("fr"), "fr");
    SAME(Locale::TagOf("es_419"), "es-419");
    SAME(Locale::TagOf("C"), "");
    SAME(Locale::TagOf("C.UTF-8"), "");
    SAME(Locale::TagOf("POSIX"), "");
    SAME(Locale::TagOf(""), "");
    SAME(Locale::TagOf("_DE"), "");
}

static void testThePosixEnvironmentIsReadInItsOrder() {
    SAME(joined(Locale::FromPosixEnvironment("", "", "de_DE.UTF-8", "")), "de-DE");
    SAME(joined(Locale::FromPosixEnvironment("", "fr_FR", "de_DE", "")), "fr-FR");
    SAME(joined(Locale::FromPosixEnvironment("it_IT", "fr_FR", "de_DE", "")), "it-IT");
    // LANGUAGE comes first, and the locale that holds is after it, once.
    SAME(joined(Locale::FromPosixEnvironment("", "", "pt_BR.UTF-8", "ru:uk_UA:pt_BR")), "ru,uk-UA,pt-BR");
    // In the C locale LANGUAGE says nothing (glibc), and an unset environment is the C locale.
    SAME(joined(Locale::FromPosixEnvironment("C", "", "de_DE", "ru")), "");
    SAME(joined(Locale::FromPosixEnvironment("", "", "C.UTF-8", "ru")), "");
    SAME(joined(Locale::FromPosixEnvironment("", "", "", "ru")), "");
}

static void testAWindowsListIsSplitAtItsNuls() {
    const std::u16string list(u"de-DE\0en-US\0zh-Hans-CN\0\0", 23);
    SAME(joined(Locale::FromWindowsList(list)), "de-DE,en-US,zh-Hans-CN");
    SAME(joined(Locale::FromWindowsList(std::u16string_view(u"\0\0", 2))), "");
    // A name that is no tag (here a space, and a letter that is not ASCII) is left out, not mangled.
    SAME(joined(Locale::FromWindowsList(std::u16string_view(u"a b\0\u00e9t\0fr-FR\0\0", 14))), "fr-FR");
    // A list with no closing NUL still ends.
    SAME(joined(Locale::FromWindowsList(std::u16string_view(u"it-IT", 5))), "it-IT");
}

static void testTheShownLanguageIsSavedThenSystemThenEnglish() {
    const std::vector<std::string> ours = {"de", "en", "es", "pt", "ru"};
    SAME(Locale::Pick(ours, std::nullopt, {"pt-PT", "de-DE"}), "pt");
    SAME(Locale::Pick(ours, std::nullopt, {"nl-NL", "es-AR"}), "es");
    SAME(Locale::Pick(ours, std::nullopt, {"nl-NL"}), "en");
    SAME(Locale::Pick(ours, std::nullopt, {}), "en");
    SAME(Locale::Pick(ours, std::optional<std::string>("ru"), {"de-DE"}), "ru");
    SAME(Locale::Pick(ours, std::optional<std::string>("RU-ru"), {"de-DE"}), "ru");
    // A saved language the game no longer ships falls through to the system's.
    SAME(Locale::Pick(ours, std::optional<std::string>("ko"), {"de-DE"}), "de");
    // A whole tag wins over a subtag match standing earlier in the supported list.
    SAME(Locale::Pick({"pt", "pt-BR"}, std::nullopt, {"pt-BR"}), "pt-BR");
    SAME(Locale::Pick({"pt-BR", "de"}, std::nullopt, {"pt-PT"}), "pt-BR");
}

// ============================================ Plural rules =============================================================================

namespace {

// The numbers a row below is answered at, in order.
const char* const kNumbers[] = {"0", "1", "2", "3", "4", "5", "10", "11", "12", "14", "21", "22", "25", "100", "101", "102", "111", "112", "1000000", "1.5", "1.0"};

char code(PluralCategory category) {
    switch (category) {
        case PluralCategory::Zero: return 'z';
        case PluralCategory::One: return 'o';
        case PluralCategory::Two: return 't';
        case PluralCategory::Few: return 'f';
        case PluralCategory::Many: return 'm';
        case PluralCategory::Other: return 'x';
    }
    return '?';
}

std::string answers(const std::string& language) {
    std::string out;
    for (const char* number : kNumbers) out += code(PluralOf(language, number));
    return out;
}

} // namespace

static void testThePluralRulesAtTheBoundaryNumbers() {
    //                                             0 1 2 3 4 5 10 11 12 14 21 22 25 100 101 102 111 112 1e6 1.5 1.0  (CLDR cardinal)
    const struct { const char* language; const char* expected; } rows[] = {
        {"en", "xoxxxxxxxxxxxxxxxxxxx"},
        {"de", "xoxxxxxxxxxxxxxxxxxxx"},
        {"es", "xoxxxxxxxxxxxxxxxxmxo"},
        {"it", "xoxxxxxxxxxxxxxxxxmxx"},
        {"pt", "ooxxxxxxxxxxxxxxxxmoo"},
        {"fr", "ooxxxxxxxxxxxxxxxxmoo"},
        {"tr", "xoxxxxxxxxxxxxxxxxxxo"},
        {"ru", "mofffmmmmmofmmofmmmxx"},
        {"uk", "mofffmmmmmofmmofmmmxx"},
        {"ja", "xxxxxxxxxxxxxxxxxxxxx"},
        {"ar", "zotffffmmmmmmxxxmmxxo"},
    };
    for (const auto& row : rows) SAME(answers(row.language), row.expected);
    CHECK_EQ(sizeof(rows) / sizeof(rows[0]), std::size_t{11});
    // Only the language subtag counts, and a language with no rule here reads as English.
    SAME(answers("ru-RU"), answers("ru"));
    SAME(answers("PT_br"), answers("pt"));
    SAME(answers("zh-Hans"), answers("en"));
    SAME(answers("nl"), answers("en"));
    // The control: the rules are not one rule. Russian takes "one" for 21 where English does not, and Arabic's few and many stand at 3 and 11.
    CHECK(PluralOf("ru", "21") == PluralCategory::One && PluralOf("en", "21") == PluralCategory::Other);
    CHECK(PluralOf("ar", "3") == PluralCategory::Few && PluralOf("ar", "11") == PluralCategory::Many && PluralOf("ar", "103") == PluralCategory::Few);
}

static void testThePluralNumberIsReadAsItIsWritten() {
    CHECK(PluralOf("en", "-1") == PluralCategory::One);
    CHECK(PluralOf("ru", "-21") == PluralCategory::One);
    CHECK(PluralOf("en", "+1") == PluralCategory::One);
    CHECK(PluralOf("fr", "0.0") == PluralCategory::One);
    CHECK(PluralOf("ar", "0.0") == PluralCategory::Zero);
    CHECK(PluralOf("ar", "3.5") == PluralCategory::Other);
    // Beyond 64 bits the digits still say.
    CHECK(PluralOf("ru", "100000000000000000000001") == PluralCategory::One);
    CHECK(PluralOf("es", "1000000000000000000000000") == PluralCategory::Many);
    CHECK(PluralOf("en", "00001") == PluralCategory::One);
    for (const char* text : {"", "abc", "1,5", "1.", ".5", "--1", "1e6", " 1", "1 ", "-", "1.2.3"}) {
        CHECK_MSG(PluralOf("en", text) == PluralCategory::Other, std::string("not a number: ") + text);
        CHECK_MSG(PluralOf("ar", text) == PluralCategory::Other, std::string("not a number: ") + text);
    }
}

static void testTheCategoriesATableShouldHaveAreThoseItsNumbersTake() {
    for (const char* language : {"en", "de", "es", "it", "pt", "fr", "tr", "ru", "uk", "ja", "ar"}) {
        std::vector<PluralCategory> wanted;
        bool seen[6] = {};
        for (int number = 0; number < 1000; ++number) seen[static_cast<int>(PluralOf(language, std::to_string(number)))] = true;
        seen[static_cast<int>(PluralCategory::Other)] = true;
        for (int i = 0; i < 6; ++i) {
            if (seen[i]) wanted.push_back(static_cast<PluralCategory>(i));
        }
        CHECK_MSG(PluralCategoriesOf(language) == wanted, language);
    }
    CHECK_EQ(PluralCategoriesOf("ru").size(), std::size_t{4});
    CHECK_EQ(PluralCategoriesOf("ar").size(), std::size_t{6});
    CHECK_EQ(PluralCategoriesOf("ja").size(), std::size_t{1});
}

static void testTheCategoryNamesGoBothWays() {
    for (int i = 0; i < 6; ++i) {
        const auto category = static_cast<PluralCategory>(i);
        const auto back = PluralCategoryFromName(PluralCategoryName(category));
        CHECK_MSG(back && *back == category, PluralCategoryName(category));
    }
    SAME(std::string(PluralCategoryName(PluralCategory::Few)), "few");
    CHECK(!PluralCategoryFromName("Few").has_value());
    CHECK(!PluralCategoryFromName("").has_value());
}

static void runTests() {
    testTheLanguageSubtagIsWhatStandsBeforeTheFirstSeparator();
    testAPosixNameMakesATag();
    testThePosixEnvironmentIsReadInItsOrder();
    testAWindowsListIsSplitAtItsNuls();
    testTheShownLanguageIsSavedThenSystemThenEnglish();
    testThePluralRulesAtTheBoundaryNumbers();
    testThePluralNumberIsReadAsItIsWritten();
    testTheCategoriesATableShouldHaveAreThoseItsNumbersTake();
    testTheCategoryNamesGoBothWays();
}

TEST_MAIN("test_localisation", 280)
