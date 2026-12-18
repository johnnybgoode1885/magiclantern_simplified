/* Single-use paired growth / overwrite benchmark. No persistent handles. */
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
#define NAME "B:/LJFAST02.BIN"
enum { CHUNK=4u<<20, BLOCKS=64, ROWS=2+2*BLOCKS };
static u32 rows[ROWS][3],page;
static int idle(void){
    return !lv && !__recording && !__recording_custom && battery_level_bars>=3;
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
    for(unsigned pass=0;pass<2&&!err;pass++){
        if(pass){
            u32 a=get_ms_clock();
            if(FIO_SeekSkipFile(f,0,0)!=0){err=6;break;}
            rows[1][1]=(u32)get_ms_clock()-a;
        }
        for(unsigned i=0;i<BLOCKS;i++){
            if(!pass && i==32)msleep(2500);
            /* Overwrite four extents in order 0, 3, 1, 2. Last two contiguous. */
            if(pass && (i==16 || i==32)){
                int64_t offset=(i==16?48:16)*CHUNK;
                if(FIO_SeekSkipFile(f,offset,0)!=offset){err=10;break;}
            }
            u32 a=get_ms_clock();
            if(!idle() || a-begin>40000){err=7;break;}
            u32 n=pass*BLOCKS+i;
            buf[0]=n;
            u32 wrote=FIO_WriteFile(f,buf,CHUNK);
            rows[2+n][0]=a-begin;
            rows[2+n][1]=(u32)get_ms_clock()-a;
            rows[2+n][2]=wrote;
            if(wrote!=CHUNK){err=8;break;}
        }
    }
    u32 a=get_ms_clock();
    FIO_CloseFile(f);
    rows[1][2]=(u32)get_ms_clock()-a;
    __mem_free(buf);
    u32 size=0;
    if(FIO_GetFileSize(NAME,&size) || size!=BLOCKS*CHUNK){if(!err)err=9;}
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
