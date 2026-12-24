#pragma once

#include "core/AudioClip.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace Supersonic {

// A COMPRESSED TRACK DECODED A PIECE AT A TIME (card HK19). The bytes of the file stay in memory and are decoded on demand, with the SAME
// decoder calls the whole-clip loaders make (core/AudioClip.hpp, core/Mp3Decode.cpp, core/FlacDecode.cpp), so what a stream gives is, sample for
// sample, what the whole decode gives. Ogg Vorbis, MP3 (dr_mp3 on every platform) and FLAC. Not thread-safe: one reader at a time.
class AudioStreamReader {
public:
    AudioStreamReader(const AudioStreamReader&) = delete;
    AudioStreamReader& operator=(const AudioStreamReader&) = delete;
    virtual ~AudioStreamReader() = default;

    // Opens `bytes` as the format `extension` names (".ogg", ".mp3" or ".flac", lower case). Null, with why in `error`, if it cannot be.
    static std::unique_ptr<AudioStreamReader> Open(std::vector<uint8_t> bytes, const std::string& extension, std::string& error);

    uint16_t Channels() const { return m_channels; }
    uint32_t SampleRate() const { return m_sampleRate; }
    uint16_t BitsPerSample() const { return m_bits; }   // 16, or 24 for a deep FLAC: what a clip of this file holds
    uint32_t BytesPerFrame() const { return static_cast<uint32_t>(m_channels) * (m_bits / 8u); }
    size_t BytesHeld() const { return m_bytes.size(); }
    // The length the file's own header states (a FLAC's STREAMINFO), 0 where it states none that can be taken without walking the file
    // (AudioClip::ProbeLength does that).
    uint64_t HeaderLength() const { return m_headerLength; }

    // The next `frames` frames, as a clip's pcm (interleaved, little-endian). Fewer means the end of the audio (or a decoder that could not go on):
    // 0 from then on.
    virtual size_t Read(uint8_t* pcm, size_t frames) = 0;
    // So that the next Read starts at `frame`. False if the decoder cannot get there.
    virtual bool Seek(uint64_t frame) = 0;

protected:
    AudioStreamReader() = default;
    std::vector<uint8_t> m_bytes;   // the file: the decoder reads straight out of it, so it is declared before the decoder that subclasses hold
    uint16_t m_channels{0};
    uint32_t m_sampleRate{0};
    uint16_t m_bits{16};
    uint64_t m_headerLength{0};
};

// How big a stream's ring is (card HK19): `chunkFrames` decoded at a time, and as many chunks as hold `ringSeconds` of the track. A stream
// prepares `primeChunks` of them before its voice is heard. A loop of `loopKeepSeconds` or less is decoded once and kept beside the ring, so
// that going round it costs no seek; a longer one is moved back to once each time round.
struct AudioStreamConfig {
    uint32_t chunkFrames{4096};
    double ringSeconds{2.0};
    uint32_t primeChunks{2};
    double loopKeepSeconds{10.0};
};

// ONE STREAM VOICE'S TRACK: a reader and a ring of decoded chunks in PLAY ORDER, which is the order a voice hears the frames, a loop unrolled:
// position 0 is the frame the voice was started (or last moved) at, the next is the frame after it, and past a loop's end comes its start again.
//
// TWO SIDES, and each is one thread at a time. The CONSUMER is the mixer, under its own lock: it asks for frames by play position, says which it
// has finished with, and starts the order again (Restart) when the voice is moved or its loop changes. It takes no lock here, so it never waits for
// the producer; the producer never takes the mixer's lock. The PRODUCER (the engine's worker thread, or the pumping thread of a headless engine)
// calls Fill.
class AudioStreamSource {
public:
    // `length` is the track's length in frames (AudioClip::ProbeLength's), `loopStart` and `loopEnd` the loop its file names, (0, 0) for none.
    AudioStreamSource(std::unique_ptr<AudioStreamReader> reader, uint64_t length, uint64_t loopStart, uint64_t loopEnd, std::string name,
                      const AudioStreamConfig& config = {});

    // The track as a clip would describe it: rate, channels and depth, and no samples. A stream voice's clip pointer is this, so it is never
    // one of the engine's cached clips.
    const AudioClip& Header() const { return m_header; }
    uint64_t Length() const { return m_length; }
    uint64_t LoopStart() const { return m_loopStart; }
    uint64_t LoopEnd() const { return m_loopEnd; }
    const std::string& Name() const { return m_name; }
    uint32_t PrimeChunks() const { return m_config.primeChunks; }
    // What the stream holds in memory: the file, the ring and a short loop once it has one.
    uint64_t BytesHeld() const;

    // ---- the consumer (the mixer, under its lock) ----
    enum class At : uint8_t { Have, NotYet, PastEnd };
    // The frame at `position` of the play order: its bytes in `frame` when it is here (they stay until Release passes them).
    At Frame(uint64_t position, const uint8_t*& frame);
    // Every chunk that ends at or before `position` is finished with.
    void Release(uint64_t position);
    // The play order starts again: position 0 is the clip frame `startFrame`, and it loops in [loopStart, loopEnd) when `loop`. A start past a
    // loop's end wraps into it, as a voice's cursor does.
    void Restart(uint64_t startFrame, bool loop, uint64_t loopStart, uint64_t loopEnd);
    // Whether no frame of the current order has been asked for and found yet: the refill after a Restart, which is not an underrun.
    bool Priming() const { return m_priming; }

