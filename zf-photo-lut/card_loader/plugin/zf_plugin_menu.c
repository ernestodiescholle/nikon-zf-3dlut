/* SPDX-License-Identifier: GPL-3.0-only */
/* Native Nikon Zf C3.01 Menu UI Integration for SD-Card-Loaded V6 Plugin (Route B).
 * Dynamically attaches the 50-row Photo Shooting Menu, vtbl[4] badge hook, and 0x061c Picker
 * into RW RAM at plugin load time — leaving stock EG 100% unmodified when ZFLUT.BIN is absent!
 */
#include "zf_plugin_state.h"
#include "zf_photo_fx.h"

#define ZF_STR_TITLE       0x6400u
#define ZF_STR_SUMMARY     0x6401u
#define ZF_STR_OFF         0x6402u
#define ZF_STR_LV_TOGGLE   0x6403u
#define ZF_STR_RELOAD_SD   0x6404u
#define ZF_STR_SUBTITLE    0x6405u
#define ZF_STR_STRENGTH    0x6406u
#define ZF_STR_SHORTCUT    0x6407u
#define ZF_STR_LV_ON       0x6408u
#define ZF_STR_LV_OFF      0x6409u
#define ZF_STR_DIAG_IDLE   0x640au
#define ZF_STR_DIAG_OK     0x640bu
#define ZF_STR_DIAG_ERR    0x640cu
#define ZF_STR_LV_FAST     0x640du
#define ZF_STR_RO_OFF      0x640eu
#define ZF_STR_RO_ON       0x640fu
#define ZF_STR_SLOT_BASE   0x6410u /* 0x6410..0x642f: 32 LUT slots */
#define ZF_STR_STR_BASE    0x6430u /* 0x6430..0x643a: distinct IDs for 0%..100% strength */
#define ZF_STR_SC_BASE       0x643cu /* 0x643c..0x643f: distinct IDs for 4 shortcut modes */
#define ZF_STR_MIST_TITLE    0x6440u
#define ZF_STR_MIST_SUMMARY  0x6441u
#define ZF_STR_MIST_SUBTITLE 0x6442u
#define ZF_STR_GRAIN_TITLE   0x6443u
#define ZF_STR_GRAIN_SUMMARY 0x6444u
#define ZF_STR_GRAIN_SUBTITLE 0x6445u
#define ZF_STR_LEAK_TITLE    0x6446u
#define ZF_STR_LEAK_SUMMARY  0x6447u
#define ZF_STR_LEAK_SUBTITLE 0x6448u
#define ZF_STR_LV_HW3D     0x644cu
#define ZF_STR_MIST_OPT_BASE 0x6450u /* 0x6450..0x6459: 10 mist+HDF choices */
#define ZF_STR_GRAIN_OPT_BASE 0x6460u /* 0x6460..0x6466: 7 negative-film grain choices */
#define ZF_STR_LEAK_OPT_BASE  0x6470u /* 0x6470..0x6478: 9 random light leak choices (Still + LV) */
#define ZF_STR_BASE_PC_BASE   0x6480u /* 0x6480..0x6482: Neutral / Standard / Flat */
#define ZF_STR_CONT_BASE      0x6490u /* 0x6490..0x64a8: 25 distinct IDs for pc_contrast_q + 12 */
#define ZF_STR_SAT_BASE       0x64b0u /* 0x64b0..0x64c8: 25 distinct IDs for pc_sat_q + 12 */
#define ZF_STR_BRI_BASE       0x64d0u /* 0x64d0..0x64dc: 13 distinct IDs for pc_bright_q + 6 */
#define ZF_STR_GAM_BASE       0x64e0u /* 0x64e0..0x64ea: 11 distinct IDs for post_gamma_idx */
#define ZF_STR_TUNE_TITLE     0x6500u
#define ZF_STR_TUNE_SUMMARY   0x6501u
#define ZF_STR_TUNE_SUBTITLE  0x6502u
#define ZF_STR_TUNE_ROW_A     0x6510u /* 0x6510..0x6519: Look Tuning row bank A */
#define ZF_STR_TUNE_ROW_B     0x6520u /* 0x6520..0x6529: Look Tuning row bank B */

#define ZF_ITEM_3DLUT_ROW    0x5f00u
#define ZF_ITEM_MIST_ROW     0x5f01u
#define ZF_ITEM_GRAIN_ROW    0x5f02u
#define ZF_ITEM_LEAK_ROW     0x5f03u
#define ZF_ITEM_TUNE_ROW     0x5f05u
#define ZF_ITEM_CHOICE_0     0x5f10u
#define ZF_ITEM_CHOICE_1     0x5f11u
#define ZF_ITEM_CHOICE_32    0x5f30u
#define ZF_ITEM_CHOICE_LV    0x5f40u
#define ZF_ITEM_CHOICE_RLD   0x5f41u
#define ZF_ITEM_CHOICE_STR   0x5f42u
#define ZF_ITEM_CHOICE_KEY   0x5f43u
#define ZF_ITEM_CHOICE_LOG   0x5f44u
#define ZF_ITEM_CHOICE_RO    0x5f45u
#define ZF_ITEM_CHOICE_BASE  0x5f46u
#define ZF_ITEM_CHOICE_CONT  0x5f47u
#define ZF_ITEM_CHOICE_SAT   0x5f48u
#define ZF_ITEM_CHOICE_BRI   0x5f49u
#define ZF_ITEM_CHOICE_GAM   0x5f4au
#define ZF_ITEM_MIST_OPT0    0x5f50u /* 0x5f50..0x5f59 */
#define ZF_ITEM_GRAIN_OPT0   0x5f60u /* 0x5f60..0x5f66 */
#define ZF_ITEM_LEAK_OPT0    0x5f70u /* 0x5f70..0x5f78 */
#define ZF_ITEM_TUNE_OPT0    0x5f90u /* 0x5f90..0x5f99 */

#define ZF_LUT_PICKER_PID         0x061cu
#define ZF_LUT_PICKER_PID_STOCK   0x061cu
#define ZF_LUT_PICKER_PID_ZFMODS  0x069eu
#define ZF_MIST_PICKER_PID_STOCK  0x061du
#define ZF_MIST_PICKER_PID_ZFMODS 0x069fu
#define ZF_GRAIN_PICKER_PID_STOCK 0x061eu
#define ZF_GRAIN_PICKER_PID_ZFMODS 0x06a0u
#define ZF_LEAK_PICKER_PID_STOCK  0x061fu
#define ZF_LEAK_PICKER_PID_ZFMODS 0x06a1u
#define ZF_TUNING_PICKER_PID_ZFMODS 0x06a3u

/* Stock Nikon Zf C3.01 Menu RW RAM & ROM constants */
#define PHOTO_PT_FIELD_VA     0x0000000a028cfb20ull
#define STOCK_PHOTO_ROWS_VA   0x0000000043bb0658ull
#define STOCK_PHOTO_EVGS_VA   0x0000000043bb0ec8ull
#define STOCK_PHOTO_COUNT     49u
#define PHOTO_VTBL3_VA        0x0000000a028ea330ull
#define PHOTO_VTBL4_VA        0x0000000a028ea338ull
#define SET_PC_VTBL3_VA       0x0000000a028eadf8ull /* Set Picture Control (pid=0x53, item=0x29cb, rule 0x30) */
#define MNG_PC_VTBL3_VA       0x0000000a028eb0a0ull /* Manage Picture Control (pid=0x64, item=0x29ed, rule 0x4d) */
#define HLG_PC_VTBL3_VA       0x0000000a028eb2a8ull /* Set Picture Control HLG (pid=0x6b, item=0x2ca8, rule 0x51) */
#define ZF_ITEM_NATIVE_GRAIN_ROW  0x2d52u /* Photo Shooting Menu row 26: Film grain options (pid=0x79, rule 0x5d) */
#define NATIVE_GRAIN_VTBL3_VA     0x0000000a028eb5a0ull
#define ZF_ITEM_AUTO_BKT_ROW      0x2b6eu /* Photo Shooting Menu row 40: Auto bracketing (pid=0x8d, rule 0x60) */
#define AUTO_BKT_VTBL3_VA         0x0000000a028eb7d0ull
#define ZF_AVAIL_REASON_VA    0x0000000a028315a0ull /* Updated by 0x403a755c; 0x183 = generic unavailable */
#define LCD_IMENU_EVENT_VA        0x0000000a02840e48ull /* SM 0x0a02840e20 +0x28 on_event (orig 0x40459828) */
#define LCD_IMENU_SUBSTATE_VA     0x0000000a02840e70ull /* u32: 0 = 12-tile grid */
#define EVF_IMENU_EVENT_VA        0x0000000a02845b48ull /* SM 0x0a02845b20 +0x28 on_event (orig 0x40493b9c) */
#define EVF_IMENU_SUBSTATE_VA     0x0000000a02845b74ull /* u32: 0 = 12-tile grid */
#define IMENU_SUBSTRIP_OPEN_VA    0x0000000a02846ae0ull /* SM 0x0a02846ac8 +0x18 on_open (orig 0x404b46bc; fixed from +0x10!) */
#define IMENU_MODE_VA             0x0000000a034676f0ull /* u32: 0x00=Photo EVF, 0x53=Photo LCD, 0xa7=Video */
#define UI_MODE_VA                0x0000000a034593f0ull /* u32: 4/5=LCD i-Menu, 15/16=PB i-Menu, 24/25=EVF i-Menu */
#define PICKER_REG_VA         0x0000000a0291ded8ull
#define PICKER_REG_STOCK_VA   0x0000000a0291ded8ull
#define PICKER_REG_ZFMODS_VA  0x0000000a02920f98ull
#define MIST_REG_STOCK_VA     0x0000000a0291df38ull
#define MIST_REG_ZFMODS_VA    0x0000000a02920ff8ull
#define GRAIN_REG_STOCK_VA    0x0000000a0291df98ull
#define GRAIN_REG_ZFMODS_VA   0x0000000a02921058ull
#define LEAK_REG_STOCK_VA     0x0000000a0291dff8ull
#define LEAK_REG_ZFMODS_VA    0x0000000a029210b8ull
#define TUNING_REG_ZFMODS_VA  0x0000000a02921178ull
#define STOCK_PAGE_PARENT_VA  0x0000000a028f94b8ull

typedef uint32_t (*zf_page_avail_fn)(void *page);
typedef uint64_t (*zf_photo_refresh_fn)(void *page);
typedef void    *(*zf_find_cell_fn)(void *page, uint32_t item_id, uint32_t cell_tag);
typedef void     (*zf_cell_void_fn)(void *cell);
typedef void     (*zf_cell_set_text_fn)(void *cell, uint32_t mode, uint32_t str_id);
typedef int      (*zf_menu_is_restore_fn)(void);
typedef void     (*zf_menu_focus_item_fn)(void *page, uint32_t item_id);
typedef void     (*zf_menu_check_item_fn)(void *page, uint32_t item_id, uint32_t on);
typedef void     (*zf_menu_set_enabled_fn)(void *page, uint32_t item_id, uint32_t disabled);
typedef void     (*zf_menu_highlight_row_fn)(void *page, uint32_t row_idx, uint32_t on);
typedef void    *(*zf_find_item_fn)(uint32_t item_id, void *page_tree);
typedef void     (*zf_cell_set_str_fn)(void *cell, uint32_t str_id);
typedef void     (*zf_page_void_fn)(void *obj);
typedef void     (*zf_ui_render_kick_fn)(void *cb, uint32_t a, uint32_t b);
typedef void     (*zf_imenu_event_fn)(uint32_t ev);
typedef void     (*zf_imenu_void_fn)(void);
typedef uint32_t (*zf_imenu_u32_void_fn)(void);
typedef uint32_t (*zf_imenu_u32_u32_fn)(uint32_t arg);
typedef void     (*zf_set_menu_target_fn)(uint32_t pid, uint32_t parent_item);
typedef void     (*zf_launch_menu_fn)(uint32_t event_code);
typedef uint32_t (*zf_eval_avail_rule_fn)(uint32_t rule_id, void *page);

#define ZF_ORIG_PHOTO_AVAIL   ((zf_page_avail_fn)0x405e63d8ull)
#define ZF_ORIG_PHOTO_REFRESH ((zf_photo_refresh_fn)0x405e6528ull)
#define ZF_ORIG_SET_PC_AVAIL  ((zf_page_avail_fn)0x405f383cull)
#define ZF_ORIG_MNG_PC_AVAIL  ((zf_page_avail_fn)0x405f4b84ull)
#define ZF_ORIG_HLG_PC_AVAIL  ((zf_page_avail_fn)0x40606c84ull)
#define ZF_ORIG_NATIVE_GRAIN_AVAIL ((zf_page_avail_fn)0x405fca84ull)
#define ZF_ORIG_AUTO_BKT_AVAIL     ((zf_page_avail_fn)0x405ffd2cull)
#define ZF_EVAL_AVAIL_RULE        ((zf_eval_avail_rule_fn)0x403a755cull)
#define ZF_ORIG_LCD_IMENU_EVENT   ((zf_imenu_event_fn)0x40459828ull)
#define ZF_ORIG_EVF_IMENU_EVENT   ((zf_imenu_event_fn)0x40493b9cull)
#define ZF_ORIG_SUBSTRIP_OPEN     ((zf_imenu_void_fn)0x404b46bcull)
#define ZF_IMENU_COMMIT_CURSOR    ((zf_imenu_void_fn)0x404d6eecull)
#define ZF_IMENU_GET_CURSOR       ((zf_imenu_u32_void_fn)0x404e51ecull)
#define ZF_IMENU_GET_TILE_ID      ((zf_imenu_u32_u32_fn)0x404e5fd0ull)
#define ZF_IMENU_GET_TILE_FLAGS   ((zf_imenu_u32_u32_fn)0x404e4914ull)
#define ZF_SET_MENU_TARGET        ((zf_set_menu_target_fn)0x4038dd98ull)
#define ZF_LAUNCH_BANK2_MENU      ((zf_launch_menu_fn)0x404cb6fcull)
#define ZF_MENU_SET_ENABLED   ((zf_menu_set_enabled_fn)0x403ba948ull)
#define ZF_FIND_CELL          ((zf_find_cell_fn)0x40514c00ull)
#define ZF_FIND_ITEM          ((zf_find_item_fn)0x403a5a00ull)
#define ZF_CELL_CLEAR_ICON    ((zf_cell_void_fn)0x404002d4ull)
#define ZF_CELL_RESET         ((zf_cell_void_fn)0x403fb99cull)
#define ZF_CELL_SET_TEXT      ((zf_cell_set_text_fn)0x404001f0ull)
#define ZF_MENU_IS_RESTORE    ((zf_menu_is_restore_fn)0x403b6ca4ull)
#define ZF_MENU_FOCUS_ITEM    ((zf_menu_focus_item_fn)0x403b8b30ull)
#define ZF_MENU_CHECK_ITEM    ((zf_menu_check_item_fn)0x403b8ba0ull)
#define ZF_MENU_HIGHLIGHT_ROW ((zf_menu_highlight_row_fn)0x403b8a60ull)
#define ZF_CELL_SET_STR       ((zf_cell_set_str_fn)0x403fb6c8ull)
#define ZF_CELL_REBUILD_GLYPH ((zf_page_void_fn)0x403fba38ull)
#define ZF_WIDGET_COMMIT      ((zf_page_void_fn)0x403a5aa4ull)
#define ZF_PAGE_FLUSH         ((zf_page_void_fn)0x403e4370ull)
#define ZF_UI_RENDER_KICK     ((zf_ui_render_kick_fn)0x403f9d98ull)
#define ZF_UI_RENDER_CB_VA    0x403f9d34ull

