# 免责声明与风险告知 (Disclaimer & Risk Notice)

> **请在使用、编译或参考本项目任何代码之前，完整阅读本声明。一旦您获取、修改、编译或运行本项目代码，即表示您已理解并同意全部条款。**

## 1. 非官方与无担保声明

- 本项目为**非官方的个人技术研究与开源实验项目**，与**尼康株式会社（Nikon Corporation）及其任何关联公司没有任何从属、合作、授权或背书关系**。"Nikon" 与 "Zf" 等商标归其各自权利人所有。
- 本项目依据 **`GPL-3.0-only`** 协议以**「按原样（AS IS）」**方式提供，**不包含任何明示或暗示的担保**，包括但不限于适销性、特定用途适用性、稳定性、兼容性、画质准确性或无侵权担保。

## 2. 强提示：项目仍在持续优化中，不保证没有 BUG

- **本项目当前仍处于持续优化与实机迭代开发阶段（Beta / WIP），绝不保证不存在 BUG。**
- 在不同固件小版本、不同 SD/SDXC 卡（FAT32/exFAT/UHS 速度差异）、不同拍摄格式组合（RAW+JPEG / 高速连拍 / 静音快门）、不同镜头与电源状态、冷启动随机时序相位、LCD/EVF 频繁切换、长时间工作温度变化等边界场景下，**仍可能出现未知缺陷**，包括但不限于：
  - 取景闪烁、跳帧、花屏或短暂黑屏；
  - 菜单异常、按键响应迟缓或配置未保存；
  - 极端快速连拍下掉速、卡顿、死机或读卡指示灯常亮；
  - 个别成片未正确应用 LUT/效果、出现色彩/纹理异常或拍摄任务中断。
- **功能自动禁用/互锁与真 3D 快门节奏提醒**：
  - 为防止资源争抢与硬件超时，**开启某些功能后会自动禁用/隐藏另一些互斥功能**（例如真 3D 模式下柔光/HDF 与仿真胶片颗粒互斥、流光实时取景预览禁用、原厂照片颗粒与插件仿真颗粒互斥），属于主动保护机制而非故障。
  - 开启 **真 3D 模式（Mode 1 / 2 / 3）** 后，**请勿过快连续按快门**；否则后台 24MP 调色任务积压过多，会触发**掉帧保护（取景降帧、读写灯常亮）**，极端情况下可能触发原厂硬件超时**死机/快门关闭保护**。
- **严禁将本项目用于不可重拍的关键任务、商业拍摄、婚礼/纪实/新闻等对可靠性要求极高的场景**，除非您已具备完整备份机与原厂纯净状态回退方案。

## 3. 硬件损坏、数据丢失与保修风险

- 涉及相机底层固件桩或卡载插件运行的行为存在固有风险，可能导致：
  - 相机软件异常、死机、设置重置；
  - **存储卡照片/视频数据损坏或丢失**；
  - **失去官方保修资格**；
  - 若违规操作或误刷受保护分区，可能导致**永久变砖（无法通过软件救回）**。
- **一切直接或间接风险与损失（包括但不限于设备维修费、数据损失、商业违约与误工损失）均由使用者本人 100% 自行承担**，作者与贡献者在法律允许的最大范围内不承担任何赔偿或连带责任。

## 4. 绝对防变砖硬性红线

若您自行研究或构建相关环境，必须无条件遵守 [AGENTS.md](AGENTS.md) 中的物理禁区规则：
1. **严禁触碰 Bootloader 引导区**（`0x00000000 .. 0x0015FFFF`，NOR `units 0 .. 21`）；
2. **严禁触碰 Upper NOR / `SNOR_USER` 机身唯一出厂校准区**（`0x04CE0000 .. 0x07FFFFFF`，NOR `units 1230 .. 2047`）；
3. **严禁触碰内部 NAND Flash**；
4. **严禁使用整片刷写（`sapp flash`）或强制跳过校验参数（`--force`）**；
5. **所有功能迭代应收敛于纯 SD 卡 `ZFLUT.BIN` 插件层**，避免对 NOR `EG` 区进行不必要的重复擦写。

## 5. 合规与无敏感内容声明

本公开仓库**仅包含脱敏后的开源源码、编译/预检脚本与文档**：
- **不含**任何 Nikon 原厂固件镜像、Bootloader、NOR 备份、私钥或机身校准数据；
- **不含**任何预编译 `.BIN` / `.elf` / `.exe` 二进制文件；
- **不含**任何第三方付费/商业 LUT 文件或个人拍摄样张。

---

## English Summary

This is an **unofficial, experimental, work-in-progress research project** for Nikon Zf (C3.01), **not affiliated with or endorsed by Nikon Corporation**. It is provided **"AS IS"** under **`GPL-3.0-only`** without any warranty whatsoever.

**ACTIVE DEVELOPMENT NOTICE:** This project is still actively being optimized and **is NOT guaranteed to be bug-free**. Unexpected issues (LiveView flicker/glitches, stutter, freeze under extreme bursts, missed effects, or corrupted/lost card data) may occur. **Do NOT rely on it for critical, commercial, or irreplaceable shoots.** You assume **100% of the risk** (including voided warranty, data loss, or permanent hardware bricking if protected flash regions are ever touched).

**FEATURE INTERLOCKS & TRUE 3D SHUTTER CADENCE:** To protect hardware stability, enabling certain features automatically disables/hides conflicting ones (e.g. Mist/HDF vs. plugin Film Grain and LiveView Light Leak preview in True 3D Modes 1/2/3; Nikon native Film Grain vs. plugin Film Grain across all modes). When using **True 3D modes**, **do NOT press the shutter too rapidly**: excessive background task backlog can trigger frame-drop protection or watchdog/shutter-closed freeze protection.

No Nikon proprietary firmware, NOR dumps, encryption keys, calibration data, precompiled binaries, personal photos, or commercial LUT files are included in this repository.
