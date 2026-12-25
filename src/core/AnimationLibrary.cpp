#include "core/AnimationLibrary.hpp"
#include "core/ClipEvents.hpp"
#include "core/Log.hpp"

#include <iostream>

#include "core/GltfLoader.hpp"

namespace Supersonic {

uint32_t AnimationLibrary::Acquire(const std::string& filePath) {
    if (filePath.empty()) return kInvalidSkeleton;

    if (const auto it = m_lookup.find(filePath); it != m_lookup.end()) {
        return it->second;
    }

    GltfLoader::Scene scene = GltfLoader::Load(filePath);
    if (!scene.ok || scene.skeletons.empty() || scene.skeletons.front().empty()) {
        // Cached as a miss, so a rigless mesh is not re-parsed every frame for
        // as long as it stays in the scene.
        m_lookup.emplace(filePath, kInvalidSkeleton);
        return kInvalidSkeleton;
    }

    if (scene.skeletons.size() > 1) {
        SUPERSONIC_LOG_INFO("AnimationLibrary") << filePath << " has " << scene.skeletons.size()
                  << " skins; only the first is used." << std::endl;
    }

    Entry entry;
    entry.skeleton = std::move(scene.skeletons.front());
    entry.clips = std::move(scene.clips);
    // The sidecar's authored events (S18): read where the rig is, so every rig is loaded with its keys.
    ClipEvents::Load(filePath, entry.clips);

    const auto id = static_cast<uint32_t>(m_entries.size());
    m_entries.push_back(std::move(entry));
    m_lookup.emplace(filePath, id);

    SUPERSONIC_LOG_INFO("AnimationLibrary") << "Loaded rig from " << filePath << " ("
              << m_entries[id].skeleton.joints.size() << " joints, "
              << m_entries[id].clips.size() << " clip(s))." << std::endl;
    return id;
}

bool AnimationLibrary::Reload(const std::string& filePath) {
    const auto it = m_lookup.find(filePath);
    if (it == m_lookup.end()) return false;

    if (it->second == kInvalidSkeleton) {
        // A cached MISS has no entry to re-parse. Dropping the key is the whole
        // reload: the next Acquire reads the file again, and a mesh that has
        // just been given a rig starts animating instead of staying a cached
        // "this file has no skin" for the rest of the session.
        //
        // Safe to erase where an id would not be: nothing outside this map
        // holds the key, and no index moves.
        m_lookup.erase(it);
        return true;
    }

    const uint32_t id = it->second;

    GltfLoader::Scene scene = GltfLoader::Load(filePath);
    if (!scene.ok || scene.skeletons.empty() || scene.skeletons.front().empty()) {
        SUPERSONIC_LOG_ERROR("AnimationLibrary")
            << filePath << " changed but has no usable skin any more; keeping the rig"
            << " already loaded." << std::endl;
        return false;
    }

    // In place, into the entry that already exists. Pushing a new one would
    // leave every SkinnedMeshComponent in the scene holding the old index, so
    // the character would keep animating on the rig from before the export -
    // the exact bug this exists to fix, only silent.
    m_entries[id].skeleton = std::move(scene.skeletons.front());
    m_entries[id].clips = std::move(scene.clips);
    ClipEvents::Load(filePath, m_entries[id].clips);
    ++m_entries[id].generation;
    m_entries[id].digested = false;

    SUPERSONIC_LOG_INFO("AnimationLibrary") << "Reloaded rig from " << filePath << " ("
              << m_entries[id].skeleton.joints.size() << " joints, "
              << m_entries[id].clips.size() << " clip(s))." << std::endl;
    return true;
}

uint32_t AnimationLibrary::Insert(const std::string& key, Skeleton skeleton, std::vector<AnimationClip> clips) {
    if (key.empty() || skeleton.empty()) return kInvalidSkeleton;
    if (const auto it = m_lookup.find(key); it != m_lookup.end()) return it->second;

    Entry entry;
    entry.skeleton = std::move(skeleton);
    entry.clips = std::move(clips);
    const auto id = static_cast<uint32_t>(m_entries.size());
    m_entries.push_back(std::move(entry));
    m_lookup.emplace(key, id);
    return id;
}

uint32_t AnimationLibrary::GenerationOf(uint32_t id) const {
    if (id >= m_entries.size()) return 0;
    return m_entries[id].generation;
}

namespace {

// FNV-1a over values spelled one at a time: no struct is hashed as bytes, so padding and layout are not in it.
struct Digest {
    uint64_t hash{0xcbf29ce484222325ull};
    void bytes(const void* data, size_t size) {
        const auto* at = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < size; ++i) hash = (hash ^ at[i]) * 0x100000001b3ull;
    }
    void u(uint64_t value) { bytes(&value, sizeof value); }
    void f(float value) { bytes(&value, sizeof value); }
    void text(const std::string& value) {
        u(value.size());
        bytes(value.data(), value.size());
    }
    void v3(const glm::vec3& v) { f(v.x); f(v.y); f(v.z); }
    void m4(const glm::mat4& m) {
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) f(m[c][r]);
        }
    }
};

} // namespace

uint64_t AnimationLibrary::DigestOf(uint32_t id) const {
    if (id >= m_entries.size()) return 0;
    const Entry& entry = m_entries[id];
    if (entry.digested) return entry.digest;

    Digest d;
    d.u(entry.skeleton.joints.size());
    for (const Joint& joint : entry.skeleton.joints) {
        d.text(joint.name);
        d.u(static_cast<uint64_t>(static_cast<int64_t>(joint.parent)));
        d.m4(joint.inverseBind);
        d.v3(joint.restTranslation);
        d.f(joint.restRotation.x);
        d.f(joint.restRotation.y);
        d.f(joint.restRotation.z);
        d.f(joint.restRotation.w);
        d.v3(joint.restScale);
        d.m4(joint.preTransform);
    }
    d.u(entry.clips.size());
    for (const AnimationClip& clip : entry.clips) {
        d.text(clip.name);
        d.f(clip.duration);
        d.u(clip.channels.size());
        for (const AnimChannel& channel : clip.channels) {
            d.u(static_cast<uint64_t>(static_cast<int64_t>(channel.joint)));
            d.u(static_cast<uint64_t>(channel.path));
            d.u(static_cast<uint64_t>(channel.interpolation));
            d.u(channel.times.size());
            for (const float time : channel.times) d.f(time);
            d.u(channel.values.size());
            for (const glm::vec4& value : channel.values) {
                d.f(value.x);
                d.f(value.y);
                d.f(value.z);
                d.f(value.w);
            }
        }
        d.u(clip.events.size());
        for (const AnimationEventKey& key : clip.events) {
            d.f(key.time);
            d.text(key.name);
        }
    }
    entry.digest = d.hash;
    entry.digested = true;
    return entry.digest;
}

const Skeleton* AnimationLibrary::GetSkeleton(uint32_t id) const {
    if (id >= m_entries.size()) return nullptr;
    return &m_entries[id].skeleton;
}

const std::vector<AnimationClip>* AnimationLibrary::GetClips(uint32_t id) const {
    if (id >= m_entries.size()) return nullptr;
    return &m_entries[id].clips;
}

const AnimationClip* AnimationLibrary::FindClip(uint32_t id, const std::string& name) const {
    const auto* clips = GetClips(id);
    if (!clips || clips->empty()) return nullptr;

    if (name.empty()) return &clips->front();

    for (const auto& clip : *clips) {
        if (clip.name == name) return &clip;
    }
    return nullptr;
}

} // namespace Supersonic
