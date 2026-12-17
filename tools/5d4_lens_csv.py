#!/usr/bin/env python3
"""Align a 5D4 RAW4K.LOG lens timeline with MLV video frames."""
import argparse
import csv
from pathlib import Path
import struct
import sys


def frames(path):
    """Read headers only, following the recorder's .M00 split convention."""
    result = []
    for part in range(100):
        src = path if not part else path.with_suffix(f".M{part-1:02}")
        if part and not src.exists():
            break
        end = src.stat().st_size
        with src.open("rb") as stream:
            pos = 0
            if not end:
                raise ValueError(f"Empty file {src}")
            while pos < end:
                stream.seek(pos)
                header = stream.read(32)
                tag, size, tick = struct.unpack_from("<4sIQ", header)
                if size < 16 or pos + size > end:
                    raise ValueError(f"Bad block at {src} + {pos}")
                if not pos:
                    if tag != b"MLVI" or size < 28:
                        raise ValueError(f"Missing MLVI in {src}")
                    guid, number = struct.unpack_from("<QH", header, 16)
                    if not part:
                        first_guid = guid
                    if guid != first_guid or number != part:
                        raise ValueError(f"Wrong split file {src}")
                if tag == b"VIDF":
                    if size < 32:
                        raise ValueError("Short video header")
                    number, = struct.unpack_from("<I", header, 16)
                    result.append((tick, number))
                pos += size
    return result


def timeline(log, name):
    matches = []
    selected = False
    lines = iter(log.read_text(errors="replace").splitlines())
    for line in lines:
        fields = line.split()
        if not fields:
            continue
        if fields[0].upper().endswith(".MLV") or line.startswith("(no file)"):
            selected = Path(fields[0]).name.upper() == name.upper()
        if selected and fields[0] == "timeline_v1":
            meta = {k: int(v) for k, v in (f.split("=") for f in fields[1:])}
            if not 1 <= meta["events"] <= 128 or meta["lost"] or meta["invalid"]:
                raise ValueError("Incomplete lens history or invalid timing")
            points = []
            for _ in range(meta["events"]):
                tag, when, mm, cm = next(lines, "").split()
                if tag != "lens_us":
                    raise ValueError("Missing lens report")
                point = int(when), int(mm), int(cm)
                if points and point[0] < points[-1][0]:
                    raise ValueError("Lens timestamps out of order")
                points.append(point)
            matches.append((meta, points))
    if len(matches) != 1:
        raise ValueError(f"Expected one timeline for {name}, found {len(matches)}")
    return matches[0]


def export(path, log, output):
    meta, points = timeline(log, path.name)
    video = frames(path)
    if (not video or len(video) != meta["frames"] or video[0][0] != meta["first_us"]
            or video[-1][0] != meta["last_us"]
            or any(b[0] <= a[0] for a, b in zip(video, video[1:]))):
        raise ValueError("Frame count or timestamps disagree with the log")
    writer = csv.writer(output)
    writer.writerow(["frame", "timestamp_us", "spacing_us", "focal_mm", "focus_cm", "report_age_us"])
    previous = None
    index = -1
    for tick, number in video:
        while index + 1 < len(points) and points[index + 1][0] <= tick:
            index += 1
        lens = ["", "", ""]
        if index >= 0:
            when, mm, cm = points[index]
            lens = [mm or "", "inf" if cm == 65535 else cm or "", tick - when]
        writer.writerow([number, tick, "" if previous is None else tick - previous, *lens])
        previous = tick


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("clip", type=Path)
    parser.add_argument("log", type=Path)
    args = parser.parse_args()
    try:
        export(args.clip, args.log, sys.stdout)
    except (OSError, ValueError, KeyError, struct.error) as error:
        parser.error(str(error))
