#pragma once
static int applied=-1, applied_mode;
enum { LATCH_FRAMES=3, STOCK_FRAMES=5, RESTORE_FRAMES=15, STALL_MS=1500, UNLOAD_MS=5000 };
static int settling;
static int16_t current_matrix[9], previous_matrix[9];
static int previous_valid;
static unsigned changes,restored;
static const char *status="Off";

enum { INACTIVE, PHOTO, MOVIE };
static int active(int report) {
    if(stop || ml_shutdown_requested || !enabled || !lv || lv_paused || RECORDING ||
       gui_menu_shown() || !display_is_on() || gui_state || RD(0x6fc0)) return INACTIVE;
    int movie=is_movie_mode();
    if(!movie && get_halfshutter_pressed()) return INACTIVE;
    if(lv_dispsize!=1 || (movie && (video_mode_fps!=25 || video_mode_resolution!=0))) {
        if(report) status=lv_dispsize!=1?"Use 1x LV":"Use FHD 25p";
        return INACTIVE;
    }
    if(!owner()) {
        if(report) status="Unsupported LCD path";
        return INACTIVE;
    }
    return movie ? MOVIE : PHOTO;
}

/* Count distinct buffer transitions, never repeated polls of a single frame.
 * Keep watching during compare so returning to a look needs no second wait. */
static struct {
    unsigned buffer, frames, last;
    int mode;
} watch;

static int confirmed(int mode) {
    unsigned p=RD(0x3c938);
    unsigned now=get_ms_clock();
    if(watch.mode!=mode || !p || now-watch.last>=STALL_MS) {
        watch.last=now;
        watch.mode=mode;
        watch.buffer=p;
        watch.frames=0;
        status="Checking LCD";
    } else if(p!=watch.buffer) {
        watch.last=now;
        watch.buffer=p;
        if(!stock_controls()) {
            watch.frames=0;
            status="Non-stock panel";
        }
        else if(watch.frames<STOCK_FRAMES) watch.frames++;
    }
    return watch.frames==STOCK_FRAMES;
}
/* The worker owns all state except the shortcut gate, read by the GUI. */
enum shortcut_gate { BLOCKED, READY, HELD_ONLY };
static volatile enum shortcut_gate shortcut_ready;
static int stalled;

/* Allow an existing SET gesture to select the next desired look while
 * Canon is still applying the last one. Do not start a fresh gesture. */
static int shortcut_allowed(const struct shortcut *s) {
    enum shortcut_gate gate=shortcut_ready;
    return (gate==READY || (gate==HELD_ONLY && s->held)) &&
           active(0) && RD(0x3c938)!=0;
}
enum restore_phase { IDLE, DEFERRED, VERIFYING, FAILED };
static enum restore_phase restore_state;
static const char *failure;
static unsigned transitions,previous_buffer;
enum matrix_id { UNKNOWN, CURRENT, PREVIOUS };
static enum matrix_id reset_target;
static unsigned last_transition;

static enum matrix_id recognized_matrix(void) {
    if(panel_matches(current_matrix)) return CURRENT;
    if(previous_valid && panel_matches(previous_matrix)) return PREVIOUS;
    return UNKNOWN;
}

static void start_window(void) {
    last_transition=get_ms_clock();
    previous_buffer=RD(0x3c938);
    transitions=0;
}
static int next_frame(unsigned p) {
    if(!p || p==previous_buffer) return 0;
    previous_buffer=p;
    last_transition=get_ms_clock();
    transitions++;
    return 1;
}

static void fault(void){
    restore_state=FAILED;
    shortcut_ready=BLOCKED;
    enabled=0;status="Restart camera";
    if(!stop && !ml_shutdown_requested) NotifyBox(3000,"Film simulation: restart camera");
}

static void begin_verification(int mode) {
    start_window();
    watch.mode=INACTIVE;
    confirmed(mode);
    restore_state=VERIFYING;
    status=failure?failure:"Restoring";
}

/* A switch can be interrupted while the previous matrix is still visible.
 * Both ordinary exits and deferred recovery must prove ownership before
 * resetting. Never infer it from the display route alone. */
static void hide(void){
    if(applied<0 || restore_state==FAILED) return;
    shortcut_ready=BLOCKED;
    if(!lv || lv_paused || !display_is_on() || RECORDING || !owner()) {
        restore_state=DEFERRED;
        watch.mode=INACTIVE;
        status="Restore pending";
        return;
    }
    int mode=is_movie_mode()?MOVIE:PHOTO;
    int entering=restore_state!=VERIFYING || watch.mode!=mode;
    if(entering) {
        reset_target=UNKNOWN;
        begin_verification(mode);
    }
    int frame=next_frame(RD(0x3c938));
    if(entering || frame) {
        enum matrix_id visible_id=recognized_matrix();
        if(visible_id!=UNKNOWN && visible_id!=reset_target) {
            if(!owner() || !lv || lv_paused || RECORDING || !display_is_on() ||
               recognized_matrix()!=visible_id) return;
            if(set_panel(NULL)) {fault();return;}
            if(visible_id==CURRENT) {
                settling=0;
                previous_valid=0;
            }
            reset_target=visible_id;
            begin_verification(mode);
            return;
        }
    }
    /* A stock read before a queued submission arrives is inconclusive.
     * Observe the entire recovery window if that submission is unresolved. */
    if(frame && confirmed(mode) && (!settling || transitions>=RESTORE_FRAMES)
       && stock_controls()) {
        previous_valid=0;
        applied=-1;
        settling=0;
        restore_state=IDLE;
        restored++;
        status=failure?failure:(bypass?"Original":"Restored");
        if(!active(0)) watch.mode=INACTIVE;
        else if(bypass) shortcut_ready=READY;
        failure=NULL;
        return;
    }
    /* Stock must appear within the recovery window. Let a run already
     * underway finish, but never extend it for a failed observation. */
    if((transitions>=RESTORE_FRAMES && !watch.frames) ||
       transitions>=RESTORE_FRAMES+STOCK_FRAMES-1 ||
       (unsigned)get_ms_clock()-last_transition>=STALL_MS) fault();
}

