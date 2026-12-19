# Install

## Build (5D4.133 ML tree)

```sh
make -C modules/mcphello build/module_complete
make -C modules/mcp_usb build/module_complete
```

Outputs: `modules/mcphello/build/mcphello.mo`, `modules/mcp_usb/build/mcpusb.mo`.

Bring-up uses `mcphello.mo` first for H01/H02 HELLO, then `mcpusb.mo`. Both register PTP `0xA1EC`. Enabled modules load alphabetically, so `mcphello` must be OFF before `mcpusb` can register.

`mcpusb` / `mcphello` stay **opt-in**: they are not in `platform/5D4.133` `ENABLED_MODULES` / the standard zip until a named milestone (host CI green + agreed H01–H02 HELLO on a body, or an explicit operator waive). Until then, build and copy the `.mo` files by hand.

Copy `mcpusb.mo` (and initially `mcphello.mo`) to `ML/MODULES/` on the ML card and enable the module.
Restart to load it. Writes stay locked until `MCP USB writes` is turned ON.

Least-privilege udev rule for the verified 5D4 VID/PID:

```
SUBSYSTEM=="usb", ATTR{idVendor}=="04a9", ATTR{idProduct}=="3281", ENV{DEVTYPE}=="usb_device", MODE="0660", GROUP="plugdev", TAG+="uaccess"
```

Install as `/etc/udev/rules.d/70-5d4-mcp.rules`, then reload udev.
The rule matches the USB device node used by libusb.

Host USB access needs PyUSB:

```
python3 -m pip install -r tools/camera_mcp/requirements.txt
```

Start the bridge against a selected camera:

```
python3 tools/camera_mcp/camera-mcp --device <serial> --profile read-only
```

Use `--backend fake` only for the host simulator.
Avoid running gphoto2, the RawUSB Qt console, or file managers against the camera while the bridge owns the PTP session.

Hardware gates (blocked until a body is attached):

```
python3 tools/camera_mcp/hw_gates.py --check
```
