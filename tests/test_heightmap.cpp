// Heightmap terrain (S25): a picture or a file of raw numbers becomes the grid a terrain collides and draws.
//
// This suite grows with the item. Step 2 is the decoder (src/core/HeightmapImage.cpp): what is read, how it is turned into heights, and
// everything a file can claim that it must refuse. It is Vulkan-free and registry-free, and reads two PNGs and a raw file that
// tools/make_heightmap.py wrote (tests/fixtures/heightmap/), PNGs made in memory with a stored deflate stream (HeightmapTestFiles.hpp),
// and files it writes under the temporary folder.
//
// Step 3 is the collider that names a file (HeightfieldColliderComponent::sourcePath): the cache that reads it once, says a failure once and
// reads it again when the watcher says it changed; a ball that rests on what the file describes, and falls through a file that is not there;
// the scene and the prefab carrying the path; the state hash covering the file's content and never the cache; a replay recorded on one file
// and played against another, or none, diverging at tick 0. No Vulkan, no window.
//
// The conversion table and the fixtures' hashes are tools/terrain_ref.py's, a Python transcription of the same expression, and never what
// this build printed; a row that disagrees with the C++ is a finding about the C++ or about that file.

#include "HeightmapTestFiles.hpp"
#include "TestHarness.hpp"
#include "core/Components.hpp"
#include "core/Heightfield.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/HeightmapImage.hpp"
#include "core/HeightmapTerrainSystem.hpp"
#include "core/Input.hpp"
#include "core/InputRecording.hpp"
#include "core/Log.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/RecordingSession.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationClock.hpp"
#include "core/StateHash.hpp"
#include "core/TerrainGenerator.hpp"
#include "editor/InspectorPanel.hpp"
#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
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

