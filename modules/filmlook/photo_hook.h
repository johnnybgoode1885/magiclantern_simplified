#pragma once
/* ML's clock loses 1.05 s if nobody reads it that long, and grain takes about 3 s. */
#define PHOTO_TICK() get_ms_clock()
#include "photo_grain.h"
#include "photo_halo.h"
/* Puts glow and grain into the photo in memory, right before Canon compresses it. RAM only: a
 * copy of the handler table and one pointer to it. The RAW file is not touched. */
static uint32_t photo_matrix[2][PHOTO_WORDS],photo_at[2],photo_id,photo_seen[8];
static struct photo_grain *photo_work;
static struct photo_glow *photo_map;
static int photo_grain_amount,photo_glow_amount;
static int photo_level=-1,photo_gray=-1,photo_busy,photo_count,photo_ms;

/* For other modules: Night Sight photos get no film grain. Hold from before the first shot
 * until its JPEGs are saved. HDR+ needs no hold: it merges CR2 files, which never have grain. */
static int photo_held;
void film_grain_hold(int hold) {__atomic_store_n(&photo_held,hold,__ATOMIC_SEQ_CST);}

static void photo_paint(int pair) {
    struct photo p;
    if(!photo_find(&p,pair)) return;
    if(p.strips && !photo_grain_amount) return;
    uint32_t a=p.address|0x40000000u;
    /* A second JPEG of the same photo reads the same memory: one coat of grain is enough. */
    if(photo_id!=p.id) {photo_id=p.id;for(int i=0;i<8;i++) photo_seen[i]=0;}
    if(photo_seen[p.strip]==a) return;
    photo_seen[p.strip]=a;
    unsigned t=get_ms_clock();
    uint32_t *pixels=(uint32_t *)(uintptr_t)a;
    /* Independent strips have no neighbouring pixels at their boundaries. */
    if(photo_glow_amount && !p.strips)
        photo_halation(photo_map,pixels,p.width,p.rows,photo_glow_amount,photo_gray);
    if(photo_grain_amount) photo_rows(photo_work,pixels,p.width,p.rows);
    __sync_synchronize();
    photo_ms=get_ms_clock()-t;
    photo_count++;
}

static uintptr_t photo_run(int pair,uintptr_t a,uintptr_t b,uintptr_t c,uintptr_t d) {
    /* Never let overlapping starts share the scratch buffers. */
    int acquired=!__atomic_exchange_n(&photo_busy,1,__ATOMIC_SEQ_CST);
    if(acquired) {
        if(__atomic_load_n(&photo_level,__ATOMIC_SEQ_CST)>0 &&
           !__atomic_load_n(&photo_held,__ATOMIC_SEQ_CST)) photo_paint(pair);
#ifdef PHOTO_LOG
        PHOTO_LOG(pair);
#endif
        __atomic_store_n(&photo_busy,0,__ATOMIC_SEQ_CST);
    }
    return ((uintptr_t (*)(uintptr_t,uintptr_t,uintptr_t,uintptr_t))(uintptr_t)photo_machine[pair].start)(a,b,c,d);
}
static uintptr_t photo_start(uintptr_t a,uintptr_t b,uintptr_t c,uintptr_t d) {return photo_run(0,a,b,c,d);}
static uintptr_t photo_start_pair(uintptr_t a,uintptr_t b,uintptr_t c,uintptr_t d) {return photo_run(1,a,b,c,d);}

static int photo_swap(int pair,uint32_t from,uint32_t to) {
    return __atomic_compare_exchange_n((uint32_t *)(uintptr_t)(photo_at[pair]+16),&from,to,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
}

static void photo_remove(void) {
    __atomic_store_n(&photo_level,0,__ATOMIC_SEQ_CST);
    for(int n=0;n<2;n++) if(photo_at[n]) {
        __atomic_store_n(&photo_matrix[n][PHOTO_WORD],photo_machine[n].start,__ATOMIC_RELEASE);
        photo_swap(n,(uintptr_t)photo_matrix[n],photo_machine[n].table);
        photo_at[n]=0;
    }
    if(!photo_work || __atomic_load_n(&photo_busy,__ATOMIC_SEQ_CST)) return;     /* the next call frees it */
    msleep(20);                                          /* a call already on its way */
    if(__atomic_load_n(&photo_busy,__ATOMIC_SEQ_CST)) return;
    if(photo_map) {free(photo_map);photo_map=NULL;}
    free(photo_work);
    photo_work=NULL;
}

/* From the module's own task. Returns 0 if it cannot run on this camera. */
static int photo_effects(int level,int gray,int glow) {
    if(glow<0 || glow>3) glow=0;
    if(level<0) level=0;
    if(level>GRAIN_MAX) level=GRAIN_MAX;
    int setting=level+64*glow;
    if(!setting) {if(photo_at[0] || photo_at[1] || photo_work) photo_remove();return 1;}
    if(photo_at[0] && setting==__atomic_load_n(&photo_level,__ATOMIC_SEQ_CST) && gray==photo_gray) return 1;
    /* Disable new work and defer any reconfiguration until the current frame finishes. */
    __atomic_store_n(&photo_level,0,__ATOMIC_SEQ_CST);
    if(__atomic_load_n(&photo_busy,__ATOMIC_SEQ_CST)) return 1;
    if(!photo_at[0]) {
        if(!photo_firmware() || !photo_object(0,PHOTO_TABLE) || !photo_object(1,PHOTO_PAIR_TABLE)) return 0;
        if(!photo_work) {
            photo_work=malloc(sizeof(*photo_work));
            if(!photo_work) return 0;
        }
        photo_work->seed=get_ms_clock()|1;
        photo_gray=-1;
        for(int n=0;n<2;n++) for(unsigned i=0;i<photo_machine[n].inputs*PHOTO_STATES*2;i++)
            photo_matrix[n][i]=PHOTO_READ(photo_machine[n].table+4*i);
        photo_matrix[0][PHOTO_WORD]=(uintptr_t)photo_start;
        photo_matrix[1][PHOTO_WORD]=(uintptr_t)photo_start_pair;
    }
    if(glow && !photo_map) {
        photo_map=malloc(sizeof(*photo_map));
        if(!photo_map) {photo_remove();return 0;}
    }
    if(level) {
        if(gray!=photo_gray || !photo_grain_amount) photo_tile(photo_work,gray);
        photo_strength(photo_work,level);
    }
    photo_gray=gray;
    photo_grain_amount=level;
    photo_glow_amount=glow;
    __atomic_store_n(&photo_level,setting,__ATOMIC_SEQ_CST);
    if(!photo_at[0]) for(int n=0;n<2;n++) {
        photo_at[n]=photo_object(n,photo_machine[n].table);
        if(!photo_at[n] || !photo_swap(n,photo_machine[n].table,(uintptr_t)photo_matrix[n])) {
            photo_at[n]=0;photo_remove();return 0;
        }
    }
    return 1;
}

/* Existing standalone grain probe. */
static inline int photo_update(int level,int gray) {return photo_effects(level,gray,0);}
