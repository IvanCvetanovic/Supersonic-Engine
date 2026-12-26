#include "core/Ragdoll.hpp"

#include "core/AnimationSystem.hpp"
#include "core/Json.hpp"
#include "core/Skeleton.hpp"

#include <algorithm>
#include <system_error>
#include <string_view>
#include <unordered_map>
#include <fstream>
#include <filesystem>
#include <cmath>
#include <cstdio>
#include <numeric>
#include <sstream>

namespace Supersonic {
namespace Ragdoll {
namespace {

constexpr float kPi = 3.14159265358979323846f;

// The shortest turn taking +Y onto the unit vector `to`, from sqrt alone; a half turn about X when `to` is -Y.
glm::quat fromUp(const glm::vec3& to) {
    const float w = 1.0f + to.y;
    if (!(w > 1.0e-6f)) return glm::quat(0.0f, 1.0f, 0.0f, 0.0f);
    const glm::vec3 v(to.z, 0.0f, -to.x);  // cross((0,1,0), to)
    const float length = std::sqrt(w * w + glm::dot(v, v));
    return glm::quat(w / length, v.x / length, v.y / length, v.z / length);
}

float volumeOf(const RagdollBone& bone) {
    if (bone.shape == RagdollShape::Box) return bone.size.x * bone.size.y * bone.size.z;
    const float straight = std::max(bone.height - 2.0f * bone.radius, 0.0f);
    return kPi * bone.radius * bone.radius * (straight + (4.0f / 3.0f) * bone.radius);
}

void number(std::ostringstream& out, float value) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.9g", static_cast<double>(value));
    // A locale with a comma for a point must not write one into a file.
    for (char* c = buffer; *c != '\0'; ++c) {
        if (*c == ',') *c = '.';
    }
    out << buffer;
}

void vec(std::ostringstream& out, const glm::vec3& v) {
    out << '[';
    number(out, v.x);
    out << ", ";
    number(out, v.y);
    out << ", ";
    number(out, v.z);
    out << ']';
}

} // namespace

// The first column's direction, the second made square to it, the third the cross of the two (so a mirrored matrix gives a proper
// rotation). A column of no length gives the identity.
glm::mat3 RotationOf(const glm::mat4& matrix) {
    const glm::vec3 c0(matrix[0]);
    const glm::vec3 c1(matrix[1]);
    const float n0 = glm::length(c0);
    if (!(n0 > 1.0e-12f)) return glm::mat3(1.0f);
    const glm::vec3 x = c0 / n0;
    const glm::vec3 y = c1 - x * glm::dot(x, c1);
    const float n1 = glm::length(y);
    if (!(n1 > 1.0e-12f)) return glm::mat3(1.0f);
    const glm::vec3 yn = y / n1;
    return glm::mat3(x, yn, glm::cross(x, yn));
}

std::vector<glm::mat4> RestMatrices(const Skeleton& skeleton) {
    std::vector<glm::mat4> globals(skeleton.joints.size(), glm::mat4(1.0f));
    for (std::size_t i = 0; i < skeleton.joints.size(); ++i) {
        const Joint& joint = skeleton.joints[i];
        JointPose pose;
        pose.translation = joint.restTranslation;
        pose.rotation = joint.restRotation;
        pose.scale = joint.restScale;
        const glm::mat4 parent = joint.parent >= 0 && static_cast<std::size_t>(joint.parent) < i ? globals[static_cast<std::size_t>(joint.parent)] : glm::mat4(1.0f);
        globals[i] = parent * joint.preTransform * AnimationSystem::LocalFromPose(pose);
    }
    return globals;
}

std::vector<std::string> JointKeys(const Skeleton& skeleton) {
    std::unordered_map<std::string_view, std::size_t> uses;
    for (const Joint& joint : skeleton.joints) ++uses[joint.name];
    std::vector<std::string> keys;
    keys.reserve(skeleton.joints.size());
    for (std::size_t i = 0; i < skeleton.joints.size(); ++i) {
        const std::string& name = skeleton.joints[i].name;
        keys.push_back(!name.empty() && uses[name] == 1 ? name : name + "#" + std::to_string(i));
    }
    return keys;
}

RagdollDefinition Generate(const Skeleton& skeleton, const RagdollGenerateOptions& options) {
    RagdollDefinition definition;
    const std::size_t count = skeleton.joints.size();
    if (count == 0 || options.maxBones == 0) return definition;

    const std::vector<glm::mat4> rest = RestMatrices(skeleton);
    std::vector<glm::vec3> at(count);
    std::vector<std::vector<std::size_t>> children(count);
    glm::vec3 low(rest[0][3]);
    glm::vec3 high(low);
    for (std::size_t i = 0; i < count; ++i) {
        at[i] = glm::vec3(rest[i][3]);
        low = glm::min(low, at[i]);
        high = glm::max(high, at[i]);
        const int parent = skeleton.joints[i].parent;
        if (parent >= 0 && static_cast<std::size_t>(parent) < i) children[static_cast<std::size_t>(parent)].push_back(i);
    }
    const glm::vec3 span = high - low;
    const float extent = std::max(span.x, std::max(span.y, span.z));
    if (!(extent > 0.0f)) return definition;
    const float shortest = options.minBoneFraction * extent;

    std::vector<float> reach(count, 0.0f);
    std::vector<std::size_t> chosen;
    for (std::size_t i = 0; i < count; ++i) {
        for (const std::size_t child : children[i]) reach[i] = std::max(reach[i], glm::length(at[child] - at[i]));
    }
    for (std::size_t i = 0; i < count; ++i) {
        // A motion root: a parentless joint whose one child branches and is nearer to its own children than to the root (a root on the floor under
        // the pelvis). It moves the character and is no bone of the body.
        if (skeleton.joints[i].parent < 0 && children[i].size() == 1) {
            const std::size_t only = children[i][0];
            if (children[only].size() >= 2 && reach[i] > reach[only]) continue;
        }
        if (reach[i] >= shortest && reach[i] > 0.0f) chosen.push_back(i);
    }
    if (chosen.empty()) return definition;

    const std::size_t cap = std::min(options.maxBones, kMaxRagdollBones);
    if (chosen.size() > cap) {
        // The topmost, then the longest (the lower joint on a tie).
        std::vector<std::size_t> rest_of(chosen.begin() + 1, chosen.end());
        std::stable_sort(rest_of.begin(), rest_of.end(), [&](std::size_t a, std::size_t b) { return reach[a] > reach[b]; });
        rest_of.resize(cap - 1);
        rest_of.push_back(chosen.front());
        std::sort(rest_of.begin(), rest_of.end());
        chosen = std::move(rest_of);
    }

    const std::vector<std::string> keys = JointKeys(skeleton);
    std::vector<int> boneOfJoint(count, -1);
    for (const std::size_t i : chosen) {
        RagdollBone bone;
        bone.joint = keys[i];
        // The nearest joint above with a body; a chosen joint with none above it hangs from the first.
        for (int up = skeleton.joints[i].parent; up >= 0; up = skeleton.joints[static_cast<std::size_t>(up)].parent) {
            if (boneOfJoint[static_cast<std::size_t>(up)] >= 0) {
                bone.parent = keys[static_cast<std::size_t>(up)];
                break;
            }
        }
        if (bone.parent.empty() && !definition.bones.empty()) bone.parent = definition.bones.front().joint;
        bone.swingDegrees = options.swingDegrees;
        bone.twistMinDegrees = -options.twistDegrees;
        bone.twistMaxDegrees = options.twistDegrees;

        const glm::mat3 toJoint = glm::transpose(RotationOf(rest[i]));
        if (children[i].size() == 1) {
            const glm::vec3 along = toJoint * (at[children[i][0]] - at[i]);
            const float length = glm::length(along);
            bone.shape = RagdollShape::Capsule;
            bone.radius = std::min(std::max(options.radiusFraction * length, 0.02f * extent), 0.45f * length);
            bone.height = std::max(length, 2.0f * bone.radius);
            bone.offset = along * 0.5f;
            bone.rotation = fromUp(along / length);
        } else {
            glm::vec3 from(0.0f);
            glm::vec3 to(0.0f);
            for (const std::size_t child : children[i]) {
                const glm::vec3 point = toJoint * (at[child] - at[i]);
                from = glm::min(from, point);
                to = glm::max(to, point);
            }
            bone.shape = RagdollShape::Box;
            bone.size = glm::max((to - from), glm::vec3(0.1f * extent));
            bone.offset = (from + to) * 0.5f;
        }
        boneOfJoint[i] = static_cast<int>(definition.bones.size());
        definition.bones.push_back(std::move(bone));
    }

    float total = 0.0f;
    for (const RagdollBone& bone : definition.bones) total += volumeOf(bone);
    if (total > 0.0f) {
        for (RagdollBone& bone : definition.bones) bone.mass = options.totalMass * (volumeOf(bone) / total);
    }
    return definition;
}

std::string ToJson(const RagdollDefinition& definition) {
    std::ostringstream out;
    out << "{\n  \"Version\": 1,\n  \"Bones\": [";
    for (std::size_t i = 0; i < definition.bones.size(); ++i) {
        const RagdollBone& bone = definition.bones[i];
        out << (i == 0 ? "\n" : ",\n") << "    { \"Joint\": \"" << Json::Escape(bone.joint) << "\", \"Parent\": \"" << Json::Escape(bone.parent) << "\", ";
        if (bone.shape == RagdollShape::Capsule) {
            out << "\"Shape\": \"Capsule\", \"Radius\": ";
            number(out, bone.radius);
            out << ", \"Height\": ";
            number(out, bone.height);
        } else {
            out << "\"Shape\": \"Box\", \"Size\": ";
            vec(out, bone.size);
        }
        out << ", \"Offset\": ";
        vec(out, bone.offset);
        out << ", \"Rotation\": [";
        number(out, bone.rotation.x);
        out << ", ";
        number(out, bone.rotation.y);
        out << ", ";
        number(out, bone.rotation.z);
        out << ", ";
        number(out, bone.rotation.w);
        out << "], \"Mass\": ";
        number(out, bone.mass);
        out << ", \"SwingDegrees\": ";
        number(out, bone.swingDegrees);
        out << ", \"TwistMinDegrees\": ";
        number(out, bone.twistMinDegrees);
        out << ", \"TwistMaxDegrees\": ";
        number(out, bone.twistMaxDegrees);
        out << " }";
    }
    out << "\n  ]\n}\n";
    return out.str();
}

bool SaveGenerated(const Skeleton& skeleton, const std::string& path, std::string& error) {
    std::error_code exists;
    if (std::filesystem::exists(path, exists)) {
        error = path + " exists already";
        return false;
    }
    const RagdollDefinition definition = Generate(skeleton);
    if (definition.bones.empty()) {
        error = "the rig has no bone long enough for a body";
        return false;
    }
    std::ofstream file(path, std::ios::binary);
    file << ToJson(definition);
    if (!file) {
        error = path + " cannot be written";
        return false;
    }
    return true;
}

bool Parse(const std::string& text, RagdollDefinition& out, std::string& error) {
    Json::Value root;
    Json::Parser parser(text, true);
    if (!parser.Parse(root)) {
        error = "line " + std::to_string(Json::LineOfOffset(text, parser.ErrorOffset())) + ": " + parser.ErrorWhy();
        return false;
    }
    if (!root.IsObject() || root["Version"].AsNumber(0.0) != 1.0) {
        error = "\"Version\" must be 1";
        return false;
    }
    const Json::Array& bones = root["Bones"].AsArray();
    if (bones.empty() || bones.size() > kMaxRagdollBones) {
        error = "\"Bones\" must hold 1 to " + std::to_string(kMaxRagdollBones) + " bones";
        return false;
    }

    RagdollDefinition definition;
    for (std::size_t i = 0; i < bones.size(); ++i) {
        const Json::Value& node = bones[i];
        const std::string where = "bone " + std::to_string(i + 1) + ": ";
        RagdollBone bone;
        bone.joint = node["Joint"].AsString();
        bone.parent = node["Parent"].AsString();
        if (bone.joint.empty()) {
            error = where + "\"Joint\" is missing";
            return false;
        }
        bool parentSeen = bone.parent.empty() && i == 0;
        for (const RagdollBone& earlier : definition.bones) {
            if (earlier.joint == bone.joint) {
                error = where + "joint '" + bone.joint + "' is named twice";
                return false;
            }
            if (earlier.joint == bone.parent) parentSeen = true;
        }
        if (!parentSeen) {
            error = where + "\"Parent\" must name an earlier bone (only the first has none)";
            return false;
        }
        const std::string shape = node["Shape"].AsString("Capsule");
        if (shape != "Capsule" && shape != "Box") {
            error = where + "\"Shape\" must be Capsule or Box";
            return false;
        }
        bone.shape = shape == "Box" ? RagdollShape::Box : RagdollShape::Capsule;
        const auto positive = [](float value) { return std::isfinite(value) && value > 0.0f; };
        const auto readVec = [](const Json::Value& value, const glm::vec3& fallback) {
            const Json::Array& a = value.AsArray();
            return a.size() == 3 ? glm::vec3(a[0].AsFloat(), a[1].AsFloat(), a[2].AsFloat()) : fallback;
        };
        if (bone.shape == RagdollShape::Capsule) {
            bone.radius = node["Radius"].AsFloat(0.0f);
            bone.height = node["Height"].AsFloat(0.0f);
            if (!positive(bone.radius)) {
                error = where + "\"Radius\" must be above 0";
                return false;
            }
            if (!positive(bone.height)) {
                error = where + "\"Height\" must be above 0";
                return false;
            }
        } else {
            bone.size = readVec(node["Size"], glm::vec3(0.0f));
            if (!positive(bone.size.x) || !positive(bone.size.y) || !positive(bone.size.z)) {
                error = where + "\"Size\" must be three numbers above 0";
                return false;
            }
        }
        bone.offset = readVec(node["Offset"], glm::vec3(0.0f));
        const Json::Array& rotation = node["Rotation"].AsArray();
        if (rotation.size() == 4) {
            const glm::quat q(rotation[3].AsFloat(), rotation[0].AsFloat(), rotation[1].AsFloat(), rotation[2].AsFloat());
            const float length = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
            // A quaternion already unit is kept bit for bit, so that a file written by ToJson reads back as it was.
            if (std::fabs(length - 1.0f) <= 1.0e-5f) bone.rotation = q;
            else if (length > 1.0e-6f) bone.rotation = glm::quat(q.w / length, q.x / length, q.y / length, q.z / length);
        }
        bone.mass = node["Mass"].AsFloat(0.0f);
        if (!positive(bone.mass)) {
            error = where + "\"Mass\" must be above 0";
            return false;
        }
        bone.swingDegrees = node["SwingDegrees"].AsFloat(RagdollBone{}.swingDegrees);
        if (!(bone.swingDegrees >= 0.0f && bone.swingDegrees <= 180.0f)) {
            error = where + "\"SwingDegrees\" must be 0 to 180";
            return false;
        }
        bone.twistMinDegrees = node["TwistMinDegrees"].AsFloat(RagdollBone{}.twistMinDegrees);
        bone.twistMaxDegrees = node["TwistMaxDegrees"].AsFloat(RagdollBone{}.twistMaxDegrees);
        if (!(bone.twistMinDegrees >= -180.0f && bone.twistMaxDegrees <= 180.0f && bone.twistMinDegrees <= bone.twistMaxDegrees)) {
            error = where + "the Twist range must be -180 to 180, minimum first";
            return false;
        }
        definition.bones.push_back(std::move(bone));
    }
    out = std::move(definition);
    return true;
}

} // namespace Ragdoll
} // namespace Supersonic
