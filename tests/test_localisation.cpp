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
#include "core/StringCheck.hpp"
#include "core/EntityIds.hpp"
#include "core/Locale.hpp"
#include "core/Localisation.hpp"
#include "core/Log.hpp"
#include "core/PluralRules.hpp"
#include "core/SceneSerializer.hpp"
#include "core/StringTable.hpp"
#include "core/TouchControls.hpp"
#include "core/UICanvas.hpp"
#include "core/UISystem.hpp"

#include "imgui.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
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

// ============================================ String tables ============================================================================

namespace {

const char* const kEnglish = R"({"language": "en", "strings": {
    "menu.play": "Play",
    "hud.score": "Score: {score}",
    "hud.coins": {"one": "{count} coin", "other": "{count} coins"},
    "hud.lives": {"one": "{count} life", "other": "{count} lives"},
    "pieces": {"one": "{1} piece", "other": "{1} pieces"},
    "only.en": "English only",
    "swap": "{2} before {1}",
    "braces": "{{not}} {unknown} {"
}})";
const char* const kGerman = R"({"language": "de", "strings": {"menu.play": "Spielen", "hud.coins": {"one": "{count} Münze", "other": "{count} Münzen"}}})";
const char* const kRussian = R"({"language": "ru", "strings": {"hud.coins": {"one": "{count} монета", "few": "{count} монеты", "many": "{count} монет"}}})";
const char* const kBrazilian = R"({"language": "pt-BR", "strings": {"menu.play": "Jogar"}})";

StringTable sample() {
    StringTable table;
    std::string error;
    for (const char* text : {kEnglish, kGerman, kRussian, kBrazilian}) CHECK_MSG(table.Add(text, error), error);
    return table;
}

std::size_t warningsNaming(const std::string& what) {
    std::size_t count = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.level == Log::Level::Warning && entry.message.find(what) != std::string::npos) ++count;
    }
    return count;
}

} // namespace

static void testTheFallbackChainEndsAtTheKey() {
    const StringTable table = sample();
    SAME(joined(table.Languages()), "de,en,pt-BR,ru");
    SAME(table.Text("de", "menu.play", {}), "Spielen");
    SAME(table.Text("de-AT", "menu.play", {}), "Spielen");
    SAME(table.Text("DE", "menu.play", {}), "Spielen");
    SAME(table.Text("pt-br", "menu.play", {}), "Jogar");
    SAME(table.Text("de", "only.en", {}), "English only");
    SAME(table.Text("fr", "menu.play", {}), "Play");
    SAME(table.Text("de", "nope.key", {}), "nope.key");
    std::string foundIn;
    CHECK(table.Find("de-AT", "menu.play", &foundIn) != nullptr && foundIn == "de");
    CHECK(table.Find("ru", "only.en", &foundIn) != nullptr && foundIn == "en");
    CHECK(table.Find("ru", "nope.key") == nullptr);
    CHECK(table.Of("ru") != nullptr && table.Of("ru")->size() == 1 && table.Of("RU") != nullptr && table.Of("fr") == nullptr);
}

static void testPlaceholdersAreByNameOrPlace() {
    const StringTable table = sample();
    SAME(table.Text("en", "hud.score", {{"score", "12"}}), "Score: 12");
    SAME(table.Text("en", "swap", {{"a", "1st"}, {"b", "2nd"}}), "2nd before 1st");
    SAME(table.Text("en", "braces", {}), "{not} {unknown} {");
    SAME(StringTable::Format("{a}{a} {3} } {", {{"a", "x"}}), "xx {3} } {");
    SAME(StringTable::Format("{0} {1}", {{"a", "x"}}), "{0} x");
    // A value is put in once and never read again as a placeholder.
    SAME(StringTable::Format("{a}", {{"a", "{b}"}, {"b", "no"}}), "{b}");
    SAME(StringTable::Format("{1}", {{"1", "named"}}), "named");
}

static void testAPluralStringIsPickedByTheCountUnderItsOwnRule() {
    const StringTable table = sample();
    const auto coins = [&](const char* language, const char* count) { return table.Text(language, "hud.coins", {{"count", count}}); };
    SAME(coins("en", "1"), "1 coin");
    SAME(coins("en", "2"), "2 coins");
    SAME(coins("de", "1"), "1 Münze");
    SAME(coins("ru", "21"), "21 монета");
    SAME(coins("ru", "22"), "22 монеты");
    SAME(coins("ru", "25"), "25 монет");
    SAME(coins("ru", "11"), "11 монет");
    // A category the table has no form for takes "other", and with no "other" the "many" form.
    SAME(coins("ru", "1.5"), "1.5 монет");
    // The rule is that of the language the string was FOUND in: Russian is not asked about an English string (21 would be "one" there).
    SAME(table.Text("ru", "hud.lives", {{"count", "21"}}), "21 lives");
    // The count is the argument named so, else the first.
    SAME(table.Text("en", "hud.coins", {{"x", "5"}, {"count", "1"}}), "1 coin");
    SAME(table.Text("en", "pieces", {{"n", "1"}}), "1 piece");
    SAME(table.Text("en", "pieces", {{"n", "7"}}), "7 pieces");
    SAME(table.Text("en", "hud.coins", {}), "{count} coins");
}

