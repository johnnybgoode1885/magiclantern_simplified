#pragma once
/* Looks in photos and movies. Only the worker calls into this file, except
 * for files_ready, which the GUI reads. */
static struct {
    uint32_t base;              /* table that holds our look, 0 if none */
    int id;
    uint32_t stock[TABLE_WORDS],ours[TABLE_WORDS],next[TABLE_WORDS];
    uint32_t copy[WORDS];
    /* Tables can become equal, as in black and white. Remember where each
     * live copy came from for as long as it is what we wrote. */
    int source[LIVE_TABLES];
    uint32_t sum[LIVE_TABLES];
} *files;
/* Something else may change the live copies (the lamp in burn_movie.h): 1 stop, 0 go on. */
#ifndef FILES_HOLD
#define FILES_HOLD(on)
#endif
static volatile int files_ready;
static unsigned files_checked,files_waiting;
enum { LOOK_VHS=4 };                                 /* BURN_VHS of burn.h */
enum { CHECK_MS=1000, BUSY_MS=3000 };
enum { FILES_STALE=-2 };                                /* apply again, also without a look (-1) */

/* Give a photo in progress time to finish, but never wait for good. */
static int files_busy(void) {
    if(RECORDING) return 1;
    if(!lens_info.job_state) {files_waiting=0;return 0;}
    unsigned now=get_ms_clock();
    if(!files_waiting) files_waiting=now|1;
    return (int)(now-files_waiting)<BUSY_MS;
}

static uint32_t mix_word(uint32_t sum,uint32_t v) {return (sum<<5|sum>>27)*33u+v;}

/* Swap whole tables, only between contents we know. Canon loads them under
 * the same lock. Returns NULL when done, else the reason. */
static const char *files_swap(const struct look *look,int id) {
    uint32_t base=lucky_base();
    if(!base) return "Color tables not found";
    struct semaphore *sem=(struct semaphore *)(uintptr_t)RD(LUCKY_STATE+4);
    int ours=files->base==base && tables_equal(base,files->ours);
    if(!ours) {
        files->base=0;
        for(int k=0;k<TABLES;k++) {
            uint32_t *t=files->next+k*WORDS;
            for(int i=0;i<WORDS;i++) t[i]=RD(table_at(base,k)+4*i);
            if(!canon_table(t)) return "Color tables not stock";
        }
        memcpy(files->stock,files->next,sizeof(files->stock));
        memcpy(files->ours,files->next,sizeof(files->ours));
        if(!look) return NULL;
    }
    memcpy(files->next,files->stock,sizeof(files->next));
    if(look) for(int k=0;k<TABLES;k++)
        for(int r=0;r<10;r++) for(int g=0;g<10;g++) for(int b=0;b<10;b++) {
            uint32_t *w=files->next+k*WORDS+node(r,g,b);
            *w=film_word(*w,look);
        }

    if(take_semaphore(sem,200)) return "Color tables busy";
    if(files_busy() || lucky_base()!=base || !tables_equal(base,files->ours)) {
        give_semaphore(sem);
        return "Color tables busy";
    }
    for(int k=0;k<TABLES;k++) table_write(table_at(base,k),files->next+k*WORDS);
    /* Show it now instead of at the next exposure or setting change. */
    if(lv) FILES_HOLD(1);
    if(lv) for(int i=0;i<LIVE_TABLES;i++) {
        uint32_t at=live_table(i);
        if(!at) continue;
        uint32_t sum=1;
        for(int n=0;n<WORDS;n++) sum=mix_word(sum,files->copy[n]=RD(at+4*n));
        int k=ours && files->source[i]>=0 && files->sum[i]==sum?files->source[i]:live_source(files->copy,files->ours);
        files->source[i]=k;
        if(k<0) continue;
        sum=1;
        for(int n=0;n<WORDS;n++) {
            uint32_t v=live_word(files->copy[n],files->ours[k*WORDS+n],files->next[k*WORDS+n]);
            WR(at+4*n,v);sum=mix_word(sum,v);
        }
        files->sum[i]=sum;
    }
    FILES_HOLD(0);
    give_semaphore(sem);
    memcpy(files->ours,files->next,sizeof(files->ours));
    files->base=look?base:0;
    files->id=id;
    return NULL;
}

/* The movie modes in which Motion draws: Full HD up to 30p. */
static int motion_mode(void) {
    return is_movie_mode() && video_mode_resolution==0 && video_mode_fps>=20 && video_mode_fps<=30;
}

/* Bring the tables to the chosen look, or to stock without one. */
static void files_poll(int allowed) {
    files_ready=0;
    if(!allowed) bypass=0;
    if(load_request && !RECORDING && !stop && !ml_shutdown_requested) {
        int i=load_request-1;load_request=0;
        if((unsigned)i<4) load_cube(i);
        if(files) files->id=FILES_STALE;
    }
    struct look look;
    const char *name="Original";
    int id=allowed && !bypass?choose_look(&look,&name):-1;
    /* A video recorder holds no film. In the source tables the tones also survive Canon's reload of
     * the live ones, every 0.4 s: that made one frame in ten darker. */
    if(allowed && !bypass && motion_kind==LOOK_VHS && motion_mode()) {
        look=(struct look){.mono=monochrome,.tape=1};name="VHS tape";id=0x60000000+!!monochrome;
    }
    if(id<0 && !(files && files->base)) {
        if(allowed) {status=name;files_ready=bypass;}
        else if(files) {free(files);files=NULL;status="Off";}
        return;
    }
    if(files_busy()) {
        if(RECORDING) status=files && files->base && files->id==id?name:"Locked while recording";
        return;
    }
    if(!files) {
        files=malloc(sizeof(*files));
        if(!files) {status="No memory";enabled=0;return;}
        files->base=0;files->id=FILES_STALE;
        for(int i=0;i<LIVE_TABLES;i++) files->source[i]=-1;
        files_checked=get_ms_clock()-CHECK_MS;
    }
    unsigned now=get_ms_clock();
    if(files->base && files->id==id) {
        if(now-files_checked>=CHECK_MS) {
            files_checked=now;
            /* Canon loaded its tables again. Apply the look once more. */
            if(lucky_base()!=files->base || !tables_equal(files->base,files->ours)) files->id=FILES_STALE;
        }
        if(files->id==id) {status=name;files_ready=1;return;}
    }
    /* After a refusal, wait before trying again. */
    static unsigned refused;
    if(refused && (int)(now-refused)<CHECK_MS) return;
    refused=0;
    const char *error=files_swap(id<0?NULL:&look,id);
    if(error) {status=error;refused=now|1;return;}
    if(id>=0) changes++; else restored++;
    files_checked=now;
    status=name;
    files_ready=allowed;
}
/* SET + dial works in 1x Live View without a menu, as with the LCD look. */
static int files_keys(void) {
    return files_ready && enabled && lv && !lv_paused && !RECORDING && lv_dispsize==1 &&
        !gui_menu_shown() && display_is_on() && !gui_state;
}
