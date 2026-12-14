import struct
def commands():
    yield bytes.fromhex('120000002400'),36
    yield bytes.fromhex('25000000000000000000'),8
    yield bytes.fromhex('1a0000000400'),4
    for lba in range(0,2880,64):
        yield struct.pack('>BBIBHB',40,0,lba,0,64,0),32768

def one(incoming,outgoing,tag,cdb,size):
    cmd=struct.pack('<4sIIBBB',b'USBC',tag,size,128,0,len(cdb))+cdb.ljust(16,b'\0')
    if outgoing.write(cmd,timeout=2500)!=31: raise RuntimeError('short CBW')
    data=bytes(incoming.read(max(size,1024),timeout=3000))
    if len(data)!=size: raise RuntimeError('short read '+data[:32].hex())
    csw=bytes(incoming.read(1024,timeout=3000))
    if csw!=struct.pack('<4sIIB',b'USBS',tag,0,0): raise RuntimeError('invalid CSW '+csw.hex())
    return cmd+csw,data
