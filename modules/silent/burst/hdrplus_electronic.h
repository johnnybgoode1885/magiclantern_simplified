/* Night Sight through the electronic shutter: frames of the whole sensor out of movie Live View, a series starting with NSGTnnnn.MLV for hdrplus_folder on the PC.
 * No path in this file asks for a photo, and nothing here falls back to hdrplus_capture.h. */
#include "electronic/night_api.h"

enum { ELECTRONIC_FRAME = 54780416, ELECTRONIC_SPARE = 64 << 20 };
static volatile int electronic_active, electronic_stop;
static int electronic_restart;          /* photo memory is still in use: only a restart helps */
static char electronic_file[64];        /* first file of the series, proved to be writable */

/* Canon's own error number of the last file call of this task: 2 not found, 16 the name is refused, 13 write protected. FE2BE04C, ROM offset 0x2BE04C. */
#ifdef ELECTRONIC_TEST
int night_errno(void);
#else
int night_errno(void) { return *((int *(*)(void))0xfe2be04d)(); }
#endif

static void electronic_note(const char *path, const char *what, int error)
{
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/NIGHT.LOG");
    if (!f) return;
    my_fprintf(f, "%s card check: %s, errno %d\n", path, what, error);
    FIO_CloseFile(f);
}

/* What came back, for the log: the first four words. */
static void electronic_words(const char *path, const uint32_t *w)
{
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/NIGHT.LOG");
    if (!f) return;
    my_fprintf(f, "%s began with %x %x %x %x\n", path, (int)w[0], (int)w[1], (int)w[2], (int)w[3]);
    FIO_CloseFile(f);
}

/* Is the card there, and can the file of the series be made on it? Makes it, writes 4 KB, reads them back and removes it. Leaves its name in
 * electronic_file. At most 8 characters before the dot and 3 behind it: Canon refuses longer ones (errno 16). 0 done, else why not. */
static const char *electronic_try(struct card_info *card)
{
    enum { BYTES = 4096 };
    static char text[56];
    const char *why = NULL;
    char *p = electronic_file;
    uint32_t size = 0;
    snprintf(p, sizeof(electronic_file), "%s:/", card->drive_letter);
    if (!is_dir(p))
    {
        electronic_note(p, "no card", night_errno());
        return "no card";
    }
    for (int i = 1; ; i++)
    {
        if (i > 9999)
        {
            electronic_note(p, "all names used", 0);
            return "names used up, move the NSGT files";
        }
        const int n = snprintf(p, sizeof(electronic_file), "%s:/DCIM/%03d%s/NSGT%04d.MLV", card->drive_letter, card->folder_number, get_dcim_dir_suffix(), i);
        if (is_file(p)) continue;
        strcpy(p + n - 3, "M00");       /* no second part of an older series either */
        const int old = is_file(p);
        strcpy(p + n - 3, "MLV");
        if (!old) break;
    }
    /* The card reads and writes memory past the processor's cache. A cached buffer that was just cleared can be written over what came from
     * the card, so this one is never cached. */
    uint32_t *block = fio_malloc(BYTES);
    if (!block)
    {
        electronic_note(p, "no memory", 0);
        return "no memory";
    }
    FILE *f = FIO_CreateFile(p);
    if (!f)
    {
        electronic_note(p, "file cannot be made", night_errno());
        fio_free(block);
        return "file cannot be made";
    }
    for (unsigned i = 0; i < BYTES / 4; i++) block[i] = i * 0x9E3779B1u;
    if (FIO_WriteFile(f, block, BYTES) != BYTES) why = "write failed";
    int error = why ? night_errno() : 0;
    FIO_CloseFile(f);
    if (!why)
    {
        /* back from the card, compared */
        int got = 0;
        unsigned i = 0;
        if (FIO_GetFileSize(p, &size) || size != BYTES)
        {
            snprintf(text, sizeof(text), "wrong size %d", (int)size);
            why = text;
        }
        else if (!(f = FIO_OpenFile(p, O_RDONLY | O_SYNC))) why = "cannot be opened again";
        else
        {
            memset(block, 0, BYTES);
            got = FIO_ReadFile(f, block, BYTES);
            FIO_CloseFile(f);
            while (i < BYTES / 4 && block[i] == i * 0x9E3779B1u) i++;
            if (got != BYTES || i < BYTES / 4)
            {
                snprintf(text, sizeof(text), "came back wrong, %d bytes, word %d", got, i);
                why = text;
                electronic_words(p, block);
            }
        }
        if (why) error = night_errno();
    }
    FIO_RemoveFile(p);
    fio_free(block);
    if (why) electronic_note(p, why, error);
    return why;
}

