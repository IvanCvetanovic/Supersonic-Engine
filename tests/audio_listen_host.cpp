// A listening pass for the voice transport of card S11, which no suite can hear: a looping sound that is paused, resumed, sought, faded down and up, given a loop
// inside the clip, stopped with a fade, with a line printed for every action and the position the voice reported at it.
//
//   audio_listen_host <file> [--headless]
//   audio_listen_host battle [--headless] [--ceiling <x>] [--limiter-release <s>] [--depth <x>] [--attack <s>] [--hold <s>] [--duck-release <s>] [speech [music]]
//   audio_listen_host stream <file.ogg|mp3|flac> [--headless] [--whole] [--seconds <s>]
//   audio_listen_host walk [--headless] [--lowpass <hz>] [file]
//
// `walk` (card HK18) is for muffling with distance: a looping clatter (or `file`) starts beside the listener, walks 35 m away and comes back, twice, over 12 s each
// time, the first time only quieter (no filter) and the second time with AudioSourceComponent::lowPassAtMaxHz (800 unless `--lowpass`). A line a second says the
// distance and the cutoff (and, headless, the loudness of what was rendered). The question for the ears is whether the second one sounds FAR and not only quiet.
//
// `stream` (card HK19) loops a long track streamed from its file for ten minutes (or `--seconds`), says how long the Play took and how much the engine holds
// decoded, and prints the position and the count of underruns every 30 s. `--whole` plays it decoded whole instead, for the two numbers to compare. Exit 1
// if a block found nothing decoded or the voice stopped.
//
// `battle` (card HK17) is for the duck rule and the master limiter: four stretches, each with a line of what the engine counted in it.
//    1. forty overlapping one-shots that sum far past full scale, the limiter OFF: the mix is cut (listen for the harshness);
//    2. the same, the limiter ON (ceiling 1.0, release 0.05 s unless given): no cut; listen for a dip in loudness, and for pumping;
//    3. a speech line over a music loop, no duck rule;
//    4. the same with a rule: music to 0.35 under the Voice group, attack 0.1 s, hold 0.3 s, release 0.8 s unless given.
// Its clips are made here (a burst, a three-note loop and syllables of a buzz) unless a speech file and a music file are given.
//
// On a machine with an audio output it plays through the device in real time (the actions come at fixed seconds, below); the person at the keyboard listens for what each
// line says should happen. With --headless there is no device and no waiting: the same sequence runs on the engine's own mixer, pumped by hand, and prints the same lines
// (which is how the cloud ran it, to show the program does what it says; it heard nothing). Without a device and without --headless it exits 77 (NOT CHECKED) and says so.
//
//    t =  0.0  the voice starts looping at volume 0.8
//    t =  1.5  PauseVoice:   it fades to silence over 128 frames (2.7 ms) and stops; nothing clicks, and the position stands still
//    t =  2.5  ResumeVoice:  it comes back from the same place, not from the start
//    t =  3.5  SeekVoice(0): a hard cut to the start (the one call that is allowed to be heard)
//    t =  4.5  FadeVoice(0.15, 0.6 s, linear): quieter
//    t =  5.5  FadeVoice(0.8, 0.6 s, equal power): back up, on the square root's curve, which sounds even where a linear one dips
//    t =  6.5  SetVoiceLoopPoints(a quarter of the clip, a half of it): from here the voice plays that part over and over (a clip under a second has none)
//    t =  9.0  StopVoiceWithFade(0.8 s): fades out and ends; Finished arrives
//
// The numbers it prints are the engine's own (VoicePositionSeconds, PollEvents); what the ears add is the absence of clicks and the sense of the curves.
// Built with the suites and not one: the person at the keyboard runs it (docs/planning/2026-12-12-s11-local-handoff.md, step 6).

#include "core/AudioEngine.hpp"
#include "core/AudioSystem.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <thread>
#include <vector>

using namespace Supersonic;

