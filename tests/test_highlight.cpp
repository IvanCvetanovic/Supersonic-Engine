// The selection highlight (card HS20, stage 1): HighlightComponent, core/Highlight.hpp and the health bar of core/SelectionDraw.hpp.
//
// A highlight is how a unit is DRAWN, never what it is. What this holds, case by case: the draw record is the one that was there when there is no highlight, and it
// comes back exactly; what a game authored (a material, surface overrides) is read and never written; the highlighted set is what the last Apply said; nothing of it
// reaches a scene file, a prefab, a save, a checkpoint or the state hash; and the health bar is two HUD quads where a world point is seen. No device: the record is
// the 128 bytes RenderSystem::BuildRecord makes, which is all the shaders see.

#include "TestHarness.hpp"

#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "core/Activation.hpp"
#include "core/Application.hpp"
#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/EntityListCodec.hpp"
#include "core/Highlight.hpp"
#include "core/Input.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/RenderSystem.hpp"
#include "core/RuntimeState.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScreenOverlay.hpp"
#include "core/SelectionDraw.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/StateHash.hpp"
#include "core/UICanvas.hpp"
#include "renderer/VulkanPipeline.hpp"

using namespace Supersonic;

namespace {

constexpr float kStep = 1.0f / 60.0f;

// A unit as a game authors one: a tag, a transform and a material of values that no default has.
entt::entity makeUnit(entt::registry& registry, const std::string& name, float x = 0.0f) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, name);
    registry.emplace<TransformComponent>(entity).position = glm::vec3(x, 1.0f, 0.0f);
    auto& material = registry.emplace<MaterialComponent>(entity);
    material.albedoColor = glm::vec4(0.5f, 0.6f, 0.7f, 0.8f);
    material.roughness = 0.3f;
    material.metallic = 0.2f;
    material.emissiveColor = glm::vec3(0.1f, 0.0f, 0.0f);
    material.emissiveStrength = 2.0f;
    material.alphaCutoff = 0.25f;
    return entity;
}

const glm::mat4 kModel = glm::translate(glm::mat4(1.0f), glm::vec3(3.0f, 4.0f, 5.0f));

PushConstantData record(const entt::registry& registry, entt::entity entity, const MeshMaterial* surface = nullptr, uint32_t shader = 0) {
    return RenderSystem::BuildRecord(registry, entity, kModel, surface, shader);
}

bool sameBytes(const PushConstantData& a, const PushConstantData& b) { return std::memcmp(&a, &b, sizeof(PushConstantData)) == 0; }

bool near(const glm::vec4& a, const glm::vec4& b) { return glm::length(a - b) < 1e-5f; }
bool near(const glm::vec3& a, const glm::vec3& b) { return glm::length(a - b) < 1e-5f; }
bool near(const glm::vec2& a, const glm::vec2& b) { return glm::length(a - b) < 1e-5f; }

HighlightStyle red() {
    HighlightStyle style;
    style.tint = glm::vec3(2.0f, 1.0f, 0.5f);
    style.glow = glm::vec3(0.25f, 0.5f, 0.75f);
    return style;
}

HighlightStyle green() {
    HighlightStyle style;
    style.tint = glm::vec3(0.5f, 2.0f, 0.5f);
    style.glow = glm::vec3(0.0f, 0.1f, 0.0f);
    return style;
}

// Applies `groups` at t = 0.
void apply(entt::registry& registry, std::initializer_list<HighlightGroup> groups, double seconds = 0.0) {
    Highlights::Apply(registry, std::span<const HighlightGroup>(groups.begin(), groups.size()), seconds);
}

std::size_t highlighted(const entt::registry& registry) {
    const auto* storage = registry.storage<HighlightComponent>();
    return storage == nullptr ? 0u : storage->size();
}

bool has(const entt::registry& registry, entt::entity entity, const HighlightStyle& style) {
    const auto* component = registry.try_get<HighlightComponent>(entity);
    return component != nullptr && near(component->tint, style.tint) && near(component->glow, style.glow);
}

std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

struct TempFile {
    std::string path;
    explicit TempFile(std::string p) : path(std::move(p)) {}
    ~TempFile() {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }
};

}   // namespace

// ---- the draw record -----------------------------------------------------------------------------------------------------