/* The photo card, or the other one if that is not there or cannot be written. Changes nothing on the sensor and needs no Live View. */
static struct card_info *electronic_choose(void)
{
    struct card_info *first = get_shooting_card(), *a = get_card(CARD_A), *b = get_card(CARD_B);
    if (first && !electronic_try(first)) return first;
    struct card_info *other = first == a ? b : a;
    if (electronic_try(other)) return NULL;
    NotifyBox(4000, "Night Sight: photo card failed,\nusing card %s", other->drive_letter);
    return other;
}

/* What has to be changed first, or 0. */
static const char *electronic_blocked(void)
{
    if (electronic_restart) return "restart the camera first";
    if (!is_movie_mode()) return "switch to movie mode";
    if (video_mode_fps != 25 || video_mode_resolution != 3 || video_mode_crop) return "set movie size to 4K 25p";
    if (!lv || lv_paused) return "turn Live View on";
    if (lv_dispsize != 1) return "leave the magnified view";
    if (RECORDING) return "stop the recording";
    if (!lens_info.raw_iso) return "set a fixed ISO";
    if (!lens_info.raw_shutter) return "set the shutter time by hand";
    if (continuous_af_movie) return "turn Movie Servo AF off";
    if (pic_quality != PICQ_RAW) return "set photo quality to RAW";
    if (raw_lv_is_enabled()) return "turn RAW overlays off";
    if (lens_info.job_state) return "wait for the last photo";
    return NULL;
}

/* The three commands share hdrplus_claim. Keep this outside the engine, which
 * clears its own memory between series. Use the output drive even on fallback. */
static struct { uint64_t last, used; int uncertain; } space_left[2];
static struct card_info *night_drive(char drive)
{
    return drive == 'A' ? get_card(CARD_A) : drive == 'B' ? get_card(CARD_B) : NULL;
}
int night_space(const char *path, uint64_t *bytes)
{
    struct card_info *card = night_drive(*path);
    if (!card || !get_card_free_bytes(card, bytes)) return 0;
    unsigned d = *path - 'A';
    if (!space_left[d].uncertain && *bytes != space_left[d].last) space_left[d].used = 0;
    space_left[d].last = *bytes;
    space_left[d].uncertain = 0;
    *bytes = *bytes > space_left[d].used ? *bytes - space_left[d].used : 0;
    return 1;
}
void night_written(const char *path, uint64_t bytes)
{
    struct card_info *card = night_drive(*path);
    if (!card) return;
    unsigned d = *path - 'A';
    /* A change seen here may cover only part of the run. Keep the entire debit.
     * If the sample failed, the next good reading only sets a baseline. */
    space_left[d].uncertain = !get_card_free_bytes(card, &space_left[d].last);
    space_left[d].used += bytes;
}

/* How many frames fit on the shooting card. */
static unsigned electronic_room(struct card_info *card)
{
    uint64_t bytes;
    if (!card || !night_space(card->drive_letter, &bytes) || bytes < ELECTRONIC_SPARE) return 0;
    bytes = (bytes - ELECTRONIC_SPARE) / ELECTRONIC_FRAME;
    return bytes > 9999 ? 9999 : (unsigned)bytes;
}

/* The engine asks every few ms. A held half-press or any stop from the menu or USB keeps the frames so far. */
int night_asked(void)
{
    if (hdrplus_closing || ml_shutdown_requested) return 2;
    if (hdrplus_cancelled || night_pressed()) electronic_stop = 1;
    return electronic_stop;
}

