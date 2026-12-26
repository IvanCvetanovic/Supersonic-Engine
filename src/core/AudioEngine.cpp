#include "core/AssetPrefetch.hpp"
#include "core/AudioClipInfo.hpp"
#include "core/AudioEngine.hpp"
#include "core/AssetIO.hpp"
#include "core/AudioMixer.hpp"
#include "core/Log.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <locale>
#include <sstream>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
// Without this windows.h defines min and max as macros, and the std::min of the headless pump (below the platform part, in
// this same file) is not a function call any more.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <xaudio2.h>

#include <atomic>
#include <string>
#include <thread>
#elif defined(SUPERSONIC_AUDIO_ALSA)
#include <alsa/asoundlib.h>

#include <atomic>
#include <cerrno>
#include <thread>
#elif defined(SUPERSONIC_AUDIO_AAUDIO)
#include <aaudio/AAudio.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

#include "core/AudioStreamKeeper.hpp"
#include "platform/android/AndroidApp.hpp"
#elif defined(SUPERSONIC_AUDIO_COREAUDIO)
// AssertMacros.h, which Apple's framework headers can reach, otherwise defines
// check(), verify() and require() as macros for every line after it.
#define __ASSERT_MACROS_DEFINE_VERSIONS_WITHOUT_UNDERSCORES 0
#include <AudioToolbox/AudioToolbox.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

#if defined(SUPERSONIC_PLATFORM_IOS)
#include "platform/ios/IOSApp.hpp"
#endif
#endif

namespace Supersonic {

#if defined(_WIN32)

// ---------------------------------------------------------------------------
// XAudio2 backend, as an OUTPUT DEVICE (S10). It used to keep one XAudio2 source voice per sound and let XAudio2
// sum them, which made Windows the one platform whose voices did not live in AudioMixer: the ramps, the groups, the
// voice cap and the virtual voices would each have had to be written twice, the second copy untestable anywhere but
// on a Windows machine. Now it is what ALSA, AAudio and CoreAudio are: one stream that something else fills. XAudio2
// ships with Windows, so this still adds no third-party dependency.
//
// THE SHAPE. One source voice (16-bit PCM at 48 kHz, stereo, or mono when the mastering voice has a single input
// channel) is fed from the engine's mixer through three buffers of 480 frames, 10 ms each. A small FEEDER THREAD
// waits on an event that IXAudio2VoiceCallback::OnBufferEnd sets (with a 20 ms timeout as a safety), asks the voice
// how many buffers are still queued, and for each free one calls AudioMixer::MixInt16 into it and submits it. The
// callback does nothing but signal, so nothing here depends on which XAudio2 calls are legal inside one. XAudio2
// resamples 48 kHz to whatever rate the device runs at, and a mastering voice with more than two channels gets the
// stereo image on its front pair by XAudio2's own default routing.
//
// WRITTEN FROM THE DOCUMENTATION AND NEVER BUILT OR RUN: the cloud that wrote it has no MSVC, no Windows SDK and no
// sound card. docs/planning/2026-12-12-s10-local-handoff.md is the list of what has to be done with it on a Windows
// machine (build it, then listen).
// ---------------------------------------------------------------------------
namespace {
constexpr uint32_t kOutputRate = 48000;
// About 10 ms, which is also how much XAudio2 processes at a time, so a buffer is the unit of its own progress.
constexpr UINT32 kPeriodFrames = 480;
constexpr UINT32 kPeriodCount = 3;
// The feeder wakes at least this often whether or not a buffer ended: a lost signal costs a late refill, not a hang.
constexpr DWORD kFeederWaitMilliseconds = 20;
} // namespace

struct AudioEngine::Impl final : public IXAudio2VoiceCallback {
    IXAudio2* xaudio{nullptr};
    IXAudio2MasteringVoice* master{nullptr};
    IXAudio2SourceVoice* source{nullptr};
    HANDLE bufferEnded{nullptr};   // auto-reset: set by OnBufferEnd, waited on by the feeder
    bool comInitialised{false};

    AudioMixer* mixer{nullptr};    // the engine's, set before the feeder starts and never changed after
    uint16_t channels{2};
    std::vector<int16_t> periods;  // kPeriodCount blocks of kPeriodFrames * channels samples, submitted in turn
    UINT32 nextPeriod{0};
    std::thread thread;
    std::atomic<bool> running{false};
    std::atomic<uint32_t> ranDry{0};   // refills that found no buffer queued at all: the device heard silence
    std::atomic<uint64_t> submitted{0};   // blocks handed to the voice (S34)
    uint32_t masterRate{0};               // the mastering voice's rate, which the device's latency is counted at

    // --- IXAudio2VoiceCallback: only the end of a buffer matters, and all it does is wake the feeder. ---
    void STDMETHODCALLTYPE OnBufferEnd(void*) override { SetEvent(bufferEnded); }
    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnStreamEnd() override {}
    void STDMETHODCALLTYPE OnBufferStart(void*) override {}
    void STDMETHODCALLTYPE OnLoopEnd(void*) override {}
    void STDMETHODCALLTYPE OnVoiceError(void*, HRESULT) override {}

    // Fills the next block from the mixer and hands it to the voice. The block being overwritten was submitted
    // kPeriodCount submissions ago, and buffers finish in the order they were submitted, so it is free whenever fewer
    // than kPeriodCount are queued, which is the only time this is called.
    bool submitNext() {
        int16_t* block = periods.data() + static_cast<size_t>(nextPeriod) * kPeriodFrames * channels;
        mixer->MixInt16(block, kPeriodFrames);

        XAUDIO2_BUFFER buffer{};
        buffer.AudioBytes = kPeriodFrames * channels * static_cast<UINT32>(sizeof(int16_t));
        buffer.pAudioData = reinterpret_cast<const BYTE*>(block);
        // No END_OF_STREAM: the voice is never meant to end, and one marked so would stop when it ran dry.
        if (FAILED(source->SubmitSourceBuffer(&buffer))) return false;
        submitted.fetch_add(1, std::memory_order_relaxed);

        nextPeriod = (nextPeriod + 1) % kPeriodCount;
        return true;
    }

    void feed() {
        // Thirty milliseconds of buffer is little on a busy desktop; a feeder that is run promptly when it wakes is what
        // keeps it enough. (Not measured: the 10 minute run in the S10 handoff is what says whether this is needed.)
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

        while (running.load(std::memory_order_acquire)) {
            WaitForSingleObject(bufferEnded, kFeederWaitMilliseconds);
            if (!running.load(std::memory_order_acquire)) break;

            XAUDIO2_VOICE_STATE state{};
            source->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
            if (state.BuffersQueued == 0) ranDry.fetch_add(1, std::memory_order_relaxed);

            // More than one may be free when this thread was late: refill them all before waiting again.
            for (UINT32 queued = state.BuffersQueued; queued < kPeriodCount; ++queued) {
                if (!submitNext()) {
                    SUPERSONIC_LOG_ERROR("AudioEngine") << "SubmitSourceBuffer failed; the XAudio2 output has stopped." << std::endl;
                    return;
                }
            }
        }
    }

    // Creates the source voice, queues the first three blocks and starts the feeder. False, with `why` saying what,
    // when the device would not take it; whatever was made is released by the destructor.
    bool start(AudioMixer* fed, uint16_t outputChannels, std::string& why) {
        mixer = fed;
        channels = outputChannels;
        periods.assign(static_cast<size_t>(kPeriodCount) * kPeriodFrames * channels, int16_t{0});

        bufferEnded = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!bufferEnded) { why = "CreateEvent failed"; return false; }

        WAVEFORMATEX format{};
        format.wFormatTag = WAVE_FORMAT_PCM;
        format.nChannels = channels;
        format.nSamplesPerSec = kOutputRate;
        format.wBitsPerSample = 16;
        format.nBlockAlign = static_cast<WORD>(channels * (format.wBitsPerSample / 8));
        format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
        format.cbSize = 0;

        HRESULT hr = xaudio->CreateSourceVoice(&source, &format, 0, XAUDIO2_DEFAULT_FREQ_RATIO, this);
        if (FAILED(hr)) { why = "CreateSourceVoice failed (hr=" + std::to_string(static_cast<long>(hr)) + ")"; return false; }

        // Queued before Start, so the voice never begins on nothing; the mixer renders silence until a sound is added.
        for (UINT32 i = 0; i < kPeriodCount; ++i) {
            if (!submitNext()) { why = "SubmitSourceBuffer failed"; return false; }
        }

        hr = source->Start(0);
        if (FAILED(hr)) { why = "Start failed (hr=" + std::to_string(static_cast<long>(hr)) + ")"; return false; }

        running.store(true, std::memory_order_release);
        thread = std::thread([this] { feed(); });
        return true;
    }

