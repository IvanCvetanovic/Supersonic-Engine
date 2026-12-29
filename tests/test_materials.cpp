// Regression tests for shared material assets.
//
// Materials used to be authored per entity: every object carried its own copy
// of the same numbers, and retuning a look meant editing each one by hand with
// no way to tell which were meant to match.
//
// The failure modes of the fix are all quiet. A scene that saves the resolved
// numbers but not the asset link silently detaches every entity the first time
// it is saved. A "make unique" that drops the link without copying the values
// first visibly changes the object it was supposed to leave alone. And a broken
// path that is retried every frame turns one typo into a per-frame disk hit.

#include "TestHarness.hpp"
#include <limits>
#include <cmath>
#include "core/AssetWatcher.hpp"
#include "core/Components.hpp"
#include "core/Light2D.hpp"
#include "core/AssetVersion.hpp"
#include "core/MaterialLibrary.hpp"
#include "core/MaterialSystem.hpp"
#include "core/RenderSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SoilBlend.hpp"
#include "core/ScreenOverlay.hpp"
#include "renderer/FogHeight.hpp"
#include "renderer/MaterialSetLedger.hpp"
#include "renderer/SurfaceContract.hpp"
#include "renderer/SurfaceShaders.hpp"
#include "SpirvFixtures.hpp"
#include "renderer/TextureRegistry.hpp"
#include "renderer/VulkanPipeline.hpp"
#include "renderer/SceneLimits.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace Supersonic;

static const std::string kDir = "test_materials_tmp";
static const std::string kPathA = kDir + "/A.material";
static const std::string kPathB = kDir + "/B.material";

static void cleanup() {
    std::error_code ec;
    std::filesystem::remove_all(kDir, ec);
}

static MaterialAsset makeAsset(const std::string& name, float roughness) {
    MaterialAsset asset;
    asset.name = name;
    asset.roughness = roughness;
    asset.metallic = 0.25f;
    asset.ao = 0.75f;
    asset.albedoColor = glm::vec4(0.2f, 0.4f, 0.6f, 1.0f);
    asset.albedoTexturePath = "assets/textures/uv_grid.png";
    return asset;
}

static entt::entity makeEntity(entt::registry& registry, const std::string& tag) {
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, tag);
    registry.emplace<TransformComponent>(entity);
    registry.emplace<MaterialComponent>(entity);
    return entity;
}

static void testTextRoundTrip() {
    const MaterialAsset original = makeAsset("Brass", 0.31f);
    const std::string text = MaterialLibrary::Serialize(original);

    MaterialAsset restored;
    std::string error;
    CHECK_MSG(MaterialLibrary::Deserialize(text, restored, error), error);

    CHECK_MSG(restored.name == "Brass", restored.name);
    CHECK_NEAR(restored.roughness, 0.31f);
    CHECK_NEAR(restored.metallic, 0.25f);
    CHECK_NEAR(restored.ao, 0.75f);
    CHECK_NEAR(restored.albedoColor.z, 0.6f);
    CHECK_MSG(restored.albedoTexturePath == "assets/textures/uv_grid.png", restored.albedoTexturePath);
}

static void testANonFiniteValueIsWrittenAsANumber() {
    // A roughness typed past its range, or written by a script, was serialised
    // as "nan" - which the reader refuses, so every entity sharing the
    // material lost it at the next load. The writer holds the same backstop
    // the scene writer does: NaN is written as 0, infinity as the largest
    // finite float, and every finite value exactly as before.
    MaterialAsset original = makeAsset("Rough", 0.31f);
    original.roughness = std::numeric_limits<float>::quiet_NaN();
    original.albedoColor.y = std::numeric_limits<float>::infinity();
    const std::string text = MaterialLibrary::Serialize(original);
    CHECK_MSG(text.find("nan") == std::string::npos && text.find("inf") == std::string::npos,
              "nothing a reader refuses is written");

    MaterialAsset restored;
    std::string error;
    CHECK_MSG(MaterialLibrary::Deserialize(text, restored, error), error);
    CHECK(std::isfinite(restored.roughness) && std::isfinite(restored.albedoColor.y));
    CHECK_NEAR(restored.metallic, 0.25f);
}

static void testAMaterialFromANewerBuildIsRefused() {
    // The policy a scene load follows: a file written by a build that knows
    // more than this one is refused with a message, rather than read with the
    // parts this build does not understand dropped and saved back without them.
    std::string text = MaterialLibrary::Serialize(makeAsset("Future", 0.5f));
    const std::string current = "\"Version\": " + std::to_string(AssetVersion::kMaterial);
    const auto at = text.find(current);
    CHECK_MSG(at != std::string::npos, "the writer stamps the current version");
    text.replace(at, current.size(), "\"Version\": " + std::to_string(AssetVersion::kMaterial + 7));

    MaterialAsset out;
    std::string error;
    CHECK_MSG(!MaterialLibrary::Deserialize(text, out, error), "a newer format is refused");
    CHECK_MSG(error.find("newer build") != std::string::npos, error);
}

static void testGarbageIsRejected() {
    MaterialAsset out;
    std::string error;
    CHECK_MSG(!MaterialLibrary::Deserialize("not json", out, error), "garbage must not parse");
    CHECK_MSG(!MaterialLibrary::Deserialize("[1, 2, 3]", out, error), "an array is not a material");
    CHECK_MSG(!error.empty(), "and the failure must say why");
}

static void testCreateAndReload() {
    cleanup();
    MaterialLibrary library;

    const uint32_t id = library.Create(kPathA, makeAsset("Copper", 0.6f));
    CHECK_MSG(id != MaterialLibrary::kInvalidMaterial, "Create must write the file and cache it");
    CHECK_MSG(std::filesystem::exists(kPathA), "and the file must actually be on disk");

    // A second library, as a fresh session would see it.
    MaterialLibrary reopened;
    const uint32_t reloaded = reopened.Acquire(kPathA);
    CHECK_MSG(reloaded != MaterialLibrary::kInvalidMaterial, "the written asset must load back");

    const MaterialAsset* asset = reopened.Get(reloaded);
    CHECK_MSG(asset != nullptr, "and resolve to an asset");
    if (asset) {
        CHECK_MSG(asset->name == "Copper", asset->name);
        CHECK_NEAR(asset->roughness, 0.6f);
    }
    cleanup();
}

static void testAcquireIsCachedAndMissesAreToo() {
    cleanup();
    MaterialLibrary library;
    library.Create(kPathA, makeAsset("Copper", 0.6f));

    const uint32_t first = library.Acquire(kPathA);
    CHECK_EQ(library.Acquire(kPathA), first);
    CHECK_EQ(library.Size(), size_t{1});

    // A path that does not exist must be remembered as a miss, or a typo in a
    // scene file becomes a disk read every frame for as long as it is loaded.
    CHECK_EQ(library.Acquire(kDir + "/nope.material"), MaterialLibrary::kInvalidMaterial);
    CHECK_EQ(library.Acquire(kDir + "/nope.material"), MaterialLibrary::kInvalidMaterial);
    CHECK_EQ(library.Size(), size_t{2});
    CHECK_MSG(library.Get(MaterialLibrary::kInvalidMaterial) == nullptr,
              "an invalid id must not index the entry list");
    cleanup();
}

static void testOneEditReachesEveryUser() {
    // The entire point of the feature.
    cleanup();
    MaterialLibrary library;
    library.Create(kPathA, makeAsset("Shared", 0.5f));

    entt::registry registry;
    const auto a = makeEntity(registry, "A");
    const auto b = makeEntity(registry, "B");

    CHECK(MaterialSystem::Assign(registry, a, library, kPathA));
    CHECK(MaterialSystem::Assign(registry, b, library, kPathA));

    MaterialAsset* asset = library.Get(library.Acquire(kPathA));
    CHECK_MSG(asset != nullptr, "the shared asset must resolve");
    if (!asset) { cleanup(); return; }

    asset->roughness = 0.9f;
    asset->albedoColor = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
    MaterialSystem::Sync(registry, library);

    CHECK_NEAR(registry.get<MaterialComponent>(a).roughness, 0.9f);
    CHECK_NEAR(registry.get<MaterialComponent>(b).roughness, 0.9f);
    CHECK_NEAR(registry.get<MaterialComponent>(b).albedoColor.x, 1.0f);
    cleanup();
}

static void testUnlinkedEntitiesAreNotTouched() {
    cleanup();
    MaterialLibrary library;
    library.Create(kPathA, makeAsset("Shared", 0.5f));

    entt::registry registry;
    const auto linked = makeEntity(registry, "Linked");
    const auto ownIt = makeEntity(registry, "Own");
    registry.get<MaterialComponent>(ownIt).roughness = 0.11f;

    CHECK(MaterialSystem::Assign(registry, linked, library, kPathA));
    MaterialSystem::Sync(registry, library);

    CHECK_NEAR(registry.get<MaterialComponent>(ownIt).roughness, 0.11f);
    CHECK_NEAR(registry.get<MaterialComponent>(linked).roughness, 0.5f);
    cleanup();
}

static void testMakeUniqueKeepsTheLook() {
    cleanup();
    MaterialLibrary library;
    library.Create(kPathA, makeAsset("Shared", 0.42f));

    entt::registry registry;
    const auto entity = makeEntity(registry, "Thing");
    CHECK(MaterialSystem::Assign(registry, entity, library, kPathA));
    MaterialSystem::Sync(registry, library);

    MaterialSystem::MakeUnique(registry, entity, library);

    const auto& material = registry.get<MaterialComponent>(entity);
    CHECK_MSG(material.materialPath.empty(), "the link must be gone");
    CHECK_MSG(std::fabs(material.roughness - 0.42f) < 1e-4f,
              "but the appearance must not change - that is what makes it safe to press");

    // And it must now be immune to further edits of the asset.
    MaterialAsset* asset = library.Get(library.Acquire(kPathA));
    if (asset) asset->roughness = 0.99f;
    MaterialSystem::Sync(registry, library);
    CHECK_NEAR(registry.get<MaterialComponent>(entity).roughness, 0.42f);
    cleanup();
}

static void testMissingAssetLeavesTheEntityAlone() {
    cleanup();
    MaterialLibrary library;

    entt::registry registry;
    const auto entity = makeEntity(registry, "Thing");
    registry.get<MaterialComponent>(entity).roughness = 0.23f;
    registry.get<MaterialComponent>(entity).materialPath = kDir + "/gone.material";

    MaterialSystem::Sync(registry, library);

    CHECK_NEAR(registry.get<MaterialComponent>(entity).roughness, 0.23f);
    CHECK_MSG(!MaterialSystem::Assign(registry, entity, library, kDir + "/gone.material"),
              "assigning a missing asset must fail rather than silently linking to nothing");
    cleanup();
}

static void testSceneKeepsTheLinkNotJustTheValues() {
    // A scene that stored only the resolved numbers would detach every entity
    // from its material the first time it was saved - and nothing would look
    // wrong until someone edited the asset and nothing moved.
    cleanup();
    MaterialLibrary library;
    library.Create(kPathA, makeAsset("Shared", 0.5f));

    entt::registry registry;
    const auto entity = makeEntity(registry, "Thing");
    CHECK(MaterialSystem::Assign(registry, entity, library, kPathA));

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find(kPathA) != std::string::npos,
              "the asset path must appear in the saved scene");

    CHECK(SceneSerializer::DeserializeFromString(registry, text).ok);

    bool found = false;
    for (auto e : registry.view<MaterialComponent>()) {
        found = true;
        CHECK_MSG(registry.get<MaterialComponent>(e).materialPath == kPathA,
                  "the link must survive a save and load");
    }
    CHECK_MSG(found, "the entity must survive too");
    cleanup();
}

static void testAssignSwitchesBetweenAssets() {
    cleanup();
    MaterialLibrary library;
    library.Create(kPathA, makeAsset("A", 0.2f));
    library.Create(kPathB, makeAsset("B", 0.8f));

    entt::registry registry;
    const auto entity = makeEntity(registry, "Thing");

    CHECK(MaterialSystem::Assign(registry, entity, library, kPathA));
    MaterialSystem::Sync(registry, library);
    CHECK_NEAR(registry.get<MaterialComponent>(entity).roughness, 0.2f);

    CHECK(MaterialSystem::Assign(registry, entity, library, kPathB));
    MaterialSystem::Sync(registry, library);
    CHECK_NEAR(registry.get<MaterialComponent>(entity).roughness, 0.8f);
    cleanup();
}

static void testSaveWritesEdits() {
    cleanup();
    MaterialLibrary library;
    const uint32_t id = library.Create(kPathA, makeAsset("Original", 0.3f));

    MaterialAsset* asset = library.Get(id);
    CHECK_MSG(asset != nullptr, "the created asset must resolve");
    if (asset) {
        asset->roughness = 0.77f;
        asset->name = "Edited";
    }
    CHECK(library.Save(id));

    MaterialLibrary reopened;
    const MaterialAsset* reloaded = reopened.Get(reopened.Acquire(kPathA));
    CHECK_MSG(reloaded != nullptr, "the saved asset must load back");
    if (reloaded) {
        CHECK_NEAR(reloaded->roughness, 0.77f);
        CHECK_MSG(reloaded->name == "Edited", reloaded->name);
    }
    cleanup();
}

// A glTF says what its surface looks like and the engine threw all of it away:
// GltfLoader resolved the base colour, the factors and the texture path, and
// MeshRegistry::Acquire copied the vertices and indices out of the submesh and
// dropped the wrapper holding the rest. A model describing rough gold with a
// texture on it arrived as untextured white plastic.
static void testAnImportedMaterialReachesTheComponent() {
    MeshMaterial imported;
    imported.present = true;
    imported.baseColor = glm::vec4(1.0f, 0.78f, 0.34f, 1.0f);
    imported.roughness = 0.22f;
    imported.metallic = 0.95f;
    imported.albedoTexturePath = "assets/textures/uv_grid.png";
    imported.normalTexturePath = "assets/textures/tiles_normal.png";
    imported.ormTexturePath = "assets/textures/rust_orm.png";
    imported.emissiveColor = glm::vec3(0.0f, 1.0f, 0.5f);
    imported.emissiveStrength = 4.0f;
    imported.transparent = true;
    imported.alphaCutoff = 0.5f;

    MaterialComponent component;
    component.ao = 0.35f;   // authored, and not something glTF carries as a factor
    MaterialSystem::ApplyImportedMaterial(imported, component);

    CHECK(component.albedoColor.r > 0.99f && component.albedoColor.g > 0.77f);
    CHECK(component.roughness == 0.22f);
    CHECK(component.metallic == 0.95f);
    CHECK(component.albedoTexturePath == "assets/textures/uv_grid.png");
    CHECK_MSG(component.normalTexturePath == "assets/textures/tiles_normal.png",
              "the renderer has had a normal-map slot since normal mapping shipped, "
              "and the importer never filled it");

    CHECK_MSG(component.ormTexturePath == "assets/textures/rust_orm.png",
              "and the packed occlusion/roughness/metallic map must arrive too - "
              "a glTF that says a surface is worn in places said so in a texture");
    CHECK(component.emissiveStrength == 4.0f);
    CHECK(component.transparent);
    CHECK(component.alphaCutoff == 0.5f);
    CHECK_MSG(component.ao == 0.35f,
              "glTF carries occlusion as a texture, not a factor, so an authored "
              "ao must survive an import rather than being reset to a default");
}

// A file that names no material must not blank a material somebody authored.
// This is the difference between "the file said white" and "the file said
// nothing", and it is why MeshMaterial carries `present` at all - every
// procedural primitive in the engine goes through the same path.
static void testAFileThatSaysNothingChangesNothing() {
    MaterialComponent component;
    component.albedoColor = glm::vec4(0.2f, 0.4f, 0.9f, 1.0f);
    component.roughness = 0.11f;
    component.albedoTexturePath = "assets/textures/turret.png";
    component.materialPath = "assets/materials/Turret.material";

    MaterialSystem::ApplyImportedMaterial(MeshMaterial{}, component);

    CHECK(component.albedoColor.b > 0.89f);
    CHECK(component.roughness == 0.11f);
    CHECK(component.albedoTexturePath == "assets/textures/turret.png");
    CHECK_MSG(component.materialPath == "assets/materials/Turret.material",
              "a cube must not detach an entity from its shared material");
}

// Importing describes THIS entity's surface, so a linked entity is detached
// rather than having the shared asset silently rewritten underneath every other
// entity using it.
static void testImportingDetachesFromASharedAsset() {
    MeshMaterial imported;
    imported.present = true;
    imported.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f);

    MaterialComponent component;
    component.materialPath = "assets/materials/Shared.material";
    component.warnedMissingAsset = true;

    MaterialSystem::ApplyImportedMaterial(imported, component);

    CHECK_MSG(component.materialPath.empty(),
              "an imported material is the entity's own, not a shared asset");
    CHECK(!component.warnedMissingAsset);
}

// glTF alphaMode MASK is a request for a hard edge, not for a place in the
// sorted blend. Mapping it onto `transparent` is what makes foliage sort
// against itself: one leaf card in front of another composites in whichever
// order the distance sort picked, and it flickers as the camera moves.
static void testMaskBecomesACutoffAndNotTransparency() {
    MeshMaterial masked;
    masked.present = true;
    masked.alphaCutoff = 0.5f;
    masked.transparent = false;

    MaterialComponent component;
    MaterialSystem::ApplyImportedMaterial(masked, component);

    CHECK_MSG(component.alphaCutoff == 0.5f, "MASK must arrive as a cutoff");
    CHECK_MSG(!component.transparent,
              "a cutout surface stays opaque: it writes depth and needs no sorting");
}

// BLEND is the other request, and must not turn into a cutoff.
static void testBlendStaysTransparentWithNoCutoff() {
    MeshMaterial blended;
    blended.present = true;
    blended.transparent = true;
    blended.alphaCutoff = 0.0f;

    MaterialComponent component;
    component.alphaCutoff = 0.9f;   // whatever was there before
    MaterialSystem::ApplyImportedMaterial(blended, component);

    CHECK(component.transparent);
    CHECK_MSG(component.alphaCutoff == 0.0f,
              "importing BLEND must clear a cutoff, not leave the old one behind");
}

// Nothing about a material asset may be lost by a save and a reload, and the
// packed map is the newest field - the one a writer is most likely to have
// been forgotten in while the reader was updated, which round-trips as a
// silent reset to no map.
static void testAPackedMapSurvivesTheAssetRoundTrip() {
    MaterialAsset asset;
    asset.name = "Worn Steel";
    asset.albedoTexturePath = "assets/textures/steel.png";
    asset.normalTexturePath = "assets/textures/steel_normal.png";
    asset.ormTexturePath = "assets/textures/steel_orm.png";
    asset.occlusionStrength = 0.0f;

    MaterialAsset restored;
    std::string error;
    CHECK_MSG(MaterialLibrary::Deserialize(MaterialLibrary::Serialize(asset), restored, error),
              error);
    CHECK_MSG(restored.ormTexturePath == "assets/textures/steel_orm.png",
              restored.ormTexturePath);
    CHECK_MSG(restored.occlusionStrength == 0.0f,
              "the strength decides whether red is occlusion, and zero is the "
              "value a default-on-absent bug hands back as one");

    // And a file written before the field existed reads as no map, which is
    // the surface it always was rather than a checkerboard.
    MaterialAsset old;
    CHECK_MSG(MaterialLibrary::Deserialize(
                  "{\"Material\": \"Old\", \"Roughness\": 0.3}", old, error), error);
    CHECK_MSG(old.ormTexturePath.empty(), "an absent packed map is no map");
    CHECK_NEAR(old.occlusionStrength, 1.0f);
    CHECK_NEAR(old.roughness, 0.3f);
}

// Writes raw text, so a test can put something on disk that the library did
// not produce - including something that does not parse.
static void writeRaw(const std::string& path, const std::string& text) {
    std::filesystem::create_directories(kDir);
    std::ofstream file(path, std::ios::trunc);
    file << text;
}

// Filesystem write times are coarse, so a test that depends on a file looking
// CHANGED needs a write time that differs. Waiting for the clock to tick cost 1.1
// seconds a time; moving the write time costs nothing and is exact. See
// test_assetwatcher for the same reasoning.
static void moveWriteTime(const std::string& path, int seconds) {
    std::error_code ec;
    const auto current = std::filesystem::last_write_time(path, ec);
    if (!ec) {
        std::filesystem::last_write_time(path, current + std::chrono::seconds(seconds), ec);
    }
}

// THE SPRITE-ONLY SPECIALISATION (VulkanPipelineOptions::spritesOnly): constant 0 of the scene fragment shader, which a
// pipeline sets to fold in "every draw is unlit". It must be spelled the way the pipeline's specialisation entry says
// (constant id 0, a bool), default false (the shader as it always was), and it must widen only the unlit test: the
// unlit block it leads into is the code a sprite, a particle, a halo and a shadow blob always took.
static void testTheSpriteOnlySpecialisationIsConstantZeroAndOnlyWidensTheUnlitTest() {
    std::ifstream file("assets/shaders/shader.frag");
    CHECK_MSG(file.good(), "shader.frag must be readable from the working directory");
    if (!file.good()) return;
    const std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto squeezed = [](std::string text) {
        text.erase(std::remove_if(text.begin(), text.end(),
                                  [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }),
                   text.end());
        return text;
    };
    // The code, without its comments: a comment may name the constant as it likes.
    std::string code;
    for (size_t i = 0; i < source.size();) {
        if (source.compare(i, 2, "//") == 0) {
            while (i < source.size() && source[i] != '\n') ++i;
        } else {
            code += source[i++];
        }
    }
    const std::string flat = squeezed(code);
    CHECK_MSG(flat.find("layout(constant_id=0)constboolSPRITES_ONLY=false;") != std::string::npos,
              "constant 0 must be a bool named SPRITES_ONLY whose default is false");
    CHECK_MSG(flat.find("if(SPRITES_ONLY||(instances[fragInstance].flags&FLAG_UNLIT)!=0){") != std::string::npos,
              "the constant must only widen the unlit test");
    // Nowhere else is it read: a second use would be a second behaviour behind one switch.
    size_t uses = 0;
    for (size_t at = flat.find("SPRITES_ONLY"); at != std::string::npos; at = flat.find("SPRITES_ONLY", at + 1)) ++uses;
    CHECK_EQ(uses, size_t{2});

    // And the committed blob is the one this source makes: it names the constant (SPIR-V keeps the name of a specialisation
    // constant), so a source edited without recompiling frag.spv is caught here.
    std::ifstream blobFile("assets/shaders/frag.spv", std::ios::binary);
    CHECK_MSG(blobFile.good(), "frag.spv must be readable from the working directory");
    if (blobFile.good()) {
        const std::string blob((std::istreambuf_iterator<char>(blobFile)), std::istreambuf_iterator<char>());
        CHECK_MSG(blob.find("SPRITES_ONLY") != std::string::npos, "frag.spv must carry the specialisation constant (recompile it)");
    }
}

