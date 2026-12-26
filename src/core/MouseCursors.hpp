#pragma once

// CUSTOM MOUSE CURSORS (HS21): the pictures a game gives the pointer, a named table of them, and the size one is shown at.
//
// Pure: no window, no renderer, no registry. core/CursorDriver.hpp shows what this holds, and a game reaches it through WindowControl
// (DefineCursor, UseCursor, SetCursorImage), which lives in the registry context. What a game writes:
//
//     if (auto* const* window = registry.ctx().find<WindowControl*>()) {
//         (*window)->DefineCursor("attack", image);     // once; the same image again costs a comparison
//         (*window)->UseCursor("attack");               // "" is the system's arrow again
//     }
//
// PRESENTATION: nothing here is a component, saved, hashed or read by the simulation.

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace Supersonic {

// How the pointer is shown (core/CursorDriver.hpp decides it).
enum class CursorPath {
    Off,        // the system's own: nothing custom (and ImGui, not the engine, owns its shape, unless the cursor mode says otherwise)
    Hardware,   // the window system draws the game's image
    Software,   // the engine draws it over the picture
};

// A cursor as a game authors it, at 1x.
struct CursorImage {
    static constexpr uint32_t kMaxSide = 128;        // of an image a game gives
    static constexpr uint32_t kMaxShownSide = 256;   // of one on screen, after the screen's content scale

    uint32_t width{0};
    uint32_t height{0};
    uint32_t hotX{0};             // the pixel that is the pointer's point
    uint32_t hotY{0};
    std::vector<uint8_t> rgba;    // width * height * 4 bytes, straight (not premultiplied) alpha, row 0 first

    // Why it cannot be a cursor, or null when it can: a side of 0 or over kMaxSide, bytes that are not width * height * 4, or a hotspot outside.
    const char* Problem() const;

    bool operator==(const CursorImage& other) const {
        return width == other.width && height == other.height && hotX == other.hotX && hotY == other.hotY && rgba == other.rgba;
    }
    bool operator!=(const CursorImage& other) const { return !(*this == other); }
};

// The named cursors, plus one without a name, and which of them is shown.
class MouseCursors {
public:
    static constexpr size_t kMaxNamed = 64;
    // What Current() answers while SetImage's picture is shown. A name a game gives may not begin with '*'.
    static constexpr const char* kImageName = "*image";

    // Adds or replaces a named cursor. False, and nothing changed (logged), for an image that cannot be a cursor, an empty name or one beginning with '*', and a
    // new name past kMaxNamed. The image that is there already is no change at all.
    bool Define(const std::string& name, const CursorImage& image);

    // Removes a named cursor; the system's arrow is shown when it was the one shown. False when there is none of that name.
    bool Forget(const std::string& name);

    // Shows a named cursor from now on; "" is the system's arrow. False, and nothing changed, for a name that was never defined.
    bool Use(const std::string& name);

    // Shows a picture without giving it a name. False, and nothing changed, for one that cannot be a cursor.
    bool SetImage(const CursorImage& image);

    // Draw the cursor over the picture even where the platform has a hardware one (which no screenshot shows). Off as it starts.
    void SetSoftware(bool software) { m_software = software; }
    bool Software() const { return m_software; }

    // "" for the system's arrow.
    const std::string& Current() const { return m_current; }
    // The picture shown, or null for the system's arrow.
    const CursorImage* CurrentImage() const;
    // Identifies the pixels and hotspot of CurrentImage(): a new number for every change of either, the same number while they are the same. 0 for the system's arrow.
    uint64_t CurrentSerial() const;

    bool Has(const std::string& name) const { return m_named.count(name) != 0; }
    size_t Count() const { return m_named.size(); }

private:
    struct Entry {
        CursorImage image;
        uint64_t serial{0};
    };

    const Entry* current() const;

    std::map<std::string, Entry> m_named;
    Entry m_image;                // SetImage's; serial 0 until there is one
    std::string m_current;
    uint64_t m_nextSerial{1};
    bool m_software{false};
};

// ---- The size a cursor is shown at ----

// A hardware cursor's pixels are the window system's screen units, so it is scaled by what the screen's content scale asks beyond what the system scales by itself:
// contentScale / framebufferScale (1.5 on a 150 percent Windows screen, 1 on a Retina Mac, whose points the system scales).
float HardwareCursorScale(float contentScale, float framebufferScale);

// A drawn cursor is pixels in the framebuffer, so it is scaled by the content scale whole (and drawn at pixels / framebufferScale screen units).
float SoftwareCursorScale(float contentScale);

// The factor `image` is scaled by for a wanted one: at least 1, rounded to quarters, and no more than keeps a side within kMaxShownSide. 1 for a wanted factor that is
// not a number.
float CursorScaleFor(const CursorImage& image, float wanted);

// The picture at `factor` times the size, the hotspot with it. A whole factor repeats each pixel; any other is bilinear on premultiplied colour, so that a
// transparent neighbour's colour does not show at the edge.
CursorImage ScaleCursor(const CursorImage& image, float factor);

// An image with no opaque pixel at all has one pixel given alpha 1 first: Windows takes a fully transparent cursor as an opaque one.
CursorImage PrepareCursorForSystem(CursorImage image);

// ---- The command cursors ----

// Placeholder art for the four commands a strategy game points at, drawn by code: 32 x 32, outlined so that it shows on any ground, the hotspot in the middle. A game
// with art of its own defines it under the same names, and DefineCommandCursors leaves what is there alone.
enum class CommandCursor { Move, Attack, Build, Blocked };

// "move", "attack", "build", "blocked".
const char* CommandCursorName(CommandCursor kind);
CursorImage CommandCursorImage(CommandCursor kind);

// Defines each of the four that the table has none of. Nothing is shown until Use.
void DefineCommandCursors(MouseCursors& cursors);

} // namespace Supersonic
