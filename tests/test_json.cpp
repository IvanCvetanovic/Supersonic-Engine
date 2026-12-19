// Tests for the hand-written JSON reader.
//
// Json.hpp is 300 lines of recursive descent and it parses every .scene,
// .prefab, .material and game.manifest the engine loads. Nothing tested it
// directly: it was exercised only through test_serialize's round-trips, which
// feed it output the engine itself produced and therefore never feed it
// anything malformed.
//
// The two failures pinned hardest here both produced a file that could not be
// read back rather than a message saying why:
//
//   - unbounded recursion, where about two kilobytes of '[' exhausted the
//     stack inside Json::Parse, killing the process in the middle of the read
//     that SceneSerializer performs specifically so a bad file cannot damage
//     the open scene;
//   - non-finite floats, which the writer emitted and the reader rejects, so a
//     scene saved after typing 1e40 into the inspector reported success and
//     was then permanently unloadable.

#include "TestHarness.hpp"
#include "core/Json.hpp"
#include "core/JsonWriter.hpp"

#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstdlib>

#include <string>
#include <utility>
#include <vector>

using namespace Supersonic;

namespace {

bool parses(const std::string& text) {
    Json::Value out;
    std::string error;
    return Json::Parse(text, out, error);
}

Json::Value parsed(const std::string& text) {
    Json::Value out;
    std::string error;
    Json::Parse(text, out, error);
    return out;
}

using Keys = std::vector<std::string>;

std::string joined(const Keys& keys) {
    std::string out;
    for (const std::string& key : keys) out += (out.empty() ? "" : ",") + key;
    return "[" + out + "]";
}

// Order as a message, so a failure says which order it got.
#define CHECK_KEYS(value, ...) \
    do { \
        const Keys _got = (value).OrderedKeys(); \
        const Keys _want{__VA_ARGS__}; \
        CHECK_MSG(_got == _want, "got " + joined(_got) + ", expected " + joined(_want)); \
    } while (false)

std::string errorFor(const std::string& text) {
    Json::Value out;
    std::string error;
    Json::Parse(text, out, error);
    return error;
}

// Two parsed documents equal in type, value, key set and, for objects, key ORDER; the writer's Tree() has to keep all four.
bool sameTree(const Json::Value& a, const Json::Value& b) {
    if (a.GetType() != b.GetType()) return false;
    switch (a.GetType()) {
        case Json::Type::Null: return true;
        case Json::Type::Bool: return a.AsBool() == b.AsBool();
        case Json::Type::Number: return a.AsNumber() == b.AsNumber() || (std::signbit(a.AsNumber()) == std::signbit(b.AsNumber()) && a.AsNumber() == 0.0);
        case Json::Type::String: return a.AsString() == b.AsString();
        case Json::Type::Array: {
            if (a.AsArray().size() != b.AsArray().size()) return false;
            for (size_t i = 0; i < a.AsArray().size(); ++i) {
                if (!sameTree(a.AsArray()[i], b.AsArray()[i])) return false;
            }
            return true;
        }
        case Json::Type::Object: {
            const Keys keys = a.OrderedKeys();
            if (keys != b.OrderedKeys()) return false;
            for (const std::string& key : keys) {
                if (!sameTree(a[key], b[key])) return false;
            }
            return true;
        }
    }
    return false;
}

// What Number() wrote, read back through the engine's own parser: the one that matters.
double readBack(const std::string& text) {
    Json::Value out;
    std::string error;
    if (!Json::Parse(text, out, error) || !out.IsNumber()) return std::nan("");
    return out.AsNumber();
}

std::string numberDoc(double value) {
    Json::Writer writer(false);
    writer.Number(value);
    return writer.Take();
}

std::string floatDoc(float value) {
    Json::Writer writer(false);
    writer.Float(value);
    return writer.Take();
}


} // namespace

static void testParsesTheShapesTheEngineWrites() {
    CHECK(parses("{}"));
    CHECK(parses("[]"));
    CHECK(parses(R"({"Scene": "MainScene", "Entities": []})"));
    CHECK(parses(R"({"Position": [1.0, -2.5, 3e2]})"));
    CHECK(parses(R"({"a": true, "b": false, "c": null})"));

    Json::Value out;
    std::string error;
    CHECK(Json::Parse(R"({"Entities": [{"Tag": "Cube"}]})", out, error));
    CHECK(error.empty());
    CHECK_EQ(out["Entities"].AsArray().size(), size_t{1});
    CHECK(out["Entities"].AsArray()[0]["Tag"].AsString("") == "Cube");
}

static void testDeepNestingIsRefusedRatherThanRecursedInto() {
    // The whole point: this must RETURN, not crash. A depth that overflows the
    // stack on the way in would also overflow being freed, because Value's
    // destructor recurses as well - which is why the limit is enforced during
    // the parse rather than checked after it.
    const std::string deep(4000, '[');
    CHECK_MSG(!parses(deep), "nesting past the limit must be refused, not recursed into");
    CHECK_MSG(errorFor(deep).find("nesting") != std::string::npos,
              "the failure should say what was wrong");

    // A structure the engine could plausibly write must still parse: scenes
    // nest object -> array -> object -> array, nowhere near the limit.
    std::string ok;
    for (int i = 0; i < 30; ++i) ok += "[";
    ok += "1";
    for (int i = 0; i < 30; ++i) ok += "]";
    CHECK_MSG(parses(ok), "ordinary nesting must not be caught by the depth limit");
}

static void testTrailingContentIsRejected() {
    // "{...} garbage" used to return the leading object and report success, so
    // a file that had been truncated and appended to loaded as though whole.
    CHECK_MSG(!parses("{} nonsense"), "trailing content must fail the parse");
    CHECK_MSG(!parses("[1, 2] [3]"), "a second top-level value must fail the parse");
    CHECK_MSG(parses("  {\"a\": 1}  \n "), "trailing whitespace is not trailing content");
}

