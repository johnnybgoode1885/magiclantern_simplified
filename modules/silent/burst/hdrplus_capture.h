/* Mechanical shutter path. Entered from the Night Sight Q action or by
 * hdrplus_run(2), never from module init, a setting change, the numbered pair
 * or a merge request. */
static int night_remote;        /* started without the menu */
enum { NIGHT_MAX = HQ_SHOTS };

static const char *night_setup(void)
{
    if (photo_stopped() || lv || shooting_mode != SHOOTMODE_M || is_bulb_mode() ||
        !lens_info.raw_shutter || !lens_info.raw_iso)
        return "Night Sight: M, fixed ISO, Live View off";
    if (!is_manual_focus() || drive_mode != DRIVE_SINGLE || get_mlu())
        return "Night Sight: MF, Single, mirror lockup off";
    if (pic_quality != PICQ_RAW) return "Night Sight: full RAW only";
    if (battery_level_bars < 1 || sensor_cleaning || is_intervalometer_running() ||
        is_hdr_bracketing_enabled())
        return "Night Sight: check battery and camera state";
    return NULL;
}

/* A menu or other camera operation can start while a shot is being saved.
 * Do not issue another release unless every precondition still holds. */
static int night_unchanged(const struct photo_job *job)
{
    if (get_shooting_card() != job->card || !job->card) return 0;
    const char *dir = get_dcim_dir();
    return dir && !night_setup() && !gui_menu_shown() && gui_state != GUISTATE_PLAYMENU &&
           !strcmp(dir, job->dir) &&
           job->tv == lens_info.raw_shutter && job->av == lens_info.raw_aperture &&
           job->iso == lens_info.raw_iso;
}

static int night_ready(void)
{
    return !ml_taking_pic && !lens_info.job_state && !(icu_uilock & 0xff) &&
           job_state_ready_to_take_pic() && burst_count > 0 && display_idle();
}

/* Look for CR2s numbered above after, up to most of them. Returns how many
 * there are, or -1 if the folder cannot be read. prefix gets the name of the
 * first one. Canon can use a custom four-character prefix. */
static int night_lookup(struct photo_job *job, int after, unsigned most, char prefix[5])
{
    struct fio_file *file = alloc_fio_file();
    if (!file) return -1;
    struct fio_dirent *dir = FIO_FindFirstEx(job->dir, file);
    int found = -1;
    if (dir && !((uintptr_t)dir & 1))
    {
        found = 0;
        do
        {
            struct file_info info = convert_fio_file_info(file);
            if ((info.mode & 0x10) || strlen(info.name) != 12 || memcmp(info.name + 8, ".CR2", 4))
                continue;
            int number = 0;
            for (int i = 4; i < 8 && number >= 0; i++)
                number = info.name[i] >= '0' && info.name[i] <= '9' ? number * 10 + info.name[i] - '0' : -1;
            if (number <= after || number > after + (int)most) continue;
            /* One series has one prefix. */
            if (!photo_prefix_valid(info.name) || (found && memcmp(prefix, info.name, 4)))
            {
                found = -1;
                break;
            }
            memcpy(prefix, info.name, 4);
            prefix[4] = 0;
            found++;
        } while (!photo_stopped() && !FIO_FindNextEx(dir, file));
        FIO_FindClose(dir);
    }
    free(file);
    return found;
}

/* Later on the PC: a half-press ends the series and keeps its shots. */
static int night_enough(struct photo_job *job)
{
    if (job->later && job->shot && night_pressed()) job->enough = 1;
    return job->enough;
}

/* Our own release reads as a half-press. Wait for its end: a button that is
 * still down two seconds after the exposure is held by a finger, or, after the first shot,
 * never goes up by itself and is ignored. */
static int night_let_go(struct photo_job *job)
{
    int *up = &job->up[job->shot - 1];
    const int most = 100 + raw2shutter_ms(job->tv) / 20;
    for (int wait = 0; wait < most; wait++)
    {
        if (photo_stopped() || !night_unchanged(job)) return 0;
        if (!get_halfshutter_pressed())
        {
            night_up = 1;
            *up = get_ms_clock() - job->start;
            return 1;
        }
        msleep(20);
    }
    *up = -1;
    if (job->shot == 1) return night_latched = 1;
    if (job->later) job->enough = 1;
    else hdrplus_cancelled = 1;
    return 0;
}

