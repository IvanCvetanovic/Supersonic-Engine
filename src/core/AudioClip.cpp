#include "core/AudioClip.hpp"
#include "core/AssetIO.hpp"

#include "core/DecoderOpenLock.hpp"
#include "core/FlacDecode.hpp"
#include "core/Mp3Decode.hpp"
#include "core/VorbisShape.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <climits>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>

// Declarations only. The implementation is compiled once, with its warnings
// silenced, in StbVorbisImplementation.cpp; this file stays at /W4.
#define STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>

#if defined(_WIN32)
// Media Foundation decodes MP3 and ships with Windows, so this costs no
// third-party dependency - the same bargain the XAudio2 backend strikes.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <wrl/client.h>
#endif

namespace Supersonic {

namespace {

constexpr uint16_t kFormatPcm = 0x0001;
constexpr uint16_t kFormatFloat = 0x0003;
constexpr uint16_t kFormatExtensible = 0xFFFE;

uint16_t readU16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

uint32_t readU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8)
         | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

// The file's extension, lowered. Empty when it has none.
std::string extensionOf(const std::string& path) {
    const std::size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return {};
    const std::size_t slash = path.find_last_of("/\\");
    if (slash != std::string::npos && dot < slash) return {};
    std::string ext = path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

// The whole of a file, for a decoder that reads from memory, refused the way LoadOgg and LoadMp3 refuse the same mistakes: a
// file that is not there, one that is empty, and one too large for the decoders that count their input in an int.
bool readWholeFile(const std::string& path, std::vector<uint8_t>& bytes, std::string& error) {
    if (AssetIO::Mounted(path)) {   // out of a mounted source (HU12): the same refusals, in the same words
        std::string why;
        if (!AssetIO::Read(path, bytes, why)) {
            error = "cannot open " + path + ": " + why;
            return false;
        }
        if (bytes.empty()) {
            error = path + " is empty";
            return false;
        }
        if (bytes.size() > static_cast<size_t>(INT_MAX)) {
            error = path + " is too large to decode in one piece";
            return false;
        }
        return true;
    }
#if defined(_WIN32)
    // The engine's paths are UTF-8 (the Media Foundation path of LoadMp3 converts them the same way), and a narrow std::ifstream reads them in
    // the ANSI code page: a file whose name is not ASCII was found by Media Foundation and not here. LoadMp3Portable reads through this on
    // Windows too, now that the ledger measures an MP3 with dr_mp3 there (S11 review), so the sound the ledger could measure is the one that plays.
    std::ifstream file;
    const int wide = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    if (wide > 0) {
        std::wstring wpath(static_cast<std::size_t>(wide), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wpath.data(), wide);
        wpath.resize(static_cast<std::size_t>(wide - 1));   // drop the terminator
        file.open(std::filesystem::path(wpath), std::ios::binary | std::ios::ate);
    } else {
        file.open(path, std::ios::binary | std::ios::ate);
    }
#else
    std::ifstream file(path, std::ios::binary | std::ios::ate);
#endif
    if (!file.is_open()) {
        error = "cannot open " + path;
        return false;
    }
    // tellg is -1 on a stream that cannot say where it is. Refused rather than truncated into a length that is not the file's.
    const std::streamoff size = file.tellg();
    if (size < 0) {
        error = "cannot read the size of " + path;
        return false;
    }
    if (size == 0) {
        error = path + " is empty";
        return false;
    }
    if (size > INT_MAX) {
        error = path + " is too large to decode in one piece";
        return false;
    }
    bytes.resize(static_cast<size_t>(size));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!file) {
        error = "read error on " + path;
        return false;
    }
    return true;
}

// How many frames LoadOgg asks stb_vorbis for at a time. A buffer size, not a
// limit - the loop pulls until the stream ends - and the step
// stb_vorbis_decode_memory itself grows by.
constexpr int kVorbisFramesPerPull = 4096;

// stb_vorbis is C: its decoder is released by a function, not a destructor,
// and every early return in LoadOgg has to release it.
struct VorbisCloser {
    void operator()(stb_vorbis* decoder) const { stb_vorbis_close(decoder); }
};

// stb_vorbis says why it refused a file with a number. The ones a person can
// act on are said in words; the rest keep the number, which is what to look up
// in stb_vorbis.c's STBVorbisError.
std::string vorbisRefusal(const std::string& path, int code, const std::vector<uint8_t>& bytes) {
    switch (code) {
    case VORBIS_missing_capture_pattern:
        // stb_vorbis says this of ANY page it expected and did not find, the
        // first included - so a Vorbis file cut short after its first page
        // would be reported as "not Ogg", and whoever reads that goes looking
        // at the format instead of the copy. The first four bytes tell them apart.
        if (bytes.size() >= 4 && std::memcmp(bytes.data(), "OggS", 4) == 0) {
            return path + " is cut short or damaged after its first Ogg page";
        }
        return path + " is not an Ogg file";
    case VORBIS_invalid_first_page:
    case VORBIS_ogg_skeleton_not_supported:
        // Also what a truncated identification header produces, which is why
        // this does not claim to know what the stream is instead.
        return path + " does not begin with a Vorbis stream (Opus and FLAC in Ogg are not read)";
    case VORBIS_feature_not_supported:
        return path + " uses Vorbis floor 0, which predates 2004 and is not decoded";
    case VORBIS_unexpected_eof:
        return path + " ends inside its Vorbis headers";
    case VORBIS_outofmem:
        return "out of memory decoding " + path;
    default:
        return "cannot decode " + path + " as Ogg Vorbis (stb_vorbis error " +
               std::to_string(code) + ")";
    }
}

#if defined(_WIN32)

// Media Foundation is started once per process and never shut down.
//
// Deliberate: MFShutdown is per-process too, and a clip decoded on one thread
// while another is shutting the platform down is a crash in somebody else's
// library. The cost of leaving it up is a handful of pages for the lifetime of
// a process that has already loaded a GPU driver.
bool startMediaFoundation(std::string& error) {
    // Once, by call_once (card X4, step 2): these were three function-local statics read and written with no lock (`tried`, `started`, `failure`), which is a race the day a clip
    // decodes on a worker while another decodes on the main thread. call_once makes every caller wait for the first to finish and then read what it left. Not compiled on the cloud
    // box (it is the Windows branch): the hand-off asks for the MSVC build and a clip decoded on a worker.
    static std::once_flag once;
    static bool started = false;
    static std::string failure;
    std::call_once(once, [] {
        // COINIT_MULTITHREADED: the engine's own threads may decode, and MF is
        // happy either way. CoInitializeEx returning S_FALSE means this thread
        // was already initialised, which is not a failure.
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (com != S_OK && com != S_FALSE && com != RPC_E_CHANGED_MODE) {
            failure = "CoInitializeEx failed";
        } else if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
            failure = "MFStartup failed";
        } else {
            started = true;
        }
    });
    if (!started) error = failure;
    return started;
}

