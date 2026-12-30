#!/usr/bin/env python3
"""Antigravity PreToolUse Mechanical Anti-Brick Firewall for Nikon Zf SAPP commands (V8.6.0 P1-4 hardened).

Fail-closed strict whitelist parser:
- Blocks `sapp flash`, `sapp nand*`, `sapp erase*`, `nor-write*`, `boot*`, or any `--force` flag.
- Blocks ANY `nor-push` invocation (including quoted offsets, shell variables, reordered flags,
  or wrapper scripts) unless it cleanly parses into:
    1) Aligned EG offset in [0x00160000, 0x04CE0000) (64 KiB aligned)
    2) Explicit 1..8 hex digit old CRC32 lock (0x...)
    3) Explicit `--in <path>` where an existing file MUST be exactly 65,536 B
- Fails closed (DENY) on any JSON / parsing exception.
"""
from __future__ import annotations

import json
import os
import re
import shlex
import sys

EG_BASE = 0x00160000
EG_END_ALIGNED = 0x04CE0000
UNIT = 0x10000

SAPP_TOKEN_RE = re.compile(r"(?:^|[\s\"'\\/;&|])sapp(?:\.exe)?(?=[\s\"']|$)", re.IGNORECASE)
NOR_PUSH_ANY_RE = re.compile(r"nor[-_]push", re.IGNORECASE)
FORBIDDEN_SUBCMDS = {
    "flash",
}
FORBIDDEN_PREFIXES = (
    "nand",
    "erase",
    "nor-erase",
    "nor-write",
    "boot",
)
HEX_CRC_RE = re.compile(r"^0x[0-9a-fA-F]{1,8}$")
INT_OFF_RE = re.compile(r"^(?:0x[0-9a-fA-F]+|\d+)$")


def deny(reason: str) -> int:
    sys.stdout.write(json.dumps({"decision": "deny", "reason": reason}, ensure_ascii=False))
    sys.stdout.flush()
    return 0


def allow() -> int:
    sys.stdout.write(json.dumps({"decision": "allow"}))
    sys.stdout.flush()
    return 0


def _split_segments(cmd: str) -> list[str]:
    return [seg.strip() for seg in re.split(r"[;\n|&]+", cmd) if seg.strip()]


def _validate_nor_push_tokens(tokens: list[str], push_idx: int) -> tuple[bool, str]:
    rest = tokens[push_idx + 1 :]
    if len(rest) < 4:
        return False, "PRIORITY-0 ANTI-BRICK RULE: nor-push 参数不完整（必须为: nor-push <0xEG_OFFSET> <0xOLD_CRC32> --in <65536B_FILE>），已拦截！"

    off_tok = rest[0]
    crc_tok = rest[1]
    if not INT_OFF_RE.match(off_tok):
        return False, f"PRIORITY-0 ANTI-BRICK RULE: nor-push 偏移 '{off_tok}' 非字面数值（严禁变量/表达式/乱序参数），已拦截！"
    try:
        off = int(off_tok, 0)
    except ValueError:
        return False, f"PRIORITY-0 ANTI-BRICK RULE: 无法解析 nor-push 偏移 '{off_tok}'，已拦截！"

    if off < EG_BASE:
        return False, f"PRIORITY-0 ANTI-BRICK RULE: 严禁触碰 Bootloader 引导区 (0x00000000..0x0015FFFF)！检测到偏移 0x{off:08x}。"
    if off >= EG_END_ALIGNED:
        return False, f"PRIORITY-0 ANTI-BRICK RULE: 严禁触碰 Upper NOR / SNOR_USER 校准区 (0x04CE0000..0x07FFFFFF)！检测到偏移 0x{off:08x}。"
    if off % UNIT != 0:
        return False, f"PRIORITY-0 ANTI-BRICK RULE: nor-push 偏移 0x{off:08x} 未按 64 KiB (0x10000) 对齐，已拦截！"

    if not HEX_CRC_RE.match(crc_tok):
        return False, f"PRIORITY-0 ANTI-BRICK RULE: nor-push 0x{off:08x} 缺少合法旧 CRC32 比对锁 (0xXXXXXXXX)，检测到 '{crc_tok}'，已拦截！"

    tail = rest[2:]
    in_path: str | None = None
    i = 0
    while i < len(tail):
        t = tail[i]
        if t == "--in" and i + 1 < len(tail) and in_path is None:
            in_path = tail[i + 1]
            i += 2
        elif t.startswith("--in=") and in_path is None:
            in_path = t.split("=", 1)[1]
            i += 1
        else:
            return False, f"PRIORITY-0 ANTI-BRICK RULE: nor-push 含未白名单允许的参数 '{t}'，已拦截！"

    if not in_path:
        return False, "PRIORITY-0 ANTI-BRICK RULE: nor-push 缺少 '--in <65536B_FILE>' 参数，已拦截！"

    if os.path.isfile(in_path):
        sz = os.path.getsize(in_path)
        if sz != UNIT:
            return False, f"PRIORITY-0 ANTI-BRICK RULE: nor-push 写入文件 '{in_path}' 大小为 {sz} B（必须精确为 65,536 B），已拦截！"

    return True, ""


