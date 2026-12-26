// Unit AI (card HS8, core/AiBrain.hpp): the brain files and their errors, and the leaf registry. CPU only, no device.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/AiBrain.hpp"
#include "core/AiWorld.hpp"
#include "core/Application.hpp"
#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/HeadlessRun.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/OrderSystem.hpp"
#include "core/RandomService.hpp"
#include "core/RuntimeState.hpp"
#include "core/SaveGame.hpp"
#include "core/SceneMembership.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/SpatialIndex.hpp"
#include "core/StateHash.hpp"
#include "core/TransformSystem.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;
namespace sg = Supersonic::SaveGame;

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
        CHECK(brain.nodes[1].type == AiNodeType::Sequence && brain.nodes[1].reactive && brain.nodes[1].count == 2);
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

// An additive scene unloaded and another loaded between two ticks places the file's own numbers: the entity that has one is not the agent that had it.
void testAnIdHandedToAnotherEntityIsNotTheAgent() {
    g_thinks.clear();
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("record", recordThink));
    AiWorld world(leaves);
    CHECK(loads(world, "a", actionBrain("record", 1)));
    const std::string room = R"({"Version":1,"NextEntityId":3,"Entities":[{"Id":1,"Transform":{}},{"Id":2,"Transform":{}}]})";
    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, room, 1, "room.scene").ok);
    for (const entt::entity e : registry.view<TransformComponent>()) CHECK(world.Add(registry, e, "a"));
    world.Update(registry);
    CHECK(world.Size() == 2);

    SceneMembership::Unload(registry, 1);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, room, 2, "room.scene").ok);
    CHECK_MSG(EntityIds::Find(registry, 1) != entt::null && EntityIds::Find(registry, 2) != entt::null, "CONTROL: the numbers are handed out again");
    g_thinks.clear();
    const AiReport report = world.Update(registry);
    CHECK_MSG(report.removed == 2 && world.Size() == 0, std::to_string(world.Size()) + " agents are left");
    CHECK_MSG(report.thought == 0, "nothing thinks for the new room");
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


// ---- the behaviour tree and the state machine, as traces -------------------------------------------------------------------------------------
//
// Two leaves named by a letter in their args: `act` (the letter's scripted answer) and `cond`. A think's line is what ran, in order, as letter, "*" when the
// leaf is entering, and its answer (S, F, R; T or F for a condition), then "=" and the root's status.

std::map<char, char> g_answers;
std::string g_trace;

char letterOf(const AiContext& c) { return static_cast<char>(static_cast<int>(c.Arg(0))); }

AiStatus act(AiContext& c) {
    const char letter = letterOf(c);
    const char answer = g_answers.count(letter) != 0 ? g_answers[letter] : 'S';
    g_trace += std::string(1, letter) + (c.Entering() ? "*" : "") + answer + " ";
    return answer == 'R' ? AiStatus::Running : answer == 'S' ? AiStatus::Success : answer == 'F' ? AiStatus::Failure : AiStatus::Idle;
}

bool cond(AiContext& c) {
    const char letter = letterOf(c);
    const bool answer = g_answers.count(letter) != 0 && g_answers[letter] == 'T';
    g_trace += std::string(1, letter) + (answer ? "T" : "F") + " ";
    return answer;
}

char statusLetter(AiStatus status) {
    return status == AiStatus::Running ? 'R' : status == AiStatus::Success ? 'S' : status == AiStatus::Failure ? 'F' : '-';
}

std::string leafNode(const char* type, const char* leaf, char letter) {
    return std::string("{\"Type\": \"") + type + "\", \"Leaf\": \"" + leaf + "\", \"Args\": [" + std::to_string(static_cast<int>(letter)) + "]}";
}
std::string A(char letter) { return leafNode("Action", "act", letter); }
std::string C(char letter) { return leafNode("Condition", "cond", letter); }
std::string node(const std::string& type, const std::vector<std::string>& children, const std::string& extra = "") {
    std::string list;
    for (size_t i = 0; i < children.size(); ++i) list += (i == 0 ? "" : ", ") + children[i];
    return "{\"Type\": \"" + type + "\", " + extra + "\"Children\": [" + list + "]}";
}
std::string treeOf(const std::string& root, uint32_t period = 1) { return "{\"Version\": 1, \"Period\": " + std::to_string(period) + ", \"Tree\": " + root + "}"; }

struct Traced {
    AiLeafRegistry leaves;
    entt::registry registry;
    std::unique_ptr<AiWorld> world;
    uint64_t id{0};
    std::string error;

    explicit Traced(const std::string& brain) {
        CHECK(leaves.RegisterAction("act", act));
        CHECK(leaves.RegisterCondition("cond", cond));
        world = std::make_unique<AiWorld>(leaves);
        CHECK_MSG(world->LoadBrain("t", brain, error), error);
        const entt::entity e = makeUnit(registry);
        CHECK(world->Add(registry, e, "t"));
        id = EntityIds::Of(registry, e);
    }
    // One tick with the answers "a=S x=T ..." ; "" is a tick the agent did not think.
    std::string tick(const std::string& answers) {
        g_answers.clear();
        for (size_t i = 0; i + 2 < answers.size(); i += 4) g_answers[answers[i]] = answers[i + 2];
        g_trace.clear();
        const AiReport report = world->Update(registry);
        return report.thought == 0 ? std::string() : g_trace + "= " + statusLetter(world->Status(id));
    }
};

void expectTrace(const std::string& brain, const std::vector<std::pair<std::string, std::string>>& steps) {
    Traced traced(brain);
    for (size_t i = 0; i < steps.size(); ++i) {
        const std::string got = traced.tick(steps[i].first);
        CHECK_MSG(got == steps[i].second, "tick " + std::to_string(i) + ": got \"" + got + "\", expected \"" + steps[i].second + "\"");
    }
}

std::string traceOf(const std::string& brain, const std::vector<std::string>& answers) {
    Traced traced(brain);
    std::string out;
    for (const std::string& a : answers) out += traced.tick(a) + "\n";
    return out;
}

void testSequencesAndSelectors() {
    const std::string sequence = treeOf(node("Sequence", {A('a'), A('b'), A('c')}));
    expectTrace(sequence, {{"a=S b=R", "a*S b*R = R"}, {"b=R", "bR = R"}, {"b=S c=F", "bS c*F = F"}, {"", "a*S b*S c*S = S"}, {"a=F", "a*F = F"}});
    const std::string selector = treeOf(node("Selector", {A('a'), A('b'), A('c')}));
    expectTrace(selector, {{"a=F b=R", "a*F b*R = R"}, {"b=R", "bR = R"}, {"b=F c=S", "bF c*S = S"}, {"a=F b=F c=F", "a*F b*F c*F = F"}, {"a=S", "a*S = S"}});
    // The control of the trace oracle: the other composite over the same script reads differently.
    const std::vector<std::string> script = {"a=S b=R", "b=R", "b=S c=F"};
    CHECK(traceOf(sequence, script) != traceOf(selector, script));
    // A leaf that answers nothing it may answer has failed.
    expectTrace(sequence, {{"a=X", "a*X = F"}});
}

void testReactiveComposites() {
    // A guard is asked again while its action runs only when its sequence is reactive as well.
    const std::string body = node("Sequence", {C('x'), A('a')}, "\"Reactive\": true, ");
    const std::string reactive = treeOf(node("Selector", {body, A('b')}, "\"Reactive\": true, "));
    Traced traced(reactive);
    CHECK(traced.tick("x=F b=R") == "xF b*R = R");
    CHECK(traced.tick("x=F b=R") == "xF bR = R");
    CHECK(traced.tick("x=T a=R") == "xT a*R = R");
    CHECK(traced.world->NodeStatus(traced.id, 2) == AiStatus::Idle);   // b, aborted
    CHECK(traced.tick("x=F b=R") == "xF b*R = R");                      // and it enters again
    CHECK(traced.world->NodeStatus(traced.id, 4) == AiStatus::Idle);    // a, aborted
    // Without "Reactive" the running child keeps the floor and the condition is not asked again.
    const std::string memory = treeOf(node("Selector", {body, A('b')}));
    expectTrace(memory, {{"x=F b=R", "xF b*R = R"}, {"x=F b=R", "bR = R"}, {"x=T b=R", "bR = R"}});

    const std::string guarded = treeOf(node("Sequence", {C('g'), A('a')}, "\"Reactive\": true, "));
    expectTrace(guarded, {{"g=T a=R", "gT a*R = R"}, {"g=T a=R", "gT aR = R"}, {"g=F", "gF = F"}, {"g=T a=R", "gT a*R = R"}, {"g=T a=S", "gT aS = S"}});
}

