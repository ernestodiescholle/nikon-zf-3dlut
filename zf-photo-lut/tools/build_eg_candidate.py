#!/usr/bin/env python3
"""Compile Zf C3.01 3D LUT + LiveView + Native Menu runtime (AArch64 freestanding)
and produce a strictly EG-only sealed candidate image for ZF-QEMU verification.
"""
from __future__ import annotations

import argparse
import binascii
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "src"
BUILD = ROOT / "build"

STOCK_EG_SIZE = 79144343
STOCK_EG_SHA256 = "0b53631396314e17e5b5a46a6758a35ae521c1e8bddc2fb59b61bcf72e4889f8"
CODE_BASE = 0x40160000
DATA_DELTA = 0x9FE091000

CAVE_VA = 0x401F0000
CAVE_CODE_MAX = 0xA000         # 40 KiB for compiled code+rodata (0x401f0000..0x401fa000)
SPLICED_ROWS_VA = 0x401FA000   # 50 x 44B = 2,200B (0x401fa000..0x401fa898)
SPLICED_EVGS_VA = 0x401FA900   # 50 x 8B  = 400B   (0x401fa900..0x401faa90)
STATE_VA = 0xA02816400
PICKER_PT_RW_VA = STATE_VA + 0x14E0  # Dynamic picker ZfMenuPt inside RW ZfLutState

# Still capture hooks
HOOK_151_VA = 0x40CA39BC
ORIG_151_TARGET = 0x40C0DE2C
HOOK_JPEG_VA = 0x40C9CD64
ORIG_JPEG_TARGET = 0x40C0D300

# LiveView NV12 direct-video display plane setters (Unit 0 & Unit 1, Y & C)
LV_HOOK_SITES = (0x402CAA80, 0x402CAAAC, 0x402D99C0, 0x402D99EC)
ORIG_LV_TARGET = 0x402B37E0

# Native Zf Menu + Shortcut/Dial hooks (enabled when flags & 0x8)
STR_LOOKUP_VA = 0x40338EE8
STR_ORIG_WORD = 0xD29ED509       # movz x9, #0xf6a8
INPUT_ENQ_VA = 0x40D2A7DC
INPUT_ORIG_WORD = 0xA9BF7BF3     # stp x19, x30, [sp, #-16]!
# Clamp all 8 stock string-style helpers to stock table count 0x0bb6 so custom IDs >= 0x6000
# fall back cleanly to default glyph style (entry 0) instead of reading out of bounds.
STR_STYLE_CLAMPS = (
    (0x40338F6C, 0xB940010B, 0x528176CB),  # ldr w11, [x8] -> mov w11, #0xbb6
    (0x40339034, 0xB9400108, 0x528176C8),  # ldr w8,  [x8] -> mov w8,  #0xbb6
    (0x40339070, 0xB940010A, 0x528176CA),  # ldr w10, [x8] -> mov w10, #0xbb6
    (0x40339134, 0xB940010A, 0x528176CA),
    (0x40339228, 0xB9400108, 0x528176C8),
    (0x40339280, 0xB9400108, 0x528176C8),
    (0x40339324, 0xB940010A, 0x528176CA),
    (0x403393E8, 0xB940010A, 0x528176CA),
)
PHOTO_PT_FIELD_VA = 0xA028CFB20  # {u64 rows, u64 evgs, u16 count} in Photo Shooting Menu PT
STOCK_PHOTO_ROWS_VA = 0x43BB0658
STOCK_PHOTO_EVGS_VA = 0x43BB0EC8
STOCK_PHOTO_COUNT = 49
PHOTO_VTBL4_VA = 0xA028EA338
STOCK_PHOTO_VTBL4 = 0x405E6528
PICKER_PID = 0x061C
PICKER_REG_VA = 0xA0291DED8      # Free 96B page registry slot for pid=0x061c
STOCK_PAGE_PARENT_VA = 0xA028F94B8




def va_to_off(va: int) -> int:
    return va - CODE_BASE if va < 0xA0000000 else va - DATA_DELTA


def encode_branch(pc: int, target: int, link: bool) -> bytes:
    delta = target - pc
    assert delta % 4 == 0 and -(1 << 27) <= delta < (1 << 27), f"Branch out of range: {hex(pc)} -> {hex(target)}"
    op = 0x94000000 if link else 0x14000000
    return struct.pack("<I", op | ((delta >> 2) & 0x03FFFFFF))


