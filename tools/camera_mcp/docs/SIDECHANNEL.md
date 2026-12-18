# High-rate media side-channel (not MCP JSON)

Pulling continuous video, RAW frames or PCM over MCP tool results is the wrong path: JSON-RPC framing, grants and artifact IDs add latency and copy cost. Keep MCP for control and telemetry; move bulk media onto a dedicated USB path.

## Recommended split

| Plane | Transport | Contents |
|---|---|---|
| Control | PTP vendor `0xA1EC` + host MCP stdio/WebSocket | tools, settings, jobs, sensors, start/stop |
| Preview (low rate) | MCP `liveview_stream_*` or PTP bulk of small JPEG/YUV | HUD-optional stills ≤ few FPS |
| High-rate video / RAW / audio | Existing ML USB media modules (`usbraw4`, `usbplus`, `rawusb`) or a future PTP bulk session leased by MCP | framed buffers, timestamps, optional PCM |

## MCP lease for a side-channel

Planned control tools (stubs until the media module is bound):

- `sidechannel_info` — advertise which bulk backends are linked and their max rates.
- Later: `sidechannel_open` / `close` that only arm an already-loaded media module and return a host URL or USB endpoint descriptor. MCP never carries the frame bytes.

## Host bridge shape

```text
agent  --stdio or TCP-->  camera-mcp  --PTP 0xA1EC-->  mcpusb.mo

operator GUI (camera-gui)
   |-- RawUSB path: tools/5d4_raw_usb.py + 5d4_control.py + webcam UYVY (0xA1E9)
   `-- MCP path:    same as camera-mcp (fake or USB 0xA1EC)
```

One PTP owner only. The Qt console prefers RawUSB for live Imac1 preview and
bridge mode/remote controls; use MCP for typed tool schemas and the fake backend.

Use TCP `--listen` only as an agent-facing front door. It must translate to the same tool schemas; it must not become a second camera protocol.

## Do not

- Base64 CR2/MOV/MLV inside tool JSON.
- Run gphoto2 CLI in parallel with the native PTP owner.
- Claim RAW/sound streaming validated until H07/H08 pass on the side-channel process.