static void testAMissingKeyIsSaidOncePerKeyAndLanguage() {
    const StringTable table = sample();
    CHECK_EQ(table.MissingCount(), std::size_t{0});
    (void)table.Text("de", "only.en", {});
    CHECK_EQ(table.MissingCount(), std::size_t{1});
    const std::size_t said = warningsNaming("only.en");
    CHECK(said >= 1);
    (void)table.Text("de", "only.en", {});
    (void)table.Text("de", "only.en", {});
    CHECK_EQ(table.MissingCount(), std::size_t{1});
    CHECK_EQ(warningsNaming("only.en"), said);
    // The control: another language says it again, and a key the language has says nothing.
    (void)table.Text("fr", "only.en", {});
    CHECK_EQ(table.MissingCount(), std::size_t{2});
    CHECK_EQ(warningsNaming("only.en"), said + 1);
    (void)table.Text("en", "only.en", {});
    (void)table.Text("de", "menu.play", {});
    CHECK_EQ(table.MissingCount(), std::size_t{2});
    (void)table.Text("de", "nope.key", {});
    CHECK_EQ(table.MissingCount(), std::size_t{3});
}

static void testAWrongTableIsRefusedWhole() {
    StringTable table;
    std::string error;
    const std::pair<const char*, const char*> wrong[] = {
        {"{", "not JSON"},
        {R"(["a"])", "an array"},
        {R"({"strings": {}})", "no language"},
        {R"({"language": "", "strings": {}})", "an empty language"},
        {R"({"language": "en gb", "strings": {}})", "a language with a space"},
        {R"({"language": "en"})", "no strings"},
        {R"({"language": "en", "strings": []})", "strings that are a list"},
        {R"({"language": "en", "strings": {"k": 5}})", "a number for a string"},
        {R"({"language": "en", "strings": {"k": {"sum": "x"}}})", "an unknown plural form"},
        {R"({"language": "en", "strings": {"k": {}}})", "no plural form"},
        {R"({"language": "en", "strings": {"k": {"one": 1}}})", "a form that is a number"},
        {R"({"language": "en", "strings": {"": "x"}})", "an empty key"},
        {R"({"language": "en", "strings": {"k": "a", "k": "b"}})", "a key twice"},
        {"{\"language\": \"en\", \"strings\": {\"k\": \"\xff\"}}", "bytes that are not UTF-8"},
    };
    for (const auto& [text, what] : wrong) {
        error.clear();
        CHECK_MSG(!table.Add(text, error) && !error.empty(), std::string(what) + " was taken");
        CHECK_MSG(table.Empty(), std::string(what) + " left something behind");
    }
    CHECK_MSG(table.Add("\xEF\xBB\xBF{\"language\": \"en\", \"strings\": {\"k\": \"v\"}, \"_note\": \"a translator's\"}", error), error);
    SAME(table.Text("en", "k", {}), "v");
    error.clear();
    CHECK_MSG(!table.Add(R"({"language": "EN", "strings": {"k": "w"}})", error) && error.find("EN") != std::string::npos, "a second table of one language: " + error);
    SAME(table.Text("en", "k", {}), "v");
    CHECK(StringTable::LooksLikeTable(kEnglish));
    for (const char* other : {R"({"menu.play": "Jogar"})", "[]", "nope", R"({"language": 1, "strings": {}})", R"({"language": "en", "strings": "x"})"}) {
        CHECK_MSG(!StringTable::LooksLikeTable(other), other);
    }
}

static fs::path scratch(const std::string& name) {
    const fs::path root = fs::temp_directory_path() / "supersonic_localisation_test" / name;
    fs::remove_all(root);
    fs::create_directories(root);
    return root;
}

static void writeFile(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file << text;
}

static void testAFolderOfTables() {
    const fs::path root = scratch("folder");
    writeFile(root / "en.json", kEnglish);
    writeFile(root / "de.json", kGerman);
    writeFile(root / "notes.txt", "not a table");
    StringTable good;
    std::string error;
    CHECK_MSG(good.LoadFolder(root, error), error);
    SAME(joined(good.Languages()), "de,en");
    writeFile(root / "broken.json", "{");
    StringTable some;
    CHECK(!some.LoadFolder(root, error));
    CHECK_MSG(error.find("broken.json") != std::string::npos, error);
    SAME(joined(some.Languages()), "de,en");
    StringTable none;
    CHECK(!none.LoadFolder(root / "not there", error));
    CHECK(none.Empty());
}

