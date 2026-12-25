// Unit AI (card HS8, core/AiBrain.hpp): the brain files and their errors, and the leaf registry. CPU only, no device.

#include "TestHarness.hpp"

#include "core/AiBrain.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

std::string readWhole(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    std::ostringstream out;
    out << file.rdbuf();
    return out.str();
}

// The line number "name:line: message" gives, or -1.
int lineOfError(const std::string& error, const std::string& name = "b") {
    const std::string prefix = name + ":";
    if (error.rfind(prefix, 0) != 0) return -1;
    size_t at = prefix.size();
    int line = 0;
    while (at < error.size() && error[at] >= '0' && error[at] <= '9') line = line * 10 + (error[at++] - '0');
    return at < error.size() && error[at] == ':' && line > 0 ? line : -1;
}

struct Refused {
    const char* what;
    int line;                 // the line the error must name
    const char* says;         // a part of the message
    std::string text;
};

// A tree with `tree` as the value of "Tree", on line 3.
std::string treeBrain(const std::string& tree) { return "{\n\"Version\": 1,\n\"Tree\": " + tree + "\n}\n"; }

// A state machine brain, "States" on line 3.
std::string stateBrain(const std::string& states, const std::string& after = "") { return "{\n\"Version\": 1,\n\"States\": " + states + after + "\n}\n"; }

std::string nested(int levels) {
    // A chain of Inverters `levels` deep with an Action at the bottom: levels + 1 nodes deep.
    std::string out = "{\"Type\": \"Action\", \"Leaf\": \"a\"}";
    for (int i = 0; i < levels; ++i) out = "{\"Type\": \"Inverter\", \"Children\": [" + out + "]}";
    return out;
}

std::string many(const std::string& one, int count) {
    std::string out;
    for (int i = 0; i < count; ++i) out += (i == 0 ? "" : ",") + one;
    return out;
}

void refusals(const std::vector<Refused>& cases) {
    for (const Refused& c : cases) {
        AiBrain brain;
        brain.period = 77;
        std::string error;
        const bool read = ParseAiBrain("b", c.text, brain, error);
        CHECK_MSG(!read, std::string(c.what) + " was accepted");
        CHECK_MSG(lineOfError(error) == c.line, std::string(c.what) + ": expected line " + std::to_string(c.line) + ", got \"" + error + "\"");
        CHECK_MSG(error.find(c.says) != std::string::npos, std::string(c.what) + ": \"" + error + "\" does not say " + c.says);
        CHECK_MSG(brain.period == 77 && brain.nodes.empty() && brain.states.empty(), std::string(c.what) + ": the brain was touched");
    }
}

void testTheFixtureBrainLoads() {
    const std::string text = readWhole("tests/fixtures/ai/guard.aibrain");
    CHECK(!text.empty());
    AiBrain brain;
    std::string error;
    CHECK_MSG(ParseAiBrain("guard", text, brain, error), error);
    CHECK(brain.IsTree() && brain.period == 4);
    CHECK_MSG(brain.keys.size() == 4, std::to_string(brain.keys.size()));
    if (brain.keys.size() == 4) {
        CHECK(brain.keys[0].name == "enemy" && brain.keys[0].type == AiType::Id && brain.keys[0].initial == (AiCell{0u, 0u, 0u}));
        CHECK(brain.keys[1].name == "shots" && brain.keys[1].type == AiType::Int && brain.keys[1].initial[0] == 3u);
        CHECK(brain.keys[2].type == AiType::Float && brain.keys[2].initial[0] == 0x3F000000u);
        CHECK(brain.keys[3].type == AiType::Vec3 && brain.keys[3].initial == (AiCell{0x40000000u, 0u, 0x40400000u}));
    }
    // Root, its two sequences, their children, then the cooldown's child: each composite's children one after another.
    CHECK_MSG(brain.nodes.size() == 8, std::to_string(brain.nodes.size()));
    if (brain.nodes.size() == 8) {
        CHECK(brain.nodes[0].type == AiNodeType::Selector && brain.nodes[0].reactive && brain.nodes[0].first == 1 && brain.nodes[0].count == 2);
        CHECK(brain.nodes[1].type == AiNodeType::Sequence && !brain.nodes[1].reactive && brain.nodes[1].count == 2);
        CHECK(brain.nodes[2].type == AiNodeType::Sequence && brain.nodes[2].count == 2);
        const AiNode& condition = brain.nodes[brain.nodes[1].first];
        const AiNode& cooldown = brain.nodes[brain.nodes[1].first + 1u];
        CHECK(condition.type == AiNodeType::Condition && condition.leaf >= 0 && brain.leaves[condition.leaf].condition && brain.leaves[condition.leaf].name == "sees_enemy");
        CHECK(brain.leaves[condition.leaf].args == std::vector<double>{8.0} && brain.leaves[condition.leaf].keys == std::vector<uint16_t>{0});
        CHECK(cooldown.type == AiNodeType::Cooldown && cooldown.param == 30 && cooldown.count == 1);
        const AiNode& shoot = brain.nodes[cooldown.first];
        CHECK(shoot.type == AiNodeType::Action && brain.leaves[shoot.leaf].name == "shoot" && brain.leaves[shoot.leaf].keys == (std::vector<uint16_t>{0, 1}));
        CHECK(!brain.leaves[shoot.leaf].condition && brain.leaves[shoot.leaf].line == 18);
        const AiNode& wait = brain.nodes[brain.nodes[2].first + 1u];
        CHECK(wait.type == AiNodeType::Wait && wait.param == 60);
    }
    // Every child comes after its parent, which is what the walk relies on.
    for (size_t n = 0; n < brain.nodes.size(); ++n) CHECK(brain.nodes[n].count == 0 || brain.nodes[n].first > n);
}

