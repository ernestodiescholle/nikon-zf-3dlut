"""Check actual hardware and software preview gates with simulated camera state."""
from pathlib import Path
import tempfile
import subprocess

def function(file, signature):
    src = Path('plugin',file).read_text()
    start = src.index(signature)
    return src[start:src.index('\n}',start)+2]+'\n'

code = r'''
#include <assert.h>
#include "zf_plugin_state.h"
#include "zf_isp_mipu.h"
ZfPluginState g_zf_plugin_state;
static ZfPluginSync sync_state;
#define zf_sync() (&sync_state)
static uint32_t bw, video, burst;
#undef ZF_BW_MODE_VA
#undef ZF_SHOOT_MODE_VA
#undef ZF_STILL_IMB_LAYOUT_SEL_VA
#define ZF_BW_MODE_VA (&bw)
#define ZF_SHOOT_MODE_VA (&video)
#define ZF_STILL_IMB_LAYOUT_SEL_VA (&burst)
#define fx_shoot_mode() video
#define fx_is_hsfc_active() burst
'''
code += function('zf_photo_fx.c','static inline int fx_lv3d_active_now')
code += function('zf_isp_mipu.c','static inline int mipu_neutral_active_now')
code += function('zf_isp_mipu.c','static inline int mipu_grade_active_now')
code += r'''
int main(void) {
    ZfMipuRam hw={.magic=ZF_ISP_MIPU_MAGIC,.active=1,.native_pc_recipe_va=1,
                  .lv_is_photo=1,.still_enable=ZF_MIPU_STILL_EN_S0_ONLY};
    hw.grade_slots[0].flags=ZF_MIPU_GRADE_VALID;
    ZfPluginState *s=zf_lut_state();
    for(unsigned m=0;m<4;m++){
        s->lv_mode=m;
        hw.lv_enable=m==1?ZF_MIPU_LV_EN_S0_ONLY:m==2?ZF_MIPU_LV_EN_OFF:ZF_MIPU_LV_EN_GRADE;
        hw.still_enable=m?ZF_MIPU_STILL_EN_S0_ONLY:ZF_MIPU_STILL_EN_ALL;
        sync_state.lv3d_active=m==1;
        sync_state.lv3d_ready=m!=0;
        for(unsigned i=0;i<241;i++){
            s->live_hud_open=i%2;
            assert(fx_lv3d_active_now()==(m==1 && !(i%2)));
            assert(mipu_grade_active_now(&hw,0)==(m==0 || m==3 || (m==1 && i%2)));
            assert(mipu_grade_active_now(&hw,1)==(m==0));
            assert(s->lv_mode==m && sync_state.lv3d_ready==(m!=0));
            sync_state.ab_compare_held=1;
            assert(!fx_lv3d_active_now() && !mipu_grade_active_now(&hw,0));
            sync_state.ab_compare_held=0;
            bw=1; assert(!fx_lv3d_active_now() && !mipu_grade_active_now(&hw,0)); bw=0;
            video=1; assert(!fx_lv3d_active_now() && !mipu_grade_active_now(&hw,0)); video=0;
            burst=1; assert(mipu_grade_active_now(&hw,1)); burst=0;
            hw.grade_slots[0].flags=0;
            assert(!mipu_grade_active_now(&hw,0));
            hw.grade_slots[0].flags=ZF_MIPU_GRADE_VALID;
        }
    }
}
'''
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp)/'test'
    subprocess.run(['clang','-x','c','-std=c11','-O1','-fsanitize=undefined,bounds',
                    '-fno-sanitize-recover=all','-Iplugin','-Iinclude','-I../src','-','-o',exe],
                   input=code,text=True,check=True)
    subprocess.run([exe],check=True)
print('PASS 4 modes, 120 Fn cycles each, still, burst, A/B, mono, video and invalid grade')
