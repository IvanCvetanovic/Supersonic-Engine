// A game's content read out of a pack (HU12, card docs/planning/2026-11-27-plan/cards/HU12.md). Every loader of the engine is asked for the same logical paths three
// times: from loose files in a folder, from an EMPTY folder with nothing mounted (the control: it must NOT answer the same, or the question proves nothing), and
// from that empty folder with the pack mounted, which must answer exactly as the loose files did. The loose files are copies of the repository's own assets and
// fixtures (the suite's working directory is the repository root) and a few files written here for the formats the repository has no file of.
//
// Without a device the pipeline and bloom shader readers cannot be reached: tools/verify-package.sh runs a packed game that has nothing but its pack to read them from. Its
// scene has no surface shader, so that reader (renderer/SurfaceShaders.cpp) is asked here with a stand-in for the pipeline build.
#include "TestHarness.hpp"

#include "AudioFixtures.hpp"
#include "Mp3Fixtures.hpp"

#include "platform/ExecutablePath.hpp"
#include "core/AnimationGraph.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/AssetDatabase.hpp"
#include "core/AssetIO.hpp"
#include "core/AssetPrefetch.hpp"
#include "core/AudioClip.hpp"
#include "core/AudioEngine.hpp"
#include "core/BitmapFont.hpp"
#include "core/Captions.hpp"
#include "core/Components.hpp"
#include "core/DataAsset.hpp"
#include "core/DataAssetRegistry.hpp"
#include "core/EnvironmentMap.hpp"
#include "core/GltfLoader.hpp"
#include "core/HeightmapImage.hpp"
#include "core/InputMap.hpp"
#include "core/MaterialLibrary.hpp"
#include "core/ModelLoader.hpp"
#include "core/PackFile.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/RagdollSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SoundCue.hpp"
#include "core/StringTable.hpp"
#include "core/SurfaceTable.hpp"
#include "core/TurnSession.hpp"
#include "core/UIFonts.hpp"
#include "core/UIImageFiles.hpp"
#include "renderer/SurfaceShaders.hpp"

#include <entt/entt.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace Supersonic;