void testAStateBrainReads() {
    const std::string text = R"({
  "Version": 1,
  "Initial": "Chase",
  "States": [
    { "Name": "Idle", "Update": "idle",
      "Transitions": [ { "To": "Chase", "When": [ "sees", { "Leaf": "hurt", "Not": true, "Args": [2, 3] } ], "AfterTicks": 5 } ] },
    { "Name": "Chase", "Enter": "start", "Update": { "Leaf": "chase", "Args": [1] }, "Exit": "stop" }
  ]
})";
    AiBrain brain;
    std::string error;
    CHECK_MSG(ParseAiBrain("b", text, brain, error), error);
    CHECK(!brain.IsTree() && brain.period == 1 && brain.initial == 1 && brain.states.size() == 2);
    if (brain.states.size() != 2) return;
    const AiState& idle = brain.states[0];
    CHECK(idle.name == "Idle" && idle.enter < 0 && idle.exit < 0 && idle.update >= 0 && idle.transitions.size() == 1);
    if (idle.transitions.size() != 1) return;
    const AiTransition& t = idle.transitions[0];
    CHECK(t.to == 1 && t.afterTicks == 5 && t.when.size() == 2);
    if (t.when.size() == 2) {
        CHECK(!t.when[0].negate && brain.leaves[t.when[0].leaf].name == "sees" && brain.leaves[t.when[0].leaf].condition);
        CHECK(t.when[1].negate && brain.leaves[t.when[1].leaf].args == (std::vector<double>{2.0, 3.0}));
    }
    const AiState& chase = brain.states[1];
    CHECK(chase.enter >= 0 && chase.update >= 0 && chase.exit >= 0 && chase.transitions.empty());
    CHECK(!brain.leaves[chase.enter].condition && brain.leaves[chase.update].args == std::vector<double>{1.0});
}

