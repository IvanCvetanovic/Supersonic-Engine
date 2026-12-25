#!/usr/bin/env python3
"""The character tables of core/TextShaping (HU5), written from Python's unicodedata.

    python3 tools/gen_text_tables.py --write src/core/TextTables.inc tests/TextAssigned.inc
    python3 tools/gen_text_tables.py --check src/core/TextTables.inc tests/TextAssigned.inc     # tools/check.sh docs; 77 with another Unicode version

unicodedata gives the bidi class, the general category, the mirrored flag, the decompositions of the Arabic presentation forms and the East Asian width. It does not
give three things this needs, which are written out below from the Unicode data files: the Arabic joining type (by the letter's name), the mirror partners whose names
do not say which one is the other, and the bidi class of an unassigned code point (the @missing lines of DerivedBidiClass). test_textshaping holds all of them against
libfribidi, code point by code point, where that library is installed.
"""

import sys
import unicodedata

UNICODE = "15.1.0"

# The order of TextShaping::BidiClass (src/core/TextShaping.hpp).
CLASSES = ["L", "R", "AL", "EN", "ES", "ET", "AN", "CS", "NSM", "BN", "B", "S", "WS", "ON", "LRE", "LRO", "RLE", "RLO", "PDF", "LRI", "RLI", "FSI", "PDI"]

# The defaults of unassigned code points (DerivedBidiClass.txt).
DEFAULT_R = [(0x0590, 0x05FF), (0x07C0, 0x085F), (0xFB1D, 0xFB4F), (0x10800, 0x10CFF), (0x10D40, 0x10EBF), (0x10F00, 0x10F2F), (0x10F70, 0x10FFF),
             (0x1E800, 0x1EC6F), (0x1ECC0, 0x1ECFF), (0x1ED50, 0x1EDFF), (0x1EF00, 0x1EFFF)]
DEFAULT_AL = [(0x0600, 0x07BF), (0x0860, 0x08FF), (0xFB50, 0xFDCF), (0xFDF0, 0xFDFF), (0xFE70, 0xFEFF), (0x10D00, 0x10D3F), (0x10EC0, 0x10EFF), (0x10F30, 0x10F6F),
              (0x1EC70, 0x1ECBF), (0x1ED00, 0x1ED4F), (0x1EE00, 0x1EEFF)]
DEFAULT_ET = [(0x20A0, 0x20CF)]
DEFAULT_BN = [(0x2065, 0x2065), (0xFDD0, 0xFDEF), (0xFFF0, 0xFFF8), (0xFFFE, 0xFFFF), (0xE0000, 0xE0FFF)] + [(p * 0x10000 + 0xFFFE, p * 0x10000 + 0xFFFF) for p in range(1, 17)]

# The mirrored characters whose partner the names do not give (BidiMirroring.txt), each pair once.
MIRROR_PAIRS = [
    (0x0F3A, 0x0F3B), (0x0F3C, 0x0F3D), (0x169B, 0x169C), (0x2209, 0x220C), (0x2215, 0x29F5), (0x221F, 0x2BFE), (0x2220, 0x29A3), (0x2221, 0x299B), (0x2222, 0x29A0),
    (0x2224, 0x2AEE), (0x223C, 0x223D), (0x2243, 0x22CD), (0x2245, 0x224C), (0x2252, 0x2253), (0x2254, 0x2255), (0x2280, 0x2281), (0x228F, 0x2290), (0x2291, 0x2292),
    (0x2298, 0x29B8), (0x22A6, 0x2ADE), (0x22A8, 0x2AE4), (0x22A9, 0x2AE3), (0x22B2, 0x22B3), (0x22B4, 0x22B5), (0x22B6, 0x22B7), (0x22B8, 0x27DC), (0x22E0, 0x22E1),
    (0x22E2, 0x22E3), (0x22E4, 0x22E5), (0x22EA, 0x22EB), (0x22EC, 0x22ED), (0x22F0, 0x22F1), (0x22F2, 0x22FA), (0x22F3, 0x22FB), (0x22F4, 0x22FC), (0x22F6, 0x22FD),
    (0x22F7, 0x22FE), (0x27C8, 0x27C9), (0x27CB, 0x27CD), (0x2993, 0x2994), (0x2995, 0x2996), (0x29A4, 0x29A5), (0x29C4, 0x29C5), (0x29CF, 0x29D0), (0x29F8, 0x29F9),
    (0x2A2B, 0x2A2C), (0x2A3C, 0x2A3D), (0x2A64, 0x2A65), (0x2A83, 0x2A84), (0x2AAA, 0x2AAB), (0x2AAC, 0x2AAD), (0x2AEC, 0x2AED),
]
NAME_SWAPS = [("LEFT", "RIGHT"), ("LESS-THAN", "GREATER-THAN"), ("SUBSET", "SUPERSET"), ("PRECEDES", "SUCCEEDS"), ("PRECEDING", "SUCCEEDING"),
              ("ELEMENT OF", "CONTAINS AS MEMBER"), ("ASSERTION", "REVERSE ASSERTION")]

