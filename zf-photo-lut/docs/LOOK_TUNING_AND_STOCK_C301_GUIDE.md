# Nikon Zf Stock C 3.01 — Build Guide, Look Tuning, `.rcp` Recipes & Recovery

> [!CAUTION]
> **Disclaimer:** This is an **unofficial, experimental open-source project** not affiliated with or endorsed by Nikon Corporation. All code is provided **"AS IS"** under **`GPL-3.0-only`** without warranty of any kind. Flashing or running custom camera code carries real risk (freezes, data loss, voided warranty, or bricking). **Do not use on irreplaceable shoots or commercial work.** Read [DISCLAIMER.md](../../DISCLAIMER.md), [AGENTS.md](../../AGENTS.md), and [TROUBLESHOOTING.md](../../TROUBLESHOOTING.md) before doing anything on real hardware.
>
> **Firmware compatibility:** All hook addresses in this repository target **Nikon Zf Stock C 3.01 (`Ver.03.01.00`) only**. Do **not** flash onto any other firmware version. No Nikon firmware, NOR dumps, prebuilt `.BIN` plugins, or commercial LUTs are included in this repository.

---

## 1. Two-Layer Architecture

1. **Permanent minimal EG stub (flashed once to EG units only):**
   - Route-B V8.0.0 ABI-v3 minimal stub (`--edition stock`), patching **14 out of 2,048** 64 KiB NOR units inside the EG region (`22..1229`).
   - Bootloader (`units 0..21`) and `SNOR_USER` / factory calibration (`units 1230..2047`) are **never** modified.
   - Without `LUT/ZFLUT.BIN` on the SD card (or while holding `DELETE` at power-on), the camera behaves as stock C 3.01.
2. **Hot-swappable SD-card plugin (`LUT/ZFLUT.BIN`):**
   - Contains the 3D LUT engine, `Look Tuning` submenu, `.rcp` recipe loader/saver, Mist/HDF, Film Grain, Light Leak, and Date Stamp.
   - All plugin updates, bugfixes, and LUT changes happen strictly on the SD card — **no re-flashing required**.

---

## 2. Real-Hardware Fixes Included (Stock C 3.01)

This branch includes four real-hardware fixes verified on a Stock C 3.01 Nikon Zf:

1. **macOS / Linux ARM toolchain support (`build_plugin.py`, `build_stub_eg_v8.py`):** Removes hardcoded `.exe` suffixes via `resolve_tool()`.
2. **Stock C 3.01 menu freeze fix (`zf_plugin_menu.c`):** On Stock C 3.01, page registry slots `0x61e..0x620` are live 720×480 Nikon HUD pages. Unconditionally using verified unused dummy slots `0x69e..0x6a2` (plus `0x6a3` for `Look Tuning`) resolves the overlay blanking and freeze.
3. **LiveView focus-loupe zoom Film Grain fix (`zf_isp_mipu.c`, `zf_photo_fx.c`, `zf_plugin_main.c`, `zf_plugin_state.h`, `build_plugin.py`):** Zooming in LiveView (`+`/`-`) invokes `ZF_ENGINE151_STILL_BASE` (`STILL_FE`) at 30–60 fps, which tripped the burst watchdog and shed still Film Grain. Burst/epoch tracking is moved into `zf_record_still_capture_start()`, called only from `ZF_MIPU_SLOT_STILL_BE_S0` (once per real photo). Also fixes stale `still_job_t0` resets in `LV_MODE=0` and guards `disp == 2/3` bypasses.
4. **Still Light Leak vertical-stripe fix (`zf_photo_fx_kernel.c`):** Zeroes the full 128-node `row_m[]` / `row_s[]` scratch buffers so 4-tap cubic B-spline taps at rounded ROI edges never read stale scratch memory, and clamps `a1 <= (w >> 3) + 1`.

---

## 3. How to Build & Install Yourself

### Prerequisites

