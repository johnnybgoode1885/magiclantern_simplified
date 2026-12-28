"""Offline microphone and all-sizes RAW recording tests."""
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import tempfile
import threading
import time
import unittest
from unittest.mock import patch
import wave

import numpy as np

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
from PySide6.QtCore import QSettings
from PySide6.QtWidgets import QApplication

import pc_sound
from .main_window import MainWindow
from .recorder import Take


MIC = dict(name="desk", description="Desk mic", channels=1, muted=False, monitor=False)
MONITOR = dict(MIC, name="speaker", description="Speakers", monitor=True)


class Stream:
    initial = 1000

    def __init__(self):
        self.value = self.initial
        self.closed = False

    def read(self, size):
        time.sleep(.02)
        if self.value is None:
            raise OSError("Microphone unplugged")
        return self.value.to_bytes(2, "little") * (size // 2)

    def latency_us(self):
        return 3000

    def close(self):
        self.closed = True


SCRIPT = '''
import json, os, signal, sys, time
from pathlib import Path

assert os.getpgrp() == os.getppid()
assert Path.cwd().name == "recorder-root"
assert "CAMERA_MCP_GRANT_KEY_FILE" not in os.environ
assert Path(os.environ["PC_SOUND"]).name == "pc_sound.py"
assert sys.argv[1:3] == ["--json", "--to"]
folder = Path(sys.argv[3])
assert folder == Path.cwd().parent
mode = os.environ["TEST_TAKE"]
if mode in ("busy", "crash"):
    print("old message", file=sys.stderr)
    for i in range(19):
        print(i, file=sys.stderr)
    print("reserved by another panel" if mode == "busy" else "disk failure", file=sys.stderr)
    sys.exit(75 if mode == "busy" else 3)

def send(event, **data):
    print(json.dumps(dict(event=event, data=data)), flush=True)

def stop(*args):
    with (folder / "signals").open("a") as out:
        out.write("I")

signal.signal(signal.SIGINT, stop)
print("not JSON")
print("[]")
send("unknown", error="ignore this")
def ready():
    send("ready", size="2000x1000", free_bytes=4000000000)
def wait():
    end = time.monotonic() + 6
    while not (folder / "signals").exists():
        assert time.monotonic() < end
        time.sleep(.01)

ready()
if mode == "two":
    assert sys.argv[4:] == ["--sound", "desk"]
    for i in (1, 2):
        send("recording", seconds=1, frames=24, lost=1, mb_s=90, free_bytes=3000000000)
        if i == 2:
            wait()
        send("converting", frames=24)
        time.sleep(.15)
        send("video", video=f"clip{i}.mp4")
        send("done", frames=24, seconds=1, fps=24, lost=1, video=f"clip{i}.mp4",
             sound="take.wav", sound_warnings=["low level"], reason="picture warning")
        if i == 1:
            ready()
elif mode == "error":
    send("error", error="no video", sound_error="no sound")
else:
    assert not sys.argv[4:]
    wait()
'''


class Panel(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir="/tmp")
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        for form in (QSettings.NativeFormat, QSettings.IniFormat):
            QSettings.setPath(form, QSettings.UserScope, tmp.name)
        self.app = QApplication.instance() or QApplication([])
        self.items = [MONITOR.copy(), MIC.copy()]
        self.streams = []
        real = pc_sound.Recorder

        def sources():
            self.assertIsNot(threading.current_thread(), threading.main_thread())
            return [dict(s) for s in self.items]

        def recorder(source, path):
            self.assertIsNot(threading.current_thread(), threading.main_thread())
            stream = Stream()
            self.streams.append(stream)
            return real(source, path, open_stream=stream)

        for mock in (patch.object(pc_sound, "sources", sources), patch.object(pc_sound, "Recorder", recorder)):
            mock.start()
            self.addCleanup(mock.stop)

    def window(self, backend="fake", name=""):
        QSettings("MagicLantern", "5D4 Console").setValue("microphone", name)
        w = self.w = MainWindow(backend, "control", software=True)
        self.addCleanup(w.close)
        w.folder.setText(str(self.folder))
        w.show()
        self.wait(lambda: not w.mic.listing and not w.mic.starting)
        return w

    def wait(self, test):
        end = time.monotonic() + 6
        while not test() and time.monotonic() < end:
            self.app.processEvents()
            time.sleep(.005)
        self.assertTrue(test(), self.w.history.toPlainText())

    def test_choices(self):
        w = self.window()
        m = w.mic
        c = m.combo
        self.assertEqual([c.itemText(i) for i in range(c.count())],
                         ["No PC sound", "Desk mic", "Computer sound: Speakers", "Refresh list"])
        self.assertEqual(c.currentData(), "")
        self.assertIsNone(m.source)
        c.setCurrentIndex(1)
        self.wait(lambda: m.meter)
        self.assertEqual(w.prefs.value("microphone"), "desk")
        self.assertEqual(m.source, MIC)
        stream = self.streams[-1]
        stream.value = 32767
        self.wait(lambda: m.text.text() == "Too loud")
        stream.value = None
        self.wait(lambda: "unplugged" in m.text.text())
        c.setCurrentIndex(3)
        self.wait(lambda: m.meter)
        self.assertTrue(stream.closed)
        c.setCurrentIndex(0)
        self.wait(lambda: self.streams[-1].closed)
        self.assertIsNone(m.source)

    def test_remembered(self):
        self.items.pop()
        w = self.window(name="desk")
        m = w.mic
        self.assertEqual(m.combo.currentText(), "desk (not found)")
        self.assertIsNone(m.source)
        self.items.append(dict(MIC, muted=True))
        m.refresh()
        self.wait(lambda: m.text.text() == "Muted in the system")
        m.recording()
        self.assertIn("muted", w.history.toPlainText())
        self.items[-1]["muted"] = False
        m.next_check = 0
        self.wait(lambda: "dB" in m.text.text())
        self.assertTrue(w.close())
        self.assertTrue(self.streams[-1].closed)

    def test_silence(self):
        with patch.object(Stream, "initial", 0):
            w = self.window(name="desk")
            self.wait(lambda: w.mic.text.text() == "Only silence")
            w.mic.recording()
            self.assertIn("only silence", w.history.toPlainText())

    def test_simulator(self):
        self.items[-1]["muted"] = True
        w = self.window(name="desk")
        w.connection.click()
        self.wait(lambda: not w.job)
        self.assertLess(w.routes.findData("full_raw"), 0)
        w.rec.click()
        self.assertFalse(w.mic.combo.isEnabled())
        take = w.take
        self.wait(lambda: not w.job)
        wav = take.path.with_suffix(".wav")
        with wave.open(str(wav)) as sound:
            self.assertEqual(sound.getnframes(), 48000)
            self.assertTrue(any(sound.readframes(48000)))
        self.assertEqual([r[0] for r in take.times], list(range(25)))
        self.assertEqual([r[2] for r in take.times], [40000*i for i in range(25)])
        self.assertEqual(set(self.folder.glob("SIM_*")), {wav, take.path})
        self.assertIn("muted in the system", w.history.toPlainText())
        self.assertIn("Sound: " + wav.name, w.history.toPlainText())
        self.assertIn("up to two frames", w.history.toPlainText())
        self.assertIn('"delay_us": 80000', w.history.toPlainText())
        self.assertFalse(self.streams[0].closed)

    def test_camera_match(self):
        from . import simulated
        fixture = simulated.fixture
        pcm = np.random.default_rng(77).integers(-4000, 4000, 96000, dtype="<i2").tobytes()

        def blocks():
            pos = 0
            for block in fixture():
                if block[:4] == b"AUDF":
                    block = block[:24] + pcm[pos:pos+3840]
                    pos += 3840
                yield block

        def read(stream, size):
            time.sleep(.02)
            pos = getattr(stream, "pos", 0)
            stream.pos = pos + size
            return pcm[pos:pos+size]

        with patch.object(simulated, "fixture", blocks), patch.object(Stream, "read", read):
            w = self.window(name="desk")
            w.connection.click()
            self.wait(lambda: not w.job)
            w.rec.click()
            take = w.take
            self.wait(lambda: not w.job)
            self.assertIn("matched to the camera's own sound", w.history.toPlainText())
            self.assertNotIn("has not been measured", w.history.toPlainText())
            self.assertEqual(set(self.folder.glob("SIM_*")), {take.path, take.path.with_suffix(".wav")})

    def test_failure(self):
        take = Take(str(self.folder), simulate=True, lossless=True, sound=MIC)
        with patch.object(pc_sound, "Recorder", side_effect=OSError("No microphone")):
            report = take.run(None)
        self.assertIn("No microphone", report["sound_error"])
        self.assertEqual(report["frames"], 25)
        self.assertTrue(take.path.is_file())

    def test_kept_files(self):
        take = Take(str(self.folder), simulate=True, usb_only=True, sound=MIC)
        with patch.object(pc_sound, "align", side_effect=ValueError("Bad timing")):
            with ThreadPoolExecutor(1) as pool:
                report = pool.submit(take.run, None).result()
        self.assertIn("Kept", report["sound_error"])
        self.assertEqual(report["frames"], 25)
        wav = take.path.with_suffix(".sound.wav")
        times = take.path.with_suffix(".times.json")
        audio = take.path.with_suffix(".audf").read_bytes()
        self.assertEqual(audio[:4], b"AUDF")
        self.assertEqual(len(audio), 25 * (3840 + 24))
        self.assertEqual(json.loads(times.read_text())["summary"], dict(frames=25, mode="2232x1261 mirror"))
        with patch.dict(pc_sound.DELAYS, {"2232x1261 mirror": 35000}):
            for delay, expected in [(None, 35000), (0, 0)]:
                out = self.folder / f"{expected}.wav"
                self.assertEqual(pc_sound.align(times, wav, out, delay)["delay_us"], expected)

    def launch(self, mode, connected=False):
        home = self.folder / "recorder-root"
        home.mkdir()
        dev = home / "dev"
        dev.write_text('#!/bin/sh\n[ "$1 $2 $3 $4 $5 $6 $7" = "camera-lock run --owner control-panel '
                       '--purpose RAW recording from the panel --" ] || exit 4\nshift 7\n'
                       # Like the real lock: a parent that Ctrl+C would kill before the recorder is done.
                       'exec python3 -c "import subprocess, sys; sys.exit(subprocess.run(sys.argv[1:]).returncode)" "$@"\n')
        dev.chmod(0o755)
        script = home / "fake.py"
        if mode != "missing":
            script.write_text(SCRIPT)
        env = patch.dict(os.environ, FULL_RAW_SCRIPT=str(script), FULL_RAW_ROOT=str(home), TEST_TAKE=mode,
                         CAMERA_MCP_GRANT_KEY_FILE="unused", HOME=str(self.folder))
        env.start()
        self.addCleanup(env.stop)
        w = self.window("fake" if connected else "usb", "desk" if mode == "two" else "")
        if connected:
            w.connection.click()
            self.wait(lambda: w.session and not w.job)
            self.before = w.session
            w.routes.addItem("Test recorder", "full_raw")
        w.routes.setCurrentIndex(w.routes.findData("full_raw"))
        w.rec.click()
        return w

    def test_two_takes(self):
        w = self.launch("two", True)
        self.wait(lambda: "clip1.mp4" in w.history.toPlainText() and w.monitor.caption == "REC / PC")
        self.assertIsNone(w.session)
        self.assertIn("90.0 MB/s", w.status.text())
        self.assertIn("1 lost", w.status.text())
        for control in (w.backend, w.connection, w.routes, w.folder, w.browse, w.mic.combo):
            self.assertFalse(control.isEnabled())
        self.assertFalse(w.close())
        w.rec.click()
        w.record()
        self.wait(lambda: w.monitor.caption == "Converting…")
        self.assertFalse(w.close())
        self.wait(lambda: w.session and not w.job)
        self.assertIsNot(w.session, self.before)
        self.assertEqual((self.folder / "signals").read_text(), "I")
        for text in ("clip2.mp4", "low level", "picture warning", "take.wav"):
            self.assertIn(text, w.history.toPlainText())
        self.assertNotIn("ignore this", w.history.toPlainText())

    def test_stop_waiting(self):
        w = self.launch("wait")
        self.wait(lambda: w.monitor.caption.startswith("Ready ·"))
        w.rec.click()
        self.wait(lambda: not w.full_raw)
        self.assertIsNone(w.session)
        self.assertTrue(w.connection.isEnabled())
        self.assertEqual((self.folder / "signals").read_text(), "I")

    def failed(self, mode, why):
        w = self.launch(mode)
        self.wait(lambda: not w.full_raw)
        self.assertIn(why, w.history.toPlainText())
        self.assertNotIn("old message", w.history.toPlainText())
        self.assertTrue(w.rec.isEnabled())

    def test_reserved(self):
        self.failed("busy", "reserved by another panel")

    def test_crash(self):
        self.failed("crash", "disk failure")

    def test_error(self):
        self.failed("error", "no video")
        self.assertIn("no sound", self.w.history.toPlainText())

    def test_missing(self):
        self.failed("missing", "missing")
