#pragma once

// THE CUSTOM CURSOR ON THE SCREEN (HS21): what is done with the pointer this frame (the plan) and the doing of it against a small device interface.
//
// Pure: no window, no renderer, no registry. The engine's platform is the device (SupersonicApp), and a suite's fake is another, so the whole behaviour - each
// cursor made once, a refusal falling back to drawing it, the system's arrow given back when the pointer leaves the game - is held without a window.
//
// PRESENTATION: nothing here is saved, hashed or read by the simulation.

#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include <glm/glm.hpp>

#include "core/Input.hpp"
#include "core/MouseCursors.hpp"

namespace Supersonic {

// How the pointer is shown.
enum class CursorPath {
    Off,        // the system's own: nothing custom (and ImGui, not the engine, owns its shape, unless the cursor mode says otherwise)
    Hardware,   // the window system draws the game's image
    Software,   // the engine draws it over the picture
};

// What a frame knows.
struct CursorSituation {
    bool wanted{false};                        // a custom cursor is the one shown
    bool vetoed{false};                        // the host holds the pointer, or the window is not focused
    bool overGame{false};                      // the pointer is over the game view
    CursorMode effective{CursorMode::Normal};  // Input::EffectiveCursorMode()
    bool hardware{false};                      // a hardware cursor can be had for this one
    bool softwareAsked{false};                 // MouseCursors::Software()
};

struct CursorPlan {
    CursorPath path{CursorPath::Off};
    bool hidePointer{false};     // apply the Normal mode as Hidden, so the system's pointer does not draw under the drawn one
    bool blankPointer{false};    // show a blank image instead: a Confined pointer cannot be hidden

    // Whether the engine, and not ImGui, owns the pointer's shape (core/CursorShape.hpp).
    bool OwnsShape() const { return path != CursorPath::Off; }
};

// Off with no cursor, a veto, a pointer elsewhere, or a mode that asks for no pointer (Hidden, Locked); else the hardware one, and the drawn one where there is none
// or where it was asked for.
CursorPlan PlanCursor(const CursorSituation& situation);

// What the platform does for the driver.
class CursorDevice {
public:
    virtual ~CursorDevice() = default;

    virtual bool HasHardwareCursors() const = 0;
    virtual float ContentScale() const = 0;       // the screen's
    virtual float FramebufferScale() const = 0;   // framebuffer pixels per screen unit

    virtual uint64_t CreateHardware(const CursorImage& image) = 0;   // 0: the platform refused
    virtual void DestroyHardware(uint64_t cursor) = 0;
    virtual void ShowHardware(uint64_t cursor) = 0;                  // 0: the system's arrow

    virtual uint64_t CreateTexture(const CursorImage& image) = 0;    // 0: it could not
    virtual void DestroyTexture(uint64_t texture) = 0;
};

// Where a drawn cursor goes, in screen units, and what is drawn there.
struct CursorQuad {
    uint64_t texture{0};
    glm::vec2 min{0.0f};
    glm::vec2 max{0.0f};
};

class CursorDriver {
public:
    // Once a frame, before the cursor mode is applied: decides and makes what is needed, and gives the window its image.
    const CursorPlan& Update(const MouseCursors& cursors, bool vetoed, bool overGame, CursorMode effective, CursorDevice& device);

    // The drawn cursor of the last Update at a pointer position polled since; nothing for another path.
    std::optional<CursorQuad> Quad(const glm::vec2& pointer) const;

    const CursorPlan& Plan() const { return m_plan; }

    // Gives the system's arrow back and destroys everything made.
    void Release(CursorDevice& device);

private:
    // One name's picture at one scale, or the refusal of it (handle 0).
    struct Made {
        uint64_t serial{0};
        float scale{0.0f};
        uint64_t handle{0};
        glm::vec2 size{0.0f};   // the made picture's pixels
        glm::vec2 hot{0.0f};
    };
    using Cache = std::map<std::string, Made>;

    void prune(const MouseCursors& cursors, CursorDevice& device);
    const Made& madeHardware(const std::string& name, uint64_t serial, float scale, const CursorImage& image, CursorDevice& device);
    const Made& madeTexture(const std::string& name, uint64_t serial, float scale, const CursorImage& image, CursorDevice& device);
    void destroyHardware(uint64_t cursor, CursorDevice& device);
    uint64_t blank(CursorDevice& device);

    CursorPlan m_plan;
    Cache m_hardware;
    Cache m_textures;
    uint64_t m_blank{0};
    bool m_blankRefused{false};
    std::optional<uint64_t> m_shown;   // what the window was last given while the engine owned the shape

    // The drawn cursor of the last plan, in screen units; no texture unless it draws one.
    uint64_t m_drawTexture{0};
    glm::vec2 m_drawSize{0.0f};
    glm::vec2 m_drawHot{0.0f};
};

} // namespace Supersonic
