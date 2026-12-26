#pragma once
/* Puts burn.h into the movie Canon is recording. Canon writes each 1920x1080 frame into two
 * buffers in turn; the encoder and the Live View reader then read that same buffer, so marks
 * drawn there are in the file and on the LCD. A marker word per 135 lines shows which lines
 * are written, and those are drawn at once. Measured on the camera at 1080p 25 and 29.97
 * with a RAM-only probe: lines arrive from about 20 ms after the writer's address changes
 * until around its next change. Marks begun up to 7 ms and finished up to 12 ms after that
 * change were whole in all of 100 frames; the encoder's address moves before it reads.
 * msleep(1) takes up to 10 ms. Later frames are counted and shown in the menu. */
#include "burn.h"
#ifndef BURN_WORD
#define BURN_WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define BURN_FRAME(p) ((void *)(uintptr_t)(p))
#endif
enum { BURN_RAW=0x40000000, BURN_PITCH=BURN_W*4, BURN_BAND=135, BURN_MARKS=9 };
enum { BURN_MARKER=0x02110311, BURN_FASTEST=30 };       /* frames a second; 50p leaves too little time */
enum { BURN_SAFE=12000, BURN_GIVE_UP=15000, BURN_TAPE_SAFE=16500 };  /* us after the writer moved on */
static struct burn *burn;
static volatile int burn_busy;                          /* drawing into the movie frames right now */
static struct { unsigned drawn,late,missed; int fast; unsigned crowded; } burn_last;     /* while recording */
/* For tests on the camera: sums of us, times the loop ended, buffers other than the first two. */
static struct { unsigned n,paint,step,over,ends,others,moved,coded,shown,stray,lit,fresh; } burn_trace;
static int burn_watched;                                /* the last change was seen happening */
static uint32_t burn_shadow,burn_frame,burn_turn;       /* us a frame, when the writer moved here */
static uint32_t burn_reg(uint32_t at) {return BURN_WORD(burn_shadow+at);}
static uint32_t burn_buffer[2];                         /* set while the claw is in use */
static uint32_t burn_writer(void) {
    uint32_t p=burn_reg(0x58108)&~0xc0000000u;
    /* After a long stall the writer may have taken a moved address. It is still that buffer. */
    for(int i=0;i<2;i++) if(burn_buffer[i] && p-burn_buffer[i]<=BURN_RIM*BURN_PITCH) return burn_buffer[i];
    return p;
}
/* Movie Live View with 1920x1080 frames, and an effect picked. Also between movies: then the
 * effect shows before recording, and the first and last frames of a movie have it too. */
static int burn_wanted(void) {
    if(!enabled || lcd_only || bypass || stop || motion_kind<=0 || motion_kind>=BURN_KINDS || !lv || !is_movie_mode() || RECORDING_RAW) return 0;
    burn_shadow=BURN_WORD(0x9fe8)|BURN_RAW;
    return burn_reg(0x58110)==0x04370f00;
}
/* Moves the picture of each line to the left with Canon's DMA, eight lines a call (its limit).
 * Canon's list copy FE26B000 (file 0x26B000) takes {to,from,bytes}, and its engine follows a
 * chain of such jobs, so no pixel passes through the CPU. */
#ifndef BURN_HOST
extern int hpcopy_reserve(int *channel);
extern int hpcopy_release(int channel);
extern int xdmac_copy_chain_sync(int channel,void *list,unsigned count);
#endif
static int burn_channel=-1;
static struct { unsigned lines,us,failed,skipped; } burn_slid;
/* No line moves later than BURN_SLIDE_END after the writer went on: marks and bars still follow. */
enum { BURN_SLIDE_END=5000 };
#include "burn_tape.h"
static void burn_slide(struct burn *b,uint32_t p,int from,int to,uint32_t end) {
    struct {uint32_t to,from,bytes;} list[8];
    unsigned n=0;
    uint32_t t=get_us_clock();
    for(int y=from;y<=to;y++) {
        if(y<to && b->slide[y] && burn_channel>=0) {
            uint32_t line=(p|BURN_RAW)+y*BURN_PITCH+b->edge[y]*4;
            list[n].to=line;list[n].from=line+b->slide[y]*4;list[n++].bytes=(BURN_W-2*b->edge[y])*4;
        }
        if(n==8 || (y==to && n)) {
            if((int32_t)(get_us_clock()-end)>BURN_SLIDE_END) {burn_slid.skipped+=to-y+n;break;}
            if(xdmac_copy_chain_sync(burn_channel,list,n)) {burn_slid.failed++;b->dma=0;return;}
            burn_slid.lines+=n;n=0;
        }
    }
    burn_slid.us+=get_us_clock()-t;
}
static int burn_place(uint32_t p) {return p>=0x04000000 && p<=0x3f000000 && !(p&3);}
static uint32_t burn_marker(uint32_t p,int i) {return (p|BURN_RAW)+(i?i*BURN_BAND-1:0)*BURN_PITCH+BURN_PITCH-4;}
#ifdef BURN_TRACE
/* Test build: every change of the addresses while recording, and a number in the left bar of
 * each frame, so that the clip shows which entry belongs to it. */
