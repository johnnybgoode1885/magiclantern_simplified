/* Native simulation. 4 GiB sparse map holds camera memory, with ROM and sensor lists given on the command line.
 * Canon's two driver entries are stand-ins at their real addresses. Geometry comes from what the module wrote. */
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#define MOCK_PHASE
#ifdef SQUEEZE
#define CSTART 336 /* first picture byte of a combined row */
#else
#define CSTART 280
#endif
#ifndef WIDE_D
#define WIDE_D 120
#endif
static uint8_t *mem;static int moviemode=1;static unsigned magnify=1;
#define W32(a) (*(volatile uint32_t *)(mem+(uint32_t)(a)))
#define ENGIO(p) engio(p)
static void engio(const void *p);
#define SENSOR(p) mock_sensor(p)
static int mock_sensor(const uint32_t *l);
#define WIDE_ALIAS(p) ((uint32_t)(uintptr_t)(p))
#define WIDE_CLEAN(p,n) ((void)(p))
#define WIDE_SYNC() ((void)0)
#define WIDE_LOCK() 0
#define WIDE_UNLOCK(x) ((void)(x))
#define dcache_clean(a,n) ((void)(a))
#define lv (!paused)
#define lv_paused paused
#define is_movie_mode() moviemode
#define RECORDING_STATE 0
#define video_mode_fps 25
static int video_mode_resolution=3;
#define video_mode_crop 0
#define lv_dispsize magnify
#define raw_lv_is_enabled() raw
#define lv_raw_get_width() ((int)W32(0x13660))
#define lv_raw_get_height() ((int)W32(0x13664))
#define lv_raw_get_bits_per_pixel() 14
#define lv_raw_get_buffer() 0x46201988u
#define CMOS W32(0x12f64)
#define STOCK stock
#define AF0 W32(0x21a98)
#define AF1 W32(0x21a9c)
static uint32_t stock[0x37dc/4];
static unsigned t,raw,paused,cycles,fault,dead,freed,start=1320,total=5680,afcols=1344;
#define PEPPER 0x406abf60u
#define SHW 0x40d6c000u
static unsigned combined;
#ifdef LIVE
#include <ucontext.h>
enum { LVC=4336+2*WIDE_D, LVP=LVC*14/8 };
static ucontext_t co_main;static int co_now=-1;
static struct { ucontext_t c; void (*f)(void *); void *a; unsigned wake; int live; } co[8];
/* What each raw slot holds: the frame written last, the one being written. Rows arrive 15 ms after the request, one pair in 25.44 us. */
static struct { uint32_t a; unsigned cur,prev,t0,skip; } ls[16];static unsigned lserial,lcount;
static volatile uint32_t live_on;
static void live_request(uint32_t d);
#endif
static unsigned nrows=2214;
static unsigned seq=340; /* register 60 */
#define wend (4000+(unsigned)(trows*(period/50.)))
static unsigned period;
static int widened(void){return W32(0x56a34)==16;}
/* One RAW write every 80 ms from t=4000, lasting 32 ms. A request fixes its destination at the start. */
static unsigned target,tpitch=7434,trows=2213,done=30,lastslot=~0u,cbr;
static void frame(void);static void scan(void);
static uint32_t seen_list;
static unsigned begun=4000; /* start of the running write: 4 ms into an even frame, 44 ms with an odd one */
static void request(int odd){
    static uint32_t rq[0xc0/4];
    {
        rq[0x70/4]=odd?0x43b50000:0x761a8000;rq[0x7c/4]=0x46201988;
        ((int(*)(void*))(uintptr_t)(W32(0x842c)==0xfede36e4?0xfe20bbf3u:((uint32_t*)(uintptr_t)W32(0x842c))[12]))(rq);
        if(rq[0x7c/4]!=0x46201988)abort();
        uint32_t d=W32(W32(0x13620)+0x110);
        if(!odd&&!d)abort();
#ifdef LIVE
        if(odd&&!d&&live_on)lserial++; /* Canon writes no RAW for this one */
#endif
        if(odd&&!d)return;
        if(odd&&d>>29!=3)abort();
        begun=t/80000*80000+(odd?44000:4000);
        target=d&0x3fffffff;tpitch=W32(0x56a3c)*14/8;
        if(target==0x6201988&&tpitch!=7434)abort(); /* the overrun this module must avoid */
        W32(SHW+0x26408)=target;trows=W32(0x56a40);
#ifdef LIVE
        live_request(target);
#endif
W32(SHW+0x26410)=(trows-1)<<16|tpitch;W32(SHW+0x37014)=W32(0x56a34)<<16;
    }}
