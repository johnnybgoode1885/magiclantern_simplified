"""Owned Qt images for the UI. Conversion runs on the I/O worker."""
import numpy as np
from PySide6.QtGui import QImage


def uyvy_to_qimage(data, width, height, pitch):
    if min(width, height) <= 0 or width % 2 or pitch < width * 2 or len(data) != pitch * height:
        raise ValueError("Invalid UYVY frame or pitch")
    rows = np.frombuffer(data, np.uint8).reshape(height, pitch)[:, :width * 2]
    pairs = rows.reshape(height, width // 2, 4).astype(np.int32)
    y = (pairs[:, :, 1::2] - 16) * 298 + 128
    u, v = pairs[:, :, 0:1] - 128, pairs[:, :, 2:3] - 128
    rgb = np.stack((y + 409*v, y - 100*u - 208*v, y + 516*u), axis=-1)
    buf = np.ascontiguousarray((rgb >> 8).clip(0, 255).astype(np.uint8))
    return QImage(buf.data, width, height, width * 3, QImage.Format.Format_RGB888).copy()


def raw_monitor(frame):
    # One green sample per Bayer cell. Display stretch only, no changes on disk.
    plane = np.frombuffer(frame.data, "<u2").reshape(frame.height, frame.width)
    buf = ((plane[::2, 1::2].astype(np.int32) - 4088) >> 5).clip(0, 255).astype(np.uint8)
    return QImage(buf.data, buf.shape[1], buf.shape[0], buf.strides[0],
                  QImage.Format.Format_Grayscale8).copy()


def mcp_image(data, meta):
    if not data:
        return None
    if meta.get("format") == "yuv":
        w, h = int(meta["width"]), int(meta["height"])
        return uyvy_to_qimage(data, w, h, int(meta.get("pitch") or 2*w))
    image = QImage.fromData(data)
    if image.isNull():
        raise ValueError("Unsupported MCP preview payload")
    return image


def lossless_monitor(decoder, data, geometry):
    """Decode one disposable preview copy, downsample 2×2 GBRG cells to RGB. Returns the picture and its scope."""
    import struct
    import subprocess
    from .scopes import raw_scope
    from .rawusb_session import mirror
    width, height, black, white = geometry
    gap, = struct.unpack_from("<I", data, 28)
    jpeg = bytes(data[32 + gap:])
    end = mirror.ingest.check_jpeg(jpeg, width, height)
    raw = subprocess.run([str(decoder), str(width), str(height), "--unpacked"],
                         input=jpeg[:end], capture_output=True, check=True, timeout=2).stdout
    samples = np.frombuffer(raw, np.uint16).reshape(height, width)
    cells = samples[:height - height%2]
    rgb = np.stack((cells[1::2, ::2], (cells[::2, ::2]+cells[1::2, 1::2])//2,
                    cells[::2, 1::2]), axis=2)
    lut = np.sqrt(np.clip((np.arange(16384)-black)/max(1,white-black), 0, 1))
    buf = (lut*255).astype(np.uint8)[rgb]
    image = QImage(buf.data, width//2, height//2, buf.strides[0], QImage.Format.Format_RGB888).copy()
    return image, raw_scope(cells[1::2, ::2], cells[::2, ::2], cells[1::2, 1::2], cells[::2, 1::2], black, white)
