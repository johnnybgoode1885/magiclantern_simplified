"""Canon raw exposure codes and menu indices used by the 5D4 port."""
import time
from .session import CameraSession


def thirds(first, labels):
    return {label: first + 8*(i//3) + (0, 3, 5)[i%3]
            for i, label in enumerate(labels.split())}


ISO = {"Auto": 0, **thirds(72, "100 125 160 200 250 320 400 500 640 800 1000 1250 "
                          "1600 2000 2500 3200 4000 5000 6400 8000 10000 12800")}
SHUTTER = thirds(16, '30″ 25″ 20″ 15″ 13″ 10″ 8″ 6″ 5″ 4″ 3.2″ 2.5″ 2″ 1.6″ 1.3″ 1″ 0.8″ 0.6″ '
                 '1/2 1/2.5 1/3 1/4 1/5 1/6 1/8 1/10 1/13 1/15 1/20 1/25 1/30 1/40 1/50 '
                 '1/60 1/80 1/100 1/125 1/160 1/200 1/250 1/320 1/400 1/500 1/640 1/800 '
                 '1/1000 1/1250 1/1600 1/2000 1/2500 1/3200 1/4000 1/5000 1/6400 1/8000')
APERTURE = {"ƒ/" + label: code for label, code in thirds(
    8, "1.0 1.1 1.2 1.4 1.6 1.8 2.0 2.2 2.5 2.8 3.2 3.5 4.0 4.5 5.0 5.6 6.3 7.1 8.0 9 10 11 13 14 16 18 20 22 25 29 32 36 40 45").items()}

# Values are the Canon MCP wire codes. Keep the labels out of write requests.
EXTRA = {
    "drive": {"Single": 0, "High speed": 4, "Low speed": 5, "Silent single": 19,
              "Silent burst": 20, "Timer 10 s": 16, "Timer 2 s": 17},
    "af_mode": {"One Shot": 0, "AI Servo": 1, "AI Focus": 2},
    "metering": {"Spot": 1, "Evaluative": 3, "Partial": 4, "Center weighted": 5},
    "movie_audio": {"On": "on", "Off": "off"},
    "exposure_simulation": {"Enable": 1, "During DOF preview": 0, "Disable": 3},
    "picture_style": {x: x for x in ("Auto", "Standard", "Portrait", "Landscape",
        "Fine Detail", "Neutral", "Faithful", "Monochrome", "UserDef1", "UserDef2", "UserDef3")},
    "picture_style_sharpness": {str(i): i for i in range(8)},
    "exposure_compensation": {f"{i/8:+g} EV": i for i in range(-40, 41)
                              if abs(i) % 8 in (0, 3, 4, 5)},
}
for field in ("contrast", "saturation", "color_tone"):
    EXTRA["picture_style_" + field] = {str(i): i for i in range(-4, 5)}


def exposure_choices(fake):
    if not fake:
        return dict(iso=ISO, aperture=APERTURE, shutter=SHUTTER)
    # platform_host uses ISO numbers, f/100 and reciprocals instead of raw codes.
    return dict(iso={k: int(k) if v else 0 for k,v in ISO.items()},
                aperture={k: round(float(k[2:])*100) for k in APERTURE},
                shutter={k: int(k[2:]) for k in SHUTTER if k.startswith("1/") and float(k[2:]) >= 16})


SHOWN = ["iso", "shutter", "aperture", "wb_kelvin", "wb_mode", "movie_format", "wb_shift_gm", "wb_shift_ba",
         "image_quality", "file_destination", "movie_servo_af", "high_frame_rate", "exposure_compensation", "metering",
         "exposure_simulation", "af_mode", "drive", "movie_audio", "picture_style", "picture_style_sharpness",
         "picture_style_contrast", "picture_style_saturation", "picture_style_color_tone"]


class MissingMenu(RuntimeError):
    pass


class Controller(CameraSession):
    def invoke(self, name, **args):
        reply = self.call_tool(name, args)
        if not reply["ok"]:
            err = reply["error"]
            if name == "ml_menu_get" and isinstance(err, dict) and err.get("code") == "NOT_FOUND":
                raise MissingMenu(f'No {args["entry"]} in {args["menu"]}')
            raise RuntimeError(err.get("message", str(err)) if isinstance(err, dict) else str(err))
        result = reply["result"]
        if name == "ml_menu_set" and result.get("value") != args["value"]:
            raise RuntimeError(f'{args["entry"]} read back as {result.get("text")}, check camera')
        return result

    def inspect(self):
        state = self.paced("camera_state")
        state["settings"] = {}
        for keys in SHOWN[:16], SHOWN[16:]:
            for v in self.paced("canon_settings_get", keys=keys)["values"]:
                state["settings"][v["key"]] = v.get("value")
        state["settings"]["program"] = self.paced("camera_mode_get")["exposure"]
        rows = self.paced("canon_settings_list", group="exposure")["settings"]
        lens = next((r for r in rows if r["key"] == "aperture"), {})
        state["lens"] = (lens["min"], lens["max"]) if "min" in lens else None
        return state

    def paced(self, name, **args):
        """The camera takes 40 requests a second and does not run a refused one."""
        for left in range(10, -1, -1):
            try:
                return self.invoke(name, **args)
            except RuntimeError as error:
                if str(error) != "rate limited" or not left:
                    raise
                time.sleep(.2)

    def open(self):
        if self.backend == "usb" and not self.device and not self.path:
            import usb.core
            cams = list(usb.core.find(find_all=True, idVendor=0x04a9, idProduct=0x3281))
            if len(cams) != 1:
                raise RuntimeError("Connect one 5D4 or specify --device / --path")
            self.path = f"{cams[0].bus}:{cams[0].address}"
        try:
            self.connect()
            return self.inspect()
        except Exception:
            self.close()
            raise