/* ---------------- Static UTF-16LE strings (all glyphs verified in Zf ZH ROM font) ---------------- */

static const uint16_t k_str_title[]       = u"3D LUT";
static const uint16_t k_str_off_en[]      = u"Off";
static const uint16_t k_str_off_zh[]      = u"\u5173\u95ed"; /* 关闭 */
static const uint16_t k_str_lv_on_en[]    = u"Mode: HW MIPU (0ms)";
static const uint16_t k_str_lv_on_zh[]    = u"\u6a21\u5f0f: \u53cc\u76f4\u51fa(MIPU)"; /* 模式: 双直出(MIPU) */
static const uint16_t k_str_lv_fast_en[]  = u"Mode: 3D-LV + 3D Still";
static const uint16_t k_str_lv_fast_zh[]  = u"\u6a21\u5f0f: \u5b9e\u65f63D+\u771f3D"; /* 模式: 实时3D+真3D */
static const uint16_t k_str_lv_off_en[]   = u"Mode: Still 3D LUT";
static const uint16_t k_str_lv_off_zh[]   = u"\u6a21\u5f0f: \u4ec5\u62cd\u71673D"; /* 模式: 仅拍照3D */
static const uint16_t k_str_lv_hw3d_en[]  = u"Mode: HW-LV + 3D Still";
static const uint16_t k_str_lv_hw3d_zh[]  = u"\u6a21\u5f0f: MIPU+\u771f3D"; /* 模式: MIPU+真3D */
static const uint16_t k_str_ro_off_en[]   = u"Auto-Save CFG: ON";
static const uint16_t k_str_ro_off_zh[]   = u"\u81ea\u52a8\u4fdd\u5b58\u914d\u7f6e: \u5f00"; /* 自动保存配置: 开 */
static const uint16_t k_str_ro_on_en[]    = u"Auto-Save CFG: RO";
static const uint16_t k_str_ro_on_zh[]    = u"\u81ea\u52a8\u4fdd\u5b58\u914d\u7f6e: \u53ea\u8bfb"; /* 自动保存配置: 只读 */
static const uint16_t k_str_reload_en[]   = u"Reload SD Card";
static const uint16_t k_str_reload_zh[]   = u"\u91cd\u65b0\u626b\u63cf\u5b58\u50a8\u5361";
static const uint16_t k_str_subtitle_en[] = u"Select 3D LUT (.cube / .z8c)";
static const uint16_t k_str_subtitle_zh[] = u"\u9009\u62e9 3D LUT (.cube / .z8c)";

static const uint16_t k_str_sc_off_en[]   = u"Shortcut: Off";
static const uint16_t k_str_sc_off_zh[]   = u"\u5feb\u6377\u5207\u6362: \u5173\u95ed";
static const uint16_t k_str_sc_fn_en[]    = u"Shortcut: Fn+Dial";
static const uint16_t k_str_sc_fn_zh[]    = u"\u5feb\u6377\u5207\u6362: Fn+\u62e8\u76d8";
static const uint16_t k_str_sc_rec_en[]   = u"Shortcut: REC Btn";
static const uint16_t k_str_sc_rec_zh[]   = u"\u5feb\u6377\u5207\u6362: \u5f55\u50cf\u6309\u94ae";
static const uint16_t k_str_sc_ael_en[]   = u"Shortcut: AE-L Btn";
static const uint16_t k_str_sc_ael_zh[]   = u"\u5feb\u6377\u5207\u6362: AE-L \u6309\u94ae";

static const uint16_t *const k_base_pc_str[ZFLUT_PC_BASE_COUNT][2] = {
    { u"Base: Neutral",  u"\u57fa\u51c6: \u4e2d\u6027" }, /* 基准: 中性 (ROM-verified glyphs) */
    { u"Base: Standard", u"\u57fa\u51c6: \u6807\u51c6" }, /* 基准: 标准 */
    { u"Base: Flat",     u"\u57fa\u51c6: \u5e73\u9762" }, /* 基准: 平面 */
};

/* 100% ROM-verified Zf Simplified Chinese glyphs (avoids missing 诊/报!) */
static const uint16_t k_str_diag_idle_en[] = u"Export Diag Log";
static const uint16_t k_str_diag_idle_zh[] = u"\u5bfc\u51fa\u72b6\u6001\u65e5\u5fd7"; /* 导出状态日志 */
static const uint16_t k_str_diag_ok_en[]   = u"Diag Log: Saved";
static const uint16_t k_str_diag_ok_zh[]   = u"\u72b6\u6001\u65e5\u5fd7: \u5df2\u4fdd\u5b58"; /* 状态日志: 已保存 */
static const uint16_t k_str_diag_err_en[]  = u"Diag Log: Failed";
static const uint16_t k_str_diag_err_zh[]  = u"\u72b6\u6001\u65e5\u5fd7: \u5931\u8d25"; /* 状态日志: 失败 */

/* V8.0.0 Z52-aligned Mist & Grain strings (all glyphs ROM-verified in eg-current-zfm.bin!) */
static const uint16_t k_str_mist_title_en[] = u"Mist Filter";
static const uint16_t k_str_mist_title_zh[] = u"\u67d4\u5149\u6ee4\u955c"; /* 柔光滤镜 */
static const uint16_t k_str_mist_sub_en[]   = u"Select Mist Filter";
static const uint16_t k_str_mist_sub_zh[]   = u"\u9009\u62e9\u67d4\u5149\u6ee4\u955c"; /* 选择柔光滤镜 */
static const uint16_t k_str_grain_title_en[] = u"Film Grain";
static const uint16_t k_str_grain_title_zh[] = u"\u80f6\u7247\u9897\u7c92"; /* 胶片颗粒 */
static const uint16_t k_str_grain_sub_en[]   = u"Select Film Grain";
static const uint16_t k_str_grain_sub_zh[]   = u"\u9009\u62e9\u80f6\u7247\u9897\u7c92"; /* 选择胶片颗粒 */
static const uint16_t k_str_leak_title_en[]  = u"Light Leak";
static const uint16_t k_str_leak_title_zh[]  = u"\u968f\u673a\u6d41\u5149"; /* 随机流光 */
static const uint16_t k_str_leak_sub_en[]    = u"Select Light Leak";
static const uint16_t k_str_leak_sub_zh[]    = u"\u9009\u62e9\u968f\u673a\u6d41\u5149"; /* 选择随机流光 */
static const uint16_t k_str_tune_title[]     = u"Look Tuning";
static const uint16_t k_str_tune_sub[]       = u"Tune Look & Per-LUT Recipe";

static const uint16_t *const k_mist_opts[ZF_PHOTO_FX_MIST_COUNT][2] = {
    { u"Off",            u"\u5173\u95ed" },              /* 关闭 */
    { u"White Mist 1/4", u"\u767d\u67d4 1/4" },          /* 白柔 1/4 */
    { u"White Mist 1/2", u"\u767d\u67d4 1/2" },          /* 白柔 1/2 */
    { u"White Mist 1",   u"\u767d\u67d4 1" },            /* 白柔 1 */
    { u"Black Mist 1/4", u"\u9ed1\u67d4 1/4" },          /* 黑柔 1/4 */
    { u"Black Mist 1/2", u"\u9ed1\u67d4 1/2" },          /* 黑柔 1/2 */
    { u"Black Mist 1",   u"\u9ed1\u67d4 1" },            /* 黑柔 1 */
    { u"HDF Low",        u"HDF \u5f31" },                /* HDF 弱 */
    { u"HDF Med",        u"HDF \u4e2d" },                /* HDF 中 */
    { u"HDF High",       u"HDF \u5f3a" },                /* HDF 强 */
};

/* Z52-aligned <= 6 half-width unit short summary labels (prevents overlapping '>' arrow) */
static const uint16_t *const k_mist_short[ZF_PHOTO_FX_MIST_COUNT][2] = {
    { u"Off",   u"\u5173\u95ed" },                       /* 关闭 (4u) */
    { u"W 1/4", u"\u767d1/4" },                          /* 白1/4 (5u) */
    { u"W 1/2", u"\u767d1/2" },                          /* 白1/2 (5u) */
    { u"W 1",   u"\u767d1" },                            /* 白1 (3u) */
    { u"B 1/4", u"\u9ed11/4" },                          /* 黑1/4 (5u) */
    { u"B 1/2", u"\u9ed11/2" },                          /* 黑1/2 (5u) */
    { u"B 1",   u"\u9ed11" },                            /* 黑1 (3u) */
    { u"HDF L", u"HDF\u5f31" },                          /* HDF弱 (5u) */
    { u"HDF M", u"HDF\u4e2d" },                          /* HDF中 (5u) */
    { u"HDF H", u"HDF\u5f3a" },                          /* HDF强 (5u) */
};

static const uint16_t *const k_grain_opts[7][2] = {
    { u"Off",         u"\u5173\u95ed" },                 /* 关闭 */
    { u"Color Neg L", u"\u5f69\u8d1f \u5f31" },          /* 彩负 弱 */
    { u"Color Neg M", u"\u5f69\u8d1f \u4e2d" },          /* 彩负 中 */
    { u"Color Neg H", u"\u5f69\u8d1f \u5f3a" },          /* 彩负 强 */
    { u"B&W Neg L",   u"\u9ed1\u767d \u5f31" },          /* 黑白 弱 */
    { u"B&W Neg M",   u"\u9ed1\u767d \u4e2d" },          /* 黑白 中 */
    { u"B&W Neg H",   u"\u9ed1\u767d \u5f3a" },          /* 黑白 强 */
};

static const uint16_t *const k_grain_short[7][2] = {
    { u"Off",   u"\u5173\u95ed" },                       /* 关闭 */
    { u"CNegL", u"\u5f69\u8d1f\u5f31" },                 /* 彩负弱 */
    { u"CNegM", u"\u5f69\u8d1f\u4e2d" },                 /* 彩负中 */
    { u"CNegH", u"\u5f69\u8d1f\u5f3a" },                 /* 彩负强 */
    { u"BW L",  u"\u9ed1\u767d\u5f31" },                 /* 黑白弱 */
    { u"BW M",  u"\u9ed1\u767d\u4e2d" },                 /* 黑白中 */
    { u"BW H",  u"\u9ed1\u767d\u5f3a" },                 /* 黑白强 */
};

static const uint16_t *const k_leak_opts[ZF_PHOTO_FX_LEAK_COUNT][2] = {
    { u"Off",               u"\u5173\u95ed" },                                           /* 关闭 */
    { u"Warm Soft (Still)", u"\u8f7b\u5ea6\u6696\u5149 (\u4ec5\u62cd\u7167)" },          /* 轻度暖光 (仅拍照) */
    { u"Warm Med (Still)",  u"\u6807\u51c6\u6d41\u5149 (\u4ec5\u62cd\u7167)" },          /* 标准流光 (仅拍照) */
    { u"Warm High (Still)", u"\u91cd\u5ea6\u6d41\u5149 (\u4ec5\u62cd\u7167)" },          /* 重度流光 (仅拍照) */
    { u"Retro Mix (Still)", u"\u80f6\u7247\u5f69\u5149 (\u4ec5\u62cd\u7167)" },          /* 胶片彩光 (仅拍照) */
    { u"LV Warm Soft",      u"\u5b9e\u65f6 \u8f7b\u5ea6\u6696\u5149" },                  /* 实时 轻度暖光 */
    { u"LV Warm Med",       u"\u5b9e\u65f6 \u6807\u51c6\u6d41\u5149" },                  /* 实时 标准流光 */
    { u"LV Warm High",      u"\u5b9e\u65f6 \u91cd\u5ea6\u6d41\u5149" },                  /* 实时 重度流光 */
    { u"LV Retro Mix",      u"\u5b9e\u65f6 \u80f6\u7247\u5f69\u5149" },                  /* 实时 胶片彩光 */
};

static const uint16_t *const k_leak_short[ZF_PHOTO_FX_LEAK_COUNT][2] = {
    { u"Off",    u"\u5173\u95ed" },                       /* 关闭 (4u) */
    { u"Soft",   u"\u8f7b\u6696" },                       /* 轻暖 (4u) */
    { u"Med",    u"\u6807\u51c6" },                       /* 标准 (4u) */
    { u"High",   u"\u91cd\u5ea6" },                       /* 重度 (4u) */
    { u"Retro",  u"\u5f69\u5149" },                       /* 彩光 (4u) */
    { u"LVSoft", u"\u5b9e\u8f7b\u6696" },                 /* 实轻暖 (6u) */
    { u"LVMed",  u"\u5b9e\u6807\u51c6" },                 /* 实标准 (6u) */
    { u"LVHigh", u"\u5b9e\u91cd\u5ea6" },                 /* 实重度 (6u) */
    { u"LVRet",  u"\u5b9e\u5f69\u5149" },                 /* 实彩光 (6u) */
};

static uint32_t utf16_bytes(const uint16_t *s)
{
    uint32_t n = 0;
    while (s[n] != 0u) ++n;
    return n * 2u;
}

extern const uint32_t zf_lut_picker_header[85];
extern const uint32_t zf_mist_picker_header[85];
extern const uint32_t zf_grain_picker_header[85];
extern const uint32_t zf_leak_picker_header[85];
extern const ZfMenuEvent zf_lut_picker_evg[16];
extern const ZfMenuEvent zf_lut_picker_evg_stay[16];
extern const ZfMenuEvent zf_mist_picker_evg[16];
extern const ZfMenuEvent zf_grain_picker_evg[16];
extern const ZfMenuEvent zf_leak_picker_evg[16];
extern const ZfMenuRow zf_lut_photo_row0;
extern const ZfMenuRow zf_mist_photo_row;
extern const ZfMenuRow zf_grain_photo_row;
extern const ZfMenuRow zf_leak_photo_row;
extern const ZfMenuRow zf_tuning_photo_row;
extern const uint32_t zf_tuning_picker_header[85];
extern const ZfMenuEvent zf_tuning_picker_evg_stay[16];
extern const ZfMenuEvent zf_lut_photo_evg0[16];
extern const uint64_t zf_lut_picker_vtbl[5];
extern const uint64_t zf_mist_picker_vtbl[5];
extern const uint64_t zf_grain_picker_vtbl[5];
extern const uint64_t zf_leak_picker_vtbl[5];
extern const uint64_t zf_tuning_picker_vtbl[5];

