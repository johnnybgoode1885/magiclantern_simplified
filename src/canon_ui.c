/* 5D4 menu text using Canon's CUD Gothic Regular from ROM. */

#include "dryos.h"
#include "bmp.h"
#include "vram.h"
#include "canon_ui.h"

#ifdef CONFIG_5D4

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_malloc(x,u) ((void)(u), malloc(x))
#define STBTT_free(x,u)   ((void)(u), free(x))
#define STBTT_assert(x)   ((void)(x))
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wdouble-promotion"
#pragma GCC diagnostic ignored "-Wfloat-conversion"
#include "stb_truetype.h"
#pragma GCC diagnostic pop

#define CUD_DIR_VA     0xFFE604F0u
#define CUD_FACE_KEY   0x10000007u
#define CUD_FACE_LEN   186860u
#define CUD_MAX_SIZES  8
#define CUD_FIRST_CH   32
#define CUD_LAST_CH    126
#define CUD_GLYPHS     (CUD_LAST_CH - CUD_FIRST_CH + 1)

struct cud_glyph {
    uint8_t *bmp;
    int16_t w, h, xoff, yoff, adv;
};

struct cud_size {
    int pixel_height;
    int ascent;
    struct cud_glyph glyphs[CUD_GLYPHS];
};

static stbtt_fontinfo cud_font;
static int cud_ready;
static struct cud_size cud_sizes[CUD_MAX_SIZES];
static volatile int cud_size_count;     /* entries below this are complete */

/* Text is drawn from many DryOS tasks (menu, GUI, module tasks), so two can
 * miss the cache for the same entry. Entries are built outside the lock and
 * published under cli(), complete fields first, so a reader that sees a
 * published entry sees all of it. cli() carries no memory clobber. */
#define CUD_BARRIER() __asm__ __volatile__("" ::: "memory")
static uint8_t *text_cov;
static uint8_t *text_fg;

static uint32_t blend_argb(uint32_t dst, uint32_t fg, uint8_t a)
{
    uint32_t ia = 255u - a;
    uint32_t rb = (((fg & 0x00FF00FFu) * a) + ((dst & 0x00FF00FFu) * ia)) >> 8;
    uint32_t g  = (((fg & 0x0000FF00u) * a) + ((dst & 0x0000FF00u) * ia)) >> 8;
    return 0xFF000000u | (rb & 0x00FF00FFu) | (g & 0x0000FF00u);
}

static int full_index(int x, int y)
{
    if (x < BMP_W_MINUS || x >= BMP_W_PLUS || y < BMP_H_MINUS || y >= BMP_H_PLUS)
        return -1;
    return BMP_HDMI_OFFSET + BM(x, y);
}

static const uint8_t *cud_face_from_rom(void)
{
    const uint8_t *dir = (const uint8_t *)CUD_DIR_VA;
    uint32_t tag = *(const uint32_t *)dir;
    uint32_t count = *(const uint32_t *)(dir + 4);
    if (tag != 0x4FFFFu || count != 13)
        return NULL;
    for (uint32_t i = 0; i < count; i++)
    {
        uint32_t key = *(const uint32_t *)(dir + 8 + i * 8);
        uint32_t off = *(const uint32_t *)(dir + 12 + i * 8);
        const uint8_t *rec = dir + 4 + off;
        uint32_t size = *(const uint32_t *)rec;
        const uint8_t *data = rec + 4;
        if (key == CUD_FACE_KEY && size == CUD_FACE_LEN &&
            data[0] == 0x00 && data[1] == 0x01 && data[2] == 0x00 && data[3] == 0x00)
            return data;
    }
    return NULL;
}

static struct cud_size *size_slot(int pixel_height)
{
    if (pixel_height < 8)
        pixel_height = 8;
    if (pixel_height > 48)
        pixel_height = 48;
    for (int i = 0; i < cud_size_count; i++)
        if (cud_sizes[i].pixel_height == pixel_height)
            return &cud_sizes[i];
    float scale = stbtt_ScaleForPixelHeight(&cud_font, (float)pixel_height);
    int ascent = 0;
    stbtt_GetFontVMetrics(&cud_font, &ascent, 0, 0);
    struct cud_size *slot = &cud_sizes[0];  /* table full: reuse the first size */
    uint32_t old = cli();
    CUD_BARRIER();
    int n = cud_size_count, i;
    for (i = 0; i < n; i++)
        if (cud_sizes[i].pixel_height == pixel_height)
            break;
    if (i < n)
        slot = &cud_sizes[i];
    else if (n < CUD_MAX_SIZES)
    {
        /* Static, never reused: the glyph table is still zero. */
        slot = &cud_sizes[n];
        slot->pixel_height = pixel_height;
        slot->ascent = (int)(ascent * scale + 0.5f);
        CUD_BARRIER();
        cud_size_count = n + 1;
    }
    CUD_BARRIER();
    sei(old);
    return slot;
}