static void step(void){
    if(!raw||paused||dead||W32(SHW+0x3724c)!=0x20)return; /* the tap only writes RAW after the first LV restart */
    unsigned s=t/80000,ph=t%80000;
    static unsigned lastodd=~0u;
    if(s!=lastslot&&ph>=4000){lastslot=s;request(0);}
    if(ph>=44000&&lastodd!=s){lastodd=s;if(lastslot==s)request(1);}
    if(ph>=wend&&done<30+s+1&&lastslot==s){done=30+s+1;cbr=target+tpitch*trows;}}
static uint64_t get_us_clock(void){t++;step();return 0x1fffe0000ull+t;} /* 64 bit as in Magic Lantern, beyond 2^32 us of uptime */
#ifdef LIVE
static void co_all(void){for(int i=0;i<8;i++)if(co[i].live&&(int)(t-co[i].wake)>=0){co_now=i;swapcontext(&co_main,&co[i].c);co_now=-1;}}
#else
#define co_all()
#endif
static void msleep(int ms){
#ifdef LIVE
    if(co_now>=0){co[co_now].wake=t+ms*1000;swapcontext(&co[co_now].c,&co_main);return;}
#endif
    for(int i=0;i<ms;i++){t+=1000;step();if(!dead&&!paused)W32(0x47704)=t/40000;co_all();if(raw&&!paused&&!(i%10))frame();}if(!dead&&!paused)W32(0x47704)=t/40000;}
/* Short row: ML's callback ran for about one frame in three. */
static unsigned raw_5d4_write_completions(void);
static unsigned raw_5d4_write_ticks(void){return (0xfffe0000u+(t%80000>=wend?t/80000:t/80000-1)*80000+wend)&0xfffff;}
static unsigned raw_5d4_write_edmac8(void){return cbr;}
static int widened(void);
/* Both states occur on the camera: tap idle until the next start of Live View, or already writing. */
static void raw_lv_request(void){static unsigned n;raw=1;int idle=n++!=1;W32(SHW+0x3724c)=idle?0x120:0x20;W32(SHW+0x26410)=idle?0x03751270:0x08a41d0a;W32(SHW+0x37014)=8<<16;}
static void raw_lv_release(void){raw=0;}
static unsigned afoff_on;
static unsigned pos(unsigned v){return ((v>>8)-1)*192+(v&255)*4;}
static uint32_t *current(void){return CMOS==0x7e12307c?stock:(uint32_t*)(uintptr_t)CMOS;}
static void load(void){
    uint32_t *l=current();
    for(int k=-1;k<9;k++){
        uint32_t *p=l+(k<0?0xb24:0x1e8c+196*k)/4;unsigned r[512]={0};
        for(int i=0;i<(k<0?113:49);i++){uint32_t v=k<0?p[i]:(p[i]>>16)|(p[i]<<16);if(v>>22<512)r[v>>22]=v&0x3fffff;}
        unsigned a=pos(r[0x74]),b=pos(r[0x75])+4,c=pos(r[0x70]),d=pos(r[0x71])+4;
        if(!(d-c==1344||(c==a&&d==b)||(k==3&&AFW&&c==48&&d==2200))||a%12||b%12||a+b!=1320+5424)abort();
#ifndef AFW
#define AFW 1344
#endif
        /* AFW 0: AF windows = image window, no AF time in the line. */
        afcols=(c==a&&d==b&&!AFW)?0:1344;
        total=b-a+144+afcols+88;
        {unsigned top=r[0x68],bot=r[0x69],n=bot-top+1;static int bin;if(k<0){bin=r[0x64]==0x201242;if(bin?r[0x65]!=0x102301:r[0x64]!=0x320921||r[0x65]!=0x1101)abort();}
            if(top+bot!=0x26e + 0x6aa)abort();
            if(bin){if((n-1)%3)abort();n=(n-1)/3+11+1085-1107;}else if((n-1085)%2)abort();
            if(k<0){nrows=2214+2*(int)(n-1085);if(r[0x97]*2!=nrows)abort();}else if(2214+2*(int)(n-1085)!=(int)nrows)abort();}
        start=a;if(k<0)period=(r[0x51]&0xfff)+1;
        if((r[0x76]&255)!=(a==1320?0xffu:0))abort();
        if(k<0&&AFP>=5&&r[0xda]==0x3fffffu){ /* the whole set, all or nothing. Image position is the camera's answer; the model keeps it. */
            static const unsigned w[13][2]={{0x53,AFP==7?0x101ec:AFP==8?0x2be:AFP==5?0x102be:0x1ec},{0x5b,0x3fffff},{0x5c,0xd517f},{0x5d,0x3ff97d},{0x60,0xfff},{0xda,0x3fffff},{0xdc,0x86934},
                {0xde,0x3fffff},{0xe0,0x86934},{0xfe,0x3fffff},{0x127,0x3fffff},{0xd3,AFP==6||AFP>=9?8:7},{0xd4,AFP==6||AFP>=9?0x4809:0x4008}};
            if(r[0x6c]!=(AFP==10?0x80000u:0))abort();
            if(r[0xa9]!=(AFP==9?0x508a0u:0xb9972u))abort();
            for(int j=0;j<13;j++)if(r[w[j][0]]!=w[j][1])abort();
            seq=340;afoff_on=1;}
        else if(k<0){if(r[0x53]!=0x102beu||r[0xa9]!=0xb9972u||r[0xd3]!=7||r[0xd4]!=0x4008u)abort(); /* stock must come back whole */
            seq=r[0x60]&4095;if(r[0x60]>>12!=16||seq!=340||r[0x5c]!=0x13e0b2u)abort();
            unsigned on=r[0xda]==0x3fffffu;
            if(on?(r[0x5b]!=0x3fffffu||r[0x5d]!=0x3ff8b0u||r[0xde]!=0x3fffffu||r[0xdc]!=r[0xd8]||r[0x127]!=0x3fffffu)
                 :(r[0x5d]!=0x868b0u||r[0x5b]!=0xb610fu||r[0xdc]!=0x3fffffu||r[0xde]!=0xefa06u))abort();
            afoff_on=on;}
        else if((r[0x127]==0x3fffffu)!=afoff_on)abort(); /* banks and list must agree */
    }}
