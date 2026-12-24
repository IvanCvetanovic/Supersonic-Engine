#include "core/AudioStream.hpp"

#include "core/DecoderOpenLock.hpp"
#include "core/FlacDecode.hpp"
#include "core/Log.hpp"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstring>
#include <exception>

// Declarations only: each implementation is compiled once, with its warnings silenced, in its own translation unit. The macros are repeated as
// those units set them, since the headers' declarations depend on them.
#define DR_MP3_NO_STDIO
#include <dr_mp3.h>
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#include <dr_flac.h>
#define STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>

namespace Supersonic {

namespace {

// How many frames are converted at a time. A buffer size and nothing more: a decoder gives the same samples whatever it is asked for at once.
constexpr size_t kConvertFrames = 1024;
// The pulls dr_mp3 is given, the shortest Layer III frame, so that a change of format is seen (core/Mp3Decode.cpp says why).
constexpr size_t kMp3Pull = 576;

// Little-endian bytes of 16-bit samples, whatever the host's order.
void putShorts(const short* in, size_t count, uint8_t* out) {
    for (size_t i = 0; i < count; ++i) {
        const auto sample = static_cast<uint16_t>(in[i]);
        out[2 * i] = static_cast<uint8_t>(sample & 0xFFu);
        out[2 * i + 1] = static_cast<uint8_t>(sample >> 8);
    }
}

class OggReader final : public AudioStreamReader {
public:
    explicit OggReader(std::vector<uint8_t> bytes) { m_bytes = std::move(bytes); }
    ~OggReader() override {
        if (m_vorbis) stb_vorbis_close(m_vorbis);
    }

    bool Open(std::string& error) {
        if (m_bytes.size() > static_cast<size_t>(INT_MAX)) {
            error = "is too large to decode in one piece";
            return false;
        }
        int code = 0;
        {
            std::lock_guard<std::mutex> opening(DecoderOpenLock());
            m_vorbis = stb_vorbis_open_memory(m_bytes.data(), static_cast<int>(m_bytes.size()), &code, nullptr);
        }
        if (!m_vorbis) {
            error = "cannot be opened as Ogg Vorbis (stb_vorbis error " + std::to_string(code) + ")";
            return false;
        }
        const stb_vorbis_info info = stb_vorbis_get_info(m_vorbis);
        if (info.channels <= 0 || info.channels > 2) {
            error = "has unsupported channel count " + std::to_string(info.channels);
            return false;
        }
        m_channels = static_cast<uint16_t>(info.channels);
        m_sampleRate = info.sample_rate;
        return true;
    }

    size_t Read(uint8_t* pcm, size_t frames) override {
        const size_t channels = m_channels;
        m_scratch.resize(kConvertFrames * channels);
        size_t done = 0;
        while (done < frames) {
            const size_t ask = std::min(frames - done, kConvertFrames);
            const int got = stb_vorbis_get_samples_short_interleaved(m_vorbis, static_cast<int>(channels), m_scratch.data(), static_cast<int>(ask * channels));
            if (got <= 0) break;
            putShorts(m_scratch.data(), static_cast<size_t>(got) * channels, pcm + done * channels * 2);
            done += static_cast<size_t>(got);
        }
        return done;
    }

    bool Seek(uint64_t frame) override {
        if (frame == 0) return stb_vorbis_seek_start(m_vorbis) != 0;
        return frame <= 0xFFFFFFFEull && stb_vorbis_seek(m_vorbis, static_cast<unsigned int>(frame)) != 0;
    }

private:
    stb_vorbis* m_vorbis{nullptr};
    std::vector<short> m_scratch;
};

class Mp3Reader final : public AudioStreamReader {
public:
    explicit Mp3Reader(std::vector<uint8_t> bytes) : m_mp3(std::make_unique<drmp3>()) { m_bytes = std::move(bytes); }
    ~Mp3Reader() override {
        if (m_open) drmp3_uninit(m_mp3.get());
    }

    bool Open(std::string& error) {
        if (m_bytes.size() > static_cast<size_t>(INT_MAX)) {
            error = "is too large to decode in one piece";
            return false;
        }
        {
            std::lock_guard<std::mutex> opening(DecoderOpenLock());
            m_open = drmp3_init_memory(m_mp3.get(), m_bytes.data(), m_bytes.size(), nullptr) == DRMP3_TRUE;
        }
        if (!m_open) {
            error = "is not an MP3 this engine can decode (no valid MPEG audio frame found)";
            return false;
        }
        if (m_mp3->channels == 0 || m_mp3->channels > 2) {
            error = "has unsupported channel count " + std::to_string(m_mp3->channels);
            return false;
        }
        m_channels = static_cast<uint16_t>(m_mp3->channels);
        m_sampleRate = m_mp3->sampleRate;
        return true;
    }

