#include "core/PlayMode.hpp"
#include "core/AudioLedger.hpp"
#include "core/EntityIds.hpp"
#include "core/Input.hpp"
#include "core/Log.hpp"
#include "core/TimeTravelDebugger.hpp"

#include <iostream>

namespace Supersonic {

SerializationResult PlayMode::Play(entt::registry& registry) {
    if (m_state == State::Paused) {
        Resume();
        return { true, "Resumed." };
    }
    if (m_state == State::Play) {
        return { true, "Already playing." };
    }

    // Number whatever has no id before the snapshot, for the same reason EditHistory does:
    // Stop restores through the loader, which numbers an id-less entity, so one left alone
    // here would change under the live registry at Stop, and a recording started during Play
    // would hash its entities by index where a replay of the saved scene hashes them by id.
    // Nothing in a registry that is not in use.
    EntityIds::AssignAll(registry);

    // The snapshot is just a scene file that never touches the disk, so the
    // restore path is the same well-tested code as loading a scene.
    // At the digits that read back as the same floats, so Stop restores the scene
    // bit for bit rather than to six significant figures.
    m_snapshot = SceneSerializer::SerializeSnapshot(registry);
    if (m_snapshot.empty()) {
        return { false, "Could not snapshot the scene; not entering play mode." };
    }

    // A timeline recorded in edit mode refers to entities that are about to be
    // replaced by the snapshot's, so it would restore nothing.
    TimeTravelDebugger::Clear();

    // The sounds the edit mode's scripts and layers asked for are not the play session's (core/AudioLedger.hpp). Stop restores the
    // snapshot through the scene loader, which resets the ledger itself; Play restores nothing, so it does it here.
    AudioLedger::Reset(registry);

    m_state = State::Play;
    SUPERSONIC_LOG_INFO("PlayMode") << "Entering play mode (scene snapshotted)." << std::endl;
    return { true, "Playing. Stop restores the scene as it was." };
}

void PlayMode::Pause() {
    if (m_state == State::Play) {
        m_state = State::Paused;
        // A game held in the editor does not leave a pad shaking in somebody's hand (S12). Nothing is sent to a pad this process did not command.
        Input::StopRumble(-1);
        SUPERSONIC_LOG_INFO("PlayMode") << "Paused." << std::endl;
    }
}

void PlayMode::Resume() {
    if (m_state == State::Paused) {
        m_state = State::Play;
        SUPERSONIC_LOG_INFO("PlayMode") << "Resumed." << std::endl;
    }
}

SerializationResult PlayMode::Stop(entt::registry& registry) {
    if (m_state == State::Edit) {
        return { true, "Already in edit mode." };
    }

    m_state = State::Edit;
    m_singleStepRequested = false;
    Input::StopRumble(-1);                      // as Pause does: the play that asked for it is over (S12)

    if (m_snapshot.empty()) {
        return { false, "No snapshot to restore; the scene is left as it is." };
    }

    const auto result = SceneSerializer::DeserializeFromString(registry, m_snapshot);
    TimeTravelDebugger::Clear();

    if (!result.ok) {
        // Keep the snapshot: a failed restore should not also lose the only
        // copy of the pre-play scene.
        return { false, "Could not restore the scene: " + result.message };
    }

    m_snapshot.clear();
    SUPERSONIC_LOG_INFO("PlayMode") << "Stopped; scene restored to its pre-play state." << std::endl;
    return { true, "Stopped. Scene restored." };
}

bool PlayMode::ConsumeSingleStep() {
    if (m_state != State::Paused || !m_singleStepRequested) return false;
    m_singleStepRequested = false;
    return true;
}

} // namespace Supersonic
