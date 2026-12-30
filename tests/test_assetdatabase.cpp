// Asset identity.
//
// The first item on the README's list, and the one whose failure is silent:
// renaming a file in Explorer breaks every scene, prefab and material pointing
// at it, and all you see is a fallback checkerboard with nothing to say which
// of forty references used to work.
//
// Two of the checks below are worth more than the rest. testARenamedAssetIsFound
// AgainByItsContents is the headline case. And every resolution test asserts on
// the ROUTE the answer came by, not just the answer: a test that renames a file
// and checks the path is right also passes when the fallback happened to be
// right, which proves nothing at all.

#include "core/AssetDatabase.hpp"
#include "core/AssetRepointer.hpp"
#include "core/Components.hpp"
#include "core/Log.hpp"
#include "core/MaterialLibrary.hpp"
#include "core/UIImageFiles.hpp"
#include "core/WeaponEffects.hpp"
#include "editor/TextureImportPanel.hpp"
#include "platform/UserFile.hpp"
#include "TestHarness.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include <imgui.h>
#include <stb_image_write.h>

namespace fs = std::filesystem;
using namespace Supersonic;

namespace {

fs::path scratchRoot() {
    return fs::temp_directory_path() / "supersonic_assetdb_test";
}

// A fresh, empty tree per case, so nothing carries over from a case that failed
// half way through.
fs::path freshRoot() {
    const fs::path root = scratchRoot();
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "textures", ec);
    return root;
}

std::string write(const fs::path& path, const std::string& contents) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << contents;
    file.close();
    return AssetDatabase::NormalisePath(path.generic_string());
}

bool exists(const fs::path& path) {
    std::error_code ec;
    return fs::exists(path, ec);
}

std::string readAll(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) return {};
    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

// --- the pieces -----------------------------------------------------------

void testWhatCountsAsAnAsset() {
    CHECK(AssetDatabase::IsAssetPath("assets/textures/floor.png"));
    CHECK(AssetDatabase::IsAssetPath("assets/models/thing.glb"));
    CHECK(AssetDatabase::IsAssetPath("assets/audio/hum.wav"));
    CHECK(AssetDatabase::IsAssetPath("assets/materials/Tiles.material"));
    // A weapon's surface table is an asset reference of a component (AssetRefs, WeaponFeedbackComponent::surfaceTable), so its identity has to survive a rename.
    CHECK(AssetDatabase::IsAssetPath("assets/materials/weapons.surfaces"));

    // Case is not part of the answer: the same file is the same asset whether
    // it was saved as .PNG or .png.
    CHECK(AssetDatabase::IsAssetPath("assets/textures/FLOOR.PNG"));

    // Shaders are compiled by the build and named in code; a glTF's .bin is
    // named by the .gltf beside it. Neither is ever written into a scene, so
    // neither needs an identity.
    CHECK(!AssetDatabase::IsAssetPath("assets/shaders/shader.frag"));
    CHECK(!AssetDatabase::IsAssetPath("assets/models/thing.bin"));
    CHECK(!AssetDatabase::IsAssetPath("assets/scenes/MainScene.scene"));
    CHECK(!AssetDatabase::IsAssetPath("readme"));
    CHECK(!AssetDatabase::IsAssetPath("assets/textures/floor.png.meta"));
}

void testPathsHaveOneSpelling() {
    // A reference written on Windows has to resolve on a machine that is not,
    // and two strings for one place resolve to nothing.
    CHECK(AssetDatabase::NormalisePath("assets\\textures\\floor.png") ==
          "assets/textures/floor.png");
    CHECK(AssetDatabase::NormalisePath("./assets/x.png") == "assets/x.png");
    CHECK(AssetDatabase::NormalisePath("assets/x.png") == "assets/x.png");
}

void testMintingIsDeterministicAndDependsOnBoth() {
    const std::string a = AssetDatabase::MintGuid("assets/textures/floor.png", 0xabcdef01u);
    const std::string b = AssetDatabase::MintGuid("assets/textures/floor.png", 0xabcdef01u);
    CHECK_MSG(a == b, "the same file must mint the same identity every time");
    CHECK_EQ(a.size(), size_t{32});

    // Content alone would give two copies of one texture the same identity, and
    // they are two assets.
    CHECK_MSG(a != AssetDatabase::MintGuid("assets/textures/wall.png", 0xabcdef01u),
              "two files with identical contents are still two assets");

    // Path alone would hand a new file whatever used to be at that name.
    CHECK_MSG(a != AssetDatabase::MintGuid("assets/textures/floor.png", 0x99u),
              "and a different file at the same name is a different asset");
}

void testHashingAFileThatIsNotThere() {
    const fs::path root = freshRoot();
    CHECK_EQ(AssetDatabase::HashFile((root / "nope.png").generic_string()), uint64_t{0});

    const std::string path = write(root / "textures" / "a.png", "some bytes");
    const uint64_t hash = AssetDatabase::HashFile(path);
    CHECK_MSG(hash != 0, "a file that exists never hashes to the failure value");
    CHECK_MSG(hash == AssetDatabase::HashFile(path), "and hashes the same twice");

    const std::string other = write(root / "textures" / "b.png", "some other bytes");
    CHECK(AssetDatabase::HashFile(other) != hash);
}

// --- scanning creates nothing ---------------------------------------------

void testScanningNeverWritesAnything() {
    // Not a detail. A scan runs from load paths and from tests, and one that
    // minted as a side effect would have the suite writing sidecars into the
    // project's own assets folder the first time anybody ran it.
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures" / "floor.png", "pixels");

    AssetDatabase database;
    const auto scanned = database.Scan(root.generic_string());

    CHECK(scanned.ok);
    CHECK_EQ(scanned.identified, size_t{0});
    CHECK_EQ(scanned.unidentified, size_t{1});
    CHECK_MSG(!exists(asset + ".meta"), "a scan must not mint");
    CHECK_EQ(database.size(), size_t{0});

    // And a reference to it still works, by path, which is every scene written
    // before any of this existed.
    database.ResetStats();
    CHECK_MSG(database.Resolve("", asset) == asset, "a reference with no identity uses its path");
    CHECK_EQ(database.stats().byPath, size_t{1});
    CHECK_EQ(database.stats().byGuid, size_t{0});
}

void testScanningAMissingFolderIsNotACrash() {
    AssetDatabase database;
    const auto scanned = database.Scan((scratchRoot() / "no_such_folder").generic_string());
    CHECK(!scanned.ok);
    CHECK_EQ(database.size(), size_t{0});
}

// --- importing ------------------------------------------------------------

void testImportMintsOnceAndThenLeavesThingsAlone() {
    const fs::path root = freshRoot();
    const std::string first = write(root / "textures" / "floor.png", "pixels");
    const std::string second = write(root / "textures" / "wall.png", "other pixels");

    AssetDatabase database;
    const auto imported = database.Import(root.generic_string());
    CHECK(imported.ok);
    CHECK_EQ(imported.minted, size_t{2});
    CHECK_EQ(imported.adopted, size_t{0});
    CHECK(exists(first + ".meta"));
    CHECK(exists(second + ".meta"));

    const std::string guid = database.GuidForPath(first);
    CHECK_EQ(guid.size(), size_t{32});

    // Running it again mints nothing: the identities are already on disk, and
    // an import that re-minted would break every reference each time it ran.
    const auto again = database.Import(root.generic_string());
    CHECK_EQ(again.minted, size_t{0});
    CHECK_MSG(database.GuidForPath(first) == guid, "and the identity is the one it already had");

    // A fresh database picks the same identities up off disk.
    AssetDatabase reopened;
    const auto scanned = reopened.Scan(root.generic_string());
    CHECK_EQ(scanned.identified, size_t{2});
    CHECK_EQ(scanned.unidentified, size_t{0});
    CHECK_MSG(reopened.GuidForPath(first) == guid, "an identity survives being read back");
}

void testEditingAFileKeepsItsIdentityAndRefreshesItsHash() {
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures" / "floor.png", "pixels");

    AssetDatabase database;
    database.Import(root.generic_string());
    const std::string guid = database.GuidForPath(asset);

    write(root / "textures" / "floor.png", "repainted pixels");
    const auto again = database.Import(root.generic_string());

    CHECK_EQ(again.minted, size_t{0});
    CHECK_EQ(again.refreshed, size_t{1});
    CHECK_MSG(database.GuidForPath(asset) == guid,
              "an edited asset is the same asset; every reference to it must survive");

    // The stored hash has to keep up, because it is what a later adoption
    // matches on.
    const std::string meta = readAll(asset + ".meta");
    CHECK_MSG(meta.find(guid) != std::string::npos, "the sidecar still names it");
}

// --- THE case ---------------------------------------------------------------

void testARenamedAssetIsFoundAgainByItsContents() {
    // Exactly what the README describes: somebody renamed a file in Explorer.
    // The sidecar stays behind under the old name, because Explorer has never
    // heard of it, and the asset arrives with no identity at all.
    const fs::path root = freshRoot();
    const std::string before = write(root / "textures" / "floor_tiles.png", "the same pixels");

    AssetDatabase database;
    database.Import(root.generic_string());
    const std::string guid = database.GuidForPath(before);
    CHECK_EQ(guid.size(), size_t{32});

    // The rename: the asset moves, the sidecar does not.
    std::error_code ec;
    fs::rename(root / "textures" / "floor_tiles.png", root / "textures" / "stone_tiles.png", ec);
    CHECK_MSG(!ec, "the fixture has to actually rename the file");
    const std::string after =
        AssetDatabase::NormalisePath((root / "textures" / "stone_tiles.png").generic_string());

    // A scan alone can see what happened and refuses to guess.
    AssetDatabase looked;
    const auto scanned = looked.Scan(root.generic_string());
    CHECK_EQ(scanned.unidentified, size_t{1});
    CHECK_EQ(scanned.orphaned, size_t{1});

    // The import is what carries the identity across, by CONTENT.
    AssetDatabase reimported;
    const auto imported = reimported.Import(root.generic_string());
    CHECK_EQ(imported.adopted, size_t{1});
    CHECK_MSG(imported.minted == 0,
              "a renamed file must be adopted, not given a brand new identity");

    CHECK_MSG(reimported.GuidForPath(after) == guid,
              "the renamed file carries the identity the old one had");
    CHECK(exists(after + ".meta"));
    CHECK_MSG(!exists(before + ".meta"),
              "and the sidecar left behind is gone, or the next import adopts from it twice");

    // And now the thing the whole feature is for: a reference saved before the
    // rename still finds the file, BY IDENTITY.
    reimported.ResetStats();
    CHECK_MSG(reimported.Resolve(guid, before) == after,
              "a reference saved before the rename finds the file at its new name");
    CHECK_MSG(reimported.stats().byGuid == 1,
              "and it got there by identity - a fallback that happened to be right "
              "would prove nothing");
    CHECK_EQ(reimported.stats().byPath, size_t{0});
    CHECK_EQ(reimported.stats().unresolved, size_t{0});
}

