# Nikon Zf (C3.01) 机内 3D LUT — 真机阶段风险清单与验证路线图

> **范围声明**：截至目前，本项目（路线 B 半卡加载 V6 与路线 A 单体 V5）**100% 仅在隔离 ZF-QEMU 仿真环境中完成开发与验证**，尚未接触任何真机硬件或真实刷机流程。本文档基于对当前 [zf_stub.c](../card_loader/stub/zf_stub.c)、[zf_stub_veneer.S](../card_loader/stub/zf_stub_veneer.S)、[zf_plugin_main.c](../card_loader/plugin/zf_plugin_main.c)、[zf_plugin_menu.c](../card_loader/plugin/zf_plugin_menu.c) 及 [z8_lut_host.c](../src/z8_lut_host.c) 的逐行底层审计，梳理 **ZF-QEMU 无法替代的真机风险** 与 **分门禁渐进验证路线图**。

---

## 1. 为什么路线 B（半卡加载）显著降低真机风险

在进入真机阶段前，路线 B 的核心工程价值在于把“需要写入机内 EG 固件的不可变面积”压缩到极小：

- **永久 EG 桩极简（Gate 0 加固版）**：仅 `5,120 B`（`5.0 KiB`，`0x401f0000`）+ 8 处分支 Hook + 8 处字符串边界放宽（[build_stub_eg.py](../card_loader/tools/build_stub_eg.py)），零浮点/NEON、零 LUT 算法、零菜单表、零 OSD，已内置 `AT S1E1R` 硬件 PA 校验、两阶段 L2→L3 W^X、待机唤醒页表自愈与 `DELETE` 开机物理逃生键。
- **物理级原厂回退**：拔出 SD/microSD 卡（或删除 `ZFLUT.BIN`）后，固件在首条分支即完全透传，连照片拍摄菜单都保持原厂 49 行。
- **高风险逻辑全部留在卡上**：性能调优、并发锁修复、色彩矩阵修正、exFAT 适配、诊断日志采集全部只需替换 SD 卡上的 `ZFLUT.BIN`，**无需反复刷写相机固件**。

---

## 2. 真机阶段风险清单（基于当前代码逐行审计）

风险等级定义：**P0（阻塞/高危：可能导致无法开机、死机、变砖或系统异常）**、**P1（严重：可能导致花屏、卡顿、写卡失败、内存不足或竞态）**、**P2（中危：边缘模式兼容或画质色偏问题）**。

