#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <vulkan/vulkan.hpp>

#include "core/GpuTimings.hpp"
#include "renderer/VulkanDevice.hpp"

namespace Supersonic {

// TIMESTAMP QUERIES BETWEEN THE PASSES OF A FRAME (the S28 card's step 5; the roadmap's F2). One query pool per frame in flight,
// six stamps per frame, read two frames late.
//
// WHERE THE STAMPS GO. Between passes only: writing inside a render pass is legal and costs a tile flush on a tiler. The six are
// after the command buffer begins, after the last depth pass, after the scene pass, after the post-process chain, after the
// screen overlay and after the ImGui pass, which gives the five zones of GpuZone and the total. Pass level, never draw level: a
// driver that reorders or merges passes (a tiler) can book a pass's time against its neighbour.
//
// THE ACQUIRE WAIT (UNVERIFIED on a real GPU). The frame's submit waits for the swapchain image at COLOR_ATTACHMENT_OUTPUT
// (VulkanRenderer::DrawFrame, waitStages), and every stamp is BOTTOM_OF_PIPE, a stage the specification orders after it, so a
// stamp should not be written before the image is available and the wait should not be inside a zone. Whether a driver keeps to
// that, under a present mode that blocks (Fifo: Mailbox is chosen where it is offered, VulkanSwapchain.cpp), is for a real GPU to
// show: lavapipe signals the semaphore at once, so no cloud number can. If a zone's time follows the display's refresh and not
// the work, this is the first suspect, and the stage of the Begin stamp the first thing to change (the handoff for S28, L5).
//
// A FRAME QUEUED BEHIND ANOTHER. With two frames in flight and the card the slower side, a frame is submitted while the one before
// it is still being drawn. Its first stamp, BOTTOM_OF_PIPE like the rest, cannot land until that earlier work has finished, so
// Total is then about the time from the end of the previous frame (or from the image becoming available, if that is later) to
// the end of this one, and not this frame's own work; Shadow can lose what the card began before the stamp landed. From the
// specification's ordering rules; not measured on a GPU.
//
// WHEN A READ IS SAFE. Frame N records into slot N % slots, and when the slot comes round again its pool holds frame N - slots,
// whose in-flight fence DrawFrame has just waited on, so the results are ready with no wait: vkGetQueryPoolResults, 64-bit, no
// WAIT flag. GpuTimerRing (core/GpuTimings.hpp) is the bookkeeping that makes that true through DrawFrame's early returns: a slot
// whose recording never happened is not marked written, and a slot is consumed when read.
//
// Off, the default: no GpuTimer exists, so no query pool does. Unsupported (no timestamp bits on the graphics queue family, or a
// device that does not give timestamps on every graphics and compute queue) is one log line and the same: no pool.
class GpuTimer {
public:
    // The stamps of a frame, in the order they are written.
    enum Stamp : uint32_t { Begin, ShadowDone, SceneDone, PostDone, OverlayDone, UiDone, StampCount };

    static constexpr uint32_t kQueriesPerSlot = 8;   // six used; a round number

    // Makes `slots` pools when the device can. Never throws for an unsupported device: Active() is false and Reason() says why.
    GpuTimer(VulkanDevice& device, uint32_t slots);
    ~GpuTimer();

    GpuTimer(const GpuTimer&) = delete;
    GpuTimer& operator=(const GpuTimer&) = delete;

    bool Active() const { return !m_pools.empty(); }
    const std::string& Reason() const { return m_reason; }
    uint32_t PoolCount() const { return static_cast<uint32_t>(m_pools.size()); }

    // Recording, outside a render pass. BeginFrame resets the slot's pool (a pool must be reset before it is written again, and
    // outside a pass) and writes the first stamp.
    void BeginFrame(vk::CommandBuffer commandBuffer, uint32_t slot);
    void WriteStamp(vk::CommandBuffer commandBuffer, uint32_t slot, Stamp which);

    // The frame whose commands wrote this slot's pool WAS submitted. Called after the queue submit succeeded, never before:
    // a recording that was abandoned must not be read.
    void Submitted(uint32_t slot, uint64_t frame) { m_ring.Wrote(slot, frame); }

    // What the slot's pool holds, if anything unread was written there and the queries are all available; invalid otherwise.
    // Consumes the slot either way.
    GpuTimings Read(uint32_t slot);

private:
    VulkanDevice& m_device;
    std::vector<vk::QueryPool> m_pools;
    GpuTimerRing m_ring;
    uint32_t m_validBits{0};
    float m_periodNs{0.0f};
    std::string m_reason;
};

} // namespace Supersonic
