#pragma once

// Pixels off a device, and the means to compare them: tier A of the GPU-pass test
// harness, for a test that drives ONE pass (or none) itself. A test that wants a whole
// scene rendered through the real renderer uses FrameHarness.hpp, which is built on
// this.
//
//   ReadImage     one subresource of a device image, as the raw bytes of its format,
//                 and the image left in the layout it was found in
//   ToRgba8 ToR8 ToDepth32 ToFloat16x4
//                 the bytes of a format decoded into an Image<T> a test can index
//   OneShot       record into a command buffer, submit, wait: the pattern of
//                 test_device's old private read-back, once
//   ProvokeSynchronizationHazard
//                 a deliberate hazard, for the control of the synchronization-validation
//                 legs (see its comment); never called in a normal run
//   DiffImages    how two images differ: how many pixels, by how much, and where
//   CountIf       how many pixels satisfy a predicate
//   RegionMean    the mean of one channel over a rectangle
//
// NOTHING HERE COMPARES A PICTURE WITH A RECORDED ONE. Two drivers disagree about the
// last bit of a filtered sample, so a value recorded on one GPU is a fact about that GPU:
// a suite built on this holds what it reads against a CPU ORACLE (an analytic depth, the
// CPU twin of a shader, a blend worked out by hand) within a tolerance it states. That is
// the rule test_gpupass is built to, and the reason the diff helper takes a tolerance and
// says where pixels differ rather than answering yes or no.

#include "DeviceFixture.hpp"

#include "renderer/VulkanBuffer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace Supersonic::test {

// ---- A decoded image --------------------------------------------------------------

// `channels` interleaved values per pixel, row-major, row 0 on top as the device stores
// it. T is uint8_t for an 8-bit format and float for depth and for half floats.
template <class T>
struct Image {
    uint32_t width{0};
    uint32_t height{0};
    uint32_t channels{1};
    std::vector<T> data;

    bool Empty() const { return data.empty(); }
    size_t PixelCount() const { return static_cast<size_t>(width) * height; }

    // The channel `c` of pixel (x, y). Out of range is a thrown error, not a read past
    // the vector: a test that indexes wrongly should say so, not compare garbage.
    T At(uint32_t x, uint32_t y, uint32_t c = 0) const {
        if (x >= width || y >= height || c >= channels) {
            throw std::out_of_range("Image::At(" + std::to_string(x) + ", " + std::to_string(y) + ", " +
                                    std::to_string(c) + ") outside " + std::to_string(width) + "x" +
                                    std::to_string(height) + "x" + std::to_string(channels));
        }
        return data[(static_cast<size_t>(y) * width + x) * channels + c];
    }
};

using Image8 = Image<uint8_t>;
using ImageF = Image<float>;

// ---- Reading an image back --------------------------------------------------------

// Bytes a texel of `format` occupies in the buffer a copy writes, for the formats the
// readers decode. A format not listed is a thrown error: guessing a size would decode
// the wrong number of bytes per pixel and look like a picture that is merely wrong.
inline uint32_t BytesPerTexel(vk::Format format) {
    switch (format) {
    case vk::Format::eR8Unorm:
    case vk::Format::eR8Uint:
        return 1;
    case vk::Format::eR8G8B8A8Unorm:
    case vk::Format::eR8G8B8A8Srgb:
    case vk::Format::eB8G8R8A8Unorm:
    case vk::Format::eB8G8R8A8Srgb:
    case vk::Format::eD32Sfloat:      // the DEPTH aspect of it, which is all a copy reads here
    case vk::Format::eR32Sfloat:
        return 4;
    case vk::Format::eR16G16B16A16Sfloat:
        return 8;
    case vk::Format::eR32G32B32A32Sfloat:
        return 16;
    default:
        throw std::runtime_error("GpuHarness: no reader for " + vk::to_string(format));
    }
}