    ~Impl() {
        // The feeder first: it is the only thing that touches the source voice and the mixer from another thread.
        running.store(false, std::memory_order_release);
        if (bufferEnded) SetEvent(bufferEnded);
        if (thread.joinable()) thread.join();

        // DestroyVoice waits for a callback in flight, and this object is the callback, so it is destroyed after them.
        if (source) {
            source->Stop(0);
            source->FlushSourceBuffers();
            source->DestroyVoice();
        }
        if (master) master->DestroyVoice();
        if (xaudio) xaudio->Release();
        if (comInitialised) CoUninitialize();
        if (bufferEnded) CloseHandle(bufferEnded);

        if (const uint32_t dry = ranDry.load(std::memory_order_relaxed); dry > 0) {
            SUPERSONIC_LOG_WARN("AudioEngine") << "The XAudio2 output ran dry " << dry << " time(s): the feeder was later than "
                                               << (kPeriodCount * kPeriodFrames * 1000u / kOutputRate) << " ms." << std::endl;
        }
    }
};

AudioEngine::AudioEngine(const AudioEngineOptions& options) : m_impl(std::make_unique<Impl>()) {
    if (options.headless) {
        initHeadless(options);
        return;
    }

    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    // S_FALSE means COM was already initialised on this thread by someone else;
    // that is fine, but we must not balance it with CoUninitialize.
    m_impl->comInitialised = SUCCEEDED(co) && co != S_FALSE;

    HRESULT hr = XAudio2Create(&m_impl->xaudio, 0, XAUDIO2_DEFAULT_PROCESSOR);
    if (FAILED(hr)) {
        m_status = "XAudio2Create failed (hr=" + std::to_string(static_cast<long>(hr)) + ")";
        SUPERSONIC_LOG_ERROR("AudioEngine") << m_status << std::endl;
        return;
    }

    hr = m_impl->xaudio->CreateMasteringVoice(&m_impl->master);
    if (FAILED(hr)) {
        m_status = "CreateMasteringVoice failed (hr=" + std::to_string(static_cast<long>(hr)) + ")";
        SUPERSONIC_LOG_ERROR("AudioEngine") << m_status << std::endl;
        return;
    }

    // The mixer takes the device's channel count, which is why it is made here and not before the device: a mono
    // device is fed mono, and anything with more channels is fed stereo and routed by XAudio2.
    XAUDIO2_VOICE_DETAILS masterDetails{};
    m_impl->master->GetVoiceDetails(&masterDetails);
    m_impl->masterRate = masterDetails.InputSampleRate;
    const uint16_t channels = masterDetails.InputChannels == 1 ? uint16_t{1} : uint16_t{2};

    m_mixer = std::make_unique<AudioMixer>(kOutputRate, channels);
    std::string why;
    if (!m_impl->start(m_mixer.get(), channels, why)) {
        // Nothing has started a thread, so the mixer can go; the destructor of Impl releases what was made.
        m_mixer.reset();
        m_status = "XAudio2 output device failed: " + why;
        SUPERSONIC_LOG_ERROR("AudioEngine") << m_status << std::endl;
        return;
    }

    m_available = true;
    m_status = "XAudio2 output device ready";
    SUPERSONIC_LOG_INFO("AudioEngine") << m_status << " (" << kOutputRate << " Hz, " << channels << " channel(s), "
                                       << kPeriodCount << " x " << kPeriodFrames << " frames)." << std::endl;
}

AudioEngine::~AudioEngine() = default;

// Written from the documentation, like the backend itself, and syntax-checked only (tools/check.sh mingw).
void AudioEngine::streamHealth(AudioStreamHealth& health) const {
    health.backend = "xaudio2";
    health.callbacks = m_impl->submitted.load(std::memory_order_relaxed);
    health.framesPulled = health.callbacks * kPeriodFrames;
    health.underruns = static_cast<int64_t>(m_impl->ranDry.load(std::memory_order_relaxed));
    health.periodFrames = kPeriodFrames;
    health.periodCount = kPeriodCount;
    XAUDIO2_PERFORMANCE_DATA performance{};
    m_impl->xaudio->GetPerformanceData(&performance);
    health.deviceGlitches = static_cast<int64_t>(performance.GlitchesSinceEngineStarted);
    // In samples at the mastering voice's rate; 0 is an engine that has not measured one yet, which is unknown and not instant.
    if (performance.CurrentLatencyInSamples > 0 && m_impl->masterRate > 0) {
        health.latencySeconds = static_cast<double>(performance.CurrentLatencyInSamples) / static_cast<double>(m_impl->masterRate);
    }
}

#elif defined(SUPERSONIC_AUDIO_ALSA)

// ---------------------------------------------------------------------------
// ALSA backend. Linux had no audio at all: the non-Windows path was an
// explicit no-op, so every AudioSourceComponent in a scene was silent and
// nothing said why beyond one line at startup.
//
// ALSA gives one output stream rather than XAudio2's per-sound source voices,
// so the summing that XAudio2 does internally happens in AudioMixer here. A
// dedicated thread fills the device; snd_pcm_writei blocks until the buffer
// has room, which is what paces the loop without a timer.
// ---------------------------------------------------------------------------
namespace {
constexpr uint32_t kOutputRate = 48000;
constexpr uint16_t kOutputChannels = 2;

// ~21 ms. Small enough that a sound starts when it is meant to, large enough
// that an ordinary desktop scheduler will not underrun between wakeups.
constexpr snd_pcm_uframes_t kPeriodFrames = 1024;
} // namespace

struct AudioEngine::Impl {
    snd_pcm_t* pcm{nullptr};
    AudioMixer* mixer{nullptr};   // the engine's, made once the device is open; set before the thread starts
    std::thread thread;
    std::atomic<bool> running{false};

    // Counted on the device's thread and read by the game's (S34). The delay is asked for on this thread too: an ALSA handle is not for two.
    std::atomic<uint64_t> callbacks{0};
    std::atomic<uint64_t> framesPulled{0};
    std::atomic<uint64_t> underruns{0};
    std::atomic<int64_t> delayFrames{-1};

    void run() {
        std::vector<int16_t> buffer(kPeriodFrames * kOutputChannels);

        while (running.load(std::memory_order_relaxed)) {
            mixer->MixInt16(buffer.data(), kPeriodFrames);
            callbacks.fetch_add(1, std::memory_order_relaxed);

            snd_pcm_sframes_t written = snd_pcm_writei(pcm, buffer.data(), kPeriodFrames);
            if (written >= 0) {
                framesPulled.fetch_add(static_cast<uint64_t>(written), std::memory_order_relaxed);
                snd_pcm_sframes_t delay = 0;
                if (snd_pcm_delay(pcm, &delay) == 0 && delay >= 0) delayFrames.store(delay, std::memory_order_relaxed);
            } else {
                // -EPIPE is the device having run out: counted before the recovery takes it away.
                if (written == -EPIPE) underruns.fetch_add(1, std::memory_order_relaxed);
                // An underrun is normal under load and is recoverable; anything
                // it cannot recover from means the device is gone, and spinning
                // on a dead device would peg a core forever.
                written = snd_pcm_recover(pcm, static_cast<int>(written), 1);
                if (written < 0) {
                    SUPERSONIC_LOG_ERROR("AudioEngine") << "ALSA write failed: "
                              << snd_strerror(static_cast<int>(written)) << std::endl;
                    break;
                }
            }
        }
    }
};

AudioEngine::AudioEngine(const AudioEngineOptions& options) : m_impl(std::make_unique<Impl>()) {
    if (options.headless) {
        initHeadless(options);
        return;
    }

    int err = snd_pcm_open(&m_impl->pcm, "default", SND_PCM_STREAM_PLAYBACK, 0);
    if (err < 0) {
        m_status = std::string("snd_pcm_open failed: ") + snd_strerror(err);
        SUPERSONIC_LOG_INFO("AudioEngine") << m_status << "." << std::endl;
        return;
    }

    // The high-level parameter call rather than the hw_params dance: it picks a
    // sane buffer size and will resample if the device cannot do 48 kHz, which
    // is the difference between "works on this machine" and "works".
    err = snd_pcm_set_params(m_impl->pcm,
                             SND_PCM_FORMAT_S16_LE,
                             SND_PCM_ACCESS_RW_INTERLEAVED,
                             kOutputChannels,
                             kOutputRate,
                             1,        /* allow the driver to resample */
                             100000);  /* 100 ms of latency to play with */
    if (err < 0) {
        m_status = std::string("snd_pcm_set_params failed: ") + snd_strerror(err);
        SUPERSONIC_LOG_INFO("AudioEngine") << m_status << "." << std::endl;
        snd_pcm_close(m_impl->pcm);
        m_impl->pcm = nullptr;
        return;
    }

    // The engine's mixer, at the rate the device was asked for, before the thread that pulls from it.
    m_mixer = std::make_unique<AudioMixer>(kOutputRate, kOutputChannels);
    m_impl->mixer = m_mixer.get();
    m_impl->running.store(true, std::memory_order_relaxed);
    m_impl->thread = std::thread([this] { m_impl->run(); });

    m_available = true;
    m_status = "ALSA output device ready";
    SUPERSONIC_LOG_INFO("AudioEngine") << m_status << "." << std::endl;
}

AudioEngine::~AudioEngine() {
    // Stop the thread before closing the device: snd_pcm_close while a write is
    // in flight is a use-after-free in the driver, not a tidy shutdown.
    m_impl->running.store(false, std::memory_order_relaxed);
    if (m_impl->thread.joinable()) m_impl->thread.join();

    if (m_impl->pcm) {
        snd_pcm_drain(m_impl->pcm);
        snd_pcm_close(m_impl->pcm);
    }
}