| 编号 | 风险等级 | 风险域 | 代码定位 | ZF-QEMU 仿真盲区与真机失效机理 | 缓解策略与前置修复建议 |
| --- | :---: | --- | --- | --- | --- |
| **R1** | **P0** | 固件签名、引导链与救砖回滚 | [build_stub_eg.py](../card_loader/tools/build_stub_eg.py) | 当前仅重算 EG 尾部 CRC-16/XMODEM，未覆盖真机更新包签名/引导校验链；一旦 EG 无法启动且无恢复手段将导致机身不可用。 | 严守 **EG-Only 边界**（绝不修改 Bootloader、`SNOR_USER`、出厂校准、NAND）；强制核验原厂 C3.01 EG SHA-256；仅在已验证可逆恢复通道与备机上开展。 |
| **R2** | **P0 → Gate 0 已消减** | ARMv8-A 页表 BBM 与休眠唤醒重建 | `zf_stub.c`: `va_to_pa_el1()`, `mmu_map_exec_wx()`, `ensure_exec_wx_live()` | ① 原版 1 阶段直接改写 L2 块且隐含 `VA == PA`。<br>② 经对 `eg.bin` 反汇编（`0x401605b0` / `0x40160970` / `0x401736c8`）及 3 核 GDB 实测确认：CPU 0/1/2 共享 `0xa028001a8` 指向的单一主 DRAM 页表（`0xa04d88000`），待机自刷新唤醒原样重装。 | **已在 Gate 0 全部落地并实测验证（[route_b_gate0_report.json](../evidence/route_b_gate0_report.json)）**：<br>① 改用 `AT S1E1R` (`PAR_EL1`) 解析 L3 表真实 PA；<br>② 改为两阶段无冲突拆分（先同属性拆 512×4KiB 并 SMP 刷 TLB，再收紧插件代码页 W^X）；<br>③ 新增零分配 `ensure_exec_wx_live()`，已在 GDB 实时注入 L2 回退 `PXN=1` 块故障下实现 **0 崩溃自愈（`wx_rearm_count=1`）**；<br>④ 新增 **`DELETE`（垃圾桶键 `btn1 & 0x4000`）开机物理逃生键**（实测不拔卡即 100% 原厂 49 行菜单开机，`load_rc=-99`）。 |
| **R3** | **P0 → 已备轻量档** | 实时取景帧率与 24MP 高速连拍耗时 | `zf_plugin_main.c`: `zf_nv12_grade_row_fast()`, `zf_lut_on_lv_set_plane()`, `zf_lut_on_jpeg_encode()` | QEMU 不反映 Cortex-A53 真实时钟周期：<br>① LV 每帧单核查表 + D-Cache 维护在 60 fps (`16.6 ms`) / EVF 120 fps (`8.3 ms`) 下可能超预算。<br>② 静态 24MP NV16 同步阻塞在 `engine15e2` 提交线程，`CH` / `CH+` 高速连拍可能打满缓存。 | **已在 V6.3 纯卡载补齐预案（零桩改动）**：新增 **`实时取景预览: 高帧率`**（`lv_mode=2`，保留局部明暗增量的 `2×2` 查表，减少 75% 缓存查询；徽章 `L1-80F>`，[b_gate0_03_highfps_readonly_menu.png](../evidence/b_gate0_03_highfps_readonly_menu.png)）；Gate 2 仍需真机 `ZFLUT.LOG` 实测 `LV_MAX_US` / `JPEG_FULL_MAX_US` 并视结果决定是否启用 NEON。 |
| **R4** | **P1 → 已备只读保护** | 显示/编码线程内同步 VFS I/O 导致的优先级反转或死锁 | `zf_stub.c`: `try_load_plugin()`<br>`zf_plugin_main.c`: `save_config_core_locked()`, `shutter_quiet_frames` | `ZFLUT.BIN` 加载、快捷键切 `.cube`、防抖写 `ZFLUT.CFG` 在显示/编码任务中同步调用 VFS API；真机若与 `DCIM` 写入争用 VFS 锁可能卡顿或写卡异常。 | **已在 V6.3 纯卡载落地并实证**：<br>① 新增菜单开关 **`自动保存配置: 开 / 只读`** 与 `ZFLUT.CFG` `READONLY=1`（[route_b_gate0_report.json](../evidence/route_b_gate0_report.json) Case 3 实证冷启切槽+调强度 80% 全程 **`cfg_save_count=0` 且配置文件逐字节未变**）；<br>② 新增快门后 90 帧静默窗口（`SHUTTER_DEFER`），把防抖写推迟到避开 `DCIM` 写盘。 |
| **R5** | **P1 → 已双屏隔离加固** | 多核 SMP 并发竞态（双显示单元、`dedup[]`、4 MiB Cache） | `zf_plugin_main.c`: `dedup_try_claim()`, `lv_buf1_ptr`, `lv_unit_busy[2]`, `lv_unit_pingpong[2]` | ① 原本 LCD 与 EVF 共用同一组 `lv_buf` / `lv_pingpong`。<br>② `dedup[8]` 原本无锁。<br>③ `zf_stub_veneer_mcu` 在 MCU 栈上多占 112 B + C 栈帧。 | ① **Gate 0 + V6.3 已完成**：`dedup[]` 原子自旋锁 + `CNTVCT_EL0` 遥测；为显示单元 0/1 分配两块独立 `3.52 MiB` NV12 ping-pong 缓冲（`ALLOC_LV` / `ALLOC_LV1`）与独立 `lv_unit_busy[2]` / `lv_unit_pingpong[2]`，已通过 `eye-near` 接近传感器切换实测；<br>② Gate 2/3 仍需真机实测高频眼感切换与 MCU 栈裕量。 |
| **R6** | **P1 → 已原地复用加固** | `ZF_BUF_ALLOC` 堆容量与峰值内存压力 | `zf_plugin_main.c`: `select_slot_locked()` (`lut_inplace_reuse_count`) | 原本切换 LUT 先申请新 `4.21 MiB` 再释放旧块，瞬间峰值多吃 `4.21 MiB` 且制造堆碎片；在 96MP 像素位移、4K60 N-Log、C30 连拍等重负载下需实测余量。 | **已在 V6.3 纯卡载改为原地复用零碎片热切换**：先 `z8_ctl_disable()` 排空读者，再直接解析进同一块 `4.21 MiB` 缓冲（实测 `slot1_ptr == slot2_ptr == 0xa37f38200`，`ALLOC_STATS=2/1`，`Off` 完全释放至 `0x0`）。Gate 2 需继续在真机重负载模式下压测双缓冲余量。 |
| **R7** | **P1 → exFAT 仿真已闭环** | 真实大卡 exFAT、非 ASCII 文件名、写保护与热插拔 | `zf_plugin_main.c`: `zf_lut_dir_cb()`, `save_config_locked()`<br>`tools/exfat_helper.py`, `card_loader/tools/run_exfat_verification.py` | ① exFAT 无 8.3 短名，纯中文文件名 `.cube` 原本可能拼接空短名成无效目录路径。<br>② 512GB 大卡挂载慢于 LV 第 150 帧时可能错过首次加载。<br>③ 写保护锁开关（SD Lock）、拍摄中热拔卡、机内格式化存储卡场景未在真机验证。 | ① **已在隔离 `4 GiB` 原生 exFAT 虚拟卡实证通过（[route_b_exfat_report.json](../evidence/route_b_exfat_report.json)）**：<br>• `A:\LUT\ZFLUT.BIN` 正常挂载；无短名 ASCII 长文件名（`Fujifilm_800.z8c`、`TXD_Gold_Autumn.cube`、`SAMPLE33.z8c`）完整枚举（无 `~1` 截断）；<br>• 2 个纯中文非 ASCII exFAT 文件（`Sample_CJK_Film.cube`、`测试中文样片.cube`）被安全排除（零崩溃、零无效路径）；<br>• exFAT `ZFLUT.CFG` 防抖写回、按需 `ZFLUT.LOG`（`759 B`）导出及冷启动自动恢复（`L2-80F`、`cfg_saves_on_boot=0`）全部通过。<br>② Gate 2/3 真机仍需验证 64GB–512GB 实卡挂载延迟、物理写保护开关与热插拔。 |
| **R8** | **P2 → 我的菜单已闭环排除** | 菜单系统交互边缘场景（`我的菜单` 收藏 + 拔卡、触控、多语言） | `zf_plugin_menu.c`: `ZF_ITEM_3DLUT_ROW` (`0x5f00`), `zf_lut_picker_evg_stay` | ① 原本担心 `0x5f00` 被写入真机「我的菜单 / 最近的设定」后拔卡重启异常。<br>② 真机电容触摸屏滑动 37 行列表、34 种机身语言切换待真机实测。 | ① **Gate 0 已在 ZF-QEMU 视觉实证排除**：Nikon「我的菜单 → 添加项目」读取独立静态 ROM 表，不会列出 `3D LUT`；选中 LUT 后「最近的设定」亦保持空白，拔卡冷启 0 风险；<br>② Gate 3 真机实测电容触控与多语言。 |
| **R9** | **P2** | 色彩空间与特殊拍摄格式差异（sRGB / Adobe RGB / HLG HEIF / 像素位移 / HDMI） | `z8_lut_host.c`: `z8_cube_chroma()` (BT.601)<br>`zf_plugin_main.c`: `fmt != 1` / `vw > 1280` 门禁 | ① 当前插值使用整数 Full-Range BT.601，需在真机实拍色卡核验 **sRGB 与 Adobe RGB** 静态 JPEG 以及 **LCD / EVF LiveView NV12** 是否严格匹配 BT.601（或是否存在 BT.709 矩阵色偏）。<br>② 10-bit **HLG HEIF**、**像素位移 96MP**、**多重曝光**、**机内 RAW 处理**、**外接 1080p/4K HDMI** 需验证是否精准触发安全旁路而不花屏。 | Gate 3 使用 X-Rite ColorChecker / 实拍素材对比机内成片与电脑端 DaVinci Resolve / Photoshop 相同 `.cube` 导出结果（计算 $\Delta E$）；核实所有非标准模式均稳定旁路或正常调色。 |
| **R10** | **P0** | 固件小版本强耦合（严格锁定 C3.01） | 全项目 16+ 处硬编码 ROM/RAM 地址 | 永久桩与插件中所有函数入口、表地址（如 `0x40ca39bc`、`0x40c9cd64`、`0x40d2a7dc`、`0xa028cfb20` 等）严格绑定 **Nikon Zf C3.01**；任何其他版本（C1.x / C2.x / 未来 C3.02+）直接运行必然崩溃。 | `build_stub_eg.py` 强制校验 stock `eg.bin` 精确长度与 SHA-256；永久桩/文档显著标明仅限 C3.01；若后续升级固件，需重新符号定位并在 ZF-QEMU 全量回归后再适配。 |

