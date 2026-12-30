// Animation graphs (HP13): the asset and its errors, the blend weights, the pose (blends, masks and additive layers), the state machine, the
// component on the frame and on the tick, the hash, a checkpoint, a replay, the script block and the inspector.

#include "TestHarness.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>

#include <imgui.h>
#include <imgui_internal.h>
#include <string>
#include <vector>

#include "core/AnimationGraph.hpp"
#include "core/Activation.hpp"
#include "core/AnimationEvents.hpp"
#include "core/AnimationGraphSystem.hpp"
#include "core/AssetDatabase.hpp"
#include "core/AssetRepointer.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/Application.hpp"
#include "core/HeadlessRun.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SaveGame.hpp"
#include "core/SimAnimator.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/StateHash.hpp"
#include "editor/AnimationGraphInspector.hpp"
#include "editor/ContentBrowserPanel.hpp"
#include "editor/InspectorPanel.hpp"
#include "core/Components.hpp"
#include "core/EventQueue.hpp"
#include "core/RuntimeState.hpp"
#include "core/SceneSerializer.hpp"

using namespace Supersonic;
namespace fs = std::filesystem;
namespace sg = Supersonic::SaveGame;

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
    CHECK(library.ReloadIfAsked(missing));
    CHECK(library.Acquire(missing) != nullptr);
    CHECK_MSG(!library.ReloadIfAsked((folder / "unasked.animgraph").string()), "a file nobody asked for is not read by a reload");

    CHECK(library.Insert("built in code", kFullGraph));
    CHECK(library.Acquire("built in code") != nullptr);
    CHECK(!library.Insert("broken in code", "{"));
    CHECK(library.Acquire("broken in code") == nullptr && !library.ErrorOf("broken in code").empty());
}


// ---- the weights -------------------------------------------------------------------------------------------------------------------

bool nearly(double a, double b, double tolerance = 1.0e-12) { return std::fabs(a - b) <= tolerance; }

bool weightsAre(const std::vector<double>& got, std::initializer_list<double> want) {
    if (got.size() != want.size()) return false;
    size_t i = 0;
    for (const double w : want) {
        if (!nearly(got[i++], w)) return false;
    }
    return true;
}

std::string shown(const std::vector<double>& weights) {
    std::string out;
    for (const double w : weights) out += std::to_string(w) + " ";
    return out;
}

void testTheOneDimensionalWeightsAreTheTwoNeighbours() {
    const std::vector<double> points{0.0, 1.5, 4.0};
    std::vector<double> w;
    BlendWeights1D(points, 0.0, w);
    CHECK_MSG(weightsAre(w, {1.0, 0.0, 0.0}), shown(w));
    BlendWeights1D(points, 1.5, w);
    CHECK_MSG(weightsAre(w, {0.0, 1.0, 0.0}), shown(w));
    BlendWeights1D(points, 0.75, w);
    CHECK_MSG(weightsAre(w, {0.5, 0.5, 0.0}), shown(w));
    BlendWeights1D(points, 3.375, w);  // 0.75 of the way from 1.5 to 4
    CHECK_MSG(weightsAre(w, {0.0, 0.25, 0.75}), shown(w));
    BlendWeights1D(points, -5.0, w);
    CHECK_MSG(weightsAre(w, {1.0, 0.0, 0.0}), shown(w));
    BlendWeights1D(points, 90.0, w);
    CHECK_MSG(weightsAre(w, {0.0, 0.0, 1.0}), shown(w));
    BlendWeights1D(points, std::nan(""), w);
    CHECK_MSG(weightsAre(w, {1.0, 0.0, 0.0}), shown(w));
    BlendWeights1D({2.0}, 7.0, w);
    CHECK(weightsAre(w, {1.0}));
    BlendWeights1D({}, 0.0, w);
    CHECK(w.empty());
}

void testTheTwoDimensionalWeightsAreGradientBands() {
    const std::vector<glm::dvec2> points{{0.0, 0.0}, {1.0, 0.0}, {0.0, 1.0}};
    std::vector<double> w;
    for (size_t i = 0; i < points.size(); ++i) {
        BlendWeights2D(points, points[i], w);
        std::vector<double> one(points.size(), 0.0);
        one[i] = 1.0;
        CHECK_MSG(w == one, "exactly one-hot on a point: " + shown(w));
    }
    BlendWeights2D(points, {0.5, 0.0}, w);
    CHECK_MSG(weightsAre(w, {0.5, 0.5, 0.0}), shown(w));
    BlendWeights2D(points, {0.25, 0.25}, w);
    CHECK_MSG(weightsAre(w, {0.6, 0.2, 0.2}), shown(w));
    // The control: an inverse-distance mix says another thing there, so the oracle can tell them apart.
    double inverse[3] = {0.0, 0.0, 0.0};
    double sum = 0.0;
    for (int i = 0; i < 3; ++i) {
        inverse[i] = 1.0 / glm::length(glm::dvec2(0.25, 0.25) - points[static_cast<size_t>(i)]);
        sum += inverse[i];
    }
    CHECK_MSG(!nearly(inverse[0] / sum, 0.6, 1.0e-3), std::to_string(inverse[0] / sum));
    for (const glm::dvec2 at : {glm::dvec2(3.0, 3.0), glm::dvec2(-2.0, 0.5), glm::dvec2(0.4, -9.0), glm::dvec2(0.3, 0.3)}) {
        BlendWeights2D(points, at, w);
        double total = 0.0;
        for (const double v : w) {
            CHECK(v >= 0.0 && v <= 1.0);
            total += v;
        }
        CHECK_MSG(nearly(total, 1.0), shown(w));
    }
    BlendWeights2D(points, {std::nan(""), 0.0}, w);
    CHECK_MSG(weightsAre(w, {1.0, 0.0, 0.0}), shown(w));
    BlendWeights2D({{4.0, 4.0}}, {0.0, 0.0}, w);
    CHECK(weightsAre(w, {1.0}));
}

// ---- the pose ----------------------------------------------------------------------------------------------------------------------

glm::quat aboutZ(float degrees) { return glm::angleAxis(glm::radians(degrees), glm::vec3(0.0f, 0.0f, 1.0f)); }
glm::quat aboutX(float degrees) { return glm::angleAxis(glm::radians(degrees), glm::vec3(1.0f, 0.0f, 0.0f)); }
glm::vec4 stored(const glm::quat& q) { return {q.x, q.y, q.z, q.w}; }

// root -> spine -> head, and root -> leg.
Skeleton puppet() {
    Skeleton skeleton;
    const char* names[] = {"root", "spine", "head", "leg"};
    const int parents[] = {-1, 0, 1, 0};
    for (int i = 0; i < 4; ++i) {
        Joint joint;
        joint.name = names[i];
        joint.parent = parents[i];
        joint.restTranslation = {0.0f, static_cast<float>(i), 0.0f};
        skeleton.joints.push_back(joint);
    }
    return skeleton;
}

AnimChannel channel(int joint, AnimPath path, std::vector<std::pair<float, glm::vec4>> keys) {
    AnimChannel out;
    out.joint = joint;
    out.path = path;
    out.interpolation = AnimInterpolation::Linear;
    for (const auto& [time, value] : keys) {
        out.times.push_back(time);
        out.values.push_back(value);
    }
    return out;
}

// A still clip that says every joint's translation and rotation.
AnimationClip still(const std::string& name, glm::vec3 (*translation)(int), glm::quat (*rotation)(int)) {
    AnimationClip clip;
    clip.name = name;
    clip.duration = 1.0f;
    for (int joint = 0; joint < 4; ++joint) {
        clip.channels.push_back(channel(joint, AnimPath::Translation, {{0.0f, glm::vec4(translation(joint), 0.0f)}}));
        clip.channels.push_back(channel(joint, AnimPath::Rotation, {{0.0f, stored(rotation(joint))}}));
    }
    return clip;
}

std::vector<AnimationClip> puppetClips() {
    std::vector<AnimationClip> clips;
    clips.push_back(still("A", [](int j) { return glm::vec3(static_cast<float>(j), 0.0f, 0.0f); },
                          [](int j) { return aboutZ(10.0f * static_cast<float>(j)); }));
    clips.push_back(still("B", [](int j) { return glm::vec3(static_cast<float>(j), 10.0f, 0.0f); },
                          [](int j) { return aboutZ(50.0f + 10.0f * static_cast<float>(j)); }));
    clips.push_back(still("C", [](int j) { return glm::vec3(0.0f, 0.0f, static_cast<float>(j)); }, [](int) { return aboutX(30.0f); }));
    // A head that turns from 20 to 60 degrees over its second, and a leg that rises.
    AnimationClip nod;
    nod.name = "Nod";
    nod.duration = 1.0f;
    nod.channels.push_back(channel(2, AnimPath::Rotation, {{0.0f, stored(aboutZ(20.0f))}, {1.0f, stored(aboutZ(60.0f))}}));
    nod.channels.push_back(channel(3, AnimPath::Translation, {{0.0f, {0.0f, 3.0f, 0.0f, 0.0f}}, {1.0f, {0.0f, 7.0f, 0.0f, 0.0f}}}));
    clips.push_back(nod);
    return clips;
}

bool sameBits(const JointPose& a, const JointPose& b) {
    return std::memcmp(&a.translation, &b.translation, sizeof a.translation) == 0 && std::memcmp(&a.rotation, &b.rotation, sizeof a.rotation) == 0 &&
           std::memcmp(&a.scale, &b.scale, sizeof a.scale) == 0;
}

bool closeTo(const JointPose& a, const glm::vec3& t, const glm::quat& r) {
    return glm::length(a.translation - t) < 1.0e-5f && std::fabs(glm::dot(a.rotation, r)) > 1.0f - 1.0e-6f;
}

std::string shown(const JointPose& p) {
    return "t " + std::to_string(p.translation.x) + " " + std::to_string(p.translation.y) + " " + std::to_string(p.translation.z) + " r " +
           std::to_string(p.rotation.w) + " " + std::to_string(p.rotation.x) + " " + std::to_string(p.rotation.y) + " " +
           std::to_string(p.rotation.z);
}

// The pose of a graph over the puppet at the layer states given.
std::vector<JointPose> posed(const std::string& text, const std::vector<AnimationGraphLayerState>& layers,
                             const std::vector<std::pair<std::string, double>>& parameters = {}) {
    const AnimationGraphParse parsed = ParseAnimationGraph(text);
    CHECK_MSG(parsed.ok, "line " + std::to_string(parsed.line) + ": " + parsed.error);
    AnimationGraphComponent component;
    for (const auto& [name, value] : parameters) AnimationGraphSystem::SetParameter(component, name, value);
    std::vector<JointPose> out;
    if (parsed.ok) AnimationGraphSystem::Pose(parsed.graph, puppet(), puppetClips(), component, layers, out);
    out.resize(4);
    return out;
}

std::vector<JointPose> sampled(const std::string& clip, float time) {
    for (const AnimationClip& c : puppetClips()) {
        if (c.name == clip) {
            std::vector<JointPose> out;
            AnimationSystem::SamplePoseDet(puppet(), c, time, out);
            return out;
        }
    }
    return std::vector<JointPose>(4);
}

AnimationGraphLayerState at(const std::string& state, double phase = 0.0) {
    AnimationGraphLayerState s;
    s.state = state;
    s.phase = phase;
    return s;
}

