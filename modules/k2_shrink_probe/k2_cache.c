/* Stock MOV4K60P state table only. No references to unloadable code. */
#ifndef REPLAY
#include "dryos.h"
extern int gui_menu_shown(void);
#include "propvalues.h"
#endif
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define TABLE 0xfeb60734u
#define ROOT 0x7bc8u
#define MODE 0x50bcu
#define TAG 0x53480000u
const uint32_t rawprobe_abi = 1;
/* RAW_PROGRESS has four words. First reply gives outcome, subsequent
   requests drain numbered triples from the same frozen snapshot. */
#define PAGE_TAG 0x53490000u
static unsigned used, page_index;
enum {
    ROOT_LITERAL, TABLE_LITERAL, BASE_LITERAL, HEAD, HANDLER,
    REC, RES, FPS, MOVIE, LIVE, PAUSED, DS_MODE,
    STAGE, OBJECT, ROOT_AGAIN, OBJECT_AGAIN,
    TYPE, NAME, PARENT, DISPATCH, MATRIX, EVENTS, STATES, STATE,
    COPY_INDEX, COPY_VALUE, EXPECTED, IDLE, TAKE=IDLE+24, WORDS=TAKE+24
};
static unsigned words[WORDS];

static int valid(unsigned p)
{
    return !(p&3) && p>=0x10000 && p<0x03ffff00;
}
static int owner(unsigned stage,unsigned obj)
{
    return W(ROOT)==stage && W(stage+8)==obj &&
        W(obj)==0xfef22602 && W(obj+4)==0xfef24805 &&
        !W(obj+8) && W(obj+12)==0x20b7 &&
        W(obj+20)==5 && W(obj+24)==5;
}
/* Read each checked value once. Stop following invalid or changed links.
   The second pass must still refer to the original stage and object. */
static unsigned check(unsigned stage, unsigned obj, unsigned base)
{
    words[ROOT_LITERAL]=W(0xfe0f5ab4);
    words[TABLE_LITERAL]=W(0xfe0f5ad4);
    words[BASE_LITERAL]=W(0xfe30a864);
    words[HEAD]=W(TABLE);
    words[HANDLER]=W(TABLE+4);
    words[REC]=RECORDING_STATE;
    words[RES]=video_mode_resolution;
    words[FPS]=video_mode_fps;
    words[MOVIE]=is_movie_mode();
    words[LIVE]=lv;
    words[PAUSED]=lv_paused;
    words[DS_MODE]=W(MODE);
    unsigned st=words[STAGE]=W(ROOT);
    unsigned ob=0;
    for (unsigned i=OBJECT;i<WORDS;i++) words[i]=~0u;
    if (valid(st) && (!stage || stage==st)) {
        ob=words[OBJECT]=W(st+8);
        if (valid(ob) && (!obj || obj==ob)) {
            words[ROOT_AGAIN]=W(ROOT);
            if (words[ROOT_AGAIN]==st && (words[OBJECT_AGAIN]=W(st+8))==ob)
                for (unsigned i=0;i<8;i++) words[TYPE+i]=W(ob+4*i);
        }
    }
#define REQUIRE(field,condition) if (!(condition)) return base+field
    REQUIRE(ROOT_LITERAL,words[ROOT_LITERAL]==ROOT);
    REQUIRE(TABLE_LITERAL,words[TABLE_LITERAL]==TABLE);
    REQUIRE(BASE_LITERAL,words[BASE_LITERAL]==0x50b4);
    REQUIRE(HEAD,words[HEAD]==1);
    REQUIRE(HANDLER,words[HANDLER]==0xfe0f47ad);
    REQUIRE(REC,!words[REC]);
    REQUIRE(RES,!words[RES]);
    REQUIRE(FPS,words[FPS]==25);
    REQUIRE(MOVIE,words[MOVIE]);
    REQUIRE(LIVE,words[LIVE]);
    REQUIRE(PAUSED,!words[PAUSED]);
    if (gui_menu_shown() || W(0x6fc0)==3) return 75;
    REQUIRE(DS_MODE,words[DS_MODE]==11);
    REQUIRE(STAGE,valid(st) && (!stage || st==stage));
    REQUIRE(OBJECT,valid(ob) && (!obj || ob==obj));
    REQUIRE(ROOT_AGAIN,words[ROOT_AGAIN]==st);
    REQUIRE(OBJECT_AGAIN,words[OBJECT_AGAIN]==ob);
    REQUIRE(TYPE,words[TYPE]==0xfef22602);
    REQUIRE(NAME,words[NAME]==0xfef24805);
    REQUIRE(PARENT,!words[PARENT]);
    REQUIRE(DISPATCH,words[DISPATCH]==0x20b7);
    REQUIRE(MATRIX,words[MATRIX]==TABLE);
    REQUIRE(EVENTS,words[EVENTS]==5);
    REQUIRE(STATES,words[STATES]==5);
    REQUIRE(STATE,!words[STATE]);
#undef REQUIRE
    return 0;
}
static int swap(unsigned obj,unsigned before,unsigned after, unsigned *observed)
{
    volatile unsigned *slot=(void *)(uintptr_t)(obj+16);
    int ok=__atomic_compare_exchange_n(slot,&before,after,0,
                                       __ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST);
    if (!ok && observed) *observed=before;
    return ok;
}
/* Fixed uncached Omar RAM, never follow camera-supplied pointers.
   One bounded sample per phase. Two flag reads can detect some races. */
