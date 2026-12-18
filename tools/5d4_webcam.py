#!/usr/bin/env python3
"""Send the 5D4 Imac1 movie preview to a Linux webcam, pipe or test file.

Select Webcam and idle movie Live View at FHD25 or 4K25. Only one program
can own the camera's PTP interface. Press Ctrl-C to finish the current read.
The preview is video only. See doc/5d4-research/usb-webcam.md.
"""
import argparse
from contextlib import closing, contextmanager, nullcontext
from dataclasses import dataclass
import json
import os
from pathlib import Path
import re
import select
import signal
import stat
import subprocess
import sys
import time
import zlib

OP, PAGE, OK = 0xA1E9, 0x57434201, 0x2001
WIDTH, PITCH = 900, 1856
HEIGHTS = (506, 475)
SIZES = tuple(PITCH * h for h in HEIGHTS)


@dataclass(frozen=True)
class Preview:
    data: memoryview
    height: int
    stamp: int


def read_preview(ptp):
    """A changed source during DMA returns an explicit retry with no pixels."""
    for _ in range(4):
        code, data = ptp.call(OP, PAGE)
        params = ptp.last_params
        if code != OK:
            raise RuntimeError(f"preview refused ({code:#06x}). Select Webcam and idle FHD25 "
                               "or 4K25 movie Live View with menus closed")
        if params == (PAGE, 0) and not data:
            time.sleep(0.003)
            continue
        if len(params) != 5:
            raise RuntimeError("missing preview metadata, check combined rawusb version")
        page, width, rows, pitch, stamp = params
        if ((page, width, pitch) != (PAGE, WIDTH, PITCH) or rows not in HEIGHTS
                or len(data) != pitch * rows):
            raise RuntimeError("invalid preview geometry or payload")
        return Preview(memoryview(data).toreadonly(), rows, stamp)
    raise RuntimeError("preview changed during four consecutive copies")


def pattern(i):
    """Moving UYVY bars with zero padding. Never opens a USB device."""
    colors = [(128, 235, 128), (16, 210, 146), (166, 170, 16), (54, 145, 34),
              (202, 106, 222), (90, 81, 240), (240, 41, 110), (128, 16, 128)]
    row = b"".join(bytes([u, y, v, y]) * 56 for u, y, v in colors)
    row += bytes([128, 16, 128, 16]) * 2
    shift = i * 32 % len(row)
    data = (row[shift:] + row[:shift] + bytes(PITCH - len(row))) * HEIGHTS[0]
    return Preview(memoryview(data), HEIGHTS[0], i * 40000 & 0xffffffff)


def ffmpeg_args(args, rows):
    width, height = args.size.split("x")
    filters = (f"crop={WIDTH}:{rows}:0:0,"
               f"scale={width}:{height}:force_original_aspect_ratio=decrease:force_divisible_by=2,"
               f"pad={width}:{height}:(ow-iw)/2:(oh-ih)/2:black,setsar=1")
    cmd = ["ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error", "-filter_threads", "1",
           "-f", "rawvideo", "-pixel_format", "uyvy422", "-video_size", f"{PITCH // 2}x{rows}",
           "-framerate", str(args.fps), "-probesize", "32", "-analyzeduration", "0",
           "-i", "pipe:0", "-vf", filters, "-an", "-threads", "1"]
    if args.file:
        return cmd + ["-n", "-c:v", "ffv1", "-pix_fmt", "yuv422p", "-f", "matroska",
                      str(args.file.absolute())]
    cmd += ["-c:v", "rawvideo", "-pix_fmt", "yuyv422"]
    if args.device:
        return cmd + ["-f", "v4l2", str(args.device)]
    return cmd + ["-f", "rawvideo", "pipe:1"]


def write_all(fd, data):
    """Bound sink stalls and avoid a growing frame queue."""
    deadline = time.monotonic() + 3
    while data:
        timeout = deadline - time.monotonic()
        if timeout <= 0 or not select.select([], [fd], [], timeout)[1]:
            raise RuntimeError("webcam output stalled for three seconds")
        try:
            sent = os.write(fd, data)
        except BlockingIOError:
            continue
        if sent <= 0:
            raise RuntimeError("short preview write")
        data = data[sent:]


