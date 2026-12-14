#pragma once
#include <stdint.h>
enum { PRE=4, POST=1, SLOTS=PRE+POST+1, TILES=8*4 };
struct storm_window {
    unsigned first,next,count,marked,trigger,tail;
    uint32_t tick[SLOTS],cost[SLOTS],base[SLOTS];
    unsigned baseline[TILES], seen, peak;
};

/* Sample a consistent Bayer phase. Average 32 samples in each tile.
 * Compare against a slowly moving baseline with a noise floor. */
static int flash(struct storm_window *w, const uint16_t *raw) {
    unsigned changed=0,peak=0;
    for(unsigned j=0;j<TILES;j++) {
        unsigned sum=0;
        for(unsigned y=0;y<4;y++) for(unsigned x=0;x<8;x++) {
            unsigned row=36+(j/8)*176+40*y,col=48+(j%8)*216+26*x;
            sum+=raw[row*1824+col]+raw[row*1824+col+1];
        }
        unsigned mean=sum/64,ref=w->baseline[j];
        unsigned delta=mean>ref?mean-ref:0;
        if(delta>peak) peak=delta;
        if(delta>600 && delta>ref/6) changed++;
        w->baseline[j]=w->seen ? (7*ref+mean+4)/8 : mean;
    }
    w->peak=peak;
    return ++w->seen>6 && (changed>=3 || (changed && peak>2300));
}

/* DMA is only issued into next. Rejecting a copy never publishes a slot. */
static int commit_frame(struct storm_window *w, uint32_t tick,uint32_t cost,uint32_t base,int hit) {
    if(w->marked && !w->tail) return -1;
    if(w->count) {
        uint32_t dt=tick-w->tick[(w->next+SLOTS-1)%SLOTS];
        if(dt<18000 || dt>90000) return -1;
    }
    w->tick[w->next]=tick;
    w->cost[w->next]=cost;
    w->base[w->next]=base;
    w->next=(w->next+1)%SLOTS;
    w->count++;
    if(w->marked) return !--w->tail;
    if(hit) {
        w->marked=1;w->trigger=w->count-1;w->tail=POST;
    } else if(w->count>PRE) {
        w->first=(w->first+1)%SLOTS;w->count--;
    }
    return 0;
}

static void header(const struct storm_window *w, uint32_t *words) {
    for(int k=0;k<128;k++) words[k]=0;
    words[0]=0x31545342; /* BST1 little endian */
    words[1]=1824;words[2]=774;words[3]=3648;
    words[4]=w->count;words[5]=w->trigger;
    for(unsigned i=0;i<w->count;i++) {
        unsigned j=(w->first+i)%SLOTS;
        words[8+i*3]=w->tick[j];
        words[9+i*3]=w->cost[j];
        words[10+i*3]=w->base[j];
    }
}
