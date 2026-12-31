#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace Supersonic {

// WHERE THE GPU'S TIME WENT, per pass, as the renderer's timestamp queries measured it (renderer/GpuTimer.hpp).
//
// The CPU zones in Profiler.hpp say what the CPU did; a frame that was slow because the GPU was is invisible there, and a
// CPU-bound engine and a GPU-bound one want opposite work. Six stamps between the passes of DrawFrame give five zones and
// the total from the first stamp to the last. Pass-level, not draw-level: a driver that reorders or merges passes (a tiler)
// can book a pass's time against its neighbour, and a stamp costs a few microseconds of the GPU's own time.
//
// Total is this frame's own work only when the card was idle as the frame reached it. A frame queued behind the previous one
// reads about the time between the two frames ending (renderer/GpuTimer.hpp; from the specification, not measured).
//
// Opt-in (GameManifest::gpuTimers, --gpu-timers): without it no query pool exists and nothing here is ever valid.
// Published to games as `const GpuTimings*` in the registry's context beside RenderSystem::Stats. It is NOT fed to
// DynamicResolution: that would make a picture depend on the GPU's clock, and needs reproducible-run gating of its own.
enum class GpuZone : std::size_t {
    Shadow,    // the depth passes: cascades, point faces, spot maps
    Scene,     // the scene pass
    Post,      // bloom and the composite
    Overlay,   // the screen overlay
    Ui,        // the ImGui pass
    Total,     // first stamp to last
    Count,
};

inline constexpr std::size_t kGpuZoneCount = static_cast<std::size_t>(GpuZone::Count);

inline const char* GpuZoneName(GpuZone zone) {
    static constexpr const char* kNames[kGpuZoneCount] = {"Shadow", "Scene", "Post", "Overlay", "UI", "Total"};
    return kNames[static_cast<std::size_t>(zone)];
}

struct GpuTimings {
    // False for a frame whose read did not come back: the timers are off or unsupported, the frame is one of the first two
    // (the results are read two frames late, when the GPU is done with them), or its slot was never written.
    bool valid{false};
    // The frame the numbers are OF (the renderer's own count), not the frame they were read on.
    uint64_t frame{0};
    std::array<float, kGpuZoneCount> ms{};
};

// Ticks of the GPU's timestamp counter to milliseconds. `ticks` is the DIFFERENCE of two stamps, taken in 64-bit unsigned
// arithmetic: a counter of validBits (the queue family's timestampValidBits, often 36 to 64) wraps at 2^validBits, and the
// difference of a wrapped pair is a number near 2^64 that the mask below puts back into the counter's own modulus, so a
// wrapped counter gives the small difference it should. `periodNs` is the device's timestampPeriod, nanoseconds per tick.
// Negative means invalid: no valid bits, which Vulkan says of a queue that cannot stamp, or no period.
inline float TicksToMs(uint64_t ticks, uint32_t validBits, float periodNs) {
    if (validBits == 0 || !(periodNs > 0.0f)) return -1.0f;
    const uint64_t mask = validBits >= 64 ? ~uint64_t{0} : ((uint64_t{1} << validBits) - 1);
    return static_cast<float>(static_cast<double>(ticks & mask) * static_cast<double>(periodNs) * 1.0e-6);
}

// WHICH SLOT HOLDS WHAT, for a timer that keeps one query pool per frame in flight. Frame N uses slot N % slots; when the slot
// comes round again its pool holds the results of frame N - slots, and the in-flight fence DrawFrame has just waited on is
// that frame's, so they are ready without a wait. The bookkeeping is here, with no Vulkan in it, because the failures it
// guards are all of bookkeeping:
//   - DrawFrame returns early (a resize before the fence wait, an out-of-date acquire after it, a swapchain rebuild): a slot
//     whose recording did not happen is never Wrote(), so the reader finds nothing instead of re-reading a pool nothing wrote;
//   - the same results read twice must not be taken for a new frame: Take() consumes.
class GpuTimerRing {
public:
    static constexpr std::size_t kMaxSlots = 4;

    // A recording that stamps `slot`'s pool for `frame` was made (after the commands that write it were recorded).
    void Wrote(std::size_t slot, uint64_t frame) {
        if (slot < kMaxSlots) m_slots[slot] = Slot{frame, true};
    }

    // The frame whose results `slot`'s pool holds, if anything unread was written there; marks it read.
    bool Take(std::size_t slot, uint64_t& outFrame) {
        if (slot >= kMaxSlots || !m_slots[slot].written) return false;
        outFrame = m_slots[slot].frame;
        m_slots[slot].written = false;
        return true;
    }

    void Clear() { m_slots = {}; }

private:
    struct Slot {
        uint64_t frame{0};
        bool written{false};
    };
    std::array<Slot, kMaxSlots> m_slots{};
};

} // namespace Supersonic
