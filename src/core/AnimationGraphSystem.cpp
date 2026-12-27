#include "core/AnimationGraphSystem.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <glm/gtc/quaternion.hpp>

#include "core/ClipEvents.hpp"
#include "core/EventQueue.hpp"

namespace Supersonic {

namespace {

const AnimationClip* findClip(const std::vector<AnimationClip>& clips, const std::string& name) {
    for (const AnimationClip& clip : clips) {
        if (clip.name == name) return &clip;
    }
    return nullptr;
}

// A state's samples that the rig has a clip for, with their weights.
struct Mixed {
    const AnimationClip* clip{nullptr};
    double weight{0.0};
};

std::vector<Mixed> mixOf(const AnimationGraph& graph, const AnimationGraphComponent& component, const std::vector<AnimationClip>& clips,
                         const AnimGraphState& state) {
    std::vector<double> weights;
    AnimationGraphSystem::StateWeights(graph, component, state, weights);
    std::vector<Mixed> out;
    for (size_t i = 0; i < weights.size() && i < state.samples.size(); ++i) {
        if (!(weights[i] > 0.0)) continue;
        if (const AnimationClip* clip = findClip(clips, state.samples[i].clip)) out.push_back({clip, weights[i]});
    }
    return out;
}

// The phase a clip is sampled at: a looping state's laps wrapped, a once-only state's held at its end.
double wrapped(const AnimGraphState& state, double phase) {
    if (!state.loop) return std::clamp(phase, 0.0, 1.0);
    return phase - std::floor(phase);
}

// One clip's pose at `phase` of its own length, through the caller's filter.
void sampleOne(const Skeleton& skeleton, const AnimationClip& clip, double phase, const std::vector<std::uint8_t>* needed,
               const AnimationGraphSystem::SampleFilter* filter, std::vector<JointPose>& out) {
    const float time = static_cast<float>(phase * static_cast<double>(clip.duration));
    AnimationSystem::SamplePoseDet(skeleton, clip, time, out, needed);
    if (filter != nullptr) (*filter)(clip, time, out);
}

// The mix at `phase` of each clip's own length. One clip is that clip's pose to the bit.
void sampleMix(const Skeleton& skeleton, const std::vector<Mixed>& mix, double phase, const std::vector<std::uint8_t>* needed,
               const AnimationGraphSystem::SampleFilter* filter, std::vector<JointPose>& scratch, std::vector<JointPose>& out) {
    sampleOne(skeleton, *mix.front().clip, phase, needed, filter, out);
    if (mix.size() == 1) return;

    double total = 0.0;
    size_t heaviest = 0;
    for (size_t i = 0; i < mix.size(); ++i) {
        total += mix[i].weight;
        if (mix[i].weight > mix[heaviest].weight) heaviest = i;
    }
    // q and -q are one orientation: every sample is taken on the side of the heaviest one's, or the sum would cancel. The heaviest, not
    // the first, so that a sample whose weight goes to nothing takes nothing with it.
    std::vector<glm::quat> reference(out.size());
    if (heaviest != 0) sampleOne(skeleton, *mix[heaviest].clip, phase, needed, filter, scratch);
    const float first = static_cast<float>(mix.front().weight / total);
    for (size_t j = 0; j < out.size(); ++j) {
        reference[j] = heaviest != 0 ? scratch[j].rotation : out[j].rotation;
        const float side = glm::dot(out[j].rotation, reference[j]) < 0.0f ? -first : first;
        out[j].translation *= first;
        out[j].scale *= first;
        out[j].rotation = out[j].rotation * side;
    }
    for (size_t i = 1; i < mix.size(); ++i) {
        sampleOne(skeleton, *mix[i].clip, phase, needed, filter, scratch);
        const float w = static_cast<float>(mix[i].weight / total);
        for (size_t j = 0; j < out.size(); ++j) {
            out[j].translation += scratch[j].translation * w;
            out[j].scale += scratch[j].scale * w;
            const float side = glm::dot(scratch[j].rotation, reference[j]) < 0.0f ? -w : w;
            out[j].rotation = out[j].rotation + scratch[j].rotation * side;
        }
    }
    for (size_t j = 0; j < out.size(); ++j) {
        const float length = std::sqrt(glm::dot(out[j].rotation, out[j].rotation));
        out[j].rotation = length > 1.0e-6f ? out[j].rotation * (1.0f / length) : reference[j];
    }
}

// What a layer gives: a pose and, for an additive layer, the same mix at its clips' first frames; how much of the layer it is (a fade
// to or from an empty state).
struct LayerPose {
    bool any{false};
    float weight{1.0f};
    std::vector<JointPose> pose;
    std::vector<JointPose> reference;
};

LayerPose poseOfLayer(const AnimationGraph& graph, const Skeleton& skeleton, const std::vector<AnimationClip>& clips,
                      const AnimationGraphComponent& component, const AnimGraphLayer& layer, const AnimationGraphLayerState* at,
                      const std::vector<std::uint8_t>* needed, const AnimationGraphSystem::SampleFilter* filter) {
    const bool additive = layer.mode == AnimGraphLayerMode::Additive;
    int current = at != nullptr ? layer.findState(at->state) : -1;
    double phase = at != nullptr ? at->phase : 0.0;
    int fading = -1;
    if (current < 0) {
        current = layer.entry;
        phase = 0.0;
    } else if (!at->from.empty() && at->duration > 0.0) {
        fading = layer.findState(at->from);
    }

    std::vector<JointPose> scratch;
    const auto sample = [&](int index, double p, std::vector<JointPose>& pose, std::vector<JointPose>& reference) {
        const AnimGraphState& state = layer.states[static_cast<size_t>(index)];
        const std::vector<Mixed> mix = mixOf(graph, component, clips, state);
        if (mix.empty()) return false;
        sampleMix(skeleton, mix, wrapped(state, p), needed, filter, scratch, pose);
        if (additive) sampleMix(skeleton, mix, 0.0, needed, filter, scratch, reference);
        return true;
    };

    LayerPose out;
    out.any = sample(current, phase, out.pose, out.reference);
    if (fading < 0) return out;

    std::vector<JointPose> oldPose;
    std::vector<JointPose> oldReference;
    const bool old = sample(fading, at->fromPhase, oldPose, oldReference);
    const float a = static_cast<float>(std::clamp(at->elapsed / at->duration, 0.0, 1.0));
    std::vector<JointPose> blended;
    if (old && out.any) {
        AnimationSystem::BlendPosesDet(oldPose, out.pose, a, blended);
        out.pose.swap(blended);
        if (additive) {
            AnimationSystem::BlendPosesDet(oldReference, out.reference, a, blended);
            out.reference.swap(blended);
        }
    } else if (old) {
        out.any = true;
        out.weight = 1.0f - a;
        out.pose.swap(oldPose);
        out.reference.swap(oldReference);
    } else {
        out.weight = a;
    }
    return out;
}

// The weight each joint has in a layer: that of the nearest listed joint at or above it, else nothing (every joint with no mask).
std::vector<float> maskOf(const Skeleton& skeleton, const AnimGraphLayer& layer) {
    std::vector<float> out(skeleton.joints.size(), layer.mask.empty() ? 1.0f : 0.0f);
    if (layer.mask.empty()) return out;
    for (size_t j = 0; j < skeleton.joints.size(); ++j) {
        const Joint& joint = skeleton.joints[j];
        if (joint.parent >= 0 && static_cast<size_t>(joint.parent) < j) out[j] = out[static_cast<size_t>(joint.parent)];
        for (const AnimGraphMaskEntry& entry : layer.mask) {
            if (entry.joint == joint.name) out[j] = entry.weight;
        }
    }
    return out;
}

bool sameBits(const JointPose& a, const JointPose& b) {
    return std::memcmp(&a.translation, &b.translation, sizeof a.translation) == 0 &&
           std::memcmp(&a.rotation, &b.rotation, sizeof a.rotation) == 0 && std::memcmp(&a.scale, &b.scale, sizeof a.scale) == 0;
}

void overrideJoint(JointPose& out, const JointPose& layer, float m) {
    if (m >= 1.0f) {
        out = layer;
        return;
    }
    out.translation = glm::mix(out.translation, layer.translation, m);
    out.rotation = AnimationSystem::Nlerp(out.rotation, layer.rotation, m);
    out.scale = glm::mix(out.scale, layer.scale, m);
}

// The change from the reference to the layer's pose, `m` of it, on top of what is there. A joint the layer's clips did not move is not
// written.
void addJoint(JointPose& out, const JointPose& layer, const JointPose& reference, float m) {
    if (sameBits(layer, reference)) return;
    out.translation += (layer.translation - reference.translation) * m;
    const glm::quat change = glm::conjugate(reference.rotation) * layer.rotation;
    out.rotation = glm::normalize(out.rotation * AnimationSystem::Nlerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), change, m));
    glm::vec3 ratio(1.0f);
    for (int axis = 0; axis < 3; ++axis) {
        if (reference.scale[axis] != 0.0f) ratio[axis] = layer.scale[axis] / reference.scale[axis];
    }
    out.scale *= glm::mix(glm::vec3(1.0f), ratio, m);
}

