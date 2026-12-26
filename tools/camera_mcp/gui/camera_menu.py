"""The camera's own menu over USB: its picture, buttons and touch, and the way to any menu item."""
import json
from pathlib import Path
import time
import numpy as np
from PySide6.QtGui import QImage

MENUS = json.loads((Path(__file__).parent / "menus.json").read_text(encoding="utf-8"))
WIDTH, HEIGHT = 720, 480
ML_TAB = 0x12       # Magic Lantern's pages use Canon's last playback tab
STEPS = 12          # more pages than any group has


def picture(data):
    """Runs of equal pixels, one word each: blue, green, red, length - 1."""
    words = np.frombuffer(data, "<u4")
    runs = (words >> 24) + 1
    if int(runs.sum()) != WIDTH * HEIGHT:
        raise ValueError("Invalid screen picture")
    pixels = np.repeat((words & 0xFFFFFF) | 0xFF000000, runs).astype("<u4")
    return QImage(pixels.tobytes(), WIDTH, HEIGHT, WIDTH * 4, QImage.Format.Format_RGB32).copy()


def plain(name):
    return name.strip().removesuffix(".mo").casefold()


class CameraMenu:
    """call runs an MCP tool, read fetches a bulk object. Both run on the camera thread."""
    def __init__(self, call, read, wait=time.sleep):
        self.call, self.read, self.wait = call, read, wait
        self.hash, self.image = "", None

    def screen(self):
        """The picture of the camera's screen now, and whether it changed."""
        shot = self.call("ui_screen", **({"have": self.hash} if self.hash else {}))
        if shot["unchanged"]:
            return self.image, False
        self.image = picture(self.read(shot["bulk_handle"], shot["size"]))
        self.hash = shot["hash"]
        return self.image, True

    def key(self, name, count=1):
        return self.call("ui_key", key=name, count=count)

    def tap(self, x, y):
        return self.call("ui_tap", x=x, y=y)

    def state(self, menu=None):
        return self.call("ui_state", **({"menu": menu} if menu else {}))

    def until(self, test, seconds, menu=None):
        for _ in range(int(seconds / .1)):
            state = self.state(menu)
            if test(state):
                return state
            self.wait(.1)
        return None

    def open(self):
        """Start from a plain page. A list or settings screen on top would swallow the first tap."""
        for _ in range(8):
            if self.state()["menu"] == "none":
                break
            self.key("menu")
            self.wait(.3)
        else:
            raise RuntimeError("The camera’s menu does not close. Check the camera’s screen.")
        self.key("menu")
        if not self.until(lambda s: s["menu"] == "canon", 2):
            raise RuntimeError("The camera did not open its menu. It may be off or busy.")
        self.wait(.25)

    def turn(self, key, before):
        """One page on. Returns the state after it."""
        self.key(key)
        where = (before["tab"], before["row"])
        return self.until(lambda s: (s["tab"], s["row"]) != where, .8) or self.state()

    def page(self, group, there):
        """Go to the page of a group that passes the test."""
        place = MENUS["groups"].index(group)
        for key in ("dial_right", "dial_left"):
            self.tap(36 + 72 * place, 22)
            self.wait(.3)
            state = self.state()
            for _ in range(STEPS):
                if there(state):
                    return state
                state = self.turn(key, state)
        return None

    def canon(self, page, row):
        """Open one of Canon's menu items. What it asks next is up to the user."""
        self.open()
        if not self.page(page["group"], lambda s: s["tab"] == page["tab"]):
            raise RuntimeError(f'The camera does not show {page["title"]} now. It belongs to {page["mode"]} mode.')
        self.wait(.1)
        self.tap(200, 138 + 52 * row)

    def magic(self, chain):
        """Go to a Magic Lantern entry and stop there. chain is the menu, the entries on the way and the entry."""
        steps = list(zip(chain, chain[1:]))
        pages = [p for p in MENUS["ml"] if len(p["path"]) == 1]
        for start in range(len(steps) - 1, -1, -1):
            found = [p for p in pages if plain(steps[start][1]) in map(plain, p["rows"])]
            if found:
                break
        else:
            raise RuntimeError("This entry is not on a page of the camera’s menu.")
        # The same name can be on two pages. The one named like its menu comes first.
        found.sort(key=lambda p: plain(p["path"][0]) != plain(steps[start][0]))
        self.open()
        for page in found:
            rows = [plain(r) for r in page["rows"]]
            state = self.page(page["group"], lambda s: s["tab"] == ML_TAB and s["row"] and plain(s["row"]["entry"]) in rows)
            if state:
                break
        else:
            raise RuntimeError("The camera’s menu has no page with this entry now.")
        self.row(rows, steps[start], None, state)
        for menu, entry in steps[start + 1:]:
            self.key("q")
            self.wait(.5)
            parts = [p["rows"] for p in MENUS["ml"] if len(p["path"]) > 1 and plain(p["path"][-1]) == plain(menu)]
            for number, names in enumerate(parts):
                if plain(entry) in map(plain, names):
                    break
            else:
                number, names = 0, []
            for _ in range(number):
                self.key("dial_right")
                self.wait(.3)
            self.row([plain(n) for n in names], (menu, entry), menu, self.state(menu))

    def row(self, names, step, menu, state):
        """Move the focus to a row. ML marks the row when it draws a page and when INFO shows its help."""
        entry = plain(step[1])
        for _ in range(8):
            now = plain(state["row"]["entry"]) if state["row"] else ""
            if now == entry:
                return
            down = names.index(entry) - names.index(now) if entry in names and now in names else 1
            self.key("wheel_down" if down > 0 else "wheel_up", abs(down))
            self.wait(.15)
            self.key("info")
            self.wait(.25)
            state = self.state(menu)
            self.key("info")
            self.wait(.25)
        raise RuntimeError(f"{step[1]} is not on this page now. Pick it on the camera’s screen.")
