#include "core/ComponentCodec.hpp"
#include "core/CompoundCollider.hpp"

#include "core/AnimationGraphSystem.hpp"
#include "core/JsonWriter.hpp"
#include "core/CameraFeel.hpp"
#include "core/PlayerAim.hpp"
#include "core/ViewSway.hpp"
#include "core/FiniteNumbers.hpp"
#include "core/JsonInts.hpp"
#include <vector>
#include <sstream>
#include "core/Log.hpp"
#include <limits>
#include <cmath>

#include "core/CameraRigCodec.hpp"
#include "core/CameraRig3D.hpp"
#include "core/CameraRig3DCodec.hpp"
#include "core/SplineCodec.hpp"
#include "core/Components.hpp"
#include "core/UINavigationNeighbours.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/OrderSystem.hpp"
#include "core/TouchControls.hpp"
#include "core/VisionSystem.hpp"
#include "core/HitboxSystem.hpp"
#include "core/NineSliceSystem.hpp"
#include "core/InverseKinematics.hpp"
#include "core/RagdollSystem.hpp"
#include "core/RootMotion.hpp"
#include "core/SocketSystem.hpp"
#include "core/SpriteEvents.hpp"
#include "core/AssetDatabase.hpp"
#include "core/Beam.hpp"
#include "core/Decals.hpp"
#include "core/EffectsWorld.hpp"
#include "core/WeaponEffects.hpp"
#include "core/TerrainGenerator.hpp"

#include <algorithm>

