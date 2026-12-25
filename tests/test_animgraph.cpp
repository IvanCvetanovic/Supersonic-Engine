// Animation graphs (HP13): the asset and its errors, the blend weights, the pose (blends, masks and additive layers), the state machine, the
// component on the frame and on the tick, the hash, a checkpoint, a replay, the script block and the inspector.

#include "TestHarness.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/AnimationGraph.hpp"

using namespace Supersonic;
namespace fs = std::filesystem;

namespace {

fs::path scratch(const std::string& name) {
    const fs::path folder = fs::temp_directory_path() / "supersonic_animgraph" / name;
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    return folder;
}

void writeText(const fs::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary);
    out << text;
}

// A graph that uses everything the format has.
const char* const kFullGraph = R"({
  "Version": 1,
  "Parameters": [
    { "Name": "speed", "Type": "Float", "Default": 0.5 },
    { "Name": "turn", "Type": "Float" },
    { "Name": "gait", "Type": "Int", "Default": 2 },
    { "Name": "grounded", "Type": "Bool", "Default": true },
    { "Name": "jump", "Type": "Trigger" },
    { "Name": "aim", "Type": "Float", "Default": 1 }
  ],
  "Layers": [
    {
      "Name": "Base",
      "Entry": "Move",
      "States": [
        { "Name": "Move", "Blend1D": { "Parameter": "speed", "Points": [
            { "Clip": "Idle", "At": 0 },
            { "Clip": "Walk", "At": 1.5 },
            { "Clip": "Run", "At": 4 } ] } },
        { "Name": "Jump", "Clip": "Jump", "Loop": false, "Speed": 2 },
        { "Name": "Strafe", "Blend2D": { "X": "turn", "Y": "speed", "Points": [
            { "Clip": "Walk", "At": [0, 1] },
            { "Clip": "Left", "At": [-1, 0] },
            { "Clip": "Right", "At": [1, 0] } ] } }
      ],
      "Transitions": [
        { "From": "*", "To": "Jump", "When": [ { "Param": "jump" } ], "Duration": 0.1 },
        { "From": "Jump", "To": "Move", "ExitTime": 0.9, "Duration": 0.2, "StartPhase": 0.25 },
        { "From": "Move", "To": "Strafe", "When": [ { "Param": "speed", "Op": ">", "Value": 2 }, { "Param": "grounded" },
            { "Param": "gait", "Op": "!=", "Value": 1 } ] }
      ]
    },
    {
      "Name": "Upper",
      "Mode": "Additive",
      "Weight": 0.5,
      "WeightParameter": "aim",
      "Mask": [ { "Joint": "spine" }, { "Joint": "neck", "Weight": 0.25 } ],
      "States": [ { "Name": "Aim", "Clip": "Aim", "SpeedParameter": "turn" }, { "Name": "Off" } ]
    }
  ]
})";

// The line (from 1) on which `marker` first stands in `text`.
int lineOf(const std::string& text, const std::string& marker) {
    const size_t at = text.find(marker);
    if (at == std::string::npos) return -1;
    int line = 1;
    for (size_t i = 0; i < at; ++i) {
        if (text[i] == '\n') ++line;
    }
    return line;
}

std::string replaced(std::string text, const std::string& from, const std::string& to) {
    const size_t at = text.find(from);
    if (at != std::string::npos) text.replace(at, from.size(), to);
    return text;
}