def find_toolchain() -> tuple[Path, str]:
    ext = ".exe" if sys.platform == "win32" else ""
    candidates: list[Path] = []
    env_dir = os.environ.get("ZF_AARCH64_GCC_BIN")
    if env_dir:
        candidates.append(Path(env_dir))
    candidates.append(ROOT.parent / "toolchain" / "xpack-aarch64-none-elf-gcc-15.2.1-1.1" / "bin")
    which_gcc = shutil.which("aarch64-none-elf-gcc")
    if which_gcc:
        candidates.append(Path(which_gcc).resolve().parent)
    for c in candidates:
        if (c / "aarch64-none-elf-gcc.exe").is_file():
            return c, ".exe"
        if (c / "aarch64-none-elf-gcc").is_file():
            return c, ""
    raise FileNotFoundError(
        f"Could not locate aarch64-none-elf-gcc{ext}. Set ZF_AARCH64_GCC_BIN, place xPack GCC under toolchain/, or add it to PATH."
    )


def run_tool(cmd: list[str], cwd: Path | None = None) -> str:
    res = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"Command failed ({res.returncode}): {' '.join(cmd)}\nSTDOUT:\n{res.stdout}\nSTDERR:\n{res.stderr}")
    return res.stdout


def compile_payload() -> dict:
    tc, ext = find_toolchain()
    gcc = str(tc / f"aarch64-none-elf-gcc{ext}")
    ld = str(tc / f"aarch64-none-elf-ld{ext}")
    objcopy = str(tc / f"aarch64-none-elf-objcopy{ext}")
    objdump = str(tc / f"aarch64-none-elf-objdump{ext}")
    nm = str(tc / f"aarch64-none-elf-nm{ext}")

    BUILD.mkdir(parents=True, exist_ok=True)
    cflags = [
        "-std=c11", "-O2", "-ffreestanding", "-fno-builtin", "-fno-strict-aliasing",
        "-mno-outline-atomics", "-mgeneral-regs-only", "-ffixed-x18",
        "-march=armv8-a", "-Wall", "-Wextra", "-Werror",
        "-I", "src",
    ]

    objs = []
    for cfile in ("z8_lut_host.c", "z8_lut_control.c", "zf_lut_hook.c", "zf_lut_menu.c"):
        obj = f"build/{cfile[:-2]}.o"
        run_tool([gcc, *cflags, "-c", f"src/{cfile}", "-o", obj], cwd=ROOT)
        objs.append(obj)

    veneer_obj = "build/zf_lut_veneer.o"
    run_tool([gcc, "-march=armv8-a", "-c", "src/zf_lut_veneer.S", "-o", veneer_obj], cwd=ROOT)
    objs.insert(0, veneer_obj)

    elf = "build/zf_lut_hook.elf"
    run_tool([ld, "-nostdlib", "-T", "src/zf_lut.ld", "-o", elf, *objs], cwd=ROOT)

    nm_out = run_tool([nm, "-n", elf], cwd=ROOT)
    syms = {}
    undef = []
    for line in nm_out.splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[0] == "U":
            undef.append(parts[1])
        elif len(parts) >= 3:
            syms[parts[2]] = int(parts[0], 16)
    if undef:
        raise RuntimeError(f"Undefined symbols in linked ELF: {undef}")

    dis = run_tool([objdump, "-d", elf], cwd=ROOT)
    (BUILD / "zf_lut_hook.disasm.txt").write_text(dis, encoding="utf-8")
    fp_hits = []
    for line in dis.splitlines():
        if re.search(r"\b(fadd|fsub|fmul|fdiv|fmov|fcvt|scvtf|ucvtf|ldr\s+[qdsv]\d+|str\s+[qdsv]\d+|ldp\s+[qdsv]\d+|stp\s+[qdsv]\d+)\b", line):
            fp_hits.append(line.strip())
    if fp_hits:
        raise RuntimeError("Unexpected FP/SIMD instructions found:\n" + "\n".join(fp_hits[:10]))

    raw_bin = "build/zf_lut_cave.bin"
    run_tool([objcopy, "-O", "binary", "-j", ".text", elf, raw_bin], cwd=ROOT)
    payload = (BUILD / "zf_lut_cave.bin").read_bytes()
    if len(payload) == 0 or len(payload) > CAVE_CODE_MAX:
        raise RuntimeError(f"Invalid payload size {len(payload)} (max {CAVE_CODE_MAX})")

    info = {
        "payload_bytes": len(payload),
        "payload_sha256": hashlib.sha256(payload).hexdigest(),
        "veneer_151_va": hex(syms["zf_lut_veneer_151"]),
        "veneer_jpeg_va": hex(syms["zf_lut_veneer_jpeg"]),
        "veneer_str_va": hex(syms["zf_lut_veneer_str"]),
        "veneer_input_va": hex(syms["zf_lut_veneer_input"]),
        "lv_hook_va": hex(syms["zf_lut_on_lv_set_plane"]),
        "scan_cards_va": hex(syms["zf_lut_scan_cards"]),
        "select_slot_va": hex(syms["zf_lut_select_slot"]),
        "photo_refresh_va": hex(syms["zf_lut_photo_menu_refresh"]),
        "photo_row0_va": hex(syms["zf_lut_photo_row0"]),
        "photo_evg0_va": hex(syms["zf_lut_photo_evg0"]),
        "picker_pt_va": hex(PICKER_PT_RW_VA),
        "picker_vtbl_va": hex(syms["zf_lut_picker_vtbl"]),
        "state_va": hex(STATE_VA),
        "fp_simd_count": 0,
        "undefined_symbols": 0,
    }
    (BUILD / "build_info.json").write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
    return info