def check_command_line(cmd: str) -> tuple[bool, str]:
    has_sapp = SAPP_TOKEN_RE.search(cmd) is not None
    has_nor_push = NOR_PUSH_ANY_RE.search(cmd) is not None
    has_force = "--force" in cmd.lower()

    if not has_sapp and not has_nor_push and not has_force:
        return True, ""

    if has_force and (has_sapp or has_nor_push or "gate1_eg_units_tool" in cmd.lower()):
        return False, "PRIORITY-0 ANTI-BRICK RULE: 严禁在 SAPP / 刷写命令中使用 --force 跳过硬件校验！"

    for seg in _split_segments(cmd):
        seg_sapp = SAPP_TOKEN_RE.search(seg) is not None
        seg_push = NOR_PUSH_ANY_RE.search(seg) is not None
        if not seg_sapp and not seg_push:
            continue
        try:
            tokens = shlex.split(seg, posix=True)
        except ValueError as exc:
            return False, f"PRIORITY-0 ANTI-BRICK RULE: 无法安全解析含 sapp/nor-push 的命令 ({exc})，默认拦截！"
        if not tokens:
            continue

        # Block indirect wrapper invocation of nor-push (e.g., python x.py --nor-push 0x0)
        exe_base = os.path.basename(tokens[0]).lower()
        is_direct_sapp = exe_base in ("sapp", "sapp.exe")
        if seg_push and not is_direct_sapp:
            return False, f"PRIORITY-0 ANTI-BRICK RULE: 严禁通过脚本/包装器间接调用 nor-push ('{tokens[0]}')，已拦截！"

        if is_direct_sapp:
            if len(tokens) < 2:
                continue
            sub = tokens[1].lower()
            if sub in FORBIDDEN_SUBCMDS or any(sub.startswith(p) for p in FORBIDDEN_PREFIXES):
                return False, f"PRIORITY-0 ANTI-BRICK RULE: 严禁执行高危命令 'sapp {sub}'（禁止整片刷写/擦除/触碰 NAND 或引导区）！"
            if sub == "nor-push":
                ok, reason = _validate_nor_push_tokens(tokens, 1)
                if not ok:
                    return False, reason
            elif any("nor-push" in t.lower() or "nor_push" in t.lower() for t in tokens[2:]):
                return False, "PRIORITY-0 ANTI-BRICK RULE: 检测到异常位置的 nor-push 参数，已拦截！"

    return True, ""


def main() -> int:
    try:
        raw = sys.stdin.read()
        if not raw.strip():
            return allow()
        payload = json.loads(raw)
        args = ((payload.get("toolCall") or {}).get("args")) or {}
        cmd = str(args.get("CommandLine") or "")
        ok, reason = check_command_line(cmd)
        if not ok:
            return deny(reason)
        return allow()
    except Exception as exc:
        return deny(f"PRIORITY-0 ANTI-BRICK RULE: 防火墙内部解析异常 ({exc})，fail-closed 已拦截！")


if __name__ == "__main__":
    raise SystemExit(main())
