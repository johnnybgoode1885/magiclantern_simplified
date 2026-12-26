"""Canon raw exposure codes and menu indices used by the 5D4 port."""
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
MOVIE = [f"fhd-{fps}-{codec}" for fps in ("25","50","23.98","24","29.97","59.94")
         for codec in ("all-i","ipb")] + [f"4k-{fps}-mjpeg" for fps in ("25","23.98","24","29.97")]
RAW_FORMATS = {"16-bit plain": 0, "14-bit lossless": 1,
               "12-bit lossless": 2, "10-bit LJ92 (test)": 6}
AREAS = ["2232 × 1261","1920 × 1080","1280 × 720","2232 × 936"]
DCI = ["4104 × 2166","2560 × 1440","1920 × 1080","1280 × 720","4096 × 2160","2064 × 2160"]


def exposure_choices(fake):
    if not fake:
        return dict(iso=ISO, aperture=APERTURE, shutter=SHUTTER)
    # platform_host uses ISO numbers, f/100 and reciprocals instead of raw codes.
    return dict(iso={k: int(k) if v else 0 for k,v in ISO.items()},
                aperture={k: round(float(k[2:])*100) for k in APERTURE},
                shutter={k: int(k[2:]) for k in SHUTTER if k.startswith("1/") and float(k[2:]) >= 16})


class Controller(CameraSession):
    def invoke(self, name, **args):
        reply = self.call_tool(name, args)
        if not reply["ok"]:
            err = reply["error"]
            raise RuntimeError(err.get("message", str(err)) if isinstance(err, dict) else str(err))
        result = reply["result"]
        if name == "ml_menu_set" and result.get("value") != args["value"]:
            raise RuntimeError(f'{args["entry"]} read back as {result.get("text")}, check camera')
        return result

    def inspect(self):
        state = self.invoke("camera_state")
        settings = self.invoke("canon_settings_get", keys=[
            "iso", "shutter", "aperture", "wb_kelvin", "wb_mode", "movie_format",
            "wb_shift_gm", "wb_shift_ba", "image_quality", "file_destination",
            "movie_servo_af", "high_frame_rate"])
        state["settings"] = {v["key"]: v.get("value") for v in settings["values"]}
        state["settings"]["program"] = self.invoke("camera_mode_get")["exposure"]
        return state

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