static std::string withoutComments(const std::string& path);

// The members `block` (from `opens` to `closes` of `text`) declares, in order, as `member` picks them out.
static std::vector<std::string> blockMembers(const std::string& text, const std::string& opens, const std::string& closes, const std::regex& member) {
    const size_t from = text.find(opens);
    const size_t to = from == std::string::npos ? std::string::npos : text.find(closes, from);
    std::vector<std::string> names;
    if (to == std::string::npos) return names;
    const std::string block = text.substr(from + opens.size(), to - from - opens.size());
    for (auto it = std::sregex_iterator(block.begin(), block.end(), member); it != std::sregex_iterator(); ++it) names.push_back((*it)[1].str());
    return names;
}

static std::vector<std::string> sceneBlockMembersOfTheInclude() {
    return blockMembers(withoutComments("assets/shaders/scene_ubo.glsl"), "uniform UniformBufferObject {", "} ubo;",
                        std::regex("\\b(\\w+)\\s*(\\[[^\\]]*\\])?\\s*;"));
}

// THE SCENE BLOCK'S TAIL (HK7). A uniform block mismatch is not a validation error, it is wrong numbers, and the blobs in assets/shaders are made by
// another machine than the C++. So: every committed blob that declares the block names its members with their offsets, and each must be at the offset
// C++ writes it at, and it declares every member the include declares: a blob built before the include grew is one to build again (shader batch W6-1 is
// the first that grew it, with the mist's and the surface clock's members). A member moved is caught here.
static void testTheCommittedShadersReadTheSceneBlockWhereCppWritesIt() {
    const std::map<std::string, size_t> cpp = {
        {"view", offsetof(UniformBufferObject, view)},
        {"proj", offsetof(UniformBufferObject, proj)},
        {"cascadeViewProj", offsetof(UniformBufferObject, cascadeViewProj)},
        {"cascadeSplits", offsetof(UniformBufferObject, cascadeSplits)},
        {"cascadeTexelWorld", offsetof(UniformBufferObject, cascadeTexelWorld)},
        {"cameraPosition", offsetof(UniformBufferObject, cameraPosition)},
        {"ambientColor", offsetof(UniformBufferObject, ambientColor)},
        {"ambientGround", offsetof(UniformBufferObject, ambientGround)},
        {"lightCount", offsetof(UniformBufferObject, lightCount)},
        {"spotViewProj", offsetof(UniformBufferObject, spotViewProj)},
        {"fogColorAndDensity", offsetof(UniformBufferObject, fogColorAndDensity)},
        {"clusterParams", offsetof(UniformBufferObject, clusterParams)},
        {"environmentParams", offsetof(UniformBufferObject, environmentParams)},
        {"fogHeight", offsetof(UniformBufferObject, fogHeight)},
        {"surfaceClock", offsetof(UniformBufferObject, surfaceClock)},
        {"spotViewProjHi", offsetof(UniformBufferObject, spotViewProjHi)},
    };
    // HK7's member is after everything the blobs declared before it, and std140 puts a vec4 on 16 bytes.
    CHECK_MSG(offsetof(UniformBufferObject, fogHeight) >= offsetof(UniformBufferObject, environmentParams) + 16,
              "the mist's numbers are appended at the end of the block");
    CHECK_EQ(offsetof(UniformBufferObject, fogHeight) % 16, size_t{0});

    const size_t included = sceneBlockMembersOfTheInclude().size();
    CHECK_MSG(included >= 13, "the include's block was read: " + std::to_string(included));
    size_t blobs = 0, members = 0, wrong = 0;
    std::string where;
    for (const auto& entry : std::filesystem::directory_iterator("assets/shaders")) {
        if (entry.path().extension() != ".spv") continue;
        std::ifstream file(entry.path(), std::ios::binary);
        const std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        std::vector<uint32_t> words(bytes.size() / 4);
        std::memcpy(words.data(), bytes.data(), words.size() * 4);
        // OpName (5), OpMemberName (6) and OpMemberDecorate (72) with the Offset decoration (35), for the type named UniformBufferObject.
        std::map<uint32_t, std::string> types;
        std::map<std::pair<uint32_t, uint32_t>, std::string> names;
        std::map<std::pair<uint32_t, uint32_t>, uint32_t> offsets;
        const auto text = [&](size_t from, size_t to) {
            const char* begin = reinterpret_cast<const char*>(words.data() + from);
            return std::string(begin, ::strnlen(begin, (to - from) * 4));
        };
        for (size_t i = 5; i < words.size();) {
            const uint32_t count = words[i] >> 16, op = words[i] & 0xffff;
            if (count == 0 || i + count > words.size()) break;
            if (op == 5 && count > 2) types[words[i + 1]] = text(i + 2, i + count);
            if (op == 6 && count > 3) names[{words[i + 1], words[i + 2]}] = text(i + 3, i + count);
            if (op == 72 && count > 4 && words[i + 3] == 35) offsets[{words[i + 1], words[i + 2]}] = words[i + 4];
            i += count;
        }
        for (const auto& [id, type] : types) {
            if (type != "UniformBufferObject") continue;
            size_t declared = 0;
            for (const auto& [key, name] : names) {
                if (key.first != id) continue;
                ++declared;
                const auto found = cpp.find(name);
                const auto at = offsets.find(key);
                if (found == cpp.end() || at == offsets.end() || at->second != found->second) {
                    ++wrong;
                    where += entry.path().filename().string() + ":" + name + " ";
                }
            }
            CHECK_MSG(declared == included, "the blob declares the whole block scene_ubo.glsl declares (" + std::to_string(declared) + " of " +
                                                std::to_string(included) + " members): " + entry.path().filename().string() + " (build it again)");
            members += declared;
            ++blobs;
        }
    }
    CHECK_MSG(blobs >= 7, "the seven jobs that include scene_ubo.glsl declare the block: " + std::to_string(blobs));
    CHECK_MSG(members >= 7 * 13, "and their members were read: " + std::to_string(members));
    CHECK_MSG(wrong == 0, "every member a committed blob declares is at C++'s offset: " + where);
}

// EVERY SHADOW MAP IS READ AT LEVEL 0. The scene shader reads them in the light loop, behind early returns and across the cascade blend, where the
// implicit derivatives of a texture() read are undefined. No picture here tells a texture() read from a textureLod one (a map has one level and one
// filter, and its sampler takes no anisotropy), so the rule is held on the text.
static void testEveryShadowMapReadIsAtLevelZero() {
    const std::string frag = withoutComments("assets/shaders/shader.frag");
    const std::regex call("\\b(texture\\w*)\\s*\\(\\s*(shadowMaps|spotShadowMaps|pointShadowMaps)\\b");
    std::map<std::string, size_t> reads;
    for (auto it = std::sregex_iterator(frag.begin(), frag.end(), call); it != std::sregex_iterator(); ++it) {
        const std::string function = (*it)[1].str(), map = (*it)[2].str();
        if (function == "textureSize") continue;
        ++reads[map];
        CHECK_MSG(function == "textureLod", map + " is read with " + function + "()");
        // The call's last argument, its parentheses counted.
        size_t at = frag.find('(', static_cast<size_t>(it->position())), last = at + 1;
        for (int depth = 0; at < frag.size(); ++at) {
            if (frag[at] == '(') ++depth;
            if (frag[at] == ',' && depth == 1) last = at + 1;
            if (frag[at] == ')' && --depth == 0) break;
        }
        const std::string level = std::regex_replace(frag.substr(last, at - last), std::regex("\\s+"), "");
        CHECK_MSG(level == "0.0", map + " is read at level " + level);
    }
    CHECK_MSG(reads["shadowMaps"] > 0 && reads["spotShadowMaps"] > 0 && reads["pointShadowMaps"] > 0,
              "the reads of all three kinds of shadow map were found");
}

static void testReloadKeepsTheIdAndPicksUpTheNewValues() {
    cleanup();
    MaterialLibrary library;
    library.Create(kPathA, makeAsset("Original", 0.3f));

    const uint32_t id = library.Acquire(kPathA);
    CHECK_MSG(id != MaterialLibrary::kInvalidMaterial, "the material must load to begin with");

    // Edited by something outside the engine - a text editor, or another tool.
    writeRaw(kPathA, MaterialLibrary::Serialize(makeAsset("Edited", 0.87f)));
    CHECK_MSG(library.Reload(kPathA), "a valid material must reload");

    // The id is the load-bearing part. Every MaterialComponent in the scene is
    // holding this number; if a reload minted a new one they would all keep
    // rendering the values from before the edit.
    CHECK_EQ(library.Acquire(kPathA), id);

    const MaterialAsset* asset = library.Get(id);
    CHECK_MSG(asset != nullptr && asset->name == "Edited", "the reload must replace the name");
    CHECK_NEAR(asset ? asset->roughness : 0.0f, 0.87f);
    cleanup();
}

static void testReloadingAPathNobodyAcquiredDoesNothing() {
    cleanup();
    MaterialLibrary library;
    writeRaw(kPathB, MaterialLibrary::Serialize(makeAsset("Unreferenced", 0.5f)));

    // Reload is driven by a file watcher that also watches textures and meshes,
    // so it is handed paths of every kind. Minting an entry for one nothing
    // asked for would grow the library for the life of the session.
    CHECK_MSG(!library.Reload(kPathB), "reloading an unknown path must be a no-op");
    CHECK_EQ(library.Size(), size_t{0});
    cleanup();
}

static void testABrokenFileKeepsTheValuesAlreadyLoaded() {
    cleanup();
    MaterialLibrary library;
    library.Create(kPathA, makeAsset("Good", 0.42f));
    const uint32_t id = library.Acquire(kPathA);

    // A save is not atomic. A poll landing between the truncate and the write
    // reads an empty file, and blanking the asset there would turn every object
    // using it white - and then let the editor write that blank back.
    writeRaw(kPathA, "{ this is not json");
    CHECK_MSG(!library.Reload(kPathA), "an unparseable file must report failure");

    const MaterialAsset* asset = library.Get(id);
    CHECK_MSG(asset != nullptr, "a failed reload must not invalidate a loaded material");
    CHECK_NEAR(asset ? asset->roughness : 0.0f, 0.42f);
    cleanup();
}

static void testFixingABrokenMaterialClearsTheCachedMiss() {
    cleanup();
    MaterialLibrary library;
    writeRaw(kPathA, "not a material at all");

    // Cached as a miss, so the broken reference is not re-read every frame.
    CHECK_EQ(library.Acquire(kPathA), MaterialLibrary::kInvalidMaterial);

    // Fixing the file on disk is exactly how someone expects to clear that, so
    // the reload has to promote the miss rather than only refresh a hit.
    writeRaw(kPathA, MaterialLibrary::Serialize(makeAsset("Fixed", 0.61f)));
    CHECK_MSG(library.Reload(kPathA), "fixing the file must clear the cached miss");

    const uint32_t id = library.Acquire(kPathA);
    CHECK_MSG(id != MaterialLibrary::kInvalidMaterial, "the material must now resolve");
    CHECK_NEAR(library.Get(id) ? library.Get(id)->roughness : 0.0f, 0.61f);
    cleanup();
}

// The watcher looks at a path once an interval and reports a change one settle delay after it saw it (S31), so the cases that ask whether it fired run it on a clock they
// move, a frame at a time: `pollFor` is how many files fired in that many seconds of frames.
static size_t pollFor(AssetWatcher& watcher, double& now, double seconds) {
    size_t fired = 0;
    for (const double end = now + seconds; now < end - 1e-9;) {
        now += 1.0 / 64.0;
        fired += watcher.Poll();
    }
    return fired;
}

static void testSavingFromTheEditorDoesNotFireTheWatcher() {
    cleanup();
    double now = 100.0;
    AssetWatcher watcher;
    watcher.SetClock([&now] { return now; });
    int fired = 0;
    watcher.SetCallback([&](const std::string&) { ++fired; });

    MaterialLibrary library;
    library.SetWatcher(&watcher);
    library.Create(kPathA, makeAsset("Tuned", 0.3f));

    const uint32_t id = library.Acquire(kPathA);

    // The watcher records the file's write time when it starts watching, and this
    // test only means something if the engine's own save lands on a DIFFERENT one:
    // if they matched, the poll below would report nothing whether or not Save
    // acknowledged its write, and the test would pass with the acknowledgement
    // deleted. The file used to be made to differ by sleeping 1.1 seconds before the
    // save; instead it is aged two seconds, and the watcher - which the library
    // already registered it with when it was created - adopts the aged time.
    moveWriteTime(kPathA, -2);
    watcher.Acknowledge(kPathA);
    watcher.Watch(kPathA);
    CHECK_EQ(pollFor(watcher, now, 1.0), size_t{0});

    // The inspector edits the shared asset in place and presses Save. Without
    // the acknowledgement the next poll reads the file back over the values
    // still being dragged: harmless while they match, wrong on the first frame
    // where the slider has moved on.
    if (MaterialAsset* asset = library.Get(id)) asset->roughness = 0.9f;
    library.Save(id);

    CHECK_MSG(pollFor(watcher, now, 2.0) == size_t{0}, "the engine must not read its own write back");
    CHECK_EQ(fired, 0);

    // And it is still watching: an edit made ELSEWHERE still fires.
    writeRaw(kPathA, MaterialLibrary::Serialize(makeAsset("External", 0.11f)));
    moveWriteTime(kPathA, +2);   // a later edit than the save the watcher acknowledged
    CHECK_MSG(pollFor(watcher, now, 1.0) == size_t{1}, "an edit from outside must still fire");

    cleanup();
}

static void testRenamingTheMaterialItselfKeepsItsIdAndItsEdits() {
    // A .material is an asset with an identity of its own, so it can be the
    // thing that gets renamed. The component naming it is re-pointed in the
    // same pass, so without re-keying the cache it misses, pushes a SECOND
    // entry for the same file, and reads it back from disk - silently throwing
    // away an edit made in the inspector and not yet saved.
    cleanup();
    MaterialLibrary library;
    library.Create(kPathA, makeAsset("Shared", 0.33f));
    const uint32_t id = library.Acquire(kPathA);

    if (MaterialAsset* asset = library.Get(id)) asset->roughness = 0.91f;

    CHECK_EQ(library.Repoint(kPathA, kPathB), size_t{1});
    CHECK_EQ(library.Acquire(kPathB), id);
    CHECK_MSG(library.PathOf(id) == kPathB, "the entry must know where it lives now");
    CHECK_NEAR(library.Get(id) ? library.Get(id)->roughness : 0.0f, 0.91f);
    CHECK_MSG(library.Size() == size_t{1}, "and there must not be a second copy of it");
    cleanup();
}

// --- The texture coordinate transform -------------------------------------
//
// Scrolling rain and a flipbook flame are one feature seen twice: the mesh
// stands still and the texture coordinates move. The transform is per DRAW -
// twenty flames share a material and each is on its own frame - so it travels
// as an index into a per-frame buffer, and every failure mode of that is quiet.
//
// A gather that skips the identity leaves the shader reading a buffer nobody
// wrote. One that forgets to reset a material that stopped scrolling leaves it
// pointing at somebody else's transform. And a slot packed into the wrong bits
// takes the unlit switch with it - which is the switch both of the materials
// this feature was built for happen to set.

// A TRANSLITERATION of transformedUV() in assets/shaders/shader.frag, and it is
// written that way on purpose: that expression is the only one that matters and
// the only one no test can reach. Two descriptions of the same multiply, and
// changing one without the other is the whole risk.
static glm::vec2 applyUv(const UvTransform& t, const glm::vec2& uv) {
    // mat2(x, y, z, w) takes COLUMNS, so axes.xy is column 0 and axes.zw is
    // column 1 - which is what the shader's mat2 constructor does with the
    // same four floats.
    return glm::vec2(t.axes.x * uv.x + t.axes.z * uv.y + t.offset.x,
                     t.axes.y * uv.x + t.axes.w * uv.y + t.offset.y);
}

static void testTheIdentityAlwaysOccupiesSlotZero() {
    entt::registry registry;
    std::vector<UvTransform> out;

    // Nothing in the scene at all. The buffer still has to be written: the
    // shader indexes it on EVERY draw, and reading a storage buffer nobody
    // wrote is undefined even where the answer is thrown away.
    CHECK_EQ(MaterialSystem::GatherUvTransforms(registry, out, 64), 1u);
    CHECK_EQ(out.size(), size_t(1));

    // Return rather than index an empty vector. MSVC's debug subscript check
    // opens a MODAL DIALOG, so a suite that indexes past the end does not fail,
    // it hangs - and a hung suite in a mutation run reads as a mutation that
    // was never tried. The CHECK above has already recorded the failure.
    if (out.empty()) return;

    CHECK_NEAR(out[0].axes.x, 1.0f);
    CHECK_NEAR(out[0].axes.y, 0.0f);
    CHECK_NEAR(out[0].axes.z, 0.0f);
    CHECK_NEAR(out[0].axes.w, 1.0f);
    CHECK_NEAR(out[0].offset.x, 0.0f);
    CHECK_NEAR(out[0].offset.y, 0.0f);
}

static void testOnlyMaterialsThatActuallyScrollTakeASlot() {
    entt::registry registry;
    std::vector<UvTransform> out;

    const entt::entity plain = registry.create();
    registry.emplace<MaterialComponent>(plain);

    const entt::entity scrolling = registry.create();
    auto& rain = registry.emplace<MaterialComponent>(scrolling);
    rain.uvOffset = glm::vec2(0.0f, -0.25f);

    CHECK_EQ(MaterialSystem::GatherUvTransforms(registry, out, 64), 2u);

    // The identity one points at slot 0 rather than taking a slot of its own.
    // A scene where nothing scrolls uploads thirty-two bytes.
    CHECK_EQ(registry.get<MaterialComponent>(plain).uvSlot, 0);
    CHECK_MSG(registry.get<MaterialComponent>(scrolling).uvSlot != 0,
              "a material that scrolls got a slot of its own");

    const size_t slot = static_cast<size_t>(registry.get<MaterialComponent>(scrolling).uvSlot);
    CHECK_MSG(slot < out.size(), "and the slot points inside the buffer that was written");
    if (slot >= out.size()) return;
    CHECK_NEAR(out[slot].offset.y, -0.25f);
}

static void testAFlipbookFrameComposesTheWayItsSourceDid() {
    // HUSK's fire is a sixteen-frame strip: scale (1/16, 1), offset frame/16.
    // The numbers are checked against what the Bevy original computes, because
    // "nearly the same" here is a flame showing two half frames at once.
    const UvTransform t = MakeUvTransform(glm::vec2(1.0f / 16.0f, 1.0f), 0.0f,
                                          glm::vec2(3.0f / 16.0f, 0.0f));

    CHECK_NEAR(t.axes.x, 1.0f / 16.0f);   // U axis, scaled
    CHECK_NEAR(t.axes.y, 0.0f);
    CHECK_NEAR(t.axes.z, 0.0f);           // V axis, untouched
    CHECK_NEAR(t.axes.w, 1.0f);
    CHECK_NEAR(t.offset.x, 0.1875f);
    CHECK_NEAR(t.offset.y, 0.0f);

    // And what the shader will actually compute, since those four floats are
    // only right if they multiply the way mat2 does. Frame 3 of 16 maps the
    // quad's full 0..1 U range onto 0.1875..0.25 of the strip.
    const glm::vec2 left = applyUv(t, glm::vec2(0.0f, 0.5f));
    const glm::vec2 right = applyUv(t, glm::vec2(1.0f, 0.5f));
    CHECK_NEAR(left.x, 0.1875f);
    CHECK_NEAR(right.x, 0.25f);
    CHECK_NEAR(left.y, 0.5f);
    CHECK_NEAR(right.y, 0.5f);
}

static void testScaleHappensBeforeRotationAndTranslationAfterBoth() {
    // The one composition-order question, and the only way to get it wrong
    // quietly: every order agrees when the rotation is zero, which is what both
    // of the materials that motivated this feature use.
    //
    // A quarter turn, scale (2, 3), then slid one to the right. Under
    // scale-then-rotate the U axis is (0, 2); under rotate-then-scale it would
    // be (0, 3), and nothing but a number says which one ran.
    const UvTransform t = MakeUvTransform(glm::vec2(2.0f, 3.0f),
                                          glm::radians(90.0f),
                                          glm::vec2(1.0f, 0.0f));

    CHECK_NEAR(t.axes.x, 0.0f);
    CHECK_NEAR(t.axes.y, 2.0f);
    CHECK_NEAR(t.axes.z, -3.0f);
    CHECK_NEAR(t.axes.w, 0.0f);

    // The origin lands on the translation, which is what "translate last"
    // means and what a rotation applied after it would break.
    const glm::vec2 origin = applyUv(t, glm::vec2(0.0f, 0.0f));
    CHECK_NEAR(origin.x, 1.0f);
    CHECK_NEAR(origin.y, 0.0f);

    const glm::vec2 alongU = applyUv(t, glm::vec2(1.0f, 0.0f));
    CHECK_NEAR(alongU.x, 1.0f);
    CHECK_NEAR(alongU.y, 2.0f);

    const glm::vec2 alongV = applyUv(t, glm::vec2(0.0f, 1.0f));
    CHECK_NEAR(alongV.x, -2.0f);
    CHECK_NEAR(alongV.y, 0.0f);
}

static void testAMaterialThatStopsScrollingGoesBackToTheIdentity() {
    // Slots are assigned fresh every frame, so a material that scrolled and
    // then stopped is left pointing at a slot that now holds SOMEBODY ELSE'S
    // transform. Leaving the stale value alone looks like a rounding error and
    // is a texture belonging to another object.
    entt::registry registry;
    std::vector<UvTransform> out;

    const entt::entity stops = registry.create();
    auto& material = registry.emplace<MaterialComponent>(stops);
    material.uvOffset = glm::vec2(0.5f, 0.0f);

    CHECK_EQ(MaterialSystem::GatherUvTransforms(registry, out, 64), 2u);
    CHECK_MSG(registry.get<MaterialComponent>(stops).uvSlot != 0, "it took a slot");

    registry.get<MaterialComponent>(stops).uvOffset = glm::vec2(0.0f, 0.0f);

    CHECK_EQ(MaterialSystem::GatherUvTransforms(registry, out, 64), 1u);
    CHECK_EQ(registry.get<MaterialComponent>(stops).uvSlot, 0);
}

