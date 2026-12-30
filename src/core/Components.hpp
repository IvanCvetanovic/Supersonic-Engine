#pragma once

#include <algorithm>
#include <cmath>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// HierarchyComponent stores an entt::entity, so the handle type is needed here.
#include <entt/entt.hpp>

// GLM_FORCE_RADIANS / GLM_FORCE_DEPTH_ZERO_TO_ONE are set on the target in
// CMakeLists.txt, never here. glm/detail/setup.hpp latches its configuration on
// first inclusion, so a header-local define only applies when this header
// happens to be the first one to pull GLM in - which silently produced two
// different getProjectionMatrix() bodies across translation units.
#include <glm/glm.hpp>

#include "core/ShaderNumbers.hpp"
#include "core/SurfaceId.hpp"
#include "core/TextArg.hpp"
#include "core/UICanvas.hpp"
#include "core/UIText.hpp"
#include "core/DetMath.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <vulkan/vulkan.hpp>

namespace Supersonic {

struct Vertex {
    glm::vec3 pos;
    glm::vec3 normal;
    glm::vec3 color;
    glm::vec2 texCoord;

    // xyz = tangent, w = bitangent handedness (+1 or -1).
    //
    // Required for normal mapping: a normal map stores directions in tangent
    // space, and without a tangent basis there is nothing to transform them
    // into world space with. Packing handedness into w is the standard trick
    // that avoids storing a full bitangent.
    glm::vec4 tangent{1.0f, 0.0f, 0.0f, 1.0f};

    // Skinning influences: up to four joints per vertex.
    //
    // 8-bit indices are exact for any rig inside the 128-joint cap, and float
    // weights sidestep the normalised-integer renormalisation trap entirely. The
    // default is "fully bound to joint 0 with the identity palette", so an
    // unskinned mesh needs no special case in either vertex shader.
    glm::u8vec4 jointIndices{0, 0, 0, 0};
    glm::vec4 jointWeights{1.0f, 0.0f, 0.0f, 0.0f};

    static vk::VertexInputBindingDescription getBindingDescription() {
        vk::VertexInputBindingDescription bindingDescription{};
        bindingDescription.binding = 0;
        bindingDescription.stride = sizeof(Vertex);
        bindingDescription.inputRate = vk::VertexInputRate::eVertex;
        return bindingDescription;
    }

    static std::array<vk::VertexInputAttributeDescription, 7> getAttributeDescriptions() {
        std::array<vk::VertexInputAttributeDescription, 7> attributeDescriptions{};

        // Location 0: Position
        attributeDescriptions[0].binding = 0;
        attributeDescriptions[0].location = 0;
        attributeDescriptions[0].format = vk::Format::eR32G32B32Sfloat;
        attributeDescriptions[0].offset = offsetof(Vertex, pos);

        // Location 1: Normal
        attributeDescriptions[1].binding = 0;
        attributeDescriptions[1].location = 1;
        attributeDescriptions[1].format = vk::Format::eR32G32B32Sfloat;
        attributeDescriptions[1].offset = offsetof(Vertex, normal);

        // Location 2: Color
        attributeDescriptions[2].binding = 0;
        attributeDescriptions[2].location = 2;
        attributeDescriptions[2].format = vk::Format::eR32G32B32Sfloat;
        attributeDescriptions[2].offset = offsetof(Vertex, color);

        // Location 3: TexCoord
        attributeDescriptions[3].binding = 0;
        attributeDescriptions[3].location = 3;
        attributeDescriptions[3].format = vk::Format::eR32G32Sfloat;
        attributeDescriptions[3].offset = offsetof(Vertex, texCoord);

        // Location 4: Tangent (xyz) + handedness (w)
        attributeDescriptions[4].binding = 0;
        attributeDescriptions[4].location = 4;
        attributeDescriptions[4].format = vk::Format::eR32G32B32A32Sfloat;
        attributeDescriptions[4].offset = offsetof(Vertex, tangent);

        // Location 5: Joint indices. An integer format, so the shader must
        // declare uvec4 - a float declaration against a UINT format is a
        // vertex-input type mismatch.
        attributeDescriptions[5].binding = 0;
        attributeDescriptions[5].location = 5;
        attributeDescriptions[5].format = vk::Format::eR8G8B8A8Uint;
        attributeDescriptions[5].offset = offsetof(Vertex, jointIndices);

        // Location 6: Joint weights
        attributeDescriptions[6].binding = 0;
        attributeDescriptions[6].location = 6;
        attributeDescriptions[6].format = vk::Format::eR32G32B32A32Sfloat;
        attributeDescriptions[6].offset = offsetof(Vertex, jointWeights);

        return attributeDescriptions;
    }
};

// Every attribute offset and the stride must stay 4-byte aligned: this repo
// carries macOS and iOS targets, and Metal rejects an unaligned vertex attribute
// outright. Asserted rather than assumed, because inserting a member anywhere
// above is what would silently break it.
static_assert(offsetof(Vertex, jointIndices) == 60, "vertex layout shifted");
static_assert(offsetof(Vertex, jointWeights) == 64, "vertex layout shifted");
static_assert(sizeof(Vertex) == 80, "vertex stride shifted");
static_assert(offsetof(Vertex, jointIndices) % 4 == 0, "attribute offsets must be 4-byte aligned");
static_assert(sizeof(Vertex) % 4 == 0, "vertex stride must be 4-byte aligned");

// Parent link. Held as a separate component so the common case - an entity with
// no parent - costs nothing, and so a view of "things with parents" is cheap.
struct HierarchyComponent {
    entt::entity parent{entt::null};
};

// "This entity is switched off, and so is everything under it" (core/Activation.hpp). An empty tag, authored:
// it is written to a scene, a prefab and an undo snapshot as `"Active": false` and only when present, and it
// is folded into the state hash only when present, so every scene, replay and hash from before it existed is
// what it was. An entity is ACTIVE IN THE HIERARCHY when neither it nor any ancestor carries it; every system
// that simulates or draws entities treats an inactive one as absent. Switch it with Activation::SetActive
// and ask with Activation::IsActive, not by reading the tag: the tag is the entity's own flag, and the
// answer a system needs is about its parents too.
struct InactiveComponent {};

// Cached world matrix, recomputed each frame by TransformSystem. Rendering,
// picking and the gizmo all read this rather than composing the local transform
// themselves, which is what makes parenting work everywhere at once.
struct WorldTransformComponent {
    glm::mat4 matrix{1.0f};

    // Which call to UpdateWorldTransforms last composed this matrix.
    //
    // Purely a cache marker, and the reason the resolve is memoised rather
    // than merely iterative: a chain walk stops the moment it reaches an
    // ancestor carrying the current stamp, instead of re-deriving that
    // ancestor's matrix for every one of its descendants. Zero is what a fresh
    // component holds and is never a live stamp.
    uint32_t resolvedStamp{0};
};

struct TransformComponent {
    // Local to the parent. With no parent this is world space, which is why the
    // engine behaved correctly before hierarchies existed.
    glm::vec3 position{0.0f, 0.0f, 0.0f};
    glm::vec3 rotation{0.0f, 0.0f, 0.0f}; // Euler angles in radians
    glm::vec3 scale{1.0f, 1.0f, 1.0f};

    // T * Rx * Ry * Rz * S, written out.
    //
    // The hottest function in the engine: every entity, twice a frame, plus
    // every physics step, every query and every gather. It used to be five
    // chained 4x4 multiplies - a translate, three rotates and a scale - which
    // is about three hundred and twenty multiply-adds to produce a matrix whose
    // twelve meaningful entries take about thirty.
    //
    // The composition is unchanged and so is the Euler order. Rx*Ry*Rz
    // multiplied out gives the rotation below; the scale multiplies each
    // COLUMN, because it is applied on the right; the translation is the
    // fourth column untouched by either. tests/test_transform.cpp checks every
    // entry against the chained form it replaces, over a spread of angles,
    // which is the only sane way to trust an expansion like this - the
    // derivation is not the kind of thing to check by reading.
    glm::mat4 getModelMatrix() const {
        // DetMath rather than libm. This is the matrix the physics collides
        // and integrates with, and a C runtime's last bit is its own: glibc and
        // the UCRT disagree by an ulp often enough to part a replay
        // (docs/planning/2026-09-10-cross-platform-determinism.md).
        float sx = 0.0f, cx = 1.0f, sy = 0.0f, cy = 1.0f, sz = 0.0f, cz = 1.0f;
        DetMath::sincos(rotation.x, sx, cx);
        DetMath::sincos(rotation.y, sy, cy);
        DetMath::sincos(rotation.z, sz, cz);

        glm::mat4 mat(1.0f);

        // Column 0 - the rotated x axis, scaled.
        mat[0][0] = (cy * cz) * scale.x;
        mat[0][1] = (cx * sz + sx * sy * cz) * scale.x;
        mat[0][2] = (sx * sz - cx * sy * cz) * scale.x;
        mat[0][3] = 0.0f;

        // Column 1 - the rotated y axis.
        mat[1][0] = (-cy * sz) * scale.y;
        mat[1][1] = (cx * cz - sx * sy * sz) * scale.y;
        mat[1][2] = (sx * cz + cx * sy * sz) * scale.y;
        mat[1][3] = 0.0f;

        // Column 2 - the rotated z axis.
        mat[2][0] = (sy) * scale.z;
        mat[2][1] = (-sx * cy) * scale.z;
        mat[2][2] = (cx * cy) * scale.z;
        mat[2][3] = 0.0f;

        mat[3][0] = position.x;
        mat[3][1] = position.y;
        mat[3][2] = position.z;
        mat[3][3] = 1.0f;

        return mat;
    }

    // The rotation alone, with the scale divided out.
    //
    // Built by asking getModelMatrix for an unscaled copy rather than by
    // writing the nine entries again. They would start identical and drift the
    // first time either was touched, and the symptom - a body that renders one
    // way and spins another - is the exact bug this pair of functions exists to
    // fix.
    glm::mat3 getRotationMatrix() const {
        TransformComponent unscaled = *this;
        unscaled.scale = glm::vec3(1.0f);
        return glm::mat3(unscaled.getModelMatrix());
    }

    // The Euler triple that getModelMatrix would turn back into `rotation`.
    //
    // This exists because glm::quat(vec3) is NOT the same convention: it
    // composes the three angles in the opposite order, so for any orientation
    // with more than one non-zero angle it is a DIFFERENT rotation. Measured at
    // 0.33 on a matrix entry for (0.5, 0.7, 0.3), which is not a rounding
    // difference - it is a different orientation entirely.
    //
    // The physics integrator used it to turn `rotation` into a quaternion,
    // apply the step's spin, and write the result back. Both halves used the
    // same wrong convention, so the round trip was self-consistent and every
    // test passed - but the spin was applied about the wrong axes relative to
    // the matrix that renders and collides the body. Nothing caught it because
    // a body turning about ONE axis has one non-zero angle, and the two
    // conventions agree exactly there; a hinged door swinging past ninety
    // degrees picks up a second, and the error compounds until the body
    // explodes.
    //
    // Inverted from the entries getModelMatrix writes: sy is [2][0], and the
    // other two come out of ratios that cancel cy.
    static glm::vec3 EulerFromRotation(const glm::mat3& rotation) {
        const float sy = std::clamp(rotation[2][0], -1.0f, 1.0f);
        // DetMath, for the reason getModelMatrix gives. The first call measured
        // to differ between platforms was the atan2 below, on tick 29.
        const float y = DetMath::asin(sy);

        // Gimbal lock: cy is zero, so x and z stop being separable - every
        // (x, z) with the same sum describes the same orientation. Pinning z
        // at zero and putting the whole turn into x is the standard choice and
        // the only one that is continuous as the pole is approached.
        if (std::fabs(sy) > 0.99999f) {
            const float xz = DetMath::atan2(rotation[0][1], rotation[1][1]);
            return glm::vec3(sy > 0.0f ? xz : -xz, y, 0.0f);
        }

        return glm::vec3(DetMath::atan2(-rotation[2][1], rotation[2][2]),
                         y,
                         DetMath::atan2(-rotation[1][0], rotation[0][0]));
    }

};

// What a camera does to what is already in the frame before it draws (HP2). The camera the scene is drawn through (FindPrimaryCamera) ignores it. Any other active, enabled
// camera whose mode is not Colour is drawn OVER the main one (core/CameraViews.hpp): DepthOnly clears the depth first, so that what it draws is never cut off by the world
// (a weapon in first person); None keeps it, so that it depth-tests against the world. A camera left at Colour is not drawn: it is a camera the scene may switch to.
enum class CameraClearMode : uint8_t { Colour = 0, DepthOnly = 1, None = 2 };

// Which layers a camera draws, and which layers a renderable is on (HP2): bit sets, 32 of them, with no names. A renderable is drawn by a camera when the two share a bit.
inline constexpr uint32_t kAllRenderLayers = 0xFFFFFFFFu;
inline constexpr uint32_t kDefaultRenderLayer = 1u;

// A render texture's name as a camera holds it (HP3, core/RenderTextures.hpp): held in place and not in a std::string, so that a camera stays a plain value that can be copied and
// compared byte for byte, as it was. It keeps one character more than the longest name a picture may have ("rt:" and 64 more), so that a name too long stays too long.
struct RenderTextureName {
    static constexpr std::size_t kCapacity = 69;
    std::array<char, kCapacity> text{};
    RenderTextureName& operator=(std::string_view name) {
        text.fill('\0');
        name.copy(text.data(), kCapacity - 1);
        return *this;
    }
    std::string_view view() const { return std::string_view(text.data()); }
    operator std::string_view() const { return view(); }
    bool empty() const { return text[0] == '\0'; }
    void clear() { text.fill('\0'); }
    friend bool operator==(const RenderTextureName& a, std::string_view b) { return a.view() == b; }
};

struct CameraComponent {
    // Which projection this camera builds.
    //
    // The engine was perspective-only: getProjectionMatrix called
    // glm::perspective with no branch and no field to select anything else, so
    // a 2D game could not be authored at all. A side-scroller wants parallel
    // projection - two units the same size are the same size on screen wherever
    // they stand on the lane - and under perspective they visibly are not.
    enum class Projection : uint8_t { Perspective = 0, Orthographic = 1 };

    Projection projection{Projection::Perspective};

    // How many WORLD units the viewport spans vertically in orthographic.
    // Width follows from `aspect`, so widening the window shows more of the
    // world rather than stretching it - which is what a side-scroller wants and
    // what fov does for perspective.
    float orthoHeight{10.0f};

    float fov{45.0f};
    float aspect{16.0f / 9.0f};
    float nearPlane{0.1f};
    float farPlane{100.0f};

    glm::vec3 position{0.0f, 1.0f, 4.0f};
    glm::vec3 front{0.0f, 0.0f, -1.0f};
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    glm::vec3 right{1.0f, 0.0f, 0.0f};
    glm::vec3 worldUp{0.0f, 1.0f, 0.0f};

    float yaw{-90.0f};
    float pitch{0.0f};
    float movementSpeed{3.5f};
    float mouseSensitivity{0.1f};

    // The scene can hold several cameras; this marks the one play mode renders
    // through and the one input drives. CameraSystem used to move every camera
    // entity in lockstep, which broke as soon as a scene had two.
    bool isPrimary{true};

    // Whether W/A/S/D/Space/Shift and a right-drag fly this camera.
    //
    // THE OFF SWITCH A GAME NEEDS, and there was not one. A packaged game goes
    // straight into Play, and CameraSystem runs in Play, so a shipped game had
    // an editor fly camera bolted to the same keys the default bindings already
    // give a player: MoveX is D/A, MoveY is W/S, Jump is Space, Sprint is Left
    // Shift. Pressing W walked the character forward AND flew the view through
    // the wall behind it, and nothing could turn the second one off.
    //
    // Defaults TRUE so that every scene authored before this existed behaves
    // exactly as it did - the flycam is how the demo scene is meant to be flown,
    // and a silent change to that would be a worse bug than the one being fixed.
    // A game turns it off in the inspector and the scene carries the answer.
    bool flyControlsEnabled{true};

    // HP2. All four default to what every camera did before they existed.
    //
    // A disabled camera is not the main camera and is not drawn over it, as though it were not there (it is still an entity: a script or a game turns it on again).
    bool enabled{true};
    // Among primary cameras the highest is the main one (a tie keeps the order it always had); overlay cameras are drawn lowest first.
    int32_t priority{0};
    // The layers this camera draws (RenderableComponent::renderLayers).
    uint32_t renderLayerMask{kAllRenderLayers};
    CameraClearMode clearMode{CameraClearMode::Colour};

    // HP3. A camera with a target draws into a picture instead of the screen (core/RenderTextures.hpp), and is then neither the main camera nor an overlay: a material, a HUD
    // image or a screen overlay quad names the picture "rt:<targetTexture>". Empty, the default, is no target. Width and height are pixels and the camera's aspect is
    // their quotient; the picture is drawn every `targetInterval` frames while something shows it (core/RenderTextures.hpp says when).
    RenderTextureName targetTexture;
    uint32_t targetWidth{512};
    uint32_t targetHeight{512};
    uint32_t targetInterval{1};
    // Looks from the main view's place (a scope) instead of this camera's own; the lens, planes and layer mask stay this camera's.
    bool targetFollowsMain{false};

    glm::mat4 getViewMatrix() const {
        return glm::lookAt(position, position + front, up);
    }

    // True when the projection has no eye point - every ray is parallel.
    // Picking has to be told, because unprojecting a screen point gives a
    // DIRECTION under perspective and a POSITION under orthographic.
    bool isOrthographic() const { return projection == Projection::Orthographic; }

    glm::mat4 getProjectionMatrix() const {
        // The Y flip is applied ONCE, after either branch. Vulkan's clip space
        // has +Y down where GLM builds for +Y up, and doing it in both branches
        // is two places for it to be forgotten.
        glm::mat4 proj;
        if (projection == Projection::Orthographic) {
            const float halfHeight = orthoHeight * 0.5f;
            const float halfWidth = halfHeight * aspect;
            proj = glm::ortho(-halfWidth, halfWidth, -halfHeight, halfHeight, nearPlane,
                              farPlane);
        } else {
            proj = glm::perspective(glm::radians(fov), aspect, nearPlane, farPlane);
        }
        proj[1][1] *= -1.0f;
        return proj;
    }

    void updateCameraVectors() {
        // An angle that is not a number gives NaN from sin and cos, and from there a
        // NaN front, right, up and view matrix: a black screen with nothing in the
        // log. A scene can say 1e999 (infinity) and a script can write NaN. It looks
        // along the axis instead, which for every real angle changes nothing.
        const float yawDegrees = std::isfinite(yaw) ? yaw : 0.0f;
        const float pitchDegrees = std::isfinite(pitch) ? pitch : 0.0f;

        glm::vec3 newFront;
        newFront.x = cos(glm::radians(yawDegrees)) * cos(glm::radians(pitchDegrees));
        newFront.y = sin(glm::radians(pitchDegrees));
        newFront.z = sin(glm::radians(yawDegrees)) * cos(glm::radians(pitchDegrees));
        front = glm::normalize(newFront);
        right = glm::normalize(glm::cross(front, worldUp));
        up = glm::normalize(glm::cross(right, front));
    }
};

// Named here rather than in the renderer, because it describes what
// LightComponent::type means and core code has to be able to ask.
enum class LightType : int {
    Directional = 0,
    Point = 1,

    // A point light that only shines within a cone. A torch, a street lamp, a
    // stage light, headlights - none of which could be expressed by the two
    // above, because neither can be aimed.
    Spot = 2,
};

struct LightComponent {
    // 0 = directional (uses `direction`), 1 = point (uses the entity transform).
    int type{0};

    // Points TOWARD the light, matching the shader's L vector.
    glm::vec3 direction{0.6f, 1.0f, 0.5f};
    glm::vec3 color{1.0f, 0.95f, 0.85f};
    float intensity{1.2f};

    // Ambient is a scene-wide term; only the first light's value is used.
    //
    // Two colours rather than one: everything outdoors is lit from above by
    // sky and from below by bounce off the ground, and a single flat term
    // makes the underside of every object exactly as blue as its top. The
    // shader interpolates between them by how far the surface faces up.
    glm::vec3 ambient{0.12f, 0.12f, 0.14f};        // sky, above the horizon
    glm::vec3 ambientGround{0.10f, 0.09f, 0.08f};  // bounce, below it

    // Point and spot lights: cutoff distance.
    float range{25.0f};

    // Spot lights only. Full brightness within the inner angle, fading to
    // nothing at the outer one - a single angle would give a hard-edged circle
    // that crawls across the floor, which is the classic look of a spotlight
    // done badly. Measured from the axis, so these are half-angles.
    float innerAngle{0.35f};   // ~20 degrees
    float outerAngle{0.52f};   // ~30 degrees

    bool castsShadow{true};
};

// A point light for 2D sprites (MaterialComponent::sprite2D), and nothing else.
//
// It lights only a sprite whose sprite2D.lightMask shares a bit with `layers`.
// The PBR path never sees one: LightComponent's lights are tied to the camera's
// depth slices, chosen by importance and given shadow slots, and none of that
// means anything to a flat sprite in an orthographic view.
//
// Its x and y are the entity's world position. Its HEIGHT IS ABSOLUTE and
// separate from the transform's z, because in a 2D scene z is draw order, not
// geometry: a torch drawn in front of a wall is not therefore nearer to it.
//
// The arithmetic, per light, in shader.frag's shadeSprite2D and in
// Light2D::Contribution for the suites:
//   add = clamp(albedo * tint * color * intensity
//               * (1 - min(d2, r2) / r2) * max(0, dot(L - P, N) / d), 0, 1)
// with P = (fragment x, fragment y, the surface's height) and N the surface's
// normal map turned into world axes. Quadratic falloff with no constant term,
// and a normal that is not renormalised, are deliberate: that is what GLES2-era
// 2D lighting does, and a game porting one needs it exactly.
struct Light2DComponent {
    glm::vec3 color{1.0f};