// A raw file's length is the whole of its format, so Load asks it of the file's SIZE and reads nothing for a file that cannot be one (the review pass: it used to read the
// whole file, up to 256 MiB, into a buffer and only then compare its length with 2 x Width x Depth, so a 200 MB file given to an 8 x 8 collider cost 134 ms and 204 MB of
// memory to say "16 bytes expected", in the editor on every distinct Width and Depth an author dragged through).
void testARawFileOfTheWrongLengthIsRefusedBeforeItIsRead() {
    const fs::path folder = scratchFolder("rawlength");
    const fs::path huge = folder / "huge.r16";
    {
        std::ofstream make(huge, std::ios::binary);
        make.put('\0');
    }
    std::error_code sparse;
    fs::resize_file(huge, 200ull * 1000 * 1000, sparse);
    CHECK_MSG(!sparse, "a sparse file of 200 MB (no disk is written)");
    if (sparse) return;

    HeightmapImage image;
    std::string error;
    const uint64_t before = Heightmap::BytesRead();
    CHECK_MSG(!Heightmap::Load(huge.generic_string(), 8, 8, image, error) && !image.valid(), "an 8 x 8 terrain over a 200 MB file is refused");
    CHECK_MSG(contains(error, "128 bytes") && contains(error, "200000000"), "with the sentence DecodeRaw16 gives, the numbers in it: " + error);
    CHECK_MSG(Heightmap::BytesRead() == before, "and not one byte of the file was read to say it: " + std::to_string(Heightmap::BytesRead() - before));

    // The usual mistake keeps its hint, from the size alone.
    const fs::path square = folder / "square.r16";
    CHECK(heightmapfiles::writeBytes(square, std::vector<uint8_t>(2 * 513 * 513, 0)));
    const uint64_t beforeSquare = Heightmap::BytesRead();
    CHECK_MSG(!Heightmap::Load(square.generic_string(), 512, 512, image, error) && contains(error, "524288") && contains(error, "(it would be 513 x 513)"), "a square given the wrong side says the side: " + error);
    CHECK_MSG(Heightmap::BytesRead() == beforeSquare, "also unread");

    // The size is a claim of the collider too, held to the caps before anything is sized from it, and before the file is opened for it.
    const uint64_t beforeClaim = Heightmap::BytesRead();
    CHECK_MSG(!Heightmap::Load(square.generic_string(), 40000, 2, image, error) && contains(error, "larger than"), "a width past the limit is the cap's sentence: " + error);
    CHECK_MSG(!Heightmap::Load(square.generic_string(), 1, 4, image, error) && contains(error, "at least 2 x 2"), "a width of 1 is no terrain: " + error);
    CHECK_MSG(Heightmap::BytesRead() == beforeClaim, "neither read anything");
    CHECK_MSG(!Heightmap::Load((folder / "not_there.r16").generic_string(), 0, 0, image, error) && contains(error, "cannot open"), "a file that is not there is still that, whatever the size asked: " + error);

    // The file that IS the right length is read, all of it, once.
    const fs::path good = folder / "good.r16";
    CHECK(heightmapfiles::writeBytes(good, heightmapfiles::rawBytes16(std::vector<uint16_t>(9 * 6, 321))));
    const uint64_t beforeGood = Heightmap::BytesRead();
    CHECK_MSG(Heightmap::Load(good.generic_string(), 9, 6, image, error) && image.valid(), error);
    CHECK_MSG(Heightmap::BytesRead() - beforeGood == 108u, "and read whole: its 108 bytes");

    // A PNG's length says nothing about its size, so it is still read.
    const fs::path png = folder / "p.png";
    const std::vector<uint8_t> pngBytes = heightmapfiles::grayPng(3, 2, 16, std::vector<uint16_t>{1, 2, 3, 4, 5, 6});
    CHECK(heightmapfiles::writeBytes(png, pngBytes));
    const uint64_t beforePng = Heightmap::BytesRead();
    CHECK_MSG(Heightmap::Load(png.generic_string(), 99, 99, image, error) && Heightmap::BytesRead() - beforePng == pngBytes.size(), "a PNG is read whole");

    std::error_code ignored;
    fs::remove_all(folder, ignored);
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

// The pixel data of a PNG is held to what its header describes (the review pass). The header's size was always checked, and stb's inflater was then handed the IDAT chunks
// with no bound but its own 2 GiB: a 2 x 2 picture whose pixel data was a stream of zeros (a deflate stream expands 1,032 to 1) was decoded to a 4-pixel picture after
// inflating all of it, the 300 KB file in /tmp measured 47.6 MB and a 1.5 MB one 1.5 GB. The scanlines of a picture are a number the header decides, and the decoder reads
// them from a stream that is allowed no more than a few bytes over it.
struct PngCase {
    uint32_t width, depth;
    uint8_t bitDepth, colorType, interlace;
    uint64_t scanlineBytes;   // the filtered scanlines, filter bytes included: written out by listing the pixels of each Adam7 pass, not by the engine's formula
    const char* what;
};

void testThePixelDataOfAPngIsHeldToWhatItsHeaderDescribes() {
    const PngCase cases[] = {{7, 5, 8, 0, 0, 40, "8-bit gray"},
                             {33, 17, 16, 0, 0, 1139, "16-bit gray"},
                             {5, 3, 1, 0, 0, 6, "1-bit gray, rows of a byte"},
                             {9, 6, 2, 0, 0, 24, "2-bit gray"},
                             {10, 7, 4, 0, 0, 42, "4-bit gray"},
                             {3, 2, 8, 4, 0, 14, "gray with alpha"},
                             {300, 300, 8, 0, 0, 90300, "300 x 300"},
                             {1024, 1024, 8, 0, 0, 1049600, "1024 x 1024, where the slack is a thirty-second and not 4 KiB"},
                             {8, 8, 8, 0, 1, 79, "Adam7, 8 x 8"},
                             {17, 11, 8, 0, 1, 209, "Adam7, 17 x 11"},
                             {9, 5, 16, 0, 1, 101, "Adam7, 16-bit"},
                             {2, 2, 8, 0, 1, 7, "Adam7, the smallest"},
                             {13, 9, 16, 4, 1, 487, "Adam7, 16-bit with alpha"},
                             {16, 16, 4, 0, 1, 158, "Adam7, 4-bit"}};
    HeightmapImage image;
    std::string error;
    for (const PngCase& c : cases) {
        const uint64_t slack = std::max<uint64_t>(4096, c.scanlineBytes / 32);
        const auto png = [&](uint64_t inflated) {
            return heightmapfiles::makePngFromZlib(c.width, c.depth, c.bitDepth, c.colorType, c.interlace, heightmapfiles::pngZerosZlib(inflated));
        };
        const std::string label = c.what;
        std::vector<uint8_t> exact = png(c.scanlineBytes);
        CHECK_MSG(Heightmap::DecodePng(exact.data(), exact.size(), image, error) && image.width == c.width && image.depth == c.depth, label + ", exactly the scanlines the header describes: " + error);
        std::vector<uint8_t> oneShort = png(c.scanlineBytes - 1);
        CHECK_MSG(!Heightmap::DecodePng(oneShort.data(), oneShort.size(), image, error) && !image.valid() && contains(error, ("needs " + std::to_string(c.scanlineBytes) + " bytes").c_str()),
                  label + ", a byte short is refused, with the number of bytes the header describes: " + error);
        std::vector<uint8_t> atSlack = png(c.scanlineBytes + slack);
        CHECK_MSG(Heightmap::DecodePng(atSlack.data(), atSlack.size(), image, error), label + ", " + std::to_string(slack) + " bytes over (the slack) is read, as stb does: " + error);
        std::vector<uint8_t> overSlack = png(c.scanlineBytes + slack + 1);
        CHECK_MSG(!Heightmap::DecodePng(overSlack.data(), overSlack.size(), image, error) && !image.valid() && contains(error, "more than") && contains(error, "header"),
                  label + ", one byte past the slack is refused, with the header named: " + error);
    }
}

void testAnInflateBombIsRefusedWithoutBeingInflated() {
    HeightmapImage image;
    std::string error;
    // A 2 x 2 picture whose pixel data inflates to 60 MB of zeros, in a file of about 378 KB (a better encoder than the test's makes it a 58 KB one). It used to decode (to
    // four zero samples), after inflating all of it.
    const std::vector<uint8_t> bomb = heightmapfiles::makePngFromZlib(2, 2, 8, 0, 0, heightmapfiles::pngZerosZlib(60ull * 1000 * 1000));
    CHECK_MSG(bomb.size() < 400000, "the bomb is a small file: " + std::to_string(bomb.size()));
    CHECK_MSG(!Heightmap::DecodePng(bomb.data(), bomb.size(), image, error) && !image.valid() && image.samples.empty(), "refused, with nothing kept: " + error);
    CHECK_MSG(contains(error, "more than") && contains(error, "header") && contains(error, "pixel data"), "with a sentence that says what is wrong with it: " + error);

    // The same stream cut into many IDAT chunks is the same bomb (the chunks are one stream).
    const std::vector<uint8_t> split = heightmapfiles::makePngFromZlib(2, 2, 8, 0, 0, heightmapfiles::pngZerosZlib(60ull * 1000 * 1000), 7);
    CHECK_MSG(!Heightmap::DecodePng(split.data(), split.size(), image, error) && contains(error, "more than"), "in seven IDAT chunks: " + error);

    // And the bomb that a picture of the biggest size the engine reads would allow: it is not one, the stream is as long as the picture is.
    const std::vector<uint8_t> honest = heightmapfiles::makePngFromZlib(1025, 1025, 16, 0, 0, heightmapfiles::pngZerosZlib(1025ull * (1 + 2050)), 3);
    CHECK_MSG(Heightmap::DecodePng(honest.data(), honest.size(), image, error) && image.width == 1025u && image.samples.size() == 1025u * 1025u, "a 1025 x 1025 picture of zeros in three chunks reads: " + error);

    // A header that claims a great deal and a file that holds none of it is refused from the sizes, without allocating the claim.
    const std::vector<uint8_t> promise = heightmapfiles::makePngFromZlib(8192, 8192, 16, 0, 0, heightmapfiles::pngZerosZlib(1000));
    CHECK_MSG(!Heightmap::DecodePng(promise.data(), promise.size(), image, error) && contains(error, "cannot hold") && contains(error, "header"), "8192 x 8192 claimed, 1000 bytes of pixels: " + error);
}

void testThePngChunksAreWalkedTheWayTheDecoderWalksThem() {
    HeightmapImage image;
    std::string error;
    const std::vector<uint16_t> samples = {7, 700, 7000, 65535, 0, 70};
    const std::vector<uint8_t> plain = heightmapfiles::grayPng(3, 2, 16, samples);

    // Chunks the decoder skips (ancillary ones, before the pixels and between them) are skipped here too.
    std::vector<uint8_t> noisy(plain.begin(), plain.begin() + 33);   // signature (8) and the whole of IHDR (25)
    heightmapfiles::pngAddChunk(noisy, "tEXt", {'a', 0, 'b'});
    heightmapfiles::pngAddChunk(noisy, "gAMA", {0, 0, 0, 1});
    noisy.insert(noisy.end(), plain.begin() + 33, plain.end());
    CHECK_MSG(Heightmap::DecodePng(noisy.data(), noisy.size(), image, error) && image.samples == samples, "ancillary chunks before the pixels: " + error);

    // Anything after IEND is not read.
    std::vector<uint8_t> trailing = plain;
    trailing.insert(trailing.end(), {'g', 'a', 'r', 'b', 'a', 'g', 'e'});
    CHECK_MSG(Heightmap::DecodePng(trailing.data(), trailing.size(), image, error) && image.samples == samples, "bytes after IEND: " + error);

    // The decoder reads IEND's header and stops: a file that ends there (no checksum) is read.
    const std::vector<uint8_t> noCrc(plain.begin(), plain.end() - 4);
    CHECK_MSG(Heightmap::DecodePng(noCrc.data(), noCrc.size(), image, error) && image.samples == samples, "a file that ends inside IEND's checksum: " + error);

    // A file with no pixel data, and one whose first chunk is not IHDR, are refused with a sentence.
    std::vector<uint8_t> noPixels(plain.begin(), plain.begin() + 33);
    heightmapfiles::pngAddChunk(noPixels, "IEND", {});
    CHECK_MSG(!Heightmap::DecodePng(noPixels.data(), noPixels.size(), image, error) && contains(error, "PNG") && !image.valid(), "no IDAT: " + error);
    std::vector<uint8_t> headerless{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    heightmapfiles::pngAddChunk(headerless, "IEND", {});
    CHECK_MSG(!Heightmap::DecodePng(headerless.data(), headerless.size(), image, error) && contains(error, "PNG"), "no IHDR: " + error);
    std::vector<uint8_t> pixelsFirst{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    heightmapfiles::pngAddChunk(pixelsFirst, "IDAT", {0x78, 0x01});
    pixelsFirst.insert(pixelsFirst.end(), plain.begin() + 8, plain.end());
    CHECK_MSG(!Heightmap::DecodePng(pixelsFirst.data(), pixelsFirst.size(), image, error) && contains(error, "PNG"), "pixel data before the header: " + error);

    // An iPhone's PNG, whose CgBI chunk comes before the header, is refused by name (the pixels of one are not in the order a decoder reads, and it is always colour).
    std::vector<uint8_t> phone{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    heightmapfiles::pngAddChunk(phone, "CgBI", {0, 0, 0, 0});
    phone.insert(phone.end(), plain.begin() + 8, plain.end());
    CHECK_MSG(!Heightmap::DecodePng(phone.data(), phone.size(), image, error) && contains(error, "CgBI"), "CgBI first: " + error);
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
    CHECK_MSG(!Heightmap::Load((folder / "empty.png").string(), 0, 0, png, error) && contains(error, "the file is empty"), "an empty file says so, in the sentence and not in a decoder's (the name of this one contains the word): " + error);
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


// --- step 3: a collider that names a file ---------------------------------------------------------------------------------

// A raw terrain file in `folder`: width x depth samples, row-major, from sample(x, z). Returns its path as the colliders write it (forward slashes).
template <typename F>
std::string writeRaw(const fs::path& folder, const char* name, uint32_t width, uint32_t depth, F sample) {
    std::vector<uint16_t> samples;
    for (uint32_t z = 0; z < depth; ++z) {
        for (uint32_t x = 0; x < width; ++x) samples.push_back(static_cast<uint16_t>(sample(x, z)));
    }
    const fs::path file = folder / name;
    CHECK_MSG(heightmapfiles::writeBytes(file, heightmapfiles::rawBytes16(samples)), "the raw file is written");
    return file.generic_string();
}

HeightfieldColliderComponent sourcedCollider(const std::string& path, uint32_t width, uint32_t depth, float scale = 1.0f, float thickness = 4.0f) {
    HeightfieldColliderComponent collider;
    collider.sourcePath = path;
    collider.width = width;
    collider.depth = depth;
    collider.heightScale = scale;
    collider.thickness = thickness;
    return collider;
}

int loggedCount(Log::Level level, const std::string& category, const std::string& needle) {
    int count = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.level == level && entry.category == category && entry.message.find(needle) != std::string::npos) ++count;
    }
    return count;
}

bool gridIsTheConversionOf(const Heightfield& field, const std::vector<uint16_t>& samples, uint32_t white, float scale) {
    if (field.heights().size() != samples.size()) return false;
    for (size_t i = 0; i < samples.size(); ++i) {
        if (bitsOf(field.heights()[i]) != bitsOf(Heightmap::HeightOf(samples[i], white, scale))) return false;
    }
    return true;
}

void testTheCacheReadsAFileOnceAndSharesItAcrossScales() {
    entt::registry registry;
    HeightfieldCache& cache = HeightfieldCache::For(registry);

    // A PNG says its own size: the 99 x 7 the collider carries is ignored for it.
    HeightfieldColliderComponent collider = sourcedCollider(kRamp16Png, 99, 7);
    const Heightfield* ramp = cache.Get(collider);
    CHECK_MSG(ramp != nullptr && ramp->valid(), "a collider on a PNG has a grid");
    if (ramp == nullptr) return;
    CHECK_MSG(ramp->width() == 8u && ramp->depth() == 6u, "of the picture's size, not the collider's");
    CHECK_MSG(gridIsTheConversionOf(*ramp, ramp16Samples(), 65535, 1.0f), "whose heights are the conversion of the file's samples, every bit");
    CHECK_EQ(cache.ImageDecodes(), size_t{1});

    HeightfieldColliderComponent elsewhere = sourcedCollider(kRamp16Png, 3, 3);
    CHECK_MSG(cache.Get(elsewhere) == ramp, "two colliders on one PNG with other width and depth numbers are one grid");
    CHECK_MSG(cache.Get(collider) == ramp, "and asking again is the same grid, with no read");
    CHECK_EQ(cache.ImageDecodes(), size_t{1});

    // Another scale is another grid and is not another read of the file.
    collider.heightScale = 2.5f;
    const Heightfield* taller = cache.Get(collider);
    CHECK_MSG(taller != nullptr && taller != ramp && taller->valid(), "another height scale is another grid");
    CHECK_MSG(taller != nullptr && gridIsTheConversionOf(*taller, ramp16Samples(), 65535, 2.5f), "made from the same samples");
    collider.thickness = 1.0f;
    const Heightfield* thinner = cache.Get(collider);
    CHECK_MSG(thinner != nullptr && thinner != taller && thinner->valid() && thinner->thickness() == 1.0f, "and so is another thickness");
    CHECK_EQ(cache.ImageDecodes(), size_t{1});
    CHECK_EQ(cache.FieldCount(), size_t{3});
    CHECK_EQ(cache.ImageCount(), size_t{1});

    // A raw file has no header: the collider's width and depth are its size, and they are part of the key.
    const Heightfield* raw = cache.Get(sourcedCollider(kRamp16Raw, 8, 6));
    CHECK_MSG(raw != nullptr && raw->width() == 8u && raw->depth() == 6u, "a raw file of 8 x 6 is 8 x 6");
    CHECK_MSG(raw != nullptr && gridIsTheConversionOf(*raw, ramp16Samples(), 65535, 1.0f), "and the same terrain as the PNG of the same numbers");
    const Heightfield* turned = cache.Get(sourcedCollider(kRamp16Raw, 6, 8));
    CHECK_MSG(turned != nullptr && turned != raw && turned->width() == 6u && turned->depth() == 8u, "the same 96 bytes as 6 x 8 are another grid");
    CHECK_EQ(cache.ImageDecodes(), size_t{3});

    // Nothing of this touches the procedural terrain.
    const Heightfield* hills = cache.Get(HeightfieldColliderComponent{});
    CHECK_MSG(hills != nullptr && hills->width() == 64u && hills->depth() == 64u, "a collider with no source is the procedural terrain as before");
    CHECK_EQ(cache.ImageDecodes(), size_t{3});
}

void testAFileThatCannotBeReadIsSaidOnceAndCached() {
    const fs::path folder = scratchFolder("failures");
    entt::registry registry;
    HeightfieldCache& cache = HeightfieldCache::For(registry);
    Log::Clear();

    const std::string missing = (folder / "nothing.png").generic_string();
    HeightfieldColliderComponent collider = sourcedCollider(missing, 8, 8);
    for (int step = 0; step < 5; ++step) CHECK_MSG(cache.Get(collider) == nullptr, "a file that is not there is no grid");
    CHECK_EQ(cache.ImageDecodes(), size_t{1});
    CHECK_MSG(loggedCount(Log::Level::Error, "HeightfieldCache", "nothing.png") == 1, "and it is said once, with the file's name, over five steps");
    collider.thickness = 2.0f;
    CHECK_MSG(cache.Get(collider) == nullptr && cache.ImageDecodes() == 1, "another thickness of the same missing file reads nothing more");
    CHECK_MSG(loggedCount(Log::Level::Error, "HeightfieldCache", "nothing.png") == 1, "and says nothing more");

    // A raw file of the wrong length: the sentence has both lengths.
    const std::string shortFile = writeRaw(folder, "short.r16", 5, 4, [](uint32_t x, uint32_t z) { return x + z; });
    CHECK_MSG(cache.Get(sourcedCollider(shortFile, 8, 8)) == nullptr, "a raw file of 40 bytes is not 8 x 8");
    CHECK_MSG(loggedCount(Log::Level::Error, "HeightfieldCache", "128 bytes") == 1 && loggedCount(Log::Level::Error, "HeightfieldCache", "this file is 40") >= 1, "the sentence says what it expected and what it got");
    CHECK_MSG(cache.Get(sourcedCollider(shortFile, 5, 4)) != nullptr, "and the same file is a grid at its own size");

    // Not a heightmap by its extension.
    const fs::path jpeg = folder / "photo.jpg";
    CHECK(heightmapfiles::writeBytes(jpeg, {1, 2, 3}));
    CHECK_MSG(cache.Get(sourcedCollider(jpeg.generic_string(), 8, 8)) == nullptr, "a JPEG is no heightmap");
    CHECK_MSG(loggedCount(Log::Level::Error, "HeightfieldCache", "not a heightmap file") == 1, "and the log says that");

    // A scale that is not a number never reaches the file.
    const size_t decodes = cache.ImageDecodes();
    HeightfieldColliderComponent bad = sourcedCollider(kRamp16Png, 8, 6, std::numeric_limits<float>::quiet_NaN());
    Log::Clear();
    CHECK_MSG(cache.Get(bad) == nullptr && cache.ImageDecodes() == decodes, "a NaN scale is refused before any read, as it always was");
    // ... and it is SAID (S25 review pass): a NaN has no key to cache the failure against, so the cache remembers the file it was said for, once, with the number's name.
    for (int step = 0; step < 4; ++step) CHECK(cache.Get(bad) == nullptr);
    CHECK_MSG(loggedCount(Log::Level::Error, "HeightfieldCache", "ramp16.png") == 1 && loggedCount(Log::Level::Error, "HeightfieldCache", "Height Scale is not a finite number") == 1,
              "a NaN scale is said once over five steps, naming the file and the number");
    bad.thickness = std::numeric_limits<float>::infinity();
    CHECK(cache.Get(bad) == nullptr);
    CHECK_MSG(loggedCount(Log::Level::Error, "HeightfieldCache", "Thickness is not a finite number") == 1 && loggedCount(Log::Level::Error, "HeightfieldCache", "ramp16.png") == 2,
              "an infinite thickness is another sentence, said once");
    for (int step = 0; step < 3; ++step) CHECK(cache.Get(bad) == nullptr);
    CHECK_MSG(loggedCount(Log::Level::Error, "HeightfieldCache", "ramp16.png") == 2, "and nothing more over three more steps");
    bad.heightScale = 1.0f;
    bad.thickness = 4.0f;
    CHECK_MSG(cache.Get(bad) != nullptr, "the numbers fixed, the file reads");
    bad.heightScale = std::numeric_limits<float>::quiet_NaN();
    CHECK(cache.Get(bad) == nullptr);
    CHECK_MSG(loggedCount(Log::Level::Error, "HeightfieldCache", "Height Scale is not a finite number") == 2, "a number that breaks again is said again");
    // The procedural terrain has always refused it without a word, and still does: the sentence names a file.
    Log::Clear();
    HeightfieldColliderComponent hills;
    hills.heightScale = std::numeric_limits<float>::quiet_NaN();
    CHECK_MSG(cache.Get(hills) == nullptr && Log::Snapshot().empty(), "a procedural terrain with a NaN scale is refused and says nothing, as before");

    std::error_code ignored;
    fs::remove_all(folder, ignored);
}

void testInvalidateReadsTheFileAgainAndSeesOneThatAppears() {
    const fs::path folder = scratchFolder("invalidate");
    entt::registry registry;
    HeightfieldCache& cache = HeightfieldCache::For(registry);

    const std::string path = writeRaw(folder, "hills.r16", 4, 3, [](uint32_t x, uint32_t) { return x * 1000; });
    const HeightfieldColliderComponent collider = sourcedCollider(path, 4, 3);
    const Heightfield* first = cache.Get(collider);
    CHECK_MSG(first != nullptr && gridIsTheConversionOf(*first, {0, 1000, 2000, 3000, 0, 1000, 2000, 3000, 0, 1000, 2000, 3000}, 65535, 1.0f), "the file as it was");

    // The file changes on disk. Nothing has said so: the cache still holds what it read, which is what the solver is colliding.
    writeRaw(folder, "hills.r16", 4, 3, [](uint32_t x, uint32_t) { return 9000 + x * 10; });
    CHECK_MSG(cache.Get(collider) == first, "an edit nobody reported is not read");
    CHECK_EQ(cache.Invalidate((folder / "other.r16").generic_string()), size_t{0});
    CHECK_MSG(cache.Get(collider) == first && cache.ImageDecodes() == 1, "and another file's change leaves it alone");

    CHECK_EQ(cache.Invalidate(path), size_t{2});   // the picture and the one grid made from it
    const Heightfield* second = cache.Get(collider);
    CHECK_MSG(second != nullptr && gridIsTheConversionOf(*second, {9000, 9010, 9020, 9030, 9000, 9010, 9020, 9030, 9000, 9010, 9020, 9030}, 65535, 1.0f),
              "after the watcher says it changed, the next ask reads the new numbers");
    CHECK_EQ(cache.ImageDecodes(), size_t{2});

    // A file that was missing and then appears: the failure was cached, and fixing it is the event Invalidate answers.
    const std::string later = (folder / "later.r16").generic_string();
    const HeightfieldColliderComponent waiting = sourcedCollider(later, 4, 3);
    Log::Clear();
    CHECK_MSG(cache.Get(waiting) == nullptr, "no file, no grid");
    writeRaw(folder, "later.r16", 4, 3, [](uint32_t, uint32_t z) { return z * 20000; });
    CHECK_MSG(cache.Get(waiting) == nullptr, "and a file that appears is not seen until it is reported");
    CHECK_EQ(cache.Invalidate(later), size_t{2});   // the failed picture and the failed grid
    const Heightfield* appeared = cache.Get(waiting);
    CHECK_MSG(appeared != nullptr && appeared->valid(), "a path that decoded to nothing is dropped too, and then it reads");
    CHECK_MSG(loggedCount(Log::Level::Error, "HeightfieldCache", "later.r16") == 1, "the failure was said once, before the file came");

    std::error_code ignored;
    fs::remove_all(folder, ignored);
}

void testTrimKeepsThePicturesAThrongNeedsAndBoundsTheGrids() {
    const fs::path folder = scratchFolder("trim");
    std::vector<std::string> paths;
    for (int i = 0; i < 10; ++i) {
        paths.push_back(writeRaw(folder, ("f" + std::to_string(i) + ".r16").c_str(), 4, 4, [i](uint32_t x, uint32_t z) { return x * 100 + z + static_cast<uint32_t>(i); }));
    }
    entt::registry registry;
    HeightfieldCache& cache = HeightfieldCache::For(registry);
    cache.Trim();
    for (const std::string& path : paths) CHECK(cache.Get(sourcedCollider(path, 4, 4)) != nullptr);
    CHECK_EQ(cache.ImageCount(), size_t{10});
    CHECK_EQ(cache.ImageDecodes(), size_t{10});

    cache.Trim();
    CHECK_MSG(cache.ImageCount() == 10, "ten pictures over the cap of eight stay while the step before asked for all ten: a scene that needs them does not read them every step");
    for (int i = 0; i < 2; ++i) CHECK(cache.Get(sourcedCollider(paths[i], 4, 4)) != nullptr);
    cache.Trim();
    CHECK_MSG(cache.ImageCount() == 2, "and when only two were asked for, the other eight go");
    CHECK_EQ(cache.ImageDecodes(), size_t{10});
    CHECK_MSG(cache.Get(sourcedCollider(paths[7], 4, 4)) != nullptr && cache.ImageDecodes() == 10, "a grid that is still held needs no picture, and the one that went is not read for it");
    CHECK(cache.Get(sourcedCollider(paths[7], 4, 4, 3.0f)) != nullptr);
    CHECK_MSG(cache.ImageDecodes() == 11, "a picture that went is read again when a grid that is not held needs it");
    for (int i = 0; i < 6; ++i) cache.Trim();
    CHECK_MSG(cache.ImageCount() == 3, "under the cap nothing is dropped, however long it was unused");

    // A grid that is hit keeps its picture: ask only for grids already made (no picture lookup of their own) and the pictures of the last step are the ones they came from.
    cache.Trim();
    cache.Trim();
    CHECK(cache.Get(sourcedCollider(paths[0], 4, 4)) != nullptr);
    cache.Trim();
    CHECK_MSG(cache.ImageCount() >= 1 && cache.Get(sourcedCollider(paths[0], 4, 4)) != nullptr, "a grid that was asked for kept its picture through a Trim");
    const size_t decodesNow = cache.ImageDecodes();
    CHECK_MSG(cache.Get(sourcedCollider(paths[0], 4, 4)) != nullptr && cache.ImageDecodes() == decodesNow, "and asking for it again reads nothing");

    // The grids: a slider writes a new scale every frame. Thirty-one are kept, and with the thirty-second the cap is reached: at the top of the next step the grids the step
    // before did NOT ask for go (the review pass: it used to be all of them, which a scene that really asks for more than thirty-one every step paid for with a rebuild of
    // every one of them every step), the one it did ask for stays, and so do the pictures.
    entt::registry slid;
    HeightfieldCache& sliding = HeightfieldCache::For(slid);
    HeightfieldColliderComponent slider = sourcedCollider(paths[0], 4, 4);
    for (int i = 0; i < 31; ++i) {
        slider.heightScale = 1.0f + static_cast<float>(i);
        CHECK(sliding.Get(slider) != nullptr);
    }
    sliding.Trim();
    CHECK_MSG(sliding.FieldCount() == 31, "thirty-one grids are under the cap");
    slider.heightScale = 99.0f;
    CHECK(sliding.Get(slider) != nullptr);
    CHECK_EQ(sliding.FieldCount(), HeightfieldCache::kMaxFields);
    sliding.Trim();
    CHECK_MSG(sliding.FieldCount() == 1, "the thirty-second reaches the cap, and at the top of the next step only the grid the last step asked for stays");
    CHECK_MSG(sliding.ImageCount() == 1, "and the pictures are not touched");

    // The bytes: a 2049 x 2049 grid is 16.8 MB, and eight of them are past 128 MiB although eight is far under the count.
    const std::string big = writeRaw(folder, "big.r16", 2049, 2049, [](uint32_t x, uint32_t z) { return (x * 31 + z * 17) & 0xFFFF; });
    entt::registry heavy;
    HeightfieldCache& fresh = HeightfieldCache::For(heavy);
    fresh.Trim();
    for (int i = 0; i < 7; ++i) CHECK(fresh.Get(sourcedCollider(big, 2049, 2049, 1.0f + static_cast<float>(i))) != nullptr);
    const uint64_t perGrid = uint64_t{2049} * 2049 * sizeof(float);
    CHECK_MSG(fresh.FieldBytes() == 7 * perGrid && fresh.FieldBytes() < HeightfieldCache::kMaxFieldBytes, "seven of them are under the budget");
    fresh.Trim();
    CHECK_MSG(fresh.FieldCount() == 7, "and kept");
    CHECK(fresh.Get(sourcedCollider(big, 2049, 2049, 8.0f)) != nullptr);
    CHECK_MSG(fresh.FieldBytes() == 8 * perGrid && fresh.FieldBytes() > HeightfieldCache::kMaxFieldBytes, "the eighth is past it");
    fresh.Trim();
    CHECK_MSG(fresh.FieldCount() == 1 && fresh.FieldBytes() == perGrid, "and the seven the last step did not ask for are dropped, at the top of the next step");
    CHECK_MSG(fresh.ImageCount() == 1 && fresh.ImageDecodes() == 1, "the 8 MB file was read once for all eight");

    std::error_code ignored;
    fs::remove_all(folder, ignored);
}

// --- physics over a file ----------------------------------------------------------------------------------------------------

entt::entity makeFileTerrain(entt::registry& registry, const std::string& path, uint32_t width, uint32_t depth, float scale, const glm::vec3& position = glm::vec3(0.0f)) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    registry.emplace<HeightfieldColliderComponent>(entity, sourcedCollider(path, width, depth, scale));
    return entity;
}

entt::entity makeBall(entt::registry& registry, const glm::vec3& position, float radius = 0.5f) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    registry.emplace<RigidBodyComponent>(entity).mass = 1.0f;
    registry.emplace<SphereColliderComponent>(entity).radius = radius;
    return entity;
}

void stepSeconds(entt::registry& registry, float seconds) {
    const float step = 1.0f / 60.0f;
    for (float t = 0.0f; t < seconds; t += step) PhysicsSystem::Update(registry, step);
}

void testABallRestsOnWhatTheFileDescribesAndFallsThroughAFileThatIsNotThere() {
    const fs::path folder = scratchFolder("physics");

    // A plateau: every sample white, so the surface is exactly the height scale (2 m) everywhere, 17 x 17 m, centred on the entity.
    const std::string plateau = writeRaw(folder, "plateau.r16", 17, 17, [](uint32_t, uint32_t) { return 65535u; });
    {
        entt::registry registry;
        makeFileTerrain(registry, plateau, 17, 17, 2.0f);
        const entt::entity ball = makeBall(registry, glm::vec3(0.0f, 5.0f, 0.0f));
        stepSeconds(registry, 3.0f);
        const float y = registry.get<TransformComponent>(ball).position.y;
        CHECK_MSG(std::fabs(y - 2.5f) < 0.05f, "a ball dropped on a file of white rests on it, a radius above the scale: y = " + std::to_string(y));
        CHECK_MSG(glm::length(registry.get<RigidBodyComponent>(ball).velocity) < 0.5f, "and has come to rest");

        const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, glm::vec3(1.0f, 10.0f, 1.0f), glm::vec3(0.0f, -1.0f, 0.0f), 20.0f);
        CHECK_MSG(hit.hit && std::fabs(hit.distance - 8.0f) < 1e-3f, "a ray down onto it meets the surface the file describes (8 m from 10 m up)");
        CHECK_MSG(PhysicsSystem::IsGrounded(registry, glm::vec3(4.0f, 2.05f, 4.0f)), "IsGrounded sees it");
        CHECK_MSG(!PhysicsSystem::IsGrounded(registry, glm::vec3(4.0f, 3.5f, 4.0f)), "and does not see it from a metre and a half up");
    }

    // The control: the same world, the file not there. Nothing else stops the ball, and nothing is said every step.
    {
        entt::registry registry;
        makeFileTerrain(registry, (folder / "nothing.r16").generic_string(), 17, 17, 2.0f);
        const entt::entity ball = makeBall(registry, glm::vec3(0.0f, 5.0f, 0.0f));
        Log::Clear();
        stepSeconds(registry, 3.0f);
        CHECK_MSG(registry.get<TransformComponent>(ball).position.y < -20.0f, "with the file missing the ball falls through: there is no surface");
        CHECK_MSG(loggedCount(Log::Level::Error, "HeightfieldCache", "nothing.r16") == 1, "the physics step and the queries said it once between them");
        CHECK_MSG(!PhysicsSystem::Raycast(registry, glm::vec3(0.0f, 10.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 50.0f, ball).hit, "and a ray (that ignores the ball) finds nothing");
    }

    // A ramp: 33 x 33, rising along +x. The ball put on it rolls to -x, down, and the surface under it is the file's.
    const std::string ramp = writeRaw(folder, "ramp.r16", 33, 33, [](uint32_t x, uint32_t) { return x * 2047u; });
    {
        entt::registry registry;
        const entt::entity terrain = makeFileTerrain(registry, ramp, 33, 33, 8.0f);
        const HeightfieldColliderComponent& collider = registry.get<HeightfieldColliderComponent>(terrain);
        const Heightfield* field = HeightfieldCache::For(registry).Get(collider);
        CHECK_MSG(field != nullptr, "the ramp is a grid");
        if (field == nullptr) return;
        float surface = 0.0f;
        // Vertex (16, 16) of a 33 x 33 grid is at (-0.5, -0.5): the grid is centred as the mesh is, on 16.5.
        CHECK_MSG(field->HeightAt(-0.5f, -0.5f, surface), "the middle of the ramp is on the grid");
        const float expected = Heightmap::HeightOf(static_cast<uint16_t>(16 * 2047), 65535, 8.0f);
        CHECK_MSG(std::fabs(surface - expected) < 1e-5f, "at the height the file's sample gives it");

        const float startHeight = surface + 0.5f;
        const entt::entity ball = makeBall(registry, glm::vec3(-0.5f, startHeight, -0.5f));
        stepSeconds(registry, 1.5f);
        const glm::vec3 where = registry.get<TransformComponent>(ball).position;
        CHECK_MSG(where.x < -1.0f && where.y < startHeight - 0.2f, "put on the ramp, the ball rolls to -x and down: " + std::to_string(where.x) + ", " + std::to_string(where.y));
        float under = 0.0f;
        CHECK_MSG(field->HeightAt(where.x, where.z, under) && where.y > under && where.y < under + 0.7f, "and is on the file's surface, not through it");
    }

    std::error_code ignored;
    fs::remove_all(folder, ignored);
}

// --- the scene, the prefab -----------------------------------------------------------------------------------------------

void testASceneAndAPrefabCarryTheSourceAndAnEmptyOneWritesTheOldLine() {
    const std::string source = "tests/fixtures/heightmap/ramp16.png";
    {
        entt::registry registry;
        const entt::entity plain = registry.create();
        registry.emplace<TagComponent>(plain, "Hills");
        registry.emplace<HeightfieldColliderComponent>(plain);
        const std::string text = SceneSerializer::SerializeToString(registry);
        CHECK_MSG(text.find("\"HeightfieldCollider\": { \"Width\": 64, \"Depth\": 64, \"HeightScale\": 0.6, \"Thickness\": 4, \"IsTrigger\": false, \"Layer\": 1, \"CollidesWith\": 4294967295 },") !=
                      std::string::npos,
                  "a collider with no source writes the line it always did");
        CHECK_MSG(text.find("\"Source\"") == std::string::npos, "and not one key more");

        entt::registry loaded;
        CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
        size_t count = 0;
        for (const auto entity : loaded.view<HeightfieldColliderComponent>()) {
            ++count;
            CHECK_MSG(loaded.get<HeightfieldColliderComponent>(entity).sourcePath.empty(), "and it reads back with none");
        }
        CHECK_EQ(count, size_t{1});
    }
    {
        entt::registry registry;
        const entt::entity entity = registry.create();
        registry.emplace<TagComponent>(entity, "Mountain");
        auto& collider = registry.emplace<HeightfieldColliderComponent>(entity, sourcedCollider(source, 8, 6, 12.5f, 7.0f));
        collider.layer = 4;
        collider.isTrigger = true;
        const std::string text = SceneSerializer::SerializeToString(registry);
        CHECK_MSG(text.find("\"Source\": \"" + source + "\"") != std::string::npos, "a collider with a source writes it under the key the hull's uses");

        entt::registry loaded;
        CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
        const auto view = loaded.view<HeightfieldColliderComponent>();
        CHECK_EQ(view.size(), size_t{1});
        for (const auto entity2 : view) {
            const auto& back = loaded.get<HeightfieldColliderComponent>(entity2);
            CHECK_MSG(back.sourcePath == source, "the scene brings the source back");
            CHECK_MSG(back.width == 8u && back.depth == 6u && back.heightScale == 12.5f && back.thickness == 7.0f && back.layer == 4u && back.isTrigger,
                      "with every number the collider had (a raw file's size is its Width and Depth)");
        }

        // The prefab goes through the same codec.
        const std::string prefab = (fs::temp_directory_path() / "supersonic_test_heightmap" / "mountain.prefab").string();
        std::error_code ignored;
        fs::create_directories(fs::path(prefab).parent_path(), ignored);
        CHECK(PrefabSerializer::SavePrefab(registry, entity, prefab).ok);
        entt::registry spawned;
        const entt::entity clone = PrefabSerializer::InstantiatePrefab(spawned, prefab);
        CHECK_MSG(clone != entt::null && spawned.all_of<HeightfieldColliderComponent>(clone) && spawned.get<HeightfieldColliderComponent>(clone).sourcePath == source,
                  "and so does a prefab");
        fs::remove(prefab, ignored);
    }
    {
        // A scene written before this existed has no Source and no Guid: it is the procedural terrain.
        entt::registry loaded;
        const std::string old = "{ \"Version\": 1, \"Entities\": [ { \"Tag\": \"Old\", \"HeightfieldCollider\": { \"Width\": 40, \"Depth\": 30, \"HeightScale\": 1.5, \"Thickness\": 3 } } ] }";
        const SerializationResult result = SceneSerializer::DeserializeFromString(loaded, old);
        CHECK_MSG(result.ok, result.message);
        for (const auto entity : loaded.view<HeightfieldColliderComponent>()) {
            const auto& c = loaded.get<HeightfieldColliderComponent>(entity);
            CHECK_MSG(c.sourcePath.empty() && c.width == 40u && c.depth == 30u, "an older scene has no source");
        }
    }
}

// --- the state hash ------------------------------------------------------------------------------------------------------

uint64_t hashOfAWorldWithATerrainOn(const std::string& path, uint32_t width, uint32_t depth, bool warm = false) {
    entt::registry registry;
    makeFileTerrain(registry, path, width, depth, 1.0f);
    if (warm) HeightfieldCache::For(registry).Get(registry.get<HeightfieldColliderComponent>(*registry.view<HeightfieldColliderComponent>().begin()));
    return StateHash::Compute(registry);
}

void testTheHashCoversTheFileAndNotTheCache() {
    const fs::path folder = scratchFolder("hash");
    const std::string a = writeRaw(folder, "a.r16", 4, 4, [](uint32_t x, uint32_t z) { return x * 900 + z * 31; });
    const std::string b = writeRaw(folder, "b.r16", 4, 4, [](uint32_t x, uint32_t z) { return x * 900 + z * 31 + (x == 3 && z == 3 ? 1 : 0); });
    const std::string aCopy = writeRaw(folder, "elsewhere.r16", 4, 4, [](uint32_t x, uint32_t z) { return x * 900 + z * 31; });

    const uint64_t hashA = hashOfAWorldWithATerrainOn(a, 4, 4);
    CHECK_MSG(hashA == hashOfAWorldWithATerrainOn(a, 4, 4), "the same world hashes alike");
    CHECK_MSG(hashA == hashOfAWorldWithATerrainOn(a, 4, 4, true), "cold or warm: a cache that was filled by the step is not state");
    CHECK_MSG(hashOfAWorldWithATerrainOn(b, 4, 4) != hashA, "one sample of one file is another world");
    CHECK_MSG(hashOfAWorldWithATerrainOn(aCopy, 4, 4) == hashA, "the same bytes under another name are the same world: the path is authored, the content is state");
    CHECK_MSG(hashOfAWorldWithATerrainOn((folder / "gone.r16").generic_string(), 4, 4) != hashA, "a file that is not there is another world");
    CHECK_MSG(hashOfAWorldWithATerrainOn(a, 2, 8) != hashA, "a raw file read as 2 x 8 (it is 16 samples, 32 bytes: it reads) is another grid");
    CHECK_MSG(hashOfAWorldWithATerrainOn(a, 4, 5) != hashA, "and one read as the wrong size, which fails, is another world still");
    CHECK_MSG(hashOfAWorldWithATerrainOn(a, 4, 5) == hashOfAWorldWithATerrainOn((folder / "gone.r16").generic_string(), 4, 4),
              "a file that cannot be read folds the same failure whatever the reason");

    // What the cache holds is the file as it was read. A decode is a cache fill: the hash decodes through the registry's cache once, and an Invalidate that makes it decode
    // again changes nothing.
    {
        entt::registry registry;
        makeFileTerrain(registry, a, 4, 4, 1.0f);
        const uint64_t cold = StateHash::Compute(registry);
        HeightfieldCache& cache = HeightfieldCache::For(registry);
        CHECK_EQ(cache.ImageDecodes(), size_t{1});
        CHECK_MSG(StateHash::Compute(registry) == cold && cache.ImageDecodes() == 1, "a second hash reads nothing");
        CHECK_EQ(cache.Invalidate(a), size_t{1});
        CHECK_MSG(StateHash::Compute(registry) == cold && cache.ImageDecodes() == 2, "and one after the cache lost the picture reads it again and agrees");

        // The file is edited and the watcher reports it: the world is another world from then on, which is the point.
        writeRaw(folder, "a.r16", 4, 4, [](uint32_t x, uint32_t z) { return x * 900 + z * 31 + 5; });
        CHECK_MSG(StateHash::Compute(registry) == cold, "an edit nobody reported is not in the hash either: it hashes what the solver collides");
        cache.Invalidate(a);
        CHECK_MSG(StateHash::Compute(registry) != cold, "a reported edit is");
    }

    // Authored numbers stay out of it, as every collider's do.
    {
        entt::registry registry;
        makeFileTerrain(registry, b, 4, 4, 1.0f);
        const uint64_t one = StateHash::Compute(registry);
        registry.get<HeightfieldColliderComponent>(*registry.view<HeightfieldColliderComponent>().begin()).heightScale = 9.0f;
        CHECK_MSG(StateHash::Compute(registry) == one, "the height scale is authored and not hashed");
    }

    std::error_code ignored;
    fs::remove_all(folder, ignored);
}

// --- a recording made on one file ----------------------------------------------------------------------------------------

struct TerrainRun {
    entt::registry registry;
    entt::entity ball{entt::null};

    TerrainRun(const std::string& path, uint32_t width, uint32_t depth) {
        registry.ctx().emplace<SimulationClock>().fixedDelta = 1.0f / 60.0f;
        makeFileTerrain(registry, path, width, depth, 2.0f);
        ball = makeBall(registry, glm::vec3(0.0f, 5.0f, 0.0f));
    }

    // One tick as the app has it for what this checks: the session's step (the recorded input or the capture, and the checkpoint compared before the tick), then physics.
    bool tick(RecordingSession& session) {
        auto& clock = registry.ctx().get<SimulationClock>();
        if (!session.Step(registry, clock.runTick)) return false;
        PhysicsSystem::Update(registry, clock.fixedDelta);
        ++clock.tick;
        ++clock.runTick;
        Input::EndReplayedTick();
        return true;
    }
};

void restTheDevices() {
    Input::ClearBindings();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
    Input::BeginTickInput();
}

void testARecordingMadeOnOneFileDivergesAtTickZeroOnAnotherOrNone() {
    const fs::path folder = scratchFolder("replay");
    const std::string a = writeRaw(folder, "a.r16", 17, 17, [](uint32_t, uint32_t) { return 65535u; });
    const std::string b = writeRaw(folder, "b.r16", 17, 17, [](uint32_t x, uint32_t) { return x < 8 ? 65535u : 60000u; });
    const std::string aCopy = writeRaw(folder, "a_copy.r16", 17, 17, [](uint32_t, uint32_t) { return 65535u; });
    const fs::path recordingPath = folder / "terrain.replay";

    restTheDevices();
    uint64_t finalHash = 0;
    {
        TerrainRun run(a, 17, 17);
        RecordingSession session;
        CHECK_MSG(session.SetUp(run.registry, {"", recordingPath.string()}, "tests/terrain.scene"), "a recording starts");
        for (int i = 0; i < 90; ++i) CHECK(run.tick(session));
        std::ostringstream said;
        CHECK_MSG(session.Finish(run.registry, recordingPath.string(), said), "and is written");
        finalHash = StateHash::Compute(run.registry);
        CHECK_MSG(run.registry.get<TransformComponent>(run.ball).position.y > 2.0f, "the ball it recorded rests on the file's surface");
    }
    restTheDevices();

    const auto replay = [&](const std::string& path, uint32_t width, uint32_t depth, bool& diverged, uint64_t& at, uint64_t& endHash) {
        TerrainRun run(path, width, depth);
        RecordingSession session;
        restTheDevices();
        CHECK_MSG(session.SetUp(run.registry, {recordingPath.string(), ""}, "tests/terrain.scene"), "a replay starts");
        Log::Clear();
        for (int i = 0; i < 90; ++i) {
            if (!run.tick(session)) break;
        }
        diverged = session.Diverged();
        at = session.DivergedAtTick();
        endHash = StateHash::Compute(run.registry);
        restTheDevices();
    };

    bool diverged = true;
    uint64_t at = 99;
    uint64_t endHash = 0;
    replay(a, 17, 17, diverged, at, endHash);
    CHECK_MSG(!diverged && endHash == finalHash, "against the file it was recorded on it reproduces, to the bit");
    replay(aCopy, 17, 17, diverged, at, endHash);
    CHECK_MSG(!diverged && endHash == finalHash, "and against a copy of it under another name");
    replay(b, 17, 17, diverged, at, endHash);
    CHECK_MSG(diverged && at == 0, "against another file it diverges at tick 0, before the first step has read a surface");
    CHECK_MSG(endHash != finalHash, "and does not end where the recording did");
    replay((folder / "gone.r16").generic_string(), 17, 17, diverged, at, endHash);
    CHECK_MSG(diverged && at == 0, "against a file that is gone it diverges at tick 0 too");
    replay(a, 17, 16, diverged, at, endHash);
    CHECK_MSG(diverged && at == 0, "and against the right file read as the wrong size, which cannot be read");

    std::error_code ignored;
    fs::remove_all(folder, ignored);
}

// --- step 4: the mesh that draws what the collider collides -------------------------------------------------------------------

// Stands in for MeshRegistry, which needs a device (test_device holds the real one). Records every call, so a test says what the sync did and what it cost.
struct FakeMeshes {
    std::map<std::string, uint32_t> lookup;
    uint32_t nextId{7};   // not zero: zero is the cube in the real one
    std::vector<std::string> calls;

    uint32_t Find(const std::string& key) const {
        const auto it = lookup.find(key);
        return it == lookup.end() ? 0xFFFFFFFFu : it->second;
    }
    uint32_t Upload(const std::string& key, const MeshData& data) {
        calls.push_back("upload " + key + " " + std::to_string(data.vertices.size()) + " " + std::to_string(data.indices.size() / 3));
        const uint32_t id = nextId++;
        lookup[key] = id;
        return id;
    }
    bool Replace(uint32_t id, const MeshData& data) {
        calls.push_back("replace " + std::to_string(id) + " " + std::to_string(data.vertices.size()) + " " + std::to_string(data.indices.size() / 3));
        return true;
    }
    // Never indexes past the end: a mutation that drops a call leaves the list short, and a test that read calls[1] would abort instead of saying what it expected.
    std::string call(size_t index) const { return index < calls.size() ? calls[index] : "(no such call)"; }
};

constexpr uint32_t kNoMeshId = 0xFFFFFFFFu;

Heightfield makeField(uint32_t width, uint32_t depth, float xSlope, float zSlope) {
    std::vector<float> heights;
    for (uint32_t z = 0; z < depth; ++z) {
        for (uint32_t x = 0; x < width; ++x) heights.push_back(static_cast<float>(x) * xSlope + static_cast<float>(z) * zSlope);
    }
    Heightfield field;
    CHECK_MSG(field.Build(width, depth, 1.0f, std::move(heights)), "the grid builds");
    return field;
}

bool nearVec(const glm::vec3& a, const glm::vec3& b, float tolerance = 1e-6f) { return glm::length(a - b) <= tolerance; }

void testTheMeshIsTheColliderVertexForVertex() {
    // 5 x 4 vertices on a plane that rises 0.5 a cell along x and 0.25 along z, both exact in a float.
    const Heightfield field = makeField(5, 4, 0.5f, 0.25f);
    MeshData mesh;
    HeightmapTerrainSystem::BakeReport report;
    CHECK_MSG(HeightmapTerrainSystem::Bake(field, mesh, HeightmapTerrainSystem::kMaxVertices, &report), "a valid grid bakes");
    CHECK_MSG(mesh.vertices.size() == 20u && mesh.indices.size() == size_t{4 * 3 * 6}, "one vertex per grid vertex and two triangles per cell");
    CHECK_MSG(report.vertices == 20u && report.triangles == 24u && !report.tooLarge && report.why.empty(), "and the report says so");
    if (mesh.vertices.size() != 20u || mesh.indices.size() != 72u) return;

    bool samePositions = true, white = true, upNormals = true, tangentsSet = true;
    for (uint32_t z = 0; z < 4; ++z) {
        for (uint32_t x = 0; x < 5; ++x) {
            const Vertex& vertex = mesh.vertices[static_cast<size_t>(z) * 5 + x];
            const glm::vec3 expected = field.VertexAt(x, z);
            samePositions = samePositions && bitsOf(vertex.pos.x) == bitsOf(expected.x) && bitsOf(vertex.pos.y) == bitsOf(expected.y) && bitsOf(vertex.pos.z) == bitsOf(expected.z);
            white = white && vertex.color == glm::vec3(1.0f);
            // A plane has one normal, the edges included (their difference is one-sided over one cell and is the same slope): (-0.5, 1, -0.25) normalised.
            upNormals = upNormals && nearVec(vertex.normal, glm::normalize(glm::vec3(-0.5f, 1.0f, -0.25f)));
            tangentsSet = tangentsSet && glm::length(glm::vec3(vertex.tangent)) > 0.5f && std::abs(vertex.tangent.w) == 1.0f;
        }
    }
    CHECK_MSG(samePositions, "every mesh vertex is the collider's vertex, bit for bit (Heightfield::VertexAt: the grid's own centring and heights)");
    CHECK_MSG(white, "vertex colour is white, so the material is the colour");
    CHECK_MSG(upNormals, "the normals are the slope's, one-sided on an edge");
    CHECK_MSG(tangentsSet, "tangents are made, as every mesh's are");

    const auto uv = [&](uint32_t x, uint32_t z) { return mesh.vertices[static_cast<size_t>(z) * 5 + x].texCoord; };
    CHECK_MSG(uv(0, 0) == glm::vec2(0.0f, 0.0f) && uv(4, 0) == glm::vec2(1.0f, 0.0f) && uv(0, 3) == glm::vec2(0.0f, 1.0f) && uv(4, 3) == glm::vec2(1.0f, 1.0f),
              "the texture coordinates run 0 to 1 over the whole map, corner to corner");
    CHECK_MSG(uv(2, 1) == glm::vec2(0.5f, 1.0f / 3.0f), "and are linear in between");

    // GenerateTerrainMesh's winding: (TL, BL, TR) then (TR, BL, BR), the first cell and the last.
    const std::vector<uint32_t> firstCell = {0, 5, 1, 1, 5, 6};
    const std::vector<uint32_t> lastCell = {13, 18, 14, 14, 18, 19};
    CHECK_MSG(std::equal(firstCell.begin(), firstCell.end(), mesh.indices.begin()), "the first cell is the two triangles of the procedural terrain");
    CHECK_MSG(std::equal(lastCell.begin(), lastCell.end(), mesh.indices.end() - 6), "and the last");
    bool facesUp = true;
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        const glm::vec3 a = mesh.vertices[mesh.indices[i]].pos, b = mesh.vertices[mesh.indices[i + 1]].pos, c = mesh.vertices[mesh.indices[i + 2]].pos;
        facesUp = facesUp && glm::cross(b - a, c - a).y > 0.0f;
    }
    CHECK_MSG(facesUp, "every triangle faces up, so the terrain is drawn from above and not from below");

    glm::vec3 lo(1e30f), hi(-1e30f);
    for (const Vertex& vertex : mesh.vertices) {
        lo = glm::min(lo, vertex.pos);
        hi = glm::max(hi, vertex.pos);
    }
    CHECK_MSG(mesh.boundsMin == lo && mesh.boundsMax == hi, "the bounds are the vertices'");
}

