#ifndef MENU_TEST
#include "dryos.h"
#include "propvalues.h"
#include "menu.h"
#include "debug.h"
#include "tasks.h"
#include "lens.h"
#include "mem.h"
#include "ml-cbr.h"
#include "../rawusb/rawprobe.h"
#include "../usbplus/remote.h"
#include "config.h"
#include "fio-ml.h"
#include "gui-common.h"
#include "bmp.h"
extern int display_is_on(void);
extern void NotifyBoxHide(void);
const uint32_t rawprobe_abi=RAWUSB_PROBE_ABI;
static int ready(void){
    uint64_t n=0;
    return !RECORDING && lv && !lv_paused && !sensor_cleaning && !ml_shutdown_requested &&
        !lens_info.job_state && !get_halfshutter_pressed() && is_movie_mode() &&
        lv_movie_select==2 && !gui_menu_shown() && !gui_state && !video_mode_resolution &&
        video_mode_fps==25 && shamem_read(0xd0026410u)==0x04f00f5e &&
        get_shooting_card()==get_card(CARD_B) && get_card_free_bytes(get_card(CARD_B),&n) && n>8ull*1024*1024*1024;
}
static int key(void){
    /* Dispatch within ML only. Never send a key to Canon. */
    struct event e={.param=0x1e};
    return handle_module_keys(&e)==0;
}
static struct remote_raw status(void){
    struct remote_raw r={.action=REMOTE_STATUS};
    ml_notify_cbr(REMOTE_RAW_EVENT,&r);
    return r;
}
#endif
#include "plan.h"
#ifdef SD_WAIT_PROFILE
#include "../sd_wait_probe/transfer.h"
#endif
#ifndef WRITE_POLICY
#define WRITE_POLICY 1
#endif
#if WRITE_POLICY < 0 || WRITE_POLICY > 2
#error Invalid write policy
#endif
#if FORMAT != 1 && FORMAT != 2 && FORMAT != 6
#error Custom tables suspended pending hardware diagnosis
#endif
#ifndef WARM
#define WARM 0
#endif
#if defined(EXTRA_RAW_BUFFER) && (EXTRA_RAW_BUFFER < 0 || EXTRA_RAW_BUFFER > 4)
#error Invalid extra RAW buffer mode
#endif
#if defined(RAW_STANDBY) && (RAW_STANDBY < 0 || RAW_STANDBY > 1)
#error Invalid RAW standby selection
#endif
static const struct setting {const char *g,*e;int value,max;} settings[]={
 {0,"raw.5d4.lj_area",AREA,3},{0,"raw.5d4.lossless",FORMAT,6},
 {"RAW video","RAW card",1,1},{"RAW video","Sound",SOUND,1},
 {"RAW video","Verify LJ92",1,1},{"RAW video","Log settings",1,1},
 {"RAW video","RAW histogram",METER,13},{"RAW video","Adaptive writes",WRITE_POLICY,2},
 {"RAW video","Pre trigger",TRIGGER,3},{"RAW video","Pre-record",PRE,4},
 {"Take controls","Stop on loss",LOSS,3},{"Take controls","Take timer",PRE?0:TIMER,8},
 {"Clip timing","Lens timeline",1,1},{"Audio monitor","Peak meter",SOUND,1},
#ifdef EXTRA_RAW_BUFFER
 {"RAW video","Extra RAW buffer",EXTRA_RAW_BUFFER,4},
#endif
#ifdef RAW_STANDBY
 {"RAW video","RAW standby",RAW_STANDBY,1},
#endif
#ifdef SD_WAIT_PROFILE
 {"RAW video","Profile LJ92",1,1},{"RAW video","Profile batch",SD_WAIT_PROFILE,4},
#endif
#if WARM
 {0,"raw.5d4.prewrite2",1,1}
#endif
};
enum { N=sizeof(settings)/sizeof(settings[0]) };
static int get(int i){
 const struct setting *s=&settings[i];
 return s->g?menu_get_value_from_script(s->g,s->e):get_config_var(s->e);
}
static int put(int i,int v){
 const struct setting *s=&settings[i];
 int ok=s->g?menu_set_value_from_script(s->g,s->e,v):set_config_var(s->e,v);
 return ok && get(i)==v;
}
static int done,old[N];
static uint32_t restore_pending;
#define RESTORE_DEFERRED (1u<<31)
static int idle(struct remote_raw r){return r.accepted && !r.busy && !r.pending;}
/* Never replay a key or write settings while the recorder owns them.
 * A later invocation can only finish cleanup of this one-shot probe. */
static void restore_settings(uint32_t out[4]){
 for(int t=0;t<50 && (!idle(status()) || RECORDING);t++)msleep(100);
 for(int i=N-1;i>=0;i--){
  if(!(restore_pending&(1u<<i)))continue;
  if(!idle(status()) || RECORDING)break;
  int value=get(i);
  if(value==old[i] || (value==settings[i].value && put(i,old[i])))
   restore_pending&=~(1u<<i);
 }
 out[3]=((1u<<N)-1)&~restore_pending;
 if(restore_pending)out[0]|=RESTORE_DEFERRED;
 out[2]|=status().format;
}
/* Read-only follow-up pages after restoration. Count nonempty samples
 * from every other column. Last counter measures the lower result strip. */
