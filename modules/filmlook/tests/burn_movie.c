/* burn_movie.h against a modeled frame writer and encoder. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <assert.h>
enum { A=0x050ffd88, B=0x36e5f588, SHADOW=0x00900000, SPAN=3840*(1080+12), RING=0x006abb38, LIVE=0x00a00000 };
static uint32_t ring[8]={0,0x20,0,A|0x40000000,1,B|0x40000000,1,0},zero,tables[8*1024],stock[8*1024];static unsigned zeros;
static uint32_t latched[2]={A,B},off[2];static unsigned strays;static unsigned steady,claws,coded_at=3000,jumps[16];
static int movie_mode=1;static unsigned stall_at,polls,stalls;
static uint8_t *mem[2];static uint32_t regs[0x60000/4],shadow_word=SHADOW;
static uint64_t now_us=5000;static unsigned frame_us=40000;static int written[2],recording=2,video_mode_fps=25;
/* As measured on the camera: first and last line after the writer's address changes, then how long
 * until the encoder reads the first line, and how long it takes for the picture. */
static unsigned first=24000,last=42000,wait_us=9000,read_us=8000;
static unsigned seen,whole,part;                        /* frames as the encoder got them */
static unsigned soft[2],softs;static unsigned read_lines[2],black[2],gate[2],up[2];
static uint64_t start_at,stop_at,quit_at;static int stop;
static void run_to(uint64_t t) {
    while(now_us<t) {
        now_us+=10;
        if(start_at && now_us>=start_at) {recording=2;start_at=0;}
        if(stop_at && now_us>=stop_at) {recording=0;stop_at=0;}
        if(quit_at && now_us>=quit_at) {stop=1;quit_at=0;}
        uint64_t n=now_us/frame_us;
        if(now_us%frame_us<10) {int f=n&1;regs[0x58108/4]=ring[f?5:3]&0x3fffffff;written[f]=0;off[f]=regs[0x58108/4]-(f?B:A);assert(off[f]%3840==0 && off[f]<=12*3840);if(off[f]) {strays++;assert(stall_at);}}
        /* The encoder takes its address when the writer has moved on, but in every third frame only
         * together with the screen, 26 to 33 ms later at 25p. */
        unsigned slow=frame_us*74/100;
        if(now_us%frame_us/10==(n%3?coded_at:slow)/10) {int f=(n-1)&1;latched[f]=ring[f?5:3]&0x3fffffff;regs[0x58a08/4]=latched[f];}
        if(now_us%frame_us/10==slow/10) {int f=(n-1)&1;regs[0x58c08/4]=ring[f?5:3]&0x3fffffff;}
        /* The lines of a frame may still arrive after the address has changed. */
        for(int k=0;k<2 && n>=(unsigned)k;k++) {
            int f=(n-k)&1,kk=k;unsigned in=now_us%frame_us+k*frame_us;
            if(in>=first && written[f]<1080 && (k==0 || in<=last+20)) {
                int line=in>=last?1080:(int)((in-first)*1080ull/(last-first));
                for(int y=written[f];y<line;y++) memset(mem[f]+off[f]+y*3840,0x50+(int)((n-k)%16),3840);
                written[f]=line;
            }
            unsigned begin=(n-k+1)%3?last+wait_us:frame_us+slow+20;
            if(in>=begin && in<begin+read_us+20) {
                unsigned line=(in-begin)*1080ull/read_us;if(line>1080) line=1080;
                if(in<begin+10) {read_lines[f]=black[f]=gate[f]=soft[f]=0;up[f]=(latched[f]-(f?B:A))/3840;}
                for(;read_lines[f]<line;read_lines[f]++) {
                    uint32_t *w=(uint32_t *)(mem[f]+(read_lines[f]+up[f])*3840);
                    gate[f]+=(w[480]==0)==(read_lines[f]<12 || read_lines[f]>=1068);
                    black[f]+=w[10]==0 && w[950]==0;
                    for(int k=300;k<308;k++) if(w[k]!=0x01010101u*(0x50+(n-kk)%16)) {soft[f]++;break;}
                    if(read_lines[f]==1079 && recording==2) {seen++;steady+=gate[f]==1080;claws+=up[f]>0;jumps[up[f]]++;if(black[f]>=1079) whole++;else if(black[f]) part++;if(soft[f]==1080) softs++;}
                }
            }
        }
    }
}
static uint32_t *cell(uint32_t a) {
    uint32_t p=a&0x3fffffff;
    if(p==0x9fe8) return &shadow_word;
    if(p>=SHADOW && p<SHADOW+sizeof(regs)) return &regs[(p-SHADOW)/4];
    if(p>=A && p<A+SPAN) return (uint32_t *)(mem[0]+(p-A));
    if(p>=B && p<B+SPAN) return (uint32_t *)(mem[1]+(p-B));
    if(p>=RING-12 && p<RING+20) return &ring[(p-RING+12)/4];
    if(p>=LIVE && p<LIVE+sizeof(tables)) return &tables[(p-LIVE)/4];
    if(p>=0x400000 && p<0x2000000) {assert(!zero);return &zero;}
    printf("stray address %x\n",a);abort();
}
#define BURN_WORD(a) (*cell(a))
#define BURN_FRAME(p) (cell(p))
static void put(void *f,unsigned at,uint32_t v) {
    assert(at<960*(1080+12));((uint32_t *)f)[at]=v;
    static unsigned n;if(++n==612) {n=0;run_to(now_us+10);}   /* 245 MB/s */
}
#define BURN_PUT(f,at,v) put(f,at,v)
#define BURN_GET(f,at) (((uint32_t *)(f))[at])
#define RECORDING_STATE recording
/* Two reads can give the same microsecond, odd or even, as on the camera. */
static uint32_t get_us_clock(void) {static unsigned k;if(++k%4) run_to(now_us+10);return (uint32_t)(now_us+now_us/10*7%10);}
#define is_movie_mode() movie_mode
#define RECORDING_RAW 0
#define get_ms_clock() ((unsigned)(now_us/1000))
static void nap(int n) {
    if(stall_at && ++polls==stall_at) {polls=0;stalls++;run_to(now_us+45000);}      /* a busy camera */
    run_to((now_us/10000+1+n/10)*10000);
}
#define msleep(n) nap(n)   /* wakes on a 10 ms tick */
static unsigned burn_rest,rested;
static void burn_nap(int us) {us+=50;run_to(now_us+us);burn_rest+=us;rested+=us;}
static int enabled=1,lcd_only,bypass,motion_kind=1,motion_wear=5,lv=1,ml_shutdown_requested;
static uint32_t cli(void) {return 0;}
static void sei(uint32_t x) {}
static uint32_t live_table(int i) {return 0x40000000|(LIVE+i*4096);}
#define BURN_HOST
/* Canon's DMA list copy: 190 MB/s as measured on other copies, 40 us a call assumed. */
static unsigned dma_rate=190,dma_call=40,dma_taken,dma_lines;
static int hpcopy_reserve(int *c) {assert(!dma_taken);dma_taken=1;*c=2;return 0;}
static int hpcopy_release(int c) {assert(c==2 && dma_taken);dma_taken=0;return 0;}
/* The tape blur with the DMA beside it, us a line it reads: 960 words took 144 (one of five) and
 * 140 (one of four) on the camera, 720 words three quarters of that; some more for the noise. */
