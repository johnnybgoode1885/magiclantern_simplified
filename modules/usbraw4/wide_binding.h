#ifndef WIDE_BINDING_H
#define WIDE_BINDING_H
#include "wide_reply.h"
/* Offline serial owner on the encoder CPU. Local tokens are not present in
 * stock messages. Pass the immutable token saved at submit, never reconstruct
 * an old notification's identity by looking up the current job. On timeout
 * pin until teardown. Caller validates list ownership before reading it. */
enum wb_phase { WB_EMPTY, WB_RUNNING, WB_POSTED, WB_RETIRED, WB_PINNED };
struct wb_owner {
    uint32_t token,side,src,dst,first,total,reply;
    enum wb_phase state;
};
static inline int wb_bind(struct wb_owner *o,uint32_t token,uint32_t side,
                          const uint32_t *desc,const uint32_t *list)
{
    if(!o || !desc || !list || side>1 || !token || token<=o->token ||
       (o->state!=WB_EMPTY && o->state!=WB_RETIRED)) return 0;
    const uint32_t *d=desc+side;
    if(d[10]!=2 || d[9]!=(uint32_t)(uintptr_t)list ||
       !list[1] || list[1]>=0x1000000u || !list[3] ||
       list[3]>0x1000000u-list[1]) return 0;
    struct wc_expected x={0,d[0],list[0],list[1]+list[3]};
    uint32_t event[]={0,0,x.src,x.dst,list[2],4};
    if(!wc_pair_length(&x,event,0,list[1],0,list[1],7)) return 0;
    *o=(struct wb_owner){token,side,x.src,x.dst,list[1],x.capacity,0,WB_RUNNING};
    return 1;
}
static inline int wb_post(struct wb_owner *o,uint32_t token,uint32_t side,
                          const volatile uint32_t *local,uint32_t addr,uint32_t result[2])
{
    if(!o || o->state!=WB_RUNNING || o->token!=token || o->side!=side ||
       !addr || (addr&3) || !result) return 0;
    struct wr_reply r=wr_validate(local,side,o->first,o->total,result[0],result[1]);
    result[0]=r.bytes;
    result[1]=r.error;
    o->reply=addr;
    o->state=r.error?WB_PINNED:WB_POSTED;
    return 1;
}
static inline int wb_retire(struct wb_owner *o,uint32_t token,uint32_t addr)
{
    if(!o || o->state!=WB_POSTED || o->token!=token || o->reply!=addr) return 0;
    o->reply=0;
    o->state=WB_RETIRED;
    return 1;
}
/* Retire producer bookkeeping only. Caller serializes against new commands
 * and checks transport acceptance. Neither the reply nor the encoded buffer
 * may be reclaimed here. A failed transfer needs teardown. */
static inline int wb_handoff(struct wb_owner *o,uint32_t token,uint32_t addr,int accepted)
{
    if(!o || o->state!=WB_POSTED || o->token!=token || o->reply!=addr) return 0;
    if(!accepted){ o->state=WB_PINNED; return 0; }
    return wb_retire(o,token,addr);
}
static inline void wb_timeout(struct wb_owner *o,uint32_t token)
{
    if(o && o->token==token && (o->state==WB_RUNNING || o->state==WB_POSTED))
        o->state=WB_PINNED;
}
#endif
