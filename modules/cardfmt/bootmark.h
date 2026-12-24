/* Boot markers in the first sectors of a partition.
 * The 5D4 1.3.3 bootloader looks for EOS_DEVELOP and BOOTDISK:
 * exFAT at 0x82 and 0x7A, FAT32 at 0x47 and 0x5C, FAT16 at 0x2B and 0x40. */
#ifndef BOOTMARK_H
#define BOOTMARK_H

#define MARK_SECTORS 24                 /* exFAT: 12 sectors and their copy */

enum mark_fs { MARK_NONE, MARK_FAT16, MARK_FAT32, MARK_EXFAT };

static uint32_t mark_le(const uint8_t * p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t) p[3] << 24;
}

static uint32_t mark_exfat_sum(const uint8_t * s)
{
    uint32_t sum = 0;
    for (int i = 0; i < 11 * 512; i++)
        if (i != 106 && i != 107 && i != 112)
            sum = (sum << 31 | sum >> 1) + s[i];
    return sum;
}

static int mark_exfat_ok(const uint8_t * s)
{
    uint32_t sum = mark_exfat_sum(s);
    for (int i = 0; i < 512; i += 4)
        if (mark_le(s + 11 * 512 + i) != sum)
            return 0;
    return 1;
}

static enum mark_fs mark_type(const uint8_t * s)
{
    if (s[510] != 0x55 || s[511] != 0xAA)
        return MARK_NONE;
    if (!memcmp(s + 3, "EXFAT   ", 8))
        return s[108] == 9 && mark_exfat_ok(s) && mark_exfat_ok(s + 12 * 512) ? MARK_EXFAT : MARK_NONE;
    if (s[11] != 0 || s[12] != 2)       /* 512 bytes per sector */
        return MARK_NONE;
    if (!memcmp(s + 0x52, "FAT32", 5))
        return MARK_FAT32;
    if (!memcmp(s + 0x36, "FAT16", 5))
        return MARK_FAT16;
    return MARK_NONE;
}

static void mark_put(uint8_t * s, int develop, int bootdisk)
{
    memcpy(s + develop, "EOS_DEVELOP", 11);
    memcpy(s + bootdisk, "BOOTDISK", 8);
}

/* s: the first MARK_SECTORS sectors of the partition. Returns what it found there;
 * nothing is changed for MARK_NONE. */
static enum mark_fs mark_boot(uint8_t * s)
{
    enum mark_fs fs = mark_type(s);
    if (fs == MARK_FAT16)
        mark_put(s, 0x2B, 0x40);
    if (fs == MARK_FAT32)
    {
        int copy = s[0x32] | s[0x33] << 8;
        int same = copy > 0 && copy < MARK_SECTORS && !memcmp(s, s + copy * 512, 512);
        mark_put(s, 0x47, 0x5C);
        if (same)
            memcpy(s + copy * 512, s, 512);
    }
    if (fs == MARK_EXFAT)
        for (int c = 0; c < 2; c++, s += 12 * 512)
        {
            mark_put(s, 0x82, 0x7A);
            uint32_t sum = mark_exfat_sum(s);
            for (int i = 0; i < 512; i++)
                s[11 * 512 + i] = sum >> 8 * (i & 3);
        }
    return fs;
}

#endif