static void testDuplicateKeysTakeTheLastValue() {
    // std::map::emplace keeps the FIRST value and silently drops the second,
    // which is the opposite of what every other JSON reader does.
    Json::Value out;
    std::string error;
    CHECK(Json::Parse(R"({"Range": 10, "Range": 25})", out, error));
    CHECK_NEAR(out["Range"].AsFloat(0.0f), 25.0f);
}

static void testNonFiniteLiteralsAreNotNumbers() {
    // The reader has never accepted these. That is the half of the problem the
    // writer used to violate.
    CHECK(!parses(R"({"x": inf})"));
    CHECK(!parses(R"({"x": nan})"));
    CHECK(!parses(R"({"x": -inf})"));
}

static void testMalformedInputFailsWithAMessage() {
    for (const char* bad : {
             "{",
             "}",
             "[1, 2",
             R"({"unterminated: 1})",
             R"({"key" 1})",
             R"({"key": })",
             "[1,, 2]",
             "",
         }) {
        CHECK_MSG(!parses(bad), std::string("must reject: ") + bad);
        CHECK_MSG(!errorFor(bad).empty(), std::string("must explain: ") + bad);
    }
}

static void testMissingKeysFallBack() {
    // How the codec reads every optional field, so a scene written before a
    // component gained one still loads.
    Json::Value out;
    std::string error;
    CHECK(Json::Parse(R"({"Present": 3})", out, error));
    CHECK_NEAR(out["Absent"].AsFloat(7.5f), 7.5f);
    CHECK(out["Absent"].AsString("fallback") == "fallback");
    CHECK(out["Absent"].AsBool(true));
    CHECK_EQ(out["Absent"].AsArray().size(), size_t{0});
}

// --- Document order ------------------------------------------------------
//
// Object is a std::map, so a game reading its build list or a cost out of a
// data file got the keys alphabetically: Wolf Brigade's builds came out armory
// first where the file says barracks, and every "75 wood, 20 food" read as
// "20 food, 75 wood". OrderedKeys is the file's order, beside a map that does
// not move.

static void testKeysComeBackInTheOrderTheFileWroteThem() {
    const Json::Value data = parsed(
        R"({"barracks": {"cost": {"wood": 150}},
            "armory":   {"cost": {"wood": 100}},
            "tower":    {"cost": {"wood": 120, "food": 30}, "range": 400}})");

    CHECK_KEYS(data, "barracks", "armory", "tower");
    CHECK_KEYS(data["tower"], "cost", "range");
    CHECK_KEYS(data["tower"]["cost"], "wood", "food");
    CHECK_KEYS(data["barracks"]["cost"], "wood");
    CHECK_KEYS(parsed("{}"));
}

static void testTheMapUnderneathIsStillAlphabetical() {
    // The half that must NOT change: everything that iterates AsObject() -
    // the codec, the serialisers, a game's own loops - sees what it always
    // saw, and a lookup finds what it always found.
    const Json::Value cost = parsed(R"({"wood": 75, "food": 20})");

    Keys iterated;
    for (const auto& entry : cost.AsObject()) iterated.push_back(entry.first);
    CHECK_MSG(iterated == (Keys{"food", "wood"}), "got " + joined(iterated));
    CHECK_KEYS(cost, "wood", "food");

    CHECK_NEAR(cost["wood"].AsFloat(), 75.0f);
    CHECK_NEAR(cost["food"].AsFloat(), 20.0f);
    CHECK(cost.Has("wood"));
    CHECK(!cost.Has("stone"));
}

static void testObjectsInsideArraysKeepTheirOwnOrder() {
    const Json::Value waves = parsed(
        R"({"waves": [{"raider": 4, "brute": 1}, {"zealot": 2, "archer": 3, "brute": 2}]})");

    const Json::Array& list = waves["waves"].AsArray();
    CHECK_EQ(list.size(), size_t{2});
    if (list.size() != 2) return;
    CHECK_KEYS(list[0], "raider", "brute");
    CHECK_KEYS(list[1], "zealot", "archer", "brute");

    // An array is not an object, whatever it holds.
    CHECK_KEYS(waves["waves"]);
}

static void testARepeatedKeyKeepsItsFirstPlaceAndItsLastValue() {
    // The value half is testDuplicateKeysTakeTheLastValue's, and unchanged.
    // The place half matches Godot's Dictionary, JavaScript and Python: an
    // assignment to a key that is already there does not move it.
    const Json::Value repeated = parsed(R"({"b": 1, "a": 2, "b": 3})");
    CHECK_KEYS(repeated, "b", "a");
    CHECK_NEAR(repeated["b"].AsFloat(), 3.0f);
    CHECK_EQ(repeated.AsObject().size(), size_t{2});
}

static void testKeysAddedAfterTheParseFollowInMapOrder() {
    Json::Value value = parsed(R"({"wood": 75, "food": 20})");

    // Set is the one mutator. What it adds was never in the file, so it has
    // no file order to keep, and it follows alphabetically.
    value.Set("stone", Json::Value(5.0));
    value.Set("gold", Json::Value(1.0));
    CHECK_KEYS(value, "wood", "food", "gold", "stone");

    // Replacing a key the file wrote is not moving it.
    value.Set("wood", Json::Value(90.0));
    CHECK_KEYS(value, "wood", "food", "gold", "stone");
    CHECK_NEAR(value["wood"].AsFloat(), 90.0f);

    // Nothing removes a key today, so "a recorded key that is gone is left
    // out" has no public path to exercise. The nearest is Set on something
    // that is not an object, which starts a fresh one with nothing recorded.
    Json::Value list = parsed("[1, 2]");
    list.Set("b", Json::Value(true));
    list.Set("a", Json::Value(false));
    CHECK_KEYS(list, "a", "b");
}

static void testAnObjectBuiltInCodeIsInMapOrder() {
    Json::Object built;
    built["wood"] = Json::Value(75.0);
    built["food"] = Json::Value(20.0);
    CHECK_KEYS(Json::Value(built), "food", "wood");
}