---

## 3. 分门禁真机验证路线图（Go / No-Go Gates）

```mermaid
flowchart TD
    G0["Gate 0: 仿真内前置加固 (零真机风险)\n• 核查休眠唤醒 TTBR0_EL1\n• 永久桩加逃生键 + AT S1E1R / BBM 审计\n• 验证 My Menu 收藏后拔卡重启\n• 插件加 CNTVCT_EL0 真机诊断日志"]
    G1["Gate 1: 真机空卡基线 (仅永久 3.9KB 桩)\n• 备机 + 已验证可逆恢复通道\n• 不放 ZFLUT.BIN 测纯原厂行为\n• 休眠唤醒 / 连拍 / 视频 / 官版回退"]
    G2["Gate 2: 真机诊断加载 (只读 ZFLUT.BIN)\n• 仅换卡，零重复刷机\n• 实测 LV / 24MP 耗时与内存余量\n• 验证休眠唤醒与 exFAT 挂载"]
    G3["Gate 3: 真机全功能矩阵实测\n• 32 槽 / 强度 / OSD / A-B / 快捷键\n• CH 连拍 / EVF-LCD / HDMI / 触控\n• HLG HEIF 旁路与色卡 Delta-E 校验"]
    G4["Gate 4: 长时拷机与安全准入\n• 2h+ 混合实拍 500+ 张 RAW+JPG\n• 0 死机 / 0 坏图 / 0 卡损坏 / 0 泄漏\n• 锁定 C3.01 发布清单与回退手册"]

    G0 -->|"全部静态与 QEMU 验证通过"| G1
    G1 -->|"空卡 100% 原厂稳定 + 可回退官版"| G2
    G2 -->|"耗时/并发/唤醒/内存均达标"| G3
    G3 -->|"全模式矩阵 & 色彩校验通过"| G4
```