    // Multiplies color on the CPU (Light2D::GatherLights2D). Either may exceed
    // 1: a lamp authored at three times white is how the engines this exists for
    // brighten a dark room, and the shader clamps each light's own add.
    float intensity{1.0f};

    // Where the falloff reaches zero, in world units. Past it the light adds
    // exactly nothing.
    float range{5.0f};

    // The light's height in the 2D lighting space, in world units.
    float height{0.5f};

    // Which sprites it reaches: those whose lightMask shares a bit with this.
    uint8_t layers{1};

    bool enabled{true};

    // A light an engine with lightmaps would have BAKED into the sprites that
    // do not move (Ethanon's static light on a static entity). It reaches every
    // sprite its layers reach, as any light does; only a sprite that asks for
    // Sprite2DLight::bakedEye treats it differently, seeing its highlight from
    // that sprite's own fixed eye instead of the frame's Light2DEye. Off, and
    // on every sprite that does not ask, it is the light it always was.
    bool baked{false};
};

// A 2D affine transform on texture coordinates.
//
// Scrolling rain and a flipbook flame are the same feature: the mesh never
// moves and the texture coordinates do. Without one, a sixteen-frame fire is
// sixteen meshes or sixteen textures, and rain is a scrolling vertex buffer.
//
// PER DRAW rather than per material, and that is the whole reason it is not
// simply three floats on a material asset. Twenty flames share one texture and
// one material and each is on its OWN frame, so the number has to travel with
// the draw. The push constant block is full at 128 bytes - the guaranteed
// minimum - so it travels as an index into a per-frame storage buffer instead,
// exactly as a skinned draw's joint matrices do.
//
// SLOT 0 IS ALWAYS THE IDENTITY and is written every frame whether anything
// asked for a transform or not. That is what lets the shader multiply
// unconditionally with no branch and no bounds check: a draw that never heard
// of this - the particle path builds `PushConstantData push{}` and touches
// nothing - reads slot 0 and gets its texture coordinates back unchanged.
struct UvTransform {
    // The two COLUMNS of the 2x2: xy is where U points, zw is where V points.
    // That order is not arbitrary - it is exactly what GLSL's mat2(x,y,z,w)
    // constructor takes, so the shader needs no transpose and cannot get one
    // wrong.
    glm::vec4 axes{1.0f, 0.0f, 0.0f, 1.0f};

    // xy is the translation. zw are PADDING AND MUST STAY: std430 starts every
    // vec4 on a sixteen-byte boundary, so a shorter entry here would leave the
    // array stride at 32 on the C++ side and 24 on the shader side, and each
    // transform after the first would read half of its neighbour.
    glm::vec4 offset{0.0f, 0.0f, 0.0f, 0.0f};
};

// One layout, two transports: the scene pass reads these out of a storage
// buffer and the cut-out depth pass takes one by value in its push constants.
// The size is asserted because that is the only thing keeping the two in step.
static_assert(sizeof(UvTransform) == 32, "UvTransform must match its std430 stride");

// Builds one from the three numbers a person authors.
//
// SCALE, then ROTATE, then TRANSLATE - the order KHR_texture_transform
// specifies, and the order Bevy's Affine2::from_scale_angle_translation
// composes in, so a material ported from either arrives looking the same
// instead of looking nearly the same.
//
// The columns are written out rather than built with glm::rotate and a matrix
// multiply because the whole thing is four multiplies, and because a reader
// checking this against the spec should be able to see the four numbers.
//
// The result goes to the GPU, so a number that is not finite is taken as the
// identity's (core/ShaderNumbers.hpp): the cosine of an infinite rotation is not
// a number, and nor is where the texture would then be read.
inline UvTransform MakeUvTransform(const glm::vec2& scale, float rotation,
                                   const glm::vec2& offset) {
    const float angle = ShaderNumbers::Finite(rotation, 0.0f);
    const float c = std::cos(angle);
    const float s = std::sin(angle);
    const glm::vec2 by(ShaderNumbers::Finite(scale.x, 1.0f), ShaderNumbers::Finite(scale.y, 1.0f));

    UvTransform out;
    // Column 0 is where U points, column 1 where V points.
    out.axes = glm::vec4(c * by.x, s * by.x, -s * by.y, c * by.y);
    out.offset = glm::vec4(ShaderNumbers::Finite(offset.x, 0.0f), ShaderNumbers::Finite(offset.y, 0.0f), 0.0f, 0.0f);
    return out;
}

// Where a draw's transform slot rides in its flags word.
//
// A deliberate crowding of a field documented as "per-draw switches, one bit
// each": the push constant block is exactly 128 bytes, the guaranteed minimum,
// with no thirteenth byte to put an index in - and a per-draw transform can
// only travel as a per-draw index.
//
// TWELVE BITS, ABOVE THE SWITCHES, and both halves of that matter. Starting at
// 8 leaves the whole low byte to switches, so packing a slot cannot disturb the
// unlit bit - which is exactly the bit both of the materials this feature was
// built for happen to set, and a scrolling surface that quietly became a lit
// one is not a bug anybody reports. Stopping at 12 leaves the sign bit alone,
// because the field is an int32_t and shifting into bit 31 is undefined.
//
// Here rather than beside PushConstantData because it is a protocol between
// three places - the draw loop, the gather and the shader - and only one of
// them can include a Vulkan header.
constexpr int32_t kUvSlotShift = 8;
constexpr int32_t kUvSlotMask = 0xFFF;

constexpr int32_t PackUvSlot(int32_t flags, int32_t slot) {
    return (flags & ~(kUvSlotMask << kUvSlotShift))
         | ((slot & kUvSlotMask) << kUvSlotShift);
}

constexpr int32_t UnpackUvSlot(int32_t flags) {
    return (flags >> kUvSlotShift) & kUvSlotMask;
}

// Which 2D light layers reach a sprite (MaterialComponent::Sprite2DLight), in
// the eight bits above the UV slot.
//
// The same word for the same reason: the record has no byte left. Bits 20 to
// 27, so it starts where the slot's twelve bits end and stops four bits short
// of the sign bit, which the slot's own comment above says must not be reached.
// A protocol with shader.frag's LIGHT_MASK_SHIFT, held to it by test_materials.
constexpr int32_t kLightMaskShift = 20;
constexpr int32_t kLightMaskBits = 0xFF;

constexpr int32_t PackLightMask(int32_t flags, uint8_t mask) {
    return (flags & ~(kLightMaskBits << kLightMaskShift))
         | ((static_cast<int32_t>(mask) & kLightMaskBits) << kLightMaskShift);
}

constexpr uint8_t UnpackLightMask(int32_t flags) {
    return static_cast<uint8_t>((flags >> kLightMaskShift) & kLightMaskBits);
}

// One surface of a model, re-materialised by the name the file gave it.
//
// A model is authored as several named surfaces and a game addresses them by
// those names: the same chassis is a player unit in teal and an enemy in rust,
// which is ONE model and a pair of lookups rather than two models. Without this
// the only ways to colour a team are to ship the model twice or to tint the
// whole thing, and tinting the whole thing takes the visor and the exhaust
// glow with it.
//
// Matched against MeshMaterial::name, which the importer carries through
// verbatim. A name that matches no surface is inert rather than an error - a
// model is allowed to not have the part being described, and a rig swapped for
// one with fewer pieces should not start logging every frame.
struct SurfaceOverride {
    std::string surface;

    // REPLACE the file's values rather than modulating them. A team colour is
    // not a tint of whatever the artist happened to paint; it is the answer.
    // The entity's own albedoColor still multiplies on top of this, which is
    // what keeps a hit flash working over a team-coloured unit.
    glm::vec4 albedoColor{1.0f, 1.0f, 1.0f, 1.0f};
    float roughness{0.5f};
    float metallic{0.0f};

    glm::vec3 emissiveColor{0.0f};
    float emissiveStrength{0.0f};
};

// The overrides one entity applies to its mesh's surfaces.
//
// A VECTOR AND A LINEAR SCAN, not a map. There are a handful of these per
// entity - four is a lot - and the comparison is against a short string that
// almost always differs in its first character or its length, which
// std::string::operator== checks before it looks at any bytes. A hash map would
// cost an allocation per entity and a hash of the name per section per frame to
// avoid a scan of four.
struct SurfaceOverridesComponent {
    std::vector<SurfaceOverride> overrides;

    const SurfaceOverride* Find(const std::string& surface) const {
        if (surface.empty()) return nullptr;
        for (const SurfaceOverride& entry : overrides) {
            if (entry.surface == surface) return &entry;
        }
        return nullptr;
    }
};

// What a highlight puts on a draw (card HS20, core/Highlight.hpp): a selected or hovered unit, tinted and glowing. RUNTIME ONLY, on purpose: it is in no scene, prefab,
// undo or save, the state hash does not read it (presentation writes it, the simulation never reads it), and a Stop or a load takes it with the entity. It is laid over
// the finished record in RenderSystem::BuildRecord, so what the game authored (material, surface overrides, sprite) is never written and comes back as it is.
struct HighlightComponent {
    glm::vec3 tint{1.0f, 1.0f, 1.0f};   // multiplies the drawn colour
    glm::vec3 glow{0.0f, 0.0f, 0.0f};   // light added, linear (above 1 blooms; a 2D sprite's colour is clamped to 1, core/Highlight.hpp)
};

// Whose unit a one-shot effect is, for the fog of war (script ABI 14.19's effects->setOwner; Effects::SetOwner from C++): a FogHider that does not show the owner does not show the effect either
// (core/VisionPresentation.hpp). On the effect's root. RUNTIME ONLY, as HighlightComponent: no scene, prefab, undo, save or checkpoint keeps it, the state hash does not read it, and no tick reads it.
struct FogOwnerComponent {
    entt::entity owner{entt::null};
    bool unseen{false};   // what the fog answered about the owner, the last time it could be asked: kept when the owner is gone, so the effect of a unit that dies unseen stays unseen
};

// The two ticks a drawn frame sits between.
//
// Add it to anything whose motion comes from the simulation and should look
// smooth at a tick rate below the frame rate. Leave it off scenery, off UI, and
// off anything a script moves per frame - those are already drawn where they
// are, and interpolating them would draw them one tick in the past.
//
// EVERYTHING HERE IS RUNTIME STATE and none of it is serialised. A scene that
// stored these would restore a half-finished slide between two ticks that no
// longer exist, and the first tick after a load overwrites all of it anyway.
struct InterpolatedTransformComponent {
    glm::vec3 previousPosition{0.0f};
    glm::vec3 previousRotation{0.0f};
    glm::vec3 previousScale{1.0f};

    // The simulation's authoritative transform, kept here because
    // TransformComponent holds the DRAWN one between ticks. A tick that read the
    // drawn value would make the world depend on the frame rate, which is what
    // the fixed tick exists to prevent.
    glm::vec3 currentPosition{0.0f};
    glm::vec3 currentRotation{0.0f};
    glm::vec3 currentScale{1.0f};

    // False until the entity has run one whole tick. Until then there is no
    // previous state to come from, and interpolating out of an uninitialised
    // one streaks the entity in from wherever that memory happened to point.
    bool captured{false};

    // TELEPORT AND CUT (card S17, step 3). Both are appended and both are off by default, so a game that sets neither is as it was;
    // every field above keeps its name and meaning (a game pokes `captured` and `previous*` directly).
    //
    // The distance, in world units, that one tick may move the entity before the move is a CUT and not a slide: when this is above
    // zero and the tick ended further from where it began than this, the entity is drawn at its new place from the frame after the
    // tick, with nothing in between. 0 is off. Measured on the position only (a half turn is not a jump), strictly greater than.
    float teleportDistance{0.0f};

    // InterpolationSystem::Snap asks for the cut here; the next EndTick makes it and clears it. Runtime state like the rest.
    bool snapPending{false};

    // Made by the engine, not by a person or a game (card S17, step 4): PhysicsSettings::interpolateDynamicBodies gives every dynamic
    // body one, marked here, and takes back the ones it made when the switch goes off or the body stops being eligible. Never saved
    // (the switch is what is saved), so a scene written while the switch is on carries no per-entity key for them. A component added
    // by hand, or authored in a scene, is not automatic and is never removed by the switch.
    bool automatic{false};

    // What Apply last drew, for the engine's own components only (card S17, review pass). The drawn pose sits in TransformComponent between ticks, and so does
    // anything written to it since: a gizmo or an inspector nudge, a reparent, the time-travel debugger's rewind. BeginTick compares the transform with this, bit
    // for bit, to tell the picture (put the world's pose back over it) from a write (keep it, as the world does with the switch off). Components made by hand
    // never read or write these, so they restore over whatever the frame left, as they always did.
    glm::vec3 drawnPosition{0.0f};
    glm::vec3 drawnRotation{0.0f};
    glm::vec3 drawnScale{1.0f};
    bool drawn{false};
};

// The camera's counterpart, for a game that moves its camera on the TICK.
//
// A camera is drawn from CameraComponent - position, yaw, pitch, and the
// projection - and not from its entity's transform, so interpolating the
// transform cannot smooth it. The only smooth camera used to be one moved per
// frame, which puts it outside the tick: a click resolved against it could not
// be replayed, and its transform (which StateHash reads) moved at the frame
// rate. Moved on the tick with this beside it, the camera is state like
// anything else and is still drawn between the last two ticks.
//
// Runtime-only, like InterpolatedTransformComponent: a game adds it to the
// camera it drives, and nothing saves it.
struct InterpolatedCameraComponent {
    struct Pose {
        glm::vec3 position{0.0f};
        float yaw{0.0f};   // degrees, as CameraComponent keeps them
        float pitch{0.0f};
        float fov{45.0f};
        float orthoHeight{10.0f};
    };

    Pose previous;
    Pose current;

    // False until the camera has run one whole tick, for the reason the
    // transform's flag gives: there is no previous pose to come from yet.
    bool captured{false};

    // Teleport and cut, as on InterpolatedTransformComponent (card S17, step 3): appended, off by default. The distance is measured
    // on the pose's position; yaw, pitch and the projection are not a jump.
    float teleportDistance{0.0f};
    bool snapPending{false};
};

struct MaterialComponent {
    glm::vec4 albedoColor{1.0f, 1.0f, 1.0f, 1.0f};

    // Emit the authored colour and skip lighting completely.
    //
    // For surfaces that are not surfaces: a 2D sprite, a flat-colour quad, a
    // UI panel in the world. Nothing about a lamp, a shadow or an environment
    // should reach one, and with this set nothing does.
    //
    // albedoColor is NOT clamped on this path, so a value above 1.0 stays above
    // 1.0 and reaches the bright pass. That is deliberate: it is how a flat
    // sprite flashes white when it is hit.
    //
    // The one exception is a material with sprite2D.enabled (below): that path
    // clamps its base to [0, 1], the way the fixed-point target of the engines
    // it exists for clamps one draw's output.
    bool unlit{false};
    float roughness{0.4f};
    float metallic{0.1f};
    float ao{1.0f};
    std::string albedoTexturePath;
    std::string normalTexturePath;

    // Occlusion, roughness and metallic, packed into one image the way glTF
    // packs them: R is ambient occlusion, G roughness, B metallic.
    //
    // One map rather than three because that is what an exporter writes and
    // what a material author paints - and because three bindings would be three
    // samplers and three descriptors for data that is one byte each. The
    // channels MULTIPLY the constants above rather than replacing them, so a
    // material can be authored rough overall and worn smooth in places, and a
    // material with no map here reads exactly as it did before it existed.
    //
    // Sampled as data, never as colour: these are numbers, and an sRGB decode
    // would bend every one of them.
    std::string ormTexturePath;

    // An additive map, sampled at the surface's own coordinates and added after
    // everything that multiplies the albedo. A baked light term that already
    // contains its surface's albedo is the motivating case: a 2D engine's
    // per-sprite lightmap, which is added on top of the sprite and is not dimmed
    // by the sprite's tint or the room's ambient.
    //
    // Colour data: decoded like the albedo, unless the scene is DisplayEncoded.
    // Read by the 2D sprite path only (sprite2D.enabled); every other path binds
    // it and never samples it. A material without one binds a 1x1 black
    // texture, so the add is the same arithmetic rather than a branch.
    //
    // Per entity, and deliberately not on MaterialAsset: an overlay is one
    // surface's own bake, so a shared asset carrying one would paint one
    // sprite's light onto every sprite using it - the argument uvScale makes
    // below for its own fields.
    std::string overlayTexturePath;

    // A gloss map: how much of a 2D light's specular highlight each texel
    // takes, per channel (Sprite2DLight::specularStrength, below). Ethanon's
    // <Gloss>, which its mainSpecular shaders multiply into the highlight
    // whole, so the rgb is kept rather than one channel of it.
    //
    // Data, never decoded: it is a multiplier, as the ORM map's channels are.
    // Read by the 2D sprite path only, and only while specularStrength is
    // above zero; every other path binds it and never samples it. A material
    // without one binds a 1x1 white texture, so specularStrength alone is a
    // uniform gloss rather than no highlight at all.
    //
    // Per entity and not on MaterialAsset, like the overlay: the port that
    // asked for it assigns one per sprite definition.
    std::string glossTexturePath;

    // Read every map above clamped to its edges, rather than with the wrap its
    // image was uploaded with.
    //
    // For a picture drawn ONCE, edge to edge: a 2D sprite. Bilinear filtering
    // samples up to half a texel past the border wherever a pixel centre falls
    // between texels - a sprite drawn magnified, or at a sub-pixel position -
    // and under repeat that half texel comes from the OPPOSITE edge of the
    // image. A claw whose arm leaves the picture on its left edge then draws a
    // thin line of arm down its right; a ground tile opaque along its bottom
    // row draws a dark line above its top. The 2D engines this path exists for
    // clamped every texture they loaded (Ethanon's GLES2 textures are
    // GL_CLAMP_TO_EDGE).
    //
    // A second sampler over the same image, never a second upload: a file is
    // one image in TextureRegistry whichever way a material reads it. Off, the
    // default, each map is read with its image's OWN sampler, so an image a
    // game uploaded clamped (UploadRGBA's address mode) stays clamped, and a
    // file keeps the repeat it was loaded with - which a tiled floor needs.
    //
    // Per entity and not on MaterialAsset, like the overlay: it describes how
    // this surface draws its picture, not the look an asset shares.
    bool clampToEdge{false};

    // A 2D sprite's light, carried in the unlit path's per-draw fields
    // (PushConstantData, whose layout is documented beside kSprite2D).
    // Meaningful only with `unlit`; the PBR path ignores it.
    //
    // With `enabled`, the sprite is drawn as
    //   base = clamp(albedo * albedoColor.rgb * ambient + overlay * overlayStrength, 0, 1)
    // which is how GLES2-era 2D engines draw a lit sprite's first pass: the
    // ambient multiplies the texel and the tint, and the baked overlay is added
    // after, undimmed by either. Then one clamped add per Light2DComponent whose
    // layers share a bit with lightMask (the formula is beside that component).
    struct Sprite2DLight {
        bool enabled{false};

        // Multiplies albedo x albedoColor before anything is added. Not folded
        // into albedoColor, because a light term (layers below) takes the tint
        // without the ambient: a lamp is not dimmed by the room it shines in.
        glm::vec3 ambient{1.0f};

        // This surface's height in the 2D lighting space, in world units. Not
        // the transform's z: in a 2D scene z is draw order, not geometry.
        float height{0.0f};

        // Which Light2DComponent layers reach it; 0 is none, and then the
        // shader neither samples the normal map nor walks the lights.
        uint8_t lightMask{0};

        // The normal map's green channel points DOWN the image (DirectX
        // convention), where the engine's y is up. Read only by the light term:
        // the normal map is sampled for nothing else on this path.
        bool normalYDown{false};

        // How much of the overlay is added. 1 is all of it.
        float overlayStrength{1.0f};

        // --- Standing up -----------------------------------------------------
        //
        // A sprite of something upright - a statue, a barrel, a pillar, a
        // character drawn from the side - lit as a plane standing on the
        // ground rather than lying on it. Ethanon lit its ET_VERTICAL entities
        // this way (pixelLightVS.cg verticalSprite_ppl, vPixelLight.cg): a row
        // higher up the image is HIGHER in the lighting space, not further up
        // the ground, and the face of the image looks towards the bottom of
        // the screen.
        //
        // It is the flat sprite's own lighting frame turned a quarter turn
        // about the world x axis, through the line y = verticalBaseY at the
        // surface's height, so the point and the normal turn together:
        //   P = (fragment x, verticalBaseY, height + (fragment y - verticalBaseY))
        //   N = (n.x, -n.z, n.y)   for n the flat sprite's normal (WorldNormal)
        // A flat texel then faces world -y, and only a light below the base
        // line reaches it; a texel painted facing image-up faces the sky.
        //
        // Heights rise one unit per world unit up the sprite, so a scaled
        // sprite stands as tall as it is drawn. Not turned about z: Ethanon
        // drew its vertical entities at angle 0, and the stand-up is only
        // meaningful for a sprite whose up is world +y (a mirror in x is fine).
        //
        // The light is added at full weight over a partly transparent texel in
        // the original (vPixelLight does not weight it by the texel's alpha);
        // that is BlendMode::Premultiplied's job, as it is for any sprite.
        bool vertical{false};

        // With `vertical`: the world y of the line the sprite stands on. Every
        // fragment is lit as if at this y, and the fragment at this y is at
        // `height`. Not necessarily the quad's bottom edge - Ethanon's pivot
        // put a barrel's base 14 pixels above it.
        float verticalBaseY{0.0f};