// Records `record` into a command buffer from the fixture's pool, submits it to the
// graphics queue and waits for it. For a one-off the test needs the GPU to do: a clear,
// a layout change, a draw into an image of the test's own. Slow and simple on purpose.
inline void OneShot(DeviceFixture& f, const std::function<void(vk::CommandBuffer)>& record) {
    vk::Device device = f.device->GetDevice();
    vk::CommandBufferAllocateInfo allocate{};
    allocate.commandPool = f.pool;
    allocate.level = vk::CommandBufferLevel::ePrimary;
    allocate.commandBufferCount = 1;
    vk::CommandBuffer cmd = device.allocateCommandBuffers(allocate)[0];

    cmd.begin(vk::CommandBufferBeginInfo{vk::CommandBufferUsageFlagBits::eOneTimeSubmit});
    try {
        record(cmd);
    } catch (...) {
        cmd.end();
        device.freeCommandBuffers(f.pool, cmd);
        throw;
    }
    cmd.end();

    vk::SubmitInfo submit{};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    f.device->GetGraphicsQueue().submit(submit);
    f.device->GetGraphicsQueue().waitIdle();
    device.freeCommandBuffers(f.pool, cmd);
}

// A synchronization hazard, ON PURPOSE: two writes to the same range of one buffer, in one command buffer, with
// nothing between them that orders the second after the first (a write-after-write hazard; what the buffer holds
// afterwards is whatever the device made of it, and nothing here reads it). The device does what it does,
// harmlessly. The point is the layers: with SYNCHRONIZATION validation on (VK_LAYER_VALIDATE_SYNC=1) the
// validation layer must report it as an error, which VulkanContext::ValidationErrorCount() counts, and that is the
// control for every run that sets the switch: a layer that ignores the switch reports nothing here, and a "0
// errors" from a run under it would then say nothing about the passes it ran. No suite calls this in a normal run
// (it would make the closing validation check fail on purpose): test_device does it only in its control mode,
// SUPERSONIC_TEST_SYNC_HAZARD, which tools/check.sh validation runs with the switch on (it must report) and with
// it off (it must not).
inline void ProvokeSynchronizationHazard(DeviceFixture& f) {
    constexpr vk::DeviceSize kBytes = 256;
    VulkanBuffer buffer(f.device->GetAllocator(), kBytes, vk::BufferUsageFlagBits::eTransferDst,
                        VMA_MEMORY_USAGE_GPU_TO_CPU, VMA_ALLOCATION_CREATE_MAPPED_BIT);
    OneShot(f, [&](vk::CommandBuffer cmd) {
        cmd.fillBuffer(buffer.GetBuffer(), 0, kBytes, 0x11111111u);
        cmd.fillBuffer(buffer.GetBuffer(), 0, kBytes, 0x22222222u);   // the same range, and no barrier
    });
}

