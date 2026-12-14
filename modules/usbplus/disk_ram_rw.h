/* Transient test volume only. Nothing in this backend accepts a path,
 * physical sector address, or host-provided pointer. */
#include "ramdisk.h"
static volatile uint32_t disk_written, disk_verified;
static int disk_ram_range(uint32_t lba,uint32_t count)
{
    return count && lba<2880 && count<=2880-lba;
}
static int disk_ram_read(void *image,uint32_t lba,uint8_t *p,uint32_t count)
{
    if (!disk_ram_range(lba,count)) return 0;
    memcpy(p,(uint8_t *)image+lba*512,count*512);
    return 1;
}
static int disk_ram_write(void *image,uint32_t lba,const uint8_t *p,uint32_t count)
{
    if (!disk_ram_range(lba,count)) return 0;
    uint8_t *dst=(uint8_t *)image+lba*512;
    memcpy(dst,p,count*512);
    disk_written+=count;
    if (memcmp(dst,p,count*512)) return 0;
    disk_verified+=count;
    return 1;
}
static int disk_ram_flush(void *image)
{
    return image && disk_written==disk_verified;
}
static int disk_ram_open(struct bot *b,uint8_t *image)
{
    disk_written=disk_verified=0;
    if (!image || !ramdisk_read(NULL,0,image,2880)) return 0;
    const struct bot_medium m={image,2880,disk_ram_read,disk_ram_write,disk_ram_flush};
    return bot_init(b,&m);
}
