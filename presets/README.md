# Original Preset LUTs & Recipes (23 Looks)

This folder contains **23 ready-to-use `.z8c` 3D LUTs** paired with **23 matching `.RCP` recipes** (including Fujifilm-style `Look Tuning`, FX presets, and native Nikon Kelvin White Balance `WB_K` for **`V8.8.7-R14`**).

> **Note:** `01_Fuji_Astia` is intentionally **not** included here because it originated from a third-party `.cube` file. Only the 23 original looks created for this project are distributed under `GPL-3.0-only`.

## How to Install

1. Copy all files from `presets/LUT/` into `SDCARD/LUT/` on your Nikon Z f SD card (right next to your compiled `ZFLUT.BIN`).
2. On macOS, remove hidden `._*` sidecars before ejecting:
   ```bash
   find "/Volumes/<CARD>/LUT" -name "._*" -delete
   ```
3. On the camera, select any look from **`PHOTO SHOOTING MENU` → `3D LUT`** or via the **`Fn` Live-View HUD**.
   - Make sure `Recipe Mode` is set to `Per LUT` (the default) so each `.RCP` loads automatically.
   - Each recipe sets Nikon's native Kelvin White Balance (`WB_K`) when active and automatically restores your camera's original WB when switching back to `Off`.

## Included Looks

| File (`.z8c`) | Menu Name | Native WB (`WB_K`) | Strength | FX | Character |
| :--- | :--- | :---: | :---: | :--- | :--- |
| `02_Hell_Luftig.z8c` | `Hell Luftig II` | `5500 K` | 95% | White Mist 1/4 | Bright airy pastels & open shadows |
| `03_Portrait_400.z8c` | `Portrait 400 II` | `5600 K` | 95% | Film Grain Low | Fine portrait grain & creamy skin tones |
| `04_Sonnenlicht.z8c` | `Sonnenlicht II` | `5300 K` | 90% | Pure | Fresh sunlit film look |
| `05_Klassik_Dia.z8c` | `Klassik Dia II` | `5200 K` | 100% | Film Grain Low | Classic daylight slide film |
| `06_Bergmorgen.z8c` | `Bergmorgen II` | `5000 K` | 95% | White Mist 1/4 | Cool alpine morning haze |
| `07_Waldgruen.z8c` | `Waldgruen II` | `5600 K` | 100% | Film Grain Low | Rich, organic forest greens |
| `08_Terrakotta.z8c` | `Terrakotta II` | `5400 K` | 95% | Film Grain Medium | Warm Mediterranean earth tones |
| `09_Gold_Stunde.z8c` | `Gold Stunde II` | `6000 K` | 100% | White Mist 1/4 | Golden-hour warmth & glow |
| `10_Abendsonne.z8c` | `Abendsonne II` | `5800 K` | 85% | Black Mist 1/4 | Soft evening light & gentle oranges |
| `11_Huettenabend.z8c` | `Huettenabend II` | `3900 K` | 90% | Black Mist 1/2 | Cozy tungsten & wood tones |
| `12_Bernstein.z8c` | `Bernstein II` | `5600 K` | 95% | Film Grain Low | Warm vintage amber |
| `14_Moody_Kino.z8c` | `Moody Kino II` | `4800 K` | 100% | Film Grain Medium | Muted, cool cinematic shadows |
| `17_Petrol_Regen.z8c` | `Petrol Regen II` | `4700 K` | 95% | Pure | Atmospheric rain & teal tones |
| `18_Kunstlicht_800.z8c` | `Kunstlicht 800 II` | `3400 K` | 90% | Black Mist 1/2 | Analog tungsten night film |
| `19_Rot_Cyan.z8c` | `Rot Cyan II` | `5000 K` | 90% | Film Grain Low | Graphic red/cyan contrast |
| `20_Neon_Nacht.z8c` | `Neon Nacht II` | `4000 K` | 95% | Black Mist 1/4 | Neon & magenta night streets |
| `21_Frost_Kupfer.z8c` | `Frost Kupfer II` | `4900 K` | 100% | Pure | Cool slate blues & copper accents |
| `22_Pacific_Mist.z8c` | `Pacific Mist` | `5600 K` | 90% | Black Mist 1/4 | Pastel teal & rosy highlights |
| `23_Kobe_Chrome.z8c` | `Kobe Chrome` | `5400 K` | 95% | Film Grain Low | Japanese street photography look |
| `24_Osaka_Neg.z8c` | `Osaka Neg` | `5200 K` | 100% | Film Grain Medium | Punchy street color negative |
| `25_Sakura_400.z8c` | `Sakura 400` | `5800 K` | 90% | Film Grain Low | Warm, rosy pastel film |
| `26_Alpine_Slide.z8c` | `Alpine Slide` | `5200 K` | 95% | Pure | Crisp landscapes & deep skies |
| `27_Kyoto_500T.z8c` | `Kyoto 500T` | `3800 K` | 95% | Black Mist 1/4 | Cinematic cool-blue night film |