        // --- The specular highlight ----------------------------------------
        //
        // Blinn-Phong, per 2D light, as Ethanon's mainSpecular added it to the
        // light's diffuse term (hPixelLight.cg, vPixelLight.cg):
        //   H    = normalize(normalize(L - P) + normalize(Eye - P))
        //   spec = light.color * pow(saturate(dot(N, H)), specularPower)
        //          * gloss.rgb * specularStrength * albedo alpha * attenuation
        // summed with the diffuse term BEFORE the per-light clamp, so a light
        // behind the surface takes back some of its own highlight, as the
        // single clamped pass it reproduces did. Eye is the frame's
        // Light2DEye (core/Light2D.hpp), a point per light.
        //
        // The albedo's alpha is in the term, and the diffuse term alongside it
        // is still the one above, so a glossy sprite drawn as Ethanon drew
        // one - its whole light pass unweighted by alpha - is Premultiplied.
        //
        // light.color is colour x intensity (Light2DComponent). An engine whose
        // specular ignored a scene-wide light intensity, as Ethanon 0.7.12's
        // did, divides that intensity out of this strength.
        //
        // Zero is no highlight, and the shader then runs exactly the
        // arithmetic it ran before the highlight existed.
        float specularStrength{0.0f};

        // The Blinn exponent: higher is a smaller, sharper highlight. 50 is
        // what nearly every Ethanon entity carries. Must be above zero.
        float specularPower{50.0f};

        // --- A baked light's eye ---------------------------------------------
        //
        // Ethanon 0.7.12 drew the static lights on a static entity into a
        // lightmap once, when the scene loaded, and its highlight in that bake
        // was seen from an eye fixed to the ENTITY rather than to the camera
        // (ETHShaderManager::SetFakeEyePosition with drawToTarget): the eye
        // stayed where it was when the camera moved, and so did the highlight.
        //
        // With bakedEye, a light whose Light2DComponent::baked is set is seen
        // from
        //   Eye = (L.x, bakedEyeY, height + Light2DEye.height)
        // - the light's own x, a fixed world y, and the frame eye's height
        // above this sprite's `height` - and every other light from the
        // frame's Light2DEye as before. Read only with a highlight
        // (specularStrength above zero): the eye enters nothing else.
        //
        // bakedEyeY rides in the draw's skinJointCount as a float's bits, a
        // field only the skinned vertex path reads, and a draw is skinned only
        // when its skinPaletteBase is not -1, which a sprite's always is; a
        // skinned draw keeps its own and ignores this. Off, the draw writes
        // the bytes it always wrote.
        bool bakedEye{false};
        float bakedEyeY{0.0f};

        // --- The light pass's alpha test --------------------------------------
        //
        // Ethanon drew each light as its own One, One pass under Direct3D 9's
        // alpha test (ALPHAREF 1, GREATER), so a light whose pass came out with
        // an alpha of 1/255 or less added nothing at that texel - the highlight
        // included. The pass's alpha was the light's colour alpha, which it
        // held at 1, times everything else the pass multiplied
        // (hPixelLight.cg, vPixelLight.cg):
        //   flat, no highlight     a.tex * a.colour * facing * att * I * a.tex
        //   standing, no highlight a.tex * a.colour * facing * att * I
        //   with a highlight       a.tex * att * (a.colour * facing * I
        //                                         + shine * gloss.a * specularStrength * I)
        // where I is the frame's Light2DAlphaTest::intensity (the scene-wide
        // light intensity Ethanon kept apart from the colour, which a
        // Light2DComponent folds in) and a light's add is skipped when a is
        // below 1.5/255, the 8-bit value 1 rounded. Off, every light adds as
        // before.
        bool lightAlphaTest{false};

        // --- A light's own shadows ------------------------------------------
        //
        // Each light's add is multiplied by what of that light survives the
        // shadows it casts (Light2DShadowsComponent, core/Light2D.hpp) at the
        // fragment's world xy, as a shadow baked into Ethanon's lightmap took
        // away its own light and nothing else: the ambient, the overlay and
        // every other light are untouched. The whole add, highlight included,
        // after the alpha test above decides whether the light adds at all.
        // Off, and for a light that casts nothing, every light adds as before.
        bool lightShadows{false};

        bool operator==(const Sprite2DLight&) const = default;
    };
    Sprite2DLight sprite2D;

    // How much of the map's RED channel is believed, 0 to 1.
    //
    // Not decoration: glTF says of a metallic-roughness texture that "the red
    // and alpha channels are not specified and their values are ignored", and
    // exporters do write zero there. Read as occlusion, that zeroes the ambient
    // term for the whole surface - a valid file rendering pitch black wherever
    // no light directly reaches it.
    //
    // So the importer says whether the red channel came from an occlusion
    // texture or is just whatever was left in the image, and this is where it
    // says it. glTF's own formula, 1 + strength * (sampled - 1), makes zero
    // mean "ignore it" as the SAME arithmetic rather than a branch, the way a
    // fog density or an alpha cutoff of zero already does here.
    float occlusionStrength{1.0f};

    // When set, the fields above are driven by a shared .material asset and
    // MaterialSystem overwrites them every frame. Empty means the entity owns
    // its own values, which is how every material worked before assets existed.
    //
    // The values are still stored here rather than only in the asset, because
    // the renderer reads this component and should not have to know that assets
    // exist at all.
    std::string materialPath;

    // Rate-limits the "asset is missing" diagnostic to once per path change.
    // Opaque or blended.
    //
    // Alpha was authored everywhere and honoured nowhere: the inspector draws a
    // four-component albedo tint on every material, ParticleEmitterComponent's
    // endColor defaults to alpha zero, and shader.frag dutifully computes
    // albedoTex.a * push.albedoColor.a - which the scene pipeline then
    // discarded, because blendEnable was false and never overridden. The only
    // blended thing in the renderer was the editor grid.
    //
    // What that cost is not polish. It is a construction site that cannot fade
    // in, a build-placement ghost that cannot be tinted, glass, water, foliage,
    // smoke, and every fade-out in any game built on this.
    // Light this surface gives off on its own. Multiplied by emissiveStrength,
    // which is what lets it exceed 1.0 and therefore trip the bloom threshold -
    // a colour picker cannot express "brighter than white", so the intensity is
    // a separate number rather than a fourth channel nobody can drag.
    glm::vec3 emissiveColor{0.0f};
    float emissiveStrength{0.0f};

    // Where the surface glows (HK12): a picture, colour like the albedo, that the emission above is multiplied by, texel by texel, so that the glow is
    // texel x emissiveColor x emissiveStrength and nothing else. Read by LIT surfaces only, and it takes the overlay slot of the material set (no new
    // sampler): on a lit material that names both, this wins. An unlit material, a sprite included, ignores it, as does a draw made with a surface
    // shader (which owns its pixel and its overlay slot) and a surface of a mesh with several surfaces (which draws the file's maps). Per entity, like the
    // overlay, and not on a shared MaterialAsset. The scene shader samples it (PushConstantData::kEmissiveMapSampled, shader batch W6-1); shader blobs
    // built before that batch glow with the colour and strength alone.
    std::string emissiveTexturePath;

    // Names the map (empty takes it away). The FIRST map given to a surface whose emission would show nothing turns the colour white and the strength to
    // one, whichever of the two was zero, since a map beside a black emission shows nothing; a colour or strength already chosen is left alone, and so is
    // every later replacement. The editor's path box calls it.
    void AssignEmissiveMap(const std::string& path) {
        const bool first = emissiveTexturePath.empty() && !path.empty();
        emissiveTexturePath = path;
        if (!first) return;
        if (emissiveColor == glm::vec3(0.0f)) emissiveColor = glm::vec3(1.0f);
        if (emissiveStrength <= 0.0f) emissiveStrength = 1.0f;
    }

    // Blended soils on a ground mesh (HK11): four soil pictures mixed by a weight map, on ONE lit material of any mesh with a UV across it. When the
    // block is on, names a weight map and draws lit with the stock shader and no skin (RenderSystem::UsesSoilBlend), the five map slots of the material
    // set are the block's and not the five paths above: binding 0 the weight map, read as DATA (red is soil A's share, green B's, blue C's, alpha D's;
    // every texel's shares are divided by their sum, and all zero is soil A), bindings 1 to 4 the soils A to D, colour, read with repeat whatever
    // clampToEdge says. The normal map and the ORM are not read, so the normal is the geometric one and roughness and metallic come from the sliders;
    // overlay, gloss and the emissive map are ignored (the slots are taken), and so is the UV transform: the weight map is read at the mesh's own UV and
    // each soil at that UV times `scale`. A map saved without an alpha channel reads alpha 1 everywhere, which is a full share of soil D: paint D's share
    // into the alpha channel. A missing weight map file is white (an even mix of the four), a missing soil file the checkerboard, an unnamed soil white.
    // A cut-out (alphaCutoff) does not apply to a blended ground. Per entity and not on MaterialAsset. On a mesh with several surfaces the block does
    // nothing at all, since each surface draws its file's own maps. shader.frag samples it (core/SoilBlend.hpp is its CPU twin): the weight map at
    // level 0, half a texel inside, so a map with many more texels than the ground has pixels can shimmer seen from far.
    struct SoilBlend {
        bool enabled{false};
        std::string weightMapPath;
        std::string soilAPath;
        std::string soilBPath;
        std::string soilCPath;
        std::string soilDPath;

        // How many times each soil repeats across the mesh's 0 to 1 UV square. One number for all four; finite and above 0 (anything else draws as 1).
        float scale{1.0f};

        bool operator==(const SoilBlend&) const = default;
    };
    SoilBlend soilBlend;

    bool transparent{false};

    // How the blended pass composites a transparent surface: mixed over what is
    // behind it (Alpha), or added to it (Additive).
    //
    // Additive is how a glow is drawn - a halo, a spark, a portal - and for the
    // art such things are usually made of it is the only blend that works: an
    // RGB image on a black ground with no alpha channel at all, which alpha
    // blending draws as an opaque black square. Added, the black adds nothing
    // and the light adds light. It is what Godot's BLEND_MODE_ADD and Ethanon's
    // blendMode 1 mean, which is where the first art that needed it came from.
    //
    // Meaningless unless `transparent` is set, and deliberately so. Every place
    // that asks whether a surface is blended - the gather, the shadow passes -
    // already asks `transparent`, and a second way to be blended would be a
    // second question each of them could forget to ask.
    //
    // Premultiplied is the third: the shader multiplies its colour by its alpha
    // before the blend, and the pipeline composites One, OneMinusSrcAlpha. For
    // a draw that adds nothing after its base that is exactly Alpha. It exists
    // for a draw that does - a sprite whose light must be added at FULL weight
    // on a texel whose base is only partly opaque, which one straight-alpha draw
    // cannot express (Ethanon draws that light as a separate One, One pass).
    enum class BlendMode : uint8_t { Alpha, Additive, Premultiplied };
    BlendMode blend{BlendMode::Alpha};

    // Draws a blended surface with a depth bias toward the camera (HK10), so a mesh that lies ON another one - a decal that
    // follows the ground, a selection ring, a scorch mark - does not flicker against it. A bias and nothing else: the draw
    // ORDER is still RenderableComponent::sortLayer's, and the recipe for a decal is a layer below zero with this on.
    // Meaningless unless `transparent` is set (an opaque surface writes depth and fights with no one in the blended pass),
    // and off by default, when a surface is drawn by exactly the pipeline it was always drawn by. The bias itself is the
    // engine's (renderer/ScenePipelines.hpp).
    bool groundBias{false};

    // A game's own surface shader (HK9): the path of a compiled fragment shader written against
    // assets/shaders/surface_interface.glsl, or empty, when the surface is drawn by the engine's own. A draw that uses it
    // carries surfaceParams in its record where a lit draw carries the colour, the material factors and the emission (the
    // shader reads them as SURFACE_PARAM0 to 2), so the numbers above do not reach it and it owns every discard it makes;
    // shadows are still cast with alphaCutoff. A shader that cannot be used (a bad file, the compact scene set) leaves the
    // surface drawn as it would be with no shader. Per entity and not on a shared MaterialAsset, which MaterialSystem::Sync
    // copies over every frame.
    std::string surfaceShaderPath;
    std::array<glm::vec4, 3> surfaceParams{glm::vec4(0.0f), glm::vec4(0.0f), glm::vec4(0.0f)};

    // Discard any fragment whose alpha falls below this, and zero means do not.
    //
    // The other half of transparency, and the half most world content actually
    // wants: a leaf card, a chain-link fence, a grate is mostly holes with hard
    // edges, not a pane of glass. Without it those had to be marked
    // `transparent` and pushed through the blended pass, where they sort
    // against themselves - one leaf card in front of another composites in
    // whichever order the distance sort picked, and the result flickers as the
    // camera moves.
    //
    // A cutout surface stays OPAQUE: it writes depth, it needs no sorting, and
    // it costs one compare in the shader. Setting both this and `transparent`
    // is allowed and means what it says - blend what survives the cut - but it
    // is not what foliage wants.
    //
    // Zero as the off switch rather than a separate bool, the same way a fog
    // density of zero is how fog is turned off: the disabled path is then the
    // same arithmetic rather than a branch that can disagree with it.
    float alphaCutoff{0.0f};

    // --- The texture coordinate transform -----------------------------------
    //
    // Applied to EVERY map this material samples - albedo, normal and the
    // packed ORM - because they describe the same surface and sliding one off
    // the others is never what anybody meant.
    //
    // Scrolling rain and a flipbook flame are one feature seen twice: the mesh
    // stands still and the texture coordinates move. Without it a sixteen-frame
    // fire is sixteen meshes or sixteen textures, and rain is a vertex buffer
    // rewritten every frame.
    //
    // Composed as SCALE, then ROTATION, then OFFSET, which is the order glTF's
    // KHR_texture_transform specifies and the order every tool that authors one
    // uses. Written as three authored numbers rather than as the matrix they
    // become because "half the texture, a sixteenth along" is a thing a person
    // can type and a 2x2 is not.
    //
    // These are PER ENTITY and MaterialSystem deliberately does not copy them
    // off a shared asset: twenty flames share one material and each is on its
    // own frame, so a shared asset overwriting this every frame would lock them
    // together. The look is shared; the position in the animation is not.
    glm::vec2 uvScale{1.0f, 1.0f};

    // Radians, about the texture coordinate origin - the top-left corner, not
    // the middle of the image. Rotating about the centre is offset(0.5) then
    // rotate then offset(-0.5), which this can express and deliberately does
    // not do for you: guessing a pivot is how a decal ends up half a texture
    // away from where it was authored.
    float uvRotation{0.0f};

    glm::vec2 uvOffset{0.0f, 0.0f};

    // Where this material's transform landed in the frame's transform buffer.
    // Renderer scratch, rewritten every frame by MaterialSystem::GatherUvTransforms
    // and meaningless outside one - the same arrangement, for the same reason,
    // as SkinnedMeshComponent::paletteBase.
    //
    // ZERO IS THE IDENTITY SLOT, which is why zero is the default: a material
    // nothing gathered, or one gathered in a frame that ran out of slots, draws
    // untransformed rather than reading whatever the last frame left behind.
    int32_t uvSlot{0};

    // True when the three numbers above are not the identity, which is the only
    // question the gather asks and the only reason a material takes a slot at
    // all. A scene where nothing scrolls uploads one identity entry and stops.
    bool HasUvTransform() const {
        return uvScale != glm::vec2(1.0f, 1.0f) || uvRotation != 0.0f ||
               uvOffset != glm::vec2(0.0f, 0.0f);
    }

    bool warnedMissingAsset{false};
};

struct MeshComponent {
    std::string primitiveType{"Cube"};
    std::string filePath;
    uint32_t vertexCount{0};
    uint32_t indexCount{0};

    // Geometry the GAME built, under the key it uploaded it with.
    //
    // MeshRegistry::Upload and Replace are public and documented for exactly
    // this - terrain from a heightfield, fog, a debug overlay, a string of text
    // as glyph quads - and until this field there was no way to draw the
    // result. RenderableComponent::meshID is not authored: SyncResources
    // re-derives it every frame from primitiveType and filePath, so an id
    // written there by hand was overwritten on the next frame. A capability the
    // engine offered and could not reach.
    //
    // Resolved through Find rather than Acquire, because the geometry already
    // exists: the game uploaded it. A key naming nothing yet draws NOTHING on an
    // entity that has drawn nothing else (never the cube), keeps what was drawn
    // on one that switches keys, and is drawn on the first frame after it is
    // uploaded.
    //
    // Takes precedence over both fields above when set, so a component carrying
    // a key is unambiguous rather than a race between three answers.
    //
    // NOT PERSISTED, like importMaterialOnResolve below and for the same kind
    // of reason: the geometry behind a key exists only because something
    // uploaded it this session. A saved scene naming a key nothing has built
    // would resolve to nothing on load, which is worse than a scene that says
    // the entity has no mesh - so ComponentCodec writes the primitive and the
    // path and deliberately not this.
    //
    // `{}` here and on the two members below it is not decoration: a member with no default
    // initialiser that an aggregate initialiser leaves out draws -Wmissing-field-initializers,
    // and EnTT's emplace<T>(args...) aggregate-initialises, so every emplace of these types
    // that did not spell out every member warned (thirteen of them, in six files). With the
    // initialiser it neither warns nor changes anything: the layout, and what a member
    // left out is initialised to, are the same.
    std::string meshKey{};

    // Set when a user ASSIGNS a model, cleared as soon as the material behind
    // it has been copied onto this entity's MaterialComponent. Runtime state,
    // deliberately unpersisted - like AnimatorComponent::warnedMissing and the
    // particle pool.
    //
    // It exists because the two halves happen a frame apart: the assignment is
    // a drag in the inspector, and the file is not parsed until the next
    // SyncResources, so there is nothing to copy at the moment of the drop.
    //
    // And it is a one-shot rather than a standing rule, which is the important
    // part. Importing on every resolve would overwrite an edited material every
    // time the asset hot-reloaded, and re-importing on scene load would undo
    // every material anyone had ever tuned. A file's material is a starting
    // point offered once, not an authority.
    bool importMaterialOnResolve{false};
};

// ---- Level of detail (HK3) ----------------------------------------------------------------------------------------------------------------------
//
// A second mesh with a switch distance. Level 0 is the entity's own MeshComponent; each LodLevel is the mesh drawn from `distance` world units
// (camera to the centre of level 0's bounds) on. Only the DRAWN mesh changes: culling, picking, physics, the cascade fit and the entity's
// material all stay level 0's, so a level should roughly fill the same box.
struct LodLevel {
    std::string filePath;
    float distance{0.0f};

    // Drawn as a rigid mesh, with no joint matrices and no slot in the joint palette (step 4): for a unit too far away to see move. The file's vertices are drawn
    // as loaded, so use a static mesh: a skinned glTF is drawn without its rest pose.
    bool unskinned{false};
};

struct LodComponent {
    std::vector<LodLevel> levels;

    // How much nearer than a level's distance the camera must come before it goes back down, as a fraction of it: 0.1 comes back at 90% of
    // the distance, so a unit standing on a boundary does not flicker between two meshes.
    float hysteresis{0.1f};
};

// RUNTIME: what the levels resolved to (RenderSystem::SyncResources) and which one Lod::Update chose this frame. Never serialised and never
// hashed; present only while the entity has a LodComponent with levels.
struct LodStateComponent {
    struct Level {
        float distance{0.0f};
        uint32_t meshID{0};
        bool unskinned{false};
    };

    // The levels whose files loaded (and, on a rigged unit, share its rig), nearest switch distance first.
    std::vector<Level> levels;

    // What `levels` was resolved from, as RenderableComponent::resourceSignature is for the entity's own mesh. Zero is never resolved.
    uint64_t signature{0};

    // 0 is the entity's own mesh, k is levels[k - 1].
    uint32_t level{0};

    // The level being drawn, or nullptr for the entity's own mesh.
    const Level* Current() const {
        return (level > 0 && level <= levels.size()) ? &levels[level - 1] : nullptr;
    }
};

struct RenderableComponent {
    // What the ids below were last resolved from: the mesh and texture paths,
    // and the registries' generation counters.
    //
    // Resolving them means three hash-map lookups, each of which builds its key
    // by concatenating strings - a heap allocation per entity per lookup, every
    // frame, to re-derive an answer that changes when someone edits a path and
    // at no other time. At a thousand entities that was three thousand
    // allocations a frame and five milliseconds.
    //
    // Zero means never resolved. That is a reserved value the signature is
    // guaranteed not to produce rather than one it is merely unlikely to, so
    // there is no flag beside it.
    uint64_t resourceSignature{0};

    uint32_t meshID{0};
    uint32_t materialID{0};

    // Resolved from MaterialComponent's texture paths by
    // RenderSystem::SyncResources. Default to the built-in white albedo, flat
    // normal and neutral ORM, so an untextured material needs no special case.
    //
    // The literals match the order TextureRegistry uploads its built-ins in,
    // which is fragile and is why SyncResources overwrites these three and the
    // overlay and gloss below - all five - from the registry on the first
    // resolve rather than trusting them.
    uint32_t albedoTextureID{0};
    uint32_t normalTextureID{1};
    uint32_t ormTextureID{2};

    // The additive overlay (MaterialComponent::overlayTexturePath), 1x1 black
    // when the material names none. A lit material with an emissive map puts
    // that map here instead (MaterialComponent::emissiveTexturePath). The literal is TextureRegistry's fifth
    // built-in, uploaded after the checker so the three above did not move.
    uint32_t overlayTextureID{4};

    // The gloss map (MaterialComponent::glossTexturePath), 1x1 white when the
    // material names none. The literal is TextureRegistry's first built-in,
    // the white albedo; white is 1 in every channel whatever its colour space.
    uint32_t glossTextureID{0};

