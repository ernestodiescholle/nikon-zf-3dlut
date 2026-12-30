# Nikon Zf (C3.01) 机内 3D LUT 使用手册与排障指南

> **重要安全边界声明**：本手册对应的全部功能与回归数据均基于**隔离 ZF-QEMU 模拟器**验证，尚未连接、刷入或实测任何真机。真机风险登记与分阶段准入计划请参阅 [REAL_HARDWARE_RISK_AND_ROADMAP.md](REAL_HARDWARE_RISK_AND_ROADMAP.md)。

---

## 1. 版本基线与安全边界

| 路线 | 定位 | 核心组成 | 关键哈希 / 体积 |
| --- | --- | --- | --- |
| **Route B（主力，V6.3）** | `card_loader/` | 常驻极简 EG 底包 + SD/microSD 卡加载 PIE 插件 `ZFLUT.BIN` | 底包 cave：`5,120 B`（`5.0 KiB`，`stub_sha256`: `471500fb378816ddf409e42848aa96cadf1fe93b0fced94bf17d2aac7bccd7d0`）；<br>封装 `eg-route-b-stub.bin`：`bccbf0f21d6261773663acc03ecc5ac5932f19f5cda36e94b9c74884cce38cad`；<br>`ZFLUT.BIN`：`53,484 B`（SHA-256: `b245f33d6dca19cfa6296d8a0ec449841a6f64c9d6d87958be4cdd2561dea687`，CRC-32: `0xda2f9a53`，`75,568 B` DRAM，`43` 条纯 `R_AARCH64_RELATIVE`，`0` FP/SIMD，`0` 未定义符号） |
| **Route A（保留，V5）** | `src/` | 一体式 EG 运行时 | `28,204 B`（原样保留，未作改动） |

- **严格只读边界**：Bootloader、`SNOR_USER`、校准区与 NAND 全程只读；配置持久化采用卡内 `ZFLUT.CFG`，不修改机身内部非易失配置。
- **许可证**：`GPL-3.0-only`（见 [LICENSE](../LICENSE) 与 [ATTRIBUTION.md](../ATTRIBUTION.md)）。
- **卡加载优势**：`ZFLUT.BIN` 在运行前会经过 IEEE CRC-32 校验，并通过 L2→L3 4 KiB 粒度硬件 W^X 映射执行（`.text/.rodata` 只读可执行、`.bss` 可读写不可执行），与相邻堆页物理隔离；日常升级只需更换卡上的 `ZFLUT.BIN`。

---

## 2. SD / microSD 卡目录结构、32 槽位上限与命名 / 字库规范

### 2.1 推荐目录布局

将导出包（`ZF_SD_LUT_PACK_*.zip`）解压后，把 `LUT` 文件夹放到 SD 卡（`A:\`）或 microSD 卡（`B:\`）根目录：

```text
A:\ (或 B:\)
└── LUT\
    ├── ZFLUT.BIN           # V6.3 机内插件（必需）
    ├── ZFLUT.CFG           # 可选配置文件（READONLY=0/1 等）
    ├── ZFLUT.LOG           # 在机身点击「导出状态日志」后按需生成
    ├── SAMPLE33.cube        # 3D LUT 文件（建议纯 ASCII 文件名）
    ├── WARMFILM.cube
    └── ...                 # 最多 32 个有效 LUT