namespace Supersonic {

namespace ComponentCodec {
namespace {

// Every asset reference is written as a PAIR: the identity, and the path it had
// when it was saved.
//
// Both, not either. The identity is what survives a rename, and the path is
// what a person reading the file needs in order to know what the entry is - a
// scene full of thirty-two hex characters and nothing else is unreadable and
// unmergeable. The path is also the migration story: every scene written before
// identities existed has one and no identity, and goes on working.
//
// Empty identities are not written at all, so a project that has never been
// imported produces exactly the file it always did.
void writeAssetRef(std::ostream& out, const std::string& indent, const std::string& key,
                   const std::string& path, const char* trailing) {
    out << indent << "  \"" << key << "\": \"" << Json::Escape(path) << "\"";

    const std::string guid = AssetDatabase::Instance().GuidForPath(path);
    if (!guid.empty()) {
        out << ",\n" << indent << "  \"" << key << "Guid\": \"" << guid << "\"";
    }
    out << trailing;
}

// Where that reference points NOW.
//
// The identity wins when it resolves. When it does not, the saved path is used
// and the database counts it - see AssetDatabase::Resolve for why that has to
// be loud rather than quietly correct-looking.
std::string readAssetRef(const Json::Value& node, const std::string& key,
                         const std::string& fallback = "") {
    const std::string path = node[key].AsString(fallback);
    const std::string guid = node[key + "Guid"].AsString("");
    if (path.empty() && guid.empty()) return path;
    return AssetDatabase::Instance().Resolve(guid, path);
}

struct RegisteredComponent {
    std::string key;
    ComponentWriter writer;
    ComponentReader reader;
};

// A function-local static rather than a namespace-scope one: this lives in a
// static library linked into several binaries, and a function-local static has
// one definition however many translation units reach it. The same reason the
// profiler's accumulator is shaped this way.
std::vector<RegisteredComponent>& registeredComponents() {
    static std::vector<RegisteredComponent> registry;
    return registry;
}

} // namespace
} // namespace ComponentCodec


namespace {

// JSON has no way to spell inf or nan, and this codec's own reader rejects all
// three - parseNumber scans digits, '.', 'e' and sign, so "inf" is not even a
// number to it. A non-finite float therefore produced a file that could never
// be read back: Serialize reported "Saved 18 entities", and from then on the
// scene would not load, Play/Stop could not restore it, and undo popped the
// snapshot and dropped it.
//
// Reachable without a hostile file. The inspector draws Position and Scale with
// DragFloat's v_min and v_max both 0.0f, which tells ImGui not to clamp typed
// input, so ctrl-clicking a field and typing 1e40 is enough.
//
// Substituting keeps the file loadable, which is the property worth protecting:
// an entity in a strange place can be dragged back, a file that will not parse
// cannot. inf becomes the largest finite float rather than zero so "very far
// away" does not silently become "at the origin", and the caller is told.
float jsonSafe(float v, const char* field) {
    if (std::isfinite(v)) return v;
    const float replacement = std::isnan(v)
        ? 0.0f
        : std::copysign(std::numeric_limits<float>::max(), v);
    SUPERSONIC_LOG_WARN("ComponentCodec")
        << field << " was " << (std::isnan(v) ? "nan" : "infinite")
        << "; wrote " << replacement << " instead so the scene stays loadable";
    NoteSubstitution(field);
    return replacement;
}


void writeVec3(std::ostream& os, const glm::vec3& v, const char* field = "a vector") {
    os << "[" << jsonSafe(v.x, field) << ", " << jsonSafe(v.y, field)
       << ", " << jsonSafe(v.z, field) << "]";
}

glm::vec3 readVec3(const Json::Value& value, const glm::vec3& fallback) {
    const auto& arr = value.AsArray();
    if (arr.size() != 3) return fallback;
    return glm::vec3(arr[0].AsFloat(fallback.x),
                     arr[1].AsFloat(fallback.y),
                     arr[2].AsFloat(fallback.z));
}

void writeBool3(std::ostream& os, const glm::bvec3& v) {
    os << "[" << (v.x ? "true" : "false") << ", " << (v.y ? "true" : "false") << ", "
       << (v.z ? "true" : "false") << "]";
}

// All false when the key is missing, which is every scene written before the
// per-axis locks existed: they must load with nothing locked.
glm::bvec3 readBool3(const Json::Value& value) {
    const auto& arr = value.AsArray();
    if (arr.size() != 3) return glm::bvec3(false);
    return glm::bvec3(arr[0].AsBool(false), arr[1].AsBool(false), arr[2].AsBool(false));
}

glm::vec2 readVec2(const Json::Value& value, const glm::vec2& fallback) {
    const auto& arr = value.AsArray();
    if (arr.size() != 2) return fallback;
    return glm::vec2(arr[0].AsFloat(fallback.x),
                     arr[1].AsFloat(fallback.y));
}

// Clamped rather than cast straight through: an out-of-range value from a
// hand-edited scene would index past the anchor table and place the element
// at whatever happened to be in memory after it.
UIAnchor readAnchor(const Json::Value& value, UIAnchor fallback) {
    if (!value.IsNumber()) return fallback;
    const int raw = asI32(value.AsNumber(0.0));
    return static_cast<UIAnchor>(std::clamp(raw, 0, static_cast<int>(UIAnchor::BottomRight)));
}

// Does a scene's "Interpolated" value opt the entity in (card S17, review pass)? An object does, whatever it holds (it carries the distance), and so does the literal
// true. false and null are the two ways a person says no, so they do not; neither does a number, a text or an array, which nobody can have meant as either answer, and
// those are logged, so that a file that says "Interpolated": 1 is not silently the opposite of what it was written to be. (Until the review pass the KEY opted in and
// its value was not read, so "Interpolated": false switched it ON.)
bool InterpolatedKeyOptsIn(const Json::Value& value) {
    switch (value.GetType()) {
    case Json::Type::Object: return true;
    case Json::Type::Bool: return value.AsBool(false);
    case Json::Type::Null: return false;
    case Json::Type::Number:
    case Json::Type::String:
    case Json::Type::Array: break;
    }
    SUPERSONIC_LOG_WARN("ComponentCodec") << "A scene's \"Interpolated\" is neither an object nor true or false: the entity is not interpolated." << std::endl;
    return false;
}

// S10. The spelled-out words of the audio enums: a scene file is read by people, and a number would mean something else the
// day an enumerator moved. A word this build does not know is the default (the behaviour before the key existed), not an error.
const char* rolloffWord(AudioRolloff rolloff) {
    switch (rolloff) {
    case AudioRolloff::Linear: return "linear";
    case AudioRolloff::Logarithmic: return "logarithmic";
    case AudioRolloff::None: return "none";
    case AudioRolloff::Inverse: break;
    }
    return "inverse";
}

AudioRolloff readRolloff(const Json::Value& value) {
    const std::string word = value.AsString("inverse");
    if (word == "linear") return AudioRolloff::Linear;
    if (word == "logarithmic") return AudioRolloff::Logarithmic;
    if (word == "none") return AudioRolloff::None;
    return AudioRolloff::Inverse;
}

// X6. The emitter's enums, as words for the same reason. An unknown word is the default (Point, Legacy): a scene written by a newer
// build with a shape this one lacks loads as the emitter it was before shapes existed, not as a refusal.
const char* emitterShapeWord(EmitterShape shape) {
    switch (shape) {
    case EmitterShape::Sphere: return "sphere";
    case EmitterShape::Hemisphere: return "hemisphere";
    case EmitterShape::Cone: return "cone";
    case EmitterShape::Box: return "box";
    case EmitterShape::Circle: return "circle";
    case EmitterShape::Rectangle: return "rectangle";
    case EmitterShape::Edge: return "edge";
    case EmitterShape::Point: break;
    }
    return "point";
}

EmitterShape readEmitterShape(const Json::Value& value) {
    const std::string word = value.AsString("point");
    if (word == "sphere") return EmitterShape::Sphere;
    if (word == "hemisphere") return EmitterShape::Hemisphere;
    if (word == "cone") return EmitterShape::Cone;
    if (word == "box") return EmitterShape::Box;
    if (word == "circle") return EmitterShape::Circle;
    if (word == "rectangle") return EmitterShape::Rectangle;
    if (word == "edge") return EmitterShape::Edge;
    return EmitterShape::Point;
}

const char* emitterDirectionWord(EmitterDirection direction) {
    switch (direction) {
    case EmitterDirection::Outward: return "outward";
    case EmitterDirection::Axis: return "axis";
    case EmitterDirection::Spread: return "spread";
    case EmitterDirection::Legacy: break;
    }
    return "legacy";
}

EmitterDirection readEmitterDirection(const Json::Value& value) {
    const std::string word = value.AsString("legacy");
    if (word == "outward") return EmitterDirection::Outward;
    if (word == "axis") return EmitterDirection::Axis;
    if (word == "spread") return EmitterDirection::Spread;
    return EmitterDirection::Legacy;
}

const char* listenerSpaceWord(ListenerSpace space) {
    switch (space) {
    case ListenerSpace::PlaneXY: return "xy";
    case ListenerSpace::PlaneXZ: return "xz";
    case ListenerSpace::Spatial3D: break;
    }
    return "3d";
}

ListenerSpace readListenerSpace(const Json::Value& value) {
    const std::string word = value.AsString("3d");
    if (word == "xy") return ListenerSpace::PlaneXY;
    if (word == "xz") return ListenerSpace::PlaneXZ;
    return ListenerSpace::Spatial3D;
}

// "TextKey" and "Args" of a UI label, button or field (HU4). Written only when set, so a scene from before them saves byte for byte; `Args` is a list of
// [name, value] pairs, because the place of a pair is the number a `{1}` placeholder asks for.
// HU5 (core/UIText.hpp): the words a scene is written with for how a label overflows, lines up and reads. A word this build does not know is the default.
constexpr const char* kOverflowWords[] = {"Visible", "Clip", "Ellipsis", "ShrinkToFit"};
constexpr const char* kAlignWords[] = {"Start", "Left", "Center", "Right", "End"};
constexpr const char* kDirectionWords[] = {"Auto", "LeftToRight", "RightToLeft", "AsIs"};

template <typename E, size_t N>
E readWord(const Json::Value& value, const char* const (&words)[N], E fallback) {
    const std::string word = value.AsString("");
    for (size_t i = 0; i < N; ++i) {
        if (word == words[i]) return static_cast<E>(i);
    }
    return fallback;
}

void writeTextKey(std::ostream& out, const std::string& indent, const std::string& key, const std::vector<TextArg>& args) {
    if (!key.empty()) out << indent << "  \"TextKey\": \"" << Json::Escape(key) << "\",\n";
    if (args.empty()) return;
    out << indent << "  \"Args\": [";
    for (size_t i = 0; i < args.size(); ++i) {
        out << (i > 0 ? ", " : "") << "[\"" << Json::Escape(args[i].name) << "\", \"" << Json::Escape(args[i].value) << "\"]";
    }
    out << "],\n";
}

// The pairs of strings of an "Args" list; anything else in it is passed over.
std::vector<TextArg> readArgs(const Json::Value& node) {
    std::vector<TextArg> out;
    if (!node.IsArray()) return out;
    for (const Json::Value& pair : node.AsArray()) {
        if (!pair.IsArray() || pair.AsArray().size() != 2) continue;
        const Json::Value& name = pair.AsArray()[0];
        const Json::Value& value = pair.AsArray()[1];
        if (name.IsString() && value.IsString()) out.push_back({name.AsString(), value.AsString()});
    }
    return out;
}

glm::vec4 readVec4(const Json::Value& value, const glm::vec4& fallback) {
    const auto& arr = value.AsArray();
    if (arr.size() != 4) return fallback;
    return glm::vec4(arr[0].AsFloat(fallback.x),
                     arr[1].AsFloat(fallback.y),
                     arr[2].AsFloat(fallback.z),
                     arr[3].AsFloat(fallback.w));
}

} // namespace

namespace ComponentCodec {

void Write(entt::registry& registry, entt::entity entity, std::ostream& out,
           const std::string& indent, const TransformComponent* transformOverride) {
    // The backstop under jsonSafe: about a hundred fields below write straight to
    // the stream, and a NaN or infinity in any of them made the file unreadable.
    // A no-op when writeScene has already installed it.
    FiniteNumbersOnly finiteOnly(out);

    if (const auto* tag = registry.try_get<TagComponent>(entity)) {
        out << indent << "\"Tag\": \"" << Json::Escape(tag->tag) << "\",\n";
    }

    // SWITCHED OFF (InactiveComponent, core/Activation.hpp), written ONLY WHEN SET: an entity that is switched on - every
    // entity of every scene, prefab and snapshot that existed before the flag - writes no key and so the bytes it always
    // did. The flag is authored data and travels with a scene, a prefab (an instance spawned from an inactive prefab
    // starts inactive), a duplicate and every undo step. A trailing comma like every member above HasRenderable.
    if (registry.all_of<InactiveComponent>(entity)) {
        out << indent << "\"Active\": false,\n";
    }

    // KEPT WHEN THE GAME SWITCHES SCENE (PersistOnLoadComponent, core/PersistOnLoad.hpp, card S19), written ONLY WHEN SET, as the flag above is: an entity
    // that nothing keeps - every entity of every scene, prefab and snapshot that existed before the tag - writes no key and so the bytes it always did.
    // Authored data like Active: it travels with a scene, a prefab, a duplicate and every undo step. A trailing comma like the members around it.
    if (registry.all_of<PersistOnLoadComponent>(entity)) {
        out << indent << "\"PersistOnLoad\": true,\n";
    }

    // The groups, written only when there are any: a scene whose entities have none is the file it
    // always was. A trailing comma like every member above HasRenderable, which stays last. Written
    // from a normalised copy, so a component a game edited by hand and did not normalise still
    // produces the one canonical spelling (sorted, no repeats, no empty name) the reader and the
    // hash rely on. Shared by prefab save and the editor's duplicate, so groups travel with both.
    if (const auto* groups = registry.try_get<GroupsComponent>(entity)) {
        GroupsComponent canonical = *groups;
        canonical.normalise();
        if (!canonical.names.empty()) {
            out << indent << "\"Groups\": [";
            for (size_t i = 0; i < canonical.names.size(); ++i) {
                if (i > 0) out << ", ";
                out << "\"" << Json::Escape(canonical.names[i]) << "\"";
            }
            out << "],\n";
        }
    }

    if (const auto* transform =
            transformOverride != nullptr ? transformOverride : registry.try_get<TransformComponent>(entity)) {
        out << indent << "\"Transform\": {\n";
        out << indent << "  \"Position\": "; writeVec3(out, transform->position); out << ",\n";
        out << indent << "  \"Rotation\": "; writeVec3(out, transform->rotation); out << ",\n";
        out << indent << "  \"Scale\": ";    writeVec3(out, transform->scale);    out << "\n";
        out << indent << "},\n";
    }

    if (const auto* mesh = registry.try_get<MeshComponent>(entity)) {
        out << indent << "\"Mesh\": {\n";
        out << indent << "  \"Primitive\": \"" << Json::Escape(mesh->primitiveType) << "\",\n";
        writeAssetRef(out, indent, "Path", mesh->filePath, "\n");
        out << indent << "},\n";
    }

    // HK3. Written only when there are levels, so every other scene, prefab and snapshot keeps its text; the hysteresis only when it is
    // not the default, and Unskinned only on a level that says it. The levels keep the author's order: the resolver sorts them.
    if (const auto* lod = registry.try_get<LodComponent>(entity); lod != nullptr && !lod->levels.empty()) {
        out << indent << "\"Lod\": {\n";
        if (lod->hysteresis != LodComponent{}.hysteresis) {
            out << indent << "  \"Hysteresis\": " << jsonSafe(lod->hysteresis, "LodComponent.hysteresis") << ",\n";
        }
        out << indent << "  \"Levels\": [\n";
        for (size_t i = 0; i < lod->levels.size(); ++i) {
            const LodLevel& level = lod->levels[i];
            out << indent << "    {\n";
            writeAssetRef(out, indent + "    ", "Mesh", level.filePath, ",\n");
            out << indent << "      \"Distance\": " << jsonSafe(level.distance, "LodComponent.levels.distance");
            if (level.unskinned) out << ",\n" << indent << "      \"Unskinned\": true";
            out << "\n" << indent << "    }" << (i + 1 < lod->levels.size() ? "," : "") << "\n";
        }
        out << indent << "  ]\n";
        out << indent << "},\n";
    }

    if (const auto* light = registry.try_get<LightComponent>(entity)) {
        out << indent << "\"Light\": {\n";
        out << indent << "  \"Type\": " << light->type << ",\n";
        out << indent << "  \"Direction\": "; writeVec3(out, light->direction); out << ",\n";
        out << indent << "  \"Color\": ";     writeVec3(out, light->color);     out << ",\n";
        out << indent << "  \"Ambient\": ";       writeVec3(out, light->ambient);       out << ",\n";
        out << indent << "  \"AmbientGround\": "; writeVec3(out, light->ambientGround); out << ",\n";
        out << indent << "  \"Intensity\": " << light->intensity << ",\n";
        out << indent << "  \"Range\": " << light->range << ",\n";
        out << indent << "  \"InnerAngle\": " << light->innerAngle << ",\n";
        out << indent << "  \"OuterAngle\": " << light->outerAngle << ",\n";
        out << indent << "  \"CastsShadow\": " << (light->castsShadow ? "true" : "false") << "\n";
        out << indent << "},\n";
    }

    // Its own key rather than a Type of "Light": a 2D light shares no field with
    // a scene light but a colour, and a reader that met one inside "Light" would
    // make a PBR point light of it.
    if (const auto* light = registry.try_get<Light2DComponent>(entity)) {
        out << indent << "\"Light2D\": {\n";
        out << indent << "  \"Color\": ";
        writeVec3(out, light->color, "Light2DComponent.color");
        out << ",\n";
        out << indent << "  \"Intensity\": " << jsonSafe(light->intensity, "Light2DComponent.intensity") << ",\n";
        out << indent << "  \"Range\": " << jsonSafe(light->range, "Light2DComponent.range") << ",\n";
        out << indent << "  \"Height\": " << jsonSafe(light->height, "Light2DComponent.height") << ",\n";
        out << indent << "  \"Layers\": " << static_cast<int>(light->layers) << ",\n";
        // Only when set, so a light that is not baked saves to the text it
        // saved before the field existed.
        if (light->baked) out << indent << "  \"Baked\": true,\n";
        out << indent << "  \"Enabled\": " << (light->enabled ? "true" : "false") << "\n";
        out << indent << "},\n";
    }

    if (const auto* camera = registry.try_get<CameraComponent>(entity)) {
        out << indent << "\"Camera\": {\n";
        out << indent << "  \"Orthographic\": "
            << (camera->projection == CameraComponent::Projection::Orthographic
                    ? "true" : "false")
            << ",\n";
        // A camera a 3D rig drives (HU18) is written with its authored lens while it still has what the rig wrote: the driven one is not the camera's own.
        const auto* rigged = registry.try_get<RiggedCameraComponent>(entity);
        const float orthoHeight = rigged != nullptr && camera->orthoHeight == rigged->drivenOrthoHeight ? rigged->orthoHeight : camera->orthoHeight;
        const float fov = rigged != nullptr && camera->fov == rigged->drivenFov ? rigged->fov : camera->fov;
        out << indent << "  \"OrthoHeight\": " << orthoHeight << ",\n";
        out << indent << "  \"FOV\": " << fov << ",\n";
        out << indent << "  \"NearPlane\": " << camera->nearPlane << ",\n";
        out << indent << "  \"FarPlane\": " << camera->farPlane << ",\n";
        out << indent << "  \"Position\": "; writeVec3(out, camera->position); out << ",\n";
        out << indent << "  \"Yaw\": " << camera->yaw << ",\n";
        out << indent << "  \"Pitch\": " << camera->pitch << ",\n";
        out << indent << "  \"MovementSpeed\": " << camera->movementSpeed << ",\n";
        out << indent << "  \"MouseSensitivity\": " << camera->mouseSensitivity << ",\n";
        out << indent << "  \"FlyControls\": "
            << (camera->flyControlsEnabled ? "true" : "false") << ",\n";
        // aspect is not persisted: it is recomputed from the viewport panel
        // every frame, so a stored value would be wrong on any other layout.
        out << indent << "  \"IsPrimary\": " << (camera->isPrimary ? "true" : "false");
        // HP2: each written only when it is not the default, so a camera that sets none of them is the object it always was, byte for byte.
        if (!camera->enabled) out << ",\n" << indent << "  \"Enabled\": false";
        if (camera->priority != 0) out << ",\n" << indent << "  \"Priority\": " << camera->priority;
        if (camera->renderLayerMask != kAllRenderLayers) out << ",\n" << indent << "  \"RenderLayerMask\": " << camera->renderLayerMask;
        if (camera->clearMode != CameraClearMode::Colour) {
            out << ",\n" << indent << "  \"ClearMode\": \"" << (camera->clearMode == CameraClearMode::DepthOnly ? "DepthOnly" : "None") << "\"";
        }
        // HP3: the same rule as above, each only when it is not the default.
        if (!camera->targetTexture.empty()) out << ",\n" << indent << "  \"TargetTexture\": \"" << Json::Escape(std::string(camera->targetTexture.view())) << "\"";
        if (camera->targetWidth != CameraComponent{}.targetWidth) out << ",\n" << indent << "  \"TargetWidth\": " << camera->targetWidth;
        if (camera->targetHeight != CameraComponent{}.targetHeight) out << ",\n" << indent << "  \"TargetHeight\": " << camera->targetHeight;
        if (camera->targetInterval != CameraComponent{}.targetInterval) out << ",\n" << indent << "  \"TargetInterval\": " << camera->targetInterval;
        if (camera->targetFollowsMain) out << ",\n" << indent << "  \"TargetFollowsMain\": true";
        out << "\n";
        out << indent << "},\n";
    }

    if (const auto* mat = registry.try_get<MaterialComponent>(entity)) {
        out << indent << "\"Material\": {\n";
        out << indent << "  \"Unlit\": " << (mat->unlit ? "true" : "false") << ",\n";
        out << indent << "  \"Albedo\": [" << mat->albedoColor.x << ", " << mat->albedoColor.y << ", "
             << mat->albedoColor.z << ", " << mat->albedoColor.w << "],\n";
        writeAssetRef(out, indent, "AlbedoTexture", mat->albedoTexturePath, ",\n");
        writeAssetRef(out, indent, "NormalTexture", mat->normalTexturePath, ",\n");
        writeAssetRef(out, indent, "OrmTexture", mat->ormTexturePath, ",\n");
        // Written only when named, and the 2D block below only when it differs
        // from the default: a scene that never used either saves to the bytes it
        // saved before they existed.
        if (!mat->overlayTexturePath.empty()) {
            writeAssetRef(out, indent, "OverlayTexture", mat->overlayTexturePath, ",\n");
        }
        if (!mat->glossTexturePath.empty()) {
            writeAssetRef(out, indent, "GlossTexture", mat->glossTexturePath, ",\n");
        }
        // HK12: only when named, so a scene that never used one saves to the bytes it did.
        if (!mat->emissiveTexturePath.empty()) {
            writeAssetRef(out, indent, "EmissiveTexture", mat->emissiveTexturePath, ",\n");
        }
        // Only when set, like the maps above: a scene that never clamped saves
        // to the bytes it saved before the switch existed.
        if (mat->clampToEdge) {
            out << indent << "  \"ClampToEdge\": true,\n";
        }
        if (mat->groundBias) {
            out << indent << "  \"GroundBias\": true,\n";
        }
        // A game's surface shader and its twelve numbers (HK9), each only when set.
        if (!mat->surfaceShaderPath.empty()) {
            writeAssetRef(out, indent, "SurfaceShader", mat->surfaceShaderPath, ",\n");
        }
        if (mat->surfaceParams != decltype(mat->surfaceParams){glm::vec4(0.0f), glm::vec4(0.0f), glm::vec4(0.0f)}) {
            out << indent << "  \"SurfaceParams\": [";
            for (size_t i = 0; i < mat->surfaceParams.size(); ++i) {
                const glm::vec4& p = mat->surfaceParams[i];
                out << (i == 0 ? "[" : ", [") << jsonSafe(p.x, "surfaceParams.x") << ", " << jsonSafe(p.y, "surfaceParams.y")
                    << ", " << jsonSafe(p.z, "surfaceParams.z") << ", " << jsonSafe(p.w, "surfaceParams.w") << "]";
            }
            out << "],\n";
        }
        if (mat->sprite2D != MaterialComponent::Sprite2DLight{}) {
            const MaterialComponent::Sprite2DLight& sprite = mat->sprite2D;
            out << indent << "  \"Sprite2D\": {\n";
            out << indent << "    \"Enabled\": " << (sprite.enabled ? "true" : "false") << ",\n";
            out << indent << "    \"Ambient\": ";
            writeVec3(out, sprite.ambient, "MaterialComponent.sprite2D.ambient");
            out << ",\n";
            out << indent << "    \"Height\": " << jsonSafe(sprite.height, "sprite2D.height") << ",\n";
            out << indent << "    \"LightMask\": " << static_cast<int>(sprite.lightMask) << ",\n";
            out << indent << "    \"NormalYDown\": " << (sprite.normalYDown ? "true" : "false") << ",\n";
            out << indent << "    \"OverlayStrength\": "
                << jsonSafe(sprite.overlayStrength, "sprite2D.overlayStrength");
            // The stand-up and the highlight only when either differs from
            // its default, for the reason the block itself is conditional: a
            // sprite that uses neither saves to the text it saved before them.
            const MaterialComponent::Sprite2DLight defaults{};
            if (sprite.vertical != defaults.vertical || sprite.verticalBaseY != defaults.verticalBaseY) {
                out << ",\n" << indent << "    \"Vertical\": " << (sprite.vertical ? "true" : "false") << ",\n";
                out << indent << "    \"VerticalBaseY\": "
                    << jsonSafe(sprite.verticalBaseY, "sprite2D.verticalBaseY");
            }
            if (sprite.specularStrength != defaults.specularStrength ||
                sprite.specularPower != defaults.specularPower) {
                out << ",\n" << indent << "    \"SpecularStrength\": "
                    << jsonSafe(sprite.specularStrength, "sprite2D.specularStrength") << ",\n";
                out << indent << "    \"SpecularPower\": "
                    << jsonSafe(sprite.specularPower, "sprite2D.specularPower");
            }
            // The baked eye and the pass's alpha test likewise, each only when
            // it differs from its default.
            if (sprite.bakedEye != defaults.bakedEye || sprite.bakedEyeY != defaults.bakedEyeY) {
                out << ",\n" << indent << "    \"BakedEye\": " << (sprite.bakedEye ? "true" : "false") << ",\n";
                out << indent << "    \"BakedEyeY\": " << jsonSafe(sprite.bakedEyeY, "sprite2D.bakedEyeY");
            }
            if (sprite.lightAlphaTest != defaults.lightAlphaTest) {
                out << ",\n" << indent << "    \"LightAlphaTest\": " << (sprite.lightAlphaTest ? "true" : "false");
            }
            if (sprite.lightShadows != defaults.lightShadows) {
                out << ",\n" << indent << "    \"LightShadows\": " << (sprite.lightShadows ? "true" : "false");
            }
            out << "\n";
            out << indent << "  },\n";
        }
        // HK11: written only when the block differs from the default, so a scene that never used one saves to the bytes it did; a block switched off
        // keeps what it names, or the next save or undo would lose it.
        if (mat->soilBlend != MaterialComponent::SoilBlend{}) {
            const MaterialComponent::SoilBlend& soil = mat->soilBlend;
            const std::string inner = indent + "  ";
            out << inner << "\"SoilBlend\": {\n";
            out << inner << "  \"Enabled\": " << (soil.enabled ? "true" : "false") << ",\n";
            writeAssetRef(out, inner, "WeightMap", soil.weightMapPath, ",\n");
            writeAssetRef(out, inner, "SoilA", soil.soilAPath, ",\n");
            writeAssetRef(out, inner, "SoilB", soil.soilBPath, ",\n");
            writeAssetRef(out, inner, "SoilC", soil.soilCPath, ",\n");
            writeAssetRef(out, inner, "SoilD", soil.soilDPath, ",\n");
            out << inner << "  \"Scale\": " << jsonSafe(soil.scale, "soilBlend.scale") << "\n";
            out << inner << "},\n";
        }
        out << indent << "  \"OcclusionStrength\": "
            << jsonSafe(mat->occlusionStrength, "occlusionStrength") << ",\n";
        out << indent << "  \"Roughness\": " << mat->roughness << ",\n";
        out << indent << "  \"Metallic\": " << mat->metallic << ",\n";
        out << indent << "  \"AO\": " << mat->ao << ",\n";
        // The asset link, not just the values it resolves to. A scene that
        // stored only the resolved numbers would silently detach every
        // entity from its shared material the first time it was saved.
        out << indent << "  \"Emissive\": ";
        writeVec3(out, mat->emissiveColor, "MaterialComponent.emissiveColor");
        out << ",\n";
        out << indent << "  \"EmissiveStrength\": " << jsonSafe(mat->emissiveStrength, "emissiveStrength") << ",\n";
        out << indent << "  \"Transparent\": " << (mat->transparent ? "true" : "false") << ",\n";
        out << indent << "  \"Blend\": \""
            << (mat->blend == MaterialComponent::BlendMode::Additive        ? "Additive"
                : mat->blend == MaterialComponent::BlendMode::Premultiplied ? "Premultiplied"
                                                                            : "Alpha")
            << "\",\n";
        out << indent << "  \"AlphaCutoff\": " << jsonSafe(mat->alphaCutoff, "alphaCutoff") << ",\n";
        // The three authored numbers, and not uvSlot - that is renderer scratch
        // and means nothing outside the frame that wrote it.
        out << indent << "  \"UvScale\": [" << jsonSafe(mat->uvScale.x, "uvScale.x")
            << ", " << jsonSafe(mat->uvScale.y, "uvScale.y") << "],\n";
        out << indent << "  \"UvRotation\": " << jsonSafe(mat->uvRotation, "uvRotation") << ",\n";
        out << indent << "  \"UvOffset\": [" << jsonSafe(mat->uvOffset.x, "uvOffset.x")
            << ", " << jsonSafe(mat->uvOffset.y, "uvOffset.y") << "],\n";
        writeAssetRef(out, indent, "Asset", mat->materialPath, "\n");
        out << indent << "},\n";
    }

    if (const auto* surfaces = registry.try_get<SurfaceOverridesComponent>(entity);
        surfaces && !surfaces->overrides.empty()) {
        out << indent << "\"SurfaceOverrides\": [\n";
        for (size_t i = 0; i < surfaces->overrides.size(); ++i) {
            const SurfaceOverride& entry = surfaces->overrides[i];
            out << indent << "  {\n";
            out << indent << "    \"Surface\": \"" << Json::Escape(entry.surface) << "\",\n";
            out << indent << "    \"Albedo\": [" << jsonSafe(entry.albedoColor.x, "override albedo")
                << ", " << jsonSafe(entry.albedoColor.y, "override albedo")
                << ", " << jsonSafe(entry.albedoColor.z, "override albedo")
                << ", " << jsonSafe(entry.albedoColor.w, "override albedo") << "],\n";
            out << indent << "    \"Roughness\": " << jsonSafe(entry.roughness, "override roughness") << ",\n";
            out << indent << "    \"Metallic\": " << jsonSafe(entry.metallic, "override metallic") << ",\n";
            out << indent << "    \"Emissive\": ";
            writeVec3(out, entry.emissiveColor, "SurfaceOverride.emissiveColor");
            out << ",\n";
            out << indent << "    \"EmissiveStrength\": "
                << jsonSafe(entry.emissiveStrength, "override emissiveStrength") << "\n";
            out << indent << "  }" << (i + 1 < surfaces->overrides.size() ? "," : "") << "\n";
        }
        out << indent << "],\n";
    }

    if (const auto* body = registry.try_get<RigidBodyComponent>(entity)) {
        out << indent << "\"RigidBody\": {\n";
        out << indent << "  \"Velocity\": "; writeVec3(out, body->velocity); out << ",\n";
        out << indent << "  \"Mass\": " << body->mass << ",\n";
        out << indent << "  \"UseGravity\": " << (body->useGravity ? "true" : "false") << ",\n";
        out << indent << "  \"Restitution\": " << body->restitution << ",\n";
        out << indent << "  \"Friction\": " << body->friction << ",\n";
        out << indent << "  \"LinearDamping\": " << body->linearDamping << ",\n";
        out << indent << "  \"AngularVelocity\": "; writeVec3(out, body->angularVelocity); out << ",\n";
        out << indent << "  \"AngularDamping\": " << body->angularDamping << ",\n";
        out << indent << "  \"FreezeRotation\": " << (body->freezeRotation ? "true" : "false") << ",\n";
        out << indent << "  \"LockPosition\": "; writeBool3(out, body->lockPosition); out << ",\n";
        out << indent << "  \"LockRotation\": "; writeBool3(out, body->lockRotation); out << ",\n";
        // Only the authored half. isSleeping, the timer and the position it
        // slept at are re-derived within half a second of the scene loading,
        // and writing them would let a scene be saved with a body asleep in
        // mid-air - which would then never fall.
        out << indent << "  \"AllowSleep\": " << (body->allowSleep ? "true" : "false") << ",\n";
        out << indent << "  \"IsKinematic\": " << (body->isKinematic ? "true" : "false");
        // Written only when set. Every scene saved before the key existed, and
        // every body that never asks for it, is the file it always was - which is
        // what lets a diff of a scene show a choice rather than a new key on
        // every body.
        if (body->integrateAfterSolve) {
            out << ",\n" << indent << "  \"IntegrateAfterSolve\": true";
        }
        // The three opt-in fields of S2, each only when it is not its default: a body that sets none writes the block it always did, byte for byte.
        if (body->gravityScale != 1.0f) out << ",\n" << indent << "  \"GravityScale\": " << jsonSafe(body->gravityScale, "RigidBody GravityScale");
        if (body->maxLinearSpeed != 0.0f) out << ",\n" << indent << "  \"MaxLinearSpeed\": " << jsonSafe(body->maxLinearSpeed, "RigidBody MaxLinearSpeed");
        if (body->maxFallSpeed != 0.0f) out << ",\n" << indent << "  \"MaxFallSpeed\": " << jsonSafe(body->maxFallSpeed, "RigidBody MaxFallSpeed");
        out << "\n";
        out << indent << "},\n";
    }

    // The character controller's AUTHORED fields (S2). Its runtime state is not scene data: Stop, load and undo reset it, like a sleeping flag.
    if (const auto* controller = registry.try_get<CharacterControllerComponent>(entity)) {
        out << indent << "\"CharacterController\": {\n";
        out << indent << "  \"Up\": "; writeVec3(out, controller->up, "CharacterController Up"); out << ",\n";
        out << indent << "  \"MaxSlopeDegrees\": " << jsonSafe(controller->maxSlopeDegrees, "CharacterController MaxSlopeDegrees") << ",\n";
        out << indent << "  \"StepHeight\": " << jsonSafe(controller->stepHeight, "CharacterController StepHeight") << ",\n";
        out << indent << "  \"SkinWidth\": " << jsonSafe(controller->skinWidth, "CharacterController SkinWidth") << ",\n";
        out << indent << "  \"SnapDistance\": " << jsonSafe(controller->snapDistance, "CharacterController SnapDistance") << ",\n";
        out << indent << "  \"MaxSlides\": " << controller->maxSlides << ",\n";
        out << indent << "  \"StopOnSlope\": " << (controller->stopOnSlope ? "true" : "false") << ",\n";
        out << indent << "  \"ConstantSpeedOnSlope\": " << (controller->constantSpeedOnSlope ? "true" : "false") << ",\n";
        out << indent << "  \"InheritPlatformVelocity\": " << (controller->inheritPlatformVelocity ? "true" : "false") << ",\n";
        out << indent << "  \"PushImpulse\": " << jsonSafe(controller->pushImpulse, "CharacterController PushImpulse") << "\n";
        out << indent << "},\n";
    }

    if (const auto* surface = registry.try_get<PhysicsMaterialComponent>(entity)) {
        out << indent << "\"PhysicsMaterial\": { \"Friction\": " << surface->friction
            << ", \"Restitution\": " << surface->restitution;
        // Only when it says something (HP14), so a scene without a surface is written as it always was.
        if (surface->surface != kDefaultSurface) out << ", \"Surface\": " << surface->surface;
        out << " },\n";
    }

    if (const auto* box = registry.try_get<BoxColliderComponent>(entity)) {
        out << indent << "\"BoxCollider\": { \"Size\": ";
        writeVec3(out, box->size);
        out << ", \"Center\": ";
        writeVec3(out, box->center, "BoxCollider.center");
        out << ", \"IsTrigger\": " << (box->isTrigger ? "true" : "false")
            << ", \"Layer\": " << box->layer
            << ", \"CollidesWith\": " << box->collidesWith << " },\n";
    }

    // Neither of these was written at all. A sphere collider therefore
    // vanished on Play, on Stop, on undo and on save - silently, because a
    // missing collider looks exactly like a body that was never given one.
    if (const auto* sphere = registry.try_get<SphereColliderComponent>(entity)) {
        out << indent << "\"SphereCollider\": { \"Radius\": " << sphere->radius
             << ", \"Center\": ";
        writeVec3(out, sphere->center, "SphereCollider.center");
        out << ", \"IsTrigger\": " << (sphere->isTrigger ? "true" : "false")
            << ", \"Layer\": " << sphere->layer
            << ", \"CollidesWith\": " << sphere->collidesWith << " },\n";
    }

    if (const auto* capsule = registry.try_get<CapsuleColliderComponent>(entity)) {
        out << indent << "\"CapsuleCollider\": { \"Radius\": " << capsule->radius
             << ", \"Height\": " << capsule->height
             << ", \"Center\": ";
        writeVec3(out, capsule->center, "CapsuleCollider.center");
        out << ", \"IsTrigger\": " << (capsule->isTrigger ? "true" : "false")
            << ", \"Layer\": " << capsule->layer
            << ", \"CollidesWith\": " << capsule->collidesWith << " },\n";
    }

    if (const auto* compound = registry.try_get<CompoundColliderComponent>(entity)) {
        // HP12. Every part's every field that its shape reads.
        out << indent << "\"CompoundCollider\": { \"Parts\": [";
        const std::size_t count = CompoundCollider::Count(*compound);
        for (std::size_t i = 0; i < count; ++i) {
            const ColliderPart& part = compound->parts[i];
            out << (i == 0 ? "\n" : ",\n") << indent << "    { \"Shape\": \""
                << (part.shape == ColliderPart::Shape::Sphere ? "Sphere" : part.shape == ColliderPart::Shape::Capsule ? "Capsule" : "Box") << "\", \"Center\": ";
            writeVec3(out, part.center, "CompoundCollider.center");
            out << ", \"Rotation\": ";
            writeVec3(out, part.rotation, "CompoundCollider.rotation");
            out << ", \"Size\": ";
            writeVec3(out, part.size, "CompoundCollider.size");
            out << ", \"Radius\": " << jsonSafe(part.radius, "CompoundCollider.radius") << ", \"Height\": " << jsonSafe(part.height, "CompoundCollider.height")
                << ", \"IsTrigger\": " << (part.isTrigger ? "true" : "false") << ", \"Layer\": " << part.layer << ", \"CollidesWith\": " << part.collidesWith
                << ", \"Surface\": " << static_cast<uint32_t>(part.surface) << " }";
        }
        out << (count == 0 ? "" : "\n" + indent + "  ") << "] },\n";
    }

    if (const auto* joint = registry.try_get<JointComponent>(entity)) {
        // connectedBody is NOT here. An entt handle carries a version and is
        // recycled, so persisting one reattaches to whatever occupies that slot
        // next time - which is why SceneSerializer writes parent links as an
        // index into its own entity array, and why it writes this one too.
        //
        // The consequence, and it is the right one: a PREFAB carrying a joint
        // keeps its shape and loses its other end, because the entity it was
        // pointing at is not part of the prefab.
        out << indent << "\"Joint\": { \"Type\": " << static_cast<uint32_t>(joint->type)
            << ", \"Anchor\": ";
        writeVec3(out, joint->anchor, "Joint.anchor");
        out << ", \"ConnectedAnchor\": ";
        writeVec3(out, joint->connectedAnchor, "Joint.connectedAnchor");
        out << ", \"Axis\": ";
        writeVec3(out, joint->axis, "Joint.axis");
        out << ", \"ConnectedAxis\": ";
        writeVec3(out, joint->connectedAxis, "Joint.connectedAxis");
        out << ", \"Distance\": " << joint->distance
            << ", \"Rope\": " << (joint->rope ? "true" : "false")
            << ", \"UseLimit\": " << (joint->useLimit ? "true" : "false")
            << ", \"MinAngle\": " << jsonSafe(joint->minAngle, "Joint.minAngle")
            << ", \"MaxAngle\": " << jsonSafe(joint->maxAngle, "Joint.maxAngle")
            << ", \"UseSpring\": " << (joint->useSpring ? "true" : "false")
            << ", \"SpringFrequency\": "
            << jsonSafe(joint->springFrequency, "Joint.springFrequency")
            << ", \"SpringDamping\": " << jsonSafe(joint->springDamping, "Joint.springDamping")
            << ", \"SpringRestAngle\": "
            << jsonSafe(joint->springRestAngle, "Joint.springRestAngle")
            << ", \"UseMotor\": " << (joint->useMotor ? "true" : "false")
            << ", \"MotorSpeed\": " << jsonSafe(joint->motorSpeed, "Joint.motorSpeed")
            << ", \"MaxMotorTorque\": "
            << jsonSafe(joint->maxMotorTorque, "Joint.maxMotorTorque")
            << ", \"BreakForce\": " << jsonSafe(joint->breakForce, "Joint.breakForce")
            << ", \"BreakTorque\": " << jsonSafe(joint->breakTorque, "Joint.breakTorque")
            << ", \"SolveOrder\": " << joint->solveOrder
            << ", \"Stiffness\": " << joint->stiffness
            << ", \"Enabled\": " << (joint->enabled ? "true" : "false");
        // Only when it is set: a world that never set it writes the line it always wrote, byte for byte.
        if (joint->collideConnected) out << ", \"CollideConnected\": true";
        // Only a cone twist has a cone, so every other joint writes the line it always wrote.
        if (joint->type == JointComponent::Type::ConeTwist) out << ", \"SwingLimit\": " << jsonSafe(joint->swingLimit, "Joint.swingLimit");
        out << " },\n";
        // `broken` is deliberately not written. A scene that reloaded with its
        // joints already snapped would be a level you could only play once.
    }

    if (const auto* hull = registry.try_get<ConvexHullColliderComponent>(entity)) {
        // The source is an ASSET reference like any other, so it carries its
        // identity beside its path - see AssetDatabase. A collider whose source
        // was renamed would otherwise fall back to a shape it can no longer
        // find, and a rock you can walk through is not an obvious symptom of a
        // rename.
        out << indent << "\"ConvexHullCollider\": {\n";
        writeAssetRef(out, indent, "Source", hull->sourcePath, ",\n");
        out << indent << "  \"Primitive\": \"" << Json::Escape(hull->sourcePrimitive) << "\",\n"
            << indent << "  \"IsTrigger\": " << (hull->isTrigger ? "true" : "false") << ",\n"
            << indent << "  \"Layer\": " << hull->layer << ",\n"
            << indent << "  \"CollidesWith\": " << hull->collidesWith << "\n"
            << indent << "},\n";
    }

    if (const auto* mesh = registry.try_get<MeshColliderComponent>(entity)) {
        // The source is an asset reference like the hull's, for the same reason: a level whose model was renamed is followed by its identity rather than left a level you fall through.
        out << indent << "\"MeshCollider\": {\n";
        writeAssetRef(out, indent, "Source", mesh->sourcePath, ",\n");
        out << indent << "  \"Primitive\": \"" << Json::Escape(mesh->sourcePrimitive) << "\",\n"
            << indent << "  \"DoubleSided\": " << (mesh->doubleSided ? "true" : "false") << ",\n"
            << indent << "  \"IsTrigger\": " << (mesh->isTrigger ? "true" : "false") << ",\n"
            << indent << "  \"Layer\": " << mesh->layer << ",\n"
            << indent << "  \"CollidesWith\": " << mesh->collidesWith;
        // Only when it says something (HP14), so a scene without them is written as it always was.
        if (!mesh->surfaces.empty()) {
            out << ",\n" << indent << "  \"Surfaces\": [";
            for (std::size_t i = 0; i < mesh->surfaces.size(); ++i) {
                if (i != 0) out << ", ";
                out << "[\"" << Json::Escape(mesh->surfaces[i].name) << "\", " << static_cast<uint32_t>(mesh->surfaces[i].surface) << "]";
            }
            out << "]";
        }
        out << "\n" << indent << "},\n";
    }

    if (const auto* terrain = registry.try_get<HeightfieldColliderComponent>(entity)) {
        if (terrain->sourcePath.empty()) {
            // The line it always was: a collider with no source (every procedural terrain) writes not one byte more, which is what lets the format stay as it is.
            out << indent << "\"HeightfieldCollider\": { \"Width\": " << terrain->width
                << ", \"Depth\": " << terrain->depth
                << ", \"HeightScale\": " << terrain->heightScale
                << ", \"Thickness\": " << terrain->thickness
                << ", \"IsTrigger\": " << (terrain->isTrigger ? "true" : "false")
                << ", \"Layer\": " << terrain->layer
                << ", \"CollidesWith\": " << terrain->collidesWith << " },\n";
        } else {
            // S25: a heightmap file the surface is read from. An asset reference like the hull's, so it carries its identity beside its path (a picture has one;
            // a raw file has none and is followed by its path). Width and Depth stay: a raw file has no header and they are its size.
            out << indent << "\"HeightfieldCollider\": {\n";
            writeAssetRef(out, indent, "Source", terrain->sourcePath, ",\n");
            out << indent << "  \"Width\": " << terrain->width << ",\n"
                << indent << "  \"Depth\": " << terrain->depth << ",\n"
                << indent << "  \"HeightScale\": " << terrain->heightScale << ",\n"
                << indent << "  \"Thickness\": " << terrain->thickness << ",\n"
                << indent << "  \"IsTrigger\": " << (terrain->isTrigger ? "true" : "false") << ",\n"
                << indent << "  \"Layer\": " << terrain->layer << ",\n"
                << indent << "  \"CollidesWith\": " << terrain->collidesWith << "\n"
                << indent << "},\n";
        }
    }

    if (const auto* listener = registry.try_get<AudioListenerComponent>(entity)) {
        out << indent << "\"AudioListener\": { \"IsPrimary\": "
             << (listener->isPrimary ? "true" : "false");
        // S10: written only when it is not the default, so a listener that hears in 3D is the line it always was.
        if (listener->space != ListenerSpace::Spatial3D) out << ", \"Space\": \"" << listenerSpaceWord(listener->space) << "\"";
        out << " },\n";
    }

    if (const auto* audio = registry.try_get<AudioSourceComponent>(entity)) {
        // voice/failedToLoad are runtime state owned by AudioSystem and are
        // deliberately not persisted.
        out << indent << "\"AudioSource\": {\n";
        writeAssetRef(out, indent, "Clip", audio->soundFile, ",\n");
        out << indent << "  \"Volume\": " << audio->volume << ",\n";
        out << indent << "  \"Pitch\": " << audio->pitch << ",\n";
        out << indent << "  \"Playing\": " << (audio->isPlaying ? "true" : "false") << ",\n";
        out << indent << "  \"Loop\": " << (audio->loop ? "true" : "false") << ",\n";
        out << indent << "  \"ReferenceDistance\": " << audio->referenceDistance << ",\n";
        out << indent << "  \"MaxDistance\": " << audio->maxDistance;
        // S10: each key only when it is not the default, so a source that does not use the new fields is the text it always
        // was. finishedFile and retryAfter are runtime state, like voice and failedToLoad, and are never written.
        if (audio->spatialBlend != 1.0f) out << ",\n" << indent << "  \"SpatialBlend\": " << audio->spatialBlend;
        if (audio->rolloff != AudioRolloff::Inverse) out << ",\n" << indent << "  \"Rolloff\": \"" << rolloffWord(audio->rolloff) << "\"";
        if (audio->rolloffFactor != 1.0f) out << ",\n" << indent << "  \"RolloffFactor\": " << audio->rolloffFactor;
        if (audio->group != "Sfx") out << ",\n" << indent << "  \"Group\": \"" << Json::Escape(audio->group) << "\"";
        if (audio->priority != 128) out << ",\n" << indent << "  \"Priority\": " << static_cast<int>(audio->priority);
        // S27: a sound cue (core/SoundCue.hpp), written only when set, so a source without one is the text it always was. The
        // cue's own state (the clip it chose, the multipliers, the count) is runtime and is never written.
        if (!audio->cue.empty()) out << ",\n" << indent << "  \"Cue\": \"" << Json::Escape(audio->cue) << "\"";
        // HK18: the distance rule's low-pass, written only when set.
        if (audio->lowPassAtMaxHz != 0.0f) out << ",\n" << indent << "  \"LowPassAtMaxHz\": " << audio->lowPassAtMaxHz;
        out << "\n" << indent << "},\n";
    }

    if (const auto* probe = registry.try_get<ReflectionProbeComponent>(entity)) {
        // resolvedSlot is runtime state owned by the renderer - which
        // descriptor this probe happened to be given - and is not persisted.
        out << indent << "\"ReflectionProbe\": {\n";
        out << indent << "  \"HalfExtent\": [" << probe->halfExtent.x << ", "
            << probe->halfExtent.y << ", " << probe->halfExtent.z << "],\n";
        out << indent << "  \"Hdri\": \"" << Json::Escape(probe->hdriPath) << "\",\n";
        out << indent << "  \"Intensity\": " << probe->intensity << "\n";
        out << indent << "},\n";
    }

    if (const auto* text = registry.try_get<UITextComponent>(entity)) {
        out << indent << "\"UIText\": {\n";
        out << indent << "  \"Text\": \"" << Json::Escape(text->text) << "\",\n";
        out << indent << "  \"Anchor\": " << static_cast<int>(text->anchor) << ",\n";
        out << indent << "  \"Offset\": [" << text->offset.x << ", " << text->offset.y << "],\n";
        out << indent << "  \"FontSize\": " << text->fontSize << ",\n";
        // Only when named, so a scene whose labels name no face saves again byte for byte (S13, core/UIFonts.hpp).
        if (!text->font.empty()) out << indent << "  \"Font\": \"" << Json::Escape(text->font) << "\",\n";
        out << indent << "  \"Color\": [" << text->color.x << ", " << text->color.y << ", "
             << text->color.z << ", " << text->color.w << "],\n";
        out << indent << "  \"WrapWidth\": " << text->wrapWidth << ",\n";
        // Only when set, so a scene saved before alignment existed saves
        // again byte for byte.
        if (text->align != UITextComponent::Align::Center) {
            out << indent << "  \"Align\": \""
                << (text->align == UITextComponent::Align::Left ? "Left" : "Right") << "\",\n";
        }
        // Only when set, so a screen-space label saves byte for byte as it did. It was never written at all (S13): every save, load, undo step and
        // Play/Stop turned a world-space label into a screen-space one.
        if (text->worldSpace) {
            out << indent << "  \"WorldSpace\": true,\n";
        }
        // HU5's, only when set, so every scene written before them saves byte for byte.
        if (text->overflow != UIText::Overflow::Visible) out << indent << "  \"Overflow\": \"" << kOverflowWords[static_cast<size_t>(text->overflow)] << "\",\n";
        if (text->maxLines != 0) out << indent << "  \"MaxLines\": " << text->maxLines << ",\n";
        if (text->maxWidth != 0.0f) out << indent << "  \"MaxWidth\": " << text->maxWidth << ",\n";
        if (text->minFontScale != 0.5f) out << indent << "  \"MinFontScale\": " << text->minFontScale << ",\n";
        if (text->paragraphAlign != UIText::Align::Start) out << indent << "  \"ParagraphAlign\": \"" << kAlignWords[static_cast<size_t>(text->paragraphAlign)] << "\",\n";
        if (text->direction != UIText::Direction::Auto) out << indent << "  \"Direction\": \"" << kDirectionWords[static_cast<size_t>(text->direction)] << "\",\n";
        out << indent << "  \"Shadow\": " << (text->shadow ? "true" : "false") << ",\n";
        writeTextKey(out, indent, text->textKey, text->args);
        out << indent << "  \"Visible\": " << (text->visible ? "true" : "false") << "\n";
        out << indent << "},\n";
    }

    if (const auto* button = registry.try_get<UIButtonComponent>(entity)) {
        // hovered/pressed/clicked are rebuilt from the pointer every frame and
        // are deliberately absent: a button saved mid-press would come back
        // stuck, and a restored click would fire an action nobody asked for.
        //
        // So are clickPending and clickedThisTick, and more so. Those hold a
        // click until a tick takes it, so a snapshot carrying one would fire it
        // on the first tick after the snapshot was restored - which is
        // precisely a Play-mode Stop and Start, so the button pressed just
        // before Stop would press itself again on the next Play.
        out << indent << "\"UIButton\": {\n";
        out << indent << "  \"Label\": \"" << Json::Escape(button->label) << "\",\n";
        out << indent << "  \"Anchor\": " << static_cast<int>(button->anchor) << ",\n";
        out << indent << "  \"Offset\": [" << button->offset.x << ", " << button->offset.y << "],\n";
        out << indent << "  \"Size\": [" << button->size.x << ", " << button->size.y << "],\n";
        out << indent << "  \"FontSize\": " << button->fontSize << ",\n";
        if (!button->font.empty()) out << indent << "  \"Font\": \"" << Json::Escape(button->font) << "\",\n";
        out << indent << "  \"CornerRadius\": " << button->cornerRadius << ",\n";
        out << indent << "  \"Color\": [" << button->color.x << ", " << button->color.y << ", "
             << button->color.z << ", " << button->color.w << "],\n";
        out << indent << "  \"HoverColor\": [" << button->hoverColor.x << ", " << button->hoverColor.y << ", "
             << button->hoverColor.z << ", " << button->hoverColor.w << "],\n";
        out << indent << "  \"PressColor\": [" << button->pressColor.x << ", " << button->pressColor.y << ", "
             << button->pressColor.z << ", " << button->pressColor.w << "],\n";
        out << indent << "  \"DisabledColor\": [" << button->disabledColor.x << ", " << button->disabledColor.y << ", "
             << button->disabledColor.z << ", " << button->disabledColor.w << "],\n";
        out << indent << "  \"TextColor\": [" << button->textColor.x << ", " << button->textColor.y << ", "
             << button->textColor.z << ", " << button->textColor.w << "],\n";
        if (button->overflow != UIText::Overflow::Visible) out << indent << "  \"Overflow\": \"" << kOverflowWords[static_cast<size_t>(button->overflow)] << "\",\n";
        if (button->direction != UIText::Direction::Auto) out << indent << "  \"Direction\": \"" << kDirectionWords[static_cast<size_t>(button->direction)] << "\",\n";
        out << indent << "  \"Enabled\": " << (button->enabled ? "true" : "false") << ",\n";
        if (!button->blocksGame) out << indent << "  \"BlocksGame\": false,\n";   // S14: written only when it is not the default, so a scene that never mentions it saves byte for byte
        if (button->skin.any()) {
            // S14: one "Skin" object, only when something in it is set, so a scene whose buttons are colour fills saves byte for byte. Each picture is an asset reference
            // (the path, and the file's identity beside it); an empty one is left out. Border and TextureSize are always written inside it, as the UIImage's are.
            const UIStateSkin& skin = button->skin;
            const std::string inner = indent + "  ";
            out << indent << "  \"Skin\": {\n";
            if (!skin.normal.empty())   writeAssetRef(out, inner, "Normal", skin.normal, ",\n");
            if (!skin.hover.empty())    writeAssetRef(out, inner, "Hover", skin.hover, ",\n");
            if (!skin.pressed.empty())  writeAssetRef(out, inner, "Pressed", skin.pressed, ",\n");
            if (!skin.disabled.empty()) writeAssetRef(out, inner, "Disabled", skin.disabled, ",\n");
            if (!skin.focused.empty())  writeAssetRef(out, inner, "Focused", skin.focused, ",\n");
            out << inner << "  \"Border\": [" << jsonSafe(skin.border.left, "UIButton.skin") << ", " << jsonSafe(skin.border.top, "UIButton.skin") << ", "
                << jsonSafe(skin.border.right, "UIButton.skin") << ", " << jsonSafe(skin.border.bottom, "UIButton.skin") << "],\n";
            out << inner << "  \"TextureSize\": [" << jsonSafe(skin.textureSize.x, "UIButton.skin") << ", " << jsonSafe(skin.textureSize.y, "UIButton.skin") << "]";
            if (skin.border.tiled) out << ",\n" << inner << "  \"Tiled\": true";
            out << "\n";
            out << indent << "  },\n";
        }
        writeTextKey(out, indent, button->textKey, button->args);
        out << indent << "  \"Visible\": " << (button->visible ? "true" : "false") << "\n";
        out << indent << "},\n";
    }

    if (const auto* field = registry.try_get<UITextFieldComponent>(entity)) {
        // focused, submitted and the caret are absent for the same reason the
        // button's press flags are: a field saved mid-edit would come back
        // focused with a caret in the middle of a name nobody is typing, and a
        // restored `submitted` would answer a question never asked.
        //
        // The TEXT is kept, because it is the answer - a scene that authored a
        // default in the box should come back with it.
        out << indent << "\"UITextField\": {\n";
        out << indent << "  \"Text\": \"" << Json::Escape(field->text) << "\",\n";
        out << indent << "  \"Placeholder\": \"" << Json::Escape(field->placeholder) << "\",\n";
        out << indent << "  \"Anchor\": " << static_cast<int>(field->anchor) << ",\n";
        out << indent << "  \"Offset\": [" << field->offset.x << ", " << field->offset.y << "],\n";
        out << indent << "  \"Size\": [" << field->size.x << ", " << field->size.y << "],\n";
        out << indent << "  \"FontSize\": " << field->fontSize << ",\n";
        if (!field->font.empty()) out << indent << "  \"Font\": \"" << Json::Escape(field->font) << "\",\n";
        out << indent << "  \"CornerRadius\": " << field->cornerRadius << ",\n";
        out << indent << "  \"MaxLength\": " << field->maxLength << ",\n";
        out << indent << "  \"Color\": [" << field->color.x << ", " << field->color.y << ", "
             << field->color.z << ", " << field->color.w << "],\n";
        out << indent << "  \"FocusColor\": [" << field->focusColor.x << ", " << field->focusColor.y << ", "
             << field->focusColor.z << ", " << field->focusColor.w << "],\n";
        out << indent << "  \"BorderColor\": [" << field->borderColor.x << ", " << field->borderColor.y << ", "
             << field->borderColor.z << ", " << field->borderColor.w << "],\n";
        out << indent << "  \"FocusBorderColor\": [" << field->focusBorderColor.x << ", "
             << field->focusBorderColor.y << ", " << field->focusBorderColor.z << ", "
             << field->focusBorderColor.w << "],\n";
        out << indent << "  \"TextColor\": [" << field->textColor.x << ", " << field->textColor.y << ", "
             << field->textColor.z << ", " << field->textColor.w << "],\n";
        out << indent << "  \"PlaceholderColor\": [" << field->placeholderColor.x << ", "
             << field->placeholderColor.y << ", " << field->placeholderColor.z << ", "
             << field->placeholderColor.w << "],\n";
        out << indent << "  \"Enabled\": " << (field->enabled ? "true" : "false") << ",\n";
        if (!field->blocksGame) out << indent << "  \"BlocksGame\": false,\n";   // S14, as the button's
        if (field->direction != UIText::Direction::Auto) out << indent << "  \"Direction\": \"" << kDirectionWords[static_cast<size_t>(field->direction)] << "\",\n";
        writeTextKey(out, indent, field->textKey, field->args);
        if (field->bidiEditing) out << indent << "  \"BidiEditing\": true,\n";
        out << indent << "  \"Visible\": " << (field->visible ? "true" : "false") << "\n";
        out << indent << "},\n";
    }

    // S14: a toggle and a slider. Written: everything authored. Never written: hovered, pressed and the change latch (changedPending, changedThisTick), for the reasons a
    // button's press flags are not. A slider's `value` and a toggle's `checked` are the authored answer and are kept. Optional keys are written only when they are not the
    // default (Group, Font, BlocksGame, the pictures), so a scene that uses none of them reads as short as it can.
    if (const auto* toggle = registry.try_get<UIToggleComponent>(entity)) {
        out << indent << "\"UIToggle\": {\n";
        out << indent << "  \"Label\": \"" << Json::Escape(toggle->label) << "\",\n";
        writeTextKey(out, indent, toggle->textKey, toggle->args);
        out << indent << "  \"Anchor\": " << static_cast<int>(toggle->anchor) << ",\n";
        out << indent << "  \"Offset\": [" << jsonSafe(toggle->offset.x, "UIToggle") << ", " << jsonSafe(toggle->offset.y, "UIToggle") << "],\n";
        out << indent << "  \"Size\": [" << jsonSafe(toggle->size.x, "UIToggle") << ", " << jsonSafe(toggle->size.y, "UIToggle") << "],\n";
        out << indent << "  \"FontSize\": " << jsonSafe(toggle->fontSize, "UIToggle") << ",\n";
        if (!toggle->font.empty()) out << indent << "  \"Font\": \"" << Json::Escape(toggle->font) << "\",\n";
        if (toggle->direction != UIText::Direction::Auto) out << indent << "  \"Direction\": \"" << kDirectionWords[static_cast<size_t>(toggle->direction)] << "\",\n";
        out << indent << "  \"Checked\": " << (toggle->checked ? "true" : "false") << ",\n";
        if (toggle->group != 0) out << indent << "  \"Group\": " << toggle->group << ",\n";
        out << indent << "  \"BoxColor\": [" << jsonSafe(toggle->boxColor.x, "UIToggle") << ", " << jsonSafe(toggle->boxColor.y, "UIToggle") << ", " << jsonSafe(toggle->boxColor.z, "UIToggle") << ", " << jsonSafe(toggle->boxColor.w, "UIToggle") << "],\n";
        out << indent << "  \"HoverColor\": [" << jsonSafe(toggle->hoverColor.x, "UIToggle") << ", " << jsonSafe(toggle->hoverColor.y, "UIToggle") << ", " << jsonSafe(toggle->hoverColor.z, "UIToggle") << ", " << jsonSafe(toggle->hoverColor.w, "UIToggle") << "],\n";
        out << indent << "  \"PressColor\": [" << jsonSafe(toggle->pressColor.x, "UIToggle") << ", " << jsonSafe(toggle->pressColor.y, "UIToggle") << ", " << jsonSafe(toggle->pressColor.z, "UIToggle") << ", " << jsonSafe(toggle->pressColor.w, "UIToggle") << "],\n";
        out << indent << "  \"CheckColor\": [" << jsonSafe(toggle->checkColor.x, "UIToggle") << ", " << jsonSafe(toggle->checkColor.y, "UIToggle") << ", " << jsonSafe(toggle->checkColor.z, "UIToggle") << ", " << jsonSafe(toggle->checkColor.w, "UIToggle") << "],\n";
        out << indent << "  \"TextColor\": [" << jsonSafe(toggle->textColor.x, "UIToggle") << ", " << jsonSafe(toggle->textColor.y, "UIToggle") << ", " << jsonSafe(toggle->textColor.z, "UIToggle") << ", " << jsonSafe(toggle->textColor.w, "UIToggle") << "],\n";
        if (!toggle->onImage.empty())  writeAssetRef(out, indent, "OnImage", toggle->onImage, ",\n");
        if (!toggle->offImage.empty()) writeAssetRef(out, indent, "OffImage", toggle->offImage, ",\n");
        out << indent << "  \"Enabled\": " << (toggle->enabled ? "true" : "false") << ",\n";
        if (!toggle->blocksGame) out << indent << "  \"BlocksGame\": false,\n";
        out << indent << "  \"Visible\": " << (toggle->visible ? "true" : "false") << "\n";
        out << indent << "},\n";
    }

    if (const auto* slider = registry.try_get<UISliderComponent>(entity)) {
        out << indent << "\"UISlider\": {\n";
        out << indent << "  \"Value\": " << jsonSafe(slider->value, "UISlider") << ",\n";
        out << indent << "  \"Min\": " << jsonSafe(slider->minValue, "UISlider") << ",\n";
        out << indent << "  \"Max\": " << jsonSafe(slider->maxValue, "UISlider") << ",\n";
        out << indent << "  \"Step\": " << jsonSafe(slider->step, "UISlider") << ",\n";
        out << indent << "  \"Horizontal\": " << (slider->horizontal ? "true" : "false") << ",\n";
        out << indent << "  \"Anchor\": " << static_cast<int>(slider->anchor) << ",\n";
        out << indent << "  \"Offset\": [" << jsonSafe(slider->offset.x, "UISlider") << ", " << jsonSafe(slider->offset.y, "UISlider") << "],\n";
        out << indent << "  \"Size\": [" << jsonSafe(slider->size.x, "UISlider") << ", " << jsonSafe(slider->size.y, "UISlider") << "],\n";
        out << indent << "  \"TrackColor\": [" << jsonSafe(slider->trackColor.x, "UISlider") << ", " << jsonSafe(slider->trackColor.y, "UISlider") << ", " << jsonSafe(slider->trackColor.z, "UISlider") << ", " << jsonSafe(slider->trackColor.w, "UISlider") << "],\n";
        out << indent << "  \"FillColor\": [" << jsonSafe(slider->fillColor.x, "UISlider") << ", " << jsonSafe(slider->fillColor.y, "UISlider") << ", " << jsonSafe(slider->fillColor.z, "UISlider") << ", " << jsonSafe(slider->fillColor.w, "UISlider") << "],\n";
        out << indent << "  \"HandleColor\": [" << jsonSafe(slider->handleColor.x, "UISlider") << ", " << jsonSafe(slider->handleColor.y, "UISlider") << ", " << jsonSafe(slider->handleColor.z, "UISlider") << ", " << jsonSafe(slider->handleColor.w, "UISlider") << "],\n";
        out << indent << "  \"HandleHoverColor\": [" << jsonSafe(slider->handleHoverColor.x, "UISlider") << ", " << jsonSafe(slider->handleHoverColor.y, "UISlider") << ", " << jsonSafe(slider->handleHoverColor.z, "UISlider") << ", " << jsonSafe(slider->handleHoverColor.w, "UISlider") << "],\n";
        if (!slider->trackImage.empty())  writeAssetRef(out, indent, "TrackImage", slider->trackImage, ",\n");
        if (!slider->fillImage.empty())   writeAssetRef(out, indent, "FillImage", slider->fillImage, ",\n");
        if (!slider->handleImage.empty()) writeAssetRef(out, indent, "HandleImage", slider->handleImage, ",\n");
        out << indent << "  \"Enabled\": " << (slider->enabled ? "true" : "false") << ",\n";
        if (!slider->blocksGame) out << indent << "  \"BlocksGame\": false,\n";
        out << indent << "  \"Visible\": " << (slider->visible ? "true" : "false") << "\n";
        out << indent << "},\n";
    }

    if (const auto* stick = registry.try_get<UIVirtualStickComponent>(entity)) {
        const auto colour = [](const glm::vec4& c, const char* field) {
            std::ostringstream text;
            text << "[" << jsonSafe(c.x, field) << ", " << jsonSafe(c.y, field) << ", " << jsonSafe(c.z, field) << ", " << jsonSafe(c.w, field) << "]";
            return text.str();
        };
        out << indent << "\"UIVirtualStick\": {\n";
        out << indent << "  \"Name\": \"" << Json::Escape(stick->name) << "\",\n";
        out << indent << "  \"AxisX\": \"" << Json::Escape(stick->axisX) << "\",\n";
        out << indent << "  \"AxisY\": \"" << Json::Escape(stick->axisY) << "\",\n";
        out << indent << "  \"Anchor\": " << static_cast<int>(stick->anchor) << ",\n";
        out << indent << "  \"Offset\": [" << jsonSafe(stick->offset.x, "UIVirtualStick") << ", " << jsonSafe(stick->offset.y, "UIVirtualStick") << "],\n";
        out << indent << "  \"Radius\": " << jsonSafe(stick->radius, "UIVirtualStick") << ",\n";
        out << indent << "  \"KnobRadius\": " << jsonSafe(stick->knobRadius, "UIVirtualStick") << ",\n";
        out << indent << "  \"DeadZone\": " << jsonSafe(stick->deadZone, "UIVirtualStick") << ",\n";
        out << indent << "  \"Color\": " << colour(stick->color, "UIVirtualStick") << ",\n";
        out << indent << "  \"KnobColor\": " << colour(stick->knobColor, "UIVirtualStick") << ",\n";
        out << indent << "  \"Visible\": " << (stick->visible ? "true" : "false") << "\n";
        out << indent << "},\n";
    }

    if (const auto* button = registry.try_get<UITouchButtonComponent>(entity)) {
        const auto colour = [](const glm::vec4& c, const char* field) {
            std::ostringstream text;
            text << "[" << jsonSafe(c.x, field) << ", " << jsonSafe(c.y, field) << ", " << jsonSafe(c.z, field) << ", " << jsonSafe(c.w, field) << "]";
            return text.str();
        };
        out << indent << "\"UITouchButton\": {\n";
        out << indent << "  \"Name\": \"" << Json::Escape(button->name) << "\",\n";
        out << indent << "  \"Action\": \"" << Json::Escape(button->action) << "\",\n";
        out << indent << "  \"Label\": \"" << Json::Escape(button->label) << "\",\n";
        writeTextKey(out, indent, button->textKey, button->args);
        out << indent << "  \"Anchor\": " << static_cast<int>(button->anchor) << ",\n";
        out << indent << "  \"Offset\": [" << jsonSafe(button->offset.x, "UITouchButton") << ", " << jsonSafe(button->offset.y, "UITouchButton") << "],\n";
        out << indent << "  \"Radius\": " << jsonSafe(button->radius, "UITouchButton") << ",\n";
        out << indent << "  \"FontSize\": " << jsonSafe(button->fontSize, "UITouchButton") << ",\n";
        if (!button->font.empty()) out << indent << "  \"Font\": \"" << Json::Escape(button->font) << "\",\n";
        out << indent << "  \"Color\": " << colour(button->color, "UITouchButton") << ",\n";
        out << indent << "  \"PressedColor\": " << colour(button->pressedColor, "UITouchButton") << ",\n";
        out << indent << "  \"TextColor\": " << colour(button->textColor, "UITouchButton") << ",\n";
        out << indent << "  \"Haptic\": " << jsonSafe(button->haptic, "UITouchButton") << ",\n";
        out << indent << "  \"Enabled\": " << (button->enabled ? "true" : "false") << ",\n";
        out << indent << "  \"Visible\": " << (button->visible ? "true" : "false") << "\n";
        out << indent << "},\n";
    }

    if (const auto* panel = registry.try_get<UIPanelComponent>(entity)) {
        out << indent << "\"UIPanel\": {\n";
        out << indent << "  \"Anchor\": " << static_cast<int>(panel->anchor) << ",\n";
        out << indent << "  \"Offset\": [" << panel->offset.x << ", " << panel->offset.y << "],\n";
        out << indent << "  \"Size\": [" << panel->size.x << ", " << panel->size.y << "],\n";
        out << indent << "  \"Color\": [" << panel->color.x << ", " << panel->color.y << ", "
             << panel->color.z << ", " << panel->color.w << "],\n";
        out << indent << "  \"CornerRadius\": " << panel->cornerRadius << ",\n";
        out << indent << "  \"Fill\": " << panel->fill << ",\n";
        out << indent << "  \"DrawTrack\": " << (panel->drawTrack ? "true" : "false") << ",\n";
        out << indent << "  \"TrackColor\": [" << panel->trackColor.x << ", " << panel->trackColor.y << ", "
             << panel->trackColor.z << ", " << panel->trackColor.w << "],\n";
        out << indent << "  \"FillWidth\": " << (panel->fillWidth ? "true" : "false") << ",\n";
        out << indent << "  \"FillHeight\": " << (panel->fillHeight ? "true" : "false") << ",\n";
        out << indent << "  \"ClipsChildren\": "
             << (panel->clipsChildren ? "true" : "false") << ",\n";
        if (panel->blocksGame) out << indent << "  \"BlocksGame\": true,\n";   // S14: a panel is decoration unless it asks to be a lid, so only true is written
        out << indent << "  \"Visible\": " << (panel->visible ? "true" : "false") << "\n";
        out << indent << "},\n";
    }

    if (const auto* shape = registry.try_get<UIShapeComponent>(entity)) {
        out << indent << "\"UIShape\": {\n";
        out << indent << "  \"Kind\": " << static_cast<int>(shape->kind) << ",\n";
        out << indent << "  \"WorldSpace\": " << (shape->worldSpace ? "true" : "false") << ",\n";
        out << indent << "  \"Anchor\": " << static_cast<int>(shape->anchor) << ",\n";
        out << indent << "  \"Offset\": [" << shape->offset.x << ", " << shape->offset.y << "],\n";
        out << indent << "  \"Radius\": " << shape->radius << ",\n";
        out << indent << "  \"Endpoint\": [" << shape->endpoint.x << ", " << shape->endpoint.y
             << ", " << shape->endpoint.z << "],\n";
        out << indent << "  \"Thickness\": " << shape->thickness << ",\n";
        out << indent << "  \"Segments\": " << shape->segments << ",\n";
        out << indent << "  \"Color\": [" << shape->color.x << ", " << shape->color.y << ", "
             << shape->color.z << ", " << shape->color.w << "],\n";
        out << indent << "  \"Visible\": " << (shape->visible ? "true" : "false") << "\n";
        out << indent << "},\n";
    }

    if (const auto* stack = registry.try_get<UIStackComponent>(entity)) {
        out << indent << "\"UIStack\": {\n";
        out << indent << "  \"Horizontal\": " << (stack->horizontal ? "true" : "false") << ",\n";
        out << indent << "  \"Anchor\": " << static_cast<int>(stack->anchor) << ",\n";
        out << indent << "  \"Offset\": [" << stack->offset.x << ", " << stack->offset.y << "],\n";
        out << indent << "  \"Spacing\": " << stack->spacing << ",\n";
        out << indent << "  \"Visible\": " << (stack->visible ? "true" : "false") << "\n";
        out << indent << "},\n";
    }

    // S13: a picture in the HUD, named by path. The path is an asset reference like a mesh's or a sound's (the path, and the file's identity beside it, so a
    // scene follows a renamed PNG). Written: everything authored. NEVER written: the `texture` handle (a runtime handle of the UI image store, meaningless in a
    // file), and a filter (how the file is sampled is its .meta's: two users of one file must not disagree). A zero `textureSize` is the derived case (the
    // store knows the file's size) and writes no key, so the scene never keeps a number that goes stale when the art is re-exported.
    if (const auto* image = registry.try_get<UIImageComponent>(entity)) {
        out << indent << "\"UIImage\": {\n";
        writeAssetRef(out, indent, "Path", image->path, ",\n");
        out << indent << "  \"Anchor\": " << static_cast<int>(image->anchor) << ",\n";
        out << indent << "  \"Offset\": [" << jsonSafe(image->offset.x, "UIImage") << ", " << jsonSafe(image->offset.y, "UIImage") << "],\n";
        out << indent << "  \"Size\": [" << jsonSafe(image->size.x, "UIImage") << ", " << jsonSafe(image->size.y, "UIImage") << "],\n";
        out << indent << "  \"UvMin\": [" << jsonSafe(image->uvMin.x, "UIImage") << ", " << jsonSafe(image->uvMin.y, "UIImage") << "],\n";
        out << indent << "  \"UvMax\": [" << jsonSafe(image->uvMax.x, "UIImage") << ", " << jsonSafe(image->uvMax.y, "UIImage") << "],\n";
        out << indent << "  \"Tint\": [" << jsonSafe(image->tint.x, "UIImage") << ", " << jsonSafe(image->tint.y, "UIImage") << ", " << jsonSafe(image->tint.z, "UIImage") << ", " << jsonSafe(image->tint.w, "UIImage") << "],\n";
        out << indent << "  \"CornerRadius\": " << jsonSafe(image->cornerRadius, "UIImage") << ",\n";
        out << indent << "  \"Border\": [" << jsonSafe(image->border.left, "UIImage") << ", " << jsonSafe(image->border.top, "UIImage") << ", " << jsonSafe(image->border.right, "UIImage") << ", " << jsonSafe(image->border.bottom, "UIImage") << "],\n";
        if (image->textureSize.x != 0.0f || image->textureSize.y != 0.0f) {
            out << indent << "  \"TextureSize\": [" << jsonSafe(image->textureSize.x, "UIImage") << ", " << jsonSafe(image->textureSize.y, "UIImage") << "],\n";
        }
        if (image->border.tiled) out << indent << "  \"Tiled\": true,\n";
        // HK15: only when true, so a scene that fills nothing saves byte for byte as before.
        if (image->fillWidth) out << indent << "  \"FillWidth\": true,\n";
        if (image->fillHeight) out << indent << "  \"FillHeight\": true,\n";
        out << indent << "  \"Visible\": " << (image->visible ? "true" : "false") << "\n";
        out << indent << "},\n";
    }

    // Written whenever it is present, including at zero. Zero is the default,
    // but an author who set it back to zero on purpose meant that, and dropping
    // it would silently re-rank the element behind anything that kept its own.
    if (const auto* ordering = registry.try_get<UIOrderComponent>(entity)) {
        out << indent << "\"UIOrder\": {\n";
        out << indent << "  \"Order\": " << ordering->order << ",\n";
        out << indent << "  \"Layer\": " << ordering->layer;
        // HK15: only when non-zero, so a scene ranked before z existed saves byte for byte as before.
        if (ordering->z != 0) out << ",\n" << indent << "  \"Z\": " << ordering->z;
        out << "\n";
        out << indent << "},\n";
    }

    if (const auto* script = registry.try_get<ScriptComponent>(entity)) {
        out << indent << "\"Script\": {\n";
        out << indent << "  \"Name\": \"" << Json::Escape(script->scriptName) << "\",\n";
        out << indent << "  \"Enabled\": " << (script->isEnabled ? "true" : "false") << ",\n";
        // Parameters are authored data and are saved. state is NOT: it is
        // where a script has got to, not what it was set up as, and writing it
        // would make a scene depend on how long the game had been running.
        out << indent << "  \"Parameters\": {";
        for (size_t i = 0; i < script->parameters.size(); ++i) {
            if (i > 0) out << ",";
            out << "\"" << Json::Escape(script->parameters[i].first)
                << "\": " << script->parameters[i].second;
        }
        out << "}\n";
        out << indent << "},\n";
    }

    if (const auto* emitter = registry.try_get<ParticleEmitterComponent>(entity)) {
        // Previously written as a bare `true`, so every emitter setting the
        // user had authored was reset by the next load, Play, Stop or undo -
        // and because the text never changed when those fields were edited,
        // the edit was not undoable in the first place.
        //
        // particles/emitAccumulator are runtime state and stay unpersisted,
        // like AudioSourceComponent::voice.
        out << indent << "\"ParticleEmitter\": {\n";
        out << indent << "  \"MaxParticles\": " << emitter->maxParticles << ",\n";
        out << indent << "  \"EmitRate\": " << emitter->emitRate << ",\n";
        out << indent << "  \"ParticleLifetime\": " << emitter->particleLifetime << ",\n";
        out << indent << "  \"StartColor\": [" << emitter->startColor.x << ", " << emitter->startColor.y << ", "
             << emitter->startColor.z << ", " << emitter->startColor.w << "],\n";
        out << indent << "  \"EndColor\": [" << emitter->endColor.x << ", " << emitter->endColor.y << ", "
             << emitter->endColor.z << ", " << emitter->endColor.w << "],\n";
        out << indent << "  \"VelocityRange\": "; writeVec3(out, emitter->velocityRange); out << ",\n";
        out << indent << "  \"ParticleSize\": " << emitter->particleSize;
        // X6: every key below is written ONLY when it differs from its default, so an emitter that uses none of them saves the bytes it
        // always saved (`test_serialize` holds that against a literal made by the writer before X6), and a scene written by a build
        // that has them loads in one that does not with nothing worse than the keys ignored. Each one starts with the comma that the
        // key before it left off, and the last one's newline is written after them all.
        {
            const ParticleEmitterComponent defaults;
            const auto key = [&](const char* name) -> std::ostream& { return out << ",\n" << indent << "  \"" << name << "\": "; };
            if (emitter->seed != defaults.seed) key("Seed") << emitter->seed;
            if (emitter->shape != defaults.shape) key("Shape") << "\"" << emitterShapeWord(emitter->shape) << "\"";
            if (emitter->shapeSize != defaults.shapeSize) { key("ShapeSize"); writeVec3(out, emitter->shapeSize); }
            if (emitter->shapeShell != defaults.shapeShell) key("ShapeShell") << (emitter->shapeShell ? "true" : "false");
            if (emitter->coneAngle != defaults.coneAngle) key("ConeAngle") << emitter->coneAngle;
            if (emitter->direction != defaults.direction) key("Direction") << "\"" << emitterDirectionWord(emitter->direction) << "\"";
            if (emitter->directionAxis != defaults.directionAxis) { key("DirectionAxis"); writeVec3(out, emitter->directionAxis); }
            if (emitter->speedMin != defaults.speedMin) key("SpeedMin") << emitter->speedMin;
            if (emitter->speedMax != defaults.speedMax) key("SpeedMax") << emitter->speedMax;
            if (emitter->duration != defaults.duration) key("Duration") << emitter->duration;
            if (emitter->loop != defaults.loop) key("Loop") << (emitter->loop ? "true" : "false");
            if (emitter->prewarm != defaults.prewarm) key("Prewarm") << (emitter->prewarm ? "true" : "false");
            if (emitter->playOnAwake != defaults.playOnAwake) key("PlayOnAwake") << (emitter->playOnAwake ? "true" : "false");
            if (!emitter->bursts.empty()) {
                key("Bursts") << "[";
                for (size_t i = 0; i < emitter->bursts.size(); ++i) {
                    const EmitterBurst& burst = emitter->bursts[i];
                    out << (i > 0 ? ", " : "") << "{\"Time\": " << jsonSafe(burst.time, "a burst's time") << ", \"Count\": " << burst.count
                        << ", \"Cycles\": " << burst.cycles << ", \"Interval\": " << jsonSafe(burst.interval, "a burst's interval") << "}";
                }
                out << "]";
            }
            // HK14, what a particle looks like, on the same rule.
            if (!emitter->texturePath.empty()) { out << ",\n"; writeAssetRef(out, indent, "TexturePath", emitter->texturePath, ""); }
            if (emitter->atlasColumns != defaults.atlasColumns) key("AtlasColumns") << emitter->atlasColumns;
            if (emitter->atlasRows != defaults.atlasRows) key("AtlasRows") << emitter->atlasRows;
            if (emitter->frameOverLife != defaults.frameOverLife) key("FrameOverLife") << (emitter->frameOverLife ? "true" : "false");
            if (emitter->blend != defaults.blend) {
                key("Blend") << (emitter->blend == MaterialComponent::BlendMode::Additive ? "\"Additive\"" : "\"Premultiplied\"");
            }
            if (emitter->unlit != defaults.unlit) key("Unlit") << (emitter->unlit ? "true" : "false");
        }
        out << "\n";
        out << indent << "},\n";
    }

    if (const auto* sprite = registry.try_get<SpriteAnimationComponent>(entity)) {
        // The frame and the accumulator ARE persisted, unlike the particle pool
        // above and for the reason AnimatorComponent::time is: where a flipbook
        // has got to is part of the scene, so stopping and starting play mode
        // does not snap every animation in the level back to its first cell.
        // The pool is not, because it is a cache of a thousand particles and
        // reproducing it exactly is not what anybody means by saving a scene.
        out << indent << "\"SpriteAnimation\": {\n";
        out << indent << "  \"Columns\": " << sprite->columns << ",\n";
        out << indent << "  \"Rows\": " << sprite->rows << ",\n";
        out << indent << "  \"FirstFrame\": " << sprite->firstFrame << ",\n";
        out << indent << "  \"FrameCount\": " << sprite->frameCount << ",\n";
        out << indent << "  \"FramesPerSecond\": " << sprite->framesPerSecond << ",\n";
        out << indent << "  \"Loop\": " << (sprite->loop ? "true" : "false") << ",\n";
        out << indent << "  \"Playing\": " << (sprite->playing ? "true" : "false") << ",\n";
        out << indent << "  \"Frame\": " << sprite->frame << ",\n";
        out << indent << "  \"Elapsed\": " << sprite->elapsed << "\n";
        out << indent << "},\n";
    }

    if (const auto* interpolated = registry.try_get<InterpolatedTransformComponent>(entity); interpolated && !interpolated->automatic) {
        // The opt-in is the key (card S17, step 4); its one authored number is written only when it is not the default. The pose
        // the component holds (previous, current, captured, a pending snap) is runtime state: a saved half-finished slide would
        // restore a motion between two ticks that no longer exist, and the first tick of a loaded entity seeds it. A component the
        // ENGINE made for PhysicsSettings::interpolateDynamicBodies is not the scene's: the switch is what is saved.
        out << indent << "\"Interpolated\": {";
        if (interpolated->teleportDistance != 0.0f) {
            out << " \"TeleportDistance\": " << jsonSafe(interpolated->teleportDistance, "an interpolated entity's teleport distance") << " ";
        }
        out << "},\n";
    }

    if (const auto* track = registry.try_get<SpriteEventsComponent>(entity)) {
        // Which cells of a flipbook name an event (S18). Written only when there is one, so a scene with no event
        // track is byte for byte what it was, and the entity's list order is kept (events on one cell fire in it).
        if (!track->events.empty()) {
            out << indent << "\"SpriteEvents\": [";
            for (size_t i = 0; i < track->events.size(); ++i) {
                if (i > 0) out << ", ";
                out << "{\"Frame\": " << track->events[i].frame << ", \"Name\": \"" << Json::Escape(track->events[i].name) << "\"}";
            }
            out << "],\n";
        }
    }

    if (const auto* attach = registry.try_get<BoneAttachComponent>(entity)) {
        // A prop that rides a joint of a skeleton (S18, core/SocketSystem.hpp). Written only when present. `Skinned` is the target's
        // stable id and is left out when it is the hierarchy parent (the form a prefab wants: an id names an entity within one load).
        out << indent << "\"BoneAttach\": {\n";
        if (attach->skinned.id != EntityIds::kNone) out << indent << "  \"Skinned\": " << attach->skinned.id << ",\n";
        out << indent << "  \"Joint\": \"" << Json::Escape(attach->joint) << "\",\n";
        out << indent << "  \"Position\": "; writeVec3(out, attach->offsetPosition, "BoneAttachComponent.offsetPosition"); out << ",\n";
        out << indent << "  \"Rotation\": "; writeVec3(out, attach->offsetRotation, "BoneAttachComponent.offsetRotation"); out << ",\n";
        out << indent << "  \"Scale\": ";    writeVec3(out, attach->offsetScale, "BoneAttachComponent.offsetScale");       out << "\n";
        out << indent << "},\n";
    }

    if (const auto* named = registry.try_get<UINavigationNeighboursComponent>(entity)) {
        // Explicit focus neighbours (S14, core/UINavigationNeighbours.hpp). Written only when present, each direction only when it names something.
        out << indent << "\"UINavigationNeighbours\": {";
        const char* separator = " ";
        const auto name = [&](const char* key, const EntityRef& neighbour) {
            if (neighbour.id == EntityIds::kNone) return;
            out << separator << "\"" << key << "\": " << neighbour.id;
            separator = ", ";
        };
        name("Up", named->up);
        name("Down", named->down);
        name("Left", named->left);
        name("Right", named->right);
        out << " },\n";
    }

    if (const auto* ik = registry.try_get<IKComponent>(entity)) {
        // Render-side inverse kinematics (HP6, core/InverseKinematics.hpp). Written only when present, one chain a line, and only what was
        // changed from a chain's defaults. `Target` is a stable id and left out for a point.
        const IKChain defaults;
        out << indent << "\"IK\": [";
        for (size_t i = 0; i < ik->chains.size() && i < kMaxIKChains; ++i) {
            const IKChain& chain = ik->chains[i];
            out << (i > 0 ? ",\n" : "\n") << indent << "  {\"Type\": " << static_cast<int>(chain.type) << ", \"Joint\": \""
                << Json::Escape(chain.joint) << "\"";
            if (!chain.tip.empty()) out << ", \"Tip\": \"" << Json::Escape(chain.tip) << "\"";
            if (chain.target.id != EntityIds::kNone) out << ", \"Target\": " << chain.target.id;
            if (chain.point != defaults.point) { out << ", \"Point\": "; writeVec3(out, chain.point, "IKChain.point"); }
            if (chain.pole != defaults.pole) { out << ", \"Pole\": "; writeVec3(out, chain.pole, "IKChain.pole"); }
            if (chain.axis != defaults.axis) { out << ", \"Axis\": "; writeVec3(out, chain.axis, "IKChain.axis"); }
            if (chain.weight != defaults.weight) out << ", \"Weight\": " << jsonSafe(chain.weight, "IKChain.weight");
            if (chain.maxAngleDegrees != defaults.maxAngleDegrees) {
                out << ", \"MaxAngle\": " << jsonSafe(chain.maxAngleDegrees, "IKChain.maxAngleDegrees");
            }
            out << "}";
        }
        out << "],\n";
    }

    if (const auto* feet = registry.try_get<FootIKComponent>(entity)) {
        const FootIKComponent defaults;
        const char* separator = "";
        const auto field = [&](const char* key) -> std::ostream& {
            out << separator << "\"" << key << "\": ";
            separator = ", ";
            return out;
        };
        out << indent << "\"FootIK\": {";
        if (!feet->hips.empty()) field("Hips") << "\"" << Json::Escape(feet->hips) << "\"";
        if (!feet->feet.empty()) {
            field("Feet") << "[";
            for (size_t i = 0; i < feet->feet.size() && i < kMaxIKFeet; ++i) out << (i > 0 ? ", " : "") << "\"" << Json::Escape(feet->feet[i]) << "\"";
            out << "]";
        }
        if (feet->ground != defaults.ground) field("Ground") << jsonSafe(feet->ground, "FootIKComponent.ground");
        if (feet->maxStep != defaults.maxStep) field("MaxStep") << jsonSafe(feet->maxStep, "FootIKComponent.maxStep");
        if (feet->maxDrop != defaults.maxDrop) field("MaxDrop") << jsonSafe(feet->maxDrop, "FootIKComponent.maxDrop");
        if (feet->layerMask != defaults.layerMask) field("Layers") << feet->layerMask;
        if (feet->weight != defaults.weight) field("Weight") << jsonSafe(feet->weight, "FootIKComponent.weight");
        if (feet->pole != defaults.pole) { field("Pole"); writeVec3(out, feet->pole, "FootIKComponent.pole"); }
        out << "},\n";
    }

    if (const auto* motion = registry.try_get<RootMotionComponent>(entity)) {
        // An animated body moved by its clip's root (HP6, core/RootMotion.hpp). Written only when present, and only what was changed from the
        // defaults. `Body` is a stable id and left out for "the hierarchy parent, else this entity"; the vertical speed is running state.
        const RootMotionComponent defaults;
        std::vector<std::string> fields;
        if (!motion->joint.empty()) fields.push_back("\"Joint\": \"" + Json::Escape(motion->joint) + "\"");
        if (motion->body.id != EntityIds::kNone) fields.push_back("\"Body\": " + std::to_string(motion->body.id));
        if (motion->turn != defaults.turn) fields.push_back(std::string("\"Turn\": ") + (motion->turn ? "true" : "false"));
        if (motion->vertical != defaults.vertical) fields.push_back(std::string("\"Vertical\": ") + (motion->vertical ? "true" : "false"));
        if (motion->apply != defaults.apply) fields.push_back(std::string("\"Apply\": ") + (motion->apply ? "true" : "false"));
        if (motion->useGravity != defaults.useGravity) fields.push_back(std::string("\"UseGravity\": ") + (motion->useGravity ? "true" : "false"));
        if (motion->fromGraph != defaults.fromGraph) fields.push_back(std::string("\"FromGraph\": ") + (motion->fromGraph ? "true" : "false"));
        out << indent << "\"RootMotion\": {";
        for (size_t i = 0; i < fields.size(); ++i) out << (i > 0 ? ", " : "") << fields[i];
        out << "},\n";
    }

    if (const auto* ragdoll = registry.try_get<RagdollComponent>(entity)) {
        // How a character ragdolls (HP8, core/RagdollSystem.hpp). Written only when present, and only what was changed from the defaults.
        const RagdollComponent defaults;
        std::vector<std::string> fields;
        if (!ragdoll->definitionPath.empty()) fields.push_back("\"DefinitionPath\": \"" + Json::Escape(ragdoll->definitionPath) + "\"");
        if (ragdoll->layer != defaults.layer) fields.push_back("\"Layer\": " + std::to_string(ragdoll->layer));
        if (ragdoll->collidesWith != defaults.collidesWith) fields.push_back("\"CollidesWith\": " + std::to_string(ragdoll->collidesWith));
        if (ragdoll->selfCollide != defaults.selfCollide) fields.push_back(std::string("\"SelfCollide\": ") + (ragdoll->selfCollide ? "true" : "false"));
        std::ostringstream numbers;
        const auto number = [&](const char* key, float value, float fallback, const char* what) {
            if (value == fallback) return;
            numbers.str("");
            numbers.clear();
            numbers << "\"" << key << "\": " << jsonSafe(value, what);
            fields.push_back(numbers.str());
        };
        number("FreezeAfter", ragdoll->freezeAfter, defaults.freezeAfter, "RagdollComponent.freezeAfter");
        number("RestDistance", ragdoll->restDistance, defaults.restDistance, "RagdollComponent.restDistance");
        number("LimitFrequency", ragdoll->limitFrequency, defaults.limitFrequency, "RagdollComponent.limitFrequency");
        out << indent << "\"Ragdoll\": {";
        for (size_t i = 0; i < fields.size(); ++i) out << (i > 0 ? ", " : "") << fields[i];
        out << "},\n";
    }

    if (registry.all_of<RagdollBoneComponent>(entity)) {
        // A body a ragdoll made (HP8). A marker: whose it is travels only in a Runtime checkpoint, so a body loaded from a scene has no owner and is
        // destroyed as it is loaded (SceneSerializer).
        out << indent << "\"RagdollBody\": true,\n";
    }

    if (const auto* tilemap = registry.try_get<TilemapComponent>(entity)) {
        // The cells are written ONE MAP ROW PER LINE, so the scene file shows
        // the map the way the screen does and a diff of one changed tile is
        // one changed line. Every cell the map describes is written, empties
        // included: a reader that was handed fewer cells than the map has
        // pads with empties, so leaving them out would round-trip - but a
        // file where the shape of the array is the shape of the map is one a
        // person can read.
        //
        // The scratch fields - the baked hash, the mesh id - are not written,
        // for the reason RenderableComponent's ids are not: they are answers
        // about THIS process's registries and mean nothing in another.
        out << indent << "\"Tilemap\": {\n";
        out << indent << "  \"AtlasColumns\": " << tilemap->atlasColumns << ",\n";
        out << indent << "  \"AtlasRows\": " << tilemap->atlasRows << ",\n";
        out << indent << "  \"Width\": " << tilemap->width << ",\n";
        out << indent << "  \"Height\": " << tilemap->height << ",\n";
        out << indent << "  \"Cells\": [";
        for (uint32_t row = 0; row < tilemap->height; ++row) {
            out << "\n" << indent << "    ";
            for (uint32_t column = 0; column < tilemap->width; ++column) {
                out << tilemap->At(column, row);
                if (row + 1 < tilemap->height || column + 1 < tilemap->width) out << ", ";
            }
        }
        if (tilemap->cellCount() > 0) out << "\n" << indent << "  ";
        out << "]\n";
        out << indent << "},\n";
    }

    // The world nine-slice's AUTHORED fields (S15), written only when the entity has one: an entity without it writes the bytes it always did. The scratch (the
    // baked hash and the mesh id) is not written, for the reason the tilemap's is not: it is an answer about THIS process's registries.
    if (const auto* slice = registry.try_get<NineSliceComponent>(entity)) {
        out << indent << "\"NineSlice\": {\n";
        out << indent << "  \"Size\": [" << jsonSafe(slice->size.x, "NineSliceComponent.size") << ", " << jsonSafe(slice->size.y, "NineSliceComponent.size") << "],\n";
        out << indent << "  \"Border\": [" << jsonSafe(slice->border.left, "NineSliceComponent.border") << ", " << jsonSafe(slice->border.top, "NineSliceComponent.border")
            << ", " << jsonSafe(slice->border.right, "NineSliceComponent.border") << ", " << jsonSafe(slice->border.bottom, "NineSliceComponent.border") << "],\n";
        out << indent << "  \"PixelsPerUnit\": " << jsonSafe(slice->pixelsPerUnit, "NineSliceComponent.pixelsPerUnit") << ",\n";
        out << indent << "  \"Pivot\": [" << jsonSafe(slice->pivot.x, "NineSliceComponent.pivot") << ", " << jsonSafe(slice->pivot.y, "NineSliceComponent.pivot") << "]";
        if (slice->tiled) out << ",\n" << indent << "  \"Tiled\": true";   // only when set, so a slice saves as before
        out << "\n";
        out << indent << "},\n";
    }

    // The tile collider's AUTHORED fields (S35), written only when the entity has one: a tilemap that is decoration writes what it always did, byte for byte. The
    // shape table is written only when it has entries (an empty table means every painted cell is Solid, which is also what a missing key reads as).
    if (const auto* grid = registry.try_get<TilemapColliderComponent>(entity)) {
        out << indent << "\"TilemapCollider\": {\n";
        out << indent << "  \"Layer\": " << grid->layer << ",\n";
        out << indent << "  \"CollidesWith\": " << grid->collidesWith << ",\n";
        out << indent << "  \"IsTrigger\": " << (grid->isTrigger ? "true" : "false") << ",\n";
        if (!grid->shapes.empty()) {
            out << indent << "  \"Thickness\": " << jsonSafe(grid->thickness, "TilemapCollider Thickness") << ",\n";
            out << indent << "  \"Shapes\": [";
            for (size_t i = 0; i < grid->shapes.size(); ++i) out << (i == 0 ? "" : ", ") << static_cast<unsigned>(grid->shapes[i]);
            out << "]\n";
        } else {
            out << indent << "  \"Thickness\": " << jsonSafe(grid->thickness, "TilemapCollider Thickness") << "\n";
        }
        out << indent << "},\n";
    }

    // A one-way platform (S35): the side a mover may stand on, in the entity's own frame.
    if (const auto* oneWay = registry.try_get<OneWayPlatformComponent>(entity)) {
        out << indent << "\"OneWayPlatform\": { \"Normal\": ";
        writeVec3(out, oneWay->normal, "OneWayPlatform Normal");
        out << " },\n";
    }

    // A moving platform's AUTHORED fields (S35). Its runtime state (the segment, the distance along it, the wait that is left) is not scene data: Stop, load and undo
    // reset it, like a sleeping flag and a character's state.
    if (const auto* platform = registry.try_get<MovingPlatformComponent>(entity)) {
        out << indent << "\"MovingPlatform\": {\n";
        out << indent << "  \"Waypoints\": [";
        for (size_t i = 0; i < platform->waypoints.size(); ++i) {
            out << (i == 0 ? "" : ", ");
            writeVec3(out, platform->waypoints[i], "MovingPlatform Waypoints");
        }
        out << "],\n";
        out << indent << "  \"Speed\": " << jsonSafe(platform->speed, "MovingPlatform Speed") << ",\n";
        out << indent << "  \"PingPong\": " << (platform->pingPong ? "true" : "false") << ",\n";
        out << indent << "  \"PauseTicks\": " << platform->pauseTicks << "\n";
        out << indent << "},\n";
    }

    // A BEAM (HP9): a stretched quad between two points. Only what differs from a fresh one is written, and nothing for an entity without one; textureID and quadMeshID are
    // resolved by the renderer and are not scene data.
    if (const auto* beam = registry.try_get<BeamComponent>(entity)) {
        const BeamComponent fresh{};
        out << indent << "\"Beam\": {\n";
        out << indent << "  \"Start\": ";
        writeVec3(out, beam->start, "Beam Start");
        out << ",\n" << indent << "  \"End\": ";
        writeVec3(out, beam->end, "Beam End");
        if (beam->width != fresh.width) out << ",\n" << indent << "  \"Width\": " << jsonSafe(beam->width, "Beam Width");
        if (beam->color != fresh.color) {
            out << ",\n" << indent << "  \"Color\": [" << jsonSafe(beam->color.r, "Beam Color") << ", " << jsonSafe(beam->color.g, "Beam Color") << ", "
                << jsonSafe(beam->color.b, "Beam Color") << ", " << jsonSafe(beam->color.a, "Beam Color") << "]";
        }
        if (!beam->texturePath.empty()) { out << ",\n"; writeAssetRef(out, indent, "TexturePath", beam->texturePath, ""); }
        if (beam->blend != fresh.blend) {
            out << ",\n" << indent << "  \"Blend\": " << (beam->blend == MaterialComponent::BlendMode::Premultiplied ? "\"Premultiplied\"" : "\"Alpha\"");
        }
        if (beam->unlit != fresh.unlit) out << ",\n" << indent << "  \"Unlit\": " << (beam->unlit ? "true" : "false");
        if (beam->trail != fresh.trail) out << ",\n" << indent << "  \"Trail\": " << jsonSafe(beam->trail, "Beam Trail");
        out << "\n" << indent << "},\n";
    }

    // What a projectile shows and sounds like (HP9).
    if (const auto* feedback = registry.try_get<WeaponFeedbackComponent>(entity)) {
        out << indent << "\"WeaponFeedback\": {\n";
        out << indent << "  \"Impacts\": " << (feedback->impacts ? "true" : "false");
        if (!feedback->muzzlePrefab.empty()) { out << ",\n"; writeAssetRef(out, indent, "MuzzlePrefab", feedback->muzzlePrefab, ""); }
        if (!feedback->surfaceTable.empty()) { out << ",\n"; writeAssetRef(out, indent, "SurfaceTable", feedback->surfaceTable, ""); }
        if (!feedback->casingPrefab.empty()) {
            const WeaponFeedbackComponent fresh{};
            out << ",\n"; writeAssetRef(out, indent, "CasingPrefab", feedback->casingPrefab, "");
            if (feedback->casingOffset != fresh.casingOffset) { out << ",\n" << indent << "  \"CasingOffset\": "; writeVec3(out, feedback->casingOffset, "WeaponFeedback CasingOffset"); }
            if (feedback->casingVelocity != fresh.casingVelocity) { out << ",\n" << indent << "  \"CasingVelocity\": "; writeVec3(out, feedback->casingVelocity, "WeaponFeedback CasingVelocity"); }
        }
        out << "\n" << indent << "},\n";
    }

    // A light's pulse in an effect (HP9).
    if (const auto* pulse = registry.try_get<LightPulseComponent>(entity)) {
        out << indent << "\"LightPulse\": {\"Duration\": " << jsonSafe(pulse->duration, "LightPulse Duration") << "},\n";
    }

    // A decal as an entity (HP4, core/Decals.hpp). Only what differs from a fresh one is written, "born" and "placed" among them, so that a level's decal is its material, colour and size.
    if (const auto* decal = registry.try_get<DecalComponent>(entity)) {
        const DecalComponent fresh{};
        const char* separator = "\n";
        const auto key = [&](const char* name) {
            out << separator << indent << "  \"" << name << "\": ";
            separator = ",\n";
        };
        const auto number = [&](const char* name, float value, float usual, const char* what) {
            if (value == usual) return;
            key(name);
            out << jsonSafe(value, what);
        };
        out << indent << "\"Decal\": {";
        if (!decal->materialPath.empty()) {
            out << separator;
            writeAssetRef(out, indent, "Material", decal->materialPath, "");
            separator = ",\n";
        }
        if (decal->color != fresh.color) {
            key("Color");
            out << "[" << jsonSafe(decal->color.r, "Decal Color") << ", " << jsonSafe(decal->color.g, "Decal Color") << ", " << jsonSafe(decal->color.b, "Decal Color") << ", "
                << jsonSafe(decal->color.a, "Decal Color") << "]";
        }
        if (decal->size != fresh.size) {
            key("Size");
            out << "[" << jsonSafe(decal->size.x, "Decal Size") << ", " << jsonSafe(decal->size.y, "Decal Size") << "]";
        }
        if (decal->axisU != fresh.axisU) {
            key("AxisU");
            writeVec3(out, decal->axisU, "Decal AxisU");
        }
        if (decal->axisV != fresh.axisV) {
            key("AxisV");
            writeVec3(out, decal->axisV, "Decal AxisV");
        }
        number("Offset", decal->offset, fresh.offset, "Decal Offset");
        if (decal->lifetimeTicks != fresh.lifetimeTicks) { key("LifetimeTicks"); out << decal->lifetimeTicks; }
        if (decal->fadeTicks != fresh.fadeTicks) { key("FadeTicks"); out << decal->fadeTicks; }
        if (decal->born != fresh.born) { key("Born"); out << decal->born; }
        if (decal->placed != fresh.placed) { key("Placed"); out << decal->placed; }
        if (decal->blend != fresh.blend) {
            key("Blend");
            out << (decal->blend == MaterialComponent::BlendMode::Additive ? "\"Additive\"" : "\"Premultiplied\"");
        }
        if (decal->unlit != fresh.unlit) { key("Unlit"); out << (decal->unlit ? "true" : "false"); }
        if (decal->mirrored != fresh.mirrored) { key("Mirrored"); out << (decal->mirrored ? "true" : "false"); }
        if (std::string(separator) != "\n") out << "\n" << indent;
        out << "},\n";
    }

    // A projectile's AUTHORED fields (HP1). The running state (ticks moved, pierces and bounces used, the targets passed) is not scene data: Stop, load and undo make it new, and a
    // checkpoint carries it (core/RuntimeState.cpp). Nothing for an entity without the component.
    if (const auto* projectile = registry.try_get<ProjectileComponent>(entity)) {
        out << indent << "\"Projectile\": {\n";
        out << indent << "  \"Velocity\": ";
        writeVec3(out, projectile->velocity, "Projectile Velocity");
        out << ",\n";
        out << indent << "  \"GravityScale\": " << jsonSafe(projectile->gravityScale, "Projectile GravityScale") << ",\n";
        out << indent << "  \"Drag\": " << jsonSafe(projectile->drag, "Projectile Drag") << ",\n";
        out << indent << "  \"Radius\": " << jsonSafe(projectile->radius, "Projectile Radius") << ",\n";
        out << indent << "  \"LifetimeTicks\": " << projectile->lifetimeTicks << ",\n";
        out << indent << "  \"LayerMask\": " << projectile->layerMask << ",\n";
        if (projectile->owner.id != EntityIds::kNone) out << indent << "  \"Owner\": " << projectile->owner.id << ",\n";
        out << indent << "  \"PierceCount\": " << projectile->pierceCount << ",\n";
        out << indent << "  \"BounceCount\": " << projectile->bounceCount << ",\n";
        out << indent << "  \"Restitution\": " << jsonSafe(projectile->restitution, "Projectile Restitution") << ",\n";
        out << indent << "  \"HitTriggers\": " << (projectile->hitTriggers ? "true" : "false") << ",\n";
        out << indent << "  \"PushMass\": " << jsonSafe(projectile->pushMass, "Projectile PushMass") << (projectile->hitHitboxes ? "," : "") << "\n";
        if (projectile->hitHitboxes) out << indent << "  \"HitHitboxes\": true\n";
        out << indent << "},\n";
    }

    // FIRST-PERSON AIM (HP10): the aim is authored and running at once, so `yaw` and `pitch` are what the tick left; the recoil writes only what was authored (its
    // running offset is carried by a checkpoint, core/RuntimeState.cpp). Nothing for an entity without the component.
    if (const auto* aim = registry.try_get<PlayerAimComponent>(entity)) {
        out << indent << "\"PlayerAim\": {\n";
        out << indent << "  \"Yaw\": " << jsonSafe(aim->yaw, "PlayerAim Yaw") << ",\n";
        out << indent << "  \"Pitch\": " << jsonSafe(aim->pitch, "PlayerAim Pitch") << ",\n";
        out << indent << "  \"Sensitivity\": " << jsonSafe(aim->mouseSensitivity, "PlayerAim Sensitivity") << ",\n";
        out << indent << "  \"StickRate\": " << jsonSafe(aim->stickRate, "PlayerAim StickRate") << ",\n";
        out << indent << "  \"PitchLimit\": " << jsonSafe(aim->pitchLimit, "PlayerAim PitchLimit") << ",\n";
        out << indent << "  \"InvertPitch\": " << (aim->invertPitch ? "true" : "false") << ",\n";
        out << indent << "  \"ReadsInput\": " << (aim->readsInput ? "true" : "false") << ",\n";
        out << indent << "  \"DriveCamera\": " << (aim->driveCamera ? "true" : "false") << "\n";
        out << indent << "},\n";
    }
    if (const auto* recoil = registry.try_get<RecoilComponent>(entity)) {
        out << indent << "\"Recoil\": {\n";
        out << indent << "  \"Recovery\": " << jsonSafe(recoil->recovery, "Recoil Recovery") << ",\n";
        out << indent << "  \"ResetTicks\": " << recoil->resetTicks;
        if (!recoil->pattern.empty()) {
            out << ",\n" << indent << "  \"Pattern\": [";
            for (std::size_t i = 0; i < recoil->pattern.size(); ++i) {
                if (i != 0) out << ", ";
                out << "[" << jsonSafe(recoil->pattern[i].x, "Recoil Pattern") << ", " << jsonSafe(recoil->pattern[i].y, "Recoil Pattern") << "]";
            }
            out << "]";
        }
        out << "\n";
        out << indent << "},\n";
    }

    // View-model sway (HP10): authored limits only; the lag it is in is presentation and is written nowhere.
    if (const auto* sway = registry.try_get<ViewSwayComponent>(entity)) {
        out << indent << "\"ViewSway\": {\n";
        out << indent << "  \"LookLag\": " << jsonSafe(sway->lookLag, "ViewSway LookLag") << ",\n";
        out << indent << "  \"MoveLag\": " << jsonSafe(sway->moveLag, "ViewSway MoveLag") << ",\n";
        out << indent << "  \"MaxAngle\": " << jsonSafe(sway->maxAngle, "ViewSway MaxAngle") << ",\n";
        out << indent << "  \"MaxOffset\": " << jsonSafe(sway->maxOffset, "ViewSway MaxOffset") << ",\n";
        out << indent << "  \"Recovery\": " << jsonSafe(sway->recovery, "ViewSway Recovery") << "\n";
        out << indent << "},\n";
    }

    // The first-person camera feel's authored fields (HP10); its trauma, kick and bob are presentation and are written nowhere.
    if (const auto* feel = registry.try_get<CameraFeelComponent>(entity)) {
        out << indent << "\"CameraFeel\": {\n";
        out << indent << "  \"ShakeMaxAngle\": " << jsonSafe(feel->shakeMaxAngle, "CameraFeel ShakeMaxAngle") << ",\n";
        out << indent << "  \"ShakeFrequency\": " << jsonSafe(feel->shakeFrequency, "CameraFeel ShakeFrequency") << ",\n";
        out << indent << "  \"ShakeSeed\": " << feel->shakeSeed << ",\n";
        out << indent << "  \"TraumaDecay\": " << jsonSafe(feel->traumaDecay, "CameraFeel TraumaDecay") << ",\n";
        out << indent << "  \"FovRecovery\": " << jsonSafe(feel->fovRecovery, "CameraFeel FovRecovery") << ",\n";
        out << indent << "  \"BobHeight\": " << jsonSafe(feel->bobHeight, "CameraFeel BobHeight") << ",\n";
        out << indent << "  \"BobWidth\": " << jsonSafe(feel->bobWidth, "CameraFeel BobWidth") << ",\n";
        out << indent << "  \"BobStride\": " << jsonSafe(feel->bobStride, "CameraFeel BobStride") << ",\n";
        out << indent << "  \"BobFade\": " << jsonSafe(feel->bobFade, "CameraFeel BobFade") << "\n";
        out << indent << "},\n";
    }

    // Hit zones (HP7): authored shapes bound to the rig's joints. Nothing for an entity without the component. Where they are is worked out from the animator and the
    // transform, so there is no running state to write.
    if (const auto* set = registry.try_get<HitboxSetComponent>(entity)) {
        out << indent << "\"HitboxSet\": { \"Hitboxes\": [";
        for (size_t i = 0; i < set->hitboxes.size(); ++i) {
            const Hitbox& box = set->hitboxes[i];
            const char* shape = box.shape == HitboxShape::Sphere ? "Sphere" : (box.shape == HitboxShape::Box ? "Box" : "Capsule");
            out << (i == 0 ? "\n" : ",\n");
            out << indent << "  { \"Joint\": \"" << Json::Escape(box.joint) << "\", \"Shape\": \"" << shape << "\", \"Offset\": ";
            writeVec3(out, box.offset, "Hitbox Offset");
            out << ", \"Rotation\": ";
            writeVec3(out, box.rotation, "Hitbox Rotation");
            out << ", \"Radius\": " << jsonSafe(box.radius, "Hitbox Radius") << ", \"Height\": " << jsonSafe(box.height, "Hitbox Height")
                << ", \"HalfExtent\": ";
            writeVec3(out, box.halfExtent, "Hitbox HalfExtent");
            out << ", \"Group\": " << box.group << ", \"Damage\": " << jsonSafe(box.damage, "Hitbox Damage") << ", \"Layer\": " << box.layer << " }";
        }
        out << (set->hitboxes.empty() ? "" : "\n") << (set->hitboxes.empty() ? "" : indent) << "] },\n";
    }

    // The 2D camera rig's authored fields (S16): `CameraFollow` and `Parallax`, in core/CameraRigCodec.cpp. Nothing for an entity that has neither.
    CameraRigCodec::Write(registry, entity, out, indent);
    // The 3D camera rig's authored fields (HU18): `CameraRig3D`, in core/CameraRig3DCodec.cpp. Nothing for an entity without one.
    CameraRig3DCodec::Write(registry, entity, out, indent);

    // Curves and path followers (HU8): `Spline` and `PathFollower`, in core/SplineCodec.cpp. Nothing for an entity that has neither.
    SplineCodec::Write(registry, entity, out, indent);

    if (const auto* animator = registry.try_get<AnimatorComponent>(entity)) {
        // SkinnedMeshComponent is deliberately NOT persisted: it is entirely
        // derived from the mesh path and rebuilt every frame, so persisting
        // it could only ever let it go stale. Time IS persisted, unlike
        // ScriptComponent::elapsed, so Play/Stop and undo restore the pose
        // that was on screen.
        out << indent << "\"Animator\": {\n";
        out << indent << "  \"Clip\": \"" << Json::Escape(animator->clipName) << "\",\n";
        out << indent << "  \"Time\": " << animator->time << ",\n";
        out << indent << "  \"Speed\": " << animator->speed << ",\n";
        out << indent << "  \"Loop\": " << (animator->loop ? "true" : "false") << ",\n";
        out << indent << "  \"BlendDuration\": " << animator->blendDuration << ",\n";
        // HK2: only when a game asks, so a scene that does not is written as it always was (a number that is not one is not written).
        if (std::isfinite(animator->startPhase) && animator->startPhase != 0.0f) {
            out << indent << "  \"StartPhase\": " << animator->startPhase << ",\n";
        }
        if (animator->keepPhase) out << indent << "  \"KeepPhase\": true,\n";
        // HP5: only when the animator is on the tick, so every scene that exists keeps its text.
        if (animator->simulated) out << indent << "  \"Simulated\": true,\n";
        out << indent << "  \"Playing\": " << (animator->playing ? "true" : "false") << "\n";
        out << indent << "},\n";
    }

    // HP13: what was authored of an animation graph, the graph and the parameters that differ from its defaults. Where the layers are is running state.
    if (const auto* driven = registry.try_get<AnimationGraphComponent>(entity)) {
        out << indent << "\"AnimationGraph\": { \"Asset\": \"" << Json::Escape(driven->graphPath) << "\"";
        if (const std::string guid = AssetDatabase::Instance().GuidForPath(driven->graphPath); !guid.empty()) out << ", \"AssetGuid\": \"" << guid << "\"";
        if (!driven->parameters.empty()) {
            out << ", \"Parameters\": { ";
            bool first = true;
            for (const auto& [name, value] : driven->parameters) {
                out << (first ? "" : ", ") << "\"" << Json::Escape(name) << "\": " << Json::NumberText(value);
                first = false;
            }
            out << " }";
        }
        out << " },\n";
    }

    if (const auto* renderable = registry.try_get<RenderableComponent>(entity)) {
        out << indent << "\"Renderable\": { \"Visible\": " << (renderable->isVisible ? "true" : "false")
             << ", \"CastsShadow\": " << (renderable->castsShadow ? "true" : "false")
             << ", \"SortKey\": " << renderable->sortKey;
        // S15: the sorting layer and the y-sort, each written ONLY WHEN IT IS NOT ITS DEFAULT, so a renderable that sets none of them is the
        // line it always was, byte for byte, and every scene, prefab and snapshot that exists keeps its text.
        if (renderable->sortLayer != 0) out << ", \"SortLayer\": " << renderable->sortLayer;
        if (renderable->ySort) out << ", \"YSort\": true";
        if (renderable->ySortOffset != 0.0f) out << ", \"YSortOffset\": " << jsonSafe(renderable->ySortOffset, "RenderableComponent.ySortOffset");
        if (renderable->renderLayers != kDefaultRenderLayer) out << ", \"RenderLayers\": " << renderable->renderLayers;
        out << " },\n";
    }

    // A movement agent (HS5): the AUTHORED fields. The running state (orders, velocity, heading, path) is not scene data: Stop, load and undo make it new, and a
    // checkpoint carries it (core/RuntimeState.cpp). Nothing for an entity without the component.
    if (const auto* agent = registry.try_get<NavAgentComponent>(entity)) {
        out << indent << "\"NavAgent\": {\n";
        out << indent << "  \"Radius\": " << jsonSafe(agent->radius, "NavAgent Radius") << ",\n";
        out << indent << "  \"MaxSpeed\": " << jsonSafe(agent->maxSpeed, "NavAgent MaxSpeed") << ",\n";
        out << indent << "  \"MaxAcceleration\": " << jsonSafe(agent->maxAcceleration, "NavAgent MaxAcceleration") << ",\n";
        out << indent << "  \"MaxTurnRate\": " << jsonSafe(agent->maxTurnRate, "NavAgent MaxTurnRate") << ",\n";
        out << indent << "  \"ArriveRadius\": " << jsonSafe(agent->arriveRadius, "NavAgent ArriveRadius") << ",\n";
        out << indent << "  \"StuckSeconds\": " << jsonSafe(agent->stuckSeconds, "NavAgent StuckSeconds") << ",\n";
        out << indent << "  \"SizeClass\": " << agent->sizeClass << ",\n";
        out << indent << "  \"FaceHeading\": " << (agent->faceHeading ? "true" : "false") << ",\n";
        out << indent << "  \"FollowGround\": " << (agent->followGround ? "true" : "false") << ",\n";
        out << indent << "  \"GroupArrival\": " << (agent->groupArrival ? "true" : "false") << "\n";
        out << indent << "},\n";
    }

    // Whose unit it is and what it was told to do (HS10, core/OrderSystem.hpp). The orders are scene data, so a saved match keeps them; what was last handed to the unit's agent is
    // not, so a loaded queue hands its front order again. A checkpoint carries it (core/RuntimeState.cpp). Nothing for an entity without the component.
    if (const auto* owner = registry.try_get<OwnerComponent>(entity)) {
        out << indent << "\"Owner\": { \"Player\": " << static_cast<int>(owner->player) << ", \"Team\": " << static_cast<int>(owner->team) << " },\n";
    }
    if (const auto* queue = registry.try_get<OrderQueueComponent>(entity)) {
        out << indent << "\"OrderQueue\": {\n";
        out << indent << "  \"Orders\": [";
        for (uint32_t i = 0; i < queue->count && i < OrderQueueComponent::kCapacity; ++i) {
            const Order& order = queue->orders[i];
            out << (i == 0 ? "" : ", ") << "[\"" << OrderKindName(order.kind) << "\", " << order.point.x << ", " << order.point.y << ", " << order.point.z << "]";
        }
        out << "]";
        if (queue->patrolStarted) out << ",\n" << indent << "  \"Patrol\": [" << queue->patrolFrom.x << ", " << queue->patrolFrom.y << ", " << queue->patrolFrom.z << "]";
        if (queue->returning) out << ",\n" << indent << "  \"Returning\": true";
        out << "\n" << indent << "},\n";
    }

    // A watcher and a blocker (HS12, core/VisionSystem.hpp): only when present, so every scene without them is written as before. The store they feed is not scene data.
    if (const auto* vision = registry.try_get<VisionComponent>(entity)) {
        out << indent << "\"Vision\": {\n";
        out << indent << "  \"Team\": " << vision->team << ",\n";
        out << indent << "  \"Range\": " << jsonSafe(vision->sightRange, "Vision Range") << ",\n";
        out << indent << "  \"EyeHeight\": " << jsonSafe(vision->eyeHeight, "Vision EyeHeight") << "\n";
        out << indent << "},\n";
    }
    if (const auto* blocker = registry.try_get<VisionBlockerComponent>(entity)) {
        out << indent << "\"VisionBlocker\": {\n";
        out << indent << "  \"HalfExtent\": [" << jsonSafe(blocker->halfExtent.x, "VisionBlocker HalfExtent") << ", "
            << jsonSafe(blocker->halfExtent.y, "VisionBlocker HalfExtent") << "],\n";
        out << indent << "  \"Height\": " << jsonSafe(blocker->height, "VisionBlocker Height") << "\n";
        out << indent << "},\n";
    }

    // A game's own components, under one member of their own. Written before
    // HasRenderable so the engine's last member keeps its no-trailing-comma
    // contract untouched.
    {
        std::ostringstream members;
        bool any = false;
        for (const auto& extension : registeredComponents()) {
            // The scratch stream shares the destination's locale and precision. Its
            // locale is the guard writeScene (or Write, above) installed: a NaN
            // from a game's writer used to reach the file as "nan", which makes
            // the whole scene unreadable, and a global locale with a decimal comma
            // wrote "1,5". Its precision is the snapshot's nine digits: a game's own
            // floats are where its state lives, and rounding them to six defeated
            // the exact Stop restore. A saved scene is unchanged - the default
            // precision, the classic locale, and no non-finite value to substitute.
            std::ostringstream value;
            value.imbue(out.getloc());
            value.precision(out.precision());
            if (!extension.writer(registry, entity, value)) continue;
            if (any) members << ",\n";
            members << indent << "  \"" << Json::Escape(extension.key)
                    << "\": " << value.str();
            any = true;
        }
        if (any) {
            out << indent << "\"Game\": {\n" << members.str()
                << "\n" << indent << "},\n";
        }
    }

    out << indent << "\"HasRenderable\": " << (registry.all_of<RenderableComponent>(entity) ? "true" : "false") << "\n";
}

void Read(entt::registry& registry, entt::entity entity, const Json::Value& node) {
    // A game's own components first, so anything the engine writes afterwards
    // takes precedence on a key a game somehow shares - it cannot, being
    // namespaced, but the ordering costs nothing and the invariant is worth
    // being true by construction rather than by argument.
    if (node.Has("Game")) {
        const Json::Value& game = node["Game"];
        for (const auto& extension : registeredComponents()) {
            if (game.Has(extension.key)) {
                extension.reader(registry, entity, game[extension.key]);
            }
        }
    }

    if (node.Has("Tag")) {
        registry.emplace_or_replace<TagComponent>(entity, node["Tag"].AsString("Entity"));
    }

    // The flag, by the layering contract (ComponentCodec.hpp): an absent key leaves the entity as it is, so an instance
    // can be read over defaults and a scene written before the flag existed reads as switched on; a `false` switches the
    // entity off (never a second emplace, which EnTT asserts on); an explicit `true` switches it back on. A value that is
    // not a boolean is not an answer and is left alone, like a field the reader cannot read.
    if (node.Has("Active") && node["Active"].IsBool()) {
        if (node["Active"].AsBool(true)) {
            registry.remove<InactiveComponent>(entity);
        } else if (!registry.all_of<InactiveComponent>(entity)) {
            registry.emplace<InactiveComponent>(entity);
        }
    }

    // The same contract for the tag that keeps an entity across a scene switch (core/PersistOnLoad.hpp): an absent key leaves the entity as it is, a value that
    // is not a boolean is no answer, `true` keeps it (never a second emplace), `false` takes the tag off.
    if (node.Has("PersistOnLoad") && node["PersistOnLoad"].IsBool()) {
        if (node["PersistOnLoad"].AsBool(false)) {
            if (!registry.all_of<PersistOnLoadComponent>(entity)) registry.emplace<PersistOnLoadComponent>(entity);
        } else {
            registry.remove<PersistOnLoadComponent>(entity);
        }
    }

    // The groups, NORMALISED on the way in. The reader uses emplace_or_replace and checks nothing, so
    // a scene edited by hand or merged from two ('b', 'a', 'b') would otherwise put an unsorted,
    // repeating list into a component whose hash fold and lookup both assume it is neither. A
    // value that is not a list, an entry that is not a string and an empty name are dropped, and an
    // entity left with no groups has no component, which is what the writer's "only when non-empty"
    // means to a reader.
    if (node.Has("Groups")) {
        GroupsComponent groups;
        if (node["Groups"].IsArray()) {
            for (const Json::Value& entry : node["Groups"].AsArray()) {
                if (entry.IsString()) groups.names.push_back(entry.AsString());
            }
        }
        groups.normalise();
        if (groups.names.empty()) {
            registry.remove<GroupsComponent>(entity);
        } else {
            registry.emplace_or_replace<GroupsComponent>(entity, std::move(groups));
        }
    }

    if (node.Has("Transform")) {
        const auto& t = node["Transform"];
        auto& transform = registry.emplace_or_replace<TransformComponent>(entity);
        transform.position = readVec3(t["Position"], glm::vec3(0.0f));
        transform.rotation = readVec3(t["Rotation"], glm::vec3(0.0f));
        transform.scale = readVec3(t["Scale"], glm::vec3(1.0f));
    }

    if (node.Has("Mesh")) {
        const auto& m = node["Mesh"];
        registry.emplace_or_replace<MeshComponent>(entity,
            m["Primitive"].AsString("Cube"), readAssetRef(m, "Path"), 0u, 0u);
    }

    // HK3. A block that is not an object, or names no level, is no level of detail; an entry that is not an object is skipped. A distance
    // is never negative and never infinite, the hysteresis is pinned into [0, 0.99] (Lod::Select's own range).
    if (node.Has("Lod") && node["Lod"].IsObject() && node["Lod"]["Levels"].IsArray()) {
        const auto& block = node["Lod"];
        LodComponent lod;
        if (block["Hysteresis"].IsNumber()) {
            const float h = block["Hysteresis"].AsFloat(lod.hysteresis);
            lod.hysteresis = h > 0.0f ? std::min(h, 0.99f) : 0.0f;
        }
        for (const auto& entry : block["Levels"].AsArray()) {
            if (!entry.IsObject()) continue;
            LodLevel level;
            level.filePath = readAssetRef(entry, "Mesh");
            const float distance = entry["Distance"].AsFloat(0.0f);
            level.distance = distance > 0.0f ? std::min(distance, std::numeric_limits<float>::max()) : 0.0f;
            level.unskinned = entry["Unskinned"].AsBool(false);
            lod.levels.push_back(std::move(level));
        }
        if (!lod.levels.empty()) registry.emplace_or_replace<LodComponent>(entity, std::move(lod));
    }

    if (node.Has("Light")) {
        const auto& l = node["Light"];
        auto& light = registry.emplace_or_replace<LightComponent>(entity);
        light.type = asI32(l["Type"].AsNumber(0.0));
        light.direction = readVec3(l["Direction"], glm::vec3(0.6f, 1.0f, 0.5f));
        light.color = readVec3(l["Color"], glm::vec3(1.0f));
        light.ambient = readVec3(l["Ambient"], glm::vec3(0.12f));
        light.ambientGround = readVec3(l["AmbientGround"], glm::vec3(0.10f, 0.09f, 0.08f));
        light.intensity = l["Intensity"].AsFloat(1.5f);
        light.range = l["Range"].AsFloat(25.0f);
        light.innerAngle = l["InnerAngle"].AsFloat(0.35f);
        light.outerAngle = l["OuterAngle"].AsFloat(0.52f);
        light.castsShadow = l["CastsShadow"].AsBool(true);
    }

    // Each field falls back to the component's own default, so a block missing
    // a key reads as the light it would have been.
    if (node.Has("Light2D")) {
        const auto& l = node["Light2D"];
        const Light2DComponent defaults{};
        auto& light = registry.emplace_or_replace<Light2DComponent>(entity);
        light.color = readVec3(l["Color"], defaults.color);
        light.intensity = l["Intensity"].AsFloat(defaults.intensity);
        light.range = l["Range"].AsFloat(defaults.range);
        light.height = l["Height"].AsFloat(defaults.height);
        light.layers = static_cast<uint8_t>(
            std::clamp(l["Layers"].AsNumber(defaults.layers), 0.0, 255.0));
        light.enabled = l["Enabled"].AsBool(defaults.enabled);
        light.baked = l["Baked"].AsBool(defaults.baked);
    }

    if (node.Has("Camera")) {
        const auto& c = node["Camera"];
        auto& camera = registry.emplace_or_replace<CameraComponent>(entity);
        // Defaults to perspective, so every scene written before orthographic
        // existed reads back exactly as it did.
        camera.projection = c["Orthographic"].AsBool(false)
                                ? CameraComponent::Projection::Orthographic
                                : CameraComponent::Projection::Perspective;
        camera.orthoHeight = c["OrthoHeight"].AsFloat(10.0f);
        camera.fov = c["FOV"].AsFloat(45.0f);
        camera.nearPlane = c["NearPlane"].AsFloat(0.1f);
        camera.farPlane = c["FarPlane"].AsFloat(100.0f);
        camera.position = readVec3(c["Position"], glm::vec3(0.0f, 1.2f, 4.0f));
        camera.yaw = c["Yaw"].AsFloat(-90.0f);
        camera.pitch = c["Pitch"].AsFloat(-10.0f);
        camera.movementSpeed = c["MovementSpeed"].AsFloat(3.5f);
        camera.mouseSensitivity = c["MouseSensitivity"].AsFloat(0.1f);
        // Defaults true, matching the component, so a scene authored before
        // the flag existed still yields a usable camera.
        camera.isPrimary = c["IsPrimary"].AsBool(true);

        // Also true, and the default is the whole compatibility story: this
        // component is emplace_or_replace'd above, so the struct's own default
        // is overwritten by whatever the reader writes. AsBool(false) here would
        // turn every camera in every existing scene to stone with no error
        // message anywhere.
        camera.flyControlsEnabled = c["FlyControls"].AsBool(true);

        // HP2. Absent is the default, which is every scene written before these existed; a clear mode this build does not know is Colour, so it draws no overlay.
        camera.enabled = c["Enabled"].AsBool(true);
        camera.priority = asI32(c["Priority"].AsNumber(0.0));
        camera.renderLayerMask = asU32(c["RenderLayerMask"].AsNumber(kAllRenderLayers));
        const std::string clear = c["ClearMode"].AsString("Colour");
        camera.clearMode = clear == "DepthOnly" ? CameraClearMode::DepthOnly : clear == "None" ? CameraClearMode::None : CameraClearMode::Colour;
        // HP3. Sizes are held to the limits where they are used (RenderTextures::Select), so what is written is what comes back.
        camera.targetTexture = c["TargetTexture"].AsString("");
        camera.targetWidth = asCount(c["TargetWidth"].AsNumber(CameraComponent{}.targetWidth));
        camera.targetHeight = asCount(c["TargetHeight"].AsNumber(CameraComponent{}.targetHeight));
        camera.targetInterval = asCount(c["TargetInterval"].AsNumber(CameraComponent{}.targetInterval));
        camera.targetFollowsMain = c["TargetFollowsMain"].AsBool(false);
        camera.updateCameraVectors();
    }

    if (node.Has("Material")) {
        const auto& m = node["Material"];
        auto& material = registry.emplace_or_replace<MaterialComponent>(entity);
        material.albedoColor = readVec4(m["Albedo"], glm::vec4(1.0f));
        // Defaults to false, so every scene written before this reads back lit.
        material.unlit = m["Unlit"].AsBool(false);
        material.albedoTexturePath = readAssetRef(m, "AlbedoTexture");
        material.normalTexturePath = readAssetRef(m, "NormalTexture");
        // Absent from every scene written before packed maps existed, which
        // reads as no map and so as exactly the surface it was.
        material.ormTexturePath = readAssetRef(m, "OrmTexture");
        // Absent from every scene written before overlays, and from every one
        // that names none since: no overlay, which adds nothing.
        material.overlayTexturePath = readAssetRef(m, "OverlayTexture");
        // The same for the gloss map: absent is none, a uniform gloss of one.
        material.glossTexturePath = readAssetRef(m, "GlossTexture");
        // Absent from every scene written before a surface could glow by a picture: none.
        material.emissiveTexturePath = readAssetRef(m, "EmissiveTexture");
        // Absent from every scene written before a ground could blend soils: a block that is off and names nothing.
        if (m.Has("SoilBlend")) {
            const auto& soil = m["SoilBlend"];
            material.soilBlend.enabled = soil["Enabled"].AsBool(false);
            material.soilBlend.weightMapPath = readAssetRef(soil, "WeightMap");
            material.soilBlend.soilAPath = readAssetRef(soil, "SoilA");
            material.soilBlend.soilBPath = readAssetRef(soil, "SoilB");
            material.soilBlend.soilCPath = readAssetRef(soil, "SoilC");
            material.soilBlend.soilDPath = readAssetRef(soil, "SoilD");
            material.soilBlend.scale = soil["Scale"].AsFloat(1.0f);
        } else {
            material.soilBlend = MaterialComponent::SoilBlend{};
        }
        // Absent from every scene written before the switch, and from every
        // one since that did not set it: each map read with its own wrap.
        material.clampToEdge = m["ClampToEdge"].AsBool(false);
        // Absent likewise, and each field on its own falls back to the default,
        // so a block missing a key reads as the sprite it would have been.
        if (m.Has("Sprite2D")) {
            const auto& sprite = m["Sprite2D"];
            const MaterialComponent::Sprite2DLight defaults{};
            material.sprite2D.enabled = sprite["Enabled"].AsBool(defaults.enabled);
            material.sprite2D.ambient = readVec3(sprite["Ambient"], defaults.ambient);
            material.sprite2D.height = sprite["Height"].AsFloat(defaults.height);
            material.sprite2D.lightMask = static_cast<uint8_t>(
                std::clamp(sprite["LightMask"].AsNumber(defaults.lightMask), 0.0, 255.0));
            material.sprite2D.normalYDown = sprite["NormalYDown"].AsBool(defaults.normalYDown);
            material.sprite2D.overlayStrength = sprite["OverlayStrength"].AsFloat(defaults.overlayStrength);
            material.sprite2D.vertical = sprite["Vertical"].AsBool(defaults.vertical);
            material.sprite2D.verticalBaseY = sprite["VerticalBaseY"].AsFloat(defaults.verticalBaseY);
            material.sprite2D.specularStrength = sprite["SpecularStrength"].AsFloat(defaults.specularStrength);
            material.sprite2D.specularPower = sprite["SpecularPower"].AsFloat(defaults.specularPower);
            material.sprite2D.bakedEye = sprite["BakedEye"].AsBool(defaults.bakedEye);
            material.sprite2D.bakedEyeY = sprite["BakedEyeY"].AsFloat(defaults.bakedEyeY);
            material.sprite2D.lightAlphaTest = sprite["LightAlphaTest"].AsBool(defaults.lightAlphaTest);
            material.sprite2D.lightShadows = sprite["LightShadows"].AsBool(defaults.lightShadows);
        }
        material.occlusionStrength = m["OcclusionStrength"].AsFloat(1.0f);
        material.roughness = m["Roughness"].AsFloat(0.4f);
        material.metallic = m["Metallic"].AsFloat(0.1f);
        material.ao = m["AO"].AsFloat(1.0f);
        material.materialPath = readAssetRef(m, "Asset");
        // Absent in every scene written before the blended pass existed, and
        // false is what those scenes rendered as.
        material.transparent = m["Transparent"].AsBool(false);
        // Absent in every scene written before a surface could ask for it (HK10), and false is what they were.
        material.groundBias = m["GroundBias"].AsBool(false);
        // Absent in every scene written before a surface could name a shader (HK9): none, and twelve zeros.
        material.surfaceShaderPath = readAssetRef(m, "SurfaceShader");
        const auto& surfaceParams = m["SurfaceParams"].AsArray();
        for (size_t i = 0; i < material.surfaceParams.size(); ++i) {
            material.surfaceParams[i] = i < surfaceParams.size() ? readVec4(surfaceParams[i], glm::vec4(0.0f)) : glm::vec4(0.0f);
        }
        // Absent in every scene written before a surface could be added, and
        // mixing is what those scenes blended with.
        // Any other word reads as Alpha too, as an unknown Background reads as
        // the sky: a scene naming a blend this build does not know draws mixing.
        const std::string blendWord = m["Blend"].AsString("Alpha");
        material.blend = blendWord == "Additive"        ? MaterialComponent::BlendMode::Additive
                       : blendWord == "Premultiplied" ? MaterialComponent::BlendMode::Premultiplied
                                                      : MaterialComponent::BlendMode::Alpha;
        // Absent means zero means no cutout, so a scene written before this
        // existed loads as the opaque material it was.
        material.alphaCutoff = m["AlphaCutoff"].AsFloat(0.0f);
        material.emissiveColor = readVec3(m["Emissive"], glm::vec3(0.0f));
        material.emissiveStrength = m["EmissiveStrength"].AsFloat(0.0f);
        // Absent from every scene written before texture coordinates could be
        // transformed, and the fallbacks here are the identity - so those
        // scenes load as exactly the surfaces they were.
        material.uvScale = readVec2(m["UvScale"], glm::vec2(1.0f, 1.0f));
        material.uvRotation = m["UvRotation"].AsFloat(0.0f);
        material.uvOffset = readVec2(m["UvOffset"], glm::vec2(0.0f, 0.0f));
    }

    // Absent from every scene written before a surface could be re-materialised,
    // and an empty list draws exactly what the file says - so those scenes load
    // as the models they already were.
    if (node.Has("SurfaceOverrides")) {
        auto& surfaces = registry.emplace_or_replace<SurfaceOverridesComponent>(entity);
        for (const auto& item : node["SurfaceOverrides"].AsArray()) {
            SurfaceOverride entry;
            entry.surface = item["Surface"].AsString("");
            // A nameless override can never match a surface, so it is dropped
            // here rather than sitting in the list being scanned every frame.
            if (entry.surface.empty()) continue;
            entry.albedoColor = readVec4(item["Albedo"], glm::vec4(1.0f));
            entry.roughness = item["Roughness"].AsFloat(0.5f);
            entry.metallic = item["Metallic"].AsFloat(0.0f);
            entry.emissiveColor = readVec3(item["Emissive"], glm::vec3(0.0f));
            entry.emissiveStrength = item["EmissiveStrength"].AsFloat(0.0f);
            surfaces.overrides.push_back(std::move(entry));
        }
    }

    if (node.Has("RigidBody")) {
        const auto& r = node["RigidBody"];
        auto& body = registry.emplace_or_replace<RigidBodyComponent>(entity);
        body.velocity = readVec3(r["Velocity"], glm::vec3(0.0f));
        body.mass = r["Mass"].AsFloat(1.0f);
        body.useGravity = r["UseGravity"].AsBool(true);
        body.isKinematic = r["IsKinematic"].AsBool(false);
        body.restitution = r["Restitution"].AsFloat(0.3f);
        body.friction = r["Friction"].AsFloat(0.4f);
        body.linearDamping = r["LinearDamping"].AsFloat(0.0f);
        body.angularVelocity = readVec3(r["AngularVelocity"], glm::vec3(0.0f));
        body.angularDamping = r["AngularDamping"].AsFloat(0.05f);
        body.freezeRotation = r["FreezeRotation"].AsBool(false);
        body.lockPosition = readBool3(r["LockPosition"]);
        body.lockRotation = readBool3(r["LockRotation"]);
        // A scene written before sleeping existed has no key and must keep
        // being allowed to sleep, which is the default for a new body too.
        body.allowSleep = r["AllowSleep"].AsBool(true);
        // Absent is false: the order every scene on disk was written against.
        body.integrateAfterSolve = r["IntegrateAfterSolve"].AsBool(false);
        // S2's three, absent in every scene written before them and in every body that leaves them alone.
        body.gravityScale = r["GravityScale"].AsFloat(1.0f);
        body.maxLinearSpeed = r["MaxLinearSpeed"].AsFloat(0.0f);
        body.maxFallSpeed = r["MaxFallSpeed"].AsFloat(0.0f);
    }

    if (node.Has("CharacterController")) {
        const auto& c = node["CharacterController"];
        auto& controller = registry.emplace_or_replace<CharacterControllerComponent>(entity);
        controller.up = readVec3(c["Up"], glm::vec3(0.0f, 1.0f, 0.0f));
        controller.maxSlopeDegrees = c["MaxSlopeDegrees"].AsFloat(46.0f);
        controller.stepHeight = c["StepHeight"].AsFloat(0.0f);
        controller.skinWidth = c["SkinWidth"].AsFloat(0.02f);
        controller.snapDistance = c["SnapDistance"].AsFloat(0.1f);
        controller.maxSlides = asI32(c["MaxSlides"].AsNumber(4.0));   // saturates and maps NaN to 0, as every other integer of this file (core/JsonInts.hpp); Move holds it to 1..16
        controller.stopOnSlope = c["StopOnSlope"].AsBool(true);
        controller.constantSpeedOnSlope = c["ConstantSpeedOnSlope"].AsBool(true);
        controller.inheritPlatformVelocity = c["InheritPlatformVelocity"].AsBool(true);
        controller.pushImpulse = c["PushImpulse"].AsFloat(0.0f);
    }

    if (node.Has("PhysicsMaterial")) {
        const auto& m = node["PhysicsMaterial"];
        auto& surface = registry.emplace_or_replace<PhysicsMaterialComponent>(entity);
        surface.friction = m["Friction"].AsFloat(0.4f);
        surface.restitution = m["Restitution"].AsFloat(0.3f);
        // A count: not a number and negative are 0, past what a SurfaceId holds is the most it holds (core/JsonInts.hpp).
        surface.surface = static_cast<SurfaceId>(std::min<uint32_t>(asCount(m["Surface"].AsNumber(0.0)), std::numeric_limits<SurfaceId>::max()));
    }

    if (node.Has("BoxCollider")) {
        auto& box = registry.emplace_or_replace<BoxColliderComponent>(entity);
        box.size = readVec3(node["BoxCollider"]["Size"], glm::vec3(1.0f));
        box.center = readVec3(node["BoxCollider"]["Center"], glm::vec3(0.0f));
        box.isTrigger = node["BoxCollider"]["IsTrigger"].AsBool(false);
        // The defaults matter: a scene written before layers existed has
        // neither key, and must keep colliding with everything.
        box.layer = asU32(
            node["BoxCollider"]["Layer"].AsNumber(CollisionLayer::kDefault));
        box.collidesWith = asU32(
            node["BoxCollider"]["CollidesWith"].AsNumber(CollisionLayer::kAll));
    }

    if (node.Has("SphereCollider")) {
        auto& sphere = registry.emplace_or_replace<SphereColliderComponent>(entity);
        sphere.radius = node["SphereCollider"]["Radius"].AsFloat(0.5f);
        sphere.center = readVec3(node["SphereCollider"]["Center"], glm::vec3(0.0f));
        sphere.isTrigger = node["SphereCollider"]["IsTrigger"].AsBool(false);
        sphere.layer = asU32(
            node["SphereCollider"]["Layer"].AsNumber(CollisionLayer::kDefault));
        sphere.collidesWith = asU32(
            node["SphereCollider"]["CollidesWith"].AsNumber(CollisionLayer::kAll));
    }

    if (node.Has("CapsuleCollider")) {
        auto& capsule = registry.emplace_or_replace<CapsuleColliderComponent>(entity);
        capsule.radius = node["CapsuleCollider"]["Radius"].AsFloat(0.5f);
        capsule.height = node["CapsuleCollider"]["Height"].AsFloat(2.0f);
        capsule.center = readVec3(node["CapsuleCollider"]["Center"], glm::vec3(0.0f));
        capsule.isTrigger = node["CapsuleCollider"]["IsTrigger"].AsBool(false);
        capsule.layer = asU32(
            node["CapsuleCollider"]["Layer"].AsNumber(CollisionLayer::kDefault));
        capsule.collidesWith = asU32(
            node["CapsuleCollider"]["CollidesWith"].AsNumber(CollisionLayer::kAll));
    }

    if (node.Has("CompoundCollider")) {
        auto& compound = registry.emplace_or_replace<CompoundColliderComponent>(entity);
        compound.parts.clear();
        for (const Json::Value& p : node["CompoundCollider"]["Parts"].AsArray()) {
            if (compound.parts.size() >= CompoundCollider::kMaxParts) break;
            ColliderPart part;
            const std::string shape = p["Shape"].AsString("Box");
            part.shape = shape == "Sphere" ? ColliderPart::Shape::Sphere : shape == "Capsule" ? ColliderPart::Shape::Capsule : ColliderPart::Shape::Box;
            part.center = readVec3(p["Center"], glm::vec3(0.0f));
            part.rotation = readVec3(p["Rotation"], glm::vec3(0.0f));
            part.size = readVec3(p["Size"], glm::vec3(1.0f));
            part.radius = p["Radius"].AsFloat(0.5f);
            part.height = p["Height"].AsFloat(2.0f);
            part.isTrigger = p["IsTrigger"].AsBool(false);
            part.layer = asU32(p["Layer"].AsNumber(CollisionLayer::kDefault));
            part.collidesWith = asU32(p["CollidesWith"].AsNumber(CollisionLayer::kAll));
            part.surface = static_cast<SurfaceId>(std::min<uint32_t>(asCount(p["Surface"].AsNumber(0.0)), std::numeric_limits<SurfaceId>::max()));
            compound.parts.push_back(part);
        }
    }

    if (node.Has("Joint")) {
        auto& joint = registry.emplace_or_replace<JointComponent>(entity);
        const auto type = asU32(node["Joint"]["Type"].AsNumber(0.0));
        // Clamped rather than cast blindly: a scene from a later build naming a
        // joint type this one has never heard of should be a point joint, not a
        // switch that falls through to whatever the enum happens to hold.
        joint.type = (type == 1) ? JointComponent::Type::Distance
                   : (type == 2) ? JointComponent::Type::Hinge
                   : (type == 3) ? JointComponent::Type::Weld
                   : (type == 4) ? JointComponent::Type::ConeTwist
                                 : JointComponent::Type::Point;
        joint.anchor = readVec3(node["Joint"]["Anchor"], glm::vec3(0.0f));
        joint.connectedAnchor = readVec3(node["Joint"]["ConnectedAnchor"], glm::vec3(0.0f));
        joint.axis = readVec3(node["Joint"]["Axis"], glm::vec3(0.0f, 1.0f, 0.0f));
        joint.connectedAxis =
            readVec3(node["Joint"]["ConnectedAxis"], glm::vec3(0.0f, 1.0f, 0.0f));
        joint.distance = node["Joint"]["Distance"].AsFloat(2.0f);
        joint.rope = node["Joint"]["Rope"].AsBool(false);
        // Absent from every scene written before limits existed, which reads
        // as a hinge that swings freely - exactly what those scenes had.
        joint.useLimit = node["Joint"]["UseLimit"].AsBool(false);
        joint.minAngle = node["Joint"]["MinAngle"].AsFloat(-1.5707963f);
        joint.maxAngle = node["Joint"]["MaxAngle"].AsFloat(1.5707963f);
        joint.swingLimit = node["Joint"]["SwingLimit"].AsFloat(JointComponent{}.swingLimit);
        joint.solveOrder = asI32(node["Joint"]["SolveOrder"].AsFloat(0.0f));
        joint.useSpring = node["Joint"]["UseSpring"].AsBool(false);
        joint.springFrequency = node["Joint"]["SpringFrequency"].AsFloat(0.0f);
        // Defaulting to critical rather than to zero: a scene written before
        // springs existed that somehow has one switched on should not read back
        // as an undamped oscillator.
        joint.springDamping = node["Joint"]["SpringDamping"].AsFloat(1.0f);
        joint.springRestAngle = node["Joint"]["SpringRestAngle"].AsFloat(0.0f);

        joint.useMotor = node["Joint"]["UseMotor"].AsBool(false);
        joint.motorSpeed = node["Joint"]["MotorSpeed"].AsFloat(0.0f);
        joint.maxMotorTorque = node["Joint"]["MaxMotorTorque"].AsFloat(10.0f);
        joint.breakForce = node["Joint"]["BreakForce"].AsFloat(0.0f);
        joint.breakTorque = node["Joint"]["BreakTorque"].AsFloat(0.0f);
        joint.stiffness = node["Joint"]["Stiffness"].AsFloat(0.8f);
        joint.enabled = node["Joint"]["Enabled"].AsBool(true);
        joint.collideConnected = node["Joint"]["CollideConnected"].AsBool(false);
        // connectedBody stays null here and is filled in by SceneSerializer,
        // which is the only thing that knows what an index into its entity
        // array means.
    }

    if (node.Has("ConvexHullCollider")) {
        const auto& h = node["ConvexHullCollider"];
        auto& hull = registry.emplace_or_replace<ConvexHullColliderComponent>(entity);
        hull.sourcePath = readAssetRef(h, "Source");
        hull.sourcePrimitive = h["Primitive"].AsString("");
        hull.isTrigger = h["IsTrigger"].AsBool(false);
        hull.layer = asU32(h["Layer"].AsNumber(CollisionLayer::kDefault));
        hull.collidesWith = asU32(h["CollidesWith"].AsNumber(CollisionLayer::kAll));
    }

    if (node.Has("MeshCollider")) {
        const auto& m = node["MeshCollider"];
        auto& mesh = registry.emplace_or_replace<MeshColliderComponent>(entity);
        mesh.sourcePath = readAssetRef(m, "Source");
        mesh.sourcePrimitive = m["Primitive"].AsString("");
        mesh.doubleSided = m["DoubleSided"].AsBool(false);
        mesh.isTrigger = m["IsTrigger"].AsBool(false);
        mesh.layer = asU32(m["Layer"].AsNumber(CollisionLayer::kDefault));
        mesh.collidesWith = asU32(m["CollidesWith"].AsNumber(CollisionLayer::kAll));
        // [name, surface] pairs; anything else in the list is passed over.
        for (const Json::Value& pair : m["Surfaces"].AsArray()) {
            if (!pair.IsArray() || pair.AsArray().size() != 2 || !pair.AsArray()[0].IsString() || !pair.AsArray()[1].IsNumber()) continue;
            const uint32_t id = std::min<uint32_t>(asCount(pair.AsArray()[1].AsNumber(0.0)), std::numeric_limits<SurfaceId>::max());
            mesh.surfaces.push_back({pair.AsArray()[0].AsString(), static_cast<SurfaceId>(id)});
        }
    }

    if (node.Has("HeightfieldCollider")) {
        auto& terrain = registry.emplace_or_replace<HeightfieldColliderComponent>(entity);
        // The defaults are TerrainGenerator::kPrimitive*, so a scene file that
        // only says the collider exists gets one that matches the "Terrain"
        // mesh primitive rather than a 0 x 0 grid that silently has no surface.
        terrain.width = asU32(
            node["HeightfieldCollider"]["Width"].AsNumber(TerrainGenerator::kPrimitiveWidth));
        terrain.depth = asU32(
            node["HeightfieldCollider"]["Depth"].AsNumber(TerrainGenerator::kPrimitiveDepth));
        terrain.heightScale = node["HeightfieldCollider"]["HeightScale"].AsFloat(
            TerrainGenerator::kPrimitiveHeightScale);
        terrain.thickness = node["HeightfieldCollider"]["Thickness"].AsFloat(4.0f);
        terrain.isTrigger = node["HeightfieldCollider"]["IsTrigger"].AsBool(false);
        terrain.layer = asU32(
            node["HeightfieldCollider"]["Layer"].AsNumber(CollisionLayer::kDefault));
        terrain.collidesWith = asU32(
            node["HeightfieldCollider"]["CollidesWith"].AsNumber(CollisionLayer::kAll));
        // S25: absent in every file written before it, which is the empty path, which is the procedural terrain.
        terrain.sourcePath = readAssetRef(node["HeightfieldCollider"], "Source");
    }

    if (node.Has("AudioListener")) {
        auto& listener = registry.emplace_or_replace<AudioListenerComponent>(entity);
        listener.isPrimary = node["AudioListener"]["IsPrimary"].AsBool(true);
        listener.space = readListenerSpace(node["AudioListener"]["Space"]);
    }

    if (node.Has("ReflectionProbe")) {
        const auto& p = node["ReflectionProbe"];
        auto& probe = registry.emplace_or_replace<ReflectionProbeComponent>(entity);
        probe.halfExtent = readVec3(p["HalfExtent"], glm::vec3(5.0f));
        probe.hdriPath = p["Hdri"].AsString("");
        probe.intensity = p["Intensity"].AsFloat(1.0f);
    }

    if (node.Has("AudioSource")) {
        const auto& a = node["AudioSource"];
        auto& audio = registry.emplace_or_replace<AudioSourceComponent>(entity);
        audio.soundFile = readAssetRef(a, "Clip", "assets/audio/ambient.wav");
        audio.volume = a["Volume"].AsFloat(0.8f);
        audio.pitch = a["Pitch"].AsFloat(1.0f);
        audio.isPlaying = a["Playing"].AsBool(true);
        audio.loop = a["Loop"].AsBool(true);
        audio.referenceDistance = a["ReferenceDistance"].AsFloat(1.5f);
        audio.maxDistance = a["MaxDistance"].AsFloat(40.0f);
        // S10. A scene written before these keys existed has none of them and reads as it always did.
        audio.spatialBlend = a["SpatialBlend"].AsFloat(1.0f);
        audio.rolloff = readRolloff(a["Rolloff"]);
        audio.rolloffFactor = a["RolloffFactor"].AsFloat(1.0f);
        audio.group = a["Group"].AsString("Sfx");
        audio.priority = static_cast<uint8_t>(std::clamp(asI32(a["Priority"].AsNumber(128.0)), 0, 255));
        // S27. A scene written before the key existed has none and reads as it always did.
        audio.cue = a["Cue"].AsString("");
        // HK18. Absent in an older scene, which is no filter.
        audio.lowPassAtMaxHz = a["LowPassAtMaxHz"].AsFloat(0.0f);
    }

    if (node.Has("UIText")) {
        const auto& t = node["UIText"];
        auto& text = registry.emplace_or_replace<UITextComponent>(entity);
        text.text = t["Text"].AsString("Score: 0");
        text.anchor = readAnchor(t["Anchor"], text.anchor);
        text.offset = readVec2(t["Offset"], text.offset);
        text.fontSize = t["FontSize"].AsFloat(32.0f);
        text.font = t["Font"].AsString("");
        text.color = readVec4(t["Color"], text.color);

        // Zero for a scene written before wrapping existed, which is the value
        // that means "do not wrap" - so every label in every saved scene keeps
        // running on one line exactly as it always has.
        text.wrapWidth = t["WrapWidth"].AsFloat(0.0f);

        // Absent, or a word this build does not know, is Center: what every
        // label was before alignment existed.
        const std::string alignWord = t["Align"].AsString("Center");
        text.align = alignWord == "Left"    ? UITextComponent::Align::Left
                   : alignWord == "Right" ? UITextComponent::Align::Right
                                          : UITextComponent::Align::Center;
        // Absent is screen-space, which is what every scene written before the key existed was loaded as.
        text.worldSpace = t["WorldSpace"].AsBool(false);
        text.shadow = t["Shadow"].AsBool(true);
        // HU5. Absent is the default, which draws as a scene without the key always did.
        text.overflow = readWord(t["Overflow"], kOverflowWords, UIText::Overflow::Visible);
        text.maxLines = std::max(0, static_cast<int>(t["MaxLines"].AsFloat(0.0f)));
        text.maxWidth = t["MaxWidth"].AsFloat(0.0f);
        text.minFontScale = t["MinFontScale"].AsFloat(0.5f);
        text.paragraphAlign = readWord(t["ParagraphAlign"], kAlignWords, UIText::Align::Start);
        text.direction = readWord(t["Direction"], kDirectionWords, UIText::Direction::Auto);
        text.textKey = t["TextKey"].AsString("");
        text.args = readArgs(t["Args"]);
        text.visible = t["Visible"].AsBool(true);
    }

    if (node.Has("UIButton")) {
        const auto& b = node["UIButton"];
        auto& button = registry.emplace_or_replace<UIButtonComponent>(entity);
        button.label = b["Label"].AsString("Play");
        button.anchor = readAnchor(b["Anchor"], button.anchor);
        button.offset = readVec2(b["Offset"], button.offset);
        button.size = readVec2(b["Size"], button.size);
        button.fontSize = b["FontSize"].AsFloat(28.0f);
        button.font = b["Font"].AsString("");
        button.cornerRadius = b["CornerRadius"].AsFloat(10.0f);
        button.color = readVec4(b["Color"], button.color);
        button.hoverColor = readVec4(b["HoverColor"], button.hoverColor);
        button.pressColor = readVec4(b["PressColor"], button.pressColor);
        button.disabledColor = readVec4(b["DisabledColor"], button.disabledColor);
        button.textColor = readVec4(b["TextColor"], button.textColor);
        button.overflow = readWord(b["Overflow"], kOverflowWords, UIText::Overflow::Visible);
        button.direction = readWord(b["Direction"], kDirectionWords, UIText::Direction::Auto);
        button.enabled = b["Enabled"].AsBool(true);
        button.blocksGame = b["BlocksGame"].AsBool(true);
        if (b.Has("Skin")) {   // S14: absent is no skin, the colour fill every scene before it was drawn with
            const auto& sk = b["Skin"];
            button.skin.normal = readAssetRef(sk, "Normal");
            button.skin.hover = readAssetRef(sk, "Hover");
            button.skin.pressed = readAssetRef(sk, "Pressed");
            button.skin.disabled = readAssetRef(sk, "Disabled");
            button.skin.focused = readAssetRef(sk, "Focused");
            const auto& border = sk["Border"].AsArray();
            if (border.size() == 4) {
                button.skin.border.left = border[0].AsFloat(0.0f);
                button.skin.border.top = border[1].AsFloat(0.0f);
                button.skin.border.right = border[2].AsFloat(0.0f);
                button.skin.border.bottom = border[3].AsFloat(0.0f);
            }
            button.skin.textureSize = readVec2(sk["TextureSize"], glm::vec2(0.0f));
            button.skin.border.tiled = sk["Tiled"].AsBool(false);
        }
        button.textKey = b["TextKey"].AsString("");
        button.args = readArgs(b["Args"]);
        button.visible = b["Visible"].AsBool(true);
    }

    if (node.Has("UITextField")) {
        const auto& f = node["UITextField"];
        auto& field = registry.emplace_or_replace<UITextFieldComponent>(entity);
        field.text = f["Text"].AsString("");
        field.placeholder = f["Placeholder"].AsString("Enter your name");
        field.anchor = readAnchor(f["Anchor"], field.anchor);
        field.offset = readVec2(f["Offset"], field.offset);
        field.size = readVec2(f["Size"], field.size);
        field.fontSize = f["FontSize"].AsFloat(26.0f);
        field.font = f["Font"].AsString("");
        field.cornerRadius = f["CornerRadius"].AsFloat(8.0f);
        field.maxLength = asI32(f["MaxLength"].AsFloat(24.0f));
        field.color = readVec4(f["Color"], field.color);
        field.focusColor = readVec4(f["FocusColor"], field.focusColor);
        field.borderColor = readVec4(f["BorderColor"], field.borderColor);
        field.focusBorderColor = readVec4(f["FocusBorderColor"], field.focusBorderColor);
        field.textColor = readVec4(f["TextColor"], field.textColor);
        field.placeholderColor = readVec4(f["PlaceholderColor"], field.placeholderColor);
        field.enabled = f["Enabled"].AsBool(true);
        field.blocksGame = f["BlocksGame"].AsBool(true);
        field.textKey = f["TextKey"].AsString("");
        field.args = readArgs(f["Args"]);
        field.direction = readWord(f["Direction"], kDirectionWords, UIText::Direction::Auto);
        field.bidiEditing = f["BidiEditing"].AsBool(false);
        field.visible = f["Visible"].AsBool(true);

        // The caret follows the text rather than being restored: a scene that
        // authored a default in the box should open with the caret after it,
        // which is where someone about to edit it would want to start.
        field.caret = static_cast<int>(field.text.size());
    }

    // S14: a toggle and a slider (what is written and what is not is said where they are written). Every key is optional and absent reads as the component's default.
    if (node.Has("UIToggle")) {
        const auto& t = node["UIToggle"];
        auto& toggle = registry.emplace_or_replace<UIToggleComponent>(entity);
        toggle.label = t["Label"].AsString("Option");
        toggle.textKey = t["TextKey"].AsString("");
        toggle.args = readArgs(t["Args"]);
        toggle.anchor = readAnchor(t["Anchor"], toggle.anchor);
        toggle.offset = readVec2(t["Offset"], toggle.offset);
        toggle.size = readVec2(t["Size"], toggle.size);
        toggle.fontSize = t["FontSize"].AsFloat(26.0f);
        toggle.font = t["Font"].AsString("");
        toggle.direction = readWord(t["Direction"], kDirectionWords, UIText::Direction::Auto);
        toggle.checked = t["Checked"].AsBool(false);
        toggle.group = asI32(t["Group"].AsFloat(0.0f));
        toggle.boxColor = readVec4(t["BoxColor"], toggle.boxColor);
        toggle.hoverColor = readVec4(t["HoverColor"], toggle.hoverColor);
        toggle.pressColor = readVec4(t["PressColor"], toggle.pressColor);
        toggle.checkColor = readVec4(t["CheckColor"], toggle.checkColor);
        toggle.textColor = readVec4(t["TextColor"], toggle.textColor);
        toggle.onImage = readAssetRef(t, "OnImage");
        toggle.offImage = readAssetRef(t, "OffImage");
        toggle.enabled = t["Enabled"].AsBool(true);
        toggle.blocksGame = t["BlocksGame"].AsBool(true);
        toggle.visible = t["Visible"].AsBool(true);
    }

    if (node.Has("UISlider")) {
        const auto& sl = node["UISlider"];
        auto& slider = registry.emplace_or_replace<UISliderComponent>(entity);
        slider.value = sl["Value"].AsFloat(0.5f);
        slider.minValue = sl["Min"].AsFloat(0.0f);
        slider.maxValue = sl["Max"].AsFloat(1.0f);
        slider.step = sl["Step"].AsFloat(0.0f);
        slider.horizontal = sl["Horizontal"].AsBool(true);
        slider.anchor = readAnchor(sl["Anchor"], slider.anchor);
        slider.offset = readVec2(sl["Offset"], slider.offset);
        slider.size = readVec2(sl["Size"], slider.size);
        slider.trackColor = readVec4(sl["TrackColor"], slider.trackColor);
        slider.fillColor = readVec4(sl["FillColor"], slider.fillColor);
        slider.handleColor = readVec4(sl["HandleColor"], slider.handleColor);
        slider.handleHoverColor = readVec4(sl["HandleHoverColor"], slider.handleHoverColor);
        slider.trackImage = readAssetRef(sl, "TrackImage");
        slider.fillImage = readAssetRef(sl, "FillImage");
        slider.handleImage = readAssetRef(sl, "HandleImage");
        slider.enabled = sl["Enabled"].AsBool(true);
        slider.blocksGame = sl["BlocksGame"].AsBool(true);
        slider.visible = sl["Visible"].AsBool(true);
    }

    if (node.Has("UIVirtualStick")) {
        const auto& n = node["UIVirtualStick"];
        auto& stick = registry.emplace_or_replace<UIVirtualStickComponent>(entity);
        stick.name = n["Name"].AsString(stick.name);
        stick.axisX = n["AxisX"].AsString(stick.axisX);
        stick.axisY = n["AxisY"].AsString(stick.axisY);
        stick.anchor = readAnchor(n["Anchor"], stick.anchor);
        stick.offset = readVec2(n["Offset"], stick.offset);
        stick.radius = n["Radius"].AsFloat(stick.radius);
        stick.knobRadius = n["KnobRadius"].AsFloat(stick.knobRadius);
        stick.deadZone = n["DeadZone"].AsFloat(stick.deadZone);
        stick.color = readVec4(n["Color"], stick.color);
        stick.knobColor = readVec4(n["KnobColor"], stick.knobColor);
        stick.visible = n["Visible"].AsBool(true);
    }

    if (node.Has("UITouchButton")) {
        const auto& n = node["UITouchButton"];
        auto& button = registry.emplace_or_replace<UITouchButtonComponent>(entity);
        button.name = n["Name"].AsString(button.name);
        button.action = n["Action"].AsString(button.action);
        button.label = n["Label"].AsString("");
        button.textKey = n["TextKey"].AsString("");
        button.args = readArgs(n["Args"]);
        button.anchor = readAnchor(n["Anchor"], button.anchor);
        button.offset = readVec2(n["Offset"], button.offset);
        button.radius = n["Radius"].AsFloat(button.radius);
        button.fontSize = n["FontSize"].AsFloat(button.fontSize);
        button.font = n["Font"].AsString("");
        button.color = readVec4(n["Color"], button.color);
        button.pressedColor = readVec4(n["PressedColor"], button.pressedColor);
        button.textColor = readVec4(n["TextColor"], button.textColor);
        button.haptic = n["Haptic"].AsFloat(0.0f);
        button.enabled = n["Enabled"].AsBool(true);
        button.visible = n["Visible"].AsBool(true);
    }

    if (node.Has("UIPanel")) {
        const auto& p = node["UIPanel"];
        auto& panel = registry.emplace_or_replace<UIPanelComponent>(entity);
        panel.anchor = readAnchor(p["Anchor"], panel.anchor);
        panel.offset = readVec2(p["Offset"], panel.offset);
        panel.size = readVec2(p["Size"], panel.size);
        panel.color = readVec4(p["Color"], panel.color);
        panel.cornerRadius = p["CornerRadius"].AsFloat(6.0f);
        panel.fill = p["Fill"].AsFloat(1.0f);
        panel.drawTrack = p["DrawTrack"].AsBool(false);
        panel.trackColor = readVec4(p["TrackColor"], panel.trackColor);
        panel.fillWidth = p["FillWidth"].AsBool(false);
        panel.fillHeight = p["FillHeight"].AsBool(false);

        // False for every scene written before clipping existed, which is the
        // value that confines nothing - so no saved HUD loses an element to a
        // clip it never asked for.
        panel.clipsChildren = p["ClipsChildren"].AsBool(false);
        panel.blocksGame = p["BlocksGame"].AsBool(false);
        panel.visible = p["Visible"].AsBool(true);
    }

    if (node.Has("UIShape")) {
        const auto& sh = node["UIShape"];
        auto& shape = registry.emplace_or_replace<UIShapeComponent>(entity);

        // Clamped rather than trusted. An out-of-range kind read straight into
        // the enum is a switch that falls through to nothing, which draws an
        // empty marker and looks like the entity was never reached.
        const int kind = asI32(sh["Kind"].AsFloat(0.0f));
        shape.kind = (kind >= 0 && kind <= 2) ? static_cast<UIShapeComponent::Kind>(kind)
                                              : UIShapeComponent::Kind::Ring;

        shape.worldSpace = sh["WorldSpace"].AsBool(true);
        shape.anchor = readAnchor(sh["Anchor"], shape.anchor);
        shape.offset = readVec2(sh["Offset"], shape.offset);
        shape.radius = sh["Radius"].AsFloat(24.0f);
        shape.endpoint = readVec3(sh["Endpoint"], shape.endpoint);
        shape.thickness = sh["Thickness"].AsFloat(3.0f);
        shape.segments = asI32(sh["Segments"].AsFloat(40.0f));
        shape.color = readVec4(sh["Color"], shape.color);
        shape.visible = sh["Visible"].AsBool(true);
    }

    if (node.Has("UIStack")) {
        const auto& st = node["UIStack"];
        auto& stack = registry.emplace_or_replace<UIStackComponent>(entity);
        stack.horizontal = st["Horizontal"].AsBool(false);
        stack.anchor = readAnchor(st["Anchor"], stack.anchor);
        stack.offset = readVec2(st["Offset"], stack.offset);
        stack.spacing = st["Spacing"].AsFloat(8.0f);
        stack.visible = st["Visible"].AsBool(true);
    }

    if (node.Has("UIImage")) {
        const auto& im = node["UIImage"];
        auto& image = registry.emplace_or_replace<UIImageComponent>(entity);
        image.path = readAssetRef(im, "Path");
        image.anchor = readAnchor(im["Anchor"], image.anchor);
        image.offset = readVec2(im["Offset"], image.offset);
        image.size = readVec2(im["Size"], image.size);
        image.uvMin = readVec2(im["UvMin"], image.uvMin);
        image.uvMax = readVec2(im["UvMax"], image.uvMax);
        image.tint = readVec4(im["Tint"], image.tint);
        image.cornerRadius = im["CornerRadius"].AsFloat(0.0f);
        const auto& border = im["Border"].AsArray();
        if (border.size() == 4) {
            image.border.left = border[0].AsFloat(0.0f);
            image.border.top = border[1].AsFloat(0.0f);
            image.border.right = border[2].AsFloat(0.0f);
            image.border.bottom = border[3].AsFloat(0.0f);
        }
        image.border.tiled = im["Tiled"].AsBool(false);
        image.textureSize = readVec2(im["TextureSize"], glm::vec2(0.0f));   // absent is zero: the file's own size is asked of the store at draw time
        image.visible = im["Visible"].AsBool(true);
        image.fillWidth = im["FillWidth"].AsBool(false);
        image.fillHeight = im["FillHeight"].AsBool(false);
    }

    if (node.Has("UIOrder")) {
        auto& ordering = registry.emplace_or_replace<UIOrderComponent>(entity);
        ordering.order = asI32(node["UIOrder"]["Order"].AsFloat(0.0f));
        ordering.layer = asI32(node["UIOrder"]["Layer"].AsFloat(0.0f));
        ordering.z = asI32(node["UIOrder"]["Z"].AsFloat(0.0f));
    }

    if (node.Has("Script")) {
        const auto& s = node["Script"];
        auto& script = registry.emplace_or_replace<ScriptComponent>(entity,
            s["Name"].AsString("RotatorScript"), s["Enabled"].AsBool(true));

        // Absent in scenes written before parameters existed, which is the
        // ordinary case and needs no migration: a script with no authored
        // parameters reads its own fallbacks, which is what it did before.
        if (s.Has("Parameters") && s["Parameters"].IsObject()) {
            for (const auto& [name, value] : s["Parameters"].AsObject()) {
                script.parameters.emplace_back(name, value.AsFloat(0.0f));
            }
        }
    }

    if (node.Has("ParticleEmitter")) {
        auto& emitter = registry.emplace_or_replace<ParticleEmitterComponent>(entity);
        const auto& e = node["ParticleEmitter"];
        // Older scenes wrote a bare `true` here. AsBool on an object returns
        // the fallback, so those still load - they just get the defaults,
        // which is exactly what they stored.
        if (e.IsObject()) {
            emitter.maxParticles = asU32(e["MaxParticles"].AsNumber(100.0));
            emitter.emitRate = e["EmitRate"].AsFloat(10.0f);
            emitter.particleLifetime = e["ParticleLifetime"].AsFloat(2.0f);
            emitter.startColor = readVec4(e["StartColor"], glm::vec4(1.0f, 0.6f, 0.1f, 1.0f));
            emitter.endColor = readVec4(e["EndColor"], glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
            emitter.velocityRange = readVec3(e["VelocityRange"], glm::vec3(0.5f, 2.0f, 0.5f));
            emitter.particleSize = e["ParticleSize"].AsFloat(0.08f);

            // X6: each of these is absent from a scene that never set it (and from every scene written before they existed), and
            // an absent key is the field's default, which is the emitter's behaviour before the key did.
            const ParticleEmitterComponent defaults;
            emitter.seed = asU32(e["Seed"].AsNumber(double(defaults.seed)));
            emitter.shape = readEmitterShape(e["Shape"]);
            emitter.shapeSize = readVec3(e["ShapeSize"], defaults.shapeSize);
            emitter.shapeShell = e["ShapeShell"].AsBool(defaults.shapeShell);
            emitter.coneAngle = e["ConeAngle"].AsFloat(defaults.coneAngle);
            emitter.direction = readEmitterDirection(e["Direction"]);
            emitter.directionAxis = readVec3(e["DirectionAxis"], defaults.directionAxis);
            emitter.speedMin = e["SpeedMin"].AsFloat(defaults.speedMin);
            emitter.speedMax = e["SpeedMax"].AsFloat(defaults.speedMax);
            emitter.duration = e["Duration"].AsFloat(defaults.duration);
            emitter.loop = e["Loop"].AsBool(defaults.loop);
            emitter.prewarm = e["Prewarm"].AsBool(defaults.prewarm);
            emitter.playOnAwake = e["PlayOnAwake"].AsBool(defaults.playOnAwake);
            emitter.texturePath = readAssetRef(e, "TexturePath");
            emitter.atlasColumns = asU32(e["AtlasColumns"].AsNumber(double(defaults.atlasColumns)));
            emitter.atlasRows = asU32(e["AtlasRows"].AsNumber(double(defaults.atlasRows)));
            emitter.frameOverLife = e["FrameOverLife"].AsBool(defaults.frameOverLife);
            // As a material's Blend: any other word reads as Alpha.
            const std::string blendWord = e["Blend"].AsString("Alpha");
            emitter.blend = blendWord == "Additive"        ? MaterialComponent::BlendMode::Additive
                          : blendWord == "Premultiplied" ? MaterialComponent::BlendMode::Premultiplied
                                                         : MaterialComponent::BlendMode::Alpha;
            emitter.unlit = e["Unlit"].AsBool(defaults.unlit);
            if (e["Bursts"].IsArray()) {
                const auto& list = e["Bursts"].AsArray();
                if (list.size() > kMaxBurstsPerEmitter) {
                    SUPERSONIC_LOG_WARN("ComponentCodec") << "An emitter lists " << list.size() << " bursts; keeping the first "
                                                          << kMaxBurstsPerEmitter << "." << std::endl;
                }
                for (size_t i = 0; i < list.size() && i < kMaxBurstsPerEmitter; ++i) {
                    if (!list[i].IsObject()) continue;
                    EmitterBurst burst;
                    burst.time = list[i]["Time"].AsFloat(burst.time);
                    // Counts, not bit patterns: a negative number is none (as the script block's burst refuses a count of 0 or less) and
                    // a large one stays large, where `asU32`'s wrap made -5 four billion particles.
                    burst.count = asCount(list[i]["Count"].AsNumber(double(burst.count)));
                    burst.cycles = asCount(list[i]["Cycles"].AsNumber(double(burst.cycles)));
                    burst.interval = list[i]["Interval"].AsFloat(burst.interval);
                    emitter.bursts.push_back(burst);
                }
            }
        }
    }

    if (node.Has("SpriteAnimation")) {
        auto& sprite = registry.emplace_or_replace<SpriteAnimationComponent>(entity);
        const auto& s = node["SpriteAnimation"];
        if (s.IsObject()) {
            // Columns and rows default to ONE, not zero: one cell is the whole
            // texture, which is what a sheet that says nothing about its grid
            // has to mean. Zero would be a division, and a key missing from an
            // older scene must never be the difference between a picture and a
            // crash.
            sprite.columns = asU32(s["Columns"].AsNumber(1.0));
            sprite.rows = asU32(s["Rows"].AsNumber(1.0));
            sprite.firstFrame = asU32(s["FirstFrame"].AsNumber(0.0));
            sprite.frameCount = asU32(s["FrameCount"].AsNumber(0.0));
            sprite.framesPerSecond = s["FramesPerSecond"].AsFloat(12.0f);
            sprite.loop = s["Loop"].AsBool(true);
            sprite.playing = s["Playing"].AsBool(true);
            sprite.frame = asU32(s["Frame"].AsNumber(0.0));
            sprite.elapsed = s["Elapsed"].AsFloat(0.0f);
        }
    }

    if (node.Has("Interpolated") && InterpolatedKeyOptsIn(node["Interpolated"])) {
        // An object (whatever it holds) or the literal true opts in; false and null say no, and so does a shape nobody could mean by it (see InterpolatedKeyOptsIn).
        // Fresh runtime state, `automatic` off: this is the scene's component and the world switch never takes it back. A distance that is not a finite
        // positive number (a negative, text, 1e999) is no limit, not a limit of the wrong sign: the same rule EndTick applies, applied where the file is read.
        auto& interpolated = registry.emplace_or_replace<InterpolatedTransformComponent>(entity);
        const auto& i = node["Interpolated"];
        if (i.IsObject()) {
            const float distance = i["TeleportDistance"].AsFloat(0.0f);
            interpolated.teleportDistance = (std::isfinite(distance) && distance > 0.0f) ? distance : 0.0f;
        }
    }

    if (node.Has("SpriteEvents")) {
        // A value that is not a list, an entry that is not an object with a non-empty string name, and every entry past
        // kMaxSpriteEventKeys are dropped, and an entity left with no keys has no component: what the writer's "only
        // when non-empty" means to a reader.
        SpriteEventsComponent track;
        if (node["SpriteEvents"].IsArray()) {
            for (const Json::Value& entry : node["SpriteEvents"].AsArray()) {
                if (track.events.size() >= kMaxSpriteEventKeys) break;
                if (!entry.IsObject() || !entry["Name"].IsString() || entry["Name"].AsString().empty()) continue;
                SpriteEventKey key;
                key.frame = asU32(entry["Frame"].AsNumber(0.0));
                key.name = entry["Name"].AsString();
                track.events.push_back(std::move(key));
            }
        }
        if (track.events.empty()) {
            registry.remove<SpriteEventsComponent>(entity);
        } else {
            registry.emplace_or_replace<SpriteEventsComponent>(entity, std::move(track));
        }
    }

    if (node.Has("UINavigationNeighbours")) {
        // A value that is not an object is no component; within one, a direction that is not an id names nothing.
        const auto& n = node["UINavigationNeighbours"];
        if (!n.IsObject()) {
            registry.remove<UINavigationNeighboursComponent>(entity);
        } else {
            auto& named = registry.emplace_or_replace<UINavigationNeighboursComponent>(entity);
            const auto read = [&n](const char* key) { return EntityRef{n[key].IsNumber() ? asId(n[key].AsNumber(0.0)) : EntityIds::kNone}; };
            named.up = read("Up");
            named.down = read("Down");
            named.left = read("Left");
            named.right = read("Right");
        }
    }

    if (node.Has("BoneAttach")) {
        // A value that is not an object is no attachment. Within an object each field falls back to its default: a target that is
        // not a number (or not an id) is the hierarchy parent, a joint that is not a string is none, a vector that is not three
        // numbers is the default offset. A number a file cannot hold finitely stays what it was written as: the pass that uses it
        // refuses a matrix that is not a number and leaves the entity where its transform puts it.
        const auto& b = node["BoneAttach"];
        if (!b.IsObject()) {
            registry.remove<BoneAttachComponent>(entity);
        } else {
            auto& attach = registry.emplace_or_replace<BoneAttachComponent>(entity);
            attach.skinned.id = b["Skinned"].IsNumber() ? asId(b["Skinned"].AsNumber(0.0)) : EntityIds::kNone;
            attach.joint = b["Joint"].AsString();
            attach.offsetPosition = readVec3(b["Position"], glm::vec3(0.0f));
            attach.offsetRotation = readVec3(b["Rotation"], glm::vec3(0.0f));
            attach.offsetScale = readVec3(b["Scale"], glm::vec3(1.0f));
        }
    }

    if (node.Has("IK")) {
        // A value that is not an array is no component; a chain that is not an object is skipped, and no more than kMaxIKChains are read.
        const auto& list = node["IK"];
        if (!list.IsArray()) {
            registry.remove<IKComponent>(entity);
        } else {
            auto& ik = registry.emplace_or_replace<IKComponent>(entity);
            for (const auto& c : list.AsArray()) {
                if (!c.IsObject() || ik.chains.size() >= kMaxIKChains) continue;
                IKChain chain;
                const std::uint32_t type = asU32(c["Type"].AsNumber(0.0));
                chain.type = type <= static_cast<std::uint32_t>(IKType::Aim) ? static_cast<IKType>(type) : IKType::TwoBone;
                chain.joint = c["Joint"].AsString();
                chain.tip = c["Tip"].AsString();
                chain.target.id = c["Target"].IsNumber() ? asId(c["Target"].AsNumber(0.0)) : EntityIds::kNone;
                chain.point = readVec3(c["Point"], chain.point);
                chain.pole = readVec3(c["Pole"], chain.pole);
                chain.axis = readVec3(c["Axis"], chain.axis);
                chain.weight = c["Weight"].AsFloat(chain.weight);
                chain.maxAngleDegrees = c["MaxAngle"].AsFloat(chain.maxAngleDegrees);
                ik.chains.push_back(std::move(chain));
            }
        }
    }

    if (node.Has("FootIK")) {
        const auto& f = node["FootIK"];
        if (!f.IsObject()) {
            registry.remove<FootIKComponent>(entity);
        } else {
            auto& feet = registry.emplace_or_replace<FootIKComponent>(entity);
            feet.hips = f["Hips"].AsString();
            if (f["Feet"].IsArray()) {
                for (const auto& name : f["Feet"].AsArray()) {
                    if (feet.feet.size() < kMaxIKFeet) feet.feet.push_back(name.AsString());
                }
            }
            feet.ground = f["Ground"].AsFloat(feet.ground);
            feet.maxStep = f["MaxStep"].AsFloat(feet.maxStep);
            feet.maxDrop = f["MaxDrop"].AsFloat(feet.maxDrop);
            if (f["Layers"].IsNumber()) feet.layerMask = asU32(f["Layers"].AsNumber(0.0));
            feet.weight = f["Weight"].AsFloat(feet.weight);
            feet.pole = readVec3(f["Pole"], feet.pole);
        }
    }

    if (node.Has("RootMotion")) {
        // As BoneAttach: a value that is not an object is no component, and within one each field falls back to its default.
        const auto& m = node["RootMotion"];
        if (!m.IsObject()) {
            registry.remove<RootMotionComponent>(entity);
        } else {
            auto& motion = registry.emplace_or_replace<RootMotionComponent>(entity);
            const RootMotionComponent defaults;
            motion.joint = m["Joint"].AsString();
            motion.body.id = m["Body"].IsNumber() ? asId(m["Body"].AsNumber(0.0)) : EntityIds::kNone;
            motion.turn = m["Turn"].AsBool(defaults.turn);
            motion.vertical = m["Vertical"].AsBool(defaults.vertical);
            motion.apply = m["Apply"].AsBool(defaults.apply);
            motion.useGravity = m["UseGravity"].AsBool(defaults.useGravity);
            motion.fromGraph = m["FromGraph"].AsBool(defaults.fromGraph);
        }
    }

    if (node.Has("Ragdoll")) {
        const auto& r = node["Ragdoll"];
        if (!r.IsObject()) {
            registry.remove<RagdollComponent>(entity);
        } else {
            auto& ragdoll = registry.emplace_or_replace<RagdollComponent>(entity);
            ragdoll.definitionPath = r["DefinitionPath"].AsString();
            if (r["Layer"].IsNumber()) ragdoll.layer = asU32(r["Layer"].AsNumber(0.0));
            if (r["CollidesWith"].IsNumber()) ragdoll.collidesWith = asU32(r["CollidesWith"].AsNumber(0.0));
            ragdoll.selfCollide = r["SelfCollide"].AsBool(ragdoll.selfCollide);
            ragdoll.freezeAfter = r["FreezeAfter"].AsFloat(ragdoll.freezeAfter);
            ragdoll.restDistance = r["RestDistance"].AsFloat(ragdoll.restDistance);
            ragdoll.limitFrequency = r["LimitFrequency"].AsFloat(ragdoll.limitFrequency);
        }
    }

    if (node.Has("RagdollBody")) {
        if (node["RagdollBody"].AsBool(false)) registry.emplace_or_replace<RagdollBoneComponent>(entity);
        else registry.remove<RagdollBoneComponent>(entity);
    }

    if (node.Has("Tilemap")) {
        auto& tilemap = registry.emplace_or_replace<TilemapComponent>(entity);
        const auto& t = node["Tilemap"];
        if (t.IsObject()) {
            // The atlas defaults to one cell, as a sprite sheet does: the whole
            // texture, which is what a grid the file says nothing about must
            // mean. The map defaults to the component's own default size.
            tilemap.atlasColumns = asU32(t["AtlasColumns"].AsNumber(1.0));
            tilemap.atlasRows = asU32(t["AtlasRows"].AsNumber(1.0));

            const TilemapComponent defaults;
            const auto width = asU32(t["Width"].AsNumber(defaults.width));
            const auto height = asU32(t["Height"].AsNumber(defaults.height));

            // A file can say any size, and the cells are allocated by the
            // size it says, so the cap is checked HERE and not left to the
            // bake - by then a hundred-thousand-square map has asked for forty
            // gigabytes from inside a scene load. A refused size leaves the
            // map at its default size and empty, with the entity intact and
            // a line saying why, which is what a load that cannot honour a
            // number is meant to do.
            if (!tilemap.Resize(width, height)) {
                SUPERSONIC_LOG_WARN("ComponentCodec")
                    << "A " << width << "x" << height << " tilemap is over the cap of "
                    << TilemapComponent::kMaxCells << " cells; loading it at "
                    << tilemap.width << "x" << tilemap.height << ", empty." << std::endl;
            } else {
                // As many cells as the array has and the map can hold,
                // whichever is fewer. Too few - a file written by hand, or by
                // a writer that trimmed trailing empties - leaves the rest
                // empty; too many is a map that was shrunk in a text editor
                // without its cells being cut, and the cells past the end are
                // dropped rather than wrapped onto the next row. A cell that
                // is not a number is empty.
                const auto& cells = t["Cells"].AsArray();
                // Resize accepted the size, so the count is under the cap and fits a size_t.
                const size_t count = std::min(cells.size(), static_cast<size_t>(tilemap.cellCount()));
                for (size_t i = 0; i < count; ++i) {
                    tilemap.cells[i] = asI32(
                        cells[i].AsNumber(static_cast<double>(TilemapComponent::kEmpty)));
                }
            }
        }
    }

    // The world nine-slice (S15).
    if (node.Has("NineSlice")) {
        auto& slice = registry.emplace_or_replace<NineSliceComponent>(entity);
        const auto& n = node["NineSlice"];
        if (n.IsObject()) {
            // Each field falls back to the component's own default when it is the wrong shape, not finite, or cannot mean anything: a
            // box is a pair of numbers, a border is four that are not negative, a unit is positive. A file can say anything, and what a
            // bake does with a number that is not one is the stretched quad, which would hide the typo as a smear.
            const NineSliceComponent defaults;
            const auto finiteOr = [](float value, float fallback) { return std::isfinite(value) ? value : fallback; };

            const glm::vec2 size = readVec2(n["Size"], defaults.size);
            slice.size = glm::vec2(finiteOr(size.x, defaults.size.x), finiteOr(size.y, defaults.size.y));

            const glm::vec4 border = readVec4(n["Border"], glm::vec4(0.0f));
            const auto edge = [&](float value) { return std::isfinite(value) && value > 0.0f ? value : 0.0f; };
            slice.border = NineSliceComponent::Border{edge(border.x), edge(border.y), edge(border.z), edge(border.w)};

            const float unit = n["PixelsPerUnit"].AsFloat(defaults.pixelsPerUnit);
            slice.pixelsPerUnit = std::isfinite(unit) && unit > 0.0f ? unit : defaults.pixelsPerUnit;

            const glm::vec2 pivot = readVec2(n["Pivot"], defaults.pivot);
            slice.pivot = glm::vec2(finiteOr(pivot.x, defaults.pivot.x), finiteOr(pivot.y, defaults.pivot.y));
            slice.tiled = n["Tiled"].AsBool(false);
        }
    }

    // The tile collider (S35). Every key has the default a scene written without it means: a collider with no table makes every painted cell Solid. A table longer than
    // any atlas a map can have is cut (a file can say anything, and the cells that name an index past it are Solid anyway).
    if (node.Has("TilemapCollider")) {
        const auto& g = node["TilemapCollider"];
        auto& grid = registry.emplace_or_replace<TilemapColliderComponent>(entity);
        const TilemapColliderComponent defaults;
        grid.isTrigger = g["IsTrigger"].AsBool(false);
        grid.layer = asU32(g["Layer"].AsNumber(CollisionLayer::kDefault));
        grid.collidesWith = asU32(g["CollidesWith"].AsNumber(CollisionLayer::kAll));
        grid.thickness = g["Thickness"].AsFloat(defaults.thickness);
        const auto& shapes = g["Shapes"].AsArray();
        const size_t count = std::min(shapes.size(), TilemapComponent::kMaxCells);
        if (shapes.size() > count) {
            SUPERSONIC_LOG_WARN("ComponentCodec") << "A tile collider's shape table has " << shapes.size() << " entries; keeping the first " << count << "." << std::endl;
        }
        grid.shapes.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            // A value past a byte is not one of the four shapes, which reads as Solid (TileGrid::ShapeAt); 255 says so without wrapping into a valid one.
            const uint32_t value = asU32(shapes[i].AsNumber(1.0));
            grid.shapes.push_back(static_cast<uint8_t>(value > 255u ? 255u : value));
        }
    }

    if (node.Has("OneWayPlatform")) {
        registry.emplace_or_replace<OneWayPlatformComponent>(entity).normal = readVec3(node["OneWayPlatform"]["Normal"], glm::vec3(0.0f, 1.0f, 0.0f));
    }

    // A moving platform's path is a list a file can make as long as it likes, and each waypoint is a point the platform is moved to: bounded, as the tile collider's table.
    if (node.Has("MovingPlatform")) {
        const auto& m = node["MovingPlatform"];
        auto& platform = registry.emplace_or_replace<MovingPlatformComponent>(entity);
        const auto& waypoints = m["Waypoints"].AsArray();
        const size_t count = std::min(waypoints.size(), kMaxPlatformWaypoints);
        if (waypoints.size() > count) {
            SUPERSONIC_LOG_WARN("ComponentCodec") << "A moving platform has " << waypoints.size() << " waypoints; keeping the first " << count << "." << std::endl;
        }
        platform.waypoints.reserve(count);
        for (size_t i = 0; i < count; ++i) platform.waypoints.push_back(readVec3(waypoints[i], glm::vec3(0.0f)));
        platform.speed = m["Speed"].AsFloat(2.0f);
        platform.pingPong = m["PingPong"].AsBool(true);
        platform.pauseTicks = asI32(m["PauseTicks"].AsNumber(0.0));
    }

    // A beam (HP9). A block missing a key reads as the component's own default.
    if (node.Has("Beam")) {
        const auto& b = node["Beam"];
        auto& beam = registry.emplace_or_replace<BeamComponent>(entity);
        const BeamComponent fresh{};
        beam.start = readVec3(b["Start"], fresh.start);
        beam.end = readVec3(b["End"], fresh.end);
        beam.width = b["Width"].AsFloat(fresh.width);
        beam.color = readVec4(b["Color"], fresh.color);
        beam.texturePath = readAssetRef(b, "TexturePath");
        const std::string blendWord = b["Blend"].AsString("Additive");
        beam.blend = blendWord == "Premultiplied" ? MaterialComponent::BlendMode::Premultiplied
                   : blendWord == "Alpha"         ? MaterialComponent::BlendMode::Alpha
                                                  : MaterialComponent::BlendMode::Additive;
        beam.unlit = b["Unlit"].AsBool(fresh.unlit);
        beam.trail = b["Trail"].AsFloat(fresh.trail);
    }
    if (node.Has("WeaponFeedback")) {
        const auto& w = node["WeaponFeedback"];
        auto& feedback = registry.emplace_or_replace<WeaponFeedbackComponent>(entity);
        feedback.impacts = w["Impacts"].AsBool(true);
        feedback.muzzlePrefab = readAssetRef(w, "MuzzlePrefab");
        feedback.surfaceTable = readAssetRef(w, "SurfaceTable");
        const WeaponFeedbackComponent fresh{};
        feedback.casingPrefab = readAssetRef(w, "CasingPrefab");
        feedback.casingOffset = readVec3(w["CasingOffset"], fresh.casingOffset);
        feedback.casingVelocity = readVec3(w["CasingVelocity"], fresh.casingVelocity);
    }
    if (node.Has("LightPulse")) {
        auto& pulse = registry.emplace_or_replace<LightPulseComponent>(entity);
        pulse.duration = node["LightPulse"]["Duration"].AsFloat(LightPulseComponent{}.duration);
    }

    // A decal (HP4). A block missing a key reads as the component's own default.
    if (node.Has("Decal")) {
        const auto& d = node["Decal"];
        auto& decal = registry.emplace_or_replace<DecalComponent>(entity);
        const DecalComponent fresh{};
        decal.materialPath = readAssetRef(d, "Material");
        decal.color = readVec4(d["Color"], fresh.color);
        decal.size = readVec2(d["Size"], fresh.size);
        decal.axisU = readVec3(d["AxisU"], fresh.axisU);
        decal.axisV = readVec3(d["AxisV"], fresh.axisV);
        decal.offset = d["Offset"].AsFloat(fresh.offset);
        decal.lifetimeTicks = asCount(d["LifetimeTicks"].AsNumber(fresh.lifetimeTicks));
        decal.fadeTicks = asCount(d["FadeTicks"].AsNumber(fresh.fadeTicks));
        // A count past what a double holds exactly is no count: read as unborn or authored.
        const double born = d["Born"].AsNumber(-1.0);
        // Below -1 is an age carried over a clock that started again (core/Decals.hpp).
        const double most = static_cast<double>(EntityIds::kMax);
        decal.born = born >= -most && born <= most ? static_cast<std::int64_t>(born) : -1;
        const double placed = d["Placed"].AsNumber(0.0);
        decal.placed = placed >= 0.0 && placed <= static_cast<double>(EntityIds::kMax) ? static_cast<std::uint64_t>(placed) : 0;
        const std::string blendWord = d["Blend"].AsString("Alpha");
        decal.blend = blendWord == "Additive"        ? MaterialComponent::BlendMode::Additive
                    : blendWord == "Premultiplied"   ? MaterialComponent::BlendMode::Premultiplied
                                                     : MaterialComponent::BlendMode::Alpha;
        decal.unlit = d["Unlit"].AsBool(fresh.unlit);
        decal.mirrored = d["Mirrored"].AsBool(fresh.mirrored);
    }

    // A projectile (HP1). A count below zero is zero and one past a uint32 is the most it holds (asCount); the mask is read as bits, as a collider's is.
    if (node.Has("Projectile")) {
        const auto& p = node["Projectile"];
        auto& projectile = registry.emplace_or_replace<ProjectileComponent>(entity);
        const ProjectileComponent fresh{};
        const auto count = [](const Json::Value& value, uint32_t fallback) { return asCount(value.AsNumber(static_cast<double>(fallback))); };
        projectile.velocity = readVec3(p["Velocity"], fresh.velocity);
        projectile.gravityScale = p["GravityScale"].AsFloat(fresh.gravityScale);
        projectile.drag = p["Drag"].AsFloat(fresh.drag);
        projectile.radius = p["Radius"].AsFloat(fresh.radius);
        projectile.lifetimeTicks = count(p["LifetimeTicks"], fresh.lifetimeTicks);
        projectile.layerMask = asU32(p["LayerMask"].AsNumber(fresh.layerMask));
        if (p["Owner"].IsNumber()) projectile.owner.id = asId(p["Owner"].AsNumber(0.0));
        projectile.pierceCount = count(p["PierceCount"], fresh.pierceCount);
        projectile.bounceCount = count(p["BounceCount"], fresh.bounceCount);
        projectile.restitution = p["Restitution"].AsFloat(fresh.restitution);
        projectile.hitTriggers = p["HitTriggers"].AsBool(fresh.hitTriggers);
        projectile.pushMass = p["PushMass"].AsFloat(fresh.pushMass);
        projectile.hitHitboxes = p["HitHitboxes"].AsBool(fresh.hitHitboxes);
    }

    // Hit zones (HP7). A list a file can make as long as it likes, and every ray walks it: bounded. An unknown shape word is a capsule.
    if (node.Has("HitboxSet")) {
        auto& set = registry.emplace_or_replace<HitboxSetComponent>(entity);
        const auto& list = node["HitboxSet"]["Hitboxes"].AsArray();
        const size_t count = std::min(list.size(), kMaxHitboxes);
        if (list.size() > count) {
            SUPERSONIC_LOG_WARN("ComponentCodec") << "A hitbox set has " << list.size() << " zones; keeping the first " << count << "." << std::endl;
        }
        set.hitboxes.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            const auto& b = list[i];
            Hitbox box;
            box.joint = b["Joint"].AsString("");
            const std::string shape = b["Shape"].AsString("Capsule");
            box.shape = shape == "Sphere" ? HitboxShape::Sphere : (shape == "Box" ? HitboxShape::Box : HitboxShape::Capsule);
            box.offset = readVec3(b["Offset"], box.offset);
            box.rotation = readVec3(b["Rotation"], box.rotation);
            box.radius = b["Radius"].AsFloat(box.radius);
            box.height = b["Height"].AsFloat(box.height);
            box.halfExtent = readVec3(b["HalfExtent"], box.halfExtent);
            box.group = asCount(b["Group"].AsNumber(box.group));
            box.damage = b["Damage"].AsFloat(box.damage);
            box.layer = asU32(b["Layer"].AsNumber(box.layer));
            set.hitboxes.push_back(std::move(box));
        }
    }

