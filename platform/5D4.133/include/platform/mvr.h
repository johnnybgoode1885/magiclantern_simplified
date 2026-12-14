#ifndef __PLATFORM_MVR_H__
#define __PLATFORM_MVR_H__

/* 1.3.3 exposes counters through movie_5d4_read in live_buffers.h.
 * No validated writable mvr_config layout exists for this recorder. */
#ifdef FEATURE_NITRATE
#error "5D4 nitrate requires a validated encoder configuration layout"
#endif

#endif