static void sample(unsigned index,unsigned elapsed)
{
    unsigned *p=words+index;
    if(p[0]!=~0u) return;
    p[0]=elapsed;
    for(unsigned i=0;i<6;i++) p[1+i]=W(0x41ac33fc+4*i);
    p[7]=W(0x41ad6648);
    p[8]=W(0x41ad664c);
    p[9]=W(0x41ad6628);
    p[10]=W(0x41ad6b14);
    /* Opt-in diagnostic only, two fixed banks in active 4K. */
    for(unsigned i=0;i<2;i++){
        unsigned sm=0xd2123a00+256*i, sk=0xd2120400+256*i;
        unsigned *bank=p+12+i*6;
        bank[0]=W(sm+12);
        bank[1]=W(sm+40);
        bank[2]=W(sm+48);
        bank[3]=W(sk);
        bank[4]=W(sk+4);
        bank[5]=W(sk+12);
    }
    p[11]=W(0x41ac33fc);
}
void rawprobe_run(uint32_t out[4])
{
    out[1]=out[2]=out[3]=0;
    if (used) {
        if (page_index>=WORDS/3) { out[0]=TAG|7; return; }
        out[0]=PAGE_TAG|page_index;
        for (unsigned i=0;i<3;i++) out[i+1]=words[3*page_index+i];
        page_index++;
        return;
    }
    used=1;
    unsigned failure=check(0,0,10);
    if (failure) { out[0]=TAG|failure; return; }
    unsigned stage=words[STAGE], obj=words[OBJECT];
    /* Keep data until restart for a dispatcher preempted after loading +16.
       Mirror one extra row because the DryOS upper bound is inclusive. */
    volatile uint32_t *copy=malloc(240);
    if (!copy) { out[0]=TAG|8; return; }
    for (unsigned i=0;i<60;i++) copy[i]=W(TABLE+4*i);
    for (unsigned i=0;i<60;i++) {
        unsigned actual=copy[i], expected=W(TABLE+4*i);
        if (actual!=expected) {
            words[COPY_INDEX]=i;
            words[COPY_VALUE]=actual;
            words[EXPECTED]=expected;
            out[0]=TAG|9;
            return;
        }
    }
    unsigned address=(uintptr_t)copy;
    failure=check(stage,obj,50);
    if (failure) { out[0]=TAG|failure; return; }
    if (!swap(obj,TABLE,address,&words[MATRIX])) { out[0]=TAG|74; return; }
    out[1]=obj+16;
    unsigned start=get_ms_clock(), rec=0, duration=0, status=2, flags=0;
    unsigned settled=0;
    for (unsigned i=0;i<12000;i++) {
        unsigned elapsed=(unsigned)get_ms_clock()-start;
        if (elapsed>=120000) break;
        if (!owner(stage,obj) || W(obj+16)!=address) { status=3; break; }
        unsigned state=W(obj+28), recording=RECORDING_STATE;
        if (state>=5) { status=3; break; }
        flags |= 1u<<state;
        int stock=lv && !lv_paused && is_movie_mode() && video_mode_resolution==3 &&
            video_mode_fps==25 && W(MODE)==7 && W(MODE+8)==27 &&
            W(MODE+12)==28 && (W(MODE+36)&16) && state;
        if (stock) flags|=32;
        if (stock && !recording && !rec) {
            if (!settled) settled=elapsed+1;
            if (elapsed+1-settled>=500) sample(IDLE,elapsed);
        } else settled=0;
        if (stock && recording==2 && rec && elapsed+1-rec>=500) sample(TAKE,elapsed);
        if (recording==2) {
            if (!stock) {status=4; break;}
            if (!rec) rec=elapsed+1;
            duration=elapsed+1-rec;
            flags|=64;
        } else if (!recording && rec) {
            status=stock && duration>=4500 ? 0 : 5;
            break;
        } else if (recording && !(flags&32)) { status=4; break; }
        msleep(10);
    }
    /* Never replace a foreign pointer or touch a detached object. */
    if (!owner(stage,obj) || !swap(obj,address,TABLE,0) || W(obj+16)!=TABLE)
        status=6;
    else flags|=128;
    out[0]=TAG|status;
    out[2]=flags;
    out[3]=duration;
}