#endif

// ---- the Ogg structure check of AudioClip::ProbeLength (card HK19) ----

// The CRC an Ogg page carries: polynomial 0x04c11db7, starting at zero, most significant bit first, over the whole page with the CRC
// field itself read as zero. The table is made once (C++ makes a function-local static's initialisation safe).
uint32_t oggPageCrc(const uint8_t* page, size_t length) {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> made{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t value = i << 24;
            for (int k = 0; k < 8; ++k) value = (value & 0x80000000u) != 0 ? (value << 1) ^ 0x04c11db7u : value << 1;
            made[i] = value;
        }
        return made;
    }();
    uint32_t crc = 0;
    for (size_t i = 0; i < length; ++i) {
        const uint8_t byte = (i >= 22 && i < 26) ? uint8_t{0} : page[i];
        crc = (crc << 8) ^ table[((crc >> 24) ^ byte) & 0xFFu];
    }
    return crc;
}

// A packet of the stream, as far as the count of its samples needs it: its first two bytes (where the type, the mode and the window flags are), and,
// for the last packet to end on a page, that page's granule position and whether it is the last page.
struct OggPacket {
    uint8_t head[2]{0, 0};
    bool positioned{false};
    bool lastPage{false};
    uint32_t position{0};   // the low 32 bits of the granule position, which is all stb_vorbis keeps
};

// Whether the bytes are one whole Ogg stream: pages one after another from the first byte to the last, each with a right CRC, one serial number,
// sequence numbers that count from zero, the first marked as the beginning and the last, and only the last, as the end, and granule positions that
// never go back. A decoder that walks such a stream reads all of it, so the position of its last page is where it ends. Damage anywhere, a missing
// page, a cut, bytes before or after: false. `packets` receives every packet of the stream, the three header ones included.
bool oggIsWhole(const std::vector<uint8_t>& bytes, std::vector<OggPacket>& packets) {
    packets.clear();
    size_t at = 0;
    uint32_t serial = 0;
    uint32_t sequence = 0;
    uint64_t granule = 0;
    bool ended = false;
    bool open = false;   // a packet that goes on into the next page
    while (at < bytes.size()) {
        if (ended || bytes.size() - at < 27 || std::memcmp(bytes.data() + at, "OggS", 4) != 0 || bytes[at + 4] != 0) return false;
        const uint8_t* page = bytes.data() + at;
        const uint8_t flags = page[5];
        const size_t segments = page[26];
        if (bytes.size() - at < 27 + segments) return false;
        size_t length = 27 + segments;
        for (size_t i = 0; i < segments; ++i) length += page[27 + i];
        if (bytes.size() - at < length) return false;
        if (oggPageCrc(page, length) != readU32(page + 22)) return false;
        const uint32_t pageSerial = readU32(page + 14);
        if (sequence == 0) serial = pageSerial;
        if (pageSerial != serial || readU32(page + 18) != sequence) return false;
        if (((flags & 0x02u) != 0) != (sequence == 0)) return false;
        if (((flags & 0x01u) != 0) != open) return false;
        const uint64_t position = static_cast<uint64_t>(readU32(page + 6)) | (static_cast<uint64_t>(readU32(page + 10)) << 32);
        if (position != UINT64_MAX) {
            if (position < granule) return false;
            granule = position;
        }
        ended = (flags & 0x04u) != 0;
        size_t data = 27 + segments;
        size_t lastEnded = SIZE_MAX;   // the last packet of this page to end on it, which is the one the page's position names
        for (size_t i = 0; i < segments; ++i) {
            const size_t size = page[27 + i];
            if (!open) {
                OggPacket packet;
                if (size > 0) packet.head[0] = page[data];
                if (size > 1) packet.head[1] = page[data + 1];
                packets.push_back(packet);
            }
            open = size == 255;
            if (!open) lastEnded = packets.size() - 1;
            data += size;
        }
        if (position != UINT64_MAX && lastEnded != SIZE_MAX) {
            packets[lastEnded].positioned = true;
            packets[lastEnded].lastPage = ended;
            packets[lastEnded].position = static_cast<uint32_t>(position);
        }
        ++sequence;
        at += length;
    }
    return ended && !open;
}

