// The fixture catalogue (tests/fixtures/fixtures.json), checked on the CPU: does each scene contain what its
// entry says it covers?
//
// WHY THIS EXISTS. AllPasses and MainScene have one casting sun, two casting point lights, no environment, no
// spot, no probe, no cut-out and no 2D light, so a picture gate over them says nothing about the shader paths
// the next edits touch. tests/fixtures/ holds eighteen small scenes that do, and tools/fixtures.py renders them and
// compares md5s. A picture is only worth gating if it is a picture OF something: a fixture whose spot light was
// edited to not cast, or whose environment file went missing (the loader then falls back to the analytic
// hemisphere without a word), records a different md5 and still passes every later run. So the claim each
// entry makes - its "covers" tags - is held here against the scene as the serializer loads it, with no device.
//
// THREE KINDS OF CHECK.
//   1. Every entry: the scene loads, the fixtures sit under tests/fixtures/ (not assets/, which a packaged game
//      copies), a fixture has nothing the simulation or the RNG could move (no body, script or emitter: the
//      guarantee that a solver or RNG change cannot move a fixture md5), a primary camera, and a way to switch
//      its feature off (a flip, which the tool's selftest renders and requires to change the picture).
//   2. Every tag an entry claims holds in its scene, and FAILS on the same scene after the feature is taken out
//      of it (a predicate that cannot fail would pass an empty scene).
//   3. The control: AllPasses and MainScene satisfy none of the tags. The day somebody adds a spot light to one
//      of them this fails, until the control and the recorded baselines are brought up to date together.
// And the committed baselines (tests/fixtures/baseline/*.json) must name exactly the entries of the catalogue
// at the frames and window it states, so a catalogue edit with no re-recording is a red suite rather than a
// stale md5 found at the next GPU run.
//
// What is NOT here: the pictures. Those are tools/fixtures.py's, and they need a device.

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/EnvironmentMap.hpp"
#include "core/EnvironmentSettings.hpp"
#include "core/GltfLoader.hpp"
#include "core/Json.hpp"
#include "core/Lod.hpp"
#include "core/RenderSettings.hpp"
#include "core/SceneSerializer.hpp"

#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace Supersonic;

