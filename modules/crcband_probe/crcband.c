#ifndef MOCK_CRC
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
#endif
#include "../usbraw4/wide_crc.h"
const uint32_t rawprobe_abi=RAWUSB_PROBE_ABI;
#define CRC_BYTES (256u*1024)
static unsigned row;
static int stopped;

static int ready(void)
{
    return lv && is_movie_mode() && video_mode_resolution==3 &&
           video_mode_fps==25 && !RECORDING_STATE;
}
static uint32_t __attribute__((noinline)) measure(const struct wcrc_tables *table,
                                                const uint8_t *p,int eight)
{
    return wcrc_update(table,0,p,CRC_BYTES,eight);
}
void rawprobe_run(uint32_t result[4])
{
    unsigned i=row++;
    result[0]=0x43520000u+i;
    result[1]=result[2]=result[3]=0;
    if(stopped || i>=12 || !ready()){ stopped=1; return; }
    struct wcrc_tables *s=malloc(sizeof(*s)+CRC_BYTES);
    if(!s){ stopped=1; return; }
    uint8_t *p=(uint8_t *)(s+1);
    wcrc_init(s);
    for(unsigned j=0;j<CRC_BYTES;j++) p[j]=(uint8_t)(j*17u+(j>>8)+i);
    if(ready()){
        uint32_t start=get_us_clock();
        uint32_t crc=measure(s,p,i&1);
        uint32_t elapsed=get_us_clock()-start;
        result[1]=crc;
        result[2]=elapsed;
        result[3]=(i&1?8u:4u)|((((uintptr_t)p>>30)&1u)<<8);
    }
    free(s);
    if(!ready() || !result[2]){ stopped=1; result[3]=0; }
}
