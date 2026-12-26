/* One RAW take over both cards, as long as the button and the cards allow. Included by engine.h.
 * The request hook puts each frame into a raw slot of the photo memory. Two DMA channels cut the centre out into cells, and one writer per
 * card (split.h) saves the cells. A frame without a free slot or cell is lost and counted, the take goes on.
 * Files as Magic Lantern's card spanning names them: A:/RAW4K/Shhmmss.MLV, then .M00, .M01 ... in the order they are opened, on either card. */
#ifndef LW
#define LW 2304
#define LH 1296
#endif
#define T4(s) { s[0], s[1], s[2], s[3] }
#ifndef MOCK_PHASE
#include "fio-ml.h"
#include "raw.h"
#include "lens.h"
#include "fps.h"
#include "../../mlv_rec/mlv.h"
struct memSuite; struct memChunk;
extern struct memSuite *shoot_malloc_suite(size_t);
extern void shoot_free_suite(struct memSuite *);
extern struct memChunk *GetFirstChunkFromSuite(struct memSuite *);
extern struct memChunk *GetNextMemoryChunk(struct memSuite *, struct memChunk *);
extern int GetSizeOfMemoryChunk(struct memChunk *);
extern void *GetMemoryAddressOfMemoryChunk(struct memChunk *);
extern int hpcopy_reserve(int *channel);
extern int hpcopy_release(int channel);
extern int xdmac_copy_chain_sync(int channel, void *list, unsigned count);
#define CPTR(a) ((void *)(uintptr_t)(a))
#endif
static uint32_t now(void){return us();}
#ifndef SPLIT_PART
#define SPLIT_PART (3900ull<<20) /* below 4 GB for FAT32 */
#define CARD_MIN (1ull<<30)
#endif
#include "split.h"
/* 144 dark columns, then 4104 + 2 * WIDE_D. A cut starts on a whole group of 16 columns (28 bytes) and on an even row. */
/* A row of 4480 is 32 bytes aligned. Steps of 128 columns (224 bytes) keep the cut there, which is faster. */
#ifndef LCELLS
#define LCELLS 30 /* 1.2 s of a stopped card */
#endif
#define LSTEP (WLONG*14/8%32?16:128)
enum { LX=(144+(4104+2*WIDE_D-LW)/2)/LSTEP*LSTEP, LY=(46+(2168-LH)/2)/2*2, LPITCH=LW*14/8, LHEAD=4096, LVIDF=64, READY=52000 };
_Static_assert(!(LPITCH%64)&&!(LH%8)&&LX+LW<=144+4104+2*WIDE_D&&LY+LH<=2214,"cut");
static struct memSuite *suite;
static volatile uint32_t lorder,lstop,ltasks,lcfail,lnocell,llate,ldma;
static volatile uint32_t lask;      /* the button wants the end */
static volatile uint32_t lparts;    /* files opened so far, both cards */
static uint32_t lnum[2];            /* number of the open file */
static uint32_t lpress,lguid,llow,lcutmax,lready,ltaken; /* least free cells, slowest cut, start of the take for the clock on the screen, its length */
static char lname[32]="A:/RAW4K/S000000.MLV";
static uint8_t lhead[2][LHEAD] __attribute__((aligned(64)));
#define RAWSTEP ((pitch*rows+64+511)&~511u)
#define RAWTAIL(a) ((a)+pitch*rows-4)
static void left(void){uint32_t q=WIDE_LOCK();ltasks--;WIDE_UNLOCK(q);}
/* Raw slots first, RSLOTS in each memory half, then cells. Each stays inside one chunk, so no heap header is touched. */
static void share(void)
{
    rfree[0]=rfree[1]=0;split.count=split.spares=0;
    for(struct memChunk *k=GetFirstChunkFromSuite(suite);k;k=GetNextMemoryChunk(suite,k)){
        uint32_t a=(uint32_t)(uintptr_t)GetMemoryAddressOfMemoryChunk(k)&0x3fffffff,end=a+(uint32_t)GetSizeOfMemoryChunk(k);
        while(a<end){
            unsigned h=a>>29&1;
            uint32_t stop=h||end<0x20000000?end:0x20000000,x=a;
            uint32_t lo=h?0x20010000:0x10000,hi=h?0x3ff00000:0x1ff00000;
            if(x<lo)x=lo;
            x=(x+511)&~511u;
            uint32_t top=stop<hi?stop:hi;
            for(uint32_t c=x;c<top;c+=256<<10)dcache_clean(c,(top-c<(256u<<10)?top-c:256u<<10)&~63u);
            if(rfree[h]<RSLOTS&&x<top&&top-x>=RAWSTEP){
                W32(RAWTAIL(x|0x40000000))=CMARK;
                rslot[h][rfree[h]++]=x|0x40000000;x+=RAWSTEP;
            }
            for(;x<top&&top-x>=split.bytes&&split.count<SPLIT_MAX;x+=split.bytes){
                split.addr[split.count]=x|0x40000000;
                split.spare[split.spares++]=split.count++;
            }
            a=stop;
        }
    }
    WIDE_SYNC();
}
/* The writer has left the frame: its last word is new and the channel is not inside it. */
static int raw_done(uint32_t a)
{
    for(unsigned i=0;i<50;i++){
        uint32_t p=READ(0xd0026408),b=a&0x3fffffff;
        if(PIXEL(RAWTAIL(a))!=CMARK&&!(READ(0xd0026400)&&p>=b&&p<b+pitch*rows))return 1;
        msleep(2);
    }
    return 0;
}
static int cut(int channel,uint32_t to,uint32_t from)
{
    struct { uint32_t dst,src,size; } list[8];
    from+=LY*pitch+LX/8*14;
    for(unsigned y=0;y<LH;y+=8){
        for(unsigned i=0;i<8;i++){list[i].dst=to+(y+i)*LPITCH;list[i].src=from+(y+i)*pitch;list[i].size=LPITCH;}
        if(xdmac_copy_chain_sync(channel,list,8))return 0;
    }
    return 1;
}
static void crop_task(void *arg)
{
    int channel=-1;
    if(hpcopy_reserve(&channel)){uint32_t q=WIDE_LOCK();lcfail++;WIDE_UNLOCK(q);left();return;}
    while(1){
        uint32_t q=WIDE_LOCK(),stop=lstop;
        int k=ltake<lput?(int)ltake++:-1;
        WIDE_UNLOCK(q);
        if(k<0){if(stop)break;msleep(2);continue;}
        uint32_t a=rlog[k%LMAX][0],asked=rlog[k%LMAX][1],why=0;
        int i=-1;
        if(!a)why=1; /* no slot */
        else{
            while(us()-asked<READY)msleep(2);
            if(!raw_done(a))why=2;
            else if((i=split_get())<0)why=3;
            else{
                uint32_t t=us();
                if(!cut(channel,split.addr[i]+LVIDF,a))why=4;
                t=us()-t;
                if(t>lcutmax)lcutmax=t;
            }
            if(!why){
                mlv_vidf_hdr_t h={.blockType=T4("VIDF"),.blockSize=split.bytes,.timestamp=1000+asked-lfirst,.frameNumber=k,.frameSpace=LVIDF-sizeof(mlv_vidf_hdr_t)};
                memcpy(CPTR(split.addr[i]),&h,sizeof(h));
            }
            /* A frame that never finished may still be written: its slot stays out of use. */
            if(why!=2){W32(RAWTAIL(a))=CMARK;WIDE_SYNC();q=WIDE_LOCK();unsigned h=a>>29&1;rslot[h][rfree[h]++]=a;WIDE_UNLOCK(q);}
        }
        while(lorder!=(uint32_t)k)msleep(1); /* frames are queued in order */
        if(!why)split_put(i,k);
        else{
            q=WIDE_LOCK();
            if(why==2)llate++;
            if(why==3)lnocell++;
            if(why==4){ldma++;split.spare[split.spares++]=i;}
            WIDE_UNLOCK(q);
        }
        lorder=k+1;
    }
    hpcopy_release(channel);
    left();
}
static void lane_task(void *arg){split_writer(arg);left();}
static int start_task(const char *name,void (*f)(void *),unsigned n)
{
    uint32_t q=WIDE_LOCK();ltasks++;WIDE_UNLOCK(q);
    if(task_create_optional(name,0x1c,0x2000,f,(void *)(uintptr_t)n))return 1;
    left();
    return 0;
}
static void live_header(int c,uint32_t num,uint32_t frames)
{
    /* values of ML's RAW video for this camera */
    static const int32_t matrix[18]={6446,10000,-366,10000,-864,10000,-4436,10000,12204,10000,2513,10000,-952,10000,2496,10000,6348,10000};
    uint8_t *p=lhead[c];
    memset(p,0,LHEAD);
    mlv_file_hdr_t file={.fileMagic=T4("MLVI"),.blockSize=sizeof(file),.versionString="v2.0",.fileGuid=lguid,.fileNum=num,.fileCount=0,
        .fileFlags=1,.videoClass=1,.videoFrameCount=frames,.sourceFpsNom=25,.sourceFpsDenom=1};
    memcpy(p,&file,sizeof(file));p+=sizeof(file);
    int32_t raw[40]={1,0,LH,LW,LPITCH,LPITCH*LH,14,2048,16383,0,0,LW,LH,0,0,LH,LW,0,1,0x02010100,21};
    memcpy(raw+21,matrix,sizeof(matrix));
    raw[39]=1100;
    struct{mlv_hdr_t h;uint16_t w,hh;}__attribute__((packed)) rawi={{T4("RAWI"),180,1},LW,LH};
    memcpy(p,&rawi,20);memcpy(p+20,raw,160);p+=180;
    mlv_idnt_hdr_t idnt={.blockType=T4("IDNT"),.blockSize=sizeof(idnt),.timestamp=3,.cameraModel=camera_model_id};
    memcpy(idnt.cameraName,camera_model,32);memcpy(idnt.cameraSerial,camera_serial,32);
    memcpy(p,&idnt,sizeof(idnt));p+=sizeof(idnt);
    mlv_expo_hdr_t expo={.blockType=T4("EXPO"),.blockSize=sizeof(expo),.timestamp=4,.isoMode=!lens_info.iso,
        .isoValue=lens_info.iso?lens_info.iso:lens_info.iso_auto,.isoAnalog=lens_info.iso_analog_raw,.digitalGain=lens_info.iso_digital_ev};
    int x1000=get_current_shutter_reciprocal_x1000();
    if(x1000>0)expo.shutterValue=1000000000u/x1000;
    memcpy(p,&expo,sizeof(expo));p+=sizeof(expo);
    mlv_wbal_hdr_t wbal={.blockType=T4("WBAL"),.blockSize=sizeof(wbal),.timestamp=5,.wb_mode=lens_info.wb_mode,.kelvin=lens_info.kelvin,
        .wbgain_r=lens_info.WBGain_R,.wbgain_g=lens_info.WBGain_G,.wbgain_b=lens_info.WBGain_B,.wbs_gm=lens_info.wbs_gm,.wbs_ba=lens_info.wbs_ba};
    memcpy(p,&wbal,sizeof(wbal));p+=sizeof(wbal);
    mlv_hdr_t pad={T4("NULL"),LHEAD-(p-lhead[c]),6};
    memcpy(p,&pad,sizeof(pad));
}
/* Part 0 is the .MLV, part n the .M(n-1). */
static void part_name(char *n,int c,uint32_t num)
{
    strcpy(n,lname);
    n[0]='A'+c;
    if(num){n[18]='0'+(num-1)/10;n[19]='0'+(num-1)%10;}
}
static FILE *part_open(int c,uint32_t num)
{
    char n[32];
    part_name(n,c,num);
    uint32_t size;
    if (!FIO_GetFileSize(n,&size)) return 0;
    live_header(c,num,0);
    FILE *f=FIO_CreateFile(n);
    if(f&&FIO_WriteFile(f,lhead[c],LHEAD)!=LHEAD){FIO_CloseFile(f);f=0;}
    split.lane[c].part=0;split.lane[c].inpart=LHEAD;split.lane[c].bytes+=LHEAD;lnum[c]=num;
    return f;
}
/* The number of frames goes into the header, so a frame that was only half written is not read. */
static void part_close(int c)
{
    struct split_lane *l=&split.lane[c];
    if(!l->file)return;
    live_header(c,lnum[c],l->part);
    FIO_SeekSkipFile(l->file,0,SEEK_SET);
    if(FIO_WriteFile(l->file,lhead[c],LHEAD)!=LHEAD&&!l->failed)l->failed=5;
    FIO_CloseFile(l->file);
    l->file=0;
}
static int part_next(int c)
{
    uint32_t q=WIDE_LOCK(),num=lparts;
    if(num<99)lparts++;
    WIDE_UNLOCK(q);
    if(num>=99)return 0;
    part_close(c);
    if((split.lane[c].file=part_open(c,num)))return 1;
    /* readers stop at the first missing number */
    q=WIDE_LOCK();if(lparts==num+1)lparts=num;WIDE_UNLOCK(q);
    return 0;
}
/* Canon's free space does not follow ML's writes, so what this module wrote since the last change comes off. */
static uint64_t lsaid[2],lused[2];
static uint64_t card_room(int c)
{
    uint64_t said=0;
    if(!is_dir(c?"B:/":"A:/")||!get_card_free_bytes(get_card(c?CARD_B:CARD_A),&said))return 0;
    if(said!=lsaid[c]){lsaid[c]=said;lused[c]=0;}
    said=said>lused[c]?said-lused[c]:0;
    return said>(256u<<20)?said-(256u<<20):0; /* the SD card also holds Magic Lantern */
}
/* A name neither card has. Before the camera is changed. */
static unsigned cards_ready(void)
{
    struct tm now;
    char n[32];
    for(int c=0;c<2;c++)if(card_room(c)<CARD_MIN)return 62+c;
    for(int c=0;c<2;c++){const char *d=c?"B:/RAW4K":"A:/RAW4K";if(!is_dir(d))FIO_CreateDirectory(d);if(!is_dir(d))return 62+c;}
    LoadCalendarFromRTC(&now);
    for(unsigned i=0;i<60;i++){
        unsigned v[3]={now.tm_hour,now.tm_min,(now.tm_sec+i)%60};
        uint32_t size;
        int used=0;
        for(int k=0;k<3;k++){lname[10+2*k]='0'+v[k]/10%10;lname[11+2*k]='0'+v[k]%10;}
        for(int c=0;c<2;c++)for(uint32_t m=0;m<2;m++){part_name(n,c,m);used|=!FIO_GetFileSize(n,&size);}
        if(!used)return 0;
    }
    return 64;
}
static int canons(uint32_t p){return p>=BASE&&p<=BASE+7434*2213;}
static unsigned disturbed(void){return !lv||lv_paused||!is_movie_mode()||RECORDING_STATE||lv_dispsize!=1;}
static unsigned live(void)
{
    lguid=us();
    memset(&split,0,sizeof(split));
    split.bytes=(LPITCH*LH+LVIDF+511)&~511u;
    lput=ltake=lorder=lnoslot=lstop=lcfail=lnocell=llate=ldma=lcutmax=0;
    if(!(suite=shoot_malloc_suite(0)))return 52;
    share();
    llow=split.count;
    if(rfree[0]<2||rfree[1]<2||split.count<LCELLS)return 52;
    for(int c=0;c<2;c++)split.lane[c].room=card_room(c);
    for(int c=0;c<2;c++)if(!(split.lane[c].file=part_open(c,c))){
        char n[32];
        part_name(n,c,c);FIO_RemoveFile(n);
        if(c){part_close(0);part_name(n,0,0);FIO_RemoveFile(n);}
        return 62+c;
    }
    lparts=2;
    for(int c=0;c<2;c++){
        split.lane[c].alive=1;
        if(!start_task(c?"live_sd":"live_cf",lane_task,c)){split.lane[c].alive=0;split.lane[c].failed=4;}
    }
    unsigned crops=0,end=0;
    for(unsigned i=0;i<2;i++)crops+=start_task("live_cut",crop_task,i);
    if(crops&&split.lane[0].alive&&split.lane[1].alive){
        uint32_t t=lready=us(),seen=0,moved=t,drawn=t-1000000;
        live_on=1;WIDE_SYNC();
        status=RUNS;
        /* Ends with the button, a full or failed card, no copies, or when Canon stops sending frames. */
        while(!end){
            msleep(10);watch();
            if(split.spares<llow)llow=split.spares;
            if(lput!=seen){seen=lput;moved=us();}
            if(us()-drawn>500000){drawn=us();DRAW_TAKE((us()-t)/1000000);}
            end=lask?1:split.lane[0].failed||split.lane[1].failed?2:lcfail>=crops||!live_on?3:disturbed()||us()-moved>500000?4:0;
        }
        ltaken=us()-t;
    }
    live_on=0;WIDE_SYNC();
    status=SAVES;
    /* The readout must stay in this module's buffer for 200 ms before the photo memory may go. If Live View was taken away, it must stand still. */
    uint32_t quiet=us(),low=grant&0x3fffffff,in=0;
    for(uint32_t w=us();us()-w<1500000;){
        uint32_t p=READ(0xd0026408);
        watch();
        if(away?READ(0xd0026400)&&p!=low&&p-low>SPAN&&!canons(p):p<low||p>low+pitch*rows||READ(SH+0x26408)!=low)quiet=us();
        if(us()-quiet>200000){in=1;break;}
        msleep(5);
    }
    lstop=1;
    if(lcfail>=crops)lorder=lput; /* nobody cuts */
    for(uint32_t w=us();lorder!=lput&&us()-w<10000000;){msleep(10);watch();}
    split.closing=1;
    for(uint32_t w=us();ltasks&&us()-w<30000000;){msleep(10);watch();}
    /* A card or a copy still owns the memory: it stays taken, but the sensor goes back to Canon. */
    if(!ltasks){
        msleep(200); /* let the task tails leave module code */
        for(int c=0;c<2;c++){part_close(c);lused[c]+=split.lane[c].bytes;}
    }
    else for(int c=0;c<2;c++)if(!split.lane[c].alive)part_close(c); /* the card that works keeps a complete file */
    if(!in){pinned=1;return 50;} /* the readout may still write there */
    if(ltasks)return 61;
    if(!split.lane[0].frames&&!split.lane[1].frames){ /* stopped before the first frame: leave no empty files */
        for(int c=0;c<2;c++){char n[32];part_name(n,c,c);FIO_RemoveFile(n);}
        return 65;
    }
    if(split.queued||split.lane[0].failed==1||split.lane[1].failed==1)return 66;
    if(end==2)return 67;
    return end==4?68:0;
}
