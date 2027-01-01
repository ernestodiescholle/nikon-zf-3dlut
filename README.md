# Nikon Zf 机内 3D LUT + 柔光/HDF + 胶片质感插件（源码版）

> [!CAUTION]
> **免责声明 / Disclaimer**：本项目为**非官方开源研究项目**，与尼康公司（Nikon Corporation）无任何关联或背书。代码按 **`GPL-3.0-only`**「按原样（AS IS）」提供，不提供任何担保。使用、编译或部署本项目的全部风险（包括但不限于故障、数据丢失、丧失保修或错误操作导致变砖）均由使用者自行承担。完整条款请务必先阅读 **[DISCLAIMER.md](DISCLAIMER.md)** 与防变砖红线 **[AGENTS.md](AGENTS.md)**。

> [!WARNING]
> **强提示：项目仍在持续优化当中，不保证一定没有 BUG（Active WIP / Beta）**：本项目目前仍处于积极优化与实机迭代阶段，**不保证零 BUG**。在极端高速连拍、特定 SD/SDXC 卡、冷启动边界时序或未覆盖的菜单/状态组合下，仍可能出现闪烁、卡顿、异常或死机。**请勿用于不可重拍的重要拍摄或商业工作流**；遇异常请按 **[TROUBLESHOOTING.md](TROUBLESHOOTING.md)** 自救恢复。

> **说明**：本仓库为**纯脱敏源码发布版**，**不包含**任何预编译 `.BIN` 插件、Nikon 原厂固件、NOR 备份、密钥、个人样张或商业 LUT 文件。如需使用，请按下方说明自行从源码编译。

---

## 1. 当前版本与核心功能（`ZFLUT-V8.8.6-FILM` r5 / ABI v3）

基于常驻极简 EG 底包桩（ABI v3）之上的**纯 SD 卡加载 AArch64 PIE 插件（`ZFLUT.BIN`）**：

- **机内 3D LUT**：自动枚举 SD 卡 `LUT/` 下最多 `32` 个 `.cube` / `.cub` / `.z8c` LUT，支持 `0%–100%` 强度调节、长按 `Fn` 原图 A/B 对比、浮条 OSD 提示、云创/优化校准状态隔离恢复、`READONLY=1` 只读保护。
- **4 种工作模式（`LV_MODE`）**：
  - `Mode 0`（`DUAL_HW`）：双硬件直出管线（开销最低，开放全部特效叠加）；
  - `Mode 1`：真 3D 实时取景 + 真 3D 静态成片（NEON 加速）；
  - `Mode 2`：仅成片真 3D 模式（最小取景开销）；
  - `Mode 3`：硬件取景 + 真 3D 静态成片。
- **胶片光学、底图与影调管线**（纯 SD 卡插件层）：
  - **柔光 / HDF（10 档）**：白柔 `1/4, 1/2, 1`、黑柔 `1/4, 1/2, 1`、双尺度 IIR HDF `Lo/Md/Hi`（取景 + 成片）；
  - **仿真胶片颗粒（7 档）**：彩负 / 黑白 `Lo/Md/Hi`（各向同性银盐聚团与密度曲线）；
  - **随机流光（9 档 / 真 3D 下 5 档）**：盲盒后台成片模式（1～4 档）与实时所见即所得取景模式（5～8 档）；
  - **底图优化校准 + 影调微调**：内置 Standard / Neutral / Flat 预设、`Contrast / Saturation / Brightness` 调节与全模式统一 `POST_GAMMA`（`0.75..1.25`）；
  - **石英日期水印**：**已于 V8.6.8 移除**（交由 `QHXWL/zf-mods` 的 `48-date-stamp` 模块负责，不再在插件内提供）。
- **V8.7.5 → V8.8.6 r5 关键进展**：
  - **V8.8.3 / V8.8.4**：`.text` 安全瘦身、优化校准底图预设、影调微调与全模式 `POST_GAMMA`（`0.75..1.25`）。
  - **V8.8.5**：修复 `set_strength_locked()` 旧 4 MiB 清零越界、将 `bake_lv3d_lut_locked` 纳入写锁并修正 `generation` 递增时机；以扇区对齐 `read_exact_at` 修复 SDHCI ADMA2 64B 伪共享导致的 `ZFLUT.CACHE` 读取失败；消除即时回放退出 1 帧原图闪现。
  - **V8.8.6 r5**：新增**自适应 6 档连拍快门护栏**（基于尼康原生 Release-Control SW2 抑制 API `0x40f9a10c` → `0x40fa1948`/`0x40fa19bc` `bit 30`，含队列空检查防洪泛与 `dmb ish` 跨任务竞态闭合）；在真 3D 模式下**变灰锁定尼康原生「包围曝光」**（`0x2b6e` / `pid 0x8d`，不写入相机属性）。
  - 完整变更见 [zf-photo-lut/docs/CHANGELOG_V8.md](zf-photo-lut/docs/CHANGELOG_V8.md)；完整互锁说明见 [zf-photo-lut/docs/FEATURE_INTERLOCKS_V886.md](zf-photo-lut/docs/FEATURE_INTERLOCKS_V886.md)。

