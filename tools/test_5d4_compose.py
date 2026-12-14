"""Offline smoke test. Use --gui under a test X server to exercise Tk controls."""
from importlib import import_module
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from types import SimpleNamespace

app = import_module("5d4_compose")
raw = app.raw


def check(folder, inputs):
    a, b = inputs
    first, live = map(app.reference, inputs)
    assert first.size == live.size == app.SIZE and first != live
    assert app.compose(live, first, 0) == live
    assert app.compose(live, first, 100) == first
    assert app.compose(live, None, 40) == live
    mid = app.compose(live, first, 50)
    assert mid != live and mid != first
    assert all(abs(2*z-x-y) <= 1 for x,y,z in zip(first.tobytes(),live.tobytes(),mid.tobytes()))
    for p in (a,b):
        data = p.read_bytes()
        frame = raw.Frame(memoryview(data), 77, 123456, 40000, 12000, 0)
        dest = app.save(frame, folder)
        assert dest.read_bytes() == data and app.reference(dest) == app.reference(p)
        raw.export_mlv(dest, dest.with_suffix(".mlv"))
        assert dest.with_suffix(".mlv").read_bytes().endswith(data)
    print("Blending, RAW verification and lossless MLV wrapping passed")


def gui(folder, inputs):
    import tkinter as tk
    from unittest.mock import patch
    original = tk.Tk.mainloop
    results = []

    def simulate(root):
        def press():
            try:
                assert root.winfo_children()[0].photo.width() == app.SIZE[0]
                for widget in root.winfo_children()[1].winfo_children():
                    if isinstance(widget, (app_ttk.Button, app_ttk.Checkbutton)):
                        widget.invoke()
                results.append(True)
            finally:
                root.destroy()
        root.after(420, press)
        original(root)

    from tkinter import ttk as app_ttk
    with patch.object(tk.Tk, "mainloop", simulate):
        app.run(SimpleNamespace(first=inputs[0], replay=inputs, output=folder))
    files = list(folder.glob("*.raw"))
    assert results and len(files)==2
    for path in files:
        raw.verify(path)
        assert path.read_bytes() in [p.read_bytes() for p in inputs]
    print("Tk replay and both capture buttons passed")


if __name__ == "__main__":
    with TemporaryDirectory() as tmp:
        inputs = [Path(p) for p in sys.argv[1:] if p != "--gui"]
        check(Path(tmp)/"codec", inputs)
        if "--gui" in sys.argv:
            gui(Path(tmp)/"ui", inputs)
