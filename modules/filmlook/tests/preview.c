/* Host replay of the actual preview worker with synthetic firmware state. */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "../matrix.h"
#define WR(a,v) ((void)(a),(void)(v))
enum {MODULE_KEY_WHEEL_UP=5,MODULE_KEY_WHEEL_DOWN,MODULE_KEY_WHEEL_LEFT,MODULE_KEY_WHEEL_RIGHT,
      MODULE_KEY_PRESS_SET,MODULE_KEY_UNPRESS_SET};
#include "../keys.h"
static int stop,ml_shutdown_requested,enabled=1,lv=1,lv_paused,RECORDING,gui_state;
static int video_mode_fps=60,video_mode_resolution=1,lv_dispsize=1;
static int mock_movie,menu,route=1,stock_ok=1,half,fail_restore;
static unsigned mock_clock,buffer=1,writes,resets,warnings;
static unsigned frame_ms=40,elapsed,delay=2,pending;
static int16_t visible[9],queued[9];
static int reset_pending;
#define RD(x) ((x)==0x3c938 ? buffer : 0)
#define ABS(a) ((a)<0?-(a):(a))
#include "../lucky.h"
#include "../presets.h"
#define gui_menu_shown() menu
#define display_is_on() 1
#define is_movie_mode() mock_movie
#define get_halfshutter_pressed() half
#define owner() route
#define get_ms_clock() mock_clock
#define stock_controls() stock_ok
#define panel_matches(m) (!stock_ok && !memcmp(visible,m,sizeof(visible)))
#define NotifyBox(...) warnings++
static int set_panel(const int16_t *matrix) {
    assert(route && lv && !lv_paused && !RECORDING);
    if(matrix) {writes++;memcpy(queued,matrix,sizeof(queued));}
    else resets++;
    reset_pending=!matrix;
    pending=delay;
    return 0;
}
static int lcd_only=1;
static int family,stock,recipe,process,lut_pick,amount=4,warmth,saturation,monochrome,contrast,halation,expired,haze,haze_for=-1,grain,preset=-1;
static int loaded=-1,last_recipe=-1,bypass,load_request;
static unsigned char sony[729][3];
static struct lut custom;
static unsigned loads;
static void load_cube(int i) {
    assert(!RECORDING && stock_ok && i==0);
    loads++;
}
#include "../preview.h"

static void frames(unsigned n) {
    while(n) {
        mock_clock+=10;
        elapsed+=10;
        if(elapsed>=frame_ms) {
            elapsed=0;
            n--;
            buffer=buffer%3+1;
            if(pending && !--pending) {
                if(!reset_pending) {memcpy(visible,queued,sizeof(visible));stock_ok=0;}
                else if(!fail_restore) stock_ok=1;
            }
        }
        poll();
    }
}
static void expect_live(void) {
    frames(8);
    assert(applied>=0 && shortcut_ready && panel_matches(current_matrix) && enabled);
}
static void shortcuts(void) {
    struct shortcut s={0};
    unsigned down=shortcut_key(4),up=shortcut_key(5);
    assert(action_for(&s,down,shortcut_ready,1)==PASS);
    assert(action_for(&s,up,1,2)==PASS);
    assert(action_for(&s,down,1,3)==EAT);
    assert(action_for(&s,shortcut_key(0x32),1,9000)==PASS);
    assert(action_for(&s,up,1,9001)==EAT);
    assert(action_for(&s,up,1,9002)==PASS);
    assert(action_for(&s,down,1,9010)==EAT && action_for(&s,up,1,9050)==COMPARE);
    assert(action_for(&s,down,1,9100)==EAT);
    assert(action_for(&s,shortcut_key(0x33),1,9110)==PREV);
    assert(action_for(&s,up,1,9120)==EAT);
    assert(advance(0,-1,STOCKS)==STOCKS-1);
}
static enum action key_event(struct shortcut *s,unsigned param) {
    return action_for(s,shortcut_key(param),shortcut_allowed(s),mock_clock);
}

static void rapid_dial(void) {
    struct shortcut s={0},fresh={0};
    unsigned before=writes;
    int initial=stock;
    assert(key_event(&s,4)==EAT);
    assert(key_event(&s,3)==NEXT);
    stock=advance(stock,1,STOCKS);
    poll();
    assert(settling && writes==before+1 && key_event(&fresh,4)==PASS);
    frames(1);
    assert(key_event(&s,3)==NEXT);
    stock=advance(stock,1,STOCKS);
    poll();
    assert(key_event(&s,0x32)==NEXT);
    stock=advance(stock,1,STOCKS);
    assert(writes==before+1);
    frames(2);
    assert(writes==before+2 && settling);
    frames(1);
    assert(!settling && panel_matches(current_matrix));
    assert(key_event(&s,2)==PREV);
    stock=advance(stock,-1,STOCKS);
    poll();
    assert(key_event(&s,5)==EAT);
    assert(!bypass && key_event(&s,3)==PASS);
    frames(2);
    assert(writes==before+3 && !settling && panel_matches(current_matrix));
    stock=initial;
    expect_live();
}

