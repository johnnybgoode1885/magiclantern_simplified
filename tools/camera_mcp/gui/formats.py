"""Pick a recording format in four steps. Combinations the camera does not offer stay greyed out."""
from PySide6.QtWidgets import QButtonGroup, QGridLayout, QWidget
from .usb_setup import UsbSetup
from .widgets import button, label

STEPS = ("Type", "Resolution", "Frame rate", "Codec")
CANON, LOSSLESS, PLAIN = "Compressed", "RAW lossless", "RAW plain"
PAL, NTSC, FILM = ("25", "50"), ("23.98", "29.97", "59.94"), ("24",)
FHD_RAW = ("2232 × 1261", "1920 × 1080", "1280 × 720", "2232 × 936")
UHD_RAW = ("4104 × 2166", "2560 × 1440", "1920 × 1080", "1280 × 720", "4096 × 2160", "2064 × 2160")
OFF = [("Movie", "Two-card RAW", 0), ("Movie", "RAW video", 0)]
RATE = {"25": 0, "12.5": 1}


def _build():
    out = {}
    for fps in PAL + NTSC + FILM:
        for codec, mbps in (("ALL-I", (90, 180)), ("IPB", (30, 60))):
            out[CANON, "1920 × 1080", fps, codec] = (f"fhd-{fps}-{codec.lower()}", OFF,
                f"H.264 MOV, about {mbps[float(fps) > 30]} Mb/s")
        if float(fps) < 31:
            out[CANON, "4096 × 2160", fps, "MJPEG"] = (f"4k-{fps}-mjpeg", OFF, "Motion JPEG MOV, about 500 Mb/s")
    one = [("Movie", "Two-card RAW", 0), ("Movie", "RAW video", 1)]
    for area, size in enumerate(FHD_RAW):
        for bits, code in (("14-bit", 1), ("12-bit", 2), ("10-bit test", 6)):
            out[LOSSLESS, size, "25", bits] = ("fhd-25-all-i", one + [("RAW video", "1080p format", code),
                ("RAW video", "Resolution", area)], "MLV, lossless JPEG. The size on disk depends on the picture")
    for fps, rate in RATE.items():
        out[PLAIN, "1824 × 774", fps, "16-bit"] = ("fhd-25-all-i", one + [("RAW video", "1080p format", 0),
            ("RAW video", "Frame rate", rate)], f"MLV, {1824*774*2*float(fps)/1e6:.0f} MB/s")
        for area, size in enumerate(UHD_RAW):
            w, h = map(int, size.split(" × "))
            out[PLAIN, size + " from 4K", fps, "12-bit"] = ("4k-25-mjpeg", one + [("RAW video", "Resolution", area),
                ("RAW video", "Frame rate", rate)], f"MLV, {w*h*1.5*float(fps)/1e6:.0f} MB/s")
    out[LOSSLESS, "2304 × 1296 on two cards", "25", "14-bit"] = ("4k-25-mjpeg",
        [("Movie", "RAW video", 0), ("Movie", "Two-card RAW", 1)], "MLV split over CF and SD, silent")
    return out


FORMATS = _build()


def system(name):
    """The rates Canon offers together with this format. The video system is a setting in Canon's menu."""
    fps = (name or "").split("-")[1:2]
    return next((s for s in (PAL, NTSC, FILM) if fps and fps[0] in s), None)


def current(name, menu):
    """The key of the active format, or None. menu(menu, entry) returns a number."""
    best = None
    for key, (canon, menus, _) in FORMATS.items():
        raw = key[0] != CANON
        if raw and (name or "")[:3] != canon[:3] or not raw and name != canon:
            continue
        if all(menu(m, e) in (v, None if not v else v) for m, e, v in menus):
            best = best or key
    return best


