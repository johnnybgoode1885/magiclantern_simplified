#ifndef LJ_CATALOG_H
#define LJ_CATALOG_H
/* Only the FHD25 layout emitted by the 5D4 recorder. Read little-endian
 * fields via memcpy since archived RAWI blocks can be unaligned. */
struct clip_meta {
    uint64_t guid;
    unsigned frames,chunks,w,h,bits,header,sound,bggr;
};
static inline uint32_t clip_word(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v,p,4);
    return v;
}
static int clip_name_ok(const char *p)
{
    unsigned n=0;
    while (n<13 && p[n])
    {
        char c=p[n++];
        if (!(c>='0' && c<='9') && !(c>='A' && c<='Z') &&
            !(c>='a' && c<='z') && c!='_' && c!='.') return 0;
    }
    return n>=5 && n<=12 && !memcmp(p+n-4,".MLV",4);
}
static int clip_meta_read(const char *path,struct clip_meta *out)
{
    struct clip_meta meta={0};
    char part[64];
    unsigned len=strlen(path);
    if (len<5 || len>=sizeof part) return 0;
    memcpy(part,path,len+1);
    for (unsigned i=0;!i || i<meta.chunks;i++)
    {
        if (!review_ready()) return 0;
        if (i) snprintf(part+len-2,3,"%02u",i-1);
        FILE *fp=FIO_OpenFile(part,O_RDONLY);
        if (!fp) return 0;
        mlv_file_hdr_t h;
        uint8_t b[180+84+32+32];
        int ok=FIO_ReadFile(fp,&h,sizeof h)==sizeof h &&
            !memcmp(h.fileMagic,"MLVI",4) && h.blockSize==sizeof h &&
            h.videoClass==33 && h.audioClass<=1 && h.fileGuid && h.fileNum==i &&
            h.fileCount && h.fileCount<=100 && h.sourceFpsNom==25000 &&
            h.sourceFpsDenom==1000 &&
            (h.videoFrameCount || (i && i+1==h.fileCount && h.audioClass && h.audioFrameCount)) &&
            h.videoFrameCount<=10000000u-meta.frames;
        unsigned bytes=ok ? 296+32*h.audioClass : 0;
        if (ok) ok=FIO_ReadFile(fp,b,bytes)==(int)bytes;
        /* Newer clips carry shooting data and a slate here, older ones frames. */
        struct clip_data extra;
        unsigned more=ok && FIO_ReadFile(fp,&extra,sizeof extra)==(int)sizeof extra &&
            !memcmp(&extra.rtci,"RTCI",4) && extra.rtci.blockSize==sizeof extra.rtci &&
            !memcmp(&extra.info,"INFO",4) ? sizeof extra : 0;
        FIO_CloseFile(fp);
        if (!ok || memcmp(b,"RAWI",4) || clip_word(b+4)!=180 ||
            memcmp(b+180,"IDNT",4) || clip_word(b+184)!=84 ||
            memcmp(b+264,"RAWC",4) || clip_word(b+268)!=32 ||
            (h.audioClass && (memcmp(b+296,"WAVI",4) || clip_word(b+300)!=32))) return 0;
        unsigned channels=h.audioClass ? clip_word(b+312)>>16 : 0;
        if (h.audioClass && ((channels!=1 && channels!=2) ||
            (clip_word(b+312)&0xffff)!=1 || clip_word(b+316)!=48000 ||
            clip_word(b+320)!=96000*channels || clip_word(b+324)!=((16u<<16)|2*channels))) return 0;
        unsigned w=clip_word(b+32), rows=clip_word(b+28), white=clip_word(b+52);
        unsigned bits=white==16383 ? 14 : white==4095 ? 12 : white==1023 ? 10 : 0;
        unsigned cfa=clip_word(b+96);
        if (!bits || w<360 || w>2248 || w%8 || rows<2 || rows>1265 ||
            clip_word(b+16)!=(w|(rows<<16)) || clip_word(b+44)!=14 ||
            clip_word(b+36)!=w*14/8 || clip_word(b+40)!=w*14/8*rows ||
            (cfa!=0x02010100 && cfa!=0x01000201 && cfa!=0x00010102)) return 0;
        if (!i) meta=(struct clip_meta){h.fileGuid,0,h.fileCount,w,rows,bits,
                                        sizeof h+bytes+more,channels,cfa==0x00010102};
        else if (meta.guid!=h.fileGuid || meta.chunks!=h.fileCount || meta.w!=w ||
            meta.h!=rows || meta.bits!=bits || meta.sound!=channels ||
            meta.bggr!=(cfa==0x00010102)) return 0;
        /* Clips tagged 0x02010100 by earlier builds hold GBRG data too. */
        meta.frames+=h.videoFrameCount;
    }
    *out=meta;
    return 1;
}
#endif