/* Until Canon takes another shot. It paces itself once its buffer is full. */
static int night_wait(struct photo_job *job)
{
    if (job->shot && !night_latched && !night_let_go(job)) return 0;
    for (unsigned wait = 0; wait < 3500; wait++)     /* 70 s: 30 s of exposure, and as much for noise reduction */
    {
        if (photo_stopped() || night_enough(job) || !night_unchanged(job)) return 0;
        if ((night_latched || !get_halfshutter_pressed()) &&
            !ml_taking_pic && !(icu_uilock & 0xff) && job_state_ready_to_take_pic() &&
            burst_count > 0 && (job->shot || display_idle()))   /* image review may show after a shot */
            return 1;
        msleep(20);
    }
    return 0;
}

/* While an earlier shot is still being saved, lens_take_picture returns before
 * the new exposure begins. Until then the button still reads as up, and Canon
 * as ready: neither may be used. We asked while it was ready, so not ready
 * means begun. The file number is there in case the short busy time is missed. */
static int night_begun(const struct photo_job *job)
{
    for (unsigned wait = 0; wait < 200; wait++)
    {
        if (!job_state_ready_to_take_pic() || job->card->file_number > job->last + (int)job->shot) return 1;
        msleep(10);
    }
    return 0;
}

/* The shots go to Canon's buffer as fast as it takes them. */
static const char *night_shoot(struct photo_job *job)
{
    job->start = get_ms_clock();
    while (job->shot < job->most)
    {
        if (!night_wait(job))
            return job->enough ? NULL : "Night Sight: camera changed, stopping";
        NotifyBox(2500, "Night Sight: %d/%d\nHalf-press to %s", job->shot + 1, job->most,
                  job->later ? "finish" : "cancel");
        const int before = job->card->file_number;
        if (!night_unchanged(job)) return "Night Sight: camera changed, stopping";
        job->when[job->shot] = get_ms_clock() - job->start;
        night_up = 0;
        /* Exactly one request. Never retry an uncertain or delayed release.
         * Returns once the exposure has begun. */
        if (lens_take_picture(0, AF_DONT_CHANGE) < 0 ||
            (!lens_info.job_state && job->card->file_number == before) || !night_begun(job))
            return "Night Sight: shot unconfirmed, stopping";
        job->shot++;
    }
    return NULL;
}

/* A counter advance is not a completed shot. Require as many new files as
 * releases, a stable size of the last one, and for each full RAW geometry, a
 * valid strip end and the same exposure. Store the exact strip positions in
 * Quick's newest-first order. */
static int night_confirm(struct photo_job *job, int before)
{
    const int last = before + job->shot;
    uint32_t previous = 0;
    unsigned stable = 0;
    char path[64];
    NotifyBox(60000, "Night Sight: saving %d shots", job->shot);
    /* 4 s a shot for a slow card, and the last long exposure. */
    for (unsigned wait = 0; stable < 2; wait++)
    {
        if (wait > 700 + 40 * job->shot) return 0;
        msleep(100);
        if (!night_unchanged(job) || job->card->file_number > last) return 0;
        if (job->card->file_number != last || !night_ready()) continue;
        if (!previous)
        {
            const int found = night_lookup(job, before, job->shot, job->prefix);
            if (found < 0) return 0;
            if (found != (int)job->shot) continue;
            snprintf(path, sizeof(path), "%s/%s%04d.CR2", job->dir, job->prefix, last);
        }
        uint32_t size = 0;
        if (FIO_GetFileSize(path, &size) || !size) return 0;
        stable = (size == previous) ? stable + 1 : 0;
        previous = size;
    }
    while (job->count < job->shot)
    {
        struct cr2_photo frame;
        uint8_t end[2];
        const int ok = photo_open(job, before + 1 + job->count) &&
                        cr2_photo_info(&job->image, &frame) && photo_supported(job, &frame) &&
                        cr2_read_at(&job->image.input, job->image.end - 2, end, 2) &&
                        end[0] == 0xff && end[1] == 0xd9;
        photo_close(job);
        if (!ok || (job->count && !cr2_same_exposure(&job->first, &frame)) || photo_stopped()) return 0;
        if (!job->count) job->first = frame;
        const uint32_t start = job->image.start;
        job->strip[job->shot - 1 - job->count] = (struct photo_strip){ start, job->image.end - start };
        job->count++;
    }
    job->last = last;
    return night_unchanged(job) && job->card->file_number == last;
}

/* For the PC: which photos belong together, and what they do not say
 * themselves. Read by hdrplus_folder. */
