/* GPL. Single consumer of the stock 5D4.133 redirect queue. */
#ifndef RAW4_TEST
#include "dryos.h"
#include "module.h"
#include "ptp.h"
#include "propvalues.h"
#include "mem.h"
#include "timer.h"
#include "tasks.h"
extern int raw_lv_is_enabled(void);
extern int raw_5d4_rec_start(void);
extern int raw_5d4_rec_add_buffer(uint32_t);
extern int raw_5d4_rec_pop(uint32_t *, uint32_t *);
extern void raw_5d4_rec_release(int);
extern void raw_5d4_rec_stop_capture(void);
extern void raw_5d4_rec_get_stats(uint32_t *);
extern uint64_t raw_5d4_rec_finish(uint32_t *);
extern void raw_5d4_rec_reset(void);
#endif

#define OP_RAW4 0xa1ed
#define HELLO 0x52340010u
#define START (HELLO+1)
#define NEXT (HELLO+2)
#define STOP (HELLO+3)
#define STATS (HELLO+4)
enum { BYTES = 6156*2166, PART = 4*1024*1024, SLOTS = 6 };
static void *pool[SLOTS];
static uint32_t frames[SLOTS], stats[5], owner, count, sent;
static volatile uint32_t last;
static volatile int busy, active, watchdog, poisoned;

static int acquire(void)
{
    uint32_t irq = cli();
    int ok = !busy;
    if (ok) busy = 1;
    sei(irq);
    return ok;
}

static int mode_ok(void)
{
    return lv && RECORDING_H264_STARTED && !RECORDING_CUSTOM &&
           video_mode_resolution == 3 && video_mode_fps == 25 && !raw_lv_is_enabled();
}

/* The core can finish a writer late. Keep ownership until the host
 * drains the completed tail or its lease expires. Only under busy. */
struct tail_frame { int index; uint32_t addr, tick; };
static struct tail_frame tail[SLOTS];
static unsigned tail_at, tail_count;
static uint64_t pinned;
static int closed;

static void close_capture(void)
{
    if (closed) return;
    raw_5d4_rec_stop_capture();
    msleep(250);
    uint32_t registered = 0;
    pinned = raw_5d4_rec_finish(&registered);
    raw_5d4_rec_get_stats(stats);
    if (registered != count) pinned = ~(uint64_t)0;
    closed = 1;
    while (tail_count < count)
    {
        struct tail_frame item;
        item.index = raw_5d4_rec_pop(&item.addr, &item.tick);
        if (item.index < 0) break;
        unsigned j = tail_count++;
        while (j && (int32_t)(item.tick - tail[j-1].tick) < 0)
        {
            tail[j] = tail[j-1];
            j--;
        }
        tail[j] = item;
    }
}

/* No free under synchronous send. Retain uncertain sources until reboot. */
static void finish_take(int uncertain)
{
    close_capture();
    if (uncertain >= 0 && uncertain < SLOTS) pinned |= (uint64_t)1 << uncertain;
    if (pinned) poisoned = 1;
    while (tail_at < tail_count) raw_5d4_rec_release(tail[tail_at++].index);
    for (unsigned j = 0; j < count; j++)
        if (!(pinned & ((uint64_t)1 << j))) fio_free(pool[j]);
    raw_5d4_rec_reset();
    closed = tail_at = tail_count = 0;
    active = 0;
    count = 0;
}

static void monitor(void *unused)
{
    for (;;)
    {
        msleep(50);
        if (active && (uint32_t)get_us_clock() - last < 1000000u)
            continue;
        if (!acquire()) continue;
        if (active && (uint32_t)get_us_clock() - last >= 1000000u)
            finish_take(-1);
        int done = !active;
        if (done) watchdog = 0;
        busy = 0;
        if (done) return;
    }
}

static unsigned reason;
static int prepared;
static void cancel_pool(void)
{
    if (!prepared) return;
    prepared = 0;
    while (count) fio_free(pool[--count]);
}
static int reserve_pool(void)
{
    if (count || active || watchdog || poisoned || prepared) return 0;
    /* Reserve both halves before touching the core. Keep surplus allocations
     * until the search ends so malloc cannot simply return the same slot. */
    enum { SURPLUS = 12 };
    void *extra[SURPLUS];
    unsigned halves[2] = {0}, n = 0;
    while (count < SLOTS && n < SURPLUS && mode_ok())
    {
        void *p = fio_malloc(BYTES + 128);
        if (!p) break;
        uint32_t a = (uint32_t)(uintptr_t)UNCACHEABLE(((uintptr_t)p + 127) & ~(uintptr_t)63);
        unsigned half = !!(a & 0x20000000);
        if (halves[half] >= SLOTS/2) { extra[n++] = p; continue; }
        halves[half]++;
        frames[count] = a;
        pool[count++] = p;
    }
    reason=2+halves[0]*16+halves[1]*256+n*4096;
    while (n) fio_free(extra[--n]);
    if (halves[0] < 2 || halves[1] < 2)
    {
        while (count) fio_free(pool[--count]);
        return 0;
    }
    prepared = 1;
    return 1;
}

