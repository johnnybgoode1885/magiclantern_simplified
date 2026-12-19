/* Host check: the table CRC used by rawusb matches the original bitwise
 * IEEE CRC32 for every alignment and tail length. cc -O2 crc.c && ./a.out */
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include "../../usbraw4/wide_crc.h"

static uint32_t bitwise(const uint8_t *data, unsigned size)
{
    uint32_t crc = ~0u;
    while (size--)
    {
        crc ^= *data++;
        for (int bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    return ~crc;
}

int main(void)
{
    static struct wcrc_tables tables;
    static uint8_t data[70000];
    uint32_t x = 0x5d4u;
    wcrc_init(&tables);
    for (unsigned i = 0; i < sizeof(data); i++)
        data[i] = (uint8_t)((x = x * 1103515245u + 12345u) >> 16);
    assert(wcrc_update(&tables, 0, (const uint8_t *)"123456789", 9, 1) == 0xcbf43926u);
    assert(wcrc_update(&tables, 0, data, 0, 1) == bitwise(data, 0));
    for (unsigned offset = 0; offset < 8; offset++)
        for (unsigned size = 0; size < 300; size++)
            assert(wcrc_update(&tables, 0, data + offset, size, 1) == bitwise(data + offset, size));
    assert(wcrc_update(&tables, 0, data + 3, sizeof(data) - 3, 1) ==
           bitwise(data + 3, sizeof(data) - 3));
    puts("rawusb CRC32 tables match the bitwise reference");
    return 0;
}
