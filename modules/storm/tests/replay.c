#include <stdint.h>
#include <stddef.h>
#ifndef ARM_REPLAY
#include <stdio.h>
#endif
#include "../window.h"
static int lv=1, lv_paused, ml_shutdown_requested, RECORDING,video_mode_resolution,video_mode_fps=25;
static int is_movie_mode(void){return 1;}
static int gui_menu_shown(void){return 0;}
static uint32_t tick, moving,shadow,geometry,duration;
static int failure,reserved,mode,number;
static uint32_t get_us_clock(void){return tick;}
static uint32_t shamem_read(unsigned r){return r==0xd0026410?geometry:shadow;}
static int hpcopy_reserve(int *ch){if(failure==1)return 1;*ch=3;reserved++;return 0;}
static int hpcopy_release(int ch){reserved--;return failure==2 || ch!=3;}
static void msleep(unsigned ms){tick+=ms*1000;}
static int xdmac_copy_sync(int,void *,void *,unsigned);
#define USB_STREAM_LIVE() moving
#include "../capture.h"

static uint16_t images[SLOTS][USB_STREAM_BYTES/2];
static int xdmac_copy_sync(int ch,void *dst,void *src,unsigned len) {
    if(ch!=3 || reserved!=1 || len!=USB_STREAM_BYTES ||
       (uintptr_t)src!=(shadow|0x40000000u))return 1;
    uint16_t *p=dst;
    for(unsigned i=0;i<len/2;i++)p[i]=4096+number+(number==12 && mode==0?3000:0);
    tick+=duration;
    if(failure==3) moving=shadow+4;
    if(failure==4) RECORDING=1;
    return failure==5;
}
#define CHECK(x) do {if(!(x))return __LINE__;}while(0)
static int test(void) {
    geometry=USB_STREAM_GEOM;
    tick=0xfffc0000u;
    duration=3000;
    for(mode=0;mode<2;mode++) {
        struct storm_window w={0};
        uint32_t prev=USB_STREAM_B;
        for(number=0;number<=13;number++) {
            uint32_t stamp,cost,base;
            shadow=number%2?USB_STREAM_B:USB_STREAM_A;
            moving=shadow+USB_STREAM_BYTES;
            CHECK(usb_capture_into((uint8_t *)images[w.next],prev,&base,&stamp,&cost));
            CHECK(!reserved && base==shadow && cost==duration);
            int jump=flash(&w,images[w.next]);
            CHECK(jump==(!mode && number==12));
            CHECK(commit_frame(&w,stamp,cost,base,jump||(mode && number==12))==(number==13));
            tick+=40000-cost;prev=base;
        }
        CHECK(w.count==SLOTS && w.trigger==4 && w.marked);
        uint32_t words[128];header(&w,words);
        CHECK(words[0]==0x31545342 && words[4]==6 && words[5]==4);
        for(unsigned k=0;k<6;k++) {
            uint16_t *cell=images[(w.first+k)%SLOTS];
            unsigned expected=4096+8+k+(!mode && k==4?3000:0);
            CHECK(cell[0]==expected && cell[USB_STREAM_BYTES/2-1]==expected);
            CHECK(words[8+3*k]-words[8]==k*40000);
        }
#ifndef ARM_REPLAY
        if(!mode) {
            CHECK(fwrite(words,1,512,stdout)==512);
            for(unsigned i=0;i<SLOTS;i++)
                CHECK(fwrite(images[(w.first+i)%SLOTS],1,USB_STREAM_BYTES,stdout)==USB_STREAM_BYTES);
        }
#endif
        CHECK(commit_frame(&w,0,0,0,1)<0);
    }
    struct storm_window w={0};
    CHECK(commit_frame(&w,100,1,0,0)==0);
    CHECK(commit_frame(&w,100,1,0,1)<0 && w.count==1);
    CHECK(commit_frame(&w,120100,1,0,1)<0 && w.count==1);
    for(failure=1;failure<=11;failure++) {
        RECORDING=0;
        duration=failure==6?35000:3000;
        geometry=failure==7?0:USB_STREAM_GEOM;
        video_mode_fps=failure==8?30:25;
        lv_paused=failure==9;
        shadow=failure==10?42:USB_STREAM_A;
        moving=shadow+USB_STREAM_BYTES;
        uint32_t t=0,b=0,c=0,prev=failure==11?USB_STREAM_A:USB_STREAM_B;
        CHECK(!usb_capture_into((uint8_t *)images[0],prev,&b,&t,&c));
        CHECK(!reserved && !t && !b && !c);
    }
    return 0;
}
#ifdef ARM_REPLAY
void *memset(void *p,int x,size_t n) {for(size_t i=0;i<n;i++) ((unsigned char*)p)[i]=x;return p;}
void _start(void) {
    register int a asm("r0")=test();
    register int n asm("r7")=1;
    asm volatile("svc 0"::"r"(a),"r"(n):"memory");
}
#else
int main(void){return test();}
#endif
