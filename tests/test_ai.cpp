// Unit AI (card HS8, core/AiBrain.hpp): the brain files and their errors, and the leaf registry. CPU only, no device.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/AiBrain.hpp"
#include "core/AiWorld.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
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


// ---- the world: agents, blackboards and the think schedule ---------------------------------------------------------------------------------------

// Every think, in order, as (tick, agent), and what the leaf was handed.
struct Think {
    uint64_t tick;
    uint64_t self;
};
std::vector<Think> g_thinks;

AiStatus recordThink(AiContext& context) {
    g_thinks.push_back({context.Tick(), context.Self()});
    return AiStatus::Running;
}

entt::entity makeUnit(entt::registry& registry, float x = 0.0f, float z = 0.0f) {
    EntityIds::Attach(registry);
    const entt::entity e = registry.create();
    registry.emplace<TransformComponent>(e).position = glm::vec3(x, 0.0f, z);
    return e;
}

uint64_t idOf(const entt::registry& registry, entt::entity e) { return EntityIds::Of(registry, e); }

std::string actionBrain(const std::string& leaf, uint32_t period = 1, const std::string& extra = "") {
    return "{\"Version\": 1, \"Period\": " + std::to_string(period) + ", " + extra + "\"Tree\": {\"Type\": \"Action\", \"Leaf\": \"" + leaf + "\"}}";
}

bool loads(AiWorld& world, const std::string& name, const std::string& text) {
    std::string error;
    const bool ok = world.LoadBrain(name, text, error);
    CHECK_MSG(ok, error);
    return ok;
}

// The ids that thought on `tick`, in the order they did.
std::vector<uint64_t> thinkersAt(uint64_t tick) {
    std::vector<uint64_t> out;
    for (const Think& t : g_thinks) {
        if (t.tick == tick) out.push_back(t.self);
    }
    return out;
}

void testAgentsAreNamedByStableId() {
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("record", recordThink));
    AiWorld world(leaves);
    CHECK(loads(world, "a", actionBrain("record")));
    CHECK(world.HasBrain("a") && !world.HasBrain("b"));

    entt::registry registry;
    std::vector<entt::entity> units;
    for (int i = 0; i < 4; ++i) units.push_back(makeUnit(registry));
    CHECK(idOf(registry, units[0]) == EntityIds::kNone);
    // Added out of order: the world holds them by id, whatever the order.
    for (const int i : {2, 0, 3, 1}) CHECK(world.Add(registry, units[i], "a"));
    for (const entt::entity e : units) CHECK(idOf(registry, e) != EntityIds::kNone);
    std::vector<uint64_t> agents = world.Agents();
    CHECK(agents.size() == 4 && std::is_sorted(agents.begin(), agents.end()));
    CHECK(world.Size() == 4 && world.Has(idOf(registry, units[2])) && !world.Has(999));

    CHECK(!world.Add(registry, units[0], "b"));                        // no such brain
    CHECK(!world.Add(registry, entt::null, "a"));
    CHECK(!world.Add(registry, units[0], "a", kMaxBrainPeriod + 1));
    const entt::entity gone = registry.create();
    registry.destroy(gone);
    CHECK(!world.Add(registry, gone, "a"));
    CHECK(world.Size() == 4);
    CHECK(world.Add(registry, units[0], "a"));                          // again: it starts over, and is not listed twice
    CHECK(world.Size() == 4);
    CHECK(world.Remove(idOf(registry, units[1])) && !world.Remove(idOf(registry, units[1])));
    CHECK(world.Size() == 3 && !world.Has(idOf(registry, units[1])));
}

void testEveryAgentThinksOnItsPhase() {
    g_thinks.clear();
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("record", recordThink));
    AiWorld world(leaves);
    CHECK(loads(world, "a", actionBrain("record", 4)));
    CHECK(loads(world, "b", actionBrain("record", 1)));
    entt::registry registry;
    std::vector<entt::entity> units;
    for (int i = 0; i < 10; ++i) {
        units.push_back(makeUnit(registry));
        CHECK(world.Add(registry, units.back(), i == 9 ? "b" : "a", i == 8 ? 3u : 0u));
    }
    for (uint64_t tick = 0; tick < 24; ++tick) {
        CHECK(world.Tick() == tick);
        const AiReport report = world.Update(registry);
        CHECK(report.thought == thinkersAt(tick).size() && report.waiting == 0 && report.removed == 0 && report.unresolved == 0);
        std::vector<uint64_t> expected;
        for (int i = 0; i < 10; ++i) {
            const uint64_t id = idOf(registry, units[static_cast<size_t>(i)]);
            const uint64_t period = i == 9 ? 1 : (i == 8 ? 3 : 4);
            if (tick % period == id % period) expected.push_back(id);
        }
        CHECK_MSG(thinkersAt(tick) == expected, "tick " + std::to_string(tick));
    }
    CHECK(!g_thinks.empty());
    CHECK(world.Status(idOf(registry, units[0])) == AiStatus::Running);
}