void testASlopeThatChangesGivesTheCentralDifference() {
    // x heights 0, 0, 4 over three columns: the middle column's slope is (4 - 0) / 2 = 2 and the edges' are one-sided: 0 on the left, 4 on the right.
    std::vector<float> heights;
    for (uint32_t z = 0; z < 3; ++z) {
        for (const float h : {0.0f, 0.0f, 4.0f}) heights.push_back(h);
    }
    Heightfield field;
    CHECK(field.Build(3, 3, 1.0f, heights));
    MeshData mesh;
    CHECK(HeightmapTerrainSystem::Bake(field, mesh));
    if (mesh.vertices.size() != 9u) return;
    CHECK_MSG(nearVec(mesh.vertices[4].normal, glm::normalize(glm::vec3(-2.0f, 1.0f, 0.0f))), "inside, the slope across two cells over two");
    CHECK_MSG(nearVec(mesh.vertices[3].normal, glm::vec3(0.0f, 1.0f, 0.0f)), "on the left edge, one cell, flat");
    CHECK_MSG(nearVec(mesh.vertices[5].normal, glm::normalize(glm::vec3(-4.0f, 1.0f, 0.0f))), "on the right edge, one cell, rising");
}

void testTheMeshOfAFileAndOfTheProceduralFieldAreTheirColliders() {
    entt::registry registry;
    HeightfieldCache& cache = HeightfieldCache::For(registry);

    // A file: the mesh is made from the grid the cache hands the solver, so it is that grid.
    const HeightfieldColliderComponent file = sourcedCollider(kRamp16Png, 0, 0, 3.0f);
    const Heightfield* field = cache.Get(file);
    MeshData mesh;
    CHECK_MSG(field != nullptr && HeightmapTerrainSystem::Bake(*field, mesh), "a collider on a file bakes");
    if (field == nullptr || mesh.vertices.size() != size_t{field->width()} * field->depth()) return;
    bool same = true;
    for (uint32_t z = 0; z < field->depth(); ++z) {
        for (uint32_t x = 0; x < field->width(); ++x) {
            const glm::vec3 a = mesh.vertices[static_cast<size_t>(z) * field->width() + x].pos;
            const glm::vec3 b = field->VertexAt(x, z);
            same = same && bitsOf(a.x) == bitsOf(b.x) && bitsOf(a.y) == bitsOf(b.y) && bitsOf(a.z) == bitsOf(b.z);
        }
    }
    CHECK_MSG(same, "the mesh of a file is its collider's grid, vertex for vertex");
    CHECK_MSG(mesh.vertices.back().pos.y == Heightmap::HeightOf(ramp16Samples().back(), 65535, 3.0f), "whose heights are the file's, scaled");

    // No source: the procedural field, which the "Terrain" primitive draws, and the positions are the same bits.
    const HeightfieldColliderComponent hills;
    const Heightfield* grid = cache.Get(hills);
    MeshData bakedHills, primitive;
    CHECK_MSG(grid != nullptr && HeightmapTerrainSystem::Bake(*grid, bakedHills), "a collider with no source bakes the procedural field");
    CHECK(TerrainGenerator::GenerateTerrainMesh(hills.width, hills.depth, hills.heightScale, primitive));
    CHECK_MSG(bakedHills.vertices.size() == primitive.vertices.size(), "as many vertices as the Terrain primitive");
    bool samePositions = bakedHills.vertices.size() == primitive.vertices.size();
    for (size_t i = 0; samePositions && i < primitive.vertices.size(); ++i) {
        const glm::vec3 a = bakedHills.vertices[i].pos, b = primitive.vertices[i].pos;
        samePositions = bitsOf(a.x) == bitsOf(b.x) && bitsOf(a.y) == bitsOf(b.y) && bitsOf(a.z) == bitsOf(b.z);
    }
    CHECK_MSG(samePositions, "at the same bits: a Heightmap primitive with no source is the Terrain primitive's surface");
    CHECK_MSG(bakedHills.indices == primitive.indices, "and its triangles");
}

