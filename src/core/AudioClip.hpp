#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Supersonic {

// A CLIP'S NUMBERS WITHOUT ITS SAMPLES (card HK19): what AudioClip::ProbeLength reads from a file's headers, the four things the audio
// ledger's length service keeps (core/AudioClipInfo.hpp) and the channel count.
struct AudioLength {
    uint64_t frames{0};
    uint32_t sampleRate{0};
    uint16_t channels{0};
    uint64_t loopStart{0};   // AudioClip::loopStartFrame and loopEndFrame, (0, 0) for none
    uint64_t loopEnd{0};
};

// Decoded PCM audio.
//
// The engine previously linked no audio library of any kind, so there was
// nothing to decode into and nothing to play. This is a deliberately small
// uncompressed-WAV reader: enough to make AudioSourceComponent mean something
// without pulling in a codec dependency.
//
// It has since grown two compressed formats, each decoded whole into the same
// PCM so nothing downstream learns a new format: MP3 (through Media Foundation
// on Windows, through the vendored dr_mp3 everywhere else), and Ogg Vorbis
// through stb_vorbis. Both codecs are single public-domain files compiled in a
// translation unit of their own, beside stb_image.
struct AudioClip {
    uint16_t channels{0};
    uint32_t sampleRate{0};
    uint16_t bitsPerSample{0};
    std::vector<uint8_t> pcm;   // interleaved, little-endian, as stored

    // A loop the FILE carried (S11): frames [loopStartFrame, loopEndFrame) of the clip, in the clip's own sample rate, and
    // (0, 0) for none. A WAV's `smpl` chunk and an Ogg Vorbis file's LOOPSTART/LOOPLENGTH comments fill them (AudioLoopPoints
    // below says exactly how); nothing else does, and a clip made in memory leaves them zero unless the game sets them.
    // They are what a voice that LOOPS wraps inside: the mixer reads them in Add, so the clip plays its intro once and then
    // loops [start, end), and a one-shot ignores them and plays to the end. AudioMixer::SetLoopPointsSeconds overrides them
    // for one live voice. They mean something only when hasLoopPoints() says so; a file whose loop does not fit its audio
    // is loaded with none, never with a loop clamped into place.
    uint64_t loopStartFrame{0};
    uint64_t loopEndFrame{0};

    // BIT DEPTH INCLUDED, and it was not. A clip with samples, a rate and
    // channels but no bitsPerSample passed this and was cached by AddClip -
    // and then never made a sound, because the backend computes its block
    // alignment as channels * (bitsPerSample / 8) and gets zero, which
    // CreateSourceVoice rejects.
    //
    // Nothing on the LoadWav path could reach it: a decoder that got as far as
    // samples had already read the format chunk. It is reachable only by a game
    // that SYNTHESISES its audio and forgets one field - which is the whole
    // reason AddClip exists, and a silent sound is the hardest kind of bug to
    // find. Refused at the door instead.
    bool valid() const {
        return channels > 0 && sampleRate > 0 && bitsPerSample > 0 && !pcm.empty();
    }

    // Whole frames of audio: what a voice plays, and what the ledger's length is made of.
    uint64_t frames() const {
        const uint32_t bytesPerFrame = channels * (bitsPerSample / 8u);
        return bytesPerFrame == 0 ? 0 : static_cast<uint64_t>(pcm.size() / bytesPerFrame);
    }

    // Whether loopStartFrame and loopEndFrame name a loop inside the clip: a start before the end and an end no later
    // than the last frame.
    bool hasLoopPoints() const { return loopEndFrame > loopStartFrame && loopEndFrame <= frames(); }

    float durationSeconds() const {
        if (!valid() || bitsPerSample == 0) return 0.0f;
        const uint32_t bytesPerFrame = channels * (bitsPerSample / 8u);
        if (bytesPerFrame == 0) return 0.0f;
        return static_cast<float>(pcm.size() / bytesPerFrame) / static_cast<float>(sampleRate);
    }

    // Parses a RIFF/WAVE file containing uncompressed PCM or IEEE float.
    // Returns false and leaves the clip empty on anything it does not support,
    // rather than guessing.
    static bool LoadWav(const std::string& path, AudioClip& out, std::string& error);

