/* 5D4 1.3.3. Longer sensor line: 144 + 4104+2*WIDE_D image, 88 + 1344 AF. AF stays Canon's. RAM only.
 * Phases: 0 stock, 1 stock layout into the owned buffer, 2 stock 5680 row with the stock sensor window,
 * 3 longer row with the wide sensor window, 4 stock again. */
#include "tap.h"
#ifndef MOCK_PHASE
extern void raw_lv_request(void);
extern void raw_lv_release(void);
extern void PauseLiveView(void);
extern int ResumeLiveView(void);
extern void dcache_clean(uint32_t,uint32_t); /* write-back only, FE32CD3B */
#define CMOS (*(volatile uint32_t *)0x12f64)
#define STOCK ((const void *)0x7e12307c)
#define AF0 (*(volatile uint32_t *)0x21a98)
#define AF1 (*(volatile uint32_t *)0x21a9c)
#endif
#include "row.h"
#include "long.h"
#define ORIGINAL 0x7e12307cu
enum { WORDS=0x37dc/4 };
static uint32_t image[WORDS] __attribute__((aligned(32)));
static uint32_t halves(uint32_t v){return (v>>16)|(v<<16);}
/* Canon's window code: 192-column groups, steps of four. Ends are exclusive here. */
static uint32_t enc(unsigned x,unsigned end)
{
    x-=4*end;
    return (x/192+1)<<8|(x%192)/4;
}
static unsigned dec(uint32_t v,unsigned end){return ((v>>8&0x3f)-1)*192+(v&255)*4+4*end;}
static uint32_t *find(uint32_t *l,unsigned n,unsigned swap,unsigned reg)
{
    uint32_t *hit=0;
    for(unsigned i=0;i<n;i++)if((swap?halves(l[i]):l[i])>>22==reg){
        if(hit)return 0;
        hit=l+i;
    }
    return hit;
}
enum { AF=1344, TRIM=0 };
/* Multiples of 24 also keep Canon at 2213 stored rows (FE20D338 drops one unless the frame is a multiple of 32). */
_Static_assert(WIDE_D%24==0&&(AFW?2*WIDE_D<AF:WIDE_D<=1296),"width step"); /* without AF columns the row is free up to the sensor's 6720 */
/* make=1: turn one stock list into the wide layout. make=0: check that a list is wide. */
static int layout(uint32_t *l,unsigned n,unsigned swap,unsigned make,unsigned mask)
{
    static const uint8_t pairs[]={0x70,0x74,0x6e,0x72};
    for(unsigned i=0;i<(swap?2u:4u);i++){
        unsigned reg=pairs[i],img=reg==0x74;
        uint32_t *p=find(l,n,swap,reg),*q=find(l,n,swap,reg+1);
        if(!p||!q)return 0;
        /* An ISO bank last used in the 100 fps mode keeps that mode's AF window until Canon uses it again.
         * At Canon's own row nothing here changes it, so leave it alone. */
        if(swap&&!img&&AFW&&!WIDE_D&&!TRIM)continue;
        unsigned x=dec((swap?halves(*p):*p)&0x3fffff,0),y=dec((swap?halves(*q):*q)&0x3fffff,1);
        if(!make){
            if(img||!AFW?(x!=1320-WIDE_D||y!=5424+WIDE_D):(y-x!=AF-2*TRIM))return 0;
            continue;
        }
        if(img?(x!=1320||y!=5424):(y-x!=AF||x%4||x>6720-AF))return 0;
        /* AFW 0: AF windows = image window, as Canon's HFR list (no AF block). */
        x=img||!AFW?1320-WIDE_D:x+TRIM;y=img||!AFW?5424+WIDE_D:y-TRIM;
        uint32_t v=reg<<22|enc(x,0),w=(reg+1)<<22|enc(y,1);
        *p=swap?halves(v):v;*q=swap?halves(w):w;
    }
    if(!swap){
        /* Line period, clocks/2 - 1. Registers 60, 5B, 5C and 5D keep Canon's AF to image switch. */
        uint32_t *s=find(l,n,0,0x51);
        if(!s||(*s&0x3fffff)!=0x2000u+(make?1444:LCLK)/2-1)return 0;
        if(make)*s+=(LCLK-1444)/2;
    }
    uint32_t *m=find(l,n,swap,0x76);
    if(!m)return 0;
    uint32_t v=swap?halves(*m):*m;
    if((v&0x3fffff)!=(make?0xffu:mask))return 0;
    if(make){v=(v&~0x3fffffu)|mask;*m=swap?halves(v):v;}
    return 1;
}
#include "afoff.h"
/* RX more rows, half above and half below: 68 and 69 are the window in units of two rows, 97 the row pairs.
 * 2C is rows/2 + 3, and 42, 44 and 46 are 11 more. V2C moves them too. */
