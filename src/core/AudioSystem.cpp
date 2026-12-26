#include "core/Accessibility.hpp"
#include "core/Activation.hpp"
#include "core/AnimationFeedback.hpp"
#include "core/AudioClipInfo.hpp"
#include "core/AudioLedger.hpp"
#include "core/AudioMixer.hpp"
#include "core/AudioSystem.hpp"
#include "core/Captions.hpp"
#include "core/Components.hpp"
#include "core/EcsUtils.hpp"
#include "core/RandomService.hpp"
#include "core/SoundCue.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace Supersonic {

namespace {

// A column of a world matrix as a unit axis, or `fallback` when it has no direction (a zero scale) or is not a number.
glm::vec3 unitAxis(const glm::vec3& column, const glm::vec3& fallback) {
    const float length = glm::length(column);
    if (!std::isfinite(length) || !(length > 1e-6f)) return fallback;
    return column / length;
}

// Where an entity IS, composed from the LOCAL transforms of it and its ancestors, and not read from the resolved cache, which is the
// previous frame's here: AudioSystem::Update runs before the frame's transform passes (SupersonicApp.cpp: the Audio zone, then the layers,
// then ResolveWorldTransforms). A pooled source that is placed and switched on in a frame started with the volume of where it was
// parked, and one that was teleported was a frame behind a camera that is read live. The function is TransformSystem::CurrentWorldMatrix
// since X6, which the particle system needed too; it is the code that lived here, moved and not changed.
glm::mat4 currentWorldMatrix(const entt::registry& registry, entt::entity entity) {
    return TransformSystem::CurrentWorldMatrix(registry, entity);
}

// How long a LOOPING source the voice cap refused (only possible at the 256-voice ceiling, where nothing can be silenced
// to make room) waits before it asks again.
constexpr float kRefusedRetrySeconds = 0.25f;

float numberOrZero(float value) { return std::isnan(value) ? 0.0f : value; }

// Fired by EnTT just before the component is removed, so the handle is still
// readable here. Covers both registry.destroy() and registry.clear().
void onAudioSourceDestroyed(entt::registry& registry, entt::entity entity) {
    auto* slot = registry.ctx().find<AudioEngine*>();
    if (!slot || !*slot) return;

    auto& source = registry.get<AudioSourceComponent>(entity);
    if (source.voice != AudioEngine::kInvalidVoice) {
        (*slot)->Stop(source.voice);
        source.voice = AudioEngine::kInvalidVoice;
    }
}

// What a positional one-shot is heard as: the defaults of an AudioSourceComponent (inverse rolloff, a reference distance of 1.5, a
// maximum of 40, fully positional), so a footstep played from a script is heard as a source placed there would be.
AudioSpatialResult positionalSpatial(const AudioListenerPose& listener, const glm::vec3& position) {
    static const AudioSourceComponent defaults;
    return AudioSystem::ComputeSpatial(listener, position, defaults.spatialBlend, defaults.rolloff, defaults.rolloffFactor,
                                       defaults.referenceDistance, defaults.maxDistance);
}

// THE CUE REQUESTS OF THE ANIMATION GLUE (core/AnimationFeedback.hpp), once per frame: each request names a cue, a place and the counter and key its
// variation is drawn for; the cue chooses a clip, a volume and a pitch (SoundCue::Resolve, the pure function a cue source calls), and the sound is
// started from where the event fired, as a one-shot with the source defaults' distance model. A sprite request carries the TICK it fired on as its
// counter, a skeletal one is given this update's frame count (the histories' own); the key is the entity's, and the ordinal says which of the
// sounds of that cue and key and COUNTER this is (a tick's, or the frame's), so two footsteps of one tick differ and one tick's footstep is the same
// whether the frame ran one tick or five.
//
// PRESENTATION: nothing here enters AudioLedger or reaches a hash. A sound from sprite-clock state is a reaction to hashed state, heard and
// read by nothing a tick can branch on; the request queue is filled whether or not there is an engine, so the simulation does not know. A
// request whose cue is missing or has nothing that can play, or whose sound the cue refuses for its Cooldown, is dropped; a sound the engine
// does not start (no device, no clip, a full voice cap) puts the cue's memory back, as a cue source's does, so a sound nobody heard is not
// one the cue remembers. A sound from past the source defaults' maximum distance starts no voice, and the cue counts it all the same: the
// variation does not depend on where the listener stands.
void drainCueRequests(entt::registry& registry, AudioEngine& audio, const AudioListenerPose& listener) {
    PresentationCueQueue* queue = PresentationCueQueue::Find(registry);
    if (!queue) return;
    queue->played.clear();
    if (queue->requests.empty()) return;

    std::vector<PresentationCueRequest> requests;
    requests.swap(queue->requests);

    SoundCueLibrary& library = SoundCueLibrary::For(registry);
    SoundCueHistories& histories = SoundCueHistories::For(registry);
    // How many sounds of (cue, key, counter) this drain has already asked for: the n-th gets ordinal n. A sprite request's counter is the TICK it fired on, so two
    // ticks that one frame batched are each their own tick's sound 0 (a variant that depended on how many ticks a frame ran would differ at another frame rate and after a
    // hitch); every skeletal request of a drain shares the drain's one frame count, so for those `counter` is not read.
    struct Seen {
        uint64_t cue;
        uint64_t key;
        bool frameCounter;
        uint64_t counter;
        uint64_t count;
    };
    std::vector<Seen> seen;

    for (const PresentationCueRequest& request : requests) {
        const SoundCue* cue = library.Acquire(request.cue);
        if (!cue) continue;

        uint64_t ordinal = 0;
        bool found = false;
        for (Seen& entry : seen) {
            if (entry.cue == cue->id && entry.key == request.key && entry.frameCounter == request.frameCounter &&
                (request.frameCounter || entry.counter == request.counter)) {
                ordinal = entry.count++;
                found = true;
                break;
            }
        }
        if (!found) seen.push_back({cue->id, request.key, request.frameCounter, request.counter, 1});

        SoundCueHistory& history = histories.byCue[cue->id];
        const SoundCueHistory before = history;
        SoundCueRequest resolve;
        resolve.counter = request.frameCounter ? histories.frames : request.counter;
        resolve.key = request.key;
        resolve.ordinal = ordinal;
        resolve.now = histories.now;
        const SoundCueResult chosen = cue->Resolve(history, resolve);
        if (!chosen.Plays()) continue;

        const AudioSpatialResult spatial = positionalSpatial(listener, request.position);
        if (!(spatial.gain > 0.0f)) continue;

        AudioPlayParams params;
        params.volume = std::clamp(numberOrZero(chosen.volume) * spatial.gain, 0.0f, 1.0f);
        params.pitch = chosen.pitch;
        params.pan = spatial.pan;
        params.group = AudioGroups::Sfx;
        params.priority = 128;
        const std::string& clip = cue->clips[static_cast<size_t>(chosen.clip)].path;
        const AudioEngine::VoiceId voice = audio.Play(clip, params);
        if (voice == AudioEngine::kInvalidVoice) {
            history = before;
            continue;
        }
        PresentationCuePlayed played;
        played.clip = clip;
        played.voice = voice;
        played.volume = params.volume;
        played.pitch = params.pitch;
        played.pan = params.pan;
        played.counter = resolve.counter;
        queue->played.push_back(std::move(played));
    }
}

// THE ENGINE'S HALF OF THE AUDIO LEDGER (core/AudioLedger.hpp), once per frame: what the simulation asked of audio since the last
// frame, in the order it asked, becomes calls on the engine, and what the ledger's Reset left behind is stopped. This is
// presentation: nothing here is hashed or read by a tick, a Play the engine refuses (no device, no file, the voice cap) is still a
// sound the ledger says is playing, and a voice that ends on the device's clock is forgotten here without the ledger hearing of it.
void driveLedger(entt::registry& registry, AudioEngine& audio, const AudioListenerPose& listener) {
    AudioLedger* ledger = registry.ctx().find<AudioLedger>();
    if (!ledger) return;
    // An Update was handed an engine, whether or not anybody attached it to the registry: commands from now on are for it.
    ledger->SetEngineAttached(true);

    // Voices of entries a reset dropped.
    for (const uint32_t voice : ledger->TakeOrphans()) audio.Stop(voice);

    auto& voices = ledger->EngineVoices();
    for (const AudioLedger::Command& command : ledger->TakeCommands()) {
        using Kind = AudioLedger::Command::Kind;
        if (command.kind == Kind::SetGroupVolume) {
            if (command.flag) {
                // A Reset's, for an engine it could not reach: the gain the game had comes back.
                ledger->GiveBackGroup(audio, command.group);
            } else {
                // What the game had is noted before the ledger's value goes over it.
                ledger->HoldGroup(audio, command.group, command.value);
                audio.SetGroupGain(command.group, command.value, command.seconds);
            }
            continue;
        }

        if (command.kind == Kind::Play) {
            AudioPlayParams params = command.params;
            AudioLedger::EngineVoice made;
            made.volume = std::clamp(numberOr(params.volume, 0.0f), 0.0f, 1.0f);
            made.pitch = params.pitch;
            made.pan = params.pan;
            made.positional = command.positional;
            made.position = command.position;
            if (command.positional) {
                // Heard from where it is, from its first frame; its fades are not (a fade-in would be cancelled by the next frame's
                // distance, so it is not asked of the engine: the volume is what the listener hears).
                const AudioSpatialResult spatial = positionalSpatial(listener, command.position);
                params.volume = std::clamp(made.volume * spatial.gain, 0.0f, 1.0f);
                params.pan = spatial.pan;
                params.fadeInSeconds = 0.0f;
                made.pan = spatial.pan;
            }
            const AudioEngine::VoiceId voice = audio.Play(command.path, params);
            if (voice != AudioEngine::kInvalidVoice) {
                made.voice = voice;
                voices[command.handle] = made;
            }
            continue;
        }

        const auto found = voices.find(command.handle);
        if (found == voices.end()) continue;
        AudioLedger::EngineVoice& voice = found->second;
        switch (command.kind) {
        case Kind::Stop:
            if (command.seconds > 0.0f) {
                audio.StopVoiceWithFade(voice.voice, command.seconds);
                voice.stopping = true;
            } else {
                audio.Stop(voice.voice);
                voices.erase(found);
            }
            break;
        case Kind::SetVolume:
            voice.volume = command.value;
            // A positional voice's volume is set every frame below, from this and the distance.
            if (voice.positional || voice.stopping) break;
            if (command.seconds > 0.0f) audio.FadeVoice(voice.voice, command.value, command.seconds);
            else audio.SetVoiceParameters(voice.voice, voice.volume, voice.pitch, voice.pan);
            break;
        case Kind::SetPitch:
            voice.pitch = command.value;
            if (!voice.positional && !voice.stopping) audio.SetVoiceParameters(voice.voice, voice.volume, voice.pitch, voice.pan);
            break;
        case Kind::Pause:
            if (command.flag) audio.PauseVoice(voice.voice);
            else audio.ResumeVoice(voice.voice);
            break;
        case Kind::Seek:
            audio.SeekVoice(voice.voice, static_cast<double>(command.value));
            break;
        case Kind::Play:
        case Kind::SetGroupVolume:
            break;
        }
    }

    // Each frame: a voice the device finished is forgotten, and a positional one is heard from where it is now.
    for (auto it = voices.begin(); it != voices.end();) {
        AudioLedger::EngineVoice& voice = it->second;
        if (!audio.IsVoicePlaying(voice.voice)) {
            it = voices.erase(it);
            continue;
        }
        if (voice.positional && !voice.stopping) {
            const AudioSpatialResult spatial = positionalSpatial(listener, voice.position);
            voice.pan = spatial.pan;
            audio.SetVoiceParameters(voice.voice, std::clamp(voice.volume * spatial.gain, 0.0f, 1.0f), voice.pitch, voice.pan);
        }
        ++it;
    }
}

} // namespace

