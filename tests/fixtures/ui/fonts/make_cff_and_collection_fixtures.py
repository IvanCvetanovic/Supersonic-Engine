# Builds the two tiny fixtures that exercise the other two things a font file can start with: an OpenType font with CFF outlines ('OTTO') and a collection ('ttcf').
# Both are made from the glyphs of the Arabic fixture (a subset of DejaVu Sans Bold: the license beside it covers them).
import sys
from fontTools.ttLib import TTFont, TTCollection
from fontTools.subset import Subsetter, Options
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.t2CharStringPen import T2CharStringPen

src = TTFont('SupersonicFixtureArabic.ttf')
sub = Subsetter(Options())
sub.populate(unicodes=[0x41, 0x42, 0x43, 0x20])
sub.subset(src)
glyphOrder = src.getGlyphOrder()
glyphSet = src.getGlyphSet()
cmap = src.getBestCmap()
charStrings = {}
advances = {}
for name in glyphOrder:
    pen = T2CharStringPen(glyphSet[name].width, glyphSet)
    glyphSet[name].draw(pen)
    charStrings[name] = pen.getCharString()
    advances[name] = (glyphSet[name].width, 0)
fb = FontBuilder(src['head'].unitsPerEm, isTTF=False)
fb.setupGlyphOrder(glyphOrder)
fb.setupCharacterMap(cmap)
fb.setupCFF('SupersonicFixtureOpenType', {'FullName': 'Supersonic Fixture OpenType'}, charStrings, {})
fb.setupHorizontalMetrics(advances)
fb.setupHorizontalHeader(ascent=src['hhea'].ascent, descent=src['hhea'].descent)
fb.setupNameTable({'familyName': 'Supersonic Fixture OpenType', 'styleName': 'Regular'})
fb.setupOS2(sTypoAscender=src['hhea'].ascent, sTypoDescender=src['hhea'].descent, usWinAscent=src['hhea'].ascent, usWinDescent=-src['hhea'].descent)
fb.setupPost()
fb.save('SupersonicFixtureOpenType.otf')

a = TTFont('SupersonicFixtureArabic.ttf'); s = Subsetter(Options()); s.populate(unicodes=[0x41, 0x42]); s.subset(a)
b = TTFont('SupersonicFixtureArabic.ttf'); s = Subsetter(Options()); s.populate(unicodes=[0x43, 0x44]); s.subset(b)
coll = TTCollection(); coll.fonts = [a, b]
coll.save('SupersonicFixtureCollection.ttc')