    // ---- the producer (one at a time; a second caller waits its turn) ----
    // Decodes up to `maxChunks` chunks into free places. The number it wrote: 0 when the ring is full or the order has ended.
    uint32_t Fill(uint32_t maxChunks);
    // How many chunks the ring holds now, decoded and not yet released (a test's number).
    uint32_t ChunksHeld() const { return m_head.load(std::memory_order_acquire) - m_tail.load(std::memory_order_acquire); }
    uint32_t ChunkPlaces() const { return static_cast<uint32_t>(m_slots.size()); }
    // A test's seam: called by Fill in the middle of making a chunk, with the producer's lock held.
    void SetProduceProbeForTest(std::function<void()> probe);

private:
    struct Chunk {
        uint32_t generation{0};
        uint64_t first{0};      // play position of its first frame
        uint32_t frames{0};
        bool last{false};       // the order ends after it: a one-shot at its end, or a decoder that could not go on
        std::vector<uint8_t> pcm;
    };
    struct Request {
        uint64_t startFrame{0};
        bool loop{false};
        uint64_t loopStart{0};
        uint64_t loopEnd{0};
    };

    bool produceChunk(Chunk& chunk);
    void keepLoop(uint64_t first, const uint8_t* pcm, size_t frames);

    std::unique_ptr<AudioStreamReader> m_reader;   // the producer's
    uint64_t m_length{0};
    uint64_t m_loopStart{0};
    uint64_t m_loopEnd{0};
    std::string m_name;
    AudioStreamConfig m_config;
    AudioClip m_header;

    std::vector<Chunk> m_slots;
    std::atomic<uint32_t> m_head{0};   // chunks ever published: the producer's to write
    std::atomic<uint32_t> m_tail{0};   // chunks ever released: the consumer's to write

    // The consumer's request to the producer, written under a sequence number: odd while it is being written, and each even value is one
    // request. A chunk carries the number of the request it was made for, and the consumer ignores older ones.
    std::atomic<uint64_t> m_startFrame{0};
    std::atomic<bool> m_loop{false};
    std::atomic<uint64_t> m_requestLoopStart{0};
    std::atomic<uint64_t> m_requestLoopEnd{0};
    std::atomic<uint32_t> m_generation{2};
    bool m_priming{true};   // the consumer's

    // The producer's own state, guarded by m_produceMutex (never taken by the consumer).
    std::mutex m_produceMutex;
    uint32_t m_producing{0};        // the generation being produced
    uint64_t m_clipFrame{0};        // the clip frame the next one read is
    uint64_t m_readerFrame{0};      // where the reader is
    uint64_t m_playPosition{0};     // the play position of the next frame
    Request m_order;
    // A short loop's frames, kept as they are first read: [m_keptStart, m_keptStart + m_keptFrames) of the loop [m_keptStart, m_keptEnd), and
    // nothing when the two are equal. It outlives the order that read it, for another in the same loop.
    std::vector<uint8_t> m_kept;
    uint64_t m_keptStart{0};
    uint64_t m_keptEnd{0};
    uint64_t m_keptFrames{0};
    std::atomic<uint64_t> m_keptBytes{0};   // the size of m_kept, for BytesHeld
    bool m_ended{false};
    bool m_saidBroken{false};
    std::function<void()> m_produceProbe;
};

// THE ONE THREAD THAT DECODES AN ENGINE'S STREAMS (card HK19), its own and not the JobSystem's, whose workers a long frame can starve. It starts
// with the first stream it is given, tops up every ring a chunk at a time, sleeps 10 ms when all are full and is joined by the destructor. It
// keeps no stream alive: one its owner let go of is forgotten.
class AudioStreamWorker {
public:
    AudioStreamWorker() = default;
    AudioStreamWorker(const AudioStreamWorker&) = delete;
    AudioStreamWorker& operator=(const AudioStreamWorker&) = delete;
    ~AudioStreamWorker();

    void Watch(const std::shared_ptr<AudioStreamSource>& stream);

    // TEST SEAMS. Pause returns once the thread has stopped between two passes, and it holds there until Resume. Drain returns once a pass that
    // began after the call has found nothing to decode: every ring full or ended. (A paused worker drains nothing and Drain returns.)
    void Pause();
    void Resume();
    void Drain();

private:
    void run();

    std::mutex m_mutex;
    std::condition_variable m_wake;    // the thread waits on it
    std::condition_variable m_said;    // and tells the test seams on it
    std::vector<std::weak_ptr<AudioStreamSource>> m_watched;
    std::thread m_thread;
    bool m_stop{false};
    bool m_paused{false};
    bool m_parked{false};
    bool m_hurry{false};
    uint64_t m_passes{0};        // passes begun
    uint64_t m_idlePass{0};      // the last pass that found nothing to do
};

} // namespace Supersonic