void testParallel() {
    const std::string two = treeOf(node("Parallel", {A('a'), A('b'), A('c')}, "\"Need\": 2, "));
    expectTrace(two, {{"a=R b=S c=R", "a*R b*S c*R = R"}, {"a=R c=F", "aR cF = R"}, {"a=S", "aS = S"},
                      {"a=F b=F c=R", "a*F b*F c*R = F"}, {"a=S b=S c=R", "a*S b*S c*R = S"}});
    const std::string all = treeOf(node("Parallel", {A('a'), A('b')}));
    expectTrace(all, {{"a=S b=R", "a*S b*R = R"}, {"b=R", "bR = R"}, {"b=F", "bF = F"}, {"a=R b=S", "a*R b*S = R"}, {"a=S", "aS = S"}});
    Traced traced(two);
    traced.tick("a=R b=F c=F");
    CHECK(traced.world->Status(traced.id) == AiStatus::Failure && traced.world->NodeStatus(traced.id, 1) == AiStatus::Idle);
}

void testDecorators() {
    expectTrace(treeOf(node("Inverter", {A('a')})), {{"a=S", "a*S = F"}, {"a=F", "a*F = S"}, {"a=R", "a*R = R"}, {"a=S", "aS = F"}});
    const std::string three = treeOf(node("Repeater", {A('a')}, "\"Times\": 3, "));
    expectTrace(three, {{"a=S", "a*S = R"}, {"a=R", "a*R = R"}, {"a=S", "aS = R"}, {"a=S", "a*S = S"}, {"a=S", "a*S = R"}, {"a=F", "a*F = F"}, {"a=S", "a*S = R"}});
    const std::string forever = treeOf(node("Repeater", {A('a')}));
    expectTrace(forever, {{"a=S", "a*S = R"}, {"a=S", "a*S = R"}, {"a=S", "a*S = R"}, {"a=S", "a*S = R"}, {"a=F", "a*F = F"}});

    // Cooldown: after the child finishes at tick t, it is not run again before t + Ticks.
    const std::string cooled = treeOf(node("Cooldown", {A('a')}, "\"Ticks\": 3, "));
    expectTrace(cooled, {{"a=S", "a*S = S"}, {"a=S", "= F"}, {"a=S", "= F"}, {"a=R", "a*R = R"}, {"a=R", "aR = R"}, {"a=F", "aF = F"},
                         {"a=S", "= F"}, {"a=S", "= F"}, {"a=S", "a*S = S"}});
    // A cooldown outlives the abort of everything around it.
    const std::string shot = treeOf(node("Selector", {node("Sequence", {C('x'), node("Cooldown", {A('a')}, "\"Ticks\": 5, ")}), A('b')}, "\"Reactive\": true, "));
    expectTrace(shot, {{"x=T a=S", "xT a*S = S"}, {"x=F b=R", "xF b*R = R"}, {"x=T b=R", "xT bR = R"}, {"x=T b=R", "xT bR = R"}, {"x=T b=R", "xT bR = R"},
                       {"x=T a=R", "xT a*R = R"}});

    expectTrace(treeOf("{\"Type\": \"Wait\", \"Ticks\": 3}"), {{"", "= R"}, {"", "= R"}, {"", "= R"}, {"", "= S"}, {"", "= R"}});
    expectTrace(treeOf("{\"Type\": \"Wait\", \"Ticks\": 0}"), {{"", "= S"}, {"", "= S"}});
    // Ticks, not thinks: a period of 4 and a wait of 10 is over at the fourth think.
    Traced slow(treeOf("{\"Type\": \"Wait\", \"Ticks\": 10}", 4));
    std::string thinks;
    for (int tick = 0; tick < 24; ++tick) {
        const std::string line = slow.tick("");
        if (!line.empty()) thinks += std::to_string(tick) + line + ";";
    }
    CHECK_MSG(thinks == "1= R;5= R;9= R;13= S;17= R;21= R;", thinks);
}

// Every node that is Running is the child of one that is.
bool runningIsAPath(const AiWorld& world, uint64_t id, const AiBrain& brain) {
    for (size_t n = 0; n < brain.nodes.size(); ++n) {
        if (world.NodeStatus(id, n) == AiStatus::Running) continue;
        for (size_t c = brain.nodes[n].first; c < static_cast<size_t>(brain.nodes[n].first) + brain.nodes[n].count; ++c) {
            if (world.NodeStatus(id, c) == AiStatus::Running) return false;
        }
    }
    return true;
}

void testNothingRunsUnderAParentThatStopped() {
    const std::string root = node("Selector", {
        node("Parallel", {node("Sequence", {C('x'), A('a'), A('b')}, "\"Reactive\": true, "), node("Repeater", {node("Inverter", {A('c')})}, "\"Times\": 2, ")}, "\"Need\": 1, "),
        node("Cooldown", {node("Selector", {A('d'), node("Sequence", {A('e'), A('f')})})}, "\"Ticks\": 2, "),
        "{\"Type\": \"Wait\", \"Ticks\": 2}",
    }, "\"Reactive\": true, ");
    Traced traced(treeOf(root));
    AiBrain brain;
    std::string error;
    CHECK_MSG(ParseAiBrain("t", treeOf(root), brain, error), error);
    // A script from a small fixed generator, so that every kind of answer meets every state of the tree.
    uint32_t state = 12345;
    const auto next = [&state] { return state = state * 1103515245u + 12345u; };
    int running = 0;
    for (int tick = 0; tick < 2000; ++tick) {
        std::string answers = std::string("x=") + ((next() >> 16) % 3 != 0 ? "T " : "F ");
        for (const char letter : {'a', 'b', 'c', 'd', 'e', 'f'}) answers += std::string(1, letter) + "=" + "SFR"[(next() >> 16) % 3] + " ";
        traced.tick(answers);
        CHECK_MSG(runningIsAPath(*traced.world, traced.id, brain), "tick " + std::to_string(tick));
        for (size_t n = 0; n < brain.nodes.size(); ++n) running += traced.world->NodeStatus(traced.id, n) == AiStatus::Running ? 1 : 0;
    }
    CHECK(running > 500);
}

std::string hook(char letter) { return "{\"Leaf\": \"act\", \"Args\": [" + std::to_string(static_cast<int>(letter)) + "]}"; }
std::string when(char letter, bool negate = false) {
    return "{\"Leaf\": \"cond\", \"Args\": [" + std::to_string(static_cast<int>(letter)) + "]" + (negate ? ", \"Not\": true" : "") + "}";
}
std::string state(const std::string& name, char enter, char update, char exit, const std::string& transitions) {
    return "{\"Name\": \"" + name + "\", \"Enter\": " + hook(enter) + ", \"Update\": " + hook(update) + ", \"Exit\": " + hook(exit) + ", \"Transitions\": [" + transitions + "]}";
}

void testTheStateMachine() {
    // i e/u/x: Idle's hooks; c e/u/x (C U X): Chase's. s: sees an enemy. d: is dead.
    const std::string brain = "{\"Version\": 1, \"States\": [" +
        state("Idle", 'i', 'j', 'k', "{\"To\": \"Chase\", \"When\": [" + when('s') + "]}, {\"To\": \"Dead\", \"When\": [" + when('d') + "]}") + ", " +
        state("Chase", 'c', 'e', 'f', "{\"To\": \"Idle\", \"When\": [" + when('s', true) + "], \"AfterTicks\": 2}, {\"To\": \"Chase\", \"When\": [" + when('q') + ", " + when('r') + "]}") + ", " +
        "{\"Name\": \"Dead\"}]}";
    Traced traced(brain);
    CHECK(traced.world->StateName(traced.id).empty());
    const auto step = [&traced](const std::string& answers, const std::string& expected, const std::string& stateName) {
        const std::string got = traced.tick(answers);
        CHECK_MSG(got == expected, "got \"" + got + "\", expected \"" + expected + "\"");
        CHECK_MSG(traced.world->StateName(traced.id) == stateName, std::string(traced.world->StateName(traced.id)) + " is not " + stateName);
    };
    step("s=T d=T j=R", "i*S j*R = R", "Idle");                       // the first think enters, and takes no transition
    step("j=R", "sF dF jR = R", "Idle");
    step("s=T d=T e=R", "sT kS c*S e*R = R", "Chase");                // the first that holds wins, one a think
    step("s=F e=R", "qF eR = R", "Chase");                            // not before AfterTicks: the first transition is not asked
    step("s=F j=R", "sF fS i*S j*R = R", "Idle");                     // two ticks in the state, and Not
    step("s=T e=R", "sT kS c*S e*R = R", "Chase");
    step("s=T q=T r=F e=R", "qT rF eR = R", "Chase");                  // every condition must hold
    step("s=T q=T r=T e=R", "sT qT rT fS c*S e*R = R", "Chase");       // and a state may go to itself
    step("s=F e=R", "qF eR = R", "Chase");                             // which starts its ticks again
    step("s=F j=S", "sF fS i*S j*S = S", "Idle");
    step("s=F d=T", "sF dT kS = R", "Dead");                           // no Update: it runs
    step("s=T", "= R", "Dead");
}