enum { BURN_EVENTS=6000, BURN_WATCHED=9 };
static struct burn_log { unsigned n,frame; uint32_t was[BURN_WATCHED]; struct {uint32_t t,what,v;} e[BURN_EVENTS]; } *burn_log;
static uint32_t burn_ring;
static void burn_event(unsigned what,uint32_t v) {
    if(!burn_log || RECORDING_STATE!=2 || burn_log->n>=BURN_EVENTS) return;
    burn_log->e[burn_log->n].t=get_us_clock();burn_log->e[burn_log->n].what=what;burn_log->e[burn_log->n++].v=v;
}
static void burn_watch(void) {
    if(!burn_log) return;
    uint32_t v[BURN_WATCHED]={burn_reg(0x58108),burn_reg(0x58a08),burn_reg(0x58c08)};
    if(burn_ring) for(int i=0;i<4;i++) v[3+i]=BURN_WORD(burn_ring+4*i);
    v[7]=BURN_WORD(0x47704);v[8]=BURN_WORD(0x47708);
    for(unsigned i=0;i<BURN_WATCHED;i++) if(v[i]!=burn_log->was[i]) {burn_log->was[i]=v[i];burn_event(i,v[i]);}
}
static void burn_number(void *frame,int shift) {
    if(!burn_log) return;
    unsigned id=++burn_log->frame&1023;
    burn_event(20,id<<8|shift);
    for(int k=0;k<12;k++) for(int y=0;y<20;y++)
        burn_fill(frame,(300+40*k+y)*BURN_W+16,32,k==0 || (k<11 && id>>(k-1)&1)?0xc000c000:0);
}
static void burn_save(void) {
    if(!burn_log || !burn_log->n) return;
    FILE *f=FIO_CreateFile("ML/LOGS/BURN.LOG");
    if(f) {FIO_WriteFile(f,burn_log->e,burn_log->n*12);FIO_CloseFile(f);}
    burn_log->n=0;
}
#else
#define burn_event(what,v) do {} while(0)
#define burn_watch() do {} while(0)
#define burn_number(frame,shift) do {} while(0)
#define burn_save() do {} while(0)
#endif
/* The claw. Canon keeps {address,state} of both buffers in a ring. Once the writer has started
 * on a buffer, its address there is only used for the readers: moved some lines on, the picture
 * jumps up. It must go back before the writer asks for the buffer again. Only forward, by at
 * most BURN_RIM lines: 4K uses the memory behind the frame, 1080p does not. */