```

- **搜索优先级**：
  - 插件 `ZFLUT.BIN`：`A:\LUT\ZFLUT.BIN` → `B:\LUT\ZFLUT.BIN` → `A:\ZFLUT.BIN` → `B:\ZFLUT.BIN`（支持启动帧 `30 / 75 / 150` 三次检查窗口，兼容较慢的 `B:\` microSD 卡）。
  - LUT 文件：自动扫描 `A:\LUT\`、`B:\LUT\`、`A:\`、`B:\`（两阶段扫描，自动过滤目录、卷标、`<64 B`、`>4 MiB`、`README.TXT` 与 macOS `._*` AppleDouble 文件）。
- **容量上限**：
  - 有效 LUT 上限 **`32` 槽**（`ZFLUT_MAX_SLOTS = 32`，Phase A 候选暂存上限 `64`）。
  - `3D LUT` 菜单选择器最多 **`39` 行**（`关` + 32 个 LUT 槽 + 6 个控制项：强度 / 快捷切换 / 实时取景预览 / 自动保存配置 / 重新扫描 / 导出状态日志）。
- **支持格式**：
  - `.cube` / `.cub`：文本 3D LUT（`LUT_3D_SIZE` 范围 `2..33`，推荐 `17³` 或 `33³`，单文件 `≤ 4 MiB`，单行 `< 128` 字符，不含 `LUT_1D_SIZE`）。
  - `.z8c`：预编译二进制 LUT（`ZFLUT8C1` v1 魔数 + `217,196 B` payload + IEEE CRC-32 校验 + **UTF-8 中文标题支持**；总长 `217,260 B`，切槽免逐行解析）。
  - 高网格 `.cube`（`41³ / 64³ / 65³` 等，最高支持 `16 MiB` 检查）可通过 `tools/cube_convert.py` 或 WebUI Tab 2 **一键四面体降采样为 `33³`** 并可选编译为 `.z8c`。

### 2.2 exFAT 文件名规范（规避 R7）

- 64GB+ SDXC 卡（exFAT）没有 FAT32 的 8.3 短名别名。如果文件名包含**中文 / 非 ASCII 字符**，机内 VFS 路径无法以 ASCII 短名安全打开，该文件会被**自动跳过**并计入 `EXFAT_SKIP_NONASCII`。
- **最佳实践**：
  1. 文件名保持纯 ASCII（字母、数字、`_`、`-`，主干 `≤ 20` 字符），例如 `SAMPLE33.cube`。
  2. 把想在机身菜单看到的名称写进 `.cube` 文件头 `TITLE "暖色光影"`。
  3. 使用 `tools/cube_preflight.py`、`tools/export_sd_pack.py --auto-fix` 或 WebUI Tab 2 自动预检与修复。

### 2.3 Nikon Zf 简体中文字库说明

- Zf 简体中文固件内置的是精简菜单字库（锚点 `照片拍摄菜单`，偏移约 `0x320c354`）。
- **已验证可正常显示**：`光` `影` `暖` `色` `测` `试` `胶` `片` `电` `影` `导` `出` `状` `态` `日` `志` `已` `保` `存` `失` `败` `标` `准` `高` `帧` `率` `自` `动` `配` `置` `只` `读` 等常见摄影/菜单用字。
- **已验证缺失字符**：`治`、`愈`、`诊`、`报`、`畅` 等字在原厂字库中不存在，会显示为 **`▣`** 方块；小写字母 `j` 也缺失（机内会自动将含 `j` 的单词转为大写，如 `Fuji` → `FUJI`）。
- 导出前通过预检器会自动标出缺失字并给出推荐 `TITLE`。

---

## 3. 机身操作指南（菜单、快捷切换、A/B、OSD 与取景模式）

### 3.1 菜单入口与页内锁定调节

1. 进入 `照片拍摄菜单`，滑动到动态新增的第 50 行 **`3D LUT`**。
2. 在 `3D LUT` 选择器中：
   - **选择槽位**：选中任意 LUT 或 `关` 按 `OK`，原地零碎片复用 `4.21 MiB` 缓冲（`Off` 时彻底释放至 `0x0`）。
   - **页内锁定连续调节（防抖合并写卡）**：选中以下控制项并按 **`OK`**，会**原地循环刷新且不退出上级菜单**，方便连续微调；调节 `LUT 强度 / 快捷切换 / 实时取景预览` 期间仅置脏标记（**零即时写卡**），待返回上级菜单或回到 LiveView 后自动合并写回 **1 次** `ZFLUT.CFG`：
     - `LUT 强度`：`100% → 80% → 60% → 40% → 20% → 0% → 100%`（零 SD 读卡）
     - `快捷切换`：`Fn+拨盘` / `录像按钮` / `AE-L 按钮` / `关闭`
     - `实时取景预览`：`标准`（0）/ `高帧率`（2）/ `关`（1）
     - `自动保存配置`：`开`（`READONLY=0`）/ `只读`（`READONLY=1`）
     - `重新扫描卡内 LUT`：重新枚举 `A:\`/`B:\` 目录
     - `导出状态日志`：按需写入 `LUT/ZFLUT.LOG`，成功后行文本原地变为 **`状态日志: 已保存`**
3. **菜单角标说明**：例如 `L3 50%`、`L3-50P`（槽位 3 / 50%）、`L1-80F>`（槽位 1 / 80% / `F` = 高帧率模式）。

### 3.2 4 种自定义物理快捷键（仅实时取景生效）

快捷键拦截严格限定在实时取景页（`ui_page[0] == 5`）。在菜单、选择器、回放页面内，所有按键与拨盘 100% 透传给原厂固件。

| 模式值 | 菜单显示 | 操作方式 | 备注 |
| :---: | --- | --- | --- |
| `1`（默认） | `Fn+拨盘` | 短按 `Fn`：切下一个 LUT；<br>按住 `Fn` + 主拨盘：上下切换 LUT；<br>按住 `Fn` + 副拨盘：±10% 调整强度 | 底层 `0x40d2a7dc` 屏蔽，不误改白平衡/快门/光圈/ISO |
| `2` | `录像按钮` | 拍照实时取景下按红色 `REC` 键循环切换 LUT | 不触发录像 |
| `3` | `AE-L 按钮` | 拍照实时取景下按 `AE-L/AF-L` 键循环切换 LUT | 循环经过 `关` 时无内存泄漏 |
| `0` | `关闭` | 禁用快捷切换 | 100% 原厂按键行为 |

### 3.3 长按 `Fn` A/B 原图对比与浮条 OSD

- **A/B 对比**：在 `Fn+拨盘` 模式下按住 `Fn` 约 `0.5s` 且不转动拨盘，实时取景立即切回未调色原图并显示青色 **`[A/B] ORIGINAL 0%`**；松开 `Fn` 后恢复原 LUT，不会误切槽位。
- **OSD 浮条**：切换 LUT 或强度时，画面上方居中弹出半透明暗色 Toast（如 `[2/4] KODAK 2383 100%`）及 Nikon 金色进度条，约 `2.5s` 自动淡出。**OSD 仅作用于 LiveView 显示缓冲，0% 污染 JPEG 与 RAW 成片。**

### 3.4 3 种实时取景预览模式（`LV_MODE`）

| `LV_MODE` | 菜单显示 | 行为与性能特征 |
| :---: | --- | --- |
| `0`（默认） | `标准` | 1:1 逐像素 NV12 查表与 4 MiB 缓存 |
| `2` | `高帧率` | `2×2` 均值色调增量（`zf_nv12_grade_row_fast()`），减少约 75% 缓存查询，同时保留边缘锐度与对焦峰值 |
| `1` | `关` | 关闭实时取景调色，仅对拍摄成片 NV16 生效 |

---

## 4. 应急逃生、回退、只读保护与卡端热升级

1. **物理启动逃生键（`DELETE`）**：
   - 开机过程中按住机身 **`DELETE`（垃圾桶）** 键不放，底包置 `escape_held=1`、`load_rc=-99`，**零缓冲分配、不加载 `ZFLUT.BIN`**，直接进入原厂 49 行菜单。
2. **拔卡 / 删文件无痕回退**：
   - 拔出存储卡或删除 `LUT/ZFLUT.BIN` 后开机，`load_rc=-1`，相机行为与原厂完全一致。
3. **损坏插件自动拦截**：
   - 若 `ZFLUT.BIN` 传输损坏导致 IEEE CRC-32 校验失败，`load_rc=-6`，底包自动释放所有临时内存并回退原厂，不会崩溃。
4. **Gate 2 只读保护与快门静默窗口**：
   - 在 `ZFLUT.CFG` 设置 `READONLY=1`，或在机身菜单将 `自动保存配置` 切为 `只读`：阻止一切自动写卡操作（实测冷启动 `cfg_save_count=0`，切换槽位与强度后 `ZFLUT.CFG` 字节级不变）。被拦截的写请求计入 `CFG_WR_BLOCKED`。
   - 即使在 `READONLY=0` 模式下，快门触发后也有 **90 帧静默窗口**，自动推迟防抖配置写回（计入 `SHUTTER_DEFER`），避免与 `DCIM` 照片写入竞争卡总线。
5. **卡端热升级**：
   - **跨盘符 / 跨文件系统配置恢复**：`ZFLUT.CFG` 首行必须为魔数 `ZFLUTCFG=1`；导出包与机内保存均会附带 `LABEL=<显示名>`。开机恢复顺序为：① 完整 `PATH=` 精确匹配 → ② 文件名 basename 匹配（兼容 `A:\`↔`B:\`）→ ③ `LABEL=` 兜底匹配（兼容 FAT32 8.3 短名与 exFAT 长名切换）。
   - 后续升级插件只需用新版本 `ZFLUT.BIN` 覆盖存储卡 `LUT/ZFLUT.BIN`（务必在 PC 端确认无重名 8.3 副本，如 `ZFLUT~1.BIN`），**无需重新刷写 5.0 KiB EG 底包**。

---

## 5. `ZFLUT.LOG` 全 44 项字段参考

在机身 `3D LUT` 菜单点击 `导出状态日志` 会生成纯文本 `LUT/ZFLUT.LOG`（示例见 [sample_ZFLUT.LOG](../evidence/sample_ZFLUT.LOG)，`754 B`）：

| # | 字段名 | 含义说明 |
| ---: | --- | --- |
| 1 | `ZFLUT_DIAG` | 固定为 `1`，表示诊断报告格式有效 |
| 2 | `BUILD` | 插件构建标识（如 `ZFLUT-V6.0-CARD`） |
| 3 | `PLUGIN_VER` | 插件数值版本号（如 `600`） |
| 4 | `STUB_PATH` | 底包实际加载 `ZFLUT.BIN` 的完整路径（如 `A:\LUT\ZFLUT.BIN`） |
| 5 | `PLUGIN_BASE` | 插件在 DRAM 中的 4 KiB 对齐基址 |
| 6 | `IMAGE_EXEC_BSS` | 镜像/可执行/BSS 字节数（格式 `image/exec/bss`，如 `53248/53248/22320`） |
| 7 | `MMU_TTBR0` | 安装 L3 W^X 映射时的 `TTBR0_EL1` 页表基址 |
| 8 | `L3_CNT` | 拆分为 4 KiB L3 细粒度页表的 L2 块数量 |
| 9 | `L3_PA0` | 第 0 个 L3 页表物理地址 |
| 10 | `L3_PA1` | 第 1 个 L3 页表物理地址 |
| 11 | `WX_REARM` | 待机唤醒/页表重置后自动重arm W^X 权限的自愈次数 |
| 12 | `ESC` | 启动逃生键（`DELETE`）状态（`0` 正常，`1` 触发逃生） |
| 13 | `SLOTS` | 成功枚举并通过校验的 LUT 槽位总数（`0..32`） |
| 14 | `ACTIVE` | 当前激活槽位号（`0` 为关闭原图，`1..32` 为对应槽位） |
| 15 | `ACTIVE_PATH` | 当前激活 LUT 文件的完整卡内路径 |
| 16 | `GRID` | 当前已加载 LUT 网格边长（如 `17`、`33`） |
| 17 | `STRENGTH` | 当前 LUT 强度百分比（`0..100`） |
| 18 | `SHORTCUT` | 当前快捷键模式（`0` 关闭，`1` Fn+拨盘，`2` 录像，`3` AE-L） |
| 19 | `LV_MODE` | 实时取景模式（`0` 标准，`1` 关，`2` 高帧率） |
| 20 | `ALLOC_LUT` | `4.21 MiB` LUT+Cache 缓冲区地址（关闭时为 `0x0`） |
| 21 | `ALLOC_LV` | 显示单元 0（EVF/LCD）`3.52 MiB` NV12 乒乓缓冲地址 |
| 22 | `ALLOC_TYPE` | 实际分配成功的 `ZF_BUF_ALLOC` 池类型（如 `0x6f`） |
| 23 | `CFG_PATH` | 读写的 `ZFLUT.CFG` 完整路径 |
| 24 | `CFG_SAVES` | 本次启动以来成功写回 `ZFLUT.CFG` 的次数（`READONLY=1` 时应为 `0`） |
| 25 | `EXFAT_SKIP_NONASCII` | 因 exFAT 非 ASCII 文件名无 8.3 别名而跳过的 LUT 数量 |
| 26 | `HITS_151` | 拍摄流水线 `engine151` epoch 钩子命中统计 |
| 27 | `HITS_JPEG` | 成片 JPEG 统计：`total/graded/dedup_skip/bypass/invalid` |
| 28 | `HITS_LV` | 实时取景统计：`calls/graded/bypass/invalid` |
| 29 | `LV_GEOM` | 最近一次 LiveView 帧几何尺寸（如 `1024x682`） |
| 30 | `LV_FMT` | 最近一次 LiveView 像素格式标识 |
| 31 | `DEDUP_LOCK` | 成片去重原子锁状态（正常空闲时必须为 `0`） |
| 32 | `CNTFRQ_HZ` | ARM 通用计时器频率（Zf-QEMU 为 `24000000` Hz） |
| 33 | `LV_LAST_US` | 最近一帧 LiveView 调色耗时（微秒） |
| 34 | `LV_MAX_US` | 启动以来 LiveView 单帧最大调色耗时（微秒） |
| 35 | `JPEG_LAST_US` | 最近一次成片任一 NV16 表面调色耗时（微秒） |
| 36 | `JPEG_MAX_US` | 启动以来成片任一 NV16 表面最大调色耗时（微秒） |
| 37 | `JPEG_FULL_LAST_US` | 最近一次全尺寸 `6048×4032` 24MP 调色耗时（微秒） |
| 38 | `JPEG_FULL_MAX_US` | 启动以来全尺寸 24MP 最大调色耗时（微秒） |
| 39 | `ALLOC_LV1` | 显示单元 1 独立 `3.52 MiB` NV12 乒乓缓冲地址 |
| 40 | `ALLOC_STATS` | 内存池分配/复用统计（`alloc/reuse`，如 `2/1` 代表原地热切换零额外分配） |
| 41 | `LV_UNITS` | 两个显示单元各自命中次数与分辨率（注：ZF-QEMU 中单元 1 `*(u32*)unit==0x1c8` 对应 LCD `1024x682`） |
| 42 | `READONLY` | 只读保护开关（`0` 允许自动保存，`1` 只读禁写） |
| 43 | `CFG_WR_BLOCKED` | 因 `READONLY=1` 被拦截的自动写卡次数 |
| 44 | `SHUTTER_DEFER` | 因快门后 90 帧静默窗口被推迟的配置写入次数 |

---

## 6. `load_rc` 精确错误码与排障速查表

### 6.1 底包加载错误码（`ZfStubState.load_rc`，源码 `card_loader/stub/zf_stub.c`）

| `load_rc` | 含义 | 排查与处理建议 |
| :---: | --- | --- |
| `0` | 加载并初始化成功（`plugin_ready=1`） | 正常状态 |
| `-1` | 在 `A:\LUT\`、`B:\LUT\`、`A:\`、`B:\` 均未找到 `ZFLUT.BIN` | 确认 `LUT/ZFLUT.BIN` 位置正确；若用慢速 microSD，确认是否在 3 个启动检查点内就绪 |
| `-2` | 文件头读取失败、魔数不是 `ZFLMOD01` 或 `abi_version != 1` | 用对应 ABI v1 版本重新导出/覆盖 `ZFLUT.BIN` |
| `-3` | `image_bytes` / `exec_bytes` / `entry_off` / `reloc_count` 非法、总大小 `> 256 KiB` 或重定位偏移非法 | 切勿手动裁剪 `ZFLUT.BIN`，重新用 `build_plugin.py` 编译或从导出包获取 |
| `-4` | `ZF_BUF_ALLOC` 分配插件或重定位临时缓冲失败 | 检查是否内存紧张，重启相机重试 |
| `-5` | 读取插件镜像或重定位表失败/截断 | 存储卡可能存在坏块或文件未拷完，格式化/更换卡后重拷 |
| `-6` | IEEE CRC-32 校验不匹配 | 文件已损坏，底包已安全释放缓冲；重新复制完整 `ZFLUT.BIN` |
| `-7` | `mmu_map_exec_wx()` L2→L3 硬件 W^X 映射失败 | 查看 `MMU_TTBR0` 与 `L3_CNT`，确认无其他模组占改页表 |
| `-8` | `zf_plugin_init()` 返回非零 | 保留现场并通过调试工具读取 `ZfPluginState`（`plugin_ready=0`） |
| `-99` | 启动时按住了物理 `DELETE` 逃生键 | 属预期行为；正常开机松开 `DELETE` 即可重新加载 |

### 6.2 插件 LUT 加载与写回错误码（`ZfPluginState`，源码 `card_loader/plugin/zf_plugin_main.c`）

| 字段 / 错误码 | 含义 | 排查与处理建议 |
| :---: | --- | --- |
| `load_rc = 0` | LUT 加载或关闭成功 | 正常状态 |
| `load_rc = -10` | 槽位越界或 `ZF_FILE_OPEN` 打开文件失败 | 检查卡是否接触不良、exFAT 是否含非 ASCII 文件名 |
| `load_rc = -11` | `.z8c` 文件头读取不足 | 重新生成 `.z8c` 文件 |
| `load_rc = -12` | `.z8c` 魔数/版本/`cube_bytes` 不匹配 | 确认由 `pack_cube.py` 生成的 `ZFLUT8C1` v1 格式 |
| `load_rc = -13` | `ZF_BUF_ALLOC`（`4.21 MiB`）分配失败 | 确认无异常内存泄漏，重启相机后再试 |
| `load_rc = -14` | `.z8c` payload 读取截断 | 重新拷贝 `.z8c` |
| `load_rc = -15` | `.z8c` CRC-32 校验失败 | 重新拷贝或重新打包 `.z8c` |
| `load_rc = -16` | `.z8c` `z8_cube_finish` 校验失败 | 检查源 `.cube` 网格数据完整性 |
| `load_rc = -17` | `z8_ctl_publish` 原子发布失败 | 确认未处于并发停机状态 |
| `load_rc = -21` | `.cube` 读取 I/O 错误 | 更换读卡器/重新拷贝 `.cube` |
| `load_rc = -22` | `.cube` 文件超过 `4 MiB` | 使用 17³ 或精简小数位后的 33³ `.cube` |
| `load_rc = -23` | `z8_cube_line` 解析某行失败 | 先运行 `tools/cube_preflight.py` 检查非法行或 `LUT_1D_SIZE` |
| `load_rc = -24` | `.cube` 非注释/非 `TITLE` 数据行长度 `≥ 128` 字符 | 清理异常长行并保持标准 `R G B` 三列文本 |
| `load_rc = -25` | `.cube` `z8_cube_finish` 失败（行数不足 `grid³` 等） | 检查 `LUT_3D_SIZE` 与 RGB 行数是否精确相等 |
| `cfg_last_rc = -1 / -2 / -3` | 启动读 `ZFLUT.CFG`：无文件 / 打开或读失败 / 解析异常 | 无文件（`-1`）属正常首次启动；若异常可删除 `ZFLUT.CFG` 重建 |
| `cfg_last_rc = -31` | 写入 `ZFLUT.CFG` 失败 | 检查存储卡写保护锁及剩余空间 |
| `diag_last_rc = -41` | 写入 `ZFLUT.LOG` 失败 | 检查存储卡写保护锁及剩余空间 |

### 6.3 常见问题速查

- **卡内明明放了 `.cube`，但机身菜单没看到？**
  1. 检查 `EXFAT_SKIP_NONASCII` 是否大于 0（64GB+ exFAT 卡上请改用纯 ASCII 文件名）。
  2. 检查是否超过 **32 槽**上限。
  3. 用 `cube_preflight.py` 检查是否误含 `LUT_1D_SIZE`、二进制头、或 RGB 行数不匹配。
- **菜单标题里出现 `▣` 方块？**
  - 原厂简体中文字库缺少对应汉字（如 `治/愈`）。用 WebUI Tab 2 或 `export_sd_pack.py --auto-fix` 自动重写 `TITLE` 即可。
- **模拟器中切换 `ZFLUT.BIN` 后依然运行旧版本？**
  - 确认虚拟 FAT32 镜像里没有残留重名 8.3 副本（如 `ZFLUT~1.BIN`）；使用 `tools/fat32_helper.py` 的 `replace_file()` 或导出包重制卡镜像。

---

## 7. PC / ZF-QEMU 常用 CLI 命令速查

以下命令在 WSL Ubuntu / Linux 环境中运行（请在仓库的 `zf-photo-lut` 目录下执行，将 `/path/to/...` 替换为本地路径）：

```bash
# 1. 启动隔离 Route B V6.3 交互式 WebUI（含 24MP 静音拍照 + 3 标签 LUT 工坊 + 一键 ZIP 导出）
/root/zf-qemu/.venv/bin/python \
  card_loader/tools/launch_route_b_webui.py \
  --port 8772 --autostart