@contextmanager
def sink(args, rows):
    if args.check:
        yield lambda data: None
        return
    out = None
    if args.uvc:
        # Bind only to this gadget's character device. Never create a regular
        # file when the gadget module is absent, and give FFmpeg no USB handle.
        expected = Path("/sys/class/misc/ml5d4uvc/dev").read_text().strip()
        out = os.open("/dev/ml5d4uvc", os.O_WRONLY | os.O_NOFOLLOW)
    try:
        if out is not None:
            info = os.fstat(out)
            actual = f"{os.major(info.st_rdev)}:{os.minor(info.st_rdev)}"
            if not stat.S_ISCHR(info.st_mode) or actual != expected:
                raise RuntimeError("unexpected device for the ML UVC gadget")
        proc = subprocess.Popen(ffmpeg_args(args, rows), stdin=subprocess.PIPE,
                                stdout=out, bufsize=0, start_new_session=True)
    finally:
        if out is not None:
            os.close(out)
    try:
        fd = proc.stdin.fileno()
        os.set_blocking(fd, False)
        yield lambda data: write_all(fd, data)
        proc.stdin.close()
        if proc.wait(timeout=5):
            raise RuntimeError(f"FFmpeg exited with status {proc.returncode}")
    finally:
        proc.stdin.close()
        if proc.poll() is None:
            try:
                proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


def run(args, ptp, stop):
    count = duplicates = consecutive = 0
    previous_crc = previous_stamp = None
    start = time.monotonic()
    deadline = start
    frame = pattern(0) if args.test_pattern else read_preview(ptp)
    rows = frame.height
    with sink(args, rows) as send:
        while not stop():
            if count:
                remaining = deadline - time.monotonic()
                if remaining > 0:
                    time.sleep(remaining)
                if stop():
                    break
                deadline = max(deadline, time.monotonic())
                frame = pattern(count) if args.test_pattern else read_preview(ptp)
            if frame.height != rows:
                raise RuntimeError("camera geometry changed, restart the webcam bridge")
            if previous_stamp is not None and not 0 < ((frame.stamp - previous_stamp) & 0xffffffff) < 10_000_000:
                raise RuntimeError("invalid camera clock progression")
            previous_stamp = frame.stamp
            crc = zlib.crc32(frame.data)
            if crc == previous_crc:
                duplicates += 1
                consecutive += 1
                if consecutive >= 2 * args.fps:
                    raise RuntimeError("no preview image change detected for two seconds")
            else:
                consecutive = 0
            previous_crc = crc
            send(frame.data)
            count += 1
            if args.frames and count >= args.frames:
                break
            deadline += 1 / args.fps
    return dict(source="pattern" if args.test_pattern else "Imac1", frames=count,
                duplicate_frames=duplicates, active_width=WIDTH, active_height=rows,
                pitch=PITCH, elapsed_s=round(time.monotonic() - start, 4))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    out = parser.add_mutually_exclusive_group(required=True)
    out.add_argument("--device", type=Path, help="existing v4l2loopback output, e.g. /dev/video42")
    out.add_argument("--uvc", action="store_true", help="Linux SBC ml5d4uvc gadget, 640x360 YUYV25")
    out.add_argument("--file", type=Path, help="new Matroska file, requires --frames")
    out.add_argument("--stdout-yuyv", action="store_true", help="write packed YUYV to stdout")
    out.add_argument("--check", action="store_true", help="validate input only, no FFmpeg required")
    parser.add_argument("--test-pattern", action="store_true", help="generate moving bars without USB")
    parser.add_argument("--frames", type=int, default=0, help="stop after N frames (default continuous)")
    parser.add_argument("--fps", type=int, default=25, help="target output rate, 1 to 25")
    parser.add_argument("--size", choices=["640x360", "900x506", "1280x720"])
    args = parser.parse_args()
    if not args.size:
        args.size = "640x360" if args.uvc else "1280x720"
    if args.uvc and (args.size != "640x360" or args.fps != 25):
        parser.error("the SBC UVC gadget requires 640x360 and 25 fps")
    if not 1 <= args.fps <= 25 or args.frames < 0:
        parser.error("fps must be 1 to 25 and frames cannot be negative")
    if args.file and (args.file.exists() or args.file.is_symlink() or not args.frames):
        parser.error("--file requires a new path and a positive --frames count")
    if args.device and (not re.fullmatch(r"/dev/video[0-9]+", str(args.device))
                        or not args.device.is_char_device()):
        parser.error("choose an existing /dev/videoN loopback output")
    if args.stdout_yuyv and sys.stdout.isatty():
        parser.error("pipe YUYV to a reader or file")

    stopped = False

    def stop(signum, frame):
        nonlocal stopped
        stopped = True

    signal.signal(signal.SIGINT, stop)
    signal.signal(signal.SIGTERM, stop)
    if args.test_pattern:
        session = nullcontext()
    else:
        from usb5d4_ptp import PTP
        session = closing(PTP({(OP, PAGE): SIZES}))
    with session as ptp:
        summary = run(args, ptp, lambda: stopped)
    print(json.dumps(summary), file=sys.stderr)


if __name__ == "__main__":
    try:
        main()
    except (ImportError, OSError, RuntimeError, subprocess.TimeoutExpired) as exc:
        sys.exit(f"webcam failed: {exc}")