static void testCopiesAndMovesKeepTheOrder() {
    // Lookups hand out references into the tree and callers copy them freely
    // - a row pulled out of a table, a table merged into another - so the
    // order has to travel with the value rather than live in the parser.
    const Json::Value source = parsed(R"({"tower": {"cost": {"wood": 120, "food": 30}}})");

    const Json::Value copied = source["tower"]["cost"];
    CHECK_KEYS(copied, "wood", "food");

    Json::Value assigned;
    assigned = copied;
    CHECK_KEYS(assigned, "wood", "food");

    Json::Value moved(std::move(assigned));
    CHECK_KEYS(moved, "wood", "food");

    Json::Value moveAssigned;
    moveAssigned = std::move(moved);
    CHECK_KEYS(moveAssigned, "wood", "food");

    // Carried inside a container that is then copied, too.
    Json::Array holder;
    holder.push_back(copied);
    const Json::Value wrapped(holder);
    CHECK_KEYS(wrapped.AsArray()[0], "wood", "food");

    Json::Object table;
    table["tower"] = copied;
    CHECK_KEYS(Json::Value(table)["tower"], "wood", "food");

    CHECK_KEYS(source["tower"]["cost"], "wood", "food");
}

static void testAnythingButAnObjectHasNoKeys() {
    CHECK_KEYS(parsed("3"));
    CHECK_KEYS(parsed(R"("wood")"));
    CHECK_KEYS(parsed("true"));
    CHECK_KEYS(parsed("null"));
    CHECK_KEYS(parsed("[{\"a\": 1}]"));
    CHECK_KEYS(Json::Value());

    // A lookup that misses hands back the shared null, not an empty object.
    const Json::Value data = parsed(R"({"present": {"a": 1}})");
    CHECK_KEYS(data["absent"]);
    CHECK_KEYS(data["present"]["a"]);
}

static void testAByteOrderMarkIsNotPartOfTheDocument() {
    // Notepad and PowerShell's Set-Content -Encoding UTF8 put EF BB BF at the
    // front of a file they save. It is not part of the document, and a scene
    // hand-edited on Windows failed as "invalid number at offset 0".
    const std::string withMark = "\xEF\xBB\xBF{\"Entities\": [1, 2]}";
    Json::Value root;
    std::string error;
    CHECK_MSG(Json::Parse(withMark, root, error), error);
    CHECK(root.IsObject() && root["Entities"].IsArray());

    // Only at the front: inside a document the three bytes are what they are.
    Json::Value other;
    CHECK_MSG(!Json::Parse("{\xEF\xBB\xBF}", other, error), "a mark inside an object is not JSON");
    // And a document shorter than a mark is still refused, not read past.
    CHECK(!Json::Parse("\xEF\xBB", other, error));
}

namespace {

// A locale whose decimal point is a comma, or "" where the machine has none (then nothing is changed). The caller puts `saved` back.
bool enterCommaLocale(std::string& saved) {
    const char* current = std::setlocale(LC_NUMERIC, nullptr);
    saved = current != nullptr ? current : "C";
    const char* candidates[] = {"de_DE.UTF-8", "de_DE", "German_Germany.1252", "German", "fr_FR.UTF-8"};
    for (const char* name : candidates) {
        if (std::setlocale(LC_NUMERIC, name) != nullptr && std::string(std::localeconv()->decimal_point) != ".") return true;
    }
    std::setlocale(LC_NUMERIC, saved.c_str());
    return false;
}

} // namespace

static void testANumberIsReadWhateverTheLocalesDecimalPointIs() {
    // strtod reads the decimal point LC_NUMERIC names, JSON's is always '.': a game
    // that set a German locale made "1.5" parse as 1, silently, in every scene
    // loaded afterwards. The token handed to strtod carries the locale's own point.
    CHECK_MSG(Json::NumberTextForStrtod("1.5", ",") == "1,5", "a comma locale gets a comma");
    CHECK_MSG(Json::NumberTextForStrtod("-0.25e-3", ",") == "-0,25e-3", "exponent and sign untouched");
    CHECK_MSG(Json::NumberTextForStrtod("1.5", ".") == "1.5", "the C locale's token is unchanged");
    CHECK_MSG(Json::NumberTextForStrtod("42", ",") == "42", "an integer has no point to change");
    CHECK_MSG(Json::NumberTextForStrtod("1.5", "") == "1.5", "an empty point is left alone");
    CHECK_MSG(Json::NumberTextForStrtod("1.5", nullptr) == "1.5", "and so is a null one");

    // End to end, where the machine has a comma locale installed (one without says NOT CHECKED, and the suite ends Skipped: it used to pass a check of `true` there).
    std::string saved;
    if (enterCommaLocale(saved)) {
        Json::Value root;
        std::string error;
        CHECK_MSG(Json::Parse("{\"x\": 1.5, \"y\": [0.25, -3.75e1]}", root, error), error);
        CHECK_NEAR(static_cast<float>(root["x"].AsNumber(0.0)), 1.5f);
        CHECK_NEAR(static_cast<float>(root["y"].AsArray()[1].AsNumber(0.0)), -37.5f);
        std::setlocale(LC_NUMERIC, saved.c_str());
    } else {
        ::test::notChecked("the reader under a locale whose decimal point is a comma (none installed: localedef -i de_DE -f UTF-8 <dir>/de_DE.UTF-8 and LOCPATH=<dir> make one)");
    }
}

