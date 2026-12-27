"""Canon's and Magic Lantern's menus as one tree. ML's part is read from the connected build. A value changes on the
camera at once. Items that a PC cannot set directly open in the camera's own menu, shown in the panel."""
from PySide6.QtCore import Qt
from PySide6.QtWidgets import QHeaderView, QLineEdit, QSizePolicy, QSpinBox, QTreeWidget, QTreeWidgetItem
from .camera_menu import MENUS
from .widgets import button, combo, label

PLAIN = "Magic Lantern startup"
LABELS = {(menu, entry): label for menu, entry, label in MENUS["ml_labels"]}     # names on the camera's pages
NAMES = {"module.autoload": "Load modules at startup", "module.console": "Show console after loading",
         "battery.drain.rate.rev": "Battery drain rate", "card.test": "Card test at startup",
         "cf.workaround": "CF card workaround",
         "movie.card": "Canon movie destination (0 Canon’s card, 1 CF, 2 SD, 3 USB)"}
# Entries that start something. The camera allows only these by name.
ACTIONS = {("Creative modes", "Make picture"): "creative_make", ("HDR+ / Night Sight", "Merge last burst"): "hdr_merge",
           ("Creative modes", "Pre-capture"): "precapture_save", ("High speed RAW clip", "Record clip"): "hfr_clip"}
# These show a Canon setting, which is set like in Canon's own menu.
CANON = {("Expo", "White Balance"): "wb_mode", ("Expo", "ISO"): "iso", ("Expo", "Shutter"): "shutter",
         ("Expo", "Aperture"): "aperture", ("Expo", "Picture Style"): "picture_style",
         ("ISO", "Equivalent ISO"): "iso", ("White Balance", "White Balance"): "wb_mode",
         ("Picture Style", "Active style"): "picture_style",
         ("Picture Style", "Sharpness strength"): "picture_style_sharpness",
         ("Picture Style", "Contrast"): "picture_style_contrast", ("Picture Style", "Saturation"): "picture_style_saturation",
         ("Picture Style", "Color Tone"): "picture_style_color_tone"}
# Canon menu rows that a PC can set directly, and the setting behind them.
DIRECT = {"Image quality": "image_quality", "Expo.comp./AEB": "exposure_compensation", "ISO speed settings": "iso",
          "White balance": "wb_mode", "Picture Style": "picture_style", "Expo. simulation": "exposure_simulation",
          "Movie Servo AF": "movie_servo_af", "Sound recording": "movie_audio", "High Frame Rate": "high_frame_rate"}
CANON_ITEM = Qt.UserRole + 1
# RAW video settings that the camera shows only in its list Movie rec quality, in movie mode.
QUALITY = {("Movie", "RAW video"), ("RAW video", "Resolution"), ("RAW video", "1080p format"), ("RAW video", "RAW card"),
           ("RAW video", "Frame rate"), ("RAW video", "Crop factor")}
QUALITY_ROW = next((page, i) for page in MENUS["canon"] if page["tab"] for i, row in enumerate(page["rows"])
                   if row["name"] == "Movie rec quality")


def pages(call, tool, **args):
    rows, seen = [], set()
    args["limit"] = 16
    while True:
        page = call(tool, **args)
        rows += page["settings"]
        cursor = page.get("next_cursor")
        if not cursor:
            return rows
        if cursor in seen or len(seen) >= 128:
            raise RuntimeError("Invalid settings pagination")
        seen.add(cursor)
        args["cursor"] = cursor


def read_menus(call):
    rows = pages(call, "ml_menu_list")
    for item in pages(call, "ml_settings_list"):
        rows.append(dict(item, menu=PLAIN, entry=NAMES.get(item["key"], item["key"]), writable=True))
    return rows


def write(call, row, number):
    """Set one entry and return it as the camera reads it back."""
    if not row.get("writable"):
        raise ValueError("Read-only, " + row.get("why", "the camera does not allow it"))
    if "min" in row and not row["min"] <= number <= row["max"]:
        raise ValueError(f'{row["entry"]} takes {row["min"]} to {row["max"]}')
    if row["menu"] == PLAIN:
        call("ml_settings_set", key=row["key"], value=number, persist=False)
        now = call("ml_settings_get", keys=[row["key"]])["values"][0]
    else:
        call("ml_menu_set", menu=row["menu"], entry=row["entry"], value=number)
        now = call("ml_menu_get", menu=row["menu"], entry=row["entry"])
    if now["value"] != number:
        raise RuntimeError(f'{row["entry"]} read back as {now.get("text") or now["value"]}')
    return dict(row, **now)


