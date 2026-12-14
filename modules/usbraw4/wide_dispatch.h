#ifndef WIDE_DISPATCH_H
#define WIDE_DISPATCH_H
#include <stdint.h>
/* Offline prototype. Serialize all calls in a coordinator. Workers only receive
 * immutable copies. Sequence/2 is the frame number, sequence%2 is the band.
 * Drain workers before resetting. Never free storage on a short write. */
#define WD_DEPTH 512u
struct wd_packet { uint32_t sequence,pool,token,bytes; };
struct wd_queue {
    struct wd_packet ready[WD_DEPTH], active[2];
    uint32_t head,count,next,failed,epoch;
};
static inline int wd_init(struct wd_queue *q,uint32_t epoch)
{
    if (!q || !epoch) return 0;
    q->head=q->count=q->next=q->failed=0;
    q->active[0].token=q->active[1].token=0;
    q->epoch=epoch;
    return 1;
}
static inline int wd_offer(struct wd_queue *q,const struct wd_packet *p)
{
    if (!q || !p || !q->epoch || q->failed || q->count>WD_DEPTH-2 ||
        q->next>UINT32_MAX-2) return 0;
    for(unsigned i=0;i<2;i++)
        if (p[i].sequence!=q->next+i || p[i].pool>3 || (p[i].pool&1)!=i ||
            !p[i].token || !p[i].bytes || p[i].bytes>0x1001000 ||
            (p[i].bytes&4095)) return 0;
    for(unsigned i=0;i<2;i++) q->ready[(q->head+q->count+i)%WD_DEPTH]=p[i];
    q->next+=2;
    q->count+=2;
    return 1;
}
static inline int wd_claim(struct wd_queue *q,unsigned card,struct wd_packet *p)
{
    if (!q || !p || card>1 || !q->count || q->failed || q->active[card].token) return 0;
    *p=q->active[card]=q->ready[q->head];
    q->head=(q->head+1)%WD_DEPTH;
    q->count--;
    return 1;
}
static inline int wd_ack(struct wd_queue *q,unsigned card,uint32_t epoch,
                         uint32_t sequence,uint32_t written,struct wd_packet *release)
{
    if (!q || !release || card>1 || epoch!=q->epoch) return 0;
    struct wd_packet *a=&q->active[card];
    if (!a->token || a->sequence!=sequence || (q->failed&(1u<<card))) return 0;
    if (written!=a->bytes) { q->failed|=1u<<card; return 0; }
    *release=*a;
    a->token=0;
    return 1;
}
#endif