static void __attribute__((noinline)) set_picker_row(ZfMenuRow *r, uint32_t str_id, uint32_t item_id)
{
    r->str0    = str_id;
    r->str1    = 0xffffu;
    r->str2    = 0xffffu;
    r->unk3    = 0u;
    r->flags   = 0x00101000u;
    r->icon    = 0xffffu;
    r->item_id = item_id;
    r->type    = 0x00020002u;
    r->unk8    = 0xffffffffu;
    r->unk9    = 0xffffffffu;
    r->unk10   = 2u;
}

static uint32_t current_strength_str_id(const ZfPluginState *st)
{
    uint32_t step = (st->strength_pct + 12u) / 25u;
    if (step > 4u) step = 4u;
    return ZF_STR_STR_BASE + step;
}

static uint32_t current_pc_base_str_id(const ZfPluginState *st)
{
    uint32_t b = st->pc_base_preset;
    return ZF_STR_BASE_PC_BASE + ((b < ZFLUT_PC_BASE_COUNT) ? b : 0u);
}

static uint32_t current_cont_str_id(const ZfPluginState *st)
{
    int32_t q = (int32_t)st->pc_contrast_q + 12;
    if (q < 0) q = 0; else if (q > 24) q = 24;
    return ZF_STR_CONT_BASE + (uint32_t)q;
}

static uint32_t current_sat_str_id(const ZfPluginState *st)
{
    int32_t q = (int32_t)st->pc_sat_q + 12;
    if (q < 0) q = 0; else if (q > 24) q = 24;
    return ZF_STR_SAT_BASE + (uint32_t)q;
}

static uint32_t current_bri_str_id(const ZfPluginState *st)
{
    int32_t q = (int32_t)st->pc_bright_q + 6;
    if (q < 0) q = 0; else if (q > 12) q = 12;
    return ZF_STR_BRI_BASE + (uint32_t)q;
}

static uint32_t current_gam_str_id(const ZfPluginState *st)
{
    uint32_t g = st->post_gamma_idx;
    if (g >= ZFLUT_POST_GAMMA_COUNT) g = ZFLUT_POST_GAMMA_DEFAULT;
    return ZF_STR_GAM_BASE + g;
}

static uint32_t current_shortcut_str_id(const ZfPluginState *st)
{
    return ZF_STR_SC_BASE + (st->shortcut_mode % ZFLUT_SHORTCUT_COUNT);
}

static uint32_t current_lv_str_id(const ZfPluginState *st)
{
    if (st->lv_mode == ZFLUT_MODE_HW_LV_ONLY_3DLUT_STILL) return ZF_STR_LV_HW3D;
    if (st->lv_mode == ZFLUT_MODE_HW_LV_3DLUT_STILL)      return ZF_STR_LV_FAST;
    if (st->lv_mode == ZFLUT_MODE_STILL_3DLUT_ONLY)       return ZF_STR_LV_OFF;
    return ZF_STR_LV_ON;
}

static uint32_t current_ro_str_id(const ZfPluginState *st)
{
    return st->cfg_readonly ? ZF_STR_RO_ON : ZF_STR_RO_OFF;
}

static uint32_t current_diag_str_id(const ZfPluginState *st)
{
    if (st->diag_export_state == 1u) return ZF_STR_DIAG_OK;
    if (st->diag_export_state == 2u) return ZF_STR_DIAG_ERR;
    return ZF_STR_DIAG_IDLE;
}

void zf_lut_rebuild_picker_rows(void)
{
    ZfPluginState *st = zf_lut_state();
    uint32_t n = st->slot_count;
    uint32_t row = 0u, i;

    if (n > ZFLUT_MAX_SLOTS) n = ZFLUT_MAX_SLOTS;

    set_picker_row(&st->picker_rows_v8[row], ZF_STR_OFF, ZF_ITEM_CHOICE_0);
    st->picker_evgs_v8[row++] = (uint64_t)(uintptr_t)zf_lut_picker_evg;
    for (i = 0u; i < n; ++i) {
        set_picker_row(&st->picker_rows_v8[row], ZF_STR_SLOT_BASE + i, ZF_ITEM_CHOICE_1 + i);
        st->picker_evgs_v8[row++] = (uint64_t)(uintptr_t)zf_lut_picker_evg;
    }
    /* Cycling parameter rows use distinct per-value str_ids and stay locked in the 3D LUT menu
     * on OK/RIGHT/Tap for rapid adjustment until the user manually exits via LEFT / MENU / Back! */
    set_picker_row(&st->picker_rows_v8[row], current_strength_str_id(st), ZF_ITEM_CHOICE_STR);
    st->picker_evgs_v8[row++] = (uint64_t)(uintptr_t)zf_lut_picker_evg_stay;
    set_picker_row(&st->picker_rows_v8[row], current_pc_base_str_id(st),  ZF_ITEM_CHOICE_BASE);
    st->picker_evgs_v8[row++] = (uint64_t)(uintptr_t)zf_lut_picker_evg_stay;
    set_picker_row(&st->picker_rows_v8[row], current_cont_str_id(st),     ZF_ITEM_CHOICE_CONT);
    st->picker_evgs_v8[row++] = (uint64_t)(uintptr_t)zf_lut_picker_evg_stay;
    set_picker_row(&st->picker_rows_v8[row], current_sat_str_id(st),      ZF_ITEM_CHOICE_SAT);
    st->picker_evgs_v8[row++] = (uint64_t)(uintptr_t)zf_lut_picker_evg_stay;
    set_picker_row(&st->picker_rows_v8[row], current_bri_str_id(st),      ZF_ITEM_CHOICE_BRI);
    st->picker_evgs_v8[row++] = (uint64_t)(uintptr_t)zf_lut_picker_evg_stay;
    set_picker_row(&st->picker_rows_v8[row], current_gam_str_id(st),      ZF_ITEM_CHOICE_GAM);
    st->picker_evgs_v8[row++] = (uint64_t)(uintptr_t)zf_lut_picker_evg_stay;
    set_picker_row(&st->picker_rows_v8[row], current_shortcut_str_id(st), ZF_ITEM_CHOICE_KEY);
    st->picker_evgs_v8[row++] = (uint64_t)(uintptr_t)zf_lut_picker_evg_stay;
    set_picker_row(&st->picker_rows_v8[row], current_lv_str_id(st),       ZF_ITEM_CHOICE_LV);
    st->picker_evgs_v8[row++] = (uint64_t)(uintptr_t)zf_lut_picker_evg_stay;
    set_picker_row(&st->picker_rows_v8[row], current_ro_str_id(st),       ZF_ITEM_CHOICE_RO);
    st->picker_evgs_v8[row++] = (uint64_t)(uintptr_t)zf_lut_picker_evg_stay;
    set_picker_row(&st->picker_rows_v8[row], ZF_STR_RELOAD_SD,            ZF_ITEM_CHOICE_RLD);
    st->picker_evgs_v8[row++] = (uint64_t)(uintptr_t)zf_lut_picker_evg;
    set_picker_row(&st->picker_rows_v8[row], current_diag_str_id(st),     ZF_ITEM_CHOICE_LOG);
    st->picker_evgs_v8[row++] = (uint64_t)(uintptr_t)zf_lut_picker_evg_stay;

    for (i = row; i < ZFLUT_PICKER_MAX_ROWS_V8; ++i) {
        st->picker_evgs_v8[i] = (uint64_t)(uintptr_t)zf_lut_picker_evg;
    }

    st->picker_pt.flags    = 0x0000000080001028ull;
    st->picker_pt.header   = (uint64_t)(uintptr_t)zf_lut_picker_header;
    st->picker_pt.rows     = (uint64_t)(uintptr_t)st->picker_rows_v8;
    st->picker_pt.evgs     = (uint64_t)(uintptr_t)st->picker_evgs_v8;
    st->picker_pt.rect0    = 0x02c40074004c0000ull | (uint64_t)row;
    st->picker_pt.rect1    = 0x02c40074004c01e0ull;
    st->picker_pt.rect2    = 0x00000000000001e0ull;
    st->picker_pt.unk38    = 0ull;
    st->picker_pt.meta_ptr = 0x0000000043cac3c8ull;
    st->picker_pt.meta_cnt = 3ull;
    st->picker_row_count   = row;
    __sync_synchronize();
}

void zf_lut_sync_leak_picker_rows(void)
{
    ZfPluginState *st = zf_lut_state();
    uint32_t count;
    if (st->leak_pt.rows == 0ull) return;
    count = (__atomic_load_n(&st->lv_mode, __ATOMIC_ACQUIRE) == ZFLUT_MODE_DUAL_HW)
        ? ZF_PHOTO_FX_LEAK_COUNT
        : (ZF_PHOTO_FX_LEAK_RETRO + 1u);
    st->leak_pt.rect0 = 0x02c40074004c0000ull | (uint64_t)count;
    __sync_synchronize();
}

void zf_lut_str_lookup_c(uint32_t lang_id, uint32_t str_id,
                         const uint16_t **out_ptr, uint32_t *out_len)
{
    static const uint16_t *const k_sc_str[4][2] = {
        { k_str_sc_off_en, k_str_sc_off_zh },
        { k_str_sc_fn_en,  k_str_sc_fn_zh  },
        { k_str_sc_rec_en, k_str_sc_rec_zh },
        { k_str_sc_ael_en, k_str_sc_ael_zh },
    };
    static const uint16_t *const k_base_str[16][2] = {
        { k_str_title,        k_str_title        }, /* 0x6400 TITLE */
        { (const uint16_t *)0,(const uint16_t *)0}, /* 0x6401 SUMMARY */
        { k_str_off_en,       k_str_off_zh       }, /* 0x6402 OFF */
        { (const uint16_t *)0,(const uint16_t *)0}, /* 0x6403 LV_TOGGLE */
        { k_str_reload_en,    k_str_reload_zh    }, /* 0x6404 RELOAD_SD */
        { k_str_subtitle_en,  k_str_subtitle_zh  }, /* 0x6405 SUBTITLE */
        { (const uint16_t *)0,(const uint16_t *)0}, /* 0x6406 STRENGTH */
        { (const uint16_t *)0,(const uint16_t *)0}, /* 0x6407 SHORTCUT */
        { k_str_lv_on_en,     k_str_lv_on_zh     }, /* 0x6408 LV_ON */
        { k_str_lv_off_en,    k_str_lv_off_zh    }, /* 0x6409 LV_OFF */
        { k_str_diag_idle_en, k_str_diag_idle_zh }, /* 0x640a DIAG_IDLE */
        { k_str_diag_ok_en,   k_str_diag_ok_zh   }, /* 0x640b DIAG_OK */
        { k_str_diag_err_en,  k_str_diag_err_zh  }, /* 0x640c DIAG_ERR */
        { k_str_lv_fast_en,   k_str_lv_fast_zh   }, /* 0x640d LV_FAST */
        { k_str_ro_off_en,    k_str_ro_off_zh    }, /* 0x640e RO_OFF */
        { k_str_ro_on_en,     k_str_ro_on_zh     }, /* 0x640f RO_ON */
    };
    ZfPluginState *st = zf_lut_state();
    int is_zh = (lang_id == 8u || lang_id == 9u);
    const uint16_t *ptr = is_zh ? k_str_off_zh : k_str_off_en;
    uint32_t len = 0u;

    zf_lut_ensure_defaults();

    if (str_id >= ZF_STR_SLOT_BASE && str_id < ZF_STR_SLOT_BASE + ZFLUT_MAX_SLOTS) {
        uint32_t idx = str_id - ZF_STR_SLOT_BASE;
        if (st->slots[idx].valid && st->slots[idx].utf16_bytes > 0u && st->slots[idx].utf16_bytes <= 62u) {
            ptr = st->slots[idx].utf16;
            len = st->slots[idx].utf16_bytes;
        }
    } else if ((str_id >= ZF_STR_STR_BASE && str_id <= ZF_STR_STR_BASE + 10u) || str_id == ZF_STR_STRENGTH) {
        ptr = is_zh ? st->strength_utf16_zh : st->strength_utf16_en;
    } else if (str_id >= ZF_STR_SC_BASE && str_id < ZF_STR_SC_BASE + ZFLUT_SHORTCUT_COUNT) {
        ptr = k_sc_str[(str_id - ZF_STR_SC_BASE) & 3u][is_zh];
    } else if (str_id == ZF_STR_SHORTCUT) {
        ptr = k_sc_str[st->shortcut_mode % ZFLUT_SHORTCUT_COUNT][is_zh];
    } else if (str_id == ZF_STR_SUMMARY) {
        if (st->active_slot != 0u && st->summary_utf16_bytes > 0u && st->summary_utf16_bytes <= 62u) {
            ptr = st->summary_utf16;
            len = st->summary_utf16_bytes;
        }
    } else if (str_id == ZF_STR_MIST_TITLE) {
        ptr = is_zh ? k_str_mist_title_zh : k_str_mist_title_en;
    } else if (str_id == ZF_STR_MIST_SUBTITLE) {
        ptr = is_zh ? k_str_mist_sub_zh : k_str_mist_sub_en;
    } else if (str_id == ZF_STR_MIST_SUMMARY) {
        uint32_t m = zf_photo_fx_mist_get();
        ptr = k_mist_short[(m <= ZF_PHOTO_FX_MIST_MAX) ? m : 0u][is_zh];
    } else if (str_id >= ZF_STR_MIST_OPT_BASE && str_id <= ZF_STR_MIST_OPT_BASE + ZF_PHOTO_FX_MIST_MAX) {
        ptr = k_mist_opts[str_id - ZF_STR_MIST_OPT_BASE][is_zh];
    } else if (str_id == ZF_STR_GRAIN_TITLE) {
        ptr = is_zh ? k_str_grain_title_zh : k_str_grain_title_en;
    } else if (str_id == ZF_STR_GRAIN_SUBTITLE) {
        ptr = is_zh ? k_str_grain_sub_zh : k_str_grain_sub_en;
    } else if (str_id == ZF_STR_GRAIN_SUMMARY) {
        uint32_t g = zf_photo_fx_grain_get();
        ptr = k_grain_short[(g <= 6u) ? g : 0u][is_zh];
    } else if (str_id >= ZF_STR_GRAIN_OPT_BASE && str_id <= ZF_STR_GRAIN_OPT_BASE + 6u) {
        ptr = k_grain_opts[str_id - ZF_STR_GRAIN_OPT_BASE][is_zh];
    } else if (str_id == ZF_STR_LEAK_TITLE) {
        ptr = is_zh ? k_str_leak_title_zh : k_str_leak_title_en;
    } else if (str_id == ZF_STR_LEAK_SUBTITLE) {
        ptr = is_zh ? k_str_leak_sub_zh : k_str_leak_sub_en;
    } else if (str_id == ZF_STR_LEAK_SUMMARY) {
        uint32_t lk = zf_photo_fx_leak_get();
        ptr = k_leak_short[(lk <= ZF_PHOTO_FX_LEAK_MAX) ? lk : 0u][is_zh];
    } else if (str_id >= ZF_STR_LEAK_OPT_BASE && str_id <= ZF_STR_LEAK_OPT_BASE + ZF_PHOTO_FX_LEAK_MAX) {
        ptr = k_leak_opts[str_id - ZF_STR_LEAK_OPT_BASE][is_zh];
    } else if (str_id >= ZF_STR_BASE_PC_BASE && str_id < ZF_STR_BASE_PC_BASE + ZFLUT_PC_BASE_COUNT) {
        ptr = k_base_pc_str[str_id - ZF_STR_BASE_PC_BASE][is_zh];
    } else if (str_id >= ZF_STR_CONT_BASE && str_id <= ZF_STR_CONT_BASE + 24u) {
        ptr = is_zh ? st->tone_utf16_zh[0] : st->tone_utf16_en[0];
    } else if (str_id >= ZF_STR_SAT_BASE && str_id <= ZF_STR_SAT_BASE + 24u) {
        ptr = is_zh ? st->tone_utf16_zh[1] : st->tone_utf16_en[1];
    } else if (str_id >= ZF_STR_BRI_BASE && str_id <= ZF_STR_BRI_BASE + 12u) {
        ptr = is_zh ? st->tone_utf16_zh[2] : st->tone_utf16_en[2];
    } else if (str_id >= ZF_STR_GAM_BASE && str_id < ZF_STR_GAM_BASE + ZFLUT_POST_GAMMA_COUNT) {
        ptr = is_zh ? st->tone_utf16_zh[3] : st->tone_utf16_en[3];
    } else if (str_id == ZF_STR_TUNE_TITLE) {
        ptr = k_str_tune_title;
    } else if (str_id == ZF_STR_TUNE_SUBTITLE) {
        ptr = k_str_tune_sub;
    } else if (str_id == ZF_STR_TUNE_SUMMARY) {
        if (st->tuning_sum_utf16[0] == 0u) zf_lut_tuning_format_all();
        ptr = st->tuning_sum_utf16;
    } else if ((str_id >= ZF_STR_TUNE_ROW_A && str_id < ZF_STR_TUNE_ROW_A + 10u) ||
               (str_id >= ZF_STR_TUNE_ROW_B && str_id < ZF_STR_TUNE_ROW_B + 10u)) {
        uint32_t ridx = (str_id >= ZF_STR_TUNE_ROW_B) ? (str_id - ZF_STR_TUNE_ROW_B) : (str_id - ZF_STR_TUNE_ROW_A);
        if (st->tuning_row_utf16[0][0] == 0u) zf_lut_tuning_format_all();
        ptr = st->tuning_row_utf16[ridx];
    } else {
        if (str_id == ZF_STR_LV_TOGGLE) {
            str_id = current_lv_str_id(st);
        }
        if (str_id == ZF_STR_LV_HW3D) {
            ptr = is_zh ? k_str_lv_hw3d_zh : k_str_lv_hw3d_en;
        } else if (str_id >= ZF_STR_TITLE && str_id < ZF_STR_TITLE + 16u) {
            const uint16_t *t = k_base_str[str_id - ZF_STR_TITLE][is_zh];
            if (t) ptr = t;
        }
    }

    if (len == 0u) {
        len = utf16_bytes(ptr);
    }
    if (out_ptr) *out_ptr = ptr;
    if (out_len) *out_len = len;
}

