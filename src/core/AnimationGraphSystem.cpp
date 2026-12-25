#include "core/AnimationGraphSystem.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <glm/gtc/quaternion.hpp>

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

// The mix at `phase` of each clip's own length. One clip is that clip's pose to the bit.
void sampleMix(const Skeleton& skeleton, const std::vector<Mixed>& mix, double phase, const std::vector<std::uint8_t>* needed,
               std::vector<JointPose>& scratch, std::vector<JointPose>& out) {
    AnimationSystem::SamplePoseDet(skeleton, *mix.front().clip, static_cast<float>(phase * static_cast<double>(mix.front().clip->duration)),
                                   out, needed);
    if (mix.size() == 1) return;

    double total = 0.0;
    for (const Mixed& m : mix) total += m.weight;
    const float first = static_cast<float>(mix.front().weight / total);
    std::vector<glm::quat> reference(out.size());
    for (size_t j = 0; j < out.size(); ++j) {
        reference[j] = out[j].rotation;
        out[j].translation *= first;
        out[j].scale *= first;
        out[j].rotation = out[j].rotation * first;
    }
    for (size_t i = 1; i < mix.size(); ++i) {
        AnimationSystem::SamplePoseDet(skeleton, *mix[i].clip, static_cast<float>(phase * static_cast<double>(mix[i].clip->duration)),
                                       scratch, needed);
        const float w = static_cast<float>(mix[i].weight / total);
        for (size_t j = 0; j < out.size(); ++j) {
            out[j].translation += scratch[j].translation * w;
            out[j].scale += scratch[j].scale * w;
            // q and -q are one orientation: take the one on the same side as the first clip's, or the sum would cancel.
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
                      const std::vector<std::uint8_t>* needed) {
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
        sampleMix(skeleton, mix, wrapped(state, p), needed, scratch, pose);
        if (additive) sampleMix(skeleton, mix, 0.0, needed, scratch, reference);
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

} // namespace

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

void AnimationGraphSystem::Pose(const AnimationGraph& graph, const Skeleton& skeleton, const std::vector<AnimationClip>& clips,
                                const AnimationGraphComponent& component, const std::vector<AnimationGraphLayerState>& layers,
                                std::vector<JointPose>& out, const std::vector<std::uint8_t>* needed) {
    out.resize(skeleton.joints.size());
    for (size_t j = 0; j < skeleton.joints.size(); ++j) {
        out[j].translation = skeleton.joints[j].restTranslation;
        out[j].rotation = skeleton.joints[j].restRotation;
        out[j].scale = skeleton.joints[j].restScale;
    }

    for (size_t l = 0; l < graph.layers.size(); ++l) {
        const AnimGraphLayer& layer = graph.layers[l];
        float weight = 1.0f;
        if (l > 0) {
            weight = layer.weight;
            if (layer.weightParameter >= 0) {
                weight *= static_cast<float>(std::clamp(ParameterValue(graph, component, layer.weightParameter), 0.0, 1.0));
            }
            if (!(weight > 0.0f)) continue;
        }
        const LayerPose here = poseOfLayer(graph, skeleton, clips, component, layer, l < layers.size() ? &layers[l] : nullptr, needed);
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

} // namespace Supersonic