    size_t Read(uint8_t* pcm, size_t frames) override {
        std::vector<drmp3_int16>& chunk = m_scratch;
        chunk.resize(kMp3Pull * m_channels);
        size_t done = 0;
        while (done < frames) {
            const size_t ask = std::min(frames - done, kMp3Pull);
            const auto got = static_cast<size_t>(drmp3_read_pcm_frames_s16(m_mp3.get(), ask, chunk.data()));
            if (got == 0) break;
            // A format change invalidates the rate and channels read at the start: the whole decode refuses such a file, and a stream stops.
            if (m_mp3->mp3FrameChannels != m_channels || m_mp3->mp3FrameSampleRate != m_sampleRate) break;
            if (pcm != nullptr) putShorts(chunk.data(), got * m_channels, pcm + done * m_channels * 2);
            done += got;
        }
        m_at += done;
        return done;
    }

    bool Seek(uint64_t frame) override {
        // By decoding and discarding from where the stream is or from its start, the very path the whole decode takes: dr_mp3's own seek counts
        // the encoder delay into its position and would land elsewhere going forward. A long loop costs the decode up to its start, which a
        // worker thread with two seconds buffered has time for.
        if (frame < m_at) {
            if (drmp3_seek_to_pcm_frame(m_mp3.get(), 0) != DRMP3_TRUE) return false;
            m_at = 0;
        }
        while (m_at < frame) {
            const size_t skip = static_cast<size_t>(std::min<uint64_t>(frame - m_at, 64 * kMp3Pull));
            if (Read(nullptr, skip) != skip) return false;
        }
        return true;
    }

private:
    std::unique_ptr<drmp3> m_mp3;
    bool m_open{false};
    uint64_t m_at{0};   // the frame the next Read gives
    std::vector<drmp3_int16> m_scratch;
};

class FlacReader final : public AudioStreamReader {
public:
    explicit FlacReader(std::vector<uint8_t> bytes) { m_bytes = std::move(bytes); }
    ~FlacReader() override {
        if (m_flac) drflac_close(m_flac);
    }

    bool Open(std::string& error) {
        std::size_t skipped = 0;
        if (!detail::SkipId3(m_bytes.data(), m_bytes.size(), skipped, error)) return false;
        {
            std::lock_guard<std::mutex> opening(DecoderOpenLock());
            m_flac = drflac_open_memory(m_bytes.data() + skipped, m_bytes.size() - skipped, nullptr);
        }
        if (!m_flac) {
            error = "is not a FLAC this engine can decode";
            return false;
        }
        if (m_flac->channels == 0 || m_flac->channels > 2 || m_flac->sampleRate == 0) {
            error = "has a channel count or sample rate the engine does not play";
            return false;
        }
        m_channels = static_cast<uint16_t>(m_flac->channels);
        m_sampleRate = m_flac->sampleRate;
        m_bits = m_flac->bitsPerSample <= 16 ? uint16_t{16} : uint16_t{24};
        m_headerLength = m_flac->totalPCMFrameCount;
        return true;
    }

    size_t Read(uint8_t* pcm, size_t frames) override {
        const size_t channels = m_channels;
        m_scratch.resize(kConvertFrames * channels);
        size_t done = 0;
        while (done < frames) {
            const size_t ask = std::min(frames - done, kConvertFrames);
            const auto got = static_cast<size_t>(drflac_read_pcm_frames_s32(m_flac, ask, m_scratch.data()));
            if (got == 0) break;
            detail::FlacSamplesToBytes(m_scratch.data(), got * channels, m_bits, pcm + done * channels * (m_bits / 8u));
            done += got;
        }
        return done;
    }