namespace {

struct BattleOptions {
    std::string speechFile;
    std::string musicFile;
    float ceiling{1.0f};
    float limiterRelease{0.05f};
    AudioDuckRule duck{};   // depth 0.35, attack 0.1 s, hold 0.3 s, release 0.8 s
};

// A mono float clip at 48 kHz made of `value(t)` for t in seconds.
template <typename F>
AudioClip generated(double seconds, F value) {
    AudioClip clip;
    clip.channels = 1;
    clip.sampleRate = 48000;
    clip.bitsPerSample = 32;
    const auto frames = static_cast<size_t>(seconds * 48000.0);
    clip.pcm.resize(frames * sizeof(float));
    for (size_t i = 0; i < frames; ++i) {
        const float sample = value(static_cast<double>(i) / 48000.0);
        std::memcpy(clip.pcm.data() + i * sizeof(float), &sample, sizeof(sample));
    }
    return clip;
}

constexpr double kTau = 6.283185307179586;

// Waits (a device) or pumps (headless) for `ms`, ten at a time.
void pass(AudioEngine& engine, bool headless, int ms) {
    for (int done = 0; done < ms; done += 10) {
        if (headless) engine.PumpHeadless(480);
        else std::this_thread::sleep_for(std::chrono::milliseconds(10));
        engine.ReapFinishedVoices();
    }
}

void report(AudioEngine& engine, const char* what, const AudioStats& before) {
    const AudioStats now = engine.GetStats();
    std::printf("%-40s %8llu sample(s) cut, peak so far %.3f, %llu frame(s) limited, deepest so far %.2f dB\n", what,
                static_cast<unsigned long long>(now.clippedSamples - before.clippedSamples), static_cast<double>(now.peakBeforeClamp),
                static_cast<unsigned long long>(now.limitedFrames - before.limitedFrames), static_cast<double>(now.maxReductionDb));
}

// Forty one-second tones of different pitches, one every 25 ms: all of them are sounding at once for a while.
void shots(AudioEngine& engine) {
    for (int i = 0; i < 40; ++i) {
        AudioPlayParams params;
        params.volume = 1.0f;
        params.startDelaySeconds = 0.025f * static_cast<float>(i);
        engine.Play("battle:shot" + std::to_string(i), params);
    }
}

int battle(AudioEngine& engine, bool headless, const BattleOptions& options) {
    for (int i = 0; i < 40; ++i) {
        const double hz = 110.0 + 17.0 * i;
        engine.AddClip("battle:shot" + std::to_string(i), generated(1.0, [hz](double t) {
                           return static_cast<float>(0.55 * std::sin(kTau * hz * t) * std::exp(-t));
                       }));
    }
    const std::string music = options.musicFile.empty() ? "battle:music" : options.musicFile;
    if (options.musicFile.empty()) {
        engine.AddClip(music, generated(2.0, [](double t) {
                           return static_cast<float>(0.18 * (std::sin(kTau * 220.0 * t) + std::sin(kTau * 277.0 * t) + std::sin(kTau * 330.0 * t)));
                       }));
    }
    const std::string speech = options.speechFile.empty() ? "battle:speech" : options.speechFile;
    if (options.speechFile.empty()) {
        // Four syllables of a buzz at 150 Hz, a quarter of a second each and a tenth apart, with soft edges.
        engine.AddClip(speech, generated(1.4, [](double t) {
                           const double within = std::fmod(t, 0.35);
                           if (within > 0.25) return 0.0f;
                           const double envelope = std::sin(3.14159265358979 * within / 0.25);
                           double buzz = 0.0;
                           for (int harmonic = 1; harmonic <= 6; ++harmonic) buzz += std::sin(kTau * 150.0 * harmonic * t) / harmonic;
                           return static_cast<float>(0.35 * envelope * buzz);
                       }));
    }

    AudioStats before = engine.GetStats();
    std::printf("1. forty one-shots over full scale, the limiter off\n");
    shots(engine);
    pass(engine, headless, 3000);
    report(engine, "   limiter off:", before);

    AudioLimiterSettings limiter;
    limiter.enabled = true;
    limiter.ceiling = options.ceiling;
    limiter.releaseSeconds = options.limiterRelease;
    engine.SetLimiter(limiter);
    before = engine.GetStats();
    std::printf("2. the same, the limiter on: ceiling %.3f, release %.3f s\n", static_cast<double>(engine.GetLimiter().ceiling),
                static_cast<double>(engine.GetLimiter().releaseSeconds));
    shots(engine);
    pass(engine, headless, 3000);
    report(engine, "   limiter on:", before);
    limiter.enabled = false;
    engine.SetLimiter(limiter);

    AudioPlayParams bed;
    bed.loop = true;
    bed.group = AudioGroups::Music;
    bed.volume = 0.8f;
    const AudioEngine::VoiceId loop = engine.Play(music, bed);
    if (loop == AudioEngine::kInvalidVoice) {
        std::printf("FAIL: the music did not start\n");
        return 1;
    }
    AudioPlayParams line;
    line.group = AudioGroups::Voice;
    for (int round = 0; round < 2; ++round) {
        if (round == 1) engine.SetDuck(0, options.duck);
        std::printf(round == 0 ? "3. a speech line over music, no duck\n" : "4. the same with the duck: depth %.2f, attack %.2f s, hold %.2f s, release %.2f s\n",
                    static_cast<double>(options.duck.gain), static_cast<double>(options.duck.attackSeconds), static_cast<double>(options.duck.holdSeconds),
                    static_cast<double>(options.duck.releaseSeconds));
        before = engine.GetStats();
        pass(engine, headless, 1000);
        if (engine.Play(speech, line) == AudioEngine::kInvalidVoice) {
            std::printf("FAIL: the speech line did not start\n");
            return 1;
        }
        pass(engine, headless, 4000);
        report(engine, round == 0 ? "   without:" : "   with:", before);
    }
    engine.StopVoiceWithFade(loop, 0.5f);
    pass(engine, headless, 700);
    std::printf("done\n");
    return 0;
}

// The `walk` mode: see the top of the file. AudioSystem::Update moves the sound, as it does in a game.
int walk(AudioEngine& engine, bool headless, const std::string& file, float atMax) {
    std::string clip = file;
    if (clip.empty()) {
        // Noise bursts that die away, five a second: the broad, sharp sound a distance takes the edge off.
        uint32_t state = 7u;
        clip = "walk:clatter";
        engine.AddClip(clip, generated(2.0, [&state](double t) {
                           state = state * 1664525u + 1013904223u;
                           const float noise = static_cast<float>(static_cast<int32_t>(state >> 16) - 32768) / 32768.0f;
                           return static_cast<float>(0.6 * noise * std::exp(-25.0 * std::fmod(t, 0.2)));
                       }));
    }
    for (int round = 0; round < 2; ++round) {
        const float cutoff = round == 0 ? 0.0f : atMax;
        std::printf(round == 0 ? "1. walking away, no filter (quieter only)\n" : "2. the same with lowPassAtMaxHz = %.0f (muffled as it goes)\n",
                    static_cast<double>(cutoff));
        entt::registry registry;
        const entt::entity ears = registry.create();
        registry.emplace<TransformComponent>(ears);
        registry.emplace<AudioListenerComponent>(ears);
        const entt::entity source = registry.create();
        registry.emplace<TransformComponent>(source);
        auto& component = registry.emplace<AudioSourceComponent>(source);
        component.soundFile = clip;
        component.lowPassAtMaxHz = cutoff;
        std::vector<float> block(480 * 2);
        double energy = 0.0;
        for (int step = 0; step <= 1200; ++step) {
            // Out to 35 m over six seconds and back over the other six.
            const float t = static_cast<float>(step) / 600.0f;
            const float distance = 1.0f + 34.0f * (t <= 1.0f ? t : 2.0f - t);
            registry.get<TransformComponent>(source).position = glm::vec3(0.0f, 0.0f, -distance);
            AudioSystem::Update(registry, engine, 0.01f);
            if (headless) {
                engine.PumpHeadless(480, block.data());
                for (const float v : block) energy += static_cast<double>(v) * v;
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            if (step % 100 != 0) continue;
            const auto& heard = registry.get<AudioSourceComponent>(source);
            const AudioSpatialResult now = AudioSystem::ComputeSpatial(AudioSystem::FindListener(registry), registry.get<TransformComponent>(source).position,
                                                                       heard.spatialBlend, heard.rolloff, heard.rolloffFactor, heard.referenceDistance,
                                                                       heard.maxDistance, heard.lowPassAtMaxHz);
            std::printf("t = %4.1f s  %5.1f m  cutoff %7.0f Hz", step / 100.0, static_cast<double>(distance), static_cast<double>(now.lowPassHz));
            if (headless) {
                std::printf("  rms %.5f", std::sqrt(energy / (step == 0 ? 960.0 : 96000.0)));
                energy = 0.0;
            }
            std::printf("\n");
        }
        engine.Stop(registry.get<AudioSourceComponent>(source).voice);
    }
    std::printf("done\n");
    return 0;
}

// The `stream` mode: see the top of the file.
int longRun(AudioEngine& engine, bool headless, const std::string& file, bool whole, int seconds) {
    AudioPlayParams params;
    params.loop = true;
    params.stream = !whole;
    AudioPlayStatus status = AudioPlayStatus::Started;
    const auto before = std::chrono::steady_clock::now();
    const AudioEngine::VoiceId voice = engine.Play(file, params, &status);
    const double playMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - before).count();
    if (voice == AudioEngine::kInvalidVoice) {
        std::printf("FAIL: Play(%s) was refused, status %d\n", file.c_str(), static_cast<int>(status));
        return 1;
    }
    const AudioStats held = engine.GetStats();
    std::printf("playing %s %s, %.1f s long, looping for %d s\nPlay took %.1f ms; the engine holds %u clip(s), %llu byte(s) of samples\n", file.c_str(),
                whole ? "whole" : "streamed", engine.VoiceDurationSeconds(voice), seconds, playMs, static_cast<unsigned>(held.clipCount),
                static_cast<unsigned long long>(held.clipBytes));
    for (int done = 0; done < seconds;) {
        const int step = seconds - done < 30 ? seconds - done : 30;
        pass(engine, headless, step * 1000);
        done += step;
        std::printf("t = %4d s  position %8.2f s  underruns %llu\n", done, engine.VoicePositionSeconds(voice),
                    static_cast<unsigned long long>(engine.GetStats().streamUnderruns));
        std::fflush(stdout);
    }
    const bool playing = engine.IsVoicePlaying(voice);
    const uint64_t underruns = engine.GetStats().streamUnderruns;
    std::printf("done; underruns %llu, the voice is %s\n", static_cast<unsigned long long>(underruns), playing ? "playing" : "STOPPED (it should loop)");
    return playing && underruns == 0 ? 0 : 1;
}

const char* eventName(AudioEventKind kind) {
    switch (kind) {
    case AudioEventKind::Finished: return "Finished";
    case AudioEventKind::Looped: return "Looped";
    case AudioEventKind::FadeDone: return "FadeDone";
    }
    return "?";
}

} // namespace

