/* Interleaved SD length test, one fresh sequential file. No persistent handles. */
#include <stdint.h>
typedef uint32_t u32;
extern void msleep(int);
extern int get_ms_clock(void);
extern void *__mem_malloc(unsigned,unsigned,const char*,unsigned);
extern void __mem_free(void*);
extern void *get_card(int);
extern int get_card_free_bytes(const void*,uint64_t*);
extern int is_file(const char*),is_dir(const char*);
extern int FIO_GetFileSize(const char*,u32*);
extern void *FIO_CreateFile(const char*);
extern int FIO_WriteFile(void*,const void*,unsigned);
extern int64_t FIO_SeekSkipFile(void*,int64_t,int);
extern void FIO_CloseFile(void*);
extern int FIO_RemoveFile(const char*);
extern volatile int __recording,__recording_custom,battery_level_bars,lv;
const u32 rawprobe_abi=1;
#define NAME "B:/LJALN001.BIN"
enum { CHUNK=2336u<<10, BLOCKS=192, ROWS=2+BLOCKS };
static u32 rows[ROWS][3],page;
/* Every permutation of two exact and two opposite deviations, four rounds. */
static const signed char delta[BLOCKS]={
    0,-1,0,1,1,0,-1,0,0,1,-1,0,0,1,0,-1,-1,1,0,0,1,0,0,-1,0,0,-1,1,0,-1,1,0,0,0,1,-1,-1,0,0,1,-1,0,1,0,1,-1,0,0,
    -1,0,1,0,-1,1,0,0,-1,0,0,1,0,-1,1,0,0,1,-1,0,0,0,1,-1,0,1,0,-1,1,0,0,-1,1,-1,0,0,1,0,-1,0,0,0,-1,1,0,-1,0,1,
    1,-1,0,0,0,0,-1,1,-1,0,0,1,1,0,-1,0,0,1,-1,0,0,-1,0,1,0,-1,1,0,1,0,0,-1,-1,1,0,0,0,1,0,-1,0,0,1,-1,-1,0,1,0,
    1,-1,0,0,0,0,1,-1,1,0,0,-1,-1,0,1,0,0,1,0,-1,1,0,-1,0,0,0,-1,1,-1,0,0,1,0,-1,0,1,0,1,-1,0,0,-1,1,0,-1,1,0,0,
};
static int idle(void){
    return lv && !__recording && !__recording_custom && battery_level_bars>=3;
}
static unsigned bench(void){
    uint64_t bytes=0;
    if(!idle() || !get_card_free_bytes(get_card(1),&bytes) || bytes<(1ull<<30))return 1;
    if(is_file(NAME)||is_dir(NAME))return 2;
    u32 *buf=__mem_malloc(CHUNK,3,"sdfast",0);
    if(!buf)return 3;
    for(unsigned i=0;i<CHUNK/4;i++)buf[i]=i*2654435761u;
    if(!idle() || is_file(NAME)||is_dir(NAME)){__mem_free(buf);return 4;}
    u32 begin=get_ms_clock();
    void *f=FIO_CreateFile(NAME);
    rows[1][0]=(u32)get_ms_clock()-begin;
    if(!f){__mem_free(buf);return 5;}
    unsigned err=0;
    for(unsigned n=0;n<BLOCKS;n++){
        u32 amount=(2304+32*delta[n])*1024;
        if(!idle() || (u32)get_ms_clock()-begin>40000){err=7;break;}
        buf[0]=n;
        u32 a=get_ms_clock();
        u32 wrote=FIO_WriteFile(f,buf,amount);
        rows[2+n][0]=a-begin;
        rows[2+n][1]=(u32)get_ms_clock()-a;
        rows[2+n][2]=wrote;
        if(wrote!=amount){err=8;break;}
    }
    u32 a=get_ms_clock();
    FIO_CloseFile(f);
    rows[1][2]=(u32)get_ms_clock()-a;
    __mem_free(buf);
    u32 size=0;
    if(FIO_GetFileSize(NAME,&size) || size!=BLOCKS*(2304u<<10)){if(!err)err=9;}
    rows[0][1]=size;
    rows[0][2]=FIO_RemoveFile(NAME)!=0 || is_file(NAME);
    return err;
}
void rawprobe_run(u32 out[4]){
    if(!page)rows[0][0]=bench();
    out[0]=0x53444600u|page;
    for(int i=0;i<3;i++)out[i+1]=page<ROWS?rows[page][i]:UINT32_MAX;
    if(page<ROWS)page++;
}
