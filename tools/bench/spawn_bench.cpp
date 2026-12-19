// Spawn and destroy, timed (card S5, step 10): what a prefab costs to bring into the world and to take out of it, and whether
// REUSING an instance (switching it off and on) is worth a pool.
//
// Not in ctest: a timing has no pass or fail. It exists to answer one question before code is written for it. The card's step 10 is
// GATED: a PrefabPool (Acquire / Release / Prewarm over switched-off instances) is built only if reuse is at least twice as fast as
// instantiating and destroying, because the expected result is a small win: Acquire must still re-apply the cached document to the
// instance (ComponentCodec::Read, an emplace-or-replace per component the prefab names, which is also what resets the runtime-only
// fields), and what reuse saves is making and unmaking the entities, not parsing, which the prefab cache already saved.
//
//     cmake -B build -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_BUILD_BENCHMARKS=ON
//     cmake --build build --target spawn_bench && ./build/tools/bench/spawn_bench
//
// Three measurements, each with the number of allocations when the build can count them (an optimised build, no sanitizer):
//
//   1. 10,000 x instantiate and destroy a four-entity prefab (a root and three children): the cost of not pooling.
//   2. 10,000 x the same instance reused: switch it off (Release), then re-apply the document to its four entities, place it and
//      switch it on (Acquire): the cost of pooling, with the pool's own bookkeeping left out, which is the favourable reading.
//   3. Destroying 50 roots in a 5,000-entity world, with no hierarchy (the fast path both live games take) and with one (1,250
//      four-entity trees), by the new primitive and by the walk it replaced (OnParentsDestroyed then destroy), to hold the
//      subtree work to account.
//   4. (S27) An EFFECT: Effects::Play of a prefab of a root with an emitter and a lifetime script and a child with another emitter,
//      with the three parameters applied (a tint, a count scale, a lifetime), then its destroy. The card S27 builds no pool
//      unless a one-shot effect costs more than it can pay at 100 effects a second; this is the number it is read against.
//      The particles' own storage is made by the first ParticleSystem::Update of an emitter and is not here.
//   5. (S19) A LEVEL CHANGE in a 5,000-entity world (1,250 four-entity units, the first one tagged PersistOnLoad): the scene reader's
//      Replace, which clears the registry in one call, against its Switch, which keeps the tagged unit and destroys the other 4,996
//      entities one by one (the card S19's risk: a destroy that fires a hook now runs thousands of times). Twenty loads of a ten-entity
//      file into a fresh world each, the world's own construction not timed. A number to read, with no gate.
//
// Release only: a Debug timing measures the checks, not the engine.

#define SUPERSONIC_DEFINE_ALLOCATION_COUNTER
#include "AllocationCounter.hpp"

#include "core/Activation.hpp"
#include "core/ComponentCodec.hpp"
#include "core/Components.hpp"
#include "core/Effects.hpp"
#include "core/EntityIds.hpp"
#include "core/Json.hpp"
#include "core/ParticleSystem.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SceneSwitch.hpp"
#include "core/TransformSystem.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

using Clock = std::chrono::steady_clock;

double millisecondsSince(const Clock::time_point& start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// A root with a collider and a body, and three children that are drawn: the shape of a unit with its parts.
entt::entity buildUnit(entt::registry& registry, const glm::vec3& at) {
    const entt::entity root = registry.create();
    registry.emplace<TagComponent>(root, "Unit");
    registry.emplace<TransformComponent>(root).position = at;
    registry.emplace<MeshComponent>(root, "Cube", "", 24u, 36u);
    registry.emplace<MaterialComponent>(root);
    registry.emplace<RenderableComponent>(root);
    registry.emplace<RigidBodyComponent>(root);
    registry.emplace<BoxColliderComponent>(root);
    for (int part = 0; part < 3; ++part) {
        const entt::entity child = registry.create();
        registry.emplace<TagComponent>(child, "Part");
        registry.emplace<TransformComponent>(child).position = glm::vec3(static_cast<float>(part), 1.0f, 0.0f);
        registry.emplace<MeshComponent>(child, "Sphere", "", 24u, 36u);
        registry.emplace<MaterialComponent>(child);
        registry.emplace<RenderableComponent>(child);
        registry.emplace<HierarchyComponent>(child, root);
    }
    return root;
}

struct Measurement {
    double ms{0.0};
    uint64_t allocations{0};
};

void print(const char* what, const Measurement& m, int iterations) {
    std::printf("  %-52s %9.2f ms   %8.3f us each", what, m.ms, m.ms * 1000.0 / iterations);
    if (Allocations::Countable()) {
        std::printf("   %9llu allocations (%.1f each)", static_cast<unsigned long long>(m.allocations),
                    static_cast<double>(m.allocations) / iterations);
    }
    std::printf("\n");
}

} // namespace

