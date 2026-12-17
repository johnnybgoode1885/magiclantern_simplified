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
static int halation,hdmi_code,monochrome,bypass,load_request,applied,settling,
           restore_state,enabled=1,applied_mode=MOVIE,shortcut_ready=READY,draw,mode=MOVIE;
static unsigned tick;
static const char *status;
#define get_ms_clock() tick
#define zebra_should_run() draw
#define panel_matches(m) 1
#define active(report) mode
#define NotifyBox(...) abort()
#include "../halo_lcd.h"
static void step(void) {tick+=160;halo_update();}
static void edge(int x) {
    for(int y=0;y<506;y++) for(int i=0;i<464;i++)
        frame[y*464+i]=i*2<x?0x30803080:0xeb80eb80;
}
int main(void) {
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
    halation=0;step();assert(!halo);
    assert(lcd[k-1]==0xff123456 && lcd[k-3]==0xff987654);
    lcd[k-1]=lcd[k-3]=0;
    for(int i=0;i<960*540;i++) assert(!lcd[i]);
    puts("Halation edge, motion, bypass and LCD ownership passed");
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
static __attribute__((noreturn)) void finish(int code) {
    register int result asm("r0")=code,call asm("r7")=1;
    asm volatile("svc 0"::"r"(result),"r"(call):"memory");
    __builtin_unreachable();
}
void abort(void) {finish(255);}
void __assert_func(const char *file,int line,const char *func,const char *expr) {finish(line);}
void _start(void) {finish(main());}
#endif
