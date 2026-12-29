// Crowd-scale skinning, timed (HK1, step 2): what a crowd of skinned units costs the CPU in a frame before anything is drawn.
//
// Not in ctest: a timing has no pass or fail. For N units of J joints it times the median of an odd number of rounds of
//   evaluate   AnimationSystem::EvaluatePoses (every unit sampled and composed, its bounds widened),
//   gather     AnimationSystem::GatherPalettes (all of them fit),
//   seed       RenderSystem::DigestPalette over the whole written palette, which is what every shadow pass' signature starts from,
//   passes     RenderSystem::ShadowPassSignature over the N casters for the eighteen depth passes (four cascades, two point cubes of
//              six faces, two spots), every caster visible to every pass, which is the worst case,
// and prints a bitwise checksum of the palette bytes and of the eighteen signatures. A repeat must not change it and `--vary` (one
// keyframe moved) must; the checksum of the palettes alone is also recorded, so that two compilers are held to one answer
// (tools/verify-skin-bench.sh). It is computed from the same data every round, so the number of rounds does not move it.
//
//     cmake -B build -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_BUILD_BENCHMARKS=ON
//     cmake --build build --target skin_bench && ./build/tools/bench/skin_bench [--rounds N] [--vary]
//
// The rig and the clip are built in code (a chain of J joints, one rotation channel a joint), so nothing on disk is read. A shared
// machine's milliseconds are a cost model, never a gate.

#include "core/AnimationLibrary.hpp"
#include "core/AnimationSystem.hpp"
#include "core/Components.hpp"
#include "core/RenderSystem.hpp"
#include "core/ShadowSettings.hpp"
#include "renderer/Frustum.hpp"
#include "renderer/ShadowCascades.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

using Clock = std::chrono::steady_clock;

double millisecondsSince(const Clock::time_point& start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

double median(std::vector<double> samples) {
    std::sort(samples.begin(), samples.end());
    return samples[samples.size() / 2];
}

// Four cascades, six faces of each point lamp and one for each spot lamp, at the budget a game has unless it states another: eighteen passes.
constexpr uint32_t kPasses = kShadowCascadeCount + 6 * ShadowCasterBudget{}.point + ShadowCasterBudget{}.spot;
static_assert(kPasses == 18);

constexpr uint64_t kSeed = 1469598103934665603ull;

Skeleton chainRig(uint32_t joints) {
    Skeleton skeleton;
    skeleton.joints.resize(joints);
    for (uint32_t i = 0; i < joints; ++i) {
        Joint& joint = skeleton.joints[i];
        joint.name = "j" + std::to_string(i);
        joint.parent = static_cast<int32_t>(i) - 1;
        joint.restTranslation = glm::vec3(0.0f, i == 0 ? 0.0f : 0.1f, 0.0f);
        joint.inverseBind = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -0.1f * static_cast<float>(i), 0.0f));
    }
    return skeleton;
}

// One rotation channel a joint, four keys, a second long: every joint is sampled with a slerp between two keys.
AnimationClip waveClip(uint32_t joints, bool vary) {
    AnimationClip clip;
    clip.name = "Wave";
    clip.duration = 1.0f;
    clip.channels.resize(joints);
    for (uint32_t i = 0; i < joints; ++i) {
        AnimChannel& channel = clip.channels[i];
        channel.joint = static_cast<int32_t>(i);
        channel.path = AnimPath::Rotation;
        for (uint32_t key = 0; key < 4; ++key) {
            const float angle = 0.3f * static_cast<float>((i + key) % 5) - 0.6f;
            const glm::quat q = glm::angleAxis(angle, glm::vec3(0.0f, 0.0f, 1.0f));
            channel.times.push_back(static_cast<float>(key) / 3.0f);
            channel.values.emplace_back(q.x, q.y, q.z, q.w);
        }
    }
    // The control: one key of the first joint moved, which changes every unit's palette and so the checksum.
    if (vary) clip.channels[0].values[1] = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    return clip;
}

struct Crowd {
    entt::registry registry;
    AnimationLibrary library;
    std::vector<entt::entity> units;
};

void buildCrowd(Crowd& crowd, uint32_t units, uint32_t joints, bool vary) {
    const uint32_t rig = crowd.library.Insert("chain", chainRig(joints), {waveClip(joints, vary)});
    for (uint32_t i = 0; i < units; ++i) {
        const entt::entity entity = crowd.registry.create();
        const glm::vec3 position(static_cast<float>(i % 40) * 1.5f, 0.0f, static_cast<float>(i / 40) * 1.5f);
        crowd.registry.emplace<TransformComponent>(entity).position = position;
        crowd.registry.emplace<WorldTransformComponent>(entity).matrix = glm::translate(glm::mat4(1.0f), position);
        auto& renderable = crowd.registry.emplace<RenderableComponent>(entity);
        renderable.localBoundsMin = glm::vec3(-0.3f, 0.0f, -0.3f);
        renderable.localBoundsMax = glm::vec3(0.3f, 1.8f, 0.3f);
        auto& skin = crowd.registry.emplace<SkinnedMeshComponent>(entity);
        skin.skeletonID = rig;
        skin.jointMatrices.assign(joints, glm::mat4(1.0f));
        auto& animator = crowd.registry.emplace<AnimatorComponent>(entity);
        animator.clipName = "Wave";
        animator.time = 0.05f * static_cast<float>(i % 19);   // out of step, or every unit is one pose
        crowd.units.push_back(entity);
    }
}

