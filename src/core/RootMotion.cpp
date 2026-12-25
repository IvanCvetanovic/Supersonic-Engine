#include "core/RootMotion.hpp"

#include "core/DetMath.hpp"
#include "core/SocketSystem.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace Supersonic {
namespace RootMotion {

namespace {

constexpr float kTwoPi = 6.2831853071795864f;

// The model matrix of the root joint in a pose: its parents' chain, each with its pre-transform, as ComposePose multiplies them.
glm::mat4 modelOf(const Skeleton& skeleton, const std::vector<JointPose>& pose, int joint) {
    if (joint < 0) return glm::mat4(1.0f);
    const Joint& at = skeleton.joints[static_cast<std::size_t>(joint)];
    return modelOf(skeleton, pose, at.parent) * at.preTransform * AnimationSystem::LocalFromPose(pose[static_cast<std::size_t>(joint)]);
}

// The rotation part of a matrix with its scale taken off: columns of length one. A mirrored matrix keeps its mirroring, which cancels
// between two of the same rig.
glm::mat3 basisOf(const glm::mat4& m) {
    glm::mat3 out(m);
    for (int c = 0; c < 3; ++c) {
        const float length = std::sqrt(glm::dot(out[c], out[c]));
        if (length > 1.0e-12f) out[c] /= length;
    }
    return out;
}

// The turn about +Y that a rotation makes (its twist about Y), in (-pi, pi].
float yawOf(const glm::mat3& rotation) {
    glm::quat q = glm::quat_cast(rotation);
    if (q.w < 0.0f) q = -q;
    return 2.0f * DetMath::atan2(q.y, q.w);
}

// `angle`, moved by whole turns to the branch nearest `near`.
float nearestTurn(float angle, float near) { return angle + kTwoPi * std::round((near - angle) / kTwoPi); }

// The root's position and orientation at one time of the clip.
struct Root {
    glm::vec3 position{0.0f};
    glm::mat3 basis{1.0f};
};

Root rootAt(const Skeleton& skeleton, const AnimationClip& clip, const Track& track, float time) {
    std::vector<JointPose> pose;
    AnimationSystem::SamplePoseDet(skeleton, clip, time, pose, &track.needed);
    const glm::mat4 model = modelOf(skeleton, pose, static_cast<int>(track.joint));
    return Root{glm::vec3(model[3]), basisOf(model)};
}

float rawYaw(const Track& track, const glm::mat3& basis) { return yawOf(basis * glm::transpose(track.startBasis)); }

} // namespace

glm::vec3 Turned(float yaw, const glm::vec3& v) {
    float s = 0.0f, c = 1.0f;
    DetMath::sincos(yaw, s, c);
    return glm::vec3(c * v.x + s * v.z, v.y, c * v.z - s * v.x);
}

glm::vec3 Apply(const Motion& motion, const glm::vec3& point) { return Turned(motion.yaw, point) + motion.offset; }

Motion Compose(const Motion& outer, const Motion& inner) {
    return Motion{outer.yaw + inner.yaw, Turned(outer.yaw, inner.offset) + outer.offset};
}

Motion Inverse(const Motion& motion) { return Motion{-motion.yaw, -Turned(-motion.yaw, motion.offset)}; }

int RootJoint(const Skeleton& skeleton, const std::string& name) {
    if (!name.empty()) return SocketSystem::FindJoint(skeleton, name);
    for (std::size_t i = 0; i < skeleton.joints.size(); ++i) {
        if (skeleton.joints[i].parent < 0) return static_cast<int>(i);
    }
    return -1;
}

Track Bake(const Skeleton& skeleton, const AnimationClip& clip, std::uint32_t joint, bool vertical, bool turn) {
    Track track;
    if (joint >= skeleton.joints.size() || !(clip.duration > 0.0f) || !std::isfinite(clip.duration)) return track;
    track.duration = clip.duration;
    track.joint = joint;
    track.vertical = vertical;
    track.turn = turn;
    track.needed.assign(skeleton.joints.size(), 0);
    for (int i = static_cast<int>(joint); i >= 0; i = skeleton.joints[static_cast<std::size_t>(i)].parent) {
        track.needed[static_cast<std::size_t>(i)] = 1;
    }

    const Root first = rootAt(skeleton, clip, track, 0.0f);
    track.start = first.position;
    track.startBasis = first.basis;

    if (turn) {
        const double wanted = std::ceil(static_cast<double>(clip.duration) * kYawSamplesPerSecond) + 1.0;
        const int count = static_cast<int>(std::clamp(wanted, static_cast<double>(kMinYawSamples), static_cast<double>(kMaxYawSamples)));
        track.yaw.resize(static_cast<std::size_t>(count));
        float previous = 0.0f;
        for (int i = 0; i < count; ++i) {
            // The last sample is the clip's end itself, which the division could miss by a bit.
            const float time = i + 1 == count ? clip.duration : clip.duration * static_cast<float>(i) / static_cast<float>(count - 1);
            previous = i == 0 ? 0.0f : nearestTurn(rawYaw(track, rootAt(skeleton, clip, track, time).basis), previous);
            track.yaw[static_cast<std::size_t>(i)] = previous;
        }
    }
    track.valid = true;
    track.lap = At(skeleton, clip, track, clip.duration);
    return track;
}

Motion At(const Skeleton& skeleton, const AnimationClip& clip, const Track& track, float time) {
    Motion motion;
    if (!track.valid) return motion;
    const float within = std::clamp(time, 0.0f, track.duration);
    const Root root = rootAt(skeleton, clip, track, within);
    if (track.turn && !track.yaw.empty()) {
        const float along = within / track.duration * static_cast<float>(track.yaw.size() - 1);
        const std::size_t sample = std::min(track.yaw.size() - 1, static_cast<std::size_t>(std::max(0.0f, along)));
        motion.yaw = nearestTurn(rawYaw(track, root.basis), track.yaw[sample]);
    }
    // Where the start of the root has gone once turned about the origin, and what is left to get it to where the root is now.
    glm::vec3 target = root.position;
    if (!track.vertical) target.y = track.start.y;
    motion.offset = target - Turned(motion.yaw, track.start);
    return motion;
}

Motion Between(const Skeleton& skeleton, const AnimationClip& clip, const Track& track, double from, double to, bool loop) {
    Motion motion;
    if (!track.valid || !std::isfinite(from) || !std::isfinite(to)) return motion;
    const double d = static_cast<double>(track.duration);
    double lapFrom = 0.0;
    double lapTo = 0.0;
    double t0 = std::clamp(from, 0.0, d);
    double t1 = std::clamp(to, 0.0, d);
    if (loop) {
        lapFrom = std::floor(from / d);
        lapTo = std::floor(to / d);
        t0 = from - lapFrom * d;
        t1 = to - lapTo * d;
    }
    const Motion first = At(skeleton, clip, track, static_cast<float>(t0));
    const Motion second = At(skeleton, clip, track, static_cast<float>(t1));

    Motion laps;
    const double whole = std::clamp(lapTo - lapFrom, -static_cast<double>(kMaxLapsPerStretch), static_cast<double>(kMaxLapsPerStretch));
    const Motion one = whole < 0.0 ? Inverse(track.lap) : track.lap;
    for (long long i = 0; i < static_cast<long long>(std::fabs(whole)); ++i) laps = Compose(laps, one);
    return Compose(Inverse(first), Compose(laps, second));
}

void Strip(const Skeleton& skeleton, const Track& track, const Motion& motion, std::vector<JointPose>& pose) {
    if (!track.valid || track.joint >= pose.size() || track.joint >= skeleton.joints.size()) return;
    // A motion of nothing leaves the pose's bits.
    if (motion.yaw == 0.0f && motion.offset == glm::vec3(0.0f)) return;
    const Joint& joint = skeleton.joints[track.joint];
    const glm::mat4 parent = modelOf(skeleton, pose, joint.parent) * joint.preTransform;
    const Motion back = Inverse(motion);
    glm::mat4 turned = glm::mat4_cast(DetMath::angleAxis(back.yaw, glm::vec3(0.0f, 1.0f, 0.0f)));
    turned[3] = glm::vec4(back.offset, 1.0f);
    const glm::mat4 change = glm::inverse(parent) * turned * parent;

    JointPose& root = pose[track.joint];
    root.translation = glm::vec3(change * glm::vec4(root.translation, 1.0f));
    root.rotation = glm::normalize(glm::quat_cast(basisOf(change)) * root.rotation);
}

} // namespace RootMotion
} // namespace Supersonic
