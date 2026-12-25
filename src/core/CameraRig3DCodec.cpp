#include "core/CameraRig3DCodec.hpp"

#include <cfloat>
#include <cmath>

#include "core/CameraRig3D.hpp"
#include "core/Easing.hpp"
#include "core/FiniteNumbers.hpp"
#include "core/JsonInts.hpp"

namespace Supersonic::CameraRig3DCodec {

namespace {

// ---- Words -----------------------------------------------------------------------------------------------------------------------
// A scene is read by people, and a number would mean something else the day an enumerator moved.

const char* modeWord(CameraRigMode mode) {
    switch (mode) {
    case CameraRigMode::Orbit: return "orbit";
    case CameraRigMode::Rts: return "rts";
    case CameraRigMode::FirstPerson: return "firstperson";
    case CameraRigMode::Rail: return "rail";
    case CameraRigMode::Follow: break;
    }
    return "follow";
}

CameraRigMode readMode(const Json::Value& value, CameraRigMode fallback) {
    if (!value.IsString()) return fallback;
    const std::string word = value.AsString();
    for (uint8_t i = 0; i < kCameraRigModes; ++i) {
        if (word == modeWord(static_cast<CameraRigMode>(i))) return static_cast<CameraRigMode>(i);
    }
    return fallback;
}

// ---- What each field means --------------------------------------------------------------------------------------------------------
// The writer and the reader use the same rule, so that a write and a read give back the same component whatever a script left in the live one.

enum class Rule { Finite, NonNegative, Positive, Fov };

bool meets(float value, Rule rule) {
    if (!std::isfinite(value)) return false;
    switch (rule) {
    case Rule::NonNegative: return value >= 0.0f;
    case Rule::Positive: return value > 0.0f;
    case Rule::Fov: return value >= 0.0f && value < 180.0f;
    case Rule::Finite: break;
    }
    return true;
}

float readFloat(const Json::Value& value, float fallback, Rule rule) {
    if (!value.IsNumber()) return fallback;
    const double number = value.AsNumber();
    if (!(std::fabs(number) <= static_cast<double>(FLT_MAX))) return fallback;   // false for NaN as well
    const float narrow = static_cast<float>(number);
    return meets(narrow, rule) ? narrow : fallback;
}

glm::vec2 readVec2(const Json::Value& value, const glm::vec2& fallback) {
    const auto& list = value.AsArray();
    if (list.size() != 2) return fallback;
    return glm::vec2(readFloat(list[0], fallback.x, Rule::Finite), readFloat(list[1], fallback.y, Rule::Finite));
}

glm::vec3 readVec3(const Json::Value& value, const glm::vec3& fallback) {
    const auto& list = value.AsArray();
    if (list.size() != 3) return fallback;
    return glm::vec3(readFloat(list[0], fallback.x, Rule::Finite), readFloat(list[1], fallback.y, Rule::Finite), readFloat(list[2], fallback.z, Rule::Finite));
}

uint32_t readCount(const Json::Value& value, uint32_t fallback, uint32_t most) {
    if (!value.IsNumber()) return fallback;
    const double number = value.AsNumber();
    if (!(number >= 0.0 && number <= static_cast<double>(most) && std::floor(number) == number)) return fallback;
    return static_cast<uint32_t>(number);
}

constexpr uint32_t kMostBlendTicks = 1000000;

// The block's fields, each written only when it is not the default.
struct Writer {
    std::ostream& out;
    std::string member;

    void key(const char* name) { out << ",\n" << member << "\"" << name << "\": "; }

