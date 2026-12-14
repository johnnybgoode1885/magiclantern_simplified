"""Run directly from the source tree with Python 3 and a host C compiler."""
import runpy
import struct
import subprocess
import tempfile
from pathlib import Path
from types import SimpleNamespace

here = Path(__file__).resolve().parent
bench = runpy.run_path(str(here.parents[2]/'tools/5d4_usb_ram_bench.py'))
with tempfile.TemporaryDirectory() as work:
    exe = Path(work)/'fixture'
    subprocess.run(['cc','-std=c99','-Wall','-Werror',str(here/'ram_fixture.c'),'-o',exe], check=True)
    stream = memoryview(subprocess.check_output([exe]))


class Mock:
    def write(self, cmd, timeout):
        assert struct.unpack('<IHHII',cmd) == (16,1,bench['OP'],1,page)
        return len(cmd)

    def read(self, size, timeout):
        data, self.data = self.data[:size], self.data[size:]
        return data


for m, count in enumerate(bench['PARTS']):
    page = bench['BASE'] | ((m+1)<<8) | m
    size = count * 65536
    payload, stream = stream[:size], stream[size:]
    raw = bytearray(struct.pack('<IHHI',size+12,2,bench['OP'],1)) + payload
    raw += struct.pack('<IHHIIIIII',32,3,0x2001,1,page,size,3000,50,1)
    def run():
        dev = Mock()
        dev.data = memoryview(raw)
        return bench['transfer'](SimpleNamespace(tid=0,inp=dev,out=dev),page,65536)
    assert run()['verified']
    for pos, error in [(size,ValueError),(-24,RuntimeError)]:
        raw[pos] ^= 1
        try:
            run()
        except error:
            pass
        else:
            raise AssertionError('corruption missed')
        raw[pos] ^= 1
assert not stream
print('All four sizes verified, corruption and transaction errors rejected')
