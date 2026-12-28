/** \file
 * MOV header size of Canon's 4K MJPEG take (5D4 1.3.3), shared by the MJPEG heights and the UHD width.
 * Canon's MOV writer (context at [0xEEF4]) keeps W/H at +0x1CC/+0x1D0 and in moov-info [ctx+0xA4] +0x14/+0x18
 * (FE389640/FE38963C store them, FE3891B0 copies; the moov is built from moov-info at close). Called at every E1
 * of a changed take; acts once, while all four still hold Canon's 4096x2160, so later calls change nothing.
 * Include after MEMW(a) is defined. Returns 1 when it wrote, else 0. */
#ifndef _mjpeg_header_5d4_h_
#define _mjpeg_header_5d4_h_

#define MJH_MOVWP       0xeef4u
#define MJH_M_INFO      0xa4u
#define MJH_M_BRAND     0x1c8u
#define MJH_M_W         0x1ccu
#define MJH_M_H         0x1d0u
#define MJH_M_CODEC     0x1dcu
#define MJH_I_W         0x14u
#define MJH_I_H         0x18u
#define MJH_FOURCC_MOV  0x20766f6du
#define MJH_FOURCC_JPEG 0x6765706au

static int mjh_header_ram(uint32_t a) { return !(a & 3) && a >= 0x1000 && a < 0x80000000u; }

static int mjpeg_header_size(uint32_t w, uint32_t h)
{
    uint32_t m = MEMW(MJH_MOVWP);
    if (!mjh_header_ram(m)) return 0;
    uint32_t info = MEMW(m + MJH_M_INFO);
    if (!mjh_header_ram(info) || MEMW(m + MJH_M_BRAND) != MJH_FOURCC_MOV || MEMW(m + MJH_M_CODEC) != MJH_FOURCC_JPEG) return 0;
    if (MEMW(info + MJH_I_W) != 4096 || MEMW(info + MJH_I_H) != 2160 || MEMW(m + MJH_M_W) != 4096 || MEMW(m + MJH_M_H) != 2160)
        return 0;
    MEMW(m + MJH_M_W) = w;
    MEMW(m + MJH_M_H) = h;
    MEMW(info + MJH_I_W) = w;
    MEMW(info + MJH_I_H) = h;
    return 1;
}
#endif