/* Canon's TG start and width list. Frames need every row and line value to agree. */
static uint32_t tg[0x2000];
static unsigned period=722,lists;
static void tgput(uint32_t a,uint32_t v){if(a>>16!=0xd000||(a&0xffff)>=0x8000)abort();tg[(a&0xffff)/4]=v;}
static void engio(const void *p){const uint32_t *q=p;while(*q!=~0u){tgput(q[0],q[1]);q+=2;}lists++;}
static void engmem(uint32_t a){if(a<0xfe000000u&&a!=0x13144u){engio((void*)(uintptr_t)a);return;}for(;W32(a)!=~0u;a+=8)tgput(W32(a),W32(a+4));}
static unsigned tabcell(unsigned off){uint32_t p=W32(0xed24+0x3c);return p==0x7e21414cu?((uint16_t*)(mem+p))[12*5+3+off]:((uint16_t*)(uintptr_t)p)[12*5+3+off];}
static void tg_start(void){
    engmem(0xfee2e010);engmem(W32(0x12f98));engmem(0x13144);
    W32(0x47bf0)=tabcell(0);W32(0x47bf4)=tabcell(0x390);W32(0x47bf8)=tabcell(0x1c8);W32(0x47bfc)=tabcell(0x2ac);
    if((uint64_t)W32(0x47bf0)*W32(0x47bf4)*25>50000000)abort(); /* LipSyncCalc */
    if(W32(0x47bf8)>=W32(0x47bfc)||W32(0x47bfc)>W32(0x47bf0))abort();
    W32(0xed2c)=0;}
static int consistent(void){
    unsigned row=total,c=row/4+(row==5680?24:!AFW?SPARE:WIDE_D<=312?80:WIDE_D<=456?76:28),h=(384*64-row+63)/64;
    if(nrows!=2214&&(row==5680||nrows!=2214+RX))return 0;
    if(tg[0x6804/4]>>16!=nrows/2||W32(0x47bf8)!=nrows/2+3||W32(0x56a40)!=(W32(0x56a34)==8?2213:nrows)||W32(0x13664)!=2214)return 0;
    return (tg[0x6804/4]&0xffff)==row/4+2&&tg[0x6824/4]==row/4+10&&tg[0x6830/4]==row/4+10&&tg[0x7898/4]==row/16-1&&
        tg[0x7888/4]==(0x3000000|h)&&tg[0x788c/4]==(0x6000000|(0x600-h))&&tg[0x7890/4]==(0x9000000|(0x600+h))&&tg[0x7894/4]==0xc00-h&&
        tg[0x6008/4]==(c-1)*0x10001&&tg[0x600c/4]==(c-1)*0x10001&&tg[0x6010/4]==c-1&&tg[0x6000/4]==1&&period==c/2&&W32(0x47bf4)==c&&W32(0x47bf0)==(row==5680?1385:2000000/c)&&tg[0x6014/4]==W32(0x47bf0)-1&&W32(0x47bfc)==W32(0x47bf0)-45&&
        (W32(0x56a34)==8?1:W32(0x56a3c)==row);}
static uint32_t canon_vbuf(uint32_t x,uint32_t z,uint32_t e){
    if(x!=1||z!=2||e!=3)abort();
    /* FE356C04 reloads the timing from whatever table is set, before the frame length is used */
    W32(0x47bf0)=tabcell(0);W32(0x47bf4)=tabcell(0x390)-(fault==12&&cycles==1);W32(0x47bf8)=tabcell(0x1c8);W32(0x47bfc)=tabcell(0x2ac);
    if(W32(0xed2c)==0||W32(0x47c2c)==3)engmem(0xfee2dd58); /* FE5A3D96, FE5A3F9C, FE5A4256 */
    W32(0x12f74)=2000000/tabcell(0x474); /* FE5A5634 corrects the periods with this line time, FE5A4CE4 sends them */
    tgput(0xd0006014,W32(0x12f74)-1);tgput(0xd0006024,W32(0x12f74)-1);
    if(W32(0xed2c)<2)W32(0xed2c)++;
    return 0;}
