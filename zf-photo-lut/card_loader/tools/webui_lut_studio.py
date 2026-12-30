#!/usr/bin/env python3
"""WebUI LUT Studio companion module for launch_route_b_webui.py (zero upstream edits).

Provides:
  - Multipart form parser supporting text fields + multi-file binary uploads
  - On-demand real-photo quality comparator runner (wrapping tools/compare_lut_quality.py)
  - Sleek Nikon-Zf-themed HTML/CSS/JS studio panel with 3 tabs:
      1) Real-Photo Quality Lab (Float64 vs Zf BT.601 NV16 + 10x error map)
      2) .cube / .z8c Preflight Validator & Virtual SD Card Slot Manager
      3) Live DRAM Telemetry & SD Card ZFLUT.LOG Inspector
"""
from __future__ import annotations

from datetime import datetime
from email import policy
from email.parser import BytesParser
from pathlib import Path
import re
import sys
import tempfile
import time

from PIL import Image, ImageOps

PROJ = Path(__file__).resolve().parent.parent.parent
if str(PROJ / "tools") not in sys.path:
    sys.path.insert(0, str(PROJ / "tools"))

import compare_lut_quality as clq
from cube_convert import convert_cube_bytes
from cube_preflight import preflight_cube_bytes


def parse_multipart_form(
    headers,
    rfile,
    max_bytes: int = 40 * 1024 * 1024,
) -> tuple[dict[str, str], dict[str, list[tuple[str, bytes]]]]:
    """Parse multipart/form-data into (text_fields, files_by_field)."""
    length = int(headers.get("Content-Length", "0"))
    if length <= 0 or length > max_bytes:
        raise ValueError(f"上传请求大小不合法 ({length} B)")
    ctype = headers.get("Content-Type", "")
    if "multipart/form-data" not in ctype.lower():
        raise ValueError("需要 multipart/form-data 表单")
    body = rfile.read(length)
    msg = BytesParser(policy=policy.default).parsebytes(
        b"Content-Type: " + ctype.encode("utf-8", errors="ignore") + b"\r\n\r\n" + body
    )
    fields: dict[str, str] = {}
    files: dict[str, list[tuple[str, bytes]]] = {}
    for part in msg.iter_parts():
        if part.get_content_disposition() != "form-data":
            continue
        name = part.get_param("name", header="content-disposition") or ""
        fname = part.get_filename()
        if fname is not None:
            payload = part.get_payload(decode=True) or b""
            files.setdefault(name, []).append((fname, payload))
        else:
            raw_field = part.get_payload(decode=True)
            if raw_field is None:
                fields[name] = str(part.get_content()).strip()
            else:
                fields[name] = raw_field.decode("utf-8", errors="replace").strip()
    return fields, files


def _slug(s: str) -> str:
    clean = re.sub(r"[^A-Za-z0-9_-]+", "_", s).strip("_-")
    return clean[:24] or "lut"


def _prune_outputs(out_dir: Path, keep: int = 20) -> None:
    pngs = sorted(out_dir.glob("cmp_*.png"), key=lambda p: p.stat().st_mtime, reverse=True)
    for old in pngs[keep:]:
        try:
            old.unlink()
        except OSError:
            pass


def run_studio_quality_compare(
    photo_bytes: bytes | None,
    photo_name: str,
    photo_source: str,
    cube_bytes: bytes,
    cube_name: str,
    strength: int,
    studio_dir: Path,
    captures_dir: Path,
) -> dict:
    """Run exact Float64 vs Zf integer BT.601 NV16 comparison and save 2x2 PNG sheet."""
    out_dir = studio_dir / "outputs"
    out_dir.mkdir(parents=True, exist_ok=True)
    strength = max(0, min(100, int(strength)))

    with tempfile.TemporaryDirectory(prefix="zf_studio_") as td:
        tdir = Path(td)
        if photo_source == "upload":
            if not photo_bytes:
                raise ValueError("请选择要上传对比的实拍照片（JPG / PNG）")
            in_raw = tdir / "upload_in"
            in_raw.write_bytes(photo_bytes)
            with Image.open(in_raw) as im:
                im = ImageOps.exif_transpose(im).convert("RGB")
                # Cap extremely large inputs cleanly so web request stays snappy
                if max(im.size) > 6144:
                    im.thumbnail((6144, 6144), Image.Resampling.LANCZOS)
                src_png = tdir / "src.png"
                im.save(src_png)
            disp_photo = photo_name or "上传照片"
        elif photo_source == "latest_capture" or photo_source.startswith("capture:"):
            if photo_source.startswith("capture:"):
                cname = Path(photo_source.split(":", 1)[1]).name
                cand = captures_dir / cname
            else:
                jpgs = sorted(captures_dir.glob("*.jpg"), key=lambda p: p.stat().st_mtime, reverse=True)
                cand = jpgs[0] if jpgs else None
            if cand is None or not cand.is_file():
                raise ValueError("尚未找到 24MP 模拟成片，请先拍一张或选择校准色卡 / 上传实拍图")
            src_png = cand
            disp_photo = cand.name
        else:
            src_png = studio_dir / "studio_test_scene.png"
            if not src_png.is_file():
                clq.generate_studio_scene(src_png)
            disp_photo = "Studio Calibration Scene (1280x800)"

        cube_pf = preflight_cube_bytes(cube_name, cube_bytes)
        resampled_from_grid = 0
        if cube_pf.get("needs_downsample") and cube_pf.get("format") == "cube_text":
            resampled_from_grid = int(cube_pf["grid"])
            cube_bytes, _ = convert_cube_bytes(cube_bytes, target_grid=33, output_format="cube")

        cube_file = tdir / "lut.cube"
        cube_file.write_bytes(cube_bytes)

        stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
        out_name = f"cmp_{stamp}_{_slug(Path(cube_name).stem)}_{strength}pct_{int(time.time()*1000)%1000}.png"
        out_png = out_dir / out_name
        ds_tag = f" ({resampled_from_grid}³→33³)" if resampled_from_grid else ""
        title = f"{disp_photo}  +  {Path(cube_name).name}{ds_tag} @ {strength}%"
        metrics = clq.run_case(title, src_png, cube_file, strength, out_png)
        _prune_outputs(out_dir, keep=20)

    return {
        "ok": True,
        "output_filename": out_name,
        "output_url": f"/api/lut-studio/output/{out_name}",
        "download_url": f"/api/lut-studio/output/{out_name}?download=1",
        "photo_label": disp_photo,
        "cube_name": Path(cube_name).name,
        "strength_pct": strength,
        "resampled_from_grid": resampled_from_grid,
        "metrics": metrics,
    }


