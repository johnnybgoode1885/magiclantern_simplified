"""Record a PC microphone and fit its WAV to the USB receiver's frame times."""
import argparse
import ctypes as c
import inspect
import json
import math
import os
import re
import select
import struct
import subprocess
import sys
import tempfile
import threading
import time
import wave
from collections import deque
from pathlib import Path

import numpy as np

# microseconds from the camera's frame stamp to its arrival, measured with a clap, per size
DELAYS = {"2232x1261 usb": 166_000}     # measured against the camera's own sound, two takes within 1 ms
DEFAULT_DELAY = 80_000
RATE = 48000
BLOCK = RATE // 50
HEADER = struct.Struct("<qQ")


def pactl(*args):
    return subprocess.check_output(["pactl", *args], text=True, timeout=4, stderr=subprocess.DEVNULL).strip()


def sources():
    found = []
    try:
        for item in json.loads(pactl("-f", "json", "list", "sources")):
            name = item["name"]
            spec = item["sample_specification"]
            channels, rate = re.search(r"(\d+)ch\s+(\d+)Hz", spec).groups()
            monitor = item.get("monitor_of_sink") not in (None, "", "n/a", 4294967295, "4294967295")
            found.append(dict(name=name, description=item.get("description") or name,
                              channels=int(channels), rate=int(rate),
                              muted=bool(item.get("mute")), monitor=monitor or name.endswith(".monitor")))
    except (OSError, subprocess.SubprocessError, ValueError, KeyError, TypeError, AttributeError):
        raise RuntimeError("Could not list the microphones. Check pactl and the sound server.") from None
    return sorted(found, key=lambda s: s["monitor"])


def default_source():
    try:
        return pactl("get-default-source")
    except (OSError, subprocess.SubprocessError):
        return ""


class Spec(c.Structure):
    _fields_ = [("format", c.c_int), ("rate", c.c_uint32), ("channels", c.c_uint8)]


