/* Vin1-only teardown guard. Caller serializes ownership/IRQ-mask mutation
 * and must establish detached/idle before restoring saved enable bits. */
#ifndef VIN_IRQ_GUARD_H
#define VIN_IRQ_GUARD_H
#include <stdint.h>
#define VIN1_IRQ_BITS ((1u<<7)|(1u<<19))
enum { VI_OK=0,VI_INVALID=-1,VI_ACTIVE=-2,VI_MASK=-3,VI_PENDING=-4,VI_ATTACHED=-5 };
struct vin_irq_guard { uint32_t saved_bits,active; };
struct vin_irq_ops {
    uint32_t (*read_mask)(void);
    void (*write_mask)(uint32_t);
    uint32_t (*read_status)(void);
    void (*ack)(uint32_t);
};
static inline int vi_valid(const struct vin_irq_ops *o)
{ return o && o->read_mask && o->write_mask && o->read_status && o->ack; }
static inline int vin_irq_mask(struct vin_irq_guard *g,const struct vin_irq_ops *o)
{
    if (!g || !vi_valid(o)) return VI_INVALID;
    if (g->active) return VI_ACTIVE;
    uint32_t mask=o->read_mask();
    g->saved_bits=mask&VIN1_IRQ_BITS;
    g->active=1; /* retain saved state even if write/readback fails */
    o->write_mask(mask&~VIN1_IRQ_BITS);
    return (o->read_mask()&VIN1_IRQ_BITS) ? VI_MASK : VI_OK;
}
/* Recheck after native detach, before deleting event/semaphore. Never pass
 * unrelated status bits to native ack (Vin0 bit22 has extra side effects). */
static inline int vin_irq_quiet(struct vin_irq_guard *g,const struct vin_irq_ops *o)
{
    if (!g || !g->active || !vi_valid(o)) return VI_INVALID;
    o->write_mask(o->read_mask()&~VIN1_IRQ_BITS);
    if (o->read_mask()&VIN1_IRQ_BITS) return VI_MASK;
    uint32_t pending=o->read_status()&VIN1_IRQ_BITS;
    if (pending) o->ack(pending);
    return (o->read_status()&VIN1_IRQ_BITS) ? VI_PENDING : VI_OK;
}
static inline int vin_irq_restore(struct vin_irq_guard *g,const struct vin_irq_ops *o,
                                  int detached_and_idle)
{
    if (!g || !g->active || !vi_valid(o)) return VI_INVALID;
    if (!detached_and_idle) return VI_ATTACHED;
    int result=vin_irq_quiet(g,o);
    if (result) return result;
    uint32_t current=o->read_mask();
    o->write_mask((current&~VIN1_IRQ_BITS)|g->saved_bits);
    if ((o->read_mask()&VIN1_IRQ_BITS)!=g->saved_bits) {
        o->write_mask(o->read_mask()&~VIN1_IRQ_BITS);
        return VI_MASK;
    }
    g->active=0;
    return VI_OK;
}
#endif
