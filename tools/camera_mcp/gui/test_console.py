"""Offline Qt smoke tests and protocol fixtures. No USB device needed."""
import os
import struct
import sys
import tempfile
import time
import unittest
import subprocess
import threading
import numpy as np
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
from PySide6.QtCore import QEvent, QPointF, QSettings, Qt
from PySide6.QtGui import QImage, QKeyEvent, QMouseEvent
from PySide6.QtWidgets import QApplication, QPushButton, QTreeWidgetItem
from . import canon_remote, formats, main_window, metrics, ml_menu
from .camera_menu import ML_TAB, MENUS, CameraMenu, layout
from .main_window import MainWindow
from .ml_menu import CANON_ITEM
from .preview import uyvy_to_qimage
from .recorder import Take, stream, RawUsbSession, SharedPTP, RESERVE
from .session import CameraSession, SharedUsb
from camera_mcp.transport import UsbTransport
from .scopes import SoundMeter, display_scope, raw_scope, FLOOR
from .usb_setup import UsbSetup, idle_state
from .settings import Controller, SHUTTER, APERTURE, ISO

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "modules/usbplus/tests"))
import mirror as replay
import stream_ingest as fixture


class CanonBody:
    """Canon's PTP side of a body: properties, events and one picture."""
    def __init__(self):
        self.wire = threading.Lock()
        self.picture = bytes(range(256)) * 9000      # more than two parts
        self.props = {canon_remote.DESTINATION: 2, canon_remote.AE_MODE: 1}
        self.events = [self.event(canon_remote.CHANGED, *p) for p in self.props.items()] + [
            self.event(canon_remote.CHOICES, canon_remote.AE_MODE, 3, 2, 1, 2)]
        self.done, self.silent, self.pressed, self.open, self.fail = [], False, [], [], 0
        self.broken = False
        self.largest = 1 << 30

    def job(self):
        return 0x20 if self.open else 0

    @staticmethod
    def event(kind, *words, tail=b""):
        body = struct.pack(f"<{len(words)}I", *words) + tail
        return struct.pack("<II", 8 + len(body), kind) + body

    def _command(self, code, params, data_out=None, expect_in=False, bulk=0):
        if code == canon_remote.SET:
            _, prop, value = struct.unpack("<III", data_out)
            self.props[prop] = value
            self.events.append(self.event(canon_remote.CHANGED, prop, value))
        elif code == canon_remote.EVENTS:
            data, self.events = b"".join(self.events) + struct.pack("<II", 8, 0), []
            return 0x2001, data
        elif code == canon_remote.RELEASE_ON:
            self.pressed.append(tuple(params))
        elif code == canon_remote.RELEASE_OFF and params == [canon_remote.HALF]:
            assert self.pressed == [(1, 1), (2, 1)]
            self.pressed.clear()
        elif code == canon_remote.RELEASE_OFF and not self.silent:
            assert self.props[canon_remote.DESTINATION] == canon_remote.TO_PC
            self.shot(77)
        elif code == canon_remote.PART:
            _, at, size = params
            if size > self.largest:
                return 0x2019, b""
            if at and self.fail:
                self.fail -= 1
                return 0x2019, b""
            return 0x2001, self.picture[at:at + size]
        elif code == canon_remote.COMPLETE:
            self.done.append(params[0])
            self.open.remove(params[0])
        return 0x2001, b""

    def shot(self, handle):
        self.open.append(handle)
        self.events.append(self.event(canon_remote.TRANSFER, handle, 0, 0, len(self.picture), 0, tail=b"IMGL9801.CR2\0"))


