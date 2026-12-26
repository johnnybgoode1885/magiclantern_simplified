#include "lj_play.h"
#include "../../../platform/5D4.133/include/platform/review_color.h"
#include "lj_grade.h"
static int play_color,play_render_color,play_bggr;
static struct play_grade play_settings,play_current;
static unsigned play_seed;
enum { PLAY_W=360, PLAY_H=204, PLAY_MAX=0x501000 };
static unsigned play_w,play_h,play_rows,play_next,play_offset,play_frame;
static uint8_t *play_image;
static unsigned play_depth,play_chunks,play_chunk,play_base,play_prev;
static uint64_t play_stamp;
static int review_ready(void);
static int play_row(void *ctx,unsigned y,const uint16_t *row,unsigned w,unsigned bits)
{
    if (!(y%32) && !review_ready()) return 0;
    unsigned depth=bits<play_depth?bits:play_depth;
    if (play_render_color)
    {
        /* EOS R mlv_play quality switch, adapted to the 5D4 GBRG writer.
         * Keep the even-row pair (G B) for the odd row (R G). Ignore a trailing odd row. */
        unsigned pairs=play_h/2;
        if (!pairs || y/2>=pairs) return 1;
        unsigned a=(y/2)*play_rows/pairs;
        if (a==(y/2+1)*play_rows/pairs) return 1;
        uint16_t *rg=ctx;
        if (!rg) return 0;
        for (unsigned x=0;x<PLAY_W;x++)
        {
            unsigned col=((2*x+1)*w/(2*PLAY_W))&~1u;
            if (!(y&1))
            {
                rg[2*x]=row[col];
                rg[2*x+1]=row[col+1];
            }
            else
            {
                unsigned shift=14-depth;
                unsigned g,r,b;
                if (play_bggr)
                {   /* Legacy 0x00010102 clips: unchanged mapping. */
                    g=(rg[2*x+1]+row[col]+1)/2;
                    b=rg[2*x]<<shift; r=row[col+1]<<shift;
                }
                else
                {   /* GBRG: G B / R G. */
                    g=(rg[2*x]+row[col+1]+1)/2;
                    b=rg[2*x+1]<<shift; r=row[col]<<shift;
                }
                play_image[a*PLAY_W+x]=grade_pixel(play_current,r,g<<shift,b,x,a,play_seed);
            }
        }
        return 1;
    }
    if (y&1) return 1;
    /* Select one even source row per output band, including odd heights. */
    unsigned a=(y/2)*play_rows/((play_h+1)/2);
    unsigned b=(y/2+1)*play_rows/((play_h+1)/2);
    if (a!=b)
        for (unsigned x=0;x<PLAY_W;x++)
        {
            unsigned col=(x*w/PLAY_W&~1u)+!!play_bggr;     /* green: G B on even rows, B G in old clips */
            unsigned value=row[col]<<(14-depth);
            play_image[a*PLAY_W+x]=review_ink(value,2048);
        }
    return 1;
}
#include "lj_seek.h"
static struct seek_map play_index;
/* Resume at the next block on forward playback. Validate the header
 * again after every open, including when seeking backwards. */