static void interrupted_feed(int missing) {
    struct shortcut s={0};
    unsigned before=writes,old=buffer;
    if(missing) {
        buffer=0;
        assert(!shortcut_allowed(&s));
        poll();
        assert(!shortcut_ready);
    }
    for(unsigned t=0;t<STALL_MS+100;t+=10) {mock_clock+=10;poll();}
    assert(!shortcut_ready && key_event(&s,4)==PASS);
    stock^=1;
    poll();
    assert(writes==before && !warnings);
    buffer=old;
    poll();
    assert(!shortcut_ready && writes==before);
    frames(1);
    assert(writes==before+1 && settling);
    frames(2);
    assert(shortcut_allowed(&s) && panel_matches(current_matrix));
}

/* Canon's mode setup bypasses the panel bank and drops anything queued. */
static void canon_setup(void) {
    memset(visible,0,sizeof(visible));
    stock_ok=1;pending=0;
}

static void mode_changes(void) {
    unsigned w=writes,z=resets;
    mock_movie=1;video_mode_fps=25;video_mode_resolution=0;
    frames(10);expect_live();assert(applied_mode==MOVIE);

    /* FHD to 4K and back. LV drops out and the panel route changes. */
    z=resets;
    lv=0;poll();assert(restore_state==DEFERRED && enabled);
    canon_setup();route=0;video_mode_resolution=1;lv=1;
    frames(100);assert(enabled && !warnings && restore_state==DEFERRED);
    lv=0;frames(5);route=1;video_mode_resolution=0;lv=1;
    frames(12);expect_live();assert(resets==z && !warnings);

    /* Canon resets the panel before the mode properties change. */
    canon_setup();frames(3);assert(enabled);
    video_mode_resolution=1;route=0;frames(20);assert(enabled && !warnings);
    video_mode_resolution=0;route=1;frames(12);expect_live();
    assert(resets==z && !warnings);

    /* A second setup pass swallows a look submitted on arrival. */
    menu=1;frames(8);menu=0;poll();frames(5);assert(settling);
    canon_setup();frames(30);expect_live();assert(!warnings);

    /* The feed freezes for five seconds with the route still valid. */
    w=writes;z=resets;
    video_mode_resolution=1;
    for(int i=0;i<500;i++) {mock_clock+=10;poll();}
    assert(enabled && !warnings && restore_state==DEFERRED);
    assert(writes==w && resets<=z+1);
    canon_setup();video_mode_resolution=0;
    frames(20);expect_live();assert(!warnings);

    /* Non-stock color after the change is left alone, then recovers. */
    canon_setup();stock_ok=0;w=writes;z=resets;
    frames(60);
    assert(enabled && applied<0 && restore_state==IDLE && !warnings);
    assert(writes==w && resets==z && !strcmp(status,"Non-stock panel"));
    stock_ok=1;frames(6);expect_live();

    /* A look that never holds gives up without asking for a restart. */
    frames(HOLD_FRAMES);assert(!losses);
    for(int i=0;i<=MAX_LOSSES;i++) {
        assert(enabled);
        canon_setup();frames(2);
        for(int n=0;n<40 && enabled && !(restore_state==IDLE && applied>=0 && !settling);n++) frames(1);
    }
    frames(10);
    assert(!enabled && !warnings && applied<0 && !strcmp(status,"LCD changed"));
    enabled=1;frames(6);expect_live();
    mock_movie=0;frames(8);expect_live();
}

