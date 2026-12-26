"""Operator controls. Edits stay local until Set is pressed."""
from pathlib import Path
from PySide6.QtWidgets import QSpinBox, QLineEdit, QFileDialog
from .widgets import Page, combo, button, label
from .usb_setup import DEFAULT_ISO
from .settings import MOVIE, RAW_FORMATS, AREAS, DCI, exposure_choices
from .rawusb_session import control
from .catalog import Browser


def spin(low, high, value):
    w = QSpinBox()
    w.setRange(low, high)
    w.setValue(value)
    return w


def value(widget):
    return widget.value() if isinstance(widget, QSpinBox) else widget.currentData()


class Panels:
    def rebuild(self):
        while self.tabs.count():
            old = self.tabs.widget(0)
            self.tabs.removeTab(0)
            old.deleteLater()
        self.browser = None
        self.fields = {}
        self.routes.clear()
        raw = self.backend.currentData() == "rawusb"
        fake = self.backend.currentData() == "fake"
        self.profile.setVisible(not raw)
        self.routes.addItem("Test USB only  →  PC" if fake else "USB only  →  PC", "usb_only")
        if fake:
            self.routes.addItem("Test MLV  →  PC", "mirror")
            self.routes.addItem("Test RAW  →  PC", "direct")
        if not fake:
            self.routes.addItem("Lossless MLV  →  PC + card", "mirror")
            self.routes.addItem("Direct RAW  →  PC", "direct")
        if raw:
            self.bridge_page()
        else:
            self.routes.addItem("ML RAW  →  Card", "ml_raw")
            self.routes.addItem("Canon MOV  →  Card", "canon")
            self.exposure_page(fake)
            self.movie_page()
            self.ml_page()
            self.system_page()
        self.setup_iso.clear()
        self.setup_iso.addItem("ISO as set", None)
        if not raw:
            for name, code in exposure_choices(fake)["iso"].items():
                if code:
                    self.setup_iso.addItem("ISO " + name, code)
            self.setup_iso.setCurrentIndex(self.setup_iso.findText(DEFAULT_ISO))
        self.configure()

    def page(self, name):
        page = Page()
        self.tabs.addTab(page, name)
        return page

    def setting(self, page, title, key, choices):
        c = choices if isinstance(choices, QSpinBox) else combo(choices)
        self.fields[key] = c
        page.field(title, c, lambda: self.call("canon_settings_set", key=key, value=value(c)))

    def exposure_page(self, fake):
        p = self.page("Camera")
        p.heading("Shooting mode")
        p.line(button("Photo", lambda: self.call("camera_mode_set", mode="photo")),
               button("Movie", lambda: self.call("camera_mode_set", mode="video")),
               button("LV on", lambda: self.call("liveview_enable")),
               button("LV off", lambda: self.call("liveview_disable")))
        p.heading("Exposure")
        mode = combo(["M", "Av", "Tv", "P", "B"])
        self.fields["program"] = mode
        p.field("Program", mode, lambda: self.call("camera_exposure_mode_set", mode=mode.currentText()))
        for key, choices in exposure_choices(fake).items():
            self.setting(p, key.upper() if key == "iso" else key.title(), key, choices)
        self.setting(p, "Balance", "wb_mode", ["auto", "kelvin", "sunny", "cloudy", "shade",
                                               "tungsten", "fluorescent", "flash", "custom"])
        self.setting(p, "Kelvin", "wb_kelvin", spin(1500, 15000, 5200))
        p.hint("Set writes one Canon setting. Refresh reloads observed values. Lens limits apply.")
        p.heading("Focus")
        steps = spin(1, 100, 1)
        size = combo({"Fine": 1, "Medium": 2, "Coarse": 3})
        def drive(direction):
            self.call("focus_drive", direction=direction, steps=steps.value(), step_size=size.currentData())
        p.line(label("Steps"), steps, size, button("Near", lambda: drive("near")), button("Far", lambda: drive("far")))
        p.line(button("Autofocus", lambda: self.call("focus_autofocus")),
               button("Half press", lambda: self.call("focus_halfpress", hold_ms=500)))
        p.heading("Stills")
        self.setting(p, "Image", "image_quality", ["raw", "raw+large-fine"])
        self.setting(p, "Save to", "file_destination", ["cf", "sd"])
        count = spin(2, 9, 3)
        p.line(label("Frames"), count, button("Shoot burst", lambda: self.call("photo_burst", count=count.value())))
        for key in ("gm", "ba"):
            self.setting(p, "WB shift " + key.upper(), "wb_shift_" + key, spin(-9, 9, 0))

    def movie_page(self):
        p = self.page("Video")
        p.heading("Canon movie")
        self.setting(p, "Format", "movie_format", MOVIE)
        self.setting(p, "Servo AF", "movie_servo_af", ["off", "on"])
        self.setting(p, "High rate", "high_frame_rate", ["off", "on"])
        p.line(button("Read format", lambda: self.call("video_formats")),
               button("REC status", lambda: self.call("video_status")))
        p.heading("Magic Lantern RAW")
        p.line(button("Prepare card recording…", self.extended))
        p.hint("Card preset only. Sets ML RAW 14-bit lossless, Canon’s card and no pre-record. USB only uses existing settings.")
        def menu(title, entry, options, menu="RAW video"):
            c = combo(options if isinstance(options,dict) else {k:i for i,k in enumerate(options)})
            p.field(title, c, lambda: self.call("ml_menu_set", menu=menu, entry=entry, value=c.currentData()))
        menu("RAW video", "RAW video", ["Off", "On"], "Movie")
        menu("Dual card", "Two-card RAW", ["Off", "2304 × 1296 · 14-bit"], "Movie")
        p.hint("For two-card RAW, turn regular RAW off. Use 4K25, both CF and SD, stills RAW, Servo AF off and overlays off. Silent. Select ML RAW → Card.")
        p.heading("Full HD")
        menu("1080p25", "1080p format", RAW_FORMATS)
        p.hint("16-bit uses 1824 × 774. Lossless requires paired modules. Follow the camera’s MENU prompts.")
        menu("LJ92 audio", "Sound", ["Off", "Mono · 48 kHz", "Stereo · experimental"])
        p.hint("Restart before switching from mono to stereo. USB only always uses mono.")
        menu("Plain RAW", "Canon video", ["RAW only", "16-bit + Canon"])
        p.hint("For 16-bit + Canon or single-card 4K RAW12, use the Canon MOV route. Both recordings write to card.")
        p.heading("Card geometry")
        area = combo(AREAS)
        source = combo(["1080p25 lossless", "4K25 RAW12"])
        def change_area(index):
            area.clear()
            for i, name in enumerate(DCI if index else AREAS):
                area.addItem(name, i)
        source.currentIndexChanged.connect(change_area)
        change_area(0)
        p.line(label("Area list"), source)
        p.field("Resolution", area, lambda: self.call("ml_menu_set", menu="RAW video",
                                                    entry="Resolution", value=area.currentData()))
        p.hint("Match the area list to the active camera mode. The list only changes the displayed choices.")
        menu("Frame rate", "Frame rate", ["25 fps", "12.5 fps"])
        menu("RAW card", "RAW card", ["Other card", "Canon’s card"])
        menu("Pre-record", "Pre-record", ["Off", "8", "16", "32", "Auto"])
        menu("Pre trigger", "Pre trigger", ["REC", "Motion", "Focus return", "Lightning"])
        menu("Standby", "RAW standby", ["Off", "On"])
        menu("Adaptive", "Adaptive writes", ["Off", "Queue depth", "Ring pressure"])
        p.heading("4K RAW12")
        menu("Write mode", "Write while recording", ["Buffered", "Live"])
        buffers = spin(2, 48, 8)
        p.field("Buffers", buffers, lambda: self.call("ml_menu_set", menu="RAW video", entry="Frame buffers", value=buffers.value()))
        menu("HDR+ output", "HDR+ output", ["Off", "Photo · DNG", "Video · MLV"])
        p.hint("HDR+ needs buffered 4K25, manual exposure and fixed ISO and shutter.")
        p.heading("High speed RAW clip")
        p.hint("2256 × 764 · 14-bit · 100 / 119.88 fps · silent. Load hfr_clip and enable Canon HFR. Turn both RAW switches off.")
        menu("Start", "Start", ["At once", "After 3 seconds", "Half-press"], "High speed RAW clip")
        p.line(button("Request clip on card…", lambda: self.confirm("Request a high-speed RAW clip on the camera card? Check completion on the camera.",
                 lambda: self.call("ml_menu_run", action="hfr_clip"))))
        p.line(button("Read RAW settings", self.read_raw), button("ML modes", lambda: self.call("video_formats", backend="ml_raw")))

    def extended(self):
        def prepare():
            s = self.session
            state = s.inspect()
            if (state["mode"] != "video" or state["liveview"] != "on" or
                    state["settings"]["movie_format"] not in ("fhd-25-all-i","fhd-25-ipb")):
                raise RuntimeError("Select FHD 25p and enable movie Live View first")
            steps = [("Movie", "RAW video", 1), ("RAW video", "Pre-record", 0),
                     ("RAW video", "RAW card", 1), ("RAW video", "1080p format", 1),
                     ("RAW video", "Resolution", 0)]
            results = {}
            for menu, entry, index in steps:
                try:
                    results[entry] = s.invoke("ml_menu_set", menu=menu, entry=entry, value=index)
                except Exception as e:
                    raise RuntimeError(f"{entry}: {e}. Earlier changes may remain. Read RAW settings.") from e
            return results
        self.confirm("Enable ML RAW and set 14-bit lossless, 2232 × 1261, Canon’s card and pre-record off? "
                     "Settings may persist. Follow camera prompts before recording.",
                     lambda: self.submit("Prepare extended RAW", prepare, self.details))

    def read_raw(self):
        def inspect():
            result = {}
            for entry in ("RAW video", "Two-card RAW", "1080p format", "Resolution",
                          "Sound", "Canon video", "Frame buffers", "Write while recording", "HDR+ output",
                          "Frame rate", "RAW card", "Pre-record", "Pre trigger"):
                item = self.session.call_tool("ml_menu_get", {"menu": "Movie" if entry in ("RAW video", "Two-card RAW") else "RAW video", "entry":entry})
                result[entry] = item["result"] if item["ok"] else item["error"]
            return result
        self.submit("RAW settings", inspect, self.details)

    def ml_page(self):
        p = self.page("ML")
        self.browser = Browser(self, p)
        p.heading("Exact menu lookup")
        menu, entry, number = QLineEdit("Movie"), QLineEdit("RAW video"), spin(-2147483647, 2147483647, 0)
        p.line(label("Menu"), menu)
        p.line(label("Entry"), entry)
        p.line(number, button("Read", lambda: self.call("ml_menu_get", menu=menu.text(), entry=entry.text())),
               button("Set value", lambda: self.call("ml_menu_set", menu=menu.text(), entry=entry.text(), value=number.value())))
        p.hint("Enter exact menu and item names. Only entries allowed by the loaded MCP module can change.")
        action = combo(["precapture_save","hdr_merge","hdr_cancel","creative_make","creative_stop"])
        p.line(action, button("Run action", lambda: self.call("ml_menu_run", action=action.currentText())))
        p.heading("ML configuration")
        p.line(button("Read settings", lambda: self.call("ml_settings_list")),
               button("ML core", lambda: self.call("ml_core_info")))
        key = combo(["module.autoload","module.console","battery.drain.rate.rev","card.test","cf.workaround"])
        val = spin(-2147483647, 2147483647, 0)
        p.line(key, val)
        p.line(button("Set in RAM", lambda: self.call("ml_settings_set", key=key.currentText(), value=val.value(), persist=False)),
               button("Save config…", lambda: self.confirm("Save ML configuration to card?", lambda: self.call("ml_settings_save"))))
        p.heading("Modules")
        module = QLineEdit("mlv_lite")
        p.line(module, button("List modules", lambda: self.call("ml_modules_list")))
        def toggle(command):
            name = module.text().strip()
            self.confirm(f"{command.title()} {name} at next boot?",
                         lambda: self.call("ml_module_" + command, module_id=name, apply="next_boot"))
        p.line(button("Enable…", lambda: toggle("enable")), button("Disable…", lambda: toggle("disable")))
        p.hint("Changing startup modules requires maintenance access. Use rawusb for ML build or module uploads.")

    def system_page(self):
        p = self.page("System")
        p.heading("Firmware and diagnostics")
        for title, name in [("Camera firmware", "camera_info"), ("Capabilities", "camera_capabilities"),
                            ("Canon settings", "canon_settings_list"), ("Live View", "liveview_status"),
                            ("Power", "power_status"), ("Storage", "fs_volumes"), ("Sensors", "sensors_list"),
                            ("Jobs", "job_list"), ("Diagnostics", "diag_status"), ("Device log", "diag_logs")]:
            p.line(button(title, lambda n=name: self.call(n)))
        p.heading("Recording recovery")
        p.line(button("Check REC", lambda: self.call("video_status")),
               button("Stop REC…", lambda: self.confirm("Request a stop for the MCP recording?",
                                                       lambda: self.call("video_stop", recording_id="rec-1"))))
        p.heading("Power")
        p.line(button("Display on", lambda: self.call("power_display_set", enabled=True)),
               button("Display off", lambda: self.call("power_display_set", enabled=False)))
        p.line(button("Restart camera…", lambda: self.confirm("Restart the idle camera?",
                                                           lambda: self.call("camera_restart", active_work="refuse"))))

    def bridge_page(self):
        p = self.page("USB capture")
        p.heading("Extended RAW · 2232 × 1261")
        p.hint("USB only uses Record and Stop here. Choose idle 1080p25 Live View with ML RAW 14-bit lossless and pre-record off. The separate mirror mode also writes a card copy.")
        p.heading("Direct RAW · 1824 × 774")
        p.hint("Use stock 1080p25 movie Live View. Close menus, stop card recording and disarm lossless RAW. Recording selects RAW USB mode automatically.")
        self.limit = spin(0, 9999999, 0)
        self.limit.setSpecialValueText("Until stopped")
        p.line(label("Frame limit"), self.limit)
        p.heading("USB mode")
        for name, mode in [("PTP · menu controls", "ptp"), ("Webcam · movie preview", "webcam"), ("RAW video", "raw")]:
            p.line(button(name, lambda m=mode: self.submit("USB mode", lambda: self.session.set_mode(m), self.telemetry)))
        p.hint("Preview uses Webcam. Remote commands select PTP. Switch to MCP USB for manual exposure, photography and card recording.")
        p = self.page("Remote")
        def remote(cmd):
            self.submit(cmd, lambda: self.session.remote(cmd), self.details)
        p.heading("Magic Lantern")
        for title, key in [("Menu","menu"),("Photo LV","photo"),("Sound","sound"),("Verify","verify")]:
            p.line(label(title), None, button("On", lambda k=key: remote(k+"-on")),
                   button("Off", lambda k=key: remote(k+"-off")))
        p.line(button("Recorder status", lambda: remote("status")))
        p.heading("Bridge")
        p.line(button("Read camera state", lambda: self.submit("Bridge", self.session.refresh_state, self.details)))
        p.line(button("Restart camera…", lambda: self.confirm("Restart in idle stills mode?",
               lambda: self.submit("Restart", lambda: control.restart_camera(self.session._request), self.details))))
        p.heading("ML software on card")
        p.hint("Choose a trusted ML build ZIP or one .mo module. Leave Live View and back up the card first. This does not flash Canon firmware.")
        p.line(button("Install on card…", self.upload))

    def upload(self):
        path, _ = QFileDialog.getOpenFileName(self, "Magic Lantern update", "", "ML software (*.mo *.zip)")
        if path:
            self.confirm(f"Replace ML files on the camera card from {path}?",
                         lambda: self.submit("Update", lambda: self.session.update(Path(path)), self.details))
