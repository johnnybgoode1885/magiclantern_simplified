"""Moving film and tape looks for video on a computer. Needs numpy and ffmpeg.

  python3 motion.py 16mm IMG_0001.MOV                          writes IMG_0001-16mm.mp4
  python3 motion.py 8mm --color "Kodachrome 64" IMG_0001.MOV   with a film color
  python3 motion.py vhs --wear 8 IMG_0001.MOV                  a worn tape
  python3 motion.py --list                                     film colors

Grain size follows the real width of each film frame, with the cloud size and tone curve of
grain.py. Dust, scratches, weave, flicker and all tape faults are creative values, not
measurements. The same seed gives the same result. The original is never changed.
"""
import argparse, json, re, subprocess, sys, tempfile
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path
import numpy as np

HERE = Path(__file__).resolve().parent
CLOUD, SHARED = 5.1, .8          # um and correlation, from grain.py
LUMA = np.array([.2126, .7152, .0722], np.float32)
# width: um of film across the picture (4:3 frame, full frame). soft: um, one sigma.
# weave and jump: % of the width, slow and frame to frame. dust: specks per frame.
GAUGE = {
    '8mm':  dict(width=(5790, 5790), fps=18, wide=0, grain=10, soft=8., weave=.30, jump=.10, flicker=.030, dust=5., hair=.004, scratch=1.4, white=.15, vignette=.35),
    '16mm': dict(width=(10260, 12350), fps=24, wide=1, grain=10, soft=7., weave=.12, jump=.04, flicker=.012, dust=1.6, hair=.002, scratch=.5, white=.5, vignette=.15),
    '35mm': dict(width=(21950, 24900), fps=24, wide=1, grain=9, soft=6., weave=.04, jump=.015, flicker=.005, dust=.35, hair=.0005, scratch=.12, white=.7, vignette=.05),
}


def gauss(x, sy, sx):
    """Gaussian blur through the FFT with mirrored edges, on the last two axes."""
    for axis, s in ((-2, sy), (-1, sx)):
        if s < .05:
            continue
        n = x.shape[axis]
        pad = min(n-1, int(4*s)+1)
        width = [(0, 0)]*x.ndim
        width[axis] = (pad, pad)
        y = np.pad(x, width, 'reflect')
        shape = [1]*x.ndim
        f = np.fft.rfftfreq(y.shape[axis])
        shape[axis] = len(f)
        y = np.fft.irfft(np.fft.rfft(y, axis=axis)*np.exp(-2*(np.pi*s*f)**2).reshape(shape), y.shape[axis], axis=axis)
        x = np.take(y, np.arange(pad, pad+n), axis=axis).astype(np.float32)
    return x


def shifted(x, dy, dx):
    """Moves a picture by parts of a pixel, repeating the edge."""
    for axis, d in ((0, dy), (1, dx)):
        i = np.arange(x.shape[axis])-d
        a = np.floor(i).astype(int)
        t = (i-a).astype(np.float32).reshape([-1 if k == axis else 1 for k in range(x.ndim)])
        n = x.shape[axis]-1
        x = np.take(x, a.clip(0, n), axis=axis)*(1-t)+np.take(x, (a+1).clip(0, n), axis=axis)*t
    return x


def smooth_walk(n, rng, tau):
    """Slow random movement with rms 1, tau in frames."""
    e, y = np.exp(-1/tau), np.empty(n, np.float32)
    v = rng.standard_normal()
    for i in range(n):
        v = v*e+rng.standard_normal()*(1-e*e)**.5
        y[i] = v
    return y


# ---- film ----------------------------------------------------------------------------------

def film_plan(g, n, h, w, seed, wear):
    """Everything that lasts longer than one film frame."""
    rng = np.random.default_rng([seed, 1])
    weave = np.stack([smooth_walk(n, rng, 14)*.7, smooth_walk(n, rng, 9)], 1)*g['weave']/100*w
    weave += rng.standard_normal((n, 2))*g['jump']/100*w
    light = 1+g['flicker']*(.75*rng.standard_normal(n)+.65*smooth_walk(n, rng, 6))
    marks = []
    for start in range(n):
        for _ in range(rng.poisson(g['scratch']*wear/40)):
            marks.append(dict(start=start, end=start+int(rng.exponential(35))+3, x=rng.uniform(0, w),
                              drift=rng.normal(0, .05), width=rng.uniform(4, 14), seed=int(rng.integers(1 << 30)),
                              level=rng.uniform(.25, .7)*(1 if rng.random() < g['white'] else -1)))
        if rng.random() < g['hair']*wear:            # a hair stuck in the gate, at the edge
            marks.append(dict(start=start, end=start+int(rng.exponential(30))+8, gate=int(rng.integers(1 << 30))))
    return weave, light, marks


