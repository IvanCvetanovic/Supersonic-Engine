#pragma once

// PNG files made in memory for the heightmap suites (S25): a valid PNG of any colour type and bit depth whose deflate stream is STORED
// (uncompressed blocks), so a test can say exactly which bytes the decoder is given without a compressor, and a file of a size the
// repository would not commit. tools/make_heightmap.py writes the committed fixtures with the same idea in another language; the decoder
// is held to both.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace Supersonic::heightmapfiles {

inline uint32_t pngCrc32(const uint8_t* data, size_t size) {
    static uint32_t table[256];
    static bool made = false;
    if (!made) {
        for (uint32_t n = 0; n < 256; ++n) {
            uint32_t c = n;
            for (int k = 0; k < 8; ++k) c = (c & 1u) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[n] = c;
        }
        made = true;
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i) crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

inline void pngPut32(std::vector<uint8_t>& out, uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(value >> shift));
}

inline void pngAddChunk(std::vector<uint8_t>& png, const char (&type)[5], const std::vector<uint8_t>& data) {
    pngPut32(png, static_cast<uint32_t>(data.size()));
    std::vector<uint8_t> body(type, type + 4);
    body.insert(body.end(), data.begin(), data.end());
    png.insert(png.end(), body.begin(), body.end());
    pngPut32(png, pngCrc32(body.data(), body.size()));
}

// A zlib stream of stored blocks over `raw`.
inline std::vector<uint8_t> pngStoredZlib(const std::vector<uint8_t>& raw) {
    std::vector<uint8_t> out{0x78, 0x01};
    size_t pos = 0;
    do {
        const size_t part = std::min<size_t>(65535, raw.size() - pos);
        const bool final = pos + part >= raw.size();
        out.push_back(final ? 1 : 0);
        out.push_back(static_cast<uint8_t>(part & 0xFF));
        out.push_back(static_cast<uint8_t>(part >> 8));
        out.push_back(static_cast<uint8_t>(~part & 0xFF));
        out.push_back(static_cast<uint8_t>((~part >> 8) & 0xFF));
        out.insert(out.end(), raw.begin() + static_cast<std::ptrdiff_t>(pos), raw.begin() + static_cast<std::ptrdiff_t>(pos + part));
        pos += part;
    } while (pos < raw.size());
    uint32_t a = 1;
    uint32_t b = 0;
    for (const uint8_t byte : raw) {
        a = (a + byte) % 65521u;
        b = (b + a) % 65521u;
    }
    pngPut32(out, (b << 16) | a);
    return out;
}

// `rows` is `height` scanlines of `rowBytes` already-packed bytes each; a filter byte of 0 is put in front of each. `palette` (RGB triples)
// adds a PLTE chunk, which colour type 3 needs.
inline std::vector<uint8_t> makePng(uint32_t width, uint32_t height, uint8_t bitDepth, uint8_t colorType, const std::vector<uint8_t>& rows,
                                    size_t rowBytes, const std::vector<uint8_t>& palette = {}) {
    std::vector<uint8_t> png{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<uint8_t> ihdr;
    pngPut32(ihdr, width);
    pngPut32(ihdr, height);
    ihdr.push_back(bitDepth);
    ihdr.push_back(colorType);
    ihdr.push_back(0);
    ihdr.push_back(0);
    ihdr.push_back(0);
    pngAddChunk(png, "IHDR", ihdr);
    if (!palette.empty()) pngAddChunk(png, "PLTE", palette);
    std::vector<uint8_t> raw;
    for (uint32_t z = 0; z < height; ++z) {
        raw.push_back(0);
        raw.insert(raw.end(), rows.begin() + static_cast<std::ptrdiff_t>(z * rowBytes), rows.begin() + static_cast<std::ptrdiff_t>((z + 1) * rowBytes));
    }
    pngAddChunk(png, "IDAT", pngStoredZlib(raw));
    pngAddChunk(png, "IEND", {});
    return png;
}

// The same file with its header claiming another size (the checksum rewritten), so a test can show that a size is refused from the header
// alone, before anything is allocated from it: the pixel data stays as it was.
inline std::vector<uint8_t> claimSize(std::vector<uint8_t> png, uint32_t width, uint32_t height) {
    // signature (8), IHDR length (4), "IHDR" (4), then width, height, five bytes, and the CRC of the type and the thirteen data bytes.
    const size_t data = 16;
    for (int i = 0; i < 4; ++i) {
        png[data + static_cast<size_t>(i)] = static_cast<uint8_t>(width >> (24 - 8 * i));
        png[data + 4 + static_cast<size_t>(i)] = static_cast<uint8_t>(height >> (24 - 8 * i));
    }
    const uint32_t crc = pngCrc32(png.data() + 12, 17);
    for (int i = 0; i < 4; ++i) png[data + 13 + static_cast<size_t>(i)] = static_cast<uint8_t>(crc >> (24 - 8 * i));
    return png;
}

// A grayscale PNG of 8 or 16 bits: `samples` row-major, one per pixel.
inline std::vector<uint8_t> grayPng(uint32_t width, uint32_t height, int bitDepth, const std::vector<uint16_t>& samples) {
    std::vector<uint8_t> rows;
    for (const uint16_t sample : samples) {
        if (bitDepth == 16) rows.push_back(static_cast<uint8_t>(sample >> 8));
        rows.push_back(static_cast<uint8_t>(sample & 0xFF));
    }
    return makePng(width, height, static_cast<uint8_t>(bitDepth), 0, rows, static_cast<size_t>(width) * (bitDepth == 16 ? 2 : 1));
}

// Raw little-endian 16-bit samples.
inline std::vector<uint8_t> rawBytes16(const std::vector<uint16_t>& samples) {
    std::vector<uint8_t> out;
    for (const uint16_t sample : samples) {
        out.push_back(static_cast<uint8_t>(sample & 0xFF));
        out.push_back(static_cast<uint8_t>(sample >> 8));
    }
    return out;
}

inline bool writeBytes(const std::filesystem::path& path, const std::vector<uint8_t>& bytes) {
    std::error_code ignored;
    std::filesystem::create_directories(path.parent_path(), ignored);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(file);
}

} // namespace Supersonic::heightmapfiles
