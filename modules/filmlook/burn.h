#pragma once
/* Film and tape faults drawn straight into Canon's 1920x1080 movie frame, so they are
 * recorded and shown in Live View. burn_movie.h puts them there.
 * A frame word is two pixels: blue difference, Y, red difference, Y. The differences are
 * signed. Reading a frame back is slow (55 MB/s measured, writing 245 MB/s), so everything
 * is plain writes, except the torn lines of the tape look and the few words under film marks:
 * a mark on film only takes away some of the lamp's light, so the picture shows through.
 * 8 mm is a home projector: a claw pulls 18 pictures a second through a gate that stands still,
 * so the picture jumps a little and the gate does not. Three shutter blades make 54 flashes a
 * second, which beat softly against the movie's frame rate.
 * burn_step() prepares a picture ahead of time, burn_paint() draws any range of lines. */
#include <stdint.h>
#include "tape_drift.h"
enum { BURN_BAR=28 };                                 /* lines, bar of bad tracking */
enum { BURN_OFF, BURN_8, BURN_16, BURN_35, BURN_VHS, BURN_KINDS };
enum { BURN_W=960, BURN_H=1080, BURN_ITEMS=700, BURN_SCRATCHES=3, BURN_HOLES=4 };     /* W in words */
enum { BURN_BLACK=0 };                                   /* Canon's movies use the full range */
enum { BURN_RIM=12 };                                   /* lines of gate above and below, room for the claw */
#ifndef BURN_PUT
#define BURN_PUT(base,at,v) (((volatile uint32_t *)(base))[at]=(v))
#define BURN_GET(base,at) (((const volatile uint32_t *)(base))[at])
#define BURN_BURST 1
#endif
/* keep: how much of the picture shows through, of 256. half: 1 left pixel of a word, 2 right, 3 both */
struct burn_item { int16_t x,y,w,h; uint8_t gray,keep,half; };
struct burn {
    uint32_t seed;
    int kind,wear,count,lost;
    int fps,claw;                                                       /* set by the caller; claw: the readers can be moved */
    int shift,coming,light,film,flash,lamp,speed;                              /* lines the picture is up now and in the next frame, brightness of 256 */
    int16_t edge[BURN_H];                                               /* first open word of a line on the screen */
    int8_t tear[BURN_H];                                                /* words to the right */
    int hue,hue_to,color;                                               /* of 256: turn of the colors, 256 is one radian; their strength */
    int dma,sway,sway_to;                                               /* dma: set by the caller when lines can slide */
    int barred;                                                         /* set by the caller: burn_bars() was called */
    uint8_t slide[BURN_H];                                              /* words to the left, done before burn_paint */
    struct burn_item item[BURN_ITEMS];
    struct {int left,x,gray,keep;} scratch[BURN_SCRATCHES];             /* x in pixels */
    int hair_left,hair_x,hair_top,band_left,band_y,band_step,band_deep,band_head,patch,jump;
    struct {int left,x,y,w;} hole[BURN_HOLES];                          /* specks on a tape: fields to go, y in 1/4 line */
    uint32_t line[BURN_W];
};
/* The frame is uncached: eight words at a time are much faster than one. */
static void burn_fill(void *frame,int at,int n,uint32_t v) {
#ifdef BURN_BURST
    uint32_t *to=(uint32_t *)frame+at;
    __asm__ volatile("mov r3,%2\n mov r4,%2\n mov r5,%2\n mov r6,%2\n mov r8,%2\n mov r9,%2\n mov r10,%2\n mov r12,%2\n"
        "1: subs %1,%1,#8\n stmgeia %0!,{r3,r4,r5,r6,r8,r9,r10,r12}\n bgt 1b\n"
        "addlt %1,%1,#8\n"
        "2: subs %1,%1,#1\n strge %2,[%0],#4\n bgt 2b\n"
        :"+r"(to),"+r"(n):"r"(v):"r3","r4","r5","r6","r8","r9","r10","r12","cc","memory");
#else
    for(int i=0;i<n;i++) BURN_PUT(frame,at+i,v);
#endif
}
static unsigned burn_roll(struct burn *b,unsigned n) {
    uint32_t s=b->seed;s^=s<<13;s^=s>>17;s^=s<<5;b->seed=s;
    return ((s>>16)*n)>>16;
}
static void burn_mark(struct burn *b,int x,int y,int w,int h,int gray,int keep,int half) {
    if(x<0) {w+=x;x=0;}
    if(y<0) {h+=y;y=0;}
    if(x+w>BURN_W) w=BURN_W-x;
    if(y+h>BURN_H) h=BURN_H-y;
    if(w<=0 || h<=0) return;
    if(b->count==BURN_ITEMS) {b->lost++;return;}
    b->item[b->count++]=(struct burn_item){x,y,w,h,gray,keep,half};
}
static void burn_add(struct burn *b,int x,int y,int w,int h,int gray) {burn_mark(b,x,y,w,h,gray,0,3);}
/* Dust: an irregular soft spot, w and h pixels, darkest inside. x and y in pixels. */
static void burn_speck(struct burn *b,int x,int y,int w,int h,int gray,int keep) {
    int lean=(int)burn_roll(b,3)-1;
    for(int i=0;i<h;i++) {
        int d=2*i+1-h,in=w*d*d/(2*h*h);                 /* round enough at this size */
        int from=x+in+(int)burn_roll(b,2)+lean*i/3,to=x+w-in;
        int rim=i==0 || i==h-1;
        for(int at=from;at<to;) {
            int soft=rim || at==from || at>=to-1, pair=!(at&1) && at+1<to && !soft && at+1<to-1;
            burn_mark(b,at>>1,y+i,1,1,gray,soft?(256+keep)/2:keep,pair?3:1<<(at&1));
            at+=1+pair;
        }
    }
}
/* A thin curved fiber, one or two pixels. Direction in 1/256 pixel per step. */
static void burn_hair(struct burn *b,int x,int y,int dx,int dy,int steps,int thick,int keep) {
    int turn=(int)burn_roll(b,9)-4;
    x*=256;y*=256;
    for(int i=0;i<steps;i++) {
        int at=x>>8,k=i<3 || i>=steps-3?(256+keep)/2:keep;
        if(at>=0) for(int n=0;n<thick;n++) burn_mark(b,(at+n)>>1,y>>8,1,1,16,k,1<<((at+n)&1));
        x+=dx;y+=dy;
        int d=dx;
        dx-=(dy*turn)>>8;dy+=(d*turn)>>8;
        if(!(i&7)) turn+=(int)burn_roll(b,3)-1;
    }
}
static void burn_film(struct burn *b) {
    /* Per look: specks in tenths a picture, largest speck in pixels, one in n pictures for the rest. */
    static const uint8_t dust[]={0,22,10,3},size[]={0,6,4,3};
    static const uint16_t fiber[]={0,45,90,400},scratch[]={0,150,300,1200},gate[]={0,500,900,3000};
    int k=b->kind;
    if(!b->wear) return;
    int n=dust[k]*b->wear/3;
    n=n/10+((int)burn_roll(b,10)<n%10);
    for(;n>0;n--) {
        /* Small ones are far more common. One in ten is a hole in the emulsion and lets light through. */
        int most=size[k]-1,h=2+(burn_roll(b,most*most)*burn_roll(b,most*most+1))/(most*most*most+1),w=2+burn_roll(b,h);
        int light=!burn_roll(b,10);
        burn_speck(b,burn_roll(b,2*BURN_W),burn_roll(b,BURN_H),w,h,light?225:16,light?150+burn_roll(b,60):95+burn_roll(b,100));
    }
    if(!burn_roll(b,fiber[k]*3/b->wear+1))
        burn_hair(b,burn_roll(b,2*BURN_W),burn_roll(b,BURN_H),(int)burn_roll(b,401)-200,(int)burn_roll(b,401)-200,(k==BURN_8?30:18)+burn_roll(b,k==BURN_8?50:25),k==BURN_8?2:1,130+burn_roll(b,50));
    /* Something rubs along the running film: a faint line from top to bottom that stays a while. */
    for(int i=0;i<BURN_SCRATCHES;i++) {
        if(!b->scratch[i].left) {
            if(burn_roll(b,scratch[k]*3/b->wear+1)) continue;
            b->scratch[i].left=20+burn_roll(b,110);b->scratch[i].x=burn_roll(b,2*BURN_W);
            b->scratch[i].gray=burn_roll(b,4)?16:225;b->scratch[i].keep=200+burn_roll(b,30);
        }
        b->scratch[i].left--;
        if(!burn_roll(b,3)) b->scratch[i].x+=(int)burn_roll(b,3)-1;
        int x=b->scratch[i].x;
        if(x<0) continue;
        for(int y=0;y<BURN_H;y+=60) {
            int keep=b->scratch[i].keep+(int)burn_roll(b,30)-8;
            if(keep<250) burn_mark(b,x>>1,y,1,60,b->scratch[i].gray,keep,1<<(x&1));
        }
    }
    if(!b->hair_left && !burn_roll(b,gate[k]*3/b->wear+1)) {
        b->hair_left=15+burn_roll(b,50);b->hair_x=BURN_W/2+burn_roll(b,BURN_W);b->hair_top=burn_roll(b,2);
    }
    if(b->hair_left) {                                  /* caught in the gate: it stands still */
        uint32_t keep=b->seed;
        int rim=k==BURN_8?BURN_RIM:0;
        b->hair_left--;b->seed=0x2545f491u+b->hair_x;
        burn_hair(b,b->hair_x,b->shift+(b->hair_top?rim:BURN_H-1-rim),(int)burn_roll(b,161)-80,b->hair_top?230:-230,k==BURN_8?55:30,k==BURN_35?1:2,70);
        b->seed=keep;
    }
}
/* The claw never stops the film at quite the same height. */
static void burn_claw(struct burn *b) {
    int far=2+b->wear/2,at=BURN_RIM/2+((int)burn_roll(b,far+1)+(int)burn_roll(b,far+1)-far)/2;
    if(!burn_roll(b,900/(b->wear+1))) at+=burn_roll(b,2)?5:-5;          /* a worn perforation */
    b->coming=at<0?0:at>BURN_RIM?BURN_RIM:at;
}
/* Shutter and lamp. The motor wanders a little, and the beat with it. */
static void burn_lamp(struct burn *b,int fps) {
    if(!burn_roll(b,12)) {
        b->speed+=(int)burn_roll(b,3)-1;if(b->speed<-3) b->speed=-3;if(b->speed>3) b->speed=3;
        b->lamp+=(int)burn_roll(b,3)-1;if(b->lamp<-2) b->lamp=-2;if(b->lamp>2) b->lamp=2;
    }
    b->flash=(b->flash+(3*18*256+b->speed*32)/fps)&255;
    int t=b->flash<128?b->flash:255-b->flash;
    b->light=256+b->lamp-(((3+b->wear/2)*t+64)>>7)*2;
}
/* Line timing of a tape: a small jitter, a slow bend, a hook at the top, torn lines at the head
 * switch and in a tracking slip. Lines only move left, over picture that the side bars hide, so
 * a copy inside the frame never reads what it has written. A tape line is two of ours. */
