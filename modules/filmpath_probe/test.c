#include <stdio.h>
#include <stdint.h>
#include <assert.h>
#define REPLAY
static int lv=1,video_mode_resolution,video_mode_fps=25,lv_paused,RECORDING_STATE,gui_state;
static int is_movie_mode(void){return 1;}
static unsigned reads;
static FILE *ram,*rom;
static uint32_t rd(uint32_t a){
    if(a>=0xd0000000 && a<0xfe000000){reads++;return a;}
    FILE *f=a>=0xfe000000?rom:ram;
    uint32_t x;
    fseek(f,f==rom?a-0xfe000000:a,SEEK_SET);
    assert(fread(&x,4,1,f)==1);return x;
}
#define READ_WORD rd
#include "route.c"
int main(int argc,char **argv) {
    ram=fopen(argv[1],"rb");rom=fopen(argv[2],"rb");
    assert(ram&&rom);
    unsigned o[4];
    RECORDING_STATE=1;rawprobe_run(o);assert(!o[0]&&!reads);
    RECORDING_STATE=0;video_mode_fps=24;rawprobe_run(o);assert(!o[0]&&!reads);
    video_mode_fps=25;
    for(unsigned i=0;i<60;i++){rawprobe_run(o);assert(o[0]==0x46430000+i);}
    rawprobe_run(o);assert(!o[0]&&reads==102);
    assert(saved[2]==0xd2121014&&saved[18]==0xd212109c&&saved[103]==0xd2121940);
    assert(saved[108]==38 && saved[109]==39 && saved[171]==0x269fc && saved[172]==0x269e0);
    assert(saved[174]==1080 && saved[175]==1920);
    puts("PASS RAM4 + ROM1, simulated register addresses, guards and 60 rows");
}
