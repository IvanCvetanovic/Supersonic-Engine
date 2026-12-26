// HP3: render-to-texture on a camera. What this suite holds on the CPU: what a name is, that a camera with a target is neither the main one nor an overlay, which cameras get a
// picture and at what size, when one is drawn, the view it draws, whether anything would show it, the codec keys and the asset table. What the pictures are is test_gpupass's.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/AssetRefs.hpp"
#include "core/CameraViews.hpp"
#include "core/Components.hpp"
#include "core/EcsUtils.hpp"
#include "core/EntityIds.hpp"
#include "core/RenderTextures.hpp"
#include "core/SceneSerializer.hpp"
#include "core/UIImageFiles.hpp"
#include "editor/InspectorPanel.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

using namespace Supersonic;

namespace {

entt::entity camera(entt::registry& registry, const char* target = "", int priority = 0, bool primary = false) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    CameraComponent component;
    component.isPrimary = primary;
    component.priority = priority;
    component.targetTexture = target;
    registry.emplace<CameraComponent>(entity, component);
    return entity;
}

CameraComponent& cameraOf(entt::registry& registry, entt::entity entity) { return registry.get<CameraComponent>(entity); }

// The names Select answers with, in order.
std::vector<std::string> namesOf(const std::vector<RenderTextures::Target>& targets) {
    std::vector<std::string> names;
    for (const auto& target : targets) names.push_back(target.name);
    return names;
}

const RenderTextures::Target* find(const std::vector<RenderTextures::Target>& targets, const std::string& name) {
    for (const auto& target : targets) if (target.name == name) return &target;
    return nullptr;
}

void testNames() {
    CHECK(RenderTextures::IsPath("rt:scope"));
    CHECK(RenderTextures::IsPath("rt:"));
    CHECK(!RenderTextures::IsPath("rtx:scope"));
    CHECK(!RenderTextures::IsPath("assets/rt:scope.png"));
    CHECK(!RenderTextures::IsPath(""));
    CHECK(RenderTextures::NameOf("rt:scope") == std::string_view("scope"));
    CHECK(RenderTextures::NameOf("scope") == std::string_view(""));

    CHECK(RenderTextures::ValidName("scope"));
    CHECK(RenderTextures::ValidName("Monitor_2.b-c"));
    CHECK(RenderTextures::ValidName(std::string(64, 'a')));
    CHECK(!RenderTextures::ValidName(std::string(65, 'a')));
    CHECK(!RenderTextures::ValidName(""));
    CHECK(!RenderTextures::ValidName("two words"));
    CHECK(!RenderTextures::ValidName("rt:scope"));
    CHECK(!RenderTextures::ValidName("a/b"));

    CHECK(RenderTextures::CameraName("scope") == std::string("scope"));
    CHECK(RenderTextures::CameraName("rt:scope") == std::string("scope"));
    CHECK(RenderTextures::CameraName("") == std::string(""));
    CHECK(RenderTextures::CameraName("rt:") == std::string(""));
    CHECK(RenderTextures::CameraName("two words") == std::string(""));
}

// A camera holds the name in place (a plain value, as it was: test_camerarig compares two byte for byte), and a name too long to be a picture's stays too long.
static_assert(std::is_trivially_copyable_v<CameraComponent>, "a camera is a plain value");

void testTheNameACameraHolds() {
    CameraComponent eye;
    CHECK(eye.targetTexture.empty());
    eye.targetTexture = std::string("rt:") + std::string(64, 'a');
    CHECK_MSG(RenderTextures::CameraName(eye.targetTexture) == std::string(64, 'a'), "the longest name, written with its prefix, is kept whole");
    eye.targetTexture = std::string(65, 'a');
    CHECK(RenderTextures::CameraName(eye.targetTexture).empty());
    eye.targetTexture = std::string("rt:") + std::string(65, 'a');
    CHECK(RenderTextures::CameraName(eye.targetTexture).empty());
    eye.targetTexture = std::string(500, 'a');
    CHECK_MSG(!eye.targetTexture.empty() && RenderTextures::CameraName(eye.targetTexture).empty(), "a far longer name is cut, and is still no picture's name");
    eye.targetTexture = "scope";
    CHECK(eye.targetTexture == "scope");
    eye.targetTexture.clear();
    CHECK(eye.targetTexture.empty() && eye.targetTexture.view().empty());
}

