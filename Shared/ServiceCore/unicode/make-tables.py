#!/usr/bin/env python3
"""Writes grapheme_tables.generated.hpp: what joins the character before it, and
what is a picture that a zero-width joiner can continue. Run it with a Python whose
`unicodedata` is new enough; `--check` only compares."""
import pathlib
import sys
import unicodedata

TARGET = pathlib.Path(__file__).parent / "grapheme_tables.generated.hpp"

# Extended_Pictographic, from emoji-data.txt. Python does not know this property.
PICTURES = """A9 AE 203C 2049 2122 2139 2194-2199 21A9-21AA 231A-231B 2328 2388 23CF 23E9-23F3 23F8-23FA 24C2 25AA-25AB 25B6
25C0 25FB-25FE 2600-2605 2607-2612 2614-2685 2690-2705 2708-2712 2714 2716 271D 2721 2728 2733-2734 2744 2747 274C 274E
2753-2755 2757 2763-2767 2795-2797 27A1 27B0 27BF 2934-2935 2B05-2B07 2B1B-2B1C 2B50 2B55 3030 303D 3297 3299
1F000-1F0FF 1F10D-1F10F 1F12F 1F16C-1F171 1F17E-1F17F 1F18E 1F191-1F19A 1F1AD-1F1E5 1F201-1F20F 1F21A 1F22F
1F232-1F23A 1F23C-1F23F 1F249-1F3FA 1F400-1F53D 1F546-1F64F 1F680-1F6FF 1F774-1F77F 1F7D5-1F7FF 1F80C-1F80F
1F848-1F84F 1F85A-1F85F 1F888-1F88F 1F8AE-1F8FF 1F90C-1F93A 1F93C-1F945 1F947-1FAFF 1FC00-1FFFD"""

# Not marks by their category, and joined all the same: the zero-width joiner and
# non-joiner, the half-width voicing marks, skin tones, and the letters of flags.
JOINED = {0x200C, 0x200D, 0xFF9E, 0xFF9F, *range(0x1F3FB, 0x1F400), *range(0xE0020, 0xE0080)}


def ranges(points):
    found = []
    for point in sorted(points):
        if found and found[-1][1] == point - 1:
            found[-1][1] = point
        else:
            found.append([point, point])
    return found


def table(name, found):
    cells = ["{0x%X, 0x%X}" % tuple(pair) for pair in found]
    lines = ["    " + ", ".join(cells[index:index + 6]) + "," for index in range(0, len(cells), 6)]
    return "inline constexpr Range %s[] = {\n%s\n};\n" % (name, "\n".join(lines))


def main():
    joined = {point for point in range(0x110000) if unicodedata.category(chr(point)) in ("Mn", "Me", "Mc")} | JOINED
    pictures = [[int(end, 16) for end in (part.split("-") * 2)[:2]] for part in PICTURES.split()]
    text = "// Written by make-tables.py from Unicode %s. Do not edit.\n#pragma once\n\nnamespace xsime::service::unicode {\nstruct Range {\n    char32_t first, last;\n};\n%s%s} // namespace xsime::service::unicode\n" % (
        unicodedata.unidata_version, table("kJoined", ranges(joined)), table("kPictures", pictures))
    if "--check" in sys.argv:
        sys.exit(0 if TARGET.read_text(encoding="utf-8") == text else "grapheme_tables.generated.hpp is not up to date")
    TARGET.write_text(text, encoding="utf-8")


main()
