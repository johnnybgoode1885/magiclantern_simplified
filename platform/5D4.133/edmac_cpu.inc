/* Synchronous fallback for the module ABI. No DMA channel, lock or
 * deferred completion is involved. All rectangle units are bytes. */
#include <edmac-memcpy.h>
#include <string.h>

uint32_t edmac_read_chan = (uint32_t)-1;
uint32_t edmac_write_chan = (uint32_t)-1;

void edmac_memcpy_res_lock(void) {}
void edmac_memcpy_res_unlock(void) {}
void edmac_memcpy_finish(void) {}
void edmac_copy_rectangle_finish(void) {}
void edmac_copy_rectangle_adv_cleanup(void) {}

void *edmac_memcpy(void *dst, void *src, size_t n)
{
    return dst && src ? memmove(dst, src, n) : NULL;
}

void *edmac_memcpy_start(void *dst, void *src, size_t n)
{
    return edmac_memcpy(dst, src, n);
}

void *edmac_memset(void *dst, int value, size_t n)
{
    return dst ? memset(dst, value, n) : NULL;
}

static int valid_rectangle(void *p, int stride, int x, int y, int w, int h)
{
    if (!p || x < 0 || y < 0 || w <= 0 || h <= 0 || stride < w || x > stride - w)
        return 0;
    uint64_t end = ((uint64_t)y + h - 1) * stride + x + w;
    return end <= (uintptr_t)-1 - (uintptr_t)p;
}

void *edmac_copy_rectangle_cbr_start(void *dst, void *src,
    int sw, int sx, int sy, int dw, int dx, int dy, int w, int h,
    void (*read_done)(void *), void (*write_done)(void *), void *ctx)
{
    if (!valid_rectangle(src, sw, sx, sy, w, h) ||
        !valid_rectangle(dst, dw, dx, dy, w, h))
        return NULL;

    uint8_t *s = (uint8_t *)src + (size_t)sy * sw + sx;
    uint8_t *d = (uint8_t *)dst + (size_t)dy * dw + dx;
    if (sw == w && dw == w)
        memmove(d, s, (size_t)w * h);
    else
    {
        int overlap = (uintptr_t)d < (uintptr_t)s + (size_t)(h-1)*sw + w &&
                      (uintptr_t)s < (uintptr_t)d + (size_t)(h-1)*dw + w;
        if (overlap && sw != dw) return NULL;
        for (int i = 0; i < h; i++)
        {
            size_t row = overlap && (uintptr_t)d > (uintptr_t)s ? h-1-i : i;
            memmove(d + row*dw, s + row*sw, w);
        }
    }
    if (read_done) read_done(ctx);
    if (write_done) write_done(ctx);
    return dst;
}

void *edmac_copy_rectangle_adv(void *dst, void *src,
    int sw, int sx, int sy, int dw, int dx, int dy, int w, int h)
{
    return edmac_copy_rectangle_cbr_start(dst, src, sw, sx, sy, dw, dx, dy, w, h,
                                          NULL, NULL, NULL);
}

void *edmac_copy_rectangle_adv_start(void *dst, void *src,
    int sw, int sx, int sy, int dw, int dx, int dy, int w, int h)
{
    return edmac_copy_rectangle_adv(dst, src, sw, sx, sy, dw, dx, dy, w, h);
}

void *edmac_copy_rectangle(void *dst, void *src, int sw, int x, int y, int w, int h)
{
    return edmac_copy_rectangle_adv(dst, src, sw, x, y, w, 0, 0, w, h);
}

void *edmac_copy_rectangle_start(void *dst, void *src, int sw, int x, int y, int w, int h)
{
    return edmac_copy_rectangle(dst, src, sw, x, y, w, h);
}