void testAGridOverTheCapIsRefusedWithTheSentenceAndLeavesNothing() {
    static_assert(HeightmapTerrainSystem::kMaxVertices == 1025u * 1025u, "the cap is a 1025 x 1025 map");
    static_assert(HeightmapMeshSettings{}.maxVertices == HeightmapTerrainSystem::kMaxVertices, "and it is the settings' default");

    const Heightfield field = makeField(33, 33, 0.25f, 0.0f);
    MeshData mesh;
    HeightmapTerrainSystem::BakeReport report;
    CHECK_MSG(HeightmapTerrainSystem::Bake(field, mesh, 1089, &report) && mesh.vertices.size() == 1089u, "33 x 33 is 1,089 vertices and fits a cap of 1,089");
    mesh.vertices.assign(3, Vertex{});
    CHECK_MSG(!HeightmapTerrainSystem::Bake(field, mesh, 1088, &report), "and is refused by one vertex fewer");
    CHECK_MSG(mesh.vertices.empty() && mesh.indices.empty(), "with nothing left in the output");
    CHECK_MSG(report.tooLarge && contains(report.why, "33 x 33") && contains(report.why, "1089 vertices") && contains(report.why, "1088") && contains(report.why, "HeightmapMeshSettings"),
              "the sentence names the size, the count, the cap and what raises it: " + report.why);

    // The default cap is the real one: one vertex row over 1025 x 1025 is over it, and it is refused before a vertex is made.
    const Heightfield big = makeField(1026, 1026, 0.0f, 0.0f);
    CHECK_MSG(!HeightmapTerrainSystem::Bake(big, mesh, HeightmapTerrainSystem::kMaxVertices, &report) && report.tooLarge && contains(report.why, "1026 x 1026"), "1026 x 1026 is over the default cap");

    // A grid that is not there is not a grid that is too large.
    CHECK_MSG(!HeightmapTerrainSystem::Bake(Heightfield{}, mesh, 1000, &report) && !report.tooLarge && report.why.empty(), "an invalid grid is refused without the size sentence");
}

