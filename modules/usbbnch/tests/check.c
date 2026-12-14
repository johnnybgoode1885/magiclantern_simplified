#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <assert.h>
static int RECORDING, lv, fail;
static unsigned sent, total, chunk;
static uint32_t get_us_clock(void) {static uint32_t t=0xfffffff0; return ++t;}
#define fio_malloc malloc
#define fio_free free
struct ptp_msg {unsigned param[5], param_count;};
struct ptp_context {void *handle; int (*send_data)(void*,void*,int,int,int,int,int);};
#include "../send.h"
static int send_part(void *h,void *p,int len,int size,int x,int y,int z)
{
    assert(len == chunk && size == (sent ? 0 : total));
    if(fail) return 1;
    sent+=len;
    return fwrite(p,1,len,stdout)!=len;
}
int main(void)
{
    struct ptp_context ctx={NULL,send_part};
    struct ptp_msg r={0};
    RECORDING=1;
    assert(!bench_send(&ctx,BENCH_MAGIC+1,&r));
    RECORDING=0;
    assert(!bench_send(&ctx,BENCH_MAGIC+0x51,&r));
    fail=1; total=1<<20; chunk=65536;
    assert(!bench_send(&ctx,BENCH_MAGIC+1,&r));
    fail=0;
    for(unsigned m=1;m<=3;m++) for(unsigned s=0;s<=4;s++){
        total=1u<<(18+2*m); chunk=65536u<<s; sent=0;
        unsigned page=BENCH_MAGIC|(123<<8)|(s<<4)|m;
        assert(bench_send(&ctx,page,&r));
        assert(sent==total && r.param[0]==page && r.param[1]==total && r.param[3]==1);
    }
}
