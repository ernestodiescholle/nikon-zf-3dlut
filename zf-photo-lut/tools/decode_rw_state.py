#!/usr/bin/env python3
"""Decode ZfLutState (ZFL2 / ZFL3) binary dump (0xa02816400) into human-readable JSON."""
from __future__ import annotations

import json
import struct
import sys
from pathlib import Path


def decode_state(data: bytes) -> dict:
    magic, version, flags, epoch = struct.unpack_from("<IIII", data, 0x00)
    rw_lock, active, gen, _, table = struct.unpack_from("<IIIIQ", data, 0x10)
    cache, owned_obj, owned_ptr = struct.unpack_from("<QQQ", data, 0x28)
    scan_att, load_rc, fd_a, fd_b = struct.unpack_from("<Iiii", data, 0x40)
    bytes_read, crc_exp, crc_act, grid = struct.unpack_from("<IIII", data, 0x50)
    h151_s, h151_o, hjpeg, hbypass = struct.unpack_from("<IIII", data, 0x60)
    hinv, inv_rc, hdedup, hgraded = struct.unpack_from("<IIII", data, 0x70)
    tot_misses, tot_pixels = struct.unpack_from("<QQ", data, 0x80)
    dedup_next, alloc_type = struct.unpack_from("<II", data, 0x90)
    dedup = []
    for i in range(8):
        y, uv, ep, w, h, _ = struct.unpack_from("<QQIIII", data, 0x98 + i * 32)
        if y or uv or ep:
            dedup.append({"slot": i, "epoch": ep, "w": w, "h": h, "y": hex(y), "uv": hex(uv)})

    res = {
        "magic": hex(magic),
        "version": version,
        "flags": hex(flags),
        "capture_epoch": epoch,
        "ctl": {"rw_lock": hex(rw_lock), "active": active, "generation": gen, "table": hex(table)},
        "cache": hex(cache),
        "owned_buf_obj": hex(owned_obj),
        "owned_buf_ptr": hex(owned_ptr),
        "alloc_type_used": hex(alloc_type),
        "card_load": {
            "scan_attempted": scan_att,
            "load_rc": load_rc,
            "open_a_fd": fd_a,
            "open_b_fd": fd_b,
            "bytes_read": bytes_read,
            "crc_expected": hex(crc_exp),
            "crc_actual": hex(crc_act),
            "loaded_grid": grid,
        },
        "counters": {
            "hits_151_still": h151_s,
            "hits_151_other": h151_o,
            "hits_jpeg_total": hjpeg,
            "hits_bypass": hbypass,
            "hits_invalid": hinv,
            "last_invalid_rc": inv_rc,
            "hits_dedup_skip": hdedup,
            "hits_graded": hgraded,
            "total_misses": tot_misses,
            "total_pixels": tot_pixels,
        },
        "dedup": dedup,
    }

    is_v3 = (magic == 0x5A464C33 or version >= 3)
    slots_off = 0x260 if is_v3 else 0x250
    max_slots = 32 if is_v3 else 6
    if len(data) >= slots_off + max_slots * 148:
        slot_cnt, act_slot, swap_cnt, lv_mode, llock, lv_busy = struct.unpack_from("<IIIIII", data, 0x198)
        lv_obj, lv_ptr, lv_py0, lv_py1 = struct.unpack_from("<QQQQ", data, 0x1B0)
        lv_pp, lv_fmt, lv_w, lv_h = struct.unpack_from("<IIII", data, 0x1D0)
        hlv_c, hlv_g, hlv_b, hlv_inv, lv_inv_rc, parse_lines = struct.unpack_from("<IIIIII", data, 0x1E0)
        lv_ly, lv_luv = struct.unpack_from("<QQ", data, 0x1F8)
        sum_bytes, picker_rows = struct.unpack_from("<II", data, 0x248)
        sum_txt = data[0x208 : 0x208 + min(sum_bytes, 64)].decode("utf-16-le", errors="replace")

        dir_info = {}
        if is_v3:
            rc_al, rc_ar, rc_bl, seen = struct.unpack_from("<iiiI", data, 0x250)
            dir_info = {
                "dir_rc_a_lut": hex(rc_al & 0xFFFFFFFF),
                "dir_rc_a_root": hex(rc_ar & 0xFFFFFFFF),
                "dir_rc_b_lut": hex(rc_bl & 0xFFFFFFFF),
                "dir_entries_seen": seen,
                "picker_row_count": picker_rows,
            }

        slots = []
        path_len = 48 if is_v3 else 44
        label_off = 52 if is_v3 else 48
        for i in range(max_slots):
            off = slots_off + i * 148
            valid, is_txt, sgrid, drv = struct.unpack_from("<BBBB", data, off)
            if valid:
                path = data[off + 4 : off + 4 + path_len].split(b"\x00", 1)[0].decode("ascii", errors="replace")
                label = data[off + label_off : off + 80].split(b"\x00", 1)[0].decode("ascii", errors="replace")
                ubytes = struct.unpack_from("<I", data, off + 144)[0]
                utxt = data[off + 80 : off + 80 + min(ubytes, 64)].decode("utf-16-le", errors="replace")
                slots.append({
                    "slot": i + 1, "type": "cube_text" if is_txt else "z8c_bin",
                    "grid": sgrid, "drive": chr(drv), "path": path, "label": label, "menu_utf16": utxt,
                })
        res["multi_lut"] = {
            "slot_count": slot_cnt,
            "active_slot": act_slot,
            "swap_count": swap_cnt,
            "lv_mode": lv_mode,
            "parse_lines": parse_lines,
            "summary": sum_txt,
            **dir_info,
            "slots": slots,
        }
        res["liveview"] = {
            "lv_buf_obj": hex(lv_obj),
            "lv_buf_ptr": hex(lv_ptr),
            "pingpong": lv_pp,
            "last_fmt": lv_fmt,
            "last_geometry": f"{lv_w}x{lv_h}",
            "last_y": hex(lv_ly),
            "last_uv": hex(lv_luv),
            "hits_calls": hlv_c,
            "hits_graded": hlv_g,
            "hits_bypass": hlv_b,
            "hits_invalid": hlv_inv,
            "last_invalid_rc": lv_inv_rc,
        }
        # V5 fields after scan_raw_count (0x14e0 + 80 + 37*8 + 37*44 + 28 = 0x1cd0)
        if version >= 4 and len(data) >= 0x1CF8:
            v5_init, spct, sc_mode, psd, ptd, fn_h, fn_d, hinp, hslut, hsstr = struct.unpack_from(
                "<IIIiiIIIII", data, 0x1CD0
            )
            sc_names = {0: "Off", 1: "Fn+Dial", 2: "REC", 3: "AE-L"}
            res["v5_controls"] = {
                "inited": v5_init,
                "strength_pct": spct,
                "shortcut_mode": sc_mode,
                "shortcut_name": sc_names.get(sc_mode, str(sc_mode)),
                "pending_slot_delta": psd,
                "pending_strength_delta": ptd,
                "fn_held_lv": fn_h,
                "fn_used_dial": fn_d,
                "hits_input_total": hinp,
                "hits_shortcut_lut": hslut,
                "hits_shortcut_strength": hsstr,
            }
    return res


if __name__ == "__main__":
    p = Path(sys.argv[1])
    print(json.dumps(decode_state(p.read_bytes()), indent=2, ensure_ascii=False))
