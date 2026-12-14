from pathlib import Path
import struct,subprocess,sys,tempfile
import numpy as np
import cv2
import os
sys.path.insert(0, os.environ['ML_LOOKS_DIR'])
import looks
with tempfile.TemporaryDirectory() as folder:
    root=Path(folder)
    with Path(os.environ['ML_5D4_RAM']).open('rb') as f:
        f.seek(0x3c8e4)
        desc=f.read(128)
        f.seek(0x18d0800)
        frame=f.read(1856*506)
    looks.cube(root/'identity.cube', lambda x:x)
    cube=(root/'identity.cube').read_bytes()
    data=desc+frame+struct.pack('<I',len(cube))+cube
    def run(cc, flags, runner):
        subprocess.run([cc,*flags,'-O2','tests/replay.c','-o',root/'test','-lgcc'],check=True)
        return subprocess.run([*runner,root/'test'],input=data,stdout=subprocess.PIPE,check=True).stdout
    native=run('cc',[],[])
    arm=run('arm-none-eabi-gcc',['-mcpu=cortex-a9','-marm','-ffreestanding','-nostdlib','-DARM_REPLAY','-Wl,-e,_start'],['qemu-arm'])
    assert native==arm
    results=np.frombuffer(arm,dtype='<u4').reshape(79,102,180)
    rgb=cv2.cvtColor(np.frombuffer(frame,np.uint8).reshape(506,928,2),cv2.COLOR_YUV2RGB_UYVY)
    src=rgb[::5,:900:5]
    errors=[]
    for label,pixels in zip(looks.catalogue(),results,strict=True):
        expected=looks.render(src,label)
        actual=((pixels[...,None]>>np.array([16,8,0],np.uint32))&255)
        errors.append(abs(actual.astype(int)-expected).mean())
    print("ARM/host match",len(arm),"bytes, 79 looks, 33-cube and LCD restore passed")
    print("Mean absolute RGB difference per channel vs floating reference across all looks",round(float(np.mean(errors)),3),"worst preset",round(max(errors),3))
    assert max(errors)<6