AiStatus stateTicks(AiContext& c) {
    g_trace += std::to_string(c.StateTicks()) + (c.Entering() ? "* " : " ");
    return AiStatus::Running;
}

void testAStateCountsItsTicks() {
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("ticks", stateTicks));
    AiWorld world(leaves);
    std::string error;
    CHECK_MSG(world.LoadBrain("s", "{\"Version\": 1, \"Period\": 3, \"States\": [{\"Name\": \"A\", \"Update\": \"ticks\"}]}", error), error);
    entt::registry registry;
    const entt::entity e = makeUnit(registry);
    CHECK(world.Add(registry, e, "s"));
    g_trace.clear();
    for (int tick = 0; tick < 12; ++tick) world.Update(registry);
    CHECK_MSG(g_trace == "0* 3 6 9 ", g_trace);
}


// ---- what a leaf may touch: the spatial index, random numbers and commands -------------------------------------------------------------------

std::ostringstream g_sense;
uint64_t g_ask = 0;

std::string ids(const std::vector<uint64_t>& list) {
    std::string out = "[";
    for (const uint64_t id : list) out += std::to_string(id) + " ";
    return out + "]";
}

AiStatus sense(AiContext& c) {
    std::vector<uint64_t> near, masked;
    const size_t count = c.Nearby(5.0f, near);
    c.Nearby(5.0f, masked, 2u);
    const glm::vec3 at = c.Position();
    glm::vec3 other(-1.0f);
    const bool found = c.PositionOf(g_ask, other);
    g_sense.str("");
    g_sense << c.Self() << " at " << at.x << ',' << at.z << " near " << count << ' ' << ids(near) << " masked " << ids(masked) << " nearest " << c.Nearest(5.0f) << ' '
            << c.Nearest(5.0f, 4u) << " other " << found << ' ' << other.x << ',' << other.z << " grid " << (c.Grid() != nullptr);
    return AiStatus::Success;
}

void testTheContextAnswersFromTheIndex() {
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("sense", sense));
    CHECK(leaves.RegisterAction("record", recordThink));
    AiWorld world(leaves);
    CHECK(loads(world, "a", actionBrain("sense")));
    entt::registry registry;
    // A child of a parent ten metres along x, so its own position is not its world position.
    const entt::entity parent = makeUnit(registry, 10.0f, 0.0f);
    const entt::entity self = makeUnit(registry, 1.0f, 0.0f);
    CHECK(TransformSystem::SetParent(registry, self, parent));
    registry.get<TransformComponent>(self).position = glm::vec3(1.0f, 0.0f, 0.0f);
    const entt::entity friendly = makeUnit(registry, 13.0f, 0.0f);   // 2 away
    const entt::entity masked = makeUnit(registry, 11.0f, 1.0f);     // 1 away, on another layer
    const entt::entity bare = makeUnit(registry, 11.5f, 0.0f);       // half a metre away, with no stable id
    const entt::entity far = makeUnit(registry, 30.0f, 0.0f);
    const entt::entity off = makeUnit(registry, 11.0f, 0.5f);
    for (const entt::entity e : {friendly, masked, far, off}) EntityIds::Assign(registry, e);
    CHECK(world.Add(registry, self, "a"));
    Activation::SetActive(registry, off, false);
    const uint64_t me = idOf(registry, self), pal = idOf(registry, friendly), layered = idOf(registry, masked);
    CHECK(idOf(registry, bare) == EntityIds::kNone);

    SpatialIndex index;
    SpatialGrid::Config config;
    config.bounds.origin = glm::vec3(-50.0f, 0.0f, -50.0f);
    config.bounds.cellSize = 4.0f;
    config.width = config.height = 32;
    CHECK(index.Configure(config));
    std::vector<entt::entity> all = {parent, self, friendly, masked, bare, far, off};
    index.Rebuild(registry, all, [&](entt::entity e) {
        return std::optional<SpatialShape>{{0.0f, e == masked ? 2u : 1u}};
    });

    AiInputs inputs;
    inputs.spatial = &index;
    g_ask = pal;
    world.Update(registry, inputs);
    // The bare one and the parent (no ids) are no answer; the switched-off one is not in the index.
    const std::string want = std::to_string(me) + " at 11,0 near 2 [" + std::to_string(pal) + " " + std::to_string(layered) + " ] masked [" + std::to_string(layered) +
                             " ] nearest " + std::to_string(layered) + " 0 other 1 13,0 grid 1";
    CHECK_MSG(g_sense.str() == want, g_sense.str() + " is not " + want);
    // Without an index and for an id nobody holds.
    g_ask = 12345;
    world.Update(registry);
    CHECK_MSG(g_sense.str() == std::to_string(me) + " at 11,0 near 0 [] masked [] nearest 0 0 other 0 -1,-1 grid 0", g_sense.str());
}

std::string g_drawn;

AiStatus draw(AiContext& c) {
    if (c.Self() % 2 == 1) g_drawn += std::to_string(c.Self()) + ":" + std::to_string(c.Random().IntRange(0, 1000000)) + " ";
    return AiStatus::Success;
}

void testEveryAgentDrawsFromItsOwnStream() {
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("draw", draw));
    const auto run = [&leaves](bool aloneLast) {
        AiWorld world(leaves);
        CHECK(loads(world, "a", actionBrain("draw")));
        entt::registry registry;
        std::vector<entt::entity> units;
        for (int i = 0; i < 5; ++i) {
            units.push_back(makeUnit(registry));
            CHECK(world.Add(registry, units.back(), "a"));
        }
        if (aloneLast) {
            for (const int i : {0, 1, 3}) CHECK(world.Remove(idOf(registry, units[static_cast<size_t>(i)])));
        }
        g_drawn.clear();
        world.Update(registry);
        world.Update(registry);
        const RandomService* random = RandomService::Find(registry);
        return std::make_pair(g_drawn, random != nullptr ? random->StreamCount() : size_t{0});
    };
    const auto all = run(false), alone = run(true);
    CHECK(all.second == 3);        // ids 1, 3 and 5 drew; 2 and 4 have no stream
    CHECK(alone.second == 2);
    // Each agent's numbers are its own: agents 3 and 5 draw the same with or without the others.
    const auto of = [](const std::string& drawn, const std::string& id) {
        std::string out;
        std::istringstream in(drawn);
        for (std::string word; in >> word;) {
            if (word.rfind(id + ":", 0) == 0) out += word + " ";
        }
        return out;
    };
    CHECK(!of(all.first, "3").empty() && of(all.first, "3") == of(alone.first, "3") && of(all.first, "5") == of(alone.first, "5"));
    CHECK(of(all.first, "3").substr(2) != of(all.first, "5").substr(2));
}

AiStatus order(AiContext& c) {
    CHECK(c.Issue(CommandType::Move, glm::vec3(c.Arg(0), 0.0f, c.Arg(1) + static_cast<double>(c.Self()))));
    CHECK(!c.Issue(CommandType::Move, glm::vec3(std::nanf(""), 0.0f, 0.0f)));
    CHECK(!c.Issue(uint8_t{0}, glm::vec3(0.0f)));
    CHECK(!c.Issue(CommandType::Move, glm::vec3(0.0f), EntityIds::kMax + 1));
    return AiStatus::Success;
}

AiStatus noSink(AiContext& c) {
    CHECK(!c.Issue(CommandType::Stop, glm::vec3(0.0f)));
    return AiStatus::Success;
}

