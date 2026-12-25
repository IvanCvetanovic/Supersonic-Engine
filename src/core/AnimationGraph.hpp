#pragma once

// An animation graph (HP13): parameters, layers of states with conditional transitions, 1D and 2D blend spaces and joint masks.
//
// A graph is a JSON asset (`.animgraph`) and holds no entity state: it says which clips to mix and when, and core/AnimationGraphSystem.hpp
// runs it for an entity. An error in the file names the line it is on, and a reload that fails keeps the last graph that loaded.
//
//     { "Version": 1,
//       "Parameters": [ { "Name": "speed", "Type": "Float", "Default": 0 }, { "Name": "jump", "Type": "Trigger" } ],
//       "Layers": [ { "Name": "Base", "Entry": "Move",
//           "States": [ { "Name": "Move", "Blend1D": { "Parameter": "speed", "Points": [ { "Clip": "Idle", "At": 0 }, { "Clip": "Run", "At": 4 } ] } },
//                       { "Name": "Jump", "Clip": "Jump", "Loop": false } ],
//           "Transitions": [ { "From": "*", "To": "Jump", "When": [ { "Param": "jump" } ], "Duration": 0.1 },
//                            { "From": "Jump", "To": "Move", "ExitTime": 0.9, "Duration": 0.2 } ] } ] }
//
// Layers after the first may have "Weight", "WeightParameter", "Mode" ("Override" or "Additive") and a "Mask" of subtree roots; the first is
// the whole body. A state has a "Clip", a "Blend1D", a "Blend2D" ("X", "Y", "Points" with "At": [x, y]) or nothing, and may have "Speed",
// "SpeedParameter" and "Loop". A transition is taken when its "When" conditions all hold and its "ExitTime" is reached.

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

namespace Supersonic {

// What a graph may hold, so that a hostile or broken file cannot make one of any size.
inline constexpr size_t kMaxGraphParameters = 64;
inline constexpr size_t kMaxGraphLayers = 8;
inline constexpr size_t kMaxGraphStates = 64;      // in one layer
inline constexpr size_t kMaxGraphSamples = 16;     // in one blend space
inline constexpr size_t kMaxGraphTransitions = 256; // in one layer
inline constexpr size_t kMaxGraphConditions = 8;   // in one transition
inline constexpr size_t kMaxGraphMask = 128;       // in one layer

enum class AnimGraphParamType : std::uint8_t { Float, Int, Bool, Trigger };

struct AnimGraphParameter {
    std::string name;
    AnimGraphParamType type{AnimGraphParamType::Float};
    double defaultValue{0.0};  // a Bool's is 0 or 1; a Trigger's is 0
};

// Set is the trigger's condition: it holds while the trigger has been set and not yet used.
enum class AnimGraphCompare : std::uint8_t { Greater, Less, GreaterEqual, LessEqual, Equal, NotEqual, Set };

struct AnimGraphCondition {
    int parameter{-1};
    AnimGraphCompare op{AnimGraphCompare::Set};
    double value{0.0};
};

struct AnimGraphSample {
    std::string clip;
    glm::dvec2 at{0.0};  // a 1D blend uses x alone
};

enum class AnimGraphMotion : std::uint8_t { None, Clip, Blend1D, Blend2D };

struct AnimGraphState {
    std::string name;
    AnimGraphMotion motion{AnimGraphMotion::None};
    std::vector<AnimGraphSample> samples;  // one for a Clip
    int parameterX{-1};
    int parameterY{-1};
    double speed{1.0};
    int speedParameter{-1};
    bool loop{true};
};

struct AnimGraphTransition {
    int from{-1};          // -1: from any state
    int to{0};
    double duration{0.0};  // seconds of cross-fade
    double exitTime{-1.0}; // a phase in (0, 1]; negative: none
    double startPhase{0.0};
    std::vector<AnimGraphCondition> when;
};

struct AnimGraphMaskEntry {
    std::string joint;  // the root of a subtree
    float weight{1.0f};
};

enum class AnimGraphLayerMode : std::uint8_t { Override, Additive };

struct AnimGraphLayer {
    std::string name;
    float weight{1.0f};
    int weightParameter{-1};
    AnimGraphLayerMode mode{AnimGraphLayerMode::Override};
    std::vector<AnimGraphMaskEntry> mask;  // empty: every joint, at weight 1
    int entry{0};
    std::vector<AnimGraphState> states;
    std::vector<AnimGraphTransition> transitions;

