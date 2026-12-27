#include "core/PlayMode.hpp"
#include "core/AudioLedger.hpp"
#include "core/Captions.hpp"
#include "core/Decals.hpp"
#include "core/EntityIds.hpp"
#include "core/Input.hpp"
#include "core/Components.hpp"
#include "core/Log.hpp"
#include "core/ParticleSystem.hpp"
#include "core/SceneManager.hpp"
#include "core/TimeTravelDebugger.hpp"
#include "core/UIInput.hpp"

#include <iostream>
#include <utility>

namespace Supersonic {

namespace {

// A run starts and ends with no failed load on record (SceneManager::ForgetLastLoad). The manager is the one the registry publishes; a registry with none has nothing to forget.
void forgetTheLastLoad(entt::registry& registry) {
    if (SceneManager** manager = registry.ctx().find<SceneManager*>(); manager != nullptr && *manager != nullptr) (*manager)->ForgetLastLoad();
}

} // namespace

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
    // A play session starts with nothing focused (S14, stage 4).
    UIInput::ResetNavigation(registry);
    // And with every switch of hold-to-toggle off (HU10): what the editor left on is not the run's.
    Input::ResetToggles();

    // And with every emitter as a scene load makes it (X6): the editor previews an emitter in Edit mode, and a preview's pool, spawn counter and play
    // state live in the component, which the snapshot does not hold and Play restores nothing of. Only entering Play does it; a resume returned above.
    for (const entt::entity entity : registry.view<ParticleEmitterComponent>()) {
        ParticleSystem::ResetRuntime(registry.get<ParticleEmitterComponent>(entity));
    }

    // And ends with the display settings it began with. A script's setNavigation and setUiScale write the registry's context, which the snapshot does not hold, so without
    // this the editor (and the next Play, and a recording made in it) would carry the last run's navigation switch and scale. Absent stays absent.
    const auto* navigation = registry.ctx().find<UICanvas::UINavigationSettings>();
    const auto* scale = registry.ctx().find<UICanvas::UIScaleSettings>();
    m_navigationBefore = navigation != nullptr ? std::optional<UICanvas::UINavigationSettings>(*navigation) : std::nullopt;
    m_scaleBefore = scale != nullptr ? std::optional<UICanvas::UIScaleSettings>(*scale) : std::nullopt;
    const auto* direction = registry.ctx().find<UICanvas::UIDirectionSettings>();
    m_directionBefore = direction != nullptr ? std::optional<UICanvas::UIDirectionSettings>(*direction) : std::nullopt;
    const auto* hud = registry.ctx().find<UICanvas::UIHudSettings>();
    m_hudBefore = hud != nullptr ? std::optional<UICanvas::UIHudSettings>(*hud) : std::nullopt;
    const auto* multiTouch = registry.ctx().find<UICanvas::UIMultiTouchSettings>();
    m_multiTouchBefore = multiTouch != nullptr ? std::optional<UICanvas::UIMultiTouchSettings>(*multiTouch) : std::nullopt;
    const auto* accessibility = registry.ctx().find<AccessibilitySettings>();
    m_accessibilityBefore = accessibility != nullptr ? std::optional<AccessibilitySettings>(*accessibility) : std::nullopt;
    // The decals block's one setting (14.19), which lives in the pool: the pool's decals are emptied by the restore and its settings are not.
    const DecalPool* decals = DecalPool::Find(std::as_const(registry));
    m_decalDistanceBefore = decals != nullptr ? decals->settings.maxDistance : DecalSettings{}.maxDistance;

    // The answer of the last load belongs to the run it was made in (see forgetTheLastLoad): this one starts with none.
    forgetTheLastLoad(registry);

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
    Input::ResetToggles();                      // and so is what it switched on (HU10)
    registry.ctx().erase<ShownCaptions>();      // and what its sounds were saying
    forgetTheLastLoad(registry);                // and so is the load it failed (SceneManager::ForgetLastLoad)

    if (m_snapshot.empty()) {
        return { false, "No snapshot to restore; the scene is left as it is." };
    }

    const auto result = SceneSerializer::DeserializeFromString(registry, m_snapshot);
    TimeTravelDebugger::Clear();

    // The restore cleared the registry and rebuilt it: a focus handle kept in the context may name something else now (S14, stage 4).
    UIInput::ResetNavigation(registry);

    // The settings a script wrote during Play go back to what Play found (see Play). Done before the failed-restore return: they have nothing to do with the scene.
    if (m_navigationBefore) registry.ctx().insert_or_assign(*m_navigationBefore);
    else registry.ctx().erase<UICanvas::UINavigationSettings>();
    if (m_scaleBefore) registry.ctx().insert_or_assign(*m_scaleBefore);
    else registry.ctx().erase<UICanvas::UIScaleSettings>();
    if (m_directionBefore) registry.ctx().insert_or_assign(*m_directionBefore);
    else registry.ctx().erase<UICanvas::UIDirectionSettings>();
    if (m_hudBefore) registry.ctx().insert_or_assign(*m_hudBefore);
    else registry.ctx().erase<UICanvas::UIHudSettings>();
    if (m_multiTouchBefore) registry.ctx().insert_or_assign(*m_multiTouchBefore);
    else registry.ctx().erase<UICanvas::UIMultiTouchSettings>();
    registry.ctx().erase<UIInput::UIFingers>();   // a finger held a widget that has been rebuilt
    if (m_accessibilityBefore) registry.ctx().insert_or_assign(*m_accessibilityBefore);
    else registry.ctx().erase<AccessibilitySettings>();
    if (DecalPool* decals = DecalPool::Find(registry)) decals->settings.maxDistance = m_decalDistanceBefore;
    m_accessibilityBefore.reset();
    m_navigationBefore.reset();
    m_scaleBefore.reset();
    m_directionBefore.reset();
    m_hudBefore.reset();
    m_multiTouchBefore.reset();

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