def apply(session, key):
    """Runs on the camera thread. Canon's format changes with Live View closed, then the mode comes back."""
    canon, menus, _ = FORMATS[key]
    u = UsbSetup(session)
    state = u.inspect()
    if state["activity"] != "idle":
        raise RuntimeError("Stop recording and close the camera menus first")
    if u.canon("high_frame_rate") != "off":
        raise RuntimeError("Turn Canon’s high frame rate off first")
    now = u.canon("movie_format")
    base = canon if key[0] == CANON or now[:3] != canon[:3] or now.split("-")[1] != "25" else now
    if now != base:
        if system(now) != system(base):
            raise RuntimeError(f"{key[2]} fps needs another video system. Change it in Canon’s menu, now it is {now}")
        try:
            u.photo()
            u.put_canon("movie_format", base)
        finally:
            u.put_mode(state["mode"])
            if u.inspect()["liveview"] != state["liveview"]:
                u.invoke("liveview_enable" if state["liveview"] == "on" else "liveview_disable")
                u.wait(3)
    done = []
    for menu, entry, value in menus:
        row = u.invoke("ml_menu_get", menu=menu, entry=entry)
        if row["value"] != value:
            if "max" in row and value > row["max"]:
                raise RuntimeError(f"Open movie Live View in {key[1]} mode first, then choose the size again")
            u.invoke("ml_menu_set", menu=menu, entry=entry, value=value)
        done.append((menu, entry, value))
    return u.full_state(), done


class Picker(QWidget):
    def __init__(self, apply_format):
        super().__init__()
        self.apply_format = apply_format
        self.want = ["Compressed", "1920 × 1080", "25", "ALL-I"]
        self.active = None
        self.locked = False
        self.rates = None
        grid = QGridLayout(self)
        grid.setContentsMargins(0, 0, 0, 0)
        grid.setSpacing(6)
        self.groups, self.rows = [], []
        self.grid = grid
        line = 0
        for step, title in enumerate(STEPS):
            grid.addWidget(label(title, "muted"), line, 0, 1, 6)
            line += 1
            group = QButtonGroup(self)
            seen = list(dict.fromkeys(k[step] for k in FORMATS))
            if step == 2:
                seen.sort(key=float)
            columns = (3, 2, 4, 3)[step]
            for value in seen:
                b = button(value, lambda s=step, v=value: self.choose(s, v), "step", tip=" ")
                b.setCheckable(True)
                b.setAutoDefault(False)
                group.addButton(b)
            self.rows.append((line, columns))
            line += (len(seen) + columns - 1) // columns
            self.groups.append(group)
        for c in range(12):
            grid.setColumnStretch(c, 1)
        self.summary = label("", "", True)
        grid.addWidget(self.summary, line, 0, 1, 12)
        self.go = button("Use this format", lambda: self.apply_format(tuple(self.want)), "primary",
                         tip="Set Canon’s movie format and the RAW settings for it. "
                             "Live View closes for a moment when Canon’s format changes.", tool="canon_settings_set")
        grid.addWidget(self.go, line + 1, 0, 1, 12)
        self.redraw()

    def fits(self, step, value):
        """Can this value follow the steps chosen before it?"""
        return any(k[:step] == tuple(self.want[:step]) and k[step] == value and
                   (not self.rates or k[2] in self.rates or k[2] == "12.5" and "25" in self.rates) for k in FORMATS)

    def choose(self, step, value):
        self.want[step] = value
        for later in range(step + 1, 4):
            if not self.fits(later, self.want[later]):
                self.want[later] = next((k[later] for k in FORMATS if k[:later] == tuple(self.want[:later]) and
                                         self.fits(later, k[later])), self.want[later])
        self.redraw()

    def observe(self, name, menu):
        self.rates = system(name)
        self.active = current(name, menu)
        if self.active:
            self.want = list(self.active)
        self.redraw()

    def redraw(self):
        for step, group in enumerate(self.groups):
            line, columns = self.rows[step]
            place = 0
            for b in group.buttons():
                ok = self.fits(step, b.text())
                shown = step in (0, 2) or ok
                b.setVisible(shown)
                if shown:
                    self.grid.addWidget(b, line + place // columns, place % columns * (12 // columns), 1, 12 // columns)
                    place += 1
                b.setEnabled(ok)
                b.setChecked(b.text() == self.want[step])
                other = step == 2 and self.rates and b.text() not in self.rates + ("12.5",)
                b.setToolTip("Canon’s menu is set to another video system (PAL, NTSC or 24p). Switch it there first." if other
                             else f"{STEPS[step]}: {b.text()}" if ok else "Not available with the choices above")
        key = tuple(self.want)
        known = key in FORMATS
        self.summary.setText((FORMATS[key][2] + ("  ·  Active now" if key == self.active else "")) if known else "")
        self.go.setEnabled(known and key != self.active and not self.locked)
