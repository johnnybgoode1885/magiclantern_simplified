#ifndef VIN_PLANE_CHANNELS_H
#define VIN_PLANE_CHANNELS_H
#include <stdint.h>
enum { VP_OK=0,VP_INVALID=-1,VP_BUSY=-2,VP_LOCK=-3,VP_ALLOC=-4,VP_FREE=-5,VP_UNLOCK=-6 };
struct vin_plane_channels { uint32_t id[3], used, lock_uncertain; };
struct vin_plane_ops {
    int (*take)(uint32_t,uint32_t);
    int (*give)(uint32_t);
    uint32_t (*allocate)(uint32_t,uint32_t,uint32_t);
    int (*release)(uint32_t);
};
static inline int vp_ops_valid(const struct vin_plane_ops *o,uint32_t semaphore)
{ return o && o->take && o->give && o->allocate && o->release && semaphore && !(semaphore&1); }
static inline int vp_free_locked(struct vin_plane_channels *s,const struct vin_plane_ops *o)
{
    int error=VP_OK;
    for (unsigned i=0;i<3;++i) if (s->used&(1u<<i)) {
        if (o->release(s->id[i])) error=VP_FREE;
        else { s->used&=~(1u<<i); s->id[i]=0xff; }
    }
    return error;
}
static inline int vp_unlock(struct vin_plane_channels *s,const struct vin_plane_ops *o,
                            uint32_t sem,int result)
{
    if (o->give(sem)) { s->lock_uncertain=1; return VP_UNLOCK; }
    return result;
}
static inline int vin_planes_acquire(struct vin_plane_channels *s,
                                     const struct vin_plane_ops *o,uint32_t sem,
                                     const uint32_t bases[3],const uint32_t pitches[3])
{
    if (!s || !bases || !pitches || !vp_ops_valid(o,sem)) return VP_INVALID;
    if (s->used || s->lock_uncertain) return VP_BUSY;
    for (unsigned i=0;i<3;++i)
        if (bases[i]>=0x40000000 || bases[i]&255 || pitches[i]<512 ||
            pitches[i]&511) return VP_INVALID;
    if (o->take(sem,20)) return VP_LOCK;
    int result=VP_OK;
    for (unsigned i=0;i<3;++i) {
        uint32_t channel=o->allocate(0,pitches[i],bases[i]);
        unsigned duplicate=0;
        for (unsigned j=0;j<i;++j) duplicate|=s->id[j]==channel;
        if (channel<90 || channel>=158 || duplicate) { result=VP_ALLOC; break; }
        s->id[i]=channel; s->used|=1u<<i;
    }
    if (result) { int cleanup=vp_free_locked(s,o); if (cleanup) result=cleanup; }
    return vp_unlock(s,o,sem,result);
}
static inline int vin_planes_release(struct vin_plane_channels *s,
                                     const struct vin_plane_ops *o,uint32_t sem,
                                     int detached_and_idle)
{
    if (!s || !vp_ops_valid(o,sem)) return VP_INVALID;
    if (!detached_and_idle || s->lock_uncertain) return VP_BUSY;
    if (!s->used) return VP_OK;
    if (o->take(sem,20)) return VP_LOCK;
    return vp_unlock(s,o,sem,vp_free_locked(s,o));
}
#endif