// How much of layer `l` there is: all of the first, its weight times its parameter (held in [0, 1]) for the others.
float layerWeight(const AnimationGraph& graph, const AnimationGraphComponent& component, size_t l) {
    if (l == 0) return 1.0f;
    const AnimGraphLayer& layer = graph.layers[l];
    float weight = layer.weight;
    if (layer.weightParameter >= 0) {
        weight *= static_cast<float>(std::clamp(AnimationGraphSystem::ParameterValue(graph, component, layer.weightParameter), 0.0, 1.0));
    }
    return weight;
}

double speedOf(const AnimationGraph& graph, const AnimationGraphComponent& component, const AnimGraphState& state, double speed) {
    double rate = std::max(speed, 0.0) * state.speed;
    if (state.speedParameter >= 0) rate *= std::max(AnimationGraphSystem::ParameterValue(graph, component, state.speedParameter), 0.0);
    return rate;
}

// How long one lap of a state takes at speed 1: its clips' lengths by their weights, so a blend of a walk and a run stays in step. A
// state with no clip the rig has turns over once a second.
double lengthOf(const std::vector<Mixed>& mix) {
    double sum = 0.0;
    double total = 0.0;
    for (const Mixed& m : mix) {
        sum += m.weight * static_cast<double>(m.clip->duration);
        total += m.weight;
    }
    const double length = total > 0.0 ? sum / total : 0.0;
    return length > 0.0 ? length : 1.0;
}