std::string graphText(const std::string& layers, const std::string& parameters = "") {
    return "{ \"Version\": 1, \"Parameters\": [ " + parameters + " ], \"Layers\": [ " + layers + " ] }";
}

const char* const kSpeed = R"({ "Name": "speed", "Type": "Float" }, { "Name": "upper", "Type": "Float", "Default": 1 })";

std::string baseOf(const std::string& state) { return "{ \"Name\": \"Base\", \"States\": [ " + state + " ] }"; }

void testABlendSpaceMixesItsClips() {
    const std::string text = graphText(baseOf(R"({ "Name": "Move", "Blend1D": { "Parameter": "speed", "Points": [
        { "Clip": "A", "At": 0 }, { "Clip": "B", "At": 1 } ] } })"), kSpeed);
    const auto a = sampled("A", 0.0f);
    const auto b = sampled("B", 0.0f);
    const auto low = posed(text, {at("Move")}, {{"speed", 0.0}});
    const auto high = posed(text, {at("Move")}, {{"speed", 1.0}});
    for (size_t j = 0; j < 4; ++j) {
        CHECK_MSG(sameBits(low[j], a[j]), "on the first point it is that clip: " + shown(low[j]));
        CHECK_MSG(sameBits(high[j], b[j]), "and on the last: " + shown(high[j]));
    }
    const auto quarter = posed(text, {at("Move")}, {{"speed", 0.25}});
    for (size_t j = 0; j < 4; ++j) {
        const glm::vec3 t = a[j].translation * 0.75f + b[j].translation * 0.25f;
        const glm::quat r = glm::normalize(a[j].rotation * 0.75f + b[j].rotation * 0.25f);
        CHECK_MSG(closeTo(quarter[j], t, r), shown(quarter[j]));
    }
    // A clip the rig does not have is left out, and the weights of the rest are made to sum to 1.
    const std::string missing = graphText(baseOf(R"({ "Name": "Move", "Blend1D": { "Parameter": "speed", "Points": [
        { "Clip": "A", "At": 0 }, { "Clip": "Nope", "At": 1 } ] } })"), kSpeed);
    const auto lone = posed(missing, {at("Move")}, {{"speed", 0.5}});
    for (size_t j = 0; j < 4; ++j) CHECK_MSG(sameBits(lone[j], a[j]), shown(lone[j]));
    // A 2D space at the place the weights are 0.6, 0.2, 0.2.
    const std::string plane = graphText(baseOf(R"({ "Name": "S", "Blend2D": { "X": "speed", "Y": "upper", "Points": [
        { "Clip": "A", "At": [0, 0] }, { "Clip": "B", "At": [1, 0] }, { "Clip": "C", "At": [0, 1] } ] } })"), kSpeed);
    const auto c = sampled("C", 0.0f);
    const auto mixed = posed(plane, {at("S")}, {{"speed", 0.25}, {"upper", 0.25}});
    for (size_t j = 0; j < 4; ++j) {
        const glm::vec3 t = a[j].translation * 0.6f + b[j].translation * 0.2f + c[j].translation * 0.2f;
        CHECK_MSG(glm::length(mixed[j].translation - t) < 1.0e-5f, shown(mixed[j]));
        CHECK(std::fabs(glm::length(mixed[j].rotation) - 1.0f) < 1.0e-6f);
    }
}

// Two samples a few degrees apart across the half turn, and a third that is opposite both: a weight too small to matter does not turn
// the mix round. The other samples' hemisphere is the heaviest sample's, so the mix goes to it as the third's weight goes to nothing.
void testABlendNearTheHalfTurnDoesNotSnapWhenASampleFades() {
    std::vector<AnimationClip> clips;
    for (const auto& [name, degrees] : {std::pair<const char*, float>{"Ahead", 0.0f}, {"Left", 170.0f}, {"Right", -170.0f}}) {
        AnimationClip clip;
        clip.name = name;
        clip.duration = 1.0f;
        clip.channels.push_back(channel(0, AnimPath::Rotation, {{0.0f, stored(aboutZ(degrees))}}));
        clips.push_back(clip);
    }
    const AnimationGraphParse parsed = ParseAnimationGraph(graphText(baseOf(R"({ "Name": "S", "Blend2D": { "X": "speed", "Y": "upper", "Points": [
        { "Clip": "Ahead", "At": [0, 0] }, { "Clip": "Left", "At": [1, 0] }, { "Clip": "Right", "At": [0, 1] } ] } })"), kSpeed));
    CHECK_MSG(parsed.ok, parsed.error);
    const AnimationGraph graph = parsed.graph;
    const auto turned = [&](double x, double y) {
        AnimationGraphComponent component;
        AnimationGraphSystem::SetParameter(component, "speed", x);
        AnimationGraphSystem::SetParameter(component, "upper", y);
        std::vector<JointPose> out;
        AnimationGraphSystem::Pose(graph, puppet(), clips, component, {at("S")}, out);
        out.resize(4);
        const glm::vec3 looks = out[0].rotation * glm::vec3(1.0f, 0.0f, 0.0f);
        return std::fabs(std::atan2(looks.y, looks.x)) * 180.0f / glm::pi<float>();
    };
    // Towards the Left-Right edge the first sample's weight goes to nothing: 0.2, 0.09, 0.05, 0.
    for (const double edge : {0.75, 0.9, 0.95, 1.0}) {
        CHECK_MSG(turned(edge, edge) > 150.0f, std::to_string(edge) + ": " + std::to_string(turned(edge, edge)));
    }
    // CONTROL: with the third the heaviest, the mix looks the way it does.
    CHECK_MSG(turned(0.05, 0.05) < 30.0f, std::to_string(turned(0.05, 0.05)));
}

std::string masked(const std::string& joint, const std::string& weight = "1", const std::string& extra = "") {
    return graphText(baseOf(R"({ "Name": "S", "Clip": "A" })") +
                     ", { \"Name\": \"Top\", \"Mask\": [ { \"Joint\": \"" + joint + "\", \"Weight\": " + weight + " } ], " + extra +
                     " \"States\": [ { \"Name\": \"T\", \"Clip\": \"B\" }, { \"Name\": \"Off\" } ] }",
                     kSpeed);
}

void testJointsTheMaskDoesNotReachAreTheBaseBitForBit() {
    const auto a = sampled("A", 0.0f);
    const auto b = sampled("B", 0.0f);
    const auto out = posed(masked("spine"), {at("S"), at("T")});
    CHECK_MSG(sameBits(out[0], a[0]), "the root is outside the mask: " + shown(out[0]));
    CHECK_MSG(sameBits(out[3], a[3]), "so is the leg: " + shown(out[3]));
    CHECK_MSG(sameBits(out[1], b[1]), "the spine is in it: " + shown(out[1]));
    CHECK_MSG(sameBits(out[2], b[2]), "and so is its child: " + shown(out[2]));
    // The control: the same layer with the root in its mask changes it.
    const auto whole = posed(masked("root"), {at("S"), at("T")});
    for (size_t j = 0; j < 4; ++j) CHECK_MSG(sameBits(whole[j], b[j]), shown(whole[j]));

    const auto half = posed(masked("spine", "0.5"), {at("S"), at("T")});
    CHECK(sameBits(half[0], a[0]) && sameBits(half[3], a[3]));
    for (const size_t j : {size_t{1}, size_t{2}}) {
        CHECK_MSG(closeTo(half[j], (a[j].translation + b[j].translation) * 0.5f, glm::normalize(a[j].rotation + b[j].rotation)), shown(half[j]));
    }

    // A mask within a mask: the nearest listed ancestor says the weight.
    const std::string inner = graphText(baseOf(R"({ "Name": "S", "Clip": "A" })") +
                                        R"(, { "Name": "Top", "Mask": [ { "Joint": "spine", "Weight": 1 }, { "Joint": "head", "Weight": 0 } ],
                                              "States": [ { "Name": "T", "Clip": "B" } ] })", kSpeed);
    const auto cut = posed(inner, {at("S"), at("T")});
    CHECK(sameBits(cut[1], b[1]) && sameBits(cut[2], a[2]));

    // A layer at weight 0 (by its parameter) or in an empty state writes nothing.
    for (const auto& off : {posed(masked("root", "1", "\"WeightParameter\": \"speed\", "), {at("S"), at("T")}),
                            posed(masked("root", "1"), {at("S"), at("Off")})}) {
        for (size_t j = 0; j < 4; ++j) CHECK_MSG(sameBits(off[j], a[j]), shown(off[j]));
    }
    const auto on = posed(masked("root", "1", "\"WeightParameter\": \"speed\", "), {at("S"), at("T")}, {{"speed", 2.0}});
    for (size_t j = 0; j < 4; ++j) CHECK_MSG(sameBits(on[j], b[j]), "a weight parameter is held to [0, 1]: " + shown(on[j]));
}

void testAnAdditiveLayerAddsWhatItsClipChangedSinceItsFirstFrame() {
    const std::string additive = graphText(baseOf(R"({ "Name": "S", "Clip": "A" })") +
                                           R"(, { "Name": "Add", "Mode": "Additive", "Mask": [ { "Joint": "spine" } ],
                                                 "States": [ { "Name": "N", "Clip": "Nod", "Loop": false } ] })", kSpeed);
    const auto a = sampled("A", 0.0f);
    const auto first = posed(additive, {at("S"), at("N", 0.0)});
    for (size_t j = 0; j < 4; ++j) CHECK_MSG(sameBits(first[j], a[j]), "the first frame adds nothing: " + shown(first[j]));
    const auto last = posed(additive, {at("S"), at("N", 1.0)});
    CHECK(sameBits(last[0], a[0]));
    CHECK_MSG(sameBits(last[3], a[3]), "the leg moves in the clip and is not in the mask: " + shown(last[3]));
    CHECK_MSG(closeTo(last[2], a[2].translation, glm::normalize(a[2].rotation * aboutZ(40.0f))), "the head turns 40 degrees more: " + shown(last[2]));
    // Half way, half the turn (the tick's nlerp, so not quite 20 degrees).
    const auto middle = posed(additive, {at("S"), at("N", 0.5)});
    CHECK_MSG(closeTo(middle[2], a[2].translation, glm::normalize(a[2].rotation * aboutZ(20.0f))), shown(middle[2]));
    // The leg's rise is added too where the mask reaches it.
    const auto legs = posed(graphText(baseOf(R"({ "Name": "S", "Clip": "A" })") +
                                      R"(, { "Name": "Add", "Mode": "Additive", "Mask": [ { "Joint": "leg" } ],
                                            "States": [ { "Name": "N", "Clip": "Nod", "Loop": false } ] })", kSpeed),
                            {at("S"), at("N", 1.0)});
    CHECK_MSG(glm::length(legs[3].translation - (a[3].translation + glm::vec3(0.0f, 4.0f, 0.0f))) < 1.0e-5f, shown(legs[3]));
    // The control: the same layer overriding says the clip's own pose.
    const auto over = posed(graphText(baseOf(R"({ "Name": "S", "Clip": "A" })") +
                                      R"(, { "Name": "Add", "Mask": [ { "Joint": "spine" } ], "States": [ { "Name": "N", "Clip": "Nod", "Loop": false } ] })", kSpeed),
                            {at("S"), at("N", 1.0)});
    CHECK_MSG(closeTo(over[2], glm::vec3(0.0f, 2.0f, 0.0f), aboutZ(60.0f)), shown(over[2]));
}

