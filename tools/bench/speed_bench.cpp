// The speed scenes, timed, and the files the rest of the speed suite is made from.
//
//     cmake -B build -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_BUILD_BENCHMARKS=ON
//     cmake --build build --target speed_bench
//     build/tools/bench/speed_bench                          ms per frame for each scene, and a checksum of where it ended
//     build/tools/bench/speed_bench --write-scenes DIR       the four scenes as .scene files, for `SupersonicEngine --scene`
//     build/tools/bench/speed_bench --print-cpu-counts       the "cpu" section of tools/speed/counts.json, for a move that is meant
//     build/tools/bench/speed_bench --print-allocations      what each system allocated in a steady frame, for the "allocations" section
//
// It runs tests/SpeedScenes.hpp, the builders test_speed asserts exact counts on, so a timing here and a count there are of the
// same workload. The checksum is a hash of every body's bits (and every world matrix) after the run, like physics_bench's: a
// change that is meant to be faster must leave it where it was. Release only: a Debug timing measures the checks.
//
// The scenes are written WITHOUT lit2d's shadow strips, which no .scene can carry (Light2DShadowsComponent is runtime only), so the
// engine run of `lit2d` has none and never times the strip path of the shader. `--print-cpu-counts` counts it WITH them, as the suite does.
#define SUPERSONIC_DEFINE_ALLOCATION_COUNTER
#include "AllocationCounter.hpp"

#include "SpeedCounts.hpp"
#include "SpeedScenes.hpp"
#include "core/SceneSerializer.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

using namespace Supersonic;
using namespace Supersonic::SpeedScenes;

namespace {

void build(const std::string& name, entt::registry& registry, AnimationLibrary& library, bool withStrips, bool prepare) {
    if (name == "cubes_10k") BuildCubes10k(registry);
    else if (name == "bodies_1k") BuildBodies1k(registry);
    else if (name == "characters_300") {
        BuildCharacters300(registry);
        if (prepare) PrepareCharacters(registry, library);
    } else if (name == "lit2d") BuildLit2D(registry, withStrips);
}

uint64_t checksum(entt::registry& registry) {
    uint64_t hash = 1469598103934665603ull;
    const auto mix = [&](const void* data, size_t size) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < size; ++i) {
            hash ^= bytes[i];
            hash *= 1099511628211ull;
        }
    };
    for (auto [entity, world] : registry.view<WorldTransformComponent>().each()) {
        (void)entity;
        mix(&world.matrix, sizeof(world.matrix));
    }
    for (auto [entity, body] : registry.view<RigidBodyComponent>().each()) {
        (void)entity;
        mix(&body.velocity, sizeof(body.velocity));
        mix(&body.angularVelocity, sizeof(body.angularVelocity));
        mix(&body.isSleeping, sizeof(body.isSleeping));
    }
    return hash;
}

std::vector<SpeedCounts::SceneRun> countedRuns(bool allocations, int ticksOverride = 0) {
    std::vector<SpeedCounts::SceneRun> runs;
    for (const SceneSpec& spec : kScenes) {
        entt::registry registry;
        AnimationLibrary library;
        build(spec.name, registry, library, true, true);
        SpeedCounts::SceneRun run;
        run.name = spec.name;
        run.ticks = ticksOverride > 0 ? ticksOverride : spec.ticks;
        run.counts = RunScene(registry, library, run.ticks, allocations && Allocations::Countable() ? &Allocations::Count : nullptr);
        runs.push_back(run);
    }
    return runs;
}

int timeScenes(int ticksOverride) {
    std::printf("%-15s %9s %9s %9s  %s\n", "scene", "ms/frame", "median", "worst", "checksum");
    for (const SceneSpec& spec : kScenes) {
        entt::registry registry;
        AnimationLibrary library;
        build(spec.name, registry, library, true, true);
        registry.ctx().insert_or_assign<SimCounts>(SimCounts{});

        const int ticks = ticksOverride > 0 ? ticksOverride : spec.ticks;
        std::vector<double> frames;
        frames.reserve(static_cast<size_t>(ticks));
        for (int tick = 0; tick < ticks; ++tick) {
            registry.ctx().get<SimCounts>().Reset();
            const auto started = std::chrono::steady_clock::now();
            StepFrame(registry, library);
            frames.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
        }
        double total = 0.0;
        for (const double ms : frames) total += ms;
        std::vector<double> sorted = frames;
        std::sort(sorted.begin(), sorted.end());
        std::printf("%-15s %9.3f %9.3f %9.3f  %016llx  (%d frames)\n", spec.name, total / static_cast<double>(frames.size()),
                    sorted[sorted.size() / 2], sorted.back(), static_cast<unsigned long long>(checksum(registry)), ticks);
    }
    return 0;
}

int writeScenes(const std::string& directory) {
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    int failures = 0;
    for (const SceneSpec& spec : kScenes) {
        entt::registry registry;
        AnimationLibrary library;
        // No strips (they cannot be saved) and no resolved rig (a SkinnedMeshComponent is derived, never written).
        build(spec.name, registry, library, false, false);
        const std::string path = (std::filesystem::path(directory) / (std::string(spec.name) + ".scene")).string();
        const SerializationResult result = SceneSerializer::Serialize(registry, path);
        std::printf("%s: %s\n", path.c_str(), result.ok ? "written" : result.message.c_str());
        if (!result.ok) ++failures;
    }
    return failures == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    // --ticks N steps every scene N frames instead of its own number: to look at a scene, never to record (the counts file is
    // exact for each scene's own number of frames and the suite refuses any other).
    int ticksOverride = 0;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--ticks") == 0 && i + 1 < argc) ticksOverride = std::atoi(argv[i + 1]);
    }
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--write-scenes" && i + 1 < argc) return writeScenes(argv[i + 1]);
        if (argument == "--print-cpu-counts") {
            std::printf("%s\n", SpeedCounts::CpuSectionJson(countedRuns(false, ticksOverride)).c_str());
            return 0;
        }
        if (argument == "--print-allocations") {
            if (!Allocations::Countable()) {
                std::fprintf(stderr, "speed_bench: allocations are not counted in this build (%s)\n", Allocations::WhyNotCounted());
                return 1;
            }
            const auto runs = countedRuns(true, ticksOverride);
            std::printf("    \"%s\": {\n", Allocations::ToolchainId().c_str());
            for (size_t run = 0; run < runs.size(); ++run) {
                const AllocationSample& sample = runs[run].counts.allocations;
                std::printf("      \"%s\": {\"physics\": %llu, \"transform\": %llu, \"poses\": %llu}%s\n", runs[run].name.c_str(),
                            static_cast<unsigned long long>(sample.physics), static_cast<unsigned long long>(sample.transform),
                            static_cast<unsigned long long>(sample.poses), run + 1 < runs.size() ? "," : "");
            }
            std::printf("    }\n");
            return 0;
        }
        if (argument == "--ticks" && i + 1 < argc) {
            ++i;
            continue;
        }
        std::fprintf(stderr, "speed_bench: unknown argument '%s'\n", argument.c_str());
        return 2;
    }
    return timeScenes(ticksOverride);
}