// A translator's trailing comma must not turn a game's strings off without a word: a file that cannot be parsed and names both "language" and "strings" is one of the
// engine's tables with a mistake in it, so it is loaded and the mistake is said. What parses is judged by its shape, so a game's own JSON is still left alone.
static void testABrokenEnglishTableIsSaidAndNotTakenForNoTables() {
    const fs::path root = scratch("broken_english");
    const fs::path english = root / "assets" / "lang" / "en.json";
    const auto exists = [&](const std::string& path) { return fs::exists(root / path); };
    const auto isTable = [&](const std::string& path) { return StringTable::IsTableFile((root / path).string()); };
    const auto resolved = [&] { return GameRuntime::ResolveStringsFolder(GameManifest{}, "", exists, isTable); };

    const std::vector<std::pair<const char*, std::string>> broken{
        {"a trailing comma", R"({"language": "en", "strings": {"menu.play": "Play",}})"},
        {"a key given twice", R"({"language": "en", "strings": {"menu.play": "Play", "menu.play": "Start"}})"},
        {"a byte that is not UTF-8", std::string(R"({"language": "en", "strings": {"menu.play": "Jouer )") + '\xE9' + R"("}})"},
        {"a file cut short", std::string("\xEF\xBB\xBF") + R"({"language": "en", "strings": {"menu.play": "Pl)"},
    };
    for (const auto& [what, text] : broken) {
        writeFile(english, text);
        CHECK_MSG(resolved() == "assets/lang", std::string(what) + ": the folder is still the engine's");
        StringTable table;
        std::string error;
        CHECK_MSG(!table.LoadFolder(root / "assets" / "lang", error) && error.find("en.json: ") == 0, std::string(what) + ": " + error);
    }

    // What parses is judged by what it is, and what cannot be parsed and names no table is left alone, with a warning that says so.
    for (const char* own : {R"({"menu": {"play": "Play"}})", R"([{"language": "en", "strings": {}}])", R"({"language": "en", "strings": ["Play"]})"}) {
        writeFile(english, own);
        CHECK_MSG(resolved().empty(), std::string("a game's own JSON: ") + own);
    }
    Log::Clear();
    writeFile(english, R"({"menu": {"play": "Play",}})");
    CHECK_MSG(resolved().empty(), "a broken file that names no table");
    CHECK_EQ(warningsNaming("en.json"), std::size_t{1});
    Log::Clear();
    writeFile(english, R"({"menu": {"play": "Play"}})");
    CHECK_MSG(resolved().empty() && warningsNaming("en.json") == 0, "a game's own file that parses says nothing");
}

// ============================================ Localisation =============================================================================

static void testLocalisationKeepsTheLanguageATableAnswers() {
    Localisation localisation;
    std::string error;
    CHECK_MSG(localisation.Table().Add(kEnglish, error), error);
    CHECK_MSG(localisation.Table().Add(kGerman, error), error);
    SAME(localisation.Language(), "en");
    CHECK(localisation.SetLanguage("de-AT"));
    SAME(localisation.Language(), "de");
    SAME(localisation.Text("menu.play", {}), "Spielen");
    CHECK(!localisation.SetLanguage("ko"));
    SAME(localisation.Language(), "de");
    CHECK(!localisation.Pinned());
    localisation.Pin();
    CHECK(localisation.Pinned());
}

// --language, a saved setting and a table's "language" may all write a region with '_' where the system writes '-': one tag, or pt_PT would miss the table of pt-PT and
// quietly show the first Portuguese there is.
static void testAnUnderscoreAndAHyphenSpellOneTag() {
    SAME(Locale::Pick({"en", "pt-BR", "pt-PT"}, std::string("pt_PT"), {}), "pt-PT");
    SAME(Locale::Pick({"en", "pt-BR", "pt-PT"}, std::nullopt, {"pt_pt"}), "pt-PT");
    SAME(Locale::Pick({"en", "pt_BR", "pt_PT"}, std::nullopt, {"pt-PT"}), "pt_PT");

    Localisation localisation;
    std::string error;
    CHECK_MSG(localisation.Table().Add(R"({"language": "en", "strings": {"k": "EN"}})", error), error);
    CHECK_MSG(localisation.Table().Add(R"({"language": "pt_BR", "strings": {"k": "BR"}})", error), error);
    CHECK_MSG(localisation.Table().Add(R"({"language": "pt_PT", "strings": {"k": "PT"}})", error), error);
    CHECK(localisation.SetLanguage("pt-PT"));
    SAME(localisation.Language(), "pt_PT");
    SAME(localisation.Text("k", {}), "PT");
    CHECK(localisation.SetLanguage("pt_BR"));
    SAME(localisation.Text("k", {}), "BR");
    SAME(localisation.Table().Text("PT-pt", "k", {}), "PT");
    CHECK(localisation.Table().Of("pt-br") != nullptr);
    CHECK_MSG(!localisation.Table().Add(R"({"language": "pt-PT", "strings": {}})", error) && error.find("already") != std::string::npos,
              "one language, two spellings: " + error);
}

static void testPseudoTextIsLongerAccentedAndKeepsItsPlaceholders() {
    SAME(PseudoText("Spielen"), "[Spíéléñ ~~]");
    SAME(PseudoText("Score: {score}"), "[Sçóré: {score} ~~]");
    SAME(PseudoText("A"), "[Á~]");
    SAME(PseudoText(""), "");
    SAME(PseudoText("{count}"), "[{count}]");
    SAME(PseudoText("{{x}}"), "[{{x}}~]");

    Localisation localisation;
    std::string error;
    CHECK_MSG(localisation.Table().Add(kEnglish, error), error);
    localisation.SetPseudo(true);
    CHECK(localisation.Pseudo());
    SAME(localisation.Text("hud.score", {{"score", "12"}}), "[Sçóré: 12 ~~]");
    SAME(localisation.Text("nope.key", {}), "nope.key");
    localisation.SetPseudo(false);
    SAME(localisation.Text("hud.score", {{"score", "12"}}), "Score: 12");
}

// ============================================ Components and the scene format ==========================================================

namespace {

entt::entity named(entt::registry& registry, const std::string& tag) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, TagComponent{tag});
    EntityIds::Assign(registry, entity);   // as the editor's and the loader's entities have one, so that a second save is the first
    return entity;
}

entt::entity byTag(entt::registry& registry, const std::string& tag) {
    for (const entt::entity entity : registry.view<TagComponent>()) {
        if (registry.get<TagComponent>(entity).tag == tag) return entity;
    }
    return entt::null;
}

std::string shown(const std::vector<TextArg>& args) {
    std::string out;
    for (const TextArg& arg : args) out += arg.name + "=" + arg.value + ";";
    return out;
}

std::string replaced(std::string text, const std::string& what, const std::string& with) {
    const std::size_t at = text.find(what);
    CHECK_MSG(at != std::string::npos, "not in the scene: " + what);
    if (at != std::string::npos) text.replace(at, what.size(), with);
    return text;
}

} // namespace

