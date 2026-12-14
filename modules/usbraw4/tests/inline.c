/* Host only. Feed register traces from the CAPT replay on stdin. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../wide_inline.h"
static unsigned char *out;
static unsigned limit, peak;
static void eos_mem_write(unsigned pos, const void *data, unsigned len)
{
    assert(pos<=limit && len<=limit-pos);
    memcpy(out+pos,data,len);
    if(pos+len>peak) peak=pos+len;
}
int main(void)
{
    struct m2_inline p;
    assert(!m2_inline_plan(6,14,UINT32_MAX,&p));
    assert(!m2_inline_plan(1,8,UINT32_MAX,&p));
    unsigned a[16], cases=0;
    while(scanf("%x",a)==1) {
        for(unsigned i=1;i<16;i++) assert(scanf("%x",a+i)==1);
        unsigned mode=a[0], bits=a[1], *r=a+4;
        assert(a[2]==0x40000000 && m2_inline_plan(mode,bits,0x3458000,&p));
        struct m2_format f=m2_formats[mode];
        assert(!m2_inline_plan(mode,bits,f.wire*(f.height+54)*2+4095,&p));
        assert(m2_inline_matches(mode,bits,16,a[3],r));
        assert(!m2_inline_matches(mode,bits,15,a[3],r));
        assert(!m2_inline_matches(mode,bits,16,a[3]^16,r));
        for(int i=0;i<8;i++) {
            r[i]^=1;
            assert(!m2_inline_matches(mode,bits,16,a[3],r));
            r[i]^=1;
        }
        int yn=r[0]>>16,xn=r[0]&65535,yb=r[1]>>16,xb=r[1]&65535,ya=r[2]>>16,xa=r[2]&65535;
        int off1b=r[3],off2b=r[4],off1a=r[5],off2a=r[6],off3=r[7];
        unsigned dst=0, pitch=f.width*bits/8, line=f.wire*bits/8;
        unsigned char *source=malloc(p.source_bytes), *src=source;
        limit=a[15]; peak=0;
        out=malloc(limit+64);
        assert(out && src);
        memset(out,0xab,limit+64);
        uint32_t seed=123;
        for(unsigned i=0;i<p.source_bytes;i++) source[i]=(seed=1664525u*seed+1013904223u)>>24;
#include "engine.inc"
        assert(src==source+p.source_bytes && dst==a[14] && peak==limit);
        assert(a[12]==48*pitch && a[13]==pitch*f.height);
        assert(peak==dst+(f.wire-f.left-f.width)*bits/8);
        for(unsigned y=0;y<f.height+54;y++)
            assert(!memcmp(out+y*pitch,source+y*line+f.left*bits/8,pitch));
        for(unsigned i=0;i<64;i++) assert(out[limit+i]==0xab);
        free(out);free(source);cases++;
    }
    assert(cases==8);
    puts("8 DMA layouts byte exact, suffix guards and register fault checks passed");
}