void testALeafIssuesCommandsForItsOwnUnit() {
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("order", order));
    CHECK(leaves.RegisterAction("noSink", noSink));
    AiWorld world(leaves);
    CHECK(loads(world, "a", "{\"Version\": 1, \"Tree\": {\"Type\": \"Action\", \"Leaf\": \"order\", \"Args\": [8, 1]}}"));
    CHECK(loads(world, "n", actionBrain("noSink")));
    entt::registry registry;
    const entt::entity red = makeUnit(registry), blue = makeUnit(registry);
    registry.emplace<NavAgentComponent>(red);
    registry.emplace<NavAgentComponent>(blue);
    registry.emplace<OwnerComponent>(blue, OwnerComponent{2, 1});
    CHECK(world.Add(registry, red, "a") && world.Add(registry, blue, "a"));
    std::vector<Command> commands;
    AiInputs inputs;
    inputs.commands = &commands;
    world.Update(registry, inputs);
    world.Update(registry, inputs);
    CHECK(commands.size() == 4);
    if (commands.size() == 4) {
        const uint64_t a = idOf(registry, red), b = idOf(registry, blue);
        CHECK(commands[0].player == 0 && commands[0].units == std::vector<EntityIds::Id>{a} && commands[0].type == static_cast<uint8_t>(CommandType::Move));
        CHECK(commands[1].player == 2 && commands[1].units == std::vector<EntityIds::Id>{b});
        CHECK(commands[0].point == glm::ivec3(8 * 64, 0, (1 + static_cast<int>(a)) * 64));
        for (size_t i = 0; i < 4; ++i) CHECK(commands[i].sequence == i);
        OrderWorld orders;
        const OrderReport report = OrderSystem::Update(registry, commands, orders);
        CHECK_MSG(report.applied == 4 && report.unownedUnits == 0 && report.illegal == 0, std::to_string(report.applied));
        CHECK(registry.all_of<OrderQueueComponent>(red) && registry.all_of<OrderQueueComponent>(blue));
    }
    world.Clear();
    commands.clear();
    CHECK(world.Add(registry, red, "a"));
    world.Update(registry, inputs);
    CHECK(commands.size() == 1 && commands[0].sequence == 0);   // Clear starts the count again
    world.Clear();
    CHECK(world.Add(registry, red, "n"));
    world.Update(registry);
}

// ---- the registry and the brains changing under the agents ----------------------------------------------------------------------------------

AiStatus countUp(AiContext& c) {
    const AiKey count = c.Key("count");
    c.SetInt(count, c.Int(count) + 1);
    return AiStatus::Running;
}

AiStatus countTens(AiContext& c) {
    const AiKey count = c.Key("count");
    c.SetInt(count, c.Int(count) + 10);
    return AiStatus::Running;
}

void testALeafThatLeavesStopsItsBrainUntilItIsBack() {
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("up", countUp));
    CHECK(leaves.RegisterAction("record", recordThink));
    AiWorld world(leaves);
    const std::string count = "\"Blackboard\": [{\"Key\": \"count\", \"Type\": \"Int\"}], ";
    CHECK(loads(world, "a", actionBrain("up", 1, count)));
    CHECK(loads(world, "b", actionBrain("record", 1, count)));
    entt::registry registry;
    const entt::entity one = makeUnit(registry), two = makeUnit(registry);
    CHECK(world.Add(registry, one, "a") && world.Add(registry, two, "b"));
    const AiKey key = world.Key("count");
    world.Update(registry);
    CHECK(world.GetInt(idOf(registry, one), key) == 1);
    CHECK(leaves.Remove("up"));
    AiReport report = world.Update(registry);
    CHECK(report.unresolved == 1 && report.thought == 1 && world.GetInt(idOf(registry, one), key) == 1);
    CHECK(world.Status(idOf(registry, one)) == AiStatus::Running);
    CHECK(leaves.RegisterAction("up", countTens));      // a plugin reload registers it again, perhaps another function
    report = world.Update(registry);
    CHECK(report.unresolved == 0 && report.thought == 2 && world.GetInt(idOf(registry, one), key) == 11);
}

void testABrainLoadedAgainStartsItsAgentsOverAndKeepsWhatItCan() {
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("record", recordThink));
    AiWorld world(leaves);
    CHECK(loads(world, "a", "{\"Version\": 1, \"Blackboard\": [{\"Key\": \"keep\", \"Type\": \"Int\"}, {\"Key\": \"retype\", \"Type\": \"Int\", \"Default\": 4}, {\"Key\": \"drop\", \"Type\": \"Int\"}], "
                             "\"Tree\": {\"Type\": \"Wait\", \"Ticks\": 100}}"));
    entt::registry registry;
    const entt::entity one = makeUnit(registry);
    CHECK(world.Add(registry, one, "a", 1));
    const uint64_t id = idOf(registry, one);
    world.Update(registry);
    CHECK(world.NodeStatus(id, 0) == AiStatus::Running);
    CHECK(world.SetInt(id, world.Key("keep"), 7) && world.SetInt(id, world.Key("retype"), 8) && world.SetInt(id, world.Key("drop"), 9));

    std::string error;
    CHECK(!world.LoadBrain("a", "{\"Version\": 1, \"Tree\": {}}", error));      // refused: the old brain stays, and nothing moved
    CHECK(world.NodeStatus(id, 0) == AiStatus::Running && world.GetInt(id, world.Key("keep")) == 7);

    CHECK(loads(world, "a", "{\"Version\": 1, \"Blackboard\": [{\"Key\": \"retype\", \"Type\": \"Float\", \"Default\": 2.5}, {\"Key\": \"keep\", \"Type\": \"Int\", \"Default\": 1}, {\"Key\": \"fresh\", \"Type\": \"Int\", \"Default\": 3}], "
                             "\"Tree\": {\"Type\": \"Action\", \"Leaf\": \"record\"}}"));
    CHECK(world.NodeStatus(id, 0) == AiStatus::Idle && world.Status(id) == AiStatus::Idle);
    CHECK(world.GetInt(id, world.Key("keep")) == 7 && world.GetFloat(id, world.Key("retype")) == 2.5f && world.GetInt(id, world.Key("fresh")) == 3);
    CHECK(world.GetInt(id, world.Key("drop"), -5) == -5);
    g_thinks.clear();
    world.Update(registry);
    CHECK(g_thinks.size() == 1);
}

// A brain loaded again with another period: the agents that took the brain's take the new one, those given one of their own keep it (even the same number as the
// brain's), and a checkpoint remembers which is which.
void testABrainLoadedAgainTakesItsNewPeriod() {
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("record", recordThink));
    const auto brain = [](int period) {
        return "{\"Version\": 1, \"Period\": " + std::to_string(period) + ", \"Tree\": {\"Type\": \"Action\", \"Leaf\": \"record\"}}";
    };
    AiWorld world(leaves);
    CHECK(loads(world, "a", brain(10)));
    entt::registry registry;
    const entt::entity theirs = makeUnit(registry);
    const entt::entity own = makeUnit(registry);
    const entt::entity same = makeUnit(registry);
    CHECK(world.Add(registry, theirs, "a"));
    CHECK(world.Add(registry, own, "a", 7));
    CHECK(world.Add(registry, same, "a", 10));
    const auto periods = [&](const AiWorld& w) {
        std::vector<uint32_t> out;
        for (const entt::entity e : {theirs, own, same}) {
            AiAgentView view;
            CHECK(w.Inspect(idOf(registry, e), view));
            out.push_back(view.period);
        }
        return out;
    };
    const std::string saved = world.Encode();
    CHECK(periods(world) == (std::vector<uint32_t>{10, 7, 10}));

    CHECK(loads(world, "a", brain(1)));
    CHECK(periods(world) == (std::vector<uint32_t>{1, 7, 10}));
    g_thinks.clear();
    for (int tick = 0; tick < 20; ++tick) world.Update(registry);
    size_t mine = 0;
    for (const Think& t : g_thinks) mine += t.self == idOf(registry, theirs) ? 1u : 0u;
    CHECK_MSG(mine == 20, "the agent of the brain's period thought " + std::to_string(mine) + " times in 20 ticks");

    // Restored from a checkpoint of the old period, then the brain loaded again: the same.
    AiWorld restored(leaves);
    CHECK(loads(restored, "a", brain(10)));
    CHECK(restored.Decode(saved) && restored.Encode() == saved);
    CHECK(loads(restored, "a", brain(1)));
    CHECK(periods(restored) == (std::vector<uint32_t>{1, 7, 10}));

    // Added again without a period it takes the brain's again, and follows it.
    CHECK(world.Add(registry, own, "a"));
    CHECK(loads(world, "a", brain(3)));
    CHECK(periods(world) == (std::vector<uint32_t>{3, 3, 10}));
}