static void testTheStrictParseRefusesARepeatedKeyAndNothingElse() {
    // Parse keeps the last value of a repeated key (the case above); a format with no use for that asks ParseStrict, which says which key and where.
    Json::Value root;
    std::string error;
    CHECK(!Json::ParseStrict(R"({"a": 1, "a": 2})", root, error));
    CHECK_MSG(error.find("\"a\"") != std::string::npos && error.find("twice") != std::string::npos && error.find("offset") != std::string::npos, error);
    error.clear();
    CHECK(!Json::ParseStrict(R"({"x": {"k": 1, "j": 2, "k": 3}})", root, error));
    CHECK_MSG(error.find("\"k\"") != std::string::npos, "a repeat inside a nested object: " + error);
    CHECK(!Json::ParseStrict(R"([{"a": 1}, {"a": 1, "a": 1}])", root, error));
    CHECK(!Json::ParseStrict(R"({"a": 1, "a": 1})", root, error));
    // The same key in different objects is not a repeat, and a document with none reads exactly as Parse reads it.
    const std::string text = R"({"a": [{"k": 1}, {"k": 2}], "b": {"k": 3}, "c": "d", "e": [true, null, 2.5]})";
    Json::Value strict;
    Json::Value loose;
    CHECK_MSG(Json::ParseStrict(text, strict, error), error);
    CHECK(Json::Parse(text, loose, error));
    CHECK(strict.OrderedKeys() == loose.OrderedKeys());
    CHECK(strict["a"].AsArray()[1]["k"].AsNumber() == 2.0 && strict["b"]["k"].AsNumber() == 3.0 && strict["c"].AsString() == "d");
    // Everything else Parse refuses is refused too, with Parse's own words.
    CHECK(!Json::ParseStrict("{", root, error));
    CHECK(!Json::ParseStrict(R"({"a": 1} x)", root, error));
    // And the plain parse still takes the last value.
    CHECK(Json::Parse(R"({"a": 1, "a": 2})", loose, error) && loose["a"].AsNumber() == 2.0);
}


// ---- The writer (S20) --------------------------------------------------------------------------------------------

static void testTheWriterWritesTheDocumentItWasToldAndTheParserReadsItBack() {
    auto write = [](bool pretty) {
        Json::Writer w(pretty);
        w.BeginObject();
        w.Key("A").Int(1);
        w.Key("B").BeginArray(Json::Writer::Layout::Inline).Int(1).Number(2.5).Bool(true).Null().String("x").EndArray();
        w.Key("C").BeginObject().EndObject();
        w.Key("D").BeginArray();
        w.BeginObject().Key("X").Bool(true).EndObject();
        w.String("s");
        w.EndArray();
        w.Key("E").BeginArray().EndArray();
        w.EndObject();
        CHECK_MSG(w.Ok(), w.Error());
        CHECK(w.Complete());
        return w.Take();
    };

    CHECK_MSG(write(false) == R"({"A":1,"B":[1,2.5,true,null,"x"],"C":{},"D":[{"X":true},"s"],"E":[]})", write(false));
    const std::string pretty =
        "{\n"
        "  \"A\": 1,\n"
        "  \"B\": [1, 2.5, true, null, \"x\"],\n"
        "  \"C\": {},\n"
        "  \"D\": [\n"
        "    {\n"
        "      \"X\": true\n"
        "    },\n"
        "    \"s\"\n"
        "  ],\n"
        "  \"E\": []\n"
        "}\n";
    CHECK_MSG(write(true) == pretty, write(true));
    CHECK_MSG(sameTree(parsed(write(true)), parsed(write(false))), "pretty and compact are one document");

    // A lone scalar is a document too, and a finished writer starts a new one.
    Json::Writer w(false);
    CHECK(w.String("a\"b").Complete() && w.Take() == "\"a\\\"b\"");
    CHECK(w.Take().empty() && !w.Ok());
    w.Take();
    Json::Writer reused(false);
    reused.Int(7);
    CHECK(reused.Take() == "7");
    CHECK(reused.Ok() && reused.Int(8).Take() == "8");
}

static void testTheWritersStringsSurviveTheParserWhateverTheyHold() {
    const std::string tricky = std::string("quote\" back\\ slash/ tab\t nl\n cr\r bs\b ff\f bell\x07 nul") + '\0' + "end \x7f \xC3\xA9 \xE2\x82\xAC";
    Json::Writer w(false);
    w.BeginObject();
    w.Key(tricky).String(tricky);
    w.Key("").String("");
    w.EndObject();
    CHECK_MSG(w.Ok(), w.Error());
    const std::string text = w.Take();
    Json::Value back;
    std::string error;
    CHECK_MSG(Json::Parse(text, back, error), error + " in " + text);
    CHECK_MSG(back[tricky].AsString() == tricky, "a key and its string come back byte for byte, a NUL and UTF-8 included");
    CHECK_MSG(back.Has("") && back[""].AsString().empty(), "an empty key and an empty string are kept");
    CHECK_MSG(text.find('\n') == std::string::npos && text.find('\t') == std::string::npos, "no raw control character reaches the file");
}

