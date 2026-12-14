#ifndef WIDE_REPLY_H
#define WIDE_REPLY_H
#include "wide_snapshot.h"
/* Offline producer-side prototype, only for a verified two-entry list.
 * Preserve the stock result layout and fail closed without a valid extent.
 * Caller supplies the current job's immutable sizes and local engine view.
 * Never dereference a descriptor after dispatch releases it. */
struct wr_reply { uint32_t bytes,error; };
static inline struct wr_reply wr_validate(const volatile uint32_t *local,
                                          uint32_t side,uint32_t first,uint32_t total,
                                          uint32_t bytes,uint32_t error)
{
    struct wr_reply bad={0,1};
    if(!local || side>1 || !first || first>=total || total>0x1000000u ||
       ((first|total)&4095u) || error || bytes<4 || bytes>total) return bad;
    for(unsigned i=0;i<2;i++){
        struct ws_sample s=ws_observe(local,side);
        if(s.flags!=7 || s.error || s.bytes!=bytes || s.regions!=2 ||
           s.capacity!=total || s.index!=(bytes>first) ||
           s.armed!=(bytes>first?total:first)) return bad;
    }
    return (struct wr_reply){bytes,0};
}
#endif