    // First-person aim and recoil (HP10). A missing key keeps the component's own default.
    if (node.Has("PlayerAim")) {
        const auto& a = node["PlayerAim"];
        auto& aim = registry.emplace_or_replace<PlayerAimComponent>(entity);
        const PlayerAimComponent fresh{};
        aim.yaw = a["Yaw"].AsFloat(fresh.yaw);
        aim.pitch = a["Pitch"].AsFloat(fresh.pitch);
        aim.mouseSensitivity = a["Sensitivity"].AsFloat(fresh.mouseSensitivity);
        aim.stickRate = a["StickRate"].AsFloat(fresh.stickRate);
        aim.pitchLimit = a["PitchLimit"].AsFloat(fresh.pitchLimit);
        aim.invertPitch = a["InvertPitch"].AsBool(fresh.invertPitch);
        aim.readsInput = a["ReadsInput"].AsBool(fresh.readsInput);
        aim.driveCamera = a["DriveCamera"].AsBool(fresh.driveCamera);
    }
    if (node.Has("Recoil")) {
        const auto& r = node["Recoil"];
        auto& recoil = registry.emplace_or_replace<RecoilComponent>(entity);
        const RecoilComponent fresh{};
        recoil.recovery = r["Recovery"].AsFloat(fresh.recovery);
        recoil.resetTicks = asCount(r["ResetTicks"].AsNumber(static_cast<double>(fresh.resetTicks)));
        for (const Json::Value& kick : r["Pattern"].AsArray()) recoil.pattern.push_back(readVec2(kick, glm::vec2(0.0f)));
    }