// The keys and the end of the heaviest clip of a state, going from one phase to another.
void report(const AnimGraphState& state, const std::vector<Mixed>& mix, std::size_t layer, double before, double after,
            std::vector<AnimationGraphEvent>& events) {
    if (mix.empty()) return;
    const Mixed* heaviest = &mix.front();
    for (const Mixed& m : mix) {
        if (m.weight > heaviest->weight) heaviest = &m;
    }
    const AnimationClip& clip = *heaviest->clip;
    const double length = static_cast<double>(clip.duration);
    std::vector<std::uint32_t> keys;
    const ClipEvents::CrossResult crossed =
        ClipEvents::CrossedBetween(clip.events, clip.duration, state.loop, before * length, after * length, keys);
    for (const std::uint32_t key : keys) {
        events.push_back({AnimationGraphEvent::Key, layer, state.name, clip.events[key].name, clip.name, clip.events[key].time});
    }
    if (!state.loop && crossed.reachedEnd) events.push_back({AnimationGraphEvent::Finished, layer, state.name, {}, clip.name, clip.duration});
}

bool holds(const AnimGraphCondition& condition, double value) {
    switch (condition.op) {
    case AnimGraphCompare::Greater: return value > condition.value;
    case AnimGraphCompare::Less: return value < condition.value;
    case AnimGraphCompare::GreaterEqual: return value >= condition.value;
    case AnimGraphCompare::LessEqual: return value <= condition.value;
    case AnimGraphCompare::Equal: return value == condition.value;
    case AnimGraphCompare::NotEqual: return value != condition.value;
    case AnimGraphCompare::Set: return value != 0.0;
    }
    return false;
}

