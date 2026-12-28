#pragma once
static int applied=-1, applied_mode;
enum { LATCH_FRAMES=3, STOCK_FRAMES=5, RESTORE_FRAMES=15, STALL_MS=1500, UNLOAD_MS=5000,
       HOLD_FRAMES=50, MAX_LOSSES=3 };
static int settling;
static int16_t current_matrix[9], previous_matrix[9];
static int previous_valid;
static unsigned changes,restored;
static const char *status="Off";

enum { INACTIVE, PHOTO, MOVIE };
static int view(int report) {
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
static int active(int report) {return lcd_only?view(report):INACTIVE;}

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
static unsigned stalled_buffer;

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

/* Canon owns the panel again. Keep the preview enabled so the look can
 * return once stock color is confirmed. */
static void release(const char *reason) {
    previous_valid=0;
    applied=-1;
    settling=0;
    restore_state=IDLE;
    watch.mode=INACTIVE;
    status=failure?failure:reason;
    failure=NULL;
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
    /* After a stall, wait for the feed before checking or writing again. */
    if(stalled_buffer) {
        unsigned p=RD(0x3c938);
        if(!p || p==stalled_buffer) return;
        stalled_buffer=0;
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
     * underway finish, but never extend it for a failed observation.
     * Only a look of ours that survives its reset needs a restart. */
    if((transitions>=RESTORE_FRAMES && !watch.frames) ||
       transitions>=RESTORE_FRAMES+STOCK_FRAMES-1) {
        if(recognized_matrix()!=UNKNOWN) fault();
        else release("Non-stock panel");
        return;
    }
    /* A mode change can stop the feed for longer than this. */
    if((unsigned)get_ms_clock()-last_transition>=STALL_MS) {
        stalled_buffer=RD(0x3c938);
        restore_state=DEFERRED;
        watch.mode=INACTIVE;
        status="Restore pending";
    }
}

static void disable_look(const char *reason) {
    failure=reason;
    enabled=0;
    hide();
}
/* Canon reprograms the panel during a mode change, sometimes before the
 * mode properties update. Try again, but give up if the look never holds. */
static unsigned losses;
static void lose_look(const char *reason) {
    if(++losses>MAX_LOSSES) disable_look(reason);
    else hide();
}
/* Custom LUT: the built-in LUTs, then LOOK1 to LOOK4 on the card. */
static int card_slot(void) {return lut_pick-LUTS;}
static int current(void) {
    if(family==0) return (unsigned)stock%STOCKS;
    if(family==1) return STOCKS+(unsigned)recipe%SONY;
    if(family==2 && (unsigned)lut_pick<LUTS) return STOCKS+SONY+lut_pick;
    if(family==3) return STOCKS+SONY+LUTS+(unsigned)process%PROCESSES;
    return BUILTINS;
}
static const char *custom_note="Loading LUT";
static struct own own;
/* A new stock or age sets the haze and grain that go with it. A value changed by hand
 * stays until then. */
static void follow_haze(const char *name,int key) {
    int now=(key*(EXPIRED_MAX+1)+limit(expired,0,EXPIRED_MAX))*2+!!monochrome;
    if(haze_for==now) return;
    haze=own_haze(name,monochrome||own.gray,limit(expired,0,EXPIRED_MAX));
    grain=own_grain(name,limit(expired,0,EXPIRED_MAX));
    haze_for=now;
}
/* Table and id of the picked stock, or -1 with the reason in name. When the
 * pick changes, the sliders and halation move to what the stock does. */
static int pick(struct lut *lut,const char **name) {
    static int own_key=-1;
    int i=current(),key=i;
    if(i<STOCKS) {
        *lut=(struct lut){9,stocks[i].rgb};*name=stocks[i].name;
    } else if(i<BUILTINS) {
        int row=i-STOCKS;
        if(last_recipe!=row) {recipe_table(row,sony);last_recipe=row;}
        *lut=(struct lut){9,sony};*name=row<SONY?recipes[row].name:mix_name(row-SONY);
    } else {
        if(!custom.rgb || loaded!=card_slot()) {
            own_key=-1;*name=custom_note;
            if(monochrome) follow_haze("",key);
            return -1;
        }
        *lut=custom;*name="Custom LUT";key+=loaded;
    }
    if(own_key!=key) {own=measure(*lut);own_key=key;}
    /* Saved slider IDs predate the expanded shelf. Keep the original nine
     * and every other engine in their old slots. Runtime keys stay dense. */
    int saved=key<9?key:key<STOCKS?1000+key:key-STOCKS+9;
    if(preset!=saved) {
        warmth=own.warmth;saturation=own.saturation;contrast=own.contrast;halation=stock_halation(i);
        preset=saved;
    }
    follow_haze(*name,saved);
    return key;
}
/* The look picked in the menu. Returns its id, or -1 with the reason in name. */
static int choose_look(struct look *look,const char **name) {
    *look=(struct look){.mono=monochrome};
    int i=pick(&look->lut,name);
    int old=limit(expired,0,EXPIRED_MAX);
    int h=limit(haze,0,HAZE_MAX);
    look->expired=old || h;
    if(look->expired && (look->mono || i>=0)) age_curves(look->age,*name,look->mono||own.gray,old,h);
    if(look->mono) {*name="Monochrome";return 0x40000000+old*(HAZE_MAX+1)+h;}
    if(i<0) return -1;
    int a=(unsigned)amount<=4?amount:4;
    int w=step_limit(warmth),s=step_limit(saturation),c=step_limit(contrast);
    look->strength=a*64;
    look->warmth=w-own.warmth;
    look->saturation=gain(s,own.saturation);
    look->contrast=gain(c,own.contrast);
    if(!a && !old && !h && !look->warmth && !look->saturation && !look->contrast) {*name="Original";return -1;}
    return (((((i*5+a)*11+w+5)*11+s+5)*11+c+5)*(EXPIRED_MAX+1)+old)*(HAZE_MAX+1)+h;
}
static void poll(void){
    if(restore_state==FAILED) {enabled=0;return;}
    int mode=active(restore_state==IDLE);
    int inactive=!mode || (applied>=0 && mode!=applied_mode);
    if(inactive) {
        shortcut_ready=BLOCKED;
        bypass=0;
        losses=0;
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
            lose_look(settling?"Look not latched":"LCD changed");
            return;
        }
        settling=0;
        previous_valid=0;
        if(transitions>=HOLD_FRAMES) losses=0;
        shortcut_ready=READY;
    }
    int i=current(),mono=monochrome;
    struct look look;
    const char *name="Original";
    int id=choose_look(&look,&name);
    if(id<0){
        if(applied>=0) hide();
        else status=name;
        return;
    }
    if(applied==id) {
        if(status!=name) status=name;
        return;
    }
    int16_t m[9]={2048,0,0,0,0,0,0,0,0};
    if(!mono) fit_matrix(m,look.lut,look.strength,look.warmth,look.saturation,look.contrast,look.expired?(const int16_t (*)[AGE_NODES])look.age:NULL);
    if(active(0)!=mode || bypass || mono!=monochrome || i!=current()) return;
    if(applied>=0 && !panel_matches(current_matrix)) {lose_look("LCD changed");return;}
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
