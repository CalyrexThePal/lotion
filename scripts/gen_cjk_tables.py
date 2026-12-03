#!/usr/bin/env python3
"""Generate src/core/cjk_tables.inc: the GB18030 and Big5 (CP950) code tables
used by src/core/encoding.cpp to open and save Chinese text files without any
external conversion library (no iconv, ICU or OS code page APIs).

Usage:  python3 scripts/gen_cjk_tables.py > src/core/cjk_tables.inc

Tables are taken from Python's own 'gb18030' and 'cp950' codecs, so the output
is reproducible on any machine with Python 3.

Layout (all strings are UTF-8 u8"" literals, one per lead byte, so every
compiler accepts them; U+FFFD marks an unmapped slot):
  kGb2Rows[126]   GB18030 two-byte area, lead 0x81..0xFE, 190 cells per row for
                  trail 0x40..0x7E, 0x80..0xFE.
  kBig5Rows[126]  Big5 / CP950, lead 0x81..0xFE, 157 cells per row for trail
                  0x40..0x7E, 0xA1..0xFE.
  kBig5Preferred  Big5 encoder overrides matching Python / Windows CP950: the
                  standard code of characters with two codes (U+5341 -> A451)
                  and one-way best-fit codes (U+00A2 -> A246).
  kGb4Ranges[]    GB18030 four-byte BMP area: {linear index, first code point}
                  runs. Four-byte linear index 0..39419 maps onto the BMP code
                  points that have no one/two-byte code, in ascending order.
"""

import sys
import unicodedata

GB_TRAILS = list(range(0x40, 0x7F)) + list(range(0x80, 0xFF))
BIG5_TRAILS = list(range(0x40, 0x7F)) + list(range(0xA1, 0xFF))
UNMAPPED = "�"


def literal_char(ch: str) -> str:
    """Return a safe C++ u8 literal spelling for one code point."""
    if ch == UNMAPPED:
        return ch
    cat = unicodedata.category(ch)
    # Escape anything invisible or layout-affecting (controls, format chars incl.
    # bidi overrides, separators, private use) so the source stays readable and
    # free of -Wbidi-chars warnings.
    if cat in ("Cc", "Cf", "Co", "Cs", "Zl", "Zp", "Zs", "Mn", "Me", "Cn") or ch in '"\\':
        return "\\u%04X" % ord(ch)
    return ch


def decode_cell(lead: int, trail: int, codec: str) -> str:
    try:
        s = bytes([lead, trail]).decode(codec)
    except UnicodeDecodeError:
        return UNMAPPED
    if len(s) != 1 or ord(s) < 0x80 or ord(s) > 0xFFFF:
        return UNMAPPED
    return s


def emit_rows(name: str, codec: str, trails: list) -> None:
    print(f"// {codec}: 126 rows (lead 0x81..0xFE) x {len(trails)} cells")
    print(f"constexpr const char8_t* {name}[126] = {{")
    for lead in range(0x81, 0xFF):
        cells = "".join(literal_char(decode_cell(lead, t, codec)) for t in trails)
        print(f'    u8"{cells}", // 0x{lead:02X}')
    print("};")
    print()


def emit_big5_preferred() -> None:
    """Encoder choices that differ from "lowest code that decodes to it":
    characters with two Big5 codes where the standard one is not the lowest
    (U+5341 is A451, not the compatibility code A2CC), plus CP950's one-way
    best-fit codes (U+00A2 CENT SIGN is written as A246, FULLWIDTH CENT SIGN)."""
    first = {}
    for lead in range(0x81, 0xFF):
        for t in BIG5_TRAILS:
            ch = decode_cell(lead, t, "cp950")
            if ch != UNMAPPED:
                first.setdefault(ch, (lead << 8) | t)
    pairs = []
    for cp in range(0x80, 0x10000):
        if 0xD800 <= cp <= 0xDFFF:
            continue
        try:
            enc = chr(cp).encode("cp950")
        except UnicodeEncodeError:
            continue
        if len(enc) == 2 and int.from_bytes(enc, "big") != first.get(chr(cp)):
            pairs.append((cp, int.from_bytes(enc, "big")))
    assert pairs, "expected at least one preferred-code override"
    print("// Big5 encoder overrides: {code point, code} (default: lowest code that decodes to it)")
    print(f"constexpr uint16_t kBig5Preferred[{len(pairs)}][2] = {{")
    print("    " + ", ".join("{0x%04X, 0x%04X}" % p for p in pairs) + ",")
    print("};")
    print()


def gb4_linear(b: bytes) -> int:
    return (b[0] - 0x81) * 12600 + (b[1] - 0x30) * 1260 + (b[2] - 0x81) * 10 + (b[3] - 0x30)


def emit_gb4_ranges() -> None:
    pairs = []
    for cp in range(0x80, 0x10000):
        if 0xD800 <= cp <= 0xDFFF:
            continue
        enc = chr(cp).encode("gb18030")
        if len(enc) == 4:
            pairs.append((gb4_linear(enc), cp))
    pairs.sort()
    assert [p[0] for p in pairs] == list(range(len(pairs))), "4-byte BMP area must be dense"
    assert all(a[1] < b[1] for a, b in zip(pairs, pairs[1:])), "4-byte BMP area must be monotonic"
    ranges = []
    for lin, cp in pairs:
        if ranges and lin - ranges[-1][0] == cp - ranges[-1][1]:
            continue
        ranges.append((lin, cp))
    print(f"// GB18030 four-byte BMP runs: {{linear index, first code point}}; {len(pairs)} codes total")
    print(f"constexpr uint32_t kGb4BmpCount = {len(pairs)};")
    print(f"constexpr uint32_t kGb4Ranges[{len(ranges)}][2] = {{")
    for i in range(0, len(ranges), 6):
        chunk = ", ".join("{%d, 0x%04X}" % r for r in ranges[i:i + 6])
        print(f"    {chunk},")
    print("};")


def main() -> None:
    print("// clang-format off")
    print("// GENERATED by scripts/gen_cjk_tables.py from Python's gb18030 / cp950 codecs. Do not edit.")
    print("// Included only by src/core/encoding.cpp.")
    print()
    emit_rows("kGb2Rows", "gb18030", GB_TRAILS)
    emit_rows("kBig5Rows", "cp950", BIG5_TRAILS)
    emit_big5_preferred()
    emit_gb4_ranges()
    print("// clang-format on")


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    main()