static void testKeysAndArgumentsGoIntoASceneAndComeBack() {
    entt::registry authored;
    EntityIds::Attach(authored);
    auto& label = authored.emplace<UITextComponent>(named(authored, "Label"));
    label.text = "literal";
    label.textKey = "hud.score";
    label.args = {{"score", "12"}, {"who", "a \"quoted\" \xc3\xa9"}};
    auto& button = authored.emplace<UIButtonComponent>(named(authored, "Button"));
    button.textKey = "menu.play";
    button.args = {{"b", "2"}, {"a", "1"}};
    auto& field = authored.emplace<UITextFieldComponent>(named(authored, "Field"));
    field.text = "typed by the player";
    field.textKey = "name.prompt";
    authored.emplace<UITextComponent>(named(authored, "Plain"));
    auto& toggle = authored.emplace<UIToggleComponent>(named(authored, "Toggle"));
    toggle.label = "literal toggle";
    toggle.textKey = "options.sound";
    toggle.args = {{"state", "on"}};
    auto& touch = authored.emplace<UITouchButtonComponent>(named(authored, "Touch"));
    touch.textKey = "controls.jump";

    const std::string scene = SceneSerializer::SerializeToString(authored);
    entt::registry back;
    EntityIds::Attach(back);
    CHECK_MSG(SceneSerializer::DeserializeFromString(back, scene).ok, scene);
    const UITextComponent* readLabel = back.try_get<UITextComponent>(byTag(back, "Label"));
    const UIButtonComponent* readButton = back.try_get<UIButtonComponent>(byTag(back, "Button"));
    const UITextFieldComponent* readField = back.try_get<UITextFieldComponent>(byTag(back, "Field"));
    CHECK(readLabel != nullptr && readButton != nullptr && readField != nullptr);
    if (readLabel == nullptr || readButton == nullptr || readField == nullptr) return;
    SAME(readLabel->textKey, "hud.score");
    SAME(readLabel->text, "literal");
    SAME(shown(readLabel->args), "score=12;who=a \"quoted\" \xc3\xa9;");
    SAME(readButton->textKey, "menu.play");
    SAME(shown(readButton->args), "b=2;a=1;");   // a placeholder's place in the list is its number, so the order is kept
    SAME(readField->textKey, "name.prompt");
    SAME(readField->text, "typed by the player");
    CHECK(readField->args.empty());
    const UIToggleComponent* readToggle = back.try_get<UIToggleComponent>(byTag(back, "Toggle"));
    const UITouchButtonComponent* readTouch = back.try_get<UITouchButtonComponent>(byTag(back, "Touch"));
    CHECK(readToggle != nullptr && readTouch != nullptr);
    if (readToggle != nullptr && readTouch != nullptr) {
        SAME(readToggle->textKey, "options.sound");
        SAME(readToggle->label, "literal toggle");
        SAME(shown(readToggle->args), "state=on;");
        SAME(readTouch->textKey, "controls.jump");
        CHECK(readTouch->args.empty());
    }
    const UITextComponent* plain = back.try_get<UITextComponent>(byTag(back, "Plain"));
    CHECK(plain != nullptr && plain->textKey.empty() && plain->args.empty());
    SAME(SceneSerializer::SerializeToString(back), scene);

    // A list with something else in it: the pairs of strings are read, the rest is passed over.
    const std::string muddled = replaced(scene, R"([["b", "2"], ["a", "1"]])", R"([["b", "2"], ["a"], 5, ["c", 3], ["a", "1"]])");
    entt::registry loose;
    EntityIds::Attach(loose);
    CHECK(SceneSerializer::DeserializeFromString(loose, muddled).ok);
    const UIButtonComponent* kept = loose.try_get<UIButtonComponent>(byTag(loose, "Button"));
    CHECK(kept != nullptr);
    if (kept != nullptr) SAME(shown(kept->args), "b=2;a=1;");
}

static void testAComponentWithNoKeySavesWhatItAlwaysDid() {
    entt::registry registry;
    EntityIds::Attach(registry);
    registry.emplace<UITextComponent>(named(registry, "Label"));
    registry.emplace<UIButtonComponent>(named(registry, "Button"));
    registry.emplace<UITextFieldComponent>(named(registry, "Field"));
    registry.emplace<UIToggleComponent>(named(registry, "Toggle"));
    registry.emplace<UITouchButtonComponent>(named(registry, "Touch"));
    const std::string scene = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(scene.find("\"TextKey\"") == std::string::npos && scene.find("\"Args\"") == std::string::npos, scene);
}

// ============================================ What draws it ============================================================================

namespace {

// A context with no graphics backend (test_uitext's): RendererHasTextures is the whole of what a backend has to provide for the draw data to be made on the CPU.
struct HeadlessImGui {
    HeadlessImGui() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1920.0f, 1080.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
    }
    ~HeadlessImGui() { ImGui::DestroyContext(); }
    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;
};

const UIRect kScreen{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)};

// Where the ink of one colour is in the last frame's draw data.
struct Ink {
    float minX{1e9f}, maxX{-1e9f};
    int vertices{0};
    float width() const { return vertices > 0 ? maxX - minX : 0.0f; }
};

Ink inkOf(ImU32 colour) {
    Ink out;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        for (const ImDrawVert& vertex : data->CmdLists[list]->VtxBuffer) {
            if (vertex.col != colour) continue;
            out.minX = std::min(out.minX, vertex.pos.x);
            out.maxX = std::max(out.maxX, vertex.pos.x);
            ++out.vertices;
        }
    }
    return out;
}

constexpr ImU32 kTextColour = IM_COL32(11, 222, 33, 255);
constexpr ImU32 kButtonColour = IM_COL32(33, 11, 222, 255);
constexpr ImU32 kFieldColour = IM_COL32(222, 33, 11, 255);
constexpr ImU32 kToggleColour = IM_COL32(44, 144, 244, 255);
constexpr ImU32 kTouchColour = IM_COL32(244, 144, 44, 255);

glm::vec4 toVec4(ImU32 color) {
    return glm::vec4(static_cast<float>((color >> IM_COL32_R_SHIFT) & 0xFF) / 255.0f, static_cast<float>((color >> IM_COL32_G_SHIFT) & 0xFF) / 255.0f,
                     static_cast<float>((color >> IM_COL32_B_SHIFT) & 0xFF) / 255.0f, static_cast<float>((color >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f);
}

void draw(entt::registry& registry) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(1920.0f, 1080.0f));
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);
    UICanvas::UIPointer pointer;
    pointer.position = glm::vec2(-4000.0f);
    UISystem::Render(registry, kScreen, pointer, UICanvas::UIKeyboard{}, glm::mat4(1.0f));
    ImGui::End();
    ImGui::Render();
}

