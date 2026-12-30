#!/usr/bin/env python3
"""Verify a ZF-QEMU LUT run against stock baseline and exact P1 host C reference."""
from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
import sys
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
REF_BIN = Path("/tmp/zf-lut-sim/ref_grade_nv16")


def ensure_ref_bin():
    if not REF_BIN.exists():
        REF_BIN.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(
            [
                "gcc", "-std=c11", "-O2", "-Wall", "-Wextra",
                "-I", str(ROOT / "src"),
                str(ROOT / "tools/ref_grade_nv16.c"),
                str(ROOT / "src/z8_lut_host.c"),
                "-o", str(REF_BIN),
            ],
            check=True,
        )


def sha256(p: Path) -> str:
    h = hashlib.sha256()
    with p.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def bar_rgb(im: Image.Image) -> list[tuple[int, int, int]]:
    w, h = im.size
    y = h // 3
    bars = []
    for i in range(8):
        x = int((i + 0.5) * w / 8)
        bars.append(im.getpixel((x, y)))
    return bars


def make_comparison_png(stock_jpg: Path, lut_jpg: Path, out_png: Path, title: str):
    im_s = Image.open(stock_jpg).convert("RGB").resize((600, 400), Image.Resampling.LANCZOS)
    im_l = Image.open(lut_jpg).convert("RGB").resize((600, 400), Image.Resampling.LANCZOS)
    canvas = Image.new("RGB", (1220, 440), (24, 24, 24))
    canvas.paste(im_s, (10, 35))
    canvas.paste(im_l, (610, 35))
    draw = ImageDraw.Draw(canvas)
    draw.text((15, 10), "Stock Zf C3.01 Baseline (6048x4032 JPEG)", fill=(240, 240, 240))
    draw.text((615, 10), f"Zf In-Camera 3D LUT: {title}", fill=(255, 220, 120))
    out_png.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out_png, format="PNG")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--baseline-dir", type=Path, default=Path("/tmp/zf-lut-sim/p2_stock_trace"))
    ap.add_argument("--run-dir", type=Path, required=True)
    ap.add_argument("--lut", type=Path, required=True)
    ap.add_argument("--label", required=True)
    ap.add_argument("--out-png", type=Path)
    args = ap.parse_args()

    ensure_ref_bin()
    ref_y = args.run_dir / "ref_6048_y.bin"
    ref_uv = args.run_dir / "ref_6048_uv.bin"
    out = subprocess.check_output(
        [
            str(REF_BIN), str(args.lut),
            str(args.baseline_dir / "nv16_6048_y_full.bin"),
            str(args.baseline_dir / "nv16_6048_uv_full.bin"),
            str(ref_y), str(ref_uv), "6048", "4032", "6080",
        ],
        text=True,
    )
    print(out.strip())

    # Byte-for-byte comparison of active 6048x4032 pixels AND full 6080x4032 buffers
    got_y = (args.run_dir / "nv16_6048_y_full.bin").read_bytes()
    got_uv = (args.run_dir / "nv16_6048_uv_full.bin").read_bytes()
    exp_y = ref_y.read_bytes()
    exp_uv = ref_uv.read_bytes()

    y_exact = (got_y == exp_y)
    uv_exact = (got_uv == exp_uv)
    y_mism = 0 if y_exact else sum(a != b for a, b in zip(got_y, exp_y))
    uv_mism = 0 if uv_exact else sum(a != b for a, b in zip(got_uv, exp_uv))

    # RAW Bayer untouched check
    base_raw_sha = sha256(args.baseline_dir / "raw_bayer.bin")
    got_raw_sha = sha256(args.run_dir / "raw_bayer.bin")
    raw_untouched = (base_raw_sha == got_raw_sha)

    # Color bar RGB delta on decoded 6048x4032 JPEG
    stock_jpg = args.baseline_dir / "jpeg_0_6048x4032.jpg"
    lut_jpg = args.run_dir / "jpeg_0_6048x4032.jpg"
    s_bars = bar_rgb(Image.open(stock_jpg).convert("RGB"))
    l_bars = bar_rgb(Image.open(lut_jpg).convert("RGB"))

    if args.out_png:
        make_comparison_png(stock_jpg, lut_jpg, args.out_png, args.label)

    report = {
        "label": args.label,
        "nv16_y_exact_match": y_exact,
        "nv16_y_mismatches": y_mism,
        "nv16_uv_exact_match": uv_exact,
        "nv16_uv_mismatches": uv_mism,
        "total_pixels_checked": 6048 * 4032,
        "raw_bayer_untouched": raw_untouched,
        "raw_bayer_sha256": got_raw_sha,
        "jpeg_stock_sha256": sha256(stock_jpg),
        "jpeg_lut_sha256": sha256(lut_jpg),
        "jpeg_stock_bytes": stock_jpg.stat().st_size,
        "jpeg_lut_bytes": lut_jpg.stat().st_size,
        "color_bars": [
            {"bar": i, "stock_rgb": list(s), "lut_rgb": list(l)}
            for i, (s, l) in enumerate(zip(s_bars, l_bars))
        ],
    }
    print(json.dumps(report, indent=2))
    (args.run_dir / "verify_report.json").write_text(json.dumps(report, indent=2) + "\n")
    return 0 if (y_mism == 0 and uv_mism == 0 and raw_untouched) else 1


if __name__ == "__main__":
    raise SystemExit(main())
