#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <entt/entt.hpp>

#include "core/ResourceLedger.hpp"

namespace Supersonic {

// What a report holds: what the ledger's sources have resident, who names it, and the device's memory.
struct ResourceReport {
    ResourceSummary summary;
    MemoryFigures memory;
};

// Unloading unused assets and reading what is resident, as a game may ask it (card HU13).
//
// Published in the registry context as `ResourceControl*`, the way WindowControl* is; a headless run publishes none, having nothing resident:
//
//     if (auto* const* resources = registry.ctx().find<ResourceControl*>()) {
//         (*resources)->Trim();                                             // at the next safe point, let go of what nothing loaded names
//         (*resources)->SetSceneLoadBudget(ResourceBudget{256u << 20});    // and at every change of the loaded world, keep the GPU pool under 256 MiB
//     }
//
// NOTHING IS UNLOADED UNLESS ASKED. A request is latched and run by the app after the frame's components are resolved and before the frame is recorded, so
// the references are read from a settled world. What an id names does not change: an unloaded picture or model is read back into the same id on its next use,
// and a clip on its next play, its length remembered meanwhile. No tick, hash or recording sees any of it.
class ResourceControl {
public:
    ResourceControl() = default;
    ResourceControl(const ResourceControl&) = delete;
    ResourceControl& operator=(const ResourceControl&) = delete;

    // ---- What a game asks ----
    // Once, at the next safe point. The last budget asked before it wins.
    void Trim(const ResourceBudget& budget = ResourceBudget::UnloadUnused()) { m_trimAsked = budget; }
    // Held to at every change of the loaded world (a load, an additive load or unload, a Stop); none by default.
    void SetSceneLoadBudget(const std::optional<ResourceBudget>& budget) { m_sceneBudget = budget; }
    const std::optional<ResourceBudget>& SceneLoadBudget() const { return m_sceneBudget; }
    // The figures at the next safe point.
    void RequestReport() { m_reportAsked = true; }
    // The last report made (asked for, or after a trim); null before the first.
    const ResourceReport* LastReport() const { return m_report ? &*m_report : nullptr; }
    // The last trim run; null before the first.
    const TrimResult* LastTrim() const { return m_trim ? &*m_trim : nullptr; }
    uint64_t Trims() const { return m_trims; }

    // ---- What the app runs, at its safe point ----
    // Runs what was asked. `worldChanged`: the loaded world is another one since the last call. Both a trim asked for and the scene budget due make one trim,
    // to the stricter of the two in each pool. `memory` is asked only when a report is made. True when one was.
    bool Service(entt::registry& registry, std::span<ResourceSource* const> sources, const std::function<MemoryFigures()>& memory, bool worldChanged);

private:
    std::optional<ResourceBudget> m_trimAsked;
    std::optional<ResourceBudget> m_sceneBudget;
    bool m_reportAsked{false};
    std::optional<ResourceReport> m_report;
    std::optional<TrimResult> m_trim;
    uint64_t m_trims{0};
};

// The [Resources] block --report-resources prints: a heading naming `when`, one line a kind, the pools, the trim if one is given, and one line a heap. Bytes,
// exact, so that a script can hold them.
std::string FormatResourceReport(const ResourceReport& report, const TrimResult* trim, std::string_view when);

} // namespace Supersonic