// A label, a caption and an empty field's placeholder, each in its own colour, so that each can be measured.
struct Screen {
    entt::registry registry;
    entt::entity label{entt::null}, button{entt::null}, field{entt::null};
};

void build(Screen& screen) {
    screen.label = screen.registry.create();
    auto& label = screen.registry.emplace<UITextComponent>(screen.label);
    label.text = "literal";
    label.color = toVec4(kTextColour);
    label.shadow = false;
    screen.button = screen.registry.create();
    auto& button = screen.registry.emplace<UIButtonComponent>(screen.button);
    button.label = "literal";
    button.textColor = toVec4(kButtonColour);
    button.offset = glm::vec2(0.0f, 200.0f);
    button.size = glm::vec2(900.0f, 64.0f);
    screen.field = screen.registry.create();
    auto& field = screen.registry.emplace<UITextFieldComponent>(screen.field);
    field.placeholder = "literal";
    field.placeholderColor = toVec4(kFieldColour);
    field.textColor = toVec4(kFieldColour);
    field.offset = glm::vec2(0.0f, 400.0f);
    field.size = glm::vec2(900.0f, 56.0f);
}

struct Widths {
    float label, button, field;
};

Widths widths(Screen& screen) {
    draw(screen.registry);
    return {inkOf(kTextColour).width(), inkOf(kButtonColour).width(), inkOf(kFieldColour).width()};
}

// The same elements with the literal set to `text`: what drawing that very string measures.
Widths literalWidths(const std::string& text) {
    Screen reference;
    build(reference);
    reference.registry.get<UITextComponent>(reference.label).text = text;
    reference.registry.get<UIButtonComponent>(reference.button).label = text;
    reference.registry.get<UITextFieldComponent>(reference.field).placeholder = text;
    return widths(reference);
}

bool alike(const Widths& a, const Widths& b) {
    return std::abs(a.label - b.label) < 0.01f && std::abs(a.button - b.button) < 0.01f && std::abs(a.field - b.field) < 0.01f;
}

std::string shownWidths(const Widths& w) { return std::to_string(w.label) + " " + std::to_string(w.button) + " " + std::to_string(w.field); }

const char* const kUiEnglish = R"({"language": "en", "strings": {"menu.play": "Play", "blank": "", "long": "one two three"}})";
const char* const kUiGerman = R"({"language": "de", "strings": {"menu.play": "Spiel jetzt starten", "long": "eins zwei drei vier fünf sechs sieben acht neun zehn elf zwölf"}})";

Localisation& publish(entt::registry& registry) {
    Localisation& localisation = registry.ctx().emplace<Localisation>();
    std::string error;
    CHECK_MSG(localisation.Table().Add(kUiEnglish, error), error);
    CHECK_MSG(localisation.Table().Add(kUiGerman, error), error);
    return localisation;
}

void keyAll(Screen& screen, const std::string& key) {
    screen.registry.get<UITextComponent>(screen.label).textKey = key;
    screen.registry.get<UIButtonComponent>(screen.button).textKey = key;
    screen.registry.get<UITextFieldComponent>(screen.field).textKey = key;
}

} // namespace

static void testAKeyedElementDrawsTheCurrentLanguagesString() {
    HeadlessImGui imgui;
    const Widths literal = literalWidths("literal");
    CHECK(literal.label > 0.0f && literal.button > 0.0f && literal.field > 0.0f);

    Screen screen;
    build(screen);
    keyAll(screen, "menu.play");
    // The control: with no Localisation in the registry, the literal draws and the key says nothing.
    CHECK_MSG(alike(widths(screen), literal), "with no table: " + shownWidths(widths(screen)));

    Localisation& localisation = publish(screen.registry);
    const Widths english = widths(screen);
    CHECK_MSG(alike(english, literalWidths("Play")), shownWidths(english));
    CHECK(localisation.SetLanguage("de"));
    const Widths german = widths(screen);
    CHECK_MSG(alike(german, literalWidths("Spiel jetzt starten")), shownWidths(german));
    CHECK(german.label > english.label * 2.0f && german.button > english.button * 2.0f && german.field > english.field * 2.0f);
    CHECK(localisation.SetLanguage("en"));
    CHECK(alike(widths(screen), english));
    localisation.SetPseudo(true);
    CHECK_MSG(alike(widths(screen), literalWidths(PseudoText("Play"))), "pseudo");
    localisation.SetPseudo(false);

    // A key no table has is drawn as itself, and a key whose string is empty draws nothing.
    keyAll(screen, "no.such.key");
    CHECK(alike(widths(screen), literalWidths("no.such.key")));
    keyAll(screen, "blank");
    const Widths nothing = widths(screen);
    CHECK_MSG(nothing.label == 0.0f && nothing.button == 0.0f && nothing.field == 0.0f, shownWidths(nothing));
    // What a player has typed is not a placeholder, and is never translated.
    keyAll(screen, "menu.play");
    screen.registry.get<UITextFieldComponent>(screen.field).text = "Ada";
    Screen typed;
    build(typed);
    typed.registry.get<UITextFieldComponent>(typed.field).text = "Ada";
    CHECK(std::abs(widths(screen).field - widths(typed).field) < 0.01f);
}

