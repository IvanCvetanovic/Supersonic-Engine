// Heightmap terrain (S25): a picture or a file of raw numbers becomes the grid a terrain collides and draws.
//
// This suite grows with the item. Step 2 is the decoder (src/core/HeightmapImage.cpp): what is read, how it is turned into heights, and
// everything a file can claim that it must refuse. It is Vulkan-free and registry-free, and reads two PNGs and a raw file that
// tools/make_heightmap.py wrote (tests/fixtures/heightmap/), PNGs made in memory with a stored deflate stream (HeightmapTestFiles.hpp),
// and files it writes under the temporary folder.
//
// The conversion table and the fixtures' hashes are tools/terrain_ref.py's, a Python transcription of the same expression, and never what
// this build printed; a row that disagrees with the C++ is a finding about the C++ or about that file.

#include "HeightmapTestFiles.hpp"
#include "TestHarness.hpp"
#include "core/Heightfield.hpp"
#include "core/HeightmapImage.hpp"
#include "core/TerrainGenerator.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

using namespace Supersonic;
namespace fs = std::filesystem;

namespace {

uint32_t bitsOf(float f) {
    uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof bits);
    return bits;
}

float fromBits(uint32_t bits) {
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof f);
    return f;
}

// BEGIN GOLDEN heightmap
constexpr size_t kConversionRows = 147;
// sample, white, scale bits, then the height's bits: Heightmap::HeightOf.
constexpr uint32_t kConversionGolden[kConversionRows][4] = {
    {0u, 65535u, 0x3F19999Au, 0x00000000u},
    {1u, 65535u, 0x3F19999Au, 0x37199A34u},
    {2u, 65535u, 0x3F19999Au, 0x37999A34u},
    {255u, 65535u, 0x3F19999Au, 0x3B190099u},
    {256u, 65535u, 0x3F19999Au, 0x3B199A34u},
    {257u, 65535u, 0x3F19999Au, 0x3B1A33CEu},
    {4095u, 65535u, 0x3F19999Au, 0x3D19909Au},
    {21845u, 65535u, 0x3F19999Au, 0x3E4CCCCDu},
    {32767u, 65535u, 0x3F19999Au, 0x3E999900u},
    {32768u, 65535u, 0x3F19999Au, 0x3E999A34u},
    {40000u, 65535u, 0x3F19999Au, 0x3EBB80BCu},
    {65534u, 65535u, 0x3F19999Au, 0x3F199900u},
    {65535u, 65535u, 0x3F19999Au, 0x3F19999Au},
    {0u, 255u, 0x3F19999Au, 0x00000000u},
    {1u, 255u, 0x3F19999Au, 0x3B1A33CEu},
    {51u, 255u, 0x3F19999Au, 0x3DF5C290u},
    {85u, 255u, 0x3F19999Au, 0x3E4CCCCDu},
    {127u, 255u, 0x3F19999Au, 0x3E98FF66u},
    {128u, 255u, 0x3F19999Au, 0x3E9A33CEu},
    {254u, 255u, 0x3F19999Au, 0x3F18FF66u},
    {255u, 255u, 0x3F19999Au, 0x3F19999Au},
    {0u, 65535u, 0x3F800000u, 0x00000000u},
    {1u, 65535u, 0x3F800000u, 0x37800080u},
    {2u, 65535u, 0x3F800000u, 0x38000080u},
    {255u, 65535u, 0x3F800000u, 0x3B7F00FFu},
    {256u, 65535u, 0x3F800000u, 0x3B800080u},
    {257u, 65535u, 0x3F800000u, 0x3B808081u},
    {4095u, 65535u, 0x3F800000u, 0x3D7FF100u},
    {21845u, 65535u, 0x3F800000u, 0x3EAAAAABu},
    {32767u, 65535u, 0x3F800000u, 0x3EFFFF00u},
    {32768u, 65535u, 0x3F800000u, 0x3F000080u},
    {40000u, 65535u, 0x3F800000u, 0x3F1C409Cu},
    {65534u, 65535u, 0x3F800000u, 0x3F7FFF00u},
    {65535u, 65535u, 0x3F800000u, 0x3F800000u},
    {0u, 255u, 0x3F800000u, 0x00000000u},
    {1u, 255u, 0x3F800000u, 0x3B808081u},
    {51u, 255u, 0x3F800000u, 0x3E4CCCCDu},
    {85u, 255u, 0x3F800000u, 0x3EAAAAABu},
    {127u, 255u, 0x3F800000u, 0x3EFEFEFFu},
    {128u, 255u, 0x3F800000u, 0x3F008081u},
    {254u, 255u, 0x3F800000u, 0x3F7EFEFFu},
    {255u, 255u, 0x3F800000u, 0x3F800000u},
    {0u, 65535u, 0x40200000u, 0x00000000u},
    {1u, 65535u, 0x40200000u, 0x382000A0u},
    {2u, 65535u, 0x40200000u, 0x38A000A0u},
    {255u, 65535u, 0x40200000u, 0x3C1F609Fu},
    {256u, 65535u, 0x40200000u, 0x3C2000A0u},
    {257u, 65535u, 0x40200000u, 0x3C20A0A1u},
    {4095u, 65535u, 0x40200000u, 0x3E1FF6A0u},
    {21845u, 65535u, 0x40200000u, 0x3F555555u},
    {32767u, 65535u, 0x40200000u, 0x3F9FFF60u},
    {32768u, 65535u, 0x40200000u, 0x3FA000A0u},
    {40000u, 65535u, 0x40200000u, 0x3FC350C3u},
    {65534u, 65535u, 0x40200000u, 0x401FFF60u},
    {65535u, 65535u, 0x40200000u, 0x40200000u},
    {0u, 255u, 0x40200000u, 0x00000000u},
    {1u, 255u, 0x40200000u, 0x3C20A0A1u},
    {51u, 255u, 0x40200000u, 0x3F000000u},
    {85u, 255u, 0x40200000u, 0x3F555555u},
    {127u, 255u, 0x40200000u, 0x3F9F5F5Fu},
    {128u, 255u, 0x40200000u, 0x3FA0A0A1u},
    {254u, 255u, 0x40200000u, 0x401F5F5Fu},
    {255u, 255u, 0x40200000u, 0x40200000u},
    {0u, 65535u, 0x42C80000u, 0x00000000u},
    {1u, 65535u, 0x42C80000u, 0x3AC800C8u},
    {2u, 65535u, 0x42C80000u, 0x3B4800C8u},
    {255u, 65535u, 0x42C80000u, 0x3EC738C7u},
    {256u, 65535u, 0x42C80000u, 0x3EC800C8u},
    {257u, 65535u, 0x42C80000u, 0x3EC8C8C9u},
    {4095u, 65535u, 0x42C80000u, 0x40C7F448u},
    {21845u, 65535u, 0x42C80000u, 0x42055555u},
    {32767u, 65535u, 0x42C80000u, 0x4247FF38u},
    {32768u, 65535u, 0x42C80000u, 0x424800C8u},
    {40000u, 65535u, 0x42C80000u, 0x427424F4u},
    {65534u, 65535u, 0x42C80000u, 0x42C7FF38u},
    {65535u, 65535u, 0x42C80000u, 0x42C80000u},
    {0u, 255u, 0x42C80000u, 0x00000000u},
    {1u, 255u, 0x42C80000u, 0x3EC8C8C9u},
    {51u, 255u, 0x42C80000u, 0x41A00000u},
    {85u, 255u, 0x42C80000u, 0x42055555u},
    {127u, 255u, 0x42C80000u, 0x42473737u},
    {128u, 255u, 0x42C80000u, 0x4248C8C9u},
    {254u, 255u, 0x42C80000u, 0x42C73737u},
    {255u, 255u, 0x42C80000u, 0x42C80000u},
    {0u, 65535u, 0xBFC00000u, 0x80000000u},
    {1u, 65535u, 0xBFC00000u, 0xB7C000C0u},
    {2u, 65535u, 0xBFC00000u, 0xB84000C0u},
    {255u, 65535u, 0xBFC00000u, 0xBBBF40BFu},
    {256u, 65535u, 0xBFC00000u, 0xBBC000C0u},
    {257u, 65535u, 0xBFC00000u, 0xBBC0C0C1u},
    {4095u, 65535u, 0xBFC00000u, 0xBDBFF4C0u},
    {21845u, 65535u, 0xBFC00000u, 0xBF000000u},
    {32767u, 65535u, 0xBFC00000u, 0xBF3FFF40u},
    {32768u, 65535u, 0xBFC00000u, 0xBF4000C0u},
    {40000u, 65535u, 0xBFC00000u, 0xBF6A60EAu},
    {65534u, 65535u, 0xBFC00000u, 0xBFBFFF40u},
    {65535u, 65535u, 0xBFC00000u, 0xBFC00000u},
    {0u, 255u, 0xBFC00000u, 0x80000000u},
    {1u, 255u, 0xBFC00000u, 0xBBC0C0C1u},
    {51u, 255u, 0xBFC00000u, 0xBE99999Au},
    {85u, 255u, 0xBFC00000u, 0xBF000000u},
    {127u, 255u, 0xBFC00000u, 0xBF3F3F3Fu},
    {128u, 255u, 0xBFC00000u, 0xBF40C0C1u},
    {254u, 255u, 0xBFC00000u, 0xBFBF3F3Fu},
    {255u, 255u, 0xBFC00000u, 0xBFC00000u},
    {0u, 65535u, 0x3A83126Fu, 0x00000000u},
    {1u, 65535u, 0x3A83126Fu, 0x328312F2u},
    {2u, 65535u, 0x3A83126Fu, 0x330312F2u},
    {255u, 65535u, 0x3A83126Fu, 0x36828FDFu},
    {256u, 65535u, 0x3A83126Fu, 0x368312F2u},
    {257u, 65535u, 0x3A83126Fu, 0x36839605u},
    {4095u, 65535u, 0x3A83126Fu, 0x38830AC1u},
    {21845u, 65535u, 0x3A83126Fu, 0x39AEC33Fu},
    {32767u, 65535u, 0x3A83126Fu, 0x3A0311ECu},
    {32768u, 65535u, 0x3A83126Fu, 0x3A0312F2u},
    {40000u, 65535u, 0x3A83126Fu, 0x3A2000A1u},
    {65534u, 65535u, 0x3A83126Fu, 0x3A8311ECu},
    {65535u, 65535u, 0x3A83126Fu, 0x3A83126Fu},
    {0u, 255u, 0x3A83126Fu, 0x00000000u},
    {1u, 255u, 0x3A83126Fu, 0x36839605u},
    {51u, 255u, 0x3A83126Fu, 0x3951B718u},
    {85u, 255u, 0x3A83126Fu, 0x39AEC33Fu},
    {127u, 255u, 0x3A83126Fu, 0x3A028ED9u},
    {128u, 255u, 0x3A83126Fu, 0x3A039605u},
    {254u, 255u, 0x3A83126Fu, 0x3A828ED9u},
    {255u, 255u, 0x3A83126Fu, 0x3A83126Fu},
    {0u, 65535u, 0x42053333u, 0x00000000u},
    {1u, 65535u, 0x42053333u, 0x3A0533B8u},
    {2u, 65535u, 0x42053333u, 0x3A8533B8u},
    {255u, 65535u, 0x42053333u, 0x3E04AE84u},
    {256u, 65535u, 0x42053333u, 0x3E0533B8u},
    {257u, 65535u, 0x42053333u, 0x3E05B8ECu},
    {4095u, 65535u, 0x42053333u, 0x40052B65u},
    {21845u, 65535u, 0x42053333u, 0x41319999u},
    {32767u, 65535u, 0x42053333u, 0x418532AEu},
    {32768u, 65535u, 0x42053333u, 0x418533B8u},
    {40000u, 65535u, 0x42053333u, 0x41A299A2u},
    {65534u, 65535u, 0x42053333u, 0x420532AEu},
    {65535u, 65535u, 0x42053333u, 0x42053333u},
    {0u, 255u, 0x42053333u, 0x00000000u},
    {1u, 255u, 0x42053333u, 0x3E05B8ECu},
    {51u, 255u, 0x42053333u, 0x40D51EB8u},
    {85u, 255u, 0x42053333u, 0x41319999u},
    {127u, 255u, 0x42053333u, 0x4184AD7Au},
    {128u, 255u, 0x42053333u, 0x4185B8ECu},
    {254u, 255u, 0x42053333u, 0x4204AD7Au},
    {255u, 255u, 0x42053333u, 0x42053333u},
};
// Heightmap::ContentHash of the two fixtures: width, depth, white, hash.
constexpr uint64_t kRamp16Hash = 0xCE0E2F1140A2180Dull;
constexpr uint64_t kSteps8Hash = 0xBC4F4C9E04667638ull;
// END GOLDEN heightmap

