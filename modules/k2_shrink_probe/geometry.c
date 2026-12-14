/* Offline only. Mode 7 TBB -> actual setup through both banks. Adapt
 * arguments only at setter boundaries. No display or DMA emulation. */
#include <stdint.h>
#define ROM(a,n) ".incbin \"LOGS/ROM1.BIN\"," #a "," #n "\n"
#define CHECK(c) do { if (!(c)) finish(__LINE__); } while (0)
static __attribute__((noreturn)) void finish(unsigned n){
 register unsigned a asm("r0")=n,b asm("r7")=1;
 asm volatile("svc 0"::"r"(a),"r"(b):"memory");__builtin_unreachable();
}
#define W(a) (*(volatile unsigned *)(a))
static unsigned test, modes;
unsigned smash(unsigned graph,unsigned bank,unsigned src,unsigned fmt,unsigned w,unsigned h){
 CHECK(graph==0x26a6c && bank<2 && src==6-bank && fmt==65536 && w==2064 && h==2160);
 unsigned node[]={0,0x01000000+bank,graph,0};
 int (*fn)(unsigned*,unsigned,unsigned,unsigned,unsigned,unsigned)=(void*)0xfe236473;
 return fn(node,graph,src,fmt,test==2?2048:w,h);
}
unsigned skltn(unsigned graph,unsigned bank,unsigned *c){
 CHECK(graph==0x26a6c && bank<2 && c[0]==4 && c[1]==2064 && c[2]==2160);
 CHECK(c[3]==16*bank && c[4]==16*(1-bank) && !c[5] && !c[6]);
 unsigned node[]={0,0x04000000+bank,graph};
 int (*fn)(unsigned*,unsigned,unsigned*)=(void*)0xfe237c27;
 if(test==2){c[1]=2048;c[3]=c[4]=0;}
 if(test==3){c[0]=modes;c[3]=c[4]=0;c[5]=2159;c[6]=2047;}
 return fn(node,graph,c);
}
asm(
".pushsection .mode,\"ax\"\n.thumb\n"
"push {r4-r11,lr}\nsub sp,#100\nmov r7,r0\nmov r4,r1\nmov r6,r2\n"
"movs r0,#1\nstr r0,[sp,#44]\nstr r0,[sp,#48]\nmovs r0,#6\nstr r0,[sp,#92]\nmov.w r11,#5\nmov.w r8,#0\nb 1f\n.org 0x32\n1:\n"
ROM(0x30a702,0x130)
"add sp,#100\npop {r4-r11,pc}\n.org 0x184\n" ROM(0x30a854,0x19e) ".popsection\n"
".pushsection .setup,\"ax\"\n" ROM(0x1f9318,0x19e) ROM(0x1f95fa,6)
".org 0x3f8\n" ROM(0x1f9710,80) ".popsection\n"
".pushsection .table,\"a\"\n" ROM(0xb6f9e8,2400) ".popsection\n"
".pushsection .paths,\"ax\"\nldr.w pc,1f\n1: .word smash\n.org 0x908\n" ROM(0x234edc,38)
"movs r0,#0\nbx lr\n.org 0x978\nldr.w pc,1f\n1: .word skltn\n.popsection\n"
".pushsection .sm,\"ax\"\n" ROM(0x236472,0x89a) ".popsection\n"
".pushsection .sk,\"ax\"\n" ROM(0x237c26,0x136) ".popsection\n"
".pushsection .reg,\"ax\"\n" ROM(0x25bce4,0xf8) ".popsection\n"
".pushsection .filters,\"a\"\n" ROM(0xb73570,0xa0) ".popsection\n"
".pushsection .claims,\"ax\"\nbx lr\n.org 0x2a6\nbx lr\n.popsection\n"
".pushsection .log,\"ax\"\n.arm\nbx lr\n.popsection\n.thumb\n"
".pushsection .mock,\"aw\",%nobits\n.space 0x4000\n.popsection\n");
#ifndef TRIAL
#define TRIAL 0
#endif
void setup_banks(unsigned trial){
 static unsigned state[12];
 test=trial;
 state[11]=0;
 ((void (*)(unsigned,unsigned,unsigned*))0xfe30a6d1)(7,1,state);
 CHECK(state[2]==7 && state[4]==27 && state[5]==28 && state[11]==16);
}
void geometry_test(void){

 for(unsigned k=2;k<=3;k++){
  if(TRIAL && k!=TRIAL) continue;
  for(modes=0;modes<(k==3?6u:1u);modes++) for(unsigned phase=0;phase<3;phase++){
    setup_banks(phase==1?k:1);
    unsigned w=test==2?2048:2064;
    for(unsigned i=0;i<2;i++){
        unsigned sm=0xd2123a00+256*i,sk=0xd2120400+256*i;
        CHECK(W(sm+12)==6-i && W(sm+40)==0x086f0000+w-1 && W(sm+48)==511+16*w);
        CHECK(W(sk)==(test==3?modes:4) && W(sk+4)==((w-1)<<16|2159));
        CHECK(W(sk+8)==(test==3?0x07ff086f:0));
        CHECK(W(sk+12)==(test==1?(i?16:0x100000):0));
    }
 }
 }

}
