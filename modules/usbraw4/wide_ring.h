/* Experimental, offline M2 queue. No MMIO. A single owner must serialize
 * events. Only pass currently leased SRM grants, never saved addresses.
 * Stop the producer before draining. A pinned slot prevents grant release.
 * The 5D4 stock terminal cursor is NOT evidence of a completed last row. */
#ifndef USBRAW4_WIDE_RING_H
#define USBRAW4_WIDE_RING_H
#include "wide14.h"
enum { M2_GRANT=0x3458000, M2_BYTES=M2_PITCH*M2_ROWS,
       M2_STRIDE=((M2_BYTES+4095)&~4095)+4096, M2_MAX=8 };
enum m2_state { M2_FREE, M2_WRITING, M2_READY, M2_READING, M2_PINNED, M2_STAGED };
struct m2_lease { uint32_t addr, size; };
struct m2_slot {
    uint32_t base, token, digest, tick;
    enum m2_state state;
    unsigned valid;
};
struct m2_ring {
    struct m2_slot slots[M2_MAX];
    unsigned n, active, issued, taken, blocked, dropped, repeats;
    uint32_t last_tick, last_digest, gaps, progress;
    unsigned seen, moving;
    uint32_t armed_xmode, epoch;
    unsigned next[2];
    unsigned pending, pending_xmode;
};
struct m2_ticket { unsigned index, token; uint32_t base, epoch; };

static inline int m2_init(struct m2_ring *q, const struct m2_lease *grants, unsigned n, uint32_t epoch)
{
    if (!q || !grants || !epoch || !n || n>M2_MAX/2) return 0;
    struct m2_ring fresh={0};
    for (unsigned i=0;i<n;i++) {
        uint32_t p=grants[i].addr&0x3fffffff;
        if ((grants[i].addr&0x80000003) || p<0x10000 || grants[i].size!=M2_GRANT ||
            p>0x40000000-M2_GRANT ||
            (p>>29)!=((p+M2_GRANT-1)>>29)) return 0;
        for (unsigned j=0;j<i;j++) {
            uint32_t b=grants[j].addr&0x3fffffff;
            if (b<p+M2_GRANT && p<b+M2_GRANT) return 0;
        }
        uint32_t first=(p+4095)&~4095u;
        if (first+2*M2_STRIDE>p+M2_GRANT) return 0;
        for(unsigned k=0;k<2;k++)
            fresh.slots[fresh.n++].base=first+k*M2_STRIDE;
    }
    /* Fresh leases only. Caller supplies a unique session ID after drain. */
    fresh.epoch=epoch;
    *q=fresh;
    return 1;
}

static inline int m2_matches(const struct m2_ring *q, struct m2_ticket t, enum m2_state state)
{
    return t.epoch==q->epoch && t.index<q->n && q->slots[t.index].state==state &&
           q->slots[t.index].token==t.token && q->slots[t.index].base==t.base;
}

/* FE20D338 publishes the requested height before applying its adjustment.
 * This helper is restricted to packed 14-bit widths in full 8-pixel groups. */
struct m2_path {
    uint32_t selector, route_shadow, pack_shadow, width, height, dma_rows, xmode, geometry;
};
static inline uint32_t m2_packed_rows(uint32_t w,uint32_t h,uint32_t mode)
{
    if(!w || (w&7) || w>8192 || !h || h>8192 || mode>2) return 0;
    return h-((w*h)%(8u<<mode)!=0);
}
static inline int m2_path_valid(const struct m2_path *p)
{
    if(!p || p->selector!=0x10 || ((p->route_shadow>>16)&63)!=p->selector ||
       p->pack_shadow!=0x20 || p->width!=5680 || p->height!=M2_ROWS ||
       p->dma_rows!=m2_packed_rows(p->width,p->height,p->xmode) ||
       p->dma_rows!=M2_ROWS) return 0;
    return p->geometry==(((p->dma_rows-1u)<<16)|M2_PITCH);
}
/* Reserve an address without claiming hardware has started. Keep the
 * preceding writer and its progress intact until independent completion. */
static inline int m2_stage(struct m2_ring *q, const struct m2_path *path, uint32_t pepper, struct m2_ticket *t)
{
    if (!q || q->blocked || !q->n || q->pending || !t || q->issued==UINT32_MAX ||
        !m2_path_valid(path)) return 0;
    /* FE20BBF2, flag 13650 nonzero. Use this request's +70, never
     * frame parity or a possibly delayed DMA register observation. */
    if(pepper!=0x43b50000u && pepper!=0x761a8000u) return 0;
    unsigned bank=1u^((pepper>>29)&1u);
    if(q->active && (q->slots[q->active-1].base>>29)==bank) return 0;
    for(unsigned k=0;k<q->n;k++) {
        unsigned i=(q->next[bank]+k)%q->n;
        struct m2_slot *s=&q->slots[i];
        if(s->state!=M2_FREE || (s->base>>29)!=bank) continue;
        q->next[bank]=(i+1)%q->n;
        s->state=M2_STAGED;
        s->token=++q->issued;
        q->pending=i+1;
        q->pending_xmode=path->xmode;
        *t=(struct m2_ticket){i,s->token,s->base,q->epoch};
        return 1;
    }
    q->dropped++;
    return 0;
}