#define MLEVF 0x1e68a1u /* Magic Lantern's wrapper around Canon's input 5 handler */
static unsigned mlsync;
static uint32_t ml_evf(uint32_t x,uint32_t z,uint32_t e){uint32_t r=canon_vbuf(x,z,e);mlsync++;return r;}
static unsigned combined; /* three rows into one, sent live */
static unsigned sends,stale,undone; /* undone: live words put Canon's AF values back over the AF-off set */
static int mock_sensor(const uint32_t *l){ /* only known registers, terminated, never while paused */
    static const uint8_t r[6]={0x60,0x5b,0x5c,0x5d,0xd3,0xd4};
    if(AFP>=5&&!AFW&&afoff_on)for(unsigned i=0;l[i]!=~0u;i++)if(l[i]==(0x5bu<<22|0xb610f)||l[i]==(0x60u<<22|0x10154))undone=1;
    if(paused)abort();
#ifdef LIVEBIN
    if(l[0]>>22==0x64){
        static const uint32_t w[2][5]={{0x320921,0x1101,0x453+RX/2,0x26e -RX/4,0x6aa + RX/4},{0x201242,0x102301,0x2f9,0x27,0x8f1}};
        static const uint16_t g[5]={0x64,0x65,0x97,0x68,0x69};
        unsigned b=l[0]==(0x64u<<22|w[1][0]);
        for(int i=0;i<5;i++)if(l[i]!=((uint32_t)g[i]<<22|w[b][i]))abort();
        if(l[5]!=~0u||b==combined)abort();
        for(int k=0;k<9;k++){unsigned n=0;for(int i=0;i<49;i++){uint32_t v=current()[(0x1e8c+196*k)/4+i];v=v>>16|v<<16;for(int j=3;j<5;j++)n+=v==((uint32_t)g[j]<<22|w[b][j]);}if(n!=2)abort();} /* the banks must agree */
        combined=b;if(fault==25||fault==26)dead=b||fault==26;
        sends++;return 1;}
#endif
    if(l[0]>>22==0x53&&l[1]==~0u){W32(0xd00078d4)=(l[0]&0x3fffff)==0x102be?355:0;sends++;return 1;}
    for(int i=0;i<6;i++)if(l[i]>>22!=r[i])abort();
    if(l[6]!=~0u||l[7]!=~0u)abort();
    sends++;return 1;}
static unsigned settle;
static void frame(void){
    uint32_t h=W32(0x01ac0000+53*8+4);
    if(h!=MLEVF&&h!=0xfe0fdd71){ /* frames keep running through Canon's handler, which resends its width list */
        ((uint32_t(*)(uint32_t,uint32_t,uint32_t))(uintptr_t)h)(1,2,3);
        if(widened()&&total!=5680&&!dead&&!consistent())abort();}
    else if(!dead&&!paused&&total!=5680){canon_vbuf(1,2,3);stale=1;}
    uint32_t *l=current()+(0x1e8c+196*3)/4;
    for(int i=0;i<49;i++){uint32_t v=(l[i]>>16)|(l[i]<<16);
        if(v>>22==0x70)v=0x70u<<22|(AF0/192+1)<<8|(AF0%192)/4;
        else if(v>>22==0x71)v=0x71u<<22|((AF1-4)/192+1)<<8|((AF1-4)%192)/4;else continue;
        l[i]=(v>>16)|(v<<16);}
    if(settle&&++settle>2){load();settle=0;}}
static void scan(void){ /* Canon's stock derivation, FE20CD40 */
    W32(0x13658)=W32(PEPPER+0x2e0)=W32(0x406ac4a0+24)=4248;W32(0x406ac300+20)=W32(0x406ac300+24)=8496;
    W32(0x13660)=W32(0x56a3c)=4248;W32(0x56a30)=8;W32(0x56a34)=8;W32(0x56a38)=0;W32(0x56a40)=2213;W32(0x56a44)=2;
    static const unsigned s[7][2]={{0x74,0xfee31494},{0x8c,0xfee3108c},{0xa4,0xfee319ac},{0xd4,0xfee311fc},{0x104,0xfee3112c},{0x164,0xfee31524},{0x2cc,0xfee31a3c}};
    for(int i=0;i<7;i++)W32(PEPPER+s[i][0])=s[i][1];
    if(W32(0x56a34)==16)abort(); /* row_stock() must have run */
    if(fault==4&&cycles==1)W32(0x136bc)=1;else W32(0x136bc)=0;}
