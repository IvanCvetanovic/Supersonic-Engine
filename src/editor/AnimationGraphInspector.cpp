#include "editor/AnimationGraphInspector.hpp"

#include "core/AnimationGraph.hpp"
#include "core/AnimationGraphSystem.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/Components.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace Supersonic::AnimationGraphInspector {

namespace {

const ImVec4 kWrong(1.0f, 0.45f, 0.40f, 1.0f);

std::string number(double value) {
    char text[32];
    std::snprintf(text, sizeof(text), "%g", value);
    return text;
}

const char* comparison(AnimGraphCompare op) {
    switch (op) {
    case AnimGraphCompare::Greater: return ">";
    case AnimGraphCompare::Less: return "<";
    case AnimGraphCompare::GreaterEqual: return ">=";
    case AnimGraphCompare::LessEqual: return "<=";
    case AnimGraphCompare::Equal: return "==";
    case AnimGraphCompare::NotEqual: return "!=";
    case AnimGraphCompare::Set: break;
    }
    return "";
}

std::string motionText(const AnimationGraph& graph, const AnimGraphState& state) {
    if (state.motion == AnimGraphMotion::None || state.samples.empty()) return "no clip";
    if (state.motion == AnimGraphMotion::Clip) return "clip " + state.samples[0].clip;
    const bool flat = state.motion == AnimGraphMotion::Blend2D;
    std::string text = "blend over " + graph.parameters[static_cast<std::size_t>(state.parameterX)].name;
    if (flat) text += " and " + graph.parameters[static_cast<std::size_t>(state.parameterY)].name;
    text += ":";
    for (const AnimGraphSample& sample : state.samples) {
        text += " " + sample.clip + " at " + number(sample.at.x);
        if (flat) text += "," + number(sample.at.y);
    }
    return text;
}

int grow(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* text = static_cast<std::string*>(data->UserData);
        text->resize(static_cast<std::size_t>(data->BufTextLen));
        data->Buf = text->data();
    }
    return 0;
}

// The path, taken on Enter or when the box is left and never at every key: each prefix of a path would be read as a file, logged as missing
// and remembered.
bool pathBox(std::string& path) {
    std::string text = path;
    const bool entered = ImGui::InputText("Graph", text.data(), text.capacity() + 1,
                                          ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackResize, &grow, &text);
    if ((entered || ImGui::IsItemDeactivatedAfterEdit()) && path != text) {
        path = text;
        return true;
    }
    return false;
}

void parameterWidgets(const AnimationGraph& graph, AnimationGraphComponent& driven) {
    for (std::size_t i = 0; i < graph.parameters.size(); ++i) {
        const AnimGraphParameter& parameter = graph.parameters[i];
        const double value = AnimationGraphSystem::ParameterValue(graph, driven, static_cast<int>(i));
        const char* name = parameter.name.c_str();
        ImGui::PushID(static_cast<int>(i));
        switch (parameter.type) {
        case AnimGraphParamType::Float: {
            float shown = static_cast<float>(value);
            if (ImGui::DragFloat(name, &shown, 0.01f)) AnimationGraphSystem::SetParameter(driven, parameter.name, shown);
            break;
        }
        case AnimGraphParamType::Int: {
            int shown = static_cast<int>(std::clamp(value, -1.0e9, 1.0e9));
            if (ImGui::DragInt(name, &shown)) AnimationGraphSystem::SetParameter(driven, parameter.name, shown);
            break;
        }
        case AnimGraphParamType::Bool: {
            bool shown = value != 0.0;
            if (ImGui::Checkbox(name, &shown)) AnimationGraphSystem::SetParameter(driven, parameter.name, shown ? 1.0 : 0.0);
            break;
        }
        case AnimGraphParamType::Trigger:
            if (ImGui::SmallButton("Set")) AnimationGraphSystem::SetParameter(driven, parameter.name, 1.0);
            ImGui::SameLine();
            ImGui::Text("%s%s", name, value != 0.0 ? " (set)" : "");
            break;
        }
        ImGui::PopID();
    }
}

} // namespace

std::string TransitionLine(const AnimationGraph& graph, const AnimGraphLayer& layer, const AnimGraphTransition& transition) {
    std::string line = transition.from < 0 ? std::string("Any") : layer.states[static_cast<std::size_t>(transition.from)].name;
    line += " -> " + layer.states[static_cast<std::size_t>(transition.to)].name;
    const char* joint = " when ";
    for (const AnimGraphCondition& condition : transition.when) {
        const AnimGraphParameter& parameter = graph.parameters[static_cast<std::size_t>(condition.parameter)];
        line += joint + parameter.name;
        if (condition.op != AnimGraphCompare::Set) line += std::string(" ") + comparison(condition.op) + " " + number(condition.value);
        joint = ", ";
    }
    if (transition.exitTime >= 0.0) line += " after " + number(transition.exitTime);
    if (transition.duration > 0.0) line += " (" + number(transition.duration) + " s)";
    if (transition.startPhase > 0.0) line += " at " + number(transition.startPhase);
    return line;
}