// Whether a looping state's phase went past its exit time in this step, on any lap; a once-only one stays past it.
bool exitReached(const AnimGraphState& state, double exitTime, double before, double after) {
    if (exitTime < 0.0) return true;
    if (!state.loop) return after >= exitTime;
    return std::floor(after - exitTime) > std::floor(before - exitTime);
}

} // namespace

std::vector<std::string> AnimationGraphSystem::MissingClips(const AnimationGraph& graph, const std::vector<AnimationClip>& clips) {
    std::vector<std::string> missing;
    for (const AnimGraphLayer& layer : graph.layers) {
        for (const AnimGraphState& state : layer.states) {
            for (const AnimGraphSample& sample : state.samples) {
                if (findClip(clips, sample.clip) == nullptr && std::find(missing.begin(), missing.end(), sample.clip) == missing.end()) {
                    missing.push_back(sample.clip);
                }
            }
        }
    }
    return missing;
}

AnimationEvent AnimationGraphSystem::ToAnimationEvent(entt::entity entity, const AnimationGraphEvent& event) {
    AnimationEvent out;
    out.entity = entity;
    if (event.kind == AnimationGraphEvent::Entered) {
        out.kind = AnimationEvent::GraphState;
        out.name = event.state;
        out.frame = static_cast<std::uint32_t>(event.layer);
        out.nameId = EventQueue::NameId(out.name);
        return out;
    }
    out.kind = event.kind == AnimationGraphEvent::Key ? AnimationEvent::SkeletalKey : AnimationEvent::SkeletalFinished;
    out.clip = event.clipName;
    out.time = event.kind == AnimationGraphEvent::Key ? event.time : 0.0f;
    out.name = event.name;
    out.nameId = event.kind == AnimationGraphEvent::Key ? EventQueue::NameId(out.name) : 0u;
    return out;
}

void AnimationGraphSystem::SetParameter(AnimationGraphComponent& component, const std::string& name, double value) {
    if (name.empty() || !std::isfinite(value)) return;
    const auto at = std::lower_bound(component.parameters.begin(), component.parameters.end(), name,
                                     [](const auto& entry, const std::string& n) { return entry.first < n; });
    if (at != component.parameters.end() && at->first == name) at->second = value;
    else component.parameters.insert(at, {name, value});
}

bool AnimationGraphSystem::FindParameter(const AnimationGraphComponent& component, const std::string& name, double& value) {
    const auto at = std::lower_bound(component.parameters.begin(), component.parameters.end(), name,
                                     [](const auto& entry, const std::string& n) { return entry.first < n; });
    if (at == component.parameters.end() || at->first != name) return false;
    value = at->second;
    return true;
}

double AnimationGraphSystem::ParameterValue(const AnimationGraph& graph, const AnimationGraphComponent& component, int index) {
    if (index < 0 || static_cast<size_t>(index) >= graph.parameters.size()) return 0.0;
    const AnimGraphParameter& parameter = graph.parameters[static_cast<size_t>(index)];
    double value = parameter.defaultValue;
    FindParameter(component, parameter.name, value);
    return value;
}

