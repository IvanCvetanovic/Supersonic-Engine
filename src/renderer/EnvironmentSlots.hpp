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
// A convolution may run in a job (S21 A2), so a slot can also hold one PENDING request: `Ask` says whether to start one, its ticket says whether a result that
// comes back is still wanted, and what the slot HOLDS changes only at Record, when the result is applied.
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

    // What a frame is told when it asks a slot for a file (S21 A2: a load may take many frames, in a job).
    enum class Answer : uint8_t {
        UpToDate,   // the slot holds what is asked; any pending request for something else is void
        InFlight,   // exactly this is already pending: nothing to do
        Start       // load it: `ticket` names this request, and its result is applied only while the ticket is Live
    };
    struct Asked {
        Answer answer{Answer::UpToDate};
        uint64_t ticket{0};
    };

    // Asked every frame for every slot in use, after which the finished loads whose tickets are still Live are applied. Wants decides whether anything has to
    // be built; a request for exactly what is already pending is InFlight; anything else starts a new ticket, and the one before it is void from then on.
    Asked Ask(size_t slot, const std::string& path, float intensity) {
        if (!Wants(slot, path, intensity)) {
            Cancel(slot);   // the scene no longer asks for what was pending
            return {Answer::UpToDate, 0};
        }
        Request& pending = m_pending[slot];
        if (pending.ticket != 0 && pending.path == path && pending.intensity == intensity) return {Answer::InFlight, pending.ticket};
        pending = Request{++m_lastTicket, path, intensity};
        return {Answer::Start, pending.ticket};
    }

    // Whether the request `ticket` of `slot` is still the one wanted: its result may be applied only then. Tickets are never reused.
    bool Live(size_t slot, uint64_t ticket) const { return ticket != 0 && m_pending[slot].ticket == ticket; }

    bool Pending(size_t slot) const { return m_pending[slot].ticket != 0; }

    // Voids what is pending for `slot` and leaves what it holds alone: the clearing loop calls it for a slot no probe claims BEFORE NeedsClearing, because a
    // slot whose first load is still running has no path and no map, and its result would otherwise be adopted for a probe that is gone.
    void Cancel(size_t slot) { m_pending[slot] = Request{}; }

    // The slot was built from `path` at `intensity`; `hasMap` is whether a file was read (a constant colour, or a file that would not load, has none).
    //
    // One exception, the review of S31's: a RE-read of the file the slot already holds a map of (it was invalidated, still names the same path, and held a map) that FAILS
    // keeps the map. EnvironmentProbe::Load fails before it touches the cubes, so what the slot holds is the file's last good picture, and a half-written or garbled save is
    // a moment in an editor session and not the end of the scene's lighting; recording "no map" here turned the mask bit off and dropped the scene to the analytic
    // hemisphere with perfectly good cubes bound and unused. The path and intensity are recorded as asked, so the failed file is tried once and not every frame, and the
    // next save is announced and read as the first was. A read that fails for any other slot (never stale, another path, no map held) holds no map, as it always did.
    void Record(size_t slot, const std::string& path, float intensity, bool hasMap) {
        const bool keepsWhatItHad = !hasMap && KeepsOnFailedRead(slot, path);
        m_paths[slot] = path;
        m_intensities[slot] = intensity;
        m_hasMap[slot] = hasMap || keepsWhatItHad;
        m_stale[slot] = false;
        Cancel(slot);   // whatever was pending is settled by this
    }

    // Whether a failed read of `path` into `slot` would leave it lighting the scene with the cubes it holds: it was invalidated, holds a map, and is built from this file.
    bool KeepsOnFailedRead(size_t slot, const std::string& path) const { return m_stale[slot] && m_hasMap[slot] && m_paths[slot] == path; }

    // The slot was given back: nothing is asked of it, and the renderer loads the constant black cube behind it.
    void Clear(size_t slot) {
        m_paths[slot].clear();
        m_intensities[slot] = 1.0f;
        m_hasMap[slot] = false;
        m_stale[slot] = false;
        Cancel(slot);
    }

    // Whether giving the slot back has anything to undo.
    bool NeedsClearing(size_t slot) const { return m_hasMap[slot] || !m_paths[slot].empty(); }

    // A file changed on disk: every slot built from it wants building again, whatever the scene asks for next. The old cubes go on lighting until the new
    // ones are ready, and go on lighting if the new file will not read (Record's rule), so the mask does not change here. A request that is pending for the file is
    // voided too: what it is reading is what the file held before. Answers how many slots held or were loading the file.
    size_t Invalidate(const std::string& path) {
        if (path.empty()) return 0;
        size_t held = 0;
        for (size_t slot = 0; slot < N; ++slot) {
            const bool recorded = m_paths[slot] == path;
            const bool loading = m_pending[slot].ticket != 0 && m_pending[slot].path == path;
            if (!recorded && !loading) continue;
            if (recorded) m_stale[slot] = true;
            if (loading) Cancel(slot);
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
    struct Request {
        uint64_t ticket{0};   // 0: nothing pending
        std::string path;
        float intensity{0.0f};
    };

    std::array<std::string, N> m_paths{};
    std::array<float, N> m_intensities{};
    std::array<bool, N> m_hasMap{};
    std::array<bool, N> m_stale{};
    std::array<Request, N> m_pending{};
    uint64_t m_lastTicket{0};
};

} // namespace Supersonic
