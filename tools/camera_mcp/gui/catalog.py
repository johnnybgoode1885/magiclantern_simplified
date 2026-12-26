"""Discover MCP settings on the connected build. No writes during discovery."""
from PySide6.QtWidgets import QLineEdit
from .widgets import button, combo, label


# Values are the Canon MCP wire codes. Keep the labels out of write requests.
CHOICES = {
    "drive": {"Single": 0, "High speed": 4, "Low speed": 5, "Silent single": 19,
              "Silent burst": 20, "Timer 10 s": 16, "Timer 2 s": 17},
    "af_mode": {"One Shot": 0, "AI Servo": 1, "AI Focus": 2},
    "metering": {"Spot": 1, "Evaluative": 3, "Partial": 4, "Center weighted": 5},
    "movie_audio": {"On": "on", "Off": "off"},
    "exposure_simulation": {"Enable": 1, "During DOF preview": 0, "Disable": 3},
    "picture_style": {x: x for x in ("Auto", "Standard", "Portrait", "Landscape",
        "Fine Detail", "Neutral", "Faithful", "Monochrome", "UserDef1", "UserDef2", "UserDef3")},
    "picture_style_sharpness": {str(i): i for i in range(8)},
    "exposure_compensation": {f"{i/8:+g} EV": i for i in range(-40, 41)
                              if abs(i) % 8 in (0, 3, 4, 5)},
}
for field in ("contrast", "saturation", "color_tone"):
    CHOICES["picture_style_" + field] = {str(i): i for i in range(-4, 5)}


def choices(row):
    """Named values for the dropdown, as {label: wire value}."""
    if row["source"] == "Canon":
        return CHOICES.get(row["key"], {})
    names = row.get("choices") or []
    if "min" not in row or len(names) != row["max"] - row["min"] + 1 or len(set(names)) != len(names):
        return {}
    return {name: row["min"] + i for i, name in enumerate(names)}


def catalog(session, source):
    tool = {"Canon": "canon_settings_list", "ML menus": "ml_menu_list",
            "ML config": "ml_settings_list"}[source]
    rows, seen = [], set()
    args = {"limit": 16}
    while True:
        page = session.invoke(tool, **args)
        for item in page["settings"]:
            if source == "ML menus":
                title = f'{item["menu"]}  /  {item["entry"]}'
            else:
                title = (item.get("group", "Config") + "  /  " + item["key"]).replace("_", " ")
            rows.append(dict(item, title=title, source=source))
        cursor = page.get("next_cursor")
        if not cursor:
            return sorted(rows, key=lambda r: r["title"].casefold())
        if cursor in seen or len(seen) >= 128:
            raise RuntimeError("Invalid settings pagination")
        seen.add(cursor)
        args["cursor"] = cursor


def access(session, row, change=None):
    if change is not None and not row.get("writable", True):
        raise ValueError("Read-only, " + row["why"] if row.get("why") else "This setting is read-only")
    if row["source"] == "ML menus":
        path = dict(menu=row["menu"], entry=row["entry"])
        if change is not None:
            number = int(change)
            if "min" not in row or not row["min"] <= number <= row["max"]:
                raise ValueError("Outside the menu range")
            session.invoke("ml_menu_set", **path, value=number)
        result = session.invoke("ml_menu_get", **path)
    else:
        canon = row["source"] == "Canon"
        prefix = "canon_settings_" if canon else "ml_settings_"
        if change is not None:
            args = {"value": change} if canon else {"value": int(change), "persist": False}
            session.invoke(prefix + "set", key=row["key"], **args)
        result = session.invoke(prefix + "get", keys=[row["key"]])["values"][0]
        if result["key"] != row["key"]:
            raise ValueError("Settings readback key changed")
    if change is not None and str(result["value"]) != str(change):
        raise RuntimeError(f'Check camera. Read back {result["value"]!r}')
    return result


