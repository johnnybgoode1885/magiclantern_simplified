"""Let the all-sizes RAW recorder own the camera until it exits."""
from collections import deque
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import tempfile
import threading

from PySide6.QtGui import QImage

import pc_sound


# Names the process that becomes the recorder. Stop is for it alone: the lock's wrapper would kill it, and an encoder would end early.
NAMED = """printf '{"event": "pid", "data": {"pid": %d}}\\n' $$; exec "$@\""""


class FullRaw:
    def __init__(self, folder, source):
        script = Path(os.getenv("FULL_RAW_SCRIPT") or "").expanduser()
        if not script.is_file():
            raise ValueError("The all-sizes RAW recorder is missing. Set FULL_RAW_SCRIPT to the location of record_raw.py.")
        if not folder.strip() or not Path(folder).expanduser().is_dir():
            raise ValueError("Choose an existing PC folder first.")
        root = os.getenv("FULL_RAW_ROOT")
        if not root or not os.access(Path(root).expanduser() / "dev", os.X_OK):
            raise ValueError("Set FULL_RAW_ROOT to the workspace with the dev camera-lock command.")
        home = Path(root).expanduser().resolve()
        self.cwd = home
        self.command = [str(home / "dev"), "camera-lock", "run", "--owner", "control-panel",
                        "--purpose", "RAW recording from the panel", "--", "sh", "-c", NAMED, "sh", sys.executable, "-B",
                        str(script.resolve()), "--json", "--to", str(Path(folder).expanduser().resolve())]
        if source:
            self.command += ["--sound", source["name"]]
        self.folder = Path(folder).expanduser().resolve()
        self.preview = self.temp = self.stamp = self.finished_video = None
        try:
            self.supported = "--preview" in script.read_text(errors="replace")
        except OSError as error:
            raise ValueError(f"Could not read the RAW recorder. {error}") from error
        self.events = deque()
        self.errors = deque(maxlen=20)
        self.stopping = False
        self.pid = None
        self.phase = ""
        self.video = {}

    def start(self):
        env = dict(os.environ, PC_SOUND=str(Path(pc_sound.__file__).resolve()))
        env.pop("CAMERA_MCP_GRANT_KEY_FILE", None)
        if self.supported:
            try:
                self.temp = tempfile.TemporaryDirectory(dir="/dev/shm")
            except OSError:
                self.temp = tempfile.TemporaryDirectory()
            self.preview = Path(self.temp.name) / "frame.ppm"
            self.command += ["--preview", str(self.preview)]
        try:
            self.child = subprocess.Popen(self.command, cwd=self.cwd, env=env, start_new_session=True,
                                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, errors="replace")
        except OSError:
            self.cleanup()
            raise
        threading.Thread(target=self.read, daemon=True).start()

    def cleanup(self):
        if self.temp:
            self.temp.cleanup()
            self.temp = None

    def picture(self, w):
        try:
            stamp = self.preview.stat().st_mtime_ns
            if stamp == self.stamp:
                return
            self.stamp = stamp
            with self.preview.open("rb") as image:
                data = image.read(4_000_001)
        except OSError:
            return
        header = re.match(rb"P6\s+(\d{1,4})\s+(\d{1,4})\s+255(?:\r\n|\s)", data)
        if not header:
            return
        width, height = map(int, header.groups())
        pixels = memoryview(data)[header.end():]
        if not 0 < width <= 960 or height < 1 or len(pixels) != width * height * 3:
            return
        w.monitor.image = QImage(pixels, width, height, width * 3, QImage.Format_RGB888).copy()
        w.monitor.update()

    def read(self):
        with self.child as child:
            notes = threading.Thread(target=self.errors.extend, args=(child.stderr,))
            notes.start()
            for line in child.stdout:
                try:
                    message = json.loads(line)
                except ValueError:
                    continue
                if isinstance(message, dict) and isinstance(message.get("data"), dict):
                    event = message.get("event")
                    if event == "pid":
                        self.pid = message["data"]["pid"]
                        if self.stopping:
                            self.interrupt()
                    elif event in ("ready", "waiting", "recording", "converting", "video", "done", "error"):
                        self.events.append((event, message["data"]))
            notes.join()
        self.events.append(("exit", child.returncode))

    def stop(self):
        if not self.stopping:
            self.stopping = True
            self.interrupt()

    def interrupt(self):
        if self.pid and self.child.poll() is None:
            try:
                os.kill(self.pid, signal.SIGINT)
            except ProcessLookupError:
                pass

    def show(self, w, title, detail=""):
        w.monitor.overlay = True
        w.monitor.caption, w.monitor.detail = title, detail
        w.monitor.update()
        w.status.setStyleSheet("")
        w.status.setText(title + ("   ·   " + detail if detail else ""))

    def update(self, w, event, data):
        if event == "waiting":
            if data.get("free_bytes") is not None:
                w.free.setText(f'{data["free_bytes"]/1e9:.1f} GB free')
            return
        if event == "video":
            self.video = data
            return
        self.phase = event
        if event == "ready":
            self.finished_video = None
            self.video = {}
            if data.get("free_bytes") is not None:
                w.free.setText(f'{data["free_bytes"]/1e9:.1f} GB free')
            w.source.setText("READY")
            w.resolution.setText(str(data.get("size", "")))
            w.clock.setText("00:00:00")
            self.show(w, "Ready · press the record button on the camera")
            return
        frames, lost = data.get("frames", 0), data.get("lost", 0)
        seconds = data.get("seconds") or 0
        stats = f"{frames} frames   ·   {lost} lost"
        if event == "recording":
            sec = int(seconds)
            clock = f"{sec//3600:02}:{sec//60%60:02}:{sec%60:02}"
            w.clock.setText(clock)
            w.source.setText("REC / PC")
            stats += f'   ·   {data["mb_s"]:.1f} MB/s   ·   {data["free_bytes"]/1e9:.1f} GB free'
            w.stats_label.setText(stats)
            self.show(w, "REC / PC", clock + "   ·   " + stats)
        elif event == "converting":
            w.source.setText("CONVERTING")
            self.show(w, "Converting…", f"{frames} frames")
        else:
            self.finished(w, {**self.video, **data}, stats)

    def finished(self, w, result, stats):
        seconds = result.get("seconds") or 0
        stats += f'   ·   {seconds:.1f} s   ·   {result.get("fps") or 0:.2f} fps'
        w.stats_label.setText(stats)
        self.show(w, "Recording finished" if self.phase == "done" else "Recording failed", stats)
        if self.phase == "done" and result.get("video"):
            self.finished_video = self.folder / result["video"]
            w.playback.saved(self.finished_video)
        path = result.get("video") or result.get("mlv") or result.get("raw")
        w.log(f"{path}   ·   {stats}" if path else stats, bool(result.get("lost")))
        if result.get("sound"):
            w.log(f'Sound: {result["sound"]}')
        for key in ("reason", "warning", "error", "sound_error"):
            if result.get(key):
                w.log(result[key], True)
        for key in ("warnings", "sound_warnings"):
            for warning in result.get(key) or []:
                w.log(warning, True)

    def tick(self, w):
        while self.events:
            event, data = self.events.popleft()
            if event == "exit":
                self.cleanup()
                if data and not (self.stopping and data in (-signal.SIGINT, 128 + signal.SIGINT)):
                    why = "The camera is reserved by someone else." if data == 75 else f"RAW recorder stopped (exit {data})."
                    w.log(why + " " + "".join(self.errors).strip(), True)
                elif self.phase not in ("done", "error"):
                    w.log("RAW recorder stopped." if self.stopping else "The RAW recorder ended unexpectedly.", not self.stopping)
                return True
            try:
                self.update(w, event, data)
            except (TypeError, ValueError, KeyError):
                continue     # incomplete progress line
        if self.preview and self.phase == "recording":
            self.picture(w)
        return False
