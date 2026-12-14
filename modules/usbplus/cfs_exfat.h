/* Exclusive exFAT volume, with a volatile parent above its real root.
 * Preserve cluster numbering. The host sees a reserved run of free
 * clusters for the virtual directories. Neither that run nor its FAT
 * links, allocation bits or virtual boot geometry go to the card. */
struct ex_view {
    uint8_t boot[12288],fat_orig[512],root_orig[512],tmp[512];
    struct bot_medium real;
    struct cfs *fs;
    unsigned start,length,spc,fat,heap,count,root,bitmap,run,bitmap_sector,fat_sector;
    unsigned root_sector,root_entries,bitmap_bytes,upcase,root_count;
    unsigned roots[512];
};
typedef char ex_fit[sizeof(struct ex_view)+256<65536?1:-1];
#define EX_RUN 16u
static unsigned ex_get(const uint8_t *p)
{
    return p[0]|p[1]<<8|p[2]<<16|(uint32_t)p[3]<<24;
}
static unsigned ex_sector(struct ex_view *e,unsigned c){return e->heap+(c-2)*e->spc;}
static int ex_real(struct ex_view *e,unsigned s,uint8_t *p,unsigned n)
{
    return s<e->length && n<=e->length-s && e->real.read(e->real.opaque,e->start+s,p,n);
}
static int ex_store(struct ex_view *e,unsigned s,const uint8_t *p,unsigned n)
{
    return s<e->length && n<=e->length-s && e->real.write(e->real.opaque,e->start+s,p,n);
}
static unsigned ex_sum(const uint8_t *p)
{
    uint32_t sum=0;
    for(unsigned i=0;i<11*512;i++)if(i!=106 && i!=107 && i!=112)
        sum=((sum>>1)|(sum<<31))+p[i];
    return sum;
}
static unsigned ex_hash(unsigned sum,unsigned byte)
{
    return (((sum>>1)|((sum&1)<<15))+byte)&65535;
}
static void ex_item(uint8_t *p,const char *name,unsigned attr,unsigned cluster,unsigned size,int chain)
{
    p[0]=0x85;p[1]=2;p[4]=attr;p[10]=p[14]=p[18]=33;p[11]=p[15]=p[19]=92;
    p[32]=0xc0;p[33]=chain?1:3;p[35]=strlen(name);
    tree_le(p+40,size);tree_le(p+52,cluster);tree_le(p+56,size);
    p[64]=0xc1;
    unsigned sum=0;
    for(unsigned i=0;name[i];i++)
    {
        unsigned ch=name[i];
        p[66+2*i]=ch;
        if(ch>='a' && ch<='z')ch-=32;
        sum=ex_hash(ex_hash(sum,ch),0);
    }
    p[36]=sum;p[37]=sum>>8;
    sum=0;
    for(unsigned i=0;i<96;i++)if(i!=2 && i!=3)sum=ex_hash(sum,p[i]);
    p[2]=sum;p[3]=sum>>8;
}
static int ex_flush(void *ctx)
{
    struct ex_view *e=ctx;
    return e->real.flush(e->real.opaque);
}
static unsigned ex_part(struct ex_view *e,unsigned s,unsigned n)
{
    unsigned lo=ex_sector(e,e->run),hi=lo+EX_RUN*e->spc;
    if(s<24)return 1;
    if(s>=lo && s<hi)
    {
        unsigned left=e->spc-(s-lo)%e->spc;
        return n<left?n:left;
    }
    unsigned points[]={lo,e->fat_sector,e->bitmap_sector,e->root_sector};
    for(unsigned i=0;i<4;i++)
    {
        if(s==points[i])return 1;
        if(s<points[i] && points[i]-s<n)n=points[i]-s;
    }
    return n;
}
static int ex_read(void *ctx,uint32_t s,uint8_t *p,uint32_t n)
{
    struct ex_view *e=ctx;
    if(!n || s>=e->length || n>e->length-s)return 0;
    unsigned lo=ex_sector(e,e->run);
    while(n)
    {
        unsigned part=ex_part(e,s,n);
        if(s<24)memcpy(p,e->boot+s*512,512);
        else if(s>=lo && s<lo+EX_RUN*e->spc)
        {
            unsigned i=(s-lo)/e->spc,off=(s-lo)%e->spc;
            if(i>=6 && i<=9 && !off)cfs_sample(e->fs,i+2);
            memset(p,0,part*512);
            unsigned base=i>=12?(i-12)*e->spc+off:off;
            unsigned max=i>=12?128:64;
            if(base<max)
            {
                unsigned k=part<max-base?part:max-base;
                memcpy(p,(uint8_t*)e->fs->vol+((i>=12?12:i)*64+base)*512,k*512);
            }
        }
        else
        {
            if(!ex_real(e,s,p,part))return 0;
            if(s==e->fat_sector)tree_le(p+(e->run%128)*4,0xffffffff);
            if(s==e->bitmap_sector)memset(p+((e->run-2)%4096)/8,255,EX_RUN/8);
        }
        p+=512*part;s+=part;n-=part;
    }
    return 1;
}
/* Only timestamp, checksum and archive-bit changes to virtual entries.
 * The real root's chain can grow. Its size is recomputed next time. */
