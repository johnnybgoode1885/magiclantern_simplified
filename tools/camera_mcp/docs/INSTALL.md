# Install

Copy `mcpusb.mo` to `ML/MODULES/` on the ML card and enable the module.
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
Avoid running gphoto2 or file managers against the camera while the bridge owns the PTP session.
