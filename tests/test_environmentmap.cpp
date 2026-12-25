// Image-based lighting, on the CPU.
//
// This one was deferred three times on the grounds that its natural check is
// "does it look plausible", which this repository rejects as evidence. That was
// the wrong question. IBL has four pieces and three of them have exact oracles:
//
//   1. Sampling a cubemap. A face index or a flipped V is the froxel grid's Y
//      flip all over again - the scene still looks lit, and everything is
//      reflected in the wrong direction. Pinned by a round trip.
//   2. The irradiance integral. Over a CONSTANT environment the cosine integral
//      over the hemisphere, divided by pi, is one - so the answer is that same
//      constant. A botched solid angle or a normalisation off by pi produces a
//      number that is not the one that went in.
//   3. The prefiltered specular chain. At roughness zero it is the source
//      sampled along the mirror direction; at roughness one over a constant
//      environment it is that constant. Two exact endpoints bracketing the part
//      that has no oracle.
//
// The fourth piece - the shader combining them - has no oracle here, and the
// comparison this header used to promise (a rendered image in which a constant
// environment reproduces the analytic hemisphere it replaces) has not been
// written. What exists is tools/fixtures.py's `ibl_flat`: a picture lit by a
// constant warm environment (tests/fixtures/env_flat.hdr), recorded as an md5
// and shown to change when the environment is taken away. That is a detector
// of change and something for the eyes; it compares nothing with the
// hemisphere. The equivalence check is open work (a device test, with a
// tolerance, beside test_gpupass's).

#include "core/EnvironmentBake.hpp"
#include "core/EnvironmentCache.hpp"
#include "core/EnvironmentMap.hpp"
#include "core/JobSystem.hpp"
#include "TestHarness.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <exception>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace Supersonic;

namespace {

bool nearlyVec(const glm::vec3& a, const glm::vec3& b, float eps = 1e-4f) {
    return test::nearly(a.x, b.x, eps) && test::nearly(a.y, b.y, eps) &&
           test::nearly(a.z, b.z, eps);
}

const glm::vec3 kAxes[6] = {
    {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1},
};

// --- the mapping, which is the piece that fails invisibly ------------------

void testEachAxisLandsOnItsOwnFace() {
    // The order a Vulkan cube image wants its layers in. Getting the array
    // index out of step with the direction reflects the sky off the floor, and
    // the picture still looks like a picture.
    for (uint32_t expected = 0; expected < Cubemap::kFaceCount; ++expected) {
        uint32_t face = 0;
        float u = 0.0f;
        float v = 0.0f;
        Cubemap::DirectionToFace(kAxes[expected], face, u, v);

        CHECK_MSG(face == expected, "each axis has to land on the face named after it");
        CHECK_MSG(test::nearly(u, 0.5f, 1e-5f) && test::nearly(v, 0.5f, 1e-5f),
                  "and straight down an axis is the middle of that face");
    }
}

void testADirectionSurvivesTheRoundTrip() {
    // THE check for the twelve signs in the face mapping. Every one of them is
    // invisible when wrong: the reflection simply comes from somewhere else.
    int mismatches = 0;
    int checked = 0;

    for (int i = 0; i < 500; ++i) {
        const float t = static_cast<float>(i);
        const glm::vec3 direction = glm::normalize(glm::vec3(
            std::sin(t * 1.1f) + 0.01f, std::cos(t * 0.7f) - 0.02f, std::sin(t * 0.3f) + 0.03f));

        uint32_t face = 0;
        float u = 0.0f;
        float v = 0.0f;
        Cubemap::DirectionToFace(direction, face, u, v);

        const glm::vec3 back = Cubemap::FaceToDirection(face, u, v);
        ++checked;
        if (!nearlyVec(direction, back, 1e-4f)) ++mismatches;
    }

    CHECK_EQ(checked, 500);
    CHECK_MSG(mismatches == 0,
              "a direction turned into a face and back has to be the direction it was");
}

void testEveryTexelLooksSomewhereDifferent() {
    // A face whose u and v were swapped, or whose v ran the other way, still
    // round trips - the two errors cancel. What it cannot do is cover the whole
    // sphere: two faces would look at the same place.
    Cubemap map;
    CHECK(map.Create(4));

    std::vector<glm::vec3> seen;
    for (uint32_t face = 0; face < Cubemap::kFaceCount; ++face) {
        for (uint32_t y = 0; y < 4; ++y) {
            for (uint32_t x = 0; x < 4; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) / 4.0f;
                const float v = (static_cast<float>(y) + 0.5f) / 4.0f;
                seen.push_back(Cubemap::FaceToDirection(face, u, v));
            }
        }
    }
    CHECK_EQ(seen.size(), size_t{96});

    int duplicates = 0;
    for (size_t i = 0; i < seen.size(); ++i) {
        for (size_t j = i + 1; j < seen.size(); ++j) {
            if (glm::dot(seen[i], seen[j]) > 0.9999f) ++duplicates;
        }
    }
    CHECK_MSG(duplicates == 0, "ninety-six texels have to look ninety-six different ways");
}

void testSamplingFindsTheFaceItWasWrittenTo() {
    Cubemap map;
    CHECK(map.Create(8));

    // A different colour per face, so a mix-up is a colour that is not there.
    for (uint32_t face = 0; face < Cubemap::kFaceCount; ++face) {
        const glm::vec3 colour(static_cast<float>(face) + 1.0f, 0.0f, 0.0f);
        for (uint32_t y = 0; y < 8; ++y) {
            for (uint32_t x = 0; x < 8; ++x) map.At(face, x, y) = colour;
        }
    }

    for (uint32_t face = 0; face < Cubemap::kFaceCount; ++face) {
        const glm::vec3 sampled = map.Sample(kAxes[face]);
        CHECK_MSG(test::nearly(sampled.x, static_cast<float>(face) + 1.0f, 1e-4f),
                  "sampling down an axis reads the face that axis names");
    }
}

// --- the integral, which has its own oracle -------------------------------