class TestConsole(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Keep the operator's own console preferences out of the tests.
        cls.prefs = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.prefs.cleanup)
        for form in (QSettings.NativeFormat, QSettings.IniFormat):
            QSettings.setPath(form, QSettings.UserScope, cls.prefs.name)
        cls.app = QApplication.instance() or QApplication([])

    def setUp(self):
        for mock in (patch("pc_sound.sources", return_value=[]), patch("pc_sound.Recorder")):
            mock.start()
            self.addCleanup(mock.stop)
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = tmp.name
        QSettings("MagicLantern", "5D4 Console").setValue("folder", tmp.name)     # not the home folder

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
        for key, val, mode in [("movie_audio", "off", "video"), ("exposure_compensation", -5, "photo"),
                               ("drive", 19, None), ("af_mode", 1, None), ("metering", 4, None),
                               ("exposure_simulation", 3, None), ("picture_style", "Neutral", None),
                               ("picture_style_sharpness", 5, None), ("picture_style_contrast", -2, None),
                               ("picture_style_saturation", 3, None), ("picture_style_color_tone", -1, None),
                               ("wb_kelvin", 5600, None)]:
            if mode:
                w.call("camera_mode_set", mode=mode)
                idle()
            field = w.fields[key]
            if hasattr(field, "findData"):
                field.setCurrentIndex(field.findData(val))
                field.activated.emit(field.currentIndex())      # a pick is enough, no Set button
            else:
                field.setValue(val)
                w.call("canon_settings_set", key=key, value=val)
            idle()
            self.assertIn(f"confirmed {val}", w.history.toPlainText().splitlines()[-1], key)
            self.assertEqual(field.currentData() if hasattr(field, "findData") else field.value(), val)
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

    def window(self, mode="control"):
        w = MainWindow("fake", mode)
        self.addCleanup(w.close)
        w.show()
        w.folder.setText(self.folder)
        w.connection.click()
        self.finish(w)
        return w

    def finish(self, w, until=None):
        deadline = time.monotonic() + 12
        while (w.job or until and not until()) and time.monotonic() < deadline:
            self.app.processEvents()
            time.sleep(.005)
        self.assertFalse(w.job, w.history.toPlainText())
        self.assertTrue(not until or until(), w.history.toPlainText())

    def test_every_button_explains_itself(self):
        w = self.window("debug-ram")
        w.menus.tree.expandAll()
        for backend in ("fake", "rawusb"):
            if backend == "rawusb":
                w.connection.click()
                self.finish(w)
                w.backend.setCurrentIndex(w.backend.findData(backend))
            for b in w.findChildren(QPushButton):
                self.assertTrue(b.toolTip().strip(), b.text())

    def test_access_follows_the_mode(self):
        w = self.window("read-only")
        iso, memory = w.fields["iso"], w.tabs.count() - 1
        restart = next(b for b in w.findChildren(QPushButton) if b.text() == "Restart camera…")
        def look():
            return iso.isEnabled(), restart.isEnabled(), w.tabs.isTabVisible(memory)
        self.assertEqual(look(), (False, False, False))
        self.assertIn("Needs Control access", iso.toolTip())
        self.assertIn("Needs Reset access", restart.toolTip())
        session = w.session
        for mode, seen in (("control", (True, False, False)), ("destructive", (True, True, False)),
                           ("debug-ram", (True, True, True)), ("read-only", (False, False, False))):
            w.profile.setCurrentIndex(w.profile.findData(mode))
            self.assertEqual(look(), seen, mode)
            self.assertEqual(w.session.profile, mode)
        self.assertIs(w.session, session)       # no reconnect
        self.assertNotIn("Control access", w.fields["movie_servo_af"].tip)
        w.profile.setCurrentIndex(w.profile.findData("debug-ram"))
        w.read_cap("MAINT")
        w.configure()
        read = next(b for b in w.findChildren(QPushButton) if b.text() == "Read block")
        self.assertFalse(read.isEnabled())
        self.assertIn("set MCP USB writes to RAM", read.toolTip())
        self.assertIn("set MCP USB writes to RAM", w.memory.limit.text())
        w.read_cap("RAM")
        w.configure()
        self.assertTrue(read.isEnabled())

    def test_memory(self):
        w = self.window("debug-ram")
        m = w.memory
        m.address.setText("0x4000")
        m.read()
        self.finish(w)
        self.assertTrue(m.view.toPlainText().startswith("00004000  "), m.view.toPlainText())
        m.address.setText("0x100")
        m.read()
        self.finish(w)
        self.assertIn("runs from 0x4000", w.status.text())
        time.sleep(1)
        m.allocate()
        self.finish(w)
        self.assertEqual(m.block.count(), 1)
        m.offset.setText("0x10")
        m.data.setText("DE AD be ef")
        m.write()
        self.finish(w)
        self.assertTrue(m.view.toPlainText().startswith("00000010  de ad be ef 00"), m.view.toPlainText())
        for bad in ("DE A", "zz", ""):
            m.data.setText(bad)
            m.write()
            self.assertFalse(w.job)
        time.sleep(1)
        m.zero()
        self.finish(w)
        m.read_own()
        self.finish(w)
        self.assertTrue(m.view.toPlainText().startswith("00000010  00 00"))
        m.free()
        self.finish(w)
        self.assertEqual(m.block.count(), 0)
        m.tasks()
        self.finish(w)
        self.assertIn("mcpusb", m.view.toPlainText())

    def test_ml_menu(self):
        w = self.window()
        tree = w.menus
        self.assertGreater(len(tree.rows), 16)
        tree.tree.expandAll()
        item = tree.leaf["Shoot", "Post Deflicker"]
        editor = tree.tree.itemWidget(item, 1)
        time.sleep(1)
        editor.setCurrentIndex(editor.findText("ON"))
        editor.activated.emit(editor.currentIndex())
        self.finish(w)
        self.assertEqual(w.session.invoke("ml_menu_get", menu="Shoot", entry="Post Deflicker")["value"], 1)
        # A refused value goes back to what the camera has.
        invoke = w.session.invoke
        def refuse(name, **args):
            if name == "ml_menu_set":
                raise RuntimeError("refused by the camera")
            return invoke(name, **args)
        w.session.invoke = refuse
        editor.setCurrentIndex(editor.findText("OFF"))
        editor.activated.emit(editor.currentIndex())
        self.finish(w)
        w.session.invoke = invoke
        self.assertEqual(editor.currentText(), "ON")
        self.assertIn("refused", w.status.text())
        spin = tree.tree.itemWidget(tree.leaf["Overlay", "Peak threshold"], 1)
        spin.setValue(20)
        self.finish(w)
        self.assertEqual(tree.value("Overlay", "Peak threshold"), 20)
        blocked = tree.leaf["Prefs", "Format card"]
        self.assertEqual(tree.tree.itemWidget(blocked, 1).text(), "Open")
        self.assertIn("tarts an action", tree.tree.itemWidget(blocked, 1).toolTip())
        tree.query.setText("post defl")
        self.assertIn("1 found", tree.note.text())
        self.assertFalse(item.isHidden())
        self.assertTrue(blocked.isHidden())
        # The camera's pages use other names for some entries. The search knows both.
        entry, name = next((k, v) for k, v in ml_menu.LABELS.items() if k in tree.leaf and v.casefold() not in k[1].casefold())
        tree.query.setText(name)
        self.assertFalse(tree.leaf[entry].isHidden())
        self.assertIn(name, tree.leaf[entry].toolTip(0))

    def test_every_canon_item_is_listed(self):
        w = self.window()
        tree = w.menus
        tree.tree.expandAll()
        rows = [i for i in tree.items() if i.data(0, CANON_ITEM)]
        self.assertEqual(len(rows), sum(len(p["rows"]) for p in MENUS["canon"] if p["tab"] is not None))
        for item in rows:
            self.assertIsNotNone(tree.tree.itemWidget(item, 1), item.text(0))
        iso = tree.canon_editors["iso"][0]
        time.sleep(1)
        iso.setCurrentIndex(iso.findText("400"))
        iso.activated.emit(iso.currentIndex())
        self.finish(w)
        self.assertEqual(w.fields["iso"].currentText(), "400")
        self.assertEqual({e.currentText() for e in tree.canon_editors["iso"]}, {"400"})
        tree.query.setText("color space")
        self.assertIn("1 found", tree.note.text())

    def test_camera_menu_on_the_picture(self):
        w = self.window()
        w.confirm = lambda message, run: run()
        item = next(i for i in w.menus.items() if i.text(0) == "Color space")
        w.menus.on_camera(item)
        self.assertEqual(w.mode(), "destructive")       # asked, and the user said yes
        self.finish(w, lambda: w.monitor.image is not None)
        state = w.session.paced("ui_state")
        self.assertEqual((state["menu"], state["tab"]), ("canon", 1))
        self.finish(w, lambda: w.monitor.image.pixelColor(10, 460) != w.monitor.image.pixelColor(10, 200))
        self.assertTrue(w.keypad.isVisibleTo(w))
        before = w.monitor.image
        size = before.size().scaled(w.monitor.size(), Qt.KeepAspectRatio)
        at = QPointF((w.monitor.width() - size.width()) / 2 + size.width() * .5,
                     (w.monitor.height() - size.height()) / 2 + size.height() * 146 / 480)
        self.app.sendEvent(w.monitor, QMouseEvent(QEvent.MouseButtonPress, at, at, Qt.LeftButton, Qt.LeftButton, Qt.NoModifier))
        self.finish(w, lambda: w.monitor.image.pixelColor(10, 146) == before.pixelColor(10, 460))
        self.app.sendEvent(w.monitor, QKeyEvent(QEvent.KeyPress, Qt.Key_Escape, Qt.NoModifier))
        self.finish(w, lambda: w.session.paced("ui_state")["menu"] == "none")
        w.menu_view.click()
        self.assertIsNone(w.mirror)
        self.assertFalse(w.keypad.isVisibleTo(w))

    def test_camera_menu_needs_a_yes(self):
        w = self.window()
        w.confirm = lambda message, run: None
        w.menus.on_camera(next(i for i in w.menus.items() if i.text(0) == "Format card" and i.data(0, CANON_ITEM)))
        self.assertIsNone(w.mirror)
        self.assertEqual(w.session.paced("ui_state")["menu"], "none")

    def test_raw_sizes_open_the_quality_list(self):
        w = self.window()
        asked = []
        w.open_item = lambda name, go, **_: asked.append((name, go))
        item = QTreeWidgetItem(["Resolution"])
        item.setData(0, Qt.UserRole, {"menu": "RAW video", "entry": "Resolution"})
        w.menus.on_camera(item)
        class Menu:
            canon = staticmethod(lambda page, i: (page["title"], page["rows"][i]["name"]))
        self.assertEqual([(name, go(Menu)) for name, go in asked],
                         [("Movie rec quality", ("SHOOT4: Movie", "Movie rec quality"))])

    def test_way_to_a_magic_lantern_entry(self):
        """A model of ML's pages in Canon's menu: the row is only marked when a page is drawn or INFO is pressed."""
        inside = {"FHD review": [f"Review {i}" for i in range(16)] + ["Preview EV"], "Histogram": ["Type", "Scaling"],
                  "RAW video": ["Resolution", "FHD review"]}
        rows = [{"menu": m, "entry": e, "value": 1} for p in MENUS["ml"] for m, e in p["items"] if e] + [
            {"menu": m, "entry": e, "value": 1} for m, names in inside.items() for e in names]
        ring = [p for g in MENUS["groups"][-4:] for p in layout(rows) if p["group"] == g]
        class Camera:
            menu, at, row, marked, inside, part, keys = "none", 0, 0, None, None, 0, 0
            def __init__(self):
                self.last = {}
            def rows(self):
                if not self.inside:
                    return ring[self.at]["rows"]
                return inside[self.inside][self.part * 7:self.part * 7 + 7]
            def draw(self):
                self.row = 0
                self.marked = self.rows()[0]
            def call(self, name, key=None, count=1, x=0, y=0, menu=None):
                if name == "ui_tap":
                    group = MENUS["groups"][x // 72]
                    self.at = self.last.get(group, next(i for i, p in enumerate(ring) if p["group"] == group))
                    self.inside = None
                    self.draw()
                for _ in range(count if name == "ui_key" else 0):
                    if key == "menu":
                        self.menu = "none" if self.menu == "canon" else "canon"
                    elif key == "dial_right" and self.inside:
                        self.part += 1
                        self.draw()
                    elif key in ("dial_right", "dial_left"):
                        self.at = (self.at + (1 if key == "dial_right" else -1)) % len(ring)
                        self.last[ring[self.at]["group"]] = self.at
                        self.keys += 1
                        self.draw()
                    elif key in ("wheel_down", "wheel_up"):
                        self.row = (self.row + (1 if key == "wheel_down" else -1)) % len(self.rows())
                    elif key == "info":
                        self.marked = self.rows()[self.row]
                    elif key == "q":
                        self.inside, self.part = self.rows()[self.row], 0
                        self.draw()
                    else:
                        raise AssertionError(key)       # SET would start or change something
                return {"menu": self.menu, "tab": 0x12, "row": {"menu": self.inside or "x", "entry": self.marked}}
        for chain in (["Overlay", "Histogram", "Scaling"], ["Debug", "Show tasks"],
                      ["Movie", "RAW video", "FHD review", "Preview EV"], ["Overlay", "Global Draw"]):
            camera = Camera()
            CameraMenu(camera.call, None, lambda seconds: None).magic(chain, rows)
            self.assertEqual(camera.rows()[camera.row], chain[-1])
        # The camera opens a group on the page last used. The one wanted can be before it.
        camera = Camera()
        for chain in (["RAW video", "Verify LJ92"], ["RAW video", "Spare memory"], ["RAW video", "Sound"]):
            CameraMenu(camera.call, None, lambda seconds: None).magic(chain, rows)
            self.assertEqual(camera.rows()[camera.row], chain[-1])
        self.assertLess(camera.keys, 12)
        with self.assertRaisesRegex(RuntimeError, "not on a page"):
            CameraMenu(Camera().call, None, lambda seconds: None).magic(["Nowhere", "Nothing"], rows)

    def test_way_past_canon_pages(self):
        """The first ML page after Canon's: the tab changes before the row does, and PLAY3 has the same tab as ML's pages."""
        rows = [{"menu": "Focus", "entry": e, "value": 1} for e in ("DOF Settings", "DotTune AFMA")]
        page = next(p["rows"] for p in layout(rows) if p["group"] == "AF")
        ring = [(14, None), (15, None), (ML_TAB, page), (16, None), (17, None), (ML_TAB, None), (19, None)]
        class Camera:
            menu, at, row, shown, soon, late, dials, closes = "none", 0, 0, "Old row", None, 0, 0, False
            def call(self, name, key=None, count=1, **_):
                if name == "ui_state":
                    if self.soon and not self.late:
                        self.shown, self.soon = self.soon, None
                    self.late = max(self.late - 1, 0)
                elif name == "ui_tap":
                    self.at = 0
                elif key == "menu":
                    self.menu = "none" if self.menu == "canon" else "canon"
                elif self.menu == "none":
                    self.dials += key != "info"
                elif key in ("dial_right", "dial_left"):
                    self.at, self.row = (self.at + (1 if key == "dial_right" else -1)) % len(ring), 0
                    if ring[self.at][1]:
                        self.soon, self.late = ring[self.at][1][0], 3
                elif key in ("wheel_down", "wheel_up") and ring[self.at][1]:
                    self.row += count if key == "wheel_down" else -count
                    self.menu = "none" if self.closes else "canon"
                elif key == "info" and ring[self.at][1]:
                    self.shown = ring[self.at][1][self.row]
                return {"menu": self.menu, "tab": ring[self.at][0], "row": {"menu": "x", "entry": self.shown}}
        camera = Camera()
        CameraMenu(camera.call, None, lambda seconds: None).magic(["Focus", "DotTune AFMA"], rows)
        self.assertEqual((camera.at, camera.shown), (2, "DotTune AFMA"))
        camera = Camera()
        camera.closes = True
        with self.assertRaisesRegex(RuntimeError, "menu closed"):
            CameraMenu(camera.call, None, lambda seconds: None).magic(["Focus", "DotTune AFMA"], rows)
        self.assertEqual(camera.dials, 0)

    def test_pages_follow_the_loaded_modules(self):
        def pages(*entries):
            return [(p["title"], p["rows"]) for p in layout([{"menu": m, "entry": e, "value": 0} for m, e in entries])]
        bulb, burst, flicker = ("Shoot", "Canon Bulb Timer"), ("Shoot", "HDR+ / Night Sight"), ("Shoot", "Post Deflicker")
        self.assertEqual([p for p in pages(bulb) if p[1] != ["Canon format"]], [("Photo tools", [bulb[1]])])
        self.assertIn(("Photo tools", [burst[1], bulb[1], flicker[1]]), pages(flicker, bulb, burst))
        many = [("Shoot", f"Extra {i}") for i in range(9)]
        self.assertIn(("More", ["Extra 7", "Extra 8"]), pages(*many))
        shown = [r for _, rows in pages(("Movie", "Crop mode"), ("RAW video", "Resolution"), ("Other menu", "Row")) for r in rows]
        self.assertEqual(shown, ["Canon format", "Row"])

    def test_menu_values(self):
        self.assertEqual(ml_menu.named({"min": 1, "max": 2, "choices": ["a", "b"]}), {"a": 1, "b": 2})
        self.assertEqual(ml_menu.named({"min": 0, "max": 5, "choices": ["a", "b"]}), {})
        self.assertEqual(ml_menu.named({"value": 3}), {})
        row = dict(menu="x", entry="y", min=0, max=2, writable=True)
        self.assertRaisesRegex(ValueError, "0 to 2", ml_menu.write, None, row, 3)
        self.assertRaisesRegex(ValueError, "Read-only", ml_menu.write, None, dict(row, writable=False), 1)

    def test_format_picker(self):
        w = self.window()
        p = w.picker
        self.assertEqual(p.active, ("Compressed", "4096 × 2160", "25", "MJPEG"))
        step = lambda i: {b.text(): b.isEnabled() for b in p.groups[i].buttons() if not b.isHidden()}
        self.assertEqual({k for k, on in step(2).items() if on}, {"25"})        # 50 has no 4K, the rest is NTSC or 24p
        p.choose(1, "1920 × 1080")
        self.assertEqual({k for k, on in step(2).items() if on}, {"25", "50"})
        self.assertEqual(set(step(3)), {"ALL-I", "IPB"})
        p.choose(3, "IPB")
        time.sleep(1)
        mode = w.session.invoke("camera_mode_get")["mode"]
        p.go.click()
        self.finish(w)
        self.assertEqual(w.movie_format, "fhd-25-ipb", w.history.toPlainText())
        self.assertEqual(w.session.invoke("camera_mode_get")["mode"], mode)
        self.assertEqual((p.active[3], p.go.isEnabled()), ("IPB", False))
        # The simulator has no RAW area entry, so give it one.
        invoke, area = w.session.invoke, {"menu": "RAW video", "entry": "Resolution", "value": 0, "max": 3}
        def with_area(name, **args):
            if args.get("entry") == "Resolution":
                area.update(value=args.get("value", area["value"]))
                return dict(area)
            return invoke(name, **args)
        w.session.invoke = with_area
        w.menus.show(w.menus.rows + [dict(area, writable=True)])
        p.choose(0, "RAW lossless")
        self.assertEqual(p.want, ["RAW lossless", "1920 × 1080", "25", "14-bit"])
        time.sleep(1)
        p.go.click()
        self.finish(w)
        self.assertEqual(p.active, tuple(p.want), w.history.toPlainText())
        self.assertEqual(w.movie_format, "fhd-25-ipb")      # already a fitting base
        self.assertEqual((w.menus.value("Movie", "RAW video"), w.menus.value("RAW video", "1080p format")), (1, 1))

    def test_every_format_is_distinct(self):
        for key, (canon, menus, _) in formats.FORMATS.items():
            values = {(m, e): v for m, e, v in menus}
            self.assertEqual(formats.current(canon, lambda m, e: values.get((m, e), 0)), key)
        self.assertIsNone(formats.current("fhd-119.88-ipb", lambda m, e: 0))

    def test_lens_limits(self):
        w = self.window()
        field = w.fields["aperture"]
        self.assertEqual((field.itemText(0), field.itemText(field.count() - 1)), ("ƒ/2.0", "ƒ/22"))
        w.session = None
        state = {"mode": "photo", "liveview": "off", "settings": {"shutter": "125"}}
        w.telemetry(dict(state, lens=(200, 2200)))
        w.telemetry(dict(state, settings={"shutter": "124"}, lens=(200, 2200)))
        self.assertEqual(w.fields["shutter"].currentText(), "1/125")
        w.fit_lens(None)
        self.assertEqual(field.itemText(0), "ƒ/1.0")

    def test_health(self):
        w = self.window()
        self.finish(w, lambda: w.health_seen)
        for text in ("CPU 1", "37 %", "RAM", "CF", "SD", "28 °C"):
            self.assertIn(text, w.health.text().replace("&nbsp;", " "))
        m = dict(w.health_seen, cpu_percent=None, clock="2020-01-01T00:00:00")
        text = [t for t, _, _ in metrics.parts(m)]
        self.assertIn("CPU 1  –", text)
        self.assertTrue(next(warn for t, _, warn in metrics.parts(m) if t == "00:00:00"))
        w.connection.click()
        self.finish(w)
        self.assertEqual(w.health.text(), "")

    def test_photo_copied_to_the_pc(self):
        w = self.window()
        w.save_to.setCurrentIndex(w.save_to.findData("sd+pc"))
        w.choose_destination()
        self.finish(w)
        self.assertEqual(w.save_to.currentData(), "sd+pc")
        time.sleep(1)
        w.photo.click()
        self.finish(w)
        w.photo.click()
        self.finish(w)
        files = sorted(Path(self.folder).iterdir())
        self.assertEqual(len(files), 2, w.history.toPlainText())
        self.assertTrue(all(f.stat().st_size == 7 for f in files))

    def test_picture_name(self):
        cases = [(b"\0" * 8 + b"IMGL9801.CR2\0", "IMGL9801.CR2"), (b"\0" * 4 + b"IMGL9801.JPG\0", "IMGL9801.JPG"), (b"0\0\0\0", "")]
        for tail, name in cases:
            body = struct.pack("<4I", 77, 0xB103, 0, 1000) + tail
            self.assertEqual(canon_remote.file_of(body), (77, 1000, name))
        self.assertEqual(canon_remote.suffix(b"II*\0\x10\0\0\0CR\2\0"), ".CR2")
        self.assertEqual(canon_remote.suffix(b"\xff\xd8\xff"), ".JPG")

    def test_photo_straight_to_the_pc(self):
        tx = CanonBody()
        remote = canon_remote.CanonRemote(tx)
        self.assertEqual(remote.programs(), ["Tv", "Av"])
        files = remote.shoot_to_pc(self.folder, tx.job, 5)
        self.assertEqual([Path(f).name for f in files], ["IMGL9801.CR2"])
        self.assertEqual(Path(files[0]).read_bytes(), tx.picture)
        self.assertEqual(tx.props[canon_remote.DESTINATION], 2)     # back to the card
        self.assertEqual(tx.done, [77])
        tx.picture = b""
        tx.silent = True
        self.assertRaisesRegex(RuntimeError, "No picture", remote.shoot_to_pc, self.folder, tx.job, .3)
        self.assertEqual(tx.props[canon_remote.DESTINATION], 2)
        remote.put_program("Av")
        self.assertEqual(tx.props[canon_remote.AE_MODE], 2)

    def test_events_collected_in_between_are_not_lost(self):
        tx = CanonBody()
        tx.kept = []
        remote = canon_remote.CanonRemote(tx)
        remote.poll()
        tx.shot(55)
        SharedUsb.keep_events(tx, tx._command(canon_remote.EVENTS, [])[1])
        SharedUsb.keep_events(tx, tx._command(canon_remote.EVENTS, [])[1])     # only the end mark
        self.assertEqual(len(tx.kept), 1)
        remote.poll()
        self.assertEqual(([f[0] for f in remote.files], tx.kept), ([55], []))

    def test_pc_only_is_offered(self):
        w = MainWindow("usb", "control")
        self.addCleanup(w.close)
        w.save_to.setCurrentIndex(w.save_to.findData("pc"))
        self.assertEqual(w.save_to.currentText(), "PC only")
        w.folder.setText(self.folder)
        w.session = SimpleNamespace(paced=lambda name, **args: {"activity": "idle"}, close=lambda: None)
        w.take_photo()
        self.finish(w)
        self.assertIn("newer mcpusb", w.status.text())      # never a shot that cannot be checked afterwards

    def test_no_picture_job_stays_open(self):
        tx = CanonBody()
        remote = canon_remote.CanonRemote(tx)
        tx.shot(33)                                 # an earlier picture nobody fetched
        self.assertEqual(len(remote.shoot_to_pc(self.folder, tx.job, 5)), 2)
        self.assertEqual((tx.done, tx.open), ([33, 77], []))
        tx.fail = 2                                 # a short hiccup half way
        self.assertEqual(len(remote.shoot_to_pc(self.folder, tx.job, 5)), 1)
        self.assertEqual((tx.done, tx.open), ([33, 77, 77], []))
        tx.fail = 4                                 # the transfer keeps failing
        self.assertRaisesRegex(RuntimeError, "busy", remote.shoot_to_pc, self.folder, tx.job, 5)
        self.assertEqual((tx.open, len(list(Path(self.folder).iterdir()))), ([77], 3))
        tx.shot(99)
        tx.open.remove(99)
        tx.events.clear()
        self.assertEqual(remote.collect(self.folder) and tx.open, [])
        tx.open.append(1)                           # a job this program knows nothing about
        with patch.object(canon_remote.CanonRemote.wait_closed, "__defaults__", (.3,)):
            self.assertRaisesRegex(RuntimeError, "off and on", remote.shoot_to_pc, self.folder, tx.job, 5)
        self.assertEqual(tx.pressed, [])

    def test_small_parts_when_the_camera_refuses_big_ones(self):
        tx = CanonBody()
        tx.largest = canon_remote.SMALL
        remote = canon_remote.CanonRemote(tx)
        saved, = remote.shoot_to_pc(self.folder, tx.job, 5)
        self.assertEqual((Path(saved).read_bytes() == tx.picture, tx.open), (True, []))
        self.assertEqual(remote.took[0][0], len(tx.picture))

    def test_parts_of_a_file_do_not_wait_for_events(self):
        tx = UsbTransport.__new__(UsbTransport)
        tx.tid, tx.broken, tx._rx, tx.ep_out, tx.ep_int, looks = 0, False, b"", None, None, []
        tx._drain_events = lambda: looks.append(1)
        size = 1 << 20
        for bulk, tid in ((size, 1), (size, 2), (size, 3), (0, 4)):
            answer = struct.pack("<IHHI", 12 + size if bulk else 16, 2, 7, tid) + bytes(size if bulk else 4)
            end = struct.pack("<IHHI", 12, 3, 0x2001, tid)
            tx._write = lambda data: None
            tx.ep_in = SimpleNamespace(wMaxPacketSize=1024, bEndpointAddress=0x81, read=lambda n, timeout, end=end: end)
            tx._rx = answer
            self.assertEqual(tx._command(7, [], expect_in=True, bulk=bulk)[0], 0x2001)
        self.assertEqual(len(looks), 1)
        tx.dev = SimpleNamespace(clear_halt=lambda address: None)
        tx._rx = struct.pack("<IHHI", 12 + size, 2, 7, 5)
        self.assertRaisesRegex(RuntimeError, "length invalid", tx._command, 7, [], expect_in=True)

    def test_battery(self):
        self.assertEqual([main_window.battery({"battery_bars": n}) for n in (2, 4, 1, 0, 3, 9)],
                         [f"Battery {n} of 4" for n in (4, 3, 2, 1, 0)] + ["Battery unknown"])
        self.assertEqual(main_window.battery({"battery_bars": 2, "battery_max": 4}), "Battery 2 of 4")

    def camera(self):
        s = Controller("fake", "control")
        s.open()
        self.addCleanup(s.close)
        time.sleep(1)       # stay under the camera's request limit
        return s

    def settings(self, s):
        u = UsbSetup(s)
        state = u.inspect()
        return (state["liveview"], [u.canon(k) for k in ("iso", "movie_format", "high_frame_rate")], state["mode"],
                [u.invoke("ml_menu_get", menu=m, entry=e)["value"] for m, e in
                 (("Movie", "RAW video"), ("RAW video", "1080p format"), ("RAW video", "Pre-record"))])

    def test_usb_setup_and_restore(self):
        for start in ("photo", "video"):
            with self.subTest(start=start):
                s = self.camera()
                s.invoke("camera_mode_set", mode=start)
                s.invoke("liveview_" + ("enable" if start == "video" else "disable"))
                s.invoke("canon_settings_set", key="movie_format", value="4k-25-mjpeg")
                s.invoke("ml_menu_set", menu="RAW video", entry="Pre-record", value=2)
                before = self.settings(s)
                saved, sent = [], []
                u = UsbSetup(s, saved=saved.append)
                invoke = s.invoke
                def spy(name, **args):
                    if name == "canon_settings_set" and args["key"] == "movie_format":
                        now = invoke("camera_state")
                        sent.append((now["mode"], now["liveview"]))
                    return invoke(name, **args)
                s.invoke = spy
                time.sleep(1)
                u.prepare(800)
                self.assertEqual(self.settings(s), ("on", ["800", "fhd-25-all-i", "off"], "video", [1, 1, 0]))
                time.sleep(1)
                u.restore()
                self.assertEqual(self.settings(s), before)
                self.assertEqual(sent, [("photo", "off")] * 2)     # never in movie Live View
                self.assertEqual((len(saved), saved[1]), (2, None))

    def test_usb_setup_undoes_a_failure(self):
        s = self.camera()
        before = self.settings(s)
        invoke = s.invoke
        def fails(name, **args):
            if name == "ml_menu_set" and args["value"] == 1 and args["entry"] == "1080p format":
                raise RuntimeError("menu refused")
            return invoke(name, **args)
        s.invoke = fails
        u = UsbSetup(s)
        self.assertRaisesRegex(RuntimeError, "menu refused. Your settings are restored", u.prepare, 800)
        self.assertEqual(self.settings(s), before)
        self.assertIsNone(u.before)

    def test_usb_setup_refuses_auto_iso(self):
        s = self.camera()
        before = self.settings(s)
        u = UsbSetup(s)
        u.canon = lambda key: "0" if key == "iso" else "off"
        self.assertRaisesRegex(RuntimeError, "fixed ISO", u.prepare, None)
        self.assertEqual(self.settings(s), before)

    def test_raw_standby_is_ended_first(self):
        s, asked = Controller("fake", "control"), []
        ending = {"ok": False, "result": None, "error": {"code": "BUSY", "message": "RAW standby is ending, try again"}}
        def camera(name, arguments, **kw):
            asked.append(name)
            if name == "video_standby_end":
                return ending if asked.count(name) < 3 else {"ok": True, "error": None, "result": {"standby": False}}
            return {"ok": True, "error": None, "result": {"activity": "idle" if asked.count("video_standby_end") > 2 else "recording"}}
        s._call_tool = camera
        with patch("gui.session.time.sleep"):
            self.assertEqual(idle_state(s.paced)["activity"], "idle")
        self.assertEqual(asked, ["camera_state"] + ["video_standby_end"] * 3 + ["camera_state"])
        def recording(name):                            # an older module does not know the tool
            if name == "camera_state":
                return {"activity": "recording"}
            raise RuntimeError("unknown tool")
        self.assertEqual(idle_state(recording)["activity"], "recording")

    def test_expired_lease_is_renewed_once(self):
        s = self.camera()
        rpc, calls = s.tx.rpc, []
        def refuse(times):
            def call(message):
                calls.append(message)
                if len(calls) <= times:
                    raise RuntimeError("SUBMIT failed 0x2002")
                return rpc(message)
            return call
        s.tx.rpc = refuse(1)
        self.assertTrue(s.call_tool("camera_state")["ok"])
        self.assertEqual(len(calls), 2)
        calls.clear()
        s.tx.rpc = refuse(9)
        self.assertRaisesRegex(RuntimeError, "0x2002", s.call_tool, "camera_state")
        self.assertEqual(len(calls), 2)

    def test_raw_scope(self):
        black, white = 2048, 16383
        plane = np.full((64, 64), black + (white - black) // 16, np.uint16)
        red = plane.copy()
        red[:16] = white
        s = raw_scope(red, plane, plane, plane, black, white)
        self.assertAlmostEqual(s.clipped, .25)
        self.assertEqual([int(r.argmax()) for r in s.histogram[1:]], [int(8 / 12 * 95)] * 2)   # 4 stops below white
        self.assertGreater(s.histogram[0][95], .2)
        self.assertEqual((s.overlay.pixelColor(0, 0).alpha(), s.overlay.pixelColor(0, 40).alpha()), (255, 0))
        self.assertEqual(raw_scope(plane, plane, plane, plane, black, white).clipped, 0)
        image = QImage(64, 32, QImage.Format.Format_RGB888)
        image.fill(0xffffffff)
        self.assertEqual(display_scope(image).clipped, 1)

    def test_sound_meter(self):
        m = SoundMeter()
        self.assertEqual(m.read(0)[:2], (FLOOR, FLOOR))
        half = np.full(48000, 16384, "<i2")
        m.add(half.tobytes())
        rms, peak, behind = m.read(10)
        self.assertAlmostEqual(peak, -6.02, 2)
        self.assertAlmostEqual(rms, -6.02, 2)
        self.assertAlmostEqual(behind, .96)
        self.assertAlmostEqual(m.read(10.5)[2], .48)       # real speed
        m.add(np.array([0, 32767, -32768], "<i2").tobytes())
        self.assertEqual(m.clipped, 2)

    def test_window_usb_setup(self):
        w = MainWindow("fake", "control")
        self.addCleanup(w.close)
        w.show()
        def idle():
            deadline = time.monotonic() + 12
            while w.job and time.monotonic() < deadline:
                self.app.processEvents()
                time.sleep(.005)
            self.assertFalse(w.job, w.history.toPlainText())
        self.assertIn("min", w.free.text())
        w.connection.click()
        idle()
        before = self.settings(w.session)
        time.sleep(1)
        w.prepare.click()
        idle()
        self.assertTrue(w.setup, w.history.toPlainText())
        self.assertEqual(w.prepare.text(), "Restore camera")
        w.folder.setText(self.folder)
        w.rec.click()
        seen = []
        deadline = time.monotonic() + 12
        while w.job and time.monotonic() < deadline:
            self.app.processEvents()
            if w.monitor.scope and w.monitor.sound:
                seen.append((w.monitor.scope.title, w.monitor.sound[1]))
                w.grab()
            time.sleep(.005)
        self.assertIn(("RAW", FLOOR), seen)
        self.assertIsNone(w.monitor.sound)
        time.sleep(1)
        # A second panel finds the saved settings.
        w.setup = None
        w.find_setup()
        self.assertEqual(w.prepare.text(), "Restore camera")
        w.prepare.click()
        idle()
        self.assertIsNone(w.setup, w.history.toPlainText())
        self.assertEqual(self.settings(w.session), before)
        w.find_setup()
        self.assertIsNone(w.setup)
        w.connection.click()
        idle()

    def test_canon_movie_to_the_pc(self):
        """A clip started on the camera, stopped from the panel. The connection is a pretend one."""
        from .test_usb_movies import Camera, Session, clip
        from .usb_movies import MovieLink
        w = self.window()
        w.folder.setText(self.folder)
        w.pc_folder = self.folder
        pieces, movie = clip(7, 1, 300000)
        camera = Camera(pieces[:4])
        camera.recording = True
        w.link = MovieLink(camera, lambda: w.pc_folder)
        w.link.start()
        self.finish(w, lambda: w.rec.text() == "■   Stop" and "IMG_0007" in w.stats_label.text())
        self.assertEqual(w.source.text(), "REC   /   PC")
        self.assertFalse(w.preview.isEnabled())
        w.connection.click()
        self.assertIn("Stop the recording first", w.status.text())
        with patch.object(w, "session", Session(camera, 3)):
            w.rec.click()
            camera.queue += pieces[4:]
            self.finish(w, lambda: not w.job and w.link.done)
        self.assertEqual(w.link.done[0].read_bytes(), movie)
        self.assertIn("IMG_0007.MOV", w.status.text())
        self.assertEqual((w.rec.text(), w.source.text()), ("●   Record", "STANDBY"))
        self.assertIsNone(w.movie)
        self.assertTrue(w.preview.isEnabled())

    def test_copy_from_card_in_pieces_the_camera_allows(self):
        data = bytes(range(256)) * 700
        def read(handle, offset, length):
            self.assertLessEqual(length, 65536)
            return data[offset:offset + length]
        info = {"size": str(len(data)), "bulk_handle": 3, "object_id": "x"}
        session = SimpleNamespace(hello={"limits": {"bulk": 65536}}, tx=SimpleNamespace(bulk_read=read),
                                  invoke=lambda *_, **__: info, call_tool=lambda *_: None)
        saved = canon_remote.copy_from_card(session, "cf", "/DCIM/100EOS5D/IMG_0001.CR2", self.folder)
        self.assertEqual(Path(saved).read_bytes(), data)

    def test_copy_from_card_by_canon_handle(self):
        data = os.urandom(20_000_000)
        tree = {0: [1, 2], 1: [3], 3: [10, 11]}
        info = {1: ("DCIM", 0), 2: ("MISC", 0), 3: ("100EOS5D", 0), 10: ("IMG_0001.CR2", len(data)), 11: ("IMG_0002.CR2", 5)}
        asked = []
        def command(op, params, data_out=None, expect_in=False, bulk=0):
            asked.append(op)
            words = lambda x: struct.pack(f"<{len(x) + 1}I", len(x), *x)
            if op == canon_remote.STORAGES:
                return 0x2001, words([0x10001, 0x20001])
            if op == canon_remote.OBJECTS:
                self.assertEqual(params[0], 0x10001)
                return 0x2001, words(tree[0 if params[2] == 0xFFFFFFFF else params[2]])
            if op == canon_remote.INFO:
                name, size = info[params[0]]
                return 0x2001, struct.pack("<IHHI", 0, 0, 0, size) + bytes(40) + bytes([len(name) + 1]) + (name + "\0").encode("utf-16-le")
            handle, at, size = params
            self.assertEqual((op, handle), (canon_remote.PART, 10))
            return 0x2001, data[at:at + size]
        slow = []
        def read(handle, at, size):
            slow.append(at)
            return data[at:at + size]
        tx = SimpleNamespace(_command=command, wire=threading.Lock(), broken=False, bulk_read=read)
        session = SimpleNamespace(hello={"limits": {"bulk": 65536}}, tx=tx, call_tool=lambda *_: None,
                                  invoke=lambda *_, **__: {"size": str(len(data)), "bulk_handle": 3, "object_id": "x"})
        path = canon_remote.copy_from_card(session, "cf", "/DCIM/100EOS5D/IMG_0001.CR2", self.folder)
        self.assertEqual((Path(path).read_bytes() == data, slow), (True, []))
        asked.clear()
        canon_remote.copy_from_card(session, "cf", "/DCIM/100EOS5D/IMG_0001.CR2", self.folder)
        self.assertNotIn(canon_remote.INFO, asked)               # names are asked only once
        for other in ("IMG_0002.CR2", "NSGT_0001.MLV"):          # another size, or a file Canon does not list
            saved = canon_remote.copy_from_card(session, "cf", "/DCIM/100EOS5D/" + other, self.folder)
            self.assertTrue(Path(saved).read_bytes() == data and slow)
            slow.clear()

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
