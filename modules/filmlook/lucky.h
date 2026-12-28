#include "../../src/rom_guard_5d4.h"
#pragma once
/* Canon's Picture Style color tables, 1.3.3. One RAM copy feeds Live View,
 * movies and photos. Each table is a 10x10x10 grid from RGB to YCbCr, 512
 * being white: 12 for normal ISO, 12 for high ISO. Replacing the grid values
 * puts a look in the files. RAM only, so a restart always brings back Canon's
 * color. The includer supplies RD and WR (tests use a fake memory). */
enum { TABLES=24, WORDS=1024, TABLE_WORDS=TABLES*WORDS, LIVE_TABLES=8 };
#define LUCKY_STATE   0xb784u     /* valid flag, semaphore, table pointer */
#include "film_grade.h"

static uint32_t table_at(uint32_t base,int k) {
    return base+(k<12?0x18:0xc050-12*4096)+k*4096;
}
/* The grid is stored in eight interleaved banks. 24 words are unused. */
static int node(int r,int g,int b) {
    int x=r>=5,y=g>=5,z=b>=5;
    return r-5*x+5*(g-5*y)+25*(b-5*z)+128*(x+2*y+4*z)+x+y+z;
}
static int chroma(uint32_t v) {return (int)((v&1023)^512)-512;}
/* Video tape: no film, gray blacks (14 of 255) and pressed whites (above 216). */
static uint32_t tape_word(uint32_t word,int mono) {
    int y=28+(int)(word>>20&1023)*230/256;
    if(y>433) y=433+(y-433)/2;
    return (uint32_t)y<<20|(mono?0:word&0xfffff);
}
static uint32_t film_word(uint32_t word,const struct look *look) {
    int y=(word>>20)&1023, u=chroma(word>>10), v=chroma(word);
    if(look->tape) return tape_word(word,look->mono);
    if(look->mono) return (uint32_t)(look->expired?aged(look->age[1],y):y)<<20;
    int x[3]={y+((359*v+128)>>8),y-((88*u+183*v+128)>>8),y+((454*u+128)>>8)};
    film_adjust(x,y,look);
    y=limit((306*x[0]+601*x[1]+117*x[2]+512)>>10,0,LUCKY_WHITE);
    u=limit(((x[2]-y)*578+512)>>10,-512,511);
    v=limit(((x[0]-y)*730+512)>>10,-512,511);
    return (uint32_t)y<<20|(uint32_t)(u&1023)<<10|(uint32_t)(v&1023);
}

/* Every Canon table maps gray to the same gray and red to strong red. */
static int canon_table(const uint32_t *t) {
    for(int i=0;i<10;i++)
        if(t[node(i,i,i)]!=(uint32_t)(i<8?64*i:LUCKY_WHITE)<<20) return 0;
    return chroma(t[node(9,0,0)])>100;
}
static uint32_t lucky_base(void) {
    if(!ML5D4_CHECK(0xfe591800, 0x5ebc8649u) || RD(0xfe5918a0)!=LUCKY_STATE) return 0;
    uint32_t base=RD(LUCKY_STATE+8);
    if(RD(LUCKY_STATE)!=1 || !RD(LUCKY_STATE+4) || base>>28!=4 || base&3) return 0;
    for(int i=0;i<24;i+=4) if(RD(base+i)!=0x00010001) return 0;
    return base;
}
static int table_equals(uint32_t at,const uint32_t *t) {
    for(int i=0;i<WORDS;i++) if(RD(at+4*i)!=t[i]) return 0;
    return 1;
}
static int tables_equal(uint32_t base,const uint32_t *t) {
    for(int k=0;k<TABLES;k++) if(!table_equals(table_at(base,k),t+k*WORDS)) return 0;
    return 1;
}
static void table_write(uint32_t at,const uint32_t *t) {
    for(int i=0;i<WORDS;i++) WR(at+4*i,t[i]);
}

/* Live View keeps finished copies in eight picture blocks and rebuilds them
 * only when a setting changes. Address of one copy, or 0. */
static uint32_t live_table(int i) {
    if(RD(0xfeb69314)!=0xfef24cdd || RD(0x3864c)!=0xfef24cdd) return 0;
    uint32_t work=RD(0x38bdc);
    if(work>>28!=4 || work&3) return 0;
    uint32_t root=RD(work+0x1330+4*i);
    return root>>28!=4 || root&3?0:root+0x27a8;
}
/* Canon adds a small white balance correction to each copy (FEA31794). Find
 * the table a copy came from. Returns -1 if none is within MAX_CORRECTION. */
enum { MAX_CORRECTION=48 };
static int live_source(const uint32_t *copy,const uint32_t *tables) {
    unsigned best=~0u;
    int found=-1;
    for(int k=0;k<TABLES;k++) {
        const uint32_t *t=tables+k*WORDS;
        unsigned sum=0;
        int i=0;
        for(;i<WORDS && sum<best;i++) {
            if(copy[i]==t[i]) continue;
            int y=ABS((int)(copy[i]>>20)-(int)(t[i]>>20));
            int u=ABS(chroma(copy[i]>>10)-chroma(t[i]>>10)), v=ABS(chroma(copy[i])-chroma(t[i]));
            if(y>MAX_CORRECTION || u>MAX_CORRECTION || v>MAX_CORRECTION) break;
            sum+=y+u+v;
        }
        if(i==WORDS && sum<best) {best=sum;found=k;}
    }
    return found;
}
/* The same correction on top of another table. */
static uint32_t live_word(uint32_t copy,uint32_t from,uint32_t to) {
    int y=limit((int)(to>>20)+(int)(copy>>20)-(int)(from>>20),0,1023);
    int u=limit(chroma(to>>10)+chroma(copy>>10)-chroma(from>>10),-512,511);
    int v=limit(chroma(to)+chroma(copy)-chroma(from),-512,511);
    return (uint32_t)y<<20|(uint32_t)(u&1023)<<10|(uint32_t)(v&1023);
}