// A toggle's caption and an on-screen touch button's, and a label placed in the world, which is a UITextComponent like any other.
static void testAToggleATouchButtonAndAWorldLabelDrawTheirKeys() {
    HeadlessImGui imgui;
    struct Shown {
        float toggle, touch, world;
    };
    const auto draws = [](const std::string& literal, const std::string& key, Localisation** out = nullptr) {
        auto registry = std::make_unique<entt::registry>();
        auto& toggle = registry->emplace<UIToggleComponent>(registry->create());
        toggle.label = literal;
        toggle.textKey = key;
        toggle.textColor = toVec4(kToggleColour);
        toggle.offset = glm::vec2(0.0f, -200.0f);
        auto& touch = registry->emplace<UITouchButtonComponent>(registry->create());
        touch.label = literal;
        touch.textKey = key;
        touch.textColor = toVec4(kTouchColour);
        touch.radius = 200.0f;
        const entt::entity name = registry->create();
        registry->emplace<TransformComponent>(name);
        auto& label = registry->emplace<UITextComponent>(name);
        label.text = literal;
        label.textKey = key;
        label.worldSpace = true;
        label.shadow = false;
        label.color = toVec4(kTextColour);
        if (out != nullptr) *out = &publish(*registry);
        return registry;
    };
    const auto measured = [](entt::registry& registry) {
        draw(registry);
        return Shown{inkOf(kToggleColour).width(), inkOf(kTouchColour).width(), inkOf(kTextColour).width()};
    };
    const auto same = [](const Shown& a, const Shown& b) {
        return std::abs(a.toggle - b.toggle) < 0.01f && std::abs(a.touch - b.touch) < 0.01f && std::abs(a.world - b.world) < 0.01f;
    };
    const auto text = [](const Shown& w) { return std::to_string(w.toggle) + " " + std::to_string(w.touch) + " " + std::to_string(w.world); };

    const Shown literal = measured(*draws("literal", ""));
    CHECK_MSG(literal.toggle > 0.0f && literal.touch > 0.0f && literal.world > 0.0f, text(literal));
    const Shown play = measured(*draws("Play", ""));
    const Shown german = measured(*draws("Spiel jetzt starten", ""));

    // The control: no table, the literal draws whatever the key says.
    CHECK(same(measured(*draws("literal", "menu.play")), literal));

    Localisation* strings = nullptr;
    const auto keyed = draws("literal", "menu.play", &strings);
    CHECK_MSG(same(measured(*keyed), play), text(measured(*keyed)));
    CHECK(strings->SetLanguage("de"));
    CHECK_MSG(same(measured(*keyed), german), text(measured(*keyed)));

    // A keyed caption with no literal is drawn: the key, not the literal, says whether there is something to show. A key with an empty string draws nothing.
    Localisation* other = nullptr;
    const auto bare = draws("", "menu.play", &other);
    CHECK_MSG(same(measured(*bare), play), text(measured(*bare)));
    const auto blank = draws("literal", "blank", &other);
    const Shown nothing = measured(*blank);
    CHECK_MSG(nothing.toggle == 0.0f && nothing.touch == 0.0f && nothing.world == 0.0f, text(nothing));
}

static void testAStackMakesRoomForTheLongerString() {
    HeadlessImGui imgui;
    entt::registry registry;
    const entt::entity column = registry.create();
    registry.emplace<UIStackComponent>(column).anchor = UIAnchor::TopLeft;
    const entt::entity paragraph = registry.create();
    auto& label = registry.emplace<UITextComponent>(paragraph);
    label.textKey = "long";
    label.wrapWidth = 260.0f;
    registry.emplace<UIOrderComponent>(paragraph).order = 0;
    registry.emplace<HierarchyComponent>(paragraph).parent = column;
    const entt::entity below = registry.create();
    registry.emplace<UIButtonComponent>(below);
    registry.emplace<UIOrderComponent>(below).order = 1;
    registry.emplace<HierarchyComponent>(below).parent = column;

    Localisation& localisation = publish(registry);
    const auto belowAt = [&] {
        ImGui::NewFrame();
        const UICanvas::StackedLayout stacked = UISystem::LayoutStacks(registry, kScreen, ImGui::GetFont(), 1.0f);
        ImGui::EndFrame();
        const auto found = stacked.rects.find(below);
        CHECK(found != stacked.rects.end());
        return found != stacked.rects.end() ? found->second.min.y : 0.0f;
    };
    const float english = belowAt();
    CHECK(localisation.SetLanguage("de"));
    const float german = belowAt();
    CHECK_MSG(german > english + 30.0f, std::to_string(english) + " then " + std::to_string(german));
    CHECK(localisation.SetLanguage("en"));
    CHECK_NEAR(belowAt(), english);
}

// ============================================ The checker ==============================================================================

