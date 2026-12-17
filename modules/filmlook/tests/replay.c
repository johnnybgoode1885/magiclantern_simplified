#include <stdint.h>
#include <stddef.h>
#ifdef ARM_REPLAY
void *_memcpy(void *d,const void *s,size_t n) {
    for(size_t i=0;i<n;i++) ((char*)d)[i]=((const char*)s)[i];
    return d;
}
void *memcpy(void*,const void*,size_t) __attribute__((alias("_memcpy")));
char *strchr(const char *s,int c){while(*s && *s!=c)s++;return *s==c?(char*)s:NULL;}
int strncmp(const char*a,const char*b,size_t n){
    while(n--){if(*a!=*b)return *a-*b;if(!*a)return 0;a++;b++;}return 0;
}
static int transfer(int fd, void *p,int n) {
    register int a asm("r0")=fd,c asm("r2")=n,call asm("r7")=fd?4:3;
    register void *b asm("r1")=p;
    asm volatile("svc 0":"+r"(a):"r"(b),"r"(c),"r"(call):"memory");
    return a;
}
#else
#include <unistd.h>
static int transfer(int fd, void *p,int n) {return fd?write(fd,p,n):read(fd,p,n);}
#endif
static uint32_t descriptor[32];
#define RD(x) descriptor[((x)-0x3c8e4)/4]
#include "../display.h"
#define CHECK(x) do {if(!(x))return __LINE__;}while(0)
enum {MODULE_KEY_WHEEL_UP=5,MODULE_KEY_WHEEL_DOWN,MODULE_KEY_WHEEL_LEFT,MODULE_KEY_WHEEL_RIGHT,
      MODULE_KEY_PRESS_SET,MODULE_KEY_UNPRESS_SET};
#include "../keys.h"
static uint32_t img[W*H],shown[W*H],saved[W*H],cache[262144],sample[102][180];
static struct preview v={img,shown,saved,cache,0,0};
static uint32_t screen[960*540], frame[464*506];
static unsigned char custom[MAX_SAMPLES][3], s[729][3];
static char input[1536*1024+1];
static int io(int fd, void *p,int n) {
    while(n>0){int m=transfer(fd,p,n);if(m<=0)return 0;p=(char*)p+m;n-=m;}return 1;
}
static int test(void) {
    CHECK(io(0,descriptor,sizeof(descriptor)));
    CHECK(source(600)==0x418d0800);
    CHECK(!source(475));
    descriptor[0]^=1;CHECK(!source(600));descriptor[0]^=1;
    CHECK(io(0,frame,sizeof(frame)));
    struct shortcut k={0};
    CHECK(action_for(&k,9,0,0)==PASS);
    for(unsigned i=0;i<6;i++) CHECK(shortcut_key(i)==5+i);
    CHECK(!shortcut_key(6) && !shortcut_key(0x1e));
    CHECK(action_for(&k,shortcut_key(4),1,0)==EAT);
    CHECK(action_for(&k,shortcut_key(0x32),1,1)==NEXT);
    CHECK(action_for(&k,shortcut_key(0x33),1,2)==PREV);
    CHECK(action_for(&k,shortcut_key(5),1,3)==EAT);
    CHECK(action_for(&k,9,1,4)==EAT && action_for(&k,5,1,9000)==PASS);
    for(unsigned i=5;i<=8;i++) {
        CHECK(action_for(&k,i,1,0)==PASS);
        CHECK(action_for(&k,9,1,0)==EAT);
        CHECK(action_for(&k,i,1,1)==(i&1?PREV:NEXT));
        CHECK(action_for(&k,10,1,2)==EAT);
    }
    CHECK(action_for(&k,9,1,4)==EAT && action_for(&k,10,1,5)==COMPARE);
    CHECK(action_for(&k,9,1,6)==EAT && action_for(&k,10,0,7)==EAT);
    CHECK(action_for(&k,9,1,8)==EAT && action_for(&k,10,1,508)==EAT);
    CHECK(advance(0,-1,BUILTINS)==BUILTINS-1 && advance(BUILTINS-1,1,BUILTINS)==0 && advance(BUILTINS,1,BUILTINS)==0);
    struct lut table={9,stocks[0].rgb};
    for(int i=0;i<BUILTINS;i++) {
        if(i<STOCKS) table.rgb=stocks[i].rgb;
        else {recipe_table(i-STOCKS,s);table.rgb=s;}
        prepare(&v,table,256,0,0);
        render(&v,frame,H,0,0);
        for(unsigned y=0;y<H;y+=5) for(unsigned x=0;x<W;x+=5)
            sample[y/5][x/5]=v.image[y*W+x];
        CHECK(io(1,sample,sizeof(sample)));
    }
    for(int i=0;i<960*540;i++) screen[i]=i;
    for(int h=506;h>=475;h-=31) {
        frame[0]=0x8090a030;
        render(&v,frame,h,1,0);
        CHECK(v.image[0]==rgb_pixel(160,-80,16) && v.image[450]==0xffffffffu);
        present(&v,screen,h);
        render(&v,frame,h,0,1);
        CHECK(v.image[1]==rgb_pixel(128,-80,16));
        label(v.image,"Original");
        present(&v,screen,h);
        unsigned first=offset(h),last=first+(h-1)*960+W-1;
        CHECK(screen[first]==v.shown[0] && screen[last]==v.shown[W*h-1]);
        CHECK(screen[first-1]==first-1 && screen[last+1]==last+1);
        screen[first+2]=123;
        present(&v,screen,0);
        for(unsigned i=0;i<960*540;i++) CHECK(screen[i]==(i==first+2?123:i));
        screen[first+2]=first+2;
    }
    int n=0;
    CHECK(io(0,&n,4)&&n>0&&n<sizeof(input));
    CHECK(io(0,input,n));
    int size=parse_cube(input,custom);
    CHECK(size==33);
    table.n=size;table.rgb=custom;
    for(int i=0;i<256;i++) {
        uint32_t pixel=grade(table,i,255-i,i,256);
        CHECK(((pixel>>16)&255)+1>=i && ((pixel>>16)&255)<=i+1);
        CHECK(((pixel>>8)&255)+1>=255-i && ((pixel>>8)&255)<=256-i);
    }
    char invert[]="TITLE test\nDOMAIN_MIN 0 0 0\nDOMAIN_MAX 1 1 1\nLUT_3D_SIZE 2\n1 1 1\n0 1 1\n1 0 1\n0 0 1\n1 1 0\n0 1 0\n1 0 0\n0 0 0";
    CHECK(parse_cube(invert,custom)==2);
    table.n=2;
    CHECK(grade(table,255,0,255,256)==0xff00ff00u);
    CHECK(grade(table,255,0,255,0)==0xffff00ffu);
    char domain[]="DOMAIN_MIN 0.0001 0 0\nLUT_3D_SIZE 2\n0 0 0\n0 0 0\n0 0 0\n0 0 0\n0 0 0\n0 0 0\n0 0 0\n0 0 0";
    CHECK(!parse_cube(domain,custom));
    char too_large[]="LUT_3D_SIZE 34\n";
    char short_grid[]="LUT_3D_SIZE 2\n0 0 0\n";
    char bad[]="LUT_3D_SIZE 2\nNaN 0.1 -1";
    CHECK(!parse_cube(too_large,custom)&&!parse_cube(short_grid,custom)&&!parse_cube(bad,custom));
    return 0;
}
#ifdef ARM_REPLAY
void _start(void){
    register int status asm("r0")=test();
    register int call asm("r7")=1;
    asm volatile("svc 0"::"r"(status),"r"(call):"memory");
}
#else
int main(void){return test();}
#endif