void AnimationGraphSystem::StateWeights(const AnimationGraph& graph, const AnimationGraphComponent& component, const AnimGraphState& state,
                                        std::vector<double>& weights) {
    weights.clear();
    switch (state.motion) {
    case AnimGraphMotion::None: return;
    case AnimGraphMotion::Clip: weights.push_back(1.0); return;
    case AnimGraphMotion::Blend1D: {
        std::vector<double> points;
        for (const AnimGraphSample& sample : state.samples) points.push_back(sample.at.x);
        BlendWeights1D(points, ParameterValue(graph, component, state.parameterX), weights);
        return;
    }
    case AnimGraphMotion::Blend2D: {
        std::vector<glm::dvec2> points;
        for (const AnimGraphSample& sample : state.samples) points.push_back(sample.at);
        BlendWeights2D(points, {ParameterValue(graph, component, state.parameterX), ParameterValue(graph, component, state.parameterY)},
                       weights);
        return;
    }
    }
}

void AnimationGraphSystem::Step(const AnimationGraph& graph, const std::vector<AnimationClip>& clips, AnimationGraphComponent& component,
                                double speed, double dt, std::vector<AnimationGraphEvent>* events) {
    if (!(dt > 0.0)) return;
    component.layers.resize(graph.layers.size());
    component.previous = component.layers;
    component.moved.assign(graph.layers.size(), {});

    std::vector<int> usedTriggers;
    for (size_t l = 0; l < graph.layers.size(); ++l) {
        const AnimGraphLayer& layer = graph.layers[l];
        AnimationGraphLayerState& at = component.layers[l];
        int current = layer.findState(at.state);
        if (current < 0) {
            // The first step, or a graph that was edited under it.
            current = layer.entry;
            at = AnimationGraphLayerState{};
            at.state = layer.states[static_cast<size_t>(current)].name;
            if (events != nullptr) events->push_back({AnimationGraphEvent::Entered, l, at.state, {}, {}, 0.0f});
        }

        const bool wasFading = !at.from.empty();
        const double entered = at.entered;
        int fading = wasFading ? layer.findState(at.from) : -1;
        if (fading >= 0) at.elapsed += dt;
        if (fading < 0 || !(at.elapsed < at.duration)) {
            fading = -1;
            at.from.clear();
            at.fromPhase = 0.0;
            at.elapsed = 0.0;
            at.duration = 0.0;
            at.entered = 0.0;
        }

        const float weight = layerWeight(graph, component, l);

        const AnimGraphState& state = layer.states[static_cast<size_t>(current)];
        const std::vector<Mixed> mix = mixOf(graph, component, clips, state);
        const double before = at.phase;
        at.phase += dt * speedOf(graph, component, state, speed) / lengthOf(mix);
        if (!state.loop) at.phase = std::min(at.phase, 1.0);
        if (events != nullptr && weight > 0.0f) report(state, mix, l, before, at.phase, *events);
        AnimationGraphStretch& stretch = component.moved[l];
        stretch = {current, before, at.phase, -1, 0.0, 0.0, 1.0};

        if (fading >= 0) {
            const AnimGraphState& old = layer.states[static_cast<size_t>(fading)];
            const double oldBefore = at.fromPhase;
            at.fromPhase += dt * speedOf(graph, component, old, speed) / lengthOf(mixOf(graph, component, clips, old));
            if (!old.loop) at.fromPhase = std::min(at.fromPhase, 1.0);
            stretch.old = fading;
            stretch.oldFrom = oldBefore;
            stretch.oldTo = at.fromPhase;
            stretch.mix = std::clamp(at.elapsed / at.duration, 0.0, 1.0);
            continue;  // a cross-fade is not interrupted
        }

        // The first transition in the file that is ready. On the tick a fade ends, the exit times the state went past while it was
        // fading in count too.
        const double since = wasFading ? entered : before;
        for (const AnimGraphTransition& transition : layer.transitions) {
            if (transition.to == current || (transition.from >= 0 && transition.from != current)) continue;
            bool ready = exitReached(state, transition.exitTime, since, at.phase);
            for (const AnimGraphCondition& condition : transition.when) {
                ready = ready && holds(condition, ParameterValue(graph, component, condition.parameter));
            }
            if (!ready) continue;

            for (const AnimGraphCondition& condition : transition.when) {
                if (graph.parameters[static_cast<size_t>(condition.parameter)].type == AnimGraphParamType::Trigger) {
                    usedTriggers.push_back(condition.parameter);
                }
            }
            at.entered = 0.0;
            if (transition.duration > 0.0) {
                at.from = at.state;
                at.fromPhase = at.phase;
                at.duration = transition.duration;
                at.entered = transition.startPhase;
                // This step's time was the state left's: the one entered has not moved, and has none of the share yet. An instant
                // transition leaves the stretch as it is, which is the same thing.
                stretch = {transition.to, transition.startPhase, transition.startPhase, current, before, at.phase, 0.0};
            }
            at.elapsed = 0.0;
            at.state = layer.states[static_cast<size_t>(transition.to)].name;
            at.phase = transition.startPhase;
            if (events != nullptr) events->push_back({AnimationGraphEvent::Entered, l, at.state, {}, {}, 0.0f});
            break;
        }
    }

    // After every layer has looked, so that two layers can answer one trigger.
    for (const int used : usedTriggers) {
        const std::string& name = graph.parameters[static_cast<size_t>(used)].name;
        std::erase_if(component.parameters, [&name](const auto& entry) { return entry.first == name; });
    }
}

