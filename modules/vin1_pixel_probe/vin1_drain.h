/* Bounded candidate for FE2386CE's Vin1 branch only. This is not the full
 * graph/frame-end handler and does not itself detach a live producer. */
#ifndef VIN1_DRAIN_H
#define VIN1_DRAIN_H
#include <stdint.h>
enum { VD_OK=0,VD_INVALID=-1,VD_TIMEOUT=-2 };
struct vin1_drain_state { uint32_t held,last_status; };
struct vin1_drain_ops {
    void (*set_gate)(uint32_t);
    void (*set_control)(uint32_t,uint32_t);
    uint32_t (*read_status)(void);
    uint32_t (*now_ms)(void);
    void (*yield)(void);
};
static inline int vin1_drain(struct vin1_drain_state *s,const struct vin1_drain_ops *o,
                             uint32_t budget_ms,uint32_t max_reads)
{
    if (!s || !o || !o->set_gate || !o->set_control || !o->read_status ||
        !o->now_ms || !o->yield || budget_ms>=0x80000000u || !max_reads) return VD_INVALID;
    if (!s->held) {
        s->held=1;
        o->set_gate(1);
        o->set_control(0,1);
        /* Native FE2386E4..EA has a three-iteration settling delay. */
        for (volatile unsigned settle=0;settle<3;++settle) {}
    }
    uint32_t start=o->now_ms();
    for (uint32_t i=0;i<max_reads;++i) {
        s->last_status=o->read_status();
        if (!(s->last_status&0xf0)) {
            o->set_control(1,1);
            o->set_control(1,0);
            o->set_gate(0);
            s->held=0;
            return VD_OK;
        }
        if ((uint32_t)(o->now_ms()-start)>=budget_ms) break;
        o->yield();
    }
    /* Hold/gate stays asserted; caller retains graph, channels and backing. */
    return VD_TIMEOUT;
}
#endif