void testACrossFadeIsBetweenTheTwoStates() {
    const std::string text = graphText(baseOf(R"({ "Name": "A", "Clip": "A" }, { "Name": "B", "Clip": "B" })"), kSpeed);
    const auto a = sampled("A", 0.0f);
    const auto b = sampled("B", 0.0f);
    AnimationGraphLayerState fading = at("B");
    fading.from = "A";
    fading.duration = 1.0;
    fading.elapsed = 0.25;
    const auto quarter = posed(text, {fading});
    for (size_t j = 0; j < 4; ++j) {
        CHECK_MSG(closeTo(quarter[j], a[j].translation * 0.75f + b[j].translation * 0.25f,
                          glm::normalize(a[j].rotation * 0.75f + b[j].rotation * 0.25f)), shown(quarter[j]));
    }
    fading.elapsed = 0.0;
    const auto start = posed(text, {fading});
    for (size_t j = 0; j < 4; ++j) CHECK_MSG(closeTo(start[j], a[j].translation, a[j].rotation), shown(start[j]));
    // A state the graph no longer has is the layer's entry state.
    const auto lost = posed(text, {at("Gone", 0.5)});
    for (size_t j = 0; j < 4; ++j) CHECK_MSG(sameBits(lost[j], a[j]), shown(lost[j]));
    const auto none = posed(text, {});
    for (size_t j = 0; j < 4; ++j) CHECK_MSG(sameBits(none[j], a[j]), shown(none[j]));
}


// ---- the state machine -------------------------------------------------------------------------------------------------------------

AnimationClip timed(const std::string& name, float duration, std::vector<std::pair<float, std::string>> events = {}) {
    AnimationClip clip;
    clip.name = name;
    clip.duration = duration;
    for (const auto& [time, key] : events) clip.events.push_back({time, key});
    return clip;
}

std::vector<AnimationClip> gaits() {
    return {timed("Idle", 1.0f), timed("Walk", 1.0f, {{0.25f, "left"}, {0.75f, "right"}}), timed("Run", 0.5f, {{0.25f, "run"}}),
            timed("Jump", 1.0f, {{0.5f, "apex"}}), timed("Long", 4.0f)};
}

const char* const kGaitParameters = R"({ "Name": "speed", "Type": "Float" }, { "Name": "go", "Type": "Trigger" },
    { "Name": "flag", "Type": "Bool" }, { "Name": "count", "Type": "Int" }, { "Name": "rate", "Type": "Float", "Default": 1 })";

std::string machine(const std::string& states, const std::string& transitions = "") {
    return graphText("{ \"Name\": \"Base\", \"States\": [ " + states + " ], \"Transitions\": [ " + transitions + " ] }", kGaitParameters);
}

const char* const kStates = R"({ "Name": "Idle", "Clip": "Idle" }, { "Name": "Walk", "Clip": "Walk" },
    { "Name": "Jump", "Clip": "Jump", "Loop": false }, { "Name": "Long", "Clip": "Long" },
    { "Name": "Move", "Blend1D": { "Parameter": "speed", "Points": [ { "Clip": "Walk", "At": 0 }, { "Clip": "Run", "At": 1 } ] } },
    { "Name": "Fast", "Clip": "Idle", "Speed": 2, "SpeedParameter": "rate" })";

AnimationGraph built(const std::string& text) {
    const AnimationGraphParse parsed = ParseAnimationGraph(text);
    CHECK_MSG(parsed.ok, "line " + std::to_string(parsed.line) + ": " + parsed.error);
    return parsed.graph;
}

std::vector<AnimationGraphEvent> stepped(const AnimationGraph& graph, AnimationGraphComponent& component, double dt, double speed = 1.0) {
    std::vector<AnimationGraphEvent> events;
    AnimationGraphSystem::Step(graph, gaits(), component, speed, dt, &events);
    return events;
}

// A layer's state, or an empty one: a check on a layer that is not there fails and does not crash the run.
AnimationGraphLayerState L(const AnimationGraphComponent& c, size_t layer = 0) { return layer < c.layers.size() ? c.layers[layer] : AnimationGraphLayerState{}; }

std::string stateOf(const AnimationGraphComponent& c, size_t layer = 0) { return layer < c.layers.size() ? c.layers[layer].state : "<none>"; }
double phaseOf(const AnimationGraphComponent& c, size_t layer = 0) { return layer < c.layers.size() ? c.layers[layer].phase : -1.0; }

size_t countOf(const std::vector<AnimationGraphEvent>& events, AnimationGraphEvent::Kind kind, const std::string& what) {
    size_t n = 0;
    for (const AnimationGraphEvent& event : events) {
        const std::string& said = kind == AnimationGraphEvent::Entered ? event.state : kind == AnimationGraphEvent::Key ? event.name : event.clipName;
        if (event.kind == kind && said == what) ++n;
    }
    return n;
}

void testTheFirstStepEntersTheEntryStateAndThePhaseAdvances() {
    const AnimationGraph graph = built(machine(kStates));
    AnimationGraphComponent c;
    stepped(graph, c, 0.0);
    CHECK_MSG(c.layers.empty(), "no time, nothing");
    const auto events = stepped(graph, c, 0.25);
    CHECK_MSG(stateOf(c) == "Idle", stateOf(c));
    CHECK(phaseOf(c) == 0.25);
    CHECK(countOf(events, AnimationGraphEvent::Entered, "Idle") == 1);
    stepped(graph, c, 0.5);
    CHECK(phaseOf(c) == 0.75);
    stepped(graph, c, 0.5);
    CHECK_MSG(phaseOf(c) == 1.25, "the phase counts laps");
    CHECK(countOf(stepped(graph, c, 0.25), AnimationGraphEvent::Entered, "Idle") == 0);
}

void testABlendSharesOnePhaseOverTheWeightedLength() {
    const AnimationGraph graph = built(machine(R"({ "Name": "Move", "Blend1D": { "Parameter": "speed", "Points": [
        { "Clip": "Walk", "At": 0 }, { "Clip": "Run", "At": 1 } ] } })"));
    AnimationGraphComponent c;
    AnimationGraphSystem::SetParameter(c, "speed", 0.5);
    stepped(graph, c, 0.075);  // the mixed length is (1 + 0.5) / 2
    CHECK_MSG(std::fabs(phaseOf(c) - 0.1) < 1.0e-12, std::to_string(phaseOf(c)));
    AnimationGraphSystem::SetParameter(c, "speed", 1.0);
    stepped(graph, c, 0.05);
    CHECK_MSG(std::fabs(phaseOf(c) - 0.2) < 1.0e-12, std::to_string(phaseOf(c)));
    AnimationGraphSystem::SetParameter(c, "speed", 0.0);
    stepped(graph, c, 0.1);
    CHECK_MSG(std::fabs(phaseOf(c) - 0.3) < 1.0e-12, std::to_string(phaseOf(c)));
}

void testSpeedsMultiplyAndNoneIsNegative() {
    const AnimationGraph graph = built(machine(R"({ "Name": "Fast", "Clip": "Long", "Speed": 2, "SpeedParameter": "rate" })"));
    AnimationGraphComponent c;
    AnimationGraphSystem::SetParameter(c, "rate", 3.0);
    stepped(graph, c, 0.5, 4.0);  // 0.5 * 4 * 2 * 3 over 4 seconds
    CHECK_MSG(phaseOf(c) == 3.0, std::to_string(phaseOf(c)));
    stepped(graph, c, 0.5, -1.0);
    CHECK(phaseOf(c) == 3.0);
    AnimationGraphSystem::SetParameter(c, "rate", -5.0);
    stepped(graph, c, 0.5, 1.0);
    CHECK(phaseOf(c) == 3.0);
}

void testEveryComparisonIsTheOneItSays() {
    const struct { const char* op; bool below; bool at; bool above; } cases[] = {
        {">", false, false, true}, {"<", true, false, false}, {">=", false, true, true}, {"<=", true, true, false},
        {"==", false, true, false}, {"!=", true, false, true}};
    for (const auto& test : cases) {
        const AnimationGraph graph = built(machine(kStates, std::string("{ \"From\": \"Idle\", \"To\": \"Walk\", \"When\": [ { \"Param\": \"speed\", \"Op\": \"") +
                                                              test.op + "\", \"Value\": 1 } ] }"));
        const double values[] = {0.5, 1.0, 1.5};
        const bool wanted[] = {test.below, test.at, test.above};
        for (int i = 0; i < 3; ++i) {
            AnimationGraphComponent c;
            AnimationGraphSystem::SetParameter(c, "speed", values[i]);
            stepped(graph, c, 0.1);
            CHECK_MSG((stateOf(c) == "Walk") == wanted[i], std::string(test.op) + " at " + std::to_string(values[i]) + " gave " + stateOf(c));
        }
    }
}

void testATransitionNeedsEveryConditionAndTheFirstInFileOrderWins() {
    const AnimationGraph graph = built(machine(kStates, R"(
        { "From": "Idle", "To": "Walk", "When": [ { "Param": "flag" }, { "Param": "count", "Op": ">", "Value": 1 } ] },
        { "From": "Idle", "To": "Jump", "When": [ { "Param": "flag" } ] })"));
    AnimationGraphComponent c;
    AnimationGraphSystem::SetParameter(c, "count", 5);
    stepped(graph, c, 0.1);
    CHECK_MSG(stateOf(c) == "Idle", stateOf(c));
    AnimationGraphSystem::SetParameter(c, "flag", 1);
    const auto events = stepped(graph, c, 0.1);
    CHECK_MSG(stateOf(c) == "Walk", stateOf(c));
    CHECK(countOf(events, AnimationGraphEvent::Entered, "Walk") == 1);
    AnimationGraphComponent d;
    AnimationGraphSystem::SetParameter(d, "flag", 1);
    stepped(graph, d, 0.1);
    CHECK_MSG(stateOf(d) == "Jump", stateOf(d));
}

void testATriggerIsUsedOnce() {
    const std::string two = graphText(std::string("{ \"Name\": \"Base\", \"States\": [ ") + kStates + R"( ], "Transitions": [
        { "From": "Idle", "To": "Walk", "When": [ { "Param": "go" } ] }, { "From": "Walk", "To": "Idle", "When": [ { "Param": "go" } ] } ] },
        { "Name": "Top", "States": [ { "Name": "Off" }, { "Name": "On", "Clip": "Idle" } ],
          "Transitions": [ { "From": "Off", "To": "On", "When": [ { "Param": "go" } ] } ] })", kGaitParameters);
    const AnimationGraph graph = built(two);
    AnimationGraphComponent c;
    stepped(graph, c, 0.1);
    double value = 0.0;
    CHECK(stateOf(c) == "Idle" && stateOf(c, 1) == "Off");
    AnimationGraphSystem::SetParameter(c, "go", 1);
    stepped(graph, c, 0.1);
    CHECK_MSG(stateOf(c) == "Walk" && stateOf(c, 1) == "On", "every layer sees it in the step it is used: " + stateOf(c) + " " + stateOf(c, 1));
    CHECK_MSG(!AnimationGraphSystem::FindParameter(c, "go", value), "and then it is gone");
    stepped(graph, c, 0.1);
    CHECK_MSG(stateOf(c) == "Walk", stateOf(c));
    // A trigger nothing takes stays set until something does.
    const AnimationGraph waiting = built(machine(kStates, R"({ "From": "Idle", "To": "Walk", "When": [ { "Param": "flag" }, { "Param": "go" } ] })"));
    AnimationGraphComponent d;
    AnimationGraphSystem::SetParameter(d, "go", 1);
    stepped(waiting, d, 0.1);
    stepped(waiting, d, 0.1);
    CHECK(AnimationGraphSystem::FindParameter(d, "go", value) && value == 1.0 && stateOf(d) == "Idle");
    AnimationGraphSystem::SetParameter(d, "flag", 1);
    stepped(waiting, d, 0.1);
    CHECK(stateOf(d) == "Walk" && !AnimationGraphSystem::FindParameter(d, "go", value));
}

