"""Write Magic Lantern's part of menus.json again after its pages in Canon's menu changed. Canon's part stays.

    make_menus.py ML_SRC MENU_LIST

ML_SRC is the src folder with menu_pages_5d4.h and menu_text_5d4.h. MENU_LIST is the page list that menu_dump.py prints
from a running build of it. Only the table of pages and the hidden entries are stored. camera_menu.layout() makes the
pages from them and the entries of the connected camera, so other modules need no new file. The list checks that: nothing
is written unless layout() gives the same pages."""
import json
import re
import sys
from pathlib import Path

GROUPS = {"SHOOT": "Shoot", "FOCUS": "AF", "SETUP": "Set up", "RAW": "RAW video", "DISPLAY": "Display",
          "MODULES": "Modules", "DEBUG": "Debug"}
OUT = Path(__file__).with_name("menus.json")
STRING = r'"((?:[^"\\]|\\.)*)"'


def block(text, name):
    """What is between the braces of a C table."""
    start = text.index("{", text.index(name))
    depth = 0
    for i in range(start, len(text)):
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        if not depth:
            return text[start + 1:i]
    raise ValueError(f"{name} does not end")


def table(src):
    """The pages as the camera's source defines them, and the entries that never get a row of their own."""
    text = (src / "menu_pages_5d4.h").read_text(encoding="utf-8")
    words = dict(re.findall(r"#define\s+(\w+)\s+" + STRING, text))
    value = lambda s: s[1:-1] if s.startswith('"') else words.get(s)
    pages = []
    for group, title, items in re.findall(r'\{\s*PG_(\w+),\s*(\w+|"[^"]*"),\s*\{(.*?)\}\s*\}\s*\}', block(text, "pg_defs[]"), re.S):
        found = [[value(m), None if e == "0" else value(e)]
                 for m, e in re.findall(r'\{\s*(\w+|"[^"]*"),\s*(\w+|"[^"]*")\s*\}', items + "}")]
        pages.append({"group": GROUPS[group], "title": value(title), "items": [i for i in found if i[0]]})
    order = list(GROUPS.values())       # the groups are built in the order of their numbers, not of the table
    numbers = re.search(r"enum \{ (PG_SHOOT.*?), PG_GROUPS", text)[1].replace("PG_", "").split(", ")
    if [GROUPS[n] for n in numbers] != order:
        raise ValueError("The groups changed, see GROUPS")
    pages.sort(key=lambda p: order.index(p["group"]))
    placed = block((src / "menu_text_5d4.h").read_text(encoding="utf-8"), "pg_hidden[]")
    return pages, [list(x) for x in re.findall(r"\{\s*" + STRING + r",\s*" + STRING + r"\s*\}", placed)]


def labels(src):
    """(menu, label on the page): name of the setting."""
    text = block((src / "menu_text_5d4.h").read_text(encoding="utf-8"), "pg_texts[]")
    return {(m, label): entry for m, entry, label in
            re.findall(r"\{\s*" + STRING + r",\s*" + STRING + r",\s*" + STRING + ",", text)}


def read(lines, names):
    """The list's pages, its entries like ml_menu_list gives them, and the hidden ones."""
    pages, rows, hidden, way = [], {}, [], []
    for number, line in enumerate(lines, 1):
        title = re.match(r"== (\w+)/\d+ (.*\S)", line)
        if title:
            pages.append((GROUPS[title[1]], title[2], []))
        if title or not line.strip():
            continue
        depth = (len(line) - len(line.lstrip(" "))) // 2
        name = re.sub(r"\s+\{.*", "", line.split("  |")[0].split(" | ")[0]).strip()
        off, name = name.endswith("*hid"), name.removesuffix("*hid").strip()
        if depth:
            menu = way[depth - 1]
        else:
            row = re.fullmatch(r"(.*) \[([^\]]+)\]", name)
            if not row:
                raise ValueError(f"line {number}: no menu after the name")
            menu, name = row[2], names.get((row[2], row[1]), row[1])
            pages[-1][2].append(name)
        way[depth:] = [name]
        if off and [menu, name] not in hidden:
            hidden.append([menu, name])
        rows.setdefault((menu, name, 0 if menu != "Modules" else number), {"menu": menu, "entry": name, "value": 1})
    return pages, list(rows.values()), hidden


def main(src, menu_list):
    from .camera_menu import layout
    old = json.loads(OUT.read_text(encoding="utf-8"))
    pages, placed = table(src)
    names = labels(src)
    listed, rows, hidden = read(menu_list.read_text(encoding="utf-8").splitlines(), names)
    new = {"groups": old["groups"], "canon": old["canon"], "ml": pages, "ml_elsewhere": placed,
           "ml_labels": [[menu, entry, label] for (menu, label), entry in names.items()],
           "ml_hidden": [h for h in hidden if h[1] != "(empty)"]}
    # Advanced entries show in their submenu only. The table does not say which ones are, the list does.
    on_page = {(r["menu"], r["entry"]) for r in rows if any(r["entry"] in p[2] for p in listed)}
    tops = {m for d in pages for m, e in d["items"]}
    advanced = [[r["menu"], r["entry"]] for r in rows if r["menu"] in tops and (r["menu"], r["entry"]) not in on_page
                and [r["menu"], r["entry"]] not in placed + hidden]
    # Movie rec quality replaced the row of the RAW video settings, so a list no longer has all of them. What an
    # earlier list told about the missing ones still holds.
    known = {(r["menu"], r["entry"]) for r in rows}
    kept = lambda key: [x for x in old[key] if tuple(x) not in known and x not in placed]
    new["ml_elsewhere"] = placed + advanced + kept("ml_elsewhere")
    new["ml_hidden"] += [x for x in kept("ml_hidden") if x not in new["ml_hidden"]]
    print("only in a submenu:", ", ".join(e for _, e in advanced))
    made = [(p["group"], p["title"], [r for r in p["rows"] if r != "Canon format"]) for p in layout(rows, new)]
    if made != listed:
        for a, b in zip(made + [None] * len(listed), listed):
            if a != b:
                print("made  ", a, "\nlisted", b)
        raise SystemExit("layout() does not match the list. The camera's rules changed. Nothing written.")
    line = lambda x: json.dumps(x, ensure_ascii=False)
    lines = lambda x: "[\n" + ",\n".join(map(line, x)) + "]"
    OUT.write_text(f'{{"groups": {line(new["groups"])},\n"canon": {lines(new["canon"])},\n"ml": {lines(new["ml"])},\n'
                   f'"ml_elsewhere": {line(new["ml_elsewhere"])},\n"ml_labels": {lines(new["ml_labels"])},\n'
                   f'"ml_hidden": {line(new["ml_hidden"])}}}\n', encoding="utf-8")
    print(len(listed), "pages match the list")


if __name__ == "__main__":
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    __package__ = "gui"
    import gui      # noqa: F401  relative imports need it
    main(*map(Path, sys.argv[1:]))
