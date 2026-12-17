#!/usr/bin/env python3
"""Export R6 gyrolog-style JSONL from 5d4_lens_csv.py and an external IMU."""
import argparse
import csv
import json
import math
from pathlib import Path
from statistics import median

FIELDS = ('gyroscopeX', 'gyroscopeY', 'gyroscopeZ',
          'accelerometerX', 'accelerometerY', 'accelerometerZ')


def export(lens, imu, out, anchors, width, height, orientation, fps):
    if sorted(orientation.upper()) != list('XYZ') or min(width, height) < 1:
        raise ValueError('Check orientation or image dimensions')
    t0, v0, t1, v1 = anchors
    if t1 <= t0 or v1 <= v0:
        raise ValueError('Need two increasing IMU/video timestamp pairs')
    scale = (v1-v0)/(t1-t0)
    if not 0.98 <= scale <= 1.02:
        raise ValueError('Clock drift exceeds 2%, check units and anchors')
    frames = list(csv.DictReader(lens))
    times = [int(row['timestamp_us']) for row in frames]
    if not times or any(t <= s for s,t in zip(times,times[1:])):
        raise ValueError('Need increasing video timestamps')
    period = round(1e6/fps)
    origin = times[0]
    times.append(times[-1]+period)
    samples = csv.DictReader(imu)
    names = ['timestamp_us','gx','gy','gz','ax','ay','az']
    if samples.fieldnames != names:
        raise ValueError('Expected '+','.join(names))
    prev = None
    index = 0
    intervals = []
    for row in samples:
        tick = v0+round((int(row['timestamp_us'])-t0)*scale)
        values = [float(row[k]) for k in names[1:]]
        if not all(map(math.isfinite, values)) or (prev is not None and tick<=prev):
            raise ValueError('Invalid or non-increasing IMU data')
        if prev is not None and origin <= tick < times[-1]:
            intervals.append(tick-prev)
        prev = tick
        if tick < origin or tick >= times[-1]:
            continue
        while tick >= times[index+1]:
            index += 1
        sample = dict(zip(FIELDS, values))
        sample['sampleTimestampUs'] = tick-origin
        frames[index].setdefault('imu', []).append(sample)
    if not intervals or any('imu' not in row for row in frames):
        raise ValueError('Incomplete IMU coverage')
    dt = median(intervals)
    if max(intervals)>5*dt or frames[0]['imu'][0]['sampleTimestampUs']>5*dt or (
            times[-1]-origin-frames[-1]['imu'][-1]['sampleTimestampUs']>5*dt):
        raise ValueError('IMU gap exceeds five sample periods')
    header = dict(magicString='GyroflowProtobuf', protocolVersion=1, header=dict(
        camera=dict(cameraBrand='Canon', cameraModel='EOS 5D Mark IV', imuOrientation=orientation),
        clip=dict(frameWidth=width, frameHeight=height, recordFrameRate=fps, fileFrameRate=fps,
                  imuSampleRate=round(1e6/dt))))
    for i, row in enumerate(frames):
        frame = dict(startTimestampUs=times[i]-origin, endTimestampUs=times[i+1]-origin,
                     frameNumber=i+1, imu=row['imu'])
        if row['focal_mm']:
            frame['lens'] = [dict(focalLengthMm=int(row['focal_mm']))]
        print(json.dumps(dict(header if not i else {}, frame=frame), allow_nan=False), file=out)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('lens','imu','output'):
        p.add_argument(name,type=Path)
    p.add_argument('--anchors', nargs=4, type=int, required=True, metavar=('IMU1','VIDEO1','IMU2','VIDEO2'))
    p.add_argument('--size', nargs=2, type=int, required=True)
    p.add_argument('--orientation', required=True)
    p.add_argument('--fps', choices=[25,12.5], type=float, required=True)
    a = p.parse_args()
    try:
        import tempfile
        with a.lens.open() as lens, a.imu.open() as imu, tempfile.TemporaryFile('w+') as tmp:
            export(lens, imu, tmp, a.anchors, *a.size, a.orientation, a.fps)
            tmp.seek(0)
            with a.output.open('x') as out:
                for line in tmp:
                    out.write(line)
    except (OSError, ValueError, KeyError, TypeError) as e:
        p.error(str(e))