# The Arabic blocks whose letters have a joining type here (ArabicShaping.txt), and the letters that join on their right side only, by the words of their names.
ARABIC_BLOCKS = [(0x0600, 0x06FF), (0x0750, 0x077F), (0x0870, 0x08FF)]
RIGHT_WORDS = {"ALEF", "DAL", "DDAL", "DAHAL", "DDAHAL", "DUL", "THAL", "REH", "RREH", "ZAIN", "JEH", "WAW", "OE", "YU", "VE", "AE"}
RIGHT_NAMES = {"U", "HEH WITH YEH ABOVE", "YEH BARREE", "YEH BARREE WITH HAMZA ABOVE", "TEH MARBUTA", "TEH MARBUTA GOAL", "YEH WITH TAIL", "ROHINGYA YEH",
               "U WITH HAMZA ABOVE"}


def mirror_of(code):
    char = chr(code)
    if not unicodedata.mirrored(char):
        return None
    name = unicodedata.name(char, "")
    for a, b in NAME_SWAPS:
        for x, y in ((a, b), (b, a)):
            if x not in name:
                continue
            other = name.replace(x, "\0").replace(y, x).replace("\0", y)
            if other == name:
                continue
            try:
                found = ord(unicodedata.lookup(other))
            except KeyError:
                continue
            if found != code and unicodedata.mirrored(chr(found)):
                return found
    return None


def bidi_class(code):
    name = unicodedata.bidirectional(chr(code))
    if name:
        return name
    for table, value in ((DEFAULT_BN, "BN"), (DEFAULT_AL, "AL"), (DEFAULT_R, "R"), (DEFAULT_ET, "ET")):
        if any(first <= code <= last for first, last in table):
            return value
    return "L"


def joining_type(code):
    """'D', 'R', 'C', 'T' or 'U'."""
    char = chr(code)
    category = unicodedata.category(char)
    if code in (0x0640, 0x200D):
        return "C"
    if code == 0x200C:
        return "U"
    if category in ("Mn", "Me"):
        return "T"
    if category == "Cf":
        prepended = 0x0600 <= code <= 0x0605 or code in (0x06DD, 0x0890, 0x0891, 0x08E2, 0x110BD, 0x110CD) or 0x2066 <= code <= 0x2069 or 0x13439 <= code <= 0x1343F
        return "U" if prepended else "T"
    if category != "Lo" or not any(first <= code <= last for first, last in ARABIC_BLOCKS):
        return "U"
    name = unicodedata.name(char, "")
    if name.startswith("ARABIC TATWEEL "):
        return "C"
    if name == "ARABIC VERTICAL TAIL":
        return "R"
    if not name.startswith("ARABIC LETTER "):
        return "U"
    name = name[len("ARABIC LETTER "):]
    if name in ("HAMZA", "HIGH HAMZA", "LOW ALEF"):
        return "U"
    if name in RIGHT_NAMES:
        return "R"
    if "ALEF MAKSURA" in name:
        return "D"
    if set(name.split(" WITH ")[0].split()) & RIGHT_WORDS:
        return "R"
    return "D"


def breaks_anywhere(code):
    """A line may break on either side of these (before kinsoku has its say): kana, ideographs, full-width forms. Korean is written with spaces and is not here."""
    if 0x1100 <= code <= 0x11FF or 0x3130 <= code <= 0x318F or 0xA960 <= code <= 0xA97F or 0xAC00 <= code <= 0xD7FF:
        return False
    if 0xFF61 <= code <= 0xFF9F:
        return True
    return unicodedata.east_asian_width(chr(code)) in ("W", "F")


def ranges(value_of):
    """[(first, last, value)] of the code points whose value is not None."""
    out = []
    for code in range(0x110000):
        if 0xD800 <= code <= 0xDFFF:
            continue
        value = value_of(code)
        if value is None:
            continue
        if out and out[-1][1] == code - 1 and out[-1][2] == value:
            out[-1][1] = code
        else:
            out.append([code, code, value])
    return out


def rows(items, per_line):
    lines = []
    for start in range(0, len(items), per_line):
        lines.append("    " + " ".join(items[start:start + per_line]))
    return "\n".join(lines)


def forms():
    table = {}
    ligatures = {}
    for code in list(range(0xFB50, 0xFE00)) + list(range(0xFE70, 0xFF00)):
        parts = unicodedata.decomposition(chr(code)).split()
        if not parts or parts[0] not in ("<isolated>", "<final>", "<initial>", "<medial>"):
            continue
        slot = ("<isolated>", "<final>", "<initial>", "<medial>").index(parts[0])
        bases = [int(part, 16) for part in parts[1:]]
        if len(bases) == 1:
            table.setdefault(bases[0], [0, 0, 0, 0])[slot] = code
        elif len(bases) == 2 and bases[0] == 0x0644 and bases[1] in (0x0622, 0x0623, 0x0625, 0x0627):
            ligatures.setdefault(bases[1], [0, 0])[slot] = code
    return table, ligatures