class Browser:
    def __init__(self, window, page):
        self.window = window
        page.heading("Camera and ML settings")
        self.source = combo(["ML menus", "Canon", "ML config"])
        page.line(self.source, button("Load settings", self.load))
        self.query = QLineEdit()
        self.query.setPlaceholderText("Find a setting…")
        page.line(self.query)
        self.items = combo([])
        page.line(self.items)
        self.note = label("", "muted", True)
        page.line(self.note)
        self.editor = QLineEdit()
        self.editor.setPlaceholderText("Value")
        self.read = button("Read", lambda: self.run(False))
        self.apply = button("Apply", lambda: self.run(True))
        self.choice = combo([])
        page.line(self.editor, self.choice, self.read, self.apply)
        self.choice.currentIndexChanged.connect(
            lambda i: self.apply.setEnabled(i >= 0 and self.choice.isEnabled()))
        self.source.currentIndexChanged.connect(self.reset)
        self.query.textChanged.connect(self.filter)
        self.items.currentIndexChanged.connect(self.select)
        self.reset()

    def reset(self):
        self.rows = []
        self.query.clear()
        self.filter()

    def load(self):
        session, source = self.window.session, self.source.currentText()
        self.reset()
        def loaded(rows):
            self.rows = rows
            self.filter()
        self.window.submit("Load " + source, lambda: catalog(session, source), loaded)

    def filter(self):
        self.items.clear()
        term = self.query.text().casefold().replace("_", " ")
        for row in self.rows:
            if term in row["title"].casefold():
                self.items.addItem(row["title"], row)
        self.select()

    def select(self):
        self.apply.setEnabled(False)
        self.editor.clear()
        self.editor.setEnabled(False)
        row = self.items.currentData()
        self.choice.setEnabled(False)
        self.choice.clear()
        key = row["key"] if row and row["source"] == "Canon" else ""
        named = choices(row) if row else {}
        for title, code in named.items():
            self.choice.addItem(title, str(code))
        self.choice.setCurrentIndex(-1)
        self.choice.setVisible(bool(named))
        self.editor.setVisible(not named)
        self.read.setEnabled(bool(row))
        if not row:
            self.note.setText("No matches" if self.rows else "Load the connected camera’s settings.")
            return
        details = [f"{self.items.count()} setting" + ("s" if self.items.count() != 1 else ""), "Writable" if row.get("writable",True) else "Read-only"]
        if row.get("why"):
            details.append(row["why"])
        if "min" in row:
            details.append(f'{row["min"]} to {row["max"]}')
        elif row.get("value", 0) is None:
            details.append("No value to read")
        elif "type" in row:
            details.extend([row["type"], row.get("unit"), row["persistence"]])
        else:
            details.append("RAM edit")
        if key == "clock":
            details.append("Local time YYYY-MM-DDTHH:MM:SS")
        if key in ("af_mode", "exposure_simulation"):
            details.append("Photo mode")
        if key == "movie_audio":
            details.append("Movie mode")
        self.note.setText("  ·  ".join(filter(None, details)))

    def run(self, write):
        row = self.items.currentData()
        change = None
        if write:
            change = self.choice.currentData() if self.choice.count() else self.editor.text().strip()
            if change is None:
                return
        session = self.window.session
        self.apply.setEnabled(False)
        def display(result):
            if row != self.items.currentData() or session is not self.window.session:
                return
            val = result["value"]
            text = result.get("text") or result.get("reason") or val
            self.select()
            self.note.setText(self.note.text() + f"\nObserved   {text}")
            self.editor.setText("" if val is None else str(val))
            edit = val is not None and row.get("writable", True) and session.profile != "read-only"
            self.editor.setEnabled(edit)
            self.choice.setEnabled(edit)
            self.choice.setCurrentIndex(self.choice.findData(str(val)))
            self.apply.setEnabled(edit and (not self.choice.count() or self.choice.currentIndex() >= 0))
        self.window.submit(("Apply " if write else "Read ") + row["title"],
                           lambda: access(session, row, change), display)