constexpr const char* kRamp16Png = "tests/fixtures/heightmap/ramp16.png";
constexpr const char* kRamp16Raw = "tests/fixtures/heightmap/ramp16.r16";
constexpr const char* kSteps8Png = "tests/fixtures/heightmap/steps8.png";

// tools/make_heightmap.py's formulas for the two fixtures.
std::vector<uint16_t> ramp16Samples() {
    std::vector<uint16_t> samples;
    for (int z = 0; z < 6; ++z) {
        for (int x = 0; x < 8; ++x) samples.push_back(static_cast<uint16_t>(x * 7000 + z * 300));
    }
    return samples;
}

std::vector<uint16_t> steps8Samples() {
    std::vector<uint16_t> samples;
    for (int z = 0; z < 4; ++z) {
        for (int x = 0; x < 6; ++x) samples.push_back(static_cast<uint16_t>(x * 51));
    }
    return samples;
}

fs::path scratchFolder(const char* name) {
    const fs::path folder = fs::temp_directory_path() / "supersonic_test_heightmap" / name;
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    fs::create_directories(folder, ignored);
    return folder;
}

bool contains(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

// --- the format ------------------------------------------------------------------------------------------------

void testTheExtensionDecidesTheFormat() {
    CHECK(Heightmap::FormatOfPath("a/b/hills.png") == Heightmap::Format::Png);
    CHECK(Heightmap::FormatOfPath("hills.PNG") == Heightmap::Format::Png);
    CHECK(Heightmap::FormatOfPath("hills.r16") == Heightmap::Format::Raw16);
    CHECK(Heightmap::FormatOfPath("hills.RAW") == Heightmap::Format::Raw16);
    CHECK_MSG(Heightmap::FormatOfPath("hills.jpg") == Heightmap::Format::Unknown, "a JPEG is not a heightmap: it has no 16 bits");
    CHECK(Heightmap::FormatOfPath("hills") == Heightmap::Format::Unknown);
    CHECK_MSG(Heightmap::FormatOfPath("folder.png/hills") == Heightmap::Format::Unknown, "a dot in a folder name is not an extension");
    CHECK(Heightmap::FormatOfPath("") == Heightmap::Format::Unknown);
}

// --- the committed fixtures, written by another program -----------------------------------------------------------

void testTheCommittedFixturesDecodeToTheirFormulas() {
    HeightmapImage ramp;
    std::string error;
    CHECK_MSG(Heightmap::Load(kRamp16Png, 0, 0, ramp, error), error);
    CHECK_EQ(ramp.width, 8u);
    CHECK_EQ(ramp.depth, 6u);
    CHECK_EQ(ramp.maxSample, 65535u);
    CHECK_MSG(ramp.samples == ramp16Samples(), "the 16-bit PNG holds the formula's numbers, every bit");
    CHECK_MSG(ramp.contentHash == kRamp16Hash, "and its content hash is the Python transcription's");
    CHECK(ramp.valid());

    HeightmapImage steps;
    CHECK_MSG(Heightmap::Load(kSteps8Png, 0, 0, steps, error), error);
    CHECK_EQ(steps.width, 6u);
    CHECK_EQ(steps.depth, 4u);
    CHECK_MSG(steps.maxSample == 255u, "an 8-bit file keeps its own white: 255, not 65535");
    CHECK_MSG(steps.samples == steps8Samples(), "the 8-bit PNG holds 0, 51 ... 255 in every row");
    CHECK_MSG(steps.contentHash == kSteps8Hash, "and its hash is the transcription's");

    // The raw fixture is the same numbers as the PNG, written little-endian by the other program: one terrain either way.
    HeightmapImage raw;
    CHECK_MSG(Heightmap::Load(kRamp16Raw, 8, 6, raw, error), error);
    CHECK_MSG(raw.samples == ramp.samples && raw.maxSample == 65535u, "the raw fixture decodes to the PNG's numbers");
    CHECK_MSG(raw.contentHash == ramp.contentHash, "so the two formats of one terrain have one content hash");
}

void testItFacesTheWayTheGridDoes() {
    // Row r of the picture is grid row z = r, column c is x = c: sample (7, 0) of the ramp is the grid's (width - 1, row 0) vertex, whose
    // local position is (7 - 4, h, 0 - 3), and sample (0, 5) is (0 - 4, h, 5 - 3).
    HeightmapImage ramp;
    std::string error;
    CHECK(Heightmap::Load(kRamp16Png, 0, 0, ramp, error));
    std::vector<float> heights;
    CHECK(Heightmap::ToHeights(ramp, 2.0f, heights, error));
    Heightfield field;
    CHECK(field.Build(ramp.width, ramp.depth, 1.0f, heights));
    const glm::vec3 east = field.VertexAt(7, 0);
    CHECK_EQ(east.x, 3.0f);
    CHECK_EQ(east.z, -3.0f);
    CHECK_MSG(bitsOf(east.y) == bitsOf(Heightmap::HeightOf(49000, 65535, 2.0f)), "the sample at column 7 of row 0 is the vertex at x = 3, z = -3");
    const glm::vec3 south = field.VertexAt(0, 5);
    CHECK_EQ(south.x, -4.0f);
    CHECK_EQ(south.z, 2.0f);
    CHECK_MSG(bitsOf(south.y) == bitsOf(Heightmap::HeightOf(1500, 65535, 2.0f)), "and the sample at column 0 of row 5 is the vertex at x = -4, z = 2");
    CHECK_MSG(field.VertexAt(7, 5).y > field.VertexAt(0, 0).y, "the ramp climbs toward +x and +z");
}

// --- raw ----------------------------------------------------------------------------------------------------------

void testARawFileIsLittleEndianRowMajorAndFromRowZero() {
    // 3 x 2: the first row is 0x0102, 0x0304, 0x0506 and the second 0xA0B0, 0xFFFF, 0x0000.
    const std::vector<uint8_t> bytes = {0x02, 0x01, 0x04, 0x03, 0x06, 0x05, 0xB0, 0xA0, 0xFF, 0xFF, 0x00, 0x00};
    HeightmapImage image;
    std::string error;
    CHECK_MSG(Heightmap::DecodeRaw16(bytes.data(), bytes.size(), 3, 2, image, error), error);
    CHECK_EQ(image.width, 3u);
    CHECK_EQ(image.depth, 2u);
    CHECK_EQ(image.maxSample, 65535u);
    const std::vector<uint16_t> expected = {0x0102, 0x0304, 0x0506, 0xA0B0, 0xFFFF, 0x0000};
    CHECK_MSG(image.samples == expected, "low byte first, row 0 first, x fastest");
    CHECK(image.contentHash != 0);
}

void testARawFileOfTheWrongSizeIsRefusedWithTheNumbers() {
    HeightmapImage image;
    std::string error;
    const std::vector<uint8_t> bytes(2 * 513 * 513, 0);
    CHECK_MSG(!Heightmap::DecodeRaw16(bytes.data(), bytes.size(), 512, 512, image, error), "a square file given the wrong side is refused");
    CHECK_MSG(contains(error, "524288") && contains(error, std::to_string(bytes.size()).c_str()), "the sentence says what was expected and what was found: " + error);
    CHECK_MSG(contains(error, "513 x 513"), "and, for a square file, which side it would be: " + error);
    CHECK(!image.valid() && image.samples.empty());

    CHECK_MSG(!Heightmap::DecodeRaw16(bytes.data(), bytes.size() - 1, 513, 513, image, error), "one byte short is refused");
    CHECK_MSG(!Heightmap::DecodeRaw16(bytes.data(), bytes.size(), 513, 512, image, error), "a rectangle of another area is refused");
    CHECK_MSG(!Heightmap::DecodeRaw16(nullptr, 0, 4, 4, image, error), "no bytes are refused");

    const std::vector<uint8_t> small(8, 0);
    CHECK_MSG(!Heightmap::DecodeRaw16(small.data(), small.size(), 1, 4, image, error) && contains(error, "at least 2 x 2"), "a width of 1 is no terrain: " + error);
    CHECK_MSG(!Heightmap::DecodeRaw16(small.data(), small.size(), 4, 0, image, error), "a depth of 0 is none");
    // The cap is checked from the stated size, before the file's length is read against it.
    CHECK_MSG(!Heightmap::DecodeRaw16(small.data(), small.size(), 40000, 2, image, error) && contains(error, "larger than"), "40000 a side is past the limit: " + error);
    CHECK_MSG(!Heightmap::DecodeRaw16(small.data(), small.size(), 16384, 16384, image, error) && contains(error, "larger than"), "so is a map of 2^28 cells: " + error);
    CHECK_MSG(Heightmap::DecodeRaw16(small.data(), small.size(), 2, 2, image, error) && image.valid(), "and 2 x 2 is the smallest that is read");
}

// --- PNG ----------------------------------------------------------------------------------------------------------

void testASixteenBitPngKeepsEveryBit() {
    const std::vector<uint16_t> samples = {0x0102, 0xFFFE, 0x8000, 0x7FFF, 0x0000, 0x00FF, 0xFF00, 0x0001, 0xFFFF, 0x1234, 0xABCD, 0x5555, 0xAAAA, 0x0100, 0x00FE};
    const std::vector<uint8_t> png = heightmapfiles::grayPng(5, 3, 16, samples);
    HeightmapImage image;
    std::string error;
    CHECK_MSG(Heightmap::DecodePng(png.data(), png.size(), image, error), error);
    CHECK_EQ(image.width, 5u);
    CHECK_EQ(image.depth, 3u);
    CHECK_EQ(image.maxSample, 65535u);
    CHECK_MSG(image.samples == samples, "every sample comes back as written, high byte first in the file and whole in the grid");
}

void testAnEightBitPngStaysEightBit() {
    const std::vector<uint16_t> samples = {0, 1, 127, 128, 254, 255, 17, 34};
    const std::vector<uint8_t> png = heightmapfiles::grayPng(4, 2, 8, samples);
    HeightmapImage image;
    std::string error;
    CHECK_MSG(Heightmap::DecodePng(png.data(), png.size(), image, error), error);
    CHECK_MSG(image.maxSample == 255u, "white of an 8-bit file is 255");
    CHECK_MSG(image.samples == samples, "and its samples are the bytes, not bytes replicated into 16 bits");
    // So white is the same height in both: heightScale, exactly.
    CHECK_EQ(bitsOf(Heightmap::HeightOf(255, image.maxSample, 3.7f)), bitsOf(3.7f));
    CHECK_EQ(bitsOf(Heightmap::HeightOf(65535, 65535, 3.7f)), bitsOf(3.7f));
}

void testAGrayPictureWithAnAlphaChannelIsReadAsGray() {
    // Colour type 4: a gray byte and an alpha byte per pixel. The alpha says nothing about height and is dropped.
    const std::vector<uint8_t> rows8 = {10, 255, 20, 128, 30, 0, 40, 255};
    const std::vector<uint8_t> png8 = heightmapfiles::makePng(2, 2, 8, 4, rows8, 4);
    HeightmapImage image;
    std::string error;
    CHECK_MSG(Heightmap::DecodePng(png8.data(), png8.size(), image, error), error);
    const std::vector<uint16_t> expected8 = {10, 20, 30, 40};
    CHECK_MSG(image.samples == expected8 && image.maxSample == 255u, "8-bit gray with alpha is the gray");

    const std::vector<uint8_t> rows16 = {0x12, 0x34, 0xFF, 0xFF, 0xAB, 0xCD, 0x00, 0x00, 0x00, 0x01, 0x80, 0x00, 0xFF, 0xFE, 0x12, 0x34};
    const std::vector<uint8_t> png16 = heightmapfiles::makePng(2, 2, 16, 4, rows16, 8);
    CHECK_MSG(Heightmap::DecodePng(png16.data(), png16.size(), image, error), error);
    const std::vector<uint16_t> expected16 = {0x1234, 0xABCD, 0x0001, 0xFFFE};
    CHECK_MSG(image.samples == expected16 && image.maxSample == 65535u, "16-bit gray with alpha is the 16-bit gray");
}

void testColourIsRefusedWithASentenceThatSaysSo() {
    HeightmapImage image;
    std::string error;
    const std::vector<uint8_t> rgb = heightmapfiles::makePng(2, 2, 8, 2, std::vector<uint8_t>(12, 100), 6);
    CHECK_MSG(!Heightmap::DecodePng(rgb.data(), rgb.size(), image, error) && contains(error, "colour") && contains(error, "gray"), "RGB: " + error);
    CHECK(!image.valid());
    const std::vector<uint8_t> rgba16 = heightmapfiles::makePng(2, 2, 16, 6, std::vector<uint8_t>(32, 100), 16);
    CHECK_MSG(!Heightmap::DecodePng(rgba16.data(), rgba16.size(), image, error) && contains(error, "colour"), "RGBA, 16 bits: " + error);
    const std::vector<uint8_t> palette = {0, 0, 0, 255, 255, 255};
    const std::vector<uint8_t> indexed = heightmapfiles::makePng(2, 2, 8, 3, {0, 1, 1, 0}, 2, palette);
    CHECK_MSG(!Heightmap::DecodePng(indexed.data(), indexed.size(), image, error) && contains(error, "colour"), "a palette picture is colour too: " + error);
}

void testWhatIsNotAPngIsRefusedAndLeavesNothing() {
    HeightmapImage image;
    std::string error;
    CHECK_MSG(!Heightmap::DecodePng(nullptr, 0, image, error) && !error.empty(), "no bytes");
    const std::vector<uint8_t> text = {'h', 'e', 'l', 'l', 'o', ' ', 'w', 'o', 'r', 'l', 'd', '!'};
    CHECK_MSG(!Heightmap::DecodePng(text.data(), text.size(), image, error) && contains(error, "PNG"), "text: " + error);
    const std::vector<uint8_t> jpeg = {0xFF, 0xD8, 0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F', 0};
    CHECK_MSG(!Heightmap::DecodePng(jpeg.data(), jpeg.size(), image, error), "a JPEG, whose signature is not a PNG's");
    const std::vector<uint8_t> signatureOnly = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    CHECK_MSG(!Heightmap::DecodePng(signatureOnly.data(), signatureOnly.size(), image, error) && !error.empty(), "a signature and nothing after it: " + error);

    // A PNG cut short, both inside the pixel data and inside the header.
    const std::vector<uint8_t> whole = heightmapfiles::grayPng(64, 64, 16, std::vector<uint16_t>(64 * 64, 1234));
    for (const size_t keep : {whole.size() - 20, whole.size() / 2, size_t{30}, size_t{20}}) {
        CHECK_MSG(!Heightmap::DecodePng(whole.data(), keep, image, error) && !error.empty() && !image.valid() && image.samples.empty(),
                  "a PNG cut to " + std::to_string(keep) + " of " + std::to_string(whole.size()) + " bytes is refused, with nothing kept: " + error);
    }
}

void testTheSizeIsRefusedFromTheHeaderBeforeAnythingIsAllocated() {
    // The pixel data is that of a 4 x 4 picture. The header claims more, and the claim alone is what is refused: the sentence is the cap's,
    // not the decoder's (which would have to allocate a gigabyte to find out).
    const std::vector<uint8_t> small = heightmapfiles::grayPng(4, 4, 8, std::vector<uint16_t>(16, 9));
    HeightmapImage image;
    std::string error;
    struct Claim { uint32_t width, depth; const char* why; };
    const Claim claims[] = {{40000, 2, "a side past 32768"}, {2, 40000, "the other side"}, {32769, 2, "one past the side limit"},
                            {16384, 16384, "2^28 cells"}, {8193, 8192, "one row past 2^26 cells"}, {16777215, 16777215, "the largest the decoder's own header check lets by"}};
    for (const Claim& claim : claims) {
        const std::vector<uint8_t> lying = heightmapfiles::claimSize(small, claim.width, claim.depth);
        CHECK_MSG(!Heightmap::DecodePng(lying.data(), lying.size(), image, error) && !image.valid(), std::string("refused: ") + claim.why);
        CHECK_MSG(contains(error, "larger than") || contains(error, "header"), std::string("with a sentence about its size (") + claim.why + "): " + error);
    }
    // At the limit it is not the cap that refuses: 8192 x 8192 is exactly 2^26 cells and the pixel data is short, which is the decoder's own refusal.
    const std::vector<uint8_t> atLimit = heightmapfiles::claimSize(small, 8192, 8192);
    CHECK_MSG(!Heightmap::DecodePng(atLimit.data(), atLimit.size(), image, error) && !contains(error, "larger than"), "2^26 cells passes the cap and fails on its missing data: " + error);
    const std::vector<uint8_t> tooSmall = heightmapfiles::claimSize(small, 1, 40);
    CHECK_MSG(!Heightmap::DecodePng(tooSmall.data(), tooSmall.size(), image, error) && contains(error, "at least 2 x 2"), "a width of 1 is no terrain: " + error);
}

// --- loading by path ----------------------------------------------------------------------------------------------

void testLoadReadsAFileByItsExtensionAndSaysWhyWhenItCannot() {
    const fs::path folder = scratchFolder("load");
    const std::vector<uint16_t> samples = {5, 500, 50000, 65535, 0, 7};
    CHECK(heightmapfiles::writeBytes(folder / "m.png", heightmapfiles::grayPng(3, 2, 16, samples)));
    CHECK(heightmapfiles::writeBytes(folder / "m.r16", heightmapfiles::rawBytes16(samples)));
    CHECK(heightmapfiles::writeBytes(folder / "m.RAW", heightmapfiles::rawBytes16(samples)));
    CHECK(heightmapfiles::writeBytes(folder / "m.jpg", {1, 2, 3}));
    CHECK(heightmapfiles::writeBytes(folder / "empty.png", {}));

    HeightmapImage png;
    HeightmapImage raw;
    HeightmapImage upper;
    std::string error;
    CHECK_MSG(Heightmap::Load((folder / "m.png").string(), 99, 99, png, error), error);
    CHECK_MSG(png.width == 3 && png.depth == 2, "a PNG says its own size and ignores the numbers given");
    CHECK_MSG(Heightmap::Load((folder / "m.r16").string(), 3, 2, raw, error), error);
    CHECK_MSG(Heightmap::Load((folder / "m.RAW").string(), 3, 2, upper, error), error);
    CHECK_MSG(png.samples == samples && raw.samples == samples && upper.samples == samples, "the three files are one terrain");
    CHECK_MSG(png.contentHash == raw.contentHash && raw.contentHash == upper.contentHash, "with one content hash");

    CHECK_MSG(!Heightmap::Load((folder / "m.r16").string(), 2, 2, raw, error) && contains(error, "m.r16"), "a raw file of another size is refused, naming the file: " + error);
    CHECK_MSG(!raw.valid(), "and leaves nothing behind");
    CHECK_MSG(!Heightmap::Load((folder / "m.jpg").string(), 0, 0, png, error) && contains(error, "not a heightmap file"), "a JPEG by its extension: " + error);
    CHECK_MSG(!Heightmap::Load((folder / "nothing.png").string(), 0, 0, png, error) && contains(error, "cannot open"), "a missing file: " + error);
    CHECK_MSG(!Heightmap::Load((folder / "empty.png").string(), 0, 0, png, error) && contains(error, "empty"), "an empty file: " + error);
    CHECK_MSG(!Heightmap::Load((folder / "m.png").string(), 0, 0, png, error, 50) && contains(error, "past the 50"), "a file past the size limit is refused from its length: " + error);
    CHECK_MSG(Heightmap::Load((folder / "m.r16").string(), 3, 2, raw, error, 12), "and one exactly at it is read");

    std::error_code ignored;
    fs::remove_all(folder, ignored);
}

// --- the conversion -----------------------------------------------------------------------------------------------

void testTheConversionIsPinnedBitForBit() {
    int wrong = 0;
    for (size_t i = 0; i < kConversionRows; ++i) {
        const uint16_t sample = static_cast<uint16_t>(kConversionGolden[i][0]);
        const uint32_t white = kConversionGolden[i][1];
        const float scale = fromBits(kConversionGolden[i][2]);
        const uint32_t got = bitsOf(Heightmap::HeightOf(sample, white, scale));
        if (got != kConversionGolden[i][3]) {
            ++wrong;
            std::fprintf(stderr, "row %zu: HeightOf(%u, %u, %g) is %08x, the pinned value is %08x\n", i, static_cast<unsigned>(sample), white, scale, got,
                         kConversionGolden[i][3]);
        }
    }
    CHECK_MSG(wrong == 0, "every pinned conversion is the transcription's, to the bit");
}

void testToHeightsIsTheConversionOfEverySample() {
    HeightmapImage ramp;
    std::string error;
    CHECK(Heightmap::Load(kRamp16Png, 0, 0, ramp, error));
    std::vector<float> heights;
    CHECK_MSG(Heightmap::ToHeights(ramp, 0.6f, heights, error), error);
    CHECK_EQ(heights.size(), ramp.samples.size());
    bool same = heights.size() == ramp.samples.size();
    for (size_t i = 0; same && i < heights.size(); ++i) same = bitsOf(heights[i]) == bitsOf(Heightmap::HeightOf(ramp.samples[i], 65535, 0.6f));
    CHECK_MSG(same, "each height is HeightOf of its sample");
    CHECK_MSG(!heights.empty() && bitsOf(heights[0]) == 0u, "black is exactly 0");

    CHECK(Heightmap::ToHeights(ramp, -1.5f, heights, error));
    CHECK_MSG(!heights.empty() && heights.back() < 0.0f && heights.front() == 0.0f, "a negative scale flips the terrain");
    CHECK(Heightmap::ToHeights(ramp, 0.0f, heights, error));
    CHECK_MSG(!heights.empty() && *std::max_element(heights.begin(), heights.end()) == 0.0f, "a scale of 0 is a flat map");

    for (const float bad : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()}) {
        CHECK_MSG(!Heightmap::ToHeights(ramp, bad, heights, error) && heights.empty() && contains(error, "finite"), "a scale that is not a number is refused: " + error);
    }
    HeightmapImage empty;
    CHECK_MSG(!Heightmap::ToHeights(empty, 1.0f, heights, error), "an image with no samples is refused");
    HeightmapImage lopsided = ramp;
    lopsided.samples.pop_back();
    CHECK_MSG(!lopsided.valid() && !Heightmap::ToHeights(lopsided, 1.0f, heights, error), "and one whose samples do not fill its size");

    // Whatever the scale, a field built from the heights is a field (finite by construction).
    HeightmapImage steps;
    CHECK(Heightmap::Load(kSteps8Png, 0, 0, steps, error));
    CHECK(Heightmap::ToHeights(steps, 3.0e38f, heights, error));
    Heightfield field;
    CHECK_MSG(field.Build(steps.width, steps.depth, 1.0f, heights), "the largest scale still gives finite heights");
}

void testTheContentHashSeesEverythingTheGridIs() {
    HeightmapImage ramp;
    std::string error;
    CHECK(Heightmap::Load(kRamp16Png, 0, 0, ramp, error));
    CHECK_MSG(Heightmap::ContentHash(ramp) == ramp.contentHash, "the hash stored at decode is the hash of the image");
    CHECK(ramp.contentHash != 0);
    if (ramp.samples.size() != 48) {
        CHECK_MSG(false, "the 8 x 6 fixture did not decode, so nothing below can be asked of it");
        return;
    }

    HeightmapImage changed = ramp;
    changed.samples[10] ^= 1;
    CHECK_MSG(Heightmap::ContentHash(changed) != ramp.contentHash, "one bit of one sample");
    changed = ramp;
    std::swap(changed.width, changed.depth);
    CHECK_MSG(Heightmap::ContentHash(changed) != ramp.contentHash, "the same numbers as another shape (6 x 8 for 8 x 6)");
    changed = ramp;
    changed.maxSample = 255;
    CHECK_MSG(Heightmap::ContentHash(changed) != ramp.contentHash, "the same numbers with another white");
    changed = ramp;
    std::swap(changed.samples[0], changed.samples[1]);
    CHECK_MSG(Heightmap::ContentHash(changed) != ramp.contentHash, "two samples swapped");
    changed = ramp;
    changed.samples.back() = static_cast<uint16_t>(changed.samples.back() + 0x100);
    CHECK_MSG(Heightmap::ContentHash(changed) != ramp.contentHash, "a change in a high byte only");
}

void testTheFixturesAreWhatTheyAre() {
    // A fixture file that lost bytes or was re-encoded would still decode to something; the sizes pin the files themselves.
    std::error_code ec;
    CHECK_EQ(static_cast<uint64_t>(fs::file_size(kRamp16Raw, ec)), uint64_t{96});
    CHECK_MSG(fs::file_size(kRamp16Png, ec) < 400 && fs::file_size(kSteps8Png, ec) < 400, "the fixtures are a few hundred bytes");
}

void runTests() {
    testTheExtensionDecidesTheFormat();
    testTheCommittedFixturesDecodeToTheirFormulas();
    testItFacesTheWayTheGridDoes();
    testARawFileIsLittleEndianRowMajorAndFromRowZero();
    testARawFileOfTheWrongSizeIsRefusedWithTheNumbers();
    testASixteenBitPngKeepsEveryBit();
    testAnEightBitPngStaysEightBit();
    testAGrayPictureWithAnAlphaChannelIsReadAsGray();
    testColourIsRefusedWithASentenceThatSaysSo();
    testWhatIsNotAPngIsRefusedAndLeavesNothing();
    testTheSizeIsRefusedFromTheHeaderBeforeAnythingIsAllocated();
    testLoadReadsAFileByItsExtensionAndSaysWhyWhenItCannot();
    testTheConversionIsPinnedBitForBit();
    testToHeightsIsTheConversionOfEverySample();
    testTheContentHashSeesEverythingTheGridIs();
    testTheFixturesAreWhatTheyAre();
}

} // namespace

// The floor is the count measured (GCC 13.3, Release, 21 December 2026): 138 checks. Nothing in the suite is conditional on a device, a locale, a
// display or the compiler, so the count is the same in every configuration; one that runs fewer has lost a case.
TEST_MAIN("test_heightmap", 138)
