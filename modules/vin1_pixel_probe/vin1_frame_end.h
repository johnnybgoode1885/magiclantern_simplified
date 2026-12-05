/* Private Vin1 pixel-tap frame end. Caller holds graph/global ownership
 * locks and has masked its IRQs. No GV/CME or postprocess enabled here. */
#ifndef VIN1_FRAME_END_H
#define VIN1_FRAME_END_H
#include <stdint.h>
#include "vin1_drain.h"
enum { VF_OK=0,VF_INVALID=-10,VF_OWNER=-11,VF_AUX=-12,VF_DRAIN=-13 };
struct vin1_end_state {
    uint32_t phase,owner,descriptor;
    int last_error;
    struct vin1_drain_state drain;
};
struct vin1_end_ops {
    int (*pcd)(volatile uint32_t *,uint32_t);
    int (*gv)(volatile uint32_t *,uint32_t);
    int (*padding)(volatile uint32_t *,uint32_t);
    void (*disable_front)(void);
};
static inline int vin1_frame_end(struct vin1_end_state *s,volatile uint32_t *node,
                                 uint32_t owner,uint32_t *descriptor,
                                 const struct vin1_end_ops *o,const struct vin1_drain_ops *d,
                                 uint32_t budget_ms,uint32_t max_reads)
{
    if (!s || !node || !owner || !descriptor || !o || !o->pcd || !o->gv ||
        !o->padding || !o->disable_front || !d || !d->set_gate || !d->set_control ||
        !d->read_status || !d->now_ms || !d->yield || !max_reads ||
        budget_ms>=0x80000000u) return VF_INVALID;
    if (s->phase>6) return VF_INVALID;
    if ((node[1]&255)!=1 || node[2]!=owner) return VF_OWNER;
    uint32_t pointer=(uint32_t)(uintptr_t)descriptor;
    volatile uint8_t *bytes=(volatile uint8_t *)node;
    if (!s->phase) {
        if (node[5]!=pointer || descriptor[0]!=0x4d525643 ||
            descriptor[0x58/4]!=pointer+0x5c || !(descriptor[4]&0xffff) || (descriptor[4]&15) ||
            bytes[0x65] || bytes[0x68] || descriptor[0x1bc/4]) return VF_INVALID;
        s->owner=owner; s->descriptor=pointer;
        node[6]=node[5]; node[11]=node[10]; node[8]=node[7];
        bytes[0x66]=bytes[0x65]; bytes[0x69]=bytes[0x68]; node[17]=node[16];
        s->phase=1;
    } else if (s->owner!=owner || s->descriptor!=pointer || node[6]!=pointer) return VF_OWNER;
    if (s->phase==1) {
        s->last_error=o->pcd(node,owner);
        if (s->last_error) return VF_AUX;
        s->phase=2;
    }
    if (s->phase==2) {
        s->last_error=o->gv(node,owner);
        if (s->last_error) return VF_AUX;
        s->phase=3;
    }
    if (s->phase==3) {
        s->last_error=o->padding(node,owner);
        if (s->last_error) return VF_AUX;
        s->phase=4;
    }
    if (s->phase==4) {
        if (!node[12]) o->disable_front();
        s->phase=5;
    }
    if (s->phase==5) {
        s->last_error=vin1_drain(&s->drain,d,budget_ms,max_reads);
        if (s->last_error) return VF_DRAIN;
        s->phase=6;
    }
    return VF_OK;
}
#endif