static int tape_tall(void);static unsigned tape_cost=130,stall_us=45000;static int tape_time;
static void tape_model(int lines) {
    if(stall_at && ++polls==stall_at) {polls=0;stalls++;run_to(now_us+stall_us);}
    run_to(now_us+lines*tape_cost);tape_time=1;}
static int xdmac_copy_chain_sync(int c,void *list,unsigned n) {
    uint32_t *l=list;unsigned bytes=0;
    assert(c==2 && dma_taken && n && n<=8);
    for(unsigned i=0;i<n;i++,l+=3) {
        assert(tape_time?l[0]>l[1] && l[0]-l[1]==3840 && l[2]==(tape_tall()-1)*3840:l[1]>l[0] && l[1]-l[0]<=1000 && !(l[2]&3));
        uint32_t *to=cell(l[0]),*from=cell(l[1]);
        for(unsigned k=0;k<l[2]/4;k++) to[k]=from[k];
        bytes+=l[2];dma_lines++;
    }
    if(!tape_time) run_to(now_us+dma_call+bytes/dma_rate);
    return 0;
}
#include "../burn_movie.h"
static int tape_tall(void) {return tape->tall;}
static void take(int frames,const char *what) {
    /* Live View first, then a movie, then Live View again. The changes come from inside the clock. */
    seen=whole=part=steady=claws=softs=0;tape_time=0;rested=0;memset(jumps,0,sizeof(jumps));recording=0;stop=0;polls=0;memset(&burn_last,0,sizeof(burn_last));
    start_at=now_us+400000;stop_at=start_at+(uint64_t)frames*frame_us;quit_at=stop_at+200000;
    while(!stop) {
        if(burn_wanted()) {
            if(!burn) burn=calloc(1,sizeof(*burn));
            burn_record();
        }
        msleep(30);
    }
    printf("%-34s drawn %u late %u missed %u | encoder saw %u: %u whole, %u partly\n",what,burn_last.drawn,burn_last.late,burn_last.missed,seen,whole,part);
    if(motion_kind==4) printf("  soft from top to bottom in %u of %u; %.1f ms a frame left for others, %u times too little\n",softs,seen,rested/1000./(seen+20),burn_last.crowded);
    if(motion_kind==1 && seen) printf("  gate still in %u, picture up in %u; moved %u coded %u shown %u stray %u, tables lit %u fresh %u\n",steady,claws,burn_trace.moved,burn_trace.coded,burn_trace.shown,burn_trace.stray,burn_trace.lit,burn_trace.fresh);
    assert(ring[3]==(A|0x40000000) && ring[5]==(B|0x40000000) && (!burn_trace.stray || stalls) && !memcmp(tables,stock,sizeof(tables)));
    for(int f=0;f<2;f++) for(int i=0;i<SPAN;i+=4) assert(*(uint32_t *)(mem[f]+i)!=BURN_MARKER);
}
int main(void) {
    /* the drift of hue and color leaves gray and brightness alone */
    for(int hue=-20;hue<=20;hue+=20) for(int y=0;y<1024;y++) assert(burn_scale((uint32_t)y<<20,BURN_TAPE|276<<6|(hue+32))==(uint32_t)y<<20);
    assert(burn_scale(500u<<20|100u<<10|50u,BURN_TAPE|256<<6|32)==(500u<<20|100u<<10|50u));
    setbuf(stdout,NULL);
    for(int i=0;i<2;i++) {mem[i]=malloc(SPAN);memset(mem[i],0x33,SPAN);}
    regs[0x58110/4]=0x04370f00;
    for(int i=0;i<8*1024;i++) tables[i]=stock[i]=(uint32_t)(i*37%513)<<20|(uint32_t)(i*101&1023)<<10|(i*53&1023);
    if(getenv("TAPE")) {                                /* what a slower camera would record */
        frame_us=33367;video_mode_fps=30;first=frame_us*6/10;last=frame_us+1000;wait_us=9000;motion_kind=4;
        for(char *w=strtok(getenv("TAPE")," ");w;w=strtok(NULL," ")) {char n[40];tape_cost=atoi(w);snprintf(n,40,"%u us a line",tape_cost);run_to(now_us+200000);take(200,n);}
        return 0;
    }
    if(getenv("HICCUP")) {                              /* frames lost to one stop of so many us */
        frame_us=33367;video_mode_fps=30;first=frame_us*6/10;last=frame_us+1000;wait_us=9000;motion_kind=4;tape_cost=120;
        for(char *w=strtok(getenv("HICCUP")," ");w;w=strtok(NULL," ")) {
            char n[40];stall_us=atoi(w);snprintf(n,40,"stops of %u us",stall_us);stalls=0;stall_at=977;run_to(now_us+200000);take(900,n);stall_at=0;
            printf("  %u stops, %.1f frames lost each\n",stalls,(double)(seen-whole)/stalls);
        }
        return 0;
    }
    static const char *names[]={"23.976p","25p","29.97p"};
    for(int r=0;r<3;r++) for(int tight=0;tight<2;tight++) {
        frame_us=(unsigned[]){41708,40000,33367}[r];video_mode_fps=(int[]){24,25,30}[r];
        first=frame_us*6/10;last=frame_us+(tight?4000:1000);wait_us=tight?7000:9000;
        for(motion_kind=1;motion_kind<=4;motion_kind++) {
            char name[60];snprintf(name,sizeof(name),"%s look %d%s",names[r],motion_kind,tight?", tight":"");
            run_to(now_us+200000);take(60,name);
            assert(burn_last.drawn>=57 && !burn_last.missed);
            if(motion_kind==1 || motion_kind==4) assert(whole==seen);
            if(motion_kind==4) assert(softs==seen && !burn_last.crowded && rested/seen>3000);
            if(motion_kind==1) assert(steady==seen && claws>seen*3/4);
        }
    }
    /* A long movie at 29.97: the clock must not drift away from the frames. */
    frame_us=33367;video_mode_fps=30;first=frame_us*6/10;last=frame_us+4000;wait_us=7000;motion_kind=4;
    run_to(now_us+200000);take(600,"29.97p VHS, 20 s");assert(whole==seen && !burn_last.missed);
    /* Now and then 45 ms without the processor. The next frames must recover. */
    for(motion_kind=1;motion_kind<=4;motion_kind+=3) {
        stalls=0;burn_trace.stray=0;stall_at=motion_kind==4?300:40;take(300,"29.97p, stalls");stall_at=0;
        printf("  %u stalls, writer took a moved address %u times\n",stalls,strays);
        /* 45 ms cover up to three frames, and the next one can begin late. */
        assert(seen-whole<=4*stalls);assert(motion_kind!=1 || (claws>seen/2 && strays<=2*stalls));
    }
    motion_kind=1;
    /* Lines far later than measured: given up and counted, not hidden. */
    motion_kind=1;frame_us=40000;video_mode_fps=25;first=24000;last=60000;wait_us=9000;run_to(now_us+200000);take(60,"lines 20 ms later");
    assert(burn_last.late+burn_last.missed>=40);
    last=41000;wait_us=9000;
    video_mode_fps=50;take(20,"50p");assert(burn_last.fast && !whole && !part);video_mode_fps=25;
    run_to(now_us+200000);
    motion_kind=0;take(20,"no look");assert(!whole && !part);motion_kind=1;
    lcd_only=1;take(20,"LCD only");assert(!whole && !part);lcd_only=0;
    regs[0x58110/4]=0x086f1020;take(20,"4K");assert(!whole && !part);regs[0x58110/4]=0x04370f00;
    puts("OK");
}