void testAConstantEnvironmentIrradiatesToItself() {
    // The cosine integral over a hemisphere, divided by pi, is exactly one. So
    // a constant environment has to come back as that constant - and a botched
    // solid angle, a missing sine, or a normalisation off by pi each produce a
    // number that is not the one that went in.
    const glm::vec3 colour(0.3f, 0.7f, 1.4f);   // one component above 1, which is the point
    const Cubemap source = EnvironmentMap::Constant(8, colour);

    Cubemap irradiance;
    CHECK(EnvironmentMap::Irradiance(source, 4, irradiance));

    int wrong = 0;
    for (uint32_t face = 0; face < Cubemap::kFaceCount; ++face) {
        for (uint32_t y = 0; y < 4; ++y) {
            for (uint32_t x = 0; x < 4; ++x) {
                if (!nearlyVec(irradiance.At(face, x, y), colour, 5e-3f)) ++wrong;
            }
        }
    }
    CHECK_MSG(wrong == 0, "every texel of the irradiance of a constant sky is that constant");
}

void testIrradianceIsBrighterFacingTheBrightSide() {
    // A sky bright above and dark below. A surface facing up must receive more
    // than one facing down, and the two must bracket what a sideways-facing one
    // gets. That is the whole shape of a hemisphere light, checked as an
    // ordering rather than as a number.
    Cubemap source;
    CHECK(source.Create(16));
    for (uint32_t face = 0; face < Cubemap::kFaceCount; ++face) {
        for (uint32_t y = 0; y < 16; ++y) {
            for (uint32_t x = 0; x < 16; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) / 16.0f;
                const float v = (static_cast<float>(y) + 0.5f) / 16.0f;
                const glm::vec3 direction = Cubemap::FaceToDirection(face, u, v);
                source.At(face, x, y) = direction.y > 0.0f ? glm::vec3(1.0f) : glm::vec3(0.05f);
            }
        }
    }

    Cubemap irradiance;
    CHECK(EnvironmentMap::Irradiance(source, 4, irradiance));

    const float up = irradiance.Sample(glm::vec3(0.0f, 1.0f, 0.0f)).r;
    const float down = irradiance.Sample(glm::vec3(0.0f, -1.0f, 0.0f)).r;
    const float side = irradiance.Sample(glm::vec3(1.0f, 0.0f, 0.0f)).r;

    CHECK_MSG(up > side && side > down, "up is brightest, down is darkest, sideways is between");
    CHECK_MSG(up > 0.8f, "and a surface facing a white sky receives nearly all of it");
    CHECK_MSG(down < 0.2f, "while one facing a dark floor receives nearly none");
}

// --- the specular chain, bracketed at both ends ---------------------------

void testTheSharpestLevelIsTheEnvironmentItself() {
    // At roughness zero the GGX lobe collapses onto the mirror direction, so
    // the answer is the source sampled along it. Anything else means the
    // importance sampling is spreading energy it should not.
    Cubemap source;
    CHECK(source.Create(16));
    for (uint32_t face = 0; face < Cubemap::kFaceCount; ++face) {
        for (uint32_t y = 0; y < 16; ++y) {
            for (uint32_t x = 0; x < 16; ++x) {
                source.At(face, x, y) = glm::vec3(static_cast<float>(face) * 0.2f, 0.5f, 1.0f);
            }
        }
    }

    std::vector<Cubemap> levels;
    CHECK(EnvironmentMap::Prefilter(source, 16, 5, levels));
    CHECK_EQ(levels.size(), size_t{5});

    int wrong = 0;
    for (uint32_t face = 0; face < Cubemap::kFaceCount; ++face) {
        const glm::vec3 direction = kAxes[face];
        if (!nearlyVec(levels.front().Sample(direction), source.Sample(direction), 1e-2f)) ++wrong;
    }
    CHECK_MSG(wrong == 0, "the sharpest level is the environment, unchanged");
}

void testTheSharpestLevelIsExactlyAResample() {
    // Stronger than the case above, and it is what makes the sky affordable.
    //
    // At roughness zero the GGX lobe is a delta: importanceSampleGgx returns
    // the normal for every sample, the reflected direction is the normal for
    // every sample, and a weighted average of one value is that value. So the
    // level the sky reads is not an approximation of the environment - it IS
    // the environment, and computing it with 128 samples per texel was paying
    // to arrive back where it started.
    //
    // A checker rather than a constant, because a constant survives any weights
    // at all and would pass against a blur.
    Cubemap source;
    CHECK(source.Create(16));
    for (uint32_t face = 0; face < Cubemap::kFaceCount; ++face) {
        for (uint32_t y = 0; y < 16; ++y) {
            for (uint32_t x = 0; x < 16; ++x) {
                const bool light = ((x / 2) + (y / 2)) % 2 == 0;
                source.At(face, x, y) =
                    light ? glm::vec3(1.0f, 0.75f, 0.5f) : glm::vec3(0.0f, 0.125f, 0.25f);
            }
        }
    }

    std::vector<Cubemap> levels;
    CHECK(EnvironmentMap::Prefilter(source, 16, 5, levels));

    int wrong = 0;
    for (uint32_t face = 0; face < Cubemap::kFaceCount; ++face) {
        for (uint32_t y = 0; y < 16; ++y) {
            for (uint32_t x = 0; x < 16; ++x) {
                if (!nearlyVec(levels.front().At(face, x, y), source.At(face, x, y), 1e-5f)) {
                    ++wrong;
                }
            }
        }
    }
    CHECK_MSG(wrong == 0, "level zero must equal the source texel for texel, not merely resemble it");

    // And the level after it must NOT, or the assertion above is satisfied by a
    // chain that never blurs anything.
    int same = 0;
    for (uint32_t face = 0; face < Cubemap::kFaceCount; ++face) {
        if (nearlyVec(levels[1].Sample(kAxes[face]), levels.front().Sample(kAxes[face]), 1e-5f)) {
            ++same;
        }
    }
    CHECK_MSG(same < static_cast<int>(Cubemap::kFaceCount),
              "roughness above zero must still integrate");
}

void testEveryLevelOfAConstantEnvironmentIsThatConstant() {
    // The other endpoint, and it holds at every roughness rather than only at
    // one: however the lobe is spread, an average of one colour is that colour.
    // A weight that does not sum to what it should shows here and nowhere else.
    const glm::vec3 colour(0.25f, 0.5f, 2.0f);
    const Cubemap source = EnvironmentMap::Constant(16, colour);

    std::vector<Cubemap> levels;
    CHECK(EnvironmentMap::Prefilter(source, 16, 5, levels));

    int wrong = 0;
    for (const Cubemap& level : levels) {
        for (uint32_t face = 0; face < Cubemap::kFaceCount; ++face) {
            if (!nearlyVec(level.Sample(kAxes[face]), colour, 1e-3f)) ++wrong;
        }
    }
    CHECK_MSG(wrong == 0, "every roughness of a constant sky is that constant");
}