def stamp(mask, ys, xs, radius, value):
    """Soft line or speck along points."""
    h, w = mask.shape
    r = int(radius+2)
    for y, x in zip(ys, xs):
        y0, y1, x0, x1 = int(y)-r, int(y)+r+1, int(x)-r, int(x)+r+1
        if y1 <= 0 or x1 <= 0 or y0 >= h or x0 >= w:
            continue
        y0, x0, y1, x1 = max(y0, 0), max(x0, 0), min(y1, h), min(x1, w)
        d = np.hypot(np.arange(y0, y1)[:, None]-y, np.arange(x0, x1)[None]-x)
        np.maximum(mask[y0:y1, x0:x1], (radius+.5-d).clip(0, 1)*value, out=mask[y0:y1, x0:x1])


def hair(mask, rng, y, x, length, radius, value):
    steps = max(2, int(length/max(1, radius)))
    # one bend over the whole length, plus a little wobble. No tight curls
    angle = rng.uniform(0, 2*np.pi)+np.linspace(0, rng.normal(0, 1.1), steps)+np.cumsum(rng.normal(0, .5/steps**.5, steps))
    stamp(mask, y+np.cumsum(np.sin(angle))*length/steps, x+np.cumsum(np.cos(angle))*length/steps, radius, value)


def film(rgb, k, g, plan, pitch, seed, wear):
    """One film frame. rgb: float 0 to 255. pitch: um of film per pixel."""
    weave, light, marks = plan
    rng = np.random.default_rng([seed, 2, k])
    h, w = rgb.shape[:2]
    x = gauss(rgb.transpose(2, 0, 1), g['soft']/pitch, g['soft']/pitch)
    # grain: density noise with rms 1 through a 48 um hole, averaged over one pixel
    text = (HERE/'grain.h').read_text()
    tone = np.array([int(v) for v in re.search(r'grain_tone\[17\]=\{([^}]*)\}', text)[1].split(',')])/100
    size = (CLOUD**2+pitch**2/12)**.5/pitch
    noise = gauss(rng.standard_normal((4, h, w), np.float32)*((np.pi*24**2)**.5/pitch), size, size)
    y = np.tensordot(LUMA, x, 1)
    strength = np.interp(y, np.arange(17)*16, tone*g['grain']/10).astype(np.float32)
    x = x+strength*(noise[0]*SHARED**.5+noise[1:]*(1-SHARED)**.5)
    # dirt: dark on a print or slide, white where it sat on the negative
    dark, white = np.zeros((h, w), np.float32), np.zeros((h, w), np.float32)
    for _ in range(rng.poisson(g['dust']*wear/3)):
        mask, at = (white if rng.random() < g['white'] else dark), (rng.uniform(0, h), rng.uniform(0, w))
        r = min(60, rng.lognormal(2.3, .55))/pitch/1.4
        if rng.random() < .12:
            hair(mask, rng, *at, rng.uniform(150, 700)/pitch, max(.5, 5/pitch), rng.uniform(.5, .9))
        else:
            m = rng.integers(2, 6)
            stamp(mask, at[0]+rng.normal(0, r*.6, m), at[1]+rng.normal(0, r*.6, m), max(.4, r*.7), rng.uniform(.45, .95))
    for m in marks:
        if not m['start'] <= k < m['end'] or 'gate' in m:
            continue
        s = np.random.default_rng([m['seed'], k])
        rows = np.arange(h)
        path = m['x']+m['drift']*(k-m['start'])*w/500+np.interp(rows, np.linspace(0, h, 5), s.normal(0, 12/pitch, 5))
        level = abs(m['level'])*np.interp(rows, np.linspace(0, h, 9), s.uniform(.1, 1, 9))
        d = np.abs(np.arange(w)[None]-path[:, None])
        line = (m['width']/pitch/2+.5-d).clip(0, 1)*level[:, None]*min(1, m['width']/pitch)
        np.maximum(white if m['level'] > 0 else dark, line, out=white if m['level'] > 0 else dark)
    x = x*(1-dark)
    x = x+(np.array([245, 250, 240], np.float32)[:, None, None]-x)*white
    # the film moves in the gate, the gate and the lamp do not
    x = shifted(x.transpose(1, 2, 0), *weave[k])
    yy, xx = np.linspace(-1, 1, h)[:, None], np.linspace(-1, 1, w)[None]
    x = x*(light[k]*(1-g['vignette']*((yy**2+xx**2)/2)**1.5))[..., None]
    gate = np.zeros((h, w), np.float32)
    for m in marks:
        if 'gate' in m and m['start'] <= k < m['end']:
            s = np.random.default_rng(m['gate'])
            side = s.random() < .5
            hair(gate, s, h*(.02 if side else .98), s.uniform(.1, .9)*w, s.uniform(400, 1100)/pitch, 7/pitch, .9)
    x = x*(1-gate[..., None])
    return x


