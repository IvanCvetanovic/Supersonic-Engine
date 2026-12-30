// The BMFont reader, and the glyph quads a string turns into.
//
// TESTED ON FONTS THIS SUITE WRITES, and never on the game's own. Magic
// Portals' Matura fonts are Asantee's, they live outside this repository by the
// same rule its art and sounds do, and a test that needed them would be a test
// that only runs on one machine. Everything below is a descriptor written into
// a scratch directory, which is also how the refusals get exercised: a
// malformed file is easy to write and impossible to find.

#include "TestHarness.hpp"

#include "core/BitmapFont.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <system_error>
#include <vector>

using namespace Supersonic;

namespace {

std::filesystem::path Scratch() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "supersonic-test-bitmapfont";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

std::string Write(const char* name, const std::string& text) {
    const std::filesystem::path path = Scratch() / name;
    std::ofstream file(path, std::ios::trunc);
    file << text;
    file.close();
    return path.string();
}

// A two-glyph font on one 64 x 64 page. 'A' is 10 wide and advances 12; 'B' is
// 20 wide and advances 22, so the two are told apart by every number.
std::string TwoGlyphFont() {
    return "info face=\"Test Face\" size=16 bold=0\n"
           "common lineHeight=20 base=15 scaleW=64 scaleH=64 pages=1\n"
           "page id=0 file=\"page_0.png\"\n"
           "chars count=2\n"
           "char id=65 x=0  y=0  width=10 height=14 xoffset=1 yoffset=2 xadvance=12 page=0\n"
           "char id=66 x=16 y=0  width=20 height=18 xoffset=0 yoffset=1 xadvance=22 page=0\n";
}

void TheDescriptorReads() {
    BitmapFont font;
    std::string error;
    CHECK_MSG(font.Load(Write("ok.fnt", TwoGlyphFont()), error), error);
    CHECK(font.IsLoaded());
    CHECK_EQ(font.LineHeight(), 20);
    CHECK_EQ(font.Base(), 15);
    CHECK_EQ(font.PageSize().x, 64);
    CHECK_EQ(font.PageSize().y, 64);

    // The page is resolved BESIDE THE DESCRIPTOR, not against the working
    // directory - a font loaded by absolute path from outside the project has
    // to find its own pages.
    CHECK_MSG(font.Pages().size() == std::size_t{1}, "one page");
    if (!font.Pages().empty()) {
        CHECK_MSG(font.Pages()[0].find("page_0.png") != std::string::npos, font.Pages()[0]);
        CHECK_MSG(font.Pages()[0].find("supersonic-test-bitmapfont") != std::string::npos,
                  "the page path must sit beside the .fnt: " + font.Pages()[0]);
    }

    const FontGlyph* a = font.Find('A');
    CHECK_MSG(a != nullptr, "the font has an A");
    if (a != nullptr) {
        CHECK_EQ(a->width, 10);
        CHECK_EQ(a->xadvance, 12);
        CHECK_EQ(a->yoffset, 2);
    }
    CHECK_MSG(font.Find('Z') == nullptr, "and no Z");
}

void MeasureTakesTheWidestLine() {
    BitmapFont font;
    std::string error;
    CHECK_MSG(font.Load(Write("measure.fnt", TwoGlyphFont()), error), error);

    // A + B = 12 + 22 = 34 across, one line of 20.
    const glm::vec2 one = font.Measure("AB");
    CHECK_NEAR(one.x, 34.0f);
    CHECK_NEAR(one.y, 20.0f);

    // THE WIDEST LINE, not the sum of everything. "AB\nA" is 34 wide and two
    // lines tall - summing the advances would call it 46, and text centred on
    // that measurement sits visibly off to one side.
    const glm::vec2 two = font.Measure("AB\nA");
    CHECK_NEAR(two.x, 34.0f);
    CHECK_NEAR(two.y, 40.0f);

    // A character the font has no glyph for contributes nothing rather than
    // being guessed at.
    CHECK_NEAR(font.Measure("AZB").x, 34.0f);
    CHECK_NEAR(font.Measure("").x, 0.0f);
}

void TextBecomesQuads() {
    BitmapFont font;
    std::string error;
    CHECK_MSG(font.Load(Write("quads.fnt", TwoGlyphFont()), error), error);

    MeshData mesh;
    CHECK(font.BuildText("AB", 0, mesh));
    CHECK_EQ(mesh.vertices.size(), std::size_t{8});  // two quads
    CHECK_EQ(mesh.indices.size(), std::size_t{12});

    // The first glyph starts at the pen plus its xoffset, and hangs DOWN from
    // the line by its yoffset - BMFont's y runs the opposite way to this
    // engine's, and the flip belongs here rather than in every caller.
    //
    // A: xoffset 1, so left = 1; yoffset 2, so top = -2; height 14, so
    // bottom = -16.
    float minX = mesh.vertices[0].pos.x;
    float maxY = mesh.vertices[0].pos.y;
    float minY = mesh.vertices[0].pos.y;
    for (const Vertex& v : mesh.vertices) {
        minX = v.pos.x < minX ? v.pos.x : minX;
        maxY = v.pos.y > maxY ? v.pos.y : maxY;
        minY = v.pos.y < minY ? v.pos.y : minY;
    }
    CHECK_NEAR(minX, 1.0f);
    CHECK_NEAR(maxY, -1.0f);  // B's yoffset is 1, the higher of the two
    CHECK_NEAR(minY, -19.0f); // B: top -1, height 18

    // The second glyph sits one advance along: B's left is 12 + 0.
    bool foundB = false;
    for (const Vertex& v : mesh.vertices) {
        if (::test::nearly(v.pos.x, 12.0f)) foundB = true;
    }
    CHECK_MSG(foundB, "B starts at A's advance");

    // Texture coordinates are normalised against the page, so a caller never
    // needs to know the atlas size.
    for (const Vertex& v : mesh.vertices) {
        CHECK_MSG(v.texCoord.x >= 0.0f && v.texCoord.x <= 1.0f && v.texCoord.y >= 0.0f &&
                      v.texCoord.y <= 1.0f,
                  "a glyph's uv must lie on its page");
    }

    // And the bounds are real, which is the whole reason the quad bug was
    // worth a test of its own: a mesh whose AABB is a point is culled against
    // its own centre.
    const glm::vec3 extent = mesh.boundsMax - mesh.boundsMin;
    CHECK_MSG(extent.x > 0.0f && extent.y > 0.0f, "text has real bounds, or culling eats it");
}

void APageIsOneMesh() {
    // A two-page font: the glyphs of one page are emitted, the other's are
    // skipped, and the PEN STILL ADVANCES over them so the two meshes line up
    // when drawn together.
    BitmapFont font;
    std::string error;
    const std::string text =
        "common lineHeight=20 base=15 scaleW=64 scaleH=64 pages=2\n"
        "page id=0 file=\"p0.png\"\n"
        "page id=1 file=\"p1.png\"\n"
        "char id=65 x=0 y=0 width=10 height=10 xoffset=0 yoffset=0 xadvance=12 page=0\n"
        "char id=66 x=0 y=0 width=10 height=10 xoffset=0 yoffset=0 xadvance=22 page=1\n";
    CHECK_MSG(font.Load(Write("pages.fnt", text), error), error);
    CHECK_EQ(font.Pages().size(), std::size_t{2});

    MeshData first;
    CHECK(font.BuildText("BA", 0, first));
    CHECK_EQ(first.vertices.size(), std::size_t{4}); // only the A

    // B advances 22 before A, so A's left edge is at 22 on BOTH passes.
    bool atAdvance = false;
    for (const Vertex& v : first.vertices) {
        if (::test::nearly(v.pos.x, 22.0f)) atAdvance = true;
    }
    CHECK_MSG(atAdvance, "the skipped page's glyph still moves the pen");

    MeshData second;
    CHECK(font.BuildText("BA", 1, second));
    CHECK_EQ(second.vertices.size(), std::size_t{4}); // only the B
}

void WhatIsRefused() {
    BitmapFont font;
    std::string error;

    CHECK_MSG(!font.Load((Scratch() / "not-here.fnt").string(), error), "a missing file is refused");
    CHECK_MSG(error.find("cannot open") != std::string::npos, error);

    // No common line: not a BMFont descriptor at all.
    CHECK_MSG(!font.Load(Write("nocommon.fnt",
                               "info face=\"x\"\n"
                               "page id=0 file=\"p.png\"\n"
                               "char id=65 x=0 y=0 width=1 height=1 xoffset=0 yoffset=0 xadvance=1 page=0\n"),
                         error),
              "a file with no common line is refused");

    // A char line missing a field a glyph cannot be placed without. Defaulting
    // it would be text that looks almost right, which is worse than a refusal.
    CHECK_MSG(!font.Load(Write("badchar.fnt",
                               "common lineHeight=20 base=15 scaleW=64 scaleH=64 pages=1\n"
                               "page id=0 file=\"p.png\"\n"
                               "char id=65 x=0 y=0 width=10 height=10 xoffset=0 page=0\n"),
                         error),
              "a char line missing xadvance is refused");

    // A glyph naming a page the descriptor never described.
    CHECK_MSG(!font.Load(Write("gappage.fnt",
                               "common lineHeight=20 base=15 scaleW=64 scaleH=64 pages=2\n"
                               "page id=1 file=\"p1.png\"\n"
                               "char id=65 x=0 y=0 width=1 height=1 xoffset=0 yoffset=0 xadvance=1 page=1\n"),
                         error),
              "a page named by a glyph but never described is refused");

    // And a descriptor with no characters at all.
    CHECK_MSG(!font.Load(Write("nochars.fnt",
                               "common lineHeight=20 base=15 scaleW=64 scaleH=64 pages=1\n"
                               "page id=0 file=\"p.png\"\n"),
                         error),
              "a font describing no characters is refused");
}

void APageIdIsNotAnAllocationRequest() {
    // Pages are indexed by the id the file gives, and the table was grown to
    // id + 1 strings. A real font has a handful of pages, and the BMFont binary
    // format stores a glyph's page in one byte, so nothing real goes past 255.
    //
    // Each font here describes EVERY page from 0 up, because a descriptor that
    // skips one is refused for that reason already and would hide whether the
    // count was ever checked.
    const auto fontWithPages = [](int count) {
        std::string text = "common lineHeight=20 base=15 scaleW=64 scaleH=64 pages=" +
                           std::to_string(count) + "\n";
        for (int page = 0; page < count; ++page) {
            text += "page id=" + std::to_string(page) + " file=\"p" + std::to_string(page) + ".png\"\n";
        }
        text += "char id=65 x=0 y=0 width=1 height=1 xoffset=0 yoffset=0 xadvance=1 page=0\n";
        return text;
    };

    BitmapFont font;
    std::string error;

    // The most the format can name still loads.
    CHECK_MSG(font.Load(Write("pages256.fnt", fontWithPages(256)), error), error);

    // A hundred thousand pages is not a font.
    CHECK_MSG(!font.Load(Write("pages100k.fnt", fontWithPages(100000)), error),
              "a descriptor with far more pages than the format can address is refused");
    CHECK_MSG(!error.empty(), "and says so");
}

void AnUnloadedFontDrawsNothing() {
    // The failure that must not be a crash: a font nobody loaded, asked for
    // geometry. Every caller is a game that failed to find its own asset.
    BitmapFont font;
    MeshData mesh;
    CHECK_MSG(!font.BuildText("AB", 0, mesh), "an unloaded font builds nothing");
    CHECK_MSG(mesh.vertices.empty(), "and leaves no half-built mesh behind");
    CHECK_NEAR(font.Measure("AB").x, 0.0f);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------
// S13: Measure and BuildText read UTF-8 (stage 7). The text below is built from bytes, never from a literal with a \x escape beside a letter: C++ reads every hex digit after
// \x, so "\xC3\xA9" "A" is what a reader means and "\xC3\xA9A" is a different (and ill-formed) program.

std::string Bytes(std::initializer_list<int> values) {
    std::string out;
    for (const int value : values) out.push_back(static_cast<char>(value));
    return out;
}

// A font whose glyph ids are chosen so that the old byte-wise reading and the UTF-8 reading cannot give the same number for any text with a byte above 0x7F:
//   id 65 'A' advance 12; 233 (U+00E9, e acute) advance 9, 8 wide; 12354 (U+3042) advance 30; 128512 (U+1F600) advance 40; 65533 (U+FFFD) advance 7;
//   195 (the byte 0xC3, A tilde in Latin-1) advance 100 and 169 (the byte 0xA9, the copyright sign) advance 200, both 6 wide, so the two bytes of a UTF-8 e acute would
//   measure 300 and draw two quads if they were read as glyph ids.
std::string Utf8Font(bool withReplacement, bool withNewlineGlyph = false) {
    std::string text =
        "info face=\"Utf8 Face\" size=16\n"
        "common lineHeight=20 base=15 scaleW=64 scaleH=64 pages=1\n"
        "page id=0 file=\"page_0.png\"\n"
        "char id=65     x=0  y=0  width=10 height=14 xoffset=0 yoffset=2 xadvance=12 page=0\n"
        "char id=233    x=16 y=0  width=8  height=10 xoffset=1 yoffset=3 xadvance=9  page=0\n"
        "char id=12354  x=32 y=0  width=24 height=16 xoffset=0 yoffset=1 xadvance=30 page=0\n"
        "char id=128512 x=0  y=16 width=30 height=30 xoffset=0 yoffset=0 xadvance=40 page=0\n"
        "char id=195    x=40 y=16 width=6  height=6  xoffset=0 yoffset=0 xadvance=100 page=0\n"
        "char id=169    x=48 y=16 width=6  height=6  xoffset=0 yoffset=0 xadvance=200 page=0\n";
    if (withReplacement) text += "char id=65533  x=40 y=40 width=5  height=5  xoffset=0 yoffset=0 xadvance=7   page=0\n";
    // Some BMFont writers describe the newline as a glyph of its own (a zero-width one with an advance): it is a line break and never a character.
    if (withNewlineGlyph) text += "char id=10     x=50 y=50 width=3  height=3  xoffset=0 yoffset=0 xadvance=50  page=0\n";
    return text;
}

// A font with every printable ASCII glyph (32 to 126), each its own advance and place, for the claim that ASCII is bit for bit what it was.
std::string AsciiFont() {
    std::string text =
        "common lineHeight=20 base=15 scaleW=128 scaleH=128 pages=1\n"
        "page id=0 file=\"ascii.png\"\n";
    for (int c = 32; c <= 126; ++c) {
        text += "char id=" + std::to_string(c) + " x=" + std::to_string((c % 16) * 8) + " y=" + std::to_string((c / 16) * 8) + " width=" + std::to_string(3 + c % 5) +
                " height=" + std::to_string(4 + c % 7) + " xoffset=" + std::to_string(c % 3) + " yoffset=" + std::to_string(c % 4) + " xadvance=" + std::to_string(5 + c % 7) +
                " page=0\n";
    }
    return text;
}

std::vector<uint32_t> DecodeAll(const std::string& text, std::vector<std::size_t>* lengths = nullptr) {
    std::vector<uint32_t> out;
    std::size_t index = 0;
    while (index < text.size()) {
        const std::size_t before = index;
        out.push_back(BitmapFont::DecodeUtf8(text, index));
        if (lengths) lengths->push_back(index - before);
        if (index <= before || index > text.size()) {
            out.push_back(0xDEADBEEFu); // the decoder did not move or moved past the end: a failure the caller checks for, and the loop ends rather than hangs
            break;
        }
    }
    return out;
}

void testMeasureAndBuildTextDecodeUtf8() {
    BitmapFont font;
    std::string error;
    CHECK_MSG(font.Load(Write("utf8.fnt", Utf8Font(true)), error), error);
    CHECK_MSG(!font.ByteWise(), "a font reads UTF-8 unless it is told otherwise");

    // The two bytes of an e acute are ONE character with ONE advance and ONE quad.
    const std::string eAcute = Bytes({0xC3, 0xA9});
    CHECK_NEAR(font.Measure(eAcute).x, 9.0f);
    CHECK_NEAR(font.Measure(eAcute).y, 20.0f);
    MeshData one;
    CHECK(font.BuildText(eAcute, 0, one));
    CHECK_EQ(one.vertices.size(), std::size_t{4});
    CHECK_EQ(one.indices.size(), std::size_t{6});
    // 8 wide, 10 tall, at xoffset 1 and yoffset 3: left 1, right 9, top -3, bottom -13.
    float minX = one.vertices[0].pos.x, maxX = minX, minY = one.vertices[0].pos.y, maxY = minY;
    for (const Vertex& v : one.vertices) {
        minX = v.pos.x < minX ? v.pos.x : minX; maxX = v.pos.x > maxX ? v.pos.x : maxX;
        minY = v.pos.y < minY ? v.pos.y : minY; maxY = v.pos.y > maxY ? v.pos.y : maxY;
    }
    CHECK_NEAR(minX, 1.0f);
    CHECK_NEAR(maxX, 9.0f);
    CHECK_NEAR(maxY, -3.0f);
    CHECK_NEAR(minY, -13.0f);

    // Three bytes (U+3042) and four (U+1F600) are one character each too.
    CHECK_NEAR(font.Measure(Bytes({0xE3, 0x81, 0x82})).x, 30.0f);
    CHECK_NEAR(font.Measure(Bytes({0xF0, 0x9F, 0x98, 0x80})).x, 40.0f);

    // Mixed with ASCII and a newline: "A", e acute, "A" is 12 + 9 + 12 on the first line, and the second line is the widest of its own.
    const std::string mixed = "A" + eAcute + "A\n" + Bytes({0xE3, 0x81, 0x82});
    const glm::vec2 size = font.Measure(mixed);
    CHECK_NEAR(size.x, 33.0f);
    CHECK_NEAR(size.y, 40.0f);
    MeshData mesh;
    CHECK(font.BuildText(mixed, 0, mesh));
    CHECK_EQ(mesh.vertices.size(), std::size_t{16}); // four quads: A, e acute, A, and the kana on the second line
    // The e acute's left edge is one advance of 'A' along, plus its xoffset of 1: 13. The kana starts the second line, a lineHeight down.
    bool atThirteen = false, onSecondLine = false;
    for (const Vertex& v : mesh.vertices) {
        if (::test::nearly(v.pos.x, 13.0f)) atThirteen = true;
        if (::test::nearly(v.pos.y, -20.0f - 1.0f)) onSecondLine = true; // the kana's yoffset is 1
    }
    CHECK_MSG(atThirteen, "the e acute sits one advance of A along, not two glyphs of the wrong ids");
    CHECK_MSG(onSecondLine, "the kana is on the second line");
    // ... and it starts at the LEFT of that line (the pen goes back to 0 at a newline), whatever the first line was
    float kanaLeft = 1.0e9f;
    for (const Vertex& v : mesh.vertices) {
        if (::test::nearly(v.pos.y, -21.0f) && v.pos.x < kanaLeft) kanaLeft = v.pos.x;
    }
    CHECK_NEAR(kanaLeft, 0.0f);
    // The mesh is the text's alone: building into a mesh that holds an earlier text leaves nothing of it.
    CHECK(font.BuildText(eAcute, 0, mesh));
    CHECK_EQ(mesh.vertices.size(), std::size_t{4});
    CHECK_EQ(mesh.indices.size(), std::size_t{6});
    // The tangent basis is computed (texture v runs down the page while y runs up, so the basis of a glyph quad is mirrored: handedness -1, which the default tangent is not).
    CHECK_MSG(::test::nearly(mesh.vertices[0].tangent.w, -1.0f), "the tangents are computed for a quad of text (handedness " + std::to_string(mesh.vertices[0].tangent.w) + ")");

    // THE OLD READING IS KEPT, one switch away: SetByteWise(true) looks every byte up as a glyph id, as the font always did. The two bytes of the e acute are ids 195 and 169.
    font.SetByteWise(true);
    CHECK(font.ByteWise());
    CHECK_NEAR(font.Measure(eAcute).x, 300.0f);
    MeshData bytewise;
    CHECK(font.BuildText(eAcute, 0, bytewise));
    CHECK_EQ(bytewise.vertices.size(), std::size_t{8}); // two quads
    // A Latin-1 caller's single 0xE9 is id 233 byte-wise (the glyph it means), and U+FFFD under UTF-8 (a lead byte with nothing after it).
    CHECK_NEAR(font.Measure(Bytes({0xE9})).x, 9.0f);
    font.SetByteWise(false);
    CHECK(!font.ByteWise());
    CHECK_NEAR(font.Measure(Bytes({0xE9})).x, 7.0f);
    CHECK_NEAR(font.Measure(eAcute).x, 9.0f);
}

void testAMalformedByteIsOneReplacementPerMaximalSubpart() {
    BitmapFont withGlyph, without;
    std::string error;
    CHECK_MSG(withGlyph.Load(Write("utf8_fffd.fnt", Utf8Font(true)), error), error);
    CHECK_MSG(without.Load(Write("utf8_nofffd.fnt", Utf8Font(false)), error), error);

    struct Case { const char* what; std::string bytes; std::vector<uint32_t> expect; };
    const std::vector<Case> cases = {
        {"a continuation byte with no lead", Bytes({0x80}), {0xFFFD}},
        {"two of them are two", Bytes({0x80, 0xBF}), {0xFFFD, 0xFFFD}},
        {"a lead byte at the end of the text", Bytes({0xC3}), {0xFFFD}},
        {"a lead byte and a byte that is not a continuation: the second is not consumed", Bytes({0xC3, 'A'}), {0xFFFD, 'A'}},
        {"a three-byte lead cut off after one continuation byte", Bytes({0xE3, 0x81}), {0xFFFD}},
        {"the same, then a letter", Bytes({0xE3, 0x81, 'A'}), {0xFFFD, 'A'}},
        {"a four-byte lead cut off after two", Bytes({0xF0, 0x9F, 0x98}), {0xFFFD}},
        {"a four-byte lead, one good byte, one bad: one replacement, then the bad byte on its own", Bytes({0xF0, 0x9F, 'A'}), {0xFFFD, 'A'}},
        {"0xC0 and 0xC1 can start nothing (an overlong two-byte form): one each, and their continuation bytes are stray", Bytes({0xC0, 0x80}), {0xFFFD, 0xFFFD}},
        {"0xC1 0xBF", Bytes({0xC1, 0xBF}), {0xFFFD, 0xFFFD}},
        {"0xE0 0x80 0x80 is an overlong three-byte form: three", Bytes({0xE0, 0x80, 0x80}), {0xFFFD, 0xFFFD, 0xFFFD}},
        {"0xE0 0xA0 0x80 is the lowest three-byte character, U+0800", Bytes({0xE0, 0xA0, 0x80}), {0x0800}},
        {"0xED 0xA0 0x80 is a surrogate (U+D800): three", Bytes({0xED, 0xA0, 0x80}), {0xFFFD, 0xFFFD, 0xFFFD}},
        {"0xED 0x9F 0xBF is U+D7FF, the last before the surrogates", Bytes({0xED, 0x9F, 0xBF}), {0xD7FF}},
        {"0xF0 0x80 0x80 0x80 is an overlong four-byte form: four", Bytes({0xF0, 0x80, 0x80, 0x80}), {0xFFFD, 0xFFFD, 0xFFFD, 0xFFFD}},
        {"0xF0 0x90 0x80 0x80 is the lowest four-byte character, U+10000", Bytes({0xF0, 0x90, 0x80, 0x80}), {0x10000}},
        {"0xF4 0x8F 0xBF 0xBF is U+10FFFF, the last", Bytes({0xF4, 0x8F, 0xBF, 0xBF}), {0x10FFFF}},
        {"0xF4 0x90 0x80 0x80 is U+110000, past the last: four", Bytes({0xF4, 0x90, 0x80, 0x80}), {0xFFFD, 0xFFFD, 0xFFFD, 0xFFFD}},
        {"0xF5 and every byte above can start nothing", Bytes({0xF5, 0xFF}), {0xFFFD, 0xFFFD}},
        {"a real U+FFFD (0xEF 0xBF 0xBD) is itself, one", Bytes({0xEF, 0xBF, 0xBD}), {0xFFFD}},
        {"a malformed byte between two letters leaves both", Bytes({'A', 0xFF, 'A'}), {'A', 0xFFFD, 'A'}},
        {"a NUL is a character like any other", Bytes({'A', 0, 'A'}), {'A', 0, 'A'}},
    };
    for (const Case& c : cases) {
        const std::vector<uint32_t> got = DecodeAll(c.bytes);
        CHECK_MSG(got == c.expect, std::string("the decoder: ") + c.what);
        // And the font follows it: each U+FFFD is the font's own glyph for it (7 wide) when it has one, and nothing at all when it has none, as for any character it lacks.
        float expectWith = 0.0f, expectWithout = 0.0f;
        std::size_t quadsWith = 0, quadsWithout = 0;
        for (const uint32_t cp : c.expect) {
            if (cp == 0xFFFD) { expectWith += 7.0f; ++quadsWith; }
            else if (cp == 'A') { expectWith += 12.0f; expectWithout += 12.0f; ++quadsWith; ++quadsWithout; }
            // U+0800, U+D7FF, U+10000 and U+10FFFF, and NUL, are not glyphs of the font: nothing.
        }
        MeshData drawnWith, drawnWithout;
        withGlyph.BuildText(c.bytes, 0, drawnWith);
        without.BuildText(c.bytes, 0, drawnWithout);
        CHECK_MSG(drawnWith.vertices.size() == 4 * quadsWith, std::string("drawn, with a glyph for U+FFFD, one quad for each character the font has: ") + c.what);
        CHECK_MSG(drawnWithout.vertices.size() == 4 * quadsWithout, std::string("and with none, a malformed byte draws nothing: ") + c.what);
        CHECK_MSG(::test::nearly(withGlyph.Measure(c.bytes).x, expectWith), std::string("measured, with a glyph for U+FFFD: ") + c.what);
        CHECK_MSG(::test::nearly(without.Measure(c.bytes).x, expectWithout), std::string("measured, with none: ") + c.what);
    }

    // A newline is a line break even when the font has a glyph for it: the glyph is never advanced over, on this line or the next.
    BitmapFont withNewline;
    CHECK_MSG(withNewline.Load(Write("utf8_newline.fnt", Utf8Font(true, true)), error), error);
    CHECK_NEAR(withNewline.Measure("A\nA").x, 12.0f);
    CHECK_NEAR(withNewline.Measure("A\nA").y, 40.0f);
    MeshData broken;
    CHECK(withNewline.BuildText("A\nA", 0, broken));
    CHECK_EQ(broken.vertices.size(), std::size_t{8}); // two quads, and none for the newline
    float secondLeft = 1.0e9f;
    for (const Vertex& v : broken.vertices) {
        if (v.pos.y < -19.0f && v.pos.x < secondLeft) secondLeft = v.pos.x; // the second line's A (yoffset 2: top -22)
    }
    CHECK_NEAR(secondLeft, 0.0f);

    // A decoder at or past the end of the text says so and does not move.
    std::size_t index = 0;
    CHECK_MSG(BitmapFont::DecodeUtf8(std::string(), index) == 0xFFFDu && index == 0, "nothing to decode in an empty string, and the index stays");
    index = 5;
    CHECK_MSG(BitmapFont::DecodeUtf8(std::string("ab"), index) == 0xFFFDu && index == 5, "an index past the end stays where it was");
}

// The decoder against a second statement of the same rule, written the other way round: not a state machine with ranges but a list of the well-formed byte patterns
// (Unicode 15, table 3-7), and the answer at each position is the longest prefix of the rest that is a prefix of one of them. Every string of one to four bytes over the
// bytes that sit on the edges of the ranges is decoded by both, character by character, and they must agree on every character and on how many bytes it took.
void testTheDecoderAgreesWithTheTableOfWellFormedSequencesOnEveryEdge() {
    struct Range { int lo, hi; };
    struct Pattern { int length; Range r[4]; };
    static const Pattern patterns[] = {
        {1, {{0x00, 0x7F}}},
        {2, {{0xC2, 0xDF}, {0x80, 0xBF}}},
        {3, {{0xE0, 0xE0}, {0xA0, 0xBF}, {0x80, 0xBF}}},
        {3, {{0xE1, 0xEC}, {0x80, 0xBF}, {0x80, 0xBF}}},
        {3, {{0xED, 0xED}, {0x80, 0x9F}, {0x80, 0xBF}}},
        {3, {{0xEE, 0xEF}, {0x80, 0xBF}, {0x80, 0xBF}}},
        {4, {{0xF0, 0xF0}, {0x90, 0xBF}, {0x80, 0xBF}, {0x80, 0xBF}}},
        {4, {{0xF1, 0xF3}, {0x80, 0xBF}, {0x80, 0xBF}, {0x80, 0xBF}}},
        {4, {{0xF4, 0xF4}, {0x80, 0x8F}, {0x80, 0xBF}, {0x80, 0xBF}}},
    };
    // The oracle's answer for the text from `at`: how many bytes the first character takes, and its code point (0xFFFD for a replacement).
    const auto oracle = [](const std::vector<int>& b, std::size_t at, std::size_t& took) -> uint32_t {
        const std::size_t left = b.size() - at;
        for (std::size_t k = (left < 4 ? left : 4); k >= 1; --k) {
            for (const Pattern& p : patterns) {
                if (static_cast<std::size_t>(p.length) < k) continue;
                bool prefix = true;
                for (std::size_t i = 0; i < k && prefix; ++i) prefix = b[at + i] >= p.r[i].lo && b[at + i] <= p.r[i].hi;
                if (!prefix) continue;
                took = k;
                if (static_cast<std::size_t>(p.length) != k) return 0xFFFDu; // a prefix of a well-formed sequence and no more of one: one replacement
                if (k == 1) return static_cast<uint32_t>(b[at]);
                uint32_t cp = static_cast<uint32_t>(b[at]) & (k == 2 ? 0x1Fu : k == 3 ? 0x0Fu : 0x07u);
                for (std::size_t i = 1; i < k; ++i) cp = (cp << 6) | (static_cast<uint32_t>(b[at + i]) & 0x3Fu);
                return cp;
            }
        }
        took = 1; // no byte of the text starts anything
        return 0xFFFDu;
    };

    static const int edges[] = {0x00, 0x41, 0x7F, 0x80, 0x8F, 0x90, 0x9F, 0xA0, 0xBF, 0xC0, 0xC1, 0xC2, 0xDF, 0xE0, 0xE1, 0xEC, 0xED, 0xEE, 0xEF, 0xF0, 0xF1, 0xF3, 0xF4, 0xF5, 0xFF};
    constexpr int kEdges = static_cast<int>(sizeof(edges) / sizeof(edges[0]));
    long long compared = 0, disagreements = 0;
    std::string firstDisagreement;
    for (int length = 1; length <= 4; ++length) {
        long long total = 1;
        for (int i = 0; i < length; ++i) total *= kEdges;
        for (long long n = 0; n < total; ++n) {
            std::vector<int> b(static_cast<std::size_t>(length));
            long long rest = n;
            for (int i = 0; i < length; ++i) { b[static_cast<std::size_t>(i)] = edges[rest % kEdges]; rest /= kEdges; }
            std::string text;
            for (const int v : b) text.push_back(static_cast<char>(v));
            std::size_t index = 0, at = 0;
            while (index < text.size()) {
                std::size_t took = 0;
                const uint32_t want = oracle(b, at, took);
                const uint32_t got = BitmapFont::DecodeUtf8(text, index);
                ++compared;
                if (got != want || index != at + took) {
                    ++disagreements;
                    if (firstDisagreement.empty()) {
                        char buffer[160];
                        for (const int v : b) { std::snprintf(buffer, sizeof buffer, "%02X ", v); firstDisagreement += buffer; }
                        std::snprintf(buffer, sizeof buffer, "at byte %zu: got U+%04X to %zu, wanted U+%04X to %zu", at, got, index, want, at + took);
                        firstDisagreement += buffer;
                    }
                    break;
                }
                at = index;
            }
        }
    }
    CHECK_MSG(disagreements == 0, "the decoder and the table of well-formed sequences agree on every character of every string of up to four edge bytes: " + firstDisagreement);
    CHECK_MSG(compared > 300000, "and a lot of them were compared (" + std::to_string(compared) + ")");

    // Whatever the decoder returns that is not U+FFFD re-encodes to exactly the bytes it read (no overlong form gets through), and it never returns a surrogate or a value
    // past U+10FFFF, on a long run of bytes from a fixed generator.
    uint32_t state = 12345u;
    const auto next = [&state]() { state = state * 1664525u + 1013904223u; return state >> 24; };
    std::string soup;
    for (int i = 0; i < 200000; ++i) soup.push_back(static_cast<char>(next()));
    std::vector<std::size_t> lengths;
    const std::vector<uint32_t> decoded = DecodeAll(soup, &lengths);
    CHECK_MSG(decoded.empty() || decoded.back() != 0xDEADBEEFu, "the decoder always moves, and never past the end, on 200000 bytes of noise");
    std::size_t total = 0, at = 0;
    bool reencodes = true, inRange = true;
    for (std::size_t i = 0; i < decoded.size() && decoded[i] != 0xDEADBEEFu; ++i) {
        total += lengths[i];
        const uint32_t cp = decoded[i];
        inRange = inRange && cp <= 0x10FFFFu && !(cp >= 0xD800u && cp <= 0xDFFFu);
        if (cp != 0xFFFDu) {
            std::string enc;
            if (cp < 0x80) enc.push_back(static_cast<char>(cp));
            else if (cp < 0x800) { enc.push_back(static_cast<char>(0xC0 | (cp >> 6))); enc.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
            else if (cp < 0x10000) { enc.push_back(static_cast<char>(0xE0 | (cp >> 12))); enc.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); enc.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
            else { enc.push_back(static_cast<char>(0xF0 | (cp >> 18))); enc.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F))); enc.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); enc.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
            reencodes = reencodes && soup.compare(at, lengths[i], enc) == 0;
        }
        at += lengths[i];
    }
    CHECK_MSG(total == soup.size(), "the characters of the noise add up to exactly its bytes");
    CHECK_MSG(reencodes, "every character the decoder accepts is the shortest encoding of its code point");
    CHECK_MSG(inRange, "and none is a surrogate or past U+10FFFF");
}