# 2. 离线预检单个 .cube / .z8c 或整个目录（字库缺字 + exFAT + 语法 + CRC-32）
python3 tools/cube_preflight.py \
  /path/to/your_lut.cube

# 3. 一键导出 SD 卡包（只读读取虚拟 sd.raw；可选 --format cube|z8c，--auto-fix 自动修复文件名/缺字/模板标题/降采样）
python3 tools/export_sd_pack.py \
  --sd-raw /var/tmp/zf-lut-sim/webui_route_b/media/sd.raw \
  --out /tmp/ZF_SD_LUT_PACK.zip \
  --cfg-preset gate2_readonly --format z8c --auto-fix

# 3b. 超大商业 .cube（41³/64³/65³）四面体降采样为 33³ 或编译极速 .z8c 二进制
python3 tools/cube_convert.py \
  /path/to/your_64grid_lut.CUBE \
  --out /tmp/MangoXM_33.z8c --target-grid 33 --title "胶片模拟" --format z8c

# 4. 实拍画质对标（桌面 Float64 vs 机内同源 z8_lut_host.c BT.601 NV16）
python3 tools/compare_lut_quality.py

# 5. 运行三套 Route B 自动化回归套件（Gate 0 硬化 / V6 主流程 / B:\ 与 32 槽压力测试）
/root/zf-qemu/.venv/bin/python card_loader/tools/run_gate0_hardening_verification.py
/root/zf-qemu/.venv/bin/python card_loader/tools/run_route_b_verification.py
/root/zf-qemu/.venv/bin/python card_loader/tools/run_route_b_stress.py
```