#include "red.h"
static unsigned pages;
static void sample_osd(uint32_t out[4]){
 if(++pages>=101){return;}
 if(pages>4){
    unsigned i=pages-5;
    if(i<32){if(i<nr)for(int k=0;k<4;k++)out[k]=samples[i][k];return;}
#ifndef MENU_TEST
    if (i==34 || i==35){
        static struct menu_display_info info;
        static char line[32];
        if(i==34){
            const char *v=menu_get_str_value_from_script("Movie","RAW video",&info);
            if(v && info.rinfo)snprintf(line,sizeof line,"%s",info.rinfo);
        }
        memcpy(out,line+16*(i-34),16);
        return;
    }
    const unsigned char *idx=bmp_vram();
    if(!idx || hdmi_code || gui_menu_shown() || !display_is_on())return;
    struct semaphore *sem=winsys_sem;
    if(!sem || take_semaphore(sem,10))return;
    struct surface5d4 *a=rgb_vram_info;
    if(a && a->width==960 && a->height==540 && a->bitmap){
      unsigned *q=a->bitmap+30*960+120;
      unsigned red=indexed2rgb(8),white=indexed2rgb(1),black=indexed2rgb(2);
      out[0]=1u<<31;
      for(unsigned y=412;y<444;y++)for(unsigned x=40;x<720;x+=2){
        unsigned px=q[y*960+x];
        out[0]+=idx[y*960+x]!=0;
        out[1]+=px==red;
        out[2]+=px==white;
        out[3]+=px==black;
      }
    }
    give_semaphore(sem);
#endif
    return;
 }
 if(pages==4){
#ifndef MENU_TEST
   static struct menu_display_info info;
   const char *v=menu_get_str_value_from_script("Take controls","Video writes",&info);
   if(v) snprintf((char *)out,16,"%s",v);
#else
   out[0]=55;
#endif
   return;
 }
 capture_red();
 const unsigned char *p=bmp_vram();
 if(!p || !display_is_on() || hdmi_code || gui_menu_shown()) {out[0]=~0u;return;}
 for(int y=16;y<128;y++)for(int x=40;x<720;x+=2){
   unsigned c=p[y*BMPPITCH+x];
   if(c)out[y<40?0:y<64?1:2]++;

 }
 for(int y=414;y<438;y++)for(int x=40;x<720;x+=2)if(p[y*BMPPITCH+x])out[3]++;
}
void rawprobe_run(uint32_t out[4]){
 memset(out,0,16);
 if(restore_pending){restore_settings(out);return;}
#ifdef SD_WAIT_PROFILE
 if(done){sd_page(out);return;}
#endif
 if(done){if(ready() && idle(status()))sample_osd(out);else out[0]=~0u;return;}
 if(!ready())return;
 done=1;
 struct remote_raw r=status();
 if(!idle(r)||!r.enabled||r.format!=1)return;
 if(FORMAT==6 && (unsigned)menu_get_value_from_script("RAW video","Huffman advice")>1)return;
 out[0]=1;
 for(int i=0;i<N;i++){
  old[i]=get(i);out[1]=i;
  if(old[i]<0||old[i]>settings[i].max||settings[i].value<0||settings[i].value>settings[i].max)return;
 }
 if(old[1]!=1||FORMAT<1)return;
 out[0]=2;
 for(int i=0;i<N;i++){out[1]=i;restore_pending|=1u<<i;if(!put(i,settings[i].value))goto restore;}
 r=status();
 if(!idle(r)||!ready()||r.format!=FORMAT||!r.enabled||r.sound!=SOUND)goto restore;
 out[0]=3;
#ifndef MENU_TEST
 if(DIAG){struct remote_raw d={.action=0x53454300u+DIAG};ml_notify_cbr(REMOTE_RAW_EVENT,&d);if(!d.accepted)goto restore;}
#endif
 if(!key())goto restore;
 out[0]=4;
 unsigned peak=0, inks=0;
 for(int t=0;t<STOP_AT+600;t++){
  msleep(100);r=status();
#ifdef SD_WAIT_PROFILE
  sd_sample(get_ms_clock());
#endif
  if(!r.accepted)goto restore;
  if(idle(r))break;
  if(r.busy && r.pending && RECORDING_RAW && !RECORDING_H264){
   /* Sample the ML bitmap while the recorder owns the overlay. */
   if(t>=10 && !(t&3)){
    capture_red();
    const unsigned char *p=bmp_vram();
    out[2]|= (!display_is_on()?256u:512u) | (hdmi_code?1024u:2048u) |
             (gui_menu_shown()?4096u:8192u) | (!p?16384u:32768u);
    unsigned n=0;
    if(p)for(int y=0;y<27;y++)for(int x=0;x<48;x++){
     unsigned c=METER>=11?p[(136+9*y)*BMPPITCH+8+13*x]:p[(70+2*y)*BMPPITCH+40+2*x];
     if(c){n++; if(c<=12)inks|=1u<<(c-1);}
    }
    if(n>peak)peak=n;
   }
   out[1]=t|(peak<<9)|(inks<<20);
#if defined(HIDE_NOTICE) && HIDE_NOTICE
   if(t==12) NotifyBoxHide();
#endif
   if(TRIGGER && out[0]==4 && t>=STOP_AT){out[0]=7;if(!key())goto restore;}
   else if(TRIGGER && out[0]==7 && t>=STOP_AT+25){out[0]=8;if(!key())goto restore;}
   else if(!TRIGGER && PRE && t>=ARM_AT && out[0]==4){out[0]=5;if(!key())goto restore;}
   else if(((PRE && out[0]==5 && t>=STOP_AT)||(!PRE && t>=STOP_AT)) && out[0]!=6){
    out[0]=6;if(!key())goto restore;
   }
  }
 }
restore:
 restore_settings(out);
}
