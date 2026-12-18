"""Qt operator console: MCP tools + rawusb preview/control."""
from __future__ import annotations

import traceback
from typing import Any

from PySide6.QtCore import Qt, QTimer, QThread, Signal, Slot
from PySide6.QtGui import QPixmap, QFont
from PySide6.QtWidgets import (
    QMainWindow,
    QWidget,
    QHBoxLayout,
    QVBoxLayout,
    QLabel,
    QPushButton,
    QComboBox,
    QTextEdit,
    QFrame,
    QGridLayout,
    QSizePolicy,
    QMessageBox,
    QSplitter,
)

from .preview import jpeg_or_placeholder, uyvy_to_qimage
from .session import CameraSession
from .rawusb_session import RawUsbSession


class Worker(QThread):
    done = Signal(object)
    failed = Signal(str)

    def __init__(self, fn, parent=None):
        super().__init__(parent)
        self._fn = fn

    def run(self):
        try:
            self.done.emit(self._fn())
        except Exception as exc:
            self.failed.emit(f"{exc}\n{traceback.format_exc(limit=4)}")


class MainWindow(QMainWindow):
    def __init__(
        self,
        backend: str = "fake",
        profile: str = "read-only",
        device: str | None = None,
        path: str | None = None,
    ):
        super().__init__()
        self.setWindowTitle("5D4 Console")
        self.resize(1280, 800)
        self._backend = backend
        self._profile = profile
        self._device = device
        self._usb_path = path
        self._mcp: CameraSession | None = None
        self._raw: RawUsbSession | None = None
        self._path = "rawusb" if backend == "rawusb" else "mcp"
        self._busy = False
        self._preview_timer = QTimer(self)
        self._preview_timer.setInterval(80)
        self._preview_timer.timeout.connect(self._tick_preview)
        self._build()
        self._apply_style()

    def _build(self) -> None:
        root = QWidget()
        self.setCentralWidget(root)
        layout = QHBoxLayout(root)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(0)

        # Hero preview plane
        self.preview = QLabel()
        self.preview.setObjectName("preview")
        self.preview.setAlignment(Qt.AlignmentFlag.AlignCenter)
        self.preview.setMinimumSize(720, 480)
        self.preview.setSizePolicy(QSizePolicy.Policy.Expanding, QSizePolicy.Policy.Expanding)
        self.preview.setPixmap(QPixmap.fromImage(jpeg_or_placeholder(b"", label="5D Mark IV")))

        # Side rail
        rail = QFrame()
        rail.setObjectName("rail")
        rail.setFixedWidth(340)
        rail_l = QVBoxLayout(rail)
        rail_l.setContentsMargins(20, 24, 20, 24)
        rail_l.setSpacing(12)

        brand = QLabel("5D4")
        brand.setObjectName("brand")
        subtitle = QLabel("Local console")
        subtitle.setObjectName("subtitle")
        rail_l.addWidget(brand)
        rail_l.addWidget(subtitle)

        self.path_box = QComboBox()
        self.path_box.addItem("RawUSB (direct)", "rawusb")
        self.path_box.addItem("MCP fake", "mcp-fake")
        self.path_box.addItem("MCP USB", "mcp-usb")
        if self._backend == "fake":
            self.path_box.setCurrentIndex(1)
        elif self._backend == "usb":
            self.path_box.setCurrentIndex(2)
        else:
            self.path_box.setCurrentIndex(0)
        rail_l.addWidget(self._field("Connector", self.path_box))

        self.status = QLabel("Disconnected")
        self.status.setObjectName("status")
        self.status.setWordWrap(True)
        rail_l.addWidget(self.status)

        grid = QGridLayout()
        grid.setSpacing(8)
        self.btn_connect = QPushButton("Connect")
        self.btn_connect.clicked.connect(self.on_connect)
        self.btn_preview = QPushButton("Start preview")
        self.btn_preview.clicked.connect(self.on_preview_toggle)
        self.btn_preview.setEnabled(False)
        grid.addWidget(self.btn_connect, 0, 0, 1, 2)
        grid.addWidget(self.btn_preview, 1, 0, 1, 2)
        rail_l.addLayout(grid)

        self.mode_box = QComboBox()
        for m in ("ptp", "files", "raw", "webcam"):
            self.mode_box.addItem(m, m)
        self.mode_box.setCurrentText("webcam")
        self.btn_mode = QPushButton("Set bridge mode")
        self.btn_mode.clicked.connect(self.on_set_mode)
        rail_l.addWidget(self._field("RawUSB mode", self.mode_box))
        rail_l.addWidget(self.btn_mode)

        actions = QGridLayout()
        actions.setSpacing(8)
        for i, (label, cmd) in enumerate(
            (
                ("LV on", "photo-on"),
                ("LV off", "photo-off"),
                ("Menu on", "menu-on"),
                ("Menu off", "menu-off"),
                ("Photo", "mcp-photo"),
                ("Refresh", "refresh"),
            )
        ):
            b = QPushButton(label)
            b.clicked.connect(lambda _=False, c=cmd: self.on_action(c))
            actions.addWidget(b, i // 2, i % 2)
        rail_l.addLayout(actions)

        self.telemetry = QLabel("—")
        self.telemetry.setObjectName("telemetry")
        self.telemetry.setWordWrap(True)
        rail_l.addWidget(self.telemetry)

        self.log = QTextEdit()
        self.log.setReadOnly(True)
        self.log.setObjectName("log")
        self.log.setMaximumHeight(180)
        rail_l.addWidget(self.log, 1)

        split = QSplitter()
        split.addWidget(self.preview)
        split.addWidget(rail)
        split.setStretchFactor(0, 1)
        split.setStretchFactor(1, 0)
        layout.addWidget(split)

    def _field(self, title: str, widget: QWidget) -> QWidget:
        box = QWidget()
        v = QVBoxLayout(box)
        v.setContentsMargins(0, 0, 0, 0)
        v.setSpacing(4)
        lab = QLabel(title)
        lab.setObjectName("fieldLabel")
        v.addWidget(lab)
        v.addWidget(widget)
        return box

    def _apply_style(self) -> None:
        self.setStyleSheet(
            """
            QMainWindow, QWidget { background: #0f1215; color: #e8ecef; font-family: "IBM Plex Sans", "DejaVu Sans", sans-serif; }
            #preview { background: #07090b; border: none; }
            #rail { background: #161b20; border-left: 1px solid #2a323a; }
            #brand { font-size: 36px; font-weight: 700; letter-spacing: 2px; color: #f4f7f8; }
            #subtitle { font-size: 13px; color: #8b969e; margin-bottom: 12px; }
            #fieldLabel { font-size: 11px; color: #8b969e; text-transform: uppercase; letter-spacing: 1px; }
            #status { color: #7dd3c0; font-size: 13px; min-height: 40px; }
            #telemetry { color: #b7c2c9; font-size: 12px; line-height: 1.35; }
            #log { background: #0f1215; border: 1px solid #2a323a; color: #9aa5ad; font-family: "IBM Plex Mono", "DejaVu Sans Mono", monospace; font-size: 11px; }
            QComboBox, QPushButton {
                background: #222a31; border: 1px solid #354049; border-radius: 6px;
                padding: 8px 12px; color: #e8ecef;
            }
            QPushButton:hover { background: #2b343c; border-color: #7dd3c0; }
            QPushButton:disabled { color: #5c666e; }
            QComboBox::drop-down { border: none; }
            """
        )

    def _append(self, msg: str) -> None:
        self.log.append(msg)

    def _run(self, fn, on_ok) -> None:
        if self._busy:
            return
        self._busy = True
        worker = Worker(fn, self)

        def ok(result):
            self._busy = False
            on_ok(result)

        def bad(err):
            self._busy = False
            self._append(err.splitlines()[0])
            QMessageBox.warning(self, "5D4 Console", err.splitlines()[0])

        worker.done.connect(ok)
        worker.failed.connect(bad)
        worker.start()
        self._worker = worker

    @Slot()
    def on_connect(self) -> None:
        key = self.path_box.currentData()
        self._preview_timer.stop()
        self.btn_preview.setText("Start preview")

        def work():
            if self._mcp:
                self._mcp.close()
                self._mcp = None
            if self._raw:
                self._raw.close()
                self._raw = None
            if key == "rawusb":
                self._path = "rawusb"
                sess = RawUsbSession()
                state = sess.connect()
                self._raw = sess
                return ("rawusb", state, sess.logs())
            backend = "fake" if key == "mcp-fake" else "usb"
            self._path = "mcp"
            sess = CameraSession(
                backend=backend,
                profile=self._profile,
                device=self._device,
                path=self._usb_path,
                auto_grant=self._profile != "read-only",
            )
            hello = sess.connect()
            self._mcp = sess
            return ("mcp", hello, sess.logs())

        def done(result):
            kind, info, logs = result
            for line in logs[-8:]:
                self._append(line)
            if kind == "rawusb":
                self.status.setText(
                    f"RawUSB · mode {info.get('mode')} · LV {info.get('live_view')} · "
                    f"batt {info.get('battery_bars')} · temp raw {info.get('efic_temp_raw')}"
                )
                self._show_telemetry(info)
            else:
                self.status.setText(
                    f"MCP · {info.get('platform')} · boot {info.get('boot_id')} · "
                    f"serial {info.get('serial')}"
                )
                self._show_telemetry(info)
            self.btn_preview.setEnabled(True)

        self._run(work, done)

    def _show_telemetry(self, info: dict[str, Any]) -> None:
        keys = (
            "mode", "live_view", "movie_mode", "recording", "battery_bars",
            "efic_temp_raw", "focal_mm", "focus_cm", "iso", "shutter", "aperture",
            "platform", "boot_id", "serial",
        )
        lines = [f"{k}: {info[k]}" for k in keys if k in info and info[k] is not None]
        self.telemetry.setText("\n".join(lines) or "—")

    @Slot()
    def on_preview_toggle(self) -> None:
        if self._preview_timer.isActive():
            self._preview_timer.stop()
            self.btn_preview.setText("Start preview")
            if self._mcp:
                try:
                    self._mcp.close_stream()
                except Exception:
                    pass
            return
        self.btn_preview.setText("Stop preview")
        self._preview_timer.start()

    @Slot()
    def _tick_preview(self) -> None:
        if self._busy:
            return

        def work():
            if self._path == "rawusb" and self._raw:
                pixels, width, height, pitch = self._raw.fetch_preview()
                return ("uyvy", pixels, width, height, pitch, None)
            if self._mcp:
                data, meta = self._mcp.fetch_preview_bytes()
                return ("mcp", data, meta.get("width") or 960, meta.get("height") or 640, 0, meta)
            raise RuntimeError("not connected")

        def done(result):
            kind = result[0]
            if kind == "uyvy":
                _, pixels, width, height, pitch, _ = result
                img = uyvy_to_qimage(pixels, width, height, pitch)
            else:
                _, data, w, h, _, meta = result
                if not data:
                    return
                meta = meta or {}
                fmt = meta.get("format") or ""
                truncated = bool(meta.get("truncated"))
                if fmt == "yuv" or (isinstance(data, (bytes, bytearray, memoryview)) and len(data) >= 4 and data[:2] != b"\xff\xd8"):
                    pitch = int(meta.get("pitch") or (int(w) * 2))
                    # Camera may return a truncated strip when the MCP stage buffer is smaller than one frame.
                    rows = int(h)
                    if pitch > 0 and len(data) < pitch * rows:
                        rows = max(1, len(data) // pitch)
                    img = uyvy_to_qimage(memoryview(data), int(w), rows, pitch)
                    if truncated or rows != int(h):
                        self._append(f"MCP preview truncated to {rows}px of {h} (stage buffer)")
                else:
                    label = "MCP preview (truncated)" if truncated else "MCP preview"
                    img = jpeg_or_placeholder(data, int(w), int(h), label=label)
            pix = QPixmap.fromImage(img)
            self.preview.setPixmap(
                pix.scaled(
                    self.preview.size(),
                    Qt.AspectRatioMode.KeepAspectRatio,
                    Qt.TransformationMode.SmoothTransformation,
                )
            )

        # Run preview sync on timer thread briefly — USB under lock; keep short
        try:
            done(work())
        except Exception as exc:
            self._append(str(exc))
            self._preview_timer.stop()
            self.btn_preview.setText("Start preview")

    @Slot()
    def on_set_mode(self) -> None:
        if not self._raw:
            QMessageBox.information(self, "5D4 Console", "Connect RawUSB first")
            return
        mode = self.mode_box.currentData()

        def work():
            return self._raw.set_mode(mode)

        def done(state):
            self._show_telemetry(state)
            self.status.setText(f"RawUSB · mode {state.get('mode')}")
            self._append(f"mode {state.get('mode')}")

        self._run(work, done)

    @Slot()
    def on_action(self, cmd: str) -> None:
        if cmd == "refresh":
            def work():
                if self._raw:
                    return self._raw.refresh_state()
                if self._mcp:
                    return self._mcp.call_tool("camera_info", {})
                raise RuntimeError("not connected")

            def done(info):
                if isinstance(info, dict) and info.get("ok") is not None:
                    body = info.get("result") or {}
                    self._show_telemetry(body if isinstance(body, dict) else {})
                else:
                    self._show_telemetry(info if isinstance(info, dict) else {})

            self._run(work, done)
            return

        if cmd == "mcp-photo":
            if not self._mcp:
                QMessageBox.information(self, "5D4 Console", "Connect MCP first")
                return

            def work():
                return self._mcp.call_tool("photo_capture", {"destination": "card", "autofocus": True})

            def done(res):
                self._append(str(res.get("result") or res.get("error")))

            self._run(work, done)
            return

        if not self._raw:
            QMessageBox.information(self, "5D4 Console", "Connect RawUSB for remote LV/menu")
            return

        def work():
            return self._raw.remote(cmd)

        def done(res):
            self._append(f"{cmd}: {res}")
            try:
                self._show_telemetry(self._raw.refresh_state())
            except Exception:
                pass

        self._run(work, done)

    def closeEvent(self, event) -> None:
        self._preview_timer.stop()
        if self._mcp:
            self._mcp.close()
        if self._raw:
            self._raw.close()
        super().closeEvent(event)