def generate():
    mirrors = {}
    for first, second in MIRROR_PAIRS:
        mirrors[first] = second
        mirrors[second] = first
    for code in range(0x110000):
        other = mirror_of(code) if not 0xD800 <= code <= 0xDFFF else None
        if other is not None:
            assert mirrors.get(code, other) == other, hex(code)
            mirrors[code] = other
    for code, other in mirrors.items():
        assert mirrors[other] == code, hex(code)
    brackets = [(code, mirrors[code]) for code in sorted(mirrors) if unicodedata.category(chr(code)) == "Ps"]
    for _, close in brackets:
        assert unicodedata.category(chr(close)) == "Pe", hex(close)

    presentation, lam_alef = forms()

    def named_class(code):
        name = bidi_class(code)
        return None if name == "L" else CLASSES.index(name)

    def joining(code):
        value = joining_type(code)
        return None if value == "U" else value

    def wide(code):
        return True if breaks_anywhere(code) else None

    out = []
    out.append("// Generated by tools/gen_text_tables.py from unicodedata %s. Do not edit: change the generator and run it with --write." % UNICODE)
    out.append("// Included by core/TextShaping.cpp only.")
    out.append("// The data is derived from the Unicode Character Database, (c) Unicode, Inc.: see https://www.unicode.org/license.txt")
    out.append("")
    out.append("// Bidi classes that are not L, as BidiClass indices.")
    out.append("constexpr ClassRange kBidiRanges[] = {")
    out.append(rows(["{0x%04X, 0x%04X, %d}," % (a, b, v) for a, b, v in ranges(named_class)], 6))
    out.append("};")
    out.append("")
    out.append("// Each mirrored character and its partner.")
    out.append("constexpr CodePair kMirrors[] = {")
    out.append(rows(["{0x%04X, 0x%04X}," % (code, mirrors[code]) for code in sorted(mirrors)], 8))
    out.append("};")
    out.append("")
    out.append("// Paired brackets: the opening one and the closing one.")
    out.append("constexpr CodePair kBrackets[] = {")
    out.append(rows(["{0x%04X, 0x%04X}," % pair for pair in brackets], 8))
    out.append("};")
    out.append("")
    out.append("// A letter and its presentation forms: isolated, final, initial, medial (0: there is none).")
    out.append("constexpr ArabicForms kArabicForms[] = {")
    out.append(rows(["{0x%04X, {0x%04X, 0x%04X, 0x%04X, 0x%04X}}," % ((base,) + tuple(presentation[base])) for base in sorted(presentation)], 3))
    out.append("};")
    out.append("")
    out.append("// Lam followed by an alef: the alef, the isolated ligature and the final one.")
    out.append("constexpr LamAlef kLamAlef[] = {")
    out.append(rows(["{0x%04X, 0x%04X, 0x%04X}," % (alef, lam_alef[alef][0], lam_alef[alef][1]) for alef in sorted(lam_alef)], 4))
    out.append("};")
    out.append("")
    out.append("// Joining types that are not U.")
    out.append("constexpr JoiningRange kJoiningRanges[] = {")
    out.append(rows(["{0x%04X, 0x%04X, JoiningType::%s}," % (a, b, v) for a, b, v in ranges(joining)], 4))
    out.append("};")
    out.append("")
    out.append("// Where a line may break between any two characters (CJK).")
    out.append("constexpr CodeRange kBreakAnywhere[] = {")
    out.append(rows(["{0x%04X, 0x%04X}," % (a, b) for a, b, _ in ranges(wide)], 8))
    out.append("};")
    out.append("")
    return "\n".join(out)


def assigned():
    """For test_textshaping only: the code points unicodedata names as assigned, to leave the others out of the comparison with FriBidi."""

    def used(code):
        return None if unicodedata.category(chr(code)) == "Cn" else True

    out = ["// Generated by tools/gen_text_tables.py from unicodedata %s. Do not edit. The code points Unicode assigns (surrogates left out)." % UNICODE,
           "constexpr char32_t kAssigned[][2] = {", rows(["{0x%04X, 0x%04X}," % (a, b) for a, b, _ in ranges(used)], 8), "};", ""]
    return "\n".join(out)


def main(argv):
    if len(argv) != 3 or argv[0] not in ("--write", "--check"):
        sys.stderr.write(__doc__)
        return 2
    if unicodedata.unidata_version != UNICODE:
        print("NOT CHECKED - the unicodedata of this python is %s, and the tables are made from %s" % (unicodedata.unidata_version, UNICODE))
        return 77
    files = [(argv[1], generate()), (argv[2], assigned())]
    if argv[0] == "--write":
        for path, text in files:
            with open(path, "w", newline="\n") as out:
                out.write(text)
        return 0
    status = 0
    for path, text in files:
        with open(path, "r", newline=None) as current:
            if current.read() != text:
                print("%s is not what tools/gen_text_tables.py writes: run it with --write %s %s" % (path, argv[1], argv[2]))
                status = 1
    return status


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