#ifndef BURN_TRACE
static uint32_t burn_ring;
#endif
static struct { uint32_t at,word,to,left; } burn_moved[2];   /* left: when the writer went on, 0 not yet */
static uint32_t burn_seen;                              /* the buffer the claw was last asked about */
static uint32_t burn_find_ring(uint32_t a,uint32_t b) {
    for(uint32_t p=0x00400000;p<0x02000000;p+=4) {
        if(!(p&0xfffff)) {msleep(1);if(!burn_wanted()) return 0;}
        uint32_t v=BURN_WORD(p)&~0xc0000000u;
        if(v!=a && v!=b) continue;
        if((BURN_WORD(p+8)&~0xc0000000u)==(v==a?b:a) && BURN_WORD(p+4)<=3 && BURN_WORD(p+12)<=3 && BURN_WORD(p-8)==0x20) return p;
    }
    return 0;
}
static int burn_swap(uint32_t at,uint32_t from,uint32_t to) {
    uint32_t irq=cli();
    int same=BURN_WORD(at)==from;
    if(same) BURN_WORD(at)=to;
    sei(irq);
    return same;
}
static void burn_unmove(int i) {
    if(burn_moved[i].at) burn_event(22,burn_moved[i].word);
    if(burn_moved[i].at && !burn_swap(burn_moved[i].at,burn_moved[i].to,burn_moved[i].word)) burn_ring=0;
    burn_moved[i].at=0;
}
/* The writer has just started on p. */
static void burn_move(uint32_t p,int lines) {
    if(!burn_ring || p==burn_seen) return;
    burn_seen=p;
    int i=(BURN_WORD(burn_ring)&0x3fffffff)-p>BURN_RIM*BURN_PITCH;      /* may still be moved */
    uint32_t at=burn_ring+8*i,word;
    if(burn_moved[i].at) burn_unmove(i);                /* a stall: later than planned */
    word=BURN_WORD(at);
    if(!burn_ring || (word&0x3fffffff)!=p) {      /* not as expected: leave it alone from now on */
        burn_unmove(0);burn_unmove(1);burn_ring=0;return;
    }
    if(!lines) return;
    if(!burn_swap(at,word,word+lines*BURN_PITCH)) {burn_ring=0;return;}
    burn_moved[i].at=at;burn_moved[i].word=word;burn_moved[i].to=word+lines*BURN_PITCH;burn_moved[i].left=0;
    burn_trace.moved++;burn_event(21,burn_moved[i].to);
}
/* Often: put back what both readers have, or what the writer will soon ask for. In a third of the
 * frames the encoder gets its address only 26 to 33 ms (25p) after the writer has left, together
 * with the screen (FE0FD656 and FE0FD0FE both read the ring). Returns 1 when a sleep is too long. */
enum { BURN_ASKS=4000 };
static int burn_settle(void) {
    int wait=0;
    burn_watch();
    for(int i=0;i<2;i++) if(burn_moved[i].at) {
        uint32_t to=burn_moved[i].to&0x3fffffff,w=burn_writer();
        int coded=(burn_reg(0x58a08)&0x3fffffff)==to,shown=(burn_reg(0x58c08)&0x3fffffff)==to;
        if((burn_reg(0x58108)&0x3fffffff)==to) {burn_trace.stray++;burn_unmove(i);continue;}
        if(!burn_moved[i].left && w!=(burn_moved[i].word&0x3fffffff)) burn_moved[i].left=(get_us_clock()-1)|1; /* not 0, and never in the future */
        int soon=burn_moved[i].left && get_us_clock()-burn_moved[i].left>burn_frame-BURN_ASKS;
        /* Before the writer has left, a reader can still show the same address from two frames ago. */
        if(burn_moved[i].left && ((coded && shown) || soon)) {burn_trace.coded+=coded;burn_trace.shown+=shown;burn_unmove(i);}
        else if(burn_moved[i].left && get_us_clock()-burn_moved[i].left>burn_frame-BURN_ASKS-11000) wait=1;
    }
    return wait;
}
/* The lamp. Live View and movies take their color from eight finished tables of light and color
 * (lucky.h). Scaling them dims the whole picture without touching a pixel. */
enum { BURN_TABLES=8, BURN_WORDS=1024, BURN_PROBES=8, BURN_TAPE=0x10000 };
static struct burn_lights { uint32_t at[BURN_TABLES],base[BURN_TABLES][BURN_WORDS],now[BURN_WORDS]; int light[BURN_TABLES]; } *burn_lights;
static volatile int burn_hold,burn_out;                 /* the worker wants the tables; they are as Canon left them */
/* light: 0 to 256 dims. With BURN_TAPE: hue+32 in the lower six bits, color in the next ten bits;
 * the brightness of the tape is in the source tables (tape_word). */
