/* SPDX-License-Identifier: GPL-3.0-only */
/* Native Nikon Zf C3.01 Menu UI Integration for 3D LUT (V5: 32-slot dynamic picker +
 * LUT Strength 0-100% + Custom Shortcut/Dial Selector):
 *  - Dynamic UTF-16LE string provider (IDs 0x6400..0x643f via 0x40338ee8 hook)
 *  - "3D LUT" row at top of Photo Shooting Menu (PT 0xa028cfb10) with live right-side badge
 *  - Dynamic Picker Submenu (page_id 0x061c, registry slot 0xa0291ded8, PT in RW state):
 *      Off / Discovered LUT 1..N (empty slots hidden!) / LUT Strength / Shortcut Mode /
 *      LiveView ON|OFF / Reload SD Card
 */
#include "zf_lut_state.h"

/* Custom string IDs (0x6400..0x643f: clear of stock & 28-localization 0x600f..0x61ff) */
#define ZF_STR_TITLE       0x6400u /* "3D LUT" */
#define ZF_STR_SUMMARY     0x6401u /* Dynamic right-side badge: "Off" / "FUJI" / "LUT 9" / "L9 50%" / "L3-P" */
#define ZF_STR_OFF         0x6402u /* "Off" / "关闭" */
#define ZF_STR_LV_TOGGLE   0x6403u /* "LiveView Preview: ON/OFF" / "实时取景预览: 开/关" */
#define ZF_STR_RELOAD_SD   0x6404u /* "Reload SD Card" / "重新扫描存储卡" */
#define ZF_STR_SUBTITLE    0x6405u /* "Select 3D LUT (.cube / .z8c)" */
#define ZF_STR_STRENGTH    0x6406u /* Dynamic: "LUT Strength: 100%" / "LUT 强度: 100%" */
#define ZF_STR_SHORTCUT    0x6407u /* Dynamic: "Shortcut: Fn+Dial / REC / AE-L / Off" */
#define ZF_STR_SLOT_BASE   0x6410u /* 0x6410..0x642f: Dynamic UTF-16LE labels for slots 1..32 */

/* Custom menu item IDs (clear of stock & zf-mods 0x5bxx/0x5exx) */
#define ZF_ITEM_3DLUT_ROW  0x5f00u
#define ZF_ITEM_CHOICE_0   0x5f10u /* Off */
#define ZF_ITEM_CHOICE_1   0x5f11u /* Slot 1 */
#define ZF_ITEM_CHOICE_32  0x5f30u /* Slot 32 */
#define ZF_ITEM_CHOICE_LV  0x5f40u /* Toggle LiveView preview */
#define ZF_ITEM_CHOICE_RLD 0x5f41u /* Reload SD Card */
#define ZF_ITEM_CHOICE_STR 0x5f42u /* Cycle LUT Strength (100/80/60/40/20/0%) */
#define ZF_ITEM_CHOICE_KEY 0x5f43u /* Cycle Shortcut Mode (Fn+Dial / REC / AE-L / Off) */

/* Free Page Registry slot in stock EG (verified 100% zero at 0xa0291ded8) */
#define ZF_LUT_PICKER_PID  0x061cu

/* Verified Zf C3.01 stock menu engine functions */
typedef uint64_t (*zf_photo_refresh_fn)(void *page);
typedef void    *(*zf_find_cell_fn)(void *page, uint32_t item_id, uint32_t cell_tag);
typedef void     (*zf_cell_void_fn)(void *cell);
typedef void     (*zf_cell_set_text_fn)(void *cell, uint32_t mode, uint32_t str_id);
typedef int      (*zf_menu_is_restore_fn)(void);
typedef void     (*zf_menu_focus_item_fn)(void *page, uint32_t item_id);
typedef void     (*zf_menu_check_item_fn)(void *page, uint32_t item_id, uint32_t on);