static void set_summary_cell(void *page, uint32_t item_id, uint32_t sum_str_id)
{
    uint8_t *cell = (uint8_t *)ZF_FIND_CELL(page, item_id, 0x4917u);
    if (!cell) return;
    uint8_t *sub = *(uint8_t **)(cell + 280u);
    if (sub) {
        uint64_t pair = ((uint64_t)sum_str_id << 32) | (uint64_t)sum_str_id;
        *(uint32_t *)(sub + 8u) = sum_str_id;
        *(uint64_t *)(sub + 208u) = pair;
        *(uint64_t *)(sub + 216u) = pair;
        *(uint32_t *)(sub + 224u) = 0u;
    } else {
        if (*(uint32_t *)(cell + 12u) != 2u) {
            ZF_CELL_CLEAR_ICON(cell);
            ZF_CELL_RESET(cell);
        }
        ZF_CELL_SET_TEXT(cell, 2u, sum_str_id);
    }
}

/* Enforce mutual exclusion on Picture Control & Cloud Picture Control rows in Photo Shooting Menu.
 * Verified at 0x403ba948: w2=1 disables/grays out the row; w2=0 enables it. */
static void apply_photo_menu_pc_lock(void *page)
{
    if (!page) return;
    if (zf_lut_is_pc_locked()) {
        ZF_MENU_SET_ENABLED(page, 0x29cbu, 1u); /* 设定优化校准 (incl. 尼康云创 Cloud PCs) */
        ZF_MENU_SET_ENABLED(page, 0x29edu, 1u); /* 管理优化校准 */
        ZF_MENU_SET_ENABLED(page, 0x2ca8u, 1u); /* 设定优化校准(HLG) */
    } else {
        /* NEVER call orig_set/orig_mng/orig_hlg with NULL (0x405f4b84 derefs NULL via 0x403bad80!).
         * Rules 0x30 / 0x4d / 0x51 return 1=disabled, 0=enabled and never touch arg x1. */
        ZF_MENU_SET_ENABLED(page, 0x29cbu, ZF_EVAL_AVAIL_RULE(0x30u, (void *)0) & 1u);
        ZF_MENU_SET_ENABLED(page, 0x29edu, ZF_EVAL_AVAIL_RULE(0x4du, (void *)0) & 1u);
        ZF_MENU_SET_ENABLED(page, 0x2ca8u, ZF_EVAL_AVAIL_RULE(0x51u, (void *)0) & 1u);
    }
    /* V8.6.6 Option B Mode-Aware Interlock:
     * - Mode 0 (DUAL_HW): ALL FX enabled (0u).
     * - Mode 1/2/3 (True 3D LUT): ONLY Mist/HDF <-> Film Grain mutually exclusive.
     *   3D LUT and Random Light Leak are ALWAYS free (0u); Date Stamp removed in V8.6.8. */
    {
        int sw_lock = (__atomic_load_n(&zf_lut_state()->lv_mode, __ATOMIC_ACQUIRE) != ZFLUT_MODE_DUAL_HW) ? 1 : 0;
        uint32_t m = zf_photo_fx_mist_get();
        uint32_t g = zf_photo_fx_grain_get();
        uint32_t nat = zf_photo_fx_native_grain_active();
        ZF_MENU_SET_ENABLED(page, ZF_ITEM_MIST_ROW,  (sw_lock && m == 0u && g != 0u && nat == 0u) ? 1u : 0u);
        ZF_MENU_SET_ENABLED(page, ZF_ITEM_GRAIN_ROW, (g == 0u && (nat != 0u || (sw_lock && m != 0u))) ? 1u : 0u);
        ZF_MENU_SET_ENABLED(page, ZF_ITEM_LEAK_ROW,  0u);
        ZF_MENU_SET_ENABLED(page, ZF_ITEM_AUTO_BKT_ROW, sw_lock ? 1u : (ZF_EVAL_AVAIL_RULE(0x60u, page) & 1u));
        zf_lut_sync_leak_picker_rows();
        /* V8.6.9: Bidirectional interlock Plugin Film Grain <-> Nikon Native Film Grain (all modes, zero deadlock) */
        if (g != 0u && nat == 0u) {
            ZF_MENU_SET_ENABLED(page, ZF_ITEM_NATIVE_GRAIN_ROW, 1u);
        } else {
            ZF_MENU_SET_ENABLED(page, ZF_ITEM_NATIVE_GRAIN_ROW, ZF_EVAL_AVAIL_RULE(0x5du, page) & 1u);
        }
    }
}

static uint32_t zf_lut_photo_menu_avail(void *page)
{
    ZfPluginState *st = zf_lut_state();
    zf_page_avail_fn orig_fn = st->orig_photo_avail_va
        ? (zf_page_avail_fn)(uintptr_t)st->orig_photo_avail_va
        : ZF_ORIG_PHOTO_AVAIL;
    uint32_t ret = orig_fn(page);
    apply_photo_menu_pc_lock(page);
    return ret;
}

/* Bank-2 Page Registry vtbl[3] hooks (verified at 0x405f383c & 0x403ba8d4:
 * return 0 = UNAVAILABLE / GRAYED OUT, 1 = AVAILABLE / ENABLED).
 * SET_PC_VTBL3_VA (pid=0x53, rule 0x30) controls Set Picture Control in Photo Menu / My Menu. */
static uint32_t zf_lut_set_pc_is_disabled(void *arg)
{
    ZfPluginState *st = zf_lut_state();
    zf_page_avail_fn orig_fn;
    if (zf_lut_is_pc_locked()) {
        *(volatile uint32_t *)(uintptr_t)ZF_AVAIL_REASON_VA = 0x183u;
        return 0u;
    }
    orig_fn = st->orig_set_pc_avail_va
        ? (zf_page_avail_fn)(uintptr_t)st->orig_set_pc_avail_va
        : ZF_ORIG_SET_PC_AVAIL;
    return orig_fn(arg);
}

static uint32_t zf_lut_mng_pc_is_disabled(void *arg)
{
    ZfPluginState *st = zf_lut_state();
    zf_page_avail_fn orig_fn;
    if (zf_lut_is_pc_locked()) {
        *(volatile uint32_t *)(uintptr_t)ZF_AVAIL_REASON_VA = 0x183u;
        return 0u;
    }
    orig_fn = st->orig_mng_pc_avail_va
        ? (zf_page_avail_fn)(uintptr_t)st->orig_mng_pc_avail_va
        : ZF_ORIG_MNG_PC_AVAIL;
    return orig_fn(arg);
}

static uint32_t zf_lut_hlg_pc_is_disabled(void *arg)
{
    ZfPluginState *st = zf_lut_state();
    zf_page_avail_fn orig_fn;
    if (zf_lut_is_pc_locked()) {
        *(volatile uint32_t *)(uintptr_t)ZF_AVAIL_REASON_VA = 0x183u;
        return 0u;
    }
    orig_fn = st->orig_hlg_pc_avail_va
        ? (zf_page_avail_fn)(uintptr_t)st->orig_hlg_pc_avail_va
        : ZF_ORIG_HLG_PC_AVAIL;
    return orig_fn(arg);
}

static uint32_t zf_native_grain_is_disabled(void *arg)
{
    ZfPluginState *st = zf_lut_state();
    zf_page_avail_fn orig_fn;
    if (zf_photo_fx_grain_get() != 0u && zf_photo_fx_native_grain_active() == 0u) {
        *(volatile uint32_t *)(uintptr_t)ZF_AVAIL_REASON_VA = 0x183u;
        return 0u;
    }
    orig_fn = st->orig_native_grain_avail_va
        ? (zf_page_avail_fn)(uintptr_t)st->orig_native_grain_avail_va
        : ZF_ORIG_NATIVE_GRAIN_AVAIL;
    return orig_fn(arg);
}

static uint32_t zf_auto_bkt_is_disabled(void *arg)
{
    ZfPluginState *st = zf_lut_state();
    zf_page_avail_fn orig_fn;
    if (__atomic_load_n(&st->lv_mode, __ATOMIC_ACQUIRE) != ZFLUT_MODE_DUAL_HW) {
        *(volatile uint32_t *)(uintptr_t)ZF_AVAIL_REASON_VA = 0x183u;
        return 0u;
    }
    orig_fn = st->orig_auto_bkt_avail_va
        ? (zf_page_avail_fn)(uintptr_t)st->orig_auto_bkt_avail_va
        : ZF_ORIG_AUTO_BKT_AVAIL;
    return orig_fn(arg);
}

/* V8.6.6 Option B Bank-2 Page Registry vtbl[3] interlock hooks (0=UNAVAILABLE/GRAYED, 1=AVAILABLE).
 * Mode 0 (DUAL_HW): always 1u; Mode 1/2 (True 3D LUT): ONLY Mist/HDF <-> Film Grain mutually exclusive.
 * Never re-bind Nikon's 0x405b152c (Silent Mode lock). */
static uint32_t zf_mist_picker_avail(void *arg)
{
    (void)arg;
    if (__atomic_load_n(&zf_lut_state()->lv_mode, __ATOMIC_ACQUIRE) != ZFLUT_MODE_DUAL_HW &&
        zf_photo_fx_mist_get() == 0u && zf_photo_fx_grain_get() != 0u && zf_photo_fx_native_grain_active() == 0u) {
        *(volatile uint32_t *)(uintptr_t)ZF_AVAIL_REASON_VA = 0x183u;
        return 0u;
    }
    return 1u;
}

static uint32_t zf_grain_picker_avail(void *arg)
{
    (void)arg;
    if (zf_photo_fx_grain_get() == 0u &&
        (zf_photo_fx_native_grain_active() != 0u ||
         (__atomic_load_n(&zf_lut_state()->lv_mode, __ATOMIC_ACQUIRE) != ZFLUT_MODE_DUAL_HW &&
          zf_photo_fx_mist_get() != 0u))) {
        *(volatile uint32_t *)(uintptr_t)ZF_AVAIL_REASON_VA = 0x183u;
        return 0u;
    }
    return 1u;
}

static uint32_t zf_leak_picker_avail(void *arg)
{
    (void)arg;
    zf_lut_sync_leak_picker_rows();
    return 1u;
}

/* Photo Color EVF PC: 0x0f (SDR), 0x4e (HLG)
 * Photo Color LCD PC: 0x62 (SDR), 0xa2 (HLG)
 * Photo B&W PC (0x10/0x4f/0x63/0xa3) and Video PC (0xbf/0xdc) are strictly excluded! */
static int is_photo_pc_imenu_fid(uint32_t fid)
{
    return (fid == 0x0fu || fid == 0x4eu || fid == 0x62u || fid == 0xa2u) ? 1 : 0;
}