void testAnOpenSceneFollowsARename() {
    // The half that was missing. Identity has survived a rename since asset
    // identity landed - but only through the FILE. A loaded component holds a
    // path and nothing else; the guid that would resolve it was spent when the
    // scene was read. So the editor that was open while somebody renamed a
    // texture in Explorer went on naming a file that is not there, showing a
    // checkerboard, until the scene was saved and read back.
    const fs::path root = freshRoot();
    const std::string before = write(root / "textures" / "floor_tiles.png", "the same pixels");

    // The shared asset, created before the import so it gets an identity too.
    // Its copy of the texture path is the one MaterialSystem::Sync writes onto
    // every component using it, every frame.
    MaterialLibrary materials;
    MaterialAsset shared;
    shared.albedoTexturePath = before;
    const uint32_t id = materials.Create((root / "shared.material").generic_string(), shared);
    CHECK_MSG(id != MaterialLibrary::kInvalidMaterial, "the shared material must be created");

    AssetDatabase database;
    database.Import(root.generic_string());
    const std::string guid = database.GuidForPath(before);
    CHECK_EQ(guid.size(), size_t{32});

    // The scene, open, holding the path the way a component does.
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<MaterialComponent>(entity).albedoTexturePath = before;

    std::error_code ec;
    fs::rename(root / "textures" / "floor_tiles.png", root / "textures" / "stone_tiles.png", ec);
    CHECK_MSG(!ec, "the fixture has to actually rename the file");
    const std::string after =
        AssetDatabase::NormalisePath((root / "textures" / "stone_tiles.png").generic_string());

    AssetDatabase reimported;
    const auto imported = reimported.Import(root.generic_string());
    CHECK_EQ(imported.adopted, size_t{1});

    // The pair is the thing. Import clears its path index BEFORE adopting, so
    // the old path is gone by the time the new one is known - recording the
    // move during adoption is the only moment both halves exist at once, and
    // without them there is no way to know which references to rewrite.
    CHECK_EQ(imported.moved.size(), size_t{1});
    CHECK_MSG(!imported.moved.empty() && imported.moved[0].from == before,
              "the import must say where the identity came from");
    CHECK_MSG(!imported.moved.empty() && imported.moved[0].to == after,
              "and where it went");

    const RepointResult repointed = RepointAssets(registry, &materials, imported.moved);

    CHECK_MSG(registry.get<MaterialComponent>(entity).albedoTexturePath == after,
              "the open scene must name the file where it is now");
    CHECK_MSG(materials.Get(id) && materials.Get(id)->albedoTexturePath == after,
              "and so must the cached asset, or Sync copies the stale path back next frame");
    CHECK_EQ(repointed.componentFields, size_t{1});
    CHECK_EQ(repointed.materialFields, size_t{1});

    // And it is the SAME identity throughout, which is what makes this a
    // re-point rather than a fresh reference that happens to work.
    CHECK_MSG(reimported.GuidForPath(after) == guid,
              "adoption must carry the identity across, not mint a new one");
}

void testARenamedSurfaceTableIsFoundAndTheWeaponFollowsIt() {
    // HU12's review: AssetRefs lists WeaponFeedbackComponent::surfaceTable, but the database did not track the file, so no .meta was ever minted, Import saw no rename and the
    // weapon went on naming a file that was not there.
    const fs::path root = freshRoot();
    const std::string before = write(root / "materials" / "a.surfaces", "{\"surfaces\": []}");

    AssetDatabase database;
    database.Import(root.generic_string());
    CHECK_MSG(exists(before + ".meta"), "an import mints an identity for a surface table");

    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<WeaponFeedbackComponent>(entity).surfaceTable = before;

    std::error_code ec;
    fs::rename(root / "materials" / "a.surfaces", root / "materials" / "b.surfaces", ec);
    CHECK_MSG(!ec, "the fixture has to actually rename the file");
    const std::string after = AssetDatabase::NormalisePath((root / "materials" / "b.surfaces").generic_string());

    AssetDatabase reimported;
    const auto imported = reimported.Import(root.generic_string());
    CHECK_EQ(imported.moved.size(), size_t{1});

    const RepointResult repointed = RepointAssets(registry, nullptr, imported.moved);
    CHECK_EQ(repointed.componentFields, size_t{1});
    CHECK_MSG(registry.get<WeaponFeedbackComponent>(entity).surfaceTable == after, "the open scene's weapon names the table where it is now");
}

void testRepointingMatchesTheWholePathNotJustTheName() {
    // A rewrite that matches too eagerly is worse than one that does nothing:
    // it silently points an object at somebody else's texture, and the scene
    // still renders, so nothing ever says which object went wrong.
    //
    // The tempting shortcut is to compare file NAMES, because that is what a
    // rename changes. Projects are full of a floor.png per folder.
    entt::registry registry;

    const auto renamed = registry.create();
    registry.emplace<MaterialComponent>(renamed).albedoTexturePath = "assets/textures/floor.png";

    const auto sameName = registry.create();
    registry.emplace<MaterialComponent>(sameName).albedoTexturePath = "assets/props/floor.png";

    std::vector<AssetDatabase::Move> moves;
    moves.push_back(AssetDatabase::Move{"abc", "assets/textures/floor.png",
                                        "assets/textures/stone.png"});

    const RepointResult repointed = RepointAssets(registry, nullptr, moves);

    CHECK_EQ(repointed.componentFields, size_t{1});
    CHECK_MSG(registry.get<MaterialComponent>(renamed).albedoTexturePath ==
                  "assets/textures/stone.png",
              "the file that moved must follow");
    CHECK_MSG(registry.get<MaterialComponent>(sameName).albedoTexturePath ==
                  "assets/props/floor.png",
              "a different file with the same name must be left alone");
}

void testAdoptionHappensBeforeMinting() {
    // The ordering IS the feature. Mint first and the renamed file has a brand
    // new identity by the time adoption looks, so there is nothing left to
    // adopt - and the headline case silently does nothing while every counter
    // still reads like success.
    //
    // Two files change at once here, so a mint-first implementation has plenty
    // of chances to get in the way.
    const fs::path root = freshRoot();
    const std::string oldA = write(root / "textures" / "a.png", "contents of A");
    const std::string oldB = write(root / "textures" / "b.png", "contents of B");

    AssetDatabase database;
    database.Import(root.generic_string());
    const std::string guidA = database.GuidForPath(oldA);
    const std::string guidB = database.GuidForPath(oldB);

    std::error_code ec;
    fs::rename(root / "textures" / "a.png", root / "textures" / "alpha.png", ec);
    fs::rename(root / "textures" / "b.png", root / "textures" / "beta.png", ec);

    AssetDatabase reimported;
    const auto imported = reimported.Import(root.generic_string());
    CHECK_EQ(imported.adopted, size_t{2});
    CHECK_EQ(imported.minted, size_t{0});

    const std::string newA =
        AssetDatabase::NormalisePath((root / "textures" / "alpha.png").generic_string());
    const std::string newB =
        AssetDatabase::NormalisePath((root / "textures" / "beta.png").generic_string());

    CHECK_MSG(reimported.GuidForPath(newA) == guidA, "each identity follows its own contents");
    CHECK_MSG(reimported.GuidForPath(newB) == guidB, "and does not cross over to the other");
}

void testARenamedAndEditedAssetIsALimitationNotABug() {
    // Stated rather than solved. The stored hash is from the last import, so a
    // file that was renamed AND edited before the next one matches nothing.
    // Recovering it needs a similarity measure rather than an equality, which
    // is a different feature with a different failure mode.
    const fs::path root = freshRoot();
    write(root / "textures" / "a.png", "original");

    AssetDatabase database;
    database.Import(root.generic_string());

    std::error_code ec;
    fs::rename(root / "textures" / "a.png", root / "textures" / "b.png", ec);
    write(root / "textures" / "b.png", "edited as well");

    AssetDatabase reimported;
    const auto imported = reimported.Import(root.generic_string());
    CHECK_MSG(imported.adopted == 0 && imported.minted == 1,
              "renamed AND edited is a new asset, and this records that it is");
}

// --- resolution -------------------------------------------------------------

void testResolutionSaysWhichRouteItTook() {
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures" / "floor.png", "pixels");

    AssetDatabase database;
    database.Import(root.generic_string());
    const std::string guid = database.GuidForPath(asset);

    database.ResetStats();
    CHECK_MSG(database.Resolve(guid, asset) == asset, "an identity that resolves wins");
    CHECK_EQ(database.stats().byGuid, size_t{1});

    // No identity at all: every scene written before this feature existed.
    CHECK(database.Resolve("", "assets/textures/whatever.png") ==
          "assets/textures/whatever.png");
    CHECK_EQ(database.stats().byPath, size_t{1});

    // An identity nothing answers to. The saved path is used, and this is
    // COUNTED - a fallback that looks like success is worse than no feature,
    // because it is the old broken behaviour wearing this one's clothes.
    const std::string missing(32, 'f');
    CHECK(database.Resolve(missing, "assets/textures/gone.png") ==
          "assets/textures/gone.png");
    CHECK_EQ(database.stats().unresolved, size_t{1});
    CHECK_MSG(database.stats().byGuid == 1, "an unresolved identity is not a hit");
}

void testAnEmptyReferenceStaysEmpty() {
    // A material with no normal map is not a broken reference.
    AssetDatabase database;
    database.ResetStats();
    CHECK(database.Resolve("", "").empty());
    CHECK_EQ(database.stats().unresolved, size_t{0});
}

void testACorruptSidecarIsIgnoredRatherThanTrusted() {
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures" / "floor.png", "pixels");

    // Not JSON at all, and JSON with an identity of the wrong length: both are
    // an asset with no usable identity, not an asset with a broken one.
    write(root / "textures" / "floor.png.meta", "this is not json {{{");

    AssetDatabase database;
    const auto scanned = database.Scan(root.generic_string());
    CHECK_EQ(scanned.identified, size_t{0});
    CHECK_EQ(scanned.unidentified, size_t{1});

    write(root / "textures" / "floor.png.meta", "{ \"Guid\": \"tooshort\", \"Hash\": \"1\" }");
    const auto again = database.Scan(root.generic_string());
    CHECK_EQ(again.identified, size_t{0});

    // An import replaces it with one that works rather than leaving the asset
    // unreachable forever.
    AssetDatabase repairing;
    const auto imported = repairing.Import(root.generic_string());
    CHECK_EQ(imported.minted, size_t{1});
    CHECK_EQ(repairing.GuidForPath(asset).size(), size_t{32});
}

void testTheHashSurvivesJsonsDoubles() {
    // A 64-bit hash written as a JSON NUMBER comes back rounded, because every
    // JSON number is a double. It looked fine, and every adoption missed.
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures" / "floor.png",
                                    std::string(4096, '\xa7'));

    AssetDatabase database;
    database.Import(root.generic_string());

    const uint64_t hash = AssetDatabase::HashFile(asset);
    CHECK_MSG(hash > (1ull << 53), "the fixture needs a hash a double cannot hold exactly");

    // Renaming and re-importing is what actually exercises the stored value.
    std::error_code ec;
    fs::rename(root / "textures" / "floor.png", root / "textures" / "moved.png", ec);

    AssetDatabase reimported;
    const auto imported = reimported.Import(root.generic_string());
    CHECK_MSG(imported.adopted == 1, "the stored hash has to come back bit for bit");
}


// --- Import settings: how a texture asks to be sampled -------------------
//
// The engine filtered every texture linearly with no way to say otherwise,
// which makes pixel art blurred and unfixable. It is the one thing the sprite
// work found that a quad, a UV transform and an unlit material genuinely
// cannot express - region, flip, pivot and pixels-per-unit all already can.
//
// It belongs to the ASSET rather than to a material because TextureRegistry
// caches by path: two materials naming one file cannot disagree about it, since
// the first to ask would silently decide for both.
//
// Driven through the public surface only - FilterForAsset and Import - because
// that is what TextureRegistry and the importer actually call.

// A .meta as a hand-edited file, which is how somebody turns this on today.
std::string writeMeta(const fs::path& path, const std::string& guid,
                      const std::string& hash, const std::string& filter) {
    std::string text = "{\n  \"Guid\": \"" + guid + "\",\n  \"Hash\": \"" + hash + "\"";
    if (!filter.empty()) text += ",\n  \"Filter\": \"" + filter + "\"";
    text += "\n}\n";
    return write(path, text);
}

static void testATextureWithNoMetaIsFilteredLinearly() {
    // Every texture in the tree today, and every generated one - which is what
    // UploadRGBA hands over, under a key that was never a path.
    const fs::path root = freshRoot();

    CHECK_MSG(AssetDatabase::FilterForAsset((root / "textures/absent.png").generic_string()) ==
                  AssetDatabase::TextureFilter::Linear,
              "a texture with no .meta is linear");
    CHECK_MSG(AssetDatabase::FilterForAsset("generated:tone") ==
                  AssetDatabase::TextureFilter::Linear,
              "and so is a name that was never a path");
}

static void testAMetaThatSaysNothingStillMeansLinear() {
    // Every .meta already committed says nothing about filtering, and must go
    // on meaning what it has always meant. Nothing migrates.
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures/plain.png", "not really a png");
    writeMeta(root / "textures/plain.png.meta",
              "320e51673e6f8a91c3d06bca0efebea9", "c3d06bca0efebea9", "");

    CHECK_MSG(AssetDatabase::FilterForAsset(asset) == AssetDatabase::TextureFilter::Linear,
              "silence is linear");
}