void testACameraWithATargetIsNeitherTheMainNorAnOverlayOne() {
    entt::registry registry;
    const entt::entity plain = camera(registry, "");
    const entt::entity monitor = camera(registry, "monitor", 100, /*primary=*/true);
    CHECK_MSG(FindPrimaryCamera(registry) == plain, "a primary camera with a target is not what the screen is drawn through");
    cameraOf(registry, monitor).targetTexture.clear();
    CHECK_MSG(FindPrimaryCamera(registry) == monitor, "CONTROL: without the target it is");
    cameraOf(registry, monitor).targetTexture = "bad name";
    CHECK_MSG(FindPrimaryCamera(registry) == plain, "a name that is not valid is still a camera meant for a picture");
    cameraOf(registry, monitor).targetTexture = "monitor";

    // Nothing else to look through: no main camera, not the target one.
    registry.destroy(plain);
    CHECK(FindPrimaryCamera(registry) == entt::null);
    const entt::entity main = camera(registry, "", 0, true);

    cameraOf(registry, monitor).clearMode = CameraClearMode::DepthOnly;
    CHECK_MSG(CameraViews::Overlays(registry, main).empty(), "a camera with a target is not drawn over the main view");
    cameraOf(registry, monitor).targetTexture.clear();
    cameraOf(registry, monitor).isPrimary = false;
    CHECK_MSG(CameraViews::Overlays(registry, main).size() == 1, "CONTROL: without it, it is");
    cameraOf(registry, monitor).targetTexture = "monitor";

    const auto listed = CameraViews::List(registry);
    bool found = false;
    for (const auto& row : listed) {
        if (row.entity == monitor) {
            found = true;
            CHECK(row.role == CameraViews::Role::Texture);
            CHECK(std::string(CameraViews::RoleName(row.role)) == "Texture");
        }
    }
    CHECK(found);
    cameraOf(registry, monitor).enabled = false;
    for (const auto& row : CameraViews::List(registry)) {
        if (row.entity == monitor) CHECK_MSG(row.role == CameraViews::Role::Disabled, "a disabled one says it is disabled");
    }
}

void testWhichCamerasGetAPicture() {
    entt::registry registry;
    CHECK(RenderTextures::Select(registry).empty());
    camera(registry, "", 0, true);
    CHECK_MSG(RenderTextures::Select(registry).empty(), "a camera with no target asks for nothing");

    const entt::entity scope = camera(registry, "scope");
    auto targets = RenderTextures::Select(registry);
    CHECK_EQ(targets.size(), std::size_t(1));
    if (targets.size() == 1) {
        CHECK(targets[0].name == "scope");
        CHECK(targets[0].camera == scope);
        CHECK(targets[0].drawn);
        CHECK_EQ(targets[0].width, 512u);
        CHECK_EQ(targets[0].height, 512u);
        CHECK_EQ(targets[0].interval, 1u);
        CHECK(!targets[0].followsMain);
    }

    cameraOf(registry, scope).targetWidth = 640;
    cameraOf(registry, scope).targetHeight = 360;
    cameraOf(registry, scope).targetInterval = 3;
    cameraOf(registry, scope).targetFollowsMain = true;
    targets = RenderTextures::Select(registry);
    const RenderTextures::Target* one = find(targets, "scope");
    CHECK(one != nullptr && one->width == 640 && one->height == 360 && one->interval == 3 && one->followsMain);

    // Sizes are held to the limits, an interval of 0 is 1.
    cameraOf(registry, scope).targetWidth = 0;
    cameraOf(registry, scope).targetHeight = 100000;
    cameraOf(registry, scope).targetInterval = 0;
    targets = RenderTextures::Select(registry);
    one = find(targets, "scope");
    CHECK(one != nullptr && one->width == 16 && one->height == 2048 && one->interval == 1);

    // A disabled or switched-off camera keeps its picture and is not drawn.
    cameraOf(registry, scope).targetWidth = 512;
    cameraOf(registry, scope).targetHeight = 512;
    cameraOf(registry, scope).enabled = false;
    targets = RenderTextures::Select(registry);
    one = find(targets, "scope");
    CHECK_MSG(one != nullptr && !one->drawn && one->camera == entt::null, "disabled: the picture stays, nobody draws it");
    cameraOf(registry, scope).enabled = true;
    Activation::SetActive(registry, scope, false);
    targets = RenderTextures::Select(registry);
    one = find(targets, "scope");
    CHECK_MSG(one != nullptr && !one->drawn, "switched off: the same");
    Activation::SetActive(registry, scope, true);
    targets = RenderTextures::Select(registry);
    one = find(targets, "scope");
    CHECK(one != nullptr && one->drawn);
}

