#!/usr/bin/env python3
"""Make c2o-text's Unicode tables from the Unicode Character Database.

    python3 -I tools/mkucd.py <ucd-folder> [<output-folder>]

The folder is laid out as on unicode.org (auxiliary/, emoji/, extracted/)
and holds the Unicode license.txt. Writes ucd_tables.c and
UNICODE-LICENSE.txt into the output folder (user/lib/text by default).
The same input gives the same bytes. Our own code.
"""
import os
import re
import sys

VERSION = "18.0.0"
N = 0x110000

# The same order as the enums in user/lib/text/ucd.h.
LB = ("AL BK CR LF NL SP ZW ZWJ CM WJ GL AK AP AS B2 BA BB CB CL CP EB EM EX "
      "H2 H3 HH HL HY ID IN IS JL JT JV NS NU OP PO PR QU RI SY VF VI").split()
GCB = ("Other CR LF Control Extend ZWJ Regional_Indicator Prepend SpacingMark "
       "L V T LV LVT").split()
INCB = ["None", "Linker", "Consonant", "Extend"]
BIDI = ("L R AL EN ES ET AN CS NSM BN B S WS ON LRE LRO RLE RLO PDF LRI RLI "
        "FSI PDI").split()
BIDI_LONG = {"Left_To_Right": "L", "Right_To_Left": "R", "Arabic_Letter": "AL",
             "European_Terminator": "ET", "Boundary_Neutral": "BN"}


def lines(folder, name):
    path = os.path.join(folder, *name.split("/"))
    with open(path, encoding="utf-8") as f:
        return f.read().split("\n")


def span(field):
    a, _, b = field.strip().partition("..")
    a = int(a, 16)
    b = int(b, 16) if b else a
    if not 0 <= a <= b < N:
        raise SystemExit("mkucd: bad range " + field)
    return range(a, b + 1)


def records(folder, name):
    """(range, [fields]) for each data line."""
    text = lines(folder, name)
    if name.endswith(".txt") and not name.startswith("UnicodeData"):
        if VERSION not in "\n".join(text[:12]):
            raise SystemExit("mkucd: %s is not version %s" % (name, VERSION))
    for line in text:
        line = line.split("#")[0].strip()
        if line:
            fields = [x.strip() for x in line.split(";")]
            yield span(fields[0]), fields[1:]


def prop(folder, name, default, names=None):
    """A value per code point: @missing lines first, then the data."""
    out = [default] * N
    for line in lines(folder, name):
        m = re.match(r"# @missing: ([0-9A-F]+\.\.[0-9A-F]+); (\w+)$", line.strip())
        if m and names is not None:
            v = names.get(m.group(2), m.group(2))
            for c in span(m.group(1)):
                out[c] = v
    for r, f in records(folder, name):
        for c in r:
            out[c] = f[0]
    return out


def properties(folder):
    lb = prop(folder, "LineBreak.txt", "XX")
    ea = prop(folder, "EastAsianWidth.txt", "N")
    gc = prop(folder, "extracted/DerivedGeneralCategory.txt", "Cn")
    gcb = prop(folder, "auxiliary/GraphemeBreakProperty.txt", "Other")
    bidi = prop(folder, "extracted/DerivedBidiClass.txt", "L", BIDI_LONG)

    incb = ["None"] * N
    for r, f in records(folder, "DerivedCoreProperties.txt"):
        if f[0] == "InCB":
            for c in r:
                incb[c] = f[1]
    pict = bytearray(N)
    for r, f in records(folder, "emoji/emoji-data.txt"):
        if f[0] == "Extended_Pictographic":
            for c in r:
                pict[c] = 1
    mirrored = bytearray(N)
    first = None
    for line in lines(folder, "UnicodeData.txt"):
        if not line:
            continue
        f = line.split(";")
        c = int(f[0], 16)
        if f[1].endswith("First>"):
            first = c
            continue
        if f[9] == "Y":
            for x in range(first if f[1].endswith("Last>") else c, c + 1):
                mirrored[x] = 1

    lb_index = {n: i for i, n in enumerate(LB)}
    out = [0] * N
    for c in range(N):
        cls = lb[c]
        # Rule LB1, the default resolution.
        if cls in ("AI", "SG", "XX"):
            cls = "AL"
        elif cls == "SA":
            cls = "CM" if gc[c] in ("Mn", "Mc") else "AL"
        elif cls == "CJ":
            cls = "NS"
        # Grapheme clusters may be read from any boundary only because no
        # boundary can fall before an InCB=Extend character, which would cut
        # it off from its Linker. (Some Linkers are not Extend; that is fine.)
        if incb[c] == "Extend" and gcb[c] not in ("Extend", "ZWJ"):
            raise SystemExit("mkucd: U+%04X: InCB Extend but not Extend" % c)
        p = lb_index[cls]
        p |= GCB.index(gcb[c]) << 6
        p |= INCB.index(incb[c]) << 10
        p |= BIDI.index(bidi[c]) << 12
        if ea[c] in ("F", "W", "H"):
            p |= 1 << 17
        if cls == "QU" and gc[c] == "Pi":
            p |= 1 << 18
        if cls == "QU" and gc[c] == "Pf":
            p |= 1 << 19
        if pict[c] and gc[c] == "Cn":
            p |= 1 << 20
        if pict[c]:
            p |= 1 << 21
        if mirrored[c]:
            p |= 1 << 22
        out[c] = p
    return out


