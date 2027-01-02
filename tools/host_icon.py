#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2027 Markus Sunela
"""Write a host window's icon (docs/APPS.md, Running on a desktop host) into
a .cpp: the SVG rendered by Inkscape at 128 and 256 px, as PNG bytes in
arrays (the repository keeps source text only), returned by FUNCTION, which
HEADER declares. Only the image chunks are kept. The .cpp's licence and
copyright lines are the SVG's own.

    python3 tools/host_icon.py SVG OUT.cpp FUNCTION HEADER
    python3 tools/host_icon.py docs/images/host-icon.svg src/runtime/host_icon.cpp host_default_icons runtime/app.h
"""
from pathlib import Path
import os
import re
import struct
import subprocess
import sys
import tempfile
import zlib

SIZES = (128, 256)
SIGNATURE = b"\x89PNG\r\n\x1a\n"
KEEP = {b"IHDR", b"PLTE", b"tRNS", b"IDAT", b"IEND"}


def render(svg, size):
    with tempfile.TemporaryDirectory() as temp:
        png = Path(temp) / "icon.png"
        subprocess.run(["inkscape", "--export-type=png", f"--export-filename={png}", "-w", str(size), "-h", str(size), svg],
                       check=True, capture_output=True)
        data = png.read_bytes()
    at, out = len(SIGNATURE), [SIGNATURE]
    while at < len(data):
        length, kind = struct.unpack(">I4s", data[at:at + 8])
        if kind in KEEP:
            body = data[at + 8:at + 8 + length]
            out.append(struct.pack(">I4s", length, kind) + body + struct.pack(">I", zlib.crc32(kind + body)))
        at += 12 + length
    return b"".join(out)


def array(name, png):
    rows = [" ".join(f"0x{b:02x}," for b in png[n:n + 16]) for n in range(0, len(png), 16)]
    return f"const unsigned char {name}[] = {{\n" + "\n".join("    " + r for r in rows) + "\n};\n"


def main():
    if len(sys.argv) != 5:
        raise SystemExit(__doc__)
    svg, out, function, header = sys.argv[1:]
    lines = [re.search(rf"<!-- ({key} .*?) -->", Path(svg).read_text()) for key in ("SPDX-License-Identifier:", "Copyright")]
    if not all(lines):
        raise SystemExit(f"{svg}: no SPDX-License-Identifier or Copyright comment")
    text = ("".join(f"// {line[1]}\n" for line in lines) +
            f"// Written by sample-base's tools/host_icon.py from {os.path.relpath(svg)}: change the SVG and run it again.\n"
            "#ifdef HOST_BUILD\n"
            f'#include "{header}"\n\n'
            "namespace {\n")
    for size in SIZES:
        text += array(f"png{size}", render(svg, size))
    text += ("} // namespace\n\n"
             f"std::vector<std::string_view> {function}() {{\n"
             "    const auto bytes = [](const unsigned char* png, size_t size) { return std::string_view(reinterpret_cast<const char*>(png), size); };\n"
             "    return {" + ", ".join(f"bytes(png{s}, sizeof png{s})" for s in SIZES) + "};\n"
             "}\n"
             "#endif // HOST_BUILD\n")
    Path(out).write_text(text)


if __name__ == "__main__":
    main()
