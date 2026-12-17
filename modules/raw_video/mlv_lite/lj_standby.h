#ifndef LJ_STANDBY_H
#define LJ_STANDBY_H

/* One supervisor samples the live preview while idle. Observe movement
 * before enabling save_raw, then require two more changes with it on.
 * Never remember a DMA destination or claim a buffer between takes. */
struct lj_preview {
    uint32_t table, cursor, changed_ms;
    unsigned edges;
};
static struct lj_preview lj_preview;
static int lj_standby = 1;
static unsigned lj_ready_edges, lj_warm_tries, lj_first_ring, lj_scratch_count;
static uint32_t lj_preview_age, lj_ring_start, lj_ring_end, lj_ring_table;
static int lj_offer_ring;

static void lj_preview_reset(void)
{
    lj_preview = (struct lj_preview){0};
}

/* Two frame periods at 25p. A pause, table replacement or long gap
 * invalidates the sample, including across the millisecond clock wrap. */
static int lj_preview_step(struct lj_preview *p, uint32_t table, uint32_t cursor, uint32_t now)
{
    if (!table || !cursor || p->table != table || !p->cursor || now-p->changed_ms > 80)
    {
        *p = (struct lj_preview){table,cursor,now,0};
        return 0;
    }
    if (p->cursor == cursor) return 0;
    p->cursor = cursor;
    p->changed_ms = now;
    if (p->edges < 2) p->edges++;
    return 1;
}

static int lj_preview_ready(const struct lj_preview *p, uint32_t table, uint32_t now)
{
    return table && table == p->table && p->edges == 2 && now-p->changed_ms <= 80;
}

/* An uninterrupted handoff is required. The first frame must have
 * completed during this very take, before any encoder has used slot 0. */
static int lj_ring_fresh(uint32_t now, uint32_t table)
{
    return lj_offer_ring && table && table == lj_ring_table &&
           now-lj_ring_end <= LJ_KG_MARGIN && now-lj_ring_start <= 40000u;
}
#endif