    if (node.Has("ViewSway")) {
        const auto& v = node["ViewSway"];
        auto& sway = registry.emplace_or_replace<ViewSwayComponent>(entity);
        const ViewSwayComponent fresh{};
        sway.lookLag = v["LookLag"].AsFloat(fresh.lookLag);
        sway.moveLag = v["MoveLag"].AsFloat(fresh.moveLag);
        sway.maxAngle = v["MaxAngle"].AsFloat(fresh.maxAngle);
        sway.maxOffset = v["MaxOffset"].AsFloat(fresh.maxOffset);
        sway.recovery = v["Recovery"].AsFloat(fresh.recovery);
    }

    if (node.Has("CameraFeel")) {
        const auto& f = node["CameraFeel"];
        auto& feel = registry.emplace_or_replace<CameraFeelComponent>(entity);
        const CameraFeelComponent fresh{};
        feel.shakeMaxAngle = f["ShakeMaxAngle"].AsFloat(fresh.shakeMaxAngle);
        feel.shakeFrequency = f["ShakeFrequency"].AsFloat(fresh.shakeFrequency);
        feel.shakeSeed = asU32(f["ShakeSeed"].AsNumber(static_cast<double>(fresh.shakeSeed)));
        feel.traumaDecay = f["TraumaDecay"].AsFloat(fresh.traumaDecay);
        feel.fovRecovery = f["FovRecovery"].AsFloat(fresh.fovRecovery);
        feel.bobHeight = f["BobHeight"].AsFloat(fresh.bobHeight);
        feel.bobWidth = f["BobWidth"].AsFloat(fresh.bobWidth);
        feel.bobStride = f["BobStride"].AsFloat(fresh.bobStride);
        feel.bobFade = f["BobFade"].AsFloat(fresh.bobFade);
    }