static void testAMetaCanAskForNearest() {
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures/pixel_art.png", "pixels");
    writeMeta(root / "textures/pixel_art.png.meta",
              "7e56bc09147250985d6a0e1624caacee", "5d6a0e1624caacee", "nearest");

    CHECK_MSG(AssetDatabase::FilterForAsset(asset) == AssetDatabase::TextureFilter::Nearest,
              "and asking for nearest is heard");
}

static void testAReimportKeepsTheFilterSomebodyChose() {
    // THE ONE THAT WOULD HAVE BITTEN. Import rewrites a .meta whenever the
    // asset's content hash moves, which is every time the artist saves the
    // file - so an import setting the importer did not carry forward would
    // survive exactly until the next edit, and come back as a blurred sprite
    // with nothing to blame.
    //
    // It works because ReadMeta fills the whole entry and Import writes that
    // entry back, rather than minting a fresh one. Asserted rather than left to
    // that happening to stay true.
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures/hero.png", "version one");
    writeMeta(root / "textures/hero.png.meta",
              "239e87cb7045b349edfbc46b8f882006", "0", "nearest");

    AssetDatabase database;
    database.Import(root.generic_string());
    const std::string guid = database.GuidForPath(asset);
    CHECK_EQ(guid.size(), size_t{32});

    // The artist saves the file again, which moves the hash and makes Import
    // rewrite the .meta.
    write(root / "textures/hero.png", "version two, a different length entirely");
    const auto again = database.Import(root.generic_string());
    CHECK_MSG(again.refreshed >= 1, "the changed asset was re-imported");

    CHECK_MSG(AssetDatabase::FilterForAsset(asset) == AssetDatabase::TextureFilter::Nearest,
              "and the filter survived the rewrite");
    CHECK_MSG(database.GuidForPath(asset) == guid,
              "along with the identity, which is the thing the rewrite is for");
}

