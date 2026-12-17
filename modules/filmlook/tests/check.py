from pathlib import Path
import struct,subprocess,sys,tempfile
import numpy as np
import cv2
import os, re
sys.path.insert(0, os.environ['ML_LOOKS_DIR'])
import looks
with tempfile.TemporaryDirectory() as folder:
    root=Path(folder)
    if 'ML_5D4_RAM' in os.environ:
        with Path(os.environ['ML_5D4_RAM']).open('rb') as f:
            f.seek(0x3c8e4)
            desc=f.read(128)
            f.seek(0x18d0800)
            frame=f.read(1856*506)
    else:
        words=[0]*32
        words[:4]=[0x43414d49,0x07000001,0x26a6c,13]
        words[20:28]=[0x5652414d,0x418d0800,0,0x08040200,928,600,0,0x3c934]
        desc=struct.pack('<32I',*words)
        frame=np.random.default_rng(7).integers(64,193,(506,928,2),dtype=np.uint8).tobytes()
    looks.cube(root/'identity.cube', lambda x:x)
    cube=(root/'identity.cube').read_bytes()
    data=desc+frame+struct.pack('<I',len(cube))+cube
    def run(cc, flags, runner):
        subprocess.run([cc,*flags,'-O2','tests/replay.c','-o',root/'test','-lgcc'],check=True)
        return subprocess.run([*runner,root/'test'],input=data,stdout=subprocess.PIPE,check=True).stdout
    native=run('cc',[],[])
    arm=run('arm-none-eabi-gcc',['-mcpu=cortex-a9','-marm','-ffreestanding','-nostdlib','-DARM_REPLAY','-Wl,-e,_start'],['qemu-arm'])
    assert native==arm
    results=np.frombuffer(arm,dtype='<u4').reshape(-1,102,180)
    rgb=cv2.cvtColor(np.frombuffer(frame,np.uint8).reshape(506,928,2),cv2.COLOR_YUV2RGB_UYVY)
    src=rgb[::5,:900:5]
    errors=[]
    header=Path('minolta.h').read_text()
    mixes=re.findall(r'\{"[^"]+",\s*\{([^}]+)\}',header)
    assert len(mixes)==8
    references=[looks.render(src,label) for label in looks.catalogue()]
    for mix in mixes:
        m=np.fromstring(mix,sep=',').reshape(3,3)/1000
        references.append(np.clip(src@m.T,0,255))
    for expected,pixels in zip(references,results,strict=True):
        actual=((pixels[...,None]>>np.array([16,8,0],np.uint32))&255)
        errors.append(abs(actual.astype(int)-expected).mean())
    print("ARM/host match",len(arm),"bytes,",len(results),"looks, 33-cube and LCD restore passed")
    print("Mean absolute RGB difference per channel vs floating reference across all looks",round(float(np.mean(errors)),3),"worst preset",round(max(errors),3))
    assert max(errors)<6
