#ifndef PREVIEW_AIDS_5D4_H
#define PREVIEW_AIDS_5D4_H

#include <stdint.h>

enum { AID_PEAK = 1, AID_FALSE = 2, AID_ZEBRA, AID_SPOT, AID_VECTOR,
       AID_ZOOM, AID_LEFT, AID_RIGHT, AID_COMBO,
       AID_133, AID_150, AID_180, AID_200,
       AID_RGB_ZEBRA, AID_RGB_HIST, AID_RGB_SPOT, AID_NEUTRAL,
       AID_GHOST, AID_DIFF, AID_LAST = AID_DIFF, AID_W = 96, AID_H = 54 };
typedef uint8_t aid_tile[AID_H][AID_W];

/* Blend only grayscale previews after validating the source generation. */
static inline void aid_compare(aid_tile live, aid_tile reference, int mode, int capture)
{
    for (int y=0;y<AID_H;y++)
        for (int x=0;x<AID_W;x++)
        {
            int now=live[y][x];
            if (capture) reference[y][x]=now;
            int old=reference[y][x];
            int delta=now>old ? now-old : old-now;
            live[y][x]=mode==AID_DIFF ? 38+(delta>10 ? 41 : 4*delta) : (now+old)/2;
        }
}

/* 70D desqueeze ratios, sampling the entire LCD raster. */
enum { ANA_W=720, ANA_MAX=306 };
static inline unsigned ana_render(uint8_t *out,const volatile uint8_t *src,
                                   unsigned w,unsigned h,unsigned pitch,int mode)
{
    static const unsigned factor[]={133,150,180,200};
    if (!out || !src || w!=900 || h!=506 || pitch!=1856 ||
        mode<AID_133 || mode>AID_200) return 0;
    unsigned den=w*factor[mode-AID_133];
    unsigned rows=(ANA_W*h*100+den/2)/den;
    if (rows>ANA_MAX) return 0;
    for (unsigned y=0;y<rows;y++)
    {
        const volatile uint8_t *line=src+((2*y+1)*h/(2*rows))*pitch;
        for (unsigned x=0;x<ANA_W;x++)
            out[y*ANA_W+x]=38+line[1+2*((2*x+1)*900/(2*ANA_W))]*41/255;
    }
    return rows;
}

/* Chroma in the 5D4 Live View buffer: 128 is neutral (measured, see UYVY_CHROMA in imgconv.h). */
static inline int aid_chroma(uint8_t c) { return (int)c-128; }

/* Five-point Laplacian from ML calc_peak, as exercised by the 5D4
 * research test. The center inset keeps the source at native resolution. */
static inline unsigned aid_peak(const volatile uint8_t *y, int pitch)
{
    int v = 4*y[0] - y[-2] - y[2] - y[-pitch] - y[pitch];
    return v < 0 ? -v : v;
}

/* 70D falsecolor_value_ex custom range (302806f5fb). Index all 256
 * possible luma values, including the two out-of-range colors. */
static inline int aid_lut(uint8_t lut[256], int low, int high)
{
    if (low < 0 || high > 255 || low >= high) return 0;
    static const uint8_t colors[] = {0x06, 0x31, 0x0f, 0x13, 0x13};
    for (int y = 0; y < 256; y++)
        lut[y] = y < low ? 0x09 : y > high ? 0x08 : colors[(y-low)*4/(high-low)];
    return 1;
}

/* 70D vectorscope_addpixel, with the 5D4's chroma offset. Accumulate
 * density in the tile itself, with +U right and +V up. */
static inline void aid_vectors(aid_tile tile, const volatile uint8_t *src, int pitch)
{
    for (int y=0; y<AID_H; y++)
        for (int x=0; x<AID_W; x++) tile[y][x]=0;
    for (int y=0; y<AID_H; y++)
    {
        const volatile uint8_t *line=src+((2*y+1)*506/(2*AID_H))*pitch;
        for (int x=0; x<AID_W; x++)
        {
            const volatile uint8_t *pair=line+4*((2*x+1)*450/(2*AID_W));
            int u=aid_chroma(pair[0]), v=aid_chroma(pair[2]);
            int col=21+((u+128)*54)/256;
            int row=53-((v+128)*54)/256;
            if (tile[row][col]<255) tile[row][col]++;
        }
    }
    for (int y=0; y<AID_H; y++)
        for (int x=0; x<AID_W; x++)
        {
            unsigned n=tile[y][x];
            tile[y][x]=n>=16 ? 1 : n>=4 ? 5 : n ? 6 :
                (x>=21 && x<75 && (x==48 || y==26)) ? 55 : 2;
        }
}

