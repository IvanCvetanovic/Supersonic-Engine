// A host that runs the real SupersonicApp through ONE LEVEL CHANGE, with the next level read ahead (SceneManager::Prepare) or not, and prints how long the frames around the change took
// (card X4, step 6): the number a person watching the window cannot read and the picture a table of milliseconds cannot show, side by side.
//
// WHY IT EXISTS. The suites hold that a prepared level loads at the tick that asked for it whatever the decoders did, that the registries take a finished decode where they used to
// decode, and that the upload budget is counted. None of them can say whether the change HITCHES on a real window: a software device's upload is a copy, and a suite has no eyes.
// This runs MainScene, writes a second level (MainScene's world and a field of cubes, each with a picture of noise of its own) and asks for it at a chosen tick.
//
//   level_change_host --scene assets/scenes/MainScene.scene --frames 420 --fixed-step [--window 1280x720]
//   SUPERSONIC_LEVEL_HOST_PREPARE=1      1 (default): Prepare the next level PREPARE_AT ticks in, load it at LOAD_AT; 0: load it cold at LOAD_AT, as a game does today
//   SUPERSONIC_LEVEL_HOST_PICTURES=24    how many cubes, each with a picture of its own (default 24)
//   SUPERSONIC_LEVEL_HOST_SIZE=1024      a picture's side in pixels, a multiple of four (default 1024; an uncompressed 24-bit BMP, so the file is read and converted for real)
//   SUPERSONIC_LEVEL_HOST_CLIP=<path>    one more entity in the new level, an audio source playing this file (a .mp3, .ogg or .flac to see a clip decoded on a worker; default none)
//   SUPERSONIC_LEVEL_HOST_SKY=1          each level with a sky of its own (BK.S21.02): the first is given an HDRI at the start, the new one names another and has a reflection probe.
//                                        Run it with no --frames and no --fixed-step: with either the app bakes a sky on the main thread, and the frame waits for it
//   SUPERSONIC_LEVEL_HOST_PREPARE_AT=60, SUPERSONIC_LEVEL_HOST_LOAD_AT=240   the run's ticks (SimulationClock::runTick)
//   SUPERSONIC_LEVEL_HOST_ROUNDS=0       after the first change, this many more, one every 180 ticks, back and forth between MainScene and the new level (BK.HU13.04: run long enough)
//   SUPERSONIC_LEVEL_HOST_BUDGET_MB=<n>  SetSceneLoadBudget(n MiB of GPU pool): what nothing loaded names is let go at every change of the world (default: none)
//   SUPERSONIC_LEVEL_HOST_DIR=level_host_assets   where the pictures and the level are written (under the working directory; the host removes them when it ends)
//
// It prints one `[LevelHost]` block at the end: the frame times (the wall clock between two OnUpdate calls), the median and the worst of the run, the frame the new level appeared in
// and the three after it, the decode cache's counts, and the one sentence a person should compare between the two runs. A run with --hidden or --headless has the cache OFF (the app
// leaves it off for them), so Prepare is a dry run there: look at it in a window.
//
// NOT a suite: nothing here asserts a time, and it is not in ctest.

#include "core/AssetPrefetch.hpp"
#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/EnvironmentSettings.hpp"
#include "core/LaunchOptions.hpp"
#include "core/ResourceControl.hpp"
#include "core/SceneManager.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationClock.hpp"
#include "core/SupersonicApp.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

std::string envText(const char* name, const char* fallback) {
#ifdef _WIN32
    std::string out;
    char* text = nullptr;
    size_t length = 0;
    if (_dupenv_s(&text, &length, name) == 0 && text != nullptr) out = text;
    std::free(text);
    return out.empty() ? std::string(fallback) : out;
#else
    const char* value = std::getenv(name);
    return value != nullptr && *value != '\0' ? std::string(value) : std::string(fallback);
#endif
}

uint64_t envNumber(const char* name, uint64_t fallback) {
    const std::string text = envText(name, "");
    if (text.empty()) return fallback;
    char* end = nullptr;
    const unsigned long long value = std::strtoull(text.c_str(), &end, 10);
    return end != text.c_str() && *end == '\0' ? static_cast<uint64_t>(value) : fallback;
}