def gate_corners(h, w):
    """Dark frame edge with round corners."""
    r, b = .06*h, .008*h
    y = np.maximum(np.abs(np.arange(h)-(h-1)/2)-(h/2-b-r), 0)[:, None]
    x = np.maximum(np.abs(np.arange(w)-(w-1)/2)-(w/2-b-r), 0)[None]
    return ((r-np.hypot(y, x))/(.003*h)+.5).clip(0, 1)[..., None].astype(np.float32)


# ---- tape ----------------------------------------------------------------------------------

def tape_plan(n, h, seed, wear):
    rng = np.random.default_rng([seed, 3])
    bands, k = [], int(rng.exponential(60))
    while wear >= 3 and k < n:                       # tracking slips now and then
        length = int(rng.uniform(12, 40))
        bands.append((k, k+length, rng.uniform(.1, 1)*h, rng.uniform(-9, 9), rng.uniform(.03, .10)*h))
        k += length+int(rng.exponential(700/wear))
    return bands, smooth_walk(n, rng, 20), smooth_walk(n, rng, 8)


def rows_moved(x, d):
    """Moves each line sideways by its own amount. x: channels, lines, columns."""
    w = x.shape[-1]
    i = np.arange(w)[None]-d[:, None]
    a = np.floor(i).astype(int)
    t = (i-a).astype(np.float32)
    row = np.arange(x.shape[1])[:, None]
    return x[:, row, a.clip(0, w-1)]*(1-t)+x[:, row, (a+1).clip(0, w-1)]*t


def vhs(rgb, k, plan, seed, wear):
    """One picture of 720 x 576 at 13.5 MHz, float 0 to 255."""
    bands, sway, hum = plan
    rng = np.random.default_rng([seed, 4, k])
    h, w = rgb.shape[:2]
    a = wear/5
    r, g, b = rgb.transpose(2, 0, 1)
    y = .299*r+.587*g+.114*b
    uv = np.stack([.492*(b-y), .877*(r-y)])
    # luma about 3 MHz with the edge boost of a player, color about 0.5 MHz
    y = gauss(y, 0, .6+.12*a)
    y = y+(.55+.15*a)*(y-gauss(y, 0, 2.2))
    uv = gauss(uv, 1.1, 3.6+.8*a)
    uv = shifted(uv.transpose(1, 2, 0), 1+.5*a, 2+1.2*a).transpose(2, 0, 1)
    y = 14+y*.90
    y = np.where(y > 215, 215+(y-215)*.5, y)
    uv = uv*1.08
    # noise: fine and streaky in luma, long soft blotches in color
    y = y+gauss(rng.standard_normal((h, w), np.float32), 0, .7)*(4+4.5*a)
    y = y+rng.standard_normal((h, 1))*(.5+.8*a)
    uv = uv+gauss(rng.standard_normal((2, h, w), np.float32), .8, 9)*(16+22*a)
    turn = np.deg2rad(rng.normal(0, 1+2*a, (h, 1))+3*a*hum[k])
    uv = np.stack([uv[0]*np.cos(turn)-uv[1]*np.sin(turn), uv[0]*np.sin(turn)+uv[1]*np.cos(turn)])
    x = np.concatenate([y[None], uv]).astype(np.float32)
    # line timing: small jitter, slow bend, a hook at the top and the head switch at the bottom
    row = np.arange(h)
    move = gauss(rng.standard_normal((1, h), np.float32), 0, 1.5)[0]*.55*a
    move += .5*a*np.sin(row/h*7+sway[k]*3)*np.abs(sway[k])
    move += (2+5*a)*max(0, .4+sway[k])*np.exp(-row/9)
    switch = h-int(7+2*a+rng.integers(0, 2))
    move[switch:] += (14+16*a)*(1+.25*rng.standard_normal())*np.linspace(.35, 1, h-switch)+rng.normal(0, 2, h-switch)
    snow = np.zeros(h, np.float32)
    snow[switch:] = .25+.1*a
    for start, end, at, speed, size in bands:
        if start <= k < end:
            fade = np.sin(np.pi*(k-start+.5)/(end-start))
            near = np.exp(-.5*((row-(at+speed*(k-start))%h)/size)**2)*fade
            move += near*(rng.normal(0, 3+3*a, h)+10*a*np.sin(row/5+k))
            snow = np.maximum(snow, near*.85)
    x = rows_moved(x, move)
    # snow in short bright streaks, and the color drops out with it
    spots = (rng.random((h, w)) < .035*snow[:, None]).astype(np.float32)
    tail = np.exp(-np.arange(40)/9)
    trail = np.fft.irfft(np.fft.rfft(spots, 2*w)*np.fft.rfft(tail, 2*w), 2*w)[:, :w].clip(0, 1)
    x[0] += trail*(200-x[0])*.9
    x[0] += rng.standard_normal((h, w))*snow[:, None]*22
    x[1:] *= 1-.8*snow[:, None]
    # dropouts: missing oxide, one or two lines, mostly white
    for _ in range(rng.poisson(.35*wear*a)):
        ly, lx, n = rng.integers(0, h-2), rng.integers(0, w), int(rng.lognormal(3.3, .7))
        part = slice(lx, min(w, lx+n))
        fall = np.exp(-np.arange(part.stop-lx)/max(4, n*.6))
        lines = slice(ly, ly+1+(rng.random() < .3))
        level = 235 if rng.random() < .8 else 20
        x[0, lines, part] += (level-x[0, lines, part])*fall*rng.uniform(.5, 1)
    y, u, v = x
    return np.stack([y+1.140*v, y-.395*u-.581*v, y+2.032*u], -1)