AiWorld* g_meddled = nullptr;
entt::registry* g_meddledRegistry = nullptr;
entt::entity g_bystander = entt::null;

// A leaf that holds the world by a global: every change to it is refused while the agents think.
AiStatus meddle(AiContext& c) {
    std::string error;
    CHECK(!g_meddled->Add(*g_meddledRegistry, g_bystander, "a"));
    CHECK(!g_meddled->Remove(c.Self()));
    CHECK(!g_meddled->LoadBrain("z", actionBrain("meddle"), error) && !error.empty());
    g_meddled->Clear();
    CHECK(g_meddled->Update(*g_meddledRegistry).thought == 0);
    return AiStatus::Success;
}

void testTheWorldCannotBeChangedWhileItThinks() {
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("meddle", meddle));
    AiWorld world(leaves);
    CHECK(loads(world, "a", actionBrain("meddle")));
    entt::registry registry;
    const entt::entity one = makeUnit(registry);
    g_bystander = makeUnit(registry);
    g_meddled = &world;
    g_meddledRegistry = &registry;
    CHECK(world.Add(registry, one, "a"));
    const AiReport report = world.Update(registry);
    CHECK(report.thought == 1 && world.Size() == 1 && world.Tick() == 1 && !world.HasBrain("z"));
}


// ---- the bytes, the hash and the checkpoint ------------------------------------------------------------------------------------------------

AiStatus busy(AiContext& c) {
    const AiKey count = c.Key("count");
    const int32_t n = c.Int(count) + 1;
    c.SetInt(count, n);
    c.SetFloat(c.Key("heat"), c.Float(c.Key("heat")) + 0.5f);
    c.SetVec3(c.Key("mark"), c.Position());
    c.SetId(c.Key("mate"), c.Self());
    return n % 3 == 0 ? AiStatus::Success : AiStatus::Running;
}

bool even(AiContext& c) { return c.Int(c.Key("count")) % 2 == 0; }

const std::string kBoard =
    "\"Blackboard\": [{\"Key\": \"count\", \"Type\": \"Int\"}, {\"Key\": \"heat\", \"Type\": \"Float\"}, {\"Key\": \"mark\", \"Type\": \"Vec3\"}, {\"Key\": \"mate\", \"Type\": \"Id\"}], ";

std::string busyTree() {
    return "{\"Version\": 1, " + kBoard + "\"Tree\": " +
           node("Sequence", {node("Cooldown", {"{\"Type\": \"Action\", \"Leaf\": \"busy\"}"}, "\"Ticks\": 3, "), "{\"Type\": \"Wait\", \"Ticks\": 2}",
                             node("Repeater", {"{\"Type\": \"Action\", \"Leaf\": \"busy\"}"}, "\"Times\": 2, ")}) + "}";
}
std::string busyStates(int afterTicks = 3) {
    return "{\"Version\": 1, \"Period\": 2, " + kBoard + "\"States\": [{\"Name\": \"A\", \"Update\": \"busy\", \"Transitions\": [{\"To\": \"B\", \"When\": [\"even\"]}]},"
           "{\"Name\": \"B\", \"Update\": \"busy\", \"Transitions\": [{\"To\": \"A\", \"AfterTicks\": " + std::to_string(afterTicks) + "}]}]}";
}

struct Busy {
    AiLeafRegistry leaves;
    entt::registry* registry;
    std::unique_ptr<AiWorld> world;

    explicit Busy(entt::registry& shared, bool statesFirst = false, uint32_t cap = 3, int afterTicks = 3) : registry(&shared) {
        CHECK(leaves.RegisterAction("busy", busy));
        CHECK(leaves.RegisterCondition("even", even));
        world = std::make_unique<AiWorld>(leaves, AiSettings{cap});
        // Loaded in either order: what is kept does not depend on it.
        CHECK(loads(*world, statesFirst ? "s" : "t", statesFirst ? busyStates(afterTicks) : busyTree()));
        CHECK(loads(*world, statesFirst ? "t" : "s", statesFirst ? busyTree() : busyStates(afterTicks)));
    }
};

// Eight agents of two brains, a cap that leaves some waiting, and a few ticks of them.
void populate(Busy& busyWorld, entt::registry& registry, int ticks) {
    for (int i = 0; i < 8; ++i) {
        const entt::entity e = makeUnit(registry, static_cast<float>(i), 1.0f);
        CHECK(busyWorld.world->Add(registry, e, i % 3 == 0 ? "s" : "t", i == 4 ? 3u : 0u));
    }
    for (int i = 0; i < ticks; ++i) busyWorld.world->Update(registry);
}

void testTheBytesCarryEveryAgent() {
    entt::registry registry;
    Busy one(registry);
    populate(one, registry, 11);
    const std::string bytes = one.world->Encode();
    Busy two(registry, true);
    CHECK(two.world->Decode(bytes));
    CHECK(two.world->Encode() == bytes);
    CHECK(two.world->Tick() == one.world->Tick() && two.world->Agents() == one.world->Agents());
    for (const uint64_t id : one.world->Agents()) {
        CHECK(two.world->GetInt(id, two.world->Key("count")) == one.world->GetInt(id, one.world->Key("count")));
        CHECK(two.world->StateName(id) == one.world->StateName(id) && two.world->Status(id) == one.world->Status(id));
    }
    // And the two go on the same way.
    for (int tick = 0; tick < 40; ++tick) {
        one.world->Update(registry);
        two.world->Update(registry);
        CHECK_MSG(one.world->Encode() == two.world->Encode(), "tick " + std::to_string(tick));
    }

    // Decoding replaces what was there.
    const std::string later = one.world->Encode();
    CHECK(later != bytes);
    CHECK(one.world->Decode(bytes) && one.world->Encode() == bytes);
    CHECK(one.world->Decode(later) && one.world->Encode() == later);
}

void testBytesThatAreNotOursChangeNothing() {
    entt::registry registry;
    Busy one(registry);
    populate(one, registry, 9);
    const std::string bytes = one.world->Encode();
    Busy two(registry);
    populate(two, registry, 2);   // other agents, another tick
    const std::string own = two.world->Encode();
    for (size_t length = 0; length < bytes.size(); ++length) {
        CHECK_MSG(!two.world->Decode(bytes.substr(0, length)) && two.world->Encode() == own, "truncated to " + std::to_string(length));
    }
    CHECK(!two.world->Decode(bytes + '\0') && two.world->Encode() == own);
    // What an agent that has not entered a state, or a tree's agent, can never have is refused.
    {
        entt::registry other;
        Busy lone(other);
        const entt::entity tree = makeUnit(other, 0.0f, 0.0f);
        CHECK(lone.world->Add(other, tree, "t"));
        lone.world->Update(other);
        lone.world->Update(other);
        std::string odd = lone.world->Encode();
        // (version, tick, sequence, the one brain's name and print, the agent count, then id, brain, period, due, status, entered, state, enteredAt)
        constexpr size_t kEntered = 34 + 25, kState = kEntered + 1, kEnteredAt = kState + 4;
        const auto refusedWith = [&](size_t at, char value) {
            std::string changed = odd;
            CHECK(at < changed.size());
            changed[at] = value;
            CHECK_MSG(!lone.world->Decode(changed) && lone.world->Encode() == odd, "byte " + std::to_string(at) + " was accepted");
        };
        CHECK(odd.size() > kEnteredAt + 8 && odd[kEntered] == 0 && odd[kEnteredAt] == 0);
        refusedWith(kEntered, 1);    // a tree enters no state
        refusedWith(kEnteredAt, 1);
        CHECK(lone.world->Add(other, tree, "s"));
        odd = lone.world->Encode();
        CHECK(odd[kEntered] == 0 && odd[kState] == 0);
        refusedWith(kState, 1);      // nor does a machine before its first think
        refusedWith(kEnteredAt, 1);
    }
    // A byte changed is refused, or read and carried exactly.
    size_t refused = 0;
    for (size_t at = 0; at < bytes.size(); ++at) {
        std::string changed = bytes;
        changed[at] = static_cast<char>(changed[at] ^ 0x5A);
        if (two.world->Decode(changed)) {
            CHECK_MSG(two.world->Encode() == changed, "byte " + std::to_string(at) + " was read and written otherwise");
            CHECK(two.world->Decode(own) && two.world->Encode() == own);
        } else {
            ++refused;
            CHECK_MSG(two.world->Encode() == own, "byte " + std::to_string(at) + " was refused and something changed");
        }
    }
    CHECK(refused > bytes.size() / 8);

    // A brain that changed, or that is not there, refuses the whole checkpoint.
    Busy changed(registry, false, 3, 4);
    CHECK(!changed.world->Decode(bytes) && changed.world->Size() == 0);
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("busy", busy));
    AiWorld lonely(leaves);
    CHECK(loads(lonely, "t", busyTree()));
    CHECK(!lonely.Decode(bytes) && lonely.Size() == 0);
}

