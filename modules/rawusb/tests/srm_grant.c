#include <stdint.h>
#include <assert.h>

static uint32_t tick, grant_at, ack_at, grant_size, handle;
static volatile uint32_t slots[4];
static unsigned requests, releases;
static uint32_t get_ms_clock(void) { return tick; }
static void msleep(unsigned ms)
{
    tick += ms;
    if (tick == grant_at) { slots[1] = grant_size; slots[0] = handle; }
    if (tick == ack_at) slots[2] = 0;
}
static void cb(void) {}
static void request(void (*done)(void), volatile uint32_t *context)
{
    assert(done == cb && context == slots);
    requests++;
}
static void release(uint32_t original, void (*done)(void), volatile uint32_t *context)
{
    assert(original == handle && done == cb && context == slots + 2);
    releases++;
}
#define PROBE_SRM_REQUEST request
#define PROBE_SRM_RELEASE release
#include "../srm_grant_5d4.h"

int main(void)
{
    handle = 0x40000400;
    grant_size = 0x03458000;
    grant_at = 1501;
    assert(!probe_acquire_srm(slots, cb));
    assert(!rawprobe_can_unload() && !probe_acquire_srm(slots, cb));
    assert(requests == 1 && releases == 0);
    msleep(1);
    rawprobe_poll();
    rawprobe_poll();
    assert(releases == 1 && !probe_acquire_srm(slots, cb));
    slots[2] = 0;
    rawprobe_poll();
    assert(rawprobe_can_unload());

    grant_at = tick + 1;
    assert(probe_acquire_srm(slots, cb));
    probe_release_srm();
    assert(!rawprobe_can_unload() && releases == 2);
    slots[2] = 0;
    grant_at = tick + 1;
    grant_size = 1;
    ack_at = tick + 2;
    assert(!probe_acquire_srm(slots, cb));
    assert(releases == 3 && rawprobe_can_unload());

    grant_at = tick + 1500;
    grant_size = 0x03458000;
    assert(!probe_acquire_srm(slots, cb));
    assert(releases == 4 && !rawprobe_can_unload());
    slots[2] = 0;
    rawprobe_poll();

    handle = 0;
    grant_at = tick + 1501;
    assert(!probe_acquire_srm(slots, cb));
    msleep(1);
    rawprobe_poll();
    assert(releases == 4 && rawprobe_can_unload());
}