- **Python 3.8+**
- **xPack AArch64 bare-metal GCC `15.2.1-1.1`** (`aarch64-none-elf-gcc`)
- **USB SAPP tooling** from [`QHXWL/zf-mods`](https://github.com/QHXWL/zf-mods) (`scripts/sapp/zf_sapp_usb.py` + `SAPPLED.BIN`) for backup, EG-only flashing, and full stock restore

Set `ZF_AARCH64_GCC_BIN` to your compiler's `bin/` directory (or place it under `toolchain/`).

### Step A — Full Offline Backup FIRST (Mandatory)

1. Put `SAPPLED.BIN` on a freshly formatted ExFAT/MBR SD card in the main SD slot.
2. With the camera powered off, hold **`i` + `DELETE` + `OK`**, power on for 2–5 seconds, and connect USB-C directly to your computer within 30 seconds.
3. Create and verify a **full 128 MiB NOR backup** using `zf_sapp_usb.py`. Store it offline and **never share it** (it contains your camera's unique calibration data and serial number).

### Step B — Build & Flash the 14-Unit Stock EG Stub (One-Time Only)

```bash
python3 zf-photo-lut/card_loader/tools/build_stub_eg_v8.py \
  --edition stock \
  --expected-fw-ver Ver.03.01.00 \
  --stock-eg /path/to/your-private-eg-live-before.bin \
  --out build_out/eg-stock-030100-route-b-v800.bin
```

Confirm the manifest reports **only 14 modified EG units** (`31, 43, 45, 51, 66, 67, 68, 201, 202, 210, 229, 230, 1166, 1229`) with **0** changes to the bootloader (`0..21`) or `SNOR_USER` (`1230..2047`). Run a dry-run first, then flash **EG-only** via SAPP.

> **Never** use `--force`, and never write to bootloader, upper NOR / `SNOR_USER`, or NAND.

### Step C — Build `ZFLUT.BIN` from Source

**macOS / Linux / WSL:**

```bash
export ZF_AARCH64_GCC_BIN="/path/to/xpack-aarch64-none-elf-gcc-15.2.1-1.1/bin"
python3 zf-photo-lut/card_loader/tools/build_plugin.py \
  --abi-version 3 \
  --plugin-version 850 \
  --tag ZFLUT-V8.5.0-FJT \
  --out build_out/ZFLUT_V850_FUJITUNE.BIN
```

**Windows PowerShell:**

```powershell
$env:ZF_AARCH64_GCC_BIN = "C:\path\to\xpack-aarch64-none-elf-gcc-15.2.1-1.1\bin"
python zf-photo-lut\card_loader\tools\build_plugin.py `
  --abi-version 3 --plugin-version 850 --tag ZFLUT-V8.5.0-FJT `
  --out build_out\ZFLUT_V850_FUJITUNE.BIN
```

Check the JSON build output before copying to your card:

- `abi_version == 3`
- `exec_bytes <= 196608`
- `total_dram_bytes <= 524288`
- `fp_simd_outside_fitter == 0`
- `undefined_symbols == 0`

### Step D — Prepare the SD Card

1. Create a `LUT/` folder at the root of your SD card (ExFAT or FAT32).
2. Copy `build_out/ZFLUT_V850_FUJITUNE.BIN` to `LUT/ZFLUT.BIN`.
3. Copy up to **32** `.z8c` or `.cube` LUT files into `LUT/` (pack `.cube` → `.z8c` with `zf-photo-lut/tools/pack_cube.py`).
   - Use **pure ASCII filenames** (stem ≤ 20 chars for exFAT compatibility).
   - Avoid lowercase **`j`** in custom menu labels (missing in the Zf ROM bitmap font; use uppercase `J` instead).
4. On macOS, delete AppleDouble sidecars before ejecting:

   ```bash
   find "/Volumes/<CARD>/LUT" -name "._*" -delete && rm -f "/Volumes/<CARD>/._LUT"
   ```

---

## 4. Using `Look Tuning` & Per-LUT `.rcp` Recipes

Open **`PHOTO SHOOTING MENU` → `Look Tuning`** (directly below `3D LUT`). All 9 rows cycle inline when pressing **`OK` / `Right`** without closing the submenu; press **`Left` / `MENU`** to exit.

| Row | Range / Options | Effect |
| --- | --- | --- |
| `Highlight` | `-2 .. +4` | `+` harder/brighter highlights, `-` softer/rolled-off |
| `Shadow` | `-2 .. +4` | `+` deeper/darker shadows, `-` lifted/open shadows |
| `Colour` | `-4 .. +4` | Global saturation around neutral luma |
| `Color Chrome` | `Off / Weak / Strong` | Darkens richly saturated non-blue tones |
| `Chrome Blue` | `Off / Weak / Strong` | Darkens strongly saturated blue skies |
| `WB Red/Blue` | `-4 .. +4` | Luma-normalized warm/cool shift |
| `WB Grn/Mag` | `-4 .. +4` | Luma-normalized green/magenta shift |
| `Recipe Mode` | `Per LUT` / `Global` | Per-LUT `.rcp` recipes (default) vs global `ZFLUT.CFG` |
| `Reset Tuning` | Action | Resets all 7 tuning sliders to `0` |

All 7 adjustments are baked once in pure integer Q12 math from a cached untuned `base_cube` into the active `Z8Cube` (zero per-frame / per-photo runtime overhead). The tuning hash is mixed into `ZFLUT.CACHE` keys (`content_fp ^ tuning_hash`), so tuned grades never collide with untuned cached MIPU grades.

### `.rcp` Recipe File Format

In `Per LUT` mode (`RECIPE_MODE=1`), an optional plain-text `<slot>.rcp` file placed alongside `<slot>.z8c` (or `<slot>.cube`) stores the complete look recipe:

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

- Switching LUTs automatically loads `<slot>.rcp` if present (or resets tuning to `0` if absent).
- Adjusting any Look Tuning slider, Strength, or Photo FX auto-saves `<slot>.rcp` (when `READONLY=0`).
- Returning all fields to defaults removes the `.rcp` file automatically.
- In `Global` mode (`RECIPE_MODE=0`), the 7 sliders persist in `LUT/ZFLUT.CFG` (`TUNING=h/s/c/ch/cb/rb/gm`).

### Shortcuts, LiveView Modes & Stability Tips

- **`SHORTCUT=1` (default):** Short-press `Fn` = next LUT, `Fn + Main Dial` = switch LUT, `Fn + Front Dial` = ±25% strength, hold `Fn` = A/B original comparison.
- **LV Modes:** `0` = HW MIPU (0 ms), `1` = 17³ 3D-LV + True 3D Still (recommended), `2` = Still 3D LUT Only.
- **Stability tip:** Combining 3D LUT with Mist + Film Grain + Light Leak + Date Stamp all at once can hit Nikon's internal hardware JPEG semaphore timeout and freeze the camera. Stick to **3D LUT solo or at most 1 extra Photo FX**.

---

## 5. How to Disable, Recover & Return 100% to Stock C 3.01

- **One-time bypass (no card edit):** Hold **`DELETE`** while turning the camera on → boots 100% stock (`escape_held=1`).
- **Disable permanently (no flashing):** Delete or rename `LUT/ZFLUT.BIN` on the SD card.
- **Reset settings:** Delete `LUT/ZFLUT.CFG` (and optional `LUT/*.rcp` files). Your photos in `DCIM/` and LUT files stay untouched.
- **Freeze recovery:** Power off → remove battery for 10–15 seconds → back up `DCIM/` on a computer first.
- **Diagnostics:** Select `Export Diag Log` at the bottom of the `3D LUT` menu to write `LUT/ZFLUT.LOG`.
- **Full bit-for-bit restore to Stock C 3.01:**
  Boot into SAPP mode (using `SAPPLED.BIN` and `i + DELETE + OK`), connect USB-C, and run:

  ```bash
  python3 /path/to/zf-mods/scripts/sapp/zf_sapp_usb.py restore-stock \
    --stock /path/to/your-private-nor-full-128m.bin \
    --backup-dir /path/to/backup-dir \
    --apply
  ```

  *(Installing an official Nikon firmware update from SD card also overwrites the EG stub back to stock.)*

---

## 6. Attribution

- Core 3D LUT + Mist/HDF + Film Grain + Light Leak + Date Stamp engine and ABI-v3 loader: **[`qwer20000803-hash/nikon-zf-3dlut`](https://github.com/qwer20000803-hash/nikon-zf-3dlut)** (`GPL-3.0-only`)
- Reference projects acknowledged upstream: **`Wayne-u/z52-fxcore`**, **`YCX81/z8-extended`**
- SAPP USB backup/flash/restore tooling: **[`QHXWL/zf-mods`](https://github.com/QHXWL/zf-mods)**