// The frames stb_vorbis's whole decode hands out for these packets, worked out from their block sizes alone (no audio is decoded), or false when
// a page's position is not what its packets decode to. That is a stream cut out of a longer one by stream copy, or joined from two, or re-numbered
// part way: stb_vorbis moves its idea of where it is to each page's position and hands out every sample all the same, so the last page's position
// is not the length of the clip (and a seek, which goes by positions, would land elsewhere). Mirrors vorbis_decode_initial,
// vorbis_decode_packet_rest and vorbis_finish_frame of the vendored stb_vorbis 1.22, the last page's cut of its final block included.
bool vorbisFrames(const std::vector<OggPacket>& packets, const detail::VorbisShape& shape, uint64_t& frames) {
    frames = 0;
    if (shape.modes < 1 || shape.modes > 64) return false;
    const int modeBits = static_cast<int>(std::bit_width(static_cast<unsigned int>(shape.modes - 1)));
    uint32_t location = 0;   // stb's current_loc: unsigned, and below zero (wrapped) before the first block, as stb's is
    int deferred = 0;        // what stb still has to drop from the start of the next block
    bool first = true;
    constexpr size_t kHeaderPackets = 3;
    for (size_t i = kHeaderPackets; i < packets.size(); ++i) {
        const OggPacket& packet = packets[i];
        const uint32_t bits = static_cast<uint32_t>(packet.head[0]) | (static_cast<uint32_t>(packet.head[1]) << 8);
        if ((bits & 1u) != 0) continue;   // not an audio packet: stb skips it
        const uint32_t mode = (bits >> 1) & ((1u << modeBits) - 1u);
        if (mode >= static_cast<uint32_t>(shape.modes)) return false;
        const bool isLong = shape.longMode[mode] != 0;
        const int n = isLong ? shape.longBlock : shape.shortBlock;
        const bool previousLong = isLong && ((bits >> (1 + modeBits)) & 1u) != 0;
        const bool nextLong = isLong && ((bits >> (2 + modeBits)) & 1u) != 0;
        const int half = n / 2;
        int left = (isLong && !previousLong) ? (n - shape.shortBlock) / 4 : 0;
        const int right = (isLong && !nextLong) ? (3 * n - shape.shortBlock) / 4 : half;
        const int rightEnd = (isLong && !nextLong) ? (3 * n + shape.shortBlock) / 4 : n;
        if (first) {
            location = 0u - static_cast<uint32_t>(half);
            deferred = n - rightEnd;
        } else if (deferred != 0) {
            if (deferred >= right - left) {
                deferred -= right - left;
                left = right;
            } else {
                left += deferred;
                deferred = 0;
            }
        }
        int handed = right - left;
        if (packet.positioned && packet.lastPage && packet.position < location + static_cast<uint32_t>(rightEnd - left)) {
            handed = packet.position < location ? 0 : std::min(handed, static_cast<int>(packet.position - location));
        } else {
            if (packet.positioned && packet.position - static_cast<uint32_t>(half - left) != location) return false;
            location += static_cast<uint32_t>(right - left);
        }
        if (!first) frames += static_cast<uint64_t>(handed);
        first = false;
    }
    return !first;
}

} // namespace

