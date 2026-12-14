/* Offline allocation experiment. Offsets only. One serialized owner per JPEG
 * bank. Release after full writer completion, shrink only after confirmed DMA
 * idle and a verified packet length. A failed completion pins the allocation. */
#ifndef USBRAW4_WIDE_JPEG_H
#define USBRAW4_WIDE_JPEG_H
#include <stdint.h>
#ifndef WJ_MAX
#define WJ_MAX 64
#endif
enum { WJ_PAGE=4096 };
struct wj_chunk { uint32_t offset, extent, id; };
struct wj_pool {
    uint32_t bytes, limit, issued, count, encoding, fault;
    struct wj_chunk live[WJ_MAX]; /* sorted by address */
};
static inline int wj_init(struct wj_pool *p,uint32_t bytes,uint32_t limit)
{
    if (!p || !limit || (limit & 65535) || limit>0x1000000u ||
        bytes<limit+WJ_PAGE || bytes>0x3458000u) return 0;
    *p=(struct wj_pool){.bytes=bytes,.limit=limit};
    return 1;
}
static inline uint32_t wj_reserve(struct wj_pool *p,uint32_t *offset)
{
    if (!p || !offset || p->fault || p->encoding || !p->limit ||
        p->count==WJ_MAX || p->issued==UINT32_MAX) return 0;
    uint32_t need=p->limit+WJ_PAGE,at=0,i=0;
    while (i<p->count && p->live[i].offset-at<need) {
        at=p->live[i].offset+p->live[i].extent;
        i++;
    }
    if (p->bytes-at<need) return 0;
    /* In a two-slot pool a live packet crossing the midpoint can
     * strand both free tails. Jump to the second slot when the first
     * would be nearly full after a typical packet. Not a size bound. */
    if (i==p->count && p->bytes>=2*need && at<need &&
        p->bytes-need-at < p->limit/3) at=need;
    for (unsigned j=p->count;j>i;j--) p->live[j]=p->live[j-1];
    p->count++;
    p->encoding=++p->issued;
    p->live[i]=(struct wj_chunk){at,need,p->encoding};
    *offset=at;
    return p->encoding;
}
static inline int wj_commit(struct wj_pool *p,uint32_t id,uint32_t bytes,int verified)
{
    if (!p || !id || p->fault || p->encoding!=id) return 0;
    if (!verified || !bytes || bytes>p->limit) { p->fault=1; return 0; }
    for (unsigned i=0;i<p->count;i++) if (p->live[i].id==id) {
        p->live[i].extent=((bytes+WJ_PAGE-1)&~(WJ_PAGE-1u))+WJ_PAGE;
        p->encoding=0;
        return 1;
    }
    return 0;
}
static inline int wj_release(struct wj_pool *p,uint32_t id)
{
    if (!p || !id || id==p->encoding) return 0;
    for (unsigned i=0;i<p->count;i++) if (p->live[i].id==id) {
        p->count--;
        for (unsigned j=i;j<p->count;j++) p->live[j]=p->live[j+1];
        return 1;
    }
    return 0;
}
#endif
