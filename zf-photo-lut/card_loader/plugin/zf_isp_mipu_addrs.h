/* SPDX-License-Identifier: GPL-3.0-only */
/* Verified Nikon Zf (C3.01 / zf-mods 03.01.02) EXPEED 7 ISP MIPU / MIPU_LV addresses,
 * Picture Control Stage-0 offsets, and Neutral (0x03C2) 344-byte recipe.
 * Disassembly-verified against eg-current-zfm.bin (79,144,343 B). */
#ifndef ZF_ISP_MIPU_ADDRS_H
#define ZF_ISP_MIPU_ADDRS_H

#include <stdint.h>

/* Proven-cacheable WBWA (MAIR[3]=0xff) zero RW cave after ZfStubState + ZfPluginSync */
#define ZF_MIPU_RAM_VA                 0x0000000a02816800ull
#define ZF_MIPU_RAM_SIZE               4608u
#define ZF_PNG_SERVICE_RAM_VA          0x0000000a02817a00ull
#define ZF_PNG_SERVICE_RAM_SIZE        512u
#define ZF_LV_PIPE_CACHE_VA            0x0000000a02817c00ull
#define ZF_LV_PIPE_CACHE_SIZE          1280u
#define ZF_PHOTO_FX_RAM_VA             0x0000000a02818100ull
#define ZF_PHOTO_FX_RAM_SIZE           512u
#define ZF_LV_REQ_SHADOW_VA            0x0000000a02818300ull
#define ZF_LV_REQ_SHADOW_SIZE          0x000004d0u /* 1,232 B >= 0x4c8 B LV task req */

/* Verified Zf C3.01 Camera State & CH2 Display Driver (0x0A02F84A88) */
#define ZF_SHOOT_MODE_VA               0x0000000a03e5c3f8ull /* prop 0x00001f8c: 0=Photo, 1=Video (546 refs) */
#define ZF_BW_MODE_VA                  0x0000000a03e5c158ull /* prop 0x06000015: 0=Color, 1=B&W Monochrome */
#define ZF_NATIVE_GRAIN_PHOTO_VA       0x0000000a03e5b358ull /* prop 0x06006714: 0=Off, 1=On (Nikon native Photo Film Grain) */
#define ZF_STILL_IMB_LAYOUT_SEL_VA     0x0000000a04001f20ull /* 0=Normal, 1=HSFC+ C15/C30, 2/3=Video */
#define ZF_DISP_DRV_DIM_VA             0x0000000a02f84d7cull /* u32 buf_w | (buf_h << 16) */
#define ZF_DISP_DRV_Y_STRIDE_VA        0x0000000a02f84d80ull /* u16 */
#define ZF_DISP_DRV_UV_STRIDE_VA       0x0000000a02f84d82ull /* u16 */
#define ZF_DISP_DRV_CROP_X0_VA         0x0000000a02f84d84ull /* u16 */
#define ZF_DISP_DRV_CROP_Y0_VA         0x0000000a02f84d86ull /* int16_t */
#define ZF_DISP_DRV_CROP_X1_VA         0x0000000a02f84d88ull /* u16 */
#define ZF_DISP_DRV_CROP_Y1_VA         0x0000000a02f84d8aull /* u16 */
/* LiveView / Menu / Playback state word (CH2 +0x30C: 0/1=LV, 2=Menu, 3=Playback) */
#define ZF_DISP_VA_STATE_VA            0x0000000a02f84d94ull

