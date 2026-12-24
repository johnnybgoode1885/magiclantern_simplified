/* Synthetic FHD source, WinSys lock and shared LCD. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <stdio.h>
static uint32_t frame[464*506],lcd[960*540];
static uint32_t marv[]={0x5652414d,0x03911d00,0,0x05040100,960,540};
static uint32_t descriptor[32]={
    [0]=0x43414d49,[1]=0x07000001,[3]=13,[21]=0x41678800,
    [23]=0x08040200,[27]=0x3c934
};
#define RD(x) descriptor[((x)-0x3c8e4)/4]
#define HALO_SURFACE() marv
#define HALO_LCD(m) lcd
#define HALO_INPUT(p) frame
#define IS_ML_PTR(m) 1
struct semaphore {int busy;} lock,*winsys_sem=&lock;
static int take_semaphore(struct semaphore *s,int timeout) {
    assert(timeout==10);
    if(s->busy) return 1;
    s->busy=1;
    return 0;
}
static void give_semaphore(struct semaphore *s) {assert(s->busy);s->busy=0;}
uint32_t ml_refresh_display_needed;
enum {IDLE,READY,MOVIE};
static int burn_busy,motion_kind,motion_wear=3,halation,grain,hdmi_code,monochrome,bypass,load_request,applied,settling,
           restore_state,enabled=1,applied_mode=MOVIE,shortcut_ready=READY,draw,mode=MOVIE;
static unsigned tick;
static const char *status;
#define get_ms_clock() tick
#define zebra_should_run() draw
#define panel_matches(m) 1
#define active(report) mode
#define NotifyBox(...) abort()
#define ABS(a) ((a)<0?-(a):(a))
static int lcd_only=1,files_ready;
static struct {int gray;} own;
#define view(report) mode
#include "../halo_lcd.h"
static void step(void) {tick+=160;halo_update();}
/* The blur divides by a reciprocal; compare with plain division. */
static uint8_t blur_in[HCELLS],blur_tmp[HCELLS],blur_out[HCELLS],blur_ref[HCELLS];
static void blur_reference(int radius) {
    int width=2*radius+1;
    for(int y=0;y<HHEIGHT;y++) for(int x=0;x<HWIDTH;x++) {
        int sum=0;
        for(int k=-radius;k<=radius;k++) {
            int c=x+k<0?0:x+k>=HWIDTH?HWIDTH-1:x+k;
            sum+=blur_in[y*HWIDTH+c];
        }
        blur_tmp[y*HWIDTH+x]=(sum+radius)/width;
    }
    for(int x=0;x<HWIDTH;x++) for(int y=0;y<HHEIGHT;y++) {
        int sum=0;
        for(int k=-radius;k<=radius;k++) {
            int r=y+k<0?0:y+k>=HHEIGHT?HHEIGHT-1:y+k;
            sum+=blur_tmp[r*HWIDTH+x];
        }
        blur_ref[y*HWIDTH+x]=(sum+radius)/width;
    }
}
static void check_blur(void) {
    unsigned seed=12345;
    for(int radius=1;radius<=7;radius++) {
        unsigned width=2*radius+1,reciprocal=(65536u+width-1)/width;
        for(unsigned x=0;x<256*width;x++) assert(((x*reciprocal)>>16)==x/width);
        for(int pattern=0;pattern<3;pattern++) {
            for(int i=0;i<HCELLS;i++) {
                seed=seed*1103515245u+12345u;
                blur_in[i]=pattern==0?255:pattern==1?(seed>>16)&255:(i%HWIDTH<HWIDTH/2?0:255);
            }
            blur_reference(radius);
            halo_blur(blur_in,blur_tmp,blur_out,radius);
            assert(!memcmp(blur_out,blur_ref,HCELLS));
        }
    }
}
static void edge(int x) {
    for(int y=0;y<506;y++) for(int i=0;i<464;i++)
        frame[y*464+i]=i*2<x?0x30803080:0xeb80eb80;
}
int main(void) {
    check_blur();
    edge(400);
    step();assert(!halo);
    halation=1;draw=1;step();assert(!halo && status);
    draw=0;descriptor[21]=1;step();assert(!halo);
    descriptor[21]=0x41678800;
    int k=200*960+30+400;
    lcd[k-1]=0xff123456;
    marv[4]=959;step();assert(!lcd[k-2]);
    marv[4]=960;step();
    assert(halo->visible && ml_refresh_display_needed && lcd[k-1]==0xff123456);
    unsigned low=lcd[k-2]>>24;
    assert(low && !lcd[k] && !lcd[k-40] && lcd[k-12] && !lcd[17*960+420]);
    halation=3;step();assert((lcd[k-2]>>24)>low && (lcd[k-2]>>16&255)==255);
    lcd[k-3]=0xff987654;
    edge(600);step();assert(!lcd[k-2] && lcd[k+198] && lcd[k-3]==0xff987654);
    lock.busy=1;bypass=1;step();assert(halo->visible);
    lock.busy=0;step();assert(!halo->visible && !lcd[k+198]);
    bypass=0;step();assert(halo->visible);
    mode=0;step();assert(!halo->visible);
    mode=MOVIE;edge(0);step();assert(!halo->visible);
    edge(600);step();assert(halo->visible);
    monochrome=1;step();assert(!halo->visible);
    monochrome=0;
    /* With looks in the tables, the panel state does not matter. */
    lcd_only=0;applied=-1;step();assert(!halo->visible);
    files_ready=1;step();assert(halo->visible && (lcd[k+198]&0xffff)!=0xffff);
    own.gray=1;step();assert((lcd[k+198]&0xffffff)==0xffffff && lcd[k-3]==0xff987654);
    own.gray=0;step();assert((lcd[k+198]&0xffff)!=0xffff);
    own.gray=1;step();mode=0;step();assert(!halo->visible && !lcd[k+198]);mode=MOVIE;
    halation=0;step();assert(!halo);
    assert(lcd[k-1]==0xff123456 && lcd[k-3]==0xff987654);
    lcd[k-1]=lcd[k-3]=0;
    for(int i=0;i<960*540;i++) assert(!lcd[i]);
    /* Grain: right strength for the tone, clean black and white, leaves other pixels alone,
     * takes over from and gives way to the glow, and goes without a trace. */
    own.gray=0;files_ready=1;grain=10;ml_refresh_display_needed=0;
    for(int tone=0;tone<3;tone++) {
        uint32_t v=tone==0?128:tone==1?2:253;
        for(int i=0;i<464*506;i++) frame[i]=v<<24|0x800000|v<<8|0x80;
        lcd[k-1]=0xff123456;for(int n=0;n<9;n++) step();
        int64_t sum=0,sq=0;int count=0,most=0;
        for(int y=0;y<504;y++) for(int x=0;x<900;x++) {
            uint32_t p=lcd[(18+y)*960+30+x];
            if(p==0xff123456) continue;
            assert((p&0xffffff)==0xffffff || !(p&0xffffff));
            int a=p>>24,d=(p&0xffffff)?a*(255-(int)v):-a*(int)v;     /* level change, 1/255 */
            sum+=d;sq+=(int64_t)d*d/256;count++;if(ABS(d)>most) most=ABS(d);
        }
        assert(lcd[k-1]==0xff123456);
        long var=(long)(sq*256/count),mean=(long)(sum/count);
#ifndef ARM_REPLAY
        printf("Grain 10 on level %d: noise %ld/100 of a level, mean %ld/100\n",(int)v,(long)root((unsigned)(var/7))*265/255,mean*100/255);
#endif
        if(!tone) assert(root((unsigned)var)/255>=2 && root((unsigned)var)/255<=5 && ABS(mean)<255/2);
        else assert(most<255*4);
    }
    halation=3;edge(600);step();step();step();step();step();assert((lcd[k+198]>>16&255)==255 && lcd[k-100]!=lcd[k-104]);
    grain=0;halation=1;for(int n=0;n<5;n++) step();assert(!lcd[k-100] && lcd[k+198]);
    grain=GRAIN_MAX;for(int n=0;n<5;n++) step();
    halation=0;grain=0;step();assert(!halo && lcd[k-1]==0xff123456);lcd[k-1]=0;
    for(int i=0;i<960*540;i++) assert(!lcd[i]);
    /* Film and tape faults: 4:3 gate, Canon's pixels untouched, a new picture each time, no trace after. */
    for(motion_kind=1;motion_kind<MOTIONS;motion_kind++) {
        for(int i=0;i<464*506;i++) frame[i]=0x80808080;
        lcd[k-1]=0xff123456;motion_wear=10;
        int moved=0,dirt=0,bands=0;
        for(int n=0;n<200;n++) {
            unsigned sum=0,heavy=0;
            step();
            for(int y=0;y<504;y+=2) for(int x=0;x<900;x+=2) {
                uint32_t p=lcd[(18+y)*960+30+x];
                sum=sum*31+p;
                if(x>=114 && x<786 && (p>>24)>95 && p!=0xff123456) heavy++;
            }
            static unsigned last;moved+=sum!=last;last=sum;dirt+=heavy;bands+=heavy>900;
            assert(lcd[k-1]==0xff123456);
        }
        assert(moved==200 && dirt);
        int narrow=motion_kind==MOTION_8 || motion_kind==MOTION_VHS;
        assert((lcd[270*960+30+50]==0xff000000)==narrow && lcd[270*960+30+450]!=0xff000000);
#ifndef ARM_REPLAY
        printf("Motion %d: %d heavy tiles a picture, %d of 200 with a tracking band or long marks\n",motion_kind,dirt/200,bands);
#endif
        mode=0;step();assert(!halo->visible && lcd[k-1]==0xff123456);mode=MOVIE;lcd[k-1]=0;
        for(int i=0;i<960*540;i++) assert(!lcd[i]);
    }
    motion_kind=1;step();step();assert(halo && halo->visible);
    burn_busy=1;step();assert(!halo->visible);burn_busy=0;step();assert(halo->visible);
    motion_kind=0;step();assert(!halo);
    puts("Halation edge, motion, bypass and LCD ownership passed, with grain");
    return 0;
}

#ifdef ARM_REPLAY
/* Freestanding qemu-arm shim for the single optional workspace. */
static struct halo_map workspace;
void *malloc(size_t n) {return n==sizeof(workspace)?&workspace:NULL;}
void free(void *p) {assert(p==&workspace);}
void *memset(void *p,int v,size_t n) {
    for(size_t i=0;i<n;i++) ((unsigned char*)p)[i]=v;
    return p;
}
int puts(const char *message) {return 0;}
int memcmp(const void *a,const void *b,size_t n) {
    for(size_t i=0;i<n;i++) {
        int d=((const unsigned char*)a)[i]-((const unsigned char*)b)[i];
        if(d) return d;
    }
    return 0;
}
static __attribute__((noreturn)) void finish(int code) {
    register int result asm("r0")=code,call asm("r7")=1;
    asm volatile("svc 0"::"r"(result),"r"(call):"memory");
    __builtin_unreachable();
}
void abort(void) {finish(255);}
void __assert_func(const char *file,int line,const char *func,const char *expr) {finish(line);}
void _start(void) {finish(main());}
#endif
