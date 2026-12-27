#include "core/HeightmapImage.hpp"
#include "core/AssetIO.hpp"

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
#include <utility>
#include <vector>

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
    if (AssetIO::Mounted(path)) {   // out of a mounted source (HU12): the same refusals, and the length is asked before the bytes are read
        const AssetIO::Info info = AssetIO::Stat(path);
        if (info.size == 0) {
            error = "the file is empty";
            return false;
        }
        if (info.size > maxBytes) {
            error = "the file is " + std::to_string(info.size) + " bytes, past the " + std::to_string(maxBytes) + " a heightmap is read from";
            return false;
        }
        if (admit && !admit(info.size, error)) return false;
        std::string why;
        if (!AssetIO::Read(path, bytes, why)) {
            error = why;
            return false;
        }
        g_bytesRead.fetch_add(static_cast<uint64_t>(bytes.size()), std::memory_order_relaxed);
        return true;
    }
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

// What a PNG's header says about its pixel data, and where the data is. The chunks are walked the way stb walks them (the signature, then chunks of length, type, data and a
// checksum nobody here reads, until IEND, whose header is the last thing read), so that the stream measured here is the stream stb is handed.
struct PngStream {
    uint32_t width{0};
    uint32_t height{0};
    uint8_t bitDepth{0};
    uint8_t colorType{0};
    uint8_t interlace{0};
    std::vector<uint8_t> joined;           // the IDAT chunks as one stream, when there is more than one
    const uint8_t* data{nullptr};          // the stream: into the file for a single chunk, `joined` otherwise
    size_t length{0};
};

uint32_t readBigEndian32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

bool walkPng(const uint8_t* bytes, size_t size, PngStream& out, std::string& why) {
    size_t at = 8;   // past the signature, which the caller has checked
    bool sawHeader = false;
    size_t pieces = 0;
    const uint8_t* firstPiece = nullptr;
    size_t firstLength = 0;
    std::vector<std::pair<const uint8_t*, size_t>> all;
    for (;;) {
        if (size - at < 8) {
            why = "the PNG is cut short (its chunks end before IEND)";
            return false;
        }
        const uint64_t length = readBigEndian32(bytes + at);
        const char* type = reinterpret_cast<const char*>(bytes + at + 4);
        if (std::memcmp(type, "IEND", 4) == 0) break;
        if (length > size - at - 8 || size - at - 8 - length < 4) {
            why = "the PNG is cut short (a chunk runs past the end of the file)";
            return false;
        }
        const uint8_t* body = bytes + at + 8;
        if (std::memcmp(type, "CgBI", 4) == 0) {   // the one chunk stb accepts before IHDR: an iPhone's, whose pixels are not in the order a decoder expects
            why = "an iPhone-optimised PNG (CgBI) is not a heightmap";
            return false;
        }
        if (!sawHeader && std::memcmp(type, "IHDR", 4) != 0) {
            why = "the PNG does not begin with its header chunk";
            return false;
        }
        if (std::memcmp(type, "IHDR", 4) == 0) {
            if (sawHeader || length != 13) {
                why = "the PNG's header chunk is not one chunk of 13 bytes";
                return false;
            }
            sawHeader = true;
            out.width = readBigEndian32(body);
            out.height = readBigEndian32(body + 4);
            out.bitDepth = body[8];
            out.colorType = body[9];
            out.interlace = body[12];
        } else if (std::memcmp(type, "IDAT", 4) == 0) {
            all.emplace_back(body, static_cast<size_t>(length));
            if (pieces++ == 0) {
                firstPiece = body;
                firstLength = static_cast<size_t>(length);
            }
        }
        at += 12 + static_cast<size_t>(length);
    }
    if (!sawHeader) {
        why = "the PNG has no header chunk";
        return false;
    }
    if (pieces == 0) {
        why = "the PNG has no pixel data (no IDAT chunk)";
        return false;
    }
    if (pieces == 1) {
        out.data = firstPiece;
        out.length = firstLength;
    } else {
        for (const auto& piece : all) out.joined.insert(out.joined.end(), piece.first, piece.first + piece.second);
        out.data = out.joined.data();
        out.length = out.joined.size();
    }
    return true;
}

