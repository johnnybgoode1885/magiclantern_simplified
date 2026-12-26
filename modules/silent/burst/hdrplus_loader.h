/* Read the n-th shot of the order. */
static int quick_read(struct quick *k, unsigned n)
{
    const struct photo_job *job = k->job;
    const unsigned back = job->count - 1 - hq_order(&k->q, n);      /* from the newest */
    const struct photo_strip *strip = &job->strip[back];
    char path[64];
    snprintf(path, sizeof(path), "%s/%s%04d.CR2", job->dir, job->prefix, job->last - back);
    FILE *const file = FIO_OpenFile(path, O_RDONLY);
    if (!file) return 0;
    const int ok = FIO_SeekSkipFile(file, strip->at, SEEK_SET) == strip->at &&
                   FIO_ReadFile(file, UNCACHEABLE(k->input[n & 1]), strip->bytes) == (int)strip->bytes;
    FIO_CloseFile(file);
    return ok;
}

/* Decode it to its place. Nobody uses that. */
static int quick_start(struct quick *k, unsigned n)
{
    const struct photo_job *job = k->job;
    return chip_start((uint32_t)(uintptr_t)UNCACHEABLE(k->input[n & 1]), job->strip[job->count - 1 - hq_order(&k->q, n)].bytes,
                      (uint32_t)(uintptr_t)UNCACHEABLE(k->shot[n % k->q.places]), k->room.pitch);
}

static int quick_decoded(struct quick *k, unsigned n)
{
    if (!chip_wait() || !room_whole(&k->room)) return 0;
    k->ready = n + 1;
    return 1;
}

/* In the card task: all shots, one read while the last one is decoded. */
static int quick_loader(void *context)
{
    struct quick *k = context;
    unsigned started = 0, n = 0;
    for (; n < k->job->count && !k->over; n++)
    {
        const int apart = k->input[0] != k->input[1];
        if (n && !apart && !quick_decoded(k, n - 1)) return 0;
        const int read = quick_read(k, n);
        if (n && apart && !quick_decoded(k, n - 1)) return 0;
        started = 0;
        if (!read) break;
        /* The first one is read while its place is still being looked for. And
         * the start of the second core uses the same mailbox as the decoder. */
        while (!k->over && (!k->placed || n >= k->freed + k->q.places)) msleep(2);
        if (k->over || !(started = quick_start(k, n))) break;
    }
    /* One is still in the decoder if all went well, or if the merge gave up. */
    return (!started || quick_decoded(k, n - 1)) && k->ready == k->job->count;
}

static int quick_begin(struct quick *k)
{
    k->over = 0;
    k->fetch.kind = CARD_THEN;
    k->fetch.then = quick_loader;
    k->fetch.context = k;
    return card_post(&k->fetch);
}

/* Nothing is read or decoded any more. */
static void quick_close(struct quick *k)
{
    k->over = 1;
    card_wait(&k->fetch);
}

static int quick_decode(void *context, unsigned shot)
{
    struct quick *k = context;
    const struct photo_job *job = k->job;
    const unsigned n = k->next++, places = k->q.places;
    if (crew_lost) return 0;        /* it may still read any place */
    /* The merge is through with the shots before, but for the reference while
     * it adds the first one, and the first of two that it adds together. */
    k->freed = places == 1 ? n : n < 2 ? 0 : places == 2 ? n : n & ~1u;
    if (hq_order(&k->q, n) != shot) return 0;
    if (!k->loader)
    {
        if (!quick_read(k, n) || !quick_start(k, n) || !quick_decoded(k, n)) return 0;
    }
    else
        while (k->ready <= n && !k->fetch.over && !photo_stopped()) msleep(2);
    if (k->ready <= n || photo_stopped() || crew_lost) return 0;
    NotifyBox(60000, "HDR+: shot %d of %d", n + 1, job->count);
    /* What the cache knows of that place is old. */
    crew_cache_out();
    k->q.shot.at = (const uint32_t *)(const void *)k->shot[n % places];
    return 1;
}
