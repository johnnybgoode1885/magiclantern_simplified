/* Shooting data and sensor levels from a full-size 5D4 CR2. */
#ifndef HDRPLUS_CR2_INFO_H
#define HDRPLUS_CR2_INFO_H

#include "hdrplus_cr2.h"

struct cr2_photo
{
    uint32_t model, shutter_num, shutter_den, aperture_num, aperture_den, iso;
    unsigned x, y, width, height;
    unsigned white;         /* Canon's specular white level for this file */
    uint16_t balance[3];    /* as-shot R, G, B gains, G = 1024 */
    unsigned orientation;
    uint32_t seconds;       /* time of day */
    char date[20];          /* YYYY:MM:DD HH:MM:SS */
};

static inline int cr2_ifd_entry(const struct cr2_input *input, uint32_t ifd,
                                unsigned tag, unsigned type, unsigned min_count,
                                uint32_t *value)
{
    uint8_t entry[12];
    if (ifd < 16 || !cr2_read_at(input, ifd, entry, 2))
        return 0;
    unsigned count = cr2_u16(entry);
    if (count > 256 || count * 12u > input->size - ifd - 2)
        return 0;
    for (unsigned i = 0; i < count; i++)
    {
        if (!cr2_read_at(input, ifd + 2 + i * 12, entry, sizeof(entry)))
            return 0;
        uint32_t n = cr2_u32(entry + 4);
        if (cr2_u16(entry) == tag && cr2_u16(entry + 2) == type && n >= min_count)
        {
            *value = type == 3 && n == 1 ? cr2_u16(entry + 8) : cr2_u32(entry + 8);
            return 1;
        }
    }
    return 0;
}

static inline int cr2_photo_info(const struct cr2_bayer *image, struct cr2_photo *photo)
{
    const struct cr2_input *input = &image->input;
    uint8_t data[18];
    uint32_t root, exif, canon, offset;
    if (!cr2_read_at(input, 4, data, 4) ||
        !(root = cr2_u32(data)) || !cr2_ifd_entry(input, root, 0x8769, 4, 1, &exif) ||
        !cr2_ifd_entry(input, exif, 0x927c, 7, 4, &canon) ||
        !cr2_ifd_entry(input, canon, 0x10, 4, 1, &photo->model) ||
        !cr2_ifd_entry(input, exif, 0x829a, 5, 1, &offset) ||
        !cr2_read_at(input, offset, data, 8))
        return 0;
    photo->shutter_num = cr2_u32(data);
    photo->shutter_den = cr2_u32(data + 4);
    if (!cr2_ifd_entry(input, exif, 0x829d, 5, 1, &offset) ||
        !cr2_read_at(input, offset, data, 8))
        return 0;
    photo->aperture_num = cr2_u32(data);
    photo->aperture_den = cr2_u32(data + 4);
    if (!cr2_ifd_entry(input, exif, 0x8827, 3, 1, &photo->iso) ||
        !cr2_ifd_entry(input, canon, 0xe0, 3, 9, &offset) ||
        !cr2_read_at(input, offset, data, sizeof(data)) ||
        cr2_u16(data + 2) != image->width || cr2_u16(data + 4) != image->height)
        return 0;
    photo->x = cr2_u16(data + 10);
    photo->y = cr2_u16(data + 12);
    unsigned right = cr2_u16(data + 14), bottom = cr2_u16(data + 16);
    if (right < photo->x || bottom < photo->y || right >= image->width || bottom >= image->height)
        return 0;
    photo->width = right - photo->x + 1;
    photo->height = bottom - photo->y + 1;
    if (!cr2_ifd_entry(input, exif, 0x9003, 2, 20, &offset) ||
        !cr2_read_at(input, offset, photo->date, sizeof(photo->date)) || photo->date[19])
        return 0;
    for (unsigned i = 11; i < 19; i++)
        if (i != 13 && i != 16 && (photo->date[i] < '0' || photo->date[i] > '9'))
            return 0;
    const char *t = photo->date;
    photo->seconds = ((t[11] - '0') * 10 + t[12] - '0') * 3600 +
                     ((t[14] - '0') * 10 + t[15] - '0') * 60 + (t[17] - '0') * 10 + t[18] - '0';
    uint32_t orientation;
    photo->orientation = 1;
    if (cr2_ifd_entry(input, root, 0x112, 3, 1, &orientation) && orientation >= 1 && orientation <= 8)
        photo->orientation = orientation;
    /* 5D4 ColorData, version 13. Another version has other offsets. */
    if (!cr2_ifd_entry(input, canon, 0x4001, 3, 0x311, &offset) ||
        !cr2_read_at(input, offset, data, 2) || cr2_u16(data) != 13 ||
        !cr2_read_at(input, offset + 0x3f * 2, data, 8))
        return 0;
    photo->balance[0] = cr2_u16(data);
    photo->balance[1] = cr2_u16(data + 2);
    photo->balance[2] = cr2_u16(data + 6);
    if (!photo->balance[0] || !photo->balance[1] || !photo->balance[2] ||
        !cr2_read_at(input, offset + 0x30f * 2, data, 2))
        return 0;
    photo->white = cr2_u16(data);
    if (photo->white < 8192 || photo->white > 16383)
        return 0;
    return photo->shutter_num && photo->shutter_den && photo->aperture_num &&
           photo->aperture_den && photo->iso;
}

static inline int cr2_same_exposure(const struct cr2_photo *a, const struct cr2_photo *b)
{
    return a->model == b->model && a->iso == b->iso &&
           a->x == b->x && a->y == b->y && a->width == b->width && a->height == b->height &&
           (uint64_t)a->shutter_num * b->shutter_den == (uint64_t)b->shutter_num * a->shutter_den &&
           (uint64_t)a->aperture_num * b->aperture_den == (uint64_t)b->aperture_num * a->aperture_den;
}

#endif