static void testRunningOutOfSlotsDrawsUntransformedRatherThanOutOfBounds() {
    // robustBufferAccess is not enabled on this device, so a slot past the end
    // of the buffer is a device loss and not a zeroed read. Four materials into
    // room for two.
    entt::registry registry;
    std::vector<UvTransform> out;

    std::vector<entt::entity> entities;
    for (int i = 0; i < 4; ++i) {
        const entt::entity e = registry.create();
        auto& material = registry.emplace<MaterialComponent>(e);
        material.uvOffset = glm::vec2(0.1f * static_cast<float>(i + 1), 0.0f);
        entities.push_back(e);
    }

    const uint32_t written = MaterialSystem::GatherUvTransforms(registry, out, 3);
    CHECK_EQ(written, 3u);
    CHECK_EQ(out.size(), size_t(3));

    int dropped = 0;
    for (entt::entity e : entities) {
        const int slot = registry.get<MaterialComponent>(e).uvSlot;
        CHECK_MSG(slot >= 0 && static_cast<size_t>(slot) < out.size(),
                  "every slot handed out is inside the buffer that was written");
        if (slot == 0) ++dropped;
    }
    CHECK_MSG(dropped == 2, "the two that did not fit draw untransformed");
}

static void testRunningOutOfSlotsIsReportedRatherThanSwallowed() {
    // WHAT DID NOT EXIST WAS THE NUMBER, not the behaviour above. Overflow has
    // always handed the material slot 0 and carried on, and slot 0 is the
    // IDENTITY - so a sprite past the limit draws its whole atlas rather than
    // one cell of it. A large, obvious wrongness whose cause is invisible,
    // while the instance buffer sixteen times larger has always logged when it
    // filled. The caller cannot warn about a count it is never given.
    entt::registry registry;
    std::vector<UvTransform> out;

    for (int i = 0; i < 7; ++i) {
        const entt::entity e = registry.create();
        auto& material = registry.emplace<MaterialComponent>(e);
        material.uvOffset = glm::vec2(0.05f * static_cast<float>(i + 1), 0.0f);
    }

    // Room for the identity plus two, so five of the seven must be turned away.
    uint32_t droppedCount = 99;
    const uint32_t written = MaterialSystem::GatherUvTransforms(registry, out, 3, &droppedCount);

    CHECK_EQ(written, 3u);
    CHECK_MSG(droppedCount == 5u, "every material that asked and was refused is counted");
}

static void testAFrameThatFitsReportsNothingDropped() {
    // The control, and it is the half that would otherwise pass by accident: a
    // counter wired to the wrong place, or one never cleared between frames,
    // reports a shortage in a scene that has none - and a warning that cries
    // wolf on every frame is worse than the silence it replaced.
    entt::registry registry;
    std::vector<UvTransform> out;

    for (int i = 0; i < 3; ++i) {
        const entt::entity e = registry.create();
        auto& material = registry.emplace<MaterialComponent>(e);
        material.uvOffset = glm::vec2(0.05f * static_cast<float>(i + 1), 0.0f);
    }

    uint32_t droppedCount = 99;
    MaterialSystem::GatherUvTransforms(registry, out, 64, &droppedCount);
    CHECK_EQ(droppedCount, 0u);

    // And a material that never wanted a transform is not a material that was
    // refused one. Those are different facts and only one of them is a problem.
    registry.emplace<MaterialComponent>(registry.create());
    droppedCount = 99;
    MaterialSystem::GatherUvTransforms(registry, out, 64, &droppedCount);
    CHECK_MSG(droppedCount == 0u,
              "a material with an identity transform takes no slot and is not a drop");
}

static void testASlotAndTheUnlitSwitchShareAWordWithoutTouching() {
    // The slot rides in the twelve bits above the switches. Both of the
    // materials this feature was built for are unlit, so a slot packed one bit
    // too low would turn every scrolling surface into a lit one - and lighting
    // that happens to look plausible is not a bug anybody reports.
    const int32_t kUnlitBit = 1;

    int32_t flags = kUnlitBit;
    flags = PackUvSlot(flags, 4095);

    CHECK_EQ(UnpackUvSlot(flags), 4095);
    CHECK_MSG((flags & kUnlitBit) != 0, "the unlit switch survived the packing");
    CHECK_MSG(flags > 0, "and the sign bit was never reached");

    // Repacking REPLACES rather than accumulates: a draw whose slot changes
    // between frames must not end up with the two ORed together.
    flags = PackUvSlot(flags, 7);
    CHECK_EQ(UnpackUvSlot(flags), 7);
    CHECK_MSG((flags & kUnlitBit) != 0, "and it is still unlit");

    // The identity slot is what an untouched flags word already says, which is
    // what lets a hand-built push constant - the particle path builds one -
    // draw correctly having never heard of any of this.
    CHECK_EQ(UnpackUvSlot(0), 0);
}

static void testAUvTransformSurvivesASaveAndLoad() {
    // The quiet failure: a scene that writes the transform but does not read it
    // back loads every scrolling surface as a still one, and the only symptom
    // is that the rain has stopped. Both halves are asserted, and the write is
    // asserted by NAME so a field renamed on one side of the codec is caught
    // where it happens rather than by a picture.
    cleanup();
    entt::registry registry;
    const auto entity = makeEntity(registry, "Rain");
    auto& material = registry.get<MaterialComponent>(entity);
    material.uvScale = glm::vec2(6.0f, 3.0f);
    material.uvRotation = 0.75f;
    material.uvOffset = glm::vec2(0.0f, -0.4f);

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("UvScale") != std::string::npos, "the scale was written");
    CHECK_MSG(text.find("UvRotation") != std::string::npos, "and the rotation");
    CHECK_MSG(text.find("UvOffset") != std::string::npos, "and the offset");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);

    bool found = false;
    for (auto e : loaded.view<MaterialComponent>()) {
        const auto& m = loaded.get<MaterialComponent>(e);
        found = true;
        CHECK_NEAR(m.uvScale.x, 6.0f);
        CHECK_NEAR(m.uvScale.y, 3.0f);
        CHECK_NEAR(m.uvRotation, 0.75f);
        CHECK_NEAR(m.uvOffset.y, -0.4f);
    }
    CHECK_MSG(found, "the entity came back");
    cleanup();
}

static void testAMaterialWrittenBeforeThisExistedLoadsUntransformed() {
    // Every scene on disk predates this feature. The fallbacks have to be the
    // IDENTITY and not zero: a scale of zero collapses every texture
    // coordinate onto one texel, so an absent field would repaint every old
    // scene in a single flat colour.
    cleanup();
    entt::registry registry;
    makeEntity(registry, "Old");   // makeEntity already gives it a material

    std::string text = SceneSerializer::SerializeToString(registry);

    // Strip the three keys back out, which is exactly what an older file is.
    for (const char* key : {"UvScale", "UvRotation", "UvOffset"}) {
        const size_t at = text.find(key);
        if (at == std::string::npos) continue;
        const size_t lineStart = text.rfind('\n', at);
        const size_t lineEnd = text.find('\n', at);
        if (lineStart == std::string::npos || lineEnd == std::string::npos) continue;
        text.erase(lineStart, lineEnd - lineStart);
    }
    CHECK_MSG(text.find("UvScale") == std::string::npos, "the field really is gone");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    for (auto e : loaded.view<MaterialComponent>()) {
        const auto& m = loaded.get<MaterialComponent>(e);
        CHECK_NEAR(m.uvScale.x, 1.0f);
        CHECK_NEAR(m.uvScale.y, 1.0f);
        CHECK_MSG(!m.HasUvTransform(), "and it costs no transform slot");
    }
    cleanup();
}

static void testTheBlendSurvivesASaveAndLoad() {
    // A glow saved and loaded as a pane is a black square where a portal was,
    // so the write is asserted by name, as the UV transform's is.
    cleanup();
    entt::registry registry;
    const auto entity = makeEntity(registry, "Halo");
    auto& material = registry.get<MaterialComponent>(entity);
    material.transparent = true;
    material.blend = MaterialComponent::BlendMode::Additive;

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("\"Blend\": \"Additive\"") != std::string::npos, "the blend was written, by name");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);

    bool found = false;
    for (auto e : loaded.view<MaterialComponent>()) {
        const auto& m = loaded.get<MaterialComponent>(e);
        found = true;
        CHECK(m.transparent);
        CHECK_MSG(m.blend == MaterialComponent::BlendMode::Additive, "and read back");
    }
    CHECK_MSG(found, "the entity came back");
    cleanup();
}

static void testAMaterialWrittenBeforeTheBlendMixes() {
    cleanup();
    entt::registry registry;
    const auto entity = makeEntity(registry, "Pane");
    registry.get<MaterialComponent>(entity).transparent = true;

    std::string text = SceneSerializer::SerializeToString(registry);
    const size_t at = text.find("\"Blend\"");
    CHECK_MSG(at != std::string::npos, "a mixing material writes its blend too");
    if (at != std::string::npos) {
        const size_t lineStart = text.rfind('\n', at);
        const size_t lineEnd = text.find('\n', at);
        if (lineStart != std::string::npos && lineEnd != std::string::npos) {
            text.erase(lineStart, lineEnd - lineStart);
        }
    }
    CHECK_MSG(text.find("\"Blend\"") == std::string::npos, "the field really is gone");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    for (auto e : loaded.view<MaterialComponent>()) {
        CHECK_MSG(loaded.get<MaterialComponent>(e).blend == MaterialComponent::BlendMode::Alpha,
                  "a scene from before the blend loads mixing, as it drew");
    }
    cleanup();
}

// --- the surface shader contract (HK9) -------------------------------------
//
// A game's own fragment shader is compiled against surface_interface.glsl and
// linked against the engine's vertex stage and descriptor sets. SPIR-V does not
// report a mismatch: a varying that moved in shader.frag and not in the include
// is a picture of the wrong numbers. So the two are read as text and held to each
// other, and to the numbers in SurfaceContract.hpp.

static std::string withoutComments(const std::string& path) {
    std::ifstream file(path);
    CHECK_MSG(file.good(), path + " must be readable from the working directory");
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    text = std::regex_replace(text, std::regex("//[^\n]*"), "");
    return std::regex_replace(text, std::regex("/\\*([^*]|\\*+[^*/])*\\*+/"), "");
}

static std::string squeezed(const std::string& text) { return std::regex_replace(text, std::regex("\\s+"), " "); }

// name -> "location type" of every `layout(location = n) [flat] in type name;`.
static std::map<std::string, std::string> fragmentInputs(const std::string& source) {
    std::map<std::string, std::string> found;
    const std::regex line("layout\\s*\\(\\s*location\\s*=\\s*(\\d+)\\s*\\)\\s*(flat\\s+)?in\\s+(\\w+)\\s+(\\w+)\\s*;");
    for (auto it = std::sregex_iterator(source.begin(), source.end(), line); it != std::sregex_iterator(); ++it) {
        found[(*it)[4].str()] = (*it)[1].str() + " " + ((*it)[2].matched ? "flat " : "") + (*it)[3].str();
    }
    return found;
}

// name -> "set binding type" of every `layout(set = s, binding = b) uniform sampler... name;`.
static std::map<std::string, std::string> materialSamplers(const std::string& source) {
    std::map<std::string, std::string> found;
    const std::regex line("layout\\s*\\(\\s*set\\s*=\\s*(\\d+)\\s*,\\s*binding\\s*=\\s*(\\d+)\\s*\\)\\s*uniform\\s+(sampler\\w+)\\s+(\\w+)\\s*;");
    for (auto it = std::sregex_iterator(source.begin(), source.end(), line); it != std::sregex_iterator(); ++it) {
        if ((*it)[1].str() == "1") found[(*it)[4].str()] = (*it)[1].str() + " " + (*it)[2].str() + " " + (*it)[3].str();
    }
    return found;
}

// The text of `struct InstanceData { ... };` and of the block that declares the array of them.
static std::string instanceRecord(const std::string& source) {
    std::smatch match;
    const std::regex record("struct InstanceData \\{[^}]*\\};");
    const std::regex buffer("layout\\s*\\([^)]*\\)\\s*readonly buffer InstanceBuffer \\{[^}]*\\};");
    const std::string text = squeezed(source);
    std::string out;
    if (std::regex_search(text, match, record)) out += match.str();
    if (std::regex_search(text, match, buffer)) out += " " + match.str();
    return out;
}

// --- the registry's refusals and what it remembers (HK9), with no device -------------

static void testASurfaceShaderTheDriverWouldChokeOnIsRefusedBeforeIt() {
    SpirvFixtures::Module good = SpirvFixtures::fragment(0);
    CHECK_MSG(SurfaceShaderRefusal(good.bytes()).empty(), SurfaceShaderRefusal(good.bytes()));

    std::vector<char> odd = good.bytes();
    odd.pop_back();
    CHECK_MSG(!SurfaceShaderRefusal(odd).empty(), "a size that is not a multiple of four");
    CHECK_MSG(!SurfaceShaderRefusal(std::vector<char>(16, 0)).empty(), "shorter than a header");
    std::vector<char> magic = good.bytes();
    magic[0] = 0;
    CHECK_MSG(!SurfaceShaderRefusal(magic).empty(), "not the magic number");
    std::vector<char> swapped = good.bytes();
    std::swap(swapped[0], swapped[3]);
    std::swap(swapped[1], swapped[2]);
    CHECK_MSG(!SurfaceShaderRefusal(swapped).empty(), "the other byte order, which Vulkan does not take");

    // A vertex shader named as a surface shader: the pipeline asks for a fragment "main" the module does not have.
    SpirvFixtures::Module vertex;
    vertex.op(17, {1});
    vertex.op(14, {0, 1});
    vertex.op(15, {0, 1, SpirvFixtures::kMain, 0});
    CHECK_MSG(!SurfaceShaderRefusal(vertex.bytes()).empty(), "a vertex entry point is not a fragment one");

    // Cut anywhere, it is refused: the driver is never handed half a module (lavapipe dies on one instead of refusing it).
    size_t passed = 0;
    for (size_t words = 5; words < good.words.size(); ++words) {
        SpirvFixtures::Module cut = good;
        cut.words.resize(words);
        if (SurfaceShaderRefusal(cut.bytes()).empty()) ++passed;
    }
    CHECK_MSG(passed == 0, std::to_string(passed) + " prefixes of a whole module were accepted");

    // A second function that main calls, cut off between the two: the call's target is missing.
    SpirvFixtures::Module calling;
    calling.op(17, {1});
    calling.op(14, {0, 1});
    calling.op(15, {4, 1, SpirvFixtures::kMain, 0});
    calling.op(54, {2, 1, 0, 3});       // main
    calling.op(248, {4});
    calling.op(57, {2, 5, 6});          // call %6
    calling.op(253, {});
    calling.op(56, {});
    CHECK_MSG(!SurfaceShaderRefusal(calling.bytes()).empty(), "a called function that is not there");
    calling.op(54, {2, 6, 0, 3});       // the callee
    calling.op(248, {7});
    calling.op(253, {});
    calling.op(56, {});
    CHECK_MSG(SurfaceShaderRefusal(calling.bytes()).empty(), SurfaceShaderRefusal(calling.bytes()));
}

static void testTheRegistryRefusesAndRemembersWithoutADevice() {
    const std::string dir = "test_materials_surface";
    std::filesystem::create_directories(dir);
    const std::string good = dir + "/good.spv";
    SpirvFixtures::write(good, SpirvFixtures::fragment(0).bytes());
    std::vector<char> bad = SpirvFixtures::fragment(0).bytes();
    bad.pop_back();
    SpirvFixtures::write(dir + "/bad.spv", bad);

    int asked = 0;
    SurfaceShaders offered([&asked](const std::string&, const SurfaceVariant&) -> std::unique_ptr<VulkanPipeline> {
        ++asked;
        throw std::runtime_error("the driver said no");
    }, true);
    CHECK_EQ(offered.Resolve("", {}), 0u);
    CHECK_EQ(offered.Resolve(dir + "/missing.spv", {}), 0u);
    CHECK_EQ(offered.Resolve(dir + "/bad.spv", {}), 0u);
    CHECK_MSG(asked == 0, "neither a missing file nor a bad header reaches the driver");
    CHECK_EQ(offered.Resolve(good, {}), 0u);
    CHECK_EQ(offered.Resolve(good, {}), 0u);
    CHECK_MSG(asked == 1, "a state that failed is not tried again: " + std::to_string(asked));
    CHECK_EQ(offered.Resolve(good, {true, BlendEquation::Add, false}), 0u);
    CHECK_EQ(offered.Resolve(good, {true, BlendEquation::Add, true}), 0u);
    CHECK_MSG(asked == 3, "another state is another try: " + std::to_string(asked));
    CHECK_EQ(offered.Built(), 0u);
    CHECK(offered.Find(1, {}) == nullptr && offered.Find(0, {}) == nullptr && offered.Find(99, {}) == nullptr);

    // Under the compact scene set none is offered, and the driver is never asked.
    int compactAsked = 0;
    SurfaceShaders compact([&compactAsked](const std::string&, const SurfaceVariant&) -> std::unique_ptr<VulkanPipeline> {
        ++compactAsked;
        return nullptr;
    }, false);
    CHECK_EQ(compact.Resolve(good, {}), 0u);
    CHECK_EQ(compactAsked, 0);
    std::filesystem::remove_all(dir);
}

// scene_ubo.glsl's block and UniformBufferObject declare the same members in the same order; at the end the mist layer (HK7), after it the surface shaders' clock
// (HK9), and after that the view-projections of the spot lamps past the second (HK8 step 2).
static void testTheSceneBlockAndTheUniformStructAgree() {
    const std::vector<std::string> glsl = sceneBlockMembersOfTheInclude();
    const std::vector<std::string> cpp = blockMembers(withoutComments("src/renderer/VulkanPipeline.hpp"), "struct UniformBufferObject {", "\n};",
                                                      std::regex("alignas\\(16\\)\\s+[\\w:]+\\s+(\\w+)(\\[[^\\]]*\\])?(\\{[^}]*\\})?\\s*;"));
    CHECK_MSG(glsl.size() >= 15, "the include's block was read, with the mist and the clock: " + std::to_string(glsl.size()));
    CHECK_MSG(cpp == glsl, "the include declares C++'s members, in order");
    CHECK_MSG(!glsl.empty() && glsl.back() == "spotViewProjHi", "the spot lamps past the second are the last member, after the clock");
    // Every member's std140 offset, by hand: a mat4 takes 64 bytes and a vec4 16, each starting on 16; an array of mat4 takes 64 an element. A member that moved breaks every blob built
    // before it, and a game's own surface shader, so none may: what comes later is appended.
    static_assert(offsetof(UniformBufferObject, view) == 0);
    static_assert(offsetof(UniformBufferObject, proj) == 64);
    static_assert(offsetof(UniformBufferObject, cascadeViewProj) == 128);    // four cascades, 256
    static_assert(offsetof(UniformBufferObject, cascadeSplits) == 384);
    static_assert(offsetof(UniformBufferObject, cascadeTexelWorld) == 400);
    static_assert(offsetof(UniformBufferObject, cameraPosition) == 416);
    static_assert(offsetof(UniformBufferObject, ambientColor) == 432);
    static_assert(offsetof(UniformBufferObject, ambientGround) == 448);
    static_assert(offsetof(UniformBufferObject, lightCount) == 464);
    static_assert(offsetof(UniformBufferObject, spotViewProj) == 480);       // two in place, 128
    static_assert(offsetof(UniformBufferObject, fogColorAndDensity) == 608);
    static_assert(offsetof(UniformBufferObject, clusterParams) == 624);
    static_assert(offsetof(UniformBufferObject, environmentParams) == 640);
    static_assert(offsetof(UniformBufferObject, fogHeight) == 656);
    static_assert(offsetof(UniformBufferObject, surfaceClock) == 672);
    static_assert(offsetof(UniformBufferObject, spotViewProjHi) == 688);     // the two more, 128
    static_assert(sizeof(UniformBufferObject) == 816);
    static_assert(SpotLight::kViewProjsInPlace == 2 && SpotLight::kMaxShadowCasters == 4);
}

