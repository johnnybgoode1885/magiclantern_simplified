/* cc -Wall -Wextra -o /tmp/t bootmark.c && /tmp/t : boot markers on made-up boot sectors */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../bootmark.h"

static uint8_t s[MARK_SECTORS * 512], before[sizeof(s)];

static void fresh(const char * name, int at)
{
    for (unsigned i = 0; i < sizeof(s); i++) s[i] = i * 7;
    s[510] = 0x55; s[511] = 0xAA; s[11] = 0; s[12] = 2;
    memcpy(s + at, name, strlen(name));
}
static void seal(uint8_t * b)
{
    uint32_t sum = mark_exfat_sum(b);
    for (int i = 0; i < 512; i++) b[11 * 512 + i] = sum >> 8 * (i & 3);
}
static void changed_only(int from1, int n1, int from2, int n2)
{
    for (int i = 0; i < 512; i++)
        assert(s[i] == before[i] || (i >= from1 && i < from1 + n1) || (i >= from2 && i < from2 + n2));
}
int main(void)
{
    fresh("FAT16   ", 0x36); memcpy(before, s, sizeof(s));
    assert(mark_boot(s) == MARK_FAT16 && !memcmp(s + 0x2B, "EOS_DEVELOP", 11) && !memcmp(s + 0x40, "BOOTDISK", 8));
    changed_only(0x2B, 11, 0x40, 8); assert(!memcmp(s + 512, before + 512, sizeof(s) - 512));

    fresh("FAT32   ", 0x52); s[0x32] = 6; s[0x33] = 0; memcpy(s + 6 * 512, s, 512);
    assert(mark_boot(s) == MARK_FAT32 && !memcmp(s + 0x47, "EOS_DEVELOP", 11) && !memcmp(s + 0x5C, "BOOTDISK", 8));
    assert(!memcmp(s, s + 6 * 512, 512));
    fresh("FAT32   ", 0x52); s[0x32] = 6; s[0x33] = 0; memcpy(before, s, sizeof(s));   /* no copy there */
    assert(mark_boot(s) == MARK_FAT32 && !memcmp(s + 512, before + 512, sizeof(s) - 512));

    fresh("EXFAT   ", 3); s[108] = 9; memcpy(s + 12 * 512, s, 12 * 512); seal(s); seal(s + 12 * 512);
    memcpy(before, s, sizeof(s));
    assert(mark_boot(s) == MARK_EXFAT && mark_exfat_ok(s) && mark_exfat_ok(s + 12 * 512));
    assert(!memcmp(s + 0x82, "EOS_DEVELOP", 11) && !memcmp(s + 12 * 512 + 0x7A, "BOOTDISK", 8));
    changed_only(0x82, 11, 0x7A, 8);
    memcpy(before, s, sizeof(s)); assert(mark_boot(s) == MARK_EXFAT && !memcmp(s, before, sizeof(s)));

    s[11 * 512] ^= 1; memcpy(before, s, sizeof(s));                 /* bad checksum: hands off */
    assert(mark_boot(s) == MARK_NONE && !memcmp(s, before, sizeof(s)));
    fresh("NTFS    ", 3); memcpy(before, s, sizeof(s));
    assert(mark_boot(s) == MARK_NONE && !memcmp(s, before, sizeof(s)));
    puts("ok");
    return 0;
}
