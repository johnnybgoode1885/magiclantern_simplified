/* PTP calls are serialized. Publish a pending request, never the request
 * pointer. The regular raw4k_task runs the RAM diagnostic and owns the
 * session until explicit release. A busy engine is never freed on timeout. */
static volatile unsigned jp_state, jp_when, jp_reading, jp_attached;

static int jp_ready(void)
{
    return restart_idle() && restart_phase!=RR_QUEUED && restart_phase!=RR_STARTING &&
           raw4k_enabled && !raw_lossless && movie_is_4k25() &&
           !raw_lv_is_enabled() && !fhd_retiring;
}

ml_cbr_action jp_control(const char *event, void *data)
{
    struct jp_request *r=data;
    if(!r)return ML_CBR_CONTINUE;
    if(r->action==JP_SUBMIT
#ifdef JP_ROLL
       || r->action==JP_SUBMIT_RAW
#endif
    ){
        if((jp_state!=JP_IDLE&&jp_state!=JP_DONE&&jp_state!=JP_DENIED)||!jp_ready()){
            r->state=JP_DENIED;
            return ML_CBR_STOP;
        }
        unsigned now=get_ms_clock();
        unsigned irq=cli();
        if(restart_parked&&!session_active&&!ml_rec_request&&restart_phase!=RR_QUEUED){
            jp_reset_queue(r->action==JP_SUBMIT_RAW);
            jp_when=now;
            jp_state=JP_PENDING;
            r->state=JP_PENDING;
        }else r->state=JP_DENIED;
        sei(irq);
        return ML_CBR_STOP;
    }
    unsigned irq=cli();
    unsigned state=jp_state;
    if(state==JP_RUNNING && r->action==JP_PAGE){
        jp_reading=1;
        sei(irq);
        r->state=jp_poll();
        if(r->state>=10)jp_attached=1;
        jp_reading=0;
        return ML_CBR_STOP;
    }
    if(state==JP_READY && r->action==JP_PAGE){
        jp_reading=1;
        sei(irq);
        r->state=jp_export(r)?JP_READY:JP_DENIED;
        if(r->page==113 && r->value[0])jp_attached=1;
        jp_when=get_ms_clock();
        jp_reading=0;
        return ML_CBR_STOP;
    }
    if(state==JP_READY && r->action==JP_CLOSE){
        jp_state=JP_CLOSING;
        sei(irq);
        r->state=jp_dispose()?JP_DONE:JP_PINNED;
        jp_state=r->state;
        return ML_CBR_STOP;
    }
    sei(irq);
    r->state=state;
    return ML_CBR_STOP;
}

static int jp_dispatch(void)
{
    if(jp_state==JP_PENDING){
        if(!jp_ready()||(unsigned)(get_ms_clock()-jp_when)>250){
            jp_state=JP_DENIED;
            return 0;
        }
        unsigned irq=cli();
        if(ml_rec_request||session_active){
            jp_state=JP_DENIED;
            sei(irq);
            return 0;
        }
        session_active=ml_only=1;
        jp_attached=0;
        jp_state=JP_RUNNING;
        sei(irq);
        jp_record_pair();
        jp_when=get_ms_clock();
        jp_state=JP_READY;
    }
    /* Before bulk export, no transport handler can be using these
     * buffers. Reap an abandoned request even if USB disconnected. */
    if(jp_state==JP_READY){
        unsigned now=get_ms_clock();
        unsigned irq=cli();
        int expired=jp_state==JP_READY&&!jp_reading&&!jp_attached&&
            (int32_t)(now-jp_when)>30000;
        if(expired)jp_state=JP_CLOSING;
        sei(irq);
        if(expired)jp_state=jp_dispose()?JP_DONE:JP_PINNED;
    }
    if(jp_state==JP_DONE){
        unsigned irq=cli();
        ml_only=session_active=0;
        jp_state=JP_IDLE;
        sei(irq);
    }
    if(jp_state==JP_READY||jp_state==JP_CLOSING||jp_state==JP_PINNED){
        msleep(20);
        return 1;
    }
    return 0;
}
