"""Comprehensive host test for R13 Pacific Mist 5600K native WB override & restore."""
from pathlib import Path
import re
import subprocess
import tempfile

src = Path('plugin/zf_plugin_main.c').read_text()

def fn(start):
    i = src.index(start)
    return src[i:src.index('\n}', i) + 2] + '\n'

def section(start, end):
    i = src.index(start)
    return src[i:src.index(end, i)]

code = r'''
#include <stdio.h>
#include <assert.h>
#include <string.h>
#include <stdint.h>
#include "zf_plugin_state.h"
#include "zf_isp_mipu.h"

ZfPluginState g_zf_plugin_state;
static ZfPluginSync sy0;
#define zf_sync() (&sy0)
#define ZF_COLD
#define ZF_PROP_SHOOT_MODE     0x00001f8cu
#define ZF_PROP_BW_MODE        0x06000015u
#define ZF_PROP_WB_MODE        0x07000502u
#define ZF_PROP_WB_AUTO        0x07000503u
#define ZF_PROP_WB_SUB510      0x07000510u
#define ZF_PROP_WB_KELVIN      0x07000515u
#define ZF_WB_MODE_AUTO        0u
#define ZF_WB_MODE_KELVIN      7u
#define ZF_WB_MODE_MAX         9u
#define ZF_WB_AUTO_MAX         2u
#define ZF_WB_K_MIN            2500u
#define ZF_WB_K_MAX            10000u
#define ZF_WB_R13_TARGET_K     5600u
#define ZF_WB_CHG_MODE         1u
#define ZF_WB_CHG_KELVIN       2u

static uint32_t mock_shoot_va, mock_bw_va;
#undef ZF_SHOOT_MODE_VA
#undef ZF_BW_MODE_VA
#define ZF_SHOOT_MODE_VA (&mock_shoot_va)
#define ZF_BW_MODE_VA    (&mock_bw_va)

static struct { char loaded_path[32]; } stub0;
#define ZfStubState __typeof__(stub0)
#define zf_stub_state() (&stub0)

static uint32_t prop_shoot, prop_bw;
static uint32_t wb_mode, wb_auto, wb_sub510, wb_k;
static unsigned get_calls, set_calls, set_mode_calls, set_auto_calls, set_k_calls;
static int fail_set_mode, fail_set_k, fail_set_auto;
static int corrupt_k_rb, corrupt_mode_rb, unstable_reads;
static unsigned read_seq;
static int fail_restore_k, fail_restore_mode;
static unsigned restore_k_attempts, restore_mode_attempts;
static int in_restore_phase;
static int log_opens, log_closes;
static char last_log[256], last_log_name[32];
static int existing_logs;

static uint64_t ticks = 1000;
static uint64_t read_cntvct_el0(void) { return ticks; }
static unsigned jobs, ticket;
static void (*posted_cb)(const void *);
static void mock_post(void (*f)(const void *), const void *a, uint32_t n) {
    assert(n == 4); posted_cb = f; memcpy(&ticket, a, 4); jobs++;
}
#undef ZF_REL_POST_JOB_VA
#define ZF_REL_POST_JOB_VA mock_post

static int try_lock_loader(ZfPluginState *s) { (void)s; if (sy0.loader_lock) return 0; sy0.loader_lock = 1; return 1; }
static void unlock_loader(ZfPluginState *s) { (void)s; sy0.loader_lock = 0; }
void zf_lut_ensure_defaults(void) {}
void zf_lut_sync_pc_exclusivity(void) {}
void zf_lut_tuning_format_all(void) {}
static void ensure_lv_shadow_buf_locked(ZfPluginState *s) { (void)s; }
static void trigger_osd_toast(ZfPluginState *s, uint32_t n) { (void)s; (void)n; }
static void mark_cfg_dirty_debounced(ZfPluginState *s) { s->cfg_dirty = 1; s->cfg_save_delay = 18; }
static void format_strength_strings(ZfPluginState *s) { (void)s; }
static void update_summary_label(ZfPluginState *s) { (void)s; }
static void invalidate_s33_cache(uint32_t *p) { (void)p; }
static void sync_mipu_from_state(ZfPluginState *s) { (void)s; }
static void bake_lv3d_lut_locked(ZfPluginState *s, const Z8Cube *p, uint32_t pct) { (void)s; (void)p; (void)pct; }
static ZfMipuGrade g_mipu_grade;
static const ZfMipuGrade *mipu_cache_lookup_locked(ZfPluginState *s, unsigned slot, unsigned pct, unsigned *grid) {
    (void)s; (void)slot; (void)pct;
    if (grid) *grid = 33;
    return &g_mipu_grade;
}
static void mipu_cache_store_locked(ZfPluginState *s, unsigned slot, unsigned pct, unsigned grid, const ZfMipuGrade *g) {
    (void)s; (void)slot; (void)pct; (void)grid; (void)g;
}
static void fit_mipu_grade_locked(ZfPluginState *s, const Z8Cube *p, uint8_t *buf, unsigned pct) {
    (void)s; (void)p; (void)buf; (void)pct;
}
static void load_config_on_boot_locked(ZfPluginState *s) {
    s->active_slot = 22;
    s->active_slot_has_rcp = 1;
    s->cfg_loaded = 1;
}
static void save_config_locked(ZfPluginState *s) { s->cfg_dirty = 0; }
static void save_mipu_cache_locked(ZfPluginState *s) { s->cache_dirty = 0; }
static void scan_cards_locked(ZfPluginState *s) { s->scan_attempted = 1; }
static int mock_slot_has_rcp[33];
static int load_slot_recipe_locked(ZfPluginState *s, const ZfLutSlot *slot) {
    unsigned idx = (unsigned)(slot - s->slots) + 1u;
    s->strength_pct = 100;
    return mock_slot_has_rcp[idx];
}
static void save_slot_recipe_locked(ZfPluginState *s, unsigned slot) { (void)s; (void)slot; }
static void mirror_ctl_state(ZfPluginState *s) { (void)s; }
static void clear_lv3d_lut_locked(void) {}
void zf_isp_mipu_clear(void) {}
static void zf_photo_fx_invalidate_lv_pair(void) {}
#define ZFLUT_ALLOC_BYTES 0x96000u
#define ZFLUT_BASE_CUBE_OFFSET 0x60000u
#define ZFLUT_CACHE_OFFSET 0x36000u
#define ZF_BUF_FREE(x) ((void)0)
#define dcache_civac_alias(p,n) ((void)0)
#define dcache_civac_range(p,n) ((void)0)
#define to_cacheable_alias(p) (p)
#define zf_photo_fx_mist_set(x) ((void)0)
#define zf_photo_fx_grain_set(x) ((void)0)
#define zf_photo_fx_leak_set(x) ((void)0)
#define zf_photo_fx_date_set(x) ((void)0)
#define zf_lut_sync_leak_picker_rows() ((void)0)
#define read_exact_at(...) (-1)
#define check_z8c_header(h) 0
#define crc32_ieee(...) 0
#define z8_cube_finish(c) 0
#define load_cube_text_stream(...) (-1)
#define alloc_zf_buf(...) ((void *)0)
#define copy_str(d,n,s) snprintf(d,n,"%s",s)
#define str_append zf_str_append
#define append_u64_dec zf_append_u64_dec

static int zf_open_ro(const char *p) {
    if (strlen(p) == 18 && !strncmp(p + 7, "WB13_", 5)) {
        int idx = (p[12] - '0') * 10 + (p[13] - '0');
        return idx < existing_logs ? 5 : -1;
    }
    return -1;
}
static void zf_close(int fd) { (void)fd; log_closes++; }
#define ZF_FILE_OPEN(p,m,a) (assert(m==0x101 && a==32), strcpy(last_log_name,p), ++log_opens, 7)
#define ZF_FILE_WRITE(fd,b,n,w) (assert(fd==7 && n<sizeof last_log), memcpy(last_log,b,n+1), *(w)=n, 0)

static uint32_t fw_prop_get(uint32_t id) {
    assert(sy0.loader_lock);
    get_calls++;
    switch (id) {
    case ZF_PROP_SHOOT_MODE: return prop_shoot;
    case ZF_PROP_BW_MODE: return prop_bw;
    case ZF_PROP_WB_MODE:
        if (unstable_reads) return wb_mode + ((read_seq++ % 2) ? 1u : 0u);
        if (corrupt_mode_rb) return 9u;
        return wb_mode;
    case ZF_PROP_WB_AUTO: return wb_auto;
    case ZF_PROP_WB_SUB510: return wb_sub510;
    case ZF_PROP_WB_KELVIN:
        if (corrupt_k_rb) return 4000u;
        return wb_k;
    default: assert(0);
    }
}

static uint32_t fw_prop_set(uint32_t id, uint32_t val) {
    assert(sy0.loader_lock);
    assert(id != ZF_PROP_WB_SUB510); /* NEVER write 0x07000510 */
    set_calls++;
    switch (id) {
    case ZF_PROP_WB_MODE:
        set_mode_calls++;
        if (in_restore_phase) {
            restore_mode_attempts++;
            if (fail_restore_mode) return 0u;
        }
        if (fail_set_mode) return 0u;
        wb_mode = val;
        return 1u;
    case ZF_PROP_WB_AUTO:
        set_auto_calls++;
        if (fail_set_auto) return 0u;
        wb_auto = val;
        return 1u;
    case ZF_PROP_WB_KELVIN:
        set_k_calls++;
        if (in_restore_phase) {
            restore_k_attempts++;
            if (fail_restore_k) return 0u;
        }
        if (fail_set_k) return 0u;
        wb_k = val;
        return 1u;
    default: assert(0);
    }
}
'''

