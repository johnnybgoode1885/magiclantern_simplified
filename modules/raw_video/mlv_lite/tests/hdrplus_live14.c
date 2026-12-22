#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../hdrplus_live14.h"

static int budget(void *arg)
{
    int *remaining = arg;
    return (*remaining)-- > 0;
}

int main(void)
{
    enum { W = 24, P = W * 7 / 8, H = 5 };
    uint16_t current[P * H], old[P * H], output[P * H], copy[P * H];
    for (int i = 0; i < P * H; i += 7)
    {
        const unsigned bright[] = {0, 1, 8190, 8191, 8192, 9000, 16382, 16383};
        const unsigned dark[] = {0, 1, 8186, 8187, 8188, 9000, 16380, 16383};
        hdrplus_pack14(current + i, bright);
        hdrplus_pack14(old + i, dark);
    }
    memcpy(copy, current, sizeof(copy));
    struct hdrplus_live_frame frame = {4, 0, 29999, 0x6018, current};
    struct hdrplus_live_frame previous = {4, UINT32_MAX, UINT32_MAX - 10000, 0x6018, old};
    struct hdrplus_live_result result;
    int left = 1;
    assert(hdrplus_live_neighbor(&frame, &previous));
    assert(!hdrplus_live_prepare(&frame, &previous, output, P, H, 8, 0, 8, 4,
                                 16383, 96, budget, &left, &result));
    assert(hdrplus_live_select(&frame, &result, 45000, 40000) == current);

    left = 10;
    assert(hdrplus_live_prepare(&frame, &previous, output, P, H, 8, 0, 8, 4,
                                16383, 96, budget, &left, &result));
    result.finished = 44999;
    assert(hdrplus_live_select(&frame, &result, 45000, 40000) == output);
    assert(hdrplus_live_select(&frame, &result, 44998, 40000) == current);
    assert(hdrplus_live_select(&frame, &result, 70000, 40000) == current);

    for (int y = 0; y < H; y++)
    {
        uint16_t *line = output + y * P;
        assert(!memcmp(line, current + y * P, 14));
        assert(!memcmp(line + 14, current + y * P + 14, 14));
        unsigned values[8];
        hdrplus_unpack14(line + 7, values);
        assert(values[2] == (unsigned)(y < 4 ? 8188 : 8190));
        assert(values[6] == 16382 && values[7] == 16383);
    }
    assert(!memcmp(current, copy, sizeof(current)));
    result.generation--;
    assert(hdrplus_live_select(&frame, &result, 45000, 40000) == current);
    result.generation++;
    result.sequence++;
    assert(hdrplus_live_select(&frame, &result, 45000, 40000) == current);
    result.sequence--;
    result.exposure++;
    assert(hdrplus_live_select(&frame, &result, 45000, 40000) == current);
    previous.tick -= 40000;
    assert(!hdrplus_live_neighbor(&frame, &previous));
    puts("PASS: RAW14 edges, motion/clipping fallback, cancellation, gap, wrap, and stale receipt");
}
