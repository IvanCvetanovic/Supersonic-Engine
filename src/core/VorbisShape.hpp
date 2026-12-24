#pragma once

// What stb_vorbis knows of an opened stream that the length of a stream needs without decoding it (card HK19): the two block sizes and which of the
// modes use the long one. Defined beside stb_vorbis's implementation (StbVorbisImplementation.cpp), which alone sees the decoder's fields.

#include <cstdint>

struct stb_vorbis;

namespace Supersonic::detail {

struct VorbisShape {
    int shortBlock{0};
    int longBlock{0};
    int modes{0};   // 1 to 64
    uint8_t longMode[64]{};
};

VorbisShape ShapeOfVorbis(const stb_vorbis* decoder);

} // namespace Supersonic::detail