/* Shared ML focus point, independent of Canon AF. */
static inline int aid_grid(int point)
{
    return point<1 || point>8 ? 4 : point<=4 ? point-1 : point;
}

/* 16x16 spot box. Return processed luma and signed chroma averages. */
struct aid_spot { int y, u, v; };
static inline struct aid_spot aid_spot_at(const volatile uint8_t *src, int pitch, int point)
{
    int luma=0, u=0, v=0;
    int cx=225*(1+aid_grid(point)%3), cy=253+126*(aid_grid(point)/3-1);
    cx &= ~1;
    for (int y=cy-8; y<cy+8; y++)
        for (int x=cx-8; x<cx+8; x+=2)
        {
            const volatile uint8_t *p=src+y*pitch+2*x;
            luma+=p[1]+p[3];
            u+=aid_chroma(p[0]);
            v+=aid_chroma(p[2]);
        }
    return (struct aid_spot){(luma+128)/256,u/128,v/128};
}

/* ML imgconv Rec.709 coefficients, chroma around zero. These are
 * estimates from the processed LCD preview, including Picture Style. */
struct aid_rgb { int r,g,b; };
static inline int aid_byte(int v) { return v<0 ? 0 : v>255 ? 255 : v; }
static inline struct aid_rgb aid_convert(int y, int u, int v)
{
    return (struct aid_rgb){aid_byte(y+((1608*v)>>10)),
        aid_byte(y+((-191*u)>>10)+((-478*v)>>10)), aid_byte(y+((1900*u)>>10))};
}

static inline uint8_t aid_rgb_warning(struct aid_rgb c, int high)
{
    /* ML RGB zebras, additive channel colors. */
    static const uint8_t palette[]={0,8,6,15,11,14,5,1};
    return palette[(c.r>high)+2*(c.g>high)+4*(c.b>high)];
}

/* Three stacked 64-bin histograms with one common scale. */
static inline void aid_hist_rgb(aid_tile tile, const volatile uint8_t *src, int pitch)
{
    uint16_t bins[3][64]={{0}};
    for (int y=0;y<AID_H;y++)
    {
        const volatile uint8_t *line=src+((2*y+1)*506/(2*AID_H))*pitch;
        for (int x=0;x<AID_W;x++)
        {
            int col=(2*x+1)*900/(2*AID_W);
            const volatile uint8_t *p=line+2*(col&~1);
            struct aid_rgb c=aid_convert(p[1+2*(col&1)],aid_chroma(p[0]),aid_chroma(p[2]));
            bins[0][c.r/4]++;
            bins[1][c.g/4]++;
            bins[2][c.b/4]++;
        }
    }
    unsigned peak=1;
    for (int i=0;i<3;i++)
        for (int j=0;j<64;j++)
            if (bins[i][j]>peak) peak=bins[i][j];
    static const uint8_t ink[]={8,6,11};
    for (int i=0;i<3;i++)
        for (int x=0;x<AID_W;x++)
        {
            int h=(bins[i][x*64/AID_W]*17u+peak-1)/peak;
            for (int y=0;y<18;y++)
                tile[18*i+y][x]=y==17 ? 55 : y>=17-h ? ink[i] : 2;
        }
}

static inline struct aid_spot aid_center(const volatile uint8_t *src, int pitch)
{
    return aid_spot_at(src,pitch,0);
}

