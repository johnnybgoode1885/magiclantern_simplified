#include <stdint.h>
#ifndef READ_WORD
#define READ_WORD(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#endif
const uint32_t rawprobe_abi=1;
static unsigned used;
void rawprobe_run(uint32_t r[4])
{
    r[0]=0x45480000;
    r[1]=r[2]=r[3]=0;
    if (used || READ_WORD(0xfe3e02dc)!=0xd2032802 || READ_WORD(0xfe4cbbe8)!=0x4604b510 ||
        READ_WORD(0x9890)!=2 || READ_WORD(0x9878)!=1 || READ_WORD(0xf990)!=1) return;
    used=1;
    uint32_t cap=READ_WORD(0xd6002000);
    r[0]=0x45480001;
    r[1]=cap;
    unsigned len=cap & 255;
    if ((cap>>16)!=0x100 && (cap>>16)!=0x110) return;
    if ((cap & 0xff03) || len<0x10 || len>0x40) return;
    r[2]=READ_WORD(0xd6002004);
    r[3]=READ_WORD(0xd6002008);
    r[0]=0x45480003;
}
