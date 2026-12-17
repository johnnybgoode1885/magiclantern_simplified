static MENU_UPDATE_FUNC(pace_length)
{
    if (!sequence.interval_ms || !sequence.count || !pace.fps) { MENU_SET_VALUE("--"); return; }
    unsigned cs=(sequence.count*100+pace.fps/2)/pace.fps;
    MENU_SET_VALUE("%u.%02u s at %u fps",cs/100,cs%100,pace.fps);
}

static MENU_UPDATE_FUNC(pace_finish)
{
    unsigned seconds=interval_eta(&pace,&sequence);
    if (!seconds) { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE("%u:%02u:%02u",seconds/3600,seconds/60%60,seconds%60);
}

static MENU_UPDATE_FUNC(pace_spread)
{
    if (!sequence.interval_ms || sequence.count<2) { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE("%u to %u ms",pace.shortest,pace.longest);
    MENU_SET_RINFO("%u long",pace.late);
}

static MENU_UPDATE_FUNC(pace_slip)
{
    if (!sequence.interval_ms || sequence.count<2) { MENU_SET_VALUE("--"); return; }
    int64_t drift=interval_drift(&pace,&sequence);
    uint64_t ms=drift<0 ? -drift : drift;
    MENU_SET_VALUE("%s%u.%03u s",drift<0?"-":"+",(unsigned)(ms/1000),(unsigned)(ms%1000));
}

static MENU_UPDATE_FUNC(pace_jump)
{
    if (!pace.pairs) { MENU_SET_VALUE("--"); return; }
    unsigned ev=(pace.jump*100+4)/8;
    MENU_SET_VALUE("%u.%02u EV",ev/100,ev%100);
    if (pace.file) MENU_SET_RINFO("At %04u",pace.file);
    if (pace.pairs+1<sequence.count) MENU_SET_RINFO("Partial");
}

static struct menu_entry pace_menu[]={{
    .name="Timelapse review", .icon_type=IT_ALWAYS_ON,
    .help="Q for Photo sequence in interval mode. Based on counters.",
    .children=(struct menu_entry[]){
        { .name="Playback so far", .update=pace_length, .icon_type=IT_ALWAYS_ON,
          .help="Observed shots at the playback FPS selected at start." },
        { .name="Time remaining", .update=pace_finish, .icon_type=IT_ALWAYS_ON,
          .help="Estimate at last shot from mean spacing. H:MM:SS." },
        { .name="Spacing range", .update=pace_spread, .icon_type=IT_ALWAYS_ON,
          .help="Min and max. Long means more than 1.5 times planned." },
        { .name="Schedule drift", .update=pace_slip, .icon_type=IT_ALWAYS_ON,
          .help="Since first counter update. Positive means late." },
        { .name="Largest EV step", .update=pace_jump, .icon_type=IT_ALWAYS_ON,
          .help="Largest adjacent exposure change. Check EXIF for flicker.",
          .help2="Partial excludes pairs with missing exposure reports." },
        MENU_EOL,
    }
}};
