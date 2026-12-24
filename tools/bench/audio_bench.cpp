// The mixer timed and hashed (card HK17): 64 looping voices for ten seconds at 48 kHz in blocks of 1,024 frames.
//
//   audio_bench [--seconds <n>] [--decode <file> ...]
//
// Prints, for each scene, the milliseconds spent per second of audio and an FNV-1a checksum of the float output. The clips are
// generated here from integers, so every machine builds the same ones. `default` is the mix as every game has it (no duck rule, the limiter off); its
// checksum is held by `tools/check.sh bench` (tools/verify-bench-checksums.sh --suite audio), because no feature of the mixer may move it.
// `limiter`, `duck` and `lowpass` (card HK18: every one of the 64 voices muffled, each at a cutoff of its own) are the same voices with the new
// stage on: printed for their cost, pinned nowhere.
// Then the `decode` rows (card HK19): what a whole decode of each fixture format costs and how much memory it takes, and the same for every
// --decode file, which is how the owner measures the tracks of their own game. A file that will not decode is said and is not a failure.
// A timing has no pass or fail and nothing fails here on one.

#include "AudioFixtures.hpp"
#include "AudioStreamFixtures.hpp"
#include "Mp3Fixtures.hpp"
#include "core/AudioClip.hpp"
#include "core/AudioMixer.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

constexpr uint32_t kRate = 48000;
constexpr size_t kBlock = 1024;
constexpr int kVoices = 64;
constexpr int kClips = 8;

// A 16-bit clip of a saw with a period of its own, mono for even indices and stereo for odd ones; integer arithmetic only.
AudioClip makeClip(int index) {
    AudioClip clip;
    clip.channels = static_cast<uint16_t>(index % 2 == 0 ? 1 : 2);
    clip.sampleRate = index % 4 < 2 ? 48000u : 44100u;
    clip.bitsPerSample = 16;
    const size_t frames = 4000u + static_cast<size_t>(index) * 1777u;
    const int period = 90 + index * 31;
    clip.pcm.resize(frames * clip.channels * sizeof(int16_t));
    for (size_t i = 0; i < frames * clip.channels; ++i) {
        const int phase = static_cast<int>(i % static_cast<size_t>(period));
        const auto sample = static_cast<int16_t>((phase * 2 - period) * (18000 / period));
        std::memcpy(clip.pcm.data() + i * sizeof(int16_t), &sample, sizeof(sample));
    }
    return clip;
}

enum class Scene { Default, Limiter, Duck, LowPass };

struct Result {
    double msPerSecond{0.0};
    uint64_t checksum{0};
};

Result run(const std::vector<AudioClip>& clips, Scene scene, int seconds) {
    AudioMixer mixer(kRate, 2);
    if (scene == Scene::Limiter) {
        AudioLimiterSettings settings;
        settings.enabled = true;
        mixer.SetLimiter(settings);
    }
    if (scene == Scene::Duck) {
        // The voices of the Voice group (every fifth) duck the rest.
        AudioDuckRule rule;
        rule.target = AudioGroups::Sfx;
        mixer.SetDuck(0, rule);
    }
    for (int i = 0; i < kVoices; ++i) {
        AudioPlayParams params;
        params.loop = true;
        // Drawn into locals, in a fixed order: an argument list has none.
        const int volumeStep = (i * 7) % 11;
        const int pitchStep = (i * 5) % 13;
        const int panStep = (i * 3) % 9;
        params.volume = 0.02f + 0.01f * static_cast<float>(volumeStep);
        params.pitch = 0.7f + 0.05f * static_cast<float>(pitchStep);
        params.pan = -1.0f + 0.25f * static_cast<float>(panStep);
        params.group = static_cast<uint8_t>(i % 5 == 0 ? AudioGroups::Voice : AudioGroups::Sfx);
        if (scene == Scene::LowPass) params.lowPassHz = 300.0f + 150.0f * static_cast<float>(i % 17);
        mixer.Add(clips[static_cast<size_t>(i % kClips)], params);
    }
    std::vector<float> block(kBlock * 2);
    const size_t blocks = static_cast<size_t>(seconds) * kRate / kBlock;
    uint64_t hash = 14695981039346656037ull;
    std::chrono::nanoseconds spent{0};
    for (size_t b = 0; b < blocks; ++b) {
        const auto began = std::chrono::steady_clock::now();
        mixer.Mix(block.data(), kBlock);
        spent += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - began);
        const auto* bytes = reinterpret_cast<const unsigned char*>(block.data());
        for (size_t i = 0; i < block.size() * sizeof(float); ++i) hash = (hash ^ bytes[i]) * 1099511628211ull;
    }
    Result result;
    const double audioSeconds = static_cast<double>(blocks * kBlock) / kRate;
    result.msPerSecond = static_cast<double>(spent.count()) / 1e6 / audioSeconds;
    result.checksum = hash;
    return result;
}

