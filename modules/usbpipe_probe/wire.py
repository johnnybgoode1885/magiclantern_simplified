"""Consume a finite native command sequence, then expect Canon's PTP response."""
from window import commands, one
import struct
import time

def run_window(r,b,out):
    normal=b.exchange
    def direct(incoming,outgoing,op,tid,*params,**kw):
        def profile():
            return bytes(incoming.device.ctrl_transfer(128,6,512,0,57,timeout=350))
        orig=bytes.fromhex('09023900010100c001090400000306010100070581020004000630070000000705020200040006300f0000000705830308000a063000000800')
        (out/'original.bin').write_bytes(orig)
        if outgoing.write(struct.pack('<IHHII',16,1,op,tid,*params),timeout=1500)!=16:
            raise RuntimeError('short command')
        def take():
            return bytes(incoming.read(4096,timeout=5000))
        first=take()
        if first==b'MLREADY1':
            print('ready received',flush=True)
            time.sleep(0.06)
            cfg=profile()
            (out/'profile.bin').write_bytes(cfg)
            if cfg!=bytes.fromhex('09022c00010100c001090400000208065000')+orig[18:44]:
                raise RuntimeError('unexpected disk configuration')
            lun=bytes(incoming.device.ctrl_transfer(161,254,0,0,1,timeout=750))
            if lun!=bytes(1): raise RuntimeError('LUN')
            print('GET_MAX_LUN',lun.hex(),flush=True)
            reset=incoming.device.ctrl_transfer(33,255,0,0,b'',timeout=750)
            if reset!=0: raise RuntimeError('RESET')
            print('BOT reset acknowledged',flush=True)
            start=time.monotonic()
            with (out/'commands.bin').open('xb') as log, (out/'scsi.bin').open('xb') as info, (out/'disk.img').open('xb') as disk:
                for tag,(cdb,size) in enumerate(commands(),1):
                    cmd,data=one(incoming,outgoing,tag,cdb,size)
                    log.write(cmd)
                    (info if tag<=3 else disk).write(data)
            end=time.monotonic()
            first=take()
            print('commands ms',round(1000*(end-start)),'idle recovery ms',round(1000*(time.monotonic()-end)))
        if len(first)!=32 or struct.unpack_from('<IHHII',first)!=(32,3,0x2001,tid,b.RAW_PROGRESS):
            raise RuntimeError('invalid reply '+first[:32].hex())
        restored=profile()
        (out/'restored.bin').write_bytes(restored)
        if restored!=orig: raise RuntimeError('descriptor restoration failed')
        return 0x2001,first[12:]
    try:
        b.exchange=direct
        rc,v=r(b.RAWUSB_OPCODE,b.RAW_PROGRESS)
    finally:
        b.exchange=normal
    (out/'result.bin').write_bytes(v)
    print('window result',v.hex(),flush=True)
    if rc!=0x2001 or len(v)!=20 or struct.unpack_from('<II',v)!=(b.RAW_PROGRESS,0x494e0003):
        raise RuntimeError('window refused or aborted')
