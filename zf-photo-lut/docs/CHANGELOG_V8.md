# V8 系列变更日志（纯 SD 卡插件层，ABI v3）

> 说明：本仓库仍处于持续优化开发当中，不保证没有 BUG。完整风险与恢复说明见根目录 [DISCLAIMER.md](../../DISCLAIMER.md) 与 [TROUBLESHOOTING.md](../../TROUBLESHOOTING.md)。

## V8.4.9 (`ZFLUT-V8.4.9-FILM`, `PLUGIN_VER=849`)
- **核心修复**：根治冷启动偶发「取景持续闪烁 + 画面前后抽风跳变」。
  - 反汇编确认原厂 ISP 活跃 DMA 环仅 `4` 个槽位；当冷启动时 ISP 出帧与 LCD VSync 的随机相位差落在 `0 < Δφ < T_grade` 时，旧原地调色+扫屏策略会在 `DISP1` 尚未扫完旧帧时撞上 ISP DMA 覆写新原片，并在下一拍 VSync 倒退跳回前一帧。
  - 架构升级为 **4 槽独立影子显存池（`4 × 3.0 MiB = 12.0 MiB`，回退 `3 × 2.5 MiB`）**：全部取景 3D-LUT / 柔光 / HDF / 流光融合核改为只读源缓冲 → 影子槽零额外拷贝 NEON 直出；VSync 记录 `vsync_latched_y_pa` 实现严格排他选槽；新增 `cfg_loaded` 冷启动原子门控；`LV_DIAG=` 新增 `/S4:<grades>`。
- **清理与瘦身**：移除旧原地防重入死代码，Slot 14（`DISPVDSR`）总最坏栈深降至 `176 B`。
- **离线验证**：`exec_bytes = 180,224 B`、`total_dram_bytes = 436,992 B`、`.data = 0`、`x18 = 0`、`0` NEON 向量寄存器栈溢出、334 相位 × 3 档耗时 × 300 帧时序仿真 `0` 冲突 / `0` 帧序倒退。

## V8.4.8 (`ZFLUT-V8.4.8-FILM`, `PLUGIN_VER=848`)
- 消除菜单退回取景瞬间的花屏与快速连按场景下的严重卡顿/撕裂/效果闪失。

## V8.4.7 (`ZFLUT-V8.4.7-FILM`, `PLUGIN_VER=847`)
- **静音模式菜单锁定修复**：全部 5 个后加子菜单 `vtbl[3]` 由 `0x405b152c`（误绑电子音规则 `0x118`）改为 `0`，彻底解耦静音模式。
- **连拍与小栈安全性修复**：从 `DISPVDSR`（`4 KiB` 栈）VSync / GFX 回调中彻底移除重负载 `fx_pregrade_pending_lv_descs`；修复 RAW+JPEG `still_lut_done` 双计账 Bug、去重锁竞态与 4 MiB 缓存并发保护。
- **冷启动偏移修正**：将 `ZF_DISP_DIRECT_CTRL` 偏移由 `0x0100u` 修正为 `0x1200u`。
- 纳入 BSS 扩容与流光计算无损提速优化。

## V8.4.6 (`ZFLUT-V8.4.6-FILM`, `PLUGIN_VER=846`)
- 完整功能基线：3D LUT（Mode 0/1/2）+ 10 档柔光/HDF + 7 档胶片颗粒 + 9 档随机流光 + 5 档石英日期水印。

## V8.0.0 (ABI v3 常驻极简 EG 底包桩基线)
- 建立 ABI v3 冻结契约，支持 `192 KiB` 可执行上限与 `512 KiB` DRAM 总量上限；后续功能与稳定性迭代全部收敛在纯 SD 卡 `ZFLUT.BIN` 插件层。
