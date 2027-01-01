"""Run from card_loader. Exercise production control and paint functions with mocked firmware and cache operations."""
from pathlib import Path
import re
s=Path('plugin/zf_plugin_main.c').read_text()
def fn(start):
 i=s.index(start)
 return s[i:s.index('\n}',i)+2]+'\n'
c=r'''
#include <stdio.h>
#include <assert.h>
#include <string.h>
#include "zf_plugin_state.h"
static ZfPluginSync sy0;
ZfPluginState g_zf_plugin_state;
#define zf_sync() (&sy0)
#define ZF_COLD
static unsigned jobs, ticket, boots, saves, cached, fits;
static void (*cb)(const void *);
static void post(void (*f)(const void *), const void *a, uint32_t n) {
 assert(n==4); cb=f; memcpy(&ticket,a,4); jobs++;
}
#undef ZF_REL_POST_JOB_VA
#define ZF_REL_POST_JOB_VA post
static int try_lock_loader(ZfPluginState *s){if(sy0.loader_lock)return 0;sy0.loader_lock=1;return 1;}
static void unlock_loader(ZfPluginState *s){sy0.loader_lock=0;}
static void load_config_on_boot_locked(ZfPluginState *s){boots++;s->cfg_loaded=1;}
static void save_config_locked(ZfPluginState *s){saves++;s->cfg_dirty=0;}
static void save_mipu_cache_locked(ZfPluginState *s){cached++;s->cache_dirty=0;}
static void scan_cards_locked(ZfPluginState *s){s->scan_attempted=1;}
static void select_slot_locked(ZfPluginState *s,uint32_t slot){s->active_slot=slot;}
static void ensure_lv_shadow_buf_locked(ZfPluginState *s){}
static void trigger_osd_toast(ZfPluginState *s,uint32_t n){}
static void mark_cfg_dirty_debounced(ZfPluginState *s){s->cfg_dirty=1;s->cfg_save_delay=18;}
#include "zf_isp_mipu.h"
static ZfMipuGrade g_mipu_grade;
static unsigned bakes, loads, fail_load;
static void format_strength_strings(ZfPluginState *s){}
static void update_summary_label(ZfPluginState *s){}
static void invalidate_s33_cache(uint32_t *p){}
static void sync_mipu_from_state(ZfPluginState *s){}
static void bake_lv3d_lut_locked(ZfPluginState *s,const Z8Cube *p,uint32_t pct){bakes++;}
static const ZfMipuGrade *mipu_cache_lookup_locked(ZfPluginState *s,unsigned slot,unsigned pct,unsigned *grid){return 0;}
static void mipu_cache_store_locked(ZfPluginState *s,unsigned slot,unsigned pct,unsigned grid,const ZfMipuGrade *g){}
static void fit_mipu_grade_locked(ZfPluginState *s,const Z8Cube *p,uint8_t *buf,unsigned pct){fits++;}
static int select_slot_core_locked(ZfPluginState *s,unsigned slot,int recipe){
 assert(sy0.loader_lock && !recipe && slot==s->active_slot);loads++;return fail_load?-1:0;
}
static void rebake_tuning_locked(ZfPluginState *s){}
void zf_lut_tuning_format_all(void){}
'''
for t in ['static inline int lv_mode_needs_mipu_grade','static void set_strength_locked','uint32_t __attribute__((noinline)) zf_str_append','uint32_t __attribute__((noinline)) zf_append_u64_dec','static uint32_t hud_append_i32_signed','static void ZF_COLD format_live_hud_text','int zf_lut_get_live_hud_info','static void hud_queue_tune_delta']:
 c+=fn(t)
