// SHADOW QUALITY CONTROL: what a game may ask of its shadows while it runs, a graphics menu's row (HK5).
//
// Published in the registry context as `ShadowQualityControl*` by an app with a renderer, the way RenderScaleControl* is; a headless run publishes none.
//
//     if (auto* const* control = registry.ctx().find<ShadowQualityControl*>()) {
//         (*control)->RequestMapSizes(4096, 1024);   // a crisp sun, soft lamps
//         (*control)->RequestDistanceCap(80.0f);     // and no sun shadow past 80 units, whatever a scene asks
//     }
//
// REQUESTS ARE DEFERRED: latched here, in a class with no engine behind it, and applied by SupersonicApp at the top of the next frame. The last request before then wins.
// Main thread only. It lives with the app, so what a player chose is still in force after a scene load (a scene's own RenderSettings say how far ITS shadows reach; the cap
// here can only shorten that).
#pragma once

#include <cstdint>

#include "core/ShadowSettings.hpp"

namespace Supersonic {

class ShadowQualityControl {
public:
    // The sizes the maps are at now, as the engine last published them.
    ShadowMapSizes CurrentSizes() const { return m_current; }

    // The cap last asked for, in world units; 0 is none.
    float DistanceCap() const { return m_distanceCap; }

    // The maps' sizes in texels a side, clamped to 16 to 4096: the sun's cascades, and the point and spot lamps' maps. 0 keeps the size the game started with for that
    // one. Replacing the maps waits for the GPU (a frame or two's hitch), so ask when a player picks and not every frame. A device that cannot make them keeps the
    // old ones and says so in the log.
    void RequestMapSizes(uint32_t sun, uint32_t lamps) {
        m_sun = sun;
        m_lamps = lamps;
        m_pending = true;
    }

    // The furthest the sun's shadows are drawn, in world units, whatever a scene asks. 0 or less, or not a number, is no cap.
    void RequestDistanceCap(float units);

    // ---- The engine's side.
    void Publish(const ShadowMapSizes& sizes) { m_current = sizes; }
    // The sizes latched since the last call, if any; taking them clears them.
    bool TakeRequest(uint32_t* sun, uint32_t* lamps);

private:
    ShadowMapSizes m_current;
    float m_distanceCap{0.0f};
    uint32_t m_sun{0};
    uint32_t m_lamps{0};
    bool m_pending{false};
};

} // namespace Supersonic
