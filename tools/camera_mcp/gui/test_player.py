"""Offscreen playback and live preview. No camera or sound server."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from types import SimpleNamespace
from unittest.mock import patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
import numpy as np
from PySide6.QtCore import QEvent, QObject, QSettings, Qt, QPoint
from PySide6.QtGui import QImage
from PySide6.QtTest import QTest
from PySide6.QtWidgets import QApplication

import pc_sound
from .full_raw import FullRaw
from .main_window import MainWindow
from .player import Player
from .rawusb_session import RawUsbSession, SharedPTP
from .settings import Controller
from .test_pc_sound_panel import MIC, MONITOR, Stream
from .usb_movies import MovieLink

Speaker = pc_sound.Speaker


class Output:
    """A 60 ms buffer, consumed at 48 kHz."""
    def __init__(self):
        self.data = bytearray()
        self.start = None
        self.flushed = self.closed = False

    def write(self, data):
        if self.start is None:
            self.start = time.monotonic()
        self.data.extend(data)
        time.sleep(max(0, self.latency_us() / 1e6 - .06))

    def latency_us(self):
        elapsed = time.monotonic() - self.start if self.start else 0
        return max(0, len(self.data) / 192000 - elapsed) * 1e6

    def flush(self):
        self.flushed = True
        self.data.clear()
        self.start = None

    def close(self):
        self.closed = True


def clip(path, fps, sound=False, extra=()):
    # Each 25 fps picture is six grey levels brighter. A click at 400 ms.
    source = f"nullsrc=s=160x90:r={fps}:d=1.2,geq=lum='16+N*6':cb=128:cr=128"
    args = ["ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i", source]
    if sound:
        args += ["-f", "lavfi", "-i", r"aevalsrc=if(eq(n\,19200)\,1\,0):s=48000:d=1.2", "-c:a", "pcm_s16le"]
    subprocess.run([*args, "-threads", "2", "-c:v", "ffv1", *extra, str(path)], check=True)


class Playback(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.folder = Path(tmp.name)
        cls.movie = cls.folder / "clip.mkv"
        cls.fast = cls.folder / "fast.mkv"
        clip(cls.movie, 25, True)
        clip(cls.fast, "120000/1001")
        for form in (QSettings.NativeFormat, QSettings.IniFormat):
            QSettings.setPath(form, QSettings.UserScope, tmp.name)
        cls.app = QApplication.instance() or QApplication([])

    def setUp(self):
        self.out = Output()
        recorder = pc_sound.Recorder
        def meter(source, path):
            return recorder(source, path, open_stream=Stream())
        for mock in (patch.object(pc_sound, "sources", return_value=[MIC, MONITOR]),
                     patch.object(pc_sound, "Speaker", return_value=self.out),
                     patch.object(pc_sound, "Recorder", side_effect=meter)):
            mock.start()
            self.addCleanup(mock.stop)

    def wait(self, condition, seconds=3):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            self.app.processEvents()
            value = condition()
            if value:
                return value
            time.sleep(.002)
        self.fail("Timed out waiting for " + str(condition))

    def player(self, path=None, speaker=None):
        p = Player(path or self.movie, speaker or self.out)
        self.addCleanup(p.close)
        return p

    def frame(self, p):
        picture = self.wait(lambda: p.take() or p.error)
        self.assertFalse(p.error, p.error)
        return round(picture.pixelColor(10, 10).red() * 219 / 255 / 6)

    def test_sync(self):
        p = self.player()
        self.assertEqual(self.frame(p), 0)
        self.assertFalse(self.out.data)
        p.play()
        shown = []
        def check():
            picture = p.take()
            if picture:
                frame = round(picture.pixelColor(10, 10).red() * 219 / 255 / 6)
                played = len(self.out.data) / 192000 - self.out.latency_us() / 1e6
                self.assertLessEqual(abs(played - frame / 25), .04)
                shown.append(frame)
            return p.ended
        self.wait(check)
        self.assertGreater(len(shown), 20)
        self.assertEqual(shown[-1], 29)
        self.assertEqual(np.argmax(np.frombuffer(self.out.data, "<i2")[::2]), 19200)
        p.play()
        self.assertEqual(self.frame(p), 0)
        self.assertFalse(p.ended)

    def test_pause_seek_close(self):
        p = self.player()
        p.play()
        self.wait(lambda: p.position > .13)
        p.pause()
        at = p.position
        self.wait(lambda: self.out.flushed)
        self.assertEqual(p.position, at)
        p.seek(.81)
        self.assertEqual(self.frame(p), 20)
        self.assertFalse(self.out.data)
        p.play()
        self.wait(lambda: p.position > .9)
        children = p.current.children[:]
        start = time.monotonic()
        p.close()
        self.assertLess(time.monotonic() - start, 1)
        self.assertFalse(p.worker.is_alive())
        self.assertIsNone(p.current)
        self.assertTrue(all(c.poll() is not None for c in children))
        self.assertTrue(self.out.closed)

    def test_silent_fast(self):
        p = self.player(self.fast)
        self.wait(lambda: p.current and len(p.current.frames) == 8)
        self.assertLess(sum(pic.sizeInBytes() for _, pic in p.current.frames), 100_000_000)
        time.sleep(.06)
        self.assertEqual(len(p.current.frames), 8)
        self.assertAlmostEqual(p.fps, 119.88, places=2)
        self.assertFalse(p.has_audio)
        p.play()
        count = []
        def check():
            picture = p.take()
            if picture:
                count.append(picture.pixelColor(10, 10))
            return p.ended
        self.wait(check)
        self.assertTrue(25 <= len(count) <= 37, count)
        p.seek(p.duration)
        self.assertEqual(count[-1], self.wait(p.take).pixelColor(10, 10))
        self.assertFalse(self.out.data)

    def test_rates_and_shape(self):
        for rate in ("24000/1001", "174/5"):
            path = self.folder / (rate.replace("/", "_") + ".mkv")
            clip(path, rate, extra=("-vf", "setsar=2/1"))
            p = self.player(path)
            pic = self.wait(p.take)
            self.assertAlmostEqual(p.fps, 23.976 if rate.startswith("24") else 34.8, places=2)
            self.assertAlmostEqual(pic.width()/pic.height(), 32/9, delta=.1)
            p.close()

    def test_variable(self):
        path = self.folder / "variable.mkv"
        clip(path, 25, extra=("-vf", "select='lt(n,8)+not(mod(n,3))'", "-fps_mode", "vfr"))
        p = self.player(path)
        p.seek(.69)
        self.assertEqual(self.frame(p), 15)
        p.play()
        self.wait(lambda: p.ended)
        self.assertEqual(self.frame(p), 27)

    def test_rotation(self):
        path = self.folder / "portrait.mp4"
        base = self.folder / "base.mp4"
        subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-i", str(self.movie), "-an",
                        "-threads", "2", "-c:v", "mpeg4", str(base)], check=True)
        subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-display_rotation", "90", "-i", str(base),
                        "-c", "copy", str(path)], check=True)
        p = self.player(path)
        pic = self.wait(p.take)
        self.assertEqual((pic.width(), pic.height()), (90, 160))

    def test_stalled_output(self):
        popen = subprocess.Popen
        helpers = []
        def blocked(args, **kwargs):
            if "_play" in args:
                child = popen([sys.executable, "-B", "-c", "import time; time.sleep(5)"], **kwargs)
                helpers.append(child)
                return child
            return popen(args, **kwargs)
        with patch.object(subprocess, "Popen", blocked):
            p = self.player(speaker=Speaker)
            p.play()
            self.wait(lambda: helpers)
            self.wait(lambda: p.note and p.position > .05)
            self.assertIsNotNone(helpers[0].poll())
            p.close()
            p = self.player(speaker=Speaker)
            p.play()
            self.wait(lambda: len(helpers) == 2)
            start = time.monotonic()
            p.close()
            self.assertLess(time.monotonic() - start, 1)
            self.assertIsNotNone(helpers[1].poll())

    def test_bad(self):
        path = self.folder / "broken.mp4"
        path.write_bytes(b"broken")
        self.assertTrue(self.wait(lambda p=self.player(path): p.error))
        popen = subprocess.Popen
        def missing(args, **kwargs):
            if args[0] == "ffmpeg":
                raise FileNotFoundError(2, "Missing", "ffmpeg")
            return popen(args, **kwargs)
        with patch.object(subprocess, "Popen", missing):
            p = self.player()
            self.assertIn("ffmpeg", self.wait(lambda: p.error))

    def test_dead_server(self):
        def broken():
            raise OSError("No server")
        p = self.player(speaker=broken)
        p.play()
        self.wait(lambda: p.position > .15)
        self.assertIn("No server", p.note)
        self.assertFalse(p.error)

    def window(self, backend="fake"):
        prefs = QSettings("MagicLantern", "5D4 Console")
        prefs.clear()
        prefs.setValue("folder", str(self.folder))
        w = MainWindow(backend, "control", software=True)
        self.addCleanup(w.close)
        w.show()
        return w

    def test_bar(self):
        w = self.window()
        b = w.playback
        self.assertTrue(b.isHidden())
        with patch("gui.player_bar.QFileDialog.getOpenFileName", return_value=(str(self.movie), "")):
            b.button.click()
        self.wait(lambda: w.monitor.image)
        self.assertEqual(w.source.text(), "PLAYBACK")
        self.assertIn("clip.mkv · 160 × 90 · 25 fps", w.resolution.text())
        self.assertTrue(b.isVisible())
        self.assertFalse(b.player.playing)
        b.volume.setValue(42)
        self.assertEqual(w.prefs.value("volume", type=int), 42)
        QTest.mouseClick(b.slider, Qt.LeftButton, pos=QPoint(b.slider.width()//2, 5))
        self.assertAlmostEqual(b.player.position, .6, delta=.01)
        QTest.keyClick(w.monitor, Qt.Key_Left)
        self.assertEqual(b.player.position, 0)
        QTest.keyClick(w.monitor, Qt.Key_Space)
        self.wait(lambda: b.player.position > .1)
        b.play.click()
        self.assertFalse(b.player.playing)
        b.stop.click()
        self.assertTrue(b.isHidden())
        b.saved(self.movie)
        self.assertEqual(b.button.text(), "Play last take")
        self.assertEqual(b.button.menu().actions()[0].text(), "Open another…")
        b.button.click()
        self.assertTrue(b.player)
        w.submit("Test", lambda: None)
        self.assertFalse(b.player)
        self.assertFalse(b.button.isEnabled())
        self.wait(lambda: not w.job)

    def test_movie_and_preview(self):
        w = self.window()
        w.link = MovieLink(None, lambda: str(self.folder))
        w.link.done.append(self.movie)
        w.watch_movies(time.monotonic())
        self.assertEqual(w.playback.last, self.movie)
        w.live = True
        w.playback.button.click()
        self.assertFalse(w.live)
        self.assertTrue(w.playback.player)
        w.toggle_preview()
        self.assertFalse(w.playback.player)
        w.pause()
        w.link.recording = True
        w.watch_movies(time.monotonic())
        self.assertFalse(w.playback.button.isEnabled())
        w.link.recording = False
        w.watch_movies(time.monotonic())

    def test_listen(self):
        w = self.window()
        m = w.mic
        self.wait(lambda: not m.listing)
        self.assertFalse(m.listen.isEnabled())
        m.combo.setCurrentIndex(1)
        self.wait(lambda: m.meter)
        m.listen.click()
        self.wait(lambda: self.out.data)
        self.assertTrue(m.meter.samples)
        with patch.object(self.out, "latency_us", return_value=220_000):
            self.wait(lambda: self.out.flushed)
        m.combo.setCurrentIndex(2)
        self.wait(lambda: m.meter and self.out.closed)
        self.assertFalse(m.listen.isChecked())
        m.listen.click()
        self.assertFalse(m.listen.isChecked())
        self.assertIn("feedback", w.status.text())

    def test_fallback(self):
        w = self.window("usb")
        self.assertTrue(w.fast.isChecked())
        with patch("gui.main_window.SharedPTP", side_effect=RuntimeError("No webcam")):
            w.session = Controller("fake", "control", None, None)
            w.session.tx = None
            w.toggle_preview()
            self.wait(lambda: not w.job)
            self.assertIn("No webcam", w.history.toPlainText())
            self.assertTrue(w.live)
            self.assertFalse(w.fast_session)
            w.pause()
            w.session = None

    def test_refused_pictures(self):
        w = self.window("usb")
        w.session = Controller("fake", "control", None, None)
        w.session.tx = None
        calls = []
        refuse = lambda n: n % 3
        def frame(session):
            calls.append(session)
            if session is not w.session and refuse(len(calls)):
                raise RuntimeError("preview refused")
            return QImage(32, 16, QImage.Format_RGB888), None
        with patch("gui.main_window.SharedPTP"), patch.object(RawUsbSession, "set_mode"), patch.object(w, "frame", frame):
            w.toggle_preview()
            self.wait(lambda: len(calls) > 20)
            self.assertTrue(w.fast_session)
            self.assertNotIn("unavailable", w.history.toPlainText())
            refuse = lambda n: True
            self.wait(lambda: not w.fast_session)
            self.assertTrue(w.live)
            self.assertIn("Using normal preview", w.history.toPlainText())
            w.pause()
            self.wait(lambda: not w.preview_job)
            w.session = None

    def test_control_waits_for_the_wire(self):
        tx = SimpleNamespace(wire=threading.Lock(), broken=False, tid=0, ep_in=None, ep_out=None)
        s = RawUsbSession()
        s.ptp = SharedPTP(tx)
        with patch("gui.rawusb_session.bridge.exchange", return_value=(0x2001, b"")) as sent:
            with tx.wire:
                job = threading.Thread(target=s._request, args=(1,))
                job.start()
                time.sleep(.1)
                self.assertFalse(tx.broken or sent.called)
            job.join(2)
            self.assertTrue(sent.called)

    def test_fast_rate(self):
        w = self.window("usb")
        w.session = Controller("fake", "control", None, None)
        w.session.tx = None
        health = []
        def read(*args):
            health.append(time.monotonic())
            return dict(cards=[])
        def frame(session):
            time.sleep(.025)
            return QImage(32, 16, QImage.Format_RGB888), None
        with patch("gui.main_window.SharedPTP"), patch.object(RawUsbSession, "set_mode"), \
                patch.object(w, "frame", frame), patch("gui.main_window.metrics.read", read):
            w.next_health = time.monotonic() + .3
            w.toggle_preview()
            self.wait(lambda: w.monitor.image)
            start = time.monotonic()
            shown = [w.monitor.image]
            class Paints(QObject):
                def eventFilter(self, obj, event):
                    if event.type() == QEvent.Paint and shown[-1] is not obj.image:
                        shown.append(obj.image)
                    return False
            paints = Paints()
            w.monitor.installEventFilter(paints)
            self.wait(lambda: time.monotonic() - start >= 1.2)
            w.monitor.removeEventFilter(paints)
            fps = (len(shown) - 1) / (time.monotonic() - start)
            self.assertGreaterEqual(fps, 25)
            self.assertLessEqual(fps, 30.5)
            self.assertTrue(health and health[0] - start < 1)
            w.pause()
            w.session = None

    def test_raw(self):
        w = self.window()
        script = self.folder / "recorder.py"
        script.write_text("# --preview")
        dev = self.folder / "dev"
        dev.write_text("#!/bin/sh\nexit 1\n")
        dev.chmod(0o700)
        with patch.dict(os.environ, FULL_RAW_SCRIPT=str(script), FULL_RAW_ROOT=str(self.folder)):
            r = FullRaw(str(self.folder), None)
        self.assertTrue(r.supported)
        with patch.object(r, "read"), patch.object(subprocess, "Popen") as launch:
            r.start()
        self.addCleanup(r.cleanup)
        self.assertEqual(launch.call_args.args[0][-2:], ["--preview", str(r.preview)])
        self.assertEqual(r.preview.parent.stat().st_mode & 0o777, 0o700)
        r.update(w, "ready", {})
        r.update(w, "waiting", dict(free_bytes=3e9))
        self.assertEqual(w.free.text(), "3.0 GB free")
        self.assertTrue(w.monitor.caption.startswith("Ready"))
        r.update(w, "recording", dict(mb_s=50, free_bytes=2e9))
        part = r.preview.with_suffix(".part")
        part.write_bytes(b"P6\n960 540\n255\n" + b"\xff\0\0" * (960*540))
        part.replace(r.preview)
        start = time.monotonic()
        r.tick(w)
        self.assertLess(time.monotonic() - start, .01)
        self.assertEqual(w.monitor.image.pixelColor(0, 0).red(), 255)
        self.assertTrue(w.monitor.overlay)
        r.preview.write_bytes(b"bad")
        r.tick(w)
        self.assertEqual(w.monitor.image.width(), 960)
        r.update(w, "done", dict(video=self.movie.name))
        self.assertEqual(w.playback.last, self.movie)
        r.update(w, "ready", {})
        self.assertFalse(r.finished_video)
        self.assertFalse(w.playback.player)
        r.update(w, "done", dict(video=self.movie.name))
        w.full_raw, w.reconnect = r, False
        r.events.append(("exit", 0))
        self.wait(lambda: not w.full_raw)
        self.assertFalse(r.preview.parent.exists())
        self.wait(lambda: w.monitor.image)
        self.assertFalse(w.playback.player.playing)