// Requirement: a game that never asks for a highlight is unchanged. The record of an entity that has none is the same bytes whether or not the
// registry has ever held a highlight, and it is the same bytes again after one was taken off.
static void testWithoutAHighlightTheRecordIsWhatItWas() {
    entt::registry registry;
    const entt::entity lit = makeUnit(registry, "lit");
    const entt::entity unlit = makeUnit(registry, "unlit");
    registry.get<MaterialComponent>(unlit).unlit = true;
    const entt::entity sprite = makeUnit(registry, "sprite");
    registry.get<MaterialComponent>(sprite).unlit = true;
    registry.get<MaterialComponent>(sprite).sprite2D.enabled = true;
    const entt::entity bare = registry.create();
    registry.emplace<TransformComponent>(bare);
    const entt::entity other = makeUnit(registry, "other");
    const std::array<entt::entity, 4> quiet{lit, unlit, sprite, bare};

    std::array<PushConstantData, 4> before{};
    for (std::size_t i = 0; i < quiet.size(); ++i) before[i] = record(registry, quiet[i]);
    CHECK_EQ(highlighted(registry), 0u);

    // Another entity is highlighted: these are untouched.
    const entt::entity onlyOther[] = {other};
    apply(registry, {{onlyOther, red()}});
    for (std::size_t i = 0; i < quiet.size(); ++i) CHECK_MSG(sameBytes(record(registry, quiet[i]), before[i]), "an entity with no highlight draws as it did");
    CHECK_MSG(!sameBytes(record(registry, other), [&] {
        entt::registry clean;
        const entt::entity c = makeUnit(clean, "other");
        return record(clean, c);
    }()), "control: the highlighted one does not");

    // All highlighted, then cleared: the records are back, byte for byte.
    apply(registry, {{quiet, red()}});
    for (std::size_t i = 0; i < quiet.size(); ++i) CHECK(!sameBytes(record(registry, quiet[i]), before[i]));
    Highlights::Clear(registry);
    CHECK_EQ(highlighted(registry), 0u);
    for (std::size_t i = 0; i < quiet.size(); ++i) CHECK_MSG(sameBytes(record(registry, quiet[i]), before[i]), "the highlight ended and the draw is the one it was");
}

static void testALitDrawIsTintedAndGlows() {
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "unit");
    const PushConstantData plain = record(registry, unit);
    const entt::entity one[] = {unit};
    apply(registry, {{one, red()}});
    const PushConstantData lit = record(registry, unit);

    CHECK_MSG(near(lit.albedoColor, glm::vec4(0.5f * 2.0f, 0.6f * 1.0f, 0.7f * 0.5f, 0.8f)), "the colour times the tint, the alpha untouched");
    CHECK_MSG(near(glm::vec3(lit.emissive), glm::vec3(plain.emissive) + glm::vec3(0.25f, 0.5f, 0.75f)), "the glow is added to what the surface emits");
    CHECK(lit.emissive.w == plain.emissive.w);
    CHECK(lit.material == plain.material);
    CHECK(lit.model == plain.model);
    CHECK_EQ(lit.flags, plain.flags);
    CHECK_EQ(lit.probeIndex, plain.probeIndex);
    CHECK_EQ(lit.skinPaletteBase, plain.skinPaletteBase);
    CHECK_EQ(lit.skinJointCount, plain.skinJointCount);
    CHECK_MSG(registry.get<MaterialComponent>(unit).albedoColor == glm::vec4(0.5f, 0.6f, 0.7f, 0.8f), "the material is read, never written");

    // An entity with no material at all is a lit white surface, and is tinted as one.
    const entt::entity bare = registry.create();
    registry.emplace<TransformComponent>(bare);
    const entt::entity two[] = {bare};
    apply(registry, {{two, red()}});
    CHECK(near(record(registry, bare).albedoColor, glm::vec4(2.0f, 1.0f, 0.5f, 1.0f)));
    CHECK(near(glm::vec3(record(registry, bare).emissive), glm::vec3(0.25f, 0.5f, 0.75f)));
}

// The unlit exit of the shader ignores emissive, so the glow goes into the colour.
static void testAnUnlitDrawTakesTheGlowInItsColour() {
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "unit");
    registry.get<MaterialComponent>(unit).unlit = true;
    const PushConstantData plain = record(registry, unit);
    const entt::entity one[] = {unit};
    apply(registry, {{one, red()}});
    const PushConstantData lit = record(registry, unit);

    CHECK((lit.flags & PushConstantData::kUnlit) != 0);
    CHECK(near(lit.albedoColor, glm::vec4(0.5f * 2.0f + 0.25f, 0.6f * 1.0f + 0.5f, 0.7f * 0.5f + 0.75f, 0.8f)));
    CHECK_MSG(lit.emissive == plain.emissive, "nothing reads emissive on this path");
    CHECK(lit.material == plain.material);
}

// A 2D sprite's record has its own meaning (RenderSystem::ApplySprite2D): the base colour in albedoColor and the light tint in emissive.rgb.
static void testASpriteIsTintedInItsBaseAndUnderItsLights() {
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "sprite");
    auto& material = registry.get<MaterialComponent>(unit);
    material.unlit = true;
    material.sprite2D.enabled = true;
    material.sprite2D.ambient = glm::vec3(0.5f);
    material.sprite2D.height = 3.0f;
    const PushConstantData plain = record(registry, unit);
    const entt::entity one[] = {unit};
    apply(registry, {{one, red()}});
    const PushConstantData lit = record(registry, unit);

    CHECK((lit.flags & PushConstantData::kSprite2D) != 0);
    CHECK(near(lit.albedoColor, glm::vec4(0.25f * 2.0f + 0.25f, 0.3f * 1.0f + 0.5f, 0.35f * 0.5f + 0.75f, 0.8f)));
    CHECK_MSG(near(glm::vec3(lit.emissive), glm::vec3(0.5f * 2.0f, 0.6f * 1.0f, 0.7f * 0.5f)), "the lights show the tint too");
    CHECK_MSG(lit.emissive.w == 3.0f, "the lighting height is not a colour");
    CHECK(lit.material == plain.material);
    CHECK_EQ(lit.flags, plain.flags);
}