STUB_LOAD_RC_DESC: dict[int, str] = {
    0: "插件加载并初始化成功",
    -1: "未在 A:\\LUT\\、B:\\LUT\\、A:\\、B:\\ 找到 ZFLUT.BIN",
    -2: "文件头读取失败、魔数不是 ZFLMOD01 或 abi_version != 1",
    -3: "镜像/代码/重定位参数非法或超过 256 KiB",
    -4: "ZF_BUF_ALLOC 分配插件或重定位缓冲失败",
    -5: "ZFLUT.BIN 读取失败或被截断",
    -6: "IEEE CRC-32 校验失败（插件已损坏，已安全释放）",
    -7: "mmu_map_exec_wx() L2→L3 硬件 W^X 映射失败",
    -8: "zf_plugin_init() 返回非零",
    -99: "启动时按住了 DELETE 物理逃生键（已进入原厂 49 行菜单）",
}

PLUGIN_LOAD_RC_DESC: dict[int, str] = {
    0: "LUT 加载或关闭成功",
    -10: "槽位越界或 ZF_FILE_OPEN 失败",
    -11: ".z8c 文件头读取不足",
    -12: ".z8c 魔数/版本/长度不匹配",
    -13: "ZF_BUF_ALLOC (4.21 MiB) 分配失败",
    -14: ".z8c 数据体读取截断",
    -15: ".z8c IEEE CRC-32 校验失败",
    -16: ".z8c z8_cube_finish 校验失败",
    -17: "z8_ctl_publish 原子发布失败",
    -21: ".cube 读取 I/O 错误",
    -22: ".cube 超过 4 MiB 上限",
    -23: "z8_cube_line 解析失败",
    -24: ".cube 数据行长度 >= 128 字符",
    -25: ".cube z8_cube_finish 校验失败",
}


def parse_zflut_log_text(text: str) -> dict[str, str]:
    kv: dict[str, str] = {}
    for line in text.splitlines():
        s = line.strip()
        if not s or s.startswith("#") or "=" not in s:
            continue
        k, v = s.split("=", 1)
        kv[k.strip().upper()] = v.strip()
    return kv


def _to_int(val: str | None, default: int = 0) -> int:
    if val is None or val == "":
        return default
    try:
        return int(str(val).strip(), 0)
    except ValueError:
        try:
            return int(float(str(val).strip()))
        except ValueError:
            return default


def analyze_zflut_diag(
    kv: dict[str, str],
    stub: dict | None = None,
    plugin: dict | None = None,
) -> dict:
    """Automatic health check for ZFLUT.LOG / live DRAM telemetry."""
    checks: list[dict[str, str]] = []

    def add(key: str, label: str, level: str, value: str, message: str) -> None:
        checks.append({
            "key": key,
            "label": label,
            "level": level,
            "value": value,
            "message": message,
        })

    upper_kv = {str(k).upper(): str(v) for k, v in (kv or {}).items()}
    if not upper_kv and not stub:
        return {
            "overall": "warn",
            "summary": "暂无诊断数据，请先启动模拟器或上传本地 ZFLUT.LOG。",
            "checks": [],
        }

    # 1. 插件加载与逃生状态
    diag_ok = upper_kv.get("ZFLUT_DIAG", "") == "1"
    esc = _to_int(upper_kv.get("ESC"), (stub or {}).get("hardening", {}).get("escape_held", 0))
    load_rc_raw = upper_kv.get("LOAD_RC")
    if load_rc_raw is not None:
        load_rc = _to_int(load_rc_raw, 0)
    elif stub is not None and "load_rc" in stub:
        load_rc = _to_int(str(stub.get("load_rc")), 0)
    else:
        load_rc = 0
    ready = (stub or {}).get("plugin_ready", 1 if diag_ok else 0)
    if esc != 0 or load_rc == -99:
        add("load", "插件加载与逃生", "warn", f"ESC={esc}, load_rc={load_rc}", STUB_LOAD_RC_DESC.get(-99, "已触发逃生"))
    elif load_rc != 0:
        desc = STUB_LOAD_RC_DESC.get(load_rc) or PLUGIN_LOAD_RC_DESC.get(load_rc) or "未知错误码"
        add("load", "插件加载与逃生", "error", f"load_rc={load_rc}", desc)
    elif diag_ok or ready == 1:
        add("load", "插件加载与逃生", "ok", f"READY ({upper_kv.get('BUILD', (stub or {}).get('build_tag', 'OK'))})", "插件已就绪，未触发物理逃生。")
    else:
        add("load", "插件加载与逃生", "warn", f"ZFLUT_DIAG={upper_kv.get('ZFLUT_DIAG', '-')}", "未检测到有效 ZFLUT_DIAG=1 标志或插件尚未就绪。")

    # 2. 硬件 W^X 与休眠自愈
    ttbr0 = upper_kv.get("MMU_TTBR0") or (stub or {}).get("hardening", {}).get("mapped_ttbr0", "0x0")
    l3_cnt = _to_int(upper_kv.get("L3_CNT"), (stub or {}).get("hardening", {}).get("l3_count", 0))
    wx_rearm = _to_int(upper_kv.get("WX_REARM"), (stub or {}).get("hardening", {}).get("wx_rearm_count", 0))
    if ttbr0 in ("", "0x0") and l3_cnt == 0:
        add("wx", "硬件 W^X 页表", "warn", f"TTBR0={ttbr0}, L3={l3_cnt}", "未记录到 4 KiB L3 W^X 映射信息。")
    elif wx_rearm > 0:
        add("wx", "硬件 W^X 页表", "ok", f"L3={l3_cnt}, WX_REARM={wx_rearm}", f"检测到 {wx_rearm} 次页表重置后已自动重 arm 自愈。")
    else:
        add("wx", "硬件 W^X 页表", "ok", f"L3={l3_cnt}, WX_REARM=0", f"TTBR0={ttbr0}，W^X 页表稳定有效。")

    # 3. 多核并发锁
    dedup_lock = _to_int(upper_kv.get("DEDUP_LOCK"), (plugin or {}).get("gate0_telemetry", {}).get("dedup_lock", 0))
    if dedup_lock != 0:
        add("lock", "多核并发锁", "error", f"DEDUP_LOCK={dedup_lock}", "去重原子锁未释放，可能存在多核异常竞争或停滞！")
    else:
        add("lock", "多核并发锁", "ok", "DEDUP_LOCK=0", "去重自旋锁空闲正常。")

    # 4. exFAT 非 ASCII 跳过
    exfat_skip = _to_int(
        upper_kv.get("EXFAT_SKIP_NONASCII"),
        (plugin or {}).get("gate0_telemetry", {}).get("exfat_nonascii_skipped", 0),
    )
    if exfat_skip > 0:
        add("exfat", "exFAT 文件名兼容性", "warn", f"跳过 {exfat_skip} 个", "检测到非 ASCII 文件名因无 8.3 别名被跳过；请改用纯 ASCII 文件名并把中文写入 TITLE。")
    else:
        add("exfat", "exFAT 文件名兼容性", "ok", "跳过 0 个", "未发现因 exFAT 非 ASCII 文件名被跳过的 LUT。")

    # 5. LiveView 耗时预算
    lv_last = _to_int(upper_kv.get("LV_LAST_US"), 0)
    lv_max = _to_int(upper_kv.get("LV_MAX_US"), 0)
    lv_mode = _to_int(upper_kv.get("LV_MODE"), (plugin or {}).get("multi_lut", {}).get("lv_mode", 0))
    mode_name = {0: "标准", 1: "关", 2: "高帧率 2×2"}.get(lv_mode, str(lv_mode))
    if lv_max == 0 and lv_last == 0:
        add("lv_time", "LiveView 耗时预算", "ok", f"LV_MODE={lv_mode} ({mode_name})", "尚未采集到实时取景调色耗时样本。")
    elif lv_max > 16667:
        add(
            "lv_time",
            "LiveView 耗时预算",
            "warn",
            f"last={lv_last} µs / max={lv_max} µs",
            f"峰值超过 60fps 预算 (16,667 µs)；注：QEMU 仿真耗时显著高于真机，真机若偏高可切换 LV_MODE=2 高帧率模式（当前：{mode_name}）。",
        )
    elif lv_max > 8333:
        add(
            "lv_time",
            "LiveView 耗时预算",
            "ok",
            f"last={lv_last} µs / max={lv_max} µs",
            f"满足 60fps (16.6 ms) 预算；略高于 120fps EVF (8.3 ms) 预算（当前：{mode_name}）。",
        )
    else:
        add(
            "lv_time",
            "LiveView 耗时预算",
            "ok",
            f"last={lv_last} µs / max={lv_max} µs",
            f"同时满足 60fps 与 120fps EVF 帧预算（当前：{mode_name}）。",
        )

    # 6. 24MP 静态编码
    jp_full_max = _to_int(upper_kv.get("JPEG_FULL_MAX_US"), 0)
    hits_jp = upper_kv.get("HITS_JPEG", "-")
    if jp_full_max > 0:
        add("jpeg", "24MP 静态编码", "ok", f"full_max={jp_full_max} µs", f"HITS_JPEG={hits_jp}（已采集全尺寸 6048×4032 调色耗时）。")
    else:
        add("jpeg", "24MP 静态编码", "ok", f"HITS_JPEG={hits_jp}", "本次启动尚无 24MP 成片调色记录。")

    # 7. 写卡只读保护与防抖
    ro = upper_kv.get("READONLY", "")
    saves = _to_int(upper_kv.get("CFG_SAVES"), (plugin or {}).get("v6_features", {}).get("cfg_save_count", 0))
    blocked = _to_int(upper_kv.get("CFG_WR_BLOCKED"), 0)
    deferred = _to_int(upper_kv.get("SHUTTER_DEFER"), 0)
    if ro == "1" and saves > 0:
        add("cfg", "写卡只读保护", "warn", f"READONLY=1, CFG_SAVES={saves}", "只读模式下存在配置写入（若为手动切换只读那一次属正常）。")
    elif ro == "1":
        add("cfg", "写卡只读保护", "ok", f"READONLY=1, saves=0, blocked={blocked}", "只读保护已生效，零自动写卡。")
    else:
        add("cfg", "写卡只读保护", "ok", f"READONLY={ro or '0'}, saves={saves}, defer={deferred}", "自动保存已开启；菜单连续调节已合并防抖，快门后静默窗口生效。")

    # 8. 内存池与原地复用
    alloc_lut = upper_kv.get("ALLOC_LUT", (plugin or {}).get("owned_buf_ptr", "0x0"))
    alloc_lv = upper_kv.get("ALLOC_LV", (plugin or {}).get("liveview", {}).get("lv_buf_ptr", "0x0"))
    alloc_lv1 = upper_kv.get("ALLOC_LV1", "-")
    alloc_stats = upper_kv.get("ALLOC_STATS", "-")
    lv_units = upper_kv.get("LV_UNITS", "-")
    add(
        "mem",
        "内存池与双屏缓冲",
        "ok",
        f"STATS={alloc_stats} | LV_UNITS={lv_units}",
        f"ALLOC_LUT={alloc_lut}, LV0={alloc_lv}, LV1={alloc_lv1}。",
    )

    if any(c["level"] == "error" for c in checks):
        overall = "error"
        summary = "发现严重异常项，请优先排查下方 ERR 条目。"
    elif any(c["level"] == "warn" for c in checks):
        overall = "warn"
        summary = "核心状态正常，但存在值得关注的 WARN 提示项。"
    else:
        overall = "ok"
        summary = "全部检查项通过，状态健康。"

    return {"overall": overall, "summary": summary, "checks": checks}


