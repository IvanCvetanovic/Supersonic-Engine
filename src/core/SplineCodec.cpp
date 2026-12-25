#include "core/SplineCodec.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>

#include "core/EntityIds.hpp"
#include "core/FiniteNumbers.hpp"
#include "core/JsonInts.hpp"
#include "core/Log.hpp"
#include "core/SplineComponents.hpp"

namespace Supersonic {

namespace SplineCodec {

namespace {

// Words, not numbers: a scene is read by people, and a number would mean something else the day an enumerator moved.
constexpr const char* kTypeWords[] = {"polyline", "catmullrom", "bezier", "hermite"};
constexpr const char* kModeWords[] = {"once", "loop", "pingpong"};
constexpr const char* kFacingWords[] = {"none", "yaw", "angle2d"};

template <class Enum, size_t N>
Enum readWord(const Json::Value& value, const char* const (&words)[N], Enum fallback) {
    if (!value.IsString()) return fallback;
    const std::string word = value.AsString();
    for (size_t i = 0; i < N; ++i) {
        if (word == words[i]) return static_cast<Enum>(i);
    }
    return fallback;
}

// A finite float, or the fallback; what a double cannot hold as a float is not cast (the cast is undefined).
float finiteOr(const Json::Value& value, float fallback) {
    if (!value.IsNumber()) return fallback;
    const double number = value.AsNumber();
    if (!(std::fabs(number) <= static_cast<double>(FLT_MAX))) return fallback;
    return static_cast<float>(number);
}

// A value written as another one is reported (FiniteNumbers.hpp): a checkpoint is refused over it.
float safe(float value, float fallback, const char* field) {
    if (std::isfinite(value)) return value;
    NoteSubstitution(field);
    return fallback;
}

void writePoints(std::ostream& out, const std::vector<glm::vec3>& points, const char* field) {
    out << "[";
    for (size_t i = 0; i < points.size(); ++i) {
        const glm::vec3& p = points[i];
        out << (i == 0 ? "" : ", ") << "[" << safe(p.x, 0.0f, field) << ", " << safe(p.y, 0.0f, field) << ", " << safe(p.z, 0.0f, field) << "]";
    }
    out << "]";
}

std::vector<glm::vec3> readPoints(const Json::Value& value, const char* what) {
    const auto& list = value.AsArray();
    const size_t count = std::min(list.size(), kMaxSplinePoints);
    if (list.size() > count) {
        SUPERSONIC_LOG_WARN("ComponentCodec") << what << " has " << list.size() << " points; keeping the first " << count << "." << std::endl;
    }
    std::vector<glm::vec3> out;
    out.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const auto& three = list[i].AsArray();
        glm::vec3 point(0.0f);
        if (three.size() == 3) point = glm::vec3(finiteOr(three[0], 0.0f), finiteOr(three[1], 0.0f), finiteOr(three[2], 0.0f));
        out.push_back(point);
    }
    return out;
}

} // namespace

void Write(const entt::registry& registry, entt::entity entity, std::ostream& out, const std::string& indent) {
    if (const auto* spline = registry.try_get<SplineComponent>(entity)) {
        out << indent << "\"Spline\": {\n";
        out << indent << "  \"Type\": \"" << kTypeWords[static_cast<size_t>(spline->type) % 4] << "\",\n";
        out << indent << "  \"Closed\": " << (spline->closed ? "true" : "false") << ",\n";
        out << indent << "  \"Points\": ";
        writePoints(out, spline->points, "Spline Points");
        out << "\n" << indent << "},\n";
    }

    if (const auto* follower = registry.try_get<PathFollowerComponent>(entity)) {
        const PathFollowerComponent fresh{};
        out << indent << "\"PathFollower\": {\n";
        if (follower->spline.id != EntityIds::kNone) out << indent << "  \"Spline\": " << follower->spline.id << ",\n";
        out << indent << "  \"Speed\": " << safe(follower->speed, fresh.speed, "PathFollower Speed") << ",\n";
        out << indent << "  \"Mode\": \"" << kModeWords[static_cast<size_t>(follower->mode) % 3] << "\",\n";
        out << indent << "  \"Facing\": \"" << kFacingWords[static_cast<size_t>(follower->facing) % 3] << "\"";
        const float distance = safe(follower->distance, 0.0f, "PathFollower Distance");
        if (distance != 0.0f) out << ",\n" << indent << "  \"Distance\": " << distance;
        if (follower->backwards) out << ",\n" << indent << "  \"Backwards\": true";
        if (follower->finished) out << ",\n" << indent << "  \"Finished\": true";
        if (!follower->route.empty()) {
            out << ",\n" << indent << "  \"Route\": ";
            writePoints(out, follower->route, "PathFollower Route");
        }
        out << "\n" << indent << "},\n";
    }
}

void Read(entt::registry& registry, entt::entity entity, const Json::Value& node) {
    if (node.Has("Spline")) {
        const auto& s = node["Spline"];
        auto& spline = registry.emplace_or_replace<SplineComponent>(entity);
        const SplineComponent fresh{};
        spline.type = readWord(s["Type"], kTypeWords, fresh.type);
        spline.closed = s["Closed"].AsBool(fresh.closed);
        spline.points = readPoints(s["Points"], "A spline");
    }

    if (node.Has("PathFollower")) {
        const auto& f = node["PathFollower"];
        auto& follower = registry.emplace_or_replace<PathFollowerComponent>(entity);
        const PathFollowerComponent fresh{};
        if (f["Spline"].IsNumber()) follower.spline.id = asId(f["Spline"].AsNumber(0.0));
        follower.speed = finiteOr(f["Speed"], fresh.speed);
        follower.mode = readWord(f["Mode"], kModeWords, fresh.mode);
        follower.facing = readWord(f["Facing"], kFacingWords, fresh.facing);
        const float distance = finiteOr(f["Distance"], 0.0f);
        follower.distance = distance >= 0.0f ? distance : 0.0f;
        follower.backwards = f["Backwards"].AsBool(false);
        follower.finished = f["Finished"].AsBool(false);
        follower.route = readPoints(f["Route"], "A path follower's route");
    }
}

} // namespace SplineCodec

} // namespace Supersonic