static void testTheWritersNumbersAreTheShortestThatReadBackAndAlwaysUseAPoint() {
    CHECK(numberDoc(0.1) == "0.1");
    CHECK(numberDoc(2.5) == "2.5");
    CHECK(numberDoc(-1234.5) == "-1234.5");
    CHECK(numberDoc(100000.0) == "100000");
    CHECK(numberDoc(42.0) == "42");
    CHECK(numberDoc(-7.0) == "-7");
    CHECK(numberDoc(0.0) == "0");
    CHECK_MSG(numberDoc(-0.0) == "-0", "negative zero keeps its sign");
    CHECK(numberDoc(1e21) == "1e+21");
    CHECK(numberDoc(1e-7) == "1e-07");
    CHECK_MSG(numberDoc(1e15) == "1e+15", "a whole number from 1e15 up is not spelled out in digits");
    CHECK_MSG(numberDoc(999999999999999.0) == "999999999999999", "and one below it is");

    // The documents the parser must read as exactly the double that was written.
    const double doubles[] = {0.1, 1.0 / 3.0, 2.0 / 3.0, 1e-300, 1.7976931348623157e308, 4.9406564584124654e-324, 123456789.123456789,
                              0.30000000000000004, 9007199254740993.0, -2.5e-8, 1e22, 5e-324, 65536.0, 0.001};
    for (const double value : doubles) {
        const std::string text = numberDoc(value);
        CHECK_MSG(readBack(text) == value, "wrote " + text + " for a double that did not read back as itself");
        CHECK_MSG(text.find(',') == std::string::npos, "a point, never a comma: " + text);
    }

    // A float is the shortest text of the FLOAT: 0.1f reads "0.1", not the 17 digits of the double it widens to.
    CHECK(floatDoc(0.1f) == "0.1");
    CHECK(floatDoc(1.0f / 3.0f) == "0.33333334");
    CHECK(floatDoc(16777216.0f) == "16777216");
    CHECK(floatDoc(-0.0f) == "-0");
    CHECK(floatDoc(3.4028235e38f) == "3.4028235e+38");
    CHECK(floatDoc(1e-7f) == "1e-07");
    const float floats[] = {0.1f, 0.2f, 1.0f / 3.0f, 1e-38f, 3.4028235e38f, 1.17549435e-38f, 123456.79f, 0.7071068f, 1.4e-45f};
    for (const float value : floats) {
        const std::string text = floatDoc(value);
        CHECK_MSG(static_cast<float>(readBack(text)) == value, "wrote " + text + " for a float that did not read back as itself");
    }

    // The parser has no literal for these, so a document that held one would not load again: they are null.
    CHECK(numberDoc(std::nan("")) == "null");
    CHECK(numberDoc(HUGE_VAL) == "null");
    CHECK(numberDoc(-HUGE_VAL) == "null");
    CHECK(floatDoc(std::nanf("")) == "null");
    CHECK(floatDoc(static_cast<float>(HUGE_VAL)) == "null");

    // Integers past 2^53 are exact in the text and the nearest double on the way back.
    Json::Writer w(false);
    w.Int(9223372036854775807LL);
    CHECK(w.Take() == "9223372036854775807");
    w.Int(-9223372036854775807LL - 1);
    CHECK(w.Take() == "-9223372036854775808");
    w.Int(0);
    CHECK(w.Take() == "0");

    // The point is a point under a comma locale too, where the machine has one. On the machine that has to_chars the text is made without a locale, and the
    // printf route (libc++ before 14, Apple's before macOS 13.3) is what a locale reaches: the next case runs it directly, in the C locale and in this one.
    std::string saved;
    if (enterCommaLocale(saved)) {
        CHECK(numberDoc(1.5) == "1.5");
        CHECK(floatDoc(0.25f) == "0.25");
        CHECK(numberDoc(1.0 / 3.0).find(',') == std::string::npos);
        std::setlocale(LC_NUMERIC, saved.c_str());
    } else {
        ::test::notChecked("the writer's point under a locale whose decimal point is a comma (none installed)");
    }
}

// The printf route to a number's digits, compiled everywhere and used where there is no std::to_chars for floating point. It was never called by a suite
// (the one machine that runs the suites has to_chars), so a mistake in it would have shipped with the first platform that needs it.
static void checkPrintfRouteWritesWhatToCharsWrites(const char* where) {
    for (const double value : {0.1, 0.25, -1234.5, 1.0 / 3.0, 1e-7, 123456789.123456789, 1e21, 0.30000000000000004, 2.5e-8, 4.9406564584124654e-324}) {
        const std::string printed = Json::detail::PrintfNumberText<double>(value, 17);
        CHECK_MSG(printed.find(',') == std::string::npos, std::string(where) + ": a point, never a comma: " + printed);
        CHECK_MSG(readBack(printed) == value, std::string(where) + ": " + printed + " reads back as the double it was made from");
        CHECK_MSG(printed == Json::NumberText(value), std::string(where) + ": " + printed + " is the text Number() writes, " + Json::NumberText(value));
    }
    for (const float value : {0.1f, 0.25f, 1.0f / 3.0f, 1e-7f, 123456.79f, 3.4028235e38f, 1.4e-45f}) {
        const std::string printed = Json::detail::PrintfNumberText<float>(value, 9);
        CHECK_MSG(printed.find(',') == std::string::npos, std::string(where) + ": a point, never a comma: " + printed);
        CHECK_MSG(static_cast<float>(readBack(printed)) == value, std::string(where) + ": " + printed + " reads back as the float it was made from");
        CHECK_MSG(printed == Json::FloatText(value), std::string(where) + ": " + printed + " is the text Float() writes, " + Json::FloatText(value));
    }
    // The float that the reader's cast rounds the wrong way takes the digits that do not.
    union Bits { std::uint32_t u; float f; };
    for (const std::uint32_t bits : {0x15ae43fdu, 0x95ae43fdu}) {
        Bits b{bits};
        const std::string text = Json::FloatText(b.f);
        CHECK_MSG(text.find(',') == std::string::npos && text.find('.') != std::string::npos, std::string(where) + ": " + text);
        Bits back{};
        back.f = static_cast<float>(readBack(text));
        CHECK_MSG(back.u == bits, std::string(where) + ": " + text + " reads back as the float it was made from");
    }
}

static void testThePrintfRouteForNumbersIsHeldInTheCLocaleAndUnderACommaOne() {
    checkPrintfRouteWritesWhatToCharsWrites("the C locale");
    std::string saved;
    if (enterCommaLocale(saved)) {
        checkPrintfRouteWritesWhatToCharsWrites("a comma locale");
        std::setlocale(LC_NUMERIC, saved.c_str());
    } else {
        ::test::notChecked("the printf route for numbers under a locale whose decimal point is a comma (none installed)");
    }
}

