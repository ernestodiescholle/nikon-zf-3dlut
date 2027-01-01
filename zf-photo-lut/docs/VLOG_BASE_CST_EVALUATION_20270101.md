# Nikon Zf (ZFLUT)「基准」新增松下 V-Log 可行性评估归档

- **归档日期**：2027-01-01
- **适用基线**：`ZFLUT-V8.8.4-FILM`（`PLUGIN_VER=884`，纯 SD 卡 `ZFLUT.BIN`，`exec_bytes=180,224 B`，`FREE_.text=17,588 B / 17.18 KiB`，`total_dram_bytes=424,128 B`）
- **评估结论**：**可行且推荐**——以「**Stage-0 自动锁定 `FLAT（平面）` + 烘焙期高精度前置 CST（Pre-LUT CST）**」的方式作为 `基准`（`BASE_PC`）的第 4 个选项（`中性 / 标准 / 平面 / V-Log`，`BASE_PC=3`），稳态取景与拍照 **`0 ms` 额外开销**，**0 字节触碰 NOR / NVRAM**。

---

## 1. 背景与目标

用户部分 `.cube` LUT 基于松下 **V-Log / V-Gamut** 色彩空间制作。若直接挂在尼康拍照管线默认的 `NEUTRAL` / `STANDARD` / `FLAT`（类 sRGB / Rec.709）底图上，会出现发死黑、发灰、色相偏移（偏绿/偏紫）及饱和度异常。目标是在 `3D LUT` 菜单的 **`基准`** 选项中支持 `V-Log`，使 V-Log `.cube` 可放入 SD 卡即插即用。

---

## 2. ROM 核查与硬件约束

1. **尼康 Zf C 3.01 ROM 不含松下 V-Log**：
   - 核查 `nor_backups/zf-com3-20261224-current/eg-current-zfm.bin`（主固件基址 `0x40160000`）的优化校准描述符表（起始 `0x43EB9DC8`，步长 `0x110`）：
     - `STANDARD`：`id=0x0001`，ROM `0x43EB9ED8`
     - `NEUTRAL`：`id=0x03C2`，ROM `0x43EB9FE8`
     - `FLAT`：`id=0x028E`，ROM `0x43EBA538`
     - `N-LOG`：`id=0x8001`，ROM `0x43EBC2F8`（视频 10-bit 专用，描述符内 20 个参数位均为 `0xFF`，非拍照优化校准参数结构）
     - `HLG`：`id=0x8002`，ROM `0x43EBC408`
   - 无松下 `V-Log` / `V-Gamut` 描述符；强行向 8-bit 拍照 Stage-0 注入视频用 `N-LOG` 既不等价于 V-Log，也存在 ISP 行为异常风险。
2. **8-bit 中间缓冲的色带断层约束**：
   - 若让硬件先压成低反差 Log（有效信号主要落在 `0.125..0.75`，在 8-bit 下仅约 **~150 级**），再经软件 3D LUT 拉回正常反差，会在天空渐变和暗部产生明显的 **8-bit 色带（banding）与噪点放大**。
   - 因此不应让 Stage-0 硬件直接吐出 Log 信号。

---

## 3. 推荐架构：`基准 = V-Log`（`BASE_PC=3`）烘焙期 Pre-LUT CST

将「尼康平面底图 → 松下 V-Gamut / V-Log → 用户 `.cube`」合并到 **LUT 加载 / 切换基准瞬间** 一次性高精度完成：

1. **Stage-0 硬件底图锁定 `FLAT`（`0x028E`）**：
   - 复用 [zf_pc_recipes_c301.h](../card_loader/plugin/zf_pc_recipes_c301.h) 的 `k_zf_flat_recipe`（支持继续叠加现有的对比度 / 饱和度 / 亮度微调）；
   - 满幅占满 `0..255` 8-bit 精度，无中间 Log 断层。
2. **烘焙期前置转换（Pre-LUT CST）**：
   - **Mode 1（真 3D） & Mode 2（硬件取景 + 真 3D 成片）**：在 [zf_plugin_main.c](../card_loader/plugin/zf_plugin_main.c) 的 `sample_cube_ycc_exact88()` 内、四面体插值采样用户 `.cube` 之前执行：
     1. 输入 `sRGB / Flat` 还原到线性光 `L`，并对顶部高光肩部做平滑展开（使白点合理映射到 V-Log 高光有效区，避免成片发闷）；
     2. 乘 **`Rec.709 / sRGB → Panasonic V-Gamut`** `3×3` 色域转换矩阵；
     3. 套用松下官方 **V-Log OETF** 曲线：
        - 当 `L < 0.01`：`V = 5.6 * L + 0.125`
        - 当 `L >= 0.01`：`V = 0.241514 * log10(L + 0.00873) + 0.598206`
     4. 将 `(V_r, V_g, V_b)` 直接作为坐标查用户 V-Log `.cube`，一次性烘焙生成现有的 `33³` 拍照 LUT 与 `17³` 取景 LUT。
   - **Mode 0（纯硬件 MIPU）**：在 [zf_mipu_fit.c](../card_loader/plugin/zf_mipu_fit.c) 的 `zf_mipu_fit_from_cube_fp()` 拟合采样前叠加同一个前置变换，即可将「Flat → V-Log → LUT」端到端拟合进 14-bit MIPU 硬件。

---

## 4. 资源与性能开销评估（相对 V8.8.4 基线）

| 评估维度 | 预期开销 / 说明 |
| --- | --- |
| **拍照 / 60 fps 取景稳态耗时** | **`0 ms`**（与普通 LUT 完全相同，零连拍拖慢） |
| **切换 LUT / 切换基准一次性烘焙** | 约 **`+3 ~ 5 ms`**（仅切换瞬间触发一次） |
| **`.text` 代码增量** | 约 **`1.5 ~ 2.5 KiB`**（纯整数查表，0 浮点指令，保持 `fp_simd_outside_fitter == 0`；V8.8.4 当前剩余 `17.18 KiB`） |
| **运行 DRAM 增量** | **`0 B`**（完全复用现有 `33³` / `17³` ping-pong 槽位） |
| **菜单字库与持久化** | 选项名 **`V-Log`** 为纯 ASCII（**0 缺字方块风险**）；`ZFLUT.CFG` 沿用 `BASE_PC=3` |
| **NOR / NVRAM 写入** | **`0 B`**（纯 SD 卡 `ZFLUT.BIN` 层实现） |

---

## 5. 效果预期与物理边界

- **主要收益**：对绝大多数 **V-Log → Rec.709 风格化 / 胶片直出 `.cube`**，可正确校正色彩空间与灰阶曲线，**色相、肤色、暗部影调可还原约 85%–95%**。
- **物理上限**：真松下机内 10-bit V-Log 在常规白点之上留有 **+5 挡以上** 超高光余量，而尼康拍照 `FLAT` 经 8-bit 传输无法凭空创造这 5 挡高光信息。遇到极少数把 V-Log `0.85+` 才映射为纯白的激进电影还原 LUT 时，极亮高光可能略偏柔和——可配合现有 **对比度 / 亮度 / 后置中灰 Gamma（`POST_GAMMA`）** 微调 1–2 挡对齐。

---

## 6. 后续可扩展性

该烘焙期 Pre-LUT CST 框架落地后，后续如在 `基准` 中继续扩展 **`S-Log3` / `F-Log2` / `N-Log`**，每增加一种仅需约 **`0.5 KiB`** 矩阵与查表常量，同样保持 **`0 ms` 稳态运行开销** 与 **`0 B` 额外运行 DRAM**。