static void testImportingAPlainTextureWritesNoFilterKey() {
    // A .meta that said "linear" would be a diff across every identity file in
    // the project the first time anyone imported it, saying the thing their
    // absence already said. Those files are committed, and a diff nobody reads
    // is a diff that hides the one line that mattered.
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures/ordinary.png", "pixels");

    AssetDatabase database;
    database.Import(root.generic_string());

    std::ifstream in((root / "textures/ordinary.png.meta"), std::ios::binary);
    CHECK_MSG(in.is_open(), "the importer minted a .meta");
    const std::string text((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
    CHECK_MSG(text.find("Filter") == std::string::npos,
              "and said nothing about filtering: " + text);
    CHECK_MSG(AssetDatabase::FilterForAsset(asset) == AssetDatabase::TextureFilter::Linear,
              "which reads back as linear");
}

static void testAFilterFromTheFutureIsNotAnError() {
    // A typo, or a setting written by a later build. A texture that refuses to
    // load because its import settings are from the future is worse than one
    // that loads looking slightly wrong - and the IDENTITY is in the same file,
    // so refusing the entry over an import setting would lose the rename
    // recovery that is the whole reason a .meta exists.
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures/future.png", "pixels");
    writeMeta(root / "textures/future.png.meta",
              "083faf927389156960b458882481ad94", "60b458882481ad94", "anisotropic16x");

    CHECK_MSG(AssetDatabase::FilterForAsset(asset) == AssetDatabase::TextureFilter::Linear,
              "an unrecognised filter falls back");

    AssetDatabase database;
    database.Scan(root.generic_string());
    CHECK_MSG(database.GuidForPath(asset) == "083faf927389156960b458882481ad94",
              "and the identity in the same file is still read");
}

static void testTheTwoSpellingsAgreeWithEachOther() {
    // The writer and the reader use one pair of functions, so they cannot come
    // to disagree about how a filter is spelled on disk.
    for (const auto filter : { AssetDatabase::TextureFilter::Linear,
                               AssetDatabase::TextureFilter::Nearest }) {
        CHECK_MSG(AssetDatabase::FilterFromName(AssetDatabase::NameOfFilter(filter)) == filter,
                  std::string("round trip through \"") +
                      AssetDatabase::NameOfFilter(filter) + "\"");
    }
}

// --- The rest of the import settings: wrap, mip chain, alpha border ------
//
// Three more keys mirroring Godot's texture import, so an asset imported there
// can be drawn the same way here. Every one defaults to what the engine did
// before it existed, so the committed .meta files, which name none of them,
// mean what they always meant - and the importer, which rewrites a .meta each
// time its asset changes, has to carry them forward as it carries the filter.

// A .meta whose body after the identity is `extra`, verbatim.
std::string writeMetaWith(const fs::path& path, const std::string& guid, const std::string& extra) {
    std::string text = "{\n  \"Guid\": \"" + guid + "\",\n  \"Hash\": \"0\"";
    if (!extra.empty()) text += ",\n  " + extra;
    text += "\n}\n";
    return write(path, text);
}

static void testNoImportKeysMeansTodaysUpload() {
    const fs::path root = freshRoot();
    const AssetDatabase::TextureSettings defaults{};
    CHECK_MSG(defaults.filter == AssetDatabase::TextureFilter::Linear &&
                  defaults.wrap == AssetDatabase::TextureWrap::Repeat && defaults.mipmaps &&
                  !defaults.fixAlphaBorder,
              "linear, repeat, a mip chain and the pixels as decoded");

    CHECK_MSG(AssetDatabase::TextureSettingsForAsset((root / "textures/absent.png").generic_string()) ==
                  defaults,
              "a texture with no .meta asks for nothing");

    const std::string asset = write(root / "textures/plain.png", "pixels");
    writeMetaWith(root / "textures/plain.png.meta", "53a8f0e2b9c14d7a8e6f1b2c3d4e5f60", "");
    CHECK_MSG(AssetDatabase::TextureSettingsForAsset(asset) == defaults,
              "and nor does a .meta that names only its identity");
}

static void testAMetaCanAskForEachImportSetting() {
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures/sprite.png", "pixels");
    writeMetaWith(root / "textures/sprite.png.meta", "0a1b2c3d4e5f60718293a4b5c6d7e8f9",
                  "\"Filter\": \"nearest\",\n  \"Wrap\": \"clamp\",\n  \"Mipmaps\": false,\n"
                  "  \"FixAlphaBorder\": true");

    const auto settings = AssetDatabase::TextureSettingsForAsset(asset);
    CHECK(settings.filter == AssetDatabase::TextureFilter::Nearest);
    CHECK(settings.wrap == AssetDatabase::TextureWrap::Clamp);
    CHECK_MSG(!settings.mipmaps, "one level");
    CHECK_MSG(settings.fixAlphaBorder, "the alpha border fixed");

    // Each on its own, so one key cannot be read off another's line.
    const std::string tiled = write(root / "textures/tiled.png", "pixels");
    writeMetaWith(root / "textures/tiled.png.meta", "1a1b2c3d4e5f60718293a4b5c6d7e8f9",
                  "\"Mipmaps\": false");
    const auto onlyMips = AssetDatabase::TextureSettingsForAsset(tiled);
    CHECK_MSG(!onlyMips.mipmaps && onlyMips.wrap == AssetDatabase::TextureWrap::Repeat &&
                  !onlyMips.fixAlphaBorder && onlyMips.filter == AssetDatabase::TextureFilter::Linear,
              "Mipmaps alone changes the mip chain alone");
}

static void testAReimportKeepsEveryImportSetting() {
    // The filter's hazard again, three times over: Import rewrites the .meta
    // whenever the asset's hash moves, and a key it did not carry forward
    // would survive only until the next time the artist saved the file.
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures/worker.png", "version one");
    writeMetaWith(root / "textures/worker.png.meta", "2a1b2c3d4e5f60718293a4b5c6d7e8f9",
                  "\"Wrap\": \"clamp\",\n  \"Mipmaps\": false,\n  \"FixAlphaBorder\": true");

    AssetDatabase database;
    database.Import(root.generic_string());
    write(root / "textures/worker.png", "version two, and longer than the first");
    const auto again = database.Import(root.generic_string());
    CHECK_MSG(again.refreshed >= 1, "the changed asset was re-imported, rewriting its .meta");

    const auto settings = AssetDatabase::TextureSettingsForAsset(asset);
    CHECK_MSG(settings.wrap == AssetDatabase::TextureWrap::Clamp, "the wrap survived the rewrite");
    CHECK_MSG(!settings.mipmaps, "so did the single level");
    CHECK_MSG(settings.fixAlphaBorder, "and the alpha border");
    CHECK_MSG(database.GuidForPath(asset) == "2a1b2c3d4e5f60718293a4b5c6d7e8f9",
              "along with the identity");
}

static void testImportingWritesNoImportKeysItWasNotGiven() {
    const fs::path root = freshRoot();
    write(root / "textures/ordinary.png", "pixels");
    AssetDatabase database;
    database.Import(root.generic_string());

    const std::string text = readAll(root / "textures/ordinary.png.meta");
    CHECK_MSG(!text.empty(), "the importer minted a .meta");
    CHECK_MSG(text.find("Wrap") == std::string::npos && text.find("Mipmaps") == std::string::npos &&
                  text.find("FixAlphaBorder") == std::string::npos,
              "and said nothing its absence already says: " + text);
}

static void testAnImportSettingThisBuildCannotReadIsTheDefault() {
    // A word from a later build, or a value of the wrong type. The identity in
    // the same file must still be read - it is what a rename is recovered by.
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures/odd.png", "pixels");
    writeMetaWith(root / "textures/odd.png.meta", "3a1b2c3d4e5f60718293a4b5c6d7e8f9",
                  "\"Wrap\": \"mirror\",\n  \"Mipmaps\": \"no\",\n  \"FixAlphaBorder\": 1");
    CHECK_MSG(AssetDatabase::TextureSettingsForAsset(asset) == AssetDatabase::TextureSettings{},
              "each falls back to its default");

    AssetDatabase database;
    database.Scan(root.generic_string());
    CHECK_MSG(database.GuidForPath(asset) == "3a1b2c3d4e5f60718293a4b5c6d7e8f9",
              "and the identity is still read");

    for (const auto wrap : {AssetDatabase::TextureWrap::Repeat, AssetDatabase::TextureWrap::Clamp}) {
        CHECK_MSG(AssetDatabase::WrapFromName(AssetDatabase::NameOfWrap(wrap)) == wrap,
                  std::string("the wrap round-trips through \"") + AssetDatabase::NameOfWrap(wrap) +
                      "\"");
    }
}



// --- S13: the UI image component's path, followed and loaded -----------------

// A UIImage names its file by path, so a moved or re-imported PNG leaves a stale path in an open scene unless RepointAssets reaches it (the component was in
// none of its loops). Counted as a component field, like a mesh's.
static void testRepointAlsoMovesUiImagePaths() {
    entt::registry registry;
    const auto moved = registry.create();
    auto& crest = registry.emplace<UIImageComponent>(moved);
    crest.path = "assets/ui/crest.png";
    crest.texture = 77;
    const auto sameName = registry.create();
    registry.emplace<UIImageComponent>(sameName).path = "assets/props/crest.png";
    const auto generated = registry.create();
    registry.emplace<UIImageComponent>(generated).texture = 5;   // a generated image: no path, nothing to move
    const auto second = registry.create();
    registry.emplace<UIImageComponent>(second).path = "assets/ui/crest.png";
    const auto material = registry.create();
    registry.emplace<MaterialComponent>(material).albedoTexturePath = "assets/ui/crest.png";

    std::vector<AssetDatabase::Move> moves;
    moves.push_back(AssetDatabase::Move{"abc", "assets/ui/crest.png", "assets/ui/emblem.png"});
    const RepointResult repointed = RepointAssets(registry, nullptr, moves);

    CHECK_MSG(registry.get<UIImageComponent>(moved).path == "assets/ui/emblem.png", "the image that named the moved file follows it");
    CHECK_MSG(registry.get<UIImageComponent>(second).path == "assets/ui/emblem.png", "every image that named it does");
    CHECK_MSG(registry.get<UIImageComponent>(sameName).path == "assets/props/crest.png", "a different file with the same name is left alone");
    CHECK_MSG(registry.get<UIImageComponent>(generated).path.empty() && registry.get<UIImageComponent>(generated).texture == 5, "a generated image has no path to move and keeps its handle");
    CHECK_MSG(registry.get<UIImageComponent>(moved).texture == 77, "the handle of a path image is not touched either");
    CHECK_MSG(registry.get<MaterialComponent>(material).albedoTexturePath == "assets/ui/emblem.png", "the material is still followed");
    CHECK_EQ(repointed.componentFields, size_t{3});
}

// S14: the pictures of a button's skin (five), a toggle's two and a slider's three are asset paths as well, and a rename that missed them would leave a menu's art
// pointing at a file that is not there. Each is counted as a component field, like an image's.
static void testRepointAlsoMovesWidgetImagePaths() {
    entt::registry registry;
    const auto button = registry.create();
    auto& skin = registry.emplace<UIButtonComponent>(button).skin;
    skin.normal = "assets/ui/a.png";
    skin.hover = "assets/ui/a.png";
    skin.pressed = "assets/ui/a.png";
    skin.disabled = "assets/ui/a.png";
    skin.focused = "assets/ui/a.png";
    const auto plain = registry.create();
    registry.emplace<UIButtonComponent>(plain);   // no skin: nothing to move, nothing to count
    const auto toggle = registry.create();
    auto& box = registry.emplace<UIToggleComponent>(toggle);
    box.onImage = "assets/ui/a.png";
    box.offImage = "assets/ui/other/a.png";
    const auto slider = registry.create();
    auto& bar = registry.emplace<UISliderComponent>(slider);
    bar.trackImage = "assets/ui/a.png";
    bar.fillImage = "assets/ui/a.png";
    bar.handleImage = "assets/ui/b.png";
    // The two pictures the pair above leaves out: a toggle's OFF picture and a slider's HANDLE, each on a widget of its own.
    const auto offOnly = registry.create();
    registry.emplace<UIToggleComponent>(offOnly).offImage = "assets/ui/a.png";
    const auto handleOnly = registry.create();
    registry.emplace<UISliderComponent>(handleOnly).handleImage = "assets/ui/a.png";

    std::vector<AssetDatabase::Move> moves;
    moves.push_back(AssetDatabase::Move{"abc", "assets/ui/a.png", "assets/ui/moved.png"});
    const RepointResult repointed = RepointAssets(registry, nullptr, moves);

    const UIStateSkin& moved = registry.get<UIButtonComponent>(button).skin;
    CHECK_MSG(moved.normal == "assets/ui/moved.png", "a skin's normal picture follows the file");
    CHECK_MSG(moved.hover == "assets/ui/moved.png", "its hover picture");
    CHECK_MSG(moved.pressed == "assets/ui/moved.png", "its pressed picture");
    CHECK_MSG(moved.disabled == "assets/ui/moved.png", "its disabled picture");
    CHECK_MSG(moved.focused == "assets/ui/moved.png", "its focused picture");
    CHECK_MSG(registry.get<UIButtonComponent>(plain).skin.normal.empty(), "a button with no skin is left with none");
    CHECK_MSG(registry.get<UIToggleComponent>(toggle).onImage == "assets/ui/moved.png", "a toggle's on picture");
    CHECK_MSG(registry.get<UIToggleComponent>(toggle).offImage == "assets/ui/other/a.png", "and a different file with the same name is left alone");
    CHECK_MSG(registry.get<UISliderComponent>(slider).trackImage == "assets/ui/moved.png", "a slider's track picture");
    CHECK_MSG(registry.get<UISliderComponent>(slider).fillImage == "assets/ui/moved.png", "its fill picture");
    CHECK_MSG(registry.get<UISliderComponent>(slider).handleImage == "assets/ui/b.png", "its handle picture, which names another file, is left alone");
    CHECK_MSG(registry.get<UIToggleComponent>(offOnly).offImage == "assets/ui/moved.png", "a toggle's off picture follows the file too");
    CHECK_MSG(registry.get<UISliderComponent>(handleOnly).handleImage == "assets/ui/moved.png", "and a slider's handle picture");
    CHECK_EQ(repointed.componentFields, size_t{5 + 1 + 2 + 2});
}

namespace {

// A tiny PNG on disk: `pixels` is width * height RGBA.
std::string writePng(const fs::path& path, int width, int height, const std::vector<uint8_t>& pixels) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    stbi_write_png(path.generic_string().c_str(), width, height, 4, pixels.data(), width * 4);
    return AssetDatabase::NormalisePath(path.generic_string());
}

} // namespace

// HK13: a HUD image gets a mip chain only when its .meta SAYS "Mipmaps": true. Absent is the texture default (a chain for a material) and one level for the HUD, as
// every UI image has been; nearest filtering refuses it, because the HUD's Nearest sampler would read the small levels too and a pixel-art icon drawn small would blur.
static void testAUiImageAsksForAMipChainOnlyByName() {
    const fs::path root = freshRoot();
    const std::vector<uint8_t> pixels(2 * 2 * 4, 255);
    const auto load = [&](const char* name, const std::string& extra, UIImageFiles::Decoded& out) {
        const std::string file = writePng(root / "ui" / name, 2, 2, pixels);
        if (!extra.empty()) writeMetaWith(root / "ui" / (std::string(name) + ".meta"), "4a1b2c3d4e5f60718293a4b5c6d7e8f9", extra);
        std::string reason;
        return UIImageFiles::Load(file, out, &reason);
    };
    UIImageFiles::Decoded absent, stated, off, pixelArt;
    CHECK(load("absent.png", "", absent) && load("stated.png", "\"Mipmaps\": true", stated) && load("off.png", "\"Mipmaps\": false", off) &&
          load("art.png", "\"Filter\": \"nearest\",\n  \"Mipmaps\": true", pixelArt));
    CHECK_MSG(!absent.mipmaps && !absent.mipmapsRefused, "no .meta: one level, as ever");
    CHECK_MSG(stated.mipmaps && !stated.mipmapsRefused, "\"Mipmaps\": true: a chain");
    CHECK_MSG(!off.mipmaps && !off.mipmapsRefused, "\"Mipmaps\": false: one level");
    CHECK_MSG(!pixelArt.mipmaps && pixelArt.mipmapsRefused && pixelArt.nearest, "nearest: asked for and refused, and the image says so");

    CHECK_MSG(AssetDatabase::TextureSettingsForAsset((root / "ui/stated.png").generic_string()).hudMipmaps &&
                  !AssetDatabase::TextureSettingsForAsset((root / "ui/absent.png").generic_string()).hudMipmaps,
              "the settings say the same: stated is not the default");
}

// The writer keeps a stated "Mipmaps": true. It used to write nothing for true (the default), which is right for a texture and would have dropped a HUD image's chain the
// next time anything else in its .meta changed.
static void testAStatedMipmapsKeySurvivesTheWriter() {
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures/icon.png", "version one");
    const fs::path meta = root / "textures/icon.png.meta";

    AssetDatabase database;
    database.Import(root.generic_string());
    CHECK_MSG(readAll(meta).find("Mipmaps") == std::string::npos, "an import states nothing");

    AssetDatabase::TextureSettings hud;
    hud.hudMipmaps = true;
    CHECK(AssetDatabase::SetTextureSettings(asset, hud));
    CHECK_MSG(readAll(meta).find("\"Mipmaps\": true") != std::string::npos, "asking for HUD mips writes the key: " + readAll(meta));
    CHECK(AssetDatabase::TextureSettingsForAsset(asset) == hud);

    AssetDatabase::TextureSettings clamped = AssetDatabase::TextureSettingsForAsset(asset);
    clamped.wrap = AssetDatabase::TextureWrap::Clamp;
    CHECK(AssetDatabase::SetTextureSettings(asset, clamped));
    CHECK_MSG(AssetDatabase::TextureSettingsForAsset(asset).hudMipmaps, "another setting changed: the statement stays");

    write(root / "textures/icon.png", "version two, and longer than the first");
    CHECK(database.Import(root.generic_string()).refreshed >= 1);
    CHECK_MSG(AssetDatabase::TextureSettingsForAsset(asset).hudMipmaps, "and a re-import keeps it");

    AssetDatabase::TextureSettings plain = AssetDatabase::TextureSettingsForAsset(asset);
    plain.hudMipmaps = false;
    CHECK(AssetDatabase::SetTextureSettings(asset, plain));
    CHECK_MSG(readAll(meta).find("Mipmaps") == std::string::npos, "not asked for any more: the key goes, as the default does: " + readAll(meta));

    AssetDatabase::TextureSettings single = plain;
    single.mipmaps = false;
    single.hudMipmaps = true;   // no chain at all: nothing for the HUD to have
    CHECK(AssetDatabase::SetTextureSettings(asset, single));
    CHECK_MSG(readAll(meta).find("\"Mipmaps\": false") != std::string::npos && !AssetDatabase::TextureSettingsForAsset(asset).hudMipmaps,
              "one level is one level, for the HUD too: " + readAll(meta));
}

// UIImageFiles::Load is what the store uploads: the file as RGBA, and what the .meta beside it asks. The filter is the ASSET's (a UI image has no filter field);
// the alpha border is the asset's too; the wrap and the mip chain are not read, because a UI image is one level and clamped.
static void testAUiImageFileIsLoadedAsItsMetaAsks() {
    const fs::path root = freshRoot();
    // 2 x 2: an opaque red texel at the left and three fully transparent black ones (what a paint program leaves under alpha 0).
    const std::vector<uint8_t> pixels = {255, 0, 0, 255, 0, 0, 0, 0,
                                         0, 0, 0, 0,     0, 0, 0, 0};
    const std::string plain = writePng(root / "ui/plain.png", 2, 2, pixels);

    UIImageFiles::Decoded decoded;
    std::string reason;
    CHECK_MSG(UIImageFiles::Load(plain, decoded, &reason), "a PNG with no .meta loads: " + reason);
    CHECK_MSG(decoded.width == 2 && decoded.height == 2 && decoded.rgba.size() == 16, "at its own size, four bytes a texel");
    CHECK_MSG(decoded.rgba.size() == 16 && decoded.rgba[0] == 255 && decoded.rgba[3] == 255 && decoded.rgba[7] == 0, "with the pixels as they were written");
    CHECK_MSG(!decoded.nearest, "and filtered linearly, as a texture with no .meta always was");
    CHECK_MSG(decoded.rgba.size() == 16 && decoded.rgba[4] == 0 && decoded.rgba[5] == 0, "the colour under alpha zero is left alone unless the .meta asks");

    const std::string pixelArt = writePng(root / "ui/pixel.png", 2, 2, pixels);
    writeMetaWith(root / "ui/pixel.png.meta", "3a1b2c3d4e5f60718293a4b5c6d7e8f9",
                  "\"Filter\": \"nearest\",\n  \"Wrap\": \"repeat\",\n  \"Mipmaps\": true,\n  \"FixAlphaBorder\": true");
    UIImageFiles::Decoded art;
    CHECK_MSG(UIImageFiles::Load(pixelArt, art, &reason), "a PNG with a .meta loads: " + reason);
    CHECK_MSG(art.nearest, "Filter: Nearest in the .meta is the image's sampler: pixel art for a HUD, by the mechanism sprites use");
    CHECK_MSG(art.rgba.size() == 16 && art.rgba[3] == 255 && art.rgba[7] == 0, "alpha is never touched");
    CHECK_MSG(art.rgba.size() == 16 && art.rgba[4] == 255 && art.rgba[5] == 0 && art.rgba[6] == 0,
              "FixAlphaBorder gives a transparent texel beside the opaque one its colour, so linear filtering at the edge blends toward the picture");

    // What cannot be loaded says why, and leaves the output alone.
    UIImageFiles::Decoded untouched;
    untouched.width = 7;
    std::string missingReason;
    CHECK_MSG(!UIImageFiles::Load((root / "ui/absent.png").generic_string(), untouched, &missingReason), "a file that is not there does not load");
    CHECK_MSG(!missingReason.empty() && untouched.width == 7 && untouched.rgba.empty(), "it says why, and the output is untouched");
    const std::string notAnImage = write(root / "ui/text.png", "this is not a PNG");
    std::string textReason;
    CHECK_MSG(!UIImageFiles::Load(notAnImage, untouched, &textReason) && !textReason.empty(), "a file that is not an image does not load, and says why");
    CHECK_MSG(!UIImageFiles::Load("", untouched, nullptr), "an empty path does not load, and a null reason is allowed");
    std::string emptyReason;
    CHECK_MSG(!UIImageFiles::Load("", untouched, &emptyReason) && emptyReason == "the path is empty", "an empty path is refused by name, before the decoder is asked: " + emptyReason);

    // A picture that is not square says which side is which (the slice and the aspect of every image read it): 3 wide, 2 high.
    const std::vector<uint8_t> wide(3 * 2 * 4, 200);
    const std::string wideFile = writePng(root / "ui/wide.png", 3, 2, wide);
    UIImageFiles::Decoded wideOut;
    CHECK_MSG(UIImageFiles::Load(wideFile, wideOut, &reason), "a PNG that is not square loads: " + reason);
    CHECK_MSG(wideOut.width == 3 && wideOut.height == 2, "its width is its width and its height is its height");
    CHECK_MSG(wideOut.rgba.size() == 24 && wideOut.rgba[23] == 200, "and every texel of it arrives, the last one included");
}

// --- S15: the texture import settings, written back ---------------------------
//
// Before this the only way to say "nearest" was a text editor on the .meta. The setter is the editor's Texture Import panel's one write, and what it has to
// hold is the identity: a rewrite that lost the Guid or the Hash would orphan every scene that names the texture, which is what the atomic write exists to prevent.

static std::string guidLine(const std::string& guid) { return "\"Guid\": \"" + guid + "\""; }

static void testTheSetterKeepsTheIdentityAndWritesWhatItWasGiven() {
    const fs::path root = freshRoot();
    const std::string guid = "7a1b2c3d4e5f60718293a4b5c6d7e8f9";
    const std::string asset = write(root / "textures/hero.png", "pixels");
    writeMeta(root / "textures/hero.png.meta", guid, "00000000deadbeef", "nearest");

    AssetDatabase::TextureSettings wanted;
    wanted.filter = AssetDatabase::TextureFilter::Linear;
    wanted.wrap = AssetDatabase::TextureWrap::Clamp;
    wanted.mipmaps = false;
    wanted.fixAlphaBorder = true;
    CHECK_MSG(AssetDatabase::SetTextureSettings(asset, wanted), "a texture with a .meta takes its settings");

    const std::string text = readAll(root / "textures/hero.png.meta");
    CHECK_MSG(text.find(guidLine(guid)) != std::string::npos, "the Guid is still the one it had: " + text);
    CHECK_MSG(text.find("\"Hash\": \"00000000deadbeef\"") != std::string::npos, "and so is the Hash: " + text);
    CHECK_MSG(AssetDatabase::TextureSettingsForAsset(asset) == wanted, "and the reader sees every setting as it was written");
    CHECK_MSG(text.find("Filter") == std::string::npos, "the filter went back to linear, which a .meta says by saying nothing: " + text);

    AssetDatabase database;
    database.Scan(root.generic_string());
    CHECK_MSG(database.GuidForPath(asset) == guid, "a scan finds the identity where it was");
}

static void testTheSetterRoundTripsEverySetting() {
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures/all.png", "pixels");
    writeMeta(root / "textures/all.png.meta", "8a1b2c3d4e5f60718293a4b5c6d7e8f9", "0000000000000abc", "");

    int combinations = 0;
    int wrote = 0;
    for (int bits = 0; bits < 16; ++bits) {
        AssetDatabase::TextureSettings settings;
        settings.filter = (bits & 1) ? AssetDatabase::TextureFilter::Nearest : AssetDatabase::TextureFilter::Linear;
        settings.wrap = (bits & 2) ? AssetDatabase::TextureWrap::Clamp : AssetDatabase::TextureWrap::Repeat;
        settings.mipmaps = (bits & 4) == 0;
        settings.fixAlphaBorder = (bits & 8) != 0;
        if (AssetDatabase::SetTextureSettings(asset, settings)) ++wrote;
        if (AssetDatabase::TextureSettingsForAsset(asset) == settings) ++combinations;
    }
    CHECK_MSG(wrote == 16, "every one of the sixteen settings is accepted, one after another");
    CHECK_MSG(combinations == 16, "and each reads back as written, no key leaking into the next");
    CHECK_MSG(AssetDatabase::IsTexturePath(asset), "the path was a texture all along");
}

static void testTheDefaultsAreWrittenAsNoKeysAtAll() {
    const fs::path root = freshRoot();
    const std::string guid = "9a1b2c3d4e5f60718293a4b5c6d7e8f9";
    const std::string asset = write(root / "textures/back.png", "pixels");
    writeMeta(root / "textures/back.png.meta", guid, "00000000000000aa", "nearest");
    CHECK(AssetDatabase::SetTextureSettings(asset, AssetDatabase::TextureSettings{}));
    const std::string text = readAll(root / "textures/back.png.meta");
    CHECK_MSG(text == "{\n  " + guidLine(guid) + ",\n  \"Hash\": \"00000000000000aa\"\n}\n",
              "going back to the defaults leaves the file Import would have written for a plain texture: " + text);
}

static void testTheSetterWritesNothingWhenNothingChanged() {
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures/same.png", "pixels");
    // A hand-formatted file, which a rewrite would normalise: its bytes are the proof that nothing was rewritten.
    const std::string handWritten = "{ \"Guid\": \"aa1b2c3d4e5f60718293a4b5c6d7e8f9\",   \"Hash\": \"0\",\n \"Filter\": \"nearest\" }";
    write(root / "textures/same.png.meta", handWritten);
    const fs::path meta = root / "textures/same.png.meta";
    std::error_code ec;
    fs::last_write_time(meta, fs::file_time_type::clock::now() - std::chrono::hours(48), ec);
    CHECK_MSG(!ec, "the file's time could be set back");
    // What the file system KEEPS of that time, read back: one that truncates a time to a second or two (HFS+, FAT) hands back a different value than the one set, and
    // a comparison against the value set would then fail with nothing rewritten.
    const auto old = fs::last_write_time(meta, ec);
    CHECK_MSG(!ec, "and read back");

    AssetDatabase::TextureSettings same;
    same.filter = AssetDatabase::TextureFilter::Nearest;
    CHECK_MSG(AssetDatabase::SetTextureSettings(asset, same), "the settings it already has are accepted");
    CHECK_MSG(readAll(meta) == handWritten, "and the file is not touched, by one byte");
    CHECK_MSG(fs::last_write_time(meta, ec) == old, "or by its time");

    AssetDatabase::TextureSettings other = same;
    other.wrap = AssetDatabase::TextureWrap::Clamp;
    CHECK(AssetDatabase::SetTextureSettings(asset, other));
    CHECK_MSG(fs::last_write_time(meta, ec) != old, "a change is written");
    CHECK_MSG(readAll(meta) != handWritten, "and the file is the normalised one");
}

static void testTheSetterWritesInPlaceWhereNoTemporaryCanBeMade() {
    // The card planned "a read-only directory leaves the old file and returns false". That is not what the write does, by design: AtomicFile, when it cannot make its sibling
    // temporary, falls back to the in-place write the code did before it ("refusing to save where it used to work would be a regression"), so a directory that cannot be written
    // beside a .meta that can still saves, and only a .meta that cannot be opened either is a refusal. As root (the cloud) and on Windows a read-only directory stops nothing, so the
    // refusal itself cannot be built here; what can is the fallback: every temporary name the writer tries (UserFile::SetTempNameSource makes them all one) taken by a
    // directory, so that none can be created.
    const fs::path root = freshRoot();
    const std::string guid = "1a1b2c3d4e5f60718293a4b5c6d7e8f9";
    const std::string asset = write(root / "textures/inplace.png", "pixels");
    const fs::path meta = root / "textures/inplace.png.meta";
    writeMeta(meta, guid, "00000000000000c1", "");
    std::error_code ec;
    fs::create_directories(root / "textures/inplace.png.meta.tmp-fixed", ec);
    CHECK_MSG(!ec, "the temporary's name could be taken by a directory here: " + ec.message());
    // A second name for the file: written in place it changes with the file, replaced by a rename it keeps the old bytes. The distinction that shows the save went in place.
    const fs::path link = root / "textures/inplace.keep";
    fs::create_hard_link(meta, link, ec);
    CHECK_MSG(!ec, "a second name for the .meta could be made here: " + ec.message());

    AssetDatabase::TextureSettings settings;
    settings.filter = AssetDatabase::TextureFilter::Nearest;
    UserFile::SetTempNameSource([](int) { return std::string("fixed"); });
    const bool saved = AssetDatabase::SetTextureSettings(asset, settings);
    UserFile::SetTempNameSource(nullptr);
    CHECK_MSG(saved, "with no temporary to make, the settings are still saved");
    CHECK_MSG(readAll(link) == readAll(meta), "and in place: the file's other name sees the new bytes");
    CHECK_MSG(AssetDatabase::TextureSettingsForAsset(asset).filter == AssetDatabase::TextureFilter::Nearest, "in place, and the file holds them");
    CHECK_MSG(readAll(meta).find(guidLine(guid)) != std::string::npos, "with the identity it had");
    CHECK_MSG(fs::is_directory(root / "textures/inplace.png.meta.tmp-fixed", ec), "and what held the temporary's name is left as it was");
}

static void testTheSetterReplacesTheFileAndLeavesNoTemporary() {
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures/atomic.png", "pixels");
    const fs::path meta = root / "textures/atomic.png.meta";
    writeMeta(meta, "ba1b2c3d4e5f60718293a4b5c6d7e8f9", "0000000000000001", "");
    const std::string before = readAll(meta);

    // A second name for the file's contents: written in place, it changes with the file; replaced by a rename, it keeps the old bytes. Only the second is a save a crash cannot truncate.
    const fs::path link = root / "textures/atomic.keep";
    std::error_code ec;
    fs::create_hard_link(meta, link, ec);
    CHECK_MSG(!ec, "a second name for the .meta could be made here: " + ec.message());

    AssetDatabase::TextureSettings settings;
    settings.filter = AssetDatabase::TextureFilter::Nearest;
    CHECK(AssetDatabase::SetTextureSettings(asset, settings));
    CHECK_MSG(readAll(meta) != before, "the .meta changed");
    CHECK_MSG(readAll(link) == before, "and it was REPLACED, not rewritten in place: the file's old name still holds the old bytes");
    CHECK_MSG(::test::tempFilesBeside(meta.string()).empty(), "no temporary is left beside it");
}

static void testTheSetterRefusesWhatItCannotRewriteSafely() {
    const fs::path root = freshRoot();
    AssetDatabase::TextureSettings nearest;
    nearest.filter = AssetDatabase::TextureFilter::Nearest;

    // No .meta: minting is Import's, which adopts a renamed file's orphan by its contents first.
    const std::string bare = write(root / "textures/bare.png", "pixels");
    CHECK_MSG(!AssetDatabase::SetTextureSettings(bare, nearest), "a texture that was never imported is refused");
    CHECK_MSG(!exists((root / "textures/bare.png.meta").string()), "and no identity is minted behind the importer's back");

    // A .meta that has no usable Guid is not an identity to keep.
    const std::string broken = write(root / "textures/broken.png", "pixels");
    write(root / "textures/broken.png.meta", "{ not json");
    CHECK_MSG(!AssetDatabase::SetTextureSettings(broken, nearest), "a .meta that does not parse is refused");
    CHECK_MSG(readAll(root / "textures/broken.png.meta") == "{ not json", "and left exactly as it was");
    const std::string noGuid = write(root / "textures/noguid.png", "pixels");
    write(root / "textures/noguid.png.meta", "{ \"Hash\": \"0\" }");
    CHECK_MSG(!AssetDatabase::SetTextureSettings(noGuid, nearest), "a .meta with no Guid is refused");
    CHECK_MSG(readAll(root / "textures/noguid.png.meta") == "{ \"Hash\": \"0\" }", "and left exactly as it was");
    const std::string shortGuid = write(root / "textures/short.png", "pixels");
    write(root / "textures/short.png.meta", "{ \"Guid\": \"abc\", \"Hash\": \"0\" }");
    CHECK_MSG(!AssetDatabase::SetTextureSettings(shortGuid, nearest), "and so is one whose Guid is not a Guid");

    // The file itself missing: a .meta with nothing beside it is an orphan, and an orphan is adoption's.
    const std::string gone = (root / "textures/gone.png").generic_string();
    writeMeta(root / "textures/gone.png.meta", "ca1b2c3d4e5f60718293a4b5c6d7e8f9", "0000000000000002", "");
    const std::string orphanBefore = readAll(root / "textures/gone.png.meta");
    CHECK_MSG(!AssetDatabase::SetTextureSettings(gone, nearest), "a .meta whose texture is not there is refused");
    CHECK_MSG(readAll(root / "textures/gone.png.meta") == orphanBefore, "and not rewritten");

    // Not a texture: a model, a sound and a material have identities and no texture settings to give them.
    for (const char* name : {"model.glb", "hum.wav", "stone.material", "notes.txt", "noextension"}) {
        const std::string path = write(root / "textures" / name, "bytes");
        writeMeta(root / "textures" / (std::string(name) + ".meta"), "da1b2c3d4e5f60718293a4b5c6d7e8f9", "0000000000000003", "");
        const std::string was = readAll(root / "textures" / (std::string(name) + ".meta"));
        CHECK_MSG(!AssetDatabase::SetTextureSettings(path, nearest), std::string(name) + " is not a texture and is refused");
        CHECK_MSG(readAll(root / "textures" / (std::string(name) + ".meta")) == was, std::string(name) + "'s .meta is left alone");
    }

    CHECK_MSG(!AssetDatabase::SetTextureSettings("", nearest), "an empty path is refused");
}

static void testTheSetterDropsAKeyThisBuildCannotReadAsImportDoes() {
    // The rule Import's own rewrite has always had: a .meta is rewritten from what this build knows. Stated here so a change to it is a change to a test.
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures/future.png", "pixels");
    writeMetaWith(root / "textures/future.png.meta", "ea1b2c3d4e5f60718293a4b5c6d7e8f9",
                  "\"Filter\": \"nearest\",\n  \"Future\": 7");
    AssetDatabase::TextureSettings linear;
    CHECK(AssetDatabase::SetTextureSettings(asset, linear));
    const std::string text = readAll(root / "textures/future.png.meta");
    CHECK_MSG(text.find("Future") == std::string::npos, "a key this build does not know is gone after the rewrite, as it is after an Import: " + text);
    CHECK_MSG(text.find("ea1b2c3d4e5f60718293a4b5c6d7e8f9") != std::string::npos, "the identity is not");
}

static void testTheSetterSurvivesAnImportAndAnEditOfTheTexture() {
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures/worker.png", "version one");
    AssetDatabase database;
    database.Import(root.generic_string());
    const std::string guid = database.GuidForPath(asset);
    CHECK_MSG(guid.size() == 32, "the importer minted an identity");

    CHECK(AssetDatabase::SetTextureSettings(asset, AssetDatabase::PixelArtPreset()));
    write(root / "textures/worker.png", "version two, and longer than the first");
    database.Import(root.generic_string());
    CHECK_MSG(AssetDatabase::TextureSettingsForAsset(asset) == AssetDatabase::PixelArtPreset(), "the settings the panel wrote survive the artist saving the file again");
    CHECK_MSG(database.GuidForPath(asset) == guid, "with the identity");

    AssetDatabase fresh;
    fresh.Scan(root.generic_string());
    CHECK_MSG(fresh.GuidForPath(asset) == guid, "a later scan of the folder finds the same one");
}

static void testThePixelArtPresetIsNearestClampedOneLevel() {
    const auto preset = AssetDatabase::PixelArtPreset();
    CHECK_MSG(preset.filter == AssetDatabase::TextureFilter::Nearest, "nearest, so a texel stays a square");
    CHECK_MSG(preset.wrap == AssetDatabase::TextureWrap::Clamp, "clamped, so a sprite's edge does not wrap in the other side's colour");
    CHECK_MSG(!preset.mipmaps, "one level, so a minified sprite is its own texels and a sheet's cells do not bleed");
    CHECK_MSG(!preset.fixAlphaBorder, "and no alpha-border fix: nearest has no bleed for it to hide");
    CHECK_MSG(!(preset == AssetDatabase::TextureSettings{}), "which is not what a texture with no .meta gets");
}

static void testWhatCountsAsATexturePath() {
    for (const char* path : {"assets/a.png", "assets/a.PNG", "assets/a.Jpg", "assets/a.jpeg", "assets/a.tga", "assets/a.bmp", "./assets/a.png", "assets\\sprites\\a.PNG", "a.png", "x.y.z.png"}) {
        CHECK_MSG(AssetDatabase::IsTexturePath(path), std::string("a texture: ") + path);
    }
    for (const char* path : {"assets/a.obj", "assets/a.glb", "assets/a.wav", "assets/a.material", "assets/a.png.meta", "assets/a.scene", "assets/png", "assets/a", "", ".", "assets/a.png/b", "assets/a.pngx"}) {
        CHECK_MSG(!AssetDatabase::IsTexturePath(path), std::string("not a texture: ") + path);
    }
}

static void testTheReaderSaysWhetherThereIsAnIdentityToEdit() {
    const fs::path root = freshRoot();
    AssetDatabase::TextureSettings out;
    out.filter = AssetDatabase::TextureFilter::Nearest;   // a value the answer must not touch when it is "no"
    const std::string bare = write(root / "textures/bare.png", "pixels");
    CHECK_MSG(!AssetDatabase::ReadTextureSettings(bare, out), "a texture with no .meta has nothing to read");
    CHECK_MSG(out.filter == AssetDatabase::TextureFilter::Nearest, "and the output is left as it was");

    write(root / "textures/broken.png", "pixels");
    write(root / "textures/broken.png.meta", "{ this is not json");
    CHECK_MSG(!AssetDatabase::ReadTextureSettings((root / "textures/broken.png").generic_string(), out), "a .meta that does not parse says no");
    write(root / "textures/anon.png", "pixels");
    write(root / "textures/anon.png.meta", "{ \"Hash\": \"0\", \"Filter\": \"nearest\" }");
    CHECK_MSG(!AssetDatabase::ReadTextureSettings((root / "textures/anon.png").generic_string(), out), "a .meta with no identity says no, whatever else it holds");
    CHECK_MSG(out.filter == AssetDatabase::TextureFilter::Nearest, "and still leaves the output alone");

    const std::string good = write(root / "textures/good.png", "pixels");
    write(root / "textures/good.png.meta",
          "{ \"Guid\": \"cc1b2c3d4e5f60718293a4b5c6d7e8f9\", \"Hash\": \"0\", \"Wrap\": \"clamp\", \"Mipmaps\": false, \"FixAlphaBorder\": true }");
    AssetDatabase::TextureSettings read;
    CHECK_MSG(AssetDatabase::ReadTextureSettings(good, read), "a .meta with an identity reads");
    CHECK_MSG(read.filter == AssetDatabase::TextureFilter::Linear && read.wrap == AssetDatabase::TextureWrap::Clamp && !read.mipmaps && read.fixAlphaBorder,
              "every setting as it was written, the one it did not mention as the default");
}

// The panel's model: what a click on a texture opens, and what Apply does and refuses. No window; the ImGui layer is the one test below.
static void testTheImportPanelOpensWhatItCanEdit() {
    const fs::path root = freshRoot();
    TextureImportPanel panel;
    std::string error;
    CHECK_MSG(!panel.IsOpen(), "a panel nobody opened is closed");

    CHECK_MSG(!panel.Open((root / "textures/model.obj").generic_string(), error) && error.find("not a texture") != std::string::npos,
              "a file that is not a texture is refused, and the sentence says why: " + error);
    CHECK_MSG(!panel.IsOpen(), "and nothing opened");
    error.clear();
    CHECK_MSG(!panel.Open((root / "textures/missing.png").generic_string(), error) && error.find("no file") != std::string::npos,
              "a texture that is not there is refused, and the sentence says so: " + error);
    CHECK_MSG(!panel.IsOpen(), "and nothing opened");

    const fs::path file = root / "textures/hero.png";
    write(file, "pixels");
    write(root / "textures/hero.png.meta",
          "{ \"Guid\": \"dd1b2c3d4e5f60718293a4b5c6d7e8f9\", \"Hash\": \"0\", \"Filter\": \"nearest\", \"Wrap\": \"clamp\" }");
    error.clear();
    CHECK_MSG(panel.Open(file.generic_string(), error), "a texture with a .meta opens: " + error);
    CHECK_MSG(panel.IsOpen() && panel.Path() == file.generic_string(), "the panel names it");
    CHECK_MSG(panel.Imported(), "it has an identity, so it can be edited");
    CHECK_MSG(panel.Edited().filter == AssetDatabase::TextureFilter::Nearest && panel.Edited().wrap == AssetDatabase::TextureWrap::Clamp && panel.Edited().mipmaps,
              "the controls start as the file says");
    CHECK_MSG(panel.Saved() == panel.Edited() && !panel.Dirty(), "and nothing is waiting to be applied");

    // A leading "./" is the same file as the others and one string of it: the database's own spelling.
    TextureImportPanel other;
    CHECK_MSG(other.Open("./" + file.generic_string(), error), "a path with a leading ./ opens: " + error);
    CHECK_MSG(other.Path() == AssetDatabase::NormalisePath("./" + file.generic_string()) && other.Imported(), "and is held in the database's one spelling");

    // Not imported yet: opens, shows the defaults, and is not editable until there is an identity.
    write(root / "textures/fresh.png", "pixels");
    TextureImportPanel fresh;
    CHECK_MSG(fresh.Open((root / "textures/fresh.png").generic_string(), error), "a texture with no .meta opens too: " + error);
    CHECK_MSG(!fresh.Imported() && fresh.Saved() == AssetDatabase::TextureSettings{} && fresh.Edited() == fresh.Saved(), "as not imported, with the defaults an upload asks for");
}

static void testTheImportPanelAppliesRevertsAndRefusesWithASentence() {
    const fs::path root = freshRoot();
    const std::string guid = "ee1b2c3d4e5f60718293a4b5c6d7e8f9";
    const std::string asset = write(root / "textures/sheet.png", "pixels");
    writeMeta(root / "textures/sheet.png.meta", guid, "00000000000000bb", "");

    std::vector<std::string> reloaded;
    TextureImportPanel panel;
    panel.SetReloadHook([&](const std::string& path) { reloaded.push_back(path); });
    std::string error;
    CHECK(panel.Open(asset, error));
    bool failed = true;

    CHECK_MSG(panel.Apply(failed).find("Nothing to apply") != std::string::npos && !failed, "applying what is already there is not a failure, and says so");
    CHECK_MSG(reloaded.empty(), "and reloads nothing");

    panel.UsePixelArtPreset();
    CHECK_MSG(panel.Edited() == AssetDatabase::PixelArtPreset() && panel.Dirty(), "the preset sets the controls and is waiting to be applied");
    CHECK_MSG(AssetDatabase::TextureSettingsForAsset(asset) == AssetDatabase::TextureSettings{}, "and has written nothing");
    panel.Revert();
    CHECK_MSG(!panel.Dirty() && panel.Edited() == panel.Saved(), "revert goes back to what the file holds");

    panel.UsePixelArtPreset();
    const std::string said = panel.Apply(failed);
    CHECK_MSG(!failed && said.find("Applied to " + asset) != std::string::npos, "apply says it applied: " + said);
    CHECK_MSG(said.find("read again") != std::string::npos && said.find("next time") == std::string::npos, "and, with a hook, that the texture is read again and not that it waits: " + said);
    CHECK_MSG(AssetDatabase::TextureSettingsForAsset(asset) == AssetDatabase::PixelArtPreset(), "the file holds the preset");
    CHECK_MSG(readAll(root / "textures/sheet.png.meta").find(guidLine(guid)) != std::string::npos, "with the identity it had");
    CHECK_MSG(reloaded.size() == 1 && reloaded[0] == asset, "the texture was handed to the reload hook once, by its path");
    CHECK_MSG(!panel.Dirty() && panel.Saved() == AssetDatabase::PixelArtPreset(), "and nothing is waiting any more");

    // Without a hook the file is written and the sentence says when it takes hold.
    TextureImportPanel hookless;
    CHECK(hookless.Open(asset, error));
    hookless.Edited().wrap = AssetDatabase::TextureWrap::Repeat;
    const std::string quiet = hookless.Apply(failed);
    CHECK_MSG(!failed && quiet.find("next time") != std::string::npos && quiet.find("read again") == std::string::npos, "with no hook it says the settings wait for the next load: " + quiet);
    CHECK_MSG(AssetDatabase::TextureSettingsForAsset(asset).wrap == AssetDatabase::TextureWrap::Repeat, "and the file was written all the same");

    // A .meta that went away under the panel: a failure, naming it, with nothing reloaded and the panel still dirty.
    fs::remove(root / "textures/sheet.png.meta");
    hookless.Edited().mipmaps = true;   // the preset (and so the file) has one level
    const size_t before = reloaded.size();
    const std::string lost = hookless.Apply(failed);
    CHECK_MSG(failed && lost.find("Could not write the .meta of " + asset) != std::string::npos, "a write that fails says so, by name: " + lost);
    CHECK_MSG(hookless.Dirty() && reloaded.size() == before, "the work is kept and nothing was reloaded");
    CHECK_MSG(!exists((root / "textures/sheet.png.meta").string()), "and no .meta was made up");

    // Never imported: Apply is refused and says what makes it possible, and writes nothing.
    write(root / "textures/never.png", "pixels");
    TextureImportPanel never;
    never.SetReloadHook([&](const std::string& path) { reloaded.push_back(path); });
    CHECK(never.Open((root / "textures/never.png").generic_string(), error));
    never.UsePixelArtPreset();
    const std::string refused = never.Apply(failed);
    CHECK_MSG(failed && refused.find("no .meta yet") != std::string::npos && refused.find("Import") != std::string::npos, "a texture that was never imported is told how to get a .meta: " + refused);
    CHECK_MSG(!exists((root / "textures/never.png.meta").string()) && reloaded.size() == before, "and nothing was written or reloaded");

    TextureImportPanel closed;
    CHECK_MSG(closed.Apply(failed).find("No texture is open") != std::string::npos && failed, "a panel with nothing open refuses");
}

static void testTheImportPanelKeepsUnappliedEditsWhenAnotherTextureIsClicked() {
    // Clicking another texture in the Content Browser opened it with Open, which replaced the working copy: the first texture's unapplied edits were dropped without a word.
    // Edits are now kept per texture until they are applied or reverted, so that a click elsewhere and a click back find them where they were.
    const fs::path root = freshRoot();
    const std::string guidA = "0a1b2c3d4e5f60718293a4b5c6d7e8f9";
    const std::string guidB = "0b1b2c3d4e5f60718293a4b5c6d7e8f9";
    const std::string a = write(root / "textures/a.png", "pixels");
    const std::string b = write(root / "textures/b.png", "pixels");
    writeMeta(root / "textures/a.png.meta", guidA, "00000000000000a1", "");
    writeMeta(root / "textures/b.png.meta", guidB, "00000000000000b1", "");

    TextureImportPanel panel;
    std::string error;
    bool failed = true;
    CHECK(panel.Open(a, error));
    panel.UsePixelArtPreset();
    CHECK_MSG(panel.Dirty(), "an edit is waiting on a");

    CHECK(panel.Open(b, error));
    CHECK_MSG(panel.Path() == b && !panel.Dirty() && panel.Edited() == AssetDatabase::TextureSettings{}, "another texture opens as the file holds it, not with a's edits on it");
    panel.Edited().wrap = AssetDatabase::TextureWrap::Clamp;

    CHECK(panel.Open(a, error));
    CHECK_MSG(panel.Dirty() && panel.Edited() == AssetDatabase::PixelArtPreset(), "going back to a finds its edits, kept");
    CHECK_MSG(panel.Saved() == AssetDatabase::TextureSettings{}, "beside what its file still holds");

    CHECK(panel.Open(b, error));
    CHECK_MSG(panel.Dirty() && panel.Edited().wrap == AssetDatabase::TextureWrap::Clamp, "and b's are kept the same way");
    panel.Apply(failed);
    CHECK_MSG(!failed && AssetDatabase::TextureSettingsForAsset(b).wrap == AssetDatabase::TextureWrap::Clamp, "applying b writes b");
    CHECK_MSG(AssetDatabase::TextureSettingsForAsset(a) == AssetDatabase::TextureSettings{}, "and not a, whose edits were only kept");

    CHECK(panel.Open(a, error));
    CHECK_MSG(panel.Dirty() && panel.Edited() == AssetDatabase::PixelArtPreset(), "an apply of b leaves a's edits where they were");
    panel.Revert();
    CHECK(panel.Open(b, error));
    CHECK(panel.Open(a, error));
    CHECK_MSG(!panel.Dirty(), "a reverted edit is not kept: it does not come back");
    CHECK(panel.Open(b, error));
    CHECK_MSG(!panel.Dirty() && panel.Saved().wrap == AssetDatabase::TextureWrap::Clamp, "and an applied one is not kept either: b is as its file says");

    // A click on the texture that is already open is not a discard (the Revert button is), and neither is closing the window.
    CHECK(panel.Open(a, error));
    panel.UsePixelArtPreset();
    CHECK(panel.Open(a, error));
    CHECK_MSG(panel.Dirty() && panel.Edited() == AssetDatabase::PixelArtPreset(), "a click on the open texture keeps the edits");
    panel.Close();
    CHECK(panel.Open(a, error));
    CHECK_MSG(panel.Dirty() && panel.Edited() == AssetDatabase::PixelArtPreset(), "and so does closing the window and opening it again");

    // The file changed under the kept edits: the file's settings are what is Saved, the edits are still the person's, and edits that now equal the file are not edits.
    CHECK(panel.Open(b, error));
    CHECK(AssetDatabase::SetTextureSettings(a, AssetDatabase::PixelArtPreset()));
    CHECK(panel.Open(a, error));
    CHECK_MSG(!panel.Dirty() && panel.Saved() == AssetDatabase::PixelArtPreset(), "edits that the file has since caught up with are not waiting to be applied");

    // A texture that was CLEAN when it was left is not kept at all: its file changing while it was away is the file's news, not edits of the person's.
    CHECK(panel.Open(b, error));
    CHECK(AssetDatabase::SetTextureSettings(a, AssetDatabase::TextureSettings{}));
    CHECK(panel.Open(a, error));
    CHECK_MSG(!panel.Dirty() && panel.Saved() == AssetDatabase::TextureSettings{} && panel.Edited() == panel.Saved(),
              "a texture left clean opens as its file says now, and not as it said when it was left");
}

namespace {
struct HeadlessImGui {
    HeadlessImGui() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 720.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
    }
    ~HeadlessImGui() { ImGui::DestroyContext(); }
    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;
};

int drawnVertices() {
    int total = 0;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int n = 0; n < data->CmdListsCount; ++n) total += data->CmdLists[n]->VtxBuffer.Size;
    return total;
}
}

