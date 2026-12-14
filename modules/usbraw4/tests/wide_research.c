/* Exercise the offline contracts and wrap a synthetic JPEG or scan from stdin. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "../wide_complete.h"
#include "../wide_crc.h"
#include "../wide_file.h"
#include "../wide_jpeg.h"
#include "../wide_quality.h"

static void contracts(void)
{
    struct wj_pool pool;
    uint32_t offset;
    assert(wj_init(&pool, 68 * 1024, 64 * 1024));
    uint32_t id = wj_reserve(&pool, &offset);
    assert(id && !offset && !wj_release(&pool, id));
    assert(wj_commit(&pool, id, 17 * 1024, 1));
    assert(pool.live[0].extent == 24 * 1024);
    assert(wj_release(&pool, id));
    uint32_t next = wj_reserve(&pool, &offset);
    assert(next && next != id && !wj_release(&pool, id));
    assert(!wj_commit(&pool, next, 1024, 0));
    assert(pool.fault && !wj_reserve(&pool, &offset));

    const struct wc_expected job = {1, 1, 0x40001000, 8192};
    uint32_t event[] = {0, job.tag, job.src, job.dst, job.dst + 4096, 4096};
    assert(wc_pair_length(&job, event, 0, 4096, 0, 4096, 7) == 4096);
    assert(!wc_pair_length(&job, event, 0, 4096, 1, 8192, 7));
    event[5]++;
    assert(wc_pair_length(&job, event, 0, 4096, 1, 8192, 7) == 4097);
    event[5] = 8193;
    assert(!wc_pair_length(&job, event, 0, 4096, 1, 8192, 7));

    assert(wj_factor(4, 0, 250000) == 1);
    assert(wj_factor(2, 2, 160000) == 2);
    assert(wj_delayed(1, 199999) == 1 && wj_delayed(1, 200000) == 2);
    const unsigned ages[] = {75000, 150000, 250000}, counts[] = {3, 7, 13};
    for (unsigned i = 0; i < 3; i++) {
        assert(wj_factor(4, 1, ages[i] - 1) == i + 1);
        assert(wj_factor(4, 1, ages[i]) == i + 2);
        assert(wj_factor(4, counts[i], 0) == i + 2);
    }
}

int main(int argc, char **argv)
{
    if (argc != 4) return 1;
    contracts();
    unsigned seq = atoi(argv[1]), factor = atoi(argv[2]), scan = atoi(argv[3]);
    uint8_t header[4096], packet[16384];
    unsigned n = fread(packet, 1, sizeof(packet), stdin);
    assert(n >= 4 && feof(stdin) && wf_open(header, sizeof(header), 1, seq));
    struct wcrc_tables tables;
    wcrc_init(&tables);
    unsigned split = n / 2;
    uint32_t crc = wcrc_update(&tables, 0, packet, split, 1);
    crc = wcrc_update(&tables, crc, packet + split, n - split, 0);
    assert(crc == wf_crc(packet, n));
    unsigned size = wf_seal(packet, sizeof(packet), n, crc, 1, seq,
                            (seq / 2) * 40000, 32, 40, factor, 1, scan);
    assert(size && fwrite(header, 1, sizeof(header), stdout) == sizeof(header));
    return fwrite(packet, 1, size, stdout) == size ? 0 : 1;
}
