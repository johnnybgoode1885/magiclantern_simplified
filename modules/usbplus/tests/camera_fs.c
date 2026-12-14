#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "../../usbstor/msc/bot.c"
#include "cfs_mock.h"
int main(void)
{
    struct bot b;
    struct cfs *v=(void*)test_volume;
    assert(cfs_open(&b,test_volume,pixels) && cfs_next(test_volume)==5);
    uint8_t buf[1024];
    assert(v->t.node[0].first && !v->t.node[1].size);
    assert(sensor_read(v,0,buf,1) && buf[0]==1);
    assert(sensor_read(v,CFS_SECTORS-1,buf,1) && buf[383]==1 && !buf[384]);
    assert(sensor_read(v,0,buf,1) && buf[0]==2);
    assert(!sensor_read(v,CFS_SECTORS,buf,1));
    assert(!cfs_write(v,v->t.data+(v->t.node[3].first-2)*64,buf,1));
    for(unsigned i=0;i<256;i++)
    {
        v->vol[10][0]=i;
        assert(cfs_next(test_volume)==(i>='0' && i<='5'?(int)i-'0':-1));
    }
    assert(cfs_open(&b,test_volume,NULL));
    assert(!v->vol[1][96] && !sensor_read(v,0,buf,1));
    unsigned last=v->t.data+(v->t.limit-2)*64-1;
    assert(cfs_read(v,last,buf,1) && !buf[511]);
    assert(tree_find(&v->t,v->t.limit-1)==v->t.node+6);
    puts("Camera FS sensor refresh, padding, absent CF, end of 4GiB-1 file, preference and write guards passed");
}
