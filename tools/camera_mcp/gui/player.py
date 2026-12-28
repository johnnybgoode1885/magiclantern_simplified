"""A file preview. Only take() hands pictures to the panel."""
from collections import deque
from fractions import Fraction
import json
import math
from pathlib import Path
import subprocess
import threading
from time import monotonic

import numpy as np
from PySide6.QtGui import QImage

import pc_sound


def ratio(text):
    try:
        return float(Fraction(text.replace(":", "/")))
    except (AttributeError, ValueError, ZeroDivisionError):
        return 0


def dimensions(width, height, aspect):
    width = min(1280, width, height * aspect, 1920 * aspect)
    return max(2, round(width / 2) * 2), max(2, round(width / aspect / 2) * 2)


class Player:
    """One worker replaces both decoders on seek. The panel never waits for a pipe."""
    def __init__(self, path, speaker=None):
        self.path = Path(path).absolute()
        self.speaker = speaker
        self.volume = 1.
        self.duration = self.fps = self.target = 0.
        self.playing = self.ended = self.closed = self.has_audio = False
        self.width = self.height = self.rotation = 0
        self.aspect = 0.
        self.error = self.note = ""
        self.current = self.probe_child = None
        self.lock = threading.Lock()
        self.changed = threading.Event()
        self.worker = threading.Thread(target=self.run, daemon=True)
        self.worker.start()

    def probe(self):
        args = ["ffprobe", "-v", "error", "-of", "json", "-show_streams", "-show_format", str(self.path)]
        with subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as child:
            self.probe_child = child
            if self.closed:
                child.kill()
                return
            try:
                data = json.loads(child.communicate(timeout=10)[0])
            except subprocess.TimeoutExpired:
                child.kill()
                raise RuntimeError("It took too long to open this video.")
            finally:
                self.probe_child = None
        streams = data.get("streams", [])
        video = next((s for s in streams if s["codec_type"] == "video" and
                      not s.get("disposition", {}).get("attached_pic")), None)
        if not video:
            raise RuntimeError("Could not find a picture in this file.")
        self.index = video["index"]
        self.has_audio = any(s["codec_type"] == "audio" for s in streams)
        self.fps = ratio(video.get("avg_frame_rate")) or ratio(video.get("r_frame_rate"))
        self.width, self.height = video["width"], video["height"]
        aspect = ratio(video.get("display_aspect_ratio")) or self.width / self.height
        rotation = next((s["rotation"] for s in video.get("side_data_list", []) if "rotation" in s),
                        video.get("tags", {}).get("rotate", 0))
        self.rotation = int(rotation) % 360
        if self.rotation in (90, 270):
            self.width, self.height = self.height, self.width
            aspect = 1 / aspect
        self.aspect = aspect
        self.size = dimensions(self.width, self.height, aspect)
        duration = float(data.get("format", {}).get("duration") or video.get("duration", 0))
        if not math.isfinite(duration) or duration <= 0 or self.fps <= 0:
            raise RuntimeError("Could not read the length or speed of this video.")
        self.video_end = float(video.get("duration") or duration)
        self.duration = duration

    def run(self):
        try:
            self.probe()
            while not self.closed:
                with self.lock:
                    if self.closed:
                        break
                    self.changed.clear()
                    run = Decode(self, min(self.target, self.duration))
                    self.current = run
                try:
                    run.start()
                    while not self.closed and not self.changed.wait(.005):
                        if run.error:
                            raise RuntimeError(run.error)
                        if self.playing and run.ready and not run.started:
                            run.begin()
                        if run.started and run.eof and run.position >= self.duration:
                            with self.lock:
                                if self.current is run:
                                    self.playing = False
                                    self.ended = True
                            break
                    if self.ended:
                        self.changed.wait()
                finally:
                    run.stop()
        except FileNotFoundError as error:
            self.error = f"Could not find {error.filename}. Install FFmpeg to play videos."
        except (RuntimeError, OSError) as error:
            self.error = str(error)
        except (KeyError, ValueError, TypeError, ZeroDivisionError):
            self.error = "Could not read this video file."
        finally:
            self.playing = False
            if self.speaker is not None and not callable(self.speaker):
                self.speaker.close()

    @property
    def position(self):
        run = self.current
        return run.position if run else self.target

    def play(self):
        if not self.error and not self.closed:
            if self.ended:
                self.seek(0)
            self.playing = True

    def pause(self):
        if self.playing:
            self.playing = False
            self.seek(self.position)

    def seek(self, seconds):
        with self.lock:
            self.target = max(0., min(seconds, self.duration) if self.duration else seconds)
            self.current = None
            self.ended = False
            self.changed.set()

    def take(self):
        run = self.current
        if not run:
            return None
        picture = None
        now = run.position
        with run.lock:
            while run.frames and run.frames[0][0] <= now + .000001:
                _, picture = run.frames.popleft()
        return picture

    def close(self, wait=True):
        with self.lock:
            self.closed = True
            self.current = None
            self.changed.set()
        child = self.probe_child
        if child:
            child.kill()
        if wait:
            self.worker.join(.85)