STUDIO_CSS = """
<style id="zf-lut-studio-css">
.lut-rail-links{display:grid;gap:6px;margin-top:8px}
.lut-rail-links button{width:100%;border:1px solid #6b726d;background:#343937;color:#f3f4f2;border-radius:4px;padding:7px 8px;font-size:11px;font-weight:600}
.lut-rail-links button:hover{background:#454b47}
.lut-rail-links button.gold{background:#3d3a24;border-color:#a5923e;color:#f4d44d}
.lut-rail-links button.gold:hover{background:#524c2d}

.lut-studio{margin-top:18px;background:#272c29;color:#e6ebe7;border:1px solid #454e47;border-radius:12px;box-shadow:0 8px 24px #18201b28;overflow:hidden}
.ls-head{display:flex;flex-wrap:wrap;align-items:center;justify-content:space-between;gap:12px;padding:14px 18px;background:#1e2320;border-bottom:1px solid #3c453e}
.ls-title h2{margin:0;font-size:15px;color:#f4d44d;letter-spacing:.2px}
.ls-title p{margin:3px 0 0;font-size:11px;color:#aeb8b0}
.ls-tabs{display:flex;flex-wrap:wrap;gap:6px}
.ls-tabs button{border:1px solid #566059;background:#2b312d;color:#d6ddd7;border-radius:6px;padding:7px 12px;font-size:12px;font-weight:600}
.ls-tabs button:hover{background:#39413c}
.ls-tabs button.active{background:#f4d44d;border-color:#e0be35;color:#1b201c}

.ls-body{padding:16px 18px}
.ls-pane{display:none;gap:14px}
.ls-pane.active{display:grid}

.ls-controls{display:grid;grid-template-columns:repeat(auto-fit,minmax(190px,1fr));gap:10px;background:#202522;padding:12px;border:1px solid #3b433d;border-radius:8px;align-items:end}
.ls-field{display:grid;gap:5px;min-width:0}
.ls-field label{font-size:11px;color:#b8c2ba;font-weight:600}
.ls-field select,.ls-field input[type="text"],.ls-field input[type="file"]{width:100%;min-width:0;padding:6px 8px;border-radius:5px;border:1px solid #5a645d;background:#edf0ee;color:#1e2320;font-size:12px}
.ls-field input[type="range"]{width:100%;accent-color:#f4d44d}
.ls-btn{border:1px solid #3c6a47;background:#2b4f34;color:#f5f8f5;border-radius:5px;padding:8px 12px;font-size:12px;font-weight:600}
.ls-btn:hover:not(:disabled){background:#386743}
.ls-btn.sec{background:#3a423d;border-color:#647068}
.ls-btn.sec:hover:not(:disabled){background:#49534d}
.ls-btn.danger{background:#5f2723;border-color:#8a3d37}
.ls-btn.danger:hover:not(:disabled){background:#79312c}
.ls-btn:disabled{opacity:.5;cursor:wait}

.ls-msg{padding:8px 10px;border-radius:5px;font-size:12px;background:#2f3632;border-left:3px solid #f4d44d;color:#eef2ee;display:none}
.ls-msg.show{display:block}
.ls-msg.err{border-left-color:#e06b62;background:#442624;color:#ffd7d4}
.ls-msg.ok{border-left-color:#5ec47c;background:#223829;color:#d6f5df}

.ls-kpis{display:grid;grid-template-columns:repeat(auto-fit,minmax(160px,1fr));gap:10px}
.ls-kpi{background:#1f2421;border:1px solid #3d463f;border-radius:7px;padding:10px 12px}
.ls-kpi b{display:block;font-size:10px;color:#a5b0a8;font-weight:600;margin-bottom:3px}
.ls-kpi strong{font:700 18px/1.2 ui-monospace,monospace;color:#f4d44d}
.ls-kpi span{display:block;font:10px/1.35 ui-monospace,monospace;color:#c3cdc5;margin-top:2px}

.ls-preview-wrap{display:none;gap:10px}
.ls-preview-wrap.show{display:grid}
.ls-preview-img{width:100%;height:auto;border-radius:8px;border:1px solid #4d5650;background:#111;display:block}
.ls-actions{display:flex;flex-wrap:wrap;gap:8px;align-items:center}
.ls-actions a{display:inline-block;text-decoration:none;padding:7px 12px;border-radius:5px;font-size:12px;font-weight:600;background:#3a423d;border:1px solid #647068;color:#f3f6f4}
.ls-actions a.primary{background:#2b4f34;border-color:#3c6a47}
.ls-actions a:hover{filter:brightness(1.12)}

.ls-cards{display:grid;gap:10px}
.ls-pf-card{background:#1f2421;border:1px solid #3f4842;border-radius:8px;padding:12px;display:grid;gap:8px}
.ls-pf-top{display:flex;flex-wrap:wrap;align-items:center;justify-content:space-between;gap:8px}
.ls-badge{display:inline-block;padding:2px 8px;border-radius:10px;font:700 10px/1.35 ui-monospace,monospace}
.ls-badge.ok{background:#214a2d;color:#9df0b4}
.ls-badge.warn{background:#52441d;color:#f9de6e}
.ls-badge.error{background:#572522;color:#ffb4ae}
.ls-issues{margin:0;padding-left:18px;font-size:11px;line-height:1.45;color:#dbe2dc}
.ls-issues .warn{color:#f9de6e}
.ls-issues .error{color:#ff9e96}
.ls-pf-edit{display:grid;grid-template-columns:1fr 1fr auto;gap:8px;align-items:end}
@media (max-width:900px){.ls-pf-edit{grid-template-columns:1fr}}

.ls-table-wrap{overflow:auto;border:1px solid #3c453e;border-radius:7px}
.ls-table{width:100%;border-collapse:collapse;font-size:11px;background:#1f2421}
.ls-table th,.ls-table td{padding:7px 9px;border-bottom:1px solid #313933;text-align:left;vertical-align:middle}
.ls-table th{background:#181c19;color:#b8c3ba;font-weight:600;white-space:nowrap}
.ls-table code{font:10px ui-monospace,monospace;color:#e7ede8;background:#2b322d;padding:1px 4px;border-radius:3px}
.ls-row-btns{display:flex;gap:5px;white-space:nowrap}
.ls-row-btns button{padding:4px 8px;font-size:10px}

.ls-diag-grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(320px,1fr));gap:12px}
.ls-diag-box{background:#1f2421;border:1px solid #3d463f;border-radius:8px;padding:12px;display:grid;gap:8px}
.ls-diag-box h3{margin:0;font-size:12px;color:#f4d44d}
.ls-health{background:#1f2421;border:1px solid #3d463f;border-radius:8px;padding:12px;display:grid;gap:8px}
.ls-health-head{display:flex;flex-wrap:wrap;align-items:center;gap:8px;font-size:12px;font-weight:600}
.ls-health-list{display:grid;grid-template-columns:repeat(auto-fit,minmax(290px,1fr));gap:6px}
.ls-health-item{background:#161a17;border:1px solid #2e3630;border-radius:5px;padding:7px 9px;font-size:11px;line-height:1.4}
.ls-health-item b{color:#e6ebe7}
.ls-health-item code{font:10px ui-monospace,monospace;color:#f4d44d;margin-left:4px}
.ls-health-item span{display:block;color:#b8c3ba;margin-top:2px;font-size:10px}
.ls-pre{margin:0;padding:10px;background:#151816;border:1px solid #323a34;border-radius:5px;font:11px/1.45 ui-monospace,monospace;color:#d6e5d9;max-height:300px;overflow:auto;white-space:pre-wrap}
</style>
"""

