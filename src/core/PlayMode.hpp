#pragma once

#include <optional>
#include <string>

#include <entt/entt.hpp>

#include "core/Accessibility.hpp"
#include "core/SceneSerializer.hpp"
#include "core/UICanvas.hpp"

namespace Supersonic {

// Edit / Play / Paused, with the scene restored on Stop.
//
// The editor used to simulate permanently: physics ran the moment the window
// opened, so the demo cube had already fallen before you could look at it, and
// there was no way to author a scene, try it, and get your authored state back.
// The time-travel debugger existed largely as a workaround for this.
class PlayMode {
public:
    enum class State { Edit, Play, Paused };

    State GetState() const { return m_state; }
    bool IsPlaying() const { return m_state == State::Play; }
    bool IsEditing() const { return m_state == State::Edit; }
    bool IsPaused() const { return m_state == State::Paused; }

    // True while gameplay systems should run: physics, scripts, particles,
    // audio and the time-travel recorder.
    bool ShouldSimulate() const { return m_state == State::Play; }

    // Snapshots the scene in memory, then begins simulating.
    SerializationResult Play(entt::registry& registry);

    void Pause();
    void Resume();

    // Restores the snapshot taken at Play. Everything that happened during
    // play is discarded, which is the point.
    SerializationResult Stop(entt::registry& registry);

    // Advances exactly one frame while paused, for stepping through a bug.
    bool ConsumeSingleStep();
    void RequestSingleStep() { m_singleStepRequested = true; }

    bool HasSnapshot() const { return !m_snapshot.empty(); }

private:
    State m_state{State::Edit};
    std::string m_snapshot;
    // What a script may write that is in no scene and so in no snapshot (S14): the navigation switch and the player's UI scale, kept in the registry's context. Play takes
    // a copy (or notes that there was none) and Stop puts it back, so a play session ends with the settings it began with, as it ends with the scene it began with.
    std::optional<UICanvas::UINavigationSettings> m_navigationBefore;
    std::optional<UICanvas::UIScaleSettings> m_scaleBefore;
    std::optional<UICanvas::UIDirectionSettings> m_directionBefore;   // HU5
    std::optional<UICanvas::UIHudSettings> m_hudBefore;   // HK15: a layer's hide of the HUD is put back the same way
    std::optional<UICanvas::UIMultiTouchSettings> m_multiTouchBefore;   // HU14: and a second finger on the HUD
    std::optional<AccessibilitySettings> m_accessibilityBefore;   // HU10
    float m_decalDistanceBefore{0.0f};                             // the decal pool's maxDistance, which a script writes (14.19)
    bool m_singleStepRequested{false};
};

} // namespace Supersonic
