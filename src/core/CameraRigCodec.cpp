#include "core/CameraRigCodec.hpp"

#include <cfloat>
#include <cmath>

#include "core/CameraFollow.hpp"
#include "core/FiniteNumbers.hpp"
#include "core/JsonInts.hpp"

namespace Supersonic {

namespace CameraRigCodec {

namespace {

using Model = CameraFollowComponent::Model;
using LookAheadSource = CameraFollowComponent::LookAhead;
using Fit = CameraFollowComponent::Fit;

// ---- Words --------------------------------------------------------------------------------------------------------------------
//
// A scene is read by people, and a number would mean something else the day an enumerator moved (as the audio enums' words, S10).

const char* modelWord(Model model) {
    switch (model) {
    case Model::Instant: return "instant";
    case Model::Lag: return "lag";
    case Model::Damped: break;
    }
    return "damped";
}

Model readModel(const Json::Value& value, Model fallback) {
    if (!value.IsString()) return fallback;
    const std::string word = value.AsString();
    if (word == "instant") return Model::Instant;
    if (word == "lag") return Model::Lag;
    if (word == "damped") return Model::Damped;
    return fallback;
}

const char* lookAheadWord(LookAheadSource source) {
    switch (source) {
    case LookAheadSource::Velocity: return "velocity";
    case LookAheadSource::Facing: return "facing";
    case LookAheadSource::None: break;
    }
    return "none";
}

LookAheadSource readLookAhead(const Json::Value& value, LookAheadSource fallback) {
    if (!value.IsString()) return fallback;
    const std::string word = value.AsString();
    if (word == "none") return LookAheadSource::None;
    if (word == "velocity") return LookAheadSource::Velocity;
    if (word == "facing") return LookAheadSource::Facing;
    return fallback;
}

const char* fitWord(Fit fit) {
    switch (fit) {
    case Fit::Integer: return "integer";
    case Fit::Contain: return "contain";
    case Fit::None: break;
    }
    return "none";
}

Fit readFit(const Json::Value& value, Fit fallback) {
    if (!value.IsString()) return fallback;
    const std::string word = value.AsString();
    if (word == "none") return Fit::None;
    if (word == "integer") return Fit::Integer;
    if (word == "contain") return Fit::Contain;
    return fallback;
}

// ---- Reading a number a file may have spoiled -------------------------------------------------------------------------------------
//
// The reader's own cast of a double to a float is undefined for a double a float cannot hold (1e300), so the range is looked at
// first; what is read is a finite float or the fallback.

float finiteOr(const Json::Value& value, float fallback) {
    if (!value.IsNumber()) return fallback;
    const double number = value.AsNumber();
    if (!(std::fabs(number) <= static_cast<double>(FLT_MAX))) return fallback;   // false for NaN as well
    return static_cast<float>(number);
}

float nonNegativeOr(const Json::Value& value, float fallback) {
    const float number = finiteOr(value, fallback);
    return number >= 0.0f ? number : fallback;
}

float positiveOr(const Json::Value& value, float fallback) {
    const float number = finiteOr(value, fallback);
    return number > 0.0f ? number : fallback;
}

// A pair is a pair or it is the fallback whole (a list of three numbers is somebody's other file); each axis then has its own rule.
template <class Axis>
glm::vec2 vec2Or(const Json::Value& value, const glm::vec2& fallback, Axis&& axis) {
    const auto& pair = value.AsArray();
    if (pair.size() != 2) return fallback;
    return glm::vec2(axis(pair[0], fallback.x), axis(pair[1], fallback.y));
}

// ---- Writing ------------------------------------------------------------------------------------------------------------------
//
// ComponentCodec::Write has put a stream on every number it writes that cannot name a non-finite one; these are written straight
// to the stream like the rest of it, but also correct when this is called on its own: a value the reader would refuse is written
// as the default of its field, which is what the reader would have made of it. So a write and a read give back the same
// component, whatever a script or a line of code left in the live one (the review of S16: a frequency or a pixels-per-unit of 0, and
// a time below zero, were written as they stood and read back as the default, so Stop, undo and a save did not give back what Play
// had). Each rule is the reader's own (finiteOr, nonNegativeOr, positiveOr above), field for field.

// A value written as another one is reported (FiniteNumbers.hpp, SubstitutionWatch): a checkpoint is refused over it.
float written(float value, float kept) {
    if (!(kept == value)) NoteSubstitution("a camera rig or parallax value");
    return kept;
}

float safe(float value, float fallback) { return written(value, std::isfinite(value) ? value : fallback); }
float nonNegative(float value, float fallback) { return written(value, (std::isfinite(value) && value >= 0.0f) ? value : fallback); }
float positive(float value, float fallback) { return written(value, (std::isfinite(value) && value > 0.0f) ? value : fallback); }

template <class Axis>
void writeVec2(std::ostream& out, const glm::vec2& value, const glm::vec2& fallback, Axis&& axis) {
    out << "[" << axis(value.x, fallback.x) << ", " << axis(value.y, fallback.y) << "]";
}

const char* flag(bool value) { return value ? "true" : "false"; }

} // namespace

void Write(const entt::registry& registry, entt::entity entity, std::ostream& out, const std::string& indent) {
    const std::string member = indent + "  ";

    if (const auto* rig = registry.try_get<CameraFollowComponent>(entity)) {
        const CameraFollowComponent d;   // the defaults a value that is not finite is written as
        out << indent << "\"CameraFollow\": {\n";
        // The id of a target is an integer and never a float, and it is written only when there is one.
        if (rig->target.id != EntityIds::kNone) out << member << "\"Target\": " << rig->target.id << ",\n";
        out << member << "\"Offset\": "; writeVec2(out, rig->offset, d.offset, safe); out << ",\n";
        out << member << "\"Model\": \"" << modelWord(rig->model) << "\",\n";
        out << member << "\"SmoothTime\": " << nonNegative(rig->smoothTime, d.smoothTime) << ",\n";
        out << member << "\"DeadZone\": "; writeVec2(out, rig->deadZone, d.deadZone, nonNegative); out << ",\n";
        out << member << "\"LookAhead\": \"" << lookAheadWord(rig->lookAheadSource) << "\",\n";
        out << member << "\"LookAheadDistance\": " << nonNegative(rig->lookAheadDistance, d.lookAheadDistance) << ",\n";
        out << member << "\"LookAheadTime\": " << nonNegative(rig->lookAheadTime, d.lookAheadTime) << ",\n";
        out << member << "\"LookAheadHalfLife\": " << nonNegative(rig->lookAheadHalfLife, d.lookAheadHalfLife) << ",\n";
        out << member << "\"ZoomTarget\": " << nonNegative(rig->zoomTarget, d.zoomTarget) << ",\n";
        out << member << "\"ZoomSmoothTime\": " << nonNegative(rig->zoomSmoothTime, d.zoomSmoothTime) << ",\n";
        out << member << "\"MinOrthoHeight\": " << nonNegative(rig->minOrthoHeight, d.minOrthoHeight) << ",\n";
        out << member << "\"MaxOrthoHeight\": " << nonNegative(rig->maxOrthoHeight, d.maxOrthoHeight) << ",\n";
        out << member << "\"UseBounds\": " << flag(rig->useBounds) << ",\n";
        out << member << "\"BoundsMin\": "; writeVec2(out, rig->boundsMin, d.boundsMin, safe); out << ",\n";
        out << member << "\"BoundsMax\": "; writeVec2(out, rig->boundsMax, d.boundsMax, safe); out << ",\n";
        out << member << "\"ShakeMaxOffset\": " << nonNegative(rig->shakeMaxOffset, d.shakeMaxOffset) << ",\n";
        out << member << "\"TraumaDecay\": " << nonNegative(rig->traumaDecay, d.traumaDecay) << ",\n";
        out << member << "\"ShakeFrequency\": " << positive(rig->shakeFrequency, d.shakeFrequency) << ",\n";
        out << member << "\"ShakeSeed\": " << rig->shakeSeed << ",\n";
        out << member << "\"ShakeAffectsPicking\": " << flag(rig->shakeAffectsPicking) << ",\n";
        out << member << "\"Fit\": \"" << fitWord(rig->fit) << "\",\n";
        out << member << "\"DesignSize\": "; writeVec2(out, rig->designSize, d.designSize, positive); out << ",\n";
        out << member << "\"PixelsPerUnit\": " << positive(rig->pixelsPerUnit, d.pixelsPerUnit) << ",\n";
        out << member << "\"PixelSnap\": " << flag(rig->pixelSnap) << "\n";
        out << indent << "},\n";
    }

    if (const auto* layer = registry.try_get<ParallaxComponent>(entity)) {
        const ParallaxComponent d;
        out << indent << "\"Parallax\": {\n";
        out << member << "\"Factor\": "; writeVec2(out, layer->factor, d.factor, safe); out << ",\n";
        out << member << "\"Anchor\": "; writeVec2(out, layer->anchor, d.anchor, safe); out << "\n";
        out << indent << "},\n";
    }
}

void Read(entt::registry& registry, entt::entity entity, const Json::Value& node) {
    if (node.Has("CameraFollow")) {
        const Json::Value& n = node["CameraFollow"];
        CameraFollowComponent rig;   // the defaults, and the runtime half cleared: a load starts the rig from nothing
        const CameraFollowComponent d;

        // The ids a file can spell are the integers 1 to 2^53 - 1; anything else is no target (core/JsonInts.hpp).
        rig.target.id = asId(n["Target"].AsNumber(0.0));
        rig.offset = vec2Or(n["Offset"], d.offset, finiteOr);
        rig.model = readModel(n["Model"], d.model);
        rig.smoothTime = nonNegativeOr(n["SmoothTime"], d.smoothTime);
        rig.deadZone = vec2Or(n["DeadZone"], d.deadZone, nonNegativeOr);
        rig.lookAheadSource = readLookAhead(n["LookAhead"], d.lookAheadSource);
        rig.lookAheadDistance = nonNegativeOr(n["LookAheadDistance"], d.lookAheadDistance);
        rig.lookAheadTime = nonNegativeOr(n["LookAheadTime"], d.lookAheadTime);
        rig.lookAheadHalfLife = nonNegativeOr(n["LookAheadHalfLife"], d.lookAheadHalfLife);
        rig.zoomTarget = nonNegativeOr(n["ZoomTarget"], d.zoomTarget);
        rig.zoomSmoothTime = nonNegativeOr(n["ZoomSmoothTime"], d.zoomSmoothTime);
        rig.minOrthoHeight = nonNegativeOr(n["MinOrthoHeight"], d.minOrthoHeight);
        rig.maxOrthoHeight = nonNegativeOr(n["MaxOrthoHeight"], d.maxOrthoHeight);
        rig.useBounds = n["UseBounds"].AsBool(d.useBounds);
        rig.boundsMin = vec2Or(n["BoundsMin"], d.boundsMin, finiteOr);
        rig.boundsMax = vec2Or(n["BoundsMax"], d.boundsMax, finiteOr);
        rig.shakeMaxOffset = nonNegativeOr(n["ShakeMaxOffset"], d.shakeMaxOffset);
        rig.traumaDecay = nonNegativeOr(n["TraumaDecay"], d.traumaDecay);
        rig.shakeFrequency = positiveOr(n["ShakeFrequency"], d.shakeFrequency);
        rig.shakeSeed = asU32(n["ShakeSeed"].AsNumber(static_cast<double>(d.shakeSeed)));
        rig.shakeAffectsPicking = n["ShakeAffectsPicking"].AsBool(d.shakeAffectsPicking);
        rig.fit = readFit(n["Fit"], d.fit);
        rig.designSize = vec2Or(n["DesignSize"], d.designSize, positiveOr);
        rig.pixelsPerUnit = positiveOr(n["PixelsPerUnit"], d.pixelsPerUnit);
        rig.pixelSnap = n["PixelSnap"].AsBool(d.pixelSnap);
        registry.emplace_or_replace<CameraFollowComponent>(entity, rig);
    }

    if (node.Has("Parallax")) {
        const Json::Value& n = node["Parallax"];
        const ParallaxComponent d;
        ParallaxComponent layer;
        layer.factor = vec2Or(n["Factor"], d.factor, finiteOr);
        layer.anchor = vec2Or(n["Anchor"], d.anchor, finiteOr);
        registry.emplace_or_replace<ParallaxComponent>(entity, layer);
    }
}

} // namespace CameraRigCodec

} // namespace Supersonic