void testAFadeRunsItsLengthAndIsNotInterrupted() {
    const AnimationGraph graph = built(machine(kStates, R"(
        { "From": "*", "To": "Jump", "When": [ { "Param": "go" } ], "Duration": 0.5 },
        { "From": "Jump", "To": "Walk", "When": [ { "Param": "flag" } ], "Duration": 0.25 })"));
    AnimationGraphComponent c;
    stepped(graph, c, 0.125);
    AnimationGraphSystem::SetParameter(c, "go", 1);
    stepped(graph, c, 0.125);
    CHECK(stateOf(c) == "Jump" && L(c).from == "Idle" && L(c).elapsed == 0.0 && L(c).duration == 0.5);
    CHECK(L(c).phase == 0.0 && L(c).fromPhase == 0.25);
    AnimationGraphSystem::SetParameter(c, "flag", 1);
    AnimationGraphSystem::SetParameter(c, "go", 1);
    stepped(graph, c, 0.25);
    CHECK_MSG(stateOf(c) == "Jump" && L(c).from == "Idle" && L(c).elapsed == 0.25, "nothing interrupts a fade: " + stateOf(c));
    CHECK(L(c).phase == 0.25 && L(c).fromPhase == 0.5);
    double value = 0.0;
    CHECK_MSG(AnimationGraphSystem::FindParameter(c, "go", value), "a trigger that could not be used waits");
    stepped(graph, c, 0.25);
    CHECK_MSG(stateOf(c) == "Walk" && L(c).from == "Jump", "the fade ended and the next one began: " + stateOf(c) + " from " + L(c).from);
    stepped(graph, c, 0.25);
    CHECK_MSG(stateOf(c) == "Jump" && L(c).from == "Walk", "any state goes to Jump with the trigger that waited: " + stateOf(c));
    // A "*" transition never goes to the state it is in.
    AnimationGraphSystem::SetParameter(c, "flag", 0);
    stepped(graph, c, 1.0);
    AnimationGraphSystem::SetParameter(c, "go", 1);
    stepped(graph, c, 0.1);
    CHECK(stateOf(c) == "Jump" && L(c).from.empty());
    CHECK(AnimationGraphSystem::FindParameter(c, "go", value));
}

void testAnExitTimeWaitsForItsPhase() {
    const AnimationGraph once = built(machine(kStates, R"({ "From": "Jump", "To": "Walk", "ExitTime": 0.5 })"));
    AnimationGraphComponent c;
    c.layers.push_back(at("Jump"));
    stepped(once, c, 0.25);
    CHECK_MSG(stateOf(c) == "Jump", stateOf(c));
    stepped(once, c, 0.25);
    CHECK_MSG(stateOf(c) == "Walk", stateOf(c));

    const AnimationGraph looped = built(machine(kStates, R"({ "From": "Walk", "To": "Idle", "ExitTime": 0.5, "When": [ { "Param": "flag" } ] })"));
    AnimationGraphComponent d;
    d.layers.push_back(at("Walk"));
    stepped(looped, d, 0.75);  // over the first crossing without the flag
    AnimationGraphSystem::SetParameter(d, "flag", 1);
    stepped(looped, d, 0.25);
    CHECK_MSG(stateOf(d) == "Walk", "a loop waits for the phase to cross its exit time again: " + stateOf(d));
    stepped(looped, d, 0.25);
    CHECK_MSG(stateOf(d) == "Walk", stateOf(d));
    stepped(looped, d, 0.25);
    CHECK_MSG(stateOf(d) == "Idle", stateOf(d));
    // An exit time of 1 is the end of each lap.
    const AnimationGraph lap = built(machine(kStates, R"({ "From": "Walk", "To": "Idle", "ExitTime": 1 })"));
    AnimationGraphComponent e;
    e.layers.push_back(at("Walk"));
    stepped(lap, e, 0.75);
    CHECK_MSG(stateOf(e) == "Walk", stateOf(e));
    stepped(lap, e, 0.25);
    CHECK_MSG(stateOf(e) == "Idle", stateOf(e));
}

// An exit time the state went past while it was still fading in is not lost until the next lap: it is taken when the fade ends.
void testAnExitTimeCrossedWhileFadingInIsTaken() {
    const auto walkThenIdle = [](const std::string& exit, const std::string& startPhase = "0") {
        return built(machine(kStates, R"(
            { "From": "Idle", "To": "Walk", "When": [ { "Param": "go" } ], "Duration": 0.25, "StartPhase": )" + startPhase + R"( },
            { "From": "Walk", "To": "Jump", "ExitTime": )" + exit + " }"));
    };
    const auto walking = [](const AnimationGraph& graph, AnimationGraphComponent& c) {
        AnimationGraphSystem::SetParameter(c, "go", 1);
        stepped(graph, c, 0.125);
        CHECK(stateOf(c) == "Walk" && L(c).from == "Idle");
        stepped(graph, c, 0.125);
    };
    {
        const AnimationGraph graph = walkThenIdle("0.1");
        AnimationGraphComponent c;
        walking(graph, c);   // past 0.1 and still fading
        CHECK(stateOf(c) == "Walk" && L(c).from == "Idle" && L(c).phase == 0.125);
        stepped(graph, c, 0.125);
        CHECK_MSG(stateOf(c) == "Jump", stateOf(c) + " at " + std::to_string(phaseOf(c)));
    }
    {   // Not there yet: it waits.
        const AnimationGraph graph = walkThenIdle("0.5");
        AnimationGraphComponent c;
        walking(graph, c);
        stepped(graph, c, 0.125);
        CHECK_MSG(stateOf(c) == "Walk", stateOf(c));
        stepped(graph, c, 0.25);
        CHECK_MSG(stateOf(c) == "Jump", stateOf(c));
    }
    {   // What the state was entered past is behind it: entered at 0.5, the next crossing of 0.1 is a lap on.
        const AnimationGraph graph = walkThenIdle("0.1", "0.5");
        AnimationGraphComponent c;
        walking(graph, c);
        stepped(graph, c, 0.125);
        CHECK_MSG(stateOf(c) == "Walk", stateOf(c) + " at " + std::to_string(phaseOf(c)));
        stepped(graph, c, 0.25);
        CHECK_MSG(stateOf(c) == "Walk", stateOf(c) + " at " + std::to_string(phaseOf(c)));
        stepped(graph, c, 0.25);
        CHECK_MSG(stateOf(c) == "Jump", stateOf(c) + " at " + std::to_string(phaseOf(c)));
    }
}

void testKeysAndTheEndOfAOnceOnlyStateAreReported() {
    const AnimationGraph graph = built(machine(kStates, R"(
        { "From": "Walk", "To": "Jump", "When": [ { "Param": "go" } ], "Duration": 0.5, "StartPhase": 0.25 })"));
    AnimationGraphComponent c;
    c.layers.push_back(at("Walk"));
    auto events = stepped(graph, c, 0.5);
    CHECK(countOf(events, AnimationGraphEvent::Key, "left") == 1 && countOf(events, AnimationGraphEvent::Key, "right") == 0);
    events = stepped(graph, c, 0.5);
    CHECK(countOf(events, AnimationGraphEvent::Key, "right") == 1 && countOf(events, AnimationGraphEvent::Key, "left") == 0);
    events = stepped(graph, c, 2.0);
    CHECK_MSG(countOf(events, AnimationGraphEvent::Key, "left") == 2 && countOf(events, AnimationGraphEvent::Key, "right") == 2, "two laps, two of each");
    AnimationGraphSystem::SetParameter(c, "go", 1);
    events = stepped(graph, c, 0.125);
    CHECK(stateOf(c) == "Jump" && L(c).phase == 0.25 && countOf(events, AnimationGraphEvent::Entered, "Jump") == 1);
    events = stepped(graph, c, 0.25);
    CHECK_MSG(countOf(events, AnimationGraphEvent::Key, "apex") == 1, "the key at half way");
    CHECK_MSG(countOf(events, AnimationGraphEvent::Key, "left") == 0, "the fading state reports nothing");
    events = stepped(graph, c, 0.5);
    CHECK(countOf(events, AnimationGraphEvent::Finished, "Jump") == 1 && L(c).phase == 1.0);
    events = stepped(graph, c, 0.5);
    CHECK(countOf(events, AnimationGraphEvent::Finished, "Jump") == 0);
    // Only the heaviest clip of a blend reports.
    const AnimationGraph blend = built(machine(R"({ "Name": "Move", "Blend1D": { "Parameter": "speed", "Points": [
        { "Clip": "Walk", "At": 0 }, { "Clip": "Run", "At": 1 } ] } })"));
    AnimationGraphComponent d;
    AnimationGraphSystem::SetParameter(d, "speed", 0.75);
    events = stepped(blend, d, 0.625);  // the mixed length is 0.625: one lap
    CHECK_MSG(countOf(events, AnimationGraphEvent::Key, "run") == 1 && countOf(events, AnimationGraphEvent::Key, "left") == 0, "the run is heavier");
    AnimationGraphSystem::SetParameter(d, "speed", 0.25);
    events = stepped(blend, d, 0.875);
    CHECK(countOf(events, AnimationGraphEvent::Key, "left") == 1 && countOf(events, AnimationGraphEvent::Key, "run") == 0);
}

void testAStateTheGraphLostIsTheEntryAndBetweenTwoStepsIsTheirMiddle() {
    const AnimationGraph graph = built(machine(kStates));
    AnimationGraphComponent c;
    c.layers.push_back(at("Gone", 3.0));
    const auto events = stepped(graph, c, 0.25);
    CHECK(stateOf(c) == "Idle" && phaseOf(c) == 0.25 && countOf(events, AnimationGraphEvent::Entered, "Idle") == 1);
    stepped(graph, c, 0.5);
    const auto middle = AnimationGraphSystem::Between(c, 0.5f);
    CHECK(middle.size() == 1 && middle[0].state == "Idle" && middle[0].phase == 0.5);
    const auto now = AnimationGraphSystem::Between(c, 1.0f);
    CHECK(now.size() == 1 && now[0].phase == 0.75);
    // A step that changed the state is drawn as it now is.
    c.previous = c.layers;
    c.previous.resize(1);
    c.previous[0].state = "Walk";
    c.previous[0].phase = 0.1;
    const auto changed = AnimationGraphSystem::Between(c, 0.5f);
    CHECK(changed.size() == 1 && changed[0].phase == 0.75);
}

void testTwoRunsOfTheSameStepsAreTheSameBits() {
    const AnimationGraph graph = built(machine(kStates, R"(
        { "From": "*", "To": "Move", "When": [ { "Param": "speed", "Op": ">", "Value": 0.1 } ], "Duration": 0.3 },
        { "From": "Move", "To": "Idle", "When": [ { "Param": "speed", "Op": "<=", "Value": 0.1 } ], "Duration": 0.2 })"));
    const auto run = [&]() {
        AnimationGraphComponent c;
        std::vector<double> record;
        for (int i = 0; i < 240; ++i) {
            AnimationGraphSystem::SetParameter(c, "speed", (i / 40) % 2 == 0 ? 0.0 : 0.01 * (i % 40) + 0.2);
            stepped(graph, c, 1.0 / 60.0);
            record.push_back(L(c).phase);
            record.push_back(L(c).elapsed);
            record.push_back(static_cast<double>(graph.layers[0].findState(L(c).state)));
        }
        return record;
    };
    const auto first = run();
    CHECK(first == run());
    CHECK_MSG(std::count(first.begin() + 0, first.end(), 4.0) > 0, "the machine moved");
}

const char* const kPuppetStates = R"({ "Name": "Idle", "Clip": "A" }, { "Name": "Bow", "Clip": "Nod", "Loop": false })";

// ---- the component: scenes and the frame path ------------------------------------------------------------------------------------

entt::entity tagged(entt::registry& registry, const std::string& tag) {
    for (const entt::entity entity : registry.view<TagComponent>()) {
        if (registry.get<TagComponent>(entity).tag == tag) return entity;
    }
    return entt::null;
}

void testAGraphIsSavedWithItsSceneAndOnlyWhatWasAuthored() {
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity).tag = "walker";
    auto& driven = registry.emplace<AnimationGraphComponent>(entity);
    driven.graphPath = "graphs/walker.animgraph";
    AnimationGraphSystem::SetParameter(driven, "speed", 0.1);
    AnimationGraphSystem::SetParameter(driven, "grounded", 1.0);
    driven.layers.push_back(at("Sprinting", 2.5));  // running state: not the scene's
    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK(text.find("\"AnimationGraph\"") != std::string::npos);
    CHECK_MSG(text.find("Sprinting") == std::string::npos, "the scene holds what was authored");

    entt::registry loaded;
    const SerializationResult result = SceneSerializer::DeserializeFromString(loaded, text);
    CHECK_MSG(result.ok, result.message);
    const entt::entity found = tagged(loaded, "walker");
    CHECK(found != entt::null && loaded.all_of<AnimationGraphComponent>(found));
    if (found != entt::null && loaded.all_of<AnimationGraphComponent>(found)) {
        const auto& back = loaded.get<AnimationGraphComponent>(found);
        CHECK(back.graphPath == "graphs/walker.animgraph" && back.layers.empty());
        double value = 0.0;
        CHECK(AnimationGraphSystem::FindParameter(back, "speed", value) && value == 0.1);
        CHECK(AnimationGraphSystem::FindParameter(back, "grounded", value) && value == 1.0);
        CHECK(back.parameters.size() == 2);
    }

    // The control: an entity without one says nothing about graphs.
    registry.remove<AnimationGraphComponent>(entity);
    CHECK(SceneSerializer::SerializeToString(registry).find("AnimationGraph") == std::string::npos);
}

// A Bool written as true or false in a scene is 1 or 0, as a .animgraph writes its defaults; anything else is left to the default.
void testASceneSaysABoolAsTrueOrFalse() {
    entt::registry registry;
    const SerializationResult result = SceneSerializer::DeserializeFromString(registry, R"({ "Entities": [
        { "Tag": "walker", "AnimationGraph": { "Asset": "graphs/walker.animgraph",
          "Parameters": { "grounded": true, "flag": false, "speed": 2, "broken": "yes", "list": [1] } } } ] })");
    CHECK_MSG(result.ok, result.message);
    const entt::entity found = tagged(registry, "walker");
    CHECK(found != entt::null && registry.all_of<AnimationGraphComponent>(found));
    if (found == entt::null || !registry.all_of<AnimationGraphComponent>(found)) return;
    const auto& driven = registry.get<AnimationGraphComponent>(found);
    double value = -1.0;
    CHECK(AnimationGraphSystem::FindParameter(driven, "grounded", value) && value == 1.0);
    CHECK(AnimationGraphSystem::FindParameter(driven, "flag", value) && value == 0.0);
    CHECK(AnimationGraphSystem::FindParameter(driven, "speed", value) && value == 2.0);
    CHECK(!AnimationGraphSystem::FindParameter(driven, "broken", value));
    CHECK(!AnimationGraphSystem::FindParameter(driven, "list", value));
}

