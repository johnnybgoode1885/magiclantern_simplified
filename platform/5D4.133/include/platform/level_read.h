#ifndef LEVEL_READ_5D4_H
#define LEVEL_READ_5D4_H
#include <stdint.h>
struct level_reading { int roll,pitch; unsigned posture,tick,valid; };
/* 70D layout candidate. Only consume complete active reports. */
static inline struct level_reading level_parse(const uint8_t *p,unsigned len,unsigned tick)
{
    struct level_reading r={0};
    if (!p || len!=6 || p[0]!=2 || p[1]>3) return r;
    int roll=256*p[2]+p[3],pitch=256*p[4]+p[5];
    if (roll>=36000 || pitch>=36000) return r;
    if (roll>18000) roll-=36000;
    if (pitch>18000) pitch-=36000;
    if (pitch>9000 || pitch< -9000) return r;
    return (struct level_reading){roll,pitch,p[1],tick,1};
}
static inline int level_fresh(struct level_reading r,unsigned now)
{
    return r.valid && now-r.tick<750;
}
#endif
