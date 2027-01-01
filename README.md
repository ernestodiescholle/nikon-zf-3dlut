# Nikon Zf 机内 3D LUT + 柔光/HDF + 胶片质感插件（源码版）

> [!CAUTION]
> **免责声明 / Disclaimer**：本项目为**非官方开源研究项目**，与尼康公司（Nikon Corporation）无任何关联或背书。代码按 **`GPL-3.0-only`**「按原样（AS IS）」提供，不提供任何担保。使用、编译或部署本项目的全部风险（包括但不限于故障、数据丢失、丧失保修或错误操作导致变砖）均由使用者自行承担。完整条款请务必先阅读 **[DISCLAIMER.md](DISCLAIMER.md)** 与防变砖红线 **[AGENTS.md](AGENTS.md)**。

> [!WARNING]
> **强提示：项目仍在持续优化当中，不保证一定没有 BUG（Active WIP / Beta）**：本项目目前仍处于积极优化与实机迭代阶段，**不保证零 BUG**。在极端高速连拍、特定 SD/SDXC 卡、冷启动边界时序或未覆盖的菜单/状态组合下，仍可能出现闪烁、卡顿、异常或死机。**请勿用于不可重拍的重要拍摄或商业工作流**；遇异常请按 **[TROUBLESHOOTING.md](TROUBLESHOOTING.md)** 自救恢复。

> **说明**：本仓库为**纯脱敏源码发布版**，**不包含**任何预编译 `.BIN` 插件、Nikon 原厂固件、NOR 备份、密钥、个人样张或商业 LUT 文件。如需使用，请按下方说明自行从源码编译。

> [!NOTE]
> **English Guide (Stock C 3.01, Look Tuning, `.rcp` Recipes & Recovery):** See **[zf-photo-lut/docs/LOOK_TUNING_AND_STOCK_C301_GUIDE.md](zf-photo-lut/docs/LOOK_TUNING_AND_STOCK_C301_GUIDE.md)** for full English build/install steps, Stock C 3.01 bugfixes, the Fujifilm-style `Look Tuning` submenu and `.rcp` recipe format, safety disclaimers, and how to return 100% to stock firmware.

---

## 1. 当前版本与核心功能（`ZFLUT-V8.4.9-FILM` / ABI v3）

基于常驻极简 EG 底包桩（ABI v3）之上的**纯 SD 卡加载 AArch64 PIE 插件（`ZFLUT.BIN`）**：

- **机内 3D LUT**：自动枚举 SD 卡 `LUT/` 下最多 `32` 个 `.cube` / `.cub` / `.z8c` LUT，支持 `0%–100%` 强度调节、长按 `Fn` 原图 A/B 对比、浮条 OSD 提示、云创/优化校准状态隔离恢复、`READONLY=1` 只读保护。
- **多种实时取景模式**：
  - `Mode 0`：双硬件管线；
  - `Mode 1`：`17³` NEON 实时真 3D LUT 取景 + 静态成片真 3D LUT；
  - `Mode 2`：仅成片模式（最小取景开销）。
- **胶片光学与质感管线**（纯 SD 卡插件层）：
  - **柔光 / HDF（10 档）**：白柔 `1/4, 1/2, 1`、黑柔 `1/4, 1/2, 1`、双尺度 IIR HDF `Lo/Md/Hi`（取景 + 成片）；
  - **胶片颗粒（7 档，仅成片）**：彩负 / 黑白 `Lo/Md/Hi`（各向同性银盐聚团与密度曲线）；
  - **随机流光（9 档）**：盲盒成片模式与实时所见即所得取景模式（2D `C²` 三次 B 样条多光斑）；
  - **石英日期水印（5 档）**：读取机身 RTC 渲染复古 7 段数码管橙色辉光时间戳。
