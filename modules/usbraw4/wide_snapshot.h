#ifndef WIDE_SNAPSHOT_H
#define WIDE_SNAPSHOT_H
#include "wide_complete.h"
/* Offline prototype. Each outstanding request owns a different mailbox.
 * The caller serializes access and guarantees job lifetime, cache visibility,
 * stable same-engine state during callback and separate DMA idle checks.
 * Never use a polled state after callback return to accept an earlier event. */
struct ws_ticket {
    struct wc_expected job;
    uint32_t epoch, token, side, first;
};
struct ws_sample {
    uint32_t flags, index, regions, armed, capacity, bytes, error;
};
struct ws_box {
    struct ws_ticket ticket;
    struct ws_sample sample;
    uint32_t event[6], state;
};
enum { WS_ARMED=1, WS_DONE, WS_TAKEN, WS_FAULT };

static inline int ws_arm(struct ws_box *box,const struct ws_ticket *t)
{
    if(!box || !t || !t->epoch || !t->token || t->side>1 ||
       (box->state && box->state!=WS_TAKEN)) return 0;
    /* No recycling the previous identity. The caller must also avoid ABA
     * across older jobs by issuing monotonically increasing tokens per epoch. */
    if(box->state==WS_TAKEN && box->ticket.epoch==t->epoch &&
       t->token<=box->ticket.token) return 0;
    uint32_t e[]={0,t->job.tag,t->job.src,t->job.dst,t->job.dst+t->first,4};
    if(!wc_pair_length(&t->job,e,0,t->first,0,t->first,7)) return 0;
    box->ticket=*t;
    box->state=WS_ARMED;
    return 1;
}
static inline struct ws_sample ws_observe(const volatile uint32_t *base,unsigned side)
{
    const volatile uint32_t *list=base+0x6c/4+side*5;
    const volatile uint32_t *result=base+0xa8/4+side*2;
    return (struct ws_sample){base[0x54/4+side],list[0],list[1],list[3],list[4],
                              result[0],result[1]};
}
static inline int ws_valid(const struct ws_ticket *t,const struct ws_sample *s,
                            const uint32_t *e)
{
    return s->regions==2 && s->capacity==t->job.capacity && !s->error &&
        s->bytes==e[5] && wc_pair_length(&t->job,e,0,t->first,s->index,s->armed,s->flags);
}
static inline int ws_capture(struct ws_box *box,uint32_t epoch,uint32_t token,
                              const volatile uint32_t *base,const uint32_t *event,
                              uint32_t status)
{
    if(!box || box->ticket.epoch!=epoch || box->ticket.token!=token) return 0;
    if(box->state!=WS_ARMED || status || !base || !event || box->ticket.side>1){
        box->state=WS_FAULT;
        return 0;
    }
    struct ws_sample before=ws_observe(base,box->ticket.side);
    for(unsigned i=0;i<6;i++) box->event[i]=event[i];
    box->sample=ws_observe(base,box->ticket.side);
    if(!ws_valid(&box->ticket,&before,box->event) ||
       !ws_valid(&box->ticket,&box->sample,box->event)){
        box->state=WS_FAULT;
        return 0;
    }
    box->state=WS_DONE;
    return 1;
}
static inline uint32_t ws_take(struct ws_box *box,uint32_t epoch,uint32_t token)
{
    if(!box || box->state!=WS_DONE || box->ticket.epoch!=epoch ||
       box->ticket.token!=token) return 0;
    if(!ws_valid(&box->ticket,&box->sample,box->event)){
        box->state=WS_FAULT;
        return 0;
    }
    box->state=WS_TAKEN;
    return box->event[5];
}
#endif