// A lit unit with an emissive map (HK12). The record keeps the map's switch, the glow is added to the emission and the tint to the albedo. From shader batch W6-1 the
// shader multiplies the whole of that emission, the glow included, by the map, so on such a unit the glow shows where the map is bright; the tint is in the albedo, which
// the map does not touch, and is what marks the unit everywhere. This holds where each of the two goes.
static void testAnEmissiveMappedUnitTakesTheGlowInItsEmissionAndTheTintInItsAlbedo() {
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "lamp");
    registry.get<MaterialComponent>(unit).emissiveTexturePath = "textures/lamp_glow.png";
    registry.emplace<RenderableComponent>(unit).emissiveMapped = true;    // what SyncResources says once the map is in the overlay slot
    const PushConstantData plain = record(registry, unit);
    CHECK((plain.flags & PushConstantData::kEmissiveMap) != 0);
    const entt::entity one[] = {unit};

    apply(registry, {{one, red()}});
    const PushConstantData lit = record(registry, unit);
    CHECK_MSG(lit.flags == plain.flags, "the switch stays: without it the unit's own emission would cover the whole surface");
    CHECK(near(lit.albedoColor, glm::vec4(0.5f * 2.0f, 0.6f * 1.0f, 0.7f * 0.5f, 0.8f)));
    CHECK_MSG(near(glm::vec3(lit.emissive), glm::vec3(plain.emissive) + glm::vec3(0.25f, 0.5f, 0.75f)), "the glow is emission, which the map multiplies");

    HighlightStyle glowOnly;
    glowOnly.glow = glm::vec3(0.0f, 0.5f, 0.0f);
    apply(registry, {{one, glowOnly}});
    CHECK_MSG(record(registry, unit).albedoColor == plain.albedoColor, "a glow alone leaves nothing outside the map: such a unit wants a tint too");
}

// A draw with a game's surface shader carries the game's twelve numbers; a highlight has nothing there it may claim.
static void testASurfaceShadersDrawIsLeftAlone() {
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "lava");
    registry.get<MaterialComponent>(unit).surfaceParams = {glm::vec4(1.0f, 2.0f, 3.0f, 4.0f), glm::vec4(5.0f), glm::vec4(9.0f)};
    const PushConstantData plain = record(registry, unit, nullptr, 7u);
    const entt::entity one[] = {unit};
    apply(registry, {{one, red()}});
    CHECK(sameBytes(record(registry, unit, nullptr, 7u), plain));
    CHECK_MSG(!sameBytes(record(registry, unit), RenderSystem::BuildRecord(entt::registry{}, unit, kModel)), "control: the stock draw of it is highlighted");
}