bool AudioClip::ProbeLength(const std::string& path, AudioLength& out, std::string& error) {
    out = AudioLength{};
    const std::string ext = extensionOf(path);
    if (ext == ".wav") {
        AudioClip clip;
        if (!LoadWav(path, clip, error)) return false;
        out = AudioLength{clip.frames(), clip.sampleRate, clip.channels, clip.loopStartFrame, clip.loopEndFrame};
        return out.frames > 0;
    }
    if (ext != ".mp3" && ext != ".ogg" && ext != ".flac") {
        error = path + " is not a sound this engine reads (.wav, .mp3, .ogg or .flac)";
        return false;
    }

    std::vector<uint8_t> bytes;
    if (!readWholeFile(path, bytes, error)) return false;

    std::string reason;
    if (ext == ".mp3") {
        if (!detail::ProbeMp3(bytes.data(), bytes.size(), out.frames, out.channels, out.sampleRate, reason)) {
            error = path + " " + reason;
            return false;
        }
        return true;
    }
    if (ext == ".flac") {
        if (!detail::ProbeFlac(bytes.data(), bytes.size(), out.frames, out.channels, out.sampleRate, reason)) {
            error = path + " " + reason;
            return false;
        }
        return true;
    }

    std::vector<OggPacket> packets;
    if (!oggIsWhole(bytes, packets)) {
        error = path + " is not a whole Ogg stream (a page is missing, damaged or added, or the end is not marked)";
        return false;
    }
    int code = 0;
    std::unique_ptr<stb_vorbis, VorbisCloser> decoder;
    {
        std::lock_guard<std::mutex> opening(DecoderOpenLock());
        decoder.reset(stb_vorbis_open_memory(bytes.data(), static_cast<int>(bytes.size()), &code, nullptr));
    }
    if (!decoder) {
        error = vorbisRefusal(path, code, bytes);
        return false;
    }
    const stb_vorbis_info info = stb_vorbis_get_info(decoder.get());
    if (info.channels <= 0 || info.channels > 2) {
        error = path + " has unsupported channel count " + std::to_string(info.channels);
        return false;
    }
    const unsigned int length = stb_vorbis_stream_length_in_samples(decoder.get());
    uint64_t decoded = 0;
    if (length == 0 || length == 0xFFFFFFFFu || !vorbisFrames(packets, detail::ShapeOfVorbis(decoder.get()), decoded) || decoded != length) {
        error = path + " does not say its length in a way that can be trusted (its pages' positions are not what its packets decode to: it does not "
                       "start at sample zero, it was trimmed or joined without re-encoding, or it does not end where its last page says)";
        return false;
    }
    out.frames = length;
    out.channels = static_cast<uint16_t>(info.channels);
    out.sampleRate = info.sample_rate;
    const stb_vorbis_comment comments = stb_vorbis_get_comment(decoder.get());
    std::vector<std::string> tags;
    for (int i = 0; i < comments.comment_list_length; ++i) {
        if (comments.comment_list != nullptr && comments.comment_list[i] != nullptr) tags.emplace_back(comments.comment_list[i]);
    }
    AudioLoopPoints::FromVorbisTags(tags, out.frames, out.loopStart, out.loopEnd);
    return true;
}

bool AudioClip::Load(const std::string& path, AudioClip& out, std::string& error) {
    const std::string ext = extensionOf(path);
    if (ext == ".wav") return LoadWav(path, out, error);
    if (ext == ".mp3") return LoadMp3(path, out, error);
    if (ext == ".ogg") return LoadOgg(path, out, error);
    if (ext == ".flac") return LoadFlac(path, out, error);
    out = AudioClip{};
    error = path + " is not a sound this engine reads (.wav, .mp3, .ogg or .flac)";
    return false;
}

