#include "core/HeightmapImage.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <memory>
#include <string>

#if defined(_WIN32)
#include <filesystem>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <stb_image.h>

#include "core/TerrainGenerator.hpp"

namespace Supersonic {

namespace {

std::atomic<uint64_t> g_bytesRead{0};

// The size is a file's claim, so it is held to the procedural collider's own limits before anything is sized from it.
bool sizeIsAcceptable(uint64_t width, uint64_t depth, std::string& error) {
    if (width < 2 || depth < 2) {
        error = "a heightmap needs at least 2 x 2 samples (this one claims " + std::to_string(width) + " x " + std::to_string(depth) + ")";
        return false;
    }
    if (width > TerrainGenerator::kMaxHeightfieldSide || depth > TerrainGenerator::kMaxHeightfieldSide ||
        width * depth > TerrainGenerator::kMaxHeightfieldCells) {
        error = "a heightmap of " + std::to_string(width) + " x " + std::to_string(depth) + " is larger than the " +
                std::to_string(TerrainGenerator::kMaxHeightfieldSide) + " a side (" + std::to_string(TerrainGenerator::kMaxHeightfieldCells) +
                " cells) a terrain is built from";
        return false;
    }
    return true;
}

// The sentence for a raw file whose length is not 2 x width x depth, the same whether it is said from a file's size (Load, which has not read it) or from its bytes
// (DecodeRaw16): the usual mistake is a square file given the wrong side, so it says what side it would be.
std::string rawLengthSentence(uint32_t width, uint32_t depth, uint64_t size) {
    std::string error = "a raw heightmap of " + std::to_string(width) + " x " + std::to_string(depth) + " 16-bit samples is " + std::to_string(2ull * width * depth) +
                        " bytes and this file is " + std::to_string(size);
    if (const uint32_t side = Heightmap::InferSquareSide(size); side != 0) error += " (it would be " + std::to_string(side) + " x " + std::to_string(side) + ")";
    return error;
}

// The whole of a file, the way AudioClip.cpp reads one: UTF-8 paths on Windows, a refusal for a file that is not there, one that is
// empty and one past `maxBytes` (decided from its length, before the buffer is sized). `admit`, when there is one, is asked the file's length before anything is read and
// can refuse it with a sentence of its own: a raw heightmap's length is the whole of its format, so a file that cannot be one is never read.
bool readWholeFile(const std::string& path, uint64_t maxBytes, const std::function<bool(uint64_t, std::string&)>& admit, std::vector<uint8_t>& bytes, std::string& error) {
#if defined(_WIN32)
    std::ifstream file;
    const int wide = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    if (wide > 0) {
        std::wstring wpath(static_cast<std::size_t>(wide), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wpath.data(), wide);
        wpath.resize(static_cast<std::size_t>(wide - 1));
        file.open(std::filesystem::path(wpath), std::ios::binary | std::ios::ate);
    } else {
        file.open(path, std::ios::binary | std::ios::ate);
    }
#else
    std::ifstream file(path, std::ios::binary | std::ios::ate);
#endif
    if (!file.is_open()) {
        error = "cannot open the file";
        return false;
    }
    const std::streamoff size = file.tellg();
    if (size < 0) {
        error = "cannot read the file's size";
        return false;
    }
    if (size == 0) {
        error = "the file is empty";
        return false;
    }
    if (static_cast<uint64_t>(size) > maxBytes) {
        error = "the file is " + std::to_string(static_cast<uint64_t>(size)) + " bytes, past the " + std::to_string(maxBytes) +
                " a heightmap is read from";
        return false;
    }
    if (admit && !admit(static_cast<uint64_t>(size), error)) return false;
    bytes.resize(static_cast<size_t>(size));
    file.seekg(0, std::ios::beg);
    file.read(reinterpret_cast<char*>(bytes.data()), size);
    g_bytesRead.fetch_add(static_cast<uint64_t>(file.gcount()), std::memory_order_relaxed);
    if (!file) {
        error = "the file could not be read to its end";
        bytes.clear();
        return false;
    }
    return true;
}

const char* stbReason() {
    const char* reason = stbi_failure_reason();
    return reason != nullptr ? reason : "unknown";
}

} // namespace

uint64_t Heightmap::BytesRead() { return g_bytesRead.load(std::memory_order_relaxed); }

Heightmap::Format Heightmap::FormatOfPath(std::string_view path) {
    const size_t dot = path.find_last_of('.');
    if (dot == std::string_view::npos) return Format::Unknown;
    const size_t slash = path.find_last_of("/\\");
    if (slash != std::string_view::npos && dot < slash) return Format::Unknown;
    const std::string_view ext = path.substr(dot);
    const auto is = [&ext](std::string_view lower) {
        return ext.size() == lower.size() &&
               std::equal(ext.begin(), ext.end(), lower.begin(), [](char a, char b) { return static_cast<char>(std::tolower(static_cast<unsigned char>(a))) == b; });
    };
    if (is(".png")) return Format::Png;
    if (is(".r16") || is(".raw")) return Format::Raw16;
    return Format::Unknown;
}

uint64_t Heightmap::ContentHash(const HeightmapImage& image) {
    uint64_t hash = 14695981039346656037ull;
    const auto byte = [&hash](uint8_t b) {
        hash ^= b;
        hash *= 1099511628211ull;
    };
    const auto word = [&byte](uint32_t value) {
        for (int i = 0; i < 4; ++i) byte(static_cast<uint8_t>(value >> (8 * i)));
    };
    word(image.width);
    word(image.depth);
    word(image.maxSample);
    for (const uint16_t sample : image.samples) {
        byte(static_cast<uint8_t>(sample & 0xFFu));
        byte(static_cast<uint8_t>(sample >> 8));
    }
    return hash == 0 ? 1 : hash;
}

float Heightmap::HeightOf(uint16_t sample, uint32_t maxSample, float heightScale) {
    return static_cast<float>(static_cast<double>(sample) * static_cast<double>(heightScale) / static_cast<double>(maxSample));
}

bool Heightmap::ToHeights(const HeightmapImage& image, float heightScale, std::vector<float>& heights, std::string& error) {
    heights.clear();
    if (!image.valid()) {
        error = "the heightmap holds no samples";
        return false;
    }
    if (!std::isfinite(heightScale)) {
        error = "the height scale is not a finite number";
        return false;
    }
    heights.resize(image.samples.size());
    for (size_t i = 0; i < image.samples.size(); ++i) heights[i] = HeightOf(image.samples[i], image.maxSample, heightScale);
    return true;
}

uint32_t Heightmap::InferSquareSide(uint64_t fileBytes) {
    if (fileBytes % 2 != 0) return 0;
    const uint64_t samples = fileBytes / 2;
    if (samples < 4 || samples > TerrainGenerator::kMaxHeightfieldCells) return 0;
    uint64_t side = static_cast<uint64_t>(std::sqrt(static_cast<double>(samples)));
    while (side * side > samples) --side;
    while ((side + 1) * (side + 1) <= samples) ++side;
    if (side * side != samples || side < 2 || side > TerrainGenerator::kMaxHeightfieldSide) return 0;
    return static_cast<uint32_t>(side);
}

bool Heightmap::DecodeRaw16(const uint8_t* bytes, size_t size, uint32_t width, uint32_t depth, HeightmapImage& out, std::string& error) {
    out = HeightmapImage{};
    if (!sizeIsAcceptable(width, depth, error)) return false;
    const uint64_t expected = 2ull * width * depth;
    if (bytes == nullptr || size != expected) {
        error = rawLengthSentence(width, depth, size);
        return false;
    }
    out.width = width;
    out.depth = depth;
    out.maxSample = 65535;
    out.samples.resize(static_cast<size_t>(width) * depth);
    for (size_t i = 0; i < out.samples.size(); ++i) {
        out.samples[i] = static_cast<uint16_t>(bytes[2 * i] | (bytes[2 * i + 1] << 8));
    }
    out.contentHash = ContentHash(out);
    return true;
}

bool Heightmap::DecodePng(const uint8_t* bytes, size_t size, HeightmapImage& out, std::string& error) {
    out = HeightmapImage{};
    static const uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (bytes == nullptr || size < sizeof kSignature || std::memcmp(bytes, kSignature, sizeof kSignature) != 0) {
        error = "not a PNG file (it does not begin with the PNG signature)";
        return false;
    }
    if (size > static_cast<size_t>(INT_MAX)) {
        error = "the PNG is too large to decode in one piece";
        return false;
    }
    const int length = static_cast<int>(size);

    // The header first: the claimed size is checked BEFORE the decoder allocates from it.
    int width = 0;
    int height = 0;
    int channels = 0;
    if (stbi_info_from_memory(bytes, length, &width, &height, &channels) == 0) {
        error = std::string("the PNG header cannot be read: ") + stbReason();
        return false;
    }
    if (!sizeIsAcceptable(static_cast<uint64_t>(std::max(width, 0)), static_cast<uint64_t>(std::max(height, 0)), error)) return false;
    if (channels != 1 && channels != 2) {
        error = std::string("the picture is ") + (channels == 3 ? "colour (RGB or a palette)" : "colour (RGBA)") +
                ", and a heightmap is 8 or 16 bits of gray";
        return false;
    }

    int decodedWidth = 0;
    int decodedHeight = 0;
    int decodedChannels = 0;
    const bool sixteen = stbi_is_16_bit_from_memory(bytes, length) != 0;
    if (sixteen) {
        std::unique_ptr<stbi_us, decltype(&stbi_image_free)> pixels(
            stbi_load_16_from_memory(bytes, length, &decodedWidth, &decodedHeight, &decodedChannels, 1), &stbi_image_free);
        if (!pixels) {
            error = std::string("the PNG cannot be decoded: ") + stbReason();
            return false;
        }
        if (decodedWidth != width || decodedHeight != height) {
            error = "the PNG decoded to another size than its header claims";
            return false;
        }
        out.samples.assign(pixels.get(), pixels.get() + static_cast<size_t>(width) * static_cast<size_t>(height));
        out.maxSample = 65535;
    } else {
        std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
            stbi_load_from_memory(bytes, length, &decodedWidth, &decodedHeight, &decodedChannels, 1), &stbi_image_free);
        if (!pixels) {
            error = std::string("the PNG cannot be decoded: ") + stbReason();
            return false;
        }
        if (decodedWidth != width || decodedHeight != height) {
            error = "the PNG decoded to another size than its header claims";
            return false;
        }
        out.samples.resize(static_cast<size_t>(width) * static_cast<size_t>(height));
        for (size_t i = 0; i < out.samples.size(); ++i) out.samples[i] = pixels.get()[i];
        out.maxSample = 255;
    }
    out.width = static_cast<uint32_t>(width);
    out.depth = static_cast<uint32_t>(height);
    out.contentHash = ContentHash(out);
    return true;
}