void AudioEngine::streamHealth(AudioStreamHealth& health) const {
    health.backend = "alsa";
    health.callbacks = m_impl->callbacks.load(std::memory_order_relaxed);
    health.framesPulled = m_impl->framesPulled.load(std::memory_order_relaxed);
    health.underruns = static_cast<int64_t>(m_impl->underruns.load(std::memory_order_relaxed));
    health.periodFrames = static_cast<uint32_t>(kPeriodFrames);
    // What is queued ahead of the sample written last, at the rate the device was opened at.
    const int64_t delay = m_impl->delayFrames.load(std::memory_order_relaxed);
    if (delay >= 0) health.latencySeconds = static_cast<double>(delay) / static_cast<double>(kOutputRate);
}

#elif defined(SUPERSONIC_AUDIO_AAUDIO)

// ---------------------------------------------------------------------------
// AAudio backend, Android's own output API from API 26 (the minimum the
// Android build targets). The ALSA path's shape with the thread turned
// inside out: AudioMixer does the summing, and instead of an engine-owned
// thread writing into the device, AAudio calls back from a thread it owns
// whenever the device wants frames.
//
// Two things a desktop device never does happen here as a matter of course,
// and both are handled on the engine's side of the stream:
//  - THE APP GOES TO THE BACKGROUND. The stream is CLOSED with the activity
//    (AndroidApp's suspend handler) and a NEW one is opened when the app is
//    certainly in front again (platform/AudioWake.hpp says when); otherwise
//    the game's music would play on over the home screen, with the simulation
//    that drives it stopped. Closed, not paused, because of an unconfirmed
//    suspicion: a stream that was started again may carry whatever the system
//    decided about it while the app was away, and Android 17 is documented to
//    silence audio made outside a visible activity with no error. Nothing was
//    heard on any device to say whether that is the cause of "the sound is
//    gone after a minimise" (planning step 235); a stream with no past is the
//    defence that holds either way. The voices are in the mixer and keep
//    their place.
//  - THE DEVICE GOES AWAY - headphones pulled, a Bluetooth headset connected.
//    AAudio reports a disconnect on its callback thread, where the stream must
//    not be closed, so a thread of the engine's closes it and opens another.
//    The voices live in the mixer, not the stream, and carry on.
// What to do with the stream on each of these, and when an open that failed is
// tried again, is AudioStreamKeeper's (a header with no AAudio in it, tested
// on its own); this struct is the AAudio calls and the lock around them.
// ---------------------------------------------------------------------------
namespace {
constexpr int32_t kAAudioRate = 48000;
constexpr int32_t kAAudioChannels = 2;
} // namespace

struct AudioEngine::Impl : AudioStreamKeeper::Ops {
    // The engine's mixer, which this stream's callback pulls from. It is made here, once the stream is open,
    // because it adopts the rate the device gave; the slot is the engine's, set before the first open.
    std::unique_ptr<AudioMixer>* mixerSlot{nullptr};

    std::mutex streamMutex;   // open, close, and the keeper's state
    AAudioStream* stream{nullptr};
    int32_t rate{kAAudioRate};
    AudioStreamKeeper keeper{*this};   // under streamMutex

    std::atomic<bool> reopening{false};
    std::thread reopenThread;

    // What the callback has been asked for, as the CoreAudio path keeps: a stream can be "started" and silent
    // (the system suppressed it, or it died without an error), and only a count that stops, or runs on while
    // nothing is heard, says which. Counted across streams; the checks below take their difference.
    std::atomic<uint64_t> framesPulled{0};
    std::atomic<uint64_t> callbacks{0};

    // Game thread, under streamMutex: the check the log is owed two seconds after a resume.
    double checkAt{0.0};
    uint64_t pulledAtResume{0};
    bool checkPending{false};

