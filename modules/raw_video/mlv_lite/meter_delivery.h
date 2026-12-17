#ifndef METER_DELIVERY_H
#define METER_DELIVERY_H
#include "fhd_meter.h"

/* Same-CPU single producer (LJ encoder) and consumer (OSD). Publish
 * only the measurement, never the slot address. Never wait for display. */
struct meter_delivery {
    struct fhd_meter result;
    volatile int ready;
    unsigned mode, stride, scans, good, max_us;
    uint32_t last;
};

static inline void meter_begin(struct meter_delivery *d, unsigned mode, uint32_t now)
{
    d->ready = 0;
    d->mode = mode;
    d->stride=mode>=METER_FULL_ZEBRA+1 ? 2 : 1;
    d->scans=d->good=d->max_us=0;
    d->last = now-500000u;
}

static inline void meter_offer(struct meter_delivery *d, const volatile uint32_t *raw,
    const struct meter_raster *v, uint32_t tick, uint32_t (*clock_us)(void))
{
    if (!d->mode || d->ready || tick-d->last < 500000u) return;
    __asm__ volatile ("" ::: "memory");
    d->last = tick;
    uint32_t start=clock_us();
    d->scans++;
    int ok=meter_scan_budget(&d->result,raw,tick,clock_us,d->mode-1,v,&d->stride);
    d->good+=ok;
    if (!ok && d->mode==METER_WAVE+1) d->stride=2;
    uint32_t elapsed=clock_us()-start;
    if (elapsed>d->max_us) d->max_us=elapsed;
    __asm__ volatile ("" ::: "memory");
    d->ready = 1;
}

static inline void meter_consume(struct meter_delivery *d, struct fhd_meter *m)
{
    if (!d->ready) return;
    __asm__ volatile ("" ::: "memory");
    *m = d->result;
    __asm__ volatile ("" ::: "memory");
    d->ready = 0;
}
#endif
