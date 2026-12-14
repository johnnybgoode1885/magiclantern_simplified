/* One synchronous panel-only trial, followed by read-only status forever.
 * No direct MMIO stores. No image, gamma, DMA, geometry or recording changes. */
#ifndef REPLAY
#include "dryos.h"
#include "propvalues.h"
#define RD(a) (*(volatile const uint32_t *)(uintptr_t)(a))
#define CALL ((int (*)(uint32_t,uint32_t,const uint32_t*,const uint32_t*,const uint32_t*))0xfe2348a1)
#endif
#include "baseline.h"
const uint32_t rawprobe_abi=1;
static int owner(void) {
    return RD(0xfe2348a0)==0x43f8e92d && RD(0xfe25b0e0)==0xd2121100 &&
        RD(0x3c720)==0x59445247 && RD(0x3c724)==0x02000001 &&
        RD(0x3c728)==0x26a6c && RD(0x3c72c)==2 &&
        RD(0x3c828)==0x26a6c && RD(0x3c82c)==6 &&
        RD(0x3c8ec)==0x26a6c && RD(0x3c8f0)==13 &&
        RD(0x50c4)==38 && RD(0x50c8)==39 &&
        RD(0x3c95c)==0x269fc && RD(0x3c934)==0x5652414d &&
        RD(0x3c944)==928 && RD(0x3c948)==600;
}
static int idle(void){
    return lv && !lv_paused && !RECORDING_STATE && is_movie_mode() &&
        video_mode_resolution==0 && video_mode_fps==25 && gui_state==0 &&
        RD(0x6fc0)==0 && owner();
}
static uint32_t read_index(unsigned i) {
    if(!i) return RD(0xd2121014);
    if(i<17) return RD(0xd2121060+4*(i-1));
    unsigned base=0xd2121100;
    i-=17;
    while(i>=17){base+=512;i-=17;}
    return RD(base+4*i);
}
static int stock(void){
    for(unsigned i=0;i<102;i++) if(read_index(i)!=baseline[i]) return 0;
    return 1;
}
static int set_panel(int mono){
    static const int16_t y[9]={2048,0,0,0,0,0,0,0,0};
    static const int16_t passthrough[9]={4095,0,0,0,4095,0,0,0,4095};
    static const int16_t zero[9]={0};
    static const uint32_t enabled[8]={1,3,0,1,0,0,0,0},off[8]={0};
    const uint32_t a[5]={0,mono?1023:0,(uintptr_t)(mono?y:zero),0,mono?3063:4095};
    const uint32_t b[7]={0,mono?1023:0,(uintptr_t)(mono?passthrough:zero),0,1023,0,1023};
    return CALL(0x26a6c,1,mono?enabled:off,a,b);
}
static unsigned done;
static uint32_t chroma(void){
    uint32_t p=RD(0x3c938),sum=0;
    if(p!=0x41678800 && p!=0x417a4800 && p!=0x418d0800) return 0xffffffff;
    for(int y=0;y<20;y++) for(int x=0;x<40;x++) {
        unsigned pair=RD(p+(20+24*y)*1856+(5+11*x)*4);
        int u=(int)(pair&255)-128,v=(int)(pair>>16&255)-128;
        sum+=(u<0?-u:u)+(v<0?-v:v);
    }
    return sum/16;
}
static unsigned verify(void){
    unsigned n=0;
    uint32_t p=RD(0x3c938);
    for(unsigned i=0;i<60;i++) {
        msleep(10);
        if(!idle()) return 0;
        uint32_t q=RD(0x3c938);
        if(p!=q) {p=q;n=stock()?n+1:0;}
    }
    return n;
}
void rawprobe_run(uint32_t out[4]){
    out[0]=out[1]=out[2]=out[3]=0;
    if(done) {
        if(idle()) {
            out[1]=verify();
            out[2]=chroma();
            out[3]=idle() && stock();
            out[0]=0x504e0002;
        }
        return;
    }
    done=1;
    if(!idle() || !stock() || verify()<5 || !idle() || !stock()) return;
    out[1]=chroma();
    if(out[1]==0xffffffff) return;
    int error=set_panel(1);
    unsigned samples=0;
    for(unsigned i=0;!error && i<100;i++){
        msleep(20);
        if(!idle()) break;
        if(i==50) out[2]=chroma();
        if(RD(0xd2121300)==0x311 && RD(0xd2121308)==2048) samples++;
    }
    /* Always submit the complete stock state even when a stale read still
     * reports stock. Never call the setter on another graph owner's behalf. */
    out[0]=0x504effff;
    if(!lv || !owner()) return;
    int restore=set_panel(0);
    out[3]=verify() | (samples<<16);
    if(!restore && idle() && stock() && (out[3]&65535)>=5)
        out[0]=error?0x504e0003:0x504e0001;
}