void testTheStateHashHoldsTheAgents() {
    StateHash::ClearContributors();
    RuntimeState::ClearContributors();
    CHECK(AiWorld::RegisterContributor("game.ai"));
    CHECK(!AiWorld::RegisterContributor("game.ai"));
    entt::registry registry;
    Busy one(registry);
    populate(one, registry, 0);
    const uint64_t unpublished = StateHash::Compute(registry);
    AiWorld::Publish(registry, "game.ai", one.world.get());
    CHECK(StateHash::Compute(registry) != unpublished);
    CHECK(StateHash::Compute(registry) == StateHash::Compute(registry));
    const std::vector<uint64_t> ids = one.world->Agents();
    const AiKey count = one.world->Key("count"), heat = one.world->Key("heat"), mark = one.world->Key("mark"), mate = one.world->Key("mate");
    uint64_t last = StateHash::Compute(registry);
    const auto moved = [&](const std::string& what) {
        const uint64_t now = StateHash::Compute(registry);
        CHECK_MSG(now != last, what + " did not move the hash");
        last = now;
    };
    CHECK(one.world->SetInt(ids[1], count, 100));
    moved("an Int");
    CHECK(one.world->SetFloat(ids[1], heat, -0.0f));
    moved("the sign of a zero Float");
    CHECK(one.world->SetVec3(ids[1], mark, glm::vec3(0.0f, 0.0f, 1e-30f)));
    moved("a Vec3");
    CHECK(one.world->SetId(ids[1], mate, 3));
    moved("an Id");
    one.world->Update(registry);
    moved("a tick");
    CHECK(one.world->Remove(ids.back()));
    moved("an agent gone");
    // Every byte of the state is in the hash: whatever change the bytes carry, the hash sees it.
    AiWorld& world = *one.world;
    for (int i = 0; i < 5; ++i) world.Update(registry);
    const std::string bytes = world.Encode();
    const uint64_t whole = StateHash::Compute(registry);
    size_t carried = 0;
    for (size_t at = 0; at < bytes.size(); ++at) {
        std::string changed = bytes;
        changed[at] = static_cast<char>(changed[at] ^ 0x01);
        if (!world.Decode(changed)) continue;
        ++carried;
        CHECK_MSG(StateHash::Compute(registry) != whole, "byte " + std::to_string(at) + " is not in the hash");
        CHECK(world.Decode(bytes));
    }
    // (about half of the bytes are the spare words of 3-word cells and fields whose values are checked: 432 of 865 when this was written)
    CHECK_MSG(carried > 400, std::to_string(carried) + " of " + std::to_string(bytes.size()));
    CHECK(StateHash::Compute(registry) == whole);
    AiWorld::Publish(registry, "game.ai", nullptr);
    CHECK(StateHash::Compute(registry) == unpublished);
    StateHash::ClearContributors();
    RuntimeState::ClearContributors();
    StateHash::RegisterExtendedCoverage();
}


// ---- a game with units that think: a runtime checkpoint, a replay and a long run ----------------------------------------------------------------

constexpr float kTick = 1.0f / 60.0f;

bool foeNear(AiContext& c) {
    const AiKey foes = c.Key("foes"), foe = c.Key("foe");
    const uint64_t seen = c.Nearest(static_cast<float>(c.Arg(0)), static_cast<uint32_t>(c.Int(foes)));
    c.SetId(foe, seen);
    return seen != 0;
}

AiStatus charge(AiContext& c) {
    glm::vec3 at;
    if (!c.PositionOf(c.Id(c.Key("foe")), at)) return AiStatus::Failure;
    if (c.Entering() || c.Tick() % 16 == 0) c.Issue(CommandType::AttackMove, at);
    return glm::length(at - c.Position()) > 1.5f ? AiStatus::Running : AiStatus::Success;
}

AiStatus wander(AiContext& c) {
    const float x = c.Random().Range(2.0f, 30.0f);
    const float z = c.Random().Range(2.0f, 30.0f);
    c.Issue(CommandType::Move, glm::vec3(x, 0.0f, z));
    return AiStatus::Success;
}

AiStatus flee(AiContext& c) {
    glm::vec3 at;
    if (!c.PositionOf(c.Id(c.Key("foe")), at)) return AiStatus::Failure;
    const glm::vec3 here = c.Position();
    const glm::vec3 away = here + (here - at) * 2.0f + glm::vec3(1.0f, 0.0f, 1.0f);
    c.Issue(CommandType::Move, glm::vec3(std::clamp(away.x, 2.0f, 30.0f), 0.0f, std::clamp(away.z, 2.0f, 30.0f)));
    return AiStatus::Success;
}

const char* const kFoeKeys = "\"Blackboard\": [{\"Key\": \"foes\", \"Type\": \"Int\"}, {\"Key\": \"foe\", \"Type\": \"Id\"}], ";

std::string soldierBrain(int rest = 40) {
    return std::string("{\"Version\": 1, \"Period\": 4, ") + kFoeKeys + "\"Tree\": {\"Type\": \"Selector\", \"Reactive\": true, \"Children\": ["
           "{\"Type\": \"Sequence\", \"Reactive\": true, \"Children\": [{\"Type\": \"Condition\", \"Leaf\": \"foe_near\", \"Args\": [6]}, {\"Type\": \"Action\", \"Leaf\": \"charge\"}]},"
           "{\"Type\": \"Sequence\", \"Children\": [{\"Type\": \"Action\", \"Leaf\": \"wander\"}, {\"Type\": \"Wait\", \"Ticks\": " + std::to_string(rest) + "}]}]}}";
}

std::string scoutBrain() {
    return std::string("{\"Version\": 1, \"Period\": 3, ") + kFoeKeys + "\"States\": ["
           "{\"Name\": \"Idle\", \"Transitions\": [{\"To\": \"Flee\", \"When\": [{\"Leaf\": \"foe_near\", \"Args\": [5]}]}, {\"To\": \"Roam\", \"AfterTicks\": 30}]},"
           "{\"Name\": \"Roam\", \"Enter\": \"wander\", \"Transitions\": [{\"To\": \"Flee\", \"When\": [{\"Leaf\": \"foe_near\", \"Args\": [5]}]}, {\"To\": \"Idle\", \"AfterTicks\": 90}]},"
           "{\"Name\": \"Flee\", \"Enter\": \"flee\", \"Transitions\": [{\"To\": \"Idle\", \"When\": [{\"Leaf\": \"foe_near\", \"Args\": [7], \"Not\": true}], \"AfterTicks\": 20},"
           " {\"To\": \"Flee\", \"AfterTicks\": 60}]}]}";
}

void registerGameLeaves(AiLeafRegistry& leaves) {
    CHECK(leaves.RegisterCondition("foe_near", foeNear));
    CHECK(leaves.RegisterAction("charge", charge));
    CHECK(leaves.RegisterAction("wander", wander));
    CHECK(leaves.RegisterAction("flee", flee));
}

// Units of two sides in a room, every one an agent; soldiers run a tree and every fourth unit a state machine. `addBackwards` adds them in the other order.
struct AiGame {
    AiLeafRegistry leaves;
    std::unique_ptr<AiWorld> world;
    SpatialIndex index;
    OrderWorld orders;
    std::vector<Command> commands;
    uint64_t thoughts{0};
    uint64_t issued{0};
    bool addBackwards{false};
    bool keepsOnSceneChange{false};   // a layer that does not Clear when the scene is replaced

    explicit AiGame(int rest = 40) {
        registerGameLeaves(leaves);
        world = std::make_unique<AiWorld>(leaves, AiSettings{6});
        CHECK(loads(*world, "soldier", soldierBrain(rest)));
        CHECK(loads(*world, "scout", scoutBrain()));
        SpatialGrid::Config config;
        config.bounds.origin = glm::vec3(0.0f);
        config.bounds.cellSize = 4.0f;
        config.width = config.height = 8;
        CHECK(index.Configure(config));
    }

