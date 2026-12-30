#!/usr/bin/env python3
"""Decode Route B ZfStubState (0xa02816400) and card-loaded V6 ZfPluginState (at plugin_state VA)."""
from __future__ import annotations

import json
import struct
import sys
from pathlib import Path

PROJ_TOOLS = Path(__file__).resolve().parent.parent.parent / "tools"
sys.path.insert(0, str(PROJ_TOOLS))
from decode_rw_state import decode_state as decode_v5_plugin_base


def decode_stub(data: bytes) -> dict:
    (
        magic, abi, flags, ready,
        tried, load_rc, pver, img_b, exec_b, bss_b, rcnt, crc_e, crc_a, llock,
        buf_obj, pbase, pstate, l3_o0, l3_o1, l3_v0, l3_v1,
        hlv, hmcu, hstr, hjpg, h151, _pad,
    ) = struct.unpack_from("<IIII IiIIIIIIII QQQQQQQ IIIIII", data, 0)
    loaded_path = data[0x88:0xA8].split(b"\x00", 1)[0].decode("ascii", errors="replace")
    build_tag = data[0xA8:0xC0].split(b"\x00", 1)[0].decode("ascii", errors="replace")
    ops = struct.unpack_from("<8Q", data, 0xC0)
    res = {
        "magic": hex(magic),
        "abi_version": abi,
        "flags": hex(flags),
        "plugin_ready": ready,
        "load_attempted": tried,
        "load_rc": load_rc,
        "plugin_version": pver,
        "image_bytes": img_b,
        "exec_bytes": exec_b,
        "bss_bytes": bss_b,
        "reloc_count": rcnt,
        "crc_expected": hex(crc_e),
        "crc_actual": hex(crc_a),
        "plugin_buf_obj": hex(buf_obj),
        "plugin_base": hex(pbase),
        "plugin_state": hex(pstate),
        "l3_vas": [hex(l3_v0), hex(l3_v1)],
        "loaded_path": loaded_path,
        "build_tag": build_tag,
        "stub_hits": {
            "lv": hlv, "mcu": hmcu, "str": hstr, "jpeg": hjpg, "151": h151,
        },
        "ops": {
            "on_151_start": hex(ops[0]),
            "on_jpeg_encode": hex(ops[1]),
            "on_lv_set_plane": hex(ops[2]),
            "on_raw_mcu": hex(ops[3]),
            "on_str_lookup": hex(ops[4]),
        },
    }
    if len(data) >= 0x138:
        (
            m_ttbr0, l3_pa0, l3_pa1, l1_0, l1_1, l2_0, l2_1, l3_cnt, esc, rearm, _p1,
        ) = struct.unpack_from("<QQQIIIIIIII", data, 0x100)
        res["hardening"] = {
            "mapped_ttbr0": hex(m_ttbr0),
            "l3_pas": [hex(l3_pa0), hex(l3_pa1)],
            "l1_idxs": [l1_0, l1_1],
            "l2_idxs": [l2_0, l2_1],
            "l3_count": l3_cnt,
            "escape_held": esc,
            "wx_rearm_count": rearm,
        }
        if len(data) >= 0x140:
            (str_chain_va,) = struct.unpack_from("<Q", data, 0x138)
            res["hardening"]["str_chain_va"] = hex(str_chain_va)
        if len(data) >= 0x1C0:
            (
                hlv0, hstr_all, btn0, btn1, fbtn1, dstr,
                last_open_rc, mmu_rc, diag_dumped, l2_cnt,
                dbg_alloc_obj, dbg_alloc_ptr, dbg_tcr, dbg_e1, dbg_e2,
                l2_o0, l2_o1, l2_p0, l2_p1, l2_i0, l2_i1,
                str_probe_lock, last_open_flags,
            ) = struct.unpack_from("<IIIIIIiiII QQQQQ QQQQII II", data, 0x140)
            res["v641_diag"] = {
                "hits_lv0_calls": hlv0,
                "hits_str_all": hstr_all,
                "last_raw_btn0": hex(btn0),
                "last_raw_btn1": hex(btn1),
                "first_raw_btn1": hex(fbtn1),
                "delete_streak": dstr,
                "last_open_rc": hex(last_open_rc & 0xFFFFFFFF),
                "mmu_rc": mmu_rc,
                "diag_dumped": diag_dumped,
                "l2_split_count": l2_cnt,
                "dbg_alloc_obj": hex(dbg_alloc_obj),
                "dbg_alloc_ptr": hex(dbg_alloc_ptr),
                "dbg_tcr": hex(dbg_tcr),
                "dbg_e1": hex(dbg_e1),
                "dbg_e2": hex(dbg_e2),
                "l2_pas": [hex(l2_p0), hex(l2_p1)],
                "l2_split_l1_idxs": [l2_i0, l2_i1],
                "str_probe_lock": str_probe_lock,
                "last_open_flags": hex(last_open_flags),
            }
    return res