def build_candidate(stock_eg: Path, out_eg: Path, flags: int, info: dict) -> dict:
    stock = stock_eg.read_bytes()
    if len(stock) != STOCK_EG_SIZE:
        raise ValueError(f"Unexpected stock EG size {len(stock)}")
    stock_sha = hashlib.sha256(stock).hexdigest()
    if stock_sha != STOCK_EG_SHA256:
        raise ValueError(f"Stock EG SHA-256 mismatch: {stock_sha}")

    payload = (BUILD / "zf_lut_cave.bin").read_bytes()
    v151 = int(info["veneer_151_va"], 16)
    vjpeg = int(info["veneer_jpeg_va"], 16)
    vlv = int(info["lv_hook_va"], 16)

    out = bytearray(stock)
    patches = []

    # 1. RX code+rodata cave
    cave_off = va_to_off(CAVE_VA)
    if any(b != 0 for b in stock[cave_off : cave_off + len(payload)]):
        raise ValueError("RX code cave is not all-zero in stock EG!")
    out[cave_off : cave_off + len(payload)] = payload
    patches.append({"name": "rx_code_cave", "va": hex(CAVE_VA), "file_off": hex(cave_off), "bytes": len(payload)})

    # 2. Still + LiveView BL hooks
    for pname, site, orig_t, new_t in [
        ("hook_engine151_start", HOOK_151_VA, ORIG_151_TARGET, v151),
        ("hook_jpeg_encode_cfg", HOOK_JPEG_VA, ORIG_JPEG_TARGET, vjpeg),
        *((f"hook_lv_disp_{hex(s)}", s, ORIG_LV_TARGET, vlv) for s in LV_HOOK_SITES),
    ]:
        off = va_to_off(site)
        exp = encode_branch(site, orig_t, link=True)
        if stock[off : off + 4] != exp:
            raise ValueError(f"Stock mismatch at {hex(site)}: got {stock[off:off+4].hex()}, exp {exp.hex()}")
        nb = encode_branch(site, new_t, link=True)
        out[off : off + 4] = nb
        patches.append({"name": pname, "va": hex(site), "file_off": hex(off), "old": exp.hex(), "new": nb.hex()})

    # 3. Native Nikon Zf Menu UI + Shortcut/Dial hooks (when flags & 0x8)
    if flags & 0x8:
        vstr = int(info["veneer_str_va"], 16)
        vinp = int(info["veneer_input_va"], 16)
        vref = int(info["photo_refresh_va"], 16)
        row0_va = int(info["photo_row0_va"], 16)
        evg0_va = int(info["photo_evg0_va"], 16)
        picker_pt_va = int(info["picker_pt_va"], 16)
        picker_vtbl_va = int(info["picker_vtbl_va"], 16)

        # 3a. String lookup hook at 0x40338ee8 + 8 style table bounds clamps (0x0bb6)
        soff = va_to_off(STR_LOOKUP_VA)
        exp_str = struct.pack("<I", STR_ORIG_WORD)
        if stock[soff : soff + 4] != exp_str:
            raise ValueError(f"Stock mismatch at {hex(STR_LOOKUP_VA)}: {stock[soff:soff+4].hex()}")
        nb_str = encode_branch(STR_LOOKUP_VA, vstr, link=False)
        out[soff : soff + 4] = nb_str
        patches.append({"name": "hook_str_lookup", "va": hex(STR_LOOKUP_VA), "old": exp_str.hex(), "new": nb_str.hex()})

        for cva, old_w, new_w in STR_STYLE_CLAMPS:
            coff = va_to_off(cva)
            exp_c = struct.pack("<I", old_w)
            if stock[coff : coff + 4] != exp_c:
                raise ValueError(f"Stock mismatch at {hex(cva)}: {stock[coff:coff+4].hex()}")
            out[coff : coff + 4] = struct.pack("<I", new_w)
        patches.append({"name": "str_style_bounds_clamps", "count": len(STR_STYLE_CLAMPS), "limit": "0xbb6"})

        # 3b. Splice 50-row Photo Shooting Menu table into reserved zero cave 0x401fa000/0x401fa900
        row0_bytes = payload[row0_va - CAVE_VA : row0_va - CAVE_VA + 44]
        assert len(row0_bytes) == 44
        stock_rows_off = va_to_off(STOCK_PHOTO_ROWS_VA)
        stock_evgs_off = va_to_off(STOCK_PHOTO_EVGS_VA)
        spliced_rows = row0_bytes + stock[stock_rows_off : stock_rows_off + STOCK_PHOTO_COUNT * 44]
        spliced_evgs = struct.pack("<Q", evg0_va) + stock[stock_evgs_off : stock_evgs_off + STOCK_PHOTO_COUNT * 8]

        sr_off = va_to_off(SPLICED_ROWS_VA)
        se_off = va_to_off(SPLICED_EVGS_VA)
        if any(b != 0 for b in stock[sr_off : sr_off + len(spliced_rows)]):
            raise ValueError("Spliced rows cave not all-zero in stock EG!")
        if any(b != 0 for b in stock[se_off : se_off + len(spliced_evgs)]):
            raise ValueError("Spliced evgs cave not all-zero in stock EG!")
        out[sr_off : sr_off + len(spliced_rows)] = spliced_rows
        out[se_off : se_off + len(spliced_evgs)] = spliced_evgs
        patches.append({"name": "spliced_photo_rows", "va": hex(SPLICED_ROWS_VA), "bytes": len(spliced_rows)})
        patches.append({"name": "spliced_photo_evgs", "va": hex(SPLICED_EVGS_VA), "bytes": len(spliced_evgs)})

        # 3c. Point Photo_Shooting_PT (0xa028cfb20) to 50-row table
        pt_off = va_to_off(PHOTO_PT_FIELD_VA)
        exp_pt = struct.pack("<QQH", STOCK_PHOTO_ROWS_VA, STOCK_PHOTO_EVGS_VA, STOCK_PHOTO_COUNT)
        if stock[pt_off : pt_off + 18] != exp_pt:
            raise ValueError("Stock Photo_Shooting_PT mismatch!")
        new_pt = struct.pack("<QQH", SPLICED_ROWS_VA, SPLICED_EVGS_VA, STOCK_PHOTO_COUNT + 1)
        out[pt_off : pt_off + 18] = new_pt
        patches.append({"name": "photo_shooting_pt_50rows", "va": hex(PHOTO_PT_FIELD_VA), "count": STOCK_PHOTO_COUNT + 1})

        # 3d. Hook Photo Shooting Menu vtbl[4] (0xa028ea338) for right-side summary badge
        vt_off = va_to_off(PHOTO_VTBL4_VA)
        exp_vt = struct.pack("<Q", STOCK_PHOTO_VTBL4)
        if stock[vt_off : vt_off + 8] != exp_vt:
            raise ValueError("Stock Photo_Shooting vtbl[4] mismatch!")
        out[vt_off : vt_off + 8] = struct.pack("<Q", vref)
        patches.append({"name": "photo_shooting_vtbl4", "va": hex(PHOTO_VTBL4_VA), "old": hex(STOCK_PHOTO_VTBL4), "new": hex(vref)})

        # 3e. Register native 3D LUT Picker page (pid=0x061c) in free 96B slot 0xa0291ded8
        reg_off = va_to_off(PICKER_REG_VA)
        if any(b != 0 for b in stock[reg_off : reg_off + 96]):
            raise ValueError("Picker registry slot 0xa0291ded8 not all-zero in stock EG!")
        reg_entry = struct.pack(
            "<12Q",
            (PICKER_PID << 16) | 2,
            STOCK_PAGE_PARENT_VA,
            0, 0, 0,
            picker_vtbl_va,
            0, 0, 0, 0,
            picker_pt_va,
            0,
        )
        out[reg_off : reg_off + 96] = reg_entry
        patches.append({"name": "picker_page_registry_0x061c", "va": hex(PICKER_REG_VA), "pt": hex(picker_pt_va), "vtbl": hex(picker_vtbl_va)})

        # 3f. Hardware button/dial input hook at 0x403ee574 (LiveView-only LUT shortcut & Fn+Dial)
        ioff = va_to_off(INPUT_ENQ_VA)
        exp_inp = struct.pack("<I", INPUT_ORIG_WORD)
        if stock[ioff : ioff + 4] != exp_inp:
            raise ValueError(f"Stock mismatch at {hex(INPUT_ENQ_VA)}: {stock[ioff:ioff+4].hex()}")
        nb_inp = encode_branch(INPUT_ENQ_VA, vinp, link=False)
        out[ioff : ioff + 4] = nb_inp
        patches.append({"name": "hook_input_enqueue", "va": hex(INPUT_ENQ_VA), "old": exp_inp.hex(), "new": nb_inp.hex()})

    # 4. Initial flags at RW state+0x08
    flags_off = va_to_off(STATE_VA + 8)
    if stock[flags_off : flags_off + 4] != b"\x00\x00\x00\x00":
        raise ValueError("RW state flags slot is not zero in stock EG!")
    if flags != 0:
        out[flags_off : flags_off + 4] = struct.pack("<I", flags)
        patches.append({"name": "rw_state_flags", "va": hex(STATE_VA + 8), "file_off": hex(flags_off), "value": hex(flags)})

    # 5. Re-seal CRC-16/XMODEM BE
    new_crc = binascii.crc_hqx(bytes(out[:-2]), 0)
    out[-2:] = new_crc.to_bytes(2, "big")
    assert binascii.crc_hqx(bytes(out), 0) == 0, "CRC-16 residue non-zero!"
    patches.append({"name": "eg_crc16_xmodem_be", "file_off": hex(len(out) - 2), "old": stock[-2:].hex(), "new": out[-2:].hex()})

    out_eg.parent.mkdir(parents=True, exist_ok=True)
    out_eg.write_bytes(out)
    manifest = {
        "scope": "ZF-QEMU simulation candidate ONLY (EG-only, not for real-camera flashing)",
        "stock_eg_sha256": stock_sha,
        "candidate_eg": str(out_eg),
        "candidate_sha256": hashlib.sha256(out).hexdigest(),
        "flags": hex(flags),
        "build_info": info,
        "patches": patches,
    }
    out_eg.with_suffix(".manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return manifest


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--stock-eg", type=Path)
    ap.add_argument("--out-eg", type=Path)
    ap.add_argument("--flags", type=lambda s: int(s, 0), default=0)
    ap.add_argument("--compile-only", action="store_true")
    ap.add_argument("--skip-compile", action="store_true")
    args = ap.parse_args()

    if args.skip_compile:
        info = json.loads((BUILD / "build_info.json").read_text(encoding="utf-8"))
    else:
        info = compile_payload()
        print("COMPILED:", json.dumps(info, indent=2))
    if args.compile_only:
        return 0
    if not args.stock_eg or not args.out_eg:
        raise SystemExit("--stock-eg and --out-eg are required unless --compile-only")
    manifest = build_candidate(args.stock_eg, args.out_eg, args.flags, info)
    print("BUILT:", json.dumps(manifest, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
