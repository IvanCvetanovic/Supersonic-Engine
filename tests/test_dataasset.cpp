// Data assets (card HU16): the typed record and its file, what a run computed with, and the registry that loads it.
//
// The rule this suite holds is that nothing is silently lost or silently changed: every kind of field comes back from the
// file to the bit, a file that cannot be read says why, a field the file got wrong keeps its default and says so, and the
// hash a recording keeps moves when what the run computes with moves and not when only the file's spelling does.

#include "TestHarness.hpp"

#include "core/DataAsset.hpp"

#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

using namespace Supersonic;
using Supersonic::ComponentFields::Field;

namespace {

struct UnitStats {
    bool armoured{false};
    int health{100};
    float speed{2.5f};
    std::string label{"Grunt"};
    glm::vec2 size{1.0f, 2.0f};
    glm::vec3 offset{0.0f};
    glm::vec4 tint{1.0f, 1.0f, 1.0f, 1.0f};
    EntityRef leader{};
    AssetLink icon{};
};

bool registerUnit() {
    return RegisterDataType<UnitStats>("unit",
                                       Field("armoured", &UnitStats::armoured), Field("health", &UnitStats::health),
                                       Field("speed", &UnitStats::speed), Field("label", &UnitStats::label),
                                       Field("size", &UnitStats::size), Field("offset", &UnitStats::offset),
                                       Field("tint", &UnitStats::tint), Field("leader", &UnitStats::leader),
                                       Field("icon", &UnitStats::icon));
}

// Every kind with a value that a careless writer would lose.
DataAsset awkwardUnit() {
    DataAsset asset = DefaultDataAsset(*DataTypes::Find("unit"));
    auto set = [&](const char* name, DataValue value) {
        for (DataAsset::Field& field : asset.fields) {
            if (field.name == name) field.value = std::move(value);
        }
    };
    set("armoured", true);
    set("health", -2147483647);
    set("speed", 0.1f);
    set("label", std::string("a \"quoted\"\\ line\nand \xC3\xA9"));
    set("size", glm::vec2(1.0e-7f, -0.0f));
    set("offset", glm::vec3(16777217.0f, -1.0f / 3.0f, 3.4028235e38f));
    set("tint", glm::vec4(0.25f, 0.5f, 0.75f, 0.0f));
    set("leader", EntityRef{EntityIds::kMax});
    set("icon", AssetLink{"0123456789abcdef0123456789abcdef", "assets/textures/archer.png"});
    return asset;
}

bool sameBits(const DataValue& a, const DataValue& b) {
    if (a.index() != b.index()) return false;
    auto bits = [](float f) {
        uint32_t u = 0;
        std::memcpy(&u, &f, sizeof(u));
        return u;
    };
    if (const float* x = std::get_if<float>(&a)) return bits(*x) == bits(std::get<float>(b));
    if (const glm::vec2* x = std::get_if<glm::vec2>(&a)) {
        const glm::vec2& y = std::get<glm::vec2>(b);
        return bits(x->x) == bits(y.x) && bits(x->y) == bits(y.y);
    }
    if (const glm::vec3* x = std::get_if<glm::vec3>(&a)) {
        const glm::vec3& y = std::get<glm::vec3>(b);
        return bits(x->x) == bits(y.x) && bits(x->y) == bits(y.y) && bits(x->z) == bits(y.z);
    }
    if (const glm::vec4* x = std::get_if<glm::vec4>(&a)) {
        const glm::vec4& y = std::get<glm::vec4>(b);
        return bits(x->x) == bits(y.x) && bits(x->y) == bits(y.y) && bits(x->z) == bits(y.z) && bits(x->w) == bits(y.w);
    }
    return a == b;
}

bool sameRecord(const DataAsset& a, const DataAsset& b) {
    if (a.type != b.type || a.fields.size() != b.fields.size()) return false;
    for (size_t i = 0; i < a.fields.size(); ++i) {
        if (a.fields[i].name != b.fields[i].name || !sameBits(a.fields[i].value, b.fields[i].value)) return false;
    }
    return true;
}

DataAsset parsed(const std::string& text, DataParse* report = nullptr) {
    DataAsset asset;
    const DataParse result = ParseDataAsset(text, asset);
    CHECK_MSG(result.ok, "expected to parse: " + result.error);
    if (report != nullptr) *report = result;
    return asset;
}

bool mentions(const std::vector<std::string>& lines, const std::string& word) {
    for (const std::string& line : lines) {
        if (line.find(word) != std::string::npos) return true;
    }
    return false;
}

void testRegistrationRefusesWhatCannotBeRead() {
    DataTypes::Clear();
    auto schema = [](const char* type, std::vector<const char*> names) {
        DataSchema s;
        s.type = type;
        for (const char* name : names) s.fields.push_back(DataField{name, DataValue(0)});
        return s;
    };
    CHECK(!DataTypes::Register(schema("", {"a"})));
    CHECK(!DataTypes::Register(schema("t", {})));
    CHECK(!DataTypes::Register(schema("t", {""})));
    CHECK(!DataTypes::Register(schema("t", {"a", "a"})));
    CHECK(DataTypes::Find("t") == nullptr);
    const uint64_t before = DataTypes::Generation();
    CHECK(DataTypes::Register(schema("t", {"a", "b"})));
    CHECK(DataTypes::Generation() != before);
    CHECK_MSG(!DataTypes::Register(schema("t", {"c"})), "a taken type is not replaced");
    CHECK(DataTypes::Find("t") != nullptr && DataTypes::Find("t")->fields.size() == 2);
    CHECK(DataTypes::Find("t")->IndexOf("b") == 1);
    CHECK(DataTypes::Find("t")->IndexOf("c") == -1);
    CHECK(DataTypes::Register(schema("a_type", {"a"})));
    CHECK(DataTypes::Names() == std::vector<std::string>({"a_type", "t"}));
    CHECK(DataTypes::Unregister("t"));
    CHECK(!DataTypes::Unregister("t"));
    CHECK(DataTypes::Find("t") == nullptr);
    DataTypes::Clear();
    CHECK(DataTypes::Names().empty());
}

void testDefaultsComeFromTheStruct() {
    DataTypes::Clear();
    CHECK(registerUnit());
    CHECK_MSG(!registerUnit(), "the same type twice is refused");
    const DataAsset asset = DefaultDataAsset(*DataTypes::Find("unit"));
    CHECK(asset.type == "unit" && asset.fields.size() == 9);
    CHECK(asset.fields[0].name == "armoured" && asset.fields[8].name == "icon");
    CHECK(asset.Get<int>("health") == 100);
    CHECK(asset.Get<float>("speed") == 2.5f);
    CHECK(asset.Get<std::string>("label") == "Grunt");
    CHECK(asset.Get<glm::vec2>("size") == glm::vec2(1.0f, 2.0f));
    CHECK_MSG(asset.Get<int>("speed", 7) == 7, "a field of another kind is the fallback");
    CHECK(asset.Get<int>("nothing", 9) == 9);
    CHECK(asset.Find("nothing") == nullptr);
    CHECK(asset.Find("health") != nullptr && KindOf(*asset.Find("health")) == DataKind::Int);
    CHECK(KindOf(*asset.Find("icon")) == DataKind::Asset && KindOf(*asset.Find("leader")) == DataKind::Entity);
}

void testEveryKindComesBackFromTheFileToTheBit() {
    DataTypes::Clear();
    CHECK(registerUnit());
    const DataAsset original = awkwardUnit();
    const std::string text = WriteDataAsset(original);
    DataParse report;
    const DataAsset back = parsed(text, &report);
    CHECK_MSG(report.warnings.empty(), "a written file reads without a warning: " + (report.warnings.empty() ? std::string() : report.warnings.front()));
    CHECK_MSG(sameRecord(original, back), "the record changed on the way through the file:\n" + text);
    CHECK(DataContentHash(original) == DataContentHash(back));
    CHECK_MSG(WriteDataAsset(back) == text, "writing what was read writes the same text");

    // The control: a record that differs in one field by one bit is not the same record.
    DataAsset nudged = back;
    for (DataAsset::Field& field : nudged.fields) {
        if (field.name == "speed") field.value = std::nextafter(std::get<float>(field.value), 1.0f);
    }
    CHECK(!sameRecord(original, nudged));
    CHECK(DataContentHash(original) != DataContentHash(nudged));
}

void testAFieldTheFileLeavesOutKeepsItsDefault() {
    DataTypes::Clear();
    CHECK(registerUnit());
    DataParse report;
    const DataAsset asset = parsed(R"({"type": "unit", "fields": {"health": 7}})", &report);
    CHECK(report.warnings.empty());
    CHECK(asset.Get<int>("health") == 7);
    CHECK(asset.Get<float>("speed") == 2.5f);
    CHECK(asset.Get<std::string>("label") == "Grunt");
    const DataAsset bare = parsed(R"({"type": "unit"})");
    CHECK(sameRecord(bare, DefaultDataAsset(*DataTypes::Find("unit"))));
}

void testAFileThatCannotBeReadSaysWhy() {
    DataTypes::Clear();
    CHECK(registerUnit());
    auto refused = [](const std::string& text, const std::string& word) {
        DataAsset asset;
        const DataParse result = ParseDataAsset(text, asset);
        CHECK_MSG(!result.ok && result.error.find(word) != std::string::npos, "for " + text + " expected '" + word + "', got '" + result.error + "'");
    };
    refused("{\"type\": \"unit\",", "offset");
    refused("[1, 2]", "object");
    refused("{\"fields\": {}}", "type");
    refused("{\"type\": 5}", "type");
    refused("{\"type\": \"nothing\"}", "nothing");
    refused("{\"type\": \"unit\", \"fields\": [1]}", "fields");
    refused("{\"type\": \"unit\", \"fields\": {\"health\": 1, \"health\": 2}}", "twice");
    refused("{\"type\": \"unit\", \"typo\": {}}", "typo");
}

void testWhatAFileGotWrongIsAWarningAndKeepsTheDefault() {
    DataTypes::Clear();
    CHECK(registerUnit());
    DataParse report;
    const DataAsset asset = parsed(
        R"({"type": "unit", "fields": {"helth": 3, "health": "100", "armoured": 1, "speed": true, "label": 4,
            "size": [1], "offset": {"x": 1}, "tint": [1, 2, 3, "4"], "leader": "bob", "icon": 7}})",
        &report);
    CHECK_MSG(report.warnings.size() == 10, "one warning per wrong field, got " + std::to_string(report.warnings.size()));
    for (const char* name : {"helth", "health", "armoured", "speed", "label", "size", "offset", "tint", "leader", "icon"}) {
        CHECK_MSG(mentions(report.warnings, std::string("\"") + name + "\""), std::string("the warnings name ") + name);
    }
    CHECK_MSG(sameRecord(asset, DefaultDataAsset(*DataTypes::Find("unit"))), "a field that could not be read keeps its default");

    DataParse second;
    const DataAsset lenient = parsed(R"({"type": "unit", "fields": {"health": 3.75, "leader": -4, "icon": "assets/x.png", "speed": 1e300}})", &second);
    CHECK_MSG(second.warnings.size() == 3, "a fractional int, a negative id and a number no float holds are warnings; got " + std::to_string(second.warnings.size()));
    CHECK(lenient.Get<int>("health") == 100);
    CHECK(lenient.Get<float>("speed") == 2.5f);
    CHECK(lenient.Get<EntityRef>("leader") == EntityRef{});
    CHECK_MSG(lenient.Get<AssetLink>("icon") == (AssetLink{"", "assets/x.png"}), "a bare string is a path");
    DataParse third;
    const DataAsset partial = parsed(R"({"type": "unit", "fields": {"icon": {"guid": "abc", "other": 1}}})", &third);
    CHECK(mentions(third.warnings, "\"icon\""));
    CHECK_MSG(partial.Get<AssetLink>("icon") == AssetLink{}, "a reference with a member it does not have is not half-read");
}