static void disable_look(const char *reason) {
    failure=reason;
    enabled=0;
    hide();
}
static int current(void) {
    if(family==0) return (unsigned)stock%STOCKS;
    if(family==1) return STOCKS+(unsigned)recipe%SONY;
    if(family==3) return STOCKS+SONY+(unsigned)minolta%MINOLTA_COUNT;
    return BUILTINS;
}
static void poll(void){
    if(restore_state==FAILED) {enabled=0;return;}
    int mode=active(restore_state==IDLE);
    int inactive=!mode || (applied>=0 && mode!=applied_mode);
    if(inactive) {
        shortcut_ready=BLOCKED;
        bypass=0;
    }
    if(restore_state!=IDLE) {hide();return;}
    /* A menu request may outlive both the menu and the restore. Service it
     * before reapplying a look, retaining the request during recording. */
    if(inactive || load_request){
        watch.mode=INACTIVE;
        shortcut_ready=BLOCKED;
        if(applied>=0) {hide();return;}
        if(load_request && !RECORDING && !stop && !ml_shutdown_requested){
            int i=load_request-1;load_request=0;
            if((unsigned)i<4) load_cube(i);
        }
        return;
    }
    if(applied<0 && !confirmed(mode)) {
        shortcut_ready=BLOCKED;
        return;
    }
    if(bypass) {
        if(applied>=0) hide();
        else {shortcut_ready=READY;status="Original";}
        return;
    }
    if(applied>=0) {
        /* A matching matrix can outlive the feed. Keep tracking the
         * completed buffer even after the hardware accepts the look. */
        unsigned p=RD(0x3c938);
        int moved=next_frame(p);
        if(!p || (!moved && (stalled ||
           (unsigned)get_ms_clock()-last_transition>=STALL_MS))) {
            shortcut_ready=BLOCKED;
            stalled=1;
            status="Waiting for LV";
            return;
        }
        stalled=0;
        if(!panel_matches(current_matrix)) {
            /* Canon can latch a submitted matrix on a later frame. */
            if(settling && transitions<LATCH_FRAMES) return;
            disable_look(settling?"Look not latched":"LCD changed");
            return;
        }
        settling=0;
        previous_valid=0;
        shortcut_ready=READY;
    }
    int i=current(),mono=monochrome;
    struct lut look;
    const char *name;
    if(mono) {look=(struct lut){0};name="Monochrome";}
    else if(i<STOCKS) {
        look=(struct lut){9,stocks[i].rgb};name=stocks[i].name;
    } else if(i<BUILTINS) {
        int key=i-STOCKS;
        if(last_recipe!=key) {recipe_table(key,sony);last_recipe=key;}
        look=(struct lut){9,sony};name=key<SONY?recipes[key].name:minolta_styles[key-SONY].name;
    } else {
        if(!custom.rgb || loaded!=slot) {hide();status="Load custom LUT";return;}
        look=custom;name="Custom LUT";
    }

    int a=(unsigned)amount<=4?amount:4;
    int w=warmth>=-5 && warmth<=5?warmth:0;
    int sat=saturation>=-5 && saturation<=5?saturation:0;
    int id=((i*5+a)*11+w+5)*11+sat+5;
    if(mono) id=100000;
    if(!mono && !a && !w && !sat){
        if(applied>=0) hide();
        else status="Original";
        return;
    }
    if(applied==id) {
        if(status!=name) status=name;
        return;
    }
    int16_t m[9]={2048,0,0,0,0,0,0,0,0};
    if(!mono) fit_matrix(m,look,a*64,w,sat);
    if(active(0)!=mode || bypass || mono!=monochrome || i!=current()) return;
    if(applied>=0 && !panel_matches(current_matrix)) {disable_look("LCD changed");return;}
    if(applied<0 && !stock_controls()) {watch.mode=INACTIVE;status="Non-stock panel";return;}
    if(!RD(0x3c938)) {
        shortcut_ready=BLOCKED;
        watch.mode=INACTIVE;
        stalled=1;
        return;
    }
    watch.mode=INACTIVE;
    if(shortcut_ready==READY) shortcut_ready=HELD_ONLY;
    stalled=0;
    previous_valid=applied>=0;
    if(previous_valid) memcpy(previous_matrix,current_matrix,sizeof(previous_matrix));
    applied_mode=mode;
    memcpy(current_matrix,m,sizeof(m));
    applied=id;
    settling=1;
    if(set_panel(current_matrix)){disable_look("Apply failed");return;}
    start_window();
    changes++;
    status=name;
}