    CameraRigCodec::Read(registry, entity, node);   // the 2D camera rig (S16): `CameraFollow` and `Parallax`
    CameraRig3DCodec::Read(registry, entity, node);   // the 3D camera rig (HU18): `CameraRig3D`
    SplineCodec::Read(registry, entity, node);      // curves and path followers (HU8): `Spline` and `PathFollower`

    // A movement agent (HS5). A missing field is its default; a size class past the largest is the largest.
    if (node.Has("Owner")) {
        const auto& o = node["Owner"];
        auto& owner = registry.emplace_or_replace<OwnerComponent>(entity);
        owner.player = static_cast<PlayerId>(std::min<uint32_t>(asCount(o["Player"].AsNumber(0.0)), std::numeric_limits<PlayerId>::max()));
        owner.team = static_cast<TeamId>(std::min<uint32_t>(asCount(o["Team"].AsNumber(0.0)), std::numeric_limits<TeamId>::max()));
    }

    // A point of an order (core/Commands.hpp): whole 1/64 units, held inside the command limit.
    const auto orderPoint = [](const Json::Value& x, const Json::Value& y, const Json::Value& z) {
        const auto axis = [](const Json::Value& v) { return std::clamp(asI32(v.AsNumber(0.0)), -kCommandPointLimit, kCommandPointLimit); };
        return glm::ivec3(axis(x), axis(y), axis(z));
    };
    if (node.Has("OrderQueue")) {
        const auto& q = node["OrderQueue"];
        auto& queue = registry.emplace_or_replace<OrderQueueComponent>(entity);
        for (const Json::Value& entry : q["Orders"].AsArray()) {
            if (queue.count >= OrderQueueComponent::kCapacity) break;
            OrderKind kind{};
            const auto& fields = entry.AsArray();
            if (fields.size() != 4 || !fields[0].IsString() || !OrderKindFromName(fields[0].AsString(), kind)) continue;
            queue.orders[queue.count++] = {kind, orderPoint(fields[1], fields[2], fields[3])};
        }
        const auto& patrol = q["Patrol"].AsArray();
        if (patrol.size() == 3) {
            queue.patrolFrom = orderPoint(patrol[0], patrol[1], patrol[2]);
            queue.patrolStarted = true;
        }
        queue.returning = q["Returning"].AsBool(false);
    }

