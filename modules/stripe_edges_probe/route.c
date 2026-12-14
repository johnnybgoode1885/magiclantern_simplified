/* 5D4 1.3.3 idle 4K25 MJPEG. Only read observed RAM addresses.
 * No camera writes, asynchronous work, MMIO, or frame control. */
#include "dryos.h"
#include "propvalues.h"
#ifndef READ_WORD
#define READ_WORD(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#endif
#define W(a) READ_WORD(a)
#define A 0x050ffd88u
#define B 0x36e5f588u
#define STEP 0x880e00u
#define TAG 0x45440000u
const uint32_t rawprobe_abi=1;
enum { LINES=12, WORDS=LINES*4*32, PAGES=WORDS/3 };
static uint32_t samples[2][WORDS];
static unsigned count,cursor,slot[2],stamp[2];

static unsigned check(unsigned *source)
{
    if(!lv || !is_movie_mode() || RECORDING_STATE ||
       video_mode_resolution!=3 || video_mode_fps!=25)return 1;
    if(W(0xfe0f5158)!=0x7bc8 || W(0xfe125530)!=0xb7b0 ||
       W(0xfedd9f48)!=0xfef271ca || W(0xfe159ee0)!=0x20008)return 2;
    if(W(0x9fe8)!=0x40d6c000 || W(0x41ac14b8)!=0xd6c000 ||
       W(0x50bc)!=7 || W(0x7bc8)!=0x6aac24 || W(0xb7b0) ||
       W(0x6aac38)!=0x6aacf4 || W(0xb7b4)!=0x6aacf4 ||
       W(0x6aacf4)!=0xfef271ca || W(0x6aad20)!=0x406ab0a0 ||
       W(0x406ab0a0)!=0x406ab180 || W(0x406ab1ac))return 3;
    unsigned base=0x40d6c000;
    if((W(0x41ac33fc)&0x90)!=0x90 || W(0x41ac3400)!=1 ||
       W(0x41ad6628)!=1 || W(base+0x5944)!=0x102 ||
       W(base+0x5450)!=0x103)return 4;
    unsigned a=W(base+0x58a08);
    if(a!=A && a!=B)return 5;
    for(unsigned i=0;i<2;i++){
        unsigned r=base+0x58a00+i*256, w=base+0x58100+i*256;
        if(W(0x41ac3404+i*8)!=2064 || W(0x41ac3408+i*8)!=2160 ||
           W(0x41ad6648+i*4)!=48+i || W(r+16)!=0x086f1020 || W(r+24) ||
           W(r+8)!=a+STEP*i || W(0x406ab198+i*16)!=(0x40000000|(a+STEP*i)))
            return 6;
        if(W(w+8)!=(a==A?B:A)+STEP*i || W(w+16)!=0x086f1020)return 7;
    }
    *source=a;
    return 0;
}
static unsigned freeze(void)
{
    unsigned a,b,rc=check(&a);
    if(rc)return rc;
    if(count && slot[0]==a)return 8;
    unsigned start=get_ms_clock();
    for(unsigned pass=0;pass<2;pass++){
        unsigned n=0;
        for(unsigned y=90;y<2160;y+=180){
            for(unsigned edge=0;edge<4;edge++){
                unsigned addr=(0x40000000|a)+(edge/2)*STEP+y*4128+(edge%2)*4000;
                for(unsigned j=0;j<32;j++){
                    unsigned v=W(addr+4*j);
                    if(!pass)samples[count][n]=v;
                    else if(samples[count][n]!=v)return 9;
                    n++;
                }
            }
        }
    }
    if(check(&b) || a!=b || (unsigned)(get_ms_clock()-start)>5)return 10;
    stamp[count]=start;
    slot[count++]=a;
    return 0;
}
void rawprobe_run(uint32_t out[4])
{
    memset(out,0,4*sizeof(*out));
    if(count<2){
        unsigned rc=freeze();
        out[0]=TAG|0xffff;
        out[1]=rc;
        out[2]=count?slot[count-1]:0;
        out[3]=count?stamp[count-1]:0;
    }else if(cursor<2*PAGES){
        out[0]=TAG|cursor;
        memcpy(out+1,&samples[cursor/PAGES][3*(cursor%PAGES)],12);
        cursor++;
    }
}
