#pragma once

#include <entt/entt.hpp>

#include <cmath>

namespace Supersonic {

// The time a game's surface shader can read (HK9): SURFACE_TIME_WORLD and SURFACE_TIME_REAL of
// renderer/surface/surface_interface.glsl, written into the scene block by the renderer.
//
// WORLD advances by the seconds the world was fed (TimeControl::worldDelta), so it stops when the game is paused,
// held or hit-stopped and follows the time scale. REAL advances by the frame's own seconds, so it goes on under a
// game's own pause (TimeControl); neither advances while the simulation is stopped (the editor's Edit and Pause).
// Both wrap at 4096 s, so that a float keeps a resolution finer than a millisecond and a shader whose period divides
// 4096 loops without a seam. Under --fixed-step both are frame counts times the step, so a capture reproduces.
//
// A FRAME clock, and so never state: nothing a tick runs may read it, or a run would depend on its frame rate. It is in
// no StateHash, recording or script call (test_timecontrol reads the sources to hold that).
struct SurfaceClock {
    static constexpr double kWrapSeconds = 4096.0;

    double world{0.0};
    double real{0.0};

    // A delta that is negative or not finite advances nothing: a broken clock would make every shader read it.
    void Advance(double worldDelta, double realDelta) {
        world = wrapped(world, worldDelta);
        real = wrapped(real, realDelta);
    }

    // The registry context's, made on first use.
    static SurfaceClock& Get(entt::registry& registry) {
        if (auto* clock = registry.ctx().find<SurfaceClock>()) return *clock;
        return registry.ctx().emplace<SurfaceClock>();
    }

private:
    static double wrapped(double seconds, double delta) {
        if (!(delta >= 0.0) || !std::isfinite(delta)) return seconds;
        return std::fmod(seconds + delta, kWrapSeconds);
    }
};

} // namespace Supersonic