void AudioSystem::Attach(entt::registry& registry, AudioEngine& audio) {
    registry.ctx().insert_or_assign<AudioEngine*>(&audio);
    registry.on_destroy<AudioSourceComponent>().connect<&onAudioSourceDestroyed>();
    if (auto* ledger = registry.ctx().find<AudioLedger>()) ledger->SetEngineAttached(true);
}

void AudioSystem::Detach(entt::registry& registry) {
    registry.on_destroy<AudioSourceComponent>().disconnect<&onAudioSourceDestroyed>();
    // The ledger's voices went with the engine's, and its queue has nobody to go to.
    if (auto* ledger = registry.ctx().find<AudioLedger>()) ledger->SetEngineAttached(false);
    registry.ctx().erase<AudioEngine*>();
}

size_t AudioSystem::ReloadClip(entt::registry& registry, AudioEngine& audio,
                               const std::string& path) {
    // The engine's own record of what each voice is reading, not the
    // components'. A source whose soundFile was pointed somewhere else while a
    // LOOPING voice was running still has that voice playing the old clip -
    // Update only starts a voice, it never notices the file name changing
    // underneath one - so asking the components which of them use this path
    // would miss exactly the voice that is reading the memory about to be
    // freed.
    const std::vector<AudioEngine::VoiceId> stopped = audio.StopVoicesUsing(path);

    // Only now is nothing reading the samples.
    audio.UnloadClip(path);
    // The length the simulation's ledger learnt from this FILE goes too, even when the engine never held the clip (a script's
    // ledger voice can have asked for it first): the next ask looks at the file that changed. A length it was told (a clip a game made) stays.
    AudioClipInfo::ForgetDecoded(path);

    // A cue file is read once and kept (S27): an edited one is read again, and the sources that chose their sound from the old
    // one stop it and choose from the new when they next start (a source that had played its one sound through stays played).
    if (SoundCueLibrary* library = SoundCueLibrary::Find(registry)) library->Forget(path);

    size_t interrupted = 0;
    for (auto entity : registry.view<AudioSourceComponent>()) {
        auto& source = registry.get<AudioSourceComponent>(entity);

        if (source.voice != AudioEngine::kInvalidVoice &&
            std::find(stopped.begin(), stopped.end(), source.voice) != stopped.end()) {
            // Handles are never reused, so a stale one is not dangerous - it is
            // WORSE than dangerous, it is quiet. A looping source holding one
            // never satisfies needsVoice, so it would simply never be heard
            // again and nothing would say why.
            source.voice = AudioEngine::kInvalidVoice;
            ++interrupted;
        }

        // A source that gave up on a file that would not load has to be allowed
        // to try again. Somebody fixing that file is precisely the event this
        // is reacting to, and without this the retry never happens.
        if (source.soundFile == path) source.failedToLoad = false;

        // The same for a source with a cue: the cue's own file, or the clip it chose from. A cue named by the path is not the one
        // the source chose its sound from any more, and a voice of the old one is stopped.
        if (!source.cue.empty() && (source.cue == path || source.cueClip == path)) source.failedToLoad = false;
        if (!source.cue.empty() && source.cue == path) {
            if (source.voice != AudioEngine::kInvalidVoice) {
                audio.Stop(source.voice);
                source.voice = AudioEngine::kInvalidVoice;
                ++interrupted;
            }
            source.cueResolved.clear();
        }
    }

    return interrupted;
}

