"""Check the stack gate against synthetic compiler reports."""
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import check_ptp_stack as gate


def node(name, size, kind="static"):
    return f'node: {{ title: "{name}" label: "{name}\\n{size} bytes ({kind})" }}\n'


def edge(a, b):
    return f'edge: {{ sourcename: "{a}" targetname: "{b}" }}\n'


with tempfile.TemporaryDirectory() as tmp:
    graph = Path(tmp) / "rawusb.ci"
    graph.with_suffix(".o").touch()
    graph.with_suffix(".su").write_text("fixture\n")

    def check(report, expected=None):
        graph.write_text(report)
        try:
            with redirect_stdout(StringIO()):
                gate.check([graph])
        except ValueError as exc:
            if not expected or expected not in str(exc):
                raise
        else:
            if expected:
                raise AssertionError("gate failed to reject " + expected)

    root = "rawusb.c:rawusb_status"
    child = "rawusb.c:worker.isra.0"
    start = node(root, gate.ENTRY_LIMIT) + edge(root, child)
    room = gate.PATH_LIMIT - gate.ENTRY_LIMIT
    valid = start + node(child, room)
    check(valid)
    check(node(root, gate.ENTRY_LIMIT + 1), "budget exceeded")
    check(start + node(child, room + 1), "budget exceeded")
    check(node(root, 16) + node("rawprobe_measure", gate.PATH_LIMIT), "budget exceeded")
    check(valid + edge(child, root), "recursive")
    check(node(child, 40), "missing PTP handler")
    check(node(root, 32, "dynamic"), "non-static")
    check(start + f'node: {{ title: "{child}" shape : triangle }}', "unknown size")
    check(valid + "edge: invalid", "malformed")
    # The journal read that overflowed the task on 2026-12-26.
    graph = Path(tmp) / "mcp_usb.ci"
    graph.with_suffix(".o").touch()
    graph.with_suffix(".su").write_text("fixture\n")
    root, load = "mcp_usb.c:mcp_handler", "journal_load_one"
    check(node(root, 128) + edge(root, load) + node(load, 200))
    check(node(root, 128) + edge(root, load) + node(load, 2208), "budget exceeded")
    check(node(root, 128) + edge(root, load) + node(load, 200) + edge(load, "FIO_OpenFile"), "file access")
    check(node(load, 200), "missing PTP handler")
    graph.with_suffix(".su").write_text("")
    check(node(root, 128), "empty or stale")
print("PTP stack gate boundary and failure checks passed")