def two_stage(values):
    """Values as records, and the block size that makes the smallest tables."""
    recs = sorted(set(values))
    number = {v: i for i, v in enumerate(recs)}
    index = [number[v] for v in values]
    rsize = 1 if len(recs) <= 256 else 2
    best = None
    for shift in range(4, 10):
        size = 1 << shift
        seen, blocks, stage1 = {}, [], []
        for at in range(0, N, size):
            block = tuple(index[at:at + size])
            if block not in seen:
                seen[block] = len(blocks)
                blocks.append(block)
            stage1.append(seen[block])
        isize = 1 if len(blocks) <= 256 else 2
        total = len(stage1) * isize + len(blocks) * size * rsize
        if best is None or total < best[0]:
            best = (total, shift, stage1, blocks, isize, rsize, recs)
    return best


def array(kind, name, items, fmt, per_line):
    out = ["static const %s %s[%d] = {" % (kind, name, len(items))]
    for i in range(0, len(items), per_line):
        out.append("    " + " ".join(fmt % x for x in items[i:i + per_line]))
    out.append("};")
    return out


def generate(folder):
    with open(os.path.join(folder, "license.txt"), encoding="utf-8") as f:
        licence = f.read().replace("\r", "").rstrip("\n")
    if "*/" in licence or "UNICODE LICENSE" not in licence:
        raise SystemExit("mkucd: license.txt is not what was expected")
    values = properties(folder)
    total, shift, stage1, blocks, isize, rsize, recs = two_stage(values)

    mirrors = sorted((r.start, int(f[0], 16)) for r, f in records(folder, "BidiMirroring.txt"))
    brackets = sorted((r.start, int(f[0], 16), {"o": 1, "c": 2}[f[1]])
                      for r, f in records(folder, "BidiBrackets.txt"))
    sizes = {
        "stage1": len(stage1) * isize,
        "stage2": len(blocks) * (1 << shift) * rsize,
        "records": len(recs) * 4,
        "mirrors": len(mirrors) * 8,
        "brackets": len(brackets) * 12,
    }
    types = {1: "uint8_t", 2: "uint16_t"}
    out = ["/* Made by tools/mkucd.py from the Unicode Character Database " + VERSION + ".",
           " * Do not edit. The tables come from Unicode's data files, under this",
           " * licence:",
           " *"]
    out += [(" * " + line).rstrip() for line in licence.split("\n")]
    out += [" */", '#include "ucd.h"', "",
            "/* %d records, %d blocks of %d code points; table bytes: %s. */" %
            (len(recs), len(blocks), 1 << shift,
             ", ".join("%s %d" % kv for kv in sizes.items())),
            "#define SHIFT %d" % shift, ""]
    out += array(types[isize], "stage1", stage1, "%d,", 16)
    out += array(types[rsize], "stage2", [x for b in blocks for x in b], "%d,", 24)
    out += array("uint32_t", "records", recs, "0x%06x,", 8)
    out += array("uint32_t", "mirrors", [x for m in mirrors for x in m], "0x%04x,", 10)
    out += array("uint32_t", "brackets", [x for b in brackets for x in b], "0x%04x,", 9)
    out.append(r"""
uint32_t txt_ucd_props(uint32_t cp) {
    if (cp > 0x10FFFF)
        cp = 0xFFFD;
    uint32_t block = stage1[cp >> SHIFT];
    return records[stage2[(block << SHIFT) | (cp & ((1u << SHIFT) - 1))]];
}

/* Binary search of a table of `step` entries per row, sorted by the first. */
static const uint32_t *find(const uint32_t *table, size_t rows, size_t step, uint32_t cp) {
    size_t low = 0, high = rows;
    while (low < high) {
        size_t mid = low + (high - low) / 2;
        const uint32_t *row = table + mid * step;
        if (row[0] == cp)
            return row;
        if (row[0] < cp)
            low = mid + 1;
        else
            high = mid;
    }
    return NULL;
}

uint32_t txt_mirror(uint32_t cp) {
    const uint32_t *row = find(mirrors, sizeof mirrors / sizeof *mirrors / 2, 2, cp);
    return row ? row[1] : cp;
}

uint32_t txt_bracket(uint32_t cp, enum txt_bracket_type *type) {
    const uint32_t *row = find(brackets, sizeof brackets / sizeof *brackets / 3, 3, cp);
    *type = row ? (enum txt_bracket_type)row[2] : TXT_BRACKET_NONE;
    return row ? row[1] : cp;
}""")
    return "\n".join(out) + "\n", licence + "\n", sizes, len(recs), len(blocks), shift


def main(argv):
    if len(argv) not in (2, 3):
        raise SystemExit("usage: mkucd.py <ucd-folder> [<output-folder>]")
    here = os.path.dirname(os.path.abspath(__file__))
    out = argv[2] if len(argv) == 3 else os.path.join(here, os.pardir, "user", "lib", "text")
    table, licence, sizes, nrecs, nblocks, shift = generate(argv[1])
    for name, text in (("ucd_tables.c", table), ("UNICODE-LICENSE.txt", licence)):
        with open(os.path.join(out, name), "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    print("mkucd: %d records, %d blocks of %d; bytes: %s; total %d" %
          (nrecs, nblocks, 1 << shift, ", ".join("%s %d" % kv for kv in sizes.items()),
           sum(sizes.values())))


if __name__ == "__main__":
    main(sys.argv)
