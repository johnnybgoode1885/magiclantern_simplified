#pragma once
/* The soft picture of the tape look. Every fifth line of the frame is read, blurred and written
 * back; Canon's DMA repeats it in the lines below. A field of VHS has about 240 lines, and
 * 360 samples of four pixels across the 4:3 picture are close to its 3 MHz. Color runs through a
 * slow filter and smears to the right. Line jitter is only a later start of the reading.
 * On the camera, beside a 1080p recording and on 960 words a line: 31.2 ms a frame at one line of
 * five. One of four took 37.7 ms, too late for the encoder in the model. The blur runs in a
 * task of its own at a higher priority, the DMA in another, both at the same time. */
enum { TAPE_BAND=8, TAPE_EDGE=(BURN_W*2-BURN_H*4/3)/4,  /* 4:3 */
     TAPE_NOISE=1024, TAPE_GROUPS=BURN_W/4 };
#define TAPE_FLIP 0x00800080u                           /* signed color differences to 0..255 and back */
#define TAPE_COLOR 0x00ff00ffu
#define TAPE_BIAS 0x20202020u                           /* the middle of the noise */
#ifdef __arm__
/* Modules are built small and for an older core; the camera's has packed bytes. */
#define TAPE_FAST __attribute__((target("arch=armv7-r"),optimize("O3"),noinline))
#pragma GCC push_options
#pragma GCC target("arch=armv7-r")
static inline uint32_t tape_half(uint32_t a,uint32_t b) {uint32_t r;__asm__("uhadd8 %0,%1,%2":"=r"(r):"r"(a),"r"(b));return r;}
static inline uint32_t tape_more(uint32_t a,uint32_t b) {uint32_t r;__asm__("uqadd8 %0,%1,%2":"=r"(r):"r"(a),"r"(b));return r;}
static inline uint32_t tape_less(uint32_t a,uint32_t b) {uint32_t r;__asm__("uqsub8 %0,%1,%2":"=r"(r):"r"(a),"r"(b));return r;}
/* the lower halves of a and b, the upper halves */
static inline uint32_t TAPE_LOW(uint32_t a,uint32_t b) {uint32_t r;__asm__("pkhbt %0,%1,%2,lsl #16":"=r"(r):"r"(a),"r"(b));return r;}
static inline uint32_t TAPE_HIGH(uint32_t a,uint32_t b) {uint32_t r;__asm__("pkhtb %0,%1,%2,asr #16":"=r"(r):"r"(b),"r"(a));return r;}
#pragma GCC pop_options
#else
#define TAPE_LOW(a,b) (((a)&0xffff)|(b)<<16)
#define TAPE_HIGH(a,b) ((a)>>16|((b)&0xffff0000))
#define TAPE_FAST
static inline uint32_t tape_half(uint32_t a,uint32_t b) {return (a&b)+(((a^b)&0xfefefefe)>>1);}
static inline uint32_t tape_more(uint32_t a,uint32_t b) {uint32_t r=0;for(int i=0;i<32;i+=8) {unsigned v=(a>>i&255)+(b>>i&255);r|=(v>255?255:v)<<i;}return r;}
static inline uint32_t tape_less(uint32_t a,uint32_t b) {uint32_t r=0;for(int i=0;i<32;i+=8) {int v=(int)(a>>i&255)-(int)(b>>i&255);r|=(uint32_t)(v<0?0:v)<<i;}return r;}
#endif
/* Four words (8 pixels) at a time give two brightness samples and one of color. A sample stands in
 * its second word, the first is the mean with the one before. noise: one word for four. */
