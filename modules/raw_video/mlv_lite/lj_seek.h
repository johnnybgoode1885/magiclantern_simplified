#ifndef LJ_SEEK_H
#define LJ_SEEK_H
#include <stdint.h>
/* EOS R mlv_play uses XREF files. Keep the recent 64 positions plus
 * one per 32 frames in RAM so review never writes to the card. */
struct seek_mark {
    uint64_t stamp;
    uint32_t ordinal,chunk,base,pos,number,size,frames;
};
struct seek_map {
    uint64_t guid;
    uint32_t count;
    struct seek_mark recent[64],sparse[64];
};
static inline void seek_add(struct seek_map *m,struct seek_mark mark)
{
    m->recent[mark.ordinal%64]=mark;
    if (!(mark.ordinal%32)) m->sparse[mark.ordinal/32%64]=mark;
}
static inline const struct seek_mark *seek_near(const struct seek_map *m,unsigned target)
{
    const struct seek_mark *best=0;
    const struct seek_mark *exact=&m->recent[target%64];
    if (exact->pos && exact->ordinal==target) return exact;
    for (unsigned i=0;i<64;i++)
    {
        const struct seek_mark *s=&m->sparse[i];
        if (s->pos && s->ordinal<=target && (!best || s->ordinal>best->ordinal)) best=s;
    }
    return best;
}
#endif
