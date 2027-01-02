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
static uint64_t ticks = 1000;
static uint64_t read_cntvct_el0(void){return ticks;}
#define ZFLUT_BASE_CUBE_OFFSET 0x60000u
static _Alignas(64) uint8_t pool[0x96000];
static int inject;
static void queue_edit(ZfPluginState *, uint32_t, int32_t);
static void format_live_hud_text(ZfPluginState *);
static void zf_photo_fx_invalidate_lv_pair(void){}
#define wb_r13_sync_locked(s,a) ((void)0)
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
static void fit_mipu_grade_locked(ZfPluginState *s,const Z8Cube *p,uint8_t *buf,unsigned pct){
 assert(sy0.loader_lock && sy0.control_job==0xffffffffu);
 assert(buf==pool);
 if(inject){
  inject=0; s->live_hud_row=7;queue_edit(s,25,-1);format_live_hud_text(s);
  assert(!strcmp(s->live_hud_text,"8/9 WB R/B: < +3 >"));
  ticks+=370;
 }
 zf_mipu_fit_from_cube_fp(p,pct,&g_mipu_grade,buf+0x5a000);
 assert(g_mipu_grade.flags&1);fits++;
}
static int select_slot_core_locked(ZfPluginState *s,unsigned slot,int recipe){
 assert(sy0.loader_lock && !recipe && slot==s->active_slot);loads++;return fail_load?-1:0;
}