void testCamerasSharingANameShareOnePicture() {
    entt::registry registry;
    const entt::entity iron = camera(registry, "scope", 1);
    const entt::entity sniper = camera(registry, "rt:scope", 2);
    cameraOf(registry, iron).targetWidth = 256;
    cameraOf(registry, sniper).targetWidth = 1024;
    auto targets = RenderTextures::Select(registry);
    CHECK_EQ(targets.size(), std::size_t(1));
    CHECK_MSG(targets.size() == 1 && targets[0].camera == sniper && targets[0].width == 1024, "the higher priority draws it, at its size");

    cameraOf(registry, sniper).enabled = false;
    targets = RenderTextures::Select(registry);
    CHECK_MSG(targets.size() == 1 && targets[0].camera == iron && targets[0].width == 256, "switching the other on switches who draws");
    cameraOf(registry, iron).enabled = false;
    targets = RenderTextures::Select(registry);
    CHECK_MSG(targets.size() == 1 && targets[0].camera == entt::null && !targets[0].drawn && targets[0].width == 1024,
              "nobody enabled: the picture is kept at the size of the highest priority camera");
}

void testTheBudget() {
    entt::registry registry;
    for (int i = 0; i < 5; ++i) camera(registry, ("t" + std::to_string(i)).c_str(), i);
    std::vector<RenderTextures::Refused> refused;
    auto targets = RenderTextures::Select(registry, &refused);
    CHECK_EQ(targets.size(), std::size_t(4));
    CHECK_MSG(namesOf(targets) == (std::vector<std::string>{"t1", "t2", "t3", "t4"}), "the lowest priority goes first; the rest are in draw order");
    CHECK(refused.size() == 1 && refused[0].name == "t0" && refused[0].why == RenderTextures::Refusal::TooMany);

    // Pixels: one 2048x1024 fits exactly, and then not even a 16x16 more.
    registry.clear();
    const entt::entity big = camera(registry, "big", 5);
    cameraOf(registry, big).targetWidth = 2048;
    cameraOf(registry, big).targetHeight = 1024;
    refused.clear();
    CHECK_EQ(RenderTextures::Select(registry, &refused).size(), std::size_t(1));
    CHECK(refused.empty());
    const entt::entity tiny = camera(registry, "tiny", 1);
    cameraOf(registry, tiny).targetWidth = 16;
    cameraOf(registry, tiny).targetHeight = 16;
    targets = RenderTextures::Select(registry, &refused);
    CHECK_MSG(namesOf(targets) == (std::vector<std::string>{"big"}), "over by 256 pixels");
    CHECK(refused.size() == 1 && refused[0].name == "tiny" && refused[0].why == RenderTextures::Refusal::OverBudget);

    // The higher priority wins the pixels, and a smaller lower one still fits beside it.
    registry.clear();
    const entt::entity low = camera(registry, "low", 1);
    cameraOf(registry, low).targetWidth = 2048;
    cameraOf(registry, low).targetHeight = 1024;
    camera(registry, "high", 2);
    camera(registry, "small", 0);
    refused.clear();
    targets = RenderTextures::Select(registry, &refused);
    CHECK_MSG(namesOf(targets) == (std::vector<std::string>{"small", "high"}), "the 2 Mpix camera is refused, both 512 x 512 fit");
    CHECK(refused.size() == 1 && refused[0].name == "low");

    // A switched-off camera only keeps a picture it had, so it gets what the drawn ones leave: four of higher priority that are off do not take the pictures from the
    // one that is on.
    registry.clear();
    for (int i = 0; i < 4; ++i) cameraOf(registry, camera(registry, ("off" + std::to_string(i)).c_str(), 10 + i)).enabled = false;
    camera(registry, "scope", 0);
    refused.clear();
    targets = RenderTextures::Select(registry, &refused);
    CHECK_MSG(namesOf(targets) == (std::vector<std::string>{"scope", "off1", "off2", "off3"}), "the one that is drawn first, then as before");
    CHECK(targets.size() == 4 && targets[0].drawn && !targets[1].drawn);
    CHECK(refused.size() == 1 && refused[0].name == "off0" && refused[0].why == RenderTextures::Refusal::TooMany);

    registry.clear();
    const entt::entity frozen = camera(registry, "frozen", 9);
    cameraOf(registry, frozen).enabled = false;
    cameraOf(registry, frozen).targetWidth = 2048;
    cameraOf(registry, frozen).targetHeight = 1024;
    camera(registry, "live", 0);
    refused.clear();
    targets = RenderTextures::Select(registry, &refused);
    CHECK_MSG(namesOf(targets) == (std::vector<std::string>{"live"}), "nor its pixels");
    CHECK(refused.size() == 1 && refused[0].name == "frozen" && refused[0].why == RenderTextures::Refusal::OverBudget);

    registry.clear();
    camera(registry, "no good");
    refused.clear();
    CHECK(RenderTextures::Select(registry, &refused).empty());
    CHECK(refused.size() == 1 && refused[0].name == "no good" && refused[0].why == RenderTextures::Refusal::BadName);
}

