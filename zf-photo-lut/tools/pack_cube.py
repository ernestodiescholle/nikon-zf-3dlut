#!/usr/bin/env python3
"""Pack a standard Adobe .cube 3D LUT (grid 2..33) into Zf ZFLUT8C1 binary (.z8c).

Exact integer scaling & axis coordinate formula matching YCX81/z8-extended V71.7
(z8_lut_host.c / tagged_cache_host.mjs).
"""
from __future__ import annotations

import argparse
import struct
import zlib
from pathlib import Path

Z8_GRID_MAX = 33
Z8_UNIT = 1_000_000
Z8_CUBE_SIZE = 217_196  # sizeof(Z8Cube) on AArch64 (4-byte aligned)
MAGIC = b"ZFLUT8C1"


def parse_cube(path: Path) -> tuple[int, list[int], list[int], list[int]]:
    text = path.read_text(encoding="utf-8", errors="replace").lstrip("\ufeff")
    grid = 0
    low = [0, 0, 0]
    high = [Z8_UNIT, Z8_UNIT, Z8_UNIT]
    rgb: list[int] = []
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        toks = line.split()
        key = toks[0]
        if key in ("TITLE", "LUT_3D_INPUT_RANGE", "LUT_1D_SIZE"):
            continue
        if key == "LUT_3D_SIZE":
            grid = int(toks[1])
            continue
        if key == "DOMAIN_MIN":
            low = [round(float(v) * Z8_UNIT) for v in toks[1:4]]
            continue
        if key == "DOMAIN_MAX":
            high = [round(float(v) * Z8_UNIT) for v in toks[1:4]]
            continue
        if len(toks) != 3 or grid == 0:
            raise ValueError(f"Unexpected .cube line: {line!r}")
        for c in range(3):
            v = max(0, min(Z8_UNIT, round(float(toks[c]) * Z8_UNIT)))
            rgb.append((v * 65535 + 500_000) // Z8_UNIT)
    if grid < 2 or grid > Z8_GRID_MAX or len(rgb) != grid * grid * grid * 3:
        raise ValueError(f"Invalid grid={grid} entries={len(rgb)//3}")
    for c in range(3):
        if high[c] <= low[c]:
            raise ValueError(f"Invalid domain low={low} high={high}")
    return grid, low, high, rgb


def build_z8cube_bytes(grid: int, low: list[int], high: list[int], rgb: list[int]) -> bytes:
    count = grid * grid * grid
    buf = bytearray(Z8_CUBE_SIZE)
    struct.pack_into("<III", buf, 0, grid, count, 0)
    struct.pack_into("<3i3i", buf, 12, low[0], low[1], low[2], high[0], high[1], high[2])
    # Precompute axis[3][256] matching coordinate() in z8_lut_host.c
    off = 36
    top = (grid - 1) * 256
    for c in range(3):
        span = (high[c] - low[c]) * 255
        for v in range(256):
            delta = v * Z8_UNIT - low[c] * 255
            if delta <= 0:
                coord = 0
            elif delta >= span:
                coord = top
            else:
                coord = (delta * top + span // 2) // span
            struct.pack_into("<H", buf, off, coord)
            off += 2
    assert off == 1572
    struct.pack_into(f"<{len(rgb)}H", buf, off, *rgb)
    return bytes(buf)


def _encode_z8c_label(label: str, max_bytes: int = 27) -> bytes:
    """Truncate UTF-8 label cleanly on character boundaries (fits ZfLutSlot.label[28] & name[40])."""
    clean = (label or "").replace("\r", " ").replace("\n", " ").strip()
    raw = clean.encode("utf-8", errors="ignore")
    if len(raw) > max_bytes:
        out_chars: list[str] = []
        used = 0
        for ch in clean:
            cb = ch.encode("utf-8", errors="ignore")
            if used + len(cb) > max_bytes:
                break
            out_chars.append(ch)
            used += len(cb)
        raw = "".join(out_chars).encode("utf-8")
    return raw.ljust(40, b"\x00")


def build_z8c_from_float_arrays(
    grid: int,
    domain_min: tuple[float, float, float] | list[float],
    domain_max: tuple[float, float, float] | list[float],
    r_vals: list[float],
    g_vals: list[float],
    b_vals: list[float],
    label: str = "LUT",
) -> tuple[bytes, dict]:
    low = [round(float(v) * Z8_UNIT) for v in domain_min]
    high = [round(float(v) * Z8_UNIT) for v in domain_max]
    rgb_u16: list[int] = []
    app = rgb_u16.append
    for r, g, b in zip(r_vals, g_vals, b_vals):
        for val in (r, g, b):
            v = max(0, min(Z8_UNIT, round(float(val) * Z8_UNIT)))
            app((v * 65535 + 500_000) // Z8_UNIT)
    payload = build_z8cube_bytes(grid, low, high, rgb_u16)
    crc = zlib.crc32(payload) & 0xFFFFFFFF
    name_bytes = _encode_z8c_label(label)
    header = struct.pack("<8sIIII40s", MAGIC, 1, len(payload), crc, 0, name_bytes)
    assert len(header) == 64
    return header + payload, {
        "grid": grid,
        "entries": grid ** 3,
        "total_bytes": len(header) + len(payload),
        "crc32": f"0x{crc:08x}",
        "label": name_bytes.split(b"\x00", 1)[0].decode("utf-8", errors="replace"),
    }


def pack_cube_bytes_to_z8c(
    raw_bytes: bytes,
    label: str | None = None,
    auto_downsample: bool = True,
) -> tuple[bytes, dict]:
    """Compile .cube bytes directly to ZFLUT8C1 .z8c (auto-resamples >33^3 when enabled)."""
    from cube_convert import parse_cube_float, resample_cube_points

    parsed = parse_cube_float(raw_bytes)
    src_grid = parsed["grid"]
    r_vals, g_vals, b_vals = parsed["r_vals"], parsed["g_vals"], parsed["b_vals"]
    dst_grid = src_grid
    resampled = False
    if src_grid > Z8_GRID_MAX:
        if not auto_downsample:
            raise ValueError(f"网格 {src_grid}^3 超过 33^3 上限，且未开启 auto_downsample")
        r_vals, g_vals, b_vals = resample_cube_points(src_grid, r_vals, g_vals, b_vals, target_grid=Z8_GRID_MAX)
        dst_grid = Z8_GRID_MAX
        resampled = True
    use_label = (label if label is not None else parsed["title"]).strip() or f"LUT_{dst_grid}"
    out_bytes, meta = build_z8c_from_float_arrays(
        dst_grid, parsed["domain_min"], parsed["domain_max"], r_vals, g_vals, b_vals, label=use_label
    )
    meta["src_grid"] = src_grid
    meta["dst_grid"] = dst_grid
    meta["resampled"] = resampled
    return out_bytes, meta


def pack_cube_file(src: Path, dst: Path, label: str | None = None) -> dict:
    grid, low, high, rgb = parse_cube(src)
    payload = build_z8cube_bytes(grid, low, high, rgb)
    crc = zlib.crc32(payload) & 0xFFFFFFFF
    name_bytes = _encode_z8c_label(label or src.stem)
    header = struct.pack("<8sIIII40s", MAGIC, 1, len(payload), crc, 0, name_bytes)
    assert len(header) == 64
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes(header + payload)
    return {
        "src": str(src),
        "dst": str(dst),
        "grid": grid,
        "entries": grid ** 3,
        "total_bytes": len(header) + len(payload),
        "crc32": f"0x{crc:08x}",
    }


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("src", type=Path)
    ap.add_argument("dst", type=Path)
    ap.add_argument("--label")
    args = ap.parse_args()
    info = pack_cube_file(args.src, args.dst, args.label)
    print(info)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