# ---- files ---------------------------------------------------------------------------------

def colors():
    """9-point tables of the module, red fastest."""
    from pack import catalog
    found = {name: np.frombuffer(grid, np.uint8).astype(int).reshape(729, 3)
             for name, _, grid in catalog()}
    for name in ('luts.h',):
        for m in re.finditer(r'\{"([^"]+)",[^{"]*\{((?:\s*\{\d+,\d+,\d+\},?)+)\s*\}', (HERE/name).read_text()):
            v = np.array(re.findall(r'\d+', m[2]), int)
            if len(v) == 2187:
                found[m[1]] = v.reshape(729, 3)
    return found


def probe(path):
    s = json.loads(subprocess.run(['ffprobe', '-v', 'error', '-show_streams', '-of', 'json', path], check=True, capture_output=True).stdout)['streams']
    v = next(x for x in s if x['codec_type'] == 'video')
    a, b = v['r_frame_rate'].split('/')
    return v['width'], v['height'], float(a)/float(b), v['r_frame_rate'], any(x['codec_type'] == 'audio' for x in s)


def work(job):
    raw, k, look, h, w, plan, pitch, seed, wear = job
    x = np.frombuffer(raw, np.uint8).reshape(h, w, 3).astype(np.float32)
    if look == 'vhs':
        x = vhs(x, k, plan, seed, wear)
    else:
        x = film(x, k, look, plan, pitch, seed, wear)
        if not look['wide_now']:
            x = x*gate_corners(h, w)
    return np.clip(np.rint(x), 0, 255).astype(np.uint8).tobytes()