#define ZF_ORIG_PHOTO_REFRESH ((zf_photo_refresh_fn)0x405e6528ull)
#define ZF_FIND_CELL          ((zf_find_cell_fn)0x40514c00ull)
#define ZF_CELL_CLEAR_ICON    ((zf_cell_void_fn)0x404002d4ull)
#define ZF_CELL_RESET         ((zf_cell_void_fn)0x403fb99cull)
#define ZF_CELL_SET_TEXT      ((zf_cell_set_text_fn)0x404001f0ull)
#define ZF_MENU_IS_RESTORE    ((zf_menu_is_restore_fn)0x403b6ca4ull)
#define ZF_MENU_FOCUS_ITEM    ((zf_menu_focus_item_fn)0x403b8b30ull)
#define ZF_MENU_CHECK_ITEM    ((zf_menu_check_item_fn)0x403b8ba0ull)

/* ---------------- Static UTF-16LE strings (all glyphs verified in Zf ZH ROM font) ---------------- */

static const uint16_t k_str_title[]       = u"3D LUT";
static const uint16_t k_str_off_en[]      = u"Off";
static const uint16_t k_str_off_zh[]      = u"\u5173\u95ed"; /* 关闭 */
static const uint16_t k_str_lv_on_en[]    = u"LiveView Preview: ON";
static const uint16_t k_str_lv_on_zh[]    = u"\u5b9e\u65f6\u53d6\u666f\u9884\u89c8: \u5f00"; /* 实时取景预览: 开 */
static const uint16_t k_str_lv_off_en[]   = u"LiveView Preview: OFF";
static const uint16_t k_str_lv_off_zh[]   = u"\u5b9e\u65f6\u53d6\u666f\u9884\u89c8: \u5173"; /* 实时取景预览: 关 */
static const uint16_t k_str_reload_en[]   = u"Reload SD Card";
static const uint16_t k_str_reload_zh[]   = u"\u91cd\u65b0\u626b\u63cf\u5b58\u50a8\u5361"; /* 重新扫描存储卡 */
static const uint16_t k_str_subtitle_en[] = u"Select 3D LUT (.cube / .z8c)";
static const uint16_t k_str_subtitle_zh[] = u"\u9009\u62e9 3D LUT (.cube / .z8c)"; /* 选择 3D LUT (.cube / .z8c) */

/* Shortcut mode labels (uses 按钮 instead of 键 which is absent from Zf Simplified Chinese ROM font) */
static const uint16_t k_str_sc_off_en[]   = u"Shortcut: Off";
static const uint16_t k_str_sc_off_zh[]   = u"\u5feb\u6377\u5207\u6362: \u5173\u95ed"; /* 快捷切换: 关闭 */
static const uint16_t k_str_sc_fn_en[]    = u"Shortcut: Fn+Dial";
static const uint16_t k_str_sc_fn_zh[]    = u"\u5feb\u6377\u5207\u6362: Fn+\u62e8\u76d8"; /* 快捷切换: Fn+拨盘 */
static const uint16_t k_str_sc_rec_en[]   = u"Shortcut: REC Btn";
static const uint16_t k_str_sc_rec_zh[]   = u"\u5feb\u6377\u5207\u6362: \u5f55\u50cf\u6309\u94ae"; /* 快捷切换: 录像按钮 */
static const uint16_t k_str_sc_ael_en[]   = u"Shortcut: AE-L Btn";
static const uint16_t k_str_sc_ael_zh[]   = u"\u5feb\u6377\u5207\u6362: AE-L \u6309\u94ae"; /* 快捷切换: AE-L 按钮 */

static uint32_t utf16_bytes(const uint16_t *s)
{
    uint32_t n = 0;
    while (s[n] != 0u) {
        ++n;
    }
    return n * 2u;
}

/* Forward declarations for picker static rodata templates */
extern const uint32_t zf_lut_picker_header[85];
extern const ZfMenuEvent zf_lut_picker_evg[16];