    static double nowSeconds() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    static aaudio_data_callback_result_t onData(AAudioStream*, void* user, void* audioData, int32_t frames) {
        auto* impl = static_cast<Impl*>(user);
        impl->mixerSlot->get()->MixInt16(static_cast<int16_t*>(audioData), static_cast<size_t>(frames));
        impl->framesPulled.fetch_add(static_cast<uint64_t>(frames), std::memory_order_relaxed);
        impl->callbacks.fetch_add(1, std::memory_order_relaxed);
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    static void onError(AAudioStream*, void* user, aaudio_result_t error) {
        auto* impl = static_cast<Impl*>(user);
        SUPERSONIC_LOG_WARN("AudioEngine") << "AAudio stream error: " << AAudio_convertResultToText(error) << ".";
        if (error != AAUDIO_ERROR_DISCONNECTED) return;
        bool expected = false;
        if (!impl->reopening.compare_exchange_strong(expected, true)) return;
        // The previous reopen, if any, has finished: it clears the flag last.
        if (impl->reopenThread.joinable()) impl->reopenThread.join();
        impl->reopenThread = std::thread([impl] {
            std::lock_guard<std::mutex> lock(impl->streamMutex);
            const auto report = impl->keeper.Reopen(nowSeconds());
            if (report.opened) {
                SUPERSONIC_LOG_INFO("AudioEngine") << "AAudio stream reopened on the new device.";
            } else if (report.tried) {
                SUPERSONIC_LOG_ERROR("AudioEngine") << report.error << " (the next try is Maintain's).";
            } else {
                // Suspended: no stream and no error, and the resume opens one once the app is in front.
                SUPERSONIC_LOG_INFO("AudioEngine") << "AAudio stream lost while the app is in the background; nothing opened.";
            }
            impl->reopening.store(false);
        });
    }

    // AudioStreamKeeper::Ops, over the real stream. All of them are called with streamMutex held.
    bool OpenStream(std::string& error) override { return openLocked(error); }
    void CloseStream() override { closeLocked(); }
    bool HasStream() const override { return stream != nullptr; }
    // The client's last word, which does not block (it asks the system nothing).
    bool StreamDisconnected() const override {
        return stream != nullptr && AAudioStream_getState(stream) == AAUDIO_STREAM_STATE_DISCONNECTED;
    }

    bool openLocked(std::string& error) {
        AAudioStreamBuilder* builder = nullptr;
        aaudio_result_t result = AAudio_createStreamBuilder(&builder);
        if (result != AAUDIO_OK) {
            error = std::string("AAudio_createStreamBuilder failed: ") + AAudio_convertResultToText(result);
            return false;
        }
        AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
        AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
        AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
        AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
        AAudioStreamBuilder_setChannelCount(builder, kAAudioChannels);
        AAudioStreamBuilder_setSampleRate(builder, rate);
        AAudioStreamBuilder_setDataCallback(builder, &Impl::onData, this);
        AAudioStreamBuilder_setErrorCallback(builder, &Impl::onError, this);
        result = AAudioStreamBuilder_openStream(builder, &stream);
        AAudioStreamBuilder_delete(builder);
        if (result != AAUDIO_OK) {
            stream = nullptr;
            error = std::string("AAudioStreamBuilder_openStream failed: ") + AAudio_convertResultToText(result);
            return false;
        }

        // The mixer's rate is fixed when it is made; a device that would not
        // take the rate asked for gets a mixer at the rate it gave.
        const int32_t actualRate = AAudioStream_getSampleRate(stream);
        if (!*mixerSlot) {
            rate = actualRate;
            *mixerSlot = std::make_unique<AudioMixer>(static_cast<uint32_t>(rate),
                                                      static_cast<uint16_t>(kAAudioChannels));
        } else if (actualRate != rate) {
            SUPERSONIC_LOG_WARN("AudioEngine") << "The new AAudio stream runs at " << actualRate
                                               << " Hz, not " << rate << "; sounds play at the wrong pitch.";
        }
        if (AAudioStream_getFormat(stream) != AAUDIO_FORMAT_PCM_I16 ||
            AAudioStream_getChannelCount(stream) != kAAudioChannels) {
            error = "AAudio would not give a 16-bit stereo stream";
            closeLocked();
            return false;
        }

        result = AAudioStream_requestStart(stream);
        if (result != AAUDIO_OK) {
            error = std::string("AAudioStream_requestStart failed: ") + AAudio_convertResultToText(result);
            closeLocked();
            return false;
        }
        return true;
    }

    void closeLocked() {
        if (!stream) return;
        AAudioStream_requestStop(stream);
        AAudioStream_close(stream);
        stream = nullptr;
    }

    // One line of what the stream is and has done, for the log at every suspend and resume.
    void logStateLocked(const char* what) const {
        SUPERSONIC_LOG_INFO("AudioEngine") << what << ": "
                                           << (stream ? AAudio_convertStreamStateToText(AAudioStream_getState(stream)) : "no stream")
                                           << ", " << framesPulled.load(std::memory_order_relaxed) << " frames pulled in "
                                           << callbacks.load(std::memory_order_relaxed) << " callbacks.";
    }

    // The activity paused (AndroidApp's handler, on the game's thread). Idempotent.
    void suspend() {
        std::lock_guard<std::mutex> lock(streamMutex);
        logStateLocked("AAudio suspend");
        const auto report = keeper.Suspend(nowSeconds());
        checkPending = false;
        if (report.closed) SUPERSONIC_LOG_INFO("AudioEngine") << "AAudio suspend: the stream is closed.";
    }

    // The app is certainly in front (AudioWake's Wake): a NEW stream. The open is a low-latency one on the game's
    // thread, so what it costs is in the log.
    void resume() {
        std::lock_guard<std::mutex> lock(streamMutex);
        logStateLocked("AAudio resume, before");
        const auto began = std::chrono::steady_clock::now();
        const auto report = keeper.Resume(nowSeconds());
        const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
        if (!report.tried) {
            SUPERSONIC_LOG_INFO("AudioEngine") << "AAudio resume: the stream is running; nothing to open.";
            return;
        }
        if (report.opened) {
            SUPERSONIC_LOG_INFO("AudioEngine") << "AAudio resume: a NEW stream opened in " << millis << " ms.";
        } else {
            SUPERSONIC_LOG_ERROR("AudioEngine") << report.error << " (after " << millis << " ms; tried again in "
                                                << report.retryAfter << " s).";
        }
        pulledAtResume = framesPulled.load(std::memory_order_relaxed);
        checkAt = nowSeconds() + 2.0;
        checkPending = true;
    }

    // Once a frame, from the game's thread (AudioEngine::ReapFinishedVoices): brings back a stream that is missing or
    // that the client knows is disconnected - a failed reopen or resume, a disconnect callback that was dropped - on
    // the keeper's schedule, and says in the log what a resume produced two seconds on. try_lock: this is the game's
    // thread, and a reopen in flight owns the mutex (and is already doing this).
    void maintain() {
        if (reopening.load()) return;
        std::unique_lock<std::mutex> lock(streamMutex, std::try_to_lock);
        if (!lock.owns_lock()) return;
        const double now = nowSeconds();
        if (checkPending && now >= checkAt) {
            checkPending = false;
            // Frames moving here while nothing is heard is a stream the system has silenced; none moving is a dead one.
            SUPERSONIC_LOG_INFO("AudioEngine") << "AAudio, two seconds after the resume: "
                                               << (stream ? AAudio_convertStreamStateToText(AAudioStream_getState(stream)) : "no stream")
                                               << ", " << (framesPulled.load(std::memory_order_relaxed) - pulledAtResume)
                                               << " frames pulled since the resume.";
        }
        const auto report = keeper.Maintain(now);
        if (!report.tried) return;
        if (report.opened) {
            SUPERSONIC_LOG_INFO("AudioEngine") << "AAudio stream restored.";
            pulledAtResume = framesPulled.load(std::memory_order_relaxed);
            checkAt = now + 2.0;
            checkPending = true;
        } else {
            SUPERSONIC_LOG_WARN("AudioEngine") << report.error << " (tried again in " << report.retryAfter << " s).";
        }
    }
};

AudioEngine::AudioEngine(const AudioEngineOptions& options) : m_impl(std::make_unique<Impl>()) {
    if (options.headless) {
        initHeadless(options);
        return;
    }

    m_impl->mixerSlot = &m_mixer;
    std::string error;
    {
        std::lock_guard<std::mutex> lock(m_impl->streamMutex);
        if (!m_impl->openLocked(error)) {
            m_status = error;
            SUPERSONIC_LOG_ERROR("AudioEngine") << m_status << std::endl;
            return;
        }
    }

    Impl* impl = m_impl.get();
    Android::SetAudioSuspendHandler([impl](bool suspended) {
        if (suspended) {
            impl->suspend();
        } else {
            impl->resume();
        }
    });

    m_available = true;
    m_status = "AAudio output stream ready (" + std::to_string(m_impl->rate) + " Hz)";
    SUPERSONIC_LOG_INFO("AudioEngine") << m_status << "." << std::endl;
}

AudioEngine::~AudioEngine() {
    Android::SetAudioSuspendHandler(nullptr);
    // A reopen in flight holds the stream mutex; let it finish, then close.
    while (m_impl->reopening.load()) std::this_thread::yield();
    if (m_impl->reopenThread.joinable()) m_impl->reopenThread.join();
    std::lock_guard<std::mutex> lock(m_impl->streamMutex);
    m_impl->closeLocked();
}

// Only the counters the backend already keeps: an xrun count and a burst size are further platform calls, not made here.
void AudioEngine::streamHealth(AudioStreamHealth& health) const {
    health.backend = "aaudio";
    health.callbacks = m_impl->callbacks.load(std::memory_order_relaxed);
    health.framesPulled = m_impl->framesPulled.load(std::memory_order_relaxed);
}

#elif defined(SUPERSONIC_AUDIO_COREAUDIO)

// ---------------------------------------------------------------------------
// CoreAudio backend, macOS and iOS. The AAudio path's shape: AudioMixer does
// the summing, pulled from a thread CoreAudio owns - here an output audio
// unit's render callback. The unit is the system's default output on macOS
// (it follows the device the user picks, headphones included) and RemoteIO on
// iOS. Either converts from the stream this hands it - 48 kHz, 16-bit,
// interleaved stereo, what the mixer writes - to whatever the hardware runs
// at, so the mixer's rate never has to follow the device's.
//
// iOS also takes the app off the screen, and a phone call can take the audio
// session away; the unit stops for both and starts again after
// (platform/ios/IOSApp.hpp's suspend handler, as AndroidApp's is for AAudio).
// A Mac game keeps playing unfocused, as it does on Windows and Linux.
// ---------------------------------------------------------------------------
namespace {
constexpr uint32_t kCoreAudioRate = 48000;
constexpr uint32_t kCoreAudioChannels = 2;

std::string coreAudioError(const char* what, OSStatus status) {
    return std::string(what) + " failed (OSStatus " + std::to_string(static_cast<long>(status)) + ")";
}
} // namespace

struct AudioEngine::Impl {
    AudioMixer* mixer{nullptr};   // the engine's, made before the unit is opened
    AudioComponentInstance unit{nullptr};

    std::mutex unitMutex;     // start and stop
    bool running{false};      // under unitMutex

    // What the render callback has been asked for, for the log at shutdown:
    // proof the device pulled, not merely that it opened.
    std::atomic<uint64_t> framesPulled{0};
    std::atomic<uint64_t> callbacks{0};

    static OSStatus onRender(void* user, AudioUnitRenderActionFlags* /*flags*/, const AudioTimeStamp* /*time*/,
                             UInt32 /*bus*/, UInt32 frames, AudioBufferList* data) {
        auto* impl = static_cast<Impl*>(user);
        if (data == nullptr || data->mNumberBuffers == 0 || data->mBuffers[0].mData == nullptr) return noErr;
        // One interleaved buffer, as the stream format below asks.
        const UInt32 capacity =
            data->mBuffers[0].mDataByteSize / static_cast<UInt32>(sizeof(int16_t) * kCoreAudioChannels);
        const UInt32 count = frames < capacity ? frames : capacity;
        impl->mixer->MixInt16(static_cast<int16_t*>(data->mBuffers[0].mData), static_cast<size_t>(count));
        impl->framesPulled.fetch_add(count, std::memory_order_relaxed);
        impl->callbacks.fetch_add(1, std::memory_order_relaxed);
        return noErr;
    }

    bool open(std::string& error) {
        AudioComponentDescription description{};
        description.componentType = kAudioUnitType_Output;
#if defined(SUPERSONIC_PLATFORM_IOS)
        description.componentSubType = kAudioUnitSubType_RemoteIO;
#else
        description.componentSubType = kAudioUnitSubType_DefaultOutput;
#endif
        description.componentManufacturer = kAudioUnitManufacturer_Apple;
        AudioComponent component = AudioComponentFindNext(nullptr, &description);
        if (component == nullptr) {
            error = "no CoreAudio output unit on this system";
            return false;
        }
        OSStatus status = AudioComponentInstanceNew(component, &unit);
        if (status != noErr) {
            unit = nullptr;
            error = coreAudioError("AudioComponentInstanceNew", status);
            return false;
        }

        AudioStreamBasicDescription format{};
        format.mSampleRate = static_cast<Float64>(kCoreAudioRate);
        format.mFormatID = kAudioFormatLinearPCM;
        format.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
        format.mChannelsPerFrame = kCoreAudioChannels;
        format.mBitsPerChannel = 16;
        format.mBytesPerFrame = static_cast<UInt32>(sizeof(int16_t) * kCoreAudioChannels);
        format.mFramesPerPacket = 1;
        format.mBytesPerPacket = format.mBytesPerFrame;
        status = AudioUnitSetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &format,
                                      sizeof format);
        if (status != noErr) {
            error = coreAudioError("Setting the output unit's stream format", status);
            close();
            return false;
        }

        AURenderCallbackStruct callback{};
        callback.inputProc = &Impl::onRender;
        callback.inputProcRefCon = this;
        status = AudioUnitSetProperty(unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0,
                                      &callback, sizeof callback);
        if (status != noErr) {
            error = coreAudioError("Setting the output unit's render callback", status);
            close();
            return false;
        }

        status = AudioUnitInitialize(unit);
        if (status != noErr) {
            error = coreAudioError("AudioUnitInitialize", status);
            close();
            return false;
        }
        status = AudioOutputUnitStart(unit);
        if (status != noErr) {
            error = coreAudioError("AudioOutputUnitStart", status);
            close();
            return false;
        }
        running = true;
        return true;
    }

