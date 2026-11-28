#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <vulkan/vulkan.hpp>

#include "renderer/VulkanDevice.hpp"

namespace Supersonic {

// Reads a rendered image back and writes it to a PNG.
//
// The engine could render a frame and had no way to show anyone what it had
// rendered. Every visual change was therefore unverifiable except by a human
// looking at a window - which meant CI could prove the binary links and runs
// clean under validation, and could say nothing at all about whether the
// picture was right.
//
// Deliberately slow and simple. It waits for the device to go idle, copies the
// whole image through a host-visible staging buffer, and writes the file
// synchronously. This runs at the end of a --frames run, and with
// --screenshot-every once every N frames - only ever because a command line
// asked for pictures, so the stall is paid by capture runs, whose wall-clock
// nobody reads (their profiler worst cases are the readback, not the game).
// Doing it properly with a fence and a ring buffer would be machinery in
// service of that.
namespace ScreenCapture {

// Reads `image` back as tightly packed 4-byte pixels, row 0 first, exactly as the
// device holds them: NO alpha forcing, no conversion. WritePng's first half, for a
// caller that wants the bytes and not a file - the GPU-pass tests, which compare a
// picture with a CPU oracle (tests/GpuHarness.hpp). The same contract as WritePng
// for the image: eTransferSrc usage, currently in eShaderReadOnlyOptimal (where the
// bloom composite leaves its output), and left in it. 4 bytes a pixel is the
// R8G8B8A8 of the composite; another 4-byte format is returned as it is.
//
// Returns false and explains why rather than throwing, as WritePng does. `out` is
// untouched on a failure.
bool ReadRgba(VulkanDevice& device, vk::CommandPool commandPool, vk::Image image,
              uint32_t width, uint32_t height, std::vector<uint8_t>& out, std::string& outError);

// Writes `image` to `path` as a PNG. The image must have been created with
// eTransferSrc usage and must currently be in eShaderReadOnlyOptimal, which is
// where the bloom composite leaves its output. ReadRgba, then alpha forced to 255,
// then WriteRgbaPng.
//
// Returns false and explains why rather than throwing: a failed screenshot
// should not take down a run that otherwise succeeded.
bool WritePng(VulkanDevice& device, vk::CommandPool commandPool, vk::Image image,
              uint32_t width, uint32_t height, const std::string& path,
              std::string& outError);

// Writes pixels already read back - tightly packed RGBA, `width` x `height` -
// to `path` as a PNG. WritePng's last step, for a capture read some other way:
// the swapchain readback (VulkanRenderer::ReadSwapchainCapture).
bool WriteRgbaPng(const uint8_t* rgba, uint32_t width, uint32_t height,
                  const std::string& path, std::string& outError);

} // namespace ScreenCapture
} // namespace Supersonic