    if (node.Has("NavAgent")) {
        const auto& a = node["NavAgent"];
        auto& agent = registry.emplace_or_replace<NavAgentComponent>(entity);
        const NavAgentComponent fresh{};
        agent.radius = a["Radius"].AsFloat(fresh.radius);
        agent.maxSpeed = a["MaxSpeed"].AsFloat(fresh.maxSpeed);
        agent.maxAcceleration = a["MaxAcceleration"].AsFloat(fresh.maxAcceleration);
        agent.maxTurnRate = a["MaxTurnRate"].AsFloat(fresh.maxTurnRate);
        agent.arriveRadius = a["ArriveRadius"].AsFloat(fresh.arriveRadius);
        agent.stuckSeconds = a["StuckSeconds"].AsFloat(fresh.stuckSeconds);
        agent.sizeClass = std::min(asCount(a["SizeClass"].AsNumber(0.0)), kNavAgentMaxSizeClass);
        agent.faceHeading = a["FaceHeading"].AsBool(fresh.faceHeading);
        agent.followGround = a["FollowGround"].AsBool(fresh.followGround);
        agent.groupArrival = a["GroupArrival"].AsBool(fresh.groupArrival);
    }

    if (node.Has("Vision")) {
        const auto& v = node["Vision"];
        auto& vision = registry.emplace_or_replace<VisionComponent>(entity);
        const VisionComponent fresh{};
        vision.team = asCount(v["Team"].AsNumber(fresh.team));
        vision.sightRange = v["Range"].AsFloat(fresh.sightRange);
        vision.eyeHeight = v["EyeHeight"].AsFloat(fresh.eyeHeight);
    }
    if (node.Has("VisionBlocker")) {
        const auto& v = node["VisionBlocker"];
        auto& blocker = registry.emplace_or_replace<VisionBlockerComponent>(entity);
        const VisionBlockerComponent fresh{};
        blocker.halfExtent = readVec2(v["HalfExtent"], fresh.halfExtent);
        blocker.height = v["Height"].AsFloat(fresh.height);
    }