    static uint32_t side(const entt::registry& registry, entt::entity e) {
        const OwnerComponent* owner = registry.try_get<OwnerComponent>(e);
        return owner != nullptr ? owner->team : 0u;
    }

    void add(entt::registry& registry, std::vector<entt::entity> units) {
        std::sort(units.begin(), units.end(), [&registry](entt::entity a, entt::entity b) { return EntityIds::Before(registry, a, b); });
        for (size_t i = 0; i < units.size(); ++i) {
            const size_t at = addBackwards ? units.size() - 1 - i : i;
            CHECK(world->Add(registry, units[at], at % 4 == 3 ? "scout" : "soldier"));
        }
        for (const entt::entity e : units) {
            CHECK(world->SetInt(EntityIds::Of(registry, e), world->Key("foes"), side(registry, e) == 1 ? 2 : 1));
        }
    }

    void step(entt::registry& registry) {
        std::vector<entt::entity> units;
        for (const entt::entity e : registry.view<const NavAgentComponent>()) units.push_back(e);
        index.Rebuild(registry, units, [&](entt::entity e) { return std::optional<SpatialShape>{{0.4f, 1u << (side(registry, e) == 2 ? 1u : 0u)}}; });
        commands.clear();
        AiInputs inputs;
        inputs.spatial = &index;
        inputs.commands = &commands;
        thoughts += world->Update(registry, inputs).thought;
        issued += commands.size();
        OrderSystem::Update(registry, commands, orders);
        NavAgentSystem::Update(registry, orders.nav, kTick);
    }
};

entt::entity makeSoldier(entt::registry& registry, int i, bool assign) {
    const entt::entity e = makeUnit(registry, 3.0f + static_cast<float>(2 * (i % 8)), i % 2 == 0 ? 4.0f + static_cast<float>(i / 8) : 26.0f - static_cast<float>(i / 8));
    registry.emplace<NavAgentComponent>(e).maxSpeed = 2.0f + 0.5f * static_cast<float>(i % 3);
    registry.emplace<OwnerComponent>(e, OwnerComponent{static_cast<PlayerId>(1 + i % 2), static_cast<TeamId>(1 + i % 2)});
    if (assign) EntityIds::Assign(registry, e);
    return e;
}

struct AiLayer final : EngineLayer {
    AiGame* game;
    explicit AiLayer(AiGame& g) : game(&g) {}
    const char* Name() const override { return "Ai"; }
    void OnAttach(entt::registry& registry) override { AiWorld::Publish(registry, "game.ai", game->world.get()); }
    void OnDetach(entt::registry& registry) override { AiWorld::Publish(registry, "game.ai", nullptr); }
    void OnSceneChanged(entt::registry&) override {
        if (!game->keepsOnSceneChange) game->world->Clear();
    }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const auto* clock = registry.ctx().find<const SimulationClock>();
        if (clock != nullptr && clock->tick == 1) {
            std::vector<entt::entity> units;
            for (const entt::entity e : registry.view<const NavAgentComponent>()) units.push_back(e);
            game->add(registry, units);
        }
        game->step(registry);
    }
};

void restProcess() {
    Input::IgnoreLiveDevices(false);
    Input::ClearBindings();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
    Input::BeginTickInput();
    Input::DiscardPendingTickInput();
    Application::ClearQuitRequest();
}

LaunchOptions headlessOptions(const std::filesystem::path& scene) {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = scene.string();
    options.maxFrames = 100000;
    options.fixedDelta = kTick;
    return options;
}

std::filesystem::path scratch(const std::string& name) {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / ("ss_hs8_ai_" + name);
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    std::filesystem::create_directories(folder, ec);
    return folder;
}

// The room of sixteen units, and an empty scene to restore into.
void writeScenes(const std::filesystem::path& world, const std::filesystem::path& start) {
    entt::registry registry;
    EntityIds::Attach(registry);
    for (int i = 0; i < 16; ++i) makeSoldier(registry, i, true);
    CHECK(SceneSerializer::Serialize(registry, world.string()).ok);
    entt::registry empty;
    EntityIds::Attach(empty);
    CHECK(SceneSerializer::Serialize(empty, start.string()).ok);
}

struct Trail {
    std::vector<uint64_t> hashes;   // at the save (or after the restoring frame), then after each frame
    std::string bytes;
};

Trail runGame(const std::filesystem::path& scene, const std::filesystem::path& folder, int saveAt, int frames, sg::SnapshotMode mode, bool restore) {
    restProcess();
    Trail trail;
    {
        AiGame game;
        SimulationHost host(headlessOptions(scene));
        host.PushLayer(std::make_unique<AiLayer>(game));
        if (restore) {
            sg::RestoreOptions options;
            options.mode = mode;
            options.recover = false;
            const sg::RestoreResult restored = sg::Restore(host.Registry(), folder, "checkpoint", options);
            CHECK_MSG(restored.queued, restored.error);
            host.RunFrames(1);
        } else {
            host.RunFrames(saveAt);
            CHECK_MSG(game.world->Size() == 16 && game.issued > 0, "the game did not think");
            sg::WriteOptions options;
            options.mode = mode;
            options.slot.name = "checkpoint";
            options.slot.savedAt = 1798000000.0;
            const sg::WriteResult written = sg::Write(folder, "checkpoint", host.Registry(), options);
            CHECK_MSG(written.ok, written.error);
        }
        trail.hashes.push_back(host.Hash());
        for (int i = 0; i < frames; ++i) {
            host.RunFrames(1);
            trail.hashes.push_back(host.Hash());
        }
        trail.bytes = game.world->Encode();
    }
    restProcess();
    return trail;
}

int differing(const Trail& a, const Trail& b, size_t from) {
    int count = a.hashes.size() == b.hashes.size() ? 0 : 1000000;
    for (size_t i = from; i < std::min(a.hashes.size(), b.hashes.size()); ++i) count += a.hashes[i] != b.hashes[i] ? 1 : 0;
    return count;
}

// A checkpoint taken while units think resumes tick for tick; a gameplay save, which does not carry the agents, does not.
void testACheckpointResumesTheAgents() {
    StateHash::ClearContributors();
    StateHash::RegisterExtendedCoverage();
    RuntimeState::ClearContributors();
    CHECK(AiWorld::RegisterContributor("game.ai"));
    const std::filesystem::path root = scratch("resume");
    const std::filesystem::path world = root / "world.scene";
    const std::filesystem::path start = root / "start.scene";
    writeScenes(world, start);
    for (const int saveAt : {45, 213}) {
        const std::string label = "saved at " + std::to_string(saveAt);
        const Trail original = runGame(world, root / "slot", saveAt, 150, sg::SnapshotMode::Runtime, false);
        const Trail restored = runGame(start, root / "slot", saveAt, 150, sg::SnapshotMode::Runtime, true);
        CHECK_MSG(differing(original, restored, 1) == 0, label + ": " + std::to_string(differing(original, restored, 1)) + " hashes differ");
        CHECK_MSG(original.bytes == restored.bytes && !original.bytes.empty(), label + ": the agents at the end differ");

        const Trail before = runGame(world, root / "gameplay", saveAt, 150, sg::SnapshotMode::Gameplay, false);
        const Trail after = runGame(start, root / "gameplay", saveAt, 150, sg::SnapshotMode::Gameplay, true);
        CHECK_MSG(differing(before, after, 1) > 0, label + ": the Gameplay control brought the agents back");
    }
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    StateHash::ClearContributors();
    RuntimeState::ClearContributors();
    StateHash::RegisterExtendedCoverage();
}