int main(int argc, char** argv) {
    try {
        std::string file;
        bool headless = false;
        bool usage = false;
        const bool fight = argc > 1 && std::strcmp(argv[1], "battle") == 0;
        const bool stream = argc > 1 && std::strcmp(argv[1], "stream") == 0;
        const bool walking = argc > 1 && std::strcmp(argv[1], "walk") == 0;
        float lowPass = 800.0f;
        bool whole = false;
        int seconds = 600;
        BattleOptions battleOptions;
        for (int i = fight || stream || walking ? 2 : 1; i < argc; ++i) {
            if (stream && std::strcmp(argv[i], "--whole") == 0) {
                whole = true;
                continue;
            }
            if (stream && std::strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
                seconds = std::atoi(argv[++i]);
                continue;
            }
            float* number = nullptr;
            if (walking && std::strcmp(argv[i], "--lowpass") == 0) number = &lowPass;
            if (fight) {
                if (std::strcmp(argv[i], "--ceiling") == 0) number = &battleOptions.ceiling;
                else if (std::strcmp(argv[i], "--limiter-release") == 0) number = &battleOptions.limiterRelease;
                else if (std::strcmp(argv[i], "--depth") == 0) number = &battleOptions.duck.gain;
                else if (std::strcmp(argv[i], "--attack") == 0) number = &battleOptions.duck.attackSeconds;
                else if (std::strcmp(argv[i], "--hold") == 0) number = &battleOptions.duck.holdSeconds;
                else if (std::strcmp(argv[i], "--duck-release") == 0) number = &battleOptions.duck.releaseSeconds;
            }
            if (number) {
                if (i + 1 < argc) *number = static_cast<float>(std::atof(argv[++i]));
                else usage = true;
            } else if (std::strcmp(argv[i], "--headless") == 0) headless = true;
            else if (fight && battleOptions.speechFile.empty()) battleOptions.speechFile = argv[i];
            else if (fight && battleOptions.musicFile.empty()) battleOptions.musicFile = argv[i];
            else if (!fight && file.empty()) file = argv[i];
            else usage = true;   // one file too many
        }
        if ((!fight && !walking && file.empty()) || usage) {
            std::printf("usage: audio_listen_host <file.wav|ogg|mp3|flac> [--headless]\n"
                        "       audio_listen_host stream <file.ogg|mp3|flac> [--headless] [--whole] [--seconds s]\n"
                        "       audio_listen_host walk [--headless] [--lowpass hz] [file]\n"
                        "       audio_listen_host battle [--headless] [--ceiling x] [--limiter-release s] [--depth x] [--attack s] [--hold s] "
                        "[--duck-release s] [speech [music]]\n");
            return 2;
        }

        AudioEngineOptions options;
        options.headless = headless;
        options.autoPump = false;
        AudioEngine engine(options);
        std::printf("AudioEngine: %s\n", engine.GetStatus().c_str());
        if (!engine.IsAvailable()) {
            std::printf("NOT CHECKED: there is no audio output device on this machine (--headless runs the sequence with no sound).\n");
            return 77;
        }
        if (fight) return battle(engine, headless, battleOptions);
        if (stream) return longRun(engine, headless, file, whole, seconds);
        if (walking) return walk(engine, headless, file, lowPass);

        AudioPlayParams params;
        params.loop = true;
        params.volume = 0.8f;
        AudioPlayStatus status = AudioPlayStatus::Started;
        const AudioEngine::VoiceId voice = engine.Play(file, params, &status);
        if (voice == AudioEngine::kInvalidVoice) {
            std::printf("FAIL: Play(%s) was refused, status %d\n", file.c_str(), static_cast<int>(status));
            return 1;
        }
        const double duration = engine.VoiceDurationSeconds(voice);
        std::printf("playing %s, %.3f s long, looping%s\n", file.c_str(), duration, headless ? " (headless: no waiting, nothing is heard)" : "");

        // The actions, each at a time in milliseconds of the sequence. The loop below advances one 10 ms step at a time: a real sleep on a device, a pump by hand without one.
        struct Action {
            int atMs;
            const char* what;
        };
        const Action actions[] = {
            {1500, "PauseVoice: fades to silence in 128 frames, then stands still"},
            {2500, "ResumeVoice: back in from where it stopped"},
            {3500, "SeekVoice(0): a hard cut to the start"},
            {4500, "FadeVoice(0.15, 0.6 s, linear)"},
            {5500, "FadeVoice(0.8, 0.6 s, equal power)"},
            {6500, "SetVoiceLoopPoints(a quarter to a half of the clip)"},
            {9000, "StopVoiceWithFade(0.8 s)"},
        };
        const int endMs = 10500;
        const uint32_t rate = 48000;   // the headless engine's rate; a device's own rate is whatever it is, and the pump below is only used headless
        size_t next = 0;
        std::vector<AudioEvent> events;
        for (int ms = 0; ms <= endMs; ms += 10) {
            while (next < sizeof(actions) / sizeof(actions[0]) && ms >= actions[next].atMs) {
                const double position = engine.VoicePositionSeconds(voice);
                std::printf("t = %5.2f s  position %8.4f s  %s\n", ms / 1000.0, position, actions[next].what);
                switch (next) {
                case 0: engine.PauseVoice(voice); break;
                case 1: engine.ResumeVoice(voice); break;
                case 2: engine.SeekVoice(voice, 0.0); break;
                case 3: engine.FadeVoice(voice, 0.15f, 0.6f, FadeShape::Linear); break;
                case 4: engine.FadeVoice(voice, 0.8f, 0.6f, FadeShape::EqualPower); break;
                case 5:
                    if (duration >= 1.0) engine.SetVoiceLoopPoints(voice, duration * 0.25, duration * 0.5);
                    else std::printf("             (a clip under a second: no loop points set)\n");
                    break;
                case 6: engine.StopVoiceWithFade(voice, 0.8f); break;
                default: break;
                }
                ++next;
            }
            if (headless) engine.PumpHeadless(rate / 100);
            else std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (engine.PollEvents(events) > 0) {
                for (const AudioEvent& event : events) {
                    std::printf("t = %5.2f s  event %s (voice %u)\n", ms / 1000.0, eventName(event.kind), static_cast<unsigned>(event.voice));
                }
                events.clear();
            }
        }
        std::printf("done; the voice is %s\n", engine.IsVoicePlaying(voice) ? "STILL PLAYING (it should have ended)" : "over");
        return engine.IsVoicePlaying(voice) ? 1 : 0;
    } catch (const std::exception& e) {
        std::printf("FAIL: %s\n", e.what());
        return 1;
    }
}
