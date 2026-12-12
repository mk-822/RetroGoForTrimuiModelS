"""Convert Little Limit's k8x12 Unicode BDF into MODEL S glyph records."""
import argparse
import struct
import zipfile
from pathlib import Path


def convert(bdf):
    glyphs = {}
    for entry in bdf.split("STARTCHAR ")[1:]:
        metrics, bitmap = entry.split("\nBITMAP\n", 1)
        fields = dict(line.split(" ", 1) for line in metrics.splitlines()[1:])
        codepoint = int(fields["ENCODING"])
        advance = int(fields["DWIDTH"].split()[0])
        width, height, left, bottom = map(int, fields["BBX"].split())
        top = 10 - bottom - height
        rows = bytearray(12)
        for y, line in enumerate(bitmap.splitlines()[:height]):
            bits = int(line, 16)
            if 0 <= y + top < 12:
                for x in range(width):
                    if 0 <= left + x < 8 and bits & (0x80 >> x):
                        rows[y + top] |= 0x80 >> (left + x)
        if codepoint >= 0 and advance in (4, 8):
            glyphs[codepoint] = (advance, rows)
    return b"".join(struct.pack("<I12s", cp | (advance << 24), rows)
                    for cp, (advance, rows) in sorted(glyphs.items()))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    with zipfile.ZipFile(args.archive) as archive:
        bdf = archive.read("k8x12.bdf").decode("ascii").replace("\r\n", "\n")
    args.output.write_bytes(convert(bdf))