namespace {

constexpr const char* kCatalogue = "tests/fixtures/fixtures.json";
constexpr const char* kBaselineDir = "tests/fixtures/baseline";

struct Entry {
    std::string name;
    std::string scene;
    int frames{0};
    std::string window;
    std::vector<std::string> covers;
    size_t flips{0};
    bool reference{false};
};

std::string readFile(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

bool readJson(const std::string& path, Json::Value& out, std::string& error) {
    if (!fs::exists(path)) {
        error = path + " does not exist";
        return false;
    }
    return Json::Parse(readFile(path), out, error);
}

// The catalogue's entries, references first. An empty result is a failure the caller reports.
std::vector<Entry> loadCatalogue(std::string& error) {
    std::vector<Entry> entries;
    Json::Value root;
    if (!readJson(kCatalogue, root, error)) return entries;
    if (static_cast<int>(root["format"].AsNumber(0.0)) != 1) {
        error = "the catalogue's format is not 1";
        return entries;
    }
    for (const char* kind : {"references", "fixtures"}) {
        for (const Json::Value& item : root[kind].AsArray()) {
            Entry entry;
            entry.name = item["name"].AsString();
            entry.scene = item["scene"].AsString();
            entry.frames = static_cast<int>(item["frames"].AsNumber(0.0));
            entry.window = item["window"].AsString();
            for (const Json::Value& tag : item["covers"].AsArray()) entry.covers.push_back(tag.AsString());
            entry.flips = item["flips"].AsArray().size();
            entry.reference = std::string(kind) == "references";
            entries.push_back(std::move(entry));
        }
    }
    return entries;
}

// ---- What each tag means, and how to take it out of a scene ------------------------------------

struct Verdict {
    bool ok{false};
    std::string why;
};

Verdict yes() { return {true, {}}; }
Verdict no(std::string why) { return {false, std::move(why)}; }

template <typename Component, typename Test>
bool anyOf(entt::registry& registry, Test test) {
    bool found = false;
    registry.view<Component>().each([&](const Component& component) {
        if (test(component)) found = true;
    });
    return found;
}

bool anyMaterial(entt::registry& registry, bool (*test)(const MaterialComponent&)) {
    return anyOf<MaterialComponent>(registry, test);
}

Verdict spotShadow(entt::registry& registry) {
    return anyOf<LightComponent>(registry, [](const LightComponent& light) {
               return light.type == static_cast<int>(LightType::Spot) && light.castsShadow;
           })
               ? yes()
               : no("no spot light with castsShadow");
}

// The roadmap's probable-defect case: a lone directional that does not cast. Exactly ONE directional, and it
// does not cast, because a second casting directional would take over the cascades and hide the case.
Verdict noncastingSun(entt::registry& registry) {
    int directional = 0;
    int casting = 0;
    registry.view<LightComponent>().each([&](const LightComponent& light) {
        if (light.type != static_cast<int>(LightType::Directional)) return;
        ++directional;
        if (light.castsShadow) ++casting;
    });
    if (directional != 1) return no("expected exactly one directional light, found " + std::to_string(directional));
    return casting == 0 ? yes() : no("the one directional light casts a shadow");
}

// A flat environment: the file exists, decodes, is ONE colour everywhere (so the analytic hemisphere it
// replaces is the right comparison) and is bright enough to move pixels (a dim environment shows nothing).
Verdict flatEnvironment(const std::string& path, float intensity) {
    if (path.empty()) return no("no environment file named");
    if (!fs::exists(path)) return no(path + " does not exist, and the loader would fall back to the hemisphere silently");
    std::vector<glm::vec3> pixels;
    uint32_t width = 0;
    uint32_t height = 0;
    std::string error;
    if (!EnvironmentMap::LoadRadiance(path, pixels, width, height, error)) return no(path + ": " + error);
    if (pixels.empty()) return no(path + " holds no pixels");
    for (const glm::vec3& pixel : pixels) {
        if (glm::distance(pixel, pixels.front()) > 1e-5f) return no(path + " is not one colour everywhere");
    }
    const glm::vec3 colour = pixels.front() * intensity;
    if (std::max({colour.r, colour.g, colour.b}) < 0.1f) return no(path + " is too dim to change a picture");
    return yes();
}

Verdict ibl(entt::registry& registry) {
    const EnvironmentSettings* settings = registry.ctx().find<EnvironmentSettings>();
    if (settings == nullptr) return no("the scene set no environment");
    return flatEnvironment(settings->hdriPath, settings->intensity);
}

// A probe volume with its own map and at least one drawn object inside it and one outside it, so the picture
// shows the probe both ways.
Verdict probe(entt::registry& registry) {
    int inside = 0;
    int outside = 0;
    bool any = false;
    registry.view<ReflectionProbeComponent, TransformComponent>().each(
        [&](const ReflectionProbeComponent& volume, const TransformComponent& at) {
            if (!flatEnvironment(volume.hdriPath, volume.intensity).ok) return;
            any = true;
            registry.view<RenderableComponent, TransformComponent, MeshComponent>().each(
                [&](const RenderableComponent&, const TransformComponent& where, const MeshComponent&) {
                    const glm::vec3 offset = glm::abs(where.position - at.position);
                    const glm::vec3 reach = glm::abs(volume.halfExtent);
                    (offset.x <= reach.x && offset.y <= reach.y && offset.z <= reach.z ? inside : outside)++;
                });
        });
    if (!any) return no("no reflection probe with a flat environment file");
    if (inside == 0) return no("no drawn object inside the probe's volume");
    if (outside == 0) return no("no drawn object outside the probe's volume");
    return yes();
}

// A surface with a cut-out threshold that casts a shadow and whose texture has texels on BOTH sides of it:
// otherwise the cut-out cuts nothing.
Verdict cutout(entt::registry& registry) {
    Verdict result = no("no mesh with an alpha cutoff above 0 that casts a shadow");
    registry.view<MaterialComponent, RenderableComponent>().each(
        [&](const MaterialComponent& material, const RenderableComponent& renderable) {
            if (result.ok || material.alphaCutoff <= 0.0f || !renderable.castsShadow) return;
            if (material.albedoTexturePath.empty()) {
                result = no("a cut-out with no albedo texture has no alpha to cut by");
                return;
            }
            int width = 0;
            int height = 0;
            int channels = 0;
            unsigned char* data = stbi_load(material.albedoTexturePath.c_str(), &width, &height, &channels, 4);
            if (data == nullptr) {
                result = no(material.albedoTexturePath + " does not decode");
                return;
            }
            const float cut = material.alphaCutoff * 255.0f;
            size_t kept = 0;
            size_t cutAway = 0;
            for (int i = 0; i < width * height; ++i) {
                (static_cast<float>(data[4 * i + 3]) >= cut ? kept : cutAway)++;
            }
            stbi_image_free(data);
            result = (kept > 0 && cutAway > 0) ? yes()
                                               : no(material.albedoTexturePath + " has no texels on one side of the cutoff");
        });
    return result;
}

// An Animator on a glTF with a skin, naming a clip the file really has.
Verdict skinned(entt::registry& registry) {
    Verdict result = no("no Animator on a glTF mesh");
    registry.view<AnimatorComponent, MeshComponent>().each(
        [&](const AnimatorComponent& animator, const MeshComponent& mesh) {
            if (result.ok) return;
            const std::string& path = mesh.filePath;
            if (path.empty()) return;
            const GltfLoader::Scene scene = GltfLoader::Load(path);
            if (!scene.ok) {
                result = no(path + ": " + scene.error);
                return;
            }
            if (scene.skeletons.empty()) {
                result = no(path + " has no skin");
                return;
            }
            const bool named = std::any_of(scene.clips.begin(), scene.clips.end(),
                                           [&](const AnimationClip& clip) { return clip.name == animator.clipName; });
            result = named ? yes() : no(path + " has no clip named '" + animator.clipName + "'");
        });
    return result;
}

// A 2D light that reaches a lit sprite: the sprite is enabled, and its mask shares a bit with the light's layers.
// HK1: more joint matrices than the palette held before (1,024), so that the manifest's budget shows in the picture.
Verdict skinCrowd(entt::registry& registry) {
    size_t matrices = 0;
    std::string problem;
    registry.view<AnimatorComponent, MeshComponent>().each([&](const AnimatorComponent&, const MeshComponent& mesh) {
        if (mesh.filePath.empty()) return;
        const GltfLoader::Scene scene = GltfLoader::Load(mesh.filePath);
        if (!scene.ok || scene.skeletons.empty()) {
            problem = mesh.filePath + " has no rig: " + scene.error;
            return;
        }
        matrices += scene.skeletons[0].joints.size();
    });
    if (!problem.empty()) return no(problem);
    if (matrices <= 1024) return no("only " + std::to_string(matrices) + " joint matrices, which the old palette held");
    return yes();
}

// Levels of detail that the camera's distance separates: every level loads, and seen from the primary camera the units are at three different
// levels (their own mesh and two others), so the picture shows all of them.
Verdict lodLevels(entt::registry& registry) {
    glm::vec3 eye{0.0f};
    bool camera = false;
    registry.view<CameraComponent>().each([&](const CameraComponent& c) {
        if (c.isPrimary) {
            eye = c.position;
            camera = true;
        }
    });
    if (!camera) return no("no primary camera");

    std::set<uint32_t> chosen;
    std::string problem;
    registry.view<TransformComponent, MeshComponent, LodComponent>().each(
        [&](const TransformComponent& transform, const MeshComponent& mesh, const LodComponent& lod) {
            std::vector<LodStateComponent::Level> levels;
            for (const LodLevel& level : lod.levels) {
                const GltfLoader::Scene scene = GltfLoader::Load(level.filePath);
                if (!scene.ok) problem = level.filePath + ": " + scene.error;
                if (level.filePath == mesh.filePath) problem = level.filePath + " is the unit's own mesh";
                levels.push_back({level.distance, 0u, level.unskinned});
            }
            chosen.insert(Lod::Select(glm::length(transform.position - eye), 0u, levels, lod.hysteresis));
        });
    if (!problem.empty()) return no(problem);
    if (chosen.size() < 3) return no("the units are at " + std::to_string(chosen.size()) + " level(s), not three");
    return yes();
}

Verdict light2d(entt::registry& registry) {
    uint8_t layers = 0;
    registry.view<Light2DComponent>().each([&](const Light2DComponent& light) {
        if (light.enabled) layers = static_cast<uint8_t>(layers | light.layers);
    });
    if (layers == 0) return no("no enabled Light2DComponent");
    return anyMaterial(registry, [](const MaterialComponent& material) { return material.sprite2D.enabled; }) &&
                   anyOf<MaterialComponent>(registry, [&](const MaterialComponent& material) {
                       return material.sprite2D.enabled && (material.sprite2D.lightMask & layers) != 0;
                   })
               ? yes()
               : no("no sprite2D-enabled material whose lightMask reaches a light's layers");
}

Verdict light2dStandup(entt::registry& registry) {
    return light2d(registry).ok && anyMaterial(registry, [](const MaterialComponent& m) {
               return m.sprite2D.enabled && m.sprite2D.vertical;
           })
               ? yes()
               : no("no lit sprite with `vertical` under a 2D light");
}

Verdict light2dGloss(entt::registry& registry) {
    return light2d(registry).ok && anyMaterial(registry, [](const MaterialComponent& m) {
               return m.sprite2D.enabled && m.sprite2D.specularStrength > 0.0f;
           })
               ? yes()
               : no("no lit sprite with a specular highlight under a 2D light");
}

Verdict displayEncoded(entt::registry& registry) {
    const RenderSettings* settings = registry.ctx().find<RenderSettings>();
    if (settings == nullptr) return no("the scene set no Rendering block");
    if (settings->encoding != RenderSettings::SceneEncoding::DisplayEncoded) return no("the encoding is not DisplayEncoded");
    return settings->background == RenderSettings::Background::Color ? yes() : no("the background is not a Color");
}

// The three ways a quad is composited, each on a transparent unlit sprite.
Verdict spriteBlends(entt::registry& registry) {
    std::set<int> blends;
    registry.view<MaterialComponent>().each([&](const MaterialComponent& material) {
        if (material.transparent && material.unlit) blends.insert(static_cast<int>(material.blend));
    });
    return blends.size() == 3 ? yes() : no("not all of Alpha, Additive and Premultiplied are used on transparent unlit quads");
}

Verdict rgb565(entt::registry& registry) {
    const RenderSettings* settings = registry.ctx().find<RenderSettings>();
    return settings != nullptr && settings->quantize == RenderSettings::OutputQuantize::Rgb565
               ? yes()
               : no("the output is not quantised to Rgb565");
}

// Each tag's way of taking the feature OUT of a loaded scene.
void unspot(entt::registry& registry) {
    registry.view<LightComponent>().each([](LightComponent& light) {
        if (light.type == static_cast<int>(LightType::Spot)) light.castsShadow = false;
    });
}
void sunCasts(entt::registry& registry) {
    registry.view<LightComponent>().each([](LightComponent& light) {
        if (light.type == static_cast<int>(LightType::Directional)) light.castsShadow = true;
    });
}
void noEnvironment(entt::registry& registry) {
    registry.ctx().insert_or_assign<EnvironmentSettings>(EnvironmentSettings{});
}
void noProbe(entt::registry& registry) { registry.clear<ReflectionProbeComponent>(); }
void noCutout(entt::registry& registry) {
    registry.view<MaterialComponent>().each([](MaterialComponent& material) { material.alphaCutoff = 0.0f; });
}
void noAnimator(entt::registry& registry) { registry.clear<AnimatorComponent>(); }
void noLight2d(entt::registry& registry) { registry.clear<Light2DComponent>(); }
void noStandup(entt::registry& registry) {
    registry.view<MaterialComponent>().each([](MaterialComponent& material) { material.sprite2D.vertical = false; });
}
void noGloss(entt::registry& registry) {
    registry.view<MaterialComponent>().each([](MaterialComponent& material) { material.sprite2D.specularStrength = 0.0f; });
}
void linearEncoding(entt::registry& registry) {
    RenderSettings settings = *registry.ctx().find<RenderSettings>();
    settings.encoding = RenderSettings::SceneEncoding::LinearHdr;
    registry.ctx().insert_or_assign<RenderSettings>(RenderSettings(settings));
}
void thinTheCrowd(entt::registry& registry) {
    std::vector<entt::entity> animated;
    for (auto entity : registry.view<AnimatorComponent>()) animated.push_back(entity);
    for (size_t i = 0; i < animated.size() && i < 3; ++i) registry.remove<AnimatorComponent>(animated[i]);
}

void noLevels(entt::registry& registry) {
    registry.clear<LodComponent>();
}

void noGroundBias(entt::registry& registry) {
    registry.view<MaterialComponent>().each([](MaterialComponent& material) { material.groundBias = false; });
}

void onlyAlpha(entt::registry& registry) {
    registry.view<MaterialComponent>().each([](MaterialComponent& material) {
        material.blend = MaterialComponent::BlendMode::Alpha;
    });
}
void noQuantize(entt::registry& registry) {
    RenderSettings settings = *registry.ctx().find<RenderSettings>();
    settings.quantize = RenderSettings::OutputQuantize::None;
    registry.ctx().insert_or_assign<RenderSettings>(RenderSettings(settings));
}

struct TagDefinition {
    const char* name;
    Verdict (*holds)(entt::registry&);
    void (*takeOut)(entt::registry&);

    // Whether AllPasses and MainScene must NOT satisfy it. Not for "skinned": AllPasses already has a skinned,
    // animated model under a casting sun, so the fixture is not closing a gap but giving skinning a picture of
    // its own (two clips, nothing else moving), and the card's own list of what the references lack omits it.
    bool referencesLackIt;
};

// HK10: a blended surface that asks for the ground bias, drawn before the other blended ones by its layer, and another
// blended surface over it to be drawn after it (with no other, the layer would have nothing to order).
Verdict groundDecal(entt::registry& registry) {
    bool decal = false;
    registry.view<MaterialComponent, RenderableComponent>().each(
        [&](const MaterialComponent& material, const RenderableComponent& renderable) {
            if (material.transparent && material.groundBias && renderable.sortLayer < 0 && !material.albedoTexturePath.empty())
                decal = true;
        });
    if (!decal) return no("no textured blended mesh with the ground bias on a sorting layer below zero");
    const bool over = anyOf<MaterialComponent>(registry, [](const MaterialComponent& material) {
        return material.transparent && !material.groundBias;
    });
    if (!over) return no("nothing else is blended, so the layer orders nothing");
    return yes();
}

// HK12: a lit surface drawn by the stock shader whose emissive map has both lit and dark texels beside an emission that would show, so that the picture says where it glows.
Verdict emissiveMap(entt::registry& registry) {
    Verdict result = no("no lit surface with an emissive map and an emission to multiply it by");
    registry.view<MaterialComponent, RenderableComponent>().each([&](const MaterialComponent& material, const RenderableComponent&) {
        if (result.ok || material.unlit || !material.surfaceShaderPath.empty() || material.emissiveTexturePath.empty()) return;
        if (material.emissiveColor == glm::vec3(0.0f) || material.emissiveStrength <= 0.0f) return;
        int width = 0;
        int height = 0;
        int channels = 0;
        unsigned char* data = stbi_load(material.emissiveTexturePath.c_str(), &width, &height, &channels, 4);
        if (data == nullptr) {
            result = no(material.emissiveTexturePath + " does not decode");
            return;
        }
        size_t lit = 0;
        size_t dark = 0;
        for (int i = 0; i < width * height; ++i) {
            const int brightest = std::max({int(data[4 * i]), int(data[4 * i + 1]), int(data[4 * i + 2])});
            (brightest > 128 ? lit : dark)++;
        }
        stbi_image_free(data);
        result = (lit > 0 && dark > 0) ? yes() : no(material.emissiveTexturePath + " glows everywhere or nowhere");
    });
    return result;
}

void noEmissiveMap(entt::registry& registry) {
    registry.view<MaterialComponent>().each([](MaterialComponent& material) { material.emissiveTexturePath.clear(); });
}

// HK11: a lit surface drawn by the stock shader whose soil blend names four soils that decode, repeated more than once, by a weight map that gives at least
// two of them most of some texels, so that the picture holds different soils and the seams between them.
Verdict soilBlend(entt::registry& registry) {
    Verdict result = no("no lit surface with a soil blend switched on and a weight map");
    registry.view<MaterialComponent, RenderableComponent>().each([&](const MaterialComponent& material, const RenderableComponent&) {
        const MaterialComponent::SoilBlend& soil = material.soilBlend;
        if (result.ok || material.unlit || !material.surfaceShaderPath.empty() || !soil.enabled || soil.weightMapPath.empty()) return;
        for (const std::string* path : {&soil.soilAPath, &soil.soilBPath, &soil.soilCPath, &soil.soilDPath}) {
            int w = 0;
            int h = 0;
            int c = 0;
            if (path->empty() || stbi_info(path->c_str(), &w, &h, &c) == 0) {
                result = no("the soil '" + *path + "' is not named or does not decode");
                return;
            }
        }
        if (soil.scale <= 1.0f) {
            result = no("the soils are not repeated, so the scale shows nothing");
            return;
        }
        int width = 0;
        int height = 0;
        int channels = 0;
        unsigned char* data = stbi_load(soil.weightMapPath.c_str(), &width, &height, &channels, 4);
        if (data == nullptr) {
            result = no(soil.weightMapPath + " does not decode");
            return;
        }
        std::set<int> mostly;
        bool mixed = false;
        for (int i = 0; i < width * height; ++i) {
            const unsigned char* texel = data + 4 * i;
            const int sum = texel[0] + texel[1] + texel[2] + texel[3];
            for (int k = 0; k < 4; ++k) {
                if (sum > 0 && texel[k] * 4 >= sum * 3) mostly.insert(k);
            }
            const int largest = std::max({int(texel[0]), int(texel[1]), int(texel[2]), int(texel[3])});
            mixed = mixed || (sum > 0 && largest * 4 < sum * 3);
        }
        stbi_image_free(data);
        result = (mostly.size() >= 2 && mixed) ? yes() : no(soil.weightMapPath + " does not paint two soils with a seam between them");
    });
    return result;
}

void noSoilBlend(entt::registry& registry) {
    registry.view<MaterialComponent>().each([](MaterialComponent& material) { material.soilBlend.enabled = false; });
}

// HK7: a layer of mist (a fog density and a falloff above zero) with something drawn that the base height cuts through, so that the picture holds both sides
// of it, seen from a primary camera above the base or inside the layer.
Verdict mist(entt::registry& registry, bool cameraInside) {
    const RenderSettings* settings = registry.ctx().find<RenderSettings>();
    if (settings == nullptr || !(settings->fogDensity > 0.0f)) return no("the scene has no fog");
    if (!(settings->fogHeightFalloff > 0.0f)) return no("the fog has no height falloff");
    const float base = settings->fogBaseHeight;
    const bool cut = anyOf<TransformComponent>(registry, [&](const TransformComponent& at) {
        const float half = std::fabs(at.scale.y) * 0.5f;
        return half > 0.0f && at.position.y - half < base && at.position.y + half > base;
    });
    if (!cut) return no("nothing stands through the base height, so no surface is on both sides of it");
    Verdict result = no("no primary camera");
    registry.view<CameraComponent>().each([&](const CameraComponent& camera) {
        if (!camera.isPrimary) return;
        const bool inside = camera.position.y <= base;
        result = inside == cameraInside ? yes() : no(std::string("the primary camera is ") + (inside ? "inside" : "above") + " the layer");
    });
    return result;
}

Verdict mistFromAbove(entt::registry& registry) { return mist(registry, false); }
Verdict mistFromInside(entt::registry& registry) { return mist(registry, true); }

void noHeightFalloff(entt::registry& registry) {
    if (RenderSettings* settings = registry.ctx().find<RenderSettings>()) settings->fogHeightFalloff = 0.0f;
}

// HK9: the engine's three sample surface shaders, each on a surface that is drawn with it: the lava on an opaque one, the hologram on an alpha blended one and the
// shield on an additive one (the blend is the material's, not the shader's). Each named .spv must have its source beside it in assets/shaders: the compiled file is a
// PC's to make, so it is not looked for here.
Verdict surfaceSamples(entt::registry& registry) {
    bool lava = false;
    bool hologram = false;
    bool shield = false;
    std::string missing;
    registry.view<MaterialComponent, RenderableComponent>().each([&](const MaterialComponent& material, const RenderableComponent&) {
        if (material.surfaceShaderPath.empty()) return;
        std::string source = material.surfaceShaderPath;
        if (source.size() > 4 && source.compare(source.size() - 4, 4, ".spv") == 0) source.replace(source.size() - 4, 4, ".frag");
        if (!fs::is_regular_file(source)) missing = source;
        const bool additive = material.transparent && material.blend == MaterialComponent::BlendMode::Additive;
        const bool alpha = material.transparent && material.blend == MaterialComponent::BlendMode::Alpha;
        if (material.surfaceShaderPath == "assets/shaders/surface_lava.spv" && !material.transparent) lava = true;
        if (material.surfaceShaderPath == "assets/shaders/surface_hologram.spv" && alpha) hologram = true;
        if (material.surfaceShaderPath == "assets/shaders/surface_shield.spv" && additive) shield = true;
    });
    if (!missing.empty()) return no("a surface shader names a .spv whose source is not there: " + missing);
    if (!lava) return no("no opaque surface is drawn with surface_lava");
    if (!hologram) return no("no alpha blended surface is drawn with surface_hologram");
    if (!shield) return no("no additive surface is drawn with surface_shield");
    return yes();
}

void noSurfaceShaders(entt::registry& registry) {
    registry.view<MaterialComponent>().each([](MaterialComponent& material) { material.surfaceShaderPath.clear(); });
}

// Card S21 B1: a scene that asks for every part of the finishing composite (renderer/PostPlan.hpp's NeedsFinishing), and the same scene with none.
Verdict finishing(entt::registry& registry) {
    const RenderSettings* settings = registry.ctx().find<RenderSettings>();
    if (settings == nullptr) return no("the scene set no Rendering block");
    if (settings->encoding != RenderSettings::SceneEncoding::LinearHdr) return no("the encoding is not LinearHdr, so no operator applies");
    if (settings->toneMap == RenderSettings::ToneMap::Reinhard) return no("no operator other than Reinhard");
    if (settings->transfer != RenderSettings::OutputTransfer::Srgb) return no("the transfer is not sRGB");
    if (!(settings->vignette > 0.0f && settings->grain > 0.0f && settings->chromaticAberration > 0.0f && settings->dither))
        return no("the vignette, the grain, the aberration and the dithering are not all on");
    return yes();
}

void noFinishing(entt::registry& registry) {
    RenderSettings* settings = registry.ctx().find<RenderSettings>();
    if (settings == nullptr) return;
    settings->toneMap = RenderSettings::ToneMap::Reinhard;
    settings->transfer = RenderSettings::OutputTransfer::Gamma22;
    settings->vignette = 0.0f;
    settings->grain = 0.0f;
    settings->chromaticAberration = 0.0f;
    settings->dither = false;
}

const std::vector<TagDefinition>& tags() {
    static const std::vector<TagDefinition> table = {
        {"spot-shadow", spotShadow, unspot, true},
        {"noncasting-sun", noncastingSun, sunCasts, true},
        {"ibl", ibl, noEnvironment, true},
        {"probe", probe, noProbe, true},
        {"cutout", cutout, noCutout, true},
        {"skinned", skinned, noAnimator, false},
        {"light2d", light2d, noLight2d, true},
        {"light2d-standup", light2dStandup, noStandup, true},
        {"light2d-gloss", light2dGloss, noGloss, true},
        {"displayencoded", displayEncoded, linearEncoding, true},
        {"sprite-blends", spriteBlends, onlyAlpha, true},
        {"rgb565", rgb565, noQuantize, true},
        {"skin-crowd", skinCrowd, thinTheCrowd, true},
        {"lod", lodLevels, noLevels, true},
        {"decal-ground", groundDecal, noGroundBias, true},
        {"emissive-map", emissiveMap, noEmissiveMap, true},
        {"soil-blend", soilBlend, noSoilBlend, true},
        {"mist-from-above", mistFromAbove, noHeightFalloff, true},
        {"mist-from-inside", mistFromInside, noHeightFalloff, true},
        {"surface-samples", surfaceSamples, noSurfaceShaders, true},
        {"finishing", finishing, noFinishing, true},
    };
    return table;
}

const TagDefinition* findTag(const std::string& name) {
    for (const TagDefinition& tag : tags()) {
        if (name == tag.name) return &tag;
    }
    return nullptr;
}

bool load(entt::registry& registry, const Entry& entry, std::string& error) {
    const SerializationResult result = SceneSerializer::Deserialize(registry, entry.scene);
    if (!result.ok) error = result.message;
    return result.ok;
}

// ---- The checks --------------------------------------------------------------------------------

void testTheCatalogueIsWellFormed(const std::vector<Entry>& entries) {
    CHECK_MSG(!entries.empty(), "the catalogue holds entries");
    size_t references = 0;
    size_t fixtures = 0;
    std::set<std::string> names;
    for (const Entry& entry : entries) {
        (entry.reference ? references : fixtures)++;
        CHECK_MSG(names.insert(entry.name).second, entry.name + " is named twice");
        CHECK_MSG(!entry.name.empty() && !entry.scene.empty(), "an entry with no name or no scene");
        CHECK_MSG(entry.frames > 0, entry.name + " renders no frames");
        const size_t x = entry.window.find('x');
        CHECK_MSG(x != std::string::npos && x > 0 && x + 1 < entry.window.size() &&
                      entry.window.find_first_not_of("0123456789x") == std::string::npos,
                  entry.name + "'s window is not WxH");
        for (const std::string& tag : entry.covers) {
            CHECK_MSG(findTag(tag) != nullptr, entry.name + " claims the tag '" + tag + "', which no predicate defines");
        }
    }
    CHECK_EQ(references, size_t{2});
    CHECK_MSG(fixtures == 18, "eighteen fixtures (the card's nine; its tenth, 2D shadows, is not authorable in a scene file; HK1's crowd; HK3's levels; HK10's decal; HK12's emissive map; HK11's soil blend; HK7's two views of the mist; HK9's surface samples; S21 B1's finishing)");
}

void testEveryEntryLoadsAndIsWhatItSays(const std::vector<Entry>& entries) {
    for (const Entry& entry : entries) {
        entt::registry registry;
        std::string error;
        const bool loaded = load(registry, entry, error);
        CHECK_MSG(loaded, entry.name + ": " + error);
        if (!loaded) continue;

        if (entry.reference) continue;

        CHECK_MSG(entry.scene.rfind("tests/fixtures/", 0) == 0,
                  entry.name + " must live under tests/fixtures/: a packaged game copies assets/");
        CHECK_MSG(!entry.covers.empty(), entry.name + " covers nothing");
        CHECK_MSG(entry.flips > 0, entry.name + " declares no way to switch its feature off, so nothing shows it "
                                                "changes a picture");
        CHECK_MSG(registry.view<RigidBodyComponent>().empty(), entry.name + " has a RigidBody: a solver change could move it");
        CHECK_MSG(registry.view<ScriptComponent>().empty(), entry.name + " has a Script: nothing here may run code");
        CHECK_MSG(registry.view<ParticleEmitterComponent>().empty(),
                  entry.name + " has a ParticleEmitter: the particle RNG is process-global and moves with its order");
        const bool primaryCamera = anyOf<CameraComponent>(registry, [](const CameraComponent& c) { return c.isPrimary; });
        CHECK_MSG(primaryCamera, entry.name + " has no primary camera");

        for (const std::string& name : entry.covers) {
            const TagDefinition* tag = findTag(name);
            if (tag == nullptr) continue;
            const Verdict verdict = tag->holds(registry);
            CHECK_MSG(verdict.ok, entry.name + " is tagged '" + name + "': " + verdict.why);

            // The tag must be one a scene can LOSE: take the feature out of a fresh load of this very scene (a
            // fresh one, because taking one tag out can take out another that rests on it) and it goes false.
            entt::registry copy;
            std::string copyError;
            const bool copyLoaded = load(copy, entry, copyError);
            CHECK_MSG(copyLoaded, entry.name + ": " + copyError);
            if (!copyLoaded) continue;
            tag->takeOut(copy);
            const Verdict after = tag->holds(copy);
            CHECK_MSG(!after.ok, entry.name + ": '" + name + "' still holds with the feature taken out, so the "
                                                             "predicate cannot tell");
        }
    }
}

void testNoTagHoldsInAnEmptyScene() {
    // The predicates must be able to say no: an empty scene has nothing, and the settings a scene
    // always carries are the defaults.
    for (const TagDefinition& tag : tags()) {
        entt::registry registry;
        registry.ctx().insert_or_assign<EnvironmentSettings>(EnvironmentSettings{});
        registry.ctx().insert_or_assign<RenderSettings>(RenderSettings{});
        CHECK_MSG(!tag.holds(registry).ok, std::string("the tag '") + tag.name + "' holds in an empty scene");
    }
}

void testTheReferenceScenesAreTheControl(const std::vector<Entry>& entries) {
    // The gap this suite documents: neither reference scene exercises any of these. If one starts to, the
    // baselines of the pictures that moved have to be re-recorded and this control brought up to date with them.
    for (const Entry& entry : entries) {
        if (!entry.reference) continue;
        entt::registry registry;
        std::string error;
        if (!load(registry, entry, error)) continue;
        for (const TagDefinition& tag : tags()) {
            if (!tag.referencesLackIt) continue;
            const Verdict verdict = tag.holds(registry);
            CHECK_MSG(!verdict.ok, entry.name + " now satisfies '" + tag.name +
                                       "': re-record the baselines and update this control together");
        }
        CHECK_MSG(entry.covers.empty(), entry.name + " is a reference, which covers nothing");
    }
}

void testEveryFixtureCoversWhatEveryTagNeeds(const std::vector<Entry>& entries) {
    // Each tag is claimed by at least one fixture: a predicate nobody uses is not a catalogue entry's claim.
    std::set<std::string> claimed;
    for (const Entry& entry : entries) claimed.insert(entry.covers.begin(), entry.covers.end());
    for (const TagDefinition& tag : tags()) {
        CHECK_MSG(claimed.count(tag.name) == 1, std::string("no fixture claims the tag '") + tag.name + "'");
    }
}

void testTheBaselinesAgreeWithTheCatalogue(const std::vector<Entry>& entries) {
    // The cloud's baseline is committed, so a checkout with none is a checkout that lost it (the folder deleted, a
    // rename that left it empty): said, not passed over. Every loop below reads only the files it finds, so with none
    // the whole guard would be green having compared nothing. (Each file found adds one pass of the checks below, so
    // this suite's count of checks grows by the same amount for every baseline a laptop records and commits.)
    const bool haveFolder = fs::is_directory(kBaselineDir);
    CHECK_MSG(haveFolder, std::string(kBaselineDir) + " is missing: the committed baselines are what this guard reads");
    if (!haveFolder) return;
    size_t found = 0;
    for (const fs::directory_entry& file : fs::directory_iterator(kBaselineDir)) {
        if (file.path().extension() == ".json") ++found;
    }
    CHECK_MSG(found > 0, std::string(kBaselineDir) + " holds no .json baseline: the cloud's is committed with the catalogue");

    const auto isHex32 = [](const std::string& text) {
        return text.size() == 32 && text.find_first_not_of("0123456789abcdef") == std::string::npos;
    };
    for (const fs::directory_entry& file : fs::directory_iterator(kBaselineDir)) {
        if (file.path().extension() != ".json") continue;
        const std::string label = file.path().filename().string();
        Json::Value root;
        std::string error;
        const bool parsed = readJson(file.path().string(), root, error);
        CHECK_MSG(parsed, label + ": " + error);
        if (!parsed) continue;
        CHECK_MSG(static_cast<int>(root["format"].AsNumber(0.0)) == 1, label + " is not format 1");
        CHECK_MSG(!root["signature"].AsString().empty(), label + " names no device signature");
        CHECK_MSG(!root["engineCommit"].AsString().empty(), label + " names no engine commit");

        const Json::Value& recorded = root["fixtures"];
        std::set<std::string> expected;
        for (const Entry& entry : entries) {
            expected.insert(entry.name);
            CHECK_MSG(recorded.Has(entry.name), label + " has no entry for " + entry.name + ": record again");
            if (!recorded.Has(entry.name)) continue;
            const Json::Value& item = recorded[entry.name];
            CHECK_MSG(isHex32(item["md5"].AsString()), label + ": " + entry.name + " has no md5");
            CHECK_MSG(static_cast<int>(item["frames"].AsNumber(0.0)) == entry.frames &&
                          item["window"].AsString() == entry.window,
                      label + ": " + entry.name + " was recorded at another frame count or window than the catalogue says");
        }
        for (const auto& item : recorded.AsObject()) {
            CHECK_MSG(expected.count(item.first) == 1, label + " names " + item.first + ", which the catalogue does not");
        }
    }
}

} // namespace

static void runTests() {
    std::string error;
    const std::vector<Entry> entries = loadCatalogue(error);
    CHECK_MSG(error.empty(), error);
    if (!error.empty()) return;

    testTheCatalogueIsWellFormed(entries);
    testEveryEntryLoadsAndIsWhatItSays(entries);
    testNoTagHoldsInAnEmptyScene();
    testTheReferenceScenesAreTheControl(entries);
    testEveryFixtureCoversWhatEveryTagNeeds(entries);
    testTheBaselinesAgreeWithTheCatalogue(entries);
}

TEST_MAIN("test_fixturescenes", 120)
