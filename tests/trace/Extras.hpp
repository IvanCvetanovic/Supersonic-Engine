#pragma once

// THE SMALL NAMED LAYERS OF THE SIMULATION CORPUS (HU17, C0). FROZEN once C0 lands, with TraceLayer.hpp.
//
// Each does one thing a scene file cannot say, so that a corpus line can reach a part of the frame no pinned scene
// reaches. Shared by both hosts (the windowed trace host and, from C6, the headless one), as one text. They are chosen by
// SUPERSONIC_TRACE_EXTRAS, a comma list, and pushed BEFORE the TraceLayer, so what the trace reads on a tick is the world
// after what the extras did on it.
//
//   interp:<entity tag or *>     adds InterpolatedTransformComponent in OnAttach to the entity whose TagComponent is that
//                                tag (every entity with a TransformComponent for `*`). No scene can hold the component
//                                (it is runtime only), and it is what HU17's H3 (the final hash after Apply is of the DRAWN
//                                pose) and H1 x H3 (a child under an interpolated parent) need to exist at all.
//   load@<tick>:<scene>          asks SceneManager::RequestLoad from OnFixedUpdate once the clock reaches <tick>: the
//                                load-break, the apply at frame scope, m_pacer.Reset(), the replaced clock and the next
//                                frame's SyncScene.
//   clockedit@<tick>:<seconds>   writes SimulationClock::fixedDelta from OnFixedUpdate once the clock reaches <tick>. The
//                                app reads it once a FRAME, so ticks still owed in that frame carry the old value and the
//                                next frame the new one, when the frame runs more than one tick.
//
// An unknown or malformed item is an error the host reports and exits on (MakeExtras returns false), never a layer that
// silently does nothing: a corpus line that names an extra and gets none would read green about a different run.

#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/SceneManager.hpp"
#include "core/SimulationClock.hpp"

#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace Supersonic::Trace {

class InterpolateExtra final : public EngineLayer {
public:
    explicit InterpolateExtra(std::string target) : m_target(std::move(target)) {}
    const char* Name() const override { return "TraceInterpolate"; }

    void OnAttach(entt::registry& registry) override {
        for (const auto entity : registry.view<TransformComponent>()) {
            if (m_target != "*") {
                const auto* tag = registry.try_get<TagComponent>(entity);
                if (tag == nullptr || tag->tag != m_target) continue;
            }
            registry.emplace_or_replace<InterpolatedTransformComponent>(entity);
            ++m_added;
        }
    }
    std::size_t Added() const { return m_added; }

private:
    std::string m_target;
    std::size_t m_added{0};
};

class LoadExtra final : public EngineLayer {
public:
    LoadExtra(uint64_t tick, std::string scene) : m_tick(tick), m_scene(std::move(scene)) {}
    const char* Name() const override { return "TraceLoad"; }

    void OnFixedUpdate(entt::registry& registry, float) override {
        if (m_done) return;
        const auto* clock = registry.ctx().find<SimulationClock>();
        if (clock == nullptr || clock->tick < m_tick) return;
        const auto* manager = registry.ctx().find<SceneManager*>();
        if (manager == nullptr || *manager == nullptr) return;
        (*manager)->RequestLoad(m_scene);
        m_done = true;
    }

private:
    uint64_t m_tick;
    std::string m_scene;
    bool m_done{false};
};

class ClockEditExtra final : public EngineLayer {
public:
    ClockEditExtra(uint64_t tick, float seconds) : m_tick(tick), m_seconds(seconds) {}
    const char* Name() const override { return "TraceClockEdit"; }

    void OnFixedUpdate(entt::registry& registry, float) override {
        if (m_done) return;
        auto* clock = registry.ctx().find<SimulationClock>();
        if (clock == nullptr || clock->tick < m_tick) return;
        clock->fixedDelta = m_seconds;
        m_done = true;
    }

private:
    uint64_t m_tick;
    float m_seconds;
    bool m_done{false};
};

// The comma list into layers, in the order given. False, with `error` set, for an item this file does not know.
inline bool MakeExtras(const std::string& list, std::vector<std::unique_ptr<EngineLayer>>& out, std::string& error) {
    std::size_t begin = 0;
    while (begin <= list.size()) {
        std::size_t end = list.find(',', begin);
        if (end == std::string::npos) end = list.size();
        const std::string item = list.substr(begin, end - begin);
        begin = end + 1;
        if (item.empty()) continue;

        if (item.rfind("interp:", 0) == 0 && item.size() > 7) {
            out.push_back(std::make_unique<InterpolateExtra>(item.substr(7)));
        } else if (item.rfind("load@", 0) == 0 || item.rfind("clockedit@", 0) == 0) {
            const bool load = item[0] == 'l';
            const std::size_t at = item.find('@');
            const std::size_t colon = item.find(':', at);
            if (colon == std::string::npos || colon + 1 >= item.size() || colon == at + 1) {
                error = "'" + item + "' needs <tick>:<value>";
                return false;
            }
            char* tickEnd = nullptr;
            const std::string tickText = item.substr(at + 1, colon - at - 1);
            const unsigned long long tick = std::strtoull(tickText.c_str(), &tickEnd, 10);
            if (tickEnd == nullptr || *tickEnd != '\0') {
                error = "'" + item + "': the tick '" + tickText + "' is not a number";
                return false;
            }
            const std::string value = item.substr(colon + 1);
            if (load) {
                out.push_back(std::make_unique<LoadExtra>(tick, value));
            } else {
                char* valueEnd = nullptr;
                const double seconds = std::strtod(value.c_str(), &valueEnd);
                if (valueEnd == nullptr || *valueEnd != '\0' || !(seconds > 0.0)) {
                    error = "'" + item + "': '" + value + "' is not a positive number of seconds";
                    return false;
                }
                out.push_back(std::make_unique<ClockEditExtra>(tick, static_cast<float>(seconds)));
            }
        } else {
            error = "unknown extra '" + item + "' (interp:<tag or *>, load@<tick>:<scene>, clockedit@<tick>:<seconds>)";
            return false;
        }
    }
    return true;
}

} // namespace Supersonic::Trace
