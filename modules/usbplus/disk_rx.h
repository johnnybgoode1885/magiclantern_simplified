/* Native BOT: the host can send WRITE data immediately after the CBW.
 * Reserve one aligned command slot and one sector-aligned staging area.
 * No card I/O, waits, or allocation in the OUT-ready interrupt. */
#define DISK_RX_LIMIT (2880u*512u)
static uint8_t disk_cbw[32] __attribute__((aligned(64)));
static uint8_t *disk_payload;
static volatile unsigned disk_packets, disk_max_packet, disk_rx_error;
static volatile unsigned received, disk_expected, disk_collected;
static void disk_rx_reset(void)
{
    received=disk_expected=disk_collected=0;
}
static void out_ready(uint32_t owner, unsigned n)
{
    (void)owner;
#ifdef DISK_FIXTURE
    int (*quick)(uint32_t,void*,unsigned)=fake;
#else
    int (*quick)(uint32_t,void*,unsigned)=(void *)0xfe33e5cd;
#endif
    disk_packets++;
    if (n>disk_max_packet) disk_max_packet=n;
    if (received || !disk_payload) goto error;
    if (!disk_expected)
    {
        if (n!=31 || quick(0x3c644,disk_cbw,31)) goto error;
        unsigned bytes=(unsigned)disk_cbw[8] | ((unsigned)disk_cbw[9]<<8) |
            ((unsigned)disk_cbw[10]<<16) | ((unsigned)disk_cbw[11]<<24);
        if (bytes && !(disk_cbw[12]&128))
        {
            if (bytes>DISK_RX_LIMIT || (bytes%512) || disk_cbw[15]!=0x2a)
                goto error;
            disk_expected=bytes;
            return;
        }
    }
    else
    {
        unsigned left=disk_expected-disk_collected;
        if (n!=(left>1024?1024:left) ||
            quick(0x3c644,disk_payload+disk_collected,n)) goto error;
        disk_collected+=n;
        if (disk_collected!=disk_expected) return;
    }
    __asm__ volatile("" ::: "memory");
    received=31;
    return;
error:
    disk_rx_error=n+1;
    received=~0u;
}
