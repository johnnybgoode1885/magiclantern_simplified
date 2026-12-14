/* Directory inventory is frozen before re-enumeration. All FIO paths come
 * from that inventory, never from mutable USB directory entries. */
#define TREE_MAX 6000
#define TREE_CLUSTER 32768u
#define TREE_BASE 16u
struct card_node {
    char path[128];
    uint32_t size,first,span,slot,parent;
    unsigned short begin,end;
    uint8_t dir,name;
};
struct card_tree {
    unsigned count,limit,fat,data,cut;
    uint8_t *frame;
    struct card_node node[TREE_MAX];
};
static void tree_le(uint8_t *p,unsigned x)
{
    for(unsigned i=0;i<4;i++)p[i]=x>>(8*i);
}
static void tree_ref(uint8_t *p,unsigned n)
{
    p[26]=n;p[27]=n>>8;p[20]=n>>16;p[21]=n>>24;
}
static void tree_add(struct card_tree *t,struct card_node *parent,const char *name,unsigned size,int dir)
{
    unsigned n=strlen(name),k=strlen(parent->path);
    if(!n || !strcmp(name,".") || !strcmp(name,".."))return;
    if(k && parent->path[k-1]!='/')k++;
    if(k+n>=128 || t->count==TREE_MAX || name[n-1]==' ' || name[n-1]=='.')
    {t->cut++;return;}
    for(unsigned i=0;i<n;i++)
        if((unsigned char)name[i]<32 || (unsigned char)name[i]>126 ||
            name[i]=='/' || name[i]=='\\' || name[i]==':'){t->cut++;return;}
    struct card_node *x=t->node+t->count++;
    strcpy(x->path,parent->path);
    x->path[k-1]='/';
    strcpy(x->path+k,name);
    x->name=k;x->size=dir?64:size;x->dir=dir;x->slot=parent->size/32;
    parent->size+=32*(1+(n+12)/13);
}
#ifdef CFS_TEST
static int tree_scan(struct card_tree *,struct card_node *);
static int tree_fetch(const char *,uint8_t *,uint32_t,unsigned);
#else
static int tree_scan(struct card_tree *t,struct card_node *x)
{
    struct fio_file *f=alloc_fio_file();
    if(!f)return 0;
    struct fio_dirent *d=FIO_FindFirstEx(x->path,f);
    if(IS_ERROR(d)){free(f);return 0;}
    unsigned seen=0;
    do {
        if(usb_disconnect_pending || ml_shutdown_requested || RECORDING ||
           ++seen>TREE_MAX || t->count==TREE_MAX){t->cut++;break;}
        struct file_info info=convert_fio_file_info(f);
        if(info.name[sizeof(info.name)-1])
        {t->cut++;continue;}
        unsigned before=t->count;
        tree_add(t,x,info.name,info.size,!!(info.mode&ATTR_DIRECTORY));
        if(t->count>before && !t->node[before].dir)
        {
            /* Only the name offset is confirmed on this FIO layout. */
            uint32_t bytes=0;
            if(FIO_GetFileSize(t->node[before].path,&bytes))
            {
                x->size=t->node[before].slot*32;
                memset(t->node+before,0,sizeof(*x));
                t->count=before;t->cut++;
            }
            else t->node[before].size=bytes;
        }
    }while(!FIO_FindNextEx(d,f));
    FIO_FindClose(d);free(f);return 1;
}
static int tree_fetch(const char *path,uint8_t *p,uint32_t offset,unsigned n)
{
    FILE *f=FIO_OpenFile(path,O_RDONLY|O_SYNC);
    if(!f)return 0;
    int ok=(!offset || FIO_SeekSkipFile(f,offset,SEEK_SET)==(int64_t)offset) &&
        FIO_ReadFile(f,p,n)==(int)n;
    FIO_CloseFile(f);return ok;
}
#endif
static int tree_build(struct card_tree *t,uint8_t *frame)
{
    memset(t,0,sizeof(*t));t->frame=frame;
    t->limit=TREE_BASE+(frame?(CFS_BYTES+TREE_CLUSTER-1)/TREE_CLUSTER:0);
    t->count=2;
    for(unsigned i=0;i<t->count;i++)
    {
        struct card_node *x=t->node+i;
        if(i<2){strcpy(x->path,i?"A:/":"B:/");x->size=64;x->dir=1;}
        if(x->dir)
        {
#ifndef CFS_TEST
            if(usb_disconnect_pending || ml_shutdown_requested || RECORDING)return 0;
#endif
            x->begin=t->count;
            if(!tree_scan(t,x))
            {
                if(i<2){x->size=0;x->first=t->limit;continue;}
                t->cut++;
            }
            x->end=t->count;
        }
        if(!x->size){x->first=t->limit;continue;}
        x->span=1+(x->size-1)/TREE_CLUSTER;
        if(t->limit>66000000u-x->span)return 0;
        x->first=t->limit;
        t->limit+=x->span;
        if(i<2)x->parent=6;
        for(unsigned j=x->begin;j<x->end;j++)t->node[j].parent=x->first;
    }
    return 1;
}
/* First node whose extent ends after c. Empty files have no clusters. */
static struct card_node *tree_find(struct card_tree *t,unsigned c)
{
    unsigned lo=0,hi=t->count;
    while(lo<hi)
    {
        unsigned mid=(lo+hi)/2;
        struct card_node *x=t->node+mid;
        if(x->first+x->span<=c)lo=mid+1;
        else hi=mid;
    }
    return lo<t->count?t->node+lo:NULL;
}
static void tree_item(struct card_node *x,unsigned index,unsigned slot,uint8_t *p)
{
    const char *name=x->path+x->name;
    unsigned n=strlen(name),total=(n+12)/13;
    char alias[12]="ML000000   ";
    for(unsigned i=0;i<6;i++){alias[7-i]='0'+index%10;index/=10;}
    if(slot==total)
    {
        cfs_entry(p,alias,x->dir?17:33,0,x->dir?0:x->size);
        p[12]=0;tree_ref(p,x->size?x->first:0);return;
    }
    unsigned seq=total-slot;
    uint8_t sum=0;
    for(unsigned i=0;i<11;i++)sum=((sum&1)<<7)+(sum>>1)+alias[i];
    p[0]=seq|(slot?0:64);p[11]=15;p[13]=sum;
    static const uint8_t offs[]={1,3,5,7,9,14,16,18,20,22,24,28,30};
    for(unsigned i=0;i<13;i++)
    {
        unsigned j=(seq-1)*13+i;
        unsigned ch=j<n?(unsigned char)name[j]:j==n?0:65535;
        p[offs[i]]=ch;p[offs[i]+1]=ch>>8;
    }
}
static void tree_dir(struct card_tree *t,struct card_node *x,unsigned off,uint8_t *p,unsigned n)
{
    unsigned idx=x->begin;
    for(unsigned slot=off/32;slot<(off+n)/32 && slot<x->size/32;slot++,p+=32)
    {
        if(slot<2)
        {
            cfs_entry(p,slot?"..         ":".          ",16,0,0);
            tree_ref(p,slot?x->parent:x->first);continue;
        }
        while(idx+1<x->end && t->node[idx+1].slot<=slot)idx++;
        if(idx<x->end)tree_item(t->node+idx,idx,slot-t->node[idx].slot,p);
    }
}
