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

// A zlib stream (one fixed-Huffman block, final) that inflates to exactly `count` zero bytes: a literal zero and then matches of length up to 258 at distance 1 (13 bits
// each, so about 160 to 1: a dynamic-Huffman encoder reaches deflate's 1,032 to 1, which a test does not need). It is a zip bomb of exactly the size a test asks for. The deflate bits are packed least significant first and a
// Huffman code is written most significant first (RFC 1951, 3.1.1); the checksum is Adler-32 of zeros (a = 1, b = count mod 65521), which stb does not check.
inline std::vector<uint8_t> pngZerosZlib(uint64_t count) {
    std::vector<uint8_t> out{0x78, 0x01};
    uint32_t bitBuffer = 0;
    int bitCount = 0;
    const auto putBits = [&](uint32_t value, int bits) {   // least significant bit first
        for (int i = 0; i < bits; ++i) {
            bitBuffer |= ((value >> i) & 1u) << bitCount;
            if (++bitCount == 8) {
                out.push_back(static_cast<uint8_t>(bitBuffer));
                bitBuffer = 0;
                bitCount = 0;
            }
        }
    };
    const auto putCode = [&](uint32_t code, int bits) {   // most significant bit first
        for (int i = bits - 1; i >= 0; --i) putBits((code >> i) & 1u, 1);
    };
    const auto putLiteralLength = [&](uint32_t symbol) {   // the fixed literal/length alphabet
        if (symbol <= 143) putCode(0x30u + symbol, 8);
        else if (symbol <= 255) putCode(0x190u + (symbol - 144), 9);
        else if (symbol <= 279) putCode(symbol - 256, 7);
        else putCode(0xC0u + (symbol - 280), 8);
    };
    static const uint16_t kBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint8_t kExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    putBits(1, 1);   // the final block
    putBits(1, 2);   // fixed Huffman codes
    uint64_t remaining = count;
    if (remaining > 0) {
        putLiteralLength(0);
        --remaining;
    }
    while (remaining > 0) {
        if (remaining < 3) {
            putLiteralLength(0);
            --remaining;
            continue;
        }
        const uint32_t length = static_cast<uint32_t>(std::min<uint64_t>(258, remaining));
        int index = 28;
        while (kBase[index] > length) --index;
        putLiteralLength(257u + static_cast<uint32_t>(index));
        putBits(length - kBase[index], kExtra[index]);
        putCode(0, 5);   // distance 1
        remaining -= length;
    }
    putLiteralLength(256);
    if (bitCount > 0) out.push_back(static_cast<uint8_t>(bitBuffer));
    pngPut32(out, (static_cast<uint32_t>(count % 65521u) << 16) | 1u);
    return out;
}

// A PNG whose pixel data is the given zlib stream as it is, cut into `idatChunks` IDAT chunks, with the stated interlace method.
inline std::vector<uint8_t> makePngFromZlib(uint32_t width, uint32_t height, uint8_t bitDepth, uint8_t colorType, uint8_t interlace, const std::vector<uint8_t>& zlib,
                                            size_t idatChunks = 1) {
    std::vector<uint8_t> png{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<uint8_t> ihdr;
    pngPut32(ihdr, width);
    pngPut32(ihdr, height);
    ihdr.push_back(bitDepth);
    ihdr.push_back(colorType);
    ihdr.push_back(0);
    ihdr.push_back(0);
    ihdr.push_back(interlace);
    pngAddChunk(png, "IHDR", ihdr);
    const size_t each = (zlib.size() + idatChunks - 1) / idatChunks;
    for (size_t at = 0; at < zlib.size(); at += each) {
        const size_t part = std::min(each, zlib.size() - at);
        pngAddChunk(png, "IDAT", std::vector<uint8_t>(zlib.begin() + static_cast<std::ptrdiff_t>(at), zlib.begin() + static_cast<std::ptrdiff_t>(at + part)));
    }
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
