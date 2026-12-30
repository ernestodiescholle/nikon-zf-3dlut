#!/usr/bin/env python3
"""Antigravity PreToolUse Mechanical Anti-Brick Firewall for Nikon Zf SAPP commands.

Blocks any `run_command` invocation that attempts unrecoverable hardware operations:
- `sapp flash`, `sapp nand*`, `sapp erase*`, or any `sapp` call with `--force`
- Direct `sapp nor-push` / `nor-write` outside aligned EG region [0x00160000, 0x04CE0000)
  (protects Bootloader 0x00000000..0x0015FFFF and Upper NOR / SNOR_USER / Calibration 0x04CE0000..0x07FFFFFF).
"""
from __future__ import annotations

import json
import re
import sys

EG_BASE = 0x00160000
EG_END_ALIGNED = 0x04CE0000
UNIT = 0x10000

SAPP_EXE_RE = re.compile(r"(?:^|[\s\"'\\/;&|])sapp(?:\.exe)?(?=[\s\"']|$)", re.IGNORECASE)
FORBIDDEN_SAPP_SUBCMDS = re.compile(
    r"\bsapp(?:\.exe)?\b[^\n;|&]*?\b(flash|nand[-\w]*|erase[-\w]*|nor-erase[-\w]*|nor-write[-\w]*|boot[-\w]*)\b",
    re.IGNORECASE,
)
SAPP_FORCE_RE = re.compile(r"(?:\bsapp(?:\.exe)?\b|gate1_eg_units_tool)[^\n;|&]*?--force\b", re.IGNORECASE)
NOR_PUSH_RE = re.compile(
    r"\bsapp(?:\.exe)?\b[^\n;|&]*?\bnor-push\s+(0x[0-9a-fA-F]+|\d+)(?:\s+(0x[0-9a-fA-F]{1,8}))?",
    re.IGNORECASE,
)


def deny(reason: str) -> int:
    sys.stdout.write(json.dumps({"decision": "deny", "reason": reason}, ensure_ascii=False))
    sys.stdout.flush()
    return 0


def allow() -> int:
    sys.stdout.write(json.dumps({"decision": "allow"}))
    sys.stdout.flush()
    return 0


def check_command_line(cmd: str) -> tuple[bool, str]:
    # Ignore inline python one-liners that merely inspect files without invoking sapp
    if not SAPP_EXE_RE.search(cmd) and "--force" not in cmd.lower():
        return True, ""

    if SAPP_FORCE_RE.search(cmd):
        return False, "PRIORITY-0 ANTI-BRICK RULE: 严禁在 SAPP / 刷写命令中使用 --force 跳过硬件校验！"

    m_sub = FORBIDDEN_SAPP_SUBCMDS.search(cmd)
    if m_sub:
        return (
            False,
            f"PRIORITY-0 ANTI-BRICK RULE: 严禁执行高危命令 'sapp {m_sub.group(1)}'（禁止整片刷写/擦除/触碰 NAND 或引导区）！",
        )

    for m_push in NOR_PUSH_RE.finditer(cmd):
        off_str, crc_str = m_push.group(1), m_push.group(2)
        try:
            off = int(off_str, 0)
        except ValueError:
            return False, f"PRIORITY-0 ANTI-BRICK RULE: 无法解析 nor-push 偏移 '{off_str}'，已拦截！"
        if off < EG_BASE:
            return (
                False,
                f"PRIORITY-0 ANTI-BRICK RULE: 严禁触碰 Bootloader 引导区 (0x00000000..0x0015FFFF)！检测到偏移 0x{off:08x}。",
            )
        if off >= EG_END_ALIGNED:
            return (
                False,
                f"PRIORITY-0 ANTI-BRICK RULE: 严禁触碰 Upper NOR / SNOR_USER 校准区 (0x04CE0000..0x07FFFFFF)！检测到偏移 0x{off:08x}。",
            )
        if off % UNIT != 0:
            return (
                False,
                f"PRIORITY-0 ANTI-BRICK RULE: nor-push 偏移 0x{off:08x} 未按 64 KiB (0x10000) 单元对齐，已拦截！",
            )
        if not crc_str:
            return (
                False,
                f"PRIORITY-0 ANTI-BRICK RULE: nor-push 0x{off:08x} 缺少硬件旧 CRC32 比对锁参数，已拦截！",
            )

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
    except Exception:
        return allow()


if __name__ == "__main__":
    raise SystemExit(main())
