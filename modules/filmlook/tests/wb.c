/* Film white balance against a camera that answers late, refuses or crashes. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#define CONFIG_INT(key,name,value) int name=value
enum { WB_AUTO=0,WB_CLOUDY=2,WB_KELVIN=9,KELVIN_MIN=1500,KELVIN_MAX=15000 };
enum { PROP_WB_MODE_LV,PROP_WB_KELVIN_LV,PROP_WB_MODE_PH,PROP_WB_KELVIN_PH };
static int ml_shutdown_requested,RECORDING,refuse,sent[4],cam[4]={WB_AUTO,5200,WB_CLOUDY,4800};
static struct {int job_state;} lens_info;
static unsigned clock_ms=5000,writes,due;
#define get_ms_clock() clock_ms
static void prop_request_change(int p,const int *v,int len) {
    assert(len==4 && !RECORDING && !lens_info.job_state && !ml_shutdown_requested);
    writes++;sent[p]=*v;due=clock_ms+200;
}
static void lens_set_kelvin(int k) {
    int m=WB_KELVIN;
    prop_request_change(0,&m,4);prop_request_change(1,&k,4);
    prop_request_change(2,&m,4);prop_request_change(3,&k,4);
}
#include "../wb.h"
static void run(int want,int key,int ms) {
    for(int t=0;t<ms;t+=10) {
        clock_ms+=10;
        if(due && clock_ms>=due) {due=0;for(int i=0;i<4;i++) if(!refuse) {cam[i]=sent[i];wb_event(i,&cam[i]);}}
        wb_poll(want,key);
    }
}
static void hand(int m0,int k0,int m1,int k1) {
    int v[]={m0,k0,m1,k1};
    for(int i=0;i<4;i++) {cam[i]=sent[i]=v[i];wb_event(i,&cam[i]);}
}
static int is(int m0,int k0,int m1,int k1) {return cam[0]==m0 && cam[1]==k0 && cam[2]==m1 && cam[3]==k1;}
int main(void) {
    run(5500,0,100);assert(!writes);                     /* camera state not known yet */
    hand(0,5200,2,4800);
    run(0,0,100);assert(!writes);
    RECORDING=1;run(5500,0,100);RECORDING=0;
    lens_info.job_state=1;run(5500,0,100);lens_info.job_state=0;assert(!writes);
    run(5500,0,500);assert(is(9,5500,9,5500) && !wb_failed);
    unsigned n=writes;run(5500,0,5000);assert(writes==n);
    run(3200,1,500);assert(is(9,3200,9,3200));
    run(0,9,500);assert(is(0,5200,2,4800) && !wb_set);   /* both came back */
    n=writes;run(0,9,3000);assert(writes==n);

    /* Off and on faster than the camera answers. */
    run(5500,0,500);run(0,0,20);run(5500,0,500);run(0,0,500);assert(is(0,5200,2,4800));
    /* Dialed quickly through stocks, off before the last answer. */
    run(5500,0,20);run(3200,1,20);run(5500,2,20);run(0,2,1000);assert(is(0,5200,2,4800));

    /* A change by hand stays, until another stock. Then it is the one to restore. */
    run(5500,0,500);hand(9,4000,9,5500);
    n=writes;run(5500,0,3000);assert(writes==n && cam[1]==4000);
    run(0,0,500);assert(is(9,4000,2,4800));
    run(5500,0,500);hand(1,4100,1,4100);run(5500,3,500);assert(is(9,5500,9,5500));
    run(0,3,500);assert(is(1,4100,1,4100));

    /* Power off with a film on. The next start brings the old one back. */
    run(3200,1,500);wb_key=-1;wb_waiting=0;wb_seen=0;
    run(0,1,100);assert(cam[1]==3200);
    hand(cam[0],cam[1],cam[2],cam[3]);run(0,1,500);assert(is(1,4100,1,4100) && !wb_set);

    refuse=1;run(5500,0,3000);assert(wb_failed && is(1,4100,1,4100));
    n=writes;run(5500,0,3000);assert(writes==n);
    run(0,0,3000);assert(writes==n && !wb_failed);
    ml_shutdown_requested=1;refuse=0;run(5500,0,500);assert(writes==n);
    puts("Film white balance passed");
}
