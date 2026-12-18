#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi=RAWUSB_PROBE_ABI;
#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
static const unsigned offsets[]={
  0x5470,0x50ec,0x50f0,0x5014,0x5010,0x501c,
  0x75410,0x75414,0x75418,
  0x58b08,0x58a08,0x58d08,0x58408,0x58308,0x58608,
  0x58b10,0x58a10,0x58d10,0x58410,0x58310,0x58610,
  0x58c08,0x26410,0x26408,0x82408,0x82410,
  0x41ac11dc,0x41ac11e0,0x41ac11f4,0x41ac11f8,0x41ac1200,0x41ac1204,
  0x41ac4108,0x41ac410c,0x41ac4110,0x41ad73d8,0x41ad73dc,0x41ad73e0,
  0x41ac40a8,0x41ac40ac,0x41ac40b0,0x41ac40c0,0x41ac40d0,0x41ac40e0
};
#define N (sizeof(offsets)/sizeof(offsets[0]))
static unsigned first[N],last[N],changes[N],page;
void rawprobe_run(uint32_t out[4]){
    unsigned base=WORD(0x9fe8);
    out[0]=out[1]=out[2]=out[3]=0;
    if(page>=N && page<N+1191 && WORD(0x12f64)==0x7e12307c){
        unsigned ptr=0x7e12307c+12*(page-N);
        out[0]=ptr;
        for(unsigned i=0;i<3;i++)out[1+i]=WORD(ptr+4*i);
        page++;
        return;
    }
    if(page>=N || base!=0x40d6c000 || WORD(0x41ac14b8)!=0xd6c000)return;
    if(!page)for(unsigned i=0;i<101;i++){
        if(!lv || RECORDING || lv_movie_select!=2 || video_mode_resolution!=3 ||
           video_mode_fps!=25 || WORD(0x9fe8)!=base)return;
        for(unsigned j=0;j<N;j++){
            unsigned v=WORD(offsets[j]>=0x40000000?offsets[j]:base+offsets[j]);
            if(!i){first[j]=v;changes[j]=0;}
            else if(v!=last[j])changes[j]++;
            last[j]=v;
        }
        if(i<100)msleep(10);
    }
    out[0]=offsets[page];out[1]=first[page];out[2]=last[page];out[3]=changes[page++];
}
