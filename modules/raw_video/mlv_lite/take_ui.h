static struct take_policy policy;
static int timer_choice, loss_choice;
static struct {
    const char *format;
    unsigned frames, losses, failures, reason, kbps, stall_us, mib;
    unsigned lj, audio_drops, rate, gaps;
    enum take_audio_state audio;
} take_report;

static void take_finish(const char *format, unsigned frames, unsigned losses,
                        unsigned failures, unsigned reason)
{
    take_report = (typeof(take_report)){format,frames,losses,failures,reason,
        write_kbps(),write_us_max,(unsigned)(write_bytes>>20),0,0,0,0,TA_OFF};
}

static MENU_UPDATE_FUNC(take_summary)
{
    if (session_active) MENU_SET_VALUE("Busy");
    else if (!take_report.format) MENU_SET_VALUE("--");
    else MENU_SET_VALUE("%s %u saved",take_report.format,take_report.frames);
}

static MENU_UPDATE_FUNC(take_health)
{
    if (session_active || !take_report.format) { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE("%u lost, %u failed",take_report.losses,take_report.failures);
    if (take_report.reason==TAKE_LOSS) MENU_SET_RINFO("Loss stop");
    if (take_report.reason==TAKE_TIMER) MENU_SET_RINFO("Timed stop");
}

static MENU_UPDATE_FUNC(take_writes)
{
    if (session_active || !take_report.format) { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE("%u.%u MB/s, %u ms max",take_report.kbps/1000,
                   take_report.kbps/100%10,take_report.stall_us/1000);
    MENU_SET_RINFO("%u MiB",take_report.mib);
}

static MENU_UPDATE_FUNC(take_sound)
{
    static const char *states[] = {"Off", "Missing", "Incomplete", "Padded", "Length OK"};
    if (session_active || !take_report.lj) { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE("%s", states[take_report.audio]);
    if (take_report.audio_drops) MENU_SET_RINFO("%u drops", take_report.audio_drops);
}

static MENU_UPDATE_FUNC(take_rate)
{
    if (session_active || !take_report.lj || !take_report.rate) { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE("%u.%u MB/s", take_report.rate/1000, take_report.rate/100%10);
    MENU_SET_RINFO("%u gaps", take_report.gaps);
}

static struct menu_entry take_rows[] = {
    { .name="Take timer", .priv=&timer_choice, .max=8,
      .choices=CHOICES("OFF","5 s","10 s","15 s","30 s","1 min","2 min","5 min","10 min"),
      .help="Stop local RAW-only 1080p after the selected elapsed time.",
      .help2="REC timer counts down. Allow for capture and card drain." },
    { .name="Stop on loss", .priv=&loss_choice, .max=3,
      .choices=CHOICES("OFF","1 frame","3 frames","10 frames"),
      .help="Stop local RAW-only 1080p on cumulative detected losses.",
      .help2="Both limits apply from next take. Canon and USB unaffected." },
    { .name="Last take", .update=take_summary, .icon_type=IT_ALWAYS_ON,
      .help="Most recent completed RAW session this boot." },
    { .name="Frame report", .update=take_health, .icon_type=IT_ALWAYS_ON,
      .help="Reported losses and failed frame writes. Excludes deliberate skips." },
    { .name="Video writes", .update=take_writes, .icon_type=IT_ALWAYS_ON,
      .help="Timed video throughput and longest video write.",
      .help2="MiB includes audio blocks. Card and encoder rates differ." },
    { .name="Clip rate", .update=take_rate, .icon_type=IT_ALWAYS_ON,
      .help="LJ92 video and sound bytes per second of saved clip time.",
      .help2="Gaps count long frame intervals. See Frame report for losses." },
    { .name="Audio report", .update=take_sound, .icon_type=IT_ALWAYS_ON,
      .help="LJ92 audio length and dropped callbacks. Padded means silence added.",
      .help2="Matching length alone cannot confirm sound synchronization." },
    MENU_EOL,
};