// One subresource of `image`, as the raw bytes of `format` (tightly packed, `BytesPerTexel`
// each, row 0 first). `current` is the layout the image is in now and is the layout it is
// in afterwards: the copy needs eTransferSrcOptimal, so the image goes there and back,
// which is what lets a frame that is still being drawn go on (the swapchain readback
// does the same). `aspect` is eColor, or eDepth for a depth image. The image must have
// been made with eTransferSrc usage; a validation layer says so when it was not.
//
// Everything the GPU has written to the image is made visible first (a full memory
// dependency from all commands), so the caller need not know which pass wrote it.
inline std::vector<uint8_t> ReadImage(DeviceFixture& f, vk::Image image, vk::Format format, uint32_t width,
                                      uint32_t height, vk::ImageLayout current,
                                      vk::ImageAspectFlags aspect = vk::ImageAspectFlagBits::eColor,
                                      uint32_t mip = 0, uint32_t layer = 0) {
    const uint32_t w = std::max(1u, width >> mip);
    const uint32_t h = std::max(1u, height >> mip);
    const vk::DeviceSize bytes = static_cast<vk::DeviceSize>(w) * h * BytesPerTexel(format);
    if (current == vk::ImageLayout::eUndefined || current == vk::ImageLayout::ePreinitialized) {
        throw std::runtime_error("GpuHarness::ReadImage: the image's layout is " + vk::to_string(current) +
                                 ", which holds nothing to read");
    }

    VulkanBuffer host(f.device->GetAllocator(), bytes, vk::BufferUsageFlagBits::eTransferDst,
                      VMA_MEMORY_USAGE_GPU_TO_CPU, VMA_ALLOCATION_CREATE_MAPPED_BIT);

    const auto barrier = [&](vk::CommandBuffer cmd, vk::ImageLayout from, vk::ImageLayout to,
                             vk::PipelineStageFlags srcStage, vk::AccessFlags srcAccess,
                             vk::PipelineStageFlags dstStage, vk::AccessFlags dstAccess) {
        vk::ImageMemoryBarrier b{};
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange = vk::ImageSubresourceRange{aspect, mip, 1, layer, 1};
        b.srcAccessMask = srcAccess;
        b.dstAccessMask = dstAccess;
        cmd.pipelineBarrier(srcStage, dstStage, {}, {}, {}, b);
    };

    OneShot(f, [&](vk::CommandBuffer cmd) {
        barrier(cmd, current, vk::ImageLayout::eTransferSrcOptimal, vk::PipelineStageFlagBits::eAllCommands,
                vk::AccessFlagBits::eMemoryWrite, vk::PipelineStageFlagBits::eTransfer,
                vk::AccessFlagBits::eTransferRead);

        vk::BufferImageCopy region{};
        region.imageSubresource = vk::ImageSubresourceLayers{aspect, mip, layer, 1};
        region.imageExtent = vk::Extent3D{w, h, 1};
        cmd.copyImageToBuffer(image, vk::ImageLayout::eTransferSrcOptimal, host.GetBuffer(), region);

        // Back to where it was found, for whoever draws next.
        barrier(cmd, vk::ImageLayout::eTransferSrcOptimal, current, vk::PipelineStageFlagBits::eTransfer,
                vk::AccessFlags{}, vk::PipelineStageFlagBits::eAllCommands,
                vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite);

        vk::BufferMemoryBarrier toHost{};
        toHost.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
        toHost.dstAccessMask = vk::AccessFlagBits::eHostRead;
        toHost.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toHost.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toHost.buffer = host.GetBuffer();
        toHost.size = VK_WHOLE_SIZE;
        cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eHost, {}, {},
                            toHost, {});
    });

    // Memory the GPU wrote and the host reads: invalidated where it is not coherent.
    vmaInvalidateAllocation(f.device->GetAllocator(), host.GetAllocation(), 0, VK_WHOLE_SIZE);

    std::vector<uint8_t> out(static_cast<size_t>(bytes));
    std::memcpy(out.data(), host.GetMappedData(), out.size());
    return out;
}

// ---- Decoders ---------------------------------------------------------------------

// R8G8B8A8 or B8G8R8A8 bytes as RGBA, four channels (`bgra` swaps the first and third).
// No transfer function is applied: an Srgb format's bytes are the encoded values, which
// is what a display-space oracle is written in.
inline Image8 ToRgba8(const std::vector<uint8_t>& raw, uint32_t width, uint32_t height, bool bgra = false) {
    if (raw.size() != static_cast<size_t>(width) * height * 4) {
        throw std::runtime_error("GpuHarness::ToRgba8: " + std::to_string(raw.size()) + " bytes is not " +
                                 std::to_string(width) + "x" + std::to_string(height) + " RGBA8");
    }
    Image8 image{width, height, 4, raw};
    if (bgra) {
        for (size_t i = 0; i + 3 < image.data.size(); i += 4) std::swap(image.data[i], image.data[i + 2]);
    }
    return image;
}

inline Image8 ToR8(const std::vector<uint8_t>& raw, uint32_t width, uint32_t height) {
    if (raw.size() != static_cast<size_t>(width) * height) {
        throw std::runtime_error("GpuHarness::ToR8: " + std::to_string(raw.size()) + " bytes is not " +
                                 std::to_string(width) + "x" + std::to_string(height) + " R8");
    }
    return Image8{width, height, 1, raw};
}