static void testTheSurfaceInterfaceMatchesTheSceneShader() {
    const std::string frag = withoutComments("assets/shaders/shader.frag");
    const std::string include = withoutComments("src/renderer/surface/surface_interface.glsl");
    namespace Contract = SurfaceContract;

    // The six varyings of the engine's vertex stage and the instance it forwards.
    const auto wanted = fragmentInputs(frag);
    const auto declared = fragmentInputs(include);
    CHECK_EQ(wanted.size(), size_t{7});
    CHECK_EQ(declared.size(), wanted.size());
    for (const auto& [name, where] : wanted) {
        const auto found = declared.find(name);
        CHECK_MSG(found != declared.end() && found->second == where,
                  "the include declares " + name + " as the scene shader does (" + where + ")");
    }
    const auto at = [&](const std::string& name, uint32_t location) {
        const auto found = declared.find(name);
        CHECK_MSG(found != declared.end() && found->second.rfind(std::to_string(location) + " ", 0) == 0,
                  "SurfaceContract.hpp's location of " + name);
    };
    at("fragNormal", Contract::kNormalLocation);
    at("fragColor", Contract::kColorLocation);
    at("fragTexCoord", Contract::kTexCoordLocation);
    at("fragWorldPos", Contract::kWorldPosLocation);
    at("fragTangent", Contract::kTangentLocation);
    at("fragBitangent", Contract::kBitangentLocation);
    at("fragInstance", Contract::kInstanceLocation);

    // The five material maps, in the set they are bound in.
    const auto sceneSamplers = materialSamplers(frag);
    const auto includeSamplers = materialSamplers(include);
    CHECK_EQ(sceneSamplers.size(), size_t{VulkanPipeline::kMaterialBindingCount});
    CHECK_MSG(includeSamplers == sceneSamplers, "the include declares the material's maps as the scene shader does");

    // The per draw record, member for member, and its buffer.
    const std::string record = instanceRecord(frag);
    CHECK_MSG(record.find("InstanceData instances[];") != std::string::npos, "the scene shader's record was found");
    CHECK_MSG(instanceRecord(include) == record, "the include declares the record and its buffer as the scene shader does");
    CHECK_MSG(record.find("set = 0, binding = " + std::to_string(Contract::kInstanceBinding) + ")") != std::string::npos,
              "at SurfaceContract.hpp's binding");

    const std::string flat = squeezed(include);
    CHECK_MSG(flat.find("#include \"scene_ubo.glsl\"") != std::string::npos, "the scene block is the engine's own");
    // The mapping of the twelve numbers onto the record (SurfaceContract.hpp).
    CHECK(flat.find("#define SURFACE_PARAM0 (instances[fragInstance]." + std::string(Contract::kParam0Member) + ")") != std::string::npos);
    CHECK(flat.find("#define SURFACE_PARAM1 (instances[fragInstance]." + std::string(Contract::kParam1Member) + ")") != std::string::npos);
    CHECK(flat.find("#define SURFACE_PARAM2 (instances[fragInstance]." + std::string(Contract::kParam2Member) + ")") != std::string::npos);
    CHECK(flat.find("#define SURFACE_TIME_WORLD (ubo." + std::string(Contract::kWorldClockLane) + ")") != std::string::npos);
    CHECK(flat.find("#define SURFACE_TIME_REAL (ubo." + std::string(Contract::kRealClockLane) + ")") != std::string::npos);

    // The fog is one function (assets/shaders/fog.glsl, HK7): the stock shader and SurfaceFog both call it, neither keeps a law of its own, and it is
    // included after the scene block it reads.
    const std::string sceneFlat = squeezed(frag);
    const std::string fog = squeezed(withoutComments("assets/shaders/fog.glsl"));
    for (const auto& [name, text] : {std::pair<const char*, const std::string&>{"shader.frag", sceneFlat}, {"surface_interface.glsl", flat}}) {
        const size_t block = text.find("#include \"scene_ubo.glsl\"");
        const size_t shared = text.find("#include \"fog.glsl\"");
        CHECK_MSG(block != std::string::npos && shared != std::string::npos && block < shared,
                  std::string(name) + " includes fog.glsl after the scene block it reads");
        CHECK_MSG(text.find("exp2(-f * f)") == std::string::npos && text.find("fogColorAndDensity") == std::string::npos,
                  std::string(name) + " keeps no fog law of its own");
    }
    CHECK_MSG(sceneFlat.find("color = applyFog(color, fragWorldPos);") != std::string::npos, "the scene shader fogs with the shared function");
    CHECK_MSG(flat.find("vec3 SurfaceFog(vec3 color, vec3 worldPos) { return applyFog(color, worldPos); }") != std::string::npos,
              "SurfaceFog is it");
    // The one law there is, and its height form's constant as the CPU twin's (test_gpupass holds the drawn picture to the twin).
    CHECK_MSG(fog.find("clamp(exp2(-f * f), 0.0, 1.0)") != std::string::npos, "fog.glsl applies the squared law");
    std::ostringstream threshold;
    threshold << "const float FOG_SERIES_BELOW = " << kFogSeriesBelow << ";";
    CHECK_MSG(fog.find(threshold.str()) != std::string::npos, "fog.glsl's series threshold is FogHeight.hpp's: " + threshold.str());
}

static void testTheShaderAgreesAboutWhereTheSlotLives() {
    // TWO DESCRIPTIONS OF ONE PACKING: kUvSlotShift and kUvSlotMask here,
    // UV_SLOT_SHIFT and UV_SLOT_MASK in shader.frag. Nothing links them.
    //
    // And a disagreement is invisible in every other way. It is not a compile
    // error, it is not a validation error, and the round trip inside C++ still
    // works perfectly - PackUvSlot and UnpackUvSlot both move, so every check
    // that only asks C++ about C++ still passes. What actually happens is that
    // the shader reads the slot out of different bits than the draw loop put it
    // in, so every scrolling surface samples somebody else's transform.
    //
    // Read out of the shader SOURCE rather than copied into a literal here,
    // because a copy in the test is a third description with the same problem.
    std::ifstream file("assets/shaders/shader.frag");
    CHECK_MSG(file.good(), "shader.frag must be readable from the working directory");
    if (!file.good()) return;

    const std::string source((std::istreambuf_iterator<char>(file)),
                             std::istreambuf_iterator<char>());
    CHECK_MSG(!source.empty(), "and it must not be empty");

    const std::string shiftDecl =
        "const int UV_SLOT_SHIFT = " + std::to_string(kUvSlotShift) + ";";
    CHECK_MSG(source.find(shiftDecl) != std::string::npos,
              "shader.frag must unpack the slot from the bit the packing puts it in: "
              + shiftDecl);

    std::ostringstream mask;
    mask << "const int UV_SLOT_MASK = 0x" << std::uppercase << std::hex << kUvSlotMask << ";";
    CHECK_MSG(source.find(mask.str()) != std::string::npos,
              "and it must keep the same number of bits: " + mask.str());

    // The stride the other half of this contract depends on. std430 gives an
    // array of two vec4 a 32-byte stride, which is what sizeof(UvTransform) is
    // asserted against - so a third vec4 added on one side only would put every
    // transform after the first half inside its neighbour.
    CHECK_MSG(source.find("vec4 axes;") != std::string::npos &&
              source.find("vec4 offset;") != std::string::npos,
              "the shader's transform must still be exactly the two vec4 C++ writes");
    CHECK_EQ(sizeof(UvTransform), size_t(32));
}

// --- re-materialising one named surface -----------------------------------
//
// A model is authored as several named surfaces and a game addresses them by
// name. HUSK tells its two teams apart exactly this way: one chassis, with
// BODY and DARK swapped for a teal set or a rust set depending on who owns the
// unit. Without it the only options are shipping the model twice or tinting the
// whole thing - and tinting the whole thing takes the visor and the exhaust
// glow with it.

static MeshMaterial surfaceNamed(const char* name, const glm::vec4& colour) {
    MeshMaterial m;
    m.present = true;
    m.name = name;
    m.baseColor = colour;
    m.roughness = 0.9f;
    m.albedoTexturePath = "assets/textures/uv_grid.png";
    return m;
}

static void testAnOverrideReplacesOnlyTheSurfaceItNames() {
    SurfaceOverridesComponent overrides;
    SurfaceOverride teal;
    teal.surface = "BODY";
    teal.albedoColor = glm::vec4(0.20f, 0.40f, 0.55f, 1.0f);
    teal.roughness = 0.6f;
    overrides.overrides.push_back(teal);

    const MeshMaterial body = surfaceNamed("BODY", glm::vec4(0.16f, 0.155f, 0.165f, 1.0f));
    const MeshMaterial dark = surfaceNamed("DARK", glm::vec4(0.10f, 0.10f, 0.11f, 1.0f));

    const MeshMaterial resolvedBody = RenderSystem::ResolveSurface(body, &overrides);
    CHECK_NEAR(resolvedBody.baseColor.x, 0.20f);
    CHECK_NEAR(resolvedBody.baseColor.y, 0.40f);
    CHECK_NEAR(resolvedBody.baseColor.z, 0.55f);
    CHECK_NEAR(resolvedBody.roughness, 0.6f);

    // THE NEIGHBOUR IS UNTOUCHED. An override that leaked onto every surface
    // would look like a team colour working, right up until somebody noticed
    // the whole unit was one flat colour again.
    const MeshMaterial resolvedDark = RenderSystem::ResolveSurface(dark, &overrides);
    CHECK_NEAR(resolvedDark.baseColor.x, 0.10f);
    CHECK_NEAR(resolvedDark.baseColor.z, 0.11f);
    CHECK_NEAR(resolvedDark.roughness, 0.9f);
}

static void testTheMapsSurviveTheOverride() {
    // An override says what colour a surface is, not what shape it is. A model
    // whose BODY carries a normal map keeps it when the team colour lands.
    SurfaceOverridesComponent overrides;
    SurfaceOverride entry;
    entry.surface = "BODY";
    entry.albedoColor = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
    overrides.overrides.push_back(entry);

    const MeshMaterial resolved =
        RenderSystem::ResolveSurface(surfaceNamed("BODY", glm::vec4(1.0f)), &overrides);
    CHECK_MSG(resolved.albedoTexturePath == "assets/textures/uv_grid.png",
              "the surface keeps the maps the file gave it");
    CHECK_MSG(resolved.name == "BODY", "and keeps its name, so it can be overridden again");
}

static void testAnOverrideThatNamesNothingIsInert() {
    // A model is allowed not to have the part being described - a rig swapped
    // for one with fewer pieces, or a shared override list applied to a
    // building as well as a unit. It must be silent, not an error.
    SurfaceOverridesComponent overrides;
    SurfaceOverride entry;
    entry.surface = "TURRET";
    entry.albedoColor = glm::vec4(1.0f, 0.0f, 1.0f, 1.0f);
    overrides.overrides.push_back(entry);

    const MeshMaterial body = surfaceNamed("BODY", glm::vec4(0.5f, 0.5f, 0.5f, 1.0f));
    const MeshMaterial resolved = RenderSystem::ResolveSurface(body, &overrides);
    CHECK_NEAR(resolved.baseColor.x, 0.5f);

    // And no overrides at all is the ordinary case for every model in a scene.
    const MeshMaterial untouched = RenderSystem::ResolveSurface(body, nullptr);
    CHECK_NEAR(untouched.baseColor.x, 0.5f);

    // A surface the file left unnamed cannot be addressed, and must not match
    // an override that happens to have an empty name either.
    SurfaceOverridesComponent empty;
    empty.overrides.push_back(SurfaceOverride{});
    MeshMaterial anonymous = body;
    anonymous.name.clear();
    CHECK_NEAR(RenderSystem::ResolveSurface(anonymous, &empty).baseColor.x, 0.5f);
}

static void testTwoTeamsShareOneModel() {
    // The whole point, in the shape HUSK uses it: one mesh material, two
    // entities, two different answers - and neither writes into the other.
    const MeshMaterial body = surfaceNamed("BODY", glm::vec4(0.16f, 0.155f, 0.165f, 1.0f));

    SurfaceOverridesComponent player;
    SurfaceOverride teal;
    teal.surface = "BODY";
    teal.albedoColor = glm::vec4(0.20f, 0.40f, 0.55f, 1.0f);
    player.overrides.push_back(teal);

    SurfaceOverridesComponent enemy;
    SurfaceOverride rust;
    rust.surface = "BODY";
    rust.albedoColor = glm::vec4(0.50f, 0.19f, 0.13f, 1.0f);
    enemy.overrides.push_back(rust);

    CHECK_NEAR(RenderSystem::ResolveSurface(body, &player).baseColor.z, 0.55f);
    CHECK_NEAR(RenderSystem::ResolveSurface(body, &enemy).baseColor.x, 0.50f);

    // The FILE's material is unchanged by either, which is what makes it safe
    // for the mesh to be shared: it belongs to the mesh, not to an entity, and
    // an in-place override would colour every other unit drawing the same model.
    CHECK_NEAR(body.baseColor.x, 0.16f);
}

static void testOverridesSurviveASaveAndLoad() {
    cleanup();
    entt::registry registry;
    const auto entity = makeEntity(registry, "Unit");
    auto& surfaces = registry.emplace<SurfaceOverridesComponent>(entity);
    SurfaceOverride entry;
    entry.surface = "BODY";
    entry.albedoColor = glm::vec4(0.20f, 0.40f, 0.55f, 1.0f);
    entry.roughness = 0.6f;
    entry.emissiveColor = glm::vec3(0.1f, 0.2f, 0.3f);
    entry.emissiveStrength = 2.0f;
    surfaces.overrides.push_back(entry);

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("SurfaceOverrides") != std::string::npos, "the list was written");
    CHECK_MSG(text.find("BODY") != std::string::npos, "and the surface it names");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);

    bool found = false;
    for (auto e : loaded.view<SurfaceOverridesComponent>()) {
        const auto& back = loaded.get<SurfaceOverridesComponent>(e);
        found = true;
        CHECK_MSG(back.overrides.size() == size_t{1}, "one override came back");
        if (back.overrides.empty()) break;
        CHECK_MSG(back.overrides[0].surface == "BODY", back.overrides[0].surface);
        CHECK_NEAR(back.overrides[0].albedoColor.z, 0.55f);
        CHECK_NEAR(back.overrides[0].roughness, 0.6f);
        CHECK_NEAR(back.overrides[0].emissiveStrength, 2.0f);

        // And the lookup works on the loaded copy, which is what the draw loop
        // will do with it.
        CHECK_MSG(back.Find("BODY") != nullptr, "and it can still be found by name");
        CHECK_MSG(back.Find("DARK") == nullptr, "without matching a surface it does not name");
    }
    CHECK_MSG(found, "the entity came back with its overrides");
    cleanup();
}

// --- material descriptor sets going back to the pool -----------------------
//
// TextureRegistry cannot be built here: it needs a device. What it DECIDES can,
// and that is where both of its failures were. Neither was visible: a pool
// that never took a set back threw ErrorOutOfPoolMemory hundreds of drops in,
// while the cache it checked held a few dozen sets. Walking Magic Portals'
// lightmapped levels in one process did exactly that, at the 44th level.
// The Vulkan calls themselves - the free, and its deferral past the frames in
// flight - are proved only by that walk (MagicPortals --visit-levels).

// The registry's own key shape: one id per binding of the material layout.
using SetKey = std::array<uint32_t, VulkanPipeline::kMaterialBindingCount>;

static void testASetDroppedFromTheCacheStillFillsThePool() {
    // The undercount itself. Dropped from the cache, a set is still allocated
    // until its deferred free runs, so the room is not there yet.
    MaterialSets::Ledger ledger(3);
    std::map<SetKey, int> cache;
    for (int i = 0; i < 3; ++i) {
        cache.emplace(SetKey{uint32_t(i), 100, 200, 300, 400}, 1000 + i);
        ledger.Taken();
    }
    CHECK_MSG(!ledger.HasRoom(), "three sets taken fill a pool of three");

    const std::vector<int> dropped = MaterialSets::TakeNaming(cache, {1});
    CHECK_EQ(dropped.size(), size_t{1});
    CHECK_EQ(cache.size(), size_t{2});
    CHECK_MSG(!ledger.HasRoom(),
              "a set out of the cache and not yet freed still occupies the pool; the cache's size "
              "said there was room, and the allocation threw");
    CHECK_EQ(ledger.Live(), uint32_t{3});

    CHECK_MSG(ledger.GivenBack(), "the deferred free gives it back");
    CHECK_MSG(ledger.HasRoom(), "and only then is there room");
    CHECK_EQ(ledger.Live(), uint32_t{2});
    CHECK_EQ(ledger.Live(), static_cast<uint32_t>(cache.size()));
}

static void testGivingBackWhatWasNeverTakenChangesNothing() {
    // A double free is a bug to report. Wrapped instead, the count would read
    // four billion and every material after it would draw the fallback.
    MaterialSets::Ledger ledger(2);
    ledger.Taken();
    CHECK(ledger.GivenBack());
    CHECK_MSG(!ledger.GivenBack(), "nothing is live, so nothing can be given back");
    CHECK_EQ(ledger.Live(), uint32_t{0});
    CHECK_MSG(ledger.HasRoom(), "and the pool is still usable");
}

static void testEveryBindingIsSearchedForADeadTexture() {
    // A dropped texture takes every set naming it, in whichever binding: a
    // set left naming a destroyed image is the null-sampler bug. The key is the
    // whole quadruple; the search must be too, and it must hand back what it
    // took, which the two hand-written loops it replaced simply erased.
    //
    // The overlay binding is the one the port drops most: a level's lightmaps
    // are invalidated every time it unloads.
    std::map<SetKey, int> cache{
        {SetKey{1, 2, 3, 15, 19}, 10},    // albedo
        {SetKey{4, 5, 6, 15, 19}, 20},
        {SetKey{7, 1, 9, 15, 19}, 30},    // normal
        {SetKey{10, 11, 1, 15, 19}, 40},  // ORM
        {SetKey{12, 13, 14, 15, 19}, 50},
        {SetKey{16, 17, 18, 1, 19}, 60},  // overlay
        {SetKey{20, 21, 22, 23, 1}, 70},  // gloss
    };

    CHECK_MSG(MaterialSets::TakeNaming(cache, {}).empty(), "no dead ids take nothing");
    CHECK_MSG(MaterialSets::TakeNaming(cache, {99}).empty(), "an id no set names takes nothing");
    CHECK_EQ(cache.size(), size_t{7});

    const std::vector<int> taken = MaterialSets::TakeNaming(cache, {1});
    CHECK_EQ(taken.size(), size_t{5});
    CHECK_MSG(taken == std::vector<int>({10, 30, 40, 60, 70}),
              "every binding that names it, the overlay's and the gloss map's too, in key order");
    CHECK_EQ(cache.size(), size_t{2});
    CHECK_MSG(cache.count(SetKey{4, 5, 6, 15, 19}) == 1 && cache.count(SetKey{12, 13, 14, 15, 19}) == 1,
              "and nothing that does not");

    const std::vector<int> two = MaterialSets::TakeNaming(cache, {13, 5});
    CHECK_MSG(two == std::vector<int>({20, 50}), "several dead ids at once, as one Invalidate drops both colour spaces");
    CHECK_MSG(cache.empty(), "leaving nothing");
}

static void testThePoolHoldsTheWalkWithRoomToSpare() {
    // The cap the lighting design asks for: twice the old 512. At most 21
    // lightmaps in one Magic Portals level and 730 in the game; with sets given
    // back, the walk through all of them twice peaked at 96 live.
    CHECK_EQ(MaterialSets::kMaxSets, uint32_t{1024});
    MaterialSets::Ledger ledger(MaterialSets::kMaxSets);
    CHECK_EQ(ledger.Capacity(), uint32_t{1024});
    CHECK(ledger.HasRoom());
}

// --- clamp-to-edge: a second sampler over the same image --------------------
//
// A 2D sprite drawn magnified or at a sub-pixel position samples half a texel
// past its border, and under repeat that half texel is the OPPOSITE edge: a
// claw whose arm leaves its picture on the left drew a line of arm down its
// right (Magic Portals 2-32), a ramp opaque along its bottom row a dark line
// above its top (2-01). MaterialComponent::clampToEdge reads a material's maps
// clamped. What the registry decides is pinned here; that the sampler it binds
// really clamps is proved on the port's frames (the claw's line gone, with the
// arm column cleared as the control), since no suite here has a device.

static void testAMaterialReadsEachTexturesOwnWrapUnlessItClamps() {
    using Wrap = vk::SamplerAddressMode;
    // (a) An image a game uploaded clamped (UploadRGBA's address mode), under a
    // material that says nothing: still clamped. A shared repeat sampler here
    // would undo what the game asked for at upload.
    CHECK_MSG(MaterialSets::WrapFor(Wrap::eClampToEdge, false) == Wrap::eClampToEdge,
              "an image uploaded clamped keeps its clamp under a default material");
    // (b) A file Acquire loaded - uploaded with the default, repeat - under a
    // default material: still repeat, which a tiled floor needs.
    CHECK_MSG(MaterialSets::WrapFor(Wrap::eRepeat, false) == Wrap::eRepeat,
              "a file-loaded image keeps repeat under a default material");
    // Whatever the image's own wrap is, the default leaves it alone.
    CHECK(MaterialSets::WrapFor(Wrap::eMirroredRepeat, false) == Wrap::eMirroredRepeat);
    // (c) The flag clamps, whatever the image was uploaded with.
    CHECK_MSG(MaterialSets::WrapFor(Wrap::eRepeat, true) == Wrap::eClampToEdge,
              "the flag clamps a file-loaded image");
    CHECK_MSG(MaterialSets::WrapFor(Wrap::eClampToEdge, true) == Wrap::eClampToEdge,
              "and an image uploaded clamped stays clamped - its own sampler, no twin");
    CHECK(MaterialSets::WrapFor(Wrap::eMirroredRepeat, true) == Wrap::eClampToEdge);

    // Off by default everywhere a picture can ask for it, so every material and
    // every HUD quad written before it draws as it did.
    CHECK_MSG(!MaterialComponent{}.clampToEdge, "a material reads its own wraps by default");
    CHECK_MSG(!ScreenOverlay::Quad{}.clampToEdge, "and so does a screen overlay quad");
    CHECK(!RenderSystem::OpaqueDraw{}.clampToEdge);
    CHECK(!RenderSystem::TransparentDraw{}.clampToEdge);
}

// What a file's .meta settings make of its upload (TextureRegistry::
// ChooseUpload) and how a nearest sampler moves between levels (VulkanImage::
// MipmapModeFor) - the decisions, since no suite here has a device to upload
// with. Wolf Brigade's port names all four keys on each of its 38 sprites to
// draw them as Godot imported them: one level, clamped or tiled, the alpha
// border fixed, and nearest for its pixel art.

static void testAFilesMetaDecidesItsUpload() {
    // Nothing asked: the upload every file had.
    const auto plain = TextureRegistry::ChooseUpload(AssetDatabase::TextureSettings{});
    CHECK_MSG(plain.filter == vk::Filter::eLinear &&
                  plain.addressMode == vk::SamplerAddressMode::eRepeat && plain.mipmaps &&
                  !plain.fixAlphaBorder,
              "no settings: linear, repeat, a mip chain, the pixels as decoded");

    AssetDatabase::TextureSettings asked;
    asked.filter = AssetDatabase::TextureFilter::Nearest;
    asked.wrap = AssetDatabase::TextureWrap::Clamp;
    asked.mipmaps = false;
    asked.fixAlphaBorder = true;
    const auto all = TextureRegistry::ChooseUpload(asked);
    CHECK(all.filter == vk::Filter::eNearest);
    CHECK(all.addressMode == vk::SamplerAddressMode::eClampToEdge);
    CHECK_MSG(!all.mipmaps, "one level");
    CHECK_MSG(all.fixAlphaBorder, "the alpha border fixed before upload");

    // One at a time, so no setting rides on another.
    AssetDatabase::TextureSettings clampOnly;
    clampOnly.wrap = AssetDatabase::TextureWrap::Clamp;
    const auto clamp = TextureRegistry::ChooseUpload(clampOnly);
    CHECK_MSG(clamp.addressMode == vk::SamplerAddressMode::eClampToEdge &&
                  clamp.filter == vk::Filter::eLinear && clamp.mipmaps && !clamp.fixAlphaBorder,
              "the wrap alone");

    // Nearest means nearest between levels too, and linear stays linear -
    // every sampler before this was linear between levels.
    CHECK(VulkanImage::MipmapModeFor(vk::Filter::eNearest) == vk::SamplerMipmapMode::eNearest);
    CHECK(VulkanImage::MipmapModeFor(vk::Filter::eLinear) == vk::SamplerMipmapMode::eLinear);
}