bool AudioClip::LoadOgg(const std::string& path, AudioClip& out, std::string& error) {
    out = AudioClip{};

    // Declared before the decoder, so destroyed after it: stb_vorbis reads straight out of this buffer for as long as it is open.
    std::vector<uint8_t> bytes;
    if (AssetIO::Mounted(path)) {
        if (!readWholeFile(path, bytes, error)) return false;
    } else {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file.is_open()) {
            error = "cannot open " + path;
            return false;
        }

        // tellg is -1 on a stream that cannot say where it is, and stb_vorbis
        // takes the length as an int. Both are refused rather than truncated into
        // a length that is not the file's.
        const std::streamoff size = file.tellg();
        if (size < 0) {
            error = "cannot read the size of " + path;
            return false;
        }
        if (size == 0) {
            error = path + " is empty";
            return false;
        }
        if (size > INT_MAX) {
            error = path + " is too large to decode in one piece";
            return false;
        }

        bytes.resize(static_cast<size_t>(size));
        file.seekg(0);
        file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!file) {
            error = "read error on " + path;
            return false;
        }
    }

    // From memory rather than stb_vorbis_decode_filename, which opens the path
    // with fopen: this way a missing file and a file that is not Vorbis give
    // different answers, and the path is opened the way LoadWav opens it.
    int code = 0;
    std::unique_ptr<stb_vorbis, VorbisCloser> decoder;
    {
        // stb_vorbis writes its CRC table on every open: one open at a time (core/DecoderOpenLock.hpp).
        std::lock_guard<std::mutex> opening(DecoderOpenLock());
        decoder.reset(stb_vorbis_open_memory(bytes.data(), static_cast<int>(bytes.size()), &code, nullptr));
    }
    if (!decoder) {
        error = vorbisRefusal(path, code, bytes);
        return false;
    }

    // The same channel limit LoadWav and LoadMp3 state, and for the same
    // reason: the backend computes its block alignment from it. Checked before
    // decoding rather than after, because the headers already say, and a file
    // that will be refused should not cost its whole decode first.
    const stb_vorbis_info info = stb_vorbis_get_info(decoder.get());
    if (info.channels <= 0 || info.channels > 2) {
        error = path + " has unsupported channel count " + std::to_string(info.channels);
        return false;
    }
    const int channels = info.channels;

    std::vector<short> chunk(static_cast<size_t>(kVorbisFramesPerPull) * static_cast<size_t>(channels));
    std::vector<uint8_t> pcm;
    for (;;) {
        const int frames = stb_vorbis_get_samples_short_interleaved(
            decoder.get(), channels, chunk.data(), static_cast<int>(chunk.size()));
        if (frames <= 0) break;

        // Byte by byte, because the clip's contract is little-endian, not the
        // host's order. LoadWav and LoadMp3 get that for free by copying bytes
        // that are already little-endian; these are shorts.
        const size_t count = static_cast<size_t>(frames) * static_cast<size_t>(channels);
        const size_t at = pcm.size();
        pcm.resize(at + count * 2);
        for (size_t i = 0; i < count; ++i) {
            const auto sample = static_cast<uint16_t>(chunk[i]);
            pcm[at + 2 * i] = static_cast<uint8_t>(sample & 0xFFu);
            pcm[at + 2 * i + 1] = static_cast<uint8_t>(sample >> 8);
        }
    }

    if (pcm.empty()) {
        error = path + " decoded to no audio at all";
        return false;
    }

    out.channels = static_cast<uint16_t>(channels);
    out.sampleRate = info.sample_rate;
    out.bitsPerSample = 16;
    out.pcm = std::move(pcm);

    // The loop the file's comments name, if any (LOOPSTART and LOOPLENGTH), judged against the frames that were decoded: the
    // headers are read already, and a loop is a claim about this audio, so it is checked against the audio there is.
    const stb_vorbis_comment comments = stb_vorbis_get_comment(decoder.get());
    std::vector<std::string> tags;
    for (int i = 0; i < comments.comment_list_length; ++i) {
        if (comments.comment_list != nullptr && comments.comment_list[i] != nullptr) tags.emplace_back(comments.comment_list[i]);
    }
    AudioLoopPoints::FromVorbisTags(tags, out.frames(), out.loopStartFrame, out.loopEndFrame);
    return true;
}

bool AudioClip::LoadFlac(const std::string& path, AudioClip& out, std::string& error) {
    out = AudioClip{};

    // Read whole and decoded from memory, as LoadOgg and LoadMp3 do, so the path is opened the way they open it and the same
    // mistakes read the same. The decoder's own refusals say what was wrong with the bytes.
    std::vector<uint8_t> bytes;
    if (!readWholeFile(path, bytes, error)) return false;

    detail::FlacPcm decoded;
    std::string reason;
    if (!detail::DecodeFlac(bytes.data(), bytes.size(), decoded, reason)) {
        error = path + " " + reason;
        return false;
    }

    out.channels = decoded.channels;
    out.sampleRate = decoded.sampleRate;
    out.bitsPerSample = decoded.bitsPerSample;
    out.pcm = std::move(decoded.pcm);
    return true;
}

