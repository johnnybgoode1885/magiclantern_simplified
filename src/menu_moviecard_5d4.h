/* Card for Canon's own movies (5D4 1.3.3), apart from the card for photos.
 *
 * Canon's storage manager keeps the recording card as an index, and gives every new movie file its card and number in
 * FE2C36E4, from entry 5 of its state table (dispatcher FE2C3FB4). The table is in the ROM and the object that points to
 * it is in RAM, so the object gets a copy of the table with an entry that exchanges the index for the time of that call.
 * Nothing else sees the other card: Canon's setting (property 80040002) and photos stay as they are, and the recorder
 * takes card, file system and cluster size from the file handle it gets here. After a restart the ROM's table is back. */

#define SRM_MATRIX      0xFEB76014
#define SRM_INPUTS      0x2A
#define SRM_ALLOCATE    5               /* input, and also the number of the movie request in it */
static CONFIG_INT("movie.card", movie_card, 0);         /* 0 = Canon's setting, 1 = CF, 2 = SD */
static uint32_t movie_card_matrix[SRM_INPUTS * 2][2];

/* Continuous numbering: go on from the last number of either card, as Canon does after its card setting changes.
 * Without it both cards could get a clip with the same name. FE2C33A0 takes the higher of srm[8] and the card's last. */
static void movie_card_number(uint32_t * srm, int card)
{
    if (srm[10] == 1)
        FN(0xFE2C33A0)(srm, card, FN(0xFE3C4BE2)(srm[4 + card]));
}

static uintptr_t movie_card_allocate(uint32_t * srm, uint32_t * msg, uintptr_t t)
{
    uint32_t * object = (uint32_t *) srm[2];
    int want = movie_card - 1, now = srm[9];
    if (msg[1] != SRM_ALLOCATE || object[7] || want < 0 || want > 1 || want == now || ((uint32_t *) srm[4 + want])[2])
        return FN(0xFE2C3FB4)(srm, msg, t);             /* also when the other card is not there */
    uint32_t next = srm[16];
    srm[9] = want;
    movie_card_number(srm, want);
    srm[16] = -1;                                       /* no "Auto switch card" on the way: it writes Canon's setting */
    uintptr_t r = FN(0xFE2C36E4)(srm, msg);
    srm[9] = now;
    srm[16] = next;
    movie_card_number(srm, now);
    FN(0xFE2C02EA)(srm);                                /* as the dispatcher does: room left, on Canon's card */
    return r;
}

/* 1 when the exchange is in place */
static int movie_card_hook()
{
    uint32_t * srm = *(uint32_t **) 0x5160;
    if (!srm || (uint32_t) srm & 3 || (uint32_t) srm >= 0x10000000)
        return 0;
    uint32_t * object = (uint32_t *) srm[2];
    if (!object || (uint32_t) object & 3 || (uint32_t) object >= 0x10000000 || !streq((char *) object[0], "StateObject"))
        return 0;
    if (object[4] == (uint32_t) movie_card_matrix)
        return 1;
    const uint32_t (* rom)[2] = (void *) SRM_MATRIX;
    if (object[4] != SRM_MATRIX || object[5] != SRM_INPUTS || object[6] != 2 || rom[SRM_ALLOCATE * 2][1] != 0xFE2C3FB5)
        return 0;
    memcpy(movie_card_matrix, rom, sizeof(movie_card_matrix));
    movie_card_matrix[SRM_ALLOCATE * 2][1] = movie_card_matrix[SRM_ALLOCATE * 2 + 1][1] = (uint32_t) movie_card_allocate;
    object[4] = (uint32_t) movie_card_matrix;
    return 1;
}
static void movie_card_init(void * unused) { movie_card_hook(); }
INIT_FUNC("movie_card", movie_card_init);
