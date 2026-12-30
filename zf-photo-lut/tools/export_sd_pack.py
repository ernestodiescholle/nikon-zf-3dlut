#!/usr/bin/env python3
"""One-click SD / microSD Card Pack Exporter for Nikon Zf (C3.01) Route B V6.3.

Reads an isolated virtual SD card image (`read_only=True`) and exports a ready-to-unzip
`ZF_SD_LUT_PACK.zip` containing:
  - `LUT/ZFLUT.BIN`          (card-loaded V6.3 PIE plugin, 53,484 B)
  - `LUT/*.cube|*.z8c`       (up to 32 validated LUTs; optional ASCII/glyph auto-fix)
  - `LUT/ZFLUT.CFG`          (optional preset: `gate2_readonly`, `normal_autosave`, or `none`)
  - `LUT/MANIFEST.json`      (SHA-256, IEEE CRC-32, metadata & simulation disclaimer)
  - `LUT/README_SD_CARD.txt` (concise Chinese quick-reference)

Strictly simulation-verified — never modifies the source SD image or real hardware.
"""
from __future__ import annotations

import argparse
import binascii
from datetime import datetime, timezone
import hashlib
import io
import json
from pathlib import Path
import re
import sys
import zipfile

PROJ_TOOLS = Path(__file__).resolve().parent
PROJ_ROOT = PROJ_TOOLS.parent
if str(PROJ_TOOLS) not in sys.path:
    sys.path.insert(0, str(PROJ_TOOLS))

from cube_convert import convert_cube_bytes
from cube_preflight import (
    make_safe_ascii_filename,
    preflight_cube_bytes,
    rewrite_cube_title,
)
from fat32_helper import Fat32Image
from pack_cube import pack_cube_bytes_to_z8c

DEFAULT_PLUGIN_BIN = PROJ_ROOT / "card_loader" / "build" / "ZFLUT.BIN"
MAX_SLOTS = 32
VALID_CFG_PRESETS = ("gate2_readonly", "normal_autosave", "none")
VALID_PACK_FORMATS = ("cube", "z8c")


def _sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _crc32_hex(data: bytes) -> str:
    return f"0x{binascii.crc32(data) & 0xFFFFFFFF:08x}"


def _dedupe_ascii_name(name: str, used_lower: set[str]) -> str:
    candidate = name
    low = candidate.lower()
    if low not in used_lower:
        used_lower.add(low)
        return candidate

    p = Path(name)
    stem, ext = p.stem, p.suffix
    idx = 2
    while True:
        suffix = f"_{idx}"
        trimmed = stem[: max(1, 20 - len(suffix))].rstrip("_-") or "LUT"
        candidate = f"{trimmed}{suffix}{ext}"
        if candidate.lower() not in used_lower:
            used_lower.add(candidate.lower())
            return candidate
        idx += 1


def _parse_cfg_kv(cfg_text: str) -> dict[str, str]:
    kv: dict[str, str] = {}
    for line in cfg_text.splitlines():
        s = line.strip()
        if not s or s.startswith("#") or s.startswith("[") or "=" not in s:
            continue
        k, v = s.split("=", 1)
        kv[k.strip().upper()] = v.strip()
    return kv


