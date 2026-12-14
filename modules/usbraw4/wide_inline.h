/* Offline geometry model only. No MMIO and no live capture adapter.
 * Match the 11-word DIGIC 6 geometry ABI. Keep independent of wide_ring's
 * linear-cursor checks: a rewind is not a valid linear transfer. */
#ifndef USBRAW4_WIDE_INLINE_H
#define USBRAW4_WIDE_INLINE_H
#include "wide14.h"
/* 6992 is an observed zoom wire width, not proof of 6720 image pixels.
 * Left, top and bottom margins remain hypotheses. 4960 is the old control. */
enum { M2_GUARD=4096 };
struct m2_format { unsigned wire, left, width, height; };
static const struct m2_format m2_formats[] = {
    {5680,448,4960,2616},
    {6992,144,6720,2160},
    {6992,144,6720,1260},
    {6992,144,6720,1496},
    {6992,144,6720,3780},
    {6992,144,6720,480},
    {6992,144,6720,4480}
};
struct m2_inline {
    uint32_t g[11]; /* off1a,b, off2a,b, off3, xa,xb,ya,yb,xn,yn */
    uint32_t depth, pack, source_bytes, stride, payload, offset;
    uint32_t endpoint, high_water;
};

static inline int m2_inline_plan(unsigned mode, unsigned bits, uint32_t capacity, struct m2_inline *out)
{
    if(!out || (bits!=10 && bits!=12 && bits!=14) || mode>=sizeof(m2_formats)/sizeof(*m2_formats))
        return 0;
    const struct m2_format f=m2_formats[mode];
    unsigned rows=f.height+54;
    /* Allow even an unexpected unpacked linear transfer plus a guard. */
    if(capacity<f.wire*rows*2+M2_GUARD || rows>4096) return 0;
    unsigned left=f.left*bits/8, line=f.wire*bits/8;
    unsigned pitch=f.width*bits/8, right=line-left-pitch;
    /* Four-byte transfer candidate. Prefix is scratch. The next line
     * overwrites the suffix and the last suffix needs actual storage. */
    if((left|right|pitch)&3 || left>pitch || M2_Y+f.height>rows)
        return 0;
    *out=(struct m2_inline){
        {0,0,0u-left,0u-left,0u-right,left,line-left,0,0,1,rows-1},
        bits, ((bits-10)/2)<<4, line*rows, pitch, pitch*f.height,
        pitch*M2_Y, pitch*rows, pitch*rows+right
    };
    return 1;
}

/* Compare all geometry fields in increasing register order (+0C..+28).
 * Matching these words alone cannot prove packing, ordering or completion. */
static inline int m2_inline_matches(unsigned mode, unsigned bits, unsigned selector, unsigned pack,
                                    const uint32_t regs[8])
{
    struct m2_inline plan;
    if(!regs || !m2_inline_plan(mode,bits,UINT32_MAX,&plan) ||
       selector!=16 || pack!=plan.pack) return 0;
    const uint32_t *g=plan.g;
    return regs[0]==((g[10]<<16)|g[9]) && regs[1]==g[6] && regs[2]==g[5] &&
           regs[3]==0 && regs[4]==g[3] && regs[5]==0 && regs[6]==g[2] && regs[7]==g[4];
}
#endif