void testTheChainGetsSmallerAndBlurrier() {
    Cubemap source;
    CHECK(source.Create(32));
    for (uint32_t face = 0; face < Cubemap::kFaceCount; ++face) {
        for (uint32_t y = 0; y < 32; ++y) {
            for (uint32_t x = 0; x < 32; ++x) {
                // A checker, which has something to blur away.
                const bool light = ((x / 4) + (y / 4)) % 2 == 0;
                source.At(face, x, y) = light ? glm::vec3(1.0f) : glm::vec3(0.0f);
            }
        }
    }

    std::vector<Cubemap> levels;
    CHECK(EnvironmentMap::Prefilter(source, 32, 5, levels));

    CHECK_EQ(levels[0].size(), uint32_t{32});
    CHECK_EQ(levels[4].size(), uint32_t{2});

    // Contrast across one face, which a blur can only reduce.
    const auto contrast = [](const Cubemap& map) {
        float low = 1e9f;
        float high = -1e9f;
        for (uint32_t y = 0; y < map.size(); ++y) {
            for (uint32_t x = 0; x < map.size(); ++x) {
                low = std::min(low, map.At(Cubemap::PositiveX, x, y).r);
                high = std::max(high, map.At(Cubemap::PositiveX, x, y).r);
            }
        }
        return high - low;
    };

    CHECK_MSG(contrast(levels.back()) < contrast(levels.front()),
              "a rougher level is a blurrier one");
}

// --- the file format ------------------------------------------------------

fs::path scratchRoot() {
    return fs::temp_directory_path() / "supersonic_env_test";
}

// A Radiance file written by hand, so the reader is checked against bytes
// rather than against whatever a library happened to produce.
std::string writeRadiance(const std::string& name, uint32_t width, uint32_t height,
                          const unsigned char rgbe[4], bool runLengthEncoded) {
    std::error_code ec;
    fs::create_directories(scratchRoot(), ec);
    const fs::path path = scratchRoot() / name;

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << "#?RADIANCE\n";
    file << "FORMAT=32-bit_rle_rgbe\n";
    file << "\n";
    file << "-Y " << height << " +X " << width << "\n";

    for (uint32_t y = 0; y < height; ++y) {
        if (runLengthEncoded) {
            const unsigned char header[4] = {
                2, 2, static_cast<unsigned char>((width >> 8) & 0xFF),
                static_cast<unsigned char>(width & 0xFF)};
            file.write(reinterpret_cast<const char*>(header), 4);
            for (int component = 0; component < 4; ++component) {
                // One run covering the whole scanline.
                const unsigned char run = static_cast<unsigned char>(128 + width);
                file.write(reinterpret_cast<const char*>(&run), 1);
                file.write(reinterpret_cast<const char*>(&rgbe[component]), 1);
            }
        } else {
            for (uint32_t x = 0; x < width; ++x) {
                file.write(reinterpret_cast<const char*>(rgbe), 4);
            }
        }
    }
    file.close();
    return path.generic_string();
}

void testARadianceFileIsReadBothWaysItIsWritten() {
    // 128 with an exponent of 128 is 0.5 exactly: ldexp(1, 128 - 136) is 1/256,
    // and 128/256 is a half. A value chosen so the arithmetic can be checked
    // rather than eyeballed.
    const unsigned char texel[4] = {128, 64, 32, 128};
    const glm::vec3 expected(0.5f, 0.25f, 0.125f);

    for (const bool encoded : {false, true}) {
        const std::string path =
            writeRadiance(encoded ? "rle.hdr" : "flat.hdr", 8, 4, texel, encoded);

        std::vector<glm::vec3> pixels;
        uint32_t width = 0;
        uint32_t height = 0;
        std::string error;
        CHECK_MSG(EnvironmentMap::LoadRadiance(path, pixels, width, height, error), error);
        CHECK_EQ(width, uint32_t{8});
        CHECK_EQ(height, uint32_t{4});
        CHECK_EQ(pixels.size(), size_t{32});

        int wrong = 0;
        for (const glm::vec3& pixel : pixels) {
            if (!nearlyVec(pixel, expected, 1e-5f)) ++wrong;
        }
        CHECK_MSG(wrong == 0,
                  encoded ? "the run-length form decodes to what was written"
                          : "and so does the flat one");
    }
}

void testRefusingAFileIsBetterThanReadingItWrongly() {
    std::vector<glm::vec3> pixels;
    uint32_t width = 0;
    uint32_t height = 0;
    std::string error;

    CHECK(!EnvironmentMap::LoadRadiance("no_such_file_98765.hdr", pixels, width, height, error));
    CHECK_MSG(!error.empty(), "and it says why");

    // A PNG renamed, which is what somebody will do.
    std::error_code ec;
    fs::create_directories(scratchRoot(), ec);
    const fs::path fake = scratchRoot() / "notreally.hdr";
    {
        std::ofstream file(fake, std::ios::binary | std::ios::trunc);
        file << "\x89PNG\r\n\x1a\n";
    }
    CHECK_MSG(!EnvironmentMap::LoadRadiance(fake.generic_string(), pixels, width, height, error),
              "a file that is not Radiance is refused rather than read as noise");
}

