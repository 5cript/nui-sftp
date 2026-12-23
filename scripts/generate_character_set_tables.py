#!/usr/bin/env python3
"""Writes the tables of the legacy character sets as C++, from the codecs of Python. The build runs it.

The converters of the operating systems differ: a Linux without glibc's extra ones lacks most sets, and Windows has
older revisions of a few. Python brings its own codecs. Usage: generate_character_set_tables.py --out legacy_tables.cpp
"""

import argparse
import unicodedata
from pathlib import Path

CODECS = {
    **{f"Windows{number}": f"cp{number}" for number in range(1250, 1259)},
    **{f"Iso8859_{part}": f"iso8859_{part}" for part in (*range(1, 10), 13, 15)},
    "ShiftJis": "cp932",
}

# Windows-1258 writes most Vietnamese letters as a letter and a tone mark: grave, hook, tilde, acute, dot below.
TONES = "\u0300\u0309\u0303\u0301\u0323"

FIRST_BEYOND_ASCII = 0x80
FIRST_TRAIL_BYTE = 0x40
VALUES_PER_LINE = 10
PAIRS_PER_LINE = 5


def character_of(codec, raw):
    """The character of raw, None for none, a control character or a private use character."""
    try:
        text = raw.decode(codec)
    except UnicodeDecodeError:
        return None
    if len(text) != 1 or ord(text) < 0xA0 or 0xE000 <= ord(text) <= 0xF8FF:
        return None
    return text


def double_byte_characters(codec, singles):
    """The double-byte characters, each with the bytes Windows writes for it when there are several."""

    def preference(raw):
        # The second copy of the IBM extensions, at 0xED and 0xEE, is the one Windows only reads.
        return raw[0] in (0xED, 0xEE), raw

    found = {}
    leads = [lead for lead in range(FIRST_BEYOND_ASCII, 0x100) if bytes([lead]) not in singles]
    candidates = [bytes([lead, trail]) for lead in leads for trail in range(FIRST_TRAIL_BYTE, 0x100)]
    for raw in sorted(candidates, key=preference):
        if character := character_of(codec, raw):
            found.setdefault(character, raw)
    return {raw: character for character, raw in found.items()}


def toned_characters(codec, singles):
    """The characters the set only has as a letter and a tone mark, so "ệ" is found both ways."""
    letters = {bytes([code]): chr(code) for code in range(FIRST_BEYOND_ASCII) if chr(code).isalpha()} | singles
    pairs = {}
    for letter_bytes, letter in letters.items():
        for tone in TONES:
            composed = unicodedata.normalize("NFC", letter + tone)
            if len(composed) == 1 and composed not in singles.values():
                pairs[letter_bytes + tone.encode(codec)] = composed
    return pairs


def rows(values, per_line):
    return "".join(
        "            " + " ".join(values[start : start + per_line]) + "\n" for start in range(0, len(values), per_line)
    )


def table(name, codec):
    singles = {}
    for code in range(FIRST_BEYOND_ASCII, 0x100):
        if character := character_of(codec, bytes([code])):
            singles[bytes([code])] = character
    assert len(set(singles.values())) == len(singles)

    pairs = {}
    if name == "ShiftJis":
        pairs = double_byte_characters(codec, singles)
    elif name == "Windows1258":
        pairs = toned_characters(codec, singles)
    assert len(set(pairs.values())) == len(pairs)

    codes = [ord(singles.get(bytes([code]), "\0")) for code in range(FIRST_BEYOND_ASCII, 0x100)]
    text = f"        constexpr std::array<char16_t, 128u> singles{name}{{\n"
    text += rows([f"0x{code:04X}," for code in codes], VALUES_PER_LINE) + "        };\n\n"
    if pairs:
        values = [f"{{0x{raw.hex().upper()}, 0x{ord(pairs[raw]):04X}}}," for raw in sorted(pairs)]
        text += f"        constexpr std::array<PairedCharacter, {len(pairs)}u> pairs{name}{{{{\n"
        text += rows(values, PAIRS_PER_LINE) + "        }};\n\n"
    pairs_member = f", .pairs = pairs{name}" if pairs else ""
    case = f"            case CharacterSet::{name}:\n"
    case += f"                return LegacyTable{{.singles = singles{name}{pairs_member}}};\n"
    return text, case


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    out = parser.parse_args().out

    tables, cases = zip(*(table(name, codec) for name, codec in CODECS.items()))
    source = (
        "// Written by scripts/generate_character_set_tables.py, do not edit.\n"
        "// clang-format off\n"
        '#include "legacy_tables.hpp"\n\n'
        "#include <array>\n\n"
        "namespace CharacterSets::Detail\n{\n"
        "    using SharedData::CharacterSet;\n\n"
        "    namespace\n    {\n" + "".join(tables).rstrip("\n") + "\n    }\n\n"
        "    std::optional<LegacyTable> legacyTable(CharacterSet characterSet)\n    {\n"
        "        switch (characterSet)\n        {\n"
        "            case CharacterSet::Utf8:\n                return std::nullopt;\n"
        + "".join(cases)
        + "        }\n        return std::nullopt;\n    }\n}\n"
    )
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(source.encode("utf-8"))


if __name__ == "__main__":
    main()