void testOwnsIsThePrimitiveAndNothingElse() {
    MeshComponent mesh;
    CHECK_MSG(!HeightmapTerrainSystem::Owns(nullptr), "no mesh component is not one");
    CHECK_MSG(!HeightmapTerrainSystem::Owns(&mesh), "a cube is not");
    mesh.primitiveType = "Terrain";
    CHECK_MSG(!HeightmapTerrainSystem::Owns(&mesh), "nor is the procedural primitive");
    mesh.primitiveType = "heightmap";
    CHECK_MSG(!HeightmapTerrainSystem::Owns(&mesh), "the name is spelled as MeshRegistry spells its own");
    mesh.primitiveType = "Heightmap";
    CHECK_MSG(HeightmapTerrainSystem::Owns(&mesh), "Heightmap is");
}

void testTheScaleWarningIsPureAndSaysWhatTheSolverDoes() {
    CHECK_MSG(HeightmapTerrainSystem::NonUniformScaleWarning(glm::vec3(1.0f)).empty(), "a unit scale is nothing to say");
    CHECK_MSG(HeightmapTerrainSystem::NonUniformScaleWarning(glm::vec3(4.0f, 4.0f, 4.0f)).empty(), "and so is any uniform scale");
    CHECK_MSG(HeightmapTerrainSystem::NonUniformScaleWarning(glm::vec3(2.0f, 2.0f, 2.0001f)).empty(), "to a part in a thousand");
    CHECK_MSG(HeightmapTerrainSystem::NonUniformScaleWarning(glm::vec3(-3.0f, 3.0f, 3.0f)).empty(), "a mirror is not a different scale");
    CHECK_MSG(!HeightmapTerrainSystem::NonUniformScaleWarning(glm::vec3(1.0f, 1.0f, 1.05f)).empty(), "five percent on one axis is a different scale (the tolerance is a part in a thousand, not a tenth)");
    CHECK_MSG(!HeightmapTerrainSystem::NonUniformScaleWarning(glm::vec3(2.0f, 2.0f, 2.01f)).empty(), "and so is half a percent");
    const std::string warning = HeightmapTerrainSystem::NonUniformScaleWarning(glm::vec3(1.0f, 2.0f, 8.0f));
    CHECK_MSG(contains(warning, "(1, 2, 8)") && contains(warning, "largest (8)") && contains(warning, "every axis"), "a scale that differs names itself and the axis the solver uses: " + warning);
    CHECK_MSG(HeightmapTerrainSystem::NonUniformScaleWarning(glm::vec3(0.0f)).empty(), "a zero scale has no largest axis to say");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK_MSG(HeightmapTerrainSystem::NonUniformScaleWarning(glm::vec3(nan, 1.0f, 1.0f)).empty(), "and a NaN is not a warning about scale");
}

void testTheChangeKeyIsWhatTheMeshDependsOn() {
    const fs::path folder = scratchFolder("changekey");
    entt::registry registry;
    const std::string path = writeRaw(folder, "k.r16", 4, 3, [](uint32_t x, uint32_t) { return x * 1000; });
    const uint32_t cap = HeightmapTerrainSystem::kMaxVertices;

    HeightfieldColliderComponent collider = sourcedCollider(path, 4, 3, 2.0f);
    const uint64_t base = HeightmapTerrainSystem::ChangeKey(registry, collider, cap);
    CHECK_MSG(base != 0u, "never zero: zero is what never baked means");
    CHECK_MSG(HeightmapTerrainSystem::ChangeKey(registry, collider, cap) == base, "and it is the same twice");

    HeightfieldColliderComponent other = collider;
    other.thickness = 99.0f;
    other.layer = 7u;
    other.isTrigger = true;
    CHECK_MSG(HeightmapTerrainSystem::ChangeKey(registry, other, cap) == base, "a thickness, a layer and a trigger flag are not in the mesh");
    other = collider;
    other.heightScale = 2.5f;
    CHECK_MSG(HeightmapTerrainSystem::ChangeKey(registry, other, cap) != base, "a height scale is");
    other = collider;
    other.width = 6;
    other.depth = 2;
    CHECK_MSG(HeightmapTerrainSystem::ChangeKey(registry, other, cap) != base, "so is the size a raw file is read at");
    other = collider;
    other.width = 6;
    CHECK_MSG(HeightmapTerrainSystem::ChangeKey(registry, other, cap) != base, "the width of it alone");
    other = collider;
    other.depth = 2;
    CHECK_MSG(HeightmapTerrainSystem::ChangeKey(registry, other, cap) != base, "and the depth of it alone");
    other = collider;
    other.sourcePath = writeRaw(folder, "k2.r16", 4, 3, [](uint32_t x, uint32_t) { return x * 1000; });
    CHECK_MSG(HeightmapTerrainSystem::ChangeKey(registry, other, cap) != base, "so is another file, even with the same numbers in it");
    CHECK_MSG(HeightmapTerrainSystem::ChangeKey(registry, collider, cap - 1) != base, "and the cap");

    // The file's content: a different file at the same path (once reported) is a different key; the same bytes written again are not.
    writeRaw(folder, "k.r16", 4, 3, [](uint32_t x, uint32_t) { return x * 1000; });
    HeightfieldCache::For(registry).Invalidate(path);
    CHECK_MSG(HeightmapTerrainSystem::ChangeKey(registry, collider, cap) == base, "the same bytes again are not a change");
    writeRaw(folder, "k.r16", 4, 3, [](uint32_t x, uint32_t) { return x * 1000 + 1; });
    CHECK_MSG(HeightmapTerrainSystem::ChangeKey(registry, collider, cap) == base, "an edit nobody reported is not seen, as in the solver");
    HeightfieldCache::For(registry).Invalidate(path);
    CHECK_MSG(HeightmapTerrainSystem::ChangeKey(registry, collider, cap) != base, "and one that was reported is");

    // A PNG says its own size: the collider's numbers are not part of its key, so editing them rebakes nothing.
    HeightfieldColliderComponent png = sourcedCollider(kRamp16Png, 3, 3);
    const uint64_t pngKey = HeightmapTerrainSystem::ChangeKey(registry, png, cap);
    png.width = 40;
    png.depth = 40;
    CHECK_MSG(HeightmapTerrainSystem::ChangeKey(registry, png, cap) == pngKey, "a PNG's key ignores the width and depth the picture overrides");

    // Procedural: the size is the collider's.
    HeightfieldColliderComponent hills;
    const uint64_t hillsKey = HeightmapTerrainSystem::ChangeKey(registry, hills, cap);
    hills.width = 65;
    CHECK_MSG(HeightmapTerrainSystem::ChangeKey(registry, hills, cap) != hillsKey, "the procedural field's key follows its width");
    hills.width = HeightfieldColliderComponent{}.width;
    hills.depth = 65;
    CHECK_MSG(HeightmapTerrainSystem::ChangeKey(registry, hills, cap) != hillsKey, "and its depth (a raw file's depth is held by the digest as well: the file stops decoding)");

    std::error_code ignored;
    fs::remove_all(folder, ignored);
}

// What the sync remembers, read without assuming it is there: a stub or a regression that made no state is a failed check and not a null dereference.
size_t syncEntries(const entt::registry& registry) {
    const HeightmapMeshState* state = registry.ctx().find<HeightmapMeshState>();
    return state != nullptr ? state->entries.size() : size_t{9999};
}
bool syncHolds(const entt::registry& registry, entt::entity entity) {
    const HeightmapMeshState* state = registry.ctx().find<HeightmapMeshState>();
    return state != nullptr && state->entries.count(entity) == 1;
}

entt::entity makeHeightmapEntity(entt::registry& registry, const HeightfieldColliderComponent& collider, const glm::vec3& scale = glm::vec3(1.0f)) {
    const entt::entity entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.scale = scale;
    registry.emplace<MeshComponent>(entity).primitiveType = "Heightmap";
    registry.emplace<RenderableComponent>(entity);
    registry.emplace<HeightfieldColliderComponent>(entity, collider);
    return entity;
}

void testTheSyncUploadsOnceReplacesOnAChangeAndSkipsWhatHasNotChanged() {
    entt::registry registry;
    FakeMeshes meshes;
    const entt::entity entity = makeHeightmapEntity(registry, sourcedCollider(kRamp16Png, 0, 0, 2.0f));
    const std::string key = HeightmapTerrainSystem::MeshKey(entity);
    CHECK_MSG(contains(key, "heightmap:"), "the mesh is keyed by the entity");

    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.size() == size_t{1} && meshes.call(0) == "upload " + key + " 48 70", "first sight is one upload of 8 x 6 vertices and 70 triangles: " + meshes.call(0));
    CHECK_EQ(registry.get<RenderableComponent>(entity).meshID, 7u);

    // The renderable is written every frame, not only when the mesh changes: it can be removed and added again.
    registry.get<RenderableComponent>(entity).meshID = 123;
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.size() == size_t{1}, "a frame with nothing changed costs no upload and no replace");
    CHECK_EQ(registry.get<RenderableComponent>(entity).meshID, 7u);

    // A thickness is not in the mesh; a scale is, and a replace keeps the id.
    registry.get<HeightfieldColliderComponent>(entity).thickness = 9.0f;
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.size() == size_t{1}, "a thickness edit does not rebake");
    registry.get<HeightfieldColliderComponent>(entity).heightScale = 3.0f;
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.size() == size_t{2} && meshes.call(1) == "replace 7 48 70", "a scale edit is a replace behind the same id: " + meshes.call(1));
    CHECK_EQ(registry.get<RenderableComponent>(entity).meshID, 7u);
}

void testTheSyncReadsAFileAgainWhenTheWatcherSaysItChanged() {
    const fs::path folder = scratchFolder("syncreload");
    entt::registry registry;
    FakeMeshes meshes;
    const std::string path = writeRaw(folder, "live.r16", 4, 3, [](uint32_t x, uint32_t) { return x * 100; });
    const entt::entity entity = makeHeightmapEntity(registry, sourcedCollider(path, 4, 3));

    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.size() == size_t{1}, "uploaded");

    writeRaw(folder, "live.r16", 4, 3, [](uint32_t x, uint32_t) { return x * 100; });
    HeightfieldCache::For(registry).Invalidate(path);
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.size() == size_t{1}, "the same bytes written again are not a rebake");

    writeRaw(folder, "live.r16", 4, 3, [](uint32_t x, uint32_t) { return x * 100 + 50; });
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.size() == size_t{1}, "an edit nobody reported is not drawn, as it is not collided");
    HeightfieldCache::For(registry).Invalidate(path);
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.size() == size_t{2} && meshes.call(1) == "replace 7 12 12", "a reported edit is a replace: " + meshes.call(1));
    const Heightfield* field = HeightfieldCache::For(registry).Get(registry.get<HeightfieldColliderComponent>(entity));
    CHECK_MSG(field != nullptr && bitsOf(field->heights()[0]) == bitsOf(Heightmap::HeightOf(50, 65535, 1.0f)), "and the grid under it is the new file's");

    std::error_code ignored;
    fs::remove_all(folder, ignored);
}

void testAFileThatIsNotThereDrawsNothingUntilItIs() {
    const fs::path folder = scratchFolder("syncmissing");
    entt::registry registry;
    FakeMeshes meshes;
    const std::string path = (folder / "later.r16").generic_string();
    const entt::entity entity = makeHeightmapEntity(registry, sourcedCollider(path, 4, 3));
    registry.get<RenderableComponent>(entity).localBoundsMin = glm::vec3(-5.0f);
    registry.get<RenderableComponent>(entity).localBoundsMax = glm::vec3(5.0f);

    Log::Clear();
    HeightmapTerrainSystem::Sync(registry, meshes);
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.empty(), "no file, nothing uploaded");
    CHECK_EQ(registry.get<RenderableComponent>(entity).meshID, kNoMeshId);
    const RenderableComponent blank;
    CHECK_MSG(registry.get<RenderableComponent>(entity).localBoundsMin == blank.localBoundsMin && registry.get<RenderableComponent>(entity).localBoundsMax == blank.localBoundsMax,
              "the bounds are what a fresh renderable holds, so nothing is pickable where nothing is drawn");
    CHECK_MSG(loggedCount(Log::Level::Error, "HeightfieldCache", "later.r16") == 1, "the missing file is said once, by the cache, whatever the number of frames");

    writeRaw(folder, "later.r16", 4, 3, [](uint32_t, uint32_t z) { return z * 20000; });
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.empty(), "a file that appears is not seen until the watcher reports it");
    HeightfieldCache::For(registry).Invalidate(path);
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.size() == size_t{1} && meshes.call(0).rfind("upload heightmap:", 0) == 0, "and then it is uploaded");
    CHECK_EQ(registry.get<RenderableComponent>(entity).meshID, 7u);

    std::error_code ignored;
    fs::remove_all(folder, ignored);
}

void testAGridOverTheSettingsCapIsNotDrawnAndSaidOnceAndRaisingItDrawsIt() {
    entt::registry registry;
    FakeMeshes meshes;
    registry.ctx().emplace<HeightmapMeshSettings>().maxVertices = 47;
    const entt::entity entity = makeHeightmapEntity(registry, sourcedCollider(kRamp16Png, 0, 0));

    Log::Clear();
    HeightmapTerrainSystem::Sync(registry, meshes);
    HeightmapTerrainSystem::Sync(registry, meshes);
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.empty() && registry.get<RenderableComponent>(entity).meshID == kNoMeshId, "48 vertices over a cap of 47 are not drawn");
    CHECK_MSG(loggedCount(Log::Level::Error, "HeightmapTerrain", "8 x 6") == 1, "and the sentence is said once, not once a frame");

    registry.ctx().get<HeightmapMeshSettings>().maxVertices = 48;
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.size() == size_t{1} && registry.get<RenderableComponent>(entity).meshID == 7u, "a game that raises the cap on purpose gets the mesh");
}

