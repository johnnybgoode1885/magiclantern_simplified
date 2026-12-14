#include <assert.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#define TSKMON_MAX_TASKS 128
typedef struct {unsigned microseconds;} taskload_t;
static int RECORDING,lv,fail,allocs,force_oom;
static uint32_t now;
static unsigned get_us_clock(void){return now+=30;}
static int get_current_task_id(void){return 2;}
static const char *get_task_name_from_id(unsigned i){return i==1?"idle":"other";}
static void tskmon_update_loads(taskload_t *p){p[1].microseconds=90000;p[2].microseconds=10000;}
static void *fio_malloc(unsigned n){if(force_oom)return NULL;allocs++;return malloc(n);}
static void fio_free(void *p){allocs--;free(p);}
struct ptp_msg {unsigned param[5], param_count;};
struct ptp_context {void *handle; int (*send_data)(void*,void*,int,int,int,int,int);};
#include "../reuse.h"
static unsigned count,seed;
static int send_part(void *h,void *buf,int len,int total,int x,int y,int z)
{
    if(fail)return 1;
    assert(total==(count?0:16777216));
    for(unsigned i=0;i<(unsigned)len/4;i++)
        assert(((uint32_t*)buf)[i]==(0x5d4b1330u^((i+8*(seed+count))*0x9e3779b1u)));
    ++count;
    return 0;
}
int main(void)
{
    struct ptp_context ctx={NULL,send_part};
    struct ptp_msg r={0};
    #define call(cmd) (r.param_count=0,reuse_request(&ctx,REUSE+(cmd),&r))
    assert(!call(0x101));
    force_oom=1; assert(!call(1)); force_oom=0;
    for(unsigned cap=1;cap<=4;cap*=2){
        assert(call(cap)&&allocs==1);
        assert(!call(8)); now+=150000;
        assert(call(8)&&r.param[2]==90000&&r.param[4]==10000);
        for(unsigned s=0;s<=6;s++){
            count=0;seed=255;
            int ok=call((seed<<8)|(s<<4)|3);
            assert(ok==((65536u<<s)<=cap*1048576));
            if(ok)assert(count==256u>>s&&allocs==1&&r.param[3]==count);
        }
        fail=1;assert(!call(0x103)&&!allocs);fail=0;
    }
    assert(call(1));RECORDING=1;assert(!call(0x103)&&!allocs);
    RECORDING=0;assert(call(2)); assert(call(0)&&!allocs);
    puts("reuse tests passed");
}