    // SurfaceShaders' id of the material's own shader (MaterialComponent::surfaceShaderPath), as the sync built it: 0 for
    // none, or for one that could not be built. Never saved.
    uint32_t surfaceShaderID{0};

    // Whether the overlay slot above holds the material's emissive map (HK12), as the sync found: it is the record's kEmissiveMap switch, so that the
    // switch and the picture it reads can never disagree for a frame. Never saved.
    bool emissiveMapped{false};

    // Whether the five map slots above hold the material's soil blend (HK11), as the sync found: it is the record's kSoilBlend switch, so that the
    // switch and the pictures it reads can never disagree for a frame. Never saved.
    bool soilBlended{false};

    bool isVisible{true};
    bool castsShadow{true};

    // Local-space bounds of the resolved mesh, refreshed by
    // RenderSystem::SyncMeshes. Picking uses these so selection matches the
    // geometry actually drawn instead of assuming a unit cube.
    glm::vec3 localBoundsMin{-0.5f};
    glm::vec3 localBoundsMax{0.5f};

    // Which bound environment lights this object, resolved once per frame from
    // the scene's reflection probes. Zero is the scene-wide environment, which
    // is what everything gets when there are no probes - so a scene without
    // them behaves exactly as it did.
    int32_t probeSlot{0};

    // Draw order among surfaces the depth buffer cannot separate.
    //
    // The renderer submits opaque geometry in whatever order the registry hands
    // it over and lets depth decide the rest, which is correct for solids and
    // decides NOTHING for coplanar quads - a 2D game is made of those, and
    // Godot orders them by child index. This is that index.
    //
    // Ascending: a higher key is submitted later, and the depth compare is
    // lessOrEqual, so at EQUAL depth the later fragment replaces the earlier
    // one and the higher key ends up on top.
    //
    // The limit, stated rather than discovered: it decides TIES. It cannot pull
    // a surface in front of geometry that is genuinely nearer, because the
    // depth test still runs. For flat quads sharing a plane that is the whole
    // problem; for anything else it is not a layering system.
    //
    // Zero is "no opinion", which is what every scene on disk holds - and when
    // every key is zero the sort is skipped entirely rather than performed and
    // found to be a no-op.
    int32_t sortKey{0};

    // The SORTING LAYER (S15): a draw in a higher layer is submitted after every
    // draw in a lower one, and it is the FIRST key of both passes. A higher layer
    // is drawn later, which is to say on top.
    //
    // In the BLENDED pass, where unlit 2D sprites live, it overrules depth: a
    // blended draw does not write depth, so draw order is the picture, and a
    // layer is what lets a HUD strip or a foreground fringe sit over a sprite
    // that is nearer the camera. In the OPAQUE pass it is only a submission
    // order: the depth test still runs, so a layer cannot pull an opaque quad in
    // front of nearer opaque geometry, and an opaque cut-out in front still
    // hides a blended sprite whatever its layer. Named so that it cannot be
    // taken for CollisionLayer or a Light2D layer mask.
    //
    // Zero is every scene's value today, and with every layer zero (and no
    // ySort below) the order of both passes is exactly what it was.
    int32_t sortLayer{0};

    // Y-SORT (S15): within its layer, depth and sortKey, a draw whose origin is
    // LOWER in the world (a smaller y) is drawn later, so a character walking
    // down the screen passes in front of the tree it was behind. Filled at the
    // gather from the world matrix, so no system writes sortKey every frame.
    // World y, not camera-relative: a camera not looking along z is already
    // ordered by depth. A draw without ySort ranks as farthest among the draws
    // that tie on layer, depth and sortKey.
    bool ySort{false};

    // Added to the origin's y before the comparison, in world units. A sprite's
    // origin is the centre of its quad; the line it stands on is below it.
    float ySortOffset{0.0f};

    // HP2: the layers this is on, a bit set. Bit 0 by default, which every camera's default mask draws. A camera whose mask shares no bit with it does not draw it;
    // the shadow it casts is not filtered (castsShadow is the switch for that).
    uint32_t renderLayers{kDefaultRenderLayer};
};

// The entity's NAME, and the only one it has: a display string the hierarchy panel draws and a
// game finds an entity by (EntityLookup::FindByName). Not unique, and not in the state hash: it is
// authored data, so a game that renames at run time and looks up by name registers a
// StateHash contributor for it (core/StateHash.hpp says so).
struct TagComponent {
    std::string tag;
};

// The groups an entity belongs to: short names a game uses to say "every enemy" or "the doors"
// (EntityLookup::FindInGroup, the script ABI's lookup block). Authored data - it is in the scene
// file, a prefab, an editor duplicate and every undo step - and STATE, too: a script reads it on
// the next tick, so it is in the state hash (core/StateHash.cpp).
//
// THE INVARIANT: `names` is sorted ascending by byte order, has no repeats and no empty name.
// Every mutator here keeps it, the codec's writer writes it and its reader restores it (a scene
// edited by hand, or merged, can carry 'b', 'a', 'b'), and the hash fold and the lookup rely on it,
// so insertion order is never state. A game that edits `names` directly calls normalise() after.
// An entity with no groups has no GroupsComponent at all (the last remove takes it away), so "no
// groups" has one spelling in a file and in the hash.
struct GroupsComponent {
    std::vector<std::string> names;

    // Sorts, drops repeats and drops empty names.
    void normalise() {
        names.erase(std::remove_if(names.begin(), names.end(),
                                   [](const std::string& name) { return name.empty(); }),
                    names.end());
        std::sort(names.begin(), names.end());
        names.erase(std::unique(names.begin(), names.end()), names.end());
    }

    // A scan, not a binary search: an entity has a handful of groups, and a lookup that stays right
    // for a component a game filled in directly and did not normalise is worth more than the
    // comparisons it saves.
    bool has(std::string_view name) const {
        return std::any_of(names.begin(), names.end(),
                           [name](const std::string& entry) { return std::string_view(entry) == name; });
    }

    // True when the name was not there and now is. The empty name is no group.
    bool add(std::string_view name) {
        if (name.empty()) return false;
        const auto at = std::lower_bound(names.begin(), names.end(), name,
                                         [](const std::string& entry, std::string_view wanted) {
                                             return std::string_view(entry) < wanted;
                                         });
        if (at != names.end() && std::string_view(*at) == name) return false;
        names.insert(at, std::string(name));
        return true;
    }

    // True when the name was there and is gone.
    bool remove(std::string_view name) {
        const auto at = std::lower_bound(names.begin(), names.end(), name,
                                         [](const std::string& entry, std::string_view wanted) {
                                             return std::string_view(entry) < wanted;
                                         });
        if (at == names.end() || std::string_view(*at) != name) return false;
        names.erase(at);
        return true;
    }
};

// A stable identity for an entity: a number that names it across a save, a rollback and
// a replay made in another process, which its EnTT handle does not (handles are
// recycled, and the index a slot is reused at depends on the registry's history).
//
// OPT-IN PER REGISTRY, and not set here: EntityIds (core/EntityIds.hpp) owns the
// counter, the lookup and the rule for when an entity gets one. 0 means none. Written
// to a scene by SceneSerializer as the entity's "Id" and not by ComponentCodec, so a
// prefab, a duplicate and a game's own codec never carry one entity's identity to
// another.
struct IdComponent {
    uint64_t value{0};
};

// =========================================================================
// NEW SUB-SYSTEM COMPONENTS
// =========================================================================

struct RigidBodyComponent {
    glm::vec3 velocity{0.0f, 0.0f, 0.0f};
    float mass{1.0f};
    bool isKinematic{false};
    bool useGravity{true};

    // How much of the approach speed comes back as bounce, and how hard it is
    // to slide. These were one pair of constants for the entire world, so a
    // rubber ball and a wooden crate behaved identically - which is not a
    // tuning problem, it is the absence of the setting.
    //
    // 0 is dead, 1 bounces forever. Above 1 gains energy every impact and
    // shakes the scene apart, so the solver clamps.
    float restitution{0.3f};

    // 0 is ice. There is no upper bound in principle - rubber on rubber is
    // above 1 - but the solver clamps to something sane rather than letting a
    // typo stop a body dead.
    float friction{0.4f};

    // Bleeds off speed with no contact involved: air resistance, near enough.
    // Zero is a vacuum, which is what this used to be, and is why a nudged
    // body drifted forever.
    float linearDamping{0.0f};

    // Radians per second about each world axis. Nothing rotated at all before
    // this: a crate dropped on its corner landed flat, a ball never rolled,
    // and a hit off the centre of mass pushed a body without turning it.
    glm::vec3 angularVelocity{0.0f};

    float angularDamping{0.05f};

    // Locks rotation. A character or a camera boom wants to be pushed around
    // without ever tipping over, and the alternative - an enormous inertia -
    // is a number nobody can pick correctly.
    bool freezeRotation{false};

    // Per-axis locks, in WORLD axes: a locked axis is one this body neither
    // moves along (lockPosition) nor turns about (lockRotation), whatever hits
    // it. freezeRotation is lockRotation on all three, kept because scenes and
    // the inspector already say it.
    //
    // The case that asked for them is a 2D game on this 3D solver, where every
    // body must stay in its plane and turn about z only. Unlocked, a resting
    // crate in the Magic Portals spike left its plane by 30 px in a minute; and
    // freezing ALL rotation, which held a capsule at exactly z = 0, would stop a
    // crate from rolling.
    //
    // Dynamic bodies only. A kinematic body is moved by code and a collider
    // with no rigid body is not moved at all, so neither reads these.
    //
    // A lock holds a body where it IS. It zeroes motion along the axis; it does
    // not return the body to a plane it has already left, so lock from creation.
    glm::bvec3 lockPosition{false};
    glm::bvec3 lockRotation{false};

    // ---- Sleeping ----
    //
    // A body that has been still for long enough stops being simulated: no
    // gravity, no integration, no impulses, and it stands in as immovable for
    // whatever is still awake. Every settled crate in a level was costing a
    // full solve per step to compute the same answer it computed last step, and
    // in a scene made mostly of settled crates that is nearly all of the cost.
    //
    // Turn it off for a body that must keep responding to something the solver
    // cannot see - a script reading its position every frame, say - though a
    // script that WRITES velocity or position wakes it anyway.
    bool allowSleep{true};

    // ---- Integrate after the solve ----
    //
    // Box2D's order of a step for THIS body: gravity and damping, then the
    // contact and joint solve, THEN the move.
    //
    // The engine integrates first. A body is moved by the velocity it carried
    // into the step and the solver then takes the approach out of what it found,
    // so a contact acts one step late - and the coarser the step, the later. What
    // that costs depends on the scene, and it was measured in a game, not by the
    // engine's own tests: Magic Portals' 30 u rolling stone, off a 14 degree prism
    // at that game's 1/30 s step, creeps at 0.28 u a frame under this order where
    // the original, stepped by Box2D, gives 1.05, and at 1.00 with its body moved
    // after the solve. A 0.5 m ball on the same slope in the engine's tests rolls
    // as far either way (0.0002 m apart in a second), so how much there is to gain
    // is a measurement to make in the scene that needs it. That is the engine's
    // order for every body and it stays so: this is an opt-in for the body that
    // has to match a world stepped the other way, and a scene that never sets it
    // is moved, to the bit, as it always was.
    //
    // Set, the body still gets its gravity, its damping and its axis locks where
    // it always did, but its rotation and position are advanced after the
    // velocity solve, from the velocity and spin the solve left it - so a body
    // pressed against a surface is moved by what the surface let it keep. A
    // body that touches nothing and hangs from nothing is moved by exactly the
    // arithmetic it would be unset, in the same step.
    //
    // What it does not do:
    //  * It is ignored when the scene's PhysicsSettings turn the world ground
    //    plane on. That plane is resolved inside the integrate loop, against the
    //    position the loop has just written, so the move cannot wait for the
    //    solve.
    //  * It is ignored by a kinematic body, which code moves, and a sleeping body
    //    is skipped altogether: a body woken by an impact on this very step has
    //    already missed this step's move, flagged or not, and is moved from the
    //    next.
    //  * It says nothing about the OTHER side of a contact. The contact is found
    //    from where each body stands when the solve begins: a flagged body has
    //    not moved yet, an unflagged one has. A pair meant to behave as Box2D's
    //    wants the flag on both sides.
    //  * The contacts the step reports, and the joint position correction that
    //    precedes the solve, see a flagged body where the step began.
    bool integrateAfterSolve{false};

    // Runtime state, deliberately not serialised. A scene loads with everything
    // awake and settles again within the sleep time (PhysicsSettings::solver.sleepTime);
    // storing the flag would mean a scene could be saved with a body asleep in mid-air.
    bool isSleeping{false};

    // How long this body has been below the sleep thresholds.
    float sleepTimer{0.0f};

    // Where it was when it fell asleep, in the SAME space the transform stores
    // (local to the parent). Compared each step so that moving a sleeping body
    // - an editor gizmo, a script, a debugger scrub - wakes it instead of
    // leaving it hanging wherever it was put.
    glm::vec3 sleepPosition{0.0f};

    // Whether the velocity the LAST solve left this body was at or over the sleep thresholds. Written by PhysicsSystem at the top of each
    // step, before gravity is added to the velocity, and read by the contact wake rule: by the time contacts are found this step's own
    // gravity (0.16 m/s at 60 Hz, over the 0.05 m/s threshold) is in the velocity, so a body at rest looked like a moving one, and two
    // bodies in contact - a stack, two crates side by side - held each other awake for ever. Runtime state, not serialised, not hashed.
    bool stirringAtStepStart{false};

    // ---- Gravity scale and speed limits (S2) ----
    //
    // OPT-IN, all three at the value that does nothing, and a scene that never sets one steps, saves and hashes exactly as it did: the arithmetic
    // is guarded by the default (`!= 1.0f`, `> 0`), so a body at the defaults executes no multiply and no clamp, and the three are folded into
    // the state hash, and written to a scene file, only when one of them is not the default.
    //
    // gravityScale multiplies the scene's gravity for THIS body: 0.5 floats, 0 hovers, negative rises, 3 is a fast fall. It is the whole of a
    // "fall multiplier": game code that switches it at the apex writes it at run time, which is why it is hashed. A body whose scale is above 1 is
    // also given the larger rest thresholds a stronger pull needs (the bounce threshold and the ground plane's rest speed are scaled by the
    // larger of the pair's scales when it is above 1), or it would hop in place for ever: its own approach per step, s |g| dt, passes the
    // threshold, 2 |g| dt, for s above 2 (PhysicsSystem.cpp, and ARCHITECTURE.md 7b). A scale of 0 or below leaves the thresholds as they are.
    float gravityScale{1.0f};

    // Metres per second, 0 = off. The length of the velocity vector is held to this after gravity and the axis locks and before the body is
    // moved (and, for a body that integrates after the solve, on the velocity the solve left it, Box2D's order). Not a physical law, a game's
    // tuning: terminal speed of a bullet, of a thrown crate.
    float maxLinearSpeed{0.0f};

    // Metres per second, 0 = off. The component of the velocity ALONG the scene's gravity (towards where it pulls) is held to this: a terminal
    // velocity that leaves the sideways speed alone, and does not touch a body that is rising (a negative gravityScale, or thrown up). Measured
    // along the normalised scene gravity; with no gravity there is no fall and no clamp.
    float maxFallSpeed{0.0f};

    // The preset a 2D game on this 3D solver wants (Magic Portals' kPlaneLockPosition and kPlaneLockRotation): the body neither moves along `axis`
    // nor turns about the other two. axis 2 (z, the default) is the usual side-on plane, axis 1 a top-down one. An axis outside 0..2 changes nothing and
    // returns false. A lock holds a body where it IS: it does not return a body to the plane it has left, so apply it at creation.
    static bool LockToPlane(RigidBodyComponent& body, int axis = 2) {
        if (axis < 0 || axis > 2) return false;
        for (int i = 0; i < 3; ++i) {
            body.lockPosition[i] = (i == axis);
            body.lockRotation[i] = (i != axis);
        }
        return true;
    }
};

// ---- The kinematic character controller (S2) ----
//
// The authored half of a character that is MOVED, not simulated: an unparented entity with a kinematic RigidBodyComponent and a capsule, box or sphere
// collider, moved once per game tick by CharacterController::Move (core/CharacterController.hpp), which collides and slides it against the world through
// the shape-cast layer (X1) and writes its velocity as displacement over the tick so riders and crates feel it as they feel MoveKinematic. The fields
// below are scene data (the codec's "CharacterController" object); `state` is runtime, never serialised, and reset by Stop, load and undo like a
// sleeping flag, and it IS hashed (core/StateHash.cpp, only for an entity that carries the component) because game code reads it on a later tick.
struct CharacterControllerComponent {
    // The direction "up" is, unit-ish (normalised where it is used; a zero or non-finite vector is +Y). A 2D side-on game leaves it +Y.
    glm::vec3 up{0.0f, 1.0f, 0.0f};

    // A surface whose normal is within this angle of up is a FLOOR (walkable); steeper is a wall, and a normal facing down within it is a ceiling.
    // 46 and not 45: a 45 degree tile's normal has dot 0.7071 and cos(45) is the same number to the last bit or not, so a limit of exactly 45 lets
    // rounding decide whether a 45 degree tile is walkable. Held to 0..89 where it is used (the inspector clamps it too).
    float maxSlopeDegrees{46.0f};

    // The tallest step it walks up, metres. 0 = off (the 2D default); the 3D creation preset sets 0.3.
    float stepHeight{0.0f};

    // The gap kept between the collider and what it touches, metres: the shape is cast `skinWidth` fatter than it is, so the character floats this far
    // above its floor and from its walls and the cast never starts in contact. Also the band the controller calls resting (its own, not the scene's).
    float skinWidth{0.02f};

    // How far below the feet a grounded character looks for floor to stay on when it walks off a slope or a lip: it is dropped onto a floor within it (and
    // within the slope limit) instead of leaving the ground for a tick. Not applied while the character is moving up (a jump).
    float snapDistance{0.1f};

    // The most times one Move re-aims its motion along a surface it has hit (1..16). The floor is one of them: a walker whose velocity presses it into the floor every tick (gravity added by
    // the game) spends a slide on the floor each Move, so 1 leaves it none for a wall and 2 is the least that walks (with constantSpeedOnSlope off; with it on, the default, a grounded walker
    // is not pressed into the floor by its walk and 1 walks, a tick late); the default 4 leaves room for a wall, a corner and a step.
    int maxSlides{4};

    // An idle walker (no horizontal input) on a floor within the limit is held where it stands and gets no downhill component.
    bool stopOnSlope{true};

    // On a floor within the limit the horizontal input is carried along the floor, at the same speed as on the flat, up a slope and down it. A downward vertical wish (the game's gravity,
    // pressing the character into the floor) is taken out of the walk and not added to it: the floor takes it out, and the fall along a downhill slope comes back in the velocity a game
    // carries as its vertical speed, so adding it counted it twice.
    bool constantSpeedOnSlope{true};

    // A rider is carried by the unparented floor it stands on (a moving or turning platform), tracked in the floor's own frame.
    bool inheritPlatformVelocity{true};

    // > 0: a dynamic body the walker runs into receives an impulse of pushImpulse x (the speed it closes at) along minus the hit normal, once per hit, at the
    // contact point. The unit is a mass, kilograms: the weight of the shove. 0 = crates are plain obstacles.
    float pushImpulse{0.0f};

    struct State {
        bool grounded{false};
        bool onWall{false};
        bool onCeiling{false};

        // The surface normals of the last Move (a floor's within the slope limit, the most vertical wall touched), zero where there was none.
        glm::vec3 floorNormal{0.0f};
        glm::vec3 wallNormal{0.0f};

        // OUTPUT: how the floor moved under the character over the last Move, as a velocity (the carry / the tick). For a launch that inherits it, a camera.
        glm::vec3 floorVelocity{0.0f};

        // What it stands on, and where: the character's position in the unparented floor's own frame at the end of the last Move, and the floor's pose (position,
        // rotation, scale) at that time, so that a floor that did not move carries nothing, exactly. entt::null when not grounded on something that can carry.
        entt::entity floorEntity{entt::null};
        glm::vec3 floorLocalPoint{0.0f};
        glm::vec3 floorPosition{0.0f};
        glm::vec3 floorRotation{0.0f};
        glm::vec3 floorScale{1.0f};

        // Where the character was at the end of the last Move: a character found anywhere else at the start of the next (a teleport, an edit) is not carried to where the floor point
        // it remembers has gone.
        glm::vec3 lastPosition{0.0f};

        // Moves since it last stood on a floor: 0 while grounded, counting up while it is not (saturating), for coyote time.
        uint32_t ticksSinceGrounded{0};
    };
    State state;
};

// The surface a collider presents when it has no rigid body: level geometry.
//
// A RigidBodyComponent carries its own friction and restitution, and on an
// entity that has one THAT is the material - this component is then ignored,
// so there is never a question of which of the two applies. A collider with no
// rigid body used to take the solver's default friction and restitution (solver.defaultFriction
// and solver.defaultRestitution, 0.4 and 0.3) with no way to say
// otherwise, so every floor in a level returned 0.3 of each landing (restitution
// combines as the larger of the two) and gripped at the geometric mean with 0.4.
// A game whose floors do not bounce could not be built.
//
// The defaults ARE those constants, so an absent component and a default one
// make the same world, bit for bit.
struct PhysicsMaterialComponent {
    float friction{0.4f};
    float restitution{0.3f};

