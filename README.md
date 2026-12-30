# Nikon Zf 机内 3D LUT + 柔光/HDF + 胶片质感插件（源码版）

> [!CAUTION]
> **免责声明 / Disclaimer**：本项目为**非官方开源研究项目**，与尼康公司（Nikon Corporation）无任何关联或背书。代码按 **`GPL-3.0-only`**「按原样（AS IS）」提供，不提供任何担保。使用、编译或部署本项目的全部风险（包括但不限于故障、数据丢失、丧失保修或错误操作导致变砖）均由使用者自行承担。完整条款请务必先阅读 **[DISCLAIMER.md](DISCLAIMER.md)** 与防变砖红线 **[AGENTS.md](AGENTS.md)**。

> [!WARNING]
> **强提示：项目仍在持续优化当中，不保证一定没有 BUG（Active WIP / Beta）**：本项目目前仍处于积极优化与实机迭代阶段，**不保证零 BUG**。在极端高速连拍、特定 SD/SDXC 卡、冷启动边界时序或未覆盖的菜单/状态组合下，仍可能出现闪烁、卡顿、异常或死机。**请勿用于不可重拍的重要拍摄或商业工作流**；遇异常请按 **[TROUBLESHOOTING.md](TROUBLESHOOTING.md)** 自救恢复。

> **说明**：本仓库为**纯脱敏源码发布版**，**不包含**任何预编译 `.BIN` 插件、Nikon 原厂固件、NOR 备份、密钥、个人样张或商业 LUT 文件。如需使用，请按下方说明自行从源码编译。

---

## 1. 当前版本与核心功能（`ZFLUT-V8.7.4-FILM` / ABI v3）

基于常驻极简 EG 底包桩（ABI v3）之上的**纯 SD 卡加载 AArch64 PIE 插件（`ZFLUT.BIN`）**：

- **机内 3D LUT**：自动枚举 SD 卡 `LUT/` 下最多 `32` 个 `.cube` / `.cub` / `.z8c` LUT，支持 `0%–100%` 强度调节、长按 `Fn` 原图 A/B 对比、浮条 OSD 提示、云创/优化校准状态隔离恢复、`READONLY=1` 只读保护。
- **4 种工作模式（`LV_MODE`）**：
  - `Mode 0`（`DUAL_HW`）：双硬件直出管线（开销最低，开放全部互斥功能组合）；
  - `Mode 1`：真 3D 实时取景 + 真 3D 静态成片（NEON 加速）；
  - `Mode 2`：仅成片真 3D 模式（最小取景开销）；
  - `Mode 3`：硬件取景 + 真 3D 静态成片（V8.6.6+ 新增）。
- **胶片光学与质感管线**（纯 SD 卡插件层）：
  - **柔光 / HDF（10 档）**：白柔 `1/4, 1/2, 1`、黑柔 `1/4, 1/2, 1`、双尺度 IIR HDF `Lo/Md/Hi`（取景 + 成片）；
  - **仿真胶片颗粒（7 档）**：彩负 / 黑白 `Lo/Md/Hi`（各向同性银盐聚团与密度曲线）；
  - **随机流光（9 档 / 真 3D 下 5 档）**：盲盒后台成片模式（1～4 档）与实时所见即所得取景模式（5～8 档，2D `C²` 三次 B 样条多光斑）；
  - **石英日期水印**：**已于 V8.6.8 移除**（交由 `QHXWL/zf-mods` 的 `48-date-stamp` 模块负责，不再在插件内提供）。
- **V8.7.0 → V8.7.4 关键性能与稳定性进展**：
  - **真 3D 取景提速与防撕裂**：`8x4` NV12 / `8x2` NV16 色度复用 + `dy1d_64` 64-bin 亮度增量表（2×`tbl`），实测 LCD 取景 `LV3D ≈ 5.37 / 6.77 ms`；`fx_direct_y_pa` 剥离高地址别名并增加 DMA 撕裂防护。
  - **取消误触发的单拍降帧节流**：移除 RAW+JPEG 单拍 11 fps 节流，改为按排队深度分级退让。
  - **根治 150 Hz OSD 徽章风暴且零闪烁**：从 Slot 13 热路径与 60 Hz `tick` 移除徽章同步，改为单显示单元 60 Hz VSync 守卫（`zf_osd_badge_sync_unit`）+ 5 点快速探针，兼顾流畅帧率与图标零闪烁。
  - 完整变更见 [zf-photo-lut/docs/CHANGELOG_V8.md](zf-photo-lut/docs/CHANGELOG_V8.md)。

