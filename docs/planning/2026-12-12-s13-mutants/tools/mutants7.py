# The mutants of S13 stage 7 (BitmapFont decodes UTF-8): (id, file, old, new, what it breaks, and the suites that can see it).
# Run: MUTANTS_MODULE=mutants7 python3 run_mutants.py WT OUT [id,id,...|all]
# Not run because it hangs and the harness has no timeout for a hang: the decoder that does not move past the lead byte (`byteAt(index++)` as `byteAt(index)`). It would hang the suite in its
# first Measure (ctest's 300 s TIMEOUT fails it); the test's own decoding loop (DecodeAll) stops when the index does not advance.
BF = 'src/core/BitmapFont.cpp'
BH = 'src/core/BitmapFont.hpp'
DEFAULT_SUITES = ['test_bitmapfont']
BT = ['test_bitmapfont']

M = []
def m(id, file, old, new, what, suites=None):
    M.append(dict(id=id, file=file, old=old, new=new, what=what, suites=suites))

# ---- the decoder, one rule at a time
m('s7-ascii-boundary', BF, 'if (lead < 0x80) return lead;', 'if (lead <= 0x80) return lead;', 'a stray continuation byte 0x80 is a character (U+0080), not a replacement', BT)
m('s7-c0-accepted', BF, 'if (lead >= 0xC2 && lead <= 0xDF) {', 'if (lead >= 0xC0 && lead <= 0xDF) {', 'an overlong two-byte form (0xC0, 0xC1) is accepted', BT)
m('s7-c2-rejected', BF, 'if (lead >= 0xC2 && lead <= 0xDF) {', 'if (lead >= 0xC3 && lead <= 0xDF) {', 'the lowest two-byte lead (0xC2, U+0080 to U+00BF) is refused', BT)
m('s7-df-rejected', BF, 'if (lead >= 0xC2 && lead <= 0xDF) {', 'if (lead >= 0xC2 && lead <= 0xDE) {', 'the highest two-byte lead (0xDF) is refused', BT)
m('s7-e0-overlong', BF, '        if (lead == 0xE0) low = 0xA0;\n        else if (lead == 0xED) high = 0x9F;', '        if (lead == 0xED) high = 0x9F;', 'an overlong three-byte form (0xE0 0x80..0x9F) is accepted', BT)
m('s7-ed-surrogates', BF, '        if (lead == 0xE0) low = 0xA0;\n        else if (lead == 0xED) high = 0x9F;', '        if (lead == 0xE0) low = 0xA0;', 'a surrogate (0xED 0xA0..0xBF) is accepted', BT)
m('s7-ef-rejected', BF, 'else if (lead >= 0xE0 && lead <= 0xEF) {', 'else if (lead >= 0xE0 && lead <= 0xEE) {', 'the highest three-byte lead (0xEF, which holds U+FFFD itself) is refused', BT)
m('s7-f0-overlong', BF, '        if (lead == 0xF0) low = 0x90;\n        else if (lead == 0xF4) high = 0x8F;', '        if (lead == 0xF4) high = 0x8F;', 'an overlong four-byte form (0xF0 0x80..0x8F) is accepted', BT)
m('s7-f4-beyond', BF, '        if (lead == 0xF0) low = 0x90;\n        else if (lead == 0xF4) high = 0x8F;', '        if (lead == 0xF0) low = 0x90;', 'a code point above U+10FFFF (0xF4 0x90..0xBF) is accepted', BT)
m('s7-f5-accepted', BF, 'else if (lead >= 0xF0 && lead <= 0xF4) {', 'else if (lead >= 0xF0 && lead <= 0xF7) {', 'a lead byte 0xF5 to 0xF7 starts a four-byte sequence', BT)
m('s7-lead-f4-rejected', BF, 'else if (lead >= 0xF0 && lead <= 0xF4) {', 'else if (lead >= 0xF0 && lead <= 0xF3) {', 'the highest four-byte lead (0xF4, U+100000 to U+10FFFF) is refused', BT)
m('s7-two-byte-needs-two', BF, '        continuations = 1;\n        codepoint = lead & 0x1Fu;', '        continuations = 2;\n        codepoint = lead & 0x1Fu;', 'a two-byte lead asks for two continuation bytes', BT)
m('s7-three-byte-needs-one', BF, '        continuations = 2;\n        codepoint = lead & 0x0Fu;', '        continuations = 1;\n        codepoint = lead & 0x0Fu;', 'a three-byte lead asks for one continuation byte', BT)
m('s7-four-byte-needs-two', BF, '        continuations = 3;\n        codepoint = lead & 0x07u;', '        continuations = 2;\n        codepoint = lead & 0x07u;', 'a four-byte lead asks for two continuation bytes', BT)
m('s7-two-byte-mask', BF, 'codepoint = lead & 0x1Fu;', 'codepoint = lead & 0x0Fu;', 'the payload bits of a two-byte lead are one short', BT)
m('s7-four-byte-mask', BF, 'codepoint = lead & 0x07u;', 'codepoint = lead & 0x03u;', 'the payload bits of a four-byte lead are one short', BT)
m('s7-shift-five', BF, 'codepoint = (codepoint << 6) | (next & 0x3Fu);', 'codepoint = (codepoint << 5) | (next & 0x3Fu);', 'a continuation byte is shifted in by five bits and not six', BT)
m('s7-continuation-mask', BF, 'codepoint = (codepoint << 6) | (next & 0x3Fu);', 'codepoint = (codepoint << 6) | (next & 0x1Fu);', 'a continuation byte contributes five bits and not six', BT)
m('s7-bad-byte-consumed', BF, 'if (next < low || next > high) return kReplacement; // not consumed: it starts the next character', 'if (next < low || next > high) { ++index; return kReplacement; }', 'the byte that did not fit is eaten with the sequence it broke', BT)
m('s7-truncated-no-replacement', BF, 'if (index >= size) return kReplacement; // cut off: what was read is ONE replacement', 'if (index >= size) return 0;', 'a sequence cut off by the end of the text is a NUL and not a replacement', BT)
m('s7-range-never-reset', BF, '        ++index;\n        low = 0x80;\n        high = 0xBF;\n', '        ++index;\n', 'the narrow range of the FIRST continuation byte binds the later ones too', BT)
m('s7-low-ignored', BF, 'if (next < low || next > high) return kReplacement;', 'if (next < static_cast<unsigned char>(0x80 + 0 * low) || next > high) return kReplacement;', 'the lower bound of the first continuation byte is ignored (overlong forms)', BT)
m('s7-high-ignored', BF, 'if (next < low || next > high) return kReplacement;', 'if (next < low || next > static_cast<unsigned char>(0xBF + 0 * high)) return kReplacement;', 'the upper bound of the first continuation byte is ignored (surrogates, past U+10FFFF)', BT)
m('s7-replacement-value', BF, 'constexpr uint32_t kReplacement = 0xFFFDu;', 'constexpr uint32_t kReplacement = 0xFFFEu;', 'a malformed byte is U+FFFE', BT)
m('s7-end-guard-lost', BF, '    const std::size_t size = text.size();\n    if (index >= size) return kReplacement;\n', '    const std::size_t size = text.size();\n', 'an index at the end of the text is read (a NUL), moves past it, and is a character', BT)
m('s7-end-guard-moves', BF, '    if (index >= size) return kReplacement;\n\n    const auto byteAt', '    if (index >= size) { ++index; return kReplacement; }\n\n    const auto byteAt', 'an index at the end is moved on', BT)
# ---- the two loops and the switch
m('s7-bytewise-ignored', BF, '    if (m_byteWise) return static_cast<unsigned char>(text[index++]);', '    if (false && m_byteWise) return static_cast<unsigned char>(text[index++]);', 'SetByteWise(true) has no effect', BT)
m('s7-bytewise-always', BF, '    if (m_byteWise) return static_cast<unsigned char>(text[index++]);', '    if (true) return static_cast<unsigned char>(text[index++]);', 'the font is always byte-wise', BT)
m('s7-bytewise-sign', BF, '    if (m_byteWise) return static_cast<unsigned char>(text[index++]);', '    if (m_byteWise) return static_cast<uint32_t>(static_cast<signed char>(text[index++]));', 'a byte-wise byte above 0x7F is sign-extended to a huge glyph id', BT)
m('s7-setter-inverted', BH, 'void SetByteWise(bool byteWise) { m_byteWise = byteWise; }', 'void SetByteWise(bool byteWise) { m_byteWise = !byteWise; }', 'SetByteWise stores the opposite', BT)
m('s7-default-bytewise', BH, 'bool m_byteWise = false;', 'bool m_byteWise = true;', 'a font is byte-wise until told otherwise (the change would reach no caller)', BT)
m('s7-measure-bytes', BF, '    for (std::size_t at = 0; at < text.size();) {\n        const uint32_t codepoint = NextCodepoint(text, at);\n        if (codepoint == \'\\n\') {\n            widest', '    for (std::size_t at = 0; at < text.size();) {\n        const uint32_t codepoint = static_cast<unsigned char>(text[at++]);\n        if (codepoint == \'\\n\') {\n            widest', 'Measure still reads bytes', BT)
m('s7-buildtext-bytes', BF, '    for (std::size_t at = 0; at < text.size();) {\n        const uint32_t codepoint = NextCodepoint(text, at);\n        if (codepoint == \'\\n\') {\n            pen = 0.0f;', '    for (std::size_t at = 0; at < text.size();) {\n        const uint32_t codepoint = static_cast<unsigned char>(text[at++]);\n        if (codepoint == \'\\n\') {\n            pen = 0.0f;', 'BuildText still reads bytes', BT)
m('s7-measure-newline-lost', BF, '        if (codepoint == \'\\n\') {\n            widest = pen > widest ? pen : widest;', '        if (codepoint == 0x2028u) {\n            widest = pen > widest ? pen : widest;', 'Measure no longer breaks a line at a newline', BT)
m('s7-buildtext-newline-lost', BF, '        if (codepoint == \'\\n\') {\n            pen = 0.0f;\n            lineTop', '        if (codepoint == 0x2028u) {\n            pen = 0.0f;\n            lineTop', 'BuildText no longer breaks a line at a newline', BT)
m('s7-measure-skips-replacement', BF, '        if (const FontGlyph* glyph = Find(codepoint)) {\n            pen += static_cast<float>(glyph->xadvance);', '        if (const FontGlyph* glyph = codepoint == 0xFFFDu ? nullptr : Find(codepoint)) {\n            pen += static_cast<float>(glyph->xadvance);', 'Measure gives a malformed byte no width even when the font has a glyph for U+FFFD', BT)
m('s7-buildtext-skips-replacement', BF, '        const FontGlyph* glyph = Find(codepoint);\n        if (glyph == nullptr) continue;', '        const FontGlyph* glyph = codepoint == 0xFFFDu ? nullptr : Find(codepoint);\n        if (glyph == nullptr) continue;', 'BuildText draws no glyph for U+FFFD', BT)
m('s7-measure-ascii-only', BF, '        if (const FontGlyph* glyph = Find(codepoint)) {\n            pen += static_cast<float>(glyph->xadvance);', '        if (const FontGlyph* glyph = codepoint < 0x100u ? Find(codepoint) : nullptr) {\n            pen += static_cast<float>(glyph->xadvance);', 'Measure knows no glyph above U+00FF', BT)
m('s7-buildtext-ascii-only', BF, '        const FontGlyph* glyph = Find(codepoint);\n        if (glyph == nullptr) continue;', '        const FontGlyph* glyph = codepoint < 0x100u ? Find(codepoint) : nullptr;\n        if (glyph == nullptr) continue;', 'BuildText knows no glyph above U+00FF', BT)