/* Caller confirms the staged address is now the actual destination.
 * On a mismatched route or timeout do not recycle a possibly published slot. */
static inline int m2_abort_stage(struct m2_ring *q,struct m2_ticket t)
{
    if(!q || !m2_matches(q,t,M2_STAGED) || q->pending!=t.index+1) return 0;
    q->slots[t.index].state=M2_PINNED;
    q->pending=0;
    q->blocked=1;
    return 1;
}
static inline int m2_activate(struct m2_ring *q,struct m2_ticket t,
                              const struct m2_path *path,uint32_t destination)
{
    if(!q || q->blocked || q->active || !m2_matches(q,t,M2_STAGED) ||
       q->pending!=t.index+1) return 0;
    if(destination!=t.base || !m2_path_valid(path) || path->xmode!=q->pending_xmode){
        m2_abort_stage(q,t);
        return 0;
    }
    q->slots[t.index].state=M2_WRITING;
    q->active=q->pending;
    q->pending=0;
    q->armed_xmode=path->xmode;
    q->progress=q->moving=0;
    return 1;
}
/* Legacy immediate path models a synchronous arm. */
static inline int m2_arm(struct m2_ring *q,const struct m2_path *path,
                         uint32_t pepper,struct m2_ticket *t)
{
    return q && !q->active && m2_stage(q,path,pepper,t) &&
           m2_activate(q,*t,path,t->base);
}

/* Shared by trace replay and a possible future hardware adapter. */
static inline int m2_advance(uint32_t *off, uint32_t base, uint32_t bytes, uint32_t cursor)
{
    if(cursor<base || cursor-base>bytes || cursor-base<*off) return -1;
    if(cursor-base==*off) return 0;
    *off=cursor-base;
    return 1;
}

static inline int m2_pin(struct m2_ring *q,struct m2_ticket t)
{
    if(m2_matches(q,t,M2_WRITING)) {
        q->slots[t.index].state=M2_PINNED;
        q->active=0;
        q->blocked=1;
    }
    return 0;
}

/* FEA07C0E can select a different source without changing row geometry.
 * Check again at every observation and on the final idle observation. */
static inline int m2_progress(struct m2_ring *q,struct m2_ticket t,
                              const struct m2_path *path,uint32_t cursor)
{
    if(!m2_matches(q,t,M2_WRITING)) return 0;
    if(!m2_path_valid(path) || path->xmode!=q->armed_xmode) return m2_pin(q,t);
    int rc=m2_advance(&q->progress,t.base,M2_BYTES,cursor);
    if(rc<0) return m2_pin(q,t);
    if(rc && q->progress<M2_BYTES) q->moving=1;
    return 1;
}

/* Require independent idle confirmation, exact endpoint, continuity and
 * an intact guard. A reader may access a buffer only after publication.
 * now is the 32-bit extended ML clock, not a raw 20-bit DIGIC timestamp. */
static inline int m2_complete(struct m2_ring *q,struct m2_ticket t,
                              const struct m2_path *path,uint32_t now,
                              uint32_t digest,int idle,int continuous,int guard_ok)
{
    if(!m2_matches(q,t,M2_WRITING)) return 0;
    if(!m2_path_valid(path) || path->xmode!=q->armed_xmode ||
       !idle || !guard_ok || !continuous || !q->moving || q->progress!=M2_BYTES)
        return m2_pin(q,t);
    struct m2_slot *s=&q->slots[t.index];
    q->active=0;
    /* Also detect A/B/A when the allocator changes slots. */
    unsigned repeated=q->seen && digest==q->last_digest;
    for(unsigned i=0;i<q->n;i++)
        repeated |= q->slots[i].valid && q->slots[i].digest==digest;
    if(repeated) {
        s->state=M2_FREE;
        q->repeats++;
        return 0;
    }
    uint32_t dt=now-q->last_tick;
    if(q->seen && (dt<35000 || dt>45000)) q->gaps++;
    s->tick=q->last_tick=now;
    s->digest=q->last_digest=digest;
    s->valid=q->seen=1;
    s->state=M2_READY;
    return 1;
}

static inline int m2_take(struct m2_ring *q,struct m2_ticket *out)
{
    if(!out) return 0;
    unsigned best=q->n;
    for(unsigned i=0;i<q->n;i++)
        if(q->slots[i].state==M2_READY &&
           (best==q->n || q->slots[i].token<q->slots[best].token)) best=i;
    if(best==q->n) return 0;
    struct m2_slot *s=&q->slots[best];
    s->state=M2_READING;
    *out=(struct m2_ticket){best,s->token,s->base,q->epoch};
    q->taken++;
    return 1;
}

/* Release only after BOTH slice consumers have stopped accessing input. */
static inline int m2_finish_read(struct m2_ring *q,struct m2_ticket t,int stopped)
{
    if(!m2_matches(q,t,M2_READING)) return 0;
    if(!stopped) q->blocked=1;
    q->slots[t.index].state=stopped ? M2_FREE : M2_PINNED;
    return stopped;
}
static inline unsigned m2_hold_mask(const struct m2_ring *q)
{
    unsigned mask=0;
    for(unsigned i=0;i<q->n;i++)
        if(q->slots[i].state!=M2_FREE) mask|=1u<<(i/2);
    return mask;
}
#endif