class Decode:
    def __init__(self, player, target):
        self.player, self.target = player, target
        self.lock = threading.Lock()
        self.frames = deque()
        self.output = None
        self.cancel = threading.Event()
        self.started = self.eof = self.ready = False
        self.error = ""
        self.clock = target, monotonic(), target
        self.children, self.threads = [], []

    @property
    def position(self):
        base, since, limit = self.clock
        return max(self.target, min(self.player.duration, limit, base + monotonic() - since))

    def spawn(self, start, *options):
        args = ["ffmpeg", "-nostdin", "-v", "error", "-threads", "4", "-filter_threads", "4",
                "-ss", f"{start:.6f}", "-i", str(self.player.path), *options, "-threads", "4", "-"]
        errors = subprocess.PIPE if "rawvideo" in options else subprocess.DEVNULL
        child = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=errors)
        self.children.append(child)
        return child

    def launch(self, function, *args):
        thread = threading.Thread(target=function, args=args, daemon=True)
        self.threads.append(thread)
        thread.start()

    def start(self):
        p = self.player
        w, h = p.size
        # Keep the original presentation times, including gaps in variable-rate files.
        # Seek slightly early so a paused seek can show the frame covering the target.
        start = max(0., self.target - max(.25, 2 / p.fps))
        offset = self.target - start
        # Keep the last source picture, even if it falls in the same 30 Hz
        # interval as an earlier one. Only the final interval needs this lookahead.
        tail = max(offset, p.video_end - start - 1/30)
        filters = (f"select='isnan(prev_selected_t)+lte(t,{offset:.6f})+gte(t,{tail:.6f})"
                   "+gt(floor(t*30),floor(prev_selected_t*30))',"
                   f"scale={w}:{h},settb=AVTB,metadata=add:key=preview:value=1,"
                   r"metadata=print:key=preview:file='pipe\:2':direct=1")
        child = self.spawn(start, "-map", f"0:{p.index}", "-vf", filters, "-fps_mode", "passthrough",
                           "-pix_fmt", "rgb24", "-f", "rawvideo")
        self.launch(self.pictures, child, start, start + tail, w, h)

    def pictures(self, child, start, tail, w, h):
        size = w * h * 3
        previous = last = None
        first = True
        for line in child.stderr:
            if not line.startswith(b"frame:") or b"pts_time:" not in line:
                continue
            try:
                stamp = start + int(line.split(b"pts:")[1].split()[0]) / 1e6
            except (IndexError, ValueError):
                self.error = "Could not read the picture times."
                return
            data = child.stdout.read(size)
            if len(data) != size:
                break
            picture = QImage(data, w, h, w * 3, QImage.Format_RGB888).copy()
            if stamp <= self.target + .000001:
                previous = picture
                continue
            if first:
                self.frames.append((self.target, previous or picture))
                self.ready = True
                first = False
                previous = None
            if stamp >= tail - .000001:
                last = stamp, picture
                continue
            while len(self.frames) >= 8:
                # A hidden or busy panel must not stop the clock at the end.
                with self.lock:
                    if len(self.frames) >= 8 and self.frames[1][0] <= self.position:
                        self.frames.popleft()
                        break
                if self.cancel.wait(.005):
                    return
            self.frames.append((stamp, picture))
        if last:
            self.frames.append(last)
        if first and previous is not None:
            self.frames.append((self.target, previous))
            self.ready = True
        if child.wait() or first and previous is None:
            self.error = "Could not decode the pictures in this video."
        self.eof = True

    def begin(self):
        self.started = True
        if self.player.has_audio and not self.player.note and self.target < self.player.duration:
            child = self.spawn(self.target, "-map", "0:a:0", "-af", "aresample=48000:async=1:first_pts=0",
                               "-ac", "2", "-ar", "48000", "-f", "s16le")
            self.launch(self.sound, child)
        else:
            self.silent()

    def silent(self):
        self.clock = self.position, monotonic(), self.player.duration

    def sound(self, child):
        p = self.player
        factory = p.speaker if p.speaker is not None else pc_sound.Speaker
        output = None
        try:
            output = self.output = factory() if callable(factory) else factory
            written = self.target
            while not self.cancel.is_set():
                data = child.stdout.read(1920)   # 10 ms
                if not data:
                    if child.wait():
                        raise RuntimeError("Could not decode the sound.")
                    break
                volume = min(1., max(0., p.volume))
                if volume != 1:
                    data = (np.frombuffer(data, "<i2") * volume).astype("<i2").tobytes()
                output.write(data)
                written += len(data) / 192000
                delay = output.latency_us() / 1e6
                self.clock = written - delay, monotonic(), written
                if delay > .08:
                    self.cancel.wait(min(.02, delay - .08))
            while self.position + .001 < min(written, p.duration) and not self.cancel.wait(.005):
                pass
        except Exception as error:
            if not self.cancel.is_set():
                p.note = f"Playing without sound. {error}"
                child.kill()
        finally:
            self.silent()
            if output is not None:
                try:
                    if self.cancel.is_set() and not hasattr(output, "abort"):
                        output.flush()
                except (RuntimeError, OSError, ValueError):
                    pass
                finally:
                    if callable(factory):
                        output.close()

    def stop(self):
        self.cancel.set()
        if self.output is not None and hasattr(self.output, "abort"):
            self.output.abort()
        for child in self.children:
            child.kill()
        for thread in self.threads:
            thread.join(.7)
        for child in self.children:
            child.wait()
            child.stdout.close()
            if child.stderr:
                child.stderr.close()
