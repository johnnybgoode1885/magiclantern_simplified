#include "align.c"
static u32 bufmem[CHUNK/4],exists,short_io,bytes,clock_ms,opens,removes;
volatile int __recording,__recording_custom,battery_level_bars=4,lv=1;
int get_ms_clock(void){return clock_ms++;}
void *__mem_malloc(unsigned n,unsigned f,const char*p,unsigned q){return n==CHUNK?bufmem:0;}
void __mem_free(void*p){}
void *get_card(int n){return bufmem;}
int get_card_free_bytes(const void*p,uint64_t*b){*b=2ull<<30;return 1;}
int is_file(const char*p){return exists;}
int is_dir(const char*p){return 0;}
void *FIO_CreateFile(const char*p){opens++;exists=1;bytes=0;return bufmem;}
int FIO_WriteFile(void*f,const void*p,unsigned n){if(n>CHUNK)return -1;bytes+=n;return n-short_io;}
void FIO_CloseFile(void*f){}
int FIO_RemoveFile(const char*p){removes++;exists=0;return 0;}
int FIO_GetFileSize(const char*p,u32*v){*v=bytes;return 0;}
int main(void){
 exists=1;if(bench()!=2||opens||removes)return 1;
 exists=0;__recording=1;if(bench()!=1||opens)return 2;
 __recording=0;short_io=1;if(bench()!=8||exists||removes!=1)return 3;
 short_io=0;if(bench()||bytes!=(432u<<20)||removes!=2||exists)return 4;
 for(int i=0;i<BLOCKS;i+=4)if(delta[i]+delta[i+1]+delta[i+2]+delta[i+3])return 5;
 return 0;
}
#ifdef __arm__
void _start(void){int v=main();__asm__ volatile("mov r0,%0; mov r7,#1; svc 0"::"r"(v):"r0","r7","memory");}
#endif
