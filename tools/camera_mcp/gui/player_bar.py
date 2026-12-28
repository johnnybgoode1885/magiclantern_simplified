"""Playback controls for the existing monitor."""
from pathlib import Path

from PySide6.QtCore import Qt
from PySide6.QtWidgets import QFileDialog, QMenu, QSlider, QToolButton, QWidget

from .player import Player
from .widgets import button, label, row


def minutes(seconds):
    seconds = int(seconds)
    return f"{seconds // 60}:{seconds % 60:02}"


class Timeline(QSlider):
    def point(self, event):
        self.setValue(round(self.maximum() * event.position().x() / max(1, self.width() - 1)))

    def mousePressEvent(self, event):
        if event.button() == Qt.LeftButton:
            self.setSliderDown(True)
            self.point(event)

    def mouseMoveEvent(self, event):
        if self.isSliderDown():
            self.point(event)

    def mouseReleaseEvent(self, event):
        if self.isSliderDown():
            self.point(event)
            self.setSliderDown(False)


class PlayerBar(QWidget):
    def __init__(self, window):
        super().__init__()
        self.w = window
        self.player = self.last = None
        self.stopping = []
        self.button = QToolButton()
        self.button.setText("Play video…")
        self.button.setToolTip("Choose a video on this PC. Press Play to hear the sound.")
        self.button.clicked.connect(self.choose)
        self.play = button("Play", self.toggle, tip="Play or pause. Space when the picture has focus.")
        self.slider = Timeline(Qt.Horizontal)
        self.slider.setToolTip("Click or drag to a time. On the picture, Left and Right skip five seconds.")
        self.slider.sliderReleased.connect(self.jump)
        self.slider.actionTriggered.connect(lambda _: self.jump() if not self.slider.isSliderDown() else None)
        self.time = label("", "muted")
        self.time.setToolTip("Position and length in minutes and seconds")
        self.volume = QSlider(Qt.Horizontal)
        self.volume.setToolTip("Playback volume. This does not change the recording.")
        self.volume.setRange(0, 100)
        self.volume.setFixedWidth(110)
        self.volume.setValue(window.prefs.value("volume", 80, type=int))
        self.volume.valueChanged.connect(self.adjust)
        self.stop = button("Close", self.finish, tip="Close this video and return to the camera")
        self.setLayout(row(self.play, self.slider, self.time, label("Volume"), self.volume, self.stop))
        self.layout().setContentsMargins(0, 0, 0, 0)
        self.hide()

    def saved(self, path):
        if not self.last:
            menu = QMenu(self.button)
            menu.addAction("Open another…", self.browse).setToolTip("Choose another video on this PC")
            self.button.setMenu(menu)
            self.button.setPopupMode(QToolButton.MenuButtonPopup)
            self.button.setText("Play last take")
        self.last = Path(path)
        self.button.setToolTip(f"Open {self.last.name}. Use the arrow to choose another video.")

    def choose(self):
        if self.last:
            self.open(self.last)
        else:
            self.browse()

    def browse(self):
        name, _ = QFileDialog.getOpenFileName(self.w, "Play video", self.w.folder.text(),
                                              "Videos (*.mp4 *.MP4 *.mov *.MOV *.mkv *.MKV *.avi *.AVI)")
        if name:
            self.open(name)

    def open(self, path):
        w = self.w
        if not self.button.isEnabled():
            return
        w.pause()
        self.player = Player(path)
        self.player.volume = self.volume.value() / 100
        self.reported = ""
        w.monitor.caption = w.monitor.detail = ""
        w.monitor.setFocusPolicy(Qt.StrongFocus)
        self.show()
        w.monitor.setFocus()
        w.source.setText("PLAYBACK")
        self.tick()

    def adjust(self, value):
        self.w.prefs.setValue("volume", value)
        if self.player:
            self.player.volume = value / 100

    def jump(self):
        if self.player:
            self.player.seek(self.slider.sliderPosition() / 1000)

    def toggle(self):
        p = self.player
        if p:
            p.pause() if p.playing else p.play()
            self.w.monitor.setFocus()

    def key(self, key):
        if not self.player or not self.isEnabled():
            return False
        if key == Qt.Key_Space:
            self.toggle()
        elif key in (Qt.Key_Left, Qt.Key_Right):
            self.player.seek(self.player.position + (5 if key == Qt.Key_Right else -5))
        else:
            return False
        return True

    def tick(self):
        self.stopping = [p for p in self.stopping if p.worker.is_alive()]
        p, w = self.player, self.w
        if not p:
            return
        if p.error:
            w.log(p.error, True)
            self.finish()
            return
        if p.note and not self.reported:
            self.reported = p.note
            w.log(p.note)
        picture = p.take()
        if picture is not None:
            w.monitor.image = picture
            w.monitor.update()
        if p.duration:
            w.resolution.setText(f"{p.path.name} · {p.width} × {p.height} · {p.fps:.3f}".rstrip("0").rstrip(".") + " fps")
        self.play.setText("Pause" if p.playing else "Play")
        self.slider.setMaximum(round(p.duration * 1000))
        if not self.slider.isSliderDown():
            self.slider.setValue(round(p.position * 1000))
        self.time.setText(f"{minutes(self.slider.value()/1000)} / {minutes(p.duration)}")

    def finish(self):
        if self.player:
            self.player.close(wait=False)
            self.stopping.append(self.player)
            self.player = None
            self.hide()
            w = self.w
            w.monitor.image = None
            w.monitor.caption, w.monitor.detail = (("Monitor ready", "Start preview in movie Live View") if w.session else
                                                   ("Camera offline", "Connect a camera to begin"))
            w.monitor.update()
            w.source.setText("STANDBY")
            w.resolution.clear()
