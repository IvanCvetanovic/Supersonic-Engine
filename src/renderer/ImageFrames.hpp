#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace Supersonic {

// Which frame slot last drew into each swapchain image, and whether that submission can still be running when the image
// comes round again.
//
// A slot's fence is used again every `slots` submissions, so remembering the fence that last drew into an image is not
// enough: with two slots and three images taken in turn, that fence has since been submitted by the frame just before this
// one, and waiting on it let the CPU run no further ahead than one frame whenever the GPU was the slower side.
//
// The caller asks after it has waited on the fence of the slot it is about to record, so only the newest `slots - 1`
// submissions can still be running.
class ImageFrames {
public:
    explicit ImageFrames(std::uint32_t slots) : m_slots(slots) {}

    // Forgets everything, for a swapchain of `images` images and fences that are all new.
    void Reset(std::size_t images) {
        m_images.assign(images, Image{});
        m_submitted = 0;
    }

    // The slot whose fence must still be waited on before `image` is drawn into again, or nothing.
    [[nodiscard]] std::optional<std::uint32_t> SlotToWaitOn(std::size_t image) const {
        const Image& last = m_images.at(image);
        if (last.submission == 0 || last.submission + (m_slots - 1) <= m_submitted) return std::nullopt;
        return last.slot;
    }

    // A submission from `slot` that draws into `image` was handed to the queue.
    void Submitted(std::size_t image, std::uint32_t slot) { m_images.at(image) = Image{++m_submitted, slot}; }

private:
    struct Image {
        std::uint64_t submission = 0;   // 1 for the first since Reset; 0 is never
        std::uint32_t slot = 0;
    };
    std::vector<Image> m_images;
    std::uint64_t m_submitted = 0;
    std::uint32_t m_slots;
};

} // namespace Supersonic