std::string LayerLine(const AnimationGraph& graph, const AnimationGraphComponent& component, std::size_t index) {
    if (index >= graph.layers.size()) return {};
    const AnimGraphLayer& layer = graph.layers[index];
    std::string details;
    const auto detail = [&details](const std::string& text) { details += (details.empty() ? "" : ", ") + text; };
    if (layer.mode == AnimGraphLayerMode::Additive) detail("additive");
    if (layer.weight != 1.0f || layer.weightParameter >= 0) {
        // The weight the pose uses: the layer's own times its parameter's, held to 0..1.
        double weight = static_cast<double>(layer.weight);
        if (layer.weightParameter >= 0) {
            weight *= std::clamp(AnimationGraphSystem::ParameterValue(graph, component, layer.weightParameter), 0.0, 1.0);
        }
        detail("weight " + number(weight));
    }
    if (!layer.mask.empty()) detail(number(static_cast<double>(layer.mask.size())) + (layer.mask.size() == 1 ? " joint" : " joints"));
    std::string line = layer.name + (details.empty() ? "" : " (" + details + ")") + ": ";

    if (index >= component.layers.size() || component.layers[index].state.empty()) return line + "not run yet";
    const AnimationGraphLayerState& now = component.layers[index];
    if (!now.from.empty() && now.duration > 0.0) {
        const long percent = std::lround(std::clamp(now.elapsed / now.duration, 0.0, 1.0) * 100.0);
        return line + now.from + " -> " + now.state + " " + std::to_string(percent) + "%";
    }
    return line + now.state;
}

void Draw(entt::registry& registry, entt::entity entity, const AnimationLibrary* library) {
    AnimationGraphComponent* driven = registry.try_get<AnimationGraphComponent>(entity);
    if (driven == nullptr) return;

    bool another = pathBox(driven->graphPath);
    // A .animgraph dragged out of the content browser.
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("SUPERSONIC_ANIMGRAPH")) {
            const std::string dropped(static_cast<const char*>(payload->Data));
            another = another || dropped != driven->graphPath;
            driven->graphPath = dropped;
        }
        ImGui::EndDragDropTarget();
    }
    if (another) {
        // Another graph starts from its entry states.
        driven->layers.clear();
        driven->previous.clear();
        driven->checkedClips = 0;
        driven->warnedMissing = false;
    }
    if (!registry.all_of<AnimatorComponent>(entity)) ImGui::TextDisabled("Needs an Animator: the graph drives it.");
    if (driven->graphPath.empty()) {
        ImGui::TextDisabled("Name a .animgraph file. Until then the Animator plays its clip.");
        return;
    }

    AnimationGraphLibrary& graphs = AnimationGraphLibrary::For(registry);
    const AnimationGraph* graph = graphs.Acquire(driven->graphPath);
    if (graph == nullptr) {
        ImGui::PushStyleColor(ImGuiCol_Text, kWrong);
        ImGui::TextWrapped("%s", graphs.ErrorOf(driven->graphPath).c_str());
        ImGui::PopStyleColor();
        return;
    }

    const auto* skin = registry.try_get<SkinnedMeshComponent>(entity);
    if (library != nullptr && skin != nullptr) {
        if (const std::vector<AnimationClip>* clips = library->GetClips(skin->skeletonID)) {
            for (const std::string& missing : AnimationGraphSystem::MissingClips(*graph, *clips)) {
                ImGui::TextColored(kWrong, "The rig has no clip '%s'.", missing.c_str());
            }
        }
    }

    parameterWidgets(*graph, *driven);

    for (std::size_t i = 0; i < graph->layers.size(); ++i) {
        const AnimGraphLayer& layer = graph->layers[i];
        const std::string line = LayerLine(*graph, *driven, i);
        // Named by its place, so that a line which changes while it runs keeps the node open.
        if (!ImGui::TreeNodeEx(reinterpret_cast<const void*>(static_cast<std::intptr_t>(i + 1)), ImGuiTreeNodeFlags_DefaultOpen, "%s",
                               line.c_str())) {
            continue;
        }
        for (std::size_t s = 0; s < layer.states.size(); ++s) {
            const AnimGraphState& state = layer.states[s];
            const std::string text = state.name + (static_cast<int>(s) == layer.entry ? " (entry): " : ": ") + motionText(*graph, state);
            ImGui::BulletText("%s", text.c_str());
        }
        for (const AnimGraphTransition& transition : layer.transitions) {
            ImGui::TextDisabled("%s", TransitionLine(*graph, layer, transition).c_str());
        }
        ImGui::TreePop();
    }
    ImGui::TextDisabled("Edit the file in a text editor: it is read again when it is saved.");
}

} // namespace Supersonic::AnimationGraphInspector
