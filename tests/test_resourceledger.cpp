// The ledger of what is resident, the census of who names it and the trim (card HU13). No device: the sources are stand-ins here and the audio engine runs headless.
// The registries that hold GPU memory are test_device's.

#include "TestHarness.hpp"
#include "core/ResourceLedger.hpp"
#include "core/ResourceCensus.hpp"

#include "core/Activation.hpp"
#include "core/Beam.hpp"
#include "core/Components.hpp"
#include "core/Decals.hpp"
#include "core/EffectsWorld.hpp"
#include "core/ScreenOverlay.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace Supersonic;
namespace fs = std::filesystem;

namespace {

// CHECK_EQ speaks numbers only; this one prints the text it got.
#define CHECK_TEXT(got, expected)                                  \
    do {                                                           \
        const std::string _text = (got);                           \
        CHECK_MSG(_text == std::string(expected), "got '" + _text + "'"); \
    } while (false)

ResourceEntry entryOf(ResourceKind kind, const std::string& key, uint64_t bytes, uint64_t lastUse, bool evictable = true) {
    ResourceEntry entry;
    entry.kind = kind;
    entry.key = key;
    entry.path = key;
    entry.bytes = bytes;
    entry.lastUse = lastUse;
    entry.evictable = evictable;
    return entry;
}

std::vector<std::string> planned(const std::vector<ResourceEntry>& entries, const ResourceBudget& budget) {
    std::vector<std::string> keys;
    for (const size_t index : ResourceLedger::PlanEviction(entries, budget)) keys.push_back(entries[index].key);
    return keys;
}

std::string joined(const std::vector<std::string>& keys) {
    std::string out;
    for (const std::string& key : keys) out += (out.empty() ? "" : " ") + key;
    return out;
}

ResourceBudget gpu(uint64_t bytes) {
    ResourceBudget budget;
    budget.gpuBytes = bytes;
    return budget;
}

// A registry stand-in: it holds what it is told, lets an entry go when asked (unless it refuses) and remembers what was touched.
class FakeSource : public ResourceSource {
public:
    std::vector<ResourceEntry> held;
    std::vector<std::string> refuses;
    std::vector<std::string> gone;
    std::vector<std::string> touched;