    bool Seek(uint64_t frame) override { return drflac_seek_to_pcm_frame(m_flac, frame) == DRFLAC_TRUE; }

private:
    drflac* m_flac{nullptr};
    std::vector<drflac_int32> m_scratch;
};

template <typename Reader>
std::unique_ptr<AudioStreamReader> opened(std::vector<uint8_t> bytes, std::string& error) {
    auto reader = std::make_unique<Reader>(std::move(bytes));
    if (!reader->Open(error)) return nullptr;
    return reader;
}

} // namespace

std::unique_ptr<AudioStreamReader> AudioStreamReader::Open(std::vector<uint8_t> bytes, const std::string& extension, std::string& error) {
    if (bytes.empty()) {
        error = "is empty";
        return nullptr;
    }
    if (extension == ".ogg") return opened<OggReader>(std::move(bytes), error);
    if (extension == ".mp3") return opened<Mp3Reader>(std::move(bytes), error);
    if (extension == ".flac") return opened<FlacReader>(std::move(bytes), error);
    error = "is not a format that streams (.ogg, .mp3 or .flac)";
    return nullptr;
}

AudioStreamSource::AudioStreamSource(std::unique_ptr<AudioStreamReader> reader, uint64_t length, uint64_t loopStart, uint64_t loopEnd, std::string name,
                                     const AudioStreamConfig& config)
    : m_reader(std::move(reader)), m_length(length), m_loopStart(loopStart), m_loopEnd(loopEnd), m_name(std::move(name)), m_config(config) {
    m_config.chunkFrames = std::max<uint32_t>(m_config.chunkFrames, 1u);
    m_config.primeChunks = std::max<uint32_t>(m_config.primeChunks, 1u);
    m_header.channels = m_reader->Channels();
    m_header.sampleRate = m_reader->SampleRate();
    m_header.bitsPerSample = m_reader->BitsPerSample();
    // Enough chunks for the ring's time, and never fewer than three: one being heard, one that the next frame may be in, one being filled.
    const double wanted = std::max(m_config.ringSeconds, 0.0) * static_cast<double>(m_header.sampleRate) / static_cast<double>(m_config.chunkFrames);
    const auto places = static_cast<size_t>(std::min(wanted + 0.999, 4096.0));
    m_slots.resize(std::max<size_t>(places, 3));
    for (Chunk& chunk : m_slots) chunk.pcm.resize(static_cast<size_t>(m_config.chunkFrames) * m_reader->BytesPerFrame());
    // The first order, before anybody has asked: once through, from the start.
    m_requestLoopStart.store(loopStart, std::memory_order_relaxed);
    m_requestLoopEnd.store(loopEnd, std::memory_order_relaxed);
}

uint64_t AudioStreamSource::BytesHeld() const {
    uint64_t held = m_reader->BytesHeld() + m_keptBytes.load(std::memory_order_relaxed);
    for (const Chunk& chunk : m_slots) held += chunk.pcm.size();
    return held;
}

AudioStreamSource::At AudioStreamSource::Frame(uint64_t position, const uint8_t*& frame) {
    const uint32_t generation = m_generation.load(std::memory_order_relaxed);   // the consumer's own to change
    const uint32_t head = m_head.load(std::memory_order_acquire);
    for (uint32_t i = m_tail.load(std::memory_order_relaxed); i != head; ++i) {
        const Chunk& chunk = m_slots[i % m_slots.size()];
        if (chunk.generation != generation) continue;   // of an order that has been replaced
        if (position < chunk.first) return At::NotYet;
        if (position < chunk.first + chunk.frames) {
            frame = chunk.pcm.data() + static_cast<size_t>(position - chunk.first) * m_reader->BytesPerFrame();
            m_priming = false;
            return At::Have;
        }
        if (chunk.last) return At::PastEnd;
    }
    return At::NotYet;
}

void AudioStreamSource::Release(uint64_t position) {
    const uint32_t generation = m_generation.load(std::memory_order_relaxed);
    const uint32_t head = m_head.load(std::memory_order_acquire);
    uint32_t tail = m_tail.load(std::memory_order_relaxed);
    while (tail != head) {
        const Chunk& chunk = m_slots[tail % m_slots.size()];
        // The last chunk of an order stays: it is how the voice knows where the order ends.
        if (chunk.generation == generation && (chunk.last || chunk.first + chunk.frames > position)) break;
        ++tail;
    }
    m_tail.store(tail, std::memory_order_release);
}

void AudioStreamSource::Restart(uint64_t startFrame, bool loop, uint64_t loopStart, uint64_t loopEnd) {
    // The release store of each field orders the odd number before it, so a reader that sees a new field sees that the number has moved.
    const uint32_t generation = m_generation.load(std::memory_order_relaxed);
    m_generation.store(generation + 1, std::memory_order_relaxed);
    m_startFrame.store(startFrame, std::memory_order_release);
    m_loop.store(loop, std::memory_order_release);
    m_requestLoopStart.store(loopStart, std::memory_order_release);
    m_requestLoopEnd.store(loopEnd, std::memory_order_release);
    m_generation.store(generation + 2, std::memory_order_release);
    m_tail.store(m_head.load(std::memory_order_acquire), std::memory_order_release);
    m_priming = true;
}

uint32_t AudioStreamSource::Fill(uint32_t maxChunks) {
    std::lock_guard<std::mutex> producing(m_produceMutex);
    uint32_t written = 0;
    while (written < maxChunks) {
        const uint32_t generation = m_generation.load(std::memory_order_acquire);
        if (generation != m_producing) {
            if ((generation & 1u) != 0) break;   // being written: the next call reads it
            Request request;
            request.startFrame = m_startFrame.load(std::memory_order_acquire);
            request.loop = m_loop.load(std::memory_order_acquire);
            request.loopStart = m_requestLoopStart.load(std::memory_order_acquire);
            request.loopEnd = m_requestLoopEnd.load(std::memory_order_acquire);
            if (m_generation.load(std::memory_order_relaxed) != generation) continue;   // replaced while it was read
            m_order = request;
            m_producing = generation;
            // The order's loop, inside the track; one that is not inside it is the whole of it.
            if (m_order.loopEnd > m_length) m_order.loopEnd = m_length;
            if (m_order.loopEnd <= m_order.loopStart) {
                m_order.loopStart = 0;
                m_order.loopEnd = m_length;
            }
            m_clipFrame = std::min(m_order.startFrame, m_length);
            if (m_order.loop && m_order.startFrame >= m_order.loopEnd) {
                m_clipFrame = m_order.loopStart + (m_order.startFrame - m_order.loopStart) % (m_order.loopEnd - m_order.loopStart);
            }
            m_playPosition = 0;
            m_ended = false;
            // A loop short enough to keep, and not the one already kept: its frames are kept from the next read of its start.
            const uint64_t loopFrames = m_order.loopEnd - m_order.loopStart;
            if (m_order.loop && (m_order.loopStart != m_keptStart || m_order.loopEnd != m_keptEnd)) {
                const auto most = static_cast<uint64_t>(std::max(m_config.loopKeepSeconds, 0.0) * static_cast<double>(m_header.sampleRate));
                const bool keep = loopFrames <= most;
                m_keptStart = keep ? m_order.loopStart : 0;
                m_keptEnd = keep ? m_order.loopEnd : 0;
                m_keptFrames = 0;
                std::vector<uint8_t>(keep ? static_cast<size_t>(loopFrames) * m_reader->BytesPerFrame() : 0).swap(m_kept);
                m_keptBytes.store(m_kept.size(), std::memory_order_relaxed);
            }
        }
        if (m_ended) break;
        const uint32_t head = m_head.load(std::memory_order_relaxed);
        if (head - m_tail.load(std::memory_order_acquire) >= m_slots.size()) break;
        Chunk& chunk = m_slots[head % m_slots.size()];
        produceChunk(chunk);
        m_head.store(head + 1, std::memory_order_release);
        ++written;
    }
    return written;
}

bool AudioStreamSource::produceChunk(Chunk& chunk) {
    const size_t bytesPerFrame = m_reader->BytesPerFrame();
    chunk.generation = m_producing;
    chunk.first = m_playPosition;
    chunk.last = false;
    uint32_t filled = 0;
    bool broken = false;
    while (filled < m_config.chunkFrames) {
        if (m_order.loop) {
            if (m_clipFrame >= m_order.loopEnd) m_clipFrame = m_order.loopStart;
        } else if (m_clipFrame >= m_length) {
            break;
        }
        const uint64_t limit = m_order.loop ? m_order.loopEnd : m_length;
        // Out of what is kept of this loop, with the reader left where it is.
        if (m_order.loop && m_keptEnd > m_keptStart && m_clipFrame >= m_keptStart && m_clipFrame - m_keptStart < m_keptFrames) {
            const uint64_t offset = m_clipFrame - m_keptStart;
            const auto have = static_cast<size_t>(std::min<uint64_t>(m_config.chunkFrames - filled, m_keptFrames - offset));
            std::memcpy(chunk.pcm.data() + filled * bytesPerFrame, m_kept.data() + static_cast<size_t>(offset) * bytesPerFrame, have * bytesPerFrame);
            filled += static_cast<uint32_t>(have);
            m_clipFrame += have;
            continue;
        }
        if (m_readerFrame != m_clipFrame) {
            if (!m_reader->Seek(m_clipFrame)) {
                broken = true;
                break;
            }
            m_readerFrame = m_clipFrame;
        }
        const auto want = static_cast<size_t>(std::min<uint64_t>(m_config.chunkFrames - filled, limit - m_clipFrame));
        const size_t got = m_reader->Read(chunk.pcm.data() + filled * bytesPerFrame, want);
        if (m_order.loop) keepLoop(m_clipFrame, chunk.pcm.data() + filled * bytesPerFrame, got);
        filled += static_cast<uint32_t>(got);
        m_clipFrame += got;
        m_readerFrame = m_clipFrame;
        if (got < want) {
            broken = true;
            break;
        }
    }
    if (broken) {
        m_readerFrame = UINT64_MAX;   // nobody knows where the reader is: the next order seeks
        if (!m_saidBroken) {
            m_saidBroken = true;
            SUPERSONIC_LOG_WARN("AudioStream") << "'" << m_name << "' stopped decoding at frame " << m_clipFrame << " of " << m_length
                                               << ": the stream ends there, in silence." << std::endl;
        }
    }
    if (m_produceProbe) m_produceProbe();
    chunk.frames = filled;
    m_playPosition += filled;
    // A one-shot's order ends at its end, and a broken one where it broke. A loop goes on.
    if (broken || (!m_order.loop && m_clipFrame >= m_length)) {
        chunk.last = true;
        m_ended = true;
    }
    return !broken;
}

// Adds to what is kept of the loop whatever `frames` frames read from clip frame `first` hold of the part that comes next.
void AudioStreamSource::keepLoop(uint64_t first, const uint8_t* pcm, size_t frames) {
    const uint64_t next = m_keptStart + m_keptFrames;
    if (next >= m_keptEnd || first > next || first + frames <= next) return;
    const size_t bytesPerFrame = m_reader->BytesPerFrame();
    const auto add = static_cast<size_t>(std::min<uint64_t>(first + frames, m_keptEnd) - next);
    std::memcpy(m_kept.data() + static_cast<size_t>(m_keptFrames) * bytesPerFrame, pcm + static_cast<size_t>(next - first) * bytesPerFrame,
                add * bytesPerFrame);
    m_keptFrames += add;
}

void AudioStreamSource::SetProduceProbeForTest(std::function<void()> probe) {
    std::lock_guard<std::mutex> producing(m_produceMutex);
    m_produceProbe = std::move(probe);
}

AudioStreamWorker::~AudioStreamWorker() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stop = true;
    }
    m_wake.notify_all();
    if (m_thread.joinable()) m_thread.join();
}