---

## 2. 功能互锁规则与自适应 6 档连拍快门护栏

> [!IMPORTANT]
> **以下互锁与限速均为主动保护机制（非故障），不修改相机出厂校准/NVRAM 属性。完整细节见 [FEATURE_INTERLOCKS_V886.md](zf-photo-lut/docs/FEATURE_INTERLOCKS_V886.md)。**

### 2.1 功能互锁矩阵

| 主动状态 / 触发条件 | 被自动禁用 / 旁路 / 降档的功能 | 说明 |
| --- | --- | --- |
| **视频模式（`shoot_mode != 0`）** | 3D LUT、柔光/HDF、插件颗粒、漏光、连拍护栏、i 菜单重定向全部旁路 | 100% 保持原厂视频管线行为 |
| **拍照 + 黑白模式（`bw_mode != 0`）** | 3D LUT 旁路且不锁优化校准 | 柔光/HDF、颗粒、漏光仍可用，连拍护栏按非真 3D 档位计算 |
| **拍照 + 彩色 + 激活 3D LUT** | 照片菜单/我的菜单中的「设定优化校准（含尼康云创）」「管理优化校准」「设定优化校准(HLG)」变灰锁定；i 菜单点击彩色优化校准磁贴重定向至 3D LUT 选择器 | 关闭 LUT 或切黑白/视频后自动解锁 |
| **真 3D 模式（Mode 1 / 2 / 3）下柔光/HDF ↔ 插件颗粒** | 两者双向互斥，开启其一时另一项变灰；切换进入或开机冲突时**柔光/HDF 优先**（自动清零插件颗粒） | 仅 **Mode 0（双硬件直出）** 允许柔光/HDF 与插件颗粒叠加 |
| **真 3D 模式（Mode 1 / 2 / 3）下的随机漏光** | 隐藏并禁用实时取景预览档（`5..8`），自动降档为对应仅照片后台合成档（`1..4`） | 仅 **Mode 0** 开放 `0..8` 全部档位 |
| **真 3D 模式（Mode 1 / 2 / 3）下的「包围曝光」**（V8.8.6 r5） | 照片拍摄菜单第 40 行（`0x2b6e`）与 `pid 0x8d`（含我的菜单）变灰禁用 | 不写相机属性：①进入真 3D 前已手动开启的包围曝光不会自动关闭（建议先手动关掉）；②i 菜单自定义磁贴建议上机确认 |
| **尼康原生「胶片颗粒选项」↔ 插件颗粒（全模式）** | 双向互斥，**原生颗粒优先**（原生开时插件颗粒变灰并清零；插件颗粒开时原生菜单行 `0x2d52` / `pid 0x79` 变灰） | 避免双重颗粒叠加，始终保留退出路径 |
| **快捷键 / 成片处理 / 只读保护** | `Fn+拨盘` / `录像键` / `AE-L` 仅在 LiveView 生效；`still_in_flight` 期间延迟切槽与调强度；`READONLY=1` 屏蔽后台 `ZFLUT.CFG` 自动写入 | 避免菜单误触、并发死锁与无意义 SD 卡写入 |

### 2.2 自适应 6 档连拍快门护栏（V8.8.6 r5）

基于尼康原生 Release-Control SW2 抑制 API（仅作用于**拍照 + 普通连拍 `CL`/`CH`/`H+`**；单拍 `S`、自拍、视频不拦截）：

| 档位 | 条件组合 | 连拍策略 | 最小帧间隔 |
| --- | --- | --- | :---: |
| **Tier 1** | `C15` / `C30` 高速画面捕捉（HSFC） | 0 ms 硬件 MIPU 接管，**不限速** | `0 ms` |
| **Tier 2** | Mode 0（或 LUT 关）且无柔光/颗粒（含仅漏光） | **不限速** | `0 ms` |
| **Tier 3** | Mode 0 + 仅颗粒 | 限速 **≤ 4 FPS** | `250 ms` |
| **Tier 4** | Mode 0 + 仅柔光/HDF | 限速 **≤ 3 FPS** | `333 ms` |
| **Tier 5a** | 纯真 3D（无柔光/颗粒，含仅漏光） | 限速 **≤ 2 FPS** | `500 ms` |
| **Tier 5b** | Mode 0 + 柔光/HDF + 颗粒 | 限速 **≤ 2 FPS** | `500 ms` |
| **Tier 6** | **真 3D + 柔光/HDF** 或 **真 3D + 颗粒** | **软件锁死单拍**（按住只拍 1 张，抬手解锁） | `9999 ms` |

- **CL 低速夹紧**：绝不加速用户设定的更慢 `CL` 档位（如 `1–3 FPS`）。
- **防洪泛与防死锁**：150 ms 重发看门狗仅在释放队列为空（`0x0a03cd8c90 == 0`）时补发；`dmb ish`（`__ATOMIC_SEQ_CST`）闭合抬手与投递 SET 间的跨任务竞态；每次 tick 复核 `GPIO 0x24` 并设 30 秒硬超时自动解锁。

