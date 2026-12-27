"""Receives Canon's own movies (ALL-I, IPB, MJPG) while the camera records them.

It works while Destination is USB in Movie rec quality (movie.card is 3). The camera hands over each piece that Canon
writes to a movie: the data file, a correction of its first bytes and an index. The finished movie is index + data.
If nobody asks for the data, or not in time, the camera writes the clip, or the rest of it, to the card."""
from collections import deque
import os
import shutil
import struct
import threading
import time
from pathlib import Path

OP, KEY, OK, UNKNOWN = 0xA1EE, 0x4D560000, 0x2001, 0x2005
ROOM = 13 << 20                 # an answer has at most 12 MB and 4095 bytes
NEXT, LOG, START, STOP, HELLO = range(5)
DATA, NAME, CLOSED = 1, 2, 3
RESERVE = 256 << 20
TO_USB = 3


def unused(path):
    n, p = 1, path
    while p.exists():
        p = path.with_name(f"{path.stem}-{n}{path.suffix}")
        n += 1
    return p


def join(data, index, out):
    """Index and data as one movie. The camera writes the size of the file on the card, which is short."""
    size = data.stat().st_size
    with open(data, "r+b") as d:
        head = d.read(16)
        long = head[:4] == b"\0\0\0\1"
        if head[4:8] != b"mdat" or not long and size >> 32:
            raise ValueError("no movie data at the start" if head[4:8] != b"mdat" else "over 4 GB with a short size field")
        d.seek(8 if long else 0)
        d.write(struct.pack(">Q" if long else ">I", size))
    with open(index, "ab") as o, open(data, "rb") as d:
        shutil.copyfileobj(d, o, 8 << 20)
    os.replace(index, out)
    data.unlink()


class Clips:
    """Puts the pieces of the camera's files together. finish(name, data, index) gets each complete pair."""
    def __init__(self, folder, say, finish):
        self.folder, self.say, self.finish = folder, say, finish
        self.names, self.open, self.data, self.size = {}, {}, None, 0

    @property
    def clip(self):
        return self.data[0].rsplit(".", 1)[0] if self.data else ""

    def name(self, f, name):
        name = name.replace("\\", "/").rsplit("/", 1)[-1]
        if not name or name.startswith("."):
            raise ValueError("The camera sent no file name")
        if name.upper().endswith(".DAT"):
            if self.data and self.data[0] == name:      # the correction
                self.open[f] = open(self.data[1], "r+b")
            else:
                self.drop()
                path = unused(Path(self.folder()).expanduser() / (name + ".part"))
                self.open[f] = open(path, "x+b")
                self.data, self.size = (name, path), 0
        else:
            self.open[f] = open(unused(Path(self.folder()).expanduser() / (name + ".index")), "x+b")
        self.names[f] = name

    def write(self, f, offset, body):
        if f in self.open:
            self.open[f].seek(offset)
            self.open[f].write(body)
            self.size += len(body)

    def closed(self, f):
        file = self.open.pop(f, None)
        if not file:
            return
        file.close()
        name = self.names.pop(f)
        if name.upper().endswith(".DAT"):
            return
        if not self.data or Path(self.data[0]).stem != Path(name).stem:
            self.say(f"{name}: index without its data, kept as {file.name}", True)
            return
        data, self.data = self.data[1], None
        self.finish(name, data, Path(file.name))

    def drop(self):
        """The transfer ended in the middle. Keep what is here."""
        for file in self.open.values():
            file.close()
        self.open.clear()
        self.names.clear()
        if self.data:
            self.say(f"{self.clip} is not complete. The first part is {self.data[1]}, the rest is on the card.", True)
            self.data = None


