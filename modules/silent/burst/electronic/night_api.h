#pragma once
/* Whole-sensor RAW frames through the electronic shutter, written to the photo card while the sensor runs. No
 * click for a frame. Blocks for the whole series: call it from a task of its own (priority 0x1a). Live View
 * in movie mode, 4K 25p. */
struct night_state
{
    unsigned error;         /* 0 done, else see electronic_reason() in hdrplus_electronic.h */
    unsigned wanted, kept;  /* frames asked for, frames whole on the card */
    unsigned lost, bad;     /* sensor frames without a free place, frames that never arrived whole */
    unsigned places, files; /* frames the photo memory holds, files of the series */
    unsigned reason;        /* why it ended early: 1 the button, 2 no more frames, 3 Live View went away, 4
                               cancelled, 5 too many bad frames */
    unsigned exposure_us, iso_code;
    unsigned write_ms, longest_ms, start_ms,
        span_ms;    /* all card writes, the slowest frame, call to first frame, first frame to last */
    int card_errno; /* Canon's error number of the file call that failed, else 0 */
    int pinned;     /* photo memory cannot be given back: restart the camera, nothing else */
    uint64_t bytes; /* file growth, including a failed attempt */
    unsigned bins[6], pieces, piece_ms, piece_no, header_ms, create_ms, close_ms;
    unsigned align_min, align_max, frame_ms[24];
    char name[64]; /* first file */
};
int night_frames(unsigned frames,
                 const char *file); /* returns error. file: full path of the first file, which must not be
                                       there; at most 8 characters before the dot */
int night_errno(void);              /* from the caller: the error number of the last file call */
int night_asked(
    void); /* from the caller, asked every few ms: 0 go on, 1 finish with the frames so far, 2 end at once */
const struct night_state *night_frames_state(void);
/* Step i of the last series, 0 after the last one: letter << 24 | ms since the call. c called, a checks done
 * and RAW asked for, p after that pause, S Live View stop asked, s stopped, R start asked, r started, w
 * settled, v frames counted, n capture begins, m photo memory taken, o file open, f first frame may come, e
 * last frame on the card, b photo memory given back, t end. */
uint32_t night_step(unsigned i);

/* Last words of the series line. 13 counters and up to 24 frame times. */
enum
{
    NIGHT_TAIL = 576
};
static inline int night_tail(char *p, const struct night_state *s)
{
    const unsigned *b = s->bins;
    int n = snprintf(p, NIGHT_TAIL,
                     " pieces %u,%u,%u,%u,%u,%u piece_ms %u piece_no %u header_ms %u create_ms %u close_ms "
                     "%u align %u,%u frames_ms",
                     b[0], b[1], b[2], b[3], b[4], b[5], s->piece_ms, s->piece_no, s->header_ms, s->create_ms,
                     s->close_ms, s->align_min, s->align_max);
    for (unsigned i = 0; i < s->kept && i < 24; i++)
    {
        /* The 5D4 unsigned formatter stops at %c. */
        p[n++] = i ? ',' : ' ';
        n += snprintf(p + n, NIGHT_TAIL - n, "%u", s->frame_ms[i]);
    }
    return n;
}
