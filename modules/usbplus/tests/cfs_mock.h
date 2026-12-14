#define CFS_TEST
#include "../camera_fs.h"
static uint8_t test_volume[2880*512] __attribute__((aligned(64))),pixels[CFS_BYTES];
static unsigned tick;
static unsigned cfs_ticks(void){return 12345+tick++;}
static int cfs_capture(uint8_t *frame)
{
    static uint8_t id;
    memset(frame,++id,CFS_BYTES);
    return 1;
}
static int tree_scan(struct card_tree *t,struct card_node *x)
{
    if(!strcmp(x->path,"A:/"))return 0;
    if(!strcmp(x->path,"B:/")){
        tree_add(t,x,"DCIM",0,1);
        tree_add(t,x,"HELLO.txt",6,0);
        tree_add(t,x,"empty",0,0);
    }else if(!strcmp(x->path,"B:/DCIM")){
        tree_add(t,x,"A long filename.MOV",2300001,0);
        tree_add(t,x,"BIG.MLV",0xffffffffu,0);
    }else return 0;
    return 1;
}
static int tree_fetch(const char *path,uint8_t *p,uint32_t off,unsigned n)
{
    if(!strcmp(path,"B:/HELLO.txt")){memcpy(p,&"WORLD!"[off],n);return 1;}
    if(strcmp(path,"B:/DCIM/A long filename.MOV") && strcmp(path,"B:/DCIM/BIG.MLV"))return 0;
    for(unsigned i=0;i<n;i++)p[i]=(uint8_t)((i+off)^((i+off)>>13));
    return 1;
}