static const char *night_list(struct photo_job *job)
{
    enum { ROOM = 8192 };
    const int first = job->last - job->count + 1;
    char *text = fio_malloc(ROOM);
    if (!text) return "Night Sight: not enough memory for the list";
    int n = snprintf(text, ROOM, "HDRPLUS 1\nshots %d\nfocus_cm %d\n", job->count, lens_info.focus_dist);
    /* Released, and button up again, in ms. A line takes up to 40 bytes:
     * HQ_SHOTS of them fit. */
    for (unsigned i = 0; i < job->count; i++)
        n += snprintf(text + n, ROOM - n, "shot %s%04d.CR2 %d %d\n", job->prefix, first + i, job->when[i], job->up[i]);
    FILE *file = FIO_CreateFile(job->final);
    int ok = file && FIO_WriteFile(file, text, n) == n;
    if (file) FIO_CloseFile(file);
    if (file) night_written(job->final, n);
    if (file && !ok) FIO_RemoveFile(job->final);
    fio_free(text);
    return ok ? NULL : "Night Sight: photos kept, list not saved";
}

static const char *night_capture(struct photo_job *job)
{
    const int before = job->last;
    char prefix[5];
    uint64_t free_bytes;
    if (job->method != METHOD_QUICK || job->most < 2 || job->most > NIGHT_MAX ||
        before < 1 || before > 9999 - (int)job->most || !job->card || job->count)
        return "Night Sight: check Shots and file numbering";
    const char *problem = night_setup();
    if (problem) return problem;
    const int was_open = gui_menu_shown() || gui_state == GUISTATE_PLAYMENU;
    if (!was_open && !night_remote)
        return "Night Sight: cancelled";
    if (was_open) gui_stop_menu();
    for (unsigned wait = 0; wait < 50 && !night_ready() && !photo_stopped(); wait++)
        msleep(100);
    if (!night_unchanged(job) || !night_ready()) return "Night Sight: camera busy";

    snprintf(job->final, sizeof(job->final), "%s/HDR_%04d.%s", job->dir, before + 1, job->later ? "TXT" : "DNG");
    if (is_file(job->final) || !night_space(job->final, &free_bytes) ||
        free_bytes < ((uint64_t)job->most * 80 + 128) * 1024 * 1024 ||
        night_lookup(job, before, job->most, prefix) != 0 ||
        !night_unchanged(job) || job->card->file_number != before)
        return "Night Sight: check card, filenames or settings";
    problem = night_shoot(job);
    if (problem) return problem;
    /* The finger may still be on the button. */
    for (unsigned wait = 0; job->enough && wait < 100 && get_halfshutter_pressed(); wait++) msleep(100);
    if (!night_confirm(job, before)) return "Night Sight: a shot is not confirmed";
    return job->later ? night_list(job) : NULL;
}

/* Q has its own dispatch in both menu implementations. SET, touch, dial
 * changes and a merge request must never start a capture sequence. */
static MENU_SELECT_FUNC(night_help)
{
    if (hdrplus_shutter == SHUTTER_MECHANICAL)
        NotifyBox(4000, "Q: use the shutter for every shot\nM, fixed ISO, Single, MF, LV off");
    else
        NotifyBox(7000, "Q: start in movie Live View, 4K 25p\n"
                        "Fixed ISO, manual shutter time, RAW\n"
                        "Movie Servo AF off, MF or focus first");
}

static const char *night_begin(int remote)
{
    const int shots = hdrplus_shots;
    if (shots < 2 || shots > NIGHT_MAX) return "Night Sight: choose 2-100 Shots";
    if (!hdrplus_claim()) return "Night Sight: a merge is running";
    night_remote = remote;
    night_up = night_latched = 0;
    night_active = hdrplus_later ? 2 : 1;    /* 2: a half-press does not cancel */
    const char *problem = night_setup();
    if (!problem && get_halfshutter_pressed()) problem = "Night Sight: let go of the shutter button";
    if (!problem && photo_start(METHOD_QUICK, shots, 1)) return NULL;
    night_active = 0;
    hdrplus_running = 0;
    return problem ? problem : "Night Sight: camera busy";
}

static MENU_SELECT_FUNC(night_start)
{
    if (delta != 1 || !is_camera("5D4", "1.3.3") ||
        (!gui_menu_shown() && gui_state != GUISTATE_PLAYMENU)) return;
    if (hdrplus_running)
    {
        if (night_active) hdrplus_cancelled = 1;
        return;
    }
    const char *problem = hdrplus_shutter == SHUTTER_MECHANICAL ? night_begin(0) : electronic_begin();
    if (problem) NotifyBox(3000, "%s", problem);
}
