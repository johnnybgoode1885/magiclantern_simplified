#ifndef WIDE_FILE_H
#define WIDE_FILE_H
#include <stdint.h>
/* Experimental offline packet format. After verified encoder completion only.
 * Payload starts at byte zero. The existing trailing page carries the footer.
 * Supply CRC32 from a trusted producer. No scan of the payload here. */
static inline void wf_put(uint8_t *p,uint32_t x)
{
    for(unsigned i=0;i<4;i++) p[i]=(uint8_t)(x>>(8*i));
}
static inline uint32_t wf_crc(const uint8_t *p,uint32_t n)
{
    uint32_t x=~0u;
    while(n--){
        x^=*p++;
        for(unsigned j=0;j<8;j++) x=(x>>1)^(0xedb88320u & (0u-(x&1)));
    }
    return ~x;
}
/* Global chunk ordinal across all writers. Caller assigns once at open. */
static inline int wf_open(uint8_t *p,uint32_t capacity,uint64_t clip,uint32_t ordinal)
{
    if(!p || capacity<4096 || !clip) return 0;
    for(unsigned i=0;i<4096;i++) p[i]=0;
    wf_put(p,0x31464a57);
    wf_put(p+4,ordinal);
    wf_put(p+8,clip);
    wf_put(p+12,clip>>32);
    wf_put(p+16,wf_crc(p,16));
    return 1;
}
static inline uint32_t wf_seal(uint8_t *p,uint32_t capacity,uint32_t n,
    uint32_t crc,uint64_t clip,uint32_t seq,uint64_t tick_us,
    uint32_t w,uint32_t h,uint32_t factor,uint32_t cfa,unsigned scan)
{
    if(!p || n<4 || n>0x1000000 || !clip || !factor || factor>4 ||
       cfa>4 || w<16 || w>8192 || w%16 || h<16 || h>8192 || h%8) return 0;
    uint32_t total=((n+4095)&~4095u)+4096;
    if(total>capacity || scan>1) return 0;
    if(!scan && (p[0]!=255 || p[1]!=216 || p[n-2]!=255 || p[n-1]!=217)) return 0;
    for(uint32_t i=n;i<total;i++) p[i]=0;
    uint8_t *f=p+total-64;
    const uint32_t fields[]={scan?0x31534a57:0x31424a57,64,clip,clip>>32,seq,tick_us,tick_us>>32,
                             w,h,factor,cfa,n,total,crc,25};
    for(unsigned i=0;i<15;i++) wf_put(f+i*4,fields[i]);
    wf_put(f+60,wf_crc(f,60));
    return total;
}
static inline uint32_t wf_finish(uint8_t *p,uint32_t capacity,uint32_t n,
    uint32_t crc,uint64_t clip,uint32_t seq,uint64_t tick_us,
    uint32_t w,uint32_t h,uint32_t factor,uint32_t cfa)
{
    return wf_seal(p,capacity,n,crc,clip,seq,tick_us,w,h,factor,cfa,0);
}
/* WJS1: exact, byte-stuffed entropy scan, no restart markers or EOI.
 * Requires verified 422 tables and endpoint. No payload read or shift. */
static inline uint32_t wf_scan(uint8_t *p,uint32_t capacity,uint32_t n,
    uint32_t crc,uint64_t clip,uint32_t seq,uint64_t tick_us,
    uint32_t w,uint32_t h,uint32_t factor,uint32_t cfa)
{
    return wf_seal(p,capacity,n,crc,clip,seq,tick_us,w,h,factor,cfa,1);
}
#endif
