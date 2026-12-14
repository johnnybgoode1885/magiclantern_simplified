#include <stdio.h>
#include <assert.h>
#include "../wide14.h"
int main(void)
{
    struct m2_tile t[2];
    unsigned cap=M2_ROWS*M2_PITCH;
    assert(!m2_layout(0x40000001,cap,M2_PITCH,M2_ROWS,t));
    assert(!m2_layout(0x40000000,cap-1,M2_PITCH,M2_ROWS,t));
    assert(!m2_layout(0x40000000,cap,M2_PITCH-4,M2_ROWS,t));
    assert(!m2_layout(0x40000000,cap,M2_PITCH,2214,t));
    assert(!m2_layout(UINTPTR_MAX-15,cap,M2_PITCH,M2_ROWS,t));
    assert(m2_layout(0x40000000,cap,M2_PITCH,M2_ROWS,t));
    assert(t[0].offset+t[0].row_bytes==t[1].offset);
    assert(t[0].row_bytes+t[1].row_bytes==M2_PACKED);
    for(int i=0;i<2;i++)
        printf("%u %u %u\n",t[i].offset,t[i].width,t[i].row_bytes);
}