int main(void) {
    assert(STOCKS>1);
    route=0;frames(10);assert(!writes);
    route=1;lv_dispsize=5;frames(10);assert(!writes);
    lv_dispsize=1;stock_ok=0;frames(10);assert(!writes);
    stock_ok=1;
    for(int i=0;i<50;i++) poll();
    frames(4);assert(!writes);
    shortcuts();
    frames(1);assert(writes==1 && applied_mode==PHOTO && !shortcut_ready);
    frames(1000);assert(writes==1 && !resets && shortcut_ready);
    for(frame_ms=40;frame_ms<=100;frame_ms+=60) {
        stock^=1;poll();frames(1);assert(settling && !panel_matches(current_matrix));
        frames(1);assert(!settling && enabled);
        bypass=1;poll();assert(restore_state==VERIFYING);
        frames(5);assert(applied>=0);
        frames(1);assert(restored==resets && applied<0 && !warnings);
        bypass=0;poll();assert(pending && applied>=0);
        expect_live();
    }
    frame_ms=40;
    rapid_dial();
    interrupted_feed(0);
    interrupted_feed(1);
    unsigned count=resets;
    lv=0;poll();assert(restore_state==DEFERRED && !warnings && applied>=0);
    lv=1;stock_ok=1;poll();frames(5);assert(resets==count && applied<0);
    expect_live();
    lv_paused=1;frames(50);assert(resets==count && !warnings);
    lv_paused=0;poll();count++;assert(resets==count);
    route=0;poll();assert(restore_state==DEFERRED);
    frames(5);route=1;poll();frames(5);assert(resets==count && applied<0);
    expect_live();
    half=1;poll();count++;assert(resets==count);
    frames(8);assert(applied<0);
    half=0;expect_live();
    /* Interrupt before a new look latches. On return the panel is initially
     * stock, then the queued look arrives and must be reset exactly once. */
    menu=1;frames(8);menu=0;poll();frames(5);assert(settling && stock_ok);
    lv=0;poll();lv=1;poll();count=resets;
    frames(2);assert(resets==count+1);
    frames(6);assert(applied<0 && stock_ok && !warnings);
    expect_live();
    mock_movie=1;frames(10);assert(applied<0);
    video_mode_fps=25;video_mode_resolution=0;
    expect_live();assert(applied_mode==MOVIE);
    lv_dispsize=5;poll();assert(restore_state==VERIFYING);
    frames(10);assert(applied<0);
    lv_dispsize=1;expect_live();
    mock_movie=0;poll();assert(restore_state==VERIFYING);
    frames(6);expect_live();assert(applied_mode==PHOTO);
    RECORDING=1;frames(10);assert(restore_state==DEFERRED);
    RECORDING=0;poll();frames(6);expect_live();
    menu=1;frames(8);assert(applied<0);
    menu=0;monochrome=1;expect_live();assert(visible[0]==2048 && !visible[4]);
    monochrome=0;amount=0;frames(8);assert(warmth==own.warmth);assert(applied<0);
    family=2;lut_pick=LUTS;amount=4;frames(8);assert(!strcmp(status,"Loading LUT"));
    family=0;expect_live();
    /* An unexpected panel must never receive a stock write. */
    count=resets;
    visible[0]^=1;poll();frames(6);
    assert(enabled && resets==count && !stock_ok && !shortcut_ready);
    stock_ok=1;frames(5);
    assert(applied<0 && resets==count);
    expect_live();

    /* Close the menu before restoration completes. Load exactly once. */
    menu=1;poll();load_request=1;menu=0;frames(20);
    assert(loads==1 && !load_request && applied>=0);
    menu=1;poll();load_request=1;menu=0;RECORDING=1;frames(10);
    assert(loads==1 && load_request);
    RECORDING=0;frames(20);assert(loads==2 && !load_request);
    expect_live();

    /* Compare must release SET if stock validation fails. */
    bypass=1;poll();frames(6);assert(shortcut_ready);
    stock_ok=0;frames(10);assert(!shortcut_ready && bypass);
    stock_ok=1;frames(4);assert(!shortcut_ready);
    frames(1);assert(shortcut_ready);
    bypass=0;poll();assert(!shortcut_allowed(&(struct shortcut){0}));
    expect_live();

    /* Drop the queued second look on LV exit. The first still belongs to us. */
    count=resets;stock^=1;poll();assert(previous_valid && settling);
    lv=0;poll();pending=0;lv=1;poll();frames(15);
    assert(applied<0 && stock_ok && resets==count+1 && !warnings);
    expect_live();

    /* An interrupted submission latches after five apparently clean frames. */
    menu=1;frames(8);menu=0;delay=6;poll();frames(5);
    assert(settling && pending==6);
    count=resets;lv=0;enabled=0;poll();lv=1;poll();frames(5);
    assert(applied>=0 && stock_ok && resets==count);
    frames(1);assert(!stock_ok && resets==count+1);
    frames(30);assert(stock_ok && applied<0 && !warnings);
    enabled=1;delay=2;expect_live();

    family=2;
    for(lut_pick=0;lut_pick<LUTS;lut_pick++) {
        poll();
        frames(3);
        assert(shortcut_ready && panel_matches(current_matrix));
        assert(!strcmp(status,film_luts[lut_pick].name));
    }
    family=0;
    expect_live();

    /* Five stock observations at slow cadence can exceed 1.5 seconds. */
    frame_ms=300;bypass=1;poll();frames(6);
    assert(applied<0 && stock_ok && !warnings && shortcut_ready);
    bypass=0;expect_live();frame_ms=40;

    menu=1;frames(8);menu=0;delay=5;poll();frames(5);assert(settling);
    delay=2;frames(3);assert(enabled && restore_state==VERIFYING);
    frames(30);assert(!warnings);expect_live();
    mode_changes();
    /* Stock first seen on the last allowed frame still needs four more. */
    delay=RESTORE_FRAMES;bypass=1;poll();frames(RESTORE_FRAMES);
    assert(stock_ok && applied>=0 && !warnings);
    frames(STOCK_FRAMES-1);assert(applied<0 && !warnings && shortcut_ready);
    delay=2;bypass=0;expect_live();
    fail_restore=1;bypass=1;poll();frames(15);
    assert(!enabled && warnings==1 && restore_state==FAILED && applied>=0);
    frames(20);assert(warnings==1);
    enabled=1;restore_state=IDLE;applied=-1;stock_ok=1;fail_restore=0;
    lcd_only=0;writes=0;frames(50);assert(!writes && !shortcut_ready);
    puts("Native preview transitions passed");
}