STUDIO_RAIL_HTML = """
    <div class="lut-rail-links">
      <button type="button" class="gold" id="btn-goto-studio">打开 LUT 工坊（画质对比 · 预检）</button>
      <button type="button" id="btn-goto-diag">查看 ZFLUT.LOG 诊断遥测</button>
    </div>
"""

STUDIO_MAIN_HTML = """
  <section class="lut-studio" id="lut-studio">
    <div class="ls-head">
      <div class="ls-title">
        <h2>Nikon Zf 3D LUT 工坊（PC / 仿真一体化）</h2>
        <p>直接调用机内同源整数引擎 <code>z8_lut_host.c</code> · 实拍画质对标 · 字库缺字 &amp; exFAT 预检 · 虚拟 SD 卡管理 · <code>ZFLUT.LOG</code> 遥测</p>
      </div>
      <div class="ls-tabs" role="tablist">
        <button type="button" class="active" data-studio-tab="compare">1. 实拍画质对标</button>
        <button type="button" data-studio-tab="preflight">2. .cube 预检与卡槽管理</button>
        <button type="button" data-studio-tab="diag">3. ZFLUT.LOG 诊断遥测</button>
      </div>
    </div>
    <div class="ls-body">
      <!-- Tab 1: Real-Photo LUT Quality Comparison -->
      <div class="ls-pane active" id="studio-tab-compare">
        <div class="ls-controls">
          <div class="ls-field">
            <label for="st-photo-src">测试照片来源</label>
            <select id="st-photo-src">
              <option value="studio">标准校准色卡 (1280×800)</option>
              <option value="latest_capture">最新 24MP 模拟成片 (captures/)</option>
              <option value="upload">上传本机实拍照片 (JPG / PNG)</option>
            </select>
          </div>
          <div class="ls-field" id="st-photo-upload-wrap" style="display:none">
            <label for="st-photo-file">选择实拍照片</label>
            <input type="file" id="st-photo-file" accept="image/jpeg,image/png,image/webp">
          </div>
          <div class="ls-field">
            <label for="st-lut-select">选择卡内 LUT</label>
            <select id="st-lut-select"><option value="">正在读取 SD 卡…</option></select>
          </div>
          <div class="ls-field">
            <label for="st-cube-file">或临时上传 .cube（优先）</label>
            <input type="file" id="st-cube-file" accept=".cube,.cub">
          </div>
          <div class="ls-field">
            <label for="st-strength">LUT 强度：<span id="st-strength-val">100%</span></label>
            <input type="range" id="st-strength" min="0" max="100" step="5" value="100">
          </div>
          <div class="ls-field">
            <button type="button" class="ls-btn" id="btn-run-compare">运行机内同源画质对标</button>
          </div>
        </div>
        <div class="ls-msg" id="st-cmp-msg"></div>
        <div class="ls-kpis" id="st-cmp-kpis" style="display:none"></div>
        <div class="ls-preview-wrap" id="st-cmp-preview">
          <img class="ls-preview-img" id="st-cmp-img" alt="Float64 vs Nikon Zf NV16 对比图">
          <div class="ls-actions">
            <a id="st-cmp-open" target="_blank" rel="noopener">新窗口查看大图</a>
            <a id="st-cmp-dl" class="primary" download>下载 2×2 对比 PNG</a>
          </div>
          <details>
            <summary>查看完整量化 JSON 指标</summary>
            <pre class="ls-pre" id="st-cmp-json"></pre>
          </details>
        </div>
      </div>

      <!-- Tab 2: .cube Preflight Validator & Card Slot Manager -->
      <div class="ls-pane" id="studio-tab-preflight">
        <div class="ls-controls">
          <div class="ls-field" style="grid-column:span 2">
            <label for="st-pf-files">批量选择 .cube / .cub / .z8c 文件（自动检测字库缺字、exFAT 中文文件名、网格大小、越界值）</label>
            <input type="file" id="st-pf-files" accept=".cube,.cub,.z8c" multiple>
          </div>
          <div class="ls-field">
            <button type="button" class="ls-btn" id="btn-run-preflight">开始预检</button>
          </div>
          <div class="ls-field">
            <button type="button" class="ls-btn sec" id="btn-refresh-card">刷新卡内 LUT 清单</button>
          </div>
        </div>
        <div class="ls-msg" id="st-pf-msg"></div>
        <div class="ls-cards" id="st-pf-results"></div>
        <div>
          <h3 style="margin:6px 0 8px;font-size:13px;color:#f4d44d">当前虚拟 SD 卡 LUT 清单（只读扫描，不影响运行中相机）</h3>
          <div class="ls-table-wrap">
            <table class="ls-table">
              <thead>
                <tr><th>路径</th><th>网格</th><th>机内预览名</th><th>字库 / exFAT 预检</th><th>操作</th></tr>
              </thead>
              <tbody id="st-card-tbody">
                <tr><td colspan="5">点击「刷新卡内 LUT 清单」加载…</td></tr>
              </tbody>
            </table>
          </div>
          <div class="ls-controls" style="margin-top:10px">
            <div class="ls-field">
              <label for="st-pack-preset">SD 卡包 ZFLUT.CFG 预设</label>
              <select id="st-pack-preset">
                <option value="gate2_readonly">只读验证 (READONLY=1，推荐)</option>
                <option value="normal_autosave">正常自动保存 (READONLY=0)</option>
                <option value="none">不包含 ZFLUT.CFG</option>
              </select>
            </div>
            <div class="ls-field">
              <label for="st-pack-format">LUT 打包格式</label>
              <select id="st-pack-format">
                <option value="cube">保留 .cube 文本（兼容性好）</option>
                <option value="z8c">预编译 .z8c 极速二进制（切槽更快）</option>
              </select>
            </div>
            <div class="ls-field">
              <label style="display:flex;align-items:center;gap:6px;cursor:pointer;padding:6px 0">
                <input type="checkbox" id="st-pack-autofix" checked>
                <span>自动修复文件名/缺字/模板标题/降采样</span>
              </label>
            </div>
            <div class="ls-field">
              <button type="button" class="ls-btn" id="btn-export-pack">一键导出 SD 卡包 (.zip)</button>
            </div>
          </div>
        </div>
      </div>

      <!-- Tab 3: ZFLUT.LOG & Live DRAM Telemetry -->
      <div class="ls-pane" id="studio-tab-diag">
        <div class="ls-actions">
          <button type="button" class="ls-btn" id="btn-refresh-diag">刷新实时遥测 &amp; SD 卡 ZFLUT.LOG</button>
          <a class="primary" href="/api/lut-studio/diag-log?download=1" download="ZFLUT.LOG">下载 ZFLUT.LOG</a>
        </div>
        <div class="ls-controls">
          <div class="ls-field" style="grid-column:span 2">
            <label for="st-diag-file">上传并体检本地 ZFLUT.LOG（可分析真机或历史导出日志）</label>
            <input type="file" id="st-diag-file" accept=".log,.txt">
          </div>
          <div class="ls-field">
            <button type="button" class="ls-btn sec" id="btn-analyze-log">分析本地 ZFLUT.LOG</button>
          </div>
        </div>
        <div class="ls-msg" id="st-diag-msg"></div>
        <div class="ls-health" id="st-diag-health" style="display:none"></div>
        <div class="ls-kpis" id="st-diag-kpis"></div>
        <div class="ls-diag-grid">
          <div class="ls-diag-box">
            <h3>实时机内 DRAM 遥测（Stub + V6.3 Plugin）</h3>
            <pre class="ls-pre" id="st-diag-live">点击刷新读取…</pre>
          </div>
          <div class="ls-diag-box">
            <h3 id="st-diag-sd-title">SD 卡 ZFLUT.LOG（A:\LUT\ZFLUT.LOG）</h3>
            <pre class="ls-pre" id="st-diag-sd">尚未读取…</pre>
          </div>
        </div>
      </div>
    </div>
  </section>
"""