void testWhenATargetIsDrawn() {
    CHECK_MSG(RenderTextures::Due(false, 1, 0, 100), "a picture that was never drawn is drawn at once");
    CHECK(RenderTextures::Due(true, 2, 1, 1));
    CHECK(RenderTextures::Due(true, 2, 1, 0));
    CHECK(!RenderTextures::Due(true, 2, 1, 3));
    CHECK(!RenderTextures::Due(true, 3, 1, 3));
    CHECK(RenderTextures::Due(true, 4, 1, 3));
    CHECK(RenderTextures::Due(true, 100, 1, 3));
}

void testTheViewATargetDraws() {
    entt::registry registry;
    const entt::entity scope = camera(registry, "scope");
    CameraComponent& own = cameraOf(registry, scope);
    own.position = glm::vec3(10.0f, 2.0f, -3.0f);
    own.yaw = 30.0f;
    own.pitch = -20.0f;
    own.updateCameraVectors();
    own.fov = 12.0f;
    own.farPlane = 500.0f;
    own.renderLayerMask = 6u;

    CameraComponent main;
    main.position = glm::vec3(1.0f, 1.0f, 1.0f);
    main.yaw = 135.0f;
    main.pitch = 5.0f;
    main.updateCameraVectors();
    main.aspect = 2.0f;
    main.fov = 90.0f;

    RenderTextures::Target target;
    target.name = "scope";
    target.width = 640;
    target.height = 320;
    target.followsMain = false;
    CameraComponent view = RenderTextures::View(own, target, main);
    CHECK_MSG(view.position == own.position && view.front == own.front && view.up == own.up, "its own place");
    CHECK_NEAR(view.aspect, 2.0f);
    CHECK_NEAR(view.fov, 12.0f);
    CHECK_NEAR(view.farPlane, 500.0f);
    CHECK_EQ(view.renderLayerMask, 6u);

    target.followsMain = true;
    target.height = 640;
    view = RenderTextures::View(own, target, main);
    CHECK_MSG(view.position == main.position && view.front == main.front && view.up == main.up && view.right == main.right && view.yaw == main.yaw && view.pitch == main.pitch,
              "the main view's place");
    CHECK_NEAR(view.aspect, 1.0f);
    CHECK_NEAR(view.fov, 12.0f);
}

