#include "core/ResourceControl.hpp"

#include <algorithm>

#include "core/ResourceCensus.hpp"

namespace Supersonic {

bool ResourceControl::Service(entt::registry& registry, std::span<ResourceSource* const> sources, const std::function<MemoryFigures()>& memory,
                              bool worldChanged) {
    std::optional<ResourceBudget> budget = m_trimAsked;
    if (worldChanged && m_sceneBudget) {
        budget = budget ? ResourceBudget{std::min(budget->gpuBytes, m_sceneBudget->gpuBytes), std::min(budget->audioBytes, m_sceneBudget->audioBytes)}
                        : *m_sceneBudget;
    }
    if (!budget && !m_reportAsked) return false;

    // Who names what, read once: the trim touches what is named (so that leaving the world makes it the newest, not the oldest), and the report counts it.
    const ResourceReferences references = ResourceCensus::Collect(registry);
    if (budget) {
        m_trim = ResourceLedger::Trim(sources, references, *budget);
        ++m_trims;
    }
    ResourceReport report;
    report.summary = ResourceLedger::Summarise(ResourceLedger::Collect(sources, references));
    if (memory) report.memory = memory();
    m_report = std::move(report);
    m_trimAsked.reset();
    m_reportAsked = false;
    return true;
}

std::string FormatResourceReport(const ResourceReport& report, const TrimResult* trim, std::string_view when) {
    const auto number = [](uint64_t value) { return std::to_string(value); };
    std::string block = "[Resources] " + std::string(when) + "\n";
    for (size_t i = 0; i < kResourceKindCount; ++i) {
        const ResourceTotals& totals = report.summary.kinds[i];
        block += "  " + std::string(ResourceKindName(static_cast<ResourceKind>(i))) + " " + number(totals.count) + ", " + number(totals.bytes) +
                 " bytes, unreferenced " + number(totals.unreferenced) + ", " + number(totals.unreferencedBytes) + " bytes\n";
    }
    block += "  pools: gpu " + number(report.summary.gpuBytes) + " bytes, audio " + number(report.summary.audioBytes) + " bytes\n";
    if (trim != nullptr) {
        block += "  trim: " + number(trim->evicted.size()) + " unloaded, " + number(trim->gpuBytesFreed) + " gpu bytes and " + number(trim->audioBytesFreed) +
                 " audio bytes, " + (trim->withinBudget ? "within budget" : "over budget by what is named or cannot be read again") + "\n";
    }
    for (const MemoryHeapFigure& heap : report.memory.heaps) {
        block += "  heap " + number(heap.index) + (heap.deviceLocal ? " (device local)" : "") + ": " + number(heap.allocatedBytes) + " bytes allocated in " +
                 number(heap.blockBytes) + " of blocks, " + number(heap.usageBytes) + " used of a budget of " + number(heap.budgetBytes) +
                 (report.memory.driverBudget ? " (the driver's figures)" : " (estimated)") + "\n";
    }
    return block;
}

} // namespace Supersonic