static void testTheWriterRefusesNestingTheParserWouldRefuse() {
    // For every depth: the writer takes a nest of arrays holding one leaf exactly when the parser reads the same text back.
    int widest = 0;
    for (int levels = 1; levels <= 70; ++levels) {
        Json::Writer w(false);
        for (int i = 0; i < levels; ++i) w.BeginArray();
        w.Int(1);
        for (int i = 0; i < levels; ++i) w.EndArray();
        const std::string text = w.Take();

        std::string nest;
        for (int i = 0; i < levels; ++i) nest += "[";
        nest += "1";
        for (int i = 0; i < levels; ++i) nest += "]";
        const bool parserTakes = parses(nest);
        CHECK_MSG(w.Ok() == parserTakes, "at " + std::to_string(levels) + " levels the writer and the parser disagree");
        CHECK_MSG(w.Ok() == !text.empty(), "a refused nest leaves no text at " + std::to_string(levels));
        if (w.Ok()) {
            CHECK_MSG(parses(text), "what the writer wrote at " + std::to_string(levels) + " levels does not read");
            widest = levels;
        }
    }
    CHECK_MSG(widest == 63, "63 containers around a leaf, as the parser counts (the leaf is the 64th value)");

    // 64 containers with nothing in the innermost, 65 refused.
    Json::Writer deep(false);
    for (int i = 0; i < 64; ++i) deep.BeginArray();
    CHECK_MSG(deep.Ok(), deep.Error());
    deep.BeginArray();
    CHECK(!deep.Ok());
    CHECK_MSG(deep.Error().find("64") != std::string::npos, deep.Error());

    // A parsed tree is held to the same count whatever depth it starts at.
    Json::Writer under(false);
    for (int i = 0; i < 60; ++i) under.BeginArray();
    under.Tree(parsed("[[[[[1]]]]]"));
    CHECK_MSG(!under.Ok(), "60 open containers and a tree 5 deep is 65");
}

static void testTheWriterRecordsMisuseAndWritesNothingAfterIt() {
    auto failed = [](auto&& use, const char* what) {
        Json::Writer w(false);
        use(w);
        CHECK_MSG(!w.Ok(), what);
        CHECK_MSG(!w.Error().empty(), std::string(what) + " has a reason");
        CHECK_MSG(w.Take().empty(), std::string(what) + " leaves no text");
    };
    failed([](Json::Writer& w) { w.BeginObject().Int(1); }, "a value in an object with no key");
    failed([](Json::Writer& w) { w.BeginArray().Key("a"); }, "a key in an array");
    failed([](Json::Writer& w) { w.Key("a"); }, "a key at the top");
    failed([](Json::Writer& w) { w.BeginObject().Key("a").Key("b"); }, "two keys in a row");
    failed([](Json::Writer& w) { w.BeginObject().Key("a").EndObject(); }, "an object closed with a key waiting");
    failed([](Json::Writer& w) { w.BeginObject().EndArray(); }, "an object closed as an array");
    failed([](Json::Writer& w) { w.BeginArray().EndObject(); }, "an array closed as an object");
    failed([](Json::Writer& w) { w.EndObject(); }, "an End with nothing open");
    failed([](Json::Writer& w) { w.Int(1).Int(2); }, "a second top-level value");
    failed([](Json::Writer& w) { w.BeginObject().Key("a").Int(1).Key("a").Int(2).EndObject(); }, "a key twice in one object");
    failed([](Json::Writer& w) { w.BeginArray(Json::Writer::Layout::Inline).BeginArray(); }, "a container inside an inline array");
    failed([](Json::Writer& w) { w.BeginArray(Json::Writer::Layout::Inline).BeginObject(); }, "an object inside an inline array");

    // An unfinished document is not Ok to take: the text would be a half.
    Json::Writer open(false);
    open.BeginObject().Key("a").Int(1);
    CHECK(open.Ok() && !open.Complete());
    CHECK(open.Take().empty() && !open.Ok() && !open.Error().empty());
    Json::Writer none(false);
    CHECK(!none.Complete() && none.Take().empty() && !none.Ok());

    // The same key under two parents is not a repeat; a repeat in a sibling object is not a repeat either.
    Json::Writer fine(false);
    fine.BeginObject().Key("a").BeginObject().Key("k").Int(1).EndObject().Key("b").BeginObject().Key("k").Int(2).EndObject().EndObject();
    CHECK_MSG(fine.Ok(), fine.Error());
    CHECK(fine.Take() == R"({"a":{"k":1},"b":{"k":2}})");

    // The first reason is kept, and nothing after it writes.
    Json::Writer first(false);
    first.BeginObject().Int(1);
    const std::string reason = first.Error();
    first.Key("a").Int(2).EndObject().BeginArray();
    CHECK(!first.Ok() && first.Error() == reason);
}

static void testTheWriterWritesAParsedTreeInTheOrderItsAuthorChose() {
    const std::string source = R"({"zeta": 1, "alpha": [1, 2.5, {"y": true, "b": null, "m": "x"}], "mid": {"q": [], "a": {}}, "last": "end"})";
    const Json::Value tree = parsed(source);
    Json::Writer w(false);
    w.Tree(tree);
    CHECK_MSG(w.Ok(), w.Error());
    const std::string text = w.Take();
    CHECK_MSG(text == R"({"zeta":1,"alpha":[1,2.5,{"y":true,"b":null,"m":"x"}],"mid":{"q":[],"a":{}},"last":"end"})", text);
    CHECK_MSG(sameTree(parsed(text), tree), "read back, the same tree in the same order");

    // Inside a document under construction, as a member; an array of scalars is written inline when pretty.
    Json::Writer in(true);
    in.BeginObject().Key("Extra").Tree(parsed(R"({"b": [1, 2], "a": 1})")).Key("Last").Int(1).EndObject();
    CHECK_MSG(in.Ok(), in.Error());
    CHECK(in.Take() == "{\n  \"Extra\": {\n    \"b\": [1, 2],\n    \"a\": 1\n  },\n  \"Last\": 1\n}\n");

    // Every type, written and read twice, is a fixed point.
    const Json::Value every = parsed(R"([null, true, false, 0, -0, 1.25e-3, "s", [], {}, [[]], {"k": {"k": {"k": null}}}])");
    Json::Writer once(true);
    once.Tree(every);
    const std::string first = once.Take();
    Json::Writer twice(true);
    twice.Tree(parsed(first));
    CHECK_MSG(twice.Take() == first, first);

    // A tree whose number is not finite (1e999 parses as infinity) is null on the way out.
    Json::Writer inf(false);
    inf.Tree(parsed("[1e999, -1e999]"));
    CHECK(inf.Take() == "[null,null]");
}


