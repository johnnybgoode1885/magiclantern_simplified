/* Execute production MLV writer calls only. No encoder, sensor or card. */
#define USB_LJ_MIRROR
#include "../../raw_video/mlv_lite/mlv_lite_5d4.c"
char camera_model[32] = "Canon EOS 5D Mark IV";
uint32_t camera_model_id;
static struct output take;
static uint64_t total;

int fixture_writer(unsigned kind, uint8_t *src, unsigned size)
{
    switch (kind)
    {
        case 1:
            take = (struct output){0};
            out_width = 1920; out_height = 1080; out_bpp = 14;
            out_black = 2048; out_white = 16383;
            out_lj92 = out_audio_ch = 1;
            out_rawc_y = 3;
            fps_nom = 25000;
            session_guid = 100;
            memcpy(take.base, "B:/TEST.MLV", 12);
            return open_chunk(&take);
        case 2:
        {
            if (!take.ok || size < sizeof(mlv_vidf_hdr_t)) return 0;
            uint32_t base = (uintptr_t)src & 0x3fffffffu;
            lj_q[0].hdr = base;
            lj_q[0].addr = base + sizeof(mlv_vidf_hdr_t);
            lj_q[0].end = base + size;
            lj_q[0].frame = 0; lj_q[0].tick = 100;
            int written = 0;
            return lj_write_run(&take, 0, 1, 100, &written) && written == 1;
        }
        case 3:
            return take.ok && size > sizeof(mlv_audf_hdr_t) &&
                   lj_aud_emit(&take, (mlv_audf_hdr_t *)src, size - sizeof(mlv_audf_hdr_t), &total);
        case 4:
            close_chunk(&take);
            usbplus_lj_v1(4, NULL, 0, 0);
            return take.ok && take.frames == 1;
        default: return 0;
    }
}