void testTheHashIsOfWhatTheRunComputedWith() {
    DataTypes::Clear();
    CHECK(registerUnit());
    const std::string one = R"({"type": "unit", "fields": {"health": 5, "speed": 1.5}})";
    const std::string spaced = "{\r\n  \"fields\": {\r\n    \"speed\": 1.5,\r\n    \"health\": 5\r\n  },\r\n  \"type\": \"unit\"\r\n}\r\n";
    const uint64_t base = DataContentHash(parsed(one));
    CHECK_MSG(DataContentHash(parsed(spaced)) == base, "line endings, spacing and key order do not move the hash");
    CHECK_MSG(DataContentHash(parsed(R"({"type": "unit", "fields": {"health": 6, "speed": 1.5}})")) != base, "a changed value moves it");
    CHECK_MSG(DataContentHash(parsed(R"({"type": "unit", "fields": {"health": 5, "speed": 1.5, "label": "X"}})")) != base, "a changed string moves it");
    CHECK_MSG(DataContentHash(parsed(R"({"type": "unit", "fields": {"health": 5, "speed": 1.5, "size": [1.0, -0.0]}})")) !=
                  DataContentHash(parsed(R"({"type": "unit", "fields": {"health": 5, "speed": 1.5, "size": [1.0, 0.0]}})")),
              "the sign of a zero is part of what a tick computes with");

    // A reference that has a GUID is the file it names, wherever that file sits now; one without is its path.
    auto withIcon = [&](const std::string& icon) { return DataContentHash(parsed("{\"type\": \"unit\", \"fields\": {\"icon\": " + icon + "}}")); };
    CHECK(withIcon(R"({"guid": "aa", "path": "assets/a.png"})") == withIcon(R"({"guid": "aa", "path": "assets/moved/a.png"})"));
    CHECK(withIcon(R"({"guid": "aa", "path": "assets/a.png"})") != withIcon(R"({"guid": "bb", "path": "assets/a.png"})"));
    CHECK(withIcon(R"("assets/a.png")") != withIcon(R"("assets/b.png")"));
    CHECK(withIcon(R"({"guid": "aa"})") != withIcon(R"({"path": "aa"})"));

    // The type's own shape: the order it lists fields in does not matter, a default does.
    const uint64_t first = DataContentHash(parsed(R"({"type": "unit", "fields": {}})"));
    CHECK(DataTypes::Unregister("unit"));
    DataSchema reordered;
    reordered.type = "unit";
    CHECK(registerUnit());
    reordered = *DataTypes::Find("unit");
    CHECK(DataTypes::Unregister("unit"));
    std::swap(reordered.fields[0], reordered.fields[8]);
    CHECK(DataTypes::Register(reordered));
    CHECK_MSG(DataContentHash(parsed(R"({"type": "unit"})")) == first, "the order a type lists its fields in does not move the hash");
    CHECK(DataTypes::Unregister("unit"));
    reordered.fields[static_cast<size_t>(1)].defaultValue = DataValue(101);
    CHECK(DataTypes::Register(reordered));
    CHECK_MSG(DataContentHash(parsed(R"({"type": "unit"})")) != first, "a changed default changes what a run computes with");
}

