"""Host stress test for cache replacement and task-only HUD priority."""
from pathlib import Path
import tempfile
import subprocess

main = Path('plugin/zf_plugin_main.c').read_text()
fx = Path('plugin/zf_photo_fx.c').read_text()
def section(src, start, end):
    return src[src.index(start):src.index(end, src.index(start))]

code = '''
#include <assert.h>
#include "zf_plugin_state.h"
#include "zf_isp_mipu.h"
ZfPluginState g_zf_plugin_state;
''' + section(main, '#define ZFLUT_GRADE_CACHE_SLOTS', 'static ZfMipuGradeCacheEntry g_mipu_grade_cache') + '''
static ZfMipuGradeCacheEntry g_mipu_grade_cache[ZFLUT_GRADE_CACHE_SLOTS];
static uint32_t g_mipu_cache_clock;
static uint32_t slot_path_crc(const ZfLutSlot *s){return s-g_zf_plugin_state.slots+1;}
''' + section(main, 'static const ZfMipuGrade *mipu_cache_lookup_locked', 'static void fit_mipu_grade_locked') + section(fx, 'static inline int fx_hud_priority', 'static void fx_build_badge_draw') + '''
int main(void) {
    ZfPluginState *s=zf_lut_state();
    ZfMipuGrade grade={.flags=ZF_MIPU_GRADE_VALID};
    assert(!fx_hud_priority());
    s->live_hud_open=1;
    assert(fx_hud_priority());
    s->slot_count=32;
    for(unsigned i=1;i<=32;i++) {
        s->slot_content_fp[i-1]=i;
        mipu_cache_store_locked(s,i,100,33,&grade);
    }
    for(unsigned i=1;i<=250;i++) {
        s->tuning_hash=i+100;
        mipu_cache_store_locked(s,21,90,33,&grade);
        assert(mipu_cache_lookup_locked(s,21,90,0));
        s->tuning_hash=0;
        for(unsigned j=1;j<=32;j++) if(j!=21) {
            unsigned k=0;
            while(k<40 && g_mipu_grade_cache[k].path_crc!=j) k++;
            assert(k<40);
        }
    }
}
'''
assert 'if (fx_hud_priority()) return 0;' in section(fx,'static int fx_badge_active_or_tracked','static void zf_photo_fx_osd_gfx_done_cb')
with tempfile.TemporaryDirectory() as d:
    exe = Path(d)/'test'
    subprocess.run(['clang','-x','c','-std=c11','-O1','-fsanitize=undefined,bounds',
                    '-fno-sanitize-recover=all','-Iplugin','-Iinclude','-I../src','-','-o',exe],
                   input=code,text=True,check=True)
    subprocess.run([exe],check=True)
print('PASS cache churn, HUD priority')
