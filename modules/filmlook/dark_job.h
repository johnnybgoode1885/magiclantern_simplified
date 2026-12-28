#pragma once
/* Card and decoder sequence. The test supplies the same interfaces on a simulated card. */
struct dark_job {
    struct dark_frame frame;
    struct dark_source source;
    struct card_info *card;
    char dir[40],path[64],output[64];
    FILE *file;
    uint8_t *io;
    unsigned requested,written;
    int absolute_cube;
    const char *name;
    unsigned char grid[729][3];
    struct dark_settings settings;
};

static int dark_find(struct dark_job *job)
{
    struct fio_file *entry=alloc_fio_file();
    if (!entry) return 0;
    struct fio_dirent *dir=FIO_FindFirstEx(job->dir,entry);
    if (dir && !((uintptr_t)dir&1)) {
        do {
            struct file_info info=convert_fio_file_info(entry);
            /* On 1.3.3 the generic timestamp field holds the size. */
            if (!(info.mode&0x10))
                dark_consider(&job->source,info.name,((const uint32_t *)entry)[4],job->requested);
        } while (!photo_stopped() && !FIO_FindNextEx(dir,entry));
        FIO_FindClose(dir);
    }
    free(entry);
    return job->source.number && !job->source.ambiguous && !photo_stopped();
}

enum { IO_BYTES=32768 };
static int dark_read(void *ctx,uint32_t off,void *dest,unsigned n)
{
    struct dark_job *job=ctx;
    if (photo_stopped() || n>IO_BYTES || FIO_SeekSkipFile(job->file,off,SEEK_SET)!=off ||
        FIO_ReadFile(job->file,job->io,n)!=(int)n) return 0;
    memcpy(dest,job->io,n);
    return 1;
}
static int dark_write(void *ctx,const void *data,unsigned n)
{
    struct dark_job *job=ctx;
    if (photo_stopped() || get_shooting_card()!=job->card ||
        FIO_WriteFile(job->file,data,n)!=(int)n) return 0;
    job->written+=n;
    return 1;
}

static struct dark_job *active;
static int dark_stop(void)
{
    progress=active->frame.progress;
    get_ms_clock();
    return photo_stopped() || active->card!=get_shooting_card();
}

static int dark_create(struct dark_job *job)
{
    char folder[40];
    snprintf(folder,sizeof(folder),"%c:/DARKROOM",job->dir[0]);
    if (FIO_CreateDirectory(folder)) return 0;
    char stem[9];
    memcpy(stem,job->source.name,8);
    stem[8]=0;
    snprintf(folder,sizeof(folder),"%c:/DARKROOM/%s",job->dir[0],stem);
    if (FIO_CreateDirectory(folder)) return 0;
    for (unsigned version=1;version<=9999 && !dark_stop();version++) {
        snprintf(job->output,sizeof(job->output),"%s/%c%02u_%04u.JPG",folder,"FSLP"[job->settings.engine],job->settings.index+1,version);
        uint32_t size;
        if (!FIO_GetFileSize(job->output,&size)) continue;
        job->file=FIO_OpenFile(job->output,O_CREAT|O_EXCL|O_WRONLY|O_SYNC);
        return job->file!=NULL;
    }
    return 0;
}

static const char *dark_develop(struct dark_job *job)
{
    struct dark_frame *d=&job->frame;
    if (!dark_find(job)) return job->source.ambiguous?"Duplicate CR2 number":"CR2 not found";

    snprintf(job->path,sizeof(job->path),"%s/%s",job->dir,job->source.name);
    uint32_t size;
    if (FIO_GetFileSize(job->path,&size) || !(job->file=FIO_OpenFile(job->path,O_RDONLY)))
        return "Cannot open CR2";
    struct cr2_input input={job,size,dark_read};
    if (!dark_header(d,&input)) return "Need full 5D4 RAW";
    if (!job->requested && !number) number=job->source.number;
    unsigned bytes=d->raw.end-d->raw.start;
    if (bytes>SRM_BYTES || DARK_BYTES>(unsigned)SRM_BYTES ||
        dark_work_bytes()+HJ_BUFFER>SRM_BYTES) return "RAW too large";
    uint8_t end[2];
    if (!dark_read(job,d->raw.end-2,end,2) || end[0]!=255 || end[1]!=217) return "Incomplete CR2";
    uint64_t space;
    if (!get_card_free_bytes(job->card,&space) || space<(96u<<20)) return "Need 96 MiB free";
    if (dark_stop() || !chip_free()) return "Decoder busy";
    if (srm_take(2)!=2 || srm_pending>=0 || srm_block[0][1]!=SRM_BYTES ||
        srm_block[1][1]!=SRM_BYTES || !(icu_uilock&UILOCK_SHUTTER)) return "Photo memory busy";
    uint8_t *input_buf=UNCACHEABLE(srm_block[0][0]);
    uint8_t *output_buf=UNCACHEABLE(srm_block[1][0]);
    if (!srm_block[0][0] || !srm_block[1][0] || input_buf==output_buf ||
        (((uintptr_t)input_buf|(uintptr_t)output_buf)&7)) return "Invalid RAW buffers";
    dark_sync();
    if (dark_stop() || FIO_SeekSkipFile(job->file,d->raw.start,SEEK_SET)!=d->raw.start ||
        FIO_ReadFile(job->file,input_buf,bytes)!=(int)bytes) return "CR2 read failed";
    FIO_CloseFile(job->file);
    job->file=NULL;
    if (input_buf[0]!=255 || input_buf[1]!=216 || input_buf[bytes-2]!=255 || input_buf[bytes-1]!=217)
        return "Invalid RAW strip";
    if (dark_stop() || !chip_ready() || !chip_start((uintptr_t)input_buf,bytes,(uintptr_t)output_buf,0))
        return "Decoder unavailable";
    if (!chip_wait()) return "Decode failed";
    dark_sync();
    if (dark_stop() || !dark_create(job)) return "Cannot create JPEG";
    d->packed=CACHEABLE(output_buf);
    d->jpeg.out=(uint8_t *)CACHEABLE(input_buf)+SRM_BYTES-HJ_BUFFER;
    d->jpeg.context=job;
    d->jpeg.write=dark_write;
    d->stop=dark_stop;
    snprintf(d->jpeg.description,sizeof(d->jpeg.description),"%s / %s",job->source.name,job->name);
    int ok=dark_render(d,CACHEABLE(input_buf));
    FIO_CloseFile(job->file);
    job->file=NULL;
    if (!ok || dark_stop() || !job->written || FIO_GetFileSize(job->output,&size) || size!=job->written) {
        if (get_shooting_card()==job->card) FIO_RemoveFile(job->output);
        return "JPEG failed";
    }
    snprintf(saved,sizeof(saved),"%s",job->output);
    return NULL;
}
