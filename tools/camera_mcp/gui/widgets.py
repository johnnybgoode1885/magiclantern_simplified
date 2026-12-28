"""Console surfaces and preview overlays."""
from .scopes import draw_scope, draw_sound
from PySide6.QtCore import Qt, QRectF, QPointF
from PySide6.QtGui import QPainter, QColor, QPen, QFont, QLinearGradient, QPainterPath
from PySide6.QtWidgets import (QWidget, QPushButton, QLabel, QComboBox, QHBoxLayout,
                               QVBoxLayout, QScrollArea, QSizePolicy)

STYLE = """
QWidget {color:#e4e9f1; font: 13px "DejaVu Sans"; background:#11151b}
QLabel {background:transparent}
QLabel#brand {font-size:18px; font-weight:700; letter-spacing:1px}
QLabel#muted {color:#aab6c6}
QLabel#section {color:#75e3cc; font-weight:600; font-size:11px; letter-spacing:1px}
QLabel#time {font: bold 24px "DejaVu Sans Mono";color:#f1f5f9}
QLabel#badge {background:#203433;color:#87ead5;padding:6px 10px;border-radius:5px}
QPushButton, QToolButton, QComboBox, QSpinBox, QLineEdit {background:#232b36;border:1px solid #384352;
 border-radius:6px;min-height:22px;padding:6px 10px}
QComboBox {padding-right:18px}
QComboBox::drop-down {border:0;width:20px}
QComboBox QAbstractItemView {background:#202932;selection-background-color:#336963;outline:0}
QToolButton::menu-button {border:0;width:18px}
QPushButton:hover,QToolButton:hover,QComboBox:hover {background:#324051}
QPushButton:pressed,QPushButton:checked {background:#23504b;color:#9cf4e2}
QPushButton#primary {background:#78e3cc;color:#0d2324;font-weight:700;border:0;padding:8px 18px}
QPushButton#primary:hover {background:#a0f5df}
QPushButton#record {background:#ff665d;color:#241516;border:0;font-weight:700;padding:12px 20px}
QPushButton#record:hover {background:#ff8a80}
QPushButton:disabled,QPushButton#record:disabled,QPushButton#primary:disabled,QComboBox:disabled,QSpinBox:disabled,QLineEdit:disabled {
 color:#8793a5;background:#1b212a;border-color:#2b3542}
QPushButton:focus,QLineEdit:focus,QComboBox:focus,QSpinBox:focus {border:1px solid #78e3cc}
QPushButton#step {padding:4px 6px;font-size:12px}
QPushButton#key {padding:5px 8px;min-width:26px}
QPushButton#step:checked {background:#2d6b63;color:#d9fff6;border-color:#78e3cc}
QToolTip {background:#202932;color:#e4e9f1;border:1px solid #55657a;padding:5px}
QTreeWidget {background:#151b23;border:1px solid #2b3542;border-radius:6px;outline:0}
QTreeWidget::item {padding:3px 2px}
QTreeWidget QComboBox, QTreeWidget QSpinBox, QTreeWidget QPushButton {min-height:16px;padding:2px 8px;border-radius:4px}
QPlainTextEdit {background:#151b23;border:1px solid #2b3542;border-radius:6px}
QTabWidget::pane {border-top:1px solid #334050}
QTabBar::tab {padding:12px 10px;color:#aab6c6;border-bottom:2px solid transparent}
QTabBar::tab:selected {border-bottom:2px solid #75e3cc;color:#83ebd6}
QPlainTextEdit {background:#0b1015;color:#cad6e5;border:1px solid #2b3542;border-radius:6px;
 padding:8px;font:12px "DejaVu Sans Mono"}
QScrollArea {border:0}
QScrollBar:vertical {background:#151b22;width:8px}
QScrollBar::handle:vertical {background:#405061;border-radius:4px;min-height:24px}
QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical {height:0}
QToolTip {background:#232b36;color:white;border:1px solid #465264}
"""


def label(text, role="", wrap=False):
    w = QLabel(text)
    w.setTextFormat(Qt.PlainText)
    w.setObjectName(role)
    w.setWordWrap(wrap)
    return w


def button(text, action, role="", *, tip, tool=None):
    """tip explains the button. tool is the MCP command behind it, so the access mode can lock it."""
    b = QPushButton(text)
    b.setObjectName(role)
    b.setToolTip(tip)
    b.tool = tool
    b.clicked.connect(lambda: action())
    return b


def combo(items):
    c = Choice()
    for key in items:
        c.addItem(key, items[key] if isinstance(items, dict) else key)
    c.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Fixed)
    c.setMinimumWidth(72)
    return c


def row(*parts):
    layout = QHBoxLayout()
    layout.setSpacing(8)
    for part in parts:
        if part is None:
            layout.addStretch()
        else:
            layout.addWidget(part)
    return layout


class Page(QScrollArea):
    def __init__(self):
        super().__init__()
        self.setWidgetResizable(True)
        self.setHorizontalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
        child = QWidget()
        self.box = QVBoxLayout(child)
        self.box.setAlignment(Qt.AlignTop)
        self.box.setContentsMargins(2, 4, 10, 12)
        self.box.setSpacing(9)
        self.setWidget(child)

    def line(self, *parts):
        self.box.addLayout(row(*parts))

    def heading(self, title):
        w = label(title.upper(), "section")
        w.setContentsMargins(0, 12, 0, 2)
        self.box.addWidget(w)

    def hint(self, text):
        self.box.addWidget(label(text, "muted", True))

    def field(self, title, control, action, tip, tool):
        """A list acts when a value is picked. A number waits for Set."""
        name = label(title)
        name.setFixedWidth(100)
        name.setToolTip(tip)
        control.setAccessibleName(title)
        control.setToolTip(tip)
        control.tool = tool
        if isinstance(control, QComboBox):
            control.activated.connect(lambda _: action())
            self.line(name, control)
            return
        apply = button("Set", action, tip="Send this number to the camera", tool=tool)
        apply.setFixedWidth(60)
        apply.setAccessibleName("Set " + title)
        self.line(name, control, apply)