static void burn_timing(struct burn *b) {
    static const uint8_t hook[]={64,57,51,46,41,37,33,29,26,23,21,19,17,15,13,12,11,10,9,8,7,6,5,4,4,3,3,2,2,1,1,1};
    if(!burn_roll(b,20)) b->sway_to=(int)burn_roll(b,257)-128;
    b->sway+=(b->sway_to-b->sway)/8;
    int walk=0,push=(b->sway>-40?b->sway+40:0)*(1+b->wear)/5,most=2*b->edge[0]<250?2*b->edge[0]:250;
    for(int y=0;y<BURN_H;y+=2) {
        walk=(walk*2+((int)burn_roll(b,401)-200)*b->wear/3)/3;
        int at=walk+(y<64?push*hook[y/2]/4:0)+b->sway*(y-BURN_H/2)/BURN_H*b->wear/4;
        at=(at+128)>>8;
        if(b->tear[y]) at+=b->tear[y];
        if(at<0) at=0;
        if(at>most) at=most;
        b->slide[y]=b->slide[y+1]=at;
    }
    memset(b->tear,0,sizeof(b->tear));
}
/* A home recorder's colors: they wander in hue and strength, slowly. The caller puts this, the
 * gray blacks and the pressed whites into the camera's color tables. */
static void burn_color(struct burn *b) {
    if(!burn_roll(b,25)) b->hue_to=((int)burn_roll(b,2*b->wear+1)-b->wear)*3/2;
    if(!burn_roll(b,3) && b->hue!=b->hue_to) b->hue+=b->hue<b->hue_to?1:-1;
    if(!b->color) b->color=276;
    if(!burn_roll(b,10)) {b->color+=((int)burn_roll(b,3)-1)*2;if(b->color<268) b->color=268;if(b->color>284) b->color=284;}
}
/* A click of the FM demodulator on one tape line: a hard start and a fading tail. */
static void burn_click(struct burn *b,int x,int y) {
    int left=b->edge[0],end=BURN_W-left,w=1+(int)burn_roll(b,5),gray=burn_roll(b,4)?150+burn_roll(b,85):16,keep=10+burn_roll(b,140);
    if(y<0 || y>=BURN_H-1) return;
    for(int i=0;i<4 && keep<250 && x<end;i++) {
        if(x>=left) burn_mark(b,x,y,x+w<end?w:end-x,2,gray,keep,3);
        x+=w;w=1+(int)burn_roll(b,4+3*i);keep+=(256-keep)*2/5;
    }
}
/* Causes and numbers: tape_drift.h. A tape line is two of ours, a line of one field 4.5. */
static void burn_tape(struct burn *b) {
    int left=b->edge[0],wide=BURN_W-2*left,fps=b->fps?b->fps:25;
    /* The other head takes over near the bottom: the lines jump sideways and settle. */
    if(!burn_roll(b,6)) b->jump=(int)burn_roll(b,8+2*b->wear);
    for(int y=BURN_H-14;y<BURN_H;y++) b->tear[y]=6+b->jump-(b->jump*(y-BURN_H+14)>>5)+(int)burn_roll(b,3);
    if(burn_roll(b,3)) burn_click(b,left+burn_roll(b,wide),BURN_H-14);
    /* Specks. Worn places of the tape have many of them within a second. */
    if(b->patch) b->patch--;
    else if(b->wear && !burn_roll(b,fps*90/b->wear)) b->patch=fps/4+burn_roll(b,fps);
    for(int i=0;i<BURN_HOLES;i++) {
        if(!b->hole[i].left) {
            if(!b->wear || burn_roll(b,fps*(b->patch?1:25)/b->wear+1)) continue;
            int size=40*256/(16+(int)burn_roll(b,240));  /* um: small ones are far more common, 40 to 640 */
            b->hole[i].left=1+size/58;b->hole[i].w=size*236/100;
            b->hole[i].x=left-b->hole[i].w/2+burn_roll(b,wide);b->hole[i].y=burn_roll(b,4*BURN_H);
        }
        for(int field=0;field<2 && b->hole[i].left;field++) {
            int x=b->hole[i].x+(int)burn_roll(b,9)-4,y=(b->hole[i].y>>2)&~1;
            burn_click(b,x,y);
            if(burn_roll(b,2)) burn_click(b,x+b->hole[i].w,y);
            b->hole[i].left--;b->hole[i].y+=27;         /* 1.5 lines of a field */
        }
    }
    /* a bar of bad tracking climbs through the picture; band_y in 1/256 line */
    if(!b->band_left && b->wear>=3 && !burn_roll(b,fps*180/b->wear)) {
        b->band_left=1;b->band_y=(BURN_H+BURN_BAR)*256;b->band_deep=150+burn_roll(b,80);b->band_head=burn_roll(b,2);
        b->band_step=BURN_H*256/(tape_cross(burn_roll(b,21))*fps/1000);
    }
    if(b->band_left) {
        int at=(b->band_y>>8)+(int)burn_roll(b,7)-3;
        b->band_deep+=(int)burn_roll(b,61)-30;          /* how far off the track */
        if(b->band_deep<40) b->band_deep=40;
        if(b->band_deep>256) b->band_deep=256;
        for(int d=-BURN_BAR;d<BURN_BAR;d+=2) {
            int y=(at+d)&~1,lost=(BURN_BAR-(d<0?-d:d))*b->band_deep/BURN_BAR;
            if(y<0 || y>=BURN_H-14) continue;
            if((y>>1&1)!=b->band_head) lost/=2;
            lost=(lost*lost>>8)*(int)burn_roll(b,257)>>8;
            b->tear[y]=b->tear[y+1]=lost*(4+b->wear)/(burn_roll(b,12)?110:50);
            int x=left+burn_roll(b,wide);               /* a burst */
            for(int n=lost*(int)burn_roll(b,257)*(5+b->wear)/(256*44);n>0;n--) {burn_click(b,x,y);x+=4+burn_roll(b,burn_roll(b,4)?40:400);}
        }
        b->band_y-=b->band_step*(int)(4+burn_roll(b,9))/8;
        if(b->band_y<-BURN_BAR*256) b->band_left=0;
    }
}
static void burn_step(struct burn *b,int kind,int wear) {
    if(!b->seed) b->seed=0x1d872b41;
    if(kind!=b->kind) {
        uint32_t seed=b->seed;
        int fps=b->fps,claw=b->claw,dma=b->dma,barred=b->barred;
        memset(b,0,sizeof(*b));
        b->seed=seed;b->kind=kind;b->fps=fps;b->claw=claw;b->dma=dma;b->barred=barred;
        int rim=kind==BURN_8?BURN_RIM:0,frame=(BURN_W*2-(BURN_H-2*rim)*4/3)/4;  /* 4:3 */
        if(kind==BURN_8 || kind==BURN_VHS) for(int y=0;y<BURN_H;y++) {
            enum { ROUND=16 };                          /* lines; the corners of a filed metal gate */
            int at=y-rim,high=BURN_H-2*rim,d=at<ROUND?ROUND-at:at>=high-ROUND?at-(high-ROUND)+1:0,in=0;
            if(kind==BURN_8) while(d && in<ROUND/2 && (ROUND-2*in)*(ROUND-2*in)+d*d>ROUND*ROUND) in++;
            b->edge[y]=at<0 || at>=high?BURN_W/2:frame+in;
        }
    }
    b->wear=wear<0?0:wear>10?10:wear;
    int fps=b->fps?b->fps:25,film=kind==BURN_8?18:24;
    b->light=256;
    if(kind==BURN_8) burn_lamp(b,fps);
    b->shift=b->coming;
    if(kind && kind!=BURN_VHS) {                        /* the same film picture can fill two frames */
        int whole=fps>film?fps:film,same=b->film>0;
        if(!same) b->film+=whole;
        b->film-=film;
        /* The readers must be moved before the next frame is prepared, so think ahead. */
        if(b->film<=0) {if(kind==BURN_8 && b->claw) burn_claw(b);else b->coming=0;}
        if(same) return;
    }
    b->count=0;
    memset(b->tear,0,sizeof(b->tear));memset(b->slide,0,sizeof(b->slide));
    if(kind==BURN_VHS) {burn_color(b);burn_tape(b);if(b->dma) burn_timing(b);}
    else if(kind) burn_film(b);
}
/* Part of the picture and part of a gray, for one or both pixels of a word. */
static uint32_t burn_blend(uint32_t v,int gray,int keep,int half) {
    int y0=v>>8&255,y1=v>>24,u=(int8_t)v,w=(int8_t)(v>>16);
    if(half&1) y0=(y0*keep+gray*(256-keep))>>8;
    if(half&2) y1=(y1*keep+gray*(256-keep))>>8;
    if(half==3) {u=u*keep/256;w=w*keep/256;} else {u=u*(256+keep)/512;w=w*(256+keep)/512;}
    return (uint32_t)(u&255)|(uint32_t)y0<<8|(uint32_t)(w&255)<<16|(uint32_t)y1<<24;
}
/* One read a word: each costs about a microsecond. */
static void burn_soft(void *frame,int at,int left,int right) {
    uint32_t v=BURN_GET(frame,at);
    int keep=left<right?left:right;
    BURN_PUT(frame,at,(uint32_t)((int8_t)v*keep/256&255)|(uint32_t)((v>>8&255)*left>>8)<<8|(uint32_t)((int8_t)(v>>16)*keep/256&255)<<16|(uint32_t)((v>>24)*right>>8)<<24);
}
/* Lines from to to, already written by Canon and not yet read. The gate stands still on the
 * screen, so it moves in the frame when the readers start b->shift lines further on. */
