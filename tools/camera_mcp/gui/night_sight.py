"""Night Sight sets merged on the PC, with the camera module's own merge in ../pc_merge."""
import os
import re
import shutil
import signal
import subprocess
import tempfile
import threading
import time
from dataclasses import dataclass, field
from pathlib import Path

from .canon_remote import copy_from_card

SOURCE = Path(__file__).resolve().parents[1] / "pc_merge"
BUILD = Path(__file__).resolve().parent / "build"
MOST = 100                      # shots in one set
SCRATCH = 64_000_000            # free disk the merge needs per shot
LIST = re.compile(r"HDR_\w+\.TXT", re.I)
SERIES = re.compile(r"NSGT\w+\.MLV", re.I)


def programs():
    """Compile the merge once, and again when its source changes."""
    newest = max(f.stat().st_mtime for f in SOURCE.rglob("*.[ch]"))
    made = BUILD / "hdrplus_burst", BUILD / "hdrplus_folder"
    for program, flags in zip(made, (["-fopenmp"], [])):
        if program.exists() and program.stat().st_mtime >= newest:
            continue
        BUILD.mkdir(exist_ok=True)
        fresh = program.with_suffix(".new")
        try:
            r = subprocess.run(["cc", "-O2", *flags, str(SOURCE / "tests" / (program.name + ".c")), "-lm", "-o", str(fresh)],
                               capture_output=True, text=True)
        except FileNotFoundError:
            raise RuntimeError("The merge needs a C compiler (gcc) on this PC") from None
        if r.returncode:
            raise RuntimeError("Could not build the merge: " + r.stderr[-600:])
        fresh.replace(program)
    return made


def read_list(text):
    """The photos named in a list from the camera."""
    lines = text.splitlines()
    shots = [int(x.split()[1]) for x in lines if re.fullmatch(r"shots \d+\s*", x)]
    names = [x.split()[1] for x in lines if re.match(r"shot \S+", x)]
    if not lines or not lines[0].startswith("HDRPLUS 1") or not shots:
        raise RuntimeError("This is not a Night Sight list")
    if any(not re.fullmatch(r"\w+\.CR2", n, re.I) for n in names):
        raise RuntimeError("The Night Sight list has an unexpected file name")
    if len(names) != shots[0]:
        raise RuntimeError(f"The list names {len(names)} of {shots[0]} shots. The series was not finished")
    if len(names) < 2:
        raise RuntimeError("Only one shot was taken, so there is nothing to merge")
    return names


@dataclass
class Set:
    """Photos that become one picture. On a card: name, size and folder of each file."""
    name: str
    files: list
    volume: str = ""
    folder: str = ""
    when: int = 0
    extra: list = field(default_factory=list)       # copied along, not given to the merge

    def __str__(self):
        silent = SERIES.fullmatch(Path(str(self.files[0][0] if self.volume else self.files[0])).name)
        what = "silent series" if silent else f"{len(self.files)} shots"
        if not self.volume:
            return f"{self.name}   ·   {what}"
        size = sum(s for _, s in self.files + self.extra)
        return f"{self.name}   ·   {what}   ·   {size / 1e6:.0f} MB   ·   {self.volume.upper()} card"


def chosen(paths):
    """Sets from files the user picked."""
    paths = sorted(map(Path, paths), key=lambda p: p.name)
    photos = [p for p in paths if p.suffix.upper() == ".CR2"]
    sets = [Set(p.stem, [p]) for p in paths if p.suffix.upper() == ".MLV"]
    for p in paths:
        if p.suffix.upper() == ".TXT":
            here = {f.name.upper(): f for f in p.parent.iterdir()}
            names = read_list(p.read_text(errors="replace"))
            missing = [n for n in names if n.upper() not in here]
            if missing:
                raise RuntimeError(f"{p.name}: {missing[0]} is not in the same folder")
            sets.append(Set(p.stem, [here[n.upper()] for n in names]))
    if len(photos) == 1:
        raise RuntimeError("Choose all photos of the series, at least two")
    if photos:
        sets.append(Set(photos[0].stem, photos))
    for s in sets:
        if len(s.files) > MOST:
            raise RuntimeError(f"At most {MOST} shots make one picture")
    return sets