    void close() {
        if (unit == nullptr) return;
        if (running) AudioOutputUnitStop(unit);
        running = false;
        AudioUnitUninitialize(unit);
        AudioComponentInstanceDispose(unit);
        unit = nullptr;
    }

    void setSuspended(bool suspend) {
        std::lock_guard<std::mutex> lock(unitMutex);
        if (unit == nullptr || running == !suspend) return;
        const OSStatus status = suspend ? AudioOutputUnitStop(unit) : AudioOutputUnitStart(unit);
        if (status == noErr) {
            running = !suspend;
        } else {
            SUPERSONIC_LOG_WARN("AudioEngine") << coreAudioError(suspend ? "AudioOutputUnitStop" : "AudioOutputUnitStart",
                                                                 status) << ".";
        }
    }
};

AudioEngine::AudioEngine(const AudioEngineOptions& options) : m_impl(std::make_unique<Impl>()) {
    if (options.headless) {
        initHeadless(options);
        return;
    }

    // The engine's mixer, before the unit whose render callback pulls from it; null again if the unit never opens.
    m_mixer = std::make_unique<AudioMixer>(kCoreAudioRate, static_cast<uint16_t>(kCoreAudioChannels));
    m_impl->mixer = m_mixer.get();
    std::string error;
    {
        std::lock_guard<std::mutex> lock(m_impl->unitMutex);
        if (!m_impl->open(error)) {
            m_status = error;
            SUPERSONIC_LOG_ERROR("AudioEngine") << m_status << std::endl;
            m_impl->mixer = nullptr;
            m_mixer.reset();
            return;
        }
    }

#if defined(SUPERSONIC_PLATFORM_IOS)
    Impl* impl = m_impl.get();
    IOS::SetAudioSuspendHandler([impl](bool suspended) { impl->setSuspended(suspended); });
#endif

    m_available = true;
    m_status = "CoreAudio output unit ready (" + std::to_string(kCoreAudioRate) + " Hz)";
    SUPERSONIC_LOG_INFO("AudioEngine") << m_status << "." << std::endl;
}

AudioEngine::~AudioEngine() {
#if defined(SUPERSONIC_PLATFORM_IOS)
    IOS::SetAudioSuspendHandler(nullptr);
#endif
    std::lock_guard<std::mutex> lock(m_impl->unitMutex);
    if (m_impl->unit != nullptr) {
        // Stopped, and so out of the callback, before the mixer it reads goes.
        m_impl->close();
        SUPERSONIC_LOG_INFO("AudioEngine") << "CoreAudio output closed: "
                                           << m_impl->framesPulled.load(std::memory_order_relaxed)
                                           << " frames pulled in "
                                           << m_impl->callbacks.load(std::memory_order_relaxed) << " callbacks.";
    }
}

// Only the counters the backend already keeps.
void AudioEngine::streamHealth(AudioStreamHealth& health) const {
    health.backend = "coreaudio";
    health.callbacks = m_impl->callbacks.load(std::memory_order_relaxed);
    health.framesPulled = m_impl->framesPulled.load(std::memory_order_relaxed);
}

#else

// ---------------------------------------------------------------------------
// No backend on this platform yet. Explicitly a no-op rather than pretending.
// ---------------------------------------------------------------------------
struct AudioEngine::Impl {};

AudioEngine::AudioEngine(const AudioEngineOptions& options) : m_impl(std::make_unique<Impl>()) {
    if (options.headless) {
        initHeadless(options);
        return;
    }
    m_status = "no audio backend compiled for this platform";
    SUPERSONIC_LOG_INFO("AudioEngine") << m_status << "." << std::endl;
}

AudioEngine::~AudioEngine() = default;

void AudioEngine::streamHealth(AudioStreamHealth&) const {}

#endif

// --- Shared across every backend ---------------------------------------------

std::shared_ptr<AudioStreamSource> AudioEngine::openStream(const std::string& path) {
    std::string extension;
    if (const size_t dot = path.find_last_of('.'); dot != std::string::npos) {
        for (size_t i = dot; i < path.size(); ++i) extension += static_cast<char>(std::tolower(static_cast<unsigned char>(path[i])));
    }
    // A .wav is its samples already, and nothing else streams.
    if (extension != ".ogg" && extension != ".mp3" && extension != ".flac") return nullptr;

    const auto cannot = [&path](const std::string& why) -> std::shared_ptr<AudioStreamSource> {
        SUPERSONIC_LOG_WARN("AudioEngine") << "'" << path << "' is not streamed: " << why << ". It is played as a whole clip." << std::endl;
        return nullptr;
    };
    const std::unique_ptr<std::istream> file = AssetIO::Open(path, std::ios::binary);
    if (!file) return cannot("it cannot be opened");
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(*file)), std::istreambuf_iterator<char>());
    std::string error;
    auto reader = AudioStreamReader::Open(std::move(bytes), extension, error);
    if (!reader) return cannot("it " + error);

    // The length: a header's word where it gives one (a FLAC: walking it would cost what decoding it whole does, and a file shorter than it says
    // ends where it stops), and otherwise the proven one, measured once for as long as the file stays as it is.
    AudioLength length{reader->HeaderLength(), reader->SampleRate(), reader->Channels(), 0, 0};
    if (length.frames == 0) {
        AssetStat stamp;
        const bool stamped = AssetIO::Stamp(path, stamp);
        const auto known = m_streamLengths.find(path);
        if (known != m_streamLengths.end() && stamped && known->second.first == stamp) {
            length = known->second.second;
        } else if (AudioClip::ProbeLength(path, length, error)) {
            if (stamped) m_streamLengths[path] = {stamp, length};
        } else {
            return cannot(error);
        }
        if (reader->Channels() != length.channels || reader->SampleRate() != length.sampleRate) return cannot("it changed while it was being opened");
    }
    return std::make_shared<AudioStreamSource>(std::move(reader), length.frames, length.loopStart, length.loopEnd, path, m_streamConfig);
}

AudioStreamWorker& AudioEngine::streamWorker() {
    if (!m_streamWorker) m_streamWorker = std::make_unique<AudioStreamWorker>();
    return *m_streamWorker;
}

void AudioEngine::fillStreams() {
    dropEndedStreams();
    if (usesStreamWorker()) return;
    for (const std::shared_ptr<AudioStreamSource>& stream : m_streams) stream->Fill(stream->ChunkPlaces());
}

void AudioEngine::dropEndedStreams() {
    // A stream the mixer no longer holds has no voice. Only this thread adds a reference, so a count of one stays one.
    m_streams.erase(std::remove_if(m_streams.begin(), m_streams.end(),
                                   [](const std::shared_ptr<AudioStreamSource>& stream) { return stream.use_count() == 1; }),
                    m_streams.end());
}

void AudioEngine::initHeadless(const AudioEngineOptions& options) {
    // No device and no thread: the mixer is built at once, at the rate asked for, and the caller pumps it.
    m_headless = true;
    m_autoPump = options.autoPump;
    m_streamConfig = options.stream;
    m_streamWorkerAsked = options.streamWorker;
    m_mixer = std::make_unique<AudioMixer>(options.sampleRate ? options.sampleRate : 48000u, uint16_t{2});
    m_mixer->SetInlineStreamFill(!m_streamWorkerAsked);
    m_available = true;
    m_status = "headless (no device)";
    SUPERSONIC_LOG_INFO("AudioEngine") << m_status << "." << std::endl;
}

uint32_t AudioEngine::SampleRate() const {
    return m_mixer ? m_mixer->SampleRate() : 0u;
}

size_t AudioEngine::PumpHeadless(size_t frames, float* interleavedOut) {
    if (!m_headless || !m_mixer) return 0;
    if (frames == 0) return 0;

    if (interleavedOut) {
        fillStreams();
        m_mixer->Mix(interleavedOut, frames);
    } else {
        // Rendered and thrown away, in blocks, so a long pump does not allocate its whole length. A ramp runs
        // on the frame index and not on the block, so the split changes nothing.
        constexpr size_t kBlockFrames = 4096;
        if (m_pumpScratch.size() < kBlockFrames * 2) m_pumpScratch.resize(kBlockFrames * 2);
        for (size_t left = frames; left > 0;) {
            const size_t block = std::min(left, kBlockFrames);
            fillStreams();
            m_mixer->Mix(m_pumpScratch.data(), block);
            left -= block;
        }
    }
    m_framesPumped += frames;
    return frames;
}