void testARuntimeSaveHasARuleForTheComponent() {
    // Without one a Runtime checkpoint of a world with a graph is refused.
    bool carried = false;
    for (const RuntimeState::StorageRule& rule : RuntimeState::EngineStorages()) {
        if (rule.id == entt::type_hash<AnimationGraphComponent>::value()) carried = rule.carry == RuntimeState::Carry::Scene;
    }
    CHECK(carried);
}

void testTheClipsAGraphNamesThatTheRigLacksAreListed() {
    const AnimationGraph graph = built(graphText(R"({ "Name": "Base", "States": [ { "Name": "Idle", "Clip": "A" }, { "Name": "Run", "Clip": "Sprint" },
        { "Name": "Move", "Blend1D": { "Parameter": "speed", "Points": [ { "Clip": "Sprint", "At": 0 }, { "Clip": "Jog", "At": 1 } ] } } ] })",
                                                 R"({ "Name": "speed", "Type": "Float" })"));
    const std::vector<std::string> missing = AnimationGraphSystem::MissingClips(graph, puppetClips());
    CHECK((missing == std::vector<std::string>{"Sprint", "Jog"}));
    CHECK(AnimationGraphSystem::MissingClips(built(graphText(std::string("{ \"Name\": \"Base\", \"States\": [ ") + kPuppetStates + " ] }")), puppetClips()).empty());
}

// A posed character: the puppet, its clips with keys on A, and a graph that walks between them.
struct Puppet {
    AnimationLibrary library;
    entt::registry registry;
    entt::entity entity{entt::null};
    fs::path graph;

    Puppet(const fs::path& folder, const std::string& text) {
        std::vector<AnimationClip> clips = puppetClips();
        clips[0].events = {{0.25f, "step"}};
        library.Insert("puppet", puppet(), clips);
        graph = folder / "puppet.animgraph";
        if (!text.empty()) std::ofstream(graph, std::ios::binary) << text;
        entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        registry.emplace<MeshComponent>(entity).filePath = "puppet";
        registry.emplace<SkinnedMeshComponent>(entity).skeletonID = library.Acquire("puppet");
        auto& animator = registry.emplace<AnimatorComponent>(entity);
        animator.clipName = "C";  // a graph's animator is not posed from this
        registry.emplace<AnimationGraphComponent>(entity).graphPath = graph.string();
    }

    void frame(float dt) {
        AnimationSystem::Advance(registry, library, dt);
        AnimationSystem::EvaluatePoses(registry, library);
    }

    std::vector<glm::mat4> matrices() const { return registry.get<SkinnedMeshComponent>(entity).jointMatrices; }
};

bool sameMatrices(const std::vector<glm::mat4>& a, const std::vector<glm::mat4>& b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(glm::mat4)) == 0);
}

void testAnAnimatorWithAGraphIsPosedByItsGraph() {
    const fs::path folder = scratch("frame");
    const std::string text = graphText(std::string("{ \"Name\": \"Base\", \"States\": [ ") + kPuppetStates +
                                           R"( ], "Transitions": [ { "From": "Idle", "To": "Bow", "When": [ { "Param": "go" } ], "Duration": 0.5 } ] })",
                                       R"({ "Name": "go", "Type": "Trigger" })");
    Puppet p(folder, text);
    AnimationGraphComponent expected = p.registry.get<AnimationGraphComponent>(p.entity);
    const AnimationGraph graph = built(text);
    const auto expectedMatrices = [&] {
        std::vector<JointPose> pose;
        std::vector<glm::mat4> locals;
        std::vector<glm::mat4> matrices;
        AnimationGraphSystem::Pose(graph, puppet(), puppetClips(), expected, expected.layers, pose);
        AnimationSystem::PoseToLocals(pose, locals);
        AnimationSystem::ComposePose(puppet(), locals, matrices);
        return matrices;
    };

    // Before any time has passed it stands in its entry state.
    AnimationSystem::EvaluatePoses(p.registry, p.library);
    CHECK(sameMatrices(p.matrices(), expectedMatrices()));

    AnimationGraphSystem::SetParameter(p.registry.get<AnimationGraphComponent>(p.entity), "go", 1.0);
    AnimationGraphSystem::SetParameter(expected, "go", 1.0);
    for (const float dt : {0.125f, 0.25f, 0.0f, 0.125f}) {
        p.frame(dt);
        AnimationGraphSystem::Step(graph, puppetClips(), expected, 1.0, static_cast<double>(dt), nullptr);
        CHECK_MSG(sameMatrices(p.matrices(), expectedMatrices()), "at a step of " + std::to_string(dt));
    }
    CHECK(L(p.registry.get<AnimationGraphComponent>(p.entity)).state == "Bow");
    const auto& animator = p.registry.get<AnimatorComponent>(p.entity);
    CHECK_MSG(animator.time == 0.0f && animator.activeClip.empty(), "the animator's own clip does not run beside the graph");

    // The control: the same entity without its graph is posed by the animator's clip, which is something else.
    const std::vector<glm::mat4> byGraph = p.matrices();
    p.registry.remove<AnimationGraphComponent>(p.entity);
    p.frame(0.125f);
    CHECK(!sameMatrices(p.matrices(), byGraph));
    CHECK(p.registry.get<AnimatorComponent>(p.entity).time > 0.0f);
}

void testAGraphAnimatorHeedsPlayingAndSpeed() {
    const fs::path folder = scratch("speed");
    Puppet p(folder, graphText(std::string("{ \"Name\": \"Base\", \"States\": [ ") + kPuppetStates + " ] }"));
    auto& animator = p.registry.get<AnimatorComponent>(p.entity);
    animator.speed = 2.0f;
    p.frame(0.125f);
    CHECK(L(p.registry.get<AnimationGraphComponent>(p.entity)).phase == 0.25);
    animator.playing = false;
    p.frame(0.125f);
    CHECK(L(p.registry.get<AnimationGraphComponent>(p.entity)).phase == 0.25);
    // Switched off, the clock stands.
    animator.playing = true;
    Activation::SetActive(p.registry, p.entity, false);
    p.frame(0.125f);
    CHECK(L(p.registry.get<AnimationGraphComponent>(p.entity)).phase == 0.25);
}

