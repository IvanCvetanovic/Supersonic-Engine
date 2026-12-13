// A listening pass for the voice transport of card S11, which no suite can hear: a looping sound that is paused, resumed, sought, faded down and up, given a loop
// inside the clip, stopped with a fade, with a line printed for every action and the position the voice reported at it.
//
//   audio_listen_host <file> [--headless]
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

#include <chrono>
#include <cstdio>
#include <cstring>
#include <exception>
#include <string>
#include <thread>
#include <vector>

using namespace Supersonic;

namespace {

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
        for (int i = 1; i < argc; ++i) {
            if (std::strcmp(argv[i], "--headless") == 0) headless = true;
            else if (file.empty()) file = argv[i];
            else usage = true;   // a second file
        }
        if (file.empty() || usage) {
            std::printf("usage: audio_listen_host <file.wav|ogg|mp3|flac> [--headless]\n");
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