    // What the collider is made of (HP14, core/SurfaceId.hpp; 0 is "default"). Read for ANY collider, a rigid body or not, and hashed by nothing: queries, casts, contacts and
    // projectile hits carry it, and a SurfaceTable says what it means.
    SurfaceId surface{kDefaultSurface};
};

// Collision layers.
//
// Without them everything collides with everything, which is not a tuning
// problem but a design ceiling: a bullet cannot ignore the thing that fired it,
// a camera boom cannot pass through the player, and a trigger volume meant for
// the player fires on every crate that touches it.
//
// A bitmask pair rather than a matrix: `layer` is what this collider IS, and
// `collidesWith` is what it will talk to. Both sides must agree before a pair
// is tested, so making something invisible to a category is one edit rather
// than one per counterpart.
namespace CollisionLayer {
inline constexpr uint32_t kDefault = 1u << 0;
inline constexpr uint32_t kAll = 0xFFFFFFFFu;
} // namespace CollisionLayer

struct BoxColliderComponent {
    glm::vec3 size{1.0f, 1.0f, 1.0f};

    // Offset from the entity's origin, in local space.
    //
    // Without this a collider is nailed to the origin of whatever it is
    // attached to, so a character whose mesh has its pivot at the feet cannot
    // have a body around its chest, and a door cannot have its collider on its
    // hinge side. Every workaround involves an extra child entity.
    glm::vec3 center{0.0f};

    bool isTrigger{false};
    uint32_t layer{CollisionLayer::kDefault};
    uint32_t collidesWith{CollisionLayer::kAll};
};

struct SphereColliderComponent {
    float radius{0.5f};
    glm::vec3 center{0.0f};
    bool isTrigger{false};
    uint32_t layer{CollisionLayer::kDefault};
    uint32_t collidesWith{CollisionLayer::kAll};
};

// A segment with a radius, standing along the entity's local Y.
//
// The shape a character wants, and the reason it is worth a third collider
// rather than a tuned one of the first two. A box catches on every seam it walks
// over, because the corner of a box meeting the corner of the floor tile in
// front of it is a real collision and the solver is right to stop it. A sphere
// solves that and rolls off everything instead. A capsule slides up small steps
// and stands where it is put, and neither of the other two can be made to do
// that by tuning.
//
// Also, and less obviously: a sphere of zero segment length IS a capsule, so
// giving the solver capsules means sphere-versus-sphere and
// sphere-versus-capsule stop being separate tests that can disagree.
struct CapsuleColliderComponent {
    float radius{0.5f};

    // TOTAL height, caps included, so a capsule of height 2 and radius 0.5 is
    // two units tall - the number an author measures against a doorway. The
    // straight section is height - 2 * radius, and a height below twice the
    // radius is simply a sphere rather than an error.
    float height{2.0f};

    glm::vec3 center{0.0f};
    bool isTrigger{false};
    uint32_t layer{CollisionLayer::kDefault};
    uint32_t collidesWith{CollisionLayer::kAll};
};

// SEVERAL SHAPES ON ONE BODY (HP12, core/CompoundCollider.hpp). A table with a top and four legs, a ship's hull, an L-shaped crate: one RigidBody, one velocity, mass and inertia summed
// from the parts. Used only when the entity has no other collider (Box, Capsule, Sphere, Hull, Heightfield, Mesh and Tilemap all win), and at most
// CompoundCollider::kMaxParts parts of it.
struct ColliderPart {
    enum class Shape : uint32_t { Box = 0, Sphere = 1, Capsule = 2 };
    Shape shape{Shape::Box};

    glm::vec3 center{0.0f};   // in the entity's local space
    glm::vec3 rotation{0.0f}; // Euler radians, the transform's convention; a capsule stands along the part's local Y
    glm::vec3 size{1.0f};     // Box: full extents
    float radius{0.5f};       // Sphere and Capsule
    float height{2.0f};       // Capsule: total, caps included

    bool isTrigger{false};
    uint32_t layer{CollisionLayer::kDefault};
    uint32_t collidesWith{CollisionLayer::kAll};

    // What this part is made of (HP14, core/SurfaceId.hpp); 0 is the entity's (PhysicsMaterialComponent).
    SurfaceId surface{kDefaultSurface};
};

struct CompoundColliderComponent {
    std::vector<ColliderPart> parts;
};

// A constraint holding this body to another, or to a point in the world.
//
// The gap this closes was named in the README: nothing held one body to
// another, so a door, a rope bridge, a ragdoll limb and a suspension arm all
// had to be faked by a script writing transforms - which is not a physical
// object, it is a body that ignores everything it touches.
//
// ONE joint per entity, which is what EnTT gives and is also the right shape
// for the things people build: a rope of N links is N entities each held to the
// one before it, and a ragdoll is a bone held to its parent. A mechanism that
// genuinely needs two constraints on one body needs a second entity, and that
// is a limitation rather than a design.
//
struct JointComponent {
    enum class Type : uint32_t {
        // The two anchors must coincide, and nothing rotational is constrained:
        // a ragdoll shoulder, a pendulum free to spin as it swings.
        Point = 0,

        // The two anchors must stay `distance` apart. Everything perpendicular
        // to the line is left alone, which is what lets a pendulum swing rather
        // than hang rigid.
        Distance = 1,

        // Point, plus the two rotational degrees of freedom that are not the
        // axis. A door, a wheel, a lid.
        Hinge = 2,

        // Point, plus ALL THREE rotational degrees of freedom: two bodies
        // rigidly fixed to each other.
        //
        // Not the same as parenting, which is what people reach for instead. A
        // parented child integrates in its parent's space and inherits that
        // motion on top of its own, so it is CARRIED rather than held - it
        // never pushes back, and the pair has no shared response to being hit.
        Weld = 3,

        // Point, plus a cone and a twist range (HP8): the bone `axis` must stay within `swingLimit` of `connectedAxis`, and the turn about it
        // within [minAngle, maxAngle]. `useLimit` turns both on; `useSpring` makes both soft. A ragdoll's joints are these.
        ConeTwist = 4,
    };

    Type type{Type::Point};

    // The other end. `entt::null` anchors this body to a fixed point in the
    // WORLD at `connectedAnchor` - which is what a pendulum, a swinging sign
    // and the end posts of a rope bridge all need, and which would otherwise
    // require an invisible immovable entity per joint.
    entt::entity connectedBody{entt::null};

    // Local to this entity.
    glm::vec3 anchor{0.0f};

    // Local to the other entity, or WORLD space when there is no other entity.
    glm::vec3 connectedAnchor{0.0f};

    // Distance only.
    float distance{2.0f};

    // A rope resists STRETCHING and nothing else, so the two ends may drift
    // together freely and are caught only when the line goes taut. Without it
    // every chain is a set of rigid rods and a hanging one cannot fold.
    bool rope{false};

    // Hinge only, local to this entity. Normalised when it is used, so an
    // author may type (0, 2, 0).
    glm::vec3 axis{0.0f, 1.0f, 0.0f};

    // The SAME axis, seen from the other end: local to the connected entity, or
    // WORLD space when there is none - the rule connectedAnchor follows.
    //
    // A second field rather than reusing `axis`, because a hinge constrains one
    // body's axis to the OTHER body's, and a joint whose two axes are the same
    // vector by construction measures nothing at all: it would compare the door
    // to itself and let it flop in any direction. Two bodies that start aligned
    // want the same numbers in both; two that do not, do not.
    glm::vec3 connectedAxis{0.0f, 1.0f, 0.0f};

    // ---- Hinge only ------------------------------------------------------

    // How far it may turn, in radians, measured as THIS entity relative to the
    // connected one - which for a door hinged to the world is the door's own
    // angle, because the world is the other end and does not move.
    //
    // Zero is where the two ends' reference directions coincide, which is an
    // arbitrary configuration rather than a meaningful one. That is why the
    // inspector shows the live angle and offers to set the limits around it:
    // these are authored by looking at the number, not by predicting it.
    bool useLimit{false};
    float minAngle{-1.5707963f};   // -90 degrees
    float maxAngle{1.5707963f};
    // Cone twist only: the half angle of the cone, radians (0 to pi). For that type minAngle and maxAngle are the twist range.
    float swingLimit{0.7853981f};   // 45 degrees

    // Drive the joint at a speed rather than let it swing. A powered hinge is
    // a wheel, a winch, a lift, a turret.
    //
    // maxMotorTorque is what stops a motor being infinitely strong: without a
    // cap it drives whatever is in the way straight through a wall instead of
    // stalling against it.
    // A hinge that pulls toward an angle rather than holding one.
    //
    // Authored as a frequency in hertz and a damping RATIO because that pair is
    // mass-independent: "3 Hz, critically damped" behaves the same on a garden
    // gate and on a vault door, where a stiffness that suited one would throw
    // the other across the room.
    //
    // A damping ratio of 1 is critically damped - it returns to rest as fast as
    // it can without ever going past. Below 1 it overshoots and oscillates,
    // above 1 it crawls. A pure damper with no spring is a motor with a target
    // speed of zero, which already exists.
    bool useSpring{false};
    float springFrequency{0.0f};
    float springDamping{1.0f};
    float springRestAngle{0.0f};

    bool useMotor{false};
    float motorSpeed{0.0f};
    float maxMotorTorque{10.0f};

    // ---- Breaking --------------------------------------------------------

    // What the joint can take before it lets go. Zero means unbreakable, which
    // is the default and what every joint written before this did.
    //
    // Two numbers rather than one, because a force and a torque are not the
    // same quantity: a rope that snaps under load and a hinge that shears off
    // its frame are different failures, and adding their magnitudes together
    // would compare metres per second to radians per second.
    float breakForce{0.0f};
    float breakTorque{0.0f};

    // Set by the solver when either threshold is passed, and NOT serialised: a
    // scene that reloaded with its joints already broken would be a level that
    // could only be played once.
    bool broken{false};

    // How much of the joint's current error to take out per step, 0 to 1.
    //
    // Not "stiffness" in the spring sense - there is no spring here, the
    // constraint is exact. This is the same knob the contact solver's
    // positional correction has, and for the same reason: pulling all the way
    // to zero every step makes a loaded joint vibrate, because floating-point
    // error re-creates the error immediately.
    float stiffness{0.8f};

    // Which joints the solver reaches first. Lower solves earlier.
    //
    // The solve is Gauss-Seidel: joint i reads the velocities joint i-1 just
    // wrote, so order already decides the answer - it was simply whatever order
    // the entity pool happened to be in, which is reverse creation order
    // mutated by every destroy. A long articulated chain converges far faster
    // solved root to tip than tip to root, and had no way to say so.
    //
    // A priority, deliberately, and not a dependency graph. Cycles are ordinary
    // here - a ragdoll closed at the hips, a bridge tied at both ends, a crate
    // both welded and hinged - and a topological sort has no answer for one,
    // while a sort key always terminates. The sort is stable, so ties keep the
    // order they had and a scene that never sets this solves exactly as before.
    int32_t solveOrder{0};

    // Whether the two ends may also COLLIDE with each other.
    //
    // False, as it is in every other engine, because jointed bodies are normally
    // built overlapping: a hinge sits inside the frame it swings on, a ragdoll's
    // upper arm inside its shoulder. Left colliding, the contact solver spends
    // every step shoving the pair apart while the joint pulls it back, and the
    // result is a limb that buzzes or a platform that climbs out of its own
    // pivot. The joint is the more specific statement about how the two are
    // related, so it wins.
    //
    // True is for the case where the joint only LIMITS a pair that should still
    // touch - a rope between two crates that must not pass through each other.
    bool collideConnected{false};

    bool enabled{true};
};

// The shape you can see, as something you can hit.
//
// The last collider the narrowphase was missing. It took a box, a sphere, a
// capsule and a heightfield, so a ramp with a bevel, a rock, a wedge or a wing
// had to be approximated by a group of those - each one convex solid built from
// three or four boxes that never quite fit.
//
// The hull is the CONVEX hull of the asset's vertices, which is exact for
// anything convex and an over-estimate for anything else: a doughnut collides
// as a disc and a chair as the block it sits in. Concave collision means
// decomposing the shape into several hulls, which is a different feature with a
// different failure mode.
//
// Unlike every other collider here, a NON-UNIFORM scale is exact: a sphere has
// to collapse its three extents to one radius and a capsule its two, but a
// linear transform of a convex set is still convex, so a hull is simply the
// shape it is drawn as.
struct ConvexHullColliderComponent {
    // Where the points come from. BOTH empty means the entity's own
    // MeshComponent, which is what an author wants nine times in ten: the
    // collider is the shape you can see, and it follows when the mesh changes.
    //
    // Naming a source separately is for the case that matters at scale - a
    // detailed model with a simple collision proxy beside it.
    std::string sourcePath;
    std::string sourcePrimitive;

    bool isTrigger{false};
    uint32_t layer{CollisionLayer::kDefault};
    uint32_t collidesWith{CollisionLayer::kAll};
};

// A level, as something you can stand on and be stopped by: the TRIANGLES of a mesh, not a hull of them (HP11).
//
// STATIC ONLY. The solver reads no mass and no velocity from a mesh collider, whatever is on its entity, so a moving one pushes nothing and wakes
// nothing (a RigidBodyComponent there still lets the integrator move the entity, as it does terrain). It never touches another mesh, a
// heightfield or a tilemap. It is one-sided by default: a shape is stopped from the side each triangle's winding faces (counter-clockwise seen from
// there), which is what an exported level is wound as, and `doubleSided` makes both sides solid. Moving the entity moves the mesh; it is collided
// where the entity's world transform, scale included, puts it.
//
// Which geometry, in the order the hull collider asks: `sourcePath` (a .obj, .gltf or .glb), else `sourcePrimitive`, else the entity's own
// MeshComponent, so the usual collider is the mesh you see. The triangles are welded and indexed once per source by core/MeshColliderCache, and
// read again when the file changes. The state hash folds the content of what was built.
// What one material of a mesh collider's asset is made of (HP14): the material's name as the file says it (a glTF material, an OBJ `usemtl`) and the surface its triangles report.
struct MeshSurface {
    std::string name;
    SurfaceId surface{kDefaultSurface};
};

struct MeshColliderComponent {
    std::string sourcePath;
    std::string sourcePrimitive;
    bool doubleSided{false};

    bool isTrigger{false};
    uint32_t layer{CollisionLayer::kDefault};
    uint32_t collidesWith{CollisionLayer::kAll};

    // Surfaces by the asset's material names (HP14). A triangle whose material is not listed, and every triangle when the list is empty, reports the entity's surface.
    std::vector<MeshSurface> surfaces;
};

// The terrain, as something you can stand on.
//
// The gap this closes was in the README for a long time: the procedurally
// generated terrain was scenery you fell through. It is not a box and it is not
// a sphere, and approximating it with a stack of either takes thousands.
//
// Described by the SAME three numbers the "Terrain" mesh primitive is, and
// deliberately not by a stored grid of heights. Both sides resolve through
// TerrainGenerator::SampleHeight, so the collider is the surface you can see by
// construction rather than by a scene file staying in step with it - and a
// scene file holding four thousand floats would be unreadable and would go
// stale the first time anyone tuned the terrain anyway.
//
// The consequence, stated so nobody has to discover it: these must match the
// mesh's. The defaults are what MeshRegistry generates for the "Terrain"
// primitive, and TerrainGenerator::kPrimitive* is the one place both read.
struct HeightfieldColliderComponent {
    // The three defaults have names so that HeightfieldCache.cpp can hold them to the mesh primitive's at compile time without building one of these: the
    // `sourcePath` below is a std::string, which GCC 11's standard library cannot construct in a constant expression.
    static constexpr uint32_t kDefaultWidth{64};
    static constexpr uint32_t kDefaultDepth{64};
    static constexpr float kDefaultHeightScale{0.6f};

    // VERTEX counts per axis, so a 64 x 64 field has 63 x 63 cells.
    uint32_t width{kDefaultWidth};
    uint32_t depth{kDefaultDepth};
    float heightScale{kDefaultHeightScale};

    // How far the solid extends BELOW the surface.
    //
    // Not cosmetic. A body that has ended up under the terrain - spawned there,
    // dragged there by a gizmo, put there by a script - has to be pushed out of
    // the top, and without a bottom there is no way to say when it has left.
    // Past this depth it is through and falls, which is a better answer than
    // being shot up through the whole hill.
    float thickness{4.0f};

    // A heightmap FILE the surface is read from (S25): a 16-bit or 8-bit grayscale `.png`, or a raw little-endian 16-bit `.r16` / `.raw`. Empty (the default) is
    // the procedural terrain above, exactly as before, and a collider with no source is written, hashed and gathered as it always was.
    //
    // With one, the grid is the file's: a PNG says its own size and `width` and `depth` are ignored for it; a raw file has no header, so `width` and `depth` are
    // its size and its length must be exactly 2 x width x depth (anything else is a refused file, said once in the log, and a terrain with no surface). White is
    // `heightScale` and black is 0, for 8-bit and 16-bit alike (core/HeightmapImage.hpp). The file is read lazily, by HeightfieldCache, in the first step or hash
    // that asks, and again after the asset watcher says it changed. The state hash folds the file's content hash for an entity that has a source and for none else.
    //
    // The solver reads the LARGEST axis of the entity's scale for a heightfield and the mesh (the `Heightmap` primitive) draws all three: a non-uniform scale makes
    // them disagree, and the inspector says so. Keep the scale uniform.
    std::string sourcePath;

    // No `center` offset, unlike the other three colliders. A heightfield's
    // position is the entity's transform and nothing else: the grid is centred
    // the way the mesh is, and an offset here would put the collider somewhere
    // the mesh is not.
    bool isTrigger{false};
    uint32_t layer{CollisionLayer::kDefault};
    uint32_t collidesWith{CollisionLayer::kAll};
};

// How a source's loudness falls off with the distance to the listener (S10). Inverse is what the engine has always
// done (referenceDistance / d); every model ends in the same tail band, so the gain reaches exactly zero at maxDistance
// without a step. Declared here rather than in an audio header so Components.hpp stays free of audio includes.
enum class AudioRolloff : uint8_t { Inverse, Linear, Logarithmic, None };

// Which axes of a listener's world a source is heard in (S10). Spatial3D is the world; PlaneXY and PlaneXZ drop the
// depth axis from the distance and project the right axis onto the plane, for a 2D game whose camera sits some way in
// front of the sprite plane (attenuating every sprite sound by the camera's own height is not what such a game wants).
enum class ListenerSpace : uint8_t { Spatial3D, PlaneXY, PlaneXZ };

struct AudioSourceComponent {
    std::string soundFile{"assets/audio/ambient.wav"};
    float volume{0.8f};
    float pitch{1.0f};
    bool isPlaying{true};
    bool loop{true};

    // Inverse-distance attenuation bounds.
    float referenceDistance{1.5f};
    float maxDistance{40.0f};

    // S10. How much of the distance and the direction the listener hears: 1 is fully positional (today), 0 is the
    // source's own volume, centred, wherever it is (music, a UI click), and between is the midpoint of the two.
    float spatialBlend{1.0f};
    AudioRolloff rolloff{AudioRolloff::Inverse};
    // A multiplier on the distance past referenceDistance: 1 is the model as written, 2 falls off twice as fast.
    float rolloffFactor{1.0f};

    // The volume group this source is heard through (AudioEngine::GroupByName; a name that is no group is Sfx) and the
    // priority it keeps its voice with when the voice cap is full (higher wins; 128 is a sound effect, 192 a loop).
    std::string group{"Sfx"};
    uint8_t priority{128};

    // S27. A sound cue (core/SoundCue.hpp: a `.cue` file naming several clips and how they vary), or empty. With a cue the source
    // plays the clip the cue chooses each time it starts a sound, at the cue's volume and pitch multiplied into its own, and
    // `soundFile` is not read; with none it is the source it always was. Written to a scene only when set.
    std::string cue;

    // HK18. MUFFLING WITH DISTANCE: the low-pass cutoff in hertz this source has at maxDistance, or 0, the default, for no filter. See
    // AudioSystem::ComputeSpatial for the curve from the reference distance to here. Written to a scene only when set.
    float lowPassAtMaxHz{0.0f};

    // Runtime state owned by AudioSystem. 0xFFFFFFFF is AudioEngine::kInvalidVoice;
    // spelled out here so Components.hpp stays free of renderer/audio includes.
    uint32_t voice{0xFFFFFFFFu};
    bool failedToLoad{false};
    // Runtime (HK18): the system set this voice's low-pass from the distance rule, so it opens it again when the rule is taken off.
    bool lowPassDriven{false};

    // More runtime state, device-timed presentation that is NOT serialised and NOT hashed (a tick must not branch on
    // it). finishedFile: the file a NON-looping source has played to its end, or lost its voice to the cap in; while
    // it equals soundFile and loop is off the source does not start again (it plays once). Pointing the source at
    // another file, turning loop on or toggling Playing clears it. retryAfter: seconds before a looping source that
    // the cap refused tries again, counted down by Update's delta.
    std::string finishedFile;
    float retryAfter{0.0f};

    // The same, for a source with a cue (S27); none of it is serialised or hashed, and none of it is read when `cue` is empty.
    // cueResolved: the cue `cueClip` was chosen from (a source pointed at another cue chooses again), cueClip: the clip of the
    // sound it is playing or has played, cueVolume and cuePitch: the multipliers that sound was given, cueStarts: how many sounds
    // this source has asked its cue for (the ordinal that keeps two sounds of one frame apart), finishedCue: the cue a NON-looping
    // source has played its one sound of, as finishedFile is for a clip.
    std::string cueClip;
    std::string cueResolved;
    std::string finishedCue;
    float cueVolume{1.0f};
    float cuePitch{1.0f};
    uint32_t cueStarts{0};
};

struct AudioListenerComponent {
    bool isPrimary{true};
    // S10: Spatial3D (the world) or one of the planes a 2D game hears in (ListenerSpace).
    ListenerSpace space{ListenerSpace::Spatial3D};
};

// Playback state for a skinned mesh. Authored, serialised and editable.
struct AnimatorComponent {
    std::string clipName;
    float time{0.0f};
    float speed{1.0f};
    bool loop{true};
    bool playing{true};

