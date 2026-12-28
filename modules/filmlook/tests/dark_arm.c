/* Input: cr2_photo and the packed reference frame from tests/darkroom.c.
 * Output: the same Portra print on the ARMv7-R DSP path. */
#include <stdint.h>
#include <string.h>
#define HD_SKIP_DECODE_ASM
#include "dark_print.h"
static struct dark_frame d;
static uint16_t packed[DARK_BYTES/2];
static uint8_t work[32<<20] __attribute__((aligned(8))), jpeg[HJ_BUFFER];

static int transfer(int fd,void *ptr,unsigned n)
{
    while (n) {
        register int a asm("r0")=fd;
        register void *b asm("r1")=ptr;
        register unsigned c asm("r2")=n;
        register int op asm("r7")=fd?4:3;
        asm volatile("svc 0":"+r"(a):"r"(b),"r"(c),"r"(op):"memory");
        if (a<=0) return 0;
        n-=a;
        ptr=(uint8_t *)ptr+a;
    }
    return 1;
}
static int append(void *ctx,const void *data,unsigned n) {return transfer(1,(void *)data,n);}
static int stop(void) {return 0;}
void _start(void)
{
    d.packed=packed;
    d.jpeg.write=append; d.jpeg.out=jpeg; d.stop=stop;
    unsigned char grid[729][3]; print_setup(&d,0,grid);
    strcpy(d.jpeg.description,stocks[0].name);
    int ok=dark_work_bytes()<=sizeof(work) &&
        transfer(0,&d.meta,sizeof(d.meta)) && transfer(0,packed,sizeof(packed)) && dark_render(&d,work);
    register int status asm("r0")=!ok;
    register int op asm("r7")=1;
    asm volatile("svc 0"::"r"(status),"r"(op):"memory");
}
