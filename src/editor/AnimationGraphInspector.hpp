#pragma once

#include <entt/entt.hpp>

#include <cstddef>
#include <string>

namespace Supersonic {

class AnimationLibrary;
struct AnimationGraph;
struct AnimationGraphComponent;
struct AnimGraphLayer;
struct AnimGraphTransition;

// The Animation Graph section of the inspector (HP13): the graph's path, what it declares as LISTS (its parameters as widgets, its layers, their
// states and transitions) and what is wrong with it. There is no node editor: the file is text, edited in any editor and reloaded when saved.
namespace AnimationGraphInspector {

// Draws the section for `entity`, which has an AnimationGraphComponent. Must be called inside an ImGui window. `library` may be null (no rig to
// check the graph's clip names against). It writes the path, on Enter or when the box is left, and the parameters that are changed.
void Draw(entt::registry& registry, entt::entity entity, const AnimationLibrary* library);

// "Idle -> Walk when speed > 0.1, go (0.2 s)", with "Any" for a transition from every state: what a transition of `layer` says.
std::string TransitionLine(const AnimationGraph& graph, const AnimGraphLayer& layer, const AnimGraphTransition& transition);

// "Base: Idle", "Base: Idle -> Walk 40%" while cross-fading, with the mode, weight and masked joints of a layer that has them: where the
// layer `index` of the component is now.
std::string LayerLine(const AnimationGraph& graph, const AnimationGraphComponent& component, std::size_t index);

} // namespace AnimationGraphInspector

} // namespace Supersonic
