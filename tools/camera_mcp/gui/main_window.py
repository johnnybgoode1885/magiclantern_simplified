"""Tethered 5D4 console. Qt owns widgets, the worker owns the session."""
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import shutil
import time

from PySide6.QtCore import QEvent, QProcess, QSettings, QTimer, Qt, QUrl
from PySide6.QtGui import QDesktopServices
from PySide6.QtWidgets import (QMainWindow, QWidget, QVBoxLayout, QHBoxLayout,
    QLineEdit, QTabWidget, QPlainTextEdit, QFileDialog, QMessageBox, QSizePolicy)
from . import access, metrics
from .camera_menu import CameraMenu, HEIGHT, WIDTH
from .canon_remote import CanonRemote, copy_from_card
from .formats import apply as apply_format
from .ml_menu import read_menus
from .full_raw import FullRaw
from .mic_panel import MicPanel
from .night_panel import NightPanel
from .panels import Panels
from .player_bar import PlayerBar
from .preview import mcp_image, uyvy_to_qimage
from .rawusb_session import RawUsbSession, SharedPTP, stream
from .recorder import Take, RESERVE
from .scopes import display_scope
from .settings import Controller, exposure_choices
from .usb_movies import MovieLink, UsbMovie
from .usb_setup import UsbSetup, idle_state
from .widgets import STYLE, button, combo, label, make_monitor, picture_point, row


def battery(state):
    """Canon's battery picture, 0 to 4. A module without battery_max sends Canon's code instead of the level."""
    bars = state.get("battery_bars")
    if "battery_max" not in state:
        bars = {2: 4, 4: 3, 1: 2, 0: 1, 5: 1, 3: 0, 6: 0}.get(bars)
    return "Battery unknown" if bars is None else f"Battery {bars} of 4"


BUTTONS = [("Menu", "menu", "Open or close the menu, or go back one step. Esc"), ("Info", "info", "The camera’s INFO button. I"),
           ("Q", "q", "The camera’s Q button. In an ML menu it opens the submenu. Q"),
           ("‹ Page", "dial_left", "Previous menu page, the camera’s main dial. Page Up"),
           ("Page ›", "dial_right", "Next menu page, the camera’s main dial. Page Down"),
           ("←", "left", "Left. Arrow key"), ("↑", "up", "Up. Arrow key or mouse wheel"),
           ("↓", "down", "Down. Arrow key or mouse wheel"), ("→", "right", "Right. Arrow key"),
           ("Set", "set", "Choose the marked item. Enter")]
KEYS = {Qt.Key_Escape: "menu", Qt.Key_I: "info", Qt.Key_Q: "q", Qt.Key_PageUp: "dial_left", Qt.Key_PageDown: "dial_right",
        Qt.Key_Left: "left", Qt.Key_Up: "up", Qt.Key_Down: "down", Qt.Key_Right: "right", Qt.Key_Return: "set",
        Qt.Key_Enter: "set"}