void zf_lut_tuning_format_all(void){}
'''
c+=s[s.index('static int tuning_is_neutral('):s.index('static uint32_t append_signed_tuning(')]
c+=s[s.index('/* R4: signed fields'):s.index('/* Atomically switch active LUT:')]
c+=r'''
#define ZFLUT_ALLOC_BYTES sizeof(pool)
#define ZFLUT_CACHE_OFFSET 0x36000u
#define ZF_BUF_FREE(x) ((void)0)
#define dcache_civac_alias(p,n) ((void)0)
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
static void save_slot_recipe_locked(ZfPluginState *s,unsigned slot){}
static int load_slot_recipe_locked(ZfPluginState *s,const ZfLutSlot *slot){
 s->strength_pct=80;tuning_reset_sliders(&s->tuning);s->tuning_hash=0;return 1;
}
static void mirror_ctl_state(ZfPluginState *s){}
static void zf_close(int fd){}
static int zf_open_ro(const char *p){return fail_load?-1:3;}
static void clear_lv3d_lut_locked(void){}
void zf_isp_mipu_clear(void){}
static void *alloc_zf_buf(unsigned n,uint8_t **buf,unsigned *type){*buf=pool;return pool;}
static int load_cube_text_stream(int fd,Z8Cube *cube,unsigned *bytes,unsigned *lines,int *dec){
 memcpy(cube,pool+ZFLUT_BASE_CUBE_OFFSET,sizeof(*cube));return 0;
}
'''
c+=fn('static inline int lv_mode_needs_mipu_grade')
c+=fn('static int32_t ZF_COLD select_slot_batch_locked')
for t in ['static int ZF_COLD rebake_tuning_locked',
          'static void set_strength_locked','uint32_t __attribute__((noinline)) zf_str_append',
          'uint32_t __attribute__((noinline)) zf_append_u64_dec','static uint32_t hud_append_i32_signed',
          'static void ZF_COLD format_live_hud_text','int zf_lut_get_live_hud_info','static void queue_edit',
          'static int edits_ready']:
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
 st->slots[20].valid=1;st->slots[20].is_cube_text=1;
 st->cntfrq_hz=1000;st->slot_count=21;st->scan_attempted=1;
 Z8Cube *base=(Z8Cube*)(pool+ZFLUT_BASE_CUBE_OFFSET);
 base->grid=33;base->count=33*33*33;
 for(unsigned i=0;i<base->count;i++)
  for(unsigned k=i,j=0;j<3;j++,k/=33)base->rgb[i][j]=(k%33)*65535/32;
 memcpy(pool,base,sizeof(*base));
 for(int m=0;m<4;m++){
  unsigned pre_strength=fits;
  st->owned_buf_ptr=m?pool:NULL;st->cube_buf_slot=10;st->lv_mode=m;
  st->active_slot=10;st->strength_pct=100;st->tuning=(ZfLookTuning){.recipe_mode=1};st->tuning_hash=0;
  st->live_hud_open=1;st->live_hud_row=1;
  queue_edit(st,35,-10);format_live_hud_text(st);char buf[48];uint32_t gen;
  assert(zf_lut_get_live_hud_info(&gen,buf,48)==1);assert(!strcmp(buf,"2/9 STRENGTH: < 90% >"));
  sy->hud_dirty=1;format_live_hud_text(st);assert(st->live_hud_gen==gen*2u);
  st->live_hud_gen++;assert(zf_lut_get_live_hud_info(&gen,buf,48)==-1);st->live_hud_gen++;
  ticks+=199;TICK();assert(!sy->control_job);
  ticks++;sy->still_in_flight=1;TICK();assert(!sy->control_job);
  sy->still_in_flight=0;TICK();assert(sy->control_job);sy->loader_lock=1;cb(&ticket);
  assert(edit_delta(sy->edits,35,9)==-10&&!sy->control_job);sy->loader_lock=0;
  TICK();sy->shutter_phys_sw2=1;cb(&ticket);assert(edit_delta(sy->edits,35,9)==-10);
  sy->shutter_phys_sw2=0;TICK();assert(st->strength_pct==100);cb(&ticket);assert(st->strength_pct==90);
  assert(fits==pre_strength+(m==3));
  unsigned pre_slot=fits;
  queue_edit(st,44,-11);queue_edit(st,35,25);queue_edit(st,0,-1);
  ticks+=200;TICK();cb(&ticket);assert(st->active_slot==21&&st->strength_pct==100&&st->tuning.highlight==-1);
  assert(fits==pre_slot+(m==0||m==3));
  st->cfg_save_delay=0;st->cache_dirty=1;TICK();cb(&ticket);TICK();cb(&ticket);
  assert(!st->cfg_dirty&&!st->cache_dirty);
  assert(loads==1&&saves==(unsigned)m+1&&cached==(unsigned)m+1);
  st->active_slot=10;st->cube_buf_slot=10;st->owned_buf_ptr=pool;st->tuning.wb_rb=-4;st->tuning_hash=zf_tuning_hash(&st->tuning);
  unsigned before=fits;
  for(unsigned i=0;i<8;i++){
   queue_edit(st,25,1);ticks+=55;TICK();assert(!sy->control_job);
  }
  queue_edit(st,35,-10);queue_edit(st,0,1);ticks+=200;TICK();assert(sy->control_job);
  queue_edit(st,30,-1);cb(&ticket);assert(sy->edits&&fits==before);
  ticks+=200;TICK();inject=m==0;cb(&ticket);
  assert(st->strength_pct==90&&st->tuning.wb_rb==4&&st->tuning.wb_gm==-1&&st->tuning.highlight==0);
  assert(fits==before+(m==0||m==3));
  if(!m){
   assert(sy->edits);ticks+=199;TICK();assert(!sy->control_job);
   ticks++;TICK();cb(&ticket);assert(st->tuning.wb_rb==3&&fits==before+2);
  }
  st->cfg_dirty=0;
 }
 assert(bakes==9&&fits==6);
 st->lv_mode=0;st->owned_buf_ptr=NULL;fail_load=1;st->rcp_dirty=0;
 st->strength_pct=100;queue_edit(st,35,-10);ticks+=200;TICK();cb(&ticket);
 assert(st->strength_pct==100&&loads==2&&!st->rcp_dirty&&!st->cfg_dirty);
 queue_edit(st,25,-1);ticks+=200;TICK();cb(&ticket);assert(st->tuning.wb_rb==4&&!st->rcp_dirty);
 st->owned_buf_ptr=pool;st->cube_buf_slot=st->active_slot;queue_edit(st,35,-10);
 ticks+=200;TICK();cb(&ticket);assert(st->strength_pct==90&&fits==7);
 st->tuning.wb_rb=4;queue_edit(st,25,1);queue_edit(st,25,-1);
 assert(edit_delta(sy->edits,25,5)==-1);
 sy->shutter_inh_applied=1;ticks+=250;TICK();assert(!sy->control_job);
 sy->shutter_inh_applied=0;TICK();assert(sy->control_job);cb(&ticket);
 assert(st->tuning.wb_rb==3);
 static _Alignas(64) unsigned char color[3][720*480*2],alpha[3][720*480];
 ZfLiveHudOsdState h={0};ZfLiveHudDraw d={.visible=1,.gen=3,.text="2/9 STRENGTH: < 90% >"};
 for(int i=0;i<60;i++){
 int k=i%3; ZfOsdBadgeSurface x={color[k],alpha[k],1440,720,480};
 unsigned off=370*720+148;memset(alpha[k],0,sizeof(alpha[k]));
 ZfOsdBadgeSurface bad=x;bad.color++;
 hud_paint_one(&h,&bad,&d,(uintptr_t)bad.alpha);assert(alpha[k][off]==0);
 bad=x;bad.astride=719;
 hud_paint_one(&h,&bad,&d,(uintptr_t)bad.alpha);assert(alpha[k][off]==0);
 hud_paint_one(&h,&x,&d,(uintptr_t)x.alpha);assert(alpha[k][off]==221);
 alpha[k][off+15*720+105]=0;
 hud_paint_one(&h,&x,&d,(uintptr_t)x.alpha);assert(alpha[k][off+15*720+105]==221);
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
 subprocess.run(['clang','-std=c11','-O1','-fsanitize=undefined,bounds','-fno-sanitize-recover=all','-Iplugin','-Iinclude','-I../src',str(src),'../src/z8_lut_control.c','plugin/zf_mipu_fit.c','-o',str(exe)],check=True)
 subprocess.run([str(exe)],check=True)