class Pulse:
    def __init__(self, name, channels, rate=RATE):
        lib = self.lib = c.CDLL("libpulse-simple.so.0")
        ptr, text, err = c.c_void_p, c.c_char_p, c.POINTER(c.c_int)
        lib.pa_simple_new.argtypes = [text, text, c.c_int, text, text, c.POINTER(Spec), ptr, ptr, err]
        lib.pa_simple_new.restype = ptr
        lib.pa_simple_read.argtypes = [ptr, ptr, c.c_size_t, err]
        lib.pa_simple_write.argtypes = [ptr, ptr, c.c_size_t, err]
        lib.pa_simple_flush.argtypes = [ptr, err]
        lib.pa_simple_get_latency.argtypes = [ptr, err]
        lib.pa_simple_get_latency.restype = c.c_uint64
        lib.pa_simple_free.argtypes = [ptr]
        lib.pa_simple_free.restype = None
        lib.pa_strerror.argtypes = [c.c_int]
        lib.pa_strerror.restype = text
        self.err = c.c_int()
        spec = Spec(3, rate, channels)   # PA_SAMPLE_S16LE
        playback = name is None
        # About 50 ms of playback, or one 20 ms read at a time.
        size = rate * channels * 2 // 20
        attr = ((c.c_uint32 * 5)(-1, size, -1, size // 5, -1) if playback else
                (c.c_uint32 * 5)(-1, -1, -1, -1, BLOCK * channels * 2))
        self.stream = lib.pa_simple_new(None, b"Magic Lantern", 1 if playback else 2,
                                        None if playback else name.encode() or None,
                                        b"Playback" if playback else b"Microphone", c.byref(spec),
                                        None, attr, c.byref(self.err))
        if not self.stream:
            self.failed()

    def failed(self):
        raise RuntimeError(self.lib.pa_strerror(self.err.value).decode())

    def read(self, size):
        buf = c.create_string_buffer(size)
        if self.lib.pa_simple_read(self.stream, buf, size, c.byref(self.err)) < 0:
            self.failed()
        return buf.raw

    def latency_us(self):
        delay = self.lib.pa_simple_get_latency(self.stream, c.byref(self.err))
        if delay == 2**64 - 1:
            self.failed()
        return delay

    def close(self):
        self.lib.pa_simple_free(self.stream)


def playback(rate, channels):
    output = Pulse(None, channels, rate)
    src = sys.stdin.buffer
    try:
        while command := src.read(1):
            if command == b"W":
                data = src.read(int.from_bytes(src.read(4), "little"))
                if output.lib.pa_simple_write(output.stream, data, len(data), c.byref(output.err)) < 0:
                    output.failed()
            elif command == b"F":
                if output.lib.pa_simple_flush(output.stream, c.byref(output.err)) < 0:
                    output.failed()
            delay = output.latency_us() if command == b"L" else 0
            sys.stdout.buffer.write(delay.to_bytes(8, "little"))
            sys.stdout.buffer.flush()
    finally:
        output.close()


class Speaker:
    """Use on an audio worker. Like capture, isolate uninterruptible Pulse calls."""
    def __init__(self, rate=RATE, channels=2):
        self.child = subprocess.Popen([sys.executable, "-B", __file__, "_play", str(rate), str(channels)],
                                      stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                      start_new_session=True)
        self.block = rate // 50 * channels * 2

    def request(self, packet):
        child = self.child
        child.stdin.write(packet)
        child.stdin.flush()
        if not select.select([child.stdout], [], [], .6)[0]:
            self.close()
            raise RuntimeError("The sound server stopped responding.")
        reply = child.stdout.read(8)
        if not reply:
            raise RuntimeError(child.stderr.read().decode(errors="replace").strip() or "Sound output stopped.")
        return int.from_bytes(reply, "little")

    def write(self, data):
        for i in range(0, len(data), self.block):
            part = data[i:i+self.block]
            self.request(b"W" + len(part).to_bytes(4, "little") + part)

    def latency_us(self):
        return self.request(b"L")

    def flush(self):
        self.request(b"F")

    def abort(self):
        # Safe from another thread, even in a blocked write or latency query.
        self.child.kill()

    def close(self):
        if self.child.stdin.closed:
            return
        self.child.kill()
        self.child.wait()
        self.child.stdin.close()
        self.child.stdout.close()
        self.child.stderr.close()


def capture(name, channels):
    stream = Pulse(name, channels)
    try:
        while True:
            data = stream.read(BLOCK * channels * 2)
            now = time.monotonic_ns()
            sys.stdout.buffer.write(HEADER.pack(now, stream.latency_us()) + data)
            sys.stdout.buffer.flush()
    finally:
        stream.close()


class Microphone:
    # A blocked pa_simple_read cannot be cancelled or safely freed from a second thread.
    def __init__(self, name, channels):
        self.child = subprocess.Popen([sys.executable, "-B", __file__, "_capture", name, str(channels)],
                                      stdout=subprocess.PIPE, stderr=subprocess.PIPE, start_new_session=True)

    def read(self, size):
        packet = self.child.stdout.read(size + HEADER.size)
        if len(packet) != size + HEADER.size:
            message = self.child.stderr.read().decode(errors="replace").strip()
            raise RuntimeError(message or "The microphone stopped sending sound.")
        self.arrival, self.delay = HEADER.unpack_from(packet)
        return packet[HEADER.size:]

    def latency_us(self):
        return self.delay

    def close(self):
        self.child.kill()
        self.child.wait()
        self.child.stdout.close()
        self.child.stderr.close()


def offset(anchor):
    return anchor[1] - anchor[0] * 10**9 // RATE


class Recorder:
    """Pass a source from sources(), or its name. A fake stream needs no server."""
    def __init__(self, source, path, clock=time.monotonic_ns, open_stream=None):
        self.source = source if isinstance(source, dict) else dict(name=source)
        self.path = Path(path) if path is not None else None
        self.clock = clock
        self.open_stream = open_stream
        self.channels = min(2, self.source.get("channels", 2))
        self.samples = self.clipped = 0
        self.error = ""
        self.silent = True
        self.anchors = []
        self.jumps = []
        self.last = None
        self.tap = None
        self.recent = deque(maxlen=15)
        self.lock = threading.Lock()
        self.ready = threading.Event()
        self.done = threading.Event()
        self.thread = self.stream = self.file = self.wav = self.report = None

    def start(self):
        if self.thread:
            raise RuntimeError("This recorder has already been used.")
        if self.path:
            self.file = self.path.open("xb")
        self.thread = threading.Thread(target=self.record, daemon=True)
        try:
            self.thread.start()
            if not self.ready.wait(5) or not self.samples:
                raise RuntimeError(self.error or "No sound arrived within five seconds.")
        except BaseException:
            self.done.set()
            self.close_stream()
            self.finish()
            if self.path:
                self.path.unlink(missing_ok=True)
            raise

    def open(self):
        name = self.source["name"]
        if self.open_stream is None:
            if "channels" not in self.source:
                item = next((s for s in sources() if s["name"] == name), None)
                if not item:
                    raise RuntimeError("The selected microphone was not found.")
                self.channels = min(2, item["channels"])
            return Microphone(name, self.channels)
        if not callable(self.open_stream):
            return self.open_stream
        if not inspect.signature(self.open_stream).parameters:
            return self.open_stream()
        return self.open_stream(name, self.channels)

    def record(self):
        try:
            stream = self.stream = self.open()
            size = BLOCK * self.channels * 2
            while not self.done.is_set():
                data = stream.read(size)
                now = stream.arrival if self.open_stream is None else self.clock()
                latency = stream.latency_us()
                if self.done.is_set():
                    break
                if len(data) != size:
                    raise RuntimeError("The microphone stopped sending sound.")
                values = np.frombuffer(data, "<i2").astype(float)
                peak = np.max(np.abs(values))
                clipped = np.count_nonzero((values == -32768) | (values == 32767))
                with self.lock:
                    if self.done.is_set():
                        break
                    if self.file:
                        if not self.wav:
                            self.wav = wave.open(self.file, "wb")
                            self.wav.setparams((self.channels, 2, RATE, 0, "NONE", ""))
                        self.wav.writeframesraw(data)
                    self.samples += BLOCK
                    self.clipped += int(clipped)
                    self.silent = self.silent and not peak
                    self.recent.append((np.mean(values * values), peak))
                    anchor = [self.samples, now, latency]
                    if (self.samples - BLOCK) % (RATE // 2) == 0:
                        self.anchors.append(anchor)
                    elif offset(anchor) < offset(self.anchors[-1]):
                        self.anchors[-1] = anchor
                    if self.last and offset(anchor) - offset(self.last) > 40_000_000:
                        self.jumps.append((self.last, anchor))
                    self.last = anchor
                    if self.wav and self.samples % RATE == 0:
                        self.wav.writeframes(b"")  # patch both lengths without closing
                        self.file.flush()
                    self.ready.set()
                tap = self.tap
                if tap is not None:
                    tap.append(data)
        except Exception as e:
            if not self.done.is_set():
                self.error = str(e) or "The microphone stopped."
        finally:
            self.finish()
            self.ready.set()
            self.close_stream()

    def close_stream(self):
        with self.lock:
            stream, self.stream = self.stream, None
        if stream is not None:
            try:
                stream.close()
            except Exception as e:
                self.error = self.error or str(e)

    def finish(self):
        with self.lock:
            for obj in (self.wav, self.file):
                if obj:
                    try:
                        obj.close()
                    except Exception as e:
                        self.error = self.error or str(e)
            self.wav = self.file = None

    def level(self):
        with self.lock:
            recent, silent = list(self.recent), self.silent
        if not recent:
            return -60., -60., silent
        power, peaks = zip(*recent)

        def db(value):
            return 20 * math.log10(max(.001, value / 32768))

        return db(math.sqrt(sum(power) / len(power))), db(max(peaks)), silent

    def stop(self):
        if self.report is not None:
            return self.report
        self.done.set()
        if self.thread:
            self.thread.join(1.8)
            if self.thread.is_alive():
                self.error = self.error or "The microphone did not stop in time."
                self.close_stream()
        self.finish()
        # Keep both sides only if the next half second did not catch up.
        anchors = {a[0]: a for a in self.anchors}
        for before, after in self.jumps:
            i = (after[0] - BLOCK) // (RATE // 2) + 1
            check = self.anchors[i] if i < len(self.anchors) else self.last
            if after != self.last and offset(check) - offset(before) > 40_000_000:
                anchors[before[0]] = before
                anchors[after[0]] = after
                if i >= len(self.anchors) - 1:
                    anchors[self.samples] = self.last
        self.report = dict(rate=RATE, channels=self.channels, samples=self.samples,
                           source=self.source["name"], anchors=sorted(anchors.values()), error=self.error,
                           silent=self.silent, clipped=self.clipped)
        if self.path and self.samples:
            try:
                self.path.with_suffix(".json").write_text(json.dumps(self.report))
            except Exception as e:
                self.error = self.report["error"] = self.error or str(e)
        return self.report


def picture(sidecar, delay, sound_offset=None):
    rows = sidecar.get("rows")
    if not rows:
        raise ValueError("The picture file has no timing rows.")
    frames = sidecar.get("summary", {}).get("frames")
    fast = sidecar.get("fast")
    block = fast[1] if fast else 1
    if (type(frames) is not int or type(block) is not int or block < 1 or
            frames <= 0 or frames % block or frames > len(rows) * block):
        raise ValueError("The frame count does not match the timing rows.")
    count = frames // block
    pc = np.array([r[1] for r in rows], float) / 1e9
    stamps = np.array([r[2] for r in rows], np.int64)
    steps = np.diff(stamps) % 2**32
    if len(steps):
        period = np.median(steps[-max(1, count - 1):]) / 1e6
    elif fast and fast[3] > 0:
        period = block * 100 / fast[3]
    else:
        raise ValueError("Two frame times are needed to measure the frame period.")
    if not period or np.any(steps == 0):
        raise ValueError("The picture has repeated timestamps.")
    x = np.r_[0, np.cumsum(steps)] / 1e6
    start = x[-count]
    seconds = x[-1] - start + period
    base, slope = support_line(x, pc, seconds, 150)
    offsets = pc - slope * x
    bins = ((x[-count:] - start) * 12 / seconds).astype(int)
    low = np.full(12, np.inf)
    np.minimum.at(low, bins, offsets[-count:] - base)
    fit = low[np.isfinite(low)].max() * 1000
    clock = camera_clock(sidecar.get("clock"), x, stamps, slope)
    if clock or sound_offset is not None:
        # A frame is stamped as its readout begins. The middle of its exposure is
        # then half a readout later, less half the exposure time. That belongs
        # in the middle of the time the frame is shown.
        one = period / block * 1e6
        info = sidecar["summary"]
        middle = (info.get("readout_us", one) - info.get("shutter_us", one / 2)) / 2
        delay = one / 2 - info.get("exposure_us", middle)
    if sound_offset is not None and not clock:
        base += sound_offset / 1000 - DEFAULT_DELAY / 1e6
    if clock:
        clock["arrival_ms"] = (base - clock["base"]) * 1000
        base = clock["base"]
    return frames, seconds, base + slope * start - delay / 1e6, slope, float(fit), clock, delay


def camera_clock(readings, x, stamps, slope):
    """Status answers carry the clock of the frame stamps, in ms: [asked ns, camera ms, answered ns].
    Each one puts the PC time of that moment between question and answer."""
    if not readings:
        return None
    asked, ms, answered = np.array(readings, np.int64).T
    after = (ms * 1000 + 500 - stamps[-1] + 2**31) % 2**32 - 2**31
    at = slope * (x[-1] + after / 1e6)
    low, high = (asked / 1e9 - at).max() - .0005, (answered / 1e9 - at).min() + .0005
    return dict(base=(low + high) / 2, error_ms=abs(high - low) * 500, readings=len(readings))


def support_line(x, y, seconds, ppm):
    slope = 1.
    if seconds >= 3:
        # The points touching the highest support line straddle the mean.
        mean = x.mean()
        lo, hi = 1 - ppm / 1e6, 1 + ppm / 1e6
        for _ in range(36):
            slope = (lo + hi) / 2
            if x[np.argmin(y - slope * x)] < mean:
                lo = slope
            else:
                hi = slope
    return (y - slope * x).min(), slope


def pieces(anchors, samples):
    if not anchors:
        raise ValueError("The sound has no timing anchors.")
    n, ns, us = np.asarray(anchors, float).T
    if np.any(np.diff(n) <= 0):
        raise ValueError("The sound anchors are out of order.")
    latency = float(np.percentile(us, 10)) / 1000
    x, y = n / RATE, ns / 1e9
    # Allow for clock drift when checking whether later reads catch up.
    edge = y - x * .9997
    future = np.minimum.accumulate(edge[::-1])[::-1]
    jumps = (np.diff(y - x) > .040) & (future[1:] - edge[:-1] > .040)
    breaks = np.flatnonzero(jumps[:-1]) + 1  # A lone late final read proves nothing.
    lines = []
    first = left = 0
    for i in [*breaks, len(n)]:
        right = samples
        if i < len(n):
            right = int(n[i - 1] if n[i] - n[i - 1] <= BLOCK else (n[i - 1] + n[i]) / 2)
        base, speed = support_line(x[first:i], y[first:i], (right - left) / RATE, 300)
        lines.append((left, right, base - latency / 1000, speed))
        first, left = i, right
    return lines, latency


TAPS = 32
PHASES = 512


def kernels():
    d = np.arange(TAPS) - (TAPS // 2 - 1) - np.arange(PHASES + 1)[:, None] / PHASES
    w = np.sinc(d) * (.5 + .5 * np.cos(np.pi * d / (TAPS // 2)))
    return (w / w.sum(axis=1, keepdims=True)).astype(np.float32)


def resample(src, dst, table, left, right, pos, step, count):
    channels, clipped = src.getnchannels(), 0
    for begin in range(0, count, 32768):
        size = min(32768, count - begin)
        at = pos + step * np.arange(begin, begin + size)
        index = np.floor(at).astype(np.int64)
        start = index[0] - (TAPS // 2 - 1)
        end = index[-1] + TAPS // 2 + 1
        lo, hi = max(start, left), min(end, right)
        src.setpos(int(lo))
        data = src.readframes(int(hi - lo))
        if len(data) != (hi - lo) * channels * 2:
            raise ValueError("The sound file ended early.")
        buf = np.zeros((end - start, channels), np.float32)
        buf[lo - start:hi - start] = np.frombuffer(data, "<i2").reshape(-1, channels)
        if not buf.any():
            dst.writeframesraw(bytes(size * channels * 2))
            continue
        windows = np.lib.stride_tricks.sliding_window_view(buf, TAPS, axis=0)
        phase = (at - index) * PHASES
        p = phase.astype(int)
        weights = table[p] + (phase - p).astype(np.float32)[:, None] * (table[p + 1] - table[p])
        values = np.einsum("nct,nt->nc", windows[index - index[0]], weights)
        clipped += int(np.count_nonzero(np.abs(values) >= 32767))
        dst.writeframesraw(np.clip(np.rint(values), -32768, 32767).astype("<i2").tobytes())
    return clipped


def render(src, dst, lines, start, slope, total):
    channels = src.getnchannels()
    dst.setparams((channels, 2, RATE, total, "NONE", ""))
    table = kernels()
    cursor = gaps = clipped = 0
    head = None

    def silence(count):
        while count:
            size = min(count, RATE)
            dst.writeframesraw(bytes(size * channels * 2))
            count -= size

    for left, right, base, speed in lines:
        def position(sample):
            return round(((base - start) * RATE + sample * speed) / slope)

        begin = max(cursor, position(left))
        end = min(total, position(right))
        if begin >= end:
            continue
        if head is None:
            head = begin
        elif begin > cursor:
            gaps += 1
        silence(begin - cursor)
        pos = ((start - base) * RATE + begin * slope) / speed
        clipped += resample(src, dst, table, left, right, pos, slope / speed, end - begin)
        cursor = end
    if head is None:
        raise ValueError("The sound and picture do not overlap in time.")
    silence(total - cursor)
    return head, total - cursor, gaps, clipped      # a microphone often pops when it opens, before the picture


SEARCH = round(1.5 * RATE)     # the camera may hold frames back for long
ECHOES = np.hanning(round(.008 * RATE))
APART = round(.04 * RATE)

def peak(camera, mic):
    n = 1 << (len(camera) + SEARCH - 1).bit_length()
    band = slice(round(150 * n / RATE), round(6000 * n / RATE))
    taper = np.hanning(len(camera))

    def spectrum(data):
        bins = np.fft.rfft((data - data.mean()) * taper, n)[band]
        power = np.abs(bins)**2
        if power.sum()**2 <= 50 * np.sum(power**2):
            return None
        return bins

    a = spectrum(camera)
    if a is None:
        return None
    peaks = []
    for channel in mic.T:
        b = spectrum(channel)
        if b is None:
            continue
        cross = b * a.conj()
        mag = np.abs(cross)
        if not mag.any():
            continue
        bins = np.zeros(n // 2 + 1, complex)
        bins[band] = cross / np.maximum(mag, .01 * mag.mean())
        corr = np.fft.irfft(bins)
        # A room answers with many echoes within some 20 ms, so add up the energy around each delay.
        scores = np.convolve(np.r_[corr[-SEARCH:], corr[:SEARCH+1]]**2, ECHOES, "same")
        i = int(scores.argmax())
        far = np.r_[scores[:max(0, i-APART)], scores[i+APART:]]
        if 0 < i < 2 * SEARCH and scores[i] > 2.5 * far.max():
            peaks.append(i - SEARCH)
    if peaks and max(peaks) - min(peaks) <= .005 * RATE:
        return float(np.mean(peaks)) * 1000 / RATE


def mic_window(src, lines, start, slope, count):
    data = np.zeros((count, src.getnchannels()))
    for left, right, base, speed in lines:
        pos = (start - base) * RATE / speed
        step = slope / speed
        begin = max(0, math.ceil((left - pos) / step))
        end = min(count, math.ceil((right - pos) / step))
        if begin >= end:
            continue
        at = pos + step * np.arange(begin, end)
        lo, hi = max(left, math.floor(at[0])), min(right, math.ceil(at[-1]) + 1)
        src.setpos(lo)
        pcm = np.frombuffer(src.readframes(hi - lo), "<i2").reshape(-1, src.getnchannels())
        for j, channel in enumerate(pcm.T):
            data[begin:end, j] = np.interp(at, np.arange(lo, hi), channel)
    return data


def match_sound(camera, src, lines, start, stamp, slope):
    """Find the correction to the guessed PC time of the first video stamp."""
    blocks = []
    while header := camera.read(24):
        if len(header) != 24 or header[:4] != b"AUDF":
            return None
        size, us, number, space = struct.unpack_from("<IQII", header, 4)
        length = size - 24 - space
        if length <= 0 or length % 2 or (blocks and number <= blocks[-1][0]):
            return None
        blocks.append((number, us, camera.tell() + space, length // 2))
        camera.seek(size - 24, 1)
    if not blocks:
        return None

    step = int(np.median([b[3] for b in blocks]))
    total = min(20, math.ceil(len(blocks) * step / (10 * RATE)))
    width = min(len(blocks) // total, 10 * RATE // step)
    origin = blocks[0][1]
    lead = ((origin - stamp + 2**31) % 2**32 - 2**31) / 1e6
    offsets = []
    for first in np.linspace(0, len(blocks) - width, total, dtype=int):
        group = blocks[first:first+width]
        pcm = np.zeros(10 * RATE)
        times = []
        end = 0
        previous = group[0][0] - 1
        for number, us, pos, samples in group:
            # Keep contiguous samples together despite interrupt jitter.
            begin = end + (number - previous - 1) * step
            if begin + samples > len(pcm):
                break
            end = begin + samples
            previous = number
            times.append(lead + (us - origin) / 1e6 - begin / RATE)
            camera.seek(pos)
            chunk = camera.read(samples * 2)
            if len(chunk) != samples * 2:
                return None
            pcm[begin:end] = np.frombuffer(chunk, "<i2")
        if end < RATE // 2:
            continue
        at = start + slope * float(np.median(times))
        mic = mic_window(src, lines, at, slope, end)
        value = peak(pcm[:end], mic)
        if value is not None:
            offsets.append(value * slope)

    offsets.sort()
    if not offsets:
        return None
    groups = [[v for v in offsets if low <= v <= low + 5] for low in offsets]
    best = max(groups, key=len)
    if len(best) <= len(offsets) // 2 or len(best) < min(2, total):
        return None
    return dict(offset_ms=float(np.median(best)), spread_ms=best[-1] - best[0],
                windows=[len(best), total])


def align(sidecar, sound, out, delay_us=None, camera_sound=None):
    if not isinstance(sidecar, dict):
        sidecar = json.loads(Path(sidecar).read_text())
    warnings = []
    match = None
    automatic = delay_us is None
    if delay_us is not None:
        sidecar = dict(sidecar, clock=None)     # an offset given by hand wins
    else:
        delay_us = DELAYS.get(sidecar.get("summary", {}).get("mode"))
        if delay_us is None:
            delay_us = DEFAULT_DELAY
    frames, seconds, start, slope, fit, clock, delay_us = picture(sidecar, delay_us)
    total = round(seconds * RATE)
    sound, out = Path(sound), Path(out)
    if out.exists():
        raise FileExistsError(f"{out} already exists.")
    info = json.loads(sound.with_suffix(".json").read_text())
    with wave.open(str(sound), "rb") as src:
        if src.getframerate() != RATE or src.getsampwidth() != 2:
            raise ValueError("The microphone recording must be a 48000 Hz, 16-bit WAV.")
        samples = src.getnframes()
        lines, latency = pieces(info["anchors"], samples)
        if automatic and not clock:
            if camera_sound and not info.get("silent"):
                fast = sidecar.get("fast")
                count = frames // fast[1] if fast else frames
                stamp = sidecar["rows"][-count][2]
                guess = start + (delay_us - DEFAULT_DELAY) / 1e6
                with open(camera_sound, "rb") as camera:
                    match = match_sound(camera, src, lines, guess, stamp, slope)
                if match:
                    _, _, start, _, _, _, delay_us = picture(sidecar, delay_us, match["offset_ms"])
            if not match and delay_us == DEFAULT_DELAY:
                warnings.append("The sound offset has not been measured for this size. It can be off by up to two frames.")
        with tempfile.NamedTemporaryFile(dir=out.parent, delete=False) as tmp:
            try:
                with wave.open(tmp, "wb") as dst:
                    head, tail, gaps, clipped = render(src, dst, lines, start, slope, total)
                tmp.close()
                os.link(tmp.name, out)  # atomic, even if another writer finished first
            finally:
                os.unlink(tmp.name)
    if info.get("silent"):
        warnings.append("The microphone was silent.")
    if head + tail > RATE // 50 or gaps:
        warnings.append("Parts of the picture have no sound.")
    if fit > 20 and not clock and not match or clock and (clock["error_ms"] > 20 or not 0 < clock["arrival_ms"] < 1000):
        warnings.append("The picture timing is uncertain by more than 20 ms.")
    if info.get("error"):
        warnings.append("The recorder reported an error: " + info["error"])
    speed = sum((b - a) * s for a, b, _, s in lines) / samples
    return dict(frames=frames, seconds=total / RATE, camera_ppm=(1 / slope - 1) * 1e6,
                sound_latency_ms=latency, sound_ppm=(1 / speed - 1) * 1e6, fit_ms=fit,
                missing_start_ms=head / 48,
                missing_end_ms=tail / 48, gaps=gaps, silent=info.get("silent", False),
                clipped=clipped, delay_us=delay_us, warnings=warnings, camera_sound=match,
                clock=clock and {k: v for k, v in clock.items() if k != "base"})


class Parser(argparse.ArgumentParser):
    def error(self, message):
        raise ValueError(message)


def main():
    parser = Parser()
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("list")
    rec = commands.add_parser("record")
    rec.add_argument("source")
    rec.add_argument("out")
    rec.add_argument("--seconds", type=float)
    cut = commands.add_parser("align")
    cut.add_argument("sidecar")
    cut.add_argument("sound")
    cut.add_argument("out")
    cut.add_argument("--delay-us", type=int)
    args = parser.parse_args()
    if args.command == "list":
        print(json.dumps(sources(), indent=2, ensure_ascii=False))
    elif args.command == "align":
        print(json.dumps(align(args.sidecar, args.sound, args.out, args.delay_us), indent=2))
    else:
        mic = Recorder(args.source, args.out)
        mic.start()
        try:
            end = time.monotonic() + args.seconds if args.seconds is not None else math.inf
            while time.monotonic() < end and not mic.error:
                time.sleep(max(0, min(1, end - time.monotonic())))
                rms, peak, _ = mic.level()
                print(f"RMS {rms:.1f} dBFS   peak {peak:.1f} dBFS", flush=True)
        except KeyboardInterrupt:
            pass
        finally:
            mic.stop()
        if mic.error:
            raise RuntimeError(mic.error)


if __name__ == "__main__":
    try:
        if len(sys.argv) == 4 and sys.argv[1] == "_play":
            playback(int(sys.argv[2]), int(sys.argv[3]))
        elif len(sys.argv) == 4 and sys.argv[1] == "_capture":
            capture(sys.argv[2], int(sys.argv[3]))
        else:
            main()
    except Exception as e:
        print(" ".join(str(e).splitlines()) or "Could not read the recording.", file=sys.stderr)
        sys.exit(1)