typedef char burn_vhs_is_4[BURN_VHS==4?1:-1];         /* files.h */
static uint32_t burn_scale(uint32_t v,int light) {
    if(light&BURN_TAPE) {
        int hue=(light&63)-32,color=light>>6&1023,y=v>>20,u=(int)((v>>10&1023)^512)-512,w=(int)((v&1023)^512)-512;
        int a=(u*color-w*hue)/256,c=(w*color+u*hue)/256;
        a=a<-512?-512:a>511?511:a;c=c<-512?-512:c>511?511:c;
        return (uint32_t)y<<20|(uint32_t)(a&1023)<<10|(uint32_t)(c&1023);
    }
    int y=v>>20,u=(int)((v>>10&1023)^512)-512,w=(int)((v&1023)^512)-512;
    return (uint32_t)((y*light+128)>>8)<<20|(uint32_t)((u*light+128)>>8&1023)<<10|(uint32_t)((w*light+128)>>8&1023);
}
/* Still what we wrote? Words spread over the table, none of them black. */
static int burn_ours(int i) {
    for(int n=1;n<=BURN_PROBES;n++) {
        int k=n*113+5;
        if(BURN_WORD(burn_lights->at[i]+4*k)!=burn_scale(burn_lights->base[i][k],burn_lights->light[i])) return 0;
    }
    return 1;
}
static void burn_light(int light) {
    if(!burn_lights) return;
    if(burn_hold) {if(burn_out) return;light=256;}
    else if(burn_out) {memset(burn_lights->at,0,sizeof(burn_lights->at));burn_out=0;}
    /* The hue of a tape drifts slowly: one table a frame, the blur needs the time. */
    static int turn;
    int one=light&BURN_TAPE?turn=(turn+1)%BURN_TABLES:-1;
    for(int i=0;i<BURN_TABLES;i++) {
        uint32_t at=live_table(i);
        if(!at) {burn_lights->at[i]=0;continue;}
        if(burn_lights->at[i]!=at || !burn_ours(i)) {   /* Canon or the worker made a new one */
            for(int n=0;n<BURN_WORDS;n++) burn_lights->base[i][n]=BURN_WORD(at+4*n);
            burn_lights->at[i]=at;burn_lights->light[i]=256;burn_trace.fresh++;
        }
        if(burn_lights->light[i]==light || (one>=0 && i!=one)) continue;
        for(int n=0;n<BURN_WORDS;n++) BURN_WORD(at+4*n)=burn_scale(burn_lights->base[i][n],light);
        burn_lights->light[i]=light;burn_trace.lit++;
    }
    if(burn_hold) burn_out=1;
}
/* The worker calls this around its own changes. Only the drawing task writes the light. */
static void burn_lights_out(int hold) {
    burn_hold=hold;
    if(hold) for(int n=0;n<20 && burn_lights && !burn_out;n++) msleep(10);
}
/* The tape look needs nearly all the time there is. msleep() can take 10 ms, and a loop that only
 * looks at the clock starves every task below this one: with build 12 USB no longer answered. */
