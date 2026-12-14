/* cc -std=c99 -Wall -Wextra -Werror tests/lj_huffman.c -o ./lj_huffman && ./lj_huffman */
#include <assert.h>
#include <string.h>
#include "../fhd_lj_huffman.h"

static uint32_t bank_crc(const uint32_t *words)
{
    uint32_t crc = ~0u;
    for (int i = 0; i < 48; i++)
    {
        if (i < 32)
            crc ^= (words[i / 4] >> (8 * (i % 4))) & 255;
        for (int j = 0; j < 8; j++)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    return ~crc;
}

int main(void)
{
    /* A distinct synthetic bank for host write/restore checks. */
    uint32_t fixture[8] = {0};
    uint8_t *symbols = (uint8_t *)fixture;
    symbols[3] = 15;
    for (int i=0; i<15; ++i) symbols[16+i] = 14-i;
    assert(bank_crc(lj_navy12) == 0x32bddfa8);
    assert(bank_crc(lj_navy10) == 0x2fc5550c);
    assert(!lj_navy_table(0) && !lj_navy_table(1) && !lj_navy_table(2));
    assert(lj_depth(1) == 14 && lj_depth(2) == 12);
    assert(lj_depth(3) == 12 && lj_navy_table(3) == lj_navy12);
    assert(lj_depth(4) == 10 && lj_navy_table(4) == lj_navy10);
    uint32_t banks[32];
    memset(banks, 0xa5, sizeof(banks));
    assert(lj_write_banks(banks, fixture));
    for (int mode = 3; mode <= 4; mode++)
    {
        const uint32_t *t = lj_navy_table(mode);
        assert(lj_banks_match(banks, fixture));
        assert(lj_write_banks(banks, t));
        uint8_t p[70] = { 255, 216, 255, 196, 0, 66, 0, [38] = 1 };
        for (int b = 0; b <= 16; b += 16)
        {
            memcpy(p + 7 + 2*b, banks + b, 31);
            for (int i = 8; i < 16; i++)
                assert(banks[b+i] == 0xa5a5a5a5);
            banks[b+7] ^= 1;
            assert(!lj_banks_match(banks, t));
            banks[b+7] ^= 1;
        }
        assert(lj_dht_matches(p, sizeof(p), t));
        assert(!lj_dht_matches(p, sizeof(p), fixture));
        assert(!lj_dht_matches(p, 69, t));
        for (int i = 0; i < 70; i++)
        {
            p[i] ^= 1;
            assert(!lj_dht_matches(p, sizeof(p), t));
            p[i] ^= 1;
        }
        assert(lj_write_banks(banks, fixture));
    }
}