def sig_fn(name):
    sig = next(l for l in src.splitlines() if 'noinline)) ' + name + '(' in l and l.endswith(')'))
    return fn(sig + '\n{')

code += fn('static uint32_t ascii_upper(')
code += fn('static int str_eq_ci(')
code += fn('static const char *path_basename_ci(')
code += section('static int tuning_is_neutral(', 'static uint32_t append_signed_tuning(')
code += section('/* R4: signed fields', '/* Atomically switch active LUT:')
code += fn('static inline int lv_mode_needs_mipu_grade')
code += fn('static int32_t ZF_COLD select_slot_batch_locked(ZfPluginState *st, uint32_t slot_1based, int apply_slot_rcp, uint64_t edits)\n{')
code += fn('static int32_t ZF_COLD select_slot_core_locked(ZfPluginState *st, uint32_t slot, int recipe)\n{')
code += fn('static int32_t ZF_COLD select_slot_locked(ZfPluginState *st, uint32_t slot_1based)\n{')
for n in ['zf_str_append', 'zf_append_u64_dec', 'append_u64_hex', 'append_i32_dec', 'mini_fmt']:
    code += sig_fn(n)
code += fn('int32_t ZF_COLD zf_lut_export_diag_log(void)')
code += fn('static int ZF_COLD rebake_tuning_locked')
code += section('enum {\n    ZF_WB_OP_NONE', 'void ZF_COLD zf_lut_tuning_cycle_row(')
code += fn('void ZF_COLD zf_lut_tuning_cycle_row(')
code += fn('int32_t zf_lut_select_slot(')
code += fn('static void set_strength_locked')
code += fn('static void queue_edit')
code += fn('static int edits_ready')
code += section('static inline __attribute__((always_inline)) void apply_controls_locked', '/* V8.8.6: Adaptive 6-tier continuous-shutter guardrail')