// Requirement: what a game authored comes back exactly, with and without an override component, and a change made while highlighted is kept.
static void testAuthoredOverridesAreReadAndNeverWritten() {
    entt::registry registry;
    MeshMaterial section{};
    section.present = true;
    section.name = "BODY";
    section.baseColor = glm::vec4(0.9f, 0.9f, 0.9f, 1.0f);
    section.roughness = 0.6f;

    const entt::entity team = makeUnit(registry, "team");
    SurfaceOverride paint;
    paint.surface = "BODY";
    paint.albedoColor = glm::vec4(0.0f, 0.5f, 1.0f, 1.0f);
    paint.roughness = 0.2f;
    paint.emissiveColor = glm::vec3(0.0f, 0.2f, 0.0f);
    paint.emissiveStrength = 1.0f;
    registry.emplace<SurfaceOverridesComponent>(team).overrides = {paint};
    const entt::entity plain = makeUnit(registry, "plain");

    const PushConstantData before = record(registry, team, &section);
    const PushConstantData plainBefore = record(registry, plain, &section);
    const entt::entity both[] = {team, plain};
    apply(registry, {{both, red()}});
    const PushConstantData during = record(registry, team, &section);
    CHECK_MSG(near(glm::vec3(during.albedoColor), glm::vec3(before.albedoColor) * glm::vec3(2.0f, 1.0f, 0.5f)), "the override stays and the tint is over it");
    CHECK(near(glm::vec3(during.emissive), glm::vec3(before.emissive) + glm::vec3(0.25f, 0.5f, 0.75f)));
    CHECK_MSG(registry.try_get<SurfaceOverridesComponent>(plain) == nullptr, "a unit with no override gets none");

    const auto* authored = registry.try_get<SurfaceOverridesComponent>(team);
    CHECK(authored != nullptr && authored->overrides.size() == 1);
    CHECK(authored->overrides[0].surface == "BODY" && authored->overrides[0].albedoColor == paint.albedoColor);
    CHECK(authored->overrides[0].roughness == paint.roughness && authored->overrides[0].emissiveColor == paint.emissiveColor);
    CHECK(authored->overrides[0].emissiveStrength == paint.emissiveStrength);

    // The game repaints the unit while it is selected: the draw follows at once, and the end of the highlight keeps the new paint.
    registry.get<SurfaceOverridesComponent>(team).overrides[0].albedoColor = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
    registry.get<MaterialComponent>(team).albedoColor = glm::vec4(1.0f);
    CHECK(near(record(registry, team, &section).albedoColor, glm::vec4(2.0f, 0.0f, 0.0f, 1.0f)));
    apply(registry, {{both, red()}});
    CHECK(near(record(registry, team, &section).albedoColor, glm::vec4(2.0f, 0.0f, 0.0f, 1.0f)));
    Highlights::Clear(registry);
    CHECK(near(record(registry, team, &section).albedoColor, glm::vec4(1.0f, 0.0f, 0.0f, 1.0f)));
    CHECK_MSG(sameBytes(record(registry, plain, &section), plainBefore), "and the other unit is what it was");
    CHECK(registry.get<SurfaceOverridesComponent>(team).overrides[0].albedoColor == glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
    CHECK(registry.try_get<SurfaceOverridesComponent>(plain) == nullptr);
}

// ---- the set ---------------------------------------------------------------------------------------------------------------

static void testApplyStatesTheWholeSet() {
    entt::registry registry;
    const entt::entity a = makeUnit(registry, "a");
    const entt::entity b = makeUnit(registry, "b");
    const entt::entity c = makeUnit(registry, "c");

    const entt::entity selection[] = {a, b};
    const entt::entity hover[] = {b};
    apply(registry, {{selection, red()}});
    CHECK(highlighted(registry) == 2u && has(registry, a, red()) && has(registry, b, red()));
    CHECK(registry.try_get<HighlightComponent>(c) == nullptr);

    // Hover over a selected unit: the later group wins, and it is one highlight, not two laid over each other.
    apply(registry, {{selection, red()}, {hover, green()}});
    CHECK(highlighted(registry) == 2u && has(registry, a, red()) && has(registry, b, green()));
    const PushConstantData once = record(registry, b);
    apply(registry, {{selection, red()}, {hover, green()}});
    CHECK_MSG(sameBytes(record(registry, b), once), "applying it again compounds nothing");
    const entt::entity twice[] = {b, b, b};
    apply(registry, {{twice, green()}});
    CHECK(highlighted(registry) == 1u && has(registry, b, green()));
    CHECK_MSG(sameBytes(record(registry, b), once), "nor does naming it three times");
    CHECK_MSG(registry.try_get<HighlightComponent>(a) == nullptr, "what the call does not name loses its highlight");

    // The pointer leaves: the unit is still selected and shows the selection again.
    apply(registry, {{selection, red()}, {std::span<const entt::entity>{}, green()}});
    CHECK(highlighted(registry) == 2u && has(registry, b, red()));
    apply(registry, {});
    CHECK_EQ(highlighted(registry), 0u);
}

static void testAUnitIsHighlightedWithItsParts() {
    entt::registry registry;
    const entt::entity tank = makeUnit(registry, "tank");
    const entt::entity turret = makeUnit(registry, "turret");
    const entt::entity barrel = makeUnit(registry, "barrel");
    const entt::entity bystander = makeUnit(registry, "bystander");
    registry.emplace<HierarchyComponent>(turret).parent = tank;
    registry.emplace<HierarchyComponent>(barrel).parent = turret;

    const entt::entity unit[] = {tank};
    apply(registry, {{unit, red()}});
    CHECK(highlighted(registry) == 3u && has(registry, tank, red()) && has(registry, turret, red()) && has(registry, barrel, red()));
    CHECK(registry.try_get<HighlightComponent>(bystander) == nullptr);

    HighlightStyle alone = red();
    alone.withChildren = false;
    apply(registry, {{unit, alone}});
    CHECK(highlighted(registry) == 1u && has(registry, tank, red()));

    // A later group on a part wins for that part and what hangs from it.
    const entt::entity part[] = {turret};
    apply(registry, {{unit, red()}, {part, green()}});
    CHECK(has(registry, tank, red()) && has(registry, turret, green()) && has(registry, barrel, green()));

    // A switched-off part is not drawn and is not highlighted; switched on again it is, on the next call.
    registry.emplace<InactiveComponent>(turret);
    apply(registry, {{unit, red()}});
    CHECK(highlighted(registry) == 1u && has(registry, tank, red()));
    registry.remove<InactiveComponent>(turret);
    apply(registry, {{unit, red()}});
    CHECK_EQ(highlighted(registry), 3u);
}

static void testTheDeadAndTheReplacedAreNotHighlighted() {
    entt::registry registry;
    const entt::entity a = makeUnit(registry, "a");
    const entt::entity b = makeUnit(registry, "b");
    const entt::entity both[] = {a, b};
    apply(registry, {{both, red()}});

    // Destroyed while highlighted: its highlight goes with it, and the entity that reuses the slot has none.
    registry.destroy(a);
    CHECK_EQ(highlighted(registry), 1u);
    const entt::entity reused = makeUnit(registry, "reused");
    CHECK(entt::to_entity(reused) == entt::to_entity(a));
    CHECK(registry.try_get<HighlightComponent>(reused) == nullptr);
    apply(registry, {{both, red()}});
    CHECK_MSG(highlighted(registry) == 1u && has(registry, b, red()), "a dead handle and null are skipped");
    CHECK(registry.try_get<HighlightComponent>(reused) == nullptr);
    const entt::entity nothing[] = {entt::entity{entt::null}};
    apply(registry, {{nothing, red()}});
    CHECK_EQ(highlighted(registry), 0u);

    // A scene loaded over the world: the new units are not highlighted, and the old handles do nothing.
    apply(registry, {{both, red()}});
    TempFile file("test_highlight_scene.scene");
    CHECK(SceneSerializer::Serialize(registry, file.path).ok);
    CHECK(SceneSerializer::Deserialize(registry, file.path).ok);
    CHECK_EQ(highlighted(registry), 0u);
    apply(registry, {{both, red()}});
    CHECK_EQ(highlighted(registry), 0u);
    registry.clear();
    CHECK_EQ(highlighted(registry), 0u);
}

// The pulse: a function of the time alone, full at the start, lowest half a period on, and never a number a draw cannot take.
static void testThePulse() {
    HighlightStyle style;
    style.tint = glm::vec3(3.0f, 1.0f, 1.0f);
    style.glow = glm::vec3(1.0f, 0.5f, 0.0f);
    HighlightComponent steady = Highlights::At(style, 123.456);
    CHECK_MSG(near(steady.tint, style.tint) && near(steady.glow, style.glow), "no pulse asked for: steady");

    style.pulseHz = 2.0f;
    style.pulseDepth = 1.0f;
    HighlightComponent top = Highlights::At(style, 0.0);
    CHECK(near(top.tint, style.tint) && near(top.glow, style.glow));
    HighlightComponent bottom = Highlights::At(style, 0.25);   // half of the half-second period
    CHECK(near(bottom.tint, glm::vec3(1.0f)) && near(bottom.glow, glm::vec3(0.0f)));
    HighlightComponent quarter = Highlights::At(style, 0.125);
    CHECK(near(quarter.tint, glm::vec3(2.0f, 1.0f, 1.0f)) && near(quarter.glow, glm::vec3(0.5f, 0.25f, 0.0f)));
    CHECK(near(Highlights::At(style, 1000000.0).tint, style.tint));   // a whole number of periods, far from zero

    style.pulseDepth = 0.5f;
    HighlightComponent shallow = Highlights::At(style, 0.25);
    CHECK(near(shallow.tint, glm::vec3(2.0f, 1.0f, 1.0f)) && near(shallow.glow, glm::vec3(0.5f, 0.25f, 0.0f)));

    // Numbers a caller got wrong are made neutral or clamped, so no NaN reaches an instance buffer.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    HighlightStyle bad;
    bad.tint = glm::vec3(nan, -1.0f, inf);
    bad.glow = glm::vec3(-2.0f, inf, nan);
    bad.pulseHz = nan;
    bad.pulseDepth = 7.0f;
    const HighlightComponent cleaned = Highlights::At(bad, std::numeric_limits<double>::quiet_NaN());
    CHECK(near(cleaned.tint, glm::vec3(1.0f)));
    CHECK(near(cleaned.glow, glm::vec3(0.0f)));
    style.pulseHz = 2.0f;
    style.pulseDepth = 7.0f;   // more than all of the effect
    CHECK(near(Highlights::At(style, 0.25).glow, glm::vec3(0.0f)));
    style.pulseDepth = -1.0f;
    CHECK(near(Highlights::At(style, 0.25).glow, style.glow));

    // Apply takes the same function.
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "unit");
    const entt::entity one[] = {unit};
    HighlightStyle pulsing = red();
    pulsing.pulseHz = 1.0f;
    pulsing.pulseDepth = 1.0f;
    apply(registry, {{one, pulsing}}, 0.5);
    const auto* faded = registry.try_get<HighlightComponent>(unit);
    CHECK(faded != nullptr && near(faded->glow, glm::vec3(0.0f)));
    apply(registry, {{one, pulsing}}, 1.0);
    CHECK(has(registry, unit, red()));
}