// The layout pairs VulkanImage::TransitionLayout can record, read as a table
// because no suite here has a device to record one with.
//
// UIImageStore::Update re-uploads an image in place - it is what a fog-of-war
// texture needs - by moving it ShaderReadOnly -> TransferDst, copying, and moving
// it back. The first of those pairs was not in the table, so TransitionLayout
// threw, and a throw out of a game's tick ends the process. Nothing built a
// UIImageStore, so nothing saw it: every call to Update failed the same way.

static void testEveryTransitionAnUploadAsksForIsInTheTable() {
    using L = vk::ImageLayout;
    using Access = vk::AccessFlagBits;
    using Stage = vk::PipelineStageFlagBits;

    // The first upload of an image: nothing in it yet, written, then read.
    const auto toWrite = VulkanImage::BarrierFor(L::eUndefined, L::eTransferDstOptimal);
    CHECK_MSG(toWrite.has_value(), "Undefined -> TransferDst");
    if (toWrite) {
        CHECK(toWrite->srcAccess == vk::AccessFlags{});
        CHECK(toWrite->dstAccess == vk::AccessFlags{Access::eTransferWrite});
        CHECK(toWrite->srcStage == vk::PipelineStageFlags{Stage::eTopOfPipe});
        CHECK(toWrite->dstStage == vk::PipelineStageFlags{Stage::eTransfer});
    }

    const auto toRead = VulkanImage::BarrierFor(L::eTransferDstOptimal, L::eShaderReadOnlyOptimal);
    CHECK_MSG(toRead.has_value(), "TransferDst -> ShaderReadOnly");
    if (toRead) {
        CHECK(toRead->srcAccess == vk::AccessFlags{Access::eTransferWrite});
        CHECK(toRead->dstAccess == vk::AccessFlags{Access::eShaderRead});
        CHECK(toRead->srcStage == vk::PipelineStageFlags{Stage::eTransfer});
        CHECK(toRead->dstStage == vk::PipelineStageFlags{Stage::eFragmentShader});
    }

    // Writing it AGAIN, which is what UIImageStore::Update does: an image a
    // shader has been sampling goes back to being a transfer target. A write
    // after a read is an execution dependency and nothing more - the copy has to
    // wait for the fragment shader that was reading, and there are no earlier
    // writes to make available, so the source access is empty.
    const auto again = VulkanImage::BarrierFor(L::eShaderReadOnlyOptimal, L::eTransferDstOptimal);
    CHECK_MSG(again.has_value(),
              "ShaderReadOnly -> TransferDst: UIImageStore::Update asks for it on every call");
    if (again) {
        CHECK(again->srcAccess == vk::AccessFlags{});
        CHECK(again->dstAccess == vk::AccessFlags{Access::eTransferWrite});
        CHECK(again->srcStage == vk::PipelineStageFlags{Stage::eFragmentShader});
        CHECK(again->dstStage == vk::PipelineStageFlags{Stage::eTransfer});
    }
}

static void testAPairNobodyHasWrittenABarrierForIsRefused() {
    using L = vk::ImageLayout;

    // Refused, not guessed at: a barrier with the wrong stages is a hazard
    // validation may or may not catch, where a refusal is seen at once.
    CHECK_MSG(!VulkanImage::BarrierFor(L::eUndefined, L::eShaderReadOnlyOptimal).has_value(),
              "an image cannot go from nothing to readable without being written");
    CHECK(!VulkanImage::BarrierFor(L::eShaderReadOnlyOptimal, L::eShaderReadOnlyOptimal).has_value());
    CHECK(!VulkanImage::BarrierFor(L::eTransferDstOptimal, L::eTransferDstOptimal).has_value());
    CHECK(!VulkanImage::BarrierFor(L::eShaderReadOnlyOptimal, L::eUndefined).has_value());
    CHECK(!VulkanImage::BarrierFor(L::eColorAttachmentOptimal, L::eShaderReadOnlyOptimal).has_value());
}

// Whether a decoded image is one the device can hold, decided before anything is
// created (TextureRegistry::FitsTheDevice). A PNG can be any size, and the device's
// answer to one past maxImageDimension2D was an exception out of the image
// constructor - fatal - with the decoded pixels never freed. The refusal itself
// needs a device; the boundary does not.
static void testAnImagePastTheDeviceLimitIsRefusedBeforeItIsMade() {
    constexpr uint32_t kVulkanMinimum = 4096;   // the least a device may report
    CHECK(TextureRegistry::FitsTheDevice(1, 1, kVulkanMinimum));
    CHECK(TextureRegistry::FitsTheDevice(4096, 4096, kVulkanMinimum));
    CHECK_MSG(!TextureRegistry::FitsTheDevice(4097, 1, kVulkanMinimum), "one pixel too wide");
    CHECK_MSG(!TextureRegistry::FitsTheDevice(1, 4097, kVulkanMinimum), "one pixel too tall");
    CHECK_MSG(!TextureRegistry::FitsTheDevice(40000, 40000, 16384), "a 40000 x 40000 PNG on a 16384 device");
    CHECK_MSG(!TextureRegistry::FitsTheDevice(0, 16, 16384), "an empty axis is not an image");
    CHECK_MSG(!TextureRegistry::FitsTheDevice(16, 0, 16384), "either axis");
    CHECK(TextureRegistry::FitsTheDevice(16384, 16384, 16384));
    CHECK_MSG(!TextureRegistry::FitsTheDevice(0xFFFFFFFFu, 0xFFFFFFFFu, 16384), "and the largest a uint32 can say");
}

static void testTheSameMapsReadBothWaysAreTwoSetsAndBothGo() {
    // One descriptor holds one sampler, so the wrap is part of the SET's key -
    // and only of the set's: the texture's own key, by path, is untouched, so
    // nothing is uploaded twice and Invalidate drops one image.
    using Key = MaterialSets::Key<VulkanPipeline::kMaterialBindingCount>;
    const SetKey ids{12, 13, 14, 15, 16};
    std::map<Key, int> cache;
    cache.emplace(Key{ids, false}, 10);
    cache.emplace(Key{ids, true}, 20);
    CHECK_MSG(cache.size() == 2, "the same five ids, read both ways, are two sets");
    CHECK((Key{ids, false} != Key{ids, true}));
    CHECK_MSG(cache.at(Key{ids, false}) == 10 && cache.at(Key{ids, true}) == 20,
              "each found under its own wrap");

    // The wrap is not a texture: a key that clamps names no id 1, which is
    // what a bool searched as an id would have matched.
    std::map<Key, int> other{{Key{SetKey{2, 3, 4, 5, 6}, true}, 30}};
    CHECK_MSG(MaterialSets::TakeNaming(other, {1}).empty(), "the clamp is never searched as an id");
    CHECK_EQ(other.size(), size_t{1});

    // A dead texture takes every set naming it, both wraps: a clamped set left
    // pointing at a destroyed image is the same null-sampler bug as a plain one.
    cache.emplace(Key{SetKey{20, 21, 22, 23, 24}, true}, 30);
    const std::vector<int> taken = MaterialSets::TakeNaming(cache, {14});
    CHECK_MSG(taken == std::vector<int>({10, 20}), "both wraps of a set naming it, in key order");
    CHECK_EQ(cache.size(), size_t{1});
    CHECK_MSG(cache.count(Key{SetKey{20, 21, 22, 23, 24}, true}) == 1, "and nothing that does not");
}

// The engine's own calls say which way a set reads; a caller from before the
// switch - the four- and five-id forms above - still compiles and reads each
// map with its own wrap.
template <typename Registry>
concept TakesTheWrap = requires(Registry& registry) {
    { registry.AcquireMaterialSet(0u, 1u, 2u, 4u, 0u, true) } -> std::same_as<vk::DescriptorSet>;
};
static_assert(TakesTheWrap<TextureRegistry>, "a set can be asked for clamped");

static void testClampToEdgeSurvivesASaveAndLoadAndIsWrittenOnlyWhenSet() {
    // Written only when set, so a scene that never clamped saves to the bytes
    // it saved before the switch; and it has to be written at all, or Play and
    // Stop - which go through this text - would quietly turn it off.
    cleanup();
    entt::registry registry;
    makeEntity(registry, "Plain");
    const std::string plain = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(plain.find("ClampToEdge") == std::string::npos, "no key for a material that does not clamp");

    const auto sprite = makeEntity(registry, "Sprite");
    registry.get<MaterialComponent>(sprite).clampToEdge = true;
    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("\"ClampToEdge\": true") != std::string::npos, "the key for one that does");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    int clamped = 0;
    int own = 0;
    for (auto [e, tag, material] : loaded.view<TagComponent, MaterialComponent>().each()) {
        (void)e;
        if (tag.tag == "Sprite") clamped += material.clampToEdge ? 1 : 0;
        if (tag.tag == "Plain") own += material.clampToEdge ? 0 : 1;
    }
    CHECK_MSG(clamped == 1, "the sprite came back clamping");
    CHECK_MSG(own == 1, "and the plain material came back reading its own wraps");
    cleanup();
}

// The same promise for HK10's flag: a scene that never asked for the bias saves to the bytes it saved before it, one
// that did says so, and Play and Stop (which go through this text) keep it.
static void testGroundBiasSurvivesASaveAndLoadAndIsWrittenOnlyWhenSet() {
    cleanup();
    entt::registry registry;
    const auto plainEntity = makeEntity(registry, "Plain");
    registry.get<MaterialComponent>(plainEntity).transparent = true;
    const std::string plain = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(plain.find("GroundBias") == std::string::npos, "no key for a material that asks for no bias");

    const auto decal = makeEntity(registry, "Decal");
    registry.get<MaterialComponent>(decal).transparent = true;
    registry.get<MaterialComponent>(decal).groundBias = true;
    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("\"GroundBias\": true") != std::string::npos, "the key for one that does");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    int biased = 0;
    int unbiased = 0;
    for (auto [e, tag, material] : loaded.view<TagComponent, MaterialComponent>().each()) {
        (void)e;
        if (tag.tag == "Decal") biased += material.groundBias ? 1 : 0;
        if (tag.tag == "Plain") unbiased += material.groundBias ? 0 : 1;
    }
    CHECK_MSG(biased == 1, "the decal came back biased");
    CHECK_MSG(unbiased == 1, "and the plain material came back without it");
    CHECK_MSG(SceneSerializer::SerializeToString(loaded) == text, "and saves again to the same text");
    cleanup();
}

// --- a game's surface shader on a material (HK9 step 2) ----------------------

static void testASurfaceShaderSurvivesASaveAndLoadAndIsWrittenOnlyWhenSet() {
    cleanup();
    entt::registry registry;
    const auto plainEntity = makeEntity(registry, "Plain");
    (void)plainEntity;
    const std::string plain = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(plain.find("Surface") == std::string::npos, "no surface keys for a material that names no shader and sets no number");

    const auto lava = makeEntity(registry, "Lava");
    {
        auto& material = registry.get<MaterialComponent>(lava);
        material.surfaceShaderPath = "assets/shaders/lava.frag.spv";
        material.surfaceParams = {glm::vec4(1.0f, 2.0f, 3.0f, 4.0f), glm::vec4(-0.5f, 0.0f, 0.25f, 8.0f), glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)};
    }
    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("\"SurfaceShader\": \"assets/shaders/lava.frag.spv\"") != std::string::npos, "the shader is named by path");
    CHECK_MSG(text.find("\"SurfaceParams\"") != std::string::npos, "and the numbers are written");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    int lavas = 0;
    int plains = 0;
    const std::array<glm::vec4, 3> zero{glm::vec4(0.0f), glm::vec4(0.0f), glm::vec4(0.0f)};
    for (auto [e, tag, material] : loaded.view<TagComponent, MaterialComponent>().each()) {
        (void)e;
        if (tag.tag == "Lava") {
            lavas += material.surfaceShaderPath == "assets/shaders/lava.frag.spv" &&
                             material.surfaceParams == registry.get<MaterialComponent>(lava).surfaceParams
                         ? 1
                         : 0;
        }
        if (tag.tag == "Plain") plains += material.surfaceShaderPath.empty() && material.surfaceParams == zero ? 1 : 0;
    }
    CHECK_MSG(lavas == 1, "the shader and its twelve numbers came back");
    CHECK_MSG(plains == 1, "and the plain material came back with neither");
    CHECK_MSG(SceneSerializer::SerializeToString(loaded) == text, "and saves again to the same text");

    // Numbers without a shader are still the material's, and are kept.
    registry.get<MaterialComponent>(lava).surfaceShaderPath.clear();
    const std::string numbersOnly = SceneSerializer::SerializeToString(registry);
    CHECK(numbersOnly.find("\"SurfaceShader\"") == std::string::npos);
    CHECK(numbersOnly.find("\"SurfaceParams\"") != std::string::npos);
    cleanup();
}

static void testADrawThatUsesASurfaceShaderCarriesItsTwelveNumbers() {
    entt::registry registry;
    const auto entity = makeEntity(registry, "Lava");
    auto& material = registry.get<MaterialComponent>(entity);
    material.albedoColor = glm::vec4(0.2f, 0.4f, 0.6f, 0.8f);
    material.roughness = 0.3f;
    material.emissiveColor = glm::vec3(1.0f);
    material.emissiveStrength = 2.0f;
    material.surfaceShaderPath = "assets/shaders/lava.frag.spv";
    material.surfaceParams = {glm::vec4(1.0f, 2.0f, 3.0f, 4.0f), glm::vec4(5.0f, 6.0f, 7.0f, 8.0f), glm::vec4(9.0f, 10.0f, 11.0f, 12.0f)};
    const glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(3.0f, 4.0f, 5.0f));

    // A draw that falls back to the stock pipeline (no shader id) writes the stock record, whatever the material names.
    const PushConstantData stock = RenderSystem::BuildRecord(registry, entity, model);
    CHECK_MSG(stock.albedoColor == material.albedoColor, "the colour, not the params");
    CHECK(stock.material == glm::vec4(0.3f, material.metallic, material.ao, 0.0f));
    CHECK(glm::vec3(stock.emissive) == glm::vec3(2.0f));

    const PushConstantData custom = RenderSystem::BuildRecord(registry, entity, model, nullptr, 7u);
    CHECK_MSG(custom.albedoColor == material.surfaceParams[0], "param 0 where the colour was");
    CHECK_MSG(custom.material == material.surfaceParams[1], "param 1 where the material factors were");
    CHECK_MSG(custom.emissive == material.surfaceParams[2], "param 2 where the emission was");
    CHECK(custom.model == model);
    CHECK_EQ(custom.flags, stock.flags);
    CHECK_EQ(custom.probeIndex, stock.probeIndex);
    CHECK_EQ(custom.skinPaletteBase, stock.skinPaletteBase);

    // An imported surface's colours do not reach a custom shader either: the params win over the section.
    MeshMaterial section{};
    section.present = true;
    section.baseColor = glm::vec4(0.5f);
    section.alphaCutoff = 0.5f;
    const PushConstantData onSection = RenderSystem::BuildRecord(registry, entity, model, &section, 7u);
    CHECK(onSection.albedoColor == material.surfaceParams[0] && onSection.material == material.surfaceParams[1] &&
          onSection.emissive == material.surfaceParams[2]);

    // Nor does a 2D sprite's packing; its flags stay.
    material.unlit = true;
    material.sprite2D.enabled = true;
    const PushConstantData sprite = RenderSystem::BuildRecord(registry, entity, model, nullptr, 7u);
    CHECK((sprite.flags & PushConstantData::kSprite2D) != 0);
    CHECK(sprite.albedoColor == material.surfaceParams[0] && sprite.emissive == material.surfaceParams[2]);
}

static void testTheSignatureFollowsTheShaderAndItsBlend() {
    MaterialComponent material{};
    const auto sign = [&] { return RenderSystem::ResourceSignature(nullptr, &material, 1, 1, true); };
    const uint64_t plain = sign();
    material.transparent = true;
    material.groundBias = true;
    material.blend = MaterialComponent::BlendMode::Additive;
    CHECK_MSG(sign() == plain, "without a shader the blend selects nothing the sync resolves, and the signature is what it was");

    material.surfaceShaderPath = "a.spv";
    const uint64_t named = sign();
    CHECK_MSG(named != plain, "a named shader is resolved");
    material.surfaceShaderPath = "b.spv";
    CHECK_MSG(sign() != named, "and another path again");
    material.surfaceShaderPath = "a.spv";
    CHECK(sign() == named);
    material.blend = MaterialComponent::BlendMode::Premultiplied;
    CHECK_MSG(sign() != named, "the blend chooses the pipeline");
    material.blend = MaterialComponent::BlendMode::Additive;
    material.groundBias = false;
    CHECK_MSG(sign() != named, "and the bias");
    material.groundBias = true;
    material.transparent = false;
    CHECK_MSG(sign() != named, "and whether it is blended at all");
    material.transparent = true;
    material.surfaceParams[0].x = 1.0f;
    CHECK_MSG(sign() == named, "the numbers are record data: a change of them needs no resolve");
}

// --- the fourth map, the 2D record and the premultiplied blend -------------
//
// The overlay is a fourth binding in every material set, and the choices that
// can be wrong without a picture showing it are all here: which neutral a slot
// with no texture gets, where the switches and the light mask sit in the flags
// word and whether the shader reads them from the same bits, what a 2D sprite
// writes over the fields the unlit path never reads, and the factors the
// premultiplied pipeline composites with. None of it needs a device.

static void testAMaterialSetHasFiveBindingsAndTheOverlayIsThird() {
    // Appended, so no binding before it moved: the overlay is still 3.
    CHECK_EQ(VulkanPipeline::kMaterialBindingCount, uint32_t{5});
    CHECK_EQ(VulkanPipeline::kOverlayBinding, uint32_t{3});
    CHECK_EQ(VulkanPipeline::kGlossBinding, uint32_t{4});
    CHECK_EQ(sizeof(SetKey) / sizeof(uint32_t), size_t{5});
    // The fragment stage's sampler count, against the sixteen every device
    // guarantees (maxPerStageDescriptorSamplers).
    CHECK(VulkanPipeline::kSamplersPerSceneSet + VulkanPipeline::kMaterialBindingCount <= 16u);
    // The scene set's storage buffers, which size the descriptor pool (bindings
    // 2, 5-7, 10, 11, 12, 13). createDescriptorSetLayout throws if the layout
    // and this number ever disagree; this pins the number itself.
    CHECK_EQ(VulkanPipeline::kStorageBuffersPerSceneSet, uint32_t{8});
}

// HK6 step 8: what set 0 asks of the fragment stage, read from the layout itself. The scene's depth is a sampled image with no sampler of its own, so
// it is a fourteenth sampled image and no fourteenth sampler; both under the sixteen every device guarantees (renderer/SceneLimits.hpp).
static void testTheSceneSetGivesTheDepthASampledImageAndNoSampler() {
    for (const bool compact : {false, true}) {
        uint32_t samplers = 0, sampledImages = 0;
        bool depth = false;
        for (const vk::DescriptorSetLayoutBinding& binding : VulkanPipeline::SceneSetLayoutBindings(compact)) {
            if (binding.binding == VulkanPipeline::kSceneDepthBinding) {
                depth = binding.descriptorType == vk::DescriptorType::eSampledImage && binding.descriptorCount == 1 &&
                        binding.stageFlags == vk::ShaderStageFlags{vk::ShaderStageFlagBits::eFragment};
            }
            if (!(binding.stageFlags & vk::ShaderStageFlagBits::eFragment)) continue;
            if (binding.descriptorType == vk::DescriptorType::eCombinedImageSampler) samplers += binding.descriptorCount;
            if (binding.descriptorType == vk::DescriptorType::eCombinedImageSampler ||
                binding.descriptorType == vk::DescriptorType::eSampledImage) {
                sampledImages += binding.descriptorCount;
            }
        }
        CHECK_MSG(depth, compact ? "compact set" : "full set");
        CHECK_EQ(samplers + VulkanPipeline::kMaterialBindingCount, kSceneFragmentSamplers);
        CHECK_EQ(sampledImages + VulkanPipeline::kMaterialBindingCount, kSceneFragmentSampledImages);
    }
    CHECK_EQ(kSceneFragmentSamplers, uint32_t{15});        // HK8 step 3: two more cube maps than the thirteen
    CHECK_EQ(kSceneFragmentSampledImages, uint32_t{16});   // those and the depth: every one the minimum limit has
}

// A game written before the gloss map asks for a sprite's set by four ids
// (Magic Portals' --visit-levels does). Held at compile time, because the
// registry cannot be built without a device: that call must still compile,
// and so must the five-id one the engine makes.
template <typename Registry>
concept TakesFourMaps = requires(Registry& registry) {
    { registry.AcquireMaterialSet(0u, 1u, 2u, 4u) } -> std::same_as<vk::DescriptorSet>;
};
template <typename Registry>
concept TakesFiveMaps = requires(Registry& registry) {
    { registry.AcquireMaterialSet(0u, 1u, 2u, 4u, 0u) } -> std::same_as<vk::DescriptorSet>;
};
static_assert(TakesFourMaps<TextureRegistry>, "a caller from before the gloss map still compiles");
static_assert(TakesFiveMaps<TextureRegistry>, "and the engine's own five-id call does");

static void testASlotWithNoTextureFallsBackToItsOwnNeutral() {
    // Five textures exist (ids 0 to 4); an id past them names nothing. The
    // neutrals are distinct numbers so a slot handed another slot's neutral is
    // caught.
    // checker, flat normal, neutral ORM, black, and white for the gloss
    const SetKey fallbacks{103, 101, 102, 104, 100};
    const uint32_t count = 5;

    const SetKey named = MaterialSets::ResolveKey(SetKey{0, 1, 2, 4, 3}, count, fallbacks);
    CHECK_MSG(named == SetKey({0, 1, 2, 4, 3}), "ids that name textures are kept, every slot");

    const SetKey none = MaterialSets::ResolveKey(
        SetKey{0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu}, count, fallbacks);
    CHECK_MSG(none == fallbacks, "each slot naming nothing gets its own neutral, in binding order");

    const SetKey onlyOverlay = MaterialSets::ResolveKey(SetKey{3, 1, 2, 5, 0}, count, fallbacks);
    CHECK_MSG(onlyOverlay[VulkanPipeline::kOverlayBinding] == 104,
              "an overlay past the end is black - white would add a full-bright copy of nothing");
    CHECK_MSG(onlyOverlay[0] == 3 && onlyOverlay[1] == 1 && onlyOverlay[2] == 2 && onlyOverlay[4] == 0,
              "and the others are left alone");

    const SetKey onlyGloss = MaterialSets::ResolveKey(SetKey{3, 1, 2, 4, 7}, count, fallbacks);
    CHECK_MSG(onlyGloss[VulkanPipeline::kGlossBinding] == 100,
              "a gloss past the end is its own neutral, white: a strength alone is a uniform gloss");
    CHECK_MSG(onlyGloss[VulkanPipeline::kOverlayBinding] == 4, "and the overlay beside it is left alone");

    const SetKey edge = MaterialSets::ResolveKey(SetKey{5, 4, 4, 4, 4}, count, fallbacks);
    CHECK_MSG(edge == SetKey({103, 4, 4, 4, 4}), "the last id is a texture; one past it is not");
}