// One `decode` row: the file at `path`, decoded whole the way the engine does it (AudioClip::Load), timed once.
void decodeRow(const char* label, const std::string& path) {
    std::error_code ignored;
    const auto fileBytes = static_cast<unsigned long long>(std::filesystem::file_size(path, ignored));
    AudioClip clip;
    std::string error;
    const auto start = std::chrono::steady_clock::now();
    const bool ok = AudioClip::Load(path, clip, error);
    const auto spent = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (!ok) {
        std::printf("decode    %-16s could not be decoded: %s\n", label, error.c_str());
        return;
    }
    std::printf("decode    %-16s %9llu bytes  %8llu frames %u ch %6u Hz  %10llu bytes of PCM  %8.3f ms\n", label, fileBytes,
                static_cast<unsigned long long>(clip.frames()), static_cast<unsigned>(clip.channels), static_cast<unsigned>(clip.sampleRate),
                static_cast<unsigned long long>(clip.pcm.size()), spent);
}

// The same for a fixture built into the program: written beside the temporary files, decoded, and removed.
void decodeFixture(const char* label, const uint8_t* first, size_t count) {
    const std::filesystem::path path = std::filesystem::temp_directory_path() / (std::string("audio_bench_") + label);
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(first), static_cast<std::streamsize>(count));
    }
    decodeRow(label, path.string());
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
}

} // namespace

int main(int argc, char** argv) {
    int seconds = 10;
    std::vector<std::string> files;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
            seconds = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--decode") == 0 && i + 1 < argc) {
            files.emplace_back(argv[++i]);
        } else {
            std::fprintf(stderr, "usage: audio_bench [--seconds <n>] [--decode <file> ...]\n");
            return 2;
        }
    }
    if (seconds < 1) seconds = 1;

    std::vector<AudioClip> clips;
    for (int i = 0; i < kClips; ++i) clips.push_back(makeClip(i));

    const auto report = [&](const char* name, Scene scene) {
        const Result result = run(clips, scene, seconds);
        std::printf("%-9s %d voices  %7.3f ms per second of audio  checksum %016llx\n", name, kVoices, result.msPerSecond,
                    static_cast<unsigned long long>(result.checksum));
    };
    report("default", Scene::Default);
    report("limiter", Scene::Limiter);
    report("duck", Scene::Duck);
    report("lowpass", Scene::LowPass);
    decodeFixture("mono.wav", AudioFixtures::kMono16Wav, sizeof(AudioFixtures::kMono16Wav));
    decodeFixture("loop.ogg", AudioStreamFixtures::kPagesOgg, sizeof(AudioStreamFixtures::kPagesOgg));
    decodeFixture("stereo.mp3", Mp3Fixtures::kStereo44k, sizeof(Mp3Fixtures::kStereo44k));
    decodeFixture("stereo.flac", AudioFixtures::kStereo16Flac, sizeof(AudioFixtures::kStereo16Flac));
    for (const std::string& file : files) decodeRow(std::filesystem::path(file).filename().string().c_str(), file);
    return 0;
}
