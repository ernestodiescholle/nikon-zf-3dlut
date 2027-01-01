# Nikon Zf In-Camera 3D LUT + Look Tuning + Film FX (Source Edition)

> **Language:** English · [中文原版说明 (README_ZH.md)](README_ZH.md) · [Stock C 3.01 & Look Tuning Guide](zf-photo-lut/docs/LOOK_TUNING_AND_STOCK_C301_GUIDE.md)

> [!CAUTION]
> **Disclaimer:** This is an **unofficial, experimental open-source project**, not affiliated with or endorsed by Nikon Corporation. All code is provided **"AS IS"** under **`GPL-3.0-only`**, without warranty of any kind. Building, flashing, or running custom firmware/plugin code carries real risk (freezes, data loss, voided warranty, or bricking). **Do not use on irreplaceable shoots or commercial work.** Read [DISCLAIMER.md](DISCLAIMER.md), [AGENTS.md](AGENTS.md), and [TROUBLESHOOTING.md](TROUBLESHOOTING.md) before touching real hardware.
>
> **Firmware target:** All hook addresses target **Nikon Zf Stock C 3.01 (`Ver.03.01.00`) only**. Do **not** flash onto any other firmware version. This repository contains **source code only** — no prebuilt `.BIN` plugins, Nikon firmware, NOR backups, keys, personal photos, or commercial LUTs are included.