def named(row):
    """Named values of a row as {label: number}, or nothing when it is a plain number."""
    names = row.get("choices") or []
    if "min" not in row:
        return {}
    if len(names) == row["max"] - row["min"] + 1 and len(set(names)) == len(names):
        return {name: row["min"] + i for i, name in enumerate(names)}
    return {"OFF": 0, "ON": 1} if (row["min"], row["max"]) == (0, 1) else {}


def reason(row):
    why = row.get("why") or "The camera does not allow a change over USB"
    return why[0].upper() + why[1:] + "."


class MenuTree:
    def __init__(self, window, page):
        self.window = window
        self.rows = []
        self.query = QLineEdit()
        self.query.setPlaceholderText("Find a setting…")
        self.query.setClearButtonEnabled(True)
        self.query.setToolTip("Searches all Canon and Magic Lantern menus: names, choices and values")
        self.query.textChanged.connect(self.filter)
        page.line(self.query, button("Reload", self.load, tip="Read every Magic Lantern entry from the camera again"))
        self.note = label("", "muted", True)
        page.line(self.note)
        self.tree = QTreeWidget()
        self.tree.setColumnCount(3)
        self.tree.setHeaderHidden(True)
        self.tree.setIndentation(14)
        self.tree.setMinimumHeight(330)
        self.tree.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Expanding)
        self.tree.setAccessibleName("Canon and Magic Lantern menus")
        self.tree.header().setStretchLastSection(False)
        self.tree.header().setSectionResizeMode(0, QHeaderView.Stretch)
        self.tree.header().setSectionResizeMode(1, QHeaderView.Fixed)
        self.tree.header().resizeSection(1, 122)
        self.tree.header().setSectionResizeMode(2, QHeaderView.Fixed)
        self.tree.header().resizeSection(2, 34)
        self.tree.itemDoubleClicked.connect(lambda item, _: self.on_camera(item))
        self.tree.itemExpanded.connect(self.open)
        page.box.addWidget(self.tree, 1)
        self.show([])

    def load(self):
        call = self.window.paced
        self.window.submit("Read ML menus", lambda: read_menus(call), self.show)

    def show(self, rows):
        opened = {self.path(i) for i in self.items() if i.isExpanded()}
        self.tree.clear()
        self.rows = rows
        self.leaf = {}
        self.canon_editors = {}
        canon = QTreeWidgetItem(self.tree, ["Canon", ""])
        self.canon_tree(canon)
        magic = QTreeWidgetItem(self.tree, ["Magic Lantern", "" if rows else "connect to load"])
        menus = {}
        for row in rows:
            menus.setdefault(row["menu"], []).append(row)
        entries = {r["entry"] for r in rows}
        def fill(parent, menu, above):
            for row in menus[menu]:
                item = QTreeWidgetItem(parent, [row["entry"], ""])
                item.setData(0, Qt.UserRole, row)
                self.leaf[row["menu"], row["entry"]] = item
                sub = row["entry"]
                if sub in menus and sub not in above and not (menu, sub) in self.within:
                    self.within.add((menu, sub))
                    fill(item, sub, above | {sub})
                self.describe(item)
        self.within = set()
        for menu in menus:
            if menu not in entries:
                item = QTreeWidgetItem(magic, [menu, ""])
                fill(item, menu, {menu})
        for item in self.items():
            if self.path(item) in opened or item in (canon, magic):
                item.setExpanded(True)
        self.filter()

    def canon_tree(self, root):
        groups = {}
        for page in MENUS["canon"]:
            if page["tab"] is None:     # a settings screen behind Movie rec quality
                continue
            group = groups.get(page["group"])
            if group is None:
                group = groups[page["group"]] = QTreeWidgetItem(root, [page["group"], ""])
            top = QTreeWidgetItem(group, [page["title"], "movie mode" if page["mode"] == "movie" else ""])
            for i, row in enumerate(page["rows"]):
                item = QTreeWidgetItem(top, [row["name"], ""])
                item.setData(0, CANON_ITEM, (page, i))
                tip = " / ".join(self.path(item)[1:]) + "\n" + row.get("help", "")
                if row.get("choices"):
                    tip += "\nChoices: " + row["choices"]
                item.setToolTip(0, tip)

    def items(self):
        stack = [self.tree.topLevelItem(i) for i in range(self.tree.topLevelItemCount())]
        while stack:
            item = stack.pop()
            yield item
            stack += [item.child(i) for i in range(item.childCount())]

    @staticmethod
    def path(item):
        names = []
        while item:
            names.append(item.text(0))
            item = item.parent()
        return tuple(reversed(names))

    def describe(self, item):
        row = item.data(0, Qt.UserRole)
        text = row.get("text") or ("" if row.get("value") is None else str(row["value"]))
        action = (row["menu"], row["entry"]) in ACTIONS
        if self.steps(item):
            text = text or "on the camera"
        elif item.childCount() and not row.get("writable"):
            text = ""
        item.setText(1, text)
        tip = " / ".join(self.path(item))
        shown = LABELS.get((row["menu"], row["entry"]))
        if shown:
            tip += f"\nCalled “{shown}” on the camera"
        if not (row.get("writable") or action or item.childCount() or self.steps(item) or
                (row["menu"], row["entry"]) in CANON):
            item.setForeground(0, Qt.gray)
            item.setForeground(1, Qt.gray)
            tip += "\n" + reason(row)
        item.setToolTip(0, tip)
        item.setToolTip(1, tip)

    def steps(self, item):
        """The way to an entry in the camera's menu if it can only be changed there, or nothing."""
        row = item.data(0, Qt.UserRole)
        if not row or row.get("writable") or item.childCount() or (row["menu"], row["entry"]) in {**ACTIONS, **CANON}:
            return None
        return None if row.get("why", "").startswith("shows information") else list(self.path(item)[1:])

    def on_camera(self, item):
        """Show an item in the camera's own menu."""
        canon, row = item.data(0, CANON_ITEM), item.data(0, Qt.UserRole)
        if row and (row["menu"], row["entry"]) in QUALITY:
            canon = QUALITY_ROW
        if canon:
            page, i = canon
            self.window.open_item(page["rows"][i]["name"], lambda menu: menu.canon(page, i))
        elif row and row["menu"] != PLAIN:
            chain = list(self.path(item)[1:])
            self.window.open_item(chain[-1], lambda menu: menu.magic(chain, self.rows), stop=True)

    def canon_row(self, item):
        """A list for a setting the PC can change itself, and the camera's menu for everything else."""
        page, i = item.data(0, CANON_ITEM)
        name = page["rows"][i]["name"]
        key = DIRECT.get(name)
        source = self.window.fields.get(key) if key else None
        show = "Open this item in the camera’s menu. Then change it on the picture of the camera’s screen."
        if source is None:
            w = button("Open", lambda: self.on_camera(item), tip=item.toolTip(0) + "\n" + show)
            w.setAccessibleName("Open " + name)
            self.tree.setItemWidget(item, 1, w)
            return
        w = self.canon_list(key, name, item.toolTip(0))
        self.tree.setItemWidget(item, 1, w)
        more = button("↗", lambda: self.on_camera(item), tip=show)
        more.setAccessibleName("Open " + name)
        self.tree.setItemWidget(item, 2, more)

    def canon_list(self, key, name, tip):
        """A second list for a Canon setting of the Camera and Video tabs."""
        source = self.window.fields[key]
        w = combo({source.itemText(n): source.itemData(n) for n in range(source.count())})
        w.setCurrentIndex(source.currentIndex())
        w.activated.connect(lambda _: self.window.call("canon_settings_set", key=key, value=w.currentData()))
        w.setAccessibleName(name)
        w.setToolTip(tip + "\nChanges on the camera at once")
        w.tool = "canon_settings_set"
        self.canon_editors.setdefault(key, []).append(w)
        return w

    def sync(self):
        """Canon's values were read again."""
        for key, editors in self.canon_editors.items():
            for w in editors:
                w.setCurrentIndex(w.findData(self.window.fields[key].currentData()))

    def open(self, parent):
        """Editors are made when their menu opens. The whole list has almost 300 entries."""
        for i in range(parent.childCount()):
            item = parent.child(i)
            if self.tree.itemWidget(item, 1):
                continue
            if item.data(0, CANON_ITEM):
                self.canon_row(item)
                continue
            row = item.data(0, Qt.UserRole)
            if row is None:
                continue
            action = ACTIONS.get((row["menu"], row["entry"]))
            if action:
                w = button("Run", lambda a=action: self.window.call("ml_menu_run", action=a),
                           tip=f'Start “{row["entry"]}” on the camera', tool="ml_menu_run")
            elif row.get("writable"):
                w = self.editor(item, row)
            elif (row["menu"], row["entry"]) in CANON:
                w = self.canon_list(CANON[row["menu"], row["entry"]], row["entry"], " / ".join(self.path(item)))
            elif self.steps(item):
                w = button("Open", lambda i=item: self.on_camera(i),
                           tip=f"{reason(row)}\nOpen it in the camera’s menu and change it on the picture of the camera’s screen.")
                w.setAccessibleName("Open " + row["entry"])
            else:
                continue
            item.setText(1, "")
            self.tree.setItemWidget(item, 1, w)
        self.window.apply_access()

    def editor(self, item, row):
        choices = named(row)
        if choices:
            w = combo(choices)
            w.setCurrentIndex(w.findData(row["value"]))
            w.activated.connect(lambda _: self.change(item, w.currentData()))
        else:
            w = QSpinBox()
            w.setKeyboardTracking(False)
            w.setRange(row.get("min", -2147483648), row.get("max", 2147483647))
            w.setValue(row["value"])
            w.wheelEvent = lambda event: event.ignore()
            w.valueChanged.connect(lambda number: self.change(item, number))
        limits = f'\n{row["min"]} to {row["max"]}' if "min" in row and not choices else ""
        w.setToolTip(f'{row["menu"]} / {row["entry"]}{limits}\nChanges on the camera at once')
        w.setAccessibleName(row["entry"])
        w.tool = "ml_menu_set"
        return w

    def change(self, item, number):
        row = item.data(0, Qt.UserRole)
        if number == row["value"]:
            return
        call = self.window.paced
        def work():
            try:
                return write(call, row, number), None
            except (RuntimeError, ValueError) as error:
                return row, error       # put the old value back
        def done(result):
            now, error = result
            self.put(item, now)
            if error:
                self.window.log(error, True)
            else:
                self.window.log(f'{row["entry"]} · {now.get("text") or now["value"]}')
                self.window.menu_changed(now)
        self.window.submit(f'Set {row["entry"]}', work, done)

    def put(self, item, row):
        item.setData(0, Qt.UserRole, row)
        for i, old in enumerate(self.rows):
            if (old["menu"], old["entry"]) == (row["menu"], row["entry"]):
                self.rows[i] = row
        w = self.tree.itemWidget(item, 1)
        if w:
            w.blockSignals(True)
            if hasattr(w, "findData"):
                w.setCurrentIndex(w.findData(row["value"]))
            elif hasattr(w, "setValue"):
                w.setValue(row["value"])
            w.blockSignals(False)
        else:
            self.describe(item)

    def update(self, menu, entry, value):
        """Another part of the panel changed this entry."""
        item = self.leaf.get((menu, entry))
        if item:
            row = dict(item.data(0, Qt.UserRole), value=value)
            row["text"] = next((n for n, v in named(row).items() if v == value), str(value))
            self.put(item, row)

    def value(self, menu, entry):
        item = self.leaf.get((menu, entry))
        return item.data(0, Qt.UserRole).get("value") if item else None

    def find(self, text):
        self.query.setText(text)
        self.query.setFocus()

    def filter(self):
        term = self.query.text().casefold()
        found = 0
        def visit(item, shown):
            nonlocal found
            canon = item.data(0, CANON_ITEM)
            text = item.text(0) + " " + item.text(1) + (" " + canon[0]["rows"][canon[1]].get("choices", "") if canon else "")
            row = item.data(0, Qt.UserRole)
            text += " " + LABELS.get((row["menu"], row["entry"]), "") if row else ""
            hit = shown or term in text.casefold()
            inside = [visit(item.child(i), hit) for i in range(item.childCount())]
            leaf = canon is not None or item.data(0, Qt.UserRole) is not None
            found += leaf and hit
            item.setHidden(not (hit or any(inside)))
            if term and any(inside):
                item.setExpanded(True)
            return hit or any(inside)
        for i in range(self.tree.topLevelItemCount()):
            visit(self.tree.topLevelItem(i), False)
        self.note.setText(f"{found} found" if term else
                          f"{found} menu items. A list or number changes the camera at once. "
                          "Open goes to the item in the camera’s own menu.")