void testAFrameListsTheStatesEnteredAndTheKeysCrossed() {
    const fs::path folder = scratch("events");
    Puppet p(folder, graphText(std::string("{ \"Name\": \"Base\", \"States\": [ ") + kPuppetStates + " ] }"));
    p.frame(0.5f);
    const AnimationEvents* events = FindAnimationEvents(p.registry);
    CHECK(events != nullptr);
    if (events == nullptr) return;
    size_t entered = 0;
    size_t keys = 0;
    for (const AnimationEvent& event : events->skeletal) {
        if (event.entity != p.entity) continue;
        if (event.kind == AnimationEvent::GraphState && event.name == "Idle" && event.frame == 0 && event.nameId == EventQueue::NameId("Idle")) ++entered;
        if (event.kind == AnimationEvent::SkeletalKey && event.name == "step" && event.clip == "A" && event.time == 0.25f) ++keys;
    }
    CHECK(entered == 1);
    CHECK(keys == 1);
    p.frame(0.0f);
    CHECK_MSG(FindAnimationEvents(p.registry)->skeletal.empty(), "the list is the frame's");
}

void testAGraphThatCannotBeReadLeavesTheBindPose() {
    const fs::path folder = scratch("broken");
    Puppet p(folder, "");  // no file
    p.frame(0.25f);
    CHECK(p.matrices().size() == puppet().joints.size());
    bool identity = !p.matrices().empty();
    for (const glm::mat4& m : p.matrices()) identity = identity && m == glm::mat4(1.0f);
    CHECK(identity);
    CHECK(p.registry.get<AnimationGraphComponent>(p.entity).warnedMissing);
}

// ---- on the tick -------------------------------------------------------------------------------------------------------------------

constexpr float kDt = 1.0f / 60.0f;

// The puppet on the tick, in a registry that publishes a library, as a host does.
struct TickPuppet {
    AnimationLibrary library;
    entt::registry registry;
    entt::entity entity{entt::null};
    fs::path graph;

    TickPuppet(const fs::path& folder, const std::string& text, bool simulated = true) {
        std::vector<AnimationClip> clips = puppetClips();
        clips[0].events = {{0.05f, "step"}};
        library.Insert("puppet", puppet(), clips);
        graph = folder / "puppet.animgraph";
        std::ofstream(graph, std::ios::binary) << text;
        registry.ctx().insert_or_assign<AnimationLibrary*>(&library);
        entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        registry.emplace<MeshComponent>(entity).filePath = "puppet";
        registry.emplace<SkinnedMeshComponent>(entity).skeletonID = library.Acquire("puppet");
        auto& animator = registry.emplace<AnimatorComponent>(entity);
        animator.simulated = simulated;
        registry.emplace<AnimationGraphComponent>(entity).graphPath = graph.generic_string();
    }

    void tick(int count = 1) {
        for (int i = 0; i < count; ++i) SimAnimationSystem::Tick(registry, kDt);
    }
    AnimationGraphComponent& driven() { return registry.get<AnimationGraphComponent>(entity); }
    std::vector<glm::mat4> drawn() {
        AnimationSystem::EvaluatePoses(registry, library);
        return registry.get<SkinnedMeshComponent>(entity).jointMatrices;
    }
};

// Two layers, so that the query's sparse sampling crosses a mask and an additive change.
std::string tickGraph() {
    return graphText(R"({ "Name": "Base", "States": [ { "Name": "Idle", "Clip": "A" }, { "Name": "Bow", "Clip": "Nod" } ],
        "Transitions": [ { "From": "Idle", "To": "Bow", "When": [ { "Param": "go" } ], "Duration": 0.2 } ] },
      { "Name": "Top", "Mode": "Additive", "Mask": [ { "Joint": "head" } ], "WeightParameter": "nod", "States": [ { "Name": "Nodding", "Clip": "Nod" } ] })",
                     R"({ "Name": "go", "Type": "Trigger" }, { "Name": "nod", "Type": "Float" })");
}

void testTheTickStepsAGraphAndTheFrameDoesNot() {
    TickPuppet p(scratch("tick"), tickGraph());
    p.tick(3);
    CHECK_MSG(L(p.driven()).state == "Idle", L(p.driven()).state);
    double expected = 0.0;
    for (int i = 0; i < 3; ++i) expected += static_cast<double>(kDt) / static_cast<double>(puppetClips()[0].duration);
    CHECK_MSG(L(p.driven()).phase == expected, std::to_string(L(p.driven()).phase));
    CHECK(p.registry.try_get<SimAnimatorComponent>(p.entity) == nullptr);

    // Its events wait for the frame to list them.
    const SimAnimationEvents* pending = p.registry.ctx().find<SimAnimationEvents>();
    CHECK(pending != nullptr);
    size_t entered = 0;
    size_t keys = 0;
    if (pending != nullptr) {
        for (const AnimationEvent& event : pending->pending) {
            if (event.entity != p.entity) continue;
            if (event.kind == AnimationEvent::GraphState && event.name == "Idle") ++entered;
            if (event.kind == AnimationEvent::SkeletalKey && event.name == "step") ++keys;
        }
    }
    CHECK(entered == 1 && keys == 1);

    // The frame's animation leaves it where the tick put it.
    AnimationSystem::Advance(p.registry, p.library, 0.5f);
    CHECK(L(p.driven()).phase == expected);
    std::vector<std::string> listed;
    for (const AnimationEvent& event : FindAnimationEvents(p.registry)->skeletal) {
        if (event.kind == AnimationEvent::GraphState) listed.push_back(event.name + std::to_string(event.frame));
    }
    CHECK_MSG((listed == std::vector<std::string>{"Idle0", "Nodding1"}), "the tick's events are listed by the next frame, a layer each");

    // A held world: nothing moves, and the picture is not drawn between two ticks.
    p.tick(1);
    CHECK(!p.driven().previous.empty() && p.driven().previous[0].phase != L(p.driven()).phase);
    SimAnimationSystem::Hold(p.registry);
    CHECK(!p.driven().previous.empty() && p.driven().previous[0].phase == L(p.driven()).phase);

    // Switched off, or not playing, it stands still.
    const double stood = L(p.driven()).phase;
    p.registry.get<AnimatorComponent>(p.entity).playing = false;
    p.tick(2);
    CHECK(L(p.driven()).phase == stood);
    p.registry.get<AnimatorComponent>(p.entity).playing = true;
    Activation::SetActive(p.registry, p.entity, false);
    p.tick(2);
    CHECK(L(p.driven()).phase == stood);
}

void testTheTickQueryPosesAGraphAsThePictureDoes() {
    TickPuppet p(scratch("query"), tickGraph());
    AnimationGraphSystem::SetParameter(p.driven(), "nod", 0.75);
    p.tick(3);
    AnimationGraphSystem::SetParameter(p.driven(), "go", 1.0);
    p.tick(4);  // mid fade
    CHECK(!L(p.driven()).from.empty());
    const Skeleton skeleton = puppet();
    const std::uint32_t joints[] = {2, 3};
    const std::vector<glm::mat4> palette = p.drawn();
    glm::mat4 model[2] = {glm::mat4(0.0f), glm::mat4(0.0f)};
    CHECK_EQ(SimAnimationSystem::JointModelMatrices(p.registry, p.entity, joints, 2, model), std::size_t{2});
    for (int i = 0; i < 2; ++i) {
        const glm::mat4 skinned = model[i] * skeleton.joints[joints[i]].inverseBind;
        CHECK_MSG(std::memcmp(&skinned, &palette[joints[i]], sizeof(glm::mat4)) == 0, "joint " + std::to_string(joints[i]));
    }
    const auto head = SimAnimationSystem::JointWorld(p.registry, p.entity, "head");
    CHECK(head.has_value() && *head == model[0]);
    // And a tick later the answer is another one.
    p.tick(1);
    glm::mat4 after(0.0f);
    SimAnimationSystem::JointModelMatrices(p.registry, p.entity, joints, 1, &after);
    CHECK(std::memcmp(&after, &model[0], sizeof after) != 0);
}

void testTheTickPictureIsDrawnBetweenTheLastTwoTicks() {
    TickPuppet p(scratch("between"), tickGraph());
    AnimationGraphSystem::SetParameter(p.driven(), "nod", 1.0);
    SimulationClock& clock = p.registry.ctx().emplace<SimulationClock>();
    p.tick(5);
    clock.alpha = 1.0f;
    const std::vector<glm::mat4> fifth = p.drawn();
    p.tick(1);
    const std::vector<glm::mat4> sixth = p.drawn();
    CHECK(!sameMatrices(fifth, sixth));
    clock.alpha = 0.0f;
    CHECK(sameMatrices(p.drawn(), fifth));
    clock.alpha = 0.5f;
    const std::vector<glm::mat4> half = p.drawn();
    CHECK(!sameMatrices(half, fifth) && !sameMatrices(half, sixth));
}

std::uint64_t tickedHash(const fs::path& folder, const std::function<void(TickPuppet&)>& change = {}, bool simulated = true,
                         const std::string& text = tickGraph()) {
    TickPuppet p(folder, text, simulated);
    p.tick(5);
    if (change) change(p);
    return StateHash::Compute(p.registry);
}

void testOnlyASimulatedGraphIsHashed() {
    const fs::path folder = scratch("hash");
    const std::uint64_t first = tickedHash(folder);
    CHECK_EQ(tickedHash(folder), first);
    CHECK(tickedHash(folder, [](TickPuppet& p) { AnimationGraphSystem::SetParameter(p.driven(), "nod", 0.25); }) != first);
    const auto first_layer = [](TickPuppet& p) -> AnimationGraphLayerState& {
        if (p.driven().layers.empty()) p.driven().layers.resize(1);
        return p.driven().layers[0];
    };
    CHECK(tickedHash(folder, [&](TickPuppet& p) { first_layer(p).phase += 1.0e-9; }) != first);
    CHECK(tickedHash(folder, [&](TickPuppet& p) { first_layer(p).state = "Bow"; }) != first);
    CHECK(tickedHash(folder, [&](TickPuppet& p) { first_layer(p).elapsed += 0.5; }) != first);
    CHECK(tickedHash(folder, [&](TickPuppet& p) { first_layer(p).entered += 0.5; }) != first);
    // The graph's content: the same run of a graph that says one thing differently, not yet read by any step.
    std::string other = tickGraph();
    other.replace(other.find("0.2"), 3, "0.3");
    CHECK(tickedHash(folder, {}, true, other) != first);
    // The picture's own two numbers are not state.
    CHECK_EQ(tickedHash(folder, [](TickPuppet& p) { p.driven().previous.clear(); }), first);
    // On the frame clock a graph is presentation: the same hash with it and without.
    const std::uint64_t with = tickedHash(folder, [](TickPuppet& p) { AnimationSystem::Advance(p.registry, p.library, 0.25f); }, false);
    const std::uint64_t without = tickedHash(folder, [](TickPuppet& p) { p.registry.remove<AnimationGraphComponent>(p.entity); }, false);
    CHECK_EQ(with, without);
}

// ---- in a host, recorded and saved ------------------------------------------------------------------------------------------------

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

LaunchOptions headlessOptions(const fs::path& scene) {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = scene.string();
    options.maxFrames = 100000;
    options.fixedDelta = kDt;
    return options;
}

struct Ran {
    int code{-1};
    std::string out;
    std::string err;
};

Ran headlessRun(const LaunchOptions& options) {
    restProcess();
    std::ostringstream out;
    std::ostringstream err;
    Ran ran;
    ran.code = RunHeadless(options, nullptr, {}, {&out, &err});
    ran.out = out.str();
    ran.err = err.str();
    restProcess();
    return ran;
}

