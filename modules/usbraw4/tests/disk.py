"""Exercise the real host writer with synthetic timing and no USB device."""
import importlib
import json
from pathlib import Path
import sys
import tempfile
import time
import statistics

sys.path.insert(0, str(Path(__file__).resolve().parents[3]/'tools'))
rx = importlib.import_module('5d4_raw4')
frame = (Path(sys.argv[1])/'usb-logs/PEPPER-REDIRECT-HOOKS.RAW').read_bytes()
assert len(frame) == rx.SIZE
count = 256


class Source:
    broken = False

    def call(self, op, page):
        assert op == rx.OP
        data = b''
        if page == rx.HELLO:
            self.last_params = (rx.HELLO, rx.SIZE, 1, 0, 0)
        elif page == rx.START:
            self.last_params = (6,)
            self.origin = time.monotonic_ns()
            self.i = 0
        elif page == rx.NEXT:
            # Force unique bytes, as real sensor noise would. Account for
            # memory allocation inside the simulated delivery interval.
            data = bytearray(frame)
            data[0] = self.i
            deadline = self.origin + (self.i+1)*40000000
            time.sleep(max(0, (deadline-time.monotonic_ns())/1e9))
            self.last_params = (self.i, self.i*40000, self.i%6, 0, 0)
            self.i += 1
        else:
            assert page == rx.STOP
            self.last_params = (count, count, 0, 0, 0)
        return rx.OK, data


with tempfile.TemporaryDirectory(dir=sys.argv[2]) as tmp:
    directory = Path(tmp)/'take'
    result = rx.receive(Source(), directory, count)
    assert not result['issues']
    assert (directory/'frames.raw').stat().st_size == count*rx.SIZE
    records = [json.loads(r) for r in (directory/'frames.jsonl').read_text().splitlines()]
    assert len(records) == count
    late = [r['host_us'] - (r['index']+1)*40000 for r in records]
    print(json.dumps(result))
    print('Synthetic arrival lateness us, median / max', statistics.median(late), max(late))
    print('Arrivals at least one frame late', sum(v>=40000 for v in late))