    void number(const char* name, float value, float fallback, Rule rule) {
        float kept = value;
        if (!meets(value, rule)) {
            NoteSubstitution("a camera rig value");
            kept = fallback;
        }
        if (kept == fallback) return;
        key(name);
        out << kept;
    }
    template <class Vec>
    void vector(const char* name, const Vec& value, const Vec& fallback) {
        Vec kept = value;
        for (int i = 0; i < Vec::length(); ++i) {
            if (std::isfinite(kept[i])) continue;
            NoteSubstitution("a camera rig value");
            kept[i] = fallback[i];
        }
        if (kept == fallback) return;
        key(name);
        out << "[";
        for (int i = 0; i < Vec::length(); ++i) out << (i != 0 ? ", " : "") << kept[i];
        out << "]";
    }
    void flag(const char* name, bool value, bool fallback) {
        if (value == fallback) return;
        key(name);
        out << (value ? "true" : "false");
    }
    template <class Integer>
    void integer(const char* name, Integer value, Integer fallback) {
        if (value == fallback) return;
        key(name);
        out << value;
    }
    void reference(const char* name, const EntityRef& value) {
        if (value.id != EntityIds::kNone) {
            key(name);
            out << value.id;
        }
    }
};

} // namespace

void Write(const entt::registry& registry, entt::entity entity, std::ostream& out, const std::string& indent) {
    const auto* rig = registry.try_get<CameraRig3DComponent>(entity);
    if (rig == nullptr) return;
    const CameraRig3DComponent d;
    Writer w{out, indent + "  "};

    out << indent << "\"CameraRig3D\": {\n";
    out << w.member << "\"Mode\": \"" << modeWord(rig->mode) << "\"";
    w.integer("Priority", rig->priority, d.priority);
    w.reference("Camera", rig->camera);
    w.reference("Target", rig->target);
    w.integer("BlendTicks", rig->blendTicks <= kMostBlendTicks ? rig->blendTicks : d.blendTicks, d.blendTicks);
    w.integer("BlendEase", rig->blendEase < Easing::kCount ? rig->blendEase : d.blendEase, d.blendEase);
    w.vector("Offset", rig->offset, d.offset);
    w.vector("LookOffset", rig->lookOffset, d.lookOffset);
    w.flag("FollowYaw", rig->followYaw, d.followYaw);
    w.number("Damping", rig->damping, d.damping, Rule::NonNegative);
    w.number("Fov", rig->fov, d.fov, Rule::Fov);
    w.number("Yaw", rig->yaw, d.yaw, Rule::Finite);
    w.number("Pitch", rig->pitch, d.pitch, Rule::Finite);
    w.number("Distance", rig->distance, d.distance, Rule::Positive);
    w.number("MinDistance", rig->minDistance, d.minDistance, Rule::NonNegative);
    w.number("MaxDistance", rig->maxDistance, d.maxDistance, Rule::NonNegative);
    w.number("MinPitch", rig->minPitch, d.minPitch, Rule::Finite);
    w.number("MaxPitch", rig->maxPitch, d.maxPitch, Rule::Finite);
    w.flag("ReadsInput", rig->readsInput, d.readsInput);
    w.number("TurnSpeed", rig->turnSpeed, d.turnSpeed, Rule::Finite);
    w.number("MouseSensitivity", rig->mouseSensitivity, d.mouseSensitivity, Rule::Finite);
    w.number("ZoomStep", rig->zoomStep, d.zoomStep, Rule::Finite);
    w.number("PanSpeed", rig->panSpeed, d.panSpeed, Rule::Finite);
    w.flag("EdgePan", rig->edgePan, d.edgePan);
    w.number("EdgeMargin", rig->edgeMargin, d.edgeMargin, Rule::NonNegative);
    w.flag("UseBounds", rig->useBounds, d.useBounds);
    w.vector("BoundsMin", rig->boundsMin, d.boundsMin);
    w.vector("BoundsMax", rig->boundsMax, d.boundsMax);
    w.flag("ConfinePointer", rig->confinePointer, d.confinePointer);
    w.reference("Rail", rig->rail);
    w.number("RailSpeed", rig->railSpeed, d.railSpeed, Rule::Finite);
    w.flag("RailTracksTarget", rig->railTracksTarget, d.railTracksTarget);
    w.flag("Collision", rig->collision, d.collision);
    w.number("CollisionRadius", rig->collisionRadius, d.collisionRadius, Rule::Positive);
    w.number("RecoverTime", rig->recoverTime, d.recoverTime, Rule::NonNegative);
    w.integer("CollisionMask", rig->collisionMask, d.collisionMask);
    w.number("ShakeMaxOffset", rig->shakeMaxOffset, d.shakeMaxOffset, Rule::NonNegative);
    w.number("TraumaDecay", rig->traumaDecay, d.traumaDecay, Rule::NonNegative);
    w.number("ShakeFrequency", rig->shakeFrequency, d.shakeFrequency, Rule::Positive);
    w.integer("ShakeSeed", rig->shakeSeed, d.shakeSeed);
    w.flag("ShakeAffectsPicking", rig->shakeAffectsPicking, d.shakeAffectsPicking);
    out << "\n" << indent << "},\n";
}

void Read(entt::registry& registry, entt::entity entity, const Json::Value& node) {
    if (!node.Has("CameraRig3D")) return;
    const Json::Value& n = node["CameraRig3D"];
    const CameraRig3DComponent d;
    CameraRig3DComponent rig;   // the defaults, and the runtime half cleared: a load starts the rig from nothing

    rig.mode = readMode(n["Mode"], d.mode);
    rig.priority = n["Priority"].IsNumber() ? asI32(n["Priority"].AsNumber()) : d.priority;
    rig.camera.id = asId(n["Camera"].AsNumber(0.0));
    rig.target.id = asId(n["Target"].AsNumber(0.0));
    rig.blendTicks = readCount(n["BlendTicks"], d.blendTicks, kMostBlendTicks);
    rig.blendEase = readCount(n["BlendEase"], d.blendEase, Easing::kCount - 1);
    rig.offset = readVec3(n["Offset"], d.offset);
    rig.lookOffset = readVec3(n["LookOffset"], d.lookOffset);
    rig.followYaw = n["FollowYaw"].AsBool(d.followYaw);
    rig.damping = readFloat(n["Damping"], d.damping, Rule::NonNegative);
    rig.fov = readFloat(n["Fov"], d.fov, Rule::Fov);
    rig.yaw = readFloat(n["Yaw"], d.yaw, Rule::Finite);
    rig.pitch = readFloat(n["Pitch"], d.pitch, Rule::Finite);
    rig.distance = readFloat(n["Distance"], d.distance, Rule::Positive);
    rig.minDistance = readFloat(n["MinDistance"], d.minDistance, Rule::NonNegative);
    rig.maxDistance = readFloat(n["MaxDistance"], d.maxDistance, Rule::NonNegative);
    rig.minPitch = readFloat(n["MinPitch"], d.minPitch, Rule::Finite);
    rig.maxPitch = readFloat(n["MaxPitch"], d.maxPitch, Rule::Finite);
    rig.readsInput = n["ReadsInput"].AsBool(d.readsInput);
    rig.turnSpeed = readFloat(n["TurnSpeed"], d.turnSpeed, Rule::Finite);
    rig.mouseSensitivity = readFloat(n["MouseSensitivity"], d.mouseSensitivity, Rule::Finite);
    rig.zoomStep = readFloat(n["ZoomStep"], d.zoomStep, Rule::Finite);
    rig.panSpeed = readFloat(n["PanSpeed"], d.panSpeed, Rule::Finite);
    rig.edgePan = n["EdgePan"].AsBool(d.edgePan);
    rig.edgeMargin = readFloat(n["EdgeMargin"], d.edgeMargin, Rule::NonNegative);
    rig.useBounds = n["UseBounds"].AsBool(d.useBounds);
    rig.boundsMin = readVec2(n["BoundsMin"], d.boundsMin);
    rig.boundsMax = readVec2(n["BoundsMax"], d.boundsMax);
    rig.confinePointer = n["ConfinePointer"].AsBool(d.confinePointer);
    rig.rail.id = asId(n["Rail"].AsNumber(0.0));
    rig.railSpeed = readFloat(n["RailSpeed"], d.railSpeed, Rule::Finite);
    rig.railTracksTarget = n["RailTracksTarget"].AsBool(d.railTracksTarget);
    rig.collision = n["Collision"].AsBool(d.collision);
    rig.collisionRadius = readFloat(n["CollisionRadius"], d.collisionRadius, Rule::Positive);
    rig.recoverTime = readFloat(n["RecoverTime"], d.recoverTime, Rule::NonNegative);
    rig.collisionMask = n["CollisionMask"].IsNumber() ? asU32(n["CollisionMask"].AsNumber()) : d.collisionMask;
    rig.shakeMaxOffset = readFloat(n["ShakeMaxOffset"], d.shakeMaxOffset, Rule::NonNegative);
    rig.traumaDecay = readFloat(n["TraumaDecay"], d.traumaDecay, Rule::NonNegative);
    rig.shakeFrequency = readFloat(n["ShakeFrequency"], d.shakeFrequency, Rule::Positive);
    rig.shakeSeed = n["ShakeSeed"].IsNumber() ? asU32(n["ShakeSeed"].AsNumber()) : d.shakeSeed;
    rig.shakeAffectsPicking = n["ShakeAffectsPicking"].AsBool(d.shakeAffectsPicking);
    registry.emplace_or_replace<CameraRig3DComponent>(entity, rig);
}

} // namespace Supersonic::CameraRig3DCodec
