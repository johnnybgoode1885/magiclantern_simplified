#ifndef WIDE_LEASES_H
#define WIDE_LEASES_H
#include <stdint.h>

/* Offline only. Caller must establish simultaneous ownership independently.
 * Return whole pages inside the unrounded first-job request at callback +0.
 * Capture and mapped plane each have a trailing guard page. */
struct wl_grant { uint32_t addr, bytes; };
struct wl_side { uint32_t capture, mapped, output, available, spill, extra; };

static inline uint32_t wl_page(uint32_t x) { return (x+4095u)&~4095u; }

static inline int wl_plan(struct wl_side out[2], const struct wl_grant *g,
                          unsigned count, uint32_t request, unsigned w,
                          unsigned h, unsigned wire, unsigned extra)
{
    if (!out || !g || count!=4 || request!=0x3457b90 ||
        !w || w%16 || w>wire || wire>16384 || wire%8 ||
        h<16 || h%8 || h>8192 || extra>8192) return 0;
    uint32_t pair[2][2], used[2]={0};
    for (unsigned i=0;i<count;i++) {
        uint32_t a=g[i].addr, bank=(a>>29)&1;
        if ((a&0xc0000003u)!=0x40000000u || (a&0x3fffffffu)<65536 ||
            g[i].bytes!=wl_page(request) || used[bank]>=2 ||
            ((a+g[i].bytes-1)>>29)!=(a>>29)) return 0;
        for (unsigned j=0;j<i;j++)
            if (a<g[j].addr+g[j].bytes && g[j].addr<a+g[i].bytes) return 0;
        pair[bank][used[bank]++]=a;
    }
    struct wl_side plan[2];
    for (unsigned b=0;b<2;b++) {
        uint32_t a=pair[b][0], s=pair[b][1];
        if (a<s) { uint32_t tmp=a; a=s; s=tmp; }
        unsigned rows=(h/16)*8;
        if (b) rows=h-rows;
        uint32_t r=wl_page(a), t=r+wl_page(2*wire*(h+extra))+4096;
        uint32_t j=t+wl_page(2*w*rows)+4096;
        uint32_t end=(a+request)&~4095u;
        if (j>=end) return 0;
        plan[b]=(struct wl_side){r,t,j,end-j,wl_page(s),
                                ((s+request)&~4095u)-wl_page(s)};
    }
    out[0]=plan[0]; out[1]=plan[1];
    return 1;
}
#endif