AudioListenerPose AudioSystem::FindListener(entt::registry& registry) {
    AudioListenerPose pose;

    // The first ACTIVE primary listener that has somewhere to be. A listener switched off in the hierarchy does not hear
    // (core/Activation.hpp), a non-primary one is not the listener, and an entity with the component and no transform has
    // no position to hear from.
    const bool anyInactive = Activation::Any(registry);
    for (const entt::entity entity : registry.view<AudioListenerComponent>()) {
        const AudioListenerComponent& listener = registry.get<AudioListenerComponent>(entity);
        if (!listener.isPrimary) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        if (!registry.all_of<TransformComponent>(entity) && !registry.all_of<WorldTransformComponent>(entity)) continue;

        // Where the listener is now (see currentWorldMatrix: the resolved cache is last frame's), so a source and a listener
        // made or moved this frame are both where they are.
        const glm::mat4 world = currentWorldMatrix(registry, entity);
        pose.position = glm::vec3(world[3]);
        pose.right = unitAxis(glm::vec3(world[0]), pose.right);
        pose.forward = -unitAxis(glm::vec3(world[2]), -pose.forward);
        pose.space = listener.space;
        return pose;
    }

    // No listener: the scene's primary camera, with its own position and right axis exactly as the engine always read them.
    if (const entt::entity camEntity = FindPrimaryCamera(registry); camEntity != entt::null) {
        const CameraComponent& camera = registry.get<CameraComponent>(camEntity);
        pose.position = camera.position;
        pose.right = camera.right;
        pose.forward = camera.front;
    }
    return pose;
}