static struct cud_glyph *glyph_for(struct cud_size *slot, int ch)
{
    if (ch < CUD_FIRST_CH || ch > CUD_LAST_CH)
        ch = '?';
    struct cud_glyph *g = &slot->glyphs[ch - CUD_FIRST_CH];
    /* adv is at least 1 once published, and is written last. */
    if (*(volatile int16_t *)&g->adv)
        return g;
    float scale = stbtt_ScaleForPixelHeight(&cud_font, (float)slot->pixel_height);
    int adv = 0, lsb = 0;
    stbtt_GetCodepointHMetrics(&cud_font, ch, &adv, &lsb);
    struct cud_glyph built = { 0 };
    built.adv = (int16_t)(adv * scale + 0.5f);
    if (built.adv < 1)
        built.adv = 1;
    int x0, y0, x1, y1;
    stbtt_GetCodepointBitmapBox(&cud_font, ch, scale, scale, &x0, &y0, &x1, &y1);
    built.w = (int16_t)(x1 - x0);
    built.h = (int16_t)(y1 - y0);
    built.xoff = (int16_t)x0;
    built.yoff = (int16_t)y0;
    if (built.w > 0 && built.h > 0)
    {
        built.bmp = malloc((size_t)built.w * (size_t)built.h);
        if (built.bmp)
            stbtt_MakeCodepointBitmap(&cud_font, built.bmp, built.w, built.h, built.w, scale, scale, ch);
        else
            built.w = built.h = 0;
    }
    uint32_t old = cli();
    CUD_BARRIER();
    if (!g->adv)
    {
        g->bmp = built.bmp;
        g->w = built.w;
        g->h = built.h;
        g->xoff = built.xoff;
        g->yoff = built.yoff;
        CUD_BARRIER();
        g->adv = built.adv;
        built.bmp = NULL;
    }
    CUD_BARRIER();
    sei(old);
    free(built.bmp);    /* another task published this glyph first */
    return g;
}

int canon_ui_init(void)
{
    if (cud_ready)
        return 1;
    const uint8_t *face = cud_face_from_rom();
    if (!face || !stbtt_InitFont(&cud_font, face, 0))
        return 0;
    text_cov = malloc(BMP_VRAM_SIZE);
    text_fg = malloc(BMP_VRAM_SIZE);
    if (!text_cov || !text_fg)
    {
        free(text_cov);
        free(text_fg);
        text_cov = text_fg = NULL;
        return 0;
    }
    memset(text_cov, 0, BMP_VRAM_SIZE);
    memset(text_fg, 0, BMP_VRAM_SIZE);
    cud_ready = 1;
    return 1;
}

int canon_ui_ready(void)
{
    return cud_ready;
}

/* Only printable ASCII is cached. ML's own symbols (SYM_DEGREE, SYM_ISO,
 * SYM_F_SLASH, ... at 0x7F-0x9F) and other bytes exist only in the RBF
 * fonts, so report 0 and let rbf_font.c draw them. */
static int cud_has_glyph(int ch)
{
    return ch >= CUD_FIRST_CH && ch <= CUD_LAST_CH;
}

int canon_ui_char_width(int pixel_height, int ch)
{
    if (!cud_ready || !cud_has_glyph(ch))
        return 0;
    struct cud_size *slot = size_slot(pixel_height);
    if (!slot)
        return 0;
    return glyph_for(slot, ch)->adv;
}

static void stamp_glyph(struct cud_size *slot, struct cud_glyph *g, int x, int y, int color)
{
    uint8_t *vram = bmp_vram();
    if (!vram || !g->bmp)
        return;
    int x0 = x + g->xoff;
    int y0 = y + slot->ascent + g->yoff;
    for (int row = 0; row < g->h; row++)
    {
        int py = y0 + row;
        for (int col = 0; col < g->w; col++)
        {
            uint8_t a = g->bmp[row * g->w + col];
            if (!a)
                continue;
            int px = x0 + col;
            int idx = full_index(px, py);
            if (idx < 0)
                continue;
            if (a >= text_cov[idx])
            {
                text_cov[idx] = a;
                text_fg[idx] = (uint8_t)color;
            }
            if (a >= 128)
                vram[BM(px, py)] = (uint8_t)color;
        }
    }
}

