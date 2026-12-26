#pragma once

// The running half of an animation graph (HP13): the component, the state machine's step and the pose. core/AnimationGraph.hpp is the
// asset.
//
// An entity with an AnimationGraphComponent whose path is not empty is posed by its graph instead of by its AnimatorComponent's clip,
// whose `simulated`, `speed` and `playing` still apply (`clipName` and `time` are ignored). On a frame-clocked animator the graph is
// presentation: it runs in AnimationSystem::Advance, is not in the state hash and is not saved. On a `simulated` one it runs on the tick
// (SimAnimationSystem::Tick), is hashed and checkpointed, and a replay plays it again.
//
// The step is a pure function of the graph, the clips' lengths, the parameters and the layer states, and the pose a pure function of the
// graph, the rig and the same: both use + - * / and sqrt alone, and the tick's normalised-lerp sampler (HP5), so both give the same bits
// on every platform.
//
// Joints a layer's mask and weight do not reach are not written by it: they are the layer below's, bit for bit.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <entt/entt.hpp>

#include "core/AnimationEvents.hpp"
#include "core/AnimationGraph.hpp"
#include "core/AnimationSystem.hpp"

namespace Supersonic {

// Where one layer is. `phase` counts laps of the current state since it was entered (the sample wraps it for a loop and holds it at 1 for a
// state that plays once), so a blend of clips of different lengths stays in step.
struct AnimationGraphLayerState {
    std::string state;      // "" before the first step: the layer's entry state
    std::string from;       // the state fading out, "" when none
    double phase{0.0};
    double fromPhase{0.0};
    double elapsed{0.0};    // seconds into the cross-fade
    double duration{0.0};   // its length
    double entered{0.0};    // the phase the state was entered at, while it is fading in (0 otherwise): the fade ends, the exit times
                            // the state went past meanwhile are still reached
};

// What one layer advanced over in the last step, for root motion (core/RootMotion.hpp): the state in front over the phases `from` to `to`,
// and the one fading out over `oldFrom` to `oldTo`; `mix` is the front state's share at the end of the step. Runtime only, in no hash and no
// checkpoint: a tick writes it in the step that reads it, and a tick that steps nothing leaves it empty.
struct AnimationGraphStretch {
    int state{-1};
    double from{0.0};
    double to{0.0};
    int old{-1};  // -1: nothing is fading out
    double oldFrom{0.0};
    double oldTo{0.0};
    double mix{1.0};
};

struct AnimationGraphComponent {
    std::string graphPath;  // authored
    // The values that differ from the graph's defaults (authored, and set while running), sorted by name. A trigger is here while it is
    // set and not used.
    std::vector<std::pair<std::string, double>> parameters;

    // Runtime.
    std::vector<AnimationGraphLayerState> layers;    // as many as the graph's, after its first step
    std::vector<AnimationGraphLayerState> previous;  // the step before, for the picture between two ticks (presentation)
    std::vector<AnimationGraphStretch> moved;        // what the last step advanced, a layer
    bool warnedMissing{false};
    std::uint64_t checkedClips{0};  // the graph's digest whose clip names were last looked for in the rig
};

struct AnimationGraphEvent {
    enum Kind : std::uint8_t { Entered, Key, Finished };
    Kind kind{Entered};
    std::size_t layer{0};
    std::string state;  // the layer's state
    std::string name;   // Key: the key's name
    std::string clipName;  // Key and Finished: the clip
    float time{0.0f};   // Key: its time in the clip
};

class AnimationGraphSystem {
public:
    // A value by name (a number; 0 or 1 for a Bool; 1 sets a Trigger). A value that is not finite is refused.
    static void SetParameter(AnimationGraphComponent& component, const std::string& name, double value);
    // False when the name was never set.
    static bool FindParameter(const AnimationGraphComponent& component, const std::string& name, double& value);
    // The value a condition or a blend reads: what was set, else the default.
    static double ParameterValue(const AnimationGraph& graph, const AnimationGraphComponent& component, int index);

    // The clips the graph's states name that `clips` has none of, each once, in the order the graph names them. Such a sample gives nothing
    // to its blend.
    static std::vector<std::string> MissingClips(const AnimationGraph& graph, const std::vector<AnimationClip>& clips);

    // The frame's event list entry for one of a step's: a key and a finish as a clip's own, a state entered as GraphState.
    static AnimationEvent ToAnimationEvent(entt::entity entity, const AnimationGraphEvent& event);

    // The weights of a state's samples now (one of 1 for a Clip, none for an empty state).
    static void StateWeights(const AnimationGraph& graph, const AnimationGraphComponent& component, const AnimGraphState& state,
                             std::vector<double>& weights);

    // One step of `dt` seconds at `speed` (a negative speed is 0): cross-fades move on, phases advance, and a layer that is not fading
    // takes the first transition whose conditions and exit time are met. Triggers a taken transition read are cleared after every layer
    // has looked. `events` (may be null) is appended to. A dt that is not above 0 changes nothing.
    static void Step(const AnimationGraph& graph, const std::vector<AnimationClip>& clips, AnimationGraphComponent& component, double speed,
                     double dt, std::vector<AnimationGraphEvent>* events);

    // Called on every clip pose a graph samples, before it is mixed: `clip` at `time` seconds (core/RootMotion.hpp takes the root's motion
    // out of it).
    using SampleFilter = std::function<void(const AnimationClip& clip, float time, std::vector<JointPose>& pose)>;

    // The pose at the layer states given (the component's own, or between two of them), over the whole rig; `needed` (may be null) limits
    // the sampling to the marked joints, and the others are the rest pose's.
    static void Pose(const AnimationGraph& graph, const Skeleton& skeleton, const std::vector<AnimationClip>& clips,
                     const AnimationGraphComponent& component, const std::vector<AnimationGraphLayerState>& layers, std::vector<JointPose>& out,
                     const std::vector<std::uint8_t>* needed = nullptr, const SampleFilter* filter = nullptr);

    // A clip's motion over a stretch of its unwrapped clock (seconds): a turn about +Y and an offset, both zero for a clip that moves nothing.
    using ClipTravel = std::function<void(const AnimationClip& clip, double from, double to, bool loop, float& yaw, glm::vec3& offset)>;

    // The motion of joint `joint` that the last step (`component.moved`) made, mixed as the pose is for that joint: each sample of a state by
    // its weight, a cross-fade by its share, an override layer by its weight and its mask on the joint, an additive layer not at all. False,
    // with nothing moved, when no layer that reaches the joint played a clip.
    static bool Travel(const AnimationGraph& graph, const Skeleton& skeleton, const std::vector<AnimationClip>& clips,
                       const AnimationGraphComponent& component, std::size_t joint, const ClipTravel& travel, float& yaw, glm::vec3& offset);

    // The layer states `alpha` of the way from the previous step to the last one, for a picture drawn between two ticks: a layer whose
    // state or fade changed in that step is taken as it now is.
    static std::vector<AnimationGraphLayerState> Between(const AnimationGraphComponent& component, float alpha);
};

} // namespace Supersonic
