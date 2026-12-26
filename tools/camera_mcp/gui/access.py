"""What each access mode allows. The camera checks every request itself; this only keeps the panel honest."""
import json
from pathlib import Path

MODES = {
    "View only": ("read-only", "Read settings and preview. Nothing on the camera can change."),
    "Control": ("control", "Shoot, record, and change camera and Magic Lantern settings."),
    "Reset": ("destructive", "Control, plus saving or resetting the ML configuration and restarting the camera."),
    "Maintenance": ("maintenance", "Reset, plus turning Magic Lantern modules on or off."),
    "Debug RAM": ("debug-ram", "Maintenance, plus the Memory tab: read the camera’s RAM, "
                               "edit your own memory blocks, list the running tasks."),
}
ORDER = [mode for mode, _ in MODES.values()]
TITLE = {mode: title for title, (mode, _) in MODES.items()}
LEVEL = {t["name"]: t["profile"] for t in json.loads(
    (Path(__file__).resolve().parents[1] / "protocol/registry.json").read_text(encoding="utf-8"))["tools"]}
LEVEL["ml_settings_save"] = 2


# The camera has its own limit, which only its own menu can change.
CAP = ("MCP", "MCP USB writes")
CAPS = ["OFF", "WRITE", "DELETE", "MAINT", "RAM"]


def raise_cap(level):
    return f"The camera’s own limit is lower. On the camera open the ML menu, MCP, and set MCP USB writes to {CAPS[level]}. Then press Refresh."


def allowed(mode, tool):
    return ORDER.index(mode) >= LEVEL[tool]


def needed(tool):
    return TITLE[ORDER[LEVEL[tool]]]
