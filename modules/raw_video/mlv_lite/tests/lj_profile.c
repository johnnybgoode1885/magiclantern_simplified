#include <stdint.h>
#include <stdio.h>
#include <assert.h>
#include <stdlib.h>
#include <string.h>
static int oom, owned;
static void *reserve(size_t n)
{
    assert(!owned);
    if (oom) return NULL;
    owned=1;
    return malloc(n);
}
static void release(void *p) { assert(owned); owned=0; free(p); }
#define malloc reserve
#define free release
#define get_ms_clock() 42
static uint32_t clock_us = UINT32_MAX-10;
static uint32_t get_us_clock(void) { return clock_us+=10; }
static int fail;
static int FIO_WriteFile(FILE *f, const void *p, int n)
{
    return fail ? n-1 : (int)fwrite(p,1,n,f);
}
static int get_task_info_by_id(int, int, void *);
#include "../fhd_profile.h"
static unsigned queries, change, state;
static int get_task_info_by_id(int exact, int writer, void *out)
{
    assert(exact && writer==45);
    uint32_t *attr=out;
    queries++;
    attr[0]=state;
    attr[5]=2;
    attr[6]=53;
    if (change) lj_wait.active++;
    return fail ? -1 : 0;
}

static void waits(void)
{
    lj_pad_wait.writer=45;
    lj_pad_wait.active=2;
    lj_pad_wait.start=clock_us-300000;
    lj_wait_sample(&lj_pad_wait);
    assert(lj_pad_wait.count==1 && lj_pad_wait.rows[0].index==1 && !lj_wait.count);
    lj_pad_wait.active=0;
    queries=0;
    lj_wait.writer=45;
    lj_wait.start=UINT32_MAX-100000;
    clock_us=lj_wait.start+249979;
    lj_wait.active=1;
    lj_wait_sample(&lj_wait);
    assert(!queries);
    state=1;
    clock_us=lj_wait.start+249990;
    lj_wait_sample(&lj_wait);
    assert(lj_wait.count==1 && lj_wait.rows[0].age==250000);
    assert(lj_wait.rows[0].code==2 && lj_wait.rows[0].object==53);
    lj_wait_sample(&lj_wait);
    assert(queries==1);
    change=1;
    clock_us+=100000;
    lj_wait_sample(&lj_wait);
    assert(lj_wait.count==1 && queries==2);
    change=0;
    fail=1;
    lj_wait_sample(&lj_wait);
    assert(lj_wait.errors==1 && lj_wait.count==1);
    fail=0;
    state=2;
    lj_wait_sample(&lj_wait);
    assert(!lj_wait.rows[1].code && !lj_wait.rows[1].object);
    for (unsigned i=2;i<=LJ_WAIT_MAX;i++) {
        clock_us+=100000;
        lj_wait_sample(&lj_wait);
    }
    assert(lj_wait.full && lj_wait.count==LJ_WAIT_MAX);
    lj_wait.active=0;
    unsigned n=queries;
    lj_wait_sample(&lj_wait);
    lj_wait.active=RP_LIMIT+1;
    lj_wait_sample(&lj_wait);
    assert(queries==n);
    memset(&lj_wait,0,sizeof(lj_wait));
    clock_us=UINT32_MAX-10;
}
int main(int argc, char **argv)
{
    if (argc==2 && !strcmp(argv[1],"failures")) {
        rp_request(1);
        assert(rp_begin());
        for (unsigned i=0;i<=RP_FAIL_LIMIT;i++) {
            uint32_t t=1000+i*80000;
            RP_PUSH(c,i,t,9000,10,1);
            rp->attempts++;
            rp->failed_attempts++;
            if (i<RP_FAIL_LIMIT)
                rp->failures[i]=(struct rp_failure){
                    .frame=i, .attempt=1, .at=t+9100, .duration=60000,
                    .reason=RP_ENGINE_ERROR, .drain=1, .phase=UINT32_MAX,
                    .kick_age=12000, .wait=50000, .wakes=1, .error=42
                };
        }
        rp_dump(stdout);
        rp_end();
        return 0;
    }
    waits();
    assert(rp_batch_limit(-1,12)==12 && rp_batch_limit(0,12)==12);
    assert(rp_batch_limit(1,12)==1 && rp_batch_limit(3,12)==4);
    assert(rp_batch_limit(4,12)==6 && rp_batch_limit(4,2)==2);
    rp_request(0);
    rp_begin();
    unsigned side=0;
    RP_PUSH(c, ++side,0,0,0,0);
    assert(!side && !rp && !owned);
    rp_request(1);
    oom=1;
    assert(!rp_begin());
    rp_end();
    assert(!rp && !owned && !rp_on);
    oom=0;
    rp_request(1);
    assert(rp_begin() && owned && rp_request_ms==42);
    assert(rp->stage[RP_DISPATCH]==10);
    for (int j=1;j<RP_COUNT;j++) rp_mark(j);
    for (unsigned i=0;i<=RP_LIMIT;i++)
    {
        uint32_t t=1000+i*40000;
        RP_PUSH(c,i,t,9000,10,1);
        RP_PUSH(e,i,t+9100,2,29000,28000,30,24000,12,2000000,1,1);
        RP_PUSH(w,i,t+39000,20000,2004096,1,1,i!=3);
    }
    rp_add(RP_cache_clean,0);
    rp_add(RP_cache_clean,3);
    rp_add(RP_cache_clean,UINT32_MAX);
    rp_sample_now(0,0,0,0,0,0,30);
    rp_sample_now(100,0,0,0,0,0,30);
    rp_sample_now(10000,250,249,248,1,1,32);
    rp_finish_sample(10001,250,250,250,1,0,32);
    assert(rp->samples==3);
    rp->cpu_us=1000;
    rp->cpu[0]=400;
    rp->cpu[3]=600;
    assert(rp->nc==385 && rp->e[383].frame==383);
    lj_wait_ready=1;
    fail=1;
    rp_dump(stdout);
    fail=0;
    rp_dump(stdout);
    rp_end();
    assert(!rp && !owned);
    rp_menu=1;
    rp_request(0);
    rp_begin();
    assert(rp_on && !rp->nc && !rp->ne && !rp->nw);
    rp_end();
    assert(!owned);
}