void testAHeaderThatClaimsMorePixelsThanTheFileHoldsIsRefused() {
    // The pixel array was sized from the resolution line, as written, before a
    // scanline was read. "-Y 100000 +X 100000" is ten billion texels - 120 GB of
    // vec3 - from a file of a few dozen bytes.
    std::error_code ec;
    fs::create_directories(scratchRoot(), ec);
    std::vector<glm::vec3> pixels;
    uint32_t width = 0;
    uint32_t height = 0;
    std::string error;

    const auto hostile = [&](const std::string& name, const std::string& resolution) {
        const fs::path path = scratchRoot() / name;
        {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            file << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n" << resolution << "\n";
        }
        bool threw = false;
        bool loaded = true;
        try {
            loaded = EnvironmentMap::LoadRadiance(path.generic_string(), pixels, width, height, error);
        } catch (const std::exception&) {
            threw = true;
        }
        CHECK_MSG(!threw, name + ": an absurd resolution is refused, not thrown");
        CHECK_MSG(!loaded, name + ": and not loaded");
        CHECK_MSG(pixels.empty(), name + ": leaving no pixels behind");
    };

    hostile("huge_square.hdr", "-Y 100000 +X 100000");
    hostile("huge_side.hdr", "-Y 2 +X 2000000000");
    // Inside any sane side limit, and still more texels than a file this size can
    // encode: Radiance's run-length coding tops out near 16 texels a byte.
    hostile("claims_a_lot.hdr", "-Y 8192 +X 16384");
}

void testAnHdrBecomesACubemap() {
    // A constant panorama through the whole path: file, decode, project onto
    // six faces. Every face has to come back as the colour that went in, which
    // catches a projection that samples off the end of the source.
    const unsigned char texel[4] = {128, 128, 128, 128};
    const std::string path = writeRadiance("sky.hdr", 32, 16, texel, true);

    std::vector<glm::vec3> pixels;
    uint32_t width = 0;
    uint32_t height = 0;
    std::string error;
    CHECK_MSG(EnvironmentMap::LoadRadiance(path, pixels, width, height, error), error);

    Cubemap cube;
    CHECK(EnvironmentMap::FromEquirectangular(pixels, width, height, 8, cube));
    CHECK_EQ(cube.size(), uint32_t{8});

    int wrong = 0;
    for (uint32_t face = 0; face < Cubemap::kFaceCount; ++face) {
        for (uint32_t y = 0; y < 8; ++y) {
            for (uint32_t x = 0; x < 8; ++x) {
                if (!nearlyVec(cube.At(face, x, y), glm::vec3(0.5f), 1e-5f)) ++wrong;
            }
        }
    }
    CHECK_MSG(wrong == 0, "a constant panorama is a constant cube");
}

// --- the convolution on workers (S21 A2) ----------------------------------

// Something that is not the same anywhere: a gradient, a pattern of texels and one very bright one. A constant source would let a row written to
// the wrong place, or computed from the wrong face, give the same bytes.
Cubemap unevenSource(uint32_t size) {
    Cubemap source;
    source.Create(size);
    for (uint32_t face = 0; face < Cubemap::kFaceCount; ++face) {
        for (uint32_t y = 0; y < size; ++y) {
            for (uint32_t x = 0; x < size; ++x) {
                source.At(face, x, y) = glm::vec3(0.1f * static_cast<float>(face + 1) + 0.013f * static_cast<float>(x), 0.029f * static_cast<float>(y),
                                                  0.2f * static_cast<float>((x * 7u + y * 13u + face * 5u) % 11u));
            }
        }
    }
    source.At(Cubemap::PositiveY, size / 3, size / 2) = glm::vec3(60.0f, 55.0f, 40.0f);   // the sun
    return source;
}

bool sameBytes(const Cubemap& a, const Cubemap& b) {
    return a.size() == b.size() && a.pixels().size() == b.pixels().size() &&
           std::memcmp(a.pixels().data(), b.pixels().data(), a.pixels().size() * sizeof(glm::vec3)) == 0;
}

bool sameBytes(const std::vector<Cubemap>& a, const std::vector<Cubemap>& b) {
    if (a.size() != b.size()) return false;
    for (size_t level = 0; level < a.size(); ++level) {
        if (!sameBytes(a[level], b[level])) return false;
    }
    return true;
}

void testTheRowsOnWorkersGiveTheBytesTheSerialLoopGives() {
    const Cubemap source = unevenSource(16);
    Cubemap serialIrradiance;
    std::vector<Cubemap> serialLevels;
    CHECK(EnvironmentMap::Irradiance(source, 8, serialIrradiance));
    CHECK(EnvironmentMap::Prefilter(source, 32, 4, serialLevels));

    // Without a pool Dispatch runs inline and this case would prove nothing, so the pool and its size are checked.
    JobSystem::Initialize(3);
    CHECK_EQ(JobSystem::ThreadCount(), 3u);
    EnvironmentMap::Rows onWorkers;
    onWorkers.parallel = true;
    Cubemap irradiance;
    std::vector<Cubemap> levels;
    CHECK(EnvironmentMap::Irradiance(source, 8, irradiance, onWorkers));
    CHECK(EnvironmentMap::Prefilter(source, 32, 4, levels, onWorkers));
    JobSystem::Shutdown();

    CHECK_MSG(sameBytes(serialIrradiance, irradiance), "the irradiance convolved on three workers is the serial one, byte for byte");
    CHECK_MSG(sameBytes(serialLevels, levels), "and so is every level of the prefiltered chain");

    // The control: a comparator that could not see one texel would say the above of anything.
    std::vector<Cubemap> oneTexelOff = serialLevels;
    CHECK(oneTexelOff.size() == 4u);
    if (oneTexelOff.size() == 4u) oneTexelOff[2].At(Cubemap::NegativeZ, 1, 3).g += 0.001f;
    CHECK_MSG(!sameBytes(serialLevels, oneTexelOff), "control: one texel changed is seen");
    Cubemap otherIrradiance = serialIrradiance;
    otherIrradiance.At(Cubemap::NegativeX, 0, 0).r += 0.001f;
    CHECK_MSG(!sameBytes(serialIrradiance, otherIrradiance), "control: one irradiance texel changed is seen");
}

void testASetCancelFlagStopsAConvolution() {
    const Cubemap source = unevenSource(8);
    std::atomic<bool> cancel{true};
    for (const bool parallel : {false, true}) {
        if (parallel) JobSystem::Initialize(3);
        EnvironmentMap::Rows rows;
        rows.parallel = parallel;
        rows.cancel = &cancel;
        Cubemap irradiance;
        std::vector<Cubemap> levels;
        CHECK_MSG(!EnvironmentMap::Irradiance(source, 4, irradiance, rows), parallel ? "cancelled on workers: irradiance not done" : "cancelled: irradiance not done");
        CHECK_MSG(!EnvironmentMap::Prefilter(source, 8, 3, levels, rows), parallel ? "cancelled on workers: prefilter not done" : "cancelled: prefilter not done");
        // The control: the same call with the flag clear is done, so it is the flag that stopped it.
        cancel = false;
        CHECK(EnvironmentMap::Irradiance(source, 4, irradiance, rows));
        CHECK(EnvironmentMap::Prefilter(source, 8, 3, levels, rows));
        cancel = true;
        if (parallel) JobSystem::Shutdown();
    }
}

