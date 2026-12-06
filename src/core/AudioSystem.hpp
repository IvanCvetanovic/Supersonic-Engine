#pragma once

#include <entt/entt.hpp>

#include <string>

#include "core/AudioEngine.hpp"
#include "core/Components.hpp"

namespace Supersonic {

class AudioSystem {
public:
    // Hooks entity destruction so a voice cannot outlive the component holding
    // its handle. Sources default to looping, so without this, deleting an
    // entity (or loading a scene, which clears the whole registry) left an
    // infinitely-looping voice playing until the process exited.
    static void Attach(entt::registry& registry, AudioEngine& audio);
    static void Detach(entt::registry& registry);

    // Drives real voices on the supplied device. The computed spatial volume
    // used to be discarded with (void)attenuatedVolume, so nothing could ever
    // be heard.
    static void Update(entt::registry& registry, AudioEngine& audio, float deltaTime);

    // Whether a source should be sounding this frame: authored to play AND its entity switched on in the hierarchy
    // (core/Activation.hpp). `anyInactive` is Activation::Any(registry), read once by the caller for the whole pass.
    // Audio is the one system that REACTS to the flag instead of skipping: a source that should not sound has its voice
    // stopped and forgotten by Update, where a plain skip would have left it sounding. The decision is its own function
    // so a machine with no audio device, which cannot start a voice to watch stop, can still hold it.
    static bool ShouldSound(const entt::registry& registry, entt::entity entity, const AudioSourceComponent& source,
                            bool anyInactive);

    // Re-reads a .wav that changed on disk, and restarts whatever was playing
    // it. Returns how many sources were interrupted.
    //
    // The order inside is the whole thing and it is not negotiable: stop the
    // voices, THEN drop the clip, THEN clear the handles the components are
    // holding. Dropping first frees a sample buffer an audio thread is reading;
    // clearing the handles first loses the ids needed to stop those voices, and
    // they would play the old sound until the scene closed.
    static size_t ReloadClip(entt::registry& registry, AudioEngine& audio,
                             const std::string& path);
};

} // namespace Supersonic