entt::entity thing(entt::registry& registry, const glm::vec3& at, uint32_t albedo, uint32_t layers = kDefaultRenderLayer) {
    const entt::entity entity = registry.create();
    WorldTransformComponent world;
    world.matrix = glm::translate(glm::mat4(1.0f), at);
    registry.emplace<WorldTransformComponent>(entity, world);
    RenderableComponent renderable;
    renderable.albedoTextureID = albedo;
    renderable.renderLayers = layers;
    renderable.localBoundsMin = glm::vec3(-0.5f);
    renderable.localBoundsMax = glm::vec3(0.5f);
    registry.emplace<RenderableComponent>(entity, renderable);
    return entity;
}

RenderTextures::SampleView lookingDownMinusZ(uint32_t mask = kAllRenderLayers) {
    CameraComponent view;
    view.position = glm::vec3(0.0f, 0.0f, 10.0f);
    view.yaw = -90.0f;
    view.pitch = 0.0f;
    view.updateCameraVectors();
    view.aspect = 1.0f;
    RenderTextures::SampleView out{Frustum::FromMatrix(view.getProjectionMatrix() * view.getViewMatrix()), mask};
    return out;
}

bool sampled(const entt::registry& registry, uint32_t id, uint32_t mask = kAllRenderLayers) {
    const RenderTextures::SampleView view = lookingDownMinusZ(mask);
    const std::vector<bool> answer = RenderTextures::Sampled(registry, {&view, 1}, {&id, 1});
    return answer.size() == 1 && answer[0];
}

void testWhatSomethingWouldShow() {
    entt::registry registry;
    constexpr uint32_t kId = 40;
    CHECK(!sampled(registry, kId));
    const entt::entity screen = thing(registry, glm::vec3(0.0f), kId);
    CHECK_MSG(sampled(registry, kId), "a surface in front of the view wearing it");
    CHECK_MSG(!sampled(registry, kId + 1), "CONTROL: another id is not");

    for (int slot = 0; slot < 4; ++slot) {
        RenderableComponent& renderable = registry.get<RenderableComponent>(screen);
        renderable.albedoTextureID = 0;
        uint32_t* const ids[] = {&renderable.normalTextureID, &renderable.ormTextureID, &renderable.overlayTextureID, &renderable.glossTextureID};
        const uint32_t before = *ids[slot];
        *ids[slot] = kId;
        CHECK_MSG(sampled(registry, kId), "any of the five maps: slot " + std::to_string(slot));
        *ids[slot] = before;
    }
    registry.get<RenderableComponent>(screen).albedoTextureID = kId;

    registry.get<RenderableComponent>(screen).isVisible = false;
    CHECK(!sampled(registry, kId));
    registry.get<RenderableComponent>(screen).isVisible = true;

    CHECK_MSG(!sampled(registry, kId, 2u), "a layer the views do not draw");
    registry.get<RenderableComponent>(screen).renderLayers = 3u;
    CHECK(sampled(registry, kId, 2u));

    registry.get<WorldTransformComponent>(screen).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 30.0f));
    CHECK_MSG(!sampled(registry, kId), "behind the view");
    registry.get<WorldTransformComponent>(screen).matrix = glm::mat4(1.0f);
    CHECK(sampled(registry, kId));

    Activation::SetActive(registry, screen, false);
    CHECK_MSG(!sampled(registry, kId), "switched off");
    Activation::SetActive(registry, screen, true);

    // One view of several is enough.
    registry.get<WorldTransformComponent>(screen).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 30.0f));
    const RenderTextures::SampleView front = lookingDownMinusZ();
    CameraComponent back;
    back.position = glm::vec3(0.0f, 0.0f, 10.0f);
    back.yaw = 90.0f;
    back.updateCameraVectors();
    const RenderTextures::SampleView views[] = {front, {Frustum::FromMatrix(back.getProjectionMatrix() * back.getViewMatrix()), kAllRenderLayers}};
    const uint32_t ids[] = {kId, kId + 1};
    const std::vector<bool> answer = RenderTextures::Sampled(registry, views, ids);
    CHECK(answer.size() == 2 && answer[0] && !answer[1]);

    // A particle emitter wearing it, wherever it stands.
    registry.clear();
    const entt::entity spark = registry.create();
    ParticleEmitterComponent emitter;
    emitter.textureID = kId;
    emitter.texturePath = "rt:scope";
    registry.emplace<ParticleEmitterComponent>(spark, emitter);
    CHECK(sampled(registry, kId));
    Activation::SetActive(registry, spark, false);
    CHECK(!sampled(registry, kId));
}