// The flag is asked between the rows, not only before the first: set while the rows run, it stops them. Every row a convolution computes is reported to
// Rows::beforeRow, so what was computed after the flag was set is counted.
void testAFlagSetWhileTheRowsRunStopsTheConvolutionAtTheNextRow() {
    const Cubemap source = unevenSource(8);
    constexpr uint32_t kIrradianceRows = 4 * Cubemap::kFaceCount;                  // 24
    constexpr uint32_t kPrefilterRows = (8 + 4 + 2) * Cubemap::kFaceCount;         // 84: three levels of 8, 4 and 2 a side
    constexpr uint32_t kSetAt = 3;

    for (const bool parallel : {false, true}) {
        const char* where = parallel ? " (on workers)" : "";
        if (parallel) {
            JobSystem::Initialize(3);
            CHECK_EQ(JobSystem::ThreadCount(), 3u);
        }
        std::atomic<bool> cancel{false};
        std::atomic<uint32_t> computed{0};
        uint32_t setAt = kSetAt;
        std::mutex counting;
        EnvironmentMap::Rows rows;
        rows.parallel = parallel;
        rows.cancel = &cancel;
        // The count and the set are one step, so that the other worker cannot run rows in the gap between them.
        rows.beforeRow = [&] {
            const std::lock_guard<std::mutex> lock(counting);
            if (++computed == setAt) cancel = true;
        };

        // With three workers there are two groups. The other one may already have passed its check when the flag is set, and computes that one row; the serial
        // loop has no such row.
        const uint32_t mayFollow = parallel ? 1u : 0u;

        Cubemap irradiance;
        CHECK_MSG(!EnvironmentMap::Irradiance(source, 4, irradiance, rows), std::string("a flag set during the third row: irradiance not done") + where);
        CHECK_MSG(computed >= kSetAt && computed <= kSetAt + mayFollow,
                  std::string("and no row is computed after it") + where + ": " + std::to_string(computed.load()) + " of " + std::to_string(kIrradianceRows));

        computed = 0;
        cancel = false;
        std::vector<Cubemap> levels;
        CHECK_MSG(!EnvironmentMap::Prefilter(source, 8, 3, levels, rows), std::string("a flag set during the third row: prefilter not done") + where);
        CHECK_MSG(computed >= kSetAt && computed <= kSetAt + mayFollow,
                  std::string("and no row of it, or of any later level, is computed after it") + where + ": " + std::to_string(computed.load()) + " of " +
                      std::to_string(kPrefilterRows));
        CHECK_MSG(levels.empty(), std::string("and no unfinished level is handed back") + where);

        // The control: with the flag never set, every row is computed and reported, so the counts above could be told from a whole convolution.
        setAt = 0;
        computed = 0;
        cancel = false;
        CHECK(EnvironmentMap::Irradiance(source, 4, irradiance, rows));
        CHECK_EQ(computed.load(), kIrradianceRows);
        computed = 0;
        CHECK(EnvironmentMap::Prefilter(source, 8, 3, levels, rows));
        CHECK_EQ(computed.load(), kPrefilterRows);
        if (parallel) JobSystem::Shutdown();
    }
}

std::string readBytes(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

void testReadingFromMemoryGivesWhatReadingTheFileGives() {
    const unsigned char texel[4] = {200, 90, 30, 131};
    for (const bool encoded : {false, true}) {
        const std::string path = writeRadiance(encoded ? "mem_rle.hdr" : "mem_flat.hdr", 16, 8, texel, encoded);
        std::vector<glm::vec3> fromFile;
        std::vector<glm::vec3> fromMemory;
        uint32_t width = 0, height = 0, memoryWidth = 0, memoryHeight = 0;
        std::string error;
        CHECK_MSG(EnvironmentMap::LoadRadiance(path, fromFile, width, height, error), error);
        const std::string bytes = readBytes(path);
        CHECK_MSG(EnvironmentMap::LoadRadianceBytes(bytes, path, fromMemory, memoryWidth, memoryHeight, error), error);
        CHECK_MSG(width == memoryWidth && height == memoryHeight && fromFile.size() == fromMemory.size() && !fromFile.empty() &&
                      std::memcmp(fromFile.data(), fromMemory.data(), fromFile.size() * sizeof(glm::vec3)) == 0,
                  encoded ? "the run-length form reads the same from memory" : "and so does the flat one");

        // A file cut short refuses the same way from memory, naming what it was given.
        const std::string cut = bytes.substr(0, bytes.size() - 5);
        CHECK_MSG(!EnvironmentMap::LoadRadianceBytes(cut, path, fromMemory, memoryWidth, memoryHeight, error) && fromMemory.empty() &&
                      error.find(path) != std::string::npos && error.find("scanline") != std::string::npos,
                  "bytes cut short are refused, and leave no pixels: " + error);
        std::atomic<bool> cancel{true};
        CHECK_MSG(!EnvironmentMap::LoadRadianceBytes(bytes, path, fromMemory, memoryWidth, memoryHeight, error, &cancel) && fromMemory.empty(),
                  "a set cancel flag stops the read");
    }
}

// --- the whole bake, without a device (S21 A2) ----------------------------

constexpr EnvironmentBake::Sizes kBakeSizes{16, 4, 16, 4};

// A panorama that differs everywhere, written flat: a row, a column or a face taken from the wrong place changes the bytes.
std::string writeUnevenRadiance(const std::string& name, uint32_t width, uint32_t height, unsigned char seed) {
    std::error_code ec;
    fs::create_directories(scratchRoot(), ec);
    const fs::path path = scratchRoot() / name;
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y " << height << " +X " << width << "\n";
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const unsigned char rgbe[4] = {static_cast<unsigned char>(seed + x * 5), static_cast<unsigned char>(y * 11), static_cast<unsigned char>((x * y) % 251),
                                           static_cast<unsigned char>(x == 3 && y == 2 ? 140 : 128)};
            file.write(reinterpret_cast<const char*>(rgbe), 4);
        }
    }
    file.close();
    return path.generic_string();
}

