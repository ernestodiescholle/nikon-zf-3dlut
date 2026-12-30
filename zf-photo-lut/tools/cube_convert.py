#!/usr/bin/env python3
"""Pure-Python 3D LUT Tetrahedral Resampler & Converter for Nikon Zf (C3.01).

Supports:
  - Parsing Adobe .cube / .cub text files (grid 2..65, e.g. Photoshop 41^3, 64^3, GFX Eterna 65^3)
  - Exact 6-tetrahedra 3D LUT resampling (N^3 -> M^3, default target_grid=33)
  - Clean .cube output OR fast-binary .z8c (ZFLUT8C1 v1, 217,260 B, IEEE CRC-32, UTF-8 title)
  - Zero external dependencies (no numpy required)
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys

PROJ_TOOLS = Path(__file__).resolve().parent
if str(PROJ_TOOLS) not in sys.path:
    sys.path.insert(0, str(PROJ_TOOLS))


def _clamp01(v: float) -> float:
    return 0.0 if v < 0.0 else (1.0 if v > 1.0 else v)


def parse_cube_float(raw_bytes: bytes) -> dict:
    """Parse an Adobe .cube/.cub text payload into flat float arrays (R fastest, then G, then B)."""
    text = raw_bytes[3:].decode("utf-8", errors="replace") if raw_bytes.startswith(b"\xef\xbb\xbf") else raw_bytes.decode("utf-8", errors="replace")
    grid = 0
    title = ""
    dmin = [0.0, 0.0, 0.0]
    dmax = [1.0, 1.0, 1.0]
    r_vals: list[float] = []
    g_vals: list[float] = []
    b_vals: list[float] = []
    r_app = r_vals.append
    g_app = g_vals.append
    b_app = b_vals.append

    for raw in text.splitlines():
        line = raw.strip()
        if not line or line[0] == "#":
            continue
        if line.startswith("TITLE"):
            rest = line[5:].strip()
            if rest.startswith('"') and rest.endswith('"') and len(rest) >= 2:
                title = rest[1:-1].strip()
            else:
                title = rest.strip('"').strip()
            continue
        if line.startswith("LUT_3D_SIZE"):
            parts = line.split()
            if len(parts) >= 2 and parts[1].isdigit():
                grid = int(parts[1])
            continue
        if line.startswith("LUT_1D_SIZE"):
            raise ValueError("暂不支持 1D LUT（LUT_1D_SIZE）")
        if line.startswith("LUT_3D_INPUT_RANGE"):
            continue
        if line.startswith("DOMAIN_MIN"):
            parts = line.split()
            if len(parts) >= 4:
                dmin = [float(parts[1]), float(parts[2]), float(parts[3])]
            continue
        if line.startswith("DOMAIN_MAX"):
            parts = line.split()
            if len(parts) >= 4:
                dmax = [float(parts[1]), float(parts[2]), float(parts[3])]
            continue
        parts = line.split()
        if len(parts) == 3 and grid > 0:
            r_app(_clamp01(float(parts[0])))
            g_app(_clamp01(float(parts[1])))
            b_app(_clamp01(float(parts[2])))
        else:
            raise ValueError(f"无法解析的 .cube 行: {line!r}")

    if grid < 2 or grid > 65:
        raise ValueError(f"不支持的源网格大小: {grid}（支持 2..65）")
    expected = grid * grid * grid
    if len(r_vals) != expected:
        raise ValueError(f"RGB 数据点数不匹配：实得 {len(r_vals)}，期望 {expected} ({grid}^3)")
    for c in range(3):
        if dmax[c] <= dmin[c]:
            raise ValueError(f"无效 DOMAIN: min={dmin}, max={dmax}")
    return {
        "grid": grid,
        "title": title,
        "domain_min": tuple(dmin),
        "domain_max": tuple(dmax),
        "r_vals": r_vals,
        "g_vals": g_vals,
        "b_vals": b_vals,
    }


def _tetra_interp(
    vals: list[float],
    i000: int, i100: int, i010: int, i110: int,
    i001: int, i101: int, i011: int, i111: int,
    fr: float, fg: float, fb: float,
) -> float:
    c000 = vals[i000]
    c111 = vals[i111]
    if fr >= fg:
        if fg >= fb:
            return c000 + fr * (vals[i100] - c000) + fg * (vals[i110] - vals[i100]) + fb * (c111 - vals[i110])
        elif fr >= fb:
            return c000 + fr * (vals[i100] - c000) + fb * (vals[i101] - vals[i100]) + fg * (c111 - vals[i101])
        else:
            return c000 + fb * (vals[i001] - c000) + fr * (vals[i101] - vals[i001]) + fg * (c111 - vals[i101])
    else:
        if fb > fg:
            return c000 + fb * (vals[i001] - c000) + fg * (vals[i011] - vals[i001]) + fr * (c111 - vals[i011])
        elif fb > fr:
            return c000 + fg * (vals[i010] - c000) + fb * (vals[i011] - vals[i010]) + fr * (c111 - vals[i011])
        else:
            return c000 + fg * (vals[i010] - c000) + fr * (vals[i110] - vals[i010]) + fb * (c111 - vals[i110])


def sample_cube_tetra_rgb(
    grid: int,
    r_vals: list[float],
    g_vals: list[float],
    b_vals: list[float],
    r: float,
    g: float,
    b: float,
) -> tuple[float, float, float]:
    """Evaluate exact 6-tetrahedra interpolation for normalized (r, g, b) in [0, 1]."""
    scale = grid - 1
    max_i = grid - 2
    g2 = grid * grid

    sr = _clamp01(r) * scale
    sg = _clamp01(g) * scale
    sb = _clamp01(b) * scale
    r0 = int(sr)
    if r0 > max_i:
        r0 = max_i
    g0 = int(sg)
    if g0 > max_i:
        g0 = max_i
    b0 = int(sb)
    if b0 > max_i:
        b0 = max_i
    fr = sr - r0
    fg = sg - g0
    fb = sb - b0

    base = r0 + g0 * grid + b0 * g2
    i000 = base
    i100 = base + 1
    i010 = base + grid
    i110 = base + grid + 1
    i001 = base + g2
    i101 = base + g2 + 1
    i011 = base + g2 + grid
    i111 = base + g2 + grid + 1

    ro = _clamp01(_tetra_interp(r_vals, i000, i100, i010, i110, i001, i101, i011, i111, fr, fg, fb))
    go = _clamp01(_tetra_interp(g_vals, i000, i100, i010, i110, i001, i101, i011, i111, fr, fg, fb))
    bo = _clamp01(_tetra_interp(b_vals, i000, i100, i010, i110, i001, i101, i011, i111, fr, fg, fb))
    return ro, go, bo


def resample_cube_points(
    grid: int,
    r_vals: list[float],
    g_vals: list[float],
    b_vals: list[float],
    target_grid: int = 33,
) -> tuple[list[float], list[float], list[float]]:
    """Resample a 3D LUT (N^3) to (M^3) using exact 6-tetrahedra interpolation."""
    if grid == target_grid:
        return list(r_vals), list(g_vals), list(b_vals)
    if target_grid < 2 or target_grid > 33:
        raise ValueError(f"target_grid 必须在 2..33 之间，实得 {target_grid}")

    scale = (grid - 1) / float(target_grid - 1)
    max_i = grid - 2
    g2 = grid * grid

    # Precompute 1D index & fraction tables for speed
    idx_tab = []
    frac_tab = []
    for k in range(target_grid):
        s = k * scale
        i0 = int(s)
        if i0 > max_i:
            i0 = max_i
        idx_tab.append(i0)
        frac_tab.append(s - i0)

    out_r: list[float] = []
    out_g: list[float] = []
    out_b: list[float] = []
    ra, ga, ba = out_r.append, out_g.append, out_b.append

    for bi in range(target_grid):
        b_off = idx_tab[bi] * g2
        fb = frac_tab[bi]
        for gi in range(target_grid):
            bg_off = b_off + idx_tab[gi] * grid
            fg = frac_tab[gi]
            for ri in range(target_grid):
                base = bg_off + idx_tab[ri]
                fr = frac_tab[ri]
                i000 = base
                i100 = base + 1
                i010 = base + grid
                i110 = base + grid + 1
                i001 = base + g2
                i101 = base + g2 + 1
                i011 = base + g2 + grid
                i111 = base + g2 + grid + 1

                if fr >= fg:
                    if fg >= fb:
                        # c000 + fr*(c100-c000) + fg*(c110-c100) + fb*(c111-c110)
                        c0 = r_vals[i000]; c1 = r_vals[i100]; c2 = r_vals[i110]; c3 = r_vals[i111]
                        ra(_clamp01(c0 + fr * (c1 - c0) + fg * (c2 - c1) + fb * (c3 - c2)))
                        c0 = g_vals[i000]; c1 = g_vals[i100]; c2 = g_vals[i110]; c3 = g_vals[i111]
                        ga(_clamp01(c0 + fr * (c1 - c0) + fg * (c2 - c1) + fb * (c3 - c2)))
                        c0 = b_vals[i000]; c1 = b_vals[i100]; c2 = b_vals[i110]; c3 = b_vals[i111]
                        ba(_clamp01(c0 + fr * (c1 - c0) + fg * (c2 - c1) + fb * (c3 - c2)))
                    elif fr >= fb:
                        c0 = r_vals[i000]; c1 = r_vals[i100]; c2 = r_vals[i101]; c3 = r_vals[i111]
                        ra(_clamp01(c0 + fr * (c1 - c0) + fb * (c2 - c1) + fg * (c3 - c2)))
                        c0 = g_vals[i000]; c1 = g_vals[i100]; c2 = g_vals[i101]; c3 = g_vals[i111]
                        ga(_clamp01(c0 + fr * (c1 - c0) + fb * (c2 - c1) + fg * (c3 - c2)))
                        c0 = b_vals[i000]; c1 = b_vals[i100]; c2 = b_vals[i101]; c3 = b_vals[i111]
                        ba(_clamp01(c0 + fr * (c1 - c0) + fb * (c2 - c1) + fg * (c3 - c2)))
                    else:
                        c0 = r_vals[i000]; c1 = r_vals[i001]; c2 = r_vals[i101]; c3 = r_vals[i111]
                        ra(_clamp01(c0 + fb * (c1 - c0) + fr * (c2 - c1) + fg * (c3 - c2)))
                        c0 = g_vals[i000]; c1 = g_vals[i001]; c2 = g_vals[i101]; c3 = g_vals[i111]
                        ga(_clamp01(c0 + fb * (c1 - c0) + fr * (c2 - c1) + fg * (c3 - c2)))
                        c0 = b_vals[i000]; c1 = b_vals[i001]; c2 = b_vals[i101]; c3 = b_vals[i111]
                        ba(_clamp01(c0 + fb * (c1 - c0) + fr * (c2 - c1) + fg * (c3 - c2)))
                else:
                    if fb > fg:
                        c0 = r_vals[i000]; c1 = r_vals[i001]; c2 = r_vals[i011]; c3 = r_vals[i111]
                        ra(_clamp01(c0 + fb * (c1 - c0) + fg * (c2 - c1) + fr * (c3 - c2)))
                        c0 = g_vals[i000]; c1 = g_vals[i001]; c2 = g_vals[i011]; c3 = g_vals[i111]
                        ga(_clamp01(c0 + fb * (c1 - c0) + fg * (c2 - c1) + fr * (c3 - c2)))
                        c0 = b_vals[i000]; c1 = b_vals[i001]; c2 = b_vals[i011]; c3 = b_vals[i111]
                        ba(_clamp01(c0 + fb * (c1 - c0) + fg * (c2 - c1) + fr * (c3 - c2)))
                    elif fb > fr:
                        c0 = r_vals[i000]; c1 = r_vals[i010]; c2 = r_vals[i011]; c3 = r_vals[i111]
                        ra(_clamp01(c0 + fg * (c1 - c0) + fb * (c2 - c1) + fr * (c3 - c2)))
                        c0 = g_vals[i000]; c1 = g_vals[i010]; c2 = g_vals[i011]; c3 = g_vals[i111]
                        ga(_clamp01(c0 + fg * (c1 - c0) + fb * (c2 - c1) + fr * (c3 - c2)))
                        c0 = b_vals[i000]; c1 = b_vals[i010]; c2 = b_vals[i011]; c3 = b_vals[i111]
                        ba(_clamp01(c0 + fg * (c1 - c0) + fb * (c2 - c1) + fr * (c3 - c2)))
                    else:
                        c0 = r_vals[i000]; c1 = r_vals[i010]; c2 = r_vals[i110]; c3 = r_vals[i111]
                        ra(_clamp01(c0 + fg * (c1 - c0) + fr * (c2 - c1) + fb * (c3 - c2)))
                        c0 = g_vals[i000]; c1 = g_vals[i010]; c2 = g_vals[i110]; c3 = g_vals[i111]
                        ga(_clamp01(c0 + fg * (c1 - c0) + fr * (c2 - c1) + fb * (c3 - c2)))
                        c0 = b_vals[i000]; c1 = b_vals[i010]; c2 = b_vals[i110]; c3 = b_vals[i111]
                        ba(_clamp01(c0 + fg * (c1 - c0) + fr * (c2 - c1) + fb * (c3 - c2)))

    return out_r, out_g, out_b


def format_cube_bytes(
    grid: int,
    r_vals: list[float],
    g_vals: list[float],
    b_vals: list[float],
    title: str = "",
    domain_min: tuple[float, float, float] = (0.0, 0.0, 0.0),
    domain_max: tuple[float, float, float] = (1.0, 1.0, 1.0),
) -> bytes:
    clean_title = (title or "").replace('"', "").replace("\r", " ").replace("\n", " ").strip()[:32]
    lines = []
    if clean_title:
        lines.append(f'TITLE "{clean_title}"')
    lines.append(f"LUT_3D_SIZE {grid}")
    lines.append(f"DOMAIN_MIN {domain_min[0]:.6f} {domain_min[1]:.6f} {domain_min[2]:.6f}")
    lines.append(f"DOMAIN_MAX {domain_max[0]:.6f} {domain_max[1]:.6f} {domain_max[2]:.6f}")
    for r, g, b in zip(r_vals, g_vals, b_vals):
        lines.append(f"{r:.6f} {g:.6f} {b:.6f}")
    return ("\n".join(lines) + "\n").encode("utf-8")


def convert_cube_bytes(
    raw_bytes: bytes,
    target_grid: int = 33,
    title: str | None = None,
    output_format: str = "cube",
    force_resample: bool = False,
) -> tuple[bytes, dict]:
    """Convert/downsample a .cube payload into a Zf-ready .cube or .z8c binary."""
    if output_format not in ("cube", "z8c"):
        raise ValueError(f"不支持的 output_format: {output_format}")

    parsed = parse_cube_float(raw_bytes)
    src_grid = parsed["grid"]
    r_vals, g_vals, b_vals = parsed["r_vals"], parsed["g_vals"], parsed["b_vals"]
    final_grid = src_grid
    resampled = False

    if src_grid > target_grid or (force_resample and src_grid != target_grid):
        r_vals, g_vals, b_vals = resample_cube_points(src_grid, r_vals, g_vals, b_vals, target_grid=target_grid)
        final_grid = target_grid
        resampled = True

    final_title = (title if title is not None else parsed["title"]).strip()
    meta: dict = {
        "src_grid": src_grid,
        "dst_grid": final_grid,
        "resampled": resampled,
        "output_format": output_format,
        "title": final_title,
    }

    if output_format == "z8c":
        from pack_cube import build_z8c_from_float_arrays

        out_bytes, zmeta = build_z8c_from_float_arrays(
            final_grid,
            parsed["domain_min"],
            parsed["domain_max"],
            r_vals,
            g_vals,
            b_vals,
            label=final_title or f"LUT_{final_grid}",
        )
        meta.update(zmeta)
        return out_bytes, meta

    out_bytes = format_cube_bytes(
        final_grid,
        r_vals,
        g_vals,
        b_vals,
        title=final_title,
        domain_min=parsed["domain_min"],
        domain_max=parsed["domain_max"],
    )
    meta["total_bytes"] = len(out_bytes)
    return out_bytes, meta


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("src", type=Path, help="Input .cube/.cub file (grid 2..65)")
    ap.add_argument("--out", type=Path, required=True, help="Output .cube or .z8c path")
    ap.add_argument("--target-grid", type=int, default=33, help="Max target grid (default: 33)")
    ap.add_argument("--title", default=None, help="Override TITLE / .z8c UTF-8 label")
    ap.add_argument("--format", choices=("auto", "cube", "z8c"), default="auto")
    ap.add_argument("--force-resample", action="store_true")
    args = ap.parse_args()

    fmt = args.format
    if fmt == "auto":
        fmt = "z8c" if args.out.suffix.lower() == ".z8c" else "cube"

    raw = args.src.read_bytes()
    out_bytes, meta = convert_cube_bytes(
        raw,
        target_grid=args.target_grid,
        title=args.title if args.title is not None else args.src.stem,
        output_format=fmt,
        force_resample=args.force_resample,
    )
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(out_bytes)
    meta["src"] = str(args.src)
    meta["out"] = str(args.out)
    print(json.dumps(meta, indent=2, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
