#include "renderer/GpuTimer.hpp"

#include <array>

#include "core/Log.hpp"

namespace Supersonic {

GpuTimer::GpuTimer(VulkanDevice& device, uint32_t slots) : m_device(device) {
    const VulkanDevice::TimestampSupport support = device.GetTimestampSupport();
    if (!support.supported) {
        m_reason = support.reason;
        SUPERSONIC_LOG_INFO("GpuTimer") << "GPU pass timers were asked for and are not available: " << m_reason << "." << std::endl;
        return;
    }
    m_validBits = support.validBits;
    m_periodNs = support.periodNs;

    vk::QueryPoolCreateInfo info{};
    info.queryType = vk::QueryType::eTimestamp;
    info.queryCount = kQueriesPerSlot;
    // Created one at a time into the member, so a failure part-way leaves the ones made to the destructor (a constructor that
    // throws never runs its destructor, so a throw here would leak them; the catch gives them back first).
    try {
        for (uint32_t slot = 0; slot < slots && slot < GpuTimerRing::kMaxSlots; ++slot) {
            m_pools.push_back(device.GetDevice().createQueryPool(info));
        }
    } catch (const std::exception& error) {
        for (vk::QueryPool pool : m_pools) device.GetDevice().destroyQueryPool(pool);
        m_pools.clear();
        m_reason = std::string("a query pool could not be made: ") + error.what();
        SUPERSONIC_LOG_WARN("GpuTimer") << m_reason << "; GPU pass timers are off." << std::endl;
        return;
    }
    SUPERSONIC_LOG_INFO("GpuTimer") << "GPU pass timers on: " << m_pools.size() << " query pools of " << kQueriesPerSlot
                                    << ", " << m_validBits << " valid timestamp bits, " << m_periodNs
                                    << " ns per tick; read two frames late." << std::endl;
}

GpuTimer::~GpuTimer() {
    // The renderer waits for the device before it lets go of this (SetGpuTimers, ~VulkanRenderer): a pool a submitted frame
    // still writes is not destroyed.
    for (vk::QueryPool pool : m_pools) m_device.GetDevice().destroyQueryPool(pool);
}

void GpuTimer::BeginFrame(vk::CommandBuffer commandBuffer, uint32_t slot) {
    if (slot >= m_pools.size()) return;
    commandBuffer.resetQueryPool(m_pools[slot], 0, kQueriesPerSlot);
    WriteStamp(commandBuffer, slot, Begin);
}

void GpuTimer::WriteStamp(vk::CommandBuffer commandBuffer, uint32_t slot, Stamp which) {
    if (slot >= m_pools.size()) return;
    // The bottom of the pipe: the stamp lands when everything recorded before it has finished, which is what "the end of the
    // last pass" means.
    commandBuffer.writeTimestamp(vk::PipelineStageFlagBits::eBottomOfPipe, m_pools[slot], static_cast<uint32_t>(which));
}

GpuTimings GpuTimer::Read(uint32_t slot) {
    GpuTimings timings;
    uint64_t frame = 0;
    // Consumes the slot, whatever comes of the read: a second read of the same results must not be taken for a new frame.
    if (slot >= m_pools.size() || !m_ring.Take(slot, frame)) return timings;

    std::array<uint64_t, StampCount> ticks{};
    const VkResult result = vkGetQueryPoolResults(
        static_cast<VkDevice>(m_device.GetDevice()), static_cast<VkQueryPool>(m_pools[slot]), 0, StampCount,
        sizeof(ticks), ticks.data(), sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
    if (result != VK_SUCCESS) return timings;   // not there (VK_NOT_READY) or lost: no number is better than a wrong one

    // Differences taken in 64-bit unsigned arithmetic and masked to the counter's valid bits (TicksToMs), so a counter that
    // wrapped between two stamps gives the small difference.
    const auto between = [&](Stamp from, Stamp to) { return TicksToMs(ticks[to] - ticks[from], m_validBits, m_periodNs); };
    const std::array<float, kGpuZoneCount> zones = {
        between(Begin, ShadowDone), between(ShadowDone, SceneDone), between(SceneDone, PostDone),
        between(PostDone, OverlayDone), between(OverlayDone, UiDone), between(Begin, UiDone)};
    for (const float ms : zones) {
        if (!(ms >= 0.0f)) return timings;   // an invalid conversion (negative), never a wrong number
    }
    timings.valid = true;
    timings.frame = frame;
    timings.ms = zones;
    return timings;
}

} // namespace Supersonic