/* Verified Zf C3.01 PNG Asset Service & HUD [PC] Icon Tables */
#define ZF_PNG_ASSET_TABLE_VA          0x000000004311b9b0ull
#define ZF_PNG_ASSET_COUNT_VA          0x0000000a02822678ull
#define ZF_PNG_ASSET_TABLE_PTR_VA      0x0000000a0304f5e0ull
#define ZF_HUD_PC_SOLID_TBL_VA         0x00000000429e8168ull /* 170 x u16 */
#define ZF_HUD_PC_OUTLINE_TBL_VA       0x00000000429e82bcull /* 170 x u16 */
#define ZF_HUD_PC_ICON_COUNT           170u
#define ZF_HUD_PC_CLOUD_SOLID_ID       0x150au /* 0x4042654c Cloud PC solid */
#define ZF_HUD_PC_CLOUD_OUTLINE_ID     0x150bu /* 0x40426550 Cloud PC outline */
#define ZF_HUD_PC_HLG_SOLID_ID         0x0a7au /* 0x40426594 HLG PC solid */
#define ZF_HUD_PC_HLG_OUTLINE_ID       0x0a7bu /* 0x40426598 HLG PC outline */
#define ZF_HUD_PC_ALT_SOLID_ID         0x0a7cu /* 0x404264a8 alt/HLG PC solid */
#define ZF_HUD_PC_ALT_OUTLINE_ID       0x0a7du /* 0x404264ac alt/HLG PC outline */
#define ZF_HUD_PC_FLEX_SOLID_TBL_VA    0x00000000429e8428ull /* 6 x u16 Flexible/Creative solid */
#define ZF_HUD_PC_FLEX_OUTLINE_TBL_VA  0x00000000429e8434ull /* 6 x u16 Flexible/Creative outline */
#define ZF_HUD_PC_FLEX_ICON_COUNT      6u
#define ZF_PNG_ASSET_FLAGS_GRAY8       0x0100u /* LE u16: byte[0]=0x00 GRAY8 fmt, byte[1]=0x01 alpha */

/* Pre-embedded Zf C3.01 Video HUD (ASSIST) visibility & commit addresses (Z52 Slots 44 & 63) */
#define ZF_HUD_SLOT_VIEW_ASSIST_STATE  0x15u
#define ZF_HUD_SLOT_ASSIST             0x45u
#define ZF_HUD_SET_SLOT_VIS_VA         0x0000000040417a24ull
#define ZF_HUD_GET_SLOT_VIS_VA         0x000000004041605cull
#define ZF_HUD_SLOT_COMMIT_VA          0x000000004043674cull
#define ZF_HUD_STATE_BASE_VA           0x0000000a0341c9b0ull /* +0x20 = cached View Assist vis */
#define ZF_HUD_VIS_TABLE_BASE_VA       0x0000000a0341cf10ull /* +6 = slot 0x15, +166..168 = slot 0x45 */
#define ZF_HUD_PREV_STATE_BASE_VA      0x0000000a0341d068ull /* Previous HUD state snapshot compared by 0x4043f3d0 */
#define ZF_HUD_STATE_PC_ID_OFF         423u                  /* +0x1a7: Picture Control ID byte (0x404320d8 / 0x4043f424) */

/* Verified Zf C3.01 LiveView Retained-Pair Queue & DISP0/DISP1 MMIO */
#define ZF_LV_QUEUE_VA                 0x0000000a0305f9b8ull
#define ZF_LV_QUEUE_STRIDE             0x0a70u
#define ZF_LV_QUEUE_FIRST              0x01e0u
#define ZF_LV_QUEUE_NODE_SIZE          0x00b8u
#define ZF_LV_QUEUE_PREV               0x0a60u
#define ZF_LV_RELEASE_FN               0x0000000040e5e9fcull
#define ZF_LV_DESC_FMT_OFF             0x0000u
#define ZF_LV_DESC_Y_VA_OFF            0x0108u
#define ZF_LV_DESC_UV_VA_OFF           0x0110u
#define ZF_LV_DESC_MIN_SIZE            0x0120u
#define ZF_LV_FMT_NV16_8BIT            3u
#define ZF_LV_FMT_NV12_8BIT            4u
#define ZF_DISP0_BASE                  0x0000000015480000ull /* EVF */
#define ZF_DISP1_BASE                  0x0000000015484000ull /* LCD */
#define ZF_DISP_DIRECT_CTRL            0x1200u
#define ZF_DISP_DIRECT_Y               0x0210u

/* Verified Zf C3.01 Still JPEG0/JPEG1 MMIO */
#define ZF_JPEG0_MMIO                  0x0000000015e20000ull
#define ZF_JPEG1_MMIO                  0x0000000015e21000ull

/* Verified Zf C3.01 RTC Clock RAM (identical in Stock C3.01 & zf-mods v0.5.5, 0x40cca548..0x40ccab98) */
#define ZF_RTC_TZ_MIN_VA               0x0000000a0304e674ull /* int16_t: local timezone offset in minutes */
#define ZF_RTC_DST_VA                  0x0000000a0304e676ull /* uint8_t: DST active flag (+3600s if != 0) */
#define ZF_RTC_ACTIVE_VA               0x0000000a0304e678ull /* uint64_t: non-zero when RTC service active */
#define ZF_RTC_SEC2000_VA              0x0000000a0304e680ull /* uint32_t: UTC seconds since 2000-01-01 00:00:00 */

