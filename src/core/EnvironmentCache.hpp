#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include "core/EnvironmentBake.hpp"

namespace Supersonic {

// Baked environments kept on disk (S21 A2), so that the convolution of an HDRI is done once per machine and not once per start.
//
// A file is <folder>/<16 hex>.ibl, the name being the KEY of what was baked: the source file's bytes, the intensity (applied before the convolution), the
// sizes, the sample count and step and the format version. A source edited, a slider moved or an engine whose convolution changed is another key, never a
// stale answer. The file is: 8 bytes of magic, the version (u32), the key again (u64), the panorama's width and height (u32 each), the float RGB of the
// irradiance cube and then of each specular level, and a trailing FNV-1a 64 of everything before it. Anything that does not match, short or long or a
// flipped byte or another version, is a MISS and is overwritten by the next write, never an error: a cache that could stop a game is worse than none.
// Native byte order: the file is this machine's own and is never shipped.
namespace EnvironmentCache {

// Bump it whenever the projection, the convolution, the key or the layout changes: an old file then misses.
inline constexpr uint32_t kFormatVersion = 1;
// The most files a folder keeps; a write drops the oldest ones past it.
inline constexpr size_t kMaxFiles = 16;

uint64_t Key(std::string_view source, float intensity, const EnvironmentBake::Sizes& sizes);
std::string FileName(uint64_t key);

// The bytes of a file for a bake that is ok, and back. Decode answers false, leaving `out` as it was, for anything but a whole file of this version and key
// with exactly these sizes.
std::string Encode(uint64_t key, const EnvironmentBake::Baked& baked);
bool Decode(std::string_view bytes, uint64_t key, const EnvironmentBake::Sizes& sizes, EnvironmentBake::Baked& out);

// The file for `key`, read and decoded. False for no file, an unreadable one or one that does not match.
bool Load(const std::filesystem::path& folder, uint64_t key, const EnvironmentBake::Sizes& sizes, EnvironmentBake::Baked& out);

// Writes the file for baked.cacheKey, atomically (UserFile::WriteAtomic), making the folder, then drops the oldest past kMaxFiles. False, with a warning
// in the log, when it cannot be written; nothing else happens then.
bool Store(const std::filesystem::path& folder, const EnvironmentBake::Baked& baked);

} // namespace EnvironmentCache
} // namespace Supersonic