// The most `maxGap` any agent waited between two thinks, over `ticks` ticks, counting the wait before the first think and after the last.
uint64_t longestWait(const std::vector<Think>& log, const std::vector<uint64_t>& agents, uint64_t ticks) {
    std::map<uint64_t, uint64_t> last;
    uint64_t longest = 0;
    for (const Think& t : log) {
        const uint64_t since = last.count(t.self) != 0 ? t.tick - last[t.self] : t.tick + 1;
        longest = std::max(longest, since);
        last[t.self] = t.tick;
    }
    for (const uint64_t id : agents) longest = std::max(longest, last.count(id) != 0 ? ticks - last[id] : ticks + 1);
    return longest;
}

void testTheCapTakesTheLongestWaitingFirst() {
    g_thinks.clear();
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("record", recordThink));
    AiWorld world(leaves, AiSettings{3});
    CHECK(loads(world, "a", actionBrain("record", 1)));
    entt::registry registry;
    for (int i = 0; i < 8; ++i) CHECK(world.Add(registry, makeUnit(registry), "a"));
    const std::vector<uint64_t> ids = world.Agents();
    CHECK(ids.size() == 8);
    if (ids.size() != 8) return;
    // Everyone is due on every tick, three at a time: by the tick they came due, then by id, run in ascending id order. Worked out by hand: at tick 4
    // the queue is 4 5 (waiting since tick 2), then 0 6 7 (since tick 3), then 1 2 3.
    const std::vector<std::vector<size_t>> expected = {{0, 1, 2}, {3, 4, 5}, {6, 7, 0}, {1, 2, 3}, {0, 4, 5}, {1, 6, 7}};
    for (uint64_t tick = 0; tick < expected.size(); ++tick) {
        const AiReport report = world.Update(registry);
        std::vector<uint64_t> want;
        for (const size_t i : expected[tick]) want.push_back(ids[i]);
        std::sort(want.begin(), want.end());
        CHECK_MSG(thinkersAt(tick) == want, "tick " + std::to_string(tick));
        CHECK(report.thought == 3 && report.waiting == 5);
    }
}

void testNobodyIsStarved() {
    g_thinks.clear();
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("record", recordThink));
    constexpr uint32_t kAgents = 5000, kCap = 64, kPeriod = 8;
    AiWorld world(leaves, AiSettings{kCap});
    CHECK(loads(world, "a", actionBrain("record", kPeriod)));
    entt::registry registry;
    for (uint32_t i = 0; i < kAgents; ++i) CHECK(world.Add(registry, makeUnit(registry), "a"));
    const std::vector<uint64_t> agents = world.Agents();
    constexpr uint64_t kTicks = 1000;
    for (uint64_t tick = 0; tick < kTicks; ++tick) world.Update(registry);
    // Every agent thinks again within one turn of the whole queue (5000 / 64 ticks) plus its period.
    const uint64_t bound = (kAgents + kCap - 1) / kCap + kPeriod;
    CHECK_MSG(longestWait(g_thinks, agents, kTicks) <= bound, std::to_string(longestWait(g_thinks, agents, kTicks)) + " > " + std::to_string(bound));
    CHECK(g_thinks.size() > static_cast<size_t>(kCap) * (kTicks - 10));

    // The control: a schedule that serves by id alone starves the high ids, and the same oracle says so.
    std::vector<Think> byId;
    for (uint64_t tick = 0; tick < kTicks; ++tick) {
        uint32_t served = 0;
        for (const uint64_t id : agents) {
            if (served == kCap) break;
            byId.push_back({tick, id});
            ++served;
        }
    }
    CHECK(longestWait(byId, agents, kTicks) > bound);
}

