#!/usr/bin/env python3
"""Self-contained Microsoft exFAT virtual SD card creator & reader/writer.

Zero external tools or kernel mounts required! Generates spec-exact MBR + 12-sector
Main/Backup Boot Regions + Allocation Bitmap + Up-case Table + Root Directory so
Nikon Zf C3.01's native exFAT driver mounts, enumerates UTF-16LE Long File Names
(without 8.3 short aliases), reads, and writes cleanly inside isolated ZF-QEMU.
"""
from __future__ import annotations

import struct
from pathlib import Path

BPS = 512
BPS_SHIFT = 9
SPC_SHIFT = 6  # 64 sectors/cluster = 32 KiB clusters
SPC = 1 << SPC_SHIFT
CLUSTER_BYTES = BPS * SPC
PART_START_LBA = 2048
FAT_OFFSET = 24
FAT_LENGTH = 1024  # Supports up to ~131k clusters (~4 GiB+)
CLUSTER_HEAP_OFFSET = FAT_OFFSET + FAT_LENGTH  # 1048
ROOT_CLUSTER = 4
BITMAP_CLUSTER = 2
UPCASE_CLUSTER = 3
FAT_EOC = 0xFFFFFFFF


def _boot_checksum(region_11_sectors: bytes) -> int:
    """Exact exFAT BootChecksum over sectors 0..10 (5632 B), skipping offsets 106, 107, 112."""
    assert len(region_11_sectors) == 11 * BPS
    cs = 0
    for idx, b in enumerate(region_11_sectors):
        if idx in (106, 107, 112):
            continue
        cs = (((cs & 1) << 31) | (cs >> 1)) + b
        cs &= 0xFFFFFFFF
    return cs


def _table_checksum(data: bytes) -> int:
    cs = 0
    for b in data:
        cs = (((cs & 1) << 31) | (cs >> 1)) + b
        cs &= 0xFFFFFFFF
    return cs


def _entry_set_checksum(raw_entries: bytes) -> int:
    """Exact exFAT 16-bit SetChecksum skipping bytes 2 and 3 of the primary entry (0x85)."""
    cs = 0
    for idx, b in enumerate(raw_entries):
        if idx in (2, 3):
            continue
        cs = (((cs & 1) << 15) | (cs >> 1)) + b
        cs &= 0xFFFF
    return cs


def _upcase_char(ch: int) -> int:
    if 0x61 <= ch <= 0x7A:
        return ch - 0x20
    if 0xE0 <= ch <= 0xFE and ch != 0xF7:
        return ch - 0x20
    return ch


def _name_hash(name: str) -> int:
    h = 0
    for ch in name:
        up = _upcase_char(ord(ch))
        lo = up & 0xFF
        hi = (up >> 8) & 0xFF
        h = (((h & 1) << 15) | (h >> 1)) + lo
        h &= 0xFFFF
        h = (((h & 1) << 15) | (h >> 1)) + hi
        h &= 0xFFFF
    return h


def _build_upcase_table() -> bytes:
    """Compact spec-compliant exFAT up-case table (0x0000..0xFFFF via 0xFFFF run)."""
    words: list[int] = [_upcase_char(i) for i in range(0x100)]
    words.extend([0xFFFF, 0xFF00])
    return struct.pack(f"<{len(words)}H", *words)


def _encode_dir_entry_set(name: str, attrib: int, first_cluster: int, data_len: int) -> bytes:
    name_u16 = name.encode("utf-16-le")
    char_cnt = len(name_u16) // 2
    n_name_ents = (char_cnt + 14) // 15
    secondary_cnt = 1 + n_name_ents

    e85 = bytearray(32)
    e85[0] = 0x85
    e85[1] = secondary_cnt
    struct.pack_into("<H", e85, 4, attrib)

    ec0 = bytearray(32)
    ec0[0] = 0xC0
    ec0[1] = 0x01  # AllocationPossible=1, NoFatChain=0
    ec0[3] = char_cnt
    struct.pack_into("<H", ec0, 4, _name_hash(name))
    struct.pack_into("<Q", ec0, 8, data_len)
    struct.pack_into("<I", ec0, 20, first_cluster if data_len > 0 else 0)
    struct.pack_into("<Q", ec0, 24, data_len)

    name_ents = bytearray()
    for i in range(n_name_ents):
        ec1 = bytearray(32)
        ec1[0] = 0xC1
        chunk = name_u16[i * 30 : (i + 1) * 30]
        ec1[2 : 2 + len(chunk)] = chunk
        name_ents.extend(ec1)

    raw = bytes(e85) + bytes(ec0) + bytes(name_ents)
    chk = _entry_set_checksum(raw)
    e85_mut = bytearray(raw)
    struct.pack_into("<H", e85_mut, 2, chk)
    return bytes(e85_mut)


