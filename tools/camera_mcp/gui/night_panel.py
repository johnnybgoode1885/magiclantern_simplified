"""The Night Sight button: pick photos on the camera or on this PC, merge them, show the picture."""
import threading
import time
from pathlib import Path

from PySide6.QtCore import QSize, Qt
from PySide6.QtGui import QImageReader
from PySide6.QtWidgets import QDialog, QDialogButtonBox, QFileDialog, QListWidget, QListWidgetItem, QMenu, QMessageBox, QVBoxLayout

from . import night_sight
from .widgets import button, label


def read_picture(path):
    """A finished picture, small enough for the panel."""
    reader = QImageReader(str(path))
    reader.setScaledSize(reader.size().scaled(QSize(1920, 1280), Qt.KeepAspectRatio))
    return reader.read()


class ChooseSets(QDialog):
    def __init__(self, parent, sets, folder):
        super().__init__(parent)
        self.setWindowTitle("Night Sight photos on the camera")
        self.resize(560, 380)
        box = QVBoxLayout(self)
        box.addWidget(label("Choose the series to merge. Their photos are copied to this PC and stay on the card.", "muted", True))
        self.list = QListWidget()
        for i, s in enumerate(sets):
            item = QListWidgetItem(str(s))
            item.setFlags(Qt.ItemIsUserCheckable | Qt.ItemIsEnabled)
            item.setCheckState(Qt.Unchecked if i else Qt.Checked)
            self.list.addItem(item)
        box.addWidget(self.list)
        box.addWidget(label(f"Saved in {folder}", "muted", True))
        buttons = QDialogButtonBox(QDialogButtonBox.Ok | QDialogButtonBox.Cancel)
        buttons.button(QDialogButtonBox.Ok).setText("Copy and merge")
        buttons.accepted.connect(self.accept)
        buttons.rejected.connect(self.reject)
        box.addWidget(buttons)
        self.sets = sets

    def chosen(self):
        return [s for i, s in enumerate(self.sets) if self.list.item(i).checkState() == Qt.Checked]


class NightPanel:
    def __init__(self, window):
        self.w, self.merge, self.copying, self.stop = window, None, None, threading.Event()
        self.button = button("Night Sight…", lambda: None,
                             tip="Merge Night Sight photos on this PC, from the camera’s cards or from a folder.\n"
                                 "Each series becomes a DNG and a JPG in the PC folder. The photos are not changed.")
        menu = QMenu(self.button)
        self.camera = menu.addAction("From the camera…", self.from_camera)
        self.files = menu.addAction("Choose photos…", self.from_files)
        self.whole = menu.addAction("Choose a folder…", self.from_folder)
        menu.addSeparator()
        self.end = menu.addAction("Stop", self.cancel)
        self.button.setMenu(menu)
        self.connected = False
        self.configure(False)

    def busy(self):
        return bool(self.merge or self.copying)

    def configure(self, connected):
        self.connected = connected
        self.camera.setEnabled(connected and not self.busy())
        for action in (self.files, self.whole):
            action.setEnabled(not self.busy())
        self.end.setEnabled(self.busy())

    def output(self):
        folder = Path(self.w.folder.text()).expanduser()
        if folder.is_dir():
            return folder
        self.w.log("Choose a PC folder first", True)

    def from_camera(self):
        folder, session = self.output(), self.w.session
        if not folder:
            return
        self.w.pause()
        def found(result):
            sets, notes = result
            for text in notes:
                self.w.log(text)
            if not sets:
                self.w.log("No Night Sight series on the cards. Shoot with After shooting set to Merge later on PC. "
                           "Other photos: Choose photos.", True)
                return
            dialog = ChooseSets(self.w, sets, folder)
            picked = dialog.chosen() if dialog.exec() == QDialog.Accepted else []
            if picked and self.w.session is session:
                self.copy(session, picked, folder)
        self.w.submit("Look for Night Sight photos", lambda: night_sight.on_cards(session), found)

    def copy(self, session, sets, folder):
        self.stop.clear()
        self.copying = ["Copying"]
        def work():
            try:
                return night_sight.fetch(session, sets, folder, self.stop, lambda text: self.copying.__setitem__(0, text))
            except Exception as error:
                return error
        def done(result):
            self.copying = None
            if isinstance(result, Exception):
                self.w.log(result, True)
                self.w.configure()
            else:
                self.start(night_sight.Merge(folder, result))
        self.w.submit("Copy Night Sight photos", work, done)

    def from_files(self):
        folder = self.output()
        if not folder:
            return
        files, _ = QFileDialog.getOpenFileNames(self.w, "All photos of one series, its HDR_ list, or NSGT files", str(folder),
                                                "Night Sight (*.CR2 *.cr2 HDR_*.TXT NSGT*.MLV NSGT*.mlv)")
        if files:
            try:
                self.start(night_sight.Merge(folder, night_sight.chosen(files)))
            except (OSError, RuntimeError) as error:
                self.w.log(error, True)

    def from_folder(self):
        folder = self.output()
        if not folder:
            return
        source = QFileDialog.getExistingDirectory(self.w, "Folder with photos. Shots in a row with equal settings are merged", str(folder))
        if source:
            self.start(night_sight.Merge(folder, source=source))

    def start(self, merge):
        self.merge = merge
        merge.start()
        self.w.configure()

    def cancel(self):
        self.stop.set()
        if self.merge:
            self.merge.stop()

    def tick(self, now):
        m = self.merge
        if self.copying:
            self.w.status.setText(self.copying[0])
        if not m:
            return
        running = m.is_alive()
        while m.messages:
            self.w.log(*m.messages.pop(0))
        if running:
            self.button.setText("Merging…")
            if not self.w.job:
                self.w.status.setText(f"{m.now}   ·   {int(time.monotonic() - m.since)} s")
            return
        self.merge = None
        self.button.setText("Night Sight…")
        if m.saved and not (self.w.live or self.w.take or self.w.link and self.w.link.active):
            image = read_picture(m.saved[-1])
            if not image.isNull():
                self.w.monitor.image, self.w.monitor.scope = image, None
                self.w.monitor.update()
                self.w.source.setText("NIGHT SIGHT")
                self.w.resolution.setText(m.saved[-1].name)
        self.w.disk()
        self.w.configure()

    def may_close(self):
        if not self.merge:
            return True
        if QMessageBox.question(self.w, "5D IV", "Stop merging the Night Sight photos and close?",
                                QMessageBox.Yes | QMessageBox.No, QMessageBox.No) != QMessageBox.Yes:
            return False
        self.cancel()
        self.merge.join(10)
        return True