> [!WARNING]
> **真 3D 模式仍建议留意读写灯节奏**。r5 已完成宿主单元测试（11/11 PASS）与反汇编审计，仍待更多实机场景长期回归；如遇异常请按下方方式自救恢复。

---

## 3. 出问题怎么办（快速自救）

1. **物理逃生键**：开机时按住机身 **`DELETE`（垃圾桶）** 键不放 → 跳过加载插件（`load_rc=-99`），100% 原厂启动。
2. **死机 / 读卡灯常亮 / 快门已关闭**：关机 → **拔电池静置 10～15 秒冷复位** → 拔出 SD 卡优先备份 `DCIM/`。
3. **无痕移除**：删除或重命名 SD 卡中的 `LUT/ZFLUT.BIN` 即可完全停用插件。
4. **重置配置**：删除 `LUT/ZFLUT.CFG`（不会影响你的 `.cube`/`.z8c` 和 `DCIM/` 照片）。
5. **完整排查与错误码表**：请参阅 **[TROUBLESHOOTING.md](TROUBLESHOOTING.md)**。

---

## 4. 从源码编译 `ZFLUT.BIN`

环境要求：
- **Python 3.8+**
- **xPack AArch64 bare-metal GCC `15.2.1-1.1`**（`aarch64-none-elf-gcc`）

编译器定位顺序：`ZF_AARCH64_GCC_BIN` 环境变量 → `<repo_root>/toolchain/xpack-aarch64-none-elf-gcc-15.2.1-1.1/bin` → 系统 `PATH`。

Windows PowerShell 示例：

```powershell
$env:ZF_AARCH64_GCC_BIN = "C:\path\to\xpack-aarch64-none-elf-gcc-15.2.1-1.1\bin"
python zf-photo-lut\card_loader\tools\build_plugin.py `
  --abi-version 3 --plugin-version 886 --tag ZFLUT-V8.8.6-FILM `
  --out build_out\ZFLUT_V886.BIN
```

Linux / macOS / WSL 示例：

```bash
export ZF_AARCH64_GCC_BIN="/path/to/xpack-aarch64-none-elf-gcc-15.2.1-1.1/bin"
python3 zf-photo-lut/card_loader/tools/build_plugin.py \
  --abi-version 3 --plugin-version 886 --tag ZFLUT-V8.8.6-FILM \
  --out build_out/ZFLUT_V886.BIN
```

> 提醒：编译产物为对应 ABI v3 的纯 SD 卡插件；部署前请先备份卡内旧版 `LUT/ZFLUT.BIN`，勿改动 `DCIM/` 与已有 `LUT/ZFLUT.CFG`。

---

## 5. 仓库目录结构

```text
README.md                               项目说明、功能互锁/6档快门护栏、免责摘要与编译指南
DISCLAIMER.md                           完整免责声明与风险告知（中英双语）
TROUBLESHOOTING.md                      紧急恢复、常见问题排查与错误码表
AGENTS.md                               Priority-0 硬件防变砖硬性红线
ATTRIBUTION.md                          开源许可与上游致谢说明
LICENSE                                 GPL-3.0-only 完整许可证
requirements.txt                        可选 Python 工具依赖
.gitignore                              敏感文件与二进制拦截规则
.agents/                                SAPP 防变砖机械拦截钩子配置与脚本
zf-photo-lut/
  card_loader/
    include/zf_card_abi.h               冻结 ABI v3 契约（底包桩 <-> 卡载插件）
    plugin/                             V8.8.6 r5 卡载插件 C/ASM/LD 源码（含底图与 POST_GAMMA 头文件）
    stub/                               常驻极简 EG 底包桩参考源码
    tools/                              插件/底包编译脚本与 LUT 工坊工具
  src/                                  Route A 核心 LUT 算法与控制平面源码
  tools/                                .cube 预检/降采样/.z8c 打包与辅助脚本
  docs/                                 架构文档、互锁说明、V-Log 评估、风险清单与 V8 更新日志
```

---

## 6. 隐私与安全边界

本仓库已严格排除并审计清理以下内容（详见 [.gitignore](.gitignore)）：
- Nikon 原厂固件、Bootloader、EG / Upper NOR 备份、`SNOR_USER` 校准数据及密钥；
- 个人拍摄照片、真实 SD 卡日志/配置文件、本地私人路径；
- 第三方商业 LUT 包；
- 所有预编译二进制（`.BIN` / `.elf` / `.o` / `.exe`）。

## 7. 开源许可与致谢

- 许可证：**`GPL-3.0-only`**（[LICENSE](LICENSE)）
- 致谢：**`Wayne-u/z52-fxcore`**（第一优先参考）与 **`YCX81/z8-extended`**（第二优先参考），详情见 [ATTRIBUTION.md](ATTRIBUTION.md)。
