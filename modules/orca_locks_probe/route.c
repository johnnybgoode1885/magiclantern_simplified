/* Stock 4K25 idle. Only read RAM and ROM. No lock operations or MMIO. */
#include "dryos.h"
#include "propvalues.h"
#ifndef READ_WORD
#define READ_WORD(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#endif
#define OMAR(a) READ_WORD(0x40000000u | (a))
const uint32_t rawprobe_abi = 1;
enum { ROWS=12, SAMPLES=4 };
static uint32_t rows[ROWS][3];
static unsigned cursor;

static int idle(void)
{
    return lv && is_movie_mode() && !RECORDING_STATE &&
           video_mode_resolution==3 && video_mode_fps==25;
}
static int heap(uint32_t p)
{
    return !(p&3) && p>=0x01c00000 && p<=0x01ffffc0;
}
/* Node links point four bytes into each resource record. Match both
 * directions, owner cookie, ID group and binary held state. */
static int scan(uint32_t table,uint32_t cookie,unsigned group,uint32_t result[3])
{
    const uint32_t head=table+8*group;
    uint32_t tail=OMAR(head), first=OMAR(head+4), prev=head;
    uint32_t seen=0,held=0,n=0;
    for (uint32_t p=first;p!=head;) {
        if (n>=64 || p<4 || !heap(p-4) || OMAR(p-4)!=cookie || OMAR(p)!=prev)
            return 0;
        uint32_t id=OMAR(p+8), state=OMAR(p+12), next=OMAR(p+4);
        unsigned key=id & 0xffff;
        if ((id>>16)!=group || state>1 || key>=(group==1 ? 24u : 134u))
            return 0;
        /* Group 3 bits 0..3 = 76..79, 4..20 = 117..133. */
        unsigned bit=group==1 ? key : key>=117 ? key-113 :
                     (key>=76 && key<=79) ? key-76 : 32;
        if (bit<32) {
            if (seen & (1u<<bit)) return 0;
            seen |= 1u<<bit;
            held |= state<<bit;
        }
        prev=p;
        p=next;
        n++;
    }
    if (tail!=prev || OMAR(head)!=tail || OMAR(head+4)!=first) return 0;
    result[0]=seen; result[1]=held; result[2]=n;
    return 1;
}
static void snapshot(void)
{
    memset(rows,0,sizeof(rows));
    if (!idle() || READ_WORD(0xfe9fd804)!=0x1ac14c8 ||
        READ_WORD(0xfe2b2f64)!=0xf210 || READ_WORD(0xfe2b2b60)!=0xd00d2c7d)
        return;
    uint32_t table=OMAR(0x1ac14c4),cookie=OMAR(0x1ac14bc);
    uint32_t root=READ_WORD(0x9fe8), base=root & 0x3fffffff;
    if (!heap(table) || !heap(cookie) || (root&0x80000003) ||
        base<0x4000 || base>0x03f00000 || OMAR(0x1ac14b8)!=base) return;
    rows[0][1]=get_ms_clock();
    rows[1][0]=table; rows[1][1]=cookie; rows[1][2]=root;
    for (unsigned i=0;i<3;i++) rows[2][i]=READ_WORD(0xf204+4*i);
    rows[3][0]=READ_WORD(0xf210);
    rows[3][1]=READ_WORD(0xf214);
    rows[3][2]=READ_WORD(0xf200);
    if (!scan(table,cookie,1,rows[4]) || !scan(table,cookie,3,rows[5])) return;
    for (unsigned i=0;i<3;i++) {
        rows[6][i]=OMAR(base+0x5964+4*i);
        rows[7][i]=READ_WORD(0x4c250+4*i);
    }
    if (!scan(table,cookie,1,rows[8]) || !scan(table,cookie,3,rows[9])) return;
    for (unsigned i=0;i<3;i++) {
        rows[10][i]=OMAR(base+0x5964+4*i);
        rows[11][i]=READ_WORD(0xf204+4*i);
    }
    rows[0][2]=get_ms_clock();
    rows[0][0]=idle() && OMAR(0x1ac14c4)==table && OMAR(0x1ac14bc)==cookie &&
        READ_WORD(0x9fe8)==root && OMAR(0x1ac14b8)==base &&
        READ_WORD(0xf210)==rows[3][0];
}
void rawprobe_run(uint32_t out[4])
{
    memset(out,0,4*sizeof(*out));
    if (cursor>=ROWS*SAMPLES) return;
    if (!(cursor%ROWS)) snapshot();
    out[0]=0x4f4c0000 | cursor;
    memcpy(out+1,rows[cursor%ROWS],12);
    ++cursor;
}