void testAFullGraphReads() {
    const AnimationGraphParse parsed = ParseAnimationGraph(kFullGraph);
    CHECK_MSG(parsed.ok, "line " + std::to_string(parsed.line) + ": " + parsed.error);
    if (!parsed.ok) return;
    const AnimationGraph& graph = parsed.graph;
    CHECK_EQ(graph.parameters.size(), size_t{6});
    CHECK(graph.findParameter("gait") == 2 && graph.findParameter("nothing") == -1);
    if (graph.parameters.size() != 6 || graph.layers.size() != 2) {
        CHECK_MSG(false, "the graph has the wrong shape");
        return;
    }
    CHECK(graph.parameters[0].type == AnimGraphParamType::Float && graph.parameters[0].defaultValue == 0.5);
    CHECK(graph.parameters[1].defaultValue == 0.0);
    CHECK(graph.parameters[2].type == AnimGraphParamType::Int && graph.parameters[2].defaultValue == 2.0);
    CHECK(graph.parameters[3].type == AnimGraphParamType::Bool && graph.parameters[3].defaultValue == 1.0);
    CHECK(graph.parameters[4].type == AnimGraphParamType::Trigger && graph.parameters[4].defaultValue == 0.0);

    const AnimGraphLayer& base = graph.layers[0];
    CHECK(base.name == "Base" && base.entry == 0 && base.mode == AnimGraphLayerMode::Override && base.mask.empty() && base.weight == 1.0f);
    CHECK(base.states.size() == 3 && base.findState("Jump") == 1 && base.findState("Nope") == -1);
    if (base.states.size() != 3 || base.transitions.size() != 3) {
        CHECK_MSG(false, "the base layer has the wrong shape");
        return;
    }
    CHECK(base.states[0].motion == AnimGraphMotion::Blend1D && base.states[0].parameterX == 0 && base.states[0].samples.size() == 3);
    CHECK(base.states[0].samples.size() == 3 && base.states[0].samples[1].clip == "Walk" && base.states[0].samples[1].at.x == 1.5);
    CHECK(base.states[0].loop && base.states[0].speed == 1.0 && base.states[0].speedParameter == -1);
    CHECK(base.states[1].motion == AnimGraphMotion::Clip && !base.states[1].loop && base.states[1].speed == 2.0);
    CHECK(base.states[2].motion == AnimGraphMotion::Blend2D && base.states[2].parameterX == 1 && base.states[2].parameterY == 0);
    CHECK(base.states[2].samples.size() == 3 && base.states[2].samples[1].at.x == -1.0 && base.states[2].samples[1].at.y == 0.0);

    CHECK(base.transitions[0].from == -1 && base.transitions[0].to == 1 && base.transitions[0].duration == 0.1 && base.transitions[0].exitTime < 0.0);
    CHECK(base.transitions[0].when.size() == 1 && base.transitions[0].when[0].op == AnimGraphCompare::Set && base.transitions[0].when[0].parameter == 4);
    CHECK(base.transitions[1].from == 1 && base.transitions[1].to == 0 && base.transitions[1].exitTime == 0.9 && base.transitions[1].startPhase == 0.25);
    CHECK(base.transitions[2].when.size() == 3);
    if (base.transitions[2].when.size() == 3) {
        CHECK(base.transitions[2].when[0].op == AnimGraphCompare::Greater && base.transitions[2].when[0].value == 2.0);
        CHECK(base.transitions[2].when[1].op == AnimGraphCompare::Equal && base.transitions[2].when[1].value == 1.0);
        CHECK(base.transitions[2].when[2].op == AnimGraphCompare::NotEqual && base.transitions[2].when[2].value == 1.0);
        CHECK(base.transitions[2].duration == 0.0);
    }

    const AnimGraphLayer& upper = graph.layers[1];
    CHECK(upper.mode == AnimGraphLayerMode::Additive && upper.weight == 0.5f && upper.weightParameter == 5 && upper.entry == 0);
    CHECK(upper.mask.size() == 2 && upper.mask[0].joint == "spine" && upper.mask[0].weight == 1.0f && upper.mask[1].weight == 0.25f);
    CHECK(upper.states.size() == 2 && upper.states[0].speedParameter == 1 && upper.states[1].motion == AnimGraphMotion::None);
}

struct Fault {
    const char* from;
    const char* to;
    const char* marker;   // a text on the faulty line
    const char* says;     // a part of the message
};