namespace AudioLoopPoints {

namespace {

// A value of a Vorbis comment as a number: ASCII digits, with spaces allowed around them, and nothing else. False for anything
// that is not, and for a value that does not fit 64 bits.
bool parseDecimal(const std::string& text, std::size_t from, uint64_t& value) {
    std::size_t i = from;
    std::size_t last = text.size();
    while (i < last && text[i] == ' ') ++i;
    while (last > i && text[last - 1] == ' ') --last;
    if (i == last) return false;
    uint64_t v = 0;
    for (; i < last; ++i) {
        if (text[i] < '0' || text[i] > '9') return false;
        const uint64_t digit = static_cast<uint64_t>(text[i] - '0');
        if (v > (UINT64_MAX - digit) / 10u) return false;
        v = v * 10u + digit;
    }
    value = v;
    return true;
}

// Whether the comment's name (the text before its first '=') is `wanted`, without regard to ASCII case, and where its value starts.
bool isField(const std::string& comment, const char* wanted, std::size_t& valueAt) {
    const std::size_t equals = comment.find('=');
    if (equals == std::string::npos) return false;
    const std::size_t length = std::strlen(wanted);
    if (equals != length) return false;
    for (std::size_t i = 0; i < length; ++i) {
        const char c = comment[i];
        const char lower = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        const char want = (wanted[i] >= 'A' && wanted[i] <= 'Z') ? static_cast<char>(wanted[i] - 'A' + 'a') : wanted[i];
        if (lower != want) return false;
    }
    valueAt = equals + 1;
    return true;
}

} // namespace

bool IsUsable(uint64_t start, uint64_t end, uint64_t frames) {
    return end > start && end <= frames && !(start == 0 && end == frames);
}

bool FromSmpl(const uint8_t* body, std::size_t size, uint64_t frames, uint64_t& start, uint64_t& end) {
    start = 0;
    end = 0;
    constexpr std::size_t kHeaderBytes = 36;
    constexpr std::size_t kLoopBytes = 24;
    if (body == nullptr || size < kHeaderBytes + kLoopBytes) return false;
    // The header's last word says how many loops follow; only the first is read, and only if the chunk holds it (a count that
    // says more than the chunk holds is not believed, and one that says none is none).
    if (readU32(body + 28) == 0) return false;
    const uint8_t* loop = body + kHeaderBytes;
    if (readU32(loop + 4) != 0) return false;   // forward only
    const uint64_t first = readU32(loop + 8);
    const uint64_t last = readU32(loop + 12);   // INCLUSIVE: the frame the loop ends on
    if (!IsUsable(first, last + 1, frames)) return false;
    start = first;
    end = last + 1;
    return true;
}

bool FromVorbisTags(const std::vector<std::string>& comments, uint64_t frames, uint64_t& start, uint64_t& end) {
    start = 0;
    end = 0;
    bool sawStart = false;
    bool sawLength = false;
    bool startOk = false;
    bool lengthOk = false;
    uint64_t first = 0;
    uint64_t length = 0;
    for (const std::string& comment : comments) {
        std::size_t at = 0;
        if (!sawStart && isField(comment, "LOOPSTART", at)) {
            sawStart = true;
            startOk = parseDecimal(comment, at, first);
        } else if (!sawLength && isField(comment, "LOOPLENGTH", at)) {
            sawLength = true;
            lengthOk = parseDecimal(comment, at, length);
        }
    }
    if (!sawStart || !startOk) return false;
    uint64_t last = frames;   // no length: to the end of the clip
    if (sawLength) {
        // A length that is not a number is not "to the end": whoever wrote it meant a loop that is not the clip's tail.
        if (!lengthOk || length == 0 || first > UINT64_MAX - length) return false;
        last = first + length;
    }
    if (!IsUsable(first, last, frames)) return false;
    start = first;
    end = last;
    return true;
}

} // namespace AudioLoopPoints

bool AudioClip::LoadMp3Portable(const std::string& path, AudioClip& out, std::string& error) {
    out = AudioClip{};

    // dr_mp3 (Mp3Decode.cpp), on every platform. The file is read whole and decoded from memory, as LoadOgg and LoadFlac do, so the path
    // is opened the way they open it and the same mistakes read the same: a missing file, an empty one, one too large for the decoder to
    // count. The decoder's own refusals say what was wrong with the bytes.
    std::vector<uint8_t> bytes;
    if (!readWholeFile(path, bytes, error)) return false;

    detail::Mp3Pcm decoded;
    std::string reason;
    if (!detail::DecodeMp3(bytes.data(), bytes.size(), decoded, reason)) {
        error = path + " " + reason;
        return false;
    }

    out.channels = decoded.channels;
    out.sampleRate = decoded.sampleRate;
    out.bitsPerSample = 16;
    out.pcm = std::move(decoded.pcm);
    return true;
}

bool AudioClip::LoadForLength(const std::string& path, AudioClip& out, std::string& error) {
    if (extensionOf(path) == ".mp3") return LoadMp3Portable(path, out, error);
    return Load(path, out, error);
}

bool AudioClip::LoadMatchesLoadForLength(const std::string& path) {
#if defined(_WIN32)
    return extensionOf(path) != ".mp3";   // Media Foundation plays an MP3 there, and its length is not the portable one
#else
    (void)path;
    return true;
#endif
}