// An uncompressed 24-bit BMP of noise, `size` pixels square (a multiple of four, so no row is padded): real bytes for the engine's own picture decoder to read.
void writeNoiseBmp(const std::string& path, int size, uint32_t seed) {
    const uint32_t pixelBytes = static_cast<uint32_t>(size) * static_cast<uint32_t>(size) * 3u;
    std::vector<unsigned char> bytes(54u + pixelBytes, 0);
    const auto put32 = [&bytes](size_t at, uint32_t value) { for (int b = 0; b < 4; ++b) bytes[at + static_cast<size_t>(b)] = static_cast<unsigned char>(value >> (8 * b)); };
    bytes[0] = 'B';
    bytes[1] = 'M';
    put32(2, 54u + pixelBytes);
    put32(10, 54u);
    put32(14, 40u);
    put32(18, static_cast<uint32_t>(size));
    put32(22, static_cast<uint32_t>(size));
    bytes[26] = 1;
    bytes[28] = 24;
    put32(34, pixelBytes);
    uint32_t state = seed * 2654435761u + 1u;
    for (uint32_t i = 0; i < pixelBytes; ++i) {
        state = state * 1664525u + 1013904223u;
        bytes[54u + i] = static_cast<unsigned char>(state >> 24);
    }
    std::ofstream(path, std::ios::binary | std::ios::trunc).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

// A Radiance .hdr of a sky, flat scanlines: `zenith` overhead, `horizon` at eye level, a dim ground, and a bright patch at `sun` (0 to 1 around the sky) a little above the horizon.
void writeSkyHdr(const std::string& path, const glm::vec3& zenith, const glm::vec3& horizon, float sun) {
    constexpr int kWidth = 128, kHeight = 64;
    std::string bytes = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y " + std::to_string(kHeight) + " +X " + std::to_string(kWidth) + "\n";
    for (int y = 0; y < kHeight; ++y) {
        const float up = 1.0f - 2.0f * (static_cast<float>(y) + 0.5f) / kHeight;
        for (int x = 0; x < kWidth; ++x) {
            glm::vec3 colour = up >= 0.0f ? glm::mix(horizon, zenith, up) : horizon * 0.15f;
            const float across = static_cast<float>(x) / kWidth - sun;
            if (across * across + (up - 0.3f) * (up - 0.3f) * 0.25f < 0.0006f) colour += glm::vec3(30.0f, 26.0f, 18.0f);
            const float peak = std::max(colour.r, std::max(colour.g, colour.b));
            unsigned char rgbe[4] = {0, 0, 0, 0};
            if (peak > 1e-30f) {
                int exponent = 0;
                const float scale = std::frexp(peak, &exponent) * 256.0f / peak;
                for (int c = 0; c < 3; ++c) rgbe[c] = static_cast<unsigned char>(colour[c] * scale);
                rgbe[3] = static_cast<unsigned char>(exponent + 128);
            }
            bytes.append(reinterpret_cast<const char*>(rgbe), 4);
        }
    }
    std::ofstream(path, std::ios::binary | std::ios::trunc).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

// MainScene's world with a field of cubes added, each with its own picture. Returns false (and says why) when a file could not be made.
bool writeLevel(const std::string& folder, const std::string& levelPath, int pictures, int size, const std::string& clip, bool sky) {
    using namespace Supersonic;
    std::filesystem::create_directories(folder);
    entt::registry source;
    EntityIds::Attach(source);
    const SerializationResult base = SceneSerializer::Deserialize(source, "assets/scenes/MainScene.scene");
    if (!base.ok) {
        std::cerr << "[LevelHost] assets/scenes/MainScene.scene did not load: " << base.message << " (run from the repository root)" << std::endl;
        return false;
    }
    const int columns = 6;
    for (int i = 0; i < pictures; ++i) {
        const std::string picture = folder + "/picture" + std::to_string(i) + ".bmp";
        writeNoiseBmp(picture, size, static_cast<uint32_t>(i));
        const entt::entity cube = source.create();
        source.emplace<TagComponent>(cube, "Level2 cube " + std::to_string(i));
        TransformComponent transform;
        transform.position = glm::vec3(-5.0f + 2.0f * static_cast<float>(i % columns), 0.8f + 1.4f * static_cast<float>(i / columns), -2.0f);
        transform.scale = glm::vec3(1.2f);
        source.emplace<TransformComponent>(cube, transform);
        source.emplace<MeshComponent>(cube);
        source.emplace<MaterialComponent>(cube).albedoTexturePath = picture;
        source.emplace<RenderableComponent>(cube);
        EntityIds::Assign(source, cube);
    }
    if (!clip.empty()) {
        const entt::entity voice = source.create();
        source.emplace<TagComponent>(voice, "Level2 voice");
        source.emplace<TransformComponent>(voice);
        source.emplace<AudioSourceComponent>(voice).soundFile = clip;
        EntityIds::Assign(source, voice);
    }
    if (sky) {
        writeSkyHdr(folder + "/sky_a.hdr", {0.9f, 0.45f, 0.2f}, {1.2f, 0.9f, 0.6f}, 0.2f);
        writeSkyHdr(folder + "/sky_b.hdr", {0.05f, 0.15f, 0.6f}, {0.2f, 0.7f, 0.5f}, 0.7f);
        EnvironmentSettings environment;
        environment.hdriPath = folder + "/sky_b.hdr";
        source.ctx().insert_or_assign<EnvironmentSettings>(std::move(environment));
        const entt::entity probe = source.create();
        source.emplace<TagComponent>(probe, "Level2 probe");
        source.emplace<TransformComponent>(probe).position = {0.0f, 1.5f, 0.0f};
        auto& reflection = source.emplace<ReflectionProbeComponent>(probe);
        reflection.halfExtent = glm::vec3(8.0f);
        reflection.hdriPath = folder + "/sky_b.hdr";
        EntityIds::Assign(source, probe);
    }
    if (!SceneSerializer::Serialize(source, levelPath).ok) {
        std::cerr << "[LevelHost] the level " << levelPath << " was not written" << std::endl;
        return false;
    }
    return true;
}

class LevelChangeLayer final : public Supersonic::EngineLayer {
public:
    LevelChangeLayer(std::string levelPath, bool prepare, uint64_t prepareAt, uint64_t loadAt)
        : m_level(std::move(levelPath)), m_prepare(prepare), m_prepareAt(prepareAt), m_loadAt(loadAt) {}
    const char* Name() const override { return "LevelChange"; }

    std::string startSky;   // the first level's HDRI, empty for MainScene's own
    uint64_t rounds{0};     // more changes after the first, back and forth
    uint64_t budgetMb{0};   // 0: no scene load budget

    void OnAttach(entt::registry& registry) override {
        if (startSky.empty()) return;
        Supersonic::EnvironmentSettings environment;
        environment.hdriPath = startSky;
        registry.ctx().insert_or_assign<Supersonic::EnvironmentSettings>(std::move(environment));
    }

    void OnFixedUpdate(entt::registry& registry, float) override {
        using namespace Supersonic;
        const auto* clock = registry.ctx().find<SimulationClock>();
        const auto* manager = registry.ctx().find<SceneManager*>();
        if (clock == nullptr || manager == nullptr || *manager == nullptr) return;
        if (budgetMb != 0 && !m_budgetSet) {
            if (auto* const* resources = registry.ctx().find<ResourceControl*>(); resources != nullptr && *resources != nullptr) {
                (*resources)->SetSceneLoadBudget(ResourceBudget{budgetMb << 20});
                m_budgetSet = true;
                std::cout << "[LevelHost] SetSceneLoadBudget: " << budgetMb << " MiB of GPU pool" << std::endl;
            }
        }
        if (m_prepare && !m_prepared && clock->runTick >= m_prepareAt) {
            m_prepared = true;
            const SerializationResult result = (*manager)->Prepare(m_level);
            std::cout << "[LevelHost] run tick " << clock->runTick << ": Prepare: " << result.message << std::endl;
        }
        if (!m_asked && clock->runTick >= m_loadAt) {
            m_asked = true;
            m_askedAtFrame = m_times.size();
            (*manager)->RequestLoad(m_level);
            std::cout << "[LevelHost] run tick " << clock->runTick << ": RequestLoad (frame " << m_askedAtFrame << ")" << std::endl;
        }
        if (m_asked && m_round < rounds && clock->runTick >= m_loadAt + (m_round + 1) * kRoundTicks) {
            ++m_round;
            const std::string next = m_round % 2 == 1 ? std::string("assets/scenes/MainScene.scene") : m_level;
            (*manager)->RequestLoad(next);
            m_roundFrames.push_back(m_times.size());
            std::cout << "[LevelHost] run tick " << clock->runTick << ": change " << m_round << ", back to " << next << " (frame " << m_times.size() << ")" << std::endl;
        }
    }

    void OnUpdate(entt::registry& registry, float) override {
        using namespace Supersonic;
        const Clock::time_point now = Clock::now();
        if (m_haveLast) m_times.push_back(std::chrono::duration<double, std::milli>(now - m_last).count());
        m_last = now;
        m_haveLast = true;
        const auto* generation = registry.ctx().find<SceneGeneration>();
        const uint64_t value = generation != nullptr ? generation->value : 0;
        if (m_asked && m_changedAtFrame == 0 && value != m_generation && m_generation != kUnset) m_changedAtFrame = m_times.size();
        m_generation = value;
    }

    void OnDetach(entt::registry&) override {
        using namespace Supersonic;
        if (m_times.empty()) {
            std::cout << "[LevelHost] no frame was timed: run with --scene (a layer's OnUpdate runs in Play) and --frames N" << std::endl;
            return;
        }
        std::vector<double> sorted = m_times;
        std::sort(sorted.begin(), sorted.end());
        const double median = sorted[sorted.size() / 2];
        std::cout << "[LevelHost] " << (m_prepare ? "PREPARED" : "COLD") << " level change: " << m_times.size() << " frames timed, median " << median << " ms, worst " << sorted.back() << " ms" << std::endl;
        if (m_changedAtFrame == 0) {
            std::cout << "[LevelHost] the new level never appeared (the load is asked for at tick 240: run with --fixed-step, or with more frames)" << std::endl;
        } else {
            std::cout << "[LevelHost] the new level appeared in frame " << m_changedAtFrame << "; the frames from there:";
            for (size_t i = m_changedAtFrame >= 1 ? m_changedAtFrame - 1 : 0; i < std::min(m_times.size(), m_changedAtFrame + 5); ++i) std::cout << " " << m_times[i];
            std::cout << " ms" << std::endl;
        }
        for (size_t change = 0; change < m_roundFrames.size(); ++change) {
            const size_t from = m_roundFrames[change];
            double worst = 0.0;
            for (size_t i = from; i < std::min(m_times.size(), from + 4); ++i) worst = std::max(worst, m_times[i]);
            std::cout << "[LevelHost] change " << change + 1 << ": longest of the four frames from the request " << worst << " ms" << std::endl;
        }
        const AssetPrefetch::Counts counts = AssetPrefetch::Get().GetCounts();
        std::cout << "[LevelHost] decode cache: " << counts.requested << " requested, " << counts.hits << " taken (" << counts.waited << " waited for), " << counts.misses << " misses, "
                  << counts.deduplicated << " shared requests, " << counts.failed << " failed decodes held" << std::endl;
        std::cout << "[LevelHost] compare the frame the level appeared in, and the two after it, between a PREPARE=1 run and a PREPARE=0 run at the same size; a person's eyes judge the rest." << std::endl;
    }

private:
    static constexpr uint64_t kUnset = ~uint64_t{0};
    static constexpr uint64_t kRoundTicks = 180;
    std::string m_level;
    bool m_prepare;
    uint64_t m_prepareAt;
    uint64_t m_loadAt;
    bool m_prepared{false};
    bool m_asked{false};
    size_t m_askedAtFrame{0};
    size_t m_changedAtFrame{0};
    uint64_t m_generation{kUnset};
    bool m_haveLast{false};
    Clock::time_point m_last;
    std::vector<double> m_times;
    bool m_budgetSet{false};
    uint64_t m_round{0};
    std::vector<size_t> m_roundFrames;
};

} // namespace

int main(int argc, char** argv) {
    using namespace Supersonic;
    const auto options = LaunchOptions::Parse(argc, argv);
    if (!options.ok) {
        std::cerr << "[Host] " << options.error << std::endl;
        return EXIT_FAILURE;
    }
    const std::string folder = envText("SUPERSONIC_LEVEL_HOST_DIR", "level_host_assets");
    const std::string levelPath = folder + "/level2.scene";
    int exitCode = EXIT_SUCCESS;
    try {
        const bool sky = envNumber("SUPERSONIC_LEVEL_HOST_SKY", 0) != 0;
        if (!writeLevel(folder, levelPath, static_cast<int>(envNumber("SUPERSONIC_LEVEL_HOST_PICTURES", 24)), static_cast<int>(envNumber("SUPERSONIC_LEVEL_HOST_SIZE", 1024)) / 4 * 4,
                        envText("SUPERSONIC_LEVEL_HOST_CLIP", ""), sky)) {
            std::error_code ignored;
            std::filesystem::remove_all(folder, ignored);
            return EXIT_FAILURE;
        }
        SupersonicApp app(options);
        auto layer = std::make_unique<LevelChangeLayer>(levelPath, envNumber("SUPERSONIC_LEVEL_HOST_PREPARE", 1) != 0, envNumber("SUPERSONIC_LEVEL_HOST_PREPARE_AT", 60),
                                                        envNumber("SUPERSONIC_LEVEL_HOST_LOAD_AT", 240));
        if (sky) layer->startSky = folder + "/sky_a.hdr";
        layer->rounds = envNumber("SUPERSONIC_LEVEL_HOST_ROUNDS", 0);
        layer->budgetMb = envNumber("SUPERSONIC_LEVEL_HOST_BUDGET_MB", 0);
        app.PushLayer(std::move(layer));
        app.Run();
    } catch (const std::exception& e) {
        std::cerr << "[Host] " << e.what() << std::endl;
        exitCode = EXIT_FAILURE;
    }
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
    return exitCode;
}
