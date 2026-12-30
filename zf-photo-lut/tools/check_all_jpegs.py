#!/usr/bin/env python3
"""Compare all 7 dumped JPEGs (main + NEF preview + 1620 + 640 + 160) between stock and LUT run."""
from __future__ import annotations

import json
import sys
from pathlib import Path
from PIL import Image


def center_bar_rgb(jpg: Path) -> list[tuple[int, int, int]]:
    im = Image.open(jpg).convert("RGB")
    w, h = im.size
    y = h // 3
    return [im.getpixel((int((i + 0.5) * w / 8), y)) for i in range(8)]


def main() -> int:
    base_dir = Path(sys.argv[1])
    run_dir = Path(sys.argv[2])
    base = json.loads((base_dir / "summary.json").read_text())
    run = json.loads((run_dir / "summary.json").read_text())
    for bj, rj in zip(base["dumps"]["jpegs"], run["dumps"]["jpegs"]):
        bp = Path(bj["path"])
        rp = Path(rj["path"])
        sb = center_bar_rgb(bp)
        rb = center_bar_rgb(rp)
        # Check red bar (index 5) and blue bar (index 6) and green bar (index 3)
        print(
            f"{rp.name:24s} ({rj['w']}x{rj['h']} cap={rj['capacity']:8d}): "
            f"bytes {bj['size']}->{rj['size']} | "
            f"G:{sb[3]}->{rb[3]} R:{sb[5]}->{rb[5]} B:{sb[6]}->{rb[6]}"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