void testASyncKeepsToTheEntitiesItOwnsAndForgetsTheOnesThatLeave() {
    entt::registry registry;
    FakeMeshes meshes;

    // A world with no heightmap entity allocates nothing and says nothing.
    const entt::entity cube = registry.create();
    registry.emplace<MeshComponent>(cube);
    registry.emplace<RenderableComponent>(cube);
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.empty() && registry.ctx().find<HeightmapMeshState>() == nullptr, "a cube is nobody's business here, and no state is made for it");

    const entt::entity a = makeHeightmapEntity(registry, sourcedCollider(kRamp16Png, 0, 0));
    const entt::entity b = makeHeightmapEntity(registry, sourcedCollider(kRamp16Raw, 8, 6));
    const entt::entity off = makeHeightmapEntity(registry, sourcedCollider(kRamp16Png, 0, 0, 2.0f));
    registry.emplace<InactiveComponent>(off);
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.size() == size_t{2} && registry.get<RenderableComponent>(a).meshID != kNoMeshId && registry.get<RenderableComponent>(b).meshID != kNoMeshId,
              "two entities, two uploads");
    CHECK_MSG(registry.get<RenderableComponent>(off).meshID == 0u && !syncHolds(registry, off), "a switched-off one is not baked and not touched");
    CHECK_MSG(registry.get<RenderableComponent>(cube).meshID == 0u, "and the cube's id is as the resolve left it");
    CHECK_EQ(syncEntries(registry), size_t{2});

    registry.remove<InactiveComponent>(off);
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.size() == size_t{3}, "switching it on bakes it the first frame it is drawn");

    registry.destroy(b);
    registry.get<RenderableComponent>(a).resourceSignature = 99;
    registry.get<MeshComponent>(a).primitiveType = "Cube";
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(syncEntries(registry) == size_t{1} && syncHolds(registry, off),
              "a destroyed entity and one that stopped being a heightmap are forgotten");
    CHECK_MSG(registry.get<RenderableComponent>(a).meshID == kNoMeshId && registry.get<RenderableComponent>(a).resourceSignature == 0u,
              "and the one that lives is handed back to the resolve loop: no terrain mesh, and a signature that makes it resolve again");
    registry.destroy(off);
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(syncEntries(registry) == size_t{0}, "and with none left the state is empty");
}

void testTheLastHeightmapToLeaveIsHandedBackToTheResolveLoopToo() {
    // The sync returns at once when no entity names the primitive any more, and used to forget its state there without handing anything back: an entity that was
    // the world's only terrain and whose MeshComponent was removed (or whose primitive was changed) was left holding the terrain's mesh and drew it until some
    // other upload moved the mesh generation. test_device holds it through the real MeshRegistry; this is the same on the fake.
    entt::registry registry;
    FakeMeshes meshes;
    const entt::entity only = makeHeightmapEntity(registry, sourcedCollider(kRamp16Png, 0, 0));
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(registry.get<RenderableComponent>(only).meshID != kNoMeshId && syncEntries(registry) == size_t{1}, "a terrain is baked");

    registry.get<RenderableComponent>(only).resourceSignature = 99;
    registry.remove<MeshComponent>(only);
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(registry.get<RenderableComponent>(only).meshID == kNoMeshId && registry.get<RenderableComponent>(only).resourceSignature == 0u,
              "the only terrain in the world, once it is not one, is handed back to the resolve loop: no terrain mesh, and a signature that makes it resolve again");
    CHECK_MSG(syncEntries(registry) == size_t{0}, "and its state is forgotten");

    // An entity that a resolve has already moved on to another mesh is not touched.
    const entt::entity moved = makeHeightmapEntity(registry, sourcedCollider(kRamp16Png, 0, 0));
    HeightmapTerrainSystem::Sync(registry, meshes);
    registry.get<RenderableComponent>(moved).meshID = 3;
    registry.get<RenderableComponent>(moved).resourceSignature = 42;
    registry.get<MeshComponent>(moved).primitiveType = "Cube";
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(registry.get<RenderableComponent>(moved).meshID == 3u && registry.get<RenderableComponent>(moved).resourceSignature == 42u,
              "one that already holds another mesh is left as it is");
}

void testAHeightmapWithNoColliderDrawsNothingAndSaysSoOnce() {
    entt::registry registry;
    FakeMeshes meshes;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<MeshComponent>(entity).primitiveType = "Heightmap";
    registry.emplace<RenderableComponent>(entity);

    Log::Clear();
    HeightmapTerrainSystem::Sync(registry, meshes);
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.empty() && registry.get<RenderableComponent>(entity).meshID == kNoMeshId, "nothing to read, nothing drawn");
    CHECK_MSG(loggedCount(Log::Level::Error, "HeightmapTerrain", "no HeightfieldCollider") == 1, "said once");
}

void testANonUniformScaleIsSaidOncePerEntityAndStillDrawn() {
    entt::registry registry;
    FakeMeshes meshes;
    makeHeightmapEntity(registry, sourcedCollider(kRamp16Png, 0, 0), glm::vec3(1.0f, 2.0f, 8.0f));
    makeHeightmapEntity(registry, sourcedCollider(kRamp16Png, 0, 0), glm::vec3(3.0f));

    Log::Clear();
    HeightmapTerrainSystem::Sync(registry, meshes);
    HeightmapTerrainSystem::Sync(registry, meshes);
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(loggedCount(Log::Level::Warning, "HeightmapTerrain", "largest (8)") == 1, "one warning, for the one entity, once");
    CHECK_MSG(meshes.calls.size() == size_t{2}, "and the terrain is drawn: the warning is advice, the solver's choice stays documented");
}

// ---- Step 5: what the editor decides, held without a window ----------------------------------------------------------------------------------------------

void testASquareRawFileSaysItsSideAndNothingElseDoes() {
    CHECK_EQ(Heightmap::InferSquareSide(2ull * 2 * 2), 2u);
    CHECK_EQ(Heightmap::InferSquareSide(2ull * 5 * 5), 5u);
    CHECK_EQ(Heightmap::InferSquareSide(2ull * 1025 * 1025), 1025u);
    CHECK_EQ(Heightmap::InferSquareSide(2ull * 2049 * 2049), 2049u);
    CHECK_MSG(Heightmap::InferSquareSide(2ull * 8192 * 8192) == 8192u, "the largest square the cell cap allows (2^26 cells)");

    CHECK_MSG(Heightmap::InferSquareSide(0) == 0u && Heightmap::InferSquareSide(1) == 0u && Heightmap::InferSquareSide(2) == 0u, "no file, and a file of one sample, hold no square");
    CHECK_MSG(Heightmap::InferSquareSide(2ull * 3 * 4) == 0u && Heightmap::InferSquareSide(2ull * 4 * 3) == 0u, "a rectangle holds none: its sides are the author's to say");
    CHECK_MSG(Heightmap::InferSquareSide(2ull * 5 * 5 + 1) == 0u && Heightmap::InferSquareSide(2ull * 5 * 5 - 1) == 0u, "one byte too many or too few is not a square");
    CHECK_MSG(Heightmap::InferSquareSide(2ull * 8193 * 8193) == 0u, "a square over the cell cap is refused (8193 x 8193 is 67,125,249 cells, the cap is 67,108,864)");
    CHECK_MSG(Heightmap::InferSquareSide(2ull * 32769 * 32769) == 0u, "and one over the side cap");
    CHECK_MSG(Heightmap::InferSquareSide(~0ull) == 0u && Heightmap::InferSquareSide(~0ull - 1) == 0u && Heightmap::InferSquareSide(1ull << 63) == 0u, "a length near the top of the range does not overflow into one");
    CHECK_MSG(Heightmap::InferSquareSide(2ull * (65535ull * 65535ull)) == 0u, "a large perfect square is still over the caps");
}

void testADroppedFileIsAdoptedByItsExtensionAndARawOnesSizeIsInferred() {
    HeightfieldColliderComponent collider;
    collider.width = 17;
    collider.depth = 9;

    // A PNG says its own size: the numbers beside it are left alone.
    auto png = HeightmapTerrainSystem::AdoptSource(collider, "assets/heightmaps/ridge.png", 12345);
    CHECK_MSG(png.accepted && !png.inferred && collider.sourcePath == "assets/heightmaps/ridge.png" && collider.width == 17u && collider.depth == 9u, "a PNG is taken as it is");
    CHECK_MSG(png.note.find("its own size") != std::string::npos, "and the note says why Width and Depth are not read");

    // A raw square: the size comes from its length, now, at author time.
    auto raw = HeightmapTerrainSystem::AdoptSource(collider, "assets/heightmaps/ridge.r16", 2ull * 129 * 129);
    CHECK_MSG(raw.accepted && raw.inferred && collider.sourcePath == "assets/heightmaps/ridge.r16", "a raw file is taken");
    CHECK_MSG(collider.width == 129u && collider.depth == 129u, "with the size its length says");
    CHECK_MSG(raw.note.find("129 x 129") != std::string::npos, "and the note names it");

    // A raw rectangle, or a length the editor could not read: taken, the numbers are the author's.
    collider.width = 40;
    collider.depth = 30;
    auto rect = HeightmapTerrainSystem::AdoptSource(collider, "assets/h/rect.RAW", 2ull * 40 * 30);
    CHECK_MSG(rect.accepted && !rect.inferred && collider.width == 40u && collider.depth == 30u && collider.sourcePath == "assets/h/rect.RAW", "a raw file that is not a square keeps the size set (and the extension's case does not matter)");
    CHECK_MSG(rect.note.find("2400") != std::string::npos, "and the note gives its length (2400 bytes) so that the author can see what to type");
    auto unread = HeightmapTerrainSystem::AdoptSource(collider, "assets/h/unread.r16", 0);
    CHECK_MSG(unread.accepted && !unread.inferred && collider.width == 40u && collider.depth == 30u, "a length that could not be read infers nothing");

    // What is not a heightmap is refused, and leaves the collider as it was.
    const std::string before = collider.sourcePath;
    for (const char* refused : {"assets/textures/rock.jpg", "assets/models/x.glb", "assets/h/noextension", "assets/h/ridge.png.bak", ""}) {
        auto no = HeightmapTerrainSystem::AdoptSource(collider, refused, 2ull * 129 * 129);
        CHECK_MSG(!no.accepted && !no.inferred && collider.sourcePath == before && collider.width == 40u && collider.depth == 30u && !no.note.empty(),
                  std::string("refused with a sentence and the collider untouched: '") + refused + "'");
    }
}

void testTheInspectorsSummaryReadsThroughTheSharedCache() {
    entt::registry registry;

    HeightfieldColliderComponent hills;
    hills.width = 12;
    hills.depth = 7;
    auto procedural = HeightmapTerrainSystem::Summarize(registry, hills);
    CHECK_MSG(procedural.state == HeightmapTerrainSystem::SourceSummary::State::Procedural && procedural.width == 12u && procedural.depth == 7u && procedural.contentHash == 0u,
              "no source: the procedural field, at the collider's size, with no hash");
    CHECK_MSG(procedural.text().find("12 x 7") != std::string::npos, "and it says its size");

    auto png = HeightmapTerrainSystem::Summarize(registry, sourcedCollider(kRamp16Png, 99, 99));
    CHECK_MSG(png.state == HeightmapTerrainSystem::SourceSummary::State::Decoded && png.width == 8u && png.depth == 6u, "a PNG: its own size, whatever the collider says");
    CHECK_MSG(png.contentHash == kRamp16Hash, "and the hash the state hash folds for it");
    char expected[64];
    std::snprintf(expected, sizeof(expected), "8 x 6 samples, content hash %016llx", static_cast<unsigned long long>(kRamp16Hash));
    CHECK_MSG(png.text() == expected, "in words: " + png.text());

    auto raw = HeightmapTerrainSystem::Summarize(registry, sourcedCollider(kRamp16Raw, 8, 6));
    CHECK_MSG(raw.state == HeightmapTerrainSystem::SourceSummary::State::Decoded && raw.width == 8u && raw.depth == 6u && raw.contentHash == kRamp16Hash, "the raw twin of the same ramp: the same grid and the same hash");

    Log::Clear();
    auto wrongSize = HeightmapTerrainSystem::Summarize(registry, sourcedCollider(kRamp16Raw, 9, 6));
    CHECK_MSG(wrongSize.state == HeightmapTerrainSystem::SourceSummary::State::Failed && wrongSize.contentHash == 0u, "a raw file read at the wrong size is a failure");
    CHECK_MSG(wrongSize.text().find("could not be read") != std::string::npos && wrongSize.text().find("Console") != std::string::npos, "that points at the log: " + wrongSize.text());
    auto missing = HeightmapTerrainSystem::Summarize(registry, sourcedCollider("tests/fixtures/heightmap/nothing_here.png", 0, 0));
    CHECK_MSG(missing.state == HeightmapTerrainSystem::SourceSummary::State::Failed, "and so is a file that is not there");
    HeightmapTerrainSystem::Summarize(registry, sourcedCollider("tests/fixtures/heightmap/nothing_here.png", 0, 0));
    CHECK_MSG(loggedCount(Log::Level::Error, "HeightfieldCache", "nothing_here.png") == 1, "and asking every frame does not say it every frame (the cache's one line)");

    // The review pass: the summary needs the picture's size and hash and never a grid, and it is asked on every frame the inspector is drawn, so it must not be one of the
    // things that fills the grid cache (nothing trims it in edit mode).
    HeightfieldCache& cache = HeightfieldCache::For(registry);
    CHECK_MSG(cache.FieldCount() == 0 && cache.FieldBuilds() == 0, "no summary built or kept a grid");
    CHECK_EQ(cache.ImageDecodes(), size_t{4});   // the PNG, the raw twin, the raw file at the wrong size and the one that is not there
    const size_t decodes = cache.ImageDecodes();
    for (int frame = 0; frame < 50; ++frame) {
        HeightmapTerrainSystem::Summarize(registry, sourcedCollider(kRamp16Png, 0, 0, 1.0f + static_cast<float>(frame)));
    }
    CHECK_MSG(cache.FieldCount() == 0 && cache.FieldBuilds() == 0 && cache.ImageDecodes() == decodes, "fifty frames of a dragged scale: no grid, and the file is not read again");
    HeightfieldColliderComponent notANumber = sourcedCollider(kRamp16Png, 0, 0, std::numeric_limits<float>::quiet_NaN());
    Log::Clear();
    auto refused = HeightmapTerrainSystem::Summarize(registry, notANumber);
    HeightmapTerrainSystem::Summarize(registry, notANumber);
    CHECK_MSG(refused.state == HeightmapTerrainSystem::SourceSummary::State::Failed && refused.contentHash == 0u, "a scale that is not a number is a failure, as the solver reads it");
    CHECK_MSG(loggedCount(Log::Level::Error, "HeightfieldCache", "Height Scale is not a finite number") == 1, "said once, with the cache's own sentence, whoever asked first");
}

// The edit-mode frame (the review pass). The mesh sync and the inspector's summary are what runs every frame while a Height Scale slider is dragged, and in edit mode nothing
// else touches the cache: the solver's step is not running and the debug view is off. Each distinct scale is a distinct grid, so a reader that kept what it read grew the
// cache by one grid a frame without a bound (a 513 x 513 map: 300 frames of drag, 301 MB; a 1025 x 1025 one, 1.2 GB).
void testEditModeReadersNeverGrowTheGridCache() {
    const fs::path folder = scratchFolder("editmode");
    const std::string path = writeRaw(folder, "drag.r16", 96, 96, [](uint32_t x, uint32_t z) { return (x * 700 + z * 300) & 0xFFFF; });
    entt::registry registry;
    FakeMeshes meshes;
    const entt::entity entity = makeHeightmapEntity(registry, sourcedCollider(path, 96, 96));
    HeightfieldCache& cache = HeightfieldCache::For(registry);

    size_t mostGrids = 0;
    for (int frame = 0; frame < 200; ++frame) {
        auto& collider = registry.get<HeightfieldColliderComponent>(entity);
        collider.heightScale = 1.0f + 0.01f * static_cast<float>(frame);
        HeightmapTerrainSystem::Sync(registry, meshes);
        HeightmapTerrainSystem::Summarize(registry, collider);
        mostGrids = std::max(mostGrids, cache.FieldCount());
    }
    CHECK_MSG(meshes.calls.size() == size_t{200}, "every frame of the drag was drawn: one upload and a hundred and ninety-nine replaces");
    CHECK_MSG(mostGrids < HeightfieldCache::kMaxFields && cache.FieldBytes() <= HeightfieldCache::kMaxFieldBytes,
              "and 200 frames of drag with no solver step left " + std::to_string(cache.FieldCount()) + " grids in the cache (" + std::to_string(cache.FieldBytes()) + " bytes)");
    CHECK_MSG(cache.ImageDecodes() == 1, "from one read of the file");

    // The last frame's mesh is the grid the solver would stand on, whatever route made it.
    const auto& last = registry.get<HeightfieldColliderComponent>(entity);
    entt::registry solverSide;
    const Heightfield* solverGrid = HeightfieldCache::For(solverSide).Get(last);
    CHECK_MSG(solverGrid != nullptr && solverGrid->width() == 96u, "the grid the solver makes for the same collider");

    std::error_code ignored;
    fs::remove_all(folder, ignored);
}