    // Advance this animator on the simulation TICK instead of on the frame (HP5, core/SimAnimator.hpp): its clock, cross-fade and
    // pose are then simulation state (hashed, checkpointed, replayed, computed without libm), and it can be asked for a joint on
    // the tick. Off by default: an animator that is not marked behaves exactly as it always did.
    bool simulated{false};

    // How long a change of clip takes to cross-fade. Zero snaps, which is what
    // the engine used to do unconditionally: a character switching from idle to
    // run jumped between two unrelated poses in a single frame.
    float blendDuration{0.25f};

    // Where a clip that has just been switched to starts (HK2): this fraction, 0 to 1, of the NEW clip's duration (a loop wraps it, a
    // clip that plays once clamps it), or with `keepPhase` the fraction the outgoing clip had reached, which starts the two clips of a
    // cross-fade in step (a walk into a run without a foot skip). Read at the switch only: the first adoption of a clip (a spawn, a
    // load, Play, an undo) keeps `time` as it is. A scene holds the two only when they are not the default.
    float startPhase{0.0f};
    bool keepPhase{false};

    // Rate-limits the "no such clip" diagnostic to once per name change.
    bool warnedMissing{false};

    // Transition state. Derived from a change of clipName and deliberately not
    // serialised: persisting a half-finished cross-fade would restore a pose
    // the scene was never actually in, and a Play/Stop or an undo would land
    // mid-transition between two clips it no longer remembers choosing.
    std::string blendFromClip;
    float blendFromTime{0.0f};
    float blendRemaining{0.0f};
    float blendTotal{0.0f};

    // What clipName was the last time it was looked at, so a change can be
    // noticed wherever it came from - the inspector, a script, or a load.
    std::string activeClip;

    // True while a NON-looping clip is parked at the end it plays toward: its time at the duration with a positive speed, or at
    // zero with a negative one (S18). Derived by AnimationSystem::Advance every time it advances this animator, so a restart, a
    // clip change or a loop switched on clears it by itself; unserialised and unhashed like the transition state (skeletal
    // animation runs on the frame clock). `playing` is left alone: a finished clip holds its last pose, as it always did.
    bool finished{false};
};

// A rotation laid over one joint on top of the clip (HK2): a turret or a torso aimed while the walk plays. In the joint's LOCAL space,
// that is about the axes the clip has turned the joint to.
struct JointOverride {
    enum class Mode : uint8_t {
        Additive,  // the clip's rotation, then this one about the joint's own axes
        Replace,   // this one instead of the clip's
    };

    std::string joint;                           // the joint's name, the first of it (as a socket's)
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    Mode mode{Mode::Additive};
    float weight{1.0f};                          // 0 (or less) is as if it were not there, 1 (or more) is all of it
};

// What a layer turns a skinned entity's joints with. It lies over the clip the entity's animator plays, so an animator that names no clip the rig
// has, and a rig with no clips (which gets no animator), turn nothing. RUNTIME ONLY, on purpose: it is not in a scene, not in the state hash (it is written
// from the frame, not from a tick), and gone after a Stop or a load. A layer writes it in OnUpdate, which runs before the poses of the
// same frame; AnimationSystem::EvaluatePoses applies it after the clip and its cross-fade and before anything reads the pose, so the
// palette, the sockets and the render bounds follow. The first `count` entries apply, in order.
struct JointOverrideComponent {
    static constexpr uint32_t kMax = 8;
    std::array<JointOverride, kMax> overrides{};
    uint32_t count{0};
};

// Resolved rig for an entity. Entirely derived - AnimationSystem rebuilds it
// from the mesh path every frame - which is why it is not serialised: an undo
// or a Play/Stop must not be able to lose a rig.
struct SkinnedMeshComponent {
    uint32_t skeletonID{0xFFFFFFFFu};

    // Which version of that rig this was built from.
    //
    // A hot reload replaces a rig's contents in place, so the id does not
    // change and everything derived below - the joint palette, the bind bounds -
    // would go on describing the rig from before the export. A joint count that
    // happened to stay the same made that invisible.
    uint32_t skeletonGeneration{0};

    // World-space-free joint matrices: model space, excluding the entity's own
    // world transform, because the vertex shader already applies that.
    std::vector<glm::mat4> jointMatrices;

    // Offset into this frame's joint palette buffer, or -1 when the entity is
    // not skinned this frame (no rig, or the palette is full).
    int32_t paletteBase{-1};

    // The mesh's own bind-pose bounds, captured once.
    //
    // The pose bounds are the union of the bind box carried by each joint, and
    // unioning that into RenderableComponent's CURRENT bounds would feed the
    // result back into itself and grow without limit. It happens to be safe
    // today only because SyncResources resets those bounds from the static mesh
    // every frame - a coupling that would break silently the moment that refresh
    // was gated on anything. Keeping our own copy removes the dependency.
    glm::vec3 bindBoundsMin{0.0f};
    glm::vec3 bindBoundsMax{0.0f};
    bool bindBoundsCaptured{false};

    // Which clip of the rig the animator's name was last found at (HS14, AnimationSystem::ResolveClip), so that a name is searched once and not every frame.
    // Taken only when the rig, its generation and the clip's name still match.
    int32_t clipSlot{-1};
    uint32_t clipSlotSkeleton{0xFFFFFFFFu};
    uint32_t clipSlotGeneration{0};

    // The pose group of the last pose pass (HS14, AnimationBudget::sharePoses): units with one number have one pose and GatherPalettes gives them one slot; 0 is a unit
    // on its own, which is every unit of a registry without a budget.
    uint32_t poseGroup{0};

    // The posed box of the last posing (put back over the bind box while a level of detail holds the unit) and what that posing was of, so that a unit whose turn it
    // is not can keep it (AnimationBudget, HS14). Written by the pose pass and derived from it.
    glm::vec3 posedBoundsMin{0.0f};
    glm::vec3 posedBoundsMax{0.0f};
    bool posedBoundsValid{false};
    struct PoseStamp {
        uint32_t skeleton{0xFFFFFFFFu};   // none: never posed under a budget
        uint32_t generation{0};
        int32_t clip{-1};                 // -1: a graph's pose
        uint32_t timeBits{0};             // the time it was sampled at
        bool shareable{false};            // another unit of the same clip and time has this very pose
        bool settled{false};              // not in the middle of a cross-fade
        uint64_t graph{0};                // a graph's pose: which graph, states and fades it was of
        uint32_t offset{0};               // the buckets the clip was moved by (AnimationBudget::spreadPhases)
        uint32_t fromOffset{0};           // and, in a cross-fade, the side it comes from
    } poseStamp;

    bool valid() const { return skeletonID != 0xFFFFFFFFu && !jointMatrices.empty(); }
};

// A local environment, for objects inside a box.
//
// There was one environment for a whole scene, so a room and the outdoors it
// opens onto lit identically - the interior reflected the sky it could not see.
//
// A BOX rather than a sphere with a falloff, and a hard choice rather than a
// blend between two. Both are deliberate and both are about the push constant:
// it is 120 of a guaranteed 128 bytes, so there are exactly two 4-byte slots
// left. One holds an index. Blending needs a second index and a weight, which
// means bit-packing, and it doubles the cube fetches per fragment. The index is
// already per-object, so blending remains open rather than being designed out.
//
// Position comes from the entity's TransformComponent, like everything else.
struct ReflectionProbeComponent {
    // Half the box's size, in world units, about the entity's position.
    glm::vec3 halfExtent{5.0f};

    // The environment objects inside the box light from. Empty means the probe
    // is authored but does nothing, which is a state worth being able to reach
    // while placing one.
    std::string hdriPath;
    float intensity{1.0f};

    // Filled in by the renderer, which owns the slots. Not serialised: it is
    // whichever descriptor the probe happened to be given this run.
    int32_t resolvedSlot{-1};
};

struct ScriptComponent {
    std::string scriptName{"RotatorScript"}; // RotatorScript, OscillatorScript, LightFlickerScript
    bool isEnabled{true};

    // Per-entity script state. A single file-static clock in ScriptEngine meant
    // oscillators could not be rewound or phase-offset from each other.
    float elapsed{0.0f};

    // Where this script's clock started, in SIMULATED seconds. Kept so a script
    // enabled part way through a run begins at zero rather than at whatever the
    // world had reached - and so `elapsed` can be derived from the simulation
    // clock rather than accumulated, which is what makes it reproducible.
    float clockOrigin{0.0f};
    bool clockStarted{false};
    glm::vec3 baseline{0.0f};
    float baseIntensity{0.0f};
    bool baselineCaptured{false};

    // Rate-limits the "no such script" diagnostic to once per name change.
    bool warnedMissing{false};

    // Values authored per entity in the inspector and read by the script.
    //
    // Without these a script is the same script everywhere it is used: two
    // patrolling crates could not have different speeds without two scripts, or
    // one script reading a component the ABI does not carry. Names rather than
    // indices, matching how the ABI already passes input actions - adding a
    // parameter then needs no ABI change and no recompile of the engine.
    //
    // Serialised, because they are authored data.
    std::vector<std::pair<std::string, float>> parameters{};

    // Scratch the script owns between frames.
    //
    // Engine-side on purpose: the plugin is unloaded and reloaded while the
    // process runs, so anything the plugin allocated would dangle. Living here
    // means a script keeps its counters across a reload, which is most of what
    // makes hot reload feel like editing a running game rather than restarting
    // one.
    //
    // NOT serialised: this is where a script is, not what it was authored as.
    // Writing it into the scene would make a save depend on how long the game
    // had been running when it was taken.
    std::vector<std::pair<std::string, float>> state{};
};

struct Particle {
    glm::vec3 position{0.0f};
    glm::vec3 velocity{0.0f};
    glm::vec4 color{1.0f};
    float lifetime{0.0f};
    float maxLifetime{1.0f};
    bool active{false};
};

// A sprite sheet, played as a flipbook, on the simulation tick.
//
// Everything this needs has been in the engine for a while and nothing drove
// it. `MaterialComponent::uvScale` and `uvOffset` compose exactly the transform
// a sheet cell wants - the arithmetic for a sixteen-frame strip is asserted in
// test_materials - the transform reaches the shader through a per-frame slot
// buffer, and nearest filtering keeps the cells crisp. What was missing was the
// one thing that makes it an animation rather than a still: something that
// advances the frame. Nothing on the tick has ever written those two fields;
// the only writers in the whole tree are the scene loader and the inspector.
//
// A game could always do this itself - a layer holds the raw registry and can
// write a material every tick, which is how Wolf Brigade tints its units - so
// this is an AUTHORING story rather than a new capability. Dropping a sheet on
// an entity and typing its grid is the difference between a flipbook that
// anyone can make and one that needs a C++ layer.
//
// ON THE TICK, and that is not a detail. Per frame, the animation would run at
// whatever rate the display was keeping up at - the exact defect the simulation
// clock exists to end - and a replay would not reproduce. Which is also why the
// frame index and the accumulator are in the state hash: they are written by a
// tick and read by the next one, the same test that admitted a script's
// counter, and leaving them out is the failure mode that makes a replay report
// success while blind.
struct SpriteAnimationComponent {
    // The grid the sheet is cut into. Cells are counted left to right, then top
    // to bottom, which is the order every sprite-sheet tool in existence packs
    // them in.
    uint32_t columns{1};
    uint32_t rows{1};

    // Which run of cells is this animation. `frameCount` of zero means "all of
    // them", so a sheet holding exactly one animation needs neither field.
    // Several animations packed into one sheet is the reason both exist.
    uint32_t firstFrame{0};
    uint32_t frameCount{0};

    float framesPerSecond{12.0f};
    bool loop{true};
    bool playing{true};

    // ---- Tick state, hashed --------------------------------------------

    // Which cell of the run is showing, counted from `firstFrame`.
    uint32_t frame{0};

    // Time carried past the last whole frame. An accumulator rather than a
    // division of total elapsed time, so changing `framesPerSecond` mid-animation
    // speeds it up from here instead of teleporting it to wherever the new rate
    // says the current second lands.
    float elapsed{0.0f};

    // How many cells this animation actually plays, resolved once so the system
    // and the inspector cannot disagree about what zero means.
    uint32_t resolvedFrameCount() const {
        // 64-bit: a grid is a number a scene writes, and 65536 x 65536 is 2^32 cells,
        // which as a uint32 product was zero - an animation that played nothing.
        // Clamped to what a frame count can hold. Identical for every grid whose
        // cells fit.
        const uint64_t grid = (columns == 0 || rows == 0) ? 0u : static_cast<uint64_t>(columns) * rows;
        if (frameCount != 0) return frameCount;
        if (firstFrame >= grid) return 0u;
        const uint64_t left = grid - firstFrame;
        return left > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(left);
    }
};

// Where an emitter's particles are born, in the emitter's own frame (X6). Point is every emitter that existed before this field did:
// the particle starts at the emitter's position and nothing is drawn to place it. `ParticleEmitterComponent::shapeSize` says how big a
// shape is and which of its components each shape reads; `shapeShell` puts the particle on the shape's boundary instead of inside it.
enum class EmitterShape : uint8_t {
    Point,       // the emitter's position
    Sphere,      // radius shapeSize.x
    Hemisphere,  // the +Y half of a sphere of radius shapeSize.x
    Cone,        // a base disc of radius shapeSize.x in the XZ plane, widening about +Y at coneAngle (the rim is the shell)
    Box,         // half-extents shapeSize (the faces are the shell)
    Circle,      // a disc of radius shapeSize.x in the XY plane (the circumference is the shell)
    Rectangle,   // half-extents shapeSize.x and .y in the XY plane (the perimeter is the shell)
    Edge,        // half-length shapeSize.x along X (no shell)
};

// How a newborn's velocity is chosen. Legacy is every emitter that existed before this field did: `velocityRange`, in WORLD axes, with a
// slight upward bias, whatever the emitter's orientation. The other three take a direction and a speed in [speedMin, speedMax], in the
// emitter's own frame rotated by its world orientation (scale is not applied).
enum class EmitterDirection : uint8_t {
    Legacy,
    Outward,  // from the shape's centre through the spawn point (the cone's wall for a Cone; a drawn direction where the shape has none)
    Axis,     // directionAxis, normalised (a zero axis is +Y)
    Spread,   // uniform inside the cap of half-angle coneAngle about directionAxis
};

// `count` particles at `time` seconds into the emitter's run, then `cycles - 1` more at `interval` spacing. At least one cycle.
struct EmitterBurst {
    float time{0.0f};
    uint32_t count{10};
    uint32_t cycles{1};
    float interval{0.1f};

    bool operator==(const EmitterBurst&) const = default;
};

// The most bursts one emitter may carry. A burst is four numbers and the system walks the list every frame, so a hand-edited file with a
// million of them would be a slow emitter and not a refusal: the scene reader keeps this many and says so, and the inspector offers no more.
inline constexpr size_t kMaxBurstsPerEmitter = 256;

// What an emitter is doing, which a person (the inspector's preview row) or a script (the emitter block, script ABI 14.13) changes and the
// frame's delta advances. Presentation: not saved, not hashed, not in an undo step.
enum class EmitterPlayState : uint8_t {
    Idle,     // not started: the first update starts it when playOnAwake, and a Play call starts it whatever playOnAwake says
    Playing,
    Paused,   // emission AND motion frozen: the pool is drawn where it is
    Stopped,  // emission ended, live particles finish (an explicit Burst still spawns: it is not the emitter's own emission)
};

struct ParticleEmitterComponent {
    uint32_t maxParticles{100};
    float emitRate{10.0f};
    float particleLifetime{2.0f};
    glm::vec4 startColor{1.0f, 0.6f, 0.1f, 1.0f};
    glm::vec4 endColor{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 velocityRange{0.5f, 2.0f, 0.5f};
    float particleSize{0.08f};

    // ---- X6: authored (saved when not at the value below) -------------------------------------------------------------------------

    // 0 is the engine's fountain: the draws are keyed by the run seed and this emitter's identity, as they always were. Any other value
    // makes the fountain THIS number's, whatever the run seed and whatever entity carries it: one seed is one fountain anywhere, and two
    // emitters given one seed throw one fountain. (`ParticleSystem::DrawKey`.)
    uint32_t seed{0};

    EmitterShape shape{EmitterShape::Point};
    glm::vec3 shapeSize{0.5f, 0.5f, 0.5f};
    bool shapeShell{false};
    float coneAngle{25.0f};  // degrees: the Cone shape's wall and the Spread direction's half-angle

    EmitterDirection direction{EmitterDirection::Legacy};
    glm::vec3 directionAxis{0.0f, 1.0f, 0.0f};
    float speedMin{1.0f};    // Outward, Axis and Spread only; Legacy has its own speed in velocityRange
    float speedMax{2.0f};

    // Seconds the emitter runs for, 0 for for ever (every emitter before this field). `loop` says whether it starts again when the
    // duration is over (and the bursts with it) or stops. `prewarm` starts a run with a pool already as full as it would be
    // `particleLifetime` seconds in (looping or endless emitters only). `playOnAwake` false waits for a Play call (or a Burst).
    // A burst whose time is at or past a non-zero duration never fires.
    float duration{0.0f};
    bool loop{true};
    bool prewarm{false};
    bool playOnAwake{true};
    std::vector<EmitterBurst> bursts;

    // ---- HK14: what a particle looks like (saved when not at the value below) -----------------------------------------------------

    // A picture for the particles. With one, a particle is a quad facing the camera (`particleSize` across) with the picture on it, multiplied by the particle's
    // colour; without one it is the small cube it always was. Read like a material's albedo: sRGB as the scene decodes colour, its .meta's filter and mips, clamped
    // to the edge.
    std::string texturePath;

    // The picture as a sheet of `atlasColumns` x `atlasRows` cells, left to right and top to bottom as a sprite sheet's; 1 x 1 is the whole picture. A particle
    // shows cell 0, or with `frameOverLife` the cell its age says: floor(age x cells), the last cell at the end of its life. The cells take slots of the UV
    // transform table (4,095 usable, shared with every material's transform): 16 x 16 takes 256.
    uint32_t atlasColumns{1};
    uint32_t atlasRows{1};
    bool frameOverLife{false};

    // How a particle meets what is behind it (a material's three equations) and whether the lights touch it. Additive particles want `unlit` (a lit glow is
    // darker where it should be bright) but nothing forces it.
    MaterialComponent::BlendMode blend{MaterialComponent::BlendMode::Alpha};
    bool unlit{false};

    // ---- the pool and what drives it ---------------------------------------------------------------------------------------------

    // Renderer scratch, rewritten by RenderSystem::SyncResources for a textured emitter and read by the particle gather: the texture's id and the unit quad's
    // mesh id. Not saved, not hashed.
    uint32_t textureID{0xFFFFFFFFu};
    uint32_t quadMeshID{0xFFFFFFFFu};
    // The block of UV transform slots this frame's atlas cells are in (RenderSystem::GatherParticleUvTransforms); 0 cells when there is none.
    int32_t uvSlotBase{0};
    uint32_t uvSlotCount{0};

    // Each emitter owns its particles. They used to share one 200-entry static
    // pool, so two emitters silently halved each other's throughput and
    // maxParticles/emitRate were never read at all.
    std::vector<Particle> particles;
    float emitAccumulator{0.0f};

    // How many particles this emitter has SPAWNED since its scene was loaded (a scene load builds a fresh
    // component, so it restarts at 0 with every Play, every Stop and every level). The k-th spawn's initial
    // velocity is a stateless draw keyed by the root seed, this emitter's identity and k
    // (ParticleSystem::InitialVelocity), which is why it depends on nothing the frame rate, another emitter or
    // the standard library does. Runtime only, like emitAccumulator: not persisted, not in the hash, no codec
    // or undo entry.
    uint64_t spawnCount{0};

    // ---- X6: runtime only, like the pool: not saved, not hashed, no undo entry ---------------------------------------------------
    //
    // Seconds this emitter has been playing, for the duration and the bursts. A burst fires in the half-open window [t0, t1) of
    // `systemTime` the frame carries, so one float is a window's end and the next one's start and each fires exactly once however the
    // frames fall; there is no separate cursor to drift. Set back to 0 when a run starts (Play on an Idle or Stopped emitter, `EndPreview`,
    // `ResetRuntime`), and carried across a loop's wrap (the duration is subtracted so the remainder is the next run's first moments).
    EmitterPlayState playState{EmitterPlayState::Idle};
    float systemTime{0.0f};

    // Spawns asked for by `ParticleSystem::Burst` (a script, the inspector) and not yet made: spent by the next update that is not
    // paused or stopped.
    uint32_t pendingBurst{0};

    // A run has been started (by Play, on an emitter whose `prewarm` is set) and its prewarm has not yet been spent: the update that
    // finds it runs the prewarm first, at the emitter's place, which a call that has only the component cannot know.
    bool prewarmPending{false};
};

// A grid of atlas cells, drawn as ONE mesh.
//
// The shape was decided before a line of it was written, because the two
// obvious shapes cost very differently. One entity per tile is what the sprite
// path already draws, and instancing collapses identical quads into one call -
// but every cell showing a different tile needs its own texture-coordinate
// transform, and those live in a per-frame slot buffer with 4,095 slots. A
// map of a few thousand tiles would have run it out on its first frame, for
// geometry that never moves. So a tilemap is a mesh: one quad per occupied
// cell with the atlas cell written into its vertices, uploaded once and
// replaced when the map changes. No slot, one draw, and the whole thing culls
// as one box.
//
// The atlas is cut exactly the way SpriteAnimationComponent cuts a sheet -
// left to right, top to bottom, row zero at the top - through the same
// function, so an index means the same picture whether it is a flipbook frame
// or a map cell. Which texture the atlas is comes from the entity's
// MaterialComponent, as a sprite's does; a tilemap needs no MeshComponent and
// ignores one if it is there.
//
// A cell is where a thing IS, so the map dimensions and the cells are in the
// state hash: a game that knocks a wall down on a tick writes a cell, and the
// next tick reads it. The atlas grid is how the thing LOOKS and is not - the
// same line drawn for the sprite's frame index and the sprite's grid.
struct TilemapComponent {
    // How the atlas texture is cut.
    uint32_t atlasColumns{1};
    uint32_t atlasRows{1};

