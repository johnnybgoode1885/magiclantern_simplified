static inline void dma_write(unsigned a,unsigned v){
    *U(a)=v; *U(MIRROR(a))=v;
#ifdef __thumb__
    __asm__ volatile("dsb sy" ::: "memory");
#else
    __asm__ volatile(".word 0xf57ff04f" ::: "memory"); /* ARM DSB SY */
#endif
}
static void observe(unsigned n){
    words[n][0]=READ(W0_DMA);words[n][1]=READ(W0_DMA+8);words[n][2]=READ(W0_DMA+0x30);
}
static int empty_test(unsigned D){
    observe(40);
    if(words[40][0]||words[40][1]!=(D&0x3fffffff)||words[40][2]||
       READ(W0_DMA+0x24)||READ(W0_DMA+0x28)||READ(MIRROR(W0_DMA+0x24))||
       READ(MIRROR(W0_DMA+0x28))||READ(MIRROR(W0_DMA+4))!=1||
       READ(MIRROR(OUT0))!=5||READ(R0_DMA)||READ(CORE0)&1)return 0;
    unsigned old=READ(MIRROR(W0_DMA));
    dma_write(W0_DMA,1);
    observe(41);
    dma_write(W0_DMA+4,7);
    unsigned t=get_us_clock();
    while(!READ(W0_DMA+0x30)&&(unsigned)get_us_clock()-t<10000){}
    observe(42);
    words[43][0]=get_us_clock()-t;
    if(words[42][2])dma_write(W0_DMA,4);
    observe(44);
    dma_write(W0_DMA,0);
    observe(45);
    if(words[45][0]||words[45][2])return -1;
    *U(MIRROR(W0_DMA))=old;
    words[43][1]=READ(D);words[43][2]=READ(D+OUTMAX-4);
    return words[42][2]&&words[42][1]==words[40][1]&&words[43][1]==0xabcdef23&&words[43][2]==0xdeadbeef;
}