// ---- What the review of S20 found: a text the engine writes is UTF-8 and a float reads back as the float ----------------------------------------------------------------------

namespace {

// A strict UTF-8 validator that shares nothing with the writer's: the shortest form, no surrogate, nothing past U+10FFFF.
bool strictUtf8(const std::string& text) {
    size_t i = 0;
    while (i < text.size()) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        size_t length = 0;
        unsigned code = 0;
        if (c < 0x80) { ++i; continue; }
        if (c >= 0xC2 && c <= 0xDF) { length = 2; code = c & 0x1F; }
        else if (c >= 0xE0 && c <= 0xEF) { length = 3; code = c & 0x0F; }
        else if (c >= 0xF0 && c <= 0xF4) { length = 4; code = c & 0x07; }
        else return false;
        if (i + length > text.size()) return false;
        for (size_t k = 1; k < length; ++k) {
            const unsigned char next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0) != 0x80) return false;
            code = (code << 6) | (next & 0x3F);
        }
        if ((length == 3 && code < 0x800) || (length == 4 && code < 0x10000) || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) return false;
        i += length;
    }
    return true;
}

std::string textOf(const std::string& document) {
    Json::Value value;
    std::string error;
    return Json::Parse(document, value, error) ? value.AsString() : std::string("<refused>");
}

std::string writtenString(const std::string& raw) {
    Json::Writer writer(false);
    writer.String(raw);
    return writer.Take();
}

} // namespace

static void testAnEscapeReadsAsTheCharacterItNamesAndABadOneIsRefused() {
    const std::string replacement = "\xEF\xBF\xBD";
    CHECK(textOf("\"\\u00e9\"") == "\xC3\xA9");
    CHECK(textOf("\"\\u20AC\"") == "\xE2\x82\xAC");
    CHECK(textOf("\"\\u0041\"") == "A");
    CHECK_MSG(textOf("\"\\u0000\"") == std::string(1, '\0'), "a NUL escape still reads as a NUL, as it always did");
    // A surrogate pair is ONE character, in the shortest form. It was two three-byte halves (CESU-8), which is not UTF-8 and which the engine then wrote back.
    CHECK_MSG(textOf("\"\\ud83d\\ude00\"") == "\xF0\x9F\x98\x80", "a pair is one four-byte character");
    CHECK(textOf("\"\\uD83D\\uDE00\"") == "\xF0\x9F\x98\x80");
    CHECK_MSG(textOf("\"\\ud800\\udc00\"") == "\xF0\x90\x80\x80" && textOf("\"\\udbff\\udfff\"") == "\xF4\x8F\xBF\xBF", "the first and the last pair");
    // A half with no other half is not a character: the replacement character, and what follows it is read as itself.
    CHECK(textOf("\"\\ud83d\"") == replacement);
    CHECK(textOf("\"\\ude00\"") == replacement);
    CHECK(textOf("\"\\ud83dx\"") == replacement + "x");
    CHECK(textOf("\"\\ud83d\\u0041\"") == replacement + "A");
    CHECK(textOf("\"\\ud83d\\ud83d\\ude00\"") == replacement + "\xF0\x9F\x98\x80");
    CHECK(textOf("\"\\ude00\\ud83d\"") == replacement + replacement);
    // A \u that is not four hex digits is not an escape: it was read by strtoul, which stops at the first character that is not a digit and so made a NUL or a half-read number.
    for (const char* bad : {"\"\\u12G4\"", "\"\\u+123\"", "\"\\u 123\"", "\"\\u-001\"", "\"\\u12\"", "\"\\u\"", "\"\\uZZZZ\"", "\"\\u00e\""}) {
        CHECK_MSG(textOf(bad) == "<refused>", std::string("refused: ") + bad);
    }
    // And the reason is the right one: a document that ends inside the escape says it was cut short, one with a character that is no digit says that.
    Json::Value ignored;
    std::string why;
    CHECK_MSG(!Json::Parse("\"\\u12", ignored, why) && why.find("truncated \\u escape") != std::string::npos, "a document that ends inside the escape: " + why);
    CHECK_MSG(!Json::Parse("\"\\u", ignored, why) && why.find("truncated \\u escape") != std::string::npos, "and one that ends at its backslash and letter: " + why);
    CHECK_MSG(!Json::Parse("\"\\u12G4\"", ignored, why) && why.find("invalid \\u escape") != std::string::npos, "a letter that is no digit: " + why);
}

