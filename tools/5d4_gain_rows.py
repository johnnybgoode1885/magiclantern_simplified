#!/usr/bin/env python3
"""Compare matched flat-field RAW files for repeated row gain differences."""
import argparse
import json
from pathlib import Path
import numpy as np
import rawpy


def read(path):
    with rawpy.imread(str(path)) as r:
        if r.raw_pattern is None or r.raw_pattern.shape!=(2,2):
            raise ValueError('Expected a Bayer image')
        # Drop borders and keep Bayer phase. Compare identical pixel sites.
        image = r.raw_image_visible[32:-32,32:-32]
        data = np.stack([image[:,i:(image.shape[1]//8)*8:8] for i in (0,1)],axis=2).astype(float)
        levels = np.array(r.black_level_per_channel)[r.raw_pattern]
        if data.shape[0]<64 or data.shape[1]<32 or data.shape[0]%2:
            raise ValueError('Expected an even height and at least 128 by 320 pixels')
        data[data>=0.95*r.white_level]=np.nan
        data -= np.tile(levels, (len(data)//2,1))[:,None,:]
        data[data<128]=np.nan
        return data.reshape(len(data),-1), r.raw_image_visible.shape, r.raw_pattern.copy(), r.color_desc


def compare(control, candidate):
    a, shape, pattern, desc=read(control)
    b, shape2, pattern2, desc2=read(candidate)
    if shape!=shape2 or not np.array_equal(pattern,pattern2) or desc!=desc2:
        raise ValueError('Unmatched geometry or Bayer layout')
    ratio=np.log2(b/a)
    if (np.isfinite(ratio).mean(axis=1)<0.75).any():
        raise ValueError('Not enough unsaturated flat-field data in every row')
    rows=np.nanmedian(ratio,axis=1)
    result={'median_ev':float(np.median(rows))}
    for n in (2,4,8):
        levels=[round(float(np.median(rows[i::n])),5) for i in range(n)]
        result[f'period_{n}']={'row_ev':levels,'spread_ev':round(max(levels)-min(levels),5)}
    return result


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('control',type=Path)
    p.add_argument('candidate',type=Path)
    a=p.parse_args()
    try:
        print(json.dumps(compare(a.control,a.candidate),indent=2))
    except (OSError,ValueError,RuntimeError) as exc:
        p.error(str(exc))