void testAsciiIsWhatItWas() {
    BitmapFont utf8, bytes;
    std::string error;
    CHECK_MSG(utf8.Load(Write("ascii_a.fnt", AsciiFont()), error), error);
    CHECK_MSG(bytes.Load(Write("ascii_b.fnt", AsciiFont()), error), error);
    bytes.SetByteWise(true);

    // Every printable ASCII character and the newline, in two orders, so that a decoder that looked ahead or kept state would show.
    std::string forward, backward;
    for (int c = 32; c <= 126; ++c) forward.push_back(static_cast<char>(c));
    forward += "\nA\n";
    backward.assign(forward.rbegin(), forward.rend());
    // Grounded in the font's own numbers and not only in the other mode: the first line is every printable character once, and its width is the sum of their advances.
    float sum = 0.0f;
    for (int c = 32; c <= 126; ++c) sum += static_cast<float>(5 + c % 7);
    CHECK_NEAR(utf8.Measure(forward).x, sum);
    CHECK_NEAR(utf8.Measure(forward).y, 60.0f);
    for (const std::string& text : {forward, backward, std::string(), std::string("\n"), std::string("   ")}) {
        const glm::vec2 a = utf8.Measure(text), b = bytes.Measure(text);
        CHECK_MSG(std::memcmp(&a, &b, sizeof a) == 0, "an ASCII text measures bit for bit as it did");
        MeshData ma, mb;
        const bool builtA = utf8.BuildText(text, 0, ma), builtB = bytes.BuildText(text, 0, mb);
        CHECK_MSG(builtA == builtB, "and builds when it did");
        CHECK_MSG(ma.vertices.size() == mb.vertices.size() && ma.indices == mb.indices &&
                      (ma.vertices.empty() || std::memcmp(ma.vertices.data(), mb.vertices.data(), ma.vertices.size() * sizeof(Vertex)) == 0),
                  "with the same quads, the same texture coordinates and the same indices, byte for byte");
    }
}

