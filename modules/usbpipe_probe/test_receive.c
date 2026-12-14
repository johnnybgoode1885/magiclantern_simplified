#include <stdint.h>
#include <string.h>
#include <assert.h>
static unsigned ticks,trigger;
static unsigned cli(void){return 0;}
static void sei(unsigned flags){assert(!flags);}
static unsigned get_ms_clock(void){return ticks;}
static void msleep(unsigned t);
static int fake(uint32_t h,void *p,unsigned n){assert(h==0x3c644);memset(p,3,n);return 0;}
#define TEST_RECEIVE
#include "receive.h"
static void msleep(unsigned t){ticks+=t;if(trigger){out_ready(0,trigger);trigger=0;}}
int main(void){
 uint8_t p[32]={0};
 ticks=0xffffff00;
 assert(!wait_command(p) && ticks==344);
 trigger=31; assert(wait_command(p)&&p[30]==3&&!p[31]);
 trigger=32; assert(!wait_command(p));
 out_ready(0,31);out_ready(0,31);assert(!wait_command(p));
 assert(!received);
}
