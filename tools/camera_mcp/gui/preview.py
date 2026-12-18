"""Convert camera preview payloads to QImage."""
from __future__ import annotations

from PySide6.QtCore import Qt
from PySide6.QtGui import QImage, QColor, QPainter, QFont


def uyvy_to_qimage(data: memoryview, width: int, height: int, pitch: int) -> QImage:
    """Crop active width from UYVY422 (U Y0 V Y1) rows."""
    rgb = bytearray(width * height * 3)
    o = 0
    for y in range(height):
        row = data[y * pitch : (y + 1) * pitch]
        x = 0
        while x + 1 < width:
            u = row[x * 2]
            y0 = row[x * 2 + 1]
            v = row[x * 2 + 2]
            y1 = row[x * 2 + 3]
            r0, g0, b0 = _yuv_to_rgb(y0, u, v)
            r1, g1, b1 = _yuv_to_rgb(y1, u, v)
            rgb[o : o + 6] = (r0, g0, b0, r1, g1, b1)
            o += 6
            x += 2
        if x < width:
            u = row[x * 2]
            y0 = row[x * 2 + 1]
            v = row[min(x * 2 + 2, len(row) - 1)]
            r0, g0, b0 = _yuv_to_rgb(y0, u, v)
            rgb[o : o + 3] = (r0, g0, b0)
            o += 3
    return QImage(bytes(rgb), width, height, width * 3, QImage.Format.Format_RGB888).copy()


def _yuv_to_rgb(y: int, u: int, v: int) -> tuple[int, int, int]:
    c = y - 16
    d = u - 128
    e = v - 128
    r = max(0, min(255, (298 * c + 409 * e + 128) >> 8))
    g = max(0, min(255, (298 * c - 100 * d - 208 * e + 128) >> 8))
    b = max(0, min(255, (298 * c + 516 * d + 128) >> 8))
    return r, g, b


def jpeg_or_placeholder(data: bytes, width: int = 960, height: int = 640, label: str = "") -> QImage:
    if data:
        img = QImage.fromData(data, "JPEG")
        if not img.isNull():
            return img
        img = QImage.fromData(data)
        if not img.isNull():
            return img
    img = QImage(width, height, QImage.Format.Format_RGB32)
    img.fill(QColor("#1a1f24"))
    p = QPainter(img)
    p.setPen(QColor("#7dd3c0"))
    font = QFont("IBM Plex Sans", 18)
    if not font.exactMatch():
        font = QFont("DejaVu Sans", 18)
    font.setWeight(QFont.Weight.DemiBold)
    p.setFont(font)
    text = label or "No preview frame"
    if data:
        text = f"{text}\n({len(data)} bytes undecoded)"
    p.drawText(img.rect().adjusted(24, 24, -24, -24), int(Qt.AlignmentFlag.AlignCenter), text)
    p.end()
    return img