// ---- nothing saved, nothing hashed ---------------------------------------------------------------------------------------

static void testNoSceneNoPrefabNoSaveAndNoHashHoldAHighlight() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity tank = makeUnit(registry, "tank", 1.0f);
    const entt::entity turret = makeUnit(registry, "turret", 2.0f);
    registry.emplace<HierarchyComponent>(turret).parent = tank;
    EntityIds::Assign(registry, tank);
    EntityIds::Assign(registry, turret);

    const std::string text = SceneSerializer::SerializeToString(registry);
    const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);   // what a save slot, undo and Play/Stop keep
    const uint64_t hash = StateHash::Compute(registry);
    TempFile prefabBefore("test_highlight_before.prefab");
    CHECK(PrefabSerializer::SavePrefab(registry, tank, prefabBefore.path).ok);

    const entt::entity unit[] = {tank};
    apply(registry, {{unit, red()}});
    CHECK_EQ(highlighted(registry), 2u);
    CHECK_MSG(SceneSerializer::SerializeToString(registry) == text, "a scene file of the highlighted world is the file of the world");
    CHECK_MSG(SceneSerializer::SerializeSnapshot(registry) == snapshot, "so is a save slot's, undo's and the Play snapshot's text");
    CHECK_MSG(StateHash::Compute(registry) == hash, "and the state hash");
    TempFile prefabAfter("test_highlight_after.prefab");
    CHECK(PrefabSerializer::SavePrefab(registry, tank, prefabAfter.path).ok);
    CHECK_MSG(readFile(prefabAfter.path) == readFile(prefabBefore.path) && !readFile(prefabAfter.path).empty(), "and a prefab");

    // The editor's duplicate is a copy made through the same codec.
    const std::vector<entt::entity> copies = EntityListCodec::CloneSubtree(registry, tank);
    CHECK_EQ(copies.size(), 2u);
    for (const entt::entity copy : copies) CHECK(registry.try_get<HighlightComponent>(copy) == nullptr);
    for (const entt::entity copy : copies) registry.destroy(copy);

    // Play then Stop: the snapshot is restored over the world.
    entt::registry restored;
    CHECK(SceneSerializer::DeserializeFromString(restored, snapshot).ok);
    CHECK_EQ(highlighted(restored), 0u);

    // Control: a change the game does make is in all of them, so these comparisons can fail.
    registry.get<TransformComponent>(tank).position.x += 1.0f;
    CHECK(SceneSerializer::SerializeToString(registry) != text);
    CHECK(SceneSerializer::SerializeSnapshot(registry) != snapshot);
    CHECK(StateHash::Compute(registry) != hash);
}

