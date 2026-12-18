#define MENU_TEST
typedef unsigned uint32_t;
typedef int FILE;
#define O_RDWR 2
#define O_RDONLY 0
#define O_SYNC 8
#define SEEK_SET 0
static int allow,opens,fail,write_count;
static char data[200];
static int idle(void){return allow;}
static int format(void){return 0;}
static unsigned rate(unsigned n){return n;}
static int FIO_GetFileSize(char *s,unsigned *n);
static FILE *FIO_OpenFile(char *s,int f){return &opens;}
static int FIO_CloseFile(FILE *f){return 0;}
static int FIO_ReadFile(FILE *f,char *b,unsigned n){for(int i=0;i<n;i++)b[i]=data[i];return n;}
static int FIO_SeekSkipFile(FILE*f,int n,int m){return fail?-1:n;}
static int FIO_WriteFile(FILE*f,char *s,int n);
static int memcmp(const char*a,const char*b,unsigned n){while(n--)if(*a++!=*b++)return 1;return 0;}
#include "body.c"
static int FIO_GetFileSize(char*s,unsigned*n){*n=sizeof(expected)-1;return 0;}
static int FIO_WriteFile(FILE*f,char *s,int n){write_count++;data[OFFSET]=*s;return n;}
static int test(void){
 unsigned o[4];
 for(unsigned i=0;i<sizeof(expected);i++)data[i]=expected[i];
 data[OFFSET]='0'+FROM;
 rawprobe_run(o);if(write_count)return 1;
 allow=1;consumed=0;data[4]++;rawprobe_run(o);if(write_count)return 2;
 data[4]--;consumed=0;fail=1;rawprobe_run(o);if(write_count||o[3])return 3;
 consumed=fail=0;rawprobe_run(o);if(write_count!=1||o[0]!=3||!matches(TO))return 4;
 rawprobe_run(o);if(write_count!=1)return 5;
 return 0;
}
#ifdef __arm__
void _start(void){int rc=test();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#else
int main(void){return test();}
#endif
