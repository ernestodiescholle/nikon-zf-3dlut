# Nikon Z f — In-Camera 3D LUTs, Look Tuning & Film FX

> **Fork of [`qwer20000803-hash/nikon-zf-3dlut`](https://github.com/qwer20000803-hash/nikon-zf-3dlut)** (`GPL-3.0-only`) · Current release: **`V8.8.7-R14`**
> **Docs:** English *(this page)* · [Original Chinese README (README_ZH.md)](README_ZH.md) · [Attribution](ATTRIBUTION.md) · [Troubleshooting](TROUBLESHOOTING.md)

> [!CAUTION]
> **Read this first:** This is an **unofficial, experimental open-source project**, not affiliated with Nikon. Everything is provided **"AS IS"** under **`GPL-3.0-only`** with no warranty. Custom firmware code can cause freezes, data loss, voided warranty, or bricking — **never test on important shoots.** See [DISCLAIMER.md](DISCLAIMER.md) before touching your camera.
>
> - **Supported camera & firmware:** **Nikon Z f on Stock C 3.01 (`Ver.03.01.00`) ONLY.** Do not flash onto any other firmware version.
> - **Source code + original presets:** No prebuilt `.BIN` plugins, Nikon firmware images, NOR backups, keys, personal photos, or third-party/commercial LUTs are included in this repo. (23 original community `.z8c` LUTs & `.RCP` recipes are included in [`presets/LUT/`](presets/LUT/).)

---

## What This Adds to Your Nikon Z f

- **Up to 32 in-camera 3D LUTs** (`.z8c` or `.cube` files on your SD card, `0%–100%` strength)
- **Fujifilm-style `Look Tuning`** — Highlight, Shadow, Colour, Color Chrome, Chrome Blue, and White Balance shifts baked in once (0 ms extra delay per photo)
- **Per-LUT recipes (`.rcp`) with native Kelvin White Balance (`WB_K`)** — automatically sets your camera's Kelvin WB when a look is active and restores your original WB when turned off
- **Interactive Live-View HUD on the `Fn` button** — adjust your look directly in Live View and see the changes immediately
- **Film & optical effects** — Mist / HDF, Film Grain, and Light Leak (with built-in stability interlocks)

---

## What It Looks Like in Camera

### Live-View Tuning HUD (`Fn` button)

Tap **Fn** in Live View to open the yellow bar near the bottom of the screen. In **`V8.8.7-R14`**, it lets you step through **`1/10 LUT`** to **`10/10 WB KELVIN`**.

![Illustration of the yellow Live-View Tuning HUD bar](docs/images/live-view-hud.svg)

*Graphic based on eight Nikon Z f display photos (the camera shows one row at a time; `V8.8.7-R14` adds row `10/10 WB KELVIN`).*

### Native Photo Shooting Menu

| | |
| :---: | :---: |
| ![Photo Shooting Menu](docs/images/menu_main.jpg)<br>**Photo Shooting Menu** — `3D LUT`, `Look Tuning`, `Mist Filter`, `Film Grain`, `Light Leak` | ![3D LUT Selection](docs/images/menu_lut_list.jpg)<br>**3D LUT List** — up to 32 slots auto-scanned from `LUT/` |
| ![3D LUT Base Controls](docs/images/menu_lut_params.jpg)<br>**3D LUT Controls** — `LUT Strength`, `Base`, `Contrast`, `Saturation`, `Brightness`, `Midtone` | ![Look Tuning Submenu](docs/images/menu_look_tuning.jpg)<br>**Look Tuning** — Highlight, Shadow, Colour, Color Chrome, Chrome Blue, WB shifts & `WB Kelvin` |
| ![Mist Filter Submenu](docs/images/menu_mist_filter.jpg)<br>**Mist Filter** — White & Black Mist (`1/4`, `1/2`, `1`) | ![Film Grain Submenu](docs/images/menu_film_grain.jpg)<br>**Film Grain** — Color Neg & B&W Neg (`L`, `M`, `H`) |
| ![Light Leak Submenu](docs/images/menu_light_leak.jpg)<br>**Light Leak** — Still & Live-View light leak presets | |

---

## Included Presets: 23 Ready-to-Use LUTs & Recipes

You don't have to start from scratch — this repository includes **23 original `.z8c` 3D LUTs** paired with **23 matching `.RCP` recipes** (pre-tuned with Look Tuning, Mist/Film Grain settings, and native Kelvin White Balance `WB_K` for `V8.8.7-R14`). Just copy the contents of [`presets/LUT/`](presets/LUT/) straight into `SDCARD/LUT/`.

- **Daylight & Portrait:** `Hell Luftig`, `Portrait 400`, `Sonnenlicht`, `Klassik Dia`, `Bergmorgen`, `Waldgruen`, `Terrakotta`
- **Warm Film:** `Gold Stunde`, `Abendsonne`, `Huettenabend`, `Bernstein`
- **Cinematic & Night:** `Moody Kino`, `Petrol Regen`, `Kunstlicht 800`, `Rot Cyan`, `Neon Nacht`, `Frost Kupfer`
- **Signature Looks:** `Pacific Mist`, `Kobe Chrome`, `Osaka Neg`, `Sakura 400`, `Alpine Slide`, `Kyoto 500T`

Browse all settings and Kelvin WB values in **[presets/README.md](presets/README.md)**.

---

## How It Works (2-Part Setup)

1. **One-time mini patch (EG stub):** Modifies only **14 out of 2,048** internal 64 KiB EG blocks so the camera can load a plugin from your SD card. The bootloader and factory calibration data are **never** touched.
2. **SD-card plugin (`LUT/ZFLUT.BIN`):** Everything else — the LUT engine, menus, HUD, recipes, and future updates — lives strictly on your SD card. Updating or disabling it never requires flashing again.

---

## Step-by-Step Setup Guide

### What You Need

- A **Nikon Z f** running **Stock C 3.01 (`Ver.03.01.00`)**
- A computer with **Python 3.8+**
- **xPack AArch64 bare-metal GCC `15.2.1-1.1`** (`aarch64-none-elf-gcc`)
- A **USB-C data cable**
- **USB SAPP tooling** from [`QHXWL/zf-mods`](https://github.com/QHXWL/zf-mods) (`scripts/sapp/zf_sapp_usb.py` + `SAPPLED.BIN`)

### Step 1 — Make a Full Backup First (Mandatory)

Do **not** skip this. Your backup contains your camera's unique calibration data and is your safety net to return 100% to stock.

1. Copy `SAPPLED.BIN` onto an exFAT/MBR SD card in the main slot.
2. Turn the Z f **off** → hold **`i` + `DELETE` + `OK`** → turn **on** for 2–5 seconds → connect USB-C within 30 seconds.
3. Dump and verify your **full 128 MiB NOR backup** using `zf_sapp_usb.py`. Store it privately offline (never share or upload it).

### Step 2 — Build & Flash the One-Time EG Stub

```bash
python3 zf-photo-lut/card_loader/tools/build_stub_eg_v8.py \
  --edition stock \
  --expected-fw-ver Ver.03.01.00 \
  --stock-eg /path/to/your-private-eg-live-before.bin \
  --out build_out/eg-stock-030100-route-b-v800.bin
```

Check the generated manifest carefully: it must report **exactly 14 modified EG units** (`31, 43, 45, 51, 66, 67, 68, 201, 202, 210, 229, 230, 1166, 1229`) and **0** bootloader / `SNOR_USER` changes. Run a dry-run first, then flash **EG-only** via SAPP. **Never use `--force`.**

### Step 3 — Build the SD-Card Plugin (`ZFLUT.BIN`)

**macOS / Linux:**

```bash
export ZF_AARCH64_GCC_BIN="/path/to/xpack-aarch64-none-elf-gcc-15.2.1-1.1/bin"
python3 zf-photo-lut/card_loader/tools/build_plugin.py \
  --abi-version 3 --plugin-version 887 --tag ZFLUT-V8.8.7-LH14 \
  --out build_out/ZFLUT_V887_LIVEHUD_R14.BIN
```

**Windows (PowerShell):**

```powershell
$env:ZF_AARCH64_GCC_BIN = "C:\path\to\xpack-aarch64-none-elf-gcc-15.2.1-1.1\bin"
python3 zf-photo-lut\card_loader\tools\build_plugin.py `
  --abi-version 3 --plugin-version 887 --tag ZFLUT-V8.8.7-LH14 `
  --out build_out\ZFLUT_V887_LIVEHUD_R14.BIN
```

Verify these 4 values in the printed JSON summary before copying anything to your SD card:

- `abi_version`: `3`
- `exec_bytes`: `<= 196608`
- `fp_simd_outside_fitter`: `0`
- `undefined_symbols`: `0`

### Step 4 — Prepare Your SD Card

Create a `LUT/` folder in the root of your SD card:

```text
SDCARD/
└── LUT/
    ├── ZFLUT.BIN          # compiled in Step 3 (renamed to ZFLUT.BIN)
    ├── 01_MyLook.z8c      # up to 32 LUTs (.z8c or .cube)
    └── 01_MyLook.RCP      # optional recipe file for that LUT
```

- **Ready-to-use presets:** Copy all 23 original `.z8c` LUTs and matching `.RCP` recipes (with `WB_K` Kelvin values) from [`presets/LUT/`](presets/LUT/) directly into `SDCARD/LUT/` — see [presets/README.md](presets/README.md) for the full list.
- **Convert `.cube` → `.z8c`** (faster loading) using `zf-photo-lut/tools/pack_cube.py`.
- **Filename rules:** Use plain **ASCII** only, stem **≤ 20 characters**, and avoid lowercase **`j`** in custom menu labels (that glyph is missing in the Z f ROM font — use `J`).
- **On macOS**, delete hidden `._*` AppleDouble files before ejecting:
  ```bash
  find "/Volumes/<CARD>/LUT" -name "._*" -delete && rm -f "/Volumes/<CARD>/._LUT"
  ```

### Step 5 — Everyday Use on the Camera

#### Pipeline Mode (`LV_MODE`)

| Mode | Setting | Best for |
| :---: | --- | --- |
| **`1`** | **3D-LV + 3D Still *(recommended)*** | Real-time `17³` Live-View preview + true `33³` Still JPEGs |
| **`0`** | **HW MIPU (0 ms)** | Maximum burst speed (EXPEED 7 hardware approximation) |
| **`2`** | **Still 3D Only** | Zero Live-View overhead + true `33³` Still JPEGs |

#### `Fn` Button Controls

- **Short tap `Fn`:** Open or close the Live-View Tuning HUD (`1/10 LUT`, `2/10 STRENGTH`, `3/10..9/10` Look Tuning sliders, `10/10 WB KELVIN`)
- **`▲ / ▼`:** Switch row · **`◄ / ►`:** Change value (live preview)
- **`OK`**, **`Fn`**, or **half-press shutter:** Close the HUD (edits save to `.rcp` automatically in the background)
- **Hold `Fn`:** Quick A/B comparison against the ungraded original
- **`Fn + Main Dial`:** Switch LUT · **`Fn + Front Dial`:** Adjust strength in `25%` steps

#### Optional Per-LUT Recipe Format (`.rcp`)

Place `<slot>.rcp` (or `.RCP`) next to `<slot>.z8c` to store a complete look for that slot:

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
WB_K=5600
```

- **`WB_K` (new in R14):** Optional native Nikon Kelvin White Balance (`2500`–`10000` K). When you select a LUT with `WB_K`, the camera switches its native Kelvin WB to that value; switching to **`Off`** or to a LUT without `WB_K` automatically restores your original Nikon WB (mode, Auto variant, Kelvin, and untouched fine-tuning). Leave `WB_K` out if you want that look to keep your camera's current WB (e.g. `AUTO 1`).
- **`WB_RB` / `WB_GM`:** Remain independent 3D-LUT colour shifts and stack cleanly with `WB_K`.
- You can also adjust every parameter directly on the camera inside **`PHOTO SHOOTING MENU` → `Look Tuning`** or via the **`Fn` HUD**.

---

## Safety Net: Disable, Recover & Return 100% to Stock

- **Boot stock once:** Hold **`DELETE`** (trash button) while powering the camera on.
- **Disable without flashing:** Delete or rename `LUT/ZFLUT.BIN` on the SD card.
- **Reset plugin settings:** Delete `LUT/ZFLUT.CFG` (and any `LUT/*.rcp` files). Your photos in `DCIM/` and LUTs stay untouched.
- **If the camera freezes:** Switch off, remove the battery for 10–15 seconds, and back up `DCIM/` first.
- **Diagnostic logs:** Select `Export Diag Log` at the bottom of the `3D LUT` menu to write `LUT/ZFLUT.LOG` (and `WB14_XX.LOG` for White Balance diagnostics).
- **Restore 100% bit-for-bit to Stock C 3.01:** Boot into SAPP mode (`SAPPLED.BIN` + hold `i + DELETE + OK`), connect USB-C, and run:
  ```bash
  python3 /path/to/zf-mods/scripts/sapp/zf_sapp_usb.py restore-stock \
    --stock /path/to/your-private-nor-full-128m.bin \
    --backup-dir /path/to/backup-dir \
    --apply
  ```
  *(Installing an official Nikon firmware update from SD card also restores stock.)*

---

## Technical Docs, License & Credits

- **Deep-dive guides:** [Look Tuning & Stock C 3.01 Guide](zf-photo-lut/docs/LOOK_TUNING_AND_STOCK_C301_GUIDE.md) · [Feature Interlocks (V8.8.6)](zf-photo-lut/docs/FEATURE_INTERLOCKS_V886.md) · [Troubleshooting](TROUBLESHOOTING.md) · [Changelog](zf-photo-lut/docs/CHANGELOG_V8.md)
- **Original Chinese README:** [README_ZH.md](README_ZH.md)
- **License:** **`GPL-3.0-only`** ([LICENSE](LICENSE))
- **Credits:**
  - Upstream 3D LUT + Film FX engine & ABI-v3 loader: [`qwer20000803-hash/nikon-zf-3dlut`](https://github.com/qwer20000803-hash/nikon-zf-3dlut)
  - SAPP USB backup/flash/restore tooling: [`QHXWL/zf-mods`](https://github.com/QHXWL/zf-mods)
  - Additional references: `Wayne-u/z52-fxcore` & `YCX81/z8-extended` (see [ATTRIBUTION.md](ATTRIBUTION.md))
