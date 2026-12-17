#include "copy.h"
static unsigned a[16388], b[16388];
static int check(void)
{
    for (unsigned offset=0;offset<4;offset++)
        for (unsigned bytes=16;bytes<=65536;bytes*=2)
        {
            for (unsigned i=0;i<16388;i++) { a[i]=i*32771+bytes; b[i]=0; }
            rb_copy_c(b+offset,a+offset,bytes);
            for (unsigned i=0;i<16388;i++)
                if (b[i]!=(i>=offset && i<offset+bytes/4 ? a[i] : 0)) return 1;
            for (unsigned i=0;i<16388;i++) b[i]=0;
            rb_copy_arm(b+offset,a+offset,bytes);
            for (unsigned i=0;i<16388;i++)
                if (b[i]!=(i>=offset && i<offset+bytes/4 ? a[i] : 0)) return 2;
        }
    return 0;
}
void _start(void)
{
    int status=check();
    __asm__ volatile("mov r0,%0\n mov r7,#1\n svc #0"::"r"(status):"r0","r7","memory");
    __builtin_unreachable();
}