size_t AudioEngine::PumpHeadlessFor(double seconds) {
    if (!m_headless || !m_mixer) return 0;
    // `!(x > 0)` is also the NaN test. A stall of more than ten seconds is not rendered as one block.
    if (!(seconds > 0.0)) return 0;
    if (seconds > 10.0) seconds = 10.0;

    // The fraction of a frame is carried in a double, so sixty updates of 1/60 s render the 48000 frames of the
    // second they add up to, whatever the float delta rounds to.
    //
    // A float delta is rarely the number it was written as: 0.01f is 0.0099999998, which at 48 kHz is 479.99999 frames,
    // and a plain floor would render 479 for a step that was meant to be 480. So a frame is counted a hair early,
    // 1e-4 of a frame (two microseconds of sound), and the carry may be that much negative: what is rendered never
    // drifts from what elapsed by more than a frame.
    m_pumpCarry += seconds * static_cast<double>(m_mixer->SampleRate());
    //
    // Bounded, whatever is in the carry: ten seconds of frames and the one that was carried (`seconds` is held to ten above, so a
    // sane carry never reaches it). std::min(ceiling, x) is the ceiling for a NaN x, where std::min(x, ceiling) would hand the NaN
    // back, and a NaN or a huge double cast to size_t is undefined and was an hours-long block: a guard above that is edited
    // away now renders ten seconds, which a check sees, instead of for ever, which only a timeout does.
    const double ceiling = 10.0 * static_cast<double>(m_mixer->SampleRate()) + 1.0;
    const double whole = std::min(ceiling, std::floor(m_pumpCarry + 1e-4));
    m_pumpCarry -= whole;
    return PumpHeadless(static_cast<size_t>(whole));
}

AudioEngine::VoiceId AudioEngine::playImpl(const std::string& path, const AudioPlayParams& params, AudioPlayStatus& status) {
    status = AudioPlayStatus::NoDevice;
    if (!m_available) return kInvalidVoice;

    status = AudioPlayStatus::ClipUnavailable;
    // A stream, if one is wanted and the file makes one. A name already held whole is played from memory: there is nothing left to save.
    // One let go by a trim (HU13) is read whole again: streaming it instead would change when the voice ends.
    if (canStream() && (params.stream || AudioClipInfo::IsStreamed(path)) && m_clips.find(path) == m_clips.end() && m_evictedClips.count(path) == 0) {
        if (std::shared_ptr<AudioStreamSource> stream = openStream(path)) {
            dropEndedStreams();
            status = AudioPlayStatus::Started;
            const VoiceId id = m_mixer->AddStream(stream, params, &status);
            if (id != kInvalidVoice) {
                if (usesStreamWorker()) streamWorker().Watch(stream);
                m_streams.push_back(std::move(stream));
            }
            return id;
        }
    }
    const AudioClip* clip = LoadClip(path);
    if (!clip) return kInvalidVoice;

    // m_clips is an unordered_map, whose nodes keep their addresses when other entries are inserted, so this
    // pointer stays valid for the audio thread even as more clips are loaded.
    status = AudioPlayStatus::Started;
    return m_mixer->Add(*clip, params, &status);
}

void AudioEngine::stopImpl(VoiceId voice) {
    if (!m_available) return;
    m_mixer->Remove(voice);
}

void AudioEngine::SetVoiceParameters(VoiceId voice, float volume, float pitch, float pan) {
    if (!m_available) return;
    m_mixer->SetParameters(voice, volume, pitch, pan);
}

void AudioEngine::SetVoiceLowPass(VoiceId voice, float hz) {
    if (!m_available || std::isnan(hz)) return;
    const auto it = m_voicePaths.find(voice);
    if (it == m_voicePaths.end() || it->second.lowPassHz == hz) return;
    m_mixer->SetVoiceLowPass(voice, hz);
    it->second.lowPassHz = hz;
}

void AudioEngine::SetVoiceMode(VoiceId voice, bool loop, uint8_t group, uint8_t priority) {
    if (!m_available) return;
    // A voice the engine does not hold (stopped, reaped, taken by the cap, or never started) is nothing to edit; the
    // mixer would say the same, but this is also where "nothing changed" is known without taking its lock.
    const auto it = m_voicePaths.find(voice);
    if (it == m_voicePaths.end()) return;
    VoiceRecord& record = it->second;
    // A slot that does not exist is not a request to move: the voice stays where it is, as the mixer does.
    const uint8_t newGroup = group < AudioGroups::kSlots ? group : record.group;
    if (record.loop == loop && record.group == newGroup && record.priority == priority) return;
    m_mixer->SetVoiceMode(voice, loop, newGroup, priority);
    record.loop = loop;
    record.group = newGroup;
    record.priority = priority;
}

bool AudioEngine::IsVoicePlaying(VoiceId voice) const {
    if (!m_available) return false;
    return m_mixer->IsPlaying(voice);
}

std::vector<AudioEngine::PlayingVoice> AudioEngine::PlayingVoices() const {
    std::vector<PlayingVoice> voices;
    if (!m_available) return voices;
    for (const auto& [voice, record] : m_voicePaths) {
        if (!m_mixer->IsPlaying(voice) || m_mixer->IsWaiting(voice)) continue;
        voices.push_back(PlayingVoice{voice, record.path, std::max(0.0, m_mixer->PositionSecondsOf(voice))});
    }
    std::sort(voices.begin(), voices.end(), [](const PlayingVoice& a, const PlayingVoice& b) { return a.voice < b.voice; });
    return voices;
}

// ---- THE TRANSPORT (S11) ----
// The mixer ignores an id it does not hold (stopped, reaped, finished and reaped, taken by the cap), so these are straight calls.
void AudioEngine::PauseVoice(VoiceId voice) {
    if (m_available) m_mixer->Pause(voice);
}

void AudioEngine::ResumeVoice(VoiceId voice) {
    if (m_available) m_mixer->Resume(voice);
}

bool AudioEngine::IsVoicePaused(VoiceId voice) const {
    return m_available && m_mixer->IsPaused(voice);
}

bool AudioEngine::SeekVoice(VoiceId voice, double seconds) {
    return m_available && m_mixer->SeekSeconds(voice, seconds);
}

void AudioEngine::SetVoiceLoop(VoiceId voice, bool loop) {
    if (!m_available) return;
    m_mixer->SetLoop(voice, loop);
    // What the voice was last told, so that SetVoiceMode compares the component's flag with the mixer's.
    const auto it = m_voicePaths.find(voice);
    if (it != m_voicePaths.end()) it->second.loop = loop;
}

void AudioEngine::SetVoiceLoopPoints(VoiceId voice, double startSeconds, double endSeconds) {
    if (m_available) m_mixer->SetLoopPointsSeconds(voice, startSeconds, endSeconds);
}

void AudioEngine::FadeVoice(VoiceId voice, float volume, float seconds, FadeShape shape) {
    if (m_available) m_mixer->FadeTo(voice, volume, seconds, shape);
}

void AudioEngine::StopVoiceWithFade(VoiceId voice, float seconds) {
    if (m_available) m_mixer->StopWithFade(voice, seconds);
}

double AudioEngine::VoicePositionSeconds(VoiceId voice) const {
    return m_available ? m_mixer->PositionSecondsOf(voice) : -1.0;
}

double AudioEngine::VoiceDurationSeconds(VoiceId voice) const {
    return m_available ? m_mixer->DurationSecondsOf(voice) : -1.0;
}

size_t AudioEngine::PollEvents(std::vector<AudioEvent>& out) {
    return m_available ? m_mixer->TakeEvents(out) : 0;
}

void AudioEngine::applyGroupPause(uint8_t group, float fadeSeconds) {
    if (!m_available || group >= AudioGroups::kSlots) return;
    m_mixer->SetGroupPaused(group, m_groupPaused[group] || (m_simulationPaused && m_groupFollowsSimulation[group]), fadeSeconds);
}

void AudioEngine::SetGroupPaused(uint8_t group, bool paused, float fadeSeconds) {
    if (group >= AudioGroups::kSlots) return;
    m_groupPaused[group] = paused;
    applyGroupPause(group, fadeSeconds);
}

bool AudioEngine::IsGroupPaused(uint8_t group) const {
    return m_available && m_mixer->IsGroupPaused(group);
}

void AudioEngine::SetGroupGain(uint8_t group, float gain, float seconds) {
    if (m_mixer) m_mixer->SetGroupGain(group, gain, seconds);
}

void AudioEngine::SetSimulationPaused(bool paused) {
    if (m_simulationPaused == paused) return;
    m_simulationPaused = paused;
    for (uint8_t group = 0; group < AudioGroups::kSlots; ++group) {
        if (m_groupFollowsSimulation[group]) applyGroupPause(group, 0.02f);
    }
}

void AudioEngine::SetGroupPausesWithSimulation(uint8_t group, bool follows) {
    if (group >= AudioGroups::kSlots || m_groupFollowsSimulation[group] == follows) return;
    m_groupFollowsSimulation[group] = follows;
    applyGroupPause(group, 0.02f);
}

bool AudioEngine::GroupPausesWithSimulation(uint8_t group) const {
    return group < AudioGroups::kSlots && m_groupFollowsSimulation[group];
}

AudioEngine::VoiceId AudioEngine::Play(const std::string& path, bool loop, float volume, float pitch) {
    AudioPlayParams params;
    params.loop = loop;
    params.volume = volume;
    params.pitch = pitch;
    // A loop is music or ambience, which a listener misses far more than a footstep: it is kept at 192.
    params.priority = loop ? 192 : 128;
    return Play(path, params, nullptr);
}