static int ex_dir_update(struct ex_view *e,unsigned i,const uint8_t *p)
{
    uint8_t *old=e->fs->vol[i];
    for(unsigned j=0;j<512;j++)
    {
        if(old[j]==p[j])continue;
        unsigned start=i?0:96;
        if(j<start)return 0;
        unsigned off=(j-start)%96;
        if(old[j-off]!=0x85)return 0;
        if(off==2 || off==3 || (off>=8 && off<26) ||
           (off==4 && (old[j]^p[j])==32))continue;
        if(i==4 && ((off>=40 && off<44) || (off>=56 && off<60)))continue;
        return 0;
    }
    memcpy(old,p,512);return 1;
}
/* The root and exFAT system clusters are never freeable through the
 * synthetic parent. Validate a whole request before forwarding any data. */
static int ex_protected(struct ex_view *e,unsigned s,const uint8_t *p,unsigned n)
{
    unsigned up=ex_sector(e,e->upcase);
    if(s<up+e->spc && s+n>up)return 0;
    unsigned bmp=ex_sector(e,e->bitmap);
    for(unsigned i=0;i<2+e->root_count;i++)
    {
        unsigned c=i==0?e->bitmap:i==1?e->upcase:e->roots[i-2];
        unsigned sector=bmp+(c-2)/4096;
        if(sector>=s && sector-s<n &&
           !(p[(sector-s)*512+((c-2)%4096)/8]&(1u<<((c-2)%8))))return 0;
        sector=e->fat+c/128;
        if(sector>=s && sector-s<n)
        {
            unsigned link=ex_get(p+(sector-s)*512+4*(c%128));
            if(link<0xfffffff8 && (link<2 || link-2>=e->count ||
               (link>=e->run && link<e->run+EX_RUN)))return 0;
        }
    }
    return 1;
}
static int ex_write(void *ctx,uint32_t s,const uint8_t *p,uint32_t n)
{
    struct ex_view *e=ctx;
    if(!n || s>=e->length || n>e->length-s)return 0;
    if(!ex_protected(e,s,p,n))return 0;
    unsigned lo=ex_sector(e,e->run);
    while(n)
    {
        unsigned part=ex_part(e,s,n);
        if(s<24)
        {
            uint8_t *boot=e->boot+s*512;
            if(s!=0 || memcmp(p,boot,106) || ((p[106]^boot[106])&~2) ||
                memcmp(p+107,boot+107,5) || memcmp(p+113,boot+113,399))return 0;
            /* Carry only the exFAT dirty flag across the boundary. */
            if(!ex_real(e,0,e->tmp,1))return 0;
            e->tmp[106]=(e->tmp[106]&~2)|(p[106]&2);
            if(!ex_store(e,0,e->tmp,1))return 0;
            boot[106]=p[106];boot[112]=p[112];
        }
        else if(s>=lo && s<lo+EX_RUN*e->spc)
        {
            unsigned i=(s-lo)/e->spc,off=(s-lo)%e->spc;
            if(i<5 && !off && part==1)
            {
                if(!ex_dir_update(e,i,p))return 0;
            }
            else if(i==10 && !off && part==1)memcpy(e->fs->vol[10],p,512);
            else if(i>=12 && (i-12)*e->spc+off+part<=128)
                memcpy((uint8_t*)e->fs->vol+((i-12)*e->spc+off+12*64)*512,p,part*512);
            else return 0;
        }
        else if(s==e->bitmap_sector || s==e->fat_sector)
        {
            memcpy(e->tmp,p,512);
            if(s==e->bitmap_sector)
            {
                unsigned k=((e->run-2)%4096)/8;
                if(p[k]!=255 || p[k+1]!=255)return 0;
                e->tmp[k]=e->tmp[k+1]=0;
            }
            else
            {
                unsigned k=(e->run%128)*4;
                if(ex_get(p+k)!=0xffffffff || memcmp(p+k+4,e->fat_orig+k+4,4*(EX_RUN-1)))return 0;
                memcpy(e->tmp+k,e->fat_orig+k,EX_RUN*4);
            }
            if(!ex_store(e,s,e->tmp,1))return 0;
        }
        else
        {
            if(s<e->fat || (s==e->root_sector && memcmp(p,e->root_orig,e->root_entries)))return 0;
            if(!ex_store(e,s,p,part))return 0;
        }
        p+=512*part;s+=part;n-=part;
    }
    return 1;
}
static int ex_open(struct bot *b,struct cfs *fs,unsigned start)
{
    memset(fs,0,sizeof(*fs));
    struct ex_view *e=(void*)(((uintptr_t)fs->t.node+63u)&~(uintptr_t)63u);
    e->real=b->media;e->fs=fs;e->start=start;
    if(!e->real.write || start>=e->real.sectors)return 0;
    e->length=e->real.sectors-start;
    uint8_t *p=e->boot;
    if(!ex_real(e,0,p,24) || memcmp(p+3,"EXFAT   ",8) || p[510]!=85 || p[511]!=170 ||
       p[108]!=9 || p[109]<6 || p[109]>10 || p[110]!=1 || p[106] || p[107] ||
       ex_get(p+76) || ex_get(p+72)>e->length || ex_get(p+72)<32)return 0;
    e->length=ex_get(p+72);e->spc=1u<<p[109];e->fat=ex_get(p+80);
    e->heap=ex_get(p+88);e->count=ex_get(p+92);e->root=ex_get(p+96);
    if(e->fat<24 || e->fat>=e->heap || e->heap>=e->length || e->count<128 ||
       e->count>(e->length-e->heap)/e->spc || ex_get(p+84)>(e->heap-e->fat) ||
       ex_get(p+84)<(e->count+129)/128 || e->root<2 || e->root-2>=e->count)return 0;
    for(unsigned i=0;i<2;i++)
    {
        uint8_t *boot=p+i*6144;
        if(memcmp(boot,p,106) || memcmp(boot+108,p+108,4))return 0;
        unsigned checksum=ex_sum(boot);
        for(unsigned j=5632;j<6144;j+=4)if(ex_get(boot+j)!=checksum)return 0;
    }
    e->root_sector=ex_sector(e,e->root);
    if(!ex_real(e,e->root_sector,e->root_orig,1))return 0;
    uint8_t *r=fs->vol[0];
    r[0]=0x83;r[1]=9;
    for(unsigned i=0;i<9;i++)r[2+2*i]="CAMERA_FS"[i];
    unsigned upcase=0;
    for(unsigned j=0;j<512;j+=32)
    {
        uint8_t *item=e->root_orig+j;
        if(item[0]==0x81 && !item[1])
        {
            e->bitmap=ex_get(item+20);
            e->bitmap_bytes=ex_get(item+24);
            if(ex_get(item+28))return 0;
            memcpy(r+32,item,32);
        }
        else if(item[0]==0x82){upcase=ex_get(item+20);memcpy(r+64,item,32);}
        else if(item[0]!=0x83 && item[0]!=0x20)break;
        e->root_entries=j+32;
    }
    if(upcase<2 || upcase-2>=e->count || e->bitmap<2 || e->bitmap-2>=e->count ||
       e->bitmap_bytes!=(e->count+7)/8)return 0;
    e->upcase=upcase;
    /* Verify a contiguous allocation bitmap before using linear offsets. */
    unsigned bitmap_clusters=1+(e->bitmap_bytes-1)/(512*e->spc);
    if(bitmap_clusters>256 || bitmap_clusters>e->count-(e->bitmap-2))return 0;
    for(unsigned i=0;i<bitmap_clusters;i++)
    {
        unsigned c=e->bitmap+i;
        if(!ex_real(e,e->fat+c/128,e->tmp,1))return 0;
        unsigned next=ex_get(e->tmp+4*(c%128));
        if(i+1<bitmap_clusters?next!=c+1:next<0xfffffff8)return 0;
    }
    unsigned nroot=0;
    for(unsigned c=e->root;c<0xfffffff8;)
    {
        if(c<2 || c-2>=e->count || ++nroot>512 ||
           !ex_real(e,e->fat+c/128,e->tmp,1))return 0;
        e->roots[e->root_count++]=c;
        c=ex_get(e->tmp+4*(c%128));
    }
    /* Prefer the far end, away from normal first-fit allocations.
     * Search only complete bitmap bytes, within one bitmap and FAT
     * sector, and leave any partial final byte untouched. */
    unsigned bytes=e->count/8;
    for(unsigned end=bytes;end && !e->run;)
    {
        unsigned j=(end-1)&~511u;
        e->bitmap_sector=ex_sector(e,e->bitmap)+j/512;
        if(!ex_real(e,e->bitmap_sector,e->tmp,1))return 0;
        for(unsigned left=(end-j)&~1u;left>=2;left-=2)
        {
            unsigned k=left-2,c=2+(j+k)*8;
            if(c%128+EX_RUN>128)continue;
            if(!e->tmp[k] && !e->tmp[k+1]){e->run=c;break;}
        }
        end=j;
    }
    if(!e->run || (e->root>=e->run && e->root<e->run+EX_RUN) ||
       (e->bitmap+bitmap_clusters>e->run && e->bitmap<e->run+EX_RUN) ||
       (upcase>=e->run && upcase<e->run+EX_RUN))return 0;
    for(unsigned i=0;i<nroot;i++)
        if(e->roots[i]>=e->run && e->roots[i]<e->run+EX_RUN)return 0;
    unsigned a=e->run,sz=e->spc*512;
    e->fat_sector=e->fat+a/128;
    if(!ex_real(e,e->fat_sector,e->fat_orig,1))return 0;
    for(unsigned i=0;i<2;i++)
    {
        uint8_t *boot=p+6144*i;
        tree_le(boot+64,0);tree_le(boot+68,0);
        tree_le(boot+96,a);tree_le(boot+100,ex_get(boot+100)^0x43465331u);
        unsigned checksum=ex_sum(boot);
        for(unsigned j=5632;j<6144;j+=4)tree_le(boot+j,checksum);
    }
    ex_item(r+96,"dev",17,a+1,sz,0);
    ex_item(r+192,"proc",17,a+2,sz,0);
    ex_item(r+288,"sys",17,a+3,sz,0);
    ex_item(r+384,"mnt",17,a+4,sz,0);
    ex_item(fs->vol[1],"mem",32,a+12,65536,0);
    ex_item(fs->vol[2],"uptime",33,a+6,256,0);
    ex_item(fs->vol[2]+96,"meminfo",33,a+7,256,0);
    strcpy((char*)fs->vol[11],"Canon EOS 5D Mark IV / ARM Cortex-R / firmware 1.3.3 / DryOS\n");
    ex_item(fs->vol[2]+192,"cpuinfo",33,a+11,strlen((char*)fs->vol[11]),0);
    ex_item(fs->vol[3],"status",33,a+8,256,0);
    ex_item(fs->vol[3]+96,"sensor",33,a+9,256,0);
    ex_item(fs->vol[3]+192,"next",32,a+10,2,0);
    memcpy(fs->vol[10],"5\n",2);
    ex_item(fs->vol[4],"sd",16,e->root,nroot*sz,1);
    struct bot_medium m={e,e->length,ex_read,ex_write,ex_flush};
    return bot_init(b,&m);
}