static const char *electronic_reason(unsigned error)
{
    switch (error)
    {
        case 20: case 21: return "Live View was not idle";
        case 25: case 52: return "not enough memory";
        case 47: return "shutter too slow";
        case 53: return "frames did not arrive";
        case 54: return "card full or failed";
        case 64: return "nothing saved";
        case 65: return "a write hangs";
        case 68: return "no task free";
        case 69: return "camera is out of semaphores, restart it";
        default: return "failed";
    }
}

#include "hdrplus_night_log.h"

static void electronic_task(void *shots)
{
    const int began = get_ms_clock();
    powersave_prohibit();
    /* The menu closes first, and Live View has to settle. */
    for (unsigned i = 0; i < 50 && (gui_menu_shown() || gui_state != GUISTATE_IDLE); i++) msleep(100);
    msleep(1000);
    const char *why = gui_menu_shown() || gui_state != GUISTATE_IDLE ? "close the menu" : electronic_blocked();
    const struct night_state *s = NULL;
    if (!why && !night_asked())
    {
        set_recording_custom(CUSTOM_RECORDING_RAW);     /* as the recorder: ML's overlays and other modules keep away */
        night_frames((uintptr_t)shots, electronic_file);
        set_recording_custom(CUSTOM_RECORDING_NOT_RECORDING);
        s = night_frames_state();
        night_written(electronic_file, s->bytes);
        if (s->pinned) electronic_restart = 1;
    }
    electronic_active = 0;      /* the buttons work again */
    powersave_permit();
    if (!ml_shutdown_requested)
    {
        if (s) electronic_log(s, get_ms_clock() - began);
        const char *file = s ? strrchr(s->name, '/') : NULL;
        file = file ? file + 1 : "";
        if (!s) NotifyBox(5000, "Night Sight: %s", why ? why : "cancelled");
        else if (s->pinned) NotifyBox(20000, "Night Sight: %d of %d saved\n%s. Restart the camera.", s->kept, s->wanted, electronic_reason(s->error));
        else if (s->kept && s->error) NotifyBox(8000, "Night Sight: %d of %d saved, %s\n%s", s->kept, s->wanted, electronic_reason(s->error), file);
        else if (s->kept) NotifyBox(8000, "Night Sight: %d of %d saved for the PC\n%s", s->kept, s->wanted, file);
        else NotifyBox(6000, "Night Sight: %s (%d)", s->reason == 1 || s->reason == 4 ? "cancelled" : electronic_reason(s->error), s->error);
    }
    night_active = 0;
    hdrplus_running = 0;
}

/* NULL: started. */
static const char *electronic_begin(void)
{
    static char text[64];
    const int shots = hdrplus_shots;
    if (shots < 2 || shots > HQ_SHOTS) return "Night Sight: choose 2-100 Shots";
    const char *why = electronic_blocked();
    if (why)
    {
        snprintf(text, sizeof(text), "Night Sight: %s", why);
        return text;
    }
    if (get_halfshutter_pressed()) return "Night Sight: let go of the shutter button";
    if (!hdrplus_claim()) return "Night Sight: a merge is running";
    struct card_info *card = electronic_choose();
    if (!card) { hdrplus_running = 0; return "Night Sight: no card can be written"; }
    const unsigned room = electronic_room(card);
    if ((int)room < shots)
    {
        snprintf(text, sizeof(text), "Night Sight: card has room for %d shots", room);
        hdrplus_running = 0;
        return text;
    }
    night_up = night_latched = 0;
    electronic_stop = 0;
    night_active = 2;
    electronic_active = 1;
    if (gui_menu_shown() || gui_state == GUISTATE_PLAYMENU) gui_stop_menu();
    if (task_create_optional("night_run", 0x19, 0x2000, electronic_task, (void *)(uintptr_t)shots)) return NULL;
    electronic_active = night_active = 0;
    hdrplus_running = 0;
    return "Night Sight: no task free";
}

/* 0: the key is used up. Menu, Play, zoom or the wheels would leave Live View under the series, a half-press would start the autofocus. */
unsigned int hdrplus_key(unsigned int key)
{
    if (!electronic_active) return 1;
    const int k = module_translate_key(key, MODULE_KEY_PORTABLE);
    if (k == MODULE_KEY_PRESS_HALFSHUTTER || k == MODULE_KEY_REC) electronic_stop = 1;
    return !k;
}
