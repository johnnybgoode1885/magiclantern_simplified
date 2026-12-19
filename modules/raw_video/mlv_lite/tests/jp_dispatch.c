#include <assert.h>
#include <stdio.h>
#include "../jp_recorder.h"
static unsigned direct_mode;
void jp_reset_queue(unsigned direct){direct_mode=direct;}
unsigned jp_poll(void){return JP_RUNNING;}
enum { RR_QUEUED=1, RR_STARTING=2 };
static int restart_phase,raw4k_enabled=1,raw_lossless,fhd_retiring,restart_parked=1;
static int ml_rec_request,session_active,ml_only,ready=1,runs,freed,blocked,clock_ms;
static int restart_idle(void){return ready&&!ml_rec_request&&!session_active;}
static int movie_is_4k25(void){return 1;}
static int raw_lv_is_enabled(void){return 0;}
static int get_ms_clock(void){return clock_ms;}
static unsigned cli(void){return 1;}
static void sei(unsigned u){assert(u);}
static void msleep(unsigned ms){clock_ms+=ms;}
#include "../jp_dispatch.h"
static unsigned send(unsigned action){
    struct jp_request r={.action=action,.page=1};
    assert(jp_control(JP_EVENT,&r)==ML_CBR_STOP);
    return r.state;
}
void jp_record_pair(void){
    assert(ml_only&&session_active&&jp_state==JP_RUNNING);
    assert(send(JP_SUBMIT)==JP_DENIED&&send(JP_CLOSE)==JP_RUNNING);
    ++runs;
}
int jp_export(struct jp_request *r){
    assert(jp_reading);
    if(r->page==113)r->value[0]=1;
    return r->page==1||r->page==113;
}
int jp_dispose(void){++freed;return !blocked;}
int main(void){
    assert(send(JP_PAGE)==JP_IDLE);
    restart_phase=RR_QUEUED;
    assert(send(JP_SUBMIT)==JP_DENIED);
    restart_phase=0;
    assert(send(JP_SUBMIT)==JP_PENDING);
    clock_ms+=251;
    assert(!jp_dispatch()&&!runs&&jp_state==JP_DENIED);
    assert(send(JP_SUBMIT)==JP_PENDING);
    ml_rec_request=1;
    assert(!jp_dispatch()&&!runs&&ml_rec_request);
    ml_rec_request=0;
    assert(send(JP_SUBMIT)==JP_PENDING&&send(JP_SUBMIT)==JP_DENIED);
    assert(jp_dispatch()&&runs==1&&session_active&&ml_only);
    assert(send(JP_PAGE)==JP_READY&&jp_dispatch()&&runs==1);
    assert(send(JP_CLOSE)==JP_DONE&&freed==1);
    assert(!jp_dispatch()&&!session_active&&!ml_only);
    assert(send(JP_SUBMIT_RAW)==JP_PENDING&&direct_mode&&jp_dispatch()&&runs==2);
    clock_ms+=30001;
    assert(!jp_dispatch()&&!ml_only&&freed==2);
    assert(send(JP_SUBMIT)==JP_PENDING&&!direct_mode&&jp_dispatch()&&runs==3);
    struct jp_request request={.action=JP_PAGE,.page=113};
    jp_control(JP_EVENT,&request);
    assert(request.value[0]&&jp_attached);
    clock_ms+=30001;
    assert(jp_dispatch()&&jp_state==JP_READY&&freed==2);
    assert(send(JP_CLOSE)==JP_DONE&&!jp_dispatch()&&freed==3);
    blocked=1;
    assert(send(JP_SUBMIT)==JP_PENDING&&jp_dispatch()&&runs==4);
    assert(send(JP_CLOSE)==JP_PINNED&&jp_dispatch()&&ml_only);
    assert(send(JP_SUBMIT)==JP_DENIED&&runs==4);
    puts("Recorder dispatch: queue, races, expiry, ownership and pinned failure passed");
}
