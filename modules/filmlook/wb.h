#pragma once
/* Film white balance. Sets the Kelvin a stock is made for when it is picked,
 * and puts the old setting back afterwards. Live View and photo properties
 * are kept apart, so a value the user changed by hand is never replaced
 * until the next stock is picked. Only the worker calls wb_poll. */
static CONFIG_INT("film.wb",wb_camera,0);           /* 0 film, 1 camera */
static CONFIG_INT("film.wb.set",wb_set,0);          /* Kelvin we set, 0 none */
static CONFIG_INT("film.wb.mode0",wb_mode0,-1);     /* before that, LV */
static CONFIG_INT("film.wb.k0",wb_k0,0);
static CONFIG_INT("film.wb.mode1",wb_mode1,-1);     /* before that, photo */
static CONFIG_INT("film.wb.k1",wb_k1,0);
static volatile int wb_now[4];                      /* mode, Kelvin, LV then photo */
static volatile unsigned wb_seen;
static int wb_key=-1;
static unsigned wb_sent,wb_waiting;
static volatile int wb_failed;
enum { WB_WAIT_MS=1500, WB_START_MS=3000 };

static void wb_event(int i,const void *data) {wb_now[i]=*(const int *)data;wb_seen|=1u<<i;}
static int wb_ours(int photo) {return wb_now[2*photo]==WB_KELVIN && wb_now[2*photo+1]==wb_set;}

static void wb_back(int photo,int mode,int kelvin) {
    if(!wb_ours(photo) || mode<0) return;
    if(kelvin>=KELVIN_MIN && kelvin<=KELVIN_MAX)
        prop_request_change(photo?PROP_WB_KELVIN_PH:PROP_WB_KELVIN_LV,&kelvin,4);
    prop_request_change(photo?PROP_WB_MODE_PH:PROP_WB_MODE_LV,&mode,4);
}
/* want: Kelvin of the picked stock, 0 to leave the camera's own setting. */
static void wb_poll(int want,int key) {
    unsigned now=get_ms_clock();
    if(wb_seen!=15 || ml_shutdown_requested || RECORDING || lens_info.job_state) return;
    if(wb_waiting) {
        /* The camera reports back through the properties. Until then the
         * values here are old and must not be saved as the user's own. */
        int done=wb_waiting==1?wb_ours(0) && wb_ours(1):
            (wb_mode0<0 || wb_now[0]==wb_mode0) && (wb_mode1<0 || wb_now[2]==wb_mode1);
        if(!done && now-wb_sent<WB_WAIT_MS) return;
        if(wb_waiting==1) wb_failed=!done;
        wb_waiting=0;
    }
    if(want) {
        if(wb_set && wb_key==key) return;
        if(!wb_set || !wb_ours(0)) {wb_mode0=wb_now[0];wb_k0=wb_now[1];}
        if(!wb_set || !wb_ours(1)) {wb_mode1=wb_now[2];wb_k1=wb_now[3];}
        int there=wb_set==want && wb_ours(0) && wb_ours(1);
        wb_set=want;wb_key=key;
        if(there) return;
        lens_set_kelvin(want);
        wb_sent=now;wb_waiting=1;
    } else if(wb_set) {
        /* Changed by hand since: nothing to bring back or wait for. */
        if(!wb_ours(0)) wb_mode0=wb_now[0];
        if(!wb_ours(1)) wb_mode1=wb_now[2];
        wb_back(0,wb_mode0,wb_k0);
        wb_back(1,wb_mode1,wb_k1);
        wb_set=0;wb_key=-1;wb_failed=0;
        wb_sent=now;wb_waiting=2;
    }
}
