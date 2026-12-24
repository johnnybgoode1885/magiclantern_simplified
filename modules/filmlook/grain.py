"""Adds film grain to photos on a computer. Needs numpy and Pillow.

  python3 grain.py "Kodak Ektar 100" IMG_0001.JPG            writes IMG_0001-grain.JPG
  python3 grain.py "Konica Centuria Super 200" --years 17 *.JPG
  python3 grain.py --grain 12 IMG_0001.JPG                   the number from the camera menu

The long side of the photo counts as 36 mm of film. Strengths come from grain.h. The
grain cloud size and how much of the grain the three colors share are measured on nine scans
of Centuria Super 200, so they include that lab's scanner. The original is never changed.
"""
import argparse, re, sys
from pathlib import Path
import numpy as np
from PIL import Image

HERE = Path(__file__).resolve().parent
CLOUD = 5.1      # um, radius (one sigma) of a grain cloud
SHARED = .8      # correlation between the colors
FRAME = 36000.   # um


def listed(name, years=0):
    """Same number as own_grain() in grain.h."""
    text = (HERE/'grain.h').read_text()
    ages = re.findall(r'\{"([^"]+)",\w+_FILM,(\d+)\}', (HERE/'expired.h').read_text())
    rate = next((int(r) for part, r in ages if part in name), 100)
    fog = min(1000, 61*years*rate//100)
    for part, grain in re.findall(r'\{"([^"]+)",(\d+),[01]\}', text):
        if part in name:
            return min(40, int(grain)*int((10000+fog*100//7)**.5)//100)
    return 0


def blur(x, sigma):
    """Gaussian through the FFT, wraps around at the edges."""
    f = np.fft.rfft2(x)
    fy, fx = np.fft.fftfreq(x.shape[0])[:, None], np.fft.rfftfreq(x.shape[1])[None]
    return np.fft.irfft2(f*np.exp(-2*(np.pi*sigma)**2*(fx*fx+fy*fy)), x.shape).astype(np.float32)


def noise(shape, pitch, rng):
    """Density noise that has rms 1 through a 48 um hole, whatever the pixel size."""
    white = rng.standard_normal(shape, np.float32)*(np.pi*24**2)**.5/pitch
    return blur(white, CLOUD/pitch)


def add(rgb, grain, seed=0):
    """rgb: 8 bit array. grain: steps of 0.4 rms on color negative film."""
    tone = np.array([int(v) for v in re.search(r'grain_tone\[17\]=\{([^}]*)\}', (HERE/'grain.h').read_text())[1].split(',')])/100
    pitch, rng = FRAME/max(rgb.shape[:2]), np.random.default_rng(seed)
    x = rgb.astype(np.float32)
    strength = np.interp(x@np.array([.299, .587, .114], np.float32), np.arange(17)*16, tone*grain/10).astype(np.float32)
    common = noise(rgb.shape[:2], pitch, rng)*SHARED**.5
    for c in range(3):
        x[..., c] += strength*(common+noise(rgb.shape[:2], pitch, rng)*(1-SHARED)**.5)
    return np.clip(np.rint(x), 0, 255).astype(np.uint8)


def main():
    p = argparse.ArgumentParser(description='Film grain for photos.')
    p.add_argument('names', nargs='+', metavar='STOCK or PHOTO')
    p.add_argument('--grain', type=int, help='0 to 40, instead of a stock')
    p.add_argument('--years', type=int, default=0, help='years past the date on the box')
    p.add_argument('--seed', type=int, default=0)
    a = p.parse_args()
    photos = a.names if a.grain is not None else a.names[1:]
    grain = a.grain if a.grain is not None else listed(a.names[0], a.years)
    if not grain or not 0 < grain <= 40 or not photos:
        sys.exit('No grain known for this stock, or no photo given.')
    for n, path in enumerate(map(Path, photos)):
        out = path.with_name(path.stem+'-grain'+path.suffix)
        if out.exists():
            print(out, 'exists, skipped')
            continue
        with Image.open(path) as im:
            keep = {k: im.info[k] for k in ('exif', 'icc_profile', 'dpi') if k in im.info}
            done = Image.fromarray(add(np.asarray(im.convert('RGB')), grain, a.seed+n))
        done.save(out, **keep, **({'quality': 97, 'subsampling': 0} if path.suffix.lower() in ('.jpg', '.jpeg') else {}))
        print(out, 'grain', grain)


if __name__ == '__main__':
    main()