std::string serialize(entt::registry& registry) { return SceneSerializer::SerializeToString(registry); }

void testTheSceneCodec() {
    entt::registry registry;
    camera(registry, "", 0, true);
    const std::string plain = serialize(registry);
    CHECK_MSG(plain.find("Target") == std::string::npos, "a camera with no target writes what it wrote");

    const entt::entity scope = camera(registry, "scope");
    cameraOf(registry, scope).targetWidth = 256;
    cameraOf(registry, scope).targetHeight = 128;
    cameraOf(registry, scope).targetInterval = 4;
    cameraOf(registry, scope).targetFollowsMain = true;
    const std::string text = serialize(registry);
    for (const char* key : {"\"TargetTexture\": \"scope\"", "\"TargetWidth\": 256", "\"TargetHeight\": 128", "\"TargetInterval\": 4", "\"TargetFollowsMain\": true"}) {
        CHECK_MSG(text.find(key) != std::string::npos, std::string("written: ") + key + " in " + text);
    }

    entt::registry loaded;
    const SerializationResult parsed = SceneSerializer::DeserializeFromString(loaded, text);
    CHECK_MSG(parsed.ok, parsed.message);
    bool found = false;
    for (const entt::entity entity : loaded.view<CameraComponent>()) {
        const CameraComponent& camera_ = loaded.get<CameraComponent>(entity);
        if (camera_.targetTexture.empty()) {
            CHECK_EQ(camera_.targetWidth, 512u);
            continue;
        }
        found = true;
        CHECK(camera_.targetTexture == "scope");
        CHECK_EQ(camera_.targetWidth, 256u);
        CHECK_EQ(camera_.targetHeight, 128u);
        CHECK_EQ(camera_.targetInterval, 4u);
        CHECK(camera_.targetFollowsMain);
    }
    CHECK(found);

    // Each key only when it is not the default.
    registry.clear();
    const entt::entity only = camera(registry, "only");
    const std::string small = serialize(registry);
    CHECK(small.find("TargetTexture") != std::string::npos);
    CHECK(small.find("TargetWidth") == std::string::npos && small.find("TargetHeight") == std::string::npos && small.find("TargetInterval") == std::string::npos &&
          small.find("TargetFollowsMain") == std::string::npos);
    CHECK(registry.valid(only));
}

void testTheAssetTableDoesNotTakeAPictureForAFile() {
    entt::registry registry;
    const entt::entity screen = registry.create();
    MaterialComponent material;
    material.albedoTexturePath = "rt:monitor";
    material.normalTexturePath = "assets/textures/real_normal.png";
    material.emissiveTexturePath = "rt:scope";
    registry.emplace<MaterialComponent>(screen, material);
    const entt::entity image = registry.create();
    UIImageComponent picture;
    picture.path = "rt:monitor";
    registry.emplace<UIImageComponent>(image, picture);
    camera(registry, "monitor");

    std::vector<std::string> paths;
    for (const CollectedAssetRef& ref : AssetRefs::Collect(registry, {.bulk = true, .derived = true})) paths.push_back(ref.path);
    CHECK_MSG(paths.size() == 1 && paths[0] == "assets/textures/real_normal.png",
              "only the file: " + std::to_string(paths.size()) + " paths, first " + (paths.empty() ? std::string("none") : paths[0]));

    std::vector<std::string> mutated;
    AssetRefs::ForEachMutable(registry, [&](AssetRefEdit& edit) { mutated.push_back(edit.path); });
    CHECK_MSG(mutated.size() == 1 && mutated[0] == "assets/textures/real_normal.png", "nothing repoints a picture");
}


