/* 5D4 1.3.3. Poll completed stock MJPEG records, never change Canon state. */
#ifndef JP_MOCK
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
#define GET(a) (*(volatile const uint32_t *)(uintptr_t)(a))
#define BYTE(a) (*(volatile const uint8_t *)(uintptr_t)(a))
#endif
const uint32_t rawprobe_abi=RAWUSB_PROBE_ABI;
#define N 8
#define ROWS (1+3*N)
#define ROOT 0xef28
#define PHYS(x) ((x)&0x3fffffffu)
static uint32_t rows[ROWS][3];
static unsigned row;
static int active(uint32_t c)
{
    return RECORDING_STATE==2 && GET(ROOT)==c && GET(c+0xf1c)==4096 &&
        GET(c+0xf20)==2160 && GET(c+0xf0c)==2500 && GET(c+0xf10)==4 &&
        GET(c+0x314)==1;
}
static uint32_t sample_byte(uint32_t a,uint32_t base,uint32_t limit,uint32_t i)
{
    return BYTE((i<limit?a+i:base+(i-limit))|0x40000000u);
}
static uint32_t hash_range(uint32_t a,uint32_t base,uint32_t limit,uint32_t pos,unsigned n)
{
    uint32_t v=2166136261u;
    for(unsigned i=0;i<n;i++)v=(v^sample_byte(a,base,limit,pos+i))*16777619u;
    return v;
}
static int sample(uint32_t c,uint32_t seq,uint32_t *r)
{
    uint32_t rec=c+0x31c+((seq-1)%10)*296;
    uint32_t event=rec+196,tag=GET(event+4),a=GET(event+12),n=GET(event+20);
    uint32_t base=GET(c+0xf7c+12*(tag&1)),cap=GET(c+0xf78);
    if(!seq || GET(rec+8)!=seq || GET(event) || tag>>31 || n<1024 || n>cap ||
        GET(rec+220)!=((n+1)&~1u) || cap>0x08000000 || (cap&7) ||
        (base&0x80000007) || PHYS(base)<0x04000000 || PHYS(base)>0x38000000-cap ||
        a<base || a-base>=cap || (a&7))return 0;
    uint32_t tail=cap-(a-base),end=n;
    if(n>tail && GET(event+16)!=base)return 0;
    if(!active(c) || GET(c+0xec8)!=seq)return 0;
    while(end>1024 && n-end<7 && sample_byte(a,base,tail,end-1)==0)end--;
    r[0]=seq;r[1]=tag;r[2]=n;r[3]=tail;
    r[4]=hash_range(a,base,tail,0,589);
    r[5]=hash_range(a,base,tail,589,64);
    r[6]=hash_range(a,base,tail,end-64,64);
    r[7]=n-end;
    r[8]=sample_byte(a,base,tail,0)<<24|sample_byte(a,base,tail,1)<<16|
        sample_byte(a,base,tail,end-2)<<8|sample_byte(a,base,tail,end-1);
    return active(c) && GET(c+0xec8)==seq && GET(rec+8)==seq &&
        GET(event+4)==tag && GET(event+12)==a && GET(event+20)==n &&
        GET(c+0xf7c+12*(tag&1))==base && GET(c+0xf78)==cap;
}
static unsigned capture(void)
{
    if(GET(0xfe3b5844)!=ROOT || GET(0xfe3b588c)!=0xfe3b2b17 ||
       GET(0xfe3b5848)!=0xfe3b2c1b)return 1;
    uint32_t c=GET(ROOT);
    if((c&0x80000003) || PHYS(c)<0x10000 || PHYS(c)>0x03ffe000 || !active(c))return 2;
    uint32_t start=get_ms_clock(),prev=GET(c+0xec8);
    unsigned count=0;
    while((uint32_t)get_ms_clock()-start<1600){
        msleep(5);
        if(!active(c))return 3;
        uint32_t seq=GET(c+0xec8);
        if(seq==prev)continue;
        if(seq<prev || seq-prev>25)return 4;
        prev=seq;
        uint32_t obs[9];
        if(!sample(c,seq,obs)){rows[0][2]++;continue;}
        memcpy(rows[1+3*count],obs,sizeof(obs));
        rows[0][1]=++count;
        if(count==N)return 0;
    }
    return 5;
}
void rawprobe_run(uint32_t result[4])
{
    static int done;
    if(!done){done=1;rows[0][0]=capture();}
    result[0]=0x4a420000|row;
    memcpy(result+1,rows[row],sizeof(rows[row]));
    row=(row+1)%ROWS;
}