bool Heightmap::Load(const std::string& path, uint32_t rawWidth, uint32_t rawDepth, HeightmapImage& out, std::string& error, uint64_t maxBytes) {
    out = HeightmapImage{};
    const Format format = FormatOfPath(path);
    if (format == Format::Unknown) {
        error = path + ": not a heightmap file (the extension is none of .png, .r16, .raw)";
        return false;
    }
    std::vector<uint8_t> bytes;
    std::string why;
    // A raw file is exactly 2 x width x depth bytes and nothing else (DecodeRaw16 holds it to that), and the size is the collider's claim, held to the caps first: both
    // are decided from the file's length, so a file that cannot be the terrain asked for is refused before it is read, whatever its size (up to the 256 MiB the
    // reader allows).
    const std::function<bool(uint64_t, std::string&)> rawAdmit = [rawWidth, rawDepth](uint64_t size, std::string& why) {
        if (!sizeIsAcceptable(rawWidth, rawDepth, why)) return false;
        if (size != 2ull * rawWidth * rawDepth) {
            why = rawLengthSentence(rawWidth, rawDepth, size);
            return false;
        }
        return true;
    };
    if (!readWholeFile(path, maxBytes, format == Format::Raw16 ? rawAdmit : std::function<bool(uint64_t, std::string&)>{}, bytes, why)) {
        error = path + ": " + why;
        return false;
    }
    const bool ok = format == Format::Png ? DecodePng(bytes.data(), bytes.size(), out, why)
                                          : DecodeRaw16(bytes.data(), bytes.size(), rawWidth, rawDepth, out, why);
    if (!ok) {
        error = path + ": " + why;
        return false;
    }
    return true;
}

} // namespace Supersonic