def _build_cfg_bytes(
    base_cfg_text: str,
    preset: str,
    path_remap: dict[str, str],
    label_remap: dict[str, str],
) -> bytes | None:
    if preset == "none":
        return None
    kv = _parse_cfg_kv(base_cfg_text) if base_cfg_text else {}

    raw_path = kv.get("PATH", "")
    new_path = "OFF"
    label = ""
    if raw_path and raw_path.strip().upper() != "OFF":
        norm_base = Path(raw_path.replace("\\", "/")).name.lower()
        if norm_base in path_remap:
            mapped_name = path_remap[norm_base]
            new_path = f"A:\\LUT\\{mapped_name}"
            label = label_remap.get(norm_base) or label_remap.get(mapped_name.lower(), "")
        else:
            new_path = raw_path
            label = kv.get("LABEL", "").strip()

    strength = kv.get("STRENGTH", "100")
    try:
        strength_i = max(0, min(100, int(strength)))
    except ValueError:
        strength_i = 100

    shortcut = kv.get("SHORTCUT", "1")
    if shortcut not in ("0", "1", "2", "3"):
        shortcut = "1"

    lv_mode = kv.get("LV_MODE", "0")
    if lv_mode not in ("0", "1", "2"):
        lv_mode = "0"

    readonly = "1" if preset == "gate2_readonly" else "0"

    # First line MUST be ZFLUTCFG=1 (required magic for firmware load_config_on_boot_locked)
    lines = [
        "ZFLUTCFG=1",
        f"PATH={new_path}",
    ]
    if new_path != "OFF" and label:
        clean_label = label.replace("\r", " ").replace("\n", " ").strip()[:28]
        if clean_label:
            lines.append(f"LABEL={clean_label}")
    lines.extend([
        f"STRENGTH={strength_i}",
        f"SHORTCUT={shortcut}",
        f"LV_MODE={lv_mode}",
        f"READONLY={readonly}",
    ])
    return ("\n".join(lines) + "\n").encode("utf-8")


def _build_readme_txt(preset: str, lut_count: int, plugin_sha256: str, pack_format: str = "cube") -> bytes:
    cfg_note = {
        "gate2_readonly": "已包含 LUT/ZFLUT.CFG（ZFLUTCFG=1, READONLY=1 只读保护，适合初期验证/防误写卡）",
        "normal_autosave": "已包含 LUT/ZFLUT.CFG（ZFLUTCFG=1, READONLY=0 自动保存，参数更改后防抖合并写回）",
        "none": "未包含 LUT/ZFLUT.CFG（首次开机默认保持原图 OFF，无自动写入）",
    }[preset]
    fmt_note = (
        "已预编译为 .z8c 极速二进制（217,260 B/个，IEEE CRC-32 校验 + UTF-8 中文标题，切槽更快）"
        if pack_format == "z8c"
        else "保留 .cube 文本格式（已自动修复非 ASCII 文件名与缺字/模板标题）"
    )
    text = f"""Nikon Zf (C3.01) Route B V6.3 — SD / microSD 卡包快速说明
================================================================
重要声明：
本压缩包仅在隔离 ZF-QEMU 模拟器中完成回归验证，尚未在真机完成实测。
真机使用风险请先阅读项目文档 docs/REAL_HARDWARE_RISK_AND_ROADMAP.md
与 docs/USER_GUIDE_AND_TROUBLESHOOTING.md。

1. 拷贝方式
   - 将本压缩包解压后，把 `LUT` 文件夹直接复制到 SD 卡 (A:\\) 或 microSD 卡 (B:\\) 根目录。
   - 正确路径示例：`A:\\LUT\\ZFLUT.BIN`、`A:\\LUT\\*.{pack_format}`、`A:\\LUT\\ZFLUT.CFG`。
   - 当前包内共含 {lut_count} 个通过预检的 LUT 文件（上限 {MAX_SLOTS} 个）。
   - 打包格式：{fmt_note}。

2. 插件校验信息
   - 文件：`LUT/ZFLUT.BIN`
   - SHA-256：{plugin_sha256}
   - 仅更换 `ZFLUT.BIN` 即可完成卡端热升级，无需重刷底包。

3. 配置文件预设
   - {cfg_note}
   - 如需临时禁用自动写卡，可在机身 `3D LUT -> 自动保存配置` 切换为 `只读`，或手动写入 `READONLY=1`。

4. 应急逃生与回退
   - 开机时按住机身 `DELETE`（垃圾桶）键不放，可跳过加载 `ZFLUT.BIN`（load_rc=-99），直接进入原厂 49 行菜单。
   - 拔卡或删除 `LUT/ZFLUT.BIN` 后重新开机，同样 100% 恢复原厂行为。

5. 诊断日志导出
   - 机身 `照片拍摄菜单 -> 3D LUT -> 导出状态日志`，将按需生成 `LUT/ZFLUT.LOG`（44 项字段）。
"""
    return text.encode("utf-8")