// What Read is: the grid the collider describes, from the cache when the solver has it and made on the spot and kept nowhere when it does not.
void testReadGivesTheSolversGridAndKeepsNone() {
    entt::registry registry;
    HeightfieldCache& cache = HeightfieldCache::For(registry);
    const HeightfieldColliderComponent collider = sourcedCollider(kRamp16Png, 0, 0, 2.5f, 1.5f);

    const Heightfield* read = cache.Read(collider);
    CHECK_MSG(read != nullptr && read->valid() && read->width() == 8u && read->depth() == 6u && read->thickness() == 1.5f, "a grid nobody holds is made: the picture's size, the collider's thickness");
    CHECK_MSG(cache.FieldCount() == 0 && cache.FieldBytes() == 0 && cache.FieldBuilds() == 1, "and kept nowhere");
    if (read == nullptr) return;
    const std::vector<float> readHeights = read->heights();
    CHECK_MSG(gridIsTheConversionOf(*read, ramp16Samples(), 65535, 2.5f), "whose heights are the conversion of the file's samples, every bit");

    const Heightfield* held = cache.Get(collider);
    CHECK_MSG(held != nullptr && held->heights() == readHeights && held->width() == 8u && held->thickness() == 1.5f, "the grid the solver then makes is the same array, bit for bit");
    CHECK_MSG(cache.FieldCount() == 1 && cache.FieldBuilds() == 2, "and it is the one that is kept");
    CHECK_MSG(cache.Read(collider) == held && cache.FieldBuilds() == 2, "a grid that is held is handed back as it is, not made again");

    // Another scale is made again and replaces what the last Read made; the held grid is untouched.
    HeightfieldColliderComponent taller = collider;
    taller.heightScale = 7.0f;
    const Heightfield* other = cache.Read(taller);
    CHECK_MSG(other != nullptr && other != held && gridIsTheConversionOf(*other, ramp16Samples(), 65535, 7.0f) && cache.FieldCount() == 1 && cache.FieldBuilds() == 3,
              "another scale is made on the spot too, and still nothing is kept");
    CHECK_MSG(held->heights() == readHeights, "the held grid did not move");

    // The refusals are the cache's: a file that is not there is said once and is no grid, and so is a number that is not one.
    Log::Clear();
    const HeightfieldColliderComponent missing = sourcedCollider("tests/fixtures/heightmap/nothing_here_either.png", 0, 0);
    CHECK_MSG(cache.Read(missing) == nullptr && cache.Read(missing) == nullptr, "a file that is not there is no grid, however it is asked");
    CHECK_MSG(loggedCount(Log::Level::Error, "HeightfieldCache", "nothing_here_either.png") == 1, "and is said once");
    HeightfieldColliderComponent notANumber = collider;
    notANumber.thickness = std::numeric_limits<float>::infinity();
    CHECK_MSG(cache.Read(notANumber) == nullptr && cache.FieldBuilds() == 3, "an infinite thickness is refused before anything is made");
    CHECK_MSG(cache.Read(HeightfieldColliderComponent{}) != nullptr && cache.FieldCount() == 1, "the procedural terrain is read the same way, and kept as little");
}

// The working set (the review pass). Trim used to drop EVERY grid once there were thirty-two of them or more than 128 MiB of heights, and the next step rebuilt every one it
// asked for: eight distinct 2049 x 2049 terrains (a tiled world; 128.1 MiB) rebuilt all eight on every step, and a single map past 5,792 x 5,792 (the caps allow 8,192) one on
// every step, about 160 ms a grid on this box. Now what the step before asked for stays, whatever the budget says, and the budget is a ceiling for what nobody asks for.
void testTheGridsTheLastStepAskedForStayWhateverTheCountAndTheBytes() {
    const fs::path folder = scratchFolder("workingset");

    // Forty tiny terrains (more than the count of thirty-two), all asked for every step.
    entt::registry crowd;
    HeightfieldCache& many = HeightfieldCache::For(crowd);
    for (int step = 0; step < 5; ++step) {
        many.Trim();
        for (int i = 0; i < 40; ++i) {
            HeightfieldColliderComponent hills;
            hills.width = 4;
            hills.depth = 4;
            hills.heightScale = 1.0f + static_cast<float>(i);
            CHECK(many.Get(hills) != nullptr);
        }
    }
    CHECK_MSG(many.FieldCount() == 40 && many.FieldBuilds() == 40, "forty grids asked for on five steps are made once: " + std::to_string(many.FieldBuilds()) + " were");

    // When the throng stops being asked for, it goes, down to what the last step asked for, and then nothing more is dropped under the cap.
    many.Trim();
    for (int i = 0; i < 3; ++i) {
        HeightfieldColliderComponent hills;
        hills.width = 4;
        hills.depth = 4;
        hills.heightScale = 1.0f + static_cast<float>(i);
        CHECK(many.Get(hills) != nullptr);
    }
    CHECK_MSG(many.FieldCount() == 40, "the step that asked for three still holds all forty: they were asked for the step before");
    many.Trim();
    CHECK_MSG(many.FieldCount() == 3, "and the next step drops the thirty-seven that went unasked");
    many.Trim();
    many.Trim();
    CHECK_MSG(many.FieldCount() == 3 && many.FieldBuilds() == 40, "three are under the cap and stay, however long they go unasked, and none was made again");

    // Eight 2049 x 2049 terrains over one file: 128.1 MiB, past the byte budget, and every one of them asked for on every step.
    const std::string big = writeRaw(folder, "big.r16", 2049, 2049, [](uint32_t x, uint32_t z) { return (x * 31 + z * 17) & 0xFFFF; });
    entt::registry tiled;
    HeightfieldCache& cache = HeightfieldCache::For(tiled);
    for (int step = 0; step < 4; ++step) {
        cache.Trim();
        for (int i = 0; i < 8; ++i) CHECK(cache.Get(sourcedCollider(big, 2049, 2049, 1.0f + static_cast<float>(i))) != nullptr);
    }
    CHECK_MSG(cache.FieldBytes() > HeightfieldCache::kMaxFieldBytes, "the eight are past the byte budget");
    CHECK_MSG(cache.FieldCount() == 8 && cache.FieldBuilds() == 8 && cache.ImageDecodes() == 1,
              "and are made once, not on every step: " + std::to_string(cache.FieldBuilds()) + " grids were made in four steps");

    // A slider still cannot grow the cache past what a step asks for and the cap: a new scale every step, for a hundred steps.
    entt::registry sliding;
    HeightfieldCache& slider = HeightfieldCache::For(sliding);
    size_t most = 0;
    for (int step = 0; step < 100; ++step) {
        slider.Trim();
        HeightfieldColliderComponent hills;
        hills.width = 4;
        hills.depth = 4;
        hills.heightScale = 1.0f + 0.01f * static_cast<float>(step);
        CHECK(slider.Get(hills) != nullptr);
        most = std::max(most, slider.FieldCount());
    }
    CHECK_MSG(most <= HeightfieldCache::kMaxFields, "a slider's new scale every step never holds more than the cap: " + std::to_string(most));

    std::error_code ignored;
    fs::remove_all(folder, ignored);
}

// ---- The inspector's Source row, through a headless ImGui frame ----------------------------------------------------------------------------------------
//
// A frame of the real InspectorPanel over a heightfield collider, with no window and no device (the arrangement of test_skeletal's S18 cases): what can be read from
// outside the panel is what it drew, so the checks are that each state the row has makes more picture than the one without it, and that a frame in which nobody
// touched anything leaves every number of the collider and the entity as it was. A click on its buttons and a drop on its row need a pointer on a real window
// (docs/planning/2026-12-21-s25-local-handoff.md).

struct HeadlessInspectorContext {
    HeadlessInspectorContext() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 4000.0f);   // tall, so that no section of one entity is scrolled out of the picture
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
    }
    ~HeadlessInspectorContext() { ImGui::DestroyContext(); }
    HeadlessInspectorContext(const HeadlessInspectorContext&) = delete;
    HeadlessInspectorContext& operator=(const HeadlessInspectorContext&) = delete;
};

// The vertices of the third frame of the inspector over `selected` (the first frames of a window are sized and hidden).
size_t inspectorPicture(InspectorPanel& panel, entt::registry& registry, entt::entity selected) {
    size_t vertices = 0;
    for (int frame = 0; frame < 3; ++frame) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(700.0f, 3900.0f));
        panel.OnImGuiRender(registry, selected);
        ImGui::Render();
        const ImDrawData* data = ImGui::GetDrawData();
        vertices = 0;
        for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) vertices += static_cast<size_t>(data->CmdLists[list]->VtxBuffer.Size);
    }
    return vertices;
}

void testTheInspectorsSourceRowDrawsWhatEachStateNeedsAndAFrameChangesNothing() {
    HeadlessInspectorContext context;
    InspectorPanel panel;
    entt::registry registry;

    const fs::path folder = fs::temp_directory_path() / "supersonic_test_heightmap_inspector";
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    fs::create_directories(folder, ignored);
    // A raw 5 x 5 file: the row offers its size when the collider says another.
    std::vector<uint16_t> samples;
    for (int i = 0; i < 25; ++i) samples.push_back(static_cast<uint16_t>(i * 1000));
    const fs::path raw = folder / "five.r16";
    CHECK_MSG(heightmapfiles::writeBytes(raw, heightmapfiles::rawBytes16(samples)), "the raw file is written");

    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, "Ground");
    registry.emplace<TransformComponent>(entity);
    registry.emplace<MeshComponent>(entity).primitiveType = "Heightmap";
    registry.emplace<RenderableComponent>(entity);
    auto& collider = registry.emplace<HeightfieldColliderComponent>(entity);

    const size_t procedural = inspectorPicture(panel, registry, entity);
    CHECK_MSG(procedural > 0, "the inspector drew the entity");

    // A PNG: the decoded line, and Width and Depth are the file's own.
    collider.sourcePath = kRamp16Png;
    const size_t png = inspectorPicture(panel, registry, entity);
    CHECK_MSG(png > procedural, "a source that decoded draws its Decoded line (" + std::to_string(png) + " vertices against " + std::to_string(procedural) + ")");

    // A file that is not there: the failure line, in red, which points at the log.
    collider.sourcePath = (folder / "nowhere.png").generic_string();
    const size_t failed = inspectorPicture(panel, registry, entity);
    CHECK_MSG(failed != png, "a source that cannot be read draws something other than a decoded one (" + std::to_string(failed) + " against " + std::to_string(png) + ")");

    // A raw file at a size its length does not say: the button that sets it.
    collider.sourcePath = raw.generic_string();
    collider.width = 5;
    collider.depth = 5;
    const size_t rawRight = inspectorPicture(panel, registry, entity);
    collider.width = 9;
    collider.depth = 3;
    const size_t rawWrong = inspectorPicture(panel, registry, entity);
    CHECK_MSG(rawWrong > rawRight, "a raw file whose length is a square other than the Width and Depth set draws the button that sets it (" + std::to_string(rawWrong) + " against " + std::to_string(rawRight) + ")");

    // A mesh that is not the heightmap, over a file: the warning and its button.
    collider.sourcePath = kRamp16Png;
    registry.get<MeshComponent>(entity).primitiveType = "Cube";
    const size_t otherMesh = inspectorPicture(panel, registry, entity);
    registry.get<MeshComponent>(entity).primitiveType = "Heightmap";
    const size_t heightmapMesh = inspectorPicture(panel, registry, entity);
    CHECK_MSG(otherMesh > heightmapMesh, "a mesh that does not draw the file says so (" + std::to_string(otherMesh) + " against " + std::to_string(heightmapMesh) + ")");

    // A scale that is not the same on every axis: the warning, and not for a uniform one.
    registry.get<TransformComponent>(entity).scale = glm::vec3(1.0f, 2.0f, 8.0f);
    const size_t skewed = inspectorPicture(panel, registry, entity);
    registry.get<TransformComponent>(entity).scale = glm::vec3(3.0f);
    const size_t uniform = inspectorPicture(panel, registry, entity);
    CHECK_MSG(skewed > uniform, "a non-uniform scale draws the solver's warning and a uniform one does not (" + std::to_string(skewed) + " against " + std::to_string(uniform) + ")");

    // Frames in which nobody touched anything change no number: not the source, not the size, not the scale, not a bit of the entity.
    collider.sourcePath = raw.generic_string();
    collider.width = 9;
    collider.depth = 3;
    collider.heightScale = 7.25f;
    collider.thickness = 1.5f;
    const HeightfieldColliderComponent before = collider;
    const glm::vec3 scaleBefore = registry.get<TransformComponent>(entity).scale;
    inspectorPicture(panel, registry, entity);
    inspectorPicture(panel, registry, entity);
    const auto& after = registry.get<HeightfieldColliderComponent>(entity);
    CHECK_MSG(after.sourcePath == before.sourcePath && after.width == before.width && after.depth == before.depth && after.isTrigger == before.isTrigger &&
                  std::memcmp(&after.heightScale, &before.heightScale, sizeof(float)) == 0 && std::memcmp(&after.thickness, &before.thickness, sizeof(float)) == 0,
              "a frame nobody touched leaves the collider as it was, to the bit (the row offers 5 x 5 and applies nothing until it is clicked)");
    CHECK_MSG(registry.get<TransformComponent>(entity).scale == scaleBefore && registry.get<MeshComponent>(entity).primitiveType == "Heightmap",
              "and the entity's scale and mesh");

    fs::remove_all(folder, ignored);
}

// ---- What the mutation pass found nothing in the suite to say (docs/planning/2026-12-21-s25-mutants/README.md) ----------------------------------------------------

// M33: every terrain has a mesh of its own. The scale-warning case uploads two terrains of one picture, which a shared key would turn into an upload and a replace of the
// first one's mesh: the same number of calls, and two entities drawing one mesh.
void testTwoTerrainsHaveTwoMeshesAndAnEditToOneReplacesOnlyItsOwn() {
    entt::registry registry;
    FakeMeshes meshes;
    const entt::entity first = makeHeightmapEntity(registry, sourcedCollider(kRamp16Png, 0, 0, 2.0f));
    const entt::entity second = makeHeightmapEntity(registry, sourcedCollider(kRamp16Png, 0, 0, 5.0f));
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(HeightmapTerrainSystem::MeshKey(first) != HeightmapTerrainSystem::MeshKey(second), "two entities, two keys");
    CHECK_MSG(meshes.calls.size() == size_t{2} && meshes.call(0).rfind("upload ", 0) == 0 && meshes.call(1).rfind("upload ", 0) == 0,
              "two uploads (a shared key would make the second a replace of the first's mesh): " + meshes.call(0) + " / " + meshes.call(1));
    const uint32_t firstId = registry.get<RenderableComponent>(first).meshID;
    const uint32_t secondId = registry.get<RenderableComponent>(second).meshID;
    CHECK_MSG(firstId != secondId && firstId != kNoMeshId && secondId != kNoMeshId, "and two ids");
    registry.get<HeightfieldColliderComponent>(second).heightScale = 6.0f;
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.size() == size_t{3} && meshes.call(2).rfind("replace " + std::to_string(secondId) + " ", 0) == 0, "an edit to the second replaces the second's mesh: " + meshes.call(2));
    CHECK_MSG(registry.get<RenderableComponent>(first).meshID == firstId, "and the first keeps its own");
}