bool sameBake(const EnvironmentBake::Baked& a, const EnvironmentBake::Baked& b) {
    return a.ok && b.ok && sameBytes(a.irradiance, b.irradiance) && sameBytes(a.prefiltered, b.prefiltered);
}

void testABakeIsTheFileReadScaledProjectedAndConvolved() {
    const std::string path = writeUnevenRadiance("bake.hdr", 32, 16, 40);

    for (const float intensity : {1.0f, 2.5f}) {
        // By hand, as EnvironmentProbe::Load did it before the bake was moved.
        std::vector<glm::vec3> pixels;
        uint32_t width = 0, height = 0;
        std::string error;
        CHECK_MSG(EnvironmentMap::LoadRadiance(path, pixels, width, height, error), error);
        for (glm::vec3& pixel : pixels) pixel *= intensity;
        Cubemap source, irradiance;
        std::vector<Cubemap> prefiltered;
        CHECK(EnvironmentMap::FromEquirectangular(pixels, width, height, kBakeSizes.source, source));
        CHECK(EnvironmentMap::Irradiance(source, kBakeSizes.irradiance, irradiance));
        CHECK(EnvironmentMap::Prefilter(source, kBakeSizes.prefiltered, kBakeSizes.levels, prefiltered));

        const EnvironmentBake::Baked serial = EnvironmentBake::Bake(path, intensity, kBakeSizes, false);
        CHECK_MSG(serial.ok, serial.error);
        CHECK_EQ(serial.width, 32u);
        CHECK_EQ(serial.height, 16u);
        CHECK(serial.path == path);
        CHECK_MSG(sameBytes(serial.irradiance, irradiance) && sameBytes(serial.prefiltered, prefiltered), "the bake is the file read, scaled and convolved");

        JobSystem::Initialize(3);
        CHECK_EQ(JobSystem::ThreadCount(), 3u);
        const EnvironmentBake::Baked parallel = EnvironmentBake::Bake(path, intensity, kBakeSizes, true);
        JobSystem::Shutdown();
        CHECK_MSG(sameBake(serial, parallel), "and on three workers it is the same, byte for byte");
    }

    // The control: another intensity is another bake, so the comparison above can see a difference.
    CHECK(!sameBake(EnvironmentBake::Bake(path, 1.0f, kBakeSizes, false), EnvironmentBake::Bake(path, 2.0f, kBakeSizes, false)));
}

void testABakeThatCannotBeMadeSaysWhy() {
    const EnvironmentBake::Baked missing = EnvironmentBake::Bake("no_such_environment_5512.hdr", 1.0f, kBakeSizes, false);
    CHECK_MSG(!missing.ok && !missing.cancelled && missing.error.find("cannot open no_such_environment_5512.hdr") != std::string::npos, missing.error);

    const std::string path = writeUnevenRadiance("bake_cancel.hdr", 32, 16, 7);
    std::atomic<bool> cancel{true};
    const EnvironmentBake::Baked stopped = EnvironmentBake::Bake(path, 1.0f, kBakeSizes, false, &cancel);
    CHECK_MSG(!stopped.ok && stopped.cancelled && stopped.irradiance.size() == 0u, "a bake whose flag is set is not done, and says so");
    cancel = false;
    CHECK_MSG(EnvironmentBake::Bake(path, 1.0f, kBakeSizes, false, &cancel).ok, "the control: the same call with the flag clear is done");
}

// --- the disk cache (S21 A2) ------------------------------------------------

// FNV-1a 64, written again here: the trailer a file ends in is what the format says, and a test that asked the code under test for it could not see that.
uint64_t fnv1aOf(const std::string& bytes, size_t length) {
    uint64_t hash = 14695981039346656037ull;
    for (size_t i = 0; i < length; ++i) {
        hash ^= static_cast<unsigned char>(bytes[i]);
        hash *= 1099511628211ull;
    }
    return hash;
}

// The file with its trailer made right again, so that only what was changed on purpose can be what refuses it.
std::string resealed(std::string bytes) {
    const uint64_t hash = fnv1aOf(bytes, bytes.size() - 8);
    std::memcpy(bytes.data() + bytes.size() - 8, &hash, sizeof(hash));
    return bytes;
}

EnvironmentBake::Baked bakedFor(const std::string& path, float intensity, const fs::path& folder = {}) {
    return EnvironmentBake::Bake(path, intensity, kBakeSizes, false, nullptr, folder);
}

size_t filesIn(const fs::path& folder, const char* extension) {
    std::error_code ec;
    size_t count = 0;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() == extension) ++count;
    }
    return count;
}

void testTheKeyIsOfWhatWasBaked() {
    const std::string source = "the bytes of a source file";
    const uint64_t key = EnvironmentCache::Key(source, 1.0f, kBakeSizes);
    CHECK(key == EnvironmentCache::Key(source, 1.0f, kBakeSizes));
    CHECK_MSG(key != EnvironmentCache::Key("the bytes of a source filf", 1.0f, kBakeSizes), "another byte, another key");
    CHECK_MSG(key != EnvironmentCache::Key(source, 1.0000001f, kBakeSizes), "another intensity");
    for (int field = 0; field < 4; ++field) {
        EnvironmentBake::Sizes other = kBakeSizes;
        (field == 0 ? other.source : field == 1 ? other.irradiance : field == 2 ? other.prefiltered : other.levels) += 1;
        CHECK_MSG(key != EnvironmentCache::Key(source, 1.0f, other), "another size or level count");
    }
    CHECK(EnvironmentCache::FileName(0x0123456789abcdefull) == "0123456789abcdef.ibl");
    CHECK(EnvironmentCache::FileName(5u) == "0000000000000005.ibl");
}