void testEveryFaultNamesItsLine() {
    const Fault faults[] = {
        {"\"Version\": 1,", "\"Version\": 2,", "\"Version\": 2", "Version"},
        {"\"Name\": \"turn\", \"Type\": \"Float\" },", "\"Name\": \"turn\" \"Type\": \"Float\" },", "\"turn\" \"Type\"", "expected"},
        {"\"Loop\": false, \"Speed\": 2", "\"Loop\": false, \"Sped\": 2", "\"Sped\"", "Sped"},
        {"\"Loop\": false, \"Speed\": 2", "\"Loop\": false, \"Loop\": true", "\"Loop\": true", "twice"},
        {"\"Type\": \"Bool\"", "\"Type\": \"Str\"", "\"Str\"", "Str"},
        {"\"Name\": \"turn\"", "\"Name\": \"speed\"", "\"Name\": \"speed\", \"Type\": \"Float\" }", "speed"},
        {"\"Name\": \"gait\", \"Type\": \"Int\", \"Default\": 2", "\"Name\": \"gait\", \"Type\": \"Int\", \"Default\": 2.5", "2.5", "whole"},
        {"\"Parameter\": \"speed\"", "\"Parameter\": \"spead\"", "\"spead\"", "spead"},
        {"\"Parameter\": \"speed\"", "\"Parameter\": \"grounded\"", "\"Parameter\": \"grounded\"", "Float or Int"},
        {"{ \"Param\": \"jump\" }", "{ \"Param\": \"jump\", \"Op\": \">\" }", "\"Op\": \">\" }", "Trigger"},
        {"{ \"Param\": \"gait\", \"Op\": \"!=\", \"Value\": 1 }", "{ \"Param\": \"gait\", \"Value\": 1 }", "\"gait\", \"Value\"", "Op"},
        {"\"Op\": \">\", \"Value\": 2", "\"Op\": \"=>\", \"Value\": 2", "\"=>\"", "=>"},
        {"{ \"Clip\": \"Run\", \"At\": 4 }", "{ \"Clip\": \"Run\", \"At\": 1.5 }", "\"Run\", \"At\": 1.5", "increas"},
        {"{ \"Clip\": \"Left\", \"At\": [-1, 0] }", "{ \"Clip\": \"Left\", \"At\": [0, 1] }", "\"Left\", \"At\": [0, 1]", "same"},
        {"{ \"Clip\": \"Left\", \"At\": [-1, 0] }", "{ \"Clip\": \"Left\", \"At\": -1 }", "\"Left\", \"At\": -1", "two numbers"},
        {"\"To\": \"Strafe\"", "\"To\": \"Strafee\"", "Strafee", "Strafee"},
        {"\"From\": \"Jump\"", "\"From\": \"Jumpp\"", "Jumpp", "Jumpp"},
        {"\"ExitTime\": 0.9, \"Duration\": 0.2, \"StartPhase\": 0.25", "\"Duration\": 0.2", "\"Jump\", \"To\": \"Move\"", "ExitTime"},
        {"\"ExitTime\": 0.9", "\"ExitTime\": 1.5", "1.5,", "ExitTime"},
        {"\"Duration\": 0.1", "\"Duration\": -0.1", "-0.1", "Duration"},
        {"\"Duration\": 0.1", "\"Duration\": 1e999", "1e999", "Duration"},
        {"{ \"Name\": \"Jump\", \"Clip\": \"Jump\"", "{ \"Name\": \"Move\", \"Clip\": \"Jump\"", "\"Move\", \"Clip\"", "Move"},
        {"\"Name\": \"Base\",", "\"Name\": \"Base\", \"Mask\": [ { \"Joint\": \"spine\" } ],", "\"Base\", \"Mask\"", "base"},
        {"\"Name\": \"Base\",", "\"Name\": \"Base\", \"Weight\": 0.5,", "\"Base\", \"Weight\"", "base"},
        {"\"Mode\": \"Additive\"", "\"Mode\": \"Replace\"", "Replace", "Replace"},
        {"\"Weight\": 0.25 }", "\"Weight\": 2 }", "\"Weight\": 2 }", "Weight"},
        {"\"Entry\": \"Move\"", "\"Entry\": \"Mvoe\"", "Mvoe", "Mvoe"},
        {"{ \"Name\": \"Off\" }", "{ \"Name\": \"Off\", \"Clip\": \"A\", \"Blend1D\": { \"Parameter\": \"aim\", \"Points\": [ { \"Clip\": \"A\", \"At\": 0 } ] } }",
         "\"Off\", \"Clip\"", "one"},
    };
    CHECK_MSG(ParseAnimationGraph(kFullGraph).ok, "the text every fault is made from loads (the control)");
    for (const Fault& fault : faults) {
        const std::string text = replaced(kFullGraph, fault.from, fault.to);
        CHECK_MSG(text != kFullGraph, std::string("the fault was applied: ") + fault.from);
        const AnimationGraphParse parsed = ParseAnimationGraph(text);
        const int expected = lineOf(text, fault.marker);
        CHECK_MSG(!parsed.ok && parsed.line == expected && parsed.error.find(fault.says) != std::string::npos,
                  std::string(fault.to) + " gave line " + std::to_string(parsed.line) + " (want " + std::to_string(expected) + "): " + parsed.error);
    }
}