bool AudioClip::LoadMp3(const std::string& path, AudioClip& out, std::string& error) {
#if !defined(_WIN32)
    // dr_mp3 wherever Media Foundation is not. Windows keeps Media Foundation, below: it ships with the system, and what it decodes is
    // what Windows games have always been given.
    return LoadMp3Portable(path, out, error);
#else
    // Every refusal leaves the clip empty, as LoadWav and LoadMp3Portable do. Most of the refusals below never reached `out`, so a failed load into a
    // clip that already held a sound left that sound in place, and a caller could play it under the new name.
    out = AudioClip{};
    // Media Foundation opens a path of the disk, so an MP3 a mounted source holds is decoded by dr_mp3 here too (HU12).
    if (AssetIO::Mounted(path)) return LoadMp3Portable(path, out, error);
    using Microsoft::WRL::ComPtr;

    if (!startMediaFoundation(error)) return false;

    // MF takes a wide path. The engine's paths are UTF-8.
    const int wide = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    if (wide <= 0) {
        error = "cannot express " + path + " as a wide path";
        return false;
    }
    std::wstring wpath(static_cast<std::size_t>(wide), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wpath.data(), wide);
    wpath.resize(static_cast<std::size_t>(wide - 1)); // drop the terminator

    ComPtr<IMFSourceReader> reader;
    HRESULT hr = MFCreateSourceReaderFromURL(wpath.c_str(), nullptr, reader.GetAddressOf());
    if (FAILED(hr)) {
        // The common causes are a missing file and a file that is not audio at
        // all; MF does not distinguish them in a way worth repeating here.
        error = "cannot open " + path + " as an MP3";
        return false;
    }

    // Ask for interleaved 16-bit PCM. MF inserts its own decoder to satisfy
    // this, which is the whole point: the clip contract is PCM.
    ComPtr<IMFMediaType> wanted;
    if (FAILED(MFCreateMediaType(wanted.GetAddressOf())) ||
        FAILED(wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio)) ||
        FAILED(wanted->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM)) ||
        FAILED(wanted->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16))) {
        error = "cannot ask for PCM from " + path;
        return false;
    }
    hr = reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM),
                                     nullptr, wanted.Get());
    if (FAILED(hr)) {
        error = path + " holds no audio stream this engine can decode";
        return false;
    }

    // What MF settled on, which is where the rate and channel count come from.
    ComPtr<IMFMediaType> actual;
    hr = reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM),
                                     actual.GetAddressOf());
    UINT32 channels = 0;
    UINT32 rate = 0;
    UINT32 bits = 0;
    if (FAILED(hr) || FAILED(actual->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels)) ||
        FAILED(actual->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate)) ||
        FAILED(actual->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits))) {
        error = "cannot read the decoded format of " + path;
        return false;
    }
    // The same limits LoadWav states, and for the same reason: the backend
    // computes its block alignment from these.
    if (channels == 0 || channels > 2) {
        error = path + " has unsupported channel count " + std::to_string(channels);
        return false;
    }
    if (bits != 16) {
        error = path + " decoded to " + std::to_string(bits) + "-bit rather than 16";
        return false;
    }

    std::vector<uint8_t> pcm;
    for (;;) {
        DWORD flags = 0;
        ComPtr<IMFSample> sample;
        hr = reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, nullptr,
                                &flags, nullptr, sample.GetAddressOf());
        if (FAILED(hr)) {
            error = "decoding " + path + " failed part way through";
            return false;
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
        // A format change mid-file would invalidate the rate and channels read
        // above, so it is refused rather than silently mixed.
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            error = path + " changes format part way through";
            return false;
        }
        if (!sample) continue; // a gap in the stream, not an error

        ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(sample->ConvertToContiguousBuffer(buffer.GetAddressOf()))) {
            error = "cannot read a decoded buffer of " + path;
            return false;
        }
        BYTE* data = nullptr;
        DWORD length = 0;
        if (FAILED(buffer->Lock(&data, nullptr, &length))) {
            error = "cannot lock a decoded buffer of " + path;
            return false;
        }
        pcm.insert(pcm.end(), data, data + length);
        buffer->Unlock();
    }

    if (pcm.empty()) {
        error = path + " decoded to no audio at all";
        return false;
    }

    out.channels = static_cast<uint16_t>(channels);
    out.sampleRate = rate;
    out.bitsPerSample = static_cast<uint16_t>(bits);
    out.pcm = std::move(pcm);
    return true;
#endif
}