---

## 2. 重要注意事项：功能互锁禁用规则与真 3D 快门节奏提醒

> [!IMPORTANT]
> **请务必在实拍前了解以下保护性互锁规则与快门节奏要求！**

### 2.1 某些功能开启后，某些互斥功能会自动禁用 / 隐藏

为防止内存带宽争抢、双重效果叠加或原厂硬件信号量超时，插件内置了以下自动互锁机制（**属于主动保护，非故障**）：

| 触发条件 | 被自动禁用 / 隐藏的功能 | 原因与说明 |
| --- | --- | --- |
| **真 3D 模式（Mode 1 / 2 / 3）下开启柔光 / HDF** | **插件仿真胶片颗粒**自动关闭 | 防止单张 24MP 硬件 JPEG 超时（柔光优先） |
| **真 3D 模式（Mode 1 / 2 / 3）下开启仿真胶片颗粒** | **柔光 / HDF** 自动关闭 | 与上一条双向互斥；仅 **Mode 0（双硬件直出）** 允许同时叠加柔光/HDF + 仿真颗粒 |
| **开启相机「原厂照片胶片颗粒」**（全模式通用） | **插件仿真胶片颗粒**自动禁用（菜单开启会被置关，成片跳过） | 避免原厂颗粒与插件颗粒双重叠加 |
| **处于真 3D 模式（Mode 1 / 2 / 3）** | **「流光实时取景预览」禁用**（菜单由 9 项收敛为 5 项，原选 5～8 档自动降级为对应 1～4 档后台合成） | 仅保留后台成片流光以保证取景流畅；仅 **Mode 0（双硬件直出）** 开放完整 9 项含实时预览流光 |
| **高速连拍（HSFC / C15 / C30）或视频模式** | 照片插件特效管线自动旁路 | 保障高速连拍与录像管线稳定 |
| **日期水印功能** | 已从插件移除 | 避免与 `QHXWL/zf-mods`（`48-date-stamp`）冲突重复 |

### 2.2 真 3D 模式快门节奏强提示（防掉帧保护 / 防死机保护）

> [!WARNING]
> **开启真 3D 模式（Mode 1 / Mode 2 / Mode 3）后，请勿按快门过快！**
> - 真 3D 模式下每张 24MP 成片均需 CPU/NEON 后台计算与缓存写回；若短时间内连续快速按快门导致**后台任务积压过多**，会触发系统的**实时取景掉帧保护 / 降级保护**（表现为取景帧率下降、读写灯长时间常亮）。
> - 极端积压情况下，甚至可能触及原厂硬件 JPEG `1000ms / 3000ms` 信号量超限，从而**触发死机或「快门已关闭」保护**。
> - **使用建议**：真 3D 模式下请保持舒缓的单拍节奏（留意读写指示灯熄灭后再按下一张）；若需要连续快拍或同时开启柔光 + 颗粒 + 实时流光，请切换至 **Mode 0（双硬件直出）**。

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
  --abi-version 3 --plugin-version 874 --tag ZFLUT-V8.7.4-FILM `
  --out build_out\ZFLUT_V874.BIN
```

Linux / macOS / WSL 示例：

```bash
export ZF_AARCH64_GCC_BIN="/path/to/xpack-aarch64-none-elf-gcc-15.2.1-1.1/bin"
python3 zf-photo-lut/card_loader/tools/build_plugin.py   --abi-version 3 --plugin-version 874 --tag ZFLUT-V8.7.4-FILM   --out build_out/ZFLUT_V874.BIN
```

> 提醒：编译产物为对应 ABI v3 的纯 SD 卡插件；部署前请先备份卡内旧版 `LUT/ZFLUT.BIN`，勿改动 `DCIM/` 与已有 `LUT/ZFLUT.CFG`。

---

## 5. 仓库目录结构

```text
README.md                               项目说明、功能互锁/快门节奏提醒、免责摘要与编译指南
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
    plugin/                             V8.7.4 卡载插件 C/ASM/LD 源码
    stub/                               常驻极简 EG 底包桩参考源码
    tools/                              插件/底包编译脚本与 LUT 工坊工具
  src/                                  Route A 核心 LUT 算法与控制平面源码
  tools/                                .cube 预检/降采样/.z8c 打包与辅助脚本
  docs/                                 架构文档、风险清单、使用手册与 V8 更新日志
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