- **V8.4.9 关键稳定性修复**：
  - **根治冷启动偶发取景闪烁与画面跳变**：废除原地改写原厂 4 槽 ISP 环形缓冲，改为 **4 槽独立影子显存池（`4 × 3.0 MiB = 12.0 MiB`）+ NEON 只读源到影子槽零额外拷贝直出** + VSync 锁存物理地址排他选槽 + `cfg_loaded` 启动原子门控（`LV_DIAG` 新增 `/S4:<grades>`）；
  - 保留 V8.4.7 / V8.4.8 修复：全部 5 个后加菜单解耦静音模式锁定（`vtbl[3] = 0`）、移除 `DISPVDSR`（`4 KiB` 栈）VSync 重负载调色、修正 `ZF_DISP_DIRECT_CTRL = 0x1200u`、修复 RAW+JPEG 连拍计账与去重竞态。
  - 详见 [zf-photo-lut/docs/CHANGELOG_V8.md](zf-photo-lut/docs/CHANGELOG_V8.md)。

---

## 2. 出问题怎么办（快速自救）

1. **物理逃生键**：开机时按住机身 **`DELETE`（垃圾桶）** 键不放 → 跳过加载插件（`load_rc=-99`），100% 原厂启动。
2. **死机 / 读卡灯常亮**：关机 → **拔电池静置 10～15 秒冷复位** → 拔出 SD 卡优先备份 `DCIM/`。
3. **无痕移除**：删除或重命名 SD 卡中的 `LUT/ZFLUT.BIN` 即可完全停用插件。
4. **重置配置**：删除 `LUT/ZFLUT.CFG`（不会影响你的 `.cube`/`.z8c` 和 `DCIM/` 照片）。
5. **完整排查与错误码表**：请参阅 **[TROUBLESHOOTING.md](TROUBLESHOOTING.md)**。

---

## 3. 从源码编译 `ZFLUT.BIN`

环境要求：
- **Python 3.8+**
- **xPack AArch64 bare-metal GCC `15.2.1-1.1`**（`aarch64-none-elf-gcc`）

编译器定位顺序：`ZF_AARCH64_GCC_BIN` 环境变量 → `<repo_root>/toolchain/xpack-aarch64-none-elf-gcc-15.2.1-1.1/bin` → 系统 `PATH`。

Windows PowerShell 示例：

```powershell
$env:ZF_AARCH64_GCC_BIN = "C:\path\to\xpack-aarch64-none-elf-gcc-15.2.1-1.1\bin"
python zf-photo-lut\card_loader\tools\build_plugin.py `
  --abi-version 3 --plugin-version 849 --tag ZFLUT-V8.4.9-FILM `
  --out build_out\ZFLUT_V849.BIN
```

Linux / macOS / WSL 示例：

```bash
export ZF_AARCH64_GCC_BIN="/path/to/xpack-aarch64-none-elf-gcc-15.2.1-1.1/bin"
python3 zf-photo-lut/card_loader/tools/build_plugin.py   --abi-version 3 --plugin-version 849 --tag ZFLUT-V8.4.9-FILM   --out build_out/ZFLUT_V849.BIN
```

> 提醒：编译产物为对应 ABI v3 的纯 SD 卡插件；部署前请先备份卡内旧版 `LUT/ZFLUT.BIN`，勿改动 `DCIM/` 与已有 `LUT/ZFLUT.CFG`。

---

## 4. 仓库目录结构

```text
README.md                               项目说明、免责摘要与编译指南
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
    plugin/                             V8.4.9 卡载插件 C/ASM/LD 源码
    stub/                               常驻极简 EG 底包桩参考源码
    tools/                              插件/底包编译脚本与 LUT 工坊工具
  src/                                  Route A 核心 LUT 算法与控制平面源码
  tools/                                .cube 预检/降采样/.z8c 打包与辅助脚本
  docs/                                 架构文档、风险清单、使用手册与 V8 更新日志
```

---

## 5. 隐私与安全边界

本仓库已严格排除并审计清理以下内容（详见 [.gitignore](.gitignore)）：
- Nikon 原厂固件、Bootloader、EG / Upper NOR 备份、`SNOR_USER` 校准数据及密钥；
- 个人拍摄照片、真实 SD 卡日志/配置文件、本地私人路径；
- 第三方商业 LUT 包；
- 所有预编译二进制（`.BIN` / `.elf` / `.o` / `.exe`）。

## 6. 开源许可与致谢

- 许可证：**`GPL-3.0-only`**（[LICENSE](LICENSE)）
- 致谢：**`Wayne-u/z52-fxcore`**（第一优先参考）与 **`YCX81/z8-extended`**（第二优先参考），详情见 [ATTRIBUTION.md](ATTRIBUTION.md)。
