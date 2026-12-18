#define MENU_TEST
typedef unsigned uint32_t;
typedef unsigned long uintptr_t;
enum {BYTES=6156*2166};
static unsigned n,mask,limit;
static int ready(int i){return i==1;}
static void *fio_malloc(unsigned size){
 if(n>=limit || size!=BYTES+128)return 0;
 unsigned high=(mask>>n)&1;
 n++;
 return (void *)(uintptr_t)(0x10000*n+(high<<29));
}
static void fio_free(void *p){if(n)n--;}
#include "body.c"
static int test(void){
 unsigned o[4];
 mask=511;limit=9;rawprobe_run(o);if(n||o[1]!=9||o[2]!=511)return 1;
 mask=42;rawprobe_run(o);if(n||o[3]!=6||o[0]!=3||o[1]!=3)return 2;
 limit=4;rawprobe_run(o);if(n||o[3]!=4)return 3;
 return 0;
}
#ifdef __arm__
void _start(void){int rc=test();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#else
int main(void){return test();}
#endif