static void testAPremultipliedColourIsTakenWhole() {
    VulkanPipelineOptions options;
    options.blendEnable = true;
    options.blendEquation = BlendEquation::Premultiplied;
    const vk::PipelineColorBlendAttachmentState blend = ColorBlendFor(options);
    CHECK(blend.blendEnable == VK_TRUE);
    CHECK_MSG(blend.srcColorBlendFactor == vk::BlendFactor::eOne,
              "the colour already carries its alpha, so it is not weighted again");
    CHECK(blend.dstColorBlendFactor == vk::BlendFactor::eOneMinusSrcAlpha);
    CHECK(blend.colorBlendOp == vk::BlendOp::eAdd);
    CHECK_MSG(blend.srcAlphaBlendFactor == vk::BlendFactor::eOne &&
                  blend.dstAlphaBlendFactor == vk::BlendFactor::eOneMinusSrcAlpha &&
                  blend.alphaBlendOp == vk::BlendOp::eAdd,
              "and alpha composites as a mixed draw's does");

    // The two it joins are what they were: a new equation must not move them.
    VulkanPipelineOptions mix;
    mix.blendEnable = true;
    CHECK(ColorBlendFor(mix).srcColorBlendFactor == vk::BlendFactor::eSrcAlpha);
    CHECK(ColorBlendFor(mix).dstColorBlendFactor == vk::BlendFactor::eOneMinusSrcAlpha);
    CHECK(ColorBlendFor(mix).srcAlphaBlendFactor == vk::BlendFactor::eOne);
    VulkanPipelineOptions add = mix;
    add.blendEquation = BlendEquation::Add;
    CHECK(ColorBlendFor(add).srcColorBlendFactor == vk::BlendFactor::eSrcAlpha);
    CHECK(ColorBlendFor(add).dstColorBlendFactor == vk::BlendFactor::eOne);
    CHECK(ColorBlendFor(add).srcAlphaBlendFactor == vk::BlendFactor::eZero);
}

static void testTheSwitchesTheSlotAndTheMaskShareAWordWithoutTouching() {
    // Unlit, 2D, normal-down and premultiplied in the low byte, the slot in the
    // twelve bits above, the light mask in the eight above that. Packing any
    // of them must leave the others exactly as they were.
    CHECK_EQ(PushConstantData::kUnlit, 1);
    CHECK_EQ(PushConstantData::kSprite2D, 2);
    CHECK_EQ(PushConstantData::kNormalYDown, 4);
    CHECK_EQ(PushConstantData::kPremultiplied, 8);
    CHECK_EQ(PushConstantData::kVertical2D, 16);
    CHECK_EQ(PushConstantData::kBakedEye2D, 32);
    CHECK_EQ(PushConstantData::kLightAlphaTest2D, 64);
    CHECK_EQ(kLightMaskShift, kUvSlotShift + 12);

    const int32_t switches = PushConstantData::kUnlit | PushConstantData::kSprite2D |
                             PushConstantData::kNormalYDown | PushConstantData::kPremultiplied |
                             PushConstantData::kVertical2D | PushConstantData::kBakedEye2D |
                             PushConstantData::kLightAlphaTest2D;
    int32_t flags = PackUvSlot(switches, 4095);
    flags = PackLightMask(flags, 0xFF);
    CHECK_EQ(UnpackUvSlot(flags), 4095);
    CHECK_EQ(int(UnpackLightMask(flags)), 0xFF);
    CHECK_MSG((flags & 0xFF) == switches, "the switches survived both packings");
    CHECK_MSG(flags > 0, "and the sign bit was never reached");

    // Repacking replaces rather than accumulates, in both directions.
    flags = PackLightMask(flags, 0x02);
    CHECK_EQ(int(UnpackLightMask(flags)), 0x02);
    CHECK_EQ(UnpackUvSlot(flags), 4095);
    flags = PackUvSlot(flags, 7);
    CHECK_EQ(int(UnpackLightMask(flags)), 0x02);
    CHECK_EQ(UnpackUvSlot(flags), 7);
    CHECK_MSG((flags & 0xFF) == switches, "and the switches are still the switches");
    CHECK_EQ(int(UnpackLightMask(0)), 0);
}

static void testTheShaderReadsTheSwitchesFromTheSameBits() {
    // The same two-descriptions problem as the UV slot, for the new switches:
    // shader.frag spells each bit itself, and a disagreement draws a sprite
    // through the wrong exit with nothing else to say so.
    std::ifstream file("assets/shaders/shader.frag");
    CHECK_MSG(file.good(), "shader.frag must be readable from the working directory");
    if (!file.good()) return;
    const std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

    const auto declares = [&source](const std::string& name, int32_t bit) {
        const std::string line = "const int " + name + " = 1 << " + std::to_string(bit) + ";";
        const size_t at = source.find("const int " + name + " ");
        if (at == std::string::npos) return false;
        // Compared with the spacing taken out, so aligning the declarations
        // is not a failure.
        std::string found = source.substr(at, source.find(';', at) - at + 1);
        found.erase(std::remove(found.begin(), found.end(), ' '), found.end());
        std::string wanted = line;
        wanted.erase(std::remove(wanted.begin(), wanted.end(), ' '), wanted.end());
        return found == wanted;
    };
    const auto bitOf = [](int32_t flag) {
        int32_t bit = 0;
        while ((1 << bit) != flag) ++bit;
        return bit;
    };

    CHECK_MSG(declares("FLAG_SPRITE2D", bitOf(PushConstantData::kSprite2D)),
              "shader.frag's FLAG_SPRITE2D is PushConstantData::kSprite2D's bit");
    CHECK_MSG(declares("FLAG_NORMAL_Y_DOWN", bitOf(PushConstantData::kNormalYDown)),
              "FLAG_NORMAL_Y_DOWN is kNormalYDown's bit");
    CHECK_MSG(declares("FLAG_PREMULTIPLIED", bitOf(PushConstantData::kPremultiplied)),
              "FLAG_PREMULTIPLIED is kPremultiplied's bit");
    CHECK_MSG(declares("FLAG_VERTICAL_2D", bitOf(PushConstantData::kVertical2D)),
              "FLAG_VERTICAL_2D is kVertical2D's bit");
    CHECK_MSG(declares("FLAG_BAKED_EYE_2D", bitOf(PushConstantData::kBakedEye2D)),
              "FLAG_BAKED_EYE_2D is kBakedEye2D's bit");
    CHECK_MSG(declares("FLAG_LIGHT_ALPHA_TEST_2D", bitOf(PushConstantData::kLightAlphaTest2D)),
              "FLAG_LIGHT_ALPHA_TEST_2D is kLightAlphaTest2D's bit");

    const size_t maskAt = source.find("const int LIGHT_MASK_SHIFT");
    CHECK_MSG(maskAt != std::string::npos, "shader.frag declares LIGHT_MASK_SHIFT");
    if (maskAt == std::string::npos) return;
    std::string mask = source.substr(maskAt, source.find(';', maskAt) - maskAt + 1);
    mask.erase(std::remove(mask.begin(), mask.end(), ' '), mask.end());
    CHECK_MSG(mask == "constintLIGHT_MASK_SHIFT=" + std::to_string(kLightMaskShift) + ";",
              "LIGHT_MASK_SHIFT is kLightMaskShift: " + mask);

    CHECK_MSG(source.find("layout(set = 1, binding = " + std::to_string(VulkanPipeline::kOverlayBinding) +
                          ") uniform sampler2D overlayMap;") != std::string::npos,
              "the overlay is sampled from the binding the registry writes it to");
    CHECK_MSG(source.find("layout(set = 1, binding = " + std::to_string(VulkanPipeline::kGlossBinding) +
                          ") uniform sampler2D glossMap;") != std::string::npos,
              "and the gloss map from its own");
}

static void testTheShaderReadsThe2DLightsAsTheRendererWritesThem() {
    // Scene binding 12. Three more descriptions of one layout: GpuLight2D and its
    // header in core/Light2D.hpp, the buffer VulkanRenderer writes, and the block
    // shader.frag declares. A disagreement is not a validation error; it is every
    // sprite lit from somebody else's numbers, or a count read out of a light.
    std::ifstream file("assets/shaders/shader.frag");
    CHECK_MSG(file.good(), "shader.frag must be readable from the working directory");
    if (!file.good()) return;
    const std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

    // Compared with the spacing taken out, so aligning declarations is not a
    // failure and a changed word is.
    const auto squeezed = [](std::string text) {
        text.erase(std::remove_if(text.begin(), text.end(),
                                  [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }),
                   text.end());
        return text;
    };
    // The text from `start` to the first `end` after it, or empty.
    const auto between = [&source](const std::string& start, const std::string& end) {
        const size_t at = source.find(start);
        if (at == std::string::npos) return std::string();
        const size_t stop = source.find(end, at);
        if (stop == std::string::npos) return std::string();
        return source.substr(at, stop - at + end.size());
    };
    // Comments taken out, so the check reads the declaration and not its notes.
    const auto withoutComments = [](const std::string& text) {
        std::string out;
        size_t i = 0;
        while (i < text.size()) {
            if (text.compare(i, 2, "//") == 0) {
                while (i < text.size() && text[i] != '\n') ++i;
            } else {
                out += text[i++];
            }
        }
        return out;
    };

    CHECK_MSG(squeezed(withoutComments(between("struct Light2D {", "};"))) ==
                  "structLight2D{vec3position;floatrange;vec3color;uintlayers;};",
              "the shader's Light2D is GpuLight2D's four members, in its order");
    CHECK_EQ(offsetof(GpuLight2D, range), size_t(12));
    CHECK_EQ(offsetof(GpuLight2D, layers), size_t(28));

    CHECK_MSG(squeezed(withoutComments(between("layout(std430, set = 0, binding = 12)", "} light2D;"))) ==
                  "layout(std430,set=0,binding=12)readonlybufferLight2DBuffer{uintcount;floateyeMirrorY;"
                  "floateyeHeight;floatpassAlphaIntensity;Light2Dlights[];}light2D;",
              "binding 12 is a count, the eye's two numbers, the pass alpha's intensity and the lights: "
              "GpuLight2DHeader, 16 bytes");
    CHECK_EQ(sizeof(GpuLight2DHeader), size_t(16));
    CHECK_EQ(offsetof(GpuLight2DHeader, eyeMirrorY), size_t(4));
    CHECK_EQ(offsetof(GpuLight2DHeader, eyeHeight), size_t(8));
    CHECK_EQ(offsetof(GpuLight2DHeader, passAlphaIntensity), size_t(12));

    // The baked light's bit above the layer byte, and the pass's alpha reference.
    std::ostringstream baked;
    baked << "constuintLIGHT_BAKED_BIT=0x" << std::uppercase << std::hex << kLight2DBakedBit << "u;";
    CHECK_MSG(squeezed(between("const uint LIGHT_BAKED_BIT", ";")) == baked.str(),
              "LIGHT_BAKED_BIT is kLight2DBakedBit: " + baked.str());
    CHECK_MSG(kLight2DBakedBit > static_cast<uint32_t>(kLightMaskBits), "and it lies above every mask");
    CHECK_MSG(squeezed(between("const float LIGHT_PASS_ALPHA_REF", ";")) ==
                  "constfloatLIGHT_PASS_ALPHA_REF=1.5/255.0;",
              "LIGHT_PASS_ALPHA_REF is 1.5/255, as kLightPassAlphaRef");
    CHECK_NEAR(Light2D::kLightPassAlphaRef, 1.5f / 255.0f);

    CHECK_MSG(squeezed(between("const uint MAX_LIGHTS_2D", ";")) ==
                  "constuintMAX_LIGHTS_2D=" + std::to_string(kMaxLights2D) + "u;",
              "MAX_LIGHTS_2D is kMaxLights2D, the number the buffer is sized for");

    std::ostringstream bits;
    bits << "constuintLIGHT_MASK_BITS=0x" << std::uppercase << std::hex << kLightMaskBits << "u;";
    CHECK_MSG(squeezed(between("const uint LIGHT_MASK_BITS", ";")) == bits.str(),
              "and the mask it unpacks is as wide as PackLightMask packs: " + bits.str());

    // The loop reads what ApplySprite2D writes: the height from emissive.w and
    // the tint without ambient from emissive.rgb.
    CHECK_MSG(source.find("vec3 p = vec3(fragWorldPos.xy, instances[fragInstance].emissive.w);") !=
                  std::string::npos,
              "the light loop takes the surface's height from emissive.w");
    CHECK_MSG(source.find("vec3 tint = texel * instances[fragInstance].emissive.rgb;") != std::string::npos,
              "and the tint without the ambient from emissive.rgb");
    // And what the stand-up and the highlight write: the base line from
    // material.y, the strength from material.z, the power's bits from
    // probeIndex.
    CHECK_MSG(source.find("float baseY = instances[fragInstance].material.y;") != std::string::npos,
              "a standing sprite's base line is material.y");
    CHECK_MSG(source.find("float specularStrength = instances[fragInstance].material.z;") != std::string::npos,
              "the specular strength is material.z");
    CHECK_MSG(source.find("float specularPower = intBitsToFloat(instances[fragInstance].probeIndex);") !=
                  std::string::npos,
              "and the power is probeIndex's bits, as a float");
}

static void testA2DSpriteWritesItsRecordAndNothingElseDoes() {
    // A material that did not ask writes exactly what it wrote before: the
    // fields a 2D sprite repurposes are the PBR path's, and a lit surface
    // reading its roughness out of an overlay strength would look plausible.
    PushConstantData untouched{};
    untouched.albedoColor = glm::vec4(0.2f, 0.4f, 0.6f, 0.8f);
    untouched.material = glm::vec4(0.4f, 0.1f, 1.0f, 0.25f);
    untouched.emissive = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f);
    untouched.flags = PackUvSlot(PushConstantData::kUnlit, 9);

    MaterialComponent plain;
    plain.unlit = true;
    PushConstantData record = untouched;
    RenderSystem::ApplySprite2D(plain, record);
    CHECK_MSG(std::memcmp(&record, &untouched, sizeof(record)) == 0,
              "an unlit material without sprite2D leaves every byte of its record");

    MaterialComponent litSprite = plain;
    litSprite.unlit = false;
    litSprite.sprite2D.enabled = true;
    record = untouched;
    RenderSystem::ApplySprite2D(litSprite, record);
    CHECK_MSG(std::memcmp(&record, &untouched, sizeof(record)) == 0,
              "and so does a lit one that asks: the 2D record is the unlit path's");

    MaterialComponent sprite;
    sprite.unlit = true;
    sprite.albedoColor = glm::vec4(0.5f, 1.0f, 0.25f, 0.75f);
    sprite.alphaCutoff = 0.125f;
    sprite.sprite2D.enabled = true;
    sprite.sprite2D.ambient = glm::vec3(0.35f, 0.30f, 0.35f);
    sprite.sprite2D.height = -0.36f;
    sprite.sprite2D.lightMask = 0x03;
    sprite.sprite2D.normalYDown = true;
    sprite.sprite2D.overlayStrength = 0.5f;
    record = untouched;
    RenderSystem::ApplySprite2D(sprite, record);

    CHECK((record.flags & PushConstantData::kUnlit) != 0);
    CHECK((record.flags & PushConstantData::kSprite2D) != 0);
    CHECK((record.flags & PushConstantData::kNormalYDown) != 0);
    CHECK_MSG((record.flags & PushConstantData::kPremultiplied) == 0, "not blended, so not premultiplied");
    CHECK_EQ(int(UnpackLightMask(record.flags)), 0x03);
    CHECK_MSG(UnpackUvSlot(record.flags) == 9, "the UV slot the gather wrote is kept");
    CHECK_NEAR(record.albedoColor.r, 0.5f * 0.35f);
    CHECK_NEAR(record.albedoColor.g, 1.0f * 0.30f);
    CHECK_NEAR(record.albedoColor.b, 0.25f * 0.35f);
    CHECK_MSG(record.albedoColor.a == 0.75f, "alpha is the tint's own, never the ambient's");
    CHECK_MSG(record.emissive.r == 0.5f && record.emissive.g == 1.0f && record.emissive.b == 0.25f,
              "emissive.rgb is the tint without the ambient");
    CHECK_NEAR(record.emissive.w, -0.36f);
    CHECK_MSG(record.material.x == 0.5f && record.material.y == 0.0f && record.material.z == 0.0f,
              "material.x is the overlay's strength and nothing else rides there");
    CHECK_MSG(record.material.w == 0.125f, "and w is still the cutoff the discard reads");
    CHECK_MSG(record.model == untouched.model && record.skinPaletteBase == untouched.skinPaletteBase &&
                  record.probeIndex == untouched.probeIndex,
              "the fields it does not own are left");

    MaterialComponent noDown = sprite;
    noDown.sprite2D.normalYDown = false;
    noDown.sprite2D.lightMask = 0;
    record = untouched;
    RenderSystem::ApplySprite2D(noDown, record);
    CHECK((record.flags & PushConstantData::kNormalYDown) == 0);
    CHECK_EQ(int(UnpackLightMask(record.flags)), 0);

    // Standing up: the switch and the base line, and nothing else moves.
    MaterialComponent standing = sprite;
    standing.sprite2D.vertical = true;
    standing.sprite2D.verticalBaseY = -336.0f;
    record = untouched;
    RenderSystem::ApplySprite2D(standing, record);
    CHECK((record.flags & PushConstantData::kVertical2D) != 0);
    CHECK_MSG(record.material.y == -336.0f, "material.y is the base line");
    CHECK_MSG(record.material.x == 0.5f && record.material.z == 0.0f && record.material.w == 0.125f,
              "and x, z and w are what they were");
    CHECK_MSG(record.probeIndex == untouched.probeIndex, "no highlight, so probeIndex is left");

    // A base line without the switch is inert: y stays the zero a flat sprite writes.
    MaterialComponent lying = sprite;
    lying.sprite2D.verticalBaseY = -336.0f;
    record = untouched;
    RenderSystem::ApplySprite2D(lying, record);
    CHECK((record.flags & PushConstantData::kVertical2D) == 0);
    CHECK(record.material.y == 0.0f);

    // The highlight: the strength in z, the power's bits in probeIndex.
    MaterialComponent shiny = sprite;
    shiny.sprite2D.specularStrength = 0.5f;
    shiny.sprite2D.specularPower = 71.0f;
    record = untouched;
    RenderSystem::ApplySprite2D(shiny, record);
    CHECK_MSG(record.material.z == 0.5f, "material.z is the specular strength");
    CHECK_MSG(std::bit_cast<float>(record.probeIndex) == 71.0f, "probeIndex carries the power, bit for bit");
    CHECK_MSG((record.flags & PushConstantData::kVertical2D) == 0 && record.material.y == 0.0f,
              "and a highlight does not stand a sprite up");

    // A power with no strength is no highlight, and writes nothing.
    MaterialComponent dull = sprite;
    dull.sprite2D.specularPower = 71.0f;
    record = untouched;
    RenderSystem::ApplySprite2D(dull, record);
    CHECK(record.material.z == 0.0f);
    CHECK(record.probeIndex == untouched.probeIndex);

    // A baked light's eye: the switch and the eye's y in skinJointCount, with a
    // highlight; skinPaletteBase stays the -1 that keeps the vertex path off it.
    MaterialComponent baked = shiny;
    baked.sprite2D.bakedEye = true;
    baked.sprite2D.bakedEyeY = -1312.0f;
    PushConstantData unskinned{};
    unskinned.flags = PushConstantData::kUnlit;
    record = unskinned;
    RenderSystem::ApplySprite2D(baked, record);
    CHECK((record.flags & PushConstantData::kBakedEye2D) != 0);
    CHECK_MSG(std::bit_cast<float>(record.skinJointCount) == -1312.0f, "skinJointCount carries the eye, bit for bit");
    CHECK_MSG(record.skinPaletteBase == -1, "and the draw stays unskinned");
    CHECK_MSG(std::bit_cast<float>(record.probeIndex) == 71.0f && record.material.z == 0.5f,
              "the highlight's own fields are what they were");

    // Without a highlight the eye enters nothing, and nothing is written.
    MaterialComponent eyeOnly = sprite;
    eyeOnly.sprite2D.bakedEye = true;
    eyeOnly.sprite2D.bakedEyeY = -1312.0f;
    record = unskinned;
    RenderSystem::ApplySprite2D(eyeOnly, record);
    CHECK((record.flags & PushConstantData::kBakedEye2D) == 0);
    CHECK(record.skinJointCount == unskinned.skinJointCount);

    // And a shiny sprite that did not ask writes the record it always wrote.
    PushConstantData before = unskinned;
    RenderSystem::ApplySprite2D(shiny, before);
    CHECK((before.flags & (PushConstantData::kBakedEye2D | PushConstantData::kLightAlphaTest2D)) == 0);
    CHECK(before.skinJointCount == unskinned.skinJointCount);

    // The light pass's alpha test: a switch, and nothing else.
    MaterialComponent tested = sprite;
    tested.sprite2D.lightAlphaTest = true;
    record = untouched;
    RenderSystem::ApplySprite2D(tested, record);
    PushConstantData untested = untouched;
    RenderSystem::ApplySprite2D(sprite, untested);
    CHECK((record.flags & PushConstantData::kLightAlphaTest2D) != 0);
    record.flags &= ~PushConstantData::kLightAlphaTest2D;
    CHECK_MSG(std::memcmp(&record, &untested, sizeof(record)) == 0, "the switch is the only byte it changes");
}