AudioEngine::VoiceId AudioEngine::Play(const std::string& path, const AudioPlayParams& params, AudioPlayStatus* status) {
    AudioPlayStatus ignored = AudioPlayStatus::Started;
    AudioPlayStatus& said = status ? *status : ignored;
    const VoiceId id = playImpl(path, params, said);
    // The one-shots the cap took the place of are gone from the mixer: they are not what anything is reading any more.
    if (m_mixer) {
        for (const VoiceId taken : m_mixer->TakeStolen()) m_voicePaths.erase(taken);
    }
    if (id != kInvalidVoice) {
        // What the mixer made of the request: a group that is not one of the sixteen slots is Sfx (AudioMixer::Add).
        m_voicePaths.emplace(id, VoiceRecord{path, params.loop, params.group < AudioGroups::kSlots ? params.group : AudioGroups::Sfx,
                                             params.priority, numberOr(params.lowPassHz, 0.0f)});
    }
    return id;
}

bool AudioEngine::SetDuck(uint32_t slot, const AudioDuckRule& rule) {
    return m_mixer && m_mixer->SetDuck(slot, rule);
}

void AudioEngine::ClearDuck(uint32_t slot) {
    if (m_mixer) m_mixer->ClearDuck(slot);
}

std::optional<AudioDuckRule> AudioEngine::GetDuck(uint32_t slot) const {
    return m_mixer ? m_mixer->GetDuck(slot) : std::nullopt;
}

bool AudioEngine::SetLimiter(const AudioLimiterSettings& settings) {
    return m_mixer && m_mixer->SetLimiter(settings);
}

AudioLimiterSettings AudioEngine::GetLimiter() const {
    return m_mixer ? m_mixer->Limiter() : AudioLimiterSettings{};
}

void AudioEngine::SetMaxVoices(uint32_t maxAudible) {
    if (m_mixer) m_mixer->SetMaxVoices(maxAudible);
}

AudioStats AudioEngine::GetStats() const {
    AudioStats stats = m_mixer ? m_mixer->Stats() : AudioStats{};
    addClipTotals(stats);
    return stats;
}

void AudioEngine::addClipTotals(AudioStats& stats) const {
    stats.clipCount = 0;
    stats.clipBytes = 0;
    for (const auto& [name, clip] : m_clips) {
        if (clip.pcm.empty()) continue;
        ++stats.clipCount;
        stats.clipBytes += clip.pcm.size();
    }
}

uint32_t AudioEngine::PeakVoices() const {
    return m_mixer ? m_mixer->PeakVoices() : 0;
}

namespace {
// What the engine-independent length service (core/AudioClipInfo.hpp) is told about a clip the engine holds: TOLD for one a game made (AddClip,
// which no file stands behind), and DECODED for one the engine read from a file (LoadClip), which the service forgets when the file is unloaded
// or reloaded and which a name the game told it of never gives way to.
void rememberLength(const std::string& name, const AudioClip& clip, bool decodedFromFile) {
    AudioClipInfo::Info info;
    info.frames = clip.frames();
    info.sampleRate = clip.sampleRate;
    info.channels = clip.channels;
    if (clip.hasLoopPoints()) {
        info.loopStart = clip.loopStartFrame;
        info.loopEnd = clip.loopEndFrame;
    }
    if (decodedFromFile) AudioClipInfo::RememberDecoded(name, info);
    else AudioClipInfo::Remember(name, info);
}
} // namespace

namespace {
constexpr const char* kBuiltinGroups[] = {"Master", "Music", "Sfx", "Ui", "Voice", "Ambient"};
constexpr size_t kBuiltinGroupCount = sizeof(kBuiltinGroups) / sizeof(kBuiltinGroups[0]);
} // namespace

std::string DescribeVoiceCapActivity(const AudioStats& stats) {
    if (stats.stolen == 0 && stats.refused == 0 && stats.virtualised == 0) return {};
    return "The voice cap acted: " + std::to_string(stats.stolen) + " one-shot(s) taken from, " + std::to_string(stats.refused) +
           " refused, " + std::to_string(stats.virtualised) + " loop(s) silenced; at most " + std::to_string(stats.peakVoices) +
           " voices at once (AudioEngine::SetMaxVoices raises the cap)";
}

std::string DescribeClipping(const AudioStats& stats) {
    if (stats.clippedSamples == 0 && stats.nanSamples == 0 && stats.limitedFrames == 0) return {};
    // A point, whatever the locale says.
    std::ostringstream line;
    line.imbue(std::locale::classic());
    line.precision(3);
    const char* separator = "";
    if (stats.clippedSamples != 0) {
        line << "The mix went past full scale: " << stats.clippedSamples << " sample(s) cut, peak " << stats.peakBeforeClamp;
        separator = "; ";
    }
    if (stats.limitedFrames != 0) {
        line << separator << (*separator ? "the" : "The") << " limiter turned " << stats.limitedFrames << " frame(s) down, by up to " << stats.maxReductionDb << " dB";
        separator = "; ";
    }
    if (stats.nanSamples != 0) line << separator << stats.nanSamples << " sample(s) that were not numbers made silent";
    return line.str();
}

std::string DescribeResidentClips(const AudioStats& stats) {
    constexpr uint64_t kMegabyte = 1024 * 1024;
    if (stats.clipBytes <= kMegabyte) return {};
    std::ostringstream line;
    line.imbue(std::locale::classic());
    line.setf(std::ios::fixed, std::ios::floatfield);
    line.precision(1);
    line << "The engine held " << stats.clipCount << " clip(s) decoded whole, " << static_cast<double>(stats.clipBytes) / static_cast<double>(kMegabyte)
         << " MiB of samples (AudioPlayParams::stream plays a long track without holding it)";
    return line.str();
}

AudioEngine::CapReporter::~CapReporter() {
    if (!engine || !engine->m_mixer) return;
    const AudioStats stats = engine->m_mixer->Stats();
    const std::string line = DescribeVoiceCapActivity(stats);
    if (!line.empty()) SUPERSONIC_LOG_INFO("AudioEngine") << line << "." << std::endl;
    const std::string cut = DescribeClipping(stats);
    if (!cut.empty()) SUPERSONIC_LOG_INFO("AudioEngine") << cut << "." << std::endl;
    const std::string held = DescribeResidentClips(engine->GetStats());
    if (!held.empty()) SUPERSONIC_LOG_INFO("AudioEngine") << held << "." << std::endl;
}

AudioDiagnostics AudioEngine::Diagnostics() const {
    AudioDiagnostics d;
    d.available = m_available;
    d.headless = m_headless;
    d.status = m_status;
    if (!m_available || !m_mixer) return d;   // no output: only that, and why

    const auto stream = [this](AudioStreamHealth& health, uint64_t blocks) {
        if (!m_headless) {
            streamHealth(health);
            return;
        }
        // No device: what was pumped by hand is what a device would have pulled, and nothing can run dry.
        health.backend = "headless";
        health.callbacks = blocks;
        health.framesPulled = m_framesPumped;
        health.underruns = 0;
    };

    d.sampleRate = m_mixer->SampleRate();
    d.channels = m_mixer->Channels();
    if (!m_mixer->TrySnapshot(m_snapshot)) {
        // A block is being mixed, and this never waits for one: the last answer, said to be old. Before there has been one there is
        // only what needs no lock.
        if (m_lastDiagnostics.available) d = m_lastDiagnostics;
        else stream(d.stream, 0);
        d.stale = true;
        return d;
    }

    d.stats = m_snapshot.stats;
    addClipTotals(d.stats);
    d.master = m_snapshot.master;
    d.cost = m_snapshot.cost;
    stream(d.stream, d.cost.blocks);

    // The groups a game can name, in slot order. Master's voices are all of them.
    const auto addGroup = [this, &d](uint8_t slot, const std::string& name) {
        AudioGroupRow row;
        row.group = slot;
        row.name = name;
        row.gain = m_snapshot.groupGain[slot];
        row.paused = m_snapshot.groupPaused[slot];
        row.duck = m_snapshot.groupDuck[slot];
        row.voices = static_cast<uint32_t>(
            slot == AudioGroups::Master
                ? m_snapshot.voices.size()
                : static_cast<size_t>(std::count_if(m_snapshot.voices.begin(), m_snapshot.voices.end(),
                                                    [slot](const AudioVoiceRow& voice) { return voice.group == slot; })));
        d.groups.push_back(std::move(row));
    };
    for (size_t i = 0; i < kBuiltinGroupCount; ++i) addGroup(static_cast<uint8_t>(i), kBuiltinGroups[i]);
    for (size_t i = 0; i < m_userGroups.size(); ++i) addGroup(static_cast<uint8_t>(kBuiltinGroupCount + i), m_userGroups[i]);

    // The clips' names are the engine's, joined here with the mixer's lock already let go.
    d.voices.reserve(m_snapshot.voices.size());
    for (const AudioVoiceRow& row : m_snapshot.voices) d.voices.push_back(AudioVoiceInfo{row, PathOf(row.id)});

    m_lastDiagnostics = d;
    return d;
}

AudioMixer* AudioEngine::MixerForTest() {
    return m_mixer.get();
}

uint8_t AudioEngine::GroupByName(const std::string& name) const {
    for (size_t i = 0; i < kBuiltinGroupCount; ++i) {
        if (name == kBuiltinGroups[i]) return static_cast<uint8_t>(i);
    }
    for (size_t i = 0; i < m_userGroups.size(); ++i) {
        if (name == m_userGroups[i]) return static_cast<uint8_t>(kBuiltinGroupCount + i);
    }
    return AudioGroups::Invalid;
}