static void launch_lut_picker_from_imenu(ZfPluginState *st, int commit_cursor)
{
    zf_lut_ensure_defaults();
    if (!__atomic_load_n(&st->scan_attempted, __ATOMIC_ACQUIRE)) {
        (void)zf_lut_scan_cards();
    } else if (st->picker_pt.rows == 0ull) {
        zf_lut_rebuild_picker_rows();
    }
    if (st->picker_pid_used == 0u) return;
    if (commit_cursor) {
        ZF_IMENU_COMMIT_CURSOR();
    }
    st->imenu_lut_launches = st->imenu_lut_launches + 1u;
    ZF_SET_MENU_TARGET(st->picker_pid_used, 0x282bu);
    ZF_LAUNCH_BANK2_MENU(0x00020008u);
}

static void zf_lcd_imenu_on_event(uint32_t ev)
{
    ZfPluginState *st = zf_lut_state();
    zf_imenu_event_fn orig_fn = st->orig_lcd_imenu_event_va
        ? (zf_imenu_event_fn)(uintptr_t)st->orig_lcd_imenu_event_va
        : ZF_ORIG_LCD_IMENU_EVENT;
    uint32_t ui_mode = *(const volatile uint32_t *)(uintptr_t)UI_MODE_VA;
    if (ev == 0x1cu && zf_lut_is_pc_locked() &&
        (ui_mode == 4u || ui_mode == 5u) &&
        *(const volatile uint32_t *)(uintptr_t)LCD_IMENU_SUBSTATE_VA == 0u &&
        *(const volatile uint32_t *)(uintptr_t)IMENU_MODE_VA == 0x53u) {
        uint32_t idx = ZF_IMENU_GET_CURSOR();
        uint32_t fid = ZF_IMENU_GET_TILE_ID(idx);
        uint32_t flg = ZF_IMENU_GET_TILE_FLAGS(idx);
        if ((flg & 0x100u) == 0u && is_photo_pc_imenu_fid(fid)) {
            launch_lut_picker_from_imenu(st, 1);
            return;
        }
    }
    orig_fn(ev);
}

static void zf_evf_imenu_on_event(uint32_t ev)
{
    ZfPluginState *st = zf_lut_state();
    zf_imenu_event_fn orig_fn = st->orig_imenu_event_va
        ? (zf_imenu_event_fn)(uintptr_t)st->orig_imenu_event_va
        : ZF_ORIG_EVF_IMENU_EVENT;
    if (ev == 0x1cu && zf_lut_is_pc_locked() &&
        *(const volatile uint32_t *)(uintptr_t)EVF_IMENU_SUBSTATE_VA == 0u &&
        *(const volatile uint32_t *)(uintptr_t)IMENU_MODE_VA == 0x00u) {
        uint32_t idx = ZF_IMENU_GET_CURSOR();
        uint32_t fid = ZF_IMENU_GET_TILE_ID(idx);
        uint32_t flg = ZF_IMENU_GET_TILE_FLAGS(idx);
        if ((flg & 0x100u) == 0u && is_photo_pc_imenu_fid(fid)) {
            launch_lut_picker_from_imenu(st, 1);
            return;
        }
    }
    orig_fn(ev);
}

static void zf_imenu_substrip_on_open(void)
{
    ZfPluginState *st = zf_lut_state();
    zf_imenu_void_fn orig_fn = st->orig_substrip_open_va
        ? (zf_imenu_void_fn)(uintptr_t)st->orig_substrip_open_va
        : ZF_ORIG_SUBSTRIP_OPEN;
    uint32_t imode = *(const volatile uint32_t *)(uintptr_t)IMENU_MODE_VA;
    uint32_t idx   = ZF_IMENU_GET_CURSOR();
    uint32_t fid   = ZF_IMENU_GET_TILE_ID(idx);
    int redirect   = (zf_lut_is_pc_locked() &&
                      (imode == 0x00u || imode == 0x53u) &&
                      is_photo_pc_imenu_fid(fid)) ? 1 : 0;
    orig_fn();
    if (redirect) {
        launch_lut_picker_from_imenu(st, 0);
    }
}

static void hook_rw_vtbl_slot(uint64_t slot_va, uint64_t hook_fn, uint64_t fallback_fn, uint64_t *out_orig)
{
    uint64_t cur = *(const uint64_t *)(uintptr_t)slot_va;
    if (cur >= 0x40160000ull && cur < 0x448d7000ull && cur != hook_fn) {
        *out_orig = cur;
    } else if (*out_orig == 0ull) {
        *out_orig = fallback_fn;
    }
    *(uint64_t *)(uintptr_t)slot_va = hook_fn;
}

static uint64_t zf_lut_photo_menu_refresh(void *page)
{
    ZfPluginState *st = zf_lut_state();
    zf_photo_refresh_fn orig_fn;
    uint64_t ret;

    zf_lut_ensure_defaults();
    zf_lut_sync_pc_exclusivity();

    orig_fn = st->orig_photo_refresh_va
        ? (zf_photo_refresh_fn)(uintptr_t)st->orig_photo_refresh_va
        : ZF_ORIG_PHOTO_REFRESH;
    ret = orig_fn(page);

    if (__atomic_load_n(&st->cfg_dirty, __ATOMIC_ACQUIRE) != 0u) {
        zf_lut_save_config_now();
    }
    if (__atomic_load_n(&st->cache_dirty, __ATOMIC_ACQUIRE) != 0u) {
        zf_lut_save_cache_now();
    }
    st->diag_export_state = 0u;
    if (!__atomic_load_n(&st->scan_attempted, __ATOMIC_ACQUIRE)) {
        (void)zf_lut_scan_cards();
    } else if (st->picker_pt.rows == 0ull) {
        zf_lut_rebuild_picker_rows();
    }
    zf_lut_refresh_summary();

    if (zf_photo_fx_grain_get() != 0u && zf_photo_fx_native_grain_active() != 0u) {
        zf_photo_fx_grain_set(0u);
    }
    if (__atomic_load_n(&st->lv_mode, __ATOMIC_ACQUIRE) != ZFLUT_MODE_DUAL_HW &&
        ZF_PHOTO_FX_LEAK_IS_LV(zf_photo_fx_state()->leak_mode)) {
        zf_photo_fx_leak_set(ZF_PHOTO_FX_LEAK_BASE_TIER(zf_photo_fx_state()->leak_mode));
    }

    set_summary_cell(page, ZF_ITEM_3DLUT_ROW, ZF_STR_SUMMARY);
    zf_lut_tuning_format_all();
    set_summary_cell(page, ZF_ITEM_TUNE_ROW,  ZF_STR_TUNE_SUMMARY);
    set_summary_cell(page, ZF_ITEM_MIST_ROW,  ZF_STR_MIST_SUMMARY);
    set_summary_cell(page, ZF_ITEM_GRAIN_ROW, ZF_STR_GRAIN_SUMMARY);
    set_summary_cell(page, ZF_ITEM_LEAK_ROW,  ZF_STR_LEAK_SUMMARY);
    apply_photo_menu_pc_lock(page);
    return ret;
}

static void zf_lut_picker_on_open(void *page)
{
    ZfPluginState *st = zf_lut_state();
    uint32_t active_item;

    zf_lut_ensure_defaults();
    if (__atomic_load_n(&st->cfg_dirty, __ATOMIC_ACQUIRE) != 0u) {
        zf_lut_save_config_now();
    }
    if (__atomic_load_n(&st->cache_dirty, __ATOMIC_ACQUIRE) != 0u) {
        zf_lut_save_cache_now();
    }
    st->diag_export_state = 0u;
    if (!__atomic_load_n(&st->scan_attempted, __ATOMIC_ACQUIRE)) {
        (void)zf_lut_scan_cards();
    } else {
        /* Always sync dynamic per-value str_ids (in case Fn+SubDial changed strength outside menu!) */
        zf_lut_rebuild_picker_rows();
    }

    active_item = (st->active_slot > 0u && st->active_slot <= st->slot_count)
                      ? (ZF_ITEM_CHOICE_0 + st->active_slot)
                      : ZF_ITEM_CHOICE_0;
    if (ZF_MENU_IS_RESTORE() != 1) {
        ZF_MENU_FOCUS_ITEM(page, active_item);
    }
    ZF_MENU_CHECK_ITEM(page, active_item, 1u);
}

/* Update the row's exact text widget (matching old_str_id at +8) using Nikon's native
 * ZF_CELL_SET_STR + ZF_CELL_REBUILD_GLYPH, restore bright focus, and kick immediate GFX render! */
static void try_update_str_widget(uint8_t *w, uint32_t old_str_id, uint32_t new_str_id)
{
    if (!w) return;
    if (*(uint32_t *)(w + 8u) == old_str_id) {
        ZF_CELL_SET_STR(w, new_str_id);
        ZF_CELL_REBUILD_GLYPH(w);
        *(uint8_t *)(w + 60u) = 1u;
        if (*(uint8_t **)(w + 64u)) {
            (*(uint8_t **)(w + 64u))[60] = 1u;
        }
    }
}

static void refresh_menu_row_live(void *page, ZfMenuRow *rows, uint32_t max_rows,
                                  uint32_t row_idx, uint32_t item_id,
                                  uint32_t old_str_id, uint32_t new_str_id)
{
    static const uint32_t k_tags[4] = { 0x4918u, 0x4917u, 0x4919u, 0x491bu };
    uint8_t *row_w;
    uint32_t t;

    if (row_idx < max_rows) {
        rows[row_idx].str0 = new_str_id;
    }

    row_w = (uint8_t *)ZF_FIND_ITEM(item_id, (uint8_t *)page + 0x18u);
    try_update_str_widget(row_w, old_str_id, new_str_id);
    for (t = 0u; t < 4u; ++t) {
        uint8_t *cell = (uint8_t *)ZF_FIND_CELL(page, item_id, k_tags[t]);
        try_update_str_widget(cell, old_str_id, new_str_id);
    }

    ZF_MENU_HIGHLIGHT_ROW(page, row_idx, 1u);
    ZF_WIDGET_COMMIT((uint8_t *)page + 0x18u);
    ZF_PAGE_FLUSH(page);
    ZF_UI_RENDER_KICK((void *)(uintptr_t)ZF_UI_RENDER_CB_VA, 3u, 7u);
}

static void refresh_picker_row_live(void *page, uint32_t row_idx, uint32_t item_id,
                                    uint32_t old_str_id, uint32_t new_str_id)
{
    ZfPluginState *st = zf_lut_state();
    refresh_menu_row_live(page, st->picker_rows_v8, st->picker_row_count,
                          row_idx, item_id, old_str_id, new_str_id);
}

static uint32_t tuning_row_str_id(const ZfPluginState *st, uint32_t r)
{
    return (st->tuning_row_alt[r] ? ZF_STR_TUNE_ROW_B : ZF_STR_TUNE_ROW_A) + r;
}

static void zf_tuning_picker_on_open(void *page)
{
    ZfPluginState *st = zf_lut_state();
    uint32_t i;
    zf_lut_ensure_defaults();
    zf_lut_tuning_format_all();
    for (i = 0u; i < 10u; ++i) {
        st->tuning_rows[i].str0 = tuning_row_str_id(st, i);
    }
    if (ZF_MENU_IS_RESTORE() != 1) {
        ZF_MENU_FOCUS_ITEM(page, ZF_ITEM_TUNE_OPT0);
    }
}

static void zf_tuning_picker_on_select(void *ctx)
{
    static const uint32_t k_tags[4] = { 0x4918u, 0x4917u, 0x4919u, 0x491bu };
    ZfPluginState *st = zf_lut_state();
    const uint8_t *page, *pt, *rows;
    uint32_t total_rows, scroll, cursor, row_idx, item_id;

    zf_lut_ensure_defaults();
    if (!ctx) return;
    page = *(const uint8_t *const *)ctx;
    if (!page) return;
    pt     = *(const uint8_t *const *)(page + 80u);
    scroll = *(const uint16_t *)(page + 88u);
    cursor = *(const uint16_t *)(page + 50u);
    if (!pt) return;
    rows = *(const uint8_t *const *)(pt + 16u);
    total_rows = *(const uint16_t *)(pt + 32u);
    row_idx = scroll + cursor;
    if (!rows || row_idx >= total_rows || total_rows > 10u) return;
    item_id = *(const uint32_t *)(rows + row_idx * 44u + 24u);

    if (row_idx < 9u) {
        uint32_t old_id = tuning_row_str_id(st, row_idx);
        zf_lut_tuning_cycle_row(row_idx);
        st->tuning_row_alt[row_idx] ^= 1u;
        refresh_menu_row_live((void *)(uintptr_t)page, st->tuning_rows, 10u,
                              row_idx, item_id, old_id, tuning_row_str_id(st, row_idx));
    } else if (row_idx == 9u) {
        uint32_t r, t;
        uint32_t old_ids[8];
        for (r = 0u; r < 8u; ++r) old_ids[r] = tuning_row_str_id(st, r);
        zf_lut_tuning_reset_all();
        for (r = 0u; r < 8u; ++r) {
            uint32_t rid_item = ZF_ITEM_TUNE_OPT0 + r;
            uint32_t new_id;
            uint8_t *row_w;
            st->tuning_row_alt[r] ^= 1u;
            new_id = tuning_row_str_id(st, r);
            st->tuning_rows[r].str0 = new_id;
            row_w = (uint8_t *)ZF_FIND_ITEM(rid_item, (uint8_t *)(uintptr_t)page + 0x18u);
            try_update_str_widget(row_w, old_ids[r], new_id);
            for (t = 0u; t < 4u; ++t) {
                uint8_t *cell = (uint8_t *)ZF_FIND_CELL((void *)(uintptr_t)page, rid_item, k_tags[t]);
                try_update_str_widget(cell, old_ids[r], new_id);
            }
        }
        ZF_MENU_HIGHLIGHT_ROW((void *)(uintptr_t)page, row_idx, 1u);
        ZF_WIDGET_COMMIT((uint8_t *)(uintptr_t)page + 0x18u);
        ZF_PAGE_FLUSH((void *)(uintptr_t)page);
        ZF_UI_RENDER_KICK((void *)(uintptr_t)ZF_UI_RENDER_CB_VA, 3u, 7u);
    }
}