static void testTheImportPanelDrawsAndSaysNothingUntilSomethingHappens() {
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures/drawn.png", "pixels");
    writeMeta(root / "textures/drawn.png.meta", "ff1b2c3d4e5f60718293a4b5c6d7e8f9", "0000000000000001", "");

    HeadlessImGui imgui;
    bool failed = true;
    TextureImportPanel panel;
    ImGui::NewFrame();
    CHECK_MSG(panel.OnImGuiRender(failed).empty() && !failed, "a closed panel says nothing");
    ImGui::Render();
    CHECK_MSG(drawnVertices() == 0, "and draws nothing");

    std::string error;
    CHECK(panel.Open(asset, error));
    for (int frame = 0; frame < 3; ++frame) {
        ImGui::NewFrame();
        const std::string said = panel.OnImGuiRender(failed);
        ImGui::Render();
        CHECK_MSG(said.empty() && !failed, "an idle frame says nothing: " + said);
        CHECK_MSG(drawnVertices() > 100, "an open panel draws its controls: " + std::to_string(drawnVertices()));
    }
    panel.UsePixelArtPreset();
    ImGui::NewFrame();
    panel.OnImGuiRender(failed);
    ImGui::Render();
    const int dirty = drawnVertices();
    panel.Revert();
    ImGui::NewFrame();
    panel.OnImGuiRender(failed);
    ImGui::Render();
    CHECK_MSG(dirty != drawnVertices(), "a panel with work waiting draws differently from one without: " + std::to_string(dirty) + " against " + std::to_string(drawnVertices()));
    CHECK_MSG(panel.IsOpen(), "and stays open");
}