void testWhatIsRefused() {
    refusals({
        {"not JSON", 3, "expected", "{\n\"Version\": 1,\n\"Tree\" {}\n}\n"},
        {"a repeated key", 3, "given twice", "{\n\"Version\": 1,\n\"Version\": 1\n}\n"},
        {"not an object", 1, "object", "[1]"},
        {"no version", 1, "Version", "{\n\"Tree\": {}\n}\n"},
        {"another version", 2, "Version", "{\n\"Version\": 2,\n\"Tree\": {}\n}\n"},
        {"an unknown property", 4, "\"Colour\"", "{\n\"Version\": 1,\n\"Tree\": {\"Type\": \"Wait\", \"Ticks\": 1},\n\"Colour\": 1\n}\n"},
        {"a tree and states", 4, "not both", "{\n\"Version\": 1,\n\"Tree\": {\"Type\": \"Wait\", \"Ticks\": 1},\n\"States\": []\n}\n"},
        {"neither", 1, "\"Tree\"", "{\n\"Version\": 1\n}\n"},
        {"Initial with a tree", 4, "\"Initial\"", "{\n\"Version\": 1,\n\"Tree\": {\"Type\": \"Wait\", \"Ticks\": 1},\n\"Initial\": \"x\"\n}\n"},
        {"period 0", 3, "Period", "{\n\"Version\": 1,\n\"Period\": 0,\n\"Tree\": {\"Type\": \"Wait\", \"Ticks\": 1}\n}\n"},
        {"a fractional period", 3, "Period", "{\n\"Version\": 1,\n\"Period\": 1.5,\n\"Tree\": {\"Type\": \"Wait\", \"Ticks\": 1}\n}\n"},
        {"a period past the most", 3, "Period", "{\n\"Version\": 1,\n\"Period\": 100001,\n\"Tree\": {\"Type\": \"Wait\", \"Ticks\": 1}\n}\n"},

        // The blackboard.
        {"a blackboard that is no list", 3, "Blackboard", "{\n\"Version\": 1,\n\"Blackboard\": {},\n\"Tree\": {\"Type\": \"Wait\", \"Ticks\": 1}\n}\n"},
        {"a key with no name", 4, "\"Key\"", "{\n\"Version\": 1,\n\"Blackboard\": [\n{\"Type\": \"Int\"}\n],\n\"Tree\": {}\n}\n"},
        {"an empty name", 4, "\"Key\"", "{\n\"Version\": 1,\n\"Blackboard\": [\n{\"Key\": \"\", \"Type\": \"Int\"}\n],\n\"Tree\": {}\n}\n"},
        {"a key twice", 5, "\"x\"", "{\n\"Version\": 1,\n\"Blackboard\": [\n{\"Key\": \"x\", \"Type\": \"Int\"},\n{\"Key\": \"x\", \"Type\": \"Int\"}\n],\n\"Tree\": {}\n}\n"},
        {"a long name", 4, "\"Key\"", "{\n\"Version\": 1,\n\"Blackboard\": [\n{\"Key\": \"" + std::string(65, 'k') + "\", \"Type\": \"Int\"}\n],\n\"Tree\": {}\n}\n"},
        {"an unknown type", 4, "Type", "{\n\"Version\": 1,\n\"Blackboard\": [\n{\"Key\": \"x\", \"Type\": \"String\"}\n],\n\"Tree\": {}\n}\n"},
        {"a fraction for an Int", 5, "Default", "{\n\"Version\": 1,\n\"Blackboard\": [\n{\"Key\": \"x\", \"Type\": \"Int\",\n\"Default\": 1.5}\n],\n\"Tree\": {}\n}\n"},
        {"an Int out of range", 4, "Default", "{\n\"Version\": 1,\n\"Blackboard\": [\n{\"Key\": \"x\", \"Type\": \"Int\", \"Default\": 3000000000}\n],\n\"Tree\": {}\n}\n"},
        {"a word for a Float", 4, "Default", "{\n\"Version\": 1,\n\"Blackboard\": [\n{\"Key\": \"x\", \"Type\": \"Float\", \"Default\": \"a\"}\n],\n\"Tree\": {}\n}\n"},
        {"an Id's default", 4, "Default", "{\n\"Version\": 1,\n\"Blackboard\": [\n{\"Key\": \"x\", \"Type\": \"Id\", \"Default\": 5}\n],\n\"Tree\": {}\n}\n"},
        {"two numbers for a Vec3", 4, "Default", "{\n\"Version\": 1,\n\"Blackboard\": [\n{\"Key\": \"x\", \"Type\": \"Vec3\", \"Default\": [1, 2]}\n],\n\"Tree\": {}\n}\n"},
        {"an unknown key property", 4, "\"Unit\"", "{\n\"Version\": 1,\n\"Blackboard\": [\n{\"Key\": \"x\", \"Type\": \"Int\", \"Unit\": 1}\n],\n\"Tree\": {}\n}\n"},
        {"sixty-five keys", 3, "64", "{\n\"Version\": 1,\n\"Blackboard\": [" + [] {
             std::string keys;
             for (int i = 0; i < 65; ++i) keys += (i == 0 ? "" : ",") + std::string("{\"Key\": \"k") + std::to_string(i) + "\", \"Type\": \"Int\"}";
             return keys;
         }() + "],\n\"Tree\": {}\n}\n"},

        // Nodes.
        {"a node that is no object", 3, "node", treeBrain("5")},
        {"a node with no type", 3, "\"Type\"", treeBrain("{}")},
        {"an unknown node", 4, "\"Parrallel\"", treeBrain("{\n\"Type\": \"Parrallel\", \"Children\": []}")},
        {"a sequence with no children", 3, "Children", treeBrain("{\"Type\": \"Sequence\"}")},
        {"a sequence with an empty list", 3, "Children", treeBrain("{\"Type\": \"Sequence\", \"Children\": []}")},
        {"a decorator with two", 3, "one child", treeBrain("{\"Type\": \"Inverter\", \"Children\": [" + many("{\"Type\": \"Action\", \"Leaf\": \"a\"}", 2) + "]}")},
        {"a child out of line", 5, "\"Type\"", treeBrain("{\"Type\": \"Sequence\", \"Children\": [\n{\"Type\": \"Action\", \"Leaf\": \"a\"},\n{}]}")},
        {"a condition with no leaf", 3, "\"Leaf\"", treeBrain("{\"Type\": \"Condition\"}")},
        {"an action with children", 3, "\"Children\"", treeBrain("{\"Type\": \"Action\", \"Leaf\": \"a\", \"Children\": []}")},
        {"a wait with no ticks", 3, "Ticks", treeBrain("{\"Type\": \"Wait\"}")},
        {"a negative wait", 3, "Ticks", treeBrain("{\"Type\": \"Wait\", \"Ticks\": -1}")},
        {"a fractional cooldown", 3, "Ticks", treeBrain("{\"Type\": \"Cooldown\", \"Ticks\": 0.5, \"Children\": [{\"Type\": \"Action\", \"Leaf\": \"a\"}]}")},
        {"a cooldown with no ticks", 3, "Ticks", treeBrain("{\"Type\": \"Cooldown\", \"Children\": [{\"Type\": \"Action\", \"Leaf\": \"a\"}]}")},
        {"a repeater of a fraction", 3, "Times", treeBrain("{\"Type\": \"Repeater\", \"Times\": 1.5, \"Children\": [{\"Type\": \"Action\", \"Leaf\": \"a\"}]}")},
        {"a need of nothing", 3, "Need", treeBrain("{\"Type\": \"Parallel\", \"Need\": 0, \"Children\": [{\"Type\": \"Action\", \"Leaf\": \"a\"}]}")},
        {"a need past the children", 3, "Need", treeBrain("{\"Type\": \"Parallel\", \"Need\": 3, \"Children\": [" + many("{\"Type\": \"Action\", \"Leaf\": \"a\"}", 2) + "]}")},
        {"a reactive parallel", 3, "\"Reactive\"", treeBrain("{\"Type\": \"Parallel\", \"Reactive\": true, \"Children\": [{\"Type\": \"Action\", \"Leaf\": \"a\"}]}")},
        {"a reactive that is no bool", 3, "Reactive", treeBrain("{\"Type\": \"Sequence\", \"Reactive\": 1, \"Children\": [{\"Type\": \"Action\", \"Leaf\": \"a\"}]}")},
        {"args that are no numbers", 3, "Args", treeBrain("{\"Type\": \"Action\", \"Leaf\": \"a\", \"Args\": [\"x\"]}")},
        {"nine args", 3, "Args", treeBrain("{\"Type\": \"Action\", \"Leaf\": \"a\", \"Args\": [" + many("1", 9) + "]}")},
        {"an undeclared key", 3, "\"ghost\"", treeBrain("{\"Type\": \"Action\", \"Leaf\": \"a\", \"Keys\": [\"ghost\"]}")},
        {"seventeen levels", 3, "16", treeBrain(nested(16))},
        {"sixty-five children", 3, "64", treeBrain("{\"Type\": \"Sequence\", \"Children\": [" + many("{\"Type\": \"Action\", \"Leaf\": \"a\"}", 65) + "]}")},
        {"two hundred and fifty-seven nodes", 3, "256", treeBrain("{\"Type\": \"Sequence\", \"Children\": [" +
            many("{\"Type\": \"Sequence\", \"Children\": [" + many("{\"Type\": \"Action\", \"Leaf\": \"a\"}", 63) + "]}", 4) + "]}")},

        // States.
        {"states that are no list", 3, "States", stateBrain("{}")},
        {"no states", 3, "States", stateBrain("[]")},
        {"a state with no name", 3, "\"Name\"", stateBrain("[{}]")},
        {"a name twice", 4, "\"A\"", stateBrain("[{\"Name\": \"A\"},\n{\"Name\": \"A\"}]")},
        {"an unknown initial", 4, "\"B\"", stateBrain("[{\"Name\": \"A\"}]", ",\n\"Initial\": \"B\"")},
        {"a transition to nowhere", 4, "\"B\"", stateBrain("[{\"Name\": \"A\", \"Transitions\": [\n{\"To\": \"B\"}]}]")},
        {"a transition with no target", 4, "\"To\"", stateBrain("[{\"Name\": \"A\", \"Transitions\": [\n{}]}]")},
        {"negative ticks", 3, "AfterTicks", stateBrain("[{\"Name\": \"A\", \"Transitions\": [{\"To\": \"A\", \"AfterTicks\": -2}]}]")},
        {"a condition that is a number", 3, "When", stateBrain("[{\"Name\": \"A\", \"Transitions\": [{\"To\": \"A\", \"When\": [4]}]}]")},
        {"a Not that is no bool", 3, "Not", stateBrain("[{\"Name\": \"A\", \"Transitions\": [{\"To\": \"A\", \"When\": [{\"Leaf\": \"x\", \"Not\": 1}]}]}]")},
        {"a Not on a hook", 3, "\"Not\"", stateBrain("[{\"Name\": \"A\", \"Update\": {\"Leaf\": \"x\", \"Not\": true}}]")},
        {"a hook that is a number", 3, "Enter", stateBrain("[{\"Name\": \"A\", \"Enter\": 3}]")},
        {"an unknown state property", 3, "\"OnTick\"", stateBrain("[{\"Name\": \"A\", \"OnTick\": \"x\"}]")},
        {"sixty-five states", 3, "64", stateBrain("[" + [] {
             std::string states;
             for (int i = 0; i < 65; ++i) states += (i == 0 ? "" : ",") + std::string("{\"Name\": \"s") + std::to_string(i) + "\"}";
             return states;
         }() + "]")},
        {"thirty-three transitions", 3, "32", stateBrain("[{\"Name\": \"A\", \"Transitions\": [" + many("{\"To\": \"A\"}", 33) + "]}]")},
        {"nine conditions", 3, "8", stateBrain("[{\"Name\": \"A\", \"Transitions\": [{\"To\": \"A\", \"When\": [" + many("\"x\"", 9) + "]}]}]")},
    });

    // Sixteen levels, 64 children and 256 nodes are the most allowed.
    AiBrain brain;
    std::string error;
    CHECK_MSG(ParseAiBrain("b", treeBrain(nested(15)), brain, error), error);
    CHECK_MSG(ParseAiBrain("b", treeBrain("{\"Type\": \"Sequence\", \"Children\": [" + many("{\"Type\": \"Action\", \"Leaf\": \"a\"}", 64) + "]}"), brain, error), error);
    CHECK(brain.nodes.size() == 65);
    const std::string twoFiftySix = "{\"Type\": \"Sequence\", \"Children\": [" + many("{\"Type\": \"Sequence\", \"Children\": [" + many("{\"Type\": \"Action\", \"Leaf\": \"a\"}", 63) + "]}", 3) +
                                    ",{\"Type\": \"Sequence\", \"Children\": [" + many("{\"Type\": \"Action\", \"Leaf\": \"a\"}", 62) + "]}]}";
    CHECK_MSG(ParseAiBrain("b", treeBrain(twoFiftySix), brain, error), error);
    CHECK_MSG(brain.nodes.size() == 256, std::to_string(brain.nodes.size()));
}