def create_exfat_card(path: Path, size: int = 4 * 1024**3, volume_label: str = "ZF_EXFT") -> None:
    """Create a sparse MBR + exFAT image formatted cleanly for Nikon Zf C3.01."""
    path = Path(path)
    total_lbas = size // BPS
    vol_len = total_lbas - PART_START_LBA
    cluster_count = (vol_len - CLUSTER_HEAP_OFFSET) // SPC
    assert cluster_count >= 16 and cluster_count * 4 <= FAT_LENGTH * BPS

    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(".exfat.tmp")
    if tmp.exists():
        tmp.unlink()

    with tmp.open("xb") as f:
        f.truncate(size)

        # MBR partition 0: type 0x07 (exFAT/NTFS)
        mbr = bytearray(BPS)
        struct.pack_into("<B3sB3sII", mbr, 446, 0x00, b"\xfe\xff\xff", 0x07, b"\xfe\xff\xff", PART_START_LBA, vol_len)
        mbr[510:512] = b"\x55\xaa"
        f.write(mbr)

        # Main Boot Region (12 sectors: 0=Boot, 1..8=Extended Boot, 9=OEM, 10=Reserved, 11=Checksum)
        boot = bytearray(BPS)
        boot[0:3] = b"\xeb\x76\x90"
        boot[3:11] = b"EXFAT   "
        struct.pack_into("<QQ", boot, 64, PART_START_LBA, vol_len)
        struct.pack_into("<IIIIII", boot, 80, FAT_OFFSET, FAT_LENGTH, CLUSTER_HEAP_OFFSET, cluster_count, ROOT_CLUSTER, 0x5AF000E7)
        struct.pack_into("<HH", boot, 104, 0x0100, 0x0000)
        struct.pack_into("<BBBBB", boot, 108, BPS_SHIFT, SPC_SHIFT, 1, 0x80, 0)
        boot[510:512] = b"\x55\xaa"

        region11 = bytearray()
        region11.extend(boot)
        for _ in range(8):
            ext = bytearray(BPS)
            ext[508:512] = b"\x00\x00\x55\xaa"
            region11.extend(ext)
        region11.extend(bytes(BPS))  # sector 9: OEM parameters
        region11.extend(bytes(BPS))  # sector 10: Reserved

        cs = _boot_checksum(bytes(region11))
        cs_sec = struct.pack("<I", cs) * (BPS // 4)
        region12 = bytes(region11) + cs_sec
        assert len(region12) == 12 * BPS

        part_off = PART_START_LBA * BPS
        f.seek(part_off)
        f.write(region12)
        f.write(region12)  # Backup boot region at sector 12..23

        # FAT table (single FAT)
        fat = bytearray(FAT_LENGTH * BPS)
        struct.pack_into("<I", fat, 0, 0xFFFFFFF8)
        struct.pack_into("<I", fat, 4, 0xFFFFFFFF)
        struct.pack_into("<I", fat, BITMAP_CLUSTER * 4, FAT_EOC)
        struct.pack_into("<I", fat, UPCASE_CLUSTER * 4, FAT_EOC)
        struct.pack_into("<I", fat, ROOT_CLUSTER * 4, FAT_EOC)
        f.seek(part_off + FAT_OFFSET * BPS)
        f.write(fat)

        heap_off = part_off + CLUSTER_HEAP_OFFSET * BPS

        # Cluster 2: Allocation Bitmap (bits 0, 1, 2 -> clusters 2, 3, 4 allocated)
        bitmap_len = (cluster_count + 7) // 8
        bitmap_clu_cnt = (bitmap_len + CLUSTER_BYTES - 1) // CLUSTER_BYTES
        assert bitmap_clu_cnt == 1, f"Unexpected bitmap clusters: {bitmap_clu_cnt}"
        bm = bytearray(CLUSTER_BYTES)
        bm[0] = 0x07
        f.seek(heap_off + (BITMAP_CLUSTER - 2) * CLUSTER_BYTES)
        f.write(bm)

        # Cluster 3: Up-case Table
        upcase = _build_upcase_table()
        upcase_chk = _table_checksum(upcase)
        f.seek(heap_off + (UPCASE_CLUSTER - 2) * CLUSTER_BYTES)
        f.write(upcase.ljust(CLUSTER_BYTES, b"\x00"))

        # Cluster 4: Root Directory (Volume Label + Allocation Bitmap + Up-case Table)
        root_dir = bytearray(CLUSTER_BYTES)
        lbl_u16 = volume_label[:11].encode("utf-16-le")
        e83 = bytearray(32)
        e83[0] = 0x83
        e83[1] = len(lbl_u16) // 2
        e83[2 : 2 + len(lbl_u16)] = lbl_u16
        root_dir[0:32] = e83

        e81 = bytearray(32)
        e81[0] = 0x81
        e81[1] = 0x00  # first bitmap
        struct.pack_into("<I", e81, 20, BITMAP_CLUSTER)
        struct.pack_into("<Q", e81, 24, bitmap_len)
        root_dir[32:64] = e81

        e82 = bytearray(32)
        e82[0] = 0x82
        struct.pack_into("<I", e82, 4, upcase_chk)
        struct.pack_into("<I", e82, 20, UPCASE_CLUSTER)
        struct.pack_into("<Q", e82, 24, len(upcase))
        root_dir[64:96] = e82

        f.seek(heap_off + (ROOT_CLUSTER - 2) * CLUSTER_BYTES)
        f.write(root_dir)

    tmp.replace(path)


class ExFatImage:
    def __init__(self, path: Path, read_only: bool = False) -> None:
        self.path = Path(path)
        self.read_only = bool(read_only)
        self.f = self.path.open("rb" if self.read_only else "r+b", buffering=0)
        mbr = self.f.read(BPS)
        if len(mbr) != BPS or mbr[510:512] != b"\x55\xaa":
            raise ValueError("Invalid MBR")
        parts = [struct.unpack_from("<B3sB3sII", mbr, 446 + i * 16) for i in range(4)]
        ex_parts = [p for p in parts if p[2] == 0x07]
        if len(ex_parts) != 1:
            raise ValueError(f"Expected single exFAT partition (0x07), got {[hex(p[2]) for p in parts]}")
        start_lba = ex_parts[0][4]
        self.part_off = start_lba * BPS
        self.f.seek(self.part_off)
        boot = self.f.read(BPS)
        if boot[3:11] != b"EXFAT   ":
            raise ValueError("Not an exFAT boot sector")
        self.fat_offset = struct.unpack_from("<I", boot, 80)[0]
        self.fat_length = struct.unpack_from("<I", boot, 84)[0]
        self.heap_offset = struct.unpack_from("<I", boot, 88)[0]
        self.cluster_count = struct.unpack_from("<I", boot, 92)[0]
        self.root_cluster = struct.unpack_from("<I", boot, 96)[0]
        bps = 1 << boot[108]
        spc = 1 << boot[109]
        self.bps = bps
        self.cluster_bytes = bps * spc
        self.fat_off_bytes = self.part_off + self.fat_offset * bps
        self.heap_off_bytes = self.part_off + self.heap_offset * bps
        self.f.seek(self.fat_off_bytes)
        self.fat = bytearray(self.f.read(self.fat_length * bps))

        # Locate Allocation Bitmap cluster & length from root directory
        self.bm_cluster = BITMAP_CLUSTER
        self.bm_bytes_len = (self.cluster_count + 7) // 8
        self.f.seek(self._clu_off(self.root_cluster))
        root_buf = self.f.read(self.cluster_bytes)
        for off in range(0, len(root_buf), 32):
            if root_buf[off] == 0x81:
                self.bm_cluster = struct.unpack_from("<I", root_buf, off + 20)[0]
                self.bm_bytes_len = struct.unpack_from("<Q", root_buf, off + 24)[0]
                break
        self.f.seek(self._clu_off(self.bm_cluster))
        self.bitmap = bytearray(self.f.read(self.bm_bytes_len))
        self._dirty = False

    def close(self) -> None:
        if not self.read_only and self._dirty:
            self.f.seek(self.fat_off_bytes)
            self.f.write(self.fat)
            self.f.seek(self._clu_off(self.bm_cluster))
            self.f.write(self.bitmap)
        self.f.flush()
        self.f.close()

    def __enter__(self) -> "ExFatImage":
        return self

    def __exit__(self, *args) -> None:
        self.close()

    def _clu_off(self, cluster: int) -> int:
        return self.heap_off_bytes + (cluster - 2) * self.cluster_bytes

    def _fat_get(self, cluster: int) -> int:
        return struct.unpack_from("<I", self.fat, cluster * 4)[0]

    def _fat_set(self, cluster: int, val: int) -> None:
        struct.pack_into("<I", self.fat, cluster * 4, val)
        self._dirty = True

    def _bm_get(self, cluster: int) -> bool:
        idx = cluster - 2
        return bool(self.bitmap[idx >> 3] & (1 << (idx & 7)))

    def _bm_set(self, cluster: int, used: bool) -> None:
        idx = cluster - 2
        if used:
            self.bitmap[idx >> 3] |= (1 << (idx & 7))
        else:
            self.bitmap[idx >> 3] &= ~(1 << (idx & 7))
        self._dirty = True

    def _alloc_clusters(self, count: int) -> list[int]:
        out: list[int] = []
        for c in range(2, self.cluster_count + 2):
            if not self._bm_get(c):
                self._bm_set(c, True)
                out.append(c)
                if len(out) == count:
                    break
        if len(out) != count:
            raise RuntimeError("No free exFAT clusters")
        for i, c in enumerate(out):
            self._fat_set(c, out[i + 1] if i + 1 < len(out) else FAT_EOC)
        return out

    def _chain(self, start_cluster: int, data_len: int = 0, no_fat_chain: bool = False) -> list[int]:
        if start_cluster < 2:
            return []
        if no_fat_chain:
            n = max(1, (data_len + self.cluster_bytes - 1) // self.cluster_bytes) if data_len > 0 else 1
            return list(range(start_cluster, start_cluster + n))
        out: list[int] = []
        c = start_cluster
        while 2 <= c < 0xFFFFFFF7:
            out.append(c)
            c = self._fat_get(c)
            if len(out) > self.cluster_count:
                break
        return out

    def _iter_dir(self, dir_cluster: int, no_fat_chain: bool = False, data_len: int = 0):
        """Yield (name, attrib, first_cluster, data_len, no_fat_chain) for active entries."""
        buf = bytearray()
        for c in self._chain(dir_cluster, data_len=data_len, no_fat_chain=no_fat_chain):
            self.f.seek(self._clu_off(c))
            buf.extend(self.f.read(self.cluster_bytes))
        n_ents = len(buf) // 32
        i = 0
        while i < n_ents:
            ent = buf[i * 32 : (i + 1) * 32]
            etype = ent[0]
            if etype == 0x00:
                return
            if etype == 0x85:
                sec_cnt = ent[1]
                attrib = struct.unpack_from("<H", ent, 4)[0]
                if i + sec_cnt < n_ents:
                    ec0 = buf[(i + 1) * 32 : (i + 2) * 32]
                    if ec0[0] == 0xC0:
                        gflags = ec0[1]
                        nfc = bool(gflags & 0x02)
                        name_len = ec0[3]
                        fclu = struct.unpack_from("<I", ec0, 20)[0]
                        dlen = struct.unpack_from("<Q", ec0, 24)[0]
                        name_raw = bytearray()
                        for k in range(2, sec_cnt + 1):
                            ec1 = buf[(i + k) * 32 : (i + k + 1) * 32]
                            if ec1[0] == 0xC1:
                                name_raw.extend(ec1[2:32])
                        name = bytes(name_raw[: name_len * 2]).decode("utf-16-le", errors="replace")
                        yield (name, attrib, fclu, dlen, nfc)
                i += sec_cnt + 1
                continue
            i += 1

    def _append_dir_set(self, dir_cluster: int, entry_set: bytes) -> None:
        assert len(entry_set) % 32 == 0
        need_slots = len(entry_set) // 32
        chain = self._chain(dir_cluster)
        # Find contiguous free (0x00/0x05..0x7F deleted) tail at end of directory
        last_used = -1
        total_slots = len(chain) * (self.cluster_bytes // 32)
        slots_per_clu = self.cluster_bytes // 32
        for ci, c in enumerate(chain):
            self.f.seek(self._clu_off(c))
            buf = self.f.read(self.cluster_bytes)
            for s in range(slots_per_clu):
                etype = buf[s * 32]
                if etype != 0x00:
                    last_used = ci * slots_per_clu + s
        start_slot = last_used + 1
        while start_slot + need_slots > total_slots:
            nc = self._alloc_clusters(1)[0]
            self._fat_set(chain[-1], nc)
            chain.append(nc)
            self.f.seek(self._clu_off(nc))
            self.f.write(bytes(self.cluster_bytes))
            total_slots += slots_per_clu
        for k in range(need_slots):
            abs_s = start_slot + k
            ci = abs_s // slots_per_clu
            s = abs_s % slots_per_clu
            self.f.seek(self._clu_off(chain[ci]) + s * 32)
            self.f.write(entry_set[k * 32 : (k + 1) * 32])

    def ensure_dir(self, name: str, parent_cluster: int | None = None) -> int:
        parent = self.root_cluster if parent_cluster is None else parent_cluster
        want_up = name.upper()
        for nm, attr, fclu, _, _ in self._iter_dir(parent):
            if (attr & 0x10) and nm.upper() == want_up:
                return fclu
        clu = self._alloc_clusters(1)[0]
        self.f.seek(self._clu_off(clu))
        self.f.write(bytes(self.cluster_bytes))
        eset = _encode_dir_entry_set(name, 0x10, clu, self.cluster_bytes)
        self._append_dir_set(parent, eset)
        return clu

    def add_file(self, rel_path: str, payload: bytes) -> dict:
        if self.read_only:
            raise PermissionError("ExFatImage opened read-only")
        parts = [p for p in rel_path.replace("\\", "/").split("/") if p]
        assert parts, "Empty path"
        cur_dir = self.root_cluster
        for d in parts[:-1]:
            cur_dir = self.ensure_dir(d, cur_dir)
        fname = parts[-1]
        if len(payload) > 0:
            n_clu = (len(payload) + self.cluster_bytes - 1) // self.cluster_bytes
            clusters = self._alloc_clusters(n_clu)
            for i, c in enumerate(clusters):
                chunk = payload[i * self.cluster_bytes : (i + 1) * self.cluster_bytes]
                self.f.seek(self._clu_off(c))
                self.f.write(chunk.ljust(self.cluster_bytes, b"\x00"))
            fclu = clusters[0]
        else:
            fclu = 0
        eset = _encode_dir_entry_set(fname, 0x20, fclu, len(payload))
        self._append_dir_set(cur_dir, eset)
        return {"path": rel_path, "bytes": len(payload), "first_cluster": fclu}

    def list_dir(self, rel_dir: str = "") -> list[dict]:
        parts = [p for p in rel_dir.replace("\\", "/").split("/") if p]
        cur_clu = self.root_cluster
        cur_nfc = False
        cur_len = 0
        for want in parts:
            want_up = want.upper()
            nxt = None
            for nm, attr, fclu, dlen, nfc in self._iter_dir(cur_clu, no_fat_chain=cur_nfc, data_len=cur_len):
                if (attr & 0x10) and nm.upper() == want_up:
                    nxt = (fclu, nfc, dlen)
                    break
            if nxt is None:
                return []
            cur_clu, cur_nfc, cur_len = nxt
        prefix = "/".join(parts)
        out = []
        for nm, attr, fclu, dlen, nfc in self._iter_dir(cur_clu, no_fat_chain=cur_nfc, data_len=cur_len):
            out.append({
                "name": nm,
                "is_dir": bool(attr & 0x10),
                "size": dlen,
                "rel_path": f"{prefix}/{nm}" if prefix else nm,
                "no_fat_chain": nfc,
            })
        return out

    def read_file(self, rel_path: str) -> bytes | None:
        parts = [p for p in rel_path.replace("\\", "/").split("/") if p]
        if not parts:
            return None
        cur_clu = self.root_cluster
        cur_nfc = False
        cur_len = 0
        for idx, want in enumerate(parts):
            want_up = want.upper()
            matched = None
            for nm, attr, fclu, dlen, nfc in self._iter_dir(cur_clu, no_fat_chain=cur_nfc, data_len=cur_len):
                if nm.upper() == want_up:
                    matched = (nm, attr, fclu, dlen, nfc)
                    break
            if matched is None:
                return None
            _, attr, fclu, dlen, nfc = matched
            if idx < len(parts) - 1:
                if not (attr & 0x10):
                    return None
                cur_clu, cur_nfc, cur_len = fclu, nfc, dlen
            else:
                if attr & 0x10:
                    return None
                if dlen == 0 or fclu < 2:
                    return b""
                out = bytearray()
                for c in self._chain(fclu, data_len=dlen, no_fat_chain=nfc):
                    self.f.seek(self._clu_off(c))
                    out.extend(self.f.read(self.cluster_bytes))
                    if len(out) >= dlen:
                        break
                return bytes(out[:dlen])
        return None
