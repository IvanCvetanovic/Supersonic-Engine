// Single translation unit that compiles dr_flac.
//
// dr_flac is a single header with its implementation inside, selected by a macro, so the macro is defined here and
// nowhere else; FlacDecode.cpp includes the header for its declarations only. Kept apart for the same reason as
// DrMp3Implementation.cpp, StbVorbisImplementation.cpp, TinyGltfImplementation.cpp and VmaImplementation.cpp:
// CMakeLists.txt silences this TU's warnings without silencing the decoder that uses it.
//
// DR_FLAC_NO_STDIO: the engine opens its files itself (AudioClip::LoadFlac reads them whole, as LoadOgg and LoadMp3 do), so
// the library's own <stdio> file functions would be dead weight and an extra way for a path to be opened.
//
// DR_FLAC_NO_OGG: FLAC inside an Ogg container is not read (AudioClip::LoadOgg says so of FLAC in Ogg too), and the container
// code is parsing of a hostile file's bytes that nothing here wants. Both macros are repeated in FlacDecode.cpp on purpose:
// the header's declarations depend on them, and two translation units that disagree about them disagree about the library.
//
// The pragmas repeat the silence for MSVC inside the file, because CMake's /W0 reaches only a build that goes through
// VENDORED_SOURCES - a single-file compile check at /W4 would otherwise report somebody else's code as the engine's.

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif

#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#define DR_FLAC_IMPLEMENTATION
#include <dr_flac.h>

#if defined(_MSC_VER)
#pragma warning(pop)
#endif
