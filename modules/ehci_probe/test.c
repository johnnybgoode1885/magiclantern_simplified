#include <assert.h>
#include <stdint.h>
#include <stdio.h>
static unsigned n,cap,gate;
static uint32_t mock(uint32_t a) {
    switch(a) {
    case 0xfe3e02dc:return 0xd2032802;
    case 0xfe4cbbe8:return 0x4604b510;
    case 0x9890:return gate;
    case 0xf990:case 0x9878:return 1;
    case 0xd6002000:assert(n==0);n++;return cap;
    case 0xd6002004:assert(n==1);n++;return 0x11;
    case 0xd6002008:assert(n==2);n++;return 6;
    default:assert(0);return 0;
    }
}
#define READ_WORD(a) mock(a)
#include "ehci.c"
int main(void){
    unsigned cases[]={0,0xffffffff,0x01000008,0x01000011,0x01000110,0x01000010,0x01100020};
    uint32_t r[4];
    rawprobe_run(r);assert(n==0 && r[0]==0x45480000);
    gate=2;
    for(unsigned i=0;i<7;i++){
        n=used=0;cap=cases[i];rawprobe_run(r);
        assert(n==(i<5?1:3) && r[0]==0x45480000+n && r[1]==cap);
        assert(r[2]==(n==3?0x11:0) && r[3]==(n==3?6:0));
        rawprobe_run(r);assert(r[0]==0x45480000);
    }
    puts("PASS: gate, conditional reads, no repeats");
}