    // The map, in cells. Change it through Resize, which keeps the cells that
    // still fit; writing the fields directly leaves `cells` laid out for the
    // old width and every row after the first reads shifted.
    uint32_t width{16};
    uint32_t height{16};

    // One entry per cell, row-major, ROW ZERO AT THE TOP of the map - the
    // order the atlas is counted in and the order every 2D tool writes a map.
    // Negative means empty; otherwise an atlas index with the flip bits below
    // set on it. Any entry past the end of this vector is empty too, so a map
    // that has never been touched draws nothing rather than failing.
    std::vector<int32_t> cells;

    static constexpr int32_t kEmpty = -1;

    // Flip bits, above any index an atlas could have and below the sign bit,
    // so a flipped cell is still a non-negative number and still one integer
    // in the scene file.
    static constexpr int32_t kFlipH = 1 << 29;
    static constexpr int32_t kFlipV = 1 << 30;
    static constexpr int32_t kIndexMask = kFlipH - 1;

    // The most cells a map may have. A Vertex is 80 bytes and a cell is four
    // of them, so a map of this many cells is 21 MB on the GPU if every cell
    // is filled - the vertex is the 3D one, carrying a tangent basis and four
    // joint weights a tile will never read. A bigger world is several tilemap
    // entities side by side, each culled by its own box. The response when a
    // real map hits this is to chunk automatically inside one entity, and
    // that is not built because nothing has hit it.
    //
    // ENFORCED WHERE THE CELLS ARE ALLOCATED - Resize, Set and Fill refuse a
    // map past it and leave it untouched - and not only at the bake. The
    // first version checked it only there, and the inspector offered 65,536
    // on each side: 65,536 x 65,536 is sixteen gigabytes of cells, requested
    // in one allocation from a UI frame, and its product wrapped a 32-bit
    // count to zero, which walked straight past the bake's check.
    static constexpr size_t kMaxCells = 65536;

    static int32_t MakeCell(uint32_t atlasIndex, bool flipH = false, bool flipV = false) {
        int32_t cell = static_cast<int32_t>(atlasIndex) & kIndexMask;
        if (flipH) cell |= kFlipH;
        if (flipV) cell |= kFlipV;
        return cell;
    }
    static bool IsEmpty(int32_t cell) { return cell < 0; }
    static uint32_t AtlasIndex(int32_t cell) { return static_cast<uint32_t>(cell & kIndexMask); }
    static bool FlipH(int32_t cell) { return cell >= 0 && (cell & kFlipH) != 0; }
    static bool FlipV(int32_t cell) { return cell >= 0 && (cell & kFlipV) != 0; }

    // The number of cells the map describes, which is what every walk over it
    // is bounded by. Never the vector's size: that may be shorter (never
    // touched) or, after a size written directly, laid out for another width.
    //
    // A 64-bit product on purpose. As a uint32_t - or as a 32-bit build's
    // size_t, which is what a size_t product was until the armeabi-v7a build
    // found it - 65,536 x 65,536 is zero, and zero is under every cap there is.
    uint64_t cellCount() const { return static_cast<uint64_t>(width) * height; }

    // Whether the cells may be allocated at all. False only for a map whose
    // size was written directly past the cap; Resize never produces one.
    bool withinCap() const { return cellCount() <= kMaxCells; }

    // Empty for anything outside the map, so a reader need not bounds-check.
    int32_t At(uint32_t column, uint32_t row) const {
        if (column >= width || row >= height) return kEmpty;
        // 64 bits for the same reason as cellCount: on a 32-bit build a size_t
        // index into a map whose size was written directly can wrap into the
        // vector and read another cell.
        const uint64_t index = static_cast<uint64_t>(row) * width + column;
        return index < cells.size() ? cells[static_cast<size_t>(index)] : kEmpty;
    }

    // False for anything outside the map, and for a map over the cap. Grows
    // the vector to the map's size on first write, so a map built by a script
    // needs no separate allocation step.
    bool Set(uint32_t column, uint32_t row, int32_t cell) {
        if (column >= width || row >= height) return false;
        if (!withinCap()) return false;
        // Under the cap, so the count and the index fit a size_t on every build.
        const size_t count = static_cast<size_t>(cellCount());
        if (cells.size() < count) cells.resize(count, kEmpty);
        cells[static_cast<size_t>(row) * width + column] = cell;
        return true;
    }

    // False, and untouched, for a map over the cap.
    bool Fill(int32_t cell) {
        if (!withinCap()) return false;
        cells.assign(static_cast<size_t>(cellCount()), cell);
        return true;
    }

    // Changes the size and keeps every cell that is still inside it. New
    // ground is empty. Written as a fresh vector rather than in place because
    // a row-major layout shifts every row but the first when the width moves.
    //
    // REFUSES a size past the cap and leaves the map exactly as it was -
    // returns false rather than allocating and letting the bake refuse later,
    // because by then the allocation has happened, and the allocation is the
    // problem.
    bool Resize(uint32_t newWidth, uint32_t newHeight) {
        // The 64-bit product, as cellCount's: a 32-bit one wraps past the cap.
        const uint64_t newCount = static_cast<uint64_t>(newWidth) * newHeight;
        if (newCount > kMaxCells) return false;
        std::vector<int32_t> resized(static_cast<size_t>(newCount), kEmpty);
        const uint32_t keepWidth = newWidth < width ? newWidth : width;
        const uint32_t keepHeight = newHeight < height ? newHeight : height;
        for (uint32_t row = 0; row < keepHeight; ++row) {
            for (uint32_t column = 0; column < keepWidth; ++column) {
                resized[static_cast<size_t>(row) * newWidth + column] = At(column, row);
            }
        }
        width = newWidth;
        height = newHeight;
        cells = std::move(resized);
        return true;
    }

    // ---- Renderer scratch, unpersisted ---------------------------------

    // What the mesh on the GPU was baked from, so a frame in which nothing
    // changed costs a hash and no upload. Zero means never baked, which is
    // why the hash is folded away from zero.
    uint64_t bakedHash{0};

    // The mesh that bake produced, or kNoMesh when the map drew nothing. Held
    // here as well as on the RenderableComponent so that a renderable
    // re-created in the inspector is handed the map's mesh again rather than
    // keeping the cube it was born with. Equal to MeshRegistry::kInvalidMesh,
    // which this header does not include; the system asserts it.
    static constexpr uint32_t kNoMesh = 0xFFFFFFFFu;
    uint32_t meshID{kNoMesh};
};

// ---------------------------------------------------------------------------
// Tile collision, one-way platforms and moving platforms (card S35).
// ---------------------------------------------------------------------------

// What a cell of a tilemap is to the solver. The collider's table is indexed by the cell's ATLAS INDEX (not by position), so the picture
// that is drawn and the shape that is solid are one authored fact per tile type and need no tileset asset.
//   Empty      passes everything.
//   Solid      a full unit cube, thickness deep along z, centred on the map's plane.
//   OneWayTop  a slab of a quarter of a cell at the top of the cell, solid from above only (core/OneWay.hpp).
//   Slope45    a triangular prism with its legs on two sides of the cell: unflipped it is the lower-right half of the cell (it rises to
//              the right), FlipH mirrors it to the lower-left, FlipV to the upper-right (a ceiling), both to the upper-left. The cell's flip
//              bits (TilemapComponent::kFlipH, kFlipV) are the same bits that mirror its picture, so a mirrored slope tile is a mirrored slope.
enum class TileShape : uint8_t { Empty = 0, Solid = 1, OneWayTop = 2, Slope45 = 3 };

// Makes a TilemapComponent solid: ONE static collider, whose narrowphase asks only the cells under a body (core/TileGrid.hpp). A tilemap
// entity with no TilemapColliderComponent stays what it was, decoration. A collider on an entity that also has a box, capsule, sphere,
// hull or heightfield collider is not gathered (one collider per entity, in the solver's precedence: this is the last of them).
//
// The table is AUTHORED and not hashed, as the atlas grid is: a game that changes what is solid at run time writes cells, which are.
struct TilemapColliderComponent {
    bool isTrigger{false};
    uint32_t layer{CollisionLayer::kDefault};
    uint32_t collidesWith{CollisionLayer::kAll};

    // How deep the cells are along the map plane's normal (z), centred on the plane, in the map's own units (the entity's scale multiplies
    // it, as it multiplies a cell's width). A body is held within +-thickness / 2 of the plane.
    float thickness{2.0f};

    // The shape of each atlas index (TileShape as a byte). EMPTY means every non-empty cell is Solid; an index past the end of the table is
    // Solid too, so a table that was cut short never makes a painted cell something a body falls through by accident.
    std::vector<uint8_t> shapes;
};

// A collider, ANY collider, that a mover may pass through from one side: it is solid when the mover is on the `normal` side and moving
// towards it, and not when the mover is below it, rising through it, or inside it by more than the solver's embed limit (core/OneWay.hpp is
// the one predicate, used by the solver and by the character controller). A tile's OneWayTop shape needs no component.
struct OneWayPlatformComponent {
    // The local direction a mover may stand on the platform from, carried to the world by the entity's rotation.
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
};

// A kinematic body that follows a path, once per game tick, before physics (core/MovingPlatformSystem.hpp). A MINIMAL stand-in for a
// general path-following item: it is the first thing to cut when one exists.
struct MovingPlatformComponent {
    // The path, in the entity's PARENT frame (the world frame when it has no parent). The entity is expected to start at waypoint 0: the
    // first tick moves it onto the path, and a body riding it feels that jump. A parent must not move (its world matrix is a per-frame cache).
    std::vector<glm::vec3> waypoints;

    // Metres per second along the path, in the parent frame. A speed that is not positive holds the platform where it is.
    float speed{2.0f};

    // True turns round at each end (0, 1, 2, 1, 0, ...); false goes round (0, 1, 2, 0, 1, ...).
    bool pingPong{true};

    // How many ticks it waits at each waypoint.
    int pauseTicks{0};

    // RUNTIME, written by the system. Hashed for an entity that has the component and never serialised: Stop and a scene load reset them.
    // `segment` indexes the path's unrolled segments (a ping-pong over n points has 2 (n - 1) of them, a loop has n), `along` is how far
    // along it the platform is, in metres, and `pauseLeft` the ticks of its wait that remain.
    uint32_t segment{0};
    float along{0.0f};
    int pauseLeft{0};
};

// ---------------------------------------------------------------------------
// In-game UI.
//
// ImGui is the editor's UI and only the editor's: a running game had no way to
// draw a score, a health bar, a menu or a single line of text. These components
// are that - authored in the inspector, saved with the scene, carried by a
// prefab, and drawn over the game whether it is running in the viewport or as a
// packaged executable.
//
// Screen-space, so they carry no TransformComponent: an anchor and an offset
// place them, because a HUD has to survive every window size rather than the
// one it was authored at.
// ---------------------------------------------------------------------------

// A ring, a disc or a line - the shapes that are drawn rather than composed.
//
// Some overlays are not made of rectangles and text. A selection marker is a
// circle around a unit; an order line runs from the unit to where it was sent.
// Godot draws those in _draw() with draw_arc and draw_line, and this engine had
// no way to say either: the 3D pipeline hardcodes triangle topology, so nothing
// draws a line in the world at all.
//
// ImGui's draw list already has AddCircle, AddCircleFilled and AddLine, and
// AddCircle takes the same arguments Godot's draw_arc does, segment count and
// all. What was missing was never the shape - it was a way to put one where a
// point in the WORLD is. So that is what this adds, on the same path the HUD
// already draws through, which is also why it composites with the HUD instead
// of fighting it.
//
// Sizes are in authored units at the reference height, like fontSize and
// everything else here, NOT in world units. A marker therefore keeps its
// proportion of the screen rather than growing as the camera closes in. For a
// 2D game with a fixed camera zoom - which is the case this exists for - those
// are the same thing, and where they are not, a marker that stays legible is
// the more useful of the two.
struct UIShapeComponent {
    enum class Kind : uint8_t {
        Ring,   // draw_arc(centre, r, 0, TAU, segments, colour, width)
        Disc,   // draw_circle
        Line,   // draw_line, from this entity to `endpoint`
    };

    Kind kind{Kind::Ring};

    // Follow a point in the world instead of an edge of the screen, and read
    // exactly as UITextComponent::worldSpace does - including the cull when the
    // point is behind the camera, without which a marker behind the viewer
    // lands mirrored in front of it and reads as a selection nobody made.
    //
    // Defaulted ON, unlike text: a screen-space rectangle is already a
    // UIPanelComponent, so a shape that is not following something in the world
    // is the unusual one.
    bool worldSpace{true};

    UIAnchor anchor{UIAnchor::TopLeft};
    glm::vec2 offset{0.0f, 0.0f};

    // Ring and Disc.
    float radius{24.0f};

    // Line only: the far end. A world position when worldSpace, and otherwise
    // an offset in authored units from the start, using x and y - measured the
    // same way the start is, so the two ends never mean different things.
    glm::vec3 endpoint{0.0f, 0.0f, 0.0f};

    // Outline width for a Ring or a Line, in authored units, and never allowed
    // to round down to nothing: a marker that disappears on a small window is
    // indistinguishable from one that was never drawn.
    float thickness{3.0f};

    // How many straight edges a circle is made of. Godot's order marker asks
    // for 40, and ImGui takes the same number in the same place.
    int32_t segments{40};

    glm::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};

    bool visible{true};
};

// Lays its CHILDREN out in a row or a column instead of each one placing itself.
//
// Every UI element in this engine positions itself from an anchor and an
// offset, which means an author computes every position by hand and re-computes
// them all whenever anything changes size. A menu of five buttons is five
// offsets that have to agree; a label whose text grew moves nothing.
//
// A child is any UI entity whose HierarchyComponent names this one. The stack
// measures each of them, sizes itself to the result, places itself by its own
// anchor, and hands each child a rectangle - so the child's own anchor and
// offset are ignored while it is in a stack. That is the point: it is no longer
// deciding where it goes.
struct UIStackComponent {
    // Along x rather than down y. Godot spells these HBoxContainer and
    // VBoxContainer; the difference is one axis, so it is one bool.
    bool horizontal{false};

    // Where the whole BLOCK attaches, once its size is known. Setting this to
    // Center is Godot's CenterContainer - the group is centred, not each child
    // on the same point.
    UIAnchor anchor{UIAnchor::TopLeft};
    glm::vec2 offset{0.0f, 0.0f};

    // Between children, in authored units. Between, not after: n children have
    // n-1 gaps, and a stack that trails one is half a gap off centre.
    float spacing{8.0f};

    bool visible{true};
};

// Where an element sits among its siblings in a stack.
//
// entt's iteration order is not a contract - it depends on pool sizes and on
// what was created when - so "the order they were created in" is not something
// a menu can be built on. This is the same answer RenderableComponent::sortKey
// gives for draw order, and for the same reason.
//
// Absent means zero, and equal orders keep whatever order the view produced,
// which is stable within a run and is fine for children nobody ranked.
struct UIOrderComponent {
    int32_t order{0};

    // WHICH LAYER the element draws and hit-tests on. Godot spells this
    // CanvasLayer.layer.
    //
    // A separate field from `order` above, and it has to be, though it was one
    // field to begin with on the argument that a layer is "the same question at
    // a different scope". It is not, and a menu shows why: its buttons need
    // 0..3 to stack top to bottom, and they need one shared raised value to sit
    // above the backdrop that dims the game behind them. One integer cannot
    // carry both, and the failure is not subtle - the buttons take their
    // position in the column as their layer, lose the topmost test to their own
    // backdrop, and the menu cannot be clicked at all.
    //
    // Within a layer the type order still holds - shapes, panels, buttons,
    // fields, text - so a label still reads on top of its own backdrop without
    // anybody ranking it.
    int32_t layer{0};

    // ORDER WITHIN A LAYER (HK15), low drawn first: an element of a higher z is over every element of a lower one on its layer, whatever their types, and the
    // pointer goes to it first. Equal z keeps the type order above, so all zero is the picture it always was. Not `order`, which places a stack's children, and not
    // focus navigation's order, which is by where things are.
    int32_t z{0};
};

struct UITextComponent {
    std::string text{"Score: 0"};

    UIAnchor anchor{UIAnchor::TopLeft};
    glm::vec2 offset{24.0f, 24.0f};

    // Follow a point in the WORLD instead of an edge of the screen.
    //
    // A name plate over a unit, a damage number where the hit landed, a build
    // prompt above a foundation - none of those are anchored to a corner, and
    // there was no way to express them at all. With this set, the entity's own
    // world position is projected through the camera and `offset` is measured
    // from THAT, in the same authored units, with the text centred horizontally
    // on it rather than hung off an anchor.
    //
    // The entity therefore needs a transform, and normally is a child of the
    // thing it labels - so it follows for free through the hierarchy rather
    // than by anybody copying a position each frame.
    //
    // Culled when the point is behind the camera or outside the depth range,
    // which matters more than it sounds: without that check a label behind the
    // viewer projects to a mirrored position in front of it and reads as a
    // second unit that is not there.
    bool worldSpace{false};

    // Where a world-space label sits against its point, left to right.
    //
    // Center, the default, is what every world label did before this existed.
    // Left hangs the text's left edge from the point and Right its right edge,
    // which is what a label reading along a building's left side needs:
    // centred, its start moves with the length of the name, and no single
    // offset lines up "Farm" and "Town Hall". The vertical is unchanged -
    // centred on the point, then `offset` - and it places the box, so the
    // lines of a wrapped label still start at the box's left.
    //
    // Screen-space text ignores it: the anchor already decides which edge of
    // the screen the box hangs from.
    enum class Align { Left, Center, Right };
    Align align{Align::Center};

    // In authored units at the reference height, like every other UI size, so
    // text keeps its proportion of the screen rather than shrinking to nothing
    // on a large display.
    float fontSize{32.0f};
    // The named face (core/UIFonts.hpp) this label is drawn in, with that face's per-script fallback chain; empty is the ImGui default font, exactly as
    // before. A name nothing defined (or whose files could not be read) is the default too: a scene authored against a table does not break without it.
    std::string font;

    glm::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};

    // How wide a paragraph may be before it breaks, in authored units at the
    // reference height like every other size here. ZERO IS NO WRAPPING, which
    // is what every label had before this existed and is why it is the
    // default: a score, a timer and a unit name are one line by nature and a
    // wrap width imposed on them would be a limit nobody asked for.
    //
    // Without it a paragraph is one line. Not a clipped line or an ugly line -
    // a single line running off both edges of the display, which is what a
    // briefing screen, a debrief, a tooltip or a quest description is. The
    // only workaround was for the game to split the string itself, against
    // font metrics the engine has and did not expose, at a size the engine
    // scales and the game does not know.
    //
    // One number rather than a box, because that is the whole of the problem:
    // the height a paragraph needs is the ANSWER, not the question. A stack
    // measures a wrapped label at its wrapped height and gives it that much
    // room, which is the thing a fixed box cannot do.
    float wrapWidth{0.0f};

    // What happens when the text does not fit, and which way it reads (HU5, core/UIText.hpp). The defaults draw a label of Latin or unwrapped Japanese as before;
    // Arabic and Hebrew are joined and read right to left, and Japanese wraps between its characters. `maxWidth` and `maxLines` bound what `overflow` acts on;
    // `paragraphAlign` places the lines within the block (Start follows the text's direction); `direction` AsIs draws the string as it is stored.
    UIText::Overflow overflow{UIText::Overflow::Visible};
    int maxLines{0};
    float maxWidth{0.0f};
    float minFontScale{0.5f};
    UIText::Align paragraphAlign{UIText::Align::Start};
    UIText::Direction direction{UIText::Direction::Auto};

    // A drop shadow behind the glyphs. White text over a bright sky is
    // unreadable without one, and every HUD ends up wanting it.
    bool shadow{true};

    bool visible{true};

    // Localisation (HU4): when `textKey` is not empty and the registry has a Localisation (core/Localisation.hpp), the label draws that key's string in the current
    // language, with `args` put into its placeholders, in place of `text`. Empty (the default) or no Localisation: `text`, exactly as before. Presentation only.
    std::string textKey;
    std::vector<TextArg> args;
};

// A rectangle: a backdrop, a bar, a crosshair, a menu panel.
// A picture in the UI.
//
// The widget set was text, panel, button and field - four things, none of which
// can show an image. That is a minimap, a fog overlay, a portrait, an item
// icon, a logo and a crosshair, all absent for the same reason.
//
// The handle is OPAQUE, and deliberately a plain integer rather than a texture
// type. Components.hpp is included by gameplay code that must not need Vulkan
// or ImGui in its translation unit, and the UI draw path needs an ImTextureID -
// so the value is passed through untouched and interpreted only at the point of
// drawing. Zero means "nothing to draw", which is what an image whose texture
// has not finished uploading is.
//
// Get one from the renderer's UI image service, published in the registry
// context; it is the thing that owns the pixels and the device resources.
struct UIImageComponent {
    UIAnchor anchor{UIAnchor::TopLeft};
    glm::vec2 offset{24.0f, 24.0f};
    glm::vec2 size{128.0f, 128.0f};