    // -1 for a name no state has.
    int findState(const std::string& stateName) const;
};

struct AnimationGraph {
    std::vector<AnimGraphParameter> parameters;
    std::vector<AnimGraphLayer> layers;

    int findParameter(const std::string& parameterName) const;
    // A digest of what the graph says (not of the file's spaces), for the state hash and the checkpoint.
    std::uint64_t digest() const;
};

struct AnimationGraphParse {
    bool ok{false};
    int line{0};        // of the fault, from 1
    std::string error;  // "" when ok
    AnimationGraph graph;
};

// Pure: no file, no log.
AnimationGraphParse ParseAnimationGraph(const std::string& text);

// The weights of a blend space's points for a place in it, one a point, summing to 1 (empty for no points). Closed forms in + - * /.
// 1D: the points in increasing order, linear between the two the place is between, the end one outside them. 2D: Cartesian gradient
// bands - a point's weight is the least, over every other point, of 1 - (p - pi).(pj - pi) / |pj - pi|^2 held in [0, 1], and the
// weights are then normalised; a place on a point is that point alone. A place that is not a number is the first point.
void BlendWeights1D(const std::vector<double>& points, double at, std::vector<double>& weights);
void BlendWeights2D(const std::vector<glm::dvec2>& points, const glm::dvec2& at, std::vector<double>& weights);

// Every graph a registry has asked for, loaded once. It lives in the registry's context (For), so a scene load keeps it.
class AnimationGraphLibrary {
public:
    // A context entry is an entt::any, which copies what says it can be copied: this cannot (its graphs are held by pointer).
    AnimationGraphLibrary() = default;
    AnimationGraphLibrary(const AnimationGraphLibrary&) = delete;
    AnimationGraphLibrary& operator=(const AnimationGraphLibrary&) = delete;
    AnimationGraphLibrary(AnimationGraphLibrary&&) = default;
    AnimationGraphLibrary& operator=(AnimationGraphLibrary&&) = default;

    static AnimationGraphLibrary& For(entt::registry& registry);
    static const AnimationGraphLibrary* Find(const entt::registry& registry);

    // The graph at `path`, read the first time it is asked for. nullptr when it did not load (ErrorOf says why); that answer is kept, and
    // logged once, until a Reload. The pointer is good until the next Reload.
    const AnimationGraph* Acquire(const std::string& path);

    // A graph from text under a key, for a program that builds its graphs and for tests. False, with ErrorOf(key), for a bad one.
    bool Insert(const std::string& key, const std::string& text);

    // Reads `path` again. True when a new graph replaced what was there; a file that no longer loads keeps the graph that did.
    bool Reload(const std::string& path);
    // Reload, for a path that has been asked for (whether it loaded or not, so that a broken file that is fixed is read); false otherwise.
    bool ReloadIfAsked(const std::string& path);
    // The digest of a graph's content for the state hash, read now if it was not (the same answer cold or warm); 0 when it cannot be read.
    static std::uint64_t ContentDigest(const entt::registry& registry, const std::string& path);

    // 0 for a path with no graph.
    std::uint64_t DigestOf(const std::string& path) const;
    // "path:line: what" of the last load that failed, "" when the last one did not.
    std::string ErrorOf(const std::string& path) const;

private:
    struct Slot {
        bool loaded{false};
        AnimationGraph graph;
        std::uint64_t digest{0};
        std::string error;
    };
    bool apply(const std::string& path, const std::string& text, Slot& slot);

    // Held by pointer so that a graph's address does not move as the map grows.
    std::unordered_map<std::string, std::unique_ptr<Slot>> m_slots;
};

} // namespace Supersonic
