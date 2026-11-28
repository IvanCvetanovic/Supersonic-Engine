#pragma once

#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"

#include <entt/entt.hpp>

#include <memory>
#include <vector>

namespace Supersonic {

// The layers a game has pushed, in the order they run.
//
// Order is push order and nothing else - no priorities, no sorting, no
// dependency graph. A game that needs its systems in a particular sequence
// pushes them in that sequence, which is a thing it already knows and the
// engine never could. The alternative, a priority number per layer, is a
// mechanism that looks like it resolves ordering and does not: two layers with
// the same number are back where they started, and the numbers become a
// negotiation between parts of a game that should not have to know about each
// other.
//
// Kept apart from SupersonicApp so the ordering rules and the reentrancy rule
// below can be tested without a window, a device or a frame.
class LayerStack {
public:
    ~LayerStack() { Clear(); }

    LayerStack() = default;
    LayerStack(const LayerStack&) = delete;
    LayerStack& operator=(const LayerStack&) = delete;

    // Attaches immediately, so a layer can build its world before the frame it
    // was pushed on runs. Null is ignored rather than stored: a stack holding a
    // null entry crashes on the next tick, a long way from the push that did it.
    //
    // The scene the layer has been told about is the one it was pushed into, taken AFTER
    // OnAttach: a layer builds its world for the scene that is open and is not then told that
    // scene has "changed". A scene replaced by OnAttach itself (a layer that loads one) is
    // therefore the layer's own doing and is not announced to it either.
    void Push(std::unique_ptr<EngineLayer> layer, entt::registry& registry) {
        if (!layer) return;
        layer->OnAttach(registry);
        m_layers.push_back(Slot{std::move(layer), SceneOf(registry)});
    }

    // Detaches in REVERSE order, which is the only order that is safe when
    // layers were pushed in dependency order: the last one pushed may be built
    // on the ones before it, so it has to come apart first.
    void Clear(entt::registry* registry = nullptr) {
        for (auto it = m_layers.rbegin(); it != m_layers.rend(); ++it) {
            if (it->layer && registry) it->layer->OnDetach(*registry);
        }
        m_layers.clear();
    }

    // Tell every layer whose scene is no longer the registry's that it was replaced
    // (EngineLayer::OnSceneChanged), once per layer however many replacements there were, in
    // push order.
    //
    // THE CHECK LIVES HERE and not in SupersonicApp, which a suite cannot construct: a
    // mechanism only the app owned would be one no test could reach, and the one-line call is
    // all the app has to get right. "The scene" is SceneGeneration, which every successful
    // load bumps - the editor's file load, a script's loadScene, undo, redo, Stop - so one
    // check covers all of them with no wiring at the call sites that cause them.
    //
    // Indexed, like FixedUpdate, so a layer pushed from inside a callback is handled (it was
    // pushed into the current scene and is not told about it), and the stored scene is taken
    // BEFORE the callback runs, so a callback that replaces the scene again is announced on the
    // next sync and not lost. Nothing is held across the call: it can reallocate the vector.
    void SyncScene(entt::registry& registry) {
        for (std::size_t i = 0; i < m_layers.size(); ++i) {
            const uint64_t current = SceneOf(registry);
            if (!m_layers[i].layer || m_layers[i].toldScene == current) continue;
            m_layers[i].toldScene = current;
            m_layers[i].layer->OnSceneChanged(registry);
        }
    }

    void FixedUpdate(entt::registry& registry, float fixedDelta) {
        // Indexed, not iterated.
        //
        // A layer may push another layer from inside its own tick - a game
        // starting a match, a level loading its own systems - and that
        // invalidates any iterator into the vector. Indexing survives the
        // reallocation, and a layer pushed mid-tick is attached immediately by
        // Push and then ticked at the end of this same pass rather than being
        // skipped until the next frame.
        for (std::size_t i = 0; i < m_layers.size(); ++i) {
            if (m_layers[i].layer) m_layers[i].layer->OnFixedUpdate(registry, fixedDelta);
        }
    }

    void Update(entt::registry& registry, float deltaTime) {
        for (std::size_t i = 0; i < m_layers.size(); ++i) {
            if (m_layers[i].layer) m_layers[i].layer->OnUpdate(registry, deltaTime);
        }
    }

    std::size_t Size() const { return m_layers.size(); }
    bool Empty() const { return m_layers.empty(); }

    // By index, in run order. For the editor's benefit - a stack you cannot
    // see is one you cannot debug.
    const EngineLayer* At(std::size_t index) const {
        return index < m_layers.size() ? m_layers[index].layer.get() : nullptr;
    }

private:
    // Which scene the registry holds, as SceneGeneration counts them; 0 before any load.
    static uint64_t SceneOf(const entt::registry& registry) {
        const auto* generation = registry.ctx().find<const SceneGeneration>();
        return generation ? generation->value : 0;
    }

    struct Slot {
        std::unique_ptr<EngineLayer> layer;
        // The scene this layer was last told about, or was pushed into.
        uint64_t toldScene{0};
    };
    std::vector<Slot> m_layers;
};

} // namespace Supersonic
