#ifndef RAWBENCH_COPY_H
#define RAWBENCH_COPY_H
/* Benchmark kernels only. Buffers are word aligned and disjoint, bytes
 * a positive multiple of 16. No cache or DMA programming. */
static __attribute__((noinline)) void rb_copy_c(unsigned *dst, const unsigned *src, unsigned bytes)
{
    for (unsigned i=0;i<bytes/4;i++) dst[i]=src[i];
}

#if defined(__arm__) && !defined(__thumb__)
static __attribute__((noinline)) void rb_copy_arm(unsigned *dst, const unsigned *src, unsigned bytes)
{
    __asm__ volatile(
        "1: ldmia %[s]!, {r2-r5}\n"
        "stmia %[d]!, {r2-r5}\n"
        "subs %[n], %[n], #16\n"
        "bne 1b\n"
        : [s] "+&r"(src), [d] "+&r"(dst), [n] "+&r"(bytes)
        : : "r2","r3","r4","r5","cc","memory");
}
#endif
#endif