def render(path, out, a, cube):
    sw, sh, fps, rate, sound = probe(path)
    look = 'vhs' if a.look == 'vhs' else dict(GAUGE[a.look])
    wide = a.frame == 'full' or (a.frame == 'auto' and look != 'vhs' and look['wide'])
    oh = min(1080, sh) & ~1
    ow = int(round(oh*(sw/sh if wide else 4/3)/2))*2
    w, h = (720, 576) if look == 'vhs' else (ow, oh)
    crop = '' if wide else "crop=min(iw\\,ih*4/3):ih,"
    vf = f'{crop}scale={w}:{h}:flags=area,setsar=1,format=gbrp'
    if cube:
        vf += f',lut3d={cube}'
    cut = (['-ss', str(a.start)] if a.start else [])+(['-t', str(a.seconds)] if a.seconds else [])
    read = subprocess.Popen(['ffmpeg', '-v', 'error', '-nostdin', *cut, '-i', path, '-map', '0:v:0', '-vf', vf, '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-'], stdout=subprocess.PIPE)
    total = 200000 if not a.seconds else int(a.seconds*fps)+2
    n = min(total, int(float(subprocess.run(['ffprobe', '-v', 'error', '-show_entries', 'format=duration', '-of', 'csv=p=0', path], check=True, capture_output=True, text=True).stdout)*fps)+2)
    pitch = None
    if look == 'vhs':
        plan = tape_plan(n, h, a.seed, a.wear)
    else:
        look['wide_now'] = wide
        look['grain'] = look['grain'] if a.grain is None else a.grain
        for key in ('weave', 'jump', 'flicker'):
            look[key] *= a.wear/3 if a.wear < 3 else 1+(a.wear-3)/7
        pitch = look['width'][wide]/w
        plan = film_plan(look, n, h, w, a.seed, a.wear)
    step = 1 if look == 'vhs' or a.every_frame or look['fps'] >= fps*.95 else look['fps']/fps
    post = f'scale={ow}:{oh}:flags=bicubic,' if (w, h) != (ow, oh) else ''
    write = subprocess.Popen(['ffmpeg', '-v', 'error', '-nostdin', '-y', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-s', f'{w}x{h}', '-r', rate, '-i', '-',
        *(cut+['-i', path, '-map', '0:v', '-map', '1:a:0', '-c:a', 'aac', '-shortest'] if sound else []),
        '-vf', post+'scale=out_color_matrix=bt709:out_range=tv,format=yuv420p', '-color_primaries', 'bt709', '-color_trc', 'bt709', '-colorspace', 'bt709',
        '-c:v', 'libx264', '-crf', str(a.crf), '-preset', 'medium', '-movflags', '+faststart', str(out)], stdin=subprocess.PIPE)
    count, last, held = 0, None, b''
    try:
        with ProcessPoolExecutor(a.jobs) as pool:
            while True:
                wanted, jobs = [], []
                while len(wanted) < 2*a.jobs:
                    raw = read.stdout.read(w*h*3)
                    if len(raw) < w*h*3:
                        break
                    k = int(count*step+1e-6)
                    count += 1
                    wanted.append(k)
                    if k != last:                   # film runs slower than the video: hold the frame
                        jobs.append((raw, k, look, h, w, plan, pitch, a.seed, a.wear))
                        last = k
                if not wanted:
                    break
                done = {j[1]: r for j, r in zip(jobs, pool.map(work, jobs))}
                for k in wanted:
                    held = done.get(k, held)
                    write.stdin.write(held)
    finally:
        write.stdin.close()
        bad = write.wait() | read.wait()
    if bad or not count:
        out.unlink(missing_ok=True)
        sys.exit(f'{path}: '+('ffmpeg failed' if count else 'no picture there. The clip may be cut short, or --start is past its end'))
    print(out, f'{count} frames, {ow}x{oh}')


def main():
    p = argparse.ArgumentParser(description='Moving 8, 16 and 35 mm film and VHS looks.')
    p.add_argument('look', nargs='?', choices=[*GAUGE, 'vhs'])
    p.add_argument('clips', nargs='*')
    p.add_argument('--color', help='a film color of the module, part of the name is enough')
    p.add_argument('--grain', type=int, help='0 to 40 as in the camera menu, film only')
    p.add_argument('--wear', type=float, help='0 clean to 10 worn out. 3 for film and 5 for tape if not given')
    p.add_argument('--frame', choices=('auto', '4:3', 'full'), default='auto', help='auto: 4:3 for 8mm and VHS')
    p.add_argument('--every-frame', action='store_true', help='8mm: keep the video rate instead of 18 fps')
    p.add_argument('--start', type=float, default=0)
    p.add_argument('--seconds', type=float)
    p.add_argument('--seed', type=int, default=0)
    p.add_argument('--crf', type=int, default=16)
    p.add_argument('--jobs', type=int, default=12)
    p.add_argument('--out', type=Path, help='folder for the copies')
    p.add_argument('--list', action='store_true')
    a = p.parse_args()
    if a.list:
        print('\n'.join(colors()))
        return
    if not a.look or not a.clips:
        p.error('give a look and a clip')
    a.wear = (5 if a.look == 'vhs' else 3) if a.wear is None else a.wear
    if not 0 <= a.wear <= 10 or a.grain is not None and not 0 <= a.grain <= 40:
        p.error('wear goes from 0 to 10, grain from 0 to 40')
    with tempfile.TemporaryDirectory() as tmp:
        cube = ''
        if a.color:
            table = colors()
            hits = [n for n in table if a.color.lower() in n.lower()]
            if len(hits) != 1 and a.color not in table:
                p.error(f'{len(hits)} colors match: '+', '.join(hits or ['see --list']))
            cube = Path(tmp)/'color.cube'
            cube.write_text('LUT_3D_SIZE 9\n'+''.join('%.6f %.6f %.6f\n' % tuple(v/255) for v in table[a.color if a.color in table else hits[0]]))
        for clip in map(Path, a.clips):
            out = (a.out or clip.parent)/f'{clip.stem}-{a.look}.mp4'
            if out.exists():
                print(out, 'exists, skipped')
                continue
            render(str(clip), out, a, cube)


if __name__ == '__main__':
    main()
