#pragma once

#include <entt/entt.hpp>

#include <string>

#include "core/AudioEngine.hpp"
#include "core/Components.hpp"

namespace Supersonic {

// Where the listener is and which way it faces, in WORLD space, plus the space it hears in (S10).
struct AudioListenerPose {
    glm::vec3 position{0.0f};
    glm::vec3 right{1.0f, 0.0f, 0.0f};
    glm::vec3 forward{0.0f, 0.0f, -1.0f};
    ListenerSpace space{ListenerSpace::Spatial3D};
};

// What a source is heard as: a multiplier on the source's own volume (1 is as authored, 0 is silent) and a pan in [-1, 1].
struct AudioSpatialResult {
    float gain{1.0f};
    float pan{0.0f};
    // The low-pass cutoff the distance rule asks for, in hertz; 0 is no filter (AudioSourceComponent::lowPassAtMaxHz).
    float lowPassHz{0.0f};
};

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

    // THE LISTENER (S10). The first ACTIVE AudioListenerComponent that is primary and whose entity has a
    // TransformComponent or a WorldTransformComponent: its position is column 3 of its world matrix (composed from the local
    // transforms of it and its ancestors as they are NOW, not read from the resolved cache, which is the previous frame's: Update
    // runs before the frame's transform passes), its right axis the
    // normalised column 0 and its forward axis minus the normalised column 2 (a zero-length or non-finite axis is the
    // default axis, so a scaled or degenerate listener makes no NaN), and its `space` is the component's. With none: the
    // scene's primary camera (FindPrimaryCamera, which falls back to the first active camera), with the camera's own
    // position and right axis and the 3D space; with no camera either, the origin looking down -Z.
    static AudioListenerPose FindListener(entt::registry& registry);

    // What one source is heard as from `listener`: PURE (no registry, no engine), shared with positional one-shots.
    //  - distance is to the listener in 3D, or in the plane for PlaneXY (z dropped) and PlaneXZ (y dropped), where the
    //    listener's right axis is projected onto the plane too (an axis lying across the plane is the default axis);
    //  - `rolloff` gives the attenuation: Inverse ref / (ref + factor * (d - ref)), Linear 1 - factor * (d - ref) /
    //    (max - ref), Logarithmic 1 - ln(1 + factor * (d - ref) / ref) / ln(max / ref), None 1; 1 inside the reference
    //    distance for all of them, and from fadeStart = max(ref, 0.9 * max) the gain is also multiplied by
    //    (max - d) / (max - fadeStart), so it is exactly 0 at maxDistance and continuous everywhere. A maxDistance that is
    //    above 0 and not above the reference distance is where the sound ends, so the reference is read as 0.9 of it (full
    //    volume, then the fall, inside the range; a maximum of 0 or NaN is silence beyond the reference, as it always was),
    //    and a curve that is not a number (an infinite factor over an infinite range) is silence, never a NaN;
    //  - `spatialBlend` (0 to 1) mixes the source's own volume with the attenuated one: gain = 1 - blend + blend * attenuation,
    //    and the pan is scaled by it, so 0 is a sound that is the same wherever it is and 1 is fully positional;
    //  - the pan is the direction to the source dotted with the listener's right axis, 0 when the source is on the listener;
    //  - a source position that is not a number is silent and centred (never NaN).
    static AudioSpatialResult ComputeSpatial(const AudioListenerPose& listener, const glm::vec3& sourcePosition, float spatialBlend,
                                             AudioRolloff rolloff, float rolloffFactor, float referenceDistance, float maxDistance,
                                             float lowPassAtMaxHz = 0.0f);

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
