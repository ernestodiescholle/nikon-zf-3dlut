#!/usr/bin/env python3
"""Compile & seal the V8.0.0 Z52-Aligned EG Card-Loader Stub (ABI v3, Nikon Zf C3.01).

Patches ONLY verified EG sites inside NOR units 22..1229 (ZERO Bootloader/SNOR_USER/NAND touch):
  - RX stub cave at 0x401f0000 (<= 16 KiB out of 64 KiB free zero cave)
  - Existing 151, JPEG, StrLookup (+8 style clamps), RawMCU hooks
  - 9 EXPEED 7 MIPU_LV & MIPU Still FE/BE BL hooks (slots 0..8, units 229 & 230)
  - 6 Z52-aligned hooks (slots 9..14):
      9:  png_asset_get_0    0x40335c3c -> bl 0x40338a1c (unit 51)
      10: png_asset_get_1    0x40335dc4 -> bl 0x40338a1c (unit 51)
      11: jpeg_kick_0        0x40c9cd7c -> bl 0x40c0d5c0 (unit 201)
      12: jpeg_kick_1        0x40c9cdc4 -> bl 0x40c0d5c0 (unit 201)
      13: lv_disp_task_sub   0x402bf56c -> b  0x402d6394 (unit 43, tail branch!)
      14: lv_disp_submit     0x402d6644 -> bl 0x402d9930 (unit 45)
  - Delta from V7.0.0 EG touches ONLY 6 units: [31, 43, 45, 51, 201, 1229].
  - Leaves all Bootloader (0..21) and SNOR_USER/calib (1230..2047) 100% untouched.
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
STOCK_NOR_DUMP_EG_SHA256 = "ec3584fd8a4ebc1f5dbbce70464077f2f720e1232f01c93507667bcdcea36a86"
STOCK_EG_SHA256_SET = {STOCK_EG_SHA256, STOCK_NOR_DUMP_EG_SHA256}
VER_TAG_EG_OFF = 0x14EAA8C  # NOR unit 356 (0x0164AA8C): "Ver.03.01.00\0" (Stock) / "Ver.03.01.02\0" (zf-mods)
STOCK_FW_VER_TAG = "Ver.03.01.00"
V700_EG_PATH = PREP / "eg-zfmods-030102-route-b-v700.bin"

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

# 23 disassembly-verified Nikon Zf C3.01 hook sites -> 18 logical slots (0..17):
# (slot, name, call_va, target_va, link)
HOOK_SITES = (
    (0,  "pc_lv_stage0",         0x40E574AC, 0x4101D2B0, True),
    (1,  "pc_still_fe_stage0",   0x40E596A0, 0x4101E000, True),
    (2,  "pc_still_be_stage0",   0x40E6C20C, 0x4101E000, True),
    (3,  "mipu_lv_s1",           0x40E578D4, 0x4101D73C, True),
    (4,  "mipu_lv_s2",           0x40E57A14, 0x4101D980, True),
    (5,  "mipu_still_fe_s1",     0x40E5981C, 0x4101E670, True),
    (6,  "mipu_still_fe_s2",     0x40E599BC, 0x4101E924, True),
    (7,  "mipu_still_be_s1",     0x40E6C474, 0x4101E670, True),
    (8,  "mipu_still_be_s2",     0x40E6C62C, 0x4101E924, True),
    (9,  "png_asset_get_0",      0x40335C3C, 0x40338A1C, True),
    (10, "png_asset_get_1",      0x40335DC4, 0x40338A1C, True),
    (11, "jpeg_kick_0",          0x40C9CD7C, 0x40C0D5C0, True),
    (12, "jpeg_kick_1",          0x40C9CDC4, 0x40C0D5C0, True),
    (13, "lv_disp_task_sub",     0x402BF56C, 0x402D6394, False),
    (14, "lv_disp_submit",       0x402D6644, 0x402D9930, True),
    (15, "hud_assist_vis_0",     0x40431F10, 0x40417A24, True),
    (15, "hud_assist_vis_1",     0x4042FCF8, 0x40417A24, True),
    (15, "hud_assist_vis_2",     0x4043182C, 0x40417A24, True),
    (15, "hud_assist_vis_3",     0x4044430C, 0x40417A24, True),
    (15, "hud_assist_vis_4",     0x40444384, 0x40417A24, True),
    (15, "hud_assist_vis_5",     0x40444454, 0x40417A24, True),
    (16, "hud_assist_commit_0",  0x40444BD4, 0x4043674C, True),
    (17, "mipu_lv_aux",          0x40E57C10, 0x4101D870, True),
)

ALLOWED_UNITS = {31, 43, 45, 51, 66, 67, 68, 201, 202, 210, 229, 230, 1166, 1229}
EXPECTED_DIFF_VS_V700 = [31, 43, 45, 51, 66, 67, 68, 201, 229, 1229]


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


def resolve_tool(xpack_bin: Path, name: str) -> str:
    unix_path = xpack_bin / name
    if unix_path.is_file():
        return str(unix_path)
    return str(xpack_bin / f"{name}.exe")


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
    gcc = resolve_tool(xpack_bin, "aarch64-none-elf-gcc")
    ld = resolve_tool(xpack_bin, "aarch64-none-elf-ld")
    objcopy = resolve_tool(xpack_bin, "aarch64-none-elf-objcopy")
    objdump = resolve_tool(xpack_bin, "aarch64-none-elf-objdump")
    nm = resolve_tool(xpack_bin, "aarch64-none-elf-nm")

    BUILD.mkdir(parents=True, exist_ok=True)
    cflags = [
        "-std=c11", "-O2", "-ffreestanding", "-fno-builtin", "-fno-strict-aliasing",
        "-mno-outline-atomics", "-mgeneral-regs-only", "-ffixed-x18",
        "-march=armv8-a", "-Wall", "-Wextra", "-Werror",
        "-I", "include",
    ]
    run_tool([gcc, "-march=armv8-a", "-c", "stub/zf_stub_veneer.S", "-o", "build/zf_stub_v8_veneer.o"], cwd=CL_ROOT)
    run_tool([gcc, *cflags, "-c", "stub/zf_stub.c", "-o", "build/zf_stub_v8.o"], cwd=CL_ROOT)
    run_tool(
        [ld, "-nostdlib", "-T", "stub/zf_stub.ld", "-o", "build/zf_stub_v8.elf",
         "build/zf_stub_v8_veneer.o", "build/zf_stub_v8.o"],
        cwd=CL_ROOT,
    )

    nm_out = run_tool([nm, "-n", "build/zf_stub_v8.elf"], cwd=CL_ROOT)
    syms, undef = {}, []
    for line in nm_out.splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[0] == "U":
            undef.append(parts[1])
        elif len(parts) >= 3:
            syms[parts[2]] = int(parts[0], 16)
    if undef:
        raise RuntimeError(f"Undefined symbols in V8 stub: {undef}")

    dis = run_tool([objdump, "-d", "build/zf_stub_v8.elf"], cwd=CL_ROOT)
    (BUILD / "zf_stub_v8.disasm.txt").write_text(dis, encoding="utf-8")
    for line in dis.splitlines():
        if re.search(r"\b(fadd|fsub|fmul|fdiv|fmov|fcvt|scvtf|ucvtf|ldr\s+[qdsv]\d+|str\s+[qdsv]\d+)\b", line):
            raise RuntimeError(f"Unexpected FP/SIMD instruction in V8 stub: {line}")

    run_tool([objcopy, "-O", "binary", "-j", ".text", "build/zf_stub_v8.elf", "build/zf_stub_v8_cave.bin"], cwd=CL_ROOT)
    payload = (BUILD / "zf_stub_v8_cave.bin").read_bytes()
    if len(payload) == 0 or len(payload) > STUB_CODE_MAX:
        raise RuntimeError(f"V8 stub payload size {len(payload)} exceeds {STUB_CODE_MAX}")

    info = {
        "stub_bytes": len(payload),
        "stub_sha256": hashlib.sha256(payload).hexdigest(),
        "veneer_151_va": hex(syms["zf_stub_veneer_151"]),
        "veneer_jpeg_va": hex(syms["zf_stub_veneer_jpeg"]),
        "veneer_str_va": hex(syms["zf_stub_veneer_str"]),
        "veneer_mcu_va": hex(syms["zf_stub_veneer_mcu"]),
        "mipu_veneers": {str(i): hex(syms[f"zf_stub_mipu_{i}"]) for i in range(18)},
        "state_va": hex(STATE_VA),
        "abi_version": 3,
        "fp_simd_count": 0,
        "undefined_symbols": 0,
    }
    (BUILD / "stub_v8_info.json").write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
    return info


def crc32_u32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def compute_unit_diff(base: bytes, new: bytes) -> dict:
    def slice_unit(buf: bytes, u: int) -> bytes:
        s = u * UNIT - EG_BASE
        e = s + UNIT
        return buf[max(s, 0) : min(e, len(buf))]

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


def extract_eg_fw_version(eg_buf: bytes) -> str:
    raw = eg_buf[VER_TAG_EG_OFF : VER_TAG_EG_OFF + 32]
    nul = raw.find(b"\x00")
    if nul <= 0:
        raise RuntimeError(f"VERSION GUARD BLOCKED: No NUL-terminated firmware version string at EG+0x{VER_TAG_EG_OFF:x}")
    try:
        ver = raw[:nul].decode("ascii")
    except UnicodeDecodeError as exc:
        raise RuntimeError(f"VERSION GUARD BLOCKED: Invalid ASCII firmware version tag at EG+0x{VER_TAG_EG_OFF:x}") from exc
    if not ver.startswith("Ver.03.01."):
        raise RuntimeError(
            f"VERSION GUARD BLOCKED: Underlying firmware '{ver}' is NOT Nikon Zf C 3.01 family (Ver.03.01.xx); refusing to build!"
        )
    return ver


def seal_stub_eg_v8(
    stock_eg: Path,
    out_eg: Path,
    flags: int,
    info: dict,
    edition: str = "zf-mods",
    expected_fw_ver: str | None = None,
) -> dict:
    base = stock_eg.read_bytes()
    assert len(base) == EG_SIZE, f"Unexpected EG size {len(base)}"
    base_sha = hashlib.sha256(base).hexdigest()
    detected_fw_ver = extract_eg_fw_version(base)

    if expected_fw_ver is not None and detected_fw_ver != expected_fw_ver:
        raise RuntimeError(
            f"VERSION GUARD BLOCKED: Selected expected firmware '{expected_fw_ver}' != underlying EG firmware '{detected_fw_ver}'"
        )

    if edition == "zf-mods":
        if base_sha in STOCK_EG_SHA256_SET or detected_fw_ver == STOCK_FW_VER_TAG:
            raise RuntimeError(
                f"EDITION/VERSION GUARD BLOCKED: Selected '--edition zf-mods', but input EG is pure Stock C 3.01 "
                f"({detected_fw_ver}, sha256={base_sha[:16]}...)"
            )
        assert binascii.crc_hqx(base, 0) == 0, "Input zf-mods EG CRC-16/XMODEM check failed!"
    else:
        if detected_fw_ver != STOCK_FW_VER_TAG or base_sha not in STOCK_EG_SHA256_SET:
            raise RuntimeError(
                f"EDITION/VERSION GUARD BLOCKED: Selected '--edition stock' ({STOCK_FW_VER_TAG}), "
                f"but input EG is '{detected_fw_ver}' (sha256={base_sha[:16]}...)"
            )
        if base_sha == STOCK_EG_SHA256:
            assert binascii.crc_hqx(base, 0) == 0, "Input Stock EG CRC-16/XMODEM check failed!"

    payload = (BUILD / "zf_stub_v8_cave.bin").read_bytes()
    out = bytearray(base)
    patches = []

    cave_off = va_to_off(CAVE_VA)
    assert all(b == 0 for b in base[cave_off : cave_off + len(payload)]), "RX cave 0x401f0000 not zero!"
    out[cave_off : cave_off + len(payload)] = payload
    patches.append({"name": "rx_stub_v8_cave", "va": hex(CAVE_VA), "bytes": len(payload)})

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

    for idx, name, site, orig_t, is_link in HOOK_SITES:
        off = va_to_off(site)
        exp = encode_branch(site, orig_t, link=is_link)
        got = base[off : off + 4]
        assert got == exp, f"Mismatch at slot {idx} {name} {hex(site)}: got {got.hex()} exp {exp.hex()}"
        new_t = int(info["mipu_veneers"][str(idx)], 16)
        out[off : off + 4] = encode_branch(site, new_t, link=is_link)
        patches.append({
            "name": f"slot_{idx}_{name}",
            "va": hex(site),
            "target": hex(orig_t),
            "link": is_link,
            "veneer": hex(new_t),
        })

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

    diff_vs_v700 = None
    if edition == "zf-mods" and V700_EG_PATH.is_file():
        v700 = V700_EG_PATH.read_bytes()
        diff_vs_v700 = compute_unit_diff(v700, bytes(out))
        assert diff_vs_v700["diff_unit_numbers"] == EXPECTED_DIFF_VS_V700, (
            f"Unexpected diff vs V7.0.0: {diff_vs_v700['diff_unit_numbers']} != {EXPECTED_DIFF_VS_V700}"
        )

    out_eg.parent.mkdir(parents=True, exist_ok=True)
    out_eg.write_bytes(out)

    u30_off = (30 * UNIT) - EG_BASE
    u356_off = (356 * UNIT) - EG_BASE
    manifest = {
        "scope": f"Route B V8.0.0 Z52-Aligned EG stub ({edition}, ABI v3, offline build)",
        "edition": edition,
        "detected_fw_version": detected_fw_ver,
        "ver_unit_356_crc32": f"0x{crc32_u32(out[u356_off : u356_off + UNIT]):08x}",
        "edition_unit_30_crc32": f"0x{crc32_u32(out[u30_off : u30_off + UNIT]):08x}",
        "base_eg_sha256": base_sha,
        "stock_eg_sha256": STOCK_EG_SHA256,
        "stub_eg_sha256": hashlib.sha256(out).hexdigest(),
        "full_eg_crc32": diff_vs_zfm["full_eg_new_crc32"],
        "str_chain_va": hex(str_chain_va),
        "flags": hex(flags),
        "diff_units_vs_zfm": diff_vs_zfm["diff_unit_numbers"],
        "diff_units_vs_v700": diff_vs_v700["diff_unit_numbers"] if diff_vs_v700 else None,
        "stub_info": info,
        "patches": patches,
    }
    out_eg.with_suffix(".manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    diff_report = {"vs_zfm": diff_vs_zfm, "vs_v700": diff_vs_v700}
    (out_eg.parent / "eg_030102_v800_nor_unit_diff.json").write_text(json.dumps(diff_report, indent=2) + "\n", encoding="utf-8")
    return manifest


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--stock-eg", type=Path, required=True)
    ap.add_argument("--out-eg", type=Path, required=True)
    ap.add_argument("--flags", type=lambda s: int(s, 0), default=0xC)
    ap.add_argument("--edition", choices=("stock", "zf-mods"), default="zf-mods")
    ap.add_argument(
        "--expected-fw-ver",
        default=None,
        help="Optional strict embedded version string match (e.g. Ver.03.01.02 or Ver.03.01.00)",
    )
    args = ap.parse_args()

    info = compile_stub()
    print("V8 STUB COMPILED:", json.dumps(info, indent=2))
    manifest = seal_stub_eg_v8(
        args.stock_eg,
        args.out_eg,
        args.flags,
        info,
        edition=args.edition,
        expected_fw_ver=args.expected_fw_ver,
    )
    print("V8 STUB EG SEALED:", json.dumps(manifest, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