static void testTheWriterWritesValidUtf8WhateverItIsHanded() {
    const std::string replacement = "\xEF\xBF\xBD";
    struct Case { std::string raw; std::string written; const char* what; };
    const Case cases[] = {
        {"a\xFFz", "a" + replacement + "z", "a byte that begins nothing"},
        {"\xC3", replacement, "a lead byte at the end"},
        {"\xE2\x82", replacement + replacement, "a three-byte character cut short"},
        {"\xC0\x80", replacement + replacement, "an overlong NUL"},
        {"\xE0\x80\x80", replacement + replacement + replacement, "an overlong three-byte form"},
        {"\xE0\x9F\xBF", replacement + replacement + replacement, "the longest overlong three-byte form (U+07FF)"},
        {"\xF0\x80\x80\x80", replacement + replacement + replacement + replacement, "an overlong four-byte form"},
        {"\xF0\x8F\xBF\xBF", replacement + replacement + replacement + replacement, "the longest overlong four-byte form (U+FFFF)"},
        {"\xED\xA0\xBD\xED\xB8\x80", replacement + replacement + replacement + replacement + replacement + replacement, "CESU-8: two surrogate halves"},
        {"\xF4\x90\x80\x80", replacement + replacement + replacement + replacement, "past U+10FFFF"},
        {"\x80", replacement, "a continuation byte alone"},
        {"x\xC3y", "x" + replacement + "y", "a lead byte followed by an ASCII letter"},
    };
    for (const Case& item : cases) {
        const std::string written = writtenString(item.raw);
        CHECK_MSG(written == "\"" + item.written + "\"", std::string(item.what) + ": " + written);
        CHECK_MSG(strictUtf8(written), std::string(item.what) + " is valid UTF-8 when written");
    }
    // What is valid is not touched, down to the edges: the shortest forms, U+D7FF and U+E000 around the surrogates, U+FFFD itself, the last code point.
    for (const char* good : {"\xC3\xA9", "\xE2\x82\xAC", "\xF0\x9F\x98\x80", "\xEF\xBF\xBD", "\xF4\x8F\xBF\xBF", "\xED\x9F\xBF", "\xEE\x80\x80", "\xC2\x80", "\xDF\xBF", "\xE0\xA0\x80", "\xF0\x90\x80\x80", "plain ASCII"}) {
        CHECK_MSG(writtenString(good) == std::string("\"") + good + "\"", std::string("untouched: ") + good);
    }
    // A key is a string too, and two bad keys that clean to one are one key twice, which the writer refuses like any other repeat.
    Json::Writer keys(false);
    keys.BeginObject().Key("\xFF").Int(1).Key("\xFE").Int(2).EndObject();
    CHECK_MSG(!keys.Ok(), "two keys that are the same once cleaned are a key written twice");
    Json::Writer one(false);
    one.BeginObject().Key("k\xFF").Int(1).EndObject();
    const std::string text = one.Take();
    CHECK_MSG(text == "{\"k" + replacement + "\":1}" && strictUtf8(text), text);
    // The whole path: a document that came in as escapes and as raw bytes goes out as UTF-8 that reads back.
    Json::Value value;
    std::string error;
    CHECK(Json::Parse("{\"emoji\": \"\\ud83d\\ude00\", \"raw\": \"x\xFF" "y\"}", value, error));
    Json::Writer tree(false);
    tree.Tree(value);
    const std::string out = tree.Take();
    CHECK_MSG(strictUtf8(out) && out == "{\"emoji\":\"\xF0\x9F\x98\x80\",\"raw\":\"x" + replacement + "y\"}", out);
}

static void testAFloatReadsBackAsTheFloatEvenWhereTheReaderRoundsTwice() {
    // The reader parses to a double and casts: for 2 of the 2^32 floats the shortest text of the FLOAT is a double that sits where the cast rounds the other way. The shortest text
    // that does not read back as itself is left for 9 significant digits, which always does.
    union Bits { std::uint32_t u; float f; };
    for (const std::uint32_t bits : {0x15ae43fdu, 0x95ae43fdu}) {
        Bits b{bits};
        const std::string text = floatDoc(b.f);
        Bits back{};
        back.f = static_cast<float>(readBack(text));
        CHECK_MSG(back.u == bits, "wrote " + text + " for a float that came back as " + std::to_string(back.u));
    }
    // And the shortest stays the shortest for the ordinary ones: the check costs nothing where the text is already right.
    CHECK(floatDoc(0.1f) == "0.1" && floatDoc(1.0f / 3.0f) == "0.33333334" && floatDoc(0.25f) == "0.25");
    // A million floats from the whole range, by a generator that is not the library's: every one reads back as itself.
    std::uint64_t state = 0x9E3779B97F4A7C15ull;
    int wrong = 0;
    for (int i = 0; i < 1000000; ++i) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        Bits b{static_cast<std::uint32_t>(state >> 16)};
        if (!std::isfinite(b.f)) continue;
        Bits back{};
        back.f = static_cast<float>(readBack(floatDoc(b.f)));
        if (back.u != b.u && !(b.f == 0.0f && back.f == 0.0f)) ++wrong;
    }
    CHECK_MSG(wrong == 0, std::to_string(wrong) + " of a million floats did not read back as themselves");
}

static void runTests() {
    testParsesTheShapesTheEngineWrites();
    testDeepNestingIsRefusedRatherThanRecursedInto();
    testTrailingContentIsRejected();
    testDuplicateKeysTakeTheLastValue();
    testNonFiniteLiteralsAreNotNumbers();
    testMalformedInputFailsWithAMessage();
    testMissingKeysFallBack();
    testKeysComeBackInTheOrderTheFileWroteThem();
    testTheMapUnderneathIsStillAlphabetical();
    testObjectsInsideArraysKeepTheirOwnOrder();
    testARepeatedKeyKeepsItsFirstPlaceAndItsLastValue();
    testKeysAddedAfterTheParseFollowInMapOrder();
    testAnObjectBuiltInCodeIsInMapOrder();
    testCopiesAndMovesKeepTheOrder();
    testAnythingButAnObjectHasNoKeys();
    testAByteOrderMarkIsNotPartOfTheDocument();
    testANumberIsReadWhateverTheLocalesDecimalPointIs();
    testTheStrictParseRefusesARepeatedKeyAndNothingElse();
    testTheWriterWritesTheDocumentItWasToldAndTheParserReadsItBack();
    testTheWritersStringsSurviveTheParserWhateverTheyHold();
    testTheWritersNumbersAreTheShortestThatReadBackAndAlwaysUseAPoint();
    testTheWriterRefusesNestingTheParserWouldRefuse();
    testTheWriterRecordsMisuseAndWritesNothingAfterIt();
    testTheWriterWritesAParsedTreeInTheOrderItsAuthorChose();
    testAnEscapeReadsAsTheCharacterItNamesAndABadOneIsRefused();
    testTheWriterWritesValidUtf8WhateverItIsHanded();
    testAFloatReadsBackAsTheFloatEvenWhereTheReaderRoundsTwice();
    testThePrintfRouteForNumbersIsHeldInTheCLocaleAndUnderACommaOne();
}

// 572 is the count measured on a machine with no comma-decimal locale (GCC 13.3, Linux x64, Release, run as root: the three legs that need one say NOT CHECKED and the suite ends
// Skipped); with a locale installed (de_DE.UTF-8 made by localedef, LOCPATH) it is 630, never lower. Nothing else varies by configuration: the printf route for numbers is
// called directly, so a standard library with std::to_chars for floating point and one without run the same checks.
TEST_MAIN("test_json", 572)
