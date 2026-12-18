/* cc -std=c99 -Wall -Wextra -Werror tests/lj_huffman.c -o ./lj_huffman && ./lj_huffman */
#include <assert.h>
#include <string.h>
#include "../lj_select.h"
#include "../lj_budget.h"

static uint16_t frame[LJ_CAPTURE_H * (LJ_CAPTURE_PITCH/2)];

static void sampling(void)
{
    unsigned stock,alt;
    assert(lj_sample_level(2001,2)==500 && lj_sample_level(2002,2)==501);
    assert(lj_sample_level(2002,0)==2002);
    assert(lj_select_table(NULL,lj_windows,LJ_FIT14,&stock,&alt)==LJ_CANON14);
    assert(!stock && !alt);
    assert(lj_select_table(frame,lj_windows,LJ_NAVY10,&stock,&alt)==LJ_NAVY10);
    assert(lj_select_table(frame,lj_windows,LJ_CANON14,&stock,&alt)==LJ_FIT14);
    assert(lj_select_table(frame,lj_windows,LJ_CANON12,&stock,&alt)==LJ_NAVY12);
    /* Both deltas 4, then both 32. Exercise all four packed samples
     * across nonzero word boundaries and every supported crop. */
    for (int shift=2;shift<=5;shift+=3) {
        for (unsigned i=0;i<sizeof(frame)/sizeof(frame[0]);i+=7) {
            uint64_t packed=(((uint64_t)129<<42)|((uint64_t)259<<28)|
                             ((uint64_t)(129+(1<<shift))<<14)|(259+(1<<shift)))<<8;
            for (int k=0;k<4;k++) frame[i+k]=packed>>(48-16*k);
        }
        unsigned hist[15]={0};
        hist[shift+1]=2048;
        for (unsigned i=0;i<LJ_WINDOW_COUNT;i++) {
            int choice=lj_select_table(frame,&lj_windows[i],LJ_CANON14,&stock,&alt);
            assert(stock==lj_stock_cost(hist) && alt==lj_table_bits(hist,lj_fit14));
            assert(choice==(shift==2 ? LJ_FIT14 : LJ_CANON14));
        }
    }
    assert(budget_pressure(12,5,6)==1 && budget_pressure(12,6,6)==1);
    assert(budget_pressure(2,0,6)==2 && budget_pressure(12,2,6)==4);
}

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
    sampling();
    /* A distinct synthetic bank for host write/restore checks. */
    uint32_t fixture[8] = {0};
    uint8_t *symbols = (uint8_t *)fixture;
    symbols[3] = 15;
    for (int i=0; i<15; ++i) symbols[16+i] = 14-i;
    assert(bank_crc(lj_navy12) == 0x32bddfa8);
    assert(bank_crc(lj_navy10) == 0x2fc5550c);
    assert(!lj_custom_table(0) && !lj_custom_table(1) && !lj_custom_table(2));
    assert(lj_depth(1) == 14 && lj_depth(2) == 12);
    assert(lj_depth(3) == 12 && lj_custom_table(3) == lj_navy12);
    assert(lj_depth(4) == 10 && lj_custom_table(4) == lj_navy10);
    assert(lj_depth(5) == 14 && lj_custom_table(5) == lj_fit14);
    assert(bank_crc(lj_fit14) == 0x080da8ab);
    for (int mode=0; mode<LJ_FORMAT_COUNT; ++mode)
    {
        int other = lj_other_table(mode);
        assert(lj_depth(other) == lj_depth(mode));
        assert(lj_other_table(other) == mode);
        assert((other == mode) == (mode == LJ_PLAIN || mode == LJ_NAVY10 || mode == LJ_CANON10));
        if (mode != other) assert(!!lj_custom_table(mode) != !!lj_custom_table(other));
    }
    assert(lj_depth(LJ_CANON10)==10);
    int current=LJ_PLAIN;
    const int cycle[]={LJ_CANON14,LJ_CANON12,LJ_CANON10,LJ_PLAIN};
    for (unsigned i=0;i<4;i++) {
        int next=lj_next_format(current,1);
        assert(next==cycle[i] && lj_next_format(next,-1)==current);
        current=next;
    }
    struct lj_budget b={.frames=100};
    for (int mode=0;mode<LJ_FORMAT_COUNT;mode++) {
        int live=lj_record_format(mode);
        assert(lj_depth(live)==lj_depth(mode) && !lj_custom_table(live));
        assert(!lj_custom_table(budget_format(&b,mode,4500000,0)));
        assert(!lj_custom_table(budget_format(&b,mode,2500000,0)));
    }
    uint32_t banks[32];
    memset(banks, 0xa5, sizeof(banks));
    assert(lj_write_banks(banks, fixture));
    for (int mode = 3; mode <= LJ_FIT14; mode++)
    {
        const uint32_t *t = lj_custom_table(mode);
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