c+=s[s.index('static inline __attribute__((always_inline)) void apply_controls_locked'):s.index('/* V8.8.6: Adaptive 6-tier continuous-shutter guardrail')]
c+=Path('plugin/zf_osd_badge.c').read_text().split('static int badge_paint_surface_seen')[0]
c=re.sub(r'__asm__ volatile\([^;]+;', '(void)0;', c)
c+=r'''
#define TICK() do {st->hits_lv_calls++;schedule_controls(st);}while(0)
int main(void){
 ZfPluginState *st=zf_lut_state(); ZfPluginSync *sy=zf_sync();
 printf("Sync size %zu, job offset %zu\n",sizeof(*sy),__builtin_offsetof(ZfPluginSync,control_job));
 TICK();assert(jobs==1&&!boots);unsigned old=ticket;
 for(int i=0;i<119;i++)TICK();assert(jobs==1);TICK();assert(jobs==2);
 cb(&old);assert(!boots);cb(&ticket);assert(boots==1);cb(&ticket);assert(boots==1);
 for(int m=0;m<2;m++){
 st->owned_buf_ptr=m?(uint8_t*)st:NULL;st->cube_buf_slot=10;st->lv_mode=m;st->slot_count=21;st->active_slot=10; st->strength_pct=100;
 sy->pending_strength_delta=-10;sy->still_in_flight=1;TICK();assert(!sy->control_job);
 sy->still_in_flight=0;TICK();assert(sy->control_job);sy->loader_lock=1;cb(&ticket);
 assert(sy->pending_strength_delta==-10&&!sy->control_job);sy->loader_lock=0;
 TICK();sy->shutter_phys_sw2=1;cb(&ticket);assert(sy->pending_strength_delta==-10);
 sy->shutter_phys_sw2=0;TICK();assert(st->strength_pct==100);cb(&ticket);assert(st->strength_pct==90);
 st->live_hud_open=1;st->live_hud_row=1;format_live_hud_text(st);char buf[48];uint32_t gen;
 assert(zf_lut_get_live_hud_info(&gen,buf,48)==1);assert(!strcmp(buf,"2/9 STRENGTH: < 90% >"));
 st->live_hud_gen++;assert(zf_lut_get_live_hud_info(&gen,buf,48)==-1);st->live_hud_gen++;
 sy->pending_slot_delta=-11;sy->pending_strength_delta=25;hud_queue_tune_delta(sy,0,-1);
 TICK();cb(&ticket);assert(st->active_slot==21&&st->strength_pct==100&&st->tuning.highlight==-1);
 st->tuning.highlight=0;st->cfg_save_delay=0;st->cache_dirty=1;TICK();cb(&ticket);TICK();cb(&ticket);
 assert(!st->cfg_dirty&&!st->cache_dirty);
 }
 assert(loads==3&&bakes==1&&!fits&&saves==2&&cached==2);
 st->lv_mode=0;st->owned_buf_ptr=NULL;fail_load=1;sy->pending_strength_delta=-10;TICK();cb(&ticket);
 assert(st->strength_pct==100&&loads==4);
 st->owned_buf_ptr=(uint8_t*)st;st->cube_buf_slot=st->active_slot;sy->pending_strength_delta=-10;
 TICK();cb(&ticket);assert(st->strength_pct==90&&fits==1);
 static unsigned char color[3][720*480*2],alpha[3][720*480];
 ZfLiveHudOsdState h={0};ZfLiveHudDraw d={.visible=1,.gen=3,.text="2/9 STRENGTH: < 90% >"};
 for(int i=0;i<60;i++){
 int k=i%3; ZfOsdBadgeSurface x={color[k],alpha[k],1440,720,480};
 unsigned off=370*720+148;memset(alpha[k],0,sizeof(alpha[k]));
 hud_paint_one(&h,&x,&d,(uintptr_t)x.alpha);assert(alpha[k][off]==221);
 d.visible=0;alpha[k][off+2]=77;hud_paint_one(&h,&x,&d,(uintptr_t)x.alpha);
 assert(alpha[k][off]==0&&alpha[k][off+419]==0&&alpha[k][off+2]==77);d.visible=1;
 }
 puts("PASS queue, retry, contention, shutter, controls, HUD and saves");
}
'''
import subprocess, tempfile
with tempfile.TemporaryDirectory() as d:
 src=Path(d)/'test.c'
 exe=Path(d)/'test'
 src.write_text(c)
 subprocess.run(['clang','-std=c11','-O1','-fsanitize=undefined','-fno-sanitize-recover=all','-Iplugin','-Iinclude','-I../src',str(src),'../src/z8_lut_control.c','-o',str(exe)],check=True)
 subprocess.run([str(exe)],check=True)
