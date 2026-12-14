/* Exercise the same sector mapping with a sparse private mkfs.exfat
 * image. A memory overlay intercepts every write. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "../../usbstor/msc/bot.c"
#include "cfs_mock.h"
#include "../cfs_exfat.h"
#define FIRST 65536
static uint32_t sectors,expected,stores,bmp_start,bmp_end;
static uint8_t sector[512],saved[512],actual[512];
static int rd(void *f,uint32_t s,uint8_t *p,uint32_t n)
{
    assert(s>=FIRST && s<sectors && n<=sectors-s);
    if(bmp_start && s>=bmp_start && s<bmp_end)
    {
        memset(p,0x55,n*512);
        return 1;
    }
    return !fseek(f,(long)(s-FIRST)*512,SEEK_SET) && fread(p,512,n,f)==n;
}
static int wr(void *f,uint32_t s,const uint8_t *p,uint32_t n)
{
    (void)f;assert(s==expected+FIRST && n==1);
    memcpy(actual,p,512);stores++;return 1;
}
static int sync_mock(void *ctx){return !!ctx;}
int main(int argc,char **argv)
{
    (void)cfs_open;(void)cfs_next;(void)pixels;
    assert(argc==2);
    FILE *f=fopen(argv[1],"rb");assert(f);
    assert(!fseek(f,0,SEEK_END));
    sectors=FIRST+ftell(f)/512;
    struct bot_medium m={f,sectors,rd,wr,sync_mock};
    struct bot b;
    assert(bot_init(&b,&m));
    assert(ex_open(&b,(struct cfs *)(void*)test_volume,FIRST));
    struct ex_view *e=b.media.opaque;
    uint32_t protected[]={0,e->fat_sector,e->bitmap_sector,e->root_sector};
    for(unsigned i=0;i<4;i++)
    {
        expected=protected[i];
        assert(rd(f,expected+FIRST,saved,1) && ex_read(e,expected,sector,1));
        assert(ex_write(e,expected,sector,1) && !memcmp(actual,saved,512));
        unsigned k=i==0?96:i==1?4*(e->run%128):i==2?((e->run-2)%4096)/8:0;
        sector[k]^=1;
        assert(!ex_write(e,expected,sector,1));
    }
    assert(stores==4);
    assert(!ex_write(e,e->length-1,sector,2) && !ex_write(e,0xffffffff,sector,1));
    assert(!ex_write(e,ex_sector(e,e->upcase),sector,1));
    assert(!ex_write(e,ex_sector(e,e->run),sector,1));
    assert(ex_read(e,ex_sector(e,e->run+4),sector,1));
    assert(ex_get(sector+52)==e->root && sector[66]=='s' && sector[68]=='d');
    assert(stores==4);
    printf("Protected sector translations passed: %u sectors, %u clusters, root %u, virtual %u\n",sectors,e->count,e->root,e->run);
    bmp_start=FIRST+ex_sector(e,e->bitmap);bmp_end=bmp_start+(e->bitmap_bytes+511)/512;
    assert(bot_init(&b,&m));
    assert(!ex_open(&b,(struct cfs *)(void*)test_volume,FIRST));
    assert(stores==4 && !fclose(f));
    puts("Fragmented free space refused before any writes");
}
