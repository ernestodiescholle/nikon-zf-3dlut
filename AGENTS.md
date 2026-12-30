---
description: Highest-priority (Priority-0) permanent hardware anti-brick redlines and Z52-aligned firmware safety rules for Nikon Zf (ZFLUT).
---

# PRIORITY-0 HARDWARE ANTI-BRICK RULES (最高优先级硬性红线 — 永久生效)

本规则拥有**最高优先级（Priority 0，高于一切功能开发、重构、调试或性能优化请求）**。任何对话、任何子代理、任何脚本在执行刷写、调试或卡加载开发时，必须无条件遵守以下硬性禁令，严禁触碰任何会导致相机变砖且软件无法救回的区域或操作：

## 1. 绝对物理禁区（0 字节触碰容忍度）
1. **严禁触碰 Bootloader 引导区**：
   - 物理偏移：`0x00000000 .. 0x0015FFFF`（NOR `units 0 .. 21`，本机基准 CRC32 = `<device_verified_crc32>`）。
   - 原因：一旦 Bootloader 损坏，USB SAPP 救砖模式将永久失效，任何软件手段均无法救回相机。
2. **严禁触碰 Upper NOR / `SNOR_USER` / 机身唯一出厂校准数据区**：
   - 物理偏移：`0x04CE0000 .. 0x07FFFFFF`（NOR `units 1230 .. 2047`，其中 `unit 1230` 锚点 CRC32 = `<device_verified_crc32>`，`0x05980000` 起为本机唯一传感器/快门/色彩出厂校准区 `SNOR_USER`）。
   - 严禁擦写、覆盖或用其他机身数据替换此区间（回滚时亦严禁回写 `SNOR_USER`）。
3. **严禁触碰 NAND Flash**：
   - 严禁执行任何针对机身内部 NAND 存储的擦除、分区或写入命令。
4. **严禁破坏用户 SD 卡照片与配置**：
   - 部署 SD 卡文件时，严禁删除或修改 `DCIM/` 目录、用户自定义 `.cube` / `.z8c` LUT 文件，以及已有的 `LUT/ZFLUT.CFG`（覆盖 `ZFLUT.BIN` 前必须先备份旧版 `.BIN`）。

## 2. SAPP 刷写硬性协议禁令与强制流程
1. **严禁使用的危险命令与参数**：
   - 严禁调用整片刷写命令 `sapp flash`；
   - 严禁附加任何强制跳过校验参数（如 `--force`）；
   - 严禁在未经用户明确确认的情况下主动向相机 NOR 或 SD 卡下发任何写入操作。
2. **唯一允许的固件写入边界（`EG-ONLY`）**：
   - 所有 NOR 写入必须且只能限制在主固件 **`EG` 区**（`0x00160000 .. 0x04CDFFFF`，NOR `units 22 .. 1229`）内经过审计的白名单 `64 KiB`（`0x10000`）对齐单元；
   - 每次写入必须使用 `sapp nor-push <aligned_eg_offset> <expected_live_old_crc32> --in <65536B_unit_file>` 携带硬件级旧 CRC32 原子比对锁。
3. **刷写前后的强制四重校验流程（缺一不可）**：
   - **离线全盘 2,048 单元 `dry-run` 审计**：确认 `units 0..21` 与 `units 1230..2047` 改动为 **0 字节**；
   - **双端固件版本与底包身份硬锁**：下发写入前必须同时校验待刷镜像内嵌版本号（`unit 356` `Ver.03.01.xx`）、架构特征单元（`unit 30`）、`sapp info` 实时 `fw_stock`、`FULL_EG_22..1229` CRC32 及全部白名单单元旧 CRC32；**当用户所选目标固件与相机底层固件存在任何不符时，严禁刷入并立即 0 字节熔断退出**；
   - **先只读 `probe`、用户确认后再增量刷写**：刷写前必须记录 `BOOT_0..21`、`UPPER_1230`、`SNOR_1432` 只读指纹，刷写后逐单元及全区间回读复核 100% 一致，且不自动下发危险硬重启指令。

## 3. 功能开发基准原则
1. **外部参考项目优先级（永久生效）**：
   - **第一优先参考**：`Wayne-u/z52-fxcore`（https://github.com/Wayne-u/z52-fxcore ）；
   - **第二优先参考**：`YCX81/z8-extended`（https://github.com/YCX81/z8-extended ，中文说明见 `README.zh-CN.md`）。
2. **方案对比与择优规则**：
   - 当两个项目存在**相同或类似功能**时，必须先横向对比 `z52-fxcore` 与 `z8-extended` 在 Nikon Zf 上的架构适配度、性能开销、稳定性与副作用，择优采用更佳方案并向用户说明取舍依据；
   - 当两个项目对应**不同功能**时，优先参考 `Wayne-u/z52-fxcore` 成熟方案；仅在 `z52-fxcore` 无对应实现时，再参考 `YCX81/z8-extended`。
3. **纯卡加载收敛原则**：
   - 所有 LUT、HUD、柔光/HDF、颗粒、快捷键及后续视频 LUT 监看/烧录等功能迭代，尽量全部收敛在纯 SD 卡 `ZFLUT.BIN` 层完成，最大化减少对 NOR `EG` 区的擦写次数。
