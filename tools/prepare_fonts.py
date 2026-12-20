# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
"""Convert the bundled MiSans Latin web fonts (WOFF2) into a DirectWrite-friendly family.

DirectWrite cannot read WOFF2, and Xiaomi's web subsets ship as three separate families
("MiSans Latin", "MiSans Latin Medium", ...) with non-standard weight classes, because CSS
references each file by name. A native UI needs one family with real weights, so this tool
re-wraps the subsets losslessly (glyf/cmap/metrics untouched) and normalises only the name
table and OS/2 weight class.

    python tools/prepare_fonts.py

Requires fonttools + brotli (pip install fonttools brotli). Output:
resources/fonts/MiSans-Regular.ttf, MiSans-Medium.ttf, MiSans-Semibold.ttf
"""

import os
import sys

from fontTools.ttLib import TTFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "resources", "fonts", "src")
DST = os.path.join(ROOT, "resources", "fonts")

FAMILY = "MiSans Latin"
# source suffix -> output file suffix. The subsets are shipped unmodified apart from the
# WOFF2 container (DirectWrite cannot read WOFF2). The MiSans licence forbids adaptation,
# so the name table and weight classes are left exactly as published.
WEIGHTS = [
    ("Regular", "Regular", 330),
    ("Medium", "Medium", 380),
    ("Semibold", "Semibold", 520),
]


def main():
    os.makedirs(DST, exist_ok=True)
    for source_suffix, subfamily, weight in WEIGHTS:
        source = os.path.join(SRC, f"MiSansLatin-{source_suffix}.woff2")
        target = os.path.join(DST, f"MiSansLatin-{source_suffix}.ttf")
        if not os.path.exists(source):
            print(f"missing {source}", file=sys.stderr)
            return 1
        font = TTFont(source)
        font.flavor = None  # strip the WOFF2 container, keep every table untouched
        font.save(target)
        check = TTFont(target)
        print(f"{os.path.basename(target)}: {os.path.getsize(target)} bytes  "
              f"family={check['name'].getDebugName(1)!r} "
              f"style={check['name'].getDebugName(2)!r} "
              f"weight={check['OS/2'].usWeightClass}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
