/* One producer on Canon's SS OUT ready interrupt, one task consumer.
 * Only the registered callback changes. Context remains Canon's.
 * No outstanding read or pointer to DMA memory when the window closes. */
static volatile unsigned received;
static uint8_t packet[1024] __attribute__((aligned(64)));
static void out_ready(uint32_t owner, unsigned n)
{
    (void)owner;
#ifdef TEST_RECEIVE
    int (*quick)(uint32_t,void*,unsigned)=fake;
#else
    typedef int (*quick_fn)(uint32_t,void*,unsigned);
    quick_fn quick=(quick_fn)0xfe33e5cd;
#endif
    if (!n || n>=sizeof(packet) || received || quick(0x3c644,packet,n))
        received=~0u;
    else
    {
        __asm__ volatile("" ::: "memory");
        received=n;
    }
}
static int wait_command(uint8_t *dst)
{
    unsigned start=get_ms_clock();
    while (!received && (unsigned)get_ms_clock()-start<600)
        msleep(10);
    uint32_t flags=cli();
    unsigned n=received;
    if (n==31) memcpy(dst,packet,31);
    received=0;
    sei(flags);
    return n==31;
}