static void zf_lut_picker_on_select(void *ctx)
{
    ZfPluginState *st = zf_lut_state();
    const uint8_t *page, *pt, *rows;
    uint32_t total_rows, scroll, cursor, row_idx, item_id;

    zf_lut_ensure_defaults();
    if (!ctx) return;
    page = *(const uint8_t *const *)ctx;
    if (!page) return;
    pt     = *(const uint8_t *const *)(page + 80u);
    scroll = *(const uint16_t *)(page + 88u);
    cursor = *(const uint16_t *)(page + 50u);
    if (!pt) return;
    rows = *(const uint8_t *const *)(pt + 16u);
    total_rows = *(const uint16_t *)(pt + 32u);
    if (!rows || total_rows > ZFLUT_PICKER_MAX_ROWS_V8) return;
    row_idx = scroll + cursor;
    if (row_idx >= total_rows) return;
    item_id = *(const uint32_t *)(rows + row_idx * 44u + 24u);

    if (item_id == ZF_ITEM_CHOICE_0) {
        (void)zf_lut_select_slot(0u);
        zf_lut_save_config_now();
    } else if (item_id >= ZF_ITEM_CHOICE_1 && item_id <= ZF_ITEM_CHOICE_32) {
        uint32_t slot = item_id - ZF_ITEM_CHOICE_0;
        if (slot <= st->slot_count && st->slots[slot - 1u].valid) {
            (void)zf_lut_select_slot(slot);
            zf_lut_save_config_now();
        }
    } else if (item_id == ZF_ITEM_CHOICE_STR) {
        uint32_t old_id = current_strength_str_id(st);
        zf_lut_cycle_strength_menu();
        zf_lut_mark_cfg_dirty();
        refresh_picker_row_live((void *)(uintptr_t)page, row_idx, item_id, old_id, current_strength_str_id(st));
    } else if (item_id == ZF_ITEM_CHOICE_BASE) {
        uint32_t old_id = current_pc_base_str_id(st);
        zf_lut_cycle_pc_base();
        zf_lut_mark_cfg_dirty();
        refresh_picker_row_live((void *)(uintptr_t)page, row_idx, item_id, old_id, current_pc_base_str_id(st));
    } else if (item_id == ZF_ITEM_CHOICE_CONT) {
        uint32_t old_id = current_cont_str_id(st);
        zf_lut_cycle_pc_contrast();
        zf_lut_mark_cfg_dirty();
        refresh_picker_row_live((void *)(uintptr_t)page, row_idx, item_id, old_id, current_cont_str_id(st));
    } else if (item_id == ZF_ITEM_CHOICE_SAT) {
        uint32_t old_id = current_sat_str_id(st);
        zf_lut_cycle_pc_sat();
        zf_lut_mark_cfg_dirty();
        refresh_picker_row_live((void *)(uintptr_t)page, row_idx, item_id, old_id, current_sat_str_id(st));
    } else if (item_id == ZF_ITEM_CHOICE_BRI) {
        uint32_t old_id = current_bri_str_id(st);
        zf_lut_cycle_pc_bright();
        zf_lut_mark_cfg_dirty();
        refresh_picker_row_live((void *)(uintptr_t)page, row_idx, item_id, old_id, current_bri_str_id(st));
    } else if (item_id == ZF_ITEM_CHOICE_GAM) {
        uint32_t old_id = current_gam_str_id(st);
        zf_lut_cycle_post_gamma();
        zf_lut_mark_cfg_dirty();
        refresh_picker_row_live((void *)(uintptr_t)page, row_idx, item_id, old_id, current_gam_str_id(st));
    } else if (item_id == ZF_ITEM_CHOICE_KEY) {
        uint32_t old_id = current_shortcut_str_id(st);
        zf_lut_cycle_shortcut_mode();
        zf_lut_mark_cfg_dirty();
        refresh_picker_row_live((void *)(uintptr_t)page, row_idx, item_id, old_id, current_shortcut_str_id(st));
    } else if (item_id == ZF_ITEM_CHOICE_LV) {
        uint32_t old_id = current_lv_str_id(st);
        zf_lut_toggle_lv_mode();
        zf_lut_mark_cfg_dirty();
        refresh_picker_row_live((void *)(uintptr_t)page, row_idx, item_id, old_id, current_lv_str_id(st));
    } else if (item_id == ZF_ITEM_CHOICE_RO) {
        uint32_t old_id = current_ro_str_id(st);
        zf_lut_toggle_cfg_readonly();
        refresh_picker_row_live((void *)(uintptr_t)page, row_idx, item_id, old_id, current_ro_str_id(st));
    } else if (item_id == ZF_ITEM_CHOICE_RLD) {
        uint32_t was_active = st->active_slot;
        (void)zf_lut_scan_cards();
        if (was_active != 0u && st->active_slot == 0u) {
            zf_lut_save_config_now();
        }
        zf_lut_sync_pc_exclusivity();
    } else if (item_id == ZF_ITEM_CHOICE_LOG) {
        uint32_t old_id = current_diag_str_id(st);
        (void)zf_lut_export_diag_log();
        refresh_picker_row_live((void *)(uintptr_t)page, row_idx, item_id, old_id, current_diag_str_id(st));
    }
}

static void zf_mist_picker_on_open(void *page)
{
    uint32_t m = zf_photo_fx_mist_get();
    uint32_t active_item = ZF_ITEM_MIST_OPT0 + ((m <= ZF_PHOTO_FX_MIST_MAX) ? m : 0u);
    if (ZF_MENU_IS_RESTORE() != 1) ZF_MENU_FOCUS_ITEM(page, active_item);
    ZF_MENU_CHECK_ITEM(page, active_item, 1u);
}

static void zf_grain_picker_on_open(void *page)
{
    uint32_t g = zf_photo_fx_grain_get();
    uint32_t active_item = ZF_ITEM_GRAIN_OPT0 + ((g <= 6u) ? g : 0u);
    if (ZF_MENU_IS_RESTORE() != 1) ZF_MENU_FOCUS_ITEM(page, active_item);
    ZF_MENU_CHECK_ITEM(page, active_item, 1u);
}

static void zf_leak_picker_on_open(void *page)
{
    uint32_t lv_mode = __atomic_load_n(&zf_lut_state()->lv_mode, __ATOMIC_ACQUIRE);
    uint32_t max_lk = (lv_mode == ZFLUT_MODE_DUAL_HW)
        ? ZF_PHOTO_FX_LEAK_MAX
        : ZF_PHOTO_FX_LEAK_RETRO;
    uint32_t raw_lk = zf_photo_fx_state()->leak_mode;
    uint32_t lk;
    uint32_t active_item;
    zf_lut_sync_leak_picker_rows();
    if (raw_lk > max_lk) {
        zf_photo_fx_leak_set(ZF_PHOTO_FX_LEAK_BASE_TIER(raw_lk));
    }
    lk = zf_photo_fx_leak_get();
    active_item = ZF_ITEM_LEAK_OPT0 + ((lk <= max_lk) ? lk : 0u);
    if (ZF_MENU_IS_RESTORE() != 1) ZF_MENU_FOCUS_ITEM(page, active_item);
    ZF_MENU_CHECK_ITEM(page, active_item, 1u);
}

static void zf_mist_picker_on_select(void *ctx)
{
    const uint8_t *page, *pt, *rows;
    uint32_t total_rows, scroll, cursor, row_idx, item_id;
    if (!ctx) return;
    page = *(const uint8_t *const *)ctx;
    if (!page) return;
    pt = *(const uint8_t *const *)(page + 80u);
    scroll = *(const uint16_t *)(page + 88u);
    cursor = *(const uint16_t *)(page + 50u);
    if (!pt) return;
    rows = *(const uint8_t *const *)(pt + 16u);
    total_rows = *(const uint16_t *)(pt + 32u);
    row_idx = scroll + cursor;
    if (!rows || row_idx >= total_rows || total_rows > ZF_PHOTO_FX_MIST_COUNT) return;
    item_id = *(const uint32_t *)(rows + row_idx * 44u + 24u);
    if (item_id >= ZF_ITEM_MIST_OPT0 && item_id <= ZF_ITEM_MIST_OPT0 + ZF_PHOTO_FX_MIST_MAX) {
        zf_photo_fx_mist_set(item_id - ZF_ITEM_MIST_OPT0);
        zf_lut_mark_rcp_dirty();
        zf_lut_save_config_now();
    }
}

static void zf_grain_picker_on_select(void *ctx)
{
    const uint8_t *page, *pt, *rows;
    uint32_t total_rows, scroll, cursor, row_idx, item_id;
    if (!ctx) return;
    page = *(const uint8_t *const *)ctx;
    if (!page) return;
    pt = *(const uint8_t *const *)(page + 80u);
    scroll = *(const uint16_t *)(page + 88u);
    cursor = *(const uint16_t *)(page + 50u);
    if (!pt) return;
    rows = *(const uint8_t *const *)(pt + 16u);
    total_rows = *(const uint16_t *)(pt + 32u);
    row_idx = scroll + cursor;
    if (!rows || row_idx >= total_rows || total_rows > 7u) return;
    item_id = *(const uint32_t *)(rows + row_idx * 44u + 24u);
    if (item_id >= ZF_ITEM_GRAIN_OPT0 && item_id <= ZF_ITEM_GRAIN_OPT0 + 6u) {
        zf_photo_fx_grain_set(item_id - ZF_ITEM_GRAIN_OPT0);
        zf_lut_mark_rcp_dirty();
        zf_lut_save_config_now();
    }
}

static void zf_leak_picker_on_select(void *ctx)
{
    const uint8_t *page, *pt, *rows;
    uint32_t total_rows, scroll, cursor, row_idx, item_id, max_rows;
    if (!ctx) return;
    page = *(const uint8_t *const *)ctx;
    if (!page) return;
    pt = *(const uint8_t *const *)(page + 80u);
    scroll = *(const uint16_t *)(page + 88u);
    cursor = *(const uint16_t *)(page + 50u);
    if (!pt) return;
    rows = *(const uint8_t *const *)(pt + 16u);
    total_rows = *(const uint16_t *)(pt + 32u);
    max_rows = (__atomic_load_n(&zf_lut_state()->lv_mode, __ATOMIC_ACQUIRE) == ZFLUT_MODE_DUAL_HW)
        ? ZF_PHOTO_FX_LEAK_COUNT
        : (ZF_PHOTO_FX_LEAK_RETRO + 1u);
    row_idx = scroll + cursor;
    if (!rows || row_idx >= total_rows || total_rows > max_rows) return;
    item_id = *(const uint32_t *)(rows + row_idx * 44u + 24u);
    if (item_id >= ZF_ITEM_LEAK_OPT0 && item_id < ZF_ITEM_LEAK_OPT0 + max_rows) {
        zf_photo_fx_leak_set(item_id - ZF_ITEM_LEAK_OPT0);
        zf_lut_mark_rcp_dirty();
        zf_lut_save_config_now();
    }
}

static void build_simple_picker(ZfMenuPt *pt, ZfMenuRow *rows, uint64_t *evgs,
                                const uint32_t *header, const ZfMenuEvent *evg,
                                uint32_t str_base, uint32_t item_base, uint32_t count)
{
    uint32_t i;
    for (i = 0u; i < count; ++i) {
        set_picker_row(&rows[i], str_base + i, item_base + i);
        evgs[i] = (uint64_t)(uintptr_t)evg;
    }
    pt->flags    = 0x0000000080001028ull;
    pt->header   = (uint64_t)(uintptr_t)header;
    pt->rows     = (uint64_t)(uintptr_t)rows;
    pt->evgs     = (uint64_t)(uintptr_t)evgs;
    pt->rect0    = 0x02c40074004c0000ull | (uint64_t)count;
    pt->rect1    = 0x02c40074004c01e0ull;
    pt->rect2    = 0x00000000000001e0ull;
    pt->unk38    = 0ull;
    pt->meta_ptr = 0x0000000043cac3c8ull;
    pt->meta_cnt = 3ull;
}

static void register_picker_slot(uint64_t reg_va, uint32_t pid, const uint64_t *vtbl, ZfMenuPt *pt)
{
    uint64_t *reg = (uint64_t *)(uintptr_t)reg_va;
    reg[0]  = ((uint64_t)pid << 16) | 2ull;
    reg[1]  = STOCK_PAGE_PARENT_VA;
    reg[2]  = 0ull; reg[3] = 0ull; reg[4] = 0ull;
    reg[5]  = (uint64_t)(uintptr_t)vtbl;
    reg[6]  = 0ull; reg[7] = 0ull; reg[8] = 0ull; reg[9] = 0ull;
    reg[10] = (uint64_t)(uintptr_t)pt;
    reg[11] = 0ull;
}

/* Dynamically splice Photo Shooting Menu (+4 rows: 3D LUT / Mist Filter / Film Grain / Light Leak)
 * and register Pickers into unused Page Registry slots (0x061c..0x061f on Stock;
 * 0x069e..0x06a1 on zf-mods so zf-mods 0x0620 Date Stamp and other slots stay 100% untouched!). */
