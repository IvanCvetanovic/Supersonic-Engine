#include "core/PresentChoice.hpp"

#include <algorithm>

namespace Supersonic {

namespace {

bool Offers(const std::vector<PresentMode>& offered, PresentMode mode) {
    return std::find(offered.begin(), offered.end(), mode) != offered.end();
}

} // namespace

PresentChoice ChoosePresentMode(PresentPreference preference, const std::vector<PresentMode>& offered) {
    switch (preference) {
        case PresentPreference::Auto:
            // The rule VulkanSwapchain used before a game could choose, exactly: Mailbox if listed, else FIFO. Its own rule, so
            // taking the second is not a fallback from anything the game asked.
            return {Offers(offered, PresentMode::Mailbox) ? PresentMode::Mailbox : PresentMode::Fifo, true};
        case PresentPreference::Vsync:
            return {PresentMode::Fifo, true};
        case PresentPreference::Adaptive:
            if (Offers(offered, PresentMode::FifoRelaxed)) return {PresentMode::FifoRelaxed, true};
            return {PresentMode::Fifo, false};
        case PresentPreference::Uncapped:
            if (Offers(offered, PresentMode::Immediate)) return {PresentMode::Immediate, true};
            if (Offers(offered, PresentMode::Mailbox)) return {PresentMode::Mailbox, false};
            return {PresentMode::Fifo, false};
    }
    return {PresentMode::Fifo, true};
}

const char* PresentModeName(PresentMode mode) {
    switch (mode) {
        case PresentMode::Immediate:   return "Immediate";
        case PresentMode::Mailbox:     return "Mailbox";
        case PresentMode::Fifo:        return "Fifo";
        case PresentMode::FifoRelaxed: return "FifoRelaxed";
    }
    return "Fifo";
}

const char* PresentPreferenceName(PresentPreference preference) {
    switch (preference) {
        case PresentPreference::Auto:     return "auto";
        case PresentPreference::Vsync:    return "vsync";
        case PresentPreference::Adaptive: return "adaptive";
        case PresentPreference::Uncapped: return "uncapped";
    }
    return "auto";
}

bool ParsePresentPreference(std::string_view text, PresentPreference& out) {
    for (const PresentPreference candidate : {PresentPreference::Auto, PresentPreference::Vsync, PresentPreference::Adaptive,
                                              PresentPreference::Uncapped}) {
        if (text == PresentPreferenceName(candidate)) {
            out = candidate;
            return true;
        }
    }
    return false;
}

} // namespace Supersonic
