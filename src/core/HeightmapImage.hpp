#pragma once

// A heightmap file turned into the integers a terrain is made of (S25).
//
// Vulkan-free and registry-free: bytes in, a grid of unsigned integers out, with the refusals a file this far from the engine's own
// authoring deserves, because a heightmap is an asset a person drops on the inspector and the numbers in its header are a claim.
//
// WHAT IS READ. Grayscale PNG, 8 or 16 bits (a grayscale picture with an alpha channel is read as the grayscale; colour, including a
// palette, is refused with the sentence that says so), and raw little-endian unsigned 16-bit samples, row-major, row 0 first, whose
// size the caller states (a raw file has no header to say it). Float raw and EXR are not read.
//
// WHICH WAY IT FACES. Picture row r is grid row z = r and picture column c is x = c, no flip: a heightmap reads as seen from above with
// -z at the top, and its first sample is the grid's (-width/2, -depth/2) corner (Heightfield::VertexAt). A 16-bit PNG and a raw file
// of the same numbers are the same terrain.
//
// WHAT IT KEEPS. The integers, never floats: an 8-bit file stays 8-bit (its white is 255, not 65535 by replication), and the float
// heights are made from them in ONE place, ToHeights, by one expression that is the same bits on every platform (HeightOf).
//
// WHAT IS REFUSED, always with a sentence and never a throw or a partial grid: a file that cannot be read or is empty or over
// 256 MiB, a PNG whose header claims more than kMaxHeightfieldSide a side or kMaxHeightfieldCells cells (checked from the header,
// BEFORE anything is allocated from the claim), one that is truncated or corrupt, colour, a raw file whose length is not exactly
// 2 * width * depth, a size below 2 x 2, an extension that is neither a PNG nor a raw file.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Supersonic {

struct HeightmapImage {
    uint32_t width{0};                  // samples per row: x
    uint32_t depth{0};                  // rows: z
    uint32_t maxSample{0};              // what white is: 255 (an 8-bit file), 65535 (a 16-bit file or a raw one)
    std::vector<uint16_t> samples;      // row-major, z outer: samples[z * width + x]
    uint64_t contentHash{0};            // Heightmap::ContentHash, computed ONCE when the file is decoded; never 0 for a decoded image

    bool valid() const {
        return width >= 2 && depth >= 2 && maxSample != 0 && samples.size() == static_cast<size_t>(width) * depth;
    }
};

struct Heightmap {
    // How a path's extension reads: .png, and .r16 or .raw (case does not matter), anything else Unknown.
    enum class Format { Unknown, Png, Raw16 };
    static Format FormatOfPath(std::string_view path);   // allocates nothing: HeightfieldCache asks it on every lookup

    // The largest file read (a 8192 x 8192 16-bit raw file is 128 MiB, and a PNG of it is never larger).
    static constexpr uint64_t kMaxFileBytes = 256ull * 1024 * 1024;

    // How many bytes Load has read from files, ever (for the suites: a file that is refused from its length must cost none).
    static uint64_t BytesRead();

    // A PNG, in memory. On false `error` holds the sentence and `out` is empty. Besides the header's size (checked before anything is allocated from it) the PIXEL DATA is
    // held to what the header describes: its IDAT stream is inflated once into a buffer of the scanlines' size plus a thirty-second (at least 4 KiB), and a stream that
    // inflates to more is refused ("more than ... its header describes"), as is one that is too short for the picture. A deflate stream expands up to 1,032 to 1, so without
    // the bound a small file claiming a 2 x 2 picture could make the decoder inflate gigabytes. An iPhone-optimised PNG (a CgBI chunk) is refused.
    static bool DecodePng(const uint8_t* bytes, size_t size, HeightmapImage& out, std::string& error);

    // Raw little-endian 16-bit samples of the stated size; the length must be exactly 2 * width * depth.
    static bool DecodeRaw16(const uint8_t* bytes, size_t size, uint32_t width, uint32_t depth, HeightmapImage& out, std::string& error);

    // A file by its extension. `rawWidth` and `rawDepth` are read only for a raw file (a PNG says its own size). `error` is prefixed with
    // the path. `maxBytes` is the largest file read (kMaxFileBytes; a parameter so a suite can show the refusal with a small file).
    static bool Load(const std::string& path, uint32_t rawWidth, uint32_t rawDepth, HeightmapImage& out, std::string& error,
                     uint64_t maxBytes = kMaxFileBytes);

    // THE conversion, one expression, both a sample and the file's white in, a height out:
    //     float( double(sample) * double(heightScale) / double(maxSample) )
    // The product of a 16-bit integer and a float is exact in a double, the division and the final rounding to float are each one IEEE
    // operation, and the engine builds with floating-point contraction off, so the result is the same bits on every conforming
    // platform (tools/terrain_ref.py transcribes it and tests/test_heightmap.cpp pins its bits). Black is 0 and white is exactly
    // heightScale, in an 8-bit file and in a 16-bit one. A negative scale flips the terrain; a non-finite one is refused by ToHeights.
    static float HeightOf(uint16_t sample, uint32_t maxSample, float heightScale);

    // Every sample's height, row-major, ready for Heightfield::Build. False, with a sentence, for a non-finite heightScale or an invalid image.
    static bool ToHeights(const HeightmapImage& image, float heightScale, std::vector<float>& heights, std::string& error);

    // FNV-1a 64 over width, depth and maxSample (each as four little-endian bytes) and then every sample (two little-endian bytes). Two
    // files that decode to the same grid have the same hash whatever their format or their compression. Never 0: a hash that came out 0
    // is returned as 1, so a zero can mean "no image" in a key.
    static uint64_t ContentHash(const HeightmapImage& image);

    // FOR THE EDITOR, when an author drops a raw file on a collider: the side of the square it holds. n when `fileBytes` is exactly 2 * n * n for an n of at least
    // 2 that the caps allow (kMaxHeightfieldSide, and kMaxHeightfieldCells cells), 0 otherwise (an odd length, a rectangle, one sample, too large). The runtime
    // never guesses: a raw file is read at the Width and Depth its collider says and refused when its length is not 2 x Width x Depth.
    static uint32_t InferSquareSide(uint64_t fileBytes);
};

} // namespace Supersonic