void testACacheFileIsAWholeBakeOrAMiss() {
    const std::string path = writeUnevenRadiance("cache_src.hdr", 32, 16, 90);
    EnvironmentBake::Baked baked = bakedFor(path, 1.0f);
    CHECK_MSG(baked.ok, baked.error);
    const uint64_t key = 0x1122334455667788ull;
    const std::string bytes = EnvironmentCache::Encode(key, baked);
    // 8 magic, 4 version, 8 key, 4 width, 4 height; six faces of float RGB for the irradiance and each level; 8 of trailer.
    size_t texels = static_cast<size_t>(kBakeSizes.irradiance) * kBakeSizes.irradiance * 6;
    for (uint32_t level = 0; level < kBakeSizes.levels; ++level) {
        const uint32_t size = std::max(kBakeSizes.prefiltered >> level, 1u);
        texels += static_cast<size_t>(size) * size * 6;
    }
    CHECK_EQ(bytes.size(), 28u + texels * 12u + 8u);
    CHECK(bytes.size() > 8u && resealed(bytes) == bytes);   // the trailer is the FNV-1a of the rest

    EnvironmentBake::Baked read;
    CHECK(EnvironmentCache::Decode(bytes, key, kBakeSizes, read));
    CHECK_MSG(sameBake(read, baked) && read.width == 32u && read.height == 16u, "a file read back is the bake, byte for byte");

    const auto misses = [&](const std::string& damaged, const char* what) {
        EnvironmentBake::Baked out;
        CHECK_MSG(!EnvironmentCache::Decode(damaged, key, kBakeSizes, out) && !out.ok && out.irradiance.size() == 0u, what);
    };
    if (bytes.size() > 64u) {
        std::string flipped = bytes;
        flipped[bytes.size() / 2] = static_cast<char>(flipped[bytes.size() / 2] ^ 1);
        misses(flipped, "one flipped payload bit is a miss: a reader that skipped the trailer would take it");
        misses(bytes.substr(0, bytes.size() - 1), "a short file is a miss");
        misses(bytes + "x", "and a long one");
        misses(bytes.substr(0, 27), "and one that ends inside its header");
        std::string magic = bytes;
        magic[0] = 'X';
        misses(resealed(magic), "another magic is a miss");
        std::string version = bytes;
        version[8] = static_cast<char>(version[8] + 1);
        misses(resealed(version), "another format version is a miss, however whole the file");
        std::string echo = bytes;
        echo[12] = static_cast<char>(echo[12] + 1);
        misses(resealed(echo), "and another key inside it");
    }
    EnvironmentBake::Baked out;
    CHECK_MSG(!EnvironmentCache::Decode(bytes, key + 1, kBakeSizes, out), "asked for another key, the same file is a miss");
    EnvironmentBake::Sizes bigger = kBakeSizes;
    bigger.irradiance *= 2;
    CHECK_MSG(!EnvironmentCache::Decode(bytes, key, bigger, out), "and asked for other sizes");
}

void testTheCacheFolderKeepsTheBakesAndGivesThemBack() {
    const fs::path folder = scratchRoot() / "ibl_cache";
    std::error_code ec;
    fs::remove_all(folder, ec);
    const std::string path = writeUnevenRadiance("cache_live.hdr", 32, 16, 3);

    const EnvironmentBake::Baked cold = bakedFor(path, 1.0f, folder);
    CHECK_MSG(cold.ok && !cold.fromCache && cold.cacheKey != 0u, cold.error);
    CHECK_MSG(!fs::exists(folder), "a bake writes nothing: whoever adopts it stores it");
    CHECK(EnvironmentCache::Store(folder, cold));
    CHECK_EQ(filesIn(folder, ".ibl"), size_t{1});
    CHECK(fs::exists(folder / EnvironmentCache::FileName(cold.cacheKey)));

    const EnvironmentBake::Baked warm = bakedFor(path, 1.0f, folder);
    CHECK_MSG(warm.ok && warm.fromCache && warm.cacheKey == cold.cacheKey, "the second bake of the same file is read from the folder");
    CHECK_MSG(sameBake(cold, warm) && warm.width == 32u && warm.height == 16u && warm.path == path, "and is the first, byte for byte");

    CHECK_MSG(!bakedFor(path, 2.0f, folder).fromCache, "another intensity misses");
    writeUnevenRadiance("cache_live.hdr", 32, 16, 4);   // edited
    const EnvironmentBake::Baked edited = bakedFor(path, 1.0f, folder);
    CHECK_MSG(edited.ok && !edited.fromCache && !sameBake(cold, edited), "an edited source misses, and is baked from what it holds now");

    // A damaged file is a miss that the next write replaces.
    writeUnevenRadiance("cache_live.hdr", 32, 16, 3);
    const fs::path file = folder / EnvironmentCache::FileName(cold.cacheKey);
    const auto whole = fs::file_size(file, ec);
    CHECK_MSG(!ec, "the stored file is there");
    if (!ec) fs::resize_file(file, whole / 2, ec);
    CHECK(!ec);
    const EnvironmentBake::Baked again = bakedFor(path, 1.0f, folder);
    CHECK_MSG(again.ok && !again.fromCache && sameBake(cold, again), "a truncated file is a miss and the bake is made again");
    CHECK(EnvironmentCache::Store(folder, again));
    CHECK(bakedFor(path, 1.0f, folder).fromCache);

    CHECK_MSG(!bakedFor(path, 1.0f).fromCache && bakedFor(path, 1.0f).cacheKey == 0u, "no folder, no cache and no key");
}

void testTheFolderKeepsAtMostSixteenFiles() {
    const fs::path folder = scratchRoot() / "ibl_prune";
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    { std::ofstream other(folder / "notes.txt"); other << "not a cache file"; }

    EnvironmentBake::Baked baked = bakedFor(writeUnevenRadiance("prune.hdr", 32, 16, 1), 1.0f);
    const auto now = fs::file_time_type::clock::now();
    const auto ageTo = [&](uint64_t key, int minutes) { fs::last_write_time(folder / EnvironmentCache::FileName(key), now - std::chrono::minutes(minutes), ec); };
    for (uint64_t key = 1; key <= 16; ++key) {
        baked.cacheKey = key;
        CHECK(EnvironmentCache::Store(folder, baked));
        ageTo(key, 100 - static_cast<int>(key));   // 1 is the oldest
    }
    CHECK_EQ(filesIn(folder, ".ibl"), size_t{16});

    baked.cacheKey = 17;
    CHECK(EnvironmentCache::Store(folder, baked));
    CHECK_EQ(filesIn(folder, ".ibl"), size_t{16});
    CHECK_MSG(!fs::exists(folder / EnvironmentCache::FileName(1)) && fs::exists(folder / EnvironmentCache::FileName(17)) && fs::exists(folder / EnvironmentCache::FileName(2)),
              "a seventeenth drops the oldest, never the one just written");
    ageTo(9, 1000);   // made the oldest, so what goes is by age and not by name
    baked.cacheKey = 18;
    CHECK(EnvironmentCache::Store(folder, baked));
    CHECK_MSG(!fs::exists(folder / EnvironmentCache::FileName(9)) && fs::exists(folder / EnvironmentCache::FileName(2)), "the oldest by write time goes");
    CHECK_MSG(fs::exists(folder / "notes.txt"), "a file that is not a cache file is not the cache's to drop");
}