    if (node.Has("Animator")) {
        const auto& a = node["Animator"];
        auto& animator = registry.emplace_or_replace<AnimatorComponent>(entity);
        animator.clipName = a["Clip"].AsString("");
        animator.time = a["Time"].AsFloat(0.0f);
        animator.speed = a["Speed"].AsFloat(1.0f);
        animator.loop = a["Loop"].AsBool(true);
        animator.blendDuration = a["BlendDuration"].AsFloat(0.25f);
        animator.startPhase = a["StartPhase"].AsFloat(0.0f);
        animator.keepPhase = a["KeepPhase"].AsBool(false);
        animator.simulated = a["Simulated"].AsBool(false);
        animator.playing = a["Playing"].AsBool(true);
    }

    if (node.Has("AnimationGraph")) {
        const auto& g = node["AnimationGraph"];
        auto& driven = registry.emplace_or_replace<AnimationGraphComponent>(entity);
        driven.graphPath = readAssetRef(g, "Asset");
        if (g["Parameters"].IsObject()) {
            for (const auto& [name, value] : g["Parameters"].AsObject()) {
                // A Bool is written true or false, as a .animgraph writes a Bool's default, or as 1 or 0.
                if (value.IsBool()) AnimationGraphSystem::SetParameter(driven, name, value.AsBool() ? 1.0 : 0.0);
                else if (value.IsNumber()) AnimationGraphSystem::SetParameter(driven, name, value.AsNumber(0.0));
                else SUPERSONIC_LOG_WARN("ComponentCodec") << "The animation graph parameter \"" << name
                                                           << "\" is neither a number nor true or false; the graph's default holds." << std::endl;
            }
        }
    }