void testALongTextOfMalformedBytesIsRead() {
    // The decoder is in a loop over text a game does not control. A megabyte of every kind of byte neither hangs nor crashes, and the width it measures is the sum of what each
    // character is worth: 1,000,000 of a lead byte with nothing after it is a million replacements.
    BitmapFont font;
    std::string error;
    CHECK_MSG(font.Load(Write("utf8_big.fnt", Utf8Font(true)), error), error);
    // Character literals and not casts: a cast of a constant that does not fit a signed char is a warning under MSVC (C4310).
    CHECK_NEAR(font.Measure(std::string(1000000, '\xF0')).x, 7000000.0f);
    CHECK_NEAR(font.Measure(std::string(1000000, '\x80')).x, 7000000.0f);
    std::string noise;
    uint32_t state = 99u;
    for (int i = 0; i < 1000000; ++i) { state = state * 1664525u + 1013904223u; noise.push_back(static_cast<char>(state >> 24)); }
    const glm::vec2 size = font.Measure(noise);
    CHECK_MSG(size.x > 0.0f && size.y >= 20.0f, "noise measures to something and returns");
    MeshData mesh;
    CHECK_MSG(font.BuildText(noise.substr(0, 20000), 0, mesh), "and builds");
}

void runTests() {
    const ::test::OwnTempFolder ownTemp("bitmapfont");
    TheDescriptorReads();
    MeasureTakesTheWidestLine();
    TextBecomesQuads();
    APageIsOneMesh();
    WhatIsRefused();
    APageIdIsNotAnAllocationRequest();
    AnUnloadedFontDrawsNothing();
    testMeasureAndBuildTextDecodeUtf8();
    testAMalformedByteIsOneReplacementPerMaximalSubpart();
    testTheDecoderAgreesWithTheTableOfWellFormedSequencesOnEveryEdge();
    testAsciiIsWhatItWas();
    testALongTextOfMalformedBytesIsRead();
}

} // namespace

// The floor is the count (GCC 13.3 and Clang 18.1.3 agree, Linux x64): a floor far under what a suite makes lets a block of cases fall out of runTests() and stay green. Raised in step with the cases, never lowered.
TEST_MAIN("test_bitmapfont", 239)
