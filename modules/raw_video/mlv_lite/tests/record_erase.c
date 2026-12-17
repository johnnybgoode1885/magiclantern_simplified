#include <stdint.h>
#define REC_ERASE_TEST
#define COLOR_EMPTY 0
static int hdmi_code,menu,blocked,locks;
struct semaphore {int dummy;};
static struct semaphore sem1,*winsys_sem=&sem1;
static int take_semaphore(struct semaphore *s,int t){if(blocked)return 1;locks++;return 0;}
static void give_semaphore(struct semaphore *s){locks--;}
static int gui_menu_shown(void){return menu;}
static uint8_t bitmap[960*540];
static uint32_t real[960*540];
static struct rec_surface {uint32_t *bitmap; unsigned width,height;} layer={real,960,540},*rgb_vram_info=&layer;
static uint8_t *bmp_vram(void){return bitmap+30*960+120;}
static uint32_t indexed2rgb(uint8_t c){return c?0xff000000u+c:0;}
static void bmp_fill(int c,unsigned x,unsigned y,unsigned w,unsigned h){
 for(unsigned j=y;j<y+h;j++)for(unsigned i=x;i<x+w;i++)bmp_vram()[j*960+i]=c;
}
#include "../record_erase.h"
#define CHECK(x) do{if(!(x))return __LINE__;}while(0)
int main(void){
 unsigned a=70*960+160;
 bmp_fill(8,40,40,680,24);
 for(unsigned i=0;i<681;i++)real[a+i]=indexed2rgb(8);
 real[a+5]=0xabcdef00;
 blocked=1;
 CHECK(!rec_erase_try(40,40,680,24,1) && bitmap[a]==8 && real[a] && !locks);
 blocked=0;
 CHECK(rec_erase_try(40,40,680,24,1));
 CHECK(!locks && !bitmap[a] && !real[a] && !real[a+679]);
 CHECK(real[a+680]==indexed2rgb(8) && real[a+5]==0xabcdef00);
 real[a]=indexed2rgb(8);
 rec_erase(40,40,680,24);CHECK(real[a] && !locks);
 for(int i=0;i<4;i++){
  blocked=i==0;hdmi_code=i==1;layer.width=i==2?720:960;menu=i==3;
  bitmap[a]=8;rec_erase(40,40,680,24);
  CHECK(!locks && real[a] && (!!bitmap[a]==menu));
 }
 menu=0;rec_erase(41,40,680,24);CHECK(bitmap[a] && real[a]);
 rec_erase(40,40,680,24);CHECK(!bitmap[a]&&!real[a]);
 return 0;
}
#ifdef __arm__
void _start(void){int rc=main();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#endif
