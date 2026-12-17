"""Run with the path to the the fixture directory directory. No USB access."""
import importlib
import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

root = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(root/'tools'))
rx = importlib.import_module("5d4_raw4")
logs = Path(sys.argv[1])/'usb-logs'
frame = (logs/'PEPPER-REDIRECT-HOOKS.RAW').read_bytes()
assert len(frame) == rx.SIZE
assert set((root/'modules/usbraw4/build/usbraw4.dep').read_text().split()) <= set(
    (root/'platform/5D4.133/build/5D4_133.sym').read_text().split())


class Fake:
    broken = False

    def __init__(self, mode):
        self.mode, self.i, self.stopped = mode, 0, False

    def call(self, op, page):
        assert op == rx.OP
        idle = self.mode.startswith('idle')
        if idle:
            assert page>=rx.HELLO+32
            page-=32
        data = b''
        if page == rx.HELLO:
            self.last_params = (rx.HELLO+32*idle, rx.SIZE, 1, 0, 0)
        elif page == rx.START:
            self.last_params = (2 if idle else 6,)
        elif page == rx.NEXT:
            if self.mode == 'early':
                return 0x2002, data
            i = self.i
            self.i += 1
            tick = (0xfffff000 + i*40000 + (40000 if self.mode == 'gap' and i else 0)) & 0xffffffff
            self.last_params = (i, tick, i % 2, 1000, 33000)
            data = frame if not i or self.mode == 'repeat' else bytes([frame[0] ^ i])+frame[1:]
            if idle:
                h=rx.idle_witness(data) ^ (self.mode=='idle_bad')
                self.last_params=(i,tick,i%2,h,33000)
            if self.mode == 'short':
                data = data[:-1]
        else:
            if self.mode == 'early' and page == rx.STOP:
                return 0x2002, data
            assert page == (rx.STATS if self.mode == 'early' else rx.STOP)
            self.stopped = True
            self.last_params = (self.i, self.i, 0, 0, 0)
        return rx.OK, data


with TemporaryDirectory() as tmp:
    for mode in ('normal', 'gap', 'repeat', 'short', 'early', 'idle', 'idle_bad'):
        cam = Fake(mode)
        out = Path(tmp)/mode
        try:
            report = rx.receive(cam, out, 3, idle=mode.startswith('idle'))
        except RuntimeError as exc:
            if mode == 'early':
                assert '52340012' in str(exc) and 'final counters' in exc.__notes__[0]
            assert mode in ('short', 'early','idle_bad') and not (out/'summary.json').exists()
        else:
            assert bool(report['issues']) == (mode not in ('normal','idle'))
            assert (out/'frames.raw').stat().st_size == 3*rx.SIZE
            assert (out/'frames.raw').open('rb').read(rx.SIZE) == frame
        assert cam.stopped
print('Receiver, real frame roundtrip, clock wrap, gap, duplicate, short transfer and imports passed')


def simulate(times, size, slots):
    # Each frame is held for 79 ms before available for transfer.
    # Service time scales with bytes. Alternate halves even on missed frames.
    pools = [[0]*slots for _ in range(2)]
    usb = 0
    missed = 0
    for i, us in enumerate(times):
        t = i*40000
        half = pools[i % 2]
        if min(half) > t:
            missed += 1
            continue
        usb = max(usb, t+79000) + us*size/(16 << 20)
        half[half.index(min(half))] = usb
    return missed, round((usb - len(times)*40000)/1000)


for name in ('default4', 'default4-repeat'):
    rows = [json.loads(s) for s in (logs/'usb-reuse-first-run'/f'{name}.jsonl').read_text().splitlines()]
    assert rows[0]['initial_lv'] == 0
    batches = [r for r in rows if r.get('reused')]
    assert len(batches) == 16
    for r in batches:
        assert r['verified'] and r['count'] == 16 and r['send_bytes'] == 4 << 20
    summary, = [r for r in rows if 'steady_us' in r]
    assert summary['verified_bytes'] == 256*16*2**20
    rate = summary['verified_bytes']/summary['steady_us']
    overhead = (summary['steady_us'] - sum(r['elapsed_us'] for r in batches))/256
    assert overhead >= 0
    print(name, round(rate, 3), 'MB/s, minimum reduction %', round(100*(1-rate/486.576), 2))
    for w,h,b in [(4104,2166,12),(4960,2616,12),(4960,2616,10),(4960,2616,8),(4960,1800,12)]:
        size = w*h*b//8
        metrics = []
        for pos in range(16):
            times = []
            for r in batches:
                worst = r['worst_cycle_us']
                group = [(r['elapsed_us']-worst)/15]*15
                group.insert(pos, worst)
                times.extend(t + overhead for t in group)
            metrics.append([simulate(times,size,n)[0] for n in (2,3)] +
                           [simulate(times,size,256)[1]])
        print(w,h,b, size/40000, 'MB/s, modeled misses 4/6 slots, unlimited tail ms',
              [(min(vals), max(vals)) for vals in zip(*metrics)])