void testAQueuedAgentKeepsItsPlace() {
    // Period 4 and a cap of 1: two agents of the same phase are due together; the second waits and is taken before the next one comes due.
    g_thinks.clear();
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("record", recordThink));
    AiWorld world(leaves, AiSettings{1});
    CHECK(loads(world, "a", actionBrain("record", 4)));
    entt::registry registry;
    std::vector<entt::entity> units;
    for (int i = 0; i < 5; ++i) {
        units.push_back(makeUnit(registry));
        CHECK(world.Add(registry, units.back(), "a"));
    }
    // ids 1..5, phases 1 2 3 0 1: ids 1 and 5 share a phase.
    for (int tick = 0; tick < 6; ++tick) world.Update(registry);
    std::vector<uint64_t> got;
    for (const Think& t : g_thinks) got.push_back(t.self);
    // tick 0: 4. tick 1: 1 (5 waits). tick 2: 5 came due at 1, 2 at 2: 5. tick 3: 2. tick 4: 3 (due 3) before 4 (due 4). tick 5: 4.
    CHECK_MSG(got == (std::vector<uint64_t>{4, 1, 5, 2, 3, 4}), [&] {
        std::string out;
        for (const uint64_t id : got) out += std::to_string(id) + " ";
        return out;
    }());
}

void testTheSwitchedOffAndTheGone() {
    g_thinks.clear();
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("record", recordThink));
    AiWorld world(leaves, AiSettings{1});
    CHECK(loads(world, "a", actionBrain("record", 1)));
    entt::registry registry;
    std::vector<entt::entity> units;
    for (int i = 0; i < 3; ++i) {
        units.push_back(makeUnit(registry));
        CHECK(world.Add(registry, units.back(), "a"));
    }
    world.Update(registry);                                    // 1; 2 and 3 wait
    Activation::SetActive(registry, units[1], false);
    registry.destroy(units[2]);
    const AiReport report = world.Update(registry);            // 2 is switched off and owed nothing, 3 is gone
    CHECK(report.removed == 1 && report.thought == 1 && world.Size() == 2);
    CHECK(thinkersAt(1) == std::vector<uint64_t>{1});
    Activation::SetActive(registry, units[1], true);
    world.Update(registry);                                    // 1 and 2 both come due now, and go by id: what 2 waited for before is forgotten
    CHECK(thinkersAt(2) == std::vector<uint64_t>{1});
    world.Update(registry);
    CHECK(thinkersAt(3) == std::vector<uint64_t>{2});
}

std::string g_note;

// Reads the blackboard through every accessor, writes it back changed, and records its args.
AiStatus useBlackboard(AiContext& c) {
    const AiKey count = c.Key("count"), speed = c.Key("speed"), target = c.Key("target"), place = c.Key("place");
    std::ostringstream note;
    note << c.Int(count, -1) << ' ' << c.Float(speed, -1.0f) << ' ' << c.Id(target, 99) << ' ' << c.Vec3(place).x << ',' << c.Vec3(place).z;
    note << " args " << c.ArgCount() << ' ' << c.Arg(0, -1.0) << ' ' << c.Arg(5, -7.0) << " keys " << c.KeyCount() << ' ' << (c.KeyArg(0) == count) << ' ' << (c.KeyArg(9) == kAiNoKey);
    // Wrong types and unknown keys read the fallback and write nothing.
    note << " wrong " << c.Int(speed, -2) << ' ' << c.Float(count, -3.0f) << ' ' << c.SetInt(speed, 4) << c.SetFloat(count, 1.0f) << c.SetInt(kAiNoKey, 1);
    note << " bad " << c.SetFloat(speed, std::nanf("")) << c.SetVec3(place, glm::vec3(std::numeric_limits<float>::infinity(), 0, 0)) << c.SetId(target, EntityIds::kMax + 1);
    CHECK(c.SetInt(count, c.Int(count) + 1));
    CHECK(c.SetFloat(speed, c.Float(speed) * 2.0f));
    CHECK(c.SetId(target, c.Self()));
    CHECK(c.SetVec3(place, c.Vec3(place) + glm::vec3(1.0f, 0.0f, -1.0f)));
    g_note = note.str();
    return AiStatus::Success;
}