> [!NOTE]
> **Fork & Upstream Attribution:** This repository is a fork of **[`qwer20000803-hash/nikon-zf-3dlut`](https://github.com/qwer20000803-hash/nikon-zf-3dlut)** (`GPL-3.0-only`), which built the entire core 3D LUT + Mist/HDF + Film Grain + Light Leak + Date Stamp engine and ABI-v3 loader. Contributions from this fork have been submitted back upstream as:
> - **[PR #1](https://github.com/qwer20000803-hash/nikon-zf-3dlut/pull/1):** Stock C 3.01 menu slot freeze fix, LiveView focus-zoom Film Grain fix, Light Leak vertical-stripe fix, and macOS/Linux build support
> - **[PR #2](https://github.com/qwer20000803-hash/nikon-zf-3dlut/pull/2):** Fujifilm-style **`Look Tuning`** submenu, per-LUT **`.rcp`** complete recipes, and English guide

---

## 1. Branch Guide

| Branch | Base | Contents |
| --- | --- | --- |
| **`main`** *(this page)* | Upstream **`v8.8.6-r5`** + PR #1 + PR #2 | **V8.8.7-R4** adds the Live-View Tuning HUD (field testing) to the hardware-tested base of upstream `v8.8.6-r5` (6-tier shutter guard, Auto Bracketing lock, interlocks) **plus** all PR #1 fixes (Zoom-Grain, Light-Leak stripe, macOS/Linux build support), Fujifilm-style **`Look Tuning`** + per-LUT **`.rcp`** recipes (`v8.8.6-fujitune` merged), this English `README.md`, `README_ZH.md`, and [LOOK_TUNING_AND_STOCK_C301_GUIDE.md](zf-photo-lut/docs/LOOK_TUNING_AND_STOCK_C301_GUIDE.md). |
| **[`v8.8.6-fujitune`](https://github.com/ernestodiescholle/nikon-zf-3dlut/tree/v8.8.6-fujitune)** | Upstream `v8.8.6-r5` | Source branch merged into `main` containing the `v8.8.6-r5` port of PR #1 fixes + PR #2 Look Tuning & `.rcp` recipes. |
| **[`fix/stock-c301-menu-grain-leak-macos`](https://github.com/ernestodiescholle/nikon-zf-3dlut/tree/fix/stock-c301-menu-grain-leak-macos)** | Upstream `v8.4.9` | **PR #1:** Stock C 3.01 menu slot fix (`0x69e..0x6a2`), LV focus-zoom Film Grain fix, Light Leak vertical-stripe fix, and macOS/Linux toolchain support (`resolve_tool()`). |
| **[`feat/look-tuning-and-rcp-recipes`](https://github.com/ernestodiescholle/nikon-zf-3dlut/tree/feat/look-tuning-and-rcp-recipes)** | Upstream `v8.4.9` + PR #1 | **PR #2:** Everything in PR #1 **plus** the Fujifilm-style **`Look Tuning`** submenu and per-LUT **`.rcp`** complete recipes (`ZFLUT-V8.5.0-FJT`). |

---

## V8.8.7 — Interactive Live-View Tuning HUD

Tap **Fn** in Live View to open the yellow bar near the bottom of the display. Use **▲ / ▼** to select a control from `1/9 LUT` through `9/9 WB G/M`. Press **◄ / ►** to change its value and preview the result.

![Eight examples of the yellow HUD bar, from LUT selection and strength to red/blue white balance](docs/images/live-view-hud.svg)

*Illustration based on eight Nikon Zf display photos. The camera shows one row at a time.*

Press **OK**, tap **Fn** again or half-press the shutter to close the bar. The plugin saves edits to the LUT’s `.rcp` recipe in the background when writes are enabled. Hold **Fn** for an A/B comparison or use **Fn + dial** for direct shortcuts.

**R4 is still in field testing.** The [V8.8.6 source snapshot](https://github.com/ernestodiescholle/nikon-zf-3dlut/tree/4dceeabe48782348d7be4129aea7865d5897ce4c) remains the stable fallback.

---

## In-Camera Menu Screenshots

Captured directly from a Nikon Zf running Stock C 3.01 (`Ver.03.01.00`):

| | |
| :---: | :---: |
| ![Photo Shooting Menu](docs/images/menu_main.jpg)<br>**Photo Shooting Menu** — `3D LUT`, `Look Tuning`, `Mist Filter`, `Film Grain`, `Light Leak` | ![3D LUT Selection](docs/images/menu_lut_list.jpg)<br>**3D LUT List** — up to 32 `.cube` / `.z8c` slots auto-scanned from `LUT/` |
| ![3D LUT Base Controls](docs/images/menu_lut_params.jpg)<br>**3D LUT Controls** — `LUT Strength`, Picture Control `Base` / `Contrast` / `Saturation` / `Brightness`, and `Midtone` gamma | ![Look Tuning Submenu](docs/images/menu_look_tuning.jpg)<br>**Look Tuning** — Fujifilm-style `Highlight`, `Shadow`, `Colour`, `Color Chrome`, `Chrome Blue`, `WB` shifts & per-LUT `.rcp` recipes |
| ![Mist Filter Submenu](docs/images/menu_mist_filter.jpg)<br>**Mist Filter** — White & Black Mist (`1/4`, `1/2`, `1`) | ![Film Grain Submenu](docs/images/menu_film_grain.jpg)<br>**Film Grain** — Color Neg & B&W Neg (`L`, `M`, `H`) |
| ![Light Leak Submenu](docs/images/menu_light_leak.jpg)<br>**Light Leak** — Still & LiveView warm/retro light leak presets | |

---

## 2. Two-Layer Architecture & Core Features

1. **One-time minimal EG stub (`--edition stock`):** Patches **14 out of 2,048** 64 KiB NOR units inside the EG region (`22..1229`). Bootloader (`0..21`) and `SNOR_USER` / factory calibration (`1230..2047`) are **never** touched.
2. **Hot-swappable SD-card plugin (`LUT/ZFLUT.BIN`):** Loaded at boot via CRC-32 validation into 4 KiB L3 W^X memory. All plugin updates, fixes, and LUTs live strictly on the SD card — **no re-flashing required**.

### Highlights

- **Native In-Camera 3D LUTs:** Auto-scans up to **32** `.cube` / `.cub` / `.z8c` LUTs in `LUT/`, `0%–100%` strength, `Fn` shortcuts, hold-`Fn` original A/B peek, persistent `ZFLUT.CFG` & `ZFLUT.CACHE`, and `READONLY=1` protection.
- **3 LiveView / Still Pipeline Modes (`LV_MODE`):**
  - `0` — **HW MIPU (0 ms):** Fastest burst speed (EXPEED 7 hardware approximation)
  - `1` — **3D-LV + 3D Still *(recommended)*:** Real-time `17³` NEON LiveView + true `33³` Still JPEG
  - `2` — **Still 3D LUT Only:** Zero LiveView overhead, true `33³` Still JPEG
- **Film & Optical FX:** Mist/HDF, Film Grain (still), Random Light Leak, and Date Stamp (see upstream `v8.8.6-r5` feature interlocks in [FEATURE_INTERLOCKS_V886.md](zf-photo-lut/docs/FEATURE_INTERLOCKS_V886.md) and [CHANGELOG_V8.md](zf-photo-lut/docs/CHANGELOG_V8.md)).
- **Fujifilm-style `Look Tuning` + Per-LUT `.rcp` Recipes *(included on `main` & PR #2)*:** 9 inline-cycle controls baked once in pure integer Q12 math (**0 ms per-frame / per-photo runtime overhead**).

> [!WARNING]
> **Stability tip:** On `main`, automatic interlocks and 6-tier shutter guardrails are active — see [FEATURE_INTERLOCKS_V886.md](zf-photo-lut/docs/FEATURE_INTERLOCKS_V886.md). On older V8.4.9 / V8.5.0 builds, stacking `3D LUT` + Mist + Film Grain + Light Leak + Date Stamp all at once can hit Nikon's internal hardware JPEG semaphore timeout and freeze the camera; stick to **`3D LUT` solo or at most 1 extra Photo FX**.

---

## 3. How to Build & Install Yourself

### Prerequisites

- **Python 3.8+**
- **xPack AArch64 bare-metal GCC `15.2.1-1.1`** (`aarch64-none-elf-gcc`)
- **USB SAPP tooling** from [`QHXWL/zf-mods`](https://github.com/QHXWL/zf-mods) (`scripts/sapp/zf_sapp_usb.py` + `SAPPLED.BIN`) for backup, EG-only flashing, and full stock restore

### Step 1 — Mandatory Offline Backup FIRST

1. Put `SAPPLED.BIN` on an ExFAT/MBR SD card in the main SD slot.
2. Power off the Zf → hold **`i` + `DELETE` + `OK`** → power on for 2–5 seconds → connect USB-C directly to your computer within 30 seconds.
3. Dump and verify a **full 128 MiB NOR backup** via `zf_sapp_usb.py`. Keep it strictly private and offline (contains your camera's unique calibration data and serial number).

### Step 2 — Build & Flash the 14-Unit Stock EG Stub (One-Time Only)

```bash
python3 zf-photo-lut/card_loader/tools/build_stub_eg_v8.py \
  --edition stock \
  --expected-fw-ver Ver.03.01.00 \
  --stock-eg /path/to/your-private-eg-live-before.bin \
  --out build_out/eg-stock-030100-route-b-v800.bin
```

Verify the manifest shows **exactly 14 modified EG units** (`31, 43, 45, 51, 66, 67, 68, 201, 202, 210, 229, 230, 1166, 1229`) and **0** bootloader / `SNOR_USER` modifications. Run a dry-run first, then flash **EG-only** via SAPP. Never use `--force`.

### Step 3 — Compile `ZFLUT.BIN` from Source

**To build V8.8.7-R4 from `main`:**

```bash
export ZF_AARCH64_GCC_BIN="/path/to/xpack-aarch64-none-elf-gcc-15.2.1-1.1/bin"
python3 zf-photo-lut/card_loader/tools/build_plugin.py \
  --abi-version 3 --plugin-version 887 --tag ZFLUT-V8.8.7-LH4 \
  --out build_out/ZFLUT_V887_LIVEHUD_R4.BIN
```

*(For the standalone V8.5.0 PR #2 branch, checkout `feat/look-tuning-and-rcp-recipes` and pass `--plugin-version 850 --tag ZFLUT-V8.5.0-FJT`.)*

**Windows PowerShell:** replace `export VAR=...` with `$env:ZF_AARCH64_GCC_BIN = "C:\path\to\...\bin"` and run the same `python zf-photo-lut\card_loader\tools\build_plugin.py ...` command.

Required compiler gates in the JSON output:
- `abi_version == 3`, `exec_bytes <= 196608`, `total_dram_bytes <= 524288`
- `fp_simd_outside_fitter == 0`, `undefined_symbols == 0`

### Step 4 — Prepare the SD Card

1. Copy the compiled `.BIN` to `LUT/ZFLUT.BIN` on your SD card.
2. Add up to **32** `.z8c` or `.cube` LUT files into `LUT/` (pack `.cube` → `.z8c` with `zf-photo-lut/tools/pack_cube.py`).
   - Use **pure ASCII filenames** (stem ≤ 20 chars for exFAT compatibility).
   - Avoid lowercase **`j`** in custom menu labels (missing in the Zf ROM font; use `J`).
3. On macOS, delete `._*` sidecars before ejecting:
   ```bash
   find "/Volumes/<CARD>/LUT" -name "._*" -delete && rm -f "/Volumes/<CARD>/._LUT"
   ```

---

## 4. `Look Tuning` & `.rcp` Recipe Format *(included on `main`)*

Open **`PHOTO SHOOTING MENU` → `Look Tuning`** (directly under `3D LUT`). Press **`OK` / `Right`** to cycle values live without closing the submenu; press **`Left` / `MENU`** to go back.

| Row | Range / Options | Effect |
| --- | --- | --- |
| `Highlight` | `-2 .. +4` | `+` harder/brighter highlights, `-` softer/rolled-off |
| `Shadow` | `-2 .. +4` | `+` deeper/darker shadows, `-` lifted/open shadows |
| `Colour` | `-4 .. +4` | Global saturation around neutral luma |
| `Color Chrome` | `Off / Weak / Strong` | Darkens richly saturated non-blue tones |
| `Chrome Blue` | `Off / Weak / Strong` | Darkens strongly saturated blue skies |
| `WB Red/Blue` | `-4 .. +4` | Luma-normalized warm/cool shift |
| `WB Grn/Mag` | `-4 .. +4` | Luma-normalized green/magenta shift |
| `Recipe Mode` | `Per LUT` / `Global` | Per-LUT `.rcp` files (default) vs global `ZFLUT.CFG` |
| `Reset Tuning` | Action | Resets all 7 tuning sliders to `0` |

Optional `<slot>.rcp` file placed alongside `<slot>.z8c` (or `.cube`):

```ini
ZFRCP=1
STRENGTH=100
GRAIN=0
MIST=0
LEAK=0
DATE=0
HIGHLIGHT=1
SHADOW=1
COLOR=2
CHROME=1
CHROME_BLUE=1
WB_RB=2
WB_GM=0
```

- In `Per LUT` mode (`RECIPE_MODE=1`), switching LUTs auto-loads `<slot>.rcp`; tweaking Tuning, Strength, or FX auto-saves it (when `READONLY=0`).
- In `Global` mode (`RECIPE_MODE=0`), the 7 tuning sliders persist in `LUT/ZFLUT.CFG` (`TUNING=h/s/c/ch/cb/rb/gm`).
- Default `Fn` shortcut (`SHORTCUT=1`): short-press `Fn` = open or close the tuning HUD, `Fn + Main Dial` = switch LUT, `Fn + Front Dial` = ±25% strength, hold `Fn` = A/B original comparison.

---

## 5. Disable, Recover & Return 100% to Stock C 3.01

1. **One-time bypass:** Hold **`DELETE`** (trash button) while powering on → boots 100% stock (`escape_held=1`).
2. **Disable without flashing:** Delete or rename `LUT/ZFLUT.BIN` on the SD card.
3. **Reset settings:** Delete `LUT/ZFLUT.CFG` (and optional `LUT/*.rcp`). Your photos in `DCIM/` and LUTs remain untouched.
4. **Freeze recovery:** Power off → remove battery for 10–15 seconds → back up `DCIM/` first.
5. **Diagnostic log:** Select `Export Diag Log` at the bottom of the `3D LUT` menu to write `LUT/ZFLUT.LOG`.
6. **Full bit-for-bit restore to Stock C 3.01:** Boot into SAPP mode (`SAPPLED.BIN`, hold `i + DELETE + OK`), connect USB-C, and run:
   ```bash
   python3 /path/to/zf-mods/scripts/sapp/zf_sapp_usb.py restore-stock \
     --stock /path/to/your-private-nor-full-128m.bin \
     --backup-dir /path/to/backup-dir \
     --apply
   ```
   *(Installing an official Nikon firmware update from SD card also restores stock.)*

Full troubleshooting guide: **[TROUBLESHOOTING.md](TROUBLESHOOTING.md)** · Deep dive: **[LOOK_TUNING_AND_STOCK_C301_GUIDE.md](zf-photo-lut/docs/LOOK_TUNING_AND_STOCK_C301_GUIDE.md)**

---

## 6. License & Credits

- **License:** **`GPL-3.0-only`** ([LICENSE](LICENSE))
- **Upstream engine & ABI-v3 loader:** [`qwer20000803-hash/nikon-zf-3dlut`](https://github.com/qwer20000803-hash/nikon-zf-3dlut)
- **Upstream references:** `Wayne-u/z52-fxcore` and `YCX81/z8-extended` (see [ATTRIBUTION.md](ATTRIBUTION.md))
- **SAPP USB backup/flash/restore tooling:** [`QHXWL/zf-mods`](https://github.com/QHXWL/zf-mods)
- **Original Chinese README:** [README_ZH.md](README_ZH.md)