def decode_plugin_v6(data: bytes) -> dict:
    res = decode_v5_plugin_base(data)
    if len(data) >= 0x1D68 + 48 + 32:
        (
            osd_ttl, ab_held, fn_frames, cfg_ld, cfg_rest, cfg_dirty,
            cfg_delay, cfg_saves, cfg_rc, hits_ab, hits_osd, pver,
        ) = struct.unpack_from("<IIIIIIIIiIII", data, 0x1D68)
        cfg_path = data[0x1D98 : 0x1D98 + 32].split(b"\x00", 1)[0].decode("ascii", errors="replace")
        res["v6_features"] = {
            "osd_ttl": osd_ttl,
            "ab_compare_held": ab_held,
            "fn_hold_frames": fn_frames,
            "cfg_loaded": cfg_ld,
            "cfg_restored": cfg_rest,
            "cfg_dirty": cfg_dirty,
            "cfg_save_delay": cfg_delay,
            "cfg_save_count": cfg_saves,
            "cfg_last_rc": cfg_rc,
            "hits_ab_compare": hits_ab,
            "hits_osd_drawn": hits_osd,
            "plugin_version": pver,
            "cfg_path": cfg_path,
        }
    if len(data) >= 0x1E58 + 64:
        (
            dlock, exfat_skip, freq, lv_last, lv_max, jp_last, jp_max, jpf_last, jpf_max,
        ) = struct.unpack_from("<IIQQQQQQQ", data, 0x1E58)
        to_ms = lambda c: round(c * 1000.0 / freq, 3) if freq else 0.0
        res["gate0_telemetry"] = {
            "dedup_lock": dlock,
            "exfat_nonascii_skipped": exfat_skip,
            "cntfrq_hz": freq,
            "lv_last_cycles": lv_last,
            "lv_max_cycles": lv_max,
            "lv_last_ms": to_ms(lv_last),
            "lv_max_ms": to_ms(lv_max),
            "jpeg_last_cycles": jp_last,
            "jpeg_max_cycles": jp_max,
            "jpeg_full_last_cycles": jpf_last,
            "jpeg_full_max_cycles": jpf_max,
            "jpeg_full_max_ms": to_ms(jpf_max),
        }
    if len(data) >= 0x5630:
        diag_state, diag_cnt, diag_rc, diag_bytes = struct.unpack_from("<IIiI", data, 0x55AC)
        diag_path = data[0x55BC:0x55DC].split(b"\x00", 1)[0].decode("ascii", errors="replace")
        (
            lv1_obj, lv1_ptr,
            pp0, pp1, b0, b1, h0, h1, w0, w1, hh0, hh1,
            alloc_cnt, reuse_cnt,
            ro, wr_blk, sqf, sh_def,
        ) = struct.unpack_from("<QQIIIIIIIIIIIIIIII", data, 0x55E0)
        res["v63_hardening"] = {
            "diag_export_state": diag_state,
            "diag_export_count": diag_cnt,
            "diag_last_rc": diag_rc,
            "diag_last_bytes": diag_bytes,
            "diag_path": diag_path,
            "lv_buf1_obj": hex(lv1_obj),
            "lv_buf1_ptr": hex(lv1_ptr),
            "lv_unit_pingpong": [pp0, pp1],
            "lv_unit_busy": [b0, b1],
            "lv_unit_hits": [h0, h1],
            "lv_unit_w": [w0, w1],
            "lv_unit_h": [hh0, hh1],
            "lut_alloc_count": alloc_cnt,
            "lut_inplace_reuse_count": reuse_cnt,
            "cfg_readonly": ro,
            "cfg_write_blocked_count": wr_blk,
            "shutter_quiet_frames": sqf,
            "cfg_shutter_defer_count": sh_def,
        }
        if "v6_features" in res:
            res["v6_features"]["readonly"] = ro
            res["v6_features"]["cfg_write_blocked_count"] = wr_blk
            res["v6_features"]["cfg_shutter_defer_count"] = sh_def
        if "liveview" in res:
            res["liveview"]["lv_buf1_ptr"] = hex(lv1_ptr)
    if len(data) >= 0x6548:
        orig_ref_va, orig_cnt, pid_used, is_zfm, _pv64 = struct.unpack_from("<QIIII", data, 0x6530)
        res["v64_edition"] = {
            "orig_photo_refresh_va": hex(orig_ref_va),
            "orig_photo_row_count": orig_cnt,
            "picker_pid_used": hex(pid_used),
            "edition_is_zfmods": is_zfm,
        }
    return res


if __name__ == "__main__":
    p = Path(sys.argv[1])
    mode = sys.argv[2] if len(sys.argv) > 2 else "stub"
    fn = decode_stub if mode == "stub" else decode_plugin_v6
    print(json.dumps(fn(p.read_bytes()), indent=2, ensure_ascii=False))