// The casters GatherShadowCasters would build for this crowd, without a mesh registry: the fields the signature reads.
std::vector<RenderSystem::ShadowCaster> castersOf(Crowd& crowd) {
    std::vector<RenderSystem::ShadowCaster> casters;
    casters.reserve(crowd.units.size());
    for (const entt::entity entity : crowd.units) {
        const auto& world = crowd.registry.get<WorldTransformComponent>(entity);
        const auto& renderable = crowd.registry.get<RenderableComponent>(entity);
        const auto& skin = crowd.registry.get<SkinnedMeshComponent>(entity);
        RenderSystem::ShadowCaster caster;
        caster.model = world.matrix;
        caster.meshID = 1;
        caster.indexCount = 36;
        Frustum::TransformAABB(world.matrix, renderable.localBoundsMin, renderable.localBoundsMax, caster.worldMin,
                               caster.worldMax);
        caster.skinPaletteBase = skin.paletteBase;
        caster.skinJointCount = static_cast<int32_t>(skin.jointMatrices.size());
        casters.push_back(caster);
    }
    return casters;
}

uint64_t fold(uint64_t checksum, const void* data, size_t bytes) { return RenderSystem::MixSignature(checksum, data, bytes); }

struct Result {
    uint32_t matrices{0};
    double evaluate{0.0}, gather{0.0}, seed{0.0}, passes{0.0};
    uint64_t palette{kSeed};    // the palette bytes alone: what tools/verify-skin-bench.sh records, the same on any compiler
    uint64_t checksum{kSeed};   // the palette and the eighteen signatures
};

Result run(uint32_t units, uint32_t joints, uint32_t rounds, bool vary) {
    Crowd crowd;
    buildCrowd(crowd, units, joints, vary);

    // Eighteen light matrices that each hold the whole crowd, so every caster is mixed into every pass.
    std::vector<glm::mat4> lights;
    std::vector<Frustum> frustums;
    for (uint32_t pass = 0; pass < kPasses; ++pass) {
        const glm::mat4 light = glm::orthoRH_ZO(-200.0f, 200.0f, -200.0f, 200.0f, 0.0f, 400.0f) *
                                glm::lookAtRH(glm::vec3(30.0f, 100.0f + static_cast<float>(pass), 30.0f),
                                              glm::vec3(30.0f, 0.0f, 30.0f), glm::vec3(0.0f, 0.0f, 1.0f));
        lights.push_back(light);
        frustums.push_back(Frustum::FromMatrix(light));
    }

    std::vector<glm::mat4> palette;
    std::vector<double> evaluate, gather, seeds, passes;
    Result result;
    std::vector<uint64_t> signatures(kPasses, 0);
    for (uint32_t round = 0; round < rounds; ++round) {
        Clock::time_point start = Clock::now();
        AnimationSystem::EvaluatePoses(crowd.registry, crowd.library);
        evaluate.push_back(millisecondsSince(start));

        start = Clock::now();
        result.matrices = AnimationSystem::GatherPalettes(crowd.registry, palette, units * joints);
        gather.push_back(millisecondsSince(start));

        const std::vector<RenderSystem::ShadowCaster> casters = castersOf(crowd);

        start = Clock::now();
        const uint64_t seed = RenderSystem::DigestPalette(kSeed, palette.data(), result.matrices);
        seeds.push_back(millisecondsSince(start));

        start = Clock::now();
        for (uint32_t pass = 0; pass < kPasses; ++pass) {
            signatures[pass] = RenderSystem::ShadowPassSignature(casters, lights[pass], frustums[pass], seed);
        }
        passes.push_back(millisecondsSince(start));
    }

    result.evaluate = median(evaluate);
    result.gather = median(gather);
    result.seed = median(seeds);
    result.passes = median(passes);
    result.palette = fold(kSeed, palette.data(), sizeof(glm::mat4) * result.matrices);
    result.checksum = fold(result.palette, signatures.data(), sizeof(uint64_t) * signatures.size());
    return result;
}

} // namespace

int main(int argc, char** argv) {
    uint32_t rounds = 15;
    bool vary = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--vary") == 0) {
            vary = true;
        } else if (std::strcmp(argv[i], "--rounds") == 0 && i + 1 < argc) {
            rounds = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        } else {
            std::fprintf(stderr, "skin_bench [--rounds N] [--vary]\n");
            return 2;
        }
    }
    if (rounds == 0) rounds = 1;
    if (rounds % 2 == 0) ++rounds;

    std::printf("skin_bench: median of %u round(s), ms; %u depth passes a signature run%s\n", rounds, kPasses,
                vary ? "; VARIED (the control: the checksum must differ)" : "");
    uint64_t total = kSeed;
    uint64_t palettes = kSeed;
    for (const uint32_t units : {100u, 230u, 500u, 1000u, 2000u}) {
        for (const uint32_t joints : {4u, 12u, 40u}) {
            const Result r = run(units, joints, rounds, vary);
            total = fold(total, &r.checksum, sizeof(r.checksum));
            palettes = fold(palettes, &r.palette, sizeof(r.palette));
            std::printf("units %4u joints %2u matrices %6u  evaluate %8.3f  gather %7.3f  seed %7.3f  passes %7.3f  checksum %016llx\n",
                        units, joints, r.matrices, r.evaluate, r.gather, r.seed, r.passes,
                        static_cast<unsigned long long>(r.checksum));
        }
    }
    std::printf("palette checksum %016llx\n", static_cast<unsigned long long>(palettes));
    std::printf("total checksum %016llx\n", static_cast<unsigned long long>(total));
    return 0;
}