static void PauseLiveView(void){if(dead||combined)abort();paused=1;W32(0x13608)=0;W32(0x842c)=0;if(fault==10)scan();} /* FE13FA06 */
static int ResumeLiveView(void){
    cycles++;if(fault!=10)scan();W32(0x842c)=0xfede36e4; /* FE13FA1A */
    if(AF1-AF0!=1344&&!(!AFW&&AF1-AF0==4104+2*WIDE_D))abort(); /* AFW 0: AF limits = image window while wide */
    if(fault==8&&cycles==1)W32(0x00a5e270)=0xfeb61934; /* the Evf object was recreated on Canon's matrix */
    if(W32(0x56a34)!=8||W32(0x56a3c)!=4248||W32(0x56a40)!=2213)abort();
    ((uint32_t(*)(uint32_t,uint32_t,uint32_t))(uintptr_t)W32(W32(0x00a5e270)+34*8+4))(7,8,9);
    W32(0x00a5e270)=0x01ac0000;
    W32(0xed24+0x3c)=0x7e21414c; /* FE3571D2 */
    load();tg_start();
    if(!(fault==11&&cycles==1))for(int i=0;i<2;i++)((uint32_t(*)(uint32_t,uint32_t,uint32_t))(uintptr_t)W32(0x01ac0000+(i?63:53)*8+4))(1,2,3);
    if(!consistent())dead=1;
    if(fault==1&&cycles==1)dead=1;
    if(fault==6&&cycles==2)dead=1;
    paused=0;settle=1;W32(SHW+0x3724c)=0x20;(void)0;
    return 1;}
static uint32_t canon_evf(uint32_t x,uint32_t z,uint32_t e){
    if(x!=7||z!=8||e!=9)abort();
    uint32_t tab=W32(0x842c);
    return ((uint32_t(*)(void))(uintptr_t)(tab==0xfede36e4?0xfe20b9adu:((uint32_t*)(uintptr_t)tab)[6]))();}
static uint32_t canon_driver(void){if(!W32(0x13608)){W32(0x13608)=1;seen_list=W32(PEPPER+0x164);}return 0;}
static int canon_request(void *a){uint32_t*p=a;W32(W32(0x13620)+0x110)=((p[0x70/4]^p[0x7c/4])>>29&1)?p[0x7c/4]:0;return 0;}
static void stub(uintptr_t at,void *fn){uint8_t *p=(void*)at;uint64_t f=(uintptr_t)fn;p[0]=0x48;p[1]=0xb8;memcpy(p+2,&f,8);p[10]=0xff;p[11]=0xe0;}
static uint32_t keepbuf[720*480];static int keeping;
static unsigned blocks;static uint32_t lastat,lastlen;
static void *fio_malloc(unsigned n){
    static const uint32_t at[]={0x30000000,0x6a000000,0x4c000000};
    if(n==sizeof keepbuf){if(fault==20||keeping++)return 0;return keepbuf;}
    if(fault==5||blocks>=3)return 0;
    lastlen=n;return (void*)(uintptr_t)(lastat=at[blocks++]);}
static void fio_free(void *p){if(p==(void*)keepbuf){keeping--;return;}if((uintptr_t)p==0x4c000000){if(W32(0x842c)!=0xfede36e4||widened()||(target>>24)==0x0c)abort();freed=1;}}
static uint32_t read_reg(uint32_t a){
    unsigned active=!dead&&!paused&&!(undone&&widened()&&total!=5680)&&lastslot!=~0u&&t>=begun&&t-begun<wend-4000&&!(fault==2&&widened()&&(total!=5680||afoff_on));
    {uint32_t b=target|0x40000000u;if(lastat==0x4c000000&&b>=lastat&&b<lastat+lastlen&&b+tpitch*trows>lastat+lastlen){fputs("READOUT PAST BUFFER\n",stderr);abort();}}
    if(a==0xd0026400){step();return active?8:0;}
    if(a==0xd0026408){step();return active?target+(unsigned)((t-begun)*(double)tpitch/(period/50.)):target+tpitch*trows;}
    return W32(a);}
#define READ read_reg
static unsigned hash(unsigned a){a*=2654435761u;a^=a>>15;a*=2246822519u;return a^a>>13;}

static unsigned site(unsigned x,unsigned y){
    if(stale&&widened()&&total!=5680)x=(x+(y/2)*200)%total; /* released hook: lines lose 200 pixels per pair */
    unsigned n=hash(x+5920*y+t/80000*7919)%30;
    if(!widened())x+=1432; /* tap 8 starts after the AF block */
    unsigned A=widened()?afcols:1344;
    if(x<A)return afoff_on?2046+n/15:600+n+hash(x)%900;
    if(x<A+88)return 2046+x%2*2;
    x-=A+88;
    unsigned c=start+x-144;
    if(x<144)return 512+n;
    if(fault==3&&start!=1320&&c>=5424&&c<5424+WIDE_D)return 2049+n/15;
    return 4000+hash(c+7000*y)%600+((c^y)&1?400:0)+n;}