std::string benderGraph(const std::string& duration = "0.25") {
    return graphText(R"({ "Name": "Base", "States": [ { "Name": "Bending", "Clip": "Bend" }, { "Name": "Twisting", "Clip": "Twist" } ],
        "Transitions": [ { "From": "Bending", "To": "Twisting", "When": [ { "Param": "go" } ], "Duration": )" +
                         duration + R"( } ] },
      { "Name": "Top", "Mask": [ { "Joint": "Upper" } ], "WeightParameter": "turn", "States": [ { "Name": "Turned", "Clip": "Twist" } ] })",
                     R"({ "Name": "go", "Type": "Trigger" }, { "Name": "turn", "Type": "Float" })");
}

// A bender on the tick and one on the frame, both with the graph of `folder`.
fs::path writeBenders(const fs::path& folder, double turn, bool go = false) {
    std::ofstream(folder / "bender.animgraph", std::ios::binary) << benderGraph();
    entt::registry registry;
    for (const bool simulated : {true, false}) {
        const auto entity = registry.create();
        registry.emplace<TagComponent>(entity, simulated ? "Sim" : "Frame");
        registry.emplace<TransformComponent>(entity);
        registry.emplace<MeshComponent>(entity).filePath = "assets/models/bender.gltf";
        registry.emplace<AnimatorComponent>(entity).simulated = simulated;
        auto& driven = registry.emplace<AnimationGraphComponent>(entity);
        driven.graphPath = (folder / "bender.animgraph").generic_string();
        AnimationGraphSystem::SetParameter(driven, "turn", turn);
        if (go) AnimationGraphSystem::SetParameter(driven, "go", 1.0);
    }
    const fs::path path = folder / ("benders_" + std::to_string(static_cast<int>(turn * 100.0)) + ".scene");
    std::ofstream(path, std::ios::binary) << SceneSerializer::SerializeSnapshot(registry);
    return path;
}

void testAHeadlessHostTicksAGraph() {
    restProcess();
    const fs::path scene = writeBenders(scratch("host"), 0.5, true);
    {
        SimulationHost host(headlessOptions(scene));
        host.RunFrames(20);
        entt::registry& registry = host.Registry();
        const entt::entity sim = tagged(registry, "Sim");
        const entt::entity frame = tagged(registry, "Frame");
        CHECK(sim != entt::null && frame != entt::null);
        if (sim == entt::null || frame == entt::null) return;
        const auto& driven = registry.get<AnimationGraphComponent>(sim);
        CHECK(L(driven).state == "Twisting");
        double value = 0.0;
        CHECK_MSG(!AnimationGraphSystem::FindParameter(driven, "go", value), "the authored trigger was used by the first tick");
        CHECK(registry.get<AnimationGraphComponent>(frame).layers.empty());
    }
    restProcess();
}

void testAReplayReproducesATickedGraph() {
    const fs::path folder = scratch("replay");
    const fs::path scene = writeBenders(folder, 0.5, true);

    LaunchOptions record = headlessOptions(scene);
    record.maxFrames = 90;
    record.recordPath = (folder / "run.replay").string();
    const Ran recorded = headlessRun(record);
    CHECK_MSG(recorded.code == 0, recorded.out + recorded.err);

    LaunchOptions replay = record;
    replay.recordPath.clear();
    replay.replayPath = (folder / "run.replay").string();
    const Ran again = headlessRun(replay);
    CHECK_MSG(again.code == 0 && again.out.find("result=ok") != std::string::npos, again.out + again.err);

    // Controls: another parameter, and a graph whose file changed.
    LaunchOptions other = replay;
    other.scenePath = writeBenders(folder, 0.75, true).string();
    const Ran wrong = headlessRun(other);
    CHECK_MSG(wrong.code != 0, "another weight replayed the recording: " + wrong.out);
    std::ofstream(folder / "bender.animgraph", std::ios::binary) << benderGraph("0.5");
    const Ran changed = headlessRun(replay);
    CHECK_MSG(changed.code != 0, "a changed graph replayed the recording: " + changed.out);
}

void testARuntimeSlotCarriesATickedGraphMidFade() {
    const fs::path folder = scratch("slot");
    const fs::path scene = writeBenders(folder, 0.5);
    const auto where = [&](sg::SnapshotMode mode) { return folder / (mode == sg::SnapshotMode::Runtime ? "runtime" : "gameplay"); };
    AnimationGraphLayerState saved;
    AnimationGraphLayerState original;
    std::uint64_t originalHash = 0;
    for (const sg::SnapshotMode mode : {sg::SnapshotMode::Runtime, sg::SnapshotMode::Gameplay}) {
        restProcess();
        SimulationHost host(headlessOptions(scene));
        host.RunFrames(5);
        const entt::entity sim = tagged(host.Registry(), "Sim");
        AnimationGraphSystem::SetParameter(host.Registry().get<AnimationGraphComponent>(sim), "go", 1.0);
        host.RunFrames(5);
        sg::WriteOptions options;
        options.mode = mode;
        options.slot.name = "checkpoint";
        options.slot.savedAt = 1798000000.0;
        const sg::WriteResult written = sg::Write(where(mode), "checkpoint", host.Registry(), options);
        CHECK_MSG(written.ok, written.error);
        saved = L(host.Registry().get<AnimationGraphComponent>(sim));
        host.RunFrames(4);
        original = L(host.Registry().get<AnimationGraphComponent>(tagged(host.Registry(), "Sim")));
        originalHash = host.Hash();
    }
    restProcess();
    CHECK_MSG(saved.from == "Bending" && saved.state == "Twisting", "saved in the middle of a fade: " + saved.state + " from " + saved.from);

    for (const sg::SnapshotMode mode : {sg::SnapshotMode::Runtime, sg::SnapshotMode::Gameplay}) {
        AnimationGraphLayerState restored;
        std::uint64_t restoredHash = 0;
        {
            SimulationHost host(headlessOptions(scene));
            sg::RestoreOptions options;
            options.mode = mode;
            options.recover = false;
            const sg::RestoreResult result = sg::Restore(host.Registry(), where(mode), "checkpoint", options);
            CHECK_MSG(result.queued, result.error);
            host.RunFrames(1);
            host.RunFrames(4);
            restored = L(host.Registry().get<AnimationGraphComponent>(tagged(host.Registry(), "Sim")));
            restoredHash = host.Hash();
        }
        restProcess();
        const bool same = restored.state == original.state && restored.from == original.from && restored.phase == original.phase &&
                          restored.fromPhase == original.fromPhase && restored.elapsed == original.elapsed &&
                          restored.entered == original.entered;
        if (mode == sg::SnapshotMode::Runtime) {
            CHECK_MSG(same, "restored " + restored.state + " " + std::to_string(restored.phase) + ", was " + original.state + " " +
                                std::to_string(original.phase));
            CHECK_EQ(restoredHash, originalHash);
        } else {
            CHECK_MSG(!same, "a Gameplay slot resumed the fade");
            CHECK(restoredHash != originalHash);
        }
    }
}

// ---- the inspector ---------------------------------------------------------------------------------------------------------------

struct HeadlessUi {
    HeadlessUi() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 4000.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
    }
    ~HeadlessUi() { ImGui::DestroyContext(); }
    HeadlessUi(const HeadlessUi&) = delete;
    HeadlessUi& operator=(const HeadlessUi&) = delete;
};

// The vertices of the third frame of the inspector over `selected`.
size_t pictureOf(InspectorPanel& panel, entt::registry& registry, entt::entity selected) {
    size_t vertices = 0;
    for (int frame = 0; frame < 3; ++frame) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(700.0f, 3900.0f));
        panel.OnImGuiRender(registry, selected);
        ImGui::Render();
        const ImDrawData* data = ImGui::GetDrawData();
        vertices = 0;
        for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) vertices += static_cast<size_t>(data->CmdLists[list]->VtxBuffer.Size);
    }
    return vertices;
}

void testTheInspectorsLinesSayWhatTheGraphSays() {
    const AnimationGraph graph = built(graphText(R"({ "Name": "Base", "States": [ { "Name": "Idle", "Clip": "A" }, { "Name": "Walk", "Clip": "B" } ],
        "Transitions": [ { "From": "Idle", "To": "Walk", "When": [ { "Param": "speed", "Op": ">", "Value": 0.1 }, { "Param": "go" } ], "Duration": 0.2 },
                         { "From": "*", "To": "Idle", "ExitTime": 0.8 } ] },
      { "Name": "Top", "Mode": "Additive", "Weight": 0.5, "WeightParameter": "speed", "Mask": [ { "Joint": "head" } ], "States": [ { "Name": "Nodding", "Clip": "Nod" } ] })",
                                                R"({ "Name": "speed", "Type": "Float" }, { "Name": "go", "Type": "Trigger" })"));
    if (graph.layers.size() != 2) {
        CHECK_MSG(false, "the graph of this case parses into two layers");
        return;
    }
    const AnimGraphLayer& base = graph.layers[0];
    CHECK_MSG(AnimationGraphInspector::TransitionLine(graph, base, base.transitions.at(0)) == "Idle -> Walk when speed > 0.1, go (0.2 s)",
              AnimationGraphInspector::TransitionLine(graph, base, base.transitions.at(0)));
    CHECK_MSG(AnimationGraphInspector::TransitionLine(graph, base, base.transitions.at(1)) == "Any -> Idle after 0.8",
              AnimationGraphInspector::TransitionLine(graph, base, base.transitions.at(1)));

    AnimationGraphComponent component;
    AnimationGraphSystem::SetParameter(component, "speed", 1.5);
    CHECK_MSG(AnimationGraphInspector::LayerLine(graph, component, 0) == "Base: not run yet", AnimationGraphInspector::LayerLine(graph, component, 0));
    component.layers.resize(2);
    component.layers[0].state = "Walk";
    component.layers[0].from = "Idle";
    component.layers[0].elapsed = 0.05;
    component.layers[0].duration = 0.2;
    component.layers[1].state = "Nodding";
    CHECK_MSG(AnimationGraphInspector::LayerLine(graph, component, 0) == "Base: Idle -> Walk 25%", AnimationGraphInspector::LayerLine(graph, component, 0));
    // The weight is what the pose uses: the layer's own times its parameter, held to 0..1.
    CHECK_MSG(AnimationGraphInspector::LayerLine(graph, component, 1) == "Top (additive, weight 0.5, 1 joint): Nodding",
              AnimationGraphInspector::LayerLine(graph, component, 1));
}