// The depth aspect of a D32Sfloat image: one float per pixel, the value the depth test
// compared (0 at the near plane and 1 at the far, in this engine's zero-to-one clip).
inline ImageF ToDepth32(const std::vector<uint8_t>& raw, uint32_t width, uint32_t height) {
    if (raw.size() != static_cast<size_t>(width) * height * 4) {
        throw std::runtime_error("GpuHarness::ToDepth32: " + std::to_string(raw.size()) + " bytes is not " +
                                 std::to_string(width) + "x" + std::to_string(height) + " D32");
    }
    ImageF image{width, height, 1, std::vector<float>(static_cast<size_t>(width) * height)};
    std::memcpy(image.data.data(), raw.data(), raw.size());
    return image;
}

// IEEE 754 binary16 to float, by hand: no library's rounding mode or denormal flushing is
// in the way, and the engine's HDR target (R16G16B16A16Sfloat) has no other reader.
inline float HalfToFloat(uint16_t half) {
    const uint32_t sign = static_cast<uint32_t>(half & 0x8000u) << 16;
    uint32_t exponent = (half >> 10) & 0x1Fu;
    uint32_t mantissa = half & 0x3FFu;
    uint32_t bits = 0;
    if (exponent == 0) {
        if (mantissa == 0) {
            bits = sign;   // a signed zero
        } else {
            // A subnormal half is a normal float: shift the mantissa up until its top bit
            // is the implicit one.
            exponent = 127 - 15 + 1;
            while ((mantissa & 0x400u) == 0) { mantissa <<= 1; --exponent; }
            mantissa &= 0x3FFu;
            bits = sign | (exponent << 23) | (mantissa << 13);
        }
    } else if (exponent == 0x1Fu) {
        bits = sign | 0x7F800000u | (mantissa << 13);   // infinity, or a NaN with its payload
    } else {
        bits = sign | ((exponent + (127 - 15)) << 23) | (mantissa << 13);
    }
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

// R32G32B32A32Sfloat as four floats a pixel: what a shader wrote, with nothing rounded.
inline ImageF ToFloat32x4(const std::vector<uint8_t>& raw, uint32_t width, uint32_t height) {
    if (raw.size() != static_cast<size_t>(width) * height * 16) {
        throw std::runtime_error("GpuHarness::ToFloat32x4: " + std::to_string(raw.size()) + " bytes is not " +
                                 std::to_string(width) + "x" + std::to_string(height) + " RGBA32F");
    }
    ImageF image{width, height, 4, std::vector<float>(static_cast<size_t>(width) * height * 4)};
    std::memcpy(image.data.data(), raw.data(), raw.size());
    return image;
}

// R16G16B16A16Sfloat as four floats a pixel.
inline ImageF ToFloat16x4(const std::vector<uint8_t>& raw, uint32_t width, uint32_t height) {
    if (raw.size() != static_cast<size_t>(width) * height * 8) {
        throw std::runtime_error("GpuHarness::ToFloat16x4: " + std::to_string(raw.size()) + " bytes is not " +
                                 std::to_string(width) + "x" + std::to_string(height) + " RGBA16F");
    }
    ImageF image{width, height, 4, std::vector<float>(static_cast<size_t>(width) * height * 4)};
    for (size_t i = 0; i < image.data.size(); ++i) {
        uint16_t half = 0;
        std::memcpy(&half, raw.data() + i * 2, sizeof half);
        image.data[i] = HalfToFloat(half);
    }
    return image;
}

// ---- Comparing --------------------------------------------------------------------

// How two images differ. A pixel "differs" when ANY of its channels is further apart than
// the tolerance. `maxDelta` is the largest channel difference anywhere (whatever the
// tolerance, so a test can print how close it came), `box` the smallest rectangle that
// holds every differing pixel (inclusive, x0 > x1 when none). Images of different sizes
// or channel counts do not compare: `sameShape` is false and nothing else is meaningful.
//
// NOT A NUMBER AND INFINITY (a float image: an HDR pass that divides zero by zero writes
// NaN, which a picture of plain finite values never shows). A NaN is never equal to
// anything, itself included, and an infinity is equal only to the same infinity; any other
// difference involving one is an INFINITE difference (`maxDelta` is infinity, never NaN),
// which no tolerance excuses. Plain arithmetic would have failed every comparison with a
// NaN in it and so reported an image of nothing but NaN as identical to zeros.
struct ImageDiff {
    bool sameShape{true};
    uint64_t differing{0};
    double maxDelta{0.0};
    uint32_t x0{0xFFFFFFFFu};
    uint32_t y0{0xFFFFFFFFu};
    uint32_t x1{0};
    uint32_t y1{0};

    bool Identical() const { return sameShape && differing == 0; }

    std::string Describe() const {
        if (!sameShape) return "images of different shapes";
        if (differing == 0) return "no pixel differs by more than the tolerance (largest difference " +
                                   std::to_string(maxDelta) + ")";
        return std::to_string(differing) + " pixel(s) differ, largest difference " + std::to_string(maxDelta) +
               ", within (" + std::to_string(x0) + "," + std::to_string(y0) + ")-(" + std::to_string(x1) + "," +
               std::to_string(y1) + ")";
    }
};

// How far apart two channel values are, as described above ImageDiff: never NaN.
inline double ChannelDelta(double a, double b) {
    if (a == b) return 0.0;   // the same value, and the same-signed infinities (whose difference is NaN)
    const double delta = std::fabs(a - b);
    return std::isfinite(delta) ? delta : std::numeric_limits<double>::infinity();
}

template <class T>
ImageDiff DiffImages(const Image<T>& a, const Image<T>& b, double tolerance = 0.0) {
    ImageDiff diff;
    if (a.width != b.width || a.height != b.height || a.channels != b.channels) {
        diff.sameShape = false;
        return diff;
    }
    for (uint32_t y = 0; y < a.height; ++y) {
        for (uint32_t x = 0; x < a.width; ++x) {
            bool differs = false;
            for (uint32_t c = 0; c < a.channels; ++c) {
                const double delta = ChannelDelta(static_cast<double>(a.At(x, y, c)), static_cast<double>(b.At(x, y, c)));
                diff.maxDelta = std::max(diff.maxDelta, delta);
                if (delta > tolerance) differs = true;
            }
            if (differs) {
                ++diff.differing;
                diff.x0 = std::min(diff.x0, x);
                diff.y0 = std::min(diff.y0, y);
                diff.x1 = std::max(diff.x1, x);
                diff.y1 = std::max(diff.y1, y);
            }
        }
    }
    return diff;
}

// How many pixels satisfy `predicate(x, y)`. The predicate reads what it needs from the
// image itself: it is told where, so the same call counts a region as easily as a picture.
template <class T>
uint64_t CountIf(const Image<T>& image, const std::function<bool(uint32_t x, uint32_t y)>& predicate) {
    uint64_t count = 0;
    for (uint32_t y = 0; y < image.height; ++y) {
        for (uint32_t x = 0; x < image.width; ++x) {
            if (predicate(x, y)) ++count;
        }
    }
    return count;
}

// The mean of channel `c` over the pixels x0 <= x < x1, y0 <= y < y1, clamped to the
// image. Zero for an empty rectangle: callers that need to tell are checking the
// rectangle's size themselves.
template <class T>
double RegionMean(const Image<T>& image, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1, uint32_t c = 0) {
    x1 = std::min(x1, image.width);
    y1 = std::min(y1, image.height);
    double sum = 0.0;
    uint64_t count = 0;
    for (uint32_t y = y0; y < y1; ++y) {
        for (uint32_t x = x0; x < x1; ++x) {
            sum += static_cast<double>(image.At(x, y, c));
            ++count;
        }
    }
    return count == 0 ? 0.0 : sum / static_cast<double>(count);
}

} // namespace Supersonic::test