/* Zf C3.01 DRAM bounds */
#define ZF_DRAM_BASE                   0x0000000800000000ull
#define ZF_DRAM_LIMIT                  0x0000001000000000ull

/* EXPEED 7 Picture Control recipe (0x158 = 344 B) offsets (Zf C3.01 verified!) */
#define ZF_PC_RECIPE_SIZE              0x0158u
#define ZF_PC_RECIPE_CURVE_PTR_OFF     0x0120u
#define ZF_PC_RECIPE_CURVE_GEN_OFF     0x0128u

/* LiveView (slot 0 = 0x40e574ac -> 0x4101d2b0) — DIFFERENT FROM Z5 II! */
#define ZF_PC_LV_OBJ_MODE_OFF          0x0010u /* u32: <5 Photo LV, >=5 Video/Log LV */
#define ZF_PC_LV_OBJ_META_OFF          0x0aa8u /* NOT 0xa58! Verified in 0x4101f7d4 */
#define ZF_PC_LV_META_RECIPE_OFF       0x03b0u /* NOT 0x3d0! Verified in 0x4101f7f8 */
#define ZF_PC_LV_META_CURVE_PTR_OFF    0x04d0u /* 0x3b0 + 0x120! Verified in 0x4101d9fc */

/* Still FE & BE (slots 1, 2 = 0x4101e000) — identical to Z5 II */
#define ZF_PC_STILL_FE_X0_LV_OBJ_OFF   0x0038u
#define ZF_PC_STILL_S2_X0_LV_OBJ_OFF   0x0040u
#define ZF_PC_STILL_M_RECIPE_OFF       0x0300u
#define ZF_PC_STILL_M_CURVE_PTR_OFF    0x0420u /* 0x300 + 0x120! Verified in 0x4101e974 */

/* Stage-2 curve meta pointer & cache-invalidation gate offsets */
#define ZF_MIPU_LV_S2_IN_META_PTR_OFF  0x0008u
#define ZF_MIPU_LV_S2_IN_GATE_OFF      0x0038u
#define ZF_MIPU_LV_S2_IN_SLICE_OFF     0x003cu               /* u32: LV_S2 slice_id (0=all 4 slices, 1..4=single slice; 0x4101da5c -> 0x410e3978) */
#define ZF_MIPU_STILL_S2_IN_GATE_OFF   0x0030u
#define ZF_LV_INIT_DONE_VA             0x0000000a03c7c514ull /* u8: 0 on Frame 0, latched 1 by 0x40e54a1c; read by 0x40e576a0 (0x410f33a4) & 0x40e579a8 (LV_S2) */

/* Verified Zf C3.01 LV MIPU channel table, mutexes & HW register object selectors
 * (disassembly-verified from lv_delta_mipu_upload 0x40e48004 & hw_full_submit 0x40ca251c) */
#define ZF_MIPU_LV_CHAN_TBL_VA         0x0000000a03c74bd8ull /* 2 channels, stride 0x0b68 (+1=active, +4=mutex) */
#define ZF_MIPU_LV_CHAN_STRIDE         0x0b68u
#define ZF_MIPU_LV_MUTEX_LOCK_VA       0x0000000040d31444ull /* void lock(void *mtx) */
#define ZF_MIPU_LV_MUTEX_UNLOCK_VA     0x0000000040d313f0ull /* void unlock(void *mtx) */
#define ZF_MIPU_HW_OBJ_TBL_VA          0x0000000a02fbc6d8ull /* u64[2] primary hw_obj per channel */
#define ZF_MIPU_HW_SHADOW_SEL_VA       0x0000000a02fbc788ull /* u32[2]: 1 -> use shadow hw_obj below */
#define ZF_MIPU_HW_SHADOW_CH0_VA       0x0000000a028086d8ull /* fn_40c1356c(0) */
#define ZF_MIPU_HW_SHADOW_CH1_VA       0x0000000a028086f0ull /* fn_40c1356c(1) */

