#!/usr/bin/env python3
"""Self-contained FAT32 directory & LFN writer for isolated ZF-QEMU virtual SD card tests.

Supports creating subdirectories (e.g. LUT\\) and writing files with arbitrary UTF-16LE
Long File Names (including CJK Chinese filenames) and collision-free 8.3 short aliases.
Never touches any stock /root/zf-qemu files.
"""
from __future__ import annotations

import struct
from pathlib import Path

ALLOWED_SHORT = set("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_$~!#%&-{}()@'`")


def _u16(b: bytes, off: int) -> int:
    return struct.unpack_from("<H", b, off)[0]


def _u32(b: bytes, off: int) -> int:
    return struct.unpack_from("<I", b, off)[0]


def _lfn_checksum(short11: bytes) -> int:
    cs = 0
    for byte in short11:
        cs = ((((cs & 1) << 7) | (cs >> 1)) + byte) & 0xFF
    return cs


def _encode_lfn(name: str, short11: bytes) -> list[bytes]:
    encoded = name.encode("utf-16-le")
    units = list(struct.unpack("<" + "H" * (len(encoded) // 2), encoded)) + [0]
    while len(units) % 13:
        units.append(0xFFFF)
    cs = _lfn_checksum(short11)
    chunks = [units[i : i + 13] for i in range(0, len(units), 13)]
    entries = []
    for idx in range(len(chunks), 0, -1):
        seq = idx | (0x40 if idx == len(chunks) else 0)
        ent = bytearray(32)
        ent[0], ent[11], ent[13] = seq, 0x0F, cs
        for off, u in zip((1, 3, 5, 7, 9), chunks[idx - 1][:5]):
            struct.pack_into("<H", ent, off, u)
        for off, u in zip((14, 16, 18, 20, 22, 24), chunks[idx - 1][5:11]):
            struct.pack_into("<H", ent, off, u)
        struct.pack_into("<H", ent, 26, 0)
        for off, u in zip((28, 30), chunks[idx - 1][11:13]):
            struct.pack_into("<H", ent, off, u)
        entries.append(bytes(ent))
    return entries


def _make_names(name: str, existing_short11: set[bytes]) -> tuple[bytes, list[bytes]]:
    stem, dot, ext = name.rpartition(".")
    if not dot:
        stem, ext = name, ""
    up_stem, up_ext = stem.upper(), ext.upper()
    is_simple = (
        bool(up_stem)
        and len(up_stem) <= 8
        and len(up_ext) <= 3
        and all(c in ALLOWED_SHORT for c in up_stem + up_ext)
        and name == name.upper()
    )
    if is_simple:
        short11 = (up_stem.ljust(8) + up_ext.ljust(3)).encode("ascii")
        if short11 not in existing_short11:
            return short11, []

    clean_stem = "".join(c for c in up_stem if c in ALLOWED_SHORT and c != "~") or "LUT"
    clean_ext = "".join(c for c in up_ext if c in ALLOWED_SHORT)[:3]
    for tail in range(1, 9999):
        suffix = f"~{tail}"
        base = clean_stem[: 8 - len(suffix)]
        short11 = ((base + suffix).ljust(8) + clean_ext.ljust(3)).encode("ascii")
        if short11 not in existing_short11:
            return short11, _encode_lfn(name, short11)
    raise RuntimeError(f"Could not allocate unique 8.3 alias for {name}")


class Fat32Image:
    def __init__(self, path: Path, read_only: bool = False) -> None:
        self.path = Path(path)
        self.read_only = bool(read_only)
        mode = "rb" if self.read_only else "r+b"
        self.f = self.path.open(mode, buffering=0)
        mbr = self.f.read(512)
        if len(mbr) != 512 or mbr[510:512] != b"\x55\xaa":
            raise ValueError("Invalid MBR")
        parts = [struct.unpack_from("<B3sB3sII", mbr, 446 + i * 16) for i in range(4)]
        fat_parts = [p for p in parts if p[2] in (0x0B, 0x0C)]
        if len(fat_parts) != 1:
            raise ValueError("Expected single FAT32 partition")
        start_sec, _ = fat_parts[0][4:]
        self.base = start_sec * 512
        self.f.seek(self.base)
        boot = self.f.read(512)
        self.bps = _u16(boot, 11)
        self.spc = boot[13]
        self.reserved = _u16(boot, 14)
        self.fat_count = boot[16]
        self.fat_sectors = _u32(boot, 36)
        self.root_cluster = _u32(boot, 44)
        self.total_sectors = _u16(boot, 19) or _u32(boot, 32)
        self.cluster_bytes = self.bps * self.spc
        self.data_sector = self.reserved + self.fat_count * self.fat_sectors
        self.cluster_count = (self.total_sectors - self.data_sector) // self.spc
        self.fat_base = self.base + self.reserved * self.bps
        self.f.seek(self.fat_base)
        self.fat = bytearray(self.f.read(self.fat_sectors * self.bps))
        self.fsinfo_sector = _u16(boot, 48)
        self.backup_boot = _u16(boot, 50)

    def close(self) -> None:
        if not self.read_only:
            self._flush_fat()
        self.f.flush()
        self.f.close()

    def __enter__(self) -> "Fat32Image":
        return self

    def __exit__(self, *args) -> None:
        self.close()

    def _cluster_off(self, cluster: int) -> int:
        return self.base + (self.data_sector + (cluster - 2) * self.spc) * self.bps

    def _fat_get(self, cluster: int) -> int:
        return _u32(self.fat, cluster * 4) & 0x0FFFFFFF

    def _fat_set(self, cluster: int, val: int) -> None:
        old = _u32(self.fat, cluster * 4)
        struct.pack_into("<I", self.fat, cluster * 4, (old & 0xF0000000) | (val & 0x0FFFFFFF))

    def _flush_fat(self) -> None:
        for i in range(self.fat_count):
            self.f.seek(self.fat_base + i * self.fat_sectors * self.bps)
            self.f.write(self.fat)

    def _alloc_clusters(self, count: int) -> list[int]:
        out = []
        for c in range(2, self.cluster_count + 2):
            if self._fat_get(c) == 0:
                out.append(c)
                if len(out) == count:
                    break
        if len(out) != count:
            raise RuntimeError("No free FAT32 clusters")
        for i, c in enumerate(out):
            self._fat_set(c, out[i + 1] if i + 1 < len(out) else 0x0FFFFFFF)
        return out

    def _dir_chain(self, start_cluster: int) -> list[int]:
        chain = []
        c = start_cluster
        while 2 <= c < 0x0FFFFFF8:
            chain.append(c)
            c = self._fat_get(c)
        return chain

    def _scan_dir(self, dir_cluster: int) -> tuple[list[int], list[tuple[int, int, bool]], set[bytes], dict[bytes, int]]:
        chain = self._dir_chain(dir_cluster)
        slots: list[tuple[int, int, bool]] = []
        existing_short11: set[bytes] = set()
        subdirs: dict[bytes, int] = {}
        for c in chain:
            self.f.seek(self._cluster_off(c))
            buf = self.f.read(self.cluster_bytes)
            for off in range(0, self.cluster_bytes, 32):
                ent = buf[off : off + 32]
                if ent[0] == 0x00 or ent[0] == 0xE5:
                    slots.append((c, off, True))
                    continue
                slots.append((c, off, False))
                if ent[11] == 0x0F or (ent[11] & 0x08):
                    continue
                s11 = ent[:11]
                existing_short11.add(s11)
                if ent[11] & 0x10:
                    clu = (_u16(ent, 20) << 16) | _u16(ent, 26)
                    subdirs[s11] = clu
        return chain, slots, existing_short11, subdirs

    def _append_dir_records(self, dir_cluster: int, records: list[bytes]) -> None:
        chain, slots, _, _ = self._scan_dir(dir_cluster)
        end_idx = max((i + 1 for i, (_, _, free) in enumerate(slots) if not free), default=0)
        avail = len(slots) - end_idx
        while avail < len(records) + 1:
            nc = self._alloc_clusters(1)[0]
            self._fat_set(chain[-1], nc)
            chain.append(nc)
            self.f.seek(self._cluster_off(nc))
            self.f.write(bytes(self.cluster_bytes))
            slots.extend((nc, off, True) for off in range(0, self.cluster_bytes, 32))
            avail += self.cluster_bytes // 32
        for (c, off, _), rec in zip(slots[end_idx : end_idx + len(records)], records):
            self.f.seek(self._cluster_off(c) + off)
            self.f.write(rec)
        nc, noff, _ = slots[end_idx + len(records)]
        self.f.seek(self._cluster_off(nc) + noff)
        self.f.write(bytes(32))

    def ensure_dir(self, name: str, parent_cluster: int | None = None) -> int:
        parent = self.root_cluster if parent_cluster is None else parent_cluster
        _, _, existing, subdirs = self._scan_dir(parent)
        s11_want = (name.upper().ljust(8) + "   ").encode("ascii")
        if s11_want in subdirs:
            return subdirs[s11_want]
        short11, lfn = _make_names(name.upper(), existing)
        clu = self._alloc_clusters(1)[0]
        # Initialize directory cluster with '.' and '..'
        init = bytearray(self.cluster_bytes)
        dot = bytearray(32)
        dot[:11], dot[11] = b".          ", 0x10
        struct.pack_into("<H", dot, 20, clu >> 16)
        struct.pack_into("<H", dot, 26, clu & 0xFFFF)
        dotdot = bytearray(32)
        dotdot[:11], dotdot[11] = b"..         ", 0x10
        p_ref = 0 if parent == self.root_cluster else parent
        struct.pack_into("<H", dotdot, 20, p_ref >> 16)
        struct.pack_into("<H", dotdot, 26, p_ref & 0xFFFF)
        init[0:32] = dot
        init[32:64] = dotdot
        self.f.seek(self._cluster_off(clu))
        self.f.write(init)

        dent = bytearray(32)
        dent[:11], dent[11] = short11, 0x10
        struct.pack_into("<H", dent, 20, clu >> 16)
        struct.pack_into("<H", dent, 26, clu & 0xFFFF)
        self._append_dir_records(parent, lfn + [bytes(dent)])
        return clu

    def add_file(self, rel_path: str, payload: bytes) -> dict:
        parts = [p for p in rel_path.replace("\\", "/").split("/") if p]
        assert parts, "Empty path"
        cur_dir = self.root_cluster
        for d in parts[:-1]:
            cur_dir = self.ensure_dir(d, cur_dir)
        fname = parts[-1]
        _, _, existing, _ = self._scan_dir(cur_dir)
        short11, lfn = _make_names(fname, existing)

        n_clu = max(1, (len(payload) + self.cluster_bytes - 1) // self.cluster_bytes)
        clusters = self._alloc_clusters(n_clu)
        for i, c in enumerate(clusters):
            chunk = payload[i * self.cluster_bytes : (i + 1) * self.cluster_bytes]
            self.f.seek(self._cluster_off(c))
            self.f.write(chunk.ljust(self.cluster_bytes, b"\0"))

        fent = bytearray(32)
        fent[:11], fent[11] = short11, 0x20
        struct.pack_into("<H", fent, 20, clusters[0] >> 16)
        struct.pack_into("<H", fent, 26, clusters[0] & 0xFFFF)
        struct.pack_into("<I", fent, 28, len(payload))
        self._append_dir_records(cur_dir, lfn + [bytes(fent)])
        short_str = f"{short11[:8].decode('ascii').rstrip()}.{short11[8:].decode('ascii').rstrip()}".rstrip(".")
        return {"path": rel_path, "short_name": short_str, "bytes": len(payload), "lfn_entries": len(lfn)}

    def _iter_dir_entries(self, dir_cluster: int):
        """Yield (name_lfn_or_short, short_str, attr, first_cluster, file_size, record_locations)."""
        pending_lfn: list[tuple[int, bytes, tuple[int, int]]] = []
        for c in self._dir_chain(dir_cluster):
            self.f.seek(self._cluster_off(c))
            buf = self.f.read(self.cluster_bytes)
            for off in range(0, self.cluster_bytes, 32):
                ent = buf[off : off + 32]
                first_b = ent[0]
                if first_b == 0x00:
                    return
                if first_b == 0xE5:
                    pending_lfn.clear()
                    continue
                attr = ent[11]
                if attr == 0x0F:
                    seq = first_b & 0x1F
                    if first_b & 0x40:
                        pending_lfn = []
                    u16_bytes = (
                        ent[1:11] + ent[14:26] + ent[28:32]
                    )
                    pending_lfn.append((seq, u16_bytes, (c, off)))
                    continue
                if attr & 0x08:
                    pending_lfn.clear()
                    continue
                stem = ent[:8].decode("ascii", errors="replace").rstrip()
                ext = ent[8:11].decode("ascii", errors="replace").rstrip()
                short_str = f"{stem}.{ext}" if ext else stem
                lfn_name = ""
                locs = [loc for _, _, loc in pending_lfn] + [(c, off)]
                if pending_lfn:
                    ordered = sorted(pending_lfn, key=lambda x: x[0])
                    raw_u16 = b"".join(chunk for _, chunk, _ in ordered)
                    units = struct.unpack("<" + "H" * (len(raw_u16) // 2), raw_u16)
                    chars = []
                    for u in units:
                        if u == 0 or u == 0xFFFF:
                            break
                        chars.append(chr(u))
                    lfn_name = "".join(chars)
                pending_lfn.clear()
                first_cluster = (_u16(ent, 20) << 16) | _u16(ent, 26)
                file_size = _u32(ent, 28)
                yield (lfn_name or short_str, short_str, attr, first_cluster, file_size, locs)

    def _find_entry(self, rel_path: str):
        parts = [p for p in rel_path.replace("\\", "/").split("/") if p]
        if not parts:
            return None
        cur_dir = self.root_cluster
        for idx, want in enumerate(parts):
            want_up = want.upper()
            matched = None
            for entry in self._iter_dir_entries(cur_dir):
                name, short_str, attr, first_cluster, file_size, locs = entry
                if name.upper() == want_up or short_str.upper() == want_up:
                    matched = entry
                    break
            if matched is None:
                return None
            if idx < len(parts) - 1:
                if not (matched[2] & 0x10):
                    return None
                cur_dir = matched[3]
            else:
                if matched[2] & 0x10:
                    return None
                return matched
        return None

    def read_file(self, rel_path: str) -> bytes | None:
        entry = self._find_entry(rel_path)
        if entry is None:
            return None
        _, _, _, first_cluster, file_size, _ = entry
        if file_size == 0 or first_cluster < 2:
            return b""
        out = bytearray()
        for c in self._dir_chain(first_cluster):
            self.f.seek(self._cluster_off(c))
            out.extend(self.f.read(self.cluster_bytes))
            if len(out) >= file_size:
                break
        return bytes(out[:file_size])

    def delete_file(self, rel_path: str) -> bool:
        deleted = False
        while True:
            entry = self._find_entry(rel_path)
            if entry is None:
                break
            _, _, _, first_cluster, _, locs = entry
            for c, off in locs:
                self.f.seek(self._cluster_off(c) + off)
                self.f.write(b"\xE5")
            if first_cluster >= 2:
                for c in self._dir_chain(first_cluster):
                    self._fat_set(c, 0)
            deleted = True
        return deleted

    def replace_file(self, rel_path: str, payload: bytes) -> dict:
        if self.read_only:
            raise PermissionError("Fat32Image opened read-only")
        self.delete_file(rel_path)
        return self.add_file(rel_path, payload)

    def list_dir(self, rel_dir: str = "") -> list[dict]:
        """List directory entries under rel_dir (empty string for root)."""
        parts = [p for p in rel_dir.replace("\\", "/").split("/") if p]
        cur_dir = self.root_cluster
        for want in parts:
            want_up = want.upper()
            next_clu = None
            for name, short_str, attr, first_cluster, _, _ in self._iter_dir_entries(cur_dir):
                if (attr & 0x10) and (name.upper() == want_up or short_str.upper() == want_up):
                    next_clu = first_cluster
                    break
            if next_clu is None or next_clu < 2:
                return []
            cur_dir = next_clu
        out: list[dict] = []
        prefix = "/".join(parts)
        for name, short_str, attr, _, file_size, _ in self._iter_dir_entries(cur_dir):
            if name in (".", ".."):
                continue
            rel_path = f"{prefix}/{name}" if prefix else name
            out.append({
                "name": name,
                "short_name": short_str,
                "is_dir": bool(attr & 0x10),
                "size": file_size,
                "rel_path": rel_path,
            })
        return out