    // Decodes an MP3 to 16-bit PCM.
    //
    // On Windows through Media Foundation, which ships with the system - so that
    // path adds no third-party dependency, exactly as the XAudio2 backend adds
    // none. On every other platform through dr_mp3 (third_party/dr_libs, compiled
    // in DrMp3Implementation.cpp), because no system decoder is assumed to be
    // there and a game that ships only MP3 would otherwise have no clips at all.
    // Off Windows a stream that decodes to more than 256 MiB is refused, and one cut
    // short or damaged part way through decodes as far as it can be followed.
    //
    // The two decoders agree on sample rate, channel count and waveform but not on
    // where a clip starts or how long it is: Media Foundation's clip comes out as if
    // the first 528 samples of any stream had been cut and a LAME header's Info
    // frame played as silence, while dr_mp3 drops the Info frame, trims the delay
    // and padding the header names, and keeps the first 528 samples of a stream with
    // no header. ARCHITECTURE.md has the measurements. A game that needs the same
    // loop point on every platform decodes its own clips and hands them over with
    // AudioEngine::AddClip.
    //
    // Why at all: the one game in the tree that has recorded audio is Magic
    // Portals, and the original ships 46 mp3s. Converting them would leave
    // derived copies of somebody else's assets lying about; decoding them where
    // they are does not.
    static bool LoadMp3(const std::string& path, AudioClip& out, std::string& error);

    // Decodes an MP3 through dr_mp3 on EVERY platform, Windows included (S11 review): what LoadMp3 is off Windows, and the decode whose length
    // is the same on every machine. LoadMp3 on Windows is Media Foundation, which cuts the first 528 samples of a stream with no header and plays a
    // LAME header's Info frame as silence (see LoadMp3), so its clip is a different length from this one; the audio ledger, whose answers must be
    // the same on every machine (core/AudioLedger.hpp), measures a clip with THIS and not with what plays (LoadForLength). A game that needs the
    // same loop point on every platform decodes its MP3s here and hands the clip to AudioEngine::AddClip. The refusals are LoadMp3's off Windows
    // (the 256 MiB cap included); the path is opened as the other loaders open theirs.
    static bool LoadMp3Portable(const std::string& path, AudioClip& out, std::string& error);

    // Load, except that an MP3 is decoded by LoadMp3Portable on every platform: how a file's LENGTH is read for the audio ledger
    // (AudioClipInfo::Get), so that a clip is the same number of frames on every machine whatever plays it.
    static bool LoadForLength(const std::string& path, AudioClip& out, std::string& error);

    // Whether Load(path) makes the clip LoadForLength(path) would, which is to say whether what plays is what is measured: true for everything
    // but an MP3 where LoadMp3 is Media Foundation (Windows). AudioEngine::LoadClip tells the length service the length of what it decoded only
    // when this is true.
    static bool LoadMatchesLoadForLength(const std::string& path);

    // Decodes an Ogg Vorbis file to interleaved 16-bit PCM.
    //
    // Through stb_vorbis rather than the platform, so unlike LoadMp3 on Windows
    // it needs no system decoder to be present and decodes the same way on every
    // platform the engine builds for. The price is a vendored codec; it is a
    // single public-domain file, compiled in its own TU
    // (StbVorbisImplementation.cpp).
    //
    // Why at all: Penumbra, the second Ethanon port on the engine, ships its
    // sound effects as .ogg, and decoding them where they are keeps the bargain
    // LoadMp3 keeps - no derived copies of somebody else's assets.
    //
    // The whole file is read and decoded here, on the calling thread; Vorbis
    // is real work, not a copy, so a game with long clips loads them before it
    // plays them. One or two channels, as LoadWav and LoadMp3 accept. What
    // stb_vorbis cannot read is refused with a reason: an Ogg stream that is
    // not Vorbis (Opus, FLAC), and floor-0 files from before 2004. A chained
    // file decodes only its first stream, and a file cut short part way
    // through the audio decodes as far as it goes - stb_vorbis reports the end
    // of the data, not why it ended.
    static bool LoadOgg(const std::string& path, AudioClip& out, std::string& error);

