/* The only shutter path. Entered from the Night Sight Q action, never from
 * module init, a setting change, the numbered pair or USB merge requests. */
enum { NIGHT_MAX = 8 };

static const char *night_setup(void)
{
    if (photo_stopped() || lv || shooting_mode != SHOOTMODE_M || is_bulb_mode() ||
        !lens_info.raw_shutter || !lens_info.raw_iso)
        return "Night Sight: M, fixed ISO, Live View off";
    if (!is_manual_focus() || drive_mode != DRIVE_SINGLE || get_mlu())
        return "Night Sight: MF, Single, mirror lockup off";
    if (pic_quality != PICQ_RAW) return "Night Sight: full RAW only";
    if (battery_level_bars < 1 || sensor_cleaning || is_intervalometer_running() ||
        is_hdr_bracketing_enabled() || get_halfshutter_pressed())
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

/* Canon can use a custom four-character prefix. Reject ambiguous names and
 * anything that was in the directory before the release. */
static int night_lookup(struct photo_job *job, int number, char prefix[5])
{
    char tail[9];
    snprintf(tail, sizeof(tail), "%04d.CR2", number);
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
            if ((info.mode & 0x10) || strlen(info.name) != 12 || memcmp(info.name + 4, tail, 8))
                continue;
            if (found || !photo_prefix_valid(info.name))
            {
                found = -1;
                break;
            }
            memcpy(prefix, info.name, 4);
            prefix[4] = 0;
            found = 1;
        } while (!photo_stopped() && !FIO_FindNextEx(dir, file));
        FIO_FindClose(dir);
    }
    free(file);
    return found;
}

/* A counter advance is not a completed shot. Require a unique new file,
 * stable size, full RAW geometry, valid strip end and the same exposure.
 * Store the exact strip positions in Quick's newest-first order. */
static int night_confirm(struct photo_job *job, int number)
{
    uint32_t previous = 0;
    unsigned stable = 0;
    char path[64], prefix[5];
    int found = 0;
    for (unsigned wait = 0; wait < 150; wait++)
    {
        msleep(100);
        if (!night_unchanged(job)) return 0;
        int current = job->card->file_number;
        if (current != number && current != number - 1) return 0;
        if (current != number || lens_info.job_state) continue;
        if (!found)
        {
            found = night_lookup(job, number, prefix);
            if (found < 0) return 0;
            if (!found) continue;
            if (job->count && strcmp(job->prefix, prefix)) return 0;
            memcpy(job->prefix, prefix, sizeof(prefix));
            snprintf(path, sizeof(path), "%s/%s%04d.CR2", job->dir, prefix, number);
        }
        uint32_t size = 0;
        if (FIO_GetFileSize(path, &size) || !size) return 0;
        stable = (size == previous) ? stable + 1 : 0;
        previous = size;
        if (stable < 2 || !night_ready()) continue;

        struct cr2_photo frame;
        uint8_t end[2];
        const int ok = photo_open(job, number) && job->image.input.size == size &&
                        cr2_photo_info(&job->image, &frame) && photo_supported(job, &frame) &&
                        cr2_read_at(&job->image.input, job->image.end - 2, end, 2) &&
                        end[0] == 0xff && end[1] == 0xd9;
        photo_close(job);
        if (!ok || (job->count && !cr2_same_exposure(&job->first, &frame)) ||
            !night_unchanged(job) || job->card->file_number != number) return 0;
        if (!job->count) job->first = frame;
        const uint32_t start = job->image.start;
        job->strip[job->most - 1 - job->count] = (struct photo_strip){ start, job->image.end - start };
        job->count++;
        job->last = number;
        return 1;
    }
    return 0;
}

static const char *night_capture(struct photo_job *job)
{
    if (job->method != METHOD_QUICK || job->most < 2 || job->most > NIGHT_MAX ||
        job->last < 1 || job->last > 9999 - (int)job->most || !job->card || job->count)
        return "Night Sight: check Shots and file numbering";
    const char *problem = night_setup();
    if (problem) return problem;
    if (!gui_menu_shown() && gui_state != GUISTATE_PLAYMENU)
        return "Night Sight: cancelled";
    gui_stop_menu();
    for (unsigned wait = 0; wait < 50 && !night_ready() && !photo_stopped(); wait++)
        msleep(100);
    if (!night_unchanged(job) || !night_ready()) return "Night Sight: camera busy";

    snprintf(job->final, sizeof(job->final), "%s/HDR_%04d.DNG", job->dir, job->last + 1);
    while (job->count < job->most)
    {
        const int number = job->last + 1;
        char prefix[5];
        uint64_t free_bytes;
        if (!night_unchanged(job) || is_file(job->final) ||
            !get_card_free_bytes(job->card, &free_bytes) ||
            free_bytes < ((uint64_t)(job->most - job->count) * 80 + 128) * 1024 * 1024 ||
            night_lookup(job, number, prefix) != 0)
            return "Night Sight: check card, filenames or settings";
        NotifyBox(2500, "Night Sight: %d/%d\nHalf-press to cancel", job->count + 1, job->most);
        if (!night_unchanged(job) || !night_ready() || job->card->file_number != job->last)
            return "Night Sight: camera changed, stopping";
        /* Exactly one request. Never retry an uncertain or delayed release. */
        if (take_a_pic(AF_DONT_CHANGE) || !night_confirm(job, number))
            return "Night Sight: shot unconfirmed, stopping";
    }
    if (!night_unchanged(job) || !night_ready() || job->card->file_number != job->last)
        return "Night Sight: stopped before merge";
    return NULL;
}

/* Q has its own dispatch in both menu implementations. SET, touch, dial
 * changes and the USB merge command must never start a capture sequence. */
static MENU_SELECT_FUNC(night_help)
{
    NotifyBox(4000, "Q: shoot 2-8 RAWs and merge\nM, fixed ISO, Single, MF, LV off");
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
    const int shots = hdrplus_shots;
    if (shots < 2 || shots > NIGHT_MAX)
    {
        NotifyBox(3000, "Night Sight: choose 2-8 Shots");
        return;
    }
    if (!hdrplus_claim()) return;
    night_active = 1;
    const char *problem = night_setup();
    if (!problem && photo_start(METHOD_QUICK, shots, 1)) return;
    night_active = 0;
    hdrplus_running = 0;
    NotifyBox(3000, "%s", problem ? problem : "Night Sight: camera busy");
}
