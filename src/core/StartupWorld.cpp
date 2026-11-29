#include "core/StartupWorld.hpp"

#include "core/Log.hpp"
#include "core/PlayMode.hpp"
#include "core/SceneManager.hpp"
#include "core/SceneSerializer.hpp"

#include <entt/entt.hpp>

#include <iostream>

namespace Supersonic {

// MOVED out of the SupersonicApp constructor (HU17, C5), with its comments and its log lines: the block that ran between `startupScene` and the
// recording session's SetUp. The statements are the constructor's, in its order; what changed is only what a move forces (`m_registry`,
// `m_sceneManager` and `m_playMode` are the arguments of the same names without the prefix, `m_manifest.isGame || !m_options.scenePath.empty()` is
// `hasSceneOrIsGame`), and what the function adds: the result, and the three statements that fill it in.
StartupWorldResult LoadStartupWorld(entt::registry& registry, SceneManager& sceneManager, PlayMode& playMode,
                                    const std::string& startupScene, bool hasSceneOrIsGame) {
    StartupWorldResult result;
    if (hasSceneOrIsGame) {
        result.attempted = true;
        // A game whose world comes from a LAYER has no scene file, and that is
        // a legitimate shape rather than a misconfiguration - Wolf Brigade
        // builds its board out of a simulation, not out of entities somebody
        // placed. Asking the serializer to open "" logged a parse failure and
        // an alarming line about falling back, on the startup path of a game
        // that was working correctly.
        const bool hasScene = !startupScene.empty();
        SerializationResult loaded{true, "No startup scene; the game builds its own world."};
        if (hasScene) loaded = SceneSerializer::Deserialize(registry, startupScene);
        SUPERSONIC_LOG_INFO("SupersonicApp") << loaded.message << std::endl;
        if (!loaded.ok) {
            SUPERSONIC_LOG_ERROR("SupersonicApp") << "Falling back to the built-in scene." << std::endl;
        } else if (hasScene) {
            // So the manager names the scene that is actually open. Otherwise
            // Save would write it over the default scene's file.
            sceneManager.AdoptLoaded(startupScene);
        }

        // Straight into Play: a game has no edit mode to be in, and without
        // this nothing would move, no script would run and no sound would play.
        const auto started = playMode.Play(registry);
        if (!started.ok) {
            SUPERSONIC_LOG_ERROR("SupersonicApp") << started.message << std::endl;
        }
        result.loaded = loaded;
        result.started = started;
    }
    return result;
}

} // namespace Supersonic
