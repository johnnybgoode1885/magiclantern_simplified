/* One static request on the 5D4. The Canon resource manager may call back
 * before AllocateMemoryResource returns, or after the take has ended.
 * Only the recorder task publishes areas, once, before capture starts. */
#ifndef LJ_SHOOT_ASYNC_H
#define LJ_SHOOT_ASYNC_H

enum lj_loan_state { LJ_IDLE, LJ_PENDING, LJ_READY, LJ_EXPIRED, LJ_RETURNING };
static struct {
    enum lj_loan_state state;
    struct memSuite *suite;
    uint32_t submitted, elapsed;
} volatile lj_loan;

/* Both tasks run on the same DryOS CPU. Only protect the handoff itself.
 * The resource manager and clock calls must run with interrupts enabled. */
static void lj_shoot_returned(unsigned int context)
{
    (void)context;
    lj_loan.state = LJ_IDLE;
}

static void lj_shoot_callback(unsigned int context, struct memSuite *suite)
{
    (void)context;
    uint32_t now = get_us_clock();
    uint32_t irq = cli();
    int late = lj_loan.state == LJ_EXPIRED;
    if (late)
        lj_loan.state = suite ? LJ_RETURNING : LJ_IDLE;
    else
    {
        lj_loan.suite = suite;
        lj_loan.elapsed = now - lj_loan.submitted;
        lj_loan.state = LJ_READY;
    }
    sei(irq);
    /* Like exmem's timed-out allocCBR, never block RscMgr on itself. */
    if (late && suite) FreeMemoryResource(suite, lj_shoot_returned, 0);
}

static int lj_shoot_submit(uint32_t bytes, uint32_t now)
{
    /* Only this recorder submits, with at most one outstanding callback.
     * A missing callback disables further loans until restart. */
    if (!bytes || lj_loan.state != LJ_IDLE) return 0;
    lj_loan.submitted = now;
    lj_loan.state = LJ_PENDING;
    /* Same general suite and request type as shoot_malloc_suite_int.
     * Canon owns the backing chunks. No heap object or ML mem_sem wait. */
    AllocateMemoryResource(bytes, lj_shoot_callback, (unsigned int)(uintptr_t)&lj_loan, 0x50);
    return 1;
}

/* No sleep or polling at the deadline. A late grant is never handed to a
 * later take, even if that take requested exactly the same size. */
static int lj_shoot_collect(struct memSuite **out, uint32_t *elapsed)
{
    uint32_t irq = cli();
    int ready = lj_loan.state == LJ_READY;
    if (ready)
    {
        *out = lj_loan.suite;
        *elapsed = lj_loan.elapsed;
        lj_loan.suite = NULL;
        lj_loan.state = LJ_IDLE;
    }
    else if (lj_loan.state == LJ_PENDING)
        lj_loan.state = LJ_EXPIRED;
    sei(irq);
    return ready;
}

#endif