static void testALightsOwnShadowsAreASwitchAndABinding() {
    // The switch: the low byte's last bit, and the only byte it changes.
    CHECK_EQ(PushConstantData::kLightShadows2D, 128);
    const int32_t switches = PushConstantData::kUnlit | PushConstantData::kSprite2D |
                             PushConstantData::kNormalYDown | PushConstantData::kPremultiplied |
                             PushConstantData::kVertical2D | PushConstantData::kBakedEye2D |
                             PushConstantData::kLightAlphaTest2D | PushConstantData::kLightShadows2D;
    int32_t flags = PackUvSlot(switches, 4095);
    flags = PackLightMask(flags, 0xFF);
    CHECK_MSG((flags & 0xFF) == switches && UnpackUvSlot(flags) == 4095 && int(UnpackLightMask(flags)) == 0xFF,
              "all eight switches, the slot and the mask share the word without touching");

    MaterialComponent sprite;
    sprite.unlit = true;
    sprite.sprite2D.enabled = true;
    sprite.sprite2D.lightMask = 1;
    MaterialComponent shadowed = sprite;
    shadowed.sprite2D.lightShadows = true;
    PushConstantData record{};
    record.flags = PushConstantData::kUnlit;
    PushConstantData plain = record;
    RenderSystem::ApplySprite2D(shadowed, record);
    RenderSystem::ApplySprite2D(sprite, plain);
    CHECK((record.flags & PushConstantData::kLightShadows2D) != 0);
    CHECK((plain.flags & PushConstantData::kLightShadows2D) == 0);
    record.flags &= ~PushConstantData::kLightShadows2D;
    CHECK_MSG(std::memcmp(&record, &plain, sizeof(record)) == 0, "the switch is the only byte it changes");
    // Not a sprite: nothing.
    MaterialComponent notASprite = shadowed;
    notASprite.sprite2D.enabled = false;
    PushConstantData other{};
    other.flags = PushConstantData::kUnlit;
    RenderSystem::ApplySprite2D(notASprite, other);
    CHECK((other.flags & PushConstantData::kLightShadows2D) == 0);

    // The shader spells the bit, the block and the strip as core/Light2D.hpp does.
    std::ifstream file("assets/shaders/shader.frag");
    CHECK_MSG(file.good(), "shader.frag must be readable from the working directory");
    if (!file.good()) return;
    const std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto squeezed = [](std::string text) {
        text.erase(std::remove_if(text.begin(), text.end(),
                                  [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }),
                   text.end());
        return text;
    };
    const auto between = [&source](const std::string& start, const std::string& end) {
        const size_t at = source.find(start);
        if (at == std::string::npos) return std::string();
        const size_t stop = source.find(end, at);
        if (stop == std::string::npos) return std::string();
        return source.substr(at, stop - at + end.size());
    };
    const auto withoutComments = [](const std::string& text) {
        std::string out;
        size_t i = 0;
        while (i < text.size()) {
            if (text.compare(i, 2, "//") == 0) {
                while (i < text.size() && text[i] != '\n') ++i;
            } else {
                out += text[i++];
            }
        }
        return out;
    };
    CHECK_MSG(squeezed(between("const int FLAG_LIGHT_SHADOWS_2D", ";")) == "constintFLAG_LIGHT_SHADOWS_2D=1<<7;",
              "FLAG_LIGHT_SHADOWS_2D is kLightShadows2D's bit");
    CHECK_MSG(squeezed(between("const uint MAX_SHADOW_MASK_TEXELS_2D", ";")) ==
                  "constuintMAX_SHADOW_MASK_TEXELS_2D=" + std::to_string(kMaxShadowMask2DTexels) + "u;",
              "MAX_SHADOW_MASK_TEXELS_2D is kMaxShadowMask2DTexels");
    CHECK_MSG(squeezed(withoutComments(between("struct Shadow2D {", "};"))) ==
                  "structShadow2D{vec4bounds;vec2corners[5];floatopacity;floatpad;};",
              "the shader's Shadow2D is GpuShadow2D's members, in its order");
    CHECK_MSG(squeezed(withoutComments(between("layout(std430, set = 0, binding = 13)", "} shadow2D;"))) ==
                  "layout(std430,set=0,binding=13)readonlybufferShadow2DBuffer{uintcount;uintmaskWidth;"
                  "uintmaskHeight;uintpad;uvec2ranges[MAX_LIGHTS_2D];floatmask[MAX_SHADOW_MASK_TEXELS_2D];"
                  "Shadow2Dstrips[];}shadow2D;",
              "binding 13 is GpuShadow2DHeader, the ranges, the mask and the strips");
    // std430 puts them where the offsets say: a uvec2 array at 16, 8 a light,
    // then a float array, then the vec4-aligned strips.
    CHECK_EQ(kShadow2DRangesOffset, uint32_t(sizeof(GpuShadow2DHeader)));
    CHECK_EQ(kShadow2DMaskOffset, kShadow2DRangesOffset + 8u * kMaxLights2D);
    CHECK_EQ(kShadow2DStripsOffset, kShadow2DMaskOffset + 4u * kMaxShadowMask2DTexels);
    CHECK_EQ(kShadow2DStripsOffset % 16u, 0u);

    std::ostringstream uv;
    uv << "constvec2SHADOW_STRIP_UV[5]=vec2[5](";
    for (int k = 0; k < 5; ++k) {
        uv << (k > 0 ? "," : "") << "vec2(" << std::fixed << std::setprecision(1) << kShadowStripUv[k][0] << ","
           << kShadowStripUv[k][1] << ")";
    }
    uv << ");";
    CHECK_MSG(squeezed(between("const vec2 SHADOW_STRIP_UV", ";")) == uv.str(),
              "SHADOW_STRIP_UV is kShadowStripUv: " + uv.str());
    std::ostringstream triangles;
    triangles << "constivec3SHADOW_STRIP_TRIANGLES[3]=ivec3[3](";
    for (int t = 0; t < 3; ++t) {
        triangles << (t > 0 ? "," : "") << "ivec3(" << kShadowStripTriangles[t][0] << ","
                  << kShadowStripTriangles[t][1] << "," << kShadowStripTriangles[t][2] << ")";
    }
    triangles << ");";
    CHECK_MSG(squeezed(between("const ivec3 SHADOW_STRIP_TRIANGLES", ";")) == triangles.str(),
              "SHADOW_STRIP_TRIANGLES is kShadowStripTriangles: " + triangles.str());

    // The loop multiplies the clamped add, in both loops, and only with the
    // switch and a strip in the frame.
    CHECK_MSG(source.find("bool lightShadows = (flags & FLAG_LIGHT_SHADOWS_2D) != 0 && shadow2D.count > 0u;") !=
                  std::string::npos,
              "the loop asks for the switch and a strip");
    size_t uses = 0;
    for (size_t at = source.find("if (lightShadows) add *= lightShadowKeep2D(i, fragWorldPos.xy);");
         at != std::string::npos;
         at = source.find("if (lightShadows) add *= lightShadowKeep2D(i, fragWorldPos.xy);", at + 1)) {
        ++uses;
    }
    CHECK_MSG(uses == 2, "both light loops take their own light's shadows");

    // And the switch survives a save and a load.
    cleanup();
    entt::registry registry;
    const auto entity = makeEntity(registry, "Shadowed Floor");
    auto& floor = registry.get<MaterialComponent>(entity);
    floor.unlit = true;
    floor.sprite2D.enabled = true;
    floor.sprite2D.lightShadows = true;
    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("\"LightShadows\": true") != std::string::npos, "the switch was written");
    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    bool found = false;
    for (auto e : loaded.view<MaterialComponent>()) {
        found = true;
        CHECK(loaded.get<MaterialComponent>(e).sprite2D.lightShadows);
    }
    CHECK_MSG(found, "and came back");
    cleanup();
}

static void testOnlyABlendedPremultipliedMaterialSaysSo() {
    MaterialComponent material;
    material.blend = MaterialComponent::BlendMode::Premultiplied;

    PushConstantData record{};
    RenderSystem::ApplySprite2D(material, record);
    CHECK_MSG((record.flags & PushConstantData::kPremultiplied) == 0,
              "an opaque material ignores its blend, as the gather does");

    material.transparent = true;
    record = PushConstantData{};
    RenderSystem::ApplySprite2D(material, record);
    CHECK_MSG((record.flags & PushConstantData::kPremultiplied) != 0, "a blended one premultiplies, lit or not");
    CHECK_MSG((record.flags & PushConstantData::kSprite2D) == 0, "without becoming a sprite");

    for (const MaterialComponent::BlendMode other :
         {MaterialComponent::BlendMode::Alpha, MaterialComponent::BlendMode::Additive}) {
        material.blend = other;
        record = PushConstantData{};
        RenderSystem::ApplySprite2D(material, record);
        CHECK_MSG(record.flags == 0, "the other two blends set no switch at all");
    }
}

static void testAnOverlayAndA2DSpriteSurviveASaveAndLoad() {
    cleanup();
    entt::registry registry;
    const auto entity = makeEntity(registry, "Lit Wall");
    auto& material = registry.get<MaterialComponent>(entity);
    material.unlit = true;
    material.transparent = true;
    material.blend = MaterialComponent::BlendMode::Premultiplied;
    material.overlayTexturePath = "assets/textures/uv_grid.png";
    material.sprite2D.enabled = true;
    material.sprite2D.ambient = glm::vec3(0.35f, 0.3f, 0.35f);
    material.sprite2D.height = -0.36f;
    material.sprite2D.lightMask = 2;
    material.sprite2D.normalYDown = true;
    material.sprite2D.overlayStrength = 0.75f;

    // And a second sprite that stands up and shines, with a gloss map.
    const auto shiny = makeEntity(registry, "Shiny Statue");
    auto& statue = registry.get<MaterialComponent>(shiny);
    statue.unlit = true;
    statue.glossTexturePath = "assets/textures/floor_tiles.png";
    statue.sprite2D.enabled = true;
    statue.sprite2D.vertical = true;
    statue.sprite2D.verticalBaseY = -336.0f;
    statue.sprite2D.specularStrength = 0.5f;
    statue.sprite2D.specularPower = 71.0f;
    statue.sprite2D.bakedEye = true;
    statue.sprite2D.bakedEyeY = -1312.0f;
    statue.sprite2D.lightAlphaTest = true;

    // And a baked 2D light, on an entity with no material of its own.
    const auto torch = registry.create();
    registry.emplace<TagComponent>(torch, "Baked Torch");
    registry.emplace<TransformComponent>(torch);
    auto& torchLight = registry.emplace<Light2DComponent>(torch);
    torchLight.baked = true;

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("\"BakedEyeY\"") != std::string::npos && text.find("\"LightAlphaTest\": true") != std::string::npos,
              "the baked eye and the alpha test were written");
    CHECK_MSG(text.find("\"Baked\": true") != std::string::npos, "and the light's baked switch");
    CHECK_MSG(text.find("\"Blend\": \"Premultiplied\"") != std::string::npos, "the blend was written, by name");
    CHECK_MSG(text.find("\"OverlayTexture\"") != std::string::npos, "the overlay was written");
    CHECK_MSG(text.find("\"Sprite2D\"") != std::string::npos, "and the 2D block");

    CHECK_MSG(text.find("\"GlossTexture\"") != std::string::npos, "the gloss map was written");
    CHECK_MSG(text.find("\"Vertical\": true") != std::string::npos, "and the stand-up");
    CHECK_MSG(text.find("\"SpecularPower\"") != std::string::npos, "and the highlight");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    bool found = false;
    bool foundStatue = false;
    for (auto e : loaded.view<MaterialComponent>()) {
        const auto& m = loaded.get<MaterialComponent>(e);
        if (m.sprite2D.vertical) {
            foundStatue = true;
            CHECK(m.glossTexturePath == "assets/textures/floor_tiles.png");
            CHECK_NEAR(m.sprite2D.verticalBaseY, -336.0f);
            CHECK_NEAR(m.sprite2D.specularStrength, 0.5f);
            CHECK_NEAR(m.sprite2D.specularPower, 71.0f);
            CHECK(m.sprite2D.bakedEye);
            CHECK_NEAR(m.sprite2D.bakedEyeY, -1312.0f);
            CHECK(m.sprite2D.lightAlphaTest);
            continue;
        }
        found = true;
        CHECK_MSG(m.glossTexturePath.empty() && m.sprite2D.specularStrength == 0.0f &&
                      m.sprite2D.specularPower == 50.0f && m.sprite2D.verticalBaseY == 0.0f,
                  "the lit wall came back with neither");
        CHECK(m.blend == MaterialComponent::BlendMode::Premultiplied);
        CHECK(m.overlayTexturePath == "assets/textures/uv_grid.png");
        CHECK(m.sprite2D.enabled);
        CHECK_NEAR(m.sprite2D.ambient.r, 0.35f);
        CHECK_NEAR(m.sprite2D.ambient.g, 0.3f);
        CHECK_NEAR(m.sprite2D.height, -0.36f);
        CHECK_EQ(int(m.sprite2D.lightMask), 2);
        CHECK(m.sprite2D.normalYDown);
        CHECK_NEAR(m.sprite2D.overlayStrength, 0.75f);
    }
    CHECK_MSG(found, "the entity came back");
    CHECK_MSG(foundStatue, "and so did the statue");

    // A block that uses neither writes neither, so it saves to the text it
    // saved before they existed: its last key is still OverlayStrength.
    const size_t wall = text.find("\"OverlayStrength\": 0.75");
    CHECK(wall != std::string::npos);
    if (wall != std::string::npos) {
        const size_t lineEnd = text.find('\n', wall);
        const size_t close = text.find('}', wall);
        CHECK_MSG(lineEnd != std::string::npos && close != std::string::npos &&
                      text.substr(wall, lineEnd - wall) == "\"OverlayStrength\": 0.75" &&
                      text.find_first_not_of(" \n\r", lineEnd) == close,
                  "the wall's block ends at OverlayStrength, as before");
    }
    cleanup();
}

// HK12: an emissive map is a switch in the record and a picture in the overlay slot. What the draw asks of the material is this function's.
static void testOnlyALitMaterialWithAMapUsesItAsAnEmissiveMap() {
    MaterialComponent material;
    CHECK_MSG(!RenderSystem::UsesEmissiveMap(material, 0), "a material that names no map uses none");
    material.emissiveTexturePath = "textures/lamp_glow.png";
    CHECK_MSG(RenderSystem::UsesEmissiveMap(material, 0), "a lit material with a map does");
    CHECK_MSG(!RenderSystem::UsesEmissiveMap(material, 3u), "a draw made with a game's surface shader owns its pixel, and its overlay slot");

    material.unlit = true;
    CHECK_MSG(!RenderSystem::UsesEmissiveMap(material, 0), "an unlit material adds no emission, so it has no map for one");
    material.sprite2D.enabled = true;
    CHECK_MSG(!RenderSystem::UsesEmissiveMap(material, 0), "a sprite ignores it: its overlay slot is the baked light's");
    material.unlit = false;
    CHECK_MSG(RenderSystem::UsesEmissiveMap(material, 0), "a sprite block on a lit material draws it lit");
}

// The switch is one bit of the flags word, set only where the overlay slot holds the map, and nothing else of the record moves.
static void testAnEmissiveMapIsOneBitOfTheRecord() {
    CHECK_EQ(PushConstantData::kEmissiveMap, 1 << 28);
    // Clear of every other use of the word: the eight switches, the UV slot and the 2D light mask.
    const int32_t switches = PushConstantData::kUnlit | PushConstantData::kSprite2D | PushConstantData::kNormalYDown |
                             PushConstantData::kPremultiplied | PushConstantData::kVertical2D | PushConstantData::kBakedEye2D |
                             PushConstantData::kLightAlphaTest2D | PushConstantData::kLightShadows2D;
    const int32_t everything = PackLightMask(PackUvSlot(switches | PushConstantData::kEmissiveMap, 4095), 0xFF);
    CHECK_MSG((everything & PushConstantData::kEmissiveMap) != 0 && UnpackUvSlot(everything) == 4095 &&
                  int(UnpackLightMask(everything)) == 0xFF && (everything & 0xFF) == switches,
              "the emissive switch, the eight switches, the slot and the mask share the word without touching");
    CHECK_MSG((PackLightMask(PackUvSlot(switches, 4095), 0xFF) & PushConstantData::kEmissiveMap) == 0, "and none of the others sets it");

    entt::registry registry;
    const auto entity = makeEntity(registry, "Lamp");
    auto& material = registry.get<MaterialComponent>(entity);
    material.emissiveColor = glm::vec3(1.0f, 0.5f, 0.25f);
    material.emissiveStrength = 3.0f;
    material.emissiveTexturePath = "textures/lamp_glow.png";
    auto& renderable = registry.emplace<RenderableComponent>(entity);
    const glm::mat4 model(1.0f);

    // Before the sync has put the map in the overlay slot, the record is the one it always was.
    const PushConstantData before = RenderSystem::BuildRecord(registry, entity, model);
    CHECK_MSG((before.flags & PushConstantData::kEmissiveMap) == 0, "a map the sync has not resolved sets nothing");

    renderable.emissiveMapped = true;
    PushConstantData mapped = RenderSystem::BuildRecord(registry, entity, model);
    CHECK_MSG((mapped.flags & PushConstantData::kEmissiveMap) != 0, "resolved, it sets the switch");
    CHECK_MSG(glm::vec3(mapped.emissive) == glm::vec3(3.0f, 1.5f, 0.75f), "and the emission in the record is still colour times strength");
    mapped.flags &= ~PushConstantData::kEmissiveMap;
    CHECK_MSG(std::memcmp(&mapped, &before, sizeof(mapped)) == 0, "the switch is the only byte it changes");

    // A surface of a mesh with several draws its own maps, and the overlay slot then holds black: the switch there would take the glow away.
    MeshMaterial section{};
    section.present = true;
    section.emissiveColor = glm::vec3(1.0f);
    section.emissiveStrength = 1.0f;
    CHECK_MSG((RenderSystem::BuildRecord(registry, entity, model, &section).flags & PushConstantData::kEmissiveMap) == 0,
              "not on a surface of a mesh with several");
    CHECK_MSG((RenderSystem::BuildRecord(registry, entity, model, nullptr, 7u).flags & PushConstantData::kEmissiveMap) == 0,
              "nor on a draw made with a game's surface shader");
}

// The shader's side of the switch (HK12 step 2): the same bit, and the emission multiplied by the overlay slot's texel only where it is set. The constant says the
// shader samples the map, which the inspector asks before it turns a black emission white. The picture is test_gpupass's; this runs with no device.
static void testTheShaderSideOfTheEmissiveMap() {
    const std::string frag = squeezed(withoutComments("assets/shaders/shader.frag"));
    CHECK_MSG(PushConstantData::kEmissiveMapSampled, "shader.frag samples the emissive map");
    CHECK_MSG(frag.find("const int FLAG_EMISSIVE_MAP = 1 << 28;") != std::string::npos, "and reads the switch at the record's bit");
    CHECK_MSG(frag.find("if ((instances[fragInstance].flags & FLAG_EMISSIVE_MAP) != 0) emission *= texture(overlayMap, uv).rgb;") != std::string::npos,
              "multiplying the emission by the map, at the surface's coordinates, only where the switch is set");
}

// What the inspector does when a map is assigned: a map beside a black emission shows nothing, so the first one turns it white.
static void testTheFirstMapAssignedTurnsABlackEmissionWhite() {
    MaterialComponent fresh;
    fresh.AssignEmissiveMap("a.png");
    CHECK(fresh.emissiveTexturePath == "a.png");
    CHECK_MSG(fresh.emissiveColor == glm::vec3(1.0f) && fresh.emissiveStrength == 1.0f, "white at strength one");

    fresh.emissiveColor = glm::vec3(1.0f, 0.0f, 0.0f);
    fresh.emissiveStrength = 5.0f;
    fresh.AssignEmissiveMap("b.png");
    CHECK_MSG(fresh.emissiveTexturePath == "b.png" && fresh.emissiveColor == glm::vec3(1.0f, 0.0f, 0.0f) && fresh.emissiveStrength == 5.0f,
              "replacing a map keeps what the surface was given since");
    fresh.AssignEmissiveMap("");
    CHECK_MSG(fresh.emissiveTexturePath.empty() && fresh.emissiveColor == glm::vec3(1.0f, 0.0f, 0.0f) && fresh.emissiveStrength == 5.0f,
              "clearing it clears the path alone");

    MaterialComponent authored;
    authored.emissiveColor = glm::vec3(0.0f, 1.0f, 0.0f);
    authored.emissiveStrength = 3.0f;
    authored.AssignEmissiveMap("a.png");
    CHECK_MSG(authored.emissiveColor == glm::vec3(0.0f, 1.0f, 0.0f) && authored.emissiveStrength == 3.0f, "an emission already chosen is not repainted");

    MaterialComponent off;
    off.emissiveColor = glm::vec3(0.0f, 1.0f, 0.0f);
    off.AssignEmissiveMap("a.png");
    CHECK_MSG(off.emissiveColor == glm::vec3(0.0f, 1.0f, 0.0f) && off.emissiveStrength == 1.0f, "a colour with no strength gets the strength");

    MaterialComponent black;
    black.emissiveStrength = 2.0f;
    black.AssignEmissiveMap("a.png");
    CHECK_MSG(black.emissiveColor == glm::vec3(1.0f) && black.emissiveStrength == 2.0f, "and a black colour with one gets the white");
}

static void testAnEmissiveMapSurvivesASaveAndLoad() {
    cleanup();
    entt::registry registry;
    const auto entity = makeEntity(registry, "Lamp");
    registry.get<MaterialComponent>(entity).emissiveTexturePath = "assets/textures/uv_grid.png";
    makeEntity(registry, "Plain");

    const std::string text = SceneSerializer::SerializeToString(registry);
    const size_t first = text.find("\"EmissiveTexture\"");
    CHECK_MSG(first != std::string::npos, "the map was written");
    CHECK_MSG(text.find("\"EmissiveTexture\"", first + 1) == std::string::npos, "for the material that names one, and no other");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    int lamps = 0, plains = 0;
    for (auto e : loaded.view<TagComponent, MaterialComponent>()) {
        const auto& m = loaded.get<MaterialComponent>(e);
        if (loaded.get<TagComponent>(e).tag == "Lamp") lamps += m.emissiveTexturePath == "assets/textures/uv_grid.png" ? 1 : 0;
        else plains += m.emissiveTexturePath.empty() ? 1 : 0;
    }
    CHECK_MSG(lamps == 1 && plains == 1, "and came back, on the one and not the other");
    CHECK_MSG(SceneSerializer::SerializeToString(loaded) == text, "and saves again to the same text");

    // A scene that never names one saves to the bytes it saved before there was such a key.
    registry.get<MaterialComponent>(entity).emissiveTexturePath.clear();
    CHECK(SceneSerializer::SerializeToString(registry).find("EmissiveTexture") == std::string::npos);
    cleanup();
}