static void burn_paint(struct burn *b,void *frame,int from,int to) {
    for(int n=0;n<b->count;n++) {
        const struct burn_item *m=&b->item[n];
        int y=m->y<from?from:m->y,end=m->y+m->h<to?m->y+m->h:to;
        uint32_t v=(uint32_t)m->gray<<8|(uint32_t)m->gray<<24;
        for(;y<end;y++) {
            int edge=y<b->shift?0:b->edge[y-b->shift];
            int x=m->x<edge?edge:m->x,stop=m->x+m->w;
            if(stop>BURN_W-edge) stop=BURN_W-edge;
            if(x>=stop) continue;
            if(!m->keep) burn_fill(frame,y*BURN_W+x,stop-x,v);
            else for(;x<stop;x++) BURN_PUT(frame,y*BURN_W+x,burn_blend(BURN_GET(frame,y*BURN_W+x),m->gray,m->keep,m->half));
        }
    }
    /* The last lines on the screen lie behind the frame when the picture is up. */
    for(int y=from;y<(to==BURN_H?to+b->shift:to);y++) {
        int row=y*BURN_W,edge=y<b->shift?0:b->edge[y-b->shift],by=y<BURN_H?b->tear[y]:0;
        if(by) {
            int n=BURN_W-2*edge-by;
            for(int i=0;i<n;i++) b->line[i]=BURN_GET(frame,row+edge+i);
            for(int i=0;i<n;i++) BURN_PUT(frame,row+edge+by+i,b->line[i]);
            burn_fill(frame,row+edge,by,BURN_BLACK);
        }
        if(edge && !b->barred) {burn_fill(frame,row,edge,BURN_BLACK);burn_fill(frame,row+BURN_W-edge,edge,BURN_BLACK);}
        if(b->kind==BURN_8 && edge && edge<BURN_W/2)    /* the gate is not quite in focus */
            {burn_soft(frame,row+edge,80,150);burn_soft(frame,row+BURN_W-1-edge,150,80);}
    }
}
