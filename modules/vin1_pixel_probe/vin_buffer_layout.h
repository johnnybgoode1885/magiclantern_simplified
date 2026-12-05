#ifndef VIN_BUFFER_LAYOUT_H
#define VIN_BUFFER_LAYOUT_H
#include <stdint.h>
struct vin_buffer_layout { uint32_t base[3], size[3], end; };
/* Keep at least 64KiB at each grant boundary, plus 4KiB plane guards.
 * Physical pitch/rows match the proposed full-width allocation, not proof
 * of the engine's tile layout. No read or write is performed here. */
static inline int vin_buffer_layout(uint32_t grant,uint32_t bytes,
                                     struct vin_buffer_layout *out)
{
    if (!out || grant&0x80000003u) return 0;
    uint32_t p=grant&0x3fffffffu;
    if (p<0x10000 || bytes<0x1000000 || bytes>0x40000000u-p) return 0;
    uint32_t base=(p+0x1ffffu)&~0xffffu;
    const uint32_t sizes[3]={4096u*2176u,4096u*1088u,1024u*1088u};
    uint32_t limit=p+bytes-0x10000;
    for (unsigned i=0;i<3;++i) {
        if (base>limit || sizes[i]>limit-base || limit-base-sizes[i]<0x1000) return 0;
        out->base[i]=base; out->size[i]=sizes[i];
        base+=sizes[i]+0x1000;
    }
    out->end=base;
    return 1;
}
#endif
