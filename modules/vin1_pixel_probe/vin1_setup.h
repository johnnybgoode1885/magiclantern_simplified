/* Single-Vin1 private graph setup. Caller holds both graph locks and owns
 * no other modules. Native leaves only: no lock-taking public wrappers. */
#ifndef VIN1_SETUP_H
#define VIN1_SETUP_H
#include <stdint.h>
enum { VU_OK=0,VU_INVALID=-20,VU_OWNER=-21,VU_NOT_READY=-22,VU_NATIVE=-23,VU_BUSY=-24 };
struct vin1_setup_state { uint32_t attempted,started,complete; int last_error; };
struct vin1_setup_ops {
    int (*read_global)(uint32_t *);
    int (*bind)(volatile uint32_t *,uint32_t,uint32_t *);
    int (*pending)(uint32_t *,uint32_t);
    int (*current)(volatile uint32_t *,uint32_t);
    int (*clear_global_input)(uint32_t *,uint32_t);
    int (*connection)(volatile uint32_t *,uint32_t);
    int (*start)(volatile uint32_t *,uint32_t);
    int (*activate)(uint32_t *);
    int (*advance)(volatile uint32_t *,uint32_t);
};
static inline int vin1_setup(struct vin1_setup_state *s,uint32_t *graph,
                             volatile uint32_t *node,uint32_t *descriptor,
                             const struct vin1_setup_ops *o)
{
    if (!s || !graph || !node || !descriptor || !o || !o->read_global || !o->bind ||
        !o->pending || !o->current || !o->clear_global_input || !o->connection ||
        !o->start || !o->activate || !o->advance) return VU_INVALID;
    if (s->attempted) return VU_BUSY;
    uint32_t owner=(uint32_t)(uintptr_t)graph;
    if (node[1]!=0x08000001 || node[2]!=owner) return VU_OWNER;
    uint32_t ready=0;
    if (o->read_global(&ready) || !(ready&0x80000000u)) return VU_NOT_READY;
    s->attempted=1;
    s->last_error=o->bind(node,owner,descriptor);
    if (s->last_error) return VU_NATIVE;
    s->last_error=o->pending(graph,0x220000);
    if (s->last_error) return VU_NATIVE;
    s->last_error=o->current(node,owner);
    if (s->last_error!=0 && s->last_error!=1) return VU_NATIVE;
    if (s->last_error==1) {
        s->last_error=o->clear_global_input(graph,1);
        if (s->last_error) return VU_NATIVE;
    }
    if (((uint8_t *)graph)[17]) {
        s->last_error=o->connection(node,owner);
        if (s->last_error) return VU_NATIVE;
        ((uint8_t *)graph)[17]=0;
    }
    /* A failing start may have touched hardware: retain owner/backing. */
    s->started=1;
    s->last_error=o->start(node,owner);
    if (s->last_error) return VU_NATIVE;
    s->last_error=o->activate(graph);
    if (s->last_error) return VU_NATIVE;
    s->last_error=o->advance(node,owner);
    if (s->last_error) return VU_NATIVE;
    graph[6]=graph[5]; graph[5]=0;
    s->complete=1;
    return VU_OK;
}
#endif
