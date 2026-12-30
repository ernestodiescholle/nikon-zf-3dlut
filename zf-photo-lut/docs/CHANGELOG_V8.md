# V8 系列变更日志（纯 SD 卡插件层，ABI v3）

> 说明：本仓库仍处于持续优化开发当中，不保证没有 BUG。完整风险、功能互锁与真 3D 快门节奏提醒见根目录 [README.md](../../README.md)、[DISCLAIMER.md](../../DISCLAIMER.md) 与 [TROUBLESHOOTING.md](../../TROUBLESHOOTING.md)。

## V8.7.4 (`ZFLUT-V8.7.4-FILM`, `PLUGIN_VER=874`)
- **彻底消除小图标（`GRN`/`MIST`/`HDF`/`FILM`）闪烁并维持流畅取景**：
  - 新增单显示单元前缓冲 VSync 守卫 `zf_osd_badge_sync_unit(state, disp_base, draw)`（仅检查当前活动单元 LCD=`ZF_DISP1_BASE` / EVF=`ZF_DISP0_BASE`），将 `zf_osd_badge_sync_unit` 纳入 `build_plugin.py` `llsc_allow`（共用 WBWA `state->busy` 锁）。
  - 在 `badge_paint_surface_seen` 的 30 行 `dc civac` 循环前增加 **5 点快速探针**（仅失效顶/中/底 3 行 cache line，核对四角与中心字节；全部命中即刻返回 0 帧闪烁，不符则立刻回退完整检查与当帧补画）。
  - 恢复 LCD / EVF / AUX 60 Hz VSync 守卫，同时保持 Slot 13 `cmd_type == 0` 热路径与 60 Hz `zf_photo_fx_tick` 零徽章调用。
- **实机验收**：小图标零闪烁，真 3D + 仿真颗粒实时取景流畅（离线审计 `PASS`，`DISPVDSR` 最深 `656 B`，`63` 核函数 `0` NEON 溢出，主机 ASAN+UBSAN `fails=0`）。

## V8.7.3 (`ZFLUT-V8.7.3-FILM`, `PLUGIN_VER=873`)
- **真 3D 实时取景再次提速**：`fx_lv3d_y_pair_l1` 引入 `dy1d_64` 64-bin 有符号亮度增量表（`ypair_tbl4`: `8 -> 2`，`ypair_tbx = 0`，保留 `dc cvac`），实测 LCD 真 3D 取景降至 `5373 / 6775 us`（较 V8.7.2 快 `1.08 ms`）。
- **根治 150 Hz 徽章风暴**：移除 Slot 13 热路径与 `zf_photo_fx_tick` 中的徽章同步（VSync 临时降频至 `(vh & 7u) == 0u`，后于 V8.7.4 升级为单单元 60 Hz + 5 点探针）。

## V8.7.2 (`ZFLUT-V8.7.2-FILM`, `PLUGIN_VER=872`)
- **移除误触发的 RAW+JPEG 单拍 11 fps 节流**：取消 `full_fl >= 2u` 强节流，改为按队列深度分级退让（`queued <= 1` 零等待，`queued >= 2` 轻退让，`queued >= 3` 重退让），恢复半按与单拍取景流畅度。
- 回退 V8.7.1 实验性的 PWL32/`dc zva`/`dc civac` 至精确 `y1d[256]` + `dc cvac`（保留奇数行 UV `dc ivac` 跳过）。

## V8.7.1 (`ZFLUT-V8.7.1-FILM`, `PLUGIN_VER=871`)
- **真 3D 模式下禁用流光实时取景预览**：仅 `Mode 0 (DUAL_HW)` 开放完整 9 项（含 5～8 档实时流光预览）；真 3D 模式（Mode 1 / 2 / 3）菜单自动收敛为 5 项，原选 5～8 档自动降级为对应 1～4 档后台成片合成，保留后台成片流光完整功能。

