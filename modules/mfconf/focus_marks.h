#ifndef MF_FOCUS_MARKS_H
#define MF_FOCUS_MARKS_H
#include <stdint.h>

/* EOS R rackfocus_r.c stores two lens reports. Manual ring movement can
 * invalidate focus_pos, so compare only distance buckets, never motor steps.
 * As in Asintes focus_sq, unknown and infinity are distinct. */
struct focus_marks {
    uint64_t serial;
    unsigned id, mm, cm[2];
};

static inline unsigned marks_sample(struct focus_marks *m, int present,
    uint64_t serial, unsigned id, unsigned mm, unsigned cm)
{
    if (!present || !mm || mm > 1000)
    {
        *m = (struct focus_marks){0};
        return 0;
    }
    if (m->id != id || m->serial != serial || m->mm != mm)
        *m = (struct focus_marks){.id=id, .serial=serial, .mm=mm};
    return cm <= 65535 ? cm : 0;
}

static inline int marks_set(struct focus_marks *m, unsigned index, unsigned cm)
{
    if (index > 1 || !m->mm || !cm || cm > 65535 || cm == m->cm[1-index])
        return 0;
    m->cm[index] = cm;
    return 1;
}

static inline const char *marks_hint(const struct focus_marks *m, unsigned cm)
{
    unsigned a = m->cm[0], b = m->cm[1];
    if (!a || !b || !cm || cm > 65535) return "";
    if (cm == a) return "At A";
    if (cm == b) return "At B";
    if (cm < a && cm < b) return "Nearer";
    if (cm > a && cm > b) return "Farther";
    return "Between";
}
#endif