class MovieLink(threading.Thread):
    """Asks for movie data between the panel's other commands on the same USB connection."""
    SLOW, IDLE, BUSY = 1, .1, .02       # no USB destination, ready, recording. The camera stops waiting after 2 s.

    def __init__(self, tx, folder):
        super().__init__(name="usb movies", daemon=True)
        self.tx, self.folder = tx, folder
        self.messages, self.done, self.failed = deque(), [], []
        self.ready = self.recording = self.paused = self.full = False
        self.why = "The camera’s movie destination is not USB"
        self.clips = Clips(folder, self.say, self.finish)
        self.joins = []
        self.k, self.longest = None, 0
        self.end = threading.Event()

    def say(self, text, error=False):
        self.messages.append((text, error))

    def call(self, k, cmd, p4=0):
        with self.tx.wire:
            code, data = self.tx._command(OP, [KEY, k, cmd, p4, 0], expect_in=True, bulk=ROOM)
            params = (tuple(self.tx.params) + (0,) * 5)[:5]
            if not data and cmd == NEXT:
                self.tx._collect_events()       # nobody else may do it during a long clip
        return code, data, params

    @property
    def active(self):
        return bool(self.recording or self.clips.open or self.clips.data)

    @property
    def busy(self):
        """A clip is being recorded or put together."""
        return self.active or any(j.is_alive() for j in self.joins)

    def finish(self, name, data, index):
        def work():
            try:
                out = unused(data.parent / name)
                join(data, index, out)
                self.done.append(out)
                self.say(f"Saved {out}, {out.stat().st_size / 1e6:.1f} MB")
            except Exception as error:
                self.failed.append(name)
                self.say(f"{name} could not be put together: {error}. The parts are kept: {data}, {index}", True)
        self.joins = [j for j in self.joins if j.is_alive()] + [threading.Thread(target=work)]
        self.joins[-1].start()

    def lost(self):
        if self.clips.data or self.clips.open:
            self.failed.append(self.clips.clip)
        self.clips.drop()
        self.k, self.ready, self.recording = None, False, False

    def room(self):
        """Why a clip cannot come to the PC now. Putting it together needs its size once more."""
        folder = Path(self.folder()).expanduser()
        if not folder.is_dir() or not os.access(folder, os.W_OK):
            return "The PC folder does not exist or is read-only"
        if shutil.disk_usage(folder).free < 4 * RESERVE:
            return "The PC has less than 1 GB free"
        return ""

    def step(self):
        """One question to the camera. Returns how long to wait before the next one."""
        if self.k is None:
            why = "paused" if self.paused else self.room()
            if why:
                self.why = why
                return self.SLOW
            code, _, _ = self.call(0, HELLO)
            if code != OK:
                self.why = ("The camera’s movie destination is not USB" if code == UNKNOWN else
                            "The camera is still busy with a clip")
                return self.SLOW if code == UNKNOWN else .3
            self.k, self.ready, self.why, self.full, self.asked = 0, True, "", False, 0
            return 0
        if not self.active:
            why = "paused" if self.paused else self.room()
            if why:             # the camera then writes the next clip to the card
                self.why, self.k, self.ready = why, None, False
                return self.SLOW
        if self.asked:
            self.longest = max(self.longest, time.monotonic() - self.asked)
        self.asked = time.monotonic()
        code, data, p = self.call(self.k, NEXT)
        if code != OK:
            self.lost()
            return 0
        kind, f, skip = p[2] & 15, p[2] >> 4 & 0xFFF, p[2] >> 16
        if not kind:
            if p[4] & 1:
                self.lost()
                return 0
            was, self.recording = self.recording, bool(p[3] & 255)
            if self.recording and not was:
                self.longest = 0
            return self.BUSY if self.active else self.IDLE
        self.k += 1
        body = data[skip:]
        if kind == NAME:
            self.recording = True
            self.clips.name(f, body.split(b"\0")[0].decode("latin1"))
        elif kind == DATA:
            self.clips.write(f, p[3] | p[4] << 32, body)
            if not self.full and self.clips.size and self.clips.data:
                free = shutil.disk_usage(self.clips.data[1].parent).free
                if free < self.clips.size + RESERVE:
                    self.full = True
                    self.say("The PC disk is nearly full. Stopping the recording.", True)
        elif kind == CLOSED:
            self.clips.closed(f)
        return 0

    def run(self):
        stopped = 0
        while not self.end.is_set():
            try:
                wait = self.step()
                if self.full and self.recording and time.monotonic() - stopped > 2:
                    stopped = time.monotonic()
                    self.call(0, STOP)
            except Exception as error:
                self.lost()
                self.why = str(error)
                if self.tx.broken:
                    self.say(f"USB movies stopped: {error}. Connect again.", True)
                    break
                self.say(f"USB movie: {error}", True)
                wait = 1
            if wait:
                self.end.wait(wait)
        self.lost()

    def close(self):
        self.end.set()
        if self.is_alive():
            self.join(12)
        for j in self.joins:
            j.join()


class UsbMovie:
    """Start and stop a clip to the PC from the panel. The camera's destination comes back afterwards."""
    def __init__(self, session, link):
        self.s, self.link, self.before = session, link, None
        self.files, self.bad = len(link.done), len(link.failed)

    def until(self, test, seconds):
        end = time.monotonic() + seconds
        while not test():
            if time.monotonic() > end:
                return False
            time.sleep(.05)
        return True

    def start(self):
        call = self.s.paced
        state = call("camera_state")
        if state["mode"] != "video" or state["liveview"] != "on" or state["activity"] != "idle":
            raise RuntimeError("Start movie Live View first, with the camera’s menus closed")
        if call("ml_menu_get", menu="Movie", entry="RAW video")["value"]:
            raise RuntimeError("RAW video is on. Choose ALL-I, IPB or MJPG as the format first")
        why = self.link.room()
        if why:
            raise RuntimeError(why)
        try:
            now = call("ml_settings_get", keys=["movie.card"])["values"][0]["value"]
        except (RuntimeError, LookupError):
            now = None                  # an older mcpusb module
        if now not in (None, TO_USB):
            self.before = now
            call("ml_settings_set", key="movie.card", value=TO_USB, persist=False)
        try:
            if not self.until(lambda: self.link.ready, 8):
                raise RuntimeError(self.link.why + (". Choose USB in the camera’s Movie rec quality" if now is None else ""))
            for _ in range(3):
                self.link.call(0, START, 1)
                if self.until(lambda: self.link.recording, 3):
                    return
            raise RuntimeError("The camera did not start recording")
        except Exception:
            self.restore()
            raise

    def stop(self):
        """Canon can refuse a stop early in a 4K clip, so ask until it has stopped."""
        for _ in range(20):
            if not self.link.recording:
                break
            self.link.call(0, STOP)
            self.until(lambda: not self.link.recording, 1.5)
        else:
            raise RuntimeError("The camera is still recording. Stop it on the camera.")
        self.until(lambda: not self.link.busy and
                   (len(self.link.done) > self.files or len(self.link.failed) > self.bad), 180)
        self.restore()
        files = self.link.done[self.files:]
        if not files:
            raise RuntimeError("No complete movie on the PC. Look on the card and in the PC folder.")
        return files

    def restore(self):
        before, self.before = self.before, None
        if before is not None:
            self.s.paced("ml_settings_set", key="movie.card", value=before, persist=False)