    void ReportResources(std::vector<ResourceEntry>& out) const override { out.insert(out.end(), held.begin(), held.end()); }
    bool EvictResource(const ResourceEntry& entry) override {
        if (std::find(refuses.begin(), refuses.end(), entry.key) != refuses.end()) return false;
        const auto it = std::find_if(held.begin(), held.end(), [&](const ResourceEntry& e) { return e.key == entry.key; });
        if (it == held.end()) return false;
        held.erase(it);
        gone.push_back(entry.key);
        return true;
    }
    void TouchResource(const ResourceEntry& entry) override { touched.push_back(entry.key); }
};

void testThePlanTakesTheLeastRecentlyUsedUntilThePoolIsWithinBudget() {
    const std::vector<ResourceEntry> entries{
        entryOf(ResourceKind::Texture, "new", 100, 30), entryOf(ResourceKind::Texture, "old", 100, 10),
        entryOf(ResourceKind::Mesh, "middle", 100, 20),
    };
    CHECK_TEXT(joined(planned(entries, gpu(300))), "");       // within: nothing
    CHECK_TEXT(joined(planned(entries, gpu(299))), "old");    // one byte over: one, the oldest
    CHECK_TEXT(joined(planned(entries, gpu(150))), "old middle");
    CHECK_TEXT(joined(planned(entries, gpu(0))), "old middle new");
    // Unlimited is the default, and takes nothing.
    CHECK_TEXT(joined(planned(entries, ResourceBudget{})), "");
    CHECK_TEXT(joined(planned(entries, ResourceBudget::UnloadUnused())), "old middle new");

    // A tie in last use is broken by kind and then key, never by the order the sources reported them.
    const std::vector<ResourceEntry> tied{entryOf(ResourceKind::Mesh, "a", 1, 5), entryOf(ResourceKind::Texture, "z", 1, 5), entryOf(ResourceKind::Texture, "b", 1, 5)};
    CHECK_TEXT(joined(planned(tied, gpu(0))), "b z a");
    const std::vector<ResourceEntry> reversed{tied[2], tied[1], tied[0]};
    CHECK_TEXT(joined(planned(reversed, gpu(0))), "b z a");
}

void testThePlanNeverTakesWhatIsNamedOrCannotBeReadAgain() {
    std::vector<ResourceEntry> entries{
        entryOf(ResourceKind::Texture, "named", 100, 1), entryOf(ResourceKind::Texture, "made", 100, 2, false),
        entryOf(ResourceKind::Texture, "free", 100, 3), entryOf(ResourceKind::Texture, "empty", 0, 0),
    };
    entries[0].references = 1;
    CHECK_TEXT(joined(planned(entries, gpu(0))), "free");   // not the named, not the game's own, not one that holds nothing
    // The control: with nothing naming it, the oldest goes first. A plan that ignored the references would have taken it above.
    entries[0].references = 0;
    CHECK_TEXT(joined(planned(entries, gpu(0))), "named free");
}

void testTheTwoPoolsHaveTheirOwnBudgets() {
    const std::vector<ResourceEntry> entries{
        entryOf(ResourceKind::Texture, "tex", 100, 2), entryOf(ResourceKind::UIImage, "hud", 100, 3),
        entryOf(ResourceKind::AudioClip, "clip", 100, 1),
    };
    ResourceBudget onlyGpu = gpu(0);
    CHECK_TEXT(joined(planned(entries, onlyGpu)), "tex hud");   // a GPU trim drops no sound, however old
    ResourceBudget onlyAudio;
    onlyAudio.audioBytes = 0;
    CHECK_TEXT(joined(planned(entries, onlyAudio)), "clip");
    ResourceBudget roomy;
    roomy.gpuBytes = 200;
    roomy.audioBytes = 100;
    CHECK_TEXT(joined(planned(entries, roomy)), "");
}

void testAMeshesTexturesStayUntilTheMeshGoes() {
    ResourceEntry mesh = entryOf(ResourceKind::Mesh, "model", 100, 20);
    mesh.holdsTextures = {7, 7, 9};
    ResourceEntry skin = entryOf(ResourceKind::Texture, "skin", 100, 10);   // older than the mesh
    skin.id = 7;
    skin.references = 1;   // the mesh
    ResourceEntry shared = entryOf(ResourceKind::Texture, "shared", 100, 5);
    shared.id = 9;
    shared.references = 2;   // the mesh and something else
    const std::vector<ResourceEntry> entries{mesh, skin, shared};
    // The mesh goes first though it is the newer: nothing it holds can go while it stays. Then its own texture; the other is still named.
    CHECK_TEXT(joined(planned(entries, gpu(0))), "model skin");
    CHECK_TEXT(joined(planned(entries, gpu(200))), "model");   // enough with the mesh, and its texture stays

    // A named mesh stays, and so does what it holds.
    std::vector<ResourceEntry> kept = entries;
    kept[0].references = 1;
    CHECK_TEXT(joined(planned(kept, gpu(0))), "");
}

void testTheLedgerCollectsTheNamesAndTrimsThroughItsSources() {
    FakeSource textures;
    textures.held = {entryOf(ResourceKind::Texture, "srgb:a.png", 10, 1), entryOf(ResourceKind::Texture, "srgb:b.png", 20, 2)};
    textures.held[0].path = "a.png";
    textures.held[0].id = 5;
    textures.held[1].path = "./b.png";
    textures.held[1].id = 6;
    FakeSource meshes;
    meshes.held = {entryOf(ResourceKind::Mesh, "file:m.glb", 40, 3)};
    meshes.held[0].path = "m.glb";
    meshes.held[0].id = 2;
    meshes.held[0].holdsTextures = {6};
    FakeSource sounds;
    sounds.held = {entryOf(ResourceKind::AudioClip, "s.wav", 8, 4)};

    ResourceReferences references;
    references.texturePaths["b.png"] = 1;
    references.textureIds[5] = 0;

    ResourceSource* const sources[] = {&textures, &meshes, &sounds};
    const std::vector<ResourceEntry> entries = ResourceLedger::Collect(sources, references);
    CHECK_EQ(entries.size(), size_t{4});
    if (entries.size() == 4) {
        CHECK_EQ(entries[0].references, 0u);
        CHECK_EQ(entries[1].references, 2u);   // the path (written another way) and the resident mesh
        CHECK_EQ(entries[2].references, 0u);
        CHECK_EQ(entries[3].references, 0u);
    }
    const ResourceSummary summary = ResourceLedger::Summarise(entries);
    CHECK_EQ(summary.gpuBytes, uint64_t{70});
    CHECK_EQ(summary.audioBytes, uint64_t{8});
    CHECK_EQ(summary.kinds[0].count, size_t{2});
    CHECK_EQ(summary.kinds[0].unreferenced, size_t{1});
    CHECK_EQ(summary.kinds[0].unreferencedBytes, uint64_t{10});
    CHECK_EQ(summary.kinds[1].bytes, uint64_t{40});

    // The ids and the paths of one holder are not added: a resolved component is both.
    ResourceReferences both;
    both.textureIds[5] = 1;
    both.texturePaths["a.png"] = 1;
    ResourceEntry a = textures.held[0];
    CHECK_EQ(both.Count(a), 1u);
    both.textureIds[5] = 3;
    CHECK_EQ(both.Count(a), 3u);

    const TrimResult result = ResourceLedger::Trim(sources, references, ResourceBudget::UnloadUnused());
    CHECK_EQ(result.evicted.size(), size_t{3});   // the mesh, a.png and the sound; b.png is named
    CHECK_TEXT(joined(textures.gone), "srgb:a.png");
    CHECK_TEXT(joined(meshes.gone), "file:m.glb");
    CHECK_TEXT(joined(sounds.gone), "s.wav");
    CHECK_EQ(result.gpuBytesFreed, uint64_t{50});
    CHECK_EQ(result.audioBytesFreed, uint64_t{8});
    CHECK_EQ(result.gpuBytesAfter, uint64_t{20});
    CHECK_EQ(result.audioBytesAfter, uint64_t{0});
    CHECK(!result.withinBudget);   // b.png cannot go and the budget was nothing
    CHECK_TEXT(joined(textures.touched), "srgb:b.png");   // the named one is used now

    // A source that refuses keeps its entry and is not counted; what a refused mesh holds stays with it.
    FakeSource stubborn;
    stubborn.held = {entryOf(ResourceKind::Mesh, "stays", 40, 1), entryOf(ResourceKind::Texture, "its skin", 10, 2)};
    stubborn.held[0].holdsTextures = {1};
    stubborn.held[1].id = 1;
    stubborn.refuses = {"stays"};
    ResourceSource* const one[] = {&stubborn};
    const TrimResult refused = ResourceLedger::Trim(one, ResourceReferences{}, ResourceBudget::UnloadUnused());
    CHECK_EQ(refused.evicted.size(), size_t{0});
    CHECK_EQ(refused.gpuBytesFreed, uint64_t{0});
    CHECK_EQ(refused.gpuBytesAfter, uint64_t{50});
    CHECK(!refused.withinBudget);

    // And the order of uses is one order.
    const uint64_t first = ResourceLedger::NextUseStamp();
    CHECK(ResourceLedger::NextUseStamp() > first);
}

fs::path scratch() {
    const fs::path dir = fs::temp_directory_path() / "supersonic_resourceledger";
    fs::create_directories(dir);
    return dir;
}

uint32_t idCount(const std::unordered_map<uint32_t, uint32_t>& map, uint32_t id) {
    const auto it = map.find(id);
    return it == map.end() ? 0 : it->second;
}

uint32_t pathCount(const std::unordered_map<std::string, uint32_t>& map, const std::string& path) {
    const auto it = map.find(path);
    return it == map.end() ? 0 : it->second;
}

void testTheCensusNamesEveryHolder() {
    const std::string cue = (scratch() / "c.cue").generic_string();
    std::ofstream(cue) << "{\"Clips\": [\"sfx/from_cue.wav\"]}";

    entt::registry registry;
    const entt::entity drawn = registry.create();
    RenderableComponent& renderable = registry.emplace<RenderableComponent>(drawn);
    renderable.albedoTextureID = 5;
    renderable.normalTextureID = 6;
    renderable.ormTextureID = 7;
    renderable.overlayTextureID = 8;
    renderable.glossTextureID = 9;
    renderable.meshID = 3;
    MaterialComponent& material = registry.emplace<MaterialComponent>(drawn);
    material.albedoTexturePath = "art/a.png";
    material.overlayTexturePath = "./art/o.png";   // the Bulk tier, written another way
    registry.emplace<MeshComponent>(drawn).filePath = "models/m.glb";
    LodStateComponent& lodState = registry.emplace<LodStateComponent>(drawn);
    lodState.levels.push_back({10.0f, 12, false});
    registry.emplace<LodComponent>(drawn).levels.push_back({"models/far.glb", 20.0f});

    const entt::entity effects = registry.create();
    ParticleEmitterComponent& emitter = registry.emplace<ParticleEmitterComponent>(effects);
    emitter.textureID = 10;
    emitter.quadMeshID = 4;
    emitter.texturePath = "art/p.png";
    BeamComponent& beam = registry.emplace<BeamComponent>(effects);
    beam.textureID = 11;
    beam.quadMeshID = 4;

    const entt::entity speaker = registry.create();
    AudioSourceComponent& source = registry.emplace<AudioSourceComponent>(speaker);
    source.soundFile = "sfx/s.wav";
    source.cue = cue;
    registry.emplace<UIImageComponent>(speaker).path = "ui/i.png";

    // A switched-off entity still holds what it names: it may be switched on again.
    const entt::entity off = registry.create();
    registry.emplace<RenderableComponent>(off).albedoTextureID = 15;
    Activation::SetActive(registry, off, false);

    DecalSpawn spawn;
    spawn.size = 1.0f;
    CHECK(DecalPool::For(registry).Spawn(registry, spawn));
    DecalPool& decals = DecalPool::For(registry);
    CHECK_EQ(decals.Looks().size(), size_t{1});
    decals.quadMeshID = 4;
    decals.Looks().front().albedoTextureID = 13;

    entt::registry& effectsRegistry = EffectsWorld::For(registry).Registry();
    const entt::entity spark = effectsRegistry.create();
    effectsRegistry.emplace<ParticleEmitterComponent>(spark).textureID = 14;
    effectsRegistry.get<ParticleEmitterComponent>(spark).texturePath = "fx/q.png";

    ScreenOverlay overlay;
    ScreenOverlay::Quad quad;
    quad.texture = "overlay/v.png";
    overlay.Add(quad);
    registry.ctx().insert_or_assign<ScreenOverlay*>(&overlay);

    const ResourceReferences references = ResourceCensus::Collect(registry);
    for (const uint32_t id : {5u, 6u, 7u, 8u, 9u, 10u, 11u, 13u, 14u, 15u}) CHECK_MSG(idCount(references.textureIds, id) == 1, std::to_string(id));
    CHECK_EQ(idCount(references.meshIds, 3), 1u);
    CHECK_EQ(idCount(references.meshIds, 12), 1u);
    CHECK_EQ(idCount(references.meshIds, 4), 3u);   // the emitter, the beam and the decals' quad
    for (const char* path : {"art/a.png", "art/o.png", "art/p.png", "fx/q.png", "overlay/v.png"}) CHECK_MSG(pathCount(references.texturePaths, path) == 1, path);
    CHECK_EQ(pathCount(references.meshPaths, "models/m.glb"), 1u);
    CHECK_EQ(pathCount(references.meshPaths, "models/far.glb"), 1u);
    CHECK_EQ(pathCount(references.imagePaths, "ui/i.png"), 1u);
    CHECK_EQ(pathCount(references.clipPaths, "sfx/s.wav"), 1u);
    CHECK_EQ(pathCount(references.clipPaths, "sfx/from_cue.wav"), 1u);

    // The control: what is destroyed holds nothing. A census that answered from a cache, or counted everything it ever saw, fails here.
    registry.destroy(drawn);
    registry.destroy(speaker);
    const ResourceReferences after = ResourceCensus::Collect(registry);
    CHECK_EQ(idCount(after.textureIds, 5), 0u);
    CHECK_EQ(idCount(after.meshIds, 3), 0u);
    CHECK_EQ(pathCount(after.texturePaths, "art/a.png"), 0u);
    CHECK_EQ(pathCount(after.meshPaths, "models/m.glb"), 0u);
    CHECK_EQ(pathCount(after.clipPaths, "sfx/s.wav"), 0u);
    CHECK_EQ(idCount(after.textureIds, 10), 1u);
}

void runTests() {
    testThePlanTakesTheLeastRecentlyUsedUntilThePoolIsWithinBudget();
    testThePlanNeverTakesWhatIsNamedOrCannotBeReadAgain();
    testTheTwoPoolsHaveTheirOwnBudgets();
    testAMeshesTexturesStayUntilTheMeshGoes();
    testTheLedgerCollectsTheNamesAndTrimsThroughItsSources();
    testTheCensusNamesEveryHolder();
}

}  // namespace

TEST_MAIN("test_resourceledger", 40)