void AnimationGraphSystem::Pose(const AnimationGraph& graph, const Skeleton& skeleton, const std::vector<AnimationClip>& clips,
                                const AnimationGraphComponent& component, const std::vector<AnimationGraphLayerState>& layers,
                                std::vector<JointPose>& out, const std::vector<std::uint8_t>* needed, const SampleFilter* filter) {
    out.resize(skeleton.joints.size());
    for (size_t j = 0; j < skeleton.joints.size(); ++j) {
        out[j].translation = skeleton.joints[j].restTranslation;
        out[j].rotation = skeleton.joints[j].restRotation;
        out[j].scale = skeleton.joints[j].restScale;
    }

    for (size_t l = 0; l < graph.layers.size(); ++l) {
        const AnimGraphLayer& layer = graph.layers[l];
        const float weight = layerWeight(graph, component, l);
        if (l > 0 && !(weight > 0.0f)) continue;
        const LayerPose here =
            poseOfLayer(graph, skeleton, clips, component, layer, l < layers.size() ? &layers[l] : nullptr, needed, filter);
        if (!here.any) continue;
        if (l == 0) {
            // The base layer is the whole body; a fade to or from an empty state is from or to the rest pose.
            if (here.weight >= 1.0f) {
                out = here.pose;
            } else {
                for (size_t j = 0; j < out.size(); ++j) overrideJoint(out[j], here.pose[j], here.weight);
            }
            continue;
        }
        const std::vector<float> mask = maskOf(skeleton, layer);
        for (size_t j = 0; j < out.size(); ++j) {
            const float m = weight * here.weight * mask[j];
            if (!(m > 0.0f)) continue;  // left as it is, bit for bit
            if (layer.mode == AnimGraphLayerMode::Override) overrideJoint(out[j], here.pose[j], m);
            else addJoint(out[j], here.pose[j], here.reference[j], m);
        }
    }
}

