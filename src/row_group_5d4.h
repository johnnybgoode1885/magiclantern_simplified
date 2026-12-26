#pragma once
#include <stdint.h>
/* Generate both register groups from their row lengths. */
static __attribute__((unused)) uint32_t group_word(unsigned index, unsigned row_width)
{
    unsigned split = (384 * 64 - row_width + 63) / 64;
    if (index >= 10)
        return ~0u;
    if (!(index & 1))
        return 0xd0007888u + 2 * index;

    switch (index)
    {
    case 1:
        return 0x3000000 | split;
    case 3:
        return 0x6000000 | (0x600 - split);
    case 5:
        return 0x9000000 | (0x600 + split);
    case 7:
        return 0xc00 - split;
    case 9:
        return row_width / 16 - 1;
    }
    return 0;
}
