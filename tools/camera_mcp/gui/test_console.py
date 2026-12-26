"""Offline Qt smoke tests and protocol fixtures. No USB device needed."""
import os
import sys
import tempfile
import time
import unittest
import subprocess
import threading
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
from PySide6.QtWidgets import QApplication
from .main_window import MainWindow
from .preview import uyvy_to_qimage
from .recorder import Take, stream, RawUsbSession, SharedPTP, RESERVE
from .session import CameraSession
from .settings import SHUTTER, APERTURE, ISO

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "modules/usbplus/tests"))
import mirror as replay
import stream_ingest as fixture


class TestConsole(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.app = QApplication.instance() or QApplication([])

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = tmp.name

    def test_exposure(self):
        self.assertEqual((ISO["100"], SHUTTER["1/50"], APERTURE["ƒ/2.8"]), (72,101,32))

    def test_pitch(self):
        img = uyvy_to_qimage(bytes([128,16,128,235,1,2]*2), 2,2,6)
        self.assertEqual(img.pixelColor(0,1).red(), 0)
        self.assertEqual(img.pixelColor(1,1).blue(), 255)
        with self.assertRaises(ValueError):
            uyvy_to_qimage(bytes(10), 2,2,6)

    def test_disk_and_hash(self):
        t = Take(self.folder, simulate=True)
        with patch("gui.recorder.shutil.disk_usage", return_value=SimpleNamespace(free=RESERVE-1)):
            with self.assertRaises(RuntimeError):
                t.run(None, 1)
        self.assertFalse(t.path.exists())
        self.assertEqual(t.run(None, 3)["verified_frames"], 3)
        with self.assertRaises(FileExistsError):
            t.run(None, 3)
        output = t.path.with_suffix(".MLV")
        self.assertEqual(stream.export_mlv(t.path, output)["verified_frames"], 3)
        with t.path.open("r+b") as f:
            f.write(b"bad")
        with self.assertRaises(ValueError):
            stream.verify(t.path)

    def test_window(self):
        w = MainWindow("fake", "control")
        self.addCleanup(w.close)
        w.show()
        def wait(condition):
            deadline = time.monotonic()+8
            while not condition() and time.monotonic()<deadline:
                self.app.processEvents()
                time.sleep(.005)
            self.assertTrue(condition(), w.history.toPlainText())
        def idle():
            wait(lambda: not w.job)
        def check_toolbar():
            controls = [w.badge, w.backend, w.profile, w.connection, w.refresh]
            for width in (960, 1024, 1280, 1500):
                w.resize(width, 810)
                self.app.processEvents()
                for a, b in zip(controls, controls[1:]):
                    self.assertGreaterEqual(b.x() - a.geometry().right(), 8)
                for widget in controls:
                    title = widget.currentText() if hasattr(widget, "currentText") else widget.text()
                    self.assertGreaterEqual(widget.width(), widget.fontMetrics().horizontalAdvance(title)+20)
        check_toolbar()
        self.assertEqual(w.routes.currentData(), "usb_only")
        w.connection.click()
        idle()
        check_toolbar()
        self.assertTrue(w.session)
        self.assertEqual(w.fields["aperture"].currentText(), "ƒ/4.0")
        w.call("canon_settings_set", key="iso", value=400)
        idle()
        w.refresh.click()
        idle()
        self.assertEqual(w.fields["iso"].currentText(), "400")
        b = w.browser
        b.load()
        idle()
        self.assertGreater(len(b.rows), 16)
        b.query.setText("sound")
        b.read.click()
        idle()
        self.assertEqual(b.editor.text(), "1")
        b.editor.setText("2")
        b.apply.click()
        idle()
        self.assertIn("Observed   2", b.note.text())
        b.query.setText("post deflicker")
        b.read.click()
        idle()
        self.assertEqual(b.choice.currentText(), "OFF")
        b.choice.setCurrentIndex(b.choice.findText("ON"))
        b.apply.click()
        idle()
        self.assertIn("Observed   ON", b.note.text())
        b.query.setText("format card")
        self.assertIn("starts an action", b.note.text())
        b.source.setCurrentText("Canon")
        b.load()
        idle()
        self.assertEqual(len(b.rows), 24)
        self.assertTrue(all(r["writable"] for r in b.rows))
        for key, val in [("movie_audio", "off"), ("exposure_compensation", "-5"),
                         ("drive", "19"), ("af_mode", "1"), ("metering", "4"),
                         ("exposure_simulation", "3"), ("picture_style", "Neutral"),
                         ("picture_style_sharpness", "5"), ("picture_style_contrast", "-2"),
                         ("picture_style_saturation", "3"), ("picture_style_color_tone", "-1"),
                         ("clock", "2028-02-29T20:22:36")]:
            if key in ("movie_audio", "picture_style"):
                time.sleep(1.01)  # separate bursts under the 40 RPC/s limit
            if key in ("movie_audio", "exposure_compensation"):
                w.call("camera_mode_set", mode="video" if key == "movie_audio" else "photo")
                idle()
            b.query.setText(key)
            b.items.setCurrentIndex(next(i for i in range(b.items.count())
                                         if b.items.itemData(i)["key"] == key))
            b.read.click()
            idle()
            if key == "clock":
                b.editor.setText(val)
            else:
                b.choice.setCurrentIndex(b.choice.findData(val))
            self.assertTrue(b.apply.isEnabled(), key)
            b.apply.click()
            idle()
            self.assertIn("Observed   " + val, b.note.text(), key)
        b.query.setText("kelvin")
        b.read.click()
        idle()
        b.editor.setText("5600")
        b.apply.click()
        idle()
        self.assertIn("Observed   5600", b.note.text())
        b.source.setCurrentText("ML config")
        b.load()
        idle()
        self.assertTrue(b.rows)
        w.photo.click()
        idle()
        self.assertIn("succeeded", w.history.toPlainText())
        w.call("camera_mode_set", mode="video")
        idle()
        w.call("liveview_enable")
        idle()
        w.preview.click()
        wait(lambda: w.monitor.image is not None)
        w.folder.setText(self.folder)
        w.rec.click()
        wait(lambda: w.started > 0)
        self.assertFalse(w.connection.isEnabled())
        self.assertFalse(w.close())
        w.rec.click()
        idle()
        self.assertIn("estimated skips", w.status.text())
        w.routes.setCurrentIndex(w.routes.findData("canon"))
        w.rec.click()
        idle()
        self.assertTrue(w.card_id, w.status.text())
        w.rec.click()
        idle()
        self.assertFalse(w.card_id)
        w.connection.click()
        idle()
        self.assertIsNone(w.session)
        for i in (0,1,2):
            w.backend.setCurrentIndex(i)
            self.app.processEvents()
            self.assertGreater(w.routes.count(), 0)

    def test_shared_ptp(self):
        tx = SimpleNamespace(tid=21, broken=False, _rx=b"", ep_in=None, ep_out=None,
                             wire=threading.Lock())
        p = SharedPTP(tx)
        import struct
        p.out = SimpleNamespace(write=lambda data,timeout: len(data))
        p.inp = SimpleNamespace(read=lambda n,timeout: struct.pack("<IHHII",16,3,0x2001,22,stream.STOP))
        p.call(stream.OP, stream.STOP)
        self.assertEqual(tx.tid, 22)
        self.assertEqual(p.last_params, (stream.STOP,))
        with self.assertRaises(RuntimeError):
            p.call(stream.OP, stream.STOP)
        self.assertTrue(tx.broken)

    def test_usb_only_arm(self):
        from .simulated import fixture as samples
        with subprocess.Popen(["bash", str(replay.bridge.here/"arm_bridge.sh")],
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
            try:
                p = replay.Session(proc)
                self.assertNotEqual(p.call(replay.m.OP, replay.m.USB_ONLY)[0], replay.m.OK)
                for fault in (2, 3, 4, 7, 10, 13, 19, 20):
                    p.emit(fault, source=5)
                    self.assertNotEqual(p.call(replay.m.OP, replay.m.USB_ONLY)[0], replay.m.OK)
                p.emit(0, source=5)  # idle movie Live View, parked recorder
                t = Take(self.folder, usb_only=True)
                s = RawUsbSession()
                s.ptp = p
                expected_pcm = bytearray()
                def events():
                    for n, block in enumerate(samples()):
                        if n and not n % 2:
                            pcm = bytes([n, 0]) * 1920
                            block = block[:24] + pcm
                            expected_pcm.extend(pcm)
                        if n == 50:
                            t.stop.set()
                        yield (1 if not n else 2 if n % 2 else 3), block, 2
                    yield 4, b"", 2
                p.events = events()
                r = t.run(s)
                self.assertNotIn("warning", r)
                self.assertEqual((r["width"], r["height"], r["frames"], r["audio_samples"],
                                  r["audio_end_minus_video_us"]), (2232,1261,25,48000,0))
                self.assertEqual((t.decoded[0].width(), t.decoded[0].height()), (1116,630))
                verified = replay.m.ingest.checked_take(t.path, True, t.decoder)
                self.assertEqual(verified["frames"],25)
                pcm = b"".join(data[24:] for kind, data in replay.records(t.path.read_bytes()) if kind == 3)
                self.assertEqual(pcm, expected_pcm)
                self.assertEqual(p.last_params, (replay.m.STOP,))
            finally:
                proc.stdin.close()
            self.assertEqual(proc.wait(), 0)

    def test_usb_only_reports_a_take_ended_by_the_camera(self):
        from .simulated import MirrorSource
        t = Take(self.folder, usb_only=True)
        self.assertIn("camera ended", t.mirror_take(MirrorSource(t.stop))["warning"])

    def test_usb_only_renews_the_lease(self):
        # The simulator has no USB endpoints to share.
        for fails in (False, True):
            s = CameraSession(backend="fake")
            s.connect()
            old = s.hello
            t = Take(self.folder, usb_only=True)
            def take(transport):
                self.assertIs(s.hello, old)
                if fails:
                    raise RuntimeError("recorder error")
                return {}
            t.mirror_take = take
            with patch("gui.recorder.SharedPTP"):
                if fails:
                    self.assertRaisesRegex(RuntimeError, "recorder error", t.run, s)
                else:
                    t.run(s)
            self.assertIsNot(s.hello, old)
            self.assertTrue(s.call_tool("camera_state")["ok"])
            s.close()

    def test_usb_only_rejects_fallback(self):
        from .simulated import MirrorSource, fixture as samples
        for reason in ("legacy", "wrong raster", "missing audio", "short audio"):
            with self.subTest(reason=reason), tempfile.TemporaryDirectory() as tmp:
                t = Take(tmp, usb_only=True)
                source = MirrorSource(t.stop)
                original = source.call
                calls = []
                def call(op, page):
                    calls.append(page)
                    result = original(op, page)
                    if page == replay.m.USB_ONLY and reason == "legacy":
                        source.last_params = (replay.m.ARM, 3, replay.m.CAP)
                    return result
                source.call = call
                blocks = samples()
                header, video, audio = next(blocks), next(blocks), next(blocks)
                if reason == "wrong raster":
                    header = header[:68] + bytes(2) + header[70:]
                if reason == "short audio":
                    audio = audio[:4] + (len(audio)-200).to_bytes(4,"little") + audio[8:-200]
                source.blocks = iter([header, video] + ([] if reason=="missing audio" else [audio]))
                with self.assertRaises((RuntimeError, ValueError)):
                    t.mirror_take(source)
                self.assertEqual(calls[0], replay.m.USB_ONLY)
                self.assertEqual(calls[-1], replay.m.STOP)
                self.assertNotIn(replay.m.ARM, calls)
                self.assertFalse(t.path.exists())

    def test_extended_arm(self):
        with subprocess.Popen(["bash", str(replay.bridge.here/"arm_bridge.sh")],
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
            try:
                p = replay.Session(proc)
                self.assertEqual(p.call(replay.m.OP, replay.bridge.control.BASE+18)[0], replay.m.OK)
                p.emit(0)
                with patch.object(fixture, "W", 2232), patch.object(fixture, "H", 1261):
                    p.events = iter(replay.records(fixture.piece()))
                s = RawUsbSession()
                s.ptp = p
                s.set_mode = lambda mode: dict(movie_mode=True, live_view=True, streaming=0, mounted=0,
                    recording=0, recording_custom=0, resolution_code=0, fps_code=25)
                t = Take(self.folder, True)
                r = t.run(s)
                self.assertEqual((r["width"], r["height"], r["frames"], r["audio_samples"]),
                                 (2232,1261,1,1920))
                self.assertFalse(t.monitor_error, t.monitor_error)
                self.assertEqual((t.decoded[0].width(), t.decoded[0].height()), (1116,630))
                self.assertTrue(t.path.exists())
            finally:
                proc.stdin.close()
            self.assertEqual(proc.wait(), 0)

    def test_managed_mirror(self):
        t = Take(self.folder, True)
        calls = []
        class Card:
            def invoke(self, name, **args):
                calls.append((name, args))
                return {"recording_id":"rec-1"}

            def call_tool(self, name, args):
                calls.append((name, args))
                return {"ok": True}
        t.card = Card()
        def writer(transport, path, event, progress, poll):
            poll()
            t.stop.set()
            for _ in range(100):
                poll()
                if len(calls) == 2:
                    break
                time.sleep(.002)
            self.assertFalse(event.is_set())
            return {"frames": 1}
        with patch("gui.recorder.mirror.capture", writer):
            self.assertTrue(t.mirror_take(None)["card_stop"]["ok"])
        self.assertEqual(calls, [("video_start", {"backend":"ml_raw"}),
                                 ("video_stop", {"recording_id":"rec-1"})])

    def test_failed_arm_never_starts_card(self):
        t = Take(self.folder, True)
        t.card = SimpleNamespace()
        with patch("gui.recorder.mirror.capture", side_effect=RuntimeError("arm rejected")):
            with self.assertRaisesRegex(RuntimeError, "arm rejected"):
                t.mirror_take(None)
