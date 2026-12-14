/* PC-side 4-code segment resolver. Uses only the JPEG packet and decoded Y. */
#include <math.h>
#include <assert.h>
#include <stdio.h>
#include <jpeglib.h>

static void refine(unsigned char *packet,unsigned long bytes,unsigned char *y,
                   unsigned w,unsigned h,unsigned *stats)
{
    struct jpeg_error_mgr err;
    struct jpeg_decompress_struct d;
    d.err=jpeg_std_error(&err);
    jpeg_create_decompress(&d);
    jpeg_mem_src(&d,packet,bytes);
    assert(jpeg_read_header(&d,TRUE)==JPEG_HEADER_OK);
    assert(d.image_width==w && d.image_height==h);
    for(int i=0;i<64;i++) assert(d.quant_tbl_ptrs[0]->quantval[i]==1);
    jvirt_barray_ptr *planes=jpeg_read_coefficients(&d);
    double basis[8][8];
    for(int i=0;i<8;i++) for(int k=0;k<8;k++)
        basis[i][k]=k ? 0.5*cos((2*i+1)*k*acos(-1.)/16.) : sqrt(0.125);
    for(unsigned row=0;row<h;row+=8){
        JBLOCKROW block=(*d.mem->access_virt_barray)((j_common_ptr)&d,planes[0],row/8,1,FALSE)[0];
        for(unsigned i=0;i<8;i++) for(unsigned col=0;col<w;col++){
            unsigned char *sample=y+(row+i)*w+col;
            if(*sample<4 || *sample>12 || (*sample&3)) continue;
            const JCOEF *q=block[col/8];
            double value=128;
            for(int u=0;u<8;u++) for(int v=0;v<8;v++)
                value+=basis[i][u]*basis[col%8][v]*q[u*8+v];
            stats[0]++;
            if(value<*sample){ (*sample)--; stats[1]++; }
        }
    }
    jpeg_finish_decompress(&d);
    jpeg_destroy_decompress(&d);
}
/* Decode one verified WJB1 band to unpacked little-endian Bayer codes. */
#include <stdlib.h>
static void strict(j_common_ptr c,int level)
{
    if(level<0) (*c->err->error_exit)(c);
}
#include <string.h>
/* Export the system libjpeg default Huffman tables in Canon marker order.
 * The caller verifies their digest before reconstructing any scan. */
static int emit_huffman(void)
{
    struct jpeg_compress_struct c;
    struct jpeg_error_mgr err;
    c.err=jpeg_std_error(&err);
    jpeg_create_compress(&c);
    c.input_components=3;
    c.in_color_space=JCS_YCbCr;
    jpeg_set_defaults(&c);
    for(int ac=0;ac<2;ac++) for(int t=0;t<2;t++){
        JHUFF_TBL *tab=ac?c.ac_huff_tbl_ptrs[t]:c.dc_huff_tbl_ptrs[t];
        if(!tab) return 3;
        unsigned count=0;
        for(int i=1;i<=16;i++) count+=tab->bits[i];
        if(count>256 || putchar(16*ac+t)==EOF ||
           fwrite(tab->bits+1,1,16,stdout)!=16 ||
           fwrite(tab->huffval,1,count,stdout)!=count) return 4;
    }
    jpeg_destroy_compress(&c);
    return fflush(stdout)!=0;
}

int main(int argc,char **argv)
{
    if(argc==2 && !strcmp(argv[1],"--huffman")) return emit_huffman();
    if(argc!=5) return 2;
    unsigned w=atoi(argv[1]),h=atoi(argv[2]),n=atoi(argv[3]),factor=atoi(argv[4]);
    if(w<16 || w>8192 || w%16 || !h || h>4096 || h%8 ||
       !n || n>0x1000000+591 || factor<1 || factor>4) return 2;
    unsigned char *packet=malloc(n), *pixels=malloc(2*w*h), *out=malloc(2*w);
    if(!packet || !pixels || !out || fread(packet,1,n,stdin)!=n) return 2;
    struct jpeg_error_mgr err;
    struct jpeg_decompress_struct d;
    d.err=jpeg_std_error(&err);
    err.emit_message=strict;
    jpeg_create_decompress(&d);
    jpeg_mem_src(&d,packet,n);
    if(jpeg_read_header(&d,TRUE)!=JPEG_HEADER_OK || d.image_width!=w ||
       d.image_height!=h || d.data_precision!=8 || d.num_components!=3 ||
       d.progressive_mode || d.arith_code || d.comps_in_scan!=3 ||
       d.jpeg_color_space!=JCS_YCbCr) return 3;
    for(int i=0;i<3;i++){
        jpeg_component_info *c=&d.comp_info[i];
        if(c->h_samp_factor!=(i?1:2) || c->v_samp_factor!=1 ||
           c->quant_tbl_no!=(i?1:0) || c->component_id!=i+1) return 3;
    }
    if(!d.quant_tbl_ptrs[0] || !d.quant_tbl_ptrs[1]) return 3;
    /* JPEG Annex K.2 chroma, scaled to 19 percent in zigzag order. */
    static const int order[]={0,1,8,16,9,2,3,10,17,24,32,25,18,11};
    static const int base[]={17,18,18,24,21,24,47,26,26,47,99,66,56,66};
    unsigned table[64];
    for(int i=0;i<64;i++) table[i]=19;
    for(int i=0;i<14;i++) table[order[i]]=(base[i]*19+50)/100;
    for(int i=0;i<64;i++)
        if(d.quant_tbl_ptrs[0]->quantval[i]!=1 ||
           d.quant_tbl_ptrs[1]->quantval[i]!=factor*table[i]) return 3;
    d.raw_data_out=TRUE;
    if(!jpeg_start_decompress(&d)) return 3;
    JSAMPROW rows[3][8];
    JSAMPARRAY planes[3]={rows[0],rows[1],rows[2]};
    for(unsigned y=0;y<h;y+=8){
        for(unsigned i=0;i<8;i++){
            rows[0][i]=pixels+(y+i)*w;
            rows[1][i]=pixels+w*h+(y+i)*w/2;
            rows[2][i]=rows[1][i]+w*h/2;
        }
        if(jpeg_read_raw_data(&d,planes,8)!=8) return 3;
    }
    if(!jpeg_finish_decompress(&d) || d.src->bytes_in_buffer) return 3;
    jpeg_destroy_decompress(&d);
    unsigned stats[2]={0};
    refine(packet,n,pixels,w,h,stats);
    for(unsigned y=0;y<h;y++){
        for(unsigned x=0;x<w;x++){
            unsigned upper=pixels[y*w+x]/4;
            out[2*x+1]=upper>3?3:upper;
            out[2*x]=pixels[w*h+(x%2)*w*h/2+(y*w+x)/2];
        }
        if(fwrite(out,1,2*w,stdout)!=2*w) return 4;
    }
    free(packet);free(pixels);free(out);
    return fflush(stdout)!=0;
}
