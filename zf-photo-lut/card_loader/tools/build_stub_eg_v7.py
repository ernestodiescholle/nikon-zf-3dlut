#!/usr/bin/env python3
"""Compile & seal the V7.0 Dual-Hardware MIPU EG Card-Loader Stub (ABI v2, Nikon Zf C3.01).

Patches ONLY verified EG sites inside NOR units 22..1229 (ZERO Bootloader/SNOR_USER/NAND touch):
  - RX stub cave at 0x401f0000 (<= 16 KiB out of 64 KiB free zero cave)
  - Existing 151, JPEG, StrLookup (+8 style clamps), RawMCU hooks
  - 9 EXPEED 7 MIPU_LV & MIPU Still FE/BE BL hooks (NOR units 229 & 230 ONLY!)
  - Leaves all 4 legacy LV DISP_SET_PLANE sites (NOR units 44 & 45) 100% FACTORY STOCK!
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
import zlib
from pathlib import Path

CL_ROOT = Path(__file__).resolve().parent.parent
BUILD = CL_ROOT / "build"
PREP = CL_ROOT.parent.parent / "gate1_gate2_prep"

EG_SIZE = 79_144_343
STOCK_EG_SHA256 = "0b53631396314e17e5b5a46a6758a35ae521c1e8bddc2fb59b61bcf72e4889f8"
V642_EG_PATH = PREP / "eg-zfmods-030102-route-b-v642.bin"

CODE_BASE = 0x40160000
DATA_DELTA = 0x9FE091000
EG_BASE = 0x00160000
UNIT = 0x10000

CAVE_VA = 0x401F0000
STUB_CODE_MAX = 0x4000  # 16 KiB hard ceiling out of 64 KiB zero cave
STATE_VA = 0xA02816400
STR_CHAIN_OFFSET = 0x138

HOOK_151_VA = 0x40CA39BC
ORIG_151_TARGET = 0x40C0DE2C
HOOK_JPEG_VA = 0x40C9CD64
ORIG_JPEG_TARGET = 0x40C0D300
STR_LOOKUP_VA = 0x40338EE8
STR_ORIG_WORD = 0xD29ED509
INPUT_RAW_VA = 0x40D2A7DC
INPUT_ORIG_WORD = 0xA9BF7BF3

STR_STYLE_CLAMPS = (
    (0x40338F6C, 0xB940010B, 0x528176CB),
    (0x40339034, 0xB9400108, 0x528176C8),
    (0x40339070, 0xB940010A, 0x528176CA),
    (0x40339134, 0xB940010A, 0x528176CA),
    (0x40339228, 0xB9400108, 0x528176C8),
    (0x40339280, 0xB9400108, 0x528176C8),
    (0x40339324, 0xB940010A, 0x528176CA),
    (0x403393E8, 0xB940010A, 0x528176CA),
)

# 9 disassembly-verified Nikon Zf C3.01 EXPEED 7 MIPU BL hook sites (NOR units 229 & 230)
MIPU_HOOK_SITES = (
    (0, "pc_lv_stage0",       0x40E574AC, 0x4101D2B0),
    (1, "pc_still_fe_stage0", 0x40E596A0, 0x4101E000),
    (2, "pc_still_be_stage0", 0x40E6C20C, 0x4101E000),
    (3, "mipu_lv_s1",         0x40E578D4, 0x4101D73C),
    (4, "mipu_lv_s2",         0x40E57A14, 0x4101D980),
    (5, "mipu_still_fe_s1",   0x40E5981C, 0x4101E670),
    (6, "mipu_still_fe_s2",   0x40E599BC, 0x4101E924),
    (7, "mipu_still_be_s1",   0x40E6C474, 0x4101E670),
    (8, "mipu_still_be_s2",   0x40E6C62C, 0x4101E924),
)

ALLOWED_UNITS = {31, 51, 201, 202, 210, 229, 230, 1166, 1229}


def resolve_xpack_bin() -> Path:
    candidates: list[Path] = []
    env_dir = os.environ.get("ZF_AARCH64_GCC_BIN")
    if env_dir:
        candidates.append(Path(env_dir))
    candidates.append(CL_ROOT.parent.parent / "toolchain" / "xpack-aarch64-none-elf-gcc-15.2.1-1.1" / "bin")
    which_gcc = shutil.which("aarch64-none-elf-gcc")
    if which_gcc:
        candidates.append(Path(which_gcc).resolve().parent)
    for c in candidates:
        if (c / "aarch64-none-elf-gcc.exe").is_file() or (c / "aarch64-none-elf-gcc").is_file():
            return c
    raise FileNotFoundError("Could not locate aarch64-none-elf-gcc")


def va_to_off(va: int) -> int:
    return va - CODE_BASE if va < 0xA0000000 else va - DATA_DELTA


def encode_branch(pc: int, target: int, link: bool) -> bytes:
    delta = target - pc
    assert delta % 4 == 0 and -(1 << 27) <= delta < (1 << 27), f"Branch out of range: {hex(pc)} -> {hex(target)}"
    op = 0x94000000 if link else 0x14000000
    return struct.pack("<I", op | ((delta >> 2) & 0x03FFFFFF))


def decode_b_target(pc: int, word: int) -> int | None:
    if (word & 0xFC000000) != 0x14000000:
        return None
    imm26 = word & 0x03FFFFFF
    if imm26 & (1 << 25):
        imm26 -= 1 << 26
    return pc + (imm26 << 2)


def run_tool(cmd: list[str], cwd: Path) -> str:
    res = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"Command failed ({res.returncode}): {' '.join(cmd)}\n{res.stdout}\n{res.stderr}")
    return res.stdout


def compile_stub() -> dict:
    xpack_bin = resolve_xpack_bin()
    gcc = str(xpack_bin / "aarch64-none-elf-gcc.exe")
    ld = str(xpack_bin / "aarch64-none-elf-ld.exe")
    objcopy = str(xpack_bin / "aarch64-none-elf-objcopy.exe")
    objdump = str(xpack_bin / "aarch64-none-elf-objdump.exe")
    nm = str(xpack_bin / "aarch64-none-elf-nm.exe")

    BUILD.mkdir(parents=True, exist_ok=True)
    cflags = [
        "-std=c11", "-O2", "-ffreestanding", "-fno-builtin", "-fno-strict-aliasing",
        "-mno-outline-atomics", "-mgeneral-regs-only", "-ffixed-x18",
        "-march=armv8-a", "-Wall", "-Wextra", "-Werror",
        "-I", "include",
    ]
    run_tool([gcc, "-march=armv8-a", "-c", "stub/zf_stub_veneer.S", "-o", "build/zf_stub_v7_veneer.o"], cwd=CL_ROOT)
    run_tool([gcc, *cflags, "-c", "stub/zf_stub.c", "-o", "build/zf_stub_v7.o"], cwd=CL_ROOT)
    run_tool(
        [ld, "-nostdlib", "-T", "stub/zf_stub.ld", "-o", "build/zf_stub_v7.elf",
         "build/zf_stub_v7_veneer.o", "build/zf_stub_v7.o"],
        cwd=CL_ROOT,
    )

    nm_out = run_tool([nm, "-n", "build/zf_stub_v7.elf"], cwd=CL_ROOT)
    syms, undef = {}, []
    for line in nm_out.splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[0] == "U":
            undef.append(parts[1])
        elif len(parts) >= 3:
            syms[parts[2]] = int(parts[0], 16)
    if undef:
        raise RuntimeError(f"Undefined symbols in V7 stub: {undef}")

    dis = run_tool([objdump, "-d", "build/zf_stub_v7.elf"], cwd=CL_ROOT)
    (BUILD / "zf_stub_v7.disasm.txt").write_text(dis, encoding="utf-8")
    for line in dis.splitlines():
        if re.search(r"\b(fadd|fsub|fmul|fdiv|fmov|fcvt|scvtf|ucvtf|ldr\s+[qdsv]\d+|str\s+[qdsv]\d+)\b", line):
            raise RuntimeError(f"Unexpected FP/SIMD instruction in V7 stub: {line}")

    run_tool([objcopy, "-O", "binary", "-j", ".text", "build/zf_stub_v7.elf", "build/zf_stub_v7_cave.bin"], cwd=CL_ROOT)
    payload = (BUILD / "zf_stub_v7_cave.bin").read_bytes()
    if len(payload) == 0 or len(payload) > STUB_CODE_MAX:
        raise RuntimeError(f"V7 stub payload size {len(payload)} exceeds {STUB_CODE_MAX}")

    info = {
        "stub_bytes": len(payload),
        "stub_sha256": hashlib.sha256(payload).hexdigest(),
        "veneer_151_va": hex(syms["zf_stub_veneer_151"]),
        "veneer_jpeg_va": hex(syms["zf_stub_veneer_jpeg"]),
        "veneer_str_va": hex(syms["zf_stub_veneer_str"]),
        "veneer_mcu_va": hex(syms["zf_stub_veneer_mcu"]),
        "mipu_veneers": {str(i): hex(syms[f"zf_stub_mipu_{i}"]) for i in range(9)},
        "state_va": hex(STATE_VA),
        "abi_version": 2,
        "fp_simd_count": 0,
        "undefined_symbols": 0,
    }
    (BUILD / "stub_v7_info.json").write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
    return info


def crc32_u32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def compute_unit_diff(base: bytes, new: bytes) -> dict:
    # Align EG inside 128 MiB NOR layout (EG starts at 0x00160000 = unit 22)
    def slice_unit(buf: bytes, u: int) -> bytes:
        s = u * UNIT - EG_BASE
        e = s + UNIT
        chunk = buf[max(s, 0) : min(e, len(buf))]
        return chunk

    diff_units = []
    for u in range(22, 1230):
        a = slice_unit(base, u)
        b = slice_unit(new, u)
        if a != b:
            diff_units.append({
                "unit": u,
                "nor_off": hex(u * UNIT),
                "base_crc32": f"0x{crc32_u32(a):08x}",
                "new_crc32": f"0x{crc32_u32(b):08x}",
            })
    return {
        "full_eg_base_crc32": f"0x{crc32_u32(base):08x}",
        "full_eg_new_crc32": f"0x{crc32_u32(new):08x}",
        "diff_unit_numbers": [d["unit"] for d in diff_units],
        "units": diff_units,
    }


def seal_stub_eg_v7(stock_eg: Path, out_eg: Path, flags: int, info: dict, edition: str = "zf-mods") -> dict:
    base = stock_eg.read_bytes()
    assert len(base) == EG_SIZE, f"Unexpected EG size {len(base)}"
    assert binascii.crc_hqx(base, 0) == 0, "Input EG CRC-16/XMODEM check failed!"
    base_sha = hashlib.sha256(base).hexdigest()
    if edition == "zf-mods":
        assert base_sha != STOCK_EG_SHA256, "Refusing to seal stock EG with --edition zf-mods"
    else:
        assert base_sha == STOCK_EG_SHA256, f"Stock EG SHA-256 mismatch: {base_sha}"

    payload = (BUILD / "zf_stub_v7_cave.bin").read_bytes()
    out = bytearray(base)
    patches = []

    cave_off = va_to_off(CAVE_VA)
    assert all(b == 0 for b in base[cave_off : cave_off + len(payload)]), "RX cave 0x401f0000 not zero!"
    out[cave_off : cave_off + len(payload)] = payload
    patches.append({"name": "rx_stub_v7_cave", "va": hex(CAVE_VA), "bytes": len(payload)})

    state_off = va_to_off(STATE_VA)
    assert all(b == 0 for b in base[state_off : state_off + 0x200]), "RW stub state cave not zero!"

    v151 = int(info["veneer_151_va"], 16)
    vjpeg = int(info["veneer_jpeg_va"], 16)
    vstr = int(info["veneer_str_va"], 16)
    vmcu = int(info["veneer_mcu_va"], 16)

    for name, site, orig_t, new_t in [
        ("stub_hook_151", HOOK_151_VA, ORIG_151_TARGET, v151),
        ("stub_hook_jpeg", HOOK_JPEG_VA, ORIG_JPEG_TARGET, vjpeg),
    ]:
        off = va_to_off(site)
        exp = encode_branch(site, orig_t, link=True)
        assert base[off : off + 4] == exp, f"Mismatch at {name} {hex(site)}"
        out[off : off + 4] = encode_branch(site, new_t, link=True)
        patches.append({"name": name, "va": hex(site)})

    for idx, name, site, orig_t in MIPU_HOOK_SITES:
        off = va_to_off(site)
        exp = encode_branch(site, orig_t, link=True)
        got = base[off : off + 4]
        assert got == exp, f"Mismatch at MIPU slot {idx} {name} {hex(site)}: got {got.hex()} exp {exp.hex()}"
        new_t = int(info["mipu_veneers"][str(idx)], 16)
        out[off : off + 4] = encode_branch(site, new_t, link=True)
        patches.append({"name": f"mipu_{idx}_{name}", "va": hex(site), "target": hex(orig_t), "veneer": hex(new_t)})

    soff = va_to_off(STR_LOOKUP_VA)
    orig_str_word = struct.unpack_from("<I", base, soff)[0]
    str_chain_va = 0
    if edition == "stock":
        assert orig_str_word == STR_ORIG_WORD
    else:
        target = decode_b_target(STR_LOOKUP_VA, orig_str_word)
        assert target is not None and CODE_BASE <= target < 0x448D7000
        str_chain_va = target
    out[soff : soff + 4] = encode_branch(STR_LOOKUP_VA, vstr, link=False)
    patches.append({"name": "stub_hook_str", "va": hex(STR_LOOKUP_VA), "str_chain_va": hex(str_chain_va)})

    for cva, old_w, new_w in STR_STYLE_CLAMPS:
        coff = va_to_off(cva)
        cur_w = struct.unpack_from("<I", base, coff)[0]
        assert cur_w in ((old_w,) if edition == "stock" else (old_w, new_w))
        out[coff : coff + 4] = struct.pack("<I", new_w)
    patches.append({"name": "str_style_clamps", "count": len(STR_STYLE_CLAMPS)})

    ioff = va_to_off(INPUT_RAW_VA)
    assert base[ioff : ioff + 4] == struct.pack("<I", INPUT_ORIG_WORD)
    out[ioff : ioff + 4] = encode_branch(INPUT_RAW_VA, vmcu, link=False)
    patches.append({"name": "stub_hook_raw_mcu", "va": hex(INPUT_RAW_VA)})

    foff = va_to_off(STATE_VA + 8)
    assert base[foff : foff + 4] == b"\x00" * 4
    out[foff : foff + 4] = struct.pack("<I", flags)
    patches.append({"name": "stub_flags", "va": hex(STATE_VA + 8), "value": hex(flags)})

    choff = va_to_off(STATE_VA + STR_CHAIN_OFFSET)
    assert base[choff : choff + 8] == b"\x00" * 8
    out[choff : choff + 8] = struct.pack("<Q", str_chain_va)
    patches.append({"name": "str_chain_va", "va": hex(STATE_VA + STR_CHAIN_OFFSET), "value": hex(str_chain_va)})

    new_crc = binascii.crc_hqx(bytes(out[:-2]), 0)
    out[-2:] = new_crc.to_bytes(2, "big")
    assert binascii.crc_hqx(bytes(out), 0) == 0

    diff_vs_zfm = compute_unit_diff(base, bytes(out))
    touched = set(diff_vs_zfm["diff_unit_numbers"])
    assert touched.issubset(ALLOWED_UNITS), f"Unexpected NOR units modified: {sorted(touched - ALLOWED_UNITS)}"

    diff_vs_v642 = None
    if V642_EG_PATH.is_file():
        v642 = V642_EG_PATH.read_bytes()
        diff_vs_v642 = compute_unit_diff(v642, bytes(out))

    out_eg.parent.mkdir(parents=True, exist_ok=True)
    out_eg.write_bytes(out)

    manifest = {
        "scope": f"Route B V7.0 Dual-Hardware MIPU EG stub ({edition}, ABI v2, offline build)",
        "edition": edition,
        "base_eg_sha256": base_sha,
        "stock_eg_sha256": STOCK_EG_SHA256,
        "stub_eg_sha256": hashlib.sha256(out).hexdigest(),
        "full_eg_crc32": diff_vs_zfm["full_eg_new_crc32"],
        "str_chain_va": hex(str_chain_va),
        "flags": hex(flags),
        "diff_units_vs_zfm": diff_vs_zfm["diff_unit_numbers"],
        "diff_units_vs_v642": diff_vs_v642["diff_unit_numbers"] if diff_vs_v642 else None,
        "stub_info": info,
        "patches": patches,
    }
    out_eg.with_suffix(".manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    diff_report = {"vs_zfm": diff_vs_zfm, "vs_v642": diff_vs_v642}
    (out_eg.parent / "eg_030102_v700_nor_unit_diff.json").write_text(json.dumps(diff_report, indent=2) + "\n", encoding="utf-8")
    return manifest


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--stock-eg", type=Path, required=True)
    ap.add_argument("--out-eg", type=Path, required=True)
    ap.add_argument("--flags", type=lambda s: int(s, 0), default=0xC)
    ap.add_argument("--edition", choices=("stock", "zf-mods"), default="zf-mods")
    args = ap.parse_args()

    info = compile_stub()
    print("V7 STUB COMPILED:", json.dumps(info, indent=2))
    manifest = seal_stub_eg_v7(args.stock_eg, args.out_eg, args.flags, info, edition=args.edition)
    print("V7 STUB EG SEALED:", json.dumps(manifest, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
