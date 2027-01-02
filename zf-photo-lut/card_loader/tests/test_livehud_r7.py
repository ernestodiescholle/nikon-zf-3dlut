"""Check dispatch to the pending OSD queue and both front buffers."""
from pathlib import Path
import tempfile
import subprocess

fx = Path('plugin/zf_photo_fx.c').read_text()
osd = Path('plugin/zf_osd_badge.c').read_text()
tick = fx.index('        uint32_t hud_tracked =')
code = '''
#include <assert.h>
#include <stdio.h>
#include "zf_plugin_state.h"
#include "zf_photo_fx.h"
ZfPluginState g_zf_plugin_state;
static ZfPluginSync sync_state;
#define zf_sync() (&sync_state)
static unsigned queued, front, visible=1;
#define badge_paint_pending_queues(s,h,d,t,...) (assert((h) && (t) && (t)->visible),++queued)
#define badge_paint_committed_tbl(...) (0)
#define badge_acquire_unit(...) (++front,0)
#define badge_paint_surface_seen(...) (0)
#define fx_build_live_hud_draw(d,t,n) (((d)->visible=visible),1)
'''
for name in ['static inline int hud_active_or_tracked','static void badge_sync_locked',
             'void zf_osd_badge_sync(', 'void zf_osd_badge_sync_unit(']:
    start = osd.index(name)
    code += osd[start:osd.index('\n}',start)+2]+'\n'
code += 'static void tick(volatile ZfPhotoFxState *st) {\n'
code += fx[tick:fx.index('\n}',tick)]
code += '''
int main(void) {
    static ZfPhotoFxState fx;
    ZfPluginState *s=zf_lut_state();
    s->live_hud_open=1;
    tick(&fx);
    assert(front==2 && !queued);
    fx.mist_mode=ZF_PHOTO_FX_MIST_BLACK_50;
    sync_state.badge_busy=1;
    tick(&fx);
    assert(front==2 && !queued && sync_state.badge_busy);
    sync_state.badge_busy=0;
    s->hud_cleanup_ticks=11;
    for(unsigned i=0;i<120;i++) tick(&fx);
    assert(front==242 && !sync_state.badge_busy && !s->hud_cleanup_ticks);
    printf("Black Mist 1: %u queue scans in 120 ticks\\n",queued);
    fflush(stdout);
    assert(queued==120);
    fx.mist_mode=0; sync_state.lv3d_active=1;
    for(unsigned i=0;i<120;i++) tick(&fx);
    assert(queued==240 && front==482 && !sync_state.badge_busy);
    visible=0; s->live_hud_open=0;
    fx.live_hud_osd.planes[0]=1;
    for(unsigned i=0;i<12;i++) tick(&fx);
    assert(!fx.live_hud_osd.planes[0] && !s->hud_cleanup_ticks);
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp)/'test'
    subprocess.run(['clang','-x','c','-std=c11','-O1','-fsanitize=undefined,bounds',
                    '-fno-sanitize-recover=all','-Iplugin','-Iinclude','-I../src','-','-o',exe],
                   input=code,text=True,check=True)
    subprocess.run([exe],check=True)
