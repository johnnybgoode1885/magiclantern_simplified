"""Magic Lantern's menus as a tree, read from the connected build. Each value changes on the camera at once."""
from PySide6.QtCore import Qt
from PySide6.QtWidgets import QHeaderView, QLineEdit, QSizePolicy, QSpinBox, QTreeWidget, QTreeWidgetItem
from .widgets import button, combo, label

PLAIN = "Magic Lantern startup"
NAMES = {"module.autoload": "Load modules at startup", "module.console": "Show console after loading",
         "battery.drain.rate.rev": "Battery drain rate", "card.test": "Card test at startup",
         "cf.workaround": "CF card workaround"}
# Entries that start something. The camera allows only these by name.
ACTIONS = {("Creative modes", "Make picture"): "creative_make", ("HDR+ / Night Sight", "Merge last burst"): "hdr_merge",
           ("Creative modes", "Pre-capture"): "precapture_save", ("High speed RAW clip", "Record clip"): "hfr_clip"}
# These show a Canon setting. The Camera tab changes it.
CANON = {("Expo", x) for x in ("White Balance", "ISO", "Shutter", "Aperture", "Picture Style")} | {
    ("ISO", x) for x in ("Equivalent ISO", "Canon analog ISO")} | {
    ("White Balance", x) for x in ("White Balance", "WBShift G/M", "WBShift B/A")} | {
    ("Picture Style", x) for x in ("Active style", "Sharpness strength", "Contrast", "Saturation", "Color Tone")}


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
    if (row["menu"], row["entry"]) in CANON:
        return "Canon setting. Change it in the Camera tab."
    why = row.get("why") or "The camera does not allow a change over USB"
    return why[0].upper() + why[1:] + "."


class MenuTree:
    def __init__(self, window, page):
        self.window = window
        self.rows = []
        self.query = QLineEdit()
        self.query.setPlaceholderText("Find a setting…")
        self.query.setClearButtonEnabled(True)
        self.query.setToolTip("Searches menu names, entry names and values")
        self.query.textChanged.connect(self.filter)
        page.line(self.query, button("Reload", self.load, tip="Read every ML menu entry from the camera again"))
        self.note = label("", "muted", True)
        page.line(self.note)
        self.tree = QTreeWidget()
        self.tree.setColumnCount(2)
        self.tree.setHeaderHidden(True)
        self.tree.setIndentation(14)
        self.tree.setMinimumHeight(330)
        self.tree.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Expanding)
        self.tree.setAccessibleName("Magic Lantern menus")
        self.tree.header().setStretchLastSection(False)
        self.tree.header().setSectionResizeMode(0, QHeaderView.Stretch)
        self.tree.header().setSectionResizeMode(1, QHeaderView.Fixed)
        self.tree.header().resizeSection(1, 150)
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
                item = QTreeWidgetItem(self.tree, [menu, ""])
                fill(item, menu, {menu})
        for item in self.items():
            if self.path(item) in opened:
                item.setExpanded(True)
        self.filter()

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
        if item.childCount() and not row.get("writable"):
            text = ""
        elif not row.get("writable") and not action and "starts an action" in row.get("why", ""):
            text = "on the camera"
        item.setText(1, text)
        tip = " / ".join(self.path(item))
        if not row.get("writable") and not action and not item.childCount():
            item.setForeground(0, Qt.gray)
            item.setForeground(1, Qt.gray)
            tip += "\n" + reason(row)
        item.setToolTip(0, tip)
        item.setToolTip(1, tip)

    def open(self, parent):
        """Editors are made when their menu opens. The whole list has almost 300 entries."""
        for i in range(parent.childCount()):
            item = parent.child(i)
            if self.tree.itemWidget(item, 1):
                continue
            row = item.data(0, Qt.UserRole)
            action = ACTIONS.get((row["menu"], row["entry"]))
            if action:
                w = button("Run", lambda a=action: self.window.call("ml_menu_run", action=a),
                           tip=f'Start “{row["entry"]}” on the camera', tool="ml_menu_run")
            elif row.get("writable"):
                w = self.editor(item, row)
            elif (row["menu"], row["entry"]) in CANON:
                w = button("Camera tab", lambda: self.window.tabs.setCurrentIndex(0),
                           tip="This is a Canon setting. Change it in the Camera tab.")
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
            hit = shown or term in (item.text(0) + " " + item.text(1)).casefold()
            inside = [visit(item.child(i), hit) for i in range(item.childCount())]
            leaf = item.data(0, Qt.UserRole) is not None
            found += leaf and hit
            item.setHidden(not (hit or any(inside)))
            if term and any(inside):
                item.setExpanded(True)
            return hit or any(inside)
        for i in range(self.tree.topLevelItemCount()):
            visit(self.tree.topLevelItem(i), False)
        change = sum(bool(r.get("writable")) for r in self.rows)
        self.note.setText(f"{found} found" if term else
                          f"{len(self.rows)} settings, {change} can be changed here. Changes apply at once." if self.rows
                          else "Connect a camera to load its menus.")