static int tall(uint32_t *l,unsigned n,unsigned swap,unsigned make)
{
    static const struct{uint8_t reg,full;int32_t d;uint32_t stock;} r[]={
#ifdef VBIN
        /* 64 and 65 are the only words besides row counts in which photo LV (5 rows into 1) and full HD (3 into 1) differ. These are full HD's.
         * Window 27..8F1 is photo LV's: 2251 = 3 x 750 + 1. Canon's binned lists have 97 = that count + 11. */
        {0x68,0,0x27-0x26e,0x26e},{0x69,0,0x8f1-0x6aa,0x6aa},{0x97,1,RX/2,0x453},{0x64,1,0x201242-0x320921,0x320921},{0x65,1,0x102301-0x1101,0x1101},
#else
        {0x68,0,-(RX/4),0x26e},{0x69,0,RX/4,0x6aa},{0x97,1,RX/2,0x453},
#endif
#ifdef V2C
        {0x2c,1,RX/2,0x456},{0x42,1,RX/2,0x461},{0x44,1,RX/2,0x461},{0x46,1,RX/2,0x461},
#endif
    };
    if(!RX)return 1;
    for(unsigned i=0;i<sizeof(r)/sizeof(*r);i++){
        if(swap&&r[i].full)continue;
        uint32_t *p=find(l,n,swap,r[i].reg);
        if(!p)return 0;
        uint32_t v=swap?halves(*p):*p,want=make?r[i].stock:(uint32_t)(r[i].stock+r[i].d);
        if((v&0x3fffff)!=want)return 0;
        if(make){v+=r[i].d;*p=swap?halves(v):v;}
    }
    return 1;
}
static int all_lists(unsigned make)
{
    for(int k=-1;k<9;k++){
        uint32_t *l=image+(k<0?0xb24:0x1e8c+196*k)/4;
        if(!layout(l,k<0?113:49,k>=0,make,WIDE_D?0:0xff)||!afoff(l,k<0?113:49,k>=0,make)||!tall(l,k<0?113:49,k>=0,make))return 0;
    }
    return 1;
}
static int prepare(void)
{
    memcpy(image,STOCK,sizeof(image));
    if(!all_lists(1))return 0;
    /* Canon sends the per-frame bank by DMA. */
    dcache_clean((uint32_t)(uintptr_t)image,sizeof(image));
    return 1;
}
/* Canon copies AF0/AF1 into the active bank of whichever image is selected, every frame. */
static unsigned af[2],rewrites;
static int af_stock(void){unsigned a=AF0,b=AF1;return b-a==AF&&!(a%4)&&a<=6720-AF;}
#define AFX0 (AFW?af[0]+TRIM:1320u-WIDE_D)
#define AFX1 (AFW?af[1]-TRIM:5424u+WIDE_D)
static int af_trimmed(void){return AF0==AFX0&&AF1==AFX1;}
static int af_hold(void)
{
    if(af_trimmed())return 1;
    if(!af_stock())return 0;
    af[0]=AF0;af[1]=AF1;
    AF0=AFX0;AF1=AFX1;
    rewrites++;
    return 1;
}
static void af_release(void){if(af[1]&&af_trimmed()){AF0=af[0];AF1=af[1];}}
static int stock_movie(void)
{
    return lv && !lv_paused && is_movie_mode() && !RECORDING_STATE &&
        video_mode_fps==25 && video_mode_resolution==3 && !video_mode_crop &&
        lv_dispsize==1 && READ(0x1362c)==11 && READ(0x9fe8)==SH &&
        READ(0x13658)==4248 && READ(0x1365c)==2214 && READ(0x842c)==TABLE;
}
static unsigned cycle(int wide)
{
    PauseLiveView();msleep(500);
    if(!lv_paused)return 12;
    row_stock(); /* stock tap and sizes before every start, whenever Canon derives them */
    if(wide?!af_hold():(af_release(),0))return 15;
    if(wide){CMOS=(uint32_t)(uintptr_t)image;long_set();}
    else if(lactive||!long_stock()){long_clear();CMOS=ORIGINAL;if(!long_stock())return 37;}
    if(!ResumeLiveView())return 12;
    unsigned quiet=0,seen=rewrites;
    for(unsigned i=0;i<150&&(i<80||(wide&&quiet<50));i++){
        msleep(10);
        if(!wide)continue;
        if(!af_hold())return 15;
        quiet=seen==rewrites?quiet+1:0;
        seen=rewrites;
    }
    return wide&&quiet<50?15:0;
}
static void *block;
static uint32_t grant,pinned;
enum { GUARD=0x541fea44, SPAN=WALLOC };
static int guards(void)
{
    for(unsigned i=1;i<=16;i++)if(W32(grant-4*i)!=GUARD||W32(grant+((SPAN+3)&~3u)+4*i)!=GUARD)return 0;
    return 1;
}
/* Same memory bank as Canon's fixed buffer (0x4.., 0x5..), so the suppressed requests stay suppressed. */
static int reserve(void)
{
    void *skip[12];
    unsigned n=0;
    block=0;
    while(n<12&&!block){
        void *p=fio_malloc(SPAN+4096);
        if(!p)break;
        uint32_t a=(uint32_t)(uintptr_t)p;
        if(a>=0x40010000&&a+SPAN+4096<=0x5ff00000)block=p;
        else skip[n++]=p;
    }
    while(n)fio_free(skip[--n]);
    if(!block)return 0;
    grant=((uint32_t)(uintptr_t)block+127)&~63u;
    for(unsigned i=1;i<=16;i++)W32(grant-4*i)=W32(grant+((SPAN+3)&~3u)+4*i)=GUARD;
    return guards();
}
/* Canon's display path must be producing frames before any further pause (Err 70). 15 new ones within a second. */
static int alive(void)
{
    unsigned last=READ(0x47704),n=0;
    for(unsigned i=0;i<100;i++){
        if(!lv||lv_paused)return 0;
        msleep(10);
        unsigned v=READ(0x47704);
        n+=v!=last;last=v;
        if(n>=15)return 1;
    }
    return 0;
}
static void layout_is(uint32_t to,unsigned w){dest=to&0x3fffffff;width=w;pitch=w*14/8;rows=w==WLONG?TROWS_:2213;tap=w==WLONG?16:8;}
static unsigned settled(void)
{
    for(unsigned i=0;i<60;i++){
        if(ready(tap)&&route()==tap)return 1;
        msleep(10);
    }
    return 0;
}
/* The writer runs down the buffer and comes to rest at its end, three times. */
static int flows(void)
{
    unsigned busy=0,ends=0;
    for(uint32_t t=us();us()-t<1000000;msleep(2)){
        uint32_t s=READ(0xd0026400),p=READ(0xd0026408);
        if(p<dest||p>LAST)return 0;
        if(s==8&&p>dest&&p<LAST)busy=1;
        else if(!s&&p==LAST&&busy){busy=0;if(++ends==3)return 1;}
    }
    return 0;
}
/* Someone else stopped Live View in the middle of a take: mode dial, power saving. Canon may start it again within a moment, so its own
 * pointers and sizes go back at once, while it stands still. Without that the long row could run past Canon's short buffer. */