// ---- in the tick ----------------------------------------------------------------------------------------------------------

namespace {

// A layer that does what a game does with a selection: each frame it highlights the units, pulsing, and draws their health bars; each tick it notes the state hash.
struct HighlightingLayer final : EngineLayer {
    bool highlights{true};
    double seconds{0.0};
    ScreenOverlay overlay;
    std::vector<uint64_t> hashByTick;
    std::size_t mostHighlighted{0};
    std::size_t barsDrawn{0};
    CameraComponent camera;

    const char* Name() const override { return "Highlighting"; }
    void OnUpdate(entt::registry& registry, float deltaTime) override {
        seconds += deltaTime;
        if (!highlights) return;
        std::vector<entt::entity> units;
        for (const entt::entity entity : registry.view<RigidBodyComponent>()) units.push_back(entity);
        HighlightStyle style = red();
        style.pulseHz = 3.0f;
        const HighlightGroup groups[] = {{units, style}};
        Highlights::Apply(registry, groups, seconds);
        mostHighlighted = std::max(mostHighlighted, highlighted(registry));
        camera.position = glm::vec3(0.0f, 1.0f, 10.0f);
        camera.updateCameraVectors();
        overlay.Clear();
        for (const entt::entity entity : units) {
            const glm::vec3 above = registry.get<TransformComponent>(entity).position + glm::vec3(0.0f, 1.0f, 0.0f);
            SelectionDraw::HealthBar(overlay, registry, camera, UIRect{glm::vec2(0.0f), glm::vec2(1280.0f, 720.0f)}, above, 0.5f);
        }
        barsDrawn += overlay.Quads().size();
    }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const auto* clock = registry.ctx().find<SimulationClock>();
        if (clock == nullptr) return;
        if (hashByTick.size() <= clock->tick) hashByTick.resize(static_cast<std::size_t>(clock->tick) + 1, 0);
        hashByTick[static_cast<std::size_t>(clock->tick)] = StateHash::Compute(registry);
    }
};

void restHostProcess() {
    Input::IgnoreLiveDevices(false);
    Input::ClearBindings();
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
    Input::BeginTickInput();
    Input::DiscardPendingTickInput();
    Application::ClearQuitRequest();
}

struct TickRun {
    std::vector<uint64_t> hashByTick;
    uint64_t finalHash{0};
    std::size_t mostHighlighted{0};
    std::size_t barsDrawn{0};
    std::string checkpoint;
    std::string why;
};

TickRun runScene(const std::string& scene, bool highlights) {
    restHostProcess();
    LaunchOptions options;
    options.headless = true;
    options.scenePath = scene;
    options.maxFrames = 1000;
    options.fixedDelta = kStep;
    TickRun run;
    {
        SimulationHost host(options);
        auto layer = std::make_unique<HighlightingLayer>();
        layer->highlights = highlights;
        HighlightingLayer* probe = layer.get();
        host.PushLayer(std::move(layer));
        host.RunFrames(90);
        run.hashByTick = probe->hashByTick;
        run.finalHash = host.Hash();
        run.mostHighlighted = probe->mostHighlighted;
        run.barsDrawn = probe->barsDrawn;
        // What a runtime checkpoint (a save slot's Runtime block) makes of a highlighted world.
        run.checkpoint = RuntimeState::Capture(host.Registry(), run.why);
    }
    restHostProcess();
    return run;
}

}   // namespace

