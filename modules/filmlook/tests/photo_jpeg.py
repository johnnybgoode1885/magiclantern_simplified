"""Check that the synthetic edge glow survives JPEG encoding. No camera I/O."""
from pathlib import Path
import subprocess
import tempfile
import cv2
import numpy as np

with tempfile.TemporaryDirectory() as d:
    binary = Path(d)/'edge'
    subprocess.run(['cc','-O2','-I',str(Path(__file__).resolve().parents[1]),
                    '-x','c','-','-o',binary],check=True,input=b'''
#include <stdint.h>
#include <stdio.h>
#include "grain.h"
#include "photo_grain.h"
#include "photo_halo.h"
static struct photo_glow g;
static uint32_t buf[128][PHOTO_PITCH/2];
int main(void) {
    for(int mode=0;mode<=2;mode++) {
        for(int y=0;y<128;y++) for(int x=0;x<256;x++)
            buf[y][x]=x<128?0xff00ff00:0x30003000;
        photo_halation(&g,buf[0],512,128,mode?3:0,mode==2);
        for(int y=0;y<128;y++) fwrite(buf[y],4,256,stdout);
    }
}
''')
    data = subprocess.check_output([binary])
frames = np.frombuffer(data,np.uint8).reshape(3,128,512,2).copy()
frames[...,0] ^= 128  # Canon's signed chroma to unsigned UYVY
def jpeg(frame):
    rgb = cv2.cvtColor(frame,cv2.COLOR_YUV2BGR_UYVY)
    ok, buf = cv2.imencode('.jpg',rgb,[cv2.IMWRITE_JPEG_QUALITY,90])
    assert ok
    return cv2.imdecode(buf,cv2.IMREAD_COLOR)
plain, color, mono = map(jpeg,frames)
def edge(im):
    return im[:,264:272,::-1].mean(axis=(0,1))
r,g,b = edge(color)
assert r > g+8 and g > b and r > edge(plain)[0]+15
assert np.ptp(edge(mono)) < 2 and edge(mono)[0] > edge(plain)[0]+8
assert np.array_equal(color[:,420:],plain[:,420:])
print('Decoded JPEG edge RGB',edge(plain),edge(color),edge(mono))