// The control of the line oracle: the same fault one line further down names the new line.
void testTheLineFollowsTheFault() {
    for (int extra = 0; extra < 3; ++extra) {
        const std::string text = "{\n\"Version\": 1,\n" + std::string(static_cast<size_t>(extra), '\n') + "\"Period\": 0,\n\"Tree\": {\"Type\": \"Wait\", \"Ticks\": 1}\n}\n";
        AiBrain brain;
        std::string error;
        CHECK(!ParseAiBrain("b", text, brain, error));
        CHECK_MSG(lineOfError(error) == 3 + extra, error);
    }
    CHECK(lineOfError("b:12: no") == 12);
    CHECK(lineOfError("other:12: no") == -1);
}

void testTheFingerprintIsWhatARunDependsOn() {
    const auto print = [](const std::string& text) {
        AiBrain brain;
        std::string error;
        CHECK_MSG(ParseAiBrain("b", text, brain, error), error);
        return brain.Fingerprint();
    };
    const std::string base = "{\"Version\": 1, \"Blackboard\": [{\"Key\": \"a\", \"Type\": \"Int\", \"Default\": 1}], \"Tree\": {\"Type\": \"Wait\", \"Ticks\": 4}}";
    const std::string spaced = "{\n  \"Tree\": {\"Ticks\": 4, \"Type\": \"Wait\"},\n  \"Blackboard\": [ {\"Default\": 1, \"Type\": \"Int\", \"Key\": \"a\"} ],\n \"Version\": 1 }";
    CHECK(print(base) == print(spaced));
    CHECK(print(base) != 0);
    CHECK(print(base) != print("{\"Version\": 1, \"Blackboard\": [{\"Key\": \"a\", \"Type\": \"Int\", \"Default\": 1}], \"Tree\": {\"Type\": \"Wait\", \"Ticks\": 5}}"));
    CHECK(print(base) != print("{\"Version\": 1, \"Blackboard\": [{\"Key\": \"a\", \"Type\": \"Int\", \"Default\": 2}], \"Tree\": {\"Type\": \"Wait\", \"Ticks\": 4}}"));
    CHECK(print(base) != print("{\"Version\": 1, \"Blackboard\": [{\"Key\": \"b\", \"Type\": \"Int\", \"Default\": 1}], \"Tree\": {\"Type\": \"Wait\", \"Ticks\": 4}}"));
    CHECK(print(base) != print("{\"Version\": 1, \"Period\": 2, \"Blackboard\": [{\"Key\": \"a\", \"Type\": \"Int\", \"Default\": 1}], \"Tree\": {\"Type\": \"Wait\", \"Ticks\": 4}}"));
    const std::string action = "{\"Version\": 1, \"Tree\": {\"Type\": \"Action\", \"Leaf\": \"a\", \"Args\": [1]}}";
    CHECK(print(action) != print("{\"Version\": 1, \"Tree\": {\"Type\": \"Action\", \"Leaf\": \"b\", \"Args\": [1]}}"));
    CHECK(print(action) != print("{\"Version\": 1, \"Tree\": {\"Type\": \"Action\", \"Leaf\": \"a\", \"Args\": [2]}}"));
    const std::string states = "{\"Version\": 1, \"States\": [{\"Name\": \"A\", \"Transitions\": [{\"To\": \"A\", \"When\": [\"x\"]}]}]}";
    CHECK(print(states) != print("{\"Version\": 1, \"States\": [{\"Name\": \"A\", \"Transitions\": [{\"To\": \"A\", \"When\": [{\"Leaf\": \"x\", \"Not\": true}]}]}]}"));
}