// ---- X4, step 2: the database under threads ------------------------------------------------------------------------------------

namespace {

int warningsAbout(const std::string& needle) {
    int count = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.level == Log::Level::Warning && entry.category == "AssetDatabase" && entry.message.find(needle) != std::string::npos) ++count;
    }
    return count;
}

} // namespace

static void testALoadContextKeepsTheCountsOfItsThreadAndLeavesTheSharedOnesAlone() {
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures" / "floor.png", "pixels");
    AssetDatabase database;
    database.Import(root.generic_string());
    const std::string guid = database.GuidForPath(asset);
    CHECK_EQ(guid.size(), size_t{32});

    // The main thread's own load, counted into the shared numbers as it always was.
    database.ResetStats();
    CHECK(database.Resolve("", asset) == asset);
    CHECK_EQ(database.stats().byPath, size_t{1});

    AssetDatabase::Stats seen;
    AssetDatabase::Stats seenByContext;
    std::thread worker([&] {
        AssetDatabase::ScopedLoadContext context;
        database.ResetStats();   // the CONTEXT's counts: the shared ones are not touched
        database.Resolve(guid, asset);
        database.Resolve(guid, asset);
        database.Resolve("ffffffffffffffffffffffffffffffff", asset);
        database.Resolve("", asset);
        seen = database.stats();
        seenByContext = context.stats();
    });
    worker.join();

    CHECK_MSG(seen.byGuid == 2 && seen.unresolved == 1 && seen.byPath == 1, "the worker read the counts of its own load");
    CHECK_MSG(seenByContext.byGuid == 2 && seenByContext.unresolved == 1 && seenByContext.byPath == 1, "which are what its context holds");
    const AssetDatabase::Stats shared = database.stats();
    CHECK_MSG(shared.byPath == 1 && shared.byGuid == 0 && shared.unresolved == 0,
              "and the main thread's numbers are what they were: a worker's load never reset or added to them");
}