def picture_point(monitor, at, width, height):
    """The point of the shown picture under the mouse, scaled to width x height, or None beside it."""
    if monitor.image is None:
        return None
    size = monitor.image.size().scaled(monitor.size(), Qt.KeepAspectRatio)
    x = (at.x() - (monitor.width() - size.width()) / 2) * width / size.width()
    y = (at.y() - (monitor.height() - size.height()) / 2) * height / size.height()
    return (int(x), int(y)) if 0 <= x < width and 0 <= y < height else None


class Monitor(QWidget):
    scopes = True
    scope = sound = None

    def __init__(self):
        super().__init__()
        self.image = None
        self.grid = False
        self.caption = "Camera offline"
        self.detail = "Connect a camera to begin"
        self.setMinimumSize(340, 200)
        self.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Expanding)

    def paintEvent(self, event):
        p = QPainter(self)
        p.setRenderHint(QPainter.Antialiasing)
        rect = QRectF(self.rect()).adjusted(1, 1, -1, -1)
        path = QPainterPath()
        path.addRoundedRect(rect, 12, 12)
        p.setClipPath(path)
        p.fillRect(rect, QColor("#070a0e"))
        if self.image is not None:
            size = self.image.size().scaled(self.size(), Qt.KeepAspectRatio)
            box = QRectF(0, 0, size.width(), size.height())
            box.moveCenter(rect.center())
            p.setRenderHint(QPainter.SmoothPixmapTransform)
            p.drawImage(box, self.image)
            if self.scopes and self.scope:
                draw_scope(p, box, self.scope)
            if self.scopes and self.sound:
                draw_sound(p, box, self.sound)
        else:
            glow = QLinearGradient(0, 0, rect.width(), rect.height())
            glow.setColorAt(0, QColor("#192630"))
            glow.setColorAt(1, QColor("#0c1118"))
            p.fillRect(rect, glow)
            box = rect.adjusted(26, 26, -26, -26)
            p.setPen(QPen(QColor("#526271"), 2))
            for x, dx in [(box.left(), 1), (box.right(), -1)]:
                for y, dy in [(box.top(), 1), (box.bottom(), -1)]:
                    p.drawLine(QPointF(x,y), QPointF(x+dx*18,y))
                    p.drawLine(QPointF(x,y), QPointF(x,y+dy*18))
            p.save()
            p.translate(rect.center() - QPointF(0, 34))
            p.setPen(QPen(QColor("#72d8c5"), 2))
            p.drawEllipse(QPointF(), 28, 28)
            for _ in range(6):
                p.drawLine(QPointF(-10, -26), QPointF(12, 0))
                p.rotate(60)
            p.restore()
            p.setPen(QColor("#ecf2fa"))
            p.setFont(QFont("DejaVu Sans", 13, QFont.DemiBold))
            p.drawText(rect.translated(0, 23), Qt.AlignCenter, self.caption)
            p.setPen(QColor("#abbaca"))
            p.setFont(QFont("DejaVu Sans", 10))
            p.drawText(rect.translated(0, 50), Qt.AlignCenter, self.detail)
        if self.image is not None and getattr(self, "overlay", False):
            banner = QRectF(rect.left(), rect.bottom() - 56, rect.width(), 56)
            p.fillRect(banner, QColor(0, 0, 0, 170))
            p.setPen(QColor("#ecf2fa"))
            p.drawText(banner, Qt.AlignCenter, self.caption + ("\n" + self.detail if self.detail else ""))
        if self.grid:
            p.setPen(QPen(QColor(235, 246, 255, 90), 1))
            for i in (1, 2):
                x = box.left() + box.width()*i/3
                y = box.top() + box.height()*i/3
                p.drawLine(QPointF(x, box.top()), QPointF(x, box.bottom()))
                p.drawLine(QPointF(box.left(), y), QPointF(box.right(), y))
        p.end()


def make_monitor(software=False):
    from PySide6.QtGui import QGuiApplication, QOpenGLContext, QOffscreenSurface
    if not software and QGuiApplication.platformName() not in ("offscreen", "minimal"):
        try:
            from PySide6.QtOpenGLWidgets import QOpenGLWidget
            context = QOpenGLContext()
            surface = QOffscreenSurface()
            if context.create():
                surface.setFormat(context.format())
                surface.create()
                if surface.isValid() and context.makeCurrent(surface):
                    context.doneCurrent()

                    class GLMonitor(QOpenGLWidget):
                        scopes = True
                        scope = sound = None

                        def paintGL(self):
                            Monitor.paintEvent(self, None)

                    monitor = GLMonitor()
                    monitor.setMinimumSize(340, 200)
                    monitor.image = None
                    monitor.grid = False
                    monitor.caption = "Camera offline"
                    monitor.detail = "Connect a camera to begin"
                    return monitor, "OpenGL"
        except (ImportError, RuntimeError):
            pass
    return Monitor(), "Qt raster"


class Choice(QComboBox):
    def paintEvent(self, event):
        super().paintEvent(event)
        p = QPainter(self)
        p.setRenderHint(QPainter.Antialiasing)
        p.setPen(QPen(QColor("#9cabbc"), 1.5))
        p.translate(self.width()-15, self.height()//2)
        p.drawLine(-4,-2, 0,2)
        p.drawLine(0,2, 4,-2)
        p.end()

    def wheelEvent(self, event):
        event.ignore()  # Scrolling a page must not change a staged exposure.
