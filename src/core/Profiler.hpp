#pragma once

#include <array>
#include <chrono>
#include <cstddef>

namespace Supersonic {

// Per-frame CPU timings for the phases Run() already executes in sequence.
//
// There was no timing instrumentation anywhere in the engine - no CPU zones,
// no GPU queries - so every statement about where a frame goes was a guess.
// The statistics panel showed one number, and that number was ImGui's own
// 60-frame mean, which cannot contain a hitch.
//
// Deliberately not thread-safe and deliberately not nestable. Every zone below
// brackets a call made from the main thread in Run(); the job system's workers
// are timed by the zone that dispatches and waits on them, which is the number
// that matters to a frame. A hierarchical profiler is a different tool and a
// much larger one.
enum class ProfileZone : std::size_t {
    Physics,
    Audio,
    Scripts,
    Animation,
    Particles,

    // Sprite flipbooks, on the tick. Beside Animation rather than folded into
    // it because the two answer different questions - one is a skeleton being
    // posed, the other is a texture coordinate being written - and a cost you
    // cannot separate is a cost you cannot act on.
    Sprites,

    Transform,
    EditorUI,
    ImGuiRender,
    ResourceSync,
    PoseEvaluation,

    // The asset watcher's poll, once a frame, and the registry sweep that names its paths, once every eighth frame and when asked (S31). Its own zone because the
    // cost of watching files is the one a game turns the watcher off for (Magic Portals measured 0.57 to 0.91 ms a frame for 30 to 47 paths before the poll was
    // paced), and a number that nobody can read is a number nobody can hold the cadence to. The median is the poll's alone, the sweep is the worst.
    AssetWatch,

    // Four parts of DrawFrame.
    //
    // One zone for the whole of it said 6.08 ms and answered nothing, because
    // most of that can be the CPU waiting on the GPU rather than doing
    // anything: DrawFrame opens by waiting on the fence of the frame two ago,
    // then acquiring - which blocks on presentation - and possibly waiting
    // again for the frame that last drew into that image. Optimising recording
    // against that number would be optimising against a wait.
    //
    // SceneRecord runs to the end of DrawFrame, so it holds the submit and the
    // present. In none of the four: the collection of queued destroys, the GPU
    // timer's read and its first two stamps, and the recording of the render
    // textures and depth prepass a game asks for.
    FrameWait,
    FramePrepare,
    ShadowRecord,
    SceneRecord,

    // Everything a game pushed, both callbacks summed. Its own zone because a
    // game's cost buried inside Physics or Scripts is a game whose author
    // cannot tell whether the engine or their own code is the slow half.
    GameLayers,

    UndoCommit,

    // Time spent waiting for a queue or the device to go idle (the one-off command buffers of a texture's first use, a mesh
    // upload, a resize). A stall wherever it happens, and counted inside the zone it happened in as well, so it is the one
    // zone that overlaps the others; Profiler::QueueDrains() says how many there were.
    QueueDrain,
    Count,
};

class Profiler {
public:
    static constexpr std::size_t kZoneCount = static_cast<std::size_t>(ProfileZone::Count);

    // Call once at the top of a frame. Timings are per frame, not cumulative:
    // a running total answers a question nobody is asking.
    static void BeginFrame() {
        for (double& ms : Accumulator()) ms = 0.0;
        QueueDrainCount() = 0;
    }

    // How many idle waits the frame just measured made (see ProfileZone::QueueDrain).
    static int QueueDrains() { return QueueDrainCount(); }

    // Milliseconds spent in a zone during the frame just measured.
    static double Milliseconds(ProfileZone zone) {
        return Accumulator()[static_cast<std::size_t>(zone)];
    }

    static const char* Name(ProfileZone zone) {
        static constexpr const char* kNames[kZoneCount] = {
            "Physics", "Audio", "Scripts", "Animation", "Particles",
            "Sprites", "Transform", "Editor UI", "ImGui Render", "Resource Sync",
            "Pose Evaluation", "Asset Watch",
            "Frame Wait", "Frame Prepare", "Shadow Record", "Scene Record",
            "Game Layers", "Undo Commit", "Queue Drain",
        };
        return kNames[static_cast<std::size_t>(zone)];
    }

    // Around a call that waits for a queue or the device to go idle: counts it and times it into ProfileZone::QueueDrain.
    class DrainScope {
    public:
        DrainScope() : m_start(std::chrono::steady_clock::now()) { ++QueueDrainCount(); }
        ~DrainScope() {
            const auto elapsed = std::chrono::steady_clock::now() - m_start;
            Accumulator()[static_cast<std::size_t>(ProfileZone::QueueDrain)] +=
                std::chrono::duration<double, std::milli>(elapsed).count();
        }
        DrainScope(const DrainScope&) = delete;
        DrainScope& operator=(const DrainScope&) = delete;

    private:
        std::chrono::steady_clock::time_point m_start;
    };

    // Accumulates rather than overwrites, so a zone entered more than once in a
    // frame - the fixed physics step, most obviously - reports the frame's
    // total cost rather than the last iteration's.
    class Scope {
    public:
        explicit Scope(ProfileZone zone)
            : m_zone(zone), m_start(std::chrono::steady_clock::now()) {}

        // Ends the zone before the object dies.
        //
        // For a region that cannot be wrapped in braces because what it
        // computes is used after it - which is most of a render function, where
        // the command buffer and the frustum outlive the setup that built them.
        // The alternative is hoisting half a dozen declarations out of the
        // function body to make room for a brace, which is instrumentation
        // rearranging the code it is supposed to be measuring.
        //
        // Idempotent, so the destructor after an explicit Stop does nothing and
        // a zone is never counted twice.
        void Stop() {
            if (m_stopped) return;
            m_stopped = true;
            const auto elapsed = std::chrono::steady_clock::now() - m_start;
            const double ms =
                std::chrono::duration<double, std::milli>(elapsed).count();
            Accumulator()[static_cast<std::size_t>(m_zone)] += ms;
        }

        ~Scope() { Stop(); }

        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;

    private:
        ProfileZone m_zone;
        std::chrono::steady_clock::time_point m_start;
        bool m_stopped{false};
    };

private:
    // A function-local static rather than a namespace-scope one: this header is
    // included from a static library linked into several binaries, and a
    // function-local static has one definition no matter how many translation
    // units reach it.
    static std::array<double, kZoneCount>& Accumulator() {
        static std::array<double, kZoneCount> zones{};
        return zones;
    }

    static int& QueueDrainCount() {
        static int count = 0;
        return count;
    }
};

} // namespace Supersonic

// Token pasting so two zones can share a scope without colliding.
#define SUPERSONIC_PROFILE_CONCAT_INNER(a, b) a##b
#define SUPERSONIC_PROFILE_CONCAT(a, b) SUPERSONIC_PROFILE_CONCAT_INNER(a, b)
#define SUPERSONIC_PROFILE(zone) \
    ::Supersonic::Profiler::Scope SUPERSONIC_PROFILE_CONCAT(_profileScope, __LINE__)( \
        ::Supersonic::ProfileZone::zone)