### Gate 0：仿真内前置加固（✅ 已全部完成并通过全量回归，2026-12-26）
以下 4 项均已在隔离 ZF-QEMU 中完成落地并通过 [run_gate0_hardening_verification.py](../card_loader/tools/run_gate0_hardening_verification.py)、[run_route_b_verification.py](../card_loader/tools/run_route_b_verification.py) 与 [run_route_b_stress.py](../card_loader/tools/run_route_b_stress.py) 三大套件 100% 验证（证据：[route_b_gate0_report.json](../evidence/route_b_gate0_report.json)、[b_gate0_01_escape_stock_menu.png](../evidence/b_gate0_01_escape_stock_menu.png)）：
1. **✅ 休眠唤醒页表审计与自愈**：静态反汇编 `eg.bin` + 3 核 GDB 实测确认 CPU 0/1/2 共享 `0xa028001a8` 指向的 `0xa04d88000` 主 DRAM 页表；同时在永久桩中内置零分配 `ensure_exec_wx_live()`，经 GDB 实测向 `l2_tbl[449]` 注入 `PXN=1` 块重置故障后实现 0 崩溃自愈（`wx_rearm_count=1`）。
2. **✅ 永久 EG 桩安全加固（`5,120 B` / `5.0 KiB`，`0` FP/SIMD）**：实现 `AT S1E1R` (`PAR_EL1`) 硬件物理地址校验、两阶段 L2→L3 W^X 拆分，并加入 **`DELETE`（垃圾桶键）开机物理逃生键**（实测插有效卡开机按住即 100% 原厂 49 行菜单启动，`load_rc=-99`）。
3. **✅ 菜单边界排除**：在 ZF-QEMU 中实测确认「我的菜单 → 添加项目」与「最近的设定」均不收录 `3D LUT` (`0x5f00`)，拔卡回退 0 风险。
4. **✅ 插件并发与诊断加固 + V6.3 纯卡载可靠性升级（R3–R6）**：`ZFLUT.BIN`（`53,484 B`，零永久桩改动）已完成原子 `dedup_try_claim()` 自旋锁、exFAT 空短名安全跳过计数器（`exfat_nonascii_skipped`）、`CNTVCT_EL0` 硬件计时遥测、原地复用零碎片热切换（`ALLOC_STATS=2/1`）、LCD/EVF 双显示单元独立 `3.52 MiB` ping-pong 缓冲（`ALLOC_LV` / `ALLOC_LV1`）、保留局部明暗增量的 `2×2` 高帧率取景模式（[b_gate0_03_highfps_readonly_menu.png](../evidence/b_gate0_03_highfps_readonly_menu.png)）、Gate 2 **`READONLY=1` 只读零写保护** + 快门静默窗口（Case 3 实证全程 `cfg_save_count=0` 且 `ZFLUT.CFG` 逐字节不变），以及 `3D LUT` 底行 **`导出状态日志`**（按下 `OK` 导出 `754 B` [sample_ZFLUT.LOG](../evidence/sample_ZFLUT.LOG) 并原地更新为 **`状态日志: 已保存`**：[b_gate0_02_diag_log_saved.png](../evidence/b_gate0_02_diag_log_saved.png)）。
5. **✅ 实拍画质对标基线（[compare_lut_quality.py](../tools/compare_lut_quality.py)）**：直接编译调用 `z8_lut_host.c` 对标桌面 Float64 四面体参考（[quality_benchmark_report.json](../evidence/quality_report/quality_benchmark_report.json)）：纯整数 LUT 插值达 **`69.43–81.70 dB`**（最大差 `1/255`，**`100.0%` $\Delta E < 1.0$**）；完整 24MP `6048×4032` NV16 (4:2:2) 对标 `Sample_CJK_Film.cube`（33³）达 **`45.94 dB`**、`mean ΔE = 0.466`、**`98.10%` $\Delta E < 1.0$**、4 MiB 缓存命中率 **`99.94%`**。

