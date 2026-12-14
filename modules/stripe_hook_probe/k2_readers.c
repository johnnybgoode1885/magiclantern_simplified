/* qemu-arm only. Link Canon's two producer paths and gated launch to
 * the real geometry, address and start leaves in ordinary memory. */
#define _start old_entry
#include "check_read_routes.c"
#undef _start
#define ROM(a,n) ".incbin \"LOGS/ROM1.BIN\",(" #a "-0x124598c)," #n "\n"
#define AT(a) ".org (" #a "-0x1bfe864)\n"
asm(".pushsection .producer,\"ax\"\n.arm\nbx lr\n"
 AT(0x1bfe9b4) "bx lr\n"
 AT(0x1bfea74) ROM(0x1bfea74,8)
 "ldr pc,[pc,#-4]\n.word 0xfe148a1b\n" /* equivalent Marius route */
 ROM(0x1bfea84,8) "bx lr\n"
 AT(0x1bfea94) "bx lr\n"
 AT(0x1bfeaa4) ROM(0x1bfeaa4,8)
 AT(0x1bfecc8) "mov r2,#0\n1: subs r1,r1,#4\nstr r2,[r0,r1]\nbne 1b\nbx lr\n.thumb\n"
 AT(0x1c5fe98) ROM(0x1c5fe98,0x70) "pop {r4,r5,r6,pc}\n"
 AT(0x1c5ff4e) "pop {r4,r5,r6,pc}\n"
 AT(0x1c60198) ROM(0x1c60198,8)
 AT(0x1c603b6) ROM(0x1c603b6,4)
 AT(0x1c60400) ROM(0x1c60400,0x11c)
 AT(0x1c60c6c) ROM(0x1c60c6c,4)
 AT(0x1c60f50) "push {r4-r8,lr}\nsub sp,#96\nmov r4,r0\nmov r7,r1\nmov r8,r2\nldr r0,[r3]\nldr r1,[r3,#4]\nstrd r0,r1,[sp,#72]\nstrd r0,r1,[sp,#84]\nb 2f\n"
 AT(0x1c60f72) "2:\n" ROM(0x1c60f72,0x2c)
 ROM(0x1c60ff0,0x18) "add sp,#96\npop {r4-r8,pc}\n"
 AT(0x1c610c2) ROM(0x1c610c2,4)
 AT(0x1c610d4) ROM(0x1c610d4,0xa4)
 AT(0x1c6132c) "push {r4-r6,lr}\nsub sp,#8\nmov r4,r0\nmov r6,r1\nmov r5,r2\n"
 AT(0x1c6133c) ROM(0x1c6133c,0x26) "add sp,#8\npop {r4-r6,pc}\n"
 AT(0x1c61424) ROM(0x1c61424,4)
 AT(0x1c808f0) "bx lr\n.popsection\n"
 ".pushsection .cfg,\"aw\",%nobits\n.space 256\n.popsection\n");
#define S 0x01ac33ec
#define C 0x01ad6624
#define W REGISTER
void _start(void){
 void (*init)(unsigned*,unsigned,unsigned,unsigned*)=(void*)0x1c60f51;
 void (*again)(unsigned*,unsigned,unsigned)=(void*)0x1c6132d;
 void (*launch)(void)=(void*)0x1c5fe99;
 void (*geom)(unsigned,unsigned*)=(void*)0x80009039;
 unsigned job[14]={0};
 W(0x1ac14b8)=(uintptr_t)shadow;
 for(unsigned i=0;i<2;i++){
    selectors[48+i]=0x102+i;
    W(C+36+4*i)=48+i;
 }
 for(unsigned fmt=0;fmt<=1;fmt++){
    W(S+20)=job[11]=fmt;
    W(S+16)=0x90;
    job[6]=0x050ffd88; job[10]=job[6]+0x880e00;
    unsigned wh[]={fmt?2064:1032,2160};
    init(job,C,S,wh);
    REQUIRE(W(0xd0005944)==0x102 && W(0xd0005450)==0x103);
    for(unsigned i=0;i<2;i++){
        unsigned a=0xd0058a00+i*256;
        REQUIRE(W(a+8)==job[6+4*i] && W(a+16)==0x086f1020 && !W(a+24));
        REQUIRE(W(S+24+i*8)==wh[0] && W(S+28+i*8)==2160);
        W(a)=0;
        unsigned packet[11]={[1]=32,[6]=4096,[8]=2159};
        geom(48+i,packet);
        REQUIRE(W(a+16)==0x086f1000 && W(a+24)==32);
    }
    /* Conditional left-then-right model. Keep [0,2048) and [16,2064).
       Exercise every row including the last byte of the second allocation. */
    void (*source)(unsigned,unsigned)=(void*)0x80008fbb;
    source(49,job[10]+32);
    for(unsigned i=0;i<2;i++){
        unsigned a=0xd0058a00+i*256;
        unsigned width=W(a+16)&65535, pitch=width+W(a+24);
        for(unsigned y=0;y<2160;y++){
            unsigned start=W(a+8)+pitch*y;
            REQUIRE(start==job[6+4*i]+4128*y+32*i);
            REQUIRE(start+width<=job[6+4*i]+4128*(y+1));
        }
    }
    job[11]=0; /* update arg +44 is now direction, format cached */
    job[6]=0x36e5f588; job[10]=job[6]+0x880e00;
    again(job,C,S);
    for(unsigned mask=0;mask<4;mask++){
        W(S+16)=(mask&1)*16+(mask>>1)*128;
        launch();
        for(unsigned i=0;i<2;i++){
            unsigned a=0xd0058a00+i*256;
            REQUIRE(W(a+8)==job[6+4*i] && W(a+16)==0x086f1020 && !W(a+24));
            REQUIRE(W(a)==(mask==3));
        }
    }
 }
 finish(0);
}
void *memset(void *dst,int v,unsigned n){
 volatile unsigned char *p=dst;
 while(n--) *p++=v;
 return dst;
}