namespace {

// A data type of the suite's own, so that the data asset it reads is one the engine knows.
struct PackedUnit {
    int health{1};
};

fs::path g_repo;

void write(const fs::path& path, const std::string& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

void copy(const std::string& from, const fs::path& loose, const std::string& to) {
    fs::create_directories((loose / to).parent_path());
    fs::copy_file(g_repo / from, loose / to, fs::copy_options::overwrite_existing);
}

template <size_t N>
void writeArray(const fs::path& path, const uint8_t (&bytes)[N]) {
    write(path, std::string(reinterpret_cast<const char*>(bytes), N));
}

std::string digestOf(const void* data, size_t size) {
    // FNV-1a: a short stable word for a long buffer.
    uint64_t hash = 1469598103934665603ull;
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return std::to_string(size) + ":" + std::to_string(hash);
}

class CurrentDir {
public:
    explicit CurrentDir(const fs::path& to) : m_old(fs::current_path()) { fs::current_path(to); }
    ~CurrentDir() {
        std::error_code ec;
        fs::current_path(m_old, ec);
    }

private:
    fs::path m_old;
};

// A folder of this run's own, removed at the end.
struct Scratch {
    fs::path path;
    explicit Scratch(const std::string& name) {
        path = fs::temp_directory_path() / (name + "_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(path);
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

struct Probe {
    std::string name;
    std::function<std::string()> read;   // "" or something else than the loose answer when the files are not there
};

// ---- The loose tree -------------------------------------------------------

void buildTree(const fs::path& loose) {
    copy("assets/scenes/MainScene.scene", loose, "assets/scenes/level.scene");
    copy("assets/models/bender.gltf", loose, "assets/models/bender.gltf");
    copy("assets/models/bender.bin", loose, "assets/models/bender.bin");
    copy("assets/models/embedded_textures.glb", loose, "assets/models/embedded_textures.glb");
    copy("tests/fixtures/env_flat.hdr", loose, "assets/env/flat.hdr");
    copy("tests/fixtures/heightmap/ramp16.png", loose, "assets/terrain/ramp16.png");
    copy("tests/fixtures/ui/pixel8.png", loose, "assets/ui/pixel8.png");
    copy("tests/fixtures/ui/pixel8.png.meta", loose, "assets/ui/pixel8.png.meta");
    copy("tests/fixtures/ui/fonts.json", loose, "assets/fonts/fonts.json");
    copy("assets/input/default.inputmap", loose, "assets/input/default.inputmap");
    copy("tests/smoke/animgraph.animgraph", loose, "assets/anim/rig.animgraph");
    copy("assets/audio/weapons/impact_metal.cue", loose, "assets/audio/impact.cue");
    copy("assets/materials/weapons.surfaces", loose, "assets/materials/weapons.surfaces");

    write(loose / "assets/models/bender.gltf.events.json", "{\"events\": [{\"clip\": \"Bend\", \"time\": 0.25, \"name\": \"step\"}]}\n");
    write(loose / "assets/prefabs/thing.prefab",
          "{\"Entities\": [{\"Id\": 1, \"Tag\": \"thing\", \"Transform\": {\"Position\": [1, 2, 3]}}]}\n");
    write(loose / "assets/materials/red.material", "{\"Albedo\": [1, 0, 0], \"Roughness\": 0.25}\n");
    write(loose / "assets/fonts/tiny.fnt",
          "info face=\"tiny\" size=8\ncommon lineHeight=9 base=7 scaleW=64 scaleH=64 pages=1\npage id=0 file=\"tiny.png\"\n"
          "chars count=2\nchar id=65 x=0 y=0 width=6 height=8 xoffset=0 yoffset=0 xadvance=7 page=0\n"
          "char id=66 x=6 y=0 width=6 height=8 xoffset=0 yoffset=0 xadvance=7 page=0\n");
    write(loose / "assets/models/tri.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nvt 0 0\nf 1/1/1 2/1/1 3/1/1\n");
    write(loose / "assets/ragdolls/rag.ragdoll",
          "{\"Version\": 1, \"Bones\": [{\"Joint\": \"hips\", \"Parent\": \"\", \"Shape\": \"Box\", \"Size\": [0.2, 0.25, 0.2], \"Mass\": 9}]}\n");
    write(loose / "assets/captions/lines.captions",
          "{\"Captions\": {\"assets/audio/impact.wav\": [{\"Key\": \"line.one\", \"At\": 0, \"For\": 2}]}}\n");
    write(loose / "assets/data/unit.dataasset", "{\"type\": \"packedunit\", \"fields\": {\"health\": 7}}\n");
    write(loose / "assets/lang/en.json", "{\"language\": \"en\", \"strings\": {\"menu.play\": \"Play\"}}\n");
    write(loose / "assets/lang/de.json", "{\"language\": \"de\", \"strings\": {\"menu.play\": \"Spielen\"}}\n");
    write(loose / "assets/session/level.turns", "turns of a session\n");
    writeArray(loose / "assets/audio/tone.wav", AudioFixtures::kMono16Wav);
    writeArray(loose / "assets/audio/tone.flac", AudioFixtures::kStereo16Flac);
    writeArray(loose / "assets/audio/tone.ogg", AudioFixtures::kLoopOgg);
    writeArray(loose / "assets/audio/tone.mp3", Mp3Fixtures::kStereo44k);
}

// ---- What each loader says ------------------------------------------------

std::string sceneText(entt::registry& registry) { return SceneSerializer::SerializeToString(registry); }

std::vector<Probe> probes() {
    std::vector<Probe> out;
    const auto add = [&out](std::string name, std::function<std::string()> read) { out.push_back({std::move(name), std::move(read)}); };

    add("scene", [] {
        entt::registry registry;
        if (!SceneSerializer::Deserialize(registry, "assets/scenes/level.scene").ok) return std::string();
        return sceneText(registry);
    });
    add("additive scene", [] {
        entt::registry registry;
        if (!SceneSerializer::DeserializeAdditive(registry, "assets/scenes/level.scene", 1).ok) return std::string();
        return sceneText(registry);
    });
    add("prefab", [] {
        PrefabSerializer::ClearCache();
        entt::registry registry;
        const entt::entity made = PrefabSerializer::InstantiatePrefab(registry, "assets/prefabs/thing.prefab");
        PrefabSerializer::ClearCache();
        return made == entt::null ? std::string() : sceneText(registry);
    });
    add("material", [] {
        MaterialLibrary library;
        const uint32_t id = library.Acquire("assets/materials/red.material");
        const MaterialAsset* material = library.Get(id);
        return id == MaterialLibrary::kInvalidMaterial || material == nullptr ? std::string() : MaterialLibrary::Serialize(*material);
    });
    add("bitmap font", [] {
        BitmapFont font;
        std::string error;
        if (!font.Load("assets/fonts/tiny.fnt", error)) return std::string();
        std::string text = std::to_string(font.LineHeight()) + " " + std::to_string(font.Measure("AB").x);
        for (const std::string& page : font.Pages()) text += " " + page;
        return text;
    });
    add("obj", [] {
        MeshData mesh;
        if (!ModelLoader::LoadOBJ("assets/models/tri.obj", mesh)) return std::string();
        return digestOf(mesh.vertices.data(), mesh.vertices.size() * sizeof(mesh.vertices[0])) + " " +
               std::to_string(mesh.indices.size());
    });
    add("gltf with a buffer beside it", [] {
        const GltfLoader::Scene scene = GltfLoader::Load("assets/models/bender.gltf");
        if (!scene.ok) return std::string();
        std::string text = std::to_string(scene.submeshes.size()) + " " + std::to_string(scene.skeletons.size());
        for (const auto& submesh : scene.submeshes) {
            text += " " + digestOf(submesh.mesh.vertices.data(), submesh.mesh.vertices.size() * sizeof(submesh.mesh.vertices[0]));
        }
        for (const AnimationClip& clip : scene.clips) text += " " + clip.name;
        return text;
    });
    add("a rig and its events sidecar", [] {
        AnimationLibrary library;
        const uint32_t id = library.Acquire("assets/models/bender.gltf");
        const std::vector<AnimationClip>* clips = library.GetClips(id);
        if (clips == nullptr) return std::string();
        std::string text;
        for (const AnimationClip& clip : *clips) text += clip.name + "/" + std::to_string(clip.events.size()) + " ";
        return text;
    });
    add("glb with its pictures inside", [] {
        const GltfLoader::Scene scene = GltfLoader::Load("assets/models/embedded_textures.glb");
        if (!scene.ok) return std::string();
        std::string text = std::to_string(scene.submeshes.size());
        for (const auto& submesh : scene.submeshes) {
            for (const std::string& path : {submesh.material.albedoTexturePath, submesh.material.normalTexturePath}) {
                if (path.empty()) continue;
                std::vector<std::uint8_t> bytes;
                std::string error;
                text += " " + path + " " + (AssetIO::Read(path, bytes, error) ? digestOf(bytes.data(), bytes.size()) : "unreadable");
            }
        }
        return text;
    });
    add("picture and its .meta", [] {
        UIImageFiles::Decoded image;
        if (!UIImageFiles::Load("assets/ui/pixel8.png", image)) return std::string();
        return std::to_string(image.width) + "x" + std::to_string(image.height) + (image.nearest ? " nearest " : " linear ") +
               digestOf(image.rgba.data(), image.rgba.size());
    });
    add("texture settings", [] {
        const auto settings = AssetDatabase::TextureSettingsForAsset("assets/ui/pixel8.png");
        return std::string(AssetDatabase::NameOfFilter(settings.filter)) + " " + AssetDatabase::NameOfWrap(settings.wrap);
    });
    add("asset database scan", [] {
        AssetDatabase database;
        const AssetDatabase::ScanResult result = database.Scan("assets");
        return std::to_string(result.identified) + " " + std::to_string(result.unidentified) + " " + std::to_string(result.orphaned);
    });
    for (const char* name : {"tone.wav", "tone.flac", "tone.ogg", "tone.mp3"}) {
        add(std::string("audio clip ") + name, [name] {
            AudioClip clip;
            std::string error;
            if (!AudioClip::Load(std::string("assets/audio/") + name, clip, error)) return std::string();
            return std::to_string(clip.channels) + " " + std::to_string(clip.sampleRate) + " " + digestOf(clip.pcm.data(), clip.pcm.size());
        });
    }
    add("audio stream", [] {
        AudioEngineOptions options;
        options.headless = true;
        AudioEngine engine(options);
        AudioPlayParams params;
        params.stream = true;
        AudioPlayStatus status{};
        const auto voice = engine.Play("assets/audio/tone.ogg", params, &status);
        if (voice == AudioEngine::kInvalidVoice) return std::string();
        std::vector<float> samples(2 * 4096, 0.0f);
        engine.PumpHeadless(4096, samples.data());
        // A stream holds no whole clip: the file that could not be streamed and was read whole instead is a different answer.
        return std::string(engine.HasClip("assets/audio/tone.ogg") ? "whole " : "streamed ") +
               digestOf(samples.data(), samples.size() * sizeof(float));
    });
    add("heightmap", [] {
        HeightmapImage image;
        std::string error;
        if (!Heightmap::Load("assets/terrain/ramp16.png", 0, 0, image, error)) return std::string();
        return std::to_string(image.contentHash);
    });
    add("hdr", [] {
        std::vector<glm::vec3> pixels;
        uint32_t width = 0, height = 0;
        std::string error;
        if (!EnvironmentMap::LoadRadiance("assets/env/flat.hdr", pixels, width, height, error)) return std::string();
        return std::to_string(width) + "x" + std::to_string(height) + " " + digestOf(pixels.data(), pixels.size() * sizeof(glm::vec3));
    });
    add("animation graph", [] {
        AnimationGraphLibrary library;
        const AnimationGraph* graph = library.Acquire("assets/anim/rig.animgraph");
        return graph == nullptr ? std::string() : std::to_string(graph->digest());
    });
    add("sound cue", [] {
        SoundCueLibrary library;
        const SoundCue* cue = library.Acquire("assets/audio/impact.cue");
        if (cue == nullptr) return std::string();
        std::string text = std::to_string(cue->id) + " " + std::to_string(cue->volumeMin);
        for (const SoundCueClip& clip : cue->clips) text += " " + clip.path;
        return text;
    });
    add("surface table", [] {
        SurfaceLibrary library;
        library.SetPath("assets/materials/weapons.surfaces");
        const SurfaceEntry* metal = library.Table().Find(1);
        return metal == nullptr ? std::string() : metal->name + " " + metal->impactCue;
    });
    add("ragdoll definition", [] {
        RagdollLibrary library;
        const RagdollDefinition* definition = library.Acquire("assets/ragdolls/rag.ragdoll");
        return definition == nullptr ? std::string() : std::to_string(definition->bones.size()) + " " + definition->bones.front().joint;
    });
    add("captions", [] {
        CaptionTracks tracks;
        std::string error;
        if (!tracks.Load("assets/captions/lines.captions", error)) return std::string();
        const auto* lines = tracks.Find("assets/audio/impact.wav");
        return lines == nullptr ? std::string() : lines->front().key;
    });
    add("data asset", [] {
        DataAssetRegistry assets;
        const DataAsset* unit = assets.Get("assets/data/unit.dataasset");
        return unit == nullptr ? std::string() : unit->type + " " + std::to_string(unit->Get<int>("health", 0));
    });
    add("font table", [] {
        const UIFonts::Table table = UIFonts::ReadTable("assets/fonts/fonts.json");
        if (!table.ok) return std::string();
        std::string text;
        for (const std::string& file : table.Files()) text += file + ";";
        return text;
    });
    add("string tables", [] {
        StringTable table;
        std::string error;
        if (!table.LoadFolder("assets/lang", error)) return std::string();
        std::string text;
        for (const std::string& language : table.Languages()) text += language + "=" + table.Text(language, "menu.play", {}) + ";";
        return text + (StringTable::IsTableFile("assets/lang/en.json") ? "table" : "not a table");
    });
    add("input map", [] {
        InputMap map;
        std::string error;
        if (!InputMap::Load("assets/input/default.inputmap", map, error)) return std::string();
        return InputMap::Serialize(map);
    });
    add("turn session's scene hash", [] {
        const std::optional<uint64_t> hash = HashFile("assets/session/level.turns");
        return hash ? std::to_string(*hash) : std::string();
    });
    return out;
}

void everyLoader() {
    const Scratch temp("supersonic_packed");
    const fs::path loose = temp.path / "loose";
    const fs::path empty = temp.path / "empty";
    fs::create_directories(empty);
    buildTree(loose);

    std::vector<PackInput> inputs;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(loose)) {
        if (!entry.is_regular_file()) continue;
        inputs.push_back({entry.path().lexically_relative(loose).generic_string(), entry.path()});
    }
    const fs::path pack = temp.path / "game.pak";
    std::string error;
    CHECK_MSG(WritePack(inputs, pack, error), "the pack is written: " + error);

    for (const Probe& probe : probes()) {
        std::string fromFolder, fromNothing, fromPack;
        {
            const CurrentDir in(loose);
            fromFolder = probe.read();
        }
        CHECK_MSG(!fromFolder.empty(), probe.name + ": the loose files load, or this probe proves nothing");
        {
            const CurrentDir in(empty);
            fromNothing = probe.read();
        }
        CHECK_MSG(fromNothing != fromFolder, probe.name + ": control: with nothing mounted and no files, the loader does not answer the same");
        {
            const CurrentDir in(empty);
            std::string openError;
            const std::shared_ptr<const PackSource> source = PackSource::OpenFile(pack, openError);
            CHECK_MSG(source != nullptr, probe.name + ": the pack opens: " + openError);
            if (!source) continue;
            const AssetIO::ScopedMount mount(source);
            fromPack = probe.read();
        }
        CHECK_MSG(fromPack == fromFolder,
                  probe.name + ": out of the pack it answers as out of the folder. Folder: " + fromFolder.substr(0, 200) +
                      " | pack: " + fromPack.substr(0, 200));
    }
#if defined(_WIN32)
    {
        // Windows' own decoder cannot open a file inside a pack: LoadMp3System hands a packed one to the engine's.
        const CurrentDir in(empty);
        std::string why;
        const std::shared_ptr<const PackSource> source = PackSource::OpenFile(pack, why);
        CHECK_MSG(source != nullptr, "the pack opens: " + why);
        if (source) {
            const AssetIO::ScopedMount mount(source);
            AudioClip engineClip, systemClip;
            CHECK_MSG(AudioClip::Load("assets/audio/tone.mp3", engineClip, why), why);
            CHECK_MSG(AudioClip::LoadMp3System("assets/audio/tone.mp3", systemClip, why), why);
            CHECK_MSG(!systemClip.pcm.empty() && systemClip.pcm == engineClip.pcm, "LoadMp3System plays a packed MP3 with the engine's decoder");
        }
    }
#endif
}

// A worker's decode out of the pack (X4): the prefetch cache asks the same interface from a job.
void prefetchFromAPack() {
    const Scratch temp("supersonic_packed_prefetch");
    const fs::path loose = temp.path / "loose";
    const fs::path empty = temp.path / "empty";
    fs::create_directories(empty);
    copy("tests/fixtures/ui/pixel8.png", loose, "assets/ui/pixel8.png");
    writeArray(loose / "assets/audio/tone.ogg", AudioFixtures::kLoopOgg);

    std::vector<PackInput> inputs{{"assets/ui/pixel8.png", loose / "assets/ui/pixel8.png"},
                                  {"assets/audio/tone.ogg", loose / "assets/audio/tone.ogg"}};
    const fs::path pack = temp.path / "game.pak";
    std::string error;
    CHECK_MSG(WritePack(inputs, pack, error), "the pack is written: " + error);
    const std::shared_ptr<const PackSource> source = PackSource::OpenFile(pack, error);
    CHECK_MSG(source != nullptr, "the pack opens: " + error);
    if (!source) return;

    const CurrentDir in(empty);
    const AssetIO::ScopedMount mount(source);
    AssetPrefetch& cache = AssetPrefetch::Get();
    cache.ResetForTest();
    cache.SetEnabled(true);
    CHECK(cache.RequestTexture("assets/ui/pixel8.png", true));
    CHECK(cache.RequestClip("assets/audio/tone.ogg"));
    DecodedImage image;
    CHECK_MSG(cache.TakeImage(AssetPrefetch::TextureKey("assets/ui/pixel8.png", true), image), "a worker decoded a picture out of the pack");
    CHECK(image.width == 8 && image.height == 8);
    AudioClip clip;
    CHECK_MSG(cache.TakeClip(AssetPrefetch::ClipKey("assets/audio/tone.ogg"), clip), "a worker decoded a clip out of the pack");
    CHECK(!clip.pcm.empty());
    cache.ResetForTest();
    cache.SetEnabled(false);
}

// A loose model is read the same whether or not something else is mounted: once anything is, the glTF importer goes through the mounts, and it must still read a file no
// mount holds with tinygltf's own file functions, which take its names as UTF-8. The buffer's name in the JSON is UTF-8 and has a letter outside ASCII, so a Windows build
// (where a narrow path is the ANSI code page) fails here without that (queue BK.HU12.06); on Linux both readings are the same bytes.
void looseModelWithSomethingElseMounted() {
    const Scratch temp("supersonic_packed_loose");
    const fs::path loose = temp.path / "loose";
    const fs::path other = temp.path / "other";
    write(other / "unrelated.txt", "nothing the model names");
    std::ifstream source(g_repo / "assets/models/bender.gltf", std::ios::binary);
    std::string json{std::istreambuf_iterator<char>(source), std::istreambuf_iterator<char>()};
    const std::size_t at = json.find("\"bender.bin\"");
    CHECK(at != std::string::npos);
    if (at == std::string::npos) return;
    const std::string name = "b\xc3\xa9nder\xe6\x97\xa5.bin";
    json.replace(at, std::string("\"bender.bin\"").size(), "\"" + name + "\"");
    write(loose / "assets/models/bender.gltf", json);
    copy("assets/models/bender.bin", loose, "assets/models/bender.bin");
    fs::rename(loose / "assets/models/bender.bin", loose / "assets/models" / fs::path(std::u8string(name.begin(), name.end())));

    const auto read = [] {
        const GltfLoader::Scene scene = GltfLoader::Load("assets/models/bender.gltf");
        if (!scene.ok) return "failed: " + scene.error;
        std::string text = std::to_string(scene.submeshes.size());
        for (const auto& submesh : scene.submeshes) {
            text += " " + digestOf(submesh.mesh.vertices.data(), submesh.mesh.vertices.size() * sizeof(submesh.mesh.vertices[0]));
        }
        return text;
    };
    const CurrentDir in(loose);
    const std::string alone = read();
    CHECK_MSG(alone.rfind("failed", 0) != 0, "the loose model loads with nothing mounted: " + alone);
    const AssetIO::ScopedMount mount(std::make_shared<AssetIO::FolderSource>(other));
    const std::string mounted = read();
    CHECK_MSG(mounted == alone, "with an unrelated mount it answers the same: " + mounted);
}

// A game that mounted its own assets (an APK's, or a pack opened in its own main) has no folder holding them. It is not told its first shader will not open, and what it writes
// by a relative path goes beside the program (on Android, to the app's own storage) and not wherever it was started.
void mountedAssetsAnchorTheAssetRoot() {
    const Scratch temp("supersonic_packed_anchor");
    const fs::path elsewhere = temp.path / "elsewhere";
    const fs::path mod = temp.path / "mod";
    fs::create_directories(elsewhere);
    write(mod / "assets/shaders/some.spv", "not a shader");
    const CurrentDir in(elsewhere);
    // THE CONTROL: with nothing mounted and no folder that holds them, nothing is resolved and the directory is kept.
    CHECK(AnchorAssetRoot().source == AssetRootSource::Unresolved);
    CHECK(fs::equivalent(fs::current_path(), elsewhere));
    const AssetIO::ScopedMount mount(std::make_shared<AssetIO::FolderSource>(mod));
    CHECK(AnchorAssetRoot().source != AssetRootSource::Unresolved);
    CHECK_MSG(fs::equivalent(fs::current_path(), ExecutableDirectory()), "relative paths resolve beside the program: " + fs::current_path().string());
}

// A string table with a letter outside ASCII, and one no Western code page has, in its file name, loose and out of a mount (queue BK.HU12.06: only Windows, where a narrow string is the ANSI code page, can
// tell the two ways of naming it apart).
void stringTableNamesOutsideAscii() {
    const Scratch temp("supersonic_packed_lang");
    const fs::path loose = temp.path / "loose";
    const std::string name = "fran\xc3\xa7" "ais\xe6\x97\xa5.json";
    const fs::path relative = fs::path("assets/lang") / fs::path(std::u8string(name.begin(), name.end()));
    write(loose / relative, "{\"language\": \"fr\", \"strings\": {\"menu.play\": \"Jouer\"}}\n");
    fs::create_directories(temp.path / "empty");

    const auto read = [] {
        StringTable table;
        std::string error;
        if (!table.LoadFolder("assets/lang", error)) return "failed: " + error;
        return table.Text("fr", "menu.play", {});
    };
    {
        const CurrentDir in(loose);
        const std::string alone = read();
        CHECK_MSG(alone == "Jouer", alone);
    }
    const CurrentDir in(temp.path / "empty");
    const AssetIO::ScopedMount mount(std::make_shared<AssetIO::FolderSource>(loose));
    const std::string mounted = read();
    CHECK_MSG(mounted == "Jouer", mounted);
}

// The surface-shader reader (HK9) reads its SPIR-V through the mounts too: the bytes are checked and handed to the pipeline build only when they could be read.
void surfaceShaderFromAMount() {
    const Scratch temp("supersonic_packed_surface");
    const fs::path mod = temp.path / "mod";
    const fs::path empty = temp.path / "empty";
    fs::create_directories(empty);
    copy("assets/shaders/shadow_frag.spv", mod, "assets/shaders/surface_probe.spv");
    const CurrentDir in(empty);
    const auto built = [] {
        int asked = 0;
        SurfaceShaders shaders([&asked](const std::string&, const SurfaceVariant&) {
            ++asked;
            return std::unique_ptr<VulkanPipeline>();   // no device: the read and the check are what is asked
        }, true);
        (void)shaders.Resolve("assets/shaders/surface_probe.spv", SurfaceVariant{});
        return asked;
    };
    // THE CONTROL: with nothing mounted there is no file to read, and nothing is built.
    CHECK_EQ(built(), 0);
    const AssetIO::ScopedMount mount(std::make_shared<AssetIO::FolderSource>(mod));
    CHECK_EQ(built(), 1);
}

void runTests() {
    g_repo = fs::current_path();
    CHECK(RegisterDataType<PackedUnit>("packedunit", ComponentFields::Field("health", &PackedUnit::health)));
    CHECK_MSG(fs::is_regular_file(g_repo / "assets/scenes/MainScene.scene"), "the suite runs in the repository root");
    everyLoader();
    prefetchFromAPack();
    looseModelWithSomethingElseMounted();
    stringTableNamesOutsideAscii();
    surfaceShaderFromAMount();
    mountedAssetsAnchorTheAssetRoot();
}

} // namespace

TEST_MAIN("packedassets", 131)