// Requirement: presentation only, in a running tick and with no window. A headless run that highlights every frame and one that does nothing have the same hash at every
// tick and at the end, and a runtime checkpoint of the highlighted one is taken and holds nothing of it.
static void testAHeadlessRunThatHighlightsIsTheRunThatDoesNot() {
    const std::string scene = "test_highlight_driver.scene";
    TempFile file(scene);
    {
        entt::registry source;
        EntityIds::Attach(source);
        const entt::entity floor = source.create();
        source.emplace<TagComponent>(floor, "floor");
        source.emplace<TransformComponent>(floor).position = glm::vec3(0.0f, -1.0f, 0.0f);
        source.emplace<BoxColliderComponent>(floor).size = glm::vec3(20.0f, 1.0f, 20.0f);
        EntityIds::Assign(source, floor);
        for (int i = 0; i < 3; ++i) {
            const entt::entity box = makeUnit(source, "box", static_cast<float>(i) * 1.5f);
            source.get<TransformComponent>(box).position.y = 2.0f + static_cast<float>(i);
            source.emplace<BoxColliderComponent>(box);
            source.emplace<RigidBodyComponent>(box);
            EntityIds::Assign(source, box);
        }
        CHECK(SceneSerializer::Serialize(source, scene).ok);
    }

    const TickRun quiet = runScene(scene, false);
    const TickRun lit = runScene(scene, true);
    CHECK_MSG(lit.mostHighlighted == 3u, "control: the run did highlight");
    CHECK_MSG(lit.barsDrawn > 0u, "control: and drew bars");
    CHECK(quiet.mostHighlighted == 0u && quiet.barsDrawn == 0u);
    CHECK(lit.hashByTick.size() > 30u && lit.hashByTick == quiet.hashByTick);
    CHECK(lit.finalHash == quiet.finalHash);
    CHECK_MSG(!lit.checkpoint.empty(), "a runtime checkpoint of a highlighted world is not refused: " + lit.why);
    CHECK(lit.checkpoint.find("Highlight") == std::string::npos);
    CHECK_MSG(lit.checkpoint == quiet.checkpoint, "and is the checkpoint of the quiet run");
}

// ---- the health bar -------------------------------------------------------------------------------------------------------

namespace {

CameraComponent frontCamera() {
    CameraComponent camera;
    camera.position = glm::vec3(0.0f, 0.0f, 10.0f);
    camera.yaw = -90.0f;
    camera.pitch = 0.0f;
    camera.fov = 60.0f;
    camera.aspect = 800.0f / 600.0f;
    camera.nearPlane = 0.1f;
    camera.farPlane = 100.0f;
    camera.updateCameraVectors();
    return camera;
}

// The view a window of 800 x 600 at (100, 50) shows: the HUD's scale is 600 / 1080.
const UIRect kView{glm::vec2(100.0f, 50.0f), glm::vec2(900.0f, 650.0f)};

// A quad's corners in window pixels.
glm::vec2 pixelMin(const ScreenOverlay::Quad& quad) { return kView.min + quad.min * kView.size(); }
glm::vec2 pixelMax(const ScreenOverlay::Quad& quad) { return kView.min + quad.max * kView.size(); }

}   // namespace

