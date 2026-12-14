#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
static unsigned step;
static uint32_t data[4];
#define WORD(a) (*(volatile uint32_t *)(a))
void rawprobe_run(uint32_t r[4])
{
    r[0]=0x4D520000; r[1]=r[2]=r[3]=0;
    if (step==1) {
        step=3; r[0]+=2;
        r[1]=data[0]; r[2]=data[1]; r[3]=data[2];
        return;
    }
    if (step==3) { step=2; r[0]+=3; r[1]=data[3]; return; }
    if (step || lv || RECORDING) { r[1]=1; return; }
    step=2;
    if (WORD(0xFE13933C)!=0x6843b510 || WORD(0xFE13935C)!=0x6843b510 ||
        WORD(0xFE138DB0)!=0x4c5947f0 || WORD(0xFE138F18)!=0x6ccc ||
        WORD(0xFE13957C)!=0x6ccc) { r[1]=2; return; }
    if (!WORD(0x6ccc) || WORD(0x6cd0) || !WORD(0x6cd8)) { r[1]=3; return; }
    int (*open_monitor)(void)=(void*)0xFE13933B;
    int (*read_block)(unsigned,unsigned,unsigned,void*)=(void*)0xFE138DAF;
    int (*close_monitor)(void)=(void*)0xFE13935B;
    r[0]+=1; r[2]=r[3]=0xffffffff;
    r[1]=open_monitor();
    if (!r[1]) {
        r[2]=read_block(0,0,16,data);
        r[3]=close_monitor();
        if (!r[2] && !r[3]) step=1;
    }
}
