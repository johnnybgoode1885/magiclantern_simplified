#define MENU_TEST
typedef unsigned uint32_t;
static int ready,reads;
static unsigned base;
static int idle(void){return ready;}
static unsigned word(unsigned a){
    reads++;
    if(a==0x4a54)return base;
    if(a==0x2e54c4)return 123;
    if(a==0x2e54c8)return 0x10042;
    if(a==0x2e54cc)return 2;
    if(a==0xa334)return 8;
    return ~0u;
}
#include "body.c"
static int test(void){
    unsigned o[4];
    rawprobe_run(o);if(reads||o[0])return 1;
    ready=1;
    base=0xffffffff;rawprobe_run(o);if(reads!=1||o[1])return 2;
    base=0x2e53c9;rawprobe_run(o);if(reads!=2||o[2])return 3;
    base=0x2e53c8;rawprobe_run(o);
    return !(reads==7&&o[0]==123&&o[1]==0x42000b&&o[2]==2&&o[3]==8);
}
#ifdef __arm__
void _start(void){int rc=test();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#else
int main(void){return test();}
#endif
