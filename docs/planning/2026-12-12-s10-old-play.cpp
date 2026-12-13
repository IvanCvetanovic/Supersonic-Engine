// The OLD backend's half of the Windows A/B (docs/planning/2026-12-12-s10-local-handoff.md, step 4). Build it in a tree of
// commit 0c09aac, the last commit whose per-voice XAudio2 backend has been compiled and run on Windows (the engine's Windows
// branch was edited, and never built, by steps 1 to 4 of S10, so a tree of any later commit is not a baseline). That tree's
// engine has no AudioPlayParams, no AudioStats and no headless mode, so this is `test_audio --play` written against its API:
// Play(path, loop, volume, pitch), then SetVoiceParameters for a pan. It has no pan call at pan 0 on purpose: the per-voice path
// set no output matrix until SetVoiceParameters, and what its default routing gives an unpanned voice is what the A/B measures.
//
//   old_play <file> <seconds 0..3600> [pan -1..1] [loop]
//
// Exit 0: a voice started and played; 1: the engine refused it; 2: the command line; 77: no output device (NOT CHECKED).
#include "core/AudioEngine.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

using namespace Supersonic;

int main(int argc, char** argv) {
    if (argc < 3 || argc > 5) {
        std::printf("usage: old_play <file> <seconds 0..3600> [pan -1..1] [loop]\n");
        return 2;
    }
    char* end = nullptr;
    const double seconds = std::strtod(argv[2], &end);
    float pan = 0.0f;
    bool loop = false;
    bool ok = end != argv[2] && *end == '\0' && seconds > 0.0 && seconds <= 3600.0;
    for (int i = 3; i < argc; ++i) {
        if (std::strcmp(argv[i], "loop") == 0) {
            loop = true;
            continue;
        }
        char* panEnd = nullptr;
        pan = std::strtof(argv[i], &panEnd);
        ok = ok && panEnd != argv[i] && *panEnd == '\0' && std::isfinite(pan) && pan >= -1.0f && pan <= 1.0f;
    }
    if (!ok) {
        std::printf("usage: old_play <file> <seconds 0..3600> [pan -1..1] [loop]\n");
        return 2;
    }

    AudioEngine engine;
    std::printf("AudioEngine: %s\n", engine.GetStatus().c_str());
    if (!engine.IsAvailable()) {
        std::printf("NOT CHECKED: there is no audio output device on this machine.\n");
        return 77;
    }

    const AudioEngine::VoiceId voice = engine.Play(argv[1], loop, 1.0f, 1.0f);
    if (voice == AudioEngine::kInvalidVoice) {
        std::printf("FAIL: Play(%s) was refused\n", argv[1]);
        return 1;
    }
    if (pan != 0.0f) engine.SetVoiceParameters(voice, 1.0f, 1.0f, pan);
    std::printf("playing %s for up to %.1f s, pan %.2f%s\n", argv[1], seconds, static_cast<double>(pan), loop ? ", looping" : "");

    const auto begin = std::chrono::steady_clock::now();
    bool endedByItself = false;
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count() < seconds) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (!engine.IsVoicePlaying(voice)) {
            endedByItself = true;
            break;
        }
    }
    const double played = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
    if (endedByItself) std::this_thread::sleep_for(std::chrono::milliseconds(250));
    std::printf("%s after %.2f s\n", endedByItself ? "ended by itself" : "stopped", played);
    return 0;
}
