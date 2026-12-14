#ifndef WIDE_COMPLETE_H
#define WIDE_COMPLETE_H
#include <stdint.h>
/* Offline, non-Log contiguous-destination JPW callbacks only.
 * Copy the six ephemeral event words before returning. Caller separately
 * verifies active generation, both DMA completions, cache and ownership. */
struct wc_expected { uint32_t tag,src,dst,capacity; };
static inline uint32_t wc_length(const struct wc_expected *x,const uint32_t *e,
                                 uint32_t status,uint32_t armed_bytes)
{
    if(!x || !e || status || e[0] || e[1]!=x->tag || e[2]!=x->src ||
       e[3]!=x->dst || e[4] || !x->src || !x->dst || x->src==x->dst ||
       armed_bytes!=x->capacity || !x->capacity || x->capacity>0x1000000u || (x->capacity&7u) ||
       e[5]<4 || e[5]>x->capacity) return 0;
    return e[5];
}
/* A second descriptor continues the same allocation, including a guard
 * page after both payload regions. Require the minimal covering descriptor.
 * Reject a speculative refill even for a plausible short packet. Snapshot
 * the current index and armed extent before this engine can start again. */
static inline uint32_t wc_pair_length(const struct wc_expected *x,const uint32_t *e,
                                      uint32_t status,uint32_t first,uint32_t index,
                                      uint32_t armed_bytes,uint32_t flags)
{
    if (!x || !e || status || flags!=7 || e[0] || e[1]!=x->tag ||
        e[2]!=x->src || e[3]!=x->dst || !x->src || x->src==x->dst ||
        (x->dst&0xc0000fffu)!=0x40000000u || !first || (first&4095u) ||
        first>=x->capacity || x->capacity>0x1000000u || (x->capacity&4095u) ||
        (x->dst>>29)!=((x->dst+x->capacity+4095)>>29) ||
        e[4]!=x->dst+first || e[5]<4 || e[5]>x->capacity ||
        index!=(e[5]>first) || armed_bytes!=(index?x->capacity:first)) return 0;
    return e[5];
}
/* Never infer a bare scan from an unrecognized packet. This only checks
 * outer framing. Validate the actual JPEG profile on the PC. */
static inline uint32_t wc_jpeg(const uint8_t *p,uint32_t n,uint32_t capacity)
{
    if(!p || n<4 || n>capacity || capacity>0x1000000u || p[0]!=255 || p[1]!=216) return 0;
    uint32_t end=n;
    while(end>4 && n-end<7 && !p[end-1]) end--;
    if(end<n && (n&7u)) return 0;
    return p[end-2]==255 && p[end-1]==217 ? end:0;
}
#endif