static unsigned burn_rest;                              /* us given to other tasks, see burn_share */
#ifndef BURN_HOST
static struct semaphore *burn_wake;
static void burn_timer(int expiry,void *unused) {give_semaphore(burn_wake);}
static void burn_nap(int us) {
    uint32_t t=get_us_clock();
    if(!burn_wake) burn_wake=create_named_semaphore("burnwake",0);
    if(!burn_wake || (SetHPTimerAfterNow(us,burn_timer,burn_timer,NULL)&1)) msleep(1);
    else take_semaphore(burn_wake,100);
    burn_rest+=get_us_clock()-t;
}
#endif
/* Under 2 ms a frame for the others over 8 frames: give them 20 ms, a frame or two is lost. */
static void burn_share(void) {
    static int frames;
    if(++frames<8) return;
    if(burn_rest<16000) {burn_last.crowded++;msleep(20);}
    frames=0;burn_rest=0;
}
/* The buffer the writer moves to after was, or 0. */
static uint32_t burn_changed;                           /* when burn_follow saw the writer move on, or 0 */
static int burn_again;                                  /* the frame may have the same address as the last */
static uint32_t burn_next(uint32_t was) {
    unsigned t=get_ms_clock();
    burn_watched=0;burn_again=0;burn_changed=0;         /* the change seen before is not this one */
    /* After a stop the same address can already be the frame after next. Its lines start to arrive
     * at 0.6 of a frame, so before a third nothing is lost yet: take it now. */
    uint32_t gone=get_us_clock()-burn_turn;
    if(tape && burn_turn && gone>burn_frame+burn_frame/2 && gone<20*burn_frame && gone%burn_frame<burn_frame/3) {
        uint32_t p=burn_writer();
        if(burn_place(p)) {burn_again=1;return p;}
    }
    while((unsigned)get_ms_clock()-t<120) {
        uint32_t p=burn_writer();
        if(p!=was) {
            if(!burn_place(p)) return 0;
            burn_move(p,burn->coming);
            return p;
        }
        int wait=burn_settle();burn_watched=1;
        if(tape) {burn_nap(500);continue;}
        /* The claw has to move the film right after the change, and a sleep can take 10 ms. */
        if(wait || (burn_ring && burn_turn && get_us_clock()-burn_turn>burn_frame-11000)) for(uint32_t s=get_us_clock();get_us_clock()-s<100;);
        else msleep(1);
    }
    return 0;
}
/* A poll sees the change up to 10 ms late. The changes are regular, so keep the earliest phase. */
static void burn_phase(void) {
    uint32_t now=burn_changed?burn_changed:get_us_clock(),due=burn_turn+burn_frame+burn_frame/1000+20;
    burn_changed=0;
    if(!burn_turn || (int32_t)(now-due)<0) {burn_turn=now;return;}
    /* Frames we never saw. A change seen happening is not older than a sleep. */
    while(now-due>=(burn_watched?burn_frame/2:burn_frame)) due+=burn_frame;
    burn_turn=due;
}
/* 1 drawn in time, 0 perhaps too late, -1 not finished. */
static int burn_follow(uint32_t p) {
    uint32_t kept[BURN_MARKS],end=burn_turn+burn_frame;
    burn_changed=0;
    int next=0,done=0,turned=0;
    unsigned spent=0;
    for(int i=0;i<BURN_MARKS;i++) {kept[i]=BURN_WORD(burn_marker(p,i));BURN_WORD(burn_marker(p,i))=BURN_MARKER;}
    /* The first lines take about 20 ms to arrive: time to think of the next picture. */
    uint32_t began=get_us_clock();
    burn_step(burn,motion_kind,motion_wear);
    burn_light(burn->kind==BURN_VHS?BURN_TAPE|burn->color<<6|(burn->hue+32):burn->light);
    burn_trace.step+=get_us_clock()-began;
    while(done<BURN_H && burn_wanted()) {
        if(!turned && burn_writer()!=p) {uint32_t to=burn_writer();turned=1;if(tape) burn_changed=(get_us_clock()-1)|1;if(burn_place(to)) burn_move(to,burn->coming);}
        int wait=burn_settle();
#ifdef BURN_TRACE
        /* Does a table change show inside the frame that is arriving? Bars of 3 ms for 40 frames. */
        if(burn_log && RECORDING_STATE==2 && 0) {burn_light(get_us_clock()/3000&1?160:256);wait=1;}
#endif
        /* Lines arrive in order. After a late start the first markers stay, but a later one still tells. */
        for(int i=next;i<BURN_MARKS;i++) if(BURN_WORD(burn_marker(p,i))!=BURN_MARKER) next=i+1;
        int to=next>1?(next-1)*BURN_BAND:0;
        if(tape) to-=to%tape->tall;                     /* the rest of a group comes with the next band */
        if(to>done) {
            uint32_t t=get_us_clock();
            if(tape) tape_lines(p,done,to);
            else if(burn->dma) burn_slide(burn,p,done,to,end);
            burn_paint(burn,BURN_FRAME(p|BURN_RAW),done,to);
            t=get_us_clock()-t;spent+=t;done=to;
            if(done==BURN_H) burn_number(BURN_FRAME(p|BURN_RAW),burn->shift);
            continue;
        }
        /* Began after the last line: leave now, or the next frame begins late as well. */
        int32_t past=get_us_clock()-end;
        if(past>(next?BURN_GIVE_UP:0)) break;
        if(tape) {burn_nap(500);continue;}
        if(next<6 && !wait) {msleep(1);continue;}
        /* The rest arrives within 7 ms, and a sleep can take 10. */
        for(uint32_t t=get_us_clock();get_us_clock()-t<100;);
    }
    int32_t over=get_us_clock()-end;
    int late=over>(tape?BURN_TAPE_SAFE:BURN_SAFE);
    burn_trace.n++;burn_trace.paint+=spent;if(over>0) burn_trace.over+=over;
    for(int i=0;i<BURN_MARKS;i++) if(BURN_WORD(burn_marker(p,i))==BURN_MARKER) BURN_WORD(burn_marker(p,i))=kept[i];
    return done<BURN_H?-1:!late;
}
/* If the writer moved on while the last lines were drawn, the claw has already moved. */
static uint32_t burn_follow_next(uint32_t from) {
    uint32_t p=burn_writer();
    burn_watched=burn_again=0;
    if(burn_changed && get_us_clock()-burn_changed>burn_frame-1000) burn_changed=0;
    if(p!=from && burn_place(p)) {burn_move(p,burn->coming);return p;}
    return burn_next(from);
}
static int burn_apart(uint32_t a,uint32_t b) {return (a>b?a-b:b-a)>=BURN_PITCH*BURN_H;}
static void burn_record(void) {
    int fps=video_mode_fps,kind=motion_kind;
    burn_ring=0;
    if(fps<20 || fps>BURN_FASTEST) {burn_last.fast=fps>BURN_FASTEST;return;}
    uint32_t a=burn_writer(),p=burn_place(a)?burn_next(a):0,b=p;
    if(!p || !burn_apart(a,p)) return;
    burn_frame=1000000/fps;burn_turn=0;burn_phase();
    int was=0;
    if(kind==BURN_VHS && hpcopy_reserve(&burn_channel)) burn_channel=-1;
    burn->dma=burn_channel>=0;
    burn->barred=0;
    if(kind==BURN_VHS) burn->barred=tape_begin(burn);
    burn->fps=fps;burn->claw=0;burn->coming=burn->shift=0;
    if(kind==BURN_8 || kind==BURN_VHS) {
        if((burn_lights=malloc(sizeof(*burn_lights)))) memset(burn_lights,0,sizeof(*burn_lights));
        burn_out=0;
    }
    if(kind==BURN_8) {
        burn_ring=burn_find_ring(a,p);burn->claw=!!burn_ring;
        p=burn_seen=burn_writer();burn_turn=0;burn_buffer[0]=a;burn_buffer[1]=b;
        if(p!=a && p!=b) goto out;
    }
#ifdef BURN_TRACE
    if((burn_log=malloc(sizeof(*burn_log)))) memset(burn_log,0,sizeof(*burn_log));
#endif
    burn_last.fast=0;burn_busy=1;
    while(burn_wanted() && motion_kind==kind) {
        uint32_t from=p;
        p=burn_follow_next(from);
        if(!p || (!burn_again && !burn_apart(p,from))) break;            /* Live View stopped, or no whole frame apart */
        if(p!=a && p!=b) burn_trace.others++;
        burn_phase();
        if(!burn_ring) burn->claw=0;
        int r=burn_follow(p),now=RECORDING_STATE==2;
#ifdef BURN_TRACE
        if(now && !was && burn_log) burn_log->frame=0;
#endif
        if(now && !was) {burn_last.drawn=burn_last.late=burn_last.missed=0;unsigned stray=burn_trace.stray;memset(&burn_trace,0,sizeof(burn_trace));memset(&burn_slid,0,sizeof(burn_slid));burn_trace.stray=stray;}
        if(!now && was) burn_save();
        was=now;
        if(!now || (r<0 && !burn_wanted())) continue;
        if(tape && now) tape_pace(r<=0);
        if(tape) burn_share();
        if(r<0) burn_last.missed++;else {burn_last.drawn++;burn_last.late+=!r;}
    }
    burn_unmove(0);burn_unmove(1);
    burn_light(256);
out:
    tape_end();
    if(burn_channel>=0) {hpcopy_release(burn_channel);burn_channel=-1;}
    burn_ring=0;burn_buffer[0]=burn_buffer[1]=0;
#ifdef BURN_TRACE
    if(burn_log) {free(burn_log);burn_log=NULL;}
#endif
    if(burn_lights) {free(burn_lights);burn_lights=NULL;}
    burn_busy=0;burn_trace.ends++;
}
static volatile int burn_running;
static void burn_task(void *unused) {
    while(!stop && !ml_shutdown_requested) {
        if(burn_wanted()) {
            if(!burn && (burn=malloc(sizeof(*burn)))) memset(burn,0,sizeof(*burn));
            if(burn) burn_record();
        }
        else if(burn) {free(burn);burn=NULL;}
        msleep(30);
    }
    if(burn) {free(burn);burn=NULL;}
    burn_running=0;
}