### Gate 1：真机硬件前提与「空卡永久桩」基线验证
- **硬件前提（不满足严禁推进）**：使用可承受试验风险的 **Zf C3.01 备机** + **已实测验证的官方固件恢复 / 卸载方案** + 严守 **EG-Only 边界**。
- **验证内容（SD/microSD 均不放 `ZFLUT.BIN`）**：
  - 正常开机、菜单确认为原厂 49 行；
  - 单拍、高速连拍、4K 视频、自动休眠 30 秒后按键唤醒、机身格式化存储卡、USB/SnapBridge 连接；
  - **必测回退**：直接刷回官方原厂 C3.01 固件，验证 100% 恢复出厂状态。
- **放行标准**：所有原厂功能零异常，且官版回退已实测闭环。

### Gate 2：真机只读诊断加载与性能/内存摸底（仅操作 SD 卡）
- **验证内容**：放入诊断版 `ZFLUT.BIN`（首轮先关闭 `ZFLUT.CFG` 写入、先测加载与单帧/单张计时），分别测试 32GB FAT32 与 64GB/256GB exFAT（Slot A SD + Slot B microSD）。
- **核心量化采集指标**：
  - `plugin_ready == 1` 与 4 KiB L3 W^X 加载成功率（含多次冷启与休眠唤醒）；
  - LiveView 单帧 NV12 调色 + Cache 维护耗时（对比 `16.6 ms` / `8.3 ms` 帧预算）；
  - 静态 24MP JPEG 4 层 NV16 调色 + Cache 维护总耗时；
  - 96MP 像素位移 / C30 连拍等重负载下的 `ZF_BUF_ALLOC` 剩余安全边际；
  - exFAT 挂载延迟（核对 LV 帧 30/75/150 检查点是否足够）与中文文件名行为。
- **放行标准**：无崩溃、唤醒正常、单帧与静态耗时在可控范围（若耗时偏高，在卡载 `ZFLUT.BIN` 中先完成优化再进 Gate 3）。

### Gate 3：真机全功能与色彩矩阵实测（纯换卡迭代）
- **交互与拍摄矩阵**：
  - 32 槽扫描、菜单连续调节（强度/快捷键/取景开关）、LiveView OSD 自动淡出、长按 `Fn` 原图 A/B 对比、4 种快捷键零误触；
  - 单拍 / CL / CH / CH+ / 静音与机械快门 / 闪光灯同步 / 延时拍摄 / RAW+Fine★ 双卡备份（验证 RAW 文件二进制与原厂一致，且 0% OSD 泄漏）；
  - LCD↔EVF 眼感高频切换、外接 HDMI、电容触控滑动、多语言、SD 写保护开关开启时的优雅降级；
  - 特殊模式安全旁路：10-bit HLG HEIF、视频模式、像素位移、多重曝光、机内 RAW 润饰。