uint8_t AudioEngine::DefineGroup(const std::string& name) {
    if (name.empty()) return AudioGroups::Invalid;
    const uint8_t existing = GroupByName(name);
    if (existing != AudioGroups::Invalid) return existing;
    if (kBuiltinGroupCount + m_userGroups.size() >= AudioGroups::kSlots) return AudioGroups::Invalid;
    m_userGroups.push_back(name);
    return static_cast<uint8_t>(kBuiltinGroupCount + m_userGroups.size() - 1);
}

void AudioEngine::SetGroupGain(uint8_t group, float gain) {
    if (m_mixer) m_mixer->SetGroupGain(group, gain);
}

float AudioEngine::GetGroupGain(uint8_t group) const {
    if (m_mixer) return m_mixer->GroupGain(group);
    return group < AudioGroups::kSlots ? 1.0f : 0.0f;
}

void AudioEngine::Stop(VoiceId voice) {
    stopImpl(voice);
    m_voicePaths.erase(voice);
}

std::size_t AudioEngine::ReapFinishedVoices() {
#if defined(SUPERSONIC_AUDIO_AAUDIO)
    // The engine's one per-frame audio call, so the AAudio stream's upkeep rides on it (Impl::maintain). It is called
    // from AudioSystem::Update, which runs on simulated frames: a game paused through PlayMode does not heal here.
    if (m_available) m_impl->maintain();
#endif
    dropEndedStreams();
    std::size_t freed = 0;
    for (auto it = m_voicePaths.begin(); it != m_voicePaths.end();) {
        // A looping voice always has a buffer queued, so it is never finished
        // and never reaped. That is the whole of the loop case.
        if (IsVoicePlaying(it->first)) {
            ++it;
            continue;
        }

        // stopImpl rather than Stop: Stop would erase from the map this loop is
        // already walking.
        stopImpl(it->first);
        it = m_voicePaths.erase(it);
        ++freed;
    }
    return freed;
}

const std::string& AudioEngine::PathOf(VoiceId voice) const {
    const auto it = m_voicePaths.find(voice);
    return it == m_voicePaths.end() ? m_noPath : it->second.path;
}

std::vector<AudioEngine::VoiceId> AudioEngine::StopVoicesUsing(const std::string& path) {
    std::vector<VoiceId> stopped;
    for (const auto& [voice, record] : m_voicePaths) {
        if (record.path == path) stopped.push_back(voice);
    }
    // Collected first: Stop erases from the map being read.
    for (const VoiceId voice : stopped) Stop(voice);

    // A voice the voice cap took the place of is not in the map (Play forgot it at once: nothing can name it), and it
    // goes on reading this clip for up to 128 frames while it fades out. It is not anyone's to stop, so the engine ends it
    // here, or the clip about to be dropped is read after it is freed.
    const auto clip = m_clips.find(path);
    if (m_mixer && clip != m_clips.end()) m_mixer->DropFadingVoicesReading(clip->second);
    return stopped;
}

bool AudioEngine::UnloadClip(const std::string& path) {
    AssetPrefetch::Get().Forget(PrefetchKind::Clip, AssetPrefetch::ClipKey(path));   // a decode of the old bytes is stale once the file is reloaded
    m_streamLengths.erase(path);
    m_madeClips.erase(path);
    m_clipUses.erase(path);
    const bool evicted = m_evictedClips.erase(path) != 0;
    const auto clip = m_clips.find(path);
    if (clip == m_clips.end()) {
        // An evicted one kept its length for the simulation; a reload (which is what an unload is for) forgets it like any other.
        if (evicted) AudioClipInfo::ForgetDecoded(path);
        return evicted;
    }
    // The same, for a caller that unloads without stopping first (the contract says it must, and the fading voice is the
    // one a caller cannot stop).
    if (m_mixer) m_mixer->DropFadingVoicesReading(clip->second);
    m_clips.erase(clip);
    // The length the ledger knows of a FILE goes with it, a cached failure included: the next ask looks at the file again. A length it was TOLD
    // (AddClip: a clip a game made, with no file behind it) stays: what the simulation sees of a name is not for a presentation-side unload to change.
    AudioClipInfo::ForgetDecoded(path);
    return true;
}

const AudioClip* AudioEngine::AddClip(const std::string& name, AudioClip clip) {
    // Refused rather than cached. A cached failure is right for a file that
    // will not decode - it stops the loader re-opening it every frame - and
    // wrong for a caller that has just handed over an empty buffer, which is a
    // bug worth failing on now rather than remembering.
    if (!clip.valid()) return nullptr;

    const auto existing = m_clips.find(name);
    if (existing != m_clips.end()) {
        // A voice that is still rendered holds a pointer into the buffer this would free: one that plays, a loop the cap
        // holds silent, and one the cap took the place of that is fading out (which no id names any more).
        if (m_mixer && m_mixer->IsReadingClip(existing->second)) return nullptr;
        existing->second = std::move(clip);
        rememberLength(name, existing->second, false);
        m_madeClips.insert(name);
        m_clipUses[name] = ResourceLedger::NextUseStamp();
        return &existing->second;
    }

    auto [it, inserted] = m_clips.emplace(name, std::move(clip));
    rememberLength(name, it->second, false);
    m_madeClips.insert(name);
    m_evictedClips.erase(name);
    m_clipUses[name] = ResourceLedger::NextUseStamp();
    return &it->second;
}

bool AudioEngine::HasClip(const std::string& name) const {
    const auto it = m_clips.find(name);
    return it != m_clips.end() && it->second.valid();
}

const AudioClip* AudioEngine::LoadClip(const std::string& path) {
    if (auto it = m_clips.find(path); it != m_clips.end()) {
        if (!it->second.valid()) return nullptr;
        m_clipUses[path] = ResourceLedger::NextUseStamp();
        return &it->second;
    }
    // Read again after a trim: the length the simulation was told stays as it was, whatever this decode measures (without the trim the old samples would
    // still be held). A failure is cached like any other.
    const bool readAgain = m_evictedClips.erase(path) != 0;

    AudioClip clip;
    std::string error;
    // A clip a worker decoded ahead of the request (core/AssetPrefetch.hpp, X4) is taken, and waited for if it is still running; a failed or absent one is
    // decoded here and its error logged here, as it always was.
    // By extension: a WAV and an MP3 are both clips by the time they get here.
    if (!AssetPrefetch::Get().TakeClip(AssetPrefetch::ClipKey(path), clip) && !AudioClip::Load(path, clip, error)) {
        SUPERSONIC_LOG_ERROR("AudioEngine") << error << std::endl;
        // Cache the failure so a missing file is not re-opened every frame.
        m_clips.emplace(path, AudioClip{});
        return nullptr;
    }

    SUPERSONIC_LOG_INFO("AudioEngine") << "Loaded " << path << " ("
              << clip.channels << "ch, " << clip.sampleRate << " Hz, "
              << clip.bitsPerSample << "-bit, "
              << clip.durationSeconds() << "s)." << std::endl;

    auto [it, inserted] = m_clips.emplace(path, std::move(clip));
    // The length service is told what this decode measures only where it is what the ledger would measure (AudioClip::LoadForLength): an MP3 on
    // Windows is decoded here by Media Foundation, whose clip is another length than dr_mp3's, and the ledger's must be the same on every machine.
    // There the name is left to be measured the portable way on the first ask, and a stale answer for it (a cached failure) is dropped.
    if (!readAgain) {
        if (AudioClip::LoadMatchesLoadForLength(path)) rememberLength(path, it->second, true);
        else AudioClipInfo::ForgetDecoded(path);
    }
    m_clipUses[path] = ResourceLedger::NextUseStamp();
    return &it->second;
}

void AudioEngine::ReportResources(std::vector<ResourceEntry>& out) const {
    for (const auto& [name, clip] : m_clips) {
        if (clip.pcm.empty()) continue;
        const bool made = m_madeClips.count(name) != 0;
        const auto use = m_clipUses.find(name);
        ResourceEntry entry;
        entry.kind = ResourceKind::AudioClip;
        entry.key = name;
        entry.path = made ? std::string() : name;
        entry.bytes = clip.pcm.size();
        entry.lastUse = use == m_clipUses.end() ? 0 : use->second;
        // A finished voice that nobody has reaped does not keep it: the trim forgets it (below).
        entry.evictable = !made && !(m_mixer && m_mixer->IsReadingClip(clip));
        out.push_back(std::move(entry));
    }
}

bool AudioEngine::EvictResource(const ResourceEntry& entry) {
    const auto it = m_clips.find(entry.key);
    if (it == m_clips.end() || it->second.pcm.empty() || m_madeClips.count(entry.key) != 0) return false;
    if (m_mixer) {
        // Only this thread starts voices, so none can start reading between the two calls.
        if (m_mixer->IsReadingClip(it->second)) return false;
        m_mixer->DropFinishedVoicesReading(it->second);
    }
    m_clips.erase(it);
    m_clipUses.erase(entry.key);
    m_evictedClips.insert(entry.key);
    return true;
}

void AudioEngine::TouchResource(const ResourceEntry& entry) {
    if (m_clips.count(entry.key) != 0) m_clipUses[entry.key] = ResourceLedger::NextUseStamp();
}

} // namespace Supersonic