static unsigned site(unsigned x,unsigned y);
static unsigned combined;
static unsigned site_long(unsigned x,unsigned y){unsigned w=W32(0x56a34);W32(0x56a34)=16;unsigned v=site(x,y%nrows);W32(0x56a34)=w;return v;}
/* Canon's stage before tap 8: passes 4248 and skips 1432 of every 5680 columns, counted across lines. */
static unsigned strip(unsigned s,unsigned y){
    if(widened()||total==5680)return site(s,y);
    unsigned long long n=(unsigned long long)y*(tpitch*8/14)+s,q=n/4248*5680+1432+n%4248;
    return site_long((unsigned)(q%total),(unsigned)(q/total));}
/* the second buffer keeps its last frame while the first is written */
static uint32_t grant2;
static unsigned base_of(unsigned a){unsigned b=grant2&0x3fffffff;a&=0x3fffffff;
    return grant2&&a>=b&&a<b+tpitch*trows?b:target;}
static int frozen;
#ifdef LIVE
static unsigned live_rows(int i){if(ls[i].skip)return 0;int d=(int)(t-ls[i].t0)-15000;return d<0?0:d*100/1272;}
static void live_request(uint32_t d){
    if(d==0x0c000040&&live_on)lserial++; /* a frame without a slot */
    if(d==0x0c000040||d==0x6201988)return;
    unsigned i=0;while(i<lcount&&ls[i].a!=d)i++;
    if(i==lcount){if(i==16)abort();lcount++;ls[i].a=d;}
    for(unsigned k=0;k<lcount;k++)if(k!=i&&d<ls[k].a+LVP*2214&&ls[k].a<d+LVP*2214){fputs("SLOTS OVERLAP\n",stderr);abort();}
    static const uint32_t m[]={0x12000000,0x15460000,0x32000000,0x35460000};
    for(int k=0;k<4;k++)if(m[k]+16>d&&m[k]<d+LVP*2214){fputs("SLOT OVER A HEAP HEADER\n",stderr);abort();}
    ls[i].prev=ls[i].cur;ls[i].cur=++lserial;ls[i].t0=t;ls[i].skip=fault==40&&lserial==12;}
static int live_slot(unsigned a){a&=0x3fffffff;for(unsigned i=0;i<lcount;i++)if(a>=ls[i].a&&a<ls[i].a+LVP*2214)return i;return -1;}
static unsigned live_px(int i,unsigned x,unsigned y){unsigned s=y<live_rows(i)?ls[i].cur:ls[i].prev;return hash(x+LVC*y+s*9600000u)&0x3fff;}
#endif
static unsigned pixel(unsigned a){
#ifdef LIVE
    int li=live_slot(a);
    if(li>=0){unsigned off=(a&0x3fffffff)-ls[li].a,y=off/LVP,bit=(off%LVP)*8,s=bit/14,o=bit%14;
        return (live_px(li,s,y)<<14|(s<LVC-1?live_px(li,s+1,y):0))>>(12-o)&65535;}
#endif
    
    unsigned off=(a&0x3fffffff)-base_of(a),y=off/tpitch,bit=(off%tpitch)*8,s=bit/14,o=bit%14;
    if(off%2||y>=nrows)abort();
    unsigned v=combined&&y>=1522?2046u<<14|2050u:strip(s,y)<<14|strip(s+1,y);
    return v>>(12-o)&65535;}
static unsigned word(unsigned a){static unsigned n;
#ifdef LIVE
    int li=live_slot(a);if(li>=0&&W32(a)==0x5a17c0de){if(live_rows(li)<2214)return 0x5a17c0de;W32(a)=0;}
#endif
    if(a&3)abort();n++;if(!(n&3)){t++;step();}
    if(fault==16&&n>30000&&n<34000)t+=4; /* a burst of interrupts during one read */
    unsigned lo=pixel(a);return lo|pixel(a+2)<<16;}
