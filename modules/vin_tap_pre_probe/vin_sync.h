/* Candidate task-free probe context. No MMIO/API calls without supplied ops.
 * Callers must detach Vin and establish DMA quiescence before destruction. */
#ifndef VIN_SYNC_H
#define VIN_SYNC_H
#include <stdint.h>
enum { VS_OK=0, VS_INVALID=-1, VS_CREATE=-2, VS_DELETE=-3,
       VS_ATTACHED=-4, VS_TIMEOUT=-5, VS_IO=-6, VS_CANCELLED=-7 };
struct vin_sync {
    uint32_t graph[26];
    uint32_t owned_vins;
};
struct vin_sync_ops {
    uint32_t (*create_sem)(const char *,uint32_t);
    uint32_t (*create_event)(const char *,uint32_t);
    int (*delete_sem)(uint32_t);
    int (*delete_event)(uint32_t);
    int (*read_event)(uint32_t,uint32_t *);
    int (*clear_event)(uint32_t,uint32_t);
    uint32_t (*read_vin_status)(unsigned);
    uint32_t (*now_ms)(void);
    void (*yield)(void);
};
static inline int vin_valid_handle(uint32_t h) { return h && !(h&1); }
static inline int vin_sync_destroy(struct vin_sync *s,const struct vin_sync_ops *o)
{
    if (!s || !o || !o->delete_event || !o->delete_sem) return VS_INVALID;
    if (s->owned_vins) return VS_ATTACHED;
    if (s->graph[3]) {
        if (o->delete_event(s->graph[3])) return VS_DELETE;
        s->graph[3]=0;
    }
    if (s->graph[1]) {
        if (o->delete_sem(s->graph[1])) return VS_DELETE;
        s->graph[1]=0;
    }
    return VS_OK;
}
static inline int vin_sync_init(struct vin_sync *s,const struct vin_sync_ops *o,
                                const char *name)
{
    if (!s || !o || !name || !o->create_sem || !o->create_event ||
        !o->delete_sem || !o->delete_event) return VS_INVALID;
    if (s->owned_vins || s->graph[1] || s->graph[3]) return VS_ATTACHED;
    for (unsigned i=0;i<26;++i) s->graph[i]=0;
    s->graph[4]=2;
    uint32_t sem=o->create_sem(name,1);
    if (!vin_valid_handle(sem)) return VS_CREATE;
    s->graph[1]=sem;
    uint32_t event=o->create_event(name,0);
    if (!vin_valid_handle(event)) {
        int cleanup=vin_sync_destroy(s,o);
        return cleanup ? cleanup : VS_CREATE;
    }
    s->graph[3]=event;
    return VS_OK;
}
/* max_reads also bounds a stopped clock. budget_ms must be below 2^31.
 * These bounds cannot rescue a hardware MMIO read that itself hangs. */
static inline int vin_poll_idle(unsigned index,uint32_t budget_ms,uint32_t max_reads,
                                const struct vin_sync_ops *o,uint32_t *last_status)
{
    if (!o || !o->read_vin_status || !o->now_ms || !o->yield || !last_status ||
        index>1 || !max_reads || budget_ms>=0x80000000u) return VS_INVALID;
    uint32_t start=o->now_ms();
    for (uint32_t i=0;i<max_reads;++i) {
        *last_status=o->read_vin_status(index);
        if (!(*last_status&0xf0)) return VS_OK;
        if ((uint32_t)(o->now_ms()-start)>=budget_ms) break;
        o->yield();
    }
    return VS_TIMEOUT;
}
static inline int vin_poll_outputs(const struct vin_sync *s,uint32_t mask,
                                   uint32_t budget_ms,uint32_t max_reads,
                                   const struct vin_sync_ops *o,uint32_t *observed)
{
    if (!s || !o || !o->read_event || !o->clear_event || !o->now_ms || !o->yield ||
        !observed || !mask || mask&0x80000000u || !max_reads ||
        budget_ms>=0x80000000u || !vin_valid_handle(s->graph[3])) return VS_INVALID;
    uint32_t start=o->now_ms();
    for (uint32_t i=0;i<max_reads;++i) {
        if (o->read_event(s->graph[3],observed)) return VS_IO;
        if (*observed&0x80000000u) return VS_CANCELLED;
        if ((*observed&mask)==mask)
            return o->clear_event(s->graph[3],mask) ? VS_IO : VS_OK;
        if ((uint32_t)(o->now_ms()-start)>=budget_ms) break;
        o->yield();
    }
    return VS_TIMEOUT;
}
#endif
