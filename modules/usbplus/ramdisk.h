/* The only backing store for the experimental physical interface is
 * the compiled-in FAT12 fixture. No card or filesystem handles. */
#include "../usbstor/msc/bot.h"
#include "../usbpipe_probe/media.h"

static int ramdisk_read(void *unused, uint32_t lba, uint8_t *dst, uint32_t count)
{
    (void)unused;
    if (!count || lba >= 2880 || count > 2880-lba) return 0;
    memset(dst,0,count*BOT_SECTOR);
    for (unsigned i=0; i<sizeof(blocks)/sizeof(blocks[0]); ++i)
        if (blocks[i].lba>=lba && blocks[i].lba-lba<count)
            memcpy(dst+(blocks[i].lba-lba)*BOT_SECTOR,blocks[i].data,BOT_SECTOR);
    return 1;
}
static inline int ramdisk_open(struct bot *b)
{
    const struct bot_medium m={NULL,2880,ramdisk_read,NULL,NULL};
    return bot_init(b,&m);
}