void testTheShapeFaultsAreRefused() {
    const auto refused = [](const std::string& text, const std::string& says) {
        const AnimationGraphParse parsed = ParseAnimationGraph(text);
        CHECK_MSG(!parsed.ok && parsed.line >= 1 && parsed.error.find(says) != std::string::npos, text + " gave: " + parsed.error);
    };
    refused("[]", "object");
    refused("{ \"Version\": 1 }", "Layers");
    refused("{ \"Version\": 1, \"Layers\": [] }", "Layers");
    refused("{ \"Version\": 1, \"Layers\": [ { \"Name\": \"B\", \"States\": [] } ] }", "States");
    refused("{ \"Layers\": [ { \"Name\": \"B\", \"States\": [ { \"Name\": \"A\" } ] } ] }", "Version");
    std::string many = "{ \"Version\": 1, \"Layers\": [ { \"Name\": \"B\", \"States\": [ ";
    for (size_t i = 0; i <= kMaxGraphStates; ++i) many += (i == 0 ? "" : ",") + std::string("{\"Name\":\"s") + std::to_string(i) + "\"}";
    many += " ] } ] }";
    refused(many, "64");
    CHECK_MSG(ParseAnimationGraph("{ \"Version\": 1, \"Layers\": [ { \"Name\": \"B\", \"States\": [ { \"Name\": \"A\" } ] } ] }").ok,
              "the smallest graph loads");
}

void testTheDigestIsOfWhatTheGraphSays() {
    const std::uint64_t one = ParseAnimationGraph(kFullGraph).graph.digest();
    CHECK(one != 0);
    CHECK(ParseAnimationGraph(kFullGraph).graph.digest() == one);
    CHECK_MSG(ParseAnimationGraph(replaced(kFullGraph, "\"Version\": 1,", "\"Version\": 1,\n\n\n")).graph.digest() == one,
              "spaces are not what a graph says");
    CHECK(ParseAnimationGraph(replaced(kFullGraph, "\"At\": 1.5", "\"At\": 1.6")).graph.digest() != one);
    CHECK(ParseAnimationGraph(replaced(kFullGraph, "\"Clip\": \"Aim\"", "\"Clip\": \"Aim2\"")).graph.digest() != one);
    CHECK(ParseAnimationGraph(replaced(kFullGraph, "\"Duration\": 0.1", "\"Duration\": 0.3")).graph.digest() != one);
}

void testTheLibraryKeepsTheLastGraphThatLoaded() {
    const fs::path folder = scratch("library");
    const fs::path file = folder / "walker.animgraph";
    writeText(file, kFullGraph);
    entt::registry registry;
    AnimationGraphLibrary& library = AnimationGraphLibrary::For(registry);
    CHECK(&AnimationGraphLibrary::For(registry) == &library);
    CHECK(AnimationGraphLibrary::Find(registry) == &library);

    const std::string path = file.string();
    const AnimationGraph* graph = library.Acquire(path);
    CHECK_MSG(graph != nullptr, library.ErrorOf(path));
    CHECK(library.ErrorOf(path).empty());
    const std::uint64_t first = library.DigestOf(path);
    CHECK(first != 0);
    CHECK(library.Acquire(path) == graph);

    const std::string broken = replaced(kFullGraph, "\"To\": \"Strafe\"", "\"To\": \"Nowhere\"");
    writeText(file, broken);
    CHECK(!library.Reload(path));
    CHECK_MSG(library.Acquire(path) != nullptr && library.DigestOf(path) == first, "a file that no longer loads keeps the graph that did");
    const std::string where = path + ":" + std::to_string(lineOf(broken, "Nowhere")) + ": ";
    CHECK_MSG(library.ErrorOf(path).rfind(where, 0) == 0, library.ErrorOf(path));

    writeText(file, replaced(kFullGraph, "\"At\": 1.5", "\"At\": 2"));
    CHECK(library.Reload(path));
    CHECK(library.ErrorOf(path).empty() && library.DigestOf(path) != first);

    const std::string missing = (folder / "none.animgraph").string();
    CHECK(library.Acquire(missing) == nullptr && library.DigestOf(missing) == 0);
    CHECK_MSG(library.ErrorOf(missing).rfind(missing + ": ", 0) == 0, library.ErrorOf(missing));
    writeText(missing, kFullGraph);
    CHECK_MSG(library.Acquire(missing) == nullptr, "a failed load is remembered until a reload");
    CHECK(library.Reload(missing));
    CHECK(library.Acquire(missing) != nullptr);

    CHECK(library.Insert("built in code", kFullGraph));
    CHECK(library.Acquire("built in code") != nullptr);
    CHECK(!library.Insert("broken in code", "{"));
    CHECK(library.Acquire("broken in code") == nullptr && !library.ErrorOf("broken in code").empty());
}

void runTests() {
    testAFullGraphReads();
    testEveryFaultNamesItsLine();
    testTheShapeFaultsAreRefused();
    testTheDigestIsOfWhatTheGraphSays();
    testTheLibraryKeepsTheLastGraphThatLoaded();
}

} // namespace

TEST_MAIN("animgraph", 40)
