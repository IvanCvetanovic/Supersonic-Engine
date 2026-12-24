#include "core/FlacDecode.hpp"

#include "core/DecoderOpenLock.hpp"

#include <algorithm>
#include <climits>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <vector>

// Declarations only. The implementation is compiled once, with its warnings silenced, in DrFlacImplementation.cpp; this
// file stays at /W4. Both macros are repeated there on purpose: the header's declarations depend on them, and two
// translation units that disagree about them disagree about the library.
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#include <dr_flac.h>

namespace Supersonic::detail {

namespace {

// How many PCM frames one pull asks dr_flac for. A buffer size and nothing more: the loop pulls until the stream ends, and
// a FLAC frame is at most 65535 of them (the format's own largest block), so a pull of this size spans several. Unlike DecodeMp3's, no check
// of the stream's format is made between pulls: dr_flac reads one STREAMINFO and returns what the frames it can decode say
// in that format (a frame whose channel assignment does not fit it is a frame it will not decode).
constexpr std::size_t kFramesPerPull = 4096;

// The first buffer the output gets, so a short sound is not grown a few hundred bytes at a time.
constexpr std::size_t kFirstReserveBytes = std::size_t{64} * 1024;

// dr_flac's decoder is C: it is released by a function, and only when it was opened.
struct FlacCloser {
    void operator()(drflac* decoder) const { drflac_close(decoder); }
};

// Room for `needed` bytes, by an allocation that never exceeds `cap` (see reserveWithin in Mp3Decode.cpp: std::vector's own
// doubling can ask for a capacity well past the size it was grown to, and a cap on the OUTPUT has to bound the allocation).
// needed <= cap is the caller's to have checked.
void reserveWithin(std::vector<uint8_t>& pcm, std::size_t needed, std::size_t cap) {
    if (needed <= pcm.capacity()) return;
    const std::size_t grown = std::max({pcm.capacity() * 2, kFirstReserveBytes, needed});
    pcm.reserve(std::min(grown, cap));
}

} // namespace

// ID3v2 tags in front of the stream (some taggers put them there) are skipped here and not left to dr_flac, whose own skip
// does not work on a stream it can seek in: it counts the tag, then seeks to byte 42 of the stream as if STREAMINFO ended
// there, and reads the tag's last bytes as a block header (measured on the vendored copy: every tag size fails).
// A tag is "ID3", two version bytes, a flags byte (0x10: a ten-byte footer follows the tag) and a size in four
// 7-bit bytes; one that claims more than the file holds is refused, and one whose size bytes are not 7-bit is not a tag.
bool SkipId3(const uint8_t* data, std::size_t size, std::size_t& skipped, std::string& reason) {
    skipped = 0;
    while (size - skipped >= 10 && std::memcmp(data + skipped, "ID3", 3) == 0) {
        const uint8_t* header = data + skipped;
        if (((header[6] | header[7] | header[8] | header[9]) & 0x80u) != 0) break;
        const std::size_t tag = 10u + ((static_cast<std::size_t>(header[6]) << 21) | (static_cast<std::size_t>(header[7]) << 14) |
                                       (static_cast<std::size_t>(header[8]) << 7) | static_cast<std::size_t>(header[9])) +
                                ((header[5] & 0x10u) != 0 ? 10u : 0u);
        if (tag > size - skipped) {
            reason = "is not a FLAC this engine can decode (its ID3 tag runs past the end of the file)";
            return false;
        }
        skipped += tag;
    }
    if (skipped == size) {
        reason = "is not a FLAC this engine can decode (nothing follows its ID3 tag)";
        return false;
    }
    return true;
}

void FlacSamplesToBytes(const int32_t* samples, std::size_t count, uint16_t bits, uint8_t* out) {
    // Byte by byte, because the clip's contract is little-endian, not the host's order. dr_flac's samples are left-justified in 32 bits
    // whatever the file's depth: the top 16 or the top 24 are the sample.
    for (std::size_t i = 0; i < count; ++i) {
        const auto sample = static_cast<uint32_t>(samples[i]);
        if (bits == 16) {
            out[2 * i] = static_cast<uint8_t>((sample >> 16) & 0xFFu);
            out[2 * i + 1] = static_cast<uint8_t>((sample >> 24) & 0xFFu);
        } else {
            out[3 * i] = static_cast<uint8_t>((sample >> 8) & 0xFFu);
            out[3 * i + 1] = static_cast<uint8_t>((sample >> 16) & 0xFFu);
            out[3 * i + 2] = static_cast<uint8_t>((sample >> 24) & 0xFFu);
        }
    }
}

bool ProbeFlac(const uint8_t* data, std::size_t size, uint64_t& frames, uint16_t& channels, uint32_t& sampleRate, std::string& reason,
               std::size_t maxPcmBytes) {
    frames = 0;
    channels = 0;
    sampleRate = 0;
    if (data == nullptr || size == 0 || size > static_cast<std::size_t>(INT_MAX)) {
        reason = "is empty or too large to probe";
        return false;
    }
    std::size_t skipped = 0;
    if (!SkipId3(data, size, skipped, reason)) return false;
    std::unique_ptr<drflac, FlacCloser> flac;
    {
        std::lock_guard<std::mutex> opening(DecoderOpenLock());
        flac.reset(drflac_open_memory(data + skipped, size - skipped, nullptr));
    }
    if (!flac) {
        reason = "is not a FLAC this engine can decode (no valid native FLAC stream found; FLAC inside Ogg is not read)";
        return false;
    }
    const uint32_t ch = flac->channels;
    const uint64_t total = flac->totalPCMFrameCount;
    if (ch == 0 || ch > 2 || flac->sampleRate == 0) {
        reason = "has a channel count or sample rate the engine does not play";
        return false;
    }
    if (total == 0) {
        reason = "gives no total in its STREAMINFO";
        return false;
    }
    const std::size_t bytesPerSample = flac->bitsPerSample <= 16 ? 2u : 3u;
    if (total > maxPcmBytes / (ch * bytesPerSample)) {
        reason = "decodes to more audio than this engine will hold in one clip";
        return false;
    }
    // A walk to the end with no buffer: dr_flac reads every frame and checks its CRC, and skips the arithmetic that makes samples of it. It counts
    // the frames it could use, so a damaged one anywhere makes the count short, and one past what STREAMINFO names makes it long.
    const uint64_t walked = drflac_read_pcm_frames_s32(flac.get(), total + 1, nullptr);
    if (walked != total) {
        reason = "does not hold the frames its STREAMINFO says";
        return false;
    }
    frames = total;
    channels = static_cast<uint16_t>(ch);
    sampleRate = flac->sampleRate;
    return true;
}

bool DecodeFlac(const uint8_t* data, std::size_t size, FlacPcm& out, std::string& reason, std::size_t maxPcmBytes) {
    out = FlacPcm{};

    if (data == nullptr || size == 0) {
        reason = "is empty";
        return false;
    }
    // LoadOgg and DecodeMp3 refuse the same size for decoders that count in an int; dr_flac counts in size_t, but a file this
    // large would decode to more than any cap, and is refused before it is read in whole.
    if (size > static_cast<std::size_t>(INT_MAX)) {
        reason = "is too large to decode in one piece";
        return false;
    }

    std::size_t skipped = 0;
    if (!SkipId3(data, size, skipped, reason)) return false;

    std::unique_ptr<drflac, FlacCloser> flac;
    {
        // dr_flac sets its CPU capability flags on its first open (a race the library itself marks harmless): one open at a time (core/DecoderOpenLock.hpp).
        std::lock_guard<std::mutex> opening(DecoderOpenLock());
        flac.reset(drflac_open_memory(data + skipped, size - skipped, nullptr));
    }
    if (!flac) {
        // dr_flac reports one failure for all of: no "fLaC" marker, a STREAMINFO block that is missing or cut short, and a
        // stream whose first frame does not parse. They are not told apart because the person reading this does the same
        // thing in each case: look at the file.
        reason = "is not a FLAC this engine can decode (no valid native FLAC stream found; FLAC inside Ogg is not read)";
        return false;
    }

    const uint32_t channels = flac->channels;
    const uint32_t rate = flac->sampleRate;
    // The same channel limit LoadWav, LoadOgg and DecodeMp3 state, and for the same reason: the mixer reads one or two.
    if (channels == 0 || channels > 2) {
        reason = "has unsupported channel count " + std::to_string(channels);
        return false;
    }
    if (rate == 0) {
        reason = "has unsupported sample rate 0";
        return false;
    }
    // Up to sixteen bits a clip holds 16 (what dr_flac returns for fewer is the sample shifted to the top of the 16, so it
    // is exact), deeper than that 24 (deeper than 24 loses its low bits: a 32-bit FLAC is not a thing a mixer that reads
    // floats can keep, and 24 bits are more than a float holds).
    const uint16_t outBits = flac->bitsPerSample <= 16 ? uint16_t{16} : uint16_t{24};
    const std::size_t bytesPerSample = outBits / 8u;

    std::vector<drflac_int32> chunk(kFramesPerPull * channels);
    std::vector<uint8_t> pcm;
    try {
        for (;;) {
            const drflac_uint64 frames = drflac_read_pcm_frames_s32(flac.get(), kFramesPerPull, chunk.data());
            if (frames == 0) break;

            const std::size_t count = static_cast<std::size_t>(frames) * channels;
            const std::size_t bytes = count * bytesPerSample;
            // Written to not overflow: pcm.size() never exceeds the cap.
            if (bytes > maxPcmBytes - pcm.size()) {
                reason = "decodes to more than " + std::to_string(maxPcmBytes) +
                         " bytes of audio, which is more than this engine will hold in one clip";
                return false;
            }

            const std::size_t at = pcm.size();
            reserveWithin(pcm, at + bytes, maxPcmBytes);
            pcm.resize(at + bytes);
            FlacSamplesToBytes(chunk.data(), count, outBits, pcm.data() + at);
        }
    } catch (const std::bad_alloc&) {
        reason = "ran out of memory while decoding";
        return false;
    }

    if (pcm.empty()) {
        reason = "decoded to no audio at all";
        return false;
    }

    out.channels = static_cast<uint16_t>(channels);
    out.sampleRate = rate;
    out.bitsPerSample = outBits;
    out.pcm = std::move(pcm);
    return true;
}

} // namespace Supersonic::detail