    if (node["HasRenderable"].AsBool(false)) {
        auto& renderable = registry.emplace_or_replace<RenderableComponent>(entity);
        if (node.Has("Renderable")) {
            renderable.isVisible = node["Renderable"]["Visible"].AsBool(true);
            renderable.castsShadow = node["Renderable"]["CastsShadow"].AsBool(true);
            // Zero is "no opinion", which is what every scene written before
            // draw order existed holds - and what makes the sort a no-op for them.
            renderable.sortKey = asI32(
                node["Renderable"]["SortKey"].AsFloat(0.0f));

            // S15. Absent is the default, which is every scene written before these existed: layer 0, no y-sort. The layer is read as a NUMBER
            // and converted by asI32, like every integer of this file: through a float it would round a layer past 2^24, and a layer
            // past an int saturates instead of being undefined. The offset is a number a comparison can use, or it is zero: a non-finite
            // one would put NaN into the sort, which ranks it last and so hides a typo as a draw that is always in front.
            renderable.sortLayer = asI32(node["Renderable"]["SortLayer"].AsNumber(0.0));
            renderable.ySort = node["Renderable"]["YSort"].AsBool(false);
            const float offset = node["Renderable"]["YSortOffset"].AsFloat(0.0f);
            renderable.ySortOffset = std::isfinite(offset) ? offset : 0.0f;
            // HP2: a bit set, so asU32 (a negative number is the pattern of its bits, as for a collision mask).
            renderable.renderLayers = asU32(node["Renderable"]["RenderLayers"].AsNumber(kDefaultRenderLayer));
        }
    }
}


bool RegisterComponent(std::string key, ComponentWriter writer, ComponentReader reader) {
    // A component with no name, no writer or no reader is a registration that
    // would fail later and further away - at save time, or worse at load time
    // against a file that has already been written.
    if (key.empty() || !writer || !reader) return false;

    for (const auto& existing : registeredComponents()) {
        if (existing.key == key) return false;
    }

    registeredComponents().push_back(RegisteredComponent{std::move(key), std::move(writer),
                                                         std::move(reader)});
    return true;
}

void ClearRegisteredComponents() { registeredComponents().clear(); }

std::size_t RegisteredComponentCount() { return registeredComponents().size(); }

bool IsRegisteredComponent(const std::string& key) {
    for (const auto& existing : registeredComponents()) {
        if (existing.key == key) return true;
    }
    return false;
}

} // namespace ComponentCodec

} // namespace Supersonic