#define PIXEL word
#define SHOWN 4
static unsigned cword(unsigned a){static unsigned n;if(a&3)abort();if(!(++n&15)){t++;step();}if((a&0x3fffffff)-base_of(a)>=tpitch*trows)abort();unsigned l=pixel(a);return l|pixel(a+2)<<16;}
#define CPIXEL cword
struct show_marv{uint32_t signature;uint32_t *bitmap_data;};
static uint32_t screen[960*540],screen0[960*540];
static struct show_marv marv={0x5652414d,screen},*rgb_vram_info=&marv;
struct semaphore{int held;};static struct semaphore wsem,*winsys_sem=&wsem;static void *bmp_lock;static int locks,composed,redrawn,busy;
static void AcquireRecursiveLock(void *l,int x){(void)l;(void)x;locks++;}
static void ReleaseRecursiveLock(void *l){(void)l;if(--locks<0)abort();}
static int take_semaphore(struct semaphore *s,int ms){(void)ms;if(locks!=1||s->held)abort();if(fault==19&&(++busy==1||busy==3)){t+=50000;return 1;}s->held=1;return 0;}
static int give_semaphore(struct semaphore *s){if(!s->held)abort();s->held=0;return 0;}
static int zebra_should_run(void){return 0;}
static void redraw(void){if(locks||wsem.held)abort();redrawn++;}
static unsigned hides,shows;
static void PLANE(int on){if(on){hides++;W32(0x40600024)|=1;}else{shows++;W32(0x40600024)&=~1u;}}
static void COMPOSE(void){if(wsem.held||locks!=1||!(W32(0x40600024)&1))abort();t+=2000;composed++;if(composed<=2)for(int y=0;y<480;y++)for(int x=0;x<720;x++)if(screen[(30+y)*960+120+x]!=screen[(30+(y&~1))*960+120+(x&~1)])abort();}

