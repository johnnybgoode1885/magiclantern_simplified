/* Offline-qualified, opt-in, rolling RAW14 frames. No Canon REC key.
 * The resident recorder owns all DMA and allocations. USB may only read
 * completed results. Do not retain any pointers into a reloadable probe. */
#include "jp_recorder.h"
#include "dryos.h"
#include "task_utils.h"
#define JP_RECORDER
#define JP_BANK
#define JP_QUEUE
#ifdef JP_ROLL
#define PAIR_COUNT jp_limit
#else
#define PAIR_COUNT 6
#endif
#define SELECT_INPUT(i) (jp_index=(i)%6)
#define UPPER_DATA (jp_input[jp_index]+112u)
#include "../../jp_pad_probe/engine.h"

static int acquisition;
static unsigned owner;

void jp_record_pair(void)
{
    memset(jp_seq,0,sizeof(jp_seq));
    owner=get_current_task_id();
    memset(words,0,sizeof(words));
    memset(jp_frames,0,sizeof(jp_frames));
    memset(previous,0,sizeof(previous));
    count=rec=stamp=launched=stamp0=held=first_start=0;
    events0[0]=events0[1]=values0[0]=values0[1]=0;
    size=bottom_size=jp_verified=jp_index=0;
    words[0][0]=4;
    acquisition=jp_acquire();
    if(acquisition!=JP_OK)return;
    jp_verified=1;
#ifdef JP_ROLL
    if(jr.direct){
        jp_direct_run();
        words[69][0]=jp_ready_count;
        words[0][0]=jr.fault;
    }else
#endif
    run();
#ifdef JP_ROLL
    if(!jp_roll_drain())pinned=1;
    raw_lv_release();msleep(350);
    jp_diag[1][0]=jr.issued;jp_diag[1][1]=jr.captured;jp_diag[1][2]=jr.peak;
    if(jr.fault || jr.captured!=jp_limit || jp_ready_count!=jr.captured ||
       raw_lv_is_enabled() || pinned){
        acquisition=jr.fault?jr.fault:JP_CHANGED;
        if(!words[0][0])words[0][0]=4;
        jp_verified=0;
    }
#else
    if(!pinned)for(unsigned i=0;i<6;i++){
        if(!parked() || !jp_safe(i) || jp_stride_hash(jp_input[i])!=jp_seq[i][2]){
            acquisition=JP_CHANGED;words[0][0]=4;jp_verified=0;
        }
    }
#endif
}

void jp_reset_queue(unsigned direct){
#ifdef JP_ROLL
    jp_roll_reset();
    jr.direct=direct;
#else
    (void)direct;
#endif
    jp_sent=jp_ready_count=0;
    memset(jp_diag,0,sizeof(jp_diag));
    memset(jp_wait,0,sizeof(jp_wait));
}
unsigned jp_poll(void){
    canon_ptp_handler h=NULL;
    if(!attached && ptp_5d4_find_operation(OP,&h)==25 &&
       !ptp_5d4_add_operation(OP,stream,0))attached=1;
    return attached?10+jp_ready_count:JP_RUNNING;
}

/* Only the serialized PTP task may attach or detach the export operation.
 * A disconnect before Close leaves results pinned until an explicit Close. */
int jp_export(struct jp_request *r)
{
#ifdef JP_ROLL
    if(words[0][0] && r->page>=71 && r->page<=89){
        static const unsigned char diag[]={2,4,5,6,7,28,29,36,37,38,39,40,41,42,47,57,58,59,86};
        memcpy(r->value,words[diag[r->page-71]],sizeof(r->value));
        return 1;
    }
    if(jr.direct && r->page==2){
        r->value[0]=0x52340202u;r->value[1]=jp_goal;r->value[2]=jr.io_error;
        return 1;
    }
    if(r->page>=2 && r->page<=67){
        unsigned n=r->page-2;
        memcpy(r->value,&jr.log[n/3][3*(n%3)],sizeof(r->value));
        return 1;
    }
#endif
    if(r->page>=13 && r->page<=18){
        memcpy(r->value,jp_seq[r->page-13],sizeof(jp_seq[0]));
    }else if(r->page==108){
        r->value[0]=acquisition;r->value[1]=owner;r->value[2]=pinned;
    }else if(r->page>=109 && r->page<=110){
        memcpy(r->value,jp_diag[r->page-109],sizeof(r->value));
    }else if(r->page>=111 && r->page<=112){
        memcpy(r->value,jp_wait+3*(r->page-111),sizeof(r->value));
    }else if(r->page==113){
#ifdef JP_ROLL
        if(jr.direct && !attached && !pinned && jp_ready_count)jp_poll();
#endif
        canon_ptp_handler h=NULL;
        if(!words[0][0]&&!pinned&&!attached&&jp_verified&&size&&bottom_size&&
            ptp_5d4_find_operation(OP,&h)==25&&!ptp_5d4_add_operation(OP,stream,0))
            attached=1;
#ifdef JP_ROLL
        if(!words[0][0] && !pinned && jp_verified && !jr.active &&
           jp_ready_count==jr.captured && !raw_lv_is_enabled())jr.tail=jr.captured;
#endif
        r->value[0]=attached;r->value[1]=jp_ready_count;r->value[2]=jp_sent;
    }else if(r->page && r->page<=107){
        memcpy(r->value,words[r->page-1],sizeof(r->value));
    }else return 0;
    return 1;
}

int jp_dispose(void)
{
#ifdef JP_ROLL
    /* A failed data operation may still have a DMA reference. */
    if(jr.direct && jr.io_error==JP_RELEASE)pinned=1;
#endif
    if(pinned)return 0;
    cleanup();
    if(attached || words[49][2])return 0;
    jp_verified=0;
    for(unsigned i=0;i<6;i++){
        if(jp_grants[i])fio_free(jp_grants[i]);
        jp_grants[i]=NULL;
        jp_input[i]=0;
    }
    return 1;
}
