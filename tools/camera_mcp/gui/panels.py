"""Operator controls. A list changes the camera at once, a number waits for Set."""
from pathlib import Path
import time
from PySide6.QtWidgets import QSpinBox, QLineEdit, QFileDialog
from .widgets import Page, combo, button, label
from .canon_remote import PROGRAMS
from .formats import Picker
from .memory import Memory
from .ml_menu import MenuTree
from .settings import EXTRA, exposure_choices
from .rawusb_session import control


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
        self.menus = self.picker = self.memory = None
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
            if not fake:
                self.routes.addItem("RAW, all sizes  →  PC", "full_raw")
                self.routes.addItem("Canon MOV  →  PC", "canon_usb")
            self.exposure_page(fake)
            self.movie_page()
            self.ml_page()
            self.system_page()
            self.memory = Memory(self, self.page("Memory"))
        self.configure()

    def page(self, name):
        page = Page()
        self.tabs.addTab(page, name)
        return page

    def setting(self, page, title, key, choices, tip):
        """One Canon setting, changed on the camera as soon as a value is picked."""
        c = choices if isinstance(choices, QSpinBox) else combo(choices)
        self.fields[key] = c
        page.field(title, c, lambda: self.call("canon_settings_set", key=key, value=value(c)), tip, "canon_settings_set")

    def exposure_page(self, fake):
        p = self.page("Camera")
        p.heading("Shooting mode")
        p.line(button("Photo", lambda: self.call("camera_mode_set", mode="photo"),
                      tip="Switch the camera to photo mode", tool="camera_mode_set"),
               button("Movie", lambda: self.call("camera_mode_set", mode="video"),
                      tip="Switch the camera to movie mode", tool="camera_mode_set"),
               button("LV on", lambda: self.call("liveview_enable"),
                      tip="Open Live View. The mirror goes up and the shutter opens.", tool="liveview_enable"),
               button("LV off", lambda: self.call("liveview_disable"),
                      tip="Close Live View. The shutter and the mirror close.", tool="liveview_disable"))
        p.heading("Exposure")
        self.program = combo(list(PROGRAMS))
        self.fields["program"] = self.program
        p.field("Program", self.program, lambda: self.set_program(self.program.currentText()),
                "Exposure program", "camera_exposure_mode_set")
        tips = {"iso": "ISO, also used by Set up camera", "shutter": "Exposure time",
                "aperture": "Only what the attached lens offers"}
        for key, choices in exposure_choices(fake).items():
            self.setting(p, "ISO" if key == "iso" else key.title(), key, choices, tips[key])
        self.setting(p, "Compensation", "exposure_compensation", EXTRA["exposure_compensation"],
                     "Exposure compensation. Not used in M with a fixed ISO.")
        self.setting(p, "Metering", "metering", EXTRA["metering"], "How the camera measures light")
        self.setting(p, "Simulation", "exposure_simulation", EXTRA["exposure_simulation"],
                     "Show the real exposure in photo Live View")
        p.heading("White balance")
        self.setting(p, "Balance", "wb_mode", ["auto", "kelvin", "sunny", "cloudy", "shade",
                     "tungsten", "fluorescent", "flash", "custom"], "White balance preset")
        self.setting(p, "Kelvin", "wb_kelvin", spin(1500, 15000, 5200), "Color temperature for the Kelvin preset")
        self.setting(p, "Shift G/M", "wb_shift_gm", spin(-9, 9, 0), "Green to magenta correction")
        self.setting(p, "Shift B/A", "wb_shift_ba", spin(-9, 9, 0), "Blue to amber correction")
        p.heading("Focus")
        self.setting(p, "AF mode", "af_mode", EXTRA["af_mode"], "Autofocus mode for photos. Needs photo mode.")
        steps = spin(1, 100, 1)
        steps.setToolTip("Number of motor steps")
        size = combo({"Fine": 1, "Medium": 2, "Coarse": 3})
        size.setToolTip("Size of one motor step")
        def drive(direction):
            self.call("focus_drive", direction=direction, steps=steps.value(), step_size=size.currentData())
        far = "Move the focus motor {}. Needs Live View and the lens switch on AF."
        p.line(label("Steps"), steps, size,
               button("Near", lambda: drive("near"), tip=far.format("closer"), tool="focus_drive"),
               button("Far", lambda: drive("far"), tip=far.format("further away"), tool="focus_drive"))
        p.line(button("Autofocus", lambda: self.call("focus_autofocus"), tip="Focus once", tool="focus_autofocus"),
               button("Half press", lambda: self.call("focus_halfpress", hold_ms=500),
                      tip="Hold the shutter button halfway for half a second. No picture is taken.", tool="focus_halfpress"))
        p.heading("Photos")
        self.setting(p, "Image", "image_quality", ["raw", "raw+large-fine"], "RAW, or RAW with a large JPEG")
        self.save_to = combo({"CF card": "cf", "SD card": "sd", "CF card + PC": "cf+pc", "SD card + PC": "sd+pc",
                              **({} if fake else {"PC only": "pc"})})
        self.fields["file_destination"] = self.save_to
        p.field("Save to", self.save_to, self.choose_destination,
                "Where Take photo saves. PC folders are chosen below the picture. "
                "PC only writes nothing to a card.", "canon_settings_set")
        self.setting(p, "Drive", "drive", EXTRA["drive"], "Single, continuous, silent or self-timer")
        count = spin(2, 9, 3)
        count.setToolTip("Pictures in the burst")
        p.line(label("Frames"), count, button("Shoot burst", lambda: self.call("photo_burst", count=count.value()),
               tip="Take this many pictures in a row, saved on the card", tool="photo_burst"))
        p.heading("Picture style")
        self.setting(p, "Style", "picture_style", EXTRA["picture_style"], "Look of JPEG and Canon video. RAW is not affected.")
        for key in ("sharpness", "contrast", "saturation", "color_tone"):
            self.setting(p, key.replace("_", " ").capitalize(), "picture_style_" + key, EXTRA["picture_style_" + key],
                         "Changes the picture style chosen above")

    def movie_page(self):
        p = self.page("Video")
        p.heading("Recording format")
        self.picker = Picker(self.use_format)
        p.box.addWidget(self.picker)
        p.heading("Movie options")
        self.setting(p, "Servo AF", "movie_servo_af", ["off", "on"], "Continuous autofocus while filming. Needs movie Live View.")
        self.setting(p, "High rate", "high_frame_rate", ["off", "on"],
                     "Canon’s 100 or 119.88 fps HD mode. Needs movie Live View.")
        self.setting(p, "Canon sound", "movie_audio", EXTRA["movie_audio"], "Sound in Canon’s own video. Needs movie mode.")
        p.heading("RAW options")
        p.hint("Sound, pre-record, buffers and the other RAW options are in the Menus tab.")
        p.line(button("Show RAW options", lambda: self.show_menu("RAW video"),
                      tip="Open the Menus tab at the RAW video menu"))
        p.heading("Status")
        p.line(button("Formats", lambda: self.call("video_formats"), tip="What the camera reports about its movie formats",
                      tool="video_formats"),
               button("Recording", lambda: self.call("video_status"), tip="Is the camera recording, and for how long",
                      tool="video_status"))
        p.line(button("Stop recording…", lambda: self.confirm("Request a stop for the MCP recording?",
                      lambda: self.call("video_stop", recording_id="rec-1")),
                      tip="Stop a card recording this panel lost track of", tool="video_stop"))

    def show_menu(self, name):
        self.tabs.setCurrentWidget(self.ml_tab)
        self.menus.find(name)

    def ml_page(self):
        p = self.ml_tab = self.page("Menus")
        self.menus = MenuTree(self, p)
        keep = button("Save on card…", lambda: self.confirm("Save the ML configuration to the card now?",
                      lambda: self.call("ml_settings_save")),
                      tip="Keep the changes after a restart. ML also saves them itself when the camera is switched off, "
                          "if Config AutoSave is on.", tool="ml_settings_save")
        action = combo({"Save pre-capture": "precapture_save", "Cancel HDR+ merge": "hdr_cancel",
                        "Stop creative picture": "creative_stop"})
        action.setToolTip("Actions that belong to something already running")
        p.line(action, button("Run", lambda: self.call("ml_menu_run", action=action.currentData()),
                              tip="Start the chosen action", tool="ml_menu_run"))
        p.line(keep, button("ML version", lambda: self.call("ml_core_info"), tip="Running ML build and the one on the card",
                            tool="ml_core_info"))
        p.heading("Modules")
        module = combo([])
        module.setToolTip("Modules on the card. * is on")
        def fill(result):
            module.clear()
            for m in result["modules"]:
                name = m.get("id") or m.get("module_id") or m.get("name")
                module.addItem(name + (" *" if m.get("enabled") else ""), name)
        def listed():
            call = self.paced
            def work():
                rows, args = [], {"limit": 32}
                for _ in range(16):
                    page = call("ml_modules_list", **args)
                    rows += page["modules"]
                    if not page.get("next_cursor"):
                        break
                    args["cursor"] = page["next_cursor"]
                return {"modules": rows}
            self.submit("List modules", work, fill)
        def toggle(command):
            name = module.currentData()
            if name:
                self.confirm(f"{command.title()} {name} at next boot?",
                             lambda: self.call("ml_module_" + command, module_id=name, apply="next_boot"))
        p.line(module, button("List", listed, tip="Read the modules on the card", tool="ml_modules_list"))
        p.line(button("Enable…", lambda: toggle("enable"), tip="Load this module at the next start", tool="ml_module_enable"),
               button("Disable…", lambda: toggle("disable"), tip="Don’t load this module at the next start",
                      tool="ml_module_disable"))

    def system_page(self):
        p = self.page("System")
        p.heading("Display and power")
        p.line(button("Display on", lambda: self.call("power_display_set", enabled=True),
                      tip="Switch the camera’s screen on", tool="power_display_set"),
               button("Display off", lambda: self.call("power_display_set", enabled=False),
                      tip="Switch the camera’s screen off. Any camera button turns it back on.", tool="power_display_set"))
        p.line(button("Restart camera…", lambda: self.confirm("Restart the idle camera?",
                      lambda: self.call("camera_restart", active_work="refuse")),
                      tip="Restart the camera. Refused while it records.", tool="camera_restart"),
               button("Set clock to PC", lambda: self.call("canon_settings_set", key="clock",
                      value=time.strftime("%Y-%m-%dT%H:%M:%S")),
                      tip="Copy this PC’s date and time to the camera", tool="canon_settings_set"))
        p.heading("Read")
        reads = [("Camera and firmware", "camera_info", "Model, firmware and ML build"),
                 ("Capabilities", "camera_capabilities", "What this ML build can do over USB"),
                 ("Power", "power_status", "Battery, mains power and sleep state"),
                 ("Cards", "fs_volumes", "Both cards with size and free space"),
                 ("Sensors", "sensors_list", "Temperature, battery and other sensors"),
                 ("Live View", "liveview_status", "Live View state and preview size"),
                 ("Memory", "ram_info", "Free memory and the picture buffer pool"),
                 ("Diagnostics", "diag_status", "Memory, temperature and error counts"),
                 ("Device log", "diag_logs", "Recent messages, and crash logs on the card"),
                 ("Jobs", "job_list", "Commands the camera ran or is running")]
        for a, b in zip(reads[::2], reads[1::2]):
            p.line(*(button(title, lambda n=name: self.call(n), tip=tip, tool=name) for title, name, tip in (a, b)))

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
        for name, mode, tip in [("PTP · menu controls", "ptp", "Normal USB mode for remote commands"),
                                ("Webcam · movie preview", "webcam", "Fast preview from movie Live View"),
                                ("RAW video", "raw", "Uncompressed RAW to the PC")]:
            p.line(button(name, lambda m=mode: self.submit("USB mode", lambda: self.session.set_mode(m), self.telemetry), tip=tip))
        p.hint("Preview uses Webcam. Remote commands select PTP. Switch to MCP USB for manual exposure, photography and card recording.")
        p = self.page("Remote")
        def remote(cmd):
            self.submit(cmd, lambda: self.session.remote(cmd), self.details)
        p.heading("Magic Lantern")
        for title, key in [("Menu","menu"),("Photo LV","photo"),("Sound","sound"),("Verify","verify")]:
            p.line(label(title), None, button("On", lambda k=key: remote(k+"-on"), tip=title + " on"),
                   button("Off", lambda k=key: remote(k+"-off"), tip=title + " off"))
        p.line(button("Recorder status", lambda: remote("status"), tip="What the ML recorder is doing"))
        p.heading("Bridge")
        p.line(button("Read camera state", lambda: self.submit("Bridge", self.session.refresh_state, self.details),
                      tip="Mode, exposure and battery as rawusb reports them"))
        p.line(button("Restart camera…", lambda: self.confirm("Restart in idle stills mode?",
               lambda: self.submit("Restart", lambda: control.restart_camera(self.session._request), self.details)),
               tip="Restart the camera. It must be in photo mode with Live View off."))
        p.heading("ML software on card")
        p.hint("Choose a trusted ML build ZIP or one .mo module. Leave Live View and back up the card first. This does not flash Canon firmware.")
        p.line(button("Install on card…", self.upload, tip="Copy a trusted ML build or module to the card"))

    def upload(self):
        path, _ = QFileDialog.getOpenFileName(self, "Magic Lantern update", "", "ML software (*.mo *.zip)")
        if path:
            self.confirm(f"Replace ML files on the camera card from {path}?",
                         lambda: self.submit("Update", lambda: self.session.update(Path(path)), self.details))
