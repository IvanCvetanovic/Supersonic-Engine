// The Time-Travel Rewind Debugger's editor panel. A translation unit of its own, on purpose: core/TimeTravelDebugger.cpp is linked into every program that steps a simulation (PlayMode::Clear
// calls TimeTravelDebugger::Clear), and a panel beside it pulled the whole ImGui core into the headless ones. tools/verify-headless-link.sh holds that no headless program defines an ImGui:: symbol.

#include "core/TimeTravelDebugger.hpp"
#include "core/Log.hpp"
#include "imgui.h"

#include <iostream>

namespace Supersonic {

void TimeTravelDebugger::RenderImGuiPanel(entt::registry& registry) {
    ImGui::Begin("Time-Travel Rewind Debugger");

    if (s_history.empty()) {
        ImGui::TextDisabled("Recording timeline...");
        ImGui::End();
        return;
    }

    ImGui::Text("Recorded Frames: %zu / %zu", s_history.size(), MAX_HISTORY_FRAMES);

    if (ImGui::Checkbox("Pause & Rewind Timeline", &s_isRewinding)) {
        if (s_isRewinding) {
            SUPERSONIC_LOG_INFO("TimeTravelDebugger") << "Paused simulation, timeline scrubbing enabled." << std::endl;
        } else {
            SUPERSONIC_LOG_INFO("TimeTravelDebugger") << "Resumed from frame " << s_currentFrameIndex
                      << "; discarding " << (s_history.size() - s_currentFrameIndex - 1)
                      << " superseded frames." << std::endl;
        }
    }

    if (s_isRewinding) {
        int currentIndex = static_cast<int>(s_currentFrameIndex);
        const int maxIndex = static_cast<int>(s_history.size() - 1);

        if (ImGui::SliderInt("Frame Timeline", &currentIndex, 0, maxIndex)) {
            RestoreFrame(registry, static_cast<size_t>(currentIndex));
        }

        if (ImGui::Button("<< Step Back")) {
            if (s_currentFrameIndex > 0) RestoreFrame(registry, s_currentFrameIndex - 1);
        }
        ImGui::SameLine();
        if (ImGui::Button("Step Forward >>")) {
            if (s_currentFrameIndex + 1 < s_history.size()) RestoreFrame(registry, s_currentFrameIndex + 1);
        }

        ImGui::Text("Frame time: %.2fs", static_cast<double>(s_history[s_currentFrameIndex].timeStamp));

        // The restore used to be guarded per entity with no else branch, so a
        // timeline recorded before a scene load appeared fully functional while
        // restoring nothing at all.
        const size_t recordedHere = s_history[s_currentFrameIndex].entityStates.size();
        if (s_lastRestoreCount == 0 && recordedHere > 0) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.40f, 1.0f),
                               "Timeline does not match the current scene.");
            ImGui::TextDisabled("Recorded entities no longer exist. Clear to start over.");
        } else {
            ImGui::TextDisabled("Restored %zu / %zu entities.", s_lastRestoreCount, recordedHere);
        }

        if (ImGui::Button("Clear Timeline")) {
            Clear();
        }
    }

    ImGui::End();
}

} // namespace Supersonic
