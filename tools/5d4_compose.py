"""Tethered double-exposure finder and electronic Live View frame grabs."""
import argparse
from contextlib import ExitStack
import hashlib
from importlib import import_module
import json
from pathlib import Path
import time
from PIL import Image, ImageOps

raw = import_module("5d4_stream")
SIZE = (raw.WIDTH // 2, raw.HEIGHT // 2)


def finder(data):
    """One monochrome alignment pixel per Bayer cell. Levels are provisional."""
    if len(data) != raw.SIZE:
        raise ValueError("expected one 1824 x 774 little-endian Bayer frame")
    # Mean of the two green sites on the FHD RGGB anti-diagonal.
    hi = bytes(data[1::2])
    rows = range(0, len(hi), 2 * raw.WIDTH)
    a = Image.frombytes("L", SIZE, b"".join(hi[y+1:y+raw.WIDTH:2] for y in rows))
    b = Image.frombytes("L", SIZE, b"".join(hi[y+raw.WIDTH:y+2*raw.WIDTH:2] for y in rows))
    return Image.blend(a, b, .5).point(
        [int(255 * (min(1, max(0, (x - 16) / 48)) ** .5)) for x in range(256)])


def reference(path):
    if path.suffix.lower() in (".raw", ".bin"):
        if path.stat().st_size != raw.SIZE:
            raise ValueError("select a single RAW frame")
        return finder(path.read_bytes())
    with Image.open(path) as photo:
        return ImageOps.fit(ImageOps.exif_transpose(photo).convert("L"), SIZE)


def compose(live, first, opacity):
    if not 0 <= opacity <= 100:
        raise ValueError("opacity must be 0 to 100")
    return live if first is None else Image.blend(live, first, opacity / 100)


def save(frame, folder):
    """Store a standalone one-frame stream compatible with verify and MLV export."""
    if len(frame.data) != raw.SIZE:
        raise ValueError("short RAW frame")
    folder.mkdir(parents=True, exist_ok=True)
    path = folder / f"LV-{time.time_ns()}-{frame.sequence}.raw"
    row = dict(sequence=1, timestamp_us=frame.timestamp_us, delta_us=0,
               copy_us=frame.copy_us, estimated_skips=0, source_sequence=frame.sequence,
               sha256=hashlib.sha256(frame.data).hexdigest())
    with path.open("xb") as out, raw.index_path(path).open("x") as log:
        if out.write(frame.data) != raw.SIZE:
            raise OSError("short write")
        print(json.dumps(raw.FORMAT), json.dumps(row), sep="\n", file=log)
    raw.verify(path)
    return path


def run(args):
    import tkinter as tk
    from tkinter import ttk
    first = reference(args.first) if args.first else None
    samples = [p.read_bytes() for p in args.replay] if args.replay else []
    if any(len(d) != raw.SIZE for d in samples):
        raise ValueError("invalid replay frame size")
    root = tk.Tk()
    root.title("5D IV   /   Double exposure     •     " + ("Replay" if samples else "Live View RAW"))
    screen = tk.Label(root, bg="black", borderwidth=0)
    screen.pack()
    bar = ttk.Frame(root, padding=10)
    bar.pack(fill="x")
    status = tk.StringVar(value="Reference loaded" if first else "Capture the first frame to begin")
    opacity = tk.IntVar(value=40)
    visible = tk.BooleanVar(value=True)
    ttk.Label(root, textvariable=status, padding=6).pack(anchor="w")
    frame = live = None
    index = 0

    def capture(lock):
        nonlocal first
        if frame is None:
            return
        try:
            path = save(frame, args.output)
        except (ValueError, OSError) as exc:
            status.set(f"Save failed • {exc}")
            return
        if lock:
            first = live.copy()
            visible.set(True)
        status.set(("Reference locked" if lock else "Unblended frame saved") + f"   •   {path.name}")

    def clear():
        nonlocal first
        first = None
        status.set("Reference cleared")

    ttk.Button(bar, text="Save & lock first", command=lambda: capture(True)).pack(side="left")
    ttk.Checkbutton(bar, text="Show first", variable=visible).pack(side="left", padx=10)
    tk.Scale(bar, from_=0, to=100, orient="horizontal", variable=opacity,
             length=220, label="First image (%)").pack(side="left")
    ttk.Button(bar, text="Clear", command=clear).pack(side="left", padx=10)
    ttk.Button(bar, text="Save clean RAW", command=lambda: capture(False)).pack(side="right")
    root.bind("<Escape>", lambda e: root.destroy())
    with ExitStack() as stack:
        if not samples:
            ptp = raw.PTP({(raw.OP, raw.NEXT): (raw.SIZE,)})
            stack.callback(ptp.close)
            source = stack.enter_context(raw.Stream(ptp))

        def update():
            nonlocal index, live, frame
            try:
                if samples:
                    frame = raw.Frame(memoryview(samples[index % len(samples)]),
                                      index + 1, index * raw.PERIOD, 0, 0, 0)
                else:
                    frame = source.next_frame()
                index += 1
                live = finder(frame.data)
                preview = compose(live, first if visible.get() else None, opacity.get())
                ppm = f"P5\n{SIZE[0]} {SIZE[1]}\n255\n".encode() + preview.tobytes()
                screen.photo = tk.PhotoImage(data=ppm, format="PPM")
                screen.configure(image=screen.photo)
            except Exception as exc:
                frame = None
                stack.close()
                status.set(f"Stopped • {exc}")
                return
            root.after(150 if samples else 10, update)

        root.after(0, update)
        root.mainloop()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--first", type=Path, help="JPEG, PNG or single stock .raw/.bin")
    parser.add_argument("--replay", type=Path, nargs="+", help="offline stock frames, no USB")
    parser.add_argument("--output", type=Path, default=Path("LV-stills"))
    run(parser.parse_args())