void testTheInspectorListsAGraphAndAFrameChangesNothing() {
    HeadlessUi context;
    const fs::path folder = scratch("inspector");
    const fs::path file = folder / "bender.animgraph";
    std::ofstream(file, std::ios::binary) << benderGraph();

    AnimationLibrary library;
    entt::registry registry;
    registry.ctx().insert_or_assign<AnimationLibrary*>(&library);
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, "Bender");
    registry.emplace<TransformComponent>(entity);
    registry.emplace<MeshComponent>(entity).filePath = "assets/models/bender.gltf";
    registry.emplace<SkinnedMeshComponent>(entity).skeletonID = library.Acquire("assets/models/bender.gltf");
    registry.emplace<AnimatorComponent>(entity);
    CHECK(library.GetClips(registry.get<SkinnedMeshComponent>(entity).skeletonID) != nullptr);

    InspectorPanel panel;
    panel.SetAnimationLibrary(&library);
    const size_t none = pictureOf(panel, registry, entity);
    auto& driven = registry.emplace<AnimationGraphComponent>(entity);
    driven.graphPath = (folder / "not_there.animgraph").generic_string();
    const size_t unreadable = pictureOf(panel, registry, entity);
    CHECK_MSG(unreadable > none, "a graph section, with its error (" + std::to_string(unreadable) + " against " + std::to_string(none) + ")");
    driven.graphPath = file.generic_string();
    const size_t listed = pictureOf(panel, registry, entity);
    CHECK_MSG(listed > unreadable, "a graph's lists (" + std::to_string(listed) + " against " + std::to_string(unreadable) + ")");

    // A clip the graph names that the rig lacks is said so.
    std::string wrong = benderGraph();
    wrong.replace(wrong.find("\"Bend\""), 6, "\"Bendy\"");
    std::ofstream(folder / "wrong.animgraph", std::ios::binary) << wrong;
    driven.graphPath = (folder / "wrong.animgraph").generic_string();
    CHECK(pictureOf(panel, registry, entity) > listed);

    // Frames in which nobody touched anything write nothing: no parameter, no layer, and the path stays.
    driven.graphPath = file.generic_string();
    AnimationGraphSystem::SetParameter(driven, "turn", 0.25);
    const auto parameters = driven.parameters;
    const std::uint64_t before = StateHash::Compute(registry);
    pictureOf(panel, registry, entity);
    pictureOf(panel, registry, entity);
    CHECK(driven.parameters == parameters && driven.layers.empty() && driven.graphPath == file.generic_string());
    CHECK_EQ(StateHash::Compute(registry), before);
}

// ---- a graph file is an asset ----------------------------------------------------------------------------------------------------

// As a surface table is: it gets an identity, a scene carries it beside the path, and a renamed file is found again by the scene saved before
// and by the one that is open.
void testAGraphFileIsAnAssetThatKeepsItsIdentityThroughARename() {
    CHECK(AssetDatabase::IsAssetPath("assets/anim/walker.animgraph") && AssetDatabase::IsAssetPath("Walker.ANIMGRAPH"));
    const fs::path root = scratch("identity");
    const std::string first = AssetDatabase::NormalisePath((root / "walker.animgraph").generic_string());
    const std::string renamed = AssetDatabase::NormalisePath((root / "runner.animgraph").generic_string());
    std::ofstream(first, std::ios::binary) << benderGraph();

    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity).tag = "walker";
    registry.emplace<AnimationGraphComponent>(entity).graphPath = first;
    AssetDatabase& database = AssetDatabase::Instance();
    database.Clear();
    const std::string before = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(before.find("AssetGuid") == std::string::npos, "with no identity the scene is written as it always was");

    CHECK(database.Import(root.generic_string()).minted == 1);
    const std::string guid = database.GuidForPath(first);
    const std::string saved = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(!guid.empty() && saved.find("\"AssetGuid\": \"" + guid + "\"") != std::string::npos, "the scene carries the graph's identity");

    fs::rename(first, renamed);
    const auto again = database.Import(root.generic_string());
    CHECK_MSG(again.adopted == 1 && again.moved.size() == 1, "the renamed graph is adopted by its contents");
    entt::registry loaded;
    const SerializationResult result = SceneSerializer::DeserializeFromString(loaded, saved);
    CHECK_MSG(result.ok, result.message);
    const entt::entity found = tagged(loaded, "walker");
    CHECK_MSG(found != entt::null && loaded.get<AnimationGraphComponent>(found).graphPath == renamed,
              "a scene saved before the rename finds the graph at its new name");
    CHECK(RepointAssets(registry, nullptr, again.moved).componentFields == 1);
    CHECK(registry.get<AnimationGraphComponent>(entity).graphPath == renamed);
    database.Clear();
}

// The content browser carries it, the inspector's Graph box and the file fields take it.
void testAGraphFileIsDraggedFromTheContentBrowserOntoTheGraphBox() {
    const char* carried = DragPayloadFor("anim/walker.animgraph");
    CHECK_MSG(carried != nullptr && std::string(carried) == "SUPERSONIC_ANIMGRAPH", "the content browser carries a graph file");
    bool taken = false;
    for (const char* type : FileFieldPayloads()) taken = taken || (carried != nullptr && std::string(type) == carried);
    CHECK_MSG(taken, "and a field that names a project file takes it");

    HeadlessUi context;
    entt::registry registry;
    const entt::entity entity = registry.create();
    auto& driven = registry.emplace<AnimationGraphComponent>(entity);
    driven.graphPath = "graphs/old.animgraph";
    driven.layers.push_back(at("Bending", 0.5));
    const char* payloadType = nullptr;
    std::string payload;
    ImGuiID hovered = 0;
    const auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(500.0f, 900.0f));
        ImGui::Begin("Driven");
        AnimationGraphInspector::Draw(registry, entity, nullptr);
        ImGui::End();
        if (payloadType != nullptr && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceExtern)) {
            ImGui::SetDragDropPayload(payloadType, payload.c_str(), payload.size() + 1);
            ImGui::EndDragDropSource();
        }
        hovered = ImGui::GetCurrentContext()->HoveredId;
        ImGui::Render();
    };
    for (int i = 0; i < 3; ++i) frame();
    const ImGuiWindow* window = ImGui::FindWindowByName("Driven");
    CHECK(window != nullptr);
    if (window == nullptr) return;
    const ImGuiID box = ImHashStr("Graph", 0, window->ID);
    bool pointed = false;
    for (float y = 0.0f; y < 300.0f && !pointed; y += 4.0f) {
        ImGui::GetIO().AddMousePosEvent(40.0f, y);
        frame();
        pointed = hovered == box;
    }
    CHECK_MSG(pointed, "the Graph box");
    if (!pointed) return;
    const ImVec2 over = ImGui::GetIO().MousePos;
    const auto drop = [&](const char* type, const std::string& path) {
        ImGui::GetIO().AddMousePosEvent(1100.0f, 1100.0f);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        payloadType = type;
        payload = path;
        frame();
        frame();
        ImGui::GetIO().AddMousePosEvent(over.x, over.y);
        frame();
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frame();
        frame();
        payloadType = nullptr;
        frame();
    };
    drop("SUPERSONIC_TEXTURE", "drop/picture.png");
    CHECK_MSG(registry.get<AnimationGraphComponent>(entity).graphPath == "graphs/old.animgraph", "the control: a picture is not a graph");
    CHECK(!registry.get<AnimationGraphComponent>(entity).layers.empty());
    drop("SUPERSONIC_ANIMGRAPH", "drop/walker.animgraph");
    CHECK_MSG(registry.get<AnimationGraphComponent>(entity).graphPath == "drop/walker.animgraph", registry.get<AnimationGraphComponent>(entity).graphPath);
    CHECK_MSG(registry.get<AnimationGraphComponent>(entity).layers.empty(), "another graph starts from its entry states");
}

// The scene a person looks at (tests/smoke/animgraph.scene): two benders, the left one on the tick, whose graph goes round by itself.
void testTheSmokeSceneGoesRoundItsGraph() {
    std::uint64_t first = 0;
    for (int run = 0; run < 2; ++run) {
        restProcess();
        std::uint64_t hash = 0;
        {
            SimulationHost host(headlessOptions("tests/smoke/animgraph.scene"));
            std::vector<std::string> states;
            for (int i = 0; i < 300; ++i) {
                host.RunFrames(1);
                const entt::entity sim = tagged(host.Registry(), "Simulated graph bender");
                if (sim == entt::null) break;
                const auto& driven = host.Registry().get<AnimationGraphComponent>(sim);
                const std::string now = L(driven).state;
                if (states.empty() || states.back() != now) states.push_back(now);
            }
            CHECK_MSG(states.size() >= 3 && states[0] == "Bending" && states[1] == "Twisting" && states[2] == "Bending",
                      std::to_string(states.size()) + " states");
            const entt::entity frame = tagged(host.Registry(), "Frame graph bender");
            CHECK(frame != entt::null && !host.Registry().get<AnimationGraphComponent>(frame).graphPath.empty());
            hash = host.Hash();
        }
        restProcess();
        if (run == 0) first = hash;
        else CHECK_EQ(hash, first);
    }
}

void runTests() {
    const ::test::OwnTempFolder ownTemp("animgraph");
    testAFullGraphReads();
    testEveryFaultNamesItsLine();
    testTheShapeFaultsAreRefused();
    testTheDigestIsOfWhatTheGraphSays();
    testTheLibraryKeepsTheLastGraphThatLoaded();
    testTheOneDimensionalWeightsAreTheTwoNeighbours();
    testTheTwoDimensionalWeightsAreGradientBands();
    testABlendSpaceMixesItsClips();
    testABlendNearTheHalfTurnDoesNotSnapWhenASampleFades();
    testJointsTheMaskDoesNotReachAreTheBaseBitForBit();
    testAnAdditiveLayerAddsWhatItsClipChangedSinceItsFirstFrame();
    testACrossFadeIsBetweenTheTwoStates();
    testTheFirstStepEntersTheEntryStateAndThePhaseAdvances();
    testABlendSharesOnePhaseOverTheWeightedLength();
    testSpeedsMultiplyAndNoneIsNegative();
    testEveryComparisonIsTheOneItSays();
    testATransitionNeedsEveryConditionAndTheFirstInFileOrderWins();
    testATriggerIsUsedOnce();
    testAFadeRunsItsLengthAndIsNotInterrupted();
    testAnExitTimeWaitsForItsPhase();
    testAnExitTimeCrossedWhileFadingInIsTaken();
    testKeysAndTheEndOfAOnceOnlyStateAreReported();
    testAStateTheGraphLostIsTheEntryAndBetweenTwoStepsIsTheirMiddle();
    testTwoRunsOfTheSameStepsAreTheSameBits();
    testAGraphIsSavedWithItsSceneAndOnlyWhatWasAuthored();
    testASceneSaysABoolAsTrueOrFalse();
    testARuntimeSaveHasARuleForTheComponent();
    testTheClipsAGraphNamesThatTheRigLacksAreListed();
    testAnAnimatorWithAGraphIsPosedByItsGraph();
    testAGraphAnimatorHeedsPlayingAndSpeed();
    testAFrameListsTheStatesEnteredAndTheKeysCrossed();
    testAGraphThatCannotBeReadLeavesTheBindPose();
    testTheTickStepsAGraphAndTheFrameDoesNot();
    testTheTickQueryPosesAGraphAsThePictureDoes();
    testTheTickPictureIsDrawnBetweenTheLastTwoTicks();
    testOnlyASimulatedGraphIsHashed();
    testAHeadlessHostTicksAGraph();
    testAReplayReproducesATickedGraph();
    testARuntimeSlotCarriesATickedGraphMidFade();
    testTheInspectorsLinesSayWhatTheGraphSays();
    testTheInspectorListsAGraphAndAFrameChangesNothing();
    testAGraphFileIsAnAssetThatKeepsItsIdentityThroughARename();
    testAGraphFileIsDraggedFromTheContentBrowserOntoTheGraphBox();
    testTheSmokeSceneGoesRoundItsGraph();
}

} // namespace

TEST_MAIN("animgraph", 475)