int canon_ui_draw_char(int pixel_height, int x, int y, int ch, int fg, int bg, int shadow)
{
    if (!cud_ready || !cud_has_glyph(ch))
        return 0;
    struct cud_size *slot = size_slot(pixel_height);
    struct cud_glyph *g = glyph_for(slot, ch);
    int adv = g->adv;
    if (bg != NO_BG_ERASE)
        bmp_fill((uint8_t)bg, x, y, adv, pixel_height);
    if (shadow && bg != NO_BG_ERASE)
        stamp_glyph(slot, g, x + 1, y + 1, bg);
    stamp_glyph(slot, g, x, y, fg);
    ml_refresh_display_needed = 1;
    return adv;
}

void canon_ui_clear_pixel(int x, int y)
{
    if (!text_cov)
        return;
    int idx = full_index(x, y);
    if (idx < 0)
        return;
    text_cov[idx] = 0;
}

/* Called by every bmp_fill(), including full-screen clears: clip once and
 * clear whole rows. Rows are contiguous in the indexed buffer. */
void canon_ui_clear_rect(int x, int y, int w, int h)
{
    if (!text_cov || w <= 0 || h <= 0)
        return;
    int x0 = x < BMP_W_MINUS ? BMP_W_MINUS : x;
    int y0 = y < BMP_H_MINUS ? BMP_H_MINUS : y;
    int x1 = x + w > BMP_W_PLUS ? BMP_W_PLUS : x + w;
    int y1 = y + h > BMP_H_PLUS ? BMP_H_PLUS : y + h;
    if (x0 >= x1 || y0 >= y1)
        return;
    for (int py = y0; py < y1; py++)
        memset(text_cov + BMP_HDMI_OFFSET + BM(x0, py), 0, (size_t)(x1 - x0));
}

void canon_ui_clear_all(void)
{
    if (text_cov)
        memset(text_cov, 0, BMP_VRAM_SIZE);
}

/* Runs after refresh_yuv_from_rgb() has converted the indexed buffer.
 * Only pixels with coverage below 128 need work: at 128 and above the
 * glyph colour is already in the indexed buffer, or something drawn later
 * replaced it. The blend reads the destination colour from the indexed
 * buffer through the LUT, not from rgb[]: the conversion skips pixels that
 * are transparent in ML's layer, so rgb[] there still holds the previous
 * refresh, and blending into it again on every refresh would converge on
 * the text colour. Pixels that ML leaves transparent are Canon's: they
 * keep the thresholded glyph and are not written. */
void canon_ui_blend_argb(uint32_t *rgb, const uint8_t *indexed, const uint32_t *lut)
{
    if (!cud_ready || !rgb || !indexed || !lut || !text_cov)
        return;
    for (int base = 0; base < BMP_VRAM_SIZE; base += 4)
    {
        uint32_t quad;
        memcpy(&quad, text_cov + base, sizeof(quad));
        if (!quad)
            continue;
        for (int i = base; i < base + 4; i++)
        {
            uint8_t a = text_cov[i];
            if (!a || a >= 128)
                continue;
            uint8_t c = indexed[i];
            if (c == text_fg[i])
                continue;
            uint32_t dst = lut[c];
            if (!(dst >> 24))
                continue;
            rgb[i] = blend_argb(dst, lut[text_fg[i]], a);
        }
    }
}

#else

int canon_ui_init(void) { return 0; }
int canon_ui_ready(void) { return 0; }
int canon_ui_char_width(int pixel_height, int ch) { (void)pixel_height; (void)ch; return 0; }
int canon_ui_draw_char(int pixel_height, int x, int y, int ch, int fg, int bg, int shadow)
{
    (void)pixel_height; (void)x; (void)y; (void)ch; (void)fg; (void)bg; (void)shadow;
    return 0;
}
void canon_ui_clear_pixel(int x, int y) { (void)x; (void)y; }
void canon_ui_clear_rect(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }
void canon_ui_clear_all(void) {}
void canon_ui_blend_argb(uint32_t *rgb, const uint8_t *indexed, const uint32_t *lut) { (void)rgb; (void)indexed; (void)lut; }

#endif