AiStatus answerRunning(AiContext&) { return AiStatus::Running; }
AiStatus answerSuccess(AiContext&) { return AiStatus::Success; }
bool answerTrue(AiContext&) { return true; }

void testTheLeafRegistry() {
    AiLeafRegistry leaves;
    const uint64_t start = leaves.Version();
    CHECK(leaves.RegisterAction("walk", answerRunning));
    CHECK(leaves.Version() != start);
    CHECK(!leaves.RegisterAction("walk", answerSuccess));   // taken
    CHECK(!leaves.RegisterAction("", answerSuccess));
    CHECK(!leaves.RegisterAction("null", nullptr));
    CHECK(leaves.RegisterCondition("walk", answerTrue));    // the other kind may have the same name
    CHECK(!leaves.RegisterCondition("walk", answerTrue));
    CHECK(leaves.FindAction("walk") == answerRunning);
    CHECK(leaves.FindCondition("walk") == answerTrue);
    CHECK(leaves.FindAction("run") == nullptr && leaves.FindCondition("run") == nullptr);
    const uint64_t before = leaves.Version();
    CHECK(!leaves.Remove("run"));
    CHECK(leaves.Version() == before);
    CHECK(leaves.Remove("walk"));
    CHECK(leaves.Version() != before);
    CHECK(leaves.FindAction("walk") == nullptr && leaves.FindCondition("walk") == nullptr);
    CHECK(leaves.RegisterAction("walk", answerSuccess));
    const uint64_t cleared = leaves.Version();
    leaves.Clear();
    CHECK(leaves.Version() != cleared && leaves.FindAction("walk") == nullptr);
}

} // namespace

static void runTests() {
    testTheFixtureBrainLoads();
    testAStateBrainReads();
    testWhatIsRefused();
    testTheLineFollowsTheFault();
    testTheFingerprintIsWhatARunDependsOn();
    testTheLeafRegistry();
}

TEST_MAIN("test_ai", 340)
