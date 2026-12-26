#include "mcp_priv.h"

/* Decisions for the 5D4 record button. No camera I/O.
 *
 * Canon ignores EndMovieRecSequence until the recorded time is at least
 * 1000 ms (FE401864). A press before that calls a different helper. The
 * stop policy waits past that minimum, posts once, and allows one retry.
 */

const char *movie_start_block(int movie, int lv, int paused, int menu,
                              int halfshutter, int ui_locked)
{
    if (!movie || !lv || paused) return "movie Live View is not active";
    if (menu) return "ML menu is open";
    if (halfshutter) return "half-shutter is held";
    if (ui_locked) return "Canon UI lock is held";
    return 0;
}

int movie_stop_action(int recording, int rec_age_ms, int posts, int since_post_ms)
{
    if (!recording) return MOVIE_STOP_DONE;
    if (posts <= 0) {
        if (rec_age_ms < 1100) return MOVIE_STOP_WAIT;
        return MOVIE_STOP_POST;
    }
    if (posts == 1 && since_post_ms >= 2500) return MOVIE_STOP_POST;
    return MOVIE_STOP_WAIT;
}

/* ML RAW takes the record button while its switch is on, Canon takes it
 * otherwise. fhd25: movie size 1080p25 without HDR, the only size where ML
 * records alone. uhd25: 4K 25p, where the button always goes to Canon and ML
 * writes its RAW beside that movie. The clip MCP names is then Canon's. */
const char *movie_backend_block(int want, int raw_on, int fhd25, int uhd25, int other_card)
{
    if (want == MOVIE_REC_CANON)
        return raw_on && !uhd25 ? "ML RAW video is on and would take the record button; turn it off or use backend ml_raw" : 0;
    if (!raw_on) return "ML RAW video is off; turn it on in the Movie menu or use backend canon";
    if (!fhd25) return "ML RAW recording needs the 1080p 25 fps movie size";
    if (other_card) return "ML RAW is set to record to the other card, where MCP cannot identify the clip";
    return 0;
}

/* A press while ML RAW is only saving is ignored, but one that lands just
 * after it would start a new clip. Repeat it only if ML still wants to record. */
int movie_raw_stop_action(int recording, int rec_age_ms, int posts, int since_post_ms, int still_wanted)
{
    int act = movie_stop_action(recording, rec_age_ms, posts, since_post_ms);
    if (act == MOVIE_STOP_POST && posts > 0 && !still_wanted) return MOVIE_STOP_WAIT;
    return act;
}

/* The recorder's own naming: RHHMMSS.MLV, then RHHMMSSA..Z. 0 when it fits. */
int movie_raw_name(char *out, int cap, int second_of_day, int number)
{
    int v = second_of_day % 86400, n = 0;
    if (!out || cap < 13 || second_of_day < 0 || number < 0 || number > 26) return -1;
    out[n++] = 'R';
    out[n++] = (char)('0' + v / 36000);
    out[n++] = (char)('0' + v / 3600 % 10);
    out[n++] = (char)('0' + v / 600 % 6);
    out[n++] = (char)('0' + v / 60 % 10);
    out[n++] = (char)('0' + v % 60 / 10);
    out[n++] = (char)('0' + v % 10);
    if (number) out[n++] = (char)('A' + number - 1);
    memcpy(out + n, ".MLV", 5);
    return 0;
}

int movie_start_result(int recording, int since_post_ms)
{
    if (recording) return 0;
    if (since_post_ms >= 8000) return -1;
    return 1;
}

/* raw4k2c opens the first member on CF, even when Canon shoots on SD.
 * Match only its /RAW4K/Shhmmss.MLV path, never an ordinary DCIM file. */
int movie_split_clip(const char *logical)
{
    int i;
    if (!logical || strncmp(logical, "/RAW4K/S", 8)) return 0;
    for (i = 8; i < 14; i++)
        if (logical[i] < '0' || logical[i] > '9') return 0;
    return !strcmp(logical + 14, ".MLV");
}
