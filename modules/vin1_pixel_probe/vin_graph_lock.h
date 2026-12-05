#ifndef VIN_GRAPH_LOCK_H
#define VIN_GRAPH_LOCK_H
#include <stdint.h>
enum { VL_OK=0,VL_INVALID=-1,VL_BUSY=-2,VL_TAKE=-3,VL_GIVE=-4,VL_UNCERTAIN=-5 };
struct vin_graph_locks { uint32_t handle[2],held,uncertain; };
struct vin_lock_ops { int (*take)(uint32_t,uint32_t); int (*give)(uint32_t); };
static inline int vin_graph_unlock(struct vin_graph_locks *s,const struct vin_lock_ops *o)
{
    if (!s || !o || !o->give) return VL_INVALID;
    if (s->uncertain) return VL_UNCERTAIN;
    int result=VL_OK;
    for (unsigned i=2;i;--i) {
        unsigned bit=1u<<(i-1);
        if (!(s->held&bit)) continue;
        if (o->give(s->handle[i-1])) { s->uncertain|=bit; result=VL_GIVE; }
        else s->held&=~bit;
    }
    return result;
}
static inline int vin_graph_lock(struct vin_graph_locks *s,const struct vin_lock_ops *o,
                                  uint32_t private_sem,uint32_t global_sem)
{
    if (!s || !o || !o->take || !o->give || !private_sem || !global_sem ||
        (private_sem|global_sem)&1 || private_sem==global_sem) return VL_INVALID;
    if (s->uncertain) return VL_UNCERTAIN;
    if (s->held) return VL_BUSY;
    s->handle[0]=private_sem; s->handle[1]=global_sem;
    for (unsigned i=0;i<2;++i) {
        if (o->take(s->handle[i],20)) {
            int cleanup=vin_graph_unlock(s,o);
            return cleanup ? cleanup : VL_TAKE;
        }
        s->held|=1u<<i;
    }
    return VL_OK;
}
#endif