// The Inspector's camera section (ImGui with no backend, the pointer walking down the window until ImGui says which widget it is over, as test_cameraviews does): the
// five fields, and a preview of the picture, which is a UI command naming the picture's texture and so keeps the target drawn.
struct InspectorFrames {
    InspectorFrames(entt::registry& registry, entt::entity entity) : registry(registry), entity(entity) {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 4000.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
        for (int i = 0; i < 3; ++i) frame();
    }
    ~InspectorFrames() { ImGui::DestroyContext(); }
    void frame() {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(700.0f, 3900.0f));
        panel.OnImGuiRender(registry, entity);
        hovered = ImGui::GetCurrentContext()->HoveredId;
        ImGui::Render();
    }
    bool click(const char* label) {
        const ImGuiWindow* window = ImGui::FindWindowByName("Inspector");
        const int entityKey = static_cast<int>(entt::to_integral(entity));
        const ImGuiID id = ImHashStr(label, 0, ImHashData(&entityKey, sizeof(entityKey), window ? window->ID : 0));
        for (float y = 5.0f; y < 3800.0f; y += 2.0f) {
            ImGui::GetIO().AddMousePosEvent(12.0f, y);
            frame();
            if (hovered != id) continue;
            ImGui::GetIO().AddMouseButtonEvent(0, true);
            frame();
            ImGui::GetIO().AddMouseButtonEvent(0, false);
            frame();
            return true;
        }
        return false;
    }
    // Whether the frame just built has a command drawing the user texture `texture`.
    bool draws(ImTextureID texture) {
        frame();
        const ImDrawData* data = ImGui::GetDrawData();
        for (int i = 0; data != nullptr && i < data->CmdListsCount; ++i) {
            for (const ImDrawCmd& command : data->CmdLists[i]->CmdBuffer) {
                if (command.ElemCount > 0 && command.TexRef._TexData == nullptr && command.TexRef._TexID == texture) return true;
            }
        }
        return false;
    }
    entt::registry& registry;
    entt::entity entity;
    InspectorPanel panel;
    ImGuiID hovered{0};
};

void testTheInspectorShowsTheTargetAndItsPicture() {
    entt::registry registry;
    const entt::entity eye = camera(registry, "scope");
    std::vector<std::string> asked;
    registry.ctx().insert_or_assign<UIImageResolver>([&asked](const std::string& path) {
        asked.push_back(path);
        return path == "rt:scope" ? UIImageInfo{123, {64.0f, 32.0f}, false} : UIImageInfo{};
    });
    {
        InspectorFrames inspector(registry, eye);
        CHECK_MSG(inspector.click("Target Texture##camera"), "the camera section names the picture");
        CHECK_MSG(inspector.click("Target Width##camera"), "a width");
        CHECK_MSG(inspector.click("Target Height##camera"), "a height");
        CHECK_MSG(inspector.click("Target Interval##camera"), "an interval");
        CHECK_MSG(inspector.click("Target Follows Main##camera"), "and a follows-main box");
        CHECK(registry.get<CameraComponent>(eye).targetFollowsMain);
        CHECK_MSG(inspector.draws(static_cast<ImTextureID>(123)), "the preview draws the picture, which keeps the target drawn");
        CHECK(std::find(asked.begin(), asked.end(), std::string("rt:scope")) != asked.end());
    }
    // A camera with no name: no preview, and nothing is asked.
    const entt::entity plain = camera(registry);
    asked.clear();
    InspectorFrames inspector(registry, plain);
    CHECK(!inspector.draws(static_cast<ImTextureID>(123)));
    CHECK(asked.empty());
    CHECK_MSG(!inspector.click("Target Width##camera"), "CONTROL: no size fields without a name");
}

void runTests() {
    testNames();
    testTheNameACameraHolds();
    testACameraWithATargetIsNeitherTheMainNorAnOverlayOne();
    testWhichCamerasGetAPicture();
    testCamerasSharingANameShareOnePicture();
    testTheBudget();
    testWhenATargetIsDrawn();
    testTheViewATargetDraws();
    testWhatSomethingWouldShow();
    testTheSceneCodec();
    testTheAssetTableDoesNotTakeAPictureForAFile();
    testTheInspectorShowsTheTargetAndItsPicture();
}

} // namespace

TEST_MAIN("test_rendertexture", 100)
