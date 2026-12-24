#pragma once

// FLAC held in memory -> interleaved little-endian PCM, 16 or 24 bits, through dr_flac.
//
// INTERNAL, as Mp3Decode.hpp is: AudioClip::LoadFlac is the API and this is how it decodes, on every platform (there
// is no system FLAC decoder to prefer, so unlike MP3 there is no second path to compare). It is declared in a header
// so the engine's own test can hand it damaged bytes and a small size cap without writing a file for each.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Supersonic::detail {

// The most PCM one FLAC may decode to, in bytes: 256 MiB, as for MP3 (kMp3MaxPcmBytes explains why a cap on the OUTPUT
// is the bound that matters for a codec whose output is many times its input: FLAC is about half the size of the PCM
// it holds, and a file of silence far less).
inline constexpr std::size_t kFlacMaxPcmBytes = std::size_t{256} * 1024 * 1024;

struct FlacPcm {
    uint16_t channels{0};
    uint32_t sampleRate{0};
    uint16_t bitsPerSample{0};   // 16 or 24: what a clip holds (a FLAC of 16 bits or fewer is 16, deeper is 24)
    std::vector<uint8_t> pcm;    // interleaved, little-endian whatever the host's order, 3 bytes a sample when 24
};

// Decodes `size` bytes at `data`. Returns false and leaves `out` empty on anything it will not play, and sets `reason`
// to a fragment that finishes a sentence about the file ("is empty", "has unsupported channel count 3"): the caller
// puts the path in front, as DecodeMp3's callers do.
//
// What it accepts: native FLAC (the "fLaC" marker, with or without ID3v2 tags in front, which are skipped here: dr_flac's own
// skip fails on a stream it can seek in), one or
// two channels, any sample rate but zero, at any depth FLAC allows (4 to 32 bits): up to 16 bits are returned as 16-bit
// samples (shifted left to the top of the 16, exactly), 17 to 24 as 24-bit (exact), and deeper than 24 as 24-bit with the
// low bits dropped. A stream cut short, or damaged part way through, decodes as far as dr_flac can
// follow it and succeeds, which is what DecodeMp3 and LoadOgg do with theirs: the decoder reports the end of the data and
// not why it ended. FLAC inside an Ogg container is not read (the engine's Ogg loader says so of FLAC in Ogg as well).
//
// What it refuses, each with its own reason: no data, more than INT_MAX bytes, a stream that does not open as FLAC, a
// channel count other than one or two, a sample rate of zero, no audio at all after the headers, and PCM beyond
// `maxPcmBytes`.
//
// Nothing the stream says about its own length is believed: STREAMINFO's total sample count is never read, the output
// is grown a chunk at a time from what the decoder actually produced, and no allocation is made for more than
// `maxPcmBytes`. (What dr_flac itself allocates when it opens a stream is the format's to bound, not the file's: one block
// of decoded samples from STREAMINFO's maximum block size, at most 65535 frames of 8 channels, about two megabytes, and
// room for the SEEKTABLE block's points, which a block's 24-bit length bounds at about fifteen. Nothing here seeks, so the
// second is room for a table that is never used; it is released with the decoder.)
bool DecodeFlac(const uint8_t* data, std::size_t size, FlacPcm& out, std::string& reason,
                std::size_t maxPcmBytes = kFlacMaxPcmBytes);

// What DecodeFlac and a FLAC stream (core/AudioStream.hpp) share: the ID3v2 tags in front of a stream, counted in `skipped` (false, with why, when a
// tag runs past the end or nothing follows), and dr_flac's left-justified 32-bit samples as `bits` (16 or 24) little-endian bytes into `out`.
bool SkipId3(const uint8_t* data, std::size_t size, std::size_t& skipped, std::string& reason);
void FlacSamplesToBytes(const int32_t* samples, std::size_t count, uint16_t bits, uint8_t* out);

// The frame count DecodeFlac would produce, read from STREAMINFO and checked by walking every frame without making samples of it (card HK19):
// each frame's CRC must hold and they must add up to the total. False when STREAMINFO gives no total, the stream does not agree with it, or
// DecodeFlac would refuse the file.
bool ProbeFlac(const uint8_t* data, std::size_t size, uint64_t& frames, uint16_t& channels, uint32_t& sampleRate, std::string& reason,
               std::size_t maxPcmBytes = kFlacMaxPcmBytes);

} // namespace Supersonic::detail
