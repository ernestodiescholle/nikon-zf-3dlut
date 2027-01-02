"""Exercise the actual preview gate with mocked LV3D and leak inputs."""
from pathlib import Path
import subprocess
import tempfile

fx = Path('plugin/zf_photo_fx.c').read_text()
start = fx.index('static inline int fx_lv_any_active')
helper = fx.index('static uint32_t fx_lv_preview_mist(')
code = '''
#include <assert.h>
#include "zf_plugin_state.h"
#include "zf_photo_fx.h"
ZfPluginState g_zf_plugin_state;
static int lut3d;
#define fx_lv3d_active_now() lut3d
#define fx_effective_lv_leak_tier(x) (x)
'''
code += fx[helper:start]
code += fx[start:fx.index('\n}', start)+2]
code += '''
int main(void) {
    ZfPhotoFxState f={0};
    ZfPluginState *s=zf_lut_state();
    f.mist_mode=ZF_PHOTO_FX_MIST_BLACK_50;
    assert(!fx_lv_any_active(&f));
    s->cfg_loaded=1;
    for(unsigned m=0;m<ZF_PHOTO_FX_MIST_COUNT;m++){
        f.mist_mode=m;
        int pause=m>=1 && m<=6; /* White and Black Mist, excluding HDF */
        s->live_hud_open=0;
        assert(fx_lv_any_active(&f)==(m!=0));
        s->live_hud_open=1;
        assert(fx_lv_any_active(&f)==(m!=0 && !pause));
        assert(fx_lv_preview_mist(&f, lut3d)==(pause ? 0 : m));
        lut3d=1;
        assert(fx_lv_preview_mist(&f, lut3d)==m);
        assert(fx_lv_any_active(&f));
        lut3d=0; f.leak_mode=1;
        assert(fx_lv_any_active(&f));
        f.leak_mode=0;
        assert(f.mist_mode==m);
        s->live_hud_open=0;
        assert(fx_lv_preview_mist(&f, lut3d)==m);
        s->live_hud_open=1;
        f.mist_mode=ZF_PHOTO_FX_MIST_WHITE_50;
        assert(!fx_lv_preview_mist(&f, lut3d));
        f.mist_mode=ZF_PHOTO_FX_MIST_BLACK_35;
        assert(!fx_lv_preview_mist(&f, lut3d));
        s->live_hud_open=0;
        assert(fx_lv_preview_mist(&f, lut3d)==ZF_PHOTO_FX_MIST_BLACK_35);
        f.mist_mode=m;
        s->live_hud_open=0;
        assert(fx_lv_any_active(&f)==(m!=0));
    }
}
'''
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp)/'test'
    subprocess.run(['clang','-x','c','-std=c11','-O1','-fsanitize=undefined,bounds',
                    '-fno-sanitize-recover=all','-Iplugin','-Iinclude','-I../src','-','-o',exe],
                   input=code,text=True,check=True)
    subprocess.run([exe],check=True)
assert fx.count('uint32_t lv_mist = fx_lv_preview_mist(st, want_lut3d)') == 2
assert fx.count('mist_mode  = st->mist_mode;') == 2
print('PASS preview pause/resume, 10 modes, LV3D and leak passthrough')