void testAStructReadsItsOwnTypeBack() {
    DataTypes::Clear();
    CHECK(registerUnit());
    const DataAsset asset = awkwardUnit();
    const std::optional<UnitStats> stats = ReadData<UnitStats>(asset);
    CHECK(stats.has_value());
    if (stats) {
        CHECK(stats->armoured && stats->health == -2147483647 && stats->speed == 0.1f);
        CHECK(stats->label == asset.Get<std::string>("label"));
        CHECK(stats->leader.id == EntityIds::kMax);
        CHECK(stats->icon.path == "assets/textures/archer.png");
        CHECK(stats->offset.x == 16777217.0f && stats->tint.w == 0.0f);
    }
    DataAsset other = asset;
    other.type = "something_else";
    CHECK(!ReadData<UnitStats>(other).has_value());

    struct Nothing {
        int a{0};
    };
    CHECK_MSG(!ReadData<Nothing>(asset).has_value(), "a struct that was never registered reads nothing");
}

void runTests() {
    testRegistrationRefusesWhatCannotBeRead();
    testDefaultsComeFromTheStruct();
    testEveryKindComesBackFromTheFileToTheBit();
    testAFieldTheFileLeavesOutKeepsItsDefault();
    testAFileThatCannotBeReadSaysWhy();
    testWhatAFileGotWrongIsAWarningAndKeepsTheDefault();
    testTheHashIsOfWhatTheRunComputedWith();
    testAStructReadsItsOwnTypeBack();
    DataTypes::Clear();
}

}  // namespace

TEST_MAIN("test_dataasset", 60)
