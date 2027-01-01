#!/usr/bin/env python3
"""Writes the table of what file systems may ignore in a letter as C++, from the Unicode data of Python. The build runs it.

Two names a file system takes for one always have to get the same letters here. Others may get the same as well, those
are only looked at more closely. So this goes further than any file system: compatibility forms are taken apart, and
marks and invisible characters are dropped. Usage: generate_lookalike_table.py --out lookalike_table.cpp
"""

import argparse
import sys
import unicodedata
from pathlib import Path

SURROGATES = range(0xD800, 0xE000)
# The code takes these apart by arithmetic.
HANGUL_SYLLABLES = range(0xAC00, 0xD7A4)
# Default_Ignorable_Code_Point as far as the category does not tell.
INVISIBLE = [
    range(0x034F, 0x0350),
    range(0x115F, 0x1161),
    range(0x17B4, 0x17B6),
    range(0x180B, 0x1810),
    range(0x2065, 0x2066),
    range(0xFE00, 0xFE10),
    range(0xFFF0, 0xFFF9),
    range(0xE0000, 0xE1000),
]
# HFS+ takes the old capital letters of Georgian for the letters of today, Unicode for those of the old lower case.
GEORGIAN = {0x2D00 + offset: 0x10D0 + offset for offset in range(0x26)}
LETTERS_PER_LINE = 10
ENTRIES_PER_LINE = 5


def is_dropped(character):
    return (
        unicodedata.combining(character) != 0
        or unicodedata.category(character) == "Cf"
        or any(ord(character) in invisible for invisible in INVISIBLE)
    )


def folded(character):
    """Upper case first: it brings letters like the dotless i to the others."""
    text = character
    while (further := unicodedata.normalize("NFKD", text.upper().casefold())) != text:
        text = further
    return "".join(letter for letter in text if not is_dropped(letter)).translate(GEORGIAN)


def rows(values, per_line):
    return "".join(
        "            " + " ".join(values[start : start + per_line]) + "\n" for start in range(0, len(values), per_line)
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    out = parser.parse_args().out

    letters = ""
    entries = []
    for code in range(0x80, sys.maxunicode + 1):
        if code in SURROGATES or code in HANGUL_SYLLABLES:
            continue
        if (text := folded(chr(code))) == chr(code):
            continue
        if text not in letters:
            letters += text
        entries.append((code, letters.index(text), len(text)))

    source = (
        "// Written by scripts/generate_lookalike_table.py.\n"
        '#include "lookalike_table.hpp"\n\n#include <array>\n\n'
        "namespace LookalikeTable\n{\n    namespace\n    {\n"
        f"        constexpr std::array<char32_t, {len(letters)}u> allLetters{{\n"
        + rows([f"0x{ord(letter):X}," for letter in letters], LETTERS_PER_LINE)
        + "        };\n\n"
        f"        constexpr std::array<Entry, {len(entries)}u> allEntries{{{{\n"
        + rows([f"{{0x{code:X}, {start}, {length}}}," for code, start, length in entries], ENTRIES_PER_LINE)
        + "        }};\n    }\n\n"
        "    std::span<char32_t const> letters()\n    {\n        return allLetters;\n    }\n\n"
        "    std::span<Entry const> entries()\n    {\n        return allEntries;\n    }\n}\n"
    )
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(source, encoding="utf-8")


if __name__ == "__main__":
    main()