int main() {
    constexpr int kIterations = 10000;
    const std::string path = "spawn_bench_unit.prefab";

    {
        entt::registry maker;
        const entt::entity root = buildUnit(maker, glm::vec3(0.0f));
        const SerializationResult saved = PrefabSerializer::SavePrefab(maker, root, path);
        if (!saved.ok) {
            std::fprintf(stderr, "spawn_bench: %s\n", saved.message.c_str());
            return 1;
        }
    }
    // The parsed document the pool would hold: Acquire re-applies it, element by element.
    Json::Value document;
    {
        std::ifstream in(path);
        std::stringstream text;
        text << in.rdbuf();
        std::string error;
        if (!Json::Parse(text.str(), document, error)) {
            std::fprintf(stderr, "spawn_bench: %s\n", error.c_str());
            return 1;
        }
    }
    const Json::Array& elements = document["Entities"].AsArray();

    std::printf("spawn_bench: a four-entity prefab, %d times each\n", kIterations);
    if (!Allocations::Countable()) std::printf("  (allocations not counted here: %s)\n", Allocations::WhyNotCounted());

    // ---- 1. instantiate and destroy ----
    Measurement fresh;
    {
        entt::registry registry;
        // One warm-up, so the prefab cache holds the parsed document and the pools hold a few entities.
        {
            std::vector<entt::entity> made;
            const entt::entity root = PrefabSerializer::InstantiatePrefab(registry, path, nullptr, EntityIds::kNone, &made);
            TransformSystem::DestroySubtree(registry, root);
        }
        const uint64_t allocationsBefore = Allocations::Count();
        const auto start = Clock::now();
        for (int i = 0; i < kIterations; ++i) {
            const entt::entity root = PrefabSerializer::InstantiatePrefab(registry, path);
            TransformSystem::DestroySubtree(registry, root);
        }
        fresh.ms = millisecondsSince(start);
        fresh.allocations = Allocations::Count() - allocationsBefore;
    }
    print("instantiate + destroy (no pool)", fresh, kIterations);

    // ---- 2. reuse ----
    Measurement reused;
    {
        entt::registry registry;
        std::vector<entt::entity> instance;
        PrefabSerializer::InstantiatePrefab(registry, path, nullptr, EntityIds::kNone, &instance);
        Activation::SetActive(registry, instance.front(), false);
        const uint64_t allocationsBefore = Allocations::Count();
        const auto start = Clock::now();
        for (int i = 0; i < kIterations; ++i) {
            // Acquire: the document re-applied to each of the four entities (what resets the runtime-only fields), the root placed,
            // then switched on in the same step.
            for (size_t e = 0; e < instance.size(); ++e) ComponentCodec::Read(registry, instance[e], elements[e]);
            registry.get<TransformComponent>(instance.front()).position = glm::vec3(static_cast<float>(i), 0.0f, 0.0f);
            Activation::SetActive(registry, instance.front(), true);
            // Release: switched off and kept.
            Activation::SetActive(registry, instance.front(), false);
        }
        reused.ms = millisecondsSince(start);
        reused.allocations = Allocations::Count() - allocationsBefore;
    }
    print("acquire + release (a pool's best case)", reused, kIterations);

    const double ratio = reused.ms > 0.0 ? fresh.ms / reused.ms : 0.0;
    std::printf("  reuse is %.2fx %s than instantiate + destroy; the card builds PrefabPool only at 2.00x or more: %s\n",
                ratio >= 1.0 ? ratio : (ratio > 0.0 ? 1.0 / ratio : 0.0), ratio >= 1.0 ? "faster" : "SLOWER",
                ratio >= 2.0 ? "BUILD IT" : "do not build it");

    // ---- 3. destroying fifty roots in a 5,000-entity world ----
    const auto destroyFifty = [](bool hierarchy, bool oldWalk, int repetitions, Measurement& out) {
        double total = 0.0;
        uint64_t allocations = 0;
        for (int rep = 0; rep < repetitions; ++rep) {
            entt::registry registry;
            std::vector<entt::entity> roots;
            if (hierarchy) {
                for (int unit = 0; unit < 1250; ++unit) roots.push_back(buildUnit(registry, glm::vec3(static_cast<float>(unit), 0.0f, 0.0f)));
            } else {
                for (int i = 0; i < 5000; ++i) {
                    const entt::entity entity = registry.create();
                    registry.emplace<TransformComponent>(entity).position = glm::vec3(static_cast<float>(i), 0.0f, 0.0f);
                    registry.emplace<RigidBodyComponent>(entity);
                    roots.push_back(entity);
                }
            }
            std::vector<entt::entity> doomed;
            for (int i = 0; i < 50; ++i) doomed.push_back(roots[static_cast<size_t>(i) * (roots.size() / 50)]);

            const uint64_t before = Allocations::Count();
            const auto start = Clock::now();
            if (oldWalk) {
                // The path the script engine took before subtrees: promote every child of every parent that is going, then destroy.
                TransformSystem::OnParentsDestroyed(registry, doomed);
                for (const entt::entity entity : doomed) {
                    if (registry.valid(entity)) registry.destroy(entity);
                }
            } else {
                TransformSystem::DestroySubtrees(registry, doomed);
            }
            total += millisecondsSince(start);
            allocations += Allocations::Count() - before;
        }
        out.ms = total;
        out.allocations = allocations;
    };

    constexpr int kRepetitions = 200;
    std::printf("destroying 50 roots in a 5,000-entity world, %d times each\n", kRepetitions);
    Measurement flatOld, flatNew, treeOld, treeNew;
    destroyFifty(false, true, kRepetitions, flatOld);
    destroyFifty(false, false, kRepetitions, flatNew);
    destroyFifty(true, true, kRepetitions, treeOld);
    destroyFifty(true, false, kRepetitions, treeNew);
    print("no hierarchy, the walk it replaced", flatOld, kRepetitions);
    print("no hierarchy, DestroySubtrees (the fast path)", flatNew, kRepetitions);
    print("a hierarchy, the walk it replaced (children SURVIVE)", treeOld, kRepetitions);
    print("a hierarchy, DestroySubtrees (200 entities each go)", treeNew, kRepetitions);

    std::remove(path.c_str());

    // ---- 4. an effect (S27) ----
    const std::string effectPath = "spawn_bench_effect.prefab";
    {
        entt::registry maker;
        const entt::entity root = maker.create();
        maker.emplace<TagComponent>(root, "Spark");
        maker.emplace<TransformComponent>(root);
        auto& burst = maker.emplace<ParticleEmitterComponent>(root);
        burst.maxParticles = 64;
        burst.emitRate = 20.0f;
        burst.particleLifetime = 1.0f;
        burst.bursts = {EmitterBurst{0.0f, 24, 1, 0.1f}};
        auto& script = maker.emplace<ScriptComponent>(root);
        script.scriptName = Effects::kTimedDestroyScript;
        script.isEnabled = true;
        script.parameters.emplace_back(Effects::kLifetimeParameter, 1.0f);
        const entt::entity child = maker.create();
        maker.emplace<TagComponent>(child, "Smoke");
        maker.emplace<TransformComponent>(child);
        maker.emplace<HierarchyComponent>(child, root);
        auto& smoke = maker.emplace<ParticleEmitterComponent>(child);
        smoke.maxParticles = 32;
        smoke.emitRate = 5.0f;
        smoke.particleLifetime = 2.0f;
        const SerializationResult saved = PrefabSerializer::SavePrefab(maker, root, effectPath);
        if (!saved.ok) {
            std::fprintf(stderr, "spawn_bench: %s\n", saved.message.c_str());
            return 1;
        }
    }
    Effects::Parameters parameters;
    parameters.flags = Effects::kApplyColour | Effects::kApplyCountScale | Effects::kApplyLifetime;
    parameters.colour = glm::vec4(1.0f, 0.5f, 0.25f, 0.8f);
    parameters.countScale = 0.5f;
    parameters.lifetime = 0.5f;
    Measurement effect;
    {
        entt::registry registry;
        {
            const entt::entity warm = Effects::Play(registry, effectPath, glm::vec3(0.0f), &parameters, EntityIds::kNone, nullptr);
            TransformSystem::DestroySubtree(registry, warm);
        }
        const uint64_t allocationsBefore = Allocations::Count();
        const auto start = Clock::now();
        for (int i = 0; i < kIterations; ++i) {
            const entt::entity root = Effects::Play(registry, effectPath, glm::vec3(static_cast<float>(i), 0.0f, 0.0f), &parameters, EntityIds::kNone, nullptr);
            TransformSystem::DestroySubtree(registry, root);
        }
        effect.ms = millisecondsSince(start);
        effect.allocations = Allocations::Count() - allocationsBefore;
    }
    std::printf("an effect (S27): Effects::Play of a two-entity prefab with two emitters and a lifetime script, with a tint, a count scale and a lifetime, %d times each\n", kIterations);
    print("Effects::Play + destroy", effect, kIterations);
    const double microseconds = effect.ms * 1000.0 / kIterations;
    constexpr double kGateEffectsPerSecond = 100.0;
    std::printf("  at the card's gate of %.0f one-shot effects a second: %.3f ms a second, %.3f ms of a 60 Hz frame (a pool's best case made the first measurement %.2fx faster)\n",
                kGateEffectsPerSecond, kGateEffectsPerSecond * microseconds / 1000.0, kGateEffectsPerSecond * microseconds / 1000.0 / 60.0, ratio);
    std::remove(effectPath.c_str());

    // 5. (S19) A level change: Replace against Switch.
    {
        constexpr int kUnits = 1250;   // 5,000 entities
        constexpr int kLoads = 20;
        const std::string levelPath = "spawn_bench_level.scene";
        {
            entt::registry source;
            EntityIds::Attach(source);
            for (int i = 0; i < 10; ++i) {
                const entt::entity entity = source.create();
                source.emplace<TagComponent>(entity, "LevelEntity");
                source.emplace<TransformComponent>(entity).position = glm::vec3(static_cast<float>(i), 0.0f, 0.0f);
                EntityIds::Assign(source, entity);
            }
            if (!SceneSerializer::Serialize(source, levelPath).ok) {
                std::fprintf(stderr, "spawn_bench: the level file was not written\n");
                return 1;
            }
        }
        Measurement planned;   // SceneSwitch::MakePlan alone, on the same world (a read: it is the first of the Switch's own steps)
        const auto changeLevel = [&](LoadMode mode, Measurement& out, size_t& left) {
            for (int load = 0; load < kLoads; ++load) {
                entt::registry registry;
                EntityIds::Attach(registry);
                for (int unit = 0; unit < kUnits; ++unit) {
                    const entt::entity root = buildUnit(registry, glm::vec3(static_cast<float>(unit), 0.0f, 0.0f));
                    EntityIds::Assign(registry, root);
                    for (const entt::entity entity : registry.view<HierarchyComponent>()) {
                        if (registry.get<HierarchyComponent>(entity).parent == root) EntityIds::Assign(registry, entity);
                    }
                    if (unit == 0) registry.emplace<PersistOnLoadComponent>(root);
                }
                if (mode == LoadMode::Switch) {
                    const uint64_t planAllocations = Allocations::Count();
                    const auto planStart = Clock::now();
                    const SceneSwitch::Plan plan = SceneSwitch::MakePlan(registry);
                    planned.ms += millisecondsSince(planStart);
                    planned.allocations += Allocations::Count() - planAllocations;
                    if (plan.kept.size() != 4) {
                        std::fprintf(stderr, "spawn_bench: the plan kept %zu entities, not the unit's four\n", plan.kept.size());
                        std::exit(1);
                    }
                }
                const uint64_t allocationsBefore = Allocations::Count();
                const auto start = Clock::now();
                const SerializationResult result = SceneSerializer::Deserialize(registry, levelPath, mode);
                out.ms += millisecondsSince(start);
                out.allocations += Allocations::Count() - allocationsBefore;
                if (!result.ok) {
                    std::fprintf(stderr, "spawn_bench: %s\n", result.message.c_str());
                    std::exit(1);
                }
                left = registry.storage<entt::entity>().free_list();
            }
        };
        Measurement replaced, switched;
        size_t replacedLeft = 0, switchedLeft = 0;
        changeLevel(LoadMode::Replace, replaced, replacedLeft);   // the first of each is not discarded: a load is a one-off, not a steady state
        changeLevel(LoadMode::Switch, switched, switchedLeft);
        std::printf("a level change (S19): a ten-entity file loaded into a world of %d entities, one four-entity unit of them kept by a Switch, %d times each\n", kUnits * 4, kLoads);
        print("Replace (the world is cleared in one call)", replaced, kLoads);
        print("Switch (the other units are destroyed one by one)", switched, kLoads);
        print("  of which SceneSwitch::MakePlan (who stays), measured alone", planned, kLoads);
        std::printf("  the world after: %zu entities by a Replace, %zu by a Switch (the unit that stayed and the file's ten)\n", replacedLeft, switchedLeft);
        const double destroyedEach = (switched.ms - replaced.ms) * 1000.0 / kLoads / static_cast<double>(kUnits * 4 - 4);
        std::printf("  a Switch costs %.2f ms more than a Replace here: %.3f us for each of the %d entities it destroys\n",
                    (switched.ms - replaced.ms) / kLoads, destroyedEach, kUnits * 4 - 4);
        std::remove(levelPath.c_str());
    }
    return 0;
}