// A process killed while it wrote leaves "<key>.ibl.tmp-<token>" behind, up to a whole cube set, outside the sixteen. The atomic writer removes only the stale temps of
// the file it is writing, and a cache key may never be written again, so every write sweeps the stale temps of every cache file in the folder, and of no other file.
void testAWriteSweepsTheStaleTempsOfEveryCacheFile() {
    const fs::path folder = scratchRoot() / "ibl_temps";
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    const auto plant = [&](const char* name, int hours) {
        { std::ofstream file(folder / name, std::ios::binary); file << "half of a file"; }
        fs::last_write_time(folder / name, fs::file_time_type::clock::now() - std::chrono::hours(hours), ec);
    };
    plant("00000000000000aa.ibl.tmp-0123456789ab", 24 * 7);
    plant("00000000000000bb.ibl.tmp-fresh123", 0);
    plant("notes.txt.tmp-0123456789ab", 24 * 7);

    EnvironmentBake::Baked baked = bakedFor(writeUnevenRadiance("temps.hdr", 32, 16, 2), 1.0f);
    baked.cacheKey = 1;
    CHECK(EnvironmentCache::Store(folder, baked));
    CHECK_MSG(!fs::exists(folder / "00000000000000aa.ibl.tmp-0123456789ab"), "a week-old temp of another key is swept by any write");
    CHECK_MSG(fs::exists(folder / "00000000000000bb.ibl.tmp-fresh123"), "a fresh one, which may still be being written, is kept");
    CHECK_MSG(fs::exists(folder / "notes.txt.tmp-0123456789ab"), "and a temp of a file that is not the cache's is not the cache's to remove");
    CHECK(fs::exists(folder / EnvironmentCache::FileName(1)));
}

void testAFolderThatCannotBeWrittenIsAWarningAndAMiss() {
    std::error_code ec;
    fs::create_directories(scratchRoot(), ec);
    const fs::path blocked = scratchRoot() / "a_file_not_a_folder";
    { std::ofstream file(blocked); file << "x"; }
    const std::string path = writeUnevenRadiance("blocked.hdr", 32, 16, 5);

    const EnvironmentBake::Baked baked = bakedFor(path, 1.0f, blocked);
    CHECK_MSG(baked.ok && !baked.fromCache, "a cache that cannot be read is a miss, never a failure: " + baked.error);
    bool threw = false;
    bool stored = true;
    try {
        stored = EnvironmentCache::Store(blocked, baked);
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK_MSG(!threw && !stored, "a write that cannot be made says so and does nothing else");
}

void testNonsenseSizesAreRefused() {
    Cubemap map;
    CHECK(!map.Create(0));
    CHECK(!map.valid());
    CHECK(nearlyVec(map.Sample(glm::vec3(0, 1, 0)), glm::vec3(0.0f)));

    Cubemap out;
    CHECK(!EnvironmentMap::Irradiance(map, 4, out));
    CHECK(!EnvironmentMap::Irradiance(EnvironmentMap::Constant(4, glm::vec3(1.0f)), 0, out));

    std::vector<Cubemap> levels;
    CHECK(!EnvironmentMap::Prefilter(map, 8, 4, levels));
    CHECK(!EnvironmentMap::Prefilter(EnvironmentMap::Constant(4, glm::vec3(1.0f)), 8, 0, levels));

    CHECK(!EnvironmentMap::FromEquirectangular({}, 0, 0, 8, out));
    // A pixel count that disagrees with the dimensions would read past the end.
    CHECK(!EnvironmentMap::FromEquirectangular(std::vector<glm::vec3>(10), 8, 4, 8, out));
}

void runTests() {
    testEachAxisLandsOnItsOwnFace();
    testADirectionSurvivesTheRoundTrip();
    testEveryTexelLooksSomewhereDifferent();
    testSamplingFindsTheFaceItWasWrittenTo();

    testAConstantEnvironmentIrradiatesToItself();
    testIrradianceIsBrighterFacingTheBrightSide();

    testTheSharpestLevelIsTheEnvironmentItself();

    testTheSharpestLevelIsExactlyAResample();
    testEveryLevelOfAConstantEnvironmentIsThatConstant();
    testTheChainGetsSmallerAndBlurrier();

    testARadianceFileIsReadBothWaysItIsWritten();
    testRefusingAFileIsBetterThanReadingItWrongly();
    testAnHdrBecomesACubemap();
    testAHeaderThatClaimsMorePixelsThanTheFileHoldsIsRefused();
    testNonsenseSizesAreRefused();

    testTheRowsOnWorkersGiveTheBytesTheSerialLoopGives();
    testASetCancelFlagStopsAConvolution();
    testAFlagSetWhileTheRowsRunStopsTheConvolutionAtTheNextRow();
    testReadingFromMemoryGivesWhatReadingTheFileGives();
    testABakeIsTheFileReadScaledProjectedAndConvolved();
    testABakeThatCannotBeMadeSaysWhy();
    testTheKeyIsOfWhatWasBaked();
    testACacheFileIsAWholeBakeOrAMiss();
    testTheCacheFolderKeepsTheBakesAndGivesThemBack();
    testTheFolderKeepsAtMostSixteenFiles();
    testAWriteSweepsTheStaleTempsOfEveryCacheFile();
    testAFolderThatCannotBeWrittenIsAWarningAndAMiss();

    std::error_code ec;
    fs::remove_all(scratchRoot(), ec);
}

} // namespace

TEST_MAIN("test_environmentmap", 189)
