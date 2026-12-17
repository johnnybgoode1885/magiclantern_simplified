#ifndef LJ_WAIT_H
#define LJ_WAIT_H
/* The low-priority heartbeat owns these rows. Keep them independent of
 * the dynamically allocated profile in case a heartbeat stops late. */
#define LJ_WAIT_MAX 96
struct lj_wait_row {
    uint32_t index, age, state, code, object;
};
struct lj_wait_log {
    volatile uint32_t active, start;
    int writer;
    unsigned count, errors, full;
    struct lj_wait_row rows[LJ_WAIT_MAX];
};
static struct lj_wait_log lj_wait, lj_pad_wait;
static int lj_wait_ready;

/* DryOS task attributes V4 on 5D4. Modules don't inherit the platform
 * task layout. Never dereference a returned address. The wait fields
 * are only populated when state bit 0 is set. */
static void lj_wait_sample(struct lj_wait_log *log)
{
    unsigned token=log->active;
    if (!token || token>RP_LIMIT || log->full) return;
    uint32_t now=(uint32_t)get_us_clock();
    uint32_t age=now-log->start;
    if (age<250000 || log->active!=token) return;
    unsigned n=log->count;
    if (n && log->rows[n-1].index==token-1 && age-log->rows[n-1].age<100000)
        return;
    if (n==LJ_WAIT_MAX) { log->full=1; return; }
    uint32_t attr[14]={0};
    int rc=get_task_info_by_id(1,log->writer,attr);
    if (log->active!=token) return; /* writer resumed during the query */
    if (rc) { log->errors++; return; }
    int waiting=attr[0]&1;
    log->rows[n]=(struct lj_wait_row){token-1,age,attr[0],
                                      waiting ? attr[5] : 0,waiting ? attr[6] : 0};
    log->count=n+1;
}
#endif