static TAPE_FAST void tape_line(const uint32_t *in,uint32_t *o,const uint32_t *noise,int words) {
    uint32_t color=in[0]^TAPE_FLIP,last=0;
    const uint32_t *end=in+words;
    int first=1;
    do {
        uint32_t a=in[0],b=in[1],c=in[2],d=in[3],n=*noise++;in+=4;
        uint32_t w=tape_half(a,b),v=tape_half(c,d);
        color=tape_half(color,tape_half(color,tape_half(a^TAPE_FLIP,c^TAPE_FLIP)));
        /* brightness of the first sample in the lower half, of the second in the upper */
        w=tape_half(TAPE_LOW(w,v),TAPE_HIGH(w,v));
        w=tape_less(tape_more(w,n),TAPE_BIAS)&~TAPE_COLOR;
        a=(tape_less(tape_more(color,n),TAPE_BIAS)^TAPE_FLIP)&TAPE_COLOR;
        if(first) {last=w<<16;first=0;}
        b=tape_half(w,last>>16|w<<16);last=w;
        o[0]=a|TAPE_LOW(b,b);o[1]=a|TAPE_LOW(w,w);o[2]=a|TAPE_HIGH(b,b);o[3]=a|TAPE_HIGH(w,w);o+=4;
    } while(in!=end);
}
/* Fine grain in the brightness, long soft blotches in the color. Middle 32 of 0 to 63 a byte. */
static void tape_noise(uint32_t *to,int n,int wear,uint32_t seed) {
    int u=0,v=0;
    for(int i=0;i<n;i++) {
        int r[4];
        for(int k=0;k<4;k++) {seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;r[k]=(int)(seed>>16&255)-128;}
        u+=r[0]-u/16;v+=r[1]-v/16;                      /* about 16 groups long */
        int y=(r[2]+r[0])*(2+wear)/110,z=(r[3]+r[1])*(2+wear)/110,a=u*(2+wear)/600,b=v*(2+wear)/600;
        y=y<-32?-32:y>31?31:y;z=z<-32?-32:z>31?31:z;a=a<-32?-32:a>31?31:a;b=b<-32?-32:b>31?31:b;
        to[i]=(uint32_t)(a+32)|(uint32_t)(y+32)<<8|(uint32_t)(b+32)<<16|(uint32_t)(z+32)<<24;
    }
}
static struct tape {
    uint32_t noise[TAPE_NOISE+TAPE_GROUPS];int wear;
    struct burn *b;uint32_t p;int from,to,tall;         /* the job: whole groups of lines */
    int copy_from,copy_to;                              /* lines the CPU has done and DMA has not */
    int stop,failed,chained,slow;unsigned lines,us;
} *tape;
static uint32_t *tape_out,*tape_all;                    /* one line in the cache, alone in its cache lines */
#ifndef BURN_HOST
#define TAPE_CACHED(a) ((uint32_t *)(uintptr_t)((a)&~0x40000000u))
static struct semaphore *tape_go,*tape_done,*tape_copy,*tape_copied;
static volatile int tape_ended,tape_copier_ended;
static TAPE_FAST void tape_forget(const uint32_t *p,unsigned n) { /* what the cache still holds of an older frame */
    for(uint32_t a=(uint32_t)p&~31u;a<(uint32_t)p+n;a+=32) __asm__ volatile("mcr p15,0,%0,c7,c14,1"::"r"(a));
    __asm__ volatile("dsb");
    for(uint32_t a=(uint32_t)p;a<(uint32_t)p+n;a+=128) __asm__ volatile("pld [%0]"::"r"(a));
}
static void tape_put(const uint32_t *in,uint32_t *o,int blocks) {
    __asm__ volatile("1: ldmia %0!,{r3-r6,r8-r10,r12}\n stmia %1!,{r3-r6,r8-r10,r12}\n subs %2,%2,#1\n bne 1b"
        :"+r"(in),"+r"(o),"+r"(blocks)::"r3","r4","r5","r6","r8","r9","r10","r12","cc","memory");
}
#else
#define TAPE_CACHED(a) ((uint32_t *)BURN_FRAME(a))
#define tape_forget(p,n) do {} while(0)
#define tape_put(in,o,blocks) memcpy(o,in,(blocks)*32)
#endif
/* The first line of each group again in the rest of it. One copy to the line below, as long as the
 * whole rest: from its second line on the DMA reads what it has just written itself. tape_begin()
 * tries that on a buffer of its own first, else every line is a copy. */
