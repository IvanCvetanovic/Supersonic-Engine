#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace Supersonic {

// What the renderer's environment slots were last asked to hold, without the Vulkan that holds it (S31).
//
// Slot 0 is the scene's environment and the rest are reflection probes; each is a pair of cubemaps made from a Radiance file by a convolution that takes
// seconds, so the renderer remembers the path and intensity a slot was built from and builds it again only when what is asked of it differs. The memory
// was three parallel arrays on the renderer (`m_environmentPaths`, `m_environmentIntensities`, `m_environmentHasMap`) compared by hand at two sites, and
// nothing could ask a slot to forget: an HDRI edited in another program kept lighting the scene with the picture it had when the scene was opened, because
// the path had not changed. `Invalidate` is that question. Holding the three as one object is what lets a test say what it does without a device.
//
// A header of its own, with no Vulkan in it, so that tests/test_assetwatcher.cpp (which has no device) can hold the bookkeeping, and tests/test_device.cpp
// can drive it over a real EnvironmentProbe.
template <size_t N>
class EnvironmentSlots {
public:
    static_assert(N >= 1 && N <= 32, "the probe mask is one bit a slot, in a 32-bit word");
    static constexpr size_t kCount = N;

    // Whether `slot` has to be built again for what is now asked of it: it holds something else, or what it holds was invalidated. A fresh set wants
    // everything, intensity included: the intensities start at 0, which no scene asks for, so the first frame builds slot 0 (the constant black cube
    // a scene with no HDRI is lit by) as it always did.
    bool Wants(size_t slot, const std::string& path, float intensity) const {
        return m_stale[slot] || path != m_paths[slot] || intensity != m_intensities[slot];
    }

    // The slot was built from `path` at `intensity`; `hasMap` is whether a file was read (a constant colour, or a file that would not load, has none).
    void Record(size_t slot, const std::string& path, float intensity, bool hasMap) {
        m_paths[slot] = path;
        m_intensities[slot] = intensity;
        m_hasMap[slot] = hasMap;
        m_stale[slot] = false;
    }

    // The slot was given back: nothing is asked of it, and the renderer loads the constant black cube behind it.
    void Clear(size_t slot) {
        m_paths[slot].clear();
        m_intensities[slot] = 1.0f;
        m_hasMap[slot] = false;
        m_stale[slot] = false;
    }

    // Whether giving the slot back has anything to undo.
    bool NeedsClearing(size_t slot) const { return m_hasMap[slot] || !m_paths[slot].empty(); }

    // A file changed on disk: every slot built from it wants building again, whatever the scene asks for next. The old cubes go on lighting until the new
    // ones are ready (a failed read keeps them, as a failed read always did), so the mask does not change here. Answers how many slots held the file.
    size_t Invalidate(const std::string& path) {
        if (path.empty()) return 0;
        size_t held = 0;
        for (size_t slot = 0; slot < N; ++slot) {
            if (m_paths[slot] != path) continue;
            m_stale[slot] = true;
            ++held;
        }
        return held;
    }

    bool HasMap(size_t slot) const { return m_hasMap[slot]; }
    bool Stale(size_t slot) const { return m_stale[slot]; }
    const std::string& Path(size_t slot) const { return m_paths[slot]; }
    float Intensity(size_t slot) const { return m_intensities[slot]; }

    // One bit a slot, set where the slot holds a map: what the scene block tells the shader (a count could not say that slot 1 has one and slot 0 has not).
    uint32_t Mask() const {
        uint32_t mask = 0;
        for (size_t slot = 0; slot < N; ++slot) {
            if (m_hasMap[slot]) mask |= (1u << slot);
        }
        return mask;
    }

private:
    std::array<std::string, N> m_paths{};
    std::array<float, N> m_intensities{};
    std::array<bool, N> m_hasMap{};
    std::array<bool, N> m_stale{};
};

} // namespace Supersonic