/* Verified Zf C3.01 writable RAM LV upload stage (0x40e5aa38) & MIPU EOF IRQ callbacks */
#define ZF_MIPU_LV_UPLOAD_STAGE_VA     0x0000000040e5aa38ull
#define ZF_MIPU_LV_UPLOAD_TBL_SLOT0_VA 0x0000000a02bc9e90ull
#define ZF_MIPU_LV_UPLOAD_TBL_SLOT1_VA 0x0000000a02bcbb78ull
#define ZF_MIPU_LV_UPLOAD_TBL_SLOT2_VA 0x0000000a02bcd638ull
#define ZF_MIPU_LV_UPLOAD_TBL_SLOT3_VA 0x0000000a02bcedd8ull
#define ZF_MIPU_LV_UPLOAD_TBL_SLOT4_VA 0x0000000a02bd0610ull
#define ZF_MIPU_LV_UPLOAD_TBL_SLOT5_VA 0x0000000a02bd4d50ull
#define ZF_MIPU_EOF_IRQ_CB_TBL_VA      0x0000000a02fbc6e8ull /* u64[2] */
#define ZF_MIPU_EOF_IRQ_ORIG_CH0_VA    0x0000000040e53628ull
#define ZF_MIPU_EOF_IRQ_ORIG_CH1_VA    0x0000000040e5357cull
#define ZF_MIPU_EOF_EVT_CH0            0x410b0001u
#define ZF_MIPU_EOF_EVT_CH1            0x410b0002u
#define ZF_MIPU_LV_SYNC_FLG_VA         0x0000000a03c78978ull
#define ZF_MIPU_LV_TWAI_FLG_VA         0x0000000040d311f4ull
#define ZF_MIPU_LV_PKT_OUT_S2_OFF      0x20e0u

/* Still Backend metadata offsets */
#define ZF_MIPU_STILL_R_META_OFF       0x0710u
#define ZF_MIPU_STILL_M_CAT_OFF        0x0000u
#define ZF_MIPU_STILL_M_HEIF_OFF       0x02fcu

/* Stage-1 output struct offsets (Zf C3.01 disassembly-verified: LV != Still!)
 *   - LV    S1 (0x410dbda4 & HW uploader 0x40e468ac): s1_col = out_s1 + 0x1d8, M1 = +0x1ea
 *   - Still S1 (0x410dc418 & HW uploader 0x40e46824): s1_col = out_s1 + 0x39c, M1 = +0x3ae */
#define ZF_MIPU_S1_PRIMARY_COL_OFF     0x01d8u
#define ZF_MIPU_S1_LV_COL_OFF          0x01d8u
#define ZF_MIPU_S1_LV_MIN_BYTES        0x0300u
#define ZF_MIPU_S1_STILL_COL_OFF       0x039cu
#define ZF_MIPU_S1_STILL_MIN_BYTES     0x04a0u
#define ZF_MIPU_S1_M1_OFF              0x0012u
#define ZF_MIPU_S1_MIN_BYTES           0x0300u

/* Stage-2 output struct offsets (identical to Z5 II, verified at 0x410dc814/0x410dca34) */
#define ZF_MIPU_S2_LV_COL_OFF          0x0794u
#define ZF_MIPU_S2_LV_FLG_OFF          0x3c6du
#define ZF_MIPU_S2_LV_MIN_BYTES        0x3c90u
#define ZF_MIPU_S2_STILL_COL_OFF       0x087cu
#define ZF_MIPU_S2_STILL_FLG_OFF       0x3d5au
#define ZF_MIPU_S2_STILL_MIN_BYTES     0x3d80u

/* CPXS 32-sector per-hue HSL matrix offsets inside s2_col (6 x 32 int16_t, Q8).
 * Dual-bank layout verified in Nikon Zf C3.01 eg.bin (0x40e48880 / 0x410e5764):
 *   - Bank 0 (primary HW bank, MMIO 0x3000..0x3280): s2_col + 0x000..0x280, flags 0,2,4,6,8,10
 *   - Bank 1 (secondary HW bank, MMIO 0x3040..0x32C0): s2_col + 0x040..0x2C0, flags 1,3,5,7,9,11 */
