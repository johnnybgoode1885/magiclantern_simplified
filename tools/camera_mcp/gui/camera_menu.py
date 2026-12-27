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
NO_PAGE = ("Module", "Press Q / PLAY", "Magic Lantern startup")      # lists whose parent the camera does not name
PHOTO = ("HDR and ND", "Photo tools", "Timelapse")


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


def layout(rows, menus=MENUS):
    """The Magic Lantern pages of a camera with these entries, by the rules of its menu_pages_5d4.h."""
    hidden = {tuple(x) for x in menus["ml_hidden"]}
    elsewhere = {tuple(x) for x in menus["ml_elsewhere"]}
    named = {(m, e) for d in menus["ml"] for m, e in d["items"] if e}
    whole = {m for d in menus["ml"] for m, e in d["items"] if not e}
    entries = {r["entry"] for r in rows}
    shown = [r for r in rows if (r["menu"], r["entry"]) not in hidden | elsewhere
             and ((r["menu"], r["entry"]) != ("Movie", "Crop mode") or r.get("value"))]
    pages, placed = [], set()
    for d in menus["ml"]:
        found = []
        for menu, entry in d["items"]:
            if entry == "Canon format":
                found.append(entry)         # only in movie mode
            for n, r in enumerate(shown):
                if menu == "*":
                    fits = r["menu"] not in whole and r["menu"] not in entries and r["menu"] not in NO_PAGE
                else:
                    fits = r["menu"] == menu
                if n not in placed and fits and (r["entry"] == entry if entry else (r["menu"], r["entry"]) not in named):
                    placed.add(n)
                    found.append(r["entry"])
                    if entry:
                        break
        new = [{"group": d["group"], "title": d["title"], "rows": found[i:i + 7]} for i in range(0, len(found), 7)]
        last = pages[-1] if pages else None
        # A small page joins the one before it when both belong together.
        if len(new) == 1 and last and last["group"] == d["group"] and len(last["rows"]) + len(found) <= 7:
            family = "Focus" if d["group"] == "AF" else "Photo tools" if d["title"] in PHOTO else None
            if d["title"] == "More" or family and d["items"][0][1] and (
                    family == "Focus" or last["title"] in PHOTO):
                last["rows"] += found
                last["title"] = last["title"] if d["title"] == "More" else family
                continue
        pages += new
    return pages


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

    @staticmethod
    def still_open(state):
        """Without the menu the dials change the exposure."""
        if state["menu"] != "canon":
            raise RuntimeError("The camera’s menu closed. Try again.")

    def turn(self, key, before):
        """One page on. Returns the state after it."""
        self.key(key)
        where = (before["tab"], before["row"])
        state = self.until(lambda s: (s["tab"], s["row"]) != where, .8) or self.state()
        if state["tab"] == ML_TAB != before["tab"]:
            if before["tab"] in (ML_TAB - 1, ML_TAB + 1):       # Canon's own page with this tab. The row is an old one.
                return dict(state, row=None)
            # The tab changes first. Until the page is drawn the row is that of the ML page before.
            state = self.until(lambda s: s["row"] != before["row"], .6) or self.state()
        return state

    def page(self, group, there, behind):
        """Go to the page of a group that passes the test. behind tells whether a state is past that page.
        The camera opens a group on the page last used, so the way can be to either side."""
        place = MENUS["groups"].index(group)
        for keys in (None, "dial_right", "dial_left"):
            self.tap(36 + 72 * place, 22)
            self.wait(.3)
            state, last = self.state(), None
            for _ in range(STEPS):
                self.still_open(state)
                if there(state):
                    return state
                key = keys or ("dial_left" if behind(state) else "dial_right")
                if not keys and last not in (None, key):
                    break               # went past where it should be
                last = key
                state = self.turn(key, state)
        return None

    def canon(self, page, row):
        """Open one of Canon's menu items. What it asks next is up to the user."""
        self.open()
        # Magic Lantern's pages come after Canon's in each group.
        if not self.page(page["group"], lambda s: s["tab"] == page["tab"], lambda s: s["tab"] == ML_TAB or s["tab"] > page["tab"]):
            raise RuntimeError(f'The camera does not show {page["title"]} now. It belongs to {page["mode"]} mode.')
        self.wait(.1)
        self.tap(200, 138 + 52 * row)

    def magic(self, chain, entries):
        """Go to a Magic Lantern entry and stop there. chain is the menu, the entries on the way and the entry.
        entries are those of the connected camera."""
        steps = list(zip(chain, chain[1:]))
        pages = layout(entries)
        for start in range(len(steps) - 1, -1, -1):
            found = [p for p in pages if plain(steps[start][1]) in map(plain, p["rows"])]
            if found:
                break
        else:
            raise RuntimeError("This entry is not on a page of the camera’s menu.")
        # The same name can be on two pages. The one named like its menu comes first.
        found.sort(key=lambda p: plain(p["title"]) != plain(steps[start][0]))
        self.open()
        for page in found:
            rows = [plain(r) for r in page["rows"]]
            later = [plain(r) for p in pages[pages.index(page) + 1:] if p["group"] == page["group"] for r in p["rows"]]
            shown = lambda s: plain(s["row"]["entry"]) if s["tab"] == ML_TAB and s["row"] else None
            state = self.page(page["group"], lambda s: shown(s) in rows, lambda s: shown(s) in later)
            if state:
                break
        else:
            raise RuntimeError("The camera’s menu has no page with this entry now.")
        self.row(rows, steps[start], None, state)
        for menu, entry in steps[start + 1:]:
            self.key("q")
            self.wait(.5)
            inside = [plain(r["entry"]) for r in entries
                      if plain(r["menu"]) == plain(menu) and [r["menu"], r["entry"]] not in MENUS["ml_hidden"]]
            part = inside.index(plain(entry)) // 7 if plain(entry) in inside else 0
            for _ in range(part):
                self.key("dial_right")
                self.wait(.3)
            self.row(inside[part * 7:part * 7 + 7], (menu, entry), menu, self.state(menu))

    def row(self, names, step, menu, state):
        """Move the focus to a row. ML marks the row when it draws a page and when INFO shows its help."""
        entry = plain(step[1])
        for _ in range(8):
            self.still_open(state)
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