static unsigned raw_5d4_write_completions(void){static unsigned held;if(widened()&&total!=5680&&!AFW)return held;return held=done;}
#include "mock_live.h"
#define continuous_af_movie servo
static int other_raw;
#define get_config_var(k) (other_raw)
static int task_create_optional(const char *n, int p, int sz, void (*fn)(void *), void *arg)
{
    unsigned id = task_create(n,p,sz,fn,arg);
    return id && !(id & 1);
}
#include "raw4k2c.c"
static int key_event(int p){struct event e={0,p,0,0};extern unsigned key32(void *);return key32(&e);}
unsigned key32(void *e){static struct event *low;if(!low){low=mmap((void*)0x20000000ul,4096,3,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0);}*low=*(struct event *)e;return raw4k2c_key((unsigned)(uintptr_t)low);}
static int stock_again(void)
{
    if(W32(0x01ac0000+34*8+4)!=0xfe0fe6e7&&!(pinned&&dead))return 8;
    if(W32(0x12f98)!=0xfee2e778||W32(0xed24+0x3c)!=0x7e21414cu||W32(0x12f64)!=0x7e12307c)return 10;
    if(fault!=14)for(int i=0;i<12;i++)if(W32(0x13144+4*i)!=group_word(i, 5680))return 10;
    if(pinned)return 0;
    if(W32(0x56a34)!=8)return 15;
    for(int i=53;i<57;i++)if(W32(0x01ac0000+8*i+4)!=(fault==17&&i==55?0xfe0fdd71:MLEVF))return 10;
    if(W32(0x842c)!=0xfede36e4||AF1-AF0!=1344||raw||paused||wwiden||lactive)return 3;
    return 0;
}
/* One press, wait for the end. Prints: take, status, frames asked for, lost, frames per card, files, name, notice. */
static int one(int n,unsigned seconds)
{
    press_at=seconds;blocks=0;freed=0;notice[0]=0;shown=0;
    if(key_event(0x1e))abort(); /* the press must never reach Canon */
    if(status==IDLE){printf("take %d refused: %s\n",n,notice);return 0;}
    char path[32];
    unsigned g = raw4k2c_last_clip(path, sizeof(path));
    if (!g || path[0] || custom!=1) return 20;
    for(int i=0;i<200&&status!=IDLE;i++)msleep(1000);
    if(status!=IDLE)return 21;
    if(custom||powersave_held)return 22;
    if (g != raw4k2c_last_clip(path, sizeof(path))) return 23;
    if (last_error ? path[0] != 0 : strcmp(lname,path) != 0) return 24;
    printf("take %d status %u asked %u lost %u cf %u sd %u parts %u name %s pinned %u notice %s\n",n,last_error,lput,lnoslot+lnocell+llate+ldma,split.lane[0].frames,split.lane[1].frames,lparts,lname+9,pinned,notice);
    int e=stock_again();if(e)return e;
    if(!pinned&&!ltasks&&(held||files||channels||suite))return 12;
    if(block&&!freed&&!pinned)return 4;
    return 0;
}
int main(int c,char **v){
    (void)c;mem=mmap(0,1ull<<32,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE,-1,0);
    if(mem==MAP_FAILED)return 9;
    fault=atoi(v[1]);FILE*f=fopen(v[2],"rb");if(!f||fread(stock,1,sizeof stock,f)!=sizeof stock)return 9;
    f=fopen(v[3],"rb");if(!f||fread(mem+0xfe000000u,1,0x2000000-4,f)<0x1000000)return 9;
    uint8_t *code=mmap((void*)0xfe20b000ul,4096,7,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0);
    if(code!=(void*)0xfe20b000ul)return 9;
    stub(0xfe20b9ad,canon_driver);stub(0xfe20bbf3,canon_request);
    if(mmap((void*)0xfe0fe000ul,4096,7,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0)!=(void*)0xfe0fe000ul)return 9;
    stub(0xfe0fe6e7,canon_evf);
    if(mmap((void*)0xfe0fd000ul,4096,7,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0)!=(void*)0xfe0fd000ul)return 9;
    if(mmap((void*)0x1e6000ul,4096,7,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0)!=(void*)0x1e6000ul)return 9;
    stub(MLEVF,ml_evf);W32(MLEVF+31)=fault==18?0:0xfe0fdd71;stub(0xfe0fdd71,canon_vbuf);stub(0xfe0fde19,canon_vbuf);
    W32(0x7c2c)=0x00a5e260;W32(0x00a5e270)=0x01ac0000;W32(0x00a5e274)=21;W32(0x00a5e278)=10;
    memcpy(mem+0x01ac0000,mem+0xfeb61934u,1680);for(int i=53;i<57;i++)W32(0x01ac0000+8*i+4)=MLEVF;if(fault==17)W32(0x01ac0000+55*8+4)=0xfe0fdd71;if(fault==9)W32(0x01ac0000+33*8+4)=0xfe0ff265;
    W32(0x47c00)=0x02b50058;f=fopen(v[4],"rb");if(!f||fseek(f,0x12f88,SEEK_SET))return 9;if(fread(mem+0x12f88,1,0x400,f)!=0x400||fseek(f,0xed24,SEEK_SET)||fread(mem+0xed24,1,0x60,f)!=0x60)return 9;
    W32(0xed2c)=9;{uint16_t *q=(uint16_t*)(mem+0x7e21414cu);for(int r=0;r<19;r++)for(int i=0;i<12;i++){q[12*r+i]=1600+r;q[12*r+i+0x390]=q[12*r+i+0x474]=1210;q[12*r+i+0x1c8]=650;q[12*r+i+0x2ac]=1500;}q[63]=1385;q[63+0x390]=q[63+0x474]=1444;q[63+0x1c8]=1110;q[63+0x2ac]=1340;}
    W32(0x47c2c)=3;W32(0x47bf0)=1385;W32(0x47bf4)=fault==13?1443:1444;if(fault==14)W32(0x1314c+4)=1;if(fault==15)W32(0x47c00)=0x05500058;W32(0x842c)=0xfede36e4;W32(0x1362c)=11;W32(0x13664)=2214;W32(0x9fe8)=SHW;W32(0x1365c)=2214;W32(0x1367c)=PEPPER;W32(0x13680)=0x406ac300;W32(0x1368c)=0x406ac4a0;
    W32(0x13610)=0x406ac600;W32(0x406ac600)=PEPPER;W32(0x13620)=0x406abfe0;W32(0x12f64)=0x7e12307c;AF0=1668;AF1=3012;W32(0x13608)=1;scan();
    if(fault==7)W32(0x13658)=4249;
    msleep(100);
    if(!key_event(0x1e)||!key_event(KEY_MENU))return 30; /* switched off: Canon gets the button */
    raw_5d4_two_card=1;
    menu_open=1;if(!key_event(0x1e))return 31;menu_open=0;
    servo=1;if(key_event(0x1e)||status!=IDLE||!strstr(notice,"Servo"))return 32;servo=0;
    quality=1;if(key_event(0x1e)||status!=IDLE||!strstr(notice,"quality"))return 33;quality=PICQ_RAW;
    other_raw=1;if(key_event(0x1e)||status!=IDLE||!strstr(notice,"RAW video"))return 34;other_raw=0;
    recorder_busy=1;if(key_event(0x1e)||status!=IDLE||!strstr(notice,"save"))return 36;recorder_busy=0;
    video_mode_resolution=0;if(!key_event(0x1e)||status!=IDLE)return 35;video_mode_resolution=3;
    int e=one(1,3);if(e)return e;
    unsigned was=pinned||ltasks;
    /* the fault is over: the next takes must be whole, or refused when the memory is still in use */
    if(fault==7)W32(0x13658)=4248;
    if(fault==14)W32(0x1314c+4)=group_word(3, 5680);
    if(fault==13)W32(0x47bf4)=1444;
    if(fault==22)chunk[5][0]=0x30000000;
    if(fault==17)W32(0x01ac0000+55*8+4)=MLEVF;
    if(fault==9)W32(0x01ac0000+33*8+4)=0xfe0fdeb9;
    if(fault==18)W32(MLEVF+31)=0xfe0fdd71;
    if(fault==62)magnify=1;
    if(fault==60)moviemode=1;
    if(fault==61)paused=0;
    if(!was){fault=0;for(int n=2;n<4;n++){msleep(1500);if((e=one(n,n==2?0:2)))return e+100;}}
    else if((e=one(2,1)))return e+100;
    return 0;}