bool AudioClip::LoadWav(const std::string& path, AudioClip& out, std::string& error) {
    out = AudioClip{};

    // Every refusal leaves the clip empty, as LoadOgg and LoadMp3 document: by the
    // time most of them are decided the fmt chunk has filled in the channels, the
    // rate and the depth, and a clip that says it is valid after a failed load is
    // one a caller can play.
    const auto refuse = [&](std::string message) {
        error = std::move(message);
        out = AudioClip{};
        return false;
    };

    std::vector<uint8_t> bytes;
    if (AssetIO::Mounted(path)) {
        std::string why;
        if (!AssetIO::Read(path, bytes, why)) {
            error = "cannot open " + path + ": " + why;
            return false;
        }
        if (static_cast<unsigned long long>(bytes.size()) > 0xFFFFFFFFull) {
            error = path + " is not a size a WAV file can be";
            return false;
        }
        if (bytes.size() < 44) {
            error = path + " is too small to be a WAV file";
            return false;
        }
    } else {
        // A directory opens as an ifstream on some platforms, and tellg() on one is -1
        // or the largest offset there is. That was cast straight to size_t and handed to
        // a vector: an exception, from a path somebody mistyped. Ask the filesystem
        // first, and then do not trust the size either.
        std::error_code fsError;
        if (!std::filesystem::is_regular_file(path, fsError)) {
            error = std::filesystem::exists(path, fsError) ? path + " is not a file"
                                                            : "cannot open " + path;
            return false;
        }

        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file.is_open()) {
            error = "cannot open " + path;
            return false;
        }

        const std::streamoff end = file.tellg();
        // RIFF sizes are 32-bit, so nothing larger is a WAV file whatever it says.
        if (end < 0 || static_cast<unsigned long long>(end) > 0xFFFFFFFFull) {
            error = path + " is not a size a WAV file can be";
            return false;
        }
        if (static_cast<size_t>(end) < 44) {
            error = path + " is too small to be a WAV file";
            return false;
        }

        bytes.resize(static_cast<size_t>(end));
        file.seekg(0);
        file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!file) {
            error = "read error on " + path;
            return false;
        }
    }
    const size_t size = bytes.size();

    if (std::memcmp(bytes.data(), "RIFF", 4) != 0 || std::memcmp(bytes.data() + 8, "WAVE", 4) != 0) {
        error = path + " is not a RIFF/WAVE file";
        return false;
    }

    // Walk the chunk list rather than assuming the canonical 44-byte layout:
    // real files routinely carry LIST/fact chunks before the data.
    size_t offset = 12;
    bool haveFormat = false;
    uint16_t formatTag = 0;
    // The first smpl chunk, wherever it is (before the audio or behind it): its loop is judged once the audio is known.
    const uint8_t* smplBody = nullptr;
    size_t smplSize = 0;

    while (offset + 8 <= size) {
        const char* id = reinterpret_cast<const char*>(bytes.data() + offset);
        const uint32_t chunkSize = readU32(bytes.data() + offset + 4);
        const size_t body = offset + 8;

        if (body + chunkSize > size) break; // truncated chunk; stop cleanly

        if (std::memcmp(id, "fmt ", 4) == 0 && chunkSize >= 16) {
            const uint8_t* f = bytes.data() + body;
            formatTag = readU16(f);
            out.channels = readU16(f + 2);
            out.sampleRate = readU32(f + 4);
            out.bitsPerSample = readU16(f + 14);

            if (formatTag == kFormatExtensible && chunkSize >= 40) {
                // The real format lives in the sub-format GUID's first two bytes.
                formatTag = readU16(f + 24);
            }
            haveFormat = true;
        } else if (std::memcmp(id, "data", 4) == 0) {
            out.pcm.assign(bytes.begin() + static_cast<std::ptrdiff_t>(body),
                           bytes.begin() + static_cast<std::ptrdiff_t>(body + chunkSize));
        } else if (std::memcmp(id, "smpl", 4) == 0 && smplBody == nullptr) {
            smplBody = bytes.data() + body;
            smplSize = chunkSize;
        }

        offset = body + chunkSize + (chunkSize & 1u); // chunks are word-aligned
    }

    if (!haveFormat) {
        return refuse(path + " has no fmt chunk");
    }
    if (formatTag != kFormatPcm && formatTag != kFormatFloat) {
        return refuse(path + " uses unsupported compressed format tag " + std::to_string(formatTag));
    }
    if (out.channels == 0 || out.channels > 2) {
        return refuse(path + " has unsupported channel count " + std::to_string(out.channels));
    }
    // 24-bit PCM is kept as three bytes a sample, which the mixer reads (S11); 32-bit is float or converted below.
    if (out.bitsPerSample != 8 && out.bitsPerSample != 16 && out.bitsPerSample != 24 && out.bitsPerSample != 32) {
        return refuse(path + " has unsupported bit depth " + std::to_string(out.bitsPerSample));
    }
    // The clip keeps the bit depth and not the format tag, and everything downstream
    // reads a 32-bit clip as IEEE float - the mixer, and the Windows output, which
    // asks for a float format exactly when bitsPerSample is 32. So a float tag has
    // to mean 32 bits (a "float" at 16 was read as int16), and 32-bit INTEGER PCM,
    // which the checks above let through, has to become float here: reinterpreted
    // it was noise, and NaNs, from a legal file.
    if (formatTag == kFormatFloat && out.bitsPerSample != 32) {
        return refuse(path + " is IEEE float at " + std::to_string(out.bitsPerSample) +
                " bits; only 32-bit float is read");
    }
    if (out.pcm.empty()) {
        return refuse(path + " has no data chunk");
    }

    if (formatTag == kFormatPcm && out.bitsPerSample == 32) {
        const size_t samples = out.pcm.size() / 4;   // a ragged tail is not a sample
        std::vector<uint8_t> converted(samples * sizeof(float));
        for (size_t i = 0; i < samples; ++i) {
            const auto value = static_cast<int32_t>(readU32(out.pcm.data() + i * 4));
            const float scaled = static_cast<float>(static_cast<double>(value) / 2147483648.0);
            std::memcpy(converted.data() + i * sizeof(float), &scaled, sizeof(float));
        }
        out.pcm = std::move(converted);
        if (out.pcm.empty()) return refuse(path + " has no whole samples");
    }

    // The loop a smpl chunk names, judged against the frames the clip holds now (after the conversion above, which keeps their count).
    if (smplBody != nullptr) AudioLoopPoints::FromSmpl(smplBody, smplSize, out.frames(), out.loopStartFrame, out.loopEndFrame);

    return true;
}

} // namespace Supersonic