static unsigned away;
static void watch(void)
{
    if(away||(lv&&!lv_paused))return;
    away=1;
    row_stock();af_release();long_clear();CMOS=ORIGINAL;wwiden=0;
    WIDE_SYNC();
}
#include "live.h"
/* The long row, the take, and Canon's pointers back. The caller restarts Live View after it. */
static unsigned wide(void)
{
    unsigned before=winstalls;
    wwiden=1;
    if(!wide_evf_set())return 32;
    if(!long_evf_set())return wide_evf_clear()?34:(pinned=1,33);
    wrow=WLONG;
    unsigned error=cycle(1);
    /* No frames: put Canon's pointers back and stop. A further pause here caused Err 70. */
    if(!error&&!alive()){long_clear();CMOS=ORIGINAL;pinned=1;return 35;}
    if(!wide_evf_clear()){pinned=1;return error?error:33;}
    if(!error&&!lfixed)error=36;
    if(!error&&(wrefused||winstalls!=before+1))error=26;
    if(!error){
        layout_is(grant,WLONG);
        error=!settled()?1:!flows()?4:W32(LTIME)!=LVS||W32(LTIME+4)!=LCLK||W32(0x12f74)-(LVS-2)>4?38:live();
        if(suite&&!pinned&&!ltasks){shoot_free_suite(suite);suite=0;}
        watch();
        if(!error&&!settled())error=51;
    }
    if(!long_evf_clear()){pinned=1;return error?error:33;}
    if(!error&&!away&&(!af_trimmed()||!all_lists(0)))error=16;
    return error;
}
static unsigned phases(void)
{
    hook=TABLE;
    layout_is(BASE,4248);
    if(!ready(8)){ /* the tap writes nothing before the first start of Live View, which wide() does */
        unsigned g=READ(SH+0x26410),s=READ(SH+0x3724c);
        if(!((g==0x03751270&&s==0x120)||(g==0x08a41d0a&&s==0x20)))return 22;
    }
    if(!alive())return 28;
    if(!wide_prepare(grant)||!wide_hook())return 27;
    hook=READ(WSLOT);
    unsigned error=wide();
    if(pinned)return error?error:33;
    /* The dial was turned but Live View still runs: leave the restart to Canon. */
    for(unsigned i=0;i<300&&!away&&!is_movie_mode();i++){msleep(10);watch();}
    if(away){
        /* Free the grant only when Canon runs again with its own table and the writer stays out of it for 200 ms. */
        for(unsigned i=0,quiet=0;i<500&&quiet<20;i++){
            unsigned p=READ(0xd0026408),low=grant&0x3fffffff;
            msleep(10);
            quiet=lv&&!lv_paused&&READ(0x842c)==TABLE&&long_stock()&&W32(SEL)==8&&(p<low||p>low+SPAN)&&(READ(SH+0x26408)<low||READ(SH+0x26408)>low+SPAN)?quiet+1:0;
            if(quiet==20)return error?error:68;
        }
        pinned=1;
        return error?error:68;
    }
    if(!alive()){long_clear();CMOS=ORIGINAL;pinned=1;return error?error:29;}
    wwiden=0;
    if(cycle(0)){pinned=1;return error?error:12;}
    if(!long_stock()){pinned=1;return error?error:37;}
    if(!wide_unhook()){pinned=1;return error?error:30;}
    hook=TABLE;
    layout_is(BASE,4248);
    /* Canon's table, sizes and destination must be back, and the writer in Canon's buffer for 200 ms, before the grant may go.
     * Canon touches its settings between frames, so one bad reading only starts the 200 ms again. */
    unsigned back=0;
    for(unsigned k=0;k<3&&!back;k++){
        back=settled();
        for(unsigned i=0;i<20;i++){unsigned p=READ(0xd0026408);back&=ready(tap)&&route()==tap&&p>=BASE&&p<=BASE+pitch*rows;msleep(10);}
    }
    if(!back){pinned=1;return error?error:101;}
    if(!error&&!af_stock())error=17;
    return error;
}
static void fresh(void)
{
    away=winstalls=wrefused=wredirect=wother=wcaught=wcalls=0;
    lfixed=ltimed=lpend=lsent=0;llogs=0;rewrites=0;af[0]=af[1]=0;
}
static unsigned take(void)
{
    if(!stock_movie()||raw_lv_is_enabled())return 20;
    if(CMOS!=ORIGINAL||READ(0xfe5a3bb8)!=0x12f38)return 10;
    fresh();
    if(!af_stock()||!prepare())return 11;
    unsigned bad=long_prepare();
    if(bad)return bad;
    if(!reserve())return 25;
    raw_lv_request();msleep(350);
    unsigned error=stock_movie()&&raw_lv_is_enabled()?phases():21;
    /* Pinned: the writer may still use the grant and this module's hook. Change nothing else. */
    if(pinned)return error;
    raw_lv_release();msleep(350);
    if(guards())fio_free(block);
    else if(!error)error=31;
    return error;
}