- **色彩准确度验收**：
  - 同一场景 RAW+JPEG 实拍，将机内未动 RAW 在电脑端转为与机内一致的基准后套用同款 `.cube`，与机内直出 24MP LUT JPEG 做色卡与实景比对，确认色彩矩阵（BT.601 vs BT.709 / sRGB vs Adobe RGB）无明显色偏或色阶断层。

### Gate 4：长时可靠性拷机与最终准入
- **压力验收**：连续 2 小时以上室外/室内混合实拍（500+ 张 RAW+JPEG、20+ 次自动休眠唤醒、10+ 次热切 LUT 与调强度、多次切换双卡与开关机），记录机身温升、电池续航变化及 `ZFLUT.CFG` 写入次数。
- **最终放行标准**：**0 死机/重启、0 损坏照片、0 卡文件系统错误、0 内存泄漏**，并附带完整 C3.01 版本限定说明与一键退回原厂指南。

---

## 4. Gate 1 → Gate 2 准入核对清单与 Go / No-Go 量化阈值

> **前置红线（任何一条不满足，严禁进入真机测试）**：
> - 仅在可承受试验风险的 **Nikon Zf C3.01 备机** 上进行；
> - 已实测验证可逆的 **官方 C3.01 固件恢复 / 回退方案**；
> - 严守 **EG-Only 边界**（绝不触碰 Bootloader、`SNOR_USER`、出厂校准、NAND）；
> - 核验项目根目录 `SHA256SUMS.txt` 与 [all_regressions_report.json](../evidence/all_regressions_report.json) 全部为 `PASS`，且常驻 `eg-route-b-stub.bin` SHA-256 精确匹配 `bccbf0f21d6261773663acc03ecc5ac5932f19f5cda36e94b9c74884cce38cad`。

| 阶段 | 核对项 | 执行方式 | Go（放行）量化阈值 | No-Go（立即停手/回退）条件 |
| --- | --- | --- | --- | --- |
| **Gate 1** | 空卡原厂基线 | 不放 `ZFLUT.BIN` 开机 | 照片拍摄菜单严格 **49 行**；单拍/连拍/4K/USB 正常 | 菜单异常、死机、花屏、报错 |
| **Gate 1** | 休眠唤醒与物理逃生 | 自动休眠 30s 唤醒；插有效卡按住 `DELETE` 开机 | 唤醒零崩溃；按住 `DELETE` 稳定进原厂 49 行菜单 | 唤醒重启或逃生键失效 |
| **Gate 1** | 官方固件回退闭环 | 直接刷回官方原厂 C3.01 | 100% 恢复出厂状态且校验正常 | 无法回退原厂 |
| **Gate 2** | 只读包加载验证 | 解压 `ZF_SD_LUT_PACK_gate2_readonly_z8c.zip`（`READONLY=1`）到 Slot A SD / Slot B microSD | `ZFLUT.LOG` 拖入 WebUI Tab 3 体检：`load_rc=0`、`ESC=0`、`DEDUP_LOCK=0`、`CFG_SAVES=0` | `load_rc < 0` 或 `DEDUP_LOCK != 0` |
| **Gate 2** | LiveView 实时耗时 | 分别在 `LV_MODE=0`（标准）与 `LV_MODE=2`（高帧率）导出 `ZFLUT.LOG` | LCD 60fps `LV_MAX_US < 16,667 µs`；EVF 120fps `LV_MAX_US < 8,333 µs` | 明显掉帧或卡顿（先回退 `LV_MODE=2` 或 `1`，在卡载插件内启用 NEON 再测） |
| **Gate 2** | 24MP 静态编码与内存 | 单拍 + 连拍数张后导出 `ZFLUT.LOG` | `JPEG_FULL_MAX_US` 可控、`ALLOC_STATS` 原地复用正常、无 `ALLOC_LUT=0x0` 失败 | `load_rc=-13`（内存不足）或 `HITS_JPEG` 出现异常递增的 `invalid` |
| **Gate 2** | exFAT 实卡兼容 | 64GB/256GB exFAT 实卡冷启 & 写保护锁测试 | 纯 ASCII 长名 `.z8c/.cube` 正常枚举；无无效路径崩溃 | 大卡挂载超时错过第 150 帧（需调整卡载等待策略） |