namespace {

void put(const fs::path& path, const std::string& text) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

// Each finding as "<kind> <language> <key> <detail>", sorted, so that a case says the whole set it expects.
std::vector<std::string> findingsOf(const StringCheck::Report& report) {
    std::vector<std::string> out;
    for (const StringCheck::Finding& finding : report.findings) {
        out.push_back(std::string(StringCheck::KindName(finding.kind)) + " " + (finding.language.empty() ? "-" : finding.language) + " " + finding.key +
                      (finding.detail.empty() ? "" : " " + finding.detail));
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string lines(const std::vector<std::string>& values) {
    std::string out;
    for (const std::string& value : values) out += "\n      " + value;
    return out;
}

} // namespace

static void testTheCheckerFindsWhatIsPlantedAndNothingElse() {
    const fs::path root = scratch("check");
    put(root / "lang" / "en.json", R"({"language": "en", "strings": {"menu.play": "Play", "hud.score": "Score {score}",
        "hud.lives": {"one": "One life", "other": "{count} lives"}, "orphan": "Nobody shows this"}})");
    put(root / "lang" / "ru.json", R"({"language": "ru", "strings": {"hud.score": "Счёт {points}",
        "hud.lives": {"one": "{count} жизнь", "other": "{count} жизни"}, "ru.only": "Только"}})");
    // Spanish has "many" for exact millions; a table without it is not asked for it.
    put(root / "lang" / "es.json", R"({"language": "es", "strings": {"menu.play": "Jugar", "hud.score": "Puntos {score}",
        "hud.lives": {"one": "Una vida", "other": "{count} vidas"}, "orphan": "x"}})");
    put(root / "scenes" / "a.scene", R"({"Entities": [{"UIButton": {"TextKey": "menu.play"}}, {"UIText": {"TextKey": "hud.score"}}]})");
    put(root / "prefabs" / "b.prefab", R"({"Entities": [{"UIText": {"TextKey": "hud.lives"}}, {"UIText": {"TextKey": "nowhere"}}]})");
    put(root / "scenes" / "notes.txt", "not a scene");

    const StringCheck::Report report = StringCheck::Check((root / "lang").string(), {(root / "scenes").string(), (root / "prefabs").string()});
    CHECK_MSG(report.ran, report.error);
    CHECK(report.Failed());
    const std::vector<std::string> expected{
        "missing en ru.only", "missing es ru.only", "missing ru menu.play", "missing ru orphan",
        "placeholders ru hud.score lacks {score}, adds {points}",
        "plural ru hud.lives few many",
        "unknown - nowhere b.prefab",
        "unused - orphan", "unused - ru.only"};
    CHECK_MSG(findingsOf(report) == expected, lines(findingsOf(report)));

    // Unused keys alone are a note, not a failure: a script may name them.
    const fs::path clean = scratch("check_clean");
    put(clean / "lang" / "en.json", R"({"language": "en", "strings": {"menu.play": "Play", "from.a.script": "x"}})");
    put(clean / "lang" / "ja.json", R"({"language": "ja", "strings": {"menu.play": "プレイ", "from.a.script": "y"}})");
    put(clean / "scenes" / "a.scene", R"({"Entities": [{"UIButton": {"TextKey": "menu.play"}}]})");
    const StringCheck::Report fine = StringCheck::Check((clean / "lang").string(), {(clean / "scenes").string(), (clean / "no_prefabs").string()});
    CHECK_MSG(fine.ran && !fine.Failed(), fine.error + lines(findingsOf(fine)));
    CHECK_MSG(findingsOf(fine) == std::vector<std::string>{"unused - from.a.script"}, lines(findingsOf(fine)));

    // What cannot be read is not a pass.
    const StringCheck::Report absent = StringCheck::Check((clean / "nowhere").string(), {});
    CHECK_MSG(!absent.ran && absent.error.find("nowhere") != std::string::npos, absent.error);
    put(clean / "scenes" / "broken.scene", "{");
    const StringCheck::Report broken = StringCheck::Check((clean / "lang").string(), {(clean / "scenes").string()});
    CHECK_MSG(!broken.ran && broken.error.find("broken.scene") != std::string::npos, broken.error);
}

// A regional table holds only what differs: the game takes every other key from its language's table (StringTable::Find), so the checker must not call them missing.
// What only English has is still missing from the language, and a key of the regional table alone is still missing from the language's.
static void testTheCheckerFollowsARegionsFallbackToItsLanguage() {
    const fs::path root = scratch("check_region");
    put(root / "lang" / "en.json", R"({"language": "en", "strings": {"a": "A", "b": "B", "n": "N", "e": "E"}})");
    put(root / "lang" / "pt.json", R"({"language": "pt", "strings": {"a": "Apt", "b": "Bpt", "n": "Npt"}})");
    put(root / "lang" / "pt_br.json", R"({"language": "pt-BR", "strings": {"b": "Bbr", "br": "Só"}})");
    put(root / "lang" / "en_gb.json", R"({"language": "en-GB", "strings": {"b": "Bgb"}})");
    put(root / "lang" / "de-AT.json", R"({"language": "de-AT", "strings": {"a": "Aat"}})");
    const StringCheck::Report report = StringCheck::Check((root / "lang").string(), {});
    CHECK_MSG(report.ran, report.error);
    std::vector<std::string> missing;
    for (const std::string& finding : findingsOf(report)) {
        if (finding.rfind("missing ", 0) == 0) missing.push_back(finding);
    }
    const std::vector<std::string> expected{
        "missing de-AT b", "missing de-AT br", "missing de-AT e", "missing de-AT n",   // there is no de table: these show in English or as the key
        "missing en br", "missing en-GB br", "missing pt br", "missing pt e", "missing pt-BR e"};
    CHECK_MSG(missing == expected, lines(missing));
}

