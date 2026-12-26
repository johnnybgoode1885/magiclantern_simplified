#ifndef AFW
#define AFW 1344 /* AF columns in the long row: 1344 Canon's, 0 with the AF read off and a shorter line */
#endif
#ifndef WIDE_D
#define WIDE_D 120
#endif
#ifndef MOCK_PHASE
#include "dryos.h"
#include "propvalues.h"
extern int raw_lv_is_enabled(void);
extern void *lv_raw_get_buffer(void);
extern int lv_raw_get_width(void), lv_raw_get_height(void), lv_raw_get_bits_per_pixel(void);
/* The take marks itself as ML RAW. Only Canon's own recorder counts here. */
#undef RECORDING_STATE
#define RECORDING_STATE __recording
extern int lv_paused;
extern uint32_t raw_5d4_write_ticks(void);
extern uint32_t raw_5d4_write_edmac8(void);
#define READ(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#endif
/* Destination, pitch and width follow the layout under test. */
#ifndef PIXEL
#define PIXEL(a) (*(volatile const uint32_t *)(uintptr_t)(a)) /* aligned words only */
#endif
/* Magic Lantern's clock is 64 bit. Differences against 32-bit start times are only right in 32 bits, else every wait ends at once
 * from 2^32 us (71.6 min) of uptime. */
static unsigned us(void){return (unsigned)get_us_clock();}
#define SH 0x40d6c000u
#define TABLE 0xfede36e4u
#define BASE 0x06201988u
#define LAST (dest+pitch*rows)
#define ROUTE (SH+0x37014)
#define SEL 0x56a34u
#ifndef RX
#define RX 0
#endif
static unsigned dest=BASE,pitch=7434,width=4248,rows=2213,tap=8; /* physical destination */
static unsigned hook;
static unsigned geom(void){return (rows-1)<<16|pitch;}
static int ready(unsigned id)
{
    return lv && !lv_paused && is_movie_mode() && !RECORDING_STATE &&
        video_mode_fps==25 && video_mode_resolution==3 && !video_mode_crop &&
        lv_dispsize==1 && READ(0x1362c)==11 && READ(0x9fe8)==SH &&
        READ(0x13658)==4248 && READ(0x1365c)==2214 &&
        raw_lv_is_enabled() && lv_raw_get_width()==(int)width &&
        lv_raw_get_height()==2214 && lv_raw_get_bits_per_pixel()==14 &&
        (uintptr_t)lv_raw_get_buffer()==(BASE|0x40000000u) &&
        READ(SH+0x26408)==dest && READ(SH+0x26410)==geom() &&
        READ(SH+0x3724c)==0x20 && READ(0x56a30)==8 && READ(SEL)==id &&
        READ(SEL+4)==0 && READ(SEL+8)==width && READ(SEL+12)==rows &&
        READ(SEL+16)==2 && READ(0x842c)==hook;
}
static unsigned route(void){return (READ(ROUTE)>>16)&63;}