def build_sd_pack_zip_bytes(
    sd_raw_path: Path | str,
    plugin_bin_path: Path | str | None = None,
    cfg_preset: str = "gate2_readonly",
    auto_fix: bool = True,
    pack_format: str = "cube",
    eg_path: Path | None = None,
) -> tuple[bytes, dict]:
    """Read `sd_raw_path` strictly read-only and build an in-memory DEFLATE ZIP pack."""
    if cfg_preset not in VALID_CFG_PRESETS:
        raise ValueError(f"不支持的 cfg_preset: {cfg_preset}（可选: {', '.join(VALID_CFG_PRESETS)}）")
    if pack_format not in VALID_PACK_FORMATS:
        raise ValueError(f"不支持的 pack_format: {pack_format}（可选: {', '.join(VALID_PACK_FORMATS)}）")

    sd_path = Path(sd_raw_path)
    if not sd_path.is_file():
        raise FileNotFoundError(f"虚拟 SD 卡镜像不存在: {sd_path}")

    pbin_path = Path(plugin_bin_path) if plugin_bin_path is not None else DEFAULT_PLUGIN_BIN

    plugin_bytes: bytes | None = None
    plugin_source = ""
    if pbin_path.is_file():
        plugin_bytes = pbin_path.read_bytes()
        plugin_source = str(pbin_path)

    base_cfg_text = ""
    base_cfg_source = ""
    raw_luts: list[tuple[str, str, str, bytes]] = []

    with Fat32Image(sd_path, read_only=True) as fat:
        if plugin_bytes is None:
            for cand in ("LUT/ZFLUT.BIN", "ZFLUT.BIN"):
                data = fat.read_file(cand)
                if data:
                    plugin_bytes = data
                    plugin_source = f"{sd_path}:{cand}"
                    break

        for cand in ("LUT/ZFLUT.CFG", "ZFLUT.CFG"):
            raw = fat.read_file(cand)
            if raw is not None:
                base_cfg_text = raw.decode("utf-8", errors="replace")
                base_cfg_source = cand
                break

        for rel_dir in ("LUT", ""):
            for entry in fat.list_dir(rel_dir):
                if entry["is_dir"]:
                    continue
                nm = entry["name"]
                low = nm.lower()
                if not low.endswith((".cube", ".cub", ".z8c")) or nm.startswith("._"):
                    continue
                raw = fat.read_file(entry["rel_path"])
                if raw is None:
                    continue
                raw_luts.append((entry["rel_path"], nm, entry.get("short_name", ""), raw))

    if not plugin_bytes:
        raise FileNotFoundError(f"未找到 ZFLUT.BIN（已检查 {pbin_path} 与 SD 镜像）")

    # Sort deterministically by source relative path (LUT/ before root)
    raw_luts.sort(key=lambda item: (0 if "/" in item[0] else 1, item[0].lower()))

    used_names_lower: set[str] = {"zflut.bin", "zflut.cfg", "zflut.log", "manifest.json", "readme_sd_card.txt"}
    path_remap: dict[str, str] = {}
    label_remap: dict[str, str] = {}
    packed_luts: list[tuple[str, bytes, dict]] = []
    skipped: list[dict] = []

    for rel_path, orig_name, short_name, data in raw_luts:
        pf = preflight_cube_bytes(orig_name, data, eg_path=eg_path)
        can_include = pf["valid"] or (auto_fix and pf.get("convertible"))
        if not can_include:
            skipped.append({
                "source_rel_path": rel_path,
                "reason": "; ".join(it["message"] for it in pf["issues"] if it["level"] == "error") or "invalid LUT",
            })
            continue
        if len(packed_luts) >= MAX_SLOTS:
            skipped.append({
                "source_rel_path": rel_path,
                "reason": f"超过 {MAX_SLOTS} 个槽位上限",
            })
            continue

        out_data = data
        target_name = orig_name
        renamed = False
        title_rewritten = False
        downsampled = False
        compiled_z8c = False

        if auto_fix:
            if not pf["exfat_filename_safe"]:
                target_name = make_safe_ascii_filename(orig_name, f"LUT_{min(pf['grid'] or 33, 33)}")
                renamed = True
            if pf.get("needs_downsample") and pf["format"] == "cube_text":
                rec_t = pf.get("recommended_title") if (pf.get("missing_glyphs") or pf.get("boilerplate_title")) else None
                out_data, _ = convert_cube_bytes(out_data, target_grid=33, title=rec_t, output_format="cube")
                downsampled = True
                if rec_t:
                    title_rewritten = True
            elif pf["format"] == "cube_text" and (pf.get("missing_glyphs") or pf.get("boilerplate_title")) and pf.get("recommended_title"):
                out_data = rewrite_cube_title(out_data, pf["recommended_title"])
                title_rewritten = True
        else:
            target_name = Path(orig_name.replace("\\", "/")).name

        clean_lbl = (
            (pf.get("recommended_title") if (auto_fix and (pf.get("missing_glyphs") or pf.get("boilerplate_title"))) else "")
            or pf.get("raw_title")
            or pf.get("menu_preview")
            or Path(target_name).stem
        ).strip()

        if pack_format == "z8c" and pf["format"] == "cube_text":
            out_data, _zmeta = pack_cube_bytes_to_z8c(out_data, label=clean_lbl, auto_downsample=True)
            target_name = f"{Path(target_name).stem}.z8c"
            compiled_z8c = True

        final_name = _dedupe_ascii_name(target_name, used_names_lower)
        if final_name != orig_name:
            renamed = True
        path_remap[orig_name.lower()] = final_name
        if short_name:
            path_remap[short_name.lower()] = final_name

        # Re-run preflight on final packaged bytes if modified
        final_pf = preflight_cube_bytes(final_name, out_data, eg_path=eg_path) if (renamed or title_rewritten or downsampled or compiled_z8c) else pf
        final_lbl = (final_pf.get("raw_title") or final_pf.get("menu_preview") or clean_lbl or Path(final_name).stem).strip()
        label_remap[orig_name.lower()] = final_lbl
        label_remap[final_name.lower()] = final_lbl
        if short_name:
            label_remap[short_name.lower()] = final_lbl

        entry_meta = {
            "source_rel_path": rel_path,
            "pack_path": f"LUT/{final_name}",
            "filename": final_name,
            "bytes": len(out_data),
            "sha256": _sha256_hex(out_data),
            "crc32": _crc32_hex(out_data),
            "grid": final_pf["grid"],
            "format": final_pf["format"],
            "menu_preview": final_pf["menu_preview"],
            "renamed": renamed,
            "title_rewritten": title_rewritten,
            "downsampled_to_33": downsampled,
            "compiled_z8c": compiled_z8c,
            "preflight_status": final_pf["status"],
            "exfat_filename_safe": final_pf["exfat_filename_safe"],
            "missing_glyphs": final_pf["missing_glyphs"],
        }
        packed_luts.append((f"LUT/{final_name}", out_data, entry_meta))

    cfg_bytes = _build_cfg_bytes(base_cfg_text, cfg_preset, path_remap, label_remap)
    plugin_sha = _sha256_hex(plugin_bytes)
    readme_bytes = _build_readme_txt(cfg_preset, len(packed_luts), plugin_sha, pack_format=pack_format)

    manifest = {
        "package_format": "zf-card-lut-pack-v1",
        "pack_format": pack_format,
        "expected_firmware": "Nikon Zf C3.01",
        "architecture": "Route B V6.3 (permanent 5.0 KiB EG stub + card-loaded ZFLUT.BIN)",
        "simulation_disclaimer": (
            "Verified strictly in isolated ZF-QEMU simulation; NOT yet verified on real Nikon Zf hardware. "
            "See docs/REAL_HARDWARE_RISK_AND_ROADMAP.md before any real-camera evaluation."
        ),
        "created_at_utc": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "source_sd_raw": str(sd_path),
        "cfg_preset": cfg_preset,
        "cfg_included": cfg_bytes is not None,
        "cfg_source": base_cfg_source if cfg_bytes is not None else "",
        "auto_fix": bool(auto_fix),
        "max_slots": MAX_SLOTS,
        "plugin": {
            "pack_path": "LUT/ZFLUT.BIN",
            "source": plugin_source,
            "bytes": len(plugin_bytes),
            "sha256": plugin_sha,
            "crc32": _crc32_hex(plugin_bytes),
        },
        "lut_count": len(packed_luts),
        "luts": [m for _, _, m in packed_luts],
        "skipped": skipped,
    }
    if cfg_bytes is not None:
        manifest["cfg"] = {
            "pack_path": "LUT/ZFLUT.CFG",
            "bytes": len(cfg_bytes),
            "sha256": _sha256_hex(cfg_bytes),
        }

    manifest_bytes = (json.dumps(manifest, indent=2, ensure_ascii=False) + "\n").encode("utf-8")

    buf = io.BytesIO()
    with zipfile.ZipFile(buf, mode="w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        zf.writestr("LUT/ZFLUT.BIN", plugin_bytes)
        for pack_path, data, _ in packed_luts:
            zf.writestr(pack_path, data)
        if cfg_bytes is not None:
            zf.writestr("LUT/ZFLUT.CFG", cfg_bytes)
        zf.writestr("LUT/MANIFEST.json", manifest_bytes)
        zf.writestr("LUT/README_SD_CARD.txt", readme_bytes)

    return buf.getvalue(), manifest


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--sd-raw", type=Path, required=True, help="Source FAT32 virtual SD image (read-only)")
    ap.add_argument("--out", type=Path, default=Path("ZF_SD_LUT_PACK.zip"), help="Output ZIP path")
    ap.add_argument("--plugin-bin", type=Path, default=None, help="Override ZFLUT.BIN path (default: card_loader/build/ZFLUT.BIN)")
    ap.add_argument("--cfg-preset", choices=VALID_CFG_PRESETS, default="gate2_readonly", help="ZFLUT.CFG export preset")
    ap.add_argument("--format", choices=VALID_PACK_FORMATS, default="cube", dest="pack_format", help="Pack LUTs as .cube text or fast-binary .z8c")
    auto_grp = ap.add_mutually_exclusive_group()
    auto_grp.add_argument("--auto-fix", dest="auto_fix", action="store_true", default=True, help="Auto-fix non-ASCII filenames, missing ROM glyphs, boilerplate titles, & >33^3 grids (default)")
    auto_grp.add_argument("--no-auto-fix", dest="auto_fix", action="store_false", help="Keep original filenames & TITLEs")
    args = ap.parse_args()

    zip_bytes, manifest = build_sd_pack_zip_bytes(
        sd_raw_path=args.sd_raw,
        plugin_bin_path=args.plugin_bin,
        cfg_preset=args.cfg_preset,
        auto_fix=args.auto_fix,
        pack_format=args.pack_format,
    )
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(zip_bytes)

    summary = {
        "out": str(args.out),
        "zip_bytes": len(zip_bytes),
        "cfg_preset": manifest["cfg_preset"],
        "pack_format": manifest["pack_format"],
        "auto_fix": manifest["auto_fix"],
        "plugin_bytes": manifest["plugin"]["bytes"],
        "plugin_sha256": manifest["plugin"]["sha256"],
        "lut_count": manifest["lut_count"],
        "skipped_count": len(manifest["skipped"]),
    }
    print(json.dumps(summary, indent=2, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