// A key that is counted in English and given one string elsewhere shows that string for every number: the checker asks for the forms the language uses beyond
// "other", which the one string stands for. A language with no other form is not asked for any.
static void testTheCheckerAsksForTheFormsOfAOneStringTranslationOfACountedKey() {
    const fs::path root = scratch("check_plain");
    put(root / "lang" / "en.json", R"({"language": "en", "strings": {"n": {"one": "{count} coin", "other": "{count} coins"}, "plain": "Plain"}})");
    for (const char* language : {"ru", "de", "es", "ja", "ar"}) {
        put(root / "lang" / (std::string(language) + ".json"),
            std::string(R"({"language": ")") + language + R"(", "strings": {"n": "{count} x", "plain": "y"}})");
    }
    const StringCheck::Report report = StringCheck::Check((root / "lang").string(), {});
    CHECK_MSG(report.ran, report.error);
    std::vector<std::string> plural;
    for (const std::string& finding : findingsOf(report)) {
        if (finding.rfind("plural ", 0) == 0) plural.push_back(finding);
    }
    const std::vector<std::string> expected{"plural ar n zero one two few many", "plural de n one", "plural es n one", "plural ru n one few many"};
    CHECK_MSG(plural == expected, lines(plural));
}

// ============================================ A replay =================================================================================

namespace {

const char* const kMainScene = "assets/scenes/MainScene.scene";

// Holds two keyed elements and, when asked, changes what they show in the middle of the run. `meddles` changes something the hash does see,
// which is the control: the same tick, and a replay must notice it.
class LanguageLayer final : public EngineLayer {
public:
    bool switches{false};
    bool meddles{false};
    // The caller's: the host, and this layer with it, are gone when RunHeadless returns.
    std::vector<std::string>* shown{nullptr};

    const char* Name() const override { return "Language"; }
    void OnAttach(entt::registry& registry) override {
        Localisation& localisation = registry.ctx().emplace<Localisation>();
        std::string error;
        CHECK_MSG(localisation.Table().Add(kUiEnglish, error), error);
        CHECK_MSG(localisation.Table().Add(kUiGerman, error), error);
        m_label = registry.create();
        registry.emplace<UITextComponent>(m_label).textKey = "menu.play";
    }
    void OnFixedUpdate(entt::registry& registry, float) override {
        Localisation& localisation = registry.ctx().get<Localisation>();
        ++m_tick;
        if (switches && m_tick == 20) localisation.SetLanguage("de");
        if (switches && m_tick == 40) localisation.SetPseudo(true);
        if (switches && m_tick == 50) registry.get<UITextComponent>(m_label).textKey = "long";
        if (meddles && m_tick == 20) {
            for (const entt::entity entity : registry.view<TransformComponent, RigidBodyComponent>()) registry.get<TransformComponent>(entity).position.x += 0.5f;
        }
        const UITextComponent& label = registry.get<UITextComponent>(m_label);
        const std::string now = localisation.Text(label.textKey, label.args);
        if (shown->empty() || shown->back() != now) shown->push_back(now);
    }

private:
    entt::entity m_label{entt::null};
    int m_tick{0};
};

struct Ran {
    int code{-1};
    std::string out, err;
    std::vector<std::string> shown;
};

Ran run(const LaunchOptions& options, bool switches, bool meddles) {
    Input::IgnoreLiveDevices(false);
    std::ostringstream out, err;
    Ran ran;
    const GameManifest manifest;
    ran.code = RunHeadless(
        options, &manifest,
        [&](SimulationHost& host) {
            auto made = std::make_unique<LanguageLayer>();
            made->switches = switches;
            made->meddles = meddles;
            made->shown = &ran.shown;
            host.PushLayer(std::move(made));
        },
        HeadlessStreams{&out, &err});
    ran.out = out.str();
    ran.err = err.str();
    Input::IgnoreLiveDevices(false);
    return ran;
}

} // namespace

static void testSwitchingLanguageInTheMiddleOfAReplayKeepsTheStateHash() {
    const fs::path file = scratch("replay") / "session.replay";
    LaunchOptions options;
    options.headless = true;
    options.scenePath = kMainScene;
    options.maxFrames = 90;
    options.fixedDelta = 1.0f / 60.0f;
    options.recordPath = file.string();
    const Ran recorded = run(options, false, false);
    CHECK_MSG(recorded.code == 0, recorded.out + recorded.err);
    CHECK_MSG(recorded.shown == std::vector<std::string>{"Play"}, "recorded in English throughout");

    options.recordPath.clear();
    options.replayPath = file.string();
    const Ran switched = run(options, true, false);
    CHECK_MSG(switched.code == 0 && switched.out.find("result=ok") != std::string::npos, switched.out + switched.err);
    CHECK_MSG(switched.shown == (std::vector<std::string>{"Play", "Spiel jetzt starten", PseudoText("Spiel jetzt starten"),
                                                          PseudoText("eins zwei drei vier fünf sechs sieben acht neun zehn elf zwölf")}),
              "it did switch: " + joined(switched.shown));

    const Ran meddled = run(options, false, true);
    CHECK_MSG(meddled.code == 1 && meddled.out.find("result=diverged") != std::string::npos, meddled.out + meddled.err);
}

static void runTests() {
    const ::test::OwnTempFolder ownTemp("localisation");
    testTheLanguageSubtagIsWhatStandsBeforeTheFirstSeparator();
    testAPosixNameMakesATag();
    testThePosixEnvironmentIsReadInItsOrder();
    testAWindowsListIsSplitAtItsNuls();
    testTheShownLanguageIsSavedThenSystemThenEnglish();
    testThePluralRulesAtTheBoundaryNumbers();
    testThePluralNumberIsReadAsItIsWritten();
    testTheCategoriesATableShouldHaveAreThoseItsNumbersTake();
    testTheCategoryNamesGoBothWays();
    testTheFallbackChainEndsAtTheKey();
    testPlaceholdersAreByNameOrPlace();
    testAPluralStringIsPickedByTheCountUnderItsOwnRule();
    testAMissingKeyIsSaidOncePerKeyAndLanguage();
    testAWrongTableIsRefusedWhole();
    testAFolderOfTables();
    testABrokenEnglishTableIsSaidAndNotTakenForNoTables();
    testLocalisationKeepsTheLanguageATableAnswers();
    testAnUnderscoreAndAHyphenSpellOneTag();
    testPseudoTextIsLongerAccentedAndKeepsItsPlaceholders();
    testKeysAndArgumentsGoIntoASceneAndComeBack();
    testAComponentWithNoKeySavesWhatItAlwaysDid();
    testAKeyedElementDrawsTheCurrentLanguagesString();
    testAToggleATouchButtonAndAWorldLabelDrawTheirKeys();
    testAStackMakesRoomForTheLongerString();
    testTheCheckerFindsWhatIsPlantedAndNothingElse();
    testTheCheckerFollowsARegionsFallbackToItsLanguage();
    testTheCheckerAsksForTheFormsOfAOneStringTranslationOfACountedKey();
    testSwitchingLanguageInTheMiddleOfAReplayKeepsTheStateHash();
}

TEST_MAIN("test_localisation", 280)
