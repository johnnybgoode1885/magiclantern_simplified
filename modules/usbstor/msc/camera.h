/* Single owner under the combined Files lease. PTP transports BOT transfers
 * without ever exposing a card's sectors. Use only a dedicated FAT image. */
#include "bot.c"

static struct bot camera_disk;
static FILE *image_handle;
static int image_fault;

static void image_close(void)
{
    if (image_handle) FIO_CloseFile(image_handle);
    image_handle = NULL;
    image_fault = 0;
    memset(&camera_disk, 0, sizeof(camera_disk));
}

static int image_io(unsigned sector, void *data, unsigned count, int writing)
{
    unsigned offset = sector * BOT_SECTOR;
    int n = count * BOT_SECTOR;
    if (!image_handle || image_fault || !count || count > USBSTOR_CHUNK / BOT_SECTOR ||
        sector >= camera_disk.media.sectors || count > camera_disk.media.sectors - sector)
        return 0;
    if (FIO_SeekSkipFile(image_handle, offset, SEEK_SET) != (int64_t)offset ||
        (writing ? FIO_WriteFile(image_handle, data, n) : FIO_ReadFile(image_handle, data, n)) != n)
        image_fault = 1;
    return !image_fault;
}

static int image_read(void *unused, uint32_t sector, uint8_t *data, uint32_t count)
{
    (void)unused;
    return image_io(sector, data, count, 0);
}

static int image_write(void *unused, uint32_t sector, const uint8_t *data, uint32_t count)
{
    (void)unused;
    /* Use distinct DMA buffers. Retain the original request for comparison. */
    uint8_t *copy = read_window + USBSTOR_CHUNK;
    uint8_t *check = copy + USBSTOR_CHUNK;
    if (count > USBSTOR_CHUNK / BOT_SECTOR) return 0;
    memcpy(copy, data, count * BOT_SECTOR);
    if (!image_io(sector, copy, count, 1) || !image_io(sector, check, count, 0) ||
        memcmp(check, data, count * BOT_SECTOR))
        image_fault = 1;
    return !image_fault;
}

static int image_sync(void *unused)
{
    (void)unused;
    /* O_SYNC plus immediate readback. No claim about card controller caches. */
    return image_handle && !image_fault;
}

static int image_open(unsigned cmd, int access_mode, struct ptp_msg *reply)
{
    const char *path = cmd & 1 ? "B:/MLDISK.IMG" : "A:/MLDISK.IMG";
    int rw = !!(cmd & 2);
    uint32_t size;
    uint8_t *s = read_window;
    if (!s || image_handle || (rw && access_mode != 2) ||
        FIO_GetFileSize(path, &size) || size < 1024 * 1024 || size % BOT_SECTOR)
        return 0;
    image_handle = FIO_OpenFile(path, (rw ? O_RDWR : O_RDONLY) | O_SYNC);
    if (!image_handle) return 0;
    struct bot_medium medium = {NULL, size / BOT_SECTOR, image_read,
                                rw ? image_write : NULL, rw ? image_sync : NULL};
    if (!bot_init(&camera_disk, &medium) || !image_read(NULL, 0, s, 1)) goto bad;
    unsigned sectors = s[19] | (s[20] << 8);
    if (!sectors) sectors = le32(s + 32);
    if (sectors != medium.sectors || s[510] != 0x55 || s[511] != 0xaa ||
        s[11] || s[12] != 2 || !s[13] || (s[13] & (s[13]-1)) ||
        (s[16] != 1 && s[16] != 2) ||
        (memcmp(s+54, "FAT", 3) && memcmp(s+82, "FAT", 3))) goto bad;
    current_path[0] = 0;
    reply->param_count = 3;
    reply->param[0] = 0x424f5401;
    reply->param[1] = medium.sectors;
    reply->param[2] = rw;
    return 1;
bad:
    image_close();
    return 0;
}
