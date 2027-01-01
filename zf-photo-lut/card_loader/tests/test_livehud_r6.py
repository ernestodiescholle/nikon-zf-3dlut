"""Simulate incomplete UI snapshots and independent OSD color/alpha refreshes."""
from pathlib import Path
import re
import subprocess
import tempfile

fx = Path('plugin/zf_photo_fx.c').read_text()
osd = Path('plugin/zf_osd_badge.c').read_text()
code = re.sub(r'__asm__ volatile\([^;]+;', '(void)0;',
              osd.split('static int badge_paint_surface_seen')[0])
code += '''
#include <stdio.h>
#include <string.h>
#include <assert.h>
static unsigned page=5, opened=1, mode=0;
#define fx_disp_state() 0
#define fx_ui_page_id_lockfree() page
#define fx_is_hsfc_active() 0
#define fx_shoot_mode() mode
#define zf_lut_get_live_hud_info(g,t,c) (*(g)=3, strcpy(t,"1/9 LUT"), (int)opened)
'''
code += fx[fx.index('static int fx_build_live_hud_draw'):fx.index('static int fx_badge_active_or_tracked')]
code += '''
int main(void) {
    static _Alignas(64) uint8_t c[3][720*480*2], a[3][720*480];
    ZfLiveHudOsdState h={0};
    ZfLiveHudDraw d;
    char text[48];
    unsigned lost=0, stale=0, off=370*720+148;
    for(unsigned i=0;i<120;i++){
        unsigned k=i%3;
        ZfOsdBadgeSurface x={c[k],a[k],1440,720,480};
        page=5;
        assert(fx_build_live_hud_draw(&d,text,48) && d.visible);
        hud_paint_one(&h,&x,&d,(uintptr_t)x.alpha);
        page=0xffff;
        lost+=fx_build_live_hud_draw(&d,text,48) && !d.visible;
        page=5;
        assert(fx_build_live_hud_draw(&d,text,48));
        memset(c[k]+off*2,0,840);
        hud_paint_one(&h,&x,&d,(uintptr_t)x.alpha);
        stale+=c[k][off*2]!=212;
        assert(a[k][off]==221);
    }
    page=6;
    assert(fx_build_live_hud_draw(&d,text,48) && !d.visible);
    for(unsigned k=0;k<3;k++){
        ZfOsdBadgeSurface x={c[k],a[k],1440,720,480};
        hud_paint_one(&h,&x,&d,(uintptr_t)x.alpha);
        assert(a[k][off]==0);
    }
    page=0xffff; opened=0;
    assert(fx_build_live_hud_draw(&d,text,48) && !d.visible);
    opened=1; mode=1; page=5;
    assert(fx_build_live_hud_draw(&d,text,48) && !d.visible);
    printf("120 refreshes: false hides=%u, stale colors=%u\\n",lost,stale);
    return lost || stale;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp)/'test'
    subprocess.run(['clang','-x','c','-std=c11','-O1','-fsanitize=undefined,bounds',
                    '-fno-sanitize-recover=all','-Iplugin','-Iinclude','-I../src','-','-o',exe],
                   input=code,text=True,check=True)
    subprocess.run([exe],check=True)
