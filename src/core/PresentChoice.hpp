#pragma once

#include <string_view>
#include <vector>

namespace Supersonic {

// How a frame reaches the screen, in the terms a game or a settings menu means them, and the pure decision between them and
// what a surface offers. In src/core rather than src/renderer because WindowControl, LaunchOptions and GameRuntime all need
// PresentPreference and none of them includes a renderer header; for the same reason it has no vulkan.hpp in it (like
// DeviceChoice.hpp and SceneLimits.hpp). The one file that knows how Vulkan spells these is renderer/VulkanSwapchain.cpp.

// The four modes of VkPresentModeKHR the engine will use. Never a mode a surface need not list: FIFO is the only one every
// surface must.
enum class PresentMode {
    Immediate,    // no waiting: the frame goes to the screen at once and may tear
    Mailbox,      // the newest finished frame replaces the one waiting; no tearing, and the loop is not paced by the display
    Fifo,         // vertical sync: the loop is paced by the display's refresh
    FifoRelaxed,  // vertical sync, except that a frame that came late is shown at once (and may tear) rather than a refresh late
};

// What a game asks for.
enum class PresentPreference {
    // Today's rule, kept exactly: Mailbox where the surface lists it, else FIFO. The default of everything.
    Auto,
    // FIFO. The original games ran vsynced, so this is the parity choice.
    Vsync,
    // FIFO-relaxed where listed, else FIFO.
    Adaptive,
    // Immediate where listed, else Mailbox, else FIFO. May tear; whether it does is the compositor's and the panel's.
    Uncapped,
};

// What the surface will do for a preference. `asked` is false exactly when a FALLBACK was taken: the preference named a mode the
// surface does not offer and another was used, so a log line can say "asked uncapped, this surface offers only Fifo". Auto and
// Vsync never fall back (Auto's own rule is Mailbox else FIFO, and every surface lists FIFO).
struct PresentChoice {
    PresentMode mode{PresentMode::Fifo};
    bool asked{true};
};

// The mode for a preference from the modes a surface lists, in any order. An empty list answers FIFO, which the specification
// guarantees every surface lists (and which a driver that listed nothing is wrong about).
PresentChoice ChoosePresentMode(PresentPreference preference, const std::vector<PresentMode>& offered);

// The spelling vk::to_string gives the same mode: "Immediate", "Mailbox", "Fifo", "FifoRelaxed". SupersonicApp compares the
// swapchain's name with "Fifo" and "FifoRelaxed" to decide whether the display paces the loop (DynamicResolution::SetLoopPaced),
// so this spelling is a contract and test_gameruntime pins it.
const char* PresentModeName(PresentMode mode);

// The words of --present, in lower case: "auto", "vsync", "adaptive", "uncapped".
const char* PresentPreferenceName(PresentPreference preference);
// False, leaving `out` alone, for any other text (including a differently cased one).
bool ParsePresentPreference(std::string_view text, PresentPreference& out);

// The state behind "a request equal to what is in force costs nothing". It keeps the preference the last build used and the
// preference last asked for; a rebuild is owed exactly when they differ. So 600 identical requests make one rebuild owed, and A
// then B then A before a build owes none. Preferences are compared, not the modes they resolve to: Auto to Vsync on a surface
// that offers only FIFO is still owed (the mode does not change, the request did), which is what keeps lavapipe, whose surface
// offers little, exercising a rebuild.
//
// The swapchain asks Wanted() when it builds and calls Built() after; the renderer asks Owed() before it acquires.
class PresentSwitch {
public:
    explicit PresentSwitch(PresentPreference builtWith = PresentPreference::Auto)
        : m_built(builtWith), m_asked(builtWith) {}

    void Request(PresentPreference preference) { m_asked = preference; }
    bool Owed() const { return m_asked != m_built; }
    // A build has used Wanted(); what is owed is paid.
    void Built() { m_built = m_asked; }

    PresentPreference Wanted() const { return m_asked; }
    PresentPreference InForce() const { return m_built; }

private:
    PresentPreference m_built;
    PresentPreference m_asked;
};

} // namespace Supersonic