STUDIO_JS = """
<script id="zf-lut-studio-js">
(() => {
  const $ = id => document.getElementById(id);
  const q = sel => [...document.querySelectorAll(sel)];
  let cardLuts = [];
  let preflightItems = []; // {file, report}

  const showMsg = (el, txt, kind = '') => {
    if (!el) return;
    el.textContent = txt;
    el.className = 'ls-msg show' + (kind ? ' ' + kind : '');
  };

  const switchTab = (name) => {
    q('[data-studio-tab]').forEach(b => b.classList.toggle('active', b.dataset.studioTab === name));
    q('.ls-pane').forEach(p => p.classList.toggle('active', p.id === 'studio-tab-' + name));
    if (name === 'diag') loadDiag();
    if (name === 'preflight' || name === 'compare') loadCardLuts();
  };

  q('[data-studio-tab]').forEach(b => b.onclick = () => switchTab(b.dataset.studioTab));
  if ($('btn-goto-studio')) $('btn-goto-studio').onclick = () => {
    switchTab('compare');
    $('lut-studio').scrollIntoView({behavior: 'smooth', block: 'start'});
  };
  if ($('btn-goto-diag')) $('btn-goto-diag').onclick = () => {
    switchTab('diag');
    $('lut-studio').scrollIntoView({behavior: 'smooth', block: 'start'});
  };

  $('st-photo-src').onchange = () => {
    $('st-photo-upload-wrap').style.display = $('st-photo-src').value === 'upload' ? 'grid' : 'none';
  };
  $('st-strength').oninput = () => {
    $('st-strength-val').textContent = $('st-strength').value + '%';
  };

  const statusBadgeHtml = (status) => {
    const label = status === 'ok' ? 'PASS' : (status === 'warn' ? 'WARN' : 'ERR');
    const cls = status === 'ok' ? 'ok' : (status === 'warn' ? 'warn' : 'error');
    return `<span class="ls-badge ${cls}">${label}</span>`;
  };

  const loadCardLuts = async () => {
    try {
      const r = await fetch('/api/lut-studio/card-luts', {cache: 'no-store'});
      const j = await r.json();
      if (!r.ok) throw new Error(j.error || r.status);
      cardLuts = j.luts || [];

      // Populate Tab 1 dropdown
      const sel = $('st-lut-select');
      const prev = sel.value;
      sel.innerHTML = '';
      if (!cardLuts.length) {
        sel.innerHTML = '<option value="">卡内暂无 LUT</option>';
      } else {
        for (const l of cardLuts) {
          const opt = document.createElement('option');
          opt.value = l.rel_path;
          opt.textContent = `${l.menu_preview || l.filename} (${l.grid}^3) — ${l.rel_path}`;
          sel.append(opt);
        }
        if (prev && cardLuts.some(x => x.rel_path === prev)) sel.value = prev;
      }

      // Populate Tab 2 table
      const tb = $('st-card-tbody');
      tb.innerHTML = '';
      if (!cardLuts.length) {
        tb.innerHTML = '<tr><td colspan="5">虚拟 SD 卡暂无 LUT 文件</td></tr>';
        return;
      }
      for (const l of cardLuts) {
        const tr = document.createElement('tr');
        const notes = [];
        if (l.missing_glyphs && l.missing_glyphs.length) notes.push(`缺字: ${l.missing_glyphs.join('')}`);
        if (!l.exfat_filename_safe) notes.push('exFAT 非ASCII');
        if (!notes.length && l.status === 'ok') notes.push('全项通过');
        const tdPath = document.createElement('td');
        tdPath.innerHTML = `<code>${l.rel_path}</code>`;
        const tdGrid = document.createElement('td');
        tdGrid.textContent = `${l.grid}³`;
        const tdPrev = document.createElement('td');
        tdPrev.textContent = l.menu_preview || l.filename;
        const tdStat = document.createElement('td');
        tdStat.innerHTML = `${statusBadgeHtml(l.status)} <span style="margin-left:5px;font-size:10px;color:#cbd4cd">${notes.join(' · ')}</span>`;
        const tdAct = document.createElement('td');
        const btns = document.createElement('div');
        btns.className = 'ls-row-btns';
        const bCmp = document.createElement('button');
        bCmp.type = 'button'; bCmp.className = 'ls-btn sec'; bCmp.textContent = '对比';
        bCmp.onclick = () => {
          $('st-cube-file').value = '';
          $('st-lut-select').value = l.rel_path;
          switchTab('compare');
        };
        const bDel = document.createElement('button');
        bDel.type = 'button'; bDel.className = 'ls-btn danger'; bDel.textContent = '删除';
        bDel.onclick = async () => {
          if (!confirm(`确认从虚拟 SD 卡删除 ${l.rel_path}？（会自动停机写入并恢复运行）`)) return;
          showMsg($('st-pf-msg'), `正在删除 ${l.rel_path} 并重启模拟器…`);
          try {
            const dr = await fetch('/api/lut-studio/delete-from-card', {
              method: 'POST', headers: {'content-type': 'application/json'},
              body: JSON.stringify({rel_path: l.rel_path})
            });
            const dj = await dr.json();
            if (!dr.ok) throw new Error(dj.error || dr.status);
            showMsg($('st-pf-msg'), `已删除 ${l.rel_path}，相机已自动恢复运行。`, 'ok');
            await loadCardLuts();
          } catch (err) {
            showMsg($('st-pf-msg'), '删除失败：' + err.message, 'err');
          }
        };
        btns.append(bCmp, bDel);
        tdAct.append(btns);
        tr.append(tdPath, tdGrid, tdPrev, tdStat, tdAct);
        tb.append(tr);
      }
    } catch (err) {
      showMsg($('st-pf-msg'), '读取 SD 卡清单失败：' + err.message, 'err');
    }
  };

  $('btn-refresh-card').onclick = loadCardLuts;

  if ($('btn-export-pack')) $('btn-export-pack').onclick = async () => {
    const btn = $('btn-export-pack');
    const msg = $('st-pf-msg');
    const preset = $('st-pack-preset').value;
    const fmt = $('st-pack-format') ? $('st-pack-format').value : 'cube';
    const autoFix = $('st-pack-autofix').checked ? '1' : '0';
    const url = `/api/lut-studio/export-pack.zip?cfg_preset=${encodeURIComponent(preset)}&auto_fix=${autoFix}&pack_format=${encodeURIComponent(fmt)}`;
    btn.disabled = true;
    showMsg(msg, `正在只读打包 ZF_SD_LUT_PACK_${preset}_${fmt}.zip…`);
    try {
      const r = await fetch(url, {cache: 'no-store'});
      if (!r.ok) {
        let errText = `HTTP ${r.status}`;
        try {
          const j = await r.json();
          if (j.error) errText = j.error;
        } catch (_) {}
        throw new Error(errText);
      }
      const blob = await r.blob();
      const fname = `ZF_SD_LUT_PACK_${preset}_${fmt}.zip`;
      const a = document.createElement('a');
      const objUrl = URL.createObjectURL(blob);
      a.href = objUrl;
      a.download = fname;
      document.body.appendChild(a);
      a.click();
      a.remove();
      setTimeout(() => URL.revokeObjectURL(objUrl), 5000);
      showMsg(msg, `已导出 ${fname}（${(blob.size / 1024).toFixed(1)} KB，格式 ${fmt.toUpperCase()}，含 ZFLUT.BIN + 预检 LUT + MANIFEST.json）。`, 'ok');
    } catch (err) {
      showMsg(msg, '导出 SD 卡包失败：' + err.message, 'err');
    } finally {
      btn.disabled = false;
    }
  };

  $('btn-run-compare').onclick = async () => {
    const btn = $('btn-run-compare');
    const msg = $('st-cmp-msg');
    const pSrc = $('st-photo-src').value;
    const pFile = $('st-photo-file').files[0];
    const cFile = $('st-cube-file').files[0];
    const cardPath = $('st-lut-select').value;
    if (pSrc === 'upload' && !pFile) return showMsg(msg, '请先选择要上传的实拍照片（JPG / PNG）。', 'err');
    if (!cFile && !cardPath) return showMsg(msg, '请选择卡内 LUT 或上传一个 .cube 文件。', 'err');

    const fd = new FormData();
    fd.append('photo_source', pSrc);
    fd.append('strength', $('st-strength').value);
    if (pSrc === 'upload' && pFile) fd.append('photo', pFile);
    if (cFile) fd.append('cube', cFile);
    else fd.append('card_lut_path', cardPath);

    btn.disabled = true;
    showMsg(msg, '正在调用机内同源 C 引擎计算 Float64 vs Zf NV16 及 CIE76 ΔE 误差热图…');
    try {
      const r = await fetch('/api/lut-studio/compare', {method: 'POST', body: fd});
      const j = await r.json();
      if (!r.ok) throw new Error(j.error || r.status);
      const m = j.metrics;
      const nv = m.zf_nv16_vs_float64;
      const dr = m.zf_direct_rgb_vs_float64;
      const kpis = $('st-cmp-kpis');
      kpis.style.display = 'grid';
      kpis.innerHTML = `
        <div class="ls-kpi"><b>NV16 (4:2:2) PSNR</b><strong>${nv.psnr_db.toFixed(2)} dB</strong><span>${m.width}×${m.height} · ${m.lut_grid}³ @ ${m.strength_pct}%</span></div>
        <div class="ls-kpi"><b>纯整数 RGB PSNR</b><strong>${dr.psnr_db.toFixed(2)} dB</strong><span>ΔE&lt;1.0: ${dr.pct_de_lt_1.toFixed(1)}% · 最大差 ${dr.rgb_diff_max}/255</span></div>
        <div class="ls-kpi"><b>CIE76 ΔE (均值 / P99)</b><strong>${nv.delta_e_mean.toFixed(3)} / ${nv.delta_e_p99.toFixed(2)}</strong><span>中位数 ${nv.delta_e_median.toFixed(2)} · 阴影/高光偏 ${nv.luma_bias_shadows >= 0 ? '+' : ''}${nv.luma_bias_shadows.toFixed(2)} / ${nv.luma_bias_highlights >= 0 ? '+' : ''}${nv.luma_bias_highlights.toFixed(2)}</span></div>
        <div class="ls-kpi"><b>ΔE&lt;2.0 占比 / 缓存命中</b><strong>${nv.pct_de_lt_2.toFixed(1)}%</strong><span>4 MiB Cache 命中率 ${m.cache_hit_rate_pct.toFixed(2)}%</span></div>
      `;
      $('st-cmp-img').src = j.output_url + '?t=' + Date.now();
      $('st-cmp-open').href = j.output_url;
      $('st-cmp-dl').href = j.download_url;
      $('st-cmp-dl').download = j.output_filename;
      $('st-cmp-json').textContent = JSON.stringify(m, null, 2);
      $('st-cmp-preview').classList.add('show');
      showMsg(msg, `对比完成：${j.photo_label} + ${j.cube_name} (${j.strength_pct}%)`, 'ok');
    } catch (err) {
      showMsg(msg, '画质对标失败：' + err.message, 'err');
    } finally {
      btn.disabled = false;
    }
  };

  $('btn-run-preflight').onclick = async () => {
    const files = [...($('st-pf-files').files || [])];
    const msg = $('st-pf-msg');
    if (!files.length) return showMsg(msg, '请先选择一个或多个 .cube / .cub / .z8c 文件。', 'err');
    const fd = new FormData();
    files.forEach(f => fd.append('files', f));
    showMsg(msg, `正在预检 ${files.length} 个 LUT 文件…`);
    try {
      const r = await fetch('/api/lut-studio/preflight', {method: 'POST', body: fd});
      const j = await r.json();
      if (!r.ok) throw new Error(j.error || r.status);
      const reports = j.reports || [];
      preflightItems = files.map((file, idx) => ({file, report: reports[idx]}));
      const box = $('st-pf-results');
      box.innerHTML = '';
      for (const item of preflightItems) {
        const rep = item.report;
        const card = document.createElement('div');
        card.className = 'ls-pf-card';
        const issuesHtml = (rep.issues || []).length
          ? '<ul class="ls-issues">' + rep.issues.map(it => `<li class="${it.level}">${it.message}</li>`).join('') + '</ul>'
          : '<div style="font-size:11px;color:#9df0b4">未发现字库缺字、exFAT 文件名或格式问题，可直接安全写入 SD 卡。</div>';
        card.innerHTML = `
          <div class="ls-pf-top">
            <div>${statusBadgeHtml(rep.status)} <strong style="margin-left:6px">${rep.filename}</strong> <span style="font-size:11px;color:#aeb8b0">${rep.grid ? rep.grid + '³ · ' : ''}${Math.round(rep.bytes / 1024)} KB · 机内预览：<code>${rep.menu_preview || '-'}</code></span></div>
          </div>
          ${issuesHtml}
        `;
        if (rep.valid || rep.convertible) {
          const edit = document.createElement('div');
          edit.className = 'ls-pf-edit';
          const f1 = document.createElement('div');
          f1.className = 'ls-field';
          f1.innerHTML = '<label>目标 ASCII 文件名（exFAT 安全）</label>';
          const inFn = document.createElement('input');
          inFn.type = 'text';
          inFn.value = rep.recommended_filename || rep.filename;
          f1.append(inFn);

          const f2 = document.createElement('div');
          f2.className = 'ls-field';
          f2.innerHTML = '<label>修正 TITLE（可选，机内显示名）</label>';
          const inTi = document.createElement('input');
          inTi.type = 'text';
          inTi.value = rep.recommended_title || rep.menu_preview || '';
          f2.append(inTi);

          const fOpt = document.createElement('div');
          fOpt.className = 'ls-field';
          fOpt.style.display = 'flex';
          fOpt.style.alignItems = 'center';
          fOpt.style.gap = '6px';
          const chkZ8c = document.createElement('input');
          chkZ8c.type = 'checkbox';
          chkZ8c.checked = false;
          const lblZ8c = document.createElement('label');
          lblZ8c.style.margin = '0';
          lblZ8c.style.cursor = 'pointer';
          lblZ8c.textContent = '转为 .z8c 极速二进制';
          if (rep.format !== 'cube_text') {
            chkZ8c.disabled = true;
            lblZ8c.style.opacity = '0.5';
          }
          const bPush = document.createElement('button');
          bPush.type = 'button';
          bPush.className = 'ls-btn';
          const syncBtnLabel = () => {
            if (rep.needs_downsample) {
              bPush.textContent = chkZ8c.checked ? '降采样并编译 .z8c 写入 SD 卡' : '降采样 33³ 并写入 SD 卡';
            } else {
              bPush.textContent = chkZ8c.checked ? '编译 .z8c 并写入 SD 卡' : '写入 SD 卡并重启生效';
            }
          };
          syncBtnLabel();
          chkZ8c.onchange = () => {
            const stem = inFn.value.replace(/\.(cube|cub|z8c)$/i, '');
            inFn.value = chkZ8c.checked ? `${stem}.z8c` : `${stem}.cube`;
            syncBtnLabel();
          };
          lblZ8c.onclick = () => {
            if (!chkZ8c.disabled) {
              chkZ8c.checked = !chkZ8c.checked;
              chkZ8c.onchange();
            }
          };
          fOpt.append(chkZ8c, lblZ8c);

          bPush.onclick = async () => {
            bPush.disabled = true;
            showMsg(msg, `正在安全处理并写入 LUT/${inFn.value}，随后自动重启模拟器…`);
            try {
              const pfd = new FormData();
              pfd.append('file', item.file);
              pfd.append('safe_filename', inFn.value.trim());
              if (rep.format === 'cube_text' && inTi.value.trim()) {
                pfd.append('custom_title', inTi.value.trim());
              }
              pfd.append('to_z8c', chkZ8c.checked ? '1' : '0');
              pfd.append('auto_restart', '1');
              const pr = await fetch('/api/lut-studio/push-to-card', {method: 'POST', body: pfd});
              const pj = await pr.json();
              if (!pr.ok) throw new Error(pj.error || pr.status);
              showMsg(msg, `已写入 ${pj.card_path}（${Math.round(pj.bytes / 1024)} KB），模拟器已重启并加载生效。`, 'ok');
              await loadCardLuts();
            } catch (err) {
              showMsg(msg, '写入失败：' + err.message, 'err');
            } finally {
              bPush.disabled = false;
            }
          };
          const actWrap = document.createElement('div');
          actWrap.style.display = 'flex';
          actWrap.style.flexWrap = 'wrap';
          actWrap.style.gap = '10px';
          actWrap.style.alignItems = 'center';
          actWrap.append(fOpt, bPush);
          edit.append(f1, f2, actWrap);
          card.append(edit);
        }
        box.append(card);
      }
      showMsg(msg, `预检完成，共检查 ${reports.length} 个文件。`, 'ok');
    } catch (err) {
      showMsg(msg, '预检失败：' + err.message, 'err');
    }
  };

  const renderHealth = (health, sourceLabel = '') => {
    const box = $('st-diag-health');
    if (!box) return;
    if (!health || !health.checks || !health.checks.length) {
      box.style.display = 'none';
      return;
    }
    box.style.display = 'grid';
    const items = health.checks.map(c => `
      <div class="ls-health-item">
        <div>${statusBadgeHtml(c.level)} <b>${c.label}</b> <code>${c.value}</code></div>
        <span>${c.message}</span>
      </div>
    `).join('');
    box.innerHTML = `
      <div class="ls-health-head">
        ${statusBadgeHtml(health.overall)}
        <span>自动健康体检${sourceLabel ? '（' + sourceLabel + '）' : ''}：${health.summary}</span>
      </div>
      <div class="ls-health-list">${items}</div>
    `;
  };

  const loadDiag = async () => {
    try {
      const r = await fetch('/api/lut-studio/diag-log', {cache: 'no-store'});
      const j = await r.json();
      if (!r.ok) throw new Error(j.error || r.status);
      const live = j.live || {};
      const sd = j.sd_card || {};
      const st = live.stub || {};
      const hd = st.hardening || {};
      const tel = (live.plugin && live.plugin.gate0_telemetry) || {};
      const v6 = (live.plugin && live.plugin.v6_features) || {};
      const ml = (live.plugin && live.plugin.multi_lut) || {};
      const fmtUs = live.formatted_us || {};
      renderHealth(j.health, sd.diag_log_path ? sd.diag_log_path : '实时 DRAM');
      $('st-diag-kpis').innerHTML = `
        <div class="ls-kpi"><b>插件 &amp; W^X 状态</b><strong>${st.plugin_ready === 1 ? 'READY' : 'OFF'}</strong><span>rearm=${hd.wx_rearm_count ?? 0} · esc=${hd.escape_held ?? 0} · L3=${hd.l3_count ?? 0}</span></div>
        <div class="ls-kpi"><b>实时取景耗时</b><strong>${fmtUs.lv_last_us ?? 0} µs</strong><span>max=${fmtUs.lv_max_us ?? 0} µs · LV_MODE=${ml.lv_mode ?? 0}</span></div>
        <div class="ls-kpi"><b>24MP 编码耗时</b><strong>${fmtUs.jpeg_full_max_us ?? 0} µs</strong><span>dedup_lock=${tel.dedup_lock ?? 0} · exFAT skip=${tel.exfat_nonascii_skipped ?? 0}</span></div>
        <div class="ls-kpi"><b>槽位与持久化</b><strong>${ml.active_slot ?? 0}/${ml.slot_count ?? 0}</strong><span>CFG saves=${v6.cfg_save_count ?? 0} · ${sd.diag_log_path ? 'SD 日志已导出' : 'SD 日志未导出'}</span></div>
      `;
      $('st-diag-live').textContent = live.running ? (live.text || JSON.stringify(live, null, 2)) : '相机当前未运行，请先启动模拟器查看实时 DRAM 遥测。';
      $('st-diag-sd-title').textContent = sd.diag_log_path ? `SD 卡日志（${sd.diag_log_path}）` : 'SD 卡 ZFLUT.LOG（尚未在机身菜单导出）';
      $('st-diag-sd').textContent = sd.diag_log_text || '尚未在相机菜单点击「3D LUT → 导出状态日志」。你仍可点击上方「下载 ZFLUT.LOG」导出当前实时 DRAM 快照。';
    } catch (err) {
      $('st-diag-live').textContent = '读取诊断遥测失败：' + err.message;
    }
  };
  $('btn-refresh-diag').onclick = loadDiag;

  if ($('btn-analyze-log')) $('btn-analyze-log').onclick = async () => {
    const f = $('st-diag-file').files[0];
    const msg = $('st-diag-msg');
    if (!f) return showMsg(msg, '请先选择一个本地 ZFLUT.LOG 或 .txt 日志文件。', 'err');
    const fd = new FormData();
    fd.append('file', f);
    showMsg(msg, `正在体检 ${f.name}…`);
    try {
      const r = await fetch('/api/lut-studio/analyze-log', {method: 'POST', body: fd});
      const j = await r.json();
      if (!r.ok) throw new Error(j.error || r.status);
      renderHealth(j.health, f.name);
      $('st-diag-sd-title').textContent = `本地上传日志（${f.name}）`;
      $('st-diag-sd').textContent = j.raw_text || '';
      const kind = j.health.overall === 'error' ? 'err' : (j.health.overall === 'ok' ? 'ok' : '');
      showMsg(msg, `体检完成：${j.health.summary}`, kind);
    } catch (err) {
      showMsg(msg, '分析失败：' + err.message, 'err');
    }
  };

  loadCardLuts();
})();
</script>
"""