code += r'''
static void reset_env(uint32_t m, uint32_t a, uint32_t k) {
    memset(&g_zf_plugin_state, 0, sizeof(g_zf_plugin_state));
    memset(&sy0, 0, sizeof(sy0));
    memset(mock_slot_has_rcp, 0, sizeof(mock_slot_has_rcp));
    ZfPluginState *st = &g_zf_plugin_state;
    st->cntfrq_hz = 1000;
    st->cfg_loaded = 1;
    st->scan_attempted = 1;
    st->lv_mode = ZFLUT_MODE_DUAL_HW;
    st->strength_pct = 100;
    st->tuning.recipe_mode = 1;
    st->slot_count = 24;
    for (unsigned i = 0; i < 24; ++i) {
        st->slots[i].valid = 1;
        snprintf(st->slots[i].path, sizeof(st->slots[i].path), "A:\\LUT\\%02u_Other.z8c", i + 1);
        mock_slot_has_rcp[i + 1] = 1;
    }
    strcpy(st->slots[21].path, "A:\\LUT\\22_Pacific_Mist.z8c");
    g_mipu_grade.flags = ZF_MIPU_GRADE_VALID;
    wb_mode = m; wb_auto = a; wb_sub510 = 0; wb_k = k;
    mock_shoot_va = mock_bw_va = prop_shoot = prop_bw = 0;
    get_calls = set_calls = set_mode_calls = set_auto_calls = set_k_calls = 0;
    fail_set_mode = fail_set_k = fail_set_auto = 0;
    corrupt_k_rb = corrupt_mode_rb = unstable_reads = 0;
    read_seq = 0;
    fail_restore_k = fail_restore_mode = 0;
    restore_k_attempts = restore_mode_attempts = 0;
    in_restore_phase = 0;
    jobs = 0; ticket = 0; posted_cb = NULL;
    existing_logs = 0; last_log[0] = 0; last_log_name[0] = 0;
    ticks = 1000;
}

#define TICK() do { st->hits_lv_calls++; schedule_controls(st); } while (0)

int main(void) {
    ZfPluginState *st = &g_zf_plugin_state;

    /* 1. Boot with active Pacific Mist -> 0 WB writes */
    reset_env(0, 2, 5880);
    st->cfg_loaded = 0;
    TICK(); assert(posted_cb); posted_cb(&ticket);
    assert(st->cfg_loaded == 1 && st->active_slot == 22 && set_calls == 0);
    assert(!st->wb_r13.applied && !st->wb_r13.saved);

    /* 2. Fast scroll across slot 22 (< 200ms debounce) -> 0 WB writes */
    reset_env(0, 2, 5880);
    st->active_slot = 21;
    queue_edit(st, EDIT_SLOT, 1); ticks += 50; TICK(); assert(!sy0.control_job);
    queue_edit(st, EDIT_SLOT, 1); ticks += 200; TICK(); assert(posted_cb); posted_cb(&ticket);
    assert(st->active_slot == 23 && set_calls == 0 && !st->wb_r13.applied);

    /* 3. Mode 0 cache-hit selection via Fn HUD applies 5600K */
    reset_env(0, 2, 5880);
    st->active_slot = 21;
    queue_edit(st, EDIT_SLOT, 1); ticks += 200; TICK(); posted_cb(&ticket);
    assert(st->active_slot == 22 && st->wb_r13.applied == 1);
    assert(wb_mode == 7 && wb_k == 5600 && wb_auto == 2 && set_mode_calls == 1 && set_k_calls == 1 && set_auto_calls == 0);

    /* 4. Exact filename check: slot 22 with other name -> no WB; non-22 slot with 22_Pacific_Mist.z8c -> WB; no .rcp -> no WB */
    reset_env(0, 1, 5880);
    strcpy(st->slots[21].path, "A:\\LUT\\22_Other_Look.z8c");
    assert(zf_lut_select_slot(22) == 0 && set_calls == 0);
    strcpy(st->slots[4].path, "B:\\LUT\\22_Pacific_Mist.z8c");
    assert(zf_lut_select_slot(5) == 0 && wb_mode == 7 && wb_k == 5600 && st->wb_r13.applied);
    assert(zf_lut_select_slot(0) == 0 && wb_mode == 0 && wb_auto == 1 && wb_k == 5880);
    mock_slot_has_rcp[5] = 0;
    assert(zf_lut_select_slot(5) == 0 && set_calls == 4 && !st->wb_r13.applied);

    /* 5. All 9 measured R12 baseline states: minimal apply + exact restore on Off AND on switching LUT */
    const uint32_t cases[9][3] = {
        {0,0,5880}, {0,1,5880}, {0,2,5880},
        {9,2,5880}, {3,2,5880},
        {7,2,3200}, {7,2,5000}, {7,2,5600}, {7,2,6500},
    };
    for (int i = 0; i < 9; ++i) {
        uint32_t bm = cases[i][0], ba = cases[i][1], bk = cases[i][2];
        unsigned exp_m = (bm != 7), exp_k = (bk != 5600);
        for (int exit_mode = 0; exit_mode < 2; ++exit_mode) {
            reset_env(bm, ba, bk);
            assert(zf_lut_select_slot(22) == 0);
            assert(wb_mode == 7 && wb_k == 5600 && wb_auto == ba);
            assert(set_mode_calls == exp_m && set_k_calls == exp_k && set_auto_calls == 0);
            assert(st->wb_r13.applied && st->wb_r13.orig_mode == bm && st->wb_r13.orig_auto == ba && st->wb_r13.orig_k == bk);
            /* Re-selecting / repeated sync does not overwrite orig or rewrite WB */
            unsigned prev_sets = set_calls;
            assert(zf_lut_select_slot(22) == 0);
            assert(set_calls == prev_sets && st->wb_r13.orig_mode == bm && st->wb_r13.orig_k == bk);
            /* Exit to Off (0) or another LUT (1) */
            assert(zf_lut_select_slot(exit_mode == 0 ? 0u : 1u) == 0);
            assert(wb_mode == bm && wb_auto == ba && wb_k == bk);
            assert(!st->wb_r13.applied && !st->wb_r13.saved && st->wb_r13.changed_mask == 0);
            assert(set_calls == prev_sets + exp_m + exp_k);
        }
    }

    /* 6. Leave recipe mode (1->0) restores WB; re-enter (0->1) does not auto-write */
    reset_env(0, 2, 5880);
    assert(zf_lut_select_slot(22) == 0 && wb_mode == 7 && wb_k == 5600);
    zf_lut_tuning_cycle_row(7);
    assert(st->tuning.recipe_mode == 0 && wb_mode == 0 && wb_auto == 2 && wb_k == 5880 && !st->wb_r13.applied);
    unsigned s_after_off = set_calls;
    zf_lut_tuning_cycle_row(7);
    assert(st->tuning.recipe_mode == 1 && set_calls == s_after_off);

    /* 7. Manual Nikon override priority */
    /* 7a. Mode manually changed to Sunlight (3), K still 5600 -> keep mode 3, restore inactive K=5880 */
    reset_env(0, 2, 5880);
    assert(zf_lut_select_slot(22) == 0 && wb_mode == 7 && wb_k == 5600);
    wb_mode = 3;
    assert(zf_lut_select_slot(1) == 0);
    assert(wb_mode == 3 && wb_k == 5880 && wb_auto == 2 && st->wb_r13.last_rc == ZF_WB_RC_MANUAL_KEEP);
    /* 7b. Kelvin manually changed to 6500 while mode=7 -> keep (7, 6500) with 0 writes */
    reset_env(0, 2, 5880);
    assert(zf_lut_select_slot(22) == 0 && wb_mode == 7 && wb_k == 5600);
    wb_k = 6500;
    unsigned before_man = set_calls;
    assert(zf_lut_select_slot(1) == 0);
    assert(wb_mode == 7 && wb_k == 6500 && set_calls == before_man && st->wb_r13.last_rc == ZF_WB_RC_MANUAL_KEEP);

    /* 8. Video, B&W, and shutter-busy guards -> 0 WB writes */
    reset_env(0, 2, 5880); prop_shoot = 1;
    assert(zf_lut_select_slot(22) == 0 && set_calls == 0 && !st->wb_r13.applied);
    reset_env(0, 2, 5880); prop_bw = 1;
    assert(zf_lut_select_slot(22) == 0 && set_calls == 0 && !st->wb_r13.applied);
    reset_env(0, 2, 5880); mock_shoot_va = 1;
    assert(zf_lut_select_slot(22) == 0 && set_calls == 0 && !st->wb_r13.applied);
    reset_env(0, 2, 5880); mock_bw_va = 1;
    assert(zf_lut_select_slot(22) == 0 && set_calls == 0 && !st->wb_r13.applied);
    for (int g = 0; g < 5; ++g) {
        reset_env(0, 2, 5880);
        if (g == 0) sy0.still_in_flight = 1;
        if (g == 1) st->shutter_quiet_frames = 1;
        if (g == 2) sy0.shutter_inh_want = 1;
        if (g == 3) sy0.shutter_inh_applied = 1;
        if (g == 4) sy0.shutter_phys_sw2 = 1;
        assert(zf_lut_select_slot(22) == 0 && set_calls == 0 && !st->wb_r13.applied);
    }

    /* 9. Invalid baseline values & unstable read -> 0 writes + lock automation */
    uint32_t bad[4][3] = { {10,0,5880}, {0,3,5880}, {0,0,2000}, {0,0,12000} };
    for (int i = 0; i < 4; ++i) {
        reset_env(bad[i][0], bad[i][1], bad[i][2]);
        assert(zf_lut_select_slot(22) == 0 && set_calls == 0 && st->wb_r13.locked == 1 && st->wb_r13.last_rc == ZF_WB_RC_ERR_INVALID);
    }
    reset_env(0, 2, 5880); unstable_reads = 1;
    assert(zf_lut_select_slot(22) == 0 && set_calls == 0 && st->wb_r13.locked == 1 && st->wb_r13.last_rc == ZF_WB_RC_ERR_UNSTABLE);

    /* 10. Partial failure on step 2 (K=5600 fails after mode=7 succeeded) -> rollback mode to orig_mode & lock */
    reset_env(0, 2, 5880); fail_set_k = 1;
    assert(zf_lut_select_slot(22) == 0);
    assert(wb_mode == 0 && wb_auto == 2 && wb_k == 5880);
    assert(!st->wb_r13.applied && st->wb_r13.locked == 1 && st->wb_r13.last_rc == ZF_WB_RC_PARTIAL_RB);
    /* Subsequent switch stays locked */
    unsigned locked_sets = set_calls;
    fail_set_k = 0;
    assert(zf_lut_select_slot(1) == 0 && zf_lut_select_slot(22) == 0 && set_calls == locked_sets);

    /* 11. Partial failure via readback mismatch on K=5600 */
    reset_env(3, 2, 5880); corrupt_k_rb = 1;
    assert(zf_lut_select_slot(22) == 0);
    assert(wb_mode == 3 && !st->wb_r13.applied && st->wb_r13.locked == 1 && st->wb_r13.last_rc == ZF_WB_RC_PARTIAL_RB);

    /* 12. Restore failure -> locks automation, keeps orig_* intact in WB13 log */
    reset_env(0, 2, 5880);
    assert(zf_lut_select_slot(22) == 0 && st->wb_r13.applied);
    in_restore_phase = 1; fail_restore_k = 1;
    assert(zf_lut_select_slot(0) == 0);
    assert(st->wb_r13.locked == 1 && st->wb_r13.last_rc == ZF_WB_RC_ERR_RESTORE && st->wb_r13.saved == 1);
    assert(zf_lut_export_diag_log() == 0);
    assert(!strcmp(last_log_name, "A:\\LUT\\WB13_00.LOG"));
    assert(strstr(last_log, "ZF_WB_R13=1\n"));
    assert(strstr(last_log, "ORIG=1/0/2/5880\n"));
    assert(strstr(last_log, "STATE=1/1/3/2/9\n"));

    puts("PASS R13 Pacific Mist 5600K WB apply/restore/guards/overrides/rollback/logs");
    return 0;
}
'''

code = re.sub(r'__asm__ volatile\([^;]+;', '(void)0;', code)
with tempfile.TemporaryDirectory() as d:
    exe = Path(d) / 'test'
    subprocess.run(['clang', '-x', 'c', '-std=c11', '-O1', '-fsanitize=undefined,bounds',
                    '-fno-sanitize-recover=all', '-Iplugin', '-Iinclude', '-I../src', '-', '../src/z8_lut_control.c', '-o', str(exe)],
                   input=code, text=True, check=True)
    subprocess.run([str(exe)], check=True)
