/* Host: callback order, cancellation and ownership across consecutive takes.
 * No actual device memory is mapped. The clock measures the injected service
 * delay and lets us check that no polling or waiting was introduced. */
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include "../../../../src/exmem.h"
static uint32_t tick, irq_mask;
static unsigned issued, returns, returned;
static struct memSuite suite;
static void (*notify)(unsigned int, struct memSuite *);
static void (*ack)(unsigned int);
static unsigned token, synchronous;

static uint32_t get_us_clock(void) { assert(!irq_mask); return tick; }
static uint32_t cli(void) { assert(!irq_mask); irq_mask=1; return 0; }
static void sei(uint32_t prior) { assert(irq_mask && !prior); irq_mask=prior; }

#include "../lj_shoot_async.h"

int AllocateMemoryResource(int size, void (*cb)(unsigned int,struct memSuite *),
                           unsigned int ctx, int type)
{
    assert(!irq_mask && size>0 && type==0x50 && !notify && !ack);
    token=ctx;
    issued++;
    if (synchronous) cb(ctx,&suite);
    else notify=cb;
    return 0;
}
int FreeMemoryResource(struct memSuite *s, void (*cb)(unsigned int), unsigned int ctx)
{
    assert(!irq_mask && s==&suite && !ack && !ctx);
    returns++;
    ack=cb;
    return 0;
}
static void deliver(struct memSuite *s)
{
    void (*cb)(unsigned int,struct memSuite *)=notify;
    assert(cb);
    notify=NULL;
    cb(token,s);
}

int main(void)
{
    assert(!lj_shoot_submit(0,0) && !issued);
    for (unsigned i=0;i<10000;i++)
    {
        struct memSuite *got=NULL;
        uint32_t elapsed=0;
        tick=UINT32_MAX-i;
        synchronous=i%5==0;
        assert(lj_shoot_submit(1u<<26,tick));
        assert(!lj_shoot_submit(1u<<26,tick));
        tick+=20000;
        if (i%5>=3)
        {
            /* Deadline first. Keep even an identical next request out
             * until Canon has acknowledged a late release. */
            assert(!lj_shoot_collect(&got,&elapsed) && !got);
            assert(!lj_shoot_submit(1u<<26,tick));
            deliver(i%5==3 ? &suite : NULL);
            if (i%5==3)
            {
                assert(ack && !lj_shoot_submit(1u<<26,tick));
                ack(0);
                ack=NULL;
                returned++;
            }
        }
        else
        {
            if (!synchronous) deliver(i%5==1 ? &suite : NULL);
            assert(lj_shoot_collect(&got,&elapsed));
            assert(elapsed==(synchronous ? 0u : 20000u));
            assert(got==(i%5==2 ? NULL : &suite));
            assert(!lj_shoot_collect(&got,&elapsed));
        }
        assert(!irq_mask && !ack && !notify && lj_loan.state==LJ_IDLE);
    }
    assert(issued==10000 && returns==2000 && returned==returns);
    puts("shooting suite immediate, deferred, denied, expired, late free and clock wrap passed");
}
