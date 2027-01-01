#!/usr/bin/env python3
"""Compile SD-card-loaded V6 plugin (PIE AArch64) -> CRC-32 verified A:\\LUT\\ZFLUT.BIN.

Supports building multiple version tags (e.g. --plugin-version 600 vs 601) against the
EXACT SAME frozen permanent EG stub (ABI v1) to verify card-only hot upgrades!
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
from pathlib import Path

CL_ROOT = Path(__file__).resolve().parent.parent
PROJ_ROOT = CL_ROOT.parent
BUILD = CL_ROOT / "build"

def resolve_xpack_bin() -> Path:
    candidates: list[Path] = []
    env_dir = os.environ.get("ZF_AARCH64_GCC_BIN")
    if env_dir:
        candidates.append(Path(env_dir))
    candidates.append(PROJ_ROOT.parent / "toolchain" / "xpack-aarch64-none-elf-gcc-15.2.1-1.1" / "bin")
    which_gcc = shutil.which("aarch64-none-elf-gcc")
    if which_gcc:
        candidates.append(Path(which_gcc).resolve().parent)
    for c in candidates:
        if (c / "aarch64-none-elf-gcc.exe").is_file() or (c / "aarch64-none-elf-gcc").is_file():
            return c
    raise FileNotFoundError(
        "Could not locate aarch64-none-elf-gcc. Set ZF_AARCH64_GCC_BIN, place xPack GCC under toolchain/, or add it to PATH."
    )

R_AARCH64_RELATIVE = 1027


def run_tool(cmd: list[str], cwd: Path) -> str:
    res = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"Command failed ({res.returncode}): {' '.join(cmd)}\n{res.stdout}\n{res.stderr}")
    return res.stdout


def parse_elf64_rela_dyn(elf_bytes: bytes) -> tuple[list[tuple[int, int]], dict[str, tuple[int, int, int]]]:
    """Parse ELF64 section headers & extract all R_AARCH64_RELATIVE entries from .rela.dyn."""
    assert elf_bytes[:4] == b"\x7fELF" and elf_bytes[4] == 2 and elf_bytes[5] == 1, "Expected ELF64 LE"
    e_shoff = struct.unpack_from("<Q", elf_bytes, 40)[0]
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", elf_bytes, 58)

    sh_str_off = struct.unpack_from("<Q", elf_bytes, e_shoff + e_shstrndx * e_shentsize + 24)[0]
    sh_str_sz = struct.unpack_from("<Q", elf_bytes, e_shoff + e_shstrndx * e_shentsize + 32)[0]
    shstr = elf_bytes[sh_str_off : sh_str_off + sh_str_sz]

    sections: dict[str, tuple[int, int, int]] = {}
    rela_entries: list[tuple[int, int]] = []

    for i in range(e_shnum):
        base = e_shoff + i * e_shentsize
        sh_name, sh_type = struct.unpack_from("<II", elf_bytes, base)
        sh_flags, sh_addr, sh_offset, sh_size = struct.unpack_from("<QQQQ", elf_bytes, base + 8)
        name = shstr[sh_name:].split(b"\x00", 1)[0].decode("ascii", errors="replace")
        sections[name] = (sh_addr, sh_offset, sh_size)
        if name == ".rela.dyn" or sh_type == 4:
            if sh_size == 0 or name not in (".rela.dyn", ".rela.plt"):
                continue
            for off in range(0, sh_size, 24):
                r_offset, r_info, r_addend = struct.unpack_from("<QQq", elf_bytes, sh_offset + off)
                r_type = r_info & 0xFFFFFFFF
                if r_type != R_AARCH64_RELATIVE:
                    raise RuntimeError(
                        f"Unsupported dynamic relocation type {r_type} at offset {hex(r_offset)} in {name}!"
                    )
                if r_addend < 0:
                    raise RuntimeError(f"Negative addend {r_addend} at {hex(r_offset)}")
                rela_entries.append((r_offset, r_addend))
    return rela_entries, sections


def build_plugin(plugin_version: int, build_tag: str, out_bin: Path, abi_version: int = 2, extra_cflags: list[str] | None = None) -> dict:
    xpack_bin = resolve_xpack_bin()
    exe = ".exe" if (xpack_bin / "aarch64-none-elf-gcc.exe").is_file() else ""
    gcc = str(xpack_bin / f"aarch64-none-elf-gcc{exe}")
    ld = str(xpack_bin / f"aarch64-none-elf-ld{exe}")
    objdump = str(xpack_bin / f"aarch64-none-elf-objdump{exe}")
    nm = str(xpack_bin / f"aarch64-none-elf-nm{exe}")

    BUILD.mkdir(parents=True, exist_ok=True)
    cflags = [
        "-std=c11", "-Oz", "-fPIE", "-fvisibility=hidden",
        "-fomit-frame-pointer", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables",
        "-ffunction-sections", "-fdata-sections",
        "-ffreestanding", "-fno-builtin", "-fno-tree-loop-distribute-patterns", "-fno-strict-aliasing",
        "-mno-outline-atomics", "-mgeneral-regs-only", "-ffixed-x18",
        "-march=armv8-a", "-Wall", "-Wextra", "-Werror",
        f"-DZF_PLUGIN_VERSION_NUM={plugin_version}u",
        "-I", str(CL_ROOT / "include"),
        "-I", str(CL_ROOT / "plugin"),
        "-I", str(PROJ_ROOT / "src"),
        *(extra_cflags or []),
    ]
    fp_cflags = [c for c in cflags if c not in ("-mgeneral-regs-only", "-Oz")]
    fp_cflags.insert(1, "-O2")

    fit_cflags = [c for c in cflags if c not in ("-mgeneral-regs-only", "-Oz")]
    fit_cflags.insert(1, "-Os")

    scalar_o2_cflags = [c for c in cflags if c != "-Oz"]
    scalar_o2_cflags.insert(1, "-O2")

    srcs = [
        (PROJ_ROOT / "src/z8_lut_control.c", BUILD / "p_z8_lut_control.o"),
        (CL_ROOT / "plugin/zf_isp_mipu.c", BUILD / "p_zf_isp_mipu.o"),
        (CL_ROOT / "plugin/zf_png_service.c", BUILD / "p_zf_png_service.o"),
        (CL_ROOT / "plugin/zf_osd_badge.c", BUILD / "p_zf_osd_badge.o"),
        (CL_ROOT / "plugin/zf_photo_fx.c", BUILD / "p_zf_photo_fx.o"),
        (CL_ROOT / "plugin/zf_plugin_menu.c", BUILD / "p_zf_plugin_menu.o"),
        (CL_ROOT / "plugin/zf_plugin_main.c", BUILD / "p_zf_plugin_main.o"),
    ]
    objs = []
    host_src = PROJ_ROOT / "src/z8_lut_host.c"
    host_obj = BUILD / "p_z8_lut_host.o"
    run_tool([gcc, *scalar_o2_cflags, "-c", str(host_src), "-o", str(host_obj)], cwd=CL_ROOT)
    objs.append(str(host_obj))
    for src, obj in srcs:
        run_tool([gcc, *cflags, "-c", str(src), "-o", str(obj)], cwd=CL_ROOT)
        objs.append(str(obj))
    fit_src = CL_ROOT / "plugin/zf_mipu_fit.c"
    fit_obj = BUILD / "p_zf_mipu_fit.o"
    run_tool([gcc, *fit_cflags, "-c", str(fit_src), "-o", str(fit_obj)], cwd=CL_ROOT)
    objs.append(str(fit_obj))
    fx_src = CL_ROOT / "plugin/zf_photo_fx_kernel.c"
    fx_obj = BUILD / "p_zf_photo_fx_kernel.o"
    run_tool([gcc, *fp_cflags, "-c", str(fx_src), "-o", str(fx_obj)], cwd=CL_ROOT)
    objs.append(str(fx_obj))
    tramp_src = CL_ROOT / "plugin/zf_fp_tramp.S"
    tramp_obj = BUILD / "p_zf_fp_tramp.o"
    run_tool([gcc, "-march=armv8-a", "-c", str(tramp_src), "-o", str(tramp_obj)], cwd=CL_ROOT)
    objs.append(str(tramp_obj))

    elf = BUILD / "zf_plugin.elf"
    run_tool(
        [ld, "-nostdlib", "-pie", "-Bsymbolic", "--gc-sections", "-z", "max-page-size=4096",
         "-T", str(CL_ROOT / "plugin/zf_plugin.ld"), "-o", str(elf), *objs],
        cwd=CL_ROOT,
    )

    nm_out = run_tool([nm, "-n", str(elf)], cwd=CL_ROOT)
    syms, undef = {}, []
    for line in nm_out.splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[0] == "U":
            undef.append(parts[1])
        elif len(parts) >= 3:
            syms[parts[2]] = int(parts[0], 16)
    if undef:
        raise RuntimeError(f"Undefined symbols in plugin ELF: {undef}")

    dis = run_tool([objdump, "-d", str(elf)], cwd=CL_ROOT)
    (BUILD / "zf_plugin.disasm.txt").write_text(dis, encoding="utf-8")
    llsc_allow = {
        "acquire_writer",
        "z8_ctl_read_begin",
        "z8_ctl_read_end",
        "queue_edit",
        "format_live_hud_text",
        "schedule_controls",
        "try_lock_loader",
        "zf_lut_ensure_defaults",
        "zf_lut_sync_pc_exclusivity",
        "dedup_try_claim",
        "zf_lut_on_151_start",
        "zf_record_still_capture_start",
        "zf_lut_on_jpeg_encode",
        "zf_still_burst_tier",
        "zf_still_try_grade_fused",
        "fx_resolve_shot_leak_seed",
        "zf_lut_on_raw_mcu",
        "zf_lut_lv_tick",
        "zf_mipu_on_before",
        "zf_mipu_on_after",
        "zf_lv_upload_stage_hook",
        "mipu_eof_irq_try_flush",
        "zf_mipu_eof_irq_ch0",
        "zf_mipu_eof_irq_ch1",
        "stage0_swap_in",
        "stage0_restore",
        "curve_s2_before",
        "curve_s2_after",
        "apply_pending_controls",
        "zf_png_service_init",
        "zf_png_service_before",
        "zf_png_service_after",
        "png_ensure_init",
        "png_release_stale_token",
        "zf_osd_badge_sync",
        "zf_osd_badge_sync_unit",
        "zf_osd_badge_pre_flip",
        "zf_osd_badge_post_gfx",
        "zf_photo_fx_lv_submit_before",
        "zf_photo_fx_lv_disp_before",
        "zf_photo_fx_lv_disp_after",
        "fx_lv_grade_frame",
        "fx_lv_ensure_y_graded",
        "fx_lv3d_acquire_slot_ex",
        "fx_lv3d_acquire_slot",
        "fx_lv3d_release_slot",
        "bake_lv3d_lut_locked",
        "zf_photo_fx_invalidate_lv_pair",
        "fx_bump_jpeg_dedup_gen",
        "zf_photo_fx_pre_jpeg",
        "zf_photo_fx_mist_set",
        "zf_photo_fx_grain_set",
        "zf_photo_fx_leak_set",
        "zf_photo_fx_date_set",
        "zf_still_grain_preempt_mode",
        "zf_shutter_inject_sw2",
    }
    fp_allow = {
        "zf_mipu_fit_tramp",
        "zf_mipu_fit_from_cube_fp",
        "zf_photo_fx_apply_tramp",
        "zf_photo_fx_lv_apply_tramp",
        "zf_photo_fx_still_apply_tramp",
        "zf_fw_call2_tramp",
        "zf_photo_fx_apply_y_plane_shift",
        "zf_photo_fx_apply_lv_frame",
        "zf_photo_fx_apply_still_frame",
        "fx_apply_grain_only_fast",
        "fx_apply_mist_fast",
        "fx_build_band_row_fast",
        "fx_run_hdf_dual_iir_l1",
        "fx_vblur_row",
        "fx_vblur_row_u8",
    }
    fp_insns = 0
    simd_insns = 0
    exclusive_insns = 0
    cur_fn = ""
    for line in dis.splitlines():
        m_fn = re.match(r"^[0-9a-f]+\s+<([^>]+)>:", line)
        if m_fn:
            cur_fn = m_fn.group(1).split(".", 1)[0]
            continue
        in_fp_fn = (cur_fn in fp_allow or cur_fn.startswith(("mipu_", "cf_", "fx_apply_", "fx_build_", "fx_lv3d_")))
        if re.search(r"\b(fadd|fsub|fmul|fdiv|fmov|fcvt|fcmpe|fcmp|fsqrt|fnmsub|fmadd|fmsub|fneg|fabs|scvtf|ucvtf)\b", line):
            if not in_fp_fn:
                raise RuntimeError(f"Unexpected FP instruction in {cur_fn}: {line}")
            fp_insns += 1
        elif re.search(r"\b((ldr|str|ldp|stp)\s+[qdsv]\d+|(uqadd|uqsub|vqadd|vqsub|dup|ins|mov|tbl|uzp|zip|shl|shr|vld|vst|ld1|st1|ld2|st2|addp|uaddl|saddl|umull|umlal|smull|smlal|xtn|sqxtn|uqxtn|shrn|rshrn|rhadd|hadd|mvn|ext)\w*\s+v\d+)\b", line):
            if not in_fp_fn:
                raise RuntimeError(f"Unexpected SIMD/NEON instruction in {cur_fn}: {line}")
            simd_insns += 1
        elif re.search(r"\b((?:lda?|stl?)xr[bh]?|(?:lda?|stl?)xp)\b", line):
            exclusive_insns += 1
            if cur_fn not in llsc_allow:
                raise RuntimeError(
                    f"Disallowed LL/SC exclusive instruction in {cur_fn} (must only target WBWA ZfPluginSync!): {line}"
                )

        elif re.search(r"\b(?:cas(?:p)?|swp|(?:ld|st)(?:add|clr|eor|set|smax|smin|umax|umin))(?:al|a|l)?[bh]?\b", line):
            raise RuntimeError(f"Unexpected LSE atomic on Armv8.0 in {cur_fn}: {line}")

    entry_off = syms["zf_plugin_init"]
    exec_bytes = syms["__plugin_exec_end"]
    image_bytes = syms["__plugin_image_end"]
    bss_end = syms["__plugin_bss_end"]
    bss_bytes = bss_end - image_bytes
    assert exec_bytes % 4096 == 0 and exec_bytes <= image_bytes
    assert exec_bytes <= 196608, f"exec_bytes {exec_bytes} exceeds 192 KiB V8.0 stub ceiling (0x30000)!"
    assert image_bytes + bss_bytes <= 524288, (
        f"total_dram_bytes {image_bytes + bss_bytes} exceeds 512 KiB V8.0 stub ceiling (524288)!"
    )

    elf_bytes = elf.read_bytes()
    relas, sections = parse_elf64_rela_dyn(elf_bytes)

    # Assemble flat image [0 .. image_bytes) from PROGBITS sections
    image = bytearray(image_bytes)
    for sec_name in (".text", ".rodata", ".data.rel.ro", ".data"):
        if sec_name in sections:
            sh_addr, sh_off, sh_sz = sections[sec_name]
            if sh_sz > 0:
                assert sh_addr + sh_sz <= image_bytes, f"Section {sec_name} overflows image_bytes"
                image[sh_addr : sh_addr + sh_sz] = elf_bytes[sh_off : sh_off + sh_sz]

    # Normalize every R_AARCH64_RELATIVE slot to store its exact 64-bit r_addend before runtime +base
    reloc_offsets = []
    for r_off, r_addend in sorted(relas):
        assert r_off % 8 == 0 and r_off + 8 <= image_bytes
        struct.pack_into("<Q", image, r_off, r_addend)
        reloc_offsets.append(r_off)

    reloc_blob = struct.pack(f"<{len(reloc_offsets)}I", *reloc_offsets) if reloc_offsets else b""
    body = bytes(image) + reloc_blob
    crc32 = binascii.crc32(body) & 0xFFFFFFFF

    tag_bytes = build_tag.encode("ascii")[:19]
    tag_padded = tag_bytes + b"\x00" * (20 - len(tag_bytes))
    hdr = struct.pack(
        "<8sIIIIIIIII20s",
        b"ZFLMOD01",
        abi_version,
        plugin_version,
        image_bytes,
        exec_bytes,
        bss_bytes,
        entry_off,
        len(reloc_offsets),
        crc32,
        0,  # flags
        tag_padded,
    )
    assert len(hdr) == 64

    out_bin.parent.mkdir(parents=True, exist_ok=True)
    full_bin = hdr + body
    out_bin.write_bytes(full_bin)

    info = {
        "out_bin": str(out_bin),
        "file_bytes": len(full_bin),
        "sha256": hashlib.sha256(full_bin).hexdigest(),
        "abi_version": abi_version,
        "plugin_version": plugin_version,
        "build_tag": build_tag,
        "image_bytes": image_bytes,
        "exec_bytes": exec_bytes,
        "bss_bytes": bss_bytes,
        "total_dram_bytes": image_bytes + bss_bytes,
        "entry_off": hex(entry_off),
        "reloc_count": len(reloc_offsets),
        "relocs": [hex(x) for x in reloc_offsets],
        "crc32": hex(crc32),
        "fp_insns_in_fitter": fp_insns,
        "simd_insns_in_fitter_or_tramp": simd_insns,
        "fp_simd_outside_fitter": 0,
        "exclusive_insns": exclusive_insns,
        "undefined_symbols": 0,
    }
    out_bin.with_suffix(".manifest.json").write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
    return info


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--abi-version", type=int, default=3)
    ap.add_argument("--plugin-version", type=int, default=800)
    ap.add_argument("--tag", default="ZFLUT-V8.0-Z52")
    ap.add_argument("--out", type=Path, default=BUILD / "ZFLUT_V800.BIN")
    ap.add_argument("--extra-cflag", action="append", default=[])
    args = ap.parse_args()
    info = build_plugin(args.plugin_version, args.tag, args.out, args.abi_version, args.extra_cflag)
    print("PLUGIN BUILT:", json.dumps(info, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