static int tape_copy_lines(uint32_t p,int from,int to,int tall,int chained) {
    struct {uint32_t to,from,bytes;} list[8];
    int n=0,bad=0;
    for(int y=from;y<to;y+=tall) for(int k=1;k<tall;k++) {
        uint32_t line=p+y*BURN_PITCH;
        list[n].from=line;list[n].to=line+k*BURN_PITCH;list[n++].bytes=chained?(tall-1)*BURN_PITCH:BURN_PITCH;
        if(n==8) {bad|=xdmac_copy_chain_sync(burn_channel,list,n);n=0;}
        if(chained) break;
    }
    if(n) bad|=xdmac_copy_chain_sync(burn_channel,list,n);
    return bad;
}
static void tape_repeat(void) {
    if(tape_copy_lines(tape->p|BURN_RAW,tape->copy_from,tape->copy_to,tape->tall,tape->chained)) tape->failed++;
}
/* The black beside the picture is part of the line, so it cannot come later than the blur. */
static void tape_blur(int from,int to) {
    for(int y=from;y<to;y+=tape->tall) {
        int edge=tape->b->edge[y],slide=tape->b->slide[y]&~1,wide=BURN_W-2*TAPE_EDGE;
        if(slide>TAPE_EDGE) slide=TAPE_EDGE;            /* what follows is the next line */
        const uint32_t *in=TAPE_CACHED(tape->p+((y+tape->tall/2)*BURN_W+TAPE_EDGE+slide)*4);
        tape_forget(in,wide*4);
        tape_line(in,tape_out+TAPE_EDGE,tape->noise+burn_roll(tape->b,TAPE_NOISE),wide);
        for(int i=TAPE_EDGE;i<edge;i++) tape_out[i]=tape_out[BURN_W-1-i]=BURN_BLACK;
        tape_put(tape_out,(uint32_t *)BURN_FRAME((tape->p|BURN_RAW)+y*BURN_PITCH),BURN_W/8);
    }
}
#ifndef BURN_HOST
static void tape_copier(void *unused) {
    for(;;) {
        take_semaphore(tape_copy,0);
        if(tape->stop) break;
        tape_repeat();
        give_semaphore(tape_copied);
    }
    tape_copier_ended=1;
}
static void tape_task(void *unused) {
    for(;;) {
        take_semaphore(tape_go,0);
        if(tape->stop) break;
        uint32_t t=get_us_clock();
        int step=TAPE_BAND*tape->tall,busy=0;
        for(int y=tape->from;y<tape->to;y+=step) {
            int end=y+step<tape->to?y+step:tape->to;
            tape_blur(y,end);
            if(busy) take_semaphore(tape_copied,0);
            tape->copy_from=y;tape->copy_to=end;busy=1;
            give_semaphore(tape_copy);
        }
        if(busy) take_semaphore(tape_copied,0);
        tape->us+=get_us_clock()-t;
        give_semaphore(tape_done);
    }
    tape_ended=1;
}
static void tape_run(void) {give_semaphore(tape_go);take_semaphore(tape_done,0);}
#else
static void tape_run(void) {
    int step=TAPE_BAND*tape->tall;
    for(int y=tape->from;y<tape->to;y+=step) {
        int end=y+step<tape->to?y+step:tape->to;
        tape_model((end-y)/tape->tall);                 /* the time first, then the picture: the worst order */
        tape_blur(y,end);tape->copy_from=y;tape->copy_to=end;tape_repeat();
    }
}
#endif
#ifndef BURN_HOST
/* Does a copy onto itself, a line further on, repeat the line? Three tries on 6 lines of our own. */
static int tape_try(void) {
    uint32_t *all=fio_malloc(6*BURN_PITCH+64);
    if(!all) return 0;
    uint32_t *t=(uint32_t *)((((uintptr_t)all+31)&~(uintptr_t)31)|BURN_RAW);
    tape_forget(TAPE_CACHED((uint32_t)t),6*BURN_PITCH);
    int good=1;
    for(int n=0;n<3 && good;n++) {
        for(int i=0;i<6*BURN_W;i++) t[i]=i<BURN_W?0x9e3779b9u*(i+n+1):0;
        if(tape_copy_lines((uint32_t)t,0,6,6,1)) good=0;
        for(int i=BURN_W;i<6*BURN_W && good;i++) if(t[i]!=0x9e3779b9u*(i%BURN_W+n+1)) good=0;
    }
    fio_free(all);
    return good;
}
#else
#define tape_try() 1
#endif
static void tape_free(void) {
    if(tape_all) free(tape_all);
    if(tape) free(tape);
    tape_all=tape_out=NULL;tape=NULL;
}
/* Needs the DMA channel. 0: the look stays without the blur. */
static int tape_begin(struct burn *b) {
    if(burn_channel<0 || !(tape=malloc(sizeof(*tape)))) return 0;
    memset(tape,0,sizeof(*tape));
    tape->b=b;tape->wear=-1;tape->tall=5;tape->chained=tape_try();
    if(!(tape_all=malloc(BURN_PITCH+64))) {tape_free();return 0;}
    tape_out=(uint32_t *)(((uintptr_t)tape_all+31)&~(uintptr_t)31);
    for(int i=0;i<BURN_W;i++) tape_out[i]=BURN_BLACK;
#ifndef BURN_HOST
    if(!tape_go) tape_go=create_named_semaphore("tapego",0);
    if(!tape_done) tape_done=create_named_semaphore("tapedone",0);
    if(!tape_copy) tape_copy=create_named_semaphore("tapecopy",0);
    if(!tape_copied) tape_copied=create_named_semaphore("tapeok",0);
    if(!tape_go || !tape_done || !tape_copy || !tape_copied) {tape_free();return 0;}
    tape_ended=tape_copier_ended=0;
    if((int32_t)task_create("tapecopy",0x11,0x1000,tape_copier,NULL)<=0) {tape_free();return 0;}
    if((int32_t)task_create("tapeblur",0x12,0x1000,tape_task,NULL)<=0) {
        tape->stop=1;give_semaphore(tape_copy);
        while(!tape_copier_ended) msleep(10);
        tape_free();return 0;
    }
#endif
    return 1;
}
static void tape_end(void) {
    if(!tape) return;
#ifndef BURN_HOST
    tape->stop=1;
    give_semaphore(tape_go);give_semaphore(tape_copy);
    while(!tape_ended || !tape_copier_ended) msleep(10);
#endif
    tape_free();
}
/* Late again and again: one line of six from the next frame on. */
static void tape_pace(int late) {
    tape->slow+=late?4:tape->slow>0?-1:0;
    if(tape->slow>=40 && tape->tall==5) tape->tall=6;
}
/* Whole groups of the lines from..to of frame p. Returns the first line that is not done yet. */
static int tape_lines(uint32_t p,int from,int to) {
    to-=to%tape->tall;
    if(to<=from) return from;
    if(tape->wear!=tape->b->wear) {tape->wear=tape->b->wear;tape_noise(tape->noise,TAPE_NOISE+TAPE_GROUPS,tape->wear,0x2f6b1d35);}
    tape->p=p;tape->from=from;tape->to=to;
    tape_run();
    tape->lines+=to-from;
    return to;
}