def listing(call, volume, path):
    cursor = {}
    while True:
        page = call("fs_list", volume=volume, path=path, limit=32, **cursor)
        yield from page["entries"]
        if not page.get("next_cursor"):
            return
        cursor = {"cursor": page["next_cursor"]}


def on_cards(session):
    """Sets on the camera's cards, the newest first, and what was wrong with others."""
    call, sets, notes = session.paced, [], []
    for volume in [v["id"] for v in call("fs_volumes")["volumes"] if v["present"]]:
        for d in [e for e in listing(call, volume, "/DCIM") if e["type"] == "dir"]:
            folder = "/DCIM/" + d["name"]
            files = {e["name"].upper(): e for e in listing(call, volume, folder) if e["type"] == "file" and e["size"]}
            for name, e in files.items():
                size = lambda n: (files[n.upper()]["name"], int(files[n.upper()]["size"]))
                stem, when = Path(e["name"]).stem, int(e.get("mtime") or 0)
                if SERIES.fullmatch(name):
                    more = Path(name).stem + ".M00"
                    sets.append(Set(stem, [size(name)], volume, folder, when, [size(more)] if more in files else []))
                elif LIST.fullmatch(name):
                    try:
                        with tempfile.TemporaryDirectory() as t:
                            text = Path(copy_from_card(session, volume, f"{folder}/{e['name']}", t)).read_text(errors="replace")
                        names = read_list(text)
                        missing = [n for n in names if n.upper() not in files]
                        if missing:
                            raise RuntimeError(f"{missing[0]} is no longer on the card")
                        sets.append(Set(stem, [size(n) for n in names], volume, folder, when, [size(name)]))
                    except RuntimeError as error:
                        if session.tx.broken:
                            raise
                        notes.append(f"{e['name']}: {error}")
    return sorted(sets, key=lambda s: (s.when, s.name), reverse=True), notes


def room(folder, need):
    free = shutil.disk_usage(folder).free
    if free < need + 1_000_000_000:
        raise RuntimeError(f"Not enough space in the PC folder: {need / 1e9 + 1:.1f} GB needed, {free / 1e9:.1f} GB free")


