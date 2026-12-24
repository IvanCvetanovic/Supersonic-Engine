#include "core/ImagePixels.hpp"

namespace Supersonic::ImagePixels {

std::vector<uint8_t> PackOpaqueRgba(const uint8_t* source, uint32_t width, uint32_t height,
                                    std::size_t rowPitch, ChannelOrder order) {
    const std::size_t rowBytes = static_cast<std::size_t>(width) * 4;
    if (!source || width == 0 || height == 0 || rowPitch < rowBytes) return {};

    // Which source byte lands in the output's red and blue. Green stays where
    // it is in both orders.
    const std::size_t red = order == ChannelOrder::Bgra ? 2 : 0;
    const std::size_t blue = order == ChannelOrder::Bgra ? 0 : 2;

    std::vector<uint8_t> out(rowBytes * height);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* in = source + static_cast<std::size_t>(y) * rowPitch;
        uint8_t* row = out.data() + static_cast<std::size_t>(y) * rowBytes;
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t* pixel = in + static_cast<std::size_t>(x) * 4;
            uint8_t* packed = row + static_cast<std::size_t>(x) * 4;
            packed[0] = pixel[red];
            packed[1] = pixel[1];
            packed[2] = pixel[blue];
            packed[3] = 255;
        }
    }
    return out;
}

void FixAlphaBorder(uint8_t* rgba, uint32_t width, uint32_t height) {
    if (!rgba || width == 0 || height == 0) return;

    // In place, with no copy, and the answer is the one Godot's copy gives:
    // only texels below the threshold are written, only their RGB, and only
    // the RGB of texels at or above it is read. Alpha decides who is who and
    // is never changed, so a filled texel is never read as a neighbour.
    const uint8_t* source = rgba;

    const int w = static_cast<int>(width);
    const int h = static_cast<int>(height);
    const auto at = [w](int x, int y) {
        return (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                static_cast<std::size_t>(x)) * 4;
    };

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (source[at(x, y) + 3] >= kFixAlphaThreshold) continue;

            bool found = false;
            std::size_t closest = 0;
            int closestDistance = 0;
            const int fromY = y - kFixAlphaRadius > 0 ? y - kFixAlphaRadius : 0;
            const int toY = y + kFixAlphaRadius < h - 1 ? y + kFixAlphaRadius : h - 1;
            const int fromX = x - kFixAlphaRadius > 0 ? x - kFixAlphaRadius : 0;
            const int toX = x + kFixAlphaRadius < w - 1 ? x + kFixAlphaRadius : w - 1;
            for (int ny = fromY; ny <= toY; ++ny) {
                for (int nx = fromX; nx <= toX; ++nx) {
                    const int dx = x - nx;
                    const int dy = y - ny;
                    const int distance = dx * dx + dy * dy;
                    // Strictly nearer, so the first in row-major order keeps
                    // a tie, as Godot's loop does.
                    if (found && distance >= closestDistance) continue;
                    if (source[at(nx, ny) + 3] < kFixAlphaThreshold) continue;
                    found = true;
                    closest = at(nx, ny);
                    closestDistance = distance;
                }
            }
            if (!found) continue;

            uint8_t* texel = rgba + at(x, y);
            texel[0] = source[closest + 0];
            texel[1] = source[closest + 1];
            texel[2] = source[closest + 2];
        }
    }
}

uint32_t MipLevelCount(uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) return 0;
    uint32_t levels = 1;
    for (uint32_t largest = width > height ? width : height; largest > 1; largest >>= 1) ++levels;
    return levels;
}

std::size_t MipChainBytes(uint32_t width, uint32_t height, uint32_t levels) {
    std::size_t bytes = 0;
    for (uint32_t level = 0; level < levels; ++level) {
        bytes += static_cast<std::size_t>(MipExtent(width, level)) * MipExtent(height, level) * 4u;
    }
    return bytes;
}

namespace {

// One level from the one above it. Positions along a row are counted in units of 1 / outWidth texel of the source: destination x covers [x * width, (x + 1) * width)
// and source s covers [s * outWidth, (s + 1) * outWidth), so the weight of s is the overlap, an integer, and the weights of a destination texel add to width.
std::vector<uint8_t> halve(const uint8_t* source, uint32_t width, uint32_t height) {
    const uint32_t outWidth = MipExtent(width, 1);
    const uint32_t outHeight = MipExtent(height, 1);
    std::vector<uint8_t> out(static_cast<std::size_t>(outWidth) * outHeight * 4u);
    const uint64_t total = static_cast<uint64_t>(width) * height;
    const auto overlap = [](uint64_t from, uint64_t to, uint64_t otherFrom, uint64_t otherTo) {
        const uint64_t low = from > otherFrom ? from : otherFrom;
        const uint64_t high = to < otherTo ? to : otherTo;
        return high > low ? high - low : 0;
    };
    for (uint32_t y = 0; y < outHeight; ++y) {
        const uint64_t y0 = static_cast<uint64_t>(y) * height;
        for (uint32_t x = 0; x < outWidth; ++x) {
            const uint64_t x0 = static_cast<uint64_t>(x) * width;
            uint64_t weighted[3] = {0, 0, 0};   // colour x alpha x weight
            uint64_t plain[3] = {0, 0, 0};      // colour x weight
            uint64_t alpha = 0;                 // alpha x weight
            for (uint32_t sy = static_cast<uint32_t>(y0 / outHeight); sy < height && sy * static_cast<uint64_t>(outHeight) < y0 + height; ++sy) {
                const uint64_t wy = overlap(y0, y0 + height, static_cast<uint64_t>(sy) * outHeight, static_cast<uint64_t>(sy + 1) * outHeight);
                for (uint32_t sx = static_cast<uint32_t>(x0 / outWidth); sx < width && sx * static_cast<uint64_t>(outWidth) < x0 + width; ++sx) {
                    const uint64_t weight = wy * overlap(x0, x0 + width, static_cast<uint64_t>(sx) * outWidth, static_cast<uint64_t>(sx + 1) * outWidth);
                    const uint8_t* texel = source + (static_cast<std::size_t>(sy) * width + sx) * 4u;
                    for (int c = 0; c < 3; ++c) {
                        weighted[c] += static_cast<uint64_t>(texel[c]) * texel[3] * weight;
                        plain[c] += static_cast<uint64_t>(texel[c]) * weight;
                    }
                    alpha += static_cast<uint64_t>(texel[3]) * weight;
                }
            }
            uint8_t* result = out.data() + (static_cast<std::size_t>(y) * outWidth + x) * 4u;
            for (int c = 0; c < 3; ++c) {
                const uint64_t numerator = alpha != 0 ? weighted[c] : plain[c];
                const uint64_t denominator = alpha != 0 ? alpha : total;
                result[c] = static_cast<uint8_t>((numerator + denominator / 2) / denominator);
            }
            result[3] = static_cast<uint8_t>((alpha + total / 2) / total);
        }
    }
    return out;
}

} // namespace

std::vector<std::vector<uint8_t>> BuildMipChain(const uint8_t* rgba, uint32_t width, uint32_t height) {
    std::vector<std::vector<uint8_t>> chain;
    const uint32_t levels = MipLevelCount(width, height);
    if (rgba == nullptr || levels < 2) return chain;
    chain.reserve(levels - 1);
    const uint8_t* above = rgba;
    for (uint32_t level = 1; level < levels; ++level) {
        chain.push_back(halve(above, MipExtent(width, level - 1), MipExtent(height, level - 1)));
        above = chain.back().data();
    }
    return chain;
}

} // namespace Supersonic::ImagePixels