bool AnimationGraphSystem::Travel(const AnimationGraph& graph, const Skeleton& skeleton, const std::vector<AnimationClip>& clips,
                                  const AnimationGraphComponent& component, std::size_t joint, const ClipTravel& travel, float& yaw,
                                  glm::vec3& offset) {
    yaw = 0.0f;
    offset = glm::vec3(0.0f);
    bool any = false;
    if (joint >= skeleton.joints.size()) return false;

    // One state over its stretch: each sample's clip over its own length, by the sample's weight.
    const auto stateTravel = [&](const AnimGraphState& state, double from, double to, float& outYaw, glm::vec3& outOffset) {
        outYaw = 0.0f;
        outOffset = glm::vec3(0.0f);
        const std::vector<Mixed> mix = mixOf(graph, component, clips, state);
        double total = 0.0;
        for (const Mixed& m : mix) total += m.weight;
        for (const Mixed& m : mix) {
            const double length = static_cast<double>(m.clip->duration);
            float clipYaw = 0.0f;
            glm::vec3 clipOffset(0.0f);
            travel(*m.clip, from * length, to * length, state.loop, clipYaw, clipOffset);
            const float share = static_cast<float>(m.weight / total);
            outYaw += clipYaw * share;
            outOffset += clipOffset * share;
        }
        return !mix.empty();
    };

    for (size_t l = 0; l < graph.layers.size() && l < component.moved.size(); ++l) {
        const AnimGraphLayer& layer = graph.layers[l];
        const AnimationGraphStretch& stretch = component.moved[l];
        // The first layer is the whole body; a later one reaches the joint by its weight and its mask, and an additive one adds no motion.
        float weight = layerWeight(graph, component, l);
        if (l > 0) {
            if (layer.mode != AnimGraphLayerMode::Override) continue;
            weight *= maskOf(skeleton, layer)[joint];
            if (!(weight > 0.0f)) continue;
        }
        const auto stateAt = [&layer](int index) { return index >= 0 && static_cast<size_t>(index) < layer.states.size(); };
        float frontYaw = 0.0f, oldYaw = 0.0f;
        glm::vec3 frontOffset(0.0f), oldOffset(0.0f);
        const bool front = stateAt(stretch.state) && stateTravel(layer.states[static_cast<size_t>(stretch.state)], stretch.from, stretch.to,
                                                                 frontYaw, frontOffset);
        const bool old = stateAt(stretch.old) && stateTravel(layer.states[static_cast<size_t>(stretch.old)], stretch.oldFrom, stretch.oldTo,
                                                             oldYaw, oldOffset);
        if (!front && !old) continue;
        // As the pose: a fade to or from an empty state is a share of the layer.
        const float a = static_cast<float>(stretch.mix);
        float here = 1.0f;
        float layerYaw = frontYaw;
        glm::vec3 layerOffset = frontOffset;
        if (front && old) {
            layerYaw = oldYaw + (frontYaw - oldYaw) * a;
            layerOffset = oldOffset + (frontOffset - oldOffset) * a;
        } else if (old) {
            here = 1.0f - a;
            layerYaw = oldYaw;
            layerOffset = oldOffset;
        } else if (stretch.old >= 0) {
            here = a;
        }
        const float m = std::min(weight * here, 1.0f);
        if (!(m > 0.0f)) continue;
        if (m >= 1.0f) {
            yaw = layerYaw;
            offset = layerOffset;
        } else {
            yaw += (layerYaw - yaw) * m;
            offset += (layerOffset - offset) * m;
        }
        any = true;
    }
    return any;
}

std::vector<AnimationGraphLayerState> AnimationGraphSystem::Between(const AnimationGraphComponent& component, float alpha) {
    std::vector<AnimationGraphLayerState> out = component.layers;
    const double a = std::clamp(static_cast<double>(alpha), 0.0, 1.0);
    if (a >= 1.0) return out;
    for (size_t l = 0; l < out.size() && l < component.previous.size(); ++l) {
        const AnimationGraphLayerState& before = component.previous[l];
        AnimationGraphLayerState& now = out[l];
        if (before.state != now.state || before.from != now.from) continue;
        now.phase = before.phase + (now.phase - before.phase) * a;
        now.fromPhase = before.fromPhase + (now.fromPhase - before.fromPhase) * a;
        now.elapsed = before.elapsed + (now.elapsed - before.elapsed) * a;
    }
    return out;
}

} // namespace Supersonic
