# 开源许可与致谢 (License & Upstream Attribution)

本项目以 **GNU General Public License v3.0 only (`GPL-3.0-only`)** 协议开源，完整许可文本见 [LICENSE](LICENSE)。

## 上游参考项目

1. **第一优先参考：`Wayne-u/z52-fxcore`**
   - 仓库：https://github.com/Wayne-u/z52-fxcore
   - 参考范围：SD 卡加载架构设计理念、实时取景 / 静态成片胶片光学管线思路（白柔/黑柔/HDF、颗粒、D-Cache 边界安全刷新策略、显示与异步管线隔离原则）。
2. **第二优先参考：`YCX81/z8-extended`**
   - 仓库：https://github.com/YCX81/z8-extended （中文说明见 `README.zh-CN.md`）
   - 参考范围：`zf-photo-lut/src/z8_lut_host.{c,h}` 中的纯整数 33³ 四面体插值与 4 MiB 分桶 NV16 (4:2:2) 缓存算法（参考 `modules/lut-3d/lut_core/`，固定提交 `80f3a63bf7f56cbee4738c138c46f388f0c49529`，`GPL-3.0-only`）。
3. **控制协议与本仓库原创部分**
   - `zf-photo-lut/src/z8_lut_control.{c,h}` 采用单写多读代际控制协议。
   - 全部 Nikon Zf C3.01 适配代码（Route A `src/` 与 Route B `card_loader/` 的 ABI v3 桩参考源码、V8.7.4 插件源码、4 槽独立影子显存池、NEON 融合核、`dy1d_64` 亮度增量表、单显示单元 60 Hz 5 点快速探针 OSD 徽章、OSD/角标/菜单适配及离线工具）均为针对 Nikon Zf 独立编写。

## 排除与隐私声明

本仓库**不包含**也不分发任何：
- Nikon 原厂固件镜像、Bootloader、EG/Upper NOR 备份、`SNOR_USER` 校准数据或密钥；
- 个人拍摄照片、隐私日志、真实 SD 卡配置；
- 第三方商业 LUT 包；
- 预编译二进制插件（`.BIN` / `.elf` / `.exe`）。

上述内容均不属于本项目开源分发范围，请用户仅使用自己合法拥有的设备、数据与 LUT 文件。
