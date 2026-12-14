/* Sparse VFAT projection. Directory and file extents are immutable.
 * Only the RAM scratch area and menu preference have writable payloads. */
#include "../usbstor/msc/bot.h"
static volatile uint32_t disk_written,disk_verified;
#define CFS_BYTES (3648u*774u)
#define CFS_SECTORS ((CFS_BYTES+511)/512)
#define CFS_EOF 0x0fffffffu
static void cfs_entry(uint8_t *e,const char *name,unsigned attr,unsigned first,unsigned n)
{
    memcpy(e,name,11);e[11]=attr;e[12]=24;
    e[24]=33;e[25]=92; /* 2026-01-01, fixed snapshot epoch */
    e[26]=first;e[27]=first>>8;
    for(unsigned i=0;i<4;i++)e[28+i]=n>>(8*i);
}
#include "card_tree.h"
struct cfs {
    struct card_tree t;
    uint8_t header[32*512],vol[14][32768];
    unsigned fat1,sequence;
};
typedef char cfs_fits[(sizeof(struct cfs)<=2880*512)?1:-1];
#ifdef CFS_TEST
static int cfs_capture(uint8_t *);
static unsigned cfs_ticks(void);
#else
extern int GetMemoryInformation(int *,int *);
static int cfs_capture(uint8_t *);
static unsigned cfs_ticks(void){return get_ms_clock();}
#endif
static int sensor_read(void *ctx,uint32_t pos,uint8_t *dst,uint32_t n)
{
    struct cfs *v=ctx;
    if(!v->t.frame || pos>=CFS_SECTORS || n>CFS_SECTORS-pos || !n)return 0;
    if(!pos || !v->sequence)
    {
        if(!cfs_capture(v->t.frame))return 0;
        v->sequence++;
    }
    unsigned bytes=n*512,available=CFS_BYTES-pos*512;
    if(bytes>available)memset(dst+available,0,bytes-available);
    memcpy(dst,v->t.frame+pos*512,bytes<available?bytes:available);
    return 1;
}
static void cfs_sample(struct cfs *v,unsigned c)
{
    char *p=(char*)v->vol[c-2];
    unsigned now=cfs_ticks();
    int total=0,avail=0;
#ifdef CFS_TEST
    unsigned battery=5,asserts=0,iso=80,shutter=0,aperture=0;
    total=32768;avail=12345;
#else
    unsigned battery=battery_level_bars,asserts=assert_count,iso=lens_info.iso;
    unsigned shutter=lens_info.shutter,aperture=lens_info.aperture;
    if(c==9)GetMemoryInformation(&total,&avail);
#endif
    memset(p,0,512);
    if(c==8)snprintf(p,256,"%u ms",now);
    if(c==9)snprintf(p,256,"Pool: Canon AllocateMemory\nTotalBytes: %d\nFreeBytes: %d",total,avail);
    if(c==10)snprintf(p,256,"battery_bars=%u\nasserts=%u\nentries_skipped=%u\nframes=%u",battery,asserts,v->t.cut,v->sequence);
    if(c==11)snprintf(p,256,"iso_code=%u\nshutter_code=%u\naperture_code=%u\nframe_bytes=%u\npitch=%u\nrows=%u",
        iso,shutter,aperture,v->t.frame?CFS_BYTES:0,v->t.frame?3648:0,v->t.frame?774:0);
    unsigned used=strlen(p);
    memset(p+used,' ',255-used);p[255]='\n';
}
static unsigned cfs_link(struct cfs *v,unsigned c)
{
    if(c==0)return 0x0ffffff8;
    if(c==1)return v->fat1;
    if(c<TREE_BASE)return c==14?15:CFS_EOF;
    if(c>=v->t.limit)return 0;
    if(v->t.frame && c<TREE_BASE+(CFS_BYTES+32767)/32768)
        return c+1==TREE_BASE+(CFS_BYTES+32767)/32768?CFS_EOF:c+1;
    struct card_node *x=tree_find(&v->t,c);
    return x && c+1<x->first+x->span?c+1:CFS_EOF;
}
static int cfs_read(void *ctx,uint32_t pos,uint8_t *p,uint32_t n)
{
    struct cfs *v=ctx;
    struct card_tree *t=&v->t;
    memset(p,0,n*512);
    while(n)
    {
        unsigned part=1;
        if(pos<32)memcpy(p,v->header+pos*512,512);
        else if(pos<t->data)
        {
            unsigned first=((pos-32)%t->fat)*128;
            for(unsigned i=0;i<128;i++)tree_le(p+4*i,cfs_link(v,first+i));
        }
        else {
            unsigned c=2+(pos-t->data)/64,sector=(pos-t->data)%64;
            part=64-sector;if(part>n)part=n;
            if(c<TREE_BASE)
            {
                if(!sector && c>=8 && c<=11)cfs_sample(v,c);
                memcpy(p,v->vol[c-2]+sector*512,part*512);
            }
            else if(t->frame && c<TREE_BASE+(CFS_BYTES+32767)/32768)
            {
                unsigned start=(c-TREE_BASE)*64+sector;
                if(start<CFS_SECTORS && !sensor_read(v,start,p,
                   part>CFS_SECTORS-start?CFS_SECTORS-start:part))return 0;
            }
            else if(c<t->limit)
            {
                struct card_node *x=tree_find(t,c);
                if(!x || c<x->first)return 0;
                uint32_t off=(c-x->first)*32768u+sector*512;
                if(x->dir)tree_dir(t,x,off,p,part*512);
                else if(off<x->size && !tree_fetch(x->path,p,off,
                     x->size-off<part*512?x->size-off:part*512))return 0;
            }
        }
        n-=part;pos+=part;p+=part*512;
    }
    return 1;
}
static int cfs_write(void *ctx,uint32_t pos,const uint8_t *p,uint32_t n)
{
    struct cfs *v=ctx;
    for(;n;n--,pos++,p+=512)
    {
        uint8_t *dst=NULL;
        if(pos==1 || pos==7)dst=v->header+pos*512;
        else if(pos==0 || pos==6)
        {
            dst=v->header+pos*512;
            if(memcmp(p,dst,65)||memcmp(p+66,dst+66,446))return 0;
        }
        else if(pos==32 || pos==32+v->t.fat)
        {
            uint8_t tmp[512];
            cfs_read(v,pos,tmp,1);
            if(memcmp(tmp,p,4)||memcmp(tmp+8,p+8,504))return 0;
            v->fat1=((unsigned)p[7]&12)<<24|0x03ffffffu;
            tree_le(tmp+4,v->fat1);
            if(memcmp(tmp,p,512))return 0;
            disk_written++;disk_verified++;continue;
        }
        else if(pos>=v->t.data)
        {
            unsigned c=2+(pos-v->t.data)/64,s=(pos-v->t.data)%64;
            if(c==14 || c==15 || (c==12 && !s))dst=v->vol[c-2]+s*512;
            /* Even reads can cause Linux to write VFAT access times.
             * Validate the whole directory sector. No metadata is sent to FIO. */
            struct card_node *x=c>=TREE_BASE && c<v->t.limit?tree_find(&v->t,c):NULL;
            if((c>=2 && c<=6) || (x && x->dir && c>=x->first))
            {
                uint8_t expected[512];
                if(!cfs_read(v,pos,expected,1))return 0;
                for(unsigned off=0;off<512;off+=32)
                {
                    uint8_t *e=expected+off;
                    if(e[0] && e[11]!=15 && !(e[11]&8))
                    {
                        memcpy(e+13,p+off+13,7);memcpy(e+22,p+off+22,4);
                        e[11]=(e[11]&~32)|(p[off+11]&32);
                    }
                }
                if(memcmp(expected,p,512))return 0;
                if(c<=6)memcpy(v->vol[c-2]+s*512,p,512);
                disk_written++;disk_verified++;continue;
            }
        }
        if(!dst)return 0;
        memcpy(dst,p,512);disk_written++;
        if(memcmp(dst,p,512))return 0;
        disk_verified++;
    }
    return 1;
}
static int cfs_flush(void *ctx){return ctx && disk_written==disk_verified;}
static int cfs_next(uint8_t *image)
{
    struct cfs *v=(void*)image;
    uint8_t *p=v->vol[10];
    return p[0]>='0' && p[0]<='5' && p[1]=='\n'?p[0]-'0':-1;
}
static int cfs_open(struct bot *b,uint8_t *image,uint8_t *frame)
{
    struct cfs *v=(void*)image;
    memset(v,0,sizeof(*v));
    struct card_tree *t=&v->t;
    if(!tree_build(t,frame))return 0;
    unsigned clusters=t->limit-2;
    if(clusters<65536)clusters=65536;
    t->fat=(clusters+129)/128;
    t->data=32+t->fat*2;
    unsigned sectors=t->data+clusters*64;
    uint8_t *p=v->header;
    memcpy(p,"\xeb\x58\x90" "MSWIN4.1",11);
    p[12]=2;p[13]=64;p[14]=32;p[16]=2;p[21]=248;p[24]=63;p[26]=255;
    tree_le(p+32,sectors);tree_le(p+36,t->fat);p[44]=2;p[48]=1;p[50]=6;
    p[64]=128;p[66]=41;tree_le(p+67,cfs_ticks());
    memcpy(p+71,"CAMERA_FS  FAT32   ",19);p[510]=85;p[511]=170;
    tree_le(p+512,0x41615252);tree_le(p+996,0x61417272);
    tree_le(p+1000,clusters+2-t->limit);tree_le(p+1004,0xffffffff);
    p[1022]=85;p[1023]=170;
    memcpy(p+3072,p,1024);v->fat1=CFS_EOF;
    uint8_t *root=v->vol[0];
    cfs_entry(root,"CAMERA_FS  ",8,0,0);root[12]=0;
    const char *dirs[]={"DEV        ","PROC       ","SYS        ","MNT        "};
    for(unsigned i=0;i<4;i++)
    {
        cfs_entry(root+32*(i+1),dirs[i],16,3+i,0);
        cfs_entry(v->vol[1+i],".          ",16,3+i,0);
        cfs_entry(v->vol[1+i]+32,"..         ",16,0,0);
    }
    strcpy((char*)v->vol[5],"Real card files under mnt are read only. Choose File storage to edit SD.\r\n"
        "Directory names and sizes refresh on connect. Data is read on demand.\r\n"
        "dev/mem is 64 KiB private scratch. sys/next accepts 0-5 plus LF in place.\r\n"
        "In 1080p25 movie Live View, read LUN 1 directly from sector zero for a new frame.\r\n"
        "One reader at a time. Host file caches can retain old data. See sys/sensor.\r\n");
    cfs_entry(root+160,"README  TXT",33,7,strlen((char*)v->vol[5]));
    cfs_entry(v->vol[1]+64,"MEM        ",32,14,65536);
    if(frame)cfs_entry(v->vol[1]+96,"SENSOR     ",33,TREE_BASE,CFS_BYTES);
    cfs_entry(v->vol[2]+64,"UPTIME     ",33,8,256);
    cfs_entry(v->vol[2]+96,"MEMINFO    ",33,9,256);
    strcpy((char*)v->vol[11],"Canon EOS 5D Mark IV / ARM Cortex-R / firmware 1.3.3 / DryOS\n");
    cfs_entry(v->vol[2]+128,"CPUINFO    ",33,13,strlen((char*)v->vol[11]));
    cfs_entry(v->vol[3]+64,"STATUS     ",33,10,256);
    cfs_entry(v->vol[3]+96,"SENSOR     ",33,11,256);
    cfs_entry(v->vol[3]+128,"NEXT       ",32,12,2);
    memcpy(v->vol[10],"5\n",2);
    unsigned idx=2;
    for(unsigned i=0;i<2;i++)if(t->node[i].size)
    {
        uint8_t *e=v->vol[4]+32*idx++;
        cfs_entry(e,i?"CF         ":"SD         ",17,0,0);
        tree_ref(e,t->node[i].first);
    }
    struct bot_medium m={v,sectors,cfs_read,cfs_write,cfs_flush};
    return bot_init(b,&m);
}
