#include "../meter_delivery.h"
#include "../fhd_lj_geometry.h"
static uint32_t raw[LJ_CAPTURE_BYTES/4], elapsed, cost;
static uint32_t now(void){return elapsed+=cost;}
static struct meter_delivery delivery;
static struct fhd_meter image;
static uint8_t screen[480*960];
#define CHECK(x) do {if(!(x))return __LINE__;}while(0)
int main(void){
    struct meter_raster v={3934,1265,0,160,2232,936,14,10};
    memset(raw,255,sizeof(raw));
    for(unsigned mode=METER_FULL_ZEBRA;mode<=METER_FULL_PEAK;mode++){
        meter_begin(&delivery,mode+1,elapsed);
        CHECK(delivery.stride==2);
        cost=1000;
        for(int i=0;i<2;i++){
            elapsed+=500000;
            meter_offer(&delivery,raw,&v,elapsed,now);
            meter_consume(&delivery,&image);
            CHECK(!image.valid && delivery.stride==4);
        }
        cost=1;
        elapsed+=500000;
        meter_offer(&delivery,raw,&v,elapsed,now);
        meter_consume(&delivery,&image);
        CHECK(image.valid && delivery.good==1 && delivery.scans==3);
        CHECK(image.scope->ink[79][143]==(mode==METER_FULL_ZEBRA?8:mode==METER_FULL_COLOR?14:79));
        scope_paint(screen,960,image.scope,mode);
        unsigned count=0;
        for(unsigned i=0;i<sizeof(screen);i++) count+=!!screen[i];
        unsigned area=image.scope->w*image.scope->h;
        unsigned div=mode==METER_FULL_ZEBRA?4:mode==METER_FULL_COLOR?8:1;
        CHECK(count>=area/div-720 && count<=area/div+720);
        CHECK(!screen[0] && !screen[240*960+720]);
        memset(screen,0,sizeof(screen));
        if(mode==METER_FULL_ZEBRA){
            struct scope_image dark={.w=720,.h=400};
            memset(dark.ink,40,sizeof dark.ink);
            screen[220*960+160]=7;
            scope_paint(screen,960,&dark,mode);
            CHECK(screen[220*960+160]==7 && !screen[220*960+161]);
            memset(screen,0,sizeof screen);
        }
    }
    meter_begin(&delivery,METER_WAVE+1,elapsed);
    cost=1000;
    meter_offer(&delivery,raw,&v,elapsed,now);
    meter_consume(&delivery,&image);
    CHECK(!image.valid && delivery.stride==2);
    elapsed+=500000;cost=1;
    meter_offer(&delivery,raw,&v,elapsed,now);
    meter_consume(&delivery,&image);
    CHECK(image.valid && image.cells[0][47]==27);
    v.precision=12;
    for(int guide=1;guide<=METER_RIGHT;guide++){
        meter_begin(&delivery,guide+1,elapsed);
        if(meter_sparse_mode(guide)) delivery.stride=2;
        elapsed+=500000;
        meter_offer(&delivery,raw,&v,elapsed,now);
        meter_consume(&delivery,&image);
        CHECK(image.valid && delivery.good==1);
        unsigned count=guide>=METER_LEFT ? 1332 : 1296;
        if(guide==METER_PREVIEW || guide==METER_BANDS){
            CHECK(meter_preview_count(&image)==1296 && image.clipped_quads==1296);
            CHECK(image.cells[0][0]==255 && image.cells[26][47]==255);
            CHECK(meter_clip100(648,1296)==5000 && meter_clip100(1,1296)==8);
            CHECK(meter_clip100(0,0)==0);
        }
        for(int c=0;c<3;c++) CHECK(image.bins[c][31]==count);
        if(guide>=METER_LEFT) CHECK(image.spot.clips==48);
        if(guide==METER_PARADE) CHECK(image.cells[0][47]==81);
    }
    return 0;
}