static ZfMenuRow make_picker_row(uint32_t str_id, uint32_t item_id)
{
    ZfMenuRow r;
    r.str0    = str_id;
    r.str1    = 0xffffu;
    r.str2    = 0xffffu;
    r.unk3    = 0u;
    r.flags   = 0x00101000u;
    r.icon    = 0xffffu;
    r.item_id = item_id;
    r.type    = 0x00020002u;
    r.unk8    = 0xffffffffu;
    r.unk9    = 0xffffffffu;
    r.unk10   = 2u;
    return r;
}

/* Rebuild dynamic picker row list in RW ZfLutState:
 *   Off + discovered LUTs (no empty rows!) + LUT Strength + Shortcut + LiveView + Reload. */
void zf_lut_rebuild_picker_rows(void)
{
    ZfLutState *st = zf_lut_state();
    uint32_t n = st->slot_count;
    uint32_t row = 0u;
    uint32_t i;

    if (n > ZFLUT_MAX_SLOTS) {
        n = ZFLUT_MAX_SLOTS;
    }

    st->picker_rows[row++] = make_picker_row(ZF_STR_OFF, ZF_ITEM_CHOICE_0);
    for (i = 0u; i < n; ++i) {
        st->picker_rows[row++] = make_picker_row(ZF_STR_SLOT_BASE + i, ZF_ITEM_CHOICE_1 + i);
    }
    st->picker_rows[row++] = make_picker_row(ZF_STR_STRENGTH,  ZF_ITEM_CHOICE_STR);
    st->picker_rows[row++] = make_picker_row(ZF_STR_SHORTCUT,  ZF_ITEM_CHOICE_KEY);
    st->picker_rows[row++] = make_picker_row(ZF_STR_LV_TOGGLE, ZF_ITEM_CHOICE_LV);
    st->picker_rows[row++] = make_picker_row(ZF_STR_RELOAD_SD, ZF_ITEM_CHOICE_RLD);

    for (i = 0u; i < ZFLUT_PICKER_MAX_ROWS; ++i) {
        st->picker_evgs[i] = (uint64_t)(uintptr_t)zf_lut_picker_evg;
    }

    st->picker_pt.flags    = 0x0000000080001028ull;
    st->picker_pt.header   = (uint64_t)(uintptr_t)zf_lut_picker_header;
    st->picker_pt.rows     = (uint64_t)(uintptr_t)st->picker_rows;
    st->picker_pt.evgs     = (uint64_t)(uintptr_t)st->picker_evgs;
    st->picker_pt.rect0    = 0x02c40074004c0000ull | (uint64_t)row;
    st->picker_pt.rect1    = 0x02c40074004c01e0ull;
    st->picker_pt.rect2    = 0x00000000000001e0ull;
    st->picker_pt.unk38    = 0ull;
    st->picker_pt.meta_ptr = 0x0000000043cac3c8ull;
    st->picker_pt.meta_cnt = 3ull;
    st->picker_row_count   = row;
    __sync_synchronize();
}

/* Called by zf_lut_veneer_str when str_id is in 0x6400..0x643f.
 * out_len receives byte length excluding NUL (verified from 28-localization). */