static int start_take(uint32_t session)
{
    reason=1;
    if (active || poisoned || watchdog || !session || !mode_ok()) return 0;
    /* Shoot RAM must be free during the transition into Canon movie mode. */
    if (!reserve_pool()) return 0;
    if (!mode_ok() || !raw_5d4_rec_start())
    {
        cancel_pool();
        return 0;
    }
    prepared = 0;
    reason=3;
    for (unsigned i = 0; i < count; i++)
        if (!raw_5d4_rec_add_buffer(frames[i]))
        {
            while (count > i) fio_free(pool[--count]);
            finish_take(-1);
            return 0;
        }
    reason=4;
    owner = session;
    sent = 0;
    last = get_us_clock();
    active = watchdog = 1;
    uint32_t task = task_create("raw4_guard", 0x1d, 0x2000, monitor, NULL);
    if (!task || (task & 1))
    {
        watchdog = 0;
        finish_take(-1);
        return 0;
    }
    reason=0;
    return 1;
}

static int next_frame(struct ptp_context *ctx, struct ptp_msg *r)
{
    uint32_t addr, tick, begin = get_us_clock();
    int i;
    while ((uint32_t)get_us_clock() - begin < 300000u)
    {
        if (!closed && !mode_ok()) close_capture();
        if (closed)
        {
            if (pinned || tail_at == tail_count) break;
            struct tail_frame item = tail[tail_at++];
            i = item.index;
            addr = item.addr;
            tick = item.tick;
        }
        else i = raw_5d4_rec_pop(&addr, &tick);
        if (i < 0) { msleep(1); continue; }
        if ((unsigned)i >= count || frames[i] != addr || !ctx->send_data)
        {
            poisoned = 1;
            break;
        }
        uint32_t t = get_us_clock();
        for (unsigned off = 0; off < BYTES; off += PART)
        {
            unsigned len = BYTES-off < PART ? BYTES-off : PART;
            if (ctx->send_data(ctx->handle, (void *)(uintptr_t)(addr+off),
                               len, off ? 0 : BYTES, 0, 0, 0))
            {
                finish_take(i);
                return 0;
            }
        }
        raw_5d4_rec_release(i);
        last = get_us_clock();
        r->param[0] = sent++;
        r->param[1] = tick;
        r->param[2] = i;
        r->param[3] = t - begin;
        r->param[4] = last - t;
        r->param_count = 5;
        return 1;
    }
    reason=mode_ok()?5:6;
    finish_take(-1);
    return 0;
}

static int raw4(void *unused, struct ptp_context *ctx, uint32_t opcode,
                uint32_t session, uint32_t transaction, uint32_t page,
                uint32_t p2, uint32_t p3, uint32_t p4, uint32_t p5)
{
    if (!ctx || !ctx->send_resp) return 1;
    struct ptp_msg r = {.id=PTP_RC_GeneralError,.session=session,.transaction=transaction};
    if (!acquire()) return ctx->send_resp(ctx->handle, &r);
    if (page == HELLO)
    {
        r.param[0] = HELLO;
        r.param[1] = BYTES;
        r.param[2] = mode_ok();
        r.param[3] = active || watchdog;
        r.param[4] = poisoned;
        r.param_count = 5;
        r.id = PTP_RC_OK;
    }
#ifdef RAW4_DIAGNOSTIC
    else if (page == HELLO+5 && mode_ok() && reserve_pool())
    {
        r.param[0] = count;
        r.param_count = 1;
        r.id = PTP_RC_OK;
    }
#endif
    else if (page == START && ctx->send_data && start_take(session))
    {
        r.param[0] = count;
        r.param_count = 1;
        r.id = PTP_RC_OK;
    }
    else if (active && session == owner && page == NEXT && next_frame(ctx, &r))
        r.id = PTP_RC_OK;
    else if (session == owner && ((page == STOP && active) || (page == STATS && !active)))
    {
        if (active) finish_take(-1);
        for (int i = 0; i < 5; i++) r.param[i] = stats[i];
        r.param_count = 5;
        r.id = PTP_RC_OK;
    }
    busy = 0;
    return ctx->send_resp(ctx->handle, &r);
}

#ifndef RAW4_TEST
#include "../ptp_5d4.h"
static unsigned int raw4_init(void)
{
    canon_ptp_handler handler = NULL;
    if (!is_camera("5D4", "1.3.3") || ptp_5d4_find_operation(OP_RAW4, &handler) != 25)
        return 1;
    return ptp_5d4_add_operation(OP_RAW4, raw4, 0) != 0;
}
static unsigned int raw4_deinit(void)
{
    canon_ptp_handler handler = NULL;
    if (busy || active || watchdog) return 1;
    if (!ptp_5d4_find_operation(OP_RAW4, &handler) && handler == raw4)
        return ptp_5d4_remove_operation(OP_RAW4, 0) != 0;
    return 0;
}
#endif