    // Decodes a FLAC file to interleaved PCM (S11): 16-bit when the file is 16 bits or fewer, 24-bit when it is deeper.
    //
    // Through dr_flac (third_party/dr_libs, compiled in DrFlacImplementation.cpp, driven by FlacDecode.cpp), the same
    // arrangement as dr_mp3, on every platform: no system decoder is assumed and none is preferred, so a FLAC decodes to the
    // same bytes everywhere (it is lossless, so those bytes are the ones the encoder was given; the test compares a FLAC
    // with the WAV it was made from, bit for bit). One or two channels, as the other loaders accept. The whole file is read
    // and decoded here on the calling thread. A stream cut short or damaged part way through decodes as far as it goes, and
    // one that would decode to more than 256 MiB is refused; FLAC inside an Ogg container is not read.
    static bool LoadFlac(const std::string& path, AudioClip& out, std::string& error);

    // THE LENGTH OF A FILE WITHOUT SYNTHESISING ITS SAMPLES (card HK19): for a track that is streamed, which the ledger must measure without
    // decoding it all. True only with exactly the numbers LoadForLength(path) would give (an MP3 through dr_mp3, on every platform). False when
    // the headers cannot prove them, in `error` why: the caller then decodes whole, for the length only. Not proven, among others, are an Ogg
    // stream with a page missing, damaged or added, or whose page positions are not what its packets decode to (it does not start at sample 0, it
    // was trimmed or joined by stream copy, or does not say where it ends; the frames are counted from the packets' block sizes); a FLAC whose STREAMINFO
    // gives no total, a wrong one or whose frames do not add up to it; an MP3 whose frames change format; and anything LoadForLength refuses. One
    // exception is known: an MP3 damaged inside a frame's compressed data, with its frame headers intact, can probe a frame or two longer than it
    // decodes (the probe does not reconstruct the audio, so it cannot see that the decoder would drop a frame); that answer is the same on every
    // machine. A WAV has nothing to synthesise and is loaded.
    static bool ProbeLength(const std::string& path, AudioLength& out, std::string& error);

    // Decodes by the file's extension: .wav through LoadWav, .mp3 through
    // LoadMp3, .ogg through LoadOgg, .flac through LoadFlac, anything else
    // refused by name. Case-insensitive.
    static bool Load(const std::string& path, AudioClip& out, std::string& error);
};

// Where a clip's own loop comes from, as pure functions so a test can hand them every shape of damage (S11).
//
// A loop in a file is somebody else's claim about the audio, made by a tool that may not have been the one that cut the
// audio, so each of these returns a loop ONLY when the claim is usable as it stands: a start before an end, an end inside
// the clip, and not the whole clip (which is no loop, and is stored as none so that "has a loop" means "has a loop
// that is not the clip"). A claim that does not fit is refused, never clamped: a loop moved to make it fit is a loop in
// the wrong place, where the whole clip is at least the sound the file's author heard. On false, start and end are zero.
namespace AudioLoopPoints {

// Whether [start, end) is a usable loop of a clip of `frames` frames.
bool IsUsable(uint64_t start, uint64_t end, uint64_t frames);

// The first loop of a WAV `smpl` chunk, given the chunk's BODY (the bytes after its eight-byte header): a 36-byte header
// whose last word is the number of loops, then 24-byte loop records of (cue id, type, start, end, fraction, play count).
// The end the file stores is the INCLUSIVE last frame of the loop, so the loop is [start, end + 1). Only a forward loop
// (type 0) is read: a ping-pong or backward loop played forward would be a different sound, so those are none; the play
// count is ignored (a voice that loops loops for good), and so are the loops after the first.
bool FromSmpl(const uint8_t* body, std::size_t size, uint64_t frames, uint64_t& start, uint64_t& end);

// A loop from Vorbis comments, each of the form "NAME=value" (names compare without regard to case, as the Vorbis
// comment specification says, and the first of a name wins): LOOPSTART, the first looped frame, which is required, and
// LOOPLENGTH, the number of frames in the loop, which is optional (without it the loop runs to the end of the clip). A
// value is decimal digits, with spaces around them allowed and nothing else (no sign, no hexadecimal, no fraction); a
// value that is not, one that overflows, a LOOPLENGTH of zero and a loop that ends past the clip are all none.
bool FromVorbisTags(const std::vector<std::string>& comments, uint64_t frames, uint64_t& start, uint64_t& end);

} // namespace AudioLoopPoints

} // namespace Supersonic
