/* Same synthetic UYVY cases on host and freestanding ARM. */
#include <stdint.h>
#include "../grain.h"
#include "../photo_grain.h"
#include "../photo_halo.h"
#define CHECK(c) do { if(!(c)) return __LINE__; } while(0)
enum { STRIDE=PHOTO_PITCH/2 };
static uint32_t frame[STRIDE*(PHOTO_ROWS+1)];
static struct photo_glow g;
static int test(void) {
    uint32_t dark=0x20002000,white=0xff00ff00;
    for(unsigned i=0;i<STRIDE*(PHOTO_ROWS+1);i++) frame[i]=white;
    photo_halation(&g,frame,PHOTO_PITCH,PHOTO_ROWS,3,0);
    for(unsigned i=0;i<STRIDE*(PHOTO_ROWS+1);i++) CHECK(frame[i]==white);
    unsigned last=0;
    for(int level=0;level<=3;level++) {
        for(int y=0;y<131;y++) for(int x=0;x<161;x++)
            frame[y*STRIDE+x]=x<80?white:dark;
        photo_halation(&g,frame,322,131,level,0);
        uint32_t p=frame[65*STRIDE+80];
        CHECK(frame[65*STRIDE+79]==white && frame[65*STRIDE+160]==dark);
        CHECK(frame[65*STRIDE+161]==white && frame[131*STRIDE+80]==white);
        if(!level) CHECK(p==dark);
        else {
            CHECK((int8_t)p<0 && (int8_t)(p>>16)>0);
            CHECK((p>>24)>last && (p>>24)==(p>>8&255));
            CHECK((p>>24)>(frame[65*STRIDE+94]>>24));
        }
        last=p>>24;
    }
    photo_halation(&g,frame,322,131,3,1);
    CHECK((frame[80]&0xff00ff)==(frame[65*STRIDE+80]&0xff00ff));
    uint32_t mono=glow_pair(dark,252,3,1);
    CHECK(!(mono&0xff00ff) && mono>>24>32);
    CHECK((glow_pair(0x207f2080,252,3,0)&0xff00ff)==0x7f0080);
    CHECK((glow_pair(0xff002000,252,3,0)>>24)==255);
    frame[0]=white;frame[1]=dark;
    photo_halation(&g,frame,2,1,3,0);
    CHECK(frame[0]==white && frame[1]==dark);
    return 0;
}
#ifdef ARM_REPLAY
void _start(void) {
    register int status asm("r0")=test();
    register int call asm("r7")=1;
    asm volatile("svc 0"::"r"(status),"r"(call):"memory");
}
#else
int main(void) {return test();}
#endif
