#pragma once

#include <entt/entt.hpp>

#include <string>
#include <vector>

#include "imgui.h"

namespace Supersonic {

// The editor's Cameras window (HP2): every camera of the scene with what it does (core/CameraViews.hpp: the main view, drawn over it, not drawn, disabled or inactive),
// its priority, clear mode and layers. A click on a row selects the camera; its settings are the Inspector's. The rows are plain data (Rows), so that what the window
// says is a test that needs no window.
class CameraListPanel {
public:
    struct Row {
        entt::entity entity{entt::null};
        std::string name;
        std::string role;
        bool enabled{true};
        int priority{0};
        std::string clearMode;
        std::string layers;
    };
    static std::vector<Row> Rows(const entt::registry& registry);

    void Open() { m_open = true; }
    void Close() { m_open = false; }
    bool IsOpen() const { return m_open; }

    // The window. Returns the camera clicked this frame, or null.
    entt::entity OnImGuiRender(const entt::registry& registry, entt::entity selected);

    // Where the rows of the last frame were drawn (their centres), for a test that clicks one. Empty when the window is closed.
    const std::vector<ImVec2>& RowPositions() const { return m_rowPositions; }

private:
    bool m_open{false};
    std::vector<ImVec2> m_rowPositions;
};

} // namespace Supersonic