void zf_lut_attach_native_menu(void)
{
    ZfPluginState *st = zf_lut_state();
    uint8_t *pt = (uint8_t *)(uintptr_t)PHOTO_PT_FIELD_VA;
    uint64_t cur_rows_va = *(const uint64_t *)(pt + 0u);
    uint64_t cur_evgs_va = *(const uint64_t *)(pt + 8u);
    uint32_t cur_count   = *(const uint16_t *)(pt + 16u);
    uint64_t cur_vtbl4   = *(const uint64_t *)(uintptr_t)PHOTO_VTBL4_VA;
    uint64_t stock_slots_or = *(const uint64_t *)(uintptr_t)PICKER_REG_STOCK_VA |
                              *(const uint64_t *)(uintptr_t)MIST_REG_STOCK_VA |
                              *(const uint64_t *)(uintptr_t)GRAIN_REG_STOCK_VA |
                              *(const uint64_t *)(uintptr_t)LEAK_REG_STOCK_VA;
    uint32_t chosen_pid, mist_pid, grain_pid, leak_pid, tuning_pid;
    uint64_t chosen_reg_va, mist_reg_va, grain_reg_va, leak_reg_va, tuning_reg_va;
    const uint8_t *src_rows;
    const uint64_t *src_evgs;
    uint8_t *dst_rows;
    uint32_t i;

    if (cur_rows_va < 0x40000000ull || cur_evgs_va < 0x40000000ull ||
        cur_count < 40u || cur_count + 5u > ZFLUT_MAX_PHOTO_ROWS ||
        cur_rows_va == (uint64_t)(uintptr_t)st->spliced_photo_rows_v64) {
        cur_rows_va = STOCK_PHOTO_ROWS_VA;
        cur_evgs_va = STOCK_PHOTO_EVGS_VA;
        cur_count   = STOCK_PHOTO_COUNT;
    }

    if (cur_vtbl4 >= 0x40160000ull && cur_vtbl4 < 0x448d7000ull &&
        cur_vtbl4 != (uint64_t)(uintptr_t)&zf_lut_photo_menu_refresh) {
        st->orig_photo_refresh_va = cur_vtbl4;
    } else {
        st->orig_photo_refresh_va = (uint64_t)(uintptr_t)ZF_ORIG_PHOTO_REFRESH;
    }

    if (stock_slots_or == 0ull) {
        chosen_pid    = ZF_LUT_PICKER_PID_STOCK;
        chosen_reg_va = PICKER_REG_STOCK_VA;
        mist_pid      = ZF_MIST_PICKER_PID_STOCK;
        mist_reg_va   = MIST_REG_STOCK_VA;
        grain_pid     = ZF_GRAIN_PICKER_PID_STOCK;
        grain_reg_va  = GRAIN_REG_STOCK_VA;
        leak_pid      = ZF_LEAK_PICKER_PID_STOCK;
        leak_reg_va   = LEAK_REG_STOCK_VA;
    } else {
        chosen_pid    = ZF_LUT_PICKER_PID_ZFMODS;
        chosen_reg_va = PICKER_REG_ZFMODS_VA;
        mist_pid      = ZF_MIST_PICKER_PID_ZFMODS;
        mist_reg_va   = MIST_REG_ZFMODS_VA;
        grain_pid     = ZF_GRAIN_PICKER_PID_ZFMODS;
        grain_reg_va  = GRAIN_REG_ZFMODS_VA;
        leak_pid      = ZF_LEAK_PICKER_PID_ZFMODS;
        leak_reg_va   = LEAK_REG_ZFMODS_VA;
    }
    tuning_pid    = ZF_TUNING_PICKER_PID_ZFMODS;
    tuning_reg_va = TUNING_REG_ZFMODS_VA;

    st->orig_photo_row_count = cur_count;
    st->picker_pid_used      = chosen_pid;
    st->mist_pid_used        = mist_pid;
    st->grain_pid_used       = grain_pid;
    st->leak_pid_used        = leak_pid;
    st->tuning_pid_used      = tuning_pid;
    st->date_pid_used        = 0u;
    st->edition_is_zfmods    = (cur_count != STOCK_PHOTO_COUNT ||
                                st->orig_photo_refresh_va != (uint64_t)(uintptr_t)ZF_ORIG_PHOTO_REFRESH ||
                                chosen_pid != ZF_LUT_PICKER_PID_STOCK) ? 1u : 0u;

    for (i = 0u; i < 16u; ++i) {
        st->photo_evg0_dyn[i] = zf_lut_photo_evg0[i];
        st->photo_evg1_dyn[i] = zf_lut_photo_evg0[i];
        st->photo_evg2_dyn[i] = zf_lut_photo_evg0[i];
        st->photo_evg3_dyn[i] = zf_lut_photo_evg0[i];
        st->photo_evg4_dyn[i] = zf_lut_photo_evg0[i];
        if (st->photo_evg0_dyn[i].arg == ZF_LUT_PICKER_PID) st->photo_evg0_dyn[i].arg = chosen_pid;
        if (st->photo_evg1_dyn[i].arg == ZF_LUT_PICKER_PID) st->photo_evg1_dyn[i].arg = mist_pid;
        if (st->photo_evg2_dyn[i].arg == ZF_LUT_PICKER_PID) st->photo_evg2_dyn[i].arg = grain_pid;
        if (st->photo_evg3_dyn[i].arg == ZF_LUT_PICKER_PID) st->photo_evg3_dyn[i].arg = leak_pid;
        if (st->photo_evg4_dyn[i].arg == ZF_LUT_PICKER_PID) st->photo_evg4_dyn[i].arg = tuning_pid;
    }

    src_rows = (const uint8_t *)(uintptr_t)cur_rows_va;
    src_evgs = (const uint64_t *)(uintptr_t)cur_evgs_va;
    dst_rows = (uint8_t *)&st->spliced_photo_rows_v64[5];

    st->spliced_photo_rows_v64[0] = zf_lut_photo_row0;
    st->spliced_photo_rows_v64[1] = zf_tuning_photo_row;
    st->spliced_photo_rows_v64[2] = zf_mist_photo_row;
    st->spliced_photo_rows_v64[3] = zf_grain_photo_row;
    st->spliced_photo_rows_v64[4] = zf_leak_photo_row;
    for (i = 0u; i < cur_count * 44u; ++i) {
        dst_rows[i] = src_rows[i];
    }

    st->spliced_photo_evgs_v64[0] = (uint64_t)(uintptr_t)st->photo_evg0_dyn;
    st->spliced_photo_evgs_v64[1] = (uint64_t)(uintptr_t)st->photo_evg4_dyn;
    st->spliced_photo_evgs_v64[2] = (uint64_t)(uintptr_t)st->photo_evg1_dyn;
    st->spliced_photo_evgs_v64[3] = (uint64_t)(uintptr_t)st->photo_evg2_dyn;
    st->spliced_photo_evgs_v64[4] = (uint64_t)(uintptr_t)st->photo_evg3_dyn;
    for (i = 0u; i < cur_count; ++i) {
        st->spliced_photo_evgs_v64[5u + i] = src_evgs[i];
    }

    zf_lut_rebuild_picker_rows();
    build_simple_picker(&st->tuning_pt, st->tuning_rows, st->tuning_evgs,
                        zf_tuning_picker_header, zf_tuning_picker_evg_stay,
                        ZF_STR_TUNE_ROW_A, ZF_ITEM_TUNE_OPT0, 10u);
    build_simple_picker(&st->mist_pt, st->mist_rows, st->mist_evgs,
                        zf_mist_picker_header, zf_mist_picker_evg,
                        ZF_STR_MIST_OPT_BASE, ZF_ITEM_MIST_OPT0, ZF_PHOTO_FX_MIST_COUNT);
    build_simple_picker(&st->grain_pt, st->grain_rows, st->grain_evgs,
                        zf_grain_picker_header, zf_grain_picker_evg,
                        ZF_STR_GRAIN_OPT_BASE, ZF_ITEM_GRAIN_OPT0, 7u);
    build_simple_picker(&st->leak_pt, st->leak_rows, st->leak_evgs,
                        zf_leak_picker_header, zf_leak_picker_evg,
                        ZF_STR_LEAK_OPT_BASE, ZF_ITEM_LEAK_OPT0, ZF_PHOTO_FX_LEAK_COUNT);
    zf_lut_sync_leak_picker_rows();

    *(uint64_t *)(pt + 0u) = (uint64_t)(uintptr_t)st->spliced_photo_rows_v64;
    *(uint64_t *)(pt + 8u) = (uint64_t)(uintptr_t)st->spliced_photo_evgs_v64;
    *(uint16_t *)(pt + 16u) = (uint16_t)(cur_count + 5u);

    hook_rw_vtbl_slot(PHOTO_VTBL3_VA,
                      (uint64_t)(uintptr_t)&zf_lut_photo_menu_avail,
                      (uint64_t)(uintptr_t)ZF_ORIG_PHOTO_AVAIL,
                      &st->orig_photo_avail_va);
    *(uint64_t *)(uintptr_t)PHOTO_VTBL4_VA = (uint64_t)(uintptr_t)&zf_lut_photo_menu_refresh;
    hook_rw_vtbl_slot(SET_PC_VTBL3_VA,
                      (uint64_t)(uintptr_t)&zf_lut_set_pc_is_disabled,
                      (uint64_t)(uintptr_t)ZF_ORIG_SET_PC_AVAIL,
                      &st->orig_set_pc_avail_va);
    hook_rw_vtbl_slot(MNG_PC_VTBL3_VA,
                      (uint64_t)(uintptr_t)&zf_lut_mng_pc_is_disabled,
                      (uint64_t)(uintptr_t)ZF_ORIG_MNG_PC_AVAIL,
                      &st->orig_mng_pc_avail_va);
    hook_rw_vtbl_slot(HLG_PC_VTBL3_VA,
                      (uint64_t)(uintptr_t)&zf_lut_hlg_pc_is_disabled,
                      (uint64_t)(uintptr_t)ZF_ORIG_HLG_PC_AVAIL,
                      &st->orig_hlg_pc_avail_va);
    hook_rw_vtbl_slot(NATIVE_GRAIN_VTBL3_VA,
                      (uint64_t)(uintptr_t)&zf_native_grain_is_disabled,
                      (uint64_t)(uintptr_t)ZF_ORIG_NATIVE_GRAIN_AVAIL,
                      &st->orig_native_grain_avail_va);
    hook_rw_vtbl_slot(AUTO_BKT_VTBL3_VA,
                      (uint64_t)(uintptr_t)&zf_auto_bkt_is_disabled,
                      (uint64_t)(uintptr_t)ZF_ORIG_AUTO_BKT_AVAIL,
                      &st->orig_auto_bkt_avail_va);
    hook_rw_vtbl_slot(LCD_IMENU_EVENT_VA,
                      (uint64_t)(uintptr_t)&zf_lcd_imenu_on_event,
                      (uint64_t)(uintptr_t)ZF_ORIG_LCD_IMENU_EVENT,
                      &st->orig_lcd_imenu_event_va);
    hook_rw_vtbl_slot(EVF_IMENU_EVENT_VA,
                      (uint64_t)(uintptr_t)&zf_evf_imenu_on_event,
                      (uint64_t)(uintptr_t)ZF_ORIG_EVF_IMENU_EVENT,
                      &st->orig_imenu_event_va);
    hook_rw_vtbl_slot(IMENU_SUBSTRIP_OPEN_VA,
                      (uint64_t)(uintptr_t)&zf_imenu_substrip_on_open,
                      (uint64_t)(uintptr_t)ZF_ORIG_SUBSTRIP_OPEN,
                      &st->orig_substrip_open_va);

    register_picker_slot(chosen_reg_va, chosen_pid, zf_lut_picker_vtbl, &st->picker_pt);
    register_picker_slot(mist_reg_va,   mist_pid,   zf_mist_picker_vtbl, &st->mist_pt);
    register_picker_slot(grain_reg_va,  grain_pid,  zf_grain_picker_vtbl, &st->grain_pt);
    register_picker_slot(leak_reg_va,   leak_pid,   zf_leak_picker_vtbl, &st->leak_pt);
    register_picker_slot(tuning_reg_va, tuning_pid, zf_tuning_picker_vtbl, &st->tuning_pt);
    __sync_synchronize();
}

/* ---------------- Relocated Read-Only Menu Templates (.data.rel.ro -> hardware RO!) ---------------- */

const ZfMenuRow zf_lut_photo_row0 = {
    ZF_STR_TITLE, 0xffffu, 0xffffu, 0u,
    0x00101041u, 0xffffu, ZF_ITEM_3DLUT_ROW, 0x00040004u,
    0xffffffffu, 0xffffffffu, 2u
};

const ZfMenuRow zf_mist_photo_row = {
    ZF_STR_MIST_TITLE, 0xffffu, 0xffffu, 0u,
    0x00101041u, 0xffffu, ZF_ITEM_MIST_ROW, 0x00040004u,
    0xffffffffu, 0xffffffffu, 2u
};

const ZfMenuRow zf_grain_photo_row = {
    ZF_STR_GRAIN_TITLE, 0xffffu, 0xffffu, 0u,
    0x00101041u, 0xffffu, ZF_ITEM_GRAIN_ROW, 0x00040004u,
    0xffffffffu, 0xffffffffu, 2u
};

const ZfMenuRow zf_leak_photo_row = {
    ZF_STR_LEAK_TITLE, 0xffffu, 0xffffu, 0u,
    0x00101041u, 0xffffu, ZF_ITEM_LEAK_ROW, 0x00040004u,
    0xffffffffu, 0xffffffffu, 2u
};

const ZfMenuEvent zf_lut_photo_evg0[16] = {
    { 0x02a7u, 0x403baadcull, 0ull,          0x0001u },
    { 0x02a8u, 0x403baae0ull, 0x403babacull, 0x06c6u },
    { 0x02acu, 0x403baaa4ull, 0ull,          0x06c6u },
    { 0x02adu, 0x403baabcull, 0ull,          0x06c6u },
    { 0x02aeu, 0x403baad4ull, 0ull,          0x06c7u },
    { 0x02afu, 0x403baad8ull, 0ull,          ZF_LUT_PICKER_PID },
    { 0x02b4u, 0x403baad8ull, 0ull,          ZF_LUT_PICKER_PID },
    { 0x02c6u, 0x403baaa4ull, 0x403bab94ull, 0x06c6u },
    { 0x02c7u, 0x403baabcull, 0x403bab94ull, 0x06c6u },
    { 0x02c8u, 0x403baad8ull, 0x403bab94ull, ZF_LUT_PICKER_PID },
    { 0x02c9u, 0x403baad4ull, 0x403bab94ull, 0x06c7u },
    { 0x02d7u, 0x403baad8ull, 0ull,          ZF_LUT_PICKER_PID },
    { 0x02aau, 0x403bab6cull, 0x403babe8ull, 0x06c6u },
    { 0x032fu, 0ull,          0ull,          0x06c7u },
    { 0x02d9u, 0x403bab68ull, 0x403bac3cull, 0x0007u },
    { 0x03dcu, 0ull,          0ull,          0x06c6u },
};

const uint32_t zf_lut_picker_header[85] = {
    0u, 6u, 0u, 0u, 0u, 0u,
    0x0000004cu, 0x003802d0u, 0x0000004cu, 0x003802d0u,
    0x27u, 0x27u, 0x27u, 0x27u, 7u, 0u, 0u,
    ZF_STR_TITLE, 1u, 1u, 1u, 0u, 0u,
    0x00080052u, 0x00300245u, 0x00080052u, 0x00300245u,
    0x3au, 0x3au, 0x27u, 0x27u, 0x0e82u, 0u, 0u,
    ZF_STR_SUBTITLE, 1u, 1u, 1u, 0u, 0u,
    0x00420052u, 0x006a02cau, 0x00420052u, 0x006a02cau,
    0x3au, 0x3au, 0u, 0u, 0x0d8fu, 0u, 0u,
    0x03a5u, 4u, 0u, 0u, 0u, 0u,
    0x0004028du, 0x003402cdu, 0x0004028du, 0x003402cdu,
    0x17u, 0x17u, 0x0222u, 0x0222u, 0x0au, 0u, 0u,
    0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
};

const ZfMenuEvent zf_lut_picker_evg[16] = {
    { 0x02a7u, 0x403baadcull, 0ull,          0x0001u },
    { 0x02a8u, 0x403baae0ull, 0x403babacull, 0x06c6u },
    { 0x02acu, 0x403baaa4ull, 0ull,          0x06c6u },
    { 0x02adu, 0x403baabcull, 0ull,          0x06c6u },
    { 0x02aeu, 0x403baad4ull, 0ull,          0x06c7u },
    { 0x02afu, (uint64_t)(uintptr_t)&zf_lut_picker_on_select, 0ull, 0x06c7u },
    { 0x02b4u, (uint64_t)(uintptr_t)&zf_lut_picker_on_select, 0ull, 0x06c7u },
    { 0x02c6u, 0x403baaa4ull, 0x403bab94ull, 0x06c6u },
    { 0x02c7u, 0x403baabcull, 0x403bab94ull, 0x06c6u },
    { 0x02c8u, 0ull,          0x403bab8cull, 0x06c6u },
    { 0x02c9u, 0x403baad4ull, 0x403bab94ull, 0x06c7u },
    { 0x02d7u, (uint64_t)(uintptr_t)&zf_lut_picker_on_select, 0ull, 0x06c7u },
    { 0x02aau, 0x403bab6cull, 0x403babe8ull, 0x06c6u },
    { 0x032fu, 0ull,          0ull,          0x06c7u },
    { 0x02d9u, 0x403bab68ull, 0x403bac3cull, 0x0007u },
    { 0x03dcu, 0ull,          0ull,          0x06c6u },
};

