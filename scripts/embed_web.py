#!/usr/bin/env python3
"""Embed the self-contained dashboard in the firmware as reproducible gzip."""
import base64
import gzip
from pathlib import Path

root = Path(__file__).resolve().parents[1]
html = (root / "web/index.html").read_bytes()
for name, license_name in (("space", "SpaceGrotesk"), ("plex", "IBMPlexMono")):
    path = f"fonts/{name}.woff2"
    data = base64.b64encode((root / "web" / path).read_bytes())
    html = html.replace(path.encode(), b"data:font/woff2;base64," + data)
    license_text = (root / "firmware" / f"{license_name}-OFL.txt").read_bytes()
    html += b"\n<!--\n" + license_text + b"\n-->\n"
page = gzip.compress(html, compresslevel=9, mtime=0)
rows = [
    "  " + ", ".join(f"0x{byte:02x}" for byte in page[offset:offset + 16])
    for offset in range(0, len(page), 16)
]
header = "#pragma once\n#include <Arduino.h>\n\nconstexpr uint8_t webPage[] PROGMEM = {\n"
(root / "firmware/MimoPocket/WebPage.h").write_text(header + ",\n".join(rows) + "\n};\n")
