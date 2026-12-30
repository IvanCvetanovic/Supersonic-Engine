// Regression tests for scene persistence.
//
// Deserialize used to read the file into a string it never looked at, wipe the
// registry, and fabricate three hardcoded entities while reporting success.
// Loading a scene destroyed the user's work and everything in the save file.

#include "TestHarness.hpp"
#include "core/Json.hpp"
#include "core/AssetDatabase.hpp"
#include "core/SceneSerializer.hpp"
#include "core/StateHash.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/ComponentCodec.hpp"
#include "core/AssetVersion.hpp"
#include "core/MaterialLibrary.hpp"
#include "core/AtomicFile.hpp"
#include "platform/UserFile.hpp"
#include "core/FiniteNumbers.hpp"
#include "core/GlobalState.hpp"
#include "core/Log.hpp"
#include "core/CameraFollow.hpp"
#include "core/Components.hpp"
#include "core/NineSliceSystem.hpp"
#include "core/ParticleSystem.hpp"
#include "core/EntityIds.hpp"
#include "core/EntityListCodec.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/RenderSettings.hpp"
#include "core/TransformSystem.hpp"

#include <array>
#include <limits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <locale>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace Supersonic;

static const std::string kScene = "test_scene_tmp.scene";
static const std::string kPrefab = "test_prefab_tmp.prefab";

static void testJsonRoundTrip() {
    const std::string text = R"({"a": 1.5, "b": "hi", "c": [1, 2, 3], "d": true, "e": null})";
    Json::Value root;
    std::string error;

    CHECK_MSG(Json::Parse(text, root, error), error);
    CHECK(root.IsObject());
    CHECK_NEAR(root["a"].AsFloat(), 1.5f);
    CHECK(root["b"].AsString() == "hi");
    CHECK_EQ(root["c"].AsArray().size(), size_t{3});
    CHECK(root["d"].AsBool());
    CHECK_MSG(!root.Has("missing"), "absent keys must report absent");
    CHECK_NEAR(root["missing"].AsFloat(42.0f), 42.0f);
}

static void testJsonRejectsGarbage() {
    Json::Value root;
    std::string error;
    CHECK(!Json::Parse("{\"a\": }", root, error));
    CHECK(!Json::Parse("{\"a\": 1,", root, error));
    CHECK(!Json::Parse("not json at all", root, error));
}

static void testTagEscaping() {
    // A tag is free-form text typed into the Inspector. Writing it raw produced
    // unparseable files the moment someone used a quote, and let a crafted tag
    // inject document structure.
    const std::string nasty = R"(My "Best" Cube\ , "Transform": {)";

    const std::string doc = "{\"Tag\": \"" + Json::Escape(nasty) + "\"}";
    Json::Value root;
    std::string error;

    CHECK_MSG(Json::Parse(doc, root, error), "escaped tag must round-trip: " + error);
    CHECK_MSG(root["Tag"].AsString() == nasty, "tag must survive escaping unchanged");
}

static void testSceneRoundTrip() {
    entt::registry source;

    const auto cube = source.create();
    source.emplace<TagComponent>(cube, R"(Weird "Name" \ Cube)");
    auto& transform = source.emplace<TransformComponent>(cube);
    transform.position = glm::vec3(1.0f, 2.0f, 3.0f);
    transform.rotation = glm::vec3(0.1f, 0.2f, 0.3f);
    transform.scale = glm::vec3(2.0f, 2.0f, 2.0f);
    source.emplace<MeshComponent>(cube, "Sphere", "", 0u, 0u);
    auto& material = source.emplace<MaterialComponent>(cube);
    material.roughness = 0.25f;
    material.metallic = 0.75f;
    material.ormTexturePath = "assets/textures/worn_orm.png";
    // ZERO on purpose: it is the load-bearing value and it is also what a
    // "default when absent" bug hands back as 1.0, so it discriminates.
    material.occlusionStrength = 0.0f;
    source.emplace<RenderableComponent>(cube);

    const auto light = source.create();
    source.emplace<TagComponent>(light, "Sun");
    auto& lightComp = source.emplace<LightComponent>(light);
    lightComp.intensity = 3.25f;

    const auto speaker = source.create();
    source.emplace<TagComponent>(speaker, "Speaker");
    auto& audio = source.emplace<AudioSourceComponent>(speaker);
    audio.soundFile = "assets/audio/ambient.wav";
    audio.volume = 0.42f;
    audio.pitch = 1.25f;
    audio.loop = false;
    audio.referenceDistance = 2.5f;
    audio.maxDistance = 66.0f;

    const auto saved = SceneSerializer::Serialize(source, kScene);
    CHECK_MSG(saved.ok, saved.message);

    entt::registry loaded;
    const auto result = SceneSerializer::Deserialize(loaded, kScene);
    CHECK_MSG(result.ok, result.message);

    size_t count = 0;
    bool foundCube = false;
    bool foundLight = false;
    bool foundAudio = false;

    for (auto entity : loaded.view<entt::entity>()) {
        ++count;
        const auto* tag = loaded.try_get<TagComponent>(entity);
        if (!tag) continue;

        if (tag->tag == R"(Weird "Name" \ Cube)") {
            foundCube = true;
            const auto* t = loaded.try_get<TransformComponent>(entity);
            CHECK(t != nullptr);
            if (t) {
                CHECK_NEAR(t->position.x, 1.0f);
                CHECK_NEAR(t->position.z, 3.0f);
                CHECK_NEAR(t->rotation.y, 0.2f);
                CHECK_NEAR(t->scale.y, 2.0f);
            }
            const auto* m = loaded.try_get<MeshComponent>(entity);
            CHECK(m != nullptr);
            if (m) CHECK_MSG(m->primitiveType == "Sphere", "mesh type must survive a round trip");

            const auto* mat = loaded.try_get<MaterialComponent>(entity);
            CHECK(mat != nullptr);
            if (mat) CHECK_NEAR(mat->metallic, 0.75f);
            // The newest texture slot, and the one a writer is likeliest to
            // have been forgotten in: a scene would then reload with the
            // constants it authored and none of the variation on top.
            if (mat) CHECK_MSG(mat->ormTexturePath == "assets/textures/worn_orm.png",
                               mat->ormTexturePath);
            // And the number that decides whether the map's red channel is
            // occlusion at all. A reload that quietly restored the 1.0 default
            // would put the black-surface bug back on every glTF-imported
            // material the importer had set this to zero on.
            if (mat) CHECK_NEAR(mat->occlusionStrength, 0.0f);

            CHECK(loaded.all_of<RenderableComponent>(entity));
        } else if (tag->tag == "Sun") {
            foundLight = true;
            const auto* l = loaded.try_get<LightComponent>(entity);
            CHECK(l != nullptr);
            if (l) CHECK_NEAR(l->intensity, 3.25f);
        } else if (tag->tag == "Speaker") {
            foundAudio = true;
            // Audio sources were originally left out of the writer entirely, so
            // a save/load round trip silently dropped every one of them.
            const auto* a = loaded.try_get<AudioSourceComponent>(entity);
            CHECK(a != nullptr);
            if (a) {
                CHECK_MSG(a->soundFile == "assets/audio/ambient.wav", "clip path must survive");
                CHECK_NEAR(a->volume, 0.42f);
                CHECK_NEAR(a->pitch, 1.25f);
                CHECK_MSG(!a->loop, "loop flag must survive");
                CHECK_NEAR(a->referenceDistance, 2.5f);
                CHECK_NEAR(a->maxDistance, 66.0f);
            }
        }
    }

    CHECK_EQ(count, size_t{3});
    CHECK_MSG(foundCube, "the cube must come back with its data");
    CHECK_MSG(foundLight, "the light must come back with its data");
    CHECK_MSG(foundAudio, "the audio source must come back with its data");

    std::remove(kScene.c_str());
}

static void testDeletedEntitiesDoNotBreakJson() {
    // storage<entt::entity>().size() counts released entities under EnTT's
    // swap_only policy, so the trailing-comma guard was comparing against the
    // wrong total and emitted invalid JSON.
    entt::registry registry;
    std::vector<entt::entity> created;
    for (int i = 0; i < 5; ++i) {
        const auto e = registry.create();
        registry.emplace<TagComponent>(e, "E" + std::to_string(i));
        created.push_back(e);
    }
    registry.destroy(created[1]);
    registry.destroy(created[3]);

    const auto saved = SceneSerializer::Serialize(registry, kScene);
    CHECK_MSG(saved.ok, saved.message);

    entt::registry loaded;
    const auto result = SceneSerializer::Deserialize(loaded, kScene);
    CHECK_MSG(result.ok, "file must still be valid JSON after deletions: " + result.message);

    size_t count = 0;
    for (auto entity : loaded.view<entt::entity>()) { (void)entity; ++count; }
    CHECK_EQ(count, size_t{3});

    std::remove(kScene.c_str());
}

static void testMalformedSceneLeavesRegistryIntact() {
    // The single most destructive behaviour in the old implementation: it
    // cleared the registry before looking at the file.
    {
        std::ofstream f(kScene);
        f << "{ this is not valid json";
    }

    entt::registry registry;
    const auto keep = registry.create();
    registry.emplace<TagComponent>(keep, "Precious");

    const auto result = SceneSerializer::Deserialize(registry, kScene);
    CHECK_MSG(!result.ok, "a malformed scene must report failure");

    size_t count = 0;
    for (auto entity : registry.view<entt::entity>()) { (void)entity; ++count; }
    CHECK_MSG(count == 1, "a failed load must NOT destroy the existing scene");

    std::remove(kScene.c_str());
}

static void testMissingSceneReportsFailure() {
    entt::registry registry;
    const auto result = SceneSerializer::Deserialize(registry, "no_such_scene_98765.scene");
    CHECK_MSG(!result.ok, "loading a missing file must fail");
}

static void testSerializeCreatesParentDirectory() {
    const std::string nested = "test_tmp_dir/inner/scene.scene";
    entt::registry registry;
    registry.emplace<TagComponent>(registry.create(), "A");

    const auto saved = SceneSerializer::Serialize(registry, nested);
    CHECK_MSG(saved.ok, "saving must create missing parent directories: " + saved.message);
    CHECK(std::filesystem::exists(nested));

    std::error_code ec;
    std::filesystem::remove_all("test_tmp_dir", ec);
}

static void testPrefabRoundTrip() {
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Turret");
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = glm::vec3(4.0f, 5.0f, 6.0f);
    registry.emplace<MeshComponent>(entity, "Sphere", "", 0u, 0u);
    auto& box = registry.emplace<BoxColliderComponent>(entity);
    box.size = glm::vec3(3.0f, 1.0f, 2.0f);
    registry.emplace<RenderableComponent>(entity);

    const auto saved = PrefabSerializer::SavePrefab(registry, entity, kPrefab);
    CHECK_MSG(saved.ok, saved.message);

    SerializationResult loadResult;
    const auto clone = PrefabSerializer::InstantiatePrefab(registry, kPrefab, &loadResult);
    CHECK_MSG(loadResult.ok, loadResult.message);
    CHECK(clone != entt::null);

    if (clone != entt::null) {
        CHECK(registry.get<TagComponent>(clone).tag == "Turret");
        CHECK_NEAR(registry.get<TransformComponent>(clone).position.y, 5.0f);
        CHECK(registry.get<MeshComponent>(clone).primitiveType == "Sphere");
        CHECK_NEAR(registry.get<BoxColliderComponent>(clone).size.x, 3.0f);
    }

    std::remove(kPrefab.c_str());
}
// The two bursts of the fully loaded emitter (a braced list has commas a macro argument cannot hold).
static const EmitterBurst kLoadedBurstA{0.5f, 20u, 3u, 0.25f};
static const EmitterBurst kLoadedBurstB{2.0f, 5u, 1u, 0.1f};



// Builds one entity carrying every component the engine serialises.
//
// ADD NEW COMPONENTS HERE. Both prefab tests below draw their coverage from
// this builder: the key-set comparison can only report a component that one
// writer emits and the other does not, and a component absent from this entity
// is emitted by neither.
static entt::entity makeFullyLoadedEntity(entt::registry& registry) {
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Turret");

    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = glm::vec3(4.0f, 5.0f, 6.0f);
    transform.rotation = glm::vec3(0.0f, 90.0f, 0.0f);
    transform.scale = glm::vec3(2.0f, 2.0f, 2.0f);

    registry.emplace<MeshComponent>(entity, "Sphere", "", 0u, 0u);
    registry.emplace<RenderableComponent>(entity);

    auto& material = registry.emplace<MaterialComponent>(entity);
    material.albedoColor = glm::vec4(0.9f, 0.2f, 0.1f, 1.0f);
    material.albedoTexturePath = "assets/textures/turret.png";
    material.metallic = 0.75f;
    material.roughness = 0.25f;
    material.alphaCutoff = 0.35f;

    auto& light = registry.emplace<LightComponent>(entity);
    light.type = 1;
    light.intensity = 3.5f;
    light.range = 12.0f;
    light.ambient = glm::vec3(0.2f, 0.3f, 0.5f);
    light.ambientGround = glm::vec3(0.4f, 0.2f, 0.1f);
    light.innerAngle = 0.21f;
    light.outerAngle = 0.44f;
    light.castsShadow = false;

    // Every field away from its default, so a value the reader defaults instead
    // of reading shows up as a difference.
    auto& light2D = registry.emplace<Light2DComponent>(entity);
    light2D.color = glm::vec3(1.0f, 0.5f, 0.1f);
    light2D.intensity = 3.0f;
    light2D.range = 6.0f;
    light2D.height = 0.12f;
    light2D.layers = 0b10;
    light2D.enabled = false;

    auto& camera = registry.emplace<CameraComponent>(entity);
    camera.fov = 72.0f;
    camera.farPlane = 500.0f;

    auto& script = registry.emplace<ScriptComponent>(entity);
    script.scriptName = "OscillatorScript";
    script.isEnabled = false;

    auto& audio = registry.emplace<AudioSourceComponent>(entity);
    audio.soundFile = "assets/audio/turret.wav";
    audio.volume = 0.35f;
    audio.loop = false;
    audio.maxDistance = 77.0f;

    registry.emplace<AudioListenerComponent>(entity).isPrimary = false;

    auto& animator = registry.emplace<AnimatorComponent>(entity);
    animator.clipName = "Fire";
    animator.speed = 1.75f;
    animator.loop = false;
    animator.blendDuration = 0.6f;

    auto& body = registry.emplace<RigidBodyComponent>(entity);
    body.mass = 12.0f;
    body.useGravity = false;
    body.restitution = 0.85f;
    body.friction = 1.2f;
    body.linearDamping = 0.25f;
    body.angularVelocity = glm::vec3(0.0f, 3.5f, 0.0f);
    body.freezeRotation = true;
    body.lockPosition = glm::bvec3(false, false, true);
    body.lockRotation = glm::bvec3(true, true, false);
    body.integrateAfterSolve = true;

    // Ignored by the solver on an entity that has a rigid body, but the codec
    // does not care whose it is: it has to come back either way.
    auto& surface = registry.emplace<PhysicsMaterialComponent>(entity);
    surface.friction = 0.9f;
    surface.restitution = 0.05f;

    auto& box = registry.emplace<BoxColliderComponent>(entity);
    box.size = glm::vec3(3.0f, 1.0f, 2.0f);
    box.isTrigger = true;

    registry.emplace<SphereColliderComponent>(entity).radius = 4.25f;

    auto& capsule = registry.emplace<CapsuleColliderComponent>(entity);
    capsule.radius = 0.35f;
    capsule.height = 1.85f;
    capsule.center = glm::vec3(0.0f, 0.9f, 0.0f);

    auto& joint = registry.emplace<JointComponent>(entity);
    joint.type = JointComponent::Type::Hinge;
    joint.anchor = glm::vec3(-0.5f, 0.25f, 0.0f);
    joint.connectedAnchor = glm::vec3(1.5f, 0.0f, -2.0f);
    joint.axis = glm::vec3(0.0f, 0.0f, 1.0f);
    joint.connectedAxis = glm::vec3(0.0f, 0.0f, -1.0f);
    joint.distance = 3.25f;
    joint.rope = true;
    joint.stiffness = 0.45f;
    joint.useLimit = true;
    joint.minAngle = -0.75f;
    joint.maxAngle = 1.25f;
    auto& probe = registry.emplace<ReflectionProbeComponent>(entity);
    probe.halfExtent = glm::vec3(3.5f, 1.25f, 8.0f);
    probe.hdriPath = "assets/env/room.hdr";
    probe.intensity = 2.25f;

    joint.useSpring = true;
    joint.springFrequency = 3.25f;
    joint.springDamping = 0.65f;
    joint.springRestAngle = -0.4f;
    joint.useMotor = true;
    joint.motorSpeed = -3.5f;
    joint.maxMotorTorque = 42.0f;
    joint.breakForce = 250.0f;
    joint.breakTorque = 17.5f;
    joint.broken = true;

    auto& terrain = registry.emplace<HeightfieldColliderComponent>(entity);
    terrain.width = 33;
    terrain.depth = 17;
    terrain.heightScale = 1.75f;
    terrain.thickness = 9.5f;

    auto& hud = registry.emplace<UITextComponent>(entity);
    hud.text = "Ammo 12/30";
    hud.anchor = UIAnchor::BottomRight;
    hud.offset = glm::vec2(48.0f, 32.0f);
    hud.fontSize = 44.0f;
    hud.shadow = false;
    hud.align = UITextComponent::Align::Right;
    hud.worldSpace = true;   // S13: a flag every save used to lose
    hud.font = "body";       // S13: a named face (core/UIFonts.hpp)

    // S13: a picture named by path. The handle is runtime, set here on purpose: the round trip must NOT bring it back.
    auto& icon = registry.emplace<UIImageComponent>(entity);
    icon.path = "assets/ui/icon_sword.png";
    icon.anchor = UIAnchor::TopRight;
    icon.offset = glm::vec2(10.0f, 12.0f);
    icon.size = glm::vec2(96.0f, 48.0f);
    icon.uvMin = glm::vec2(0.25f, 0.5f);
    icon.uvMax = glm::vec2(0.75f, 1.0f);
    icon.tint = glm::vec4(1.0f, 0.5f, 0.25f, 0.75f);
    icon.cornerRadius = 6.0f;
    icon.border = UIImageComponent::Border{4.0f, 5.0f, 6.0f, 7.0f};
    icon.textureSize = glm::vec2(64.0f, 32.0f);
    icon.visible = false;
    icon.texture = 123456;

    auto& bar = registry.emplace<UIPanelComponent>(entity);
    bar.anchor = UIAnchor::TopCenter;
    bar.size = glm::vec2(480.0f, 24.0f);
    bar.fill = 0.35f;
    bar.drawTrack = true;
    bar.cornerRadius = 12.0f;
    bar.blocksGame = true;   // S14: not the default (a panel is decoration), so the key is in the file

    auto& menuButton = registry.emplace<UIButtonComponent>(entity);
    menuButton.label = "Resume";
    menuButton.anchor = UIAnchor::MiddleLeft;
    menuButton.size = glm::vec2(220.0f, 48.0f);
    menuButton.fontSize = 26.0f;
    menuButton.font = "title";
    menuButton.enabled = false;
    menuButton.blocksGame = false;   // S14: not the default (a button takes the game's tap), so the key is in the file

    auto& nameBox = registry.emplace<UITextFieldComponent>(entity);
    nameBox.text = "Ivan";
    nameBox.placeholder = "Who is playing?";
    nameBox.anchor = UIAnchor::BottomCenter;
    nameBox.size = glm::vec2(420.0f, 52.0f);
    nameBox.fontSize = 30.0f;
    nameBox.font = "mono";
    nameBox.maxLength = 12;
    nameBox.enabled = false;
    nameBox.blocksGame = false;   // S14
    // Runtime state, set here on purpose: the round trip must NOT bring it
    // back. A field saved mid-edit would come back focused, with a caret in
    // the middle of a name nobody is typing.
    nameBox.focused = true;
    nameBox.submitted = true;

    // S14: a skin on the button, and a toggle and a slider, every authored field away from its default. The runtime state set beside them (hover, press, the change
    // latch, the drag) must NOT come back.
    menuButton.skin.normal = "assets/ui/btn_normal.png";
    menuButton.skin.hover = "assets/ui/btn_hover.png";
    menuButton.skin.pressed = "assets/ui/btn_pressed.png";
    menuButton.skin.disabled = "assets/ui/btn_disabled.png";
    menuButton.skin.focused = "assets/ui/btn_focused.png";
    menuButton.skin.border = UIImageComponent::Border{6.0f, 7.0f, 8.0f, 9.0f};
    menuButton.skin.textureSize = glm::vec2(48.0f, 40.0f);

    auto& subtitles = registry.emplace<UIToggleComponent>(entity);
    subtitles.label = "Subtitles";
    subtitles.anchor = UIAnchor::TopRight;
    subtitles.offset = glm::vec2(-12.0f, 34.0f);
    subtitles.size = glm::vec2(280.0f, 44.0f);
    subtitles.fontSize = 22.0f;
    subtitles.font = "mono";
    subtitles.checked = true;
    subtitles.group = 3;
    subtitles.boxColor = glm::vec4(0.1f, 0.2f, 0.3f, 0.4f);
    subtitles.hoverColor = glm::vec4(0.5f, 0.6f, 0.7f, 0.8f);
    subtitles.pressColor = glm::vec4(0.9f, 0.8f, 0.7f, 0.6f);
    subtitles.checkColor = glm::vec4(0.25f, 0.5f, 0.75f, 1.0f);
    subtitles.textColor = glm::vec4(0.3f, 0.2f, 0.1f, 0.9f);
    subtitles.onImage = "assets/ui/box_on.png";
    subtitles.offImage = "assets/ui/box_off.png";
    subtitles.enabled = false;
    subtitles.visible = false;
    subtitles.blocksGame = false;
    subtitles.hovered = true;
    subtitles.pressed = true;
    subtitles.changedPending = true;
    subtitles.changedThisTick = true;

    auto& volume = registry.emplace<UISliderComponent>(entity);
    volume.value = 0.75f;
    volume.minValue = -1.0f;
    volume.maxValue = 3.0f;
    volume.step = 0.25f;
    volume.horizontal = false;
    volume.anchor = UIAnchor::MiddleRight;
    volume.offset = glm::vec2(-20.0f, 5.0f);
    volume.size = glm::vec2(40.0f, 300.0f);
    volume.trackColor = glm::vec4(0.1f, 0.1f, 0.2f, 0.3f);
    volume.fillColor = glm::vec4(0.4f, 0.5f, 0.6f, 0.7f);
    volume.handleColor = glm::vec4(0.8f, 0.9f, 1.0f, 0.5f);
    volume.handleHoverColor = glm::vec4(0.6f, 0.4f, 0.2f, 1.0f);
    volume.trackImage = "assets/ui/track.png";
    volume.fillImage = "assets/ui/fill.png";
    volume.handleImage = "assets/ui/handle.png";
    volume.enabled = false;
    volume.visible = false;
    volume.blocksGame = false;
    volume.hovered = true;
    volume.dragging = true;
    volume.grabOffset = 9.0f;
    volume.lastPointer = glm::vec2(4.0f, 5.0f);
    volume.changedPending = true;
    volume.changedThisTick = true;

    auto& emitter = registry.emplace<ParticleEmitterComponent>(entity);
    emitter.maxParticles = 512u;
    emitter.emitRate = 33.0f;
    emitter.particleSize = 0.5f;
    // X6: every authored key off its default, so the scene, the prefab and the undo step have each to carry all of them.
    emitter.seed = 424242u;
    emitter.shape = EmitterShape::Cone;
    emitter.shapeSize = glm::vec3(1.5f, 2.5f, 3.5f);
    emitter.shapeShell = true;
    emitter.coneAngle = 33.0f;
    emitter.direction = EmitterDirection::Spread;
    emitter.directionAxis = glm::vec3(1.0f, 0.0f, 0.0f);
    emitter.speedMin = 0.5f;
    emitter.speedMax = 4.5f;
    emitter.duration = 3.5f;
    emitter.loop = false;
    emitter.prewarm = true;
    emitter.playOnAwake = false;
    emitter.bursts = {kLoadedBurstA, kLoadedBurstB};
    emitter.texturePath = "assets/textures/uv_grid.png";
    emitter.atlasColumns = 8;
    emitter.atlasRows = 4;
    emitter.frameOverLife = true;
    emitter.blend = MaterialComponent::BlendMode::Additive;
    emitter.unlit = true;

    // Switched off (card S5): an authored tag that the scene, a prefab and an undo step must all carry ("Active": false).
    registry.emplace<InactiveComponent>(entity);

    // Kept when the game switches scene (card S19, step 3): the same kind of authored tag, written as "PersistOnLoad": true and only when set.
    registry.emplace<PersistOnLoadComponent>(entity);

    // Interpolated (card S17, step 4): the opt-in and its one authored number. The runtime fields are set too, to show they are not carried.
    auto& interpolated = registry.emplace<InterpolatedTransformComponent>(entity);
    interpolated.teleportDistance = 7.5f;
    interpolated.captured = true;
    interpolated.snapPending = true;
    interpolated.previousPosition = glm::vec3(9.0f, 9.0f, 9.0f);

    return entity;
}

// The failure this is here to catch is silent: a prefab that comes back looking
// fine but missing whatever the prefab writer never learned about. Rather than
// list the components by hand - which is exactly the enumeration that fell out
// of date - compare against what the scene writer emits for the same entity.
// Any component added to one path and not the other fails here.
//
// Both paths call ComponentCodec today, so this cannot fail as written. It is
// here for the day someone re-forks the writer "just for prefabs", which is
// exactly how the two formats diverged the first time.
static void testPrefabCarriesEverythingASceneDoes() {
    entt::registry registry;
    const auto entity = makeFullyLoadedEntity(registry);

    const auto saved = PrefabSerializer::SavePrefab(registry, entity, kPrefab);
    CHECK_MSG(saved.ok, saved.message);

    std::ifstream in(kPrefab);
    std::stringstream buffer;
    buffer << in.rdbuf();
    in.close();

    Json::Value prefab;
    std::string error;
    CHECK_MSG(Json::Parse(buffer.str(), prefab, error), error);

    Json::Value scene;
    CHECK_MSG(Json::Parse(SceneSerializer::SerializeToString(registry), scene, error), error);
    const auto& sceneEntities = scene["Entities"].AsArray();
    CHECK(sceneEntities.size() == 1);

    if (sceneEntities.size() == 1) {
        for (const auto& [key, value] : sceneEntities[0].AsObject()) {
            // Parent is an index into a scene's entity array; a standalone
            // prefab has nothing to index into, so it is the one exception.
            if (key == "Parent") continue;
            CHECK_MSG(prefab.Has(key),
                      "a scene stores \"" + key + "\" but a prefab of the same entity does not");
        }
    }

    std::remove(kPrefab.c_str());
}

// And the values have to survive, not just the keys.
// ---- Asset identity, through the serialiser --------------------------------
//
// test_assetdatabase proves the identities. This proves the thing the README
// actually described: somebody renames a texture in Explorer, and the scene
// that referenced it still finds it.

static std::string readWholeFile(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) return {};
    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

static void testASceneFollowsARenamedTexture() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "supersonic_scene_identity_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "textures", ec);

    const fs::path before = root / "textures" / "floor_tiles.png";
    {
        std::ofstream file(before, std::ios::binary);
        file << "the same pixels either way";
    }

    // The database is process-wide, so a case that leaves entries behind
    // changes what every later case in this binary resolves. Cleared at both
    // ends deliberately rather than left to the order the suite happens to run
    // in.
    auto& database = AssetDatabase::Instance();
    database.Clear();
    const auto imported = database.Import(root.generic_string());
    CHECK(imported.ok);
    CHECK_EQ(imported.minted, size_t{1});

    const std::string beforePath = AssetDatabase::NormalisePath(before.generic_string());
    const std::string guid = database.GuidForPath(beforePath);
    CHECK_EQ(guid.size(), size_t{32});

    // A scene that names it.
    const std::string scenePath = "test_identity_scene_tmp.scene";
    {
        entt::registry registry;
        const auto entity = registry.create();
        registry.emplace<TagComponent>(entity, "Floor");
        registry.emplace<TransformComponent>(entity);
        auto& material = registry.emplace<MaterialComponent>(entity);
        material.albedoTexturePath = beforePath;
        CHECK(SceneSerializer::Serialize(registry, scenePath).ok);
    }

    // The identity goes in the FILE, next to the path. Both, because the path
    // is what makes the file readable and is the migration story for every
    // scene written before any of this existed.
    const std::string written = readWholeFile(scenePath);
    CHECK_MSG(written.find(guid) != std::string::npos,
              "the saved scene carries the texture's identity");
    CHECK_MSG(written.find("floor_tiles.png") != std::string::npos,
              "and still says which file that was, in words");

    // The rename, and the re-import that carries the identity across.
    const fs::path after = root / "textures" / "stone_tiles.png";
    fs::rename(before, after, ec);
    CHECK_MSG(!ec, "the fixture has to actually rename the file");

    const auto reimported = database.Import(root.generic_string());
    CHECK_EQ(reimported.adopted, size_t{1});

    // And now the whole point.
    const std::string afterPath = AssetDatabase::NormalisePath(after.generic_string());
    database.ResetStats();

    entt::registry loaded;
    CHECK(SceneSerializer::Deserialize(loaded, scenePath).ok);

    int checked = 0;
    for (auto entity : loaded.view<MaterialComponent>()) {
        const auto& material = loaded.get<MaterialComponent>(entity);
        CHECK_MSG(material.albedoTexturePath == afterPath,
                  "a scene saved before the rename finds the texture at its new name");
        ++checked;
    }
    CHECK_EQ(checked, 1);

    // BY IDENTITY. Without this the test would also pass if the fallback path
    // happened to be right, which is exactly the case it exists to rule out.
    //
    // The counters are reset by the load itself, so these belong to this scene
    // and nothing before it.
    CHECK_MSG(database.stats().byGuid >= 1,
              "and it got there by identity rather than by the saved path");
    CHECK_EQ(database.stats().unresolved, size_t{0});

    // The other half of the same claim: an identity nothing answers to is
    // COUNTED. Without this, "unresolved == 0" above says nothing, because a
    // counter that never moves is always zero.
    database.Clear();
    entt::registry orphaned;
    CHECK(SceneSerializer::Deserialize(orphaned, scenePath).ok);
    CHECK_MSG(database.stats().unresolved == 1,
              "with the database emptied, the scene's identity resolves to nothing "
              "and that is recorded rather than passed over");
    CHECK_MSG(database.stats().byGuid == 0, "and it is not counted as a hit");

    std::remove(scenePath.c_str());
    fs::remove_all(root, ec);
    database.Clear();
}

static void testAnUnimportedProjectSerialisesExactlyAsItAlwaysDid() {
    // The migration story, and the reason nothing had to be converted: with no
    // identities anywhere, the writer emits the same file it always emitted and
    // the reader resolves every reference by its path.
    AssetDatabase::Instance().Clear();

    const std::string path = "test_no_identity_tmp.scene";
    {
        entt::registry registry;
        const auto entity = registry.create();
        registry.emplace<TagComponent>(entity, "Thing");
        registry.emplace<TransformComponent>(entity);
        auto& material = registry.emplace<MaterialComponent>(entity);
        material.albedoTexturePath = "assets/textures/uv_grid.png";
        CHECK(SceneSerializer::Serialize(registry, path).ok);
    }

    const std::string written = readWholeFile(path);
    CHECK_MSG(written.find("AlbedoTextureGuid") == std::string::npos,
              "an un-imported project writes no identities at all");

    AssetDatabase::Instance().ResetStats();
    entt::registry loaded;
    CHECK(SceneSerializer::Deserialize(loaded, path).ok);

    int checked = 0;
    for (auto entity : loaded.view<MaterialComponent>()) {
        CHECK(loaded.get<MaterialComponent>(entity).albedoTexturePath ==
              "assets/textures/uv_grid.png");
        ++checked;
    }
    CHECK_EQ(checked, 1);
    CHECK_MSG(AssetDatabase::Instance().stats().byPath >= 1, "resolved by path, as before");
    CHECK_EQ(AssetDatabase::Instance().stats().unresolved, size_t{0});

    std::remove(path.c_str());
}

static void testAJointsOtherEndSurvivesASceneRoundTrip() {
    // The half ComponentCodec deliberately does not carry. A handle is recycled
    // and carries a version, so the scene writes the other end as an INDEX into
    // its own entity array - the same thing it already does for parent links,
    // and for the same reason: persisting the handle reattaches the rope to
    // whatever occupies that slot next time, which is a lamp.
    const std::string path = "test_joint_scene_tmp.scene";

    entt::entity savedAnchor = entt::null;
    entt::entity savedBob = entt::null;
    {
        entt::registry registry;
        savedAnchor = registry.create();
        registry.emplace<TagComponent>(savedAnchor, "Anchor");
        registry.emplace<TransformComponent>(savedAnchor, glm::vec3(0.0f, 6.0f, 0.0f));

        // A decoy in between, so an off-by-one in the index resolves to the
        // wrong entity rather than happening to be right.
        const auto decoy = registry.create();
        registry.emplace<TagComponent>(decoy, "Decoy");
        registry.emplace<TransformComponent>(decoy, glm::vec3(9.0f, 9.0f, 9.0f));

        savedBob = registry.create();
        registry.emplace<TagComponent>(savedBob, "Bob");
        registry.emplace<TransformComponent>(savedBob, glm::vec3(0.0f, 4.0f, 0.0f));
        auto& joint = registry.emplace<JointComponent>(savedBob);
        joint.type = JointComponent::Type::Distance;
        joint.connectedBody = savedAnchor;
        joint.distance = 2.0f;

        CHECK(SceneSerializer::Serialize(registry, path).ok);
    }

    entt::registry loaded;
    const auto result = SceneSerializer::Deserialize(loaded, path);
    CHECK_MSG(result.ok, result.message);

    entt::entity bob = entt::null;
    entt::entity anchor = entt::null;
    for (auto entity : loaded.view<TagComponent>()) {
        const auto& tag = loaded.get<TagComponent>(entity).tag;
        if (tag == "Bob") bob = entity;
        if (tag == "Anchor") anchor = entity;
    }
    CHECK(bob != entt::null && anchor != entt::null);

    const auto* joint = bob != entt::null ? loaded.try_get<JointComponent>(bob) : nullptr;
    CHECK_MSG(joint != nullptr, "the bob kept its joint");
    if (joint) {
        CHECK_MSG(joint->connectedBody == anchor,
                  "and the joint still points at the anchor rather than the decoy");
        CHECK_NEAR(joint->distance, 2.0f);
    }

    std::remove(path.c_str());
}

static void testAWorldAnchoredJointWritesNoReference() {
    // The absence of the key IS the meaning: no connected body means the joint
    // is tied to a point in the world, which is what a pendulum is.
    const std::string path = "test_joint_world_tmp.scene";
    {
        entt::registry registry;
        const auto bob = registry.create();
        registry.emplace<TagComponent>(bob, "Bob");
        registry.emplace<TransformComponent>(bob, glm::vec3(0.0f, 4.0f, 0.0f));
        auto& joint = registry.emplace<JointComponent>(bob);
        joint.type = JointComponent::Type::Distance;
        joint.connectedBody = entt::null;
        joint.connectedAnchor = glm::vec3(0.0f, 6.0f, 0.0f);
        CHECK(SceneSerializer::Serialize(registry, path).ok);
    }

    entt::registry loaded;
    CHECK(SceneSerializer::Deserialize(loaded, path).ok);

    int found = 0;
    for (auto entity : loaded.view<JointComponent>()) {
        const auto& joint = loaded.get<JointComponent>(entity);
        CHECK_MSG(joint.connectedBody == entt::null,
                  "a world-anchored joint must not come back pointing at an entity");
        CHECK_NEAR(joint.connectedAnchor.y, 6.0f);
        ++found;
    }
    CHECK_EQ(found, 1);

    std::remove(path.c_str());
}

// JointComponent::collideConnected lets the two ends of a joint touch each other (a rope between two crates that must not pass through one another).
// The writer left it out, so a scene, a prefab or a save slot read back with it false and the two ends fell through each other.
// Written only when true: a file saved by a world that never set it is the file it always was.
static void testAJointsCollideConnectedSurvivesAFileAndIsWrittenOnlyWhenSet() {
    const auto build = [](entt::registry& registry, bool collideConnected) {
        const auto anchor = registry.create();
        registry.emplace<TagComponent>(anchor, "Anchor");
        registry.emplace<TransformComponent>(anchor, glm::vec3(0.0f, 6.0f, 0.0f));
        const auto bob = registry.create();
        registry.emplace<TagComponent>(bob, "Bob");
        registry.emplace<TransformComponent>(bob, glm::vec3(0.0f, 4.0f, 0.0f));
        auto& joint = registry.emplace<JointComponent>(bob);
        joint.type = JointComponent::Type::Distance;
        joint.connectedBody = anchor;
        joint.collideConnected = collideConnected;
        return std::pair{anchor, bob};
    };
    const auto readAll = [](const std::string& path) {
        std::ifstream file(path, std::ios::binary);
        std::stringstream text;
        text << file.rdbuf();
        return text.str();
    };
    const auto bobsJoint = [](entt::registry& registry) -> const JointComponent* {
        for (auto entity : registry.view<TagComponent, JointComponent>()) {
            if (registry.get<TagComponent>(entity).tag == "Bob") return &registry.get<JointComponent>(entity);
        }
        return nullptr;
    };

    const std::string scenePath = "test_joint_collide_tmp.scene";
    for (const bool set : {true, false}) {
        entt::registry registry;
        build(registry, set);
        CHECK(SceneSerializer::Serialize(registry, scenePath).ok);
        CHECK_MSG((readAll(scenePath).find("\"CollideConnected\"") != std::string::npos) == set,
                  "the key is written when the joint collides and not otherwise");
        entt::registry loaded;
        const auto result = SceneSerializer::Deserialize(loaded, scenePath);
        CHECK_MSG(result.ok, result.message);
        const JointComponent* joint = bobsJoint(loaded);
        CHECK_MSG(joint != nullptr, "the scene kept the joint");
        if (joint) CHECK_MSG(joint->collideConnected == set, "a scene file gives back the collideConnected it was saved with");
        std::remove(scenePath.c_str());
    }

    // A prefab of the pair as a tree: the anchor is the root, the bob hangs under it, so the joint's other end travels with the file.
    const std::string prefabPath = "test_joint_collide_tmp.prefab";
    for (const bool set : {true, false}) {
        entt::registry registry;
        const auto [anchor, bob] = build(registry, set);
        TransformSystem::SetParent(registry, bob, anchor);
        const auto saved = PrefabSerializer::SavePrefab(registry, anchor, prefabPath);
        CHECK_MSG(saved.ok, saved.message);
        CHECK_MSG((readAll(prefabPath).find("\"CollideConnected\"") != std::string::npos) == set,
                  "a prefab follows the same rule");
        PrefabSerializer::ClearCache();
        entt::registry target;
        SerializationResult loadResult;
        const auto root = PrefabSerializer::InstantiatePrefab(target, prefabPath, &loadResult);
        CHECK_MSG(root != entt::null && loadResult.ok, loadResult.message);
        const JointComponent* joint = bobsJoint(target);
        CHECK_MSG(joint != nullptr, "the prefab kept the joint");
        if (joint) CHECK_MSG(joint->collideConnected == set, "a prefab gives back the collideConnected it was saved with");
        std::remove(prefabPath.c_str());
        PrefabSerializer::ClearCache();
    }
}

static void testPrefabRoundTripsEveryField() {
    entt::registry registry;
    const auto entity = makeFullyLoadedEntity(registry);

    const auto saved = PrefabSerializer::SavePrefab(registry, entity, kPrefab);
    CHECK_MSG(saved.ok, saved.message);

    SerializationResult loadResult;
    const auto clone = PrefabSerializer::InstantiatePrefab(registry, kPrefab, &loadResult);
    CHECK_MSG(loadResult.ok, loadResult.message);
    CHECK(clone != entt::null);

    // try_get rather than get: a prefab that dropped a component has to name
    // which one, not crash the suite on undefined behaviour and leave the
    // reason to a debugger.
    if (clone != entt::null) {
        CHECK(clone != entity);

        const auto* transform = registry.try_get<TransformComponent>(clone);
        CHECK(transform != nullptr);
        if (transform) CHECK_NEAR(transform->scale.x, 2.0f);

        CHECK_MSG(registry.all_of<InactiveComponent>(clone), "an instance of a prefab saved from a switched-off entity starts switched off");
        CHECK_MSG(registry.all_of<PersistOnLoadComponent>(clone), "an instance of a prefab saved from a kept entity is kept (S19)");

        const auto* interpolated = registry.try_get<InterpolatedTransformComponent>(clone);
        CHECK_MSG(interpolated != nullptr, "an interpolated entity's prefab instance is interpolated");
        if (interpolated) {
            CHECK_MSG(interpolated->teleportDistance == 7.5f, "with its teleport distance");
            CHECK_MSG(!interpolated->captured && !interpolated->snapPending && interpolated->previousPosition == glm::vec3(0.0f),
                      "and none of the runtime pose, which the first tick makes");
        }

        const auto* material = registry.try_get<MaterialComponent>(clone);
        CHECK(material != nullptr);
        if (material) {
            CHECK_NEAR(material->metallic, 0.75f);
            CHECK(material->albedoTexturePath == "assets/textures/turret.png");
            // A cutout that did not survive a save is a leaf card that turns
            // back into a rectangle the next time the scene is opened.
            CHECK_NEAR(material->alphaCutoff, 0.35f);
        }

        // Every one of these was dropped by the five-component writer.
        const auto* light = registry.try_get<LightComponent>(clone);
        CHECK_MSG(light != nullptr, "prefab lost its LightComponent");
        if (light) {
            CHECK(light->type == 1);
            CHECK_NEAR(light->intensity, 3.5f);
            CHECK_NEAR(light->ambient.z, 0.5f);
            CHECK_NEAR(light->ambientGround.x, 0.4f);
            CHECK_NEAR(light->innerAngle, 0.21f);
            CHECK_NEAR(light->outerAngle, 0.44f);
            CHECK_MSG(!light->castsShadow, "castsShadow must survive as false, not default to true");
        }

        const auto* light2D = registry.try_get<Light2DComponent>(clone);
        CHECK_MSG(light2D != nullptr, "prefab lost its Light2DComponent");
        if (light2D) {
            CHECK_NEAR(light2D->color.g, 0.5f);
            CHECK_NEAR(light2D->intensity, 3.0f);
            CHECK_NEAR(light2D->range, 6.0f);
            CHECK_NEAR(light2D->height, 0.12f);
            CHECK_EQ(static_cast<int>(light2D->layers), 2);
            CHECK_MSG(!light2D->enabled, "a disabled 2D light must come back disabled");
        }

        const auto* camera = registry.try_get<CameraComponent>(clone);
        CHECK_MSG(camera != nullptr, "prefab lost its CameraComponent");
        if (camera) CHECK_NEAR(camera->fov, 72.0f);

        const auto* script = registry.try_get<ScriptComponent>(clone);
        CHECK_MSG(script != nullptr, "prefab lost its ScriptComponent");
        if (script) {
            CHECK(script->scriptName == "OscillatorScript");
            CHECK(!script->isEnabled);
            // Per-entity runtime state must NOT come across, or a cloned
            // oscillator swings around the original's position instead of
            // its own.
            CHECK_MSG(!script->baselineCaptured,
                      "a clone must capture its own baseline, not inherit one");
        }

        const auto* audio = registry.try_get<AudioSourceComponent>(clone);
        CHECK_MSG(audio != nullptr, "prefab lost its AudioSourceComponent");
        if (audio) {
            CHECK(audio->soundFile == "assets/audio/turret.wav");
            CHECK_NEAR(audio->volume, 0.35f);
            CHECK(!audio->loop);
            // voice is an AudioSystem-owned handle. Copying it would leave two
            // entities driving one voice, which goes wrong silently.
            CHECK_MSG(audio->voice == 0xFFFFFFFFu,
                      "a clone must not inherit the original's voice handle");
        }

        const auto* listener = registry.try_get<AudioListenerComponent>(clone);
        CHECK_MSG(listener != nullptr, "prefab lost its AudioListenerComponent");
        if (listener) CHECK(!listener->isPrimary);

        const auto* animator = registry.try_get<AnimatorComponent>(clone);
        CHECK_MSG(animator != nullptr, "prefab lost its AnimatorComponent");
        if (animator) {
            CHECK(animator->clipName == "Fire");
            CHECK_NEAR(animator->speed, 1.75f);
            CHECK_NEAR(animator->blendDuration, 0.6f);
            // Transition state is derived, and restoring a half-finished
            // cross-fade would put the rig in a pose the scene was never in.
            CHECK_MSG(animator->blendRemaining == 0.0f,
                      "a clone must not resume the original's transition");
        }

        const auto* body = registry.try_get<RigidBodyComponent>(clone);
        CHECK_MSG(body != nullptr, "prefab lost its RigidBodyComponent");
        if (body) {
            CHECK_NEAR(body->mass, 12.0f);
            CHECK(!body->useGravity);
            CHECK_NEAR(body->restitution, 0.85f);
            CHECK_NEAR(body->friction, 1.2f);
            CHECK_NEAR(body->linearDamping, 0.25f);
            CHECK_NEAR(body->angularVelocity.y, 3.5f);
            CHECK_MSG(body->freezeRotation,
                      "a body that must not tip over has to come back that way");
            CHECK_MSG(body->lockPosition == glm::bvec3(false, false, true),
                      "a body locked to its plane has to come back locked to it");
            CHECK_MSG(body->lockRotation == glm::bvec3(true, true, false),
                      "and turning about z only");
            CHECK_MSG(body->integrateAfterSolve,
                      "a body that asks to be moved after the solve has to come back asking");
        }

        const auto* surface = registry.try_get<PhysicsMaterialComponent>(clone);
        CHECK_MSG(surface != nullptr, "prefab lost its PhysicsMaterialComponent");
        if (surface) {
            CHECK_NEAR(surface->friction, 0.9f);
            CHECK_NEAR(surface->restitution, 0.05f);
        }

        const auto* box = registry.try_get<BoxColliderComponent>(clone);
        CHECK_MSG(box != nullptr, "prefab lost its BoxColliderComponent");
        if (box) {
            CHECK_MSG(box->isTrigger,
                      "a trigger volume that comes back solid is a gameplay bug, "
                      "not a cosmetic one");
        }

        const auto* sphere = registry.try_get<SphereColliderComponent>(clone);
        CHECK_MSG(sphere != nullptr, "prefab lost its SphereColliderComponent");
        if (sphere) CHECK_NEAR(sphere->radius, 4.25f);

        const auto* capsule = registry.try_get<CapsuleColliderComponent>(clone);
        CHECK_MSG(capsule != nullptr, "prefab lost its CapsuleColliderComponent");
        if (capsule) {
            CHECK_NEAR(capsule->radius, 0.35f);
            // The one field a character controller is built around: a capsule
            // that comes back the wrong height stands with its feet in the
            // floor or hovers above it.
            CHECK_NEAR(capsule->height, 1.85f);
            CHECK_NEAR(capsule->center.y, 0.9f);
        }

        const auto* joint = registry.try_get<JointComponent>(clone);
        CHECK_MSG(joint != nullptr, "prefab lost its JointComponent");
        if (joint) {
            CHECK_MSG(joint->type == JointComponent::Type::Hinge,
                      "a hinge that comes back as a point joint lets the door flop");
            CHECK_NEAR(joint->anchor.x, -0.5f);
            CHECK_NEAR(joint->connectedAnchor.z, -2.0f);
            // Two axes, not one: a hinge whose ends agree by construction
            // measures nothing, so both have to survive independently.
            CHECK_NEAR(joint->axis.z, 1.0f);
            CHECK_NEAR(joint->connectedAxis.z, -1.0f);
            CHECK_NEAR(joint->distance, 3.25f);
            CHECK(joint->rope);
            CHECK_NEAR(joint->stiffness, 0.45f);

            // A hinge that comes back without its stops is a door that swings
            // through its own frame; one without its motor is a lift that does
            // not move.
            CHECK(joint->useLimit);
            CHECK_NEAR(joint->minAngle, -0.75f);
            CHECK_NEAR(joint->maxAngle, 1.25f);
            const auto* probeBack = registry.try_get<ReflectionProbeComponent>(clone);
            CHECK_MSG(probeBack != nullptr, "the probe must survive a round trip");
            CHECK_NEAR(probeBack ? probeBack->halfExtent.z : 0.0f, 8.0f);
            CHECK_MSG(probeBack && probeBack->hdriPath == "assets/env/room.hdr",
                      "and so must the environment it names");
            CHECK_NEAR(probeBack ? probeBack->intensity : 0.0f, 2.25f);
            CHECK(joint->useSpring);
            CHECK_NEAR(joint->springFrequency, 3.25f);
            CHECK_NEAR(joint->springDamping, 0.65f);
            CHECK_NEAR(joint->springRestAngle, -0.4f);
            CHECK(joint->useMotor);
            CHECK_NEAR(joint->motorSpeed, -3.5f);
            CHECK_NEAR(joint->maxMotorTorque, 42.0f);
            CHECK_NEAR(joint->breakForce, 250.0f);
            CHECK_NEAR(joint->breakTorque, 17.5f);

            // `broken` is deliberately NOT carried, and the fixture sets it to
            // prove that. A level whose joints reloaded already snapped is a
            // level you could only play once.
            CHECK_MSG(!joint->broken, "a joint that had let go comes back mended");

            // Deliberately NOT preserved. An entt handle carries a version and
            // is recycled, so a prefab cannot carry a reference to a scene
            // entity - the scene file writes that as an index instead.
            CHECK_MSG(joint->connectedBody == entt::null,
                      "a prefab keeps the joint's shape and loses its other end");
        }

        const auto* terrain = registry.try_get<HeightfieldColliderComponent>(clone);
        CHECK_MSG(terrain != nullptr, "prefab lost its HeightfieldColliderComponent");
        if (terrain) {
            // All four, because a heightfield that comes back with the wrong
            // dimensions is not a smaller version of the same hill - it is a
            // different landscape, and the mesh beside it is unchanged.
            CHECK_EQ(terrain->width, 33u);
            CHECK_EQ(terrain->depth, 17u);
            CHECK_NEAR(terrain->heightScale, 1.75f);
            CHECK_NEAR(terrain->thickness, 9.5f);
        }

        const auto* hud = registry.try_get<UITextComponent>(clone);
        CHECK_MSG(hud != nullptr, "prefab lost its UITextComponent");
        if (hud) {
            CHECK(hud->text == "Ammo 12/30");
            CHECK_MSG(hud->anchor == UIAnchor::BottomRight,
                      "an anchor that resets to TopLeft moves the whole HUD");
            CHECK_NEAR(hud->fontSize, 44.0f);
            CHECK(!hud->shadow);
            CHECK_MSG(hud->align == UITextComponent::Align::Right,
                      "an alignment that resets to Center moves every world label");
            CHECK_MSG(hud->worldSpace, "a world-space label comes back from a prefab world-space (S13)");
            CHECK_MSG(hud->font == "body", "and in the face it names (S13): " + hud->font);
        }

        const auto* icon = registry.try_get<UIImageComponent>(clone);
        CHECK_MSG(icon != nullptr, "a prefab keeps the HUD image (S13)");
        if (icon) {
            CHECK_MSG(icon->path == "assets/ui/icon_sword.png" && icon->size == glm::vec2(96.0f, 48.0f) && icon->border.right == 6.0f && !icon->visible,
                      "and its path, size, border and visibility");
            CHECK_MSG(icon->texture == 0, "but never the runtime handle");
        }

        const auto* bar = registry.try_get<UIPanelComponent>(clone);
        CHECK_MSG(bar != nullptr, "prefab lost its UIPanelComponent");
        if (bar) {
            CHECK_NEAR(bar->fill, 0.35f);
            CHECK(bar->drawTrack);
            CHECK_NEAR(bar->size.x, 480.0f);
            CHECK_MSG(bar->blocksGame, "a panel that asks to be a lid still does (S14)");
        }

        const auto* menu = registry.try_get<UIButtonComponent>(clone);
        CHECK_MSG(menu != nullptr, "prefab lost its UIButtonComponent");
        if (menu) {
            CHECK(menu->label == "Resume");
            CHECK(menu->anchor == UIAnchor::MiddleLeft);
            CHECK_NEAR(menu->size.x, 220.0f);
            CHECK_MSG(!menu->enabled, "a disabled button must come back disabled");
            CHECK_MSG(!menu->blocksGame, "and one that lets the game's tap through (S14)");
            CHECK_MSG(menu->skin.normal == "assets/ui/btn_normal.png" && menu->skin.hover == "assets/ui/btn_hover.png" && menu->skin.pressed == "assets/ui/btn_pressed.png" &&
                          menu->skin.disabled == "assets/ui/btn_disabled.png" && menu->skin.focused == "assets/ui/btn_focused.png",
                      "a skin's five pictures come back from a prefab (S14)");
            CHECK_MSG(menu->skin.border.left == 6.0f && menu->skin.border.top == 7.0f && menu->skin.border.right == 8.0f && menu->skin.border.bottom == 9.0f &&
                          menu->skin.textureSize == glm::vec2(48.0f, 40.0f),
                      "and its border and its texture size");
            CHECK_MSG(menu->font == "title", "and in its face (S13): " + menu->font);
            // Interaction state is derived; a clone must not arrive pressed.
            CHECK_MSG(!menu->pressed && !menu->clicked,
                      "a clone must not inherit a press that was in flight");
        }

        const auto* subtitles = registry.try_get<UIToggleComponent>(clone);
        CHECK_MSG(subtitles != nullptr, "prefab lost its UIToggleComponent (S14)");
        if (subtitles) {
            CHECK_MSG(subtitles->label == "Subtitles" && subtitles->anchor == UIAnchor::TopRight && subtitles->offset == glm::vec2(-12.0f, 34.0f) &&
                          subtitles->size == glm::vec2(280.0f, 44.0f) && subtitles->fontSize == 22.0f && subtitles->font == "mono",
                      "a toggle's label, place, size and face");
            CHECK_MSG(subtitles->checked && subtitles->group == 3, "its value and its group");
            CHECK_MSG(subtitles->boxColor == glm::vec4(0.1f, 0.2f, 0.3f, 0.4f) && subtitles->hoverColor == glm::vec4(0.5f, 0.6f, 0.7f, 0.8f) &&
                          subtitles->pressColor == glm::vec4(0.9f, 0.8f, 0.7f, 0.6f) && subtitles->checkColor == glm::vec4(0.25f, 0.5f, 0.75f, 1.0f) &&
                          subtitles->textColor == glm::vec4(0.3f, 0.2f, 0.1f, 0.9f),
                      "its five colours");
            CHECK_MSG(subtitles->onImage == "assets/ui/box_on.png" && subtitles->offImage == "assets/ui/box_off.png", "its two pictures");
            CHECK_MSG(!subtitles->enabled && !subtitles->visible && !subtitles->blocksGame, "enabled, visible and blocksGame as authored");
            CHECK_MSG(!subtitles->hovered && !subtitles->pressed && !subtitles->changedPending && !subtitles->changedThisTick,
                      "but never the pointer's state or a change in flight");
        }

        const auto* volume = registry.try_get<UISliderComponent>(clone);
        CHECK_MSG(volume != nullptr, "prefab lost its UISliderComponent (S14)");
        if (volume) {
            CHECK_MSG(volume->value == 0.75f && volume->minValue == -1.0f && volume->maxValue == 3.0f && volume->step == 0.25f && !volume->horizontal,
                      "a slider's value, range, step and direction");
            CHECK_MSG(volume->anchor == UIAnchor::MiddleRight && volume->offset == glm::vec2(-20.0f, 5.0f) && volume->size == glm::vec2(40.0f, 300.0f),
                      "its place and size");
            CHECK_MSG(volume->trackColor == glm::vec4(0.1f, 0.1f, 0.2f, 0.3f) && volume->fillColor == glm::vec4(0.4f, 0.5f, 0.6f, 0.7f) &&
                          volume->handleColor == glm::vec4(0.8f, 0.9f, 1.0f, 0.5f) && volume->handleHoverColor == glm::vec4(0.6f, 0.4f, 0.2f, 1.0f),
                      "its four colours");
            CHECK_MSG(volume->trackImage == "assets/ui/track.png" && volume->fillImage == "assets/ui/fill.png" && volume->handleImage == "assets/ui/handle.png",
                      "its three pictures");
            CHECK_MSG(!volume->enabled && !volume->visible && !volume->blocksGame, "enabled, visible and blocksGame as authored");
            CHECK_MSG(!volume->hovered && !volume->dragging && volume->grabOffset == 0.0f && volume->lastPointer == glm::vec2(0.0f) && !volume->changedPending && !volume->changedThisTick,
                      "but never a drag in flight or a change not yet taken");
        }

        const auto* nameBox = registry.try_get<UITextFieldComponent>(clone);
        CHECK_MSG(nameBox != nullptr, "prefab lost its UITextFieldComponent");
        if (nameBox) {
            CHECK_MSG(nameBox->text == "Ivan", nameBox->text);
            CHECK_MSG(nameBox->placeholder == "Who is playing?", nameBox->placeholder);
            CHECK(nameBox->anchor == UIAnchor::BottomCenter);
            CHECK_NEAR(nameBox->size.x, 420.0f);
            CHECK_EQ(nameBox->maxLength, 12);
            CHECK_MSG(!nameBox->enabled, "a disabled field must come back disabled");
            CHECK_MSG(!nameBox->blocksGame, "and one that lets the game's tap through (S14)");
            CHECK_MSG(nameBox->font == "mono", "and in its face (S13): " + nameBox->font);

            // Derived state, and the reason it is not in the format: a field
            // that came back focused would hold the keyboard the moment the
            // scene loaded, and a restored submit would answer a question
            // nobody asked.
            CHECK_MSG(!nameBox->focused && !nameBox->submitted,
                      "a clone must not arrive focused or already answered");
            CHECK_MSG(nameBox->caret == 4,
                      "the caret follows the text it came back with, not a saved index");
        }

        const auto* emitter = registry.try_get<ParticleEmitterComponent>(clone);
        CHECK_MSG(emitter != nullptr, "prefab lost its ParticleEmitterComponent");
        if (emitter) CHECK(emitter->maxParticles == 512u);
        if (emitter) {
            CHECK_MSG(emitter->seed == 424242u && emitter->shape == EmitterShape::Cone && emitter->shapeSize == glm::vec3(1.5f, 2.5f, 3.5f) &&
                          emitter->shapeShell && emitter->coneAngle == 33.0f && emitter->direction == EmitterDirection::Spread &&
                          emitter->directionAxis == glm::vec3(1.0f, 0.0f, 0.0f) && emitter->speedMin == 0.5f && emitter->speedMax == 4.5f,
                      "prefab lost an emitter's seed, shape or direction");
            CHECK_MSG(emitter->duration == 3.5f && !emitter->loop && emitter->prewarm && !emitter->playOnAwake && emitter->bursts.size() == 2 &&
                          emitter->bursts[0] == kLoadedBurstA && emitter->bursts[1] == kLoadedBurstB,
                      "prefab lost an emitter's duration, loop, prewarm, play-on-awake or bursts");
            CHECK_MSG(emitter->playState == EmitterPlayState::Idle && emitter->pendingBurst == 0 && emitter->systemTime == 0.0f,
                      "an emitter's play state is not in a prefab");
        }
    }

    std::remove(kPrefab.c_str());
}

static void testAPrefabFromANewerBuildIsRefused() {
    // A scene from a newer build is refused with a message; a prefab was
    // instantiated with whatever this build understood of it, silently.
    const std::string path = "test_serialize_tmp_newer.prefab";
    {
        std::ofstream file(path, std::ios::binary);
        file << "{\"Version\": " << (AssetVersion::kPrefab + 7) << ", \"Tag\": \"Future\"}\n";
    }
    entt::registry registry;
    SerializationResult result;
    const auto entity = PrefabSerializer::InstantiatePrefab(registry, path, &result);
    std::filesystem::remove(path);

    CHECK_MSG(entity == entt::null, "a prefab from a newer build must not produce an entity");
    CHECK(!result.ok);
    CHECK_MSG(result.message.find("newer build") != std::string::npos, result.message);
}

static void testMissingPrefabReturnsNull() {
    // The old version never opened the file and returned a valid entity for a
    // path that did not exist, making a missing asset indistinguishable from a
    // working one.
    entt::registry registry;
    SerializationResult result;
    const auto entity = PrefabSerializer::InstantiatePrefab(registry, "no_such_prefab_4242.prefab", &result);

    CHECK_MSG(entity == entt::null, "a missing prefab must not produce an entity");
    CHECK(!result.ok);
}

// A save that fails part-way must leave the file that was there.
//
// Every writer in this file opened its target with std::ofstream, which
// truncates it before a byte of the new content exists. A crash, a full disk or
// an exception anywhere after that left a short file where a scene used to be.
// The failure is made here with a component whose writer throws: it is the one
// way to stop a real save part-way through that does not need a full disk.

namespace {

// A member, because EnTT stores no value for an empty type and try_get cannot return one.
struct Boom {
    int unused{0};
};

std::string slurp(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

bool exists(const std::string& path) {
    std::error_code ec;
    return std::filesystem::exists(path, ec);
}

// Registered for the length of one test: registration is global by design, so a
// leak would make the next suite's saves throw.
struct ScopedThrowingComponent {
    ScopedThrowingComponent() {
        ComponentCodec::RegisterComponent(
            "Boom",
            [](const entt::registry& registry, entt::entity entity, std::ostream&) -> bool {
                if (registry.try_get<Boom>(entity)) throw std::runtime_error("disk went away");
                return false;
            },
            [](entt::registry&, entt::entity, const Json::Value&) {});
    }
    ~ScopedThrowingComponent() { ComponentCodec::ClearRegisteredComponents(); }
};

} // namespace

static void testASceneSaveThatFailsPartWayLeavesThePreviousScene() {
    const std::string path = "test_atomic_scene_tmp.scene";
    std::remove(path.c_str());

    entt::registry registry;
    const entt::entity cube = registry.create();
    registry.emplace<TagComponent>(cube, "cube");
    registry.emplace<TransformComponent>(cube);
    CHECK(SceneSerializer::Serialize(registry, path).ok);
    const std::string before = slurp(path);
    CHECK_MSG(!before.empty(), "the first save wrote a scene");

    {
        ScopedThrowingComponent boom;
        const entt::entity extra = registry.create();
        registry.emplace<TagComponent>(extra, "extra");
        registry.emplace<Boom>(extra);

        bool threw = false;
        try {
            SceneSerializer::Serialize(registry, path);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK_MSG(threw, "the save was stopped part-way, which is the failure under test");
    }

    CHECK_MSG(slurp(path) == before,
              "the scene on disk is still the one before the failed save, not a truncated one");
    CHECK_MSG(::test::tempFilesBeside(path).empty(), "and no half-written temporary is left beside it");
    std::remove(path.c_str());
}

static void testAPrefabSaveThatFailsPartWayLeavesThePreviousPrefab() {
    const std::string path = "test_atomic_prefab_tmp.prefab";
    std::remove(path.c_str());

    entt::registry registry;
    const entt::entity cube = registry.create();
    registry.emplace<TagComponent>(cube, "cube");
    registry.emplace<TransformComponent>(cube);
    CHECK(PrefabSerializer::SavePrefab(registry, cube, path).ok);
    const std::string before = slurp(path);
    CHECK(!before.empty());

    {
        ScopedThrowingComponent boom;
        registry.emplace<Boom>(cube);
        bool threw = false;
        try {
            PrefabSerializer::SavePrefab(registry, cube, path);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK(threw);
    }

    CHECK_MSG(slurp(path) == before, "the prefab on disk is still the previous one");
    CHECK_MSG(::test::tempFilesBeside(path).empty(), "no temporary is left beside it");
    std::remove(path.c_str());
}

static void testAtomicFileReplacesTheTargetOnlyOnCommit() {
    const std::string path = "test_atomic_file_tmp.txt";
    std::remove(path.c_str());
    // Binary throughout: slurp reads bytes, and a text-mode stream on Windows
    // writes "\n" as "\r\n", which is not what this test is about.

    // No target yet: committing creates it, and leaves no temporary.
    {
        AtomicFile file(path, /*binary*/ true);
        CHECK(file.IsOpen());
        file.Stream() << "first\n";
        CHECK(file.Commit());
    }
    CHECK(slurp(path) == "first\n");
    CHECK_MSG(::test::tempFilesBeside(path).empty(), "no temporary is left beside it");

    // Abandoned: the target is untouched, and the temporary is gone.
    {
        AtomicFile file(path, /*binary*/ true);
        file.Stream() << "never committed";
    }
    CHECK_MSG(slurp(path) == "first\n", "an abandoned write does not touch the target");
    CHECK_MSG(::test::tempFilesBeside(path).empty(), "no temporary is left beside it");

    // Until the commit, the OLD content is what a reader sees.
    {
        AtomicFile file(path, /*binary*/ true);
        file.Stream() << "second\n";
        file.Stream().flush();
        CHECK_MSG(slurp(path) == "first\n", "a reader sees the old file until the commit");
        CHECK(file.Commit());
    }
    CHECK(slurp(path) == "second\n");
    CHECK_MSG(::test::tempFilesBeside(path).empty(), "no temporary is left beside it");

    // A second Commit is refused rather than renaming a file that is gone.
    {
        AtomicFile file(path, /*binary*/ true);
        file.Stream() << "third\n";
        CHECK(file.Commit());
        CHECK(!file.Commit());
    }
    CHECK(slurp(path) == "third\n");
    std::remove(path.c_str());
}


// S20: the temporary is a UNIQUE name made by exclusive create, so a second writer, a stale file and a planted one are never clobbered, and the content is
// synced before the rename. The fallback in place (a temporary that cannot be made) is kept for a file a person authors.
static void testAtomicFileMakesAUniqueTempAndSyncsBeforeTheRename() {
    const std::string path = "test_atomic_unique_tmp.txt";
    std::remove(path.c_str());
    std::remove((path + ".tmp").c_str());
    std::remove((path + ".tmp-planted").c_str());
    {
        std::ofstream plant(path + ".tmp", std::ios::binary);
        plant << "an old fixed-name temporary somebody left";
    }
    {
        std::ofstream plant(path + ".tmp-planted", std::ios::binary);
        plant << "another writer's half";
    }

    // Two writers on one target at once: each has a temporary of its own, both commit, the last commit is the file.
    {
        AtomicFile a(path, /*binary*/ true);
        AtomicFile b(path, /*binary*/ true);
        CHECK(a.IsOpen() && b.IsOpen());
        a.Stream() << "AAAA";
        b.Stream() << "BBBB";
        a.Stream() << "aaaa";
        b.Stream() << "bbbb";
        const std::uint64_t before = UserFile::SyncCalls();
        CHECK_MSG(a.Commit(), "the first commits");
        CHECK_MSG(UserFile::SyncCalls() >= before + 2, "its content and its folder were synced");
        CHECK(slurp(path) == "AAAAaaaa");
        CHECK_MSG(b.Commit(), "and the second, whose temporary was never the first's");
    }
    CHECK_MSG(slurp(path) == "BBBBbbbb", "the last commit is the file, whole");
    CHECK_MSG(slurp(path + ".tmp") == "an old fixed-name temporary somebody left", "a file at the old fixed temporary name is not consumed");
    CHECK_MSG(slurp(path + ".tmp-planted") == "another writer's half", "nor is another writer's temporary");
    CHECK_MSG(::test::tempFilesBeside(path) == (std::vector<std::string>{path + ".tmp", path + ".tmp-planted"}), "and nothing else is left beside it");
    std::remove(path.c_str());
    std::remove((path + ".tmp").c_str());
    std::remove((path + ".tmp-planted").c_str());
}

static void testAtomicFileWritesInPlaceWhereNoTemporaryCanBeMade() {
    const std::string path = "test_atomic_inplace_tmp.txt";
    std::remove(path.c_str());
    {
        std::ofstream first(path, std::ios::binary);
        first << "old";
    }
    // Every temporary name the writer tries is a folder: none can be made, which is what a read-only folder beside a writable file is.
    std::error_code ec;
    std::filesystem::create_directories(path + ".tmp-fixed", ec);
    UserFile::SetTempNameSource([](int) { return std::string("fixed"); });
    {
        AtomicFile file(path, /*binary*/ true);
        CHECK_MSG(file.IsOpen(), "the save still goes ahead, as it did before temporaries were unique");
        file.Stream() << "in place";
        file.Stream().flush();
        CHECK_MSG(slurp(path) == "in place", "and it is written in place (the target changes before the commit)");
        CHECK(file.Commit());
    }
    UserFile::SetTempNameSource(nullptr);
    CHECK(slurp(path) == "in place");
    CHECK_MSG(std::filesystem::is_directory(path + ".tmp-fixed", ec), "what held the temporary's name is left as it was");
    std::filesystem::remove_all(path + ".tmp-fixed", ec);
    std::remove(path.c_str());
}

static void testASaveToAnUnwritablePathFailsAndCreatesNothing() {
    // The directory does not exist, so neither the temporary nor the in-place
    // fallback can open: the caller must hear "not open", as it did before.
    AtomicFile file("test_atomic_no_such_dir_tmp/inner/file.txt");
    CHECK(!file.IsOpen());
    CHECK(!exists("test_atomic_no_such_dir_tmp"));
}

// A file the reader cannot read must not be writable.
//
// `<< float` writes NaN as "nan" and infinity as "inf", Json::Parse rejects both,
// and so a single non-finite number anywhere made the WHOLE scene unreadable:
// Play/Stop could not restore it, undo dropped the snapshot, and a saved scene
// could not be opened. ComponentCodec guards about thirty-five of its writes and
// about a hundred more go straight to the stream.

static void testTheFacetFormatsEveryFiniteNumberAsTheStandardOneDoes() {
    // The property that makes it safe to install anywhere: for a number that is
    // already fine the text is not merely equivalent but IDENTICAL, under every
    // flag and precision a caller might have set, so no file that loaded
    // changes by a byte.
    const double values[] = {0.0, -0.0, 0.1, -0.1, 1.0, 3.14159265358979, 1e-30, 1e30, 123456789.0,
                             16777216.0, 3.4028234663852886e38, 1.17549435e-38, 5e-324, 0.5, 100.0,
                             static_cast<double>(0.1f), static_cast<double>(1.0f / 3.0f)};

    for (const double v : values) {
        for (int mode = 0; mode < 4; ++mode) {
            std::ostringstream plain;
            std::ostringstream guarded;
            if (mode == 1) { plain << std::fixed; guarded << std::fixed; }
            if (mode == 2) { plain.precision(12); guarded.precision(12); }
            if (mode == 3) { plain << std::scientific; guarded << std::scientific; }

            {
                FiniteNumbersOnly only(guarded);
                plain << v << " " << static_cast<float>(v) << " " << static_cast<long double>(v);
                guarded << v << " " << static_cast<float>(v) << " " << static_cast<long double>(v);
            }
            CHECK_MSG(plain.str() == guarded.str(),
                      "a finite number is written exactly as the standard facet writes it: " +
                          plain.str() + " vs " + guarded.str());
        }
    }

    // Integers and text are not the facet's business at all.
    std::ostringstream guarded;
    {
        FiniteNumbersOnly only(guarded);
        guarded << 42 << " " << -7 << " " << 18446744073709551615ull << " " << true << " abc";
    }
    CHECK(guarded.str() == "42 -7 18446744073709551615 1 abc");
}

static void testTheFacetWritesNothingAJsonReaderRefuses() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    std::ostringstream out;
    {
        FiniteNumbersOnly only(out);
        out << nan << " " << inf << " " << -inf << " " << static_cast<double>(nan) << " "
            << static_cast<long double>(-inf);
    }
    const std::string text = out.str();
    CHECK_MSG(text.find("nan") == std::string::npos && text.find("inf") == std::string::npos,
              "no 'nan' or 'inf' reaches the text: " + text);

    // And what does reach it is a number that parses and means what it should:
    // zero for NaN, and a huge number of the right sign for infinity, so "far
    // away" is not silently "at the origin".
    std::istringstream in(text);
    double a = 1, b = 0, c = 0, d = 1, e = 0;
    in >> a >> b >> c >> d >> e;
    CHECK_MSG(a == 0.0 && d == 0.0, "NaN becomes zero");
    CHECK_MSG(b > 1e38 && std::isfinite(b), "+infinity becomes the largest finite value");
    CHECK_MSG(c < -1e38 && std::isfinite(c) && e < -1e38, "and -infinity the most negative");
}

static void testTheGuardLeavesTheStreamAsItFoundIt() {
    std::ostringstream out;
    const std::locale before = out.getloc();
    {
        FiniteNumbersOnly outer(out);
        const std::locale during = out.getloc();
        CHECK_MSG(during != before, "the facet is installed while the guard lives");

        // A nested guard changes nothing and restores nothing: the outer one owns it.
        {
            FiniteNumbersOnly inner(out);
            CHECK(out.getloc() == during);
        }
        CHECK_MSG(out.getloc() == during, "so leaving the inner one leaves the facet in place");
    }
    CHECK_MSG(out.getloc() == before, "the caller's locale is put back");

    // Writing after the guard is the standard behaviour again.
    out << std::numeric_limits<float>::infinity();
    CHECK(out.str() == "inf");
}

static void testASceneWithANonFiniteNumberStillLoads() {
    // Three fields the codec writes straight to the stream, in three different
    // components, and the one scene-level setting that is not an entity's.
    entt::registry registry;
    registry.ctx().emplace<PhysicsSettings>().gravity =
        glm::vec3(0.0f, -std::numeric_limits<float>::infinity(), 0.0f);

    const entt::entity lamp = registry.create();
    registry.emplace<TagComponent>(lamp, "lamp");
    registry.emplace<TransformComponent>(lamp);
    registry.emplace<LightComponent>(lamp).intensity = std::numeric_limits<float>::quiet_NaN();

    const entt::entity crate = registry.create();
    registry.emplace<TagComponent>(crate, "crate");
    registry.emplace<TransformComponent>(crate);
    registry.emplace<RigidBodyComponent>(crate).mass = std::numeric_limits<float>::infinity();

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("nan") == std::string::npos && text.find("inf") == std::string::npos,
              "the scene text has no nan or inf in it");

    entt::registry loaded;
    const SerializationResult result = SceneSerializer::DeserializeFromString(loaded, text);
    CHECK_MSG(result.ok, "a scene that held a NaN and two infinities loads: " + result.message);
    if (!result.ok) return;

    int lights = 0;
    for (const entt::entity e : loaded.view<LightComponent>()) {
        ++lights;
        CHECK_MSG(loaded.get<LightComponent>(e).intensity == 0.0f, "NaN came back as zero");
    }
    CHECK_EQ(lights, 1);
    for (const entt::entity e : loaded.view<RigidBodyComponent>()) {
        const float mass = loaded.get<RigidBodyComponent>(e).mass;
        CHECK_MSG(std::isfinite(mass) && mass > 1e38f, "infinity came back as the largest finite mass");
    }
    const PhysicsSettings* physics = loaded.ctx().find<PhysicsSettings>();
    CHECK(physics != nullptr);
    if (physics) {
        CHECK_MSG(std::isfinite(physics->gravity.y) && physics->gravity.y < -1e38f,
                  "and -infinity gravity the most negative finite value");
    }
}

static void testAPrefabWithANonFiniteNumberIsStillReadable() {
    const std::string path = "test_finite_prefab_tmp.prefab";
    std::remove(path.c_str());

    entt::registry registry;
    const entt::entity lamp = registry.create();
    registry.emplace<TagComponent>(lamp, "lamp");
    registry.emplace<TransformComponent>(lamp);
    registry.emplace<LightComponent>(lamp).range = std::numeric_limits<float>::infinity();

    CHECK(PrefabSerializer::SavePrefab(registry, lamp, path).ok);
    std::ifstream file(path);
    std::ostringstream text;
    text << file.rdbuf();
    CHECK_MSG(text.str().find("inf") == std::string::npos && text.str().find("nan") == std::string::npos,
              "the prefab text has no inf or nan in it");

    Json::Value root;
    std::string error;
    CHECK_MSG(Json::Parse(text.str(), root, error), "the prefab parses: " + error);
    file.close();                 // Windows removes no file that is still open
    std::remove(path.c_str());
}

// A scene's integers are doubles until something converts them, and converting a
// double to an integer type it does not fit is undefined behaviour. About thirty
// casts in the codec did that to whatever a scene said.
//
// What the cast DID on x86, which is what every existing scene was loaded with, is
// kept - for unsigned a value that fits in 64 bits wraps modulo 2^32, so a hand-written
// "Layer": -1 is every bit set - and made defined. What changes is only the signed
// case that was never meaningful: INT_MIN for anything out of range, which is now
// saturation toward the end the number is past.

namespace {

BoxColliderComponent boxWith(const std::string& layer, const std::string& collidesWith) {
    const std::string text = R"({"Version": 2, "Entities": [{"Tag": "e", "BoxCollider": {"Layer": )" +
                             layer + R"(, "CollidesWith": )" + collidesWith + "}}]}";
    entt::registry registry;
    const SerializationResult result = SceneSerializer::DeserializeFromString(registry, text);
    CHECK_MSG(result.ok, result.message);
    // front(), not a loop that returns on its first pass: MSVC reports the increment of
    // such a loop as unreachable code (C4702), an error under /WX.
    const entt::entity first = registry.view<BoxColliderComponent>().front();
    if (first != entt::null) return registry.get<BoxColliderComponent>(first);
    return BoxColliderComponent{};
}

int maxLengthWith(const std::string& number) {
    const std::string text = R"({"Version": 2, "Entities": [{"Tag": "e", "UITextField": {"MaxLength": )" +
                             number + "}}]}";
    entt::registry registry;
    const SerializationResult result = SceneSerializer::DeserializeFromString(registry, text);
    CHECK_MSG(result.ok, result.message);
    const entt::entity first = registry.view<UITextFieldComponent>().front();
    if (first != entt::null) return registry.get<UITextFieldComponent>(first).maxLength;
    return -999;
}

} // namespace

static void testAnUnsignedFieldKeepsWhatTheCastAlwaysGaveItAndNowDefinesIt() {
    CHECK_MSG(boxWith("-1", "1").layer == 0xFFFFFFFFu, "-1 is every bit set, the hand-written 'all layers'");
    CHECK(boxWith("-5", "1").layer == 4294967291u);
    CHECK(boxWith("4294967295", "1").layer == 4294967295u);
    CHECK_MSG(boxWith("4294967296", "1").layer == 0u, "2^32 wraps to 0");
    CHECK_MSG(boxWith("1e20", "1").layer == 0u, "past 64 bits is 0, as it was");
    CHECK(boxWith("1", "-1e20").collidesWith == 0u);
    CHECK_MSG(boxWith("3.9", "1").layer == 3u, "a fraction truncates toward zero");
    CHECK(boxWith("7", "5").layer == 7u && boxWith("7", "5").collidesWith == 5u);
}

static void testASignedFieldSaturatesInsteadOfBecomingTheMostNegativeNumber() {
    CHECK_EQ(maxLengthWith("24"), 24);
    CHECK_EQ(maxLengthWith("3.7"), 3);
    CHECK_EQ(maxLengthWith("-3.7"), -3);
    CHECK_MSG(maxLengthWith("1e10") == std::numeric_limits<int>::max(),
              "a field a scene says is ten billion long is very long, not negative");
    CHECK_MSG(maxLengthWith("-1e10") == std::numeric_limits<int>::min(), "and the other end");
    CHECK_EQ(maxLengthWith("2147483647"), std::numeric_limits<int>::max());
}

static void testAVersionNoBuildCouldHaveWrittenIsNewerNotAncient() {
    // 1e20 as an int was INT_MIN - far below every real version, so "an old file,
    // migrate it". It is plainly not old.
    const std::string path = "test_hugever_tmp.scene";
    {
        std::ofstream f(path);
        f << R"({"Version": 1e20, "Entities": [{"Tag": "Ghost"}]})";
    }
    entt::registry registry;
    const auto result = SceneSerializer::Deserialize(registry, path);
    std::remove(path.c_str());
    CHECK_MSG(!result.ok, "a version of 1e20 is refused as newer than this build");
}

static void testAParentThatIsNotAnIndexIsRefusedRatherThanReadAsEntityZero() {
    // The validation pass range-checks a Parent before anything is loaded, with a cast
    // to size_t. That cast is undefined past 64 bits, and on x86 GCC 1e20 came out as 0
    // - an index that is IN range - so the file was accepted and the entity silently
    // parented to the first one in the scene.
    for (const char* parent : {"-1", "-7", "1e20", "9999", "18446744073709551616"}) {
        const std::string text = std::string(R"({"Version": 2, "Entities": [{"Tag": "a"}, {"Tag": "b", "Parent": )") +
                                 parent + "}]}";
        entt::registry registry;
        const SerializationResult result = SceneSerializer::DeserializeFromString(registry, text);
        CHECK_MSG(!result.ok, std::string("a Parent of ") + parent + " is out of range and is refused");
        CHECK_MSG(registry.view<HierarchyComponent>().size() == 0, "and nothing was parented");
    }
    const std::string text = R"({"Version": 2, "Entities": [{"Tag": "a"}, {"Tag": "b", "Parent": 0}]})";
    entt::registry registry;
    CHECK(SceneSerializer::DeserializeFromString(registry, text).ok);
    CHECK_MSG(registry.view<HierarchyComponent>().size() == 1, "and a real index still parents");
}

static void testReadLayersOverAnEntityThatAlreadyHasComponents() {
    // ComponentCodec::Read is documented as applying onto an EXISTING entity,
    // leaving unmentioned components alone. Every branch used plain emplace,
    // which is an ENTT_ASSERT in a debug build and undefined behaviour in a
    // release one the moment the component is already there. It went unnoticed
    // because the two callers that matter - loading a scene and instantiating a
    // prefab - both start from a fresh entity.
    entt::registry registry;
    const auto entity = registry.create();

    auto& existing = registry.emplace<TransformComponent>(entity);
    existing.position = glm::vec3(9.0f, 9.0f, 9.0f);
    registry.emplace<TagComponent>(entity, "Original");

    Json::Value node;
    std::string error;
    CHECK(Json::Parse(R"({"Transform": {"Position": [1.0, 2.0, 3.0],
                                        "Rotation": [0.0, 0.0, 0.0],
                                        "Scale": [1.0, 1.0, 1.0]}})", node, error));

    ComponentCodec::Read(registry, entity, node);

    const auto& transform = registry.get<TransformComponent>(entity);
    CHECK_MSG(::test::nearly(transform.position.x, 1.0f),
              "Read must overwrite a component the entity already had");
    CHECK_NEAR(transform.position.z, 3.0f);

    // And must leave alone what the node did not mention.
    CHECK_MSG(registry.all_of<TagComponent>(entity),
              "a component the node does not describe must survive");
    CHECK(registry.get<TagComponent>(entity).tag == "Original");
}

namespace {
// free_list(), not size(): EnTT's swap_only deletion leaves released handles in
// the storage, so size() counts entities that no longer exist.
size_t countEntities(entt::registry& registry) {
    return static_cast<size_t>(registry.storage<entt::entity>().free_list());
}
} // namespace

static void testUnversionedScenesStillLoad() {
    // Every scene written before versioning existed has no Version key, which
    // reads as 0. Those must keep loading: refusing them would make adding the
    // field itself the breaking change it exists to prevent.
    const std::string path = "test_unversioned_tmp.scene";
    {
        std::ofstream f(path);
        f << R"({"Scene": "Old", "Entities": [
                  {"Tag": "Cube",
                   "Transform": {"Position": [4.0, 0.0, 0.0],
                                 "Rotation": [0.0, 0.0, 0.0],
                                 "Scale": [1.0, 1.0, 1.0]}}]})";
    }

    entt::registry registry;
    const auto result = SceneSerializer::Deserialize(registry, path);
    std::remove(path.c_str());

    CHECK_MSG(result.ok, "a scene with no Version must still load: " + result.message);
    CHECK_EQ(countEntities(registry), size_t{1});
}

static void testAFutureSceneIsRefusedAndChangesNothing() {
    // The case worth spending anything on. Loading a file from a newer build
    // and silently dropping the fields this one does not know about is how a
    // user loses work by opening a scene in the wrong build and saving it.
    const std::string path = "test_future_tmp.scene";
    {
        std::ofstream f(path);
        f << R"({"Version": 9999, "Scene": "FromTheFuture", "Entities": [{"Tag": "Ghost"}]})";
    }

    entt::registry registry;
    const auto existing = registry.create();
    registry.emplace<TagComponent>(existing, "AlreadyHere");

    const auto result = SceneSerializer::Deserialize(registry, path);
    std::remove(path.c_str());

    CHECK_MSG(!result.ok, "a newer format version must be refused");
    CHECK_MSG(result.message.find("newer build") != std::string::npos,
              "the message should say why: " + result.message);

    // And, like a parse failure, it must leave the open scene alone.
    CHECK_EQ(countEntities(registry), size_t{1});
    CHECK(registry.get<TagComponent>(existing).tag == "AlreadyHere");
}

static void testSavedScenesCarryTheCurrentVersion() {
    const std::string path = "test_version_roundtrip_tmp.scene";
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Cube");
    registry.emplace<TransformComponent>(entity);

    CHECK(SceneSerializer::Serialize(registry, path).ok);

    std::ifstream in(path);
    std::stringstream buffer;
    buffer << in.rdbuf();
    in.close();

    Json::Value root;
    std::string error;
    CHECK(Json::Parse(buffer.str(), root, error));
    CHECK_EQ(static_cast<int>(root["Version"].AsNumber(0.0)), AssetVersion::kScene);

    entt::registry reloaded;
    CHECK(SceneSerializer::Deserialize(reloaded, path).ok);
    std::remove(path.c_str());
    CHECK_EQ(countEntities(reloaded), size_t{1});
}


static void testTheScenesLookSurvivesARoundTrip() {
    // Bloom lived on the BloomPass, which the scene file never sees, so a look
    // tuned in the editor lasted until the next reload. Moving it into the
    // registry also puts it inside undo, redo and the Play snapshot - all three
    // work by serialising the registry, and none of them had to learn about
    // bloom to get it.
    const std::string path = "test_rendering_tmp.scene";

    {
        entt::registry registry;
        RenderSettings look;
        look.bloomThreshold = 2.75f;
        look.bloomSoftKnee = 0.125f;
        look.bloomIntensity = 1.5f;
        look.exposure = 0.4f;
        look.fogDensity = 0.033f;
        look.fogColor[0] = 0.9f;
        look.fogColor[1] = 0.2f;
        look.fogColor[2] = 0.1f;
        registry.ctx().insert_or_assign<RenderSettings>(std::move(look));

        const auto entity = registry.create();
        registry.emplace<TagComponent>(entity, "Lit");
        registry.emplace<TransformComponent>(entity);

        CHECK_MSG(SceneSerializer::Serialize(registry, path).ok, "the scene must save");
    }

    entt::registry loaded;
    const auto result = SceneSerializer::Deserialize(loaded, path);
    std::remove(path.c_str());

    CHECK_MSG(result.ok, "and load: " + result.message);
    CHECK_MSG(loaded.ctx().contains<RenderSettings>(), "with its look");

    const auto& look = loaded.ctx().get<RenderSettings>();
    CHECK_NEAR(look.bloomThreshold, 2.75f);
    CHECK_NEAR(look.bloomSoftKnee, 0.125f);
    CHECK_NEAR(look.bloomIntensity, 1.5f);
    CHECK_NEAR(look.exposure, 0.4f);

    // Fog too, colour included - a density that survives while its colour
    // resets to the default is a scene that loads grey haze instead of the
    // sunset it was authored with.
    CHECK_NEAR(look.fogDensity, 0.033f);
    CHECK_NEAR(look.fogColor[0], 0.9f);
    CHECK_NEAR(look.fogColor[1], 0.2f);
    CHECK_NEAR(look.fogColor[2], 0.1f);
}

static void testASceneWithNoLookGetsTheDefaultOne() {
    // Every scene written before this block existed. They must load, and they
    // must not inherit whatever the previously open scene was tuned to.
    entt::registry registry;
    RenderSettings stale;
    stale.bloomThreshold = 9.0f;
    registry.ctx().insert_or_assign<RenderSettings>(std::move(stale));

    const std::string path = "test_nolook_tmp.scene";
    {
        std::ofstream f(path);
        f << R"({"Version": )" << AssetVersion::kScene << R"(, "Scene": "Old", "Entities": []})";
    }

    const auto result = SceneSerializer::Deserialize(registry, path);
    std::remove(path.c_str());
    CHECK_MSG(result.ok, "must load: " + result.message);

    CHECK_MSG(std::fabs(registry.ctx().get<RenderSettings>().bloomThreshold - 1.0f) < 1e-6f,
              "a scene with no Rendering block must not keep the last one's look");
}

static void testWorldPhysicsSurvivesARoundTrip() {
    // Gravity and the ground plane belong to the scene, not to any entity, so
    // they cannot go through ComponentCodec and are the one thing in the file a
    // per-entity round trip would never notice going missing.
    const std::string path = "test_physics_tmp.scene";

    {
        entt::registry registry;
        PhysicsSettings settings;
        settings.gravity = glm::vec3(0.0f, -1.62f, 0.0f); // the moon
        settings.hasGroundPlane = true;
        settings.groundPlaneY = -12.5f;
        registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));

        const auto entity = registry.create();
        registry.emplace<TagComponent>(entity, "Lander");
        registry.emplace<TransformComponent>(entity);

        CHECK_MSG(SceneSerializer::Serialize(registry, path).ok, "the scene must save");
    }

    entt::registry loaded;
    const auto result = SceneSerializer::Deserialize(loaded, path);
    std::remove(path.c_str());

    CHECK_MSG(result.ok, "the scene must load: " + result.message);
    CHECK_MSG(loaded.ctx().contains<PhysicsSettings>(),
              "loading a scene must bring its physics settings with it");

    const auto& settings = loaded.ctx().get<PhysicsSettings>();
    CHECK_NEAR(settings.gravity.y, -1.62f);
    CHECK_MSG(settings.hasGroundPlane, "the ground plane switch must survive");
    CHECK_NEAR(settings.groundPlaneY, -12.5f);
}

namespace {
// A locale like a German one: a comma for the decimal point and a dot for
// thousands, grouped in threes.
struct CommaNumpunct : std::numpunct<char> {
    char do_decimal_point() const override { return ','; }
    char do_thousands_sep() const override { return '.'; }
    std::string do_grouping() const override { return "\3"; }
};
} // namespace

static void testASceneIsWrittenTheSameWhateverTheProgramsLocaleIs() {
    // A stream takes the GLOBAL locale when it is made, so a program that set a
    // German one to format a number for a player wrote every scene, material and
    // prefab with "1,5" and a thousands separator - which the reader takes for a
    // different number or refuses. The finite-number guard is built on the classic
    // locale now. Checked with a comma locale made in code, so it needs nothing
    // installed on the machine.
    const std::locale previous = std::locale::global(std::locale(std::locale::classic(), new CommaNumpunct));

    std::ostringstream plain;
    plain << 1234.5f;
    const std::string withoutGuard = plain.str();

    std::ostringstream guarded;
    {
        FiniteNumbersOnly guard(guarded);
        guarded << 1234.5f << ' ' << 0.25f << ' ' << 1000000.0f;
    }
    std::locale::global(previous);

    CHECK_MSG(withoutGuard == "1.234,5", "the comma locale does reach a bare stream: " + withoutGuard);
    CHECK_MSG(guarded.str() == "1234.5 0.25 1e+06", "a guarded stream writes it the way a scene file reads it: " + guarded.str());
}

static void testTheOptInPhysicsSwitchesAreWrittenOnlyWhenOn() {
    // The switches that change what a tick computes (stable hull contact order, sorted
    // contact exits, the canonical orders, the ground plane's shapes). They are written
    // to a scene file only when ON, so a
    // scene that does not use them is byte for byte what it was - a game's
    // baselines and the committed scenes do not move - and an absent key is off.
    entt::registry plain;
    plain.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});
    const std::string off = SceneSerializer::SerializeToString(plain);
    CHECK_MSG(off.find("StableContactOrder") == std::string::npos &&
                  off.find("SortedContactExits") == std::string::npos &&
                  off.find("CanonicalOrder") == std::string::npos &&
                  off.find("CanonicalScriptOrder") == std::string::npos && off.find("GroundPlaneUsesShapes") == std::string::npos,
              "with all off, the scene text carries none of the keys");

    entt::registry on;
    PhysicsSettings settings;
    settings.stableContactOrder = true;
    settings.sortedContactExits = true;
    settings.canonicalOrder = true;
    settings.canonicalScriptOrder = true;
    settings.groundPlaneUsesShapes = true;
    on.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
    const std::string text = SceneSerializer::SerializeToString(on);
    CHECK_MSG(text.find("\"StableContactOrder\": true") != std::string::npos &&
                  text.find("\"SortedContactExits\": true") != std::string::npos &&
                  text.find("\"CanonicalOrder\": true") != std::string::npos &&
                  text.find("\"CanonicalScriptOrder\": true") != std::string::npos && text.find("\"GroundPlaneUsesShapes\": true") != std::string::npos,
              "with all on, all five keys are written");

    entt::registry loaded;
    CHECK_MSG(SceneSerializer::DeserializeFromString(loaded, text).ok, "and the text loads");
    const auto& read = loaded.ctx().get<PhysicsSettings>();
    CHECK(read.stableContactOrder && read.sortedContactExits);
    CHECK(read.canonicalOrder && read.canonicalScriptOrder);
    CHECK(read.groundPlaneUsesShapes);

    // A scene without the keys, loaded over one with them on, turns them OFF:
    // every world setting is assigned on a load, never inherited.
    CHECK(SceneSerializer::DeserializeFromString(loaded, off).ok);
    const auto& cleared = loaded.ctx().get<PhysicsSettings>();
    CHECK_MSG(!cleared.stableContactOrder && !cleared.sortedContactExits && !cleared.canonicalOrder && !cleared.canonicalScriptOrder &&
                  !cleared.groundPlaneUsesShapes,
              "a scene that does not ask for the switches does not inherit them");

    // Each switch has its own bit of the hash's `physics.switches` byte, so a world with one is not the world with another.
    std::set<uint64_t> hashes{StateHash::Compute(plain)};
    for (int which = 0; which < 5; ++which) {
        entt::registry one;
        PhysicsSettings only;
        (which == 0 ? only.stableContactOrder
         : which == 1 ? only.sortedContactExits
         : which == 2 ? only.canonicalOrder
         : which == 3 ? only.canonicalScriptOrder
                      : only.groundPlaneUsesShapes) = true;
        one.ctx().insert_or_assign<PhysicsSettings>(std::move(only));
        hashes.insert(StateHash::Compute(one));
    }
    CHECK_EQ(hashes.size(), std::size_t{6});
}

static void testAnInterpolatedEntityIsAnOptInAndNothingElseIsSaved() {
    // Card S17, step 4: the opt-in is the component's presence ("Interpolated": {}), its one authored number is written only when it is not
    // zero, and none of the runtime pose is ever written (a saved slide between two ticks that no longer exist would be wrong).
    entt::registry registry;
    const auto plain = registry.create();
    registry.emplace<TransformComponent>(plain);
    const std::string without = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(without.find("Interpolated") == std::string::npos, "an entity that is not interpolated writes no key: the scene is the bytes it was");

    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& interpolated = registry.emplace<InterpolatedTransformComponent>(entity);
    interpolated.captured = true;
    interpolated.currentPosition = glm::vec3(5.0f);
    interpolated.snapPending = true;
    std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("\"Interpolated\": {}") != std::string::npos, "the opt-in with no distance is an empty object");
    CHECK_MSG(text.find("TeleportDistance") == std::string::npos, "and a zero distance is not written");
    CHECK_MSG(text.find("captured") == std::string::npos && text.find("Captured") == std::string::npos && text.find("Previous") == std::string::npos &&
                  text.find("SnapPending") == std::string::npos,
              "and no runtime field is");

    interpolated.teleportDistance = 3.25f;
    text = SceneSerializer::SerializeToString(registry);
    CHECK(text.find("\"TeleportDistance\": 3.25") != std::string::npos);

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    int found = 0;
    for (const auto e : loaded.view<InterpolatedTransformComponent>()) {
        const auto& read = loaded.get<InterpolatedTransformComponent>(e);
        ++found;
        CHECK_MSG(read.teleportDistance == 3.25f && !read.captured && !read.snapPending && !read.automatic && read.currentPosition == glm::vec3(0.0f),
                  "it loads as a fresh component with its distance: the first tick seeds it");
    }
    CHECK_MSG(found == 1, "and only the entity that asked");

    // What the engine makes for itself is not the scene's: the switch is what is saved.
    registry.get<InterpolatedTransformComponent>(entity).automatic = true;
    CHECK_MSG(SceneSerializer::SerializeToString(registry).find("Interpolated") == std::string::npos, "an automatic component is not written");
    registry.get<InterpolatedTransformComponent>(entity).automatic = false;

    // A hand-edited file. What opts in is an object (whatever it holds) and the literal true; the shape that says no, false and null, is no opt-in, and so is a shape that says
    // nothing a person could mean (a number, a text, an array), which is also logged. An opt-in whose distance is a negative, a text or 1e999 has no limit: not an error, and not a
    // limit of the wrong sign. Each shape's components are COUNTED: a loop over what was found asserts nothing when nothing was, which is how a reader that opted nothing in once passed.
    // `warnings` is how many lines "neither an object nor true or false" the read logs: one for the three shapes nobody can have meant, none for the five that mean yes or no.
    struct Shape { const char* json; int components; int warnings; };
    const Shape shapes[] = {
        {"{\"TeleportDistance\": -4}", 1, 0}, {"{\"TeleportDistance\": \"far\"}", 1, 0}, {"{\"TeleportDistance\": 1e999}", 1, 0}, {"{}", 1, 0}, {"true", 1, 0},
        {"false", 0, 0}, {"null", 0, 0}, {"0", 0, 1}, {"1", 0, 1}, {"\"yes\"", 0, 1}, {"[1, 2]", 0, 1}, {"[true]", 0, 1},
    };
    for (const Shape& shape : shapes) {
        entt::registry odd;
        std::string edited = text;
        const size_t at = edited.find("\"Interpolated\": {");
        const size_t end = edited.find('}', at);
        CHECK_MSG(at != std::string::npos && end != std::string::npos, "the hostile cases start from a scene that has the key");
        if (at == std::string::npos || end == std::string::npos) continue;
        edited.replace(at, end - at + 1, std::string("\"Interpolated\": ") + shape.json);
        Log::Clear();
        CHECK_MSG(SceneSerializer::DeserializeFromString(odd, edited).ok, std::string("a scene with Interpolated = ") + shape.json + " loads");
        int warned = 0;
        for (const Log::Entry& entry : Log::Snapshot()) {
            if (entry.category == "ComponentCodec" && entry.message.find("neither an object nor true or false") != std::string::npos) ++warned;
        }
        CHECK_MSG(warned == shape.warnings, std::string("Interpolated = ") + shape.json + " logs " + std::to_string(shape.warnings) + " warning(s), not " + std::to_string(warned));
        int count = 0;
        for (const auto e : odd.view<InterpolatedTransformComponent>()) {
            ++count;
            CHECK_MSG(odd.get<InterpolatedTransformComponent>(e).teleportDistance == 0.0f && !odd.get<InterpolatedTransformComponent>(e).automatic,
                      std::string("an opt-in reads as no limit, and as the scene's own: ") + shape.json);
        }
        CHECK_MSG(count == shape.components, std::string("Interpolated = ") + shape.json + (shape.components ? " opts in" : " does not opt in"));
    }

    // Read applies onto an entity that may already have the component (a prefab applied to a reused instance): the scene's component is a FRESH one, so
    // a pose the instance was holding, a pending snap and the engine's `automatic` mark are not carried into it. (Found by the mutation pass: a read
    // into the existing component passed every case that started from an empty entity.)
    entt::registry reused;
    const auto instance = reused.create();
    reused.emplace<TransformComponent>(instance);
    auto& held = reused.emplace<InterpolatedTransformComponent>(instance);
    held.captured = true;
    held.automatic = true;
    held.snapPending = true;
    held.teleportDistance = 9.0f;
    held.currentPosition = glm::vec3(7.0f);
    Json::Value node;
    std::string error;
    CHECK(Json::Parse(R"({"Interpolated": {"TeleportDistance": 2}})", node, error));
    ComponentCodec::Read(reused, instance, node);
    const auto& fresh = reused.get<InterpolatedTransformComponent>(instance);
    CHECK_MSG(fresh.teleportDistance == 2.0f && !fresh.captured && !fresh.automatic && !fresh.snapPending && fresh.currentPosition == glm::vec3(0.0f),
              "a read over an existing component leaves a fresh one with the scene's distance");
}

static void testTheDynamicBodySwitchIsWrittenOnlyWhenOn() {
    // Card S17, step 4: PhysicsSettings::interpolateDynamicBodies, as the other opt-in switches: written only when on, absent is off, never inherited.
    entt::registry plain;
    plain.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});
    const std::string off = SceneSerializer::SerializeToString(plain);
    CHECK_MSG(off.find("InterpolateDynamicBodies") == std::string::npos, "with it off the scene text carries no key");

    entt::registry on;
    PhysicsSettings settings;
    settings.interpolateDynamicBodies = true;
    on.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
    const std::string text = SceneSerializer::SerializeToString(on);
    CHECK_MSG(text.find("\"InterpolateDynamicBodies\": true") != std::string::npos, "with it on the key is written");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    CHECK(loaded.ctx().get<PhysicsSettings>().interpolateDynamicBodies);
    CHECK(SceneSerializer::DeserializeFromString(loaded, off).ok);
    CHECK_MSG(!loaded.ctx().get<PhysicsSettings>().interpolateDynamicBodies, "a scene that does not ask does not inherit it");
}

// ---------------------------------------------------------------------------
// Format versions, and the registry that has no ids (stable entity ids, X2)
// ---------------------------------------------------------------------------

static void testSavedScenesCarryVersion3AndPrefabsAndMaterialsStayAt2() {
    // The scene format gained a per-entity Id and a header NextEntityId, which an older
    // build would drop and then save without, so it moves to 3 (AssetVersion.hpp says
    // why). A prefab file carries no id and a material never changed shape, so both stay
    // at 2 and an older build keeps loading them. Pinned as literals: the constants
    // above compare against themselves.
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Cube");
    registry.emplace<TransformComponent>(entity);

    CHECK_EQ(AssetVersion::kScene, 3);
    CHECK_EQ(AssetVersion::kPrefab, 2);
    CHECK_EQ(AssetVersion::kMaterial, 2);

    const std::string scenePath = "test_v3_roundtrip_tmp.scene";
    CHECK(SceneSerializer::Serialize(registry, scenePath).ok);
    CHECK_MSG(slurp(scenePath).find("\"Version\": 3,") != std::string::npos, "a saved scene says Version 3");
    entt::registry reloaded;
    CHECK(SceneSerializer::Deserialize(reloaded, scenePath).ok);
    std::remove(scenePath.c_str());

    const std::string prefabPath = "test_v3_roundtrip_tmp.prefab";
    CHECK(PrefabSerializer::SavePrefab(registry, entity, prefabPath).ok);
    CHECK_MSG(slurp(prefabPath).find("\"Version\": 2,") != std::string::npos, "a saved prefab still says Version 2");
    std::remove(prefabPath.c_str());

    MaterialAsset asset;
    asset.name = "Plain";
    CHECK_MSG(MaterialLibrary::Serialize(asset).find("\"Version\": 2,") != std::string::npos,
              "a saved material still says Version 2");

    // A scene one version past this build is refused with the newer-build message and
    // the open scene is left exactly as it was.
    const std::string future = "test_v4_tmp.scene";
    {
        std::ofstream file(future);
        file << R"({"Version": 4, "Scene": "Future", "Entities": [{"Tag": "Alien"}]})";
    }
    const SerializationResult refused = SceneSerializer::Deserialize(reloaded, future);
    std::remove(future.c_str());
    CHECK_MSG(!refused.ok, "Version 4 is newer than this build reads");
    CHECK_MSG(refused.message.find("newer build") != std::string::npos &&
                  refused.message.find("reads up to 3") != std::string::npos &&
                  refused.message.find("untouched") != std::string::npos,
              refused.message);
    CHECK_EQ(countEntities(reloaded), size_t{1});

    // A Version 2 scene loads, through Migrate, and is what it always was.
    const std::string old = "test_v2_tmp.scene";
    {
        std::ofstream file(old);
        file << R"({"Version": 2, "Scene": "Old", "Entities": [{"Tag": "Veteran",
                    "Transform": {"Position": [1.0, 2.0, 3.0], "Rotation": [0.0, 0.0, 0.0], "Scale": [1.0, 1.0, 1.0]}}]})";
    }
    entt::registry migrated;
    const SerializationResult loaded = SceneSerializer::Deserialize(migrated, old);
    std::remove(old.c_str());
    CHECK_MSG(loaded.ok, loaded.message);
    CHECK_EQ(countEntities(migrated), size_t{1});
    CHECK_MSG(!migrated.ctx().get<PhysicsSettings>().hasGroundPlane,
              "the 1-to-2 plane migration did not run on a Version 2 file");

    // A prefab this build writes at 2 (one entity) or at 3 (a TREE of them, card S5) is read by this build; one that
    // says 4 is the future's, and is refused as newer. (This case said 3 before a tree prefab was version 3: the
    // number moved with the format, and only the prefab reader's own maximum did, which test_prefabtree holds against
    // the scene and material readers.)
    const std::string newerPrefab = "test_v3_prefab_tmp.prefab";
    {
        std::ofstream file(newerPrefab, std::ios::binary);
        file << "{\"Version\": 4, \"Tag\": \"Future\"}\n";
    }
    entt::registry spawnInto;
    SerializationResult prefabResult;
    CHECK_MSG(PrefabSerializer::InstantiatePrefab(spawnInto, newerPrefab, &prefabResult) == entt::null,
              "a Version 4 prefab is newer than a prefab can be, and is refused");
    std::filesystem::remove(newerPrefab);
    CHECK_MSG(prefabResult.message.find("newer build") != std::string::npos &&
                  prefabResult.message.find("reads up to 3") != std::string::npos,
              prefabResult.message);
    PrefabSerializer::ClearCache();
}

// The text the engine wrote for this registry BEFORE stable ids existed (version 2,
// captured from the pre-change build), kept byte for byte. A registry that has no ids
// must still write exactly this, apart from the number after "Version".
static const char* const kGoldenWithoutIds = R"GOLDEN({
  "Version": 2,
  "Scene": "MainScene",
  "Physics": { "Gravity": [0, -9.81, 0], "GroundPlane": false, "GroundPlaneY": 0 },
  "Simulation": { "TickRate": 60 },
  "Environment": { "Hdri": "", "Intensity": 1 },
  "Rendering": { "BloomThreshold": 1, "BloomSoftKnee": 0.5, "BloomIntensity": 0.55, "Exposure": 1, "FogDensity": 0, "FogColor": [0.55, 0.6, 0.68], "Background": "Sky", "BackgroundColor": [0.086, 0.102, 0.133] },
  "Entities": [
    {
      "Tag": "Anchor",
      "Transform": {
        "Position": [1, 2, 3],
        "Rotation": [0, 0, 0],
        "Scale": [1, 1, 1]
      },
      "HasRenderable": false
    },
    {
      "Parent": 0,
      "JointConnectedBody": 0,
      "Tag": "Arm",
      "Transform": {
        "Position": [0, 0.1, 0],
        "Rotation": [0, 0, 0],
        "Scale": [1, 1, 1]
      },
      "RigidBody": {
        "Velocity": [0, 0, 0],
        "Mass": 1,
        "UseGravity": true,
        "Restitution": 0.3,
        "Friction": 0.4,
        "LinearDamping": 0,
        "AngularVelocity": [0, 0, 0],
        "AngularDamping": 0.05,
        "FreezeRotation": false,
        "LockPosition": [false, false, false],
        "LockRotation": [false, false, false],
        "AllowSleep": true,
        "IsKinematic": false
      },
      "BoxCollider": { "Size": [1, 1, 1], "Center": [0, 0, 0], "IsTrigger": false, "Layer": 1, "CollidesWith": 4294967295 },
      "Joint": { "Type": 0, "Anchor": [0, 0, 0], "ConnectedAnchor": [0, 0, 0], "Axis": [0, 1, 0], "ConnectedAxis": [0, 1, 0], "Distance": 2, "Rope": false, "UseLimit": false, "MinAngle": -1.5708, "MaxAngle": 1.5708, "UseSpring": false, "SpringFrequency": 0, "SpringDamping": 1, "SpringRestAngle": 0, "UseMotor": false, "MotorSpeed": 0, "MaxMotorTorque": 10, "BreakForce": 0, "BreakTorque": 0, "SolveOrder": 0, "Stiffness": 0.8, "Enabled": true },
      "HasRenderable": false
    },
    {
      "Tag": "Lamp",
      "Transform": {
        "Position": [-0.25, 4, 0.5],
        "Rotation": [0, 0, 0],
        "Scale": [1, 1, 1]
      },
      "Light": {
        "Type": 0,
        "Direction": [0.6, 1, 0.5],
        "Color": [1, 0.95, 0.85],
        "Ambient": [0.12, 0.12, 0.14],
        "AmbientGround": [0.1, 0.09, 0.08],
        "Intensity": 1.2,
        "Range": 25,
        "InnerAngle": 0.35,
        "OuterAngle": 0.52,
        "CastsShadow": true
      },
      "HasRenderable": false
    }
  ]
}
)GOLDEN";

static void testARegistryWithNoIdsSerialisesAsItAlwaysDidExceptTheVersion() {
    entt::registry registry;
    const auto anchor = registry.create();
    registry.emplace<TagComponent>(anchor, "Anchor");
    registry.emplace<TransformComponent>(anchor, glm::vec3(1.0f, 2.0f, 3.0f));
    const auto arm = registry.create();
    registry.emplace<TagComponent>(arm, "Arm");
    registry.emplace<TransformComponent>(arm, glm::vec3(0.0f, 0.1f, 0.0f));
    registry.emplace<HierarchyComponent>(arm, anchor);
    registry.emplace<RigidBodyComponent>(arm);
    registry.emplace<BoxColliderComponent>(arm);
    registry.emplace<JointComponent>(arm).connectedBody = anchor;
    const auto lamp = registry.create();
    registry.emplace<TagComponent>(lamp, "Lamp");
    registry.emplace<TransformComponent>(lamp, glm::vec3(-0.25f, 4.0f, 0.5f));
    registry.emplace<LightComponent>(lamp);

    std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("\"Id\"") == std::string::npos && text.find("NextEntityId") == std::string::npos,
              "a registry nobody gave ids writes no Id and no NextEntityId");

    const std::string now = "\"Version\": " + std::to_string(AssetVersion::kScene) + ",";
    const auto at = text.find(now);
    CHECK_MSG(at != std::string::npos, "the writer stamps the scene version");
    if (at != std::string::npos) text.replace(at, now.size(), "\"Version\": 2,");
    CHECK_MSG(text == kGoldenWithoutIds,
              "the text is what the engine wrote before ids existed, apart from the version number");
}

static void testASnapshotKeepsEveryFloatAndAFileKeepsItsSixDigits() {
    // The editor's Play snapshot and undo history are written at the digits that
    // read back as the same float. A scene FILE is not: it keeps the stream's six,
    // which is what is on disk, what a game's byte-exact baselines hold and what
    // a person reads - SerializeToString and Serialize are untouched.
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Precise");
    registry.emplace<TransformComponent>(entity, glm::vec3(1234.5678f, 0.0f, 0.0f));

    const std::string file = SceneSerializer::SerializeToString(registry);
    const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);
    // The float nearest 1234.5678 is 1234.5677490..., which nine digits write as
    // 1234.56775 and six write as 1234.57.
    CHECK_MSG(file.find("1234.57") != std::string::npos && file.find("1234.5677") == std::string::npos,
              "a scene file still writes six significant digits");
    CHECK_MSG(snapshot.find("1234.56775") != std::string::npos,
              "and a snapshot writes enough to name the float exactly");

    entt::registry restored;
    CHECK(SceneSerializer::DeserializeFromString(restored, snapshot).ok);
    float x = 0.0f;
    for (auto e : restored.view<TransformComponent>()) x = restored.get<TransformComponent>(e).position.x;
    const float original = 1234.5678f;
    CHECK_MSG(std::memcmp(&x, &original, sizeof(x)) == 0, "the snapshot reads back as the same bits");

    // Stable across a round trip, which EditHistory's change detection relies on.
    CHECK_MSG(SceneSerializer::SerializeSnapshot(restored) == snapshot,
              "a snapshot written, read and written again is the same text");
}

static void testLoadingASceneReplacesTheWorldPhysicsRatherThanKeepingIt() {
    // registry.clear() does not touch the context, so a scene loaded over
    // another one would inherit the previous scene's gravity and keep a ground
    // plane it never asked for. That is the kind of leak that shows up as one
    // level behaving like the level before it.
    entt::registry registry;
    PhysicsSettings stale;
    stale.gravity = glm::vec3(0.0f, -30.0f, 0.0f);
    stale.hasGroundPlane = true;
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(stale));

    // Written at the CURRENT version deliberately. An older scene is migrated
    // into keeping the ground plane it was authored against, which is the test
    // below; this one is about a current scene that simply says nothing.
    const std::string path = "test_physics_plain_tmp.scene";
    {
        std::ofstream f(path);
        f << R"({"Version": )" << AssetVersion::kScene << R"(, "Scene": "Plain", "Entities": [
                  {"Tag": "Cube",
                   "Transform": {"Position": [0.0, 0.0, 0.0],
                                 "Rotation": [0.0, 0.0, 0.0],
                                 "Scale": [1.0, 1.0, 1.0]}}]})";
    }

    const auto result = SceneSerializer::Deserialize(registry, path);
    std::remove(path.c_str());
    CHECK_MSG(result.ok, "the scene must load: " + result.message);

    const auto& settings = registry.ctx().get<PhysicsSettings>();
    CHECK_NEAR(settings.gravity.y, -9.81f);
    CHECK_MSG(!settings.hasGroundPlane,
              "a scene that does not ask for a ground plane must not inherit one");
}


static void testAnOlderSceneKeepsTheGroundPlaneItWasAuthoredAgainst() {
    // The world ground plane used to be unconditional, so a level needed a
    // collider only under the parts you could fall off. Every scene written
    // before the switch leans on that, and reading one with the new default
    // would drop everything in it out of the world with no message.
    //
    // This is what AssetVersion::Migrate exists for, and until now it was an
    // empty hook. The bar is not "the file still parses", it is "the scene still
    // behaves as its author built it".
    const std::string path = "test_old_scene_tmp.scene";
    {
        std::ofstream f(path);
        f << R"({"Version": 1, "Scene": "Old", "Entities": [
                  {"Tag": "Crate",
                   "Transform": {"Position": [0.0, 4.0, 0.0],
                                 "Rotation": [0.0, 0.0, 0.0],
                                 "Scale": [1.0, 1.0, 1.0]}}]})";
    }

    entt::registry registry;
    const auto result = SceneSerializer::Deserialize(registry, path);
    std::remove(path.c_str());

    CHECK_MSG(result.ok, "an older scene must still load: " + result.message);
    CHECK_MSG(registry.ctx().contains<PhysicsSettings>(),
              "an older scene must come back with physics settings");
    CHECK_MSG(registry.ctx().get<PhysicsSettings>().hasGroundPlane,
              "a scene older than the switch must keep the ground plane it was "
              "authored against");

    // And an unversioned scene - everything written before versions existed -
    // is older still, so it gets the same treatment.
    const std::string ancient = "test_ancient_scene_tmp.scene";
    {
        std::ofstream f(ancient);
        f << R"({"Scene": "Ancient", "Entities": []})";
    }
    entt::registry old;
    const auto ancientResult = SceneSerializer::Deserialize(old, ancient);
    std::remove(ancient.c_str());
    CHECK_MSG(ancientResult.ok, "an unversioned scene must still load");
    CHECK_MSG(old.ctx().get<PhysicsSettings>().hasGroundPlane,
              "and must keep its ground plane too");
}

static void testAnOlderSceneThatSaysWhatItWantsIsTakenAtItsWord() {
    // The migration fills a gap, it does not overrule. A file that predates the
    // version bump but already carries the key was hand-edited to say something,
    // and quietly replacing it would be the migration lying about the author's
    // intent.
    const std::string path = "test_old_explicit_tmp.scene";
    {
        std::ofstream f(path);
        f << R"({"Version": 1, "Scene": "Old",
                 "Physics": {"GroundPlane": false},
                 "Entities": []})";
    }

    entt::registry registry;
    const auto result = SceneSerializer::Deserialize(registry, path);
    std::remove(path.c_str());

    CHECK_MSG(result.ok, "the scene must load: " + result.message);
    CHECK_MSG(!registry.ctx().get<PhysicsSettings>().hasGroundPlane,
              "a scene that says it wants no ground plane must not be given one");
}


static void testInstantiatingAPrefabTwiceParsesItOnce() {
    // Every spawn used to open the file, read it into a string and run the
    // whole JSON parser over it, to produce a document identical to the last
    // one. A game that spawns units from a prefab does that at whatever rate it
    // spawns units.
    PrefabSerializer::ClearCache();
    CHECK_EQ(PrefabSerializer::CachedPrefabCount(), size_t{0});

    entt::registry registry;
    const auto source = registry.create();
    registry.emplace<TagComponent>(source, "Grunt");
    registry.emplace<TransformComponent>(source, glm::vec3(1.0f, 2.0f, 3.0f));
    CHECK(PrefabSerializer::SavePrefab(registry, source, kPrefab).ok);

    // Saving drops the cache, so this starts from nothing either way.
    CHECK_EQ(PrefabSerializer::CachedPrefabCount(), size_t{0});

    entt::registry target;
    for (int i = 0; i < 25; ++i) {
        const auto spawned = PrefabSerializer::InstantiatePrefab(target, kPrefab);
        CHECK_MSG(spawned != entt::null, "spawn " + std::to_string(i) + " must succeed");
    }

    CHECK_MSG(PrefabSerializer::CachedPrefabCount() == 1,
              "twenty-five spawns must parse one document: got " +
                  std::to_string(PrefabSerializer::CachedPrefabCount()));

    // And every one of them is a real, complete entity - a cache that handed
    // back something emptier after the first would be worse than the parse.
    int count = 0;
    for (auto entity : target.view<TagComponent>()) {
        CHECK(target.get<TagComponent>(entity).tag == "Grunt");
        CHECK_NEAR(target.get<TransformComponent>(entity).position.y, 2.0f);
        ++count;
    }
    CHECK_EQ(count, 25);

    std::remove(kPrefab.c_str());
    PrefabSerializer::ClearCache();
}

static void testSavingAPrefabInvalidatesWhatWasParsedFromIt() {
    // Otherwise saving a prefab and dragging it straight back into the scene
    // gives you the version it used to be, which is the kind of thing that
    // reads as "the editor did not save my change".
    PrefabSerializer::ClearCache();

    entt::registry registry;
    const auto source = registry.create();
    registry.emplace<TagComponent>(source, "Before");
    registry.emplace<TransformComponent>(source);
    CHECK(PrefabSerializer::SavePrefab(registry, source, kPrefab).ok);

    entt::registry target;
    const auto first = PrefabSerializer::InstantiatePrefab(target, kPrefab);
    CHECK(first != entt::null);
    CHECK(target.get<TagComponent>(first).tag == "Before");

    // Change it and save over the same path.
    registry.get<TagComponent>(source).tag = "After";
    CHECK(PrefabSerializer::SavePrefab(registry, source, kPrefab).ok);

    const auto second = PrefabSerializer::InstantiatePrefab(target, kPrefab);
    CHECK(second != entt::null);
    CHECK_MSG(target.get<TagComponent>(second).tag == "After",
              "the second spawn must be the saved version, not the cached one");

    std::remove(kPrefab.c_str());
    PrefabSerializer::ClearCache();
}

static void testABrokenPrefabIsNotCached() {
    // Caching a failure would make a prefab that was broken once stay broken
    // until the editor restarts, even after the file is fixed.
    PrefabSerializer::ClearCache();

    {
        std::ofstream f(kPrefab);
        f << "{ this is not json";
    }

    entt::registry target;
    SerializationResult result;
    CHECK_MSG(PrefabSerializer::InstantiatePrefab(target, kPrefab, &result) == entt::null,
              "a malformed prefab must not instantiate");
    CHECK(!result.ok);
    CHECK_MSG(PrefabSerializer::CachedPrefabCount() == 0,
              "and must not be remembered as if it had");

    // Fixed on disk, and it works without anyone clearing anything.
    {
        entt::registry registry;
        const auto source = registry.create();
        registry.emplace<TagComponent>(source, "Fixed");
        registry.emplace<TransformComponent>(source);
        CHECK(PrefabSerializer::SavePrefab(registry, source, kPrefab).ok);
    }
    const auto repaired = PrefabSerializer::InstantiatePrefab(target, kPrefab);
    CHECK_MSG(repaired != entt::null, "a repaired prefab must load");
    CHECK(target.get<TagComponent>(repaired).tag == "Fixed");

    std::remove(kPrefab.c_str());
    PrefabSerializer::ClearCache();
}

static void testAStackAndItsRankingSurviveARoundTrip() {
    // A container decides where its children go, so losing it on save does not
    // lose a stack - it scatters every child back to whatever anchor it stopped
    // using when it joined one. And losing the ranking is worse than losing the
    // stack: the children stay together and quietly re-order, which reads as
    // the menu being written wrong rather than as the file being lossy.
    const std::string path = "test_uistack_tmp.scene";

    {
        entt::registry registry;

        const auto menu = registry.create();
        registry.emplace<TagComponent>(menu, "PauseMenu");
        registry.emplace<TransformComponent>(menu);
        auto& stack = registry.emplace<UIStackComponent>(menu);
        stack.horizontal = true;
        stack.anchor = UIAnchor::BottomRight;
        stack.offset = glm::vec2(-24.0f, -16.0f);
        stack.spacing = 13.5f;
        stack.visible = false;

        const auto second = registry.create();
        registry.emplace<TagComponent>(second, "Quit");
        registry.emplace<TransformComponent>(second);
        registry.emplace<UIPanelComponent>(second);
        registry.emplace<UIOrderComponent>(second).order = 9;

        // Zero, written on purpose. It is the default, so a codec that skips
        // defaults drops it - and this child then ranks behind the one that
        // kept its 9 instead of in front of it.
        const auto first = registry.create();
        registry.emplace<TagComponent>(first, "Resume");
        registry.emplace<TransformComponent>(first);
        registry.emplace<UIPanelComponent>(first);
        registry.emplace<UIOrderComponent>(first).order = 0;

        CHECK_MSG(SceneSerializer::Serialize(registry, path).ok, "the scene must save");
    }

    entt::registry loaded;
    const auto result = SceneSerializer::Deserialize(loaded, path);
    std::remove(path.c_str());
    CHECK_MSG(result.ok, "the scene must load: " + result.message);

    entt::entity menu = entt::null, resume = entt::null, quit = entt::null;
    for (auto [entity, tag] : loaded.view<TagComponent>().each()) {
        if (tag.tag == "PauseMenu") menu = entity;
        if (tag.tag == "Resume") resume = entity;
        if (tag.tag == "Quit") quit = entity;
    }
    CHECK_MSG(menu != entt::null, "the stack entity must survive");
    CHECK_MSG(resume != entt::null && quit != entt::null, "both children must survive");
    if (menu == entt::null || resume == entt::null || quit == entt::null) return;

    const auto* stack = loaded.try_get<UIStackComponent>(menu);
    CHECK_MSG(stack != nullptr, "the scene lost its UIStackComponent");
    if (stack == nullptr) return;
    CHECK_MSG(stack->horizontal, "the axis must survive");
    CHECK(stack->anchor == UIAnchor::BottomRight);
    CHECK_NEAR(stack->offset.x, -24.0f);
    CHECK_NEAR(stack->offset.y, -16.0f);
    CHECK_NEAR(stack->spacing, 13.5f);
    CHECK_MSG(!stack->visible, "a hidden stack must load hidden");

    const auto* ranked = loaded.try_get<UIOrderComponent>(quit);
    CHECK_MSG(ranked != nullptr, "the scene lost its UIOrderComponent");
    if (ranked != nullptr) CHECK_EQ(ranked->order, 9);

    const auto* zero = loaded.try_get<UIOrderComponent>(resume);
    CHECK_MSG(zero != nullptr, "an order of zero is a choice and must be written");
    if (zero != nullptr) CHECK_EQ(zero->order, 0);
}

static void testAShapeSurvivesARoundTripIncludingItsKind() {
    // The kind is an enum written as an integer, which is the field most worth
    // a test: a ring that comes back as a disc is a solid blob where an outline
    // was, and nothing about the file says anything went wrong.
    const std::string path = "test_uishape_tmp.scene";

    {
        entt::registry registry;
        const auto entity = registry.create();
        registry.emplace<TagComponent>(entity, "OrderMarker");
        registry.emplace<TransformComponent>(entity);
        auto& shape = registry.emplace<UIShapeComponent>(entity);
        shape.kind = UIShapeComponent::Kind::Line;
        shape.worldSpace = false;
        shape.anchor = UIAnchor::BottomLeft;
        shape.offset = glm::vec2(11.0f, -7.0f);
        shape.radius = 55.5f;
        shape.endpoint = glm::vec3(3.0f, -4.0f, 5.0f);
        shape.thickness = 2.5f;
        shape.segments = 64;
        shape.color = glm::vec4(0.25f, 0.5f, 0.75f, 0.5f);
        shape.visible = false;

        CHECK_MSG(SceneSerializer::Serialize(registry, path).ok, "the scene must save");
    }

    entt::registry loaded;
    const auto result = SceneSerializer::Deserialize(loaded, path);
    std::remove(path.c_str());
    CHECK_MSG(result.ok, "the scene must load: " + result.message);

    entt::entity marker = entt::null;
    for (auto [entity, tag] : loaded.view<TagComponent>().each()) {
        if (tag.tag == "OrderMarker") marker = entity;
    }
    CHECK_MSG(marker != entt::null, "the marker must survive");
    if (marker == entt::null) return;

    const auto* shape = loaded.try_get<UIShapeComponent>(marker);
    CHECK_MSG(shape != nullptr, "the scene lost its UIShapeComponent");
    if (shape == nullptr) return;

    CHECK(shape->kind == UIShapeComponent::Kind::Line);
    CHECK_MSG(!shape->worldSpace, "a screen-space shape must load screen-space");
    CHECK(shape->anchor == UIAnchor::BottomLeft);
    CHECK_NEAR(shape->offset.x, 11.0f);
    CHECK_NEAR(shape->offset.y, -7.0f);
    CHECK_NEAR(shape->radius, 55.5f);
    CHECK_NEAR(shape->endpoint.x, 3.0f);
    CHECK_NEAR(shape->endpoint.z, 5.0f);
    CHECK_NEAR(shape->thickness, 2.5f);
    CHECK_EQ(shape->segments, 64);
    CHECK_NEAR(shape->color.w, 0.5f);
    CHECK_MSG(!shape->visible, "a hidden shape must load hidden");
}

static void testTheBackgroundSurvivesARoundTripAndDefaultsToTheSky() {
    // A game could not choose what was behind everything. The sky pass ran
    // whenever a sky pipeline existed, which is always, and the colour behind
    // it was a literal in the renderer - so every 2D scene, where the
    // background is most of the frame, got a procedural horizon.
    const std::string path = "test_background_tmp.scene";

    {
        entt::registry registry;
        RenderSettings look;
        look.background = RenderSettings::Background::Color;

        // NOT the default colour, which is what the first version of this
        // test wrote. A mutation that deleted the read entirely still passed,
        // because a value that never loaded and a value that loaded to exactly
        // what it already was are the same number - so the check could only
        // ever have failed if the field were corrupted, never if it were
        // ignored.
        look.backgroundColor[0] = 0.31f;
        look.backgroundColor[1] = 0.62f;
        look.backgroundColor[2] = 0.93f;
        registry.ctx().insert_or_assign<RenderSettings>(std::move(look));

        const auto entity = registry.create();
        registry.emplace<TagComponent>(entity, "Flat");
        CHECK_MSG(SceneSerializer::Serialize(registry, path).ok, "the scene must save");
    }

    entt::registry loaded;
    const auto result = SceneSerializer::Deserialize(loaded, path);
    CHECK_MSG(result.ok, "and load: " + result.message);

    const auto& look = loaded.ctx().get<RenderSettings>();
    CHECK_MSG(look.background == RenderSettings::Background::Color, "the choice comes back");
    CHECK_MSG(!look.drawsSky(), "and the pass that would paint over it is not recorded");
    CHECK_NEAR(look.backgroundColor[0], 0.31f);
    CHECK_NEAR(look.backgroundColor[1], 0.62f);
    CHECK_NEAR(look.backgroundColor[2], 0.93f);

    const RenderSettings untouched;
    CHECK_MSG(look.backgroundColor[0] != untouched.backgroundColor[0],
              "and it is not merely the default arriving by another route");

    // Written as a WORD, so the file can be read and hand-edited. A number
    // would mean something else the day a third mode lands in the middle.
    std::ifstream file(path);
    const std::string text((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    file.close();
    std::remove(path.c_str());
    CHECK_MSG(text.find("\"Background\": \"Color\"") != std::string::npos,
              "the mode is a word in the file, not an index");

    // EVERY SCENE WRITTEN BEFORE THIS EXISTED has no key here, and must keep
    // the background it has always had. A default of Colour would repaint a
    // hundred scenes on load.
    entt::registry old;
    const std::string oldPath = "test_background_old_tmp.scene";
    {
        std::ofstream out(oldPath);
        out << "{\n  \"Version\": 2,\n  \"Scene\": \"Old\",\n"
            << "  \"Rendering\": { \"BloomThreshold\": 1, \"Exposure\": 1 },\n"
            << "  \"Entities\": []\n}\n";
    }
    CHECK(SceneSerializer::Deserialize(old, oldPath).ok);
    std::remove(oldPath.c_str());
    CHECK_MSG(old.ctx().get<RenderSettings>().drawsSky(),
              "a scene that says nothing about its background still gets the sky");

    // And a word nobody recognises falls back to the visible default rather
    // than to a flat colour, which would look deliberate.
    entt::registry future;
    const std::string futurePath = "test_background_future_tmp.scene";
    {
        std::ofstream out(futurePath);
        out << "{\n  \"Version\": 2,\n  \"Scene\": \"Future\",\n"
            << "  \"Rendering\": { \"Background\": \"Panorama\" },\n"
            << "  \"Entities\": []\n}\n";
    }
    CHECK(SceneSerializer::Deserialize(future, futurePath).ok);
    std::remove(futurePath.c_str());
    CHECK_MSG(future.ctx().get<RenderSettings>().drawsSky(),
              "an unknown mode is the sky, not a black screen nobody can explain");
}

static void testTheEncodingSurvivesARoundTripAsWordsWrittenOnlyWhenChosen() {
    // What the scene target's numbers mean, and whether the output is cut to
    // 16 bits. A 2D game that opts into display-encoded values and loses the
    // choice on reload is drawn through the tone map again, which looks like
    // every colour quietly went grey - so both have to come back.
    const std::string path = "test_encoding_tmp.scene";
    {
        entt::registry registry;
        RenderSettings look;
        look.encoding = RenderSettings::SceneEncoding::DisplayEncoded;
        look.quantize = RenderSettings::OutputQuantize::Rgb565;
        registry.ctx().insert_or_assign<RenderSettings>(std::move(look));
        CHECK_MSG(SceneSerializer::Serialize(registry, path).ok, "the scene must save");
    }
    const std::string text = readWholeFile(path);
    CHECK_MSG(text.find("\"Encoding\": \"DisplayEncoded\"") != std::string::npos,
              "the encoding is a word in the file, not an index");
    CHECK_MSG(text.find("\"Quantize\": \"Rgb565\"") != std::string::npos,
              "and so is the quantisation");

    entt::registry loaded;
    const auto result = SceneSerializer::Deserialize(loaded, path);
    std::remove(path.c_str());
    CHECK_MSG(result.ok, "and load: " + result.message);
    const auto& look = loaded.ctx().get<RenderSettings>();
    CHECK_MSG(look.encoding == RenderSettings::SceneEncoding::DisplayEncoded, "the encoding comes back");
    CHECK_MSG(look.quantize == RenderSettings::OutputQuantize::Rgb565, "and the quantisation");
    CHECK_MSG(!look.decodesColourTextures(), "and a display-encoded scene decodes no colour texture");

    // The middle mode on its own, so a reader that mapped every non-default
    // word to DisplayEncoded would be caught.
    const std::string middlePath = "test_encoding_middle_tmp.scene";
    {
        entt::registry registry;
        RenderSettings middle;
        middle.encoding = RenderSettings::SceneEncoding::LinearNoToneMap;
        registry.ctx().insert_or_assign<RenderSettings>(std::move(middle));
        CHECK(SceneSerializer::Serialize(registry, middlePath).ok);
    }
    const std::string middleText = readWholeFile(middlePath);
    entt::registry middleLoaded;
    CHECK(SceneSerializer::Deserialize(middleLoaded, middlePath).ok);
    std::remove(middlePath.c_str());
    CHECK_MSG(middleText.find("\"Encoding\": \"LinearNoToneMap\"") != std::string::npos, "written as its word");
    CHECK_MSG(middleText.find("\"Quantize\"") == std::string::npos, "with no quantisation key, since it is off");
    CHECK_MSG(middleLoaded.ctx().get<RenderSettings>().encoding == RenderSettings::SceneEncoding::LinearNoToneMap,
              "and read back as itself");
    CHECK_MSG(middleLoaded.ctx().get<RenderSettings>().decodesColourTextures(),
              "a linear scene without a tone map still decodes its colour textures");

    // DEFAULTS ARE NOT WRITTEN. Every scene in the tree saves to the bytes it
    // saved to before these keys existed, which is what lets a scene file's
    // diff show a real choice rather than two new keys on every save.
    const std::string plainPath = "test_encoding_plain_tmp.scene";
    {
        entt::registry registry;
        registry.ctx().insert_or_assign<RenderSettings>(RenderSettings{});
        CHECK(SceneSerializer::Serialize(registry, plainPath).ok);
    }
    const std::string plainText = readWholeFile(plainPath);
    std::remove(plainPath.c_str());
    CHECK_MSG(plainText.find("\"Rendering\"") != std::string::npos, "the rendering block is still written");
    CHECK_MSG(plainText.find("Encoding") == std::string::npos, "but no encoding key at the default");
    CHECK_MSG(plainText.find("Quantize") == std::string::npos, "and no quantisation key at the default");

    // A word nobody recognises is the default chain, as an unknown background
    // is the sky - and a scene loaded over a display-encoded one does not
    // inherit its encoding.
    entt::registry future;
    RenderSettings stale;
    stale.encoding = RenderSettings::SceneEncoding::DisplayEncoded;
    stale.quantize = RenderSettings::OutputQuantize::Rgb565;
    future.ctx().insert_or_assign<RenderSettings>(std::move(stale));
    const std::string futurePath = "test_encoding_future_tmp.scene";
    {
        std::ofstream out(futurePath);
        out << "{\n  \"Version\": 2,\n  \"Scene\": \"Future\",\n"
            << "  \"Rendering\": { \"Encoding\": \"Gamma24\", \"Quantize\": \"Rgb444\" },\n"
            << "  \"Entities\": []\n}\n";
    }
    CHECK(SceneSerializer::Deserialize(future, futurePath).ok);
    std::remove(futurePath.c_str());
    CHECK_MSG(future.ctx().get<RenderSettings>().encoding == RenderSettings::SceneEncoding::LinearHdr,
              "an unknown encoding is the linear chain, not the one the last scene had");
    CHECK_MSG(future.ctx().get<RenderSettings>().quantize == RenderSettings::OutputQuantize::None,
              "and an unknown quantisation is none");
}

static void testTheShadowSettingsAreWrittenOnlyWhenChosenAndAnOldFileReadsTheDefaults() {
    // HK5 step 1: how far the sun's shadows reach and how the splits are spaced. The renderer had both and passed neither, so a
    // scene that says nothing must read as 60 and 0.85 and save as the bytes it always did.
    const std::string path = "test_shadowsettings_tmp.scene";
    const auto write = [&](const RenderSettings& look) {
        entt::registry registry;
        registry.ctx().insert_or_assign<RenderSettings>(RenderSettings(look));
        CHECK_MSG(SceneSerializer::Serialize(registry, path).ok, "the scene must save");
        const std::string text = readWholeFile(path);
        std::remove(path.c_str());
        return text;
    };

    // THE BYTES A DEFAULT SCENE HAD BEFORE THESE KEYS EXISTED, stored: the writer before this change wrote exactly this line.
    const std::string stored =
        "  \"Rendering\": { \"BloomThreshold\": 1, \"BloomSoftKnee\": 0.5, \"BloomIntensity\": 0.55, \"Exposure\": 1, "
        "\"FogDensity\": 0, \"FogColor\": [0.55, 0.6, 0.68], \"Background\": \"Sky\", \"BackgroundColor\": [0.086, 0.102, 0.133] },\n";
    CHECK_MSG(write(RenderSettings{}).find(::test::textModeBytes(stored)) != std::string::npos, "a scene at the defaults writes the same bytes as before");

    RenderSettings look;
    look.shadowDistance = 200.0f;
    look.shadowSplitLambda = 0.5f;
    const std::string chosen = write(look);
    CHECK_MSG(chosen.find("\"ShadowDistance\": 200") != std::string::npos, "the distance is written by name");
    CHECK_MSG(chosen.find("\"ShadowSplitLambda\": 0.5") != std::string::npos, "and the split lambda");

    // Each on its own: one choice writes one key.
    RenderSettings onlyDistance;
    onlyDistance.shadowDistance = 30.0f;
    const std::string distanceText = write(onlyDistance);
    CHECK_MSG(distanceText.find("ShadowDistance") != std::string::npos && distanceText.find("ShadowSplitLambda") == std::string::npos,
              "a changed distance writes the distance alone");
    RenderSettings onlyLambda;
    onlyLambda.shadowSplitLambda = 0.25f;
    const std::string lambdaText = write(onlyLambda);
    CHECK_MSG(lambdaText.find("ShadowSplitLambda") != std::string::npos && lambdaText.find("ShadowDistance") == std::string::npos,
              "and a changed lambda the lambda alone");

    // A round trip, and a snapshot (Play, undo, a checkpoint) which carries nine digits.
    entt::registry snapshotted;
    RenderSettings fine;
    fine.shadowDistance = 123.456789f;
    fine.shadowSplitLambda = 0.123456789f;
    snapshotted.ctx().insert_or_assign<RenderSettings>(RenderSettings(fine));
    const std::string snapshot = SceneSerializer::SerializeSnapshot(snapshotted);
    entt::registry restored;
    CHECK(SceneSerializer::DeserializeFromString(restored, snapshot).ok);
    CHECK_MSG(restored.ctx().get<RenderSettings>().shadowDistance == fine.shadowDistance &&
                  restored.ctx().get<RenderSettings>().shadowSplitLambda == fine.shadowSplitLambda,
              "a snapshot gives both back to the bit");

    // A scene written before the keys existed loads with the defaults, over a registry that had tuned them.
    entt::registry stale;
    stale.ctx().insert_or_assign<RenderSettings>(RenderSettings(look));
    {
        std::ofstream out(path);
        out << "{\n  \"Version\": 2,\n  \"Scene\": \"Old\",\n  \"Rendering\": { \"Exposure\": 1 },\n  \"Entities\": []\n}\n";
    }
    CHECK(SceneSerializer::Deserialize(stale, path).ok);
    std::remove(path.c_str());
    CHECK_NEAR(stale.ctx().get<RenderSettings>().shadowDistance, 60.0f);
    CHECK_NEAR(stale.ctx().get<RenderSettings>().shadowSplitLambda, 0.85f);
}

static void testTheHeightFogKeysAreWrittenOnlyWithAFalloffAndAnOldFileReadsNone() {
    // HK7 step 2: two scene keys, written only when the falloff is above zero, which is when a base means anything.
    const std::string path = "test_fogheight_tmp.scene";
    const auto write = [&](const RenderSettings& look) {
        entt::registry registry;
        registry.ctx().insert_or_assign<RenderSettings>(RenderSettings(look));
        CHECK_MSG(SceneSerializer::Serialize(registry, path).ok, "the scene must save");
        const std::string text = readWholeFile(path);
        std::remove(path.c_str());
        return text;
    };
    const auto neither = [](const std::string& text) {
        return text.find("FogBaseHeight") == std::string::npos && text.find("FogHeightFalloff") == std::string::npos;
    };
    CHECK_MSG(neither(write(RenderSettings{})), "a scene at the defaults has neither key");
    RenderSettings baseOnly;
    baseOnly.fogBaseHeight = 4.0f;
    CHECK_MSG(neither(write(baseOnly)), "a base with no falloff is no mist, and writes nothing");
    RenderSettings negative;
    negative.fogHeightFalloff = -0.5f;
    CHECK_MSG(neither(write(negative)), "a falloff below zero is no mist either");

    RenderSettings layer;
    layer.fogHeightFalloff = 0.25f;
    const std::string atZero = write(layer);
    CHECK_MSG(atZero.find("\"FogBaseHeight\": 0") != std::string::npos && atZero.find("\"FogHeightFalloff\": 0.25") != std::string::npos,
              "a falloff writes both, a base of zero included");
    layer.fogBaseHeight = -3.5f;
    CHECK_MSG(write(layer).find("\"FogBaseHeight\": -3.5") != std::string::npos, "and a base below zero is kept");

    // A snapshot (Play, undo, a checkpoint) gives both back to the bit, and a file round trip reads them.
    entt::registry snapshotted;
    RenderSettings fine;
    fine.fogBaseHeight = 12.3456789f;
    fine.fogHeightFalloff = 0.123456789f;
    snapshotted.ctx().insert_or_assign<RenderSettings>(RenderSettings(fine));
    const std::string snapshot = SceneSerializer::SerializeSnapshot(snapshotted);
    entt::registry restored;
    CHECK(SceneSerializer::DeserializeFromString(restored, snapshot).ok);
    CHECK_MSG(restored.ctx().get<RenderSettings>().fogBaseHeight == fine.fogBaseHeight &&
                  restored.ctx().get<RenderSettings>().fogHeightFalloff == fine.fogHeightFalloff,
              "a snapshot gives both back to the bit");
    CHECK(SceneSerializer::Serialize(snapshotted, path).ok);
    entt::registry loaded;
    CHECK(SceneSerializer::Deserialize(loaded, path).ok);
    std::remove(path.c_str());
    CHECK_NEAR(loaded.ctx().get<RenderSettings>().fogBaseHeight, 12.345679f);
    CHECK_NEAR(loaded.ctx().get<RenderSettings>().fogHeightFalloff, 0.12345679f);

    // A scene written before the keys existed loads with none of the mist, over a registry that had it.
    entt::registry stale;
    stale.ctx().insert_or_assign<RenderSettings>(RenderSettings(fine));
    {
        std::ofstream out(path);
        out << "{\n  \"Version\": 2,\n  \"Scene\": \"Old\",\n  \"Rendering\": { \"Exposure\": 1 },\n  \"Entities\": []\n}\n";
    }
    CHECK(SceneSerializer::Deserialize(stale, path).ok);
    std::remove(path.c_str());
    CHECK_EQ(stale.ctx().get<RenderSettings>().fogBaseHeight, 0.0f);
    CHECK_EQ(stale.ctx().get<RenderSettings>().fogHeightFalloff, 0.0f);
}

static void testTheFinishingKeysAreWrittenOnlyWhenChosen() {
    // Card S21 B1: the composite's finishing. Each key written only when a scene chose it, the two choices as words, an unknown word the default.
    const std::string path = "test_finishing_tmp.scene";
    const auto write = [&](const RenderSettings& look) {
        entt::registry registry;
        registry.ctx().insert_or_assign<RenderSettings>(RenderSettings(look));
        CHECK_MSG(SceneSerializer::Serialize(registry, path).ok, "the scene must save");
        const std::string text = readWholeFile(path);
        std::remove(path.c_str());
        return text;
    };
    const char* keys[] = {"\"ToneMap\"", "\"Transfer\"", "\"Vignette\"", "\"VignetteSoftness\"", "\"Grain\"", "\"ChromaticAberration\"", "\"Dither\"", "\"Fxaa\""};
    const std::string plain = write(RenderSettings{});
    for (const char* key : keys) CHECK_MSG(plain.find(key) == std::string::npos, std::string("a scene at the defaults has no ") + key);

    // Each on its own writes its own key and no other.
    const std::vector<std::pair<const char*, void (*)(RenderSettings&)>> one{
        {"\"ToneMap\": \"Aces\"", [](RenderSettings& r) { r.toneMap = RenderSettings::ToneMap::Aces; }},
        {"\"ToneMap\": \"KhronosNeutral\"", [](RenderSettings& r) { r.toneMap = RenderSettings::ToneMap::KhronosNeutral; }},
        {"\"ToneMap\": \"AgX\"", [](RenderSettings& r) { r.toneMap = RenderSettings::ToneMap::AgX; }},
        {"\"Transfer\": \"Srgb\"", [](RenderSettings& r) { r.transfer = RenderSettings::OutputTransfer::Srgb; }},
        {"\"Vignette\": 0.25", [](RenderSettings& r) { r.vignette = 0.25f; }},
        {"\"VignetteSoftness\": 0.75", [](RenderSettings& r) { r.vignetteSoftness = 0.75f; }},
        {"\"Grain\": 0.02", [](RenderSettings& r) { r.grain = 0.02f; }},
        {"\"ChromaticAberration\": 1.5", [](RenderSettings& r) { r.chromaticAberration = 1.5f; }},
        {"\"Dither\": true", [](RenderSettings& r) { r.dither = true; }},
        {"\"Fxaa\": true", [](RenderSettings& r) { r.fxaa = true; }},
    };
    for (const auto& [text, change] : one) {
        RenderSettings look;
        change(look);
        const std::string written = write(look);
        CHECK_MSG(written.find(text) != std::string::npos, std::string("writes ") + text);
        std::size_t found = 0;
        for (const char* key : keys) found += written.find(key) != std::string::npos ? 1 : 0;
        CHECK_MSG(found == 1, std::string("and no other finishing key beside ") + text);
        // And what was written reads back as it was chosen.
        entt::registry again;
        CHECK_MSG(SceneSerializer::DeserializeFromString(again, written).ok, std::string("loads ") + text);
        const RenderSettings& read = again.ctx().get<RenderSettings>();
        CHECK_MSG(read.toneMap == look.toneMap && read.transfer == look.transfer && read.vignette == look.vignette &&
                      read.vignetteSoftness == look.vignetteSoftness && read.grain == look.grain &&
                      read.chromaticAberration == look.chromaticAberration && read.dither == look.dither && read.fxaa == look.fxaa,
                  std::string("reads back ") + text);
    }

    // A snapshot (Play, undo, a checkpoint) gives every one back to the bit.
    RenderSettings fine;
    fine.toneMap = RenderSettings::ToneMap::AgX;
    fine.transfer = RenderSettings::OutputTransfer::Srgb;
    fine.vignette = 0.123456789f;
    fine.vignetteSoftness = 0.987654321f;
    fine.grain = 0.0123456789f;
    fine.chromaticAberration = 1.23456789f;
    fine.dither = true;
    fine.fxaa = true;
    entt::registry snapshotted;
    snapshotted.ctx().insert_or_assign<RenderSettings>(RenderSettings(fine));
    entt::registry restored;
    CHECK(SceneSerializer::DeserializeFromString(restored, SceneSerializer::SerializeSnapshot(snapshotted)).ok);
    const RenderSettings& back = restored.ctx().get<RenderSettings>();
    CHECK(back.toneMap == fine.toneMap && back.transfer == fine.transfer && back.dither && back.fxaa);
    CHECK(back.vignette == fine.vignette && back.vignetteSoftness == fine.vignetteSoftness && back.grain == fine.grain &&
          back.chromaticAberration == fine.chromaticAberration);

    // A word nobody knows is the default, and a scene without the keys loads with none of the finishing over a registry that had it.
    entt::registry stale;
    stale.ctx().insert_or_assign<RenderSettings>(RenderSettings(fine));
    {
        std::ofstream out(path);
        out << "{\n  \"Version\": 2,\n  \"Scene\": \"Old\",\n  \"Rendering\": { \"ToneMap\": \"Filmic\", \"Transfer\": \"Pq\" },\n  \"Entities\": []\n}\n";
    }
    CHECK(SceneSerializer::Deserialize(stale, path).ok);
    std::remove(path.c_str());
    const RenderSettings& read = stale.ctx().get<RenderSettings>();
    CHECK(read.toneMap == RenderSettings::ToneMap::Reinhard && read.transfer == RenderSettings::OutputTransfer::Gamma22);
    CHECK(read.vignette == 0.0f && read.vignetteSoftness == 0.5f && read.grain == 0.0f && read.chromaticAberration == 0.0f && !read.dither && !read.fxaa);
}

static void testTheGradeIsWrittenOnlyWhenItIsNotTheIdentity() {
    // HK6 stage A: the grade is one "Grade" object in "Rendering", written only when a scene chose one; an absent object, or key in it, is the identity.
    const std::string path = "test_grade_tmp.scene";
    const auto write = [&](const RenderSettings& look) {
        entt::registry registry;
        registry.ctx().insert_or_assign<RenderSettings>(RenderSettings(look));
        CHECK_MSG(SceneSerializer::Serialize(registry, path).ok, "the scene must save");
        const std::string text = readWholeFile(path);
        std::remove(path.c_str());
        return text;
    };
    CHECK_MSG(write(RenderSettings{}).find("\"Grade\"") == std::string::npos, "a scene at the defaults has no grade");

    const std::vector<std::pair<const char*, void (*)(RenderSettings&)>> one{
        {"lift", [](RenderSettings& r) { r.grade.lift = {0.0f, 0.25f, 0.0f}; }},
        {"gamma", [](RenderSettings& r) { r.grade.gamma = {1.0f, 1.0f, 2.0f}; }},
        {"gain", [](RenderSettings& r) { r.grade.gain = {0.5f, 1.0f, 1.0f}; }},
        {"saturation", [](RenderSettings& r) { r.grade.saturation = 0.0f; }},
    };
    for (const auto& [name, change] : one) {
        RenderSettings look;
        change(look);
        const std::string written = write(look);
        CHECK_MSG(written.find("\"Grade\": {") != std::string::npos, std::string("a changed ") + name + " writes the grade");
        CHECK_MSG(written.find("\"Lift\": [") != std::string::npos && written.find("\"Gamma\": [") != std::string::npos &&
                      written.find("\"Gain\": [") != std::string::npos && written.find("\"Saturation\": ") != std::string::npos,
                  std::string("all of it, beside ") + name);
    }

    // A snapshot (Play, undo, a checkpoint) gives all ten numbers back to the bit.
    RenderSettings fine;
    fine.grade.lift = {0.123456789f, -0.0123456789f, 0.001f};
    fine.grade.gamma = {1.23456789f, 0.987654321f, 2.2f};
    fine.grade.gain = {0.912345678f, 1.0123456789f, 0.3f};
    fine.grade.saturation = 1.3333333f;
    entt::registry snapshotted;
    snapshotted.ctx().insert_or_assign<RenderSettings>(RenderSettings(fine));
    entt::registry restored;
    CHECK(SceneSerializer::DeserializeFromString(restored, SceneSerializer::SerializeSnapshot(snapshotted)).ok);
    CHECK_MSG(restored.ctx().get<RenderSettings>().grade == fine.grade, "the grade comes back");

    // A grade with one key reads the rest as the identity, over a registry that had another; a scene with none has none.
    const auto load = [&](const char* rendering) {
        entt::registry stale;
        stale.ctx().insert_or_assign<RenderSettings>(RenderSettings(fine));
        {
            std::ofstream out(path);
            out << "{\n  \"Version\": 2,\n  \"Scene\": \"Old\",\n  \"Rendering\": " << rendering << ",\n  \"Entities\": []\n}\n";
        }
        CHECK(SceneSerializer::Deserialize(stale, path).ok);
        std::remove(path.c_str());
        return stale.ctx().get<RenderSettings>().grade;
    };
    RenderSettings::Grade onlyGain;
    onlyGain.gain = {0.5f, 0.6f, 0.7f};
    CHECK_MSG(load("{ \"Grade\": { \"Gain\": [0.5, 0.6, 0.7] } }") == onlyGain, "an absent key is the identity's");
    CHECK_MSG(load("{ \"Exposure\": 1 }") == RenderSettings::Grade{}, "an absent grade is the identity");
    CHECK_MSG(load("{ \"Grade\": { \"Lift\": [0.5, 0.5] } }") == RenderSettings::Grade{}, "a list of the wrong length is ignored");
}

static void testA2DLightSurvivesARoundTripUnderItsOwnKey() {
    // A 2D light is its own component under its own key. Saved as a "Light" it
    // would come back a PBR point light, lit by the froxel grid and lighting
    // every lit surface in the scene, and no 2D sprite at all.
    const std::string path = "test_light2d_tmp.scene";
    {
        entt::registry registry;
        const auto lamp = registry.create();
        registry.emplace<TagComponent>(lamp, "Torch");
        registry.emplace<TransformComponent>(lamp).position = glm::vec3(5.76f, -1.28f, 0.0f);
        auto& light = registry.emplace<Light2DComponent>(lamp);
        light.color = glm::vec3(1.0f, 0.5f, 0.1f);
        light.intensity = 3.0f;
        light.range = 6.0f;
        light.height = 0.12f;
        light.layers = 0b10;

        const auto wall = registry.create();
        registry.emplace<TagComponent>(wall, "Wall");
        registry.emplace<TransformComponent>(wall);
        CHECK_MSG(SceneSerializer::Serialize(registry, path).ok, "the scene must save");
    }
    const std::string text = readWholeFile(path);
    CHECK_MSG(text.find("\"Light2D\"") != std::string::npos, "the light is written under Light2D");
    CHECK_MSG(text.find("\"Light\":") == std::string::npos, "and not as a scene light");
    // Written once: the entity without one writes no key for it.
    CHECK_MSG(text.find("\"Light2D\"") == text.rfind("\"Light2D\""),
              "only the entity that has a 2D light writes one");

    entt::registry loaded;
    const auto result = SceneSerializer::Deserialize(loaded, path);
    std::remove(path.c_str());
    CHECK_MSG(result.ok, "and load: " + result.message);

    int lights = 0;
    for (const auto entity : loaded.view<Light2DComponent>()) {
        ++lights;
        const auto& light = loaded.get<Light2DComponent>(entity);
        CHECK(loaded.get<TagComponent>(entity).tag == "Torch");
        CHECK_NEAR(light.color.r, 1.0f);
        CHECK_NEAR(light.color.g, 0.5f);
        CHECK_NEAR(light.color.b, 0.1f);
        CHECK_NEAR(light.intensity, 3.0f);
        CHECK_NEAR(light.range, 6.0f);
        CHECK_NEAR(light.height, 0.12f);
        CHECK_EQ(static_cast<int>(light.layers), 2);
        CHECK(light.enabled);
        CHECK_MSG(!loaded.all_of<LightComponent>(entity), "and it does not become a scene light");
    }
    CHECK_EQ(lights, 1);

    // A block that names only some fields reads the rest as the component's own
    // defaults, not as zero: a light with no Intensity key is not a black one.
    // And the layers, a byte, are clamped rather than wrapped.
    Json::Value node;
    std::string error;
    CHECK(Json::Parse(R"({"Light2D": {"Range": 2.0, "Layers": 300}})", node, error));
    entt::registry partial;
    const auto entity = partial.create();
    ComponentCodec::Read(partial, entity, node);
    const auto* light = partial.try_get<Light2DComponent>(entity);
    CHECK_MSG(light != nullptr, "a partial block still makes the component");
    if (light != nullptr) {
        const Light2DComponent defaults{};
        CHECK_NEAR(light->range, 2.0f);
        CHECK_NEAR(light->color.g, defaults.color.g);
        CHECK_NEAR(light->intensity, defaults.intensity);
        CHECK_NEAR(light->height, defaults.height);
        CHECK(light->enabled == defaults.enabled);
        CHECK_EQ(static_cast<int>(light->layers), 255);
    }
    CHECK(Json::Parse(R"({"Light2D": {"Layers": -4}})", node, error));
    ComponentCodec::Read(partial, entity, node);
    CHECK_EQ(static_cast<int>(partial.get<Light2DComponent>(entity).layers), 0);
}

static void testTheClearFollowsTheEncoding() {
    // What the scene target is cleared to. The sky's 0.00023 is a RADIANCE,
    // chosen so Reinhard and the encode bring it back to 0.02; in a target of
    // display values nothing would bring it back, so a display-encoded scene
    // is cleared to its authored colour instead.
    const auto isSkyLiteral = [](const std::array<float, 3>& c) {
        return c[0] == 0.00023f && c[1] == 0.00023f && c[2] == 0.00023f;
    };
    const auto isAuthored = [](const std::array<float, 3>& c) {
        return c[0] == 0.31f && c[1] == 0.62f && c[2] == 0.93f;
    };

    CHECK_MSG(isSkyLiteral(RenderSettings::SceneClearColor(nullptr)),
              "a scene that never said gets the clear every scene has always had");

    RenderSettings look;
    look.backgroundColor[0] = 0.31f;
    look.backgroundColor[1] = 0.62f;
    look.backgroundColor[2] = 0.93f;
    CHECK_MSG(isSkyLiteral(RenderSettings::SceneClearColor(&look)), "a linear sky keeps the literal");

    look.background = RenderSettings::Background::Color;
    CHECK_MSG(isAuthored(RenderSettings::SceneClearColor(&look)), "a flat colour is written verbatim, as it was");

    look.encoding = RenderSettings::SceneEncoding::DisplayEncoded;
    CHECK_MSG(isAuthored(RenderSettings::SceneClearColor(&look)), "so is a display-encoded one");

    look.background = RenderSettings::Background::Sky;
    CHECK_MSG(isAuthored(RenderSettings::SceneClearColor(&look)),
              "and a display-encoded scene never gets the radiance literal, sky or not");

    look.encoding = RenderSettings::SceneEncoding::LinearNoToneMap;
    CHECK_MSG(isSkyLiteral(RenderSettings::SceneClearColor(&look)),
              "while a linear scene without a tone map is still linear");
}

static void testAShapeWithAKindFromTheFutureLoadsAsARing() {
    // A number nobody has a case for switches to nothing and draws an empty
    // marker, which looks exactly like the entity never being reached. Reading
    // it as a ring is wrong in a way somebody can see.
    const std::string path = "test_uishape_future_tmp.scene";
    {
        std::ofstream out(path);
        out << R"({ "Version": 2, "Entities": [
            { "Tag": "Marker", "UIShape": { "Kind": 97 } }
        ] })";
    }

    entt::registry loaded;
    const auto result = SceneSerializer::Deserialize(loaded, path);
    std::remove(path.c_str());
    CHECK_MSG(result.ok, "the scene must still load: " + result.message);

    entt::entity marker = entt::null;
    for (auto [entity, shape] : loaded.view<UIShapeComponent>().each()) {
        (void)shape;
        marker = entity;
    }
    CHECK_MSG(marker != entt::null, "the shape must still be created");
    if (marker == entt::null) return;
    CHECK(loaded.get<UIShapeComponent>(marker).kind == UIShapeComponent::Kind::Ring);
}

static void testATextLabelsAlignmentIsWrittenOnlyWhenChosen() {
    // A centred label - every label saved before alignment existed - writes
    // no key, so an old scene saved again is the same file.
    entt::registry registry;
    const auto label = registry.create();
    registry.emplace<UITextComponent>(label).text = "Town Hall";
    CHECK_MSG(SceneSerializer::SerializeToString(registry).find("\"Align\"") == std::string::npos,
              "a centred label says nothing about alignment");

    // Left survives, as the word a person reads.
    registry.get<UITextComponent>(label).align = UITextComponent::Align::Left;
    const std::string saved = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(saved.find("\"Align\": \"Left\"") != std::string::npos, "written as a word: " + saved);
    const auto alignAfterLoading = [](const std::string& text) {
        entt::registry loaded;
        const auto result = SceneSerializer::DeserializeFromString(loaded, text);
        UITextComponent::Align align = UITextComponent::Align::Center;
        bool found = false;
        for (auto [entity, t] : loaded.view<UITextComponent>().each()) {
            (void)entity;
            align = t.align;
            found = true;
        }
        return std::make_pair(result.ok && found, align);
    };
    const auto left = alignAfterLoading(saved);
    CHECK_MSG(left.first && left.second == UITextComponent::Align::Left, "and read back as Left");

    // A word this build does not know is the default, not an error.
    std::string future = saved;
    future.replace(future.find("\"Left\""), 6, "\"Justify\"");
    const auto unknown = alignAfterLoading(future);
    CHECK_MSG(unknown.first && unknown.second == UITextComponent::Align::Center,
              "an unknown alignment loads as Center");
}

// S13: the face a label, a button and a field are drawn in (core/UIFonts.hpp) is saved by NAME, under "Font", and only when it is named, so a scene whose UI names no
// face is written byte for byte as it was. A name the table does not define is kept (the scene may be authored against a table this run was not given).
static void testAFontNameIsSavedOnlyWhenNamed() {
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Everything");
    registry.emplace<UITextComponent>(entity).font = "bo\\dy";
    registry.emplace<UIButtonComponent>(entity).font = "ti\"tle";
    registry.emplace<UITextFieldComponent>(entity).font = "mo\"no";
    const std::string saved = SceneSerializer::SerializeToString(registry);
    size_t keys = 0;
    for (size_t at = saved.find("\"Font\":"); at != std::string::npos; at = saved.find("\"Font\":", at + 1)) ++keys;
    CHECK_MSG(keys == 3, "each of the three components writes a Font key (" + std::to_string(keys) + "): " + saved);
    CHECK_MSG(saved.find("\"Font\": \"bo\\\\dy\"") != std::string::npos && saved.find("\"Font\": \"ti\\\"tle\"") != std::string::npos && saved.find("\"Font\": \"mo\\\"no\"") != std::string::npos,
              "escaped as any string is, in all three (a backslash and a quote)");

    entt::registry loaded;
    CHECK_MSG(SceneSerializer::DeserializeFromString(loaded, saved).ok, "the scene loads");
    CHECK_MSG(loaded.view<UITextComponent>().size() == 1 && loaded.get<UITextComponent>(loaded.view<UITextComponent>().front()).font == "bo\\dy", "the label's face is read back");
    CHECK_MSG(loaded.get<UIButtonComponent>(loaded.view<UIButtonComponent>().front()).font == "ti\"tle", "and the button's");
    CHECK_MSG(loaded.get<UITextFieldComponent>(loaded.view<UITextFieldComponent>().front()).font == "mo\"no", "and the field's");
    CHECK_MSG(SceneSerializer::SerializeToString(loaded) == saved, "and a second save is the first, byte for byte");

    // Not named: no key, in any of the three.
    entt::registry plain;
    const auto bare = plain.create();
    plain.emplace<UITextComponent>(bare);
    plain.emplace<UIButtonComponent>(bare);
    plain.emplace<UITextFieldComponent>(bare);
    CHECK_MSG(SceneSerializer::SerializeToString(plain).find("\"Font\"") == std::string::npos, "a UI that names no face writes no Font key");

    // A scene written before the key existed, and a key of the wrong type, are both "no face".
    const std::string old = R"({"Version": 2, "Entities": [{"Tag": "old", "UIText": {"Text": "Gold", "Font": 7}, "UIButton": {"Label": "Go"}}]})";
    entt::registry legacy;
    CHECK_MSG(SceneSerializer::DeserializeFromString(legacy, old).ok, "the old scene loads");
    CHECK_MSG(legacy.get<UITextComponent>(legacy.view<UITextComponent>().front()).font.empty() && legacy.get<UIButtonComponent>(legacy.view<UIButtonComponent>().front()).font.empty(),
              "and names no face");
}

// S14: whether a tap on a button, a field or a panel is the game's too (blocksGame) is saved only when it is NOT the default - a button and a field take the tap, a panel does
// not - so a scene that never mentions it is written byte for byte as before and one written before the key existed loads with the defaults.
static void testBlocksGameIsSavedOnlyWhenItIsNotTheDefault() {
    entt::registry plain;
    const auto bare = plain.create();
    plain.emplace<UIButtonComponent>(bare);
    plain.emplace<UITextFieldComponent>(bare);
    plain.emplace<UIPanelComponent>(bare);
    CHECK_MSG(SceneSerializer::SerializeToString(plain).find("BlocksGame") == std::string::npos, "the defaults write no BlocksGame key");

    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<UIButtonComponent>(entity).blocksGame = false;
    registry.emplace<UITextFieldComponent>(entity).blocksGame = false;
    registry.emplace<UIPanelComponent>(entity).blocksGame = true;
    const std::string saved = SceneSerializer::SerializeToString(registry);
    size_t keys = 0;
    for (size_t at = saved.find("\"BlocksGame\":"); at != std::string::npos; at = saved.find("\"BlocksGame\":", at + 1)) ++keys;
    CHECK_MSG(keys == 3, "each of the three writes the key when it is not the default (" + std::to_string(keys) + "): " + saved);
    CHECK_MSG(saved.find("\"BlocksGame\": false") != std::string::npos && saved.find("\"BlocksGame\": true") != std::string::npos, "with the value it holds");

    entt::registry loaded;
    CHECK_MSG(SceneSerializer::DeserializeFromString(loaded, saved).ok, "the scene loads");
    CHECK_MSG(!loaded.get<UIButtonComponent>(loaded.view<UIButtonComponent>().front()).blocksGame, "the button's flag is read back");
    CHECK_MSG(!loaded.get<UITextFieldComponent>(loaded.view<UITextFieldComponent>().front()).blocksGame, "and the field's");
    CHECK_MSG(loaded.get<UIPanelComponent>(loaded.view<UIPanelComponent>().front()).blocksGame, "and the panel's");
    CHECK_MSG(SceneSerializer::SerializeToString(loaded) == saved, "and a second save is the first, byte for byte");

    // A scene written before the key existed, and a key of the wrong type, are both the defaults.
    const std::string old = R"({"Version": 2, "Entities": [{"Tag": "old", "UIButton": {"Label": "Go"}, "UITextField": {"Text": "x", "BlocksGame": 7}, "UIPanel": {"Fill": 0.5}}]})";
    entt::registry legacy;
    CHECK_MSG(SceneSerializer::DeserializeFromString(legacy, old).ok, "the old scene loads");
    CHECK_MSG(legacy.get<UIButtonComponent>(legacy.view<UIButtonComponent>().front()).blocksGame, "its button takes the tap");
    CHECK_MSG(legacy.get<UITextFieldComponent>(legacy.view<UITextFieldComponent>().front()).blocksGame, "its field takes the tap, a key of the wrong type being no key");
    CHECK_MSG(!legacy.get<UIPanelComponent>(legacy.view<UIPanelComponent>().front()).blocksGame, "and its panel is decoration");
}

// S14: a button's skin, a toggle and a slider are saved by what is authored and by nothing else, and only what is not the default is written, so a scene that uses none of
// them is written byte for byte as before.
// The first component of a kind a registry holds, or null: a loader that dropped one reads as a failed check and not as a crash of the suite.
template <typename T>
static const T* firstOf(entt::registry& registry) {
    auto view = registry.view<T>();
    return view.begin() == view.end() ? nullptr : &registry.get<T>(*view.begin());
}

static void testASkinAToggleAndASliderAreSavedByWhatIsAuthoredAndOnlyWhenSet() {
    entt::registry plain;
    const auto bare = plain.create();
    plain.emplace<UIButtonComponent>(bare);
    CHECK_MSG(SceneSerializer::SerializeToString(plain).find("Skin") == std::string::npos, "a button with no skin writes no Skin key");

    // Something in the skin that is not a picture is still a skin: a border typed before the first picture was dropped must survive an undo step.
    entt::registry borderOnly;
    const auto sized = borderOnly.create();
    borderOnly.emplace<UIButtonComponent>(sized).skin.border = UIImageComponent::Border{4.0f, 0.0f, 4.0f, 0.0f};
    const std::string borderSaved = SceneSerializer::SerializeToString(borderOnly);
    CHECK_MSG(borderSaved.find("\"Skin\"") != std::string::npos, "a skin with only a border is written: " + borderSaved);
    CHECK_MSG(borderSaved.find("\"Hover\"") == std::string::npos && borderSaved.find("\"Normal\"") == std::string::npos, "with no picture keys for the pictures that are empty");
    entt::registry borderLoaded;
    CHECK_MSG(SceneSerializer::DeserializeFromString(borderLoaded, borderSaved).ok, "and it loads");
    const auto* borderButton = firstOf<UIButtonComponent>(borderLoaded);
    CHECK_MSG(borderButton != nullptr, "the button is there");
    if (borderButton != nullptr) {
        CHECK_MSG(borderButton->skin.border.left == 4.0f && borderButton->skin.border.right == 4.0f && borderButton->skin.normal.empty(), "with its border and no picture");
    }

    // A toggle and a slider at their defaults write no optional key.
    entt::registry defaults;
    const auto entity = defaults.create();
    defaults.emplace<UIToggleComponent>(entity);
    defaults.emplace<UISliderComponent>(entity);
    const std::string defaultsSaved = SceneSerializer::SerializeToString(defaults);
    for (const char* key : {"\"Group\"", "\"Font\"", "\"BlocksGame\"", "\"OnImage\"", "\"OffImage\"", "\"TrackImage\"", "\"FillImage\"", "\"HandleImage\""}) {
        CHECK_MSG(defaultsSaved.find(key) == std::string::npos, std::string("the defaults write no ") + key);
    }
    CHECK_MSG(defaultsSaved.find("\"UIToggle\"") != std::string::npos && defaultsSaved.find("\"UISlider\"") != std::string::npos, "but both components are written");
    for (const char* runtime : {"hovered", "pressed", "changed", "dragging", "grab", "Hovered", "Pressed", "Changed", "Dragging", "Grab"}) {
        CHECK_MSG(defaultsSaved.find(runtime) == std::string::npos, std::string("and nothing of the runtime state (") + runtime + ")");
    }

    // The loaded-and-saved-again text is the text, with every authored field away from its default.
    entt::registry full;
    makeFullyLoadedEntity(full);
    const std::string fullSaved = SceneSerializer::SerializeToString(full);
    entt::registry reloaded;
    CHECK_MSG(SceneSerializer::DeserializeFromString(reloaded, fullSaved).ok, "the fully loaded scene loads");
    CHECK_MSG(SceneSerializer::SerializeToString(reloaded) == fullSaved, "and a second save is the first, byte for byte");
    CHECK_MSG(fullSaved.find("\"Group\": 3") != std::string::npos && fullSaved.find("\"OnImage\"") != std::string::npos && fullSaved.find("\"HandleImage\"") != std::string::npos,
              "the non-default optional keys are written");

    // A scene from before any of it loads as the defaults: no skin, and a toggle and a slider that are what a new one is. Keys of the wrong type are no keys.
    const std::string old = R"({"Version": 2, "Entities": [{"Tag": "old", "UIButton": {"Label": "Go"}, "UIToggle": {"Checked": "yes", "Group": "two"}, "UISlider": {"Value": true, "Horizontal": 1}}]})";
    entt::registry legacy;
    CHECK_MSG(SceneSerializer::DeserializeFromString(legacy, old).ok, "an old scene with bare components loads");
    const auto* oldButton = firstOf<UIButtonComponent>(legacy);
    CHECK_MSG(oldButton != nullptr && !oldButton->skin.any(), "its button has no skin");
    const auto* oldToggle = firstOf<UIToggleComponent>(legacy);
    CHECK_MSG(oldToggle != nullptr, "its toggle is loaded");
    if (oldToggle != nullptr) {
        CHECK_MSG(!oldToggle->checked && oldToggle->group == 0 && oldToggle->enabled && oldToggle->blocksGame && oldToggle->visible && oldToggle->label == "Option" &&
                      oldToggle->size == glm::vec2(320.0f, 48.0f),
                  "and is a new toggle");
    }
    const auto* oldSlider = firstOf<UISliderComponent>(legacy);
    CHECK_MSG(oldSlider != nullptr, "its slider is loaded");
    if (oldSlider != nullptr) {
        CHECK_MSG(oldSlider->value == 0.5f && oldSlider->minValue == 0.0f && oldSlider->maxValue == 1.0f && oldSlider->step == 0.0f && oldSlider->horizontal && oldSlider->blocksGame,
                  "and is a new slider");
    }

    // A value outside its range is kept as written (the widget repairs it when something moves it), and a value that cannot be a JSON number is written as one that can.
    entt::registry odd;
    const auto oddEntity = odd.create();
    auto& oddSlider = odd.emplace<UISliderComponent>(oddEntity);
    oddSlider.value = 7.0f;
    oddSlider.step = std::numeric_limits<float>::infinity();
    const std::string oddSaved = SceneSerializer::SerializeToString(odd);
    CHECK_MSG(oddSaved.find("inf") == std::string::npos && oddSaved.find("nan") == std::string::npos, "an infinite step is not written as text no reader takes");
    entt::registry oddLoaded;
    CHECK_MSG(SceneSerializer::DeserializeFromString(oddLoaded, oddSaved).ok, "and the scene still loads");
    const auto* oddBack = firstOf<UISliderComponent>(oddLoaded);
    CHECK_MSG(oddBack != nullptr && oddBack->value == 7.0f, "with a value outside its range as it was");
}

// S13: a world-space label is still a world-space label after a save and a load. UITextComponent::worldSpace was neither written nor read, so every save, load,
// undo step and Play/Stop turned a name plate into a screen-space label in the corner. A screen-space label writes no key, so a scene written before the fix is
// written again byte for byte.
static void testAWorldSpaceLabelSurvivesASaveAndALoad() {
    entt::registry registry;
    const auto plate = registry.create();
    registry.emplace<TagComponent>(plate, "Plate");
    {
        auto& label = registry.emplace<UITextComponent>(plate);
        label.text = "Town Hall";
        label.worldSpace = true;
        label.align = UITextComponent::Align::Left;
    }
    const auto corner = registry.create();
    registry.emplace<TagComponent>(corner, "Corner");
    registry.emplace<UITextComponent>(corner).text = "Score: 7";

    const std::string saved = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(saved.find("\"WorldSpace\": true") != std::string::npos, "a world-space label writes the flag: " + saved);

    entt::registry loaded;
    const auto result = SceneSerializer::DeserializeFromString(loaded, saved);
    CHECK_MSG(result.ok, result.message);
    bool sawPlate = false, sawCorner = false;
    for (auto [entity, label] : loaded.view<UITextComponent>().each()) {
        if (label.text == "Town Hall") {
            sawPlate = true;
            CHECK_MSG(label.worldSpace, "the world-space label is still world-space after a load");
            CHECK_MSG(label.align == UITextComponent::Align::Left, "and keeps its alignment beside it");
        } else if (label.text == "Score: 7") {
            sawCorner = true;
            CHECK_MSG(!label.worldSpace, "a screen-space label stays screen-space");
        }
    }
    CHECK_MSG(sawPlate && sawCorner, "both labels came back");

    // A scene written before the key existed has no WorldSpace and loads screen-space, whatever else the label says.
    const std::string old = R"({"Version": 2, "Entities": [{"Tag": "old", "UIText": {"Text": "Gold", "Anchor": 2, "Align": "Right"}}]})";
    entt::registry legacy;
    CHECK_MSG(SceneSerializer::DeserializeFromString(legacy, old).ok, "the old scene loads");
    size_t labels = 0;
    for (auto [entity, label] : legacy.view<UITextComponent>().each()) {
        ++labels;
        CHECK_MSG(!label.worldSpace, "a scene without the key loads screen-space");
    }
    CHECK_MSG(labels == 1, "one label");

    // And a screen-space label writes no WorldSpace key at all, so a scene saved before this card saves again byte for byte: this block is what the code
    // before the card wrote for the same label (recorded from that code, not derived from this one).
    entt::registry plain;
    plain.emplace<UITextComponent>(plain.create()).text = "Score: 7";
    const std::string plainText = SceneSerializer::SerializeToString(plain);
    CHECK_MSG(plainText.find("WorldSpace") == std::string::npos, "a screen-space label writes no WorldSpace key: " + plainText);
    const std::string expectedBlock =
        "      \"UIText\": {\n"
        "        \"Text\": \"Score: 7\",\n"
        "        \"Anchor\": 0,\n"
        "        \"Offset\": [24, 24],\n"
        "        \"FontSize\": 32,\n"
        "        \"Color\": [1, 1, 1, 1],\n"
        "        \"WrapWidth\": 0,\n"
        "        \"Shadow\": true,\n"
        "        \"Visible\": true\n"
        "      }";
    CHECK_MSG(plainText.find(expectedBlock) != std::string::npos, "the UIText block of a screen-space label is the bytes it always was: " + plainText);
}

// HK15: order within a layer. Written only when it is not zero, so a ranked scene saved before z exists saves as it did.
static void testAUiOrderKeepsItsZOnlyWhenItHasOne() {
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Ranked");
    auto& ordering = registry.emplace<UIOrderComponent>(entity);
    ordering.order = 3;
    ordering.layer = 9;
    const std::string plain = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(plain.find("\"UIOrder\"") != std::string::npos && plain.find("\"Z\"") == std::string::npos, "a z of 0 writes no key: " + plain);
    entt::registry reread;
    CHECK(SceneSerializer::DeserializeFromString(reread, plain).ok);
    CHECK_MSG(SceneSerializer::SerializeToString(reread) == plain, "and round trips byte for byte");

    ordering.z = -7;
    const std::string ranked = SceneSerializer::SerializeToString(registry);
    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, ranked).ok);
    int found = 0;
    for (auto [e, back] : loaded.view<UIOrderComponent>().each()) {
        CHECK_MSG(back.order == 3 && back.layer == 9 && back.z == -7, "order, layer and z all come back, each in its place");
        ++found;
    }
    CHECK_EQ(found, 1);
}

// HK15: an image may fill the width or the height, as a panel does. The keys are written only when true, so a scene without them saves byte for byte as it did.
static void testAUiImageKeepsItsFillOnlyWhenItHasOne() {
    entt::registry registry;
    const auto add = [&](const char* name, bool width, bool height) {
        const auto entity = registry.create();
        registry.emplace<TagComponent>(entity, name);
        auto& image = registry.emplace<UIImageComponent>(entity);
        image.fillWidth = width;
        image.fillHeight = height;
        return entity;
    };
    add("Plain", false, false);
    const std::string plain = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(plain.find("\"UIImage\"") != std::string::npos, "the premise: the image is written");
    CHECK_MSG(plain.find("Fill") == std::string::npos, "an image that fills nothing writes neither key: " + plain);
    entt::registry reread;
    CHECK(SceneSerializer::DeserializeFromString(reread, plain).ok);
    CHECK_MSG(SceneSerializer::SerializeToString(reread) == plain, "and round trips byte for byte");

    add("Wide", true, false);
    add("Tall", false, true);
    const std::string saved = SceneSerializer::SerializeToString(registry);
    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, saved).ok);
    int found = 0;
    for (auto [e, tag, image] : loaded.view<TagComponent, UIImageComponent>().each()) {
        const bool width = tag.tag == "Wide";
        const bool height = tag.tag == "Tall";
        CHECK_MSG(image.fillWidth == width && image.fillHeight == height, "each image keeps its own two flags: " + tag.tag);
        ++found;
    }
    CHECK_MSG(found == 3, "all three came back");
}

// S13: a HUD image is a saved component. Its path is written as an asset reference (path and identity), its authored fields as numbers, its derived size
// never (a zero texture size is not written), and the runtime handle and any filter never: how the file is sampled is its .meta's.
static void testAUiImageKeepsItsPathAndSlices() {
    AssetDatabase::Instance().Clear();
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Frame");
    {
        auto& image = registry.emplace<UIImageComponent>(entity);
        image.path = "assets/ui/frame.png";
        image.anchor = UIAnchor::BottomRight;
        image.offset = glm::vec2(12.0f, 34.0f);
        image.size = glm::vec2(300.0f, 120.0f);
        image.uvMin = glm::vec2(0.125f, 0.25f);
        image.uvMax = glm::vec2(0.875f, 1.0f);
        image.tint = glm::vec4(0.5f, 0.25f, 1.0f, 0.75f);
        image.cornerRadius = 7.5f;
        image.border = UIImageComponent::Border{4.0f, 5.0f, 6.0f, 7.0f};
        image.textureSize = glm::vec2(64.0f, 48.0f);
        image.visible = false;
        image.texture = 3735928559ull;   // a runtime handle: it must not reach the file
    }
    const auto bare = registry.create();
    registry.emplace<TagComponent>(bare, "Generated");
    registry.emplace<UIImageComponent>(bare).texture = 4242;   // a generated image: a handle and no path
    const auto halfSized = registry.create();
    registry.emplace<TagComponent>(halfSized, "HalfSized");
    registry.emplace<UIImageComponent>(halfSized).textureSize = glm::vec2(40.0f, 0.0f);   // authored on one axis only: still authored, still written

    const std::string saved = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(saved.find("\"UIImage\"") != std::string::npos, "the component is written: " + saved);
    CHECK_MSG(saved.find("\"Path\": \"assets/ui/frame.png\"") != std::string::npos, "with its path");
    CHECK_MSG(saved.find("3735928559") == std::string::npos && saved.find("4242") == std::string::npos, "and never a runtime handle");
    CHECK_MSG(saved.find("Filter") == std::string::npos, "and no filter: that is the .meta's");
    CHECK_MSG(saved.find("\"TextureSize\"") != std::string::npos, "an authored texture size is written");
    // The second image's block has no TextureSize: a size of zero is the derived case and writes nothing; the third has one axis authored, which is written.
    // Count the keys over the whole scene: two.
    size_t sizeKeys = 0;
    for (size_t at = saved.find("\"TextureSize\""); at != std::string::npos; at = saved.find("\"TextureSize\"", at + 1)) ++sizeKeys;
    CHECK_MSG(sizeKeys == 2, "a zero texture size is not written, one authored on a single axis is (found " + std::to_string(sizeKeys) + " keys over three images)");

    entt::registry loaded;
    const auto result = SceneSerializer::DeserializeFromString(loaded, saved);
    CHECK_MSG(result.ok, result.message);
    bool sawFrame = false, sawGenerated = false, sawHalf = false;
    for (auto [e, image] : loaded.view<UIImageComponent>().each()) {
        if (image.textureSize == glm::vec2(40.0f, 0.0f)) {
            sawHalf = true;
        } else if (image.path == "assets/ui/frame.png") {
            sawFrame = true;
            CHECK_MSG(image.anchor == UIAnchor::BottomRight && image.offset == glm::vec2(12.0f, 34.0f) && image.size == glm::vec2(300.0f, 120.0f), "the placement comes back");
            CHECK_MSG(image.uvMin == glm::vec2(0.125f, 0.25f) && image.uvMax == glm::vec2(0.875f, 1.0f), "the UV rectangle comes back");
            CHECK_MSG(image.tint == glm::vec4(0.5f, 0.25f, 1.0f, 0.75f) && image.cornerRadius == 7.5f, "the tint and the corner radius come back");
            CHECK_MSG(image.border.left == 4.0f && image.border.top == 5.0f && image.border.right == 6.0f && image.border.bottom == 7.0f, "the four border widths come back, each in its place");
            CHECK_MSG(image.textureSize == glm::vec2(64.0f, 48.0f), "the authored texture size comes back");
            CHECK_MSG(!image.visible, "and so does the visibility");
            CHECK_MSG(image.texture == 0, "the runtime handle does not");
        } else {
            sawGenerated = true;
            CHECK_MSG(image.path.empty() && image.texture == 0 && image.textureSize == glm::vec2(0.0f) && image.visible, "a generated image comes back as the defaults: its handle was runtime");
        }
    }
    CHECK_MSG(sawFrame && sawGenerated && sawHalf, "all three images came back, the half-sized one with its one authored axis");

    // A scene without the key has no image, and a key with nothing in it is the defaults.
    entt::registry none;
    CHECK_MSG(SceneSerializer::DeserializeFromString(none, R"({"Version": 2, "Entities": [{"Tag": "x"}]})").ok, "a scene with no UIImage loads");
    CHECK_MSG(none.view<UIImageComponent>().size() == 0, "and has no image");
    entt::registry sparse;
    CHECK_MSG(SceneSerializer::DeserializeFromString(sparse, R"({"Version": 2, "Entities": [{"Tag": "x", "UIImage": {}}]})").ok, "an empty UIImage block loads");
    for (auto [e, image] : sparse.view<UIImageComponent>().each()) {
        CHECK_MSG(image.path.empty() && image.size == glm::vec2(128.0f) && image.tint == glm::vec4(1.0f) && !image.border.any() && image.visible && image.cornerRadius == 0.0f && image.textureSize == glm::vec2(0.0f), "as the component's defaults (no corner rounding, no authored texture size)");
    }

    // The path travels with its identity, like a mesh's: a scene saved before a rename follows the file.
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "supersonic_uiimage_identity_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "ui", ec);
    {
        std::ofstream file(root / "ui" / "crest.png", std::ios::binary);
        file << "the same pixels either way";
    }
    auto& database = AssetDatabase::Instance();
    database.Clear();
    CHECK(database.Import(root.generic_string()).ok);
    const std::string before = AssetDatabase::NormalisePath((root / "ui" / "crest.png").generic_string());
    const std::string guid = database.GuidForPath(before);
    CHECK_EQ(guid.size(), size_t{32});
    entt::registry named;
    named.emplace<UIImageComponent>(named.create()).path = before;
    const std::string namedScene = SceneSerializer::SerializeToString(named);
    CHECK_MSG(namedScene.find(guid) != std::string::npos && namedScene.find("\"PathGuid\"") != std::string::npos, "the saved image carries the file's identity beside its path: " + namedScene);
    fs::rename(root / "ui" / "crest.png", root / "ui" / "emblem.png", ec);
    CHECK_MSG(!ec, "the fixture renames the file");
    CHECK_EQ(database.Import(root.generic_string()).adopted, size_t{1});
    entt::registry followed;
    CHECK(SceneSerializer::DeserializeFromString(followed, namedScene).ok);
    size_t seen = 0;
    for (auto [e, image] : followed.view<UIImageComponent>().each()) {
        ++seen;
        CHECK_MSG(image.path == AssetDatabase::NormalisePath((root / "ui" / "emblem.png").generic_string()), "a scene saved before the rename finds the picture at its new name: " + image.path);
    }
    CHECK_EQ(seen, size_t{1});
    fs::remove_all(root, ec);
    database.Clear();
}

// S2: the three opt-in RigidBody keys are written only when one is not its default (a body that sets none writes the block it always did, byte for byte, which the case above compares), a body that
// sets them writes exactly the ones that are not default, and every one reads back to the bit; a scene written before the keys existed reads as the defaults. And the controller: its authored fields
// under "CharacterController", none of its state, a default controller writes a block of defaults, and a scene with no such object has no component.
static void testTheOptInBodyKeysAndTheControllerBlockRoundTrip() {
    entt::registry registry;
    const auto plainEntity = registry.create();
    registry.emplace<TagComponent>(plainEntity, "Plain");
    registry.emplace<TransformComponent>(plainEntity);
    registry.emplace<RigidBodyComponent>(plainEntity);
    const std::string plain = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(plain.find("GravityScale") == std::string::npos && plain.find("MaxLinearSpeed") == std::string::npos && plain.find("MaxFallSpeed") == std::string::npos,
              "a body at the defaults writes none of the three keys");
    CHECK_MSG(plain.find("CharacterController") == std::string::npos, "and a scene with no controller writes none");

    registry.get<RigidBodyComponent>(plainEntity).gravityScale = 2.25f;
    const std::string onlyScale = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(onlyScale.find("\"GravityScale\": 2.25") != std::string::npos && onlyScale.find("MaxLinearSpeed") == std::string::npos && onlyScale.find("MaxFallSpeed") == std::string::npos,
              "one non-default field writes that key and not the other two");
    registry.get<RigidBodyComponent>(plainEntity).maxLinearSpeed = 40.5f;
    registry.get<RigidBodyComponent>(plainEntity).maxFallSpeed = 0.3f;

    const auto hero = registry.create();
    registry.emplace<TagComponent>(hero, "Hero");
    registry.emplace<TransformComponent>(hero);
    registry.emplace<RigidBodyComponent>(hero).isKinematic = true;
    {
        auto& controller = registry.emplace<CharacterControllerComponent>(hero);
        controller.up = glm::vec3(0.0f, 0.0f, -1.0f);
        controller.maxSlopeDegrees = 33.25f;
        controller.stepHeight = 0.35f;
        controller.skinWidth = 0.0123f;
        controller.snapDistance = 0.4f;
        controller.maxSlides = 9;
        controller.stopOnSlope = false;
        controller.constantSpeedOnSlope = false;
        controller.inheritPlatformVelocity = false;
        controller.pushImpulse = 12.5f;
        controller.state.grounded = true;
        controller.state.ticksSinceGrounded = 5;
    }
    const auto defaultsOnly = registry.create();
    registry.emplace<TagComponent>(defaultsOnly, "Defaults");
    registry.emplace<CharacterControllerComponent>(defaultsOnly);

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("\"CharacterController\"") != std::string::npos, "the controller is written");
    CHECK_MSG(text.find("Grounded") == std::string::npos && text.find("FloorNormal") == std::string::npos && text.find("TicksSinceGrounded") == std::string::npos,
              "and none of its runtime state");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    bool sawPlain = false, sawHero = false, sawDefaults = false;
    for (auto e : loaded.view<TagComponent>()) {
        const std::string& name = loaded.get<TagComponent>(e).tag;
        if (name == "Plain") {
            sawPlain = true;
            const auto& body = loaded.get<RigidBodyComponent>(e);
            CHECK_MSG(body.gravityScale == 2.25f && body.maxLinearSpeed == 40.5f && body.maxFallSpeed == 0.3f, "the three keys read back to the bit");
            CHECK_MSG(!loaded.all_of<CharacterControllerComponent>(e), "a body with no controller object has no controller");
        } else if (name == "Hero") {
            sawHero = true;
            const auto* controller = loaded.try_get<CharacterControllerComponent>(e);
            CHECK_MSG(controller != nullptr, "the controller is read");
            if (controller != nullptr) {
                CHECK_MSG(controller->up == glm::vec3(0.0f, 0.0f, -1.0f) && controller->maxSlopeDegrees == 33.25f && controller->stepHeight == 0.35f && controller->skinWidth == 0.0123f &&
                              controller->snapDistance == 0.4f && controller->maxSlides == 9 && !controller->stopOnSlope && !controller->constantSpeedOnSlope &&
                              !controller->inheritPlatformVelocity && controller->pushImpulse == 12.5f,
                          "every authored field reads back to the bit");
                CHECK_MSG(!controller->state.grounded && controller->state.ticksSinceGrounded == 0u && controller->state.floorEntity == entt::null, "and the state is the reset one");
            }
        } else if (name == "Defaults") {
            sawDefaults = true;
            const auto* controller = loaded.try_get<CharacterControllerComponent>(e);
            CHECK_MSG(controller != nullptr && controller->maxSlopeDegrees == 46.0f && controller->skinWidth == 0.02f && controller->maxSlides == 4 && controller->stopOnSlope &&
                          controller->constantSpeedOnSlope && controller->inheritPlatformVelocity && controller->up == glm::vec3(0.0f, 1.0f, 0.0f),
                      "a default controller comes back as the defaults");
        }
    }
    CHECK_MSG(sawPlain && sawHero && sawDefaults, "all three entities came back");

    // A scene from before the keys reads the defaults; a controller object with a wrong value reads the default for that key and keeps the rest.
    entt::registry older;
    CHECK(SceneSerializer::DeserializeFromString(older, plain).ok);
    int olderBodies = 0;
    for (auto e : older.view<RigidBodyComponent>()) {
        ++olderBodies;
        CHECK_MSG(older.get<RigidBodyComponent>(e).gravityScale == 1.0f && older.get<RigidBodyComponent>(e).maxLinearSpeed == 0.0f && older.get<RigidBodyComponent>(e).maxFallSpeed == 0.0f,
                  "a body with no new keys reads the defaults");
    }
    CHECK_MSG(olderBodies > 0, "and the scene without the keys had bodies to read them from (the loop above ran)");
    // A controller object with NO keys reads every field as its default: the hero's block emptied.
    {
        std::string emptied = text;
        const size_t heroAt = emptied.find("\"Tag\": \"Hero\"");
        const size_t open = heroAt == std::string::npos ? std::string::npos : emptied.find("\"CharacterController\": {", heroAt);
        const size_t close = open == std::string::npos ? std::string::npos : emptied.find("}", open);
        CHECK_MSG(close != std::string::npos, "the hero's controller block is in the text");
        if (close != std::string::npos) {
            emptied.replace(open, close - open + 1, "\"CharacterController\": { }");
            entt::registry empty;
            CHECK(SceneSerializer::DeserializeFromString(empty, emptied).ok);
            bool sawEmptyHero = false;
            for (auto e : empty.view<CharacterControllerComponent>()) {
                if (empty.get<TagComponent>(e).tag != "Hero") continue;
                sawEmptyHero = true;
                const auto& c = empty.get<CharacterControllerComponent>(e);
                CHECK_MSG(c.up == glm::vec3(0.0f, 1.0f, 0.0f) && c.maxSlopeDegrees == 46.0f && c.stepHeight == 0.0f && c.skinWidth == 0.02f && c.snapDistance == 0.1f && c.maxSlides == 4 &&
                              c.stopOnSlope && c.constantSpeedOnSlope && c.inheritPlatformVelocity && c.pushImpulse == 0.0f,
                          "an empty controller object reads every field as its default");
            }
            CHECK_MSG(sawEmptyHero, "the hero came back with an empty controller object (a lost entity checks nothing)");
        }
    }
    std::string wrong = text;
    const size_t at = wrong.find("\"MaxSlides\": 9");
    CHECK_MSG(at != std::string::npos, "the key the next check spells wrongly is written");
    if (at != std::string::npos) wrong.replace(at, std::string("\"MaxSlides\": 9").size(), "\"MaxSlides\": \"many\"");
    entt::registry bad;
    CHECK(SceneSerializer::DeserializeFromString(bad, wrong).ok);
    bool sawBadHero = false;
    for (auto e : bad.view<CharacterControllerComponent>()) {
        if (bad.get<TagComponent>(e).tag != "Hero") continue;
        sawBadHero = true;
        CHECK_MSG(bad.get<CharacterControllerComponent>(e).maxSlides == 4 && bad.get<CharacterControllerComponent>(e).stepHeight == 0.35f, "a value of the wrong kind is the default for that key, and the others are read");
    }
    CHECK_MSG(sawBadHero, "the hero came back with its wrong-kinded key (a lost entity checks nothing)");

    // A number that no int holds is converted by the defined rule of core/JsonInts.hpp (saturate), never by a cast that is undefined behaviour and gives -2147483648 on one machine and
    // 2147483647 on another: "MaxSlides": 1e10 means "a lot" and is read as a lot.
    const auto maxSlidesOf = [&](const char* number) {
        std::string edited = text;
        const size_t where = edited.find("\"MaxSlides\": 9");
        if (where != std::string::npos) edited.replace(where, std::string("\"MaxSlides\": 9").size(), std::string("\"MaxSlides\": ") + number);
        entt::registry registry2;
        CHECK(SceneSerializer::DeserializeFromString(registry2, edited).ok);
        for (auto e : registry2.view<CharacterControllerComponent>()) {
            if (registry2.get<TagComponent>(e).tag == "Hero") return registry2.get<CharacterControllerComponent>(e).maxSlides;
        }
        return -1;
    };
    CHECK_MSG(maxSlidesOf("1e10") == std::numeric_limits<int>::max() && maxSlidesOf("3000000000") == std::numeric_limits<int>::max() && maxSlidesOf("2147483648") == std::numeric_limits<int>::max(),
              "a MaxSlides past the int range saturates high on every machine (1e10, 3e9 and 2^31)");
    CHECK_MSG(maxSlidesOf("-1e10") == std::numeric_limits<int>::min() && maxSlidesOf("-2147483649") == std::numeric_limits<int>::min(), "and low");
    CHECK_MSG(maxSlidesOf("5.9") == 5 && maxSlidesOf("0") == 0 && maxSlidesOf("-3") == -3, "an in-range number truncates toward zero as it always did");
    // What Move makes of a saturated one: held to 1..16 (a scene that says 1e10 walks, a scene that says -1e10 gets one slide), checked in test_character.
}

static void testIntegrateAfterSolveIsWrittenOnlyWhenSet() {
    // RigidBodyComponent::integrateAfterSolve is Box2D's order of a step for one
    // body, and a body that never asks for it has nothing to say. A scene saved
    // before the key existed, and every body since that leaves it alone, is the
    // file it always was - byte for byte, which is what the whole block is
    // compared against below - and a body that does ask writes the key as the
    // last member, after the member that used to be last.
    //
    // Fails under: a writer that always emits the key (the plain block gains a
    // member); one that emits it as "false" (the same); a comma moved so the
    // plain block ends differently; a reader that defaults to true.
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Crate");
    registry.emplace<TransformComponent>(entity);
    registry.emplace<RigidBodyComponent>(entity);

    // The RigidBody block of a scene's text, whitespace collapsed to single
    // spaces so the comparison does not depend on how deep the entity is
    // indented.
    const auto block = [](const std::string& text) {
        const size_t begin = text.find("\"RigidBody\": {");
        if (begin == std::string::npos) return std::string();
        const size_t end = text.find("},", begin);
        if (end == std::string::npos) return std::string();
        std::string collapsed;
        bool pendingSpace = false;
        for (size_t i = begin; i < end + 2; ++i) {
            const char c = text[i];
            if (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
                pendingSpace = true;
                continue;
            }
            if (pendingSpace && !collapsed.empty()) collapsed += ' ';
            pendingSpace = false;
            collapsed += c;
        }
        return collapsed;
    };

    const std::string plain = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(plain.find("IntegrateAfterSolve") == std::string::npos,
              "a body that never asks writes no key");
    CHECK_MSG(block(plain) ==
                  "\"RigidBody\": { \"Velocity\": [0, 0, 0], \"Mass\": 1, \"UseGravity\": true, "
                  "\"Restitution\": 0.3, \"Friction\": 0.4, \"LinearDamping\": 0, "
                  "\"AngularVelocity\": [0, 0, 0], \"AngularDamping\": 0.05, "
                  "\"FreezeRotation\": false, \"LockPosition\": [false, false, false], "
                  "\"LockRotation\": [false, false, false], \"AllowSleep\": true, "
                  "\"IsKinematic\": false },",
              "and the block is exactly the one written before the key existed: " + block(plain));

    registry.get<RigidBodyComponent>(entity).integrateAfterSolve = true;
    const std::string flagged = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(block(flagged) ==
                  "\"RigidBody\": { \"Velocity\": [0, 0, 0], \"Mass\": 1, \"UseGravity\": true, "
                  "\"Restitution\": 0.3, \"Friction\": 0.4, \"LinearDamping\": 0, "
                  "\"AngularVelocity\": [0, 0, 0], \"AngularDamping\": 0.05, "
                  "\"FreezeRotation\": false, \"LockPosition\": [false, false, false], "
                  "\"LockRotation\": [false, false, false], \"AllowSleep\": true, "
                  "\"IsKinematic\": false, \"IntegrateAfterSolve\": true },",
              "a flagged body adds one member, last: " + block(flagged));

    const auto flagAfterLoading = [](const std::string& text) {
        entt::registry loaded;
        const auto result = SceneSerializer::DeserializeFromString(loaded, text);
        bool found = false;
        bool flag = false;
        for (auto [e, body] : loaded.view<RigidBodyComponent>().each()) {
            (void)e;
            found = true;
            flag = body.integrateAfterSolve;
        }
        return std::make_pair(result.ok && found, flag);
    };

    const auto onTrip = flagAfterLoading(flagged);
    CHECK_MSG(onTrip.first && onTrip.second, "a flagged body comes back flagged");

    // A file with no key at all - every scene on disk - is a body that has not
    // asked, and so is one that says so in as many words.
    const auto absent = flagAfterLoading(plain);
    CHECK_MSG(absent.first && !absent.second, "an absent key is false");

    std::string spelledOut = flagged;
    const std::string key = "\"IntegrateAfterSolve\": true";
    spelledOut.replace(spelledOut.find(key), key.size(), "\"IntegrateAfterSolve\": false");
    const auto no = flagAfterLoading(spelledOut);
    CHECK_MSG(no.first && !no.second, "and a key that says false is false");
}

static void testGroupsAreWrittenSortedAfterTheTagAndOnlyWhenThereAreAny() {
    // GroupsComponent is the first member after the tag, written only when non-empty: a scene whose
    // entities have no groups is the file it always was, byte for byte (the whole-file case in
    // test_lookup holds the round trips; this holds the position and the spelling).
    //
    // Fails under: a writer that always emits the key (the plain entity gains a member); one that writes
    // the names in the order the component holds them; one that puts the key after the Transform; a
    // trailing-comma mistake that breaks the JSON.
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Crate");
    registry.emplace<TransformComponent>(entity);

    const std::string plain = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(plain.find("Groups") == std::string::npos, "an entity with no groups writes no key");

    // A component a game filled in directly, unsorted, with a repeat and an empty name: written canonical.
    registry.emplace<GroupsComponent>(entity).names = {"zebra", "ant", "zebra", ""};
    const std::string grouped = SceneSerializer::SerializeToString(registry);
    const size_t tag = grouped.find("\"Tag\": \"Crate\",");
    const size_t groups = grouped.find("\"Groups\": [\"ant\", \"zebra\"],");
    const size_t transform = grouped.find("\"Transform\"");
    CHECK_MSG(tag != std::string::npos && groups != std::string::npos && transform != std::string::npos &&
                  tag < groups && groups < transform,
              "written canonical, sorted and unique, directly after the tag and before the transform");

    // And it is the same file otherwise: removing the one line gives the plain scene back.
    std::string stripped = grouped;
    const size_t lineStart = stripped.rfind('\n', groups) + 1;
    stripped.erase(lineStart, stripped.find('\n', groups) + 1 - lineStart);
    CHECK_MSG(stripped == plain, "and nothing else in the file moved");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, grouped).ok);
    bool found = false;
    for (auto [e, loadedGroups] : loaded.view<GroupsComponent>().each()) {
        (void)e;
        found = loadedGroups.names == std::vector<std::string>({"ant", "zebra"});
    }
    CHECK_MSG(found, "and it loads back");
}

// ---- S32: the solver's settings are scene data -----------------------------------------------------------------------------------------

namespace {
// The thirteen fields of SolverSettings, by the key each is written under, with a value in range that is not the default and not representable in six
// significant digits (the stream's default precision), and the way to read it back. Half of what a round trip can get wrong is a digit.
struct SolverKeyCase {
    const char* key;
    void (*set)(SolverSettings&);
    bool (*is)(const SolverSettings&);
};

const SolverKeyCase kSolverKeyCases[] = {
    {"VelocityIterations", [](SolverSettings& s) { s.velocityIterations = 12; }, [](const SolverSettings& s) { return s.velocityIterations == 12; }},
    {"JointIterations", [](SolverSettings& s) { s.jointIterations = 9; }, [](const SolverSettings& s) { return s.jointIterations == 9; }},
    {"Slop", [](SolverSettings& s) { s.slop = 0.0123456789f; }, [](const SolverSettings& s) { return s.slop == 0.0123456789f; }},
    {"Correction", [](SolverSettings& s) { s.correction = 0.3333333f; }, [](const SolverSettings& s) { return s.correction == 0.3333333f; }},
    {"RestVelocity", [](SolverSettings& s) { s.restVelocity = 0.123456789f; }, [](const SolverSettings& s) { return s.restVelocity == 0.123456789f; }},
    {"BounceBurial", [](SolverSettings& s) { s.bounceBurial = 0.0987654321f; }, [](const SolverSettings& s) { return s.bounceBurial == 0.0987654321f; }},
    {"SleepLinearVelocity", [](SolverSettings& s) { s.sleepLinearVelocity = 0.0711111f; }, [](const SolverSettings& s) { return s.sleepLinearVelocity == 0.0711111f; }},
    {"SleepAngularVelocity", [](SolverSettings& s) { s.sleepAngularVelocity = 0.0377777f; }, [](const SolverSettings& s) { return s.sleepAngularVelocity == 0.0377777f; }},
    {"SleepTime", [](SolverSettings& s) { s.sleepTime = 0.733333f; }, [](const SolverSettings& s) { return s.sleepTime == 0.733333f; }},
    {"SleepWakeDistance", [](SolverSettings& s) { s.sleepWakeDistance = 3.3333e-4f; }, [](const SolverSettings& s) { return s.sleepWakeDistance == 3.3333e-4f; }},
    {"DefaultFriction", [](SolverSettings& s) { s.defaultFriction = 0.6180339f; }, [](const SolverSettings& s) { return s.defaultFriction == 0.6180339f; }},
    {"DefaultRestitution", [](SolverSettings& s) { s.defaultRestitution = 0.1234567f; }, [](const SolverSettings& s) { return s.defaultRestitution == 0.1234567f; }},
    {"StepHz", [](SolverSettings& s) { s.stepHz = 77.123456f; }, [](const SolverSettings& s) { return s.stepHz == 77.123456f; }},
};

SolverSettings everyFieldTuned() {
    SolverSettings tuned;
    for (const SolverKeyCase& field : kSolverKeyCases) field.set(tuned);
    return tuned;
}

size_t countOf(const std::string& haystack, const std::string& needle) {
    size_t count = 0;
    for (size_t at = haystack.find(needle); at != std::string::npos; at = haystack.find(needle, at + needle.size())) ++count;
    return count;
}

uint32_t bitsOfFloat(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

// The settings a load left in the registry's context. A load that failed (a writer that regressed and wrote text the reader refuses) leaves none, and `get` of a context
// variable that is not there is undefined behaviour: in Release a segmentation fault with no FAIL line at all (found by a deliberate defect of the writer, in S32's review).
// This one FAILS by name and hands back the defaults, so the checks after it fail by name too.
const PhysicsSettings& settingsAfterLoad(entt::registry& registry) {
    static const PhysicsSettings none;
    const auto* settings = registry.ctx().find<PhysicsSettings>();
    CHECK_MSG(settings != nullptr, "the load left PhysicsSettings in the context");
    return settings != nullptr ? *settings : none;
}

size_t solverWarnings(std::string* text = nullptr) {
    size_t count = 0;
    for (const auto& entry : Log::Snapshot()) {
        if (entry.level == Log::Level::Warning && entry.category == "SceneSerializer" && entry.message.find("solver setting") != std::string::npos) {
            ++count;
            if (text != nullptr) *text = entry.message;
        }
    }
    return count;
}

std::string sceneWithPhysics(const std::string& physicsKeys) {
    return std::string(R"({"Version": )") + std::to_string(AssetVersion::kScene) +
           R"(, "Scene": "t", "Physics": {"Gravity": [0, -9.81, 0], "GroundPlane": false, "GroundPlaneY": 0)" + physicsKeys + R"(}, "Entities": []})";
}
} // namespace

static void testLayerNamesRoundTripAndDefaultsWriteNothing() {
    // S1: the collision layers' names are labels in the scene's Physics block, written ONLY when one is not empty.
    const std::string kLine = "  \"Physics\": { \"Gravity\": [0, -9.81, 0], \"GroundPlane\": false, \"GroundPlaneY\": 0 },\n";

    // All empty (or none) writes the line it always wrote, in the file and in the snapshot.
    {
        entt::registry registry;
        PhysicsSettings settings;
        settings.layerNames = {"", "", ""};
        registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
        CHECK_MSG(SceneSerializer::SerializeToString(registry).find(kLine) != std::string::npos, "names that are all empty write the old Physics line");
        CHECK_MSG(SceneSerializer::SerializeToString(registry).find("LayerNames") == std::string::npos, "and no key");
        CHECK_MSG(SceneSerializer::SerializeSnapshot(registry).find("LayerNames") == std::string::npos, "nor does the snapshot");
    }

    // Names survive a file and a snapshot, one with a quote and a backslash in it, an empty one in the middle, and trailing empties are not written.
    entt::registry registry;
    PhysicsSettings settings;
    settings.layerNames = {"Default", "Player \"One\"", "", "back\\slash", "", ""};
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
    const std::string text = SceneSerializer::SerializeToString(registry);
    const std::string expected = "\"LayerNames\": [\"Default\", \"Player \\\"One\\\"\", \"\", \"back\\\\slash\"]";
    CHECK_MSG(text.find(expected) != std::string::npos, "the array runs to the last named layer, each name escaped: " + text);
    for (const bool snapshot : {false, true}) {
        entt::registry loaded;
        const std::string source = snapshot ? SceneSerializer::SerializeSnapshot(registry) : text;
        CHECK(SceneSerializer::DeserializeFromString(loaded, source).ok);
        const auto* back = loaded.ctx().find<PhysicsSettings>();
        CHECK_MSG(back != nullptr, "the load leaves PhysicsSettings in the context");
        if (back == nullptr) continue;
        CHECK_MSG(back->layerNames.size() == 4 && back->layerNames[0] == "Default" && back->layerNames[1] == "Player \"One\"" && back->layerNames[2].empty() && back->layerNames[3] == "back\\slash",
                  std::string("the names read back as written (") + (snapshot ? "snapshot" : "file") + ")");
        CHECK_MSG(back->LayerMask("back\\slash") == 8u, "and a lookup finds the escaped name");
        CHECK_NEAR(back->gravity.y, -9.81f);
    }

    // Forty names set from code are written as thirty-two: there are no more layers, and a file that carried the rest would read back as thirty-two anyway.
    {
        entt::registry big;
        PhysicsSettings many;
        for (int i = 0; i < 40; ++i) many.layerNames.push_back("L" + std::to_string(i));
        big.ctx().insert_or_assign<PhysicsSettings>(std::move(many));
        const std::string bigText = SceneSerializer::SerializeToString(big);
        CHECK_MSG(bigText.find("\"L31\"") != std::string::npos && bigText.find("\"L32\"") == std::string::npos, "the writer writes the first thirty-two names and not the rest");
    }

    // A hand-edited array of 40 names loads 32; a non-string element is an empty name; a value that is not an array is none; a scene with no key has none. The scenes are
    // the engine's own default text with the Physics block's closing brace replaced.
    entt::registry blank;
    blank.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});
    const std::string base = SceneSerializer::SerializeToString(blank);
    const std::string kTail = "\"GroundPlaneY\": 0 },\n";
    CHECK_MSG(base.find(kTail) != std::string::npos, "the premise: the default scene text ends its Physics block here");
    const auto withKeys = [&](const std::string& keys) {
        std::string edited = base;
        edited.replace(edited.find(kTail), kTail.size(), "\"GroundPlaneY\": 0, " + keys + " },\n");
        return edited;
    };
    {
        std::string names;
        for (int i = 0; i < 40; ++i) names += (i ? ", " : "") + std::string("\"L") + std::to_string(i) + "\"";
        entt::registry loaded;
        CHECK(SceneSerializer::DeserializeFromString(loaded, withKeys("\"LayerNames\": [" + names + "]")).ok);
        const auto& back = loaded.ctx().get<PhysicsSettings>();
        CHECK_MSG(back.layerNames.size() == 32 && back.layerNames[31] == "L31", "forty names load thirty-two");
        CHECK_MSG(back.LayerMask("L31") == 0x80000000u && back.LayerMask("L32") == 0, "layer 31 is the last");
    }
    {
        entt::registry loaded;
        CHECK(SceneSerializer::DeserializeFromString(loaded, withKeys("\"LayerNames\": [\"A\", 7, null, true, \"E\", \"\"]")).ok);
        const auto& back = loaded.ctx().get<PhysicsSettings>();
        CHECK_MSG(back.layerNames.size() == 5 && back.layerNames[0] == "A" && back.layerNames[1].empty() && back.layerNames[2].empty() && back.layerNames[3].empty() && back.layerNames[4] == "E",
                  "a name that is not a string is an empty one, and the empties after the last name are dropped");
        for (const char* bad : {"\"LayerNames\": \"Player\"", "\"LayerNames\": 3", "\"LayerNames\": { \"0\": \"A\" }", "\"LayerNames\": null"}) {
            entt::registry other;
            PhysicsSettings previous;
            previous.layerNames = {"Inherited"};
            other.ctx().insert_or_assign<PhysicsSettings>(std::move(previous));
            CHECK(SceneSerializer::DeserializeFromString(other, withKeys(bad)).ok);
            CHECK_MSG(other.ctx().get<PhysicsSettings>().layerNames.empty(), std::string("a value that is not an array is no names, and the last scene's are not inherited: ") + bad);
        }
        entt::registry bare;
        PhysicsSettings previous;
        previous.layerNames = {"Inherited"};
        bare.ctx().insert_or_assign<PhysicsSettings>(std::move(previous));
        CHECK(SceneSerializer::DeserializeFromString(bare, base).ok);
        CHECK_MSG(bare.ctx().get<PhysicsSettings>().layerNames.empty(), "a scene with no key has no names, whatever the one before it had");
    }
}

static void testSolverSettingsRoundTripAndDefaultsWriteNothing() {
    // DEFAULTS WRITE NOTHING. The Physics line of a scene whose solver settings are all default is, byte for byte, what it was before the settings
    // existed (and the probe that diffed the whole text and snapshot of six worlds against the unmodified tree said the same): a committed scene
    // file and a game's baselines do not move.
    const std::string kLine = "  \"Physics\": { \"Gravity\": [0, -9.81, 0], \"GroundPlane\": false, \"GroundPlaneY\": 0 },\n";
    entt::registry plain;
    plain.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});
    const std::string text = SceneSerializer::SerializeToString(plain);
    CHECK_MSG(text.find(kLine) != std::string::npos, "a default Physics block is the line it always was: " + text);
    for (const SolverKeyCase& field : kSolverKeyCases) {
        CHECK_MSG(text.find(field.key) == std::string::npos, std::string("and carries no ") + field.key);
    }
    entt::registry absent;
    CHECK_MSG(SceneSerializer::SerializeToString(absent).find(kLine) != std::string::npos, "nor does a registry with no PhysicsSettings at all");
    // The snapshot writes every float at nine digits, gravity's included (the line as the unmodified tree wrote it).
    const std::string kSnapshotLine = "  \"Physics\": { \"Gravity\": [0, -9.81000042, 0], \"GroundPlane\": false, \"GroundPlaneY\": 0 },\n";
    CHECK_MSG(SceneSerializer::SerializeSnapshot(plain).find(kSnapshotLine) != std::string::npos, "nor does the snapshot Play and undo take");

    // A value that Sanitised() turns into the default is no setting, and nothing is written for it; one that it turns into something else is written
    // as that (a count of 1000 is the 64 the solver uses).
    PhysicsSettings nan;
    nan.solver.slop = std::numeric_limits<float>::quiet_NaN();
    nan.solver.stepHz = std::numeric_limits<float>::infinity();
    entt::registry sick;
    sick.ctx().insert_or_assign<PhysicsSettings>(std::move(nan));
    CHECK_MSG(SceneSerializer::SerializeToString(sick).find(kLine) != std::string::npos, "a NaN slop and an infinite rate sanitise to the defaults and write nothing");
    PhysicsSettings huge;
    huge.solver.velocityIterations = 1000;
    entt::registry big;
    big.ctx().insert_or_assign<PhysicsSettings>(std::move(huge));
    const std::string bigText = SceneSerializer::SerializeToString(big);
    CHECK_MSG(bigText.find("\"VelocityIterations\": 64") != std::string::npos, "while 1000 iterations are written as the 64 the solver uses");
    CHECK_MSG(countOf(bigText, "Iterations") == 1, "and only that key");

    // Each field is written under its own key, alone, and nothing else is.
    for (const SolverKeyCase& field : kSolverKeyCases) {
        PhysicsSettings one;
        field.set(one.solver);
        entt::registry registry;
        registry.ctx().insert_or_assign<PhysicsSettings>(std::move(one));
        const std::string written = SceneSerializer::SerializeToString(registry);
        CHECK_MSG(written.find(std::string("\"") + field.key + "\": ") != std::string::npos, std::string("a changed ") + field.key + " is written");
        size_t keys = 0;
        for (const SolverKeyCase& other : kSolverKeyCases) keys += written.find(std::string("\"") + other.key + "\"") != std::string::npos ? 1u : 0u;
        CHECK_MSG(keys == 1, std::string(field.key) + " is the only solver key written (" + std::to_string(keys) + ")");
        entt::registry loaded;
        CHECK(SceneSerializer::DeserializeFromString(loaded, written).ok);
        const SolverSettings& readBack = settingsAfterLoad(loaded).solver;
        CHECK_MSG(field.is(readBack), std::string(field.key) + " reads back exactly, bit for bit");
        CHECK_MSG(readBack.Sanitised() == readBack, std::string(field.key) + " is stored sanitised");
    }

    // ALL THIRTEEN through the file, through the snapshot, and written again: the text of a load is the text of the save.
    PhysicsSettings settings;
    settings.gravity = glm::vec3(0.0f, -1.62f, 0.0f);
    settings.hasGroundPlane = true;
    settings.groundPlaneY = -12.5f;
    settings.solver = everyFieldTuned();
    entt::registry source;
    source.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings(settings));
    CHECK_MSG(SceneSerializer::Serialize(source, kScene).ok, "the scene saves");
    entt::registry fromFile;
    const auto loaded = SceneSerializer::Deserialize(fromFile, kScene);
    std::string onDisk;
    {
        std::ifstream in(kScene);
        std::stringstream ss;
        ss << in.rdbuf();
        onDisk = ss.str();
    }
    std::remove(kScene.c_str());
    CHECK_MSG(loaded.ok, "and loads: " + loaded.message);
    const SolverSettings& back = settingsAfterLoad(fromFile).solver;
    for (const SolverKeyCase& field : kSolverKeyCases) CHECK_MSG(field.is(back), std::string(field.key) + " survives a save and a load of the FILE (six digits would not do)");
    CHECK_MSG(back == settings.solver, "every field at once");
    CHECK_NEAR(settingsAfterLoad(fromFile).gravity.y, -1.62f);
    CHECK_MSG(SceneSerializer::SerializeToString(fromFile) == onDisk, "a scene written, loaded and written again is the same bytes");

    const std::string snapshot = SceneSerializer::SerializeSnapshot(source);
    entt::registry fromSnapshot;
    CHECK(SceneSerializer::DeserializeFromString(fromSnapshot, snapshot).ok);
    CHECK_MSG(settingsAfterLoad(fromSnapshot).solver == settings.solver, "and through the snapshot");
    CHECK_MSG(SceneSerializer::SerializeSnapshot(fromSnapshot) == snapshot, "whose text is stable too");

    // The Gravity keys are NOT changed: six digits, as they always were, so no scene's text moves.
    PhysicsSettings oddGravity;
    oddGravity.gravity = glm::vec3(0.1234567f, -9.81f, 0.0f);
    oddGravity.solver = everyFieldTuned();
    entt::registry odd;
    odd.ctx().insert_or_assign<PhysicsSettings>(std::move(oddGravity));
    const std::string oddText = SceneSerializer::SerializeToString(odd);
    CHECK_MSG(oddText.find("[0.123457, -9.81, 0]") != std::string::npos, "gravity still has six digits beside the solver keys: " + oddText);
    CHECK_MSG(oddText.find("\"Slop\": 0.0123456791") != std::string::npos, "while a solver key carries the nine a float needs: " + oddText);
    CHECK_MSG(oddText.find("\"Slop\": 0.0123457") == std::string::npos, "and the six-digit form of it is not written");
    CHECK_MSG(oddText.find("\"TickRate\": 60") != std::string::npos, "the next block is written at six digits again");
}

static void testAHandEditedSolverBlockLoadsClampedOrDefaulted() {
    Log::Clear();
    entt::registry registry;
    const auto result = SceneSerializer::DeserializeFromString(
        registry, sceneWithPhysics(R"(, "VelocityIterations": 0, "JointIterations": 1000, "Slop": "fast", "Correction": 7, "StepHz": 1e999, )"
                                   R"("SleepTime": -2, "RestVelocity": true, "BounceBurial": 0.2, "DefaultFriction": null)"));
    CHECK_MSG(result.ok, "a scene with nonsense in its solver keys still loads: " + result.message);
    const SolverSettings& solver = settingsAfterLoad(registry).solver;
    CHECK_MSG(solver.velocityIterations == 1, "0 iterations load as 1");
    CHECK_MSG(solver.jointIterations == 64, "1000 load as 64");
    CHECK_MSG(solver.slop == SolverSettings{}.slop, "a string where a number belongs is the default");
    CHECK_MSG(solver.correction == 1.0f, "a correction of 7 is 1");
    CHECK_MSG(solver.stepHz == 60.0f, "a number too big for a float (an infinity) is the default");
    CHECK_MSG(solver.sleepTime == 0.0f && bitsOfFloat(solver.sleepTime) == 0u, "a negative time is +0");
    CHECK_MSG(solver.restVelocity == SolverSettings{}.restVelocity, "a boolean is not a number: the default");
    CHECK_MSG(solver.bounceBurial == 0.2f, "and what is fine is kept");
    CHECK_MSG(solver.defaultFriction == SolverSettings{}.defaultFriction, "null is the default");
    CHECK_MSG(solver.Sanitised() == solver, "the stored block is sanitised");
    std::string warning;
    CHECK_MSG(solverWarnings(&warning) == 1, "ONE warning for the load, however many keys were out of range (" + std::to_string(solverWarnings()) + ")");
    // It names the keys that changed, in the table's order, and not the ones that merely fell back to their defaults (a string where a number belongs).
    const std::string named = ": VelocityIterations, JointIterations, Correction, SleepTime, StepHz.";
    CHECK_MSG(warning.rfind("5 solver setting(s)", 0) == 0 && warning.size() > named.size() && warning.compare(warning.size() - named.size(), named.size(), named) == 0,
              "and says which: " + warning);

    // ONE key out of range is warned about too: a warning that waited for two would be silent for the commonest case, a single typo (a deliberate defect of the
    // S32 review, `count > 1`, was missed by every gate until this case).
    Log::Clear();
    entt::registry single;
    CHECK(SceneSerializer::DeserializeFromString(single, sceneWithPhysics(R"(, "Slop": -1)")).ok);
    std::string singleWarning;
    const std::string singleNamed = ": Slop.";
    CHECK_MSG(solverWarnings(&singleWarning) == 1, "a single key out of range is one warning (" + std::to_string(solverWarnings()) + ")");
    CHECK_MSG(singleWarning.rfind("1 solver setting(s)", 0) == 0 && singleWarning.size() > singleNamed.size() &&
                  singleWarning.compare(singleWarning.size() - singleNamed.size(), singleNamed.size(), singleNamed) == 0,
              "that says 1 and names the key: " + singleWarning);
    CHECK_MSG(settingsAfterLoad(single).solver.slop == 0.0f, "and the value is clamped (-1 is 0)");

    // A scene with nothing wrong says nothing, including one that sets a solver key to a value in range, and one that sets a key to its default.
    Log::Clear();
    entt::registry clean;
    CHECK(SceneSerializer::DeserializeFromString(clean, sceneWithPhysics(R"(, "Slop": 0.02, "VelocityIterations": 8, "StepHz": 60)")).ok);
    CHECK_MSG(solverWarnings() == 0, "nothing in range is warned about");
    CHECK_MSG(settingsAfterLoad(clean).solver.slop == 0.02f && settingsAfterLoad(clean).solver.velocityIterations == 8, "and is read");

    // An iteration count is an integer: a fraction is cut, and a hand-typed 8.9 is 8.
    entt::registry fractional;
    CHECK(SceneSerializer::DeserializeFromString(fractional, sceneWithPhysics(R"(, "VelocityIterations": 8.9, "JointIterations": -3)")).ok);
    CHECK_MSG(settingsAfterLoad(fractional).solver.velocityIterations == 8 && settingsAfterLoad(fractional).solver.jointIterations == 1,
              "a fractional count is cut and a negative one is 1");

    // A scene with no solver keys loaded over one that has them: assigned, never inherited.
    entt::registry second;
    PhysicsSettings tuned;
    tuned.solver = everyFieldTuned();
    second.ctx().insert_or_assign<PhysicsSettings>(std::move(tuned));
    CHECK(SceneSerializer::DeserializeFromString(second, sceneWithPhysics("")).ok);
    CHECK_MSG(settingsAfterLoad(second).solver.IsDefault(), "a scene that does not mention the solver does not inherit the last one's");
    entt::registry third;
    third.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});
    third.ctx().get<PhysicsSettings>().solver = everyFieldTuned();
    CHECK(SceneSerializer::DeserializeFromString(third, R"({"Version": )" + std::to_string(AssetVersion::kScene) + R"(, "Scene": "t", "Entities": []})").ok);
    CHECK_MSG(settingsAfterLoad(third).solver.IsDefault(), "and one with no Physics block at all resets them too");
}

// --- S5 step 0a: pin today's bytes before the writer moves --------------------------------------------------------
//
// The scene writer is about to give its Parent / JointConnectedBody mapping to EntityListCodec, and every scene
// anyone has saved goes through it. No test compared a scene's TEXT with anything but a re-read of itself (searched
// tests/ for a literal: MainScene.scene appears only as a path), so a change that reordered a key or moved a comma
// would have passed every suite and rewritten every committed scene. This text was captured from the writer BEFORE
// that change and is held against the writer after it: a three-deep parent chain, a joint hung from another entity,
// a game component, an entity with no transform, and the world-level blocks around them.
//
// A prefab with no parent and no children is held the same way, with the rotated root whose Euler angles a
// decompose would not give back: the flat layout is the file it always was.

namespace {

// Captured from the unmodified tree (c877307) by building this suite against that tree's headers and library.
const std::string kCharSceneText = R"SCENE({
  "Version": 3,
  "Scene": "MainScene",
  "Physics": { "Gravity": [0, -9.81, 0], "GroundPlane": false, "GroundPlaneY": 0 },
  "Simulation": { "TickRate": 60 },
  "Environment": { "Hdri": "", "Intensity": 1 },
  "Rendering": { "BloomThreshold": 1, "BloomSoftKnee": 0.5, "BloomIntensity": 0.55, "Exposure": 1, "FogDensity": 0, "FogColor": [0.55, 0.6, 0.68], "Background": "Sky", "BackgroundColor": [0.086, 0.102, 0.133] },
  "Entities": [
    {
      "Tag": "Root",
      "Transform": {
        "Position": [1, 2, 3],
        "Rotation": [0, 0, 0],
        "Scale": [1, 1, 1]
      },
      "Game": {
        "CharMarker": { "Level": 3 }
      },
      "HasRenderable": false
    },
    {
      "Parent": 0,
      "Tag": "Middle",
      "Transform": {
        "Position": [0.5, 0, 0],
        "Rotation": [0, 0, 0],
        "Scale": [1, 1, 1]
      },
      "HasRenderable": false
    },
    {
      "Parent": 1,
      "JointConnectedBody": 0,
      "Tag": "Leaf",
      "Transform": {
        "Position": [0, 0.25, 0],
        "Rotation": [0, 0.5, 0],
        "Scale": [1, 1, 1]
      },
      "Joint": { "Type": 2, "Anchor": [0, 1, 0], "ConnectedAnchor": [0, 0, 0], "Axis": [0, 1, 0], "ConnectedAxis": [0, 1, 0], "Distance": 2, "Rope": false, "UseLimit": false, "MinAngle": -1.5708, "MaxAngle": 1.5708, "UseSpring": false, "SpringFrequency": 0, "SpringDamping": 1, "SpringRestAngle": 0, "UseMotor": false, "MotorSpeed": 0, "MaxMotorTorque": 10, "BreakForce": 0, "BreakTorque": 0, "SolveOrder": 0, "Stiffness": 0.8, "Enabled": true },
      "HasRenderable": false
    },
    {
      "Tag": "Bare",
      "HasRenderable": false
    }
  ]
}
)SCENE";
const std::string kCharFlatPrefabText = R"PREFAB({
  "Version": 2,
  "Tag": "Lone",
  "Transform": {
    "Position": [1, 2, 3],
    "Rotation": [0.3, 2, -0.4],
    "Scale": [1, 2, 1]
  },
  "Mesh": {
    "Primitive": "Cube",
    "Path": ""
  },
  "Renderable": { "Visible": true, "CastsShadow": true, "SortKey": 0 },
  "HasRenderable": true
}
)PREFAB";
const std::string kCharSceneWithIdsText = R"SCENE({
  "Version": 3,
  "Scene": "MainScene",
  "NextEntityId": 5,
  "Physics": { "Gravity": [0, -9.81, 0], "GroundPlane": false, "GroundPlaneY": 0 },
  "Simulation": { "TickRate": 60 },
  "Environment": { "Hdri": "", "Intensity": 1 },
  "Rendering": { "BloomThreshold": 1, "BloomSoftKnee": 0.5, "BloomIntensity": 0.55, "Exposure": 1, "FogDensity": 0, "FogColor": [0.55, 0.6, 0.68], "Background": "Sky", "BackgroundColor": [0.086, 0.102, 0.133] },
  "Entities": [
    {
      "Id": 1,
      "Tag": "Root",
      "Transform": {
        "Position": [1, 2, 3],
        "Rotation": [0, 0, 0],
        "Scale": [1, 1, 1]
      },
      "Game": {
        "CharMarker": { "Level": 3 }
      },
      "HasRenderable": false
    },
    {
      "Id": 2,
      "Parent": 0,
      "Tag": "Middle",
      "Transform": {
        "Position": [0.5, 0, 0],
        "Rotation": [0, 0, 0],
        "Scale": [1, 1, 1]
      },
      "HasRenderable": false
    },
    {
      "Id": 3,
      "Parent": 1,
      "JointConnectedBody": 0,
      "Tag": "Leaf",
      "Transform": {
        "Position": [0, 0.25, 0],
        "Rotation": [0, 0.5, 0],
        "Scale": [1, 1, 1]
      },
      "Joint": { "Type": 2, "Anchor": [0, 1, 0], "ConnectedAnchor": [0, 0, 0], "Axis": [0, 1, 0], "ConnectedAxis": [0, 1, 0], "Distance": 2, "Rope": false, "UseLimit": false, "MinAngle": -1.5708, "MaxAngle": 1.5708, "UseSpring": false, "SpringFrequency": 0, "SpringDamping": 1, "SpringRestAngle": 0, "UseMotor": false, "MotorSpeed": 0, "MaxMotorTorque": 10, "BreakForce": 0, "BreakTorque": 0, "SolveOrder": 0, "Stiffness": 0.8, "Enabled": true },
      "HasRenderable": false
    },
    {
      "Id": 4,
      "Tag": "Bare",
      "HasRenderable": false
    }
  ]
}
)SCENE";

struct CharMarker {
    int level{0};
};

struct ScopedCharMarker {
    ScopedCharMarker() {
        ComponentCodec::RegisterComponent(
            "CharMarker",
            [](const entt::registry& registry, entt::entity entity, std::ostream& out) -> bool {
                const auto* marker = registry.try_get<CharMarker>(entity);
                if (!marker) return false;
                out << "{ \"Level\": " << marker->level << " }";
                return true;
            },
            [](entt::registry& registry, entt::entity entity, const Json::Value& value) {
                registry.emplace_or_replace<CharMarker>(entity, CharMarker{static_cast<int>(value["Level"].AsNumber(0.0))});
            });
    }
    ~ScopedCharMarker() { ComponentCodec::ClearRegisteredComponents(); }
};

} // namespace

static void testSceneTextIsUnchangedByTheEntityListCodec() {
    ScopedCharMarker marker;

    entt::registry registry;
    const entt::entity root = registry.create();
    registry.emplace<TagComponent>(root, "Root");
    registry.emplace<TransformComponent>(root).position = glm::vec3(1.0f, 2.0f, 3.0f);
    registry.emplace<CharMarker>(root).level = 3;

    const entt::entity middle = registry.create();
    registry.emplace<TagComponent>(middle, "Middle");
    registry.emplace<TransformComponent>(middle).position = glm::vec3(0.5f, 0.0f, 0.0f);
    registry.emplace<HierarchyComponent>(middle, root);

    const entt::entity leaf = registry.create();
    registry.emplace<TagComponent>(leaf, "Leaf");
    auto& leafTransform = registry.emplace<TransformComponent>(leaf);
    leafTransform.position = glm::vec3(0.0f, 0.25f, 0.0f);
    leafTransform.rotation = glm::vec3(0.0f, 0.5f, 0.0f);
    registry.emplace<HierarchyComponent>(leaf, middle);

    // The joint on the leaf hangs from the root, which is earlier in the array than the leaf is.
    auto& joint = registry.emplace<JointComponent>(leaf);
    joint.type = JointComponent::Type::Hinge;
    joint.connectedBody = root;
    joint.anchor = glm::vec3(0.0f, 1.0f, 0.0f);

    // An entity that is neither parented nor placed, and a root created last.
    const entt::entity bare = registry.create();
    registry.emplace<TagComponent>(bare, "Bare");

    const std::string text = SceneSerializer::SerializeToString(registry);
    const std::string expected = kCharSceneText;
    CHECK_MSG(text == expected, "the scene writer's bytes moved:\n" + text);

    // And it still reads back as the same world, written again byte for byte.
    entt::registry again;
    CHECK(SceneSerializer::DeserializeFromString(again, text).ok);
    CHECK_MSG(SceneSerializer::SerializeToString(again) == text, "write, read, write is a fixed point");

    // The same world once it is in use for stable ids: "Id" comes ahead of the links, and the header says where the
    // counter stands. Pinned for the same reason, and for this one in particular: the id is the one member of an
    // element that is NOT the codec's.
    EntityIds::Attach(registry);
    EntityIds::AssignAll(registry);
    const std::string numbered = SceneSerializer::SerializeToString(registry);
    const std::string expectedNumbered = kCharSceneWithIdsText;
    CHECK_MSG(numbered == expectedNumbered, "the numbered scene writer's bytes moved:\n" + numbered);
}

static void testFlatPrefabFileBytesAreUnchangedByTreePrefabs() {
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, "Lone");
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = glm::vec3(1.0f, 2.0f, 3.0f);
    transform.rotation = glm::vec3(0.3f, 2.0f, -0.4f);
    transform.scale = glm::vec3(1.0f, 2.0f, 1.0f);
    registry.emplace<MeshComponent>(entity, "Cube", "", 24u, 36u);
    registry.emplace<RenderableComponent>(entity);

    const std::string path = "test_char_flat_prefab_tmp.prefab";
    std::remove(path.c_str());
    CHECK(PrefabSerializer::SavePrefab(registry, entity, path).ok);
    std::ifstream file(path, std::ios::binary);
    std::stringstream text;
    text << file.rdbuf();
    file.close();
    std::remove(path.c_str());

    const std::string expected = ::test::textModeBytes(kCharFlatPrefabText);
    CHECK_MSG(text.str() == expected, "the flat prefab's bytes moved:\n" + text.str());
}

// S35: the three components of tile collision round trip with their authored fields, write nothing when absent, write only what they hold (an empty shape table is no
// key), keep their runtime state out of the file, and a file can say anything: a table or a path longer than any a game wants is cut, a shape that is not a byte is Solid,
// and a platform with no waypoints is a platform that goes nowhere.
static void testTheTileColliderTheOneWayPlatformAndTheMovingPlatformRoundTrip() {
    entt::registry registry;
    const auto plain = registry.create();
    registry.emplace<TagComponent>(plain, "Plain");
    registry.emplace<TransformComponent>(plain);
    registry.emplace<TilemapComponent>(plain);
    const std::string before = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(before.find("TilemapCollider") == std::string::npos && before.find("OneWayPlatform") == std::string::npos && before.find("MovingPlatform") == std::string::npos,
              "a scene with none of them writes none of the three keys");

    const auto grid = registry.create();
    registry.emplace<TagComponent>(grid, "Grid");
    registry.emplace<TransformComponent>(grid);
    registry.emplace<TilemapComponent>(grid).Resize(3, 2);
    {
        auto& collider = registry.emplace<TilemapColliderComponent>(grid);
        collider.isTrigger = true;
        collider.layer = 4u;
        collider.collidesWith = 0xF0u;
        collider.thickness = 3.5f;
        collider.shapes = {1, 0, 3, 2, 1};
    }
    const auto bare = registry.create();
    registry.emplace<TagComponent>(bare, "Bare");
    registry.emplace<TransformComponent>(bare);
    registry.emplace<TilemapComponent>(bare);
    registry.emplace<TilemapColliderComponent>(bare);
    const auto ledge = registry.create();
    registry.emplace<TagComponent>(ledge, "Ledge");
    registry.emplace<TransformComponent>(ledge);
    registry.emplace<OneWayPlatformComponent>(ledge).normal = glm::vec3(0.0f, 0.0f, -1.0f);
    const auto lift = registry.create();
    registry.emplace<TagComponent>(lift, "Lift");
    registry.emplace<TransformComponent>(lift);
    {
        auto& platform = registry.emplace<MovingPlatformComponent>(lift);
        platform.waypoints = {glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(4.5f, 1.0f, -2.0f), glm::vec3(4.5f, 6.0f, 0.125f)};
        platform.speed = 3.25f;
        platform.pingPong = false;
        platform.pauseTicks = 45;
        platform.segment = 2;
        platform.along = 1.5f;
        platform.pauseLeft = 7;
    }
    const auto still = registry.create();
    registry.emplace<TagComponent>(still, "Still");
    registry.emplace<TransformComponent>(still);
    registry.emplace<MovingPlatformComponent>(still);

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("\"TilemapCollider\"") != std::string::npos && text.find("\"OneWayPlatform\"") != std::string::npos && text.find("\"MovingPlatform\"") != std::string::npos,
              "the three keys are written");
    CHECK_MSG(text.find("Segment") == std::string::npos && text.find("Along") == std::string::npos && text.find("PauseLeft") == std::string::npos, "and none of the platform's runtime state");
    CHECK_MSG(text.find("\"Shapes\": [1, 0, 3, 2, 1]") != std::string::npos, "the table is an integer array");
    const size_t bareAt = text.find("\"Bare\"");
    const size_t bareCollider = bareAt == std::string::npos ? std::string::npos : text.find("\"TilemapCollider\"", bareAt);
    CHECK_MSG(bareCollider != std::string::npos && text.find("\"Shapes\"", bareCollider) > text.find("}", bareCollider) , "an empty table writes no Shapes key");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    const auto named = [&](const char* name) {
        for (auto e : loaded.view<TagComponent>()) {
            if (loaded.get<TagComponent>(e).tag == name) return e;
        }
        return entt::entity{entt::null};
    };
    const auto* g = loaded.try_get<TilemapColliderComponent>(named("Grid"));
    CHECK_MSG(g != nullptr && g->isTrigger && g->layer == 4u && g->collidesWith == 0xF0u && g->thickness == 3.5f && g->shapes == std::vector<uint8_t>({1, 0, 3, 2, 1}),
              "the collider reads back to the bit");
    const auto* b = loaded.try_get<TilemapColliderComponent>(named("Bare"));
    CHECK_MSG(b != nullptr && !b->isTrigger && b->layer == CollisionLayer::kDefault && b->collidesWith == CollisionLayer::kAll && b->thickness == 2.0f && b->shapes.empty(),
              "a default collider comes back as the defaults");
    CHECK_MSG(!loaded.all_of<TilemapColliderComponent>(named("Plain")), "a map with no collider object has none");
    const auto* o = loaded.try_get<OneWayPlatformComponent>(named("Ledge"));
    CHECK_MSG(o != nullptr && o->normal == glm::vec3(0.0f, 0.0f, -1.0f), "the one-way normal reads back");
    const auto* m = loaded.try_get<MovingPlatformComponent>(named("Lift"));
    CHECK_MSG(m != nullptr && m->waypoints.size() == 3 && m->waypoints[1] == glm::vec3(4.5f, 1.0f, -2.0f) && m->waypoints[2] == glm::vec3(4.5f, 6.0f, 0.125f) && m->speed == 3.25f &&
                  !m->pingPong && m->pauseTicks == 45,
              "the platform's path and its authored fields read back to the bit");
    CHECK_MSG(m != nullptr && m->segment == 0u && m->along == 0.0f && m->pauseLeft == 0, "and the runtime state is the reset one");
    const auto* s = loaded.try_get<MovingPlatformComponent>(named("Still"));
    CHECK_MSG(s != nullptr && s->waypoints.empty() && s->speed == 2.0f && s->pingPong && s->pauseTicks == 0, "a default platform comes back as the defaults");

    // Written again, the same bytes.
    CHECK_MSG(SceneSerializer::SerializeToString(loaded) == text, "a second write of what was read is the same text");

    // A file can say anything: a value past a byte is Solid (255, not a wrap into another shape), an object with no keys is the defaults, and a path or a table longer
    // than any game wants is cut.
    std::string many = "[";
    for (int i = 0; i < 70000; ++i) many += (i == 0 ? "" : ",") + std::string(i == 0 ? "300" : "2");
    many += "]";
    std::string points = "[";
    for (int i = 0; i < 5000; ++i) points += (i == 0 ? "" : ",") + std::string("[0,0,0]");
    points += "]";
    const std::string hostile = std::string("{\"Entities\": [{\"Tag\": \"A\", \"Transform\": {}, \"TilemapCollider\": {\"Thickness\": 1.0, \"Shapes\": ") + many +
                                "}, \"OneWayPlatform\": {}, \"MovingPlatform\": {\"Waypoints\": " + points + ", \"PauseTicks\": 1e30}}]}";
    entt::registry odd;
    Log::Clear();
    const auto result = SceneSerializer::DeserializeFromString(odd, hostile);
    // The cut says so, once for each: a game that loses half its table is told how many entries there were and how many it kept.
    {
        int tableSaid = 0, pathSaid = 0;
        for (const Log::Entry& entry : Log::Snapshot()) {
            if (entry.level != Log::Level::Warning || entry.category != "ComponentCodec") continue;
            tableSaid += entry.message.find("shape table has 70000 entries; keeping the first 65536") != std::string::npos ? 1 : 0;
            pathSaid += entry.message.find("moving platform has 5000 waypoints; keeping the first 4096") != std::string::npos ? 1 : 0;
        }
        CHECK_MSG(tableSaid == 1 && pathSaid == 1, "the cut of a table and of a path is a warning that says the sizes: " + std::to_string(tableSaid) + ", " + std::to_string(pathSaid));
    }
    CHECK_MSG(result.ok, "a scene with an oversized table and path loads: " + result.message);
    for (auto e : odd.view<TilemapColliderComponent>()) {
        const auto& collider = odd.get<TilemapColliderComponent>(e);
        CHECK_MSG(collider.shapes.size() == TilemapComponent::kMaxCells, "the table is cut at the most cells a map has: " + std::to_string(collider.shapes.size()));
        CHECK_MSG(collider.shapes[0] == 255u && collider.shapes[1] == 2u, "a shape past a byte is 255 (Solid), and the rest are as written");
        CHECK_MSG(odd.get<OneWayPlatformComponent>(e).normal == glm::vec3(0.0f, 1.0f, 0.0f), "an empty one-way object has the default normal");
        CHECK_MSG(odd.get<MovingPlatformComponent>(e).waypoints.size() == 4096u, "a path is cut at 4096 waypoints");
        CHECK_MSG(odd.get<MovingPlatformComponent>(e).pauseTicks == 2147483647, "and a pause that does not fit saturates");
    }

    // A file that says nothing about a key gets the component's default for it (a hand-written scene, an older file): an EMPTY collider object is thickness 2, the default layer and mask and no
    // table, which is not what writing the keys of a default would have to agree with by luck.
    entt::registry sparse;
    CHECK(SceneSerializer::DeserializeFromString(sparse, "{\"Entities\": [{\"Tag\": \"Sparse\", \"Transform\": {}, \"TilemapCollider\": {}}]}").ok);
    size_t sparseSeen = 0;
    for (auto e : sparse.view<TilemapColliderComponent>()) {
        ++sparseSeen;
        const auto& collider = sparse.get<TilemapColliderComponent>(e);
        CHECK_MSG(collider.thickness == 2.0f && !collider.isTrigger && collider.layer == CollisionLayer::kDefault && collider.collidesWith == CollisionLayer::kAll && collider.shapes.empty(),
                  "an empty collider object is the defaults: thickness " + std::to_string(collider.thickness));
    }
    CHECK_EQ(sparseSeen, 1u);
}


// S10: what an audio source and an audio listener are, as scene data.

static const AudioRolloff kRolloffModels[] = {AudioRolloff::Inverse, AudioRolloff::Linear, AudioRolloff::Logarithmic, AudioRolloff::None};

static void testAudioSourceAndListenerNewFieldsRoundTrip() {
    entt::registry source;
    for (int i = 0; i < 4; ++i) {
        const auto entity = source.create();
        source.emplace<TagComponent>(entity, "Source" + std::to_string(i));
        source.emplace<TransformComponent>(entity);
        auto& audio = source.emplace<AudioSourceComponent>(entity);
        audio.spatialBlend = 0.25f + 0.125f * static_cast<float>(i);
        audio.rolloff = kRolloffModels[i];
        audio.rolloffFactor = 2.5f;
        audio.group = i == 3 ? std::string(R"(Odd "Name" \ Group)") : std::string("Music");
        audio.priority = static_cast<uint8_t>(200 + i);
        audio.lowPassAtMaxHz = 300.0f + static_cast<float>(i);   // HK18
    }
    const ListenerSpace spaces[] = {ListenerSpace::Spatial3D, ListenerSpace::PlaneXY, ListenerSpace::PlaneXZ};
    for (int i = 0; i < 3; ++i) {
        const auto entity = source.create();
        source.emplace<TagComponent>(entity, "Listener" + std::to_string(i));
        source.emplace<TransformComponent>(entity);
        auto& listener = source.emplace<AudioListenerComponent>(entity);
        listener.isPrimary = i != 1;
        listener.space = spaces[i];
    }

    const std::string text = SceneSerializer::SerializeToString(source);
    CHECK_MSG(text.find("\"Rolloff\": \"linear\"") != std::string::npos && text.find("\"Rolloff\": \"logarithmic\"") != std::string::npos &&
                  text.find("\"Rolloff\": \"none\"") != std::string::npos && text.find("\"Space\": \"xy\"") != std::string::npos &&
                  text.find("\"Space\": \"xz\"") != std::string::npos,
              "the enums are written as words");
    CHECK_MSG(text.find("\"Rolloff\": \"inverse\"") == std::string::npos && text.find("\"Space\": \"3d\"") == std::string::npos,
              "and the default of each is not written at all");

    entt::registry loaded;
    const SerializationResult result = SceneSerializer::DeserializeFromString(loaded, text);
    CHECK_MSG(result.ok, result.message);
    int sources = 0, listeners = 0;
    for (const auto entity : loaded.view<TagComponent>()) {
        const std::string& tag = loaded.get<TagComponent>(entity).tag;
        if (tag.rfind("Source", 0) == 0) {
            const int i = tag.back() - '0';
            const auto* audio = loaded.try_get<AudioSourceComponent>(entity);
            CHECK_MSG(audio != nullptr, tag + " lost its AudioSource");
            if (!audio) continue;
            ++sources;
            CHECK_NEAR(audio->spatialBlend, 0.25f + 0.125f * static_cast<float>(i));
            CHECK_MSG(audio->rolloff == kRolloffModels[i], tag + " keeps its rolloff model");
            CHECK_NEAR(audio->rolloffFactor, 2.5f);
            CHECK_MSG(audio->group == (i == 3 ? std::string(R"(Odd "Name" \ Group)") : std::string("Music")), tag + " keeps its group: " + audio->group);
            CHECK_EQ(static_cast<int>(audio->priority), 200 + i);
            CHECK_EQ(audio->lowPassAtMaxHz, 300.0f + static_cast<float>(i));
        } else if (tag.rfind("Listener", 0) == 0) {
            const int i = tag.back() - '0';
            const auto* listener = loaded.try_get<AudioListenerComponent>(entity);
            CHECK_MSG(listener != nullptr, tag + " lost its AudioListener");
            if (!listener) continue;
            ++listeners;
            CHECK_MSG(listener->space == spaces[i] && listener->isPrimary == (i != 1), tag + " keeps its space and its primary flag");
        }
    }
    CHECK_EQ(sources, 4);
    CHECK_EQ(listeners, 3);

    // A prefab carries them too (the same codec, through the prefab writer and the instantiate path).
    entt::registry world;
    const auto original = world.create();
    world.emplace<TagComponent>(original, "Speaker");
    world.emplace<TransformComponent>(original);
    auto& audio = world.emplace<AudioSourceComponent>(original);
    audio.spatialBlend = 0.5f;
    audio.rolloff = AudioRolloff::Logarithmic;
    audio.rolloffFactor = 3.0f;
    audio.group = "Ambient";
    audio.priority = 40;
    audio.lowPassAtMaxHz = 750.0f;
    world.emplace<AudioListenerComponent>(original).space = ListenerSpace::PlaneXZ;
    const std::string prefab = "test_audio_fields_tmp.prefab";
    CHECK(PrefabSerializer::SavePrefab(world, original, prefab).ok);
    SerializationResult loadResult;
    const auto clone = PrefabSerializer::InstantiatePrefab(world, prefab, &loadResult);
    std::remove(prefab.c_str());
    CHECK_MSG(loadResult.ok && clone != entt::null, loadResult.message);
    if (clone != entt::null) {
        const auto* a = world.try_get<AudioSourceComponent>(clone);
        CHECK_MSG(a != nullptr && a->spatialBlend == 0.5f && a->rolloff == AudioRolloff::Logarithmic && a->rolloffFactor == 3.0f && a->group == "Ambient" && a->priority == 40 && a->lowPassAtMaxHz == 750.0f,
                  "a prefab instance keeps the new source fields");
        const auto* l = world.try_get<AudioListenerComponent>(clone);
        CHECK_MSG(l != nullptr && l->space == ListenerSpace::PlaneXZ, "and the listener's space");
    }
}

// S27: the Cue key. Written only when set, so a source with none is the text it always was; read back whole, through a scene, a prefab and
// a duplicate; and what a cue source remembers while it plays (the clip it chose, the multipliers, the count) is not written.
static void testAudioSourceCueRoundTripsAndIsWrittenOnlyWhenSet() {
    entt::registry source;
    for (int i = 0; i < 3; ++i) {
        const auto entity = source.create();
        source.emplace<TagComponent>(entity, "Source" + std::to_string(i));
        source.emplace<TransformComponent>(entity);
        auto& audio = source.emplace<AudioSourceComponent>(entity);
        if (i == 1) audio.cue = "assets/audio/step.cue";
        if (i == 2) audio.cue = R"(odd "name" \ cue.cue)";
    }
    const std::string text = SceneSerializer::SerializeToString(source);
    size_t cues = 0;
    for (size_t at = text.find("\"Cue\""); at != std::string::npos; at = text.find("\"Cue\"", at + 1)) ++cues;
    CHECK_MSG(cues == 2, "a Cue key for each source that has one, and none for the one that does not: " + std::to_string(cues));
    CHECK_MSG(text.find("\"Cue\": \"assets/audio/step.cue\"") != std::string::npos, "written as a plain path");

    entt::registry loaded;
    const SerializationResult result = SceneSerializer::DeserializeFromString(loaded, text);
    CHECK_MSG(result.ok, result.message);
    int seen = 0;
    for (const auto entity : loaded.view<TagComponent>()) {
        const std::string& tag = loaded.get<TagComponent>(entity).tag;
        const auto* audio = loaded.try_get<AudioSourceComponent>(entity);
        CHECK_MSG(audio != nullptr, tag + " lost its AudioSource");
        if (!audio) continue;
        ++seen;
        const std::string expected = tag == "Source1" ? "assets/audio/step.cue" : tag == "Source2" ? R"(odd "name" \ cue.cue)" : "";
        CHECK_MSG(audio->cue == expected, tag + " keeps its cue: " + audio->cue);
    }
    CHECK_EQ(seen, 3);

    // A source with the key's runtime state set and no cue is the same text as one with none of it.
    entt::registry a, b;
    for (entt::registry* registry : {&a, &b}) {
        const auto entity = registry->create();
        registry->emplace<TagComponent>(entity, "S");
        registry->emplace<TransformComponent>(entity);
        registry->emplace<AudioSourceComponent>(entity);
    }
    for (const auto entity : b.view<AudioSourceComponent>()) {
        auto& audio = b.get<AudioSourceComponent>(entity);
        audio.cueClip = "x.wav";
        audio.cueResolved = "x.cue";
        audio.finishedCue = "x.cue";
        audio.cueVolume = 0.5f;
        audio.cuePitch = 1.5f;
        audio.cueStarts = 9;
    }
    CHECK_MSG(SceneSerializer::SerializeToString(a) == SceneSerializer::SerializeToString(b), "what a cue source remembers is never written");
    CHECK_MSG(SceneSerializer::SerializeToString(a).find("Cue") == std::string::npos, "and a source with no cue has no mention of one");

    // A prefab carries it (the same codec through the prefab writer and the instantiate path).
    entt::registry world;
    const auto original = world.create();
    world.emplace<TagComponent>(original, "Speaker");
    world.emplace<TransformComponent>(original);
    world.emplace<AudioSourceComponent>(original).cue = "assets/audio/step.cue";
    const std::string prefab = "test_audio_cue_tmp.prefab";
    CHECK(PrefabSerializer::SavePrefab(world, original, prefab).ok);
    SerializationResult loadResult;
    const auto clone = PrefabSerializer::InstantiatePrefab(world, prefab, &loadResult);
    std::remove(prefab.c_str());
    CHECK_MSG(loadResult.ok && clone != entt::null, loadResult.message);
    if (clone != entt::null) {
        const auto* audio = world.try_get<AudioSourceComponent>(clone);
        CHECK_MSG(audio != nullptr && audio->cue == "assets/audio/step.cue", "a prefab instance keeps the cue");
    }
}

static void testOldSceneWithoutNewKeysLoadsWithDefaults() {
    // A scene as it was written before S10: the audio blocks hold only the keys they always did.
    const std::string text = R"({"Version": 2, "Entities": [
        {"Tag": "Speaker", "AudioSource": {"Clip": "assets/audio/ambient.wav", "Volume": 0.3, "Pitch": 1.5, "Playing": false, "Loop": false,
                                           "ReferenceDistance": 2.0, "MaxDistance": 50.0}},
        {"Tag": "Ears", "AudioListener": {"IsPrimary": false}}]})";
    entt::registry registry;
    const SerializationResult result = SceneSerializer::DeserializeFromString(registry, text);
    CHECK_MSG(result.ok, result.message);
    int seen = 0;
    for (const auto entity : registry.view<AudioSourceComponent>()) {
        const auto& audio = registry.get<AudioSourceComponent>(entity);
        ++seen;
        CHECK_MSG(audio.spatialBlend == 1.0f && audio.rolloff == AudioRolloff::Inverse && audio.rolloffFactor == 1.0f && audio.group == "Sfx" && audio.priority == 128,
                  "a source without the new keys is fully positional, inverse, factor 1, in Sfx, at priority 128");
        CHECK_MSG(audio.volume == 0.3f && !audio.isPlaying && !audio.loop && audio.maxDistance == 50.0f, "and keeps what it had");
        CHECK_MSG(audio.lowPassAtMaxHz == 0.0f, "and is not muffled");
    }
    for (const auto entity : registry.view<AudioListenerComponent>()) {
        ++seen;
        CHECK_MSG(registry.get<AudioListenerComponent>(entity).space == ListenerSpace::Spatial3D && !registry.get<AudioListenerComponent>(entity).isPrimary,
                  "a listener without a Space hears in 3D");
    }
    CHECK_EQ(seen, 2);

    // Written again it is the text it was: not one of the new keys appears for a default.
    const std::string again = SceneSerializer::SerializeToString(registry);
    for (const char* key : {"SpatialBlend", "\"Rolloff\"", "RolloffFactor", "\"Group\"", "\"Priority\"", "\"Space\"", "LowPassAtMaxHz"}) {
        CHECK_MSG(again.find(key) == std::string::npos, std::string("a default is not written: ") + key);
    }
}

static void testAHandEditedAudioBlockLoadsClampedOrDefaulted() {
    const std::string text = R"({"Version": 2, "Entities": [
        {"Tag": "A", "AudioSource": {"Rolloff": "steep", "Priority": 300, "Group": 7, "SpatialBlend": "loud"}},
        {"Tag": "B", "AudioSource": {"Rolloff": 2, "Priority": -4, "Group": "Ui"}},
        {"Tag": "C", "AudioListener": {"IsPrimary": true, "Space": "diagonal"}}]})";
    entt::registry registry;
    CHECK(SceneSerializer::DeserializeFromString(registry, text).ok);
    int seen = 0;
    for (const auto entity : registry.view<TagComponent>()) {
        const std::string& tag = registry.get<TagComponent>(entity).tag;
        if (tag == "A") {
            const auto& audio = registry.get<AudioSourceComponent>(entity);
            ++seen;
            CHECK_MSG(audio.rolloff == AudioRolloff::Inverse && audio.priority == 255 && audio.group == "Sfx" && audio.spatialBlend == 1.0f,
                      "an unknown rolloff word is inverse, a priority past 255 is 255, a group that is not a string is Sfx, a blend that is not a number is 1");
        } else if (tag == "B") {
            const auto& audio = registry.get<AudioSourceComponent>(entity);
            ++seen;
            CHECK_MSG(audio.rolloff == AudioRolloff::Inverse && audio.priority == 0 && audio.group == "Ui", "a rolloff that is a number is inverse, a negative priority is 0");
        } else if (tag == "C") {
            ++seen;
            CHECK_MSG(registry.get<AudioListenerComponent>(entity).space == ListenerSpace::Spatial3D, "an unknown space word is 3D");
        }
    }
    CHECK_EQ(seen, 3);
}

static void testRuntimeAudioStateIsNotSerialised() {
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Speaker");
    registry.emplace<TransformComponent>(entity);
    auto& audio = registry.emplace<AudioSourceComponent>(entity);
    audio.finishedFile = "assets/audio/finished_clip_name.wav";
    audio.retryAfter = 0.2f;
    audio.voice = 7;
    audio.failedToLoad = true;
    audio.lowPassDriven = true;

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("owPassDriven") == std::string::npos, "lowPassDriven is runtime state too");
    CHECK_MSG(text.find("finished_clip_name") == std::string::npos && text.find("inishedFile") == std::string::npos && text.find("etryAfter") == std::string::npos &&
                  text.find("\"Voice\"") == std::string::npos && text.find("ailedToLoad") == std::string::npos,
              "finishedFile, retryAfter, voice and failedToLoad are runtime state and are never written");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    int seen = 0;
    for (const auto e : loaded.view<AudioSourceComponent>()) {
        const auto& a = loaded.get<AudioSourceComponent>(e);
        ++seen;
        CHECK_MSG(a.finishedFile.empty() && a.retryAfter == 0.0f && a.voice == 0xFFFFFFFFu && !a.failedToLoad && !a.lowPassDriven, "and a loaded source starts with none of it");
    }
    CHECK_EQ(seen, 1);
}

// S14: the settings menu a person looks at on the laptops (docs/planning/2026-12-13-s14-local-handoff.md) is a scene file nothing else reads, so this is what keeps it from rotting:
// it loads, it holds each widget by the NAME the sample plugin's SettingsMenuScript finds it by (a renamed Tag would leave the script finding nothing and the menu still drawing), a radio group
// with exactly one member chosen, a skinned button with all five pictures and a disabled skinned one, and it is the same menu after a save and a load. Run from the repository root, as
// every suite is.
static void testTheFixtureSettingsMenuLoadsWithEveryWidgetItsScriptAndTheHandoffNameAndSurvivesASaveAndALoad() {
    const std::string path = "tests/fixtures/ui/ui_widgets.scene";
    entt::registry registry;
    const auto result = SceneSerializer::Deserialize(registry, path);
    CHECK_MSG(result.ok, "the fixture menu loads: " + path + " " + result.message);
    if (!result.ok) return;

    const auto named = [&](const std::string& tag) {
        for (auto [entity, tagged] : registry.view<TagComponent>().each()) {
            if (tagged.tag == tag) return entity;
        }
        return entt::entity{entt::null};
    };
    const auto volume = named("MusicVolume");
    const auto muted = named("Muted");
    const auto scale = named("MenuScale");
    CHECK_MSG(volume != entt::null && registry.all_of<UISliderComponent>(volume), "MusicVolume is a slider, by the name the script finds it by");
    CHECK_MSG(muted != entt::null && registry.all_of<UIToggleComponent>(muted), "Muted is a toggle");
    CHECK_MSG(scale != entt::null && registry.all_of<UISliderComponent>(scale), "MenuScale is a slider");
    if (volume == entt::null || muted == entt::null || scale == entt::null) return;
    CHECK_NEAR(registry.get<UISliderComponent>(volume).value, 0.6f);
    CHECK_NEAR(registry.get<UISliderComponent>(scale).minValue, 0.75f);
    CHECK_NEAR(registry.get<UISliderComponent>(scale).maxValue, 1.5f);
    CHECK_MSG(!registry.get<UIToggleComponent>(muted).checked, "it starts unmuted");

    int radios = 0;
    int chosen = 0;
    for (auto [entity, toggle] : registry.view<UIToggleComponent>().each()) {
        if (toggle.group > 0) {
            ++radios;
            if (toggle.checked) ++chosen;
        }
    }
    CHECK_MSG(radios == 3 && chosen == 1, "three radio toggles, exactly one chosen");

    int skinned = 0;
    int disabled = 0;
    for (auto [entity, button] : registry.view<UIButtonComponent>().each()) {
        if (!button.skin.any()) continue;
        ++skinned;
        if (!button.enabled) ++disabled;
        CHECK_MSG(!button.skin.normal.empty() && !button.skin.hover.empty() && !button.skin.pressed.empty() && !button.skin.disabled.empty() && !button.skin.focused.empty(),
                  "a skinned button names all five pictures");
        CHECK_MSG(button.skin.border.left == 8.0f && button.skin.textureSize.x == 32.0f, "and the nine-slice the pictures are cut for");
    }
    CHECK_MSG(skinned == 2 && disabled == 1, "two skinned buttons, one of them disabled");

    bool scripted = false;
    for (auto [entity, script] : registry.view<ScriptComponent>().each()) {
        if (script.scriptName == "SettingsMenuScript" && script.isEnabled) scripted = true;
    }
    CHECK_MSG(scripted, "an enabled SettingsMenuScript is on an entity of the menu");

    // A save and a load keep every widget: the text of the second save is the first's.
    const std::string once = SceneSerializer::SerializeToString(registry);
    entt::registry again;
    CHECK(SceneSerializer::DeserializeFromString(again, once).ok);
    CHECK_MSG(SceneSerializer::SerializeToString(again) == once, "the menu is the same after a save and a load");
}

// --- S15: the sorting layer, y-sort and the world nine-slice -------------------

static entt::entity addNamed(entt::registry& registry, const std::string& name) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, name);
    registry.emplace<TransformComponent>(entity);
    return entity;
}

static entt::entity findNamed(entt::registry& registry, const std::string& name) {
    for (const entt::entity e : registry.view<TagComponent>()) {
        if (registry.get<TagComponent>(e).tag == name) return e;
    }
    return entt::null;
}

static void testSortLayerAndYSortSurviveASaveAndALoad() {
    entt::registry registry;
    const entt::entity e = addNamed(registry, "Actor");
    auto& renderable = registry.emplace<RenderableComponent>(e);
    renderable.sortKey = 7;
    renderable.sortLayer = -3;
    renderable.ySort = true;
    renderable.ySortOffset = -0.5f;

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("\"SortLayer\": -3") != std::string::npos, "the layer is written: " + text);
    CHECK_MSG(text.find("\"YSort\": true") != std::string::npos, "the flag is written");
    CHECK_MSG(text.find("\"YSortOffset\": -0.5") != std::string::npos, "the offset is written");

    entt::registry loaded;
    const SerializationResult result = SceneSerializer::DeserializeFromString(loaded, text);
    CHECK_MSG(result.ok, "the scene loads: " + result.message);
    const entt::entity again = findNamed(loaded, "Actor");
    const auto* back = again == entt::null ? nullptr : loaded.try_get<RenderableComponent>(again);
    CHECK(back != nullptr);
    if (!back) return;
    CHECK_EQ(back->sortKey, 7);
    CHECK_EQ(back->sortLayer, -3);
    CHECK_MSG(back->ySort, "the flag survives");
    CHECK_NEAR(back->ySortOffset, -0.5f);

    // The layer is an integer and is read as one: a float read would round a layer past 2^24.
    renderable.sortLayer = 16777217;
    entt::registry big;
    CHECK(SceneSerializer::DeserializeFromString(big, SceneSerializer::SerializeToString(registry)).ok);
    const entt::entity bigE = findNamed(big, "Actor");
    CHECK_MSG(bigE != entt::null && big.get<RenderableComponent>(bigE).sortLayer == 16777217,
              "a layer past 2^24 is not rounded");
}

static void testADefaultRenderableWritesNoNewKeys() {
    entt::registry registry;
    registry.emplace<RenderableComponent>(addNamed(registry, "Plain"));
    const std::string text = SceneSerializer::SerializeToString(registry);

    CHECK_MSG(text.find("SortLayer") == std::string::npos && text.find("YSort") == std::string::npos,
              "no new key for a renderable that sets none: " + text);
    CHECK_MSG(text.find("\"Renderable\": { \"Visible\": true, \"CastsShadow\": true, \"SortKey\": 0 },") != std::string::npos,
              "the Renderable line is byte for byte what it was");

    // Each key alone, so a writer that tied them together fails.
    entt::registry layerOnly;
    layerOnly.emplace<RenderableComponent>(addNamed(layerOnly, "A")).sortLayer = 2;
    const std::string a = SceneSerializer::SerializeToString(layerOnly);
    CHECK_MSG(a.find("\"SortLayer\": 2") != std::string::npos && a.find("YSort") == std::string::npos, "the layer alone");

    entt::registry flagOnly;
    flagOnly.emplace<RenderableComponent>(addNamed(flagOnly, "B")).ySort = true;
    const std::string b = SceneSerializer::SerializeToString(flagOnly);
    CHECK_MSG(b.find("\"YSort\": true") != std::string::npos && b.find("YSortOffset") == std::string::npos &&
              b.find("SortLayer") == std::string::npos, "the flag alone");

    entt::registry offsetOnly;
    offsetOnly.emplace<RenderableComponent>(addNamed(offsetOnly, "C")).ySortOffset = 1.25f;
    const std::string c = SceneSerializer::SerializeToString(offsetOnly);
    CHECK_MSG(c.find("\"YSortOffset\": 1.25") != std::string::npos && c.find("\"YSort\"") == std::string::npos,
              "the offset alone");
}

static void testAHandEditedRenderableLoadsClampedOrDefaulted() {
    const auto load = [](const std::string& renderableText) {
        entt::registry registry;
        const std::string text = std::string("{\"Entities\": [{\"Tag\": \"R\", \"Transform\": {}, \"Renderable\": ") +
                                 renderableText + ", \"HasRenderable\": true}]}";
        const SerializationResult result = SceneSerializer::DeserializeFromString(registry, text);
        RenderableComponent out;
        CHECK_MSG(result.ok, "a hostile renderable still loads: " + result.message);
        for (const entt::entity e : registry.view<RenderableComponent>()) out = registry.get<RenderableComponent>(e);
        return out;
    };

    const RenderableComponent a = load("{\"SortLayer\": \"front\", \"YSort\": 1, \"YSortOffset\": \"low\"}");
    CHECK_EQ(a.sortLayer, 0);
    CHECK_MSG(!a.ySort, "a number is not a bool");
    CHECK_NEAR(a.ySortOffset, 0.0f);

    const RenderableComponent b = load("{\"SortLayer\": 1e30, \"YSort\": true}");
    CHECK_MSG(b.sortLayer == std::numeric_limits<int32_t>::max(), "a layer past an int saturates, as every integer of the file does");
    CHECK(b.ySort);

    const RenderableComponent c = load("{\"SortLayer\": -1e30, \"YSortOffset\": 1e999}");
    CHECK_MSG(c.sortLayer == std::numeric_limits<int32_t>::min(), "and so does the other end");
    CHECK_MSG(std::isfinite(c.ySortOffset), "an offset that is not finite reads as a number a comparison can use");

    const RenderableComponent d = load("{\"Visible\": true}");
    CHECK_MSG(d.sortLayer == 0 && !d.ySort && d.ySortOffset == 0.0f, "a scene written before these existed loads as the defaults");
}

static void testANineSliceSurvivesASaveAndALoad() {
    entt::registry registry;
    const entt::entity e = addNamed(registry, "Panel");
    registry.emplace<RenderableComponent>(e);
    auto& slice = registry.emplace<NineSliceComponent>(e);
    slice.size = glm::vec2(3.25f, 1.5f);
    slice.border = NineSliceComponent::Border{4.0f, 5.0f, 6.0f, 7.0f};
    slice.pixelsPerUnit = 32.0f;
    slice.pivot = glm::vec2(0.0f, 1.0f);
    slice.bakedHash = 99;       // scratch: never written
    slice.meshID = 12;

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("\"NineSlice\"") != std::string::npos, "the member is written: " + text);
    CHECK_MSG(text.find("bakedHash") == std::string::npos && text.find("MeshID") == std::string::npos,
              "no scratch is written");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    const entt::entity again = findNamed(loaded, "Panel");
    const auto* back = again == entt::null ? nullptr : loaded.try_get<NineSliceComponent>(again);
    CHECK(back != nullptr);
    if (!back) return;
    CHECK_NEAR(back->size.x, 3.25f);
    CHECK_NEAR(back->size.y, 1.5f);
    CHECK_NEAR(back->border.left, 4.0f);
    CHECK_NEAR(back->border.top, 5.0f);
    CHECK_NEAR(back->border.right, 6.0f);
    CHECK_NEAR(back->border.bottom, 7.0f);
    CHECK_NEAR(back->pixelsPerUnit, 32.0f);
    CHECK_NEAR(back->pivot.x, 0.0f);
    CHECK_NEAR(back->pivot.y, 1.0f);
    CHECK_MSG(back->bakedHash == 0 && back->meshID == NineSliceComponent::kNoMesh, "a loaded one has never been baked");

    // An entity with no nine-slice writes no member.
    entt::registry none;
    none.emplace<RenderableComponent>(addNamed(none, "Plain"));
    CHECK_MSG(SceneSerializer::SerializeToString(none).find("NineSlice") == std::string::npos, "no component, no member");
}

static void testAHandEditedNineSliceLoadsWithDefaults() {
    const auto load = [](const std::string& member) {
        entt::registry registry;
        const std::string text = std::string("{\"Entities\": [{\"Tag\": \"N\", \"Transform\": {}, \"NineSlice\": ") + member +
                                 ", \"HasRenderable\": false}]}";
        NineSliceComponent out;
        const SerializationResult result = SceneSerializer::DeserializeFromString(registry, text);
        CHECK_MSG(result.ok, "a hostile nine-slice still loads: " + result.message);
        for (const entt::entity e : registry.view<NineSliceComponent>()) out = registry.get<NineSliceComponent>(e);
        return out;
    };

    const NineSliceComponent empty = load("{}");
    const NineSliceComponent defaults;
    CHECK_MSG(empty.size == defaults.size && empty.border == defaults.border && empty.pixelsPerUnit == defaults.pixelsPerUnit &&
              empty.pivot == defaults.pivot, "an empty object is the component's defaults");

    const NineSliceComponent odd = load("{\"Size\": \"big\", \"Border\": [1, 2], \"PixelsPerUnit\": -4, \"Pivot\": [0.5]}");
    CHECK_MSG(odd.size == defaults.size, "a size that is not a pair of numbers is the default");
    CHECK_MSG(odd.border == defaults.border, "a border that is not four numbers is none");
    CHECK_MSG(odd.pixelsPerUnit == defaults.pixelsPerUnit, "a pixels-per-unit that is not positive is the default");
    CHECK_MSG(odd.pivot == defaults.pivot, "a pivot of one number is the default");

    const NineSliceComponent huge = load("{\"Size\": [1e30, -2], \"Border\": [-5, 3, 1e30, 0]}");
    CHECK_MSG(std::isfinite(huge.size.x) && std::isfinite(huge.border.right), "huge values stay finite");
    CHECK_MSG(huge.border.left == 0.0f, "a negative border is none");
}

// S16: the 2D camera rig's authored fields are scene data and its runtime half is not; a scene with no rig writes neither key.
static void testACameraRigSurvivesASaveAndALoadAndASceneWithNoneWritesNoKey() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity hero = addNamed(registry, "Hero");
    EntityIds::Assign(registry, hero);
    const entt::entity camera = addNamed(registry, "Camera");
    EntityIds::Assign(registry, camera);
    registry.emplace<CameraComponent>(camera);
    auto& rig = registry.emplace<CameraFollowComponent>(camera);
    rig.target.id = EntityIds::Of(registry, hero);
    rig.model = CameraFollowComponent::Model::Lag;
    rig.smoothTime = 0.6f;
    rig.deadZone = glm::vec2(1.5f, 0.5f);
    rig.useBounds = true;
    rig.boundsMin = glm::vec2(-20.0f, -10.0f);
    rig.boundsMax = glm::vec2(80.0f, 30.0f);
    rig.fit = CameraFollowComponent::Fit::Integer;
    rig.pixelSnap = true;
    rig.initialised = true;     // runtime: never written
    rig.position = glm::vec2(7.0f, 7.0f);
    rig.trauma = 0.5f;
    const entt::entity layer = addNamed(registry, "Hills");
    EntityIds::Assign(registry, layer);
    registry.emplace<ParallaxComponent>(layer).factor = glm::vec2(0.25f, 0.5f);

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("\"CameraFollow\"") != std::string::npos && text.find("\"Parallax\"") != std::string::npos, "both members are written: " + text);
    CHECK_MSG(text.find("Trauma\"") == std::string::npos && text.find("\"Position\": [7") == std::string::npos, "no runtime state is written");

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    const entt::entity again = findNamed(loaded, "Camera");
    const auto* back = again == entt::null ? nullptr : loaded.try_get<CameraFollowComponent>(again);
    CHECK(back != nullptr);
    if (back == nullptr) return;
    CHECK(back->model == CameraFollowComponent::Model::Lag);
    CHECK_NEAR(back->smoothTime, 0.6f);
    CHECK_NEAR(back->deadZone.x, 1.5f);
    CHECK(back->useBounds && back->pixelSnap && back->fit == CameraFollowComponent::Fit::Integer);
    CHECK_NEAR(back->boundsMax.y, 30.0f);
    CHECK_MSG(back->target.Resolve(loaded) == findNamed(loaded, "Hero"), "the target names the same entity after a load");
    CHECK_MSG(!back->initialised && back->trauma == 0.0f && back->position == glm::vec2(0.0f), "a loaded rig starts from nothing");
    const entt::entity hills = findNamed(loaded, "Hills");
    CHECK(hills != entt::null && loaded.try_get<ParallaxComponent>(hills) != nullptr);

    // A scene with no rig has neither key.
    entt::registry none;
    none.emplace<CameraComponent>(addNamed(none, "Plain"));
    const std::string plain = SceneSerializer::SerializeToString(none);
    CHECK_MSG(plain.find("CameraFollow") == std::string::npos && plain.find("Parallax") == std::string::npos, "no component, no member");

    // A hostile member loads as defaults and the scene loads.
    entt::registry hostile;
    const std::string odd = "{\"Entities\": [{\"Tag\": \"C\", \"Transform\": {}, \"CameraFollow\": {\"SmoothTime\": -3, \"ShakeFrequency\": 0, "
                            "\"DesignSize\": [0, 0], \"Model\": \"warp\"}, \"Parallax\": \"far\", \"HasRenderable\": false}]}";
    CHECK(SceneSerializer::DeserializeFromString(hostile, odd).ok);
    for (const entt::entity e : hostile.view<CameraFollowComponent>()) {
        const CameraFollowComponent defaults;
        const auto& r = hostile.get<CameraFollowComponent>(e);
        CHECK(r.smoothTime == defaults.smoothTime && r.shakeFrequency == defaults.shakeFrequency && r.designSize == defaults.designSize);
        CHECK(r.model == defaults.model);
    }
    CHECK_EQ(hostile.view<ParallaxComponent>().size(), size_t(1));
}


// ---- X6: the emitter's new keys ------------------------------------------------------------------------------------------------------------

// The block `ComponentCodec::Write` writes for an entity's emitter: from its opening line to its closing one.
static std::string emitterBlockOf(entt::registry& registry, entt::entity entity) {
    std::ostringstream out;
    ComponentCodec::Write(registry, entity, out, "    ", nullptr);
    const std::string text = out.str();
    const size_t begin = text.find("    \"ParticleEmitter\": {");
    const size_t end = text.find("    },\n", begin);
    return begin == std::string::npos || end == std::string::npos ? std::string() : text.substr(begin, end + 7 - begin);
}

static void testAnEmitterThatUsesNoX6KeyIsSavedAsItAlwaysWas() {
    // The literals are what the writer of the Wave 2 tip (58e2008) wrote for these two emitters, made by a scratch program linked against
    // that tree's library (/home/user/w3-evidence/X6/base-emitter-bytes.txt), not by this code.
    entt::registry registry;
    const auto plain = registry.create();
    registry.emplace<ParticleEmitterComponent>(plain);
    CHECK_MSG(emitterBlockOf(registry, plain) ==
                  "    \"ParticleEmitter\": {\n"
                  "      \"MaxParticles\": 100,\n"
                  "      \"EmitRate\": 10,\n"
                  "      \"ParticleLifetime\": 2,\n"
                  "      \"StartColor\": [1, 0.6, 0.1, 1],\n"
                  "      \"EndColor\": [1, 0, 0, 0],\n"
                  "      \"VelocityRange\": [0.5, 2, 0.5],\n"
                  "      \"ParticleSize\": 0.08\n"
                  "    },\n",
              "a default emitter writes the bytes it wrote before X6");

    const auto authored = registry.create();
    auto& emitter = registry.emplace<ParticleEmitterComponent>(authored);
    emitter.maxParticles = 321; emitter.emitRate = 33.5f; emitter.particleLifetime = 1.25f;
    emitter.startColor = glm::vec4(0.25f, 0.5f, 0.75f, 1.0f); emitter.endColor = glm::vec4(0.0f, 0.125f, 0.5f, 0.25f);
    emitter.velocityRange = glm::vec3(1.5f, 2.5f, 3.5f); emitter.particleSize = 0.2f;
    CHECK_MSG(emitterBlockOf(registry, authored) ==
                  "    \"ParticleEmitter\": {\n"
                  "      \"MaxParticles\": 321,\n"
                  "      \"EmitRate\": 33.5,\n"
                  "      \"ParticleLifetime\": 1.25,\n"
                  "      \"StartColor\": [0.25, 0.5, 0.75, 1],\n"
                  "      \"EndColor\": [0, 0.125, 0.5, 0.25],\n"
                  "      \"VelocityRange\": [1.5, 2.5, 3.5],\n"
                  "      \"ParticleSize\": 0.2\n"
                  "    },\n",
              "an emitter authored with the old fields only writes the bytes it wrote before X6");

    // Runtime state is not a key: a playing, bursting emitter with a live pool writes the same bytes.
    emitter.playState = EmitterPlayState::Playing;
    emitter.systemTime = 1.5f;
    emitter.pendingBurst = 7;
    emitter.spawnCount = 99;
    emitter.particles.resize(10);
    CHECK_MSG(emitterBlockOf(registry, authored).find("Play") == std::string::npos &&
                  emitterBlockOf(registry, authored).find("SystemTime") == std::string::npos &&
                  emitterBlockOf(registry, authored).find("Pending") == std::string::npos,
              "play state is runtime: it is not written");
    CHECK_MSG(emitterBlockOf(registry, authored).find("\"ParticleSize\": 0.2\n    },\n") != std::string::npos,
              "and the block still ends where it did");
}

static void testEveryX6KeyIsWrittenAloneAndOnlyWhenItDiffers() {
    struct Case {
        const char* key;
        void (*set)(ParticleEmitterComponent&);
    };
    const Case cases[] = {
        {"\"Seed\": 5", [](ParticleEmitterComponent& e) { e.seed = 5u; }},
        {"\"Shape\": \"sphere\"", [](ParticleEmitterComponent& e) { e.shape = EmitterShape::Sphere; }},
        {"\"ShapeSize\": [1, 2, 3]", [](ParticleEmitterComponent& e) { e.shapeSize = glm::vec3(1.0f, 2.0f, 3.0f); }},
        {"\"ShapeShell\": true", [](ParticleEmitterComponent& e) { e.shapeShell = true; }},
        {"\"ConeAngle\": 40", [](ParticleEmitterComponent& e) { e.coneAngle = 40.0f; }},
        {"\"Direction\": \"outward\"", [](ParticleEmitterComponent& e) { e.direction = EmitterDirection::Outward; }},
        {"\"DirectionAxis\": [0, 0, 1]", [](ParticleEmitterComponent& e) { e.directionAxis = glm::vec3(0.0f, 0.0f, 1.0f); }},
        {"\"SpeedMin\": 0.25", [](ParticleEmitterComponent& e) { e.speedMin = 0.25f; }},
        {"\"SpeedMax\": 9", [](ParticleEmitterComponent& e) { e.speedMax = 9.0f; }},
        {"\"Duration\": 2.5", [](ParticleEmitterComponent& e) { e.duration = 2.5f; }},
        {"\"Loop\": false", [](ParticleEmitterComponent& e) { e.loop = false; }},
        {"\"Prewarm\": true", [](ParticleEmitterComponent& e) { e.prewarm = true; }},
        {"\"PlayOnAwake\": false", [](ParticleEmitterComponent& e) { e.playOnAwake = false; }},
        {"\"Bursts\": [{\"Time\": 1, \"Count\": 10, \"Cycles\": 2, \"Interval\": 0.5}]",
         [](ParticleEmitterComponent& e) { e.bursts.push_back(EmitterBurst{1.0f, 10u, 2u, 0.5f}); }},
    };
    const char* const allKeys[] = {"\"Seed\"", "\"Shape\"", "\"ShapeSize\"", "\"ShapeShell\"", "\"ConeAngle\"", "\"Direction\"", "\"DirectionAxis\"",
                                   "\"SpeedMin\"", "\"SpeedMax\"", "\"Duration\"", "\"Loop\"", "\"Prewarm\"", "\"PlayOnAwake\"", "\"Bursts\""};
    for (const Case& c : cases) {
        entt::registry registry;
        const auto entity = registry.create();
        c.set(registry.emplace<ParticleEmitterComponent>(entity));
        const std::string block = emitterBlockOf(registry, entity);
        CHECK_MSG(block.find(c.key) != std::string::npos, std::string("written when it differs: ") + c.key);
        int keysSeen = 0;
        for (const char* key : allKeys) keysSeen += block.find(key) != std::string::npos ? 1 : 0;
        CHECK_MSG(keysSeen == 1, std::string("and no other new key beside it: ") + c.key);
        CHECK_MSG(block.find(",\n    },") == std::string::npos && block.find("\n\n") == std::string::npos &&
                      block.rfind("\n    },\n") == block.size() - 8,
                  std::string("with no stray comma or blank line: ") + c.key);

        // And it reads back into that one field, the rest at their defaults.
        entt::registry loaded;
        const auto into = loaded.create();
        Json::Value node;
        std::string error;
        CHECK_MSG(Json::Parse("{" + block.substr(0, block.size() - 2) + "}", node, error), "the block parses: " + error);
        ComponentCodec::Read(loaded, into, node);
        entt::registry expected;
        const auto other = expected.create();
        c.set(expected.emplace<ParticleEmitterComponent>(other));
        const auto& a = loaded.get<ParticleEmitterComponent>(into);
        const auto& b = expected.get<ParticleEmitterComponent>(other);
        CHECK_MSG(a.seed == b.seed && a.shape == b.shape && a.shapeSize == b.shapeSize && a.shapeShell == b.shapeShell &&
                      a.coneAngle == b.coneAngle && a.direction == b.direction && a.directionAxis == b.directionAxis && a.speedMin == b.speedMin &&
                      a.speedMax == b.speedMax && a.duration == b.duration && a.loop == b.loop && a.prewarm == b.prewarm &&
                      a.playOnAwake == b.playOnAwake && a.bursts == b.bursts,
                  std::string("reads back: ") + c.key);
    }
}

// What a particle looks like (HK14): written only when it differs, one key at a time, and read back into that one field.
static void testEveryParticleLookKeyIsWrittenAloneAndOnlyWhenItDiffers() {
    struct Case {
        const char* key;
        void (*set)(ParticleEmitterComponent&);
    };
    const Case cases[] = {
        {"\"TexturePath\": \"a/spark.png\"", [](ParticleEmitterComponent& e) { e.texturePath = "a/spark.png"; }},
        {"\"AtlasColumns\": 4", [](ParticleEmitterComponent& e) { e.atlasColumns = 4; }},
        {"\"AtlasRows\": 2", [](ParticleEmitterComponent& e) { e.atlasRows = 2; }},
        {"\"FrameOverLife\": true", [](ParticleEmitterComponent& e) { e.frameOverLife = true; }},
        {"\"Blend\": \"Additive\"", [](ParticleEmitterComponent& e) { e.blend = MaterialComponent::BlendMode::Additive; }},
        {"\"Blend\": \"Premultiplied\"", [](ParticleEmitterComponent& e) { e.blend = MaterialComponent::BlendMode::Premultiplied; }},
        {"\"Unlit\": true", [](ParticleEmitterComponent& e) { e.unlit = true; }},
    };
    const char* const allKeys[] = {"\"TexturePath\"", "\"AtlasColumns\"", "\"AtlasRows\"", "\"FrameOverLife\"", "\"Blend\"", "\"Unlit\""};
    for (const Case& c : cases) {
        entt::registry registry;
        const auto entity = registry.create();
        c.set(registry.emplace<ParticleEmitterComponent>(entity));
        const std::string block = emitterBlockOf(registry, entity);
        CHECK_MSG(block.find(c.key) != std::string::npos, std::string("written when it differs: ") + c.key);
        int keysSeen = 0;
        for (const char* key : allKeys) keysSeen += block.find(key) != std::string::npos ? 1 : 0;
        CHECK_MSG(keysSeen == 1, std::string("and no other look key beside it: ") + c.key);
        CHECK_MSG(block.find(",\n    },") == std::string::npos && block.find("\n\n") == std::string::npos &&
                      block.rfind("\n    },\n") == block.size() - 8,
                  std::string("with no stray comma or blank line: ") + c.key);

        entt::registry loaded;
        const auto into = loaded.create();
        Json::Value node;
        std::string error;
        CHECK_MSG(Json::Parse("{" + block.substr(0, block.size() - 2) + "}", node, error), "the block parses: " + error);
        ComponentCodec::Read(loaded, into, node);
        entt::registry expected;
        const auto other = expected.create();
        c.set(expected.emplace<ParticleEmitterComponent>(other));
        const auto& a = loaded.get<ParticleEmitterComponent>(into);
        const auto& b = expected.get<ParticleEmitterComponent>(other);
        CHECK_MSG(a.texturePath == b.texturePath && a.atlasColumns == b.atlasColumns && a.atlasRows == b.atlasRows && a.frameOverLife == b.frameOverLife && a.blend == b.blend && a.unlit == b.unlit &&
                      a.seed == 0u && a.shape == EmitterShape::Point,
                  std::string("reads back: ") + c.key);
    }
    // A path with a quote or a backslash is escaped, not broken.
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<ParticleEmitterComponent>(entity).texturePath = "a\\b\"c.png";
    Json::Value node;
    std::string error;
    const std::string block = emitterBlockOf(registry, entity);
    CHECK_MSG(Json::Parse("{" + block.substr(0, block.size() - 2) + "}", node, error), "the block parses: " + error);
    entt::registry loaded;
    const auto into = loaded.create();
    ComponentCodec::Read(loaded, into, node);
    CHECK_MSG(loaded.get<ParticleEmitterComponent>(into).texturePath == "a\\b\"c.png", loaded.get<ParticleEmitterComponent>(into).texturePath);
}

static void testAnEmittersFullSetOfKeysRoundTripsThroughAScene() {
    entt::registry source;
    const auto entity = makeFullyLoadedEntity(source);
    const std::string text = SceneSerializer::SerializeToString(source);
    entt::registry loaded;
    const SerializationResult result = SceneSerializer::DeserializeFromString(loaded, text);
    CHECK_MSG(result.ok, result.message);
    (void)entity;
    int seen = 0;
    for (const auto e : loaded.view<ParticleEmitterComponent>()) {
        const auto& emitter = loaded.get<ParticleEmitterComponent>(e);
        ++seen;
        CHECK_MSG(emitter.seed == 424242u && emitter.shape == EmitterShape::Cone && emitter.shapeSize == glm::vec3(1.5f, 2.5f, 3.5f) &&
                      emitter.shapeShell && emitter.coneAngle == 33.0f && emitter.direction == EmitterDirection::Spread &&
                      emitter.directionAxis == glm::vec3(1.0f, 0.0f, 0.0f) && emitter.speedMin == 0.5f && emitter.speedMax == 4.5f &&
                      emitter.duration == 3.5f && !emitter.loop && emitter.prewarm && !emitter.playOnAwake && emitter.bursts.size() == 2 &&
                      emitter.bursts[0] == kLoadedBurstA && emitter.bursts[1] == kLoadedBurstB && emitter.texturePath == "assets/textures/uv_grid.png" &&
                      emitter.atlasColumns == 8u && emitter.atlasRows == 4u && emitter.frameOverLife &&
                      emitter.blend == MaterialComponent::BlendMode::Additive && emitter.unlit,
                  "every key of a fully set emitter comes back");
        CHECK_MSG(emitter.playState == EmitterPlayState::Idle && emitter.systemTime == 0.0f && emitter.pendingBurst == 0 && emitter.spawnCount == 0,
                  "and the runtime state is a fresh one");
    }
    CHECK_EQ(seen, 1);
    CHECK_MSG(SceneSerializer::SerializeToString(loaded) == text, "saved again it is the same text");
}

static void testAnEmitterFromAnOlderOrNewerSceneLoadsAsWellAsItCan() {
    // A scene written before X6 holds no new key: every field is its default.
    const std::string older = R"({"Version": 2, "Entities": [{"Tag": "Old", "ParticleEmitter": {"MaxParticles": 50, "EmitRate": 5}}]})";
    // A scene from a build that knows more: shapes and directions this one lacks, a burst that is not an object, and more bursts than it keeps.
    std::string many = R"({"Version": 2, "Entities": [{"Tag": "New", "ParticleEmitter": {"Shape": "torus", "Direction": "swirl", "Bursts": [3, {"Count": 4}, {"Time": 2.0, "Cycles": 0})";
    for (int i = 0; i < 300; ++i) many += R"(, {"Time": 1.0})";
    many += "]}}]}";
    const std::vector<const std::string*> texts{&older, &many};
    for (const std::string* text : texts) {
        entt::registry registry;
        const SerializationResult result = SceneSerializer::DeserializeFromString(registry, *text);
        CHECK_MSG(result.ok, result.message);
        for (const auto e : registry.view<ParticleEmitterComponent>()) {
            const auto& emitter = registry.get<ParticleEmitterComponent>(e);
            const ParticleEmitterComponent defaults;
            CHECK_MSG(emitter.seed == 0 && emitter.shape == EmitterShape::Point && emitter.direction == EmitterDirection::Legacy &&
                          emitter.shapeSize == defaults.shapeSize && emitter.coneAngle == defaults.coneAngle && emitter.speedMin == defaults.speedMin &&
                          emitter.speedMax == defaults.speedMax && emitter.duration == 0.0f && emitter.loop && !emitter.prewarm && emitter.playOnAwake,
                      "a missing key, or a word this build does not know, is the default");
            if (text == &older) CHECK_MSG(emitter.maxParticles == 50 && emitter.bursts.empty(), "an older emitter keeps what it had and has no bursts");
            if (text == &many) {
                CHECK_MSG(emitter.bursts.size() == 255, "the first 256 entries of a list are read (one of them was not an object), and no more");
                const EmitterBurst expectedFirst{0.0f, 4u, 1u, 0.1f};
                CHECK_MSG(emitter.bursts.size() >= 2 && emitter.bursts[0] == expectedFirst && emitter.bursts[1].time == 2.0f &&
                              emitter.bursts[1].cycles == 0u,
                          "a burst that is not an object is skipped, a burst with missing keys has the defaults, and a cycle count is kept as written");
            }
        }
    }
}

// A burst's Count and Cycles are counts, and a scene can write any number: a negative one was read through the bit-pattern conversion the layer masks use, so
// `"Count": -5` was four billion and filled the pool, where the script block refuses a count of zero or less. A count never wraps either way: below zero it is
// none, past what a uint32 holds it is the most (the pool is what limits it), and a fraction is cut as it always was.
static void testABurstsCountAndCyclesNeverWrapAroundTheWrongWay() {
    struct Row {
        const char* count;
        const char* cycles;
        uint32_t wantCount;
        uint32_t wantCycles;
    };
    const Row rows[] = {
        {"-5", "1", 0u, 1u},                       // refused, as the script block's burst of 0 or less is
        {"-1", "-1", 0u, 0u},                      // a negative number of cycles is none (a run reads zero cycles as one)
        {"1e10", "1e10", 4294967295u, 4294967295u},// past a uint32: the most, not 1410065408
        {"4294967296", "4294967296", 4294967295u, 4294967295u},   // exactly 2^32 was 0
        {"4294967295", "4294967295", 4294967295u, 4294967295u},
        {"7.9", "2.9", 7u, 2u},                    // a fraction is cut toward zero as before
        {"0", "0", 0u, 0u},
        {"12", "3", 12u, 3u},
    };
    for (const Row& row : rows) {
        const std::string text = std::string(R"({"Version": 2, "Entities": [{"Tag": "B", "ParticleEmitter": {"Bursts": [{"Time": 1, "Count": )") + row.count +
                                 ", \"Cycles\": " + row.cycles + "}]}}]}";
        entt::registry registry;
        const SerializationResult result = SceneSerializer::DeserializeFromString(registry, text);
        CHECK_MSG(result.ok, result.message);
        int seen = 0;
        for (const auto e : registry.view<ParticleEmitterComponent>()) {
            ++seen;
            const auto& emitter = registry.get<ParticleEmitterComponent>(e);
            CHECK_MSG(emitter.bursts.size() == 1u, std::string("the burst of Count ") + row.count + " is kept");
            if (emitter.bursts.size() != 1u) continue;
            CHECK_MSG(emitter.bursts[0].count == row.wantCount,
                      std::string("Count ") + row.count + " reads as " + std::to_string(row.wantCount) + ", got " + std::to_string(emitter.bursts[0].count));
            CHECK_MSG(emitter.bursts[0].cycles == row.wantCycles,
                      std::string("Cycles ") + row.cycles + " reads as " + std::to_string(row.wantCycles) + ", got " + std::to_string(emitter.bursts[0].cycles));
        }
        CHECK_EQ(seen, 1);
    }

    // The same through a frame: a negative count asks for nothing, and does not fill a pool of 500 slots.
    entt::registry registry;
    const SerializationResult result = SceneSerializer::DeserializeFromString(
        registry, R"({"Version": 2, "Entities": [{"Tag": "B", "Transform": {"Position": [0, 0, 0]}, "ParticleEmitter": {"MaxParticles": 500, "EmitRate": 0, "Bursts": [{"Time": 0, "Count": -5}]}}]})");
    CHECK_MSG(result.ok, result.message);
    ParticleSystem::Update(registry, 1.0f / 60.0f);
    size_t live = 0;
    for (const auto e : registry.view<ParticleEmitterComponent>()) {
        for (const Particle& particle : registry.get<ParticleEmitterComponent>(e).particles) live += particle.active ? 1u : 0u;
    }
    CHECK_MSG(live == 0u, "a burst of Count -5 throws no particle (it threw " + std::to_string(live) + ")");
}

static void testEveryShapeAndEveryDirectionIsTheWordTheFileCarries() {
    // The statement sweep over the codec found the words of Box, Circle, Rectangle and Edge deleted without a suite noticing: the full case uses one
    // shape and one direction. Every pair is written, read back, and its word is the file's (an older build reads these words).
    const char* shapeWords[] = {"point", "sphere", "hemisphere", "cone", "box", "circle", "rectangle", "edge"};
    const char* directionWords[] = {"legacy", "outward", "axis", "spread"};
    int pairs = 0;
    int wrongWord = 0;
    int wrongRoundTrip = 0;
    for (int shape = 0; shape <= static_cast<int>(EmitterShape::Edge); ++shape) {
        for (int direction = 0; direction <= static_cast<int>(EmitterDirection::Spread); ++direction) {
            entt::registry registry;
            const auto entity = registry.create();
            registry.emplace<TagComponent>(entity).tag = "Emitter";
            auto& emitter = registry.emplace<ParticleEmitterComponent>(entity);
            emitter.shape = static_cast<EmitterShape>(shape);
            emitter.direction = static_cast<EmitterDirection>(direction);
            const std::string block = emitterBlockOf(registry, entity);
            const std::string shapeKey = std::string("\"Shape\": \"") + shapeWords[shape] + "\"";
            const std::string directionKey = std::string("\"Direction\": \"") + directionWords[direction] + "\"";
            // The default of each is not written; every other value is, as its word.
            const bool shapeOk = shape == 0 ? block.find("\"Shape\"") == std::string::npos : block.find(shapeKey) != std::string::npos;
            const bool directionOk = direction == 0 ? block.find("\"Direction\"") == std::string::npos : block.find(directionKey) != std::string::npos;
            if (!shapeOk || !directionOk) ++wrongWord;
            entt::registry loaded;
            const SerializationResult result = SceneSerializer::DeserializeFromString(loaded, SceneSerializer::SerializeToString(registry));
            bool same = result.ok;
            int seen = 0;
            for (const auto e : loaded.view<ParticleEmitterComponent>()) {
                ++seen;
                const auto& back = loaded.get<ParticleEmitterComponent>(e);
                same = same && back.shape == emitter.shape && back.direction == emitter.direction;
            }
            if (!same || seen != 1) ++wrongRoundTrip;
            ++pairs;
        }
    }
    CHECK_MSG(pairs == 8 * 4, "every shape against every direction was written");
    CHECK_MSG(wrongWord == 0, "and none was written as another word (or the default was written at all)");
    CHECK_MSG(wrongRoundTrip == 0, "and every pair came back the same");
}

static void testTheFieldsAnEmitterHadBeforeX6RoundTripToo() {
    // Found by the same sweep: nothing loaded an emitter's end colour or its velocity range back (the writer's bytes were held, the reader's values were not).
    entt::registry source;
    const auto entity = source.create();
    source.emplace<TagComponent>(entity).tag = "Old fields";
    auto& emitter = source.emplace<ParticleEmitterComponent>(entity);
    emitter.maxParticles = 321;
    emitter.emitRate = 33.5f;
    emitter.particleLifetime = 1.25f;
    emitter.startColor = glm::vec4(0.25f, 0.5f, 0.75f, 1.0f);
    emitter.endColor = glm::vec4(0.0f, 0.125f, 0.5f, 0.25f);
    emitter.velocityRange = glm::vec3(1.5f, 2.5f, 3.5f);
    emitter.particleSize = 0.2f;
    entt::registry loaded;
    const SerializationResult result = SceneSerializer::DeserializeFromString(loaded, SceneSerializer::SerializeToString(source));
    CHECK_MSG(result.ok, result.message);
    int seen = 0;
    for (const auto e : loaded.view<ParticleEmitterComponent>()) {
        ++seen;
        const auto& back = loaded.get<ParticleEmitterComponent>(e);
        CHECK_MSG(back.maxParticles == 321u && back.emitRate == 33.5f && back.particleLifetime == 1.25f && back.particleSize == 0.2f, "the pool, the rate, the lifetime and the size come back");
        CHECK_MSG(back.startColor == emitter.startColor, "the start colour comes back");
        CHECK_MSG(back.endColor == emitter.endColor, "the end colour comes back");
        CHECK_MSG(back.velocityRange == emitter.velocityRange, "the velocity range comes back");
    }
    CHECK_EQ(seen, 1);
}

// S19, step 3: the tag that says "this entity stays when the game switches scene".
static void testThePersistOnLoadTagIsWrittenOnlyWhenSetAndReadBackByEverythingThatCopiesAnEntity() {
    const auto parse = [](const std::string& text) {
        Json::Value node;
        std::string error;
        CHECK_MSG(Json::Parse(text, node, error), error);
        return node;
    };
    const auto occurrences = [](const std::string& text, const std::string& needle) {
        size_t count = 0;
        for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) ++count;
        return count;
    };

    entt::registry registry;
    const entt::entity keeper = addNamed(registry, "Keeper");
    const entt::entity plain = addNamed(registry, "Plain");
    const std::string untagged = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(untagged.find("PersistOnLoad") == std::string::npos, "a scene whose entities are all kept by nothing writes no key: every scene written before the tag is the bytes it was");

    registry.emplace<PersistOnLoadComponent>(keeper);
    const std::string tagged = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(occurrences(tagged, "\"PersistOnLoad\": true") == 1 && occurrences(tagged, "PersistOnLoad") == 1, "the key is written once, for the one entity that carries the tag:\n" + tagged);
    registry.remove<PersistOnLoadComponent>(keeper);
    CHECK_MSG(SceneSerializer::SerializeToString(registry) == untagged, "and taking the tag off gives the old bytes back, exactly");

    // A scene, a snapshot, a prefab and a duplicate all carry it.
    registry.emplace<PersistOnLoadComponent>(keeper);
    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, tagged).ok);
    CHECK_MSG(findNamed(loaded, "Keeper") != entt::null && loaded.all_of<PersistOnLoadComponent>(findNamed(loaded, "Keeper")), "a load gives the tag back");
    CHECK_MSG(findNamed(loaded, "Plain") != entt::null && !loaded.all_of<PersistOnLoadComponent>(findNamed(loaded, "Plain")), "and only to the entity that had it");
    CHECK_MSG(SceneSerializer::SerializeSnapshot(registry).find("\"PersistOnLoad\": true") != std::string::npos, "an undo step and a Play snapshot carry it (the snapshot writer is the scene's)");

    const std::string path = "test_persist_on_load_tmp.prefab";
    CHECK(PrefabSerializer::SavePrefab(registry, keeper, path).ok);
    CHECK(PrefabSerializer::SavePrefab(registry, plain, path + ".plain").ok);
    std::ifstream plainFile(path + ".plain");
    std::stringstream plainText;
    plainText << plainFile.rdbuf();
    CHECK_MSG(plainText.str().find("PersistOnLoad") == std::string::npos, "a prefab saved from an entity without the tag has no key: every prefab on disk is the bytes it was");
    PrefabSerializer::ClearCache();
    const entt::entity spawned = PrefabSerializer::InstantiatePrefab(registry, path);
    CHECK_MSG(spawned != entt::null && registry.all_of<PersistOnLoadComponent>(spawned), "an instance spawned from a prefab of a kept entity is kept too");
    PrefabSerializer::ClearCache();
    std::remove(path.c_str());
    plainFile.close();            // Windows removes no file that is still open
    std::remove((path + ".plain").c_str());

    const std::vector<entt::entity> copies = EntityListCodec::CloneSubtree(registry, keeper);
    CHECK_MSG(copies.size() == 1 && registry.all_of<PersistOnLoadComponent>(copies.front()), "the editor's duplicate of a kept entity is kept");

    // The codec's layering contract: an absent key leaves the entity alone, a value that is not a boolean is no answer, true twice makes one component, false takes it off.
    entt::registry layered;
    const entt::entity entity = addNamed(layered, "Crate");
    ComponentCodec::Read(layered, entity, parse(R"({ "Tag": "Renamed" })"));
    CHECK_MSG(!layered.all_of<PersistOnLoadComponent>(entity), "an absent key leaves an entity that is not kept as it was");
    ComponentCodec::Read(layered, entity, parse(R"({ "PersistOnLoad": true })"));
    ComponentCodec::Read(layered, entity, parse(R"({ "PersistOnLoad": true })"));
    CHECK_MSG(layered.all_of<PersistOnLoadComponent>(entity), "true keeps it (twice without asserting)");
    ComponentCodec::Read(layered, entity, parse(R"({ "Tag": "Again" })"));
    CHECK_MSG(layered.all_of<PersistOnLoadComponent>(entity), "an absent key leaves a kept entity kept");
    ComponentCodec::Read(layered, entity, parse(R"({ "PersistOnLoad": 3 })"));
    CHECK_MSG(layered.all_of<PersistOnLoadComponent>(entity), "a value that is not a boolean is no answer");
    ComponentCodec::Read(layered, entity, parse(R"({ "PersistOnLoad": false })"));
    CHECK_MSG(!layered.all_of<PersistOnLoadComponent>(entity), "false takes it off");
    ComponentCodec::Read(layered, entity, parse(R"({ "PersistOnLoad": false })"));
    CHECK_MSG(!layered.all_of<PersistOnLoadComponent>(entity), "and again, without asserting");
}

// ---- S19, step 4: the globals in a snapshot -------------------------------------------------------------------------------------------------

namespace {

bool sameFloatBits(float a, float b) {
    uint32_t x = 0, y = 0;
    std::memcpy(&x, &a, sizeof(x));
    std::memcpy(&y, &b, sizeof(y));
    return x == y;
}

int globalsWarnings() {
    int count = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.level == Log::Level::Warning && entry.category == "GlobalState") ++count;
    }
    return count;
}

} // namespace

static void testTheGlobalsBlockIsInASnapshotAndNowhereElseAndOnlyWhenThereAreAny() {
    entt::registry registry;
    const entt::entity tagged = registry.create();
    registry.emplace<TagComponent>(tagged).tag = "Thing";
    const std::string bare = SceneSerializer::SerializeSnapshot(registry);
    CHECK_MSG(bare.find("Globals") == std::string::npos, "a registry with no store writes no block");

    GlobalState& store = GlobalState::Of(registry);
    CHECK_MSG(SceneSerializer::SerializeSnapshot(registry) == bare, "and a store that is empty writes the same bytes: nothing about it reaches the text");

    store.SetFloat("score", 12.5f);
    store.SetFloat("lives", 3.0f);
    store.SetString("slot", "B");
    const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);
    const size_t at = snapshot.find("\"Globals\"");
    CHECK_MSG(at != std::string::npos && at < snapshot.find("\"Entities\""), "a snapshot of a registry with globals carries the block, ahead of the entities");

    Json::Value root;
    std::string error;
    CHECK_MSG(Json::Parse(snapshot, root, error), "and the text is still a document: " + error);
    CHECK_MSG(root["Globals"]["Floats"]["score"].AsFloat() == 12.5f && root["Globals"]["Floats"]["lives"].AsFloat() == 3.0f && root["Globals"]["Strings"]["slot"].AsString() == "B",
              "its numbers and strings are under their names");

    CHECK_MSG(SceneSerializer::SerializeToString(registry).find("Globals") == std::string::npos, "the scene writer never writes it: a level is not where a score lives");
    const std::string path = "test_serialize_globals_tmp.scene";
    CHECK(SceneSerializer::Serialize(registry, path).ok);
    std::ifstream in(path);
    const std::string onDisk((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    std::remove(path.c_str());
    CHECK_MSG(!onDisk.empty() && onDisk.find("Globals") == std::string::npos, "nor does a saved scene file");

    entt::registry other;
    const entt::entity otherTagged = other.create();
    other.emplace<TagComponent>(otherTagged).tag = "Thing";
    GlobalState& reversed = GlobalState::Of(other);
    reversed.SetString("slot", "B");
    reversed.SetFloat("lives", 3.0f);
    reversed.SetFloat("score", 12.5f);
    CHECK_MSG(SceneSerializer::SerializeSnapshot(other) == snapshot, "the same store set in another order is the same text (EditHistory compares texts)");

    // A store that is set and then cleared is the bare text again.
    store.Clear();
    CHECK_MSG(SceneSerializer::SerializeSnapshot(registry) == bare, "cleared, it is the bare text again");
}

static void testASnapshotPutsTheGlobalsBackToTheBitAndABlocklessOneEmptiesTheStore() {
    entt::registry registry;
    GlobalState& store = GlobalState::Of(registry);
    const float values[] = { 0.1f, 1e-30f, 3.4028235e38f, -2.5f, 1.0f / 3.0f, -0.0f, 123456.789f };
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i) store.SetFloat("v" + std::to_string(i), values[i]);
    const std::string awkward = std::string("quote\" back\\slash new\nline tab\t nul") + std::string(1, '\0') + " caf\xC3\xA9 ctrl\x01";
    store.SetString("awkward", awkward);
    store.SetString("empty", "");
    const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);

    entt::registry restored;
    GlobalState::Of(restored).SetFloat("stale", 1.0f);
    GlobalState::Of(restored).SetString("stale-string", "x");
    CHECK(SceneSerializer::DeserializeFromString(restored, snapshot).ok);
    const GlobalState* back = GlobalState::Find(static_cast<const entt::registry&>(restored));
    CHECK_MSG(back != nullptr, "the store is there");
    if (back == nullptr) return;
    CHECK_MSG(!back->HasFloat("stale") && !back->HasString("stale-string"), "what was there and is not in the snapshot is gone: the snapshot is the truth");
    bool allBits = true;
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i) allBits = allBits && back->HasFloat("v" + std::to_string(i)) && sameFloatBits(back->GetFloat("v" + std::to_string(i), 5.0f), values[i]);
    CHECK_MSG(allBits, "every number comes back as the same float, to the bit (a snapshot is written at the digits that read back whole), -0 and the extremes included");
    CHECK_MSG(back->GetString("awkward") == awkward && back->HasString("empty") && back->GetString("empty").empty(), "a string comes back byte for byte, quotes, backslashes, control characters, a NUL and UTF-8 included; an empty one is still there");
    CHECK_MSG(back->FloatCount() == 7 && back->StringCount() == 2, "and nothing else");

    // A snapshot with no block empties the store (Stop forgetting what Play made), unless the caller says it is not a snapshot of anything.
    const std::string bare = "{\"Entities\": []}";
    entt::registry held;
    GlobalState::Of(held).SetFloat("score", 5.0f);
    CHECK(SceneSerializer::DeserializeFromString(held, bare, false).ok);
    CHECK_MSG(GlobalState::Of(held).GetFloat("score") == 5.0f, "restoreGlobals false leaves the store as it is (the New scene)");
    CHECK(SceneSerializer::DeserializeFromString(held, snapshot, false).ok);
    CHECK_MSG(GlobalState::Of(held).GetFloat("score") == 5.0f && !GlobalState::Of(held).HasFloat("v0"), "and does not read the block either");
    CHECK(SceneSerializer::DeserializeFromString(held, bare).ok);
    CHECK_MSG(GlobalState::Of(held).Empty(), "the default empties it");

    entt::registry none;
    CHECK(SceneSerializer::DeserializeFromString(none, bare).ok);
    CHECK_MSG(GlobalState::Find(static_cast<const entt::registry&>(none)) == nullptr, "a registry that had no store is not given one by a blockless snapshot");
    // Nor by a block with nothing in it, or one that is not a block (the statement sweep of S19 deleted the return that says so).
    CHECK(SceneSerializer::DeserializeFromString(none, "{\"Entities\": [], \"Globals\": {\"Floats\": {}, \"Strings\": {}}}").ok);
    CHECK(SceneSerializer::DeserializeFromString(none, "{\"Entities\": [], \"Globals\": 5}").ok);
    CHECK_MSG(GlobalState::Find(static_cast<const entt::registry&>(none)) == nullptr, "nor by a block with nothing in it, nor by one that is not an object");

    // A file load is not a snapshot: it neither reads a block nor empties the store.
    const std::string path = "test_serialize_globals_file_tmp.scene";
    {
        std::ofstream out(path);
        out << snapshot;
    }
    entt::registry loaded;
    GlobalState::Of(loaded).SetFloat("score", 9.0f);
    CHECK(SceneSerializer::Deserialize(loaded, path).ok);
    std::remove(path.c_str());
    CHECK_MSG(GlobalState::Of(loaded).GetFloat("score") == 9.0f && !GlobalState::Of(loaded).HasFloat("v0"), "a file load leaves the store alone and ignores a block a file happens to carry");
}

static void testAHandEditedGlobalsBlockLoadsWhatItCanAndSaysWhatItSkipped() {
    const std::string longName(GlobalState::kMaxNameBytes + 1, 'n');
    const std::string text = std::string("{\"Entities\": [], \"Globals\": {\"Floats\": {\"ok\": 1.5, \"text\": \"not a number\", \"\": 2, \"") + longName +
                             "\": 3}, \"Strings\": {\"s\": \"x\", \"n\": 5}}}";
    entt::registry registry;
    const int before = globalsWarnings();
    CHECK(SceneSerializer::DeserializeFromString(registry, text).ok);
    const GlobalState* store = GlobalState::Find(static_cast<const entt::registry&>(registry));
    CHECK_MSG(store != nullptr && store->HasFloat("ok") && store->GetFloat("ok") == 1.5f && store->GetString("s") == "x", "what can be read is read");
    CHECK_MSG(store != nullptr && store->FloatCount() == 1 && store->StringCount() == 1, "and an entry that is not a number, not a string or not a name is not in it");
    CHECK_MSG(globalsWarnings() == before + 1, "one warning says that entries were skipped, however many: " + std::to_string(globalsWarnings() - before));

    // More than the store holds: the first kMaxEntries in name order, and the rest said once.
    std::string many = "{\"Entities\": [], \"Globals\": {\"Floats\": {";
    for (int i = 0; i < 300; ++i) many += std::string(i ? ", " : "") + "\"f" + std::to_string(1000 + i) + "\": " + std::to_string(i);
    many += "}}}";
    entt::registry crowded;
    const int beforeMany = globalsWarnings();
    CHECK(SceneSerializer::DeserializeFromString(crowded, many).ok);
    CHECK_MSG(GlobalState::Of(crowded).FloatCount() == GlobalState::kMaxEntries && GlobalState::Of(crowded).HasFloat("f1000") && !GlobalState::Of(crowded).HasFloat("f1299"),
              "past the bound the first in name order are kept: " + std::to_string(GlobalState::Of(crowded).FloatCount()));
    CHECK_MSG(globalsWarnings() == beforeMany + 1, "and one warning says so");

    // A block that is not an object is a block with nothing in it: the store is emptied, the scene loads.
    entt::registry odd;
    GlobalState::Of(odd).SetFloat("stale", 1.0f);
    CHECK(SceneSerializer::DeserializeFromString(odd, "{\"Entities\": [], \"Globals\": 7}").ok);
    CHECK_MSG(GlobalState::Of(odd).Empty(), "a Globals value that is not an object holds nothing");
    entt::registry oddInside;
    CHECK(SceneSerializer::DeserializeFromString(oddInside, "{\"Entities\": [], \"Globals\": {\"Floats\": [1, 2], \"Strings\": \"x\"}}").ok);
    CHECK_MSG(GlobalState::Of(oddInside).Empty(), "and neither are Floats or Strings that are not objects");
}

// HK3: a LodComponent with levels is written and read back field for field, and nothing else about the file changes: an entity without one, and one with an empty
// list, save the very same bytes. The runtime state it resolves to (LodStateComponent) is never in a file.
static void testALevelOfDetailSurvivesASaveAndALoadAndASceneWithNoneSavesTheSameBytes() {
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity).tag = "Unit";
    registry.emplace<TransformComponent>(entity);
    registry.emplace<MeshComponent>(entity, "Cube", "assets/models/unit.gltf", 0u, 0u);
    const std::string without = SceneSerializer::SerializeToString(registry);
    CHECK(without.find("Lod") == std::string::npos);

    registry.emplace<LodComponent>(entity);
    CHECK_MSG(SceneSerializer::SerializeToString(registry) == without, "a level of detail with no levels is not written: the same bytes");

    auto& lod = registry.get<LodComponent>(entity);
    lod.levels = {{"assets/models/unit_mid.gltf", 30.0f, false}, {"assets/models/unit_far.gltf", 80.5f, true}};
    auto& state = registry.emplace<LodStateComponent>(entity);
    state.levels = {{30.0f, 5u, false}};
    state.level = 1;
    state.signature = 1234;
    const std::string with = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(with.find("\"Lod\"") != std::string::npos, "the component is written");
    CHECK_MSG(with.find("Hysteresis") == std::string::npos, "the default hysteresis is not written");
    CHECK_MSG(with.find("Unskinned") != std::string::npos && with.find("Unskinned", with.find("Unskinned") + 1) == std::string::npos,
              "Unskinned is written only for the level that says it");
    CHECK_MSG(with.find("signature") == std::string::npos && with.find("LodState") == std::string::npos, "the runtime state is not in the file");

    const std::string path = "test_lod_tmp.scene";
    const auto loadBack = [&](entt::registry& out) {
        CHECK(SceneSerializer::Serialize(registry, path).ok);
        const auto loaded = SceneSerializer::Deserialize(out, path);
        CHECK_MSG(loaded.ok, loaded.message);
    };
    const auto first = [](entt::registry& in) {
        entt::entity found = entt::null;
        in.view<MeshComponent>().each([&](entt::entity e, const MeshComponent&) { found = e; });
        return found;
    };

    {
        entt::registry loaded;
        loadBack(loaded);
        const entt::entity e = first(loaded);
        const auto* read = e == entt::null ? nullptr : loaded.try_get<LodComponent>(e);
        CHECK_MSG(read != nullptr && read->levels.size() == 2, "both levels are read back");
        if (read != nullptr && read->levels.size() == 2) {
            CHECK(read->levels[0].filePath == "assets/models/unit_mid.gltf" && read->levels[0].distance == 30.0f && !read->levels[0].unskinned);
            CHECK(read->levels[1].filePath == "assets/models/unit_far.gltf" && read->levels[1].distance == 80.5f && read->levels[1].unskinned);
            CHECK_EQ(read->hysteresis, 0.1f);
        }
        CHECK_MSG(e != entt::null && loaded.try_get<LodStateComponent>(e) == nullptr, "no runtime state is made by a load");
    }

    // A hysteresis the author chose is written, and read back.
    lod.hysteresis = 0.25f;
    lod.levels[0].distance = 0.0f;
    {
        entt::registry loaded;
        loadBack(loaded);
        const auto* read = loaded.try_get<LodComponent>(first(loaded));
        CHECK_MSG(read != nullptr && read->hysteresis == 0.25f && read->levels.size() == 2 && read->levels[0].distance == 0.0f, "the hysteresis and a distance of zero");
    }

    // A hand-edited block: what cannot be read is no level of detail, and a bad number is made a usable one.
    struct Shape {
        const char* json;
        size_t levels;
        float firstDistance;
        float hysteresis;
    };
    const Shape shapes[] = {
        {"7", 0, 0.0f, 0.0f},
        {"{}", 0, 0.0f, 0.0f},
        {"{\"Levels\": 3}", 0, 0.0f, 0.0f},
        {"{\"Levels\": [4, \"x\"]}", 0, 0.0f, 0.0f},
        {"{\"Levels\": [{\"Mesh\": \"a.gltf\", \"Distance\": -5}], \"Hysteresis\": 7}", 1, 0.0f, 0.99f},
        {"{\"Levels\": [{\"Mesh\": \"a.gltf\", \"Distance\": 1e999}], \"Hysteresis\": -1}", 1, std::numeric_limits<float>::max(), 0.0f},
        {"{\"Levels\": [{\"Distance\": 12}], \"Hysteresis\": \"x\"}", 1, 12.0f, 0.1f},
    };
    for (const Shape& shape : shapes) {
        std::ofstream(path) << "{\"Version\": 2, \"Entities\": [{\"Tag\": \"U\", \"Mesh\": {\"Primitive\": \"Cube\"}, \"Lod\": " << shape.json << "}]}";
        entt::registry loaded;
        const auto result = SceneSerializer::Deserialize(loaded, path);
        CHECK_MSG(result.ok, std::string(shape.json) + ": " + result.message);
        const entt::entity e = first(loaded);
        const auto* read = e == entt::null ? nullptr : loaded.try_get<LodComponent>(e);
        CHECK_MSG((read == nullptr ? size_t{0} : read->levels.size()) == shape.levels, std::string(shape.json) + " reads " + std::to_string(shape.levels) + " level(s)");
        if (read != nullptr && !read->levels.empty()) {
            CHECK_MSG(read->levels[0].distance == shape.firstDistance, std::string(shape.json) + " reads distance " + std::to_string(read->levels[0].distance));
            CHECK_MSG(read->hysteresis == shape.hysteresis, std::string(shape.json) + " reads hysteresis " + std::to_string(read->hysteresis));
        }
    }
    std::remove(path.c_str());
}

// HK2: an animator's start phase and keep-phase switch are keys a scene holds only when a game asks for them.
static std::string squeezedAnimatorBlockOf(entt::registry& registry) {
    const std::string text = SceneSerializer::SerializeToString(registry);
    const size_t from = text.find("\"Animator\"");
    if (from == std::string::npos) return "(no animator)";
    std::string block;
    for (size_t i = from; i < text.size(); ++i) {
        if (!std::isspace(static_cast<unsigned char>(text[i]))) block += text[i];
        if (text[i] == '}') break;
    }
    return block;
}

static void testAnAnimatorsStartPhaseAndKeepPhaseAreWrittenOnlyWhenAskedFor() {
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& animator = registry.emplace<AnimatorComponent>(entity);
    animator.clipName = "Bend";

    // The bytes the writer made before the two fields existed: a default animator adds nothing to them.
    CHECK_MSG(squeezedAnimatorBlockOf(registry) ==
                  "\"Animator\":{\"Clip\":\"Bend\",\"Time\":0,\"Speed\":1,\"Loop\":true,\"BlendDuration\":0.25,\"Playing\":true}",
              "a default animator writes what it always did: " + squeezedAnimatorBlockOf(registry));

    animator.startPhase = 0.25f;
    CHECK_MSG(squeezedAnimatorBlockOf(registry).find("\"StartPhase\":0.25") != std::string::npos, "a start phase is written");
    CHECK_MSG(squeezedAnimatorBlockOf(registry).find("KeepPhase") == std::string::npos, "alone");
    animator.startPhase = 0.0f;
    animator.keepPhase = true;
    CHECK_MSG(squeezedAnimatorBlockOf(registry).find("\"KeepPhase\":true") != std::string::npos, "keep-phase is written");
    CHECK_MSG(squeezedAnimatorBlockOf(registry).find("StartPhase") == std::string::npos, "alone");
    animator.startPhase = 0.625f;
    CHECK_MSG(squeezedAnimatorBlockOf(registry).find("\"StartPhase\":0.625,\"KeepPhase\":true,\"Playing\":true}") != std::string::npos,
              "both, before the last key: " + squeezedAnimatorBlockOf(registry));

    const std::string text = SceneSerializer::SerializeToString(registry);
    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    bool found = false;
    for (const auto other : loaded.view<AnimatorComponent>()) {
        const auto& back = loaded.get<AnimatorComponent>(other);
        CHECK_EQ(back.startPhase, 0.625f);
        CHECK(back.keepPhase);
        found = true;
    }
    CHECK_MSG(found, "the animator came back");
    CHECK_MSG(SceneSerializer::SerializeToString(loaded) == text, "and writes the same text again");

    // A number that is not one is not written (a scene file that cannot be read back is worse than a lost phase).
    animator.startPhase = std::numeric_limits<float>::quiet_NaN();
    CHECK_MSG(squeezedAnimatorBlockOf(registry).find("StartPhase") == std::string::npos, "a NaN phase writes no key");
    CHECK_MSG(squeezedAnimatorBlockOf(registry).find("nan") == std::string::npos, "and no nan");

    // A scene from before the keys existed loads with the defaults, over an entity that had something else.
    animator.startPhase = 0.0f;
    animator.keepPhase = false;
    const std::string old = SceneSerializer::SerializeToString(registry);
    entt::registry from;
    CHECK(SceneSerializer::DeserializeFromString(from, old).ok);
    for (const auto other : from.view<AnimatorComponent>()) {
        CHECK_EQ(from.get<AnimatorComponent>(other).startPhase, 0.0f);
        CHECK(!from.get<AnimatorComponent>(other).keepPhase);
    }
}

static void runTests() {
    testGroupsAreWrittenSortedAfterTheTagAndOnlyWhenThereAreAny();
    testIntegrateAfterSolveIsWrittenOnlyWhenSet();
    testTheOptInBodyKeysAndTheControllerBlockRoundTrip();
    testTheTileColliderTheOneWayPlatformAndTheMovingPlatformRoundTrip();
    testInstantiatingAPrefabTwiceParsesItOnce();
    testSavingAPrefabInvalidatesWhatWasParsedFromIt();
    testABrokenPrefabIsNotCached();
    testAnOlderSceneKeepsTheGroundPlaneItWasAuthoredAgainst();
    testAnOlderSceneThatSaysWhatItWantsIsTakenAtItsWord();
    testTheScenesLookSurvivesARoundTrip();
    testASceneWithNoLookGetsTheDefaultOne();
    testWorldPhysicsSurvivesARoundTrip();
    testLayerNamesRoundTripAndDefaultsWriteNothing();
    testASceneIsWrittenTheSameWhateverTheProgramsLocaleIs();
    testTheOptInPhysicsSwitchesAreWrittenOnlyWhenOn();
    testAnInterpolatedEntityIsAnOptInAndNothingElseIsSaved();
    testTheDynamicBodySwitchIsWrittenOnlyWhenOn();
    testASnapshotKeepsEveryFloatAndAFileKeepsItsSixDigits();
    testSavedScenesCarryVersion3AndPrefabsAndMaterialsStayAt2();
    testARegistryWithNoIdsSerialisesAsItAlwaysDidExceptTheVersion();
    testAStackAndItsRankingSurviveARoundTrip();
    testAShapeSurvivesARoundTripIncludingItsKind();
    testTheBackgroundSurvivesARoundTripAndDefaultsToTheSky();
    testTheEncodingSurvivesARoundTripAsWordsWrittenOnlyWhenChosen();
    testTheShadowSettingsAreWrittenOnlyWhenChosenAndAnOldFileReadsTheDefaults();
    testTheHeightFogKeysAreWrittenOnlyWithAFalloffAndAnOldFileReadsNone();
    testTheFinishingKeysAreWrittenOnlyWhenChosen();
    testTheGradeIsWrittenOnlyWhenItIsNotTheIdentity();
    testA2DLightSurvivesARoundTripUnderItsOwnKey();
    testTheClearFollowsTheEncoding();
    testAShapeWithAKindFromTheFutureLoadsAsARing();
    testATextLabelsAlignmentIsWrittenOnlyWhenChosen();
    testLoadingASceneReplacesTheWorldPhysicsRatherThanKeepingIt();
    testUnversionedScenesStillLoad();
    testAFutureSceneIsRefusedAndChangesNothing();
    testSavedScenesCarryTheCurrentVersion();
    testReadLayersOverAnEntityThatAlreadyHasComponents();
    testASceneSaveThatFailsPartWayLeavesThePreviousScene();
    testAnUnsignedFieldKeepsWhatTheCastAlwaysGaveItAndNowDefinesIt();
    testASignedFieldSaturatesInsteadOfBecomingTheMostNegativeNumber();
    testAVersionNoBuildCouldHaveWrittenIsNewerNotAncient();
    testAParentThatIsNotAnIndexIsRefusedRatherThanReadAsEntityZero();
    testTheFacetFormatsEveryFiniteNumberAsTheStandardOneDoes();
    testTheFacetWritesNothingAJsonReaderRefuses();
    testTheGuardLeavesTheStreamAsItFoundIt();
    testASceneWithANonFiniteNumberStillLoads();
    testAPrefabWithANonFiniteNumberIsStillReadable();
    testAPrefabSaveThatFailsPartWayLeavesThePreviousPrefab();
    testAtomicFileReplacesTheTargetOnlyOnCommit();
    testAtomicFileMakesAUniqueTempAndSyncsBeforeTheRename();
    testAtomicFileWritesInPlaceWhereNoTemporaryCanBeMade();
    testASaveToAnUnwritablePathFailsAndCreatesNothing();
    testJsonRoundTrip();
    testJsonRejectsGarbage();
    testTagEscaping();
    testSceneRoundTrip();
    testDeletedEntitiesDoNotBreakJson();
    testMalformedSceneLeavesRegistryIntact();
    testMissingSceneReportsFailure();
    testSerializeCreatesParentDirectory();
    testPrefabRoundTrip();
    testPrefabCarriesEverythingASceneDoes();
    testPrefabRoundTripsEveryField();
    testASceneFollowsARenamedTexture();
    testAnUnimportedProjectSerialisesExactlyAsItAlwaysDid();
    testAJointsOtherEndSurvivesASceneRoundTrip();
    testAWorldAnchoredJointWritesNoReference();
    testAJointsCollideConnectedSurvivesAFileAndIsWrittenOnlyWhenSet();
    testMissingPrefabReturnsNull();
    testAPrefabFromANewerBuildIsRefused();

    // S32: the solver's settings are scene data.
    testSolverSettingsRoundTripAndDefaultsWriteNothing();
    testAHandEditedSolverBlockLoadsClampedOrDefaulted();
    testSceneTextIsUnchangedByTheEntityListCodec();
    testFlatPrefabFileBytesAreUnchangedByTreePrefabs();

    // S10: the audio source's and listener's new fields.
    testAudioSourceAndListenerNewFieldsRoundTrip();
    testAudioSourceCueRoundTripsAndIsWrittenOnlyWhenSet();
    testOldSceneWithoutNewKeysLoadsWithDefaults();
    testAHandEditedAudioBlockLoadsClampedOrDefaulted();
    testRuntimeAudioStateIsNotSerialised();
    // S13.
    testAWorldSpaceLabelSurvivesASaveAndALoad();
    testAFontNameIsSavedOnlyWhenNamed();
    testBlocksGameIsSavedOnlyWhenItIsNotTheDefault();
    testAUiImageKeepsItsPathAndSlices();
    testAUiImageKeepsItsFillOnlyWhenItHasOne();
    testAUiOrderKeepsItsZOnlyWhenItHasOne();
    // S14.
    testASkinAToggleAndASliderAreSavedByWhatIsAuthoredAndOnlyWhenSet();
    testTheFixtureSettingsMenuLoadsWithEveryWidgetItsScriptAndTheHandoffNameAndSurvivesASaveAndALoad();
    // S15.
    testSortLayerAndYSortSurviveASaveAndALoad();
    testADefaultRenderableWritesNoNewKeys();
    testAHandEditedRenderableLoadsClampedOrDefaulted();
    testANineSliceSurvivesASaveAndALoad();
    testAHandEditedNineSliceLoadsWithDefaults();
    // S16.
    testACameraRigSurvivesASaveAndALoadAndASceneWithNoneWritesNoKey();
    // X6.
    testAnEmitterThatUsesNoX6KeyIsSavedAsItAlwaysWas();
    testEveryX6KeyIsWrittenAloneAndOnlyWhenItDiffers();
    testEveryParticleLookKeyIsWrittenAloneAndOnlyWhenItDiffers();
    testAnEmittersFullSetOfKeysRoundTripsThroughAScene();
    testAnEmitterFromAnOlderOrNewerSceneLoadsAsWellAsItCan();
    testABurstsCountAndCyclesNeverWrapAroundTheWrongWay();
    testEveryShapeAndEveryDirectionIsTheWordTheFileCarries();
    testTheFieldsAnEmitterHadBeforeX6RoundTripToo();
    // S19.
    testThePersistOnLoadTagIsWrittenOnlyWhenSetAndReadBackByEverythingThatCopiesAnEntity();
    testTheGlobalsBlockIsInASnapshotAndNowhereElseAndOnlyWhenThereAreAny();
    testASnapshotPutsTheGlobalsBackToTheBitAndABlocklessOneEmptiesTheStore();
    testAHandEditedGlobalsBlockLoadsWhatItCanAndSaysWhatItSkipped();
    // HK3.
    testALevelOfDetailSurvivesASaveAndALoadAndASceneWithNoneSavesTheSameBytes();
    // HK2.
    testAnAnimatorsStartPhaseAndKeepPhaseAreWrittenOnlyWhenAskedFor();
}

// The floor is the count (GCC 13.3 and Clang 18.1.3 agree, Linux x64): a floor far under what a suite makes lets a block of cases fall out of runTests() and stay green. Raised in step with the cases, never lowered.
// (S19 step 3: the tag's case and one check in the prefab round trip, 1446 to 1473; step 4: the globals block's three cases, 1473 to 1510; step 6: the empty and non-object blocks that make no store, three checks, 1513.)
// (Wave 4 integration: S20 steps 1 to 3 added 14 checks to the 1446 the base counted and S19 added 67, so the two together are 1446 + 14 + 67 = 1527, measured on the merged tree.)
// (HK5 step 1: the shadow settings' case adds fourteen, 1527 to 1541.)
// (Wave 6 integration: the frame lane counted 1560 on its own tree and the gather lane 1600, so the two together are 1527 + 33 + 73 = 1633.)
// HK18: the low-pass key adds seven, 1527 to 1534.
// HK2 step 1: the animator keys add sixteen, 1549 to 1565.
// (Wave 6 integration: the three lanes counted 1560, 1600 and 1565 on their own trees, so together 1527 + 33 + 73 + 38 = 1671.)
TEST_MAIN("test_serialize", 1691)