// M41: a terrain that drew and is then refused (here, a cap lowered under it) stops drawing the mesh it had: the id is the invalid one, not the last good one.
void testATerrainThatDrewAndIsThenRefusedDrawsNothingAtAll() {
    entt::registry registry;
    FakeMeshes meshes;
    const entt::entity entity = makeHeightmapEntity(registry, sourcedCollider(kRamp16Png, 0, 0));
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_EQ(registry.get<RenderableComponent>(entity).meshID, 7u);
    registry.get<RenderableComponent>(entity).localBoundsMin = glm::vec3(-3.0f);
    registry.get<RenderableComponent>(entity).localBoundsMax = glm::vec3(3.0f);

    registry.ctx().emplace<HeightmapMeshSettings>().maxVertices = 10;
    Log::Clear();
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(registry.get<RenderableComponent>(entity).meshID == kNoMeshId, "a refused terrain draws nothing: the mesh it had before is not handed to the draw loop again");
    const RenderableComponent blank;
    CHECK_MSG(registry.get<RenderableComponent>(entity).localBoundsMin == blank.localBoundsMin, "and its bounds are a fresh renderable's");
    CHECK_MSG(meshes.calls.size() == size_t{1}, "nothing was uploaded or replaced for it (the old mesh stays in its slot, which the registry never recycles)");
    CHECK_MSG(loggedCount(Log::Level::Error, "HeightmapTerrain", "8 x 6") == 1, "and the refusal is said");

    registry.ctx().get<HeightmapMeshSettings>().maxVertices = 48;
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.size() == size_t{2} && meshes.call(1).rfind("replace 7 ", 0) == 0 && registry.get<RenderableComponent>(entity).meshID == 7u,
              "and allowed again it is drawn again, in the slot it had: " + meshes.call(1));
}

// M44: "a terrain with nothing to read" is said once per time it happens, not once ever: a collider that came and went says it again.
void testAMissingColliderIsSaidAgainWhenItGoesMissingAgain() {
    entt::registry registry;
    FakeMeshes meshes;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<MeshComponent>(entity).primitiveType = "Heightmap";
    registry.emplace<RenderableComponent>(entity);

    Log::Clear();
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(loggedCount(Log::Level::Error, "HeightmapTerrain", "no HeightfieldCollider") == 1, "said once");
    registry.emplace<HeightfieldColliderComponent>(entity, sourcedCollider(kRamp16Png, 0, 0));
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(meshes.calls.size() == size_t{1} && registry.get<RenderableComponent>(entity).meshID == 7u, "the collider arrives and the terrain is drawn");
    registry.remove<HeightfieldColliderComponent>(entity);
    HeightmapTerrainSystem::Sync(registry, meshes);
    HeightmapTerrainSystem::Sync(registry, meshes);
    CHECK_MSG(loggedCount(Log::Level::Error, "HeightmapTerrain", "no HeightfieldCollider") == 2, "and when it goes again that is said, once more and only once more");
    CHECK_MSG(registry.get<RenderableComponent>(entity).meshID == kNoMeshId, "with nothing drawn");
}

// M53 and M54: what the state hash and the key read of a collider's source, asked directly. The two flags are not redundant to a caller, and a file that did not
// decode must not read as one that did with a content hash of zero.
void testTheDigestSaysWhetherAFileIsNamedAndWhetherItDecoded() {
    const fs::path folder = scratchFolder("digest");
    const std::string good = writeRaw(folder, "good.r16", 4, 4, [](uint32_t x, uint32_t z) { return x * 900 + z * 31; });
    entt::registry registry;

    HeightfieldColliderComponent procedural;
    const HeightfieldCache::SourceDigest none = HeightfieldCache::DigestOf(registry, procedural);
    CHECK_MSG(!none.sourced && !none.ok && none.contentHash == 0, "no source: nothing named, nothing decoded, no hash");

    const HeightfieldCache::SourceDigest decoded = HeightfieldCache::DigestOf(registry, sourcedCollider(good, 4, 4));
    HeightmapImage image;
    std::string error;
    CHECK_MSG(Heightmap::Load(good, 4, 4, image, error), error);
    CHECK_MSG(decoded.sourced && decoded.ok && decoded.contentHash == image.contentHash && decoded.contentHash != 0, "a file that decoded: named, ok, and its content hash");
    CHECK_MSG(decoded.width == 4u && decoded.depth == 4u, "and the size it decoded to");
    const HeightfieldCache::SourceDigest ownSize = HeightfieldCache::DigestOf(registry, sourcedCollider(kRamp16Png, 99, 7));
    CHECK_MSG(ownSize.ok && ownSize.width == 8u && ownSize.depth == 6u, "a PNG says its own size, whatever the collider carries");

    const HeightfieldCache::SourceDigest missing = HeightfieldCache::DigestOf(registry, sourcedCollider((folder / "gone.r16").generic_string(), 4, 4));
    CHECK_MSG(missing.sourced && !missing.ok && missing.contentHash == 0 && missing.width == 0 && missing.depth == 0, "a file that did not: named, not ok, no hash and no size");
    const HeightfieldCache::SourceDigest wrongSize = HeightfieldCache::DigestOf(registry, sourcedCollider(good, 5, 5));
    CHECK_MSG(wrongSize.sourced && !wrongSize.ok && wrongSize.contentHash == 0, "and a raw file read at the wrong size is the same failure");

    std::error_code ignored;
    fs::remove_all(folder, ignored);
}

// M55: the cap on pictures is "more than eight", so exactly eight are kept however long they have gone unasked.
void testExactlyTheCapOfPicturesIsKeptWhateverTheirAge() {
    const fs::path folder = scratchFolder("trimcap");
    entt::registry registry;
    HeightfieldCache& cache = HeightfieldCache::For(registry);
    cache.Trim();
    for (size_t i = 0; i < HeightfieldCache::kMaxImages; ++i) {
        const std::string path = writeRaw(folder, ("c" + std::to_string(i) + ".r16").c_str(), 3, 3, [i](uint32_t x, uint32_t z) { return x * 10 + z + static_cast<uint32_t>(i); });
        CHECK(cache.Get(sourcedCollider(path, 3, 3)) != nullptr);
    }
    CHECK_EQ(cache.ImageCount(), HeightfieldCache::kMaxImages);
    for (int i = 0; i < 4; ++i) cache.Trim();
    CHECK_MSG(cache.ImageCount() == HeightfieldCache::kMaxImages, "eight pictures are the cap and not over it: none goes, however many steps asked for none of them");

    const std::string ninth = writeRaw(folder, "ninth.r16", 3, 3, [](uint32_t x, uint32_t z) { return x * 10 + z + 77; });
    CHECK(cache.Get(sourcedCollider(ninth, 3, 3)) != nullptr);
    cache.Trim();
    cache.Trim();
    CHECK_MSG(cache.ImageCount() == 1, "a ninth is over it, and then only the last step's stay");

    std::error_code ignored;
    fs::remove_all(folder, ignored);
}

// S11 and S31 of the statement sweep. A decoder that fails leaves nothing behind in the picture it was handed, even one that held a good picture; and the baked mesh has
// tangents that follow its texture coordinates (a normal-mapped material on a terrain reads them).
void testAFailedDecodeEmptiesThePictureItWasHandedWhateverItHeld() {
    const std::vector<uint16_t> samples = {5, 500, 50000, 65535, 0, 7};
    const std::vector<uint8_t> raw = heightmapfiles::rawBytes16(samples);
    HeightmapImage image;
    std::string error;
    CHECK_MSG(Heightmap::DecodeRaw16(raw.data(), raw.size(), 3, 2, image, error), error);
    CHECK(image.valid());
    CHECK_MSG(!Heightmap::DecodeRaw16(raw.data(), raw.size(), 4, 2, image, error), "the same bytes at another size are refused");
    CHECK_MSG(!image.valid() && image.samples.empty() && image.contentHash == 0, "and the picture that held the good decode is empty, not left as it was");

    CHECK_MSG(Heightmap::DecodeRaw16(raw.data(), raw.size(), 3, 2, image, error), error);
    CHECK_MSG(!Heightmap::DecodeRaw16(raw.data(), raw.size(), 1, 6, image, error) && !image.valid(), "a width under two is refused by the size check, and empties it too");

    const std::vector<uint8_t> png = heightmapfiles::grayPng(3, 2, 16, samples);
    CHECK_MSG(Heightmap::DecodePng(png.data(), png.size(), image, error), error);
    CHECK(image.valid());
    const std::vector<uint8_t> notPng = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    CHECK_MSG(!Heightmap::DecodePng(notPng.data(), notPng.size(), image, error) && !image.valid() && image.samples.empty(), "a refused PNG empties the picture it was handed");
}

void testTheBakedTangentsFollowTheTextureCoordinates() {
    // A ramp that rises 2 per cell along x: u runs along x, so the tangent is the direction of the slope, (1, 2, 0) normalised, and it is perpendicular to the normal.
    const Heightfield field = makeField(4, 3, 2.0f, 0.0f);
    MeshData mesh;
    CHECK(HeightmapTerrainSystem::Bake(field, mesh));
    if (mesh.vertices.size() != 12u) return;
    const Vertex& middle = mesh.vertices[5];
    const glm::vec3 tangent(middle.tangent);
    CHECK_MSG(nearVec(tangent, glm::normalize(glm::vec3(1.0f, 2.0f, 0.0f)), 1e-4f), "the tangent runs up the slope along u, not the default (1, 0, 0)");
    CHECK_MSG(std::abs(glm::dot(tangent, middle.normal)) < 1e-4f, "and is perpendicular to the normal");
    CHECK_MSG(std::abs(std::abs(middle.tangent.w) - 1.0f) < 1e-6f, "with a handedness of one or the other sign");
}

void runTests() {
    const ::test::OwnTempFolder ownTemp("heightmap");
    testTheExtensionDecidesTheFormat();
    testTheCommittedFixturesDecodeToTheirFormulas();
    testItFacesTheWayTheGridDoes();
    testARawFileIsLittleEndianRowMajorAndFromRowZero();
    testARawFileOfTheWrongSizeIsRefusedWithTheNumbers();
    testARawFileOfTheWrongLengthIsRefusedBeforeItIsRead();
    testASixteenBitPngKeepsEveryBit();
    testAnEightBitPngStaysEightBit();
    testAGrayPictureWithAnAlphaChannelIsReadAsGray();
    testColourIsRefusedWithASentenceThatSaysSo();
    testWhatIsNotAPngIsRefusedAndLeavesNothing();
    testTheSizeIsRefusedFromTheHeaderBeforeAnythingIsAllocated();
    testThePixelDataOfAPngIsHeldToWhatItsHeaderDescribes();
    testAnInflateBombIsRefusedWithoutBeingInflated();
    testThePngChunksAreWalkedTheWayTheDecoderWalksThem();
    testLoadReadsAFileByItsExtensionAndSaysWhyWhenItCannot();
    testTheConversionIsPinnedBitForBit();
    testToHeightsIsTheConversionOfEverySample();
    testTheContentHashSeesEverythingTheGridIs();
    testTheFixturesAreWhatTheyAre();
    testTheCacheReadsAFileOnceAndSharesItAcrossScales();
    testAFileThatCannotBeReadIsSaidOnceAndCached();
    testInvalidateReadsTheFileAgainAndSeesOneThatAppears();
    testTrimKeepsThePicturesAThrongNeedsAndBoundsTheGrids();
    // The review pass.
    testReadGivesTheSolversGridAndKeepsNone();
    testEditModeReadersNeverGrowTheGridCache();
    testTheGridsTheLastStepAskedForStayWhateverTheCountAndTheBytes();
    testABallRestsOnWhatTheFileDescribesAndFallsThroughAFileThatIsNotThere();
    testASceneAndAPrefabCarryTheSourceAndAnEmptyOneWritesTheOldLine();
    testTheHashCoversTheFileAndNotTheCache();
    testARecordingMadeOnOneFileDivergesAtTickZeroOnAnotherOrNone();
    // Step 4.
    testTheMeshIsTheColliderVertexForVertex();
    testASlopeThatChangesGivesTheCentralDifference();
    testTheMeshOfAFileAndOfTheProceduralFieldAreTheirColliders();
    testAGridOverTheCapIsRefusedWithTheSentenceAndLeavesNothing();
    testOwnsIsThePrimitiveAndNothingElse();
    testTheScaleWarningIsPureAndSaysWhatTheSolverDoes();
    testTheChangeKeyIsWhatTheMeshDependsOn();
    testTheSyncUploadsOnceReplacesOnAChangeAndSkipsWhatHasNotChanged();
    testTheSyncReadsAFileAgainWhenTheWatcherSaysItChanged();
    testAFileThatIsNotThereDrawsNothingUntilItIs();
    testAGridOverTheSettingsCapIsNotDrawnAndSaidOnceAndRaisingItDrawsIt();
    testASyncKeepsToTheEntitiesItOwnsAndForgetsTheOnesThatLeave();
    testTheLastHeightmapToLeaveIsHandedBackToTheResolveLoopToo();
    testAHeightmapWithNoColliderDrawsNothingAndSaysSoOnce();
    testANonUniformScaleIsSaidOncePerEntityAndStillDrawn();
    // Step 5.
    testASquareRawFileSaysItsSideAndNothingElseDoes();
    testADroppedFileIsAdoptedByItsExtensionAndARawOnesSizeIsInferred();
    testTheInspectorsSummaryReadsThroughTheSharedCache();
    testTheInspectorsSourceRowDrawsWhatEachStateNeedsAndAFrameChangesNothing();
    // The mutation pass's survivors.
    testTwoTerrainsHaveTwoMeshesAndAnEditToOneReplacesOnlyItsOwn();
    testATerrainThatDrewAndIsThenRefusedDrawsNothingAtAll();
    testAMissingColliderIsSaidAgainWhenItGoesMissingAgain();
    testTheDigestSaysWhetherAFileIsNamedAndWhetherItDecoded();
    testExactlyTheCapOfPicturesIsKeptWhateverTheirAge();
    testAFailedDecodeEmptiesThePictureItWasHandedWhateverItHeld();
    testTheBakedTangentsFollowTheTextureCoordinates();
}

} // namespace

// The floor is the count measured (GCC 13.3, Release, 22 December 2026): 1107 checks (428 after step 3, 531 with step 4's fourteen cases and 535 with the fifteenth,
// the last terrain to leave the world, which the real renderer's test found missing; step 5 adds the editor's decisions, 35, and a headless frame of the real
// inspector, 9, which is 579; the mutation pass adds 61 for what its mutants and its statement sweep found nothing in the suite to catch, which is 640; the review pass adds
// 467: the NaN sentence 15, the cache's reads and its budget by recency 367, the raw file's length refused before it is read 16, the PNG's pixel data held to its header
// 67 and the CgBI rule 2, and one check of the mutation pass of the review made stronger without adding one). Nothing in the suite is conditional on a device, a locale, a
// display or the compiler, so the count is the same in every configuration (the one thing that could differ is the 200 MB sparse file of the raw-length case: a file
// system that cannot make one fails that check, it does not skip it); one that runs fewer has lost a case. The cases write their files under the
// system's temporary folder (the 2049 x 2049 one, an 8 MB file, and needs about 134 MB of memory to hold seven grids).
TEST_MAIN("test_heightmap", 1107)
