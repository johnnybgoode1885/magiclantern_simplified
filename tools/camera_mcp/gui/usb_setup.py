"""Prepare the body for a USB-only take, and put its settings back afterwards."""
import time

FORMATS = ("fhd-25-all-i", "fhd-25-ipb")
MENUS = (("Movie", "Two-card RAW", 0), ("Movie", "RAW video", 1),
         ("RAW video", "1080p format", 1), ("RAW video", "Pre-record", 0))
DEFAULT_ISO = "ISO 800"



def idle_state(call):
    """camera_state, after ending a RAW standby, which looks like a recording."""
    state = call("camera_state")
    if state["activity"] == "recording":
        try:
            call("video_standby_end")
        except RuntimeError:
            return state        # an older module, or a real recording over USB
        state = call("camera_state")
    return state


class UsbSetup:
    """before holds only what was read, so a failed preparation restores just that."""
    def __init__(self, session, before=None, saved=None):
        self.s = session
        self.before = before
        self.saved = saved      # gets the settings before anything changes, None once they are back
        self.settle = 0 if session.backend == "fake" else 1

    def paced(self, call):
        """The camera takes 40 requests a second. It does not run a refused one."""
        for left in range(10, -1, -1):
            try:
                return call()
            except RuntimeError as error:
                if str(error) != "rate limited" or not left:
                    raise
                time.sleep(.2)

    def invoke(self, name, **args):
        return self.paced(lambda: self.s.invoke(name, **args))

    def inspect(self):
        return self.invoke("camera_state")

    def full_state(self):
        return self.paced(self.s.inspect)

    def wait(self, seconds):
        time.sleep(seconds * self.settle)

    def until(self, test, seconds):
        """Go on as soon as the camera reports the change. seconds is the most to wait."""
        end = time.monotonic() + seconds
        while not test() and time.monotonic() < end:
            time.sleep(.05)

    def liveview(self, on):
        self.invoke("liveview_enable" if on else "liveview_disable")
        self.until(lambda: self.inspect()["liveview"] == ("on" if on else "off"), 4)
        self.wait(.5)       # Canon reports the change a little before it has finished

    def canon(self, key):
        return str(self.invoke("canon_settings_get", keys=[key])["values"][0]["value"])

    def put_canon(self, key, value):
        if self.canon(key) != str(value):
            self.invoke("canon_settings_set", key=key, value=value)
            self.until(lambda: self.canon(key) == str(value), 2)
            if self.canon(key) != str(value):
                raise RuntimeError(f"{key} did not change, check the camera")

    def put_menu(self, menu, entry, value):
        if self.invoke("ml_menu_get", menu=menu, entry=entry)["value"] != value:
            self.invoke("ml_menu_set", menu=menu, entry=entry, value=value)

    def put_mode(self, mode):
        if self.invoke("camera_mode_get")["mode"] != mode:
            self.invoke("camera_mode_set", mode=mode)
            self.until(lambda: self.invoke("camera_mode_get")["mode"] == mode, 4)

    def photo(self):
        """Canon takes a new movie format safely only with Live View closed."""
        self.put_mode("photo")
        if self.inspect()["liveview"] == "on":
            self.liveview(False)

    def prepare(self, iso):
        """iso is a raw code. None keeps a fixed ISO and refuses auto."""
        state = idle_state(self.invoke)
        if state["activity"] != "idle":
            raise RuntimeError("Stop recording and close the camera menus first")
        if self.canon("high_frame_rate") != "off":
            raise RuntimeError("Turn Canon’s high frame rate off first")
        found = {"mode": state["mode"], "liveview": state["liveview"],
                 "format": self.canon("movie_format"), "iso": self.canon("iso"),
                 "menus": [[m, e, self.invoke("ml_menu_get", menu=m, entry=e)["value"]] for m, e, _ in MENUS]}
        if iso is None and found["iso"] == "0":
            raise RuntimeError("Auto ISO is on. Choose a fixed ISO")
        self.before = found
        if self.saved:
            self.saved(found)
        try:
            if found["format"] not in FORMATS:
                self.photo()
                self.put_canon("movie_format", FORMATS[0])
            for item in MENUS:
                self.put_menu(*item)
            self.put_mode("video")
            if self.inspect()["liveview"] != "on":
                self.liveview(True)
            # The recorder may restart Live View once by itself.
            self.wait(6)
            if iso is not None:
                self.put_canon("iso", iso)
            state = self.full_state()
            if state["mode"] != "video" or state["liveview"] != "on":
                raise RuntimeError("Movie Live View did not start, check the camera")
            return state
        except Exception as error:
            try:
                self.restore()
            except Exception as second:
                raise RuntimeError(f"{error}. Settings not restored: {second}") from error
            raise RuntimeError(f"{error}. Your settings are restored") from error

    def restore(self):
        b = self.before
        # RAW video off comes first, then the mode, then Canon's movie format.
        for item in sorted(b["menus"], key=lambda m: m[2]):
            self.put_menu(*item)
        if self.canon("movie_format") != b["format"]:
            self.photo()
            self.put_canon("movie_format", b["format"])
        self.put_mode(b["mode"])
        if self.inspect()["liveview"] != b["liveview"]:
            self.liveview(b["liveview"] == "on")
        self.put_canon("iso", b["iso"])
        state = self.full_state()
        wrong = [e for m, e, v in b["menus"] if self.invoke("ml_menu_get", menu=m, entry=e)["value"] != v]
        wrong += [k for k in ("format", "iso") if self.canon("movie_format" if k == "format" else k) != b[k]]
        wrong += [k for k in ("mode", "liveview") if state[k] != b[k]]
        if wrong:
            raise RuntimeError("Not restored: " + ", ".join(wrong))
        self.before = None
        if self.saved:
            self.saved(None)
        return state
