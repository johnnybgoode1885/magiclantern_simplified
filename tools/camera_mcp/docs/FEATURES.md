# MCP feature map (operator request)

Grade: host/simulator unless marked. Body gate results are in [HARDWARE.md](HARDWARE.md).

| Request | MCP status | Path / notes |
|---|---|---|
| Camera restart | experimental on camera via `ml_5d4_recovery_request` / `PROP_REBOOT` | `camera_restart`; USB drops; H13 |
| RAM alloc/read/write/dump (owned) | implemented; body H09 pass | `ram_*` profile X |
| Existing firmware RAM regions | unavailable | need allowlist map; no silent full-space RW |
| RAM execute | unavailable | no validated execute trampoline; tool returns prerequisite |
| SD/CF list/read/write/delete | implemented; body H03 pass on SD | `fs_*`; CF slot was empty |
| Sensor samples | partial | battery bars, EFIC raw temp, heap, lens, shutter, free space |
| Camera/board °C | raw only | no validated `EFIC_CELSIUS` on 5D4.133; °C stays null |
| Imaging sensor register R/W/X | unavailable | MMIO map + hang policy + H09 |
| CPU register R/W/X | unavailable | debug/JTAG not exposed over PTP |
| System monitor (CPU/RAM/battery/temp) | `diag_status` + sensors | task table is raw DryOS attrs; no CPU % yet |
| Mode photo/video/LV | LV yes; photo/video switch physical | `camera_mode_*`, `liveview_*` |
| Menu/settings without screenshots | Canon allowlist + ML settings | no menu screenshot path to the model |
| Host Python MCP bridge | implemented stdio | `--listen` TCP JSON-RPC; PTP stays USB |
| Local Qt console | experimental | `tools/camera_mcp/camera-gui` — RawUSB (5d4_raw_usb/control/webcam) and MCP |
| Lens focus | implemented | `focus_autofocus`, `focus_drive` |
| Stabilizer direct control | unavailable | no validated IS setter on 5D4 |
| RAW recording | unavailable on hardware | ML RAW not validated; host can fake |
| Video/RAW/sound stream | control over MCP; media side-channel | see [SIDECHANNEL.md](SIDECHANNEL.md) |
| File list | implemented | `fs_list` |
| Photo → PC | card then host artifact / bulk | `destination=host` still unsupported until transfer path H06 |
| HDR bracketing | unavailable on hardware | `photo_bracket` refused: no validated exposure setter. Host fake can still bracket. |
| Focus stacking | experimental | `photo_focus_stack` |
| Direct shutter SW1/SW2 | experimental | `shutter_control` |
| Mirror lock-up direct | unavailable | MLU auto exists in core; no remote mirror-only API yet |
| LV with camera HUD | partial | YUV LV buffer; HUD composite not verified |
| Temp monitoring | EFIC raw | `sensors_read` id `efic_temp_raw` |

Unavailable tools advertise `available_now:false` and a missing prerequisite. Do not treat host-fake success as hardware validation.