    // An ImTextureID, carried as an integer. See the note above.
    //
    // FOR A GENERATED IMAGE (a minimap, fog of war, a portrait a game builds in memory): it is a runtime handle, never saved, and it is IGNORED when
    // `path` is set.
    uint64_t texture{0};

    // An image FILE, by asset path (S13): "assets/ui/crest.png". The UI image store reads it, caches it by path, and draws it; the component holds only
    // the path, so a hot reload (the watcher invalidates the store's entry) and a scene load need no handle to survive. Saved, as a path and its
    // identity (ComponentCodec writes it like every other asset reference), repointed when the file is moved (RepointAssets).
    //
    // HOW IT IS SAMPLED IS THE FILE'S, not the component's: the filter, and whether the transparent border is fixed, come from the .meta beside the
    // PNG, exactly as for a texture on a mesh ("Filter": "Nearest" is pixel art for a HUD). There is deliberately no filter field here: two users of
    // one file must not disagree about it, and a second place to say it would duplicate S15's import. Wrap and mip chain are ignored (a UI image is
    // one level and clamped).
    //
    // An image that cannot be read draws nothing and says so once in the log. Empty means "use `texture`", which is what the component always did.
    std::string path;

    // The sub-rectangle of the texture to show, 0..1. The whole thing by
    // default. An atlas is the reason this exists - one upload, many icons -
    // and a minimap that shows only the explored region is the other.
    glm::vec2 uvMin{0.0f, 0.0f};
    glm::vec2 uvMax{1.0f, 1.0f};

    // Multiplied into the image. White leaves it alone; alpha is what lets a
    // fog layer sit over a minimap, and what lets an unavailable icon grey out
    // without a second asset.
    glm::vec4 tint{1.0f, 1.0f, 1.0f, 1.0f};

    float cornerRadius{0.0f};

    // NINE-SLICE: how much of each edge of the texture is a border that must
    // not stretch, in TEXTURE PIXELS. All zero is the ordinary case - one
    // quad, the whole image stretched to the box - and is why zero is the
    // default.
    //
    // A panel, a button, a well and a tooltip are one PNG each with a bevel
    // or a rounded frame drawn into their corners. Stretched whole, those
    // corners smear with the box: a 32-pixel rounded corner on a 400-pixel
    // panel becomes a 400-pixel ellipse. The alternative was one asset per
    // distinct panel size, which is the state a HUD ends up in without this.
    //
    // Four numbers rather than one, because a frame is rarely square - a
    // title bar is taller than its sides, and a bottom edge with a shadow in
    // it is deeper than the top.
    //
    // The MIDDLE stretches, the four CORNERS never do, and the four EDGES
    // stretch along one axis only. That is the whole of the rule.
    struct Border {
        float left{0.0f};
        float top{0.0f};
        float right{0.0f};
        float bottom{0.0f};
        // The edges and the middle are repeated instead of stretched (UICanvas::TileNine); with no border the picture is, over its uv window.
        bool tiled{false};

        bool any() const { return left > 0.0f || top > 0.0f || right > 0.0f || bottom > 0.0f; }
    };

    Border border;

    // How big the texture is, in pixels. Needed because the border is given
    // in texture pixels and the UV rectangle is a fraction: without the size
    // there is no way to turn "16 pixels of corner" into a UV offset, and
    // asking the author for a fraction instead would mean recomputing it
    // every time the art is re-exported at another resolution.
    //
    // Zero disables slicing whatever the border says, because a border
    // measured against an unknown size is a division.
    //
    // FOR AN IMAGE BY `path` the file's own size is used when this is zero ON EITHER AXIS (a size of 0 by 50 is not a size), asked of the store at draw time and NEVER
    // written back here: the scene would otherwise keep a derived number that goes stale when the art is re-exported at another size. A value that is above zero on both
    // axes is an authored override and wins, for either kind of image. (For a generated image, which has no file to ask, a zero on either axis still means no slicing.)
    glm::vec2 textureSize{0.0f, 0.0f};

    // HK15: stretched to the game rectangle's whole width or height, as UIPanelComponent's two flags do (UICanvas::Stretch), before the UVs and the tint:
    // a background bar or a full-screen picture at any aspect. The rectangle is what stretches, never the picture's coordinates.
    bool fillWidth{false};
    bool fillHeight{false};

    bool visible{true};
};

struct UIPanelComponent {
    UIAnchor anchor{UIAnchor::TopLeft};
    glm::vec2 offset{24.0f, 24.0f};
    glm::vec2 size{320.0f, 32.0f};

    // CONFINE EVERY DESCENDANT TO THIS RECTANGLE, in pixels, at draw and at
    // hit test alike.
    //
    // Without it an element whose contents outgrow their box paint straight
    // over the neighbouring panel: a long unit name, a six-figure resource
    // count, a wide tooltip, a list with one row too many. There was no way to
    // say "and no further" about anything.
    //
    // This is also the half of a scroll view the engine could not express. The
    // other half is arithmetic a game can already do - move the children up by
    // however far it has scrolled - but moving them without a clip just draws
    // them over whatever is above the panel, so the clip is the part that had
    // to be here.
    //
    // BOTH PASSES, and that is not an implementation detail. Clipping the
    // picture without clipping the hit test leaves a row scrolled out of sight
    // that still takes the click, which is this engine's own b918b84 defect
    // wearing different clothes: a hidden container whose children kept their
    // anchors piled invisible, clickable buttons on the screen centre.
    //
    // Nested clips INTERSECT, so a panel inside a panel is confined by both.
    bool clipsChildren{false};

    glm::vec4 color{0.0f, 0.0f, 0.0f, 0.55f};
    float cornerRadius{6.0f};

    // Fraction of the width actually drawn, which is what turns a rectangle
    // into a health or progress bar. 1 is a plain panel.
    float fill{1.0f};

    // Drawn behind the fill at full width, so a bar reads as "empty" rather
    // than as nothing at all when it runs low.
    bool drawTrack{false};
    glm::vec4 trackColor{0.0f, 0.0f, 0.0f, 0.45f};

    // Spread across the whole screen on this axis, whatever the screen is.
    //
    // The one shape an anchor and a size cannot express, and the one every
    // game reaches for first: a menu background, the dim behind a modal, the
    // strip a bottom bar sits on. The axis NOT filled keeps its anchor and
    // size, so "as wide as the screen, 132 tall, pinned to the bottom" is
    // fillWidth with everything else authored as usual.
    //
    // Applies to a panel placed from its own anchor. A panel inside a stack is
    // positioned by the stack, and filling an axis there would take it out of
    // the block it was measured into.
    bool fillWidth{false};
    bool fillHeight{false};

    bool visible{true};

    // Whether the game's tap is ITS: false (the default) for a panel, which is decoration - a health bar must not eat the taps meant for the world under it. A
    // panel that IS a lid, the dim behind a modal, sets it true and then takes the tap the way a button does. Either way a panel still covers what is beneath it
    // on a LOWER layer for the UI's own pointer (UIInput::Update): this decides only what the GAME sees, through ViewportInfo::pointerOverGame
    // (UIInput::ResolvePointerOwner, S14). Saved only when true, so a scene without the key keeps the default.
    bool blocksGame{false};
};

// A button's pictures, one per state (S14). Each is an image FILE by asset path, drawn through the same loader and cache as UIImageComponent::path (S13), so the
// filter - and a transparent border fixed - is the file's .meta's and there is no filter field here either. Empty everywhere is the ordinary case: the button is
// the colour fill it always was.
//
// WHICH ONE is chosen by UICanvas::ChooseSkinState (disabled, then pressed, then hovered, then focused, then normal), and a state whose path is empty draws the NORMAL
// one, so a skin of one picture is a skin. A path that names a file that cannot be read (or has not been read yet) draws the colour fill instead, so a button is
// never invisible while its art loads. The picture is cut nine ways when `border` is set, exactly as an image is (border in TEXTURE pixels, `textureSize` the file's own
// size when it is zero on either axis); the label is still drawn over it. Saved as one "Skin" object, written only when something in it is set.
struct UIStateSkin {
    std::string normal;
    std::string hover;
    std::string pressed;
    std::string disabled;
    std::string focused;

    UIImageComponent::Border border;
    glm::vec2 textureSize{0.0f, 0.0f};

    bool any() const {
        return !normal.empty() || !hover.empty() || !pressed.empty() || !disabled.empty() || !focused.empty() || border.any() ||
               textureSize.x != 0.0f || textureSize.y != 0.0f;
    }
};

// A button: a panel that knows it was touched.
//
// Deliberately one component rather than a panel plus a label plus a collider.
// A button is a single thing to the person authoring a menu, and splitting it
// into three entities that have to be kept aligned by hand is how menus end up
// with click targets that do not match what is drawn.
struct UIButtonComponent {
    std::string label{"Play"};

    UIAnchor anchor{UIAnchor::Center};
    glm::vec2 offset{0.0f, 0.0f};
    glm::vec2 size{280.0f, 64.0f};

    float fontSize{28.0f};
    // The caption's face (core/UIFonts.hpp); empty is the ImGui default font, as before.
    std::string font;
    float cornerRadius{10.0f};

    glm::vec4 color{0.16f, 0.17f, 0.21f, 0.96f};
    glm::vec4 hoverColor{0.24f, 0.26f, 0.32f, 0.98f};
    glm::vec4 pressColor{0.10f, 0.11f, 0.14f, 1.0f};
    glm::vec4 disabledColor{0.14f, 0.14f, 0.16f, 0.55f};
    glm::vec4 textColor{0.94f, 0.95f, 0.97f, 1.0f};

    // Pictures for the states (S14), in place of the colour fill; empty is the colour fill.
    UIStateSkin skin;

    // A caption wider than the button less 10 units a side (HU5): Visible runs out of it, as before; the others cut, mark or shrink it.
    UIText::Overflow overflow{UIText::Overflow::Visible};

    // Which way the caption reads, as UITextComponent::direction (HU5): AsIs draws the string as it is stored.
    UIText::Direction direction{UIText::Direction::Auto};

    bool visible{true};

    // A disabled button still draws - greyed - because a menu item that
    // vanishes when unavailable moves everything below it.
    bool enabled{true};

    // Whether a tap on this button is the UI's alone and the game under it does not see it (ViewportInfo::pointerOverGame is false for a tick that pointer owns:
    // UIInput::ResolvePointerOwner, S14). True by default, which is what a player expects of a menu; false makes the button click-through for the GAME (the button
    // itself still answers). A disabled button still blocks: it is drawn and it covers. Saved only when false.
    bool blocksGame{true};

    // Rebuilt from the pointer every frame and deliberately NOT serialised: a
    // button saved mid-press would come back stuck, and a click restored from
    // a snapshot would fire an action nobody asked for.
    bool hovered{false};
    bool pressed{false};
    bool clicked{false};

    // THE CLICK, LATCHED FOR THE TICK, which is not the frame.
    //
    // `clicked` above is true for exactly one FRAME, and scripts run on the
    // tick. Those are different periods and the mismatch is wrong in both
    // directions at once, which is the same bug the keyboard had and was fixed
    // for: a frame that runs no tick loses the click entirely - at 20 Hz on a
    // 144 Hz display that is six frames out of seven - and a frame that runs
    // three ticks reports the same click to all three, so one press of Buy
    // buys three.
    //
    // So the click is held from the frame that produced it until a tick takes
    // it, and exactly one tick sees it. `clicked` is left alone because the
    // renderer and the editor genuinely do want the frame's answer.
    //
    // Not serialised, for the reason above and more so: a latched click
    // restored from a snapshot would fire on the first tick after loading.
    bool clickPending{false};
    bool clickedThisTick{false};

    // As UITextComponent::textKey and args (HU4), for the caption: `label` is what draws when the key is empty.
    std::string textKey;
    std::vector<TextArg> args;
};

// A field: somewhere a player can type their name.
//
// The canvas could be read and not written to. It had text, panels and buttons,
// so a game could show a score and offer a menu, and could not ask a single
// question - which is why "nothing can accept a typed name" was a roadmap item
// rather than a missing widget.
//
// Built like the button, one component rather than a panel plus a label, for
// the same reason: a field is one thing to whoever is authoring the screen.
struct UITextFieldComponent {
    std::string text;

    // Shown, dimmed, while the field is empty. A blank box does not say what
    // it wants.
    std::string placeholder{"Enter your name"};

    UIAnchor anchor{UIAnchor::Center};
    glm::vec2 offset{0.0f, 0.0f};
    glm::vec2 size{360.0f, 56.0f};

    float fontSize{26.0f};
    // The face (core/UIFonts.hpp) the text, the placeholder and the caret are measured and drawn in; empty is the ImGui default font, as before.
    std::string font;
    float cornerRadius{8.0f};

    // CHARACTERS, not bytes, because that is what the author counting them can
    // see. Zero means no limit.
    int maxLength{24};

    glm::vec4 color{0.10f, 0.11f, 0.14f, 0.96f};
    glm::vec4 focusColor{0.13f, 0.15f, 0.20f, 0.98f};
    glm::vec4 borderColor{0.30f, 0.33f, 0.40f, 1.0f};
    glm::vec4 focusBorderColor{1.0f, 0.48f, 0.24f, 1.0f};
    glm::vec4 textColor{0.94f, 0.95f, 0.97f, 1.0f};
    glm::vec4 placeholderColor{0.55f, 0.58f, 0.64f, 1.0f};

    bool visible{true};
    bool enabled{true};

    // As UIButtonComponent::blocksGame: a tap on the field is the UI's and not the game's. True by default; saved only when false.
    bool blocksGame{true};

    // Runtime, and absent from the scene format for the same reason a button's
    // press flags are: a field saved mid-edit would come back focused, with a
    // caret in the middle of a name nobody is typing, and a `submitted` restored
    // from a Play snapshot would answer a question that was never asked.
    bool hovered{false};
    bool focused{false};

    // True for exactly one frame, when Enter was pressed while focused.
    bool submitted{false};

    // The same latch a button's click has (clickPending, clickedThisTick above), for the same
    // reason: `submitted` is a FRAME's answer and a script reads it inside a TICK, so a frame
    // that ran no tick lost the Enter and a frame that ran three answered the name box three
    // times. submitPending is set by the frame that saw the Enter and is held until a tick takes
    // it; submittedThisTick is what that tick - and only that tick - reads. UIInput owns both
    // (BeginTickClicks hands the latch over, DiscardPendingClicks drops it), and a REPLAYED tick
    // reports false: typed text is not part of a recording, so a submit cannot be replayed.
    // Neither is serialised, for the reasons above.
    bool submitPending{false};
    bool submittedThisTick{false};

    // Byte offset of the caret into `text`, always on a character boundary.
    int caret{0};

    // Editing on the screen (HU5): what is typed (and the placeholder) is joined and ordered as `direction` says, a right-to-left line or a mirrored HUD's starts at the
    // right, a line wider than the box follows the caret, the arrows move on the screen, and there is a selection (Shift, Ctrl+A, the mouse). Off (the default): the
    // text is drawn as stored from the left, the arrows move in the order typed, and there is none of that. Saved only when true.
    bool bidiEditing{false};

    // Runtime (bidiEditing), and absent from the scene format as the caret is: which side of the caret's boundary it is shown on (core/UIFieldText.hpp), the other end of
    // the selection (-1: none), how far a long line is moved left, and whether the mouse is dragging the selection.
    bool caretAfter{false};
    int selectionAnchor{-1};
    float textScroll{0.0f};
    bool selecting{false};

    // As UITextComponent::textKey and args (HU4), for the PLACEHOLDER only: `text` is what the player typed and is never translated.
    std::string textKey;
    std::vector<TextArg> args;

    // As UITextComponent::direction (HU5), for the PLACEHOLDER, and for what is typed when bidiEditing; otherwise what was typed is always drawn as stored.
    UIText::Direction direction{UIText::Direction::Auto};
};

// A toggle (S14): a box, a mark and a label that flips when it is clicked. Group 0 is a CHECKBOX (it flips alone); a group above zero is a RADIO group: checking one
// unchecks every other toggle of that group in the scene, and clicking the one already checked changes nothing (a group is never left with none by a click).
// The whole rectangle is the click target, the box is a square the rectangle's height at its left edge, and the label sits to the right of it.
//
// Built like the button, for the same reasons (one component, not a box plus a label plus a collider): hover and press are frame state, the click is the
// pointer's, and the VALUE is the author's and is saved. `changedPending` and `changedThisTick` are the value's latch - the same pair a button's click has - so a
// script (and a recording, S14 stage 3) hears a change on exactly one tick.
struct UIToggleComponent {
    std::string label{"Option"};
    // As UITextComponent::textKey and args (HU4), for the caption: `label` is what draws when the key is empty.
    std::string textKey;
    std::vector<TextArg> args;

    UIAnchor anchor{UIAnchor::Center};
    glm::vec2 offset{0.0f, 0.0f};
    glm::vec2 size{320.0f, 48.0f};

    float fontSize{26.0f};
    // The label's face (core/UIFonts.hpp); empty is the ImGui default font.
    std::string font;

    // Which way the label reads, as UITextComponent::direction (HU5): AsIs draws the string as it is stored.
    UIText::Direction direction{UIText::Direction::Auto};

    bool checked{false};

    // 0 is a checkbox, above 0 a radio group; every toggle with the same number is one group. A negative number is a checkbox.
    int group{0};

    glm::vec4 boxColor{0.16f, 0.17f, 0.21f, 0.96f};
    glm::vec4 hoverColor{0.24f, 0.26f, 0.32f, 0.98f};
    glm::vec4 pressColor{0.10f, 0.11f, 0.14f, 1.0f};
    glm::vec4 checkColor{1.0f, 0.48f, 0.24f, 1.0f};
    glm::vec4 textColor{0.94f, 0.95f, 0.97f, 1.0f};

    // Pictures for the two values, drawn in the box instead of the vector one; each an image file by asset path as UIStateSkin's are. An empty one draws the vector box
    // (and an image that cannot be read draws it too). Saved with the asset's identity beside the path.
    std::string onImage;
    std::string offImage;

    bool visible{true};
    // A disabled toggle still draws - dimmed - and still covers, like a button.
    bool enabled{true};

    // As UIButtonComponent::blocksGame. Saved only when false.
    bool blocksGame{true};

    // Runtime, and absent from the scene format for the reasons a button's are.
    bool hovered{false};
    bool pressed{false};

    // THE CHANGE, LATCHED FOR THE TICK, as a button's click is: the frame that flipped the value sets `changedPending`; the first tick after it reads
    // `changedThisTick` true and every later one false (UIInput::BeginTickClicks), and a frame that ran no tick and is not going to drops it
    // (UIInput::DiscardPendingClicks). Neither is serialised.
    bool changedPending{false};
    bool changedThisTick{false};
};

// A slider (S14): a track, a fill up to the handle, and a handle the pointer drags. The value runs from `minValue` to `maxValue` (snapped to `step` when it is above
// zero); a horizontal slider's minimum is at its left and a vertical one's at its BOTTOM (a fader). The whole rectangle is the hit target. The handle is a square the
// rectangle's cross-axis size, centred on the value, and the track is 40 percent of that thickness (UICanvas::SliderGeometry).
//
// The pointer rules are UICanvas::UpdateSlider's: a press on the handle keeps where it was grabbed, a press on the track jumps the handle to the pointer, the drag
// belongs to the slider until the pointer comes up whatever it crosses, and a value that moved sets the changed latch (as UIToggleComponent's).
struct UISliderComponent {
    // What a scene file says is taken as given: a value outside [minValue, maxValue], or off the step grid, is KEPT as written until the first thing that moves the slider (a
    // drag, a step, a script's write) repairs it, which is what makes a save, a load and a save byte stable (test_serialize). A radio group with two toggles checked is the same: kept,
    // and mended by the next choice.
    float value{0.5f};
    float minValue{0.0f};
    float maxValue{1.0f};
    // The increment a value snaps to, from `minValue`; zero or less is continuous. Also the amount a navigation step moves it (zero: a tenth of the range).
    float step{0.0f};
    bool horizontal{true};

    UIAnchor anchor{UIAnchor::Center};
    glm::vec2 offset{0.0f, 0.0f};
    glm::vec2 size{360.0f, 36.0f};

    glm::vec4 trackColor{0.16f, 0.17f, 0.21f, 0.96f};
    glm::vec4 fillColor{1.0f, 0.48f, 0.24f, 1.0f};
    glm::vec4 handleColor{0.94f, 0.95f, 0.97f, 1.0f};
    glm::vec4 handleHoverColor{1.0f, 1.0f, 1.0f, 1.0f};

    // Pictures in place of the vector track, fill and handle, each an image file by asset path (see UIStateSkin). The track is stretched over the track rectangle, the
    // fill is CROPPED to the filled part (so a fill that is art is not squashed as the value falls) and the handle is stretched over the handle square.
    std::string trackImage;
    std::string fillImage;
    std::string handleImage;

    bool visible{true};
    bool enabled{true};

    // As UIButtonComponent::blocksGame. Saved only when false.
    bool blocksGame{true};

    // Runtime, not saved.
    bool hovered{false};
    // Held, having been pressed on this slider; stays true while the pointer is dragged off it.
    bool dragging{false};
    // Where on the handle (along the slider's axis, in pixels) the press took it, so the handle does not jump to centre under the pointer.
    float grabOffset{0.0f};
    // Where the pointer was when the drag last read it (UISliderState::lastPointer); a held drag reads the pointer only when it has moved from here.
    glm::vec2 lastPointer{0.0f, 0.0f};

    // The change latch, as UIToggleComponent's. Neither is serialised.
    bool changedPending{false};
    bool changedThisTick{false};
};

} // namespace Supersonic
