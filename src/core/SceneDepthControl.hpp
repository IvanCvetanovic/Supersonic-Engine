#pragma once

namespace Supersonic {

// Asking for the scene's depth as a texture (renderer/SceneDepth.hpp says what it holds). Published in the registry's context as
// `SceneDepthControl*` by the windowed app; a headless host has no renderer and publishes none, so a layer must find<> it.
//
// A request is for ONE frame: a consumer that wants the depth asks every frame it wants it, before the frame is drawn, and the renderer takes the
// request as it records. One made while a frame is being recorded (from inside the scene pass) is for the next. While nothing asks, no prepass is
// recorded and nothing is made for it beyond a 1x1 stand-in.
//
// The engine's own consumer (HK14 step 6, not built) uses VulkanRenderer::RequestSceneDepth, which is the same request.
class SceneDepthControl {
public:
    void Request() { m_requested = true; }
    bool Requested() const { return m_requested; }

    // The renderer's: takes the request.
    bool Take() {
        const bool wanted = m_requested;
        m_requested = false;
        return wanted;
    }

private:
    bool m_requested{false};
};

} // namespace Supersonic
