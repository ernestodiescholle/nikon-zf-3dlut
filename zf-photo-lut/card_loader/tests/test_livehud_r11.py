"""R11 held-frame eligibility and configuration separation at Fn transitions."""
from pathlib import Path
import tempfile
import subprocess

src = Path('plugin/zf_photo_fx.c').read_text()
code = '''
#include <assert.h>
#include "zf_plugin_state.h"
#include "zf_photo_fx.h"
'''
for name in ['fx_lv_cfg_mode', 'fx_held_matches', 'fx_hud_reuse_grade']:
    start = src.rindex('static ', 0, src.index(name+'('))
    code += src[start:src.index('\n}',start)+2]+'\n'
code += '''
int main(void) {
    static ZfPhotoFxState s;
    s.held_idx=1;
    s.last_lv_grade_tick=1000;
    ZfLvHeldSlot *h=&s.held[1];
    unsigned cfg=fx_lv_cfg_mode(4,0,9);
    h->fmt=3; h->cfg=cfg; h->strides=5; h->crop_xy=6; h->crop_wh=7;
    #define reuse(t) fx_hud_reuse_grade(&s,t,3,cfg,5,6,7)
    assert(!reuse(1000)); h->y=1; assert(!reuse(1000)); h->uv=2;
    assert(!reuse(999) && reuse(1000) && reuse(432999) && !reuse(433000));
    s.held_idx=0; assert(!reuse(1100)); s.held_idx=1;
    assert(!fx_hud_reuse_grade(&s,1100,2,cfg,5,6,7));
    assert(!fx_hud_reuse_grade(&s,1100,3,cfg,4,6,7));
    assert(!fx_hud_reuse_grade(&s,1100,3,cfg,5,7,7));
    assert(!fx_hud_reuse_grade(&s,1100,3,cfg,5,6,8));
    for(unsigned gen=0;gen<256;gen++)
        for(unsigned mist=0;mist<10;mist++)
            for(unsigned leak=0;leak<=4;leak++){
                cfg=fx_lv_cfg_mode(mist,leak,gen);
                assert(reuse(1100)==(gen==9 && mist==4 && !leak));
            }
}
'''
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp)/'test'
    subprocess.run(['clang','-x','c','-std=c11','-O1','-fsanitize=undefined,bounds',
                    '-fno-sanitize-recover=all','-Iplugin','-Iinclude','-I../src','-','-o',exe],
                   input=code,text=True,check=True)
    subprocess.run([exe],check=True)
print('PASS Fn grade reuse bounds, geometry and 12800 configurations')
