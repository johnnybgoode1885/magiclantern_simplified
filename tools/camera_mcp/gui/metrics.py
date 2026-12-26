"""The camera's health line: CPU, memory, cards, clock and temperature."""
from datetime import datetime

EVERY, CARDS_EVERY = 2, 20


def gb(value):
    return "–" if value is None else f"{int(value)/1e9:.1f} GB"


def read(call, cards=None):
    """cards holds the last card answer. It is read again only when it is None."""
    m = call("diag_status")
    m["clock"] = call("canon_settings_get", keys=["clock"])["values"][0].get("value")
    m["cards"] = cards if cards is not None else call("fs_volumes")["volumes"]
    return m


def parts(m, now=None):
    """(text, tooltip, warning) for each value."""
    out = []
    cpu = m.get("cpu_percent")
    out.append((f"CPU 1  {cpu} %" if cpu is not None else "CPU 1  –",
                "Main processor load since the last reading. " +
                ("" if cpu is not None else "This needs the newest MCP module on the card."), cpu is not None and cpu > 90))
    out.append(("CPU 2  –", "The second processor runs Canon’s image tasks. Its load can’t be measured without adding "
                            "code to it, so the panel doesn’t guess.", False))
    ram = m.get("free_heap")
    out.append((f"RAM  {ram/1024:,.0f} KB free" if ram is not None else "RAM  –",
                "Free memory for Magic Lantern and small Canon tasks. Picture buffers are separate.",
                ram is not None and ram < 100_000))
    for v in m["cards"]:
        name = v["id"].upper()
        if not v["present"]:
            out.append((f"{name}  none", f"No {name} card", False))
        else:
            free, total = v.get("free"), v.get("capacity")
            out.append((f"{name}  {gb(free)}", f"Free on the {name} card" + (f", {gb(total)} in total" if total else ""),
                        free is not None and int(free) < 2e9))
    try:
        clock = datetime.fromisoformat(m["clock"])
        off = round((clock - (now or datetime.now())).total_seconds())
        out.append((f"{clock:%H:%M:%S}", f"Camera clock, {clock:%d.%m.%Y}. " +
                    ("Same as this PC." if abs(off) < 3 else f"{abs(off)} s {'ahead of' if off > 0 else 'behind'} this PC."),
                    abs(off) > 60))
    except (TypeError, ValueError):
        out.append(("Clock  –", "The camera did not report its clock", False))
    if m.get("efic_temp_c") is not None:
        out.append((f'{m["efic_temp_c"]} °C', "Temperature inside the camera", m["efic_temp_c"] >= 60))
    asserts, crashes = m.get("canon_assert_count"), m.get("ml_fatal_count")
    if asserts or crashes:
        out.append((f"{(asserts or 0) + (crashes or 0)} errors", f"Since start: Canon {asserts or 0}, ML {crashes or 0}. "
                                                                 "See System, Device log.", True))
    return out


def html(m):
    return "&nbsp;&nbsp;&nbsp;·&nbsp;&nbsp;&nbsp;".join(
        f'<span style="color:{"#ffb454" if warn else "#b9c6d6"}">{text.replace("  ", "&nbsp;")}</span>'
        for text, _, warn in parts(m)), "\n".join(f"{text}: {tip}" for text, tip, _ in parts(m))
