"""Run the WB13 menu exporter and production formatter with mock Nikon I/O."""
from pathlib import Path
import subprocess
import tempfile

src = Path('plugin/zf_plugin_main.c').read_text()
def body(signature):
    start = src.index(signature + '\n{')
    return src[start:src.index('\n}', start)+2]+'\n'

code = r'''
#include <stdint.h>
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "zf_plugin_state.h"
ZfPluginState g_zf_plugin_state;
#define ZF_COLD
#define ZF_PROP_SHOOT_MODE 0x1f8c
#define ZF_PROP_BW_MODE 0x06000015
#define ZF_PROP_WB_MODE 0x07000502u
#define ZF_PROP_WB_AUTO 0x07000503u
#define ZF_PROP_WB_SUB510 0x07000510u
#define ZF_PROP_WB_KELVIN 0x07000515u
#define zf_lut_ensure_defaults() ((void)0)
static struct {char loaded_path[32];} stub0;
#define ZfStubState __typeof__(stub0)
#define zf_stub_state() (&stub0)
static unsigned locked, busy, video, bw, existing, opens, closes, fail, unstable, reads;
static char file[256], name[32];
#define try_lock_loader(st) (!busy && ++locked)
#define unlock_loader(st) assert(locked--==1)
#define copy_str(d,n,s) snprintf(d,n,"%s",s)
#define dcache_civac_range(b,n) assert(!((uintptr_t)b%64) && (n)==256)
#define str_append zf_str_append
#define append_u64_dec zf_append_u64_dec
static uint32_t fw_prop_get(uint32_t id){
    assert(locked);
    switch(id){
    case ZF_PROP_SHOOT_MODE: return video;
    case ZF_PROP_BW_MODE: return bw;
    case ZF_PROP_WB_MODE: return 8+(reads++%2)*unstable;
    case ZF_PROP_WB_AUTO: return 1;
    case ZF_PROP_WB_SUB510: return 4;
    case ZF_PROP_WB_KELVIN: return 5560;
    default: assert(0);
    }
}
static int zf_open_ro(const char *p){
    assert(strlen(p)==18 && !strcmp(p+14,".LOG"));
    assert(!strncmp(p+7,"WB14_",5));
    return ((p[12]-'0')*10+p[13]-'0')<existing?3:-1;
}
#define zf_close(fd) (++closes)
#define ZF_FILE_OPEN(p,m,a) (assert(m==0x101 && a==32),strcpy(name,p),++opens,fail==1?-1:4)
#define ZF_FILE_WRITE(fd,b,n,w) (assert(fd==4 && n<sizeof file),memcpy(file,b,n+1),*(w)=n-(fail==2),0)
'''
for name in ['zf_str_append','zf_append_u64_dec','append_u64_hex','append_i32_dec','mini_fmt']:
    sig = next(line for line in src.splitlines() if 'noinline)) '+name+'(' in line and line.endswith(')'))
    code += body(sig)
code += body('int32_t ZF_COLD zf_lut_export_diag_log(void)')
code += r'''
int main(void){
    ZfPluginState *s=zf_lut_state();
    s->wb_r13.saved=1; s->wb_r13.orig_mode=0; s->wb_r13.orig_auto=2; s->wb_r13.orig_k=5880;
    s->wb_r13.target_k=5600; s->wb_r13.applied_k=5600;
    s->wb_r13.rb_mode=7; s->wb_r13.rb_auto=2; s->wb_r13.rb_k=5600;
    s->wb_r13.applied=1; s->wb_r13.locked=0; s->wb_r13.changed_mask=3;
    s->wb_r13.last_op=1; s->wb_r13.last_rc=0;
    s->wb_r13.apply_count=2; s->wb_r13.restore_count=1; s->wb_r13.skip_count=3; s->wb_r13.error_count=4;
    busy=1; assert(zf_lut_export_diag_log()<0); busy=0;
    video=1; assert(zf_lut_export_diag_log()<0); video=0;
    bw=1; assert(zf_lut_export_diag_log()<0); bw=0;
    unstable=1; assert(zf_lut_export_diag_log()<0); unstable=0;
    assert(!opens && !locked);
    existing=2;
    assert(!zf_lut_export_diag_log() && !strcmp(name,"A:\\LUT\\WB14_02.LOG"));
    assert(!strcmp(file,
        "ZF_WB_R14=1\n"
        "LIVE=8/1/4/5560\n"
        "ORIG=1/0/2/5880\n"
        "TGT=5600/5600\n"
        "RB=7/2/5600\n"
        "STATE=1/0/3/1/0\n"
        "CNT=2/1/3/4\n"));
    assert(s->diag_export_state==1 && closes==3 && !locked);
    stub0.loaded_path[0]='B';
    assert(!zf_lut_export_diag_log() && !strcmp(name,"B:\\LUT\\WB14_03.LOG"));
    fail=1; assert(zf_lut_export_diag_log()<0 && !locked);
    fail=2; assert(zf_lut_export_diag_log()<0 && !locked && s->diag_export_state==2);
    existing=100; assert(zf_lut_export_diag_log()<0 && opens==4 && !locked);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp)/'test'
    subprocess.run(['clang','-x','c','-std=c11','-O1','-fsanitize=undefined,bounds',
                    '-fno-sanitize-recover=all','-Iplugin','-Iinclude','-I../src','-','-o',exe],
                   input=code,text=True,check=True)
    subprocess.run([exe],check=True)
print('PASS WB13 exporter format, photo guards, instability, numbering, drives, I/O errors')
