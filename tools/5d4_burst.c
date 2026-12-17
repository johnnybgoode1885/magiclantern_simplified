/* Offline RAW burst merge. Inputs are matching little-endian unpacked
 * uint16 Bayer rasters. The first input fixes framing and motion timing. */
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include "../modules/raw_video/mlv_lite/burst_merge.h"
static unsigned number(const char *s)
{
    char *end;
    errno=0;
    unsigned long n=strtoul(s,&end,10);
    return errno || *end || end==s || n>16383 ? 0 : (unsigned)n;
}
int main(int argc,char **argv)
{
    if (argc<8 || argc>14) {
        fprintf(stderr,"usage: 5d4_burst width height white threshold output.raw ref.raw other.raw [...]\n");
        return 2;
    }
    unsigned w=number(argv[1]),h=number(argv[2]),white=number(argv[3]),limit=number(argv[4]);
    if (w<64 || (w&1) || h<64 || w>8192 || h>8192 || !white || !limit || limit>4096) return 2;
    unsigned count=0;
    struct burst_frame frames[8]={0};
    int rc=1;
    uint16_t *output=malloc(w*h*2);
    if (!output) return 1;
    for(int i=6;i<argc;i++)
    {
        uint16_t *p=malloc(w*h*2);
        if (!p) goto done;
        FILE *fp=fopen(argv[i],"rb");
        if (!fp) { free(p); goto done; }
        int ok=fread(p,2,w*h,fp)==w*h && fgetc(fp)==EOF && !ferror(fp);
        fclose(fp);
        if (!ok) { free(p); goto done; }
        for(unsigned j=0;j<w*h;j++) if (p[j]>16383) { free(p); goto done; }
        frames[count].p=p;
        if (count && !burst_align(frames[0].p,&frames[count],w,h)) {
            fprintf(stderr,"Skipped ambiguous alignment: %s\n",argv[i]);
            free(p);
            continue;
        }
        fprintf(stderr,"%s shift %d %d\n",argv[i],frames[count].x,frames[count].y);
        count++;
    }
    if (!burst_merge(frames,count,w,h,white,limit,output)) goto done;
    FILE *out=fopen(argv[5],"wbx");
    if (!out) goto done;
    int ok=fwrite(output,2,w*h,out)==w*h;
    if (!fclose(out) && ok) rc=0;
    else remove(argv[5]);
done:
    for(unsigned i=0;i<count;i++) free((void*)frames[i].p);
    free(output);
    return rc;
}
