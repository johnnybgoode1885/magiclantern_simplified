"""Exposure scope and sound meter. The numbers come from the received RAW, not from the display."""
from collections import deque
from dataclasses import dataclass
import numpy as np
from PySide6.QtCore import QPointF, QRectF, Qt
from PySide6.QtGui import QColor, QFont, QImage, QPainter, QPen, QPolygonF

BINS, STOPS = 96, 12
CLIP = 0.97             # of the range between black and white
WINDOW = 1920           # 40 ms of 48 kHz mono
FLOOR = -60.0


@dataclass
class Scope:
    title: str
    histogram: np.ndarray   # one row per R, G, B, each 0..1
    clipped: float          # part of the picture with a clipped channel
    overlay: QImage


def _overlay(mask):
    """Diagonal red stripes over clipped pixels."""
    h, w = mask.shape
    y, x = np.ogrid[:h, :w]
    argb = np.where(mask & ((x + y) // 4 % 2 == 0), 0xFFFF4034, 0).astype(np.uint32)
    return QImage(argb.tobytes(), w, h, w * 4, QImage.Format.Format_ARGB32).copy()


def _scope(title, channels, position, clip):
    """channels holds R, G, B planes. position maps a plane to 0..1 across the histogram."""
    rows = np.stack([np.bincount((position(c[::4, ::4]) * (BINS - 1)).astype(int).ravel(), minlength=BINS)[:BINS]
                     for c in channels]).astype(float)
    # One huge bin, such as a black frame, must not flatten the rest.
    top = np.percentile(rows, 98) or rows.max() or 1
    mask = channels[0] >= clip
    for c in channels[1:]:
        mask = mask | (c >= clip)
    return Scope(title, np.minimum(rows / top, 1), float(mask.mean()), _overlay(mask))


def raw_scope(red, green1, green2, blue, black, white):
    """RAW planes on a stop scale. Clipping is judged on each photosite."""
    span = max(1, white - black)
    def position(plane):
        light = np.clip((plane.astype(np.float32) - black) / span, 2.0 ** -STOPS, 1)
        return 1 + np.log2(light) / STOPS
    return _scope("RAW", (red, np.maximum(green1, green2), blue), position, black + CLIP * span)


def display_scope(image):
    """The camera's preview picture, before RAW data exists."""
    rgb = image.convertToFormat(QImage.Format.Format_RGB888)
    data = np.frombuffer(rgb.constBits(), np.uint8, rgb.sizeInBytes()).reshape(rgb.height(), rgb.bytesPerLine())
    data = data[:, :rgb.width() * 3].reshape(rgb.height(), rgb.width(), 3)
    return _scope("DISPLAY", [data[..., i] for i in range(3)], lambda c: c / 255.0, 254)


class SoundMeter:
    """The camera sends sound a few seconds at a time. Play the levels back at real speed."""
    def __init__(self):
        self.levels = deque()
        self.due = None
        self.rms = self.peak = FLOOR
        self.clipped = 0        # samples at full scale in the whole take
        self.hold = 0

    def add(self, pcm):
        s = np.abs(np.frombuffer(pcm, "<i2").astype(np.int32))
        self.clipped += int((s >= 32767).sum())
        for i in range(0, len(s), WINDOW):
            part = s[i:i + WINDOW]
            self.levels.append((int(part.max()), float(np.sqrt(np.mean(part.astype(float) ** 2)))))

    def read(self, now):
        """Returns RMS and held peak in dB below full scale, and seconds behind."""
        if self.due is None or now - self.due > 1:
            self.due = now
        while self.levels and self.due <= now:
            peak, rms = (20 * np.log10(max(v, 1) / 32768) for v in self.levels.popleft())
            self.rms = max(FLOOR, rms)
            if peak >= self.peak or now >= self.hold:
                self.peak, self.hold = max(FLOOR, peak), now + 1
            self.due += WINDOW / 48000
        return self.rms, self.peak, len(self.levels) * WINDOW / 48000


def _panel(p, box):
    p.setPen(QPen(QColor(120, 140, 160, 90), 1))
    p.setBrush(QColor(7, 10, 14, 185))
    p.drawRoundedRect(box, 6, 6)
    p.setFont(QFont("DejaVu Sans", 8))


def draw_scope(p, box, scope):
    p.drawImage(box, scope.overlay)
    area = QRectF(box.right() - 236, box.top() + 12, 224, 96)
    _panel(p, area)
    p.setPen(QColor("#ff8f84" if scope.clipped >= .001 else "#c3cfdd"))
    p.drawText(area.adjusted(8, 5, -8, 0), Qt.AlignTop | Qt.AlignLeft,
               f"{scope.title}   ·   " + (f"{scope.clipped:.1%} clipped" if scope.clipped >= .001 else "no clipping"))
    plot = area.adjusted(8, 24, -8, -7)
    p.save()
    p.setCompositionMode(QPainter.CompositionMode_Plus)
    p.setPen(Qt.NoPen)
    for row, color in zip(scope.histogram, ("#a83232", "#2f9a48", "#3458c0")):
        points = [QPointF(plot.left(), plot.bottom())]
        points += [QPointF(plot.left() + plot.width() * i / (BINS - 1), plot.bottom() - plot.height() * v)
                   for i, v in enumerate(row)]
        p.setBrush(QColor(color))
        p.drawPolygon(QPolygonF(points + [QPointF(plot.right(), plot.bottom())]))
    p.restore()


def draw_sound(p, box, sound):
    rms, peak, behind, clipped = sound
    area = QRectF(box.left() + 12, box.bottom() - 50, 260, 38)
    _panel(p, area)
    p.setPen(QColor("#ff8f84" if clipped else "#c3cfdd"))
    text = f"SOUND   {peak:.0f} dB" if peak > FLOOR else "SOUND   silent"
    p.drawText(area.adjusted(8, 5, -8, 0), Qt.AlignTop | Qt.AlignLeft,
               text + ("   ·   CLIPPED" if clipped else f"   ·   {behind:.0f} s behind"))
    bar = QRectF(area.left() + 8, area.bottom() - 13, area.width() - 16, 6)
    draw_level(p, bar, rms, peak)


def draw_level(p, bar, rms, peak):
    p.setPen(Qt.NoPen)
    p.setBrush(QColor("#2a3441"))
    p.drawRect(bar)
    at = lambda db: bar.width() * (max(FLOOR, min(0, db)) - FLOOR) / -FLOOR
    p.setBrush(QColor("#ff665d" if peak > -3 else "#e6c45c" if peak > -12 else "#64d6b9"))
    p.drawRect(QRectF(bar.left(), bar.top(), at(rms), bar.height()))
    p.drawRect(QRectF(bar.left() + max(0, at(peak) - 2), bar.top() - 1, 2, bar.height() + 2))
    p.setBrush(Qt.NoBrush)
