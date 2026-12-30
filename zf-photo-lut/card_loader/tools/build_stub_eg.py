#!/usr/bin/env python3
"""Compile the permanent minimal EG Card-Loader Stub (~3 KiB, Route B)
and produce an EG-only simulation image for ZF-QEMU.

Notice how minimal the EG patch footprint is:
  - ~3 KiB stub code in 0x401f0000 (ZERO LUT math, ZERO .cube parser, ZERO menu tables, ZERO OSD)
  - 8 branch patches (151, JPEG, 4x LV, StrLookup + 8 style clamps, Root MCU)
  - ZERO patches to Photo_Shooting_PT (0xa028cfb20), vtbl[4] (0xa028ea338), or Picker Registry (0xa0291ded8):
    when no valid ZFLUT.BIN is on the SD card, even the camera menu is 100% factory stock!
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

CL_ROOT = Path(__file__).resolve().parent.parent
STUB_DIR = CL_ROOT / "stub"
BUILD = CL_ROOT / "build"

STOCK_EG_SIZE = 79144343
STOCK_EG_SHA256 = "0b53631396314e17e5b5a46a6758a35ae521c1e8bddc2fb59b61bcf72e4889f8"
CODE_BASE = 0x40160000
DATA_DELTA = 0x9FE091000

CAVE_VA = 0x401F0000
STUB_CODE_MAX = 0x2000  # 8 KiB hard ceiling for permanent stub
STATE_VA = 0xA02816400
STR_CHAIN_OFFSET = 0x138

HOOK_151_VA = 0x40CA39BC
ORIG_151_TARGET = 0x40C0DE2C
HOOK_JPEG_VA = 0x40C9CD64
ORIG_JPEG_TARGET = 0x40C0D300
LV_HOOK_SITES = (0x402CAA80, 0x402CAAAC, 0x402D99C0, 0x402D99EC)
ORIG_LV_TARGET = 0x402B37E0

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
    raise FileNotFoundError(
        "Could not locate aarch64-none-elf-gcc. Set ZF_AARCH64_GCC_BIN, place xPack GCC under toolchain/, or add it to PATH."
    )


def va_to_off(va: int) -> int:
    return va - CODE_BASE if va < 0xA0000000 else va - DATA_DELTA


def encode_branch(pc: int, target: int, link: bool) -> bytes:
    delta = target - pc
    assert delta % 4 == 0 and -(1 << 27) <= delta < (1 << 27)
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
    run_tool([gcc, "-march=armv8-a", "-c", "stub/zf_stub_veneer.S", "-o", "build/zf_stub_veneer.o"], cwd=CL_ROOT)
    run_tool([gcc, *cflags, "-c", "stub/zf_stub.c", "-o", "build/zf_stub.o"], cwd=CL_ROOT)
    run_tool(
        [ld, "-nostdlib", "-T", "stub/zf_stub.ld", "-o", "build/zf_stub.elf",
         "build/zf_stub_veneer.o", "build/zf_stub.o"],
        cwd=CL_ROOT,
    )

    nm_out = run_tool([nm, "-n", "build/zf_stub.elf"], cwd=CL_ROOT)
    syms, undef = {}, []
    for line in nm_out.splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[0] == "U":
            undef.append(parts[1])
        elif len(parts) >= 3:
            syms[parts[2]] = int(parts[0], 16)
    if undef:
        raise RuntimeError(f"Undefined symbols in stub: {undef}")

    dis = run_tool([objdump, "-d", "build/zf_stub.elf"], cwd=CL_ROOT)
    (BUILD / "zf_stub.disasm.txt").write_text(dis, encoding="utf-8")
    for line in dis.splitlines():
        if re.search(r"\b(fadd|fsub|fmul|fdiv|fmov|fcvt|scvtf|ucvtf|ldr\s+[qdsv]\d+|str\s+[qdsv]\d+)\b", line):
            raise RuntimeError(f"Unexpected FP/SIMD instruction in stub: {line}")

    run_tool([objcopy, "-O", "binary", "-j", ".text", "build/zf_stub.elf", "build/zf_stub_cave.bin"], cwd=CL_ROOT)
    payload = (BUILD / "zf_stub_cave.bin").read_bytes()
    if len(payload) == 0 or len(payload) > STUB_CODE_MAX:
        raise RuntimeError(f"Stub payload size {len(payload)} exceeds {STUB_CODE_MAX}")

    info = {
        "stub_bytes": len(payload),
        "stub_sha256": hashlib.sha256(payload).hexdigest(),
        "veneer_151_va": hex(syms["zf_stub_veneer_151"]),
        "veneer_jpeg_va": hex(syms["zf_stub_veneer_jpeg"]),
        "veneer_str_va": hex(syms["zf_stub_veneer_str"]),
        "veneer_mcu_va": hex(syms["zf_stub_veneer_mcu"]),
        "lv_hook_va": hex(syms["zf_stub_on_lv_set_plane"]),
        "state_va": hex(STATE_VA),
        "fp_simd_count": 0,
        "undefined_symbols": 0,
    }
    (BUILD / "stub_info.json").write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
    return info


def seal_stub_eg(stock_eg: Path, out_eg: Path, flags: int, info: dict, edition: str = "stock") -> dict:
    base = stock_eg.read_bytes()
    if len(base) != STOCK_EG_SIZE:
        raise ValueError(f"Unexpected EG size {len(base)}")
    if binascii.crc_hqx(base, 0) != 0:
        raise ValueError("Input EG CRC-16/XMODEM check failed!")
    base_sha = hashlib.sha256(base).hexdigest()
    if edition == "stock":
        if base_sha != STOCK_EG_SHA256:
            raise ValueError(f"Stock EG SHA-256 mismatch: {base_sha}")
    elif edition == "zf-mods":
        if base_sha == STOCK_EG_SHA256:
            raise ValueError("Refusing to seal stock EG with --edition zf-mods")
    else:
        raise ValueError(f"Unknown edition: {edition}")

    payload = (BUILD / "zf_stub_cave.bin").read_bytes()
    out = bytearray(base)
    patches = []

    cave_off = va_to_off(CAVE_VA)
    if any(b != 0 for b in base[cave_off : cave_off + len(payload)]):
        raise ValueError("RX cave 0x401f0000 not zero!")
    out[cave_off : cave_off + len(payload)] = payload
    patches.append({"name": "rx_stub_cave", "va": hex(CAVE_VA), "bytes": len(payload)})

    state_off = va_to_off(STATE_VA)
    if any(b != 0 for b in base[state_off : state_off + 0x200]):
        raise ValueError("RW stub state cave 0xa02816400..+0x200 not zero!")

    v151 = int(info["veneer_151_va"], 16)
    vjpeg = int(info["veneer_jpeg_va"], 16)
    vlv = int(info["lv_hook_va"], 16)
    vstr = int(info["veneer_str_va"], 16)
    vmcu = int(info["veneer_mcu_va"], 16)

    for name, site, orig_t, new_t in [
        ("stub_hook_151", HOOK_151_VA, ORIG_151_TARGET, v151),
        ("stub_hook_jpeg", HOOK_JPEG_VA, ORIG_JPEG_TARGET, vjpeg),
        *((f"stub_hook_lv_{hex(s)}", s, ORIG_LV_TARGET, vlv) for s in LV_HOOK_SITES),
    ]:
        off = va_to_off(site)
        exp = encode_branch(site, orig_t, link=True)
        assert base[off : off + 4] == exp, f"Mismatch at {hex(site)}"
        out[off : off + 4] = encode_branch(site, new_t, link=True)
        patches.append({"name": name, "va": hex(site)})

    # Str lookup + optional chain target (zf-mods 28-localization) + 8 bounds clamps
    soff = va_to_off(STR_LOOKUP_VA)
    orig_str_word = struct.unpack_from("<I", base, soff)[0]
    str_chain_va = 0
    if edition == "stock":
        assert orig_str_word == STR_ORIG_WORD, f"Unexpected str word {hex(orig_str_word)}"
    else:
        target = decode_b_target(STR_LOOKUP_VA, orig_str_word)
        if target is None or not (CODE_BASE <= target < 0x448D7000):
            raise ValueError(f"Expected unconditional B at {hex(STR_LOOKUP_VA)} in zf-mods, got {hex(orig_str_word)}")
        str_chain_va = target
    out[soff : soff + 4] = encode_branch(STR_LOOKUP_VA, vstr, link=False)
    patches.append({"name": "stub_hook_str", "va": hex(STR_LOOKUP_VA), "str_chain_va": hex(str_chain_va)})

    for cva, old_w, new_w in STR_STYLE_CLAMPS:
        coff = va_to_off(cva)
        cur_w = struct.unpack_from("<I", base, coff)[0]
        if edition == "stock":
            assert cur_w == old_w, f"Unexpected clamp word {hex(cur_w)} at {hex(cva)}"
        else:
            assert cur_w in (old_w, new_w), f"Unexpected zf-mods clamp word {hex(cur_w)} at {hex(cva)}"
        out[coff : coff + 4] = struct.pack("<I", new_w)
    patches.append({"name": "str_style_clamps", "count": len(STR_STYLE_CLAMPS)})

    # Root raw MCU input hook
    ioff = va_to_off(INPUT_RAW_VA)
    assert base[ioff : ioff + 4] == struct.pack("<I", INPUT_ORIG_WORD)
    out[ioff : ioff + 4] = encode_branch(INPUT_RAW_VA, vmcu, link=False)
    patches.append({"name": "stub_hook_raw_mcu", "va": hex(INPUT_RAW_VA)})

    # Flags at state+0x08 & str_chain_va at state+0x138
    foff = va_to_off(STATE_VA + 8)
    assert base[foff : foff + 4] == b"\x00\x00\x00\x00"
    out[foff : foff + 4] = struct.pack("<I", flags)
    patches.append({"name": "stub_flags", "va": hex(STATE_VA + 8), "value": hex(flags)})

    choff = va_to_off(STATE_VA + STR_CHAIN_OFFSET)
    assert base[choff : choff + 8] == b"\x00" * 8
    out[choff : choff + 8] = struct.pack("<Q", str_chain_va)
    patches.append({"name": "str_chain_va", "va": hex(STATE_VA + STR_CHAIN_OFFSET), "value": hex(str_chain_va)})

    # CRC-16/XMODEM BE
    new_crc = binascii.crc_hqx(bytes(out[:-2]), 0)
    out[-2:] = new_crc.to_bytes(2, "big")
    assert binascii.crc_hqx(bytes(out), 0) == 0

    out_eg.parent.mkdir(parents=True, exist_ok=True)
    out_eg.write_bytes(out)
    manifest = {
        "scope": f"Route B permanent minimal EG card-loader stub ({edition}, ZF-QEMU simulation ONLY)",
        "edition": edition,
        "base_eg_sha256": base_sha,
        "stock_eg_sha256": base_sha if edition == "stock" else STOCK_EG_SHA256,
        "stub_eg_sha256": hashlib.sha256(out).hexdigest(),
        "str_chain_va": hex(str_chain_va),
        "flags": hex(flags),
        "stub_info": info,
        "patches": patches,
    }
    out_eg.with_suffix(".manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return manifest


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--stock-eg", type=Path)
    ap.add_argument("--out-eg", type=Path)
    ap.add_argument("--flags", type=lambda s: int(s, 0), default=0xC)
    ap.add_argument("--edition", choices=("stock", "zf-mods"), default="stock")
    ap.add_argument("--compile-only", action="store_true")
    ap.add_argument("--skip-compile", action="store_true")
    args = ap.parse_args()

    if args.skip_compile:
        info = json.loads((BUILD / "stub_info.json").read_text(encoding="utf-8"))
    else:
        info = compile_stub()
        print("STUB COMPILED:", json.dumps(info, indent=2))
    if args.compile_only:
        return 0
    manifest = seal_stub_eg(args.stock_eg, args.out_eg, args.flags, info, edition=args.edition)
    print("STUB EG SEALED:", json.dumps(manifest, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