// The bytes of the filtered scanlines a header describes: every row is a filter byte and its pixels packed to a whole byte, and an Adam7 picture is seven smaller ones
// (a pass starts at (xStart, yStart) of the picture and takes every xStep-th pixel of every yStep-th row, and one with no pixel has no rows at all).
uint64_t pngScanlineBytes(uint32_t width, uint32_t height, uint8_t bitDepth, uint8_t colorType, bool interlaced) {
    static const int64_t kComponents[7] = {1, 0, 3, 1, 2, 0, 4};   // by colour type; 1 and 5 are not colour types
    const int64_t bitsPerPixel = kComponents[colorType % 7] * bitDepth;
    const auto picture = [bitsPerPixel](int64_t w, int64_t h) -> uint64_t {
        if (w <= 0 || h <= 0) return 0;
        return static_cast<uint64_t>(h) * static_cast<uint64_t>(1 + ((w * bitsPerPixel + 7) >> 3));
    };
    if (!interlaced) return picture(width, height);
    static const int64_t kXStart[7] = {0, 4, 0, 2, 0, 1, 0};
    static const int64_t kYStart[7] = {0, 0, 4, 0, 2, 0, 1};
    static const int64_t kXStep[7] = {8, 8, 4, 4, 2, 2, 1};
    static const int64_t kYStep[7] = {8, 8, 8, 4, 4, 2, 2};
    uint64_t total = 0;
    for (int pass = 0; pass < 7; ++pass) {
        total += picture((static_cast<int64_t>(width) - kXStart[pass] + kXStep[pass] - 1) / kXStep[pass],
                         (static_cast<int64_t>(height) - kYStart[pass] + kYStep[pass] - 1) / kYStep[pass]);
    }
    return total;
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

    // THE PIXEL DATA, bounded by what the header says it is. The size above is a claim checked before anything is allocated from it, and stb's inflater is then handed
    // the IDAT chunks with no bound but its own 2 GiB: a deflate stream expands up to 1,032 to 1, so a 2 x 2 picture whose pixel data is a stream of zeros decoded to four
    // samples AFTER inflating every byte of it (a 300 KB file measured 47.6 MB and a 1.5 MB one 1.5 GB). The scanlines are a number the header decides, so the stream is
    // inflated once here into a buffer of exactly that size plus a little slack, which stb's own check asks no more of (it refuses less than the picture and ignores more),
    // and a stream that does not fit is refused without being inflated further. The result is thrown away and stb inflates its own (the price of not owning a PNG decoder:
    // the 2 x 2 file that was a bomb costs the bound, and a picture that is what its header says costs one extra inflate of itself).
    {
        PngStream stream;
        std::string why;
        if (!walkPng(bytes, size, stream, why)) {
            error = "the PNG cannot be decoded: " + why;
            return false;
        }
        if (stream.width != static_cast<uint32_t>(width) || stream.height != static_cast<uint32_t>(height)) {
            error = "the PNG cannot be decoded: its header chunk and its size disagree";
            return false;
        }
        const uint64_t expected = pngScanlineBytes(stream.width, stream.height, stream.bitDepth, stream.colorType, stream.interlace == 1);
        // A deflate stream never inflates to more than 1,032 times its own length (a match of 258 bytes costs at least a few bits), so a stream that is too short to hold
        // the picture is known to be before anything is allocated for it.
        if (expected > static_cast<uint64_t>(stream.length) * 1040 + 1024) {
            error = "the PNG cannot be decoded: its pixel data (" + std::to_string(stream.length) + " bytes) cannot hold the picture its header describes (" +
                    std::to_string(expected) + " bytes of scanlines)";
            return false;
        }
        const uint64_t limit = expected + std::max<uint64_t>(4096, expected / 32);
        if (limit > static_cast<uint64_t>(INT_MAX)) {
            error = "the PNG cannot be decoded: its header describes more pixel data than one piece can hold";
            return false;
        }
        std::unique_ptr<char[]> inflated(new char[static_cast<size_t>(limit)]);   // not zeroed: the inflater writes what it reads
        const int got = stbi_zlib_decode_buffer(inflated.get(), static_cast<int>(limit), reinterpret_cast<const char*>(stream.data), static_cast<int>(stream.length));
        if (got < 0) {
            error = std::string("the PNG cannot be decoded: its pixel data is not a deflate stream that fits the picture its header describes (") + std::to_string(expected) +
                    " bytes of scanlines, and no more than " + std::to_string(limit) + " are read). It inflates to more than that, or it is not valid: " + stbReason();
            return false;
        }
        if (static_cast<uint64_t>(got) < expected) {
            error = "the PNG cannot be decoded: its pixel data inflates to " + std::to_string(got) + " bytes and the picture its header describes needs " +
                    std::to_string(expected) + " bytes of scanlines";
            return false;
        }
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
    const std::function<bool(uint64_t, std::string&)> rawAdmit = [rawWidth, rawDepth](uint64_t size, std::string& refusal) {
        if (!sizeIsAcceptable(rawWidth, rawDepth, refusal)) return false;
        if (size != 2ull * rawWidth * rawDepth) {
            refusal = rawLengthSentence(rawWidth, rawDepth, size);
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