void AudioStreamWorker::Watch(const std::shared_ptr<AudioStreamSource>& stream) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_watched.push_back(stream);
        m_hurry = true;
        if (!m_thread.joinable()) m_thread = std::thread(&AudioStreamWorker::run, this);
    }
    m_wake.notify_all();
}

void AudioStreamWorker::Pause() {
    std::unique_lock<std::mutex> lock(m_mutex);
    m_paused = true;
    m_wake.notify_all();
    if (m_thread.joinable()) m_said.wait(lock, [this] { return m_parked; });
}

void AudioStreamWorker::Resume() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_paused = false;
    }
    m_wake.notify_all();
}

void AudioStreamWorker::Drain() {
    std::unique_lock<std::mutex> lock(m_mutex);
    if (!m_thread.joinable() || m_paused) return;
    const uint64_t pass = m_passes + 1;
    m_hurry = true;
    m_wake.notify_all();
    m_said.wait(lock, [this, pass] { return m_stop || m_paused || m_idlePass >= pass; });
}

void AudioStreamWorker::run() {
    std::vector<std::shared_ptr<AudioStreamSource>> streams;
    std::unique_lock<std::mutex> lock(m_mutex);
    while (!m_stop) {
        if (m_paused) {
            m_parked = true;
            m_said.notify_all();
            m_wake.wait(lock, [this] { return m_stop || !m_paused; });
            m_parked = false;
            continue;
        }
        const uint64_t pass = ++m_passes;
        m_hurry = false;
        for (auto it = m_watched.begin(); it != m_watched.end();) {
            if (std::shared_ptr<AudioStreamSource> stream = it->lock()) {
                streams.push_back(std::move(stream));
                ++it;
            } else {
                it = m_watched.erase(it);
            }
        }
        lock.unlock();
        uint32_t written = 0;
        for (const std::shared_ptr<AudioStreamSource>& stream : streams) {
            try {
                written += stream->Fill(1);   // a chunk each in turn, so that one long refill does not starve the rest
            } catch (const std::exception& error) {
                SUPERSONIC_LOG_WARN("AudioStream") << "'" << stream->Name() << "': " << error.what() << std::endl;
            }
        }
        streams.clear();   // a stream nobody else holds any more ends here, on this thread and never the audio one
        lock.lock();
        if (written == 0) {
            m_idlePass = pass;
            m_said.notify_all();
            m_wake.wait_for(lock, std::chrono::milliseconds(10), [this] { return m_stop || m_paused || m_hurry; });
        }
    }
}

} // namespace Supersonic