void zf_lut_str_lookup_c(uint32_t lang_id, uint32_t str_id,
                         const uint16_t **out_ptr, uint32_t *out_len)
{
    ZfLutState *st = zf_lut_state();
    int is_zh = (lang_id == 8u || lang_id == 9u);
    const uint16_t *ptr = k_str_title;
    uint32_t len = 12u;

    zf_lut_ensure_defaults();

    if (str_id >= ZF_STR_SLOT_BASE && str_id < ZF_STR_SLOT_BASE + ZFLUT_MAX_SLOTS) {
        uint32_t idx = str_id - ZF_STR_SLOT_BASE;
        if (st->slots[idx].valid && st->slots[idx].utf16_bytes > 0u && st->slots[idx].utf16_bytes <= 62u) {
            ptr = st->slots[idx].utf16;
            len = st->slots[idx].utf16_bytes;
        } else {
            ptr = is_zh ? k_str_off_zh : k_str_off_en;
            len = utf16_bytes(ptr);
        }
    } else {
        switch (str_id) {
        case ZF_STR_TITLE:
            ptr = k_str_title;
            len = utf16_bytes(k_str_title);
            break;
        case ZF_STR_SUMMARY:
            if (st->active_slot == 0u) {
                ptr = is_zh ? k_str_off_zh : k_str_off_en;
                len = utf16_bytes(ptr);
            } else if (st->summary_utf16_bytes > 0u && st->summary_utf16_bytes <= 62u) {
                ptr = st->summary_utf16;
                len = st->summary_utf16_bytes;
            } else {
                ptr = is_zh ? k_str_off_zh : k_str_off_en;
                len = utf16_bytes(ptr);
            }
            break;
        case ZF_STR_OFF:
            ptr = is_zh ? k_str_off_zh : k_str_off_en;
            len = utf16_bytes(ptr);
            break;
        case ZF_STR_STRENGTH:
            ptr = is_zh ? st->strength_utf16_zh : st->strength_utf16_en;
            len = utf16_bytes(ptr);
            break;
        case ZF_STR_SHORTCUT:
            switch (st->shortcut_mode) {
            case ZFLUT_SHORTCUT_FN_DIAL:
                ptr = is_zh ? k_str_sc_fn_zh : k_str_sc_fn_en;
                break;
            case ZFLUT_SHORTCUT_REC:
                ptr = is_zh ? k_str_sc_rec_zh : k_str_sc_rec_en;
                break;
            case ZFLUT_SHORTCUT_AEL:
                ptr = is_zh ? k_str_sc_ael_zh : k_str_sc_ael_en;
                break;
            default:
                ptr = is_zh ? k_str_sc_off_zh : k_str_sc_off_en;
                break;
            }
            len = utf16_bytes(ptr);
            break;
        case ZF_STR_LV_TOGGLE:
            ptr = (st->lv_mode == 0u) ? (is_zh ? k_str_lv_on_zh : k_str_lv_on_en)
                                      : (is_zh ? k_str_lv_off_zh : k_str_lv_off_en);
            len = utf16_bytes(ptr);
            break;
        case ZF_STR_RELOAD_SD:
            ptr = is_zh ? k_str_reload_zh : k_str_reload_en;
            len = utf16_bytes(ptr);
            break;
        case ZF_STR_SUBTITLE:
            ptr = is_zh ? k_str_subtitle_zh : k_str_subtitle_en;
            len = utf16_bytes(ptr);
            break;
        default:
            ptr = is_zh ? k_str_off_zh : k_str_off_en;
            len = utf16_bytes(ptr);
            break;
        }
    }

    if (out_ptr) {
        *out_ptr = ptr;
    }
    if (out_len) {
        *out_len = len;
    }
}

/* ---------------- Menu Callbacks ---------------- */

/* Photo Shooting Menu vtbl[4] (0xa028ea338) wrapper: scans SD once, builds picker PT, updates badge. */
uint64_t zf_lut_photo_menu_refresh(void *page)
{
    uint64_t ret = ZF_ORIG_PHOTO_REFRESH(page);
    ZfLutState *st = zf_lut_state();
    uint8_t *cell;

    st->magic = ZFLUT_MAGIC;
    st->version = ZFLUT_VERSION;
    zf_lut_ensure_defaults();
    if (!__atomic_load_n(&st->scan_attempted, __ATOMIC_ACQUIRE)) {
        (void)zf_lut_scan_cards();
    } else if (st->picker_pt.rows == 0ull) {
        zf_lut_rebuild_picker_rows();
    }
    zf_lut_refresh_summary();
    cell = (uint8_t *)ZF_FIND_CELL(page, ZF_ITEM_3DLUT_ROW, 0x4917u);
    if (cell) {
        uint8_t *sub = *(uint8_t **)(cell + 280u);
        if (sub) {
            uint64_t pair = ((uint64_t)ZF_STR_SUMMARY << 32) | (uint64_t)ZF_STR_SUMMARY;
            *(uint32_t *)(sub + 8u) = ZF_STR_SUMMARY;
            *(uint64_t *)(sub + 208u) = pair;
            *(uint64_t *)(sub + 216u) = pair;
            *(uint32_t *)(sub + 224u) = 0u;
        } else {
            if (*(uint32_t *)(cell + 12u) != 2u) {
                ZF_CELL_CLEAR_ICON(cell);
                ZF_CELL_RESET(cell);
            }
            ZF_CELL_SET_TEXT(cell, 2u, ZF_STR_SUMMARY);
        }
    }
    return ret;
}