static inline int aid_build_at(aid_tile tile, const volatile uint8_t *src, int width,
                            int height, int pitch, int mode, int low, int high, int threshold, int point)
{
    if (!src || width != 900 || height != 506 || pitch != 1856) return 0;
    if (mode < AID_PEAK || mode > AID_LAST) return 0;
    if (mode == AID_RGB_HIST) { aid_hist_rgb(tile,src,pitch); return 1; }
    if (mode == AID_VECTOR) { aid_vectors(tile,src,pitch); return 1; }
    uint8_t lut[256];
    if (mode == AID_FALSE && !aid_lut(lut,low,high)) return 0;
    if ((mode == AID_ZEBRA || mode == AID_RGB_ZEBRA || mode == AID_COMBO) && (low < 0 || high > 255 || low >= high)) return 0;
    if ((mode == AID_PEAK || mode == AID_COMBO) && (threshold < 1 || threshold > 1020)) return 0;
    /* 70D anamorphic preview ratios, fit to an inset without touching
     * Canon's buffer. Round to whole rows and center the letterbox. */
    static const int rows[] = {41,36,30,27};
    int height_out = mode >= AID_133 && mode <= AID_200 ? rows[mode-AID_133] : AID_H;
    int top = (AID_H-height_out)/2;
    int crop = mode == AID_PEAK || (mode >= AID_ZOOM && mode <= AID_COMBO);
    int left = mode == AID_LEFT ? 177 : mode == AID_RIGHT ? 627 : 402;
    int dx=aid_grid(point)%3-1, dy=aid_grid(point)/3-1;
    if (mode==AID_LEFT || mode==AID_RIGHT) dx=dy=0;
    if (crop) left+=dx*225;
    for (int y = 0; y < AID_H; y++)
    {
        if (y < top || y >= top+height_out)
        {
            for (int x=0; x<AID_W; x++) tile[y][x]=2;
            continue;
        }
        int row = crop ? 226+126*dy+y : (2*(y-top)+1)*506/(2*height_out);
        const volatile uint8_t *line = src + row*pitch + 1;
        for (int x = 0; x < AID_W; x++)
        {
            int col = crop ? left+x : (2*x+1)*900/(2*AID_W);
            const volatile uint8_t *p = line + 2*col;
            int luma=*p;
            uint8_t ink=38 + luma*41/255;
            if (mode == AID_FALSE) ink=lut[luma];
            /* M10 Z+P. Keep the striped exposure warning distinct from
             * the green edges in the center detail crop. */
            else if (mode == AID_COMBO)
            {
                if (((x+y)&2) && luma < low) ink=11;
                else if (((x+y)&2) && luma > high) ink=8;
                else if (aid_peak(p,pitch) >= (unsigned)threshold) ink=6;
            }
            else if (mode == AID_PEAK && aid_peak(p,pitch) >= (unsigned)threshold) ink=8;
            else if (mode == AID_ZEBRA && ((x+y)&2))
            {
                if (luma < low) ink=11;
                if (luma > high) ink=8;
            }
            else if (mode == AID_RGB_ZEBRA && ((x+y)&2))
            {
                const volatile uint8_t *pair = p-1-2*(col&1);
                struct aid_rgb c=aid_convert(luma,aid_chroma(pair[0]),aid_chroma(pair[2]));
                uint8_t warning=aid_rgb_warning(c,high);
                if (warning) ink=warning;
                else if (luma<low) ink=38;
            }
            else if ((mode == AID_SPOT || mode == AID_RGB_SPOT || mode == AID_NEUTRAL) &&
                     x>=46+24*dx && x<=49+24*dx && y>=25+13*dy && y<=28+13*dy &&
                     (x==46+24*dx || x==49+24*dx || y==25+13*dy || y==28+13*dy)) ink=5;
            tile[y][x]=ink;
        }
    }
    return 1;
}

static inline int aid_build(aid_tile tile, const volatile uint8_t *src, int width,
                            int height, int pitch, int mode, int low, int high, int threshold)
{
    return aid_build_at(tile,src,width,height,pitch,mode,low,high,threshold,0);
}

/* R6 movtweaks uses tenths of degrees. On this port use the reported
 * shutter denominator and FPS only. No per-frame shutter override. */
static inline int aid_angle(int milli_fps, unsigned denominator)
{
    if (milli_fps <= 0 || milli_fps > 120000 || !denominator || denominator > 8000)
        return 0;
    unsigned d = denominator * 1000;
    unsigned angle = (3600u * milli_fps + d/2) / d;
    return angle <= 3600 ? (int)angle : 0;
}
#endif