def shots(s):
    """Frames in a set. A silent series is uncompressed, about 55 MB a frame."""
    if len(s.files) > 1:
        return len(s.files)
    parts = [size for _, size in s.files + s.extra] if s.volume else [
        p.stat().st_size for p in (s.files[0], s.files[0].with_suffix(".M00")) if p.exists()]
    return min(MOST, sum(parts) // 54_000_000 + 1)


def fetch(session, sets, folder, stop, progress):
    """Copy the photos of these sets from the card, each set into its own folder. Files already there are kept."""
    room(folder, sum(size for s in sets for _, size in s.files + s.extra) + max(map(shots, sets)) * SCRATCH)
    local = []
    for s in sets:
        target = Path(folder).expanduser() / s.name
        target.mkdir(exist_ok=True)
        have = []
        for i, (name, size) in enumerate(s.files + s.extra):
            if stop.is_set():
                raise RuntimeError("Stopped. The photos stay on the card")
            progress(f"Copying {s.name}, {i + 1} of {len(s.files + s.extra)}")
            file = target / name
            if not file.exists() or file.stat().st_size != size:
                with tempfile.TemporaryDirectory(dir=target) as part:       # a name appears only when it is complete
                    Path(copy_from_card(session, s.volume, f"{s.folder}/{name}", part)).replace(file)
            have.append(file)
        local.append(Set(s.name, have[:len(s.files)]))
    return local


class Merge(threading.Thread):
    """Runs the merge beside everything else. Low priority, so that a recording to this PC keeps up."""

    def __init__(self, folder, sets=None, source=None):
        super().__init__(daemon=True)
        self.folder, self.sets, self.source = Path(folder).expanduser(), sets, source
        self.saved, self.messages = [], []          # finished pictures (JPG); (text, is_error)
        self.now, self.since = "Preparing", time.monotonic()
        self.process, self.stopped, self.lock = None, False, threading.Lock()

    def stop(self):
        with self.lock:
            self.stopped = True
            if self.process and self.process.poll() is None:
                os.killpg(self.process.pid, signal.SIGTERM)

    def run(self):
        try:
            burst, folder = programs()
            if self.source:
                self.whole_folder(folder)
            else:
                for s in self.sets:
                    if self.stopped:
                        break
                    self.one(burst, s)
        except Exception as error:
            self.messages.append((str(error), True))
        if self.stopped:
            self.messages.append(("Merging stopped. The photos are unchanged", False))

    def execute(self, args, line=lambda text: None):
        env = dict(os.environ, OMP_NUM_THREADS=str(max(1, (os.cpu_count() or 2) // 2)))
        env.pop("CAMERA_MCP_GRANT_KEY_FILE", None)
        with self.lock:
            if self.stopped:
                return 1, []
            self.process = subprocess.Popen(["nice", "-n", "15", *map(str, args)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                            text=True, errors="replace", env=env, start_new_session=True)
        out = []
        with self.process.stdout as lines:
            for text in lines:
                out.append(text.rstrip())
                line(text.rstrip())
        return self.process.wait(), out

    def begin(self, text):
        self.now, self.since = text, time.monotonic()

    def one(self, burst, s):
        dng = self.folder / f"HDR_{Path(s.files[0]).stem}.DNG"
        jpg = Path(str(dng) + ".JPG")
        if dng.exists():
            self.messages.append((f"{dng.name} exists already", False))
            if jpg.exists():
                self.saved.append(jpg)
            return
        room(self.folder, shots(s) * SCRATCH)
        self.begin(f"Merging {s}")
        code, out = self.execute([burst, dng, *s.files])
        if code or self.stopped:
            for f in (dng, jpg):
                f.unlink(missing_ok=True)
            if not self.stopped:
                self.messages.append((f"{s.name} could not be merged. " + (out[-1] if out else "The photos do not belong together or are damaged"), True))
            return
        used = next((x.split(",")[1].strip() for x in out if x.startswith("reference ")), "")
        self.messages.append((f"Saved {dng} and {jpg.name}" + (f", {used} of {shots(s)} shots" if used and len(s.files) > 1 else ""), False))
        self.saved.append(jpg)

    def whole_folder(self, folder):
        here = list(Path(self.source).iterdir())
        most = max([sum(p.suffix.upper() == ".CR2" for p in here)] + [shots(Set(p.stem, [p])) for p in here if SERIES.fullmatch(p.name)])
        room(self.folder, min(MOST, most) * SCRATCH)
        before = {p.name for p in self.folder.iterdir()}
        self.begin("Looking for series")
        def line(text):
            found = re.match(r".*/HDR_([^/]+)\.DNG: (.+)", text)
            if found:
                self.begin(f"Merging {found[1]}   ·   {found[2]}")
        code, out = self.execute([folder, self.source, self.folder], line)
        new = sorted(p for p in self.folder.glob("HDR_*.DNG") if p.name not in before)
        if self.stopped and new:
            last = max(new, key=lambda p: p.stat().st_mtime_ns)      # the one that was being written
            last.unlink()
            new.remove(last)
        for jpg in self.folder.glob("HDR_*.DNG.JPG"):
            if jpg.name not in before and not jpg.with_suffix("").exists():
                jpg.unlink()
        self.saved += [Path(str(p) + ".JPG") for p in new]
        if self.stopped:
            return
        for text in out:
            if "skipped" in text or "is not here" in text or "cannot open" in text:
                self.messages.append((text, True))
        counts = re.fullmatch(r"(\d+) bursts, (\d+) failed, (\d+) single shots", out[-1] if out else "")
        if not counts:
            raise RuntimeError("The merge ended early. " + (out[-1] if out else ""))
        found, failed, single = map(int, counts.groups())
        done = found - failed - len(new)
        text = f"{found} series found: {len(new)} merged" + (f", {done} merged before" if done > 0 else "") + (
            f", {failed} failed" if failed else "") + f". {single} photos belong to no series. Pictures are in {self.folder}"
        self.messages.append((text, bool(code)))