static void testContextsNestAndTheOuterOneComesBack() {
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures" / "floor.png", "pixels");
    AssetDatabase database;
    database.Import(root.generic_string());
    database.ResetStats();
    {
        AssetDatabase::ScopedLoadContext outer;
        database.Resolve("", asset);
        {
            AssetDatabase::ScopedLoadContext inner;
            database.Resolve("", asset);
            database.Resolve("", asset);
            CHECK_EQ(database.stats().byPath, size_t{2});
            CHECK_EQ(inner.stats().byPath, size_t{2});
        }
        CHECK_MSG(database.stats().byPath == 1, "the outer context is bound again once the inner one is gone, with its own count");
        database.Resolve("", asset);
        CHECK_EQ(outer.stats().byPath, size_t{2});
        database.ResetStats();
        CHECK_MSG(outer.stats().byPath == 0, "a reset on the thread resets the bound context");
    }
    CHECK_MSG(database.stats().byPath == 0, "and with none bound the shared counts are read, and none of the above reached them");
}

static void testAQuietContextSaysNothingAboutWhatItCouldNotResolve() {
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures" / "floor.png", "pixels");
    AssetDatabase database;
    database.Import(root.generic_string());
    Log::Clear();
    {
        AssetDatabase::ScopedLoadContext quiet(true);
        database.Resolve("00000000000000000000000000000001", asset);
        database.ReportUnresolved();
        CHECK_MSG(quiet.quiet() && quiet.stats().unresolved == 1, "the quiet context counted the one that did not resolve");
    }
    CHECK_MSG(warningsAbout("carry an identity no asset answers to") == 0, "and said nothing about it: a trial load's warning belongs to the load that is real");
    {
        AssetDatabase::ScopedLoadContext loud;
        database.Resolve("00000000000000000000000000000002", asset);
        database.ReportUnresolved();
    }
    CHECK_MSG(warningsAbout("1 reference(s) carry an identity no asset answers to - the first was 00000000000000000000000000000002") == 1,
              "a context that is not quiet says it once, naming ITS first, not another thread's");
    database.ResetStats();
    database.Resolve("00000000000000000000000000000003", asset);
    database.ReportUnresolved();
    CHECK_MSG(warningsAbout("the first was 00000000000000000000000000000003") == 1, "and with no context the shared counts say it as they always did");
}

