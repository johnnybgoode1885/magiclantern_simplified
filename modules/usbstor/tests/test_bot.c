/* Host + qemu-arm regression for the exact same freestanding BOT core. */
#include "../msc/bot.h"

static uint8_t disk[4096], buf[4096];
static int fail_read, fail_write, fail_sync, writes;
static struct bot b;
static int read_fake(void *opaque, uint32_t lba, uint8_t *dst, uint32_t count)
{
    if (opaque != disk || lba > 7 || count > 8 - lba || fail_read) return 0;
    for (unsigned i = 0; i < count * BOT_SECTOR; i++) dst[i] = disk[lba * BOT_SECTOR + i];
    return 1;
}

static int write_fake(void *opaque, uint32_t lba, const uint8_t *src, uint32_t count)
{
    if (opaque != disk || lba > 7 || count > 8 - lba || fail_write) return 0;
    writes++;
    for (unsigned i = 0; i < count * BOT_SECTOR; i++) disk[lba * BOT_SECTOR + i] = src[i];
    return 1;
}
static int sync_fake(void *opaque) { return opaque == disk && !fail_sync; }

static int cbw(uint8_t op, uint8_t in, unsigned bytes, unsigned sector, unsigned count)
{
    uint8_t cmd[31] = {'U','S','B','C',0x45,0x89,0xcd,0xef,bytes,bytes>>8,bytes>>16,bytes>>24,
                       in ? 128 : 0,0,10,op};
    cmd[17] = sector>>24;
    cmd[18] = sector>>16;
    cmd[19] = sector>>8;
    cmd[20] = sector;
    cmd[22] = count>>8;
    cmd[23] = count;
    return bot_out(&b, cmd, 31) == 31;
}

static int csw(unsigned status, unsigned residue)
{
    uint8_t response[13];
    return bot_in(&b, response, 13) == 13 &&
        response[0] == 'U' && response[1] == 'S' && response[2] == 'B' && response[3] == 'S' &&
        response[4] == 0x45 && response[5] == 0x89 && response[6] == 0xcd && response[7] == 0xef &&
        response[8] == (residue & 255) && response[9] == ((residue>>8) & 255) &&
        response[10] == ((residue>>16) & 255) && response[11] == residue>>24 &&
        response[12] == status;
}

static int sense(unsigned key, unsigned asc)
{
    return cbw(3,1,18,18<<8,0) && bot_in(&b,buf,18) == 18 &&
           buf[2] == key && buf[12] == asc && csw(0,0);
}
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
int main(void)
{
    struct bot_medium media = {disk, 8, read_fake, write_fake, sync_fake};
    CHECK(bot_init(&b, &media));
    CHECK(bot_class(&b, (uint8_t[8]){0xa1,0xfe,0,0,0,0,1,0}, buf) == 1 && !buf[0]);
    CHECK(bot_class(&b, (uint8_t[8]){0xa1,0xfe,0,0,1,0,1,0}, buf) < 0);
    CHECK(bot_out(&b,buf,30) < 0 && b.phase == BOT_RESET);
    CHECK(!cbw(0,0,0,0,0));
    CHECK(bot_class(&b, (uint8_t[8]){0x21,0xff}, buf) == 0);
    CHECK(cbw(0,0,0,0,0) && csw(0,0));
    CHECK(cbw(0x12,1,64,36<<8,0));
    CHECK(bot_in(&b,buf,64) == 36 && buf[1] == 0x80 && csw(0,28));
    CHECK(cbw(0x25,1,8,0,0) && bot_in(&b,buf,8) == 8);
    CHECK(buf[3] == 7 && buf[6] == 2 && csw(0,0));
    CHECK(cbw(0x2a,0,2048,4,4));
    for (unsigned i = 0; i < 2048; i++) buf[i] = i ^ (i >> 9);
    CHECK(bot_out(&b,buf,512) == 512 && bot_out(&b,buf+512,1536) == 1536 && csw(0,0));
    CHECK(cbw(0x28,1,2048,4,4));
    CHECK(bot_in(&b,buf,1024) == 1024 && bot_in(&b,buf+1024,1024) == 1024 && csw(0,0));
    for (unsigned i = 0; i < 2048; i++) CHECK(buf[i] == (uint8_t)(i ^ (i >> 9)));
    CHECK(cbw(0x2a,0,512,0xffffffffu,1) && bot_out(&b,buf,512) == 512);
    CHECK(csw(1,512) && sense(5,0x21));
    CHECK(cbw(0x28,1,1024,7,2) && bot_in(&b,buf,1024) == 0 && csw(1,1024));
    CHECK(cbw(0x2a,1,512,0,1) && bot_in(&b,buf,512) == 0 && csw(2,512));
    CHECK(b.phase == BOT_RESET && writes == 2);
    bot_reset(&b);
    fail_read = 1;
    CHECK(cbw(0x28,1,512,0,1) && bot_in(&b,buf,512) == 0 && csw(1,512));
    CHECK(sense(3,0x11));
    fail_write = 1;
    CHECK(cbw(0x2a,0,1536,0,3) && bot_out(&b,buf,512) == 512);
    CHECK(bot_out(&b,buf,1024) == 1024 && csw(1,1536) && sense(3,0x0c));
    fail_sync = 1;
    CHECK(cbw(0x35,0,0,0,0) && csw(1,0));
    fail_sync = 0;
    CHECK(cbw(0x1e,0,0,1<<8,0) && csw(0,0));
    CHECK(cbw(0x1b,0,0,2<<8,0) && csw(1,0) && !b.removed);
    CHECK(cbw(0x1e,0,0,0,0) && csw(0,0));
    CHECK(cbw(0x1b,0,0,2<<8,0) && csw(0,0) && b.removed);
    CHECK(cbw(0,0,0,0,0) && csw(1,0) && sense(2,0x3a));
    media.write = 0;
    CHECK(bot_init(&b, &media));
    CHECK(cbw(0x2a,0,1024,1,2) && bot_out(&b,buf,1024) == 1024);
    CHECK(csw(1,1024) && sense(7,0x27) && writes == 2);
    CHECK(cbw(0x42,0,0,0,0) && csw(1,0) && sense(5,0x20));
    return 0;
}
#ifdef BOT_TEST_ARM
/* Freestanding Linux EABI process entry and exit for qemu-arm. */
__asm__(".global _start\n_start:\n bl main\n mov r7,#1\n svc #0\n");
#endif