## V8.7.0 (`ZFLUT-V8.7.0-FILM`, `PLUGIN_VER=870`)
- **`8x4` NV12 / `8x2` NV16 色度复用**：大幅减少真 3D 取景逐像素色度插值开销。
- **冷启动撕裂防护**：`fx_direct_y_pa` 剥离高地址别名 `+0x400000000` 并校验 `0x0100`/`0x1200`，强化 `fx_pa_in_slot` 范围包含检查与调色后 DMA 撕裂保护。

## V8.6.9 / V8.6.8 / V8.6.6 / V8.6.5（架构收敛与互锁基线）
- **V8.6.9**：新增 **尼康原厂照片胶片颗粒 ↔ 插件仿真胶片颗粒互锁**，全模式禁止双重颗粒叠加。
- **V8.6.8**：移除插件内石英日期水印功能（交由 `QHXWL/zf-mods` `48-date-stamp` 模块负责，避免冲突重复）。
- **V8.6.6**：新增 **Mode 3（硬件取景 + 真 3D 成片）**；确立真 3D 模式下 **柔光/HDF ↔ 仿真胶片颗粒互斥**（柔光优先，仅 `Mode 0 DUAL_HW` 允许全叠加）与 HSFC 高速连拍自动旁路保护。
- **V8.6.5**：引入排队压力下的 L1 常驻 `17³` LUT 快速成片回退，降低连续拍摄时 JPEG1（`1000 ms` 信号量）超时风险。

## V8.5.0 – V8.6.4（早期优化与迭代记录）
- 涵盖 BSS/缓存并发改进、Still HDF 零光晕跳过、多种取景/成片性能与各向同性颗粒实验迭代；其中真 3D 叠加双高开销特效引发的连拍超限问题最终通过 V8.6.6 互锁与 V8.7.0–V8.7.4 管线优化收敛解决。

## V8.4.9 (`ZFLUT-V8.4.9-FILM`, `PLUGIN_VER=849`)
- **核心修复**：根治冷启动偶发「取景持续闪烁 + 画面前后抽风跳变」。
  - 架构升级为 **4 槽独立影子显存池（`4 × 3.0 MiB = 12.0 MiB`，回退 `3 × 2.5 MiB`）** + NEON 只读源到影子槽零额外拷贝直出 + `vsync_latched_y_pa` 排他选槽 + `cfg_loaded` 冷启动原子门控。
- **离线验证**：`exec_bytes = 180,224 B`、`total_dram_bytes = 436,992 B`、`.data = 0`、`x18 = 0`、`0` NEON 栈溢出。

## V8.4.8 (`ZFLUT-V8.4.8-FILM`, `PLUGIN_VER=848`)
- 消除菜单退回取景瞬间的花屏与快速连按场景下的严重卡顿/撕裂/效果闪失。

## V8.4.7 (`ZFLUT-V8.4.7-FILM`, `PLUGIN_VER=847`)
- **静音模式菜单锁定修复**：全部 5 个后加子菜单 `vtbl[3]` 由 `0x405b152c`（误绑电子音规则 `0x118`）改为 `0`，彻底解耦静音模式。
- **连拍与小栈安全性修复**：从 `DISPVDSR`（`4 KiB` 栈）VSync / GFX 回调中移除重负载；修复 RAW+JPEG 双计账 Bug 与去重锁竞态；修正 `ZF_DISP_DIRECT_CTRL = 0x1200u`。

## V8.4.6 (`ZFLUT-V8.4.6-FILM`, `PLUGIN_VER=846`)
- 完整功能基线：3D LUT（Mode 0/1/2）+ 10 档柔光/HDF + 7 档胶片颗粒 + 9 档随机流光 + 5 档石英日期水印。

## V8.0.0 (ABI v3 常驻极简 EG 底包桩基线)
- 建立 ABI v3 冻结契约，支持 `192 KiB` 可执行上限与 `512 KiB` DRAM 总量上限；后续功能与稳定性迭代全部收敛在纯 SD 卡 `ZFLUT.BIN` 插件层。