static void testTheCopyingPathForGuidAnswersByValue() {
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures" / "floor.png", "pixels");
    AssetDatabase database;
    database.Import(root.generic_string());
    const std::string guid = database.GuidForPath(asset);
    std::string path = "untouched";
    CHECK_MSG(database.PathForGuid(guid, path) && path == asset, "a known identity gives its path by value");
    CHECK_MSG(!database.PathForGuid("ffffffffffffffffffffffffffffffff", path) && path == asset, "an unknown one is false and leaves the string as it was");
    const std::string* pointer = database.PathForGuid(guid);
    CHECK_MSG(pointer != nullptr && *pointer == asset, "the pointer form still answers, for the thread that owns the database");
}

static void testResolvingOnWorkersWhileTheDatabaseIsScannedAgainNeverSeesHalfOfIt() {
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures" / "floor.png", "pixels");
    const std::string other = write(root / "textures" / "wall.png", "other pixels");
    AssetDatabase database;
    database.Import(root.generic_string());
    const std::string guid = database.GuidForPath(asset);
    const std::string otherGuid = database.GuidForPath(other);
    CHECK_MSG(!guid.empty() && !otherGuid.empty() && guid != otherGuid, "two identities to resolve");

    std::atomic<bool> stop{false};
    std::atomic<long> wrong{0};
    std::atomic<long> looked{0};
    std::vector<std::thread> readers;
    for (int i = 0; i < 3; ++i) {
        readers.emplace_back([&, i] {
            AssetDatabase::ScopedLoadContext context(true);
            while (!stop.load()) {
                // A scan replaces both maps in one step under the lock, so an identity that is on disk is never missing from them.
                if (database.GuidForPath(i % 2 ? asset : other) != (i % 2 ? guid : otherGuid)) wrong.fetch_add(1);
                std::string path;
                if (!database.PathForGuid(i % 2 ? guid : otherGuid, path) || path != (i % 2 ? asset : other)) wrong.fetch_add(1);
                if (database.Resolve(i % 2 ? guid : otherGuid, "fallback") != (i % 2 ? asset : other)) wrong.fetch_add(1);
                looked.fetch_add(1);
            }
            // Each reader's own counts: exactly one resolution per look, all by identity, none unresolved.
            const AssetDatabase::Stats mine = context.stats();
            if (mine.unresolved != 0 || mine.byPath != 0) wrong.fetch_add(1);
        });
    }
    // At least forty scans, and then as many more as it takes for the readers to have looked a few hundred times (a busy machine
    // can start a thread after forty scans are over, and a run in which the readers did not run says nothing); bounded, so a reader
    // that never ran fails the check below and does not hang the suite.
    for (int round = 0; round < 40 || (looked.load() < 300 && round < 200000); ++round) {
        database.Scan(root.generic_string());
        if (round % 8 == 0) database.Import(root.generic_string());
    }
    stop.store(true);
    for (std::thread& reader : readers) reader.join();
    CHECK_MSG(looked.load() > 0, "the readers ran");
    CHECK_MSG(wrong.load() == 0, "no reader saw a missing identity, a wrong path or a count that was not its own (" + std::to_string(wrong.load()) + " of " + std::to_string(looked.load()) + " looks)");
}

static void testTwoWorkersCountingAtOnceEachGetTheirOwnNumbers() {
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures" / "floor.png", "pixels");
    AssetDatabase database;
    database.Import(root.generic_string());
    const std::string guid = database.GuidForPath(asset);
    AssetDatabase::Stats a;
    AssetDatabase::Stats b;
    std::thread first([&] {
        AssetDatabase::ScopedLoadContext context;
        for (int i = 0; i < 5000; ++i) database.Resolve(guid, asset);
        a = context.stats();
    });
    std::thread second([&] {
        AssetDatabase::ScopedLoadContext context;
        for (int i = 0; i < 3000; ++i) database.Resolve("", asset);
        b = context.stats();
    });
    first.join();
    second.join();
    CHECK_MSG(a.byGuid == 5000 && a.byPath == 0 && b.byPath == 3000 && b.byGuid == 0, "two loads at once each counted their own references and none of the other's");
}

// REVIEW PASS (X4), found by the mutants that took the lock out of stats() and of size(): the two are read from the main thread (the statistics panel, a loading bar) while workers resolve
// and a scan replaces the maps, and a plain run cannot tell a read under the lock from one without it, because a torn read of a counter is rare and never a failure by itself. Only
// ThreadSanitizer sees the race, so this case is for `tools/check.sh tsan` (the suite is on its list) and is a consistency check everywhere else: size() is never half of a scan's answer.
static void testTheSharedCountsAndTheSizeAreReadUnderTheLockWhileOthersCountAndScan() {
    const fs::path root = freshRoot();
    const std::string asset = write(root / "textures" / "floor.png", "pixels");
    const std::string other = write(root / "textures" / "wall.png", "other pixels");
    AssetDatabase database;
    database.Import(root.generic_string());
    const std::string guid = database.GuidForPath(asset);
    CHECK_MSG(!guid.empty() && database.size() == 2, "set up: two assets known");

    std::atomic<bool> stop{false};
    std::atomic<long> wrong{0};
    std::atomic<long> looked{0};
    std::vector<std::thread> threads;
    // Two resolvers with NO load context: their counts are the shared ones, which stats() reads under the lock.
    for (int i = 0; i < 2; ++i) {
        threads.emplace_back([&] {
            while (!stop.load()) {
                database.Resolve(guid, asset);
                database.Resolve("", other);
            }
        });
    }
    // The reader: the shared counts and the size, as the statistics panel reads them.
    threads.emplace_back([&] {
        while (!stop.load()) {
            const AssetDatabase::Stats shared = database.stats();
            if (shared.byGuid > 100000000 || shared.byPath > 100000000) wrong.fetch_add(1);
            if (database.size() != 2) wrong.fetch_add(1);   // a scan replaces both maps in one step: never one asset, never none
            looked.fetch_add(1);
        }
    });
    for (int round = 0; round < 40 || (looked.load() < 300 && round < 200000); ++round) {
        database.Scan(root.generic_string());
        if (round % 8 == 0) database.Import(root.generic_string());
    }
    // A scan clears the shared counts, and the last one may have been the last thing that ran: a loaded machine may not have scheduled a resolver since. Give them the moment they need
    // to count again (bounded, so a resolver that never ran is still a failure below) before the case stops them; found at the merge of S20 and X4, where the case failed once under
    // a parallel ctest and passed on every run alone.
    for (int waited = 0; waited < 5000; ++waited) {
        const AssetDatabase::Stats now = database.stats();
        if (now.byGuid > 0 && now.byPath > 0) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    stop.store(true);
    for (std::thread& thread : threads) thread.join();
    CHECK_MSG(looked.load() > 0, "the reader ran");
    CHECK_MSG(wrong.load() == 0, "the reader never saw half of a scan or a count out of its range (" + std::to_string(wrong.load()) + " of " + std::to_string(looked.load()) + " looks)");
    const AssetDatabase::Stats totals = database.stats();
    CHECK_MSG(totals.byGuid > 0 && totals.byPath > 0, "and the resolvers' counts landed in the shared ones");
}

void runTests() {
    const ::test::OwnTempFolder ownTemp("assetdatabase");
    testWhatCountsAsAnAsset();
    testPathsHaveOneSpelling();
    testMintingIsDeterministicAndDependsOnBoth();
    testHashingAFileThatIsNotThere();

    testScanningNeverWritesAnything();
    testScanningAMissingFolderIsNotACrash();

    testImportMintsOnceAndThenLeavesThingsAlone();
    testEditingAFileKeepsItsIdentityAndRefreshesItsHash();

    testARenamedAssetIsFoundAgainByItsContents();
    testAnOpenSceneFollowsARename();
    testRepointingMatchesTheWholePathNotJustTheName();
    testAdoptionHappensBeforeMinting();
    testARenamedAndEditedAssetIsALimitationNotABug();

    testResolutionSaysWhichRouteItTook();
    testAnEmptyReferenceStaysEmpty();
    testACorruptSidecarIsIgnoredRatherThanTrusted();
    testTheHashSurvivesJsonsDoubles();

    std::error_code ec;
    fs::remove_all(scratchRoot(), ec);

    testATextureWithNoMetaIsFilteredLinearly();
    testAMetaThatSaysNothingStillMeansLinear();
    testAMetaCanAskForNearest();
    testAReimportKeepsTheFilterSomebodyChose();
    testImportingAPlainTextureWritesNoFilterKey();
    testAFilterFromTheFutureIsNotAnError();
    testTheTwoSpellingsAgreeWithEachOther();

    testNoImportKeysMeansTodaysUpload();
    testAMetaCanAskForEachImportSetting();
    testAReimportKeepsEveryImportSetting();
    testImportingWritesNoImportKeysItWasNotGiven();
    testAnImportSettingThisBuildCannotReadIsTheDefault();

    // S13.
    testRepointAlsoMovesUiImagePaths();
    testAUiImageFileIsLoadedAsItsMetaAsks();
    testAUiImageAsksForAMipChainOnlyByName();
    testAStatedMipmapsKeySurvivesTheWriter();

    // S14.
    testRepointAlsoMovesWidgetImagePaths();

    // S15.
    testTheSetterKeepsTheIdentityAndWritesWhatItWasGiven();
    testTheSetterRoundTripsEverySetting();
    testTheDefaultsAreWrittenAsNoKeysAtAll();
    testTheSetterWritesNothingWhenNothingChanged();
    testTheSetterWritesInPlaceWhereNoTemporaryCanBeMade();
    testTheSetterReplacesTheFileAndLeavesNoTemporary();
    testTheSetterRefusesWhatItCannotRewriteSafely();
    testTheSetterDropsAKeyThisBuildCannotReadAsImportDoes();
    testTheSetterSurvivesAnImportAndAnEditOfTheTexture();
    testThePixelArtPresetIsNearestClampedOneLevel();
    testWhatCountsAsATexturePath();
    testTheReaderSaysWhetherThereIsAnIdentityToEdit();
    testTheImportPanelOpensWhatItCanEdit();
    testTheImportPanelAppliesRevertsAndRefusesWithASentence();
    testTheImportPanelKeepsUnappliedEditsWhenAnotherTextureIsClicked();
    testTheImportPanelDrawsAndSaysNothingUntilSomethingHappens();

    // X4, step 2: the database under threads.
    testALoadContextKeepsTheCountsOfItsThreadAndLeavesTheSharedOnesAlone();
    testContextsNestAndTheOuterOneComesBack();
    testAQuietContextSaysNothingAboutWhatItCouldNotResolve();
    testTheCopyingPathForGuidAnswersByValue();
    testResolvingOnWorkersWhileTheDatabaseIsScannedAgainNeverSeesHalfOfIt();
    testTwoWorkersCountingAtOnceEachGetTheirOwnNumbers();
    testTheSharedCountsAndTheSizeAreReadUnderTheLockWhileOthersCountAndScan();

    // HU12's review.
    testARenamedSurfaceTableIsFoundAndTheWeaponFollowsIt();
}

} // namespace

// The floor is the count (GCC 13.3 and Clang 18.1.3 agree, Linux x64): a floor far under what a suite makes lets a block of cases fall out of runTests() and stay green. Raised in step with the cases, never lowered.
// X4, step 2: six cases of the database under threads (a load context that keeps its thread's counts, nesting, a quiet context, the copying PathForGuid, readers against rescans, two loads at once)
// make it 361 (GCC 13.3, Release, Linux x64; nothing in them depends on the machine); the review pass's case of the shared counts and the size read while workers count and a scan runs
// (for `tools/check.sh tsan`, where it kills the two lock mutants) makes it 365, in Release and under ThreadSanitizer alike.
// HU12's review: a surface table is a tracked asset and a weapon follows its rename, six checks: 389.
TEST_MAIN("test_assetdatabase", 389)