// HK11: a soil blend is a switch in the record and five pictures in the five slots. What the draw asks of the material is this function's.
static void testOnlyALitUnskinnedMaterialWithAWeightMapBlendsSoils() {
    MaterialComponent material;
    material.soilBlend.weightMapPath = "textures/weights.png";
    CHECK_MSG(!RenderSystem::UsesSoilBlend(material, 0, false), "a block that is off blends nothing");
    material.soilBlend.enabled = true;
    CHECK_MSG(RenderSystem::UsesSoilBlend(material, 0, false), "a lit, unskinned surface with a weight map does");
    CHECK_MSG(!RenderSystem::UsesSoilBlend(material, 0, true), "a skinned draw does not: its skinJointCount is a joint count");
    CHECK_MSG(!RenderSystem::UsesSoilBlend(material, 3u, false), "a draw made with a game's surface shader owns its slots");
    material.unlit = true;
    CHECK_MSG(!RenderSystem::UsesSoilBlend(material, 0, false), "an unlit material takes no soils");
    material.unlit = false;
    material.soilBlend.weightMapPath.clear();
    CHECK_MSG(!RenderSystem::UsesSoilBlend(material, 0, false), "and a block that names no weight map is not on yet");
}

// The switch is bit 29 of the flags word and the scale's float bits are the skinJointCount of a draw that is not skinned.
static void testASoilBlendIsOneBitOfTheRecordAndItsScale() {
    CHECK_EQ(PushConstantData::kSoilBlend, 1 << 29);
    const int32_t switches = PushConstantData::kUnlit | PushConstantData::kSprite2D | PushConstantData::kNormalYDown |
                             PushConstantData::kPremultiplied | PushConstantData::kVertical2D | PushConstantData::kBakedEye2D |
                             PushConstantData::kLightAlphaTest2D | PushConstantData::kLightShadows2D;
    const int32_t everything = PackLightMask(PackUvSlot(switches | PushConstantData::kSoilBlend, 4095), 0xFF);
    CHECK_MSG((everything & PushConstantData::kSoilBlend) != 0 && UnpackUvSlot(everything) == 4095 && int(UnpackLightMask(everything)) == 0xFF &&
                  (everything & 0xFF) == switches && (everything & PushConstantData::kEmissiveMap) == 0,
              "the soil switch shares the word with every other use of it, the emissive switch's bit included");

    entt::registry registry;
    const auto entity = makeEntity(registry, "Ground");
    auto& material = registry.get<MaterialComponent>(entity);
    material.soilBlend.enabled = true;
    material.soilBlend.weightMapPath = "textures/weights.png";
    material.soilBlend.scale = 24.0f;
    material.roughness = 0.7f;
    material.metallic = 0.2f;
    material.ao = 0.5f;
    material.alphaCutoff = 0.25f;
    material.uvSlot = 7;
    material.albedoColor = glm::vec4(0.25f, 0.5f, 0.75f, 1.0f);
    auto& renderable = registry.emplace<RenderableComponent>(entity);
    const glm::mat4 model(1.0f);

    // Before the sync has put the soils in the slots, the record is the one it always was.
    const PushConstantData before = RenderSystem::BuildRecord(registry, entity, model);
    CHECK_MSG((before.flags & PushConstantData::kSoilBlend) == 0 && before.skinJointCount == 0 && UnpackUvSlot(before.flags) == 7 && before.material.w == 0.25f,
              "a block the sync has not resolved writes the record it wrote");

    renderable.soilBlended = true;
    const PushConstantData soil = RenderSystem::BuildRecord(registry, entity, model);
    CHECK_MSG((soil.flags & PushConstantData::kSoilBlend) != 0, "resolved, it sets the switch");
    CHECK_MSG(std::bit_cast<float>(soil.skinJointCount) == 24.0f && soil.skinPaletteBase == -1, "the scale rides in skinJointCount, on a draw that is not skinned");
    CHECK_MSG(UnpackUvSlot(soil.flags) == 0, "the entity's UV transform is not applied to a blended ground");
    CHECK_MSG(soil.material.x == 0.7f && soil.material.y == 0.2f && soil.material.z == 0.5f, "roughness, metallic and ao are the sliders'");
    CHECK_MSG(soil.material.w == 0.0f, "and nothing is cut out of a blended ground");
    CHECK_MSG(glm::vec4(soil.albedoColor) == glm::vec4(0.25f, 0.5f, 0.75f, 1.0f), "the tint still multiplies");
    PushConstantData rest = soil;
    rest.flags = before.flags;
    rest.skinJointCount = before.skinJointCount;
    rest.material.w = before.material.w;
    CHECK_MSG(std::memcmp(&rest, &before, sizeof(rest)) == 0, "and those are the only things it changes");

    for (const float bad : {0.0f, -3.0f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        registry.get<MaterialComponent>(entity).soilBlend.scale = bad;
        CHECK_MSG(std::bit_cast<float>(RenderSystem::BuildRecord(registry, entity, model).skinJointCount) == 1.0f, "a scale that is no scale draws as 1");
    }
    registry.get<MaterialComponent>(entity).soilBlend.scale = 24.0f;

    // A surface of a mesh with several draws its own maps; a surface shader's draw has no soils.
    MeshMaterial section{};
    section.present = true;
    CHECK_MSG((RenderSystem::BuildRecord(registry, entity, model, &section).flags & PushConstantData::kSoilBlend) == 0, "not on a surface of a mesh with several");
    CHECK_MSG((RenderSystem::BuildRecord(registry, entity, model, nullptr, 7u).flags & PushConstantData::kSoilBlend) == 0,
              "nor on a draw made with a game's surface shader");
}

// As the emissive map's: the record says the soils are there before the shader can read them, and this holds the constant to the text of the file.
static void testTheShaderSideOfTheSoilBlend() {
    const std::string frag = squeezed(withoutComments("assets/shaders/shader.frag"));
    CHECK_MSG(PushConstantData::kSoilBlendSampled, "shader.frag samples the soil blend");
    CHECK_MSG(frag.find("const int FLAG_SOIL_BLEND = 1 << 29;") != std::string::npos, "and reads the switch at the record's bit");
    CHECK_MSG(frag.find("vec4 albedoTex = soil ? soilAlbedo() : texture(albedoMap, uv);") != std::string::npos, "taking the albedo map's place on every exit");
    CHECK_MSG(frag.find("textureLod(albedoMap, clamp(fragTexCoord, halfTexel, 1.0 - halfTexel), 0.0)") != std::string::npos,
              "with the weight map read at its base level, half a texel inside");
    CHECK_MSG(frag.find("intBitsToFloat(instances[fragInstance].skinJointCount)") != std::string::npos, "and the scale the record carries");
    CHECK_MSG(frag.find("vec3 orm = soil ? vec3(1.0) : texture(ormMap, uv).rgb;") != std::string::npos && frag.find("if (!soil) {") != std::string::npos,
              "reading no ORM and no normal map from the slots that hold soils");
}

static void testASoilBlendSurvivesASaveAndLoad() {
    cleanup();
    entt::registry registry;
    const auto entity = makeEntity(registry, "Ground");
    MaterialComponent::SoilBlend soil;
    soil.enabled = true;
    soil.weightMapPath = "assets/textures/uv_grid.png";
    soil.soilAPath = "assets/textures/floor_tiles.png";
    soil.soilBPath = "assets/textures/spark.png";
    soil.soilCPath = "assets/textures/tiles_normal.png";
    soil.soilDPath = "assets/textures/uv_grid.png";
    soil.scale = 32.0f;
    registry.get<MaterialComponent>(entity).soilBlend = soil;
    const auto off = makeEntity(registry, "Switched off");
    registry.get<MaterialComponent>(off).soilBlend = soil;
    registry.get<MaterialComponent>(off).soilBlend.enabled = false;
    makeEntity(registry, "Plain");

    const std::string text = SceneSerializer::SerializeToString(registry);
    size_t blocks = 0;
    for (size_t at = text.find("\"SoilBlend\""); at != std::string::npos; at = text.find("\"SoilBlend\"", at + 1)) ++blocks;
    CHECK_MSG(blocks == 2, "written for the two materials that say something about soils, and no other");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    int found = 0;
    for (auto e : loaded.view<TagComponent, MaterialComponent>()) {
        const auto& m = loaded.get<MaterialComponent>(e);
        const std::string& tag = loaded.get<TagComponent>(e).tag;
        if (tag == "Ground") found += m.soilBlend == soil ? 1 : 0;
        if (tag == "Switched off") {
            MaterialComponent::SoilBlend expected = soil;
            expected.enabled = false;
            found += m.soilBlend == expected ? 1 : 0;
        }
        if (tag == "Plain") found += m.soilBlend == MaterialComponent::SoilBlend{} ? 1 : 0;
    }
    CHECK_MSG(found == 3, "every field came back: the block on, the block off with its paths, and no block at all");
    CHECK_MSG(SceneSerializer::SerializeToString(loaded) == text, "and saves again to the same text");

    // A scene that never touched one saves to the bytes it saved before there was such a key.
    registry.get<MaterialComponent>(entity).soilBlend = {};
    registry.get<MaterialComponent>(off).soilBlend = {};
    CHECK(SceneSerializer::SerializeToString(registry).find("SoilBlend") == std::string::npos);
    cleanup();
}

// HK11, the CPU twin of the soil branch: what the shader mixes, as numbers a person can check.
static void testTheSoilWeightsAreSharesOfTheirSum() {
    namespace Soil = Supersonic::SoilBlendMath;
    const auto near = [](const glm::vec4& a, const glm::vec4& b) { return glm::all(glm::lessThan(glm::abs(a - b), glm::vec4(1e-6f))); };
    CHECK_MSG(near(Soil::Weights({1.0f, 0.0f, 0.0f, 0.0f}), {1.0f, 0.0f, 0.0f, 0.0f}), "a red texel is soil A alone");
    CHECK_MSG(near(Soil::Weights({0.0f, 0.0f, 0.0f, 1.0f}), {0.0f, 0.0f, 0.0f, 1.0f}), "and an alpha-only texel soil D");
    CHECK_MSG(near(Soil::Weights({1.0f, 1.0f, 0.0f, 0.0f}), {0.5f, 0.5f, 0.0f, 0.0f}), "two full channels share evenly");
    CHECK_MSG(near(Soil::Weights({1.0f, 1.0f, 1.0f, 1.0f}), {0.25f, 0.25f, 0.25f, 0.25f}), "four full channels a quarter each, not one each");
    CHECK_MSG(near(Soil::Weights({0.25f, 0.0f, 0.0f, 0.25f}), {0.5f, 0.0f, 0.0f, 0.5f}), "weights that sum below one are still a whole ground");
    CHECK_MSG(near(Soil::Weights({0.6f, 0.2f, 0.0f, 0.0f}), {0.75f, 0.25f, 0.0f, 0.0f}), "and a zero channel takes nothing");
    CHECK_MSG(near(Soil::Weights(glm::vec4(0.0f)), {1.0f, 0.0f, 0.0f, 0.0f}), "an unpainted texel is soil A");
    CHECK_MSG(near(Soil::Weights({-1.0f, 1.0f, 0.0f, 0.0f}), {0.0f, 1.0f, 0.0f, 0.0f}), "a negative channel counts as nothing");
    CHECK_MSG(near(Soil::Weights({-1.0f, -1.0f, 0.0f, 0.0f}), {1.0f, 0.0f, 0.0f, 0.0f}), "and nothing but negatives is soil A");

    const glm::vec4 a(1.0f, 0.0f, 0.0f, 1.0f), b(0.0f, 1.0f, 0.0f, 1.0f), c(0.0f, 0.0f, 1.0f, 1.0f), d(1.0f, 1.0f, 1.0f, 1.0f);
    CHECK_MSG(near(Soil::Mix({0.5f, 0.25f, 0.25f, 0.0f}, a, b, c, d), {0.5f, 0.25f, 0.25f, 1.0f}), "the albedo is the soils weighted, A by red, B by green, C by blue");
    CHECK_MSG(near(Soil::Mix({0.0f, 0.0f, 0.0f, 1.0f}, a, b, c, d), d), "and D by alpha");
    CHECK_MSG(near(Soil::Mix(Soil::Weights({1.0f, 1.0f, 0.0f, 0.0f}), a, b, c, d), {0.5f, 0.5f, 0.0f, 1.0f}), "an even split of red and green soils");
}

static void testTheSoilCoordinates() {
    namespace Soil = Supersonic::SoilBlendMath;
    CHECK_MSG(Soil::WeightUv({0.0f, 1.0f}, {4, 4}) == glm::vec2(0.125f, 0.875f), "the weight map is read half a texel inside, so the far edge is not repeated into it");
    CHECK_MSG(Soil::WeightUv({0.5f, 0.3f}, {4, 4}) == glm::vec2(0.5f, 0.3f), "and inside it where it is");
    CHECK_MSG(Soil::WeightUv({-2.0f, 3.0f}, {8, 2}) == glm::vec2(0.0625f, 0.75f), "each axis by its own size");
    CHECK_MSG(Soil::WeightUv({0.0f, 1.0f}, {1, 1}) == glm::vec2(0.5f, 0.5f), "a one texel map is that texel everywhere");
    CHECK_MSG(Soil::WeightUv({0.0f, 1.0f}, {0, 0}) == glm::vec2(0.5f, 0.5f), "and a size of nothing is read as one texel, not divided by");
    CHECK_MSG(Soil::SoilUv({0.25f, 0.5f}, 8.0f) == glm::vec2(2.0f, 4.0f), "a soil repeats scale times across the UV square");
    CHECK_MSG(Soil::SoilUv({0.25f, 0.5f}, 0.0f) == glm::vec2(0.25f, 0.5f), "a scale of nothing is one");
    CHECK_MSG(Soil::Scale(3.5f) == 3.5f && Soil::Scale(-1.0f) == 1.0f && Soil::Scale(std::numeric_limits<float>::infinity()) == 1.0f, "as the record's scale is");
}

static void testAMaterialThatNeverUsedThemWritesNeither() {
    // Omitted at the default, so every scene saved before this saves to the
    // same text - and one saved since, that uses neither, reads as before.
    cleanup();
    entt::registry registry;
    makeEntity(registry, "Plain");
    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("OverlayTexture") == std::string::npos, "no overlay key");
    CHECK_MSG(text.find("GlossTexture") == std::string::npos, "no gloss key");
    CHECK_MSG(text.find("Sprite2D") == std::string::npos, "no 2D block");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    for (auto e : loaded.view<MaterialComponent>()) {
        const auto& m = loaded.get<MaterialComponent>(e);
        CHECK(m.overlayTexturePath.empty());
        CHECK_MSG(m.sprite2D == MaterialComponent::Sprite2DLight{}, "and the default sprite settings");
    }

    // A block that says only that it is enabled reads every other field as
    // its default, not as zero: an ambient of zero would draw the sprite black.
    std::string partial = text;
    const size_t at = partial.find("\"Transparent\"");
    CHECK(at != std::string::npos);
    if (at != std::string::npos) {
        partial.insert(at, "\"Sprite2D\": { \"Enabled\": true },\n    ");
    }
    entt::registry partialLoaded;
    CHECK(SceneSerializer::DeserializeFromString(partialLoaded, partial).ok);
    for (auto e : partialLoaded.view<MaterialComponent>()) {
        const auto& m = partialLoaded.get<MaterialComponent>(e);
        CHECK(m.sprite2D.enabled);
        CHECK_MSG(m.sprite2D.ambient == glm::vec3(1.0f) && m.sprite2D.overlayStrength == 1.0f,
                  "the ambient and the strength default to one");
    }
    cleanup();
}

static void testABlendThisBuildDoesNotKnowMixes() {
    cleanup();
    entt::registry registry;
    const auto entity = makeEntity(registry, "Future");
    registry.get<MaterialComponent>(entity).transparent = true;
    registry.get<MaterialComponent>(entity).blend = MaterialComponent::BlendMode::Additive;
    std::string text = SceneSerializer::SerializeToString(registry);
    const size_t at = text.find("\"Additive\"");
    CHECK(at != std::string::npos);
    if (at != std::string::npos) text.replace(at, 10, "\"Subtractive\"");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    for (auto e : loaded.view<MaterialComponent>()) {
        CHECK_MSG(loaded.get<MaterialComponent>(e).blend == MaterialComponent::BlendMode::Alpha,
                  "an unknown word loads mixing, as an unknown background loads the sky");
    }
    cleanup();
}

static void runTests() {
    testAMaterialSetHasFiveBindingsAndTheOverlayIsThird();
    testTheSceneSetGivesTheDepthASampledImageAndNoSampler();
    testASlotWithNoTextureFallsBackToItsOwnNeutral();
    testAPremultipliedColourIsTakenWhole();
    testTheSwitchesTheSlotAndTheMaskShareAWordWithoutTouching();
    testTheShaderReadsTheSwitchesFromTheSameBits();
    testTheShaderReadsThe2DLightsAsTheRendererWritesThem();
    testA2DSpriteWritesItsRecordAndNothingElseDoes();
    testALightsOwnShadowsAreASwitchAndABinding();
    testOnlyABlendedPremultipliedMaterialSaysSo();
    testAnOverlayAndA2DSpriteSurviveASaveAndLoad();
    testAMaterialThatNeverUsedThemWritesNeither();
    testOnlyALitMaterialWithAMapUsesItAsAnEmissiveMap();
    testAnEmissiveMapIsOneBitOfTheRecord();
    testTheShaderSideOfTheEmissiveMap();
    testTheFirstMapAssignedTurnsABlackEmissionWhite();
    testAnEmissiveMapSurvivesASaveAndLoad();
    testOnlyALitUnskinnedMaterialWithAWeightMapBlendsSoils();
    testASoilBlendIsOneBitOfTheRecordAndItsScale();
    testTheShaderSideOfTheSoilBlend();
    testASoilBlendSurvivesASaveAndLoad();
    testTheSoilWeightsAreSharesOfTheirSum();
    testTheSoilCoordinates();
    testABlendThisBuildDoesNotKnowMixes();
    testASetDroppedFromTheCacheStillFillsThePool();
    testGivingBackWhatWasNeverTakenChangesNothing();
    testEveryBindingIsSearchedForADeadTexture();
    testThePoolHoldsTheWalkWithRoomToSpare();
    testAMaterialReadsEachTexturesOwnWrapUnlessItClamps();
    testAFilesMetaDecidesItsUpload();
    testEveryTransitionAnUploadAsksForIsInTheTable();
    testAnImagePastTheDeviceLimitIsRefusedBeforeItIsMade();
    testAPairNobodyHasWrittenABarrierForIsRefused();
    testTheSameMapsReadBothWaysAreTwoSetsAndBothGo();
    testClampToEdgeSurvivesASaveAndLoadAndIsWrittenOnlyWhenSet();
    testGroundBiasSurvivesASaveAndLoadAndIsWrittenOnlyWhenSet();
    testASurfaceShaderSurvivesASaveAndLoadAndIsWrittenOnlyWhenSet();
    testADrawThatUsesASurfaceShaderCarriesItsTwelveNumbers();
    testTheSignatureFollowsTheShaderAndItsBlend();
    testAnOverrideReplacesOnlyTheSurfaceItNames();
    testTheMapsSurviveTheOverride();
    testAnOverrideThatNamesNothingIsInert();
    testTwoTeamsShareOneModel();
    testOverridesSurviveASaveAndLoad();
    testTheShaderAgreesAboutWhereTheSlotLives();
    testTheSurfaceInterfaceMatchesTheSceneShader();
    testTheSceneBlockAndTheUniformStructAgree();
    testASurfaceShaderTheDriverWouldChokeOnIsRefusedBeforeIt();
    testTheRegistryRefusesAndRemembersWithoutADevice();
    testAUvTransformSurvivesASaveAndLoad();
    testAMaterialWrittenBeforeThisExistedLoadsUntransformed();
    testTheBlendSurvivesASaveAndLoad();
    testAMaterialWrittenBeforeTheBlendMixes();
    testTheIdentityAlwaysOccupiesSlotZero();
    testOnlyMaterialsThatActuallyScrollTakeASlot();
    testAFlipbookFrameComposesTheWayItsSourceDid();
    testScaleHappensBeforeRotationAndTranslationAfterBoth();
    testAMaterialThatStopsScrollingGoesBackToTheIdentity();
    testRunningOutOfSlotsDrawsUntransformedRatherThanOutOfBounds();
    testRunningOutOfSlotsIsReportedRatherThanSwallowed();
    testAFrameThatFitsReportsNothingDropped();
    testASlotAndTheUnlitSwitchShareAWordWithoutTouching();
    testTextRoundTrip();
    testANonFiniteValueIsWrittenAsANumber();
    testAMaterialFromANewerBuildIsRefused();
    testGarbageIsRejected();
    testCreateAndReload();
    testAcquireIsCachedAndMissesAreToo();
    testOneEditReachesEveryUser();
    testUnlinkedEntitiesAreNotTouched();
    testMakeUniqueKeepsTheLook();
    testMissingAssetLeavesTheEntityAlone();
    testSceneKeepsTheLinkNotJustTheValues();
    testAssignSwitchesBetweenAssets();
    testSaveWritesEdits();
    testAnImportedMaterialReachesTheComponent();
    testAFileThatSaysNothingChangesNothing();
    testImportingDetachesFromASharedAsset();
    testMaskBecomesACutoffAndNotTransparency();
    testBlendStaysTransparentWithNoCutoff();
    testAPackedMapSurvivesTheAssetRoundTrip();
    testReloadKeepsTheIdAndPicksUpTheNewValues();
    testReloadingAPathNobodyAcquiredDoesNothing();
    testABrokenFileKeepsTheValuesAlreadyLoaded();
    testFixingABrokenMaterialClearsTheCachedMiss();
    testSavingFromTheEditorDoesNotFireTheWatcher();
    testRenamingTheMaterialItselfKeepsItsIdAndItsEdits();
    testTheSpriteOnlySpecialisationIsConstantZeroAndOnlyWidensTheUnlitTest();
    testTheCommittedShadersReadTheSceneBlockWhereCppWritesIt();
    testEveryShadowMapReadIsAtLevelZero();
    cleanup();
}

TEST_MAIN("test_materials", 408)