AudioSpatialResult AudioSystem::ComputeSpatial(const AudioListenerPose& listener, const glm::vec3& sourcePosition, float spatialBlend,
                                               AudioRolloff rolloff, float rolloffFactor, float referenceDistance, float maxDistance,
                                               float lowPassAtMaxHz) {
    const AudioSpatialResult silent{0.0f, 0.0f};

    glm::vec3 toSource = sourcePosition - listener.position;
    glm::vec3 right = listener.right;
    switch (listener.space) {
    case ListenerSpace::Spatial3D:
        break;
    case ListenerSpace::PlaneXY:
        // A 2D game in the XY plane: depth is not distance, and the listener's right axis is the part of it that lies in
        // the plane (an axis that points across the plane has none, and is the default axis).
        toSource.z = 0.0f;
        right = unitAxis(glm::vec3(right.x, right.y, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f));
        break;
    case ListenerSpace::PlaneXZ:
        toSource.y = 0.0f;
        right = unitAxis(glm::vec3(right.x, 0.0f, right.z), glm::vec3(1.0f, 0.0f, 0.0f));
        break;
    }

    // A source that is not anywhere (a NaN, an infinity) is not heard, and is never a NaN handed to a voice.
    const float distance = glm::length(toSource);
    if (!std::isfinite(distance)) return silent;

    float reference = std::max(numberOr(referenceDistance, 0.0f), 1e-4f);
    const float maximum = numberOr(maxDistance, 0.0f);
    const float factor = std::max(numberOr(rolloffFactor, 1.0f), 0.0f);
    // maxDistance is where the sound is silent. The Inspector lets the reference distance go past it (the two sliders are
    // independent), which left full volume out to the reference and then a step to 0: the click the tail band is there to
    // remove, and a source heard beyond its own maximum. A reference at or past a maximum that exists is read as 0.9 of it, so
    // the fall happens inside the range the author gave. (A maximum of 0, or a NaN, has no range at all: silence beyond the
    // reference distance, as it always was.)
    if (maximum > 0.0f && reference >= maximum) reference = 0.9f * maximum;

    // What each model says at this distance, between the reference distance (full volume) and maxDistance (silent).
    float attenuation = 1.0f;
    if (distance > reference) {
        if (distance >= maximum) {
            attenuation = 0.0f;
        } else {
            // maximum > distance > reference here, so every division below is by a positive number.
            switch (rolloff) {
            case AudioRolloff::Inverse:
                attenuation = reference / (reference + factor * (distance - reference));
                break;
            case AudioRolloff::Linear:
                attenuation = 1.0f - factor * (distance - reference) / (maximum - reference);
                break;
            case AudioRolloff::Logarithmic:
                attenuation = 1.0f - std::log(1.0f + factor * (distance - reference) / reference) / std::log(maximum / reference);
                break;
            case AudioRolloff::None:
                break;
            }
            // THE TAIL BAND. Inverse distance is still 0.0375 a hair inside maxDistance and then exactly 0 at it, which is
            // a click as a source walks out of range; so for the last tenth (or from the reference distance, if that is
            // later) every model also falls on a straight line to 0 at maxDistance.
            const float fadeStart = std::max(reference, 0.9f * maximum);
            if (distance > fadeStart) attenuation *= (maximum - distance) / (maximum - fadeStart);
            // An infinite factor and an infinite maximum divide infinity by infinity; the std::clamp of a NaN is a NaN. A
            // curve that is not a number is a sound that has fallen away entirely, never a NaN handed to a voice.
            attenuation = std::isfinite(attenuation) ? std::clamp(attenuation, 0.0f, 1.0f) : 0.0f;
        }
    }

    // The blend: 0 is the source as authored (unattenuated, centred), 1 is fully positional. A blend that is not a number is
    // positional, which is what a source authored before the field existed is.
    const float blend = std::clamp(numberOr(spatialBlend, 1.0f), 0.0f, 1.0f);

    // Pan from the component of the direction to the source along the listener's right axis, so turning the listener moves
    // the sound between speakers.
    float pan = 0.0f;
    if (distance > 0.0001f) pan = glm::dot(toSource / distance, right);
    if (!std::isfinite(pan)) pan = 0.0f;

    AudioSpatialResult result;
    result.gain = std::clamp(1.0f - blend + blend * attenuation, 0.0f, 1.0f);
    result.pan = std::clamp(pan * blend, -1.0f, 1.0f);

    // THE DISTANCE RULE (HK18). The low-pass closes from the open cutoff at the reference distance to `lowPassAtMaxHz` at the maximum,
    // halfway in octaves halfway there, along the range the gain uses (a reference past the maximum is read the same way, and a range of
    // nothing has no rule); a partly positional source is partly muffled, and one that is not positional not at all.
    const float closedAt = numberOr(lowPassAtMaxHz, 0.0f);
    if (closedAt > 0.0f && closedAt < AudioLowPass::kOpenHz && maximum > reference && distance > reference) {
        const float travelled = std::min((distance - reference) / (maximum - reference), 1.0f) * blend;
        if (travelled > 0.0f) {
            result.lowPassHz = AudioLowPass::kOpenHz * std::pow(std::max(closedAt, AudioLowPass::kMinHz) / AudioLowPass::kOpenHz, travelled);
        }
    }
    return result;
}

