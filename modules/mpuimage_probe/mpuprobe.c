#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define START 0x8fc00u
#define STOP 0x100000u
#define BLOCK 1024u
static uint32_t data[BLOCK/4];
static unsigned addr=START, index_in_block=BLOCK/4, stopped;
#define WORD(a) (*(volatile uint32_t *)(a))
static uint32_t checksum(void)
{
    uint32_t crc=~0u;
    const uint8_t *bytes=(const uint8_t *)data;
    for(unsigned i=0;i<BLOCK;i++) {
        crc^=bytes[i];
        for(unsigned j=0;j<8;j++) crc=(crc>>1) ^ ((crc&1)?0xedb88320u:0u);
    }
    return ~crc;
}
void rawprobe_run(uint32_t r[4])
{
    if (index_in_block<BLOCK/4) {
        for(unsigned i=0;i<4;i++) r[i]=data[index_in_block++];
        return;
    }
    r[0]=0x4D490000; r[1]=r[2]=r[3]=0;
    if (stopped || addr>=STOP || lv || RECORDING) { stopped=1; r[1]=1; return; }
    stopped=1;
    if (WORD(0xFE13933C)!=0x6843b510 || WORD(0xFE13935C)!=0x6843b510 ||
        WORD(0xFE138DB0)!=0x4c5947f0 || WORD(0xFE138F18)!=0x6ccc ||
        WORD(0xFE13957C)!=0x6ccc) { r[1]=2; return; }
    if (!WORD(0x6ccc) || WORD(0x6cd0) || !WORD(0x6cd8)) { r[1]=3; return; }
    int (*open_monitor)(void)=(void*)0xFE13933B;
    int (*read_block)(unsigned,unsigned,unsigned,void*)=(void*)0xFE138DAF;
    int (*close_monitor)(void)=(void*)0xFE13935B;
    r[1]=open_monitor();
    if (r[1]) return;
    r[2]=read_block(0,addr,BLOCK,data);
    r[3]=close_monitor();
    if (r[2] || r[3]) return;
    if (!addr && (data[0]!=0x60000000 || data[1]!=0x0080f8ff ||
                  data[2]!=0xf4a30000 || data[3]!=0x0080f8ff)) { r[1]=4; return; }
    r[0]+=1; r[1]=addr; r[2]=BLOCK; r[3]=checksum();
    addr+=BLOCK;
    index_in_block=0;
    stopped=0;
}
