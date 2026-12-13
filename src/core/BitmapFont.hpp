#pragma once

// A bitmap font, as BMFont writes it: a .fnt descriptor beside one or more page
// images, and the glyph quads a string turns into.
//
// WHY THIS EXISTS. The engine's only text is ImGui's - UISystem says so in as
// many words, and says why: ImGui already owns a rasterised atlas and writing a
// second glyph rasteriser to draw the same fonts into the same window would be
// a lot of code to arrive back where it starts. That is true of a HUD drawn
// over the game. It is not true of text that belongs IN the world: a number
// that floats off a damaged unit, a sign on a wall, a score that sits in a
// level's own coordinates and pans with the camera. None of that could be drawn
// at all, in any game on this engine, because ImGui draws in screen space
// against its own atlas and nothing else could draw a glyph.
//
// So this deliberately does NOT rasterise anything and does not know about
// ImGui. It reads a font somebody already made, and turns a string into
// geometry - positions and texture coordinates over the font's page - which the
// caller uploads through MeshRegistry and draws like any other textured quad,
// with the page as its albedo. No pipeline, no pass, no layout engine.
//
// The format is BMFont's text variant, which is what Magic Portals' Matura
// fonts are: `info`, `common`, `page` and `char` lines of `key=value` pairs.
// The binary variant is not read; nothing needs it yet and guessing at a
// format nobody has a sample of is how a decoder acquires bugs.

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "core/MeshData.hpp"

namespace Supersonic {

// One glyph's place on a page, and how it sits on the line.
//
// All of it in the font's own pixels, exactly as the .fnt states it. Scaling
// belongs to whoever draws it, because a font used at two sizes in one scene is
// one font and two scales, not two fonts.
struct FontGlyph {
    // Where it is on its page.
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    // Where it sits relative to the pen. yoffset is DOWN from the line's top,
    // which is the direction BMFont writes and the opposite of this engine's
    // world +y - BuildText does that flip once, so callers never think about
    // it.
    int xoffset = 0;
    int yoffset = 0;

    // How far the pen moves after it. Not the same as `width`: a glyph may
    // overhang its advance in either direction, which is most of what makes a
    // script face look like handwriting rather than a grid.
    int xadvance = 0;

    int page = 0;
};

class BitmapFont {
public:
    // False, with `error`, for a file that will not open, a descriptor with no
    // `common` line, a page the descriptor names but does not describe, or a
    // char line missing the fields a glyph cannot be placed without.
    //
    // A char line with an UNKNOWN extra key is fine: BMFont writers differ and
    // refusing a file over a field nobody reads would be refusing it for being
    // written by the wrong tool.
    bool Load(const std::string& fntPath, std::string& error);

    bool IsLoaded() const { return m_lineHeight > 0 && !m_glyphs.empty(); }

    // The page images this font needs, in page-id order, as the paths they
    // resolve to beside the descriptor. The caller uploads them; this class
    // never touches a texture.
    const std::vector<std::string>& Pages() const { return m_pages; }

    int LineHeight() const { return m_lineHeight; }
    int Base() const { return m_base; }
    glm::ivec2 PageSize() const { return glm::ivec2(m_scaleW, m_scaleH); }

    // Null for a character the font has no glyph for.
    const FontGlyph* Find(uint32_t codepoint) const;

    // THE TEXT IS UTF-8 (S13). Measure and BuildText read `text` as UTF-8 and look up each CODE POINT, so "\xC3\xA9" is one 'e' with an acute accent and one advance, where
    // they used to look up the two bytes as glyph ids 0xC3 and 0xA9. A byte that is not part of a well-formed sequence is U+FFFD (a font with no such glyph draws nothing for it,
    // as for any character it lacks), by the rule of "maximal subpart" (Unicode 15, section 3.9, table 3-7): a lead byte and the continuation bytes that fit it so far are ONE
    // U+FFFD if the sequence is cut off or the next byte does not fit, and that next byte is not consumed (it starts the next character); a lead byte that can start no sequence
    // (0x80 to 0xC1, 0xF5 to 0xFF) is one U+FFFD of its own. So an overlong form, a surrogate and a code point above U+10FFFF are every byte a U+FFFD, and a decoder cannot
    // be walked off the end of the string. ASCII is the same one byte it always was: the quads, the measure and the advances of any text without a byte above 0x7F are
    // bit for bit what they were.
    //
    // A caller that keeps Latin-1 (or any single-byte encoding the font's glyph ids follow) calls SetByteWise(true), which restores the old behaviour exactly: every byte is a glyph id.
    // It is a property of the font object and not of a call, because a font is loaded for one encoding of one game.
    void SetByteWise(bool byteWise) { m_byteWise = byteWise; }
    bool ByteWise() const { return m_byteWise; }

    // The decoder, public so that a caller reading the same text decodes it the same way (and so that the rule is tested on its own). Reads the code point that starts at
    // `index` of `text` and moves `index` past it, always by at least one byte and never past the end. At or past the end it returns U+FFFD and does not move.
    static uint32_t DecodeUtf8(const std::string& text, std::size_t& index);

    // How wide and tall `text` is, in the font's own pixels, honouring newlines.
    //
    // The width is the widest LINE, not the sum of every advance, or a string
    // with a newline in it would measure as though it were one long line - and
    // centred text would then sit off to the left by half of everything after
    // the break.
    glm::vec2 Measure(const std::string& text) const;

    // `text` as quads over the font's pages, in the font's own pixels, with the
    // pen starting at the origin and running +x, lines descending -y.
    //
    // ONE PAGE AT A TIME, because a mesh is drawn with one texture: `page`
    // selects which page's glyphs are emitted, and a string whose glyphs span
    // two pages is two meshes and two draws. Almost every font here is a single
    // page, so the common case costs nothing; the alternative - silently
    // dropping the glyphs that live elsewhere - is a word with letters missing
    // and nothing to say why.
    //
    // The texture coordinates are normalised against the page size, so the
    // caller needs no knowledge of the atlas.
    bool BuildText(const std::string& text, int page, MeshData& out) const;

private:
    // The next character of `text` at `index` (moved past it): a byte when the font is byte-wise, else a decoded code point. `index` must be inside the text.
    uint32_t NextCodepoint(const std::string& text, std::size_t& index) const;

    std::unordered_map<uint32_t, FontGlyph> m_glyphs;
    std::vector<std::string> m_pages;
    int m_lineHeight = 0;
    int m_base = 0;
    int m_scaleW = 0;
    int m_scaleH = 0;
    bool m_byteWise = false;
};

} // namespace Supersonic