#define ZF_MIPU_S2_CPXS0_A_OFF         0x0000u
#define ZF_MIPU_S2_CPXS0_B_OFF         0x0080u
#define ZF_MIPU_S2_CPXS0_C_OFF         0x0100u
#define ZF_MIPU_S2_CPXS0_D_OFF         0x0180u
#define ZF_MIPU_S2_CPXS0_E_OFF         0x0200u
#define ZF_MIPU_S2_CPXS0_F_OFF         0x0280u
#define ZF_MIPU_S2_CPXS_A_OFF          0x0040u
#define ZF_MIPU_S2_CPXS_B_OFF          0x00c0u
#define ZF_MIPU_S2_CPXS_C_OFF          0x0140u
#define ZF_MIPU_S2_CPXS_D_OFF          0x01c0u
#define ZF_MIPU_S2_CPXS_E_OFF          0x0240u
#define ZF_MIPU_S2_CPXS_F_OFF          0x02c0u
#define ZF_MIPU_S2_CPXS_SECTORS        32u
#define ZF_MIPU_S2_CPXS_ROWS           6u

/* Post-gamma 65-point per-channel RGB curves inside s2_col (3 x 65 uint16_t, 0..4095) */
#define ZF_MIPU_S2_RGB65_R_OFF         0x09deu
#define ZF_MIPU_S2_RGB65_G_OFF         0x0a60u
#define ZF_MIPU_S2_RGB65_B_OFF         0x0ae2u
#define ZF_MIPU_S2_RGB65_POINTS        65u
#define ZF_MIPU_S2_RGB65_MAX           4095u

/* Stage-2 dirty/upload flag indices inside s2_flg */
#define ZF_MIPU_FLG_CPXS0_A            0x00u
#define ZF_MIPU_FLG_CPXS0_B            0x02u
#define ZF_MIPU_FLG_CPXS0_C            0x04u
#define ZF_MIPU_FLG_CPXS0_D            0x06u
#define ZF_MIPU_FLG_CPXS0_E            0x08u
#define ZF_MIPU_FLG_CPXS0_F            0x0au
#define ZF_MIPU_FLG_CPXS_A             0x01u
#define ZF_MIPU_FLG_CPXS_B             0x03u
#define ZF_MIPU_FLG_CPXS_C             0x05u
#define ZF_MIPU_FLG_CPXS_D             0x07u
#define ZF_MIPU_FLG_CPXS_E             0x09u
#define ZF_MIPU_FLG_CPXS_F             0x0bu
#define ZF_MIPU_FLG_RGB65_R            0x0eu
#define ZF_MIPU_FLG_RGB65_G            0x0fu
#define ZF_MIPU_FLG_RGB65_B            0x10u

/* Native Nikon Zf C3.01 stock Neutral (0x03C2) 0x158-byte Picture Control recipe.
 * Points to verified Zf C3.01 ROM descriptor 0x43EB9FE8 at +0x118..+0x11F. */
static const uint8_t k_zf_neutral_recipe[344] = {
    0x4Eu, 0x45u, 0x55u, 0x54u, 0x52u, 0x41u, 0x4Cu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x80u, 0x00u, 0x00u, 0x00u, 0x88u, 0x00u, 0x00u, 0x00u, 0x84u, 0x00u, 0x00u, 0x00u, 0x82u, 0x00u, 0x00u, 0x00u,
    0x80u, 0x00u, 0x00u, 0x00u, 0x80u, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u,
    0x80u, 0x00u, 0x00u, 0x00u, 0x80u, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u,
    0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u,
    0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u,
    0x80u, 0x00u, 0x00u, 0x00u, 0x88u, 0x00u, 0x00u, 0x00u, 0x84u, 0x00u, 0x00u, 0x00u, 0x82u, 0x00u, 0x00u, 0x00u,
    0x80u, 0x00u, 0x00u, 0x00u, 0x80u, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u,
    0x80u, 0x00u, 0x00u, 0x00u, 0x80u, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u,
    0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u,
    0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u,
    0x80u, 0x00u, 0x00u, 0x00u, 0x88u, 0x00u, 0x00u, 0x00u, 0x84u, 0x00u, 0x00u, 0x00u, 0x82u, 0x00u, 0x00u, 0x00u,
    0x80u, 0x00u, 0x00u, 0x00u, 0x80u, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u,
    0x80u, 0x00u, 0x00u, 0x00u, 0x80u, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u,
    0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u,
    0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u, 0xFFu, 0x00u, 0x00u, 0x00u,
    0xC2u, 0x03u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE8u, 0x9Fu, 0xEBu, 0x43u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xFFu, 0xFFu, 0xFFu, 0xFFu,
    0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu,
    0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu,
    0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu,
};

#endif /* ZF_ISP_MIPU_ADDRS_H */