bool AudioSystem::ShouldSound(const entt::registry& registry, entt::entity entity, const AudioSourceComponent& source,
                              bool anyInactive) {
    if (!source.isPlaying) return false;
    return !anyInactive || Activation::IsActive(registry, entity);
}

void AudioSystem::Update(entt::registry& registry, AudioEngine& audio, float deltaTime) {
    // A headless engine has no device to pull frames from it, so the frame's delta is how much sound goes by: the
    // voices of the last frame are rendered before this frame touches them, as a device's thread would have done
    // while the frame was being made (AudioEngine::PumpHeadlessFor carries the fraction of a frame).
    if (audio.AutoPumps()) audio.PumpHeadlessFor(static_cast<double>(deltaTime));

    // The cues' clock and frame count (S27: presentation seconds and frames, what Cooldown and the variation's counter read), only
    // for a registry whose cues have begun to sound: a registry with no cue source never makes the histories.
    if (SoundCueHistories* histories = SoundCueHistories::Find(registry)) {
        if (std::isfinite(deltaTime) && deltaTime > 0.0f) histories->now += static_cast<double>(deltaTime);
        ++histories->frames;
    }

    // Where the sources are heard from: the primary AudioListener, else the primary camera (FindListener).
    const AudioListenerPose listener = FindListener(registry);

    const bool anyInactive = Activation::Any(registry);

    for (auto entity : registry.view<TransformComponent, AudioSourceComponent>()) {
        auto& source = registry.get<AudioSourceComponent>(entity);

        // AUDIO IS A REACTION, NOT A SKIP: a source on a switched-off entity is treated as not playing, so the branch
        // below stops its voice and forgets it. A plain skip would leave it sounding. The authored `isPlaying` is not
        // touched, so the source starts again when the entity does.
        if (!ShouldSound(registry, entity, source, anyInactive)) {
            if (source.voice != AudioEngine::kInvalidVoice) {
                audio.Stop(source.voice);
                source.voice = AudioEngine::kInvalidVoice;
            }
            // Switched off (or told not to play) and on again, a source that had played through plays again.
            source.finishedFile.clear();
            source.finishedCue.clear();
            source.retryAfter = 0.0f;
            continue;
        }

        // A source with a cue (S27) sounds the clip its cue chooses, each time it starts, and `soundFile` is not read; one with
        // none is exactly the source it was. Every line below that differs for a cue is under this flag.
        const bool usesCue = !source.cue.empty();
        if (!usesCue) {
            // Nothing of a cue is kept by a source that has none: pointed at a cue again, it chooses afresh.
            source.cueResolved.clear();
            source.cueClip.clear();
            source.cueVolume = 1.0f;
            source.cuePitch = 1.0f;
        } else {
            source.finishedFile.clear();
        }

        // A refused looping source counts its wait down on the frame's delta, whatever else this frame does with it.
        if (source.retryAfter > 0.0f) source.retryAfter = std::max(0.0f, source.retryAfter - std::max(0.0f, numberOrZero(deltaTime)));

        // A NON-LOOPING SOURCE PLAYS ONCE. Its voice is over when it has rendered its last frame, and also when the voice
        // cap took its place (which reads the same: there is nothing left to hear). It used to restart for ever, because a
        // finished voice made `needsVoice` true on the next frame.
        if (!source.loop && source.voice != AudioEngine::kInvalidVoice && !audio.IsVoicePlaying(source.voice)) {
            // The file the voice READ, if the engine still knows (it forgets a voice the cap took, and a reaped one), so a
            // soundFile changed on the very frame the voice ended is not mistaken for the file that played.
            const std::string& read = audio.PathOf(source.voice);
            if (usesCue) {
                // The cue the voice's clip was chosen from, so a cue changed on the very frame the voice ended is not mistaken
                // for the one that sounded.
                source.finishedCue = source.cueResolved;
            } else {
                source.finishedFile = read.empty() ? source.soundFile : read;
            }
            audio.Stop(source.voice);
            source.voice = AudioEngine::kInvalidVoice;
        }
        if (source.loop || source.finishedFile != source.soundFile) source.finishedFile.clear();
        if (source.loop || source.finishedCue != source.cue) source.finishedCue.clear();
        if (!source.loop && !source.finishedFile.empty()) continue;   // played through, and the file is still the one it played
        if (!source.loop && !source.finishedCue.empty()) continue;    // the same, for the cue

        // Start, or replace a voice that is reading the wrong file.
        //
        // That last case used to be missing, and it was invisible in the only way that matters: this function STARTS a
        // voice and then never looks at soundFile again, so changing the file on a LOOPING source did nothing at all - not
        // an error, not a fallback, just the old sound continuing - until somebody toggled Playing off and on. A
        // non-looping source hid it, because the voice ends and the next one reads the new name.
        //
        // Asked of the ENGINE, which records what each voice is reading, rather than of the component, which only records
        // what it asks for.
        //
        // A cue source reads the clip its cue chose (`cueClip`) and the cue it chose it from, so a source pointed at another cue
        // starts a sound of that one, and a looping one whose voice the engine no longer knows starts again.
        const bool needsVoice = source.voice == AudioEngine::kInvalidVoice ||
                                (usesCue ? (source.cueResolved != source.cue || audio.PathOf(source.voice) != source.cueClip)
                                         : audio.PathOf(source.voice) != source.soundFile);

        // From where the source IS in the world, not from its local position (a source under a moved parent is heard there) and
        // not from where the last transform pass left it (a source moved this frame is heard there this frame).
        const glm::vec3 sourcePosition = glm::vec3(currentWorldMatrix(registry, entity)[3]);
        const AudioSpatialResult spatial = ComputeSpatial(listener, sourcePosition, source.spatialBlend, source.rolloff, source.rolloffFactor,
                                                          source.referenceDistance, source.maxDistance, source.lowPassAtMaxHz);
        // The cue's multipliers are the ones its sound was given when it started (1 for a source with no cue, and nothing is
        // multiplied then: the expression is the one it always was).
        const auto volumeFor = [&](float cueVolume) {
            return usesCue ? std::clamp(source.volume * cueVolume * spatial.gain, 0.0f, 1.0f)
                           : std::clamp(source.volume * spatial.gain, 0.0f, 1.0f);
        };
        const float volume = volumeFor(source.cueVolume);
        const float pan = spatial.pan;

        if (needsVoice) {
            if (source.voice != AudioEngine::kInvalidVoice) {
                audio.Stop(source.voice);
                source.voice = AudioEngine::kInvalidVoice;
            }
            // A looping source the cap refused is waiting out its quarter second.
            if (source.failedToLoad || source.retryAfter > 0.0f) continue;

            // What to play, how loud and how high: the source's file as it is, or what the cue says this time.
            const std::string* playFile = &source.soundFile;
            float startVolume = volume;
            float startPitch = source.pitch;
            SoundCueHistory* cueHistory = nullptr;
            SoundCueHistory cueHistoryBefore;
            const SoundCue* cue = nullptr;
            SoundCueResult chosen;
            if (usesCue) {
                cue = SoundCueLibrary::For(registry).Acquire(source.cue);
                if (!cue) {
                    // Missing, or not a cue (the library said why, once): remembered so it is not read every frame, as a clip is.
                    source.failedToLoad = true;
                    continue;
                }
                SoundCueHistories& histories = SoundCueHistories::For(registry);
                cueHistory = &histories.byCue[cue->id];
                cueHistoryBefore = *cueHistory;
                SoundCueRequest request;
                request.counter = histories.frames;
                request.key = RandomService::EntitySalt(registry, entity);
                request.ordinal = source.cueStarts;
                request.now = histories.now;
                chosen = cue->Resolve(*cueHistory, request);
                if (chosen.outcome == SoundCueOutcome::Empty) {
                    // Nothing in it can play: a cue edited into having a clip is read again when it is forgotten (ReloadClip).
                    source.failedToLoad = true;
                    continue;
                }
                if (chosen.outcome == SoundCueOutcome::Cooldown) {
                    // The cue sounded a moment ago. A loop asks again soon, as for a full cap; a one-shot is over, as one the cap
                    // took the place of is.
                    if (source.loop) source.retryAfter = kRefusedRetrySeconds;
                    else source.finishedCue = source.cue;
                    continue;
                }
                playFile = &cue->clips[static_cast<size_t>(chosen.clip)].path;
                startVolume = volumeFor(chosen.volume);
                startPitch = source.pitch * chosen.pitch;
            }

            AudioPlayParams params;
            params.loop = source.loop;
            params.volume = startVolume;
            params.pitch = startPitch;
            params.pan = pan;
            const uint8_t group = audio.GroupByName(source.group);
            params.group = group == AudioGroups::Invalid ? AudioGroups::Sfx : group;
            params.priority = source.priority;
            params.lowPassHz = spatial.lowPassHz;
            source.lowPassDriven = source.lowPassAtMaxHz > 0.0f;
            AudioPlayStatus status = AudioPlayStatus::Started;
            source.voice = audio.Play(*playFile, params, &status);
            if (source.voice == AudioEngine::kInvalidVoice) {
                // A sound nobody heard is not one the cue remembers (its Cooldown, its shuffle position): the history goes back.
                if (cueHistory) *cueHistory = cueHistoryBefore;
                switch (status) {
                case AudioPlayStatus::Refused:
                    // The cap is full, which is true for a moment and says nothing about the file. A loop tries again soon;
                    // a one-shot that could not be made room for is over, as one the cap took the place of is.
                    if (source.loop) source.retryAfter = kRefusedRetrySeconds;
                    else if (usesCue) source.finishedCue = source.cue;
                    else source.finishedFile = source.soundFile;
                    break;
                default:
                    // No device, or a file that is missing or will not decode: remember it so it is not retried every
                    // single frame (ReloadClip and the inspector's Retry clear it). A cue source keeps WHICH clip it was, so that
                    // ReloadClip of that file is what lets it try again.
                    source.failedToLoad = true;
                    if (usesCue) source.cueClip = *playFile;
                    break;
                }
                continue;
            }
            if (usesCue) {
                source.cueClip = *playFile;
                source.cueResolved = source.cue;
                source.cueVolume = chosen.volume;
                source.cuePitch = chosen.pitch;
                ++source.cueStarts;
            }
            // The voice has this frame's volume and pan from its first frame; there is nothing more to set.
            continue;
        }

        // The loop flag, group and priority are fixed when a voice starts, and a component can be edited while it plays: the
        // voice is told every frame, and the engine passes it on only when one of the three has changed.
        const uint8_t group = audio.GroupByName(source.group);
        audio.SetVoiceMode(source.voice, source.loop, group == AudioGroups::Invalid ? AudioGroups::Sfx : group, source.priority);
        audio.SetVoiceParameters(source.voice, volume, usesCue ? source.pitch * source.cuePitch : source.pitch, pan);
        // The distance rule's cutoff (HK18), and the one call that opens the voice again when the rule is taken off. A source without
        // the rule is not told anything, so a game's own cutoff on its voice stays.
        if (source.lowPassAtMaxHz > 0.0f || source.lowPassDriven) {
            audio.SetVoiceLowPass(source.voice, spatial.lowPassHz);
            source.lowPassDriven = source.lowPassAtMaxHz > 0.0f;
        }
    }

    // What the simulation asked of audio through the ledger, as engine calls (a no-op for a registry with no ledger).
    driveLedger(registry, audio, listener);

    // What the animation events asked for (S27): cues played from where they fired (a no-op for a registry with no queue).
    drainCueRequests(registry, audio, listener);

    // AFTER the component pass, and this is the engine's only per-frame audio
    // housekeeping, so it is the only place a fire-and-forget voice can be
    // freed at all. See AudioEngine::ReapFinishedVoices.
    //
    // After rather than before, so a voice started by the loop above cannot be
    // considered by the same Update that created it. It would survive either
    // way - Play submits its buffer and starts it before returning - but "the
    // frame that starts a sound never reaps it" is a property worth having
    // without depending on a backend detail.
    //
    // A component's own finished non-looping voice may be freed here, and that
    // changes nothing: the next Update finds PathOf empty, which is already how
    // it decides to restart one.
    audio.ReapFinishedVoices();

    // CAPTIONS (HU10, core/Captions.hpp): what the voices that are being heard say, for UISystem::Render to draw. Only for a player who turned them on; turned off,
    // what was shown is taken down. Presentation only, on the frame: nothing here is read by a tick.
    if (Accessibility::Of(registry).captions) {
        std::vector<CaptionVoice> heard;
        for (AudioEngine::PlayingVoice& voice : audio.PlayingVoices()) heard.push_back(CaptionVoice{voice.voice, std::move(voice.path), voice.position});
        const CaptionTracks* tracks = registry.ctx().find<CaptionTracks>();
        registry.ctx().insert_or_assign(ShownCaptions{tracks != nullptr ? Captions::Lines(*tracks, std::move(heard)) : std::vector<std::string>{}});
    } else if (ShownCaptions* shown = registry.ctx().find<ShownCaptions>()) {
        shown->keys.clear();
    }
}

} // namespace Supersonic
