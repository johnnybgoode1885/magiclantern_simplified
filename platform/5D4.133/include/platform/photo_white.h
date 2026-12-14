#ifndef ML_5D4_PHOTO_WHITE_H
#define ML_5D4_PHOTO_WHITE_H

/* Estimate the clipping code of a packed 14-bit photo LV frame. The
 * gain and saturation of a subsequent CR2 cannot be inferred from it.
 * Sample all Bayer phases on an odd grid, excluding the border. */
static inline int photo_white_5d4(int width, int height, int fallback,
                                   int (*pixel)(int, int))
{
    if (width < 320 || height < 160 || width > 8192 || height > 8192) return fallback;
    unsigned hist[128] = {0};
    unsigned samples = 0;
    int step = (width / 256) | 1;
    int dy = (height / 128) | 1;
    for (int y = 16; y < height - 16; y += dy)
    {
        for (int x = 16; x < width - 16; x += step)
        {
            samples++;
            unsigned code = pixel(x, y);
            if (code >= 12288 && code < 16384) hist[(code - 12288) >> 5]++;
        }
    }

    /* Require an isolated peak and very few brighter samples. Check
     * that adjacent same-colour pixels plateau at the same code on
     * multiple rows, rather than reporting the brightest scene detail. */
    unsigned above = 0;
    for (int i = 127; i >= 3; i--)
    {
        unsigned count = hist[i];
        if (count >= 32 && samples - above - count >= 32 && count > 100 * above &&
            count > 10 * (hist[i-1] + hist[i-2] + hist[i-3]))
        {
            unsigned lower = 12288 + 32*i;
            unsigned pairs = 0, rows = 0, sum = 0;
            for (int y = 16; y < height - 16; y += dy)
            {
                unsigned before = pairs;
                for (int x = 16; x < width - 16; x += step)
                {
                    unsigned a = pixel(x,y), b = pixel(x+2,y);
                    if (a - lower < 32 && b - lower < 32 && a <= b+1 && b <= a+1)
                    {
                        sum += a;
                        pairs++;
                    }
                }
                rows += pairs != before;
            }
            if (rows >= 3 && pairs >= count / 2) return (sum + pairs/2) / pairs;
            break;
        }
        above += count;
    }
    return fallback;
}
#endif
