#pragma once

#include <mutex>

namespace Supersonic {

// ONE PROCESS-WIDE LOCK FOR OPENING A DECODER (card X4, step 2: the audit of the loaders' globals; the evidence is in the card's "As built").
//
// A clip can now be decoded on a worker while another is decoded on the main thread, and three of the vendored decoders write a file-scope variable on their first use and never again,
// the same value every time:
//   - stb_vorbis writes `crc_table` on EVERY open (`crc32_init()` in start_decoder, "always init it, to avoid multithread race conditions");
//   - dr_mp3 sets `g_have_simd` on its first `drmp3_init`;
//   - dr_flac sets its CPU capability flags on its first `drflac_open` (the library marks that function DRFLAC_NO_THREAD_SANITIZE: a known, harmless race).
// Each is idempotent, so on every machine this engine has met the race is harmless, and it is still a data race that ThreadSanitizer reports and the language calls undefined. The vendored
// files are not edited; the three OPEN calls (the header parse, a few microseconds: not the decode) are made under this lock instead, and everything after an open runs unlocked.
inline std::mutex& DecoderOpenLock() {
    static std::mutex lock;
    return lock;
}

} // namespace Supersonic