void testTheBlackboardIsTypedAndPerAgent() {
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("use", useBlackboard));
    CHECK(leaves.RegisterAction("record", recordThink));
    AiWorld world(leaves);
    const std::string keys =
        "\"Blackboard\": [{\"Key\": \"count\", \"Type\": \"Int\", \"Default\": 5}, {\"Key\": \"speed\", \"Type\": \"Float\", \"Default\": 1.5},"
        "{\"Key\": \"target\", \"Type\": \"Id\"}, {\"Key\": \"place\", \"Type\": \"Vec3\", \"Default\": [3, 0, 4]}], ";
    CHECK(loads(world, "a", "{\"Version\": 1, " + keys + "\"Tree\": {\"Type\": \"Action\", \"Leaf\": \"use\", \"Args\": [2.5], \"Keys\": [\"count\"]}}"));
    // A second brain with the same names in another order: one interned key a name, the values apart.
    CHECK(loads(world, "b", "{\"Version\": 1, \"Blackboard\": [{\"Key\": \"speed\", \"Type\": \"Float\"}, {\"Key\": \"count\", \"Type\": \"Int\"}], \"Tree\": {\"Type\": \"Action\", \"Leaf\": \"record\"}}"));
    entt::registry registry;
    const entt::entity one = makeUnit(registry), two = makeUnit(registry), other = makeUnit(registry);
    CHECK(world.Add(registry, one, "a") && world.Add(registry, two, "a") && world.Add(registry, other, "b"));
    const uint64_t a = idOf(registry, one), b = idOf(registry, two), o = idOf(registry, other);
    const AiKey count = world.Key("count"), speed = world.Key("speed"), target = world.Key("target"), place = world.Key("place");
    CHECK(count != kAiNoKey && speed != kAiNoKey && count != speed && world.Key("nothing") == kAiNoKey);
    CHECK(world.GetInt(a, count) == 5 && world.GetFloat(a, speed) == 1.5f && world.GetId(a, target, 7) == 0 && world.GetVec3(a, place) == glm::vec3(3, 0, 4));
    CHECK(world.GetInt(o, count, -1) == 0 && world.GetFloat(o, speed, -1.0f) == 0.0f && world.GetVec3(o, place, glm::vec3(9)) == glm::vec3(9));
    CHECK(!world.SetId(o, target, 1) && !world.SetInt(o, place, 1) && !world.SetInt(12345, count, 1));
    CHECK(world.SetInt(b, count, -8) && world.GetInt(b, count) == -8 && world.GetInt(a, count) == 5);

    g_thinks.clear();
    world.Update(registry);
    CHECK_MSG(g_note == "-8 1.5 0 3,4 args 1 2.5 -7 keys 1 1 1 wrong -2 -3 000 bad 000", g_note);
    CHECK(world.GetInt(a, count) == 6 && world.GetFloat(a, speed) == 3.0f && world.GetId(a, target) == a && world.GetVec3(a, place) == glm::vec3(4, 0, 3));
    CHECK(world.GetInt(b, count) == -7 && world.GetId(b, target) == b);

    // An agent added again starts from the defaults, and a slot another agent left is clean.
    CHECK(world.Add(registry, one, "a") && world.GetInt(a, count) == 5 && world.GetId(a, target, 3) == 0);
    CHECK(world.Remove(b));
    const entt::entity three = makeUnit(registry);
    CHECK(world.Add(registry, three, "a") && world.GetInt(idOf(registry, three), count) == 5);
    world.Clear();
    CHECK(world.Size() == 0 && world.Tick() == 0 && world.HasBrain("a"));
    CHECK(world.GetInt(a, count, -4) == -4);
}

void testALeafTheRegistryDoesNotHaveRefusesTheBrain() {
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("record", recordThink));
    AiWorld world(leaves);
    std::string error;
    CHECK(!world.LoadBrain("a", "{\"Version\": 1,\n\"Tree\": {\"Type\": \"Sequence\", \"Children\": [\n{\"Type\": \"Condition\", \"Leaf\": \"record\"}]}}", error));
    CHECK_MSG(error.rfind("a:3: ", 0) == 0 && error.find("condition \"record\"") != std::string::npos, error);
    CHECK(!world.HasBrain("a"));
    CHECK(!world.LoadBrain("a", "{\"Version\": 1, \"Tree\": {\"Type\": \"Action\", \"Leaf\": \"rec\"}}", error));
    CHECK_MSG(error.rfind("a:1: ", 0) == 0 && error.find("action \"rec\"") != std::string::npos, error);
}

} // namespace

static void runTests() {
    testTheFixtureBrainLoads();
    testAStateBrainReads();
    testWhatIsRefused();
    testTheLineFollowsTheFault();
    testTheFingerprintIsWhatARunDependsOn();
    testTheLeafRegistry();
    testAgentsAreNamedByStableId();
    testEveryAgentThinksOnItsPhase();
    testTheCapTakesTheLongestWaitingFirst();
    testNobodyIsStarved();
    testAQueuedAgentKeepsItsPlace();
    testTheSwitchedOffAndTheGone();
    testTheBlackboardIsTypedAndPerAgent();
    testALeafTheRegistryDoesNotHaveRefusesTheBrain();
}

TEST_MAIN("test_ai", 5500)