static void testTheHealthBarSitsWhereThePointIsSeen() {
    entt::registry registry;
    ScreenOverlay overlay;
    const CameraComponent camera = frontCamera();
    const float scale = 600.0f / 1080.0f;

    HealthBarStyle style;
    style.size = glm::vec2(72.0f, 9.0f);
    style.offset = glm::vec2(0.0f, -18.0f);
    style.border = 2.0f;
    style.fillColor = glm::vec4(0.0f, 1.0f, 0.0f, 1.0f);
    style.trackColor = glm::vec4(0.0f, 0.0f, 0.0f, 0.5f);

    // The origin is seen in the middle of the view.
    CHECK(SelectionDraw::HealthBar(overlay, registry, camera, kView, glm::vec3(0.0f), 0.5f, style));
    CHECK_EQ(overlay.Quads().size(), 2u);
    if (overlay.Quads().size() != 2u) return;
    const glm::vec2 centre(500.0f, 350.0f - 18.0f * scale);
    const glm::vec2 half = glm::vec2(72.0f, 9.0f) * scale * 0.5f;
    const ScreenOverlay::Quad& track = overlay.Quads()[0];
    const ScreenOverlay::Quad& fill = overlay.Quads()[1];
    CHECK(near(pixelMin(track), centre - half));
    CHECK(near(pixelMax(track), centre + half));
    CHECK(near(track.color, style.trackColor) && track.texture.empty());
    const glm::vec2 inner(2.0f * scale);
    CHECK(near(pixelMin(fill), centre - half + inner));
    CHECK_MSG(near(pixelMax(fill), glm::vec2(pixelMin(fill).x + 68.0f * scale * 0.5f, centre.y + half.y - inner.y)), "half the inside, from the left");
    CHECK(near(fill.color, style.fillColor) && fill.texture.empty());

    // A point one unit up is higher on the screen, by the projection: tan(30 degrees) * 10 units is half the view's height.
    overlay.Clear();
    CHECK(SelectionDraw::HealthBar(overlay, registry, camera, kView, glm::vec3(0.0f, 1.0f, 0.0f), 1.0f, style));
    if (overlay.Quads().size() != 2u) return;
    const float up = 1.0f / (std::tan(glm::radians(30.0f)) * 10.0f) * 300.0f;
    CHECK(std::abs((pixelMin(overlay.Quads()[0]).y + pixelMax(overlay.Quads()[0]).y) * 0.5f - (centre.y - up)) < 1e-3f);
    CHECK(std::abs(pixelMax(overlay.Quads()[1]).x - pixelMin(overlay.Quads()[1]).x - 68.0f * scale) < 1e-3f);

    // Full, over full, empty, below empty and nothing at all.
    for (const auto& [fraction, width] : std::array<std::pair<float, float>, 4>{{{1.0f, 68.0f}, {4.0f, 68.0f}, {0.25f, 17.0f}, {2.0f / 17.0f, 8.0f}}}) {
        overlay.Clear();
        CHECK(SelectionDraw::HealthBar(overlay, registry, camera, kView, glm::vec3(0.0f), fraction, style));
        CHECK_EQ(overlay.Quads().size(), 2u);
        if (overlay.Quads().size() != 2u) return;
        CHECK(std::abs(pixelMax(overlay.Quads()[1]).x - pixelMin(overlay.Quads()[1]).x - width * scale) < 1e-3f);
    }
    for (const float empty : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN()}) {
        overlay.Clear();
        CHECK(SelectionDraw::HealthBar(overlay, registry, camera, kView, glm::vec3(0.0f), empty, style));
        CHECK_MSG(overlay.Quads().size() == 1u, "an empty bar is its track");
    }

    // A border as wide as half the bar leaves nothing to fill.
    style.border = 4.5f;
    overlay.Clear();
    CHECK(SelectionDraw::HealthBar(overlay, registry, camera, kView, glm::vec3(0.0f), 1.0f, style));
    CHECK_EQ(overlay.Quads().size(), 1u);
}

static void testTheHealthBarIsNotDrawnWhereThereIsNothingToSee() {
    entt::registry registry;
    ScreenOverlay overlay;
    const CameraComponent camera = frontCamera();
    CHECK(!SelectionDraw::HealthBar(overlay, registry, camera, kView, glm::vec3(0.0f, 0.0f, 20.0f), 1.0f));   // behind the camera
    CHECK(!SelectionDraw::HealthBar(overlay, registry, camera, kView, glm::vec3(0.0f, 0.0f, -200.0f), 1.0f));  // beyond the far plane
    CHECK(!SelectionDraw::HealthBar(overlay, registry, camera, UIRect{}, glm::vec3(0.0f), 1.0f));              // no view
    CHECK(!SelectionDraw::HealthBar(overlay, registry, camera, kView, glm::vec3(std::numeric_limits<float>::quiet_NaN()), 1.0f));

    CameraComponent flat = camera;
    flat.projection = CameraComponent::Projection::Orthographic;
    CHECK(!SelectionDraw::HealthBar(overlay, registry, flat, kView, glm::vec3(0.0f, 0.0f, 20.0f), 1.0f));      // behind an orthographic camera too

    registry.ctx().emplace<UICanvas::UIHudSettings>().visible = false;
    CHECK_MSG(!SelectionDraw::HealthBar(overlay, registry, camera, kView, glm::vec3(0.0f), 1.0f), "a hidden HUD has no bars");
    CHECK(overlay.Empty());
    registry.ctx().get<UICanvas::UIHudSettings>().visible = true;
    CHECK(SelectionDraw::HealthBar(overlay, registry, camera, kView, glm::vec3(0.0f), 1.0f));
    CHECK_EQ(overlay.Quads().size(), 2u);
    CHECK_MSG(registry.storage<entt::entity>().free_list() == 0u, "a bar makes no entity");
}

static void runTests() {
    testWithoutAHighlightTheRecordIsWhatItWas();
    testALitDrawIsTintedAndGlows();
    testAnUnlitDrawTakesTheGlowInItsColour();
    testASpriteIsTintedInItsBaseAndUnderItsLights();
    testAnEmissiveMappedUnitTakesTheGlowInItsEmissionAndTheTintInItsAlbedo();
    testASurfaceShadersDrawIsLeftAlone();
    testAuthoredOverridesAreReadAndNeverWritten();
    testApplyStatesTheWholeSet();
    testAUnitIsHighlightedWithItsParts();
    testTheDeadAndTheReplacedAreNotHighlighted();
    testThePulse();
    testNoSceneNoPrefabNoSaveAndNoHashHoldAHighlight();
    testAHeadlessRunThatHighlightsIsTheRunThatDoesNot();
    testTheHealthBarSitsWhereThePointIsSeen();
    testTheHealthBarIsNotDrawnWhereThereIsNothingToSee();
}

TEST_MAIN("test_highlight", 100)
