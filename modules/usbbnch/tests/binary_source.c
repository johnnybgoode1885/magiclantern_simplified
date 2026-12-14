/* Offline source for the unwrapped USB test stream. Never opens a device. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static void le32(uint32_t x)
{
    for (int i=0;i<4;i++) putchar((x >> (i*8)) & 255);
}

int main(void)
{
    for (unsigned seq=0;seq<16;seq++) {
        unsigned size=65536u << (seq%5);
        fwrite("5DB1",1,4,stdout);
        le32(seq);
        le32(size);
        le32(0); /* synthetic data */
        for (unsigned i=0;i<size/4;i++) le32(seq ^ (i*0x9e3779b1u));
    }
    fwrite("5DB1",1,4,stdout);
    le32(16); le32(0); le32(1); /* end */
    return fflush(stdout) || ferror(stdout);
}