class MainWindow(QMainWindow, Panels):
    def __init__(self, backend="rawusb", profile="read-only", device=None, path=None, software=False):
        super().__init__()
        self.device, self.path = device, path
        self.io = ThreadPoolExecutor(max_workers=1, thread_name_prefix="camera")
        self.job = self.preview_job = self.session = self.take = self.card_id = None
        self.started = self.next_frame = self.next_disk = 0
        self.link = self.movie = None   # Canon movies over USB, and the one started here
        self.full_raw = self.pending_video = None
        self.movie_count = 0
        self.link_clip, self.link_mark = "", (0, 0)
        self.fast_session = self.health_job = self.remote = self.lens = self.cards = None
        self.next_health = self.next_cards = 0
        self.health_seen = None
        self.live = False
        self.mirror = None      # the camera's own screen instead of Live View
        self.presses = []
        self.rate = 0
        self.prefs = QSettings("MagicLantern", "5D4 Console")
        self.setup = self.programs = self.movie_format = self.cap = None
        self.setWindowTitle("5D IV   /   Camera console")
        self.resize(1280, 810)
        self.setStyleSheet(STYLE)
        root = QWidget()
        self.setCentralWidget(root)
        layout = QVBoxLayout(root)
        layout.setContentsMargins(22, 16, 22, 14)
        layout.setSpacing(14)
        self.backend = combo({"rawusb": "rawusb", "MCP USB": "usb", "Simulator": "fake"})
        self.backend.setFixedWidth(136)
        self.backend.setCurrentIndex(self.backend.findData(backend))
        self.backend.setToolTip("rawusb: fastest preview and RAW to the PC\nMCP USB: all camera and ML settings\n"
                                "Simulator: try the panel without a camera")
        self.profile = combo({title: mode for title, (mode, _) in access.MODES.items()})
        for i, (_, tip) in enumerate(access.MODES.values()):
            self.profile.setItemData(i, tip, Qt.ToolTipRole)
        self.profile.setFixedWidth(138)
        self.profile.setAccessibleName("Access")
        self.profile.setCurrentIndex(self.profile.findData(profile))
        self.connection = button("Connect", self.connect_camera, "primary", tip="Connect to the camera or disconnect")
        self.connection.setMinimumWidth(max(128, self.connection.fontMetrics().horizontalAdvance("Disconnect") + 42))
        self.badge = label("OFFLINE", "badge")
        self.badge.setFixedWidth(118)
        self.badge.setAlignment(Qt.AlignCenter)
        self.refresh = button("Refresh", self.refresh_camera, tip="Read all camera settings again")
        layout.addLayout(row(label("5D IV", "brand"), label(" /   CAMERA CONSOLE", "muted"),
                             None, self.badge, self.backend, self.profile, self.connection, self.refresh))
        self.health = label("", "muted", True)
        self.health.setTextFormat(Qt.RichText)
        self.health.setAccessibleName("Camera health")
        layout.addWidget(self.health)
        body = QHBoxLayout()
        body.setSpacing(20)
        layout.addLayout(body, 1)
        left = QVBoxLayout()
        left.setSpacing(11)
        body.addLayout(left, 1)
        self.tabs = QTabWidget()
        self.tabs.setFixedWidth(400)
        body.addWidget(self.tabs)
        self.monitor, renderer = make_monitor(software)
        self.fast = button("Fast USB", lambda: None,
                           tip="Smooth preview through the camera’s webcam stream, about 25 fps instead of 2.\n"
                               "Needs movie Live View. If unavailable, Preview tries the normal picture.")
        self.fast.setCheckable(True)
        self.fast.setChecked(self.prefs.value("fast_preview", True, type=bool))
        self.fast.toggled.connect(lambda on: self.prefs.setValue("fast_preview", on))
        self.fast_timer = QTimer(self)
        self.fast_timer.setTimerType(Qt.PreciseTimer)
        self.fast_timer.timeout.connect(self.preview_tick)
        self.preview = button("Preview", self.toggle_preview, tip="Show the Live View picture here")
        grid = button("Grid", self.toggle_grid, tip="Draw thirds over the picture")
        grid.setCheckable(True)
        scopes = button("Scopes", self.toggle_scopes,
                        tip="Histogram, clipped areas in red stripes, and the sound level while recording to the PC")
        scopes.setCheckable(True)
        scopes.setChecked(True)
        self.source = label("STANDBY", "section")
        self.resolution = label(renderer, "muted")
        self.menu_view = button("Camera menu", self.toggle_menu,
                                tip="Show the camera’s own screen here and use its menus with the mouse and keyboard")
        self.menu_view.setCheckable(True)
        self.photo = button("Take photo", self.take_photo, tool="photo_capture",
                            tip="Take one picture without autofocus. Camera, Photos, Save to chooses where it goes.")
        left.addLayout(row(self.source, self.resolution, None, grid, scopes, self.fast, self.preview, self.menu_view, self.photo))
        left.addWidget(self.monitor, 1)
        self.playback = PlayerBar(self)
        left.addWidget(self.playback)
        self.monitor.installEventFilter(self)
        keys = []
        for title, key, tip in BUTTONS:
            keys.append(button(title, lambda k=key: self.press("key", k), "key", tip=tip))
            keys[-1].setAccessibleName("Camera " + key.replace("_", " "))
        self.keypad = QWidget()
        self.keypad.setLayout(row(*keys[:3], None, *keys[3:5], None, *keys[5:]))
        self.keypad.layout().setContentsMargins(0, 0, 0, 0)
        self.keypad.hide()
        left.addWidget(self.keypad)
        self.info = label("No camera data", "muted", True)
        left.addWidget(self.info)
        self.routes = combo([])
        self.routes.setToolTip("Choose the video format and where to save the recording.")
        self.routes.setFixedWidth(252)
        self.routes.setAccessibleName("Recording destination")
        self.clock = label("00:00:00", "time")
        self.rec = button("Arm mirror", self.record, "record", tip="Start or stop recording to the destination on the left")
        self.rec.setMinimumWidth(146)
        left.addLayout(row(self.routes, None, self.clock, self.rec))
        self.guide = label("", "muted", True)
        self.guide.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Preferred)
        self.prepare = button("Set up camera", self.prepare_usb, tip="Prepare movie Live View for RAW")
        left.addLayout(row(self.guide, self.prepare))
        self.folder = QLineEdit(self.prefs.value("folder", str(Path.home())))
        self.folder.setAccessibleName("PC output folder")
        self.free = label("", "muted")
        self.browse = button("Browse…", self.choose_folder, tip="Choose the PC folder for recordings and photos")
        self.reveal = button("Folder", self.reveal_folder, tip="Open this folder in the file manager")
        left.addLayout(row(self.folder, self.browse, self.reveal, self.free))
        self.mic = MicPanel(self)
        left.addLayout(self.mic.row)
        self.stats_label = label("No take yet", "muted", True)
        self.stats_label.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Preferred)
        self.convert = button("RAW to MLV…", self.convert_raw, tip="Check a direct RAW recording and save it as an MLV file")
        self.open_app = button("MLV App…", self.open_mlv, tip="Open an MLV recording in MLV App")
        self.night = NightPanel(self)
        left.addLayout(row(self.stats_label, self.night.button, self.convert, self.open_app, self.playback.button))
        self.status = label("Choose a connection above.", "", True)
        self.status.setTextInteractionFlags(Qt.TextSelectableByMouse)
        self.status.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Preferred)
        self.history = QPlainTextEdit()
        self.history.setReadOnly(True)
        self.history.setMaximumBlockCount(1500)
        self.history.setMaximumHeight(158)
        self.history.hide()
        self.log_toggle = button("Activity", self.toggle_log, tip="Show or hide the full log")
        layout.addLayout(row(self.status, self.log_toggle))
        layout.addWidget(self.history)
        self.backend.currentIndexChanged.connect(self.rebuild)
        self.routes.currentIndexChanged.connect(self.configure)
        self.routes.currentIndexChanged.connect(self.disk)
        self.profile.currentIndexChanged.connect(self.change_access)
        self.folder.textChanged.connect(self.disk)
        self.rebuild()
        self.timer = QTimer(self)
        self.timer.timeout.connect(self.tick)
        self.timer.start(25)
        self.disk()

    def configure(self):
        raw = self.backend.currentData() == "rawusb"
        route = self.routes.currentData()
        online = bool(self.session)
        idle = not self.job and not self.card_id and not self.full_raw
        writable = raw or self.mode() != "read-only"
        self.backend.setEnabled(not online and idle)
        self.profile.setEnabled(idle)
        self.profile.setToolTip(access.MODES[self.profile.currentText()][1] + "\nYou can switch while connected.")
        self.connection.setEnabled(idle)
        self.connection.setText("Disconnect" if online else "Connect")
        self.tabs.setEnabled(online and idle)
        self.refresh.setEnabled(online and idle)
        self.fast.setVisible(self.backend.currentData() == "usb" and writable)
        self.fast.setEnabled(idle and not self.live)
        usb = bool(self.link and self.link.active)
        self.mic.combo.setEnabled(idle and not usb)
        self.preview.setEnabled(online and idle and not usb)
        self.photo.setVisible(not raw)
        self.menu_view.setVisible(not raw)
        self.menu_view.setEnabled(online and idle)
        self.photo.setEnabled(online and idle and writable)
        self.routes.setEnabled(idle)
        self.convert.setEnabled(idle)
        self.night.configure(online and idle and not raw)
        self.open_app.setEnabled(idle)
        self.allow_playback()
        for w in (self.folder, self.browse):
            w.setEnabled(idle)
        if raw and hasattr(self, "limit"):
            self.limit.setEnabled(route == "direct")
        prepared = self.setup and self.setup.route == route
        self.prepare.setVisible(route in ("usb_only", "full_raw") and not raw and writable)
        self.prepare.setEnabled(online and idle)
        self.prepare.setText("Restore camera" if prepared else "Set up camera")
        self.prepare.setToolTip("Put back the original settings" if prepared else
                                "Movie Live View and RAW over USB. Auto ISO becomes 800.")
        if route == "full_raw":
            msg = ("Every RAW size from the camera's RAW video menu  ·  start and stop with the camera's record button"
                   "  ·  saved as MP4 with the microphone's sound. Choose a USB size in RAW video → Resolution.")
        elif route == "usb_only":
            msg = "2232 × 1261  ·  14-bit lossless  ·  25p  ·  48 kHz mono  ·  PC only"
            msg += ("  ·  SIMULATED" if self.backend.currentData()=="fake" else
                    "  ·  Camera is set up." if prepared else
                    "  ·  Use 1080p25 Live View, ML RAW 14-bit lossless, pre-record off." if raw else
                    "  ·  Set up the camera, then record.")
        elif route == "mirror":
            msg = "Extended RAW  ·  up to 2232 × 1261  ·  LJ92 + optional PCM  ·  1080p25"
            msg += ("  ·  Start and stop on body after arming." if raw else
                    "  ·  Enable ML RAW on Canon’s card, lossless, pre-record off. Experimental MCP start/stop.")
            if self.backend.currentData()=="fake":
                msg = "2232 × 1261  ·  LJ92 + PCM  ·  SIMULATED  ·  Gray test frame, 25 frames max"
        elif route == "canon_usb":
            msg = ("ALL-I, IPB or MJPG  ·  size and frame rate as set in Movie rec quality  ·  PC only"
                   "  ·  A clip started on the camera with Destination USB arrives here too.")
        elif route == "direct":
            msg = "1824 × 774  ·  16-bit Bayer words  ·  25 fps target  ·  4.24 GB/min  ·  Silent"
            if not raw:
                msg += "  ·  SIMULATED · 25 frames max" if self.backend.currentData()=="fake" else "  ·  Disarm lossless first."
        else:
            msg = ("Canon MOV on card · Also records ML RAW when single-card 4K or 16-bit + Canon is enabled."
                   if route == "canon" else "Card recording · 1080p25 ML RAW or two-card 2304 × 1296. Select settings in Video.")
        if not writable:
            msg = "View only. Choose Control above to shoot and change settings."
        self.guide.setText(msg)
        active = bool(self.take or self.card_id or usb or self.full_raw)
        self.rec.setEnabled(((online or route == "full_raw") and idle and writable) or
                            bool(self.full_raw and not self.full_raw.stopping) or
                            bool(self.take and not self.take.stop.is_set()) or bool((self.card_id or usb) and not self.job))
        if self.take and self.take.stop.is_set():
            title = "Finishing…"
        elif active:
            title = "Cancel mirror" if route == "mirror" and raw else "■   Stop"
        else:
            title = "●   Arm mirror" if route == "mirror" and raw else "●   Record"
        self.rec.setText(title)
        self.apply_access()

    def allow_playback(self):
        allowed = not (self.job or self.take or self.full_raw or self.card_id or self.movie or
                       self.night.busy() or self.link and self.link.busy)
        self.playback.button.setEnabled(allowed)
        self.playback.setEnabled(allowed)
        if not allowed:
            self.playback.finish()

    def mode(self):
        return self.profile.currentData()

    def apply_access(self):
        """Grey out what this access mode does not allow, and say which one does."""
        if self.backend.currentData() == "rawusb":
            return
        mode = self.mode()
        for w in self.tabs.findChildren(QWidget):
            tool = getattr(w, "tool", None)
            if not tool or w is getattr(self.picker, "go", None):
                continue
            if not hasattr(w, "tip"):
                w.tip = w.toolTip()
            ok = access.allowed(mode, tool)
            capped = ok and self.cap is not None and self.cap < access.LEVEL[tool]
            program = w is self.fields.get("program") and self.programs == []
            w.setEnabled(ok and not program and not capped)
            w.setToolTip(f"{w.tip}\nNeeds {access.needed(tool)} access, chosen at the top" if not ok else
                         w.tip + "\n" + access.raise_cap(access.LEVEL[tool]) if capped else
                         "This camera sets the program with its mode dial. Turn the dial, then press Refresh." if program
                         else w.tip)
        if self.picker:
            self.picker.locked = not access.allowed(mode, "canon_settings_set") or self.cap == 0
            self.picker.redraw()
        if self.memory:
            low = self.cap is not None and self.cap < access.LEVEL["ram_read"]
            self.memory.limit.setText(access.raise_cap(access.LEVEL["ram_read"]) if low else "")
            self.memory.limit.setVisible(low)
            self.tabs.setTabVisible(self.tabs.count() - 1, access.allowed(mode, "ram_read"))

    def change_access(self):
        if self.session and self.mode() != "read-only" and not self.key_ready():
            self.profile.blockSignals(True)
            self.profile.setCurrentIndex(self.profile.findData(self.session.profile))
            self.profile.blockSignals(False)
        if isinstance(self.session, Controller):
            was, self.session.profile = self.session.profile, self.mode()
            if was != self.mode():
                self.log("Access: " + self.profile.currentText())
            if not self.setup:
                self.find_setup()
            if self.remote and not self.link and self.mode() != "read-only":
                self.link_movies()
        self.configure()

    def key_ready(self):
        """Changes over USB are signed with the operator key."""
        if self.backend.currentData() != "usb" or os.getenv("CAMERA_MCP_GRANT_KEY_FILE"):
            return True
        key, _ = QFileDialog.getOpenFileName(self, "Choose the operator grant key for this session")
        if not key:
            self.log("Changes need the paired operator key. View only works without it.", True)
            return False
        os.environ["CAMERA_MCP_GRANT_KEY_FILE"] = key
        self.chose_key = True
        return True

    def log(self, text, error=False):
        text = str(text)
        self.history.appendPlainText(time.strftime("%H:%M:%S  ") + text)
        brief = " ".join(text.split())
        self.status.setText(brief if len(brief) < 135 else brief[:130] + "…   See Activity")
        self.status.setStyleSheet("color:#ff9187" if error else "color:#b9c6d6")

    def details(self, data):
        self.log(json.dumps(data, ensure_ascii=False, indent=2) if isinstance(data, dict) else data)
        self.status.setText("Result in Activity")
        self.history.show()
        self.history.verticalScrollBar().setValue(self.history.verticalScrollBar().maximum())

    def toggle_log(self):
        self.history.setVisible(self.history.isHidden())

    def confirm(self, message, run):
        if QMessageBox.question(self, "5D IV", message, QMessageBox.Yes | QMessageBox.No,
                                QMessageBox.No) == QMessageBox.Yes:
            run()

    def submit(self, title, work, done=None):
        if self.job:
            return
        self.log(title + "…")
        self.job = (self.io.submit(work), title, done)
        self.configure()

    def connect_camera(self):
        if self.session:
            if self.link and self.link.active:
                self.log("Stop the recording first.", True)
                return
            self.pause()
            self.submit("Disconnect", self.leave, self.disconnected)
            return
        backend = self.backend.currentData()
        if self.mode() != "read-only" and not self.key_ready():
            return
        s = RawUsbSession() if backend == "rawusb" else Controller(backend, self.mode(), self.device, self.path)
        def ready(state):
            self.session = s
            self.next_health = self.next_cards = 0
            self.remote = CanonRemote(s.tx) if backend == "usb" else None
            if backend == "usb" and self.mode() != "read-only":
                self.link_movies()
            self.badge.setText("SIMULATOR" if backend == "fake" else "CONNECTED")
            self.monitor.caption = "Monitor ready"
            self.monitor.detail = "Start preview in movie Live View"
            self.monitor.update()
            self.telemetry(state)
            self.find_setup()
            if self.menus:
                self.load_rest()
        self.submit("Connect", s.connect if backend=="rawusb" else s.open, ready)

    def load_rest(self):
        """The ML menus, and the exposure programs this body lets a PC choose."""
        call, remote = self.paced, self.remote
        def work():
            rows = read_menus(call)
            try:
                return rows, remote.programs() if remote else None
            except RuntimeError:
                return rows, None
        def done(result):
            rows, self.programs = result
            self.menus.show(rows)
            self.read_cap(next((r.get("text") for r in rows if (r["menu"], r["entry"]) == access.CAP), None))
            self.menu_changed()
        self.submit("Read ML menus", work, done)

    def read_cap(self, text):
        self.cap = access.CAPS.index(text) if text in access.CAPS else None
        if self.cap is not None and self.cap < access.ORDER.index(self.mode()):
            self.log(access.raise_cap(access.ORDER.index(self.mode())), True)

    def paced(self, name, **args):
        return self.session.paced(name, **args)

    def menu_changed(self, row=None):
        """Keep the format picker in step with the ML menus."""
        self.picker.observe(self.movie_format, self.menus.value)

    def menus_moved(self, changed):
        for item in changed:
            self.menus.update(*item)
        self.menu_changed()

    def setup_key(self):
        return "usb_setup/" + ("fake" if self.backend.currentData() == "fake" else
                               str(self.session.hello.get("serial") or "camera"))

    def usb_setup(self, before=None):
        key = self.setup_key()
        def saved(settings):    # runs on the camera thread, so it needs its own QSettings
            prefs = QSettings("MagicLantern", "5D4 Console")
            if settings:
                prefs.setValue(key, json.dumps(settings))
            else:
                prefs.remove(key)
        return UsbSetup(self.session, before, saved)

    def find_setup(self):
        """A panel that was killed after a setup can still restore the camera."""
        if isinstance(self.session, Controller) and self.mode() != "read-only":
            before = self.prefs.value(self.setup_key())
            if before:
                self.setup = self.usb_setup(json.loads(before))
                index = self.routes.findData(self.setup.route)
                if index >= 0:
                    self.routes.setCurrentIndex(index)
                self.log("The camera still has the USB recording setup. Restore camera puts your settings back.")

    def usb_work(self, route):
        setup = self.setup or self.usb_setup()
        iso = exposure_choices(self.backend.currentData() == "fake")["iso"]["800"]
        if route == "usb_only" and self.fields["iso"].currentData():
            iso = None
        def work():
            try:
                return setup.prepare(iso, route), setup.targets
            finally:
                self.setup = setup if setup.before else None
        return work

    def prepare_usb(self):
        self.pause()
        route = self.routes.currentData()
        if self.setup and self.setup.route == route:
            old = self.setup
            menus = old.before["menus"]
            def restored(state):
                self.setup = None
                self.telemetry(state)
                self.menus_moved(menus)
                self.log("Your camera settings are back")
            self.submit("Restore camera", old.restore, restored)
            return
        def ready(result):
            self.telemetry(result[0])
            self.menus_moved(result[1])
            self.log("Ready to record to the PC")
        self.submit("Set up camera", self.usb_work(route), ready)

    def link_movies(self):
        """Receive every Canon movie that the camera records with the destination USB, also when REC is pressed there."""
        self.pc_folder = self.folder.text()
        self.link = MovieLink(self.session.tx, lambda: self.pc_folder)
        self.movie_count = 0
        self.link.start()

    def watch_movies(self, now):
        link = self.link
        if not link:
            return
        self.pc_folder = self.folder.text()
        link.paused = bool(self.take)
        if len(link.done) > self.movie_count:
            self.movie_count = len(link.done)
            self.playback.saved(link.done[self.movie_count - 1])
        self.allow_playback()
        while link.messages:
            self.log(*link.messages.popleft())
        clip = link.clips.clip if link.active else ""
        if bool(link.active) != bool(self.link_clip):
            self.link_clip = "movie" if link.active else ""
            self.link_mark = (now, 0)
            if link.active:
                if self.live and not self.mirror:
                    self.pause()        # the camera sends no Live View picture while Canon records
                self.monitor.caption, self.monitor.detail = "Recording to the PC", "Canon gives no picture here until the clip ends"
                self.started = now
                self.clock.setText("00:00:00")
            else:
                self.source.setText("STANDBY")
                self.monitor.caption, self.monitor.detail = "Monitor ready", "Start preview in movie Live View"
            self.monitor.update()
            self.configure()
        if link.active:
            self.source.setText("REC   /   PC" if clip else "REC")
            seconds, size = now - self.link_mark[0], link.clips.size
            if clip:
                self.stats_label.setText(f"{clip}   ·   {size / 1e6:.1f} MB" +
                                         (f"   ·   {size / seconds / 1e6:.1f} MB/s" if seconds > .5 else ""))
        elif self.movie and not self.job:
            self.finish_movie()         # stopped on the camera, or at Canon's time limit

    def finish_movie(self):
        movie, self.movie = self.movie, None
        self.submit("Stop movie", movie.stop, lambda files: self.log("Saved " + ", ".join(map(str, files))))

    def leave(self, restore=True):
        """Restore first, then close. The snapshot stays saved if that fails."""
        if self.link:
            self.link.close()
        try:
            if restore and self.setup:
                self.setup.restore()
        finally:
            self.session.close()

    def disconnected(self, result, keep_key=False):
        self.setup = None
        self.session = self.remote = self.link = self.movie = self.lens = self.cards = self.programs = self.health_seen = self.cap = None
        if self.menus:
            self.menus.show([])
        self.health.clear()
        self.health.setToolTip("")
        if not keep_key and getattr(self, "chose_key", False):
            os.environ.pop("CAMERA_MCP_GRANT_KEY_FILE", None)
            self.chose_key = False
        self.info.setText("No camera data")
        self.badge.setText("OFFLINE")
        self.monitor.caption = "Camera offline"
        self.monitor.detail = "Connect a camera to begin"
        self.monitor.update()

    def telemetry(self, state):
        if "settings" in state:
            self.fit_lens(state.get("lens"))
            self.movie_format = state["settings"].get("movie_format")
            self.menu_changed()
            observed = []
            for key, v in state["settings"].items():
                w = self.fields.get(key)
                if w is None or v is None:
                    continue
                if w is self.save_to:
                    self.show_destination(v)
                    continue
                if hasattr(w, "findData"):
                    i = w.findData(int(v) if str(v).lstrip("-").isdigit() else v)
                    if i < 0 and key == "shutter" and str(v).isdigit():
                        # Movie mode reports in-between codes, such as 100 for 1/50.
                        i = next((n for n in range(w.count()) if abs(w.itemData(n) - int(v)) <= 1), -1)
                    w.setCurrentIndex(i)
                    v = w.currentText() if i >= 0 else f"code {v}"
                else:
                    w.setValue(int(v))
                if key in ("iso","shutter","aperture","wb_kelvin","program"):
                    observed.append(("ISO " if key == "iso" else "") + str(v) + (" K" if key=="wb_kelvin" else ""))
            if self.movie_format:
                observed.append(self.movie_format)
            info = [state["mode"].upper(), "LV " + state["liveview"], *observed]
        else:
            info = [state["mode"].upper(), "Movie" if state["movie_mode"] else "Photo",
                    "LV on" if state["live_view"] else "LV off", f'{state["focal_mm"]} mm',
                    f'ISO {state["iso"]}', f'ƒ/{state["aperture"]/10:g}', f'{state["kelvin"]} K']
        self.info.setText("    ·    ".join(info + [battery(state)]))
        if self.menus:
            self.menus.sync()

    def fit_lens(self, limits):
        """Offer only the apertures of the attached lens."""
        if limits == self.lens:
            return
        self.lens = limits
        w = self.fields["aperture"]
        choices = exposure_choices(self.backend.currentData() == "fake")["aperture"]
        w.blockSignals(True)
        w.clear()
        for text, code in choices.items():
            if not limits or limits[0] <= code <= limits[1]:
                w.addItem(text, code)
        w.blockSignals(False)

    def show_destination(self, card):
        """The card is the camera's setting. The PC part is the panel's own."""
        pc = self.prefs.value("photo_to_pc", "")
        kind = "pc" if pc == "only" and self.save_to.findData("pc") >= 0 else card + "+pc" if pc == "copy" else card
        self.save_to.setCurrentIndex(self.save_to.findData(kind))

    def choose_destination(self):
        kind = self.save_to.currentData()
        self.prefs.setValue("photo_to_pc", "only" if kind == "pc" else "copy" if "+" in kind else "")
        if kind != "pc":
            self.call("canon_settings_set", key="file_destination", value=kind[:2])

    def take_photo(self):
        kind, folder = self.save_to.currentData() or "", self.folder.text()
        if "pc" not in kind:
            self.call("photo_capture", destination="card", autofocus=False)
            return
        if not Path(folder).expanduser().is_dir():
            self.log("Choose a PC folder first", True)
            return
        self.pause()
        s, remote, both = self.session, self.remote, "+" in (self.fields["image_quality"].currentText())
        number = {"raw": 1, "raw+large-fine": 2}.get(self.fields["image_quality"].currentData())
        def work():
            if kind == "pc":
                state = idle_state(s.paced)
                if "photo_job" not in state:
                    raise RuntimeError("PC only needs the newer mcpusb module on the camera")
                if state["activity"] != "idle":
                    raise RuntimeError("Stop recording and close the camera menus first")
                remote.took.clear()
                files = remote.shoot_to_pc(folder, lambda: s.paced("camera_state")["photo_job"],
                                           expected=number)
                size, seconds = (sum(x) for x in zip(*remote.took))
                return files + [f"{size / 1e6:.1f} MB in {seconds:.1f} s"]
            path = s.paced("photo_capture", destination="card", autofocus=False)["file"]
            paths = [path]
            if both:
                stem = path.rsplit(".", 1)[0]
                paths = [stem + ".CR2", stem + ".JPG"]
            return [copy_from_card(s, kind[:2], p, folder) for p in paths]
        self.submit("Take photo", work, lambda files: self.log("Saved " + ", ".join(files)))

    def set_program(self, name):
        s, remote = self.session, self.remote
        if not remote:
            self.call("camera_exposure_mode_set", mode=name)
            return
        def work():
            allowed, error = remote.programs(), None
            if name in allowed:
                try:
                    remote.put_program(name)
                except RuntimeError as e:
                    error = e
            return allowed, error, s.inspect()
        def done(result):
            self.programs, error, state = result
            self.telemetry(state)
            now = state["settings"]["program"]
            if now != name:
                self.log(error or "This camera sets the program with its mode dial", True)
            else:
                self.log("Program " + now)
        self.submit("Program", work, done)

    def use_format(self, key):
        self.pause()
        s = self.session
        def done(result):
            state, changed = result
            self.telemetry(state)
            self.menus_moved(changed)
            self.log("Format: " + " · ".join(key))
        self.submit("Set format", lambda: apply_format(s, key), done)

    def refresh_camera(self):
        s = self.session
        if isinstance(s, RawUsbSession):
            self.submit("Read camera", s.refresh_state, self.telemetry)
            return
        def work():
            state = s.inspect()
            menu, entry = access.CAP
            try:
                return state, s.paced("ml_menu_get", menu=menu, entry=entry).get("text")
            except RuntimeError:
                return state, None
        def done(result):
            self.telemetry(result[0])
            self.read_cap(result[1])
        self.submit("Read camera", work, done)

    def call(self, name, **args):
        s = self.session
        title = name.replace("_", " ").capitalize()
        if name in ("camera_mode_set","liveview_disable","camera_restart","photo_capture","photo_burst"):
            self.pause()
        def done(data):
            if name == "canon_settings_set":
                self.log(f'{args["key"]} · confirmed {data.get("observed")}')
            elif not access.LEVEL[name]:
                self.details(data)
            else:
                self.history.appendPlainText(json.dumps(data, ensure_ascii=False, indent=2))
                self.log(title + (f' · {data["file"]}' if data.get("file") else " · done"))
        def command():
            changes = name in ("canon_settings_set","camera_exposure_mode_set","camera_mode_set",
                               "liveview_enable","liveview_disable")
            try:
                result, error = s.paced(name, **args), None
            except RuntimeError as e:
                if not changes:
                    raise
                result, error = None, e     # read back what the camera really has
            return result, error, s.inspect() if changes else None
        def completed(answer):
            result, error, state = answer
            if state:
                self.telemetry(state)
            if error:
                self.log(error, True)
            else:
                done(result)
        self.submit(title, command, completed)

    def toggle_grid(self):
        self.monitor.grid = not self.monitor.grid
        self.monitor.update()

    def toggle_scopes(self):
        self.monitor.scopes = not self.monitor.scopes
        self.monitor.update()

    def pause(self):
        self.playback.finish()
        self.fast_timer.stop()
        self.preview_job = None
        self.monitor.overlay = False
        if self.live and isinstance(self.session, Controller):
            self.io.submit(self.session.close_stream)
        self.fast_session = self.mirror = None
        self.presses = []
        self.keypad.hide()
        self.menu_view.setChecked(False)
        self.monitor.setCursor(Qt.ArrowCursor)
        self.live = False
        self.fast.setEnabled(True)
        self.preview.setText("Preview")
        self.monitor.image = self.monitor.scope = None
        self.monitor.update()
        self.source.setText("STANDBY")
        self.resolution.clear()

    def toggle_preview(self):
        if self.live:
            self.pause()
            return
        self.playback.finish()
        def begin(result):
            if self.fast_session or isinstance(self.session, RawUsbSession):
                self.fast_timer.start(4)
                self.fast_seen = time.monotonic()
            if result:
                self.telemetry(result)
            self.fast.setEnabled(False)
            self.live = True
            self.preview.setText("Pause")
            self.next_frame = 0
        if isinstance(self.session, RawUsbSession):
            self.submit("Webcam", lambda: self.session.set_mode("webcam"), begin)
        elif self.backend.currentData()=="usb" and self.fast.isChecked() and self.mode()!="read-only":
            def connect_fast():
                try:
                    s = RawUsbSession()
                    s.ptp = SharedPTP(self.session.tx)
                    s.set_mode("webcam")
                    return s
                except Exception as error:
                    return error
            def fast_ready(s):
                if isinstance(s, Exception):
                    self.log(f"Fast USB unavailable. Using normal preview. {s}")
                else:
                    self.fast_session = s
                begin(None)
            self.submit("Webcam", connect_fast, fast_ready)
        else:
            begin(None)

    def toggle_menu(self):
        """The camera's own screen in place of the Live View picture."""
        on = self.mirror is None
        self.pause()
        if on:
            self.show_menu()

    def show_menu(self):
        self.playback.finish()
        self.mirror = CameraMenu(self.session.paced, self.session.bulk_read)
        self.live = True
        self.fast.setEnabled(False)
        self.preview.setText("Pause")
        self.menu_view.setChecked(True)
        self.keypad.show()
        self.monitor.setFocusPolicy(Qt.StrongFocus)
        self.monitor.setFocus()
        self.monitor.setCursor(Qt.PointingHandCursor)
        self.next_frame = 0

    def may_press(self):
        """The camera's menu can also format a card, so its buttons need more than Control."""
        if access.allowed(self.mode(), "ui_key"):
            return True
        need = access.needed("ui_key")
        self.confirm(f"The camera’s own menu can do everything, also format a card or clear settings. It needs {need} "
                     f"access.\n\nSwitch from {self.profile.currentText()} to {need}?",
                     lambda: self.profile.setCurrentText(need))
        return access.allowed(self.mode(), "ui_key")

    def press(self, *what):
        if self.mirror and not self.job and self.may_press() and len(self.presses) < 20:
            self.presses.append(what)
            self.next_frame = 0

    def eventFilter(self, watched, event):
        if watched is getattr(self, "monitor", None) and not self.mirror and event.type() == QEvent.KeyPress:
            if self.playback.key(event.key()):
                return True
        if watched is getattr(self, "monitor", None) and self.mirror:
            kind = event.type()
            if kind in (QEvent.MouseButtonPress, QEvent.MouseButtonDblClick) and event.button() == Qt.LeftButton:
                point = picture_point(self.monitor, event.position(), WIDTH, HEIGHT)
                if point:
                    self.press("tap", *point)
                self.monitor.setFocus()
                return True
            if kind == QEvent.Wheel and event.angleDelta().y():
                self.press("key", "wheel_up" if event.angleDelta().y() > 0 else "wheel_down")
                return True
            if kind == QEvent.KeyPress and event.key() in KEYS:
                self.press("key", KEYS[event.key()])
                return True
        return super().eventFilter(watched, event)

    def open_item(self, name, go, stop=False):
        """Go to an item in the camera's menu. The user does the rest on the picture."""
        if not self.session or self.job or not self.may_press():
            return
        if not self.mirror:
            self.pause()
            self.show_menu()
        menu = self.mirror
        def done(_):
            self.next_frame = 0
            self.monitor.setFocus()
            self.log(f"{name} is marked on the camera. Press Set to open or start it." if stop else
                     f"{name} is open on the camera. Click your choice in the picture.")
        self.submit(f"Open {name}", lambda: go(menu), done)

    @staticmethod
    def menu_frame(menu, presses):
        """The buttons pressed since the last picture, then the picture. A refused button leaves the picture alone."""
        refused = None
        try:
            for what, *args in presses:
                (menu.key if what == "key" else menu.tap)(*args)
        except RuntimeError as error:
            refused = str(error)
        if presses:
            menu.wait(.15)
        try:
            return menu.screen()[0], None, refused
        except RuntimeError as error:
            if menu.image is None:
                raise
            return None, None, refused or str(error)

    @staticmethod
    def frame(session):
        if isinstance(session, RawUsbSession):
            image = uyvy_to_qimage(*session.fetch_preview())
        else:
            image = mcp_image(*session.fetch_preview_bytes())
        return image, display_scope(image) if image is not None else None

    def choose_folder(self):
        folder = QFileDialog.getExistingDirectory(self, "PC destination", self.folder.text())
        if folder:
            self.folder.setText(folder)
            self.prefs.setValue("folder", folder)

    def reveal_folder(self):
        QDesktopServices.openUrl(QUrl.fromLocalFile(str(Path(self.folder.text()).expanduser().resolve())))

    def pc_rate(self):
        """Bytes per second of the running take, of the last lossless take, or the highest rate measured so far."""
        if self.routes.currentData() == "direct":
            return stream.SIZE * stream.FPS
        if self.take and self.rate:
            return self.rate
        return float(self.prefs.value("lossless_rate", 87e6))

    def disk(self):
        try:
            free = shutil.disk_usage(Path(self.folder.text()).expanduser()).free
            left = max(0, free - RESERVE) / self.pc_rate()
            left = f"≈ {left/60:.0f} min" if left >= 120 else f"≈ {left:.0f} s"
            self.free.setText(f"{free / 1e9:.1f} GB free" +
                              (f"  ·  {left}" if self.routes.currentData() in ("usb_only","mirror","direct") else ""))
        except OSError:
            self.free.setText("Invalid folder")
        self.next_disk = time.monotonic()+2

    def convert_raw(self):
        src, _ = QFileDialog.getOpenFileName(self, "Indexed direct RAW", self.folder.text(), "Bayer (*.raw)")
        if src:
            path = Path(src)
            target, _ = QFileDialog.getSaveFileName(self, "New uncompressed MLV", str(path.with_suffix(".MLV")), "MLV (*.MLV)")
            if target:
                self.submit("Verify and export", lambda: stream.export_mlv(path, Path(target)), self.details)

    def open_mlv(self):
        clip, _ = QFileDialog.getOpenFileName(self, "Open in MLV App", self.folder.text(), "MLV (*.MLV *.mlv)")
        if not clip:
            return
        app = self.prefs.value("mlvapp") or shutil.which("mlvapp") or str(Path.home()/"MLV-App/platform/qt/mlvapp")
        if not os.access(app, os.X_OK):
            app, _ = QFileDialog.getOpenFileName(self, "Locate MLV App executable")
        process = QProcess()
        process.setProgram(app)
        process.setArguments([clip])
        from PySide6.QtCore import QProcessEnvironment
        env = QProcessEnvironment.systemEnvironment()
        env.remove("CAMERA_MCP_GRANT_KEY_FILE")
        process.setProcessEnvironment(env)
        if app and process.startDetached()[0]:
            self.prefs.setValue("mlvapp", app)
        elif app:
            self.log("MLV App failed to launch", True)

    def start_full_raw(self):
        try:
            recorder = FullRaw(self.folder.text(), self.mic.recording())
        except ValueError as error:
            self.log(error, True)
            return
        if not self.mic.source:
            self.log("No microphone chosen. The video will have no sound.")
        self.reconnect = bool(self.session)

        def begin(result):
            if self.reconnect:
                self.disconnected(result, keep_key=True)
            try:
                recorder.start()
            except OSError as error:
                self.log(f"Could not start the RAW recorder: {error}", True)
                self.end_full_raw()
                return
            self.full_raw = recorder
            self.log("Starting the RAW recorder…")
            self.configure()

        if not self.reconnect:
            begin(None)
        elif self.mode() == "read-only":
            self.submit("Disconnect", lambda: self.leave(restore=False), begin)
        else:
            prepare = self.usb_work("full_raw")
            def handover():
                prepare()
                self.leave(restore=False)
            self.submit("Set up camera for RAW", handover, begin)

    def end_full_raw(self):
        video = self.full_raw.finished_video if self.full_raw else None
        self.full_raw = None
        self.monitor.overlay = False
        self.monitor.image = None
        self.source.setText("STANDBY")
        self.resolution.clear()
        self.monitor.caption, self.monitor.detail = "Camera offline", "Connect a camera to begin"
        self.monitor.update()
        self.disk()
        self.configure()
        if self.reconnect:
            self.connect_camera()
        self.pending_video = video

    def record(self):
        if self.full_raw:
            self.full_raw.stop()
            self.configure()
            return
        if self.take:
            if self.take.lossless and not self.take.usb_only and isinstance(self.session, RawUsbSession):
                self.confirm("Interrupt the PC mirror? The card keeps recording. For a complete file stop on the camera.",
                             self.take.stop.set)
            else:
                self.take.stop.set()
            self.configure()
            return
        if self.link and self.link.active:
            self.movie = self.movie or UsbMovie(self.session, self.link)
            self.finish_movie()
            return
        if self.card_id:
            def ended(result):
                self.card_id = None
                self.source.setText("STANDBY")
                self.details(result)
            def stop():
                result = self.session.call_tool("video_stop", {"recording_id": self.card_id})
                if not result["ok"]:
                    status = self.session.invoke("video_status")
                    if status["state"] != "idle" or status.get("start_pending"):
                        raise RuntimeError(f"Check camera REC · {result['error']}")
                    return {"camera_idle": True, "clip_unconfirmed": result["error"]}
                return result["result"]
            self.submit("Stop card take", stop, ended)
            return
        kind = self.routes.currentData()
        last = self.monitor.image if self.live and not self.mirror else None
        self.pause()
        self.clock.setText("00:00:00")
        if kind == "full_raw":
            self.monitor.image = last
            self.start_full_raw()
            return
        if kind == "canon_usb":
            if not self.link:
                self.log("Connect with Control access first.", True)
                return
            movie = UsbMovie(self.session, self.link)
            def recording(_):
                self.movie = movie
            self.submit("Start movie", movie.start, recording)
            return
        if kind in ("canon", "ml_raw"):
            def began(data):
                self.card_id = data["recording_id"]
                self.source.setText("REC   /   CARD")
                self.started = time.monotonic()
            self.submit("Start card take", lambda: self.session.invoke("video_start", backend=kind), began)
            return
        try:
            t = Take(self.folder.text(), kind=="mirror", self.backend.currentData()=="fake", usb_only=kind=="usb_only",
                     sound=self.mic.recording() if kind in ("usb_only", "mirror") else None)
        except ValueError as err:
            self.log(err, True)
            return
        if kind == "usb_only" and self.setup and self.setup.route != kind and self.mode() != "read-only":
            def start(result):
                self.telemetry(result[0])
                self.menus_moved(result[1])
                self.start_take(t)
            self.submit("Set up camera for 1080p", self.usb_work(kind), start)
            return
        self.start_take(t)

    def start_take(self, t):
        self.take = t
        self.started = self.rate = 0
        self.stats_label.setText(t.path.name)
        limit = self.limit.value() if isinstance(self.session, RawUsbSession) else 0
        self.submit("PC take " + str(t.path), lambda: t.run(self.session, limit), self.saved)

    def saved(self, report):
        t = self.take
        missing = report.get("missing_time_slots", report.get("estimated_skips", 0))
        gaps = report.get("missing_ordinals", 0)
        size = f'{report["width"]} × {report["height"]}' if t.lossless else "1824 × 774"
        if t.lossless and not t.simulate and report["frames"] >= 250:
            self.prefs.setValue("lossless_rate", report["video_bytes"] / report["frames"] * 25 + 96000)
        self.stats_label.setText(f'{size}   ·   {report["frames"]} frames   ·   {missing} estimated skips')
        warning = report.get("warning") or ("Check card stop" if not report.get("card_stop", {}).get("ok",True) else "")
        self.history.appendPlainText(f"{t.path}\n" + json.dumps(report, indent=2))
        self.log(f"{t.path.name}   ·   {gaps} missing ordinals   ·   {missing} estimated skips   {warning}",
                 bool(missing or gaps or warning))
        if "sound" in report:
            matched = " · matched to the camera's own sound" if report["sound"].get("camera_sound") else ""
            self.log("Sound: " + t.path.with_suffix(".wav").name + matched)
            for message in report["sound"]["warnings"]:
                self.log(message, True)
        if "sound_error" in report:
            self.log("Sound: " + report["sound_error"], True)

    def tick(self):
        now = time.monotonic()
        if not self.full_raw and now >= self.next_disk:
            self.disk()
        self.preview_tick()
        if self.pending_video and not self.job:
            self.playback.open(self.pending_video)
            self.pending_video = None
        self.playback.tick()
        self.watch_health(now)
        self.watch_movies(now)
        self.night.tick(now)
        self.mic.tick(now)
        if self.full_raw and self.full_raw.tick(self):
            self.end_full_raw()
        if self.take:
            t = self.take
            self.source.setText(t.phase)
            if t.geometry:
                self.resolution.setText(f"{t.geometry[0]} × {t.geometry[1]}   ·   LJ92")
            if t.decoded:
                self.monitor.image, self.monitor.scope = t.decoded.pop(), t.scope
                self.monitor.update()
            while t.sound_blocks:
                t.sound.add(t.sound_blocks.popleft())
                self.monitor.sound = True
            if self.monitor.sound:
                self.monitor.sound = (*t.sound.read(now), t.sound.clipped)
            if t.latest:
                n, size, skips, img = t.latest.pop()
                if n and not self.started:
                    self.started = now
                if img is not None:
                    self.monitor.image = img
                    self.monitor.update()
                    self.resolution.setText("1824 × 774   ·   Bayer")
                    self.source.setText("REC   /   PC")
                elapsed = now-self.started
                rate = f"   ·   {size/elapsed/1e6:.1f} MB/s" if self.started and elapsed>0.5 else ""
                if self.started and elapsed > 2:
                    self.rate = size / elapsed
                self.stats_label.setText(f"{n} frames   ·   {size/1e6:.1f} MB" + rate +
                                    (f"   ·   ≈{skips} skips" if skips is not None else ""))
            self.monitor.caption = t.phase
            self.monitor.detail = (t.monitor_error if t.lossless else "") or t.path.name
            self.monitor.update()
        if (self.take or self.card_id or self.link_clip) and self.started:
            sec = int(now-self.started)
            self.clock.setText(f"{sec//3600:02}:{sec//60%60:02}:{sec%60:02}")
        if self.job and self.job[0].done():
            future, title, done = self.job
            take = self.take
            self.job = None
            try:
                result = future.result()
                self.log(title + " complete")
                if done:
                    done(result)
            except Exception as error:
                if title in ("Connect", "Disconnect"):
                    self.disconnected(None)
                hint = " · Check REC on body and keep any partial file." if self.take or "card take" in title else ""
                if self.take and self.take.usb_only:
                    hint = " · USB only. Check the PC folder for a partial take."
                self.log(str(error)+hint, True)
            finally:
                if take:
                    self.take = None
                    self.source.setText("STANDBY")
                    self.monitor.caption = "Monitor ready"
                    self.monitor.detail = "Start preview in movie Live View"
                    self.monitor.image = self.monitor.scope = self.monitor.sound = None
                    self.monitor.update()
                self.configure()

    def preview_tick(self):
        now = time.monotonic()
        if self.preview_job and self.preview_job.done():
            f, self.preview_job = self.preview_job, None
            if self.live:
                try:
                    img, scope, *note = f.result()
                    if note and note[0]:
                        self.log(note[0], True)
                    if img is not None:
                        self.fast_seen = now
                        self.monitor.image, self.monitor.scope = img, scope
                        self.monitor.update()
                        self.source.setText("CAMERA SCREEN" if self.mirror else "LIVE")
                        self.resolution.setText(f"{img.width()} × {img.height()}")
                except Exception as e:
                    if self.fast_session and not getattr(self.session.tx, "broken", False) and now < self.fast_seen + 2:
                        self.next_frame = now + .05     # the camera refuses single pictures when its memory is short
                    elif self.fast_session:
                        self.fast_session = None
                        self.fast_timer.stop()
                        self.log(f"Fast USB unavailable. Using normal preview. {e}")
                    else:
                        self.pause()
                        self.log(e, True)
        if self.live and not self.job and not self.preview_job and now >= self.next_frame:
            if self.mirror:
                presses, self.presses = self.presses, []
                self.preview_job = self.io.submit(self.menu_frame, self.mirror, presses)
            else:
                self.preview_job = self.io.submit(self.frame, self.fast_session or self.session)
            self.next_frame = now + (0.25 if self.mirror else 1/30 if self.fast_session or isinstance(self.session, RawUsbSession) else 0.51)

    def watch_health(self, now):
        if self.health_job and self.health_job.done():
            f, self.health_job = self.health_job, None
            if self.session:
                try:
                    m = f.result()
                    self.cards = m["cards"]
                    self.health_seen = m
                    text, tip = metrics.html(m)
                    self.health.setText(text)
                    self.health.setToolTip(tip)
                except Exception as error:
                    self.next_health = now + 10
                    self.health.setText("Camera values not available")
                    self.health.setToolTip(str(error))
        if isinstance(self.session, Controller) and not self.job and not self.health_job and now >= self.next_health:
            # A card recording keeps the cards busy, so their free space waits until it ends.
            fresh = self.cards is None or now >= self.next_cards and not self.card_id and not self.link_clip
            if fresh:
                self.next_cards = now + metrics.CARDS_EVERY
            self.health_job = self.io.submit(metrics.read, self.session.paced, None if fresh else self.cards)
            self.next_health = now + metrics.EVERY

    def closeEvent(self, event):
        if self.card_id and not self.job:
            if QMessageBox.question(self, "5D IV", "Leave card REC unmanaged and exit? Check the camera before unplugging.",
                                    QMessageBox.Yes | QMessageBox.No, QMessageBox.No) == QMessageBox.Yes:
                self.card_id = None
        if self.full_raw or self.job or self.card_id or self.link and self.link.active:
            self.log("Stop recording and wait for the current operation to finish before closing.", True)
            event.ignore()
            return
        if not self.night.may_close():
            event.ignore()
            return
        self.timer.stop()
        self.pause()
        self.mic.close()
        for player in self.playback.stopping:
            player.close()
        if self.session:
            self.io.submit(self.leave)
        self.io.shutdown(wait=True)
        event.accept()