static int play_read(unsigned n)
{
    uint32_t size;
    if (!play_w || (play_w&1) || play_w>2248 || !play_h || play_h>1265 || n>=review_count || !play_chunks || play_chunks>100 ||
        play_depth<10 || play_depth>14) return 0;
    if (play_index.guid!=review_guid || play_index.count!=review_count)
    {
        memset(&play_index,0,sizeof play_index);
        play_index.guid=review_guid;
        play_index.count=review_count;
        play_offset=0;
    }
    const struct seek_mark *mark=NULL;
    if (!play_offset || n<play_next || n-play_next>32)
        mark=seek_near(&play_index,n);
    if (mark && (!play_offset || n<play_next || mark->ordinal>play_next))
    {
        play_next=mark->ordinal; play_offset=mark->pos;
        play_base=mark->base; play_chunk=mark->chunk;
    }
    else mark=NULL;
    if (!play_offset || n<play_next)
    {
        play_next=play_base=play_chunk=0;
        play_offset=review_header;
    }
    FILE *fp=NULL;
    mlv_file_hdr_t h;
    int ok=0;
    for (;;)
    {
        if (play_chunk>=play_chunks || !review_ready()) goto done;
        char name[64];
        snprintf(name,sizeof(name),"%s",review_name);
        int len=strlen(name);
        if (len<4) goto done;
        if (play_chunk) snprintf(name+len-2,3,"%02u",play_chunk-1);
        if (FIO_GetFileSize(name,&size)) goto done;
        fp=FIO_OpenFile(name,O_RDONLY);
        if (!fp || FIO_ReadFile(fp,&h,sizeof h)!=sizeof h || memcmp(h.fileMagic,"MLVI",4) ||
            h.blockSize!=sizeof h || h.fileGuid!=review_guid || h.videoClass!=33 ||
            h.fileNum!=play_chunk || h.fileCount!=play_chunks ||
            play_base>review_count || h.videoFrameCount>review_count-play_base ||
            (play_chunk+1==play_chunks && h.videoFrameCount!=review_count-play_base) ||
            play_next>play_base+h.videoFrameCount) goto done;
        if (mark && (mark->size!=size || mark->frames!=h.videoFrameCount ||
            play_next>=play_base+h.videoFrameCount)) goto done;
        if (n<play_base+h.videoFrameCount) break;
        FIO_CloseFile(fp);
        fp=NULL;
        play_base+=h.videoFrameCount;
        play_next=play_base;
        play_chunk++;
        play_offset=review_header;
        mark=NULL;      /* belongs to the piece that was left */
    }
    for (unsigned blocks=0;blocks<16384 && review_ready();blocks++)
    {
        mlv_vidf_hdr_t v;
        unsigned pos=play_offset;
        if (pos>size || size-pos<sizeof v ||
            FIO_SeekSkipFile(fp,pos,SEEK_SET)!=(int64_t)pos ||
            FIO_ReadFile(fp,&v,sizeof v)!=sizeof v ||
            v.blockSize<16 || v.blockSize>size-pos) break;
        if (mark && (memcmp(v.blockType,"VIDF",4) || v.frameNumber!=mark->number ||
            v.timestamp!=mark->stamp)) break;
        play_offset+=v.blockSize;
        if (!memcmp(v.blockType,"NULL",4)) continue;
        if (!memcmp(v.blockType,"AUDF",4))
        {
            /* This writer uses unpadded, word-aligned mono or stereo PCM. */
            uint32_t pad;
            memcpy(&pad,(const uint8_t *)&v+20,sizeof pad);
            if (h.audioClass!=1 || v.blockSize<=24 || (v.blockSize&3) || pad) break;
            continue;
        }
        if (memcmp(v.blockType,"VIDF",4) || v.blockSize<=sizeof v ||
            v.frameSpace>=v.blockSize-sizeof v) break;
        unsigned bytes=v.blockSize-sizeof v-v.frameSpace;
        if (bytes>PLAY_MAX || bytes<4) break;
        if (!mark && play_next>play_base && (v.frameNumber<=play_prev || v.timestamp<play_stamp)) break;
        mark=NULL;
        seek_add(&play_index,(struct seek_mark){v.timestamp,play_next,play_chunk,
                 play_base,pos,v.frameNumber,size,h.videoFrameCount});
        play_prev=v.frameNumber;
        play_stamp=v.timestamp;
        if (play_next++!=n) continue;
        pos+=sizeof v+v.frameSpace;
        if (FIO_SeekSkipFile(fp,pos,SEEK_SET)!=(int64_t)pos) break;
        play_render_color=play_color;
        play_current=play_settings;
        play_seed=v.frameNumber;
        unsigned extra=play_render_color ? 2*PLAY_W*sizeof(uint16_t) : 0;
        struct play_jpeg *j=fio_malloc(sizeof(*j)+extra+bytes);
        if (!j) break;
        uint8_t *data=(uint8_t *)(j+1)+extra;
        play_rows=PLAY_W*play_h/play_w;
        if (play_rows>PLAY_H) play_rows=PLAY_H;
        if (play_render_color && play_rows>play_h/2) play_rows=play_h/2;
        if (!play_image) play_image=fio_malloc(PLAY_W*PLAY_H);
        if (play_image && play_rows && FIO_ReadFile(fp,data,bytes)==(int)bytes)
            ok=play_decode(j,data,bytes,play_w,play_h,play_row,j+1);
        fio_free(j);
        play_frame=v.frameNumber;
        break;
    }
done:
    if (fp) FIO_CloseFile(fp);
    if (!ok)
    {
        play_offset=0;
        memset(&play_index,0,sizeof play_index);
    }
    return ok;
}