// SaveGame::Restore does not read what a contributor wrote: a checkpoint whose brain has another content now is accepted, and the load, in the first tick after it,
// leaves no agents. None of the run it replaced stays beside the restored world, whatever the layer does on a scene change.
void testACheckpointOfAChangedBrainLeavesNoAgents() {
    StateHash::ClearContributors();
    StateHash::RegisterExtendedCoverage();
    RuntimeState::ClearContributors();
    CHECK(AiWorld::RegisterContributor("game.ai"));
    const std::filesystem::path root = scratch("changedbrain");
    const std::filesystem::path world = root / "world.scene";
    const std::filesystem::path start = root / "start.scene";
    writeScenes(world, start);
    runGame(world, root / "slot", 45, 0, sg::SnapshotMode::Runtime, false);
    restProcess();
    {
        AiGame game(41);   // the soldier brain rests longer: another fingerprint
        game.keepsOnSceneChange = true;
        SimulationHost host(headlessOptions(world));
        host.PushLayer(std::make_unique<AiLayer>(game));
        host.RunFrames(10);
        CHECK(game.world->Size() == 16);
        sg::RestoreOptions options;
        options.mode = sg::SnapshotMode::Runtime;
        options.recover = false;
        const sg::RestoreResult restored = sg::Restore(host.Registry(), root / "slot", "checkpoint", options);
        CHECK_MSG(restored.queued, restored.error);
        host.RunFrames(2);   // the slot's world, then the contributors at the head of the next frame
        CHECK_MSG(game.world->Size() == 0, std::to_string(game.world->Size()) + " agents of the run before the restore are left");
    }
    restProcess();
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    StateHash::ClearContributors();
    RuntimeState::ClearContributors();
    StateHash::RegisterExtendedCoverage();
}

// A run recorded through the driver replays to the same hashes; a game whose brain differs does not.
void testARunReplays() {
    StateHash::ClearContributors();
    StateHash::RegisterExtendedCoverage();
    RuntimeState::ClearContributors();
    CHECK(AiWorld::RegisterContributor("game.ai"));
    const std::filesystem::path root = scratch("replay");
    const std::filesystem::path world = root / "world.scene";
    writeScenes(world, root / "start.scene");
    const auto run = [&](const LaunchOptions& options, int rest, std::string& said) {
        restProcess();
        AiGame game(rest);
        std::ostringstream outText;
        std::ostringstream errText;
        const int code = RunHeadless(options, nullptr, [&](SimulationHost& host) { host.PushLayer(std::make_unique<AiLayer>(game)); }, {&outText, &errText});
        said = outText.str() + errText.str();
        restProcess();
        return code;
    };
    LaunchOptions record = headlessOptions(world);
    record.maxFrames = 300;
    record.recordPath = (root / "run.replay").string();
    std::string said;
    CHECK_MSG(run(record, 40, said) == 0, said);
    LaunchOptions replay = headlessOptions(world);
    replay.maxFrames = 0;
    replay.replayPath = record.recordPath;
    CHECK_MSG(run(replay, 40, said) == 0, said);
    CHECK_MSG(said.find("Replay reproduced 300 of 300") != std::string::npos, said);
    CHECK_MSG(run(replay, 41, said) == 1, said);
    CHECK_MSG(said.find("Replay diverged at tick 60") != std::string::npos, said);
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    StateHash::ClearContributors();
    RuntimeState::ClearContributors();
    StateHash::RegisterExtendedCoverage();
}

struct Soaked {
    std::vector<std::string> states;   // every 500 ticks: the agents' bytes and every unit's place, to the bit
    uint64_t thoughts{0};
    uint64_t issued{0};
    int broken{0};     // an invariant that did not hold
    std::set<std::string> stateNames;
};

// 32 units for 50,000 ticks. `backwards` creates the entities and adds the agents in the other order. `blindAt` takes one scout's foes away at that
// tick: the control of the comparison.
Soaked soak(bool backwards, int blindAt = -1) {
    constexpr int kUnits = 32;
    entt::registry registry;
    EntityIds::Attach(registry);
    std::vector<entt::entity> units(kUnits, entt::entity{entt::null});
    for (int i = 0; i < kUnits; ++i) {
        const int at = backwards ? kUnits - 1 - i : i;
        units[static_cast<size_t>(at)] = makeSoldier(registry, at, false);
    }
    for (const entt::entity unit : units) EntityIds::Assign(registry, unit);
    AiGame game;
    game.addBackwards = backwards;
    game.add(registry, units);
    AiBrain tree;
    std::string error;
    CHECK(ParseAiBrain("soldier", soldierBrain(), tree, error));

    Soaked soaked;
    for (int tick = 0; tick < 50000; ++tick) {
        if (tick == blindAt) CHECK(game.world->SetInt(EntityIds::Of(registry, units[3]), game.world->Key("foes"), 0));
        game.step(registry);
        if (tick % 97 == 0) {
            for (size_t i = 0; i < units.size(); ++i) {
                const uint64_t id = EntityIds::Of(registry, units[i]);
                if (i % 4 == 3) {
                    // (empty until its first think)
                    if (const std::string_view name = game.world->StateName(id); !name.empty()) soaked.stateNames.insert(std::string(name));
                }
                else if (!runningIsAPath(*game.world, id, tree)) ++soaked.broken;
            }
        }
        if (tick % 500 == 499) {
            std::string state = game.world->Encode();
            for (const entt::entity unit : units) {
                const glm::vec3 at = registry.get<TransformComponent>(unit).position;
                if (!std::isfinite(at.x) || !std::isfinite(at.z)) ++soaked.broken;
                state += std::to_string(std::bit_cast<uint32_t>(at.x)) + "," + std::to_string(std::bit_cast<uint32_t>(at.z)) + ";";
            }
            soaked.states.push_back(std::move(state));
        }
    }
    soaked.thoughts = game.thoughts;
    soaked.issued = game.issued;
    return soaked;
}

// The long run's snapshots folded (FNV-1a), read on GCC 13.3, Linux x64: the value the same run must give on another compiler or CPU. It moves only when
// the AI, the orders or the agents' movement move.
constexpr uint64_t kAiPin = 16013081584268420012ull;

uint64_t folded(const std::vector<std::string>& states) {
    uint64_t hash = 14695981039346656037ull;
    for (const std::string& state : states) {
        for (const char c : state) hash = (hash ^ static_cast<uint8_t>(c)) * 1099511628211ull;
    }
    return hash;
}

void testALongRunIsTheSameRun() {
    const Soaked once = soak(false);
    const Soaked again = soak(false);
    const Soaked backwards = soak(true);
    CHECK(once.states.size() == 100);
    CHECK_MSG(once.broken == 0, std::to_string(once.broken) + " invariants broken");
    CHECK_MSG(once.thoughts > 200000 && once.issued > 10000, std::to_string(once.thoughts) + " thoughts, " + std::to_string(once.issued) + " commands");
    CHECK(once.stateNames == (std::set<std::string>{"Flee", "Idle", "Roam"}));
    int moved = 0;
    for (size_t i = 0; i < once.states.size(); ++i) {
        CHECK_MSG(i < again.states.size() && once.states[i] == again.states[i], "the second run differs at tick " + std::to_string(500 * i + 499));
        CHECK_MSG(i < backwards.states.size() && once.states[i] == backwards.states[i], "the run made backwards differs at tick " + std::to_string(500 * i + 499));
        if (i > 0 && once.states[i] != once.states[i - 1]) ++moved;
    }
    CHECK_MSG(moved > 90, std::to_string(moved) + " of 99 snapshots differ from the one before: the run stood still");
    CHECK_MSG(folded(once.states) == kAiPin, "the long run is " + std::to_string(folded(once.states)) + ", not the pinned " + std::to_string(kAiPin));
    const Soaked blind = soak(false, 25000);
    CHECK_MSG(blind.states.size() == 100 && blind.states[49] == once.states[49] && blind.states[50] != once.states[50], "a scout that stops seeing is not seen by the comparison");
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
    testAnIdHandedToAnotherEntityIsNotTheAgent();
    testTheBlackboardIsTypedAndPerAgent();
    testALeafTheRegistryDoesNotHaveRefusesTheBrain();
    testSequencesAndSelectors();
    testReactiveComposites();
    testParallel();
    testDecorators();
    testNothingRunsUnderAParentThatStopped();
    testTheStateMachine();
    testAStateCountsItsTicks();
    testTheContextAnswersFromTheIndex();
    testEveryAgentDrawsFromItsOwnStream();
    testALeafIssuesCommandsForItsOwnUnit();
    testALeafThatLeavesStopsItsBrainUntilItIsBack();
    testABrainLoadedAgainStartsItsAgentsOverAndKeepsWhatItCan();
    testABrainLoadedAgainTakesItsNewPeriod();
    testTheWorldCannotBeChangedWhileItThinks();
    testTheBytesCarryEveryAgent();
    testBytesThatAreNotOursChangeNothing();
    testTheStateHashHoldsTheAgents();
    testACheckpointResumesTheAgents();
    testACheckpointOfAChangedBrainLeavesNoAgents();
    testARunReplays();
    testALongRunIsTheSameRun();
}

TEST_MAIN("test_ai", 12200)