/* Picker Page (0x061c) vtbl[0] on_open: focuses and checks the active LUT row. */
void zf_lut_picker_on_open(void *page)
{
    ZfLutState *st = zf_lut_state();
    uint32_t active_item;

    st->magic = ZFLUT_MAGIC;
    st->version = ZFLUT_VERSION;
    zf_lut_ensure_defaults();

    if (!__atomic_load_n(&st->scan_attempted, __ATOMIC_ACQUIRE)) {
        (void)zf_lut_scan_cards();
    } else if (st->picker_pt.rows == 0ull) {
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

/* Picker Page (0x061c) shared OK / RIGHT / TOUCH handler: reads selected row's item_id dynamically. */
void zf_lut_picker_on_select(void *ctx)
{
    ZfLutState *st = zf_lut_state();
    const uint8_t *page;
    const uint8_t *pt;
    const uint8_t *rows;
    uint32_t total_rows, scroll, cursor, row_idx, item_id;

    zf_lut_ensure_defaults();

    if (!ctx) {
        return;
    }
    page = *(const uint8_t *const *)ctx;
    if (!page) {
        return;
    }
    pt     = *(const uint8_t *const *)(page + 80u);
    scroll = *(const uint16_t *)(page + 88u);
    cursor = *(const uint16_t *)(page + 50u);
    if (!pt) {
        return;
    }
    rows = *(const uint8_t *const *)(pt + 16u);
    total_rows = *(const uint16_t *)(pt + 32u);
    if (!rows || total_rows > ZFLUT_PICKER_MAX_ROWS) {
        return;
    }
    row_idx = scroll + cursor;
    if (row_idx >= total_rows) {
        return;
    }
    item_id = *(const uint32_t *)(rows + row_idx * 44u + 24u);

    if (item_id == ZF_ITEM_CHOICE_0) {
        (void)zf_lut_select_slot(0u);
    } else if (item_id >= ZF_ITEM_CHOICE_1 && item_id <= ZF_ITEM_CHOICE_32) {
        uint32_t slot = item_id - ZF_ITEM_CHOICE_0;
        if (slot <= st->slot_count && st->slots[slot - 1u].valid) {
            (void)zf_lut_select_slot(slot);
        }
    } else if (item_id == ZF_ITEM_CHOICE_STR) {
        zf_lut_cycle_strength_menu();
    } else if (item_id == ZF_ITEM_CHOICE_KEY) {
        zf_lut_cycle_shortcut_mode();
    } else if (item_id == ZF_ITEM_CHOICE_LV) {
        st->lv_mode ^= 1u;
        zf_lut_refresh_summary();
    } else if (item_id == ZF_ITEM_CHOICE_RLD) {
        (void)zf_lut_scan_cards();
        if (st->active_slot > st->slot_count) {
            (void)zf_lut_select_slot(0u);
        }
    }
}

/* ---------------- Static Native Zf Menu Rodata Templates ---------------- */

const ZfMenuRow zf_lut_photo_row0 = {
    ZF_STR_TITLE, 0xffffu, 0xffffu, 0u,
    0x00101041u, 0xffffu, ZF_ITEM_3DLUT_ROW, 0x00040004u,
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

const uint64_t zf_lut_picker_vtbl[5] = {
    (uint64_t)(uintptr_t)&zf_lut_picker_on_open,
    0x405b1528ull,
    0x403bb174ull,
    0x405b152cull,
    0ull,
};