/* Stay-in-menu event table for parameter rows (LUT Strength / Shortcut / LiveView Preview):
 * RIGHT (0x02af), OK (0x02b4), and Touch (0x02d7) use arg=0x06c6 (STAY) so users can cycle
 * parameters continuously without being kicked back to Photo Shooting Menu; LEFT/MENU/Back still exit! */
const ZfMenuEvent zf_lut_picker_evg_stay[16] = {
    { 0x02a7u, 0x403baadcull, 0ull,          0x0001u },
    { 0x02a8u, 0x403baae0ull, 0x403babacull, 0x06c6u },
    { 0x02acu, 0x403baaa4ull, 0ull,          0x06c6u },
    { 0x02adu, 0x403baabcull, 0ull,          0x06c6u },
    { 0x02aeu, 0x403baad4ull, 0ull,          0x06c7u },
    { 0x02afu, (uint64_t)(uintptr_t)&zf_lut_picker_on_select, 0ull, 0x06c6u },
    { 0x02b4u, (uint64_t)(uintptr_t)&zf_lut_picker_on_select, 0ull, 0x06c6u },
    { 0x02c6u, 0x403baaa4ull, 0x403bab94ull, 0x06c6u },
    { 0x02c7u, 0x403baabcull, 0x403bab94ull, 0x06c6u },
    { 0x02c8u, 0ull,          0x403bab8cull, 0x06c6u },
    { 0x02c9u, 0x403baad4ull, 0x403bab94ull, 0x06c7u },
    { 0x02d7u, (uint64_t)(uintptr_t)&zf_lut_picker_on_select, 0ull, 0x06c6u },
    { 0x02aau, 0x403bab6cull, 0x403babe8ull, 0x06c6u },
    { 0x032fu, 0ull,          0ull,          0x06c7u },
    { 0x02d9u, 0x403bab68ull, 0x403bac3cull, 0x0007u },
    { 0x03dcu, 0ull,          0ull,          0x06c6u },
};

const uint64_t zf_lut_picker_vtbl[5] = {
    (uint64_t)(uintptr_t)&zf_lut_picker_on_open,
    0x405b1528ull,
    0x403bb174ull,
    0ull,
    0ull,
};

const uint32_t zf_mist_picker_header[85] = {
    0u, 6u, 0u, 0u, 0u, 0u,
    0x0000004cu, 0x003802d0u, 0x0000004cu, 0x003802d0u,
    0x27u, 0x27u, 0x27u, 0x27u, 7u, 0u, 0u,
    ZF_STR_MIST_TITLE, 1u, 1u, 1u, 0u, 0u,
    0x00080052u, 0x00300245u, 0x00080052u, 0x00300245u,
    0x3au, 0x3au, 0x27u, 0x27u, 0x0e82u, 0u, 0u,
    ZF_STR_MIST_SUBTITLE, 1u, 1u, 1u, 0u, 0u,
    0x00420052u, 0x006a02cau, 0x00420052u, 0x006a02cau,
    0x3au, 0x3au, 0u, 0u, 0x0d8fu, 0u, 0u,
    0x03a5u, 4u, 0u, 0u, 0u, 0u,
    0x0004028du, 0x003402cdu, 0x0004028du, 0x003402cdu,
    0x17u, 0x17u, 0x0222u, 0x0222u, 0x0au, 0u, 0u,
    0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
};

const uint32_t zf_grain_picker_header[85] = {
    0u, 6u, 0u, 0u, 0u, 0u,
    0x0000004cu, 0x003802d0u, 0x0000004cu, 0x003802d0u,
    0x27u, 0x27u, 0x27u, 0x27u, 7u, 0u, 0u,
    ZF_STR_GRAIN_TITLE, 1u, 1u, 1u, 0u, 0u,
    0x00080052u, 0x00300245u, 0x00080052u, 0x00300245u,
    0x3au, 0x3au, 0x27u, 0x27u, 0x0e82u, 0u, 0u,
    ZF_STR_GRAIN_SUBTITLE, 1u, 1u, 1u, 0u, 0u,
    0x00420052u, 0x006a02cau, 0x00420052u, 0x006a02cau,
    0x3au, 0x3au, 0u, 0u, 0x0d8fu, 0u, 0u,
    0x03a5u, 4u, 0u, 0u, 0u, 0u,
    0x0004028du, 0x003402cdu, 0x0004028du, 0x003402cdu,
    0x17u, 0x17u, 0x0222u, 0x0222u, 0x0au, 0u, 0u,
    0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
};

const ZfMenuEvent zf_mist_picker_evg[16] = {
    { 0x02a7u, 0x403baadcull, 0ull,          0x0001u },
    { 0x02a8u, 0x403baae0ull, 0x403babacull, 0x06c6u },
    { 0x02acu, 0x403baaa4ull, 0ull,          0x06c6u },
    { 0x02adu, 0x403baabcull, 0ull,          0x06c6u },
    { 0x02aeu, 0x403baad4ull, 0ull,          0x06c7u },
    { 0x02afu, (uint64_t)(uintptr_t)&zf_mist_picker_on_select, 0ull, 0x06c7u },
    { 0x02b4u, (uint64_t)(uintptr_t)&zf_mist_picker_on_select, 0ull, 0x06c7u },
    { 0x02c6u, 0x403baaa4ull, 0x403bab94ull, 0x06c6u },
    { 0x02c7u, 0x403baabcull, 0x403bab94ull, 0x06c6u },
    { 0x02c8u, 0ull,          0x403bab8cull, 0x06c6u },
    { 0x02c9u, 0x403baad4ull, 0x403bab94ull, 0x06c7u },
    { 0x02d7u, (uint64_t)(uintptr_t)&zf_mist_picker_on_select, 0ull, 0x06c7u },
    { 0x02aau, 0x403bab6cull, 0x403babe8ull, 0x06c6u },
    { 0x032fu, 0ull,          0ull,          0x06c7u },
    { 0x02d9u, 0x403bab68ull, 0x403bac3cull, 0x0007u },
    { 0x03dcu, 0ull,          0ull,          0x06c6u },
};

const ZfMenuEvent zf_grain_picker_evg[16] = {
    { 0x02a7u, 0x403baadcull, 0ull,          0x0001u },
    { 0x02a8u, 0x403baae0ull, 0x403babacull, 0x06c6u },
    { 0x02acu, 0x403baaa4ull, 0ull,          0x06c6u },
    { 0x02adu, 0x403baabcull, 0ull,          0x06c6u },
    { 0x02aeu, 0x403baad4ull, 0ull,          0x06c7u },
    { 0x02afu, (uint64_t)(uintptr_t)&zf_grain_picker_on_select, 0ull, 0x06c7u },
    { 0x02b4u, (uint64_t)(uintptr_t)&zf_grain_picker_on_select, 0ull, 0x06c7u },
    { 0x02c6u, 0x403baaa4ull, 0x403bab94ull, 0x06c6u },
    { 0x02c7u, 0x403baabcull, 0x403bab94ull, 0x06c6u },
    { 0x02c8u, 0ull,          0x403bab8cull, 0x06c6u },
    { 0x02c9u, 0x403baad4ull, 0x403bab94ull, 0x06c7u },
    { 0x02d7u, (uint64_t)(uintptr_t)&zf_grain_picker_on_select, 0ull, 0x06c7u },
    { 0x02aau, 0x403bab6cull, 0x403babe8ull, 0x06c6u },
    { 0x032fu, 0ull,          0ull,          0x06c7u },
    { 0x02d9u, 0x403bab68ull, 0x403bac3cull, 0x0007u },
    { 0x03dcu, 0ull,          0ull,          0x06c6u },
};

const uint64_t zf_mist_picker_vtbl[5] = {
    (uint64_t)(uintptr_t)&zf_mist_picker_on_open,
    0x405b1528ull,
    0x403bb174ull,
    (uint64_t)(uintptr_t)&zf_mist_picker_avail,
    0ull,
};

const uint64_t zf_grain_picker_vtbl[5] = {
    (uint64_t)(uintptr_t)&zf_grain_picker_on_open,
    0x405b1528ull,
    0x403bb174ull,
    (uint64_t)(uintptr_t)&zf_grain_picker_avail,
    0ull,
};

const uint32_t zf_leak_picker_header[85] = {
    0u, 6u, 0u, 0u, 0u, 0u,
    0x0000004cu, 0x003802d0u, 0x0000004cu, 0x003802d0u,
    0x27u, 0x27u, 0x27u, 0x27u, 7u, 0u, 0u,
    ZF_STR_LEAK_TITLE, 1u, 1u, 1u, 0u, 0u,
    0x00080052u, 0x00300245u, 0x00080052u, 0x00300245u,
    0x3au, 0x3au, 0x27u, 0x27u, 0x0e82u, 0u, 0u,
    ZF_STR_LEAK_SUBTITLE, 1u, 1u, 1u, 0u, 0u,
    0x00420052u, 0x006a02cau, 0x00420052u, 0x006a02cau,
    0x3au, 0x3au, 0u, 0u, 0x0d8fu, 0u, 0u,
    0x03a5u, 4u, 0u, 0u, 0u, 0u,
    0x0004028du, 0x003402cdu, 0x0004028du, 0x003402cdu,
    0x17u, 0x17u, 0x0222u, 0x0222u, 0x0au, 0u, 0u,
    0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
};

const ZfMenuEvent zf_leak_picker_evg[16] = {
    { 0x02a7u, 0x403baadcull, 0ull,          0x0001u },
    { 0x02a8u, 0x403baae0ull, 0x403babacull, 0x06c6u },
    { 0x02acu, 0x403baaa4ull, 0ull,          0x06c6u },
    { 0x02adu, 0x403baabcull, 0ull,          0x06c6u },
    { 0x02aeu, 0x403baad4ull, 0ull,          0x06c7u },
    { 0x02afu, (uint64_t)(uintptr_t)&zf_leak_picker_on_select, 0ull, 0x06c7u },
    { 0x02b4u, (uint64_t)(uintptr_t)&zf_leak_picker_on_select, 0ull, 0x06c7u },
    { 0x02c6u, 0x403baaa4ull, 0x403bab94ull, 0x06c6u },
    { 0x02c7u, 0x403baabcull, 0x403bab94ull, 0x06c6u },
    { 0x02c8u, 0ull,          0x403bab8cull, 0x06c6u },
    { 0x02c9u, 0x403baad4ull, 0x403bab94ull, 0x06c7u },
    { 0x02d7u, (uint64_t)(uintptr_t)&zf_leak_picker_on_select, 0ull, 0x06c7u },
    { 0x02aau, 0x403bab6cull, 0x403babe8ull, 0x06c6u },
    { 0x032fu, 0ull,          0ull,          0x06c7u },
    { 0x02d9u, 0x403bab68ull, 0x403bac3cull, 0x0007u },
    { 0x03dcu, 0ull,          0ull,          0x06c6u },
};

const uint64_t zf_leak_picker_vtbl[5] = {
    (uint64_t)(uintptr_t)&zf_leak_picker_on_open,
    0x405b1528ull,
    0x403bb174ull,
    (uint64_t)(uintptr_t)&zf_leak_picker_avail,
    0ull,
};

const ZfMenuRow zf_tuning_photo_row = {
    ZF_STR_TUNE_TITLE, 0xffffu, 0xffffu, 0u,
    0x00101041u, 0xffffu, ZF_ITEM_TUNE_ROW, 0x00040004u,
    0xffffffffu, 0xffffffffu, 2u
};

const uint32_t zf_tuning_picker_header[85] = {
    0u, 6u, 0u, 0u, 0u, 0u,
    0x0000004cu, 0x003802d0u, 0x0000004cu, 0x003802d0u,
    0x27u, 0x27u, 0x27u, 0x27u, 7u, 0u, 0u,
    ZF_STR_TUNE_TITLE, 1u, 1u, 1u, 0u, 0u,
    0x00080052u, 0x00300245u, 0x00080052u, 0x00300245u,
    0x3au, 0x3au, 0x27u, 0x27u, 0x0e82u, 0u, 0u,
    ZF_STR_TUNE_SUBTITLE, 1u, 1u, 1u, 0u, 0u,
    0x00420052u, 0x006a02cau, 0x00420052u, 0x006a02cau,
    0x3au, 0x3au, 0u, 0u, 0x0d8fu, 0u, 0u,
    0x03a5u, 4u, 0u, 0u, 0u, 0u,
    0x0004028du, 0x003402cdu, 0x0004028du, 0x003402cdu,
    0x17u, 0x17u, 0x0222u, 0x0222u, 0x0au, 0u, 0u,
    0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
};

const ZfMenuEvent zf_tuning_picker_evg_stay[16] = {
    { 0x02a7u, 0x403baadcull, 0ull,          0x0001u },
    { 0x02a8u, 0x403baae0ull, 0x403babacull, 0x06c6u },
    { 0x02acu, 0x403baaa4ull, 0ull,          0x06c6u },
    { 0x02adu, 0x403baabcull, 0ull,          0x06c6u },
    { 0x02aeu, 0x403baad4ull, 0ull,          0x06c7u },
    { 0x02afu, (uint64_t)(uintptr_t)&zf_tuning_picker_on_select, 0ull, 0x06c6u },
    { 0x02b4u, (uint64_t)(uintptr_t)&zf_tuning_picker_on_select, 0ull, 0x06c6u },
    { 0x02c6u, 0x403baaa4ull, 0x403bab94ull, 0x06c6u },
    { 0x02c7u, 0x403baabcull, 0x403bab94ull, 0x06c6u },
    { 0x02c8u, 0ull,          0x403bab8cull, 0x06c6u },
    { 0x02c9u, 0x403baad4ull, 0x403bab94ull, 0x06c7u },
    { 0x02d7u, (uint64_t)(uintptr_t)&zf_tuning_picker_on_select, 0ull, 0x06c6u },
    { 0x02aau, 0x403bab6cull, 0x403babe8ull, 0x06c6u },
    { 0x032fu, 0ull,          0ull,          0x06c7u },
    { 0x02d9u, 0x403bab68ull, 0x403bac3cull, 0x0007u },
    { 0x03dcu, 0ull,          0ull,          0x06c6u },
};

const uint64_t zf_tuning_picker_vtbl[5] = {
    (uint64_t)(uintptr_t)&zf_tuning_picker_on_open,
    0x405b1528ull,
    0x403bb174ull,
    0ull,
    0ull,
};
